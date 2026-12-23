#pragma once

// What lies where on the land, and how it looks from any distance
// (docs/history/designs/2026-12-23-terrain-and-ground.md, "Materials"). The land's own shape
// gives the causes: how steep it is, where broken rock falls and comes to rest, where
// water gathers. A recipe says which scanned surface answers to which causes; nothing
// here knows any of them. Near, a surface is laid in pieces of its scan, each turned its
// own way, and where two meet the higher grain wins; far away it is its average.

#include <meridian/terrain/rock.h>
#include <meridian/terrain/surface_scan.h>
#include <meridian/terrain/terrain.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace meridian {

// A cause's range: from the first number to the second the surface comes, from the
// third to the fourth it goes.
using CauseRange = std::array<float, 4>;
constexpr CauseRange kAnyCause{-2e9f, -1e9f, 1e9f, 2e9f};

struct GroundLayer {
  std::string surface;      // a scan, beside the rock's recipe
  float piece = 0.85f;      // how large the pieces it is laid in are, m
  float relief = 1.0f;      // times the scan's own
  float rockColour = 0.0f;  // 1: it is the rock's rubble and has its colour
  float plants = 0.0f, light = 0.0f; // the share to take out of the scan (surface_scan.h)
  std::array<float, 3> colour{}; // linear, on average; none: the scan's own
  float damp = 1.0f;        // its brightness where water gathers
  CauseRange steepness = kAnyCause; // degrees
  CauseRange debris = kAnyCause;    // fallen rock, 0 to 1
  CauseRange water = kAnyCause;     // 0 to 1
  CauseRange altitude = kAnyCause;  // m
};

struct GroundRecipe {
  std::string rock;                          // the bare rock's recipe
  std::array<float, 2> rockSteepness{45.0f, 57.0f}; // where it comes through, degrees
  std::array<float, 2> rest{24.0f, 38.0f};   // rubble rests under the first, slides on over the second
  std::vector<GroundLayer> layers;           // each lies on those before it; the first is everywhere
};
GroundRecipe loadGroundRecipe(const std::filesystem::path &path);

struct GroundPoint {
  float height = 0.0f; // over the smooth land, m
  Vec3 colour;
  float shade = 0.0f;  // as RockPoint's, where its steep sides are rock; 0: they are not
};

class GroundCover {
public:
  // `path`: the recipe. `rock`: landRock() of the one it names.
  GroundCover(const Heightfield &land, const std::filesystem::path &path, std::shared_ptr<const RockFace> rock);

  struct Causes {
    float steepness, debris, water, altitude;
  };
  Causes causes(float x, float z) const;
  // `altitude`: of the smooth land there.
  GroundPoint at(float x, float z, float altitude, float cell) const;
  // The walls bare rock stands in within `reach` of a place.
  std::vector<RockWall> wallsAround(float x, float z, float reach) const;
  std::array<float, 2> rockSteepness() const { return recipe_.rockSteepness; }

  const RockFace &rock() const { return *rock_; }
  // The land from afar: square roots of the colour of all that isn't rock (unorm8), and
  // the share of bare rock last. Row by row from the north-west, texels `farSpacing()` apart.
  std::vector<uint32_t> farColours() const;
  uint32_t farWidth() const { return width_; }
  uint32_t farHeight() const { return height_; }
  float farSpacing() const { return spacing_; }

  // For land_make.glsl: steepness (10 bits, of 90 degrees), debris and water (11 each), laid
  // out as farColours().
  std::vector<uint32_t> causeTexels() const;
  struct Layer {
    GroundLayer recipe;
    SurfaceLevels scan;
    Vec3 mean;
    float low, spread; // of its heights, m
  };
  const std::vector<Layer> &made() const { return layers_; }

private:
  static constexpr size_t kMost = 8;
  // How much of the ground each layer has, rock last. Sums to 1.
  std::array<float, kMost + 1> shares(const Causes &causes, float x, float z) const;
  float bilinear(const std::vector<float> &map, float x, float z) const;
  void flow(const std::vector<float> &heights);

  GroundRecipe recipe_;
  std::shared_ptr<const RockFace> rock_;
  std::vector<Layer> layers_;
  uint32_t width_ = 0, height_ = 0;
  float spacing_ = 2.0f;
  std::vector<float> steepness_, debris_, water_, altitude_;
};

} // namespace meridian
