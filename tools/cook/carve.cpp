#include "carve.h"

#include "../../engine/src/terrain/placed_noise.h"

#include <meridian/terrain/rock.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace meridian::cook {
namespace {

using namespace placed;

struct Grid {
  int width = 0, height = 0;
  float spacing = 1.0f;
  std::vector<float> v;
  size_t at(int i, int j) const { return static_cast<size_t>(std::clamp(j, 0, height - 1)) * static_cast<size_t>(width) + static_cast<size_t>(std::clamp(i, 0, width - 1)); }
  float operator()(int i, int j) const { return v[at(i, j)]; }
  float x(int i) const { return (static_cast<float>(i) - 0.5f * static_cast<float>(width - 1)) * spacing; }
  float z(int j) const { return (static_cast<float>(j) - 0.5f * static_cast<float>(height - 1)) * spacing; }
  // How steep it is over `reach` samples to each side, as a tangent.
  float slope(int i, int j, int reach) const {
    const float by = 1.0f / (2.0f * static_cast<float>(reach) * spacing);
    return std::hypot((*this)(i + reach, j) - (*this)(i - reach, j), (*this)(i, j + reach) - (*this)(i, j - reach)) * by;
  }
};

template <typename Work> void each(const Grid &grid, Work &&work) {
  inParallel(grid.height, [&](int j) {
    for (int i = 0; i < grid.width; ++i) {
      work(i, j);
    }
  });
}

float tangent(float degrees) { return std::tan(degrees / 57.29578f); }

// Every place's number, the highest first.
std::vector<uint32_t> downhill(const std::vector<float> &heights) {
  constexpr uint32_t kLevels = 1u << 20;
  const auto [least, most] = std::ranges::minmax(heights);
  const float by = static_cast<float>(kLevels - 1) / std::max(most - least, 1.0f);
  const auto level = [&](float h) { return kLevels - 1 - static_cast<uint32_t>((h - least) * by); };
  std::vector<uint32_t> start(kLevels + 1, 0), order(heights.size());
  for (const float h : heights) {
    ++start[level(h) + 1];
  }
  std::partial_sum(start.begin(), start.end(), start.begin());
  for (size_t k = 0; k < heights.size(); ++k) {
    order[start[level(heights[k])]++] = static_cast<uint32_t>(k);
  }
  return order;
}

// Water and what slides with it, `runs` times over the land.
void runWater(Grid &land, int runs) {
  const std::vector<float> before = land.v;
  // Rock is never even: what the first water follows.
  each(land, [&](int i, int j) {
    const float steep = smooth(tangent(24.0f), tangent(42.0f), land.slope(i, j, 3)), x = land.x(i), z = land.z(j);
    if (steep > 0.0f) {
      const size_t k = land.at(i, j);
      land.v[k] = before[k] + steep * (1.1f * layers(x / 34.0f, z / 34.0f, 901, 4, 0.55f) - 0.5f * std::abs(noise(x / 15.0f, z / 15.0f, 905)));
    }
  });
  const int w = land.width;
  const std::array<int, 8> aside{1, -1, w, -w, w + 1, w - 1, -w + 1, -w - 1};
  std::vector<float> area(land.v.size()), load(land.v.size()), next(land.v.size());
  for (int run = 0; run < runs; ++run) {
    const std::vector<uint32_t> order = downhill(land.v);
    std::ranges::fill(area, land.spacing * land.spacing);
    std::ranges::fill(load, 0.0f);
    for (const uint32_t k : order) {
      const int i = static_cast<int>(k) % w, j = static_cast<int>(k) / w;
      if (i < 1 || j < 1 || i >= w - 1 || j >= land.height - 1) {
        continue;
      }
      float steepest = 0.0f, liked = 0.0f;
      size_t to = k;
      for (size_t n = 0; n < 8; ++n) {
        const size_t there = static_cast<size_t>(static_cast<int64_t>(k) + aside[n]);
        const float fall = (land.v[k] - land.v[there]) / (land.spacing * (n < 4 ? 1.0f : 1.41421f));
        steepest = std::max(steepest, fall);
        // Mostly the steepest way, not always the same: else it ran along the grid.
        const float likes = fall * (0.55f + chance(k, static_cast<uint32_t>(run * 8) + static_cast<uint32_t>(n), 903));
        if (fall > 0.0f && likes > liked) {
          liked = likes;
          to = there;
        }
      }
      if (to == k) { // a pit: what comes stays
        land.v[k] += std::min(load[k], 0.4f);
        continue;
      }
      // It cuts where it is steep, more the more there is of it; and never deeper than some metres.
      const float reach = steepest * land.spacing, cuts = smooth(tangent(22.0f), tangent(36.0f), steepest);
      float cut = std::min({0.0050f * std::pow(area[k], 0.45f) * steepest * cuts, 0.4f * reach, std::max(6.0f + land.v[k] - before[k], 0.0f)});
      // Where it gets flat it lets go of what it brought.
      const float rests = 0.10f * (1.0f - smooth(tangent(14.0f), tangent(33.0f), steepest));
      const float laid = std::min(load[k] * rests, 0.10f);
      land.v[k] += laid - cut;
      area[to] += area[k];
      load[to] += load[k] - laid + cut;
    }
    // Sides fall in: what was cut or laid spreads a little.
    inParallel(land.height, [&](int j) {
      for (int i = 0; i < w; ++i) {
        const auto off = [&](int a, int b) { const size_t k = land.at(a, b); return land.v[k] - before[k]; };
        const float here = off(i, j), around = 0.25f * (off(i + 1, j) + off(i - 1, j) + off(i, j + 1) + off(i, j - 1));
        next[land.at(i, j)] = before[land.at(i, j)] + std::lerp(here, around, 0.18f);
      }
    });
    std::swap(land.v, next);
  }
}

// How far a height moves up or down so that massive beds get steep and thin ones flat: by the
// height across the beds, every `kStep` m.
struct Ledges {
  static constexpr float kStep = 0.25f;
  float bottom = 0.0f;
  std::vector<float> moves;
  explicit Ledges(const RockFace &rock) : bottom(rock.bottom()) {
    const auto count = static_cast<size_t>((rock.top() - rock.bottom()) / kStep);
    std::vector<float> hard(count, 0.0f);
    const std::vector<std::array<float, 8>> beds = rock.bedTable();
    size_t bed = 0;
    for (size_t k = 0; k < count; ++k) {
      const float s = bottom + (static_cast<float>(k) + 0.5f) * kStep;
      while (bed + 1 < beds.size() && beds[bed + 1][0] <= s) {
        ++bed;
      }
      hard[k] = beds[bed][1] >= rock.recipe().massiveBed[0] ? 1.0f : beds[bed][3] > 0.5f ? 0.0f : 0.35f;
    }
    const auto blurred = [&](const std::vector<float> &from, float metres) { // two box blurs
      std::vector<float> out = from;
      const auto reach = static_cast<int64_t>(metres / kStep);
      for (int pass = 0; pass < 2; ++pass) {
        std::vector<double> sums(out.size() + 1, 0.0);
        for (size_t k = 0; k < out.size(); ++k) {
          sums[k + 1] = sums[k] + out[k];
        }
        for (int64_t k = 0; k < static_cast<int64_t>(out.size()); ++k) {
          const int64_t a = std::max<int64_t>(k - reach, 0), b = std::min(k + reach + 1, static_cast<int64_t>(out.size()));
          out[static_cast<size_t>(k)] = static_cast<float>((sums[static_cast<size_t>(b)] - sums[static_cast<size_t>(a)]) / static_cast<double>(b - a));
        }
      }
      return out;
    };
    hard = blurred(hard, 0.75f);
    const std::vector<float> usual = blurred(hard, 14.0f);
    moves.resize(count);
    float sum = 0.0f;
    for (size_t k = 0; k < count; ++k) { // up through a hard bed the land rises faster than it did
      sum += std::clamp(2.4f * (hard[k] - usual[k]), -0.72f, 1.6f) * kStep;
      moves[k] = sum;
    }
    const std::vector<float> drift = blurred(moves, 16.0f);
    for (size_t k = 0; k < count; ++k) {
      moves[k] -= drift[k];
    }
  }
  float operator()(float s) const {
    const float at = std::clamp((s - bottom) / kStep - 0.5f, 0.0f, static_cast<float>(moves.size()) - 1.001f);
    const auto k = static_cast<size_t>(at);
    return std::lerp(moves[k], moves[k + 1], at - static_cast<float>(k));
  }
};

} // namespace

Heightfield carveLand(const Heightfield &land, const std::filesystem::path &rock, int runs, float ledges) {
  Grid fine{static_cast<int>(land.width), static_cast<int>(land.height), land.spacing, std::vector<float>(land.samples.size())};
  each(fine, [&](int i, int j) { fine.v[fine.at(i, j)] = land.sample(i, j); });

  // Water on a grid of 2 m.
  const int step = std::max(1, static_cast<int>(std::lround(2.0f / land.spacing)));
  Grid coarse{fine.width / step, fine.height / step, land.spacing * static_cast<float>(step), {}};
  coarse.v.resize(static_cast<size_t>(coarse.width) * static_cast<size_t>(coarse.height));
  each(coarse, [&](int i, int j) {
    float sum = 0.0f;
    for (int b = 0; b < step; ++b) {
      for (int a = 0; a < step; ++a) {
        sum += fine(i * step + a, j * step + b);
      }
    }
    coarse.v[coarse.at(i, j)] = sum / static_cast<float>(step * step);
  });
  std::vector<float> change = coarse.v;
  runWater(coarse, runs);
  double cut = 0.0, laid = 0.0;
  for (size_t k = 0; k < change.size(); ++k) {
    change[k] = coarse.v[k] - change[k];
    (change[k] < 0.0f ? cut : laid) += std::abs(change[k]);
  }
  coarse.v = std::move(change);
  each(fine, [&](int i, int j) {
    const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(step) - 0.5f, v = (static_cast<float>(j) + 0.5f) / static_cast<float>(step) - 0.5f;
    const int a = static_cast<int>(std::floor(u)), b = static_cast<int>(std::floor(v));
    const float s = u - static_cast<float>(a), t = v - static_cast<float>(b);
    fine.v[fine.at(i, j)] += std::lerp(std::lerp(coarse(a, b), coarse(a + 1, b), s), std::lerp(coarse(a, b + 1), coarse(a + 1, b + 1), s), t);
  });

  // The beds.
  const std::unique_ptr<RockFace> face = landRock(land, rock);
  const Ledges moves(*face);
  const std::array<float, 2> dip = face->dip();
  std::vector<float> out(fine.v.size());
  each(fine, [&](int i, int j) {
    const size_t k = fine.at(i, j);
    const float h = fine.v[k], x = fine.x(i), z = fine.z(j);
    const float steep = smooth(tangent(40.0f), tangent(54.0f), fine.slope(i, j, 4));
    // Not everywhere as sharp: walls break off, rubble hides some of the ledges.
    const float bare = std::clamp(0.45f + 1.1f * layers(x / 45.0f, z / 45.0f, 911, 4, 0.6f), 0.0f, 1.0f);
    out[k] = steep > 0.0f ? h + ledges * steep * bare * moves(h - dip[0] * x - dip[1] * z) : h;
  });

  Heightfield result = land; // the same steps between the same bounds: the beds are made from them
  for (size_t k = 0; k < out.size(); ++k) {
    result.samples[k] = static_cast<uint16_t>(std::clamp(std::lround((out[k] - land.minHeight) / land.heightScale), 0l, 65535l));
  }
  const double all = static_cast<double>(coarse.v.size());
  std::printf("%dx%d: %.2f m cut and %.2f m laid on average\n", fine.width, fine.height, cut / all, laid / all);
  return result;
}

} // namespace meridian::cook
