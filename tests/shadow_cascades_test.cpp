#include <doctest/doctest.h>
#include <meridian/lighting/shadow_cascades.h>

#include <cmath>

using namespace meridian;

namespace {

DVec3 point(const CascadeWindow &w, const LightBasis &b, double x, double y, double sunward) {
  // x, y in units of halfSize; sunward = distance toward the sun from center.
  return w.center + b.u * (x * w.halfSize) + b.v * (y * w.halfSize) + b.d * -sunward;
}

struct Clip {
  double x, y, z;
};

Clip project(const Mat4 &m, DVec3 relative) {
  const Vec3 p = transformPoint(m, {static_cast<float>(relative.x), static_cast<float>(relative.y),
                                    static_cast<float>(relative.z)});
  return {p.x, p.y, p.z};
}

const Vec3 kSuns[] = {normalize(Vec3{0.45f, 0.85f, 0.25f}), normalize(Vec3{0.9f, 0.05f, -0.4f}),
                      {0, 1, 0}};

const CascadeLayout kLayouts[] = {kQuadCascades, kLadderCascades};

CascadeWindow windowFor(uint32_t i, const LightBasis &b, DVec3 camera, Vec3 sun,
                        const CascadeLayout &layout = kQuadCascades) {
  return cascadeWindow(i, b, camera, 2000.0, sun, layout);
}

} // namespace

TEST_CASE("cascade radii") {
  CHECK(cascadeRadius(0) == 20.0);
  CHECK(cascadeRadius(4) == 5120.0);
  for (const CascadeLayout &l : kLayouts) {
    for (uint32_t i = 0; i < l.count; ++i) {
      CHECK(cascadeHalfSize(i, l) > 1.25 * cascadeRadius(i, l));
      const double texel = 2.0 * cascadeHalfSize(i, l) / kShadowMapSize;
      CHECK(cascadeHalfSize(i, l) - 1.25 * cascadeRadius(i, l) == doctest::Approx(4.0 * texel));
    }
  }
}

TEST_CASE("the cascade ladder halves the quad layout's steps to 1280 m, then ends as it does") {
  CHECK(cascadeRadius(0, kLadderCascades) == 20.0);
  CHECK(cascadeRadius(kLadderCascades.count - 1, kLadderCascades) ==
        cascadeRadius(kQuadCascades.count - 1, kQuadCascades));
  for (uint32_t i = 0; i < 4; ++i) {
    // Every quad radius to 1280 m is a ladder radius, at the same texel.
    CHECK(cascadeRadius(2 * i, kLadderCascades) == cascadeRadius(i, kQuadCascades));
    CHECK(cascadeHalfSize(2 * i, kLadderCascades) == cascadeHalfSize(i, kQuadCascades));
  }
  CHECK(cascadeRadius(kLadderCascades.count - 2, kLadderCascades) == kFarCellCascadeRadius);
  // Far cells from the cascade past 1280 m, the last in both.
  for (uint32_t i = 0; i < kQuadCascades.count; ++i) {
    CHECK(castsFarCells(i, kQuadCascades) == (i == 4));
  }
  for (uint32_t i = 0; i < kLadderCascades.count; ++i) {
    CHECK(castsFarCells(i, kLadderCascades) == (i == kLadderCascades.count - 1));
  }
}

TEST_CASE("light basis orthonormal") {
  for (const Vec3 sun : kSuns) {
    const LightBasis b = lightBasis(sun);
    CHECK(std::sqrt(dot(b.u, b.u)) == doctest::Approx(1.0).epsilon(1e-12));
    CHECK(std::sqrt(dot(b.v, b.v)) == doctest::Approx(1.0).epsilon(1e-12));
    CHECK(std::sqrt(dot(b.d, b.d)) == doctest::Approx(1.0).epsilon(1e-12));
    CHECK(std::abs(dot(b.u, b.v)) < 1e-12);
    CHECK(std::abs(dot(b.u, b.d)) < 1e-12);
    CHECK(std::abs(dot(b.v, b.d)) < 1e-12);
    const double len = std::sqrt(double(sun.x) * sun.x + double(sun.y) * sun.y +
                                 double(sun.z) * sun.z);
    CHECK(b.d.x == doctest::Approx(-sun.x / len).epsilon(1e-12));
    CHECK(b.d.y == doctest::Approx(-sun.y / len).epsilon(1e-12));
    CHECK(b.d.z == doctest::Approx(-sun.z / len).epsilon(1e-12));
  }
}

TEST_CASE("light basis: zenith sun") {
  const LightBasis b = lightBasis({0, 1, 0});
  CHECK(std::isfinite(b.u.x + b.u.y + b.u.z + b.v.x + b.v.y + b.v.z));
  CHECK(std::abs(dot(b.u, b.v)) < 1e-12);
  CHECK(b.d.y == -1.0);
}

namespace {

void checkSnapping(DVec3 camera) {
  const Vec3 sun = kSuns[0];
  const LightBasis b = lightBasis(sun);
  for (uint32_t i : {0u, 3u}) {
    const double texel = 2.0 * cascadeHalfSize(i) / kShadowMapSize;
    const double cu = dot(camera, b.u);
    const DVec3 mid = camera + b.u * ((std::floor(cu / texel) + 0.5) * texel - cu);
    const CascadeWindow m = windowFor(i, b, mid, sun);
    const CascadeWindow n = windowFor(i, b, mid + b.u * (0.3 * texel), sun);
    CHECK(dot(m.center, b.u) == doctest::Approx(dot(n.center, b.u)).epsilon(1e-12));
    CHECK(dot(m.center, b.v) == doctest::Approx(dot(n.center, b.v)).epsilon(1e-12));
    const CascadeWindow next = windowFor(i, b, mid + b.u * texel, sun);
    CHECK(std::abs(dot(next.center - m.center, b.u) - texel) < 1e-9);
    CHECK(std::abs(dot(next.center - m.center, b.v)) < 1e-9);
  }
}

} // namespace

TEST_CASE("snapping") { checkSnapping({10.3, 50.0, -20.7}); }

TEST_CASE("snapping far from origin") { checkSnapping({7000.0, 1288.2, 7000.0}); }

TEST_CASE("projection maps the box") {
  for (const Vec3 sun : kSuns) {
    const LightBasis b = lightBasis(sun);
    const CascadeWindow w = windowFor(2, b, {100, 1300, -300}, sun);
    const Mat4 m = cascadeProjection(w, b);
    for (double x : {-1.0, 1.0}) {
      for (double y : {-1.0, 1.0}) {
        const Clip nearC = project(m, point(w, b, x, y, w.depthNear) - w.center);
        const Clip farC = project(m, point(w, b, x, y, -w.depthFar) - w.center);
        CHECK(nearC.x == doctest::Approx(x).epsilon(1e-5));
        CHECK(nearC.y == doctest::Approx(y).epsilon(1e-5));
        CHECK(nearC.z == doctest::Approx(1.0).epsilon(1e-5));
        CHECK(farC.x == doctest::Approx(x).epsilon(1e-5));
        CHECK(farC.y == doctest::Approx(y).epsilon(1e-5));
        CHECK(std::abs(farC.z) < 1e-5);
      }
    }
  }
}

TEST_CASE("planes contain the box") {
  const Vec3 sun = kSuns[0];
  const LightBasis b = lightBasis(sun);
  const CascadeWindow w = windowFor(1, b, {100, 1300, -300}, sun);
  const auto planes = cascadePlanes(w, b);
  const auto signedDistance = [&](int plane, DVec3 relative) {
    const auto &p = planes[plane];
    return p[0] * relative.x + p[1] * relative.y + p[2] * relative.z + p[3];
  };
  for (double x : {-0.9, 0.0, 0.9}) {
    for (double y : {-0.9, 0.0, 0.9}) {
      for (double s : {-0.9 * w.depthFar, 0.0, 0.9 * w.depthNear}) {
        for (int p = 0; p < 6; ++p) {
          CHECK(signedDistance(p, point(w, b, x, y, s) - w.center) >= 0.0);
        }
      }
    }
  }
  // 1 m outside each face: -u, +u, -v, +v, sunward, far.
  const DVec3 outside[6] = {point(w, b, -1, 0, 0) - w.center + b.u * -1.0,
                            point(w, b, 1, 0, 0) - w.center + b.u,
                            point(w, b, 0, -1, 0) - w.center + b.v * -1.0,
                            point(w, b, 0, 1, 0) - w.center + b.v,
                            point(w, b, 0, 0, w.depthNear) - w.center + b.d * -1.0,
                            point(w, b, 0, 0, -w.depthFar) - w.center + b.d};
  for (int p = 0; p < 6; ++p) {
    CHECK(signedDistance(p, outside[p]) == doctest::Approx(-1.0).epsilon(1e-4));
  }
}

TEST_CASE("recenter threshold") {
  const Vec3 sun = kSuns[0];
  const LightBasis b = lightBasis(sun);
  const DVec3 camera{0, 1300, 0};
  for (const CascadeLayout &l : kLayouts) {
    for (uint32_t i = 0; i < l.count; ++i) {
      const CascadeWindow w = windowFor(i, b, camera, sun, l);
      const double margin = cascadeHalfSize(i, l) - cascadeRadius(i, l);
      CHECK_FALSE(needsRecenter(i, w, b, w.center + b.u * (0.49 * margin), l));
      CHECK(needsRecenter(i, w, b, w.center + b.u * (0.51 * margin), l));
      CHECK(needsRecenter(i, w, b, w.center + b.v * (-0.51 * margin), l));
      CHECK_FALSE(needsRecenter(i, w, b, w.center + b.d * (0.49 * margin), l));
      CHECK(needsRecenter(i, w, b, w.center + b.d * (0.51 * margin), l));
    }
  }
}

TEST_CASE("ShadowCascades: sun below horizon") {
  const Vec3 sun = normalize(Vec3{0.9f, -0.05f, -0.4f});
  const LightBasis b = lightBasis(sun);
  for (const CascadeLayout &l : kLayouts) {
    for (uint32_t i = 0; i < l.count; ++i) {
      const CascadeWindow w = windowFor(i, b, {1119, 1355.9, -431}, sun, l);
      CHECK(std::isfinite(w.center.x + w.center.y + w.center.z));
      CHECK(std::isfinite(w.depthNear));
      CHECK(w.depthNear <= kShadowRayLength);
      CHECK(w.depthNear >= 0.0);
      const Mat4 m = cascadeProjection(w, b);
      CHECK(std::isfinite(m.m[2][0] + m.m[3][2]));
    }
  }
}

TEST_CASE("cascadeWindow depthNear") {
  const Vec3 sun{0.8660254f, 0.5f, 0.0f};
  const LightBasis b = lightBasis(sun);
  const double H = cascadeHalfSize(1);
  const CascadeWindow w = cascadeWindow(1, b, {0, 1300, 0}, 2000.0, sun);
  const double expected = (2000.0 - (1300.0 - H)) / 0.5 + H;
  CHECK(w.depthNear == doctest::Approx(expected).epsilon(1e-6));
  CHECK(cascadeWindow(1, b, {0, 5000, 0}, 0.0, sun).depthNear == 0.0);
}

TEST_CASE("scroll moves only the axis past the margin, onto the snapped grid") {
  const Vec3 sun = kSuns[0];
  const LightBasis b = lightBasis(sun);
  for (const CascadeLayout &l : kLayouts) {
    for (uint32_t i = 0; i < l.count; ++i) {
      CascadeWindow w = windowFor(i, b, {1119, 1355.9, -431}, sun, l);
      widenDepth(w);
      const double margin = cascadeHalfSize(i, l) - cascadeRadius(i, l);
      const CascadeScroll still = cascadeScroll(i, w, b, w.center + b.u * (0.49 * margin), 2000.0, sun, l);
      CHECK_FALSE(still.full);
      CHECK(still.du == 0);
      CHECK(still.dv == 0);

      const DVec3 camera = w.center + b.u * (0.51 * margin) + b.v * (0.3 * margin);
      const CascadeScroll s = cascadeScroll(i, w, b, camera, 2000.0, sun, l);
      CHECK_FALSE(s.full);
      CHECK(s.du == static_cast<int32_t>(std::floor(0.51 * margin / w.texel)));
      CHECK(s.dv == 0);
      // The scrolled window lands on the grid a full render at this camera uses.
      const CascadeWindow scrolled = scrolledWindow(w, b, s);
      const CascadeWindow fresh = windowFor(i, b, camera, sun, l);
      CHECK(dot(scrolled.center, b.u) == doctest::Approx(dot(fresh.center, b.u)).epsilon(1e-12));
      CHECK(dot(scrolled.center, b.v) == doctest::Approx(dot(w.center, b.v)).epsilon(1e-12));
      CHECK(dot(scrolled.center, b.d) == doctest::Approx(dot(w.center, b.d)).epsilon(1e-12));
      CHECK_FALSE(needsRecenter(i, scrolled, b, camera, l));
    }
  }
}

TEST_CASE("scroll renders whole past the widened depth or half the map") {
  const Vec3 sun = kSuns[0];
  const LightBasis b = lightBasis(sun);
  CascadeWindow w = windowFor(0, b, {0, 1300, 0}, sun);
  const double depthFar = w.depthFar;
  widenDepth(w);
  CHECK(w.depthFar == doctest::Approx(depthFar + w.halfSize));
  CHECK_FALSE(cascadeScroll(0, w, b, w.center + b.d * (0.99 * w.halfSize), 2000.0, sun).full);
  CHECK(cascadeScroll(0, w, b, w.center + b.d * (1.01 * w.halfSize), 2000.0, sun).full);
  CHECK(cascadeScroll(0, w, b, w.center + b.v * (1.01 * w.halfSize), 2000.0, sun).full);
  CHECK_FALSE(cascadeScroll(0, w, b, w.center + b.v * (0.99 * w.halfSize), 2000.0, sun).full);
}

namespace {

// Steps the camera from start to end the way planSunShadows does with
// scrolling on, and returns the largest shortfall of a scrolled window's
// sunward face against the one a full render would give the camera.
double scrollShortfall(uint32_t i, Vec3 sun, DVec3 start, DVec3 end, int steps) {
  const LightBasis b = lightBasis(sun);
  CascadeWindow w = cascadeWindow(i, b, start, 2000.0, sun);
  widenDepth(w);
  double worst = 0.0;
  for (int k = 1; k <= steps; ++k) {
    const DVec3 camera = start + (end - start) * (static_cast<double>(k) / steps);
    const CascadeScroll s = cascadeScroll(i, w, b, camera, 2000.0, sun);
    if (s.full) {
      w = cascadeWindow(i, b, camera, 2000.0, sun);
      widenDepth(w);
      continue;
    }
    w = scrolledWindow(w, b, s);
    const CascadeWindow needed = cascadeWindow(i, b, camera, 2000.0, sun);
    const double kept = dot(w.center, b.d) - w.depthNear;
    const double want = dot(camera, b.d) - needed.depthNear;
    worst = std::max(worst, kept - want);
    // The window still covers the camera's radius (depth may drift by design).
    const double limit = 0.5 * (cascadeHalfSize(i) - cascadeRadius(i));
    CHECK(std::abs(dot(camera - w.center, b.u)) <= limit + w.texel);
    CHECK(std::abs(dot(camera - w.center, b.v)) <= limit + w.texel);
  }
  return worst;
}

} // namespace

TEST_CASE("scroll keeps the casters' sunward reach while the camera descends") {
  // 15 and 30 degree suns from the side; down 200 m straight and across the sun.
  for (const float elevation : {15.0f, 30.0f}) {
    const float e = elevation * 3.14159265f / 180.0f;
    const Vec3 sun = normalize(Vec3{std::cos(e) * 0.6f, std::sin(e), std::cos(e) * -0.8f});
    for (uint32_t i = 0; i < 4; ++i) {
      CHECK(scrollShortfall(i, sun, {0, 1300, 0}, {0, 1100, 0}, 400) <= 0.0);
      CHECK(scrollShortfall(i, sun, {0, 1300, 0}, {480, 1100, 360}, 800) <= 0.0);
      CHECK(scrollShortfall(i, sun, {0, 1300, 0}, {-480, 1300, -360}, 800) <= 0.0);
    }
  }
}

TEST_CASE("scroll moves by negative and diagonal shifts onto the full render's grid") {
  const Vec3 sun = kSuns[0];
  const LightBasis b = lightBasis(sun);
  for (uint32_t i = 0; i < 4; ++i) {
    CascadeWindow w = windowFor(i, b, {1119, 1355.9, -431}, sun);
    widenDepth(w);
    const double margin = cascadeHalfSize(i) - cascadeRadius(i);
    for (const double su : {-0.6, 0.6}) {
      for (const double sv : {-0.7, 0.7}) {
        const DVec3 camera = w.center + b.u * (su * margin) + b.v * (sv * margin);
        const CascadeScroll s = cascadeScroll(i, w, b, camera, 2000.0, sun);
        CHECK_FALSE(s.full);
        CHECK((s.du < 0) == (su < 0));
        CHECK((s.dv < 0) == (sv < 0));
        const CascadeWindow scrolled = scrolledWindow(w, b, s);
        const CascadeWindow fresh = windowFor(i, b, camera, sun);
        CHECK(dot(scrolled.center, b.u) == doctest::Approx(dot(fresh.center, b.u)).epsilon(1e-12));
        CHECK(dot(scrolled.center, b.v) == doctest::Approx(dot(fresh.center, b.v)).epsilon(1e-12));
      }
    }
  }
}

TEST_CASE("scroll at a low sun does not render whole on every sunward step") {
  // 3 and 5 degrees, camera at 800 m: cascades 2-3 reach the ray length clamp.
  for (const float degrees : {3.0f, 5.0f}) {
    const float e = degrees * 3.14159265f / 180.0f;
    const Vec3 sun = normalize(Vec3{std::cos(e) * 0.6f, std::sin(e), std::cos(e) * -0.8f});
    const LightBasis b = lightBasis(sun);
    for (uint32_t i = 2; i < 4; ++i) {
      DVec3 camera{0, 800, 0};
      CascadeWindow w = cascadeWindow(i, b, camera, 1558.0, sun);
      widenDepth(w);
      int whole = 0;
      for (int k = 0; k < 1800; ++k) {  // 30 m/s toward the sun for 30 s
        camera = camera + DVec3{0.3, 0.0, -0.4};
        const CascadeScroll s = cascadeScroll(i, w, b, camera, 1558.0, sun);
        if (s.full) {
          ++whole;
          w = cascadeWindow(i, b, camera, 1558.0, sun);
          widenDepth(w);
        } else {
          w = scrolledWindow(w, b, s);
        }
      }
      CHECK(whole <= 5);
    }
  }
}

TEST_CASE("scroll caster radius is half a texel of each cascade") {
  // A 1 m boulder at scale 0.8 casts in cascade 3 (1.57 m texels).
  CHECK(0.8 * 1.026 >= scrollCasterRadius(3));
  CHECK(scrollCasterRadius(3) == doctest::Approx(0.5 * 2.0 * cascadeHalfSize(3) / kShadowMapSize));
}
