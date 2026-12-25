#include <meridian/terrain/land.h>
#include <meridian/terrain/place.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace meridian;

namespace {

// A content folder and the assets it names, for one test.
struct World {
  std::filesystem::path root = std::filesystem::temp_directory_path() / ("meridian-place-test-" + std::to_string(getpid()));
  World() {
    for (const char *folder : {"content/kinds", "content/rocks", "content/places", "assets"}) {
      std::filesystem::create_directories(root / folder);
    }
    write("content/rocks/plain.json", R"({"scan": "flat.surface"})");
    kind("stone.block", R"("size": [1, 4], "solid": true, )");
    kind("plant.grass", R"("was": ["plant.gras"], "sway": 0.8, )");
  }
  ~World() { std::filesystem::remove_all(root); }
  void write(const std::string &name, const std::string &text) const { std::ofstream(root / name) << text; }
  void kind(const std::string &id, const std::string &more) const {
    write("content/kinds/" + id + ".json", R"({"id": ")" + id + R"(", "model": ")" + id + R"(.gltf", )" + more + R"("origin": {"from": "own", "licence": "own"}})");
  }
  std::filesystem::path place(const std::string &stands) const {
    write("content/places/here.json", R"({"name": "here", "heights": "here.height", "rock": "plain.json", "start": [1, 2, 3, 0.5, 0], "layers": [{"surface": "flat.surface"}], "stands": [)" + stands + "]}");
    return root / "content/places/here.json";
  }
  GroundRecipe ground(const std::string &stands) const { return groundOf(readPlace(place(stands)), readKinds(root / "content/kinds")); }
};

} // namespace

TEST_CASE("place: a kind says what a thing is, the place where it stands") {
  const World world;
  const GroundRecipe ground = world.ground(R"({"layer": 4, "kind": "stone.block", "every": 6.5, "debris": [0.2, 0.6, 9, 10]}, {"layer": 2, "kind": "plant.grass", "by": "stone.block", "beside": 0.8})");
  REQUIRE(ground.stands.size() == 2);
  CHECK(ground.stands[0].layer == 4);
  CHECK(ground.stands[0].name == "stone.block");
  CHECK(ground.stands[0].models == "stone.block.gltf");
  CHECK(ground.stands[0].size[1] == 4.0f);
  CHECK(ground.stands[0].solid);
  CHECK(ground.stands[0].every == 6.5f);
  CHECK(ground.stands[0].debris[1] == 0.6f);
  CHECK(ground.stands[1].by == "stone.block");
  CHECK(ground.stands[1].sway == 0.8f);
  CHECK_FALSE(ground.stands[1].solid);
}

TEST_CASE("place: a kind is found by what it was called before") {
  const World world;
  CHECK(world.ground(R"({"layer": 0, "kind": "plant.gras"})").stands[0].name == "plant.grass");
}

TEST_CASE("place: mistakes are errors that name the place") {
  const World world;
  CHECK_THROWS_WITH(world.ground(R"({"kind": "stone.block"})"), doctest::Contains("needs a \"layer\""));
  CHECK_THROWS_WITH(world.ground(R"({"layer": 3, "kind": "stone.block"}, {"layer": 3, "kind": "plant.grass"})"), doctest::Contains("layer 3, which is another's"));
  CHECK_THROWS_WITH(world.ground(R"({"layer": 40000, "kind": "stone.block"})"), doctest::Contains("over 32767"));
  CHECK_THROWS_WITH(world.ground(R"({"layer": 0, "kind": "stone.blok"})"), doctest::Contains("no kind called stone.blok"));
  CHECK_THROWS_WITH(world.ground(R"({"layer": 0, "kind": "stone.block", "oftn": 1})"), doctest::Contains("here.json"));
  world.write("content/kinds/again.json", R"({"id": "stone.block", "model": "x.gltf", "origin": {"from": "own", "licence": "own"}})");
  CHECK_THROWS_WITH(readKinds(world.root / "content/kinds"), doctest::Contains("another kind called stone.block"));
  world.write("content/kinds/again.json", R"({"id": "stone.new", "model": "x.gltf"})");
  CHECK_THROWS_WITH(readKinds(world.root / "content/kinds"), doctest::Contains("needs an \"origin\""));
}

TEST_CASE("land: opened from a place, or bare") {
  const World world;
  std::ofstream scan(world.root / "assets/flat.surface", std::ios::binary);
  const uint32_t size = 64;
  const float metres = 1.0f, texel[4] = {0.2f, 0.15f, 0.1f, 0.0f};
  scan.write("MSF1", 4).write(reinterpret_cast<const char *>(&size), 4).write(reinterpret_cast<const char *>(&metres), 4);
  for (uint32_t i = 0; i < size * size; ++i) {
    scan.write(reinterpret_cast<const char *>(texel), sizeof(texel));
  }
  scan.close();
  const std::vector<float> heights(64 * 64, 100.0f);
  saveHeightfield(quantizeHeightfield(heights, 64, 64, 2.0f), world.root / "assets/here.height");
  const auto land = Land::open(world.place(R"({"layer": 0, "kind": "stone.block"})"), world.root / "assets", world.root / "cooked");
  CHECK(land->described());
  CHECK(land->place().start->at(1) == 2.0f);
  CHECK(land->recipe().stands.size() == 1);
  CHECK(land->heights().width == 64);
  CHECK(land->cover().causes(0, 0).steepness == doctest::Approx(0.0f));
  CHECK_FALSE(Land(Heightfield(land->heights())).described());
  // Let go while the work beside it is still under way.
  Land::open(world.root / "content/places/here.json", world.root / "assets");
}

TEST_CASE("content: every place in the repository can be read, with its kinds") {
  const std::filesystem::path content = MERIDIAN_CONTENT_DIR;
  const auto kinds = readKinds(content / "kinds");
  CHECK(kinds.size() >= 12);
  for (const auto &[id, kind] : kinds) {
    CHECK_MESSAGE(kind.origin.licence != "check", id);
  }
  for (const auto &entry : std::filesystem::directory_iterator(content / "places")) {
    const Place place = readPlace(entry.path());
    CHECK_NOTHROW(groundOf(place, kinds));
    CHECK_NOTHROW(loadRockRecipe(content / "rocks" / place.rock));
  }
}
