#pragma once

#include <meridian/geometry/far_shape.h>
#include <meridian/geometry/model.h>
#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/kind_shape.h>

#include <vector>

namespace meridian {

KindShape measureKind(const GroundStand &kind, const Model &model);

// A mesh's corners as they stand: files lay their shapes out side by side, and that is no part of
// a shape.
std::vector<Vec3> asItStands(const MeshData &mesh, const Mat4 &transform);

} // namespace meridian
