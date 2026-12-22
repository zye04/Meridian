// Writes clouds as the engine reads them (engine/src/sky/cloud_volume.cpp): only
// air that holds cloud, as bricks of 8^3 cells (11^3 samples: one before and two
// after repeat the neighbours', so a brick filters on its own, smoothly too), one
// byte a sample. Each
// level halves the detail of the one before. With them, the wind the clouds move
// in, coarser.
//
// A byte above kZero is the square root of the extinction over the file's largest.
// Below it, air without cloud keeps how much water it lacks, as the extinction that
// water would have: cut at zero after filtering, a sheet of cloud thinner than a
// cell stays a sheet, and edges fall between the cells. Zero instead of the lack
// left rows of beads.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace clouds {

constexpr int kBrick = 8, kSamples = 11, kLevels = 5, kBrickBytes = kSamples * kSamples * kSamples;
constexpr int kZero = 64;
constexpr float kClear = 3e-4f; // 1/m: 3 % of the light over 100 m; less is left out

// The mean wind (m/s) of blocks of cells: x, up, z of each, x fastest, up slowest.
struct Wind {
  int across = 0, up = 0;
  float cell = 0, cellUp = 0;
  std::vector<float> v;
};

inline void need(bool ok, const char *what) {
  if (!ok) {
    fprintf(stderr, "pack: %s\n", what);
    exit(1);
  }
}

inline uint8_t code(float e, float peak) {
  const float root = std::sqrt(std::min(std::fabs(e) / peak, 1.f)) * float(255 - kZero);
  return uint8_t(std::clamp(int(std::lround(float(kZero) + (e < 0 ? -root : root))), 0, 255));
}

// `seconds`: when this moment comes in its series.
// e: extinction (below zero: what clear air lacks), x fastest, then z, then up; `floor` the height of its lowest cell (m).
inline void pack(const std::string &path, const float *e, int n, int k, float cell, float cellUp, float floor,
                 const Wind &wind, float seconds = 0,
                 float clear = kClear) {
  const int whole = kBrick << (kLevels - 1);
  need(n % whole == 0, "the width must be a multiple of 128 cells");
  // Bricks count from the ground: `under` empty cells below, and full bricks above.
  const int under = int(std::lround(floor / cellUp));
  need(std::fabs(under * cellUp - floor) < .01f, "the floor must be a whole number of cells up");
  int high = (under + k + whole - 1) / whole * whole, across = n, first = under, rows = k;
  float peak = 0;
  double shade = 0;
  const size_t layer = size_t(n) * n;
#pragma omp parallel for reduction(max : peak)
  for (int z = 0; z < k; ++z)
    for (size_t a = 0; a < layer; ++a) peak = std::max(peak, e[z * layer + a]);
  peak = std::max(peak, 4 * clear);
#pragma omp parallel for reduction(+ : shade)
  for (int j = 0; j < n; ++j)
    for (int i = 0; i < n; ++i) {
      float depth = 0;
      for (int z = 0; z < k; ++z) depth += std::max(e[z * layer + size_t(j) * n + i], 0.f);
      shade += 1 - 1 / (1 + .1f * depth * cellUp);
    }
  struct Level {
    uint32_t across, up, first, bricks;
    float cell, cellUp;
  };
  std::vector<Level> levels;
  std::vector<uint32_t> index;
  std::vector<uint8_t> samples;
  std::vector<float> coarse;
  const float *at = e;
  uint32_t count = 0;
  for (int l = 0; l < kLevels; ++l) {
    const int bx = across / kBrick, bz = high / kBrick;
    const size_t plane = size_t(across) * across;
    auto value = [&](int x, int y, int z) {
      z -= first;
      if (z < 0 || z >= rows) return -1.f;
      return at[z * plane + size_t(y % across) * across + x % across];
    };
    const size_t bricks = size_t(bx) * bx * bz;
    std::vector<uint8_t> full(bricks);
    // The bricks of each layer, then joined in order.
    std::vector<std::vector<uint8_t>> parts(bz);
#pragma omp parallel for schedule(dynamic)
    for (int b = 0; b < bz; ++b) {
      uint8_t s[kBrickBytes];
      for (int y = 0; y < bx; ++y)
        for (int x = 0; x < bx; ++x) {
          uint8_t top = 0;
          uint8_t *o = s;
          for (int c = 0; c < kSamples; ++c)
            for (int d = 0; d < kSamples; ++d)
              for (int f = 0; f < kSamples; ++f) {
                const float v = value(x * kBrick + f - 1 + across, y * kBrick + d - 1 + across, b * kBrick + c - 1);
                *o = clouds::code(v, peak);
                top = std::max(top, *o++);
              }
          if (top <= clouds::code(clear, peak)) continue;
          full[(size_t(b) * bx + y) * bx + x] = 1;
          parts[b].insert(parts[b].end(), s, s + kBrickBytes);
        }
    }
    // Empty bricks: how many bricks away the nearest cloud is (a box), so rays jump.
    std::vector<uint8_t> away(bricks, 63), near = full, grown;
    for (int d = 1; d < 63; ++d) {
      grown = near;
      for (int axis = 0; axis < 3; ++axis) {
        const std::vector<uint8_t> from = grown;
#pragma omp parallel for
        for (int b = 0; b < bz; ++b)
          for (int y = 0; y < bx; ++y)
            for (int x = 0; x < bx; ++x) {
              auto get = [&](int s) -> int {
                const int X = axis == 0 ? (x + s + bx) % bx : x, Y = axis == 1 ? (y + s + bx) % bx : y;
                const int B = axis == 2 ? b + s : b;
                return B < 0 || B >= bz ? 0 : from[(size_t(B) * bx + Y) * bx + X];
              };
              grown[(size_t(b) * bx + y) * bx + x] |= get(-1) | get(1);
            }
      }
      bool changed = false;
      for (size_t a = 0; a < bricks; ++a)
        if (grown[a] && !near[a]) away[a] = uint8_t(d), changed = true;
      near = grown;
      if (!changed) break;
    }
    Level level{uint32_t(bx), uint32_t(bz), uint32_t(index.size()), 0, cell * float(1 << l), cellUp * float(1 << l)};
    for (size_t a = 0; a < bricks; ++a) index.push_back(full[a] ? count + level.bricks++ : 0x80000000u | away[a]);
    count += level.bricks;
    levels.push_back(level);
    for (auto &p : parts) {
      samples.insert(samples.end(), p.begin(), p.end());
      std::vector<uint8_t>().swap(p);
    }
    if (l + 1 == kLevels) break;
    const int across2 = across / 2, first2 = first / 2, rows2 = (first + rows + 1) / 2 - first2;
    std::vector<float> next(size_t(across2) * across2 * rows2);
#pragma omp parallel for
    for (int z = 0; z < rows2; ++z)
      for (int y = 0; y < across2; ++y)
        for (int x = 0; x < across2; ++x) {
          float v = 0;
          for (int c = 0; c < 8; ++c) v += std::max(value(2 * x + (c & 1), 2 * y + (c >> 1 & 1), 2 * (z + first2) + (c >> 2)), 0.f);
          next[(size_t(z) * across2 + y) * across2 + x] = v / 8;
        }
    coarse.swap(next);
    at = coarse.data();
    across = across2, first = first2, rows = rows2, high /= 2;
  }
  float fastest = 1e-3f;
  for (float v : wind.v) fastest = std::max(fastest, std::fabs(v));
  std::vector<int8_t> moves(wind.v.size() / 3 * 4);
  for (size_t a = 0; a < wind.v.size() / 3; ++a)
    for (int c = 0; c < 3; ++c) moves[4 * a + c] = int8_t(std::lround(wind.v[3 * a + c] / fastest * 127));
  FILE *f = fopen(path.c_str(), "wb");
  need(f, "cannot write the file");
  auto put = [&](const void *p, size_t bytes) { need(fwrite(p, 1, bytes, f) == bytes, "the disk is full"); };
  const uint32_t head[4] = {5, uint32_t(kLevels), count, uint32_t(index.size())};
  const float light[2] = {peak, float(shade / double(layer))};
  const uint32_t windSize[2] = {uint32_t(wind.across), uint32_t(wind.up)};
  const float windCell[4] = {wind.cell, wind.cellUp, floor, fastest};
  put("MCLD", 4);
  put(head, 16);
  put(light, 8);
  put(windSize, 8);
  put(windCell, 16);
  put(&seconds, 4);
  put(levels.data(), levels.size() * sizeof(Level));
  put(index.data(), index.size() * 4);
  put(samples.data(), samples.size());
  put(moves.data(), moves.size());
  fclose(f);
  printf("%s: %.1f km, %u bricks, %.1f MB, peak %.3f /m, shade %.2f, wind to %.1f m/s\n", path.c_str(),
         n * cell / 1000, count, double(samples.size()) / 1e6, peak, light[1], fastest);
}

} // namespace clouds
