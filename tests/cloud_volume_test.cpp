#include <doctest/doctest.h>

#include <meridian/sky/cloud_volume.h>

#include <cstring>
#include <stdexcept>
#include <vector>

using namespace meridian;

namespace {

template <typename T> void put(std::vector<uint8_t> &bytes, const T &value) {
  const auto *raw = reinterpret_cast<const uint8_t *>(&value);
  bytes.insert(bytes.end(), raw, raw + sizeof(T));
}

// Two bricks across and three up, 10 x 5 m cells, as tools/clouds/pack.h writes them:
// cloud only in the brick at (1, 0, 1), rising along x from 40 under the zero to 40 over it.
std::vector<uint8_t> smallFile() {
  std::vector<uint8_t> bytes;
  for (char c : {'M', 'C', 'L', 'D'}) {
    put(bytes, c);
  }
  for (uint32_t v : {5u, 1u, 1u, 12u}) { // version, levels, bricks, entries
    put(bytes, v);
  }
  put(bytes, 0.2f);  // peak
  put(bytes, 0.25f); // shade
  for (uint32_t v : {2u, 1u}) { // wind cells across and up
    put(bytes, v);
  }
  for (float v : {80.0f, 60.0f, 30.0f, 12.7f, 5.0f}) { // cell, cell up, floor, fastest, time
    put(bytes, v);
  }
  put(bytes, CloudVolumeLevel{2, 3, 0, 1, 10.0f, 5.0f});
  for (uint32_t i = 0; i < 12; ++i) {
    put(bytes, i == 5 ? 0u : kCloudBrickClear | 1u);
  }
  for (uint32_t i = 0; i < kCloudBrickBytes; ++i) {
    put(bytes, static_cast<uint8_t>(14 + i % kCloudBrickSamples * 10));
  }
  for (int i = 0; i < 16; ++i) { // the wind
    put(bytes, static_cast<int8_t>(i - 8));
  }
  return bytes;
}

} // namespace

TEST_CASE("a cloud file reads back the clouds it holds") {
  const CloudVolume volume = parseCloudVolume(smallFile());
  CHECK(volume.size() == doctest::Approx(160.0f));
  CHECK(volume.shade == doctest::Approx(0.25f));
  CHECK(volume.wind.across == 2);
  CHECK(volume.seconds == 5.0f);
  CHECK(volume.wind.floor == doctest::Approx(30.0f));
  REQUIRE(volume.wind.moves.size() == 16);
  CHECK(volume.wind.moves[3] == -5);
  // The middle layer of bricks: 40 to 80 m, and a cell more to filter into.
  CHECK(volume.bottom() == doctest::Approx(40.0f));
  CHECK(volume.top() == doctest::Approx(85.0f));
  // Sample 8 + 6 along x, whose centre is half a cell in: 20 over the zero.
  const float code = 20.0f / 191.0f;
  CHECK(volume.extinction(145.0f, 60.0f, 25.0f, 0) == doctest::Approx(code * code * 0.2f));
  // Between samples 6 and 7, and one block further along both ways.
  const float between = 25.0f / 191.0f;
  CHECK(volume.extinction(150.0f, 60.0f, 25.0f, 0) == doctest::Approx(between * between * 0.2f));
  CHECK(volume.extinction(150.0f - 160.0f, 60.0f, 25.0f + 320.0f, 0) ==
        doctest::Approx(between * between * 0.2f));
  // Cloud begins between two samples, at 4: one lacks water, the next holds it.
  CHECK(volume.extinction(124.0f, 60.0f, 25.0f, 0) == 0.0f);
  CHECK(volume.extinction(126.0f, 60.0f, 25.0f, 0) > 0.0f);
  CHECK(volume.extinction(45.0f, 60.0f, 25.0f, 0) == 0.0f);
  CHECK(volume.extinction(150.0f, -50.0f, 25.0f, 0) == 0.0f);
  CHECK(volume.extinction(150.0f, 500.0f, 25.0f, 0) == 0.0f);
}

TEST_CASE("a damaged cloud file is refused") {
  const std::vector<uint8_t> good = smallFile();
  for (size_t size : {size_t{0}, size_t{10}, size_t{40}, good.size() - 1}) {
    CHECK_THROWS_AS(parseCloudVolume(std::span(good).first(size)), std::runtime_error);
  }
  std::vector<uint8_t> bad = good;
  bad.push_back(0);
  CHECK_THROWS_AS(parseCloudVolume(bad), std::runtime_error);
  bad = good;
  bad[0] = 'X';
  CHECK_THROWS_AS(parseCloudVolume(bad), std::runtime_error);
  // An index entry past the last brick.
  bad = good;
  const size_t index = 56 + sizeof(CloudVolumeLevel);
  bad[index + 5 * 4] = 7;
  CHECK_THROWS_AS(parseCloudVolume(bad), std::runtime_error);
}

TEST_CASE("wind that differs from cell to cell marks turbulent air, even wind calm") {
  CloudWind wind{4, 2, 25.0f, 25.0f, 0.0f, 12.7f, std::vector<int8_t>(4 * 4 * 2 * 4, 0)};
  for (size_t i = 0; i < 16; ++i) { // the lower layer: all alike; the upper: +-2 m/s in turn
    wind.moves[4 * i] = 50;
    wind.moves[4 * (16 + i)] = (i + i / 4) % 2 == 0 ? 20 : -20;
  }
  markWindTurbulence(wind);
  CHECK(wind.moves[3] == 0);
  CHECK(wind.moves[4 * 16 + 3] > 110);
  CHECK(wind.moves[4 * 16] == 20);
}
