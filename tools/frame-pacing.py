#!/usr/bin/env python3
"""How fast and how even the frames of a --route benchmark were.

usage: python3 -I tools/frame-pacing.py BENCH.csv FILE.route

The lows are the mean of the slowest 1 % and 0.5 % of frames, as frames a second.
"""
import csv
import sys


def low(ms, share):
    slowest = sorted(ms)[-max(1, int(len(ms) * share)):]
    return 1000 * len(slowest) / sum(slowest)


def row(name, ms):
    change = sum(abs(b - a) for a, b in zip(ms, ms[1:])) / max(len(ms) - 1, 1)
    print(f"{name:<9}{1000 * len(ms) / sum(ms):6.0f} fps{low(ms, .01):7.0f}{low(ms, .005):8.0f}"
          f"{max(ms):9.1f} ms{change:8.2f} ms")


def main():
    with open(sys.argv[1]) as file:
        frames = [float(r["frame_ms"]) for r in csv.DictReader(l for l in file if not l.startswith("#"))]
    with open(sys.argv[2]) as file:
        keys = [l.split() for l in file if l.strip() and not l.startswith("#")]
    seconds, now = [], -frames[0] / 1000
    for ms in frames:
        now += ms / 1000
        seconds.append(now)
    segments = {}
    label = ""
    for i, key in enumerate(keys):
        label = key[6] if len(key) > 6 else label
        end = float(keys[i + 1][0]) if i + 1 < len(keys) else float("inf")
        segments.setdefault(label, []).extend(
            ms for ms, t in zip(frames, seconds) if float(key[0]) <= t < end)
    print(f"{'':<9}{'mean':>10}{'1 %':>7}{'0.5 %':>8}{'worst':>12}{'change':>11}")
    row("all", frames)
    for name, ms in segments.items():
        if len(ms) > 20:
            row(name, ms)


main()
