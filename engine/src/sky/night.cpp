#include <meridian/sky/night.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace meridian {
namespace {

constexpr float kDegree = 0.017453293f;
constexpr float kSunLux = 128000.0f;
// The main light is never taken as weaker than this (lux): a moon next to the
// sun gives nothing, and light is counted relative to the main one.
constexpr float kLeastLux = 1e-3f;

float brightness(Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

} // namespace

float skylightOnGround(float sinElevation, float illuminance) {
  // log10 lux from sunlight, sun and sky (Seidelmann 1992, table 8.2).
  struct Row {
    float degrees, log;
  };
  constexpr std::array<Row, 9> kTable = {{{-18.0f, -3.19f},
                                          {-12.0f, -2.08f},
                                          {-9.0f, -0.90f},
                                          {-6.0f, 0.53f},
                                          {-3.0f, 1.80f},
                                          {0.0f, 2.65f},
                                          {5.0f, 3.62f},
                                          {20.0f, 4.45f},
                                          {90.0f, 5.09f}}};
  const float degrees = std::asin(std::clamp(sinElevation, -1.0f, 1.0f)) / kDegree;
  float log = degrees < kTable[0].degrees ? -10.0f : kTable.back().log;
  for (size_t i = 1; i < kTable.size(); ++i) {
    if (degrees >= kTable[i - 1].degrees && degrees <= kTable[i].degrees) {
      const float t = (degrees - kTable[i - 1].degrees) / (kTable[i].degrees - kTable[i - 1].degrees);
      log = kTable[i - 1].log + t * (kTable[i].log - kTable[i - 1].log);
      break;
    }
  }
  return std::pow(10.0f, log) * illuminance / kSunLux;
}

float moonPhaseLight(float phaseAngle) {
  const float a = std::abs(phaseAngle) / kDegree;
  return std::pow(10.0f, -0.4f * (0.026f * a + 4e-9f * a * a * a * a));
}

MainLight mainLight(Vec3 sunDirection, Vec3 sunIlluminance, float sunAngularRadius, const Moon &moon) {
  MainLight light{sunDirection, sunIlluminance, sunAngularRadius, false, sunDirection, {}};
  if (dot(moon.direction, moon.direction) == 0.0f) {
    return light;
  }
  const Vec3 toMoon = normalize(moon.direction);
  const float phase = std::acos(std::clamp(-dot(toMoon, normalize(sunDirection)), -1.0f, 1.0f));
  Vec3 moonlight = moon.fullIlluminance * moonPhaseLight(phase);
  light.otherDirection = toMoon;
  const float sunLux = brightness(sunIlluminance);
  if (sunDirection.y > 0.0f || sunLux <= 0.0f) {
    return light;
  }
  const float moonLux = brightness(moonlight);
  if (skylightOnGround(sunDirection.y, sunLux) >
      std::max(skylightOnGround(toMoon.y, moonLux), kLeastLux)) {
    light.other = moonlight * (1.0f / sunLux);
    return light;
  }
  if (moonLux < kLeastLux) {
    moonlight = moonLux > 0.0f ? moonlight * (kLeastLux / moonLux) : Vec3{kLeastLux, kLeastLux, kLeastLux};
  }
  light.direction = toMoon;
  light.illuminance = moonlight;
  light.angularRadius = moon.angularRadius;
  light.moon = true;
  light.otherDirection = sunDirection;
  light.other = {sunIlluminance.x / moonlight.x, sunIlluminance.y / moonlight.y,
                 sunIlluminance.z / moonlight.z};
  return light;
}

} // namespace meridian
