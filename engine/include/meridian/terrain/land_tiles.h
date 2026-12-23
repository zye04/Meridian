#pragma once

// The land near the eye in square tiles, small ones close by and larger ones away from it.
// A tile is a depth over a plane, but its triangles are laid like a net over the solid
// behind that (surface nets, Gibson 1998): the sides of blocks and the undersides of ledges
// get as many as their own size asks for. Fronts take colour and relief from the tile's
// texels, eight times as fine as its triangles; sides wear a scan as seen from the side.
// The GPU makes the points (land_tile.comp); the CPU can too, to check it.

#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/rock.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace meridian {

// All of these must match land_tile.comp.
constexpr int kTileCells = 64; // along a tile's side
constexpr int kTexelsPerCell = 8;
constexpr int kTileTexels = kTexelsPerCell * kTileCells + 1;
// Cells beyond a tile that its net looks at. A point settles kNetPasses times, each time from
// its neighbours; its direction asks for theirs; and the net itself goes two cells further
// than the tile (kUnder). With fewer cells the nets of two neighbours would differ where they meet.
constexpr int kNetPasses = 3;
constexpr int kNetAround = kNetPasses + 3;
// The first of the two cells beyond a tile lies as the neighbour's does; the second dips under
// it, so many cells deep: where a finer tile meets a coarser one no ray slips through.
constexpr float kUnder = 1.5f;
constexpr int kNetCorners = kTileCells + 2 * kNetAround + 1;
constexpr int kTileWide = kTileTexels + 2 * kTexelsPerCell * kNetAround; // points along a side, with those around
constexpr float kNothing = -1e9f; // a corner's depth where there is no surface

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

  const RockSheet &sheet() const { return sheet_; }
  float start() const { return start_; }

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

// The triangles over one tile's corner depths.
class TileNet {
public:
  struct Vertex {
    float x, y, z;   // in the world, from the tile's place
    uint32_t normal; // octahedral, two snorm16
  };
  // `corners`: kNetCorners squared, row by row; `x`, `y`: the tile's lower corner on the
  // source's plane; `base`: the depth of its place; `worn`: its steep sides wear the source's scan.
  // False: it would be larger than any tile may be, and there is none.
  bool make(std::span<const float> corners, const TileSource &source, float x, float y, float base, float cell, bool worn);
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;

private:
  static constexpr int kCells = kNetCorners - 1;
  static constexpr size_t kMostPoints = 100000;
  struct Point {
    Vec3 at, normal; // x along, y up, z out; from the tile's lower corner, z from the plane
    bool side;
  };
  struct Column {
    int lowest, count;
    uint32_t first;
  };
  struct Sum {
    Vec3 at;
    float weight = 0.0f;
  };
  std::vector<Column> columns_;
  std::vector<Point> points_;
  std::vector<std::array<uint32_t, 4>> faces_;
  std::vector<Vec3> began_;
  std::vector<Sum> sums_;
  std::vector<uint32_t> kept_;
};

} // namespace meridian
