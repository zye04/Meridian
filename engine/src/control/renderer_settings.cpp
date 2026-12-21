#include <meridian/control/renderer_settings.h>

namespace meridian::control {

namespace {

constexpr EnumName kSkyReflection[] = {
    {"mix", static_cast<int>(Renderer::SkyReflection::Mix)},
    {"filtered", static_cast<int>(Renderer::SkyReflection::Filtered)},
    {"horizon", static_cast<int>(Renderer::SkyReflection::Horizon)},
    {"filtered-horizon", static_cast<int>(Renderer::SkyReflection::FilteredHorizon)},
};

} // namespace

// Docs come from renderer.h's comments; ranges from the old flag parser
// (app/run_options.cpp) or setEffects' clamps, whichever is narrower.
void registerRendererSettings(Registry &r) {
  using S = RendererSettings;

  add(r,
      {.key = "sky.cloud-base-light",
       .doc = "Light deep inside clouds and at their bases (0 = off).",
       .range = Range{0.0f, 2.0f},
       .legacyEffect = "cloud-base-light"},
      &S::effects, &Effects::cloudBaseLight);

  add(r,
      {.key = "voxels.brick-hiz",
       .doc = "Voxel bricks tested against the depth pyramid: phase 0 against last frame's, "
              "its rejects retested in phase 1 against this frame's.",
       .legacyEffect = "voxel-brick-hiz"},
      &S::effects, &Effects::voxelBrickHiz);

  add(r,
      {.key = "shadows.cascade-blend",
       .doc = "Share of each sun cascade's radius over which it cross-fades into the next, "
              "coarser one. A narrow band shows as a step from soft to sharp shadows.",
       .range = Range{0.05f, 0.75f},
       .legacyFlag = "--cascade-blend"},
      &S::cascadeBlend);

  add(r,
      {.key = "lighting.sky-reflection",
       .doc = "The sharp sky in the ambient reflection: mix blends it with the probes' rough "
              "irradiance; filtered keeps it only below roughness 0.4; horizon also occludes "
              "reflections a normal map tilts below the surface.",
       .names = kSkyReflection,
       .legacyFlag = "--sky-reflection"},
      &S::skyReflection);

  add(r,
      {.key = "geometry.visibility-buffer",
       .doc = "Cluster lists draw depth and a visibility id, shaded once per pixel by a "
              "fullscreen resolve.",
       .phase = Phase::Rebuild,
       .why = "recreates the render targets and scene pipelines, which resets temporal history",
       .legacyFlag = "--visibility"},
      &S::visibilityBuffer);

  add(r,
      {.key = "forest.patches",
       .doc = "Bakes forest patches: each cell's trees as 4 m voxel clusters, drawn instead of "
              "the trees where a 4 m voxel projects under the voxel LOD threshold.",
       .phase = Phase::Load,
       .why = "baked by setPlacement while the scene loads",
       .legacyFlag = "--forest-patches"},
      &S::forestPatches);
}

} // namespace meridian::control
