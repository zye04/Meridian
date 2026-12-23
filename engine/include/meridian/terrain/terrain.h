#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace meridian {

// A regular grid of heights centered on the origin: east = +x, north = -z,
// sample (i, j) at x = (i - (width-1)/2) * spacing and
// z = (j - (height-1)/2) * spacing, row 0 = north edge. Heights are 16-bit
// steps: minHeight + sample * heightScale.
struct Heightfield {
  uint32_t width = 0;
  uint32_t height = 0;
  float spacing = 2.0f;
  float minHeight = 0.0f;
  float heightScale = 1.0f;
  std::vector<uint16_t> samples;

  // Height of sample (i, j), any integers: indices mirror outside the grid
  // like Vulkan's MIRRORED_REPEAT (edge sample duplicated, period 2*width).
  float sample(int64_t i, int64_t j) const;
  // Bilinear height at world (x, z), same mirroring (matches the GPU).
  float heightAt(float x, float z) const;
};

struct HeightfieldSettings { // procedural fallback
  uint32_t resolution = 2048;
  float spacing = 4.0f;
  float baseHeight = 500.0f;
  float maxHeight = 600.0f; // relief above baseHeight
  uint32_t seed = 1;
};

Heightfield generateHeightfield(const HeightfieldSettings &settings);
// Throws on a missing or malformed file.
Heightfield loadHeightfield(const std::filesystem::path &path);
void saveHeightfield(const Heightfield &field, const std::filesystem::path &path);
// Row-major heights in meters; minHeight and heightScale come from the data.
Heightfield quantizeHeightfield(std::span<const float> heights, uint32_t width,
                                uint32_t height, float spacing);

// The land's heights halved again and again, each the mean of four, for a look at it from any
// distance: the terrain's height texture has the same levels. The field itself is level 0.
class HeightLevels {
public:
  explicit HeightLevels(const Heightfield &field);
  // The land at a place without anything narrower than about two times `wide` metres, and how
  // it rises there to the east and to the south. Cubic B-splines: no creases. Must match
  // landAt() in land_make.glsl.
  struct Point {
    float height, riseX, riseZ;
  };
  Point at(float x, float z, float wide) const;
  struct Level {
    uint32_t width, height;
    std::vector<uint16_t> samples;
  };
  const std::vector<Level> &levels() const { return levels_; } // from level 1
  static constexpr uint32_t kMost = 12;

private:
  Point spline(uint32_t level, float x, float z) const;
  const Heightfield &field_;
  std::vector<Level> levels_;
};

// Min/max pyramid for culling bounds and the shadow march (Tevs 2008 maximum
// mipmaps). Level 0 texel (x, z) bounds the bilinear cell from sample (x, z)
// to (x + 1, z + 1), so level k bounds samples x * 2^k..(x + 1) * 2^k
// inclusive: the whole bilinear surface over its cells. Level k+1 texel
// (x, z) covers level-k texels 2x..2x+1, 2z..2z+1; indices are clamped to
// the grid. Level sizes are ceil(previous / 2), down to 1x1.
struct HeightPyramidLevel {
  uint32_t width, height;
  std::vector<uint32_t> minMax; // min | max << 16
};
std::vector<HeightPyramidLevel> buildHeightPyramid(const Heightfield &field);

} // namespace meridian
