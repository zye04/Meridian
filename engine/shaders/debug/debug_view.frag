#version 460
#extension GL_GOOGLE_include_directive : require
#define DEBUG_ID_CONSTANTS_ONLY
#include "debug_id.glsl"
#define MERIDIAN_CUSTOM_PUSH_CONSTANTS
#include "common.glsl"
#include "wind.glsl"

// A debug view (meridian::DebugView) in place of the tonemap: reads the
// render-sized scene attachments at the nearest render pixel, so nothing is
// filtered or smeared. The target is sRGB-encoded: write linear colour.
// The lod colours are mirrored by lodViewLegend (renderer_debug.cpp).

layout(buffer_reference, std430) readonly buffer ClusterLevels {
    uint levels[];
};

layout(set = 0, binding = 0) uniform usampler2D debugId;
layout(buffer_reference, std430) readonly buffer DebugLight {
    uvec4 pixels[];
};

layout(set = 0, binding = 1) uniform sampler2D diffuseAlbedo;
layout(set = 0, binding = 2) uniform sampler2D hdr;
layout(set = 0, binding = 3) uniform sampler2D normalRoughness;
layout(set = 0, binding = 4) uniform sampler2D motion;

const uint kCascades = 8u; // kShadowCascades in shadow_cascades.h

layout(push_constant) uniform Push {
    ClusterLevels clusterLevels;
    DebugLight debugLight;
    uint view;
    float cascadeBlend;
    uvec2 renderSize;
    uvec2 targetSize;
    float cascadeRadii[kCascades];
    SceneBuffer scene;
} pc;

layout(location = 0) out vec4 outColor;

const uint kViewBaseColor = 1u;
const uint kViewLod = 2u;
const uint kViewStretch = 3u;
const uint kViewSun = 4u;
const uint kViewAmbient = 5u;
const uint kViewSpecular = 6u;
const uint kViewLuminance = 7u;
const uint kViewNormal = 8u;
const uint kViewRoughness = 9u;
const uint kViewMotion = 10u;
const uint kViewDepth = 11u;
const uint kViewCascades = 12u;
const uint kViewWind = 13u;

const float kStillMotion = 0.01; // render pixels: below is rounding
const float kFullMotion = 32.0;  // render pixels
const float kDepthNear = 0.1;   // metres, white
const float kDepthDecades = 5.0; // to black

// EV -5..+5 relative to 18% grey (sRGB); must match kEvColors in
// renderer_debug.cpp.
const uint kEvColors[11] = uint[](0x2a0050u, 0x3a20b0u, 0x2060e0u, 0x20a8c8u, 0x30a040u, 0x808080u,
                                  0xc8c830u, 0xf0d000u, 0xf08800u, 0xe02010u, 0xffffffu);

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));
}

vec3 srgbToLinear(uint rgb) {
    return srgbToLinear(vec3((rgb >> 16u) & 0xFFu, (rgb >> 8u) & 0xFFu, rgb & 0xFFu) / 255.0);
}

// The light views' tonemap: exposed radiance over 1 + its luminance, so
// hue and the ratio between the views stay as they are.
vec3 neutralTonemap(vec3 exposed) {
    float luminance = dot(max(exposed, 0.0), vec3(0.2126, 0.7152, 0.0722));
    return max(exposed, 0.0) / (1.0 + luminance);
}

vec3 hsv(float h, float s, float v) {
    vec3 k = clamp(abs(fract(h + vec3(0.0, 2.0, 1.0) / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    return v * mix(vec3(1.0), k, s);
}

float clusterShade(uint cluster) {
    uint h = cluster * 0x9E3779B1u;
    h ^= h >> 15u;
    return 0.7 + 0.3 * float(h & 0xFFu) / 255.0;
}

uint clusterLevel(uint cluster) {
    return (pc.clusterLevels.levels[cluster >> 2u] >> ((cluster & 3u) * 8u)) & 0xFFu;
}

vec3 motionColor(vec2 pixels) {
    float amount = length(pixels);
    // The square root keeps slow movement visible: 1/3 of a pixel shows at 0.1.
    return amount < kStillMotion ? vec3(0.0)
                                 : hsv(atan(pixels.y, pixels.x) / 6.2831853, 0.85,
                                       sqrt(min(amount / kFullMotion, 1.0)));
}

vec3 depthColor(float metres) {
    float grey = 1.0 - log2(max(metres, kDepthNear) / kDepthNear) / (kDepthDecades * log2(10.0));
    float line = fract(log2(metres)) < 0.02 ? 0.5 : 1.0;
    return srgbToLinear(vec3(max(grey, 0.0) * line));
}

vec3 cascadeColor(uint cascade) {
    const float kHues[kCascades] = float[](0.0, 0.08, 0.16, 0.33, 0.5, 0.62, 0.75, 0.9);
    return hsv(kHues[cascade], 0.85, 1.0);
}

// The choice and cross-fade of cascadeVisibility (lighting.glsl), by distance
// alone: near a map's edge the surface may already read the next one.
vec3 cascadesColor(float metres) {
    for (uint i = 0u; i < kCascades; ++i) {
        float radius = pc.cascadeRadii[i];
        if (metres >= radius) {
            continue;
        }
        float blend = smoothstep(radius * (1.0 - pc.cascadeBlend), radius, metres);
        bool next = i + 1u < kCascades && pc.cascadeRadii[i + 1u] > 0.0;
        return next ? mix(cascadeColor(i), cascadeColor(i + 1u), blend) : cascadeColor(i);
    }
    return vec3(0.25);
}

// An arrow per square of ground, larger ones farther away.
vec3 windColor(vec3 at, float metres) {
    vec2 xz = at.xz;
    Wind wind = pc.scene.wind;
    vec2 here = windAt(wind, at, 2.0).xz;
    float speed = length(here);
    vec3 color = hsv(0.66 * (1.0 - sqrt(min(speed / 20.0, 1.0))), 0.9,
                     0.25 + 0.75 * min(speed / 1.5, 1.0));
    float size = exp2(ceil(log2(max(metres * 0.06, 1.0))));
    vec2 centre = (floor(xz / size) + 0.5) * size;
    vec2 v = windAt(wind, vec3(centre.x, at.y, centre.y), 2.0).xz;
    float strength = length(v);
    vec2 along = v / max(strength, 1e-4);
    vec2 p = (xz - centre) / size;
    p = vec2(dot(p, along), dot(p, vec2(-along.y, along.x)));
    float reach = 0.42 * min(0.3 + strength / 6.0, 1.0);
    float width = p.x > reach - 0.16 ? 0.55 * (reach - p.x) : 0.025;
    return abs(p.x) < reach && abs(p.y) < width ? vec3(1.0) : color;
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy * vec2(pc.renderSize) / vec2(pc.targetSize));
    pixel = min(pixel, ivec2(pc.renderSize) - 1);
    if (pc.view == kViewBaseColor) {
        outColor = vec4(texelFetch(diffuseAlbedo, pixel, 0).rgb, 1.0);
        return;
    }
    if (pc.view == kViewLuminance) {
        vec3 exposed = texelFetch(hdr, pixel, 0).rgb;
        float ev = log2(max(dot(exposed, vec3(0.2126, 0.7152, 0.0722)), 1e-9) / 0.18);
        outColor = vec4(srgbToLinear(kEvColors[uint(clamp(round(ev), -5.0, 5.0) + 5.0)]), 1.0);
        return;
    }
    if (pc.view == kViewNormal) {
        vec3 n = texelFetch(normalRoughness, pixel, 0).xyz;
        outColor = vec4(n == vec3(0.0) ? vec3(0.0) : srgbToLinear(clamp(n * 0.5 + 0.5, 0.0, 1.0)), 1.0);
        return;
    }
    if (pc.view == kViewRoughness) {
        outColor = vec4(srgbToLinear(vec3(clamp(texelFetch(normalRoughness, pixel, 0).a, 0.0, 1.0))), 1.0);
        return;
    }
    if (pc.view == kViewMotion) {
        // The target holds where the surface was, minus where it is.
        outColor = vec4(motionColor(-texelFetch(motion, pixel, 0).xy * vec2(pc.renderSize)), 1.0);
        return;
    }
    if (pc.view == kViewDepth || pc.view == kViewCascades) {
        uvec4 id = texelFetch(debugId, pixel, 0);
        float metres = uintBitsToFloat(id.z);
        bool sky = id.x >> 24u == kDebugSky;
        vec3 color = vec3(0.0);
        if (pc.view == kViewDepth) {
            color = sky ? vec3(0.02, 0.05, 0.2) : depthColor(metres);
        } else if (!sky) {
            float facing = abs(texelFetch(normalRoughness, pixel, 0).y); // keeps the shape readable
            color = cascadesColor(metres) * (0.35 + 0.65 * facing);
        }
        outColor = vec4(color, 1.0);
        return;
    }
    if (pc.view == kViewWind) {
        uvec4 id = texelFetch(debugId, pixel, 0);
        vec2 ndc = (vec2(pixel) + 0.5) / vec2(pc.renderSize) * 2.0 - 1.0;
        vec4 ray = inverse(pc.scene.currentViewProjection) * vec4(ndc, 1.0, 1.0);
        float metres = uintBitsToFloat(id.z);
        vec3 at = pc.scene.cameraPosition + normalize(ray.xyz / ray.w) * metres;
        outColor = vec4(id.x >> 24u == kDebugSky ? vec3(0.0) : windColor(at, metres), 1.0);
        return;
    }
    if (pc.view >= kViewStretch) {
        uint i = (uint(pixel.y) * pc.renderSize.x + uint(pixel.x)) * 2u;
        uvec4 a = pc.debugLight.pixels[i];
        uvec4 b = pc.debugLight.pixels[i + 1u];
        vec3 color = vec3(0.0);
        if (a.x != 0u) {
            vec3 sunDiffuse = vec3(unpackHalf2x16(a.y), unpackHalf2x16(a.z).x);
            vec3 sunSpecular = vec3(unpackHalf2x16(a.z).y, unpackHalf2x16(a.w));
            vec3 ambientDiffuse = vec3(unpackHalf2x16(b.x), unpackHalf2x16(b.y).x);
            vec3 ambientSpecular = vec3(unpackHalf2x16(b.y).y, unpackHalf2x16(b.z));
            vec2 stretch = unpackHalf2x16(b.w);
            if (pc.view == kViewStretch) {
                float t = clamp(log2(max(stretch.y, 1.0)) / 2.0, 0.0, 1.0);
                color = stretch.x == 0.0 ? vec3(0.25)
                                         : hsv(0.33 * (1.0 - t), 0.85, stretch.x > 0.0 ? 1.0 : 0.6);
            } else if (pc.view == kViewSun) {
                color = neutralTonemap(sunDiffuse + sunSpecular);
            } else if (pc.view == kViewAmbient) {
                color = neutralTonemap(ambientDiffuse + ambientSpecular);
            } else {
                color = neutralTonemap(sunSpecular + ambientSpecular);
            }
        }
        outColor = vec4(color, 1.0);
        return;
    }
    uvec4 id = texelFetch(debugId, pixel, 0);
    uint kind = id.x >> 24u;
    vec3 color = vec3(0.0);
    if (kind == kDebugTriangles) {
        float level = float(min(clusterLevel(id.y), 7u));
        color = hsv(0.33 * (1.0 - level / 7.0), 0.85, clusterShade(id.y));
    } else if (kind == kDebugVoxels) {
        float level = float(min(clusterLevel(id.y), 7u));
        color = hsv(0.62 + 0.18 * level / 7.0, 0.8, clusterShade(id.y));
    } else if (kind == kDebugFarCell) {
        color = hsv(0.5, 0.8, 0.6 + 0.1 * float(id.y >> 30u));
    } else if (kind == kDebugTerrain) {
        color = vec3(0.25);
    }
    outColor = vec4(color, 1.0);
}
