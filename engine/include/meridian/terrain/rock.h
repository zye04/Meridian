#pragma once

// Bare rock as real relief (docs/history/designs/2026-12-23-terrain-and-ground.md, "No scan
// is ever big enough"): beds, cracks and blocks made by a recipe, each block wearing
// its own piece of a scanned surface. What rock, which scan and where it stands are
// data; nothing here knows any of them. Everything depends on place alone: any part
// can be made at any time and at any fineness, and comes out the same.

#include <meridian/math/vec3.h>
#include <meridian/terrain/surface_scan.h>
#include <meridian/terrain/terrain.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace meridian {

// How a kind of layered rock is built. Lengths in metres, angles as slopes.
struct RockRecipe {
  std::string scan; // the surface it wears, a file beside the recipe
  std::array<float, 2> dip{0.05f, 0.0f}; // how the beds rise to the east and to the south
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
  std::array<float, 3> colour{};     // linear, on average; none: the scan's own
};

RockRecipe loadRockRecipe(const std::filesystem::path &path);

struct RockPoint {
  float depth = 0.0f; // out of the face, m
  Vec3 colour;        // linear reflectance
  float shade = 1.0f; // of that the rock's own part, without the scan's: its brightness
};

// A face of rock as deep as its place says: x along it, y up, both in metres.
class RockFace {
public:
  // Beds are made from `bottom` to `top`: altitudes, before they are tilted.
  RockFace(RockRecipe recipe, const SurfaceScan &scan, float bottom, float top);

  // The last block's piece of the scan, kept between neighbouring points. One a thread.
  struct Memory {
    uint32_t block = 0;
    float u = 0, v = 0, width = -1;
  };
  // How the beds lie on one plane: how they rise along it, and how much where x is 0.
  struct Tilt {
    float along = 0, there = 0;
  };
  // `y`: the altitude. `cell`: the distance between points; nothing finer is put in.
  RockPoint at(float x, float y, Tilt tilt, float cell, Memory &memory) const;
  // Across the beds: what altitude a place would have if they lay level.
  float bedHeight(float x, float y, float z) const { return y - recipe_.dip[0] * x - recipe_.dip[1] * z; }
  // Their average over `half` to both sides: colour over the mean, and how far out they stand.
  struct Band {
    Vec3 tint;
    float back;
  };
  Band band(float bedHeight, float half) const;
  std::array<float, 2> dip() const { return recipe_.dip; }
  // For land_make.glsl: the recipe, 8 floats a bed (bottom, thickness, back, thin, tint, 0),
  // and the table of what catches the eye.
  const RockRecipe &recipe() const { return recipe_; }
  std::vector<std::array<float, 8>> bedTable() const;
  const std::vector<float> &loudTable() const { return loud_; }
  static constexpr uint32_t loudSize() { return kLoud; }
  float bottom() const { return beds_.front().bottom; }
  float top() const { return beds_.back().bottom + beds_.back().thickness; }
  Vec3 meanColour() const { return mean_; }
  // The scan's fine surface by itself, as the sides of blocks wear it.
  const SurfaceLevels &worn() const { return worn_; }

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
  SurfaceLevels worn_;
  static constexpr uint32_t kLoud = 256;
  std::vector<float> loud_; // what catches the eye in it, summed over a table of 2 x 2 squares
  std::vector<Bed> beds_;
  std::vector<std::array<double, 4>> bandSums_; // up to each bed's bottom: thickness times tint, times back
};

// A recipe's rock with beds through the whole land: the same wherever it is asked for.
std::unique_ptr<RockFace> landRock(const Heightfield &land, const std::filesystem::path &recipe);

// One square of the walls that steep land stands behind: planes that look one of eight ways,
// cut into blocks fixed in the world, so that neighbours go on in each other.
struct RockWall {
  static constexpr float kSize = 65.536f; // along, up and out, m: finest cells times 64 times a power of two
  static constexpr int kWays = 8;
  int way = 0; // looks to angle way / 8 of a turn, from x to z
  int along = 0, up = 0, out = 0;
  auto operator<=>(const RockWall &) const = default;
};

// The land's own shape there as depth over the wall's plane, and how much of it is bare
// rock that looks this way (0 to 1).
class RockSheet {
public:
  RockSheet(const Heightfield &land, const RockWall &wall, std::array<float, 2> steepness);
  struct Point {
    float depth, bare;
  };
  Point at(float x, float y) const; // from the wall's middle
  // For land_tile.comp: depth in 22 bits from -64 to 64 m, how bare in 10.
  std::vector<uint32_t> texels() const;
  static constexpr uint32_t texelCount() { return static_cast<uint32_t>(kSamples) * kSamples; }

  Vec3 middle, along, out; // `along` x up = `out`

  // These must match land_tile.comp.
  static constexpr float kSpacing = 0.512f;
  static constexpr int kAround = 14; // samples beyond its edges: neighbours smooth alike

private:
  static constexpr int kSamples = static_cast<int>(RockWall::kSize / kSpacing + 0.5f) + 2 * kAround + 1;
  std::vector<Point> points_;
};

} // namespace meridian
