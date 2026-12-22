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

// Two bricks across and three up, 10 x 5 m cells, as pack.py writes them:
// cloud only in the brick at (1, 0, 1), rising along x from 0 to code 80.
std::vector<uint8_t> smallFile() {
  std::vector<uint8_t> bytes;
  for (char c : {'M', 'C', 'L', 'D'}) {
    put(bytes, c);
  }
  for (uint32_t v : {1u, 1u, 1u, 12u}) { // version, levels, bricks, entries
    put(bytes, v);
  }
  put(bytes, 0.2f);  // peak
  put(bytes, 0.25f); // shade
  put(bytes, CloudVolumeLevel{2, 3, 0, 1, 10.0f, 5.0f});
  for (uint32_t i = 0; i < 12; ++i) {
    put(bytes, i == 5 ? 0u : kCloudBrickClear | 1u);
  }
  for (uint32_t i = 0; i < kCloudBrickBytes; ++i) {
    put(bytes, static_cast<uint8_t>(i % kCloudBrickSamples * 10));
  }
  return bytes;
}

} // namespace

TEST_CASE("a cloud file reads back the clouds it holds") {
  const CloudVolume volume = parseCloudVolume(smallFile());
  CHECK(volume.size() == doctest::Approx(160.0f));
  CHECK(volume.shade == doctest::Approx(0.25f));
  // The middle layer of bricks: 40 to 80 m, and a cell more to filter into.
  CHECK(volume.bottom() == doctest::Approx(40.0f));
  CHECK(volume.top() == doctest::Approx(85.0f));
  // Sample 8 + 4 along x, whose centre is half a cell in: code 40.
  const float code = 40.0f / 255.0f;
  CHECK(volume.extinction(125.0f, 60.0f, 25.0f, 0) == doctest::Approx(code * code * 0.2f));
  // Between samples 4 and 5, and one block further along both ways.
  const float between = 45.0f / 255.0f;
  CHECK(volume.extinction(130.0f, 60.0f, 25.0f, 0) == doctest::Approx(between * between * 0.2f));
  CHECK(volume.extinction(130.0f - 160.0f, 60.0f, 25.0f + 320.0f, 0) ==
        doctest::Approx(between * between * 0.2f));
  CHECK(volume.extinction(45.0f, 60.0f, 25.0f, 0) == 0.0f);
  CHECK(volume.extinction(130.0f, -50.0f, 25.0f, 0) == 0.0f);
  CHECK(volume.extinction(130.0f, 500.0f, 25.0f, 0) == 0.0f);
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
  const size_t index = 28 + sizeof(CloudVolumeLevel);
  bad[index + 5 * 4] = 7;
  CHECK_THROWS_AS(parseCloudVolume(bad), std::runtime_error);
}
