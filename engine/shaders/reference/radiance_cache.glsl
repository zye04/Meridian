// The light surfaces send back, all bounces, remembered in cells of a hashed
// grid (after NVIDIA's SHaRC): radiance_cache_update.comp follows a few whole
// paths a frame and leaves at each surface what came back to it,
// radiance_cache_resolve.comp averages that over time, and the path tracer reads
// it at a path's second surface instead of going on. Cells grow with their
// distance from the camera and are kept apart by the side a surface faces.
// Radiance is relative to the main light's, as in path_tracing.glsl.
#ifndef RADIANCE_CACHE_GLSL
#define RADIANCE_CACHE_GLSL
#extension GL_KHR_memory_scope_semantics : require

// Must match gpu_types.h.
const uint kRadianceCells = 1u << 21u;
const uint kRadianceProbes = 8u; // slots after its own a cell may lie in
// Of the sums' whole numbers, which count in the open's light at the time
// (SkyIrradianceBuffer.openLight.w): at dusk there'd be a handful of them otherwise.
const float kRadianceScale = 65536.0;
const float kRadianceLeast = 0.25; // m, the finest cells
// Fewer samples than this say too little.
const uint kRadianceTrusted = 4u;

float radianceCellSize(vec3 p) {
    float wanted = distance(p, pc.scene.cameraPosition) * pc.scene.radiance.angle;
    return exp2(ceil(log2(max(wanted, kRadianceLeast))));
}

// The slot a cell's search starts at, and what tells it from others there.
uvec2 radianceKey(vec3 p, vec3 normal) {
    float size = radianceCellSize(p);
    ivec3 cell = ivec3(floor(p / size));
    vec3 a = abs(normal);
    uint axis = a.x > a.y && a.x > a.z ? 0u : a.y > a.z ? 1u : 2u;
    uint side = axis * 2u + (normal[axis] < 0.0 ? 1u : 0u);
    uvec3 h = pcg3d(uvec3(cell) ^ uvec3(uint(int(log2(size)) + 64) << 24u, side << 28u, 0x5bd1e995u));
    return uvec2(h.x & (kRadianceCells - 1u), h.y | 1u);
}

int radianceFind(uvec2 key) {
    for (uint i = 0u; i < kRadianceProbes; ++i) {
        uint slot = (key.x + i) & (kRadianceCells - 1u);
        // Others may be claiming slots meanwhile.
        if (atomicLoad(pc.scene.radiance.keys.keys[slot], gl_ScopeDevice, 0, 0) == key.y) {
            return int(slot);
        }
    }
    return -1;
}

int radianceClaim(uvec2 key) {
    int slot = radianceFind(key);
    for (uint i = 0u; i < kRadianceProbes && slot < 0; ++i) {
        uint at = (key.x + i) & (kRadianceCells - 1u);
        uint held = atomicCompSwap(pc.scene.radiance.keys.keys[at], 0u, key.y);
        if (held == 0u || held == key.y) {
            slot = int(at);
        }
    }
    return slot;
}

// What a surface at p sends back; false: not known well enough yet.
bool radianceAt(vec3 p, vec3 normal, out vec3 radiance) {
    int slot = radianceFind(radianceKey(p, normal));
    if (slot < 0) {
        return false;
    }
    RadianceCell cell = pc.scene.radiance.cells.cells[slot];
    radiance = cell.radiance;
    return (cell.state & 0xffffu) >= kRadianceTrusted;
}

#endif
