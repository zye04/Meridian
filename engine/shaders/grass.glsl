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


// ---------------------------------------------------------------- blades
// Shared by grass.mesh (drawing), mesh.frag's GRASS variant (shading) and
// grass_table.comp (the blade-field table the ground is shaded from), so the
// table is the blade shader by construction.

const float kBladeHeight = 0.32; // m, a clump of average height
const float kBladeHalfWidth = 0.008; // m at the base
const float kClumpCell = 0.7; // m, Voronoi cells of the clumps
// How far a blade's normal leans toward the ground's (rounded blades
// otherwise light as uprights only).
const float kBladeFlatten = 0.25;
const float kRows4[4] = float[](0.0, 0.4, 0.75, 1.0);

vec4 hash4(uvec3 v) {
    uvec3 h = pcg3d(v);
    return vec4(h.x & 0xFFFFu, h.x >> 16, h.y & 0xFFFFu, h.z & 0xFFFFu) / 65535.0;
}

uint gridKey(float v) {
    return uint(int(floor(v / kGrassPatchSize + 0.5)));
}

// The nearest clump centre to p (a jittered point per Voronoi cell) and
// its hash.
vec2 nearestClump(vec2 p, out vec4 clump) {
    vec2 cell = floor(p / kClumpCell);
    float best = 1e9;
    vec2 centre = p;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 c = cell + vec2(x, y);
            vec4 h = hash4(uvec3(uint(int(c.x)), uint(int(c.y)), 0x9E37u));
            vec2 q = (c + 0.15 + 0.7 * h.xy) * kClumpCell;
            float d = dot(q - p, q - p);
            if (d < best) {
                best = d;
                centre = q;
                clump = h;
            }
        }
    }
    return centre;
}

vec3 bezier(vec3 p0, vec3 p1, vec3 p2, float t) {
    float s = 1.0 - t;
    return s * s * p0 + 2.0 * s * t * p1 + t * t * p2;
}

vec3 bezierTangent(vec3 p0, vec3 p1, vec3 p2, float t) {
    return 2.0 * (1.0 - t) * (p1 - p0) + 2.0 * t * (p2 - p1);
}

// One blade of the finest grid: rank `rank` of the cell at `corner`.
struct GrassBlade {
    vec2 root;
    float height;
    float bend;
    vec2 lean;
    float phase;
    bool herb;
    // Its albedo's variation (x the blades' albedo) and its clump's shade.
    vec3 variation;
    float clumpShade;
    float halfWidth;
    // Hashes for the head (seed head, flower) choice.
    vec2 headHash;
};

GrassBlade grassBlade(vec2 corner, uint rank) {
    vec4 h = hash4(uvec3(gridKey(corner.x), gridKey(corner.y), rank));
    vec4 h2 = hash4(uvec3(gridKey(corner.x), gridKey(corner.y), rank + 0x10000u));
    GrassBlade blade;
    blade.root = corner + h.xy * kGrassPatchSize;
    vec4 clump;
    vec2 away = blade.root - nearestClump(blade.root, clump);
    float awayLength = length(away);
    vec2 lean = awayLength > 1e-3 ? away / awayLength : vec2(1.0, 0.0);
    float angle = h.z * 6.2831853;
    blade.lean = normalize(mix(vec2(cos(angle), sin(angle)), lean, 0.6));
    // A third of the clumps are mostly broad-leaf herbs (clover-like: short,
    // wide leaves lying outward), which break the blades' spike pattern.
    blade.herb = clump.x < 0.33 && h.w < 0.7;
    blade.height = blade.herb ? 0.13 * mix(0.7, 1.3, h2.x)
                              : kBladeHeight * mix(0.45, 1.6, clump.z) * mix(0.6, 1.3, h.w);
    // Droop by clump: some clumps stand, others fold over.
    blade.bend = blade.herb ? mix(0.75, 0.95, h2.x)
                            : min(mix(0.1, 0.45, h2.x) + 0.5 * clump.w * clump.w, 0.95) *
                                  mix(0.7, 1.2, awayLength / kClumpCell);
    blade.phase = 6.2831853 * h2.w;
    blade.variation =
        vec3(mix(0.85, 1.15, clump.w), mix(0.9, 1.1, clump.x), mix(0.8, 1.2, h2.y)) *
        mix(0.85, 1.15, h2.z) * (blade.herb ? vec3(0.7, 0.85, 1.3) : vec3(1.0));
    blade.clumpShade = mix(0.7, 1.0, clump.y);
    blade.halfWidth = blade.herb ? 0.022 * mix(0.8, 1.2, h2.y) : kBladeHalfWidth;
    blade.headHash = h2.zy;
    return blade;
}

// The control points of a blade at root p0 under a push (m per m of height,
// xz): the tip moves with it and drops so the blade keeps roughly its length.
void bladeSpine(vec3 p0, float height, float bend, vec3 leanDir, vec2 push, out vec3 p1,
                out vec3 p2) {
    vec3 tip = leanDir * bend + vec3(push.x, 0.0, push.y);
    float reach = min(length(tip), 0.95);
    p1 = p0 + vec3(0.0, 0.6 * height, 0.0) + vec3(push.x, 0.0, push.y) * (0.25 * height);
    p2 = p0 + vec3(0.0, height * sqrt(1.0 - reach * reach), 0.0) + tip * height;
}

// The flat side faces along the lean, as a blade bends over its face.
vec3 bladeSide(vec2 lean) {
    vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), vec3(lean.x, 0.0, lean.y)));
    return dot(side, side) < 0.5 ? vec3(1.0, 0.0, 0.0) : side;
}

// A herb leaf's width along it (widest at 0.4, narrow at the tip), a
// blade's narrowing to its tip.
float bladeWidthAt(bool herb, float t) {
    return herb ? (t < 0.4 ? mix(0.3, 1.0, t / 0.4)
                           : (t < 0.75 ? mix(1.0, 0.8, (t - 0.4) / 0.35)
                                       : mix(0.8, 0.15, (t - 0.75) / 0.25)))
                : 1.0 - 0.85 * t * t;
}

// A blade edge's normal (sideSign -1 or 1): rounded across the blade and
// leaning toward the ground's.
vec3 bladeEdgeNormal(vec3 faceNormal, vec3 side, float sideSign) {
    return normalize(mix(normalize(faceNormal + side * (0.35 * sideSign)), vec3(0.0, 1.0, 0.0),
                         kBladeFlatten));
}

// What the blade shader needs along a blade (mesh.frag GRASS reads it from
// the mesh's outputs): uv = (height along the blade t, clump shade).
float bladeShadeT(bool herb, float t) {
    return herb ? 0.5 + 0.3 * t : t;
}

// The blade's shading along it at height t, as grassBladeSurface applies it:
// x its albedo's scale, y its occlusion, z its sun shadow (darker and less
// lit toward the root, where the mat's neighbours hide sky and sun).
vec3 bladeShade(float t, float clumpShade) {
    return vec3(mix(0.85, 1.0, t), mix(0.7, 1.0, t) * clumpShade,
                mix(0.55, 1.0, smoothstep(0.0, 0.8, t)));
}
const float kBladeRoughness = 0.75;
// Sun through the blade from behind (thin-leaf transmission), per unit
// sun radiance, as mesh.frag adds it.
const float kBladeTransmission = 0.35;

// The blade-field table (grass_table.comp): kGrassTableViews view elevations
// (u = sqrt(sin e), rows at u = i / 7) x kGrassTableSuns sun elevations (sin,
// rows at i / 7) across, kGrassTableAzimuths sun azimuths relative to the
// view (0 = the sun ahead, rows at pi i / 7) down, then a row of the ambient
// terms. RGBA32F: the mean sun response per unit sun radiance and E[lum^2].
const uint kGrassTableViews = 8u;
const uint kGrassTableSuns = 8u;
const uint kGrassTableAzimuths = 8u;
const uint kGrassTableWidth = kGrassTableViews * kGrassTableSuns;
const uint kGrassTableHeight = kGrassTableAzimuths + 1u;

#ifdef LIGHTING_GLSL
// The blade's surface. n faces the viewer.
Surface grassBladeSurface(vec3 albedo, float t, float clumpShade, vec3 n) {
    vec3 shade = bladeShade(t, clumpShade);
    Surface s;
    s.baseColor = albedo * shade.x;
    s.alpha = 1.0;
    s.metallic = 0.0;
    s.perceptualRoughness = kBladeRoughness;
    s.occlusion = shade.y;
    s.microOcclusion = 1.0;
    s.emissive = vec3(0.0);
    s.normal = n;
    s.sunShadow = shade.z;
    return s;
}
#endif

#endif
