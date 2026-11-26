#pragma once

// How a voxel cluster's voxel draws (voxel_lod.glsl, voxel_instance.mesh):
// the CPU mirror the tests check.

#include <meridian/math/vec3.h>

#include <algorithm>
#include <cmath>

namespace meridian {

// A cube of edge `edge` seen along unit `d` covers edge^2 (|dx| + |dy| +
// |dz|) on screen: between edge^2 (along an axis) and sqrt(3) edge^2 (along
// a diagonal).
inline float voxelQuadArea(Vec3 d, float edge) {
  return edge * edge * (std::abs(d.x) + std::abs(d.y) + std::abs(d.z));
}

// Opacity along unit d of a voxel with optical depths `depth` along x, y, z
// and a normal lobe (unit `axis`, `alignment` = mean (n.axis)^2): its mean
// chord is edge / S, its extinction along d blends the axes' by d^2, scaled
// by the leaves' projected area along d (rms |n.d| from the lobe's second
// moment) over the same blend of it along the axes.
inline float voxelViewOpacity(const float depth[3], Vec3 axis, float alignment, Vec3 d) {
  const float rest = 0.5f * (1.0f - alignment);
  auto area = [&](float along) { return std::sqrt(rest + (alignment - rest) * along * along); };
  const float axisBlend = d.x * d.x * area(axis.x) + d.y * d.y * area(axis.y) + d.z * d.z * area(axis.z);
  const float s = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
  return 1.0f - std::exp(-(d.x * d.x * depth[0] + d.y * d.y * depth[1] + d.z * d.z * depth[2]) *
                         area(dot(axis, d)) / (std::max(axisBlend, 1e-6f) * s));
}

} // namespace meridian
