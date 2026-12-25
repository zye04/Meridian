# /// script
# dependencies = ["numpy", "scipy", "pillow"]
# ///
"""What falls from trees and lies under them: fallen.py SPECIES.json OUT_DIR, after make-species.py, whose pictures it wears.

OUT_DIR gets NAME_twigs.gltf, NAME_boughs.gltf and NAME_logs.gltf: some shapes of each, every one in two levels, lying on y = 0 along z.
Nothing new is invented: twigs are the species' own dead ones (branches.py), boughs and logs are its wood (conifer.py).
"""
import json, math, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import branches as own
import pictures as wear
from conifer import Line, Tube
from wood import Writer


def sheet(tube, tile):
    """Where a tube's wood lies on a sheet (pictures.py): round and along to a place in the picture."""
    x0, wide = tile
    metre = 1.0 if wide == wear.TRUNK[1] else 0.25
    scale = float(np.clip(tube.girth / metre, 0.22, 1.6))
    return lambda round_, along: ((x0 + wide * round_) / wear.SIZE, -along / (wear.TALL * scale))


def together(tubes, sides, every):
    P, N, U, I, at = [], [], [], [], 0
    for tube, tile in tubes:
        p, n, round_, along, index = tube.mesh(sides if tube.girth > 0.12 else max(sides // 2, 4), every)
        P.append(p.reshape(-1, 3)), N.append(n.reshape(-1, 3)), U.append(np.stack(sheet(tube, tile)(round_, along), -1).reshape(-1, 2)), I.append(index + at)
        at += p.shape[0] * p.shape[1]
    return [np.concatenate(v) for v in (P, N, U, I)]


def lying(p, sunk):
    """Rests on the ground: moved so that so much of it is in it."""
    low = np.percentile(p[:, 1], 6)
    p = p.copy()
    p[:, 1] -= low + sunk
    p[:, 2] -= 0.5 * (p[:, 2].min() + p[:, 2].max())
    p[:, 0] -= 0.5 * (p[:, 0].min() + p[:, 0].max())
    return p


def bough(g, length, stubs=True):
    """A dead bough that broke off: bent, with what is left of its own twigs."""
    n = 40
    t = np.linspace(0, 1, n)
    bend = np.cumsum(np.cumsum(g.normal(0, 1, (n, 2)), 0), 0) * 0.0009 * length
    line = Line(np.stack([bend[:, 0], 0.25 * bend[:, 1] + 0.05 * length * np.sin(math.pi * t), t * length], -1))
    foot = 0.004 + 0.0085 * length
    knots = np.cumsum(g.uniform(0.08, 0.16, 60))
    knots = knots[knots < length]
    wood = lambda x: (0.0016 + (foot - 0.0016) * np.maximum(1 - x / length, 0) ** 0.75) * (1 + 0.15 * np.exp(-((np.asarray(x)[..., None] - knots) / 0.009) ** 2).sum(-1))
    out = [(Tube(line, wood, 0.98 * line.length, False, 0, int(g.integers(1 << 30))), wear.BOUGHS[int(g.integers(3))])]
    for x in knots:
        for side in (1, -1):
            if g.random() < 0.55:
                p, along, up, right = line.at(np.array([x]))
                long_ = min(0.06 + 0.42 * (length - x), 0.5) * math.exp(g.normal(0, 0.5))
                way = along[0] * 0.75 + right[0] * side * 0.8 + up[0] * g.normal(0.05, 0.22)
                s = np.linspace(0, 1, 12)[:, None]
                twig = Line(p[0] + way / np.linalg.norm(way) * long_ * s + along[0] * 0.15 * long_ * s**2)
                r0 = float(wood(np.array([x]))[0]) * 0.5
                out.append((Tube(twig, lambda q, r0=r0, long_=long_: 0.0012 + (r0 - 0.0012) * np.maximum(1 - q / long_, 0) ** 0.7, twig.length * 0.97, g.random() < 0.3, 0, int(g.integers(1 << 30))), wear.BOUGHS[int(g.integers(3))]))
    return out


def log(g, length, radius, stubs):
    """A length of trunk that lies there, broken at both ends, with the feet of its boughs."""
    n = 30
    t = np.linspace(0, 1, n)
    bend = 0.012 * length * np.sin(math.pi * t + g.uniform(-0.4, 0.4))
    line = Line(np.stack([bend, 0 * t, t * length], -1))
    wood = lambda x: radius * (1 - 0.42 * np.asarray(x) / length) + 0.35 * radius * np.exp(-np.asarray(x) / (1.6 * radius))
    out = [(Tube(line, wood, 0.985 * length, True, 0, int(g.integers(1 << 30)), torn=True), wear.TRUNK)]
    for _ in range(stubs):
        x, turn = g.uniform(0.08, 0.95) * length, g.uniform(-2.2, 2.2)
        p, along, up, right = line.at(np.array([x]))
        away = up[0] * math.cos(turn) + right[0] * math.sin(turn)
        long_ = float(wood(x)) + g.uniform(0.04, 0.45) * (1 if g.random() < 0.7 else 2)
        s = np.linspace(0, 1, 8)[:, None]
        stub = Line(p[0] + (away * 0.92 + along[0] * 0.4) * long_ * s)
        r0 = g.uniform(0.007, 0.018)
        out.append((Tube(stub, lambda q, r0=r0, long_=long_: r0 * (1 - 0.5 * q / long_), stub.length * 0.97, True, 0, int(g.integers(1 << 30))), wear.BOUGHS[int(g.integers(3))]))
    return out


def main():
    S = json.load(open(sys.argv[1]))
    out, name, g = sys.argv[2], S["name"], np.random.default_rng(41)
    # What lies on damp ground is darker than what stands in the sun and the wind.
    wood = lambda W, sheet_, times: {"name": sheet_, "pbrMetallicRoughness": {"baseColorFactor": [round(c * times, 3) for c in (1.0, 0.94, 0.86)] + [1], "baseColorTexture": W.picture(f"{name}_{sheet_}.ktx2"), "metallicRoughnessTexture": W.picture(f"{name}_{sheet_}_orm.ktx2"), "metallicFactor": 0, "roughnessFactor": 1}, "normalTexture": W.picture(f"{name}_{sheet_}_normal.ktx2")}
    # Twigs: as they hung, but on the ground.
    W = Writer()
    W.materials.append({"name": "twigs", "doubleSided": True, "pbrMetallicRoughness": {"baseColorTexture": W.picture(f"{name}_twig.ktx2"), "baseColorFactor": [0.45, 0.45, 0.45, 1], "metallicRoughnessTexture": W.picture(f"{name}_twig_orm.ktx2"), "metallicFactor": 0, "roughnessFactor": 1}})
    for k, (years, shoot) in enumerate(((3, 0.055), (4, 0.055), (4, 0.065), (5, 0.06), (6, 0.062), (5, 0.075))):
        twigs = own.grow(g, years, shoot, limit=3, skip=0.15, bushy=0.10, crooked=2.4)
        own.thicken(twigs, 0.0008)
        kept = [t for t in twigs if t.order == 0 or g.random() < (0.75 if t.order == 1 else 0.5)]
        for level in (0, 1):
            m = own.Mesh()
            for t in kept if level == 0 else [t for t in kept if t.order < 2]:
                own.tube(m, t, "dead", None, True)
            p, n, u = m.loose()
            p, n, u = (v.reshape(-1, v.shape[-1]) for v in (p, n, u))
            if level:  # every third ring would do; from there on nobody sees it
                p, n, u = p[:], n[:], u[:]
            W.mesh(f"twig {k} {level}", lying(p, 0.002), n, u, np.arange(len(p)).reshape(-1, 3), 0)
    W.write(os.path.join(out, f"{name}_twigs.gltf"))
    print("twigs", len(W.meshes), len(W.blob) >> 10, "KiB")
    for what, shapes in (("boughs", [bough(g, l) for l in (0.8, 1.1, 1.4, 1.9)]), ("logs", [log(g, *l) for l in ((4.2, 0.11, 9), (6.5, 0.15, 14), (3.0, 0.17, 5), (8.5, 0.13, 20))])):
        W = Writer()
        W.materials += [wood(W, "bare", 0.42 if what == "boughs" else 0.62), wood(W, "bark", 0.95)]
        for k, tubes in enumerate(shapes):
            for level, (sides, every) in enumerate(((22, 0.05), (8, 0.35)) if what == "logs" else ((9, 0.03), (5, 0.15))):
                p, n, u, i = together(tubes if level == 0 or what == "logs" else tubes[:1] + tubes[1::2], sides, every)
                W.mesh(f"{what} {k} {level}", lying(p, 0.03 if what == "logs" else 0.006), n, u, i, 1 if what == "logs" and k == 1 else 0)
        W.write(os.path.join(out, f"{name}_{what}.gltf"))
        print(what, len(W.meshes), len(W.blob) >> 10, "KiB")


if __name__ == "__main__":
    main()
