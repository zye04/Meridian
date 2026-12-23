// Chance and noise that depend on nothing but place. The same as placed_noise.h, number
// for number: what the CPU and the GPU make has to fit together.
#ifndef PLACED_NOISE_GLSL
#define PLACED_NOISE_GLSL

float ramp(float a, float b, float x) { // smooth() there
    x = clamp((x - a) / (b - a), 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

uint mixKeys(uint a, uint b, uint c) {
    uint h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    return h ^ (h >> 15);
}
uint mixKeys(uint a, uint b) { return mixKeys(a, b, 0u); }
float chance(uint a, uint b, uint c) { return float(mixKeys(a, b, c) >> 8) * 5.9604644775390625e-8; }
float chance(uint a, uint b) { return chance(a, b, 0u); }
float bell(uint a, uint b, uint c) {
    return sqrt(-2.0 * log(max(chance(a, b, c * 2u + 101u), 1e-6))) * cos(6.2831853 * chance(a, b, c * 2u + 102u));
}

float noise(vec2 p, uint seed) {
    vec2 cell = floor(p);
    ivec2 i = ivec2(cell);
    p -= cell;
    uvec4 h = uvec4(mixKeys(uint(i.x), uint(i.y), seed), mixKeys(uint(i.x + 1), uint(i.y), seed),
                    mixKeys(uint(i.x), uint(i.y + 1), seed), mixKeys(uint(i.x + 1), uint(i.y + 1), seed));
    vec4 angle = vec4(h & 255u) * (6.2831853 / 256.0);
    vec4 corners = cos(angle) * vec4(p.x, p.x - 1.0, p.x, p.x - 1.0) + sin(angle) * vec4(p.y, p.y, p.y - 1.0, p.y - 1.0);
    vec2 u = p * p * p * (p * (p * 6.0 - 15.0) + 10.0);
    return 1.5 * mix(mix(corners.x, corners.y, u.x), mix(corners.z, corners.w, u.x), u.y);
}
float noise(float x, float y, uint seed) { return noise(vec2(x, y), seed); }

float layers(vec2 p, uint seed, int octaves, float gain) {
    float height = 1.0, sum = 0.0;
    for (int i = 0; i < octaves; ++i, height *= gain, p *= 2.03) {
        sum += height * noise(p, seed + uint(i) * 17u);
    }
    return sum;
}
float layers(float x, float y, uint seed, int octaves) { return layers(vec2(x, y), seed, octaves, 0.5); }
float layers(float x, float y, uint seed, int octaves, float gain) { return layers(vec2(x, y), seed, octaves, gain); }

#endif
