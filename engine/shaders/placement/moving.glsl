// How plants move in the wind (moving_parts.h): every part turns about its
// pivot, carried by its parent. The pose depends only on the wind and the
// time in it, so last frame's pose, for motion vectors, is the same function
// of last frame's wind.
#ifndef MOVING_GLSL
#define MOVING_GLSL
#include "wind.glsl"

// x -> rotate(q, x) + t.
struct Rigid {
    vec4 q;
    vec3 t;
};

vec4 quaternionProduct(vec4 a, vec4 b) {
    return vec4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz), a.w * b.w - dot(a.xyz, b.xyz));
}

vec3 applyRigid(Rigid r, vec3 p) {
    return rotateByQuaternion(r.q, p) + r.t;
}

// The wind one plant stands in, in its own frame.
struct PlantWind {
    vec3 along;
    vec3 across;
    float speed10m; // gust included
    float baseHeight;
    float scale;
    float time;
    uint seed;
    float shearExponent;
    // How far the parts beyond the stem move, 0..1: they rest before the
    // distance where the plant becomes one piece again.
    float detail;
};

PlantWind plantWind(MovingBuffer moving, Wind w, PlacedInstance placed, uint seed, vec3 camera) {
    vec3 position = vec3(placed.positionX, placed.positionY, placed.positionZ);
    vec4 q = placedRotation(placed);
    vec4 back = vec4(-q.xyz, q.w);
    PlantWind p;
    p.along = rotateByQuaternion(back, vec3(w.direction.x, 0.0, w.direction.y));
    p.across = rotateByQuaternion(back, vec3(-w.direction.y, 0.0, w.direction.x));
    p.speed10m = w.speed10m * (1.0 + gust(w, position.xz)) * moving.strength;
    p.scale = placedScale(placed);
    p.time = w.time;
    p.seed = seed;
    p.shearExponent = w.shearExponent;
    p.detail = 1.0 - smoothstep(0.6, 0.95, distance(position, camera) / max(moving.reach, 1e-3));
    return p;
}

// A swing's phase after `time` (s). The time wraps every kWindTimePeriod, so
// the frequency is rounded to whole swings in it.
float swingPhase(float frequency, float time, float offset) {
    return 6.2831853 * fract(round(frequency * kWindTimePeriod) / kWindTimePeriod * time + offset);
}

// The part's own turn as a rotation vector (rad), relative to its parent.
vec3 partTurn(PlantWind wind, MovingPart part) {
    float speed = wind.speed10m *
                  pow(max(part.pivot.y * wind.scale, 1.0) / 10.0, wind.shearExponent);
    float bend = part.compliance * 0.6 * speed * speed; // half the air's density x u^2
    float offset = gustHash(ivec3(int(wind.seed), int(part.axis), 7));
    float other = gustHash(ivec3(int(wind.seed), int(part.axis), 11));
    // Gusts rock a branch at its own frequency, more the slower it is
    // (turbulence carries less energy at high frequencies), in bouts.
    float response = 1.0 / sqrt(1.0 + 0.5 * part.frequency * part.frequency);
    float bouts = 0.65 + 0.35 * sin(swingPhase(part.frequency * 0.17, wind.time, other));
    float along = 0.7 + 0.6 * response * bouts * sin(swingPhase(part.frequency, wind.time, offset));
    float across = 0.45 * response * bouts *
                   sin(swingPhase(part.frequency * 1.13, wind.time, other));
    vec3 turn = cross(part.toLoad, wind.along * along + wind.across * across) * bend;
    // Leaves fold and branches stiffen as they bend.
    const float kMost = 0.2;
    float angle = length(turn);
    return angle > 1e-6 ? turn * (kMost * tanh(angle / kMost) / angle) : vec3(0.0);
}

// Where the wind puts a part, in the plant's frame. `part` counts from the
// plant's first; 0 is the ground.
Rigid partPose(MovingBuffer moving, PlantWind wind, MovingPlant plant, uint part) {
    Rigid pose = Rigid(vec4(0.0, 0.0, 0.0, 1.0), vec3(0.0));
    for (uint guard = 0u; part != 0u && guard < 64u; ++guard) {
        MovingPart p = moving.parts.parts[plant.firstPart + part];
        vec3 turn = partTurn(wind, p) * (part == plant.stem ? 1.0 : wind.detail);
        float angle = length(turn);
        if (angle > 1e-7) {
            vec4 q = vec4(turn * (sin(0.5 * angle) / angle), cos(0.5 * angle));
            pose.q = quaternionProduct(q, pose.q);
            pose.t = rotateByQuaternion(q, pose.t - p.pivot) + p.pivot;
        }
        part = p.parent;
    }
    return pose;
}

#endif
