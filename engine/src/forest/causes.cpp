#include <meridian/forest/causes.h>

#include "../terrain/placed_noise.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace meridian {

using placed::inParallel;

std::vector<float> summerSun(const std::vector<float> &heights, uint32_t width, uint32_t height, float spacing, float latitude) {
  constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;
  constexpr float kOver = 0.5f; // m: land less than this over a ray's way shades nothing (heights have steps)
  struct Hour {
    float x, up, z;
  };
  std::vector<Hour> hours;
  float level = 0.0f;
  const float d = 17.0f * kDegree, l = latitude * kDegree; // the middle of summer's half
  for (int hour = -7; hour <= 7; ++hour) {
    const float w = 15.0f * static_cast<float>(hour) * kDegree, up = std::sin(l) * std::sin(d) + std::cos(l) * std::cos(d) * std::cos(w);
    if (up > 0.05f) {
      hours.push_back({-std::cos(d) * std::sin(w), up, std::sin(l) * std::cos(d) * std::cos(w) - std::cos(l) * std::sin(d)}); // x east, z south
      level += up;
    }
  }
  const float highest = *std::ranges::max_element(heights);
  const auto w = static_cast<int>(width), h = static_cast<int>(height);
  const auto of = [&](int i, int j) { return heights[static_cast<size_t>(std::clamp(j, 0, h - 1)) * width + static_cast<size_t>(std::clamp(i, 0, w - 1))]; };
  std::vector<float> sun(heights.size());
  inParallel(h, [&](int j) {
    for (int i = 0; i < w; ++i) {
      const float here = of(i, j), riseX = (of(i + 1, j) - of(i - 1, j)) / (2.0f * spacing), riseZ = (of(i, j + 1) - of(i, j - 1)) / (2.0f * spacing);
      const float by = 1.0f / std::sqrt(1.0f + riseX * riseX + riseZ * riseZ);
      float sum = 0.0f;
      for (const Hour &at : hours) {
        const float falls = (at.up - riseX * at.x - riseZ * at.z) * by;
        if (falls <= 0.0f) {
          continue;
        }
        // Towards the sun over the land, in steps that grow with the way's height over it.
        const float flat = std::hypot(at.x, at.z), climbs = at.up / flat, stepX = at.x / flat / spacing, stepZ = at.z / flat / spacing;
        bool shaded = false;
        for (float go = 1.5f * spacing;;) {
          const float a = static_cast<float>(i) + go * stepX, b = static_cast<float>(j) + go * stepZ, way = here + go * climbs;
          if (a < 0.0f || b < 0.0f || a >= static_cast<float>(w - 1) || b >= static_cast<float>(h - 1) || way > highest) {
            break;
          }
          const auto m = static_cast<size_t>(a), n = static_cast<size_t>(b);
          const float u = a - static_cast<float>(m), v = b - static_cast<float>(n);
          const float *const at4 = &heights[n * width + m];
          const float land = std::lerp(std::lerp(at4[0], at4[1], u), std::lerp(at4[width], at4[width + 1], u), v);
          if (land > way + kOver) {
            shaded = true;
            break;
          }
          go += std::clamp(0.6f * (way - land), spacing, 10.0f * spacing);
        }
        sum += shaded ? 0.0f : falls;
      }
      sun[static_cast<size_t>(j) * width + static_cast<size_t>(i)] = sum / std::max(level, 1e-3f);
    }
  });
  return sun;
}

CauseMaps treeCauses(const Land &land) {
  const Heightfield &field = land.heights();
  const HeightLevels &heights = land.levels();
  const GroundCover &cover = land.cover();
  const float treeline = land.place().habitat.treeline;
  CauseMaps maps;
  maps.width = static_cast<uint32_t>(field.spacing * static_cast<float>(field.width) / CauseMaps::kSpacing);
  maps.height = static_cast<uint32_t>(field.spacing * static_cast<float>(field.height) / CauseMaps::kSpacing);
  const size_t all = size_t{maps.width} * maps.height;
  for (std::vector<float> &map : maps.of) {
    map.resize(all);
  }
  const auto map = [&](TreeCause cause) -> std::vector<float> & { return maps.of.at(static_cast<size_t>(cause)); };
  std::vector<float> smooth(all);
  inParallel(static_cast<int>(maps.height), [&](int row) {
    const auto j = static_cast<uint32_t>(row);
    const float z = maps.z(j);
    for (uint32_t i = 0; i < maps.width; ++i) {
      const size_t k = size_t{j} * maps.width + i;
      const float x = maps.x(i);
      const HeightLevels::Point here = heights.at(x, z, 12.0f);
      const GroundCover::Causes causes = cover.causes(x, z);
      smooth[k] = heights.at(x, z, 6.0f).height;
      map(TreeCause::Height)[k] = smooth[k] - treeline;
      map(TreeCause::Steepness)[k] = 57.29578f * std::atan(std::hypot(here.riseX, here.riseZ));
      map(TreeCause::Water)[k] = causes.water;
      map(TreeCause::Stream)[k] = causes.stream;
      map(TreeCause::Rubble)[k] = causes.debris;
      map(TreeCause::Rise)[k] = heights.at(x, z, 32.0f).height - heights.at(x, z, 150.0f).height;
    }
  });
  map(TreeCause::Sun) = summerSun(smooth, maps.width, maps.height, CauseMaps::kSpacing, land.place().habitat.latitude);
  return maps;
}

} // namespace meridian
