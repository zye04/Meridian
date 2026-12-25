// What stands on the land, as records of the traced scene: shared by those who say where something
// stands (land_stands.comp by rule, land_trees.comp from records). They fill in `scene_` first.

#include "tree_moves.glsl"

struct TlasInstance {
    vec4 rows[3];
    uint customIndexMask;
    uint sbtOffsetFlags;
    uvec2 blasAddress;
};
layout(buffer_reference, std430, buffer_reference_align = 16) writeonly buffer Records { TlasInstance v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) buffer Counter { // must match GpuStandView
    uint count;
    float shadow; // a thing's shadow is up to so many times as long as the thing
    uvec2 left;   // LeftSquares; 0: nothing has left the land
    vec4 sides[4]; // the view's, from the eye, pointing inwards
    vec4 light;    // the way to the sun, or the moon: where shadows come from
};

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer LeftSquares { // must match GpuLeftSquare
    ivec4 v[]; // square, layer, whether there is one; the first is the head: what to mask a hash with
};

struct StandScene {
    StandMeshes meshes;
    Records records;
    Counter counter;
    uint most;   // records there is room for
    float pixel; // its width over its distance
};
StandScene scene_;
bool moves_ = false;   // whether what is put there next has a before (Moves)
Moves movesTo_;
vec3 footBefore_;      // `foot` and `turn` of a frame ago
mat3 turnBefore_;

// So near that the light around the eye meets it, seen or not.
bool lights(vec3 off, float extent) { return dot(off, off) <= (kPlantsBounce + 20.0 * extent) * (kPlantsBounce + 20.0 * extent); }

// Whether the eye can see a thing so large there, or its shadow, or the light around the eye meets it.
bool matters(vec3 off, float extent) {
    float around = extent * (1.5 + scene_.counter.shadow);
    if (!lights(off, extent)) {
        for (int k = 0; k < 4; ++k) {
            if (dot(off, scene_.counter.sides[k].xyz) < -around) {
                return false;
            }
        }
    }
    return true;
}

// One mesh as a record that the rays of `mask` meet. False: there is no room for more.
bool putMesh(StandMesh mesh, uint mask, uint key, float far, float scale, vec3 foot, mat3 turn) {
    uint at = atomicAdd(scene_.counter.count, 1u);
    if (at >= scene_.most) {
        return false;
    }
    vec3 origin = foot;
    mat3 own = transpose(mat3(mesh.rows[0].xyz, mesh.rows[1].xyz, mesh.rows[2].xyz)), linear = turn * own;
    origin += turn * vec3(mesh.rows[0].w, mesh.rows[1].w, mesh.rows[2].w);
    TlasInstance record;
    for (int row = 0; row < 3; ++row) {
        record.rows[row] = vec4(linear[0][row], linear[1][row], linear[2][row], origin[row]);
    }
    record.customIndexMask = (mesh.customIndex & 0xFFFFFFu) | (mask << 24);
    // Its own number for as long as it stands (ray_hit.glsl: its shade). Where it is wouldn't do:
    // wind and levels move that. Ray queries leave the offset alone. And faces are not culled.
    // Where its leaves' opacity map is finer than a pixel, the GPU takes it as it is and asks no
    // shader about what lies on an edge (VK_GEOMETRY_INSTANCE_FORCE_OPACITY_MICROMAP_2_STATE_BIT).
    bool fine = mesh.leaf > 0.0 && mesh.leaf * scale < scene_.pixel * far;
    record.sbtOffsetFlags = (fine ? 0x11000000u : 0x01000000u) | uint(chance(key, 12u) * 16777215.0);
    record.blasAddress = mesh.structure;
    scene_.records.v[at] = record;
    if (moves_) {
        vec3 inside = vec3(mesh.rows[0].w, mesh.rows[1].w, mesh.rows[2].w), way = footBefore_ + turnBefore_ * inside - origin;
        mat3 change = turnBefore_ * inverse(turn) - mat3(1.0);
        putMove(movesTo_, at, change, way);
    }
    return true;
}

// `seen`: by which rays (seenBy()). `scale`: the largest in `turn`, which takes its model into the
// world about `foot`, where the model has its zero. `apart`: how far apart its kinds of rays turn to the
// next level: 1 as a rule; 0, all at once, saves the second record and is for what is small in the picture.
// `parts`: the kinds of rays that see its parts instead (land_trees.comp); bounced light always meets the whole.
// `least`: the finest level that bounced light meets: where that is as dense from within as the finest one, its
// rays needn't find their way through millions of triangles.
void putThing(Stand s, uint shape, uint key, uint seen, float far, float scale, vec3 foot, mat3 turn, float apart, uint parts, uint least) {
    // Each kind of rays sees the simplest level that strays by less than a fourth of a pixel: one
    // can't be told from the other there. The kinds turn to the next one a fourth of a doubling apart, so
    // that both are in the picture on the way, and none ever comes at once (as the land's tiles do).
    uint first_ = s.firstMesh + shape * s.levels, level[4], last = 0u;
    for (uint k = 0u; k < 4u; ++k) {
        float may = 0.25 * scene_.pixel * far / scale * exp2(0.25 * apart * (float(k) - 1.5) + 0.4 * (chance(key, 10u) - 0.5));
        level[k] = 0u;
        while (level[k] + 1u < s.levels && scene_.meshes.v[first_ + level[k] + 1u].stray < may) {
            ++level[k];
        }
        last = max(last, level[k]);
    }
    uint bounces = max(last, min(least, s.levels - 1u));
    for (uint l = level[0]; l <= last; ++l) {
        uint kinds = 0u; // that see this level
        for (uint k = 0u; k < 4u; ++k) {
            kinds |= level[k] == l ? 0x10u << k : 0u;
        }
        StandMesh mesh = scene_.meshes.v[first_ + l];
        uint mask = mesh.customIndex >> 24;
        if (seen != kAllSee || kinds != kAllSee || parts != 0u || bounces != last) {
            // Bounced light meets the simplest one, once all of it stands there.
            mask = (seen & kinds & ~parts) | (seen == kAllSee && l == bounces ? 0x08u : 0u); // kWholeMask
        }
        if (s.uneven > 0.0 && far > kPlantsBounce) {
            mask &= ~0x08u;
        }
        mask |= seen == kAllSee && l == bounces ? kStandMask : 0u;
        if (kinds == 0u || mask == 0u) {
            continue;
        }
        if (!putMesh(mesh, mask, key, far, scale, foot, turn)) {
            return;
        }
    }
    if (bounces != last && seen == kAllSee) {
        putMesh(scene_.meshes.v[first_ + bounces], 0x08u | kStandMask, key, far, scale, foot, turn);
    }
}
