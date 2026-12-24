#pragma once

#include <meridian/core/around.h>
#include <meridian/physics/physics.h>

#include <functional>
#include <memory>
#include <span>

namespace meridian {

// The physics of a place, with the ground kept ready around everything that needs some.
class KeptGround {
public:
  using Pieces = Around<Physics::Piece>;
  using Centre = Pieces::Centre;

  explicit KeptGround(std::shared_ptr<const SolidGround> ground)
      : ground_(std::move(ground)), physics_(ground_->shapes()),
        around_([this](Pieces::Square s) { return physics_.prepare(ground_->piece(s.first, s.second)); }, SolidGround::kWide) {}

  // Once a frame, with all who need ground. `there`: whether a stone is still where the land has it.
  // Never waits; `wait`: does, for tests, tools and after a jump.
  void follow(std::span<const Centre> centres, const std::function<bool(ThingKey)> &there, bool wait = false) {
    if (wait) {
      around_.wait(centres);
    }
    const auto change = around_.follow(centres);
    for (const auto &[i, j] : change.gone) {
      physics_.remove(i, j);
    }
    for (const auto &[square, piece] : change.come) {
      physics_.add(*piece, there);
    }
  }
  // Whether there is ground everywhere within `near` metres.
  bool ready(Vec3 at, float near) const { return around_.ready(at, near); }

  Physics &physics() { return physics_; }
  const SolidGround &ground() const { return *ground_; }

private:
  std::shared_ptr<const SolidGround> ground_;
  Physics physics_;
  Pieces around_; // last: its threads use the others
};

} // namespace meridian
