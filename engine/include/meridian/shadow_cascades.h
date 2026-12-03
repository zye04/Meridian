#pragma once

#include <meridian/math/mat4.h>
#include <meridian/math/vec3.h>

#include <array>
#include <cstdint>

namespace meridian {

// Slots for the largest layout (kLadderCascades); kQuadCascades uses 5.
constexpr uint32_t kShadowCascades = 8;
constexpr uint32_t kShadowMapSize = 2048;
// Must match kShadowRayLength in common.glsl.
constexpr double kShadowRayLength = 20000.0;

struct DVec3 {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

inline DVec3 operator+(DVec3 a, DVec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline DVec3 operator-(DVec3 a, DVec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline DVec3 operator*(DVec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(DVec3 a, DVec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// Orthonormal, right-handed (u x v = d): d points away from
// the sun, u and v span the shadow map's plane.
struct LightBasis {
  DVec3 u, v, d;
};

LightBasis lightBasis(Vec3 sunDirection);

// The cascades' radii: from 20 m, each ratio x the last up to
// kFarCellCascadeRadius, then 4x. Quad (the default) is 20 .. 5120 m in 5;
// the ladder (--cascade-ladder, spec 2026-12-02-cascade-ladder-design.md)
// 20 .. 1280 m in 7, so each cascade's texel is half the one outside it
// instead of a quarter, then the quad's 5120 m: one far-cells cascade, as
// quad, so the far cells re-render as rarely in motion.
struct CascadeLayout {
  uint32_t count = 5;
  double ratio = 4.0;
};
inline constexpr CascadeLayout kQuadCascades{5, 4.0};
inline constexpr CascadeLayout kLadderCascades{8, 2.0};
// Cascades of a larger radius cast trees as their far cells (a texel there
// is about an L0 voxel; every tree as clusters cost a 51 ms re-render),
// and do not scroll.
inline constexpr double kFarCellCascadeRadius = 1280.0;

// Cascade i covers receivers within cascadeRadius(i) of the camera; its
// window is cascadeHalfSize(i) wide, the extra being filter margin.
double cascadeRadius(uint32_t i, const CascadeLayout &layout = kQuadCascades);
double cascadeHalfSize(uint32_t i, const CascadeLayout &layout = kQuadCascades);
bool castsFarCells(uint32_t i, const CascadeLayout &layout = kQuadCascades);

struct CascadeWindow {
  DVec3 center;
  double halfSize = 0.0;
  double texel = 0.0;
  // Distances from center along the sun direction where the box starts
  // (toward the sun) and ends (away from it).
  double depthNear = 0.0;
  double depthFar = 0.0;
};

// The window is centred on the camera's (u, v) snapped down to whole texels,
// so a re-centred cascade samples the same texel grid and does not shimmer.
// casterTop is the highest world y that can cast a shadow.
CascadeWindow cascadeWindow(uint32_t i, const LightBasis &basis, DVec3 camera,
                            double casterTop, Vec3 sunDirection,
                            const CascadeLayout &layout = kQuadCascades);

// Maps world - center to clip: x, y in [-1, 1] over +-halfSize along u, v;
// reverse depth, 1 at depthNear and 0 at depthFar.
Mat4 cascadeProjection(const CascadeWindow &window, const LightBasis &basis);

// Inward planes relative to center, as SceneData::frustumPlanes (inside where
// dot(n, p) + w >= 0). Order: -u, +u, -v, +v, sunward, far.
std::array<std::array<float, 4>, 6> cascadePlanes(const CascadeWindow &window,
                                                  const LightBasis &basis);

bool needsRecenter(uint32_t i, const CascadeWindow &rendered, const LightBasis &basis,
                   DVec3 camera, const CascadeLayout &layout = kQuadCascades);

// Shadow scroll: a cached cascade moves by whole texels along u and v, so the
// texels it keeps stay exact and only the strip that enters is rendered.
// Its depth box is a halfSize deeper on both sides (widenDepth), so it can
// follow the camera along the sun that far before a full render.
void widenDepth(CascadeWindow &window);

struct CascadeScroll {
  bool full = false;  // the depth box or the shift is too far: render it whole
  int32_t du = 0;     // texels the window moves along u and v
  int32_t dv = 0;
};

// Each axis moves only once the camera leaves half the margin along it (as
// needsRecenter), to the camera's snapped texel. Whole once the kept box's
// sunward face falls short of the one cascadeWindow gives the camera now
// (a descending camera needs casters from higher up along the sun).
CascadeScroll cascadeScroll(uint32_t i, const CascadeWindow &rendered, const LightBasis &basis,
                            DVec3 camera, double casterTop, Vec3 sunDirection,
                            const CascadeLayout &layout = kQuadCascades);

// A scrolling cascade draws a caster that has a draw distance at any
// distance when its bounding radius is at least this, else not at all:
// half a texel, so anything a texel across casts (one texel dropped
// boulders two texels across at the same cost).
double scrollCasterRadius(uint32_t i, const CascadeLayout &layout = kQuadCascades);

CascadeWindow scrolledWindow(const CascadeWindow &rendered, const LightBasis &basis,
                             CascadeScroll scroll);

} // namespace meridian
