#include <meridian/terrain/stands.h>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <tuple>
#include <unistd.h>

using namespace meridian;

namespace {

using Square = std::tuple<size_t, int32_t, int32_t>;

// Gently rolling land with large stones, and grass that keeps off them.
struct Meadow {
  std::filesystem::path root = std::filesystem::temp_directory_path() / ("meridian-stands-test-" + std::to_string(getpid()));
  std::shared_ptr<const Land> land;
  Meadow() {
    for (const char *folder : {"content/kinds", "content/rocks", "content/places", "assets"}) {
      std::filesystem::create_directories(root / folder);
    }
    write("content/rocks/plain.json", R"({"scan": "flat.surface"})");
    write("content/kinds/stone.json", R"({"id": "stone", "model": "s.gltf", "size": [1, 3], "solid": true, "origin": {"from": "own", "licence": "own"}})");
    write("content/kinds/grass.json", R"({"id": "grass", "model": "g.gltf", "origin": {"from": "own", "licence": "own"}})");
    write("content/places/here.json", R"({"name": "here", "heights": "here.height", "rock": "plain.json", "layers": [{"surface": "flat.surface"}],
      "stands": [{"layer": 3, "kind": "stone", "every": 5, "often": 0.5}, {"layer": 8, "kind": "grass", "every": 0.8, "often": 0.6, "by": "stone", "beside": 0.5}]})");
    std::ofstream scan(root / "assets/flat.surface", std::ios::binary);
    const uint32_t size = 64;
    const float metres = 1.0f, texel[4] = {0.2f, 0.15f, 0.1f, 0.0f};
    scan.write("MSF1", 4).write(reinterpret_cast<const char *>(&size), 4).write(reinterpret_cast<const char *>(&metres), 4);
    for (uint32_t i = 0; i < size * size; ++i) {
      scan.write(reinterpret_cast<const char *>(texel), sizeof(texel));
    }
    scan.close();
    std::vector<float> heights(128 * 128);
    for (size_t k = 0; k < heights.size(); ++k) {
      heights[k] = 100.0f + 2.0f * std::sin(0.1f * static_cast<float>(k % 128)) * std::cos(0.07f * static_cast<float>(k / 128));
    }
    saveHeightfield(quantizeHeightfield(heights, 128, 128, 2.0f), root / "assets/here.height");
    land = Land::open(root / "content/places/here.json", root / "assets");
  }
  ~Meadow() {
    land.reset();
    std::filesystem::remove_all(root);
  }
  void write(const std::string &name, const std::string &text) const { std::ofstream(root / name) << text; }
};

} // namespace

TEST_CASE("stands: cells side by side hold what the whole does, each thing once") {
  const Meadow meadow;
  const Stands stands(meadow.land, {0.6f, 0.2f});
  for (const size_t kind : {0, 1}) {
    std::set<Square> whole, parts;
    size_t taken = 0;
    stands.within(kind, -64, -64, 64, 64, [&](const Standing &one) { whole.insert({one.kind, one.i, one.j}); });
    for (float z = -64; z < 64; z += 32) {
      for (float x = -64; x < 64; x += 32) {
        stands.within(kind, x, z, x + 32, z + 32, [&](const Standing &one) {
          CHECK(one.x >= x);
          CHECK(one.x < x + 32);
          parts.insert({one.kind, one.i, one.j});
          ++taken;
        });
      }
    }
    CHECK(whole.size() > 100);
    CHECK(parts == whole);
    CHECK(taken == whole.size());
  }
}

TEST_CASE("stands: a square always holds the same") {
  const Meadow meadow;
  const Stands a(meadow.land, {0.6f, 0.2f}), b(meadow.land, {0.6f, 0.2f});
  for (int32_t i = -10; i < 10; ++i) {
    const auto one = a.at(0, i, 3), again = b.at(0, i, 3);
    REQUIRE(one.has_value() == again.has_value());
    if (one) {
      CHECK(one->x == again->x);
      CHECK(one->size == again->size);
      CHECK(one->size >= 1.0f);
      CHECK(one->size <= 3.01f);
      CHECK(one->own() < 1u << 24);
      CHECK(one->own() == again->own());
    }
  }
}

TEST_CASE("stands: nothing grows under a large stone, and nothing stands off the land") {
  const Meadow meadow;
  const Stands stands(meadow.land, {0.6f, 0.2f});
  std::vector<Standing> stones;
  stands.within(0, -64, -64, 64, 64, [&](const Standing &one) { stones.push_back(one); });
  size_t under = 0;
  stands.within(1, -60, -60, 60, 60, [&](const Standing &one) {
    for (const Standing &stone : stones) {
      under += std::hypot(one.x - stone.x, one.z - stone.z) < 0.7f * 0.6f * stone.size ? 1 : 0;
    }
  });
  CHECK(under == 0);
  size_t off = 0;
  stands.within(0, -400, -400, 400, 400, [&](const Standing &one) { off += std::abs(one.x) > 128 || std::abs(one.z) > 128 ? 1 : 0; });
  CHECK(off == 0);
}
