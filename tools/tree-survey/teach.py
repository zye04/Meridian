# /// script
# dependencies = ["numpy", "scipy"]
# ///
"""What a surveyed forest teaches about its species: teach.py CAUSES SURVEY.trees KIND=STREAM_LAYER... --squares 0 1 [--out life.json]

CAUSES: the land's causes, from `meridian-cook --tree-causes PLACE ASSETS CAUSES`. SURVEY: from tree-survey.py. KIND: what
the survey calls a species, and the layer it has in the place (its patches come from that number). --squares: which of the
survey's squares to learn from; the others are not looked at. Prints and writes the "life" of each species, as
content/trees/*.json has it (forest/species.h says what each number means): this file finds numbers, it decides nothing.

Bells are the best fit of one bell for each cause to how much of every 4 m each species' crowns cover, all species and
open ground competing (softmax regression; bells may only bend down). Patches are made as strong at each size as those that
the causes leave unexplained. The competition itself must match stand_map.cpp, the noise placed_noise.h.
"""
import argparse, json, struct
import numpy as np
from scipy import ndimage as nd
from scipy.optimize import minimize
from scipy.spatial import cKDTree
from scipy.special import ndtri

CLOSING = 4.0              # kClosing in stand_map.cpp
ALONE = 0.10               # kAlone there
SIZES = (16, 32, 64, 128)  # kPatches there, m: the grid of the noise, whose patches are about twice as wide
DEVIATION = 0.33           # of noise()
SEED = 9500
CLOSED = 99.8              # a stand can be as closed as the closest five hundredth of the land, over 20 m


def read_causes(path):
    data = open(path, "rb").read()
    assert data[:4] == b"MTCS"
    w, h, n, spacing = struct.unpack("<3If", data[4:20])
    names = ("height", "sun", "steepness", "water", "stream", "rubble", "rise")
    return spacing, dict(zip(names, np.frombuffer(data, "<f4", offset=20).reshape(n, h, w)))


def read_survey(path):
    data = open(path, "rb").read()
    _, trees, squares, _, text = struct.unpack("<5I", data[4:24])
    box = np.frombuffer(data, "<f4", squares * 4, 24).reshape(-1, 4)
    names = data[24 + 16 * squares : 24 + 16 * squares + text].split(b"\0")
    t = np.frombuffer(data, np.dtype([("x", "<f4"), ("z", "<f4"), ("h", "<u2"), ("w", "<u2"), ("k", "<u2"), ("s", "<u2")]), trees, 24 + 16 * squares + text)
    return box, [n.decode() for n in names], t


def mix(a, b, c):
    a, b, c = (np.asarray(v).astype(np.int64).astype(np.uint32) for v in (a, b, c))
    with np.errstate(over="ignore"):
        h = a * np.uint32(0x9E3779B1) ^ (b + np.uint32(0x7F4A7C15)) * np.uint32(0x85EBCA77) ^ (c + np.uint32(0x165667B1)) * np.uint32(0xC2B2AE3D)
        h ^= h >> 15
        h *= np.uint32(0x2C1B3C6D)
        h ^= h >> 12
        h *= np.uint32(0x297A2D39)
    return h ^ h >> 15


def noise(x, y, seed):
    i, j = np.floor(x), np.floor(y)
    x, y = x - i, y - j

    def corner(a, b):
        angle = 2 * np.pi * (mix(i + a, j + b, seed) & 255) / 256
        return np.cos(angle) * (x - a) + np.sin(angle) * (y - b)

    f = lambda t: t**3 * (t * (t * 6 - 15) + 10)
    u, v = f(x), f(y)
    top, low = corner(0, 0) * (1 - u) + corner(1, 0) * u, corner(0, 1) * (1 - u) + corner(1, 1) * u
    return 1.5 * (top * (1 - v) + low * v)


class Square:
    """One surveyed square on the causes' own grid."""

    def __init__(self, box, causes, spacing, trees, kinds):
        some = next(iter(causes.values()))
        west, north, east, south = box
        half = [0.5 * n for n in some.shape]
        i0, i1 = int(np.ceil(west / spacing + half[1])), int(np.floor(east / spacing + half[1]))
        j0, j1 = int(np.ceil(north / spacing + half[0])), int(np.floor(south / spacing + half[0]))
        self.x0, self.z0, self.spacing = (i0 - half[1]) * spacing, (j0 - half[0]) * spacing, spacing
        self.c = {n: v[j0:j1, i0:i1] for n, v in causes.items()}
        self.shape = (j1 - j0, i1 - i0)
        jj, ii = np.mgrid[0 : self.shape[0], 0 : self.shape[1]]
        self.x, self.z = self.x0 + (ii + 0.5) * spacing, self.z0 + (jj + 0.5) * spacing
        inside = (trees["x"] >= self.x0) & (trees["x"] < self.x0 + self.shape[1] * spacing) & (trees["z"] >= self.z0) & (trees["z"] < self.z0 + self.shape[0] * spacing)
        self.trees = [trees[inside & (trees["k"] == k) & (trees["h"] >= 300)] for k in kinds]
        cover = np.stack([self.crowns(t) for t in self.trees], -1)
        self.cover = cover / np.maximum(cover.sum(-1, keepdims=True), 1)

    def crowns(self, t):
        fine = np.zeros([int(n * self.spacing) for n in self.shape], bool)
        for x, z, r in zip(t["x"] - self.x0, t["z"] - self.z0, np.maximum(t["w"] / 200, 0.8)):
            a, b, c, d = int(max(z - r, 0)), int(min(z + r + 1, fine.shape[0])), int(max(x - r, 0)), int(min(x + r + 1, fine.shape[1]))
            yy, xx = np.mgrid[a:b, c:d]
            fine[a:b, c:d] |= (xx + 0.5 - x) ** 2 + (yy + 0.5 - z) ** 2 < r * r
        q = int(self.spacing)
        return fine.reshape(self.shape[0], q, self.shape[1], q).mean((1, 3))

    def at(self, cause, t):
        j, i = ((t["z"] - self.z0) / self.spacing).astype(int), ((t["x"] - self.x0) / self.spacing).astype(int)
        return self.c[cause][j.clip(0, self.shape[0] - 1), i.clip(0, self.shape[1] - 1)]


def bells(squares, causes):
    """Constant, and for each cause a slope and a bend (0 or less), of each species against open ground."""
    v = np.stack([np.concatenate([s.c[c].ravel() for s in squares]) for c in causes], 1).astype("f8")
    y = np.concatenate([s.cover.reshape(-1, s.cover.shape[-1]) for s in squares])
    y = np.c_[y, 1 - y.sum(1)]
    mean, dev = v.mean(0), v.std(0)
    u = np.clip((v - mean) / dev, -3, 3)
    X = np.c_[np.ones(len(u)), u, u * u]
    m, k, n = y.shape[1] - 1, X.shape[1], len(causes)

    def cost(b):
        B = b.reshape(k, m)
        e = X @ B
        top = np.maximum(e.max(1), 0)
        z = np.exp(e - top[:, None])
        whole = z.sum(1) + np.exp(-top)
        p = z / whole[:, None]
        value = -(y[:, :m] * e).sum() + (top + np.log(whole)).sum() + 15 * (B[1:] ** 2).sum()
        grad = X.T @ (p - y[:, :m])
        grad[1:] += 30 * B[1:]
        return value / len(y), grad.ravel() / len(y)

    bounds = [(None, None)] * (m * (1 + n)) + [(None, -0.03)] * (m * n)
    B = minimize(cost, np.zeros(k * m) - 0.03, jac=True, bounds=bounds, method="L-BFGS-B", options={"maxiter": 300}).x.reshape(k, m)
    out = []
    for s in range(m):
        likes, constant = {}, B[0, s]
        for c, name in enumerate(causes):
            slope, bend = B[1 + c, s], B[1 + n + c, s]
            best = -slope / (2 * bend)
            constant += -bend * best * best  # the bell's top
            likes[name] = [mean[c] + dev[c] * best, dev[c] / np.sqrt(-2 * bend)]
        out.append((constant, likes))
    return out


def bands(c):
    f = [nd.gaussian_filter(c, s) for s in (1, 2, 4, 8, 16)]
    return np.array([(a - b).std() for a, b in zip(f, f[1:])])


def closeness(c):
    """The shares of the land with under 1 %, under 6 %, over 40 % and over 60 % under crowns, over 20 m."""
    v = nd.uniform_filter(c, 5)
    return np.array([(v < 0.01).mean(), (v < 0.06).mean(), (v > 0.4).mean(), (v > 0.6).mean()])


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def stands(sq, lives, layers):
    """Must match StandMap (stand_map.cpp)."""
    does = []
    for life, layer in zip(lives, layers):
        s = np.full(sq.shape, np.log(life["strength"]))
        for cause, (best, far) in life["likes"].items():
            s -= 0.5 * ((sq.c[cause] - best) / far) ** 2
        for k, size in enumerate(SIZES):
            s += life["patches"][k] / DEVIATION * noise(sq.x / size, sq.z / size, SEED + 16 * layer + k)
        does.append(s)
    e = np.exp(np.clip(CLOSING * np.stack(does + [np.zeros(sq.shape)], -1), -60, 60))
    share = np.maximum(e / e.sum(-1, keepdims=True) - ALONE, 0) / (1 - ALONE)
    return np.stack([l["closed"] * share[..., k] * (1 - smooth(*l["thins"], sq.c["height"])) for k, l in enumerate(lives)], -1)


def sizes(squares, k):
    t = [s.trees[k] for s in squares]
    over = np.concatenate([s.at("height", a) for s, a in zip(squares, t)])
    h = np.concatenate([a["h"] for a in t]) / 100
    w = np.concatenate([a["w"] for a in t]) / 100
    edge = np.percentile(over, np.linspace(0, 100, 8))
    middle = 0.5 * (edge[1:] + edge[:-1])
    tall = np.array([np.percentile(h[(over >= a) & (over <= b)], 95) for a, b in zip(edge, edge[1:])])
    tall = np.minimum.accumulate(tall)  # it never grows taller where it is colder
    r = h / np.interp(over, middle, tall)
    g = ndtri((np.argsort(np.argsort(r)) + 0.5) / len(r))
    both, i0 = [], 0
    for a in t:
        d, j = cKDTree(np.c_[a["x"], a["z"]]).query(np.c_[a["x"], a["z"]], k=6, distance_upper_bound=12)
        i, o = np.nonzero(np.isfinite(d[:, 1:]))
        both.append(g[i0 + i] * g[i0 + j[:, 1:][i, o]])
        i0 += len(a)
    # Those under 7 m within 2 m of one another, against those 8 m off; ours without huddling have 1.2 times as many.
    near = []
    for a in t:
        p, e = np.c_[a["x"], a["z"]][a["h"] < 700], np.array([1.5, 2.5, 7, 10])
        n = np.diff(cKDTree(p).count_neighbors(cKDTree(p), e))[[0, 2]] / np.diff(e**2)[[0, 2]]
        near.append(n[0] / n[1])
    slope, first = np.polyfit(np.log(h), np.log(w), 1)
    return {
        "tall": [[round(float(a)), round(float(b), 1)] for a, b in zip(middle, tall)],
        # The last step holds the tallest twentieth at 1 by its middle: over that a survey has the edges of cliffs, not trees.
        "sizes": [round(float(q), 3) for q in np.quantile(r, np.linspace(0, 0.9, 10))] + [round(float(2 - np.quantile(r, 0.9)), 3)],
        "alike": round(float(np.clip(np.mean(np.concatenate(both)), 0, 0.95)), 2),
        "huddle": round(float(1.15 * np.sqrt(max(np.log(np.mean(near) / 1.2), 0))), 2),
        "crown": [round(float(np.exp(first)), 3), round(float(slope), 3)],
        "crownVaries": round(float(np.std(np.log(w) - first - slope * np.log(h))), 2),
    }


def teach(squares, layers, causes, rounds=20):
    high = [np.concatenate([nd.uniform_filter(s.cover[..., k], 5).ravel() for s in squares]) for k in range(len(layers))]
    lives = []
    for k, (constant, likes) in enumerate(bells(squares, causes)):
        over = np.concatenate([s.at("height", s.trees[k]) for s in squares])
        lives.append({"likes": likes, "constant": constant, "thins": [float(np.percentile(over, 99)), float(np.percentile(over, 99.95)) + 25], "strength": 1.0, "closed": min(float(np.percentile(high[k], CLOSED)), 0.95), "patches": [0.2] * 4} | sizes(squares, k))
    want = [np.mean([bands(s.cover[..., k]) for s in squares], 0) for k in range(len(layers))]
    mean = np.mean([s.cover.mean((0, 1)) for s in squares], 0)
    for r in range(rounds):
        for k, life in enumerate(lives):  # what patches blur, the bells make up for (a normal within a logistic)
            blur = np.sqrt(1 + 0.35 * CLOSING**2 * np.sum(np.square(life["patches"])))
            life["now"] = {c: [b, f * np.sqrt(CLOSING / blur)] for c, (b, f) in life["likes"].items()}
            life.setdefault("shift", life["constant"] * blur / CLOSING)
        as_is = [l | {"likes": l["now"], "strength": float(np.exp(l["shift"]))} for l in lives]
        # several forests of the same rule: one is chance
        got = [[stands(s, as_is, [l + 100 * n for l in layers]) for s in squares] for n in (r % 5, 5 + r % 3)]
        flat = [g for some in got for g in some]
        for k, life in enumerate(lives):
            have = np.mean([bands(g[..., k]) for g in flat], 0)
            life["patches"] = [float(np.clip(p + 0.12 * np.clip((a - b) / a, -1, 1), 0, 1.5)) for p, a, b in zip(life["patches"], want[k], have)]
            life["shift"] += 0.35 * float(np.log(mean[k] / max(np.mean([g[..., k].mean() for g in flat]), 1e-4)))
    for k, life in enumerate(lives):
        life["likes"] = {c: [float(f"{b:.3g}"), float(f"{f:.3g}")] for c, (b, f) in as_is[k]["likes"].items()}
        life["strength"], life["closed"], life["patches"], life["thins"] = float(f"{as_is[k]['strength']:.3g}"), round(life["closed"], 2), [round(p, 2) for p in life["patches"]], [round(t) for t in life["thins"]]
        [life.pop(n) for n in ("now", "shift", "constant")]
    return lives


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("causes"), a.add_argument("survey"), a.add_argument("species", nargs="+"), a.add_argument("--squares", type=int, nargs="+", required=True), a.add_argument("--try-on", type=int, nargs="*", default=[]), a.add_argument("--by", nargs="+", default=["height", "sun", "steepness", "water", "rubble", "rise"]), a.add_argument("--out")
    a = a.parse_args()
    spacing, causes = read_causes(a.causes)
    box, names, trees = read_survey(a.survey)
    kinds, layers = [names.index(s.split("=")[0]) for s in a.species], [int(s.split("=")[1]) for s in a.species]
    squares = [Square(box[i], causes, spacing, trees, kinds) for i in a.squares]
    lives = teach(squares, layers, a.by)
    for name, life in zip(a.species, lives):
        print(name, json.dumps(life))
    for label, some in (("taught on", squares), ("tried on", [Square(box[i], causes, spacing, trees, kinds) for i in a.try_on])):
        for s in some:
            got = [stands(s, lives, [l + 100 * n for l in layers]) for n in range(5)]
            print(f"{label} {s.x0:.0f} {s.z0:.0f}: real, ours (mean of five forests)")
            for k, name in enumerate(a.species):
                print(f"   {name:12s} crowns cover {s.cover[..., k].mean():.3f} {np.mean([g[..., k].mean() for g in got]):.3f}   patches {bands(s.cover[..., k]).round(3)} {np.mean([bands(g[..., k]) for g in got], 0).round(3)}")
            print(f"   both together: under 1, under 6, over 40, over 60 % {closeness(s.cover.sum(-1)).round(2)} {np.mean([closeness(g.sum(-1)) for g in got], 0).round(2)}")
    if a.out:
        json.dump({n.split("=")[0]: l for n, l in zip(a.species, lives)}, open(a.out, "w"), indent=1)
