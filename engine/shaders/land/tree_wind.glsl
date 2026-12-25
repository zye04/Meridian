// How a tree moves in the wind (docs/designs/forest-alive.md, "Wind"): its trunk like a rod held at its foot, each bough
// about the place where the trunk holds it, and right before the eye each spray a little for itself. All of it depends on
// the wind, the place and the time alone, so where everything was a frame ago is the same function of last frame's wind.
#ifndef TREE_WIND_GLSL
#define TREE_WIND_GLSL
#include "stand_wind.glsl"

layout(buffer_reference, std430, buffer_reference_align = 8) buffer TreeWind { // must match GpuTreeWind
    Gusts gusts;
    float time, before; // the wind's: now, and a frame ago
    uint turn;          // whose frame of the gusts is now
    float strength;     // 0: nothing moves
    float reach;        // m from the eye: further off none does
};

// A frame's wind for one tree.
struct Sway {
    vec2 top;    // how far its top is carried, m
    vec2 wind;   // m/s, in its crown
    float height; // of the tree, m
    float time;
    float much;  // 0 to 1: less towards the reach's end
};

// A swing of so many a second, that goes on over the wind's clock turning over. -1 to 1.
float swing(float often, float phase, float time) {
    return sin(6.2831853 * fract(max(round(often * kWindTimePeriod), 1.0) / kWindTimePeriod * time + phase));
}

// `gives`: how easily it bends, against a living spruce: a bare one 0.35. `far`: from the eye.
Sway treeSway(TreeWind air, uint turn, float time, vec2 foot, float height, float gives, uint key, float far) {
    Sway s;
    s.height = height;
    s.time = time;
    s.much = air.strength * gives * (1.0 - smoothstep(0.7, 1.0, far / air.reach));
    s.top = s.wind = vec2(0.0);
    if (s.much <= 0.0) {
        return s;
    }
    // Known at 0.15 and at 1 m over the ground; from there up it grows with the height's logarithm.
    vec2 low = gustAt(air.gusts, turn, foot, kGustLow), high = gustAt(air.gusts, turn, foot, kGustHigh);
    s.wind = high + (high - low) * min(log(max(0.6 * height, 1.0)) / log(kGustHigh / kGustLow), 1.3);
    float speed = length(s.wind);
    vec2 along = s.wind / max(speed, 1e-3), across = vec2(-along.y, along.x);
    // Swings a second: with a trunk's width over the square of the height (603 conifers: Jackson and others 2019); a
    // trunk is some 1/65 of its height wide.
    float often = 0.09 + 5.2 / max(height, 1.0);
    // Drag bends it by the square of the wind; crowns give way and the gain falls off. Gusts keep it swinging.
    float lean = 0.06 * (1.0 - exp(-0.0033 * speed * speed));
    float phase = chance(key, 41u), slow = 0.62 + 0.38 * swing(0.043 + 0.02 * chance(key, 42u), chance(key, 43u), time);
    float back = 0.55 * lean * slow * swing(often, phase, time) + 0.18 * lean * swing(2.7 * often, 1.7 * phase, time);
    float aside = 0.30 * lean * (1.3 - slow) * swing(0.93 * often, phase + 0.31, time);
    s.top = (along * (lean + back) + across * aside) * height * s.much;
    return s;
}
// A rod held at its foot and pulled at its top: where it is at a height over it. `whole`: 1: straight, as a tree that is one piece.
vec2 rodAt(Sway s, float y, float whole) { float u = clamp(y / s.height, 0.0, 1.1); return s.top * mix(0.5 * u * u * (3.0 - u), u, whole); }

mat3 turned(vec3 by) { // about an axis, by its length (small)
    float a = length(by);
    if (a < 1e-7) {
        return mat3(1.0);
    }
    vec3 n = by / a;
    float s = sin(a), c = 1.0 - cos(a);
    return mat3(1.0) + s * mat3(0.0, n.z, -n.y, -n.z, 0.0, n.x, n.y, -n.x, 0.0) + c * (outerProduct(n, n) - mat3(1.0));
}

// What the wind makes of a bough: how it turns about its foot. `way`: the way it goes, m.
mat3 boughTurn(Sway s, vec3 way, uint key, float much) {
    float long_ = max(length(way), 0.05), speed = length(s.wind);
    vec3 along = way / long_, wind = vec3(s.wind.x, 0.0, s.wind.y);
    float gives = much * s.much * min(0.55 + 0.45 * long_, 1.6);
    vec3 press = cross(along, wind) * speed * 0.0011; // it gives way, the more the more it stands across
    float shake = 0.0010 * speed * speed / (1.0 + 0.012 * speed * speed), often = 1.05 / sqrt(max(long_, 0.15));
    float a = swing(often * (0.85 + 0.3 * chance(key, 44u)), chance(key, 45u), s.time), b = swing(1.7 * often, chance(key, 46u), s.time);
    vec3 side = cross(along, vec3(0.0, 1.0, 0.0)); // up and down
    return turned(gives * (press * (1.0 + 0.35 * b) + side * shake * a + vec3(0.0, shake * 0.55 * b, 0.0)));
}
// And of a spray on it.
mat3 sprayTurn(Sway s, uint key, float much) {
    float speed = length(s.wind), shake = much * s.much * 0.0009 * speed * speed / (1.0 + 0.03 * speed * speed), often = 1.2 + 0.8 * chance(key, 47u); // most of what it does its bough does
    return turned(shake * vec3(swing(often, chance(key, 48u), s.time), 0.7 * swing(0.8 * often, chance(key, 49u), s.time), swing(1.3 * often, chance(key, 50u), s.time)));
}

// One matrix and one place for each: `at` and `turn` as they stand still (from the tree's foot, in the world's directions).
void leanWhole(Sway s, inout vec3 at, inout mat3 turn) {
    mat3 lean = mat3(1.0);
    lean[1] += vec3(s.top.x, 0.0, s.top.y) / s.height; // straight: from there on nobody sees the curve
    at = lean * at;
    turn = lean * turn;
}
#endif
