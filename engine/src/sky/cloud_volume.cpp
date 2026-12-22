#include "meridian/sky/cloud_volume.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace meridian {
namespace {

// Must match tools/clouds/pack.h.
struct Header {
  char magic[4];
  uint32_t version;
  uint32_t levels;
  uint32_t bricks;
  uint32_t entries;
  float peak;
  float shade;
  uint32_t windAcross;
  uint32_t windUp;
  float windCell;
  float windCellUp;
  float windFloor;
  float windPeak;
  float seconds;
};

int wrapped(int v, int n) { return ((v % n) + n) % n; }

// The lowest or highest layer of level 0's bricks that holds cloud.
uint32_t cloudyLayer(const CloudVolume &volume, bool highest) {
  const CloudVolumeLevel &level = volume.levels.front();
  const size_t layer = size_t{level.across} * level.across;
  for (uint32_t i = 0; i < level.up; ++i) {
    const uint32_t up = highest ? level.up - 1 - i : i;
    const auto begin = volume.index.begin() + static_cast<ptrdiff_t>(level.first + up * layer);
    if (std::any_of(begin, begin + static_cast<ptrdiff_t>(layer),
                    [](uint32_t entry) { return entry < kCloudBrickClear; })) {
      return up;
    }
  }
  return 0;
}

} // namespace

float CloudVolume::size() const {
  return static_cast<float>(levels.front().across * kCloudBrickCells) * levels.front().cell;
}

float CloudVolume::bottom() const {
  return static_cast<float>(cloudyLayer(*this, false) * kCloudBrickCells) * levels.front().cellUp;
}

float CloudVolume::top() const {
  return static_cast<float>((cloudyLayer(*this, true) + 1) * kCloudBrickCells + 1) *
         levels.front().cellUp;
}

void markWindTurbulence(CloudWind &wind) {
  constexpr float kStirred = 240.0f; // s
  const size_t across = wind.across;
  const auto difference = [&](size_t a, size_t b) {
    float sum = 0.0f;
    for (size_t c = 0; c < 3; ++c) {
      const float d = static_cast<float>(wind.moves[4 * a + c]) - static_cast<float>(wind.moves[4 * b + c]);
      sum += d * d;
    }
    return sum;
  };
  for (size_t k = 0; k < wind.up; ++k) {
    for (size_t j = 0; j < across; ++j) {
      for (size_t i = 0; i < across; ++i) {
        const auto at = [&](size_t x, size_t z) { return (k * across + z % across) * across + x % across; };
        const size_t here = at(i, j);
        const float sum = difference(here, at(i + 1, j)) + difference(here, at(i + across - 1, j)) +
                          difference(here, at(i, j + 1)) + difference(here, at(i, j + across - 1));
        const float u = std::sqrt(sum / 12.0f) * wind.peak / 127.0f; // four neighbors, three axes
        wind.moves[4 * here + 3] =
            static_cast<int8_t>(std::lround(127.0f * kStirred * u / (kStirred * u + wind.cell)));
      }
    }
  }
}

float CloudVolume::extinction(float x, float y, float z, uint32_t l) const {
  const CloudVolumeLevel &level = levels.at(l);
  constexpr auto kCells = static_cast<float>(kCloudBrickCells);
  const float at[3] = {x / level.cell - 0.5f, z / level.cell - 0.5f, y / level.cellUp - 0.5f};
  int brick[3];
  float local[3];
  for (int i = 0; i < 3; ++i) {
    brick[i] = static_cast<int>(std::floor(at[i] / kCells));
    local[i] = at[i] - static_cast<float>(brick[i]) * kCells;
  }
  if (brick[2] < 0 || brick[2] >= static_cast<int>(level.up)) {
    return 0.0f;
  }
  const int across = static_cast<int>(level.across);
  const auto entry = index[level.first + static_cast<size_t>((brick[2] * across + wrapped(brick[1], across)) * across +
                                                             wrapped(brick[0], across))];
  if (entry >= kCloudBrickClear) {
    return 0.0f;
  }
  float code = 0.0f;
  for (int corner = 0; corner < 8; ++corner) {
    float weight = 1.0f;
    size_t sample = 0;
    for (int i = 2; i >= 0; --i) {
      const auto cell = std::min(static_cast<uint32_t>(local[i]), kCloudBrickCells - 1);
      const float f = local[i] - static_cast<float>(cell);
      const uint32_t high = (corner >> i) & 1;
      weight *= high ? f : 1.0f - f;
      sample = sample * kCloudBrickSamples + 1 + cell + high;
    }
    code += weight * static_cast<float>(samples[size_t{entry} * kCloudBrickBytes + sample]) / 255.0f;
  }
  code = std::max(code - kCloudZero, 0.0f) / (1.0f - kCloudZero);
  return code * code * peak;
}

namespace {

// `whole`: false for a file cut off after the index.
CloudVolume parse(std::span<const uint8_t> bytes, bool whole) {
  size_t at = 0;
  auto read = [&](void *to, size_t size) {
    if (size > bytes.size() - at) {
      throw std::runtime_error("cloud volume: the file ends early");
    }
    std::memcpy(to, bytes.data() + at, size);
    at += size;
  };
  Header header{};
  read(&header, sizeof(header));
  if (std::memcmp(header.magic, "MCLD", 4) != 0 || header.version != 5) {
    throw std::runtime_error("cloud volume: not a cloud file of version 5");
  }
  if (header.levels == 0 || header.levels > kMaxCloudLevels || !(header.peak > 0.0f)) {
    throw std::runtime_error("cloud volume: bad header");
  }
  CloudVolume volume;
  volume.peak = header.peak;
  volume.shade = header.shade;
  volume.levels.resize(header.levels);
  read(volume.levels.data(), volume.levels.size() * sizeof(CloudVolumeLevel));
  uint64_t entries = 0, bricks = 0;
  for (const CloudVolumeLevel &level : volume.levels) {
    if (level.across == 0 || level.across > 4096 || level.up == 0 || level.up > 4096 ||
        level.first != entries || !(level.cell > 0.0f) || !(level.cellUp > 0.0f)) {
      throw std::runtime_error("cloud volume: bad level");
    }
    entries += uint64_t{level.across} * level.across * level.up;
    bricks += level.bricks;
  }
  if (header.windAcross > 1024 || header.windUp > 1024 ||
      (header.windAcross == 0) != (header.windUp == 0) ||
      (header.windAcross > 0 && !(header.windCell > 0.0f && header.windCellUp > 0.0f))) {
    throw std::runtime_error("cloud volume: bad wind");
  }
  const size_t windBytes = size_t{header.windAcross} * header.windAcross * header.windUp * 4;
  const size_t left = bytes.size() - at;
  if (entries != header.entries || bricks != header.bricks ||
      entries * sizeof(uint32_t) + uint64_t{header.bricks} * kCloudBrickBytes + windBytes != left &&
          whole) {
    throw std::runtime_error("cloud volume: the size doesn't match the header");
  }
  volume.index.resize(entries);
  read(volume.index.data(), entries * sizeof(uint32_t));
  for (const uint32_t entry : volume.index) {
    if (entry < kCloudBrickClear ? entry >= header.bricks : entry == kCloudBrickClear) {
      throw std::runtime_error("cloud volume: bad index entry");
    }
  }
  volume.seconds = header.seconds;
  volume.wind = {header.windAcross, header.windUp,    header.windCell, header.windCellUp,
                 header.windFloor,  header.windPeak, {}};
  if (!whole) {
    return volume;
  }
  volume.samples.resize(size_t{header.bricks} * kCloudBrickBytes);
  read(volume.samples.data(), volume.samples.size());
  volume.wind.moves.resize(windBytes);
  read(volume.wind.moves.data(), windBytes);
  return volume;
}

std::vector<uint8_t> firstBytes(const std::filesystem::path &path, size_t most) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    throw std::runtime_error("cloud volume: cannot open " + path.string());
  }
  std::vector<uint8_t> bytes(std::min(static_cast<size_t>(file.tellg()), most));
  file.seekg(0);
  file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return bytes;
}

} // namespace

CloudVolume parseCloudVolume(std::span<const uint8_t> bytes) { return parse(bytes, true); }

CloudVolume loadCloudVolume(const std::filesystem::path &path) {
  return parse(firstBytes(path, SIZE_MAX), true);
}

CloudVolume loadCloudVolumeIndex(const std::filesystem::path &path) {
  Header header{};
  const std::vector<uint8_t> head = firstBytes(path, sizeof(header));
  if (head.size() == sizeof(header)) {
    std::memcpy(&header, head.data(), sizeof(header));
  }
  return parse(firstBytes(path, sizeof(header) + size_t{header.levels} * sizeof(CloudVolumeLevel) +
                                    size_t{header.entries} * sizeof(uint32_t)),
               false);
}

} // namespace meridian
