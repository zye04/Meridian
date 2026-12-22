#include "meridian/sky/heavens.h"

#include <cmath>
#include <numbers>

namespace meridian {
namespace {

constexpr double kDegree = std::numbers::pi / 180.0;
constexpr double kYear = 365.2422;
constexpr double kMonth = 29.530589;          // from new moon to new moon
constexpr double kTilt = 23.44 * kDegree;     // of the earth's axis
constexpr double kMoonTilt = 5.145 * kDegree; // of the moon's path against the sun's
constexpr double kNodes = 18.61;              // years its crossings take to go around
constexpr double kSpring = 79.8;              // day of the year the sun crosses the equator

struct OnSphere {
  double ascension, declination;
};

OnSphere equatorial(double longitude, double latitude) {
  const double y = std::sin(longitude) * std::cos(kTilt) - std::tan(latitude) * std::sin(kTilt);
  return {std::atan2(y, std::cos(longitude)),
          std::asin(std::sin(latitude) * std::cos(kTilt) +
                    std::cos(latitude) * std::sin(kTilt) * std::sin(longitude))};
}

} // namespace

Heavens heavensAt(const SkyTime &time) {
  const double days = time.dayOfYear + time.hour / 24.0;
  // The sun's way among the stars, faster in January when the earth is nearest (the
  // equation of the centre, two terms).
  const double mean = 2.0 * std::numbers::pi * (days - kSpring) / kYear;
  const double anomaly = 2.0 * std::numbers::pi * (days - 3.0) / kYear;
  const double still = 2.0 * std::numbers::pi * (kSpring - 3.0) / kYear;
  const auto centre = [](double m) { return 0.03341 * std::sin(m) + 0.00035 * std::sin(2.0 * m); };
  const double sunLongitude = mean + centre(anomaly) - centre(still);
  const OnSphere sun = equatorial(sunLongitude, 0.0);
  const double moonLongitude =
      sunLongitude + 2.0 * std::numbers::pi * (time.moonAge + (time.hour - 12.0) / 24.0) / kMonth;
  const double node = -2.0 * std::numbers::pi * days / (kNodes * kYear);
  const OnSphere moon =
      equatorial(moonLongitude, std::asin(std::sin(kMoonTilt) * std::sin(moonLongitude - node)));

  // The stars' own time: how far the spring point is past the south.
  const double sidereal = (time.hour - 12.0) * 15.0 * kDegree + sun.ascension;
  const double latitude = time.latitude * kDegree;
  const auto seen = [&](const OnSphere &at) {
    const double past = sidereal - at.ascension; // its hour angle, to the west
    const double c = std::cos(at.declination), s = std::sin(at.declination);
    return normalize(Vec3{static_cast<float>(-c * std::sin(past)),
                          static_cast<float>(s * std::sin(latitude) + c * std::cos(latitude) * std::cos(past)),
                          static_cast<float>(-s * std::cos(latitude) + c * std::sin(latitude) * std::cos(past))});
  };
  Heavens heavens;
  heavens.sun = seen(sun);
  heavens.moon = seen(moon);
  heavens.pole = {0.0f, static_cast<float>(std::sin(latitude)), static_cast<float>(-std::cos(latitude))};
  // starLight's axes: angles around the pole grow toward the east.
  heavens.turn = static_cast<float>(std::remainder(-sidereal, 2.0 * std::numbers::pi));
  return heavens;
}

} // namespace meridian
