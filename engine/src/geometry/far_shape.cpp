#include <meridian/geometry/far_shape.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace meridian {
namespace {

struct Spot { // a small piece of leaf
  float r, y, area;
  std::array<float, 3> colour;
};

float linear(uint8_t v) {
  const float s = static_cast<float>(v) / 255.0f;
  return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
}

const uint8_t *texel(const CpuImage &picture, float u, float v) {
  const auto place = [](float t, uint32_t n) { return std::min(static_cast<uint32_t>((t - std::floor(t)) * static_cast<float>(n)), n - 1); };
  return &picture.rgba[(static_cast<size_t>(place(v, picture.height)) * picture.width + place(u, picture.width)) * 4];
}

// How much of a picture taken along `out` the triangles cover, m2. `right`, `up`: its axes; `half`: its half width.
float covered(const MeshData &mesh, std::span<const Vec3> places, const MeshLook &look, Vec3 right, Vec3 up, Vec3 middle, float half) {
  constexpr int kWide = 192;
  std::vector<uint8_t> there(static_cast<size_t>(kWide) * kWide);
  const float scale = 0.5f * static_cast<float>(kWide) / half;
  for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
    std::array<float, 3> x, y;
    for (size_t k = 0; k < 3; ++k) {
      const Vec3 p = places[mesh.indices[t + k]] - middle;
      x[k] = dot(p, right) * scale + 0.5f * static_cast<float>(kWide);
      y[k] = dot(p, up) * scale + 0.5f * static_cast<float>(kWide);
    }
    const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (std::abs(area) < 1e-9f) {
      continue;
    }
    const auto from = [=](float v) { return std::clamp(static_cast<int>(std::ceil(v - 0.5f)), 0, kWide + 0); };
    const int left = from(std::ranges::min(x)), right_ = from(std::ranges::max(x)), low = from(std::ranges::min(y)), high = from(std::ranges::max(y));
    for (int j = low; j < high; ++j) {
      for (int i = left; i < right_; ++i) {
        uint8_t &one = there[static_cast<size_t>(j) * kWide + static_cast<size_t>(i)];
        if (one != 0) {
          continue;
        }
        const float px = static_cast<float>(i) + 0.5f, py = static_cast<float>(j) + 0.5f;
        const float b = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) / area, c = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) / area;
        if (b < 0.0f || c < 0.0f || b + c > 1.0f) {
          continue;
        }
        const Vertex &v0 = mesh.vertices[mesh.indices[t]], &v1 = mesh.vertices[mesh.indices[t + 1]], &v2 = mesh.vertices[mesh.indices[t + 2]];
        const Vec3 p = places[mesh.indices[t]] * (1.0f - b - c) + places[mesh.indices[t + 1]] * b + places[mesh.indices[t + 2]] * c;
        const bool leaf = !look.picture || look.cutoff <= 0.0f ||
                          static_cast<float>(texel(*look.picture, v0.uvX * (1 - b - c) + v1.uvX * b + v2.uvX * c, v0.uvY * (1 - b - c) + v1.uvY * b + v2.uvY * c)[3]) >= 255.0f * look.cutoff;
        one = leaf && p.y > 0.0f ? 1 : 0;
      }
    }
  }
  return static_cast<float>(std::ranges::count(there, uint8_t{1})) / (scale * scale);
}

// The same as its rings and layers have it, their leaf spread evenly, `thin` times as much of it.
float coveredEvenly(const FarShape &s, bool above, float thin) {
  constexpr int kLines = 48;
  const float facing = 0.866f * std::sqrt(above ? s.upward : 0.5f * (1.0f - s.upward)), ring = s.radius / FarShape::kRings, layer = s.tall / FarShape::kLayers;
  const auto leaf = [&](float r, uint32_t k) { return s.leaf[k * FarShape::kRings + std::min(static_cast<uint32_t>(r / ring), FarShape::kRings - 1)]; };
  float sum = 0.0f;
  if (above) {
    for (int i = 0; i < kLines; ++i) {
      const float r = s.radius * (static_cast<float>(i) + 0.5f) / kLines;
      float depth = 0.0f;
      for (uint32_t k = 0; k < FarShape::kLayers; ++k) {
        depth += leaf(r, k) * layer;
      }
      sum += (1.0f - std::exp(-thin * facing * depth)) * 6.2831853f * r * s.radius / kLines;
    }
  } else {
    for (uint32_t k = 0; k < FarShape::kLayers; ++k) {
      for (int i = 0; i < kLines; ++i) {
        const float x = s.radius * (static_cast<float>(i) + 0.5f) / kLines, reach = std::sqrt(s.radius * s.radius - x * x);
        float depth = 0.0f;
        for (int j = 0; j < kLines; ++j) {
          depth += leaf(std::hypot(x, reach * (static_cast<float>(j) + 0.5f) / kLines), k) * 2.0f * reach / kLines;
        }
        sum += (1.0f - std::exp(-thin * facing * depth)) * 2.0f * s.radius / kLines * layer;
      }
    }
  }
  return sum;
}

float thinned(const FarShape &s, bool above, float covers) {
  float low = 0.02f, high = 8.0f;
  for (int i = 0; i < 24; ++i) {
    const float middle = std::sqrt(low * high);
    (coveredEvenly(s, above, middle) < covers ? low : high) = middle;
  }
  return std::sqrt(low * high);
}

} // namespace

FarShape farShape(const MeshData &mesh, std::span<const Vec3> places, const MeshLook &look) {
  FarShape s;
  s.through = look.through;
  float reach = 0.0f;
  for (const Vec3 &p : places) {
    s.tall = std::max(s.tall, p.y);
    reach = std::max(reach, std::hypot(p.x, p.z));
  }
  if (s.tall <= 0.0f || reach <= 0.0f) {
    return s;
  }
  std::vector<Spot> spots;
  double area = 0.0, upward = 0.0;
  for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
    const Vertex &v0 = mesh.vertices[mesh.indices[t]], &v1 = mesh.vertices[mesh.indices[t + 1]], &v2 = mesh.vertices[mesh.indices[t + 2]];
    const Vec3 a = places[mesh.indices[t]], b = places[mesh.indices[t + 1]], c = places[mesh.indices[t + 2]], n = cross(b - a, c - a);
    const float twice = length(n), longest = std::max({length(b - a), length(c - b), length(a - c)});
    if (twice <= 0.0f) {
      continue;
    }
    const int k = std::clamp(static_cast<int>(std::ceil(longest / (0.06f * reach))), 1, 10);
    for (int i = 0; i < k; ++i) {
      for (int j = 0; j < 2 * (k - i) - 1; ++j) { // k x k small ones, each at its middle
        const float third = (j & 1) != 0 ? 2.0f / 3.0f : 1.0f / 3.0f, u = (static_cast<float>(i) + third) / static_cast<float>(k), v = (static_cast<float>(j / 2) + third) / static_cast<float>(k), w = 1.0f - u - v;
        const Vec3 p = a * w + b * u + c * v;
        std::array<float, 3> colour = look.colour;
        if (look.picture) {
          const uint8_t *one = texel(*look.picture, v0.uvX * w + v1.uvX * u + v2.uvX * v, v0.uvY * w + v1.uvY * u + v2.uvY * v);
          if (look.cutoff > 0.0f && static_cast<float>(one[3]) < 255.0f * look.cutoff) {
            continue;
          }
          for (size_t q = 0; q < 3; ++q) {
            colour[q] *= linear(one[q]);
          }
        }
        if (p.y <= 0.0f) {
          continue;
        }
        const float piece = 0.5f * twice / static_cast<float>(k * k), up = n.y / twice;
        spots.push_back({std::hypot(p.x, p.z), p.y, piece, colour});
        area += piece;
        upward += static_cast<double>(piece) * up * up;
      }
    }
  }
  if (spots.empty()) {
    return s;
  }
  s.upward = std::clamp(static_cast<float>(upward / area), 0.02f, 0.96f);
  // As far out as all but the last few of its tips.
  std::ranges::sort(spots, {}, &Spot::r);
  double sum = 0.0;
  for (const Spot &one : spots) {
    sum += one.area;
    s.radius = one.r;
    if (sum > 0.985 * area) {
      break;
    }
  }
  s.radius = std::max(s.radius, 0.05f * s.tall);
  std::array<double, FarShape::kLayers> layers{};
  std::array<std::array<double, 3>, FarShape::kLayers> colours{};
  std::array<double, 3> all{};
  for (const Spot &one : spots) {
    const size_t ring = std::min(static_cast<size_t>(one.r / s.radius * FarShape::kRings), size_t{FarShape::kRings - 1}), layer = std::min(static_cast<size_t>(one.y / s.tall * FarShape::kLayers), size_t{FarShape::kLayers - 1});
    const float inner = s.radius * static_cast<float>(ring) / FarShape::kRings, outer = s.radius * static_cast<float>(ring + 1) / FarShape::kRings;
    s.leaf[layer * FarShape::kRings + ring] += one.area / (3.1415927f * (outer * outer - inner * inner) * s.tall / FarShape::kLayers);
    layers[layer] += one.area;
    for (size_t q = 0; q < 3; ++q) {
      colours[layer][q] += static_cast<double>(one.area) * one.colour[q];
      all[q] += static_cast<double>(one.area) * one.colour[q];
    }
  }
  for (size_t k = 0; k < FarShape::kLayers; ++k) {
    for (size_t q = 0; q < 3; ++q) {
      s.colour[k][q] = static_cast<float>(layers[k] > 0.001 * area ? colours[k][q] / layers[k] : all[q] / area);
    }
  }
  const float half = std::max(reach, s.tall) * 1.01f;
  s.above = covered(mesh, places, look, {1, 0, 0}, {0, 0, -1}, {0, 0, 0}, half);
  constexpr int kSides = 6;
  for (int i = 0; i < kSides; ++i) {
    const float turn = 3.1415927f * static_cast<float>(i) / kSides;
    s.beside += covered(mesh, places, look, {std::cos(turn), 0, std::sin(turn)}, {0, 1, 0}, {0, 0.5f * s.tall, 0}, half) / kSides;
  }
  s.thinAbove = thinned(s, true, s.above);
  s.thinBeside = thinned(s, false, s.beside);
  return s;
}

} // namespace meridian
