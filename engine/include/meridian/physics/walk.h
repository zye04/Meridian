#pragma once

// One who walks through a place, and the eye they carry.

#include <meridian/physics/kept_ground.h>

namespace meridian {

class Walk {
public:
  static constexpr float kEye = 1.7f; // above the feet, m
  explicit Walk(KeptGround &ground) : ground_(ground), walker_(ground.physics(), {}) {}

  // Starts over at a place: on the highest solid thing there, once there is ground.
  void put(float x, float z);
  // The ground this one needs, for KeptGround::follow().
  KeptGround::Centre centre(Vec3 want) const;
  // `want`: m/s, level. Until there is ground around the place nothing moves.
  void move(Vec3 want, float jump, float seconds);
  bool ready() const { return ready_; } // stands on the ground
  Vec3 eye() const;
  Vec3 feet() const { return walker_.feet(); }
  bool onGround() const { return walker_.onGround(); }

private:
  void land();

  KeptGround &ground_;
  Walker walker_;
  float x_ = 0, z_ = 0; // of the feet, or where they will be put down
  bool ready_ = false;
  // The eye's height follows the feet calmly: relief a hand high would shake the picture. Without
  // lag on a slope: it knows how fast it rises.
  float height_ = 0, rising_ = 0;
};

} // namespace meridian
