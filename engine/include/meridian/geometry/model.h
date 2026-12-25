#pragma once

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

// Turns round every triangle that is wound against its own normals; how many there were. The rays take the side they
// come from by the winding: with the normals against it, a surface would be lit as if seen from its edge.
size_t windAsNormals(MeshData &mesh);

// Loads a glTF 2.0 file (.gltf or .glb) and uploads its meshes, materials and
// textures. Textures must be KTX2 (KHR_texture_basisu); PNG/JPEG sources are
// converted by the asset cooker first. Missing tangents are generated with
// MikkTSpace for materials with a normal map (nothing else reads them). A
// material's texture transform is baked into the texture coordinates, so all
// its textures must share one.
Model loadGltf(Renderer &renderer, const std::filesystem::path &path, bool keepMeshes = false);

// The same file's shapes and how they look, without a renderer: for whoever measures or stands on
// them. The draw items' meshes count from 0.
Model readGltf(const std::filesystem::path &path);

} // namespace meridian
