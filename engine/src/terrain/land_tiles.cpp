#include <meridian/terrain/land_tiles.h>

#include "placed_noise.h"

#include <algorithm>
#include <cmath>

namespace meridian {
namespace {

// The first two must match land_tile.comp.
constexpr float kForward = 1.5f; // rock stands this far before the smooth land, m
constexpr float kSunk = 2.5f;    // and where the land isn't steep, this far behind it
constexpr float kDeepest = 3.0f; // before a wall, a step deeper than this is the land's own edge, left open, m

// How a side wears the scan: a place on it. Must match the sides in rockHit() (ray_hit.glsl).
struct SideWear {
  float u, v;
};
SideWear sideWear(float x, float y, float z, Vec3 n, bool floor) {
  const bool across = std::abs(n.x) > std::abs(n.y);
  if (floor) { // upright sides: the scan stands on them
    return across ? SideWear{y + 0.7f * x, -z} : SideWear{x + 0.7f * y, -z};
  }
  return across ? SideWear{z + 0.7f * x, -y} : SideWear{x, z + 0.7f * y};
}
float sideShare(float facing) { // 0: a front, 1: a side
  const float t = std::clamp((0.65f - facing) / 0.3f, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

} // namespace

RockSource::RockSource(const RockFace &face, const Heightfield &land, const RockWall &wall, std::array<float, 2> steepness) : face_(face), sheet_(land, wall, steepness) {
  middle = sheet_.middle;
  along = sheet_.along;
  up = {0.0f, 1.0f, 0.0f};
  out = sheet_.out;
  width = height = RockWall::kSize;
  start_ = dot(middle, along);
}

TileSource::Look RockSource::look(float x, float y) const {
  const RockSheet::Point p = sheet_.at(x, y);
  return {p.depth + kForward, p.bare};
}

std::unique_ptr<TileSource::Reader> RockSource::reader() const {
  struct Rock : Reader {
    explicit Rock(const RockSource &s) : source(s) {}
    Sample at(float x, float y, float cell) override {
      const RockSheet::Point land = source.sheet_.at(x, y);
      Sample out{land.depth - kSunk, land.bare, source.face_.meanColour(), 1.0f};
      if (land.bare > 0.001f) {
        const Vec3 there = source.middle + source.along * x + source.out * land.depth;
        const std::array<float, 2> dip = source.face_.dip();
        RockFace::Tilt tilt;
        tilt.along = dip[0] * source.along.x + dip[1] * source.along.z;
        tilt.there = dip[0] * there.x + dip[1] * there.z - tilt.along * (source.start_ + x);
        const RockPoint rock = source.face_.at(source.start_ + x, source.middle.y + y, tilt, cell, memory);
        // Never so far back that the smooth land comes through.
        const float back = 1.35f + rock.depth, held = back > 0.2f ? rock.depth : -1.15f - 0.2f * std::exp(5.0f * back - 1.0f);
        out.depth += land.bare * (kSunk + kForward + held);
        out.colour = rock.colour;
        out.shade = rock.shade;
      }
      return out;
    }
    const RockSource &source;
    RockFace::Memory memory;
  };
  return std::make_unique<Rock>(*this);
}

GroundSource::GroundSource(const GroundCover &cover, const Heightfield &land, float reach) : cover_(cover), land_(land) {
  along = {1.0f, 0.0f, 0.0f};
  up = {0.0f, 0.0f, -1.0f};
  out = {0.0f, 1.0f, 0.0f};
  width = static_cast<float>(land.width - 8) * land.spacing;
  height = static_cast<float>(land.height - 8) * land.spacing;
  range = reach;
  floor = true;
}

TileSource::Look GroundSource::look(float x, float y) const {
  const float steepness = cover_.causes(x, -y).steepness;
  return {land_.heightAt(x, -y), steepness > cover_.rockSteepness()[1] + 4.0f ? 0.0f : 1.0f}; // walls stand before it
}

std::unique_ptr<TileSource::Reader> GroundSource::reader() const {
  struct Ground : Reader {
    explicit Ground(const GroundSource &s) : source(s) {}
    Sample at(float x, float y, float cell) override {
      const Heightfield &land = source.land_;
      const float z = -y, u = x / land.spacing + 0.5f * static_cast<float>(land.width - 1), v = z / land.spacing + 0.5f * static_cast<float>(land.height - 1);
      const auto i = static_cast<int64_t>(std::floor(u)), j = static_cast<int64_t>(std::floor(v));
      if (i != column || j != row) {
        column = i;
        row = j;
        for (int b = 0; b < 4; ++b) {
          for (int a = 0; a < 4; ++a) {
            corners[static_cast<size_t>(b * 4 + a)] = land.sample(i + a - 1, j + b - 1);
          }
        }
      }
      const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
      const auto weights = [](float t) {
        const float s = 1 - t;
        return std::array<float, 4>{s * s * s / 6, (3 * t * t * t - 6 * t * t + 4) / 6, (3 * s * s * s - 6 * s * s + 4) / 6, t * t * t / 6};
      };
      const std::array<float, 4> wx = weights(a), wy = weights(b);
      float smooth = 0.0f;
      for (size_t k = 0; k < 16; ++k) {
        smooth += wx[k & 3] * wy[k >> 2] * corners[k];
      }
      // Never under the land as the far view draws it, straight between its samples.
      const float straight = std::lerp(std::lerp(corners[5], corners[6], a), std::lerp(corners[9], corners[10], a), b);
      const float apart = smooth - straight, over = straight + 0.5f * (apart + std::sqrt(apart * apart + 0.0016f)) + 0.01f;
      const GroundPoint ground = source.cover_.at(x, z, over, cell);
      return {over + ground.height, 1.0f, ground.colour, ground.shade};
    }
    const GroundSource &source;
    int64_t column = INT64_MIN, row = 0;
    std::array<float, 16> corners{};
  };
  return std::make_unique<Ground>(*this);
}

bool TileNet::make(std::span<const float> corners, const TileSource &source, float x0, float y0, float base, float cell, bool worn) {
  const auto depth = [&](int i, int j) { return corners[static_cast<size_t>(j) * kNetCorners + i]; };
  const auto has = [&](int i, int j) { return depth(i, j) > 0.5f * kNothing; };
  const float deepest = source.floor ? std::max(kDeepest, 40.0f * cell) : kDeepest; // from afar the land itself goes on over any step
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
      const bool whole = has(i, j) && has(i + 1, j) && has(i, j + 1) && has(i + 1, j + 1);
      column = {0, 0, static_cast<uint32_t>(points_.size())};
      if (!whole || !(high - low <= deepest)) {
        continue;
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
        points_.push_back({Vec3{(static_cast<float>(i - kNetAround) + in.x) * cell, (static_cast<float>(j - kNetAround) + in.y) * cell, bottom + in.z * cell}, {}, column.count > 4});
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
      if (!has(i, j)) {
        continue;
      }
      const int k = static_cast<int>(std::floor(here / cell));
      face4(point(i - 1, j - 1, k), point(i, j - 1, k), point(i, j, k), point(i - 1, j, k), false);
      // The edge to the right, at every level between the two depths; then the one above.
      const auto between = [&](float there, auto &&make) {
        if (there > 0.5f * kNothing && std::abs(here - there) <= deepest) {
          const int last = static_cast<int>(std::floor(std::max(here, there) / cell));
          for (int level = static_cast<int>(std::floor(std::min(here, there) / cell)) + 1; level <= last; ++level) {
            make(level);
          }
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
  for (const auto &f : faces_) {
    const Vec3 n = cross(points_[f[2]].at - points_[f[0]].at, points_[f[3]].at - points_[f[1]].at);
    for (const uint32_t p : f) {
      points_[p].normal = points_[p].normal + n;
    }
  }
  for (Point &p : points_) {
    const float size = length(p.normal);
    p.normal = size > 0.0f ? p.normal * (1.0f / size) : Vec3{0.0f, 0.0f, 1.0f};
    // The scan's relief on the sides; the fronts have theirs in the depths.
    if (const float share = worn ? sideShare(p.normal.z) : 0.0f; share > 0.0f) {
      const SideWear w = sideWear(x0 + p.at.x, y0 + p.at.y, p.at.z, p.normal, source.floor);
      p.at = p.at + p.normal * (share * source.sides().at(w.u, w.v, cell).height);
    }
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
        const float depth = point.at.z - base - (outer ? kUnder * cell : 0.0f);
        const Vec3 place = source.along * point.at.x + source.up * point.at.y + source.out * depth;
        vertices.push_back({place.x, place.y, place.z, packRockNormal(source.along * point.normal.x + source.up * point.normal.y + source.out * point.normal.z)});
      }
    }
    // Cut along the shorter diagonal.
    const auto apart = [&](int a, int b) {
      const Vec3 d = points_[f[a]].at - points_[f[b]].at;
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
