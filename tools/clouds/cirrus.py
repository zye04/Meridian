#!/usr/bin/env python3
"""Air for high clouds of ice: cirrus.py OUT KIND [SEED [CELL]], a start for refine built
with -DICE. 256 cells of CELL (100 m) across, from the ground up.

cells: around 9 km a moist layer that is just unstable turns over: cirrocumulus.
streaks: calm air with small wet pockets scattered in it. Their crystals fall
into slower wind below, moist enough to keep them, and trail: cirrus.
tufts: heads apart from each other, ragged, with short tails that bend as the wind
turns and eddies of kilometres carry each its own way: cirrus uncinus. Streaks alone,
all one way, looked like motion blur from below.
"""
import sys

import numpy as np

D = float(sys.argv[4]) if len(sys.argv) > 4 else 100.0
N, K = 256, round(11200 / D)
rng = np.random.default_rng(int(sys.argv[3]) if len(sys.argv) > 3 else 4)
tufts = sys.argv[2] == "tufts"
streaks = {"cells": False, "streaks": True, "tufts": True}[sys.argv[2]]
z = (np.arange(K) + 0.5) * D
theta = np.interp(z, [0, 8000, 8700, 9300, 9500, 11200], [290, 325, 328.0, 328.0, 331, 345])
if streaks:
    theta = np.interp(z, [0, 8000, 11200], [290, 324, 345])
if tufts:  # the air the heads form in turns over by itself
    theta = np.interp(z, [0, 8000, 8950, 9450, 9550, 11200], [290, 324, 330.4, 330.4, 333.6, 345])
pi = np.empty(K)
p = 1.0
for k in range(K):  # hydrostatic, near enough
    pi[k] = p - 9.81 * D / 2 / (1004 * theta[k])
    p -= 9.81 * D / (1004 * theta[k])
T = theta * pi
P = 1e5 * pi ** (1004 / 287)
e = 610.78 * np.exp(21.875 * (T - 273.16) / (T - 7.66))
full = 0.622 * e / (P - 0.378 * e)
wet = np.interp(z, [0, 6500, 7500, 8600, 8700, 9300, 9400, 11200], [0.4, 0.35, 0.65, 0.95, 1.16, 1.16, 0.5, 0.2])
if streaks:
    wet = np.interp(z, [0, 6000, 7000, 7800, 9100, 9400, 9600, 11200], [0.4, 0.4, 0.8, 0.97, 1.03, 1.03, 0.6, 0.2])
u = np.interp(z, [0, 6000, 7500, 9000, 11200], [5, 14, 20, 31, 34])
v = np.interp(z, [0, 7500, 9000, 11200], [0, 1, 5, 6])
if streaks:
    u = np.interp(z, [0, 6000, 7000, 9200, 11200], [5, 15, 18, 30, 33])


def patches(size, power):
    """Smooth noise, mean 0, sd 1, with nothing smaller than `size` (m)."""
    k = np.hypot(np.fft.fftfreq(N, D)[:, None], np.fft.rfftfreq(N, D)[None])
    f = np.fft.rfft2(rng.standard_normal((N, N))) * np.exp(-0.5 * (k * size) ** 2) * (k + 1e-5) ** -power
    f[0, 0] = 0
    f = np.fft.irfft2(f, (N, N))
    return f / f.std()


wide = patches(1500, 1.0)
layer = ((z > 8650) & (z < 9350))[:, None, None]
q = (full * wet)[:, None, None] * (1 + 0.10 * layer * wide)
if streaks:
    # Ragged, of many sizes: round ones alike grew rows of saucers.
    rough = (patches(220, 0.0) + 0.8 * patches(130, 0.0) + 0.7 * patches(500, 0.0)) / 1.46
    if D < 75:  # room for the fibres between them
        rough = (rough + 0.8 * patches(70, 0.0)) / 1.28
    pockets = np.maximum(rough - 1.3, 0) * np.clip(0.2 + 0.9 * wide, 0, 1.8)
    layer = np.exp(-0.5 * ((z - 9250) / 120) ** 2)[:, None, None]
    q = full[:, None, None] * (wet[:, None, None] + 1.8 * layer * pockets)
q = np.maximum(q, 0)
h = (T + 9.81 * z / 1004)[:, None, None] + (0.08 if streaks else 0.15) * layer * np.stack([patches(150, 0.3) for _ in range(K)])
one = np.ones((K, N, N), np.float32)
eddyU, eddyV, vMean = 0 * one, 0 * one, 3
if tufts:
    # Eddies of 3.5 km, 1 m/s, unlike each other every 700 m up.
    kx, ky = np.fft.rfftfreq(N, D)[None] * 2j * np.pi, np.fft.fftfreq(N, D)[:, None] * 2j * np.pi
    deep = [patches(3500, 0.0) for _ in range(5)]
    for k in range(K):
        a = np.clip((z[k] - 6800) / 700, 0, 3.999)
        i, t = int(a), a - int(a)
        f = np.fft.rfft2(deep[i] * np.cos(t * np.pi / 2) + deep[i + 1] * np.sin(t * np.pi / 2))
        eddyU[k], eddyV[k] = np.fft.irfft2(-ky * f, (N, N)), np.fft.irfft2(kx * f, (N, N))
    scale = 1.0 / np.sqrt((eddyU ** 2 + eddyV ** 2).mean())
    eddyU, eddyV = eddyU * scale, eddyV * scale
    # From the heads to the ends of the tails the wind slows by 5.5 m/s and turns.
    v = v + 4.0 * np.sin(np.interp(z, [7000, 9300], [0, np.pi / 2]))
    vMean = v[(z > 7500) & (z < 9500)].mean()
    u = np.interp(z, [0, 6000, 7000, 9300, 11200], [14.5, 22.5, 24.5, 30, 31])
    # The heads: of many sizes, in groups, each a handful of threads.
    wet = np.interp(z, [0, 6000, 7000, 7900, 8700, 9100, 9400, 9600, 11200],
                    [0.4, 0.4, 0.82, 0.82 + 0.1, 0.96 - 0.02, 0.96, 0.96, 0.6, 0.2])
    yy, xx = np.mgrid[0:N, 0:N] * D
    groups = patches(2200, 0.3)
    spots, tall = np.zeros((N, N)), np.zeros((N, N))
    placed = 0
    while placed < 120:
        x0, y0 = rng.random(2) * N * D
        if rng.random() > 1 / (1 + np.exp(-2 * groups[int(y0 / D), int(x0 / D)])):
            continue
        r = 200 * np.exp(0.55 * rng.standard_normal())
        turn, long = rng.random() * np.pi, 1 + 1.6 * rng.random()
        dx, dy = (xx - x0 + N * D / 2) % (N * D) - N * D / 2, (yy - y0 + N * D / 2) % (N * D) - N * D / 2
        a, b = dx * np.cos(turn) + dy * np.sin(turn), dy * np.cos(turn) - dx * np.sin(turn)
        e = np.exp(0.5 * rng.standard_normal()) * np.exp(-0.5 * ((a / (r * long)) ** 2 + (b / r) ** 2))
        tall += e * 220 * rng.standard_normal()
        spots += e
        placed += 1
    threads = 1.6 * np.maximum(-0.55 + 0.75 * (patches(120, 0.0) + 0.7 * patches(280, 0.0)) / 1.22, 0)
    heads = 9250 + tall / np.maximum(spots, 0.3)  # each at a height of its own
    layer = np.exp(-0.5 * ((z[:, None, None] - heads) / 110) ** 2)
    q = np.maximum(full[:, None, None] * (wet[:, None, None] + 1.35 * layer * np.minimum(spots, 2) * threads), 0)
    h = h + 0.03 * layer * np.minimum(spots, 1) * np.stack([patches(120, 0.0) for _ in range(K)])
with open(sys.argv[1], "wb") as f:
    np.array([N, K], np.int32).tofile(f)
    np.array([D, D], np.float32).tofile(f)
    for a in (0 * one, 0 * one, one * (u - 26)[:, None, None] + eddyU, one * (v - vMean)[:, None, None] + eddyV, one * h, one * q):
        a.astype(np.float32).tofile(f)
