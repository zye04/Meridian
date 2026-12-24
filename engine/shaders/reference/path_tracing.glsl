// The path tracer: one path per call, with next-event estimation to the sun,
// the sky's lookups and the raster path's materials. Shared by the reference
// (reference.comp) and the real-time renderer (path_trace.frag).
//
// The including shader defines PATH_MODE and PATH_FRAME (the random
// sequence's frame), and includes the scene, surface and ray_hit files first.
// With SURFACE_FRAGMENT, textures are read at the ray cone's footprint
// (pathCone); without it, at their finest level.
#ifndef PATH_TRACING_GLSL
#define PATH_TRACING_GLSL

#ifdef SURFACE_FRAGMENT
#include "radiance_cache.glsl"
#include "moving.glsl"
#include "stand_place.glsl"
#endif

// ReferenceMode in renderer.h.
const uint kReferenceRadiance = 0u;
const uint kReferenceAlbedo = 1u;
const uint kReferenceWhite = 2u;
const uint kReferenceLeaf = 3u;
const uint kReferenceSun = 4u;
const float kRayLength = 1.0e6;
// The ground in plain grey, to judge its shape (LandSettings::grey).
const uint kGreyTerrain = 2u;
const vec3 kGreyGround = vec3(0.3);
// Terrain in what its own causes laid on it (ground_cover.h).
const uint kMadeTerrain = 3u;

float landNoise(vec2 p) {
    vec2 cell = floor(p), f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    vec4 h = fract(sin(vec4(dot(cell, vec2(127.1, 311.7)), dot(cell + vec2(1.0, 0.0), vec2(127.1, 311.7)),
                            dot(cell + vec2(0.0, 1.0), vec2(127.1, 311.7)), dot(cell + 1.0, vec2(127.1, 311.7)))) * 43758.5453);
    return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y) * 2.0 - 1.0;
}

// The rock's beds around a height across them, averaged over `wide` metres.
vec4 landBand(LandLook land, float height, float wide) {
    // Down to the level of two bands: each reads two.
    float level = clamp(log2(max(wide / land.bandStep, 1.0)), 0.0, float(max(findMSB(land.bandCount), 2)) - 2.0);
    vec4 result = vec4(0.0);
    for (uint k = 0u; k < 2u; ++k) {
        uint l = uint(level) + k, count = land.bandCount >> l, first = 2u * land.bandCount - ((2u * land.bandCount) >> l);
        float at = clamp((height - land.bandBottom) / (land.bandStep * float(1u << l)) - 0.5, 0.0, float(count) - 1.001);
        vec4 band = mix(land.bands.bands[first + uint(at)], land.bands.bands[first + uint(at) + 1u], fract(at));
        result += band * (k == 0u ? 1.0 - fract(level) : fract(level));
    }
    return result;
}

// Colour of the land at `position`, seen `wide` metres to a pixel; `normal` takes the beds' ledges.
float landBare = 0.0; // how much of the last landColour() is rock
vec3 landColour(vec3 position, float wide, inout vec3 normal) {
    LandLook land = pc.scene.radiance.land;
    vec2 at = clamp(position.xz / land.spacing + 0.5 * vec2(land.width, land.height) - 0.5, vec2(0.0),
                    vec2(land.width, land.height) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec4 cover = vec4(0.0);
    for (uint k = 0u; k < 4u; ++k) {
        uvec2 place = corner + uvec2(k & 1u, k >> 1u);
        vec4 texel = unpackUnorm4x8(land.colours.colours[place.y * land.width + place.x]);
        cover += vec4(texel.rgb * texel.rgb, texel.a) * ((k & 1u) == 0u ? 1.0 - f.x : f.x) * ((k >> 1u) == 0u ? 1.0 - f.y : f.y);
    }
    // What lies between the map's texels and a pixel.
    float fine = landNoise(position.xz * 0.9) * (1.0 - smoothstep(0.3, 1.0, wide)) + landNoise(position.xz * 2.7) * (1.0 - smoothstep(0.1, 0.35, wide)) +
                 landNoise(position.xz * 8.0) * (1.0 - smoothstep(0.03, 0.12, wide));
    vec3 colour = cover.rgb * (1.0 + 0.13 * fine);
    float bare = smoothstep(0.25, 0.75, cover.a + 0.12 * fine);
    landBare = bare;
    if (bare > 0.0) {
        float upright = sqrt(max(1.0 - normal.y * normal.y, 0.0));
        float height = position.y - dot(land.dip, position.xz) + 0.3 * landNoise(position.xz * 0.11);
        float covered = max(wide * max(upright, 0.2), land.bandStep);
        vec4 band = landBand(land, height, covered);
        float ledge = (landBand(land, height + covered, covered).w - landBand(land, height - covered, covered).w) / (2.0 * covered);
        normal = normalize(normal - vec3(0.0, clamp(ledge, -1.2, 1.2) * bare * upright, 0.0));
        // Blocks of it, each turned a little its own way, as long as they can be told apart.
        float apart = 1.0 - smoothstep(0.4, 1.6, covered);
        if (apart > 0.0) {
            float run = abs(normal.x) > abs(normal.z) ? position.z : position.x, tall = 0.9;
            float row = floor(height / tall), column = floor(run / 1.5 + 0.5 * landNoise(vec2(row * 7.3, run * 0.21)) + fract(row * 0.618));
            vec3 turn = fract(sin(vec3(row * 12.99 + column * 78.23, row * 39.35 + column * 11.14, row * 73.16 + column * 52.24)) * 43758.5453) - 0.5;
            normal = normalize(normal + 0.55 * apart * bare * turn);
            band.rgb *= 1.0 + 0.25 * apart * turn.y;
        }
        float weather = landNoise(position.xz * 0.06 + position.y * 0.013) + 0.6 * landNoise(vec2(position.x + position.z, position.y * 0.15) * 0.31) * (1.0 - smoothstep(1.5, 6.0, wide));
        colour = mix(colour, band.rgb * (1.0 + 0.16 * weather + 0.13 * fine), bare);
    }
    return colour;
}


#ifdef SURFACE_FRAGMENT
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer LandCauses { uint v[]; };

// What stands on the land too far away to be there for the rays, painted where it stands: each
// thing by itself while a pixel can tell, then the share of the ground they cover.
vec4 standCauses(vec2 p) {
    LandLook land = pc.scene.radiance.land;
    vec2 at = clamp(p / land.spacing + 0.5 * vec2(land.width, land.height) - 0.5, vec2(0.0), vec2(land.width, land.height) - 1.001);
    uvec2 corner = uvec2(at);
    vec2 f = at - vec2(corner);
    vec4 sum = vec4(0.0);
    for (uint n = 0u; n < 4u; ++n) {
        sum += unpackUnorm4x8(LandCauses(land.causes).v[(corner.y + (n >> 1u)) * land.width + corner.x + (n & 1u)]) *
               (((n & 1u) == 0u ? 1.0 - f.x : f.x) * ((n >> 1u) == 0u ? 1.0 - f.y : f.y));
    }
    return sum * vec4(90.0, 1.0, 1.0, 1.0);
}

// Which of the four kinds of rays this one is (seenBy), 0x10 to 0x80; 0: bounced light.
uint seenBit = 0u;
uvec2 pathPixel = uvec2(0u);

// What is left of a plant from afar, measured on its triangles when it was loaded (far_shape.h,
// GpuFarShape): how much leaf there is by height and distance from its middle, spread evenly.
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer FarShapes { uint v[]; };
struct Far {
    uint at;
    float radius, tall;    // m at size 1
    float upward;          // the mean square of its leaves' directions along up
    float through;         // the share of their light that goes through them
    vec2 covers;           // m2 at size 1, from above and from beside
    vec2 thin;             // times as much leaf, spread evenly, covers that
};
Far farOf(uint at) {
    FarShapes s = FarShapes(pc.scene.radiance.land.fars);
    vec2 a = unpackHalf2x16(s.v[at]), b = unpackHalf2x16(s.v[at + 1u]);
    return Far(at, a.x, a.y, b.x, b.y, unpackHalf2x16(s.v[at + 2u]), unpackHalf2x16(s.v[at + 3u]));
}
// m2 of leaf a m3 at size 1; `r`, `y`: shares of its radius and its height.
float farLeaf(Far f, float r, float y) {
    uint n = min(uint(y * 8.0), 7u) * 8u + min(uint(r * 8.0), 7u);
    vec2 two = unpackHalf2x16(FarShapes(pc.scene.radiance.land.fars).v[f.at + 4u + (n >> 1u)]);
    return (n & 1u) == 0u ? two.x : two.y;
}
vec3 farColour(Far f, float y) {
    vec3 c = unpackUnorm4x8(FarShapes(pc.scene.radiance.land.fars).v[f.at + 36u + min(uint(y * 8.0), 7u)]).rgb;
    return c * c;
}
// The share of a leaf that is seen from a direction, on average over its leaves.
float farFacing(float upward, float up) { return 0.866 * sqrt(mix(0.5 * (1.0 - upward), upward, up * up)); }
// How much of the light from `to` its leaves send on to `eye` (both away from it), on average over
// those the eye sees; times their colour and the light on them over pi. A leaf sends light back on
// the side it comes from, and `through` of it out of the other. From the directions' mean squares
// alone: exact for leaves that look every way.
float farShine(float upward, float through, vec3 eye, vec3 to) {
    vec3 mean = vec3(0.5 * (1.0 - upward), upward, 0.5 * (1.0 - upward)), a = sqrt(3.0 * mean) * eye, b = sqrt(3.0 * mean) * to;
    float both = dot(mean * eye, to), long_ = length(a) * length(b), c = clamp(dot(a, b) / long_, -1.0, 1.0);
    float any_ = long_ * 0.2122066 * (sqrt(1.0 - c * c) + (1.5707963 - acos(c)) * c);
    return 0.5 * mix(any_ + both, any_ - both, through) / farFacing(upward, eye.y);
}

// And how much its leaves' smooth skin does, whatever their colour; the same unit. Of leaves that
// look every way, those that happen to look between the two (SGGX, Heitz et al. 2015).
float farGloss(float upward, vec3 eye, vec3 to) {
    vec3 h = normalize(eye + to), s = 0.75 * vec3(0.5 * (1.0 - upward), upward, 0.5 * (1.0 - upward));
    float spread = dot(h * h / s, vec3(1.0)), many = 1.0 / (kPi * sqrt(s.x * s.y * s.z) * spread * spread);
    return kPi * (0.04 + 0.96 * pow(1.0 - clamp(dot(eye, h), 0.0, 1.0), 5.0)) * many / (4.0 * farFacing(upward, eye.y));
}

// Plants on a way over the land: from `from` (level), `high` over the ground, in direction `way`
// (one metre level), `climb` over the ground a metre, `reach` metres. `to`: the same in the world.
struct Growth {
    float clear;  // what gets through
    vec3 colour;  // of those met, by how much each hides
    vec3 lit;     // the same, times how they shine
    vec2 middle;  // how far along they are and how high, by how much each hides
    vec2 spot;    // one of the places met, by chance, as often as it is seen
    uint dice;
};
float roll(inout uint dice) {
    dice = dice * 747796405u + 2891336453u;
    return float((dice ^ (dice >> 13u)) >> 8u) * (1.0 / 16777216.0);
}
void throughPlants(Stands kinds, uint k, vec2 from, float high, vec2 way, float climb, vec3 to, float reach, int steps, float share, float itsSeen, bool looks, vec3 sun, inout Growth g) {
    float every = kinds.v[k].every, level = max(length(to.xz), 0.05);
    vec3 eye = pc.scene.cameraPosition;
    ivec2 before = ivec2(1 << 30);
    [[dont_unroll]] for (int step_ = 0; step_ < steps && float(step_) * every <= reach && g.clear > 0.02; ++step_) {
        ivec2 first = ivec2(floor((from + way * (float(step_) + 0.5) * every) / every - 0.5));
        [[dont_unroll]] for (int n = 0; n < 4; ++n) {
            ivec2 square = first + ivec2(n & 1, n >> 1);
            if (all(greaterThanEqual(square, before)) && all(lessThanEqual(square, before + 1))) {
                continue; // it has been there
            }
            if (standLuck(standKey(k, square)) >= share) { // mostly there is nothing: no need to know what it would be
                continue;
            }
            Standing one = standIn(kinds, k, square);
            Far f = farOf(StandMeshes(pc.scene.radiance.land.shapes).v[kinds.v[k].firstMesh + shapeOf(kinds, k, one.key) * kinds.v[k].levels].far);
            float radius = f.radius * one.size, tall = f.tall * one.size;
            vec2 off = from - one.at;
            float along = dot(off, way), inside = along * along - dot(off, off) + radius * radius;
            if (inside <= 0.0) {
                continue;
            }
            inside = sqrt(inside);
            float in_ = max(-along - inside, 0.0), out_ = min(-along + inside, reach);
            in_ = climb < 0.0 ? max(in_, (tall - high) / climb) : in_;
            out_ = climb > 0.0 ? min(out_, (tall - high) / climb) : min(out_, high / max(-climb, 1e-4));
            if (out_ <= in_ || (seenBy(one.key, distance(vec3(one.at.x, eye.y, one.at.y), eye) / (itsSeen * one.size)) & seenBit) != 0u) {
                continue; // beside it, or the real one stands there
            }
            const int kLooks = 3;
            float clear = 1.0, much = (out_ - in_) / (float(kLooks) * level * one.size) * farFacing(f.upward, to.y) * mix(f.thin.y, f.thin.x, to.y * to.y);
            vec2 seen = vec2(0.0); // where, by how much of it is seen: more of its front
            [[dont_unroll]] for (int i = 0; i < kLooks; ++i) {
                float at = mix(in_, out_, (float(i) + 0.5) / float(kLooks)), y = clamp((high + climb * at) / tall, 0.0, 1.0);
                float on = clear * exp(-much * farLeaf(f, length(off + way * at) / radius, y));
                seen += (clear - on) * vec2(at, y);
                if (looks && roll(g.dice) * (1.0 - g.clear * on) < g.clear * (clear - on)) {
                    g.spot = vec2(at, y * tall);
                }
                clear = on;
            }
            float hides = g.clear * (1.0 - clear);
            g.clear *= clear;
            if (looks && clear < 0.9999) {
                float up = seen.y / (1.0 - clear);
                vec4 tint = pc.scene.radiance.land.stands.tints[2u * k];
                vec3 colour = hides * farColour(f, up) * tint.rgb * (1.0 + tint.a * (2.0 * chance(one.key, 12u) - 1.0));
                g.colour += colour;
                g.lit += colour * farShine(f.upward, f.through, -to, sun) + hides * farGloss(f.upward, -to, sun);
                g.middle += hides * vec2(seen.x / (1.0 - clear), up * tall);
            }
        }
        before = first;
    }
}

// Stones that are too many for the traced scene, met by the ray itself: it walks over the squares of
// their grids, and each is a round where the real one would be.
struct Met {
    float along;  // m, level, from where the walk began; < 0: none
    uint key;
    vec3 normal;
    float high;   // over the ground, as a share of the thing's height
    float leaf;   // which of its leaves, 0 to 1
};

const float kUpright = 2.0; // leaves stand: so much denser from the side than from above

// A kind of them, as walks over its squares need it.
struct Round {
    float every, across, tall, thick;
    bool grows;
};
Round roundOf(Stands kinds, uint k, float climb) {
    StandMesh shape = StandMeshes(pc.scene.radiance.land.shapes).v[kinds.v[k].firstMesh];
    bool grows = kinds.v[k].uneven > 0.0;
    float thick = -log(1.0 - min(kinds.v[k].dense, 0.98)) * (grows ? 1.0 + kUpright * kinds.v[k].dense * (1.0 - abs(climb) / sqrt(1.0 + climb * climb)) : 1.0);
    return Round(kinds.v[k].every, kinds.v[k].wide, (shape.high - shape.low) * (1.0 - kinds.v[k].sunk), thick, grows);
}

// Where a way (from `off` level and `up` from its middle, `onward` and `rise` a metre, all in its
// own size) is in one of them: an ellipsoid that stands on the ground, a little in it.
bool throughRound(vec2 off, float up, vec2 onward, float rise, float reach, out float in_, out float out_, out float length_) {
    float A = dot(onward, onward) + rise * rise, B = dot(off, onward) + up * rise, inside = B * B - A * (dot(off, off) + up * up - 1.0);
    if (inside <= 0.0) {
        return false;
    }
    inside = sqrt(inside);
    in_ = max((-B - inside) / A, 0.0);
    out_ = min((-B + inside) / A, reach);
    length_ = 2.0 / sqrt(A);
    return out_ > in_;
}

// One thing of kind `k`, or none, on a walk from `from` (level), `high` over the ground, in
// direction `way` (one metre level), `climb` over the ground a metre, `reach` metres. `leaf`: how
// large its leaves are, or bunches of them, m.
Met meetStands(Stands kinds, uint k, vec2 from, float high, vec2 way, float climb, float reach, int steps, float share, float itsSeen, float leaf) {
    Met met = Met(-1.0, 0u, vec3(0.0, 1.0, 0.0), 0.0, 0.5);
    Round r = roundOf(kinds, k, climb);
    vec3 eye = pc.scene.cameraPosition;
    for (int step_ = 0; step_ < steps && met.along < 0.0; ++step_) {
        if (float(step_) * r.every > reach) {
            break;
        }
        ivec2 first = ivec2(floor((from + way * (float(step_) + 0.5) * r.every) / r.every - 0.5));
        float nearest = 1e9;
        for (int n = 0; n < 4; ++n) {
            Standing one = standIn(kinds, k, first + ivec2(n & 1, n >> 1));
            if (one.luck >= share) {
                continue;
            }
            float a = 0.87 / (r.across * one.size), b = 1.0 / (0.55 * r.tall * one.size), up = high * b - 0.82, in_, out_, length_;
            vec2 off = (from - one.at) * a, onward = way * a;
            if (!throughRound(off, up, onward, climb * b, reach, in_, out_, length_) || in_ >= nearest) {
                continue;
            }
            // How far through the leaves it gets: always as far at the same place of the same plant.
            ivec3 place = ivec3(floor(vec3((from - one.at) + way * in_, high + climb * in_) / leaf));
            uvec3 h = pcg3d(uvec3(one.key, uint(place.x) | uint(place.y) << 16u, uint(place.z)));
            float at = in_ - log(1.0 - float(h.x >> 8u) * (1.0 / 16777216.0)) / r.thick * length_;
            if (at >= out_ || at >= nearest) {
                continue;
            }
            // Its rim is lobed, no two the same.
            vec2 side = off + onward * at;
            float around = atan(side.y, side.x), rim = 0.80 + 0.11 * sin(3.0 * around + 6.2832 * chance(one.key, 13u)) + 0.09 * sin(7.0 * around + 6.2832 * chance(one.key, 14u));
            if (r.grows && dot(side, side) > rim * rim) {
                continue;
            }
            if ((seenBy(one.key, distance(vec3(one.at.x, eye.y, one.at.y), eye) / (itsSeen * one.size)) & seenBit) != 0u) {
                continue; // the real one stands there
            }
            nearest = at;
            met.along = at;
            met.key = one.key;
            met.leaf = float(h.y >> 24u) * (1.0 / 255.0);
            met.normal = normalize(vec3(side.x * a, max(up + climb * b * at, -0.4) * b, side.y * a));
            met.high = clamp((high + climb * at) / (r.tall * one.size), 0.0, 1.0);
        }
    }
    return met;
}

// How many leaves lie on such a way, on average.
float leavesOn(Stands kinds, uint k, vec2 from, float high, vec2 way, float climb, float reach, int steps, float share, float itsSeen) {
    Round r = roundOf(kinds, k, climb);
    vec3 eye = pc.scene.cameraPosition;
    float sum = 0.0;
    ivec2 before = ivec2(1 << 30);
    for (int step_ = 0; step_ < steps && float(step_) * r.every <= reach; ++step_) {
        ivec2 first = ivec2(floor((from + way * (float(step_) + 0.5) * r.every) / r.every - 0.5));
        for (int n = 0; n < 4; ++n) {
            ivec2 square = first + ivec2(n & 1, n >> 1);
            if (all(greaterThanEqual(square, before)) && all(lessThanEqual(square, before + 1))) {
                continue; // counted
            }
            Standing one = standIn(kinds, k, square);
            if (one.luck >= share) {
                continue;
            }
            float a = 0.87 / (r.across * one.size), b = 1.0 / (0.55 * r.tall * one.size), in_, out_, length_;
            // (A stone has no leaves for its own light to go through: its sunny side has all of it.)
            if (throughRound((from - one.at) * a, high * b - 0.82, way * a, climb * b, reach, in_, out_, length_) && (r.grows || in_ > 0.01) &&
                (seenBy(one.key, distance(vec3(one.at.x, eye.y, one.at.y), eye) / (itsSeen * one.size)) & seenBit) == 0u) {
                sum += (out_ - in_) / length_ * r.thick * (r.grows ? 1.0 : 8.0);
            }
        }
        before = first;
    }
    return sum;
}

// What the last surface painted sends back of the sun's light, if anything stands on it.
bool paintedOn = false;
vec3 paintedSun = vec3(0.0);
float paintedBelow = 0.0; // the share of its other light that comes from below
vec3 paintedGround = vec3(0.0, 1.0, 0.0);
float stoodBack = 0.0; // m before the ground
vec3 stoodNormal = vec3(0.0, 1.0, 0.0);

// `direction`: the ray's (none: from above); `flat_`: how steeply it meets the ground (cosine to its
// normal); `normal`: the ground's own, with its grain.
vec3 paintStands(vec3 position, vec3 direction, float flat_, float wide, vec3 colour, vec3 normal) {
    paintedOn = false;
    stoodBack = 0.0;
    LandLook land = pc.scene.radiance.land;
    if (land.kindCount == 0u) {
        return colour;
    }
    bool bounced = seenBit == 0u;
    direction = dot(direction, direction) > 0.5 ? direction : vec3(0.0, -1.0, 0.0);
    vec3 eye = pc.scene.cameraPosition, sun = sunDiskDirection(pc.scene, 0.5, 0.5);
    float far = distance(position, eye), sunRise = max(sun.y, 0.05) / max(length(sun.xz), 0.05);
    // Over the slope of the ground here: how fast the ray came down to it, and the sun's goes up.
    // The land's slope, not its pebbles': rays beside each other must agree on it.
    vec2 slope = vec2(0.0);
    vec3 ground = vec3(0.0, 1.0, 0.0);
    bool kept = !bounced && paintTile != 0u; // the tile knows what stands here
    if (kept) {
        slope = paintSlope;
        ground = normalize(vec3(-slope.x, 1.0, -slope.y));
    } else if (!bounced) {
        const float kReach = 1.5;
        slope = vec2(terrainHeight(pc.scene.terrain, position.xz + vec2(kReach, 0.0)) - terrainHeight(pc.scene.terrain, position.xz - vec2(kReach, 0.0)),
                     terrainHeight(pc.scene.terrain, position.xz + vec2(0.0, kReach)) - terrainHeight(pc.scene.terrain, position.xz - vec2(0.0, kReach))) / (2.0 * kReach);
        ground = normalize(vec3(-slope.x, 1.0, -slope.y));
    }
    float level = max(length(direction.xz), 0.05), sunLevel = max(length(sun.xz), 0.05);
    vec2 onward = direction.xz / level, sunward = sun.xz / sunLevel;
    float fall = max(-direction.y / level + dot(slope, onward), 0.01), sunClimb = max(sun.y / sunLevel - dot(slope, sunward), 0.05);
    vec2 p = position.xz;
    float altitude = position.y;
    vec4 causes = vec4(0.0);
    bool known = false;
    vec3 grown = vec3(1.0);
    Stands kinds = Stands(land.kinds);
    uint stonesOf = 0u, walked = 0u;
    vec2 stones = vec2(0.0);
    float shares[24];
    if (kept) {
        LandTile tile = pc.scene.radiance.ground.tiles[paintTile - 1u];
        vec2 c = clamp(paintAt / 16.0, vec2(0.0), vec2(float(kStandCorners) - 1.001)), f = fract(c);
        uvec2 i = uvec2(c);
        uint words = standWords(land.kindCount);
        vec4 weights = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
        uvec4 from_ = kStandsFrom + ((i.y + uvec4(0u, 0u, 1u, 1u)) * kStandCorners + i.x + uvec4(0u, 1u, 0u, 1u)) * words;
        [[dont_unroll]] for (uint n = 0u; n < min(words - 1u, 6u); ++n) {
            vec4 four = weights.x * unpackUnorm4x8(tile.texels.v[from_.x + n]) + weights.y * unpackUnorm4x8(tile.texels.v[from_.y + n]) +
                        weights.z * unpackUnorm4x8(tile.texels.v[from_.z + n]) + weights.w * unpackUnorm4x8(tile.texels.v[from_.w + n]);
            four *= four;
            shares[4u * n] = four.x;
            shares[4u * n + 1u] = four.y;
            shares[4u * n + 2u] = four.z;
            shares[4u * n + 3u] = four.w;
        }
        uint last = words - 1u;
        grown = driftTint(kDriftMost * (weights.x * unpackSnorm2x16(tile.texels.v[from_.x + last]) + weights.y * unpackSnorm2x16(tile.texels.v[from_.y + last]) +
                                        weights.z * unpackSnorm2x16(tile.texels.v[from_.z + last]) + weights.w * unpackSnorm2x16(tile.texels.v[from_.w + last])), 1.0);
        known = true;
    }
    float dice = float(pcg3d(uvec3(pathPixel, PATH_FRAME * 64u + 61u)).x >> 8u) * (1.0 / 16777216.0);
    Met best = Met(-1.0, 0u, vec3(0.0), 0.0, 0.5);
    float leaf = exp2(floor(log2(max(wide, 0.03)))), stonesHide = 0.0, sunDepth = 0.0; // of those painted as a whole: over the ground
    uint bestKind = 0u;
    Growth g = Growth(1.0, vec3(0.0), vec3(0.0), vec2(0.0), vec2(0.0), pcg3d(uvec3(pathPixel, PATH_FRAME * 64u + 62u)).x);
    [[dont_unroll]] for (uint k = 0u; k < land.kindCount; ++k) {
        if (kept && (k >= 24u || shares[k] < 1e-4)) {
            continue;
        }
        // From where on this ray may miss it.
        bool grows = kinds.v[k].uneven > 0.0 || kinds.v[k].sway > 0.0;
        float itsSeen = kinds.v[k].extent * land.seen, from = bounced && grows ? kPlantsBounce : 0.78 * itsSeen * kinds.v[k].low;
        if (far < from) {
            continue;
        }
        if (!known) {
            known = true;
            causes = bounced ? standCauses(p) : raggedCauses(p, standCauses(p), altitude, wide);
            grown = bounced ? vec3(1.0) : grownTint(p, wide, 1.0);
        }
        // One by one while they are not much smaller than a pixel, then the share of the ground they cover.
        bool apart = !bounced && k < 24u && dice >= smoothstep(1.0, 2.2, wide / kinds.v[k].every);
        float share = kept ? shares[k] : standShare(kinds, k, p, causes, altitude, !bounced, wide);
        if (share <= 0.0) {
            continue;
        }
        if (!kept && apart && kinds.v[k].stones > 0u) {
            if (stonesOf != kinds.v[k].stones) { // mostly the same ones for all
                stonesOf = kinds.v[k].stones;
                stones = standsBeside(kinds, kinds.v[k].stones - 1u, p, position.y);
            }
            share *= (1.0 - stones.x) * (1.0 + kinds.v[k].beside * stones.y);
        }
        vec3 before = g.colour, litBefore = g.lit;
        if (apart) {
            walked |= 1u << k;
            shares[k] = share;
            const int kSteps = 8;
            StandMesh first_ = StandMeshes(land.shapes).v[kinds.v[k].firstMesh];
            float begin = min((first_.high - first_.low) * (1.0 - kinds.v[k].sunk) * kinds.v[k].high / fall, float(kSteps) * kinds.v[k].every);
            if (grows) {
                throughPlants(kinds, k, p - onward * begin, begin * fall, onward, -fall, direction, begin, kSteps, share, itsSeen, true, sun, g);
            } else {
                Met met = meetStands(kinds, k, p - onward * begin, begin * fall, onward, -fall, begin, kSteps, share, itsSeen, leaf);
                if (met.along >= 0.0 && begin - met.along > best.along) {
                    best = met;
                    best.along = begin - met.along; // before the ground
                    bestKind = k;
                }
            }
        } else {
            // As many to a square metre, each hiding what it hides; the sun's way through them the same.
            Far f = farOf(kinds.v[k].far);
            float many = share * kinds.v[k].squares / (kinds.v[k].every * kinds.v[k].every) * (bounced && grows ? 1.0 : smoothstep(0.78 * itsSeen * kinds.v[k].low, itsSeen * kinds.v[k].high, far));
            float depth = many * length(f.covers * vec2(direction.y, length(direction.xz))) / (fall * level), sunward_ = many * length(f.covers * vec2(sun.y, length(sun.xz))) / (sunClimb * sunLevel);
            float hides = g.clear * (1.0 - exp(-depth)), sunny = depth / max(depth + sunward_, 1e-6) * (1.0 - exp(-depth - sunward_)) / max(1.0 - exp(-depth), 1e-6);
            vec3 look = hides * vec3(kinds.v[k].look[0], kinds.v[k].look[1], kinds.v[k].look[2]);
            g.clear -= hides;
            g.colour += look;
            g.lit += look * sunny * (grows ? farShine(f.upward, f.through, -direction, sun) : 0.6 * max(dot(ground, sun), 0.0)) + hides * sunny * (grows ? farGloss(f.upward, -direction, sun) : 0.0);
            g.middle += hides * vec2(0.0, 0.5 * f.tall);
            sunDepth += sunward_;
        }
        if (grows) { // greener and drier in drifts
            vec3 drift = mix(vec3(1.0), grown, kinds.v[k].uneven);
            g.colour = before + (g.colour - before) * drift;
            g.lit = litBefore + (g.lit - litBefore) * drift;
        }
    }
    if (g.clear > 0.999 && best.along < 0.0) {
        return colour;
    }
    paintedOn = true;
    float high = 0.0, hidden = 1.0 - g.clear, over = hidden > 1e-3 ? g.middle.y / hidden : 0.0;
    vec2 at = p;
    if (best.along >= 0.0) {
        uint shape = kinds.v[bestKind].firstMesh + shapeOf(kinds, bestKind, best.key) * kinds.v[bestKind].levels;
        colour = vec3(StandMeshes(land.shapes).v[shape].look[0], StandMeshes(land.shapes).v[shape].look[1], StandMeshes(land.shapes).v[shape].look[2]) *
                 (1.0 + land.stands.tints[2u * bestKind].a * (2.0 * chance(best.key, 12u) - 1.0));
        normal = best.normal;
        stoodBack = best.along / level;
        high = best.along * fall;
        at = p - onward * best.along;
    }
    // What of the sun gets to the ground, and to the plants where they are seen: to one of the two,
    // by chance, as often as it is what sends more back.
    vec3 bySoil = colour * g.clear * max(dot(normal, sun), 0.0), byLeaves = g.lit;
    float soilShare = dot(bySoil, vec3(1.0)) / max(dot(bySoil + byLeaves, vec3(1.0)), 1e-6);
    int asked = best.along >= 0.0 || roll(g.dice) < soilShare ? 0 : 1; // (stones are asked for from the ground alone)
    vec2 depth = vec2(sunDepth, 0.0);
    [[dont_unroll]] for (uint k = 0u; k < land.kindCount && k < 24u; ++k) {
        if ((walked & (1u << k)) == 0u) {
            continue;
        }
        // Where a kind stands so thinly that it hardly shades anything, its mean shade does.
        Far whole_ = farOf(kinds.v[k].far);
        float thin_ = shares[k] * kinds.v[k].squares / (kinds.v[k].every * kinds.v[k].every) * length(whole_.covers * vec2(sun.y, length(sun.xz))) / (sunClimb * sunLevel);
        if (thin_ < 0.03) {
            depth += thin_;
            continue;
        }
        StandMesh first_ = StandMeshes(land.shapes).v[kinds.v[k].firstMesh];
        float tall = (first_.high - first_.low) * (1.0 - kinds.v[k].sunk) * kinds.v[k].high;
        const int kSteps = 3;
        if (kinds.v[k].uneven > 0.0 || kinds.v[k].sway > 0.0) {
            [[dont_unroll]] for (int to = best.along >= 0.0 ? 0 : asked; to <= (best.along >= 0.0 ? 1 : asked); ++to) {
                float from = to == 0 ? high : g.spot.y;
                if (tall > from && (to == 0 ? g.clear : hidden) > 0.02) {
                    Growth shade = Growth(1.0, vec3(0.0), vec3(0.0), vec2(0.0), vec2(0.0), 0u);
                    throughPlants(kinds, k, to == 0 ? at : p - onward * (g.spot.y / fall), from, sunward, sunClimb, sun, min((tall - from) / sunClimb, float(kSteps) * kinds.v[k].every), kSteps, shares[k],
                                  kinds.v[k].extent * land.seen, false, sun, shade);
                    depth[to] -= log(max(shade.clear, 1e-4));
                }
            }
        } else if (tall > high) {
            depth.x += leavesOn(kinds, k, at, high, sunward, sunClimb, min((tall - high) / sunClimb, float(kSteps) * kinds.v[k].every), kSteps, shares[k], kinds.v[k].extent * land.seen);
        }
    }
    // (Divided by how often it is asked, either stands for both.)
    paintedSun = (best.along >= 0.0 ? bySoil * exp(-depth.x) + byLeaves * exp(-depth.y)
                  : asked == 0      ? bySoil * exp(-depth.x) / max(soilShare, 1e-3)
                                    : byLeaves * exp(-depth.y) / max(1.0 - soilShare, 1e-3)) /
                 kPi;
    if (hidden > 0.5 && best.along < 0.0) {
        stoodBack = over / fall / level;
    }
    stoodNormal = normalize(mix(normal, ground, hidden));
    colour *= g.clear;
    // Leaves look up and down alike: half of the light on them comes from below, off the ground.
    paintedBelow = 0.5 * dot(g.colour, vec3(1.0)) / max(dot(colour + g.colour, vec3(1.0)), 1e-6);
    paintedGround = ground;
    return colour + g.colour;
}
#endif

// Uniform in [0, 1) from the pixel, the frame and a per-use index.
vec2 random2(uvec2 pixel, uint index) {
    uvec3 h = pcg3d(uvec3(pixel, PATH_FRAME * 64u + index));
    return vec2(h.xy >> 8u) * (1.0 / 16777216.0);
}

mat3 basisAround(vec3 n) {
    vec3 t = normalize(cross(abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n));
    return mat3(t, cross(n, t), n);
}

#ifdef SURFACE_FRAGMENT
// The path's ray cone: its width in metres where the ray starts, and how much
// wider it gets per metre. Textures read at that size neither shimmer nor
// touch their large levels after a diffuse bounce.
struct PathCone {
    float width;
    float spread;
};
PathCone pathCone = PathCone(0.0, 0.0);
const float kTerrainShadowDetail = 4.0; // m, a texel of its near window
const float kRadianceNear = 0.25; // of a cell
const float kDiffuseSpread = 0.25;
#endif

vec3 madeNormal = vec3(0.0, 1.0, 0.0);
// The hit's material as the raster path evaluates it.
Surface hitSurface(RayHit hit, vec3 direction) {
    surfaceIn.relativePosition = hit.position - pc.scene.cameraPosition;
    surfaceIn.worldPosition = hit.position;
    surfaceIn.dpdx = vec3(0.0);
    surfaceIn.dpdy = vec3(0.0);
    surfaceIn.uv = hit.uv;
    surfaceIn.uvDx = vec2(0.0);
    surfaceIn.uvDy = vec2(0.0);
    surfaceIn.terrainUvDx = vec2(0.0);
    surfaceIn.terrainUvDy = vec2(0.0);
#ifdef SURFACE_FRAGMENT
    {
        // The cone's ellipse on the surface: `width` across the ray's plane,
        // longer along it at grazing angles.
        float width = pathCone.width + pathCone.spread * hit.t;
        vec3 n = hit.terrain ? terrainNormal() : hit.normal;
        float cosine = max(abs(dot(n, direction)), 0.02);
        vec3 across = cross(n, direction);
        float sine = length(across);
        across = sine > 1e-3 ? across / sine : basisAround(n)[0];
        vec3 along = cross(across, n);
        surfaceIn.dpdx = across * width;
        surfaceIn.dpdy = along * (width / cosine);
        // The triangle's average texels per metre; its texture directions are
        // not known here, so the shorter axis of the ellipse stands for both.
        surfaceIn.uvDx = vec2(width * hit.uvPerMetre, 0.0);
        surfaceIn.uvDy = vec2(0.0, width * hit.uvPerMetre);
        vec2 scale = 1.0 / (pc.scene.terrain.spacing *
                            vec2(pc.scene.terrain.width, pc.scene.terrain.height));
        surfaceIn.terrainUvDx = surfaceIn.dpdx.xz * scale;
        surfaceIn.terrainUvDy = surfaceIn.dpdy.xz * scale;
    }
#endif
    surfaceIn.tangent = hit.tangent;
    surfaceIn.tint = hit.tint;
    surfaceIn.height = hit.height;
    surfaceIn.streamFade = 1.0;
    surfaceIn.crownVisibility = 1.0;
    bool madeFar = hit.terrain && pc.scene.terrain.enabled == kMadeTerrain;
#ifdef SURFACE_FRAGMENT
    vec3 made = hit.tint;
    stoodBack = 0.0;
    paintedOn = false;
    if (madeFar || hit.ground) { // plants end before the tiles of the land do
        // Where the ground is seen flat, a pixel covers more of it.
        float wide = pathCone.width + pathCone.spread * hit.t;
        vec3 normal = hit.terrain ? terrainNormal() : hit.geometricNormal;
        float steep = max(abs(dot(normal, direction)), 0.03);
        if (madeFar) {
            made = landColour(hit.position, wide, normal);
            madeNormal = normal;
        }
        made = paintStands(hit.position, direction, steep, seenBit == 0u ? wide / sqrt(steep) : wide, made, hit.terrain ? normal : hit.normal);
        surfaceIn.tint = made;
        if (paintedOn) {
            madeNormal = stoodNormal;
            hit.normal = stoodNormal;
        }
    }
#endif
    if (hit.terrain) {
        vec3 normal = terrainNormal();
        Surface ground;
        if (pc.scene.terrain.enabled == kGreyTerrain) {
            ground = proceduralTerrain(normal);
            ground.baseColor = kGreyGround;
            ground.perceptualRoughness = 1.0;
        } else if (pc.scene.terrain.enabled == kMadeTerrain) {
            ground = proceduralTerrain(normal);
#ifdef SURFACE_FRAGMENT
            ground.baseColor = made;
            ground.normal = madeNormal;
#else
            ground.baseColor = landColour(hit.position, 0.05, ground.normal);
#endif
            ground.perceptualRoughness = 0.95;
        } else {
            ground = pc.scene.terrain.enabled != 0u ? terrainSurface(normal) : proceduralTerrain(normal);
        }
        return ground;
    }
    Material material = pc.scene.materials.materials[hit.materialIndex];
    Surface s = materialSurface(material, hit.normal);
    s.baseColor = mix(s.baseColor, hit.soil.rgb, hit.soil.a);
    s.perceptualRoughness = mix(s.perceptualRoughness, 0.95, hit.soil.a);
    if (material.diffuseTransmission > 0.0) {
        s.perceptualRoughness = max(s.perceptualRoughness, pc.scene.foliageRoughnessFloor);
    }
    return s;
}

// What mesh.frag writes to the diffuse albedo guide: the reflected share.
vec3 diffuseAlbedo(RayHit hit, Surface s) {
    vec3 albedo = s.baseColor * (1.0 - s.metallic);
    if (!hit.terrain) {
        albedo *= 1.0 - pc.scene.materials.materials[hit.materialIndex].diffuseTransmission;
    }
    return albedo;
}

struct Lobes {
    vec3 diffuse;      // reflected Lambert albedo, (1 - f) x base x (1 - metallic)
    vec3 transmitted;  // f x transmission colour x (1 - metallic), Lambert on the back
    vec3 f0;
    float solid; // RayHit's: times all of the specular lobe
    float a;           // GGX alpha
    bool specular;
};

// The raster path's BSDF (lighting.glsl, mesh.frag): Lambert front, KHR
// diffuse transmission back, GGX specular with energy compensation; the
// raster's occlusion approximations (material AO, micro, crown, plant base)
// are left out: the path tracer sees the geometry they stand for.
Lobes hitLobes(RayHit hit, Surface s) {
    Lobes l;
    float f = 0.0;
    vec3 transmissionColor = vec3(0.0);
    if (!hit.terrain) {
        Material m = pc.scene.materials.materials[hit.materialIndex];
        f = m.diffuseTransmission;
        transmissionColor = m.diffuseTransmissionColor * hit.tint;
        if (m.diffuseTransmissionColorTexture != kNoTexture) {
#ifdef SURFACE_FRAGMENT
            transmissionColor *= textureGrad(textures[nonuniformEXT(m.diffuseTransmissionColorTexture)], hit.uv, surfaceIn.uvDx, surfaceIn.uvDy).rgb;
#else
            transmissionColor *= textureLod(textures[nonuniformEXT(m.diffuseTransmissionColorTexture)], hit.uv, 0.0).rgb;
#endif
        }
    }
    l.specular = true;
    if (PATH_MODE == kReferenceWhite || PATH_MODE == kReferenceLeaf || PATH_MODE == kReferenceSun) {
        s.baseColor = vec3(1.0);
        s.metallic = 0.0;
        l.specular = false;
        f = PATH_MODE == kReferenceLeaf && f > 0.0 ? 0.5 : 0.0;
        transmissionColor = vec3(1.0);
    }
    l.diffuse = s.baseColor * (1.0 - s.metallic) * (1.0 - f);
    l.transmitted = transmissionColor * (f * (1.0 - s.metallic));
    l.f0 = mix(vec3(0.04), s.baseColor, s.metallic);
    l.solid = hit.terrain && pc.scene.terrain.enabled == kMadeTerrain ? landSolid(landBare) : hit.solid;
    float roughness = clamp(s.perceptualRoughness, kMinPerceptualRoughness, 1.0);
    l.a = roughness * roughness;
    return l;
}

vec3 specularBrdf(Lobes l, vec3 N, vec3 V, vec3 L, vec3 energyCompensation) {
    vec3 H = normalize(V + L);
    float NoV = max(dot(N, V), 1e-4);
    float NoL = clamp(dot(N, L), 0.0, 1.0);
    return l.solid * distributionGgx(clamp(dot(N, H), 0.0, 1.0), l.a) *
           visibilitySmithGgxCorrelated(NoV, NoL, l.a) *
           fresnelSchlick(l.f0, clamp(dot(L, H), 0.0, 1.0)) * energyCompensation;
}

vec3 cosineDirection(vec3 n, vec2 u) {
    float r = sqrt(u.x);
    float phi = 2.0 * kPi * u.y;
    return basisAround(n) * vec3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - u.x, 0.0)));
}

// GGX visible normals (Heitz 2018), V in the local frame of n.
vec3 sampleGgxVisibleNormal(vec3 n, vec3 V, float a, vec2 u) {
    mat3 frame = basisAround(n);
    vec3 v = transpose(frame) * V;
    vec3 vh = normalize(vec3(a * v.x, a * v.y, v.z));
    float lensq = vh.x * vh.x + vh.y * vh.y;
    vec3 t1 = lensq > 0.0 ? vec3(-vh.y, vh.x, 0.0) / sqrt(lensq) : vec3(1.0, 0.0, 0.0);
    vec3 t2 = cross(vh, t1);
    float r = sqrt(u.x);
    float phi = 2.0 * kPi * u.y;
    float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    float sv = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - sv) * sqrt(max(1.0 - p1 * p1, 0.0)) + sv * p2;
    vec3 nh = p1 * t1 + p2 * t2 + sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0)) * vh;
    return frame * normalize(vec3(a * nh.x, a * nh.y, max(nh.z, 0.0)));
}

float smithG1(float NoX, float a) {
    float a2 = a * a;
    return 2.0 * NoX / (NoX + sqrt(a2 + (1.0 - a2) * NoX * NoX));
}

// TLAS (alpha-tested) and heightfield between `origin` and the sun. `coarse`: the
// ground's shadow from its map (4 m) where there is one, not marched for. `mask`:
// traceClosest's.
float sunRayVisibility(vec3 origin, vec3 direction, bool coarse, uint mask) {
    // Rock stands up to so much out of the map, and back in it.
    float ground = coarse ? terrainShadowVisibility(pc.scene, origin + vec3(0.0, landWhole() ? 2.0 : 0.0, 0.0)) : -1.0;
    if (ground == 0.0) {
        return 0.0;
    }
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas),
                          gl_RayFlagsTerminateOnFirstHitEXT | LEAF_RAY_FLAGS,
                          mask, origin, 0.0, direction,
                          kShadowRayLength);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) ==
                gl_RayQueryCandidateIntersectionTriangleEXT &&
            alphaTestCandidate(query)) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        return 0.0;
    }
    if (ground >= 0.0 || landWhole()) {
        return abs(ground);
    }
    return terrainOccludes(pc.scene, origin, direction, kShadowRayLength) ? 0.0 : 1.0;
}

// Sun irradiance at `world` relative to the sun's illuminance: atmosphere
// transmittance and cloud shadow, as the raster path's sunAtSurface.
vec3 sunAt(vec3 world) {
    vec3 p = atmospherePosition(world);
    float height = length(p);
    return transmittanceToSun(height, dot(p / height, pc.scene.sunDirection)) * cloudShadow(world);
}

// The sky along a ray that leaves the scene, as the raster ambient reads it:
// the sky-view LUT behind the sky capture's clouds. No sun disk (sampled by
// next-event estimation only).
vec3 skyAlong(vec3 origin, vec3 direction) {
    if (PATH_MODE == kReferenceWhite || PATH_MODE == kReferenceLeaf) {
        return vec3(1.0);
    }
    if (PATH_MODE == kReferenceSun) {
        return vec3(0.0);
    }
    vec4 clouds = skyCaptureAt(direction);
    return skyLuminance(atmospherePosition(origin), direction) * clouds.a + clouds.rgb;
}

vec3 offsetAlong(RayHit hit, vec3 direction) {
    float eps = 1.0e-3 + 1.0e-5 * hit.t;
    // Above a heightfield is outside it, whatever the slope: a downhill ray
    // offset along -up would start under the terrain and re-hit at once.
    if (hit.terrain) {
        return hit.position + vec3(0.0, eps, 0.0);
    }
    return hit.position + hit.geometricNormal * (dot(direction, hit.geometricNormal) >= 0.0 ? eps : -eps);
}

// Where a ray leaves a surface; false: what is finer than the triangles is in its way at once.
bool leaves(RayHit hit, vec3 direction, bool sun, out vec3 from) {
    if (hit.tile == 0u) {
        from = offsetAlong(hit, direction);
        return !skinOn || skinOpen(direction, sun ? 8 : 4);
    }
    return reliefOpen(pc.scene.radiance.ground.tiles[hit.tile - 1u], hit.relief, hit.position, direction, sun ? kReliefSunSteps : kReliefBounceSteps, from);
}

// A surface a path has met, as it sends light back along it.
struct PathSurface {
    Lobes lobes;
    vec3 N;
    vec3 V;
    vec2 dfg;
    vec3 energyCompensation;
};

PathSurface pathSurface(RayHit hit, vec3 direction) {
    Surface s = hitSurface(hit, direction);
    PathSurface p;
    p.lobes = hitLobes(hit, s);
    p.N = s.normal;
    p.V = -direction;
    // The shading normal faces the viewer (a normal map can tilt it past).
    if (dot(p.N, p.V) < 0.0) {
        p.N = normalize(p.N - 1.01 * dot(p.N, p.V) * p.V);
    }
    p.dfg = textureLod(dfgLut, vec2(max(dot(p.N, p.V), 1e-4), sqrt(p.lobes.a)), 0.0).xy;
    p.energyCompensation = 1.0 + p.lobes.f0 * (1.0 / max(p.dfg.y, 1e-4) - 1.0);
    return p;
}

// Whether something that stands on the land is in the way within `reach` metres.
bool standsInTheWay(vec3 origin, vec3 direction, float reach) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, accelerationStructureEXT(pc.scene.tlas), gl_RayFlagsTerminateOnFirstHitEXT | LEAF_RAY_FLAGS, kStandMask, origin, 0.0, direction, reach);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT && alphaTestCandidate(query)) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// The sun as seen from a place on a surface, 0 to 1. On the land light starts some texels over the
// ground, clear of its triangles, which far away is higher than grass: what stands there is asked
// for from the ground itself, or it would have no shadow at its foot.
float sunSeen(RayHit hit, vec3 L, bool coarse, uint mask) {
    vec3 from;
    if (!leaves(hit, L, true, from)) {
        return 0.0;
    }
#ifdef SURFACE_FRAGMENT
    if (hit.tile != 0u) {
        float over = dot(from - hit.position, reliefOut), rises = max(dot(L, reliefOut), 0.05);
        if (over > 0.01 && standsInTheWay(hit.position + reliefOut * 0.004, L, 12.0 * over / rises)) {
            return 0.0;
        }
    }
#endif
    return sunRayVisibility(from, L, coarse, mask);
}

#ifdef SURFACE_FRAGMENT
// Which blade of a tuft a ray meets is chance where they are thinner than a pixel, and so are the way
// it looks and whether another one shades it: noise, however right each is. There a blade has the
// light of all of them at that place: from the tuft's leaf as it was measured (FarShape), as the
// painted ones have it (paintStands), so that nothing changes where those begin. What else shades it is asked
// for from outside the tuft.
struct Tuft {
    float share;  // of the pixel's rays that take the light of all; 0: thick enough, or no plant
    Far far;
    float size, high, radius; // times the measured one; where on it, over the ground, m; how wide, m
    vec2 aside;   // from its middle, m
};
Tuft tuft;
void findTuft(RayHit hit) {
    LandLook land = pc.scene.radiance.land;
    tuft.share = 0.0;
    if (seenBit == 0u || hit.instance != kPatchInstance || hit.part == 0u || land.leafPixels <= 0.0) {
        return;
    }
    Stands kinds = Stands(land.kinds);
    uint k = (hit.part & 0xFFFFu) - 1u;
    if (kinds.v[k].blade <= 0.0) {
        return;
    }
    tuft.far = farOf(kinds.v[k].far);
    float tall = unpackHalf2x16(hit.part).y * (1.0 - kinds.v[k].sunk);
    tuft.size = tall / tuft.far.tall;
    tuft.share = 1.0 - smoothstep(0.75, 2.5, kinds.v[k].blade * tuft.size / (land.leafPixels * (pathCone.width + pathCone.spread * hit.t)));
    tuft.radius = tuft.far.radius * tuft.size;
    tuft.high = clamp(hit.objectPosition.y * length(hit.stalk), 0.0, tall);
    tuft.aside = hit.position.xz - hit.objectPosition.xz - hit.stalk.xz * hit.objectPosition.y;
}
// What of the sun gets through the tuft to that place. `gone`: how far it has to go through it, m.
float throughTuft(vec3 L, out float gone) {
    float tall = tuft.far.tall * tuft.size, a = max(dot(L.xz, L.xz), 1e-6), b = dot(tuft.aside, L.xz), inside = b * b - a * (dot(tuft.aside, tuft.aside) - tuft.radius * tuft.radius);
    gone = inside > 0.0 ? max((sqrt(inside) - b) / a, 0.0) : 0.0;
    gone = L.y > 1e-3 ? min(gone, max(tall - tuft.high, 0.0) / L.y) : gone;
    float leaf = 0.0;
    [[dont_unroll]] for (int i = 0; i < 3; ++i) {
        float s = gone * (float(i) + 0.5) / 3.0;
        leaf += farLeaf(tuft.far, length(tuft.aside + L.xz * s) / tuft.radius, clamp((tuft.high + L.y * s) / tall, 0.0, 1.0)) / 3.0;
    }
    // (All of its leaf, not `thin` of it: a place on a blade is where blades are close.)
    return exp(-leaf * gone / tuft.size * farFacing(tuft.far.upward, L.y));
}
#endif

// What it sends back of the sun's light; `sun`: what arrives where nothing is in
// the way. `coarse`, `mask`: sunRayVisibility's.
vec3 sunReflected(RayHit hit, PathSurface p, vec2 u, bool coarse, uint mask, out vec3 sun) {
    Lobes l = p.lobes;
    vec3 L = sunDiskDirection(pc.scene, u.x, u.y);
    float NoL = dot(p.N, L);
    sun = sunAt(hit.position);
#ifdef SURFACE_FRAGMENT
    if (paintedOn && (hit.terrain || hit.ground)) { // plants and stones, and the ground between them
        return any(greaterThan(paintedSun * sun, vec3(0.0))) ? paintedSun * sun * sunSeen(hit, L, coarse, mask) : vec3(0.0);
    }
#endif
#ifdef SURFACE_FRAGMENT
    if (tuft.share > 0.0 && u.x < tuft.share) {
        vec3 colour = l.diffuse + l.transmitted;
        float through = dot(l.transmitted, vec3(1.0)) / max(dot(colour, vec3(1.0)), 1e-5), gone, open_ = throughTuft(L, gone);
        return colour * farShine(tuft.far.upward, through, p.V, L) / kPi * sun * open_ * sunRayVisibility(hit.position + L * (gone + 0.004), L, coarse, mask);
    }
#endif
    // The lit side is the geometric normal's (mesh.frag's rule): a
    // thin surface's Lambert lobes take |N.L| where the shading
    // normal disagrees, GGX only where both face the sun.
    float NgoL = dot(hit.geometricNormal, L);
    bool thin = any(greaterThan(l.transmitted, vec3(0.0)));
    vec3 f = vec3(0.0);
    if (NgoL > 0.0 && NoL > 0.0) {
        f = l.diffuse / kPi + (l.specular ? specularBrdf(l, p.N, p.V, L, p.energyCompensation) : vec3(0.0));
    } else if (NgoL > 0.0 && thin) {
        f = l.diffuse / kPi;
    } else if (NgoL < 0.0) {
        f = l.transmitted / kPi;
    }
    if (all(lessThanEqual(f, vec3(0.0))) || all(lessThanEqual(sun, vec3(0.0)))) {
        return vec3(0.0);
    }
    float facing = abs(NoL);
    return f * facing * sun * sunSeen(hit, L, coarse, mask);
}

// Turns the path to where it goes on, by one lobe picked by its albedo; false:
// it ends here.
bool pathGoesOn(PathSurface p, vec2 pick, vec2 u, inout vec3 direction, inout vec3 throughput) {
    const vec3 kLuminance = vec3(0.2126, 0.7152, 0.0722);
    Lobes l = p.lobes;
    float wd = dot(l.diffuse, kLuminance);
    float wt = dot(l.transmitted, kLuminance);
    float ws = l.specular ? dot(mix(p.dfg.xxx, p.dfg.yyy, l.f0) * p.energyCompensation, kLuminance) * l.solid : 0.0;
    float total = wd + wt + ws;
    if (total <= 0.0) {
        return false;
    }
    float x = pick.x * total;
    if (x < wd) {
        direction = cosineDirection(p.N, u);
        throughput *= l.diffuse * (total / wd);
    } else if (x < wd + wt) {
        direction = cosineDirection(-p.N, u);
        throughput *= l.transmitted * (total / wt);
    } else {
        vec3 H = sampleGgxVisibleNormal(p.N, p.V, l.a, u);
        vec3 L = reflect(-p.V, H);
        float NoL = dot(p.N, L);
        if (NoL <= 0.0) {
            return false;
        }
        float NoV = max(dot(p.N, p.V), 1e-4);
        vec3 H2 = normalize(p.V + L);
        vec3 F = l.solid * fresnelSchlick(l.f0, clamp(dot(L, H2), 0.0, 1.0));
        float G2 = 4.0 * visibilitySmithGgxCorrelated(NoV, NoL, l.a) * NoL * NoV;
        throughput *= F * p.energyCompensation * (G2 / smithG1(NoV, l.a)) * (total / ws);
        direction = L;
    }
    return true;
}

#ifdef SURFACE_FRAGMENT
// From a place on a piece of a plant that moves in the wind to the same place on
// the plant as bounced light meets it, whole (moving_pose.comp). Without, light
// left a branch from inside its other self.
vec3 toWholePlant(RayHit hit) {
    uint index = hit.instance - kPlacedBase;
    PlacedInstance placed = pc.scene.placedInstances.placed[index];
    MovingBuffer moving = pc.scene.moving;
    MovingPlant plant = moving.plants.plants[pc.scene.prototypes.prototypes[placed.prototype].plant - 1u];
    PlantWind wind = plantWind(moving, pc.scene.wind, placed, index, pc.scene.cameraPosition);
    vec3 there = applyRigid(partPose(moving, wind, plant, hit.part), hit.objectPosition);
    wind.detail = 0.0;
    vec3 whole = applyRigid(partPose(moving, wind, plant, plant.stem), hit.objectPosition);
    return rotateByQuaternion(placedRotation(placed), (whole - there) * placedScale(placed));
}
#endif

#ifdef SURFACE_FRAGMENT
// What all further bounces come to at a surface, where that is known: with
// `strict`, not for a mirror's ray, nor where the path has gone so short a way that
// the cell is mostly the surface it comes from. From a place up to half a cell off
// (`u`), so that cells' edges turn to noise.
bool rememberedLight(RayHit hit, float spread, vec2 u, bool strict, out vec3 light) {
    light = vec3(0.0);
    float cell = radianceCellSize(hit.position);
    if (strict && (hit.t <= kRadianceNear * cell || spread < 0.5 * kDiffuseSpread)) {
        return false;
    }
    vec2 aside = (u - 0.5) * cell;
    mat3 frame = basisAround(hit.geometricNormal);
    return radianceAt(hit.position + frame[0] * aside.x + frame[1] * aside.y, hit.geometricNormal, light);
}

// A unit vector in 32 bits: the octahedron unfolded.
uint packDirection(vec3 d) {
    vec2 p = d.xz / (abs(d.x) + abs(d.y) + abs(d.z));
    if (d.y < 0.0) {
        p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    }
    return packSnorm2x16(p);
}

vec3 unpackDirection(uint packed) {
    vec2 p = unpackSnorm2x16(packed);
    vec3 d = vec3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y);
    if (d.y < 0.0) {
        d.xz = (1.0 - abs(d.zx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.z >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(d);
}
#endif

// The first surface of a path, for the denoiser's guides, motion and depth.
struct PathStart {
    bool hit;
    bool terrain;
    vec3 relative; // to the camera
    vec3 normal;
    float perceptualRoughness;
    vec3 diffuseAlbedo;
    vec3 specularAlbedo;
    uint instance;
    uint material;
    uint part; // RayHit's
    vec3 objectPosition;
    vec3 stalk;
};

// Exposed radiance (relative, in the furnace modes) along a ray from the
// camera, haze included. A path that leaves at once returns 0 and a start
// without a hit if `skyBehind` is false: the caller draws the sky. Light
// that arrives after the first surface is capped at `cap` exposed luminance
// per path (0: no cap): single very bright paths are noise no filter removes.
vec3 tracePath(vec3 origin, vec3 direction, uvec2 pixel, uint maxBounces, bool skyBehind, float cap,
               out PathStart start) {
    start = PathStart(false, false, vec3(0.0), vec3(0.0), 1.0, vec3(0.5), vec3(0.0), 0u, ~0u, 0u,
                      vec3(0.0), vec3(0.0));
    bool sunOn = PATH_MODE == kReferenceRadiance || PATH_MODE == kReferenceSun;
    vec3 radiance = vec3(0.0);
    vec3 firstRadiance = vec3(0.0); // of it, the light the first surface sent
    vec3 throughput = vec3(1.0);
#ifdef PATH_FIRST // the rest is path_bounce.comp's
    maxBounces = 1u;
    PathRay next = PathRay(vec3(0.0), kNoPathRay, uvec2(0u), 0u, 0.0);
#endif
    for (uint bounce = 0u; bounce < maxBounces; ++bounce) {
        uint mask = kSeenMask;
#ifdef SURFACE_FRAGMENT
        // A ray is of one of four kinds by chance alone: any pattern would stay in the picture
        // (DLSS-RR Integration Guide, 3.5).
        pathPixel = pixel;
        seenBit = bounce > 0u ? 0u : 0x10u << (pcg3d(uvec3(pixel, PATH_FRAME * 64u + 60u)).y >> 30u);
        mask = bounce > 0u ? kWholeMask : mask | seenBit;
#endif
        reliefSeen = bounce == 0u && groundFinest > 0.0;
        RayHit hit = traceClosest(origin, direction, kRayLength, mask);
        if (!hit.hit) {
            if (bounce == 0u && !skyBehind) {
#ifdef PATH_FIRST
                pc.scene.radiance.rays.rays[pixel.y * uint(round(1.0 / pc.scene.inverseResolution.x)) + pixel.x] =
                    next;
#endif
                return vec3(0.0);
            }
            radiance += throughput * skyAlong(origin, direction);
            break;
        }
#if defined(SURFACE_FRAGMENT) && !defined(PATH_TRUTH)
        if (bounce > 0u && pc.scene.radiance.on != 0u) {
            vec3 known;
            if (rememberedLight(hit, pathCone.spread, random2(pixel, 1u + bounce * 4u), true, known)) {
                radiance += throughput * known;
                break;
            }
        }
#endif
        PathSurface surface = pathSurface(hit, direction);
#ifdef SURFACE_FRAGMENT
        if (bounce == 0u && stoodBack > 0.0) { // a plant on this ground, before it
            hit.position -= direction * stoodBack;
            hit.t -= stoodBack;
            hit.tile = 0u;
        }
#endif
        Lobes l = surface.lobes;
        vec3 N = surface.N;
        vec2 dfg = surface.dfg;
        uint r = 1u + bounce * 4u;
#ifdef SURFACE_FRAGMENT
        tuft.share = 0.0;
        if (bounce == 0u) {
            findTuft(hit);
        }
#endif
        if (bounce == 0u) {
            start.hit = true;
            start.terrain = hit.terrain;
            start.relative = hit.position - pc.scene.cameraPosition;
            start.normal = N;
            start.perceptualRoughness = sqrt(l.a);
            // What leaves a leaf's back counts: its light is diffuse too.
            start.diffuseAlbedo = l.diffuse + l.transmitted;
            start.specularAlbedo = l.solid * mix(dfg.xxx, dfg.yyy, l.f0);
            start.instance = hit.instance;
            start.part = hit.part;
            start.objectPosition = hit.objectPosition;
            start.stalk = hit.stalk;
            start.material = hit.terrain ? ~0u : hit.materialIndex;
        }

        if (sunOn && pc.scene.sunDirection.y > -0.05) {
            bool coarse = false;
#ifdef SURFACE_FRAGMENT
            // In light that has bounced, or that far off, its map's detail is lost.
            coarse = bounce > 0u || pathCone.width + pathCone.spread * hit.t > kTerrainShadowDetail;
#endif
            vec3 sun;
            vec3 contribution = throughput * sunReflected(hit, surface, random2(pixel, r), coarse, mask, sun);
            if (PATH_MODE == kReferenceSun && any(greaterThan(contribution, vec3(0.0)))) {
                // The estimate over the closed form E cos / pi (no
                // visibility), for the disk sampling's normalization.
                float closed = max(dot(N, pc.scene.sunDirection), 0.0) / kPi;
                return closed > 0.0 ? contribution / (sun * closed) : vec3(0.0);
            }
            radiance += contribution;
            if (bounce == 0u) {
                firstRadiance = contribution;
            }
        }
        if (PATH_MODE == kReferenceSun) {
            break;
        }

        if (!pathGoesOn(surface, random2(pixel, r + 1u), random2(pixel, r + 2u), direction, throughput)) {
            break;
        }
#ifdef SURFACE_FRAGMENT
        if (bounce == 0u && paintedOn && (hit.terrain || hit.ground)) {
            hit.tile = 0u;
            if (random2(pixel, r + 3u).y < paintedBelow) { // from among the leaves down to the ground
                direction = reflect(direction, paintedGround);
                hit.position += paintedGround * 0.1;
                hit.geometricNormal = -paintedGround;
            }
        }
#endif
        if (!leaves(hit, direction, false, origin)) {
            // It meets the other side of the hollow, of the same stuff, and leaves that.
            throughput *= l.diffuse;
            direction = cosineDirection(hit.geometricNormal, random2(pixel, r + 3u));
        }
#ifdef SURFACE_FRAGMENT
        if (hit.part != 0u && hit.instance >= kPlacedBase) {
            origin += toWholePlant(hit);
        }
        pathCone.width += pathCone.spread * hit.t;
        pathCone.spread = max(pathCone.spread, kDiffuseSpread * min(4.0 * l.a, 1.0));
#endif
#ifdef PATH_FIRST
        next.origin = origin - pc.scene.cameraPosition;
        next.direction = packDirection(direction);
        next.through = uvec2(packHalf2x16(throughput.rg), packHalf2x16(vec2(throughput.b, cap)));
        break;
#endif

        if (bounce >= 2u) {
            float q = min(max(max(throughput.r, throughput.g), throughput.b), 0.95);
            if (random2(pixel, r + 3u).x >= q) {
                break;
            }
            throughput /= q;
        }
    }
    if (PATH_MODE == kReferenceRadiance) {
        if (cap > 0.0) {
            vec3 later = radiance - firstRadiance;
            float luminance = dot(later * pc.scene.sunIlluminance, vec3(0.2126, 0.7152, 0.0722)) *
                              pc.scene.exposure.exposure;
            radiance = firstRadiance + later * min(1.0, cap / max(luminance, 1e-6));
        }
        if (start.hit) {
            float hazeTransmittance;
            radiance = applyAerialPerspective(radiance, start.relative, 1.0, hazeTransmittance);
#ifdef PATH_FIRST
            next.spreadHaze = packHalf2x16(vec2(pathCone.spread, hazeTransmittance));
#endif
        }
#ifdef PATH_FIRST
        pc.scene.radiance.rays.rays[pixel.y * uint(round(1.0 / pc.scene.inverseResolution.x)) + pixel.x] = next;
#endif
        return radiance * pc.scene.sunIlluminance * pc.scene.exposure.exposure;
    }
    return radiance;
}

#endif
