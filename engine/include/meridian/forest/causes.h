#pragma once

// What the land's shape says to a tree (docs/designs/forest-rule.md), all over a place. Each cause
// has a name; species name those that matter to them (TreeLife::likes). A new cause is one more line
// here and in causes.cpp, and no change to who competes with whom. Nothing here knows a tree.

#include <meridian/terrain/land.h>

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace meridian {

enum class TreeCause : uint8_t {
  Height,    // over the place's treeline (Habitat), m; below it less than 0. So a species is at home on any mountain
  Sun,       // of a summer's day, against open level ground: 1. Behind mountains and on their shaded sides less
  Steepness, // degrees, over some metres
  Water,     // that gathers, 0 to 1
  Stream,    // 1 in one, 0 away from it
  Rubble,    // fallen rock, 0 to 1
  Rise,      // over the land around it, m: ribs more than 0, hollows less
};
constexpr std::array<std::string_view, 7> kTreeCauses{"height", "sun", "steepness", "water", "stream", "rubble", "rise"};

struct CauseMaps {
  static constexpr float kSpacing = 4.0f; // m
  uint32_t width = 0, height = 0;         // row by row from the north-west
  std::array<std::vector<float>, kTreeCauses.size()> of;
  // The middle of a texel.
  float x(uint32_t i) const { return (static_cast<float>(i) - 0.5f * static_cast<float>(width) + 0.5f) * kSpacing; }
  float z(uint32_t j) const { return (static_cast<float>(j) - 0.5f * static_cast<float>(height) + 0.5f) * kSpacing; }
};

// Waits for the land's cover. On all threads, some seconds for 8 x 8 km.
CauseMaps treeCauses(const Land &land);
// The sun alone: heights row by row from the north-west, `spacing` apart.
std::vector<float> summerSun(const std::vector<float> &heights, uint32_t width, uint32_t height, float spacing, float latitude);

} // namespace meridian
