#pragma once

// A stand of rock as square tiles of triangles, small ones near a place and larger ones
// away from it. The face is a depth over a plane, but its triangles are laid like a net over
// the solid behind it (surface nets, Gibson 1998): the sides of blocks and the undersides of
// ledges get as many as their own size asks for. Fronts take colour and relief from the
// tile's texels, four times as fine as its triangles; sides wear the scan as seen from the side.

#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/rock.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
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
    uint32_t source; // which of those it was made from
    uint32_t firstVertex, vertices, firstIndex, indices;
  };
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<RockTexel> texels; // kRockTileTexels squared a tile, row by row from the lower corner
  std::vector<Tile> tiles;
};

// What tiles are made of: a depth over a plane, and its colour.
class TileSource {
public:
  virtual ~TileSource() = default;
  struct Look {
    float depth, bare; // about; `bare`: the share of it that is there at all
  };
  virtual Look look(float x, float y) const = 0;
  struct Sample {
    float depth = 0, bare = 0;
    Vec3 colour;
    float shade = 0; // RockPoint's; 0: its sides look as its front
  };
  // Reads places one after the other, each thread with its own.
  class Reader {
  public:
    virtual ~Reader() = default;
    virtual Sample at(float x, float y, float cell) = 0;
  };
  virtual std::unique_ptr<Reader> reader() const = 0;
  virtual const SurfaceLevels &sides() const = 0; // what steep sides wear

  Vec3 middle, along, up, out; // along x up = out
  float width = 0, height = 0;
  float range = 1e9f; // no tiles further than this from the eye
  bool floor = false; // the plane lies level: `out` is the sky
};

// The rock of a wall, before the land and under it where that isn't steep.
class RockSource : public TileSource {
public:
  RockSource(const RockFace &face, const Heightfield &land, const RockWall &wall, std::array<float, 2> steepness);
  Look look(float x, float y) const override;
  std::unique_ptr<Reader> reader() const override;
  const SurfaceLevels &sides() const override { return face_.worn(); }

private:
  const RockFace &face_;
  RockSheet sheet_;
  float start_; // where along the endless wall x is 0
};

// The ground, on the land and a little over it.
class GroundSource : public TileSource {
public:
  GroundSource(const GroundCover &cover, const Heightfield &land, float range);
  Look look(float x, float y) const override;
  std::unique_ptr<Reader> reader() const override;
  const SurfaceLevels &sides() const override { return cover_.rock().worn(); }

private:
  const GroundCover &cover_;
  const Heightfield &land_;
};

// `finest`: the smallest cell; `angle`: a cell's size over its distance from `eye`.
RockTiles makeRockTiles(std::span<const TileSource *const> sources, Vec3 eye, float finest, float angle);
// How far `point` is from the surface, about.
float distanceTo(const TileSource &source, Vec3 point);

} // namespace meridian
