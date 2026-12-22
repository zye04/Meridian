#!/usr/bin/env python3
"""Packs simulate's clouds for the engine: pack.py IN OUT.clouds

Only air that holds cloud is stored, as bricks of 8^3 cells (9^3 samples: the
last ones repeat the neighbour's first, so a brick filters on its own), one
byte per sample: the square root of the extinction over the file's largest.
Each level halves the detail of the one before. Must match cloud_volume.cpp.
"""
import struct
import sys

import numpy as np

BRICK = 8
LEVELS = 4
CLEAR = 3e-4  # 1/m: 3 % of the light over 100 m


def bricks_of(e, peak):
    """Index (z, y, x) and bricks of one level; the air repeats sideways."""
    k, n, _ = e.shape
    code = np.rint(np.sqrt(np.clip(e / peak, 0, 1)) * 255).astype(np.uint8)
    code = np.pad(np.pad(code, ((0, 0), (0, 1), (0, 1)), mode="wrap"), ((0, 1), (0, 0), (0, 0)))
    nk, nn = k // BRICK, n // BRICK
    view = np.lib.stride_tricks.sliding_window_view(code, (9, 9, 9))[::BRICK, ::BRICK, ::BRICK]
    view = view[:nk, :nn, :nn]
    full = view.max(axis=(3, 4, 5)) > np.sqrt(CLEAR / peak) * 255
    # Empty bricks: how many bricks away the nearest cloud is (a box), so rays jump.
    away = np.zeros(full.shape, np.uint32)
    near = full.copy()
    for d in range(1, 64):
        if near.all():
            break
        grown = near.copy()
        grown[1:] |= near[:-1]
        grown[:-1] |= near[1:]
        for axis in (1, 2):
            grown |= np.roll(grown, 1, axis) | np.roll(grown, -1, axis)
        away[grown & ~near] = d
        near = grown
    away[~near] = 63
    return full, away, view[full]


def main():
    with open(sys.argv[1], "rb") as f:
        n, k = np.fromfile(f, np.int32, 2)
        dx, dz = np.fromfile(f, np.float32, 2)
        e = np.fromfile(f, np.float32, int(n) * n * k).reshape(k, n, n)
    # How much of the sun's light the clouds keep from the ground, on average
    # (thick cloud still passes light it scattered: 1 / (1 + 0.1 depth)).
    shade = float(1 - (1 / (1 + 0.1 * e.sum(0) * dz)).mean())
    whole = BRICK << (LEVELS - 1)
    e = np.pad(e, ((0, -k % whole), (0, 0), (0, 0)))
    peak = float(e.max())
    index, stored, tables, count, first = [], [], b"", 0, 0
    for level in range(LEVELS):
        full, away, bricks = bricks_of(e, peak)
        entry = 0x80000000 | away
        entry[full] = count + np.arange(len(bricks), dtype=np.uint32)
        tables += struct.pack("<4I2f", full.shape[1], full.shape[0], first, len(bricks),
                              dx * 2**level, dz * 2**level)
        index.append(entry.astype("<u4").tobytes())
        stored.append(bricks.tobytes())
        count += len(bricks)
        first += entry.size
        a, b, _ = e.shape
        e = e.reshape(a // 2, 2, b // 2, 2, b // 2, 2).mean(axis=(1, 3, 5))
    with open(sys.argv[2], "wb") as f:
        f.write(struct.pack("<4s4I2f", b"MCLD", 1, LEVELS, count, first, peak, shade))
        f.write(tables)
        f.writelines(index)
        f.writelines(stored)
    print(f"{sys.argv[2]}: {n * dx / 1000:.1f} km, {count} bricks, {count * 729 / 1e6:.1f} MB, "
          f"peak {peak:.3f} /m, shade {shade:.2f}")


if __name__ == "__main__":
    main()
