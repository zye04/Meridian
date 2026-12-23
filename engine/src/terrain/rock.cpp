#include <meridian/terrain/rock.h>

#include <glaze/glaze.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace meridian {
namespace {

template <typename Work> void inParallel(int count, Work &&work) {
  std::atomic<int> next = 0;
  std::vector<std::jthread> threads;
  for (unsigned i = 0; i < std::max(2u, std::thread::hardware_concurrency()) - 1; ++i) {
    threads.emplace_back([&] {
      for (int k = next++; k < count; k = next++) {
        work(k);
      }
    });
  }
}

float clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
float smooth(float a, float b, float x) {
  x = clamp01((x - a) / (b - a));
  return x * x * (3.0f - 2.0f * x);
}
Vec3 times(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
Vec3 blend(Vec3 a, Vec3 b, float t) { return a * (1.0f - t) + b * t; }
Vec3 vec(const std::array<float, 3> &a) { return {a[0], a[1], a[2]}; }

// Chance that depends on nothing but its keys. Negative places wrap, as they should.
uint32_t mixKeys(uint32_t a, uint32_t b = 0, uint32_t c = 0) {
  uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  h *= 0x297A2D39u;
  return h ^ h >> 15;
}
float chance(uint32_t a, uint32_t b = 0, uint32_t c = 0) {
  return static_cast<float>(mixKeys(a, b, c) >> 8) * 0x1p-24f;
}
float bell(uint32_t a, uint32_t b, uint32_t c) {
  return std::sqrt(-2.0f * std::log(chance(a, b, c * 2 + 101) + 1e-6f)) *
         std::cos(6.2831853f * chance(a, b, c * 2 + 102));
}

// Gradient noise, about -1 to 1.
float noise(float x, float y, uint32_t seed) {
  static const std::array<std::array<float, 2>, 256> directions = [] {
    std::array<std::array<float, 2>, 256> table;
    for (size_t i = 0; i < table.size(); ++i) {
      const float angle = 6.2831853f * static_cast<float>(i) / 256.0f;
      table[i] = {std::cos(angle), std::sin(angle)};
    }
    return table;
  }();
  const float fx = std::floor(x), fy = std::floor(y);
  const int i = static_cast<int>(fx), j = static_cast<int>(fy);
  x -= fx;
  y -= fy;
  const auto corner = [&](int a, int b) {
    const auto &d = directions[mixKeys(static_cast<uint32_t>(i + a), static_cast<uint32_t>(j + b), seed) & 255u];
    return d[0] * (x - static_cast<float>(a)) + d[1] * (y - static_cast<float>(b));
  };
  const float u = x * x * x * (x * (x * 6 - 15) + 10), v = y * y * y * (y * (y * 6 - 15) + 10);
  return 1.5f * std::lerp(std::lerp(corner(0, 0), corner(1, 0), u), std::lerp(corner(0, 1), corner(1, 1), u), v);
}
float layers(float x, float y, uint32_t seed, int octaves, float gain = 0.5f) {
  float height = 1.0f, sum = 0.0f;
  for (int i = 0; i < octaves; ++i, height *= gain, x *= 2.03f, y *= 2.03f) {
    sum += height * noise(x, y, seed + static_cast<uint32_t>(i) * 17);
  }
  return sum;
}

// Flat faces about `width` by `height`, each turned its own way, that meet at angles.
float flatFaces(float x, float y, float width, float height, float slope, uint32_t seed) {
  const float u = x / width, v = y / height;
  const int i = static_cast<int>(std::floor(u)), j = static_cast<int>(std::floor(v));
  float highest = -1e9f;
  for (int b = j - 1; b <= j + 1; ++b) {
    for (int a = i - 1; a <= i + 1; ++a) {
      const uint32_t key = mixKeys(static_cast<uint32_t>(a), static_cast<uint32_t>(b), seed);
      const float du = u - static_cast<float>(a) - 0.15f - 0.7f * chance(key, 1);
      const float dv = v - static_cast<float>(b) - 0.15f - 0.7f * chance(key, 2);
      const float beyond = std::max(0.0f, std::sqrt(du * du + dv * dv) - 0.55f);
      highest = std::max(highest, width * slope * (0.5f * chance(key, 3) + (2 * chance(key, 4) - 1) * du +
                                                   0.7f * (2 * chance(key, 5) - 1) * dv - 5 * beyond * beyond));
    }
  }
  return highest;
}

// Three box blurs along both sides of a square that wraps around.
void blur(std::vector<float> &values, int size, int reach) {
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

template <typename T> T readJson(const std::filesystem::path &path) {
  std::ifstream stream(path);
  if (!stream) {
    throw std::runtime_error("cannot open " + path.string());
  }
  std::stringstream text;
  text << stream.rdbuf();
  T value{};
  const std::string content = text.str();
  if (const auto error = glz::read_json(value, content)) {
    throw std::runtime_error(path.string() + ": " + glz::format_error(error, content));
  }
  return value;
}

} // namespace

RockRecipe loadRockRecipe(const std::filesystem::path &path) { return readJson<RockRecipe>(path); }
std::vector<RockStand> loadRockStands(const std::filesystem::path &path) { return readJson<std::vector<RockStand>>(path); }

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

RockFace::RockFace(RockRecipe recipe, const SurfaceScan &scan, float bottom, float top)
    : recipe_(std::move(recipe)), size_(scan.size), metres_(scan.metres) {
  const RockRecipe &r = recipe_;
  const int size = static_cast<int>(size_);
  const auto texelsIn = [&](float metres) { return std::max(1, static_cast<int>(metres / metres_ * static_cast<float>(size))); };
  std::vector<SurfaceTexel> texels = scan.texels;
  const size_t count = texels.size();
  std::array<double, 3> sum{};
  for (SurfaceTexel &t : texels) {
    if (r.plants > 0.0f) {
      const float green = r.plants * smooth(1.0f, 1.12f, t.g / std::max(t.r, 1e-3f)), grey = 0.9f * std::min(t.r, t.b) + 0.1f * t.g;
      t.r = std::lerp(t.r, 1.04f * grey, green);
      t.g = std::lerp(t.g, grey, green);
      t.b = std::lerp(t.b, 0.98f * grey, green);
    }
    sum[0] += t.r;
    sum[1] += t.g;
    sum[2] += t.b;
  }
  mean_ = {static_cast<float>(sum[0] / count), static_cast<float>(sum[1] / count), static_cast<float>(sum[2] / count)};
  const std::array<float, 3> mean{mean_.x, mean_.y, mean_.z};

  // The scan's broad forms, their edges kept sharp; what is left over is its fine surface.
  std::vector<float> broad(count);
  for (size_t i = 0; i < count; ++i) {
    broad[i] = texels[i].height;
  }
  for (const float step : {0.008f, 0.004f}) {
    std::vector<float> out(count);
    const float reach = static_cast<float>(texelsIn(r.plate));
    inParallel(size, [&](int y) {
      for (int x = 0; x < size; ++x) {
        const float here = broad[static_cast<size_t>(y) * size + x];
        const float turn = 0.1f * static_cast<float>(mixKeys(static_cast<uint32_t>(x), static_cast<uint32_t>(y)) & 63u);
        double total = here, weights = 1.0;
        for (int k = 0; k < 160; ++k) {
          const float share = (static_cast<float>(k) + 0.5f) / 160.0f, d = reach * std::sqrt(share), angle = static_cast<float>(k) * 2.39996f + turn;
          const int sx = (x + static_cast<int>(d * std::cos(angle)) + 4 * size) % size, sy = (y + static_cast<int>(d * std::sin(angle)) + 4 * size) % size;
          const float there = broad[static_cast<size_t>(sy) * size + sx], apart = (there - here) / step;
          const float weight = std::exp(-0.5f * apart * apart - 1.5f * share);
          total += there * weight;
          weights += weight;
        }
        out[static_cast<size_t>(y) * size + x] = static_cast<float>(total / weights);
      }
    });
    broad = std::move(out);
    blur(broad, size, 2);
  }

  // Its colour with the broad patches evened out: broad colour is the beds' and the weather's.
  std::array<std::vector<float>, 3> patches;
  for (int c = 0; c < 3; ++c) {
    patches[c].resize(count);
    for (size_t i = 0; i < count; ++i) {
      patches[c][i] = (&texels[i].r)[c];
    }
    blur(patches[c], size, texelsIn(0.1f));
  }
  // What catches the eye (ledges, stains, flecks) is worn seldom.
  std::vector<float> odd(count);
  const float spacing = metres_ / static_cast<float>(size);
  inParallel(size, [&](int y) {
    for (int x = 0; x < size; ++x) {
      const size_t i = static_cast<size_t>(y) * size + x;
      const float right = broad[static_cast<size_t>(y) * size + (x + 6) % size], below = broad[static_cast<size_t>((y + 6) % size) * size + x];
      const float ledge = std::hypot(right - broad[i], below - broad[i]) / (6.0f * spacing);
      SurfaceTexel &t = texels[i];
      float stain = 0.0f;
      for (int c = 0; c < 3; ++c) {
        stain += std::abs(std::log((patches[c][i] + 0.01f) / (mean[c] + 0.01f)));
      }
      const float fleck = std::abs(std::log((t.r + t.g + t.b + 0.02f) / (patches[0][i] + patches[1][i] + patches[2][i] + 0.02f)));
      t.height = std::clamp(t.height - broad[i], r.relief[0], r.relief[1]);
      for (int c = 0; c < 3; ++c) {
        (&t.r)[c] *= std::pow(mean[c] / std::max(patches[c][i], 0.004f), r.evenColour);
      }
      odd[i] = std::min(60.0f * std::max(fleck - 0.45f, 0.0f), 25.0f) + 1.2f * std::min(ledge, 1.5f) + 0.8f * stain +
               0.4f * std::min(std::abs(t.height) / 0.01f, 1.0f);
    }
  });
  const size_t side = 2 * size_t{size_} + 1;
  eyeCatching_.assign(side * side, 0.0);
  for (size_t y = 0; y + 1 < side; ++y) {
    double row = 0.0;
    for (size_t x = 0; x + 1 < side; ++x) {
      row += odd[(y % size_) * size_ + x % size_];
      eyeCatching_[(y + 1) * side + x + 1] = eyeCatching_[y * side + x + 1] + row;
    }
  }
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

  // The beds, in groups that are massive or thin, set forward or back together.
  float y = bottom, group = 0.0f, groupTop = y;
  bool thin = false, massive = false;
  Vec3 groupTint{1.0f, 1.0f, 1.0f};
  for (uint32_t k = 0; y < top || beds_.size() < 6; ++k) {
    const uint32_t key = mixKeys(k, 7);
    if (y > groupTop) {
      massive = chance(key, 8) < r.massiveShare;
      groupTint = r.groupTints.empty() ? Vec3{1, 1, 1} : vec(r.groupTints[mixKeys(key, 17) % r.groupTints.size()]);
      groupTop = y + (massive ? 3.0f : 1.5f) + 5.0f * chance(key, 9);
      group = group * 0.3f - 0.28f * chance(key, 10) + 0.10f;
    }
    thin = !massive && chance(key, 3) < (thin ? 0.4f * r.thinShare : r.thinShare);
    const auto spread = [&](float median, float width, uint32_t which) { return median * std::exp(width * bell(key, 1, which)); };
    const float thickness = massive ? std::lerp(r.massiveBed[0], r.massiveBed[1], chance(key, 14))
                            : thin  ? std::clamp(spread(r.thinBed, 0.6f, 1), 0.27f * r.thinBed, 3.6f * r.thinBed)
                                    : std::clamp(spread(r.bed, 0.65f, 2), 0.25f * r.bed, 3.5f * r.bed);
    const float back = massive ? 0.02f * chance(key, 5) : thin ? 0.04f + 0.10f * chance(key, 4) : 0.09f * chance(key, 5) * chance(key, 6);
    Vec3 tint = groupTint;
    if (!r.bedTints.empty()) {
      const auto pick = [&](uint32_t which) { return vec(r.bedTints[mixKeys(key, which) % r.bedTints.size()]); };
      tint = times(tint, blend(pick(12), pick(13), 0.6f * chance(key, 11)));
    }
    beds_.push_back({y, thickness, group - back, thin, thin ? tint * 0.8f : tint});
    y += thickness;
  }
  for (size_t i = 1; i < beds_.size(); ++i) {
    beds_[i].tint = blend(beds_[i].tint, beds_[i - 1].tint, 0.5f);
  }
}

float RockFace::bedEdge(int bed, float x) const {
  const float thinner = std::min(beds_[bed].thickness, beds_[std::max(bed - 1, 0)].thickness), k = static_cast<float>(bed);
  return beds_[bed].bottom + 0.22f * thinner * noise(x * 0.33f, k * 7.3f, 21) + std::min(0.012f, 0.1f * thinner) * layers(x * 3.1f, k * 3.7f, 22, 4);
}

float RockFace::conspicuous(float u, float v, float width, float height) const {
  const size_t side = 2 * size_t{size_} + 1, size = size_;
  const float scale = static_cast<float>(size_) / metres_;
  const size_t x = static_cast<size_t>(u * scale) % size, y = static_cast<size_t>(v * scale) % size;
  const size_t w = std::clamp<size_t>(static_cast<size_t>(width * scale), 1, size), h = std::clamp<size_t>(static_cast<size_t>(height * scale), 1, size);
  const double sum = eyeCatching_[(y + h) * side + x + w] - eyeCatching_[y * side + x + w] - eyeCatching_[(y + h) * side + x] + eyeCatching_[y * side + x];
  return static_cast<float>(sum / (static_cast<double>(w) * static_cast<double>(h)));
}

SurfaceTexel RockFace::wear(float u, float v, float cell) const {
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

RockPoint RockFace::at(float x, float y, float cell, Memory &memory) const {
  const RockRecipe &r = recipe_;
  const auto key = [](int i) { return static_cast<uint32_t>(i); };
  // Which bed: `s` runs across them.
  const float s = y + r.dip * x - 0.22f * noise(x * 0.09f, 0.5f, 31) - 0.05f * noise(x * 0.41f, 0.5f, 32);
  int k = static_cast<int>(std::upper_bound(beds_.begin(), beds_.end(), s, [](float v, const Bed &b) { return v < b.bottom; }) - beds_.begin()) - 1;
  k = std::clamp(k, 1, static_cast<int>(beds_.size()) - 3);
  if (s < bedEdge(k, x)) {
    --k;
  } else if (s >= bedEdge(k + 1, x)) {
    ++k;
  }
  const Bed &bed = beds_[k];
  const auto bedNumber = static_cast<float>(k);
  const float fromBottom = s - bedEdge(k, x), toTop = bedEdge(k + 1, x) - s;

  // Cracks across a bed, further apart in thick ones, ending at its bottom and top.
  const float apart = bed.thickness >= r.massiveBed[0] ? 1.3f * r.massiveBed[0] : std::clamp(bed.thickness * (1.1f + 1.9f * chance(key(k), 40)), 0.32f, 1.05f);
  const float jagged = 0.018f * layers(s * 5, x * 0.5f, 41 + key(k), 4) + 0.05f * noise(s * 1.7f, bedNumber * 1.7f, 42);
  const auto crack = [&](int i) {
    const uint32_t h = mixKeys(key(i), key(k), 43);
    const float up = s - bed.bottom;
    return (static_cast<float>(i) + 0.5f + 0.47f * (2 * chance(h, 1) - 1)) * apart + (chance(h, 2) - 0.5f) * (chance(h, 5) < 0.3f ? 1.1f : 0.35f) * up +
           r.lean * up + jagged * (0.4f + 1.2f * chance(h, 3));
  };
  const int near = static_cast<int>(std::floor((x - r.lean * (s - bed.bottom)) / apart)) - 1;
  int block = near;
  float left = -1e9f, right = 1e9f;
  for (int i = near - 1; i <= near + 4; ++i) {
    if ((i & 1) != 0 && chance(key(i), key(k), 44) <= 0.62f) {
      continue;
    }
    const float at = crack(i);
    if (at <= x && at > left) {
      left = at;
      block = i;
    }
    if (at > x && at < right) {
      right = at;
    }
  }
  float toLeft = left < -1e8f ? apart : x - left, toRight = right > 1e8f ? apart : right - x;
  uint32_t id = mixKeys(key(block), key(k), 45);
  float openLeft = chance(key(block), key(k), 46), openRight = chance(mixKeys(key(static_cast<int>((x + toRight) * 7)), key(k)), 46);

  // Long cracks through many beds; water has widened some into gullies.
  float gully = 0.0f;
  const int longNear = static_cast<int>(std::floor((x - r.lean * y) / r.longCracks));
  for (int m = longNear - 1; m <= longNear + 1; ++m) {
    const uint32_t h = mixKeys(key(m), 77);
    const auto number = static_cast<float>(m);
    if (noise(y * 0.16f, number * 5.0f, 49) < -0.25f) {
      continue;
    }
    // Its slant wanders instead of adding up over a tall face.
    const float at = (number + 0.5f + 0.4f * (2 * chance(h, 1) - 1)) * r.longCracks + 1.2f * noise(y * 0.09f, number * 4.0f, 47) + r.lean * y + 0.10f * layers(y * 0.9f, number * 3.0f, 48, 5, 0.55f);
    const float from = x - at;
    if (chance(h, 6) < r.gullies) {
      const float wide = (0.35f + 1.1f * chance(h, 7)) * (1.0f + 0.5f * noise(y * 0.35f, number * 2.0f, 110));
      const float in = 1.0f - std::abs(from + 0.10f * noise(y * 1.7f, x, 111)) / wide;
      gully = std::max(gully, in * wide * r.gullyDepth * smooth(-0.35f, 0.2f, noise(y * 0.07f, number * 9.0f, 112)));
    }
    if (from >= 0 && from < toLeft) {
      toLeft = from;
      openLeft = 0.55f + 0.45f * chance(h, 5);
      id = mixKeys(id, key(m), 50);
    } else if (from < 0 && -from < toRight) {
      toRight = -from;
      openRight = 0.55f + 0.45f * chance(h, 5);
    }
  }

  // How broken it is changes over tens of metres: sound rock hides its cracks.
  const float broken = smooth(-0.35f, 0.45f, layers(x * 0.075f, y * 0.11f, 100, 3)), loose = 0.2f + 1.2f * broken;
  openLeft *= 0.25f + 0.85f * broken;
  openRight *= 0.25f + 0.85f * broken;

  // The large forms step a little at the cracks: rock breaks, it doesn't bend.
  const float width = toLeft + toRight, middle = x - toLeft + 0.5f * width, bedMiddle = bed.bottom + 0.5f * bed.thickness;
  const float qx = x - middle, qy = s - bedMiddle;
  const float blockX = (static_cast<float>(block) + 0.5f) * apart, blockY = bedMiddle - r.dip * blockX;
  const float wx = x + 0.22f * (blockX + r.lean * qy - x) + 0.35f * layers(y * 0.5f, x * 0.1f, 108, 3);
  const float wy = y + 0.22f * (blockY - y) + 0.30f * layers(x * 0.4f, y * 0.1f, 109, 3);
  float z = bed.back - gully;
  for (size_t i = 0; i < r.faces.size(); ++i) {
    z += flatFaces(wx - 0.5f * r.lean * wy, wy, r.faces[i][0], r.faces[i][1], r.faces[i][2], 58 + key(static_cast<int>(i)));
  }
  // The block: a little in or out, a little tilted; some have fallen out, and whole slabs
  // have, along the cracks or freely.
  z += loose * (0.013f * bell(id, 1, 0) + qx * 0.028f * bell(id, 2, 0) + qy * 0.045f * bell(id, 3, 0));
  z -= 0.50f * r.slabs * smooth(0.24f, 0.30f, layers(blockX * 0.10f, bedMiddle * 0.17f, 101, 3) + 0.06f * noise(x * 0.5f, y * 0.5f, 106));
  z -= 0.28f * r.slabs * smooth(0.30f, 0.318f, layers(x * 0.13f, y * 0.19f, 103, 3) + 0.09f * layers(x * 0.9f, y * 1.2f, 102, 5, 0.55f));
  z += 0.06f * layers(x * 0.35f, y * 0.35f, 61, 3) + 0.045f * layers(x * 0.55f, bedNumber * 5.1f, 67, 3) + 0.035f * noise(static_cast<float>(block) * 0.45f + 0.3f, bedNumber * 2.7f, 68);
  const bool gone = !bed.thin && chance(id, 4) < 0.055f * broken;
  z -= gone ? 0.07f + 0.15f * chance(id, 5) : 0.0f;

  // Its broken face: gentle swells, and plates that have come off along the bedding.
  const float bx = x + 50 * chance(id, 6), by = s + 50 * chance(id, 7);
  z += 0.009f * r.roughness * (bed.thin ? 0.5f : 0.5f + chance(id, 8)) * layers(bx * 1.7f, by * 2.3f, 62, 3);
  const float ragged = 0.13f * layers(bx * 7, by * 9, 63, 5, 0.6f);
  for (uint32_t q = 0; q < 3; ++q) {
    const auto n = static_cast<float>(q);
    const float limit = 0.10f + 0.75f * chance(id, 9, q);
    z -= (0.003f + 0.022f * chance(id, 10, q) / (1 + n)) *
         smooth(limit, limit + 0.02f + 0.10f * chance(id, 16, q), layers(bx * (0.55f + 0.5f * n), by * (1.5f + 1.6f * n), 64 + q, 2) + ragged);
  }
  if (!bed.thin && chance(id, 11) < 0.30f) { // a corner broken off
    const float angle = 6.2831853f * chance(id, 12), ux = std::cos(angle), uy = std::sin(angle);
    const float reach = 0.5f * (std::abs(ux) * width + std::abs(uy) * bed.thickness);
    z -= std::max(qx * ux + qy * uy - reach * (0.45f + 0.4f * chance(id, 13)) + 0.07f * ragged, 0.0f) * (0.25f + 0.5f * chance(id, 14));
  }
  if (bed.thin) { // leaves, each with its own rim
    const float q = s * 38 + 0.5f * noise(x * 0.5f, s * 3, 66), n = std::floor(q), e = q - n;
    const auto leaf = [&](float m) {
      return 0.016f * noise(x * (0.8f + 2.5f * chance(key(static_cast<int>(m)), key(k), 69)), m * 3.3f, 66) + 0.007f * layers(x * 6.5f, m * 5.7f, 70, 3);
    };
    z += std::lerp(leaf(n), leaf(n + 1), smooth(0.86f, 1.0f, e)) - 0.004f * (1.0f - smooth(0.0f, 0.16f, e));
  }

  // Its edges: chipped, with pieces broken from the rim; the crack itself from closed to a
  // finger wide, and as deep as `cell` can show.
  const auto edge = [&](float d, float open, uint32_t which, float along) {
    const auto n = static_cast<float>(which);
    const float chip = clamp01(0.5f + 0.8f * noise(along * 3.3f, n * 0.37f, 71));
    const float round = 0.002f + (bed.thin ? 0.012f : 0.045f) * chip * chip * open * open;
    if (d < round) {
      z -= 0.8f * round * (1 - d / round) * (1 - d / round);
    }
    const float gap = 0.018f * open * open * open * clamp01(0.35f + noise(along * 1.6f, n * 0.7f, 72));
    if (gap > 0.0004f) {
      z -= 0.16f * std::min(1.0f, gap / (0.7f * cell)) * (1.0f - smooth(0.5f * gap, 0.5f * gap + std::max(cell, 0.003f), d));
    }
    const float bite = (noise(along * 1.9f, n * 0.91f, 74) + 0.35f * noise(along * 6.1f, n * 0.91f, 75) - 0.28f - 0.25f * (1 - broken)) * 0.16f * std::min(1.0f, 3 * bed.thickness) + 0.05f * ragged;
    if (!bed.thin && bite > 0) {
      z -= (0.008f + 0.05f * chance(which, 76, key(k))) * (1.0f - smooth(bite - 0.012f, bite, d));
    }
  };
  const auto contact = [&](int upper) {
    const bool massive = beds_[upper].thickness >= r.massiveBed[0] && beds_[upper - 1].thickness >= r.massiveBed[0];
    const float open = chance(key(upper), 73) * (massive ? 0.4f : 1.0f) * (0.45f + 0.6f * broken);
    return open < 0.45f ? 0.7f * open : open;
  };
  edge(toLeft, openLeft, key(block) & 1023u, s);
  edge(toRight, openRight, (key(block) & 1023u) ^ 512u, s);
  edge(fromBottom, contact(std::max(k, 1)), key(k), x);
  edge(toTop, contact(k + 1), key(k + 1), x);

  // Colour that is the rock's and its weather's, not the scan's.
  Vec3 tint = bed.tint * ((1 + 0.07f * bell(id, 15, 0)) * (1 + 0.07f * layers(x * 0.5f, s * 13, 81, 3) + 0.20f * layers(x * 0.13f, y * 0.16f, 82, 4)));
  const float wet = r.weather * smooth(-0.05f, 0.6f, noise(x * 0.23f, y * 0.15f, 83) + 0.15f) * smooth(-0.15f, 0.6f, layers(x * 3.1f, y * 0.21f, 84, 4));
  const float pale = r.weather * smooth(0.1f, 0.8f, layers(x * 0.4f + 9, s * 0.8f, 85, 4));
  tint = times(tint, blend({1, 1, 1}, {0.52f, 0.58f, 0.70f}, 0.85f * std::min(wet, 1.0f)));
  tint = times(tint, blend({1, 1, 1}, {1.02f, 1.22f, 1.40f}, 0.5f * std::min(pale, 1.0f)));

  // The block's own piece of the scan, mirrored half the time: of some places picked by
  // chance the calmest, by weights of chance too.
  if (memory.block != id || std::abs(memory.width - width) > 0.06f) {
    float best = 1e9f;
    for (uint32_t c = 0; c < 14; ++c) {
      const float u = chance(id, 21, c) * metres_, v = chance(id, 22, c) * metres_;
      const float loud = conspicuous(u, v, std::min(1.5f * apart, 1.6f), std::min(bed.thickness + 0.1f, 1.4f)) * (0.75f + 0.5f * chance(id, 23, c));
      if (loud < best) {
        best = loud;
        memory.u = u;
        memory.v = v;
      }
    }
    memory.block = id;
    memory.width = width;
  }
  const float across = x - blockX, u = chance(id, 20) < 0.5f ? -across : across + 0.2f, v = bed.bottom + bed.thickness + 0.05f - s;
  const float turn = 0.05f * (chance(id, 24) - 0.5f);
  const SurfaceTexel t = wear(memory.u + u + turn * v, memory.v + v - turn * u, cell);
  return {z + t.height, times({t.r, t.g, t.b}, tint), dot(tint, {0.2126f, 0.7152f, 0.0722f})};
}

std::vector<RockTexel> RockFace::wearTexels() const {
  std::vector<RockTexel> out;
  for (size_t level = 0; level < levels_.size(); ++level) {
    const int n = static_cast<int>(size_ >> level);
    const float twice = 2.0f * metres_ / static_cast<float>(n);
    const std::vector<SurfaceTexel> &t = levels_[level];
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

RockSheet::RockSheet(const Heightfield &land, const RockStand &stand)
    : middle(vec(stand.middle)), width(stand.width), height(stand.height), columns_(static_cast<int>(stand.width / kSpacing) + 5),
      rows_(static_cast<int>(stand.height / kSpacing) + 5), points_(static_cast<size_t>(columns_) * rows_) {
  out = normalize(Vec3{stand.facing[0], 0.0f, stand.facing[1]});
  along = {out.z, 0.0f, -out.x};
  constexpr float kReach = 90.0f, kStep = 0.5f;
  std::vector<float> depth(points_.size());
  inParallel(columns_, [&](int i) {
    const float x = (static_cast<float>(i) - 2.0f) * kSpacing - 0.5f * width;
    const int steps = static_cast<int>(2 * kReach / kStep);
    std::vector<float> profile(static_cast<size_t>(steps) + 1);
    for (int d = 0; d <= steps; ++d) {
      const Vec3 p = middle + along * x + out * (static_cast<float>(d) * kStep - kReach);
      profile[d] = land.heightAt(p.x, p.z);
    }
    for (int j = 0; j < rows_; ++j) { // the outermost place as high as this
      const float y = middle.y + (static_cast<float>(j) - 2.0f) * kSpacing - 0.5f * height;
      int d = steps;
      while (d > 0 && profile[d] < y) {
        --d;
      }
      const float next = d < steps ? profile[d + 1] : profile[d];
      const float share = d < steps && profile[d] > next ? clamp01((profile[d] - y) / (profile[d] - next)) : 0.0f;
      depth[static_cast<size_t>(j) * columns_ + i] = (static_cast<float>(d) + share) * kStep - kReach;
    }
  });
  const auto softened = [&](const std::vector<float> &from, float sigma) {
    std::vector<float> a = from, b(from.size());
    const int reach = static_cast<int>(std::ceil(2.5f * sigma / kSpacing));
    for (const bool up : {false, true}) {
      inParallel(rows_, [&](int j) {
        for (int i = 0; i < columns_; ++i) {
          float sum = 0.0f, weights = 0.0f;
          for (int o = -reach; o <= reach; ++o) {
            const int si = std::clamp(up ? i : i + o, 0, columns_ - 1), sj = std::clamp(up ? j + o : j, 0, rows_ - 1);
            const float e = static_cast<float>(o) * kSpacing / sigma, w = std::exp(-0.5f * e * e);
            sum += w * a[static_cast<size_t>(sj) * columns_ + si];
            weights += w;
          }
          b[static_cast<size_t>(j) * columns_ + i] = sum / weights;
        }
      });
      std::swap(a, b);
    }
    return a;
  };
  const std::vector<float> shape = softened(depth, 0.9f), broad = softened(depth, 2.5f);
  std::vector<float> bare(depth.size());
  for (int j = 0; j < rows_; ++j) {
    for (int i = 0; i < columns_; ++i) {
      const auto at = [&](int a, int b) { return broad[static_cast<size_t>(std::clamp(b, 0, rows_ - 1)) * columns_ + std::clamp(a, 0, columns_ - 1)]; };
      const float run = std::abs(at(i, j + 2) - at(i, j - 2)) / (4 * kSpacing); // metres out per metre up
      const float x = std::abs((static_cast<float>(i) - 2.0f) * kSpacing - 0.5f * width), y = std::abs((static_cast<float>(j) - 2.0f) * kSpacing - 0.5f * height);
      const float rim = smooth(0.0f, 6.0f, std::min(0.5f * width - x, 0.5f * height - y));
      bare[static_cast<size_t>(j) * columns_ + i] = rim * smooth(1.05f, 0.65f, run); // from 44 to 57 degrees
    }
  }
  bare = softened(bare, 1.0f);
  for (size_t i = 0; i < points_.size(); ++i) {
    points_[i] = {shape[i], bare[i]};
  }
}

RockSheet::Point RockSheet::at(float x, float y) const {
  const float u = std::clamp((x + 0.5f * width) / kSpacing + 2.0f, 1.0f, static_cast<float>(columns_) - 2.001f);
  const float v = std::clamp((y + 0.5f * height) / kSpacing + 2.0f, 1.0f, static_cast<float>(rows_) - 2.001f);
  const int i = static_cast<int>(u), j = static_cast<int>(v);
  // Cubic B-splines: neither creases nor steps between the samples.
  const auto weights = [](float t) {
    const float a = 1 - t;
    return std::array<float, 4>{a * a * a / 6, (3 * t * t * t - 6 * t * t + 4) / 6, (3 * a * a * a - 6 * a * a + 4) / 6, t * t * t / 6};
  };
  const std::array<float, 4> wx = weights(u - static_cast<float>(i)), wy = weights(v - static_cast<float>(j));
  Point sum{0.0f, 0.0f};
  for (int b = 0; b < 4; ++b) {
    for (int a = 0; a < 4; ++a) {
      const Point &p = points_[static_cast<size_t>(j + b - 1) * columns_ + i + a - 1];
      sum.depth += wx[a] * wy[b] * p.depth;
      sum.bare += wx[a] * wy[b] * p.bare;
    }
  }
  return sum;
}

} // namespace meridian
