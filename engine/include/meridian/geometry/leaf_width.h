#pragma once

#include <meridian/geometry/model.h>
#include <meridian/math/vec3.h>

#include <span>

namespace meridian {

// How wide a plant's blades and leaves are, m, as most of its leaf has it: of each piece that hangs
// together its leaf over its length, of a round one the root of it. `places`: the mesh's corners as
// it stands.
float leafWidth(const MeshData &mesh, std::span<const Vec3> places, const MeshLook &look);

} // namespace meridian
