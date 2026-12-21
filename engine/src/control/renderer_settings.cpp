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
      {.key = "renderer.path-tracing",
       .doc = "The whole scene path traced instead of rasterized, denoised by DLSS Ray "
              "Reconstruction (which it turns on). F9 switches. Needs --ray-tracing on, or this "
              "setting on, at launch.",
       .phase = Phase::Rebuild,
       .why = "recreates the render targets and the upscaler, which resets temporal history",
       .legacyFlag = "--path-tracing"},
      &S::pathTracing);

  add(r,
      {.key = "path-tracing.bounces",
       .doc = "Surfaces a path visits before it stops; fewer is faster and darker in deep shade.",
       .range = Range{1, 16}},
      &S::pathBounces);

  add(r,
      {.key = "path-tracing.samples",
       .doc = "Paths per render pixel and frame. The cost grows with it, the noise shrinks.",
       .range = Range{1, 8}},
      &S::pathSamples);

  add(r,
      {.key = "path-tracing.cap",
       .doc = "Most exposed luminance one path's indirect light may add (grey is 0.18): lower is "
              "calmer and loses light. 0: no cap.",
       .range = Range{0.0f, 1000.0f}},
      &S::pathCap);

  add(r,
      {.key = "wind.plants", .doc = "Plants move in the wind while path tracing."},
      &S::plantsMove);

  add(r,
      {.key = "wind.reach",
       .doc = "Plants this near (m) move branch by branch; beyond it only their stems sway. "
              "The cost grows with it.",
       .range = Range{0.0f, 500.0f}},
      &S::plantReach);

  add(r,
      {.key = "wind.strength",
       .doc = "Times the weather's wind speed, for plants only.",
       .range = Range{0.0f, 10.0f}},
      &S::plantWind);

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
