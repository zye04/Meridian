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

KeptGround::Centre Walk::centre(Vec3 want) const {
  const Vec3 at{x_, 0, z_};
  return {at, kReach, at + want};
}

void Walk::put(float x, float z) {
  x_ = x;
  z_ = z;
  ready_ = false;
}

void Walk::land() {
  if (!ground_.ready({x_, 0, z_}, kNear)) {
    return;
  }
  // From above whatever stands there: land, ledge or stone.
  const float top = ground_.ground().height(x_, z_) + 30.0f;
  const std::optional<float> down = ground_.physics().below({x_, top, z_}, 60.0f);
  walker_.put({x_, top - down.value_or(30.0f) + 0.05f, z_});
  height_ = walker_.feet().y + kEye;
  rising_ = 0.0f;
  ready_ = true;
}

void Walk::move(Vec3 want, float jump, float seconds) {
  if (!ready_) {
    land();
    return;
  }
  // A step into where there is no ground yet isn't taken.
  const Vec3 at = walker_.feet();
  const bool ground = ground_.ready(at, 0.0f) && ground_.ready(at + want * seconds, kNear);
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
