#pragma once

// What is solid and what moves by its weight. The library that does it (Jolt) is known to
// physics.cpp alone: it was chosen by trial, narrowly, and may be another one day
// (docs/history/designs/2026-12-24-engine-structure.md).
//
// Physics knows no things of the world, only the names they give it: a stone at rest has its
// permanent key, a moving body any number its owner likes.

#include <meridian/math/point.h>
#include <meridian/math/quat.h>
#include <meridian/terrain/kind_shape.h>
#include <meridian/terrain/solid_ground.h>
#include <meridian/world/key.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace meridian {

class Physics {
public:
  static constexpr float kStep = 1.0f / 60.0f; // s, of the simulation: always the same

  // `kinds`: the shapes of every kind of the place's recipe, in its order (SolidGround::shapes()).
  explicit Physics(const std::vector<KindShape> &kinds);
  ~Physics();
  Physics(const Physics &) = delete;
  Physics &operator=(const Physics &) = delete;

  // A piece of the ground with its stones, made ready to be added. Any thread, at any time.
  struct Piece;
  std::shared_ptr<const Piece> prepare(const GroundPiece &piece) const;

  // From here on: one thread.

  // ---- What stands still ----
  // `there`: whether a stone is still where the land has it.
  void add(const Piece &piece, const std::function<bool(ThingKey)> &there);
  void remove(int32_t i, int32_t j); // GroundPiece::i, j
  void removeStone(ThingKey stone);       // from its piece; nothing if it isn't there
  size_t pieces() const;

  // ---- What moves ----
  struct Shape { // a stone of the land's, as large as it is
    uint32_t kind = 0, shape = 0;
    float scale = 1;
  };
  struct Motion {
    Point at; // of the shape's own zero (StandPose::foot)
    Quat turn;
    Vec3 velocity, spin; // of its middle, m/s and radians/s
    bool awake = true;
  };
  using Body = uint32_t;
  float mass(const Shape &shape) const; // kg
  // `name`: whatever its owner knows it by, under 2^63.
  Body addBody(const Shape &shape, const Motion &motion, uint64_t name);
  void removeBody(Body body);
  Motion motion(Body body) const;
  void push(Body body, Vec3 impulse, Point at); // kg m/s
  // Moves everything that moves by kStep.
  void step();
  size_t awake() const;

  // What has pushed a stone at rest since the last time this was asked: something that moves and
  // struck it, or somebody who walked against it. It has not moved: its owner decides.
  struct Push {
    ThingKey stone;
    Vec3 impulse;
    Point at;
    bool walked = false;
  };
  std::vector<Push> takePushes();
  // The names of bodies that have begun to move since the last time, new ones too.
  std::vector<uint64_t> takeWoken();

  // ---- Asking ----
  // How far straight below there is something solid, if within `reach` metres.
  std::optional<float> below(Vec3 from, float reach) const;
  struct Hit {
    Point at;
    Vec3 normal;
    ThingKey stone;                    // one at rest,
    std::optional<uint64_t> name; // or a body; neither: the ground
    Body body = 0;
  };
  std::optional<Hit> look(Point from, Vec3 along) const; // as far as `along` is long

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  friend class Walker;
};

// One who walks: an upright capsule that climbs what one can step on, stops at what is steeper or
// higher, pushes what is light, and falls where there is nothing.
class Walker {
public:
  struct Body {
    float tall = 1.8f, radius = 0.3f; // m
    float steepest = 50.0f;           // degrees
    float step = 0.4f;                // climbs so high without a jump, m
    float strength = 350.0f;          // pushes so hard, N
    float mass = 75.0f;               // kg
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
