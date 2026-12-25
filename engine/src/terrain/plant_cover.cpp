#include <meridian/terrain/plant_cover.h>

#include "placed_noise.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <stdexcept>

namespace meridian {

using namespace placed;

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

// What the sun gives a slope over a summer's day, against level ground: every hour of it, in the
// middle of summer's half (declination 17 degrees). Shadows of other land are not in it.
class SummerSun {
public:
  explicit SummerSun(float latitude) {
    const float d = 17.0f * kDegree, l = latitude * kDegree;
    for (int hour = -7; hour <= 7; ++hour) {
      const float w = 15.0f * static_cast<float>(hour) * kDegree, up = std::sin(l) * std::sin(d) + std::cos(l) * std::cos(d) * std::cos(w);
      if (up > 0.05f) {
        hours_.push_back({-std::cos(d) * std::sin(w), up, std::sin(l) * std::cos(d) * std::cos(w) - std::cos(l) * std::sin(d)}); // x east, z south
        level_ += up;
      }
    }
  }
  float on(float riseX, float riseZ) const {
    const float by = 1.0f / std::sqrt(1.0f + riseX * riseX + riseZ * riseZ);
    float sum = 0.0f;
    for (const Vec3 &sun : hours_) {
      sum += std::max(sun.y - riseX * sun.x - riseZ * sun.z, 0.0f);
    }
    return sum * by / std::max(level_, 1e-3f);
  }

private:
  std::vector<Vec3> hours_;
  float level_ = 0.0f;
};

// The weights were found on one alpine meadow and hold on another (trials/ground/rule.py): water that
// gathers, hollows of some metres and of tens of metres, less where the sun is strong and on steep ground.
PlantCoverMap::Axes axesOf(const HeightLevels &heights, const Habitat &habitat, const SummerSun &sun, float water, float x, float z) {
  const HeightLevels::Point here = heights.at(x, z, 6.0f);
  const float near = heights.at(x, z, 36.0f).height - heights.at(x, z, 8.0f).height;
  const float stands = std::clamp(heights.at(x, z, 24.0f).height - heights.at(x, z, 140.0f).height, -6.0f, 6.0f); // over the land around, m
  const float steep = std::atan(std::hypot(here.riseX, here.riseZ)) / kDegree;
  PlantCoverMap::Axes to;
  to.moisture = habitat.moisture + 3.2f * (water - 0.30f) + 0.9f * std::clamp(near, -1.0f, 1.0f) - 2.6f * (sun.on(here.riseX, here.riseZ) - 1.0f) - 0.022f * std::max(steep - 12.0f, 0.0f) - 0.05f * stands;
  to.exposure = std::max((heights.at(x, z, 0.0f).height - habitat.treeline) / habitat.colder, -3.0f) + 0.06f * stands + 0.012f * std::max(steep - 25.0f, 0.0f);
  to.steepness = steep;
  return to;
}

// Soil, burrows, who came first: patches of 4 to 100 m, as strong at each size as on real meadows
// (trials/ground/drivers.py). About as many deviations wide as the numbers beside the sizes say.
float patches(float x, float z, uint32_t seed) {
  constexpr std::array<std::array<float, 2>, 5> kSizes{{{8.0f, 0.16f}, {16.0f, 0.26f}, {32.0f, 0.30f}, {64.0f, 0.28f}, {136.0f, 0.24f}}};
  constexpr float kDeviation = 0.33f; // of noise()
  float sum = 0.0f;
  for (size_t i = 0; i < kSizes.size(); ++i) {
    sum += kSizes[i][1] / kDeviation * noise(x / kSizes[i][0], z / kSizes[i][0], seed + static_cast<uint32_t>(i));
  }
  return sum;
}

// Open soil doesn't thin a meadow evenly: it is in spots, the more and the larger the more of it there is.
float openAt(float share, float x, float z) {
  constexpr std::array<std::array<float, 2>, 5> kLevel{{{0.0f, 3.4f}, {0.05f, 2.1f}, {0.16f, 1.25f}, {0.45f, 0.25f}, {0.95f, -1.7f}}};
  const float spots = (noise(x / 5.0f, z / 5.0f, 9301) + 0.8f * noise(x / 13.0f, z / 13.0f, 9302) + 0.5f * noise(x / 36.0f, z / 36.0f, 9303)) / (0.33f * 1.4f);
  float level = kLevel.back()[1];
  for (size_t i = 1; i < kLevel.size(); ++i) {
    if (share < kLevel[i][0]) {
      const float t = std::max(share - kLevel[i - 1][0], 0.0f) / (kLevel[i][0] - kLevel[i - 1][0]);
      level = std::lerp(kLevel[i - 1][1], kLevel[i][1], t);
      break;
    }
  }
  return 1.0f / (1.0f + std::exp(-2.6f * (spots - level)));
}

float squared(float v) { return v * v; }

} // namespace

PlantCoverMap::Axes PlantCoverMap::axes(const HeightLevels &heights, const Habitat &habitat, float water, float x, float z) {
  return axesOf(heights, habitat, SummerSun(habitat.latitude), water, x, z);
}

PlantCoverMap::PlantCoverMap(std::vector<PlantCover> covers, const Habitat &habitat, const Heightfield &land, std::span<const float> water, uint32_t width, uint32_t height, float spacing,
                             const CookStore *cooked, const UnderTrees &under)
    : covers_(std::move(covers)), width_(width), height_(height), spacing_(spacing) {
  if (covers_.empty()) {
    return;
  }
  if (covers_.size() > kMost) {
    throw std::runtime_error("a place has at most 16 covers");
  }
  for (size_t i = 0; i < covers_.size(); ++i) {
    const PlantCover &one = covers_[i];
    if (one.name.empty() || !(one.moisture[1] > 0.0f) || !(one.exposure[1] > 0.0f) || !(one.shade[1] > 0.0f) || !(one.litter[1] > 0.0f) || !(one.strength > 0.0f)) {
      throw std::runtime_error("a cover needs a \"name\", and widths and a strength over 0: " + one.name);
    }
    if (std::ranges::count(covers_, one.name, &PlantCover::name) > 1) {
      throw std::runtime_error("two covers are called " + one.name);
    }
  }
  const bool trees = !under.shade.empty() || !under.litter.empty();
  if (trees && (under.shade.size() != size_t{width} * height || under.litter.size() != under.shade.size())) {
    throw std::runtime_error("what trees do to the ground isn't laid out as the map of what grows there");
  }
  constexpr uint32_t kVersion = 4; // count it up with every change to what is made below
  CookKey key("land-plant-cover", kVersion);
  if (cooked != nullptr) {
    key.add(land.width).add(land.height).add(land.spacing).add(land.minHeight).add(land.heightScale).add(std::span<const uint16_t>(land.samples));
    key.add(std::as_bytes(water)).add(width).add(height).add(spacing);
    for (const float number : {habitat.latitude, habitat.treeline, habitat.colder, habitat.moisture, habitat.patches}) {
      key.add(number);
    }
    for (const PlantCover &one : covers_) {
      for (const float number : {one.moisture[0], one.moisture[1], one.exposure[0], one.exposure[1], one.shade[0], one.shade[1], one.litter[0], one.litter[1], one.strength, one.open}) {
        key.add(number);
      }
    }
    key.add(std::span<const uint8_t>(under.shade)).add(std::span<const uint8_t>(under.litter));
    if (const auto found = cooked->read(key); found && found->size() == size_t{width} * height * sizeof(uint32_t)) {
      texels_.resize(size_t{width} * height);
      std::memcpy(texels_.data(), found->data(), found->size());
      return;
    }
  }
  texels_.resize(size_t{width} * height);
  const HeightLevels heights(land);
  const SummerSun sun(habitat.latitude);
  inParallel(static_cast<int>(height), [&](int j) {
    for (uint32_t i = 0; i < width; ++i) {
      const size_t k = static_cast<size_t>(j) * width + i;
      const float x = (static_cast<float>(i) - 0.5f * static_cast<float>(width) + 0.5f) * spacing, z = (static_cast<float>(j) - 0.5f * static_cast<float>(height) + 0.5f) * spacing;
      const Axes shape = axesOf(heights, habitat, sun, water[k], x, z);
      const float moisture = shape.moisture + habitat.patches * patches(x, z, 9101), exposure = shape.exposure + 0.65f * habitat.patches * patches(x, z, 9201);
      // Litter lies in drifts and hollows, and light falls through gaps: most uneven where there is some of it.
      float shade = 0.0f, litter = 0.0f;
      if (trees) {
        shade = static_cast<float>(under.shade[k]) / 255.0f;
        litter = static_cast<float>(under.litter[k]) / 255.0f;
        shade = clamp01(shade + 2.4f * habitat.patches * shade * (1.0f - shade) * noise(x / 7.0f, z / 7.0f, 9601));
        litter = clamp01(litter + 3.0f * habitat.patches * litter * (1.0f - litter) * (0.6f * noise(x / 4.3f, z / 4.3f, 9602) + 0.6f * noise(x / 12.0f, z / 12.0f, 9603)));
      }
      // How well each does here; the best takes most of the spot, and all of it where it is far ahead.
      std::array<float, kMost> does{};
      float best = -1e9f;
      for (size_t c = 0; c < covers_.size(); ++c) {
        const PlantCover &one = covers_[c];
        does[c] = std::log(one.strength) - 0.5f * squared((moisture - one.moisture[0]) / one.moisture[1]) - 0.5f * squared((exposure - one.exposure[0]) / one.exposure[1]) +
                  0.3f * noise(x / 5.0f, z / 5.0f, 9401 + static_cast<uint32_t>(c));
        does[c] -= 0.5f * squared((shade - one.shade[0]) / one.shade[1]) + 0.5f * squared((litter - one.litter[0]) / one.litter[1]);
        best = std::max(best, does[c]);
      }
      float sum = 0.0f, open = 0.0f;
      for (size_t c = 0; c < covers_.size(); ++c) {
        does[c] = std::exp(4.0f * (does[c] - best));
        sum += does[c];
        open += does[c] * covers_[c].open;
      }
      size_t first = 0, second = covers_.size() > 1 ? 1 : 0;
      for (size_t c = 0; c < covers_.size(); ++c) {
        first = does[c] > does[first] ? c : first;
      }
      second = first == second ? 0 : second;
      for (size_t c = 0; c < covers_.size(); ++c) {
        second = c != first && does[c] > does[second] ? c : second;
      }
      const float share = first == second ? 1.0f : does[first] / (does[first] + does[second]);
      const float bare = openAt(open / sum + 0.010f * std::max(shape.steepness - 24.0f, 0.0f) - 0.01f, x, z);
      const auto pack = [](float v) { return static_cast<uint32_t>(std::lround(clamp01(v) * 255.0f)); };
      texels_[k] = static_cast<uint32_t>(first) | static_cast<uint32_t>(second) << 4 | pack(share) << 8 | pack(bare) << 16 | pack((moisture + 3.0f) / 6.0f) << 24;
    }
  });
  if (cooked != nullptr) {
    cooked->write(key, std::as_bytes(std::span<const uint32_t>(texels_)));
  }
}

std::array<uint32_t, 2> PlantCoverMap::packed(const std::array<float, kMost> &shares) {
  std::array<uint32_t, 2> to{};
  for (size_t c = 0; c < kMost; ++c) {
    to[c / 8] |= static_cast<uint32_t>(std::lround(shares[c] * 15.0f)) << (4 * (c % 8));
  }
  return to;
}

float PlantCoverMap::Here::times(const std::array<float, kMost> &shares) const { return shareOf(shares) * (1.0f - open); }

float PlantCoverMap::Here::shareOf(const std::array<float, kMost> &shares) const {
  float sum = 0.0f;
  for (size_t c = 0; c < kMost; ++c) {
    sum += of[c] * shares[c];
  }
  return sum;
}

// plantsAt() in land_make.glsl: coverRagged() and coverAt() in stand_place.glsl.
PlantCoverMap::Here PlantCoverMap::at(float x, float z) const {
  Here here;
  if (covers_.empty()) {
    return here;
  }
  const float asideX = 2.6f * noise(x * 0.21f, z * 0.21f, 9501) + 0.8f * noise(x * 0.83f, z * 0.83f, 9503), asideZ = 2.6f * noise(x * 0.21f, z * 0.21f, 9502) + 0.8f * noise(x * 0.83f, z * 0.83f, 9504);
  x += asideX;
  z += asideZ;
  const float u = std::clamp(x / spacing_ + 0.5f * static_cast<float>(width_) - 0.5f, 0.0f, static_cast<float>(width_) - 1.001f);
  const float v = std::clamp(z / spacing_ + 0.5f * static_cast<float>(height_) - 0.5f, 0.0f, static_cast<float>(height_) - 1.001f);
  const auto i = static_cast<size_t>(u), j = static_cast<size_t>(v);
  const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
  here.tint = {};
  for (size_t k = 0; k < 4; ++k) {
    const uint32_t t = texels_[(j + (k >> 1)) * width_ + i + (k & 1)];
    const float weight = ((k & 1) == 0 ? 1.0f - a : a) * ((k >> 1) == 0 ? 1.0f - b : b), share = static_cast<float>(t >> 8 & 255u) / 255.0f;
    const size_t first = t & 15u, second = t >> 4 & 15u;
    here.of[first] += weight * share;
    here.of[second] += weight * (1.0f - share);
    here.open += weight * static_cast<float>(t >> 16 & 255u) / 255.0f;
    here.tint = here.tint + vec(covers_[first].tint) * (weight * share) + vec(covers_[second].tint) * (weight * (1.0f - share));
  }
  return here;
}

std::array<float, PlantCoverMap::kMost> PlantCoverMap::sharesOf(const std::vector<PlantCover> &covers, const CoverShares &named, const std::string &whose) {
  std::array<float, kMost> shares{};
  for (const auto &[name, share] : named) {
    const auto of = std::ranges::find(covers, name, &PlantCover::name);
    if (of == covers.end() || covers.size() > kMost) {
      throw std::runtime_error(whose + " belongs to the cover \"" + name + "\", which its place doesn't have");
    }
    shares[static_cast<size_t>(of - covers.begin())] = std::round(clamp01(share) * 15.0f) / 15.0f; // as the GPU has it
  }
  return shares;
}

} // namespace meridian
