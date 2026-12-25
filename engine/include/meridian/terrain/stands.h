#pragma once

// What stands where, asked on the CPU: the rule of stand_place.glsl, step for step. Whether a square
// of a kind's grid has one hangs on the land and the kind's layer alone, never on who looks.

#include <meridian/math/quat.h>
#include <meridian/terrain/land.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace meridian {

struct Standing {
  size_t kind = 0;       // in the recipe's list
  int32_t i = 0, j = 0;  // its square: east, south
  uint32_t key = 0;      // mixKeys of both and the layer: all of its chances come from it
  float x = 0, z = 0;    // where it stands
  float size = 1;        // times its model's own
  float shelter = 0;     // 0 to 1: right beside a large stone, where what grows grows higher
  // What the traced scene knows it by (the record's 24 spare bits).
  uint32_t own() const;
  float chance(uint32_t which) const;
  uint32_t shape(uint32_t of) const; // which of the kind's shapes
};

// How a thing stands: a corner of its shape at size 1 (KindShape::Shape::places) is in the world at
// foot + scale * (right * x + up * y + ahead * z).
struct StandPose {
  Vec3 foot, right, up, ahead;
  float scale = 1;
  Quat turn() const { return turnTo(right, up, ahead); }
  Vec3 at(Vec3 place) const { return foot + (right * place.x + up * place.y + ahead * place.z) * scale; }
};

class Stands {
public:
  // `wide`: for every kind of the recipe the radius of what it covers at size 1, m (FarShape::radius
  // of its shapes on average): what stands beside large stones keeps off them by it.
  Stands(std::shared_ptr<const Land> land, std::vector<float> wide);
  std::optional<Standing> at(size_t kind, int32_t i, int32_t j) const;
  // All of a kind whose place is in the rectangle.
  void within(size_t kind, float west, float north, float east, float south, const std::function<void(const Standing &)> &take) const;

  // As land_stands.comp puts it near the eye, without the wind. `low`, `high`: of its shape's box at
  // size 1, m.
  StandPose pose(const Standing &one, float low, float high, RockFace::Memory &memory) const;

private:
  Standing in(size_t kind, int32_t i, int32_t j) const;
  float share(size_t kind, float x, float z, float land) const;
  std::pair<float, float> beside(size_t kind, float x, float z, float land) const;

  std::shared_ptr<const Land> land_;
  const GroundCover &cover_;
  std::vector<float> wide_;
  std::vector<std::array<float, PlantCoverMap::kMost>> covers_; // of each kind, GroundStand::covers by their number
  std::vector<std::array<float, PlantCoverMap::kMost>> buried_;
  std::vector<size_t> by_; // of each kind the large stones that matter to it, or none
  float halfX_, halfZ_;
};

} // namespace meridian
