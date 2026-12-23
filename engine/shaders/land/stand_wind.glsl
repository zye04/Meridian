// How what stands on the land leans in the wind: a whole tuft about its foot. It depends on
// the wind and the place alone, so last frame's lean, for motion vectors, is the same
// function of last frame's wind.
#ifndef STAND_WIND_GLSL
#define STAND_WIND_GLSL
#include "wind.glsl"

const float kSwayReach = 90.0; // m

// How far its top is carried, over its height. `sway`: how easily it bends, times the wind's
// strength; `height`: its own, m; `far`: from the eye.
vec2 standLean(Wind wind, vec2 foot, float height, float sway, float far) {
    float much = sway * (1.0 - smoothstep(0.6, 1.0, far / kSwayReach));
    if (much <= 0.0) {
        return vec2(0.0);
    }
    vec2 v = columnWind(airColumn(wind, foot), max(0.8 * height, 0.15), 1.0).xz;
    float speed = length(v);
    // Drag bends it, less and less the flatter it lies; it shivers in what passes.
    float bend = 0.9 * (1.0 - exp(-much * 0.055 * pow(speed, 1.35)));
    float phase = dot(foot, vec2(3.7, 5.1)), beat = 1.7 / sqrt(max(height, 0.1) * 2.5);
    float shiver = sin(6.2831853 * fract(round(beat * kWindTimePeriod) / kWindTimePeriod * wind.time + phase)) +
                   0.6 * sin(6.2831853 * fract(round(2.3 * beat * kWindTimePeriod) / kWindTimePeriod * wind.time + 1.7 * phase));
    vec2 along = v / max(speed, 1e-3);
    return along * bend * (1.0 + 0.16 * shiver) + vec2(-along.y, along.x) * bend * 0.10 * sin(6.2831853 * fract(round(0.7 * beat * kWindTimePeriod) / kWindTimePeriod * wind.time + 2.9 * phase));
}

#endif
