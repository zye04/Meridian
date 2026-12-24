#include <meridian/forest/stand_map.h>

#include "../terrain/land_json.h"
#include "../terrain/placed_noise.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace meridian {

using namespace placed;

namespace {

// How far the better suited is ahead: at 1 all would mix, at 10 a hair's breadth would decide. By what
// share of real land is treeless and what share closed. Must match CLOSING in tools/tree-survey/teach.py.
constexpr float kClosing = 4.0f;
// A lone seedling in thick grass dies: with a smaller share than this a species stands there not at all. ALONE there.
constexpr float kAlone = 0.1f;
// The grid of the noise for patches of soil, chance and history, m (TreeLife::patches). SIZES there.
constexpr std::array<float, 4> kPatches{16.0f, 32.0f, 64.0f, 128.0f};
constexpr float kDeviation = 0.33f; // of noise()
constexpr uint32_t kSeed = 9500;

float squared(float v) { return v * v; }
uint32_t byte(float share) { return static_cast<uint32_t>(std::lround(clamp01(share) * 255.0f)); }

} // namespace

StandMap::StandMap(const CauseMaps &causes, std::span<const TreeSpecies> species, std::span<const int> layers, float open) : width_(causes.width), height_(causes.height) {
  if (species.size() > kMost || species.size() != layers.size()) {
    throw std::runtime_error("a place has at most 15 species of trees, each with a layer");
  }
  struct Bell {
    const std::vector<float> *cause;
    float best, far;
  };
  std::vector<std::vector<Bell>> likes(species.size());
  for (size_t s = 0; s < species.size(); ++s) {
    for (const auto &[name, bell] : species[s].life->likes) {
      const auto cause = std::ranges::find(kTreeCauses, name);
      if (cause == kTreeCauses.end()) {
        throw std::runtime_error(species[s].id + " likes \"" + name + "\", which nothing knows");
      }
      likes[s].push_back({&causes.of.at(static_cast<size_t>(cause - kTreeCauses.begin())), bell[0], bell[1]});
    }
  }
  const std::vector<float> &over = causes.of.at(static_cast<size_t>(TreeCause::Height));
  texels_.resize(size_t{width_} * height_);
  inParallel(static_cast<int>(height_), [&](int row) {
    const auto j = static_cast<uint32_t>(row);
    const float z = causes.z(j);
    std::array<float, kMost> does{};
    for (uint32_t i = 0; i < width_; ++i) {
      const size_t k = size_t{j} * width_ + i;
      const float x = causes.x(i), ground = std::log(std::max(open, 1e-6f));
      float best = ground;
      for (size_t s = 0; s < species.size(); ++s) {
        const TreeLife &life = *species[s].life;
        does[s] = std::log(life.strength);
        for (const Bell &bell : likes[s]) {
          does[s] -= 0.5f * squared(((*bell.cause)[k] - bell.best) / bell.far);
        }
        for (size_t p = 0; p < kPatches.size(); ++p) {
          does[s] += life.patches[p] / kDeviation * noise(x / kPatches[p], z / kPatches[p], kSeed + 16u * static_cast<uint32_t>(layers[s]) + static_cast<uint32_t>(p));
        }
        best = std::max(best, does[s]);
      }
      float sum = std::exp(kClosing * (ground - best));
      for (size_t s = 0; s < species.size(); ++s) {
        does[s] = std::exp(kClosing * (does[s] - best));
        sum += does[s];
      }
      size_t first = 0, second = 0;
      std::array<float, 2> most{};
      for (size_t s = 0; s < species.size(); ++s) {
        const TreeLife &life = *species[s].life;
        const float covers = life.closed * std::max(does[s] / sum - kAlone, 0.0f) / (1.0f - kAlone) * (1.0f - smooth(life.thins[0], life.thins[1], over[k]));
        if (covers > most[0]) {
          second = first;
          most[1] = most[0];
          first = s;
          most[0] = covers;
        } else if (covers > most[1]) {
          second = s;
          most[1] = covers;
        }
      }
      texels_[k] = static_cast<uint32_t>(first) | static_cast<uint32_t>(second) << 4 | byte(most[0]) << 8 | byte(most[1]) << 16;
    }
  });
}

StandMap StandMap::of(const Land &land, std::span<const TreeSpecies> species, std::span<const int> layers, float open) {
  constexpr uint32_t kVersion = 1; // count it up with every change to what is made here, in causes.cpp or in GroundCover::flow()
  const GroundRecipe &recipe = land.recipe();
  CookKey key("forest-stands", kVersion);
  if (land.cooked() != nullptr) {
    const Heightfield &heights = land.heights();
    key.add(heights.width).add(heights.height).add(heights.spacing).add(heights.minHeight).add(heights.heightScale).add(std::span<const uint16_t>(heights.samples));
    for (const float number : {recipe.rockSteepness[0], recipe.rockSteepness[1], recipe.rest[0], recipe.rest[1], recipe.streamFrom, recipe.streamWidth, recipe.habitat.latitude, recipe.habitat.treeline, open}) {
      key.add(number);
    }
    for (size_t s = 0; s < species.size(); ++s) {
      key.add(static_cast<uint32_t>(layers[s])).add(std::string_view(asJson(*species[s].life)));
    }
    if (const auto found = land.cooked()->read(key)) {
      StandMap map;
      map.width_ = static_cast<uint32_t>(heights.spacing * static_cast<float>(heights.width) / kSpacing);
      map.height_ = static_cast<uint32_t>(heights.spacing * static_cast<float>(heights.height) / kSpacing);
      map.texels_.resize(size_t{map.width_} * map.height_);
      if (found->size() == map.texels_.size() * sizeof(uint32_t)) {
        std::memcpy(map.texels_.data(), found->data(), found->size());
        return map;
      }
    }
  }
  StandMap map(treeCauses(land), species, layers, open);
  if (land.cooked() != nullptr) {
    land.cooked()->write(key, std::as_bytes(map.texels()));
  }
  return map;
}

std::array<float, StandMap::kMost> StandMap::at(float x, float z) const {
  std::array<float, kMost> covers{};
  const float u = x / kSpacing + 0.5f * static_cast<float>(width_) - 0.5f, v = z / kSpacing + 0.5f * static_cast<float>(height_) - 0.5f;
  if (u < 0.0f || v < 0.0f || u >= static_cast<float>(width_ - 1) || v >= static_cast<float>(height_ - 1)) {
    return covers;
  }
  const auto i = static_cast<size_t>(u), j = static_cast<size_t>(v);
  const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
  for (size_t k = 0; k < 4; ++k) {
    const uint32_t t = texels_[(j + (k >> 1)) * width_ + i + (k & 1)];
    const float weight = ((k & 1) == 0 ? 1.0f - a : a) * ((k >> 1) == 0 ? 1.0f - b : b) / 255.0f;
    covers.at(t & 15u) += weight * static_cast<float>(t >> 8 & 255u);
    covers.at(t >> 4 & 15u) += weight * static_cast<float>(t >> 16 & 255u);
  }
  return covers;
}

} // namespace meridian
