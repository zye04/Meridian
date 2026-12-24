#include <doctest/doctest.h>
#include <meridian/post/eye.h>
#include <meridian/post/grade.h>

#include <algorithm>
#include <cmath>

using meridian::Vec3;

TEST_CASE("eye: the screen's operator gives the numbers of the code it was published with") {
  // Printed by gt7_tone_mapping.cpp 1.0 (Polyphony Digital 2025): peak, in, out; 1 is white.
  struct Known {
    float peak;
    Vec3 in, out;
  };
  const Known known[] = {
      {1.0f, {0.020f, 0.020f, 0.020f}, {0.010519f, 0.010519f, 0.010519f}},
      {1.0f, {0.180f, 0.180f, 0.180f}, {0.179374f, 0.179373f, 0.179373f}},
      {1.0f, {0.360f, 0.300f, 0.220f}, {0.360010f, 0.299991f, 0.219996f}},
      {1.0f, {0.100f, 0.200f, 0.550f}, {0.094448f, 0.197644f, 0.541150f}},
      {1.0f, {0.800f, 0.800f, 0.800f}, {0.726741f, 0.726738f, 0.726737f}},
      {1.0f, {1.200f, 0.700f, 0.100f}, {0.992728f, 0.627704f, 0.086065f}},
      {1.0f, {2.000f, 1.900f, 1.700f}, {1.000000f, 1.000000f, 1.000000f}},
      {1.0f, {0.300f, 0.900f, 0.200f}, {0.279481f, 0.796529f, 0.185886f}},
      {1.0f, {6.000f, 1.000f, 0.200f}, {1.000000f, 0.857743f, 0.592659f}},
      {1.0f, {0.004f, 0.010f, 0.006f}, {0.001292f, 0.004274f, 0.002258f}},
      {4.0f, {0.020f, 0.020f, 0.020f}, {0.010519f, 0.010519f, 0.010519f}},
      {4.0f, {0.180f, 0.180f, 0.180f}, {0.179374f, 0.179373f, 0.179373f}},
      {4.0f, {0.360f, 0.300f, 0.220f}, {0.360010f, 0.299991f, 0.219996f}},
      {4.0f, {0.100f, 0.200f, 0.550f}, {0.094643f, 0.198031f, 0.545001f}},
      {4.0f, {0.800f, 0.800f, 0.800f}, {0.800015f, 0.800012f, 0.800011f}},
      {4.0f, {1.200f, 0.700f, 0.100f}, {1.199029f, 0.699501f, 0.095641f}},
      {4.0f, {2.000f, 1.900f, 1.700f}, {1.994143f, 1.896560f, 1.697883f}},
      {4.0f, {0.300f, 0.900f, 0.200f}, {0.300052f, 0.899976f, 0.199978f}},
      {4.0f, {6.000f, 1.000f, 0.200f}, {4.000000f, 0.857799f, 0.167791f}},
      {4.0f, {0.004f, 0.010f, 0.006f}, {0.001292f, 0.004274f, 0.002258f}},
  };
  for (const Known &k : known) {
    const Vec3 out = meridian::toScreen(k.in, k.peak);
    CAPTURE(k.in.x);
    CHECK(out.x == doctest::Approx(k.out.x).epsilon(0.001));
    CHECK(out.y == doctest::Approx(k.out.y).epsilon(0.001));
    CHECK(out.z == doctest::Approx(k.out.z).epsilon(0.001));
  }
}

TEST_CASE("eye: greys stay grey, rise with the light, and are what they are in the middle") {
  for (const float peak : {1.0f, 5.0f}) {
    float last = -1.0f;
    for (float x = 0.001f; x < 40.0f; x *= 1.07f) {
      const Vec3 out = meridian::toScreen({x, x, x}, peak);
      CHECK(std::max({out.x, out.y, out.z}) - std::min({out.x, out.y, out.z}) < 0.002f * peak);
      CHECK(out.y >= last - 1e-5f);
      CHECK(out.y <= peak + 1e-5f);
      last = out.y;
    }
  }
  for (const float x : {0.2f, 0.3f, 0.44f}) {
    CHECK(meridian::toScreen({x, x, x}).y == doctest::Approx(x).epsilon(0.03));
  }
}

TEST_CASE("eye: a blue sky keeps its hue up to white") {
  const auto hue = [](Vec3 c) {
    const Vec3 lab = meridian::rec709ToOklab(c);
    return std::atan2(lab.z, lab.y) * 57.29578f;
  };
  const meridian::Grade grade{.peak = 1.0f};
  const Vec3 sky{0.18f, 0.38f, 0.9f};
  const float own = hue(sky * 0.1f);
  for (const float bright : {0.25f, 0.5f, 0.75f, 1.0f}) {
    CHECK(std::abs(hue(meridian::gradeDisplay(grade, sky * bright)) - own) < 3.0f);
  }
}

TEST_CASE("eye: colours look stronger in more light than a screen has, and weaker in less") {
  CHECK(meridian::hunt(200.0f, 200.0f) == doctest::Approx(1.0f));
  CHECK(meridian::hunt(30000.0f, 200.0f) == doctest::Approx(1.52f).epsilon(0.01));
  CHECK(meridian::hunt(10.0f, 200.0f) == doctest::Approx(0.78f).epsilon(0.01));
  float last = 0.0f;
  for (float card = 0.01f; card < 1e5f; card *= 2.0f) {
    const float now = meridian::hunt(card, 200.0f);
    CHECK(now > last);
    last = now;
  }
}

TEST_CASE("eye: the table for the screen is what the operator gives, and a file keeps its peak") {
  const meridian::Grade grade{.peak = 1.0f};
  const auto lut = meridian::bakeGradeLut(grade);
  for (const Vec3 c : {Vec3{0.05f, 0.04f, 0.03f}, Vec3{0.3f, 0.25f, 0.2f}, Vec3{0.2f, 0.4f, 0.8f}, Vec3{1.5f, 1.4f, 1.3f}, Vec3{0.04f, 0.09f, 0.03f}}) {
    const Vec3 table = meridian::sampleGradeLut(lut, c), direct = meridian::gradeDisplay(grade, c);
    const auto shown = [](float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f; };
    CHECK(std::abs(shown(table.x) - shown(direct.x)) < 3.0f); // of 255; where the roll-off meets white it is nearly that
    CHECK(std::abs(shown(table.y) - shown(direct.y)) < 3.0f);
    CHECK(std::abs(shown(table.z) - shown(direct.z)) < 3.0f);
  }
  CHECK(meridian::gradeFromJson(meridian::gradeToJson(grade), {}).peak == doctest::Approx(1.0f));
}
