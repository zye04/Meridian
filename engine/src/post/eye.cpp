#include "meridian/post/eye.h"

#include <algorithm>
#include <cmath>

namespace meridian {

float hunt(float card, float screenWhite) {
  const auto factor = [](float white) {
    const float l = std::max(white, 1e-6f), k = 1.0f / (l + 1.0f), k4 = k * k * k * k; // l: five times a fifth of white
    return std::pow(0.2f * k4 * l + 0.1f * (1.0f - k4) * (1.0f - k4) * std::cbrt(l), 0.25f);
  };
  return factor(card) / factor(screenWhite);
}

// Gran Turismo 7's tone mapping operator, after the sample published with "Driving Toward Reality"
// (SIGGRAPH 2025). grade_lut.comp has the same.
//
// MIT License
//
// Copyright (c) 2025 Polyphony Digital Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
namespace {

constexpr float kPaperWhite = 2.5f; // of the operator's own units, 100 cd/m^2

float smooth(float x, float a, float b) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// SMPTE ST 2084, in the operator's units.
constexpr float kM1 = 0.1593017578125f, kM2 = 78.84375f, kC1 = 0.8359375f, kC2 = 18.8515625f, kC3 = 18.6875f;
float toPq(float v) {
  const float y = std::pow(std::max(v, 0.0f) / 100.0f, kM1);
  return std::exp2(kM2 * (std::log2(kC1 + kC2 * y) - std::log2(1.0f + kC3 * y)));
}
float fromPq(float n) {
  const float p = std::pow(std::clamp(n, 0.0f, 1.0f), 1.0f / kM2);
  return 100.0f * std::pow(std::max(p - kC1, 0.0f) / (kC2 - kC3 * p), 1.0f / kM1);
}

Vec3 toIctcp(Vec3 c) {
  const float l = toPq((c.x * 1688.0f + c.y * 2146.0f + c.z * 262.0f) / 4096.0f);
  const float m = toPq((c.x * 683.0f + c.y * 2951.0f + c.z * 462.0f) / 4096.0f);
  const float s = toPq((c.x * 99.0f + c.y * 309.0f + c.z * 3688.0f) / 4096.0f);
  return {(2048.0f * l + 2048.0f * m) / 4096.0f, (6610.0f * l - 13613.0f * m + 7003.0f * s) / 4096.0f,
          (17933.0f * l - 17390.0f * m - 543.0f * s) / 4096.0f};
}
Vec3 fromIctcp(Vec3 c) {
  const float l = fromPq(c.x + 0.00860904f * c.y + 0.11103f * c.z);
  const float m = fromPq(c.x - 0.00860904f * c.y - 0.11103f * c.z);
  const float s = fromPq(c.x + 0.560031f * c.y - 0.320627f * c.z);
  return {std::max(3.43661f * l - 2.50645f * m + 0.0698454f * s, 0.0f), std::max(-0.79133f * l + 1.9836f * m - 0.192271f * s, 0.0f),
          std::max(-0.0259499f * l - 0.0989137f * m + 1.12486f * s, 0.0f)};
}

float curve(float x, float peak) {
  constexpr float kAlpha = 0.25f, kMiddle = 0.538f, kStraight = 0.444f, kToe = 1.280f;
  if (x < 0.0f) {
    return 0.0f;
  }
  if (x < kStraight * peak) {
    const float straight = smooth(x, 0.0f, kMiddle);
    return (1.0f - straight) * kMiddle * std::pow(x / kMiddle, kToe) + straight * x;
  }
  const float k = (kStraight - 1.0f) / (kAlpha - 1.0f);
  return peak * kStraight + peak * k - peak * k * std::exp(kStraight / k) * std::exp(-x / (k * peak));
}

} // namespace

Vec3 toScreen(Vec3 rec2020, float peak) {
  const float most = kPaperWhite * peak;
  const Vec3 c = rec2020 * kPaperWhite, each{curve(c.x, most), curve(c.y, most), curve(c.z, most)};
  const Vec3 seen = toIctcp(c), curved = toIctcp(each);
  const float chroma = 1.0f - smooth(seen.x / toIctcp({most, most, most}).x, 0.98f, 1.16f);
  const Vec3 kept = fromIctcp({curved.x, seen.y * chroma, seen.z * chroma}), both = each * 0.4f + kept * 0.6f;
  return Vec3{std::min(both.x, most), std::min(both.y, most), std::min(both.z, most)} * (1.0f / kPaperWhite);
}

} // namespace meridian
