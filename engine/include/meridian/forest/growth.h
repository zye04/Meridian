#pragma once

// Trees out of the map of stands (forest/stand_map.h). The larger one stands: a tree is there if no
// taller one is within reach of their crowns. That hangs on nothing but its neighbours, so any piece of
// the forest can be grown alone, on any thread and in any order, and is the same to the last bit.

#include <meridian/forest/stand_map.h>
#include <meridian/forest/tree_survey.h>

#include <span>
#include <vector>

namespace meridian {

class TreeGrowth {
public:
  // `heights` have to outlive it.
  TreeGrowth(StandMap map, const HeightLevels &heights, float treeline, std::span<const TreeSpecies> species, std::span<const int> layers);
  // All trees with their foot in it: west and north edge, and how wide it is, m. StandingTree::kind is
  // the species' place in the list. No two of all the forest are in one square metre.
  std::vector<StandingTree> square(float west, float north, float wide) const;
  const StandMap &map() const { return map_; }

  // The heights and crowns a life leads to: `size` 0 to 1, from the smallest of its trees to the largest.
  static float heightOf(const TreeLife &life, float overTreeline, float size);

private:
  struct Seedling;
  struct Patch;
  std::vector<Seedling> sow(int32_t i, int32_t j) const;
  StandMap map_;
  const HeightLevels &heights_;
  float treeline_;
  std::vector<TreeLife> lives_;
  std::vector<float> spreads_; // of each: the mean square of a crown's width against that of a tree as tall as the tallest
  std::vector<uint32_t> seeds_;
};

} // namespace meridian
