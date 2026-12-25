"""A conifer's own branches, needle by needle: the few that all its shapes share. Grown year by year: every living tip makes a shoot and
sets side buds near its end; those grow out the year after, weaker the further they are from the main line; twigs in the shade of
others stop. Wood thickens with all that hangs on it. A branch runs along +z from its foot; +y is up. Lengths in metres.

Where its numbers come from: needles 16.4 mm long, 1.0 x 1.26 mm thick in the sun, 0.6 x 1.15 in the shade (Hovi and others 2022); how
they stand, how many: the species' own (`needle` in its .json).
"""
import math
from dataclasses import dataclass, field
import numpy as np
from pictures import NEEDLES, ROWS, STRIPS, step, unit

GOLDEN = math.radians(137.508)


class Mesh:
    def __init__(s):
        s.p, s.n, s.u, s.i, s.count = [], [], [], [], 0

    def add(s, p, n, u, i):
        s.p.append(p.reshape(-1, 3)), s.n.append(np.broadcast_to(n, p.shape).reshape(-1, 3)), s.u.append(u.reshape(-1, 2)), s.i.append(i.reshape(-1, 3) + s.count)
        s.count += p.size // 3

    def loose(s):
        """Corners of every triangle: places, normals, places in the picture."""
        i = np.concatenate(s.i)
        return tuple(np.concatenate(v)[i].astype(np.float32) for v in (s.p, s.n, s.u))


class Line:
    """A twig's middle line: how far on (m) -> place, along, up, right."""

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


@dataclass
class Twig:
    order: int
    tired: int = 0                              # so many years ago it stopped
    ends: list = field(default_factory=lambda: [0.0])  # how far each year's shoot reached
    ages: list = field(default_factory=list)
    kids: list = field(default_factory=list)    # (how far on, which)
    line: Line = None
    x: np.ndarray = None                        # its thickness: half of it at x
    r: np.ndarray = None


def grow(rng, years, shoot, heading=(0, 0, 1), start=(0, 0, 0), order=0, limit=3, skip=0.24, bushy=0.34, crooked=1.0, out=None):
    """All twigs of a branch. `shoot`: m a year; `skip`: the share of buds that never open; `bushy`: of those that look up or down and not
    to the sides; `crooked`: how much its way wavers."""
    out = [] if out is None else out
    me = Twig(order)
    out.append(me)
    d, p, pts, length = unit(np.array(heading, float)), np.array(start, float), [np.array(start, float)], 0.0
    line, sway = d.copy(), rng.normal(0, 0.05, 2) * crooked
    span = min(years, (99, 6, 3, 1)[order])
    me.tired = years - span
    for y in range(span):
        long_ = max(shoot * 0.96**y * (1 - 0.10 * order * y / max(span, 1)) * rng.normal(1, 0.14), 0.012)
        n = max(int(long_ / 0.005), 3)
        side = unit(np.cross([0, 1.0, 0], d))
        turn = rng.normal(0, 0.045 + 0.02 * order, 2) * crooked
        for k in range(n):
            u = (y + k / n) / max(years, 1)
            fall = -(0.020 + 0.006 * order) * (1 - 1.5 * u) if order else -0.030 * (1 - 2.1 * u)  # sags first, its end lifts again
            d = unit(d + (side * (turn[0] + sway[0]) + np.array([0, 1.0, 0]) * (turn[1] * 0.6 + fall * 2.2) + (line - d) * 0.10) / n)
            p = p + d * (long_ / n)
            pts.append(p.copy())
        if crooked > 1:  # each year from another bud
            d = unit(d + rng.normal(0, 0.10 * (crooked - 1), 3))
        length += long_
        me.ends.append(length), me.ages.append(years - 1 - y)
        if y == span - 1 or order >= limit:
            continue
        left = years - 1 - y
        buds = [(1 - rng.uniform(0.01, 0.06), 1, 1.0), (1 - rng.uniform(0.02, 0.09), -1, 1.0)]  # a pair close to the shoot's end
        if rng.random() < 0.35:
            buds.append((1 - rng.uniform(0.04, 0.12), rng.choice([-1, 1]), 0.62))
        for _ in range(rng.poisson(1.0 if order == 0 else 0.25)):  # one or two small ones along it
            buds.append((rng.uniform(0.35, 0.85), rng.choice([-1, 1]), rng.uniform(0.38, 0.62)))
        for at, to, strong in buds:
            if rng.random() < 0.10 + 0.10 * order + skip:
                continue
            q = len(pts) - 1 - int((1 - at) * n)
            dd = unit(pts[q] - pts[q - 1])
            s_ = unit(np.cross([0, 1.0, 0], dd))
            a, lift = math.radians(rng.normal(54 - 5 * order, 6)), rng.normal(-0.06 if order == 0 else -0.10, 0.13)
            about = rng.normal(0, 0.15) if rng.random() > bushy else rng.uniform(0.5, 1.45) * (1 if rng.random() < 0.72 else -0.6)
            up = np.cross(dd, s_)
            up = up if up[1] > 0 else -up
            h = unit(dd * math.cos(a) + (s_ * to * math.cos(about) + up * math.sin(about)) * math.sin(a) + np.array([0, 1.0, 0]) * lift)
            me.kids.append((length - long_ * (1 - at), len(out)))
            grow(rng, left, shoot * (0.54 if order == 0 else 0.56) * strong * rng.normal(1, 0.10), h, pts[q], order + 1, limit, skip, bushy, crooked, out)
    me.line = Line(pts)
    return out


def thicken(twigs, tip=0.00092):
    """A twig is as thick as what grows on it needs, never thinner towards its foot."""
    for t in reversed(twigs):
        t.x = np.linspace(0, t.line.length, max(int(t.line.length / 0.006), 4))
        a = np.full(len(t.x), tip**3)
        for e in t.ends[:-1]:
            a += np.where(t.x < e + 1e-6, 0.00052**3, 0)
        for at, kid in t.kids:
            a += np.where(t.x < at, twigs[kid].r[0] ** 3, 0)
        t.r = a ** (1 / 3)


def tube(mesh, t, strip, upto=None, point=False):
    """Its wood. The picture lies on it as large one way as the other."""
    upto = t.line.length if upto is None else upto
    x = np.linspace(0, upto, max(int(upto / 0.008), 4))
    r = np.interp(x, t.x, t.r)
    if point:  # broken off long ago: it runs out
        r = r * np.interp(upto - x, [0, 0.35 * upto], [0.25, 1])
    sides = 5 if r[0] < 0.0016 else 7 if r[0] < 0.004 else 9
    ph = np.linspace(-math.pi, math.pi, sides + 1)
    p, _, up, right = t.line.at(x)
    swell = 1 + sum((0.22 * np.exp(-(((x - e) / 0.0022) ** 2)) for e in t.ends[1:-1]), np.zeros(len(x)))  # a ring of scars where each year ended
    d = np.cos(ph)[None, :, None] * up[:, None] + np.sin(ph)[None, :, None] * right[:, None]
    around = 2 * math.pi * float(np.interp(0.3 * upto, x, r))
    v0, high = STRIPS[strip]
    uv = np.stack([np.broadcast_to((x / (4 * around))[:, None], d.shape[:2]), np.broadcast_to(v0 + high * (0.03 + 0.94 * (ph + math.pi) / (2 * math.pi)), d.shape[:2])], -1)
    a = np.arange(len(x) - 1)[:, None] * (sides + 1) + np.arange(sides)[None]
    b = a + sides + 1
    mesh.add(p[:, None] + d * (r * swell)[:, None, None], d, uv, np.stack([a, b, b + 1, a, b + 1, a + 1], -1))


def needles(mesh, rng, t, a, b, kind, sun, old, rows):
    """All needles of one year's shoot, from a to b along the twig. `sun`: 1 grown in full light; `old`: the share that has fallen."""
    long0 = kind["needle"] * (0.80 + 0.20 * min(1, (b - a) / 0.06))
    n = int((b - a) * 100 * kind["each_cm"])
    if n < 1:
        return
    k = np.arange(n)
    f = 0.035 + 0.955 * (k + 0.5) / n
    s = a + (b - a) * f + rng.normal(0, 0.00035, n)
    around = (rng.uniform(0, 6.28) + k * GOLDEN + rng.normal(0, 0.16, n) + math.pi) % (2 * math.pi) - math.pi  # 0: up
    keep = rng.random(n) >= np.maximum(old * step(1.15, 0.2, f), 0.025)
    s, f, around = s[keep], f[keep], around[keep]
    n = len(s)
    if n == 0:
        return
    far, side, turn = np.abs(around), np.sign(around), math.radians(68)  # those from below grow out to the sides
    low = np.where(far < turn, far, turn + (far - turn) * kind["below"])
    low = low * sun + (math.radians(62) + (far / math.pi) * math.radians(34)) * (1 - sun)  # in the shade all lie flat
    to = side * low + rng.normal(0, 0.15, n)
    lie = kind["off"]  # degrees off the twig: upper ones, those at the sides, those below
    off = np.radians(np.interp(np.degrees(low), [0, 25, 90, 150], [lie[0], lie[0] + 5, lie[1], lie[2]])) + rng.normal(0, 0.065, n)
    off = off * (1 - 0.38 * step(0.84, 1.0, f)) + 0.16 * step(0.14, 0, f)
    long_ = long0 * np.clip(1 + rng.normal(0, 0.085, n), 0.7, 1.25) * (1 - 0.30 * step(0.16, 0, f)) * (1 - 0.30 * step(0.88, 1, f)) * (1 - 0.10 * np.cos(low) * sun)
    torn = rng.random(n) < 0.02
    long_[torn] *= rng.uniform(0.35, 0.8, torn.sum())
    p0, T, U, R = t.line.at(s)
    from_ = np.cos(around)[:, None] * U + np.sin(around)[:, None] * R
    out = unit(np.cos(to)[:, None] * U + np.sin(to)[:, None] * R)
    x = np.array([0, 0.45, 0.86, 1.0])  # full until close to the point
    thick = np.array([0.62, 1.0, 0.86, 0.05])
    m = len(x)
    curl, up = np.radians(rng.normal(kind["curl"], 4.5, n)), np.radians(rng.normal(kind["up"], 4, n)) * sun
    sway = np.radians(rng.normal(0, 4.5, n))
    P, D = np.zeros((n, m, 3)), np.zeros((n, m, 3))
    prev = p0 + from_ * np.interp(s, t.x, t.r)[:, None]
    world = np.array([0, 1.0, 0])
    for j in range(m):
        angle = off + np.radians(12) * (1 - step(0, 0.18, x[j])) - curl * x[j] ** 1.5
        away = unit(from_ * (1 - step(0, 0.22, x[j])) * 0.55 + out * (0.45 + 0.55 * step(0, 0.22, x[j])))
        d = unit(np.cos(angle)[:, None] * T + np.sin(angle)[:, None] * away + world * (np.sin(up) * x[j] ** 1.3)[:, None] + np.cross(T, out) * (np.sin(sway) * x[j] ** 1.2)[:, None])
        if j:
            prev = prev + 0.5 * (d + D[:, j - 1]) * ((x[j] - x[j - 1]) * long_)[:, None]
        P[:, j], D[:, j] = prev, d
    # Four faces, each lit as the flat thing it is; a hint of roundness at their edges.
    w1 = kind["thin"] * (0.0006 + 0.0003 * sun) * (1 + rng.normal(0, 0.06, n)) * 0.5
    w2 = kind["thin"] * (0.00115 + 0.00011 * sun) * (1 + rng.normal(0, 0.05, n)) * 0.5
    wide = unit(np.cross(D, out[:, None] * 0.35 + world * 0.65))
    top = np.cross(wide, D)
    roll = rng.normal(0, 0.22, n)[:, None, None]
    e1, e2 = wide * np.cos(roll) + top * np.sin(roll), top * np.cos(roll) - wide * np.sin(roll)
    c = np.arange(8)
    corner = np.repeat(np.arange(4), 2) * math.pi / 2
    face = corner + np.where(c % 2, 1, -1) * math.pi / 4
    V = P[:, :, None] + e1[:, :, None] * (w1[:, None, None] * thick[None, :, None] * np.cos(corner))[..., None] + e2[:, :, None] * (w2[:, None, None] * thick[None, :, None] * np.sin(corner))[..., None]
    flat = unit(np.stack([np.cos(face) / w1.mean(), np.sin(face) / w2.mean()], -1))
    nn = unit(0.90 * flat + 0.10 * np.stack([np.cos(corner), np.sin(corner)], -1))
    N = e1[:, :, None] * nn[None, None, :, 0:1] + e2[:, :, None] * nn[None, None, :, 1:2]
    row = rng.integers(rows[0], rows[1], n)
    turned = (c + 7) // 2 % 4 + (c + 1) % 2 * 0  # the face that begins at this corner; its end lies on the next
    v = (row[:, None, None] + 0.02 + 0.96 * np.where(c % 2, c // 2, (c + 6) // 2 % 4 + 1) / 4) / ROWS * NEEDLES
    uv = np.stack([np.broadcast_to(x[None, :, None], V.shape[:3]), np.broadcast_to(v, V.shape[:3])], -1)
    ring = np.arange(1, 8, 2)
    nxt = (ring + 1) % 8
    I = []
    for j in range(m - 1):
        A, B = j * 8, (j + 1) * 8
        I.append(np.stack([A + ring, B + nxt, A + nxt], -1).reshape(-1))  # wound as they face
        if j < m - 2:  # the point is one corner
            I.append(np.stack([A + ring, B + ring, B + nxt], -1).reshape(-1))
    I = np.concatenate(I)[None] + (np.arange(n) * m * 8)[:, None]
    mesh.add(V, N, uv, I)


def bud(mesh, foot, along, length, radius):
    """A resting bud."""
    along = unit(along)
    r_ = unit(np.cross(along, [0.3, 0.9, 0.2]))
    u_ = np.cross(along, r_)
    x, ph = np.array([0, 0.18, 0.42, 0.68, 0.88, 1.0]), np.linspace(0, 2 * math.pi, 7)
    shape = radius * np.array([0.6, 0.95, 1.0, 0.72, 0.36, 0.0])
    d = np.cos(ph)[None, :, None] * r_ + np.sin(ph)[None, :, None] * u_
    V = np.asarray(foot) + along * (x * length)[:, None, None] + d * shape[:, None, None]
    N = unit(d + along * (x - 0.35)[:, None, None])
    v0, high = STRIPS["bud"]
    uv = np.stack([np.broadcast_to(0.08 + 0.84 * x[:, None], d.shape[:1][0:0] + (6, 7)), np.broadcast_to(v0 + high * (0.03 + 0.94 * ph / (2 * math.pi)), (6, 7))], -1)
    a = np.arange(5)[:, None] * 7 + np.arange(6)[None]
    b = a + 7
    mesh.add(V, N, uv, np.stack([a, a + 1, b + 1, a, b + 1, b], -1))


def living(rng, years, shoot, kind, hold=6):
    """One branch with all that is on it; its length. `hold`: years a needle stays."""
    twigs = grow(rng, years, shoot)
    thicken(twigs)
    mesh = Mesh()
    for t in twigs:
        tube(mesh, t, "twig" if t.r[0] > 0.0021 else "young")
        shade = max(0.0, 1 - 0.22 * t.order)
        for a, b, age in zip(t.ends[:-1], t.ends[1:], t.ages):
            if age <= hold + 2:
                gone = float(np.clip((age - hold + 2.5) / 4.5, 0, 1)) ** 1.3
                needles(mesh, rng, t, a, b, kind, 0.45 + 0.55 * shade, gone, (0, 4) if age == 0 else (12, 16) if age >= hold - 2 else (4, 12))
        if t.tired < 2:
            p, along, _, _ = t.line.at(np.array([t.line.length]))
            size = 0.85 if t.order else 1.0
            bud(mesh, p[0] - along[0] * 0.0005, along[0], 0.0052 * size, 0.00155 * size)
    return mesh, twigs[0].line.length


def dead(rng, years, shoot, lost=0.35):
    """What is left of one: bare wood, its finest twigs gone, some broken off half way."""
    twigs = grow(rng, years, shoot, limit=3, skip=0.10, bushy=0.25, crooked=2.2)
    thicken(twigs, 0.00075)
    mesh, gone = Mesh(), set()
    for k, t in enumerate(twigs):
        if k in gone or (t.order and rng.random() < lost * (0.4 + 0.45 * t.order)):
            gone.add(k)
            gone.update(kid for _, kid in t.kids)
            continue
        broken = t.order > 0 and rng.random() < 0.35
        left = t.line.length * (rng.uniform(0.35, 0.85) if broken else 1.0)
        gone.update(kid for at, kid in t.kids if at > left)
        tube(mesh, t, "dead", left, True)
    return mesh, twigs[0].line.length


def library(kind, seed=21):
    """[(corners, normals, places in the picture), length, alive] of a species: see `branches` in its .json."""
    rng = np.random.default_rng(seed)
    out = []
    for years, shoot in kind["sizes"]:
        for _ in range(kind["each"]):
            mesh, length = living(rng, years, shoot, kind["needles"])
            out.append((mesh.loose(), length, True))
    for years, shoot in kind["dead"]:
        mesh, length = dead(rng, years, shoot)
        out.append((mesh.loose(), length, False))
    return out
