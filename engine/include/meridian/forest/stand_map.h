#pragma once

// Which trees hold the ground, all over a place (docs/designs/forest-rule.md): species compete for every
// spot by the land's causes, and open ground is one of them. Trees shelter one another and thick grass
// keeps seedlings out, so a stand closes or stays open. Worked out once; all who ask read it.

#include <meridian/forest/causes.h>
#include <meridian/forest/species.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace meridian {

class StandMap {
public:
  static constexpr size_t kMost = 15; // species of one place
  static constexpr float kSpacing = CauseMaps::kSpacing;

  // `layers`: the species' numbers in the place, which their patches come from. `open`: how strong open
  // ground is against them all. Throws if a species names a cause that there isn't.
  StandMap(const CauseMaps &causes, std::span<const TreeSpecies> species, std::span<const int> layers, float open = 1.0f);
  // As above, from the land; or what that once made, if the land keeps such things.
  static StandMap of(const Land &land, std::span<const TreeSpecies> species, std::span<const int> layers, float open = 1.0f);

  // The share of the ground that each species' crowns cover. No tree stands off the map.
  std::array<float, kMost> at(float x, float z) const;
  // For whoever draws the forest from afar. The two that cover most: who (4 bits each), then how much of
  // each (8 bits each, of 255). Row by row from the north-west.
  std::span<const uint32_t> texels() const { return texels_; }
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }

private:
  StandMap() = default;
  uint32_t width_ = 0, height_ = 0;
  std::vector<uint32_t> texels_;
};

} // namespace meridian
