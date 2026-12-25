// The land's rock and ground, point by point: rock.cpp and ground_cover.cpp for the GPU.
// A change there needs the same change here; `land.check` compares the two.
#ifndef LAND_MAKE_GLSL
#define LAND_MAKE_GLSL
#include "stand_place.glsl"

layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Floats { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Uints { uint v[]; };
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer Pairs { uvec2 v[]; };

// Must match GpuMadeSurface, GpuGroundLayer, GpuLandMake (gpu_types.h).
struct MadeSurface {
    uvec2 texels; // Pairs of halves: red green, blue height; every level after the other
    uint size;
    float metres;
};
struct GroundLayer {
    MadeSurface scan;
    float piece;
    float relief;
    float rockColour;
    float damp;
    float low;
    float spread;
    float ofBeds;
    float cushionHigh; // m
    float steepness[4];
    float debris[4];
    float water[4];
    float stream[4];
    float altitude[4];
    uint covers[2]; // as a Stand's
    float cushionWide; // m; 0: it doesn't grow in cushions
    float middle;      // so high over `low` half of it lies, m
};
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer LandMake {
    uvec2 beds;    // Floats, 8 a bed: bottom, thickness, back, thin, tint (3), 0
    uvec2 loud;    // Floats: what catches the eye in the worn scan, summed over 2 x 2 squares
    uvec2 causes;  // Uints: steepness (of 90 degrees), debris, water, stream, 8 bits each
    uint heightTexture; // the terrain's own, bindless; its levels as HeightLevels'
    uint heightLevels;
    uvec2 bands;   // Floats, 4 a band, as LandLook's
    MadeSurface worn;
    uint bedCount;
    uint loudSize;
    float massiveBed;
    float lean;
    float longCracks;
    float gullies;
    float gullyDepth;
    float slabs;
    float roughness;
    float weather;
    uint faceCount;
    float faces[12];
    float dip[2];
    float mean[3];
    float rockSteepness[2];
    uint causesWidth;
    uint causesHeight;
    float causesSpacing;
    uint heightsWidth;
    uint heightsHeight;
    float heightsSpacing;
    float minHeight;
    float heightScale;
    float bandBottom;
    float bandStep;
    uint bandCount;
    uint layerCount;
    float rockMean;     // RockFace::meanDepth()
    float upright;
    GroundLayer layers[10];
    uvec2 kinds;        // Stands, all that stands on it
    uint kindCount;
    uint spare;
    uvec2 fallen;       // Uints: GroundCover::fallenTexels()
    uvec2 cover;        // CoverTexels: PlantCoverMap::texels(), laid out as the causes; 0: none
    uvec2 coverTints;
};

LandMake make;

vec4 surfaceAt(MadeSurface surface, vec2 uv, float cell) {
    float texels = max(cell * float(surface.size) / surface.metres, 1.0);
    uint level = uint(log2(texels) + 0.5), row = max(surface.size >> level, 4u);
    uint first = (surface.size * surface.size - row * row) / 3u * 4u;
    vec2 at = uv / surface.metres * float(row) - 0.5;
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    vec4 sum = vec4(0.0);
    for (int k = 0; k < 4; ++k) {
        ivec2 place = (corner + ivec2(k & 1, k >> 1)) & int(row - 1u);
        uvec2 t = Pairs(surface.texels).v[first + uint(place.y) * row + uint(place.x)];
        sum += vec4(unpackHalf2x16(t.x), unpackHalf2x16(t.y)) * (((k & 1) == 0 ? 1.0 - f.x : f.x) * ((k >> 1) == 0 ? 1.0 - f.y : f.y));
    }
    return sum; // colour, height
}

struct Bed {
    float bottom, thickness, back;
    bool thin;
    vec3 tint;
};
Bed bedAt(int k) {
    Floats f = Floats(make.beds);
    uint i = uint(k) * 8u;
    return Bed(f.v[i], f.v[i + 1u], f.v[i + 2u], f.v[i + 3u] > 0.5, vec3(f.v[i + 4u], f.v[i + 5u], f.v[i + 6u]));
}
float bedEdge(int k, float x) {
    Floats f = Floats(make.beds);
    float thinner = min(f.v[uint(k) * 8u + 1u], f.v[uint(max(k - 1, 0)) * 8u + 1u]), n = float(k);
    return f.v[uint(k) * 8u] + 0.22 * thinner * noise(x * 0.33, n * 7.3, 21u) + min(0.012, 0.1 * thinner) * layers(x * 3.1, n * 3.7, 22u, 4);
}

float loudness(vec2 uv, float width, float height) {
    uint size = make.loudSize, side = 2u * size + 1u;
    float scale = float(size) / make.worn.metres;
    uint x = uint(uv.x * scale) % size, y = uint(uv.y * scale) % size;
    uint w = clamp(uint(width * scale), 1u, size), h = clamp(uint(height * scale), 1u, size);
    Floats f = Floats(make.loud);
    return (f.v[(y + h) * side + x + w] - f.v[y * side + x + w] - f.v[(y + h) * side + x] + f.v[y * side + x]) / float(w * h);
}

float flatFaces(vec2 p, float width, float height, float slope, uint seed) {
    float u = p.x / width, v = p.y / height, highest = -1e9;
    int i = int(floor(u)), j = int(floor(v));
    for (int b = j - 1; b <= j + 1; ++b) {
        for (int a = i - 1; a <= i + 1; ++a) {
            uint key = mixKeys(uint(a), uint(b), seed);
            float du = u - float(a) - 0.15 - 0.7 * chance(key, 1u), dv = v - float(b) - 0.15 - 0.7 * chance(key, 2u);
            float beyond = max(0.0, sqrt(du * du + dv * dv) - 0.55);
            highest = max(highest, width * slope * (0.5 * chance(key, 3u) + (2.0 * chance(key, 4u) - 1.0) * du +
                                                    0.7 * (2.0 * chance(key, 5u) - 1.0) * dv - 5.0 * beyond * beyond));
        }
    }
    return highest;
}

struct RockPoint {
    float depth;
    vec3 colour;
    float shade;
    float broad; // its large forms alone, with ledges and corners evened out: what soil lies on
    float loose; // 0 to 1, of its whole block: where rock ends, the loosest have gone first
    vec4 seams; // how far its bed goes on down and up, and its block to either side, m
};

// RockFace::band() by its table: tint, and how far out the beds stand, over `wide` metres.
vec4 bandOver(float height, float wide) {
    Floats bands = Floats(make.bands);
    float level = clamp(log2(max(wide / make.bandStep, 1.0)), 0.0, float(max(findMSB(make.bandCount), 2)) - 2.0);
    vec4 result = vec4(0.0);
    for (uint k = 0u; k < 2u; ++k) {
        uint l = uint(level) + k, count = make.bandCount >> l, first = 2u * make.bandCount - ((2u * make.bandCount) >> l);
        float at = clamp((height - make.bandBottom) / (make.bandStep * float(1u << l)) - 0.5, 0.0, float(count) - 1.001);
        uint n = 4u * (first + uint(at));
        result += mix(vec4(bands.v[n], bands.v[n + 1u], bands.v[n + 2u], bands.v[n + 3u]), vec4(bands.v[n + 4u], bands.v[n + 5u], bands.v[n + 6u], bands.v[n + 7u]), fract(at)) * (k == 0u ? 1.0 - fract(level) : fract(level));
    }
    return result;
}

float edgeDepth(float d, float open, uint which, float along, Bed bed, uint bedKey, float broken, float ragged, float cell) {
    float n = float(which), z = 0.0;
    float chip = clamp(0.5 + 0.8 * noise(along * 3.3, n * 0.37, 71u), 0.0, 1.0);
    float rounded = 0.002 + (bed.thin ? 0.012 : 0.045) * chip * chip * open * open;
    if (d < rounded) {
        z -= 0.8 * rounded * (1.0 - d / rounded) * (1.0 - d / rounded);
    }
    float gap = 0.018 * open * open * open * clamp(0.35 + noise(along * 1.6, n * 0.7, 72u), 0.0, 1.0);
    if (gap > 0.0004) {
        z -= 0.16 * min(1.0, gap / (0.7 * cell)) * (1.0 - ramp(0.5 * gap, 0.5 * gap + max(cell, 0.003), d));
    }
    if (!bed.thin) {
        float bite = (noise(along * 1.9, n * 0.91, 74u) + 0.35 * noise(along * 6.1, n * 0.91, 75u) - 0.28 - 0.25 * (1.0 - broken)) * 0.16 * min(1.0, 3.0 * bed.thickness) + 0.05 * ragged;
        if (bite > 0.0) {
            z -= (0.008 + 0.05 * chance(which, 76u, bedKey)) * (1.0 - ramp(bite - 0.012, bite, d));
        }
    }
    return z;
}
float contactOpen(int upper, float broken) {
    Floats f = Floats(make.beds);
    bool massive = f.v[uint(upper) * 8u + 1u] >= make.massiveBed && f.v[uint(upper - 1) * 8u + 1u] >= make.massiveBed;
    float open = chance(uint(upper), 73u) * (massive ? 0.4 : 1.0) * (0.45 + 0.6 * broken);
    return open < 0.45 ? 0.7 * open : open;
}
float leafDepth(float x, float m, uint bedKey) {
    return 0.016 * noise(x * (0.8 + 2.5 * chance(uint(int(m)), bedKey, 69u)), m * 3.3, 66u) + 0.007 * layers(x * 6.5, m * 5.7, 70u, 3);
}

// RockFace::at(). tilt: how the beds rise along the face, how much where x is 0, and how far the
// land goes back a metre up.
RockPoint rockAt(float x, float y, vec3 tilt, float cell) {
    float s = y - tilt.y - tilt.x * x - 0.22 * noise(x * 0.09, 0.5, 31u) - 0.05 * noise(x * 0.41, 0.5, 32u);
    int below = 0, over = int(make.bedCount); // the first bed whose bottom lies over s
    Floats beds = Floats(make.beds);
    while (below < over) {
        int middle = (below + over) / 2;
        if (s < beds.v[uint(middle) * 8u]) {
            over = middle;
        } else {
            below = middle + 1;
        }
    }
    int k = clamp(below - 1, 1, int(make.bedCount) - 3);
    if (s < bedEdge(k, x)) {
        --k;
    } else if (s >= bedEdge(k + 1, x)) {
        ++k;
    }
    Bed bed = bedAt(k);
    uint bedKey = uint(k);
    float bedNumber = float(k), fromBottom = s - bedEdge(k, x), toTop = bedEdge(k + 1, x) - s, up = s - bed.bottom;

    float apart = bed.thickness >= make.massiveBed ? 1.3 * make.massiveBed : clamp(bed.thickness * (1.1 + 1.9 * chance(bedKey, 40u)), 0.32, 1.05);
    float jagged = 0.018 * layers(s * 5.0, x * 0.5, 41u + bedKey, 4) + 0.05 * noise(s * 1.7, bedNumber * 1.7, 42u);
    int near = int(floor((x - make.lean * up) / apart)) - 1, block = near;
    float left = -1e9, right = 1e9;
    for (int i = near - 1; i <= near + 4; ++i) {
        if ((i & 1) != 0 && chance(uint(i), bedKey, 44u) <= 0.62) {
            continue;
        }
        uint h = mixKeys(uint(i), bedKey, 43u);
        float at = (float(i) + 0.5 + 0.47 * (2.0 * chance(h, 1u) - 1.0)) * apart + (chance(h, 2u) - 0.5) * (chance(h, 5u) < 0.3 ? 1.1 : 0.35) * up +
                   make.lean * up + jagged * (0.4 + 1.2 * chance(h, 3u));
        if (at <= x && at > left) {
            left = at;
            block = i;
        }
        if (at > x && at < right) {
            right = at;
        }
    }
    float toLeft = left < -1e8 ? apart : x - left, toRight = right > 1e8 ? apart : right - x;
    uint id = mixKeys(uint(block), bedKey, 45u);
    float openLeft = chance(uint(block), bedKey, 46u), openRight = chance(mixKeys(uint(int((x + toRight) * 7.0)), bedKey), 46u);

    float gully = 0.0;
    int longNear = int(floor((x - make.lean * y) / make.longCracks));
    for (int m = longNear - 1; m <= longNear + 1; ++m) {
        uint h = mixKeys(uint(m), 77u);
        float number = float(m);
        if (noise(y * 0.16, number * 5.0, 49u) < -0.25) {
            continue;
        }
        float at = (number + 0.5 + 0.4 * (2.0 * chance(h, 1u) - 1.0)) * make.longCracks + 1.2 * noise(y * 0.09, number * 4.0, 47u) + make.lean * y + 0.10 * layers(y * 0.9, number * 3.0, 48u, 5, 0.55);
        float from = x - at;
        if (chance(h, 6u) < make.gullies) {
            float wide = (0.35 + 1.1 * chance(h, 7u)) * (1.0 + 0.5 * noise(y * 0.35, number * 2.0, 110u));
            float within = 1.0 - abs(from + 0.10 * noise(y * 1.7, x, 111u)) / wide;
            gully = max(gully, within * wide * make.gullyDepth * ramp(-0.35, 0.2, noise(y * 0.07, number * 9.0, 112u)));
        }
        if (from >= 0.0 && from < toLeft) {
            toLeft = from;
            openLeft = 0.55 + 0.45 * chance(h, 5u);
            id = mixKeys(id, uint(m), 50u);
        } else if (from < 0.0 && -from < toRight) {
            toRight = -from;
            openRight = 0.55 + 0.45 * chance(h, 5u);
        }
    }

    float broken = ramp(-0.35, 0.45, layers(x * 0.075, y * 0.11, 100u, 3)), loose = 0.2 + 1.2 * broken;
    openLeft *= 0.25 + 0.85 * broken;
    openRight *= 0.25 + 0.85 * broken;

    float width = toLeft + toRight, middle = x - toLeft + 0.5 * width, bedMiddle = bed.bottom + 0.5 * bed.thickness;
    float qx = x - middle, qy = s - bedMiddle;
    float blockX = (float(block) + 0.5) * apart, blockY = bedMiddle + tilt.y + tilt.x * blockX;
    float wx = x + 0.22 * (blockX + make.lean * qy - x) + 0.35 * layers(y * 0.5, x * 0.1, 108u, 3);
    float wy = y + 0.22 * (blockY - y) + 0.30 * layers(x * 0.4, y * 0.1, 109u, 3);
    float z = bed.back - gully;
    for (uint i = 0u; i < make.faceCount; ++i) {
        z += flatFaces(vec2(wx - 0.5 * make.lean * wy, wy), make.faces[3u * i], make.faces[3u * i + 1u], make.faces[3u * i + 2u], 58u + i);
    }
    z += tilt.z * make.upright * (0.55 + 0.6 * chance(id, 17u)) * qy;
    z += loose * (0.013 * bell(id, 1u, 0u) + qx * 0.028 * bell(id, 2u, 0u) + qy * 0.045 * bell(id, 3u, 0u));
    z -= 0.50 * make.slabs * ramp(0.24, 0.30, layers(blockX * 0.10, bedMiddle * 0.17, 101u, 3) + 0.06 * noise(x * 0.5, y * 0.5, 106u));
    z -= 0.28 * make.slabs * ramp(0.30, 0.318, layers(x * 0.13, y * 0.19, 103u, 3) + 0.09 * layers(x * 0.9, y * 1.2, 102u, 5, 0.55));
    z += 0.06 * layers(x * 0.35, y * 0.35, 61u, 3) + 0.045 * layers(x * 0.55, bedNumber * 5.1, 67u, 3) + 0.035 * noise(float(block) * 0.45 + 0.3, bedNumber * 2.7, 68u);
    if (!bed.thin && chance(id, 4u) < 0.055 * broken) {
        z -= 0.07 + 0.15 * chance(id, 5u);
    }

    float broad = z - bed.back - tilt.z * make.upright * (0.55 + 0.6 * chance(id, 17u)) * qy + bandOver(s, 2.4).w;

    float bx = x + 50.0 * chance(id, 6u), by = s + 50.0 * chance(id, 7u);
    z += 0.009 * make.roughness * (bed.thin ? 0.5 : 0.5 + chance(id, 8u)) * layers(bx * 1.7, by * 2.3, 62u, 3);
    float ragged = 0.13 * layers(bx * 7.0, by * 9.0, 63u, 5, 0.6);
    for (uint q = 0u; q < 3u; ++q) {
        float n = float(q), limit = 0.10 + 0.75 * chance(id, 9u, q);
        z -= (0.003 + 0.022 * chance(id, 10u, q) / (1.0 + n)) *
             ramp(limit, limit + 0.02 + 0.10 * chance(id, 16u, q), layers(bx * (0.55 + 0.5 * n), by * (1.5 + 1.6 * n), 64u + q, 2) + ragged);
    }
    if (!bed.thin && chance(id, 11u) < 0.30) {
        float angle = 6.2831853 * chance(id, 12u), ux = cos(angle), uy = sin(angle);
        float reach = 0.5 * (abs(ux) * width + abs(uy) * bed.thickness);
        z -= max(qx * ux + qy * uy - reach * (0.45 + 0.4 * chance(id, 13u)) + 0.07 * ragged, 0.0) * (0.25 + 0.5 * chance(id, 14u));
    }
    if (bed.thin) {
        float q = s * 38.0 + 0.5 * noise(x * 0.5, s * 3.0, 66u), n = floor(q), e = q - n;
        z += mix(leafDepth(x, n, bedKey), leafDepth(x, n + 1.0, bedKey), ramp(0.86, 1.0, e)) - 0.004 * (1.0 - ramp(0.0, 0.16, e));
    }

    z += edgeDepth(toLeft, openLeft, uint(block) & 1023u, s, bed, bedKey, broken, ragged, cell);
    z += edgeDepth(toRight, openRight, (uint(block) & 1023u) ^ 512u, s, bed, bedKey, broken, ragged, cell);
    z += edgeDepth(fromBottom, contactOpen(max(k, 1), broken), bedKey, x, bed, bedKey, broken, ragged, cell);
    z += edgeDepth(toTop, contactOpen(k + 1, broken), bedKey + 1u, x, bed, bedKey, broken, ragged, cell);

    vec3 tint = bed.tint * ((1.0 + 0.07 * bell(id, 15u, 0u)) * (1.0 + 0.07 * layers(x * 0.5, s * 13.0, 81u, 3) + 0.20 * layers(x * 0.13, y * 0.16, 82u, 4)));
    float wet = make.weather * ramp(-0.05, 0.6, noise(x * 0.23, y * 0.15, 83u) + 0.15) * ramp(-0.15, 0.6, layers(x * 3.1, y * 0.21, 84u, 4));
    float pale = make.weather * ramp(0.1, 0.8, layers(x * 0.4 + 9.0, s * 0.8, 85u, 4));
    tint *= mix(vec3(1.0), vec3(0.52, 0.58, 0.70), 0.85 * min(wet, 1.0));
    tint *= mix(vec3(1.0), vec3(1.02, 1.22, 1.40), 0.5 * min(pale, 1.0));

    float best = 1e9;
    vec2 piece = vec2(0.0);
    for (uint c = 0u; c < 8u; ++c) {
        vec2 uv = vec2(chance(id, 21u, c), chance(id, 22u, c)) * make.worn.metres;
        float loud = loudness(uv, min(1.5 * apart, 1.6), min(bed.thickness + 0.1, 1.4)) * (0.75 + 0.5 * chance(id, 23u, c));
        if (loud < best) {
            best = loud;
            piece = uv;
        }
    }
    float across = x - blockX, u = chance(id, 20u) < 0.5 ? -across : across + 0.2, v = bed.bottom + bed.thickness + 0.05 - s;
    float turn = 0.05 * (chance(id, 24u) - 0.5);
    vec4 t = surfaceAt(make.worn, piece + vec2(u + turn * v, v - turn * u), cell);
    return RockPoint(z + t.w, t.rgb * tint, dot(tint, vec3(0.2126, 0.7152, 0.0722)), broad, chance(id, 18u), vec4(fromBottom, toTop, toLeft, toRight));
}

float within(float range[4], float value) { return ramp(range[0], range[1], value) * (1.0 - ramp(range[2], range[3], value)); }

vec4 causesAt(vec2 xz) { // steepness in degrees, debris, water, stream
    vec2 size = vec2(make.causesWidth, make.causesHeight);
    vec2 at = clamp(xz / make.causesSpacing + 0.5 * size - 0.5, vec2(0.0), size - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec4 sum = vec4(0.0);
    for (uint k = 0u; k < 4u; ++k) {
        uint t = Uints(make.causes).v[(corner.y + (k >> 1u)) * make.causesWidth + corner.x + (k & 1u)];
        sum += unpackUnorm4x8(t) * vec4(90.0, 1.0, 1.0, 1.0) *
               (((k & 1u) == 0u ? 1.0 - f.x : f.x) * ((k >> 1u) == 0u ? 1.0 - f.y : f.y));
    }
    return sum;
}

Cover plantsAt(vec2 xz) { return coverAt(make.cover, make.coverTints, uvec2(make.causesWidth, make.causesHeight), make.causesSpacing, coverRagged(xz)); }

vec4 splineWeights(float t) {
    float a = 1.0 - t;
    return vec4(a * a * a, 3.0 * t * t * t - 6.0 * t * t + 4.0, 3.0 * a * a * a - 6.0 * a * a + 4.0, t * t * t) / 6.0;
}
vec4 splineSlopes(float t) {
    float a = 1.0 - t;
    return vec4(-0.5 * a * a, 1.5 * t * t - 2.0 * t, -1.5 * a * a + 2.0 * a, 0.5 * t * t);
}

// HeightLevels::spline(): altitude, and how it rises a metre east and south.
vec3 landSpline(vec2 xz, int level) {
    float each = float(1 << level);
    ivec2 size = max(ivec2(make.heightsWidth, make.heightsHeight) >> level, ivec2(1));
    vec2 at = (xz / make.heightsSpacing + 0.5 * vec2(make.heightsWidth, make.heightsHeight)) / each - 0.5;
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    vec4 wx = splineWeights(f.x), wz = splineWeights(f.y), sx = splineSlopes(f.x), sz = splineSlopes(f.y);
    // Counted from one of them: 16 bits of height leave few for the rest in 32.
    float first = round(texelFetch(textures[make.heightTexture], clamp(corner, ivec2(0), size - 1), level).r * 65535.0);
    vec3 sum = vec3(0.0);
    for (int b = 0; b < 4; ++b) {
        for (int a = 0; a < 4; ++a) {
            float s = round(texelFetch(textures[make.heightTexture], clamp(corner + ivec2(a, b) - 1, ivec2(0), size - 1), level).r * 65535.0) - first;
            sum += s * vec3(wx[a] * wz[b], sx[a] * wz[b], wx[a] * sz[b]);
        }
    }
    float by = make.heightScale / (each * make.heightsSpacing);
    return vec3(make.minHeight + make.heightScale * (first + sum.x), sum.yz * by);
}

// HeightLevels::at(): the smooth land without anything narrower than about two times `wide`.
vec3 landRise(vec2 xz, float wide) {
    float level = clamp(log2(max(wide / make.heightsSpacing, 1.0)), 0.0, float(make.heightLevels)), whole = floor(level), share = level - whole;
    vec3 fine = landSpline(xz, int(whole));
    return share <= 0.0 || uint(whole) >= make.heightLevels ? fine : mix(fine, landSpline(xz, int(whole) + 1), share);
}
float landAt(vec2 xz) { return landRise(xz, 0.0).x; }

struct LandFrame {
    float land;
    vec2 rise;  // a metre east, a metre south
    vec2 broad; // the same over some metres
    vec3 out_;  // the way things stand out of it
};

// landFrame() in ground_cover.cpp
vec3 outOf(vec2 broad) {
    float steep = length(broad);
    if (steep <= 1e-3) {
        return vec3(0.0, 1.0, 0.0);
    }
    float lean = 1.5707963 * ramp(25.0, 62.0, atan(steep) * 57.29578);
    vec2 side = -broad / steep * sin(lean);
    return vec3(side.x, cos(lean), side.y);
}
const float kBroad = 4.0;
LandFrame frameAt(vec2 p, float cell) {
    LandFrame f;
    vec3 here = landRise(p, cell);
    f.land = here.x;
    f.rise = here.yz;
    f.broad = landRise(p, max(kBroad, cell)).yz;
    f.out_ = outOf(f.broad);
    return f;
}

// Where on the way to the next point, `step_` further, the surface may jump: a seam between beds,
// or between blocks. 2 and more: there is none near.
float seamAhead(float step_, float behind, float ahead) { return step_ > 1e-6 ? ahead / step_ : step_ < -1e-6 ? behind / -step_ : 2.0; }

// GroundCover::rockAt(). `seam`: seamAhead() to the points `cell` further east and north.
RockPoint rockOn(vec2 p, LandFrame f, float cell, out vec2 seam) {
    const float kWays = 8.0;
    vec2 wide = landRise(p, max(8.0, cell)).yz;
    float turn = atan(-wide.y, -wide.x) / 6.2831853 * kWays, way = floor(turn + 0.5), beside = turn - way;
    float run = 1.0 / clamp(length(f.broad), 0.8, 8.0);
    vec2 dip = vec2(make.dip[0], make.dip[1]);
    RockPoint best;
    best.depth = -1e9;
    for (int k = 0; k < (abs(beside) > 0.34 ? 2 : 1); ++k) {
        float angle = (way + (k == 0 ? 0.0 : (beside >= 0.0 ? 1.0 : -1.0))) / kWays * 6.2831853;
        vec2 out_ = vec2(cos(angle), sin(angle)), along = vec2(out_.y, -out_.x);
        RockPoint one = rockAt(dot(p, along), f.land, vec3(dot(dip, along), dot(dip, out_) * dot(p, out_), run), cell);
        float under = k == 0 ? 0.0 : 3.0 * ramp(0.5, 0.68, 1.0 - abs(beside));
        one.depth -= under;
        one.broad -= under;
        if (one.depth > best.depth) {
            best = one;
            for (int to = 0; to < 2; ++to) {
                vec2 way_ = to == 0 ? vec2(cell, 0.0) : vec2(0.0, -cell);
                float beside_ = dot(way_, along), up = dot(f.rise, way_) - dot(dip, out_) * dot(way_, out_) - dot(dip, along) * beside_;
                float bed = seamAhead(up, one.seams.x, one.seams.y), block = seamAhead(beside_, one.seams.z, one.seams.w);
                seam[to] = bed < 1.0 ? bed : min(block, bed); // just beyond the next point by this reckoning: it bends, and may be before it
            }
        }
    }
    best.depth -= make.rockMean;
    best.broad -= make.rockMean;
    return best;
}

struct GroundPoint {
    float height; // along LandFrame's out_
    vec3 colour;
    float shade;
    vec2 seam;    // where on the way to the next point east and north it may jump; 2 and more: nowhere
};

// soilOver() in ground_cover.cpp
float soilOver(float open_, float broad, float bare, float lobes) {
    float on = broad + 2.2 * (1.0 - ramp(0.0, 0.45, bare)) + 0.35 - 1.25 * ramp(0.40, 0.95, bare) + 0.9 * lobes * ramp(0.05, 0.30, bare) * (1.0 - ramp(0.60, 0.95, bare));
    const float kRound = 0.25;
    float h = clamp(0.5 + 0.5 * (on - open_) / kRound, 0.0, 1.0);
    return mix(on, open_, h) - kRound * h * (1.0 - h);
}
// brokenOff() in ground_cover.cpp
float brokenOff(float loose, float bare) { return 1.1 * (1.0 - ramp(0.45, 0.95, bare)) * clamp((loose - 0.35) / 0.65, 0.0, 1.0); }
// GroundCover::fallen()
vec3 fallenAt(Uints fallen, vec2 p, uvec2 size, float spacing) {
    vec2 at = clamp(p / spacing + 0.5 * vec2(size) - 0.5, vec2(0.0), vec2(size) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec3 sum = vec3(0.0);
    for (uint k = 0u; k < 4u; ++k) {
        vec3 root = unpackUnorm4x8(fallen.v[(corner.y + (k >> 1u)) * size.x + corner.x + (k & 1u)]).rgb;
        sum += root * root * ((k & 1u) == 0u ? 1.0 - f.x : f.x) * ((k >> 1u) == 0u ? 1.0 - f.y : f.y);
    }
    return sum;
}
// GroundCover::weathered()
vec3 weathered(vec3 colour, vec2 p, float debris, float bare, float ofBeds) {
    float much = max(0.8 * ramp(0.02, 0.4, debris + 0.7 * bare), 0.95 * ofBeds);
    if (much <= 0.0) {
        return colour;
    }
    vec3 stone = fallenAt(Uints(make.fallen), p, uvec2(make.causesWidth, make.causesHeight), make.causesSpacing);
    const vec3 kLight = vec3(0.2126, 0.7152, 0.0722);
    return mix(colour, stone * (dot(colour, kLight) / max(dot(vec3(make.mean[0], make.mean[1], make.mean[2]), kLight), 1e-4)), much);
}

// cushionAt() in ground_cover.cpp
float cushionAt(vec2 p, float wide, float cell) {
    vec2 at = p / wide;
    ivec2 i = ivec2(floor(at));
    float high = 0.0;
    for (int b = -1; b <= 1; ++b) {
        for (int a = -1; a <= 1; ++a) {
            uint id = mixKeys(uint(i.x + a), uint(i.y + b), 331u);
            vec2 d = at - (vec2(i + ivec2(a, b)) + 0.15 + 0.7 * vec2(chance(id, 1u), chance(id, 2u)));
            float reach = 0.55 + 0.4 * chance(id, 3u), q = max(1.0 - dot(d, d) / (reach * reach), 0.0);
            high = max(high, (0.5 + 0.5 * chance(id, 4u)) * q * (1.5 - 0.5 * q));
        }
    }
    return mix(high, 0.45, ramp(0.15, 0.5, cell / wide));
}

// GroundCover::at()
GroundPoint groundAt(vec2 p, LandFrame f, float cell) {
    vec4 c = causesAt(p);
    float altitude = f.land;
    vec4 e = raggedCauses(p, c, altitude, cell);
    float steepness = e.x, debris = e.y, water = e.z, stream = e.w;
    float bare = ramp(make.rockSteepness[0], make.rockSteepness[1], 0.3 * c.x + 0.7 * atan(length(f.broad)) * 57.29578 + 3.0 * layersTo(p, 0.17, 302u, 3, cell)); // its own relief makes the rim
    RockPoint rock;
    vec2 seam = vec2(2.0);
    if (bare >= 0.02) {
        rock = rockOn(p, f, cell, seam);
        if (bare > 0.98) { // nothing else shows
            return GroundPoint(rock.depth, rock.colour, rock.shade, seam);
        }
    }
    Cover plants = plantsAt(p);
    float rest = 1.0;
    float share[10] = float[10](0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    for (int i = int(make.layerCount) - 1; i >= 0; --i) {
        float s = i == 0 ? 1.0 : within(make.layers[i].steepness, steepness) * within(make.layers[i].debris, debris) *
                                 within(make.layers[i].water, water) * within(make.layers[i].stream, stream) * within(make.layers[i].altitude, altitude) *
                                 coverTimes(plants, make.layers[i].covers[0], make.layers[i].covers[1]);
        share[i] = rest * s;
        rest -= share[i];
    }
    float broad = 1.0 + 0.12 * layersTo(p, 0.45, 305u, 3, cell);
    // Laid along the slope, not thrown on it from above: grains keep their shape.
    float rises = length(f.broad), longer = min(sqrt(1.0 + rises * rises), 3.0) - 1.0;
    vec2 up = f.broad / max(rises, 1e-4);
    // The highest grain so far, and what stands within reach of it.
    const float kReach = 0.6;
    vec4 found[12]; // colour, height
    vec3 rank[12];  // score, shade, how much it is of the beds over it
    int count = 0;
    float best = -1e9;
    // The four that have most of the place: more never matter, and memory is short here.
    float left[10] = share;
    // They meet on one level, that of all of them by their shares, and only grains rise over it: a clod among grass is no post.
    float flat_ = 1e-4, level = 0.0, shared_ = 1e-4; // the most any has that doesn't grow in cushions; m
    for (uint l = 0u; l < make.layerCount; ++l) {
        flat_ = make.layers[l].cushionWide > 0.0 ? flat_ : max(flat_, share[l]);
        level += share[l] * make.layers[l].middle * make.layers[l].relief;
        shared_ += share[l];
    }
    level /= shared_;
    for (int turn_ = 0; turn_ < 4; ++turn_) {
        uint l = 0u;
        for (uint m = 1u; m < make.layerCount; ++m) {
            l = left[m] > left[l] ? m : l;
        }
        if (left[l] < 0.02) {
            break;
        }
        left[l] = 0.0;
        float size = make.layers[l].piece;
        vec2 w = p + 0.12 * size * vec2(layers(p.x * 1.5 / size, p.y * 1.5 / size, 311u, 3), layers(p.x * 1.5 / size, p.y * 1.5 / size, 312u, 3));
        ivec2 at = ivec2(floor(w / size));
        vec4 near[3] = vec4[3](vec4(1e9), vec4(1e9), vec4(1e9)); // how far, its middle, its number's bits
        for (int b = -1; b <= 1; ++b) {
            for (int a = -1; a <= 1; ++a) {
                uint id = mixKeys(uint(at.x + a), uint(at.y + b), 313u + l);
                vec2 middle = (vec2(at + ivec2(a, b)) + 0.15 + 0.7 * vec2(chance(id, 1u), chance(id, 2u))) * size;
                vec4 piece = vec4(length(w - middle) / size, middle, uintBitsToFloat((id & 0x7fffffu) | 0x3f800000u));
                for (int n = 0; n < 3; ++n) {
                    if (piece.x < near[n].x) {
                        vec4 other = near[n];
                        near[n] = piece;
                        piece = other;
                    }
                }
            }
        }
        float metres = make.layers[l].scan.metres;
        vec3 wet = mix(1.0, make.layers[l].damp, c.z) * broad * ((make.layers[l].covers[0] | make.layers[l].covers[1]) == 0u ? vec3(1.0) : plants.tint);
        float raised = 0.0, stands = 0.0; // m; and how much that lets it win: between cushions the others show
        if (make.layers[l].cushionWide > 0.0) {
            float cushion = cushionAt(p, make.layers[l].cushionWide, cell);
            stands = 4.0 * (cushion - 0.45);
            raised = cushion * make.layers[l].cushionHigh * ramp(-1.0, 3.0, 5.0 * log(share[l] / flat_) + stands); // they thin out towards what lies beside them
        }
        for (int n = 0; n < 3; ++n) {
            if (near[n].x > near[0].x + 0.45) {
                break;
            }
            uint id = floatBitsToUint(near[n].w) & 0x7fffffu;
            float turn = 6.2831853 * chance(id, 3u), co = cos(turn), si = sin(turn);
            vec2 d = p - near[n].yz;
            d += up * dot(d, up) * longer;
            vec4 t = surfaceAt(make.layers[l].scan, (vec2(chance(id, 4u), chance(id, 5u)) + 4.0) * metres + vec2(d.x * co - d.y * si, d.x * si + d.y * co), cell);
            float grain = clamp((t.w - make.layers[l].low) / make.layers[l].spread, -1.0, 6.0);
            found[count] = vec4(t.rgb * wet, max(level + (max(t.w - make.layers[l].low, 0.0) - make.layers[l].middle) * make.layers[l].relief, 0.0) + raised);
            rank[count] = vec3(grain - 9.0 * (near[n].x - near[0].x) + 5.0 * log(share[l]) + stands, make.layers[l].rockColour, make.layers[l].ofBeds);
            best = max(best, rank[count].x);
            ++count;
        }
    }
    vec4 sum = vec4(0.0);
    float shade = 0.0, weights = 0.0, ofBeds = 0.0;
    for (int k = 0; k < count; ++k) {
        float w = max(0.0, 1.0 - (best - rank[k].x) / kReach);
        weights += w;
        sum += w * found[k];
        shade += w * rank[k].y;
        ofBeds += w * rank[k].z;
    }
    sum /= weights;
    shade /= weights;
    float grains = sum.w, swell = 0.05 * (1.0 + layersTo(p, 0.6, 306u, 3, cell)); // low swells between the land's samples and the grains
    sum.w += swell;
    sum.rgb = weathered(sum.rgb, p, c.y, bare, ofBeds / weights);
    if (bare < 0.02) {
        return GroundPoint(sum.w, sum.rgb, shade, vec2(2.0));
    }
    // Rock comes out of the soil block by block, and soil lies in its joints as long as there is any.
    float stone = rock.depth - 0.8 * (1.0 - bare) - brokenOff(rock.loose, bare), soil = grains + soilOver(swell, rock.broad - 0.8 * (1.0 - bare), bare, layersTo(p, 0.11, 308u, 3, cell)) + 0.05 * layersTo(p, 2.3, 307u, 5, cell), rim = max(0.006, 0.5 * cell); // where it thins out it is ragged
    float w = ramp(-rim, rim, stone - soil);
    return GroundPoint(mix(soil, stone, w), mix(sum.rgb, rock.colour, w), mix(shade, rock.shade, w), seam);
}

#endif
