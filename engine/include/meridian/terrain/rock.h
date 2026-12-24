#pragma once

// Bare rock as real relief (docs/designs/terrain-and-ground.md, "No scan
// is ever big enough"): beds, cracks and blocks made by a recipe, each block wearing
// its own piece of a scanned surface. What rock, which scan and where it stands are
// data; nothing here knows any of them. Everything depends on place alone: any part
// can be made at any time and at any fineness, and comes out the same.

#include <meridian/core/cook_store.h>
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
  // Rock of one age: what its beds are made of, by how much of it there is.
  struct Formation {
    struct Bed {
      std::array<float, 3> colour{}; // linear reflectance, measured
      float share = 1.0f;
    };
    std::string name; // for the reader
    float from = 0.0f;  // where it begins, by the height across the beds (bedHeight())
    float blend = 0.0f; // so far to both sides of that the two lie in turns
    std::vector<Bed> beds;
  };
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
  float upright = 0.75f;             // on a slope: 1: every bed breaks off sheer, 0: as the land slopes
  std::vector<std::array<float, 3>> bedTints{{1.0f, 1.0f, 1.0f}}, groupTints{{1.0f, 1.0f, 1.0f}};
  // One above the other, the lowest first; it reaches down as far as there is rock. None: one rock, in the tints above.
  std::vector<Formation> formations;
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
  float broad = 0.0f; // its large forms alone, with ledges and corners evened out: what soil lies on
  float loose = 0.0f; // 0 to 1, of its whole block: where rock ends, the loosest have gone first
};

// What a rock takes from its scan: the fine surface alone, its broad forms and patches gone.
struct RockWear {
  SurfaceScan surface;
  Vec3 mean;               // its colour
  std::vector<float> loud; // what catches the eye in it, summed over a table of 2 x 2 squares
};
RockWear wearOf(const RockRecipe &recipe, SurfaceScan scan); // some seconds, on all threads

// A face of rock as deep as its place says: x along it, y up, both in metres.
class RockFace {
public:
  // Beds are made from `bottom` to `top`: altitudes, before they are tilted.
  RockFace(RockRecipe recipe, RockWear wear, float bottom, float top);

  // The last block's piece of the scan, kept between neighbouring points. One a thread.
  struct Memory {
    uint32_t block = 0;
    float u = 0, v = 0, width = -1;
  };
  // How the beds lie on one plane: how they rise along it, and how much where x is 0. `run`: how
  // far the land behind the face goes back for every metre up; 0: a sheer face.
  struct Tilt {
    float along = 0, there = 0, run = 0;
  };
  // `y`: the altitude. `cell`: the distance between points; what is finer is there on average.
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
  static constexpr size_t loudCount() { return (2 * size_t{kLoud} + 1) * (2 * size_t{kLoud} + 1); }
  float bottom() const { return beds_.front().bottom; }
  float top() const { return beds_.back().bottom + beds_.back().thickness; }
  Vec3 meanColour() const { return mean_; }
  float meanDepth() const { return meanDepth_; } // over the whole face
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
  float meanDepth_ = 0.0f;
  SurfaceLevels worn_;
  static constexpr uint32_t kLoud = 256;
  std::vector<float> loud_; // RockWear's
  std::vector<Bed> beds_;
  std::vector<std::array<double, 4>> bandSums_; // up to each bed's bottom: thickness times tint, times back
};

// A recipe's rock with beds through the whole land: the same wherever it is asked for.
// `scans`: the folder its scan is named from. `cooked`: where its wear is kept.
std::unique_ptr<RockFace> landRock(const Heightfield &land, RockRecipe recipe, const std::filesystem::path &scans, const CookStore *cooked = nullptr);
std::unique_ptr<RockFace> landRock(const Heightfield &land, const std::filesystem::path &recipe); // the scan beside it

} // namespace meridian
