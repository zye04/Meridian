#include <meridian/sky/wind_field.h>

#include <meridian/terrain/terrain.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <stdexcept>

namespace meridian {
namespace {

using Complex = std::complex<float>;

// In place, radix 2; `inverse` without the 1/n.
void fft(Complex *data, uint32_t n, uint32_t stride, bool inverse) {
  for (uint32_t i = 1, j = 0; i < n; ++i) {
    uint32_t bit = n >> 1;
    for (; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      std::swap(data[i * stride], data[j * stride]);
    }
  }
  for (uint32_t length = 2; length <= n; length <<= 1) {
    const double angle = (inverse ? 2.0 : -2.0) * std::numbers::pi / length;
    for (uint32_t k = 0; k < length / 2; ++k) {
      const Complex w(float(std::cos(angle * k)), float(std::sin(angle * k)));
      for (uint32_t i = k; i < n; i += length) {
        Complex &a = data[i * stride], &b = data[(i + length / 2) * stride];
        const Complex t = b * w;
        b = a - t;
        a += t;
      }
    }
  }
}

void fft2(std::vector<Complex> &grid, uint32_t n, bool inverse) {
  for (uint32_t row = 0; row < n; ++row) {
    fft(&grid[size_t{row} * n], n, 1, inverse);
  }
  for (uint32_t column = 0; column < n; ++column) {
    fft(&grid[column], n, n, inverse);
  }
}

float smooth(float low, float high, float v) {
  const float t = std::clamp((v - low) / (high - low), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// How far above the ground the hills' flow is taken (m).
constexpr float kFlowHeight = 10.0f;
// The land a place's own height is measured against (m, a Gaussian's sigma).
constexpr float kSurroundings = 800.0f;
// Slope winds follow slopes this large (m, sigma), not every bump.
constexpr float kSlopeScale = 60.0f;
// The lee: looking into the wind, ground rising by this much hides a place
// from nothing (8 degrees) to wholly (25 degrees).
constexpr float kLeeStart = 0.14f, kLeeFull = 0.47f;
constexpr float kLeeReach = 1200.0f;

} // namespace

WindLand bakeWindLand(const Heightfield &field, uint32_t size) {
  if (!std::has_single_bit(size) || size < 8) {
    throw std::runtime_error("bakeWindLand: the size must be a power of two");
  }
  WindLand land;
  land.size = size;
  land.periodX = 2.0f * float(field.width) * field.spacing;
  land.periodZ = 2.0f * float(field.height) * field.spacing;
  const float cellX = land.periodX / float(size), cellZ = land.periodZ / float(size);
  const size_t count = size_t{size} * size;
  std::vector<float> heights(count);
  float mean = 0.0f;
  for (uint32_t j = 0; j < size; ++j) {
    for (uint32_t i = 0; i < size; ++i) {
      float sum = 0.0f;
      for (int s = 0; s < 16; ++s) {
        sum += field.heightAt((float(i) + (float(s % 4) + 0.5f) * 0.25f) * cellX,
                              (float(j) + (float(s / 4) + 0.5f) * 0.25f) * cellZ);
      }
      heights[size_t{j} * size + i] = sum / 16.0f;
      mean += sum / 16.0f / float(count);
    }
  }
  std::vector<Complex> spectrum(count);
  std::transform(heights.begin(), heights.end(), spectrum.begin(),
                 [&](float h) { return Complex(h - mean, 0.0f); });
  fft2(spectrum, size, false);

  // Each map is the terrain's spectrum times a factor of the wave vector.
  const auto filtered = [&](auto factor) {
    std::vector<Complex> grid(count);
    for (uint32_t j = 0; j < size; ++j) {
      for (uint32_t i = 0; i < size; ++i) {
        const auto wave = [&](uint32_t n, float period) {
          const int k = n <= size / 2 ? int(n) : int(n) - int(size);
          return 2.0f * std::numbers::pi_v<float> * float(k) / period;
        };
        // The highest frequency has no sign, so odd factors can't use it.
        const bool edge = i == size / 2 || j == size / 2;
        const float kx = wave(i, land.periodX), kz = wave(j, land.periodZ);
        const size_t at = size_t{j} * size + i;
        grid[at] = edge ? Complex{} : spectrum[at] * factor(kx, kz) / float(count);
      }
    }
    fft2(grid, size, true);
    return grid;
  };
  const auto flowPart = [&](int part) {
    return filtered([part](float kx, float kz) {
      const float k = std::sqrt(kx * kx + kz * kz);
      if (k == 0.0f) {
        return Complex{};
      }
      const float product = part == 0 ? kx * kx : part == 1 ? kx * kz : kz * kz;
      return Complex(product / k * std::exp(-k * kFlowHeight), 0.0f);
    });
  };
  const auto xx = flowPart(0), xz = flowPart(1), zz = flowPart(2);
  const auto gaussian = [](float k2, float sigma) { return std::exp(-0.5f * k2 * sigma * sigma); };
  const auto surroundings = filtered([&](float kx, float kz) {
    return Complex(1.0f - gaussian(kx * kx + kz * kz, kSurroundings), 0.0f);
  });
  // One transform for both slopes: they are real, so i times one rides along.
  const auto slopes = filtered([&](float kx, float kz) {
    return Complex(0.0f, 1.0f) * Complex(kx, kz) * gaussian(kx * kx + kz * kz, kSlopeScale);
  });
  land.flow.resize(count);
  land.slope.resize(count);
  land.open.resize(count);
  for (size_t at = 0; at < count; ++at) {
    land.flow[at] = {xx[at].real(), xz[at].real(), zz[at].real(), surroundings[at].real()};
    land.slope[at] = {slopes[at].real(), slopes[at].imag()};
  }

  const float cell = std::max(cellX, cellZ);
  const int steps = std::max(1, int(kLeeReach / cell));
  for (int d = 0; d < 8; ++d) {
    const float angle = float(d) * std::numbers::pi_v<float> / 4.0f;
    const float towardX = std::cos(angle), towardZ = std::sin(angle);
    for (uint32_t j = 0; j < size; ++j) {
      for (uint32_t i = 0; i < size; ++i) {
        const float own = heights[size_t{j} * size + i];
        float rise = 0.0f;
        for (int s = 1; s <= steps; ++s) {
          const float reach = float(s) * cell;
          const int x = int(std::lround(float(i) - towardX * reach / cellX));
          const int z = int(std::lround(float(j) - towardZ * reach / cellZ));
          const uint32_t wrap = size - 1;
          rise = std::max(
              rise, (heights[size_t{uint32_t(z) & wrap} * size + (uint32_t(x) & wrap)] - own) /
                        reach);
        }
        land.open[size_t{j} * size + i][size_t(d)] = 1.0f - smooth(kLeeStart, kLeeFull, rise);
      }
    }
  }
  return land;
}

namespace {

template <size_t N>
std::array<float, N> sampleMap(const WindLand &land, const std::vector<std::array<float, N>> &map,
                               float x, float z) {
  const float u = x / land.periodX * float(land.size) - 0.5f;
  const float v = z / land.periodZ * float(land.size) - 0.5f;
  const float fu = u - std::floor(u), fv = v - std::floor(v);
  const uint32_t wrap = land.size - 1;
  const uint32_t i = uint32_t(int(std::floor(u))), j = uint32_t(int(std::floor(v)));
  std::array<float, N> result{};
  for (uint32_t k = 0; k < 4; ++k) {
    const float w = (k & 1 ? fu : 1.0f - fu) * (k & 2 ? fv : 1.0f - fv);
    const auto &texel = map[size_t{(j + (k >> 1)) & wrap} * land.size + ((i + (k & 1)) & wrap)];
    for (size_t c = 0; c < N; ++c) {
      result[c] += w * texel[c];
    }
  }
  return result;
}

} // namespace

// Must match landWind in wind_field.glsl.
Vec3 landWind(const WindLand &land, const WindState &wind, float x, float z, float heating) {
  const auto flow = sampleMap(land, land.flow, x, z);
  const auto slope = sampleMap(land, land.slope, x, z);
  const auto open = sampleMap(land, land.open, x, z);
  // High ground reaches into the faster air aloft, low ground does not.
  const float speed = wind.speed10m * std::pow(1.0f + std::max(flow[3], 0.0f) / 60.0f,
                                               kWindShearExponent);
  const float dx = wind.direction.x, dz = wind.direction.z;
  float changeX = flow[0] * dx + flow[1] * dz, changeZ = flow[1] * dx + flow[2] * dz;
  // The theory holds for gentle hills: measured speed-ups end near 1.
  const float change = std::sqrt(changeX * changeX + changeZ * changeZ);
  const float limit = change > 1e-6f ? std::tanh(change) / change : 1.0f;
  changeX *= limit;
  changeZ *= limit;
  float turn = std::atan2(dz, dx) * 4.0f / std::numbers::pi_v<float>;
  turn = turn < 0.0f ? turn + 8.0f : turn;
  const size_t first = size_t(turn) % 8;
  const float t = turn - std::floor(turn);
  const float shelter = 0.25f + 0.75f * (open[first] * (1.0f - t) + open[(first + 1) % 8] * t);
  // Slope winds: 3 m/s up a steep sunlit slope, half as fast down it at
  // night (Whiteman 2000: 1-5 and 1-4 m/s).
  const float steep = std::sqrt(slope[0] * slope[0] + slope[1] * slope[1]);
  const float slopeSpeed = (heating > 0.0f ? 3.0f : 1.5f) * heating * std::min(steep / 0.4f, 1.0f) /
                           std::max(steep, 1e-4f);
  return {(dx + changeX) * speed * shelter + slope[0] * slopeSpeed, 0.0f,
          (dz + changeZ) * speed * shelter + slope[1] * slopeSpeed};
}

float slopeHeating(float sunElevationSine, float coverage) {
  const float clear = 1.0f - 0.75f * std::clamp(coverage, 0.0f, 1.0f);
  return (smooth(0.0f, 0.6f, sunElevationSine) - 1.0f + smooth(-0.1f, 0.1f, sunElevationSine)) *
         clear;
}

float canopyWind(float height, float canopy, float leafAreaIndex) {
  if (canopy <= 0.0f || height >= canopy) {
    return 1.0f;
  }
  // Cionco's index: about 1 for open orchards to 4 for dense forest.
  const float steepness = std::min(0.8f * leafAreaIndex, 4.0f);
  return std::exp(steepness * (std::max(height, 0.0f) / canopy - 1.0f));
}

namespace {

constexpr float kKarman = 0.4f;
constexpr float kOpenRoughness = 0.03f; // m, short grass
// Above this the ground's roughness no longer sets the wind (m).
constexpr float kBlendHeight = 100.0f;
constexpr float kLeafDrag = 0.2f;

struct OwnAir {
  CoverAir air;
  float rate; // 1/m, how fast the plants' drag brings the air to it
};

CoverAir openAir(float height) {
  return {height, openProfile(height), openProfile(0.1f * height),
          kKarman / std::log(1.0f + 10.0f / kOpenRoughness)};
}

// The air deep inside a wide stand (Raupach 1994, simplified drag partition).
OwnAir standAir(const Canopy &canopy) {
  if (canopy.height < 0.3f || canopy.leafArea < 0.02f) {
    return {openAir(2.0f), 0.0f};
  }
  const float h = canopy.height;
  const float s = std::sqrt(7.5f * canopy.leafArea);
  const float displaced = 1.0f - (1.0f - std::exp(-s)) / s;
  const float ratio = std::min(std::sqrt(0.003f + 0.15f * canopy.leafArea), 0.3f);
  const float roughness =
      std::max((1.0f - displaced) * std::exp(-kKarman / ratio + 0.193f) * h, kOpenRoughness);
  const float blend = std::max(kBlendHeight, 4.0f * h);
  const float above = std::log((blend - displaced * h) / roughness);
  CoverAir air;
  air.height = h;
  air.top = openProfile(blend) *
            std::max(std::log(std::max((1.0f - displaced) * h / roughness, 1.05f)), 0.05f) / above;
  air.low = air.top * canopyWind(0.1f * h, h, canopy.leafArea);
  air.friction = kKarman * openProfile(blend) / above;
  return {air, kLeafDrag * canopy.leafArea / h};
}

} // namespace

// Must match openProfile and coverProfile in wind.glsl.
float openProfile(float height) {
  return std::log(1.0f + std::max(height, 0.0f) / kOpenRoughness) /
         std::log(1.0f + 10.0f / kOpenRoughness);
}

float coverProfile(const CoverAir &air, float height) {
  if (height < air.height) {
    const float below = (1.0f - std::max(height, 0.0f) / air.height) / 0.9f;
    return std::min(air.top * std::pow(std::max(air.low, 1e-4f) / air.top, below),
                    openProfile(height));
  }
  // A logarithmic profile over ground lifted by the dense part of the cover.
  const float dense = std::clamp(2.0f * (1.0f - air.top / openProfile(air.height)), 0.0f, 1.0f);
  const float lifted = 0.7f * dense * air.height;
  const float blend = std::max(kBlendHeight, 4.0f * air.height);
  const float t = std::log((height - lifted) / (air.height - lifted)) /
                  std::log((blend - lifted) / (air.height - lifted));
  return air.top + (openProfile(blend) - air.top) * t;
}

// Must match unpackCoverAir in wind.glsl. Square roots: the slow air deep in
// a forest needs the finer steps.
uint32_t packCoverAir(const CoverAir &air) {
  const auto byte = [](float v) {
    return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
  };
  return byte(air.height / 64.0f) | byte(std::sqrt(air.top / 1.5f)) << 8 |
         byte(std::sqrt(air.low / 1.5f)) << 16 | byte(air.friction / 0.25f) << 24;
}

CoverAir unpackCoverAir(uint32_t packed) {
  const auto byte = [&](int shift) { return float((packed >> shift) & 0xFFu) / 255.0f; };
  const float top = byte(8), low = byte(16);
  return {byte(0) * 64.0f, 1.5f * top * top, 1.5f * low * low, byte(24) * 0.25f};
}

WindCover bakeWindCover(std::span<const Canopy> canopy, uint32_t width, uint32_t height,
                        float cell, float originX, float originZ) {
  if (canopy.size() != size_t{width} * height) {
    throw std::runtime_error("bakeWindCover: one canopy per cell");
  }
  WindCover cover{width, height, cell, originX, originZ, {}};
  cover.air.resize(canopy.size() * 8);
  std::vector<OwnAir> own;
  for (const Canopy &c : canopy) {
    own.push_back(standAir(c));
  }
  std::vector<CoverAir> air(canopy.size());
  constexpr int kStepX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
  constexpr int kStepZ[8] = {0, 1, 1, 1, 0, -1, -1, -1};
  for (int d = 0; d < 8; ++d) {
    const int stepX = kStepX[d], stepZ = kStepZ[d];
    const float distance = cell * (stepX != 0 && stepZ != 0 ? std::numbers::sqrt2_v<float> : 1.0f);
    for (uint32_t row = 0; row < height; ++row) {
      const int j = stepZ < 0 ? int(height - 1 - row) : int(row);
      for (uint32_t column = 0; column < width; ++column) {
        const int i = stepX < 0 ? int(width - 1 - column) : int(column);
        const size_t at = size_t(j) * width + size_t(i);
        const OwnAir &here = own[at];
        const int fromX = i - stepX, fromZ = j - stepZ;
        if (fromX < 0 || fromZ < 0 || fromX >= int(width) || fromZ >= int(height)) {
          air[at] = here.air;
        } else {
          // Carry the upwind air here, then let this ground work on it. The
          // layer it reaches up to thins out behind tall plants.
          const CoverAir &upwind = air[size_t(fromZ) * width + size_t(fromX)];
          const float reach =
              std::max({2.0f, here.air.height,
                        upwind.height * std::exp(-distance / (12.0f * upwind.height))});
          const float rate = here.rate + 1.0f / (6.0f * reach);
          const float nearGround = 1.0f - std::exp(-distance * rate);
          const float aloft = 1.0f - std::exp(-0.5f * distance * rate);
          const auto blend = [&](float level, float amount) {
            const float before = coverProfile(upwind, level);
            return before + (coverProfile(here.air, level) - before) * amount;
          };
          air[at] = {reach, blend(reach, aloft), blend(0.1f * reach, nearGround),
                     upwind.friction + (here.air.friction - upwind.friction) * aloft};
        }
        cover.air[size_t(d) * canopy.size() + at] = packCoverAir(air[at]);
      }
    }
  }
  return cover;
}

namespace {

// The eddies: noise at four sizes (m), each lattice repeating every kEddyTile,
// carried with the wind kEddyAltitude up. An eddy lasts about five times the
// distance of its own size. Must match wind.glsl.
constexpr double kEddyTile = 9216.0;
constexpr float kEddySizes[4] = {768.0f, 192.0f, 48.0f, 12.0f};
constexpr float kEddyLife = 5.0f;
constexpr float kEddyAltitude = 60.0f;
// Shares of the variance: Kaimal's (1972) spectrum over open ground, and the
// eddies of a few tree heights that dominate over forests (Raupach 1996).
constexpr float kOpenShares[4] = {0.24f, 0.36f, 0.27f, 0.13f};
constexpr float kForestShares[4] = {0.14f, 0.26f, 0.44f, 0.16f};
// Value noise with smoothstep between uniform values in [-1, 1].
constexpr float kNoiseScale = 2.7f;

std::array<uint32_t, 3> pcg3d(uint32_t x, uint32_t y, uint32_t z) {
  x = x * 1664525u + 1013904223u;
  y = y * 1664525u + 1013904223u;
  z = z * 1664525u + 1013904223u;
  x += y * z;
  y += z * x;
  z += x * y;
  x ^= x >> 16;
  y ^= y >> 16;
  z ^= z >> 16;
  x += y * z;
  y += z * x;
  z += x * y;
  return {x, y, z};
}

Vec3 eddyNoise(float x, float y, float z, int period, uint32_t seed) {
  const float p[3] = {x, y, z};
  int i[3];
  float f[3];
  for (int c = 0; c < 3; ++c) {
    const float base = std::floor(p[c]);
    i[c] = int(base);
    f[c] = p[c] - base;
    f[c] = f[c] * f[c] * (3.0f - 2.0f * f[c]);
  }
  const auto wrap = [&](int v) { return uint32_t(((v % period) + period) % period); };
  Vec3 sum;
  for (int k = 0; k < 8; ++k) {
    const int a = k & 1, b = (k >> 1) & 1, c = k >> 2;
    const float w = (a ? f[0] : 1.0f - f[0]) * (b ? f[1] : 1.0f - f[1]) * (c ? f[2] : 1.0f - f[2]);
    const auto h = pcg3d(wrap(i[0] + a) + 1024u * seed, wrap(i[1] + b), wrap(i[2] + c));
    sum = sum + Vec3{float(h[0] >> 8), float(h[1] >> 8), float(h[2] >> 8)} *
                    (w * 2.0f / 16777216.0f);
  }
  return (sum - Vec3{1.0f, 1.0f, 1.0f}) * kNoiseScale;
}

float wrapped(double v, double period) {
  const double r = std::fmod(v, period);
  return float(r < 0.0 ? r + period : r);
}

} // namespace

Air airOf(const Weather &weather, float heating) {
  Air air;
  air.wind = weather.current().wind;
  const Vec3 offset = weather.windOffsetModulo(kEddyAltitude, kEddyTile);
  air.offsetX = offset.x;
  air.offsetZ = offset.z;
  // Warm air stirs itself, so eddies age in a calm too.
  air.travel = wrapped(weather.travel() + 0.5 * weather.time(), double{kEddyLife} * kEddyTile);
  air.heating = heating;
  return air;
}

// Must match airColumn, columnWind and sourceWind in wind.glsl.
Vec3 WindField::at(const Air &air, Vec3 position, float height) const {
  const WindState &wind = air.wind;
  // Land.
  Vec3 mean = wind.direction * wind.speed10m;
  if (land.size > 0) {
    mean = landWind(land, wind, position.x, position.z, air.heating);
  }
  // Cover.
  CoverAir column = openAir(2.0f);
  if (cover.width > 0) {
    float turn = std::atan2(mean.z, mean.x) * 4.0f / std::numbers::pi_v<float>;
    turn = turn < 0.0f ? turn + 8.0f : turn;
    const uint32_t first = uint32_t(turn) % 8;
    const float between = turn - std::floor(turn);
    const float u = std::clamp((position.x - cover.originX) / cover.cell - 0.5f, 0.0f,
                               float(cover.width - 1));
    const float v = std::clamp((position.z - cover.originZ) / cover.cell - 0.5f, 0.0f,
                               float(cover.height - 1));
    column = {0.0f, 0.0f, 0.0f, 0.0f};
    for (uint32_t k = 0; k < 8; ++k) {
      const uint32_t i = std::min(uint32_t(u) + (k & 1), cover.width - 1);
      const uint32_t j = std::min(uint32_t(v) + ((k >> 1) & 1), cover.height - 1);
      const uint32_t d = (first + (k >> 2)) % 8;
      const float fu = u - std::floor(u), fv = v - std::floor(v);
      const float w = (k & 1 ? fu : 1.0f - fu) * (k & 2 ? fv : 1.0f - fv) *
                      (k & 4 ? between : 1.0f - between);
      const CoverAir texel =
          unpackCoverAir(cover.air[(size_t{d} * cover.height + j) * cover.width + i]);
      column.height += w * texel.height;
      column.top += w * texel.top;
      column.low += w * texel.low;
      column.friction += w * texel.friction;
    }
  }
  // Eddies.
  const float forest = smooth(0.08f, 0.12f, column.friction);
  Vec3 eddies;
  for (int n = 0; n < 4; ++n) {
    const float size = kEddySizes[n];
    const float share = std::sqrt(kOpenShares[n] + (kForestShares[n] - kOpenShares[n]) * forest);
    eddies = eddies + eddyNoise((position.x - air.offsetX) / size, (position.z - air.offsetZ) / size,
                                air.travel / (kEddyLife * size), int(kEddyTile / size),
                                uint32_t(n)) *
                          share;
  }
  const float profile = coverProfile(column, height);
  // Panofsky and Dutton 1984: 2.4, 1.9 and 1.25 times the friction velocity;
  // less in the cover, but not as much less as the mean wind. The lee of a
  // hill is as turbulent as open ground; the sun adds its own stirring.
  const float inside = height < column.height ? 0.8f * std::sqrt(profile / column.top) : 1.0f;
  const float friction = column.friction * wind.speed10m * wind.gustiness / 0.3f;
  const float warmth = 0.75f * std::max(air.heating, 0.0f);
  const auto stir = [&](float share, float warm) {
    return inside * std::sqrt(share * share * friction * friction + warm * warm * warmth * warmth);
  };
  const float speed = length(mean);
  const Vec3 along = speed > 1e-4f ? mean * (1.0f / speed) : wind.direction;
  const Vec3 across{-along.z, 0.0f, along.x};
  // Gusts are short and strong, lulls long, most of all in a forest.
  const float gust = eddies.x + (0.05f + 0.1f * forest) * (eddies.x * eddies.x - 1.0f);
  const float lift = std::min(height / 10.0f, 1.0f);
  Vec3 result = mean * profile + along * (gust * stir(2.4f, 1.0f)) +
                across * (eddies.z * stir(1.9f, 1.0f)) +
                Vec3{0.0f, eddies.y * lift * stir(1.25f, 0.6f), 0.0f};
  for (const WindSource &source : sources) {
    const Vec3 from = position - source.position;
    const float r = length(from) / source.radius;
    const float ring = r * std::exp(0.5f - 0.5f * r * r);
    const Vec3 out = from * (1.0f / std::max(length(from), 1e-4f));
    result = result + source.velocity * std::exp(-r * r) + out * (source.outward * ring) +
             Vec3{-out.z, 0.0f, out.x} * (source.swirl * ring);
  }
  return result;
}

WindSource parseWindSource(const std::string &text) {
  WindSource source;
  int used = 0;
  const int count =
      std::sscanf((text + "\n").c_str(), "%f,%f,%f,%f,%f%n,%f%n", &source.position.x,
                  &source.position.y, &source.position.z, &source.radius, &source.outward, &used,
                  &source.swirl, &used);
  if (count < 5 || size_t(used) != text.size() || !(source.radius > 0.0f)) {
    throw std::invalid_argument("a wind source is X,Y,Z,RADIUS,OUTWARD[,SWIRL]: meters, m/s");
  }
  return source;
}

} // namespace meridian
