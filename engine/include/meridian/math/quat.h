#pragma once

#include <meridian/math/vec3.h>

#include <cmath>

namespace meridian {

// A turn. Unit length.
struct Quat {
  float x = 0, y = 0, z = 0, w = 1;
  bool operator==(const Quat &) const = default;
};

inline Quat unit(Quat q) {
  const float by = 1.0f / std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return {q.x * by, q.y * by, q.z * by, q.w * by};
}
// First b, then a.
inline Quat operator*(Quat a, Quat b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat back(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Vec3 rotate(Quat q, Vec3 v) {
  const Vec3 axis{q.x, q.y, q.z}, twice = cross(axis, v) * 2.0f;
  return v + twice * q.w + cross(axis, twice);
}
// The turn that takes x, y and z to three directions at right angles, right-handed.
inline Quat turnTo(Vec3 x, Vec3 y, Vec3 z) {
  const float trace = x.x + y.y + z.z;
  Quat q;
  if (trace > 0.0f) {
    q = {y.z - z.y, z.x - x.z, x.y - y.x, 1.0f + trace};
  } else if (x.x > y.y && x.x > z.z) {
    q = {1.0f + x.x - y.y - z.z, x.y + y.x, z.x + x.z, y.z - z.y};
  } else if (y.y > z.z) {
    q = {x.y + y.x, 1.0f + y.y - x.x - z.z, y.z + z.y, z.x - x.z};
  } else {
    q = {z.x + x.z, y.z + z.y, 1.0f + z.z - x.x - y.y, x.y - y.x};
  }
  return unit(q);
}
// Between two turns, the short way. For small steps.
inline Quat between(Quat a, Quat b, float share) {
  const float side = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f ? -share : share, rest = 1.0f - share;
  return unit({a.x * rest + b.x * side, a.y * rest + b.y * side, a.z * rest + b.z * side, a.w * rest + b.w * side});
}

} // namespace meridian
