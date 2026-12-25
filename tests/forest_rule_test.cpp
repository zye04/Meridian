#include "meadow.h"

#include <meridian/forest/causes.h>
#include <meridian/forest/forest.h>
#include <meridian/forest/growth.h>
#include <meridian/forest/stand_map.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace meridian;

namespace {

constexpr uint32_t kSide = 256; // of 4 m

// Causes that are the same everywhere, but for one that rises from 0 in the west to 1 in the east.
CauseMaps causes(TreeCause rises, float over = -300.0f) {
  CauseMaps maps;
  maps.width = maps.height = kSide;
  for (size_t c = 0; c < maps.of.size(); ++c) {
    maps.of[c].assign(size_t{kSide} * kSide, c == static_cast<size_t>(TreeCause::Height) ? over : 0.0f);
  }
  for (size_t k = 0; k < size_t{kSide} * kSide; ++k) {
    maps.of[static_cast<size_t>(rises)][k] = static_cast<float>(k % kSide) / (kSide - 1.0f);
  }
  return maps;
}

TreeSpecies species(const std::string &id, const std::map<std::string, std::array<float, 2>> &likes, float patches = 0.0f) {
  TreeSpecies one;
  one.id = id;
  one.life = TreeLife{.likes = likes, .thins = {0, 100}, .strength = 5.0f, .closed = 0.7f, .patches = {patches, patches, patches, patches}, .tall = {{-500, 24}, {0, 8}}, .sizes = {0.2f, 0.5f, 1.0f}, .alike = 0.5f};
  return one;
}

const std::vector<int> kLayers{100, 101};
const std::vector<TreeSpecies> kTwo{species("dry", {{"water", {0.0f, 0.3f}}}), species("wet", {{"water", {1.0f, 0.3f}}})};

// The mean of what a species covers between two places from west to east, as shares of the map.
float covers(const StandMap &map, size_t of, float from, float to) {
  float sum = 0.0f;
  int count = 0;
  for (float x = from; x < to; x += 5.3f) {
    for (float z = -500; z < 500; z += 7.7f) {
      sum += map.at(x, z).at(of);
      ++count;
    }
  }
  return sum / static_cast<float>(count);
}

Heightfield flat() {
  std::vector<float> heights(size_t{kSide} * kSide, 100.0f);
  heights[0] = 100.5f;
  return quantizeHeightfield(heights, kSide, kSide, 4.0f);
}

} // namespace

TEST_CASE("forest rule: each species holds the ground it is suited to, and closes there") {
  const StandMap map(causes(TreeCause::Water), kTwo, kLayers);
  CHECK(covers(map, 0, -490, -400) > 0.6f);
  CHECK(covers(map, 1, -490, -400) < 0.01f);
  CHECK(covers(map, 1, 400, 490) > 0.6f);
  CHECK(covers(map, 0, 400, 490) < 0.01f);
  CHECK(map.at(5000, 0)[0] == 0.0f); // off the map
}

TEST_CASE("forest rule: strong open ground leaves no trees, and none grow over the treeline") {
  CHECK(covers(StandMap(causes(TreeCause::Water), kTwo, kLayers, 100.0f), 0, -490, 490) < 0.01f);
  CHECK(covers(StandMap(causes(TreeCause::Water, 100.0f), kTwo, kLayers), 0, -490, 490) == 0.0f);
  const float thin = covers(StandMap(causes(TreeCause::Water, 50.0f), kTwo, kLayers), 0, -490, -400);
  CHECK(thin > 0.2f);
  CHECK(thin < 0.5f);
}

TEST_CASE("forest rule: a cause nobody knows is an error that names it") {
  const std::vector<TreeSpecies> odd{species("odd", {{"moonlight", {0, 1}}})};
  CHECK_THROWS_WITH(StandMap(causes(TreeCause::Water), odd, std::vector<int>{100}), doctest::Contains("moonlight"));
}

TEST_CASE("forest rule: patches make stands and clearings out of even land") {
  const std::vector<TreeSpecies> one{species("fir", {}, 0.8f)};
  std::vector<TreeSpecies> weaker = one;
  weaker[0].life->strength = 1.0f;
  const StandMap map(causes(TreeCause::Rise), weaker, std::vector<int>{100});
  int open = 0, closed = 0, all = 0;
  for (float x = -500; x < 500; x += 9.1f) {
    for (float z = -500; z < 500; z += 9.3f) {
      const float here = map.at(x, z)[0];
      open += here < 0.07f ? 1 : 0;
      closed += here > 0.6f ? 1 : 0;
      ++all;
    }
  }
  CHECK(open > all / 4);
  CHECK(closed > all / 4);
}

TEST_CASE("forest rule: a piece of forest is the same alone and as part of a larger one") {
  const Heightfield land = flat();
  const HeightLevels heights(land);
  const TreeGrowth growth(StandMap(causes(TreeCause::Water), kTwo, kLayers), heights, 400.0f, kTwo, kLayers);
  const auto order = [](const StandingTree &t) { return std::pair{t.z, t.x}; };
  std::vector<StandingTree> whole = growth.square(-128, -128, 256), parts;
  for (const auto &[x, z] : std::vector<std::pair<float, float>>{{64, 0}, {0, 0}, {-64, -128}, {-128, 64}, {0, -64}, {64, 64}, {-128, 0}, {-64, 64}, {0, 64}, {-64, 0}, {64, -64}, {-64, -64}, {-128, -64}, {64, -128}, {0, -128}, {-128, -128}}) {
    const std::vector<StandingTree> part = growth.square(x, z, 64);
    parts.insert(parts.end(), part.begin(), part.end());
  }
  std::ranges::sort(whole, {}, order);
  std::ranges::sort(parts, {}, order);
  REQUIRE(whole.size() > 500);
  REQUIRE(parts.size() == whole.size());
  bool same = true;
  for (size_t k = 0; k < whole.size(); ++k) {
    same = same && whole[k].x == parts[k].x && whole[k].z == parts[k].z && whole[k].height == parts[k].height && whole[k].width == parts[k].width && whole[k].kind == parts[k].kind;
  }
  CHECK(same);
}

TEST_CASE("forest rule: trees keep their distance, cover what the map says, and are as tall as the cold lets them") {
  const Heightfield land = flat();
  const HeightLevels heights(land);
  const auto grow = [&](float treeline) { return TreeGrowth(StandMap(causes(TreeCause::Water), kTwo, kLayers), heights, treeline, kTwo, kLayers).square(-480, -480, 200); };
  const std::vector<StandingTree> trees = grow(400.0f); // the ground lies 300 m below it
  std::set<std::pair<int, int>> squares;
  float nearest = 1e9f, tallest = 0.0f, crowns = 0.0f;
  for (size_t a = 0; a < trees.size(); ++a) {
    CHECK(squares.emplace(static_cast<int>(std::floor(trees[a].x)), static_cast<int>(std::floor(trees[a].z))).second);
    tallest = std::max(tallest, 0.01f * static_cast<float>(trees[a].height));
    crowns += 0.7854f * 1e-4f * static_cast<float>(trees[a].width) * static_cast<float>(trees[a].width);
    for (size_t b = 0; b < a; ++b) {
      const float reach = std::max(0.2f * 0.01f * static_cast<float>(trees[a].width + trees[b].width), 1.5f);
      nearest = std::min(nearest, std::hypot(trees[a].x - trees[b].x, trees[a].z - trees[b].z) / reach);
    }
  }
  CHECK(nearest > 0.995f); // widths are kept in whole centimetres
  CHECK(tallest > 15.0f);
  CHECK(tallest < 17.7f); // 24 m at -500, 8 at 0
  const float laid = crowns / (200.0f * 200.0f);
  CHECK(laid > 0.8f); // to cover 0.7 by chance takes 1.2; the map's western end is that and less
  CHECK(laid < 1.4f);
  const std::vector<StandingTree> cold = grow(110.0f);
  CHECK(std::ranges::max(cold, {}, &StandingTree::height).height < 900);
}

TEST_CASE("forest rule: the summer's sun is less on the shaded side and behind a mountain") {
  // A wall 200 m high from north to south in the middle, a gentle ridge from west to east in the south.
  std::vector<float> heights(size_t{kSide} * kSide, 0.0f);
  for (uint32_t j = 0; j < kSide; ++j) {
    for (uint32_t i = 0; i < kSide; ++i) {
      heights[size_t{j} * kSide + i] = i >= 126 && i < 130 && j < 140 ? 200.0f : j > 180 ? std::max(80.0f - 1.6f * std::abs(static_cast<float>(j) - 215.0f), 0.0f) : 0.0f;
    }
  }
  const std::vector<float> sun = summerSun(heights, kSide, kSide, 4.0f, 45.0f), other = summerSun(heights, kSide, kSide, 4.0f, -45.0f);
  const auto at = [&](const std::vector<float> &map, uint32_t i, uint32_t j) { return map[size_t{j} * kSide + i]; };
  CHECK(at(sun, 20, 60) > 0.9f);
  CHECK(at(sun, 120, 60) < 0.75f); // just west of the wall: no morning
  CHECK(at(sun, 60, 230) > at(sun, 60, 200) + 0.1f); // z runs south: that side faces it
  CHECK(at(other, 60, 230) < at(other, 60, 200) - 0.1f);
}

TEST_CASE("forest rule: a place without a survey grows its own forest, and needs species that can") {
  const test::Meadow meadow;
  std::filesystem::create_directories(meadow.root / "content/trees");
  const std::filesystem::path place = meadow.root / "content/places/wood.json";
  meadow.write("content/places/wood.json", R"({"name": "here", "heights": "here.height", "rock": "plain.json", "layers": [{"surface": "flat.surface"}], "habitat": {"treeline": 400},
    "trees": {"species": [{"layer": 100, "tree": "tree.fir"}]}})");
  const std::string tree = R"({"id": "tree.fir", "model": "a.tree", "shapes": [{"name": "one"}], "origin": {"from": "own", "licence": "own"})", life = R"(, "life": {"strength": 9, "tall": [[-500, 20], [0, 5]], "sizes": [0.2, 1]}})";
  const auto land = Land::open(place, meadow.root / "assets", meadow.root / "cooked");
  meadow.write("content/trees/fir.json", tree + "}");
  CHECK_THROWS_WITH(Forest::open(land, place), doctest::Contains("life"));
  meadow.write("content/trees/fir.json", tree + life);
  const auto first = Forest::open(land, place), again = Forest::open(land, place); // the second from what the first kept
  REQUIRE(first->standing().size() > 300);
  REQUIRE(again->standing().size() == first->standing().size());
  CHECK(first->cell({0, 0}) == again->cell({0, 0}));
}
