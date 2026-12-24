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

layout(set = 0, binding = 0) uniform usampler2D debugId;
layout(set = 0, binding = 1) uniform sampler2D diffuseAlbedo;
layout(set = 0, binding = 2) uniform sampler2D hdr;
layout(set = 0, binding = 3) uniform sampler2D normalRoughness;
layout(set = 0, binding = 4) uniform sampler2D motion;

layout(push_constant) uniform Push {
    uint view;
    uint spare;
    uvec2 renderSize;
    uvec2 targetSize;
    SceneBuffer scene;
} pc;

layout(location = 0) out vec4 outColor;

const uint kViewBaseColor = 1u;
const uint kViewLuminance = 2u;
const uint kViewNormal = 3u;
const uint kViewRoughness = 4u;
const uint kViewMotion = 5u;
const uint kViewDepth = 6u;
const uint kViewWind = 7u;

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

vec3 hsv(float h, float s, float v) {
    vec3 k = clamp(abs(fract(h + vec3(0.0, 2.0, 1.0) / 3.0) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    return v * mix(vec3(1.0), k, s);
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
    if (pc.view == kViewDepth) {
        uvec4 id = texelFetch(debugId, pixel, 0);
        outColor = vec4(id.x >> 24u == kDebugSky ? vec3(0.02, 0.05, 0.2) : depthColor(uintBitsToFloat(id.z)), 1.0);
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
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
}
