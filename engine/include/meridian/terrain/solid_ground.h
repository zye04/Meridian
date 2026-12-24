#pragma once

// The land as something to stand on, in squares: its surface and the stones that stop whoever walks
// into them. Any thread may ask for any piece; it is always the same.
//
// How fine: measured in the valley, a net of 12.5 cm made of one point a corner lies within 2 cm of
// the finest ground in 99 of 100 places, 6 cm between broken rock; and costs 7 to 32 ms a piece.

#include <meridian/terrain/kind_shape.h>
#include <meridian/terrain/land.h>
#include <meridian/terrain/land_tiles.h>
#include <meridian/terrain/stands.h>
#include <meridian/world/key.h>

#include <memory>
#include <optional>
#include <vector>

namespace meridian {

struct GroundPiece {
  int32_t i = 0, j = 0; // its square: east, south
  Vec3 from;            // its north-western corner; the net's corners are from there, m
  std::vector<Vec3> places;
  std::vector<uint32_t> indices; // counter-clockwise from outside
  struct Stone {
    Standing one;
    LandSquare square;  // what it is known by, for ever: keyOf()
    uint32_t shape = 0; // of its kind's
    StandPose pose;     // in the world
  };
  std::vector<Stone> stones; // whose middle is in the square: each is in one piece alone
};

class SolidGround {
public:
  static constexpr float kCell = 0.125f, kWide = kCell * kTileCells; // 8 m a side

  // `shapes`: of every kind of the recipe, in its order. Those of kinds that aren't solid may be
  // empty but for their radius.
  SolidGround(std::shared_ptr<const Land> land, std::vector<KindShape> shapes);
  GroundPiece piece(int32_t i, int32_t j) const;
  // One solid stone: what stands in this square of the kind's grid, or nothing.
  std::optional<GroundPiece::Stone> stone(size_t kind, int32_t i, int32_t j) const;
  const std::vector<KindShape> &shapes() const { return shapes_; }
  // The smooth land's altitude there: solid ground is some metres from it at most.
  float height(float x, float z) const { return land_->levels().at(x, z, 0.0f).height; }

private:
  GroundPiece::Stone posed(const Standing &one, RockFace::Memory &memory) const;
  std::shared_ptr<const Land> land_;
  std::vector<KindShape> shapes_;
  Stands stands_;
};

} // namespace meridian
