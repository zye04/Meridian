#!/usr/bin/env python3
"""lay-litter.py SOIL.surface LITTER.surface OUT.surface [--cover 0.3] [--thick 0.0025] [--light 1.6] [--picture OUT.jpg]

The stalks of one ground scan laid on the crumbs of another, as one ground: a place's layers lie beside each other, not on each other.
A stalk is what is lighter and higher in the litter's scan than the ground around it; --cover is the share looked at, before crumbs
of it are thrown out. --thick: how far stalks lie above the soil, in metres, so that they cast shadows. --light: against the soil.
--picture: a look from above, lit from one side. Needs numpy, scipy, Pillow."""
import argparse

import numpy as np
from PIL import Image
from scipy import ndimage as nd


def load(path):
    with open(path, "rb") as f:
        assert f.read(4) == b"MSF1", path
        size, metres = int(np.fromfile(f, "<u4", 1)[0]), float(np.fromfile(f, "<f4", 1)[0])
        return size, metres, np.fromfile(f, "<f4").reshape(size, size, 4).astype(float)


a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
a.add_argument("soil"), a.add_argument("litter"), a.add_argument("out"), a.add_argument("--picture")
a.add_argument("--cover", type=float, default=0.3), a.add_argument("--thick", type=float, default=0.0025), a.add_argument("--light", type=float, default=1.6)
a = a.parse_args()
size, metres, soil = load(a.soil)
other, side, litter = load(a.litter)
assert other == size, "both scans must have the same number of points"
cell = side / size
soft = lambda x, mm: nd.gaussian_filter(x, mm / 1000 / cell, mode="wrap")

bright = np.log(litter[..., :3].sum(-1) + 0.02)
lighter, higher = soft(bright, 0.7) - soft(bright, 7), soft(litter[..., 3], 0.7) - soft(litter[..., 3], 7)
stalk = lighter / lighter.std() + 0.6 * higher / higher.std()
stalk = np.clip((stalk - np.percentile(stalk, 100 * (1 - a.cover))) / (0.5 * stalk.std()), 0, 1)
pieces, _ = nd.label(stalk > 0.3)
stalk = soft(stalk * ((pieces > 0) & (np.bincount(pieces.ravel())[pieces] > 7.2e-6 / cell**2)), 0.4)

grey = soil[..., :3].mean(-1, keepdims=True)
earth = grey + (soil[..., :3] - grey) * 0.7  # less orange, and its pebbles stand out less
mean = earth.mean((0, 1))
earth = mean * (earth / mean) ** 0.8
grey = litter[..., :3].mean(-1, keepdims=True)
old = (grey + (litter[..., :3] - grey) * 0.6) * (a.light * mean.sum() / litter[..., :3].mean((0, 1)).sum())  # last year's, weathered
colour = earth * (1 - stalk[..., None]) + old * stalk[..., None]
under = soil[..., 3]
over = np.maximum(under, soft(nd.maximum_filter(soft(under, 3), max(int(4e-3 / cell), 1), mode="wrap"), 4)) + a.thick  # they bridge gaps
height = under * (1 - stalk) + over * stalk
height -= height.mean()
with open(a.out, "wb") as f:
    f.write(b"MSF1")
    np.array([size], "<u4").tofile(f), np.array([metres], "<f4").tofile(f)
    np.dstack([colour, height]).astype("<f4").tofile(f)
print(f"stalks cover {stalk.mean():.2f}, mean colour {colour.mean((0, 1)).round(3)}")
if a.picture:
    gy, gx = np.gradient(soft(height, 0.6)[:1200, :1200], metres / size)
    lit = np.clip((-0.55 * gx - 0.55 * gy + 0.63) / np.sqrt(1 + gx**2 + gy**2), 0.08, 1)
    Image.fromarray((np.clip(colour[:1200, :1200] * lit[..., None] * 2.2, 0, 1) ** (1 / 2.2) * 255).astype("u1")).save(a.picture, quality=90)
