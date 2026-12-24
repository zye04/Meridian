#pragma once

#include <meridian/geometry/far_shape.h>
#include <meridian/geometry/model.h>
#include <meridian/terrain/ground_cover.h>

#include <vector>

namespace meridian {

// What a kind of thing measures, from its model alone: for whoever has to know its size and
// form without drawing it.
struct KindShape {
  struct Shape {
    std::vector<Vec3> places; // its finest mesh's corners as it stands at size 1, m
    std::vector<uint32_t> indices;
    float low = 0, high = 0; // of its mesh's box
    float radius = 0;        // of what it covers (FarShape::radius)
  };
  std::vector<Shape> shapes; // chance picks one of them
  float radius = 0;          // on average
};
KindShape measureKind(const GroundStand &kind, const Model &model);

// A mesh's corners as they stand: files lay their shapes out side by side, and that is no part of
// a shape.
std::vector<Vec3> asItStands(const MeshData &mesh, const Mat4 &transform);

} // namespace meridian
