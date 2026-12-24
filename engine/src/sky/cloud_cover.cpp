#include <meridian/sky/cloud_cover.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <stdexcept>

namespace meridian {
namespace {

constexpr uint32_t kCorners = kCloudTiles * kCloudTiles;
// Calls a look at every corner is spread over.
constexpr uint32_t kRound = 32;
// Skies are had in memory for what lies this near (m); farther off, the likest
// of them does.
constexpr float kNear = 60000.0f;
constexpr int kWaves = 24; // most along the period, for the uneven field

float logit(float p) { return std::log(p / (1.0f - p)); }

} // namespace

CloudCover::CloudCover(uint32_t seed, float block, std::vector<float> covers, uint32_t first)
    : side_(block * static_cast<float>(kCloudTilePeriod) / static_cast<float>(kCloudTiles)),
      covers_(std::move(covers)), first_(first), seed_(seed), corners_(kCorners), tiles_(kCorners) {
  if (covers_.empty() || first + covers_.size() > kNoSky ||
      !std::is_sorted(covers_.begin(), covers_.end()) || !(covers_.front() > 0.0f)) {
    throw std::invalid_argument("cloud family: skies in order of their cover, above 0");
  }
  std::mt19937 random(seed);
  for (uint32_t i = 0; i < kCorners; ++i) {
    tiles_[i].shift = static_cast<uint32_t>(random());
    corners_[i].pick = (static_cast<float>(random() >> 8) + 0.5f) / 16777216.0f;
  }
}

void CloudCover::centre(float x, float z) {
  constexpr double kBlocksASide = static_cast<double>(kCloudTilePeriod) / kCloudTiles;
  constexpr double kStray = 0.05; // of a block to either side, or they stand in rows
  const auto shift = [&](float to, uint32_t corner, uint32_t chance) {
    const double stray = (static_cast<double>(chance & 0xffffu) / 32768.0 - 1.0) * kStray;
    const double from = double{to} + stray - corner * kBlocksASide;
    return static_cast<uint32_t>((from - std::floor(from)) * 65536.0) & 0xffffu;
  };
  for (uint32_t i = 0; i < kCorners; ++i) {
    const uint32_t chance = tiles_[i].shift; // what lay it anyhow
    tiles_[i].shift = shift(x, i % kCloudTiles, chance) | shift(z, i / kCloudTiles, chance >> 16) << 16;
  }
}

// Waves that fit the period, the long ones strongest: even up to `size`, then
// falling as clusters of clouds do. Scaled to a standard deviation of 1.
void CloudCover::scatter(float size) {
  size_ = size;
  std::mt19937 random(seed_ ^ 0x9e3779b9u);
  std::normal_distribution<float> normal;
  std::array<float, kCloudTiles> cosine{}, sine{};
  for (uint32_t i = 0; i < kCloudTiles; ++i) {
    const double angle = 2.0 * std::numbers::pi * i / kCloudTiles;
    cosine[i] = static_cast<float>(std::cos(angle));
    sine[i] = static_cast<float>(std::sin(angle));
  }
  std::vector<float> field(kCorners, 0.0f);
  const float period = side_ * static_cast<float>(kCloudTiles);
  for (int ky = 0; ky <= kWaves; ++ky) {
    for (int kx = ky == 0 ? 1 : -kWaves; kx <= kWaves; ++kx) {
      const float a = normal(random), b = normal(random);
      const float waves = std::sqrt(static_cast<float>(kx * kx + ky * ky)) * size / period;
      const float strength = 1.0f / (1.0f + waves * waves * waves);
      for (uint32_t j = 0; j < kCloudTiles; ++j) {
        for (uint32_t i = 0; i < kCloudTiles; ++i) {
          const uint32_t turn = (static_cast<uint32_t>(kx + static_cast<int>(kCloudTiles)) * i +
                                 static_cast<uint32_t>(ky) * j) % kCloudTiles;
          field[j * kCloudTiles + i] += strength * (a * cosine[turn] + b * sine[turn]);
        }
      }
    }
  }
  double sum = 0.0;
  for (const float v : field) {
    sum += double{v} * v;
  }
  const auto scale = static_cast<float>(1.0 / std::sqrt(std::max(sum / kCorners, 1e-12)));
  for (uint32_t i = 0; i < kCorners; ++i) {
    corners_[i].uneven = field[i] * scale;
  }
}

// None stays none and full stays full; between, the mean over the plane stays
// about `cover` (a normal logit's mean, MacKay 1992).
float CloudCover::amount(const Corner &corner, float cover, float strength, float drawn) const {
  if (cover <= 0.0f || cover >= 1.0f) {
    return std::clamp(cover, 0.0f, 1.0f);
  }
  const float middle = logit(cover) * std::sqrt(1.0f + std::numbers::pi_v<float> * strength * strength / 8.0f);
  constexpr float kOverPeaks = 0.6f; // of the unevenness: a thick stretch, not the thickest
  return 1.0f / (1.0f + std::exp(-middle - std::lerp(strength * corner.uneven, kOverPeaks, std::clamp(drawn, 0.0f, 1.0f))));
}

// Between two skies' covers, each takes its share of the tiles. `among`: bits.
uint8_t CloudCover::choose(const Corner &corner, float amount, uint32_t among) const {
  uint8_t less = kNoSky, more = kNoSky;
  float lessCover = 0.0f, moreCover = 2.0f;
  for (uint8_t i = 0; i < covers_.size(); ++i) {
    if ((among >> i & 1u) == 0) {
      continue;
    }
    if (covers_[i] <= amount) {
      less = i;
      lessCover = covers_[i];
    } else if (more == kNoSky) {
      more = i;
      moreCover = covers_[i];
    }
  }
  if (more == kNoSky) {
    return less;
  }
  return (amount - lessCover) / (moreCover - lessCover) > corner.pick ? more : less;
}

// The skies most of what was asked for nearby falls to, given that the rest go
// without: one after another, the one that leaves the least error.
void CloudCover::chooseKinds(int most) {
  const auto count = static_cast<uint32_t>(covers_.size());
  if (static_cast<int>(count) <= most) {
    // All of them, but those nobody near asks for.
    kinds_ = 0;
    for (const float a : asked_) {
      for (uint32_t i = 0; i < count; ++i) {
        const float below = i > 0 ? covers_[i - 1] : 0.0f;
        const float above = i + 1 < count ? covers_[i + 1] : 2.0f;
        kinds_ |= a > below && a < above ? 1u << i : 0u;
      }
    }
    return;
  }
  const auto error = [&](uint32_t among) {
    double sum = 0.0;
    for (const float a : asked_) {
      float below = 0.0f, above = 2.0f;
      for (uint32_t i = 0; i < count; ++i) {
        if ((among >> i & 1u) == 0) {
          continue;
        }
        if (covers_[i] <= a) {
          below = covers_[i];
        } else {
          above = std::min(above, covers_[i]);
        }
      }
      // Too little cloud all over, where none is fuller; between two, the mean is
      // right and only how far each tile is from it counts, for much less.
      constexpr float kUneven = 0.2f;
      sum += above > 1.0f ? a - below : (a - below) * (above - a) / (above - below) * kUneven;
    }
    return sum;
  };
  uint32_t chosen = 0;
  for (int n = 0; n < most; ++n) {
    double least = error(chosen);
    uint32_t best = chosen;
    for (uint32_t i = 0; i < count; ++i) {
      if ((chosen >> i & 1u) == 0) {
        const uint32_t with = chosen | 1u << i;
        // Those there already stay unless another is clearly better.
        const double e = error(with) * (kinds_ >> i & 1u ? 0.9 : 1.0);
        if (e < least - 1e-6) {
          least = e;
          best = with;
        }
      }
    }
    if (best == chosen) {
      break;
    }
    chosen = best;
  }
  kinds_ = chosen;
}

// The one of its places nearest the camera.
Vec3 CloudCover::position(const Place &place, uint32_t index) const {
  const float period = side_ * static_cast<float>(kCloudTiles);
  const auto nearest = [&](uint32_t c, float offset, float camera) {
    const float at = offset + static_cast<float>(c) * side_;
    return at + period * std::round((camera - at) / period);
  };
  return {nearest(index % kCloudTiles, place.offset[0], place.camera.x), 0.0f,
          nearest(index / kCloudTiles, place.offset[1], place.camera.z)};
}

void CloudCover::pack(uint32_t index) {
  const Corner &corner = corners_[index];
  const auto name = [&](uint8_t sky) { return sky == kNoSky ? kNoSky : first_ + sky; };
  const auto cloudy = [](uint32_t skies) { return (skies & 0xffu) != (kNoSky | kNoSky << 4); };
  const uint32_t was = tiles_[index].skies;
  tiles_[index].skies = name(corner.now) | name(corner.before) << 4 | (tiles_[index].skies & 0xff00u) |
                        static_cast<uint32_t>(std::lround(corner.swept * 65535.0f)) << 16;
  moved_ = moved_ || cloudy(was) != cloudy(tiles_[index].skies);
}

// Rays jump clear stretches by it. Squares of the distance add up over the axes.
void CloudCover::measureClear() {
  constexpr int kFar = 15; // tiles
  constexpr int kAcross = static_cast<int>(kCloudTiles);
  moved_ = false;
  const auto wrap = [](int i) { return static_cast<size_t>((i + kAcross) % kAcross); };
  std::array<int, kCorners> along{};
  for (int z = 0; z < kAcross; ++z) {
    for (int x = 0; x < kAcross; ++x) {
      int least = kFar * kFar;
      for (int n = -kFar; n <= kFar; ++n) {
        const Corner &corner = corners_[static_cast<size_t>(z * kAcross) + wrap(x + n)];
        if (corner.now != kNoSky || corner.before != kNoSky) {
          least = std::min(least, n * n);
        }
      }
      along[static_cast<size_t>(z * kAcross + x)] = least;
    }
  }
  for (int z = 0; z < kAcross; ++z) {
    for (int x = 0; x < kAcross; ++x) {
      int least = kFar * kFar;
      for (int n = -kFar; n <= kFar; ++n) {
        least = std::min(least, along[wrap(z + n) * kCloudTiles + static_cast<size_t>(x)] + n * n);
      }
      const auto sixteenths = static_cast<uint32_t>(std::sqrt(static_cast<float>(least)) * 16.0f);
      uint32_t &skies = tiles_[static_cast<size_t>(z * kAcross + x)].skies;
      skies = (skies & ~0xff00u) | sixteenths << 8;
    }
  }
}

void CloudCover::update(const Place &place, const Wanted &wanted, const CloudSpread &spread,
                        double seconds, uint32_t ready, const Drawn &drawn) {
  const auto pull = [&](Vec3 at) { return drawn ? drawn(at) : 0.0f; };
  if (spread.size != size_) {
    scatter(spread.size);
  }
  const auto near = [&](Vec3 at) {
    return std::hypot(at.x - place.camera.x, at.z - place.camera.z) < std::max(kNear, 3.0f * side_);
  };
  if (!started_) {
    std::vector<float> amounts(kCorners);
    asked_.clear();
    held_ = {};
    kinds_ = next_ = 0;
    for (uint32_t i = 0; i < kCorners; ++i) {
      const Vec3 at = position(place, i);
      amounts[i] = amount(corners_[i], wanted(at), spread.strength, pull(at));
      if (near(at)) {
        asked_.push_back(amounts[i]);
      }
    }
    chooseKinds(spread.kinds);
    asked_.clear();
    for (uint32_t i = 0; i < kCorners; ++i) {
      corners_[i].now = corners_[i].before = choose(corners_[i], amounts[i], kinds_);
      corners_[i].swept = 1.0f;
      held_[corners_[i].now] += 2;
      pack(i);
    }
    started_ = true;
    seconds_ = seconds;
    measureClear();
    return;
  }
  const auto passed = static_cast<float>(std::max(seconds - seconds_, 0.0));
  seconds_ = seconds;
  const uint32_t until = kCorners * (next_ + 1) / kRound;
  for (uint32_t i = kCorners * next_ / kRound; i < until; ++i) {
    Corner &corner = corners_[i];
    const Vec3 at = position(place, i);
    const float a = amount(corner, wanted(at), spread.strength, pull(at));
    if (near(at)) {
      asked_.push_back(a);
    }
    if (corner.swept < 1.0f) {
      continue;
    }
    // Skies that wait to be loaded leave a tile as it is, not to the next best.
    const uint8_t sky = choose(corner, a, kinds_);
    if (sky != corner.now && (sky == kNoSky || ready >> sky & 1u)) {
      --held_[corner.before];
      ++held_[sky];
      corner.before = corner.now;
      corner.now = sky;
      corner.swept = 0.0f;
      pack(i);
    }
  }
  if (++next_ == kRound) {
    next_ = 0;
    chooseKinds(spread.kinds);
    asked_.clear();
  }
  if (passed > 0.0f) {
    for (uint32_t i = 0; i < kCorners; ++i) {
      Corner &corner = corners_[i];
      if (corner.swept < 1.0f) {
        corner.swept = std::min(corner.swept + passed / std::max(spread.change, 1e-3f), 1.0f);
        if (corner.swept >= 1.0f) {
          --held_[corner.before];
          ++held_[corner.now];
          corner.before = corner.now;
        }
        pack(i);
      }
    }
  }
  if (moved_) {
    measureClear();
  }
}

uint32_t CloudCover::shown() const {
  uint32_t bits = 0;
  for (uint32_t i = 0; i < covers_.size(); ++i) {
    bits |= held_[i] > 0 ? 1u << i : 0u;
  }
  return bits;
}

float CloudCover::mean(const Place &place, std::span<const float> values, float reach) const {
  float sum = 0.0f, weights = 0.0f;
  for (uint32_t i = 0; i < kCorners; ++i) {
    const Vec3 at = position(place, i);
    const float away = std::hypot(at.x - place.camera.x, at.z - place.camera.z) / std::max(reach, side_);
    if (away >= 1.0f) {
      continue;
    }
    const float weight = (1.0f - away * away) * (1.0f - away * away);
    const Corner &corner = corners_[i];
    const auto value = [&](uint8_t sky) { return sky == kNoSky ? 0.0f : values[sky]; };
    sum += weight * std::lerp(value(corner.before), value(corner.now), corner.swept);
    weights += weight;
  }
  return weights > 0.0f ? sum / weights : 0.0f;
}

} // namespace meridian
