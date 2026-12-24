#pragma once

#include <meridian/core/cook_store.h>
#include <meridian/geometry/far_shape.h>
#include <meridian/geometry/model.h>
#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/kind_shape.h>

#include <filesystem>
#include <vector>

namespace meridian {

KindShape measureKind(const GroundStand &kind, const Model &model);
// Of every kind of a recipe that is solid, or that others keep off; the rest are empty. Kept in the
// cook store by what is in the models' files.
std::vector<KindShape> measureKinds(const GroundRecipe &recipe, const std::filesystem::path &assets, const CookStore *cooked = nullptr);

// A mesh's corners as they stand: files lay their shapes out side by side, and that is no part of
// a shape.
std::vector<Vec3> asItStands(const MeshData &mesh, const Mat4 &transform);

} // namespace meridian
