#pragma once

#include <meridian/geometry/model.h>
#include <meridian/math/vec3.h>

#include <array>
#include <cstdint>
#include <span>

namespace meridian {

// What is left of a plant from afar: how much leaf there is at every height and distance from its
// middle, which way its leaves look, their colour, and how much of what is behind it it covers.
// All of it measured on its triangles and its pictures, so that any plant has one.
struct FarShape {
  static constexpr uint32_t kRings = 8, kLayers = 8;
  float radius = 0.0f, tall = 0.0f;        // m, above the ground
  float upward = 1.0f / 3.0f;              // the mean square of its leaves' directions along up: 0 they stand, 1 they lie
  float through = 0.0f;                    // the share of their light that goes through them
  float above = 0.0f, beside = 0.0f;       // m2 it covers, seen from above and from beside
  float thinAbove = 1.0f, thinBeside = 1.0f; // times as much leaf would cover that if it were spread evenly
  std::array<float, kRings * kLayers> leaf{}; // m2 of leaf, one side of it, a m3; ring by ring, layer after layer
  std::array<std::array<float, 3>, kLayers> colour{}; // linear, of a layer's leaves
};

// `places`: the mesh's corners as it stands, m, the ground at 0. Triangles below the ground don't count.
FarShape farShape(const MeshData &mesh, std::span<const Vec3> places, const MeshLook &look);

} // namespace meridian
