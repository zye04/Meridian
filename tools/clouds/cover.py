#!/usr/bin/env python3
"""How much sky the series in FOLDER... cover: of their first, middle and last
moments the share of columns over an optical depth of 1 (what presets/skies.json
calls cover) and of 0.1 (thin ice), and the least and most any sixteenth holds."""
import glob
import os
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np

ZERO = 64 / 255  # kZero in pack.h
BRICK, SAMPLES = 8, 11


def depths(path):
    """Optical depth of every column, from the finest level."""
    data = np.memmap(path, np.uint8, "r")
    _, _, levels, bricks, entries, peak = struct.unpack("<4s4If", bytes(data[:24]))
    across, up, first, _, _, cell_up = struct.unpack("<4I2f", bytes(data[56:80]))
    at = 56 + 24 * levels
    index = np.frombuffer(data[at : at + 4 * entries], "<u4")[first : first + across * across * up]
    index = index.reshape(up, across, across)
    at += 4 * entries
    samples = data[at : at + bricks * SAMPLES**3].reshape(bricks, SAMPLES, SAMPLES, SAMPLES)
    extinction = (np.maximum(np.arange(256) / 255 - ZERO, 0) / (1 - ZERO)) ** 2 * peak * cell_up
    columns = np.zeros((across, BRICK, across, BRICK), np.float32)
    for layer in index:
        z, x = np.nonzero(layer < 0x80000000)
        if len(z):
            own = samples[layer[z, x]][:, 1 : 1 + BRICK, 1 : 1 + BRICK, 1 : 1 + BRICK]
            np.add.at(columns, (z, slice(None), x), extinction[own].sum(1))
    return columns.reshape(across * BRICK, across * BRICK)


def measure(path):
    depth = depths(path)
    cloudy = depth > 1
    part = len(depth) // 4
    parts = cloudy.reshape(4, part, 4, part).mean((1, 3))
    return path, cloudy.mean(), (depth > 0.1).mean(), parts.min(), parts.max()


if __name__ == "__main__":
    chosen = []
    for folder in sys.argv[1:]:
        files = sorted(glob.glob(os.path.join(folder, "*.clouds")))
        chosen += [files[i] for i in sorted({0, len(files) // 2, len(files) - 1})] if files else []
    if not chosen:
        sys.exit(__doc__)
    with ProcessPoolExecutor(4) as pool:
        for path, cover, thin, least, most in pool.map(measure, chosen):
            print(f"{path}: cover {cover:.2f}, thin too {thin:.2f}, from {least:.2f} to {most:.2f}")
