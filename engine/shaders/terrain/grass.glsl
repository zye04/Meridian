// The ground-cover generator (spec 2026-12-03-ground-cover-generator.md):
// grass_patches.comp keeps the patches around the camera where the sward
// grows, grass.mesh draws each as one workgroup of blades.
#ifndef GRASS_GLSL
#define GRASS_GLSL

// Nested camera-centred square grids of kGrassGrid^2 patches; level l's
// patches are kGrassPatchSize x 2^l m and it covers what level l - 1 leaves
// out. Must match gpu_types.h.
const uint kGrassLevels = 5u;
const uint kGrassGrid = 64u;
const float kGrassPatchSize = 0.375;
const uint kGrassBladesPerPatch = 32u;
const uint kGrassMaxPatches = 32768u;
// The reference patch's side, m (grass_patches.comp).
const float kGrassReferenceSize = 48.0;
// The tallest blade, m (a clump's tallest at full height).
const float kGrassMaxHeight = 1.3;
// The farthest a tip reaches sideways from its root, m: lean (bend <= 0.95)
// plus the wind's push (<= 0.7), per m of the tallest blade (grass.mesh).
const float kGrassMaxReach = 1.65 * kGrassMaxHeight;

// Must match GrassPatchesHeader in C++: the mesh task arguments, the
// blades' albedo (Renderer::Grass), then the list. A patch: its corner
// (x, z), its size and its blade count (fractional: the last blade grows
// in).
layout(buffer_reference, std430) buffer GrassPatchBuffer {
    uint drawTasks[3];
    uint pad;
    vec4 albedo;
    vec4 reference; // --grass-reference: centre x, z; w 1 ref, 2 clip, 0 off
    vec4 patches[];
};

// The patch level's density falloff, 1 inside to 0.25 at the level's
// outer half, so it meets the next level's 4x sparser patches at the
// square between them. x = distance / patch size.
float grassLevelDensity(float x) {
    return mix(1.0, 0.25, smoothstep(23.0, 32.0, x));
}

// Where the field ends, m (a circle, inside the last level's square): the
// blades sink into the sward over its last 70 %, rather than thinning, so
// the end has no edge and its grain fades out (grassEndFade).
const float kGrassEnd = 32.0 * kGrassPatchSize * float(1u << (kGrassLevels - 1u));

float grassEndFade(float distanceToCamera) {
    return 1.0 - smoothstep(0.3 * kGrassEnd, kGrassEnd, distanceToCamera);
}

#endif
