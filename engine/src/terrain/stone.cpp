#include <meridian/terrain/stone.h>

#include "placed_noise.h"

#include <cmath>
#include <iterator>
#include <stdexcept>

namespace meridian {
namespace {

using namespace placed;

Vec3 unit(Vec3 v) { return v * (1.0f / std::max(length(v), 1e-9f)); }

// How far a place is outside one stone.
class Shape {
public:
  Shape(const RockFace &rock, uint32_t seed) : rock_(rock), seed_(seed) {
    const auto lucky = [&](uint32_t k) { return chance(seed, k, 900); };
    const auto between = [&](uint32_t k, float a, float b) { return a + (b - a) * lucky(k); };
    // Slabs, blocks and shards.
    const float kind = lucky(1);
    half_ = {0.5f, 0.5f * (kind < 0.4f ? between(2, 0.24f, 0.40f) : between(2, 0.45f, 0.80f)), 0.5f * between(3, 0.55f, 0.95f)};
    round_ = between(4, 0.006f, 0.018f);
    const auto plane = [&](Vec3 normal, float share) {
      normal = unit(normal);
      const float reach = std::abs(normal.x) * half_.x + std::abs(normal.y) * half_.y + std::abs(normal.z) * half_.z;
      planes_.push_back({normal, reach * share});
    };
    // Bedding planes are even, cracks less so.
    for (int side = 0; side < 6; ++side) {
      const int axis = side / 2;
      const float to = side % 2 ? -1.0f : 1.0f, lean = axis == 1 ? 0.05f : 0.16f;
      const auto k = static_cast<uint32_t>(20 + side * 4);
      Vec3 n{lean * bell(seed, k, 1), lean * bell(seed, k, 2), lean * bell(seed, k, 3)};
      (axis == 0 ? n.x : axis == 1 ? n.y : n.z) = to;
      n = unit(n);
      planes_.push_back({n, axis == 0 ? half_.x : axis == 1 ? half_.y : half_.z});
    }
    // However they lean, nothing sticks out further than this.
    for (int side = 0; side < 6; ++side) {
      const float to = side % 2 ? -1.0f : 1.0f;
      planes_.push_back({{side / 2 == 0 ? to : 0.0f, side / 2 == 1 ? to : 0.0f, side / 2 == 2 ? to : 0.0f}, 0.53f});
    }
    const int broken = kind > 0.75f ? 7 : 3 + static_cast<int>(3.0f * lucky(5));
    for (int i = 0; i < broken; ++i) {
      const auto k = static_cast<uint32_t>(60 + i * 8);
      const Vec3 corner{(lucky(k) < 0.5f ? -1.0f : 1.0f) * between(k + 1, 0.3f, 1.0f) / half_.x, (lucky(k + 2) < 0.5f ? -1.0f : 1.0f) * between(k + 3, 0.1f, 0.8f) / half_.y,
                        (lucky(k + 4) < 0.5f ? -1.0f : 1.0f) * between(k + 5, 0.3f, 1.0f) / half_.z};
      plane(corner, between(k + 6, 0.62f, 0.90f));
    }
    for (float y = -0.6f; y < 0.6f;) {
      const auto k = static_cast<uint32_t>(200 + beds_.size() * 3);
      const float thick = 0.03f + 0.16f * lucky(k) * lucky(k + 1);
      beds_.push_back({y, 0.022f * (lucky(k + 2) - 0.6f)});
      y += thick;
    }
    shift_ = {40.0f * lucky(6), 40.0f * lucky(7), 40.0f * lucky(8)};
    const RockRecipe &recipe = rock.recipe();
    const auto pick = [&](const auto &list, uint32_t k) { return vec(list[std::min(static_cast<size_t>(lucky(k) * static_cast<float>(list.size())), list.size() - 1)]); };
    tint_ = times(pick(recipe.bedTints, 9), pick(recipe.groupTints, 10)) * between(11, 0.88f, 1.12f);
  }

  Vec3 half() const { return half_; }

  // The stone as beds, cracks and breaks leave it, and where its nearest side looks.
  float block(Vec3 p, Vec3 *normal = nullptr) const {
    float first = -1e9f, second = -1e9f;
    for (const Plane &plane : planes_) {
      const float d = dot(p, plane.normal) - plane.out;
      if (d > first) {
        second = first;
        first = d;
      } else {
        second = std::max(second, d);
      }
    }
    float sum = 0.0f;
    Vec3 n{};
    for (const Plane &plane : planes_) {
      const float e = std::exp((dot(p, plane.normal) - plane.out - first) / round_);
      sum += e;
      n = n + plane.normal * e;
    }
    if (normal) {
      *normal = unit(n);
    }
    // Edges are chipped where they are sharp.
    const float edge = 1.0f - smooth(0.0f, 0.05f, first - second);
    return first + round_ * std::log(sum) + (edge > 0.0f ? edge * 0.020f * std::max(layered(p * 9.0f, 3) + 0.15f, 0.0f) : 0.0f);
  }

  // With its beds, its hollows and what the scan has. `cell`: nothing finer goes in.
  float outside(Vec3 p, float cell) const {
    Vec3 n;
    const float d = block(p, &n);
    if (d > 0.12f || d < -0.15f) {
      return d;
    }
    const float side = smooth(0.35f, 0.75f, std::sqrt(n.x * n.x + n.z * n.z));
    float out = 0.028f * layered(p * 2.3f + shift_, 2) + 0.008f * layered(p * 8.0f + shift_, 3);
    if (side > 0.0f) {
      const float y = p.y + 0.012f * noise(p.x * 3.0f + shift_.x, p.z * 3.0f + shift_.y, seed_);
      size_t i = beds_.size() - 1;
      while (i > 0 && beds_[i].bottom > y) {
        --i;
      }
      const float from = y - beds_[i].bottom, edge = 0.006f;
      const float back = i > 0 ? std::lerp(beds_[i - 1].back, beds_[i].back, smooth(-edge, edge, from)) : beds_[i].back;
      out += side * (back - 0.007f * (1.0f - smooth(0.0f, 0.010f, std::abs(from))));
    }
    if (cell < 0.05f) {
      scan(p, n, cell, [&](const SurfaceTexel &texel, float weight, bool level) { out += weight * texel.height * (level ? 0.6f : 1.0f); });
    }
    return d - out;
  }

  Vec3 direction(Vec3 p, float step, float cell) const {
    const Vec3 x{step, 0, 0}, y{0, step, 0}, z{0, 0, step};
    return unit({outside(p + x, cell) - outside(p - x, cell), outside(p + y, cell) - outside(p - y, cell), outside(p + z, cell) - outside(p - z, cell)});
  }

  Vec3 colour(Vec3 p, float cell) const {
    Vec3 n, sum{};
    block(p, &n);
    scan(p, n, cell, [&](const SurfaceTexel &texel, float weight, bool) { sum = sum + Vec3{texel.r, texel.g, texel.b} * weight; });
    return times(sum, tint_) * (1.0f + 0.10f * layered(p * 3.0f + shift_, 3));
  }

private:
  struct Plane {
    Vec3 normal;
    float out;
  };
  struct Bed {
    float bottom, back;
  };

  // Noise in space, out of the plane's.
  float layered(Vec3 p, int layers) const {
    float sum = 0.0f, size = 0.5f;
    for (int i = 0; i < layers; ++i) {
      const auto s = seed_ + static_cast<uint32_t>(i) * 17u;
      sum += size * 0.66f * (noise(p.x + 0.7f * p.y, p.z + 3.1f, s) + noise(p.y + 5.3f, p.x - 0.6f * p.z, s + 5) + noise(p.z - 0.5f * p.x, p.y + 0.8f * p.x, s + 9));
      p = p * 2.03f;
      size *= 0.5f;
    }
    return sum;
  }
  // The scan from the side that looks there most, blended between sides.
  template <typename Use> void scan(Vec3 p, Vec3 n, float cell, Use &&use) const {
    const auto much = [](float x) { return x * x * x * x * x * x; };
    float wx = much(n.x), wy = much(n.y), wz = much(n.z);
    const float all = wx + wy + wz;
    wx = wx < 0.03f * all ? 0.0f : wx;
    wy = wy < 0.03f * all ? 0.0f : wy;
    wz = wz < 0.03f * all ? 0.0f : wz;
    const float by = 1.0f / (wx + wy + wz);
    const SurfaceLevels &worn = rock_.worn();
    if (wx > 0.0f) {
      use(worn.at(p.z * (n.x > 0 ? 1.0f : -1.0f) + shift_.x + (n.x > 0 ? 0.0f : 7.7f), shift_.y - p.y, cell), wx * by, false);
    }
    if (wy > 0.0f) { // turned some way: a bedding plane has no beds to follow
      const float a = 6.2831853f * chance(seed_, n.y > 0 ? 12 : 13, 900), c = std::cos(a), s = std::sin(a);
      use(worn.at(p.x * c - p.z * s + shift_.z, p.x * s + p.z * c + shift_.x, cell), wy * by, true);
    }
    if (wz > 0.0f) {
      use(worn.at(p.x * (n.z > 0 ? 1.0f : -1.0f) + shift_.z + (n.z > 0 ? 3.3f : 11.0f), shift_.y - p.y, cell), wz * by, false);
    }
  }

  const RockFace &rock_;
  uint32_t seed_;
  Vec3 half_, shift_, tint_;
  float round_;
  std::vector<Plane> planes_;
  std::vector<Bed> beds_;
};

// The six sides a stone is pictured from: which way it is looked at, and what runs along
// the picture and down it.
struct Side {
  Vec3 out, right, down;
};
constexpr std::array<Side, 6> kSides{{{{1, 0, 0}, {0, 0, -1}, {0, -1, 0}},
                                      {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
                                      {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},
                                      {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
                                      {{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},
                                      {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}}}};
size_t sideOf(Vec3 n) {
  size_t best = 0;
  for (size_t i = 1; i < kSides.size(); ++i) {
    best = dot(n, kSides[i].out) > dot(n, kSides[best].out) ? i : best;
  }
  return best;
}
Vec3 tangentOf(Vec3 normal, const Side &side) { return unit(side.right - normal * dot(normal, side.right)); }

constexpr float kAround = 0.62f; // half of what a stone may fill, m

// Points in the cells the surface passes, moved onto it; four of them around every edge it cuts.
void layMesh(const Shape &shape, int cells, StoneMesh &mesh, std::vector<uint8_t> &sides) {
  // With an empty cell and a half around it: no edge out there is looked at.
  const float around = kAround / (1.0f - 3.0f / static_cast<float>(cells)), cell = 2.0f * around / static_cast<float>(cells);
  const int n = cells + 1;
  std::vector<float> field(static_cast<size_t>(n) * n * n);
  const auto at = [&](int x, int y, int z) -> float & { return field[(static_cast<size_t>(z) * n + y) * n + x]; };
  const auto place = [&](float x, float y, float z) { return Vec3{x * cell - around, y * cell - around, z * cell - around}; };
  inParallel(n, [&](int z) {
    for (int y = 0; y < n; ++y) {
      for (int x = 0; x < n; ++x) {
        at(x, y, z) = shape.outside(place(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)), 0.5f * cell);
      }
    }
  });
  std::vector<int32_t> points(static_cast<size_t>(cells) * cells * cells, -1);
  const auto pointIn = [&](int x, int y, int z) -> int32_t & { return points[(static_cast<size_t>(z) * cells + y) * cells + x]; };
  std::vector<Vec3> positions;
  for (int z = 0; z < cells; ++z) {
    for (int y = 0; y < cells; ++y) {
      for (int x = 0; x < cells; ++x) {
        Vec3 sum{};
        float count = 0.0f;
        for (int a = 0; a < 8; ++a) {
          for (int axis = 0; axis < 3; ++axis) {
            if (a >> axis & 1) {
              continue;
            }
            const int b = a | 1 << axis;
            const std::array<int, 3> pa{x + (a & 1), y + (a >> 1 & 1), z + (a >> 2)}, pb{x + (b & 1), y + (b >> 1 & 1), z + (b >> 2)};
            const float da = at(pa[0], pa[1], pa[2]), db = at(pb[0], pb[1], pb[2]);
            if ((da < 0.0f) != (db < 0.0f)) {
              const float t = da / (da - db);
              std::array<float, 3> p{static_cast<float>(pa[0]), static_cast<float>(pa[1]), static_cast<float>(pa[2])};
              p[static_cast<size_t>(axis)] += t;
              sum = sum + place(p[0], p[1], p[2]);
              count += 1.0f;
            }
          }
        }
        if (count > 0.0f) {
          pointIn(x, y, z) = static_cast<int32_t>(positions.size());
          positions.push_back(sum * (1.0f / count));
        }
      }
    }
  }
  std::vector<Vec3> normals(positions.size()), smoothed(positions.size());
  std::vector<uint8_t> seen(positions.size()); // a bit for every side that sees it: a ledge may hide it from the one it looks to most
  inParallel(static_cast<int>(positions.size() / 64 + 1), [&](int part) {
    for (size_t i = static_cast<size_t>(part) * 64; i < std::min(positions.size(), static_cast<size_t>(part + 1) * 64); ++i) {
      const Vec3 from = positions[i];
      for (int step = 0; step < 3; ++step) {
        const Vec3 way = shape.direction(positions[i], 0.35f * cell, 0.5f * cell);
        const Vec3 to = positions[i] - way * std::clamp(shape.outside(positions[i], 0.5f * cell), -0.5f * cell, 0.5f * cell);
        positions[i] = length(to - from) < 0.75f * cell ? to : positions[i];
      }
      normals[i] = shape.direction(positions[i], 0.6f * cell, 0.5f * cell);
      shape.block(positions[i], &smoothed[i]);
      for (size_t side = 0; side < kSides.size(); ++side) {
        const Vec3 out = kSides[side].out;
        bool free = dot(normals[i], out) > 0.1f;
        for (float t = 0.25f * cell; free && t < 1.3f;) {
          const float d = shape.outside(positions[i] + normals[i] * (0.5f * cell) + out * t, 0.5f * cell);
          free = d > 0.0f;
          t += std::max(0.65f * d, 0.25f * cell);
        }
        seen[i] |= static_cast<uint8_t>(free ? 1u << side : 0u);
      }
    }
  });
  // Each side has its own copy of the points along its border.
  std::array<std::vector<int32_t>, 6> copies;
  copies.fill(std::vector<int32_t>(positions.size(), -1));
  const auto corner = [&](int32_t point, size_t side) {
    int32_t &copy = copies[side][static_cast<size_t>(point)];
    if (copy < 0) {
      copy = static_cast<int32_t>(mesh.vertices.size());
      const Vec3 normal = normals[static_cast<size_t>(point)], tangent = tangentOf(normal, kSides[side]);
      mesh.vertices.push_back({positions[static_cast<size_t>(point)], normal, tangent, dot(cross(normal, tangent), kSides[side].down) < 0.0f ? 1.0f : -1.0f, 0, 0});
      sides.push_back(static_cast<uint8_t>(side));
    }
    return static_cast<uint32_t>(copy);
  };
  const auto triangle = [&](int32_t a, int32_t b, int32_t c) {
    const auto pa = static_cast<size_t>(a), pb = static_cast<size_t>(b), pc = static_cast<size_t>(c);
    const uint32_t free = seen[pa] & seen[pb] & seen[pc], some = seen[pa] | seen[pb] | seen[pc];
    const Vec3 broad = unit(smoothed[pa] + smoothed[pb] + smoothed[pc]), own = unit(normals[pa] + normals[pb] + normals[pc]);
    size_t side = sideOf(broad);
    if (!(free >> side & 1u) || dot(own, kSides[side].out) < 0.3f) { // the one that sees it best
      float best = -1e9f;
      for (size_t k = 0; k < kSides.size(); ++k) {
        const float well = dot(own, kSides[k].out) + 0.2f * dot(broad, kSides[k].out) - (free >> k & 1u ? 0.0f : some >> k & 1u ? 0.5f : 2.0f);
        if (well > best) {
          best = well;
          side = k;
        }
      }
    }
    for (const int32_t p : {a, b, c}) {
      mesh.indices.push_back(corner(p, side));
    }
  };
  for (int z = 1; z < cells; ++z) {
    for (int y = 1; y < cells; ++y) {
      for (int x = 1; x < cells; ++x) {
        const float here = at(x, y, z);
        const auto face = [&](float there, int32_t a, int32_t b, int32_t c, int32_t d) {
          if ((here < 0.0f) == (there < 0.0f)) {
            return;
          }
          if (here < 0.0f) {
            std::swap(b, d);
          }
          const auto apart = [&](int32_t p, int32_t q) { return length(positions[static_cast<size_t>(p)] - positions[static_cast<size_t>(q)]); };
          if (apart(a, c) < apart(b, d)) {
            triangle(a, b, c);
            triangle(a, c, d);
          } else {
            triangle(a, b, d);
            triangle(b, c, d);
          }
        };
        face(at(x + 1, y, z), pointIn(x, y - 1, z - 1), pointIn(x, y - 1, z), pointIn(x, y, z), pointIn(x, y, z - 1));
        face(at(x, y + 1, z), pointIn(x - 1, y, z - 1), pointIn(x, y, z - 1), pointIn(x, y, z), pointIn(x - 1, y, z));
        face(at(x, y, z + 1), pointIn(x - 1, y - 1, z), pointIn(x - 1, y, z), pointIn(x, y, z), pointIn(x, y - 1, z));
      }
    }
  }
}

} // namespace

StoneSet makeStones(const RockFace &rock, uint32_t seed, int count, uint32_t side, int cells, int levels) {
  StoneSet set;
  set.width = set.height = side;
  set.colour.assign(size_t{side} * side, rock.meanColour());
  set.normal.assign(size_t{side} * side, Vec3{0, 0, 1});
  std::vector<uint8_t> known(size_t{side} * side, 0);
  const int across = std::max(static_cast<int>(std::ceil(std::sqrt(static_cast<float>(count) * 2.0f))), 1), down = (count + across - 1) / across;
  const int wide = static_cast<int>(side) / across / 2, high = static_cast<int>(side) / down / 3;
  constexpr int kBorder = 6; // texels between two sides
  if (std::min(wide, high) < 3 * kBorder) {
    throw std::runtime_error("the picture is too small for so many stones");
  }
  for (int s = 0; s < count; ++s) {
    const Shape shape(rock, mixKeys(seed, static_cast<uint32_t>(s), 4711));
    std::vector<StoneMesh> meshes(static_cast<size_t>(levels));
    std::vector<std::vector<uint8_t>> sidesOf(meshes.size());
    for (size_t l = 0; l < meshes.size(); ++l) {
      layMesh(shape, cells >> l, meshes[l], sidesOf[l]);
    }
    for (size_t k = 0; k < kSides.size(); ++k) {
      const Side &from = kSides[k];
      float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
      for (size_t l = 0; l < meshes.size(); ++l) { // all levels fit into it
        for (size_t i = 0; i < sidesOf[l].size(); ++i) {
          if (sidesOf[l][i] == k) {
            const float u = dot(meshes[l].vertices[i].position, from.right), v = dot(meshes[l].vertices[i].position, from.down);
            left = std::min(left, u);
            right = std::max(right, u);
            top = std::min(top, v);
            bottom = std::max(bottom, v);
          }
        }
      }
      if (right <= left || bottom <= top) {
        continue;
      }
      // The longer way along the higher side of its place in the picture.
      const bool turned = right - left > bottom - top;
      const int x0 = (s % across * 2 + static_cast<int>(k) % 2) * wide, y0 = (s / across * 3 + static_cast<int>(k) / 2) * high;
      const auto innerWide = static_cast<float>(wide - 2 * kBorder), innerHigh = static_cast<float>(high - 2 * kBorder);
      const float stepX = (turned ? bottom - top : right - left) / innerWide, stepY = (turned ? right - left : bottom - top) / innerHigh;
      for (size_t l = 0; l < meshes.size(); ++l) {
        for (size_t i = 0; i < sidesOf[l].size(); ++i) {
          if (sidesOf[l][i] == k) {
            StoneVertex &v = meshes[l].vertices[i];
            const float u = dot(v.position, from.right) - left, w = dot(v.position, from.down) - top;
            v.u = (static_cast<float>(x0 + kBorder) + (turned ? w : u) / stepX) / static_cast<float>(side);
            v.v = (static_cast<float>(y0 + kBorder) + (turned ? u : w) / stepY) / static_cast<float>(side);
          }
        }
      }
      const float fine = 0.5f * (stepX + stepY), coarse = 2.0f * kAround / static_cast<float>(cells);
      inParallel(high, [&](int y) {
        for (int x = 0; x < wide; ++x) {
          const float a = (static_cast<float>(x - kBorder) + 0.5f) * stepX, b = (static_cast<float>(y - kBorder) + 0.5f) * stepY;
          const Vec3 start = from.right * (left + (turned ? b : a)) + from.down * (top + (turned ? a : b)) + from.out * 0.7f;
          float t = 0.0f, d = 0.0f;
          bool hit = false;
          for (int step = 0; step < 90 && t < 1.4f; ++step) {
            d = shape.outside(start - from.out * t, fine);
            if (d < 0.0004f) {
              hit = true;
              break;
            }
            t += std::max(0.65f * d, 0.0004f);
          }
          if (!hit) {
            continue;
          }
          const Vec3 p = start - from.out * t, broad = shape.direction(p, 0.6f * coarse, 0.5f * coarse), exact = shape.direction(p, fine, fine);
          const Vec3 tangent = tangentOf(broad, from), other = cross(broad, tangent) * (dot(cross(broad, tangent), from.down) < 0.0f ? 1.0f : -1.0f);
          const size_t at = static_cast<size_t>(y0 + y) * side + static_cast<size_t>(x0 + x);
          set.colour[at] = shape.colour(p, fine);
          set.normal[at] = unit({dot(exact, tangent), dot(exact, other), std::max(dot(exact, broad), 0.05f)});
          known[at] = 1;
        }
      });
    }
    std::ranges::move(meshes, std::back_inserter(set.stones));
  }
  // Texels nothing was seen in take their neighbours', so that smaller pictures stay clean.
  for (int reach = 0; reach < 24; ++reach) {
    std::vector<uint8_t> next = known;
    inParallel(static_cast<int>(side), [&](int y) {
      for (int x = 0; x < static_cast<int>(side); ++x) {
        const size_t at = static_cast<size_t>(y) * side + static_cast<size_t>(x);
        if (known[at]) {
          continue;
        }
        for (const auto &[dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
          const int nx = x + dx, ny = y + dy;
          if (nx < 0 || ny < 0 || nx >= static_cast<int>(side) || ny >= static_cast<int>(side)) {
            continue;
          }
          const size_t there = static_cast<size_t>(ny) * side + static_cast<size_t>(nx);
          if (known[there]) {
            set.colour[at] = set.colour[there];
            set.normal[at] = set.normal[there];
            next[at] = 1;
            break;
          }
        }
      }
    });
    known.swap(next);
  }
  return set;
}

} // namespace meridian
