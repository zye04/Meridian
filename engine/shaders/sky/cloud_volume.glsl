// Clouds grown ahead of time (cloud_volume.h): the extinction of a block of
// air that repeats sideways, and the light scattered inside it, kept in a
// grid over the block (cloud_light.comp). Points are in the block's frame:
// m, y up from the ground the clouds grew over. Include after common.glsl,
// which declares CloudVolumeBuffer.
#ifndef CLOUD_VOLUME_GLSL
#define CLOUD_VOLUME_GLSL

const float kCloudPi = 3.14159265;
const float kCloudBrickCells = 8.0;
const float kCloudBrickSamples = 11.0; // one before the cells, two after
const uint kCloudBrickClear = 0x80000000u;
// Samples below this are clear air, by how much water it lacks: cut after
// filtering, cloud thinner than a cell stays whole.
const float kCloudZero = 64.0 / 255.0;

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

// Set by the view march where a cell is wider than a pixel: the samples between
// are then found by a cubic B-spline, not straight lines, whose kinks hatched
// soft cloud with the grid.
bool cloudSmooth = false;

// Extinction (1/m) in a brick that holds cloud.
float cloudBrickExtinction(CloudVolumeBuffer volume, CloudPlace place) {
    uvec3 slots = uvec3(volume.atlasX, volume.atlasY, volume.atlasZ);
    uvec3 slot = uvec3(place.entry % slots.x, place.entry / slots.x % slots.y,
                       place.entry / (slots.x * slots.y));
    vec3 local = place.at - vec3(place.brick) * kCloudBrickCells;
    vec3 origin = vec3(slot) * kCloudBrickSamples + 1.5;
    vec3 size = vec3(slots) * kCloudBrickSamples;
    float code;
    if (cloudSmooth) {
        // Eight straight-line fetches, placed and weighed to sum 4^3 samples
        // (Sigg and Hadwiger 2005).
        vec3 base = min(floor(local), kCloudBrickCells - 1.0);
        vec3 f = local - base;
        vec3 g = 1.0 - f;
        vec3 w0 = g * g * g / 6.0;
        vec3 w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
        vec3 w3 = f * f * f / 6.0;
        vec3 low = w0 + w1;
        vec3 high = 1.0 - low;
        vec3 a = (origin + base - 1.0 + w1 / low) / size;
        vec3 b = (origin + base + 1.0 + w3 / high) / size;
        code = 0.0;
        for (int i = 0; i < 8; ++i) {
            bvec3 far = bvec3((i & 1) != 0, (i & 2) != 0, (i & 4) != 0);
            vec3 weight = mix(low, high, far);
            code += weight.x * weight.y * weight.z *
                    textureLod(textures3D[volume.atlas], mix(a, b, far), 0.0).r;
        }
    } else {
        code = textureLod(textures3D[volume.atlas], (origin + local) / size, 0.0).r;
    }
    code = max(code - kCloudZero, 0.0) / (1.0 - kCloudZero);
    return code * code * volume.peak;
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

// Which layer of clouds everything here is about.
int grownLayer = 0;

// The clouds between two moments of their series: each point looks back along
// the wind into the one before and ahead into the one after.
struct CloudSpot {
    CloudPlace before;
    CloudPlace after;
};

bool cloudsMove() {
    return pc.scene.clouds.layers[grownLayer].phase >= 0.0;
}

vec3 cloudWind(CloudVolumeBuffer volume, vec3 p) {
    float up = float(volume.windUp); // the sampler repeats; up mustn't
    vec3 uvw = vec3(p.xz / (float(volume.windAcross) * volume.windCell),
                    clamp((p.y - volume.windFloor) / volume.windCellUp, 0.5, up - 0.5) / up);
    return textureLod(textures3D[volume.wind], uvw, 0.0).xyz * volume.windPeak;
}

CloudSpot cloudSpot(CloudVolumeBuffer volume, vec3 p, int level) {
    CloudSpot spot;
    if (!cloudsMove()) {
        spot.before = cloudPlace(volume, p, level);
        spot.after = spot.before;
        return spot;
    }
    CloudVolumeBuffer next = pc.scene.clouds.layers[grownLayer].next;
    float phase = pc.scene.clouds.layers[grownLayer].phase;
    vec3 move = mix(cloudWind(volume, p), cloudWind(next, p), phase) * volume.interval;
    spot.before = cloudPlace(volume, p - move * phase, level);
    spot.after = cloudPlace(next, p + move * (1.0 - phase), level);
    return spot;
}

bool cloudSpotClear(CloudSpot spot) {
    return spot.before.entry >= kCloudBrickClear && spot.after.entry >= kCloudBrickClear;
}

// Extinction (1/m) at a spot.
float cloudSpotExtinction(CloudVolumeBuffer volume, CloudSpot spot) {
    float before = spot.before.entry >= kCloudBrickClear ? 0.0 : cloudBrickExtinction(volume, spot.before);
    if (!cloudsMove()) {
        return before;
    }
    CloudVolumeBuffer next = pc.scene.clouds.layers[grownLayer].next;
    float after = spot.after.entry >= kCloudBrickClear ? 0.0 : cloudBrickExtinction(next, spot.after);
    float phase = pc.scene.clouds.layers[grownLayer].phase;
    if (volume.interval <= 0.0) {
        // The series' end dissolves into its start. A tenth of a thick cloud is
        // still opaque: by even shares the old ones stood whole to the end, then
        // vanished. By fourth powers each thins out for a third of the time.
        vec2 share = vec2(1.0 - phase, phase);
        share *= share;
        share *= share;
        return dot(share, vec2(before, after));
    }
    return mix(before, after, phase);
}

// How far (m) the ray from a clear spot runs before it can meet cloud. The wind
// differs along the way: less what that can shift the clouds by.
const float kCloudWindSpread = 0.35;

float cloudSpotGap(CloudVolumeBuffer volume, CloudSpot spot, vec3 direction, int level) {
    float gap = cloudGap(volume, spot.before, direction, level);
    if (!cloudsMove()) {
        return gap;
    }
    CloudVolumeBuffer next = pc.scene.clouds.layers[grownLayer].next;
    gap = min(gap, cloudGap(next, spot.after, direction, level));
    float shift = kCloudWindSpread * volume.windPeak * volume.interval;
    return gap >= 1e8 ? gap : max(gap - shift, 0.5 * volume.levels[level].cellUp);
}

float cloudVolumeExtinction(CloudVolumeBuffer volume, vec3 p, int level) {
    CloudSpot spot = cloudSpot(volume, p, level);
    return cloudSpotExtinction(volume, spot);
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
        CloudSpot spot = cloudSpot(volume, q, level);
        if (cloudSpotClear(spot)) {
            float gap = cloudSpotGap(volume, spot, direction, level);
            if (gap >= 1e8) {
                t = reach;
                break;
            }
            t += gap + 0.01;
            continue;
        }
        float passed = cloudSpotExtinction(volume, spot) * ds;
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

// Cells along a side of the blocks cloud_light_air.comp marks.
const int kCloudAirBlock = 8;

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

// Extinction (1/m) now, as coarse as the light grid: one fetch, where many ask.
float cloudAir(CloudVolumeBuffer volume, vec3 p) {
    return p.y < volume.bottom || p.y > volume.top
               ? 0.0
               : textureLod(textures3D[volume.air], cloudLightUv(volume, p), 0.0).r;
}

// A world point in the block's frame.
vec3 cloudVolumePoint(vec3 world) {
    CloudLayer l = pc.scene.clouds.layers[grownLayer];
    return vec3(world.x - l.offset.x, world.y - l.volume.ground, world.z - l.offset.y);
}

bool cloudsAreGrown() {
    return pc.scene.clouds.grownLayers > 0u;
}

// Optical depth from a world point to the sun through a layer, from below it too.
float cloudLayerSunDepth(int layer, vec3 world) {
    int was = grownLayer;
    grownLayer = layer;
    CloudVolumeBuffer volume = pc.scene.clouds.layers[layer].volume;
    vec3 p = cloudVolumePoint(world);
    vec3 sun = pc.scene.sunDirection;
    // Where the ray to the sun enters the layer's grid.
    p += sun * (max(volume.bottom - p.y, 0.0) / max(sun.y, 0.02));
    float depth = p.y > volume.top ? 0.0 : cloudSunDepth(volume, p);
    grownLayer = was;
    return depth;
}

#endif
