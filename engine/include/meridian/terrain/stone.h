#pragma once

// Loose stones out of a rock's own recipe: blocks as beds and cracks part them, with broken
// corners and worn edges, wearing the rock's scan. Made once, by meridian-cook --stones.

#include <meridian/math/vec3.h>
#include <meridian/terrain/rock.h>

#include <array>
#include <cstdint>
#include <vector>

namespace meridian {

struct StoneVertex {
  Vec3 position, normal, tangent;
  float side = 1.0f; // of the bitangent
  float u = 0.0f, v = 0.0f;
};
struct StoneMesh {
  std::vector<StoneVertex> vertices; // the longest side is about 1 m; y across the beds
  std::vector<uint32_t> indices;
};
// Several stones, each `levels` times in a row, ever simpler. They share a picture: colour (linear), and the finer directions as x, y, z
// along the tangent, the bitangent and the normal.
struct StoneSet {
  std::vector<StoneMesh> stones;
  uint32_t width = 0, height = 0;
  std::vector<Vec3> colour, normal;
};
// `side`: texels along the picture. `cells`: along a stone's longest side; half as many a level.
StoneSet makeStones(const RockFace &rock, uint32_t seed, int count, uint32_t side, int cells = 56, int levels = 1);

} // namespace meridian
