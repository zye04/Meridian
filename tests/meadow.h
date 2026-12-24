#pragma once

// A small place for tests: rolling land, large pointed stones, and grass that keeps off them.

#include <meridian/terrain/solid_ground.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

namespace meridian::test {

// Gently rolling land with large stones, and grass that keeps off them.
struct Meadow {
  std::filesystem::path root = std::filesystem::temp_directory_path() / ("meridian-meadow-" + std::to_string(getpid()));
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

inline SolidGround solidGround(const Meadow &meadow) {
  KindShape stone, grass;
  stone.shapes.push_back({{{-0.5f, 0, -0.5f}, {0.5f, 0, -0.5f}, {0, 0, 0.5f}, {0, 1, 0}}, {0, 1, 3, 1, 2, 3, 2, 0, 3, 0, 2, 1}, 0.0f, 1.0f, 0.6f});
  stone.radius = 0.6f;
  grass.radius = 0.2f;
  return SolidGround(meadow.land, {stone, grass});
}

} // namespace meridian::test
