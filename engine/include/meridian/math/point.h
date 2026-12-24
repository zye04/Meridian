#pragma once

#include <meridian/math/vec3.h>

namespace meridian {

// A place in the world for whatever is computed step after step: 64 bits, for a world some
// kilometres wide leaves 32 of them half a millimetre. Directions, sizes and what is drawn stay Vec3.
struct Point {
  double x = 0, y = 0, z = 0;
  Point() = default;
  constexpr Point(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}
  constexpr explicit Point(Vec3 v) : x(v.x), y(v.y), z(v.z) {}
  bool operator==(const Point &) const = default;
};
inline Vec3 toVec3(Point p) { return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}; }
inline Point operator+(Point p, Vec3 v) { return {p.x + static_cast<double>(v.x), p.y + static_cast<double>(v.y), p.z + static_cast<double>(v.z)}; }
inline Vec3 operator-(Point a, Point b) { return {static_cast<float>(a.x - b.x), static_cast<float>(a.y - b.y), static_cast<float>(a.z - b.z)}; }
inline Point between(Point a, Point b, float share) { return a + (b - a) * share; }

} // namespace meridian
