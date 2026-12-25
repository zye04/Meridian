# /// script
# dependencies = ["numpy", "scipy", "pillow"]
# ///
"""A plant of thin blades and leaves, made for every distance: make-plant.py PLANT.json OUT.gltf

A blade thinner than a pixel can't be drawn, only flicker. So each level has fewer and broader ones, laid along the real blades, that
cover as much and send back and let through as much light; the engine takes a level once a pixel is as wide as its blades
(`blades` in content/kinds). They are plain triangles without a cut-out picture: rays go through them faster, too.

PLANT.json: `model`: the plant as `meridian-cook` left it; `picture`: its colour with what is there in the alpha (.png); `shapes`: each of
some of its nodes together (name, turned by degrees, x and z in m, how large); `blades`: how broad they are in each level, the first as it is, m; `long`: how many
times as long as broad a blade or leaf is; `through`: the share of light
that goes through a leaf; `tint`: times the picture's colour; `outline`: 0 to 1, how uneven a shape's rim gets, as blades there are left out;
`tall`: times as tall, its blades staying as broad (1); `least`: no level has fewer blades (14); `without`: a part of the picture (from u and v, to u and v) and the share of what
has it that is left out, such as berries; `only`: for each shape, x, z and how wide, m: only the blades with their foot there, for a small tuft out of a large one.
"""
import json, math, os, sys
import numpy as np
from PIL import Image
from scipy import ndimage as nd
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "trees"))
from judge import judge, marks
from wood import Things, Writer, normals, read_gltf, unit

STEP = 0.0016  # m: so fine is the plant looked at


def ways(there):
    """Which way blades run in the picture, at a quarter of its size: x and y of a direction."""
    small = there[::2, ::2].astype(np.float32)
    small = nd.gaussian_filter(small, 2.0)[::2, ::2]
    gy, gx = np.gradient(small)
    a, b, c = (nd.gaussian_filter(v, 3.0) for v in (gx * gx, gx * gy, gy * gy))
    angle = 0.5 * np.arctan2(2 * b, a - c) + math.pi / 2  # across the strongest change
    return np.stack([np.cos(angle), np.sin(angle)], -1)


def points(P, N, U, there, way):
    """What is there of a mesh, as small squares: place, normal, place in the picture, which way the blade runs, area."""
    e1, e2, u1, u2 = P[:, 1] - P[:, 0], P[:, 2] - P[:, 0], U[:, 1] - U[:, 0], U[:, 2] - U[:, 0]
    area = 0.5 * np.linalg.norm(np.cross(e1, e2), axis=1)
    rng = np.random.default_rng(2)
    each = area / STEP**2
    count = np.floor(each + rng.random(len(each))).astype(int)
    t = np.repeat(np.arange(len(P)), count)
    a, b = rng.random((2, len(t)))
    over = a + b > 1
    a[over], b[over] = 1 - a[over], 1 - b[over]
    uv = U[t, 0] + a[:, None] * u1[t] + b[:, None] * u2[t]
    size = there.shape[0]
    x, y = (uv[:, 0] % 1 * size).astype(int).clip(0, size - 1), (uv[:, 1] % 1 * size).astype(int).clip(0, size - 1)
    keep = there[y, x]
    t, a, b, uv, x, y = t[keep], a[keep], b[keep], uv[keep], x[keep], y[keep]
    d = way[y // 4, x // 4]
    det = u1[t, 0] * u2[t, 1] - u1[t, 1] * u2[t, 0]
    det = np.where(np.abs(det) < 1e-12, 1e-12, det)
    along = unit(((d[:, 0] * u2[t, 1] - d[:, 1] * u2[t, 0]) / det)[:, None] * e1[t] + ((d[:, 1] * u1[t, 0] - d[:, 0] * u1[t, 1]) / det)[:, None] * e2[t])
    along *= np.where(along[:, 1] < 0, -1.0, 1.0)[:, None]  # they grow upwards
    face = unit(np.cross(e1, e2))[t]
    n = unit(N[t, 0] * (1 - a - b)[:, None] + N[t, 1] * a[:, None] + N[t, 2] * b[:, None])
    face *= np.sign((face * n).sum(1) + 1e-9)[:, None]
    return P[t, 0] + a[:, None] * e1[t] + b[:, None] * e2[t], face, uv, along


def squares(place, face, along, wide, long_):
    """Two triangles for each: `long_` along the blade, `wide` across, narrower at its upper end."""
    side = unit(np.cross(face, along)) * 0.5 * wide
    up = along * 0.5 * long_
    a, b, c, d = place - side - up, place + side - up, place + 0.45 * side + up, place - 0.45 * side + up
    return a, b, c, d


def strokes(p, face, uv, along, wide, long_, count, rng):
    """`count` broad blades for what is there: one for each clump of it, where and as one of its own runs."""
    # Clumps as long as a blade and as broad: nearness along the way it runs counts for less.
    squeeze = lambda q, d: q - d * (q * d).sum(1)[:, None] * max(1 - wide / long_ * 2, 0)
    some = rng.choice(len(p), min(len(p), 60000), replace=False)
    centres = p[rng.choice(some, count, replace=False)]
    for _ in range(8):
        near = cKDTree(centres).query(p[some])[1]
        n = np.bincount(near, minlength=count)
        moved = np.stack([np.bincount(near, p[some, k], count) for k in range(3)], 1) / np.maximum(n, 1)[:, None]
        centres = np.where(n[:, None] > 0, moved, centres)
    own = cKDTree(p[some]).query(centres)[1]  # a real place on a real blade
    k = some[own]
    return p[k], face[k], uv[k], along[k]


def picked(P, U, I, only, outline, without, rng):
    """The triangles of the blades that stay, blade by blade, and where the middle of their feet is."""
    same, at = np.unique(np.round(P, 4), axis=0, return_inverse=True)
    J = at.ravel()[I]
    count, of = connected_components(coo_matrix((np.ones(2 * len(J)), (np.r_[J[:, 0], J[:, 1]], np.r_[J[:, 1], J[:, 2]])), (len(same), len(same))))
    order = np.lexsort((same[:, 1], of))
    foot = same[order[np.r_[True, np.diff(of[order]) > 0]]][:, [0, 2]]
    keep = np.ones(count, bool)
    if without:
        (u0, v0, u1, v1), share = without
        part, middle = of[J[:, 0]], U[I].mean(1) % 1
        inside = (middle[:, 0] > u0) & (middle[:, 0] < u1) & (middle[:, 1] > v0) & (middle[:, 1] < v1)
        keep &= ~((np.bincount(part, inside, count) > 0.5 * np.bincount(part, minlength=count)) & (rng.random(count) < share))
    if only:
        x, z, wide = only
        keep &= rng.random(count) > np.clip((np.hypot(*(foot - [x, z]).T) / (0.5 * wide) - 0.6) / 0.6, 0, 1)
    elif outline > 0:
        away = foot - foot.mean(0)
        angle, reach = np.arctan2(away[:, 1], away[:, 0]), np.percentile(np.hypot(*away.T), 97)
        lobes = sum(s * np.sin(n * angle + rng.uniform(0, 2 * math.pi)) for n, s in ((2, 0.5), (3, 0.4), (5, 0.3), (8, 0.2)))
        rim = reach * (1 - outline * (0.35 - 0.35 * lobes))
        keep &= rng.random(count) > np.clip((np.hypot(*away.T) / rim - 0.75) / 0.4, 0, 1)
    return I[keep[of[J[:, 0]]]], foot[keep].mean(0)


def main():
    S = json.load(open(sys.argv[1]))
    out = sys.argv[2]
    here = os.path.dirname(os.path.abspath(sys.argv[1]))
    path = lambda p: os.path.normpath(os.path.join(here, os.path.expanduser(p)))
    G, blob = read_gltf(path(S["model"]))
    there = np.asarray(Image.open(path(S["picture"])).split()[3]) > 127
    way = ways(there)
    kind = next(m for m in G["materials"] if "illboard" not in m["name"])
    folder = os.path.relpath(os.path.dirname(path(S["model"])), os.path.dirname(os.path.abspath(out)))
    source = lambda info: os.path.normpath(os.path.join(folder, G["images"][texture(G, info["index"])]["uri"]))
    pbr = kind["pbrMetallicRoughness"]
    W = Writer()
    tint, through = S.get("tint", [1, 1, 1]), S["through"]

    def leaf(back, on, cut):
        colour = W.picture(source(pbr["baseColorTexture"]))
        m = {"name": S["name"], "doubleSided": True, "pbrMetallicRoughness": {"baseColorFactor": [round(back * t, 4) for t in tint] + [1], "baseColorTexture": colour, "metallicFactor": 0, "metallicRoughnessTexture": W.picture(source(pbr["metallicRoughnessTexture"]))},
             "extensions": {"KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": through, "diffuseTransmissionColorTexture": colour, "diffuseTransmissionColorFactor": [round(on * t * f, 4) for t, f in zip(tint, S.get("throughTint", [1, 1, 1]))]}}}
        if cut:
            m.update(alphaMode="MASK", alphaCutoff=0.5, normalTexture=W.picture(source(kind["normalTexture"])))
        W.materials.append(m)
        return len(W.materials) - 1

    whole = leaf(1, 1, True)
    rng = np.random.default_rng(4)
    least = S.get("least", 14)
    for k, shape in enumerate(S["shapes"]):
        name, whole_shape, first = f"shape {k}", [], 0
        for one, turn, x, z, large in shape:
            node = next(n for n in G["nodes"] if n["name"] == one)
            prim = G["meshes"][node["mesh"]]["primitives"][0]
            P0, N0, U0 = (accessor(G, blob, prim["attributes"][a]) for a in ("POSITION", "NORMAL", "TEXCOORD_0"))
            I0 = accessor(G, blob, prim["indices"]).reshape(-1, 3).astype(int)
            P0 = P0 - [0.5 * (P0[:, 0].min() + P0[:, 0].max()), 0, 0.5 * (P0[:, 2].min() + P0[:, 2].max())]
            P0, N0 = P0 * [1, S.get("tall", 1), 1], unit(N0 / [1, S.get("tall", 1), 1])
            c, d = math.cos(math.radians(turn)), math.sin(math.radians(turn))
            about = np.array([[c, 0, d], [0, 1, 0], [-d, 0, c]])
            whole_shape.append((P0 @ about.T * large + [x, 0, z], N0 @ about.T, U0, I0 + first))
            first += len(P0)
        P0, N0, U0, I0 = (np.concatenate(v) for v in zip(*whole_shape))
        only, outline, without = S.get("only", [None] * len(S["shapes"]))[k], S.get("outline", 0), S.get("without")
        if only or outline > 0 or without:
            I0, middle = picked(P0, U0, I0, only, outline, without, rng)
            stays, I0 = np.unique(I0, return_inverse=True)
            P0, N0, U0, I0 = P0[stays] - [middle[0], 0, middle[1]], N0[stays], U0[stays], I0.reshape(-1, 3)
        W.mesh(name, P0, N0, U0, I0, whole)
        p, face, uv, along = points(P0[I0], N0[I0], U0[I0], there, way)
        a, b, c, d = squares(p, face, along, STEP * 1.18, STEP * 1.18)  # their taper taken into account
        full = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
        low, high = p.min(0), p.max(0)
        middle, reach = 0.5 * (low + high), 0.55 * float(np.linalg.norm(high - low))
        facing = np.concatenate([face, face])
        same = np.eye(3, 4)[None]
        truth = judge(Things(np.zeros((0, 3, 3)), [(full.astype(np.float32), same, facing)]), middle, reach, cell=0.0016)
        # How broad the blades are now: what is there, over how long it is.
        print(f"{name}: {len(I0)} triangles, {len(p) * STEP**2:.2f} m2 of leaf, {high[0] - low[0]:.2f} x {high[1] - low[1]:.2f} x {high[2] - low[2]:.2f} m", flush=True)
        for wide in S["blades"][1:]:
            goal = truth[:, 0].sum()
            long_ = min(S.get("long", 9) * wide, 0.16)
            count = 0.8 * len(p) * STEP**2 / (0.72 * wide * long_)
            for _ in range(3):  # as many as cover it at the width they are to have
                n = int(np.clip(count, least, 9000))
                q, f, u, l = strokes(p, face, uv, along, wide, long_, n, rng)
                size = 1.0
                for _ in range(4):
                    a, b, c, d = squares(q, f, l, wide * size, long_)
                    tri = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
                    got = judge(Things(tri), middle, reach, cell=0.004, rays=2000)
                    size *= (goal / got[:, 0].sum()) ** 0.8
                if 0.88 < size < 1.15 or n == least:
                    break
                count = n * size
            count = n
            less, text = marks(truth, judge(Things(tri), middle, reach, cell=0.0016), True)
            print(f"   {count} blades of {1000 * wide * size:.0f} mm: {text}", flush=True)
            V = np.stack([a, b, c, d], 1).reshape(-1, 3)
            quad = np.arange(count)[:, None] * 4 + np.array([0, 2, 1, 0, 3, 2])  # wound as they face
            round_ = unit(np.repeat(f, 4, 0))
            W.mesh(f"{name} {wide}", V, round_, np.repeat(u, 4, 0), quad.reshape(-1, 3), leaf(*less, False))
    W.write(out)
    print(out, len(W.meshes), "meshes", len(W.blob) >> 10, "KiB")


def texture(G, k):
    t = G["textures"][k]
    return t.get("source", t.get("extensions", {}).get("KHR_texture_basisu", {}).get("source"))


def accessor(G, blob, k):
    a = G["accessors"][k]
    v = G["bufferViews"][a["bufferView"]]
    kind = {5126: "<f4", 5125: "<u4", 5123: "<u2"}[a["componentType"]]
    n = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
    step = v.get("byteStride", np.dtype(kind).itemsize * n)
    at = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    raw = np.frombuffer(blob, np.uint8)[at : at + step * (a["count"] - 1) + np.dtype(kind).itemsize * n]
    out = raw[np.arange(a["count"])[:, None] * step + np.arange(np.dtype(kind).itemsize * n)].copy().view(kind)
    return out.reshape(a["count"], n)[:, 0] if n == 1 else out.reshape(a["count"], n).astype(float)


if __name__ == "__main__":
    main()
