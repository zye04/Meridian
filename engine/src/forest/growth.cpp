#include <meridian/forest/growth.h>

#include "../terrain/placed_noise.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace meridian {

using namespace placed;

namespace {

constexpr float kEvery = 1.6f;     // m: one seedling at most in every square so wide
constexpr int32_t kPatch = 10;     // squares: seedlings are sown by patches of 16 m
constexpr float kReach = 0.20f;    // of both crowns' widths together: no two trees stand closer. By how close real ones do
constexpr float kNearest = 1.5f;   // m, at least: over the diagonal of the square metre a tree is named by
constexpr float kWidest = 12.0f;   // m: a crown
constexpr float kLost = 0.12f;     // so many times more are sown where all is closed, for those that give way (measured: covers what the map says within 3 %)
constexpr float kHuddle = 5.0f;    // m: the grid of the noise that makes groups
constexpr float kDeviation = 0.33f; // of noise()

float normal(uint32_t key, uint32_t which) {
  return std::sqrt(-2.0f * std::log(std::max(chance(key, which, 1), 1e-6f))) * std::cos(2.0f * std::numbers::pi_v<float> * chance(key, which, 2));
}
float shareBelow(float normal) { return 0.5f * std::erfc(-normal * std::numbers::sqrt2_v<float> * 0.5f); }

float along(std::span<const float> list, float share) {
  const float at = clamp01(share) * static_cast<float>(list.size() - 1);
  const size_t k = std::min(static_cast<size_t>(at), list.size() - 2);
  return std::lerp(list[k], list[k + 1], at - static_cast<float>(k));
}

float tallest(const TreeLife &life, float over) {
  const auto &tall = life.tall;
  if (over <= tall.front()[0]) {
    return tall.front()[1];
  }
  for (size_t k = 1; k < tall.size(); ++k) {
    if (over < tall[k][0]) {
      return std::lerp(tall[k - 1][1], tall[k][1], (over - tall[k - 1][0]) / (tall[k][0] - tall[k - 1][0]));
    }
  }
  return tall.back()[1];
}

float crownOf(const TreeLife &life, float height) { return life.crown[0] * std::pow(height, life.crown[1]); }

} // namespace

struct TreeGrowth::Seedling {
  float x, z, height, width;
  uint32_t key;
  uint16_t species;
  enum class Fate : uint8_t { Open, Stands, Gives } fate = Fate::Open;
  // No two are the same: keys differ where heights don't.
  bool taller(const Seedling &than) const { return height != than.height ? height > than.height : key != than.key ? key > than.key : x > than.x; }
};

struct TreeGrowth::Patch {
  std::vector<Seedling> seedlings;
};

float TreeGrowth::heightOf(const TreeLife &life, float overTreeline, float size) { return tallest(life, overTreeline) * along(life.sizes, size); }

TreeGrowth::TreeGrowth(StandMap map, const HeightLevels &heights, float treeline, std::span<const TreeSpecies> species, std::span<const int> layers)
    : map_(std::move(map)), heights_(heights), treeline_(treeline) {
  for (size_t s = 0; s < species.size(); ++s) {
    lives_.push_back(*species[s].life);
    seeds_.push_back(mixKeys(static_cast<uint32_t>(layers[s]), 7301));
    const TreeLife &life = lives_.back();
    float sum = 0.0f;
    constexpr int kSteps = 200;
    for (int k = 0; k < kSteps; ++k) {
      sum += std::pow(along(life.sizes, (static_cast<float>(k) + 0.5f) / kSteps), 2.0f * life.crown[1]);
    }
    spreads_.push_back(sum / kSteps * std::exp(2.0f * life.crownVaries * life.crownVaries));
  }
}

// The seedlings of one patch: where the map has a species cover more, more of it are sown.
std::vector<TreeGrowth::Seedling> TreeGrowth::sow(int32_t i, int32_t j) const {
  std::vector<Seedling> sown;
  for (int32_t b = j * kPatch; b < (j + 1) * kPatch; ++b) {
    for (int32_t a = i * kPatch; a < (i + 1) * kPatch; ++a) {
      const uint32_t key = mixKeys(static_cast<uint32_t>(a), static_cast<uint32_t>(b), 7300);
      const float x = (static_cast<float>(a) + chance(key, 1)) * kEvery, z = (static_cast<float>(b) + chance(key, 2)) * kEvery;
      const std::array<float, StandMap::kMost> covers = map_.at(x, z);
      float pick = chance(key, 3), over = 0.0f;
      bool known = false;
      for (size_t s = 0; s < lives_.size(); ++s) {
        if (covers[s] < 0.004f) {
          continue;
        }
        if (!known) {
          over = heights_.at(x, z, 6.0f).height - treeline_;
          known = true;
        }
        const TreeLife &life = lives_[s];
        const float wide = crownOf(life, tallest(life, over)), crown = 0.25f * std::numbers::pi_v<float> * wide * wide * spreads_[s];
        // Crowns that lie by chance cover 1 - exp(-n) of the ground, n times which they would side by side.
        const float group = life.huddle > 0.0f ? std::exp(life.huddle / kDeviation * noise(x / kHuddle, z / kHuddle, seeds_[s] + 2) - 0.5f * life.huddle * life.huddle) : 1.0f;
        const float share = group * -std::log(1.0f - std::min(covers[s], 0.97f)) * (1.0f + kLost * covers[s]) * kEvery * kEvery / crown;
        if (pick >= share) {
          pick -= share;
          continue;
        }
        // Neighbours are of like age: patches of some tens of metres.
        const float age = 0.7071f / kDeviation * (noise(x / 40.0f, z / 40.0f, seeds_[s]) + noise(x / 120.0f, z / 120.0f, seeds_[s] + 1));
        Seedling &one = sown.emplace_back();
        one.x = x;
        one.z = z;
        one.key = key;
        one.species = static_cast<uint16_t>(s);
        one.height = heightOf(life, over, shareBelow(std::sqrt(life.alike) * age + std::sqrt(1.0f - life.alike) * normal(key, 4)));
        one.width = std::min(crownOf(life, one.height) * std::exp(life.crownVaries * normal(key, 5)), kWidest);
        break;
      }
    }
  }
  return sown;
}

std::vector<StandingTree> TreeGrowth::square(float west, float north, float wide) const {
  constexpr float kPatchWide = kEvery * static_cast<float>(kPatch);
  std::unordered_map<uint64_t, Patch> patches;
  const auto patchAt = [&](int32_t i, int32_t j) -> Patch & {
    const uint64_t name = uint64_t{static_cast<uint32_t>(i)} << 32 | static_cast<uint32_t>(j);
    const auto found = patches.find(name);
    return found != patches.end() ? found->second : patches.emplace(name, Patch{sow(i, j)}).first->second;
  };
  const auto patchOf = [](float at) { return static_cast<int32_t>(std::floor(at / kPatchWide)); };
  // Whether a taller one that stands itself is within reach. Each step goes to a taller one, so it ends.
  const auto stands = [&](const auto &again, Seedling &one) -> bool {
    if (one.fate != Seedling::Fate::Open) {
      return one.fate == Seedling::Fate::Stands;
    }
    const float most = std::max(kReach * (one.width + kWidest), kNearest);
    for (int32_t j = patchOf(one.z - most); j <= patchOf(one.z + most); ++j) {
      for (int32_t i = patchOf(one.x - most); i <= patchOf(one.x + most); ++i) {
        for (Seedling &other : patchAt(i, j).seedlings) { // (nodes of an unordered_map stay where they are)
          if (!other.taller(one)) {
            continue;
          }
          const float reach = std::max(kReach * (one.width + other.width), kNearest), dx = other.x - one.x, dz = other.z - one.z;
          if (dx * dx + dz * dz < reach * reach && again(again, other)) {
            one.fate = Seedling::Fate::Gives;
            return false;
          }
        }
      }
    }
    one.fate = Seedling::Fate::Stands;
    return true;
  };
  std::vector<StandingTree> trees;
  for (int32_t j = patchOf(north); j <= patchOf(north + wide); ++j) {
    for (int32_t i = patchOf(west); i <= patchOf(west + wide); ++i) {
      for (Seedling &one : patchAt(i, j).seedlings) {
        if (one.x >= west && one.x < west + wide && one.z >= north && one.z < north + wide && stands(stands, one)) {
          StandingTree &tree = trees.emplace_back();
          tree.x = one.x;
          tree.z = one.z;
          tree.height = static_cast<uint16_t>(std::lround(std::clamp(100.0f * one.height, 1.0f, 65535.0f)));
          tree.width = static_cast<uint16_t>(std::lround(std::clamp(100.0f * one.width, 1.0f, 65535.0f)));
          tree.kind = one.species;
          // How closed the wood is around it: what it looks like hangs on that, and whether it lives.
          constexpr float kAround = 6.0f; // m
          float crowded = 0.0f;
          for (const auto &[dx, dz] : {std::pair{0.0f, 0.0f}, {kAround, 0.0f}, {-kAround, 0.0f}, {0.0f, kAround}, {0.0f, -kAround}}) {
            for (const float cover : map_.at(one.x + dx, one.z + dz)) {
              crowded += 0.2f * cover;
            }
          }
          crowded = clamp01(crowded);
          const TreeLife &life = lives_[one.species];
          tree.crowded = static_cast<uint8_t>(std::lround(255.0f * crowded));
          tree.dead = chance(one.key, 6) < std::lerp(life.dead[0], life.dead[1], crowded) ? 1 : 0;
        }
      }
    }
  }
  return trees;
}

} // namespace meridian
