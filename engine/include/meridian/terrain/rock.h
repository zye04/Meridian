#pragma once

// Bare rock as real relief (docs/history/designs/2026-12-23-terrain-and-ground.md, "No scan
// is ever big enough"): beds, cracks and blocks made by a recipe, each block wearing
// its own piece of a scanned surface. What rock, which scan and where it stands are
// data; nothing here knows any of them. Everything depends on place alone: any part
// can be made at any time and at any fineness, and comes out the same.

#include <meridian/math/vec3.h>
#include <meridian/terrain/terrain.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace meridian {

// How a kind of layered rock is built. Lengths in metres, angles as slopes.
struct RockRecipe {
  std::string scan; // the surface it wears, a file beside the recipe
  float dip = 0.05f;                 // of the beds, along the face
  float bed = 0.36f, thinBed = 0.11f; // median thicknesses
  std::array<float, 2> massiveBed{1.15f, 1.9f};
  float massiveShare = 0.4f, thinShare = 0.4f;
  float lean = 0.0f;                 // of the cracks across the beds
  float longCracks = 3.6f;           // from one crack through many beds to the next
  float gullies = 0.4f, gullyDepth = 0.75f; // the share water has widened; depth over half width
  std::vector<std::array<float, 3>> faces;  // flat faces: width, height, slope between them
  float slabs = 1.0f;                // how deep fallen slabs have left the face
  float roughness = 1.0f;
  float weather = 1.0f;              // streaks of water and pale patches
  std::vector<std::array<float, 3>> bedTints{{1.0f, 1.0f, 1.0f}}, groupTints{{1.0f, 1.0f, 1.0f}};
  // What is taken from the scan: relief in forms up to `plate` wide, between two depths.
  float plate = 0.2f;
  std::array<float, 2> relief{-0.03f, 0.02f};
  float evenColour = 0.7f;           // how much of the scan's broad patches of colour goes
  float plants = 0.0f;               // 1: green in the scan becomes bare rock
};

// Where rock shows: the steep land around a point, on a face that looks one way.
struct RockStand {
  std::string recipe; // a file beside the list
  std::array<float, 3> middle{};
  std::array<float, 2> facing{0.0f, 1.0f}; // x, z
  float width = 100.0f, height = 100.0f;
};

RockRecipe loadRockRecipe(const std::filesystem::path &path);
std::vector<RockStand> loadRockStands(const std::filesystem::path &path);

// A square of scanned surface that repeats without a seam: linear colour, and height
// in metres. File: "MSF1", texels along a side (uint32), metres along a side (float),
// then four floats a texel, from the top left.
struct SurfaceTexel {
  float r = 0, g = 0, b = 0, height = 0;
};
struct SurfaceScan {
  uint32_t size = 0;
  float metres = 0.0f;
  std::vector<SurfaceTexel> texels;
};
SurfaceScan loadSurfaceScan(const std::filesystem::path &path);

struct RockPoint {
  float depth = 0.0f; // out of the face, m
  Vec3 colour;        // linear reflectance
  float shade = 1.0f; // of that the rock's own part, without the scan's: its brightness
};

// Colour and direction for the GPU: must match RockTexel in common.glsl.
struct RockTexel {
  uint32_t colour = 0; // square roots of the linear reflectance, unorm8; last half of `shade`
  uint32_t normal = 0; // octahedral, two snorm16
};
uint32_t packRockNormal(Vec3 normal);
uint32_t packRockColour(Vec3 colour, float shade);

// A face of rock as deep as its place says: x along it, y up, both in metres.
class RockFace {
public:
  // Beds are made from `bottom` to `top`.
  RockFace(RockRecipe recipe, const SurfaceScan &scan, float bottom, float top);

  // The last block's piece of the scan, kept between neighbouring points. One a thread.
  struct Memory {
    uint32_t block = 0;
    float u = 0, v = 0, width = -1;
  };
  // `cell`: the distance between points; nothing finer is put in.
  RockPoint at(float x, float y, float cell, Memory &memory) const;
  Vec3 meanColour() const { return mean_; }
  // The scan's fine surface by itself, as the sides of blocks wear it: u and v in metres.
  SurfaceTexel wear(float u, float v, float cell) const;
  // The same for the GPU, every level after the other from the finest. Normals: x and y
  // along u and v, z out of the surface.
  std::vector<RockTexel> wearTexels() const;
  uint32_t wearSize() const { return size_; }
  float wearMetres() const { return metres_; }

private:
  struct Bed {
    float bottom, thickness, back;
    bool thin;
    Vec3 tint;
  };
  float bedEdge(int bed, float x) const;
  float conspicuous(float u, float v, float width, float height) const;

  RockRecipe recipe_;
  uint32_t size_ = 0;
  float metres_ = 1.0f;
  Vec3 mean_;
  std::vector<std::vector<SurfaceTexel>> levels_; // halved again and again
  std::vector<double> eyeCatching_;               // summed over a table of 2 x 2 squares
  std::vector<Bed> beds_;
};

// The land's own shape behind a stand, as depth over a plane that looks the same way,
// and how much of it is steep enough to be bare rock (0 to 1).
class RockSheet {
public:
  RockSheet(const Heightfield &land, const RockStand &stand);
  struct Point {
    float depth, bare;
  };
  Point at(float x, float y) const; // from the stand's middle

  Vec3 middle, along, out; // `along` x up = `out`
  float width, height;

private:
  static constexpr float kSpacing = 0.5f;
  int columns_, rows_;
  std::vector<Point> points_;
};

} // namespace meridian
