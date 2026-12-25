#extension GL_EXT_buffer_reference : require
#include "exposure.glsl"

// Descriptor set shared by the passes after the upscaler (histogram,
// exposure, tonemap, grade LUT bake). Must match createDescriptors.
// The upscaler's display-sized HDR output.
layout(set = 0, binding = 0) uniform sampler2D resolved;
// Grade + AgX, baked by grade_lut.comp (which writes it at binding 2).
layout(set = 0, binding = 1) uniform sampler3D gradeLut;
// The brightness around each place (local_light.comp): its sum, and of how much.
layout(set = 0, binding = 3) uniform sampler3D localLight;

// How the picture moved, in shares of it (render pixels).
layout(set = 0, binding = 6) uniform sampler2D sceneMotion;
// What the things in it are coloured themselves, and how near (render pixels): bound where eye.lightKnown isn't 0.
layout(set = 0, binding = 7) uniform sampler2D sceneAlbedo;
layout(set = 0, binding = 8) uniform sampler2D sceneDepth;

// The brightness its bins cover, exposed: log2 from here on, this many.
const float kLocalLightLow = -12.0;
const float kLocalLightRange = 20.0;
const uint kLocalLightBins = 32u;

// 0-1: where in them a colour lies.
float localLightPlace(vec3 color) {
    float luminance = max(dot(color, vec3(0.2126, 0.7152, 0.0722)), 1e-6);
    return clamp((log2(luminance) - kLocalLightLow) / kLocalLightRange, 0.0, 1.0);
}

layout(buffer_reference, std430) buffer HistogramBuffer {
    uint bins[kHistogramBins];
    // The light on what is near: sums of log2 red and blue against green, times kWhiteScale, and of their weights.
    int whiteRed;
    int whiteBlue;
    uint whiteWeight;
    // And how bright it is: sums of what white has there, exposed, times kLightScale, and of its weights.
    uint light;
    uint lightWeight;
};
const float kWhiteScale = 64.0, kLightScale = 256.0;

// Must match GpuEye in C++.
layout(buffer_reference, std430) readonly buffer EyeBuffer {
    uint on;
    uint lightKnown;
    float lighter;
    float open;
    float highlights;
    float colour;
    float whiteCool;
    float whiteWarm;
    float whiteOpen;
    float whitePace;
    float screenWhite;
    float brightFrom;
};

// Must match PostConstants in C++.
layout(push_constant) uniform PostConstants {
    float deltaSeconds;
    HistogramBuffer histogram;
    ExposureBuffer exposure;
    float exposureCompensation;
    float gradeExposureEv;
    SkyIrradianceBuffer skyIrradiance;
    // Effects::exposureShade (exposure.comp).
    float exposureShade;
    // Exposure (renderer.h has what each does).
    float adaptation;
    float lowestEv;
    float highestEv;
    float bias;
    float highlights;
    float shadeLift;
    uint daylightMeter;
    float daylightBias;
    float duskFrom;
    float duskFade;
    float duskMost;
    float glare;
    float localFrom;
    float localHighlights;
    float localShadows;
    float glareFade;
    float nightSight;
    uint motionSharpness; // halves: how much; frames a second
    float restSharpness;
    EyeBuffer eye;
} post;
