#include <meridian/lighting/global_illumination.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>

namespace meridian {

namespace {

constexpr float kY00 = 0.282095f;
constexpr float kY1 = 0.488603f;

float level2(uint32_t level) { return static_cast<float>(1u << level); }

} // namespace

float giSpacing(uint32_t level) { return kGiSpacing0 * level2(level); }

float giSliceBase(uint32_t level) { return kGiSliceBase0 * level2(level); }

float giSliceHeight(uint32_t level, float slice) {
  return giSliceBase(level) * (std::exp2(slice) - 1.0f);
}

float giSliceCoordinate(uint32_t level, float height) {
  if (height <= 0.0f) {
    return 0.0f;
  }
  const float t = std::log2(1.0f + height / giSliceBase(level));
  return std::min(t, static_cast<float>(kGiSlices - 1));
}

std::array<int32_t, 2> giClipmapOrigin(float spacing, int32_t columns, float x, float z) {
  return {static_cast<int32_t>(std::floor(x / spacing)) - columns / 2,
          static_cast<int32_t>(std::floor(z / spacing)) - columns / 2};
}

uint32_t giPeriod(uint32_t level) { return 8u << std::min(level, 2u); }

uint32_t giOverBudget(uint32_t fresh, uint32_t budget, bool reset, uint32_t overRun) {
  if (budget == 0 || reset || fresh <= budget || overRun >= kGiMaxOverBudgetRun) {
    return 0;
  }
  return fresh > 2 * budget ? 2 : 1;
}

uint32_t giScrolledColumns(std::array<int32_t, 2> previous, std::array<int32_t, 2> current,
                           int32_t columns) {
  const int64_t dx = std::min<int64_t>(std::abs(int64_t{current[0]} - previous[0]), columns);
  const int64_t dz = std::min<int64_t>(std::abs(int64_t{current[1]} - previous[1]), columns);
  return static_cast<uint32_t>(dx * columns + dz * columns - dx * dz);
}

uint32_t giToroidal(int32_t column, int32_t columns) {
  return static_cast<uint32_t>(((column % columns) + columns) % columns);
}

void addRadianceSample(ShL1 &sh, Vec3 direction, Vec3 radiance, float weight) {
  const float basis[4] = {kY00, kY1 * direction.y, kY1 * direction.z, kY1 * direction.x};
  for (int i = 0; i < 4; ++i) {
    sh.c[i] = sh.c[i] + radiance * (basis[i] * weight);
  }
}

namespace {

// The cosine-convolved L1 irradiance is the linear function E0 + E1 . n
// (E0 = pi Y00 c0, E1 = 2 pi / 3 Y1 c1). It goes negative when |E1| > E0,
// so it is clamped at zero; that is exact for a hemisphere of light (E1 = E0).
// Geomerics' non-negative reconstruction (Hazel, "Reading between the
// lines") was measured instead and overshoots that peak by 17%.
float irradianceChannel(float c0, float cy, float cz, float cx, Vec3 n) {
  constexpr float pi = std::numbers::pi_v<float>;
  const float e0 = pi * kY00 * c0;
  const float e1 = (2.0f * pi / 3.0f) * kY1;
  return std::max(e0 + e1 * (cx * n.x + cy * n.y + cz * n.z), 0.0f);
}

} // namespace

Vec3 shIrradiance(const ShL1 &sh, Vec3 normal) {
  const auto &c = sh.c;
  return {irradianceChannel(c[0].x, c[1].x, c[2].x, c[3].x, normal),
          irradianceChannel(c[0].y, c[1].y, c[2].y, c[3].y, normal),
          irradianceChannel(c[0].z, c[1].z, c[2].z, c[3].z, normal)};
}

float leafPhase(float cosBeta, float reflectance, float transmittance) {
  constexpr float pi = std::numbers::pi_v<float>;
  const float c = std::clamp(cosBeta, -1.0f, 1.0f);
  const float b = std::acos(c);
  const float gamma = (reflectance + transmittance) / (3.0f * pi) * (std::sin(b) - b * c) +
                      transmittance / 3.0f * c;
  return gamma / (0.5f * pi);
}

} // namespace meridian
