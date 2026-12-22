#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "meridian/sky/heavens.h"

using namespace meridian;

namespace {
constexpr float kDegrees = 57.29578f;
float height(Vec3 d) { return std::asin(std::clamp(d.y, -1.0f, 1.0f)) * kDegrees; }
float between(Vec3 a, Vec3 b) { return std::acos(std::clamp(dot(a, b), -1.0f, 1.0f)) * kDegrees; }
SkyTime at(float latitude, float day, double hour, float moon = 14.77f) { return {latitude, day, hour, moon}; }
} // namespace

TEST_CASE("the noon sun stands as high as the year and the place have it") {
  CHECK(height(heavensAt(at(47, 172, 12)).sun) == doctest::Approx(66.4f).epsilon(0.005));
  CHECK(height(heavensAt(at(47, 355, 12)).sun) == doctest::Approx(19.6f).epsilon(0.02));
  CHECK(height(heavensAt(at(47, 79.8f, 12)).sun) == doctest::Approx(43.0f).epsilon(0.01));
  const Vec3 noon = heavensAt(at(47, 172, 12)).sun;
  CHECK(std::abs(noon.x) < 1e-3f);
  CHECK(noon.z > 0.0f); // in the south
}

TEST_CASE("days last as long as they do, and the sun rises in the east") {
  const auto rise = [](float latitude, float day) {
    double hour = 0.0;
    while (heavensAt(at(latitude, day, hour)).sun.y < 0.0f) {
      hour += 0.005;
    }
    return hour;
  };
  CHECK(24.0 - 2.0 * rise(47, 172) == doctest::Approx(15.7).epsilon(0.01));
  CHECK(24.0 - 2.0 * rise(47, 355) == doctest::Approx(8.3).epsilon(0.02));
  CHECK(rise(47, 79.5f) == doctest::Approx(6.0).epsilon(0.01));
  CHECK(heavensAt(at(47, 79.5f, 6.0)).sun.x > 0.99f);
  CHECK(heavensAt(at(47, 79.5f, 18.0)).sun.x < -0.99f);
  CHECK(height(heavensAt(at(70, 172, 0)).sun) > 0.0f); // the midnight sun
}

TEST_CASE("the moon's age sets how far it stands from the sun") {
  const Heavens full = heavensAt(at(47, 355, 24.0 + 0.0, 14.77f - 0.5f));
  CHECK(between(full.moon, full.sun) > 174.0f);
  CHECK(height(full.moon) > 55.0f); // high in winter, low in summer
  CHECK(height(heavensAt(at(47, 172, 24.0, 14.27f)).moon) < 27.0f);
  const Heavens fresh = heavensAt(at(47, 172, 12.0, 0.0f));
  CHECK(between(fresh.moon, fresh.sun) < 6.0f);
  // Later by some 50 minutes every day.
  const float first = heavensAt(at(47, 100, 20.0, 7.0f)).moon.x;
  const float next = heavensAt(at(47, 100, 44.84, 7.0f)).moon.x;
  CHECK(std::abs(first - next) < 0.06f);
}

TEST_CASE("the stars turn with the sky, the way the sun goes, four minutes faster") {
  const Heavens a = heavensAt(at(47, 100, 1.0)), b = heavensAt(at(47, 100, 2.0));
  CHECK((a.turn - b.turn) * kDegrees == doctest::Approx(15.04f).epsilon(0.001));
  CHECK(height(a.pole) == doctest::Approx(47.0f));
  CHECK(a.pole.z < 0.0f);
  // A star where the sun is: starLight's angle around the pole, turned as the sky is, is the same later.
  const auto fixed = [](const Heavens &h, Vec3 d) {
    const Vec3 x = normalize(cross(h.pole, Vec3{1.0f, 0.0f, 0.0f})), y = cross(h.pole, x);
    return std::remainder(std::atan2(dot(d, y), dot(d, x)) - h.turn, 6.2831853f);
  };
  CHECK(std::abs(fixed(a, a.sun) - fixed(b, b.sun)) < 0.002f);
}
