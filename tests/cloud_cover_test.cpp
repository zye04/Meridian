#include <doctest/doctest.h>

#include <meridian/sky/cloud_cover.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace meridian;

namespace {

const std::vector<float> kCovers{0.17f, 0.3f, 0.56f, 0.86f, 1.0f};
constexpr float kBlock = 6400.0f;
constexpr uint32_t kAll = 31;

uint32_t now(const CloudTile &tile) { return tile.skies & 15u; }
uint32_t before(const CloudTile &tile) { return tile.skies >> 4 & 15u; }

float share(const CloudCover &cover, uint32_t sky) {
  uint32_t count = 0;
  for (const CloudTile &tile : cover.tiles()) {
    count += now(tile) == sky ? 1u : 0u;
  }
  return static_cast<float>(count) / static_cast<float>(cover.tiles().size());
}

float meanCover(const CloudCover &cover) {
  float sum = 0.0f;
  for (uint32_t i = 0; i < kCovers.size(); ++i) {
    sum += kCovers[i] * share(cover, i);
  }
  return sum;
}

CloudCover settled(float asked, const CloudSpread &spread = {}, uint32_t seed = 1) {
  CloudCover cover(seed, kBlock, kCovers, 0);
  cover.update({}, [&](Vec3) { return asked; }, spread, 0.0, 0);
  return cover;
}

} // namespace

TEST_CASE("cloud cover: as much lies over the land as the weather asks for") {
  for (const float asked : {0.1f, 0.2f, 0.42f, 0.72f, 0.95f}) {
    for (const float strength : {0.0f, 1.0f}) {
      CAPTURE(asked);
      CAPTURE(strength);
      CloudSpread spread;
      spread.strength = strength;
      CHECK(meanCover(settled(asked, spread)) == doctest::Approx(asked).epsilon(0.12));
    }
  }
}

TEST_CASE("cloud cover: over land that draws them clouds never leave a gap") {
  CloudSpread spread;
  float least = 1.0f, leastByChance = 1.0f;
  for (uint32_t seed = 1; seed <= 12; ++seed) {
    CAPTURE(seed);
    CloudCover cover(seed, kBlock, kCovers, 0);
    const auto over = [](Vec3 at) { return std::hypot(at.x, at.z) < 12000.0f ? 1.0f : 0.0f; };
    cover.update({}, [](Vec3) { return 0.35f; }, spread, 0.0, 0, over);
    const std::vector<float> values(kCovers.begin(), kCovers.end());
    const float here = cover.mean({}, values, 6000.0f);
    CHECK(here > 0.25f);
    CloudCover chance(seed, kBlock, kCovers, 0);
    chance.update({}, [](Vec3) { return 0.35f; }, spread, 0.0, 0);
    least = std::min(least, here);
    leastByChance = std::min(leastByChance, chance.mean({}, values, 6000.0f));
  }
  CHECK(leastByChance < 0.15f); // the gap there may be otherwise
  CHECK(least > 2.0f * leastByChance);
}

TEST_CASE("cloud cover: a few kinds of sky still make up the cover asked for") {
  // The game's own low skies (presets/skies.json), three of them in memory.
  const std::vector<float> covers{0.2f, 0.3f, 0.38f, 0.86f, 1.0f};
  for (const float strength : {0.0f, 1.0f}) {
    for (const float asked : {0.1f, 0.25f, 0.42f, 0.5f, 0.6f, 0.72f, 0.93f}) {
      CAPTURE(strength);
      CAPTURE(asked);
      CloudSpread spread;
      spread.strength = strength;
      CloudCover cover(1, kBlock, covers, 0);
      cover.update({}, [&](Vec3) { return asked; }, spread, 0.0, 0);
      CHECK(std::popcount(cover.kinds()) <= 3);
      float mean = 0.0f;
      for (uint32_t i = 0; i < covers.size(); ++i) {
        mean += covers[i] * share(cover, i);
      }
      CHECK(std::abs(mean - asked) < 0.05f);
    }
  }
}

TEST_CASE("cloud cover: a clear sky is clear and a full one full everywhere") {
  CHECK(share(settled(0.0f), kNoSky) == 1.0f);
  CHECK(settled(0.0f).kinds() == 0);
  CHECK(settled(0.0f).shown() == 0);
  CHECK(share(settled(1.0f), 4) == 1.0f);
  CHECK(settled(1.0f).shown() == 16);
}

TEST_CASE("cloud cover: thick and clear stretches are wider than a tile") {
  // How alike neighbours are, against tiles far apart.
  CloudSpread spread;
  spread.strength = 1.5f;
  const CloudCover cover = settled(0.4f, spread);
  const auto held = [&](uint32_t x, uint32_t z) {
    const uint32_t sky = now(cover.tiles()[z % kCloudTiles * kCloudTiles + x % kCloudTiles]);
    return sky == kNoSky ? 0.0f : kCovers[sky];
  };
  const auto differ = [&](uint32_t apart) {
    float sum = 0.0f;
    for (uint32_t z = 0; z < kCloudTiles; ++z) {
      for (uint32_t x = 0; x < kCloudTiles; ++x) {
        sum += std::abs(held(x, z) - held(x + apart, z));
      }
    }
    return sum;
  };
  CHECK(differ(1) < 0.85f * differ(20));
}

TEST_CASE("cloud cover: no more kinds of sky in memory than allowed, the likeliest ones") {
  CloudSpread spread;
  spread.kinds = 2;
  const CloudCover cover = settled(0.42f, spread);
  CHECK(std::popcount(cover.kinds()) == 2);
  CHECK((cover.shown() & ~cover.kinds()) == 0);
  // Near what was asked for all the same.
  CHECK(meanCover(cover) == doctest::Approx(0.42f).epsilon(0.2));
}

TEST_CASE("cloud cover: new weather sweeps in once its sky is there") {
  CloudSpread spread;
  spread.strength = 0.0f;
  spread.change = 100.0f;
  CloudCover cover(3, kBlock, kCovers, 0);
  float asked = 0.17f;
  const auto wanted = [&](Vec3) { return asked; };
  cover.update({}, wanted, spread, 0.0, 0);
  REQUIRE(share(cover, 0) == 1.0f);
  asked = 1.0f;
  double t = 0.0;
  for (int i = 0; i < 70; ++i) { // not loaded
    cover.update({}, wanted, spread, t += 1.0, 1);
  }
  CHECK(cover.kinds() == 16);
  CHECK(share(cover, 0) == 1.0f);
  for (int i = 0; i < 33; ++i) {
    cover.update({}, wanted, spread, t += 1.0, kAll);
  }
  CHECK(share(cover, 4) == 1.0f);
  CHECK(cover.shown() == 17); // the old one still leaves
  CHECK(before(cover.tiles()[0]) == 0);
  for (int i = 0; i < 110; ++i) {
    cover.update({}, wanted, spread, t += 1.0, kAll);
  }
  CHECK(cover.shown() == 16);
  CHECK((cover.tiles()[0].skies >> 16) == 65535);
  // Somewhere else or at another time there is nothing to sweep over.
  asked = 0.17f;
  cover.restart();
  cover.update({}, wanted, spread, 5.0, 0);
  CHECK(cover.kinds() == 1);
  CHECK(cover.shown() == 1);
}

TEST_CASE("cloud cover: a tile takes the weather of the place it lies at, near the camera") {
  // Overcast east of the camera, clear west of it, 1000 km from the origin.
  CloudCover cover(5, kBlock, kCovers, 0);
  const CloudCover::Place place{{12345.0f, 6789.0f}, {1.0e6f, 0.0f, -3.0e5f}};
  cover.update(place, [&](Vec3 at) { return at.x > place.camera.x ? 1.0f : 0.0f; }, {}, 0.0, 0);
  CHECK(share(cover, 4) == doctest::Approx(0.5f).epsilon(0.05));
  CHECK(share(cover, kNoSky) == doctest::Approx(0.5f).epsilon(0.05));
  const std::vector<float> one(kCovers.size(), 1.0f);
  CHECK(cover.mean(place, one, 50000.0f) == doctest::Approx(0.5f).epsilon(0.1));
  auto east = place;
  east.camera.x += 80000.0f;
  CHECK(cover.mean(east, one, 40000.0f) == doctest::Approx(1.0f));
}

TEST_CASE("cloud cover: skies are named from where the family starts, and must be in order") {
  CloudCover cover(1, kBlock, {0.5f}, 7);
  cover.update({}, [](Vec3) { return 1.0f; }, {}, 0.0, 0);
  CHECK(now(cover.tiles()[0]) == 7);
  CHECK(cover.shown() == 1);
  CHECK_THROWS_AS(CloudCover(1, kBlock, {0.5f, 0.2f}, 0), std::invalid_argument);
  CHECK_THROWS_AS(CloudCover(1, kBlock, {0.0f, 0.2f}, 0), std::invalid_argument);
  CHECK_THROWS_AS(CloudCover(1, kBlock, {}, 0), std::invalid_argument);
  CHECK_THROWS_AS(CloudCover(1, kBlock, kCovers, 12), std::invalid_argument);
}

TEST_CASE("cloud cover: a centred sky lies with about the same point on every corner") {
  CloudCover cover(1, kBlock, {1.0f}, 0);
  cover.centre(0.25f, 0.9f);
  const float side = cover.side() / kBlock;
  for (const uint32_t i : {0u, 1u, 70u, 71u, 3000u}) {
    const uint32_t shift = cover.tiles()[i].shift;
    const float x = static_cast<float>(i % kCloudTiles) * side + static_cast<float>(shift & 0xffffu) / 65536.0f;
    const float z = static_cast<float>(i / kCloudTiles) * side + static_cast<float>(shift >> 16) / 65536.0f;
    CHECK(std::abs(x - std::floor(x) - 0.25f) < 0.051f);
    CHECK(std::abs(z - std::floor(z) - 0.9f) < 0.051f);
  }
}

TEST_CASE("cloud families: read from a file, fewest clouds first, found from its folder") {
  const std::filesystem::path file = std::filesystem::temp_directory_path() / "meridian_cloud_families.json";
  const auto write = [&](const std::string &text) { std::ofstream(file) << text; };
  write(R"({"folder": "skies", "high": [{"sky": "cirrus", "cover": 0.5}],
            "low": [{"sky": "many", "cover": 1.0}, {"sky": "few", "cover": 0.2}]})");
  const std::vector<CloudFamily> families = loadCloudFamilies(file);
  REQUIRE(families.size() == 2);
  CHECK(families[0].height == CloudHeight::Low);
  REQUIRE(families[0].skies.size() == 2);
  CHECK(families[0].skies[0].path == file.parent_path() / "skies" / "few");
  CHECK(families[0].skies[1].cover == 1.0f);
  CHECK(families[1].height == CloudHeight::High);
  for (const char *bad : {R"({"folder": "a"})", R"({"low": [{"sky": "x", "cover": 0}]})",
                          R"({"low": [{"cover": 0.5}]})", R"({"lowest": []})", "{"}) {
    CAPTURE(bad);
    write(bad);
    CHECK_THROWS_AS(loadCloudFamilies(file), std::runtime_error);
  }
  std::filesystem::remove(file);
  CHECK_THROWS_AS(loadCloudFamilies(file), std::runtime_error);
}

TEST_CASE("cloud cover: every corner knows how far off the nearest sky is") {
  // One line of sky across the land, along x through the camera.
  CloudCover cover(9, kBlock, {1.0f}, 0);
  const float side = cover.side();
  cover.update({}, [&](Vec3 at) { return std::abs(at.z) < 0.4f * side ? 1.0f : 0.0f; }, {}, 0.0, 0);
  const auto away = [&](uint32_t x, uint32_t z) {
    return static_cast<float>(cover.tiles()[z * kCloudTiles + x].skies >> 8 & 255u) / 16.0f;
  };
  for (const uint32_t x : {0u, 13u, 70u}) {
    CHECK(away(x, 0) == 0.0f);
    CHECK(away(x, 1) == 1.0f);
    CHECK(away(x, 5) == 5.0f);
    CHECK(away(x, 70) == 1.0f); // the plane repeats
    CHECK(away(x, 35) == 15.0f); // as far as it looks
  }
}
