#include <doctest/doctest.h>

#include <meridian/sky/wind_field.h>
#include <meridian/terrain/terrain.h>

#include <cmath>

using namespace meridian;

namespace {

// 2048 x 2048 m; height(x, z) in meters from the field's corner. The world's
// origin is the field's centre.
constexpr float kCorner = -0.5f * 255.0f * 8.0f;
template <typename Height> Heightfield makeField(Height height) {
  constexpr uint32_t kSize = 256;
  std::vector<float> samples;
  for (uint32_t j = 0; j < kSize; ++j) {
    for (uint32_t i = 0; i < kSize; ++i) {
      samples.push_back(height(float(i) * 8.0f, float(j) * 8.0f));
    }
  }
  return quantizeHeightfield(samples, kSize, kSize, 8.0f);
}

float speedAt(const WindLand &land, Vec3 toward, float x, float z, float heating = 0.0f) {
  const WindState wind{normalize(toward), 5.0f, 0.0f};
  return length(landWind(land, wind, x + kCorner, z + kCorner, heating));
}

const Vec3 kEast{1, 0, 0}, kWest{-1, 0, 0}, kSouth{0, 0, 1};

} // namespace

TEST_CASE("wind field: flat ground leaves the wind alone") {
  const WindLand land = bakeWindLand(makeField([](float, float) { return 100.0f; }), 128);
  for (Vec3 toward : {kEast, kWest, kSouth, Vec3{0.6f, 0, -0.8f}}) {
    const WindState wind{normalize(toward), 5.0f, 0.0f};
    const Vec3 v = landWind(land, wind, 700.0f, 900.0f, 1.0f);
    CHECK(v.x == doctest::Approx(wind.direction.x * 5.0f).epsilon(0.001));
    CHECK(v.z == doctest::Approx(wind.direction.z * 5.0f).epsilon(0.001));
  }
}

TEST_CASE("wind field: a ridge speeds up wind across it, hardly wind along it") {
  // A gentle ridge along z at x = 1000: 40 m high, 150 m wide.
  const WindLand land = bakeWindLand(makeField([](float x, float) {
    const float d = (x - 1000.0f) / 150.0f;
    return 40.0f * std::exp(-d * d);
  }), 256);
  const float flat = speedAt(land, kEast, 200.0f, 1000.0f);
  const float across = speedAt(land, kEast, 1000.0f, 1000.0f);
  const float along = speedAt(land, kSouth, 1000.0f, 1000.0f);
  // Jackson and Hunt's rule for such a ridge: about 1 + 2 h / L, L the half
  // width at half height (125 m): 1.6, less at 10 m up.
  CHECK(across / flat > 1.25f);
  CHECK(across / flat < 1.8f);
  CHECK(along / flat < 1.15f);
  // The foot of the hill is slower than open ground.
  CHECK(speedAt(land, kEast, 780.0f, 1000.0f) < flat);
  // Gentle ground hides nothing, so both ways are alike.
  CHECK(speedAt(land, kWest, 1000.0f, 1000.0f) == doctest::Approx(across).epsilon(0.05));
}

TEST_CASE("wind field: steep ground shelters its lee, not its windward side") {
  // A plateau 200 m high east of x = 1000, its edge 200 m wide.
  const WindLand land = bakeWindLand(makeField([](float x, float) {
    return 200.0f * std::min(std::max((x - 1000.0f) / 200.0f, 0.0f), 1.0f);
  }), 256);
  // At the foot: the wind from the plateau (toward west) passes overhead.
  CHECK(speedAt(land, kWest, 900.0f, 1000.0f) < 0.6f * speedAt(land, kEast, 900.0f, 1000.0f));
}

TEST_CASE("wind field: slopes breathe up by day and down by night") {
  const WindLand land = bakeWindLand(makeField([](float x, float) {
    return 150.0f - 150.0f * std::cos(x * 3.14159265f / 2048.0f);
  }), 256);
  const WindState calm{kEast, 0.0f, 0.0f};
  const Vec3 day = landWind(land, calm, 1024.0f + kCorner, 1000.0f + kCorner, slopeHeating(0.8f, 0.0f));
  const Vec3 night = landWind(land, calm, 1024.0f + kCorner, 1000.0f + kCorner, slopeHeating(-0.5f, 0.0f));
  CHECK(day.x > 0.5f); // uphill is +x
  CHECK(night.x < -0.2f);
  CHECK(length(night) < length(day));
  // Clouds damp both.
  CHECK(slopeHeating(0.8f, 1.0f) < 0.5f * slopeHeating(0.8f, 0.0f));
}

TEST_CASE("wind field: a forest slows the air inside it") {
  CHECK(canopyWind(25.0f, 20.0f, 5.0f) == 1.0f);
  CHECK(canopyWind(20.0f, 20.0f, 5.0f) == 1.0f);
  CHECK(canopyWind(2.0f, 20.0f, 5.0f) < 0.1f);
  CHECK(canopyWind(2.0f, 20.0f, 1.0f) > canopyWind(2.0f, 20.0f, 5.0f));
  CHECK(canopyWind(2.0f, 0.0f, 5.0f) == 1.0f);
}

TEST_CASE("wind field: air slows into a forest and recovers behind it") {
  // A 20 m forest over x = 400..800 of a 1600 m strip.
  constexpr uint32_t kWidth = 200, kHeight = 4;
  std::vector<Canopy> canopy(size_t{kWidth} * kHeight);
  for (uint32_t j = 0; j < kHeight; ++j) {
    for (uint32_t i = 50; i < 100; ++i) {
      canopy[j * kWidth + i] = {20.0f, 5.0f};
    }
  }
  const WindCover cover = bakeWindCover(canopy, kWidth, kHeight, 8.0f, 0.0f, 0.0f);
  const auto speed = [&](int direction, uint32_t i, float height) {
    return coverProfile(
        unpackCoverAir(cover.air[(size_t(direction) * kHeight + 1) * kWidth + i]), height);
  };
  const float open = openProfile(2.0f);
  CHECK(speed(0, 20, 2.0f) == doctest::Approx(open).epsilon(0.03));
  CHECK(speed(0, 20, 10.0f) == doctest::Approx(1.0f).epsilon(0.05));
  // Deep inside: treetops in about a third of the open wind, a still floor.
  CHECK(speed(0, 95, 20.0f) > 0.25f);
  CHECK(speed(0, 95, 20.0f) < 0.6f);
  CHECK(speed(0, 95, 2.0f) < 0.1f);
  // The windward edge still feels the wind, the far side doesn't.
  CHECK(speed(0, 51, 2.0f) > 3.0f * speed(0, 95, 2.0f));
  CHECK(speed(4, 98, 2.0f) > 3.0f * speed(4, 55, 2.0f));
  // Two tree heights behind it is sheltered, twenty nearly not.
  CHECK(speed(0, 104, 2.0f) < 0.5f * open);
  CHECK(speed(0, 160, 2.0f) > 0.8f * open);
  // The two profiles meet at the treetops, and high up the forest is gone.
  CHECK(speed(0, 95, 19.99f) == doctest::Approx(speed(0, 95, 20.01f)).epsilon(0.02));
  CHECK(speed(0, 95, 100.0f) == doctest::Approx(openProfile(100.0f)).epsilon(0.01));
}

TEST_CASE("wind field: gusts have the measured strength and spectrum") {
  WeatherState state;
  state.wind = {kEast, 8.0f, 0.3f};
  Weather weather(1, state);
  const WindField field;
  std::vector<float> speeds;
  constexpr int kSamples = 1 << 14;
  double mean = 0.0, side = 0.0, square = 0.0;
  float before = 0.0f, jump = 0.0f;
  for (int i = 0; i < kSamples; ++i) {
    weather.update(i * 0.25);
    const Vec3 v = field.at(airOf(weather, 0.0f), {30.0f, 10.0f, 50.0f}, 10.0f);
    speeds.push_back(v.x);
    mean += v.x / kSamples;
    square += double(v.x) * v.x / kSamples;
    side += double(v.z) * v.z / kSamples;
    jump = i > 0 ? std::max(jump, std::abs(v.x - before)) : 0.0f;
    before = v.x;
  }
  const double deviation = std::sqrt(square - mean * mean);
  CHECK(mean == doctest::Approx(8.0).epsilon(0.05));
  // Open grass land: 16-20 % along the wind, about 0.8 of that across.
  CHECK(deviation / mean > 0.13);
  CHECK(deviation / mean < 0.22);
  CHECK(std::sqrt(side) / deviation > 0.6);
  CHECK(std::sqrt(side) / deviation < 1.0);
  CHECK(jump < 2.0f); // no steps, also where the noise repeats
  // Energy falls towards short gusts about as Kolmogorov's -5/3: averaging
  // over 1 s keeps most of it, over 60 s little.
  const auto kept = [&](int window) {
    double sum = 0.0;
    const int count = kSamples / window;
    for (int k = 0; k < count; ++k) {
      double average = 0.0;
      for (int i = 0; i < window; ++i) {
        average += speeds[size_t(k * window + i)] / window;
      }
      sum += (average - mean) * (average - mean) / count;
    }
    return sum / (deviation * deviation);
  };
  CHECK(kept(4) > 0.85);
  CHECK(kept(240) < 0.5);
}

TEST_CASE("wind field: sources add to the wind near them only") {
  WindField field;
  field.sources.push_back({.position = {10, 5, 0}, .radius = 4, .velocity = {0, 0, 6}});
  field.sources.push_back({.position = {100, 5, 0}, .radius = 4, .velocity = {}, .outward = 9});
  Air calm;
  calm.wind = {kEast, 0.0f, 0.0f};
  CHECK(field.at(calm, {10, 5, 0}, 5.0f).z == doctest::Approx(6.0f));
  CHECK(length(field.at(calm, {40, 5, 0}, 5.0f)) < 1e-3f);
  CHECK(field.at(calm, {104, 5, 0}, 5.0f).x == doctest::Approx(9.0f));
  CHECK(field.at(calm, {96, 5, 0}, 5.0f).x == doctest::Approx(-9.0f));
}

TEST_CASE("wind field: a source from text") {
  const WindSource whirl = parseWindSource("1,2,-3.5,4,5,6");
  CHECK(whirl.position.z == -3.5f);
  CHECK(whirl.radius == 4.0f);
  CHECK(whirl.outward == 5.0f);
  CHECK(whirl.swirl == 6.0f);
  CHECK(parseWindSource("1,2,3,4,5").swirl == 0.0f);
  for (const char *bad : {"", "1,2,3,4", "1,2,3,0,5", "1,2,3,4,5,", "1,2,3,4,5,6,7", "a,2,3,4,5"}) {
    CHECK_THROWS(parseWindSource(bad));
  }
}
