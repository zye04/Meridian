#!/usr/bin/env python3
"""Is the land the same shape at every level of detail? One pose, the land made so many times coarser
(land.coarser), and how far each picture's surface lies from the next one's, in pixels of the finished picture.

  python3 -I tools/land-levels.py DIR VIEW... [--fov 110] [--width 2560] [--most 1.0]

DIR holds what --capture-views with --capture-surfaces wrote: VIEW-1.png, VIEW-1-depth.pfm, VIEW-2..., the number
being land.coarser. Each is held against the next larger one. From 1 to 2 every tile changes once: what a doubling of the
distance does. By steps of 1.19, a fourth part of that, one sees what a single swap does: walking brings the same. Fails (exit 1)
unless 99.9 % of the surface moves less than --most pixels at every swap. Beside it, the pictures: how far they are
apart once both are blurred to the coarser one's sharpness, of 255.
The eye doesn't take the mean of a picture: it finds the one place that changes. So both are also taken over patches of
48 pixels, and the worst of them say how a swap looks: "worst patch" is the mean change of brightness in the worst one of
a hundred and in the very worst, and where that is. Writes DIR/VIEW-moved.png (black 0, white 4 pixels) and
DIR/VIEW-changed.png (the patches, white 16 of 255)."""
import argparse
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter


def pfm(path):
    with open(path, "rb") as f:
        assert f.readline().strip() == b"PF"
        w, h = map(int, f.readline().split())
        f.readline()
        return np.frombuffer(f.read(w * h * 12), "<f4").reshape(h, w, 3)[::-1]


def points(folder, name, fov):
    """Where every pixel's surface is, the camera at 0 looking along z; no surface: nan."""
    z = pfm(folder / f"{name}-depth.pfm")[..., 0].astype(np.float64)
    h, w = z.shape
    side = 2 * np.tan(np.radians(fov) / 2) / w
    x = (np.arange(w) + 0.5 - w / 2) * side
    y = (np.arange(h) + 0.5 - h / 2) * side
    z = np.where(z > 0, z, np.nan)
    return np.stack([z * x, z * y[:, None], z], -1)


def to_triangle(p, a, b, c):
    """How far points are from triangles (Ericson, Real-Time Collision Detection, 5.1.5), all at once."""
    ab, ac, ap = b - a, c - a, p - a
    dot = lambda u, v: np.einsum("...i,...i", u, v)
    d1, d2 = dot(ab, ap), dot(ac, ap)
    d3, d4 = dot(ab, p - b), dot(ac, p - b)
    d5, d6 = dot(ab, p - c), dot(ac, p - c)
    va, vb, vc = d3 * d6 - d5 * d4, d5 * d2 - d1 * d6, d1 * d4 - d3 * d2
    with np.errstate(all="ignore"):
        whole = va + vb + vc
        v, w = vb / whole, vc / whole
        out = np.linalg.norm(ap - ab * v[..., None] - ac * w[..., None], axis=-1)
        inside = (v >= 0) & (w >= 0) & (v + w <= 1)
        edge = lambda o, e, q: np.linalg.norm(q - e * np.clip(dot(q, e) / dot(e, e), 0, 1)[..., None], axis=-1)
        edges = np.minimum(np.minimum(edge(a, ab, ap), edge(a, ac, ap)), edge(b, c - b, p - b))
    return np.where(inside, out, edges)


def moved(folder, one, other, fov, width, every=4, reach=6):
    """Pixels between the surface of `one` and that of `other`, at every `every`th pixel."""
    P, Q = points(folder, one, fov), points(folder, other, fov)
    h, w = P.shape[:2]
    edge = reach + 2
    ys, xs = np.mgrid[edge : h - edge : every, edge : w - edge : every]
    p = P[ys, xs]
    away = np.linalg.norm(p, axis=-1)
    pixel = away * (2 * np.tan(np.radians(fov) / 2) / width) * (p[..., 2] / away)  # what one covers there, across the ray
    best = np.full(p.shape[:2], np.inf)
    for dy in range(-reach, reach):
        for dx in range(-reach, reach):
            a, b, c, d = Q[ys + dy, xs + dx], Q[ys + dy, xs + dx + 1], Q[ys + dy + 1, xs + dx], Q[ys + dy + 1, xs + dx + 1]
            for corners in ((a, b, c), (b, d, c)):
                best = np.fmin(best, to_triangle(p, *corners))
    result = best / pixel
    result[~np.isfinite(p[..., 2]) | ~np.isfinite(best)] = np.nan
    return result


def pictures(folder, one, other):
    a, b = (np.asarray(Image.open(folder / f"{n}.png").convert("RGB").filter(ImageFilter.GaussianBlur(4)), np.float32) for n in (one, other))
    return np.abs(a - b).mean(-1)


PATCH = 48


def patches(change):
    """The mean over every patch."""
    h, w = (v // PATCH * PATCH for v in change.shape)
    return change[:h, :w].reshape(h // PATCH, PATCH, w // PATCH, PATCH).mean((1, 3))


def work(job):
    folder, view, k, fov, width = job
    one, other = (f"{view}-{v}" for v in k)
    return view, k, moved(folder, one, other, fov, width), pictures(folder, one, other)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("views", nargs="+")
    parser.add_argument("--fov", type=float, default=110)
    parser.add_argument("--width", type=int, default=2560)
    parser.add_argument("--most", type=float, default=1.0)
    args = parser.parse_args()
    jobs = []
    for v in args.views:
        k = sorted((p.name[len(v) + 1 : -len("-depth.pfm")] for p in args.folder.glob(f"{v}-*-depth.pfm")), key=float)
        jobs += [(args.folder, v, pair, args.fov, args.width) for pair in zip(k, k[1:])]
    if not jobs:
        sys.exit("nothing to compare")
    fine = True
    print(f"view         swap    moved, pixels: half   95%    99%  99.9%   over {args.most:g} px    picture, of 255: mean   worst patch: 1 of 100, the worst  at")
    with ProcessPoolExecutor(min(len(jobs), 6)) as pool:
        for view, k, m, d in pool.map(work, jobs):
            q = np.nanpercentile(m, [50, 95, 99, 99.9])
            c = patches(d)
            y, x = np.unravel_index(c.argmax(), c.shape)
            fine &= bool(q[3] < args.most)
            print(f"{view:12} {":".join(k):11} {'':9} {q[0]:6.2f} {q[1]:6.2f} {q[2]:6.2f} {q[3]:6.2f} {100 * np.nanmean(m > args.most):9.2f} %  {'':18} {d.mean():5.2f} {'':12} {np.percentile(c, 99):7.1f} {c.max():11.1f}  {x * PATCH + PATCH // 2},{y * PATCH + PATCH // 2}")
            Image.fromarray(np.clip(c * 16, 0, 255).astype(np.uint8)).resize((c.shape[1] * 8, c.shape[0] * 8), 0).save(args.folder / f"{view}-{k[0]}-changed.png")
            Image.fromarray(np.clip(np.nan_to_num(m) * 63.75, 0, 255).astype(np.uint8)).save(args.folder / f"{view}-{k[0]}-moved.png")
    print("the same shape at every level" if fine else "NOT the same shape at every level")
    sys.exit(0 if fine else 1)


if __name__ == "__main__":
    main()
