#pragma once

// What is solid and what moves by its weight. The library that does it (Jolt) is known to
// physics.cpp alone: it was chosen by trial, narrowly, and may be another one day
// (docs/history/designs/2026-12-24-engine-structure.md).

#include <meridian/terrain/kind_shape.h>
#include <meridian/terrain/solid_ground.h>

#include <memory>
#include <optional>
#include <vector>

namespace meridian {

class Physics {
public:
  // `kinds`: the shapes of every kind of the place's recipe, in its order (SolidGround::shapes()).
  explicit Physics(const std::vector<KindShape> &kinds);
  ~Physics();
  Physics(const Physics &) = delete;
  Physics &operator=(const Physics &) = delete;

  // A piece of the ground with its stones, made ready to be added. Any thread, at any time.
  struct Piece;
  std::shared_ptr<const Piece> prepare(const GroundPiece &piece) const;

  // From here on: one thread.
  void add(const Piece &piece);
  void remove(int32_t i, int32_t j); // GroundPiece::i, j

  // How far straight below there is something solid, if within `reach` metres.
  std::optional<float> below(Vec3 from, float reach) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  friend class Walker;
};

// One who walks: an upright capsule that climbs what one can step on, stops at what is steeper or
// higher, and falls where there is nothing.
class Walker {
public:
  struct Body {
    float tall = 1.8f, radius = 0.3f; // m
    float steepest = 50.0f;           // degrees
    float step = 0.4f;                // climbs so high without a jump, m
  };
  Walker(Physics &physics, Body body);
  ~Walker();
  Walker(const Walker &) = delete;
  Walker &operator=(const Walker &) = delete;

  void put(Vec3 feet);
  // `want`: m/s, level. `jump`: m/s upwards, if there is ground under the feet.
  void move(Vec3 want, float jump, float seconds);
  Vec3 feet() const;
  bool onGround() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace meridian
