// The voxel clusters of the cluster DAGs (docs/history/designs/
// 2026-11-24-dag-voxel-foliage-design.md; cluster.h, voxelize.h): their
// pools, the voxel lists cluster_cull.comp, voxel_bricks.comp and
// voxel_instance.mesh pass along, and the voxel payload. Include after
// common.glsl. Layouts must match gpu_types.h.

#ifndef VOXEL_LOD_GLSL
#define VOXEL_LOD_GLSL

#extension GL_EXT_buffer_reference : require

// DrawCounters words (gpu_types.h): per phase voxel_bricks.comp's dispatch
// (x = voxel clusters), per phase and list (only list phase * 2 is used)
// voxel_instance.mesh's task arguments (one group per 64 voxels), 3 uints
// each, the brick counts per phase and the voxel counts per list, then the
// drops.
const uint kCounterVoxelDispatch = 152u;
const uint kCounterVoxelTasks = 158u;
const uint kCounterVoxelBricks = 170u;
const uint kCounterVoxelQuads = 172u;
const uint kCounterVoxelDrops = 176u;
const uint kCounterVoxelArea = 177u;
const uint kCounterVoxelSubpixel = 178u;
// The brick retest (Effects::voxelBrickHiz, voxel_bricks.comp): its dispatch
// (x = records) and the bricks phase 0 hid that found no record.
const uint kCounterBrickRetestDispatch = 179u;
const uint kCounterBrickRetestDrops = 182u;

// Must match gpu_types.h.
const uint kMaxVoxelInstances = 6650000u;
const uint kMaxVoxelQuads = 55870000u;
const uint kMaxBrickRetests = 1u << 19;
// Where the voxel lists start in SceneData.voxelInstances (uvec2 entries:
// cluster entry | terrain sun << 31, pool brick << 6 | voxel), per phase
// after the cluster lists.
const uint kVoxelQuadListBase = 2u * kMaxVoxelInstances;

// The first entry of a phase's voxel list (list = phase * 2).
uint voxelQuadListStart(uint list) {
    return kVoxelQuadListBase + (list >> 1) * kMaxVoxelQuads;
}

// A voxel this deep in its model seen from the camera (its axis depths,
// voxelBoxDepth) shows through less than 3% of the time: skipped.
const float kVoxelHiddenDepth = 3.5;

// GpuVoxelBrick: voxel i present when bit i of occupied is set, stored at
// firstVoxel + the present voxels below it.
struct VoxelBrick {
    int originX, originY, originZ;
    uint firstVoxel;
    uint occupiedLo, occupiedHi;
};

layout(buffer_reference, std430) readonly buffer VoxelBrickBuffer {
    VoxelBrick bricks[];
};
// meridian::PackedVoxel: depth x, y, z and lobe alignment (8 bits each);
// albedo as sqrt RGB + roughness; transmission as sqrt RGB; lobe axis,
// octahedral 2 x 16 bits.
layout(buffer_reference, std430) readonly buffer VoxelDataBuffer {
    uvec4 voxels[];
};
layout(buffer_reference, std430) readonly buffer VoxelAxisBuffer {
    uint words[];
};
// Must match GpuVoxelPools.
layout(buffer_reference, std430) readonly buffer VoxelPoolBuffer {
    VoxelBrickBuffer bricks;
    VoxelDataBuffer voxels;
    VoxelAxisBuffer axis;
};

// Where voxel i of a brick is stored.
uint voxelSlot(VoxelBrick brick, uint i) {
    uint below = i < 32u ? bitCount(brick.occupiedLo & ((1u << i) - 1u))
                         : bitCount(brick.occupiedLo) +
                               bitCount(brick.occupiedHi & ((1u << (i - 32u)) - 1u));
    return brick.firstVoxel + below;
}

// Voxel i's lattice index.
ivec3 voxelCoords(VoxelBrick brick, uint i) {
    return ivec3(brick.originX, brick.originY, brick.originZ) +
           ivec3(i & 3u, (i >> 2) & 3u, i >> 4);
}

vec3 voxelDepths(uvec4 v) {
    return vec3(uvec3(v.x, v.x >> 8, v.x >> 16) & 255u) * (1.0 / 16.0);
}

// The normal lobe's alignment: 1 when every leaf faces along its axis, 1/3
// for leaves facing every way.
float voxelAlignment(uvec4 v) {
    return float(v.x >> 24) * (1.0 / 255.0) / 1.5 + 1.0 / 3.0;
}

vec3 voxelSqrtRgb(uint word) {
    vec3 s = vec3(uvec3(word, word >> 8, word >> 16) & 255u) * (1.0 / 255.0);
    return s * s;
}

float voxelRoughness(uvec4 v) {
    return float(v.y >> 24) * (1.0 / 255.0);
}

vec3 voxelLobeAxis(uvec4 v) {
    vec2 e = vec2(float(v.w & 0xFFFFu), float(v.w >> 16)) * (2.0 / 65535.0) - 1.0;
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) {
        n.xy = (1.0 - abs(n.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(n.xy, vec2(0.0)));
    }
    return normalize(n);
}

// A cube of edge v seen along unit d (mesh space) covers v^2 S on screen,
// S = |dx| + |dy| + |dz| (voxelQuadArea, voxel_shape.h, is the CPU mirror),
// and its mean chord is v / S; its extinction along d blends the axes' by
// d^2. Opacity along the view over that chord: over many voxels the covered
// area is the voxels' coverage.
float voxelViewOpacity(vec3 depths, vec3 d) {
    float s = abs(d.x) + abs(d.y) + abs(d.z);
    return 1.0 - exp(-dot(d * d, depths) / s);
}

// Whether the coverage hash draws a voxel of that opacity along the view:
// a voxel of an opaque part (no transmission: wood) at or over the floor
// always draws. Drawn or dropped whole, coverage f errs by 2 f (1 - f) of
// the quad on average through the hash and by 1 - f drawn always, less from
// f = 1/2. Must match voxel_shape.h.
const float kOpaqueVoxelFloor = 0.5;
bool voxelDraws(uvec4 voxel, float opacity, float noise) {
    bool opaque = (voxel.z & 0xFFFFFFu) == 0u;
    return noise < opacity || (opaque && opacity >= kOpaqueVoxelFloor);
}

// The voxel's stable hash, keyed on where its brick is (lattice origin, edge)
// and the cluster's seed (firstVertex: the mesh's seed and the cluster's
// index in its hierarchy), not pool or mesh upload indices, so a cache
// rebuild or a new load order keeps the pattern, and two clusters sharing a
// brick roll independently. The seed is hashed first: XORed raw into all
// three axes, a brick at O in cluster i and one at O ^ (i ^ j) in cluster j
// would hash alike. x: the hash rule's noise, or a shrunk quad's extra phase;
// y: a shrunk quad's place in its full quad; z: the phase sequence's shift.
uvec3 voxelHash(uint instance, VoxelBrick brick, float edge, uint clusterSeed, uint i) {
    uint place = pcg3d(uvec3(uint(brick.originX), uint(brick.originY),
                             uint(brick.originZ) ^ floatBitsToUint(edge)) ^
                       pcg3d(uvec3(clusterSeed, 0x9E3779B9u, 0x85EBCA6Bu))).x;
    return pcg3d(uvec3(instance, place, i));
}

float voxelUnit(uint bits) {
    return float(bits) * (1.0 / 4294967296.0);
}

// The main view's coverage rule (SceneData.voxelCoverage: rule in the low
// byte, the jitter phase in bits 8-15, the phases per cycle from bit 16).
// AreaPixelPhase: a leaf voxel's quad at area fraction a = f, never under
// one pixel, drawn on floor(P f / a) of the P jitter phases plus one with
// the fractional part's chance by its hash's x;
// wood, the cascades and the Hash A/B draw whole quads by voxelDraws. Must
// match voxel_shape.h (VoxelCoverage).
const uint kVoxelCoverageHash = 0u;
const uint kVoxelCoverageAreaPixelPhase = 1u;

// Whether a voxel draws its whole quad by the hash: in a cascade, under the
// Hash A/B, or of an opaque part (wood).
bool voxelDrawsWhole(uint coverage, bool cascade, uvec4 voxel) {
    return cascade || (coverage & 255u) == kVoxelCoverageHash || (voxel.z & 0xFFFFFFu) == 0u;
}

// `pixels`: the full quad's area on screen.
float voxelAreaFraction(float f, float pixels) {
    return pixels > 0.0 ? min(max(f, 1.0 / pixels), 1.0) : 1.0;
}

// Off the optical axis the screen cuts a view ray obliquely, so what is
// perpendicular to the ray (a voxel's cross-section, and the spacing of its
// lattice neighbours) is stretched on screen by 1 / cos(angle to the axis)
// along the direction away from the screen centre: 1.74x at the left and
// right edges of a 110 degree view. A quad sized by depth alone leaves that
// share of the lattice open, as columns of gaps. Returns the stretch for the
// point `displayed` (camera relative) at clip position `center`; `radial` is
// the unit direction it acts along, in pixels.
float voxelRadialStretch(SceneBuffer scene, vec3 displayed, vec4 center, out vec2 radial) {
    radial = vec2(1.0, 0.0);
    if (center.w <= 0.0) {
        return 1.0;
    }
    vec2 pixels = center.xy / (center.w * scene.inverseResolution);
    float offAxis = length(pixels);
    if (offAxis > 1.0) {
        radial = pixels / offAxis;
    }
    return clamp(length(displayed) / center.w, 1.0, 4.0);
}

// The full quad voxel_instance.mesh draws for a voxel of edge `edge`
// (metres) at `relative`, seen along unit `view` (mesh space), in pixels.
float voxelQuadPixels(SceneBuffer scene, vec3 relative, vec3 view, float edge) {
    vec4 displayed = displayedPosition(scene, relative);
    vec4 center = scene.viewProjection * displayed;
    float spread = abs(view.x) + abs(view.y) + abs(view.z);
    vec2 halfSize = 0.5 * edge * sqrt(spread) * abs(scene.projectionScale);
    vec2 radial;
    return center.w > 0.0 ? voxelRadialStretch(scene, displayed.xyz, center, radial) * halfSize.x * halfSize.y /
                                (center.w * center.w * scene.inverseResolution.x * scene.inverseResolution.y)
                          : 0.0;
}

bool voxelPhaseDraws(float p, uint phase, uint phases, uint offset, float noise) {
    float t = float(phases) * p;
    uint whole = uint(t);
    uint draws = min(whole + (noise < t - float(whole) ? 1u : 0u), phases);
    // The eight phases of DLAA: the same in shifts.
    if (phases == 8u) {
        uint j = (phase + offset) & 7u;
        return ((j + 1u) * draws) >> 3 > (j * draws) >> 3;
    }
    uint j = (phase + offset) % phases;
    return (j + 1u) * draws / phases > j * draws / phases;
}

// A shrunk quad's draw on this frame's jitter phase.
bool voxelShrunkDraws(uint coverage, float f, float pixels, uint offset, float noise) {
    return voxelPhaseDraws(f / voxelAreaFraction(f, pixels), (coverage >> 8) & 255u, coverage >> 16, offset, noise);
}

// The optical depth from a voxel's centre out of its model along unit d
// (mesh space), from its axis word (ClusterLod::voxelAxis: 4 bits per
// direction +x, -x, +y, -y, +z, -z), weighted by d^2 like an ambient cube.
const float kVoxelAxisDepthStep = 0.5;
// A voxel's place in its brick (0-63, voxelCoords): its axis word's high
// byte, written at upload (Renderer::loadMesh). Masked: a folded voxel's
// word is all ones (cluster.cpp kFolded; it draws nowhere).
uint voxelIndex(uint axisWord) {
    return (axisWord >> 24) & 63u;
}
float voxelBoxDepth(uint axisWord, vec3 d) {
    uvec3 shift = 4u * (uvec3(0u, 2u, 4u) + uvec3(lessThan(d, vec3(0.0))));
    vec3 depth = vec3((uvec3(axisWord) >> shift) & 15u) * kVoxelAxisDepthStep;
    return dot(d * d, depth);
}

#endif
