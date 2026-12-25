// How what stands on the land leans in the wind: a whole tuft about its foot. It depends on
// the wind and the place alone, so last frame's lean, for motion vectors, is the same
// function of last frame's wind.
#ifndef STAND_WIND_GLSL
#define STAND_WIND_GLSL

// The wind among what stands on the land, kept for this frame and the last (land_gusts.comp): asked
// for each plant and each pixel of one it took as long as a sun's ray. Two winds a cell, halves:
// at kGustLow and at kGustHigh over the ground. A cell is always the same place of the land, the
// table goes on around the eye; `turn`: whose frame.
layout(buffer_reference, std430, buffer_reference_align = 8) buffer Gusts { uvec2 v[]; };
const int kGustCells = 256;
const float kGustCell = 0.75, kGustLow = 0.15, kGustHigh = 1.0; // m
uint gustIndex(ivec2 cell, uint turn) {
    uvec2 c = uvec2(cell & (kGustCells - 1));
    return (turn * uint(kGustCells) + c.y) * uint(kGustCells) + c.x;
}
vec2 gustAt(Gusts gusts, uint turn, vec2 place, float height) {
    vec2 at = place / kGustCell - 0.5;
    ivec2 first = ivec2(floor(at));
    vec2 f = at - vec2(first);
    vec4 both = vec4(0.0);
    for (int k = 0; k < 4; ++k) {
        ivec2 corner = ivec2(k & 1, k >> 1);
        uvec2 packed = gusts.v[gustIndex(first + corner, turn)];
        both += vec4(unpackHalf2x16(packed.x), unpackHalf2x16(packed.y)) * ((corner.x == 0 ? 1.0 - f.x : f.x) * (corner.y == 0 ? 1.0 - f.y : f.y));
    }
    return mix(both.xy, both.zw, clamp(log(height / kGustLow) / log(kGustHigh / kGustLow), 0.0, 1.3));
}

// Behind the winds, for the 32 m around the eye: how far what grows there is pressed aside, by feet
// and by stones (land_press.comp). One lean a cell and frame, halves: x of the one, y of the other.
// Behind that a head: whether anything is pressed at all; and the cell in the middle.
const int kPressCells = 256;
const float kPressCell = 0.125; // m
const uint kPressFrom = 2u * uint(kGustCells * kGustCells), kPressHead = kPressFrom + uint(kPressCells * kPressCells);
uint pressIndex(ivec2 cell) {
    uvec2 c = uvec2(cell & (kPressCells - 1));
    return kPressFrom + c.y * uint(kPressCells) + c.x;
}
// To be added to standLean(). `gives`: how easily it bends, 0 to 1.
vec2 standPress(Gusts gusts, uint turn, vec2 foot, float gives) {
    if (gusts.v[kPressHead].x == 0u) {
        return vec2(0.0);
    }
    vec2 off = abs(foot - (vec2(ivec2(gusts.v[kPressHead + 1u])) + 0.5) * kPressCell);
    float near = 1.0 - smoothstep(13.0, 15.5, max(off.x, off.y));
    if (near <= 0.0) {
        return vec2(0.0);
    }
    vec2 at = foot / kPressCell - 0.5;
    ivec2 first = ivec2(floor(at));
    vec2 f = at - vec2(first), sum = vec2(0.0);
    for (int k = 0; k < 4; ++k) {
        ivec2 corner = ivec2(k & 1, k >> 1);
        sum += unpackHalf2x16(gusts.v[pressIndex(first + corner)][turn]) * ((corner.x == 0 ? 1.0 - f.x : f.x) * (corner.y == 0 ? 1.0 - f.y : f.y));
    }
    return sum * near * min(1.5 * gives, 1.0);
}

const float kSwayReach = 90.0; // m

// How far its top is carried, over its height. `time`: the wind's; `sway`: how easily it bends,
// times the wind's strength; `height`: its own, m; `far`: from the eye.
vec2 standLean(Gusts gusts, uint turn, float time, vec2 foot, float height, float sway, float far) {
    float much = sway * (1.0 - smoothstep(0.6, 1.0, far / kSwayReach));
    if (much <= 0.0) {
        return vec2(0.0);
    }
    vec2 v = gustAt(gusts, turn, foot, max(0.8 * height, 0.15));
    float speed = length(v);
    // Drag bends it, less and less the flatter it lies; it shivers in what passes.
    float bend = 0.9 * (1.0 - exp(-much * 0.055 * pow(speed, 1.35)));
    float phase = dot(foot, vec2(3.7, 5.1)), beat = 1.7 / sqrt(max(height, 0.1) * 2.5);
    float shiver = sin(6.2831853 * fract(round(beat * kWindTimePeriod) / kWindTimePeriod * time + phase)) +
                   0.6 * sin(6.2831853 * fract(round(2.3 * beat * kWindTimePeriod) / kWindTimePeriod * time + 1.7 * phase));
    // In a light air a tuft leans and rises slowly, as the gusts go: only what rushes through it makes it tremble.
    shiver *= smoothstep(1.0, 6.0, speed);
    vec2 along = v / max(speed, 1e-3);
    return along * bend * (1.0 + 0.16 * shiver) + vec2(-along.y, along.x) * bend * 0.10 * smoothstep(0.0, 4.0, speed) * sin(6.2831853 * fract(round(0.7 * beat * kWindTimePeriod) / kWindTimePeriod * time + 2.9 * phase));
}

#endif
