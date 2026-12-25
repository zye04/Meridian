"""How much a shape covers and how light it is, from eight sides, against the finest one of its kind: for trees and plants."""
import math
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from wood import frame, unit

THROUGH, SKY, FINE = 0.35, 0.5, 0.008
THREADS = 7


def suns():
    at = lambda turn, up: np.array([math.sin(turn) * math.cos(up), math.sin(up), math.cos(turn) * math.cos(up)])
    return [at(k * math.pi / 3 + 0.2, 0.75 if k % 2 else 0.4) for k in range(6)], [at(k * 2.4, math.asin((k + 0.5) / 8)) for k in range(8)]


def judge(things, middle, reach, cell=FINE, rays=80000):
    """From eight sides: the area covered, and what a white tree sends back and lets through of the sun (behind the eye, beside, in front) and the sky."""
    n = int(2 * reach / cell)
    sun, sky = suns()
    sides = [(math.sin(a), 0, math.cos(a)) for a in np.arange(5) * math.pi * 0.4] + [(math.sin(a), 0.8, math.cos(a)) for a in (0.4, 2.5, 4.6)]
    with ThreadPoolExecutor(THREADS) as some:  # the C part lets others run
        looks = list(some.map(lambda d: things.look(d, middle, cell, n), sun + sky + [np.asarray(s, float) for s in sides]))
    lights = [(d,) + l for d, l in zip(sun + sky, looks)]
    rows = []
    for side, (near, which) in zip(sides, looks[len(lights) :]):
        at = np.argwhere(which >= 0)
        area = len(at) * cell**2
        at = at[np.random.default_rng(1).choice(len(at), min(len(at), rays), replace=False)]
        own = which[at[:, 0], at[:, 1]]
        eye = frame(side)
        place = (np.c_[at[:, 1] + 0.5 - n / 2, at[:, 0] + 0.5 - n / 2, near[at[:, 0], at[:, 1]]] * cell) @ eye
        facing = things.facing(own)
        facing *= np.sign((facing * eye[2]).sum(1))[:, None]
        out, hits = np.zeros((2, 4)), np.zeros(4)
        for k, (d, first, name) in enumerate(lights):
            q = place @ frame(d).T / cell + [n / 2, n / 2, 0]
            i, j = q[:, 0].astype(int).clip(0, n - 1), q[:, 1].astype(int).clip(0, n - 1)
            falls = ((name[j, i] == own) | (first[j, i] < q[:, 2] + 1.5)) * (facing @ d)
            level = unit(d[[0, 2]]) @ unit(np.array([side[0], side[2]], float))
            where = 3 if k >= len(sun) else 0 if level > 0.5 else 2 if level < -0.5 else 1
            out[:, where] += np.maximum(falls, 0).mean(), np.maximum(-falls, 0).mean()
            hits[where] += 1
        rows.append(np.r_[area, area * (out / np.maximum(hits, 1)).reshape(-1)])
    return np.array(rows)


def marks(truth, got, own):
    """What a mesh's material has to send back and let through of a full tree's; and how near that comes."""
    weight = np.array([1, 1, 1, SKY])
    back, on = lambda t: t[:, 1:5].sum(0), lambda t: t[:, 5:9].sum(0)
    less = (float((weight * back(truth)).sum() / (weight * back(got)).sum()), float((weight * on(truth)).sum() / max((weight * on(got)).sum(), 1e-9))) if own else (1.0, 1.0)
    cover, each = got[:, 0].sum() / truth[:, 0].sum(), got[:, 0] / truth[:, 0]
    light = (less[0] * back(got) + less[1] * THROUGH * on(got)) / (back(truth) + THROUGH * on(truth)) / cover
    return less, f"covers {cover:.2f} (by side {each.min():.2f} to {each.max():.2f}), light behind, beside, in front, sky {light[0]:.2f} {light[1]:.2f} {light[2]:.2f} {light[3]:.2f}" + (f"; sends back {less[0]:.2f}, lets through {less[1]:.2f}" if own else "")
