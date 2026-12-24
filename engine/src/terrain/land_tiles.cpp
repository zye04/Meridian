#include <meridian/terrain/land_tiles.h>

#include <algorithm>
#include <cmath>

namespace meridian {
namespace {

constexpr float kTallest = 40.0f; // no step in rock is as high, m

uint32_t packCell(float along) { return static_cast<uint32_t>(std::lround(std::clamp((along - TileNet::kCellFrom) / TileNet::kCellSpan, 0.0f, 1.0f) * 65535.0f)); }

} // namespace

GroundPoint LandShape::point(float x, float z, float cell, RockFace::Memory &memory) const {
  const float texel = cell / kTexelsPerCell;
  return cover_.at(x, z, heights_, landFrame(heights_, x, z, texel), texel, memory);
}

TileCorner LandShape::corner(float x, float z, float cell, RockFace::Memory &memory, CornerFrom from) const {
  const LandFrame frame = landFrame(heights_, x, z, cell);
  TileCorner corner{0.0f, frame.land, packRockNormal(frame.out)};
  if (from == CornerFrom::OnePoint) {
    corner.height = cover_.at(x, z, heights_, frame, cell, memory).height;
    return corner;
  }
  const auto weight = [](int i) { return std::abs(i) == kMeanReach ? 0.125f : 0.25f; };
  for (int j = -kMeanReach; j <= kMeanReach; ++j) {
    for (int i = -kMeanReach; i <= kMeanReach; ++i) {
      const float step = 2.0f * cell / kTexelsPerCell;
      corner.height += weight(i) * weight(j) * point(x + static_cast<float>(i) * step, z - static_cast<float>(j) * step, cell, memory).height;
    }
  }
  return corner;
}

void TileNet::endAt(float west, float east, float south, float north, float cell) {
  const auto cellAt = [](uint32_t packed) { return static_cast<float>(packed) / 65535.0f * kCellSpan + kCellFrom; };
  std::vector<bool> beyond(vertices.size(), false);
  bool any = false;
  for (size_t i = 0; i < vertices.size(); ++i) {
    Vertex &v = vertices[i];
    const float x = std::clamp(v.x, west, east), z = std::clamp(v.z, -north, -south); // (z runs south)
    if (x != v.x || z != v.z) {
      v.cell = packCell(cellAt(v.cell & 0xFFFFu) + (x - v.x) / cell) | packCell(cellAt(v.cell >> 16) - (z - v.z) / cell) << 16;
      v.x = x;
      v.z = z;
      beyond[i] = any = true;
    }
  }
  if (!any) {
    return;
  }
  // What has no width left goes.
  size_t kept = 0;
  for (size_t t = 0; t < indices.size(); t += 3) {
    if (!(beyond[indices[t]] && beyond[indices[t + 1]] && beyond[indices[t + 2]])) {
      std::copy_n(indices.begin() + static_cast<ptrdiff_t>(t), 3, indices.begin() + static_cast<ptrdiff_t>(kept));
      kept += 3;
    }
  }
  indices.resize(kept);
}

bool TileNet::makePlain(std::span<const TileCorner> corners, float base, float cell) {
  const auto at = [&](int i, int j) -> const TileCorner & { return corners[static_cast<size_t>(j + kNetAround) * kNetCorners + static_cast<size_t>(i + kNetAround)]; };
  const auto does = [&](int step) {
    const float each = 1.0f / static_cast<float>(step), most = 0.25f * cell;
    for (int j = 0; j <= kTileCells; ++j) {
      for (int i = 0; i <= kTileCells; ++i) {
        const int i0 = std::min(i / step * step, kTileCells - step), j0 = std::min(j / step * step, kTileCells - step);
        const float a = static_cast<float>(i - i0) * each, b = static_cast<float>(j - j0) * each;
        const auto between = [&](auto &&of) { return std::lerp(std::lerp(of(at(i0, j0)), of(at(i0 + step, j0)), a), std::lerp(of(at(i0, j0 + step)), of(at(i0 + step, j0 + step)), a), b); };
        const float height = at(i, j).height - between([](const TileCorner &c) { return c.height; }), land = at(i, j).land - between([](const TileCorner &c) { return c.land; });
        if (!(std::abs(height) + std::abs(land) <= most)) { // (no number: no)
          return false;
        }
      }
    }
    return true;
  };
  if (!does(2)) {
    return false;
  }
  const int step = does(4) ? 4 : 2, across = kTileCells / step + 3;
  vertices.clear();
  indices.clear();
  for (int j = 0; j < across; ++j) {
    for (int i = 0; i < across; ++i) {
      // One beyond the tile on every side, under the neighbours.
      const int x = (i - 1) * step, y = (j - 1) * step;
      const bool outer = i == 0 || j == 0 || i == across - 1 || j == across - 1;
      const TileCorner &c = at(x, y);
      const float height = c.height - (outer ? kUnder * cell : 0.0f), east = static_cast<float>(x) * cell, north = static_cast<float>(y) * cell;
      const Vec3 place = Vec3{east, c.land - base, -north} + unpackRockNormal(c.out) * height;
      vertices.push_back({place.x, place.y, place.z, height, packCell(static_cast<float>(x)) | packCell(static_cast<float>(y)) << 16});
      if (i + 1 < across && j + 1 < across) {
        const auto k = static_cast<uint32_t>(j * across + i), above = k + static_cast<uint32_t>(across);
        indices.insert(indices.end(), {k, k + 1, above + 1, k, above + 1, above});
      }
    }
  }
  return true;
}

bool TileNet::make(std::span<const TileCorner> corners, float base, float cell) {
  if (makePlain(corners, base, cell)) {
    return true;
  }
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
        const float height = point.at.z - (outer ? kUnder * cell : 0.0f);
        const Vec3 at = outer ? place(point.at, height) : point.world;
        vertices.push_back({at.x, at.y, at.z, height, packCell(point.at.x / cell) | packCell(point.at.y / cell) << 16});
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
