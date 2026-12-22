// The wind anywhere, the one place to ask: the weather's, shaped by land and
// cover, with its eddies and every local source. The same as WindField in
// wind_field.cpp, which says where the numbers come from; keep them equal.
// Evaluate with scene.wind and scene.previousWind for motion vectors.
#ifndef WIND_GLSL
#define WIND_GLSL

const float kOpenRoughness = 0.03;
const float kWindBlendHeight = 100.0;
const float kEddyTile = 9216.0;
const float kEddySizes[4] = float[](768.0, 192.0, 48.0, 12.0);
const float kEddyLife = 5.0;
const vec4 kOpenShares = vec4(0.24, 0.36, 0.27, 0.13);
const vec4 kForestShares = vec4(0.14, 0.26, 0.44, 0.16);

struct CoverAir {
    float height;
    float top;
    float low;
    float friction;
};

// The air over one point of the ground, at every height.
struct AirColumn {
    vec2 mean;  // the wind 10 m over open ground here
    vec2 along; // unit
    CoverAir cover;
    vec3 eddies;     // along, up, across; unit variance over all of them
    vec3 smallEddies; // the smallest ones' part of it, which slow things miss
    float friction;
    float warmth;
    float forest;
};

float openProfile(float height) {
    return log(1.0 + max(height, 0.0) / kOpenRoughness) / log(1.0 + 10.0 / kOpenRoughness);
}

float coverProfile(CoverAir air, float height) {
    if (height < air.height) {
        float below = (1.0 - max(height, 0.0) / air.height) / 0.9;
        return min(air.top * pow(max(air.low, 1e-4) / air.top, below), openProfile(height));
    }
    float dense = clamp(2.0 * (1.0 - air.top / openProfile(air.height)), 0.0, 1.0);
    float lifted = 0.7 * dense * air.height;
    float blend = max(kWindBlendHeight, 4.0 * air.height);
    float t = log((height - lifted) / (air.height - lifted)) /
              log((blend - lifted) / (air.height - lifted));
    return mix(air.top, openProfile(blend), t);
}

// The two of eight directions a wind lies between, and how far.
uvec2 windDirections(vec2 wind, out float between) {
    float turn = atan(wind.y, wind.x) * 4.0 / 3.14159265;
    turn = turn < 0.0 ? turn + 8.0 : turn;
    between = fract(turn);
    uint first = uint(turn) % 8u;
    return uvec2(first, (first + 1u) % 8u);
}

float windOpenness(uvec2 open, uint direction) {
    return unpackUnorm4x8(direction < 4u ? open.x : open.y)[direction & 3u];
}

vec2 landWind(Wind w, WindFieldBuffer field, vec2 xz) {
    if (field.landSize == 0u) {
        return w.direction * w.speed10m;
    }
    vec2 uv = xz / field.landPeriod * float(field.landSize) - 0.5;
    ivec2 base = ivec2(floor(uv));
    vec2 f = uv - vec2(base);
    int wrap = int(field.landSize) - 1;
    float between;
    uvec2 directions = windDirections(w.direction, between);
    vec4 flow = vec4(0.0);
    vec2 slope = vec2(0.0);
    float open = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 corner = ivec2(k & 1, k >> 1);
        vec2 side = mix(1.0 - f, f, vec2(corner));
        ivec2 at = (base + corner) & wrap;
        WindLandTexel texel = field.land.texels[at.y * int(field.landSize) + at.x];
        float weight = side.x * side.y;
        flow += weight * vec4(unpackHalf2x16(texel.flowXX), unpackHalf2x16(texel.flowZZ));
        slope += weight * unpackHalf2x16(texel.slope);
        uvec2 packed = uvec2(texel.open0, texel.open4);
        open += weight * mix(windOpenness(packed, directions.x),
                             windOpenness(packed, directions.y), between);
    }
    float speed = w.speed10m * pow(1.0 + max(flow.w, 0.0) / 60.0, 1.0 / 7.0);
    vec2 change = vec2(dot(flow.xy, w.direction), dot(flow.yz, w.direction));
    float amount = length(change);
    change *= amount > 1e-6 ? tanh(amount) / amount : 1.0;
    float shelter = 0.25 + 0.75 * open;
    float steep = length(slope);
    float slopeSpeed = (w.heating > 0.0 ? 3.0 : 1.5) * w.heating * min(steep / 0.4, 1.0) /
                       max(steep, 1e-4);
    return (w.direction + change) * speed * shelter + slope * slopeSpeed;
}

CoverAir unpackCoverAir(uint packed) {
    vec4 v = unpackUnorm4x8(packed);
    return CoverAir(v.x * 64.0, 1.5 * v.y * v.y, 1.5 * v.z * v.z, v.w * 0.25);
}

CoverAir coverAir(WindFieldBuffer field, vec2 xz, vec2 wind) {
    if (field.coverWidth == 0u) {
        return CoverAir(2.0, openProfile(2.0), openProfile(0.2),
                        0.4 / log(1.0 + 10.0 / kOpenRoughness));
    }
    ivec2 size = ivec2(field.coverWidth, field.coverHeight);
    vec2 uv = clamp((xz - field.coverOrigin) / field.coverCell - 0.5, vec2(0.0), vec2(size - 1));
    ivec2 base = ivec2(uv);
    vec2 f = uv - vec2(base);
    float between;
    uvec2 directions = windDirections(wind, between);
    vec4 sum = vec4(0.0);
    for (int k = 0; k < 8; ++k) {
        ivec2 corner = ivec2(k & 1, (k >> 1) & 1);
        vec2 side = mix(1.0 - f, f, vec2(corner));
        ivec2 at = min(base + corner, size - 1);
        uint direction = directions[k >> 2];
        CoverAir air = unpackCoverAir(
            field.cover.air[(int(direction) * size.y + at.y) * size.x + at.x]);
        sum += side.x * side.y * (k < 4 ? 1.0 - between : between) *
               vec4(air.height, air.top, air.low, air.friction);
    }
    return CoverAir(sum.x, sum.y, sum.z, sum.w);
}

uvec3 windHash(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

vec3 eddyNoise(vec3 p, int period, uint seed) {
    ivec3 i = ivec3(floor(p));
    vec3 f = p - vec3(i);
    f = f * f * (3.0 - 2.0 * f);
    vec3 sum = vec3(0.0);
    for (int k = 0; k < 8; ++k) {
        ivec3 corner = ivec3(k & 1, (k >> 1) & 1, k >> 2);
        vec3 side = mix(1.0 - f, f, vec3(corner));
        ivec3 at = i + corner;
        at -= period * ivec3(floor(vec3(at) / float(period)));
        uvec3 h = windHash(uvec3(at) + uvec3(1024u * seed, 0u, 0u));
        sum += side.x * side.y * side.z * vec3(h >> 8u) * (2.0 / 16777216.0);
    }
    return (sum - 1.0) * 2.7;
}

AirColumn airColumn(Wind w, vec2 xz) {
    AirColumn column;
    column.mean = landWind(w, w.field, xz);
    float speed = length(column.mean);
    column.along = speed > 1e-4 ? column.mean / speed : w.direction;
    column.cover = coverAir(w.field, xz, column.mean);
    column.forest = smoothstep(0.08, 0.12, column.cover.friction);
    vec4 shares = sqrt(mix(kOpenShares, kForestShares, column.forest));
    column.eddies = vec3(0.0);
    for (int n = 0; n < 4; ++n) {
        float size = kEddySizes[n];
        column.smallEddies = shares[n] * eddyNoise(vec3((xz - w.offset) / size,
                                                        w.travel / (kEddyLife * size)).xyz,
                                                   int(kEddyTile / size), uint(n));
        column.eddies += column.smallEddies;
    }
    column.friction = column.cover.friction * w.speed10m * w.gustiness / 0.3;
    column.warmth = 0.75 * max(w.heating, 0.0);
    return column;
}

// How strongly the air is stirred at a height (m/s, one standard deviation):
// along the wind, up, across it.
vec3 columnStir(AirColumn column, float height, float profile) {
    float inside = height < column.cover.height ? 0.8 * sqrt(profile / column.cover.top) : 1.0;
    vec3 mechanical = vec3(2.4, 1.25, 1.9) * column.friction;
    vec3 thermal = vec3(1.0, 0.6, 1.0) * column.warmth;
    return inside * sqrt(mechanical * mechanical + thermal * thermal) *
           vec3(1.0, min(height / 10.0, 1.0), 1.0);
}

// Without the sources. `small`: how much of the smallest eddies to count.
vec3 columnWind(AirColumn column, float height, float small) {
    float profile = coverProfile(column.cover, height);
    vec3 eddies = column.eddies - (1.0 - small) * column.smallEddies;
    eddies.x += (0.05 + 0.1 * column.forest) * (eddies.x * eddies.x - 1.0);
    vec3 moved = eddies * columnStir(column, height, profile);
    vec2 across = vec2(-column.along.y, column.along.x);
    vec2 flat_ = column.mean * profile + column.along * moved.x + across * moved.z;
    return vec3(flat_.x, moved.y, flat_.y);
}

vec3 sourceWind(WindFieldBuffer field, vec3 position) {
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < field.sourceCount; ++i) {
        WindSource source = field.sources[i];
        vec3 from = position - source.positionRadius.xyz;
        float far = length(from);
        float r = far / source.positionRadius.w;
        float ring = r * exp(0.5 - 0.5 * r * r);
        vec3 outward = from / max(far, 1e-4);
        sum += source.velocityOutward.xyz * exp(-r * r) +
               outward * (source.velocityOutward.w * ring) +
               vec3(-outward.z, 0.0, outward.x) * (source.swirl.x * ring);
    }
    return sum;
}

// m/s at a world position `height` meters above the ground.
vec3 windAt(Wind w, vec3 position, float height) {
    return columnWind(airColumn(w, position.xz), height, 1.0) + sourceWind(w.field, position);
}

#endif
