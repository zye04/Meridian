// Physically based sky and atmosphere: a GLSL port of Sebastien Hillaire,
// "A Scalable and Production Ready Sky and Atmosphere Rendering Technique"
// (EGSR 2020), following his reference implementation
// github.com/sebh/UnrealEngineSkyAtmosphere (MIT, Copyright 2020 Epic Games).
// Changes from the reference: Y is up instead of Z, and all lookup tables are
// computed with a sun illuminance of 1 and scaled by the real sun at use.
// It works at four wavelengths instead of three (sky/spectrum.h has why): the
// transmittance and multiple-scattering tables hold those, the sky-view and
// aerial perspective tables color.
//
// Distances are in kilometers. The planet center is at the origin of
// "atmosphere space"; world positions convert with atmospherePosition().

#ifndef ATMOSPHERE_GLSL
#define ATMOSPHERE_GLSL

const float kPi = 3.14159265;

// Keeps sample points just above the ground to avoid precision artifacts.
const float kPlanetRadiusOffset = 0.01;

const vec2 kTransmittanceLutSize = vec2(256.0, 64.0);
const float kMultiScatteringLutSize = 32.0;
// At 192 x 108 its rows, some 65 pixels apart on screen, showed as faint bands
// of hue in clear sky. Must match kSkyViewSize in gpu_types.h. The table holds
// two of them, one over the other.
const vec2 kSkyViewLutSize = vec2(384.0, 432.0);
const float kAerialPerspectiveSlices = 32.0;
const float kAerialPerspectiveKmPerSlice = 4.0;

// Linear Rec.709, relative to the sun above the air, from light at 440, 510,
// 570 and 630 nm; the rows sum to 1.
vec3 spectrumToRgb(vec4 s) {
    return max(vec3(dot(s, vec4(0.07866, -0.44771, 0.56907, 0.79998)),
                    dot(s, vec4(-0.09975, 0.56798, 0.58266, -0.05089)),
                    dot(s, vec4(0.88021, 0.28175, -0.15476, -0.00720))), vec3(0.0));
}

// A surface color at the four wavelengths.
vec4 rgbToSpectrum(vec3 c) {
    return vec4(c.b, mix(c.b, c.g, 0.64), mix(c.g, c.r, 0.15), mix(c.g, c.r, 0.62));
}

layout(set = 0, binding = 0) uniform sampler2D transmittanceLut;
layout(set = 0, binding = 1) uniform sampler2D multiScatteringLut;
layout(set = 0, binding = 2) uniform sampler2D skyViewLut;
layout(set = 0, binding = 3) uniform sampler3D aerialPerspectiveLut;

// The air between the camera and a point: the light it adds (sun illuminance
// 1) and what it lets through, by color, `depth` (0-1) of the way into the
// volume's slices.
void aerialPerspective(vec2 uv, float depth, out vec3 luminance, out vec3 transmittance) {
    float edge = 0.5 / kAerialPerspectiveSlices;
    float w = 0.5 * clamp(depth, edge, 1.0 - edge);
    luminance = textureLod(aerialPerspectiveLut, vec3(uv, w), 0.0).rgb;
    transmittance = textureLod(aerialPerspectiveLut, vec3(uv, 0.5 + w), 0.0).rgb;
}

// World units are meters with y = 0 at sea level.
vec3 atmospherePosition(vec3 worldPosition) {
    vec3 p = worldPosition * 0.001;
    p.y = max(p.y, kPlanetRadiusOffset);
    return p + vec3(0.0, pc.scene.atmosphere.bottomRadius, 0.0);
}

float raySphereIntersectNearest(vec3 origin, vec3 direction, float radius) {
    float b = 2.0 * dot(direction, origin);
    float c = dot(origin, origin) - radius * radius;
    float delta = b * b - 4.0 * c;
    if (delta < 0.0) {
        return -1.0;
    }
    float sol0 = (-b - sqrt(delta)) * 0.5;
    float sol1 = (-b + sqrt(delta)) * 0.5;
    if (sol0 < 0.0 && sol1 < 0.0) {
        return -1.0;
    }
    if (sol0 < 0.0) {
        return max(0.0, sol1);
    }
    if (sol1 < 0.0) {
        return max(0.0, sol0);
    }
    return max(0.0, min(sol0, sol1));
}

float fromUnitToSubUvs(float u, float resolution) {
    return (u + 0.5 / resolution) * (resolution / (resolution + 1.0));
}

float fromSubUvsToUnit(float u, float resolution) {
    return (u - 0.5 / resolution) * (resolution / (resolution - 1.0));
}

struct Medium {
    vec4 scattering;
    vec4 extinction;
    vec4 scatteringMie;
    vec4 scatteringRayleigh;
};

Medium sampleMedium(vec3 position) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    float height = length(position) - atmosphere.bottomRadius;

    float densityMie =
        exp(atmosphere.mieDensityExpScale * height) *
            (1.0 - smoothstep(atmosphere.mieLayerLow, atmosphere.mieLayerHigh, height)) +
        atmosphere.mieBackground * exp(atmosphere.mieBackgroundExpScale * height);
    float densityRayleigh = exp(atmosphere.rayleighDensityExpScale * height);
    float densityOzone =
        max(0.0, 1.0 - abs(height - atmosphere.ozonePeak) / atmosphere.ozoneHalfWidth);

    Medium m;
    m.scatteringMie = densityMie * atmosphere.mieScattering;
    m.scatteringRayleigh = densityRayleigh * atmosphere.rayleighScattering;
    m.scattering = m.scatteringMie + m.scatteringRayleigh;
    m.extinction = densityMie * atmosphere.mieExtinction + m.scatteringRayleigh +
                   densityOzone * atmosphere.absorptionExtinction;
    return m;
}

float rayleighPhase(float cosTheta) {
    return 3.0 / (16.0 * kPi) * (1.0 + cosTheta * cosTheta);
}

float henyeyGreensteinPhase(float g, float cosTheta) {
    float numerator = 1.0 - g * g;
    float denominator = 1.0 + g * g + 2.0 * g * cosTheta;
    return numerator / (4.0 * kPi * denominator * sqrt(denominator));
}

// Transmittance LUT parameterization (Bruneton 2017).
vec2 transmittanceLutUv(float viewHeight, float viewZenithCos) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    float top2 = atmosphere.topRadius * atmosphere.topRadius;
    float bottom2 = atmosphere.bottomRadius * atmosphere.bottomRadius;
    float H = sqrt(max(0.0, top2 - bottom2));
    float rho = sqrt(max(0.0, viewHeight * viewHeight - bottom2));

    float discriminant =
        viewHeight * viewHeight * (viewZenithCos * viewZenithCos - 1.0) + top2;
    float d = max(0.0, -viewHeight * viewZenithCos + sqrt(discriminant));
    float dMin = atmosphere.topRadius - viewHeight;
    float dMax = rho + H;
    return vec2((d - dMin) / (dMax - dMin), rho / H);
}

void transmittanceLutParameters(vec2 uv, out float viewHeight,
                                out float viewZenithCos) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    float bottom2 = atmosphere.bottomRadius * atmosphere.bottomRadius;
    float H = sqrt(atmosphere.topRadius * atmosphere.topRadius - bottom2);
    float rho = H * uv.y;
    viewHeight = sqrt(rho * rho + bottom2);

    float dMin = atmosphere.topRadius - viewHeight;
    float dMax = rho + H;
    float d = dMin + uv.x * (dMax - dMin);
    viewZenithCos = d == 0.0 ? 1.0 : (H * H - rho * rho - d * d) / (2.0 * viewHeight * d);
    viewZenithCos = clamp(viewZenithCos, -1.0, 1.0);
}

vec4 transmittanceSpectrum(float height, float sunZenithCos) {
    return textureLod(transmittanceLut, transmittanceLutUv(height, sunZenithCos), 0.0);
}

vec3 transmittanceToSun(float height, float sunZenithCos) {
    return spectrumToRgb(transmittanceSpectrum(height, sunZenithCos));
}

// What arrives of the sun at a place, against what leaves it: dimmed by the air, and sinking behind the
// planet's edge as wide as it is. The table alone ends at that edge: below it, it goes on in deep red.
vec3 sunlightAt(float height, float sunZenithCos) {
    float bottom = pc.scene.atmosphere.bottomRadius;
    float edge = -sqrt(max(1.0 - bottom * bottom / (height * height), 0.0));
    return transmittanceToSun(height, max(sunZenithCos, edge + 1e-4)) *
           smoothstep(-pc.scene.sunAngularRadius, pc.scene.sunAngularRadius, sunZenithCos - edge);
}

vec4 multipleScattering(vec3 position, float sunZenithCos) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    vec2 uv = clamp(vec2(sunZenithCos * 0.5 + 0.5,
                         (length(position) - atmosphere.bottomRadius) /
                             (atmosphere.topRadius - atmosphere.bottomRadius)),
                    0.0, 1.0);
    uv = vec2(fromUnitToSubUvs(uv.x, kMultiScatteringLutSize),
              fromUnitToSubUvs(uv.y, kMultiScatteringLutSize));
    return textureLod(multiScatteringLut, uv, 0.0);
}

// The sky-view LUT is indexed by view zenith (non-linear, packing detail
// near the horizon) and by the view azimuth relative to the sun.
vec2 skyViewLutUv(bool intersectsGround, float viewZenithCos,
                  float lightViewCos, float viewHeight) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    float horizon = sqrt(viewHeight * viewHeight -
                         atmosphere.bottomRadius * atmosphere.bottomRadius);
    float beta = acos(horizon / viewHeight);
    float zenithHorizonAngle = kPi - beta;

    vec2 uv;
    if (!intersectsGround) {
        float coord = acos(viewZenithCos) / zenithHorizonAngle;
        coord = 1.0 - sqrt(1.0 - coord);
        uv.y = coord * 0.5;
    } else {
        float coord = (acos(viewZenithCos) - zenithHorizonAngle) / beta;
        uv.y = sqrt(coord) * 0.5 + 0.5;
    }
    uv.x = sqrt(-lightViewCos * 0.5 + 0.5);
    return vec2(fromUnitToSubUvs(uv.x, kSkyViewLutSize.x),
                fromUnitToSubUvs(uv.y, kSkyViewLutSize.y));
}

void skyViewLutParameters(vec2 uv, float viewHeight, out float viewZenithCos,
                          out float lightViewCos) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    uv = vec2(fromSubUvsToUnit(uv.x, kSkyViewLutSize.x),
              fromSubUvsToUnit(uv.y, kSkyViewLutSize.y));

    float horizon = sqrt(viewHeight * viewHeight -
                         atmosphere.bottomRadius * atmosphere.bottomRadius);
    float beta = acos(horizon / viewHeight);
    float zenithHorizonAngle = kPi - beta;

    if (uv.y < 0.5) {
        float coord = 1.0 - 2.0 * uv.y;
        coord = 1.0 - coord * coord;
        viewZenithCos = cos(zenithHorizonAngle * coord);
    } else {
        float coord = uv.y * 2.0 - 1.0;
        viewZenithCos = cos(zenithHorizonAngle + beta * coord * coord);
    }
    float coord = uv.x * uv.x;
    lightViewCos = -(coord * 2.0 - 1.0);
}

// One light's sky: the table's first half is the main light's, its second the
// other's.
vec3 skyLuminanceOf(vec3 light, float half_, vec3 up, float viewHeight, vec3 direction,
                    bool intersectsGround) {
    // Straight up, any side will do.
    vec3 side = normalize(cross(up, direction) + vec3(1e-7, 0.0, 0.0));
    vec3 forward = normalize(cross(side, up));
    vec2 lightOnPlane = normalize(vec2(dot(light, forward), dot(light, side)) + 1e-6);
    vec2 uv = skyViewLutUv(intersectsGround, dot(direction, up), lightOnPlane.x,
                           viewHeight);
    return textureLod(skyViewLut, vec2(uv.x, (uv.y + half_) * 0.5), 0.0).rgb;
}

// Sky luminance seen from atmosphere-space position `camera` toward
// `direction` (main light's illuminance 1, without the sun, moon and stars).
vec3 skyLuminance(vec3 camera, vec3 direction) {
    float viewHeight = length(camera);
    vec3 up = camera / viewHeight;
    Night night = pc.scene.night;
    bool intersectsGround = raySphereIntersectNearest(
        camera, direction, pc.scene.atmosphere.bottomRadius) >= 0.0;
    vec3 sky = skyLuminanceOf(pc.scene.sunDirection, 0.0, up, viewHeight, direction,
                              intersectsGround);
    if (night.other.g > 0.0) {
        sky += skyLuminanceOf(night.otherDirection, 1.0, up, viewHeight, direction,
                              intersectsGround);
    }
    if (night.airglow.g > 0.0 && !intersectsGround) {
        // A thin shell 90 km up, looked through at a slant (van Rhijn).
        float bottom = pc.scene.atmosphere.bottomRadius;
        float cosZenith = dot(direction, up);
        float s = bottom / (bottom + 90.0);
        // Most of what the air scatters out of a glow from all around, it scatters
        // in from elsewhere.
        sky += night.airglow / sqrt(1.0 - (1.0 - cosZenith * cosZenith) * s * s) *
               pow(transmittanceToSun(viewHeight, cosZenith), vec3(0.3));
    }
    return sky;
}

// Moves a point outside the atmosphere onto its boundary along the ray.
bool moveToTopAtmosphere(inout vec3 position, vec3 direction) {
    float height = length(position);
    float topRadius = pc.scene.atmosphere.topRadius;
    if (height > topRadius) {
        float tTop = raySphereIntersectNearest(position, direction, topRadius);
        if (tTop < 0.0) {
            return false;
        }
        position += direction * tTop - (position / height) * kPlanetRadiusOffset;
    }
    return true;
}

struct ScatteringResult {
    vec4 luminance;
    vec4 opticalDepth;
    vec4 transmittance;
    vec4 multiScatteringAs1;
};

// Ray marches single scattering (plus the multiple-scattering LUT term)
// along a ray, with the sun illuminance taken as 1.
// useLuts: false while building the transmittance and multiple-scattering
// LUTs themselves.
ScatteringResult integrateScatteredLuminance(
    vec3 position, vec3 direction, vec3 sunDirection, float sampleCount,
    bool variableSampleCount, bool mieRayleighPhase, bool useMultiScattering,
    bool groundBounce, float tMaxLimit) {
    AtmosphereParameters atmosphere = pc.scene.atmosphere;
    ScatteringResult result;
    result.luminance = vec4(0.0);
    result.opticalDepth = vec4(0.0);
    result.transmittance = vec4(1.0);
    result.multiScatteringAs1 = vec4(0.0);

    float tBottom = raySphereIntersectNearest(position, direction, atmosphere.bottomRadius);
    float tTop = raySphereIntersectNearest(position, direction, atmosphere.topRadius);
    float tMax = 0.0;
    if (tBottom < 0.0) {
        if (tTop < 0.0) {
            return result;
        }
        tMax = tTop;
    } else if (tTop > 0.0) {
        tMax = min(tTop, tBottom);
    }
    tMax = min(tMax, tMaxLimit);

    float sampleCountFloor = sampleCount;
    float tMaxFloor = tMax;
    if (variableSampleCount) {
        sampleCount = mix(4.0, 14.0, clamp(tMax * 0.01, 0.0, 1.0));
        sampleCountFloor = floor(sampleCount);
        tMaxFloor = tMax * sampleCountFloor / sampleCount;
    }

    float cosTheta = dot(sunDirection, direction);
    float miePhase = henyeyGreensteinPhase(atmosphere.miePhaseG, -cosTheta);
    float rayleighPhaseValue = rayleighPhase(cosTheta);
    const float uniformPhase = 1.0 / (4.0 * kPi);

    vec4 throughput = vec4(1.0);
    float t = 0.0;
    float dt = tMax / sampleCount;
    const float kSampleSegmentT = 0.3;
    for (float s = 0.0; s < sampleCount; s += 1.0) {
        if (variableSampleCount) {
            float t0 = s / sampleCountFloor;
            float t1 = (s + 1.0) / sampleCountFloor;
            t0 = tMaxFloor * t0 * t0;
            t1 = t1 * t1 > 1.0 ? tMax : tMaxFloor * t1 * t1;
            t = t0 + (t1 - t0) * kSampleSegmentT;
            dt = t1 - t0;
        } else {
            float newT = tMax * (s + kSampleSegmentT) / sampleCount;
            dt = newT - t;
            t = newT;
        }
        vec3 p = position + t * direction;

        Medium medium = sampleMedium(p);
        vec4 sampleOpticalDepth = medium.extinction * dt;
        vec4 sampleTransmittance = exp(-sampleOpticalDepth);
        result.opticalDepth += sampleOpticalDepth;

        float height = length(p);
        vec3 up = p / height;
        float sunZenithCos = dot(sunDirection, up);
        vec4 sunTransmittance = transmittanceSpectrum(height, sunZenithCos);

        vec4 phaseTimesScattering = mieRayleighPhase
            ? medium.scatteringMie * miePhase + medium.scatteringRayleigh * rayleighPhaseValue
            : medium.scattering * uniformPhase;

        float tEarth = raySphereIntersectNearest(
            p - kPlanetRadiusOffset * up, sunDirection, atmosphere.bottomRadius);
        float earthShadow = tEarth >= 0.0 ? 0.0 : 1.0;

        vec4 multiScattered = useMultiScattering
                                  ? multipleScattering(p, sunZenithCos)
                                  : vec4(0.0);

        vec4 S = earthShadow * sunTransmittance * phaseTimesScattering +
                 multiScattered * medium.scattering;

        // Analytic integration over the step (Hillaire 2015, Frostbite).
        vec4 safeExtinction = max(medium.extinction, vec4(1e-9));
        vec4 multiScatteringIntegral =
            (medium.scattering - medium.scattering * sampleTransmittance) / safeExtinction;
        result.multiScatteringAs1 += throughput * multiScatteringIntegral;

        vec4 Sint = (S - S * sampleTransmittance) / safeExtinction;
        result.luminance += throughput * Sint;
        throughput *= sampleTransmittance;
    }

    if (groundBounce && tMax == tBottom && tBottom > 0.0) {
        vec3 p = position + tBottom * direction;
        float height = length(p);
        vec3 up = p / height;
        float sunZenithCos = dot(sunDirection, up);
        float NdotL = clamp(dot(up, sunDirection), 0.0, 1.0);
        result.luminance += transmittanceSpectrum(height, sunZenithCos) * throughput *
                            NdotL * rgbToSpectrum(atmosphere.groundAlbedo) / kPi;
    }

    result.transmittance = throughput;
    return result;
}

#endif
