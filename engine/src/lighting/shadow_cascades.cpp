#include <meridian/lighting/shadow_cascades.h>

#include <algorithm>
#include <cmath>

namespace meridian {

namespace {

DVec3 cross(DVec3 a, DVec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

DVec3 normalize(DVec3 a) { return a * (1.0 / std::sqrt(dot(a, a))); }

DVec3 toDouble(Vec3 a) { return {a.x, a.y, a.z}; }

double snapDown(double value, double texel) { return std::floor(value / texel) * texel; }

} // namespace

LightBasis lightBasis(Vec3 sunDirection) {
  const DVec3 d = normalize(toDouble(sunDirection)) * -1.0;
  // Any sun change fully invalidates the cascades, so the basis jump here is harmless.
  const DVec3 up = std::abs(d.y) > 0.99 ? DVec3{0, 0, 1} : DVec3{0, 1, 0};
  const DVec3 u = normalize(cross(d, up));
  const DVec3 v = cross(d, u);
  return {u, v, d};
}

double cascadeRadius(uint32_t i, const CascadeLayout &layout) {
  double radius = 20.0;
  for (uint32_t k = 0; k < i; ++k) {
    radius *= radius < kFarCellCascadeRadius ? layout.ratio : 4.0;
  }
  return radius;
}

double cascadeHalfSize(uint32_t i, const CascadeLayout &layout) {
  // H = 1.25 R + 4 texels, texel = 2 H / size.
  return 1.25 * cascadeRadius(i, layout) / (1.0 - 8.0 / kShadowMapSize);
}

bool castsFarCells(uint32_t i, const CascadeLayout &layout) {
  return cascadeRadius(i, layout) > kFarCellCascadeRadius;
}

CascadeWindow cascadeWindow(uint32_t i, const LightBasis &basis, DVec3 camera,
                            double casterTop, Vec3 sunDirection, const CascadeLayout &layout) {
  CascadeWindow window;
  window.halfSize = cascadeHalfSize(i, layout);
  window.texel = 2.0 * window.halfSize / kShadowMapSize;
  const double u = snapDown(dot(camera, basis.u), window.texel);
  const double v = snapDown(dot(camera, basis.v), window.texel);
  window.center = basis.u * u + basis.v * v + basis.d * dot(camera, basis.d);
  const double sinElevation = sunDirection.y / length(sunDirection);
  window.depthFar = window.halfSize;
  window.depthNear = std::clamp((casterTop - (camera.y - window.halfSize)) /
                                        std::max(sinElevation, 0.02) +
                                    window.halfSize,
                                0.0, kShadowRayLength);
  return window;
}

Mat4 cascadeProjection(const CascadeWindow &window, const LightBasis &basis) {
  const double depth = window.depthNear + window.depthFar;
  const double inverseHalf = 1.0 / window.halfSize;
  Mat4 result;
  const DVec3 rows[3] = {basis.u * inverseHalf, basis.v * inverseHalf,
                         basis.d * (-1.0 / depth)};
  for (int row = 0; row < 3; ++row) {
    result.m[0][row] = static_cast<float>(rows[row].x);
    result.m[1][row] = static_cast<float>(rows[row].y);
    result.m[2][row] = static_cast<float>(rows[row].z);
  }
  result.m[3][2] = static_cast<float>(window.depthFar / depth);
  result.m[3][3] = 1.0f;
  return result;
}

std::array<std::array<float, 4>, 6> cascadePlanes(const CascadeWindow &window,
                                                  const LightBasis &basis) {
  const auto plane = [](DVec3 n, double w) {
    return std::array<float, 4>{static_cast<float>(n.x), static_cast<float>(n.y),
                                static_cast<float>(n.z), static_cast<float>(w)};
  };
  return {plane(basis.u, window.halfSize),
          plane(basis.u * -1.0, window.halfSize),
          plane(basis.v, window.halfSize),
          plane(basis.v * -1.0, window.halfSize),
          plane(basis.d, window.depthNear),
          plane(basis.d * -1.0, window.depthFar)};
}

bool needsRecenter(uint32_t i, const CascadeWindow &rendered, const LightBasis &basis,
                   DVec3 camera, const CascadeLayout &layout) {
  const DVec3 offset = camera - rendered.center;
  const double limit = 0.5 * (cascadeHalfSize(i, layout) - cascadeRadius(i, layout));
  return std::abs(dot(offset, basis.u)) > limit || std::abs(dot(offset, basis.v)) > limit ||
         std::abs(dot(offset, basis.d)) > limit;
}

void widenDepth(CascadeWindow &window) {
  window.depthNear = std::min(window.depthNear + window.halfSize, kShadowRayLength);
  window.depthFar += window.halfSize;
}

CascadeScroll cascadeScroll(uint32_t i, const CascadeWindow &rendered, const LightBasis &basis,
                            DVec3 camera, double casterTop, Vec3 sunDirection,
                            const CascadeLayout &layout) {
  const DVec3 offset = camera - rendered.center;
  CascadeScroll scroll;
  const CascadeWindow needed = cascadeWindow(i, basis, camera, casterTop, sunDirection, layout);
  const double keptSunward = dot(rendered.center, basis.d) - rendered.depthNear;
  // Past the ray length the box was clamped when it was widened, so it can
  // only be asked for as much as that clamp left it (else every sunward
  // step at a low sun renders whole).
  const double neededSunward =
      dot(camera, basis.d) - std::min(needed.depthNear, kShadowRayLength - rendered.halfSize);
  if (std::abs(dot(offset, basis.d)) > rendered.halfSize || keptSunward > neededSunward) {
    scroll.full = true;
    return scroll;
  }
  const double limit = 0.5 * (cascadeHalfSize(i, layout) - cascadeRadius(i, layout));
  const auto shift = [&](DVec3 axis) -> int32_t {
    if (std::abs(dot(offset, axis)) <= limit) {
      return 0;
    }
    const double target = snapDown(dot(camera, axis), rendered.texel);
    return static_cast<int32_t>(
        std::llround((target - dot(rendered.center, axis)) / rendered.texel));
  };
  scroll.du = shift(basis.u);
  scroll.dv = shift(basis.v);
  const int32_t half = static_cast<int32_t>(kShadowMapSize / 2);
  scroll.full = std::abs(scroll.du) >= half || std::abs(scroll.dv) >= half;
  return scroll;
}

double scrollCasterRadius(uint32_t i, const CascadeLayout &layout) {
  return cascadeHalfSize(i, layout) / kShadowMapSize;
}

CascadeWindow scrolledWindow(const CascadeWindow &rendered, const LightBasis &basis,
                             CascadeScroll scroll) {
  CascadeWindow window = rendered;
  window.center = rendered.center + basis.u * (scroll.du * rendered.texel) +
                  basis.v * (scroll.dv * rendered.texel);
  return window;
}

} // namespace meridian
