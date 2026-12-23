// The land's surface as a tile's texels hold it (land_tile.comp), eight times finer than its
// triangles. The triangles only say where to look: from where a ray meets them it walks over the
// texels' heights to the surface itself, and light walks out over them again. What is seen, what
// hides what and what lies in shadow is then the same whatever the size of the triangles, and a
// tile that takes another's place changes nothing larger than a texel, about a pixel.
// (Maximum mipmaps, Tevs, Ihrke and Seidel 2008: where a ray stays over the greatest height of a
// square it crosses it in one step, so it may go far and still miss nothing.)
#ifndef LAND_RELIEF_GLSL
#define LAND_RELIEF_GLSL

const float kReliefDeepest = 8.0; // m, as kDeepest in land_tile.comp
const int kReliefSteps = 40;

// The camera's rays look closely; bounced light takes the triangles for the surface.
bool reliefSeen = false;

float reliefTexel(TileTexels texels, ivec2 place) {
    uvec2 p = uvec2(clamp(place, 0, int(kTileTexels) - 1));
    uint block = ((p.y >> 2u) * kTileBlocks + (p.x >> 2u)) * 8u;
    vec2 ends = unpackSnorm2x16(texels.v[block + 6u]) * kReliefDeepest;
    return mix(ends.x, ends.y, float((texels.v[block + 7u] >> (2u * ((p.y & 3u) * 4u + (p.x & 3u)))) & 3u) / 3.0);
}

// The surface's height at a place on the tile, in texels, and how it goes on to either side.
vec3 reliefAt(TileTexels texels, vec2 at) {
    ivec2 corner = ivec2(floor(at));
    vec2 f = at - vec2(corner);
    float a = reliefTexel(texels, corner), b = reliefTexel(texels, corner + ivec2(1, 0)), c = reliefTexel(texels, corner + ivec2(0, 1)), d = reliefTexel(texels, corner + 1);
    return vec3(mix(mix(a, b, f.x), mix(c, d, f.x), f.y), mix(b - a, d - c, f.y), mix(c - a, d - b, f.x));
}

// The smooth land under a place on a tile.
struct ReliefGround {
    float land; // altitude
    vec3 out_;
    float mean; // the triangles' height there
    mat3 world; // what a texel to the east, a texel to the north and a metre out are in the world
};
ReliefGround reliefGround(LandTile tile, vec3 at) {
    vec2 c = clamp(at.xy / 8.0, vec2(0.0), vec2(63.999));
    uvec2 i = uvec2(c);
    vec2 f = c - vec2(i);
    float land[4], mean[4];
    vec3 out_[4];
    for (uint k = 0u; k < 4u; ++k) {
        uint from = kTileBlocks * kTileBlocks * 8u + ((i.y + (k >> 1u)) * 65u + i.x + (k & 1u)) * 3u;
        land[k] = uintBitsToFloat(tile.texels.v[from]);
        out_[k] = fromOctahedral(unpackSnorm2x16(tile.texels.v[from + 1u]));
        mean[k] = uintBitsToFloat(tile.texels.v[from + 2u]);
    }
    ReliefGround g;
    g.land = mix(mix(land[0], land[1], f.x), mix(land[2], land[3], f.x), f.y);
    g.mean = mix(mix(mean[0], mean[1], f.x), mix(mean[2], mean[3], f.x), f.y);
    vec3 south = mix(out_[0], out_[1], f.x), north = mix(out_[2], out_[3], f.x);
    g.out_ = normalize(mix(south, north, f.y));
    vec3 turnEast = (mix(out_[1], out_[3], f.y) - mix(out_[0], out_[2], f.y)) / 8.0, turnNorth = (north - south) / 8.0;
    g.world = mat3(vec3(tile.step, (mix(land[1], land[3], f.y) - mix(land[0], land[2], f.y)) / 8.0, 0.0) + at.z * turnEast,
                   vec3(0.0, (mix(land[2], land[3], f.x) - mix(land[0], land[1], f.x)) / 8.0, -tile.step) + at.z * turnNorth, g.out_);
    return g;
}

// In the world, from the tile's place.
vec3 reliefPlace(LandTile tile, vec3 at, ReliefGround g) { return vec3(at.x * tile.step, g.land - tile.corner[1], -at.y * tile.step) + g.out_ * at.z; }

// Along a ray from a place on or over the surface: `from` in the world from the tile's place, `at`
// the same in texels and metres out. True: it meets the surface, there. False: `at` is where it
// left the relief, or the tile.
bool reliefWalk(LandTile tile, vec3 from, vec3 direction, inout vec3 at) {
    const uint kAbove = kTileBlocks * kTileBlocks * 8u + 65u * 65u * 3u;
    float top = uintBitsToFloat(tile.texels.v[kAbove + 33u * 33u + 81u]), along = 0.0;
    vec3 way = inverse(reliefGround(tile, at).world) * direction;
    int level = 0; // squares of 4, 16 and 64 texels
    for (int i = 0; i < kReliefSteps; ++i) {
        if ((at.z > top && way.z >= 0.0) || any(lessThan(at.xy, vec2(0.0))) || any(greaterThan(at.xy, vec2(512.0)))) {
            return false;
        }
        float size = level == 0 ? 4.0 : level == 1 ? 16.0 : 64.0, fast = max(length(way.xy), 1e-4);
        vec2 square = floor(at.xy / size), to = ((square + step(vec2(0.0), way.xy)) * size - at.xy) / mix(way.xy, vec2(1e-6), lessThan(abs(way.xy), vec2(1e-6)));
        // To its edge and a little beyond; straight in, no further than there is relief.
        float ahead = min(max(min(to.x, to.y), 0.0) + 0.02 / fast, 2.0 * kReliefDeepest / max(abs(way.z), 1e-3));
        uvec2 c = uvec2(square);
        float highest = level == 0 ? unpackSnorm2x16(tile.texels.v[(min(c.y, 128u) * kTileBlocks + min(c.x, 128u)) * 8u + 6u]).y * kReliefDeepest
                                   : uintBitsToFloat(tile.texels.v[kAbove + (level == 1 ? c.y * 33u + c.x : 33u * 33u + c.y * 9u + c.x)]);
        if (min(at.z, at.z + way.z * ahead) <= highest) {
            if (level > 0) {
                --level;
                continue;
            }
            // Texel by texel.
            float n = clamp(ceil(ahead * fast), 1.0, 6.0), before = 0.0;
            for (float k = 1.0; k <= n; ++k) {
                float s = ahead * k / n;
                vec3 q = at + way * s;
                if (q.z < reliefAt(tile.texels, q.xy).x) {
                    for (int h = 0; h < 4; ++h) {
                        float m = 0.5 * (before + s);
                        q = at + way * m;
                        if (q.z < reliefAt(tile.texels, q.xy).x) {
                            s = m;
                        } else {
                            before = m;
                        }
                    }
                    at += way * before;
                    return true;
                }
                before = s;
            }
        } else if (level < 2) {
            ++level;
        }
        // On, along the ray as it lies in the world: the land bends under it.
        along += ahead;
        at += way * ahead;
        ReliefGround g = reliefGround(tile, at);
        mat3 into = inverse(g.world);
        at += into * (from + direction * along - reliefPlace(tile, at, g));
        way = into * direction;
    }
    return false;
}

// From where a ray meets the triangles (texels to the east and north, metres out) to the surface.
// `behind`: how far it has come, m.
vec3 reliefHit(LandTile tile, vec3 at, vec3 direction, float behind) {
    ReliefGround g = reliefGround(tile, at);
    vec3 way = inverse(g.world) * direction, place = reliefPlace(tile, at, g);
    // Back out of the relief first, over all that is near, but not further than some triangles.
    uvec2 c = uvec2(clamp(at.xy / 64.0, vec2(0.0), vec2(8.0)));
    float over = uintBitsToFloat(tile.texels.v[kTileBlocks * kTileBlocks * 8u + 65u * 65u * 3u + 33u * 33u + c.y * 9u + c.x]) - at.z;
    float back = min(min(over > 0.0 ? over / max(-way.z, 1e-3) + 0.5 * tile.step : 0.0, 32.0 / max(length(way.xy), 1e-4)), 0.9 * behind);
    vec3 found = at - way * back;
    if (reliefWalk(tile, place - direction * back, direction, found)) {
        return found;
    }
    return vec3(at.xy, reliefAt(tile.texels, at.xy).x);
}

// Whether light gets out of the relief from a place on the surface. `start`: from where it goes on,
// clear of the triangles; if it doesn't get out, over the place itself.
bool reliefOpen(LandTile tile, vec3 at, vec3 direction, out vec3 start) {
    vec3 q = vec3(at.xy, at.z + 0.35 * tile.step), from = q;
    bool open = !reliefWalk(tile, reliefPlace(tile, q, reliefGround(tile, q)), direction, q);
    q = open ? q : from;
    ReliefGround g = reliefGround(tile, q);
    q.z = max(q.z, g.mean + 3.0 * tile.step); // the triangles may lie two texels off
    start = vec3(tile.corner[0], tile.corner[1], tile.corner[2]) + reliefPlace(tile, q, g);
    return open;
}

#endif
