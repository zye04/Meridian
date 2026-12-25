#include "meadow.h"

#include <meridian/terrain/plant_cover.h>

#include <doctest/doctest.h>

#include <cmath>
#include <map>
#include <numeric>
#include <vector>

using namespace meridian;

namespace {

constexpr uint32_t kSide = 512;

Heightfield level() {
  std::vector<float> heights(size_t{kSide} * kSide, 100.0f);
  heights[0] = 100.5f; // one stone, or there is no height to count in steps
  return quantizeHeightfield(heights, kSide, kSide, 1.0f);
}

// Level ground with a ridge along its middle from west to east: one side faces north, one south.
Heightfield ridge(float base = 0.0f) {
  std::vector<float> heights(size_t{kSide} * kSide);
  for (uint32_t j = 0; j < kSide; ++j) {
    for (uint32_t i = 0; i < kSide; ++i) {
      heights[size_t{j} * kSide + i] = base + std::max(120.0f - 0.55f * std::abs(static_cast<float>(j) - 255.5f), 0.0f);
    }
  }
  return quantizeHeightfield(heights, kSide, kSide, 1.0f);
}

const std::vector<PlantCover> kTwo{{.name = "lush", .moisture = {1.0f, 0.7f}, .exposure = {-3.0f, 3.0f}}, {.name = "dry", .moisture = {-1.0f, 0.7f}, .exposure = {-3.0f, 3.0f}, .tint = {2, 1, 0.5f}, .open = 0.2f}};

PlantCoverMap map(const std::vector<PlantCover> &covers, const Heightfield &land, const Habitat &habitat = {}, float water = 0.3f) {
  return {covers, habitat, land, std::vector<float>(size_t{kSide} * kSide, water), kSide, kSide, 1.0f};
}

// How much of a cover there is in a strip across the land.
float much(const PlantCoverMap &plants, size_t cover, float from, float to) {
  float sum = 0.0f;
  int count = 0;
  for (float z = from; z < to; z += 3.1f) {
    for (float x = -240; x < 240; x += 3.3f) {
      sum += plants.at(x, z).of.at(cover);
      ++count;
    }
  }
  return sum / static_cast<float>(count);
}

} // namespace

TEST_CASE("plant cover: the side to the sun is drier, on either half of the earth") {
  const Heightfield land = ridge();
  const PlantCoverMap north = map(kTwo, land, {.latitude = 45}), south = map(kTwo, land, {.latitude = -45});
  CHECK(much(north, 1, 40, 160) > much(north, 1, -160, -40) + 0.25f); // z runs south
  CHECK(much(south, 1, 40, 160) < much(south, 1, -160, -40)); // the sun of its summer comes from the north
}

TEST_CASE("plant cover: water and climate move the balance") {
  const Heightfield land = ridge();
  CHECK(much(map(kTwo, land, {}, 0.7f), 0, -240, 240) > much(map(kTwo, land, {}, 0.1f), 0, -240, 240) + 0.4f);
  CHECK(much(map(kTwo, land, {.moisture = 1.0f}), 0, -240, 240) > much(map(kTwo, land, {.moisture = -1.0f}), 0, -240, 240) + 0.4f);
}

TEST_CASE("plant cover: what bears cold takes over above the treeline") {
  const std::vector<PlantCover> covers{{.name = "low", .moisture = {0, 3}, .exposure = {-1, 0.8f}}, {.name = "high", .moisture = {0, 3}, .exposure = {1.5f, 0.8f}}};
  const Habitat habitat{.treeline = 1000, .colder = 150};
  CHECK(much(map(covers, ridge(700), habitat), 0, -240, 240) > 0.9f);
  CHECK(much(map(covers, ridge(1250), habitat), 1, -240, 240) > 0.9f);
}

TEST_CASE("plant cover: a spot is shared among all, uneven, and always the same") {
  const Heightfield land = level();
  const PlantCoverMap plants = map(kTwo, land);
  CHECK(plants.texels() == map(kTwo, land).texels());
  double sum = 0, squares = 0;
  int count = 0;
  for (float z = -240; z < 240; z += 4.3f) { // only chance differs there
    for (float x = -240; x < 240; x += 4.7f) {
      const PlantCoverMap::Here here = plants.at(x, z);
      CHECK(std::accumulate(here.of.begin(), here.of.end(), 0.0f) == doctest::Approx(1.0f).epsilon(0.001));
      CHECK(here.open >= 0.0f);
      CHECK(here.open <= 1.0f);
      CHECK(here.tint.x == doctest::Approx(here.of[0] + 2.0f * here.of[1]).epsilon(0.001));
      sum += here.of[0];
      squares += double{here.of[0]} * here.of[0];
      ++count;
    }
  }
  const double mean = sum / count;
  CHECK(mean > 0.2);
  CHECK(mean < 0.8);
  CHECK(std::sqrt(squares / count - mean * mean) > 0.25); // patches, not a mixture of both everywhere
}

TEST_CASE("plant cover: what trees shed and shade is a cause like the others") {
  const Heightfield land = level();
  std::vector<PlantCover> covers{kTwo[0], kTwo[1], {.name = "needles", .moisture = {0, 9}, .exposure = {0, 9}, .shade = {0.9f, 0.4f}, .litter = {1.0f, 0.3f}},
                                 {.name = "moss", .moisture = {0, 9}, .exposure = {0, 9}, .shade = {0.9f, 0.4f}, .litter = {0.1f, 0.3f}}};
  constexpr uint32_t kSide = 256;
  const std::vector<float> water(size_t{kSide} * kSide, 0.3f);
  UnderTrees under{std::vector<uint8_t>(water.size()), std::vector<uint8_t>(water.size())};
  for (uint32_t j = kSide / 2; j < kSide; ++j) { // the south lies in the shade, its east under needles too
    for (uint32_t i = 0; i < kSide; ++i) {
      under.shade[size_t{j} * kSide + i] = 240;
      under.litter[size_t{j} * kSide + i] = i < kSide / 2 ? 0 : 255;
    }
  }
  const auto of = [&](const UnderTrees &trees) { return PlantCoverMap(covers, {}, land, water, kSide, kSide, 2.0f, nullptr, trees); };
  const PlantCoverMap wood = of(under), bare = of({});
  const auto share = [&](const PlantCoverMap &map, size_t cover, float x, float z) { return map.at(x, z).of[cover]; };
  CHECK(share(wood, 2, 100, 100) > 0.9f);
  CHECK(share(wood, 3, -100, 100) > 0.9f);
  CHECK(share(wood, 2, 100, -100) < 0.01f); // in the open neither
  CHECK(share(bare, 2, 100, 100) + share(bare, 3, 100, 100) < 0.01f);
  CHECK(much(bare, 0, -240, -10) == doctest::Approx(much(wood, 0, -240, -10))); // and nothing else changed there
  under.litter.pop_back();
  CHECK_THROWS_WITH(of(under), doctest::Contains("laid out"));
}

TEST_CASE("plant cover: none, one, and mistakes") {
  const Heightfield land = ridge();
  const PlantCoverMap none;
  CHECK_FALSE(none);
  CHECK(none.at(3, 4).tint.x == 1.0f);
  const PlantCoverMap one = map({kTwo[0]}, land);
  CHECK(one.at(10, 20).of[0] == doctest::Approx(1.0f));
  CHECK(one.sharesOf({{"lush", 0.5f}}, "grass")[0] == doctest::Approx(8.0f / 15.0f)); // in fifteenths, as the GPU has them // in 256 steps, as the GPU has it
  CHECK_THROWS_WITH(one.sharesOf({{"lusch", 1.0f}}, "grass"), doctest::Contains("grass"));
  CHECK_THROWS(map({kTwo[0], kTwo[0]}, land));
  CHECK_THROWS(map(std::vector<PlantCover>(9, kTwo[0]), land));
}

TEST_CASE("plant cover: plants stand where their community grows, and stones don't care") {
  test::Meadow meadow;
  const auto count = [&](const std::string &more, size_t kind) {
    meadow.write("content/places/covered.json", R"({"name": "here", "heights": "here.height", "rock": "plain.json", )" + more + R"("layers": [{"surface": "flat.surface"}],
      "stands": [{"layer": 3, "kind": "stone", "every": 5, "often": 0.5}, {"layer": 8, "kind": "grass", "every": 0.8, "often": 0.6)" + (more.empty() ? "" : R"(, "covers": {"dry": 1})") + "}]}");
    const auto land = Land::open(meadow.root / "content/places/covered.json", meadow.root / "assets");
    int there = 0;
    Stands(land, {0.6f, 0.2f}).within(kind, -60, -60, 60, 60, [&](const Standing &) { ++there; });
    return there;
  };
  const std::string covers = R"("covers": [{"name": "dry", "moisture": [-1, 0.6]}, {"name": "wet", "moisture": [1, 0.6]}], )";
  const int all = count("", 1), some = count(covers, 1);
  CHECK(some < 0.9 * all);
  CHECK(some > 0.05 * all);
  CHECK(count("", 0) == count(covers, 0));
}
