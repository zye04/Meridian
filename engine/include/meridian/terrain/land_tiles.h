#pragma once

// The land in square tiles, small ones close by and larger ones away from it: one surface, the
// same at every size but for its sharpness. A tile is a height over the smooth land, along the
// way things stand out there (LandFrame); its triangles are laid like a net over the solid
// under that (surface nets, Gibson 1998), so that the sides of blocks and ledges get as many
// as their own size asks for. Its corners hold only what triangles of that size can show: the
// mean of the points around each. The GPU makes the points (land_tile.comp); the CPU can too,
// to check it.

#include <meridian/terrain/ground_cover.h>

#include <array>
#include <cstdint>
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
constexpr int kNetPasses = 1;
constexpr int kNetAround = kNetPasses + 3;
// The first of the two cells beyond a tile lies as the neighbour's does; the second dips under
// it, so many cells deep: where a finer tile meets a coarser one no ray slips through.
constexpr float kUnder = 1.5f;
constexpr int kNetCorners = kTileCells + 2 * kNetAround + 1;
// A corner is the mean of five by five points around it, two texels apart, the outer ones by half.
constexpr int kMeanReach = 2;

// Must match Corner in land_tile.comp.
struct TileCorner {
  float height; // along `out`, m
  float land;   // the smooth land's altitude
  uint32_t out; // LandFrame::out, octahedral, two snorm16
};

// The mean of the points around it calms what is seen from afar; one point is as near to the
// finest ground, and a twentieth of the work.
enum class CornerFrom { Mean, OnePoint };

// The land's surface from place to place, on the CPU.
class LandShape {
public:
  LandShape(const GroundCover &cover, const HeightLevels &heights) : cover_(cover), heights_(heights) {}
  // One point a tile of such cells would have there; and one of its corners.
  GroundPoint point(float x, float z, float cell, RockFace::Memory &memory) const;
  TileCorner corner(float x, float z, float cell, RockFace::Memory &memory, CornerFrom from = CornerFrom::Mean) const;

private:
  const GroundCover &cover_;
  const HeightLevels &heights_;
};

// The triangles over one tile's corners.
class TileNet {
public:
  struct Vertex {
    float x, y, z;   // in the world, from the tile's place
    float height;    // out of the smooth land
    uint32_t cell;   // where on the tile: packCell()
  };
  // `corners`: kNetCorners squared, row by row to the north; the tile's place is its
  // south-western corner, at the altitude `base`. False: it would be larger than any tile may
  // be, and there is none.
  // Where nothing stands out, a plain grid of every second or fourth corner does: what is lost is
  // a quarter of a cell at most, two texels, and those have it (land_relief.glsl).
  bool make(std::span<const TileCorner> corners, float base, float cell);
  // Ends it where the land ends: what lies beyond, m from the tile's place, is drawn in to there. A tile
  // reaches as far as it is large, and beyond the last height there is only that same height again.
  void endAt(float west, float east, float south, float north, float cell);
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;

  // A place on the tile in cells, from kCellFrom, kCellSpan of them in 16 bits: as in common.glsl.
  static constexpr float kCellFrom = -4.0f, kCellSpan = 72.0f;

private:
  bool makePlain(std::span<const TileCorner> corners, float base, float cell);
  static constexpr int kCells = kNetCorners - 1;
  static constexpr size_t kMostPoints = 100000;
  struct Point {
    Vec3 at;     // east and north of the tile's place, m, and the height
    Vec3 world;  // from the tile's place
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
  std::vector<Vec3> began_, outs_;
  std::vector<Sum> sums_;
  std::vector<uint32_t> kept_;
};

} // namespace meridian
