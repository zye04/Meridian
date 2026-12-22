#include <doctest/doctest.h>
#include <meridian/sky/night.h>

#include <cmath>
#include <initializer_list>

using namespace meridian;

namespace {

const Vec3 kSun{128000.0f, 128000.0f, 128000.0f};

Vec3 at(float degrees, float side = 1.0f) {
  const float e = degrees * 0.017453293f;
  return {side * std::cos(e), std::sin(e), 0.0f};
}

} // namespace

TEST_CASE("the sun is the main light by day, whatever the moon does") {
  const MainLight light = mainLight(at(5.0f), kSun, 0.00465f, {at(40.0f, -1.0f)});
  CHECK_FALSE(light.moon);
  CHECK(light.direction.y == at(5.0f).y);
  CHECK(light.illuminance.x == kSun.x);
  CHECK(light.other.x == 0.0f);
}

TEST_CASE("a full moon takes over in twilight, once and for good") {
  bool moon = false;
  float handover = 0.0f;
  for (float e = 0.0f; e > -30.0f; e -= 0.1f) {
    const MainLight light = mainLight(at(e), kSun, 0.00465f, {at(20.0f, -1.0f)});
    CHECK((light.moon || !moon));
    if (light.moon && !moon) {
      handover = e;
    }
    moon = light.moon;
  }
  CHECK(moon);
  CHECK(handover < -6.0f);
  CHECK(handover > -11.0f);
}

TEST_CASE("without a moon in the sky the night still has a finite unit of light") {
  for (const float height : {-29.0f, -40.0f, -80.0f}) {
    const Vec3 toMoon = at(height);
    const MainLight light = mainLight(at(-30.0f), kSun, 0.00465f, {toMoon});
    CHECK(light.moon);
    CHECK(light.illuminance.x > 0.0f);
    CHECK(std::isfinite(light.other.x));
  }
  CHECK_FALSE(mainLight(at(-30.0f), kSun, 0.00465f, {}).moon);
}

TEST_CASE("half a moon gives far less than half its light") {
  CHECK(moonPhaseLight(0.0f) == doctest::Approx(1.0f));
  CHECK(moonPhaseLight(1.5708f) < 0.12f);
  CHECK(moonPhaseLight(1.5708f) > 0.05f);
  CHECK(moonPhaseLight(3.0f) < 0.001f);
}
