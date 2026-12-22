// Clouds grown ahead of time (cloud_volume.h): the extinction of a block of
// air that repeats sideways, and the light scattered inside it, kept in a
// grid over the block (cloud_light.comp). Points are in the block's frame:
// m, y up from the ground the clouds grew over. Include after common.glsl,
// which declares CloudVolumeBuffer.
#ifndef CLOUD_VOLUME_GLSL
#define CLOUD_VOLUME_GLSL

const float kCloudPi = 3.14159265;
const float kCloudBrickCells = 8.0;
const float kCloudBrickSamples = 9.0;
const uint kCloudBrickClear = 0x80000000u;

// Where a point falls in one level: the brick's index entry, its unwrapped
// coordinates and the point's place among the level's samples (x, z, up).
struct CloudPlace {
    uint entry;
    ivec3 brick;
    vec3 at;
};

CloudPlace cloudPlace(CloudVolumeBuffer volume, vec3 p, int level) {
    CloudLevel l = volume.levels[level];
    CloudPlace place;
    place.at = vec3(p.xz / l.cell, p.y / l.cellUp) - 0.5;
    place.brick = ivec3(floor(place.at / kCloudBrickCells));
    if (place.brick.z < 0 || place.brick.z >= int(l.up)) {
        place.entry = kCloudBrickClear; // above or below everything
        return place;
    }
    int across = int(l.across);
    ivec2 b = place.brick.xy % across;
    b += across * ivec2(lessThan(b, ivec2(0)));
    place.entry = volume.index[l.first + uint((place.brick.z * across + b.y) * across + b.x)];
    return place;
}

// Extinction (1/m) in a brick that holds cloud.
float cloudBrickExtinction(CloudVolumeBuffer volume, CloudPlace place) {
    uvec3 slots = uvec3(volume.atlasX, volume.atlasY, volume.atlasZ);
    uvec3 slot = uvec3(place.entry % slots.x, place.entry / slots.x % slots.y,
                       place.entry / (slots.x * slots.y));
    vec3 local = place.at - vec3(place.brick) * kCloudBrickCells;
    vec3 uvw = (vec3(slot) * kCloudBrickSamples + local + 0.5) / (vec3(slots) * kCloudBrickSamples);
    float code = textureLod(textures3D[volume.atlas], uvw, 0.0).r;
    return code * code * volume.peak;
}

float cloudVolumeExtinction(CloudVolumeBuffer volume, vec3 p, int level) {
    CloudPlace place = cloudPlace(volume, p, level);
    return place.entry >= kCloudBrickClear ? 0.0 : cloudBrickExtinction(volume, place);
}

// How far (m) the ray from a place without cloud runs before it can meet any:
// to the edge of the box of bricks known to be clear around it.
float cloudGap(CloudVolumeBuffer volume, CloudPlace place, vec3 direction, int level) {
    const float kFar = 1e9;
    CloudLevel l = volume.levels[level];
    vec3 d = vec3(direction.xz / l.cell, direction.y / l.cellUp);
    uint away = place.entry & 0xffffu;
    if (away == 0u) { // above or below every brick
        float edge = place.brick.z < 0 ? 0.0 : float(l.up) * kCloudBrickCells;
        float t = abs(d.z) > 1e-9 ? (edge - place.at.z) / d.z : -1.0;
        return t > 0.0 ? t : kFar;
    }
    float reach = float(away) - 1.0;
    vec3 lo = (vec3(place.brick) - reach) * kCloudBrickCells;
    vec3 hi = (vec3(place.brick) + reach + 1.0) * kCloudBrickCells;
    vec3 t = mix(lo, hi, vec3(greaterThan(d, vec3(0.0)))) - place.at;
    t = mix(t / d, vec3(kFar), vec3(lessThan(abs(d), vec3(1e-9))));
    return min(t.x, min(t.y, t.z));
}

// Walks from p until the optical depth reaches `target`, the clouds end or
// `reach` (m) or the steps run out. Returns the optical depth passed; travelled: how far it got,
// at the target if reached. Steps are half a cell of the level.
float cloudWalk(CloudVolumeBuffer volume, vec3 p, vec3 direction, int level, float jitter,
                float target, float reach, int steps, out float travelled) {
    float ds = 0.5 * volume.levels[level].cellUp;
    float depth = 0.0;
    float t = 0.0;
    for (int i = 0; i < steps && t < reach; ++i) {
        vec3 q = p + direction * (t + jitter * ds);
        CloudPlace place = cloudPlace(volume, q, level);
        if (place.entry >= kCloudBrickClear) {
            float gap = cloudGap(volume, place, direction, level);
            if (gap >= 1e8) {
                t = reach;
                break;
            }
            t += gap + 0.01;
            continue;
        }
        float passed = cloudBrickExtinction(volume, place) * ds;
        if (depth + passed >= target) {
            travelled = t + ds * (target - depth) / passed;
            return target;
        }
        depth += passed;
        t += ds;
    }
    travelled = min(t, reach);
    return depth;
}

// Water droplets 16 um across (Jendersie and d'Eon 2023): a spike along the
// light with weight 1 - w, and Draine's phase function with weight w.
const float kDropletSpike = 0.9931; // Henyey-Greenstein g
const vec3 kDropletWide = vec3(0.5830, 25.10, 0.4940); // g, alpha, w
// The spike after the few turns light takes staying in it.
const float kDropletSpikeSpread = 0.96;
// Mean cosine of the whole.
const float kDropletMean = 0.86;

float dropletWide(float cosine) {
    float g = kDropletWide.x;
    float a = kDropletWide.y;
    float d = max(1.0 + g * g - 2.0 * g * cosine, 1e-6);
    return (1.0 - g * g) / (4.0 * kCloudPi * d * sqrt(d)) * (1.0 + a * cosine * cosine) /
           (1.0 + a * (1.0 + 2.0 * g * g) / 3.0);
}

float dropletSpike(float g, float cosine) {
    float d = max(1.0 + g * g - 2.0 * g * cosine, 1e-6);
    return (1.0 - g * g) / (4.0 * kCloudPi * d * sqrt(d));
}

// The phase function toward the sun at `cosine` between view and sun: x for
// light straight from it, y for light that has stayed in the spike.
vec2 dropletPhases(float cosine) {
    float wide = kDropletWide.z * dropletWide(cosine);
    return wide + (1.0 - kDropletWide.z) * vec2(dropletSpike(kDropletSpike, cosine),
                                                dropletSpike(kDropletSpikeSpread, cosine));
}

// What a droplet sends back along a view ray from a sun of illuminance 1
// behind `depth` of cloud. Light turned only by the spike still comes from
// the sun, all but: it counts as a second, slower fading sun.
float cloudSunlight(vec2 phases, float depth) {
    float straight = exp(-depth);
    float spike = exp(-depth * kDropletWide.z);
    return straight * phases.x + (spike - straight) * phases.y;
}

vec3 cloudLightUv(CloudVolumeBuffer volume, vec3 p) {
    float up = float(volume.lightUp); // the sampler repeats; up mustn't
    return vec3(p.xz / (float(volume.lightAcross) * volume.lightCell),
                clamp((p.y - volume.bottom) / volume.lightCellUp, 0.5, up - 0.5) / up);
}

// Optical depth from p to the sun, from the grid.
float cloudSunDepth(CloudVolumeBuffer volume, vec3 p) {
    return textureLod(textures3D[volume.sunDepth], cloudLightUv(volume, p), 0.0).r;
}

// The light scattered more than once that a droplet at p sends back along a
// view ray: x from a sun of illuminance 1, y the share that began in the
// sky; the rest, 1 - y, began on the ground (droplets absorb nothing). The
// grid holds the mean of the arriving light and of light times direction.
vec2 cloudScattered(CloudVolumeBuffer volume, vec3 p, vec3 direction) {
    vec3 uvw = cloudLightUv(volume, p);
    vec4 basis = vec4(1.0, 3.0 * kDropletMean * direction);
    float sun = dot(textureLod(textures3D[volume.sunScattered], uvw, 0.0), basis);
    float sky = dot(textureLod(textures3D[volume.skyScattered], uvw, 0.0), basis);
    return vec2(max(sun, 0.0), clamp(sky, 0.0, 1.0));
}

// A world point in the block's frame.
vec3 cloudVolumePoint(vec3 world) {
    Clouds c = pc.scene.clouds;
    return vec3(world.x - c.volumeOffset.x, world.y - c.volume.ground, world.z - c.volumeOffset.y);
}

bool cloudsAreGrown() {
    return pc.scene.clouds.volumeLevels > 0u;
}

#endif
