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
  static inline int made = 0;
  std::filesystem::path root = std::filesystem::temp_directory_path() / ("meridian-meadow-" + std::to_string(getpid()) + "-" + std::to_string(++made)); // each its own: two may live at once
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

// The highest of the ground at a place; -1e9 where there is none.
inline float standOn(const GroundPiece &piece, float x, float z) {
  float best = -1e9f;
  for (size_t t = 0; t < piece.indices.size(); t += 3) {
    const Vec3 a = piece.from + piece.places[piece.indices[t]], b = piece.from + piece.places[piece.indices[t + 1]], c = piece.from + piece.places[piece.indices[t + 2]];
    const float whole = (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
    if (std::abs(whole) < 1e-9f) {
      continue;
    }
    const float v = ((x - a.x) * (c.z - a.z) - (c.x - a.x) * (z - a.z)) / whole, w = ((b.x - a.x) * (z - a.z) - (x - a.x) * (b.z - a.z)) / whole;
    if (v >= -1e-4f && w >= -1e-4f && v + w <= 1.0001f) {
      best = std::max(best, a.y + v * (b.y - a.y) + w * (c.y - a.y));
    }
  }
  return best;
}

} // namespace meridian::test
