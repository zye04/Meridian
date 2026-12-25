// What stands in a square of a kind's grid: asked by the pass that puts the real things there
// (land_stands.comp) and by the far view, which paints them where they are too small to stand.
#ifndef STAND_PLACE_GLSL
#define STAND_PLACE_GLSL
#include "placed_noise.glsl"

// layers(), without what is finer than `wide` metres: it is its own average.
float layersTo(vec2 p, float frequency, uint seed, int octaves, float wide) {
    p *= frequency;
    float height = 1.0, sum = 0.0, across = wide * frequency;
    for (int i = 0; i < octaves && across < 0.9; ++i, height *= 0.5, p *= 2.03, across *= 2.03) {
        sum += height * noise(p, seed + uint(i) * 17u);
    }
    return sum;
}

struct Stand { // must match GpuStand
    float every;
    float often;
    float low, high; // size
    float extent;    // how wide or tall it is at size 1, whichever is more, m
    float sunk;
    float upright;
    float tilt;
    float clump;     // m
    float clumped;
    uint firstMesh;
    uint meshCount;
    uint levels;
    float uneven;
    float dense;     // the share of its width that its leaves cover
    float steepness[4];
    float debris[4];
    float water[4];
    float stream[4];
    float altitude[4];
    float look[3];   // its colour from afar
    float wide;      // half of what it covers at size 1, m; 0: not painted
    float sway;      // how easily the wind bends it
    float beside;    // so many times more of it right beside a large stone
    uint stones;     // the kind of those, and 1; 0: they don't matter to it
    uint far;        // FarShapes: the mean of its shapes
    float squares;   // the mean of their sizes squared
    float blade;     // how wide its blades and leaves are, m at size 1
    uint layer;      // its permanent number: what stands where hangs on it, not on its place in the list
    uint covers[2];  // how much it belongs to each plant cover, 4 bits each; all 0: they don't matter to it
    uint parts;      // one more than its place among the TreeShapes (land_trees.comp); 0: it is no tree
    uint buried[2];  // as `covers`: the share of it that lies hidden there, under what they shed
    float bends;     // a tree: how easily it does so in the wind
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Stands { Stand v[]; };

struct StandMesh { // must match GpuStandMesh
    vec4 rows[3];
    uvec2 structure;
    float low, high; // along y
    uint customIndex;
    float look[3];   // this shape's colour from afar
    float stray;     // from the finest one of its shape, m at size 1
    uint far;        // FarShapes: what is left of its shape from afar
    float leaf;      // how wide a cell of its leaves' opacity map is, m at size 1; 0: it has none
    float spare;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer StandMeshes { StandMesh v[]; };

struct Standing {
    uint key;
    float luck;
    float size;
    vec2 at;
};

// What grows at a place (PlantCoverMap::Here, plant_cover.cpp): how much there is of the covers that
// meet there, eight at most, the share of open soil, the tint of all that grows there.
struct Cover {
    uint which;         // of the place's covers, 4 bits each
    vec4 first, second; // how much there is of the first four of them, of the next four
    float open;
    vec3 tint;
};
const Cover kNoCover = Cover(0u, vec4(0.0), vec4(0.0), 0.0, vec3(1.0));
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer CoverTexels { uint v[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer CoverTints { vec4 v[]; };
// Where two covers meet is no line that cells of 2 m can draw: it has tongues of some metres and a ragged rim. So the
// place is looked up beside itself. Must match PlantCoverMap::at().
vec2 coverRagged(vec2 p) {
    return p + 2.6 * vec2(noise(p * 0.21, 9501u), noise(p * 0.21, 9502u)) + 0.8 * vec2(noise(p * 0.83, 9503u), noise(p * 0.83, 9504u));
}
// `map`, `tints`: 0: the place has none. Must match PlantCoverMap::at().
Cover coverAt(uvec2 map, uvec2 tints, uvec2 size, float spacing, vec2 p) {
    if (map == uvec2(0u)) {
        return kNoCover;
    }
    vec2 at = clamp(p / spacing + 0.5 * vec2(size) - 0.5, vec2(0.0), vec2(size) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    Cover here = Cover(0u, vec4(0.0), vec4(0.0), 0.0, vec3(0.0));
    for (uint n = 0u; n < 4u; ++n) {
        uint t = CoverTexels(map).v[(corner.y + (n >> 1u)) * size.x + corner.x + (n & 1u)];
        float weight = ((n & 1u) == 0u ? 1.0 - f.x : f.x) * ((n >> 1u) == 0u ? 1.0 - f.y : f.y), share = float(t >> 8u & 255u) / 255.0;
        uint a = t & 15u, b = t >> 4u & 15u;
        here.which |= (t & 255u) << (8u * n);
        if (n < 2u) {
            here.first[2u * n] = weight * share;
            here.first[2u * n + 1u] = weight * (1.0 - share);
        } else {
            here.second[2u * n - 4u] = weight * share;
            here.second[2u * n - 3u] = weight * (1.0 - share);
        }
        here.open += weight * float(t >> 16u & 255u) / 255.0;
        here.tint += weight * (share * CoverTints(tints).v[a].rgb + (1.0 - share) * CoverTints(tints).v[b].rgb);
    }
    return here;
}
// PlantCoverMap::Here::shareOf().
float coverShare(Cover here, uint first, uint second) {
    float sum = 0.0;
    for (uint n = 0u; n < 8u; ++n) {
        uint c = here.which >> (4u * n) & 15u;
        sum += (n < 4u ? here.first[n] : here.second[n - 4u]) * float((c < 8u ? first : second) >> (4u * (c & 7u)) & 15u);
    }
    return sum / 15.0;
}
// How much of what belongs to them like that grows there; `covers` all 0: they don't matter to it.
float coverTimes(Cover here, uint first, uint second) {
    return (first | second) == 0u ? 1.0 : coverShare(here, first, second) * (1.0 - here.open);
}

float suits(float range[4], float value) { return ramp(range[0], range[1], value) * (1.0 - ramp(range[2], range[3], value)); }

uint standKey(Stands kinds, uint kind, ivec2 square) { return mixKeys(uint(square.x), uint(square.y), 7001u + kinds.v[kind].layer); }
float standLuck(uint key) { return chance(key, 1u); }
Standing standIn(Stands kinds, uint kind, ivec2 square) {
    Standing one;
    one.key = standKey(kinds, kind, square);
    one.luck = standLuck(one.key);
    // Most are small.
    one.size = kinds.v[kind].low * pow(kinds.v[kind].high / kinds.v[kind].low, pow(chance(one.key, 2u), 2.2));
    one.at = (vec2(square) + 0.05 + 0.9 * vec2(chance(one.key, 3u), chance(one.key, 4u))) * kinds.v[kind].every;
    return one;
}

// Things that grow do so unevenly: darker and lighter, greener and drier in drifts, the same
// for what stands there and for what is painted. `wide`: metres to a pixel.
vec2 grownDrift(vec2 p, float wide) { // how dark, how dry
    float tone = 0.0, dry = 0.0;
    if (wide < 2.5) {
        tone += 0.55 * noise(p * 0.37, 7301u) * (1.0 - smoothstep(0.8, 2.5, wide));
    }
    if (wide < 8.0) {
        tone += 0.8 * noise(p * 0.11, 7302u) * (1.0 - smoothstep(2.5, 8.0, wide));
        dry += 0.7 * noise(p * 0.07, 7303u) * (1.0 - smoothstep(3.0, 12.0, wide));
    }
    tone += 0.6 * noise(p * 0.031, 7304u);
    return vec2(tone, dry + noise(p * 0.017, 7305u));
}
vec3 driftTint(vec2 drift, float uneven) { return max(vec3(1.0) + uneven * (drift.x + drift.y * vec3(0.9, 0.15, -0.3)), 0.2); }
vec3 grownTint(vec2 p, float wide, float uneven) { return driftTint(grownDrift(p, wide), uneven); }

// How much of every kind stands where, and the drift, kept with a tile of the land (land_tile.comp,
// STANDS) for every 16th texel: four kinds to a number, square roots; then the drift, and the tint of what
// covers the ground (halves of it). Behind all else there.
const uint kStandCorners = 33u, kStandsFrom = 129u * 129u * 8u + 65u * 65u * 3u + 33u * 33u + 9u * 9u + 1u;
const float kDriftMost = 4.0;
uint standWords(uint kinds) { return (kinds + 3u) / 4u + 2u; }

// What stands on the land, for rays that look for nothing else (standsInTheWay).
const uint kStandMask = 0x02u; // kNonCasterMask elsewhere: what blends, which no ray looks for
// At the end of its range a thing is seen by ever fewer rays: these bits of their masks (four
// kinds of rays, 0x10 to 0x80). The others see it painted. `part`: how far, of its range.
const uint kAllSee = 0xF0u;
uint seenBy(uint key, float part) {
    uint n = min(uint((1.0 - smoothstep(0.78, 1.0, part)) * 4.0 + chance(key, 11u)), 4u);
    if (part >= 1.0) {
        return 0u;
    }
    uint bits = (1u << n) - 1u, by = key & 3u;
    return (((bits << by) | (bits >> (4u - by))) & 15u) << 4;
}
// Bounced light meets plants only so near; further off, their colour on the ground.
const float kPlantsBounce = 14.0;

// Nothing on land ends along a line: tongues, then patches, then a ragged rim. The same for
// the ground's layers (groundAt) and what grows on them. `causes`: steepness in degrees,
// debris, water, stream; `altitude` goes with them.
vec4 raggedCauses(vec2 p, vec4 causes, inout float altitude, float wide) {
    float tongues = layersTo(p, 0.026, 301u, 3, wide), patches = layersTo(p, 0.17, 302u, 3, wide), rim = layersTo(p, 1.3, 303u, 2, wide);
    altitude += 60.0 * tongues;
    return causes + vec4(3.0 * patches + 1.5 * rim, 0.14 * tongues + 0.12 * patches + 0.05 * rim, 0.08 * tongues + 0.05 * patches, 0.10 * patches + 0.06 * rim);
}

uint shapeOf(Stands kinds, uint kind, uint key) {
    uint shapes = kinds.v[kind].meshCount / kinds.v[kind].levels;
    return min(uint(chance(key, 9u) * float(shapes)), shapes - 1u);
}

// (Read through the pointer, a member at a time: whole copies fill the registers.)
// The share of the squares that has one: there is one where the luck is less. `causes`:
// steepness in degrees, debris, water, stream.
// `grouped`: false for the average over its groups.
float standShare(Stands kinds, uint kind, vec2 p, vec4 causes, Cover cover, float altitude, bool grouped, float wide) {
    float much = kinds.v[kind].often * suits(kinds.v[kind].steepness, causes.x) * suits(kinds.v[kind].debris, causes.y) * suits(kinds.v[kind].water, causes.z) *
                 suits(kinds.v[kind].stream, causes.w) * suits(kinds.v[kind].altitude, altitude);
    if (much > 0.0) {
        much *= coverTimes(cover, kinds.v[kind].covers[0], kinds.v[kind].covers[1]);
    }
    if (much > 0.0 && (kinds.v[kind].buried[0] | kinds.v[kind].buried[1]) != 0u) {
        much *= 1.0 - coverShare(cover, kinds.v[kind].buried[0], kinds.v[kind].buried[1]);
    }
    if (!grouped) {
        return much * mix(1.0, 0.45, kinds.v[kind].clumped);
    }
    if (much > 0.0 && kinds.v[kind].clumped > 0.0) {
        much *= mix(1.0, ramp(-0.05, 0.35, layersTo(p, 1.0 / kinds.v[kind].clump, 7100u + kinds.v[kind].layer, 3, wide)), kinds.v[kind].clumped);
    }
    return much;
}

// The land's causes at a place: whoever asks for standsBeside() says where they are.
vec4 standCauses(vec2 p);

// Large stones near a place: x: it lies under one; y: right beside one.
vec2 standsBeside(Stands kinds, uint which, vec2 p, float altitude) {
    ivec2 first = ivec2(floor(p / kinds.v[which].every - 0.5));
    vec2 found = vec2(0.0);
    for (int n = 0; n < 4; ++n) {
        Standing one = standIn(kinds, which, first + ivec2(n & 1, n >> 1));
        float away = distance(p, one.at) / (kinds.v[which].wide * one.size);
        if (one.luck >= kinds.v[which].often || away > 2.6) {
            continue;
        }
        float its = altitude;
        vec4 causes = raggedCauses(one.at, standCauses(one.at), its, 0.0);
        if (one.luck < standShare(kinds, which, one.at, causes, kNoCover, its, true, 0.0)) { // (stones: no cover matters to them)
            found = max(found, vec2(1.0 - smoothstep(0.72, 1.0, away), smoothstep(0.8, 1.05, away) * (1.0 - smoothstep(1.3, 2.6, away))));
        }
    }
    return found;
}

#endif
