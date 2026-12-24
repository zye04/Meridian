#pragma once

// Walking through a place: the ground and the stones around whoever walks, the body that walks on
// them, and the eye it carries.

#include <meridian/core/around.h>
#include <meridian/physics/physics.h>

#include <memory>

namespace meridian {

class Walk {
public:
  static constexpr float kEye = 1.7f; // above the feet, m
  explicit Walk(std::shared_ptr<const SolidGround> ground);

  // Starts over at a place: on the highest ground there.
  void put(float x, float z);
  // `want`: m/s, level. Never waits. Until there is ground around the place nothing moves.
  void move(Vec3 want, float jump, float seconds);
  bool ready() const { return ready_; }
  void wait(); // until there is ground: for tests and tools
  Vec3 eye() const;
  Vec3 feet() const { return walker_.feet(); }
  bool onGround() const { return walker_.onGround(); }

private:
  void take(Vec3 at, Vec3 ahead);
  void land(); // on the ground, once it is there

  std::shared_ptr<const SolidGround> ground_;
  Physics physics_;
  Walker walker_;
  float x_ = 0, z_ = 0; // of the feet, or where they will be put down
  bool ready_ = false; // stands on the ground
  // The eye's height follows the feet calmly: relief a hand high would shake the picture. Without
  // lag on a slope: it knows how fast it rises.
  float height_ = 0, rising_ = 0;
  Around<Physics::Piece> around_; // last: its threads use the others
};

} // namespace meridian
