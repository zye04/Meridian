#include <meridian/geometry/stray.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace meridian {
namespace {

// The nearest place of a triangle (Ericson, Real-Time Collision Detection, 5.1.5).
float squaredTo(Vec3 p, Vec3 a, Vec3 b, Vec3 c) {
  const Vec3 ab = b - a, ac = c - a, ap = p - a;
  const auto to = [&](Vec3 q) { return dot(p - q, p - q); };
  const float d1 = dot(ab, ap), d2 = dot(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f) {
    return to(a);
  }
  const Vec3 bp = p - b;
  const float d3 = dot(ab, bp), d4 = dot(ac, bp);
  if (d3 >= 0.0f && d4 <= d3) {
    return to(b);
  }
  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
    return to(a + ab * (d1 / (d1 - d3)));
  }
  const Vec3 cp = p - c;
  const float d5 = dot(ab, cp), d6 = dot(ac, cp);
  if (d6 >= 0.0f && d5 <= d6) {
    return to(c);
  }
  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
    return to(a + ac * (d2 / (d2 - d6)));
  }
  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
    return to(b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6))));
  }
  const float whole = 1.0f / (va + vb + vc);
  return to(a + ab * (vb * whole) + ac * (vc * whole));
}

} // namespace

float strayFrom(std::span<const Vec3> places, std::span<const Vec3> corners, std::span<const uint32_t> triangles) {
  const size_t count = triangles.size() / 3;
  if (places.empty() || count == 0) {
    return 0.0f;
  }
  Vec3 low = corners[triangles[0]], high = low;
  for (const uint32_t i : triangles) {
    const Vec3 p = corners[i];
    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
  }
  // A grid of some triangles a cell; every triangle is in all the cells its box touches.
  const Vec3 size = high - low;
  const float most = std::max({size.x, size.y, size.z, 1e-9f});
  const float cell = most / std::clamp(std::sqrt(static_cast<float>(count) / 6.0f), 1.0f, 96.0f);
  const auto cellsAlong = [&](float s) { return std::max(static_cast<int>(std::ceil(s / cell)), 1); };
  const std::array<int, 3> n{cellsAlong(size.x), cellsAlong(size.y), cellsAlong(size.z)};
  const auto cellOf = [&](Vec3 p) {
    const Vec3 at = (p - low) * (1.0f / cell);
    return std::array{std::clamp(static_cast<int>(at.x), 0, n[0] - 1), std::clamp(static_cast<int>(at.y), 0, n[1] - 1), std::clamp(static_cast<int>(at.z), 0, n[2] - 1)};
  };
  std::vector<std::vector<uint32_t>> cells(static_cast<size_t>(n[0]) * n[1] * n[2]);
  const auto in = [&](int x, int y, int z) -> std::vector<uint32_t> & { return cells[(static_cast<size_t>(z) * n[1] + y) * n[0] + x]; };
  for (uint32_t t = 0; t < count; ++t) {
    const Vec3 a = corners[triangles[3 * t]], b = corners[triangles[3 * t + 1]], c = corners[triangles[3 * t + 2]];
    const auto from = cellOf({std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})});
    const auto last = cellOf({std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})});
    for (int z = from[2]; z <= last[2]; ++z) {
      for (int y = from[1]; y <= last[1]; ++y) {
        for (int x = from[0]; x <= last[0]; ++x) {
          in(x, y, z).push_back(t);
        }
      }
    }
  }
  constexpr size_t kPlaces = 6000; // enough for the last 5 of 1000
  const size_t step = std::max<size_t>(places.size() / kPlaces, 1);
  std::vector<float> off;
  off.reserve(places.size() / step + 1);
  for (size_t i = 0; i < places.size(); i += step) {
    const Vec3 p = places[i];
    // Outside the box, its nearest place first: what is found from there counts from p all the same.
    const Vec3 q{std::clamp(p.x, low.x, high.x), std::clamp(p.y, low.y, high.y), std::clamp(p.z, low.z, high.z)};
    const auto at = cellOf(q);
    float best = 1e30f;
    // Shells of cells around it; what is in shell r + 1 is at least r cells away from q.
    for (int r = 0; r <= std::max({n[0], n[1], n[2]}); ++r) {
      for (int z = std::max(at[2] - r, 0); z <= std::min(at[2] + r, n[2] - 1); ++z) {
        for (int y = std::max(at[1] - r, 0); y <= std::min(at[1] + r, n[1] - 1); ++y) {
          const bool side = std::abs(z - at[2]) == r || std::abs(y - at[1]) == r;
          for (int x = at[0] - r; x <= at[0] + r; x += side || r == 0 ? 1 : 2 * r) {
            if (x < 0 || x >= n[0]) {
              continue;
            }
            for (const uint32_t t : in(x, y, z)) {
              best = std::min(best, squaredTo(p, corners[triangles[3 * t]], corners[triangles[3 * t + 1]], corners[triangles[3 * t + 2]]));
            }
          }
        }
      }
      // Every place of the box is at least as far from p as from q.
      if (best <= static_cast<float>(r) * cell * static_cast<float>(r) * cell) {
        break;
      }
    }
    off.push_back(best);
  }
  const size_t rank = std::min(off.size() * 995 / 1000, off.size() - 1);
  std::ranges::nth_element(off, off.begin() + static_cast<std::ptrdiff_t>(rank));
  return std::sqrt(off[rank]);
}

} // namespace meridian
