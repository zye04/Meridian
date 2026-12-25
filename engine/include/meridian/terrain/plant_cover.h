#pragma once

// What grows where (docs/designs/plant-cover.md): plants live in communities, and communities compete
// for every spot. The land's own shape says how moist a place is and how exposed; a place's data says
// where on those two axes each of its communities does best. Worked out once into a map that all who
// ask read: the ground, what stands on it, the picture near and far. Nothing here knows any plant.

#include <meridian/core/cook_store.h>
#include <meridian/math/vec3.h>
#include <meridian/terrain/terrain.h>

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace meridian {

// A community. The axes: *moisture*, about -2 (stony ridge in the sun) to 2 (where water gathers), 0 on
// level open ground; *exposure*, 0 a little over the treeline, 1 so much higher (Habitat::colder), below 0 sheltered.
struct PlantCover {
  std::string name;
  std::array<float, 2> moisture{0.0f, 1.0f}; // where it does best, and how far from there it still does well
  std::array<float, 2> exposure{0.0f, 1.0f};
  float strength = 1.0f;                     // against the others where all do equally well
  std::array<float, 3> tint{1.0f, 1.0f, 1.0f}; // times the colour of all that grows in it
  float open = 0.0f;                         // the share of the soil that it leaves bare, on average
  // What trees do to a place: *shade*, how much of the summer's light they take from it, and *litter*, how thick lies what
  // they shed, 0 to 1 each. Where it does best, and how far from there it still does well. As given: what lives in the open.
  std::array<float, 2> shade{0.0f, 0.45f};
  std::array<float, 2> litter{0.0f, 0.4f};
};

// What all trees together do to the ground, 0 to 255, laid out as the map; empty: there are none.
struct UnderTrees {
  std::vector<uint8_t> shade, litter;
};

// What a place's climate makes of its land.
struct Habitat {
  float latitude = 45.0f;    // degrees: how the summer's sun meets each slope
  float treeline = 1e9f;     // altitude, m. None given: all of it lies far below
  float colder = 170.0f;     // so many metres higher exposure is 1 more
  float moisture = 0.0f;     // added everywhere: a wet climate or a dry one
  float patches = 1.0f;      // how uneven soil and chance make it, times what was measured on meadows
  std::array<float, 2> wind{270.0f, 0.0f}; // over the years: from where (degrees, 270: the west), and how much it carries what trees shed, 1 where it blows as on a mountain
};

// How much a surface or a plant belongs to each community: by name, 0 to 1. None named: it doesn't
// matter to it.
using CoverShares = std::map<std::string, float>;

class PlantCoverMap {
public:
  static constexpr size_t kMost = 16;
  // Of one place: of every community how much, summing to 1; the share of open soil; the tint.
  struct Here {
    std::array<float, kMost> of{};
    float open = 0.0f;
    Vec3 tint{1.0f, 1.0f, 1.0f};
    // How much grows here of what belongs to them like that.
    float times(const std::array<float, kMost> &shares) const;
    float shareOf(const std::array<float, kMost> &shares) const; // the same, open soil counted in
  };

  PlantCoverMap() = default; // none: it matters to nobody
  // `water`: how much gathers, 0 to 1, row by row from the north-west, `spacing` metres apart. Throws
  // if there are too many covers or two of one name, or `under` isn't laid out like that.
  PlantCoverMap(std::vector<PlantCover> covers, const Habitat &habitat, const Heightfield &land, std::span<const float> water, uint32_t width, uint32_t height, float spacing,
                const CookStore *cooked = nullptr, const UnderTrees &under = {});

  explicit operator bool() const { return !covers_.empty(); }
  const std::vector<PlantCover> &covers() const { return covers_; }
  Here at(float x, float z) const;
  // By their number here, in fifteenths, as the GPU has them. Throws, naming `whose`, for a cover that isn't there.
  std::array<float, kMost> sharesOf(const CoverShares &named, const std::string &whose) const { return sharesOf(covers_, named, whose); }
  static std::array<float, kMost> sharesOf(const std::vector<PlantCover> &covers, const CoverShares &named, const std::string &whose);
  static std::array<uint32_t, 2> packed(const std::array<float, kMost> &shares); // 4 bits each, for the GPU
  // For the GPU, laid out as `water`: first cover, second (4 bits each), the first's share, open soil,
  // moisture (-3 to 3), 8 bits each.
  const std::vector<uint32_t> &texels() const { return texels_; }

  // The two axes at a place, before chance: for tests, and for whoever tunes a place.
  struct Axes {
    float moisture, exposure, steepness;
  };
  static Axes axes(const HeightLevels &heights, const Habitat &habitat, float water, float x, float z);

private:
  std::vector<PlantCover> covers_;
  std::vector<uint32_t> texels_;
  uint32_t width_ = 0, height_ = 0;
  float spacing_ = 2.0f;
};

} // namespace meridian
