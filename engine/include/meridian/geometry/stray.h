#pragma once

#include <meridian/math/vec3.h>

#include <cstdint>
#include <span>

namespace meridian {

// How far a simpler shape strays from the finest one: nearly all of the finest one's places (995 of
// 1000) are nearer than this to the simpler one's triangles. Where that is well under a pixel,
// nobody sees which of the two is drawn. `places`: the finest one's corners.
float strayFrom(std::span<const Vec3> places, std::span<const Vec3> corners, std::span<const uint32_t> triangles);

} // namespace meridian
