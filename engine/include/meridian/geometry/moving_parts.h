#pragma once

#include <meridian/geometry/mesh.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

// A plant cut into rigid parts that turn about their pivots in the wind,
// each carried by its parent. Derived from the geometry alone, so any plant
// mesh works: nothing here knows a species or an exporter's wind data.

// Model space, meters.
struct MovingPart {
  // Its index is lower than this part's; part 0 is the ground, holds nothing
  // and is its own parent.
  uint32_t parent = 0;
  // Parts of one branch share it, so the branch swings as one.
  uint32_t axis = 0;
  Vec3 pivot;
  // Unit, from the pivot to the middle of what it carries.
  Vec3 toLoad = {0.0f, 1.0f, 0.0f};
  // Radians it turns per pascal of wind pressure across toLoad.
  float compliance = 0.0f;
  // Its branch's first natural frequency (Hz).
  float frequency = 1.0f;
};

struct MovingParts {
  std::vector<MovingPart> parts;
  // Per mesh, per triangle: its part.
  std::vector<std::vector<uint16_t>> partOfTriangle;
  // Triangles a part also carries a copy of: the bark just before its cut,
  // which covers the gap that opens there when it turns.
  struct Sleeve {
    uint32_t part, mesh, triangle;
    bool operator==(const Sleeve &) const = default;
  };
  std::vector<Sleeve> sleeves;
};

// At most maxParts parts (plus the ground), the longest branches first;
// smaller ones stay part of what carries them. `foliage` per mesh: leaves
// catch wind but carry nothing.
MovingParts splitMovingParts(std::span<const MeshData> meshes, std::span<const uint8_t> foliage,
                             uint32_t maxParts);

// The cache beside a model; stale or missing gives nothing.
uint64_t movingPartsKey(std::span<const MeshData> meshes, std::span<const uint8_t> foliage,
                        uint32_t maxParts);
std::optional<MovingParts> readMovingParts(const std::filesystem::path &path, uint64_t key);
void writeMovingParts(const std::filesystem::path &path, uint64_t key, const MovingParts &parts);

} // namespace meridian
