#pragma once

#include <meridian/math/vec3.h>

namespace meridian {

// A place and a moment. Hours are the sun's own: at 12 it stands highest.
struct SkyTime {
  float latitude = 47.0f;  // degrees north
  float dayOfYear = 172.0f; // at midnight; 172 is midsummer
  double hour = 12.0;      // past 24 the days go on, and with them the year and the moon
  float moonAge = 12.0f;   // days since it was new, on that day at noon
};

// Where everything stands then: x east, y up, z south.
struct Heavens {
  Vec3 sun, moon;
  Vec3 pole;         // what the stars turn around
  float turn = 0.0f; // and how far they have (NightSky::turn)
};
Heavens heavensAt(const SkyTime &time);

} // namespace meridian
