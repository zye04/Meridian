// What the land hides from the eye: how high it stands in every direction, up to every distance
// (land_horizon.comp makes it anew each frame). For all that is far away and need not be drawn at all.
#ifndef LAND_HORIZON_GLSL
#define LAND_HORIZON_GLSL

const uint kHorizonDirections = 2048u, kHorizonRings = 256u; // must match land_horizon.h
const float kHorizonFrom = 24.0, kHorizonTo = 12000.0;       // m: the rings lie ever further apart
const float kHorizonTurn = 6.2831853;

// The land's rise over its distance, the most up to each ring; direction by direction, all rings of one together.
layout(buffer_reference, std430, buffer_reference_align = 4) buffer Horizon { float v[]; };

float horizonDistance(float ring) { return kHorizonFrom * pow(kHorizonTo / kHorizonFrom, ring / float(kHorizonRings - 1u)); }
float horizonRing(float d) { return log(d / kHorizonFrom) / log(kHorizonTo / kHorizonFrom) * float(kHorizonRings - 1u); }

// Whether all of the land's height hides what is `off` from the eye and `beside` metres wide to either
// side of that, and all under it. Never says so of anything that can be seen.
bool landHides(Horizon horizon, vec3 off, float beside) {
    float d = length(off.xz), before = 0.985 * d - beside - 6.0; // only land well before it
    if (before <= kHorizonFrom) {
        return false;
    }
    uint ring = min(uint(horizonRing(before)), kHorizonRings - 1u);
    float rise = off.y / (off.y > 0.0 ? d - beside : d + beside);
    float at = (atan(off.x, -off.z) / kHorizonTurn + 0.5) * float(kHorizonDirections) - 0.5, wide = beside / before / kHorizonTurn * float(kHorizonDirections);
    int from = int(floor(at - wide)), to = int(ceil(at + wide));
    if (to - from > 24) {
        return false;
    }
    for (int k = from; k <= to; ++k) {
        if (rise >= horizon.v[(uint(k) & (kHorizonDirections - 1u)) * kHorizonRings + ring]) {
            return false;
        }
    }
    return true;
}

// The same for a thing `tall` and `wide` with its foot at `off`, and for its shadow: `light` is the way to
// what throws it, `shadow` how many times as long as itself it may be.
bool landHidesThing(Horizon horizon, vec3 off, float tall, float wide, vec3 light, float shadow) {
    vec3 top = off + vec3(0.0, 1.03 * tall + 0.5, 0.0);
    if (!landHides(horizon, top, 0.5 * wide)) {
        return false;
    }
    float level = length(light.xz), reach = 1.5 * shadow * tall; // downhill it is longer than on level ground
    if (light.y <= 0.0 || level < 1e-3) {
        return true;
    }
    const int kParts = 8; // of its way through the air, from the top to where it lies: each as a whole
    vec3 along = vec3(-light.x, -light.y, -light.z) * (reach / level / float(kParts));
    for (int k = 0; k < kParts; ++k) {
        if (!landHides(horizon, top + along * float(k) + vec3(0.5 * along.x, 0.0, 0.5 * along.z), 0.5 * wide + 0.5 * length(along.xz))) {
            return false;
        }
    }
    return true;
}

#endif
