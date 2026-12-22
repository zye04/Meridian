#pragma once

#include <meridian/math/vec3.h>

namespace meridian {

// The sun's light falls on it, so where the two stand sets its phase.
struct Moon {
  Vec3 direction{};                         // zero: no moon
  float angularRadius = 0.00452f;           // radians
  Vec3 fullIlluminance{0.28f, 0.26f, 0.22f}; // lux above the air, when full
};

// What is left of a clear sky's light without sun or moon.
struct NightSky {
  // The upper air's own glow overhead (cd/m2); more toward the horizon.
  Vec3 airglow{1.45e-4f, 1.55e-4f, 1.6e-4f};
  float stars = 1.0f; // times their light
  // The Milky Way's brightest parts (cd/m2).
  float milkyWay = 4.0e-4f;
  // What the stars turn around, and how far they have (radians).
  Vec3 pole{0.0f, 0.6428f, -0.7660f}; // 40 degrees up, in the north
  float turn = 0.0f;
};

// The light on level ground from a clear sky (lux) with the sun's or the
// moon's height given as a sine, for sunlight of `illuminance` above the air.
float skylightOnGround(float sinElevation, float illuminance);

// The share of a full moon's light at an angle between it and the sun's
// opposite point (radians): Allen 1976.
float moonPhaseLight(float phaseAngle);

// Everything lit by one light is computed relative to it. Sun by day; the moon
// once twilight is fainter than its light, or gone.
struct MainLight {
  Vec3 direction;
  Vec3 illuminance;
  float angularRadius = 0.0f;
  bool moon = false;
  // The other one: its direction, and its light as a share of the main one's
  // (0: too little to see).
  Vec3 otherDirection;
  Vec3 other{};
};
MainLight mainLight(Vec3 sunDirection, Vec3 sunIlluminance, float sunAngularRadius, const Moon &moon);

} // namespace meridian
