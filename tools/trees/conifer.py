"""Grows a conifer from the numbers of its life: a trunk with a ring of boughs for every year, dressed with a species' own branches.
How long and how steep its boughs are at each depth under the top is the species'; how much light came from the side, what the wind
bent and what broke off is each tree's own. +y is up, metres.

A tree is made of pieces that move as one: each bough, and the trunk in lengths. A piece knows where it is held."""
import math
from dataclasses import dataclass, field
import numpy as np
from wood import unit


def step(a, b, x):
    t = np.clip((np.asarray(x, float) - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


@dataclass
class Life:
    name: str
    height: float
    crown: float            # its width, m
    trunk: float            # half its thickness at breast height, m
    seed: int = 1
    green: float = 1.0      # so much of its height has living boughs: 1 alone in the light, half in a closed wood
    dense: float = 1.0      # boughs and sprays, times the usual
    lean: float = 0.0       # degrees at the top
    bent: float = 0.0       # and so much more bent than straight, 0 to 1
    lee: float = 0.0        # 0 to 1: boughs only on one side, away from the wind
    tops: int = 1
    broken: float = 0.0     # so much of its height has broken off
    skirt: float = 0.0      # boughs close over the ground as long as so many times the crown: under the snow the wind doesn't get them
    dead: float = 0.0       # 0 lives; 1 lost its needles; 2 lost its twigs and half its boughs too


@dataclass
class Piece:
    at: np.ndarray          # where it is held
    along: np.ndarray       # and which way it goes from there
    length: float
    trunk: bool = False
    parts: list = field(default_factory=list)  # (branch, matrix 3 x 4)
    wood: list = field(default_factory=list)   # Tubes


class Tube:
    """Wood along a line, to be made as fine as it is needed. Broken wood ends in splinters."""

    def __init__(s, line, radius, upto, broken=False, tile=0, seed=0, torn=False):
        s.line, s.radius, s.upto, s.broken, s.tile, s.seed, s.torn = line, radius, upto, broken, tile, seed, torn  # `torn`: broken at its foot too
        s.girth = 2 * math.pi * float(radius(np.array([0.3 * upto]))[0])

    def mesh(s, sides, every):
        """Places, normals, round 0 to 1, along m, triangles."""
        n = max(int(s.upto / every), 3) + 1
        x = np.linspace(0, s.upto, n)
        r = s.radius(x)
        g = np.random.default_rng(s.seed)
        if sides > 6:  # close to the eye wood is never quite round, nor evenly thick
            r = r * (1 + 0.05 * np.interp(x, np.linspace(0, s.upto, max(int(s.upto / 0.07), 2)), g.normal(0, 1, max(int(s.upto / 0.07), 2))))
        end = r[-1]
        far = np.array([0.6, 1.5, 2.6]) * end * (1.4 if s.broken else 0.7)
        x, r = np.r_[0.0, x, s.upto + far], np.r_[0.0, r, end * np.array([0.86, 0.5, 0.0])]  # closed at both ends: the first shows where a bough hangs steeply
        if s.torn:
            a = r[1]
            x, r = np.r_[np.array([-0.5, -0.85, -0.45]) * a, x[1:]], np.r_[0.0, 0.45 * a, 0.84 * a, r[1:]]
        ph = np.linspace(-math.pi, math.pi, sides + 1)
        p, t, up, right = s.line.at(np.clip(x, 0, s.line.length - 1e-4))
        p = p + t * (np.maximum(x - (s.line.length - 1e-4), 0) + np.minimum(x, 0))[:, None]
        d = np.cos(ph)[None, :, None] * up[:, None] + np.sin(ph)[None, :, None] * right[:, None]
        out = d * r[:, None, None]
        if s.broken:  # some fibres held longer than others
            jag = g.normal(0, 0.9 * end, sides + 1)
            jag[-1] = jag[0]
            out[-3:-1] += t[-3:-1, None] * jag[None, :, None] * np.array([0.6, 1.0])[:, None, None]
        if s.torn:
            jag = g.normal(0, 0.55 * r[3], sides + 1)
            jag[-1] = jag[0]
            out[1:3] += t[1:3, None] * jag[None, :, None] * np.array([1.0, 0.7])[:, None, None]
        P = p[:, None] + out
        a = np.arange(len(x) - 1)[:, None] * (sides + 1) + np.arange(sides)[None]
        b = a + sides + 1
        shape = P.shape[:2]
        return P, np.broadcast_to(d, P.shape), np.broadcast_to((ph + math.pi) / (2 * math.pi), shape), np.broadcast_to(x[:, None], shape), np.stack([a, b, b + 1, a, b + 1, a + 1], -1).reshape(-1, 3)


class Line:
    def __init__(s, p):
        s.p = np.asarray(p, float)
        s.s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(s.p, axis=0), axis=1))]
        s.length = s.s[-1]
        s.t = unit(np.gradient(s.p, np.maximum.accumulate(s.s + np.arange(len(s.s)) * 1e-9), axis=0))

    def at(s, x):
        g = lambda a: np.stack([np.interp(x, s.s, a[:, k]) for k in range(3)], -1)
        t = unit(g(s.t))
        r = unit(np.cross([0, 1.0, 0], t) + 1e-9)
        return g(s.p), t, np.cross(t, r), r


class Tree:
    """`branches`: the species' own, as (length m, alive) in the order of its meshes; sorted by length among the living."""

    # Under the top, as shares of the height: half the crown's width, what boughs rise at the trunk and at their tips (degrees).
    DEPTH = [0, 0.03, 0.10, 0.25, 0.45, 0.60, 0.75, 0.90, 1.0]
    WIDE = [0.02, 0.07, 0.14, 0.24, 0.36, 0.51, 0.73, 0.95, 1.0]

    def __init__(s, life, branches):
        s.life, s.g = life, np.random.default_rng(life.seed)
        s.living = [(l, k) for k, (l, alive) in enumerate(branches) if alive]
        s.bare = [(l, k) for k, (l, alive) in enumerate(branches) if not alive]
        s.sizes = sorted({round(math.log(l) * 6) for l, _ in s.living})
        s.pieces = []
        s.grow()

    def axis(s, y):
        y = np.asarray(y, float)
        f, L = np.maximum(y / s.life.height, 0), s.life
        over = math.tan(math.radians(L.lean)) * L.height * ((1 - L.bent) * f + L.bent * f**2.2)
        wave = 0.006 * L.height * np.sin(f * 5 + s.phase) * f * (1 + 2 * L.bent)
        return np.stack([s.to[0] * over + s.to[1] * wave, y - 0.5 * over * over / max(L.height, 1) * f, s.to[1] * over - s.to[0] * wave], -1)

    def radius(s, y):
        L = s.life
        return L.trunk * np.clip((L.height - y) / max(L.height - 1.3, 0.3), 0, 1.25) ** 0.92 + 0.002 + 0.0002 * L.height + 0.45 * L.trunk * np.exp(-np.maximum(y, 0) / (0.16 + 0.4 * L.trunk))

    # ---- what a piece carries ----

    def set(s, piece, branch, at, along, length, roll):
        l, k = branch
        z = unit(np.asarray(along, float))
        x = np.cross([0, 1.0, 0], z)
        x = unit(x if np.linalg.norm(x) > 0.05 else np.array([1.0, 0, 0]))
        y, a = np.cross(z, x), s.g.normal(0, roll)
        x, y = x * math.cos(a) + y * math.sin(a), y * math.cos(a) - x * math.sin(a)
        piece.parts.append((k, np.c_[np.stack([x, y, z], 1) * (length / l), at]))

    def spray(s, piece, at, along, length):
        if s.life.dead:
            return s.twig(piece, at, along, length)
        near = sorted(s.living, key=lambda b: abs(math.log(length / b[0])))[:3]
        b = near[s.g.integers(len(near))]
        s.set(piece, b, at, along, float(np.clip(length, b[0] * 0.78, b[0] * 1.25)), 0.45)

    def twig(s, piece, at, along, length):
        near = sorted(s.bare, key=lambda b: abs(math.log(length / b[0])))[:3]
        b = near[s.g.integers(len(near))]
        s.set(piece, b, at, along, float(np.clip(length, b[0] * 0.55, b[0] * 1.2)), 0.7)

    def tube(s, piece, line, radius, upto, broken=False):
        piece.wood.append(Tube(line, radius, upto, broken, int(s.g.integers(3)), int(s.g.integers(1 << 30))))

    # ---- boughs ----

    def bough(s, piece, start, turn, rise, tip, length, light, order=0, alive=True):
        """From the trunk outward, bent by its own weight, its end lifted to the light."""
        g = s.g
        n = max(int(length / 0.03), 6)
        t = np.linspace(0, 1, n)
        up = np.radians(rise + (tip - rise) * step(0.35, 1.0, t) - (7 * length if order == 0 else 4) * np.sin(np.pi * np.minimum(t * 1.35, 1)) ** 2)
        way = turn + g.normal(0, 0.10) * np.sin(t * 2.5) + np.cumsum(g.normal(0, 0.012, n))
        d = np.stack([np.cos(up) * np.sin(way), np.sin(up), np.cos(up) * np.cos(way)], -1)
        p = np.array(start) + np.r_[[[0, 0, 0]], np.cumsum(0.5 * (d[1:] + d[:-1]) * (length / (n - 1)), 0)]
        p[:, 1] = np.maximum(p[:, 1], 0.08 + 0.08 * t)
        bare = not alive or s.life.dead
        if bare:  # what no longer grows stands as each year left it: from bud to bud, never quite straight
            nodes = np.r_[0, np.cumsum(g.uniform(0.07, 0.15, 64))]
            nodes = nodes[nodes < length]
            kink = np.stack([np.interp(t * length, nodes, np.cumsum(g.normal(0, 0.0075, len(nodes))) * s_) for s_ in (1.0, 0.7, 1.0)], -1)
            p = p + kink - kink[0]
        line = Line(p)
        length = line.length
        foot = 0.0032 + 0.0078 * length**1.05
        collar = lambda x: 1 + 0.45 * np.exp(-x / 0.03)  # where the trunk has grown around its foot
        thick = lambda x: (0.0028 + (foot - 0.0028) * np.maximum(1 - x / length, 0) ** 0.9) * collar(x)
        if bare:
            # It runs out as thin as a twig, unless it broke. Those that died in the shade were thin already.
            slim = 0.72 if not s.life.dead else 1.0
            chance = 0.22 if not alive else 0.18 if s.life.dead < 2 else 0.80
            broken = g.random() < chance
            left = length * (g.uniform(0.15, 0.55) if s.life.dead >= 2 else g.uniform(0.3, 0.8)) if broken else length * 0.97
            knots = nodes[1:]
            swell = lambda x: 1 + 0.16 * np.exp(-((np.asarray(x)[..., None] - knots) / 0.008) ** 2).sum(-1)
            wood = lambda x: (0.0013 + (slim * foot - 0.0013) * np.maximum(1 - x / length, 0) ** 0.72) * collar(x) * swell(x)
            s.tube(piece, line, wood, left, broken)
            keeps = 0.62 if not alive else 0.80 if s.life.dead < 2 else 0.38
            for x in knots[(knots > 0.10) & (knots < left - 0.01)]:
                for q in (1, -1):
                    if g.random() < keeps:
                        P, T, U, R = line.at(np.array([x]))
                        l = min(0.10 + 0.55 * (length - x), 0.62) * math.exp(g.normal(0, 0.35))
                        s.twig(piece, P[0], unit(T[0] * 0.75 + R[0] * q * g.uniform(0.5, 0.95) + U[0] * g.normal(-0.12, 0.25)), l)
            if not broken:  # its own end is a twig's
                P, T, _, _ = line.at(np.array([length * 0.93]))
                s.twig(piece, P[0], T[0], max(0.16 * length, 0.10))
            return
        if length < 0.62:
            s.spray(piece, p[0], p[-1] - p[0], length)
            return
        end = 0.56 * min(1, 0.75 + 0.25 * light)
        P, _, _, _ = line.at(np.array([length - end]))
        s.spray(piece, P[0], line.at(np.array([length - end * 0.4]))[1][0], end)
        s.tube(piece, line, thick, length - end + 0.02)
        x, side = length - end - 0.02, g.choice([-1, 1])
        while x > 0.10:
            deep = length - x
            keep = math.exp(-max(0, deep - (0.95 + 0.55 * light)) / 0.35)  # inside, in the shade, twigs die
            for q in (side, -side):
                l = min((0.36 * deep + 0.07) * math.exp(g.normal(0, 0.22)), 0.95 if order == 0 else 0.5)
                P, T, _, R = line.at(np.array([x + g.normal(0, 0.015)]))
                a = math.radians(g.normal(50, 8))
                v = unit(T[0] * math.cos(a) + R[0] * q * math.sin(a) + np.array([0, 1.0, 0]) * g.normal(0.08, 0.20))
                if g.random() < keep * 0.93:
                    if l > 0.70 and order == 0:
                        r = math.degrees(math.asin(np.clip(v[1], -1, 1)))
                        s.bough(piece, P[0], math.atan2(v[0], v[2]), r, r + 14, l, light, 1)
                    else:
                        s.spray(piece, P[0], v, l)
                elif g.random() < 0.45:
                    s.twig(piece, P[0], v, 0.16 + 0.14 * g.random())
            if g.random() < 0.20 * keep:
                P, T, _, R = line.at(np.array([x]))
                s.spray(piece, P[0], unit(T[0] * 0.8 + np.array([0, 0.35, 0]) + R[0] * g.normal(0, 0.4)), 0.13 + 0.10 * g.random())
            x -= g.uniform(0.15, 0.24) * (1 + 0.15 * order) / s.life.dense

    # ---- the whole ----

    def grow(s):
        g, L = s.g, s.life
        H = L.height
        turn = g.uniform(0, 2 * math.pi)
        s.phase, s.to = g.uniform(0, 6.28), np.array([math.sin(turn), math.cos(turn)])  # it leans, and has its lee, that way
        s.top = H * (1 - L.broken)
        lengths = max(int(round(H / 1.6)), 2)
        s.edges = np.linspace(0, s.top, lengths + 1)
        trunk = [Piece(s.axis(a), unit(s.axis(b) - s.axis(a)), float(b - a), True) for a, b in zip(s.edges, s.edges[1:])]
        s.pieces = trunk
        in_trunk = lambda y: trunk[min(int(y / s.top * lengths), lengths - 1)]
        s.crown(H, in_trunk, lambda y: s.axis(y), s.radius, 1.0)
        for k in range(1, L.tops):  # a second leader, from where the first was once lost
            foot = H * (g.uniform(0.08, 0.35) if L.skirt else g.uniform(0.50, 0.68))  # where snow presses it down, from right over the ground
            tall = H * g.uniform(0.70, 0.97) - foot
            away = np.array([math.sin(turn + 2.4 * k), 0, math.cos(turn + 2.4 * k)])
            base = s.axis(foot)
            curve = lambda y, base=base, foot=foot, away=away, tall=tall: base + away * (0.30 if L.skirt else 0.20) * tall * np.sqrt(np.clip((np.asarray(y, float)[..., None] - foot) / tall, 0, 1)) + np.array([0, 1.0, 0]) * (np.asarray(y, float)[..., None] - foot)
            piece = Piece(base, np.array([0, 1.0, 0]), tall)
            s.pieces.append(piece)
            thick = lambda y, foot=foot, tall=tall: 0.55 * s.radius(foot) * np.clip((foot + tall - y) / tall, 0, 1) ** 0.9 + 0.003
            s.tube(piece, Line(curve(np.linspace(foot, foot + tall, 24))), lambda x, foot=foot: thick(foot + x), tall * 0.97)
            s.crown(foot + tall, lambda y, piece=piece: piece, lambda y, curve=curve: curve(np.asarray(y, float)).reshape(3), thick, 0.62, foot + 0.1 * tall, piece)

    def crown(s, H, holder, axis, radius, wide, down_to=0.30, one=None):
        """The boughs under a top at height H. `one`: they all belong to this piece."""
        g, L = s.g, s.life
        big = np.clip(L.height / 12, 0.55, 1.5)
        rings, y = [], H
        while y > down_to:
            rings.append(y)
            y -= np.interp((H - y) / big, [0, 1, 4, 9, 12], [0.17, 0.20, 0.22, 0.19, 0.13]) * big * g.normal(1, 0.13) / L.dense
        uneven = g.normal(0, 1, (9, 7))
        lee, sunny = math.atan2(s.to[0], s.to[1]), g.uniform(0, 6.28)
        floor = L.height * (1 - L.green)
        for y in rings[1:]:
            if y > s.top - 0.05:
                continue
            depth = (H - y) / L.height
            alive = y > floor * math.exp(g.normal(0, 0.10))
            half = 0.5 * L.crown * wide * np.interp(depth / max(L.green, 0.3), s.DEPTH, s.WIDE)
            if L.skirt and y < 0.7:
                half = max(half, 0.5 * L.crown * L.skirt)
            n = int(g.integers(4, 6))
            first = g.uniform(0, 6.28)
            light = float(np.interp(depth / max(L.green, 0.3), [0, 0.3, 1], [1, 1, 0.75]))
            for k in range(n + int(g.poisson(1.3))):
                main = k < n
                turn = first + k * 2 * math.pi / n + g.normal(0, 0.16) if main else g.uniform(0, 6.28)
                at = y if main else y + g.uniform(-0.11, 0.11)
                l = half * math.exp(g.normal(0, 0.22)) * (1 + 0.13 * math.cos(turn - sunny) + 0.11 * np.interp(depth * 8, np.arange(9), uneven[:, int(turn / 6.2832 * 7) % 7])) * (1 if main else g.uniform(0.4, 0.8))
                if L.lee and (y > 0.7 or not L.skirt):
                    l *= 1 - L.lee * 0.5 * (1 - math.cos(turn - lee)) ** 0.7
                if g.random() < 0.06 + 0.05 * (depth > 0.5) or l < 0.05:
                    continue
                if not alive:  # died in the shade of the wood: most have fallen, the lowest first
                    if g.random() > 0.12 + 0.55 * (y / max(floor, 0.1)) ** 1.5:
                        continue
                elif L.dead >= 2 and g.random() < 0.45:
                    continue
                rise = np.interp(depth, [0, 0.06, 0.2, 0.45, 0.75, 1], [50, 30, 6, -8, -18, -14]) + g.normal(0, 6)
                tip = np.interp(depth, [0, 0.1, 0.4, 0.7, 1], [52, 46, 40, 30, 22]) + g.normal(0, 6)
                out = np.array([math.sin(turn), 0, math.cos(turn)])
                p = axis(min(max(at, 0.05), s.top)) + radius(at) * 0.6 * out
                if one is not None or l < 0.34:
                    piece = one or holder(at)
                else:
                    piece = Piece(p, out, float(l))
                    s.pieces.append(piece)
                s.bough(piece, p, turn, rise, tip, max(l, 0.10), light, 0, alive)
            for _ in range(int(g.poisson(2.2)) if alive and L.dead < 2 else 0):  # weak twigs between the rings, close to the trunk
                turn, at, e = g.uniform(0, 6.28), min(y + g.uniform(0, 0.18), s.top - 0.03), math.radians(g.normal(25, 15))
                s.spray(one or holder(at), axis(at) + radius(at) * 0.7 * np.array([math.sin(turn), 0, math.cos(turn)]), np.array([math.sin(turn) * math.cos(e), math.sin(e), math.cos(turn) * math.cos(e)]), g.uniform(0.12, 0.34) * min(1, (H - y) / 2 + 0.3))
        if H <= s.top + 0.01:
            s.spray(one or holder(H - 0.2), axis(H - 0.17), np.array([0.02, 1, 0.03]), 0.21)
