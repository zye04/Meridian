#include <meridian/terrain/rock_tiles.h>

#include "placed_noise.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <thread>

namespace meridian {
namespace {

constexpr float kForward = 1.5f;   // the rock stands this far before the smooth land, m
constexpr float kSunk = 2.5f;      // and where the land isn't steep, this far behind it
constexpr float kLeastBare = 0.02f; // below that share of bare rock there are no triangles
constexpr float kDeepest = 3.0f;   // a step deeper than this is the land's own edge, left open, m

struct Square {
  float x, y, cell; // its lower corner
  uint32_t source = 0;
};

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

// One tile's triangles over depths given at its cells' corners, `kAround` cells beyond it.
class Net {
public:
  static constexpr int kAround = 3, kCells = kRockTileCells + 2 * kAround, kCorners = kCells + 1;
  std::array<float, static_cast<size_t>(kCorners) * kCorners> depth;
  std::array<uint8_t, static_cast<size_t>(kCorners) * kCorners> there;

  struct Point {
    Vec3 at, normal; // x along, y up, z out; from the tile's lower corner, z from the plane
    bool side;
  };
  std::vector<Point> points;
  std::vector<uint32_t> indices;

  void make(float cell, const TileSource &source, float cornerX, float cornerY, bool worn) {
    points.clear();
    faces_.clear();
    indices.clear();
    // Every box the surface goes through gets one point, in the middle of where it does.
    for (int j = 0; j < kCells; ++j) {
      for (int i = 0; i < kCells; ++i) {
        Column &column = columns_[static_cast<size_t>(j) * kCells + i];
        const std::array<float, 4> d{at(i, j), at(i + 1, j), at(i, j + 1), at(i + 1, j + 1)};
        const auto [low, high] = std::ranges::minmax(d);
        const bool whole = has(i, j) && has(i + 1, j) && has(i, j + 1) && has(i + 1, j + 1);
        column = {static_cast<int>(std::floor(low / cell)), 0, static_cast<uint32_t>(points.size())};
        if (!whole || high - low > kDeepest) {
          continue;
        }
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
          points.push_back({Vec3{(static_cast<float>(i - kAround) + in.x) * cell, (static_cast<float>(j - kAround) + in.y) * cell, bottom + in.z * cell}, {}, column.count > 4});
        }
      }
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
        const float here = at(i, j), right = at(i + 1, j), above = at(i, j + 1);
        const int k = static_cast<int>(std::floor(here / cell));
        face4(point(i - 1, j - 1, k), point(i, j - 1, k), point(i, j, k), point(i - 1, j, k), false);
        // The edge to the right, at every level between the two depths; then the one above.
        for (int level = static_cast<int>(std::floor(std::min(here, right) / cell)) + 1; level <= static_cast<int>(std::floor(std::max(here, right) / cell)) && std::abs(here - right) <= kDeepest; ++level) {
          face4(point(i, j - 1, level - 1), point(i, j, level - 1), point(i, j, level), point(i, j - 1, level), here < right);
        }
        for (int level = static_cast<int>(std::floor(std::min(here, above) / cell)) + 1; level <= static_cast<int>(std::floor(std::max(here, above) / cell)) && std::abs(here - above) <= kDeepest; ++level) {
          face4(point(i, j, level - 1), point(i - 1, j, level - 1), point(i - 1, j, level), point(i, j, level), here < above);
        }
      }
    }
    // A side runs in steps of whole cells where it lies across the grid: its points settle
    // between their neighbours, each within a cell of where it began.
    began_.resize(points.size());
    std::ranges::transform(points, began_.begin(), &Point::at);
    for (int pass = 0; pass < 4; ++pass) {
      sums_.assign(points.size(), Sum{});
      for (const auto &f : faces_) {
        for (int c = 0; c < 4; ++c) {
          for (const uint32_t other : {f[(c + 1) & 3], f[(c + 3) & 3]}) {
            sums_[f[c]].at = sums_[f[c]].at + points[other].at;
            sums_[f[c]].weight += 1.0f;
          }
        }
      }
      for (size_t i = 0; i < points.size(); ++i) {
        if (points[i].side && sums_[i].weight > 0.0f) {
          const Vec3 to = sums_[i].at * (1.0f / sums_[i].weight), from = began_[i];
          const float reach = 0.9f * cell;
          points[i].at = {std::clamp(to.x, from.x - reach, from.x + reach), std::clamp(to.y, from.y - reach, from.y + reach), std::clamp(to.z, from.z - reach, from.z + reach)};
        }
      }
    }
    for (const auto &f : faces_) {
      const Vec3 n = cross(points[f[2]].at - points[f[0]].at, points[f[3]].at - points[f[1]].at);
      for (const uint32_t p : f) {
        points[p].normal = points[p].normal + n;
      }
    }
    for (Point &p : points) {
      const float size = length(p.normal);
      p.normal = size > 0.0f ? p.normal * (1.0f / size) : Vec3{0.0f, 0.0f, 1.0f};
      // The scan's relief on the sides; the fronts have theirs in the depths.
      if (const float share = worn ? sideShare(p.normal.z) : 0.0f; share > 0.0f) {
        const SideWear w = sideWear(cornerX + p.at.x, cornerY + p.at.y, p.at.z, p.normal, source.floor);
        p.at = p.at + p.normal * (share * source.sides().at(w.u, w.v, cell).height);
      }
    }
    // The tile's own faces and one cell around it, so that neighbours overlap.
    const float from = -1.01f * cell, to = (static_cast<float>(kRockTileCells) + 1.01f) * cell;
    kept_.assign(points.size(), ~0u);
    std::vector<Point> kept;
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
          kept_[p] = static_cast<uint32_t>(kept.size());
          kept.push_back(points[p]);
        }
      }
      // Cut along the shorter diagonal.
      const auto apart = [&](int a, int b) { const Vec3 d = points[f[a]].at - points[f[b]].at; return dot(d, d); };
      const std::array<uint32_t, 4> q{kept_[f[0]], kept_[f[1]], kept_[f[2]], kept_[f[3]]};
      if (apart(0, 2) <= apart(1, 3)) {
        indices.insert(indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
      } else {
        indices.insert(indices.end(), {q[0], q[1], q[3], q[1], q[2], q[3]});
      }
    }
    points = std::move(kept);
  }

private:
  struct Column {
    int lowest, count;
    uint32_t first;
  };
  struct Sum {
    Vec3 at;
    float weight = 0.0f;
  };
  float at(int i, int j) const { return depth[static_cast<size_t>(j) * kCorners + i]; }
  bool has(int i, int j) const { return there[static_cast<size_t>(j) * kCorners + i] != 0; }
  std::array<Column, static_cast<size_t>(kCells) * kCells> columns_;
  std::vector<std::array<uint32_t, 4>> faces_;
  std::vector<Vec3> began_;
  std::vector<Sum> sums_;
  std::vector<uint32_t> kept_;
};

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

float distanceTo(const TileSource &source, Vec3 point) {
  const Vec3 from = point - source.middle;
  const float x = dot(from, source.along), y = dot(from, source.up);
  const float nx = std::clamp(x, -0.5f * source.width, 0.5f * source.width), ny = std::clamp(y, -0.5f * source.height, 0.5f * source.height);
  return length(Vec3{x - nx, y - ny, dot(from, source.out) - source.look(nx, ny).depth});
}

// The tiles one source asks for around `eye`.
static std::vector<Square> squaresOf(const TileSource &source, Vec3 eye, float finest, float angle) {
  const Vec3 from = eye - source.middle;
  const float ex = dot(from, source.along), ey = dot(from, source.up), ez = dot(from, source.out);
  const float above = std::max(ez - source.look(ex, ey).depth, 0.5f); // over a floor

  // Squares are halved until their cells are as fine as their distance asks for.
  std::vector<Square> open, squares;
  float cell = finest;
  while (cell * kRockTileCells < std::max(source.width, source.height)) {
    cell *= 2;
  }
  open.push_back({-0.5f * cell * kRockTileCells, -0.5f * cell * kRockTileCells, cell});
  while (!open.empty()) {
    const Square s = open.back();
    open.pop_back();
    const float size = s.cell * kRockTileCells;
    if (s.x > 0.5f * source.width || s.x + size < -0.5f * source.width || s.y > 0.5f * source.height || s.y + size < -0.5f * source.height) {
      continue;
    }
    float bare = 0.0f, nearest = 1e9f;
    const auto look = [&](float x, float y) {
      const TileSource::Look p = source.look(x, y);
      bare = std::max(bare, p.bare);
      nearest = std::min(nearest, std::hypot(x - ex, y - ey, p.depth - ez));
    };
    look(std::clamp(ex, s.x, s.x + size), std::clamp(ey, s.y, s.y + size));
    constexpr int kLooks = 8;
    for (int j = 0; j <= kLooks; ++j) {
      for (int i = 0; i <= kLooks; ++i) {
        look(s.x + size * static_cast<float>(i) / kLooks, s.y + size * static_cast<float>(j) / kLooks);
      }
    }
    if (size < 8.0f && bare < kLeastBare) {
      continue; // all of it under the land
    }
    if (nearest > source.range) {
      continue;
    }
    // A floor is seen ever flatter with distance.
    const float seen = source.floor ? 1.3f * std::clamp(std::sqrt(nearest / (3.0f * above)), 1.0f, 2.0f) : 1.0f;
    if (s.cell > finest && s.cell > 1.4f * angle * seen * nearest) { // from 0.7 to 1.4 times what is asked for
      const float half = 0.5f * size;
      for (const auto &[dx, dy] : {std::array{0.0f, 0.0f}, {half, 0.0f}, {0.0f, half}, {half, half}}) {
        open.push_back({s.x + dx, s.y + dy, 0.5f * s.cell});
      }
      continue;
    }
    squares.push_back(s);
  }
  return squares;
}

RockTiles makeRockTiles(std::span<const TileSource *const> sources, Vec3 eye, float finest, float angle) {
  std::vector<std::vector<Square>> asked(sources.size());
  placed::inParallel(static_cast<int>(sources.size()), [&](int i) { asked[static_cast<size_t>(i)] = squaresOf(*sources[static_cast<size_t>(i)], eye, finest, angle); });
  std::vector<Square> squares;
  for (uint32_t i = 0; i < asked.size(); ++i) {
    for (Square &square : asked[i]) {
      square.source = i;
      squares.push_back(square);
    }
  }
  constexpr size_t kTexels = static_cast<size_t>(kRockTileTexels) * kRockTileTexels;
  struct Part {
    RockTiles::Tile tile;
    std::vector<RockTiles::Vertex> vertices;
    std::vector<uint32_t> indices;
  };
  std::vector<Part> parts(squares.size());
  RockTiles out;
  out.texels.resize(squares.size() * kTexels);
  std::atomic<size_t> next = 0;
  const auto work = [&] {
    constexpr int kEach = kRockTexelsPerCell, kAround = kEach * Net::kAround, kWide = kRockTileTexels + 2 * kAround;
    std::vector<float> depth(static_cast<size_t>(kWide) * kWide);
    std::vector<TileSource::Sample> found(depth.size());
    const auto net = std::make_unique<Net>();
    std::unique_ptr<TileSource::Reader> reader;
    uint32_t readerOf = ~0u;
    for (size_t t = next++; t < squares.size(); t = next++) {
      const Square s = squares[t];
      const TileSource &source = *sources[s.source];
      if (s.source != readerOf) {
        reader = source.reader();
        readerOf = s.source;
      }
      const float step = s.cell / kEach;
      const auto at = [&](int i, int j) { return static_cast<size_t>(j + kAround) * kWide + i + kAround; };
      for (int j = -kAround; j < kRockTileTexels + kAround; ++j) {
        for (int i = -kAround; i < kRockTileTexels + kAround; ++i) {
          const bool corner = i % kEach == 0 && j % kEach == 0;
          if (!corner && (std::min(i, j) < -1 || std::max(i, j) > kRockTileTexels)) {
            continue; // around the tile only the triangles' corners are asked for
          }
          const float x = s.x + static_cast<float>(i) * step, y = s.y + static_cast<float>(j) * step;
          const size_t k = at(i, j);
          found[k] = reader->at(x, y, step);
          depth[k] = found[k].depth;
          if (corner) {
            const size_t c = static_cast<size_t>(j / kEach + Net::kAround) * Net::kCorners + static_cast<size_t>(i / kEach + Net::kAround);
            net->depth[c] = depth[k];
            net->there[c] = found[k].bare > kLeastBare;
          }
        }
      }
      net->make(s.cell, source, s.x, s.y, found[at(kRockTileTexels / 2, kRockTileTexels / 2)].shade > 0.0f);
      Part &part = parts[t];
      const float base = depth[at(kRockTileTexels / 2, kRockTileTexels / 2)];
      const Vec3 corner = source.along * s.x + source.up * s.y + source.out * base;
      part.tile = {{double{source.middle.x} + corner.x, double{source.middle.y} + corner.y, double{source.middle.z} + corner.z}, {s.x, s.y, base}, s.cell, s.source, 0, 0, 0, 0};
      for (const Net::Point &p : net->points) {
        const Vec3 place = source.along * p.at.x + source.up * p.at.y + source.out * (p.at.z - base);
        part.vertices.push_back({place.x, place.y, place.z, packRockNormal(source.along * p.normal.x + source.up * p.normal.y + source.out * p.normal.z)});
      }
      part.indices = net->indices;
      for (int j = 0; j < kRockTileTexels; ++j) {
        for (int i = 0; i < kRockTileTexels; ++i) {
          // Beside a step that has triangles of its own the direction comes from the side
          // that is no step; smaller ones are only seen in it.
          const bool plain = found[at(i, j)].shade <= 0.0f; // its sides are no surface of their own
          const auto slope = [&](size_t before, size_t here, size_t after) {
            const float a = (depth[here] - depth[before]) / step, b = (depth[after] - depth[here]) / step;
            const float weightA = 1.0f / (0.1f + a * a * a * a), weightB = 1.0f / (0.1f + b * b * b * b);
            if (plain) {
              return 0.5f * (a + b);
            }
            const float cells = std::max(std::abs(a), std::abs(b)) * step / s.cell;
            return std::lerp(0.5f * (a + b), (a * weightA + b * weightB) / (weightA + weightB), std::clamp(cells - 1.0f, 0.0f, 1.0f));
          };
          const float dx = slope(at(i - 1, j), at(i, j), at(i + 1, j)), dy = slope(at(i, j - 1), at(i, j), at(i, j + 1));
          const TileSource::Sample &p = found[at(i, j)];
          out.texels[t * kTexels + static_cast<size_t>(j) * kRockTileTexels + i] = {packRockColour(p.colour, p.shade), packRockNormal(normalize(source.out - source.along * dx - source.up * dy))};
        }
      }
    }
  };
  {
    std::vector<std::jthread> threads;
    for (unsigned i = 0; i < std::max(2u, std::thread::hardware_concurrency()) - 1; ++i) {
      threads.emplace_back(work);
    }
  }
  // Tiles without triangles go, and their texels with them.
  size_t kept = 0;
  for (size_t t = 0; t < parts.size(); ++t) {
    Part &part = parts[t];
    if (part.indices.empty()) {
      continue;
    }
    part.tile.firstVertex = static_cast<uint32_t>(out.vertices.size());
    part.tile.vertices = static_cast<uint32_t>(part.vertices.size());
    part.tile.firstIndex = static_cast<uint32_t>(out.indices.size());
    part.tile.indices = static_cast<uint32_t>(part.indices.size());
    out.tiles.push_back(part.tile);
    out.vertices.insert(out.vertices.end(), part.vertices.begin(), part.vertices.end());
    out.indices.insert(out.indices.end(), part.indices.begin(), part.indices.end());
    if (kept != t) {
      std::copy_n(out.texels.begin() + static_cast<ptrdiff_t>(t * kTexels), kTexels, out.texels.begin() + static_cast<ptrdiff_t>(kept * kTexels));
    }
    ++kept;
  }
  out.texels.resize(kept * kTexels);
  return out;
}

} // namespace meridian
