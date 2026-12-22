// The cloud march shared by the view march (clouds_march.comp) and the sky
// capture (sky_capture.comp): the layer's span along a ray from the camera
// and the lit march through it. Rays are straight in the displayed (curved)
// frame: the layer is a spherical shell around the planet center below the
// camera, matching the curvature warp. Include after common.glsl,
// atmosphere.glsl, weather.glsl and clouds.glsl.
#ifndef CLOUDS_MARCH_GLSL
#define CLOUDS_MARCH_GLSL

// Single-scattering albedo.
const float kAlbedo = 0.99;
// Dual-lobe Henyey-Greenstein: forward, backward, backward weight.
const vec3 kPhase = vec3(0.8, -0.3, 0.3);
// Wrenninge multiple-scattering octaves: per octave, extinction x a,
// contribution x b, eccentricity x c.
const int kOctaves = 4;
const vec3 kOctaveScale = vec3(0.5, 0.5, 0.5);
// Diffuse multiple scattering: light diffuses through a thick cloud with
// an algebraic, not exponential, falloff (two-stream: transmittance
// 1 / (1 + 0.75 (1 - g) tau)), so it dominates the octaves deep inside;
// isotropic, scaled by x, added everywhere (at the lit surface too).
const vec2 kDiffuse = vec2(0.8, 0.75 * (1.0 - 0.6));
// Ambient at the far side of the layer relative to the near side: the sky
// at the bottom, the ground bounce at the top; under full coverage the
// bases see other clouds, not the sky (x clear, y overcast).
const vec2 kAmbientBottom = vec2(0.35, 0.05);
// Ambient occlusion: one density tap kAmbientProbe (m) above the sample,
// its optical depth over the probe scaled by kAmbientOcclusion.
const float kAmbientProbe = 100.0;
const float kAmbientOcclusion = 0.5;
// Light inside clouds (Effects::cloudBaseLight; the view march and the sky
// capture set it, so the ground's ambient follows the clouds seen): x divides the diffuse term's falloff by 1 + x (a
// more forward effective phase, so more light diffuses down to the bases),
// scales its weight by 1 + x (1 - exp(-optical depth)), so lit surfaces
// keep theirs, and raises the clear-sky ambient at the base by
// kBaseLightAmbient x x (Unreal: 0.5 at the base).
float cloudBaseLight = 0.0;
// The sun's in-scatter near the base (Schneider, Nubis 2017: the vertical
// in-scatter probability): few paths reach the underside from above, so
// with cloudFlatBase it ramps 0.1 -> 1 over 7-14 % of the layer's height
// (exponent 0.8) and bases read grey under bright tops.
float cloudBaseInScatter(float h) {
    float ramp = pow(clamp((h - 0.07) / 0.07, 0.0, 1.0) * 0.9 + 0.1, 0.8);
    return mix(1.0, ramp, cloudFlatBase);
}
const float kBaseLightAmbient = 0.15;
// Forward diffuse light (Effects::cloudForwardDiffuse, 0..1; the view march
// and the sky capture set it): light diffusing through a cloud keeps a
// forward bias until it has scattered many times, so the diffuse term's
// phase blends from isotropic toward HG(g) with g = kForwardDiffuse.x x
// exp(-sun optical depth / kForwardDiffuse.y). Seen toward the sun, the
// thin edge then grades into the body instead of a bright rim on a flat
// grey slab; seen away from it, the thin parts take a little less.
float cloudForwardDiffuse = 0.0;
const vec2 kForwardDiffuse = vec2(0.7, 30.0);
// The view march's texel footprint per meter of distance (rad; 0 = off,
// Effects::cloudFootprint): cloudDetailLod follows it per sample.
float cloudTexelAngle = 0.0;
const float kMaxDistance = 300000.0;
const float kOpaque = 0.01;
// Sun march: steps doubling from kLightStep (6 steps cover 1.26 km).
const int kLightSteps = 6;
const float kLightStep = 20.0;
// The longer sun march (Effects::cloudSunMarch; the view march and the sky
// capture set it): the march leaves the layer at the tallest top the
// weather cells allow (grownLayer), not the layer constants' top, and takes
// kLightStepsLong steps (5.1 km) before it hands over to the shadow map.
// Under a cloud the short march never left the layer and always ended in
// the map, whose front depth jumps at the edge of every lobe above (29 m
// texels): those jumps drew the lobes' outlines on the undersides as
// embossed contour lines and rings.
bool cloudSunMarch = false;
const int kLightStepsLong = 8;
// The first sun steps erode with the detail noise (crisp self-shadow at
// the surface); the longer ones use the coarse density.
const int kLightFineSteps = 2;
// Behind this much cloud (transmittance), samples add little: their sun
// march is all coarse and they skip the ambient probe.
const float kCheapLighting = 0.25;

// Roots (near, far) of a ray from the camera (altitude h, direction with
// vertical component dy) against the sphere at altitude a, in m. Written to
// avoid the cancellation of |o|^2 - r^2 at planet scale (stable quadratic).
vec2 shellIntersect(float radius, float h, float dy, float a) {
    float b = (radius + h) * dy;
    float c = (h - a) * (2.0 * radius + h + a);
    float disc = b * b - c;
    if (disc < 0.0) {
        return vec2(-1.0);
    }
    float q = -b - (b >= 0.0 ? 1.0 : -1.0) * sqrt(disc);
    if (q == 0.0) {
        return vec2(0.0);
    }
    float t0 = q;
    float t1 = c / q;
    return vec2(min(t0, t1), max(t0, t1));
}

// World xz (flat, for the weather and noise) and altitude on the sphere of a
// point at `rel` from the camera.
vec3 cloudPoint(vec3 rel, float radius) {
    vec3 p = pc.scene.cameraPosition;
    float altitude = length(vec3(rel.x, radius + p.y + rel.y, rel.z)) - radius;
    return vec3(p.x + rel.x, altitude, p.z + rel.z);
}

float dualLobePhase(float cosTheta, float eccentricity) {
    return mix(henyeyGreensteinPhase(kPhase.x * eccentricity, -cosTheta),
               henyeyGreensteinPhase(kPhase.y * eccentricity, -cosTheta), kPhase.z);
}

// Transmittance between atmosphere-space points a and b on one ray
// (Bruneton 2017: a ratio of transmittances to the atmosphere's edge, taken
// upward so neither ray hits the ground).
float transmittanceBetween(vec3 a, vec3 b, vec3 direction) {
    float lb = length(b);
    vec3 ta;
    vec3 tb;
    if (dot(direction, b / lb) >= 0.0) {
        float la = length(a);
        ta = transmittanceToSun(la, dot(direction, a / la));
        tb = transmittanceToSun(lb, dot(direction, b / lb));
        return clamp(dot(ta, vec3(1.0 / 3.0)) / max(dot(tb, vec3(1.0 / 3.0)), 1e-6), 0.0, 1.0);
    }
    float la = length(a);
    ta = transmittanceToSun(la, dot(-direction, a / la));
    tb = transmittanceToSun(lb, dot(-direction, b / lb));
    return clamp(dot(tb, vec3(1.0 / 3.0)) / max(dot(ta, vec3(1.0 / 3.0)), 1e-6), 0.0, 1.0);
}

// The camera in atmosphere space (km, planet center at the origin, camera
// above it), as the haze lookups use it.
vec3 cloudCameraKm() {
    return vec3(0.0, pc.scene.atmosphere.bottomRadius +
                         max(pc.scene.cameraPosition.y * 0.001, kPlanetRadiusOffset), 0.0);
}

// Where the ray from the camera runs through the layer's envelope over all
// cloud types (cloudDensity is zero outside each sample's own layer), in m,
// ending at the ground; y <= x: it misses the layer.
vec2 cloudLayerSpan(vec3 direction) {
    Clouds c = pc.scene.clouds;
    float bottom = min(c.stratusBottom, c.cumulusBottom);
    float top = max(c.stratusTop, c.cumulusTop);
    if (cloudsAreGrown()) {
        bottom = c.grown.layers[grownLayer].bottom;
        top = c.grown.layers[grownLayer].top;
    }
    float radius = pc.scene.atmosphere.bottomRadius * 1000.0;
    float h = pc.scene.cameraPosition.y;
    vec2 inner = shellIntersect(radius, h, direction.y, bottom);
    vec2 outer = shellIntersect(radius, h, direction.y, top);
    float tStart = 0.0;
    float tEnd = -1.0;
    if (h < bottom) {
        tStart = inner.y;
        tEnd = outer.y;
    } else if (h <= top) {
        tEnd = inner.x > 0.0 ? inner.x : outer.y;
    } else if (outer.y > 0.0) {
        tStart = max(outer.x, 0.0);
        tEnd = inner.x > 0.0 ? inner.x : outer.y;
    }
    if (cloudsAreGrown() && h >= bottom && outer.y > 0.0) {
        // A ray that dips under the layer over the horizon comes back into it;
        // the march jumps the clear air between.
        tEnd = outer.y;
    }
    vec2 ground = shellIntersect(radius, h, direction.y, 0.0);
    if (ground.x > 0.0) {
        tEnd = min(tEnd, ground.x);
    }
    return vec2(tStart, tEnd);
}

// The layers a ray meets, nearest first, and how far along it each is.
int cloudLayersAlong(vec3 direction, out int order[kMaxCloudLayers], out vec2 spans[kMaxCloudLayers]) {
    int layers = int(max(pc.scene.clouds.grownLayers, 1u));
    int count = 0;
    for (int l = 0; l < layers; ++l) {
        grownLayer = l;
        vec2 span = cloudLayerSpan(direction);
        if (span.y <= span.x && cloudsAreGrown()) {
            continue;
        }
        int at = count++;
        for (; at > 0 && spans[at - 1].x > span.x; --at) {
            spans[at] = spans[at - 1];
            order[at] = order[at - 1];
        }
        spans[at] = span;
        order[at] = l;
    }
    return count;
}

struct CloudMarch {
    // In-scattered luminance (sun illuminance 1), no haze.
    vec3 luminance;
    float transmittance;
    // Transmittance-weighted mean cloud distance (m); 0 = no cloud.
    float distance;
    // The same of the light it sends: farther where bright cloud shows through a
    // veil, whose haze it must not get.
    float lightDistance;
};

// Samples in cloud after which a ray's steps are twice as long.
const float kCloudManySteps = 48.0;
const float kIceStride = 0.4;

// Times the sky's light in grown clouds (CloudSettings::skylight).
float cloudSkylight = 1.0;

// The march through grown clouds: empty air is jumped, steps are half a cell
// of the level that fits the ray's width (cloudTexelAngle), and the light is
// the sun's through the cloud, sharp nearby, plus the grid's.
CloudMarch marchVolume(vec3 direction, float tStart, float tEnd, float jitter, int maxSteps, vec3 ambient) {
    CloudMarch result = CloudMarch(vec3(0.0), 1.0, 0.0, 0.0);
    Clouds c = pc.scene.clouds;
    CloudLayer layer = c.grown.layers[grownLayer];
    float radius = pc.scene.atmosphere.bottomRadius * 1000.0;
    float h = pc.scene.cameraPosition.y;
    vec3 sun = pc.scene.sunDirection;
    vec2 waterPhases = dropletPhases(dot(sun, direction));
    vec2 frozenPhases = icePhases(dot(sun, direction));
    SkyIrradianceBuffer skyLight = pc.scene.skyIrradiance;
    float bottomKm = pc.scene.atmosphere.bottomRadius;
    vec3 groundSun = transmittanceToSun(bottomKm + kPlanetRadiusOffset, sun.y) * max(sun.y, 0.0);
    // The half of the sky the sun is in, and the other: they differ most when it is low,
    // and only then are they told apart.
    float apart = 1.0 - smoothstep(0.35, kGlowFrom, sun.y);
    vec3 skyMean = 0.5 * (skyLight.skyGlow.rgb + skyLight.skyDark.rgb);
    vec3 sky = cloudSkylight * mix(skyMean, skyLight.skyDark.rgb, apart);
    vec3 glowing = cloudSkylight * apart * (skyLight.skyGlow.rgb - skyLight.skyDark.rgb);
    vec3 ground = pc.scene.atmosphere.groundAlbedo * (groundSun * (1.0 - c.groundCoverage) + ambient) / kPi;
    float lastLevel = float(layer.levels) - 1.0;
    // Not the step's jitter: the two would go together.
    float pickLevel = fract(jitter * 7.0 + 0.37);
    // The first steps toward the sun, each twice the last, to where the light
    // grid sees well enough.
    float nearCell = layer.cellUp * 0.5;
    float nearReach = 0.9 * 1.75 * layer.lightCellUp;
    int nearSteps = clamp(int(ceil(log2(1.75 * layer.lightCellUp / nearCell + 1.0))), 2, 5);
    // Where cloud is so thin that a stretch hardly dims light, steps that long do.
    float thin = 0.2 / layer.peak;
    if (thin > layer.cellUp) {
        nearSteps = 0;
    }

    cloudKnownNear = true;
    float stray = kCloudEddyMost * kCloudEddyReach * kCloudEddyTile * layer.cell;

    float depthSum = 0.0;
    float weightSum = 0.0;
    vec2 lightSum = vec2(0.0); // light times distance, light
    float t = tStart;
    // The light that comes in from above changes over tens of meters, not each step.
    float litAt = -1e9;
    vec3 sunLight = vec3(0.0);
    vec3 above = vec3(0.0);
    float skyLeft = 1.0; // of the sky's light, under higher layers
    CloudTiles tiles;
    float tilesAt = 0.0; // where along the ray they were found
    float sameTiles = -1.0; // and up to where they hold
    int inCloud = 0;
    for (int i = 0; i < maxSteps && t < tEnd; ++i) {
        float wide = log2(max(t * cloudTexelAngle / layer.cell, 1.0));
        int level = int(min(floor(wide + pickLevel), lastLevel));
        float cellUp = layer.cellUp * float(1 << level);
        // Half a cell nearby, two far off, but no finer than what a texel spans: most
        // of the time goes by how many steps a ray takes in cloud, and these leave
        // the picture as steps of half a cell do.
        float texel = min(t * cloudTexelAngle, 2.0 * cellUp);
        float stride = 0.5 * cellUp * c.stride * (1.0 + min(t / 1500.0, 3.0));
        // Ice is thin and soft along a ray.
        stride *= 1.0 + kIceStride * cloudIce(layer.bottom);
        // A ray that took many has its mean: the next may lie farther apart.
        stride *= 1.0 + float(inCloud) / kCloudManySteps;
        float dt = min(max(max(stride, texel), min(thin, cellUp)), tEnd - t);
        float sampleT = t + jitter * dt;
        vec3 rel = direction * sampleT;
        vec3 up = normalize(vec3(rel.x, radius + h + rel.y, rel.z));
        vec3 local = vec3(direction.x, dot(direction, up), direction.z);
        vec3 world = cloudPoint(rel, radius);
        vec3 at = cloudVolumePoint(world);
        if (sampleT > sameTiles) {
            tiles = cloudTiles(at);
            tilesAt = sampleT;
            // Where only one has a say, until another does.
            sameTiles = max(tiles.share[0], max(tiles.share[1], tiles.share[2])) < 1.0
                            ? -1.0
                            : sampleT + min(tiles.alone, max(tiles.starts[0], 0.0) + max(tiles.starts[1], 0.0) +
                                                             max(tiles.starts[2], 0.0) -
                                                             max(tiles.starts[0], max(tiles.starts[1], tiles.starts[2])));
        }
        cloudSmooth = level == 0 && t * cloudTexelAngle < layer.cell;
        // Fading as the smallest of them near a pixel's size.
        cloudEddies = c.eddies * clamp(2.0 - t * cloudTexelAngle / layer.cell, 0.0, 1.0);
        cloudFineEddies = clamp(2.0 - kCloudFineEddies * t * cloudTexelAngle / layer.cell, 0.0, 1.0);
        // Deep in a cloud they no longer show, the finest first.
        cloudFineEddies *= smoothstep(0.05, 0.3, result.transmittance);
        cloudEddies *= smoothstep(0.0, 0.1, result.transmittance);
        float gap = max(tilesAt + tiles.alone - sampleT, 2.0 * cellUp);
        bool clear = true;
        float sigma = 0.0;
        float most = -1.0;
        vec3 p = at; // in the tile that has most cloud here: its light counts
        int densest = 0;
        vec4 heldWind = vec4(0.0); // cloudLastWind there, and cloudHeld
        vec3 held[2] = vec3[2](vec3(0.0), vec3(0.0));
        for (int k = 0; k < 3; ++k) {
            grownSky = tiles.sky[k];
            if (grownSky < 0) {
                continue;
            }
            CloudVolumeBuffer volume = cloudSkyVolume();
            vec3 q = at + vec3(tiles.shift[k].x, 0.0, tiles.shift[k].y);
            if (tiles.share[k] <= 0.0) {
                gap = min(gap, max(tilesAt + tiles.starts[k] - sampleT, 2.0 * cellUp));
                continue;
            }
            // Eddies carry cloud this much farther than the grid has it.
            float room = cloudRoom(volume, q, local) - stray * cloudEddies;
            if (room > 2.0 * cellUp) {
                gap = min(gap, room);
                continue;
            }
            if (level >= int(volume.lightLevel)) {
                // The light grid holds the clouds as they are now, as fine as this
                // level: one fetch, where two moments and the wind take eight.
                clear = false;
                float own = cloudThinned(volume, cloudAir(volume, q), cloudTileThin(tiles, k));
                sigma += own;
                if (own > most) {
                    most = own;
                    p = q;
                    densest = grownSky;
                }
                continue;
            }
            CloudSpot spot = cloudSpot(volume, q, level);
            if (cloudSpotClear(spot)) {
                gap = min(gap, cloudSpotGap(volume, spot, local, level));
                continue;
            }
            clear = false;
            cloudThin = cloudTileThin(tiles, k);
            float own = cloudSpotExtinction(volume, spot);
            cloudThin = 0.0;
            sigma += own;
            if (own > most) {
                most = own;
                p = q;
                densest = grownSky;
                heldWind = cloudLastWind;
                held = cloudHeld;
            }
        }
        cloudSmooth = false;
        if (clear) {
            // The planet's curve bends the ray in the block's frame: no
            // jump so long that it could miss a brick.
            t = sampleT + clamp(gap, 0.5 * layer.cellUp, 12000.0);
            continue;
        }
        if (sigma <= 1e-6) {
            t += 2.0 * dt; // in a brick, but dry
            continue;
        }
        ++inCloud;
        grownSky = densest;
        CloudVolumeBuffer volume = cloudSkyVolume();
        if (abs(sampleT - litAt) > 25.0 + 0.01 * sampleT) {
            litAt = sampleT;
            float sampleRadius = bottomKm + max(world.y * 0.001, kPlanetRadiusOffset);
            // The sun sinks behind the planet's edge as wide as it is.
            float edge = -sqrt(max(1.0 - bottomKm * bottomKm / (sampleRadius * sampleRadius), 0.0));
            float sunUp = dot(sun, up);
            sunLight = transmittanceToSun(sampleRadius, max(sunUp, edge + 1e-4)) *
                       smoothstep(-pc.scene.sunAngularRadius, pc.scene.sunAngularRadius, sunUp - edge);
            // Under higher layers: sunlight that came through still pointing its way,
            // and the rest of what came through from everywhere above, with what
            // they leave of the sky's.
            above = sky;
            skyLeft = 1.0;
            for (int l = grownLayer + 1; l < int(c.grownLayers); ++l) {
                vec2 shade = cloudLayerShade(l, world);
                float straight = exp(-kDropletWide.z * shade.x);
                float spread = max(1.0 / (1.0 + 0.1 * shade.x) - straight, 0.0);
                above = above * (1.0 - shade.y) + sunLight * (max(dot(sun, up), 0.0) * spread / kPi);
                skyLeft *= 1.0 - shade.y;
                sunLight *= straight;
            }
        }
        {
            // Finer steps toward the sun, each twice the last, then the grid. The
            // first spans about a texel.
            float reach = 0.0;
            float ds = max(nearCell, 0.7 * texel);
            float toSun = 0.0;
            cloudLastWind = heldWind;
            cloudHeld = held;
            cloudHoldWind = true;
            bool lit = sunLight.r > 0.0;
            int steps = !lit || level >= int(volume.lightLevel) ? 0
                        : result.transmittance > 0.1            ? nearSteps
                                                                : min(nearSteps, 1);
            for (int j = 0; j < steps && (j == 0 || reach < nearReach); ++j) {
                toSun += cloudVolumeExtinction(volume, p + sun * (reach + 0.5 * ds), level) * ds;
                reach += ds;
                ds *= 2.0;
            }
            cloudHoldWind = false;
            toSun += cloudSunDepth(volume, p + sun * reach);
            vec2 scattered = cloudScattered(volume, p, direction);
            vec3 fromSky = above * scattered.y;
            if (apart > 0.0) {
                fromSky += glowing * (skyLeft * cloudGlow(volume, p, direction, scattered.y));
            }
            vec2 phases = mix(waterPhases, frozenPhases, cloudIce(p.y));
            vec3 source = sunLight * (cloudSunlight(phases, toSun) + scattered.x) +
                          fromSky + ground * (1.0 - scattered.y);
            float passed = exp(-sigma * dt);
            float opacity = result.transmittance * (1.0 - passed);
            result.luminance += source * opacity;
            depthSum += sampleT * opacity;
            lightSum += vec2(sampleT, 1.0) * (source.g * opacity);
            weightSum += opacity;
            result.transmittance *= passed;
            if (result.transmittance < kOpaque) {
                result.luminance /= 1.0 - result.transmittance;
                result.transmittance = 0.0;
                break;
            }
        }
        t += dt;
    }
    cloudEddies = 0.0;
    cloudKnownNear = false;
    if (weightSum > 0.0) {
        result.distance = depthSum / weightSum;
        result.lightDistance = lightSum.y > 0.0 ? lightSum.x / lightSum.y : result.distance;
    }
    return result;
}

// Marches [tStart, tEnd] along the ray. Steps grow with distance
// (stepGrowth x t, at least minStep), widened only where the steps left
// couldn't reach the segment's end; at most maxSteps, stops when opaque.
// Each sample sits at the same jittered fraction of its own step.
// ambient: the sky irradiance lighting the layer's top.
CloudMarch marchClouds(vec3 direction, float tStart, float tEnd, float jitter, float minStep,
                       float stepGrowth, int maxSteps, vec3 ambient) {
    if (cloudsAreGrown()) {
        return marchVolume(direction, tStart, tEnd, jitter, maxSteps, ambient);
    }
    CloudMarch result = CloudMarch(vec3(0.0), 1.0, 0.0, 0.0);
    Clouds c = pc.scene.clouds;
    float top = max(c.stratusTop, c.cumulusTop);
    int lightSteps = kLightSteps;
    if (cloudSunMarch) {
        top = max(c.stratusTop, cloudLayer(1.0, 1.0).y);
        lightSteps = kLightStepsLong;
    }
    float radius = pc.scene.atmosphere.bottomRadius * 1000.0;
    float h = pc.scene.cameraPosition.y;
    vec3 sun = pc.scene.sunDirection;
    float cosTheta = dot(sun, direction);
    float phases[kOctaves];
    float eccentricity = 1.0;
    for (int k = 0; k < kOctaves; ++k) {
        phases[k] = dualLobePhase(cosTheta, eccentricity);
        eccentricity *= kOctaveScale.z;
    }
    float bottomKm = pc.scene.atmosphere.bottomRadius;
    // Ground bounce: the ground (the atmosphere's albedo, Lambertian) lit
    // by the sun through the local coverage's gaps and by the sky.
    vec3 groundSun = transmittanceToSun(bottomKm + kPlanetRadiusOffset, sun.y) * max(sun.y, 0.0);
    vec3 ground = pc.scene.atmosphere.groundAlbedo * (groundSun * (1.0 - c.groundCoverage) + ambient);
    // Isotropic in-scattering of a uniform hemisphere of irradiance E: E / 2 pi.
    ambient /= 2.0 * kPi;
    float ambientBottom = mix(kAmbientBottom.x + kBaseLightAmbient * cloudBaseLight, kAmbientBottom.y,
                              c.groundCoverage);
    float diffuseFalloff = kDiffuse.y / (1.0 + cloudBaseLight);
    ground /= 2.0 * kPi;

    float depthSum = 0.0;
    float weightSum = 0.0;
    float t = tStart;
    for (int i = 0; i < maxSteps && t < tEnd; ++i) {
        float dt = min(max(max(minStep, t * stepGrowth), (tEnd - t) / float(maxSteps - i)),
                       tEnd - t);
        float sampleT = t + jitter * dt;
        vec3 rel = direction * sampleT;
        vec3 world = cloudPoint(rel, radius);
        float lod = max(0.0, log2(dt / 100.0));
        // The sun march below inherits this sample's mip floor: its fine
        // steps are short, so the view texel's footprint fits them too.
        if (cloudTexelAngle > 0.0) {
            float texels = float(textureSize(textures3D[c.detailNoise], 0).x);
            cloudDetailLod = max(0.0, log2(sampleT * cloudTexelAngle * texels / c.detailNoisePeriod));
        }
        float heightFraction;
        float density = cloudDensity(world, lod, true, heightFraction);
        if (density > 0.0) {
            // Sun color from the atmosphere at the sample, zero in the
            // planet's shadow.
            vec3 up = normalize(vec3(rel.x, radius + h + rel.y, rel.z));
            float sampleRadius = bottomKm + max(world.y * 0.001, kPlanetRadiusOffset);
            vec3 sunLight = transmittanceToSun(sampleRadius, dot(sun, up));
            if (raySphereIntersectNearest(up * sampleRadius, sun, bottomKm) >= 0.0) {
                sunLight = vec3(0.0);
            }

            // Sun: optical depth toward it through the layer (none to
            // march without sun; stops once above the layer), and from
            // where the short march ends to the sun, the shadow map's,
            // blended into the fallback's mean where the map fades (far
            // away, low sun).
            float opticalDepth = 0.0;
            if (any(greaterThan(sunLight, vec3(0.0)))) {
                float s = 0.0;
                float ds = kLightStep;
                bool exited = false;
                for (int j = 0; j < lightSteps; ++j) {
                    vec3 q = cloudPoint(rel + sun * (s + 0.5 * ds), radius);
                    if (q.y > top) {
                        exited = true;
                        break;
                    }
                    float lightLod = lod + float(j) * 0.5;
                    bool fine = j < kLightFineSteps && result.transmittance > kCheapLighting;
                    opticalDepth += (fine ? cloudDensity(q, lightLod)
                                          : cloudDensityCoarse(q, lightLod)) * ds;
                    s += ds;
                    ds *= 2.0;
                }
                opticalDepth *= kCloudExtinction;
                if (!exited) {
                    opticalDepth -= log(max(cloudShadow(cloudPoint(rel + sun * s, radius), true), 1e-6));
                }
            }

            // The cloud above shades crevices between billows and the
            // undersides, which the height gradient alone leaves smooth.
            float ambientVisibility = 1.0;
            if (result.transmittance > kCheapLighting) {
                float above = cloudDensityCoarse(cloudPoint(rel + up * kAmbientProbe, radius), lod);
                ambientVisibility = exp(-above * kCloudExtinction * kAmbientProbe * kAmbientOcclusion);
            }

            float scattered = 0.0;
            float a = 1.0;
            float b = 1.0;
            for (int k = 0; k < kOctaves; ++k) {
                scattered += b * exp(-opticalDepth * a) * phases[k];
                a *= kOctaveScale.x;
                b *= kOctaveScale.y;
            }
            float diffuseWeight = kDiffuse.x * (1.0 + cloudBaseLight * (1.0 - exp(-opticalDepth)));
            float diffusePhase = 1.0 / (4.0 * kPi);
            if (cloudForwardDiffuse > 0.0) {
                float g = kForwardDiffuse.x * exp(-opticalDepth / kForwardDiffuse.y);
                diffusePhase = mix(diffusePhase, henyeyGreensteinPhase(g, -cosTheta), cloudForwardDiffuse);
            }
            scattered += diffuseWeight * diffusePhase / (1.0 + diffuseFalloff * opticalDepth);

            vec3 source = kAlbedo * (sunLight * scattered * cloudBaseInScatter(heightFraction) +
                                    ambient * mix(ambientBottom, 1.0, heightFraction) * ambientVisibility +
                                    ground * mix(1.0, kAmbientBottom.x, heightFraction));
            // Energy-conserving integration over the step (Hillaire 2016).
            float sigma = density * kCloudExtinction;
            float stepTransmittance = exp(-sigma * dt);
            float opacity = result.transmittance * (1.0 - stepTransmittance);
            result.luminance += source * opacity;
            depthSum += sampleT * opacity;
            weightSum += opacity;
            result.transmittance *= stepTransmittance;
            if (result.transmittance < kOpaque) {
                // Opaque from here on: the residue would still let the
                // sun disk (~1e5 times the sky) through a thick cloud.
                result.transmittance = 0.0;
                break;
            }
        }
        t += dt;
    }
    if (weightSum > 0.0) {
        result.distance = depthSum / weightSum;
    }
    return result;
}

// Cirrus: a thin sheet of ice crystals at kCirrusAltitude, a 2D layer (no
// volume, no shadow): fibrous streaks stretched along the wind and bent by
// a slow warp, in patches over part of the sky, from gradient noise. Its
// amount follows the local coverage (none in clear weather). The streaks
// turn with the wind direction, so their noise doesn't tile with the wind
// offset's period: the pattern jumps once per 262 km of wind travel.
const float kCirrusAltitude = 9000.0;
// Noise scales (m): streaks along and across the wind, the warp, patches.
const vec4 kCirrusScale = vec4(16384.0, 1024.0, 16384.0, 32768.0);
const float kCirrusOpacity = 0.6;
// Ice crystals scatter strongly forward.
const float kCirrusPhase = 0.75;
// Breakup (Effects::cloudCirrusBreakup, 0..1): the across-wind warp at
// kCirrusScale.z grows by up to kCirrusTurnWarp (m), so streaks turn by up
// to about half a radian across a patch (a warp, not a rotation: a rotation
// about the origin would stretch with the distance from it), a second warp
// kCirrusFineWarp (m) at kCirrusScale.y x 4 bends each streak, and a fibre
// noise kCirrusFibre (m along, across) cuts the streaks into lengths that
// fade at their ends.
float cloudCirrusBreakup = 0.0;
// Veil (Effects::cloudCirrusVeil, 0..1): the streaks widen across the wind
// (up to 3x), their edges soften and they bend more, and the sheet is up
// to half as opaque: a faint soft veil instead of ruled lines.
float cloudCirrusVeil = 0.0;
const float kCirrusTurnWarp = 5000.0;
const float kCirrusFineWarp = 700.0;
const vec2 kCirrusFibre = vec2(3072.0, 768.0);

// The cirrus sheet along a ray from the camera: in-scattered luminance (sun
// illuminance 1), transmittance and distance (m; 0 = none).
CloudMarch cirrusLayer(vec3 direction, vec3 ambient) {
    CloudMarch result = CloudMarch(vec3(0.0), 1.0, 0.0, 0.0);
    float h = pc.scene.cameraPosition.y;
    if (h >= kCirrusAltitude) {
        return result;
    }
    float radius = pc.scene.atmosphere.bottomRadius * 1000.0;
    float t = shellIntersect(radius, h, direction.y, kCirrusAltitude).y;
    if (t <= 0.0 || t > kMaxDistance) {
        return result;
    }
    vec3 world = cloudPoint(direction * t, radius);
    WeatherSample local = weatherAt(pc.scene, vec3(world.x, 0.0, world.z));
    float amount = smoothstep(0.05, 0.6, local.coverage);
    if (amount <= 0.0) {
        return result;
    }
    Clouds c = pc.scene.clouds;
    vec2 wind = normalize(pc.scene.wind.direction + vec2(1e-6, 0.0));
    vec2 p = world.xz - c.windOffset * 2.0;
    ivec3 period = ivec3(1 << 12);
    float b = cloudCirrusBreakup;
    float veil = cloudCirrusVeil;
    vec2 r = vec2(dot(p, wind), dot(p, vec2(-wind.y, wind.x)));
    r.y += (3000.0 + b * kCirrusTurnWarp) * (gradientNoise(vec3(p / kCirrusScale.z, 0.5), period) - 0.5);
    if (b > 0.0) {
        r.y += b * kCirrusFineWarp * (gradientNoise(vec3(p / (kCirrusScale.y * 4.0), 4.5), period) - 0.5) * 2.0;
    }
    if (veil > 0.0) {
        r.y += veil * 2.0 * kCirrusFineWarp * (gradientNoise(vec3(p / (kCirrusScale.y * 8.0), 6.5), period) - 0.5) * 2.0;
    }
    vec2 scale = kCirrusScale.xy * vec2(1.0, 1.0 + 2.0 * veil);
    float streaks = gradientOctaves(vec3(r / scale, 1.5), period, 3);
    float patches = gradientOctaves(vec3(p / kCirrusScale.w, 2.5), period, 2);
    float density = smoothstep(mix(0.5, 0.4, veil), mix(0.72, 0.9, veil), streaks) *
                    smoothstep(0.45, 0.6, patches) * amount * (1.0 - 0.5 * veil);
    if (b > 0.0 && density > 0.0) {
        float fibres = gradientOctaves(vec3(r / kCirrusFibre, 5.5), period, 2);
        density *= mix(1.0, smoothstep(0.4, 0.65, fibres), b);
    }
    if (density <= 0.0) {
        return result;
    }
    // Slant path through the thin sheet: more opaque toward the horizon.
    float slant = min(1.0 / max(abs(direction.y), 0.05), 6.0);
    float opacity = 1.0 - exp(-kCirrusOpacity * density * slant);
    vec3 sun = pc.scene.sunDirection;
    vec3 up = normalize(vec3(direction.x * t, radius + h + direction.y * t, direction.z * t));
    vec3 sunLight = transmittanceToSun(pc.scene.atmosphere.bottomRadius + kCirrusAltitude * 0.001,
                                       dot(sun, up));
    float phase = mix(henyeyGreensteinPhase(kCirrusPhase, -dot(sun, direction)), 1.0 / (4.0 * kPi), 0.3);
    result.luminance = kAlbedo * (sunLight * phase + ambient / (2.0 * kPi)) * opacity;
    result.transmittance = 1.0 - opacity;
    result.distance = t;
    return result;
}

// The cirrus sheet behind a march of the low layer.
CloudMarch withCirrus(CloudMarch march, vec3 direction, vec3 ambient) {
    if (cloudsAreGrown()) {
        return march;
    }
    CloudMarch cirrus = cirrusLayer(direction, ambient);
    if (cirrus.distance <= 0.0 || march.transmittance < kOpaque) {
        return march;
    }
    march.luminance += march.transmittance * cirrus.luminance;
    if (march.distance <= 0.0) {
        march.distance = cirrus.distance;
    }
    march.transmittance *= cirrus.transmittance;
    return march;
}

#endif
