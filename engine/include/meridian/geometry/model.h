#pragma once

#include <meridian/geometry/moving_parts.h>
#include <meridian/geometry/texture.h>
#include <meridian/renderer/renderer.h>

#include <array>
#include <filesystem>
#include <memory>
#include <vector>

namespace meridian {

// What a mesh's surface looks like, for measuring it.
struct MeshLook {
  std::shared_ptr<const CpuImage> picture; // its base colour, small; none: `colour` alone
  std::array<float, 3> colour{1.0f, 1.0f, 1.0f}; // linear, times the picture
  float cutoff = 0.0f;  // where the picture's alpha is less, there is nothing; 0: everywhere is something
  float through = 0.0f; // the share of its light that goes through
};

// A loaded model: one draw item per mesh primitive instance, with transforms
// in model space.
struct Model {
  std::vector<DrawItem> drawItems;
  // What was uploaded, one after another from this id on, if the caller asked to keep it.
  std::vector<MeshData> meshes;
  std::vector<MeshLook> looks; // of each of them
  uint32_t firstMesh = 0;
};

// KHR_texture_transform: scale, then rotate, then offset.
struct UvTransform {
  float offset[2] = {0.0f, 0.0f};
  float scale[2] = {1.0f, 1.0f};
  float rotation = 0.0f;
};

void applyUvTransform(MeshData &mesh, const UvTransform &transform);

// Loads a glTF 2.0 file (.gltf or .glb) and uploads its meshes, materials and
// textures. Textures must be KTX2 (KHR_texture_basisu); PNG/JPEG sources are
// converted by the asset cooker first. Missing tangents are generated with
// MikkTSpace for materials with a normal map (nothing else reads them). A
// material's texture transform is baked into the texture coordinates, so all
// its textures must share one.
//
// A model with foliage also gets its moving parts (moving_parts.h, cached
// beside it) when `plants` says what one plant is: the whole model, or each
// draw item (variants sharing a file).
enum class Plants { None, Whole, PerItem };
Model loadGltf(Renderer &renderer, const std::filesystem::path &path,
               Plants plants = Plants::None, bool keepMeshes = false);

// The same file's shapes and how they look, without a renderer: for whoever measures or stands on
// them. The draw items' meshes count from 0.
Model readGltf(const std::filesystem::path &path);

// Parts per plant, at most.
constexpr uint32_t kMaxMovingParts = 256;

// The moving parts of a model's plants, from the cache or built and cached;
// needs no device. Empty without foliage.
std::vector<MovingParts> loadMovingParts(const std::filesystem::path &path, Plants plants,
                                         uint32_t maxParts = kMaxMovingParts);

// Builds and writes the glTF's cluster cache (loadGltf's, byte for byte)
// if it is missing or stale, without a device: the cook's --clusters.
// Returns whether a current cache is on disk afterwards.
bool buildClusterCache(const std::filesystem::path &path);

} // namespace meridian
