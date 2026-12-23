// What stands in a square of a kind's grid: asked by the pass that puts the real things there
// (land_stands.comp) and by the far view, which paints them where they are too small to stand.
#ifndef STAND_PLACE_GLSL
#define STAND_PLACE_GLSL
#include "placed_noise.glsl"

struct Stand { // must match GpuStand
    float every;
    float often;
    float low, high; // size
    float seen;      // so many times its size
    float sunk;
    float upright;
    float tilt;
    float clump;     // m
    float clumped;
    uint firstMesh;
    uint meshCount;
    uint levels;
    float fine;
    float uneven;
    uint spare;
    float steepness[4];
    float debris[4];
    float water[4];
    float stream[4];
    float altitude[4];
    float look[3];   // its colour from afar
    float wide;      // half of what it covers at size 1, m; 0: not painted
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Stands { Stand v[]; };

struct Standing {
    uint key;
    float luck;
    float size;
    vec2 at;
};

float suits(float range[4], float value) { return ramp(range[0], range[1], value) * (1.0 - ramp(range[2], range[3], value)); }

Standing standIn(Stand s, uint kind, ivec2 square) {
    Standing one;
    one.key = mixKeys(uint(square.x), uint(square.y), 7001u + kind);
    one.luck = chance(one.key, 1u);
    // Most are small.
    one.size = s.low * pow(s.high / s.low, pow(chance(one.key, 2u), 2.2));
    one.at = (vec2(square) + 0.05 + 0.9 * vec2(chance(one.key, 3u), chance(one.key, 4u))) * s.every;
    return one;
}

// Things that grow do so unevenly: darker and lighter, greener and drier in drifts, the same
// for what stands there and for what is painted. `wide`: metres to a pixel.
vec3 grownTint(vec2 p, float wide, float uneven) {
    float tone = 0.0, dry = 0.0;
    if (wide < 2.5) {
        tone += 0.55 * noise(p * 0.37, 7301u) * (1.0 - smoothstep(0.8, 2.5, wide));
    }
    if (wide < 8.0) {
        tone += 0.8 * noise(p * 0.11, 7302u) * (1.0 - smoothstep(2.5, 8.0, wide));
        dry += 0.7 * noise(p * 0.07, 7303u) * (1.0 - smoothstep(3.0, 12.0, wide));
    }
    tone += 0.6 * noise(p * 0.031, 7304u);
    dry += noise(p * 0.017, 7305u);
    return max(vec3(1.0 + uneven * (tone + 0.9 * dry), 1.0 + uneven * (tone + 0.15 * dry), 1.0 + uneven * (tone - 0.3 * dry)), 0.2);
}

// The share of the squares that has one: there is one where the luck is less. `causes`:
// steepness in degrees, debris, water, stream.
float standShare(Stand s, uint kind, vec2 p, vec4 causes, float altitude) {
    float much = s.often * suits(s.steepness, causes.x) * suits(s.debris, causes.y) * suits(s.water, causes.z) *
                 suits(s.stream, causes.w) * suits(s.altitude, altitude);
    if (much > 0.0 && s.clumped > 0.0) {
        much *= mix(1.0, ramp(-0.05, 0.35, layers(p.x / s.clump, p.y / s.clump, 7100u + kind, 3)), s.clumped);
    }
    return much;
}

#endif
