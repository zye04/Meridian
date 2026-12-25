#pragma once

// What lies where on the land, and how it looks from any distance
// (docs/designs/terrain-and-ground.md, "Materials"). The land's own shape
// gives the causes: how steep it is, where broken rock falls and comes to rest, where
// water gathers. A recipe says which scanned surface answers to which causes; nothing
// here knows any of them. Near, a surface is laid in pieces of its scan, each turned its
// own way, and where two meet the higher grain wins; far away it is its average.

#include <meridian/core/cook_store.h>
#include <meridian/terrain/plant_cover.h>
#include <meridian/terrain/rock.h>
#include <meridian/terrain/surface_scan.h>
#include <meridian/terrain/terrain.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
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
  std::array<float, 2> cushions{0.0f, 0.0f}; // it grows in cushions about so wide and so high, m, as moss does; 0: flat as the scan
  float rockColour = 0.0f;  // 1: it is the rock's rubble and has its colour
  float ofBeds = 0.0f;      // 1: wherever it lies, it has crumbled off the rock further up and has its colour
  float plants = 0.0f, light = 0.0f; // the share to take out of the scan (surface_scan.h)
  std::array<float, 3> colour{}; // linear, on average; none: the scan's own
  float damp = 1.0f;        // its brightness where water gathers
  CauseRange steepness = kAnyCause; // degrees
  CauseRange debris = kAnyCause;    // fallen rock, 0 to 1
  CauseRange water = kAnyCause;     // 0 to 1
  CauseRange stream = kAnyCause;    // 1 in a stream's middle, two thirds at its edge, 0 half its width further
  CauseRange altitude = kAnyCause;  // m
  CoverShares covers;               // the plant covers it belongs to: it lies where they grow, and has their tint
};

// Something that stands on the ground: stones, plants. One at most in every square of a grid;
// the causes say how many squares have one. Each of the model's meshes is a shape of it.
struct GroundStand {
  int layer = -1;           // its number in this place, for ever: which squares have one hangs on it, and saves name things by it. Never given to another kind
  std::string models;       // a glTF, beside this file
  std::vector<int> only;    // which of its meshes; none: all
  int levels = 1;           // so many of them in a row are one shape, ever simpler
  std::vector<float> blades; // how wide the blades of each level are, m at size 1: a level stands in once a pixel is about as wide. None: a level does as soon as it can't be told from the finest
  float every = 1.0f;       // the squares' width, m
  float often = 1.0f;       // the share of them that has one, where everything suits it
  std::array<float, 2> size{1.0f, 1.0f}; // times the model's own; most are small
  float sunk = 0.0f;        // the share of its height that is in the ground
  float upright = 0.0f;     // 0: as the ground slopes, 1: straight up
  float tilt = 0.0f;        // leans up to so much more, degrees
  std::array<float, 2> clump{10.0f, 0.0f}; // groups so wide, m; 1: only in groups
  std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
  float vary = 0.0f;        // from one to the next, times its brightness
  std::string by;           // the `name` of a kind of large stones: none of this under them,
  float beside = 0.0f;      // and so many times more of it right beside them
  std::string name;
  float sway = 0.0f;        // how easily the wind bends it: grass 1, a bush 0.2
  float uneven = 0.0f;      // it grows in darker and lighter, greener and drier drifts
  bool solid = false;       // stops who walks into it
  bool ofRock = false;      // it is of the land's rock: what is finer than its own picture shows comes from the rock's scan
  CauseRange steepness = kAnyCause, debris = kAnyCause, water = kAnyCause, stream = kAnyCause, altitude = kAnyCause;
  CoverShares covers; // as a layer's
  CoverShares buried; // the share of it that lies hidden under what these covers shed: stones under needles
};

struct GroundRecipe {
  std::string rock;                          // the bare rock's recipe
  std::array<float, 2> rockSteepness{45.0f, 57.0f}; // where it comes through, degrees
  std::array<float, 2> rest{24.0f, 38.0f};   // rubble rests under the first, slides on over the second
  float streamFrom = 0.4f;                   // a stream runs from where so much land drains, square km
  float streamWidth = 2.4f;                  // and is so wide where one does, m
  std::vector<GroundLayer> layers;           // each lies on those before it; the first is everywhere
  std::vector<GroundStand> stands;
  Habitat habitat;
  std::vector<PlantCover> covers; // none: nothing competes, and causes alone decide
};
GroundRecipe loadGroundRecipe(const std::filesystem::path &path);

struct GroundPoint {
  float height = 0.0f; // out of the smooth land, along LandFrame::out, m
  Vec3 colour;
  float shade = 0.0f;  // as RockPoint's, where its steep sides are rock; 0: they are not
};

// The smooth land at a place, and which way everything on it stands out: up where it is
// gentle, level where it is steep, so that ledges lie flat and walls overhang. There is one
// surface, this one; whatever the land is made of is a height over it.
struct LandFrame {
  float land = 0.0f;           // altitude
  float riseX = 0, riseZ = 0;  // a metre east, a metre south
  float broadX = 0, broadZ = 0; // the same over some metres: what decides `out`
  Vec3 out{0, 1, 0};
};
// `cell`: nothing much finer is in it. Must match frameAt() in land_make.glsl.
LandFrame landFrame(const HeightLevels &heights, float x, float z, float cell);

class GroundCover {
public:
  // `scans`: the folder that the layers' and the rock's surfaces are named from. `cooked`: where to
  // keep what takes long to work out, and find it again; without it the land takes some seconds, on
  // all threads.
  GroundCover(const Heightfield &land, GroundRecipe recipe, const RockRecipe &rock, const std::filesystem::path &scans, const CookStore *cooked = nullptr);
  // All of it from one file, with the rock's and the surfaces beside it: for tests.
  GroundCover(const Heightfield &land, const std::filesystem::path &path, const CookStore *cooked = nullptr);

  struct Causes {
    float steepness, debris, water, stream, altitude;
  };
  Causes causes(float x, float z) const;
  // The land's own surface, rock and soil as one solid: what stands higher is seen.
  GroundPoint at(float x, float z, const HeightLevels &heights, const LandFrame &frame, float cell, RockFace::Memory &memory) const;
  std::array<float, 2> rockSteepness() const { return recipe_.rockSteepness; }
  const PlantCoverMap &plants() const { return plants_; }
  // Now that the trees are known: what lives under them grows there. Before anybody asks what lies where.
  void growUnder(const Heightfield &land, const UnderTrees &under, const CookStore *cooked);
  Vec3 weathered(Vec3 colour, float x, float z, float debris, float bare, float ofBeds) const;
  Vec3 fallen(float x, float z) const; // the colour of the rubble there: of the rock it broke from, further up

  const std::shared_ptr<const RockFace> &rockFace() const { return rock_; }
  const RockFace &rock() const { return *rock_; }
  // The land from afar: square roots of the colour of all that isn't rock (unorm8), and
  // the share of bare rock last. Row by row from the north-west, texels `farSpacing()` apart.
  std::vector<uint32_t> farColours() const;
  std::vector<uint32_t> farColours(const CookStore *cooked) const; // or what it once made
  uint32_t farWidth() const { return width_; }
  uint32_t farHeight() const { return height_; }
  float farSpacing() const { return spacing_; }

  // For land_make.glsl: steepness (of 90 degrees), debris, water and stream, 8 bits each, laid
  // out as farColours().
  std::vector<uint32_t> causeTexels() const;
  // fallen(), square roots, 8 bits each, laid out as farColours().
  const std::vector<uint32_t> &fallenTexels() const { return fallen_; }
  struct Layer {
    GroundLayer recipe;
    SurfaceLevels scan;
    Vec3 mean;
    float low, spread; // of its heights, m
    float middle;      // so high over `low` half of it lies, m
    std::array<float, PlantCoverMap::kMost> covers{}; // GroundLayer::covers by their number; all 0: none named
    bool grows() const { return !recipe.covers.empty(); }
  };
  const std::vector<Layer> &made() const { return layers_; }

private:
  static constexpr size_t kMost = 10;
  // How much of the ground each layer has where rock is `bare`; that last. Sums to 1.
  std::array<float, kMost + 1> shares(const Causes &causes, const PlantCoverMap::Here &plants, float bare, float x, float z, float cell) const;
  float bareAt(float steepness, float x, float z, float cell) const; // degrees, over some metres
  RockPoint rockAt(float x, float z, const HeightLevels &heights, const LandFrame &frame, float cell, RockFace::Memory &memory) const;
  float bilinear(const std::vector<float> &map, float x, float z) const;
  void flow(const std::vector<float> &heights);
  void flowOnce(const Heightfield &land, const std::vector<float> &heights, const CookStore *cooked);
  void takeCauses(std::span<const uint32_t> texels);

  GroundRecipe recipe_;
  std::shared_ptr<const RockFace> rock_;
  std::vector<Layer> layers_;
  uint32_t width_ = 0, height_ = 0;
  float spacing_ = 2.0f;
  std::vector<float> steepness_, debris_, water_, stream_, altitude_;
  std::vector<uint32_t> fallen_;
  PlantCoverMap plants_;
};

} // namespace meridian
