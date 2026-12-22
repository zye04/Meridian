#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace meridian {

// Clouds grown ahead of time by tools/clouds (simulate, then pack.py): how
// much light each cell of a block of air blocks. The block repeats sideways.
// Only air that holds cloud is stored, as bricks of kCloudBrickCells^3 cells
// with one more sample per axis, which repeats the neighbour's first.
constexpr uint32_t kCloudBrickCells = 8;
constexpr uint32_t kCloudBrickSamples = kCloudBrickCells + 1;
constexpr uint32_t kCloudBrickBytes = kCloudBrickSamples * kCloudBrickSamples * kCloudBrickSamples;
constexpr uint32_t kMaxCloudLevels = 4;
// Set in an index entry whose brick holds no cloud; the low bits then say how
// many bricks away the nearest one is, along any axis or diagonal.
constexpr uint32_t kCloudBrickClear = 0x80000000u;

// Each level halves the detail of the one before. Must match CloudLevel in
// cloud_volume.glsl.
struct CloudVolumeLevel {
  // Bricks along x and z, and up.
  uint32_t across = 0;
  uint32_t up = 0;
  // Its first index entry (x fastest, then z, then up) and its bricks.
  uint32_t first = 0;
  uint32_t bricks = 0;
  // Cell size (m), sideways and up.
  float cell = 0.0f;
  float cellUp = 0.0f;
};

struct CloudVolume {
  // The largest extinction (1/m); a sample's byte is the square root of its
  // share of it.
  float peak = 0.0f;
  // The share of the sun's light the clouds keep from the ground, on average.
  float shade = 0.0f;
  std::vector<CloudVolumeLevel> levels;
  std::vector<uint32_t> index;
  std::vector<uint8_t> samples;

  // Size of the repeating block sideways (m).
  float size() const;
  // Lowest and highest cloudy height (m above the ground the clouds grew over).
  float bottom() const;
  float top() const;
  // Extinction (1/m) at a point (m; y up), as the shaders filter it.
  float extinction(float x, float y, float z, uint32_t level) const;
};

// Both throw std::runtime_error on anything that isn't a whole cloud file.
CloudVolume parseCloudVolume(std::span<const uint8_t> bytes);
CloudVolume loadCloudVolume(const std::filesystem::path &path);

} // namespace meridian
