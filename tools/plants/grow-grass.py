# /// script
# dependencies = ["numpy", "pillow"]
# ///
"""A tufted grass, grown from numbers, dressed in scans and made for every distance: grow-grass.py SPECIES.json OUT_DIR

OUT_DIR gets NAME.gltf with every shape in as many levels as `blades`, and NAME.png, to be cooked with
`meridian-cook --texture NAME.png NAME.ktx2 cutout`.

A tuft is several bunches grown together, each with a way, a size and an age of its own: blades bent by their weight, some kinked or
bitten off; dead ones of other years that spill to one side; and stalks with leaves up their length and a seed head. SPECIES.json:
`seeds`: a shape each; `dry`: from and to what share of a tuft is past its time; `foot`: how wide it stands, m; `bunches`: from and to how many;
`skins`: what blade-skins.py made (without the ending); `strands`: what grows from the foot, by kind: how many, how long and wide (m), how
far it leans at its foot and how much further at its tip (degrees), how it is turned about itself, which `colours` (groups of the skins) it wears, the
second once it is past its time, how `wild` it wanders, how often it has a `kink`, how much of it `spills` to one side; `stalks`: the
same, and `head`: how long, `nod`: how much of it bends over, `fallen`: the share that lies, `bare`: that has lost its head, `leaves`: from
and to how many grow up each. A level (`blades`: how wide its blades are, m) keeps the share `keep` of the strands, so much broader that they cover the same.
"""
import json, math, os, sys
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "trees"))
from judge import judge, marks
from wood import Things, Writer, unit

SEGMENTS = {"strand": [9, 6, 4, 3, 2], "stalk": [16, 10, 7, 4, 3]}


class Strand:
    """A line of points, how broad it is, the way its flat side is turned, and what it wears: a row of the scans, or a head."""

    def __init__(s, kind, points, wide, twist, skin, of=0):
        s.kind, s.points, s.wide, s.twist, s.skin, s.of = kind, points, wide, twist, skin, of


def bent(foot, turn, lean, droop, long_, g, n=33, wild=1.0, kink=0.0):
    """From its foot into the direction `turn`, leaning, and ever more so towards its tip. `wild`: how much it wanders; `kink`: how
    often it is folded over somewhere, by a foot, by snow, by its own weight."""
    x = np.linspace(0, 1, n)
    wave = lambda size: np.interp(x, np.linspace(0, 1, 6), np.cumsum(g.normal(0, size, 6)))
    down = np.radians(lean + droop * x ** g.uniform(1.0, 2.2)) + wild * wave(0.055)
    side = turn + wild * (wave(0.10) + g.normal(0, 0.35) * x**2)
    if g.random() < kink:
        at = g.uniform(0.25, 0.85)
        over = 1 / (1 + np.exp(-(x - at) / 0.012))
        down = down + over * np.radians(g.uniform(35, 120))
        side = side + over * g.normal(0, 0.8)
    down = np.minimum(down, math.radians(172))
    d = np.stack([np.sin(down) * np.cos(side), np.cos(down), np.sin(down) * np.sin(side)], -1)
    p = foot + np.r_[np.zeros((1, 3)), np.cumsum(0.5 * (d[1:] + d[:-1]), 0) * (long_ / (n - 1))]
    p[:, 1] = np.where(p[:, 1] < 0.012, 0.012 + 0.15 * (p[:, 1] - 0.012), p[:, 1]).clip(0.002)  # it comes to lie
    return p, d


class Scans:
    """What it wears when it is scans (blade-skins.py): rows of real blades, by group, and seed heads."""

    def __init__(s, table):
        s.table = table

    def blade(s, group, one):
        kinds = s.table["blades"][group]
        return kinds[one % len(kinds)]


def grow(S, seed, scans):
    g = np.random.default_rng(seed)
    wide_foot, out = g.uniform(*S["foot"]), []
    strongest = g.uniform(0, 2 * math.pi)  # no tuft is round: more of it leans one way
    # It is several bunches grown together, each with a way, a size and an age of its own.
    many = int(g.integers(S["bunches"][0], S["bunches"][1] + 1))
    angle = g.uniform(0, 2 * math.pi) + np.arange(many) * 2 * math.pi / many + g.normal(0, 0.45, many)
    bunch = np.stack([np.cos(angle), np.sin(angle)], -1) * wide_foot * g.uniform(0.3, 1.25, (many, 1))
    grown, share = g.uniform(0.45, 1.15, many), g.dirichlet(np.full(many, 1.3))
    pressed = g.uniform(0, 1) * np.array([math.cos(strongest), math.sin(strongest)])  # by snow and wind, all to one side
    leans = g.normal(0, 0.45, (many, 2)) + pressed
    dry, seeds_ = g.uniform(*S["dry"]), g.uniform(0.25, 1.25)  # how much of it is past its time; how well it seeded

    def place(away):
        """One of the bunches, a foot in it and the way out from there."""
        b = int(g.choice(many, p=share))
        turn = g.uniform(0, 2 * math.pi)
        at = bunch[b] + np.array([math.cos(turn), math.sin(turn)]) * away * wide_foot * 0.32
        out_ = np.array([math.cos(turn), math.sin(turn)]) * 0.75 + unit(bunch[b]) * 0.45 + leans[b]
        return np.array([at[0], 0.0, at[1]]), math.atan2(out_[1], out_[0]), grown[b], float(np.linalg.norm(out_))

    for kind, k in S["strands"].items():
        for _ in range(int(g.uniform(*k["count"]) * (0.75 + dry if kind == "old" else 1.15 - 0.45 * dry))):
            away = math.sqrt(g.random()) if kind == "leaf" else g.uniform(0.35, 1.1)
            foot, turn, tall, pull = place(away)
            f = np.clip(away + g.normal(0, 0.16), 0, 1.1)
            if g.random() < k.get("spills", 0):  # to where the slope or the snow lets it lie
                turn, pull = strongest + g.normal(0, 0.55), 1.0
            lean = k["lean"][0] + (k["lean"][1] - k["lean"][0]) * f**1.3 * (0.45 + 0.6 * pull)
            droop = g.uniform(*k["droop"]) * (0.45 + 0.75 * f)
            # Most are nearly as long as they get, some are young or bitten off.
            long_ = (k["long"][0] + (k["long"][1] - k["long"][0]) * g.beta(1.25, 1.5)) * tall * (g.uniform(0.3, 0.8) if g.random() < 0.18 else 1)
            p, _ = bent(foot, turn + g.normal(0, 0.55), max(lean + g.normal(0, 7), 0), droop, long_, g, wild=k["wild"], kink=k["kink"])
            name = k["colours"][(g.random() < dry) if len(k["colours"]) == 2 else 0]
            one = int(g.integers(99))
            out.append(Strand(kind, p, g.uniform(*k["wide"]), np.radians(g.normal(0, k["twist"] / 2)), scans.blade(name, one)))
    k = S["stalks"]
    for one in range(max(int(g.uniform(*k["count"]) * seeds_), 2)):
        f = g.random()
        foot, turn, tall, pull = place(math.sqrt(g.random()) * 0.8)
        long_, head = g.uniform(*k["long"]) * (0.5 + 0.5 * tall), g.uniform(*k["head"])
        fallen = g.random() < k["fallen"]
        way = turn + g.normal(0, 0.5)
        p, d = bent(foot, way, k["lean"][0] + (k["lean"][1] - k["lean"][0]) * f + (g.uniform(25, 50) if fallen else 0), g.uniform(*k["droop"]), long_, g, 49, wild=0.45, kink=0.75 if fallen else 0.05)
        x = np.linspace(0, 1, 49)
        # The head is heavy: it bends over, and its branches hang on that side.
        over = np.clip((x * long_ - (long_ - head * 1.4)) / (head * 1.4), 0, 1) ** 1.6 * k["nod"] * g.uniform(0.6, 1.3)
        hang = np.array([math.cos(way), -0.9, math.sin(way)]) / 1.35
        d = unit(d * (1 - over[:, None]) + hang * over[:, None])
        p = foot + np.r_[np.zeros((1, 3)), np.cumsum(0.5 * (d[1:] + d[:-1]), 0) * (long_ / 48)]
        out.append(Strand("stalk", p, k["wide"] * g.uniform(0.8, 1.15), g.uniform(0, math.pi), scans.blade(k["colours"][int(g.random() < dry)], one), of=one))
        # Leaves up the stalk, each from a knot, to one side and then the other.
        for n in range(int(g.integers(*k["leaves"])) if "leaves" in k else 0):
            where = g.uniform(0.10, 0.62)
            at = np.array([np.interp(where, x, p[:, c]) for c in range(3)])
            own = unit(np.array([np.interp(where, x, d[:, c]) for c in range(3)]))
            long_leaf = g.uniform(*S["strands"]["leaf"]["long"]) * (1 - 0.35 * where) * 0.8
            q, _ = bent(at, way + n * math.pi + g.normal(0, 0.7), math.degrees(math.acos(np.clip(own[1], -1, 1))) + g.uniform(12, 38), g.uniform(25, 95), long_leaf, g, kink=0.2)
            name = S["strands"]["leaf"]["colours"][int(g.random() < dry + 0.25 * (1 - where) - 0.1)]
            many_leaf = int(g.integers(99))
            out.append(Strand("leaf", q, g.uniform(*S["strands"]["leaf"]["wide"]), np.radians(g.normal(0, 30)), scans.blade(name, many_leaf)))
        if g.random() < k["bare"]:
            continue
        # The head as it was scanned, along the last of the stalk.
        kinds = scans.table["heads"]["green"]
        it = kinds[int(g.integers(len(kinds)))]
        t = np.linspace(1 - head / long_, 1, 9)
        out.append(Strand("head", np.stack([np.interp(t, x, p[:, c]) for c in range(3)], -1), head * it["broad"], g.uniform(0, math.pi), it, of=one))
    for s in out:  # what hangs down to the ground lies on it: the engine sets a plant by its lowest point
        s.points[:, 1] = np.maximum(s.points[:, 1], 0.004)
    return out


def lay(strands, level, broader):
    """Triangles for them: ribbons; a head is two that cross."""
    P, N, U, I, at = [], [], [], [], 0
    for s in strands:
        head = s.kind == "head"
        n = 1 + (max(6 - level, 2) if head else SEGMENTS["stalk" if s.kind == "stalk" else "strand"][level])
        x = np.linspace(0, 1, n)
        whole = np.linspace(0, 1, len(s.points))
        p = np.stack([np.interp(x, whole, s.points[:, k]) for k in range(3)], -1)
        t = unit(np.gradient(p, axis=0))
        flat = unit(np.cross(t, [0.0, 1.0, 0.0]) + 1e-5)
        up = np.cross(flat, t)
        if head:
            shape = np.ones(n)
        elif s.kind == "stalk":
            shape = 1 - 0.55 * x
        else:  # as broad along its way as the scanned one was
            shape = np.maximum(np.interp(x, np.linspace(0, 1, len(s.skin["width"])), s.skin["width"]) * (1 - 0.85 * x**5), 0.04)
        for quarter in (0.0, math.pi / 2)[: 2 if head else 1]:
            c, d = math.cos(s.twist + quarter), math.sin(s.twist + quarter)
            side, face = flat * c + up * d, up * c - flat * d
            half = 0.5 * s.wide * broader(s) * shape[:, None]
            # Folded, or round: its two edges look a little to their sides.
            stem = s.skin["stem"] if head else 0.5
            a_, b_ = side * half * 2 * stem, side * half * 2 * (1 - stem)
            P.append(np.stack([p - a_, p + b_], 1).reshape(-1, 3))
            N.append(unit(np.stack([face - 0.45 * side, face + 0.45 * side], 1)).reshape(-1, 3))
            U.append(np.stack([np.repeat(x * s.skin["u"], 2), np.tile(s.skin["v"], n)], -1))
            a = np.arange(n - 1)[:, None] * 2 + at
            I.append(np.concatenate([a + [0, 1, 3], a + [0, 3, 2]], 1).reshape(-1, 3))
            at += 2 * n
    P, N, U, I = (np.concatenate(v) for v in (P, N, U, I))
    against = (np.cross(P[I[:, 1]] - P[I[:, 0]], P[I[:, 2]] - P[I[:, 0]]) * N[I].sum(1)).sum(1) < 0
    I[against] = I[against][:, [0, 2, 1]]  # wound as they face
    return P, N, U, I


def main():
    S, folder = json.load(open(sys.argv[1])), sys.argv[2]
    os.makedirs(folder, exist_ok=True)
    name = S["name"]
    skins = os.path.expanduser(S["skins"])
    scans = Scans(json.load(open(skins + ".json")))
    Image.open(skins + ".png").save(os.path.join(folder, name + ".png"))
    W = Writer()

    def material(back, on):
        back = np.asarray(S.get("tint", [1, 1, 1])) * back
        colour = W.picture(name + ".ktx2")
        W.materials.append({"name": name, "doubleSided": True, "alphaMode": "MASK", "alphaCutoff": 0.45, "pbrMetallicRoughness": {"baseColorFactor": [round(float(b), 4) for b in back] + [1], "baseColorTexture": colour, "metallicFactor": 0, "roughnessFactor": S["roughness"]},
                            "extensions": {"KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": S["through"], "diffuseTransmissionColorTexture": colour, "diffuseTransmissionColorFactor": [round(on * c, 4) for c in (0.95, 1.0, 0.8)]}}})
        return len(W.materials) - 1

    whole = material(1, 1)
    for k, seed in enumerate(S["seeds"]):
        strands = grow(S, seed, scans)
        order = np.random.default_rng(seed + 1).permutation(len(strands))
        stalks = max(s.of for s in strands) + 1
        P, N, U, I = lay(strands, 0, lambda s: 1.0)
        W.mesh(f"shape {k}", P, N, U, I, whole)
        low, high = P.min(0), P.max(0)
        middle, reach = 0.5 * (low + high), 0.55 * float(np.linalg.norm(high - low))
        # (A head's outline is in its picture, which the judge doesn't see: only the rest is weighed.)
        weighed = lambda level, some, broader: (lambda m: m[0][m[3]])(lay([s for s in some if s.kind != "head"], level, broader))
        truth = judge(Things(weighed(0, strands, lambda s: 1.0)), middle, reach, cell=0.0012)
        print(f"shape {k}: {len(strands)} strands, {len(I)} triangles, {high[0] - low[0]:.2f} x {high[1]:.2f} x {high[2] - low[2]:.2f} m", flush=True)
        for level, (wide, keep) in enumerate(zip(S["blades"][1:], S["keep"][1:]), 1):
            some = {"leaf": keep, "old": keep, "stalk": min(1, 3.2 * keep), "head": min(1, 3.2 * keep)}
            # Heads go with their stalks; of what stays of a kind, all of it is as much broader.
            stays = lambda s, i: s.of < math.ceil(some["stalk"] * stalks) if s.kind in ("stalk", "head") else order[i] < some[s.kind] * len(strands)
            left = [s for i, s in enumerate(strands) if stays(s, i)]
            count = lambda kind, of: max(sum(s.kind == kind for s in of), 1)
            times = {kind: count(kind, strands) / count(kind, left) for kind in some}
            size = 1.0
            for _ in range(4):
                as_broad = lambda s: 1.0 if s.kind == "head" else size * times[s.kind]
                got = judge(Things(weighed(level, left, as_broad)), middle, reach, cell=0.003, rays=2000)
                size *= (truth[:, 0].sum() / got[:, 0].sum()) ** 0.8
            p, n, u, i = lay(left, level, as_broad)
            less, text = marks(truth, judge(Things(weighed(level, left, as_broad)), middle, reach, cell=0.0012), True)
            print(f"   {wide}: {len(left)} strands, {len(i)} triangles, {size:.2f} times as broad: {text}", flush=True)
            W.mesh(f"shape {k} {wide}", p, n, u, i, material(*less))
    W.write(os.path.join(folder, name + ".gltf"))


if __name__ == "__main__":
    main()
