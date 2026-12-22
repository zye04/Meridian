#pragma once

#include <meridian/sky/heavens.h>

// The hour, and whether it moves on: where the sun, the moon and the stars stand.
struct DayClock {
  bool on = false;      // off: the look's own sun
  double hour = 15.0;   // the sun's own time; past 24 the days go on
  float minutes = 0.0f; // of game time a day takes; 0: it stands still
  meridian::SkyTime place; // and date

  void advance(double seconds) {
    if (on && minutes > 0.0f) {
      hour += seconds * 24.0 / (60.0 * minutes);
    }
  }
  // The sky goes on in steps of a twentieth of a degree, a tenth of the sun's width:
  // too small to see, and what is kept of its light and shadow lasts from one to the next.
  meridian::Heavens heavens() const {
    constexpr double kStep = 0.05 / 15.0;
    meridian::SkyTime now = place;
    now.hour = minutes > 0.0f ? kStep * static_cast<double>(static_cast<long long>(hour / kStep)) : hour;
    return meridian::heavensAt(now);
  }
};
