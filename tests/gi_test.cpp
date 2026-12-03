#include <doctest/doctest.h>
#include <meridian/lighting/global_illumination.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <random>

using namespace meridian;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

std::vector<Vec3> fibonacciDirections(int n) {
  std::vector<Vec3> d;
  const float golden = kPi * (3.0f - std::sqrt(5.0f));
  for (int i = 0; i < n; ++i) {
    const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
    const float r = std::sqrt(1.0f - y * y);
    const float a = golden * static_cast<float>(i);
    d.push_back({r * std::cos(a), y, r * std::sin(a)});
  }
  return d;
}

} // namespace

TEST_CASE("gi slice coordinate inverts slice height") {
  for (uint32_t k = 0; k < kGiLevels; ++k) {
    for (uint32_t t = 0; t < kGiSlices; ++t) {
      const float ft = static_cast<float>(t);
      CHECK(giSliceCoordinate(k, giSliceHeight(k, ft)) == doctest::Approx(ft).epsilon(1e-5));
    }
  }
  CHECK(giSliceCoordinate(0, -1.0f) == 0.0f);
  CHECK(giSliceCoordinate(0, 1e6f) == 7.0f);
  CHECK(giSliceHeight(0, 7.0f) == 31.75f);
  CHECK(giSliceHeight(4, 7.0f) == 508.0f);
}

TEST_CASE("gi clipmap origin and toroidal wrap") {
  const auto o = giClipmapOrigin(2.0f, 48, 0.9f, -0.1f);
  CHECK(o[0] == -24);
  CHECK(o[1] == -25);
  const auto far = giClipmapOrigin(2.0f, 48, 1e5f, 0.0f);
  const int32_t column = static_cast<int32_t>(std::floor(1e5f / 2.0f));
  CHECK(far[0] <= column);
  CHECK(column < far[0] + 48);
  CHECK(giToroidal(-1, 48) == 47);
  CHECK(giToroidal(48, 48) == 0);
}

TEST_CASE("gi scrolled columns count the window's new columns") {
  CHECK(giScrolledColumns({3, 4}, {3, 4}, 48) == 0);
  CHECK(giScrolledColumns({3, 4}, {4, 4}, 48) == 48);
  CHECK(giScrolledColumns({3, 4}, {1, 4}, 48) == 96);
  // One column and one row share a corner.
  CHECK(giScrolledColumns({3, 4}, {4, 3}, 48) == 95);
  CHECK(giScrolledColumns({0, 0}, {100, 0}, 48) == 48 * 48);
  CHECK(giScrolledColumns({0, 0}, {-60, 70}, 48) == 48 * 48);
}

TEST_CASE("gi sh irradiance of uniform radiance is pi L") {
  ShL1 sh;
  const auto dirs = fibonacciDirections(4096);
  for (const Vec3 &d : dirs) {
    addRadianceSample(sh, d, {2.0f, 1.0f, 0.5f}, 4.0f * kPi / 4096.0f);
  }
  const Vec3 axes[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  for (const Vec3 &n : axes) {
    const Vec3 e = shIrradiance(sh, n);
    CHECK(e.x == doctest::Approx(kPi * 2.0f).epsilon(1e-2));
    CHECK(e.y == doctest::Approx(kPi * 1.0f).epsilon(1e-2));
    CHECK(e.z == doctest::Approx(kPi * 0.5f).epsilon(1e-2));
  }
}

TEST_CASE("gi sh irradiance of an upper hemisphere stays non-negative") {
  ShL1 sh;
  const auto dirs = fibonacciDirections(4096);
  for (const Vec3 &d : dirs) {
    if (d.y > 0.0f) {
      addRadianceSample(sh, d, {1.0f, 1.0f, 1.0f}, 4.0f * kPi / 4096.0f);
    }
  }
  CHECK(shIrradiance(sh, {0, 1, 0}).x == doctest::Approx(kPi).epsilon(0.05));
  CHECK(shIrradiance(sh, {0, -1, 0}).x <= 0.1f);
  std::mt19937 rng(7);
  std::normal_distribution<float> gauss;
  for (int i = 0; i < 100; ++i) {
    const Vec3 n = normalize(Vec3{gauss(rng), gauss(rng), gauss(rng)});
    const Vec3 e = shIrradiance(sh, n);
    CHECK(e.x >= 0.0f);
    CHECK(e.y >= 0.0f);
    CHECK(e.z >= 0.0f);
  }
}

TEST_CASE("leafPhase integrates to the scattering albedo") {
  const std::array<std::array<float, 2>, 3> leaves{{{0.1f, 0.1f}, {0.05f, 0.2f}, {0.3f, 0.0f}}};
  for (const auto &[r, t] : leaves) {
    constexpr int kSteps = 4096;
    double sum = 0.0;
    for (int i = 0; i < kSteps; ++i) {
      const double b = (i + 0.5) * kPi / kSteps;
      sum += leafPhase(static_cast<float>(std::cos(b)), r, t) * std::sin(b);
    }
    CHECK(2.0 * kPi * sum * kPi / kSteps == doctest::Approx(r + t).epsilon(1e-3));
  }
}

TEST_CASE("leafPhase forward is transmission, backward is reflection") {
  CHECK(leafPhase(1.0f, 0.0f, 0.2f) > 0.0f);
  CHECK(leafPhase(1.0f, 0.2f, 0.0f) == doctest::Approx(0.0f));
  CHECK(leafPhase(-1.0f, 0.2f, 0.0f) > leafPhase(-1.0f, 0.0f, 0.2f));
  // Light transmitted through a leaf leaves on the far side: never straight back.
  CHECK(leafPhase(-1.0f, 0.0f, 0.2f) == doctest::Approx(0.0f));
}

// The phase is the mean over uniform leaf normals of |mu'| |mu| times rho
// (outgoing on the incident side) or tau (far side), scaled by 2 / pi so it
// integrates to rho + tau.
TEST_CASE("leafPhase matches the integral over spherical leaf normals") {
  const std::vector<Vec3> normals = fibonacciDirections(200000);
  const Vec3 in{0.0f, 0.0f, 1.0f};
  const std::array<std::array<float, 2>, 3> leaves{{{0.0f, 0.2f}, {0.2f, 0.0f}, {0.1f, 0.15f}}};
  for (const auto &[r, t] : leaves) {
    for (const float b : {0.0f, 0.6f, 1.2f, 1.9f, 2.6f, kPi}) {
      const Vec3 out{std::sin(b), 0.0f, std::cos(b)};
      double sum = 0.0;
      for (const Vec3 &n : normals) {
        const float mi = n.x * in.x + n.y * in.y + n.z * in.z;
        const float mo = n.x * out.x + n.y * out.y + n.z * out.z;
        sum += std::abs(mi * mo) * (mi * mo > 0.0f ? t : r);
      }
      const double expected = 2.0 / kPi * sum / static_cast<double>(normals.size());
      CHECK(leafPhase(std::cos(b), r, t) == doctest::Approx(expected).epsilon(1e-3).scale(0.2));
    }
  }
}

// The fresh-probe budget defers a skipped periodic share: the phase counts
// only frames within the budget, so every (level, residue) is still traced
// on a straight flight that keeps scrolling levels over the budget at a
// fixed step (with the frame index as the phase, 1/16 of level 1 and 2/32
// of levels 2-4 were never traced at 30 m/s along an axis). With every
// frame over the budget (N = 256 at 150 m/s) the forced frame after
// kGiMaxOverBudgetRun keeps the share going.
namespace {
struct BudgetFlight {
  bool allTraced = true;
  int32_t worstGapOverPeriod = 0; // the longest wait, in periods (rounded up)
  int32_t worstExcess = 0;        // the longest wait past one period, in frames
  uint32_t over = 0;
};

BudgetFlight flyWithBudget(float speed, bool diagonal, uint32_t budget) {
  const float vx = diagonal ? speed / std::sqrt(2.0f) : speed;
  const float vz = diagonal ? vx : 0.0f;
  float x = 0.3f;
  float z = 0.7f;
  std::array<std::array<int32_t, 2>, kGiLevels> origins{};
  for (uint32_t k = 0; k < kGiLevels; ++k) {
    origins[k] = giClipmapOrigin(giSpacing(k), kGiColumns, x, z);
  }
  std::array<std::array<int32_t, 32>, kGiLevels> last{};
  for (auto &level : last) {
    level.fill(-1);
  }
  BudgetFlight result;
  uint32_t skipped = 0;
  uint32_t run = 0;
  constexpr uint32_t kFrames = 7200;
  for (uint32_t frame = 1; frame <= kFrames; ++frame) {
    x += vx / 60.0f;
    z += vz / 60.0f;
    uint32_t fresh = 0;
    for (uint32_t k = 0; k < kGiLevels; ++k) {
      const auto origin = giClipmapOrigin(giSpacing(k), kGiColumns, x, z);
      fresh += giScrolledColumns(origins[k], origin, kGiColumns) * kGiSlices;
      origins[k] = origin;
    }
    const uint32_t verdict = giOverBudget(fresh, budget, false, run);
    run = verdict != 0 ? run + 1 : 0;
    skipped += verdict != 0 ? 1 : 0;
    result.over += verdict != 0 ? 1 : 0;
    if (verdict != 0) {
      continue;
    }
    const uint32_t phase = frame - skipped;
    for (uint32_t k = 0; k < kGiLevels; ++k) {
      const auto period = static_cast<int32_t>(giPeriod(k));
      int32_t &previous = last[k][phase & static_cast<uint32_t>(period - 1)];
      if (previous >= 0) {
        const int32_t gap = static_cast<int32_t>(frame) - previous;
        result.worstExcess = std::max(result.worstExcess, gap - period);
        result.worstGapOverPeriod =
            std::max(result.worstGapOverPeriod, (gap + period - 1) / period);
      }
      previous = static_cast<int32_t>(frame);
    }
  }
  for (uint32_t k = 0; k < kGiLevels; ++k) {
    for (uint32_t r = 0; r < giPeriod(k); ++r) {
      result.allTraced = result.allTraced && last[k][r] > static_cast<int32_t>(kFrames) - 1100;
    }
  }
  return result;
}
} // namespace

TEST_CASE("gi fresh budget defers the periodic share") {
  for (const float speed : {30.0f, 150.0f}) {
    for (const bool diagonal : {false, true}) {
      CAPTURE(speed);
      CAPTURE(diagonal);
      const BudgetFlight flight = flyWithBudget(speed, diagonal, 1024);
      CHECK(flight.over > 0);
      CHECK(flight.allTraced);
      // Past its period a residue waits only for the over-budget frames
      // that fell in between.
      CHECK(flight.worstExcess <= 40);
    }
  }
}

TEST_CASE("gi fresh budget forces a frame within it after a long over-budget run") {
  CHECK(giOverBudget(5000, 256, false, kGiMaxOverBudgetRun - 1) == 2);
  CHECK(giOverBudget(5000, 256, false, kGiMaxOverBudgetRun) == 0);
  CHECK(giOverBudget(5000, 0, false, 0) == 0);
  CHECK(giOverBudget(5000, 256, true, 0) == 0);
  for (const bool diagonal : {false, true}) {
    CAPTURE(diagonal);
    // Every frame scrolls more than 256 fresh probes at 150 m/s: all but
    // the forced one in kGiMaxOverBudgetRun + 1 are over the budget.
    const BudgetFlight flight = flyWithBudget(150.0f, diagonal, 256);
    CHECK(flight.over >= 7200 * kGiMaxOverBudgetRun / (kGiMaxOverBudgetRun + 1));
    CHECK(flight.allTraced);
    CHECK(flight.worstGapOverPeriod <= static_cast<int32_t>(kGiMaxOverBudgetRun) + 1);
  }
}
