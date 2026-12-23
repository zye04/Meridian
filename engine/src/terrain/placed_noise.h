#pragma once

// Chance and noise that depend on nothing but place, and small helpers: what the made
// land (rock.cpp, ground_cover.cpp) is built with.

#include <meridian/math/vec3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace meridian::placed {

template <typename Work> inline void inParallel(int count, Work &&work) {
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

inline float clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
inline float smooth(float a, float b, float x) {
  x = clamp01((x - a) / (b - a));
  return x * x * (3.0f - 2.0f * x);
}
inline Vec3 times(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline Vec3 blend(Vec3 a, Vec3 b, float t) { return a * (1.0f - t) + b * t; }
inline Vec3 vec(const std::array<float, 3> &a) { return {a[0], a[1], a[2]}; }

// Chance that depends on nothing but its keys. Negative places wrap, as they should.
inline uint32_t mixKeys(uint32_t a, uint32_t b = 0, uint32_t c = 0) {
  uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  h *= 0x297A2D39u;
  return h ^ h >> 15;
}
inline float chance(uint32_t a, uint32_t b = 0, uint32_t c = 0) {
  return static_cast<float>(mixKeys(a, b, c) >> 8) * 0x1p-24f;
}
inline float bell(uint32_t a, uint32_t b, uint32_t c) {
  return std::sqrt(-2.0f * std::log(std::max(chance(a, b, c * 2 + 101), 1e-6f))) *
         std::cos(6.2831853f * chance(a, b, c * 2 + 102));
}

// Gradient noise, about -1 to 1.
inline float noise(float x, float y, uint32_t seed) {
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
inline float layers(float x, float y, uint32_t seed, int octaves, float gain = 0.5f) {
  float height = 1.0f, sum = 0.0f;
  for (int i = 0; i < octaves; ++i, height *= gain, x *= 2.03f, y *= 2.03f) {
    sum += height * noise(x, y, seed + static_cast<uint32_t>(i) * 17);
  }
  return sum;
}
// layers(), without what is finer than `wide` metres: it is its own average. As in stand_place.glsl.
inline float layersTo(float x, float y, float frequency, uint32_t seed, int octaves, float wide) {
  x *= frequency;
  y *= frequency;
  float height = 1.0f, sum = 0.0f, across = wide * frequency;
  for (int i = 0; i < octaves && across < 0.9f; ++i, height *= 0.5f, x *= 2.03f, y *= 2.03f, across *= 2.03f) {
    sum += height * noise(x, y, seed + static_cast<uint32_t>(i) * 17);
  }
  return sum;
}

} // namespace meridian::placed
