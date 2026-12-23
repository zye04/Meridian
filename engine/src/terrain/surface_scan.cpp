#include <meridian/terrain/surface_scan.h>

#include "placed_noise.h"

#include <bit>
#include <cstring>
#include <fstream>
#include <ranges>
#include <stdexcept>

namespace meridian {

using namespace placed;

SurfaceScan loadSurfaceScan(const std::filesystem::path &path) {
  std::ifstream stream(path, std::ios::binary);
  char magic[4] = {};
  SurfaceScan scan;
  stream.read(magic, 4);
  stream.read(reinterpret_cast<char *>(&scan.size), 4);
  stream.read(reinterpret_cast<char *>(&scan.metres), 4);
  if (!stream || std::memcmp(magic, "MSF1", 4) != 0 || scan.size == 0 || scan.size > 16384 || (scan.size & (scan.size - 1)) != 0 ||
      !(scan.metres > 0.0f) ||
      std::filesystem::file_size(path) != 12 + uint64_t{scan.size} * scan.size * sizeof(SurfaceTexel)) {
    throw std::runtime_error("not a surface scan: " + path.string());
  }
  scan.texels.resize(size_t{scan.size} * scan.size);
  stream.read(reinterpret_cast<char *>(scan.texels.data()), static_cast<std::streamsize>(scan.texels.size() * sizeof(SurfaceTexel)));
  if (!stream) {
    throw std::runtime_error("truncated surface scan: " + path.string());
  }
  return scan;
}

Vec3 meanColour(const std::vector<SurfaceTexel> &texels) {
  std::array<double, 3> sum{};
  for (const SurfaceTexel &t : texels) {
    sum[0] += t.r;
    sum[1] += t.g;
    sum[2] += t.b;
  }
  const auto count = static_cast<double>(texels.size());
  return {static_cast<float>(sum[0] / count), static_cast<float>(sum[1] / count), static_cast<float>(sum[2] / count)};
}

void takePlantsOut(SurfaceScan &scan, float share) {
  if (share <= 0.0f) {
    return;
  }
  const Vec3 mean = meanColour(scan.texels);
  const float meanSum = mean.x + mean.y + mean.z, usual = (2 * mean.y - mean.x - mean.z) / meanSum;
  for (SurfaceTexel &t : scan.texels) {
    const float sum = t.r + t.g + t.b + 1e-4f;
    // Moss, lichen and leaves are greener than stone and earth usually are here.
    const float green = share * smooth(0.02f, 0.08f, (2 * t.g - t.r - t.b) / sum - usual), as = 0.9f * sum / meanSum;
    t.r = std::lerp(t.r, mean.x * as, green);
    t.g = std::lerp(t.g, mean.y * as, green);
    t.b = std::lerp(t.b, mean.z * as, green);
  }
}

void takeColour(SurfaceScan &scan, Vec3 colour) {
  const Vec3 mean = meanColour(scan.texels);
  const std::array<float, 3> from{mean.x, mean.y, mean.z}, to{colour.x, colour.y, colour.z};
  for (SurfaceTexel &t : scan.texels) {
    const std::array<float, 3> times{t.r / from[0], t.g / from[1], t.b / from[2]};
    const float light = std::max(0.2126f * times[0] + 0.7152f * times[1] + 0.0722f * times[2], 1e-3f);
    for (size_t c = 0; c < 3; ++c) {
      (&t.r)[c] = to[c] * light * std::pow(std::max(times[c], 1e-3f) / light, 0.6f);
    }
  }
}

void takeLightOut(SurfaceScan &scan, float share) {
  if (share <= 0.0f) {
    return;
  }
  const int size = static_cast<int>(scan.size);
  std::vector<float> height(scan.texels.size()), bright(scan.texels.size());
  for (size_t i = 0; i < height.size(); ++i) {
    height[i] = scan.texels[i].height;
    bright[i] = std::log(scan.texels[i].r + scan.texels[i].g + scan.texels[i].b + 0.02f);
  }
  blurWrapped(height, size, 1);
  const float twice = 2.0f * scan.metres / static_cast<float>(size);
  const auto slope = [&](int x, int y) {
    const auto at = [&](int a, int b) { return height[static_cast<size_t>((b + size) % size) * size + (a + size) % size]; };
    return std::array{std::clamp((at(x + 1, y) - at(x - 1, y)) / twice, -2.0f, 2.0f), std::clamp((at(x, y + 1) - at(x, y - 1)) / twice, -2.0f, 2.0f)};
  };
  // The straight line through brightness over both slopes.
  double xx = 0, xy = 0, yy = 0, xb = 0, yb = 0, mean = 0;
  for (const float b : bright) {
    mean += b;
  }
  mean /= static_cast<double>(bright.size());
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const auto [sx, sy] = slope(x, y);
      const double b = bright[static_cast<size_t>(y) * size + x] - mean;
      xx += sx * sx;
      xy += sx * sy;
      yy += sy * sy;
      xb += sx * b;
      yb += sy * b;
    }
  }
  const double det = xx * yy - xy * xy;
  if (det <= 0.0) {
    return;
  }
  const auto a = static_cast<float>((xb * yy - yb * xy) / det), c = static_cast<float>((yb * xx - xb * xy) / det);
  inParallel(size, [&](int y) {
    for (int x = 0; x < size; ++x) {
      const auto [sx, sy] = slope(x, y);
      const float by = std::exp(-share * (a * sx + c * sy));
      SurfaceTexel &t = scan.texels[static_cast<size_t>(y) * size + x];
      t.r *= by;
      t.g *= by;
      t.b *= by;
    }
  });
}

void blurWrapped(std::vector<float> &values, int size, int reach) {
  std::vector<float> out(values.size());
  for (int pass = 0; pass < 6; ++pass) {
    const bool down = (pass & 1) != 0;
    inParallel(size, [&](int line) {
      const auto place = [&](int i) {
        i = ((i % size) + size) % size;
        return down ? static_cast<size_t>(i) * size + line : static_cast<size_t>(line) * size + i;
      };
      double sum = 0.0;
      for (int i = -reach; i <= reach; ++i) {
        sum += values[place(i)];
      }
      for (int i = 0; i < size; ++i) {
        out[place(i)] = static_cast<float>(sum / (2 * reach + 1));
        sum += values[place(i + reach + 1)] - values[place(i - reach)];
      }
    });
    std::swap(values, out);
  }
}

SurfaceLevels::SurfaceLevels(std::vector<SurfaceTexel> texels, uint32_t size, float metres) : size_(size), metres_(metres) {
  levels_.push_back(std::move(texels));
  for (uint32_t n = size_ / 2; n >= 4; n /= 2) {
    const std::vector<SurfaceTexel> &from = levels_.back();
    std::vector<SurfaceTexel> to(size_t{n} * n);
    for (uint32_t y = 0; y < n; ++y) {
      for (uint32_t x = 0; x < n; ++x) {
        SurfaceTexel &t = to[size_t{y} * n + x];
        for (uint32_t k = 0; k < 4; ++k) {
          const SurfaceTexel &s = from[size_t{2 * y + k / 2} * 2 * n + 2 * x + k % 2];
          t.r += 0.25f * s.r;
          t.g += 0.25f * s.g;
          t.b += 0.25f * s.b;
          t.height += 0.25f * s.height;
        }
      }
    }
    levels_.push_back(std::move(to));
  }
}

SurfaceTexel SurfaceLevels::at(float u, float v, float cell) const {
  const float texels = std::max(cell * static_cast<float>(size_) / metres_, 1.0f);
  const size_t level = std::min(static_cast<size_t>(std::log2(texels) + 0.5f), levels_.size() - 1);
  const int n = static_cast<int>(size_ >> level);
  float x = u / metres_ * static_cast<float>(n) - 0.5f, y = v / metres_ * static_cast<float>(n) - 0.5f;
  const float fx = std::floor(x), fy = std::floor(y);
  const int i = static_cast<int>(fx) & (n - 1), j = static_cast<int>(fy) & (n - 1), i1 = (i + 1) & (n - 1), j1 = (j + 1) & (n - 1);
  x -= fx;
  y -= fy;
  const std::vector<SurfaceTexel> &t = levels_[level];
  const std::array<const SurfaceTexel *, 4> at{&t[static_cast<size_t>(j) * n + i], &t[static_cast<size_t>(j) * n + i1], &t[static_cast<size_t>(j1) * n + i], &t[static_cast<size_t>(j1) * n + i1]};
  const std::array<float, 4> weight{(1 - x) * (1 - y), x * (1 - y), (1 - x) * y, x * y};
  SurfaceTexel out;
  for (int k = 0; k < 4; ++k) {
    out.r += weight[k] * at[k]->r;
    out.g += weight[k] * at[k]->g;
    out.b += weight[k] * at[k]->b;
    out.height += weight[k] * at[k]->height;
  }
  return out;
}

std::vector<RockTexel> surfaceTexels(const SurfaceLevels &surface, size_t from) {
  const std::vector<std::vector<SurfaceTexel>> &levels = surface.levels();
  const uint32_t size = surface.size();
  const float metres = surface.metres();
  std::vector<RockTexel> out;
  for (size_t level = from; level < levels.size(); ++level) {
    const int n = static_cast<int>(size >> level);
    const float twice = 2.0f * metres / static_cast<float>(n);
    const std::vector<SurfaceTexel> &t = levels[level];
    const auto height = [&](int x, int y) { return t[static_cast<size_t>(y & (n - 1)) * n + (x & (n - 1))].height; };
    for (int y = 0; y < n; ++y) {
      for (int x = 0; x < n; ++x) {
        const SurfaceTexel &s = t[static_cast<size_t>(y) * n + x];
        const Vec3 normal = normalize(Vec3{(height(x - 1, y) - height(x + 1, y)) / twice, (height(x, y - 1) - height(x, y + 1)) / twice, 1.0f});
        out.push_back({packRockColour({s.r, s.g, s.b}, 1.0f), packRockNormal(normal)});
      }
    }
  }
  return out;
}

namespace {
uint32_t toHalf(float value) { // rounds; too small becomes 0, none here are too large
  const auto bits = std::bit_cast<uint32_t>(value);
  const uint32_t sign = bits >> 16 & 0x8000u;
  const float size = std::abs(value);
  if (size < 0x1p-14f) {
    return sign | static_cast<uint32_t>(std::lround(size * 0x1p24f));
  }
  return sign | ((std::bit_cast<uint32_t>(size) + 0x1000u - (112u << 23)) >> 13);
}
} // namespace

std::vector<std::array<uint32_t, 2>> surfaceHalves(const SurfaceLevels &surface, size_t from) {
  std::vector<std::array<uint32_t, 2>> out;
  for (const std::vector<SurfaceTexel> &level : surface.levels() | std::views::drop(from)) {
    for (const SurfaceTexel &t : level) {
      out.push_back({toHalf(t.r) | toHalf(t.g) << 16, toHalf(t.b) | toHalf(t.height) << 16});
    }
  }
  return out;
}

uint32_t packRockNormal(Vec3 n) {
  const float sum = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
  float x = n.x / sum, y = n.y / sum;
  if (n.z < 0.0f) {
    const float ox = x;
    x = (1.0f - std::abs(y)) * (ox >= 0.0f ? 1.0f : -1.0f);
    y = (1.0f - std::abs(ox)) * (y >= 0.0f ? 1.0f : -1.0f);
  }
  const auto pack = [](float v) { return static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)))); };
  return pack(x) | pack(y) << 16;
}

uint32_t packRockColour(Vec3 c, float shade) {
  const auto pack = [](float v) { return static_cast<uint32_t>(std::lround(clamp01(v) * 255.0f)); };
  return pack(std::sqrt(std::max(c.x, 0.0f))) | pack(std::sqrt(std::max(c.y, 0.0f))) << 8 | pack(std::sqrt(std::max(c.z, 0.0f))) << 16 | pack(0.5f * shade) << 24;
}

} // namespace meridian
