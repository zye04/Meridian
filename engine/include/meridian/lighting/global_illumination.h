#pragma once

#include <meridian/math/vec3.h>

#include <array>
#include <cstdint>

namespace meridian {

inline constexpr uint32_t kGiLevels = 5;
inline constexpr int32_t kGiColumns = 48;
inline constexpr uint32_t kGiSlices = 8;
inline constexpr float kGiSpacing0 = 2.0f;
inline constexpr float kGiSliceBase0 = 0.25f;
inline constexpr uint32_t kGiGroundLevels = 4;
inline constexpr int32_t kGiGroundTexels = 256;
inline constexpr float kGiGroundTexel0 = 1.0f;
inline constexpr uint32_t kGiRays = 64;
inline constexpr float kGiHysteresis = 0.95f;

float giSpacing(uint32_t level);
float giSliceBase(uint32_t level);

// Slice heights above a column base grow geometrically: b (2^t - 1).
float giSliceHeight(uint32_t level, float slice);
// Inverse of giSliceHeight, clamped to [0, kGiSlices - 1].
float giSliceCoordinate(uint32_t level, float height);

// First column index of a window of `columns` centred on (x, z); serves the
// probe columns and the ground cache texels.
std::array<int32_t, 2> giClipmapOrigin(float spacing, int32_t columns, float x, float z);
uint32_t giToroidal(int32_t column, int32_t columns);
// Columns of a columns x columns window that hold a different column after
// its origin moved from `previous` to `current` (they scroll in, untraced).
uint32_t giScrolledColumns(std::array<int32_t, 2> previous, std::array<int32_t, 2> current,
                           int32_t columns);
// A level's periodic update period in frames (gi_probes.comp): every 8th
// probe of level 0 per frame, every 16th of level 1, every 32nd beyond.
uint32_t giPeriod(uint32_t level);
// Consecutive frames over the fresh budget after which one frame is traced
// as if within it, so the periodic share cannot stall for a whole flight.
inline constexpr uint32_t kGiMaxOverBudgetRun = 32;
// The fresh-probe budget's verdict for a frame (setGiFreshBudget): 0 within
// it (or no budget, a reset frame, which traces everything, or after
// kGiMaxOverBudgetRun frames over it in a row: overRun counts them), 1 over
// it (the periodic share waits), 2 over twice it (the frame binds the
// half-ray pipeline as well).
uint32_t giOverBudget(uint32_t fresh, uint32_t budget, bool reset, uint32_t overRun);

// Radiance projected on L1 SH, per colour channel: c[0] is Y00, c[1..3] are
// Y1m ordered {y, z, x}.
struct ShL1 {
  std::array<Vec3, 4> c;
};

void addRadianceSample(ShL1 &sh, Vec3 direction, Vec3 radiance, float weight);
Vec3 shIrradiance(const ShL1 &sh, Vec3 normal);

// Bi-Lambertian leaves with a spherical leaf-angle distribution (Shultis &
// Myneni 1988): the area scattering phase function over pi G (G = 1/2), so
// it integrates over the sphere to reflectance + transmittance. cosBeta is
// between the light's travel direction and the scattered direction.
float leafPhase(float cosBeta, float reflectance, float transmittance);

} // namespace meridian
