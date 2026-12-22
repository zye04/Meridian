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
    // Clear: kCloudBrickClear and how many bricks around are. Else its place in the
    // atlas (6 bits, 6, 8) and which eighths of it hold any cloud (8).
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

// How much less water cloud holds here than its grid says (in units of the
// samples): where one tile meets the next, clouds shrink rather than fade.
float cloudThin = 0.0;

// Extinction (1/m) in a brick that holds cloud.
float cloudBrickExtinction(CloudVolumeBuffer volume, CloudPlace place) {
    vec3 local = place.at - vec3(place.brick) * kCloudBrickCells;
    // Nothing to look for in an eighth of the brick that holds none.
    uvec3 eighth = uvec3(greaterThanEqual(local, vec3(0.5 * kCloudBrickCells)));
    if ((place.entry >> (20u + eighth.x + 2u * eighth.y + 4u * eighth.z) & 1u) == 0u) {
        return 0.0;
    }
    uvec3 slots = uvec3(volume.atlasX, volume.atlasY, volume.atlasZ);
    uvec3 slot = uvec3(place.entry, place.entry >> 6u, place.entry >> 12u) & uvec3(63u, 63u, 255u);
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
                    textureLod(textures3D[nonuniformEXT(volume.atlas)], mix(a, b, far), 0.0).r;
        }
    } else {
        code = textureLod(textures3D[nonuniformEXT(volume.atlas)], (origin + local) / size, 0.0).r;
    }
    code = max(code - kCloudZero - cloudThin, 0.0) / (1.0 - kCloudZero);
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

// Which layer of clouds everything here is about, and which of its skies: the one
// that lies where the point is.
int grownLayer = 0;
int grownSky = 0;

CloudVolumeBuffer cloudSkyVolume() {
    return pc.scene.clouds.grown.skies[grownSky].volume;
}

// A layer is cut into triangles, and around each of their corners lies one sky,
// shifted by an amount of its own: a sky repeats every few kilometers, which
// showed from afar as rows of the same clouds (after Heitz and Neyret 2018), and
// the weather differs from place to place.
struct CloudTiles {
    int sky[3]; // of the corners around the point; below 0: clear
    vec2 shift[3]; // m, add to a point in the block's frame
    float share[3]; // of 1; 0: no say here
    float edge[3]; // 0-1: 0 where another sky takes this one's place
    // m, less than the way to where a corner without a say gets one, and to where
    // any other than these does.
    float starts[3];
    float alone;
};

// Where two corners are about as near (barycentric), both have a say.
const float kCloudTileSeam = 0.12;

// The seams wander, or they would cut clouds along planes: waves of three sizes,
// up to kCloudSeamWander of a block in all.
const float kCloudSeamWander = 0.045;
const float kCloudSeamSlope = 6.5; // most a distance grows by it

// A new sky sweeps over a tile with the wind, from this far (tiles) before its
// corner to as far behind; clouds thin out this near (of 1) to its front.
const float kCloudSweep = 0.8;
const float kCloudSweepSeam = 0.06;
const uint kNoCloudSky = 15u;

vec2 cloudSeamWave(vec3 p) {
    vec3 q = p * (6.2832 / pc.scene.clouds.grown.layers[grownLayer].tileBlock);
    vec2 w = 0.024 * sin(vec2(q.z * 6.0 + q.y * 4.0, q.x * 7.0 - q.y * 5.0));
    w += 0.013 * sin(vec2(q.x * 15.0 + q.z * 9.0 + q.y * 11.0, q.z * 16.0 - q.x * 8.0 + q.y * 13.0));
    return w + 0.008 * sin(vec2(q.z * 37.0 - q.x * 21.0 + q.y * 31.0, q.x * 39.0 + q.z * 19.0 - q.y * 29.0));
}

// The way (m) in which nothing changes that is this far off in tiles: the seams'
// wander brings it nearer, but not by more than it slopes.
float cloudTileWay(float far, float side, float block) {
    float even = max(far, 0.0) * side;
    return max(even - 2.4 * kCloudSeamWander * block, even / kCloudSeamSlope);
}

CloudTiles cloudTiles(vec3 p) {
    CloudLayer l = pc.scene.clouds.grown.layers[grownLayer];
    CloudTiles tiles;
    tiles.sky = int[3](-1, -1, -1);
    tiles.shift = vec2[3](vec2(0.0), vec2(0.0), vec2(0.0));
    tiles.share = float[3](1.0, 0.0, 0.0);
    tiles.edge = float[3](1.0, 1.0, 1.0);
    tiles.starts = float[3](0.0, 1e9, 1e9);
    tiles.alone = 1e9;
    if (l.levels == 0u) {
        return tiles;
    }
    float side = 64.0 * l.tileBlock / float(l.tiles); // the offset's period, 64 blocks
    vec2 at = (p.xz + l.tileBlock * cloudSeamWave(p)) / side;
    vec2 cell = floor(at);
    vec2 f = at - cell;
    bool low = f.x > f.y;
    vec2 corners[3] = vec2[3](cell, cell + (low ? vec2(1.0, 0.0) : vec2(0.0, 1.0)), cell + 1.0);
    float w[3] = float[3](1.0 - max(f.x, f.y), abs(f.x - f.y), min(f.x, f.y));
    float most = max(w[0], max(w[1], w[2]));
    float sum = 0.0;
    float clearFor = 0.0; // tiles without any cloud from here on
    bool clear = true;
    for (int i = 0; i < 3; ++i) {
        // Repeats with the wind's offset; far west or south of it too.
        uvec2 c = uvec2(ivec2(corners[i] - float(l.tiles) * floor(corners[i] / float(l.tiles)))) % l.tiles;
        uvec2 tile = pc.scene.clouds.grown.tiles[l.firstTile + c.y * l.tiles + c.x];
        uint sky = tile.y & 15u;
        uint old = tile.y >> 4u & 15u;
        clear = clear && sky == kNoCloudSky && old == kNoCloudSky;
        // Its nearest cloudy corner, less how far a corner's say reaches.
        clearFor = max(clearFor, float(tile.y >> 8u & 255u) / 16.0 - distance(at, corners[i]) - 0.87);
        float edge = 1.0;
        float front = 0.0; // to a sweep, in tiles; behind it lies another sky
        if (sky != old) {
            float swept = float(tile.y >> 16u) / 65535.0 * (1.0 + 2.0 * kCloudSweepSeam) - kCloudSweepSeam;
            float away = 0.5 + 0.5 * dot(at - corners[i], l.wind) / kCloudSweep - swept;
            sky = away < 0.0 ? sky : old;
            edge = smoothstep(0.0, kCloudSweepSeam, abs(away));
            front = max(abs(away) - kCloudSweepSeam, 0.0) * 2.0 * kCloudSweep;
            tiles.alone = min(tiles.alone, cloudTileWay(front, side, l.tileBlock));
        }
        // Differences of these weights change by at most sqrt(5) a tile.
        float behind = most - w[i];
        tiles.sky[i] = sky == kNoCloudSky ? -1 : int(sky);
        tiles.shift[i] = vec2(tile.x & 0xffffu, tile.x >> 16u) / 65536.0 * l.tileBlock;
        tiles.share[i] = max(1.0 - behind / kCloudTileSeam, 0.0);
        tiles.edge[i] = edge;
        tiles.starts[i] = behind < kCloudTileSeam ? 0.0
                                                  : cloudTileWay((behind - kCloudTileSeam) / 2.2361, side, l.tileBlock);
        sum += tiles.share[i];
    }
    for (int i = 0; i < 3; ++i) {
        tiles.share[i] /= sum;
    }
    // Another corner starts at nothing on the triangle's edge, where one of these
    // still has half, and has a say no sooner than 0.17 tiles past it.
    float beyond = min(w[0], min(w[1], w[2])) / 1.4142 + 0.17;
    tiles.alone = min(tiles.alone, cloudTileWay(clear ? max(beyond, clearFor) : beyond, side, l.tileBlock));
    return tiles;
}

// cloudThin for one of the tiles: none alone, little at even shares.
float cloudTileThin(CloudTiles tiles, int i) {
    return 0.75 * pow(1.0 - tiles.share[i] * tiles.edge[i], 2.4);
}

// Turns to the sky with most say at p and moves p into its frame; false: clear.
bool cloudMainSky(inout vec3 p) {
    CloudTiles tiles = cloudTiles(p);
    int most = 0;
    for (int i = 1; i < 3; ++i) {
        most = tiles.share[i] > tiles.share[most] ? i : most;
    }
    grownSky = tiles.sky[most];
    p.xz += tiles.shift[most];
    return grownSky >= 0;
}

// Times the eddies finer than the grid (cloud_noise.comp); set by the view march
// where they would show. A solver loses swirls smaller than six cells or so, which
// left clouds overhead smooth over a hundred pixels. These carry the air on
// from there: three sizes, and up close three finer.
float cloudEddies = 0.0;
const float kCloudEddyTile = 26.0; // cells across a tile: eddies of 6.5, 3.2 and 1.6
const float kCloudEddyReach = 0.3;
const float kCloudEddyMost = 0.8; // the noise is hardly ever longer
const float kCloudFineEddies = 6.7; // times finer
float cloudFineEddies = 0.0; // 0-1

// How far (m) they carried the place asked last.
vec3 cloudCarried = vec3(0.0);

// Set by the view march, which asks only where cloudRoom found cloud about: places
// then aren't looked up once more to see if there is any.
bool cloudKnownNear = false;

// A place as the finer eddies leave it. They ride with the air: `p` is where it
// is at the moment asked; `stirred`: how turbulent the air is (markWindTurbulence).
CloudPlace cloudEddyPlace(CloudVolumeBuffer volume, vec3 p, int level, float stirred) {
    cloudCarried = vec3(0.0);
    stirred = max(stirred - 0.1, 0.0) / 0.9; // too little to see
    if (stirred * cloudEddies <= 0.0) {
        return cloudPlace(volume, p, level);
    }
    if (!cloudKnownNear) {
        CloudPlace place = cloudPlace(volume, p, level);
        if (place.entry >= kCloudBrickClear && (place.entry & 0xffffu) > 2u) {
            return place;
        }
    }
    float tile = kCloudEddyTile * volume.levels[0].cell;
    vec3 carried = textureLod(textures3D[pc.scene.clouds.eddyNoise], p / tile, 0.0).xyz;
    if (cloudFineEddies > 0.0) {
        carried += cloudFineEddies * 0.29 * // kCloudFineEddies^-0.65
                   textureLod(textures3D[pc.scene.clouds.eddyNoise], p.zxy * (kCloudFineEddies / tile), 0.0).xyz;
    }
    cloudCarried = stirred * cloudEddies * kCloudEddyReach * tile * carried;
    return cloudPlace(volume, p + cloudCarried, level);
}

// The clouds between two moments of their series: each point looks back along
// the wind into the one before and ahead into the one after.
struct CloudSpot {
    CloudPlace before;
    CloudPlace after;
    // Clear so far around that no wind brings cloud here: the places are the
    // point's own, not looked back and ahead for.
    bool far;
};

bool cloudsMove() {
    return pc.scene.clouds.grown.skies[grownSky].phase >= 0.0;
}

// xyz: m/s; w: markWindTurbulence.
vec4 cloudWind(CloudVolumeBuffer volume, vec3 p) {
    float up = float(volume.windUp); // the sampler repeats; up mustn't
    vec3 uvw = vec3(p.xz / (float(volume.windAcross) * volume.windCell),
                    clamp((p.y - volume.windFloor) / volume.windCellUp, 0.5, up - 0.5) / up);
    return textureLod(textures3D[nonuniformEXT(volume.wind)], uvw, 0.0) * vec4(vec3(volume.windPeak), 1.0);
}

// The wind at the last spot, and where the eddies carried it in the moment before
// and the one after; with cloudHoldWind, so it is at those that follow: the first
// steps toward the sun stay within the wind grid's cell and move as one.
vec4 cloudLastWind = vec4(0.0);
vec3 cloudHeld[2] = vec3[2](vec3(0.0), vec3(0.0));
bool cloudHoldWind = false;

CloudSpot cloudSpot(CloudVolumeBuffer volume, vec3 p, int level) {
    CloudSpot spot;
    spot.far = false;
    if (!cloudsMove()) {
        spot.before = cloudEddyPlace(volume, p, level, 1.0);
        spot.after = spot.before;
        return spot;
    }
    CloudVolumeBuffer next = pc.scene.clouds.grown.skies[grownSky].next;
    float phase = pc.scene.clouds.grown.skies[grownSky].phase;
    if (!cloudHoldWind) {
        if (!cloudKnownNear) {
            spot.before = cloudPlace(volume, p, level);
        }
        if (!cloudKnownNear && spot.before.entry > kCloudBrickClear + 1u) {
            spot.after = cloudPlace(next, p, level);
            CloudLevel l = volume.levels[level];
            float moved = volume.windPeak * volume.interval + kCloudEddyReach * kCloudEddyTile * volume.levels[0].cell;
            // Bricks from here to the nearest that holds any, less this one and it.
            float room = (float(min(spot.before.entry & 0xffffu, spot.after.entry & 0xffffu)) - 1.0) *
                         kCloudBrickCells * min(l.cell, l.cellUp);
            if (spot.after.entry >= kCloudBrickClear && room > moved) {
                spot.far = true;
                return spot;
            }
        }
        cloudLastWind = mix(cloudWind(volume, p), cloudWind(next, p), phase);
    }
    vec4 wind = cloudLastWind;
    vec3 move = wind.xyz * volume.interval;
    if (cloudHoldWind) {
        spot.before = cloudPlace(volume, p - move * phase + cloudHeld[0], level);
        spot.after = cloudPlace(next, p + move * (1.0 - phase) + cloudHeld[1], level);
        return spot;
    }
    spot.before = cloudEddyPlace(volume, p - move * phase, level, wind.w);
    cloudHeld[0] = cloudCarried;
    spot.after = cloudEddyPlace(next, p + move * (1.0 - phase), level, wind.w);
    cloudHeld[1] = cloudCarried;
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
    CloudVolumeBuffer next = pc.scene.clouds.grown.skies[grownSky].next;
    float after = spot.after.entry >= kCloudBrickClear ? 0.0 : cloudBrickExtinction(next, spot.after);
    float phase = pc.scene.clouds.grown.skies[grownSky].phase;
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
    // Next to cloud, but none here: what little wind or eddies carry between two
    // samples a stride apart shows up in the next frame's.
    float least = 2.0 * volume.levels[level].cellUp;
    float stray = kCloudEddyMost * cloudEddies * kCloudEddyReach * kCloudEddyTile * volume.levels[0].cell;
    if (!cloudsMove()) {
        return gap >= 1e8 || stray == 0.0 ? gap : max(gap - stray, least);
    }
    CloudVolumeBuffer next = pc.scene.clouds.grown.skies[grownSky].next;
    gap = min(gap, cloudGap(next, spot.after, direction, level));
    float shift = (spot.far ? 1.0 : kCloudWindSpread) * volume.windPeak * volume.interval + stray;
    return gap >= 1e8 ? gap : max(gap - shift, least);
}

float cloudVolumeExtinction(CloudVolumeBuffer volume, vec3 p, int level) {
    CloudSpot spot = cloudSpot(volume, p, level);
    return cloudSpotExtinction(volume, spot);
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

// Ice: rough crystals, whose mean cosine is measured at 0.73 to 0.76, without a halo.
// Half of what they turn goes into a spike too, narrower as they are larger; the rest
// far wider than from droplets, so that ice is brighter seen from the side.
const float kIceSpike = 0.998;
const float kIceWide = 0.5; // Henyey-Greenstein g, with the droplets' weight
const float kIceMean = 0.752;

// How much of a cloud is ice at a height (m): none below some -18 degrees, all from
// -28, in the middle latitudes' summer.
float cloudIce(float height) {
    return smoothstep(6000.0, 7500.0, height);
}

// dropletPhases for ice.
vec2 icePhases(float cosine) {
    float wide = kDropletWide.z * dropletSpike(kIceWide, cosine);
    return wide + (1.0 - kDropletWide.z) * vec2(dropletSpike(kIceSpike, cosine),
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
    return textureLod(textures3D[nonuniformEXT(volume.sunDepth)], cloudLightUv(volume, p), 0.0).r;
}

// The light scattered more than once that a droplet at p sends back along a
// view ray: x from a sun of illuminance 1, y the share that began in the
// sky; the rest, 1 - y, began on the ground (droplets absorb nothing). The
// grid holds the mean of the arriving light and of light times direction.
vec2 cloudScattered(CloudVolumeBuffer volume, vec3 p, vec3 direction) {
    vec3 uvw = cloudLightUv(volume, p);
    float mean = mix(kDropletMean, kIceMean, cloudIce(p.y));
    vec4 basis = vec4(1.0, 3.0 * mean * direction);
    float sun = dot(textureLod(textures3D[nonuniformEXT(volume.sunScattered)], uvw, 0.0), basis);
    float sky = dot(textureLod(textures3D[nonuniformEXT(volume.skyScattered)], uvw, 0.0), basis);
    return vec2(max(sun, 0.0), clamp(sky, 0.0, 1.0));
}

// How much of the sky's share `sky` (cloudScattered) began in the half of it that the
// sun is in, or sank behind.
float cloudGlow(CloudVolumeBuffer volume, vec3 p, vec3 direction, float sky) {
    float mean = mix(kDropletMean, kIceMean, cloudIce(p.y));
    vec4 glow = textureLod(textures3D[nonuniformEXT(volume.sunDepth + 5u)], cloudLightUv(volume, p), 0.0);
    return clamp(dot(glow, vec4(1.0, 3.0 * mean * direction)), 0.0, sky);
}

// By day both halves light a cloud alike: they are told apart from this height of the
// sun down (its sine), and the share isn't gathered above it.
const float kGlowFrom = 0.5;

// Toward that half's middle, level.
vec3 cloudGlowSide(vec3 sun) {
    float level = length(sun.xz);
    return level > 1e-3 ? vec3(sun.x, 0.0, sun.z) / level : vec3(1.0, 0.0, 0.0);
}

// Extinction (1/m) now, as coarse as the light grid: one fetch, where many ask.
float cloudAir(CloudVolumeBuffer volume, vec3 p) {
    return p.y < volume.bottom || p.y > volume.top
               ? 0.0
               : textureLod(textures3D[nonuniformEXT(volume.air)], cloudLightUv(volume, p), 0.0).r;
}

// How far (m) from p every ray runs before it can meet cloud as it is now
// (cloud_room.comp); 0: not known to be clear. For a ray that misses the sky
// altogether, very far.
const float kCloudRoomReach = 20.0; // cells two of the light's wide

float cloudRoom(CloudVolumeBuffer volume, vec3 p, vec3 direction) {
    if (p.y < volume.bottom || p.y > volume.top) {
        float edge = p.y < volume.bottom ? volume.bottom : volume.top;
        float t = abs(direction.y) > 1e-9 ? (edge - p.y) / direction.y : -1.0;
        return t > 0.0 ? t + 0.1 : 1e9;
    }
    ivec3 size = textureSize(textures3D[nonuniformEXT(volume.room)], 0);
    ivec3 at = ivec3(floor(vec3(p.xz / volume.lightCell, (p.y - volume.bottom) / volume.lightCellUp) * 0.5));
    at.xy %= size.xy;
    at.xy += size.xy * ivec2(lessThan(at.xy, ivec2(0)));
    at.z = min(at.z, size.z - 1);
    return texelFetch(textures3D[nonuniformEXT(volume.room)], at, 0).r * kCloudRoomReach * 2.0 * volume.lightCell;
}

// An extinction with cloudThin's share of its water gone.
float cloudThinned(CloudVolumeBuffer volume, float extinction, float thin) {
    float code = max(sqrt(extinction / volume.peak) - thin / (1.0 - kCloudZero), 0.0);
    return code * code * volume.peak;
}

// A world point in the block's frame.
vec3 cloudVolumePoint(vec3 world) {
    vec2 offset = pc.scene.clouds.grown.layers[grownLayer].offset;
    return vec3(world.x - offset.x, world.y - pc.scene.clouds.ground, world.z - offset.y);
}

// CLOUDS_GROWN: a program for these alone, without the noise clouds' code, two
// thirds of the march's.
bool cloudsAreGrown() {
#ifdef CLOUDS_GROWN
    return true;
#else
    return pc.scene.clouds.grownLayers > 0u;
#endif
}

// What a layer keeps from a world point in or under it: x the optical depth to the
// sun, y the share of the light from the whole sky.
vec2 cloudLayerShade(int layer, vec3 world) {
    int wasLayer = grownLayer;
    int wasSky = grownSky;
    grownLayer = layer;
    CloudLayer l = pc.scene.clouds.grown.layers[layer];
    vec2 shade = vec2(0.0);
    if (l.levels > 0u && world.y <= l.top) { // 0: a sky all clear, with none of its own
        vec3 p = cloudVolumePoint(world);
        // From under the horizon it lights the layer about level.
        vec3 sun = normalize(vec3(pc.scene.sunDirection.x, max(pc.scene.sunDirection.y, 0.02), pc.scene.sunDirection.z));
        // The clouds on the way are those of the tile it passes halfway up.
        float half_ = 0.5 * (l.bottom + l.top);
        CloudTiles tiles = cloudTiles(p + sun * (max(half_ - world.y, 0.0) / max(sun.y, 0.02)));
        for (int i = 0; i < 3; ++i) {
            grownSky = tiles.sky[i];
            if (grownSky < 0 || tiles.share[i] <= 0.0) {
                continue;
            }
            CloudVolumeBuffer volume = cloudSkyVolume();
            // Where the ray to the sun enters the sky's grid.
            vec3 q = p + sun * (max(volume.bottom - p.y, 0.0) / max(sun.y, 0.02));
            if (q.y <= volume.top) {
                shade.x += tiles.share[i] * tiles.edge[i] * cloudSunDepth(volume, q + vec3(tiles.shift[i].x, 0.0, tiles.shift[i].y));
            }
            shade.y += tiles.share[i] * tiles.edge[i] * pc.scene.clouds.grown.skies[grownSky].shade;
        }
    }
    grownLayer = wasLayer;
    grownSky = wasSky;
    return shade;
}

// Optical depth from a world point to the sun through a layer, from below it too.
float cloudLayerSunDepth(int layer, vec3 world) {
    return cloudLayerShade(layer, world).x;
}

#endif
