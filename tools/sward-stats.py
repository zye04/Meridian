#!/usr/bin/env python3
"""The far sward's numbers (surface.glsl applySward, decisions.md "Far sward").
usage: python3 -I tools/sward-stats.py

The clump field c = 0.6 n(p) + 0.4 n(r), n smoothstep-interpolated value noise of
uniform hashes, r = (x+y, y-x) (the lattice turned 45 degrees), in clump units:
its mean and variance (kSwardFieldVariance), its gradient (a bent normal from the
clump height changes Lambert by ~2%), the log-normal mean of exp(-a (1 - c))
against the simulated one (kSwardMaxOpticalDepth: within 1% up to a = 6, and the
clump tops' peak at a low sun), the canopy BRDF's normalisation c(t)
(kSwardCanopyFit) and its toward/away values, and Hapke's multiple-scattering
term for comparison."""
import numpy as np
from math import erfc, sqrt
rng = np.random.default_rng(1)
N = 256
H1 = rng.random((N + 2, N + 2)); H2 = rng.random((3 * N + 4, 3 * N + 4))
def vn(H, x, y):
    i = np.floor(x).astype(int); j = np.floor(y).astype(int); fx = x - i; fy = y - j
    sx = fx * fx * (3 - 2 * fx); sy = fy * fy * (3 - 2 * fy)
    dsx = 6 * fx * (1 - fx); dsy = 6 * fy * (1 - fy)
    a, b, c, d = H[i, j], H[i + 1, j], H[i, j + 1], H[i + 1, j + 1]
    v = a + (b - a) * sx + (c - a) * sy + (a - b - c + d) * sx * sy
    gx = ((b - a) + (a - b - c + d) * sy) * dsx
    gy = ((c - a) + (a - b - c + d) * sx) * dsy
    return v, gx, gy
def field(x, y):
    v1, gx1, gy1 = vn(H1, x, y)
    rx, ry = x + y + N, y - x + N
    v2, gx2, gy2 = vn(H2, rx, ry)
    # chain rule: d/dx = d/drx - d/dry ; d/dy = d/drx + d/dry
    return 0.6 * v1 + 0.4 * v2, 0.6 * gx1 + 0.4 * (gx2 - gy2), 0.6 * gy1 + 0.4 * (gx2 + gy2)
x = rng.random(400000) * (N - 4) + 1; y = rng.random(400000) * (N - 4) + 1
c, gx, gy = field(x, y)
print(f"mean c {c.mean():.4f}  var c {c.var():.5f}  sd c {c.std():.4f}")
print(f"gradient sd per axis {gx.std():.4f} {gy.std():.4f}  E|g|^2 {np.mean(gx**2+gy**2):.4f}")
# Cast shadow: one step delta toward the sun (x axis), rise vs delta*tan(elev), heights scaled by k (height/size).
delta = 0.5
cs, _, _ = field(x + delta, y)
d = cs - c
sdd = d.std()
print(f"one-step difference sd (delta {delta}) {sdd:.4f}")
for k in (0.25, 0.5):
    for elev in (15, 30, 45, 60):
        t = delta * np.tan(np.radians(elev)) / k
        p = np.mean(d > t); g = 0.5 * erfc(t / (sdd * sqrt(2)))
        print(f"height/size {k}: elev {elev:2d}  P(shadow) {p:.4f}  gaussian {g:.4f}")
# Lambert with bent normals on flat ground: E[max(0, n'.L)] / L.y versus 1/sqrt(1+k^2 E|g|^2)
for k in (0.25, 0.5):
    for elev in (20, 40, 60):
        L = np.array([np.cos(np.radians(elev)), 0, np.sin(np.radians(elev))])  # z up here
        nx, ny, nz = -k * gx, -k * gy, np.ones_like(gx)
        nl = (nx * L[0] + nz * L[2]) / np.sqrt(nx**2 + ny**2 + 1)
        e = np.mean(np.maximum(nl, 0)) / L[2]
        a = 1 / np.sqrt(1 + k * k * np.mean(gx**2 + gy**2))
        print(f"height/size {k}: elev {elev}  E[N'.L]/N.L {e:.4f}  1/sqrt(1+k^2E|g|^2) {a:.4f}")
# Sward light: transmittance to depth (1 - c) D through the blades, exp(-a (1 - c)), a = kappa D / sin(elev).
# Its mean, for the footprint fade, against the second-order (log-normal) closed form.
for a in (0.5, 1, 2, 3, 4, 6, 8):
    e = np.mean(np.exp(-a * (1 - c)))
    approx = np.exp(-a * 0.5 + 0.5 * a * a * c.var())
    print(f"a {a}: E[exp(-a(1-c))] {e:.4f}  exp(-a/2 + a^2 var/2) {approx:.4f}  ratio {approx/e:.4f}  sd/mean {np.std(np.exp(-a*(1-c)))/e:.3f}")
# Canopy single scattering (turbid medium, spherical leaf angles, bi-Lambertian leaves
# that transmit a fraction tau of what they scatter; Ross 1981, Shultis & Myneni 1988):
# area phase p(b) = 8/(3 pi) [(1 - tau) S(b) + tau S(pi - b)], S(x) = sin x - x cos x,
# b the scattering angle (pi = straight back to the sun), sphere average 1.
# Single-scattered radiance over Lambert's at the same albedo: K = c p(b) / (mu_s + mu_v).
# c makes the directional-hemispherical reflectance equal Lambert's for the sun overhead.
def S(x): return np.sin(x) - x * np.cos(x)
tau = 0.06
th = np.linspace(0, np.pi / 2, 2001)[1:]; ph = np.linspace(0, 2 * np.pi, 801)[:-1]
T, P = np.meshgrid(th, ph, indexing="ij"); mv = np.cos(T)
def K(ms_vec, c=1.0):
    vx, vy, vz = np.sin(T) * np.cos(P), np.sin(T) * np.sin(P), np.cos(T)
    cosb = -(ms_vec[0] * vx + ms_vec[1] * vy + ms_vec[2] * vz)  # incoming propagation -L vs V
    b = np.arccos(np.clip(cosb, -1, 1))
    p = 8 / (3 * np.pi) * ((1 - tau) * S(b) + tau * S(np.pi - b))
    return c * p / (ms_vec[2] + mv)
dO = np.sin(T) * (th[1] - th[0]) * (ph[1] - ph[0])
k1 = K(np.array([0, 0, 1.0]))
c = 1 / (np.sum(k1 * mv * dO) / np.pi)
print(f"tau {tau}: normalization c {c:.4f}")
for elev in (30, 45, 60, 90):
    e = np.radians(elev); L = np.array([np.cos(e), 0, np.sin(e)])
    k = K(L, c); albedo = np.sum(k * mv * dO) / np.pi
    print(f"sun elev {elev}: hemispherical reflectance / Lambert {albedo:.3f}")
# examples: sun 35 deg up; viewer looking toward the sun vs away, view 10 deg above the ground
for name, az in (("toward sun", np.pi), ("away from sun", 0.0)):
    e = np.radians(35); L = np.array([np.cos(e), 0, np.sin(e)]); v = np.radians(80)
    V = np.array([np.sin(v) * np.cos(az), np.sin(v) * np.sin(az), np.cos(v)])
    b = np.arccos(np.clip(-(L @ V), -1, 1)); p = 8 / (3 * np.pi) * ((1 - tau) * S(b) + tau * S(np.pi - b))
    print(f"{name}: K {c * p / (L[2] + V[2]):.3f}")
# Multiple scattering (Hapke 1981, isotropic approximation of the multiply scattered part):
# K = c [p(b) + H(mu_s) H(mu_v) - 1] / (mu_s + mu_v), H(x) = (1 + 2x) / (1 + 2 gamma x),
# gamma = sqrt(1 - w), w the leaves' single-scattering albedo; c again makes the
# hemispherical reflectance Lambert's for an overhead sun.
def Hf(x, w): return (1 + 2 * x) / (1 + 2 * np.sqrt(1 - w) * x)
def Kms(ms_vec, w, c=1.0):
    vx, vy, vz = np.sin(T) * np.cos(P), np.sin(T) * np.sin(P), np.cos(T)
    b = np.arccos(np.clip(-(ms_vec[0] * vx + ms_vec[1] * vy + ms_vec[2] * vz), -1, 1))
    p = 8 / (3 * np.pi) * ((1 - tau) * S(b) + tau * S(np.pi - b))
    return c * (p + Hf(ms_vec[2], w) * Hf(mv, w) - 1) / (ms_vec[2] + mv)
for w in (0.06, 0.2, 0.32, 0.38, 0.5):
    cm = 1 / (np.sum(Kms(np.array([0, 0, 1.0]), w) * mv * dO) / np.pi)
    e = np.radians(40); L = np.array([np.cos(e), 0, np.sin(e)])
    out = []
    for name, az, vz in (("toward", np.pi, 25), ("away", 0.0, 25), ("side", np.pi / 2, 25), ("toward-grazing", np.pi, 8)):
        v = np.radians(90 - vz); V = np.array([np.sin(v) * np.cos(az), np.sin(v) * np.sin(az), np.cos(v)])
        b = np.arccos(np.clip(-(L @ V), -1, 1)); p = 8 / (3 * np.pi) * ((1 - tau) * S(b) + tau * S(np.pi - b))
        ks = c * p / (L[2] + V[2]); km = cm * (p + Hf(L[2], w) * Hf(V[2], w) - 1) / (L[2] + V[2])
        out.append(f"{name} single {ks:.2f} with multiple {km:.2f}")
    print(f"w {w}: c_ms {cm:.3f}; " + "; ".join(out))
# Low sun: the clump ratio's peak (c at its 99.9th percentile) and the log-normal mean's
# error for the optical depths a low sun reaches.
cf, _, _ = field(x, y)  # the clump field again (c above is the canopy's normalisation)
c999 = np.quantile(cf, 0.999)
for a in (4, 6, 8, 10, 12.5):
    e = np.mean(np.exp(-a * (1 - cf))); approx = np.exp(-a * 0.5 + 0.5 * a * a * cf.var())
    print(f"a {a}: mean ratio approx/exact {approx/e:.3f}; peak top / mean exact {np.exp(-a*(1-c999))/e:.1f}, / approx {np.exp(-a*(1-c999))/approx:.1f}")
