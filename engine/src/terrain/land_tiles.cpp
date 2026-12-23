#include <meridian/terrain/land_tiles.h>

#include <algorithm>
#include <cmath>

namespace meridian {
namespace {

constexpr float kTallest = 40.0f; // no step in rock is as high, m

} // namespace

GroundPoint LandShape::point(float x, float z, float cell, RockFace::Memory &memory) const {
  const float texel = cell / kTexelsPerCell;
  return cover_.at(x, z, heights_, landFrame(heights_, x, z, texel), texel, memory);
}

TileCorner LandShape::corner(float x, float z, float cell, RockFace::Memory &memory) const {
  const LandFrame frame = landFrame(heights_, x, z, cell);
  TileCorner corner{0.0f, frame.land, packRockNormal(frame.out)};
  const auto weight = [](int i) { return std::abs(i) == kMeanReach ? 0.125f : 0.25f; };
  for (int j = -kMeanReach; j <= kMeanReach; ++j) {
    for (int i = -kMeanReach; i <= kMeanReach; ++i) {
      const float step = 2.0f * cell / kTexelsPerCell;
      corner.height += weight(i) * weight(j) * point(x + static_cast<float>(i) * step, z - static_cast<float>(j) * step, cell, memory).height;
    }
  }
  return corner;
}

bool TileNet::make(std::span<const TileCorner> corners, float base, float cell) {
  const auto depth = [&](int i, int j) { return corners[static_cast<size_t>(j) * kNetCorners + i].height; };
  columns_.resize(static_cast<size_t>(kCells) * kCells);
  points_.clear();
  vertices.clear();
  faces_.clear();
  indices.clear();
  // Every box the surface goes through gets one point, in the middle of where it does.
  for (int j = 0; j < kCells; ++j) {
    for (int i = 0; i < kCells; ++i) {
      Column &column = columns_[static_cast<size_t>(j) * kCells + i];
      const std::array<float, 4> d{depth(i, j), depth(i + 1, j), depth(i, j + 1), depth(i + 1, j + 1)};
      const auto [low, high] = std::ranges::minmax(d);
      column = {0, 0, static_cast<uint32_t>(points_.size())};
      if (!(high - low < kTallest)) {
        return false; // no number, or none that rock has
      }
      column.lowest = static_cast<int>(std::floor(low / cell));
      column.count = static_cast<int>(std::floor(high / cell)) - column.lowest + 1;
      for (int k = column.lowest; k < column.lowest + column.count; ++k) {
        const float bottom = static_cast<float>(k) * cell, top = bottom + cell;
        Vec3 sum;
        float crossings = 0.0f;
        const auto cross = [&](float x, float y, float z) {
          sum = sum + Vec3{x, y, z};
          crossings += 1.0f;
        };
        for (int c = 0; c < 4; ++c) {
          if (d[c] >= bottom && d[c] < top) {
            cross(static_cast<float>(c & 1), static_cast<float>(c >> 1), (d[c] - bottom) / cell);
          }
        }
        constexpr std::array<std::array<int, 2>, 4> kEdges{{{0, 1}, {2, 3}, {0, 2}, {1, 3}}};
        for (const float level : {bottom, top}) {
          for (const auto &[a, b] : kEdges) {
            if ((d[a] > level) != (d[b] > level)) {
              const float t = (level - d[a]) / (d[b] - d[a]);
              cross(std::lerp(static_cast<float>(a & 1), static_cast<float>(b & 1), t), std::lerp(static_cast<float>(a >> 1), static_cast<float>(b >> 1), t), (level - bottom) / cell);
            }
          }
        }
        const Vec3 in = crossings > 0.0f ? sum * (1.0f / crossings) : Vec3{0.5f, 0.5f, 0.5f};
        points_.push_back({Vec3{(static_cast<float>(i - kNetAround) + in.x) * cell, (static_cast<float>(j - kNetAround) + in.y) * cell, bottom + in.z * cell}, {}, {}, column.count > 4});
      }
    }
  }
  if (points_.size() > kMostPoints) {
    return false;
  }
  // Four boxes around every edge the surface cuts make a face.
  const auto point = [&](int i, int j, int k) -> int64_t {
    const Column &column = columns_[static_cast<size_t>(j) * kCells + i];
    return k >= column.lowest && k < column.lowest + column.count ? int64_t{column.first} + k - column.lowest : -1;
  };
  const auto face4 = [&](int64_t a, int64_t b, int64_t c, int64_t d, bool turned) {
    if (a < 0 || b < 0 || c < 0 || d < 0) {
      return;
    }
    if (turned) {
      std::swap(b, d);
    }
    faces_.push_back({static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<uint32_t>(c), static_cast<uint32_t>(d)});
  };
  for (int j = 1; j < kCells; ++j) {
    for (int i = 1; i < kCells; ++i) {
      const float here = depth(i, j), right = depth(i + 1, j), above = depth(i, j + 1);
      const int k = static_cast<int>(std::floor(here / cell));
      face4(point(i - 1, j - 1, k), point(i, j - 1, k), point(i, j, k), point(i - 1, j, k), false);
      // The edge to the right, at every level between the two depths; then the one above.
      const auto between = [&](float there, auto &&make) {
        const int last = static_cast<int>(std::floor(std::max(here, there) / cell));
        for (int level = static_cast<int>(std::floor(std::min(here, there) / cell)) + 1; level <= last; ++level) {
          make(level);
        }
      };
      between(right, [&](int level) { face4(point(i, j - 1, level - 1), point(i, j, level - 1), point(i, j, level), point(i, j - 1, level), here < right); });
      between(above, [&](int level) { face4(point(i, j, level - 1), point(i - 1, j, level - 1), point(i - 1, j, level), point(i, j, level), here < above); });
    }
  }
  // A side runs in steps of whole cells where it lies across the grid: its points settle
  // between their neighbours, each within a cell of where it began.
  began_.resize(points_.size());
  std::ranges::transform(points_, began_.begin(), &Point::at);
  for (int pass = 0; pass < kNetPasses; ++pass) {
    sums_.assign(points_.size(), Sum{});
    for (const auto &f : faces_) {
      for (int c = 0; c < 4; ++c) {
        for (const uint32_t other : {f[(c + 1) & 3], f[(c + 3) & 3]}) {
          sums_[f[c]].at = sums_[f[c]].at + points_[other].at;
          sums_[f[c]].weight += 1.0f;
        }
      }
    }
    for (size_t i = 0; i < points_.size(); ++i) {
      if (points_[i].side && sums_[i].weight > 0.0f) {
        const Vec3 to = sums_[i].at * (1.0f / sums_[i].weight), from = began_[i];
        const float reach = 0.9f * cell;
        points_[i].at = {std::clamp(to.x, from.x - reach, from.x + reach), std::clamp(to.y, from.y - reach, from.y + reach), std::clamp(to.z, from.z - reach, from.z + reach)};
      }
    }
  }
  // Onto the land: each point out from where the smooth land is there.
  outs_.resize(corners.size());
  std::ranges::transform(corners, outs_.begin(), [](const TileCorner &c) { return unpackRockNormal(c.out); });
  const auto place = [&](Vec3 at, float height) {
    const float u = std::clamp(at.x / cell + kNetAround, 0.0f, kNetCorners - 1.001f), v = std::clamp(at.y / cell + kNetAround, 0.0f, kNetCorners - 1.001f);
    const auto i = static_cast<size_t>(u), j = static_cast<size_t>(v), k = j * kNetCorners + i;
    const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
    const float land = std::lerp(std::lerp(corners[k].land, corners[k + 1].land, a), std::lerp(corners[k + kNetCorners].land, corners[k + kNetCorners + 1].land, a), b);
    const Vec3 out = normalize((outs_[k] * (1 - a) + outs_[k + 1] * a) * (1 - b) + (outs_[k + kNetCorners] * (1 - a) + outs_[k + kNetCorners + 1] * a) * b);
    return Vec3{at.x, land - base, -at.y} + out * height;
  };
  for (Point &p : points_) {
    p.world = place(p.at, p.at.z);
  }
  for (const auto &f : faces_) {
    const Vec3 n = cross(points_[f[2]].world - points_[f[0]].world, points_[f[3]].world - points_[f[1]].world);
    for (const uint32_t p : f) {
      points_[p].normal = points_[p].normal + n;
    }
  }
  for (Point &p : points_) {
    const float size = length(p.normal);
    p.normal = size > 0.0f ? p.normal * (1.0f / size) : Vec3{0.0f, 1.0f, 0.0f};
  }
  // The tile's own faces and two cells around it, the outer ones under the neighbours.
  const float size = static_cast<float>(kTileCells) * cell, from = -2.01f * cell, to = size + 2.01f * cell;
  kept_.assign(points_.size(), ~0u);
  for (const auto &f : faces_) {
    bool in = true;
    for (const uint32_t p : f) {
      in = in && began_[p].x >= from && began_[p].x <= to && began_[p].y >= from && began_[p].y <= to;
    }
    if (!in) {
      continue;
    }
    for (const uint32_t p : f) {
      if (kept_[p] == ~0u) {
        kept_[p] = static_cast<uint32_t>(vertices.size());
        const Point &point = points_[p];
        const Vec3 began = began_[p];
        const bool outer = std::min(began.x, began.y) < -1.0f * cell || std::max(began.x, began.y) > size + cell;
        const Vec3 at = outer ? place(point.at, point.at.z - kUnder * cell) : point.world;
        const auto pack = [&](float along) { return static_cast<uint32_t>(std::lround(std::clamp((along / cell - kCellFrom) / kCellSpan, 0.0f, 1.0f) * 65535.0f)); };
        vertices.push_back({at.x, at.y, at.z, packRockNormal(point.normal), pack(point.at.x) | pack(point.at.y) << 16});
      }
    }
    // Cut along the shorter diagonal.
    const auto apart = [&](int a, int b) {
      const Vec3 d = points_[f[a]].world - points_[f[b]].world;
      return dot(d, d);
    };
    const std::array<uint32_t, 4> q{kept_[f[0]], kept_[f[1]], kept_[f[2]], kept_[f[3]]};
    if (apart(0, 2) <= apart(1, 3)) {
      indices.insert(indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    } else {
      indices.insert(indices.end(), {q[0], q[1], q[3], q[1], q[2], q[3]});
    }
  }
  return true;
}

} // namespace meridian
