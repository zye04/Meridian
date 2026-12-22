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

// The wind one plant stands in.
struct PlantWind {
    AirColumn air;
    vec4 rotation; // the plant's
    vec3 position;
    float scale;
    float time;
    float strength;
    uint seed;
    WindFieldBuffer field;
    // How far the parts beyond the stem move, 0..1: they rest before the
    // distance where the plant becomes one piece again.
    float detail;
};

PlantWind plantWind(MovingBuffer moving, Wind w, PlacedInstance placed, uint seed, vec3 camera) {
    vec3 position = vec3(placed.positionX, placed.positionY, placed.positionZ);
    PlantWind p;
    p.air = airColumn(w, position.xz);
    p.rotation = placedRotation(placed);
    p.position = position;
    p.scale = placedScale(placed);
    p.time = w.time;
    p.strength = moving.strength;
    p.seed = seed;
    p.field = w.field;
    p.detail = 1.0 - smoothstep(0.6, 0.95, distance(position, camera) / max(moving.reach, 1e-3));
    return p;
}

// A swing's phase after `time` (s). The time wraps every kWindTimePeriod, so
// the frequency is rounded to whole swings in it.
float swingPhase(float frequency, float time, float offset) {
    return 6.2831853 * fract(round(frequency * kWindTimePeriod) / kWindTimePeriod * time + offset);
}

float partHash(uint seed, uint axis, uint salt) {
    return float(windHash(uvec3(seed, axis, salt)).x >> 8u) / 16777216.0;
}

// Two swings of nearly one frequency: they grow and fade together in bouts,
// like a branch kept going by random pushes. Unit variance.
float swing(float frequency, float time, float offset) {
    return sin(swingPhase(frequency, time, offset)) +
           sin(swingPhase(frequency * 1.09, time, 7.0 * offset));
}

// The part's own turn as a rotation vector (rad), relative to its parent. As
// structures are designed for gusts (Davenport 1967): it leans with the wind
// and with eddies slower than itself, and swings at its own frequency with
// what the turbulence carries there.
vec3 partTurn(PlantWind wind, MovingPart part) {
    vec3 above = rotateByQuaternion(wind.rotation, part.pivot) * wind.scale;
    float height = max(above.y, 0.1);
    // A slow part misses the gusts that pass faster than it can follow.
    float passing = length(wind.air.mean) / (kEddySizes[3] * part.frequency);
    vec3 v = columnWind(wind.air, height, 1.0 / (1.0 + passing * passing));
    if (wind.field.sourceCount > 0u) {
        v += sourceWind(wind.field, wind.position + above);
    }
    v *= wind.strength;
    float speed = length(v);
    if (speed < 1e-3) {
        return vec3(0.0);
    }
    float profile = coverProfile(wind.air.cover, height);
    vec3 stir = columnStir(wind.air, height, profile) * wind.strength;
    // Kaimal's spectrum at the part's frequency, over the total; damped to
    // 8 % of critical by its leaves (Moore and Maguire 2004: 5-15 %).
    float n = part.frequency * height / speed;
    float response = sqrt(9.8 * 18.2 * n / pow(1.0 + 33.0 * n, 5.0 / 3.0));
    float along = swing(part.frequency, wind.time, partHash(wind.seed, part.axis, 7u));
    float across = swing(part.frequency * 1.13, wind.time, partHash(wind.seed, part.axis, 11u));
    vec3 forward = v / speed;
    vec3 side = normalize(vec3(-forward.z, 1e-4, forward.x));
    // Half the air's density times the speed squared, and its change with
    // the turbulence.
    vec3 push = 0.6 * speed *
                (v + 2.0 * response * (forward * (stir.x * along) + side * (0.5 * stir.z * across)));
    push = rotateByQuaternion(vec4(-wind.rotation.xyz, wind.rotation.w), push);
    vec3 turn = cross(part.toLoad, push) * part.compliance;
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
