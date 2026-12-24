// Auto-exposure state and histogram mapping, shared by the scene shaders
// (which read the exposure) and the exposure passes (which update it).
#ifndef EXPOSURE_GLSL
#define EXPOSURE_GLSL

#extension GL_EXT_buffer_reference : require

// Must match ExposureState in C++.
layout(buffer_reference, std430) buffer ExposureBuffer {
    // Multiplier from scene luminance (cd/m^2) to display range.
    float exposure;
    float ev100;
    // The exposure the previous frame shaded with: the TAA history is
    // pre-exposed by it. Whatever writes `exposure` must set this too.
    float previousExposure;
    // What the eye is used to as white: log2 of red and of blue against green, of the light on
    // the things near the camera. And what that does to the three kinds of cones (CAT16).
    float whiteRed;
    float whiteBlue;
    float whiteGain[3];
    // What a white card has in the light near the camera (cd/m^2), and how much stronger than
    // they are colours are shown for it (eye.h, hunt()).
    float card;
    float chroma;
};

// Sky irradiance on an upward-facing surface (sun illuminance 1), integrated
// each frame from the sky-view LUT with the sky capture's clouds over it,
// and from the sky-view LUT alone (the clear sky that lights the clouds).
// Must match SkyIrradiance in C++.
layout(buffer_reference, std430) buffer SkyIrradianceBuffer {
    vec3 irradiance;
    // Illuminance (lux) on open, upward-facing ground at the camera: the sun
    // through the atmosphere and the cloud shadow, plus the sky. The
    // exposure's lower bound.
    float openIlluminance;
    vec3 clearIrradiance;
    // What a light meter held toward the sun in the open reads (lux), no
    // cloud shadow: what the exposure of daylight views is set by.
    float daylight;
    // The clear sky's mean luminance (rgb) over the half of it the sun is in, or sank
    // behind, and over the other.
    vec4 skyGlow;
    vec4 skyDark;
    // The open's light (rgb, relative to the main light's) this frame, and as a share of
    // the last one's: what is remembered of light fades with it (radiance_cache_resolve).
    // w: its brightness, this frame and the last.
    vec4 openLight;
    vec4 fading;
};

// The histogram covers log2 luminance from 2^-10 (deep night) to 2^20
// (brighter than sunlit snow) in 256 bins.
const float kMinLogLuminance = -14.0;
const float kLogLuminanceRange = 34.0;
const uint kHistogramBins = 256u;

#endif
