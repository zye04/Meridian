#pragma once

// A stand of rock as square tiles of triangles, small ones near a place and larger ones
// away from it. The face is a depth over a plane, but its triangles are laid like a net over
// the solid behind it (surface nets, Gibson 1998): the sides of blocks and the undersides of
// ledges get as many as their own size asks for. Fronts take colour and relief from the
// tile's texels, four times as fine as its triangles; sides wear the scan as seen from the side.

#include <meridian/terrain/rock.h>

#include <array>
#include <cstdint>
#include <vector>

namespace meridian {

constexpr int kRockTileCells = 64; // along a tile's side
constexpr int kRockTexelsPerCell = 4;
constexpr int kRockTileTexels = kRockTexelsPerCell * kRockTileCells + 1; // must match rockHit() in ray_hit.glsl

struct RockTiles {
  struct Vertex {
    float x, y, z;   // from the tile's own place
    uint32_t normal; // octahedral, two snorm16
  };
  struct Tile {
    std::array<double, 3> place; // its lower corner, some way into the rock
    std::array<float, 3> corner; // the same on the stand's own axes: along, up, out
    float cell;
    uint32_t firstVertex, vertices, firstIndex, indices;
  };
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<RockTexel> texels; // kRockTileTexels squared a tile, row by row from the lower corner
  std::vector<Tile> tiles;
};

// `finest`: the smallest cell; `angle`: a cell's size over its distance from `eye`.
RockTiles makeRockTiles(const RockFace &face, const RockSheet &sheet, Vec3 eye, float finest, float angle);
// How far `point` is from the stand's surface, about.
float distanceToRock(const RockSheet &sheet, Vec3 point);

} // namespace meridian
