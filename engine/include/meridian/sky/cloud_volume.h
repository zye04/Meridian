#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace meridian {

// Clouds grown ahead of time by tools/clouds (simulate, refine, pack): how
// much light each cell of a block of air blocks. The block repeats sideways.
// Only air that holds cloud is stored, as bricks of kCloudBrickCells^3 cells
// with one more sample before and two after along each axis, the neighbours'.
constexpr uint32_t kCloudBrickCells = 8;
constexpr uint32_t kCloudBrickSamples = kCloudBrickCells + 3;
constexpr uint32_t kCloudBrickBytes = kCloudBrickSamples * kCloudBrickSamples * kCloudBrickSamples;
constexpr uint32_t kMaxCloudLevels = 5;
// The sample where cloud begins; below it, how much clear air lacks (tools/
// clouds/pack.h). Must match kCloudZero in cloud_volume.glsl.
constexpr float kCloudZero = 64.0f / 255.0f;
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

// The wind the clouds move in when the file was grown as one of a series: its
// mean over blocks of cells (x fastest, then z, then up), relative to the block.
struct CloudWind {
  uint32_t across = 0;
  uint32_t up = 0;
  float cell = 0.0f;
  float cellUp = 0.0f;
  // Height of the lowest cell's floor (m).
  float floor = 0.0f;
  // Speed (m/s) a move of 127 stands for.
  float peak = 0.0f;
  // x, up, z and a byte for windTurbulence per cell; the file leaves that 0.
  std::vector<int8_t> moves;
};

// Marks in each cell's fourth byte (0 .. 127) how far eddies the size of a cell
// have had time to stir the air: T / (T + cell / u), where u (m/s) is what the
// wind differs by from the cells beside it and T the few minutes air spends in
// a cloud. Near 1 in cumulus, near 0 in cirrus.
void markWindTurbulence(CloudWind &wind);

struct CloudVolume {
  // The largest extinction (1/m); what a sample's byte has over kCloudZero is
  // the square root of its share of it.
  float peak = 0.0f;
  // The share of the sun's light the clouds keep from the ground, on average.
  float shade = 0.0f;
  std::vector<CloudVolumeLevel> levels;
  std::vector<uint32_t> index;
  std::vector<uint8_t> samples;
  CloudWind wind;
  // When this moment comes in its series (s).
  float seconds = 0.0f;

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
// Without the samples and the wind's moves: all that sizes a series need.
CloudVolume loadCloudVolumeIndex(const std::filesystem::path &path);

} // namespace meridian
