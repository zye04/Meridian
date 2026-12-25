# /// script
# dependencies = ["numpy", "scipy", "pillow"]
# ///
"""Puts a species of trees together: make-species.py SPECIES.json OUT_DIR [--only SHAPE...] [--fast]

SPECIES.json says how the species' own branches grow (branches.py), what they and its trunk wear (pictures.py) and the lives of its
shapes (conifer.py). OUT_DIR gets NAME.gltf with every mesh; its pictures (.png, to be cooked with `meridian-cook --texture`: _cards
as cutout, _cards_normal as slopes, the others as color, data for _orm and normal); and NAME.tree, which says how the meshes make
trees. Read by geometry/tree_model.cpp, little endian:

  "MTRE", u32 version, u32 shapes, u32 pieces, u32 parts, u32 bytes of names
  shapes: u32 first and count of its whole meshes (ever simpler), of its pieces, of its parts; f32 tall (what broke off counted in), wide, low, 0
  pieces: f32 x, y, z where it is held; f32 its length; f32 x, y, z the way it goes; u32 1: a length of trunk
          u32 mesh from some metres off (branches as cards), u32 mesh of its wood right before the eye; u32 first and count of its parts
  parts:  f32 x 12 (a matrix by rows), u32 mesh, u32 piece
  names:  each shape's, ended by a zero

Prints the marks for every shape: what each whole mesh covers and how light it is against the tree with all its needles.
"""
import argparse, json, math, os, struct, sys
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
import numpy as np
from PIL import Image
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import branches as own_branches
import pictures as wear
from cards import Atlas, bake, linear_to_srgb, srgb_to_linear
from conifer import Life, Tree
from wood import Things, Writer, normals, unit

VERSION = 1
THROUGH, SKY, FINE = 0.35, 0.5, 0.008
THREADS = 7
LONG = 2.0  # m of trunk that a strip of bark in the cards' picture is long: as much as the bark's own picture


def suns():
    at = lambda turn, up: np.array([math.sin(turn) * math.cos(up), math.sin(up), math.cos(turn) * math.cos(up)])
    return [at(k * math.pi / 3 + 0.2, 0.75 if k % 2 else 0.4) for k in range(6)], [at(k * 2.4, math.asin((k + 0.5) / 8)) for k in range(8)]


def judge(things, middle, reach, relief=None, cell=FINE):
    """From eight sides: the area covered, and what a white tree sends back and lets through of the sun (behind the eye, beside, in front) and the sky.
    `relief`: normals by name, where they are not the triangles' own (cards)."""
    n = int(2 * reach / cell)
    sun, sky = suns()
    sides = [(math.sin(a), 0, math.cos(a)) for a in np.arange(5) * math.pi * 0.4] + [(math.sin(a), 0.8, math.cos(a)) for a in (0.4, 2.5, 4.6)]
    with ThreadPoolExecutor(THREADS) as some:  # the C part lets others run
        looks = list(some.map(lambda d: things.look(d, middle, cell, n), sun + sky + [np.asarray(s, float) for s in sides]))
    lights = [(d,) + l for d, l in zip(sun + sky, looks)]
    rows = []
    from wood import frame
    for side, (near, which) in zip(sides, looks[len(lights) :]):
        at = np.argwhere(which >= 0)
        area = len(at) * cell**2
        at = at[np.random.default_rng(1).choice(len(at), min(len(at), 80000), replace=False)]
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


def gather(tri, uv, area, facing, count, rng):
    """One triangle for each clump of needles, as wide as the clump and facing as one of them does."""
    middle = tri.mean(1)
    centres = middle[rng.choice(len(tri), count, replace=False, p=area / area.sum())]
    for _ in range(10):
        near = cKDTree(centres).query(middle)[1]
        weight = np.bincount(near, area, count)
        moved = np.stack([np.bincount(near, area * middle[:, k], count) for k in range(3)], 1) / np.maximum(weight, 1e-12)[:, None]
        centres = np.where(weight[:, None] > 0, moved, centres)
    order = np.argsort(near, kind="stable")
    starts = np.searchsorted(near[order], np.arange(count + 1))
    middles, arms, pictures = [], [], []
    for k in range(count):
        own = order[starts[k] : starts[k + 1]]
        if not len(own):
            continue
        w = area[own] / area[own].sum()
        p, pw = tri[own].reshape(-1, 3), np.repeat(w, 3) / 3
        c = pw @ p
        one = rng.choice(own, p=w)
        n = facing[one]
        flat = (p - c) - ((p - c) @ n)[:, None] * n
        value, axis = np.linalg.eigh((flat * pw[:, None]).T @ flat)
        r = np.sqrt(np.maximum(value, 0))
        angle = rng.uniform(0, 2 * math.pi) + np.arange(3) * 2 * math.pi / 3
        middles.append(c)
        arms.append(math.sqrt(8) * (np.cos(angle)[:, None] * r[2] * axis[:, 2] + np.sin(angle)[:, None] * r[1] * axis[:, 1]))
        pictures.append(np.repeat(uv[one].mean(0)[None], 3, 0))
    return np.array(middles), np.array(arms), np.array(pictures)


def wood_mesh(tubes, sides, every, place):
    """A piece's tubes as one mesh. `place`: a tube, round and along to a place in the picture."""
    P, N, U, I, at = [], [], [], [], 0
    for tube in tubes:
        p, n, round_, along, index = tube.mesh(sides, every)
        P.append(p.reshape(-1, 3)), N.append(n.reshape(-1, 3)), U.append(np.stack(place(tube, round_, along), -1).reshape(-1, 2)), I.append(index + at)
        at += p.shape[0] * p.shape[1]
    return (np.concatenate(P), np.concatenate(N), np.concatenate(U), np.concatenate(I)) if P else (np.zeros((0, 3)), np.zeros((0, 3)), np.zeros((0, 2)), np.zeros((0, 3), int))


def trunk_wood(tree, k, relief, fine, place):
    """A length of trunk. `fine`: right before the eye, its bark as real relief. `place`: round and height to a place in the picture."""
    low, high = tree.edges[k], tree.edges[k + 1]
    last, L = k == len(tree.edges) - 2, tree.life
    scale = trunk_scale(tree)
    every, sides = (0.012, 88) if fine else (0.30, 9)
    y = np.linspace(low - (0.25 if k == 0 else 0), high, max(int((high - low) / every), 2) + 1)
    if not fine:  # where the strip of bark turns back, there is a ring
        long_ = LONG * scale
        turns = np.arange(math.ceil(y[0] / long_), math.floor(y[-1] / long_) + 1) * long_
        y = np.unique(np.r_[[v for v in y if len(turns) == 0 or np.abs(turns - v).min() > 0.02 or v in (y[0], y[-1])], turns])
    ph = np.linspace(-math.pi, math.pi, sides + 1)
    round_ = (ph + math.pi) / (2 * math.pi)
    r = tree.radius(y)
    d = np.stack([np.sin(ph), 0 * ph, np.cos(ph)], -1)
    R = np.broadcast_to(r[:, None], (len(y), sides + 1)).copy()
    if fine:
        flare = 1 + 0.16 * np.exp(-np.maximum(y, 0) / 0.22)[:, None] * np.sin(ph * 5 + 0.7)[None]
        x0, wide = wear.TRUNK
        rows, columns = np.floor((-y / (wear.TALL * scale)) % 1 * wear.SIZE).astype(int), (x0 + np.floor(round_ * wide).astype(int) % wide)
        h = relief[rows][:, columns] * scale
        R = R * flare + h * np.clip(r / 0.10, 0.15, 1)[:, None]
    c = tree.axis(y)
    p = c[:, None] + d[None] * R[..., None]
    height = np.broadcast_to(y[:, None], p.shape[:2]).copy()
    if last and L.broken:  # snapped by the wind: a crown of splinters around a hollow
        g = np.random.default_rng(L.seed + 5)
        a = r[-1]
        jag = np.interp(ph, np.linspace(-math.pi, math.pi, 15), np.r_[g.uniform(0.0, 1.0, 14) ** 2, 0]) * 2.6 * a
        jag[-1] = jag[0]
        if fine:
            jag += np.r_[g.uniform(0, 0.5, sides), 0] * a
            jag[-1] = jag[0]
        rings = [(0.93, 1.0, 0.0), (0.70, 0.62, -0.1), (0.35, 0.12, -0.3), (0.0, 0.0, -0.4)]
        up = np.array([0, 1.0, 0])
        more = np.stack([c[-1] + d * (f * R[-1])[:, None] + up * (g_ * jag + low_ * a)[:, None] for f, g_, low_ in rings])
        p, height = np.concatenate([p, more]), np.concatenate([height, height[-1:] + np.stack([g_ * jag for _, g_, _ in rings])])
    n = np.broadcast_to(d, p.shape)
    if fine or (last and L.broken):
        n = unit(np.cross(np.gradient(p, axis=1), np.gradient(p, axis=0)))
        n[:, 0] = n[:, -1] = unit(n[:, 0] + n[:, -1])
    a = np.arange(len(p) - 1)[:, None] * (sides + 1) + np.arange(sides)[None]
    b = a + sides + 1
    uv = np.stack(place(np.broadcast_to(round_, p.shape[:2]), height), -1).reshape(-1, 2)
    return p.reshape(-1, 3), n.reshape(-1, 3), uv, np.stack([a, a + 1, b + 1, a, b + 1, b], -1).reshape(-1, 3)


def trunk_scale(tree):
    """How large the bark lies on it: what is a metre around in the picture is as far around as the trunk at a man's breast."""
    return float(np.clip(2 * math.pi * tree.radius(min(1.3, 0.25 * tree.life.height)), 0.22, 1.5))


def one_shape(job):
    """Grows a shape and makes its meshes; returns arrays, and what to print."""
    life, S, branches, cards, relief, strip, levels, fast = job
    say = []
    tree = Tree(Life(**life), [(b["length"], b["alive"]) for b in branches])
    rng = np.random.default_rng(life.get("seed", 1) + 77)
    y_live, y_dead = strip
    dead = tree.life.dead > 0
    v0, high = y_dead if dead else y_live
    relief = relief[int(dead)]
    size = trunk_scale(tree)
    to_and_fro = lambda x: np.abs((x + 1) % 2 - 1)
    lying = lambda along, scale: 0.003 + 0.994 * to_and_fro(along / (LONG * scale))
    strip_bough = lambda tube, round_, along: (lying(along, 1.0), v0 + high * (0.05 + 0.9 * round_ * min(tube.girth, 1.0)))
    strip_trunk = lambda round_, y: (lying(y, size), v0 + high * (0.02 + 0.96 * round_))

    def sheet_bough(tube, round_, along):
        x0, wide = wear.BOUGHS[tube.tile]
        return (x0 + wide * round_) / wear.SIZE, -along / (wear.TALL * float(np.clip(tube.girth / 0.25, 0.22, 1.6)))

    sheet_trunk = lambda round_, y: ((wear.TRUNK[0] + wear.TRUNK[1] * round_) / wear.SIZE, -y / (wear.TALL * size))
    pieces, parts, meshes = [], [], []
    k_trunk = 0
    whole = [[], [], [], []]
    count = 0
    for piece in tree.pieces:
        light, near = wood_mesh(piece.wood, 6, 0.12, strip_bough), wood_mesh(piece.wood, 9, 0.035, sheet_bough)
        if piece.trunk:
            light = join(light, trunk_wood(tree, k_trunk, relief, False, strip_trunk))
            near = join(near, trunk_wood(tree, k_trunk, relief, True, sheet_trunk))
            k_trunk += 1
        P, N, U, I = light
        cp, cn, cu = [], [], []
        first = len(parts)
        for b, m in piece.parts:
            q, n, u = cards[b][:3]
            cp.append(q.reshape(-1, 3) @ m[:, :3].T + m[:, 3]), cn.append(unit(n.reshape(-1, 3) @ np.linalg.inv(m[:, :3]))), cu.append(u.reshape(-1, 2))
            parts.append((m, b, len(pieces)))
        if cp:
            cp, cn, cu = np.concatenate(cp), np.concatenate(cn), np.concatenate(cu)
            quad = np.arange(len(cp) // 4)[:, None] * 4 + np.array([0, 1, 2, 0, 2, 3])
            light = join(light, (cp, cn, cu, quad.reshape(-1, 3)))
        P, N, U, I = light
        if not len(I):
            continue
        whole[0].append(P), whole[1].append(N), whole[2].append(U), whole[3].append(I + count)
        count += len(P)
        pieces.append((piece, light, near if len(near[3]) else None, first, len(parts) - first))
    whole = [np.concatenate(w) for w in whole]
    P = whole[0]
    low, high = P.min(0), P.max(0)
    middle, reach = 0.5 * (low + high), 0.53 * float(np.linalg.norm(high - low))
    # The truth: every needle there is.
    by_branch = [np.array([m for m, b, _ in parts if b == k]) for k in range(len(branches))]
    wood_tri = np.concatenate([w[0][w[3]] for _, _, w, _, _ in pieces if w is not None])
    full = Things(wood_tri, [(branches[k]["tri"], by_branch[k]) for k in range(len(branches)) if len(by_branch[k])])
    cell = FINE if not fast else 0.02
    cell = max(cell, 2 * reach / 2600)
    truth = judge(full, middle, reach, cell=cell)
    say.append(f"{life['name']}: {tree.life.height:.0f} m, {len(pieces)} pieces, {len(parts)} branches, {len(whole[3])} triangles from some metres off")
    # Cards are judged as what is left of them where their picture has something.
    less_cards, text = marks(truth, judge(Things(wood_tri, [(cards[k][3], by_branch[k], cards[k][4]) for k in range(len(branches)) if len(by_branch[k])]), middle, reach, cell=cell), True)
    say.append(f"   cards: {text}")
    # Clumps for far away: from a sample of all needles, by what they cover.
    tri, uv, area = [wood_tri[:: max(len(wood_tri) // 4000, 1)]], [], []
    uv.append(np.full((len(tri[0]), 3, 2), 0.0) + np.array([0.5, (y_dead if dead else y_live)[0] + 0.5 * (y_dead if dead else y_live)[1]]))
    each = max(int(400000 / max(len(parts), 1)), 20)
    for k, b in enumerate(branches):
        if not len(by_branch[k]):
            continue
        a = 0.5 * np.linalg.norm(np.cross(b["tri"][:, 1] - b["tri"][:, 0], b["tri"][:, 2] - b["tri"][:, 0]), axis=1)
        for m in by_branch[k]:
            pick = rng.choice(len(a), each, p=a / a.sum())
            tri.append(b["tri"][pick] @ m[:, :3].T + m[:, 3]), uv.append(b["at"][pick])
    tri, uv = np.concatenate(tri).astype(float), np.concatenate(uv)
    area = np.full(len(tri), 1.0)
    facing = normals(tri)
    few = ((0, 0, 1), (1, 0, 0), (0.7, 0, 0.7), (0.7, 0, -0.7), (0.5, 1, 0.5), (0, 1, 0.001))
    coarse = max(0.03, 2 * reach / 700)
    pool = ThreadPoolExecutor(6)
    covered = lambda t: sum(pool.map(lambda side: np.count_nonzero(t.look(side, middle, coarse, int(2 * reach / coarse))[1] >= 0), few))
    goal = covered(full)
    far = []
    for n in levels:
        middles, arms, places = gather(tri, uv, area, facing, n, rng)
        size = 1.0
        for _ in range(8):
            size *= (goal / covered(Things(middles[:, None] + size * arms))) ** 0.7
        t = middles[:, None] + size * arms
        less, text = marks(truth, judge(Things(t), middle, reach, cell=cell), True)
        say.append(f"   {len(t)} clumps, {size:.2f} times their spread: {text}")
        far.append((t, places, less))
    for piece, *_ in pieces:
        piece.wood = []  # it is made
    return dict(name=life["name"], pieces=pieces, parts=parts, whole=whole, far=far, say=say, cards=less_cards, low=low, high=high, dead=dead, lost=tree.life.broken * tree.life.height)


def join(a, b):
    return np.concatenate([a[0], b[0]]), np.concatenate([a[1], b[1]]), np.concatenate([a[2], b[2]]), np.concatenate([a[3], b[3] + len(a[0])])


def main():
    a = argparse.ArgumentParser()
    a.add_argument("species"), a.add_argument("out"), a.add_argument("--only", nargs="+"), a.add_argument("--fast", action="store_true"), a.add_argument("--jobs", type=int, default=2)
    a = a.parse_args()
    S = json.load(open(a.species))
    here = os.path.dirname(os.path.abspath(a.species))
    path = lambda p: os.path.join(here, os.path.expanduser(p))
    name = S["name"]
    B = S["branches"]
    living = wear.bark(path(S["bark"]["scan"]), S["bark"]["times"])
    bare = wear.bare(np.random.default_rng(8), living)
    pictures = wear.twig_pictures(np.random.default_rng(3), B["needles"]["reflect"], B["needles"]["through"], living, bare)
    for end, picture, kind in (("twig", pictures[0], "color"), ("twig_through", pictures[1], "color"), ("twig_orm", pictures[2], "data")):
        wear.save(a.out, f"{name}_{end}", picture, kind)
    for end, sheet in (("bark", living), ("bare", bare)):
        for more, picture, kind in (("", sheet[0], "color"), ("_orm", sheet[1], "data"), ("_normal", sheet[2], "normal")):
            wear.save(a.out, f"{name}_{end}{more}", picture, kind)
    atlas = Atlas(S["atlas"])
    # Two strips for the wood that is seen from some metres off, the trunk's own bark lying on its side: living, and long dead.
    high = 256
    strips = []
    x0, wide = wear.TRUNK

    def lying(sheet):
        tile = sheet[::-1, x0 : x0 + wide].transpose(1, 0, 2)
        return tile.reshape(high, wide // high, tile.shape[1], -1).mean(1)

    for sheet in (living, bare):
        y = atlas.y
        rows = slice(y, y + high)
        slope = lying(sheet[2])
        atlas.colour[rows], atlas.alpha[rows], atlas.through[rows], atlas.orm[rows] = lying(sheet[0]), 1, 0, lying(sheet[1])
        atlas.normal[rows] = np.stack([slope[..., 1], slope[..., 0], slope[..., 2]], -1)  # up the trunk is along the strip, around it down the picture
        atlas.y += high + 6
        strips.append((y / atlas.size, high / atlas.size))
    rng = np.random.default_rng(5)
    branches, cards = [], []
    W = Writer()
    for (p, n, uv), length, alive in own_branches.library(B):
        branches.append(dict(length=length, alive=alive, tri=p, normal=n, uv=uv))
        cards.append(bake(atlas, p, n, uv, pictures, max(int(round(length * S["cards"] / 0.6)), 3), rng))
    # Clumps take their colour from the cards' picture too: a place in it for every triangle's own colour.
    flat = atlas.alpha > 0.9
    ys, xs = np.nonzero(flat)
    some = np.random.default_rng(1).choice(len(ys), min(len(ys), 60000), replace=False)
    tree = cKDTree(np.c_[atlas.colour[ys[some], xs[some]], atlas.through[ys[some], xs[some]]])
    for b in branches:
        at = b["uv"].mean(1)
        y, x = (at[:, 1] % 1 * pictures[0].shape[0]).astype(int), (at[:, 0] % 1 * pictures[0].shape[1]).astype(int)
        near = tree.query(np.c_[pictures[0][y, x], pictures[1][y, x]])[1]
        b["at"] = np.repeat((np.c_[xs[some][near] + 0.5, ys[some][near] + 0.5] / atlas.size)[:, None], 3, 1)
    print(f"{len(branches)} branches on {sum(len(c[0]) for c in cards)} cards; their picture is {100 * (atlas.y + atlas.high) / atlas.size:.0f} % full", flush=True)
    relief = [(living[3][..., 0] - 0.5) * 0.030 * 0.55, (bare[3][..., 0] - 0.5) * 0.05]  # m
    lives = [l for l in S["shapes"] if not a.only or l["name"] in a.only]
    jobs = [(l, None, [{k: b[k] for k in ("length", "alive", "tri", "at")} for b in branches], cards, relief, strips, S["clumps"], a.fast) for l in lives]
    with ProcessPoolExecutor(a.jobs) as some_:
        shapes = []
        for s in some_.map(one_shape, jobs):
            print("\n".join(s["say"]), flush=True)
            shapes.append(s)
    # ---- the files ----
    png = lambda v, n, mode: Image.fromarray((np.clip(v, 0, 1) * 255 + 0.5).astype("uint8"), mode).save(os.path.join(a.out, n))
    png(np.dstack([linear_to_srgb(atlas.colour), atlas.alpha]), f"{name}_cards.png", "RGBA")
    png(linear_to_srgb(atlas.through), f"{name}_cards_through.png", "RGB")
    png(atlas.orm, f"{name}_cards_orm.png", "RGB")
    png(0.5 + 0.5 * unit(atlas.normal * [1, -1, 1]), f"{name}_cards_normal.png", "RGB")  # glTF: green is up in the picture
    shine = lambda colour=(1, 1, 1), extra=None: {"KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.5, "diffuseTransmissionColorFactor": [round(float(c), 4) for c in colour], "diffuseTransmissionColorTexture": extra}}
    leaf = lambda back=1, on=1, cut=True: {"name": "cards", "alphaMode": "MASK" if cut else "OPAQUE", **({"alphaCutoff": 0.5} if cut else {}), "doubleSided": True,
                                          "pbrMetallicRoughness": {"baseColorFactor": [round(back, 4)] * 3 + [1], "baseColorTexture": W.picture(f"{name}_cards.ktx2"), "metallicRoughnessTexture": W.picture(f"{name}_cards_orm.ktx2"), "metallicFactor": 0, "roughnessFactor": 1},
                                          **({"normalTexture": W.picture(f"{name}_cards_normal.ktx2")} if cut else {}), "extensions": shine((on,) * 3, W.picture(f"{name}_cards_through.ktx2"))}
    W.materials.append({"name": "branches", "doubleSided": True, "pbrMetallicRoughness": {"baseColorTexture": W.picture(f"{name}_twig.ktx2"), "metallicRoughnessTexture": W.picture(f"{name}_twig_orm.ktx2"), "metallicFactor": 0, "roughnessFactor": 1}, "extensions": shine(extra=W.picture(f"{name}_twig_through.ktx2"))})
    for t in ("bark", "bare"):
        W.materials.append({"name": t, "pbrMetallicRoughness": {"baseColorTexture": W.picture(f"{name}_{t}.ktx2"), "metallicRoughnessTexture": W.picture(f"{name}_{t}_orm.ktx2"), "metallicFactor": 0, "roughnessFactor": 1}, "normalTexture": W.picture(f"{name}_{t}_normal.ktx2")})
    W.materials.append(leaf(*np.mean([s["cards"] for s in shapes], 0)))
    loose = lambda n: np.arange(3 * n)
    for k, b in enumerate(branches):
        W.mesh(f"branch {k}", b["tri"], b["normal"], b["uv"], loose(len(b["tri"])), 0)
    head, pieces, parts, names = [], [], [], b""
    for s in shapes:
        first = len(W.meshes)
        W.mesh(f"{s['name']} cards", *s["whole"], 3)
        for t, places, less in s["far"]:
            W.materials.append(leaf(*less, cut=False))
            W.mesh(f"{s['name']} {len(t)}", t, np.repeat(normals(t), 3, 0), places, loose(len(t)), len(W.materials) - 1)
        levels = len(W.meshes) - first
        head.append(struct.pack("<6I4f", first, levels, len(pieces), len(s["pieces"]), len(parts), len(s["parts"]), s["high"][1] - s["low"][1] + s["lost"], max(s["high"][0] - s["low"][0], s["high"][2] - s["low"][2]), s["low"][1], 0))
        base = len(pieces)
        for piece, light, near, first_part, count in s["pieces"]:
            m = W.mesh(f"{s['name']} piece", *light, 3)
            w = W.mesh(f"{s['name']} wood", *near, 2 if s["dead"] else 1) if near is not None else 0xFFFFFFFF
            pieces.append(struct.pack("<7f5I", *piece.at, piece.length, *piece.along, int(piece.trunk), m, w, len(parts) + first_part, count))
        parts += [struct.pack("<12f2I", *np.asarray(m).reshape(-1), b, base + p) for m, b, p in s["parts"]]
        names += s["name"].encode() + b"\0"
    W.write(os.path.join(a.out, name + ".gltf"))
    open(os.path.join(a.out, name + ".tree"), "wb").write(b"MTRE" + struct.pack("<5I", VERSION, len(head), len(pieces), len(parts), len(names)) + b"".join(head + pieces + parts) + names)
    print(f"{name}: {len(head)} shapes, {len(pieces)} pieces, {len(parts)} branches set, {len(W.meshes)} meshes, {len(W.blob) >> 20} MiB")


if __name__ == "__main__":
    main()
