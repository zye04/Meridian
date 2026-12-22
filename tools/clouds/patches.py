#!/usr/bin/env python3
"""Dry gaps in a layer of a state from simulate, so that clouds come in fields
with sky between them: patches.py STATE BOTTOM TOP DRIER SHARE SIZE [SEED].
Changes STATE: over SHARE of the area the layer holds DRIER kg/kg less water;
gaps are about SIZE meters wide."""
import sys

import numpy as np

path, bottom, top, drier, share, size = sys.argv[1], *map(float, sys.argv[2:7])
rng = np.random.default_rng(int(sys.argv[7]) if len(sys.argv) > 7 else 2)
n, levels = map(int, np.fromfile(path, np.int32, 2))
dx, dz = np.fromfile(path, np.float32, 2, offset=8)
water = np.memmap(path, np.float32, "r+", 16 + 5 * 4 * n * n * levels, (levels, n, n))
k = np.hypot(np.fft.fftfreq(n, dx)[:, None], np.fft.rfftfreq(n, dx)[None]) * size
f = np.fft.rfft2(rng.standard_normal((n, n))) * k / (0.3 + k**4)
f = np.fft.irfft2(f, (n, n))
edge = np.quantile(f, share)
dry = np.clip(0.5 + (edge - f) / (1.2 * f.std()), 0, 1)
z = (np.arange(levels) + 0.5) * dz
for level in np.flatnonzero((z > bottom) & (z < top)):
    water[level] -= drier * dry
