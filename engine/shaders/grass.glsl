// The ground-cover generator (spec 2026-12-03-ground-cover-generator.md):
// grass_patches.comp keeps the patches around the camera where the sward
// grows, grass.mesh draws each as one workgroup of blades.
#ifndef GRASS_GLSL
#define GRASS_GLSL

// A quadtree of patches, kGrassPatchSize x 2^l m at level l, each level a
// camera-centred kGrassGrid^2 window of it; a node splits within
// grassSplitDistance of the camera (3-D), and the leaves are drawn. Must
// match gpu_types.h.
const uint kGrassLevels = 9u;
const uint kGrassGrid = 256u;
const float kGrassPatchSize = 0.375;
const uint kGrassBladesPerPatch = 32u;
const uint kGrassMaxPatches = 262144u;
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
    vec4 farAlbedo;
    vec4 patches[];
};

// A node of level l splits when the camera is nearer its box than this
// (doubling per level, x range: Effects::grassRange), so a level-l leaf
// lies between it and twice it (inside its kGrassGrid window, which reaches
// 128 patches out: range up to 4).
float grassSplitDistance(uint level, float range) {
    return 14.0 * range * kGrassPatchSize * float(1u << level);
}

// A leaf's blade count, 1 at its split distance to 0.25 at its parent's
// (twice that), where the parent takes over with its full count: a
// coarse patch's blades are a quarter of its children's (grass.mesh), so
// nothing pops. d = 3-D distance from the camera.
float grassLevelDensity(uint level, float range, float d) {
    float r = grassSplitDistance(level, range);
    return mix(1.0, 0.25, smoothstep(r, 2.0 * r, d));
}

// Where the field ends: the top level's leaves out to twice its split
// distance (2.7 km x range), where tufts are a fraction of a pixel tall.
float grassEnd(float range) {
    return 2.0 * grassSplitDistance(kGrassLevels - 1u, range);
}

#endif
