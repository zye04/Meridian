#include "meadow.h"

#include <meridian/forest/forest.h>
#include <meridian/world/key.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <map>
#include <random>
#include <set>
#include <numeric>
#include <string>
#include <vector>

using namespace meridian;

namespace {

TreeSpecies species(const std::string &id) {
  TreeSpecies one;
  one.id = id;
  one.model = "firs.tree";
  one.shapes = {{.name = "young", .heights = {0, 8}}, {.name = "old", .heights = {8, 40}}, {.name = "old too", .heights = {8, 40}}};
  return one;
}

// The meadow's land with trees all over it, thinned to one a square metre.
struct Wood : test::Meadow {
  TreeSurvey survey;
  explicit Wood(uint32_t seed = 1) {
    std::string text = R"({"name": "here", "heights": "here.height", "rock": "plain.json", "layers": [{"surface": "flat.surface"}],
      "stands": [{"layer": 3, "kind": "stone", "every": 5, "often": 0.5}],
      "trees": {"survey": "here.trees", "species": [{"layer": 100, "tree": "tree.fir", "surveyed": "needles"}, {"layer": 101, "tree": "tree.birch", "surveyed": "leaves"}]}})";
    write("content/places/wood.json", text);
    land = Land::open(root / "content/places/wood.json", root / "assets");
    survey.squares = {{-100, -100, 100, 100}};
    survey.kinds = {"needles", "leaves", "dead"};
    survey.source = "a test";
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> place(-100, 100), tall(2, 30);
    std::set<std::pair<int, int>> taken;
    for (int k = 0; k < 4000; ++k) {
      StandingTree tree;
      tree.x = place(random);
      tree.z = place(random);
      tree.height = static_cast<uint16_t>(100 * tall(random));
      tree.width = 300;
      tree.kind = static_cast<uint16_t>(random() % 3);
      if (taken.emplace(static_cast<int>(std::floor(tree.x)), static_cast<int>(std::floor(tree.z))).second) {
        survey.trees.push_back(tree);
      }
    }
  }
  Forest forest() const { return {land, {species("tree.fir"), species("tree.birch")}, surveyedTrees(survey, *land->place().trees)}; }
};

} // namespace

TEST_CASE("forest: every surveyed tree of a species that grows here stands once, where it was found") {
  const Wood wood;
  const Forest forest = wood.forest();
  std::map<uint64_t, TreeRecord> standing;
  for (const Forest::Cell cell : forest.cells()) {
    for (const TreeRecord &tree : forest.cell(cell)) {
      CHECK(standing.emplace(tree.key, tree).second);
    }
  }
  size_t expected = 0;
  for (const StandingTree &from : wood.survey.trees) {
    if (from.kind == 2) {
      continue; // nothing here is called "dead"
    }
    ++expected;
    const auto found = standing.find(keyOf(LandSquare{100 + from.kind, static_cast<int32_t>(std::floor(from.x)), static_cast<int32_t>(std::floor(from.z))}).value);
    REQUIRE(found != standing.end());
    const TreeRecord &tree = found->second;
    CHECK(std::hypot(tree.x - from.x, tree.z - from.z) < 0.01f);
    CHECK(tree.height == from.height);
    CHECK(tree.width == from.width);
    CHECK(tree.species == from.kind);
    CHECK((tree.shape == 0) == (from.height < 800));
  }
  CHECK(standing.size() == expected);
}

TEST_CASE("forest: a tree stands on the ground that carries a walker") {
  const Wood wood;
  const Forest forest = wood.forest();
  KindShape stone;
  stone.radius = 0.6f;
  const SolidGround ground(wood.land, {stone});
  int stood = 0;
  for (const TreeRecord &tree : forest.cell({0, 0})) {
    if (tree.x < 40.0f && tree.z < 40.0f) {
      const GroundPiece piece = ground.piece(static_cast<int32_t>(tree.x / SolidGround::kWide), static_cast<int32_t>(tree.z / SolidGround::kWide));
      CHECK(std::abs(test::standOn(piece, tree.x, tree.z) - tree.y) < 0.05f);
      ++stood;
    }
  }
  CHECK(stood > 50);
}

TEST_CASE("forest: a cell is the same to the byte whoever asks, and in whatever order") {
  const Wood wood;
  const Forest one = wood.forest();
  Wood shuffled;
  std::ranges::shuffle(shuffled.survey.trees, std::mt19937(5));
  const Forest other(wood.land, {species("tree.fir"), species("tree.birch")}, surveyedTrees(shuffled.survey, *wood.land->place().trees));
  const std::vector<Forest::Cell> cells = one.cells();
  REQUIRE(cells.size() == 4);
  std::vector<std::future<std::vector<TreeRecord>>> asked;
  for (size_t k = cells.size(); k-- > 0;) {
    asked.push_back(std::async(std::launch::async, [&, k] { return other.cell(cells[k]); }));
  }
  for (size_t k = 0; k < cells.size(); ++k) {
    const std::vector<TreeRecord> trees = one.cell(cells[k]);
    CHECK_FALSE(trees.empty());
    CHECK(trees == asked[cells.size() - 1 - k].get());
  }
  CHECK(one.cell({50, 50}).empty());
}

TEST_CASE("forest: old trees of one size don't all look alike") {
  const Wood wood;
  const Forest forest = wood.forest();
  std::array<int, 3> shapes{};
  for (const TreeRecord &tree : forest.cell({0, 0})) {
    ++shapes.at(tree.shape);
  }
  CHECK(shapes[1] > 50);
  CHECK(std::abs(shapes[1] - shapes[2]) < shapes[1] / 2);
}

TEST_CASE("forest: a tree looks as its height, its wood, its cold and its death would have it") {
  Wood wood;
  TreeSpecies fir = species("tree.fir");
  fir.shapes = {{.name = "alone", .crowded = {0, 0.4f}}, {.name = "in company", .crowded = {0.4f, 1}}, {.name = "small in company", .heights = {0, 8}, .crowded = {0.4f, 1}}, {.name = "dead", .dead = true}, {.name = "at the treeline", .cold = {1e6f, 2e6f}}};
  std::mt19937 random(3);
  for (StandingTree &tree : wood.survey.trees) {
    tree.crowded = static_cast<uint8_t>(random() % 256);
    tree.dead = random() % 10 == 0 ? 1 : 0;
  }
  const Forest forest(wood.land, {fir, species("tree.birch")}, surveyedTrees(wood.survey, *wood.land->place().trees));
  int dead = 0;
  for (const TreeRecord &tree : forest.cell({0, 0})) {
    if (tree.species != 0) {
      CHECK(tree.shape < 3); // its species has none that is dead: it stands as a living one
      continue;
    }
    CHECK((tree.state == TreeState::Dead) == (tree.shape == 3));
    dead += tree.shape == 3 ? 1 : 0;
    if (tree.shape != 3 && std::abs(static_cast<float>(tree.crowded) / 255.0f - 0.4f) > 0.04f) {
      CHECK((tree.shape == 0) == (tree.crowded < 102));
      CHECK((tree.shape != 2 || tree.height < 900));
    }
  }
  CHECK(dead > 10);
  // One a thousand kilometres above any treeline.
  fir.shapes[4].cold = {-2e6f, 1e6f};
  fir.shapes[0].cold = fir.shapes[1].cold = fir.shapes[2].cold = {1e6f, 2e6f};
  const Forest cold(wood.land, {fir, species("tree.birch")}, surveyedTrees(wood.survey, *wood.land->place().trees));
  CHECK(std::ranges::all_of(cold.cell({0, 0}), [](const TreeRecord &tree) { return tree.species != 0 || tree.shape >= 3; }));
}

TEST_CASE("forest: what trees do to the ground hangs on their kind, their age, the wind and the sun, and is no disc") {
  Wood wood;
  wood.write("content/places/floor.json", R"({"name": "here", "heights": "here.height", "rock": "plain.json", "layers": [{"surface": "flat.surface"}],
    "habitat": {"latitude": 45, "wind": [270, 1]},
    "covers": [{"name": "meadow"}, {"name": "needles", "strength": 2, "moisture": [0, 9], "exposure": [0, 9], "shade": [0.9, 0.5], "litter": [1, 0.3]}],
    "trees": {"survey": "here.trees", "species": [{"layer": 100, "tree": "tree.fir", "surveyed": "needles"}, {"layer": 101, "tree": "tree.birch", "surveyed": "leaves"}]}})");
  const auto land = Land::open(wood.root / "content/places/floor.json", wood.root / "assets");
  std::vector<TreeSpecies> kinds{species("tree.fir"), species("tree.birch")};
  kinds[0].shades = 0.9f;
  kinds[0].sheds = 1.0f;
  kinds[1].shades = 0.4f;
  kinds[1].sheds = 0.1f;
  const auto one = [&](float x, float z, uint16_t height, uint16_t kind, uint8_t dead = 0) {
    const std::vector<StandingTree> trees{{.x = x, .z = z, .height = height, .width = 600, .kind = kind, .dead = dead}};
    return underTrees(*land, kinds, trees);
  };
  const uint32_t width = land->cover().farWidth(), height = land->cover().farHeight();
  const float cell = land->cover().farSpacing();
  const auto at = [&](const std::vector<uint8_t> &map, float x, float z) {
    return static_cast<int>(map[static_cast<size_t>(z / cell + 0.5f * static_cast<float>(height)) * width + static_cast<size_t>(x / cell + 0.5f * static_cast<float>(width))]);
  };
  const auto sum = [](const std::vector<uint8_t> &map) { return std::accumulate(map.begin(), map.end(), 0.0); };
  const UnderTrees fir = one(1, 1, 1500, 0);
  CHECK(at(fir.litter, 1, 1) > 200);
  CHECK(at(fir.litter, 25, 25) == 0);
  double east = 0, west = 0, north = 0, south = 0;
  for (float a = -20; a <= 20; a += cell) {
    for (float b = cell; b <= 20; b += cell) {
      east += at(fir.litter, 1 + b, 1 + a);
      west += at(fir.litter, 1 - b, 1 + a);
      north += at(fir.shade, 1 + a, 1 - b);
      south += at(fir.shade, 1 + a, 1 + b);
    }
  }
  CHECK(east > 1.1 * west);   // the wind blows from there
  CHECK(north > 1.2 * south); // the sun stands in the south
  CHECK(sum(one(1, 1, 300, 0).litter) < 0.3 * sum(fir.litter));      // too young for a floor of its own
  CHECK(sum(one(1, 1, 1500, 1).litter) < 0.3 * sum(fir.litter));     // a birch
  CHECK(sum(one(1, 1, 1500, 0, 1).shade) < 0.3 * sum(fir.shade));    // a dead one: light, and still its needles
  CHECK(sum(one(1, 1, 1500, 0, 1).litter) > 0.4 * sum(fir.litter));
  CHECK(underTrees(*land, kinds, {}).shade.empty());
  std::vector<TreeSpecies> unseen = kinds;
  unseen[0].model.clear(); // it has its place, but nobody sees it
  const std::vector<StandingTree> there{{.x = 1, .z = 1, .height = 1500, .width = 600, .kind = 0}};
  CHECK(sum(underTrees(*land, unseen, there).litter) == 0);

  CHECK(land->cover().plants().at(1, 1).of[1] < 0.05f); // nobody has said so yet
  land->growUnder(fir);
  CHECK(land->cover().plants().at(1, 0).of[1] > 0.6f);
  CHECK(land->cover().plants().at(25, 25).of[1] < 0.05f);
}

TEST_CASE("forest: two trees with one name, or one nobody knows, are errors") {
  Wood wood;
  wood.survey.trees.push_back(wood.survey.trees.front());
  wood.survey.trees.back().kind = wood.survey.trees.front().kind = 0;
  CHECK_THROWS_WITH(wood.forest(), doctest::Contains("share a name"));
  Wood unknown;
  unknown.survey.kinds = {"needles", "palms"};
  std::erase_if(unknown.survey.trees, [](const StandingTree &tree) { return tree.kind > 1; });
  CHECK_THROWS_WITH(unknown.forest(), doctest::Contains("leaves"));
}

TEST_CASE("forest: a survey is read as it was written, and a broken file is an error that names it") {
  const Wood wood;
  const std::filesystem::path file = wood.root / "assets/here.trees";
  writeTreeSurvey(wood.survey, file);
  const TreeSurvey read = readTreeSurvey(file);
  CHECK(read.kinds == wood.survey.kinds);
  CHECK(read.source == wood.survey.source);
  REQUIRE(read.trees.size() == wood.survey.trees.size());
  CHECK(std::memcmp(read.trees.data(), wood.survey.trees.data(), read.trees.size() * sizeof(StandingTree)) == 0);
  CHECK(read.squares.at(0).has(0, 0));
  CHECK_FALSE(read.squares.at(0).has(0, 100));
  std::filesystem::resize_file(file, std::filesystem::file_size(file) - 1);
  CHECK_THROWS_WITH(readTreeSurvey(file), doctest::Contains("here.trees"));
  wood.write("assets/here.trees", "MTRS");
  CHECK_THROWS_WITH(readTreeSurvey(file), doctest::Contains("not a tree survey"));
  CHECK_THROWS(readTreeSurvey(wood.root / "assets/none.trees"));
}

TEST_CASE("forest: opened from a place with its species' files; mistakes name the file") {
  const Wood wood;
  const std::filesystem::path place = wood.root / "content/places/wood.json";
  std::filesystem::create_directories(wood.root / "content/trees");
  const auto tree = [&](const std::string &id, const std::string &more) {
    wood.write("content/trees/" + id + ".json", R"({"id": ")" + id + R"(", "model": "a.tree", "shapes": [{"name": "one"}], )" + more + R"("origin": {"from": "own", "licence": "own"}})");
  };
  tree("tree.fir", "");
  CHECK_THROWS_WITH(Forest::open(wood.land, place), doctest::Contains("tree.birch"));
  tree("tree.silver-birch", R"("was": ["tree.birch"], )");
  writeTreeSurvey(wood.survey, wood.root / "assets/here.trees");
  const auto forest = Forest::open(wood.land, place);
  REQUIRE(forest);
  CHECK(forest->species().at(1).id == "tree.silver-birch");
  tree("tree.fir", R"("stretch": [2, 1], )");
  CHECK_THROWS_WITH(Forest::open(wood.land, place), doctest::Contains("tree.fir.json"));
  // A tree's number is one of the place's: a stone can't have it too.
  std::string clash = R"({"name": "here", "heights": "here.height", "rock": "plain.json", "layers": [{"surface": "flat.surface"}],
    "stands": [{"layer": 100, "kind": "stone"}], "trees": {"survey": "here.trees", "species": [{"layer": 100, "tree": "tree.fir", "surveyed": "needles"}]}})";
  wood.write("content/places/clash.json", clash);
  CHECK_THROWS_WITH(Land::open(wood.root / "content/places/clash.json", wood.root / "assets"), doctest::Contains("layer 100"));
  CHECK(Forest::open(test::Meadow().land, place) == nullptr); // a place without trees
}
