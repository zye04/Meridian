// Grows one cloud on in a small box at a much finer grid than the sky it came from.
//
//   refine IN OUT N K DX DZ Z0 X Y SECONDS [EVERY]
//
// IN is a file of simulate's (or of refine's own). The box is N x N x K cells of
// DX, DZ (m); its floor is at height Z0 and its middle at X, Y of IN's air. Near
// its sides and floor the box is held to IN's mean air, so the cloud stands alone
// in clear sky. OUT is laid out as simulate's files are. With EVERY, OUT.0000.clouds,
// OUT.0001.clouds, ... are moments that many seconds apart, for the engine; the
// first after START seconds (environment), once the fine eddies have grown.
//
// Moist air without ice or rain, thinning with height (anelastic). Kept: velocity,
// liquid water static energy over cp, total water. The rest is diagnosed.
// Two-register Runge-Kutta (Williamson 1980): 46 bytes a cell.
// A box whose floor hangs over the ground needs the air below it. Run IN on
// coarse first, down to the ground, with SLICES=FILE FLOOR=Z0 (and WARMTH K m/s,
// VAPOUR m/s: the ground's fluxes); then the fine box with BELOW=FILE.
// ROOT: the height (m) their air rises from, for layers far above the ground.
// GLOW, GLOWBELOW: heat (W/m2) the clouds' top gives off to the sky and their base
// takes from below; SINKING: the air's divergence (1/s). Layer clouds need them.
// DAMP: how much of an upwind scheme's damping the motion gets; 0.5 keeps the
// energy of small eddies about right, 1 is WENO.
// Environment: PS the ground's pressure (Pa), ND droplets per m3, SEED, STATE=0 to write the extinction alone,
// RIM=0 for a box as wide as IN's air: all its clouds, repeating as they did.
#include "pack.h"

#include <cufft.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(x)                                                         \
  do {                                                                   \
    auto e_ = (x);                                                       \
    if (int(e_)) {                                                       \
      fprintf(stderr, "error %d at line %d\n", int(e_), __LINE__);       \
      exit(1);                                                           \
    }                                                                    \
  } while (0)
#define HD __host__ __device__

constexpr float kG = 9.81f, kCp = 1004, kL = 2.5e6f, kRd = 287, kRv = 461.5f;
#ifdef ICE
// Built with -DICE: high cloud of ice alone. Crystals are few and slow: they take
// minutes to grow or vanish and fall out of the air they formed in, so wind that
// changes with height draws them into streaks. q is vapour, the sixth field ice.
constexpr int kFields = 6; // u v w h q ice
constexpr float kLs = 2.834e6f;
constexpr float kStart = 1.25f;   // times ice saturation at which crystals start
constexpr float kGrow = 400;      // s for crystals to take up what is too much
constexpr float kVanish = 900;    // s to give it back to dry air
constexpr float kCrystal = 30e-6f; // m, effective radius
#else
constexpr int kFields = 5; // u v w h q
#endif

struct Grid {
  int N, K;
  float dx, dz, z0, rim, damping, warmth, vapour, glow, glowBelow, sinking;
  // Per level: pressure, density at centres and at floors, and the outside air.
  float *P, *rho, *rhoFloor, *mean[kFields], *meanTv;
};
struct State {
  float *f[kFields];
};

HD inline float saturation(float T, float p) {
  float e = 610.78f * expf(17.27f * (T - 273.16f) / (T - 35.86f));
  return .622f * e / fmaxf(p - .378f * e, e);
}
// Temperature and cloud water of air with static energy h and total water q.
HD inline void diagnose(float h, float q, float z, float p, float &T, float &cloud) {
  float dry = h - kG * z / kCp;
  T = dry;
  cloud = 0;
  if (q <= saturation(T, p)) return;
  for (int n = 0; n < 6; ++n) {
    float s = saturation(T, p);
    T -= (T - dry - kL / kCp * (q - s)) / (1 + kL * kL * s / (kCp * kRv * T * T));
  }
  cloud = fmaxf(0.f, q - saturation(T, p));
}

#ifdef ICE
HD inline float iceSaturation(float T, float p) {
  const float e = 610.78f * expf(21.875f * (T - 273.16f) / (T - 7.66f));
  return .622f * e / fmaxf(p - .378f * e, e);
}
#endif

__device__ inline size_t at(const Grid &c, int i, int j, int k) {
  return (size_t(k) * c.N + (j & (c.N - 1))) * c.N + (i & (c.N - 1));
}
// WENO-Z, fifth order (Borges et al. 2008).
__device__ inline float weno(float a, float b, float c, float d, float e) {
  float b0 = 13.f / 12 * (a - 2 * b + c) * (a - 2 * b + c) + .25f * (a - 4 * b + 3 * c) * (a - 4 * b + 3 * c);
  float b1 = 13.f / 12 * (b - 2 * c + d) * (b - 2 * c + d) + .25f * (b - d) * (b - d);
  float b2 = 13.f / 12 * (c - 2 * d + e) * (c - 2 * d + e) + .25f * (3 * c - 4 * d + e) * (3 * c - 4 * d + e);
  float eps = 1e-12f * (a * a + b * b + c * c + d * d + e * e) + 1e-30f, t = fabsf(b0 - b2);
  float r0 = t / (b0 + eps), r1 = t / (b1 + eps), r2 = t / (b2 + eps);
  float w0 = .1f * (1 + r0 * r0), w1 = .6f * (1 + r1 * r1), w2 = .3f * (1 + r2 * r2);
  return (w0 * (2 * a - 7 * b + 11 * c) + w1 * (-b + 5 * c + 2 * d) + w2 * (2 * c + 5 * d - e)) /
         (6 * (w0 + w1 + w2));
}
template <class F>
__device__ inline float edge(F &&q, int o, float v) {
  return v >= 0 ? weno(q(o - 3), q(o - 2), q(o - 1), q(o), q(o + 1))
                : weno(q(o + 2), q(o + 1), q(o), q(o - 1), q(o - 2));
}
// Sixth order down the middle, which damps nothing, plus `damping` of what fifth
// order upwind differs from it by. WENO on the motion wiped out eddies under some
// eight cells, and clouds without small eddies curl like ink in water.
template <class F>
__device__ inline float glide(F &&q, int o, float v, float damping) {
  const float a = q(o - 3), b = q(o - 2), c = q(o - 1), d = q(o), e = q(o + 1), f = q(o + 2);
  const float middle = (a + f - 8 * (b + e) + 37 * (c + d)) / 60;
  const float kink = (f - a + 5 * (b - e) + 10 * (d - c)) / 60;
  return middle - (v >= 0 ? damping : -damping) * kink;
}
template <class F>
__device__ inline float carried(const Grid &c, F &&q, float ue, float uw, float vn, float vs, float wt, float wb,
                                bool always = false) {
  auto X = [&](int o) { return q(o, 0, 0); };
  auto Y = [&](int o) { return q(0, o, 0); };
  auto Z = [&](int o) { return q(0, 0, o); };
  const float a = c.damping;
  if (a >= 1 || always)
    return -(ue * edge(X, 1, ue) - uw * edge(X, 0, uw) + vn * edge(Y, 1, vn) - vs * edge(Y, 0, vs)) / c.dx -
           (wt * edge(Z, 1, wt) - wb * edge(Z, 0, wb)) / c.dz;
  return -(ue * glide(X, 1, ue, a) - uw * glide(X, 0, uw, a) + vn * glide(Y, 1, vn, a) - vs * glide(Y, 0, vs, a)) / c.dx -
         (wt * glide(Z, 1, wt, a) - wb * glide(Z, 0, wb, a)) / c.dz;
}
template <int AXIS>
__device__ float momentum(const Grid &c, const State &s, int i, int j, int k) {
  auto q = [&](int a, int b, int e) {
    int l = k + e;
    if (AXIS == 2 && l >= c.K) return 0.f;
    l = l < 0 ? 0 : l >= c.K ? c.K - 1 : l; // the floor's own rise: see kBelow
    return s.f[AXIS][at(c, i + a, j + b, l)];
  };
  auto speed = [&](int h, int a, int b, int e) {
    auto one = [&](int x, int y, int z) {
      if (h == 2 && z >= c.K) return 0.f;
      int l = z < 0 ? 0 : z >= c.K ? c.K - 1 : z;
      return s.f[h][at(c, x, y, l)] * (h == 2 ? c.rhoFloor[l] : 1.f);
    };
    return .5f * (one(i + a, j + b, k + e) + one(i + a - (AXIS == 0), j + b - (AXIS == 1), k + e - (AXIS == 2)));
  };
  float r = 1 / (AXIS == 2 ? c.rhoFloor[k] : c.rho[k]);
  return carried(c, q, speed(0, 1, 0, 0), speed(0, 0, 0, 0), speed(1, 0, 1, 0), speed(1, 0, 0, 0),
                 speed(2, 0, 0, 1) * r, speed(2, 0, 0, 0) * r);
}
// Static energy and water, carried by one set of weights: mixed air lies on the
// line between what was mixed. Weights of their own pull the two off it, and at
// a cloud's edge that condenses false cloud, cell by cell. Water counts by its
// latent heat, so both weigh alike.
__device__ inline float2 wenoPair(const float2 *v) {
  float b[3] = {0, 0, 0}, size = 0;
  for (int f = 0; f < 2; ++f) {
    float a[5];
    for (int n = 0; n < 5; ++n) a[n] = f ? v[n].y : v[n].x;
    b[0] += 13.f / 12 * (a[0] - 2 * a[1] + a[2]) * (a[0] - 2 * a[1] + a[2]) + .25f * (a[0] - 4 * a[1] + 3 * a[2]) * (a[0] - 4 * a[1] + 3 * a[2]);
    b[1] += 13.f / 12 * (a[1] - 2 * a[2] + a[3]) * (a[1] - 2 * a[2] + a[3]) + .25f * (a[1] - a[3]) * (a[1] - a[3]);
    b[2] += 13.f / 12 * (a[2] - 2 * a[3] + a[4]) * (a[2] - 2 * a[3] + a[4]) + .25f * (3 * a[2] - 4 * a[3] + a[4]) * (3 * a[2] - 4 * a[3] + a[4]);
    size += a[0] * a[0] + a[1] * a[1] + a[2] * a[2] + a[3] * a[3] + a[4] * a[4];
  }
  const float eps = 1e-12f * size + 1e-30f, t = fabsf(b[0] - b[2]);
  const float r0 = t / (b[0] + eps), r1 = t / (b[1] + eps), r2 = t / (b[2] + eps);
  const float w0 = .1f * (1 + r0 * r0), w1 = .6f * (1 + r1 * r1), w2 = .3f * (1 + r2 * r2), all = 1 / (6 * (w0 + w1 + w2));
  auto mix = [&](float a, float b, float c, float d, float e) {
    return (w0 * (2 * a - 7 * b + 11 * c) + w1 * (-b + 5 * c + 2 * d) + w2 * (2 * c + 5 * d - e)) * all;
  };
  return make_float2(mix(v[0].x, v[1].x, v[2].x, v[3].x, v[4].x), mix(v[0].y, v[1].y, v[2].y, v[3].y, v[4].y));
}
__device__ float2 scalars(const Grid &c, const State &s, int i, int j, int k) {
  const size_t x = at(c, i, j, k);
  const float h = s.f[3][x], q = s.f[4][x], r = 1 / c.rho[k];
  const float speed[3][2] = {{s.f[0][x], s.f[0][at(c, i + 1, j, k)]},
                             {s.f[1][x], s.f[1][at(c, i, j + 1, k)]},
                             {s.f[2][x] * c.rhoFloor[k] * r,
                              k + 1 < c.K ? s.f[2][at(c, i, j, k + 1)] * c.rhoFloor[k + 1] * r : 0}};
  float2 sum = make_float2(0, 0);
  for (int axis = 0; axis < 3; ++axis) {
    const float width = 1 / (axis == 2 ? c.dz : c.dx);
    for (int side = 0; side < 2; ++side) {
      const float v = speed[axis][side];
      float2 near[5];
      for (int n = 0; n < 5; ++n) {
        const int o = v >= 0 ? side - 3 + n : side + 2 - n;
        int l = axis == 2 ? k + o : k;
        l = l < 0 ? 0 : l >= c.K ? c.K - 1 : l;
        const size_t y = at(c, i + (axis == 0 ? o : 0), j + (axis == 1 ? o : 0), l);
        near[n] = make_float2(s.f[3][y] - h, (s.f[4][y] - q) * (kL / kCp));
      }
      const float2 e = wenoPair(near);
      const float f = (side ? -v : v) * width;
      sum.x += f * e.x;
      sum.y += f * e.y;
    }
  }
  sum.y *= kCp / kL;
  return sum;
}

#define EACH                                                             \
  int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z; \
  if (i >= c.N || j >= c.N) return;                                      \
  size_t x = at(c, i, j, k);

// How firmly a place is held to the outside air (1/s).
__device__ inline float hold(const Grid &c, int i, int j, int k) {
  float side = c.dx * fminf(fminf(i + .5f, c.N - i - .5f), fminf(j + .5f, c.N - j - .5f));
  float a = c.rim > 0 ? fmaxf(0.f, 1 - side / c.rim) : 0, b = c.rim > 0 && c.z0 > 0 ? fmaxf(0.f, 1 - (k + .5f) * c.dz / 80) : 0;
  float top = c.K * c.dz, d = fmaxf(0.f, ((k + .5f) * c.dz - top * .92f) / (top * .08f));
  return .2f * a * a + .05f * b * b + .05f * d * d;
}
__global__ void kLift(Grid c, State s, float *lift) {
  EACH
#ifdef ICE
  const float ice = fmaxf(s.f[5][x], 0.f), T = s.f[3][x] - kG * (c.z0 + (k + .5f) * c.dz) / kCp + kLs / kCp * ice;
  const float tv = T * (1 + .61f * s.f[4][x] - ice);
#else
  float T, q;
  diagnose(s.f[3][x], s.f[4][x], c.z0 + (k + .5f) * c.dz, c.P[k], T, q);
  const float tv = T * (1 + .61f * (s.f[4][x] - q) - q);
#endif
  lift[x] = kG * (tv - c.meanTv[k]) / c.meanTv[k];
}
// Cooling (K/s) by the heat a cloud layer's top gives off to the sky, and the
// little its base takes from the ground (Stevens et al. 2005): it is what keeps
// stratocumulus turning over.
__global__ void kGlow(Grid c, State s, float *cooling) {
  const int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y;
  if (i >= c.N || j >= c.N) return;
  constexpr float kAbsorb = 85; // m2/kg of cloud water
  float all = 0, T, q;
  for (int k = 0; k < c.K; ++k) {
    const size_t x = at(c, i, j, k);
    diagnose(s.f[3][x], s.f[4][x], c.z0 + (k + .5f) * c.dz, c.P[k], T, q);
    cooling[x] = c.rho[k] * q * c.dz;
    all += cooling[x];
  }
  float below = 0, last = c.glow * expf(-kAbsorb * all) + c.glowBelow;
  for (int k = 0; k < c.K; ++k) {
    const size_t x = at(c, i, j, k);
    below += cooling[x];
    const float up = c.glow * expf(-kAbsorb * fmaxf(all - below, 0.f)) + c.glowBelow * expf(-kAbsorb * below);
    cooling[x] = -(up - last) / (c.rho[k] * kCp * c.dz);
    last = up;
  }
}
__global__ void kSlopes(Grid c, State s, State r, const float *lift, const float *cooling, float keep) {
  EACH float held = hold(c, i, j, k), v[kFields];
  v[0] = momentum<0>(c, s, i, j, k);
  v[1] = momentum<1>(c, s, i, j, k);
  v[2] = k ? momentum<2>(c, s, i, j, k) + .5f * (lift[x] + lift[at(c, i, j, k - 1)]) : 0;
  const float2 carriedAir = scalars(c, s, i, j, k);
  v[3] = carriedAir.x;
  v[4] = carriedAir.y;
  if (!k) { // warmth and vapour from the ground, where the box reaches it
    v[3] += c.warmth / c.dz;
    v[4] += c.vapour / c.dz;
  }
  if (cooling) v[3] += cooling[x];
#ifdef ICE
  {
    const float ice = fmaxf(s.f[5][x], 0.f), T = s.f[3][x] - kG * (c.z0 + (k + .5f) * c.dz) / kCp + kLs / kCp * ice;
    const float full = iceSaturation(T, c.P[k]), over = s.f[4][x] - full;
    float turn = 0; // vapour to ice (1/s)
    if (over > 0) turn = s.f[4][x] > kStart * full ? over / 60 : over / kGrow * fminf(1.f, ice / 2e-6f);
    else turn = fmaxf(over / kVanish, -ice / 60) * fminf(1.f, ice / 1e-6f);
    v[4] -= turn;
    // Carried along while falling: down at their own speed (Heymsfield and Donner 1990).
    auto one = [&](int a, int b, int e) {
      int l = k + e;
      l = l < 0 ? 0 : l >= c.K ? c.K - 1 : l;
      return s.f[5][at(c, i + a, j + b, l)];
    };
    auto sink = [&](int l) { // through the floor of level l
      const float here = l < c.K ? fmaxf(s.f[5][at(c, i, j, l)], 0.f) : 0;
      const float r = c.rhoFloor[l] / c.rho[k], w = l < c.K ? s.f[2][at(c, i, j, l)] : 0;
      return (w - fminf(8.66f * powf(c.rho[k] * here + 1e-12f, .24f), 1.5f)) * r;
    };
    v[5] = carried(c, one, s.f[0][at(c, i + 1, j, k)], s.f[0][x], s.f[1][at(c, i, j + 1, k)], s.f[1][x], sink(k + 1), sink(k), true) + turn;
    // h counts ice as latent heat given back: what falls takes its share along.
    auto fallen = [&](int l) {
      const float here = l < c.K ? fmaxf(s.f[5][at(c, i, j, l)], 0.f) : 0;
      return c.rhoFloor[l] * here * fminf(8.66f * powf(c.rho[k] * here + 1e-12f, .24f), 1.5f);
    };
    v[3] -= kLs / kCp * (fallen(k + 1) - fallen(k)) / (c.rho[k] * c.dz);
  }
#endif
  if (c.sinking > 0 && k && k + 1 < c.K) { // the wide, slow sinking of fair weather
    const float down = c.sinking * (c.z0 + (k + .5f) * c.dz) / c.dz;
    v[3] += down * (c.mean[3][k + 1] - c.mean[3][k]);
    v[4] += down * (c.mean[4][k + 1] - c.mean[4][k]);
  }
  for (int q = 0; q < kFields; ++q)
    r.f[q][x] = keep * r.f[q][x] + v[q] - held * (s.f[q][x] - c.mean[q][k]);
}
__global__ void kStep(Grid c, State s, State r, float dt) {
  EACH for (int q = 0; q < kFields; ++q) s.f[q][x] += dt * r.f[q][x];
#ifdef ICE
  s.f[5][x] = fmaxf(s.f[5][x], 0.f);
#endif
}
// The air under a box whose floor hangs above the ground, from a coarser run that
// reaches down to it (SLICES): rows of cells from the floor up, at two times. It
// rises through the floor and the lowest cells follow it, so the clouds stay fed;
// over a closed floor they lost their updrafts and died within minutes.
struct Below {
  int n, rows;        // cells across, and levels kept
  float dx, dz;       // their size; the lowest starts at the floor
  float x, y;         // where the box starts in them (m)
  const float *a, *b; // u v w h q, each rows x n x n; w on the cells' floors
};
constexpr float kFollow = 40; // m above the floor
__global__ void kBelow(Grid c, State s, Below o, float t, const float *rise) {
  const int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
  if (i >= c.N || j >= c.N) return;
  const size_t x = at(c, i, j, k), one = size_t(o.n) * o.n * o.rows;
  const float up = (k + .5f) * c.dz, follow = .5f * fmaxf(0.f, 1 - up / kFollow);
  for (int q = 0; q < kFields; ++q) {
    if (q == 2 && k == 0) continue;
    const float X = (o.x + (i + (q == 0 ? 0 : .5f)) * c.dx) / o.dx - (q == 0 ? 0 : .5f), Y = (o.y + (j + (q == 1 ? 0 : .5f)) * c.dx) / o.dx - (q == 1 ? 0 : .5f);
    const float Z = fminf(fmaxf((q == 2 ? k * c.dz : up) / o.dz - (q == 2 ? 0 : .5f), 0.f), o.rows - 1.001f);
    const int A = floorf(X), B = floorf(Y), C = int(Z);
    float v = 0;
    for (int e = 0; e < 8; ++e) {
      const size_t y = one * q + (size_t(C + (e >> 2)) * o.n + ((B + (e >> 1 & 1)) & (o.n - 1))) * o.n + ((A + (e & 1)) & (o.n - 1));
      v += (e & 1 ? X - A : 1 - X + A) * (e & 2 ? Y - B : 1 - Y + B) * (e & 4 ? Z - C : 1 - Z + C) * (o.a[y] + t * (o.b[y] - o.a[y]));
    }
    s.f[q][x] += follow * (v - s.f[q][x]);
  }
  if (k) return;
  const float X = (o.x + (i + .5f) * c.dx) / o.dx - .5f, Y = (o.y + (j + .5f) * c.dx) / o.dx - .5f;
  const int A = floorf(X), B = floorf(Y);
  float v = 0;
  for (int e = 0; e < 4; ++e) {
    const size_t y = one * 2 + size_t((B + (e >> 1)) & (o.n - 1)) * o.n + ((A + (e & 1)) & (o.n - 1));
    v += (e & 1 ? X - A : 1 - X + A) * (e & 2 ? Y - B : 1 - Y + B) * (o.a[y] + t * (o.b[y] - o.a[y]));
  }
  s.f[2][x] = v - (rise[0] + t * (rise[1] - rise[0])); // none on average: the lid is shut
}
__device__ inline size_t padded(const Grid &c, int i, int j, int k) {
  return (size_t(k) * c.N + (j & (c.N - 1))) * (c.N + 2) + (i & (c.N - 1));
}
__global__ void kDivergence(Grid c, State s, float *p) {
  EACH float top = k + 1 < c.K ? c.rhoFloor[k + 1] * s.f[2][at(c, i, j, k + 1)] : 0;
  p[padded(c, i, j, k)] = c.rho[k] * (s.f[0][at(c, i + 1, j, k)] - s.f[0][x] + s.f[1][at(c, i, j + 1, k)] - s.f[1][x]) / c.dx +
                          (top - c.rhoFloor[k] * s.f[2][x]) / c.dz;
}
__global__ void kColumns(Grid c, cufftComplex *p, float *ratio) {
  int i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, M = c.N / 2 + 1;
  if (i >= M || j >= c.N) return;
  size_t plane = size_t(M) * c.N, base = size_t(j) * M + i;
  float turn = 6.2831853f / c.N, up = 1 / (c.dz * c.dz);
  float l = (2 * cosf(turn * i) + 2 * cosf(turn * j) - 4) / (c.dx * c.dx), last = 0;
  if (!i && !j) l = -1e-9f;
  cufftComplex v{0, 0};
  for (int k = 0; k < c.K; ++k) {
    float a = k ? c.rhoFloor[k] * up : 0, b = k < c.K - 1 ? c.rhoFloor[k + 1] * up : 0;
    float m = c.rho[k] * l - a - b - a * last;
    last = b / m;
    cufftComplex &o = p[base + k * plane];
    v.x = (o.x - a * v.x) / m;
    v.y = (o.y - a * v.y) / m;
    o = v;
    ratio[base + k * plane] = last;
  }
  for (int k = c.K - 2; k >= 0; --k) {
    cufftComplex &o = p[base + k * plane];
    float q = ratio[base + k * plane];
    v.x = o.x - q * v.x;
    v.y = o.y - q * v.y;
    o = v;
  }
}
__global__ void kPush(Grid c, State s, const float *p) {
  EACH float n = 1.f / (float(c.N) * c.N), h = p[padded(c, i, j, k)];
  s.f[0][x] -= n * (h - p[padded(c, i - 1, j, k)]) / c.dx;
  s.f[1][x] -= n * (h - p[padded(c, i, j - 1, k)]) / c.dx;
  if (k) s.f[2][x] -= n * (h - p[padded(c, i, j, k - 1)]) / c.dz;
}
__global__ void kFastest(Grid c, State s, float *o) {
  int j = blockIdx.x * blockDim.x + threadIdx.x, k = blockIdx.y;
  if (j >= c.N) return;
  float m = 0, w = 0;
  for (int i = 0; i < c.N; ++i) {
    size_t x = at(c, i, j, k);
    m = fmaxf(m, fmaxf(fmaxf(fabsf(s.f[0][x]), fabsf(s.f[1][x])) / c.dx, fabsf(s.f[2][x]) / c.dz));
    w = fmaxf(w, s.f[2][x]);
  }
  o[2 * (size_t(k) * c.N + j)] = m;
  o[2 * (size_t(k) * c.N + j) + 1] = w;
}
// Extinction (1/m). Mixing with dry air takes droplets away and leaves the others
// near the size they had in the unmixed core (inhomogeneous mixing), so the
// extinction follows the water; `radius` is the core's at each height.
// Air without cloud gets what it lacks, below zero: see pack.h.
__global__ void kExtinction(Grid c, State s, const float *radius, float *o) {
  EACH
#ifdef ICE
  // Under a trace, what is short of it: see pack.h.
  o[x] = 1.5f * c.rho[k] * (fmaxf(s.f[5][x], 0.f) - 1e-7f) / (917 * kCrystal);
  return;
#endif
  float T, q;
  diagnose(s.f[3][x], s.f[4][x], c.z0 + (k + .5f) * c.dz, c.P[k], T, q);
  if (q <= 0) {
    const float full = saturation(T, c.P[k]);
    q = fminf((s.f[4][x] - full) / (1 + kL * kL * full / (kCp * kRv * T * T)), 0.f);
  }
  o[x] = 1.5f * c.rho[k] * q / (1000 * radius[k]);
}

// The mean wind over blocks of 4^3 cells: x, up, z.
constexpr int kCoarse = 4;
__global__ void kWind(Grid c, State s, float *o) {
  const int n = c.N / kCoarse, i = blockIdx.x * blockDim.x + threadIdx.x, j = blockIdx.y * blockDim.y + threadIdx.y, k = blockIdx.z;
  if (i >= n || j >= n) return;
  float u = 0, v = 0, w = 0;
  for (int a = 0; a < kCoarse * kCoarse * kCoarse; ++a) {
    const int x = i * kCoarse + a % kCoarse, y = j * kCoarse + a / kCoarse % kCoarse, z = k * kCoarse + a / (kCoarse * kCoarse);
    u += s.f[0][at(c, x, y, z)] + s.f[0][at(c, x + 1, y, z)];
    v += s.f[1][at(c, x, y, z)] + s.f[1][at(c, x, y + 1, z)];
    w += s.f[2][at(c, x, y, z)] + (z + 1 < c.K ? s.f[2][at(c, x, y, z + 1)] : 0);
  }
  const float share = .5f / (kCoarse * kCoarse * kCoarse);
  float *q = o + 3 * ((size_t(k) * n + j) * n + i);
  q[0] = u * share;
  q[1] = w * share;
  q[2] = v * share;
}

template <class T>
T *gpu(size_t n) {
  T *p;
  CHECK(cudaMalloc(&p, n * sizeof(T)));
  return p;
}
float *upload(const std::vector<float> &v) {
  float *p = gpu<float>(v.size());
  CHECK(cudaMemcpy(p, v.data(), v.size() * 4, cudaMemcpyHostToDevice));
  return p;
}
float option(const char *name, float otherwise) {
  const char *s = getenv(name);
  return s ? float(atof(s)) : otherwise;
}

int main(int count, char **args) {
  if (count < 11) {
    fprintf(stderr, "refine IN OUT N K DX DZ Z0 X Y SECONDS [EVERY]\n");
    return 1;
  }
  Grid c{};
  const int N = c.N = atoi(args[3]), K = c.K = atoi(args[4]);
  c.dx = atof(args[5]);
  c.dz = atof(args[6]);
  c.z0 = atof(args[7]);
  const float X = atof(args[8]), Y = atof(args[9]), seconds = atof(args[10]);
  const float every = count > 11 ? atof(args[11]) : 0;
  c.damping = option("DAMP", .5f);
  c.warmth = option("WARMTH", 0);
  c.vapour = option("VAPOUR", 0);
  c.glow = option("GLOW", 0);
  c.glowBelow = option("GLOWBELOW", 0);
  c.sinking = option("SINKING", 0);
  c.rim = option("RIM", .12f * N * c.dx);
  const size_t n = size_t(N) * N * K, M = size_t(N / 2 + 1) * N * K;
  std::string out = args[2];

  // The coarser air: extinction, then w u v h q (and rain, unused).
  FILE *in = fopen(args[1], "rb");
  CHECK(!in);
  int size[2];
  float cell[2];
  CHECK(fread(size, 4, 2, in) != 2);
  CHECK(fread(cell, 4, 2, in) != 2);
  const int n0 = size[0], k0 = size[1];
  const float floor0 = option("Z0IN", 0);
  const size_t m0 = size_t(n0) * n0 * k0;
  std::vector<float> coarse(m0), fine(n);
  State s, r;
  for (int q = 0; q < kFields; ++q) {
    s.f[q] = gpu<float>(n);
    r.f[q] = gpu<float>(n);
    CHECK(cudaMemset(r.f[q], 0, n * 4));
  }
  auto *spectrum = gpu<cufftComplex>(M);
  float *pressure = reinterpret_cast<float *>(spectrum), *ratio = gpu<float>(M);
  float *lift = pressure; // never needed at once
  float *cooling = c.glow > 0 ? gpu<float>(n) : nullptr;
  std::vector<std::vector<float>> mean0(kFields, std::vector<float>(k0)), mean(kFields, std::vector<float>(K));
  CHECK(fseek(in, 16 + m0 * 4, SEEK_SET));
  uint32_t noise = uint32_t(option("SEED", 1)) * 2654435761u + 1;
#ifdef ICE
  CHECK(cudaMemset(s.f[5], 0, n * 4));
#endif
  for (int q : {2, 0, 1, 3, 4}) {
    CHECK(fread(coarse.data(), 4, m0, in) != m0);
#pragma omp parallel for
    for (int k = 0; k < k0; ++k) {
      double sum = 0;
      for (size_t a = 0; a < size_t(n0) * n0; ++a) sum += coarse[size_t(k) * n0 * n0 + a];
      mean0[q][k] = q == 2 ? 0 : float(sum / (double(n0) * n0));
    }
#pragma omp parallel for
    for (int k = 0; k < K; ++k) {
      const float Z = (c.z0 - floor0 + (q == 2 ? k : k + .5f) * c.dz) / cell[1] - (q == 2 ? 0 : .5f);
      const int C = int(floorf(Z)), lo = std::clamp(C, 0, k0 - 1), hi = std::clamp(C + 1, 0, k0 - 1);
      const float fz = Z - C;
      mean[q][k] = (1 - fz) * mean0[q][lo] + fz * mean0[q][hi];
      for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
          const float x = (X + (i - N / 2 + (q == 0 ? 0 : .5f)) * c.dx) / cell[0] - (q == 0 ? 0 : .5f);
          const float y = (Y + (j - N / 2 + (q == 1 ? 0 : .5f)) * c.dx) / cell[0] - (q == 1 ? 0 : .5f);
          const int A = int(floorf(x)), B = int(floorf(y));
          float v = 0;
          for (int e = 0; e < 8; ++e)
            v += (e & 1 ? x - A : 1 - x + A) * (e & 2 ? y - B : 1 - y + B) * (e & 4 ? fz : 1 - fz) *
                 coarse[(size_t(e & 4 ? hi : lo) * n0 + ((B + (e >> 1 & 1)) & (n0 - 1))) * n0 + ((A + (e & 1)) & (n0 - 1))];
          // Fade to the outside air at the sides, or the box would not repeat.
          const float side = c.dx * std::min(std::min(i, N - 1 - i), std::min(j, N - 1 - j));
          const float t = c.rim > 0 ? std::clamp(side / c.rim, 0.f, 1.f) : 1, keep = t * t * (3 - 2 * t);
          v = mean[q][k] + keep * (v - mean[q][k]);
          if (q < 3) { // a breath of motion for the finer eddies to start from
            uint32_t h = uint32_t(i) * 0x8da6b343u ^ uint32_t(j) * 0xd8163841u ^ uint32_t(k) * 0xcb1ab31fu ^ noise * (q + 1);
            h ^= h >> 15;
            h *= 0x2c1b3c6du;
            h ^= h >> 12;
            v += .05f * keep * (float(h >> 8) / 8388608.f - 1);
          }
          fine[(size_t(k) * N + j) * N + i] = v;
        }
    }
    CHECK(cudaMemcpy(s.f[q], fine.data(), n * 4, cudaMemcpyHostToDevice));
  }
  fclose(in);
  coarse.clear();
  coarse.shrink_to_fit();

  // Pressure and density under the coarse air's mean, from the ground up.
  std::vector<float> P(K), rho(K), rhoFloor(K + 1), tv(K), radius(K);
  const float ps = option("PS", 97000), droplets = option("ND", 5e8f);
  {
    auto meanAt = [&](int q, float z) {
      const float Z = (z - floor0) / cell[1] - .5f;
      const int C = int(floorf(Z));
      const float f = Z - C;
      return (1 - f) * mean0[q][std::clamp(C, 0, k0 - 1)] + f * mean0[q][std::clamp(C + 1, 0, k0 - 1)];
    };
    float lnp = logf(ps), z = 0;
    const float step = 5;
    int k = 0;
    // Air that rises unmixed into the clouds, from 400 m of the layer under them.
    const float root = option("ROOT", 100);
    float h = 0, q = 0;
    for (int a = 0; a < 40; ++a) h += meanAt(3, root + 10 * a) / 40, q += meanAt(4, root + 10 * a) / 40;
    while (k < K) {
      const float next = c.z0 + (k + .5f) * c.dz, dz = std::min(step, next - z);
      float T, w;
      diagnose(meanAt(3, z + .5f * dz), meanAt(4, z + .5f * dz), z + .5f * dz, expf(lnp), T, w);
      lnp -= kG * dz / (kRd * T * (1 + .61f * meanAt(4, z + .5f * dz)));
      z += dz;
      if (z < next - 1e-3f) continue;
      P[k] = expf(lnp);
      diagnose(mean[3][k], mean[4][k], z, P[k], T, w);
      tv[k] = T * (1 + .61f * (mean[4][k] - w) - w);
      rho[k] = P[k] / (kRd * tv[k]);
      diagnose(h, q, z, P[k], T, w);
      radius[k] = std::max(cbrtf(3 * rho[k] * w / (4 * 3.14159f * 1000 * droplets)), 3e-6f);
      ++k;
    }
    rhoFloor[0] = rho[0];
    rhoFloor[K] = rho[K - 1];
    for (k = 1; k < K; ++k) rhoFloor[k] = .5f * (rho[k] + rho[k - 1]);
  }
  c.P = upload(P);
  c.rho = upload(rho);
  c.rhoFloor = upload(rhoFloor);
  c.meanTv = upload(tv);
  for (int q = 0; q < kFields; ++q) c.mean[q] = upload(mean[q]);
  float *size16 = upload(radius);

  int batch = 0;
  for (int b : {32, 26, 25, 20, 16})
    if (K % b == 0) {
      batch = b;
      break;
    }
  CHECK(!batch);
  int dims[2] = {N, N}, real[2] = {N, N + 2}, bins[2] = {N, N / 2 + 1};
  cufftHandle forward, back;
  size_t w1, w2;
  CHECK(cufftCreate(&forward));
  CHECK(cufftCreate(&back));
  CHECK(cufftSetAutoAllocation(forward, 0));
  CHECK(cufftSetAutoAllocation(back, 0));
  CHECK(cufftMakePlanMany(forward, 2, dims, real, 1, N * (N + 2), bins, 1, N * (N / 2 + 1), CUFFT_R2C, batch, &w1));
  CHECK(cufftMakePlanMany(back, 2, dims, bins, 1, N * (N / 2 + 1), real, 1, N * (N + 2), CUFFT_C2R, batch, &w2));
  void *work = gpu<char>(std::max(w1, w2));
  CHECK(cufftSetWorkArea(forward, work));
  CHECK(cufftSetWorkArea(back, work));

  const dim3 block(32, 8), all((N + 31) / 32, (N + 7) / 8, K), columns((N / 2 + 1 + 31) / 32, (N + 7) / 8);
  const dim3 columnsAll((N + 31) / 32, (N + 7) / 8);
  const dim3 rowBlock(64), rows((N + 63) / 64, K);
  float *fast = gpu<float>(2 * size_t(N) * K);
  std::vector<float> fastest(2 * size_t(N) * K);
  auto project = [&] {
    kDivergence<<<all, block>>>(c, s, pressure);
    const size_t plane = size_t(N / 2 + 1) * N;
    for (int k = 0; k < K; k += batch)
      CHECK(cufftExecR2C(forward, pressure + 2 * k * plane, spectrum + k * plane));
    kColumns<<<columns, block>>>(c, spectrum, ratio);
    for (int k = 0; k < K; k += batch)
      CHECK(cufftExecC2R(back, spectrum + k * plane, pressure + 2 * k * plane));
    kPush<<<all, block>>>(c, s, pressure);
  };
  const auto start = std::chrono::steady_clock::now();
  auto wall = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
  auto write = [&](const std::string &name, bool whole) {
    kExtinction<<<all, block>>>(c, s, size16, lift);
    FILE *f = fopen(name.c_str(), "wb");
    CHECK(!f);
    fwrite(&c.N, 4, 2, f);
    fwrite(&c.dx, 4, 2, f);
    auto put = [&](float *p) {
      CHECK(cudaMemcpy(fine.data(), p, n * 4, cudaMemcpyDeviceToHost));
      CHECK(fwrite(fine.data(), 4, n, f) != n);
    };
    put(lift);
    if (whole)
      for (int q : {2, 0, 1, 3, 4}) put(s.f[q]);
    fclose(f);
  };
  auto moment = [&](const std::string &name, float when) {
    clouds::Wind wind{N / kCoarse, K / kCoarse, c.dx * kCoarse, c.dz * kCoarse, {}};
    wind.v.resize(3 * size_t(wind.across) * wind.across * wind.up);
    kWind<<<dim3((wind.across + 31) / 32, (wind.across + 7) / 8, wind.up), block>>>(c, s, lift);
    CHECK(cudaMemcpy(wind.v.data(), lift, wind.v.size() * 4, cudaMemcpyDeviceToHost));
    kExtinction<<<all, block>>>(c, s, size16, lift);
    CHECK(cudaMemcpy(fine.data(), lift, n * 4, cudaMemcpyDeviceToHost));
    clouds::pack(name, fine.data(), N, K, c.dx, c.dz, c.z0, wind, when, kFields > 5 ? 1e-5f : clouds::kClear); // ice is thin, and deep
    fflush(stdout);
  };
  // Slices for a finer box's floor, or from a coarser run for this one's.
  constexpr int kRows = 6;
  constexpr float kSliceEvery = 4;
  FILE *slices = getenv("SLICES") ? fopen(getenv("SLICES"), "wb") : nullptr;
  FILE *below = getenv("BELOW") ? fopen(getenv("BELOW"), "rb") : nullptr;
  clouds::need(!getenv("SLICES") || slices, "cannot write SLICES");
  clouds::need(!getenv("BELOW") || below, "cannot open BELOW");
  const int sliceRow = int(std::lround((option("FLOOR", 0) - c.z0) / c.dz));
  double nextSlice = 0;
  const auto slice = [&] {
    std::vector<float> row(size_t(N) * N * kRows);
    for (int q = 0; q < kFields; ++q) {
      CHECK(cudaMemcpy(row.data(), s.f[q] + size_t(sliceRow) * N * N, row.size() * 4, cudaMemcpyDeviceToHost));
      CHECK(fwrite(row.data(), 4, row.size(), slices) != row.size());
    }
  };
  if (slices) {
    fwrite(&c.N, 4, 1, slices);
    fwrite(&c.dx, 4, 2, slices);
  }
  Below under{};
  float *held[2] = {nullptr, nullptr}, rise[2] = {0, 0}, *riseGpu = nullptr;
  std::vector<float> sheet;
  int have = -1; // `held[1]` is this many slices in
  const auto feed = [&](double when) {
    if (!below) return;
    while (when >= have * double(kSliceEvery) - 1e-6) {
      std::swap(held[0], held[1]);
      rise[0] = rise[1];
      CHECK(fread(sheet.data(), 4, sheet.size(), below) != sheet.size());
      CHECK(cudaMemcpy(held[1], sheet.data(), sheet.size() * 4, cudaMemcpyHostToDevice));
      double sum = 0;
      const size_t layer = size_t(under.n) * under.n;
      for (size_t a = 0; a < layer; ++a) sum += sheet[2 * layer * kRows + a];
      rise[1] = float(sum / double(layer));
      if (++have == 0) continue; // the first fills both ends
    }
    under.a = held[0];
    under.b = held[1];
    CHECK(cudaMemcpy(riseGpu, rise, 8, cudaMemcpyHostToDevice));
    const float t = float(when / kSliceEvery) - (have - 1);
    kBelow<<<dim3((N + 31) / 32, (N + 7) / 8, std::min(K, int(kFollow / c.dz) + 1)), block>>>(c, s, under, t, riseGpu);
  };
  if (below) {
    clouds::need(fread(&under.n, 4, 1, below) == 1 && fread(&under.dx, 4, 2, below) == 2, "BELOW ends early");
    clouds::need(under.n * under.dx > N * c.dx - 1, "BELOW must be as wide as the box");
    under.x = X - N / 2 * c.dx;
    under.y = Y - N / 2 * c.dx;
    under.rows = kRows;
    sheet.resize(size_t(under.n) * under.n * kRows * kFields);
    held[0] = gpu<float>(sheet.size());
    held[1] = gpu<float>(sheet.size());
    riseGpu = gpu<float>(2);
  }
  feed(0);
  project();
  double t = 0, report = 0, shot = option("START", 0);
  int step = 0, shots = 0;
  while (t < seconds) {
    kFastest<<<rows, rowBlock>>>(c, s, fast);
    CHECK(cudaMemcpy(fastest.data(), fast, fastest.size() * 4, cudaMemcpyDeviceToHost));
    float m = 0, w = 0;
    for (size_t a = 0; a < fastest.size(); a += 2) m = std::max(m, fastest[a]), w = std::max(w, fastest[a + 1]);
    if (!(m < 1e3f)) {
      printf("blew up at %g s\n", t);
      return 1;
    }
    const float dt = std::min({.12f * c.dx, .65f / m, float(seconds - t) + 1e-3f,
                               every > 0 && shot > t ? float(shot - t) + 1e-3f : 1e9f,
                               slices && nextSlice > t ? float(nextSlice - t) + 1e-4f : 1e9f});
    if (slices && t >= nextSlice - 1e-6) {
      slice();
      nextSlice += kSliceEvery;
    }
    if (t >= report) {
      report += seconds / 10;
      printf("t %4.0f s, step %d of %.2f s, updraft %.1f m/s, wall %.0f s\n", t, step, dt, w, wall());
      fflush(stdout);
    }
    const float A[3] = {0, -5.f / 9, -153.f / 128}, B[3] = {1.f / 3, 15.f / 16, 8.f / 15};
    if (cooling) kGlow<<<columnsAll, block>>>(c, s, cooling); // slow enough for once a step
    for (int stage = 0; stage < 3; ++stage) {
      kLift<<<all, block>>>(c, s, lift);
      kSlopes<<<all, block>>>(c, s, r, lift, cooling, A[stage]);
      kStep<<<all, block>>>(c, s, r, B[stage] * dt);
      if (stage == 2) feed(t + dt);
      project();
    }
    t += dt;
    ++step;
    CHECK(cudaGetLastError());
    if (every > 0 && t >= shot) {
      char tail[32];
      snprintf(tail, sizeof tail, ".%04d.clouds", shots++);
      moment(out + tail, float(t));
      shot += every;
    }
  }
  write(out, option("STATE", 1) > 0);
  printf("end t %.0f s, %d steps, wall %.0f s\n", t, step, wall());
}
