#pragma once

// Scanned surfaces: squares of real ground or rock that repeat without a seam.

#include <meridian/math/vec3.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace meridian {

// Linear colour, and height in metres. File: "MSF1", texels along a side (uint32, a power
// of two), metres along a side (float), then four floats a texel, from the top left.
struct SurfaceTexel {
  float r = 0, g = 0, b = 0, height = 0;
};
struct SurfaceScan {
  uint32_t size = 0;
  float metres = 0.0f;
  std::vector<SurfaceTexel> texels;
};
SurfaceScan loadSurfaceScan(const std::filesystem::path &path);
Vec3 meanColour(const std::vector<SurfaceTexel> &texels);
// What grows on it becomes bare: 1 all of it, 0 nothing.
void takePlantsOut(SurfaceScan &scan, float share);
// Light that was left in its colour: what of its brightness follows its slopes goes, and
// the shade in its hollows.
void takeLightOut(SurfaceScan &scan, float share);
// Gives it another colour on average: light and dark stay, tints calm down a little.
void takeColour(SurfaceScan &scan, Vec3 colour);
// Three box blurs along both sides of a square that wraps around, `reach` texels each way.
void blurWrapped(std::vector<float> &values, int size, int reach);

// The same square halved again and again, for looking at it from any distance.
class SurfaceLevels {
public:
  SurfaceLevels() = default;
  SurfaceLevels(std::vector<SurfaceTexel> texels, uint32_t size, float metres);
  // u and v in metres, v down the picture; `cell`: how far apart the samples are.
  SurfaceTexel at(float u, float v, float cell) const;
  uint32_t size() const { return size_; }
  float metres() const { return metres_; }
  const std::vector<std::vector<SurfaceTexel>> &levels() const { return levels_; }

private:
  uint32_t size_ = 0;
  float metres_ = 1.0f;
  std::vector<std::vector<SurfaceTexel>> levels_;
};

// Colour and direction for the GPU: must match RockTexel in common.glsl.
struct RockTexel {
  uint32_t colour = 0; // square roots of the linear reflectance, unorm8; last half of `shade`
  uint32_t normal = 0; // octahedral, two snorm16
};
uint32_t packRockNormal(Vec3 normal);
Vec3 unpackRockNormal(uint32_t packed);
uint32_t packRockColour(Vec3 colour, float shade);
// The same with heights, as halves: red green, blue height.
// `from`: the finest level that is taken.
std::vector<std::array<uint32_t, 2>> surfaceHalves(const SurfaceLevels &surface, size_t from = 0);
// Every level after the other from the finest. Normals: x and y along u and v, z out.
std::vector<RockTexel> surfaceTexels(const SurfaceLevels &surface, size_t from = 0);

} // namespace meridian
