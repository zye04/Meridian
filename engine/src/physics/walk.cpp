#include <meridian/physics/walk.h>

#include <algorithm>
#include <cmath>

namespace meridian {

namespace {

constexpr float kReach = 14.0f; // of the ground kept around, m: two seconds and more at a run
constexpr float kNear = 1.5f;   // nobody moves without ground so near, m
constexpr float kCalm = 0.12f;  // s: how fast the eye follows
constexpr float kLongest = 1.0f / 30.0f; // of a step, s

} // namespace

Walk::Walk(std::shared_ptr<const SolidGround> ground)
    : ground_(std::move(ground)), physics_(ground_->shapes()), walker_(physics_, {}),
      around_([this](Around<Physics::Piece>::Square s) { return physics_.prepare(ground_->piece(s.first, s.second)); }, SolidGround::kWide, kReach) {}

void Walk::take(Vec3 at, Vec3 ahead) {
  const auto change = around_.follow(at, ahead);
  for (const auto &[i, j] : change.gone) {
    physics_.remove(i, j);
  }
  for (const auto &[square, piece] : change.come) {
    physics_.add(*piece);
  }
}

void Walk::put(float x, float z) {
  x_ = x;
  z_ = z;
  ready_ = false;
  take({x, 0, z}, {x, 0, z});
  land();
}

void Walk::land() {
  if (ready_ || !around_.ready({x_, 0, z_}, kNear)) {
    return;
  }
  // From above whatever stands there: land, ledge or stone.
  const float top = ground_->height(x_, z_) + 30.0f;
  const std::optional<float> down = physics_.below({x_, top, z_}, 60.0f);
  walker_.put({x_, top - down.value_or(30.0f) + 0.05f, z_});
  height_ = walker_.feet().y + kEye;
  rising_ = 0.0f;
  ready_ = true;
}

void Walk::wait() {
  around_.wait({x_, 0, z_}, kReach);
  take({x_, 0, z_}, {x_, 0, z_});
  land();
}

void Walk::move(Vec3 want, float jump, float seconds) {
  if (!ready_) {
    take({x_, 0, z_}, {x_, 0, z_});
    land();
    return;
  }
  const Vec3 at = walker_.feet();
  take(at, at + want);
  // A step into where there is no ground yet isn't taken.
  const Vec3 next = at + want * seconds;
  const bool ground = around_.ready(at, 0.0f) && around_.ready(next, kNear);
  for (float left = std::min(seconds, 0.25f); left > 0.0f; left -= kLongest) {
    const float step = std::min(left, kLongest);
    if (ground) {
      walker_.move(want, jump, step);
    }
    const float follow = std::exp(-step / kCalm), off = walker_.feet().y + kEye - height_ - rising_ * step;
    height_ += rising_ * step + (1.0f - follow * follow) * off;
    rising_ += (1.0f - follow) * (1.0f - follow) * off / step;
  }
  x_ = walker_.feet().x;
  z_ = walker_.feet().z;
  height_ = std::clamp(height_, walker_.feet().y + kEye - 0.35f, walker_.feet().y + kEye + 0.2f);
}

Vec3 Walk::eye() const {
  const Vec3 feet = walker_.feet();
  return {feet.x, height_, feet.z};
}

} // namespace meridian
