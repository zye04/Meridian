# /// script
# dependencies = ["numpy", "scipy"]
# ///
"""Lighter versions of a tree for far away: far-levels.py TREE.gltf OUT.gltf TRIANGLES... [--from MESH] [--truth MESH] [--keep N]

TREE's meshes are one tree, ever simpler. After the first N (all, if not said) come as many more as TRIANGLES are given. Each is made
from the mesh MESH (default: the last but one kept): its triangles, needles or leaves, are gathered into clumps, and one triangle
stands for each clump: as wide in every direction as what it stands for, and facing the way one of them faces, so that all of them
together meet the light as the tree does. How large they are is set so that the tree covers as much as the mesh --truth (default: the
first). A clump has no needles that shade each other, so it would be too light: each level has a material of its own that sends back
and lets through so much less.

Prints the marks of docs/designs/forest.md: what a level covers and how light it is against that mesh, seen from
ten sides, some from above, with the sun behind the eye, beside it and in front, and by the light of the sky. Needs a C compiler.
"""
import argparse, copy, ctypes, json, math, os, subprocess, tempfile
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from scipy.spatial import cKDTree

RASTER = r"""
#include <math.h>
// Triangles (3 x 3 floats each) seen along -z from above: the nearest one of each pixel, and how deep it lies.
void raster(const float *t, int n, int w, int h, float *depth, int *which) {
  for (int k = 0; k < w * h; k++) { depth[k] = -1e30f; which[k] = -1; }
  for (int k = 0; k < n; k++, t += 9) {
    float area = (t[3] - t[0]) * (t[7] - t[1]) - (t[6] - t[0]) * (t[4] - t[1]);
    if (fabsf(area) < 1e-12f) continue;
    int x0 = (int)fmaxf(0, floorf(fminf(t[0], fminf(t[3], t[6])))), x1 = (int)fminf(w - 1, ceilf(fmaxf(t[0], fmaxf(t[3], t[6]))));
    int y0 = (int)fmaxf(0, floorf(fminf(t[1], fminf(t[4], t[7])))), y1 = (int)fminf(h - 1, ceilf(fmaxf(t[1], fmaxf(t[4], t[7]))));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
      float px = x + .5f, py = y + .5f;
      float b = ((px - t[0]) * (t[7] - t[1]) - (t[6] - t[0]) * (py - t[1])) / area, c = ((t[3] - t[0]) * (py - t[1]) - (px - t[0]) * (t[4] - t[1])) / area;
      if (b < 0 || c < 0 || b + c > 1) continue;
      float z = t[2] + b * (t[5] - t[2]) + c * (t[8] - t[2]);
      if (z > depth[y * w + x]) { depth[y * w + x] = z; which[y * w + x] = k; }
    }
  }
}
"""


def compiler():
    folder = tempfile.mkdtemp()
    open(folder + "/r.c", "w").write(RASTER)
    subprocess.check_call(["cc", "-O3", "-march=native", "-ffast-math", "-shared", "-fPIC", folder + "/r.c", "-o", folder + "/r.so", "-lm"])
    return ctypes.CDLL(folder + "/r.so")


def frame(towards):
    z = towards / np.linalg.norm(towards)
    x = np.cross([0, 1, 0] if abs(z[1]) < 0.99 else [1, 0, 0], z)
    x /= np.linalg.norm(x)
    return np.stack([x, np.cross(z, x), z])


class Eye:
    """Looks at triangles from one side, `cell` metres a pixel."""

    def __init__(self, lib, towards, reach, cell):
        self.lib, self.M, self.n, self.cell = lib, frame(np.asarray(towards, float)), int(2 * reach / cell), cell

    def pixels(self, points):
        p = points @ self.M.T / self.cell
        p[..., :2] += self.n / 2
        return p

    def look(self, tri):
        p = np.ascontiguousarray(self.pixels(tri), np.float32)
        depth, which = np.empty((self.n, self.n), np.float32), np.empty((self.n, self.n), np.int32)
        ptr = lambda a: a.ctypes.data_as(ctypes.c_void_p)
        self.lib.raster(ptr(p), len(p), self.n, self.n, ptr(depth), ptr(which))
        return depth, which


THROUGH = 0.35  # what a needle or leaf lets through against what it sends back
SKY = 0.5       # how much the light of the whole sky counts beside the sun's: by day a fifth of it, in shade all of it
FINE = 0.007    # m a pixel. Needles shade one another over a centimetre or two: seen coarser, the full tree is too light


def suns():
    """Where light comes from: the sun at eight places round about and at two heights, and the sky in as many pieces."""
    at = lambda turn, up: np.array([math.sin(turn) * math.cos(up), math.sin(up), math.cos(turn) * math.cos(up)])
    return [at(k * math.pi / 4 + 0.2, 0.75 if k % 2 else 0.4) for k in range(8)], [at(k * 2.4, math.asin((k + 0.5) / 12)) for k in range(12)]


def judge(lib, tri, centre, reach, cell=FINE):
    """Seen from ten sides, the light on what is seen, of the sun behind the eye, beside, in front, and of the sky: rows of
    (area covered, sent back x 4, let through x 4) in m2 of a white tree."""
    tri = tri - centre
    normal = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-20)
    n = int(2 * reach / cell)
    sun, sky = suns()
    with ThreadPoolExecutor(5) as some:  # the C part lets others run
        lights = list(some.map(lambda d: (Eye(lib, d, reach, cell),) + Eye(lib, d, reach, cell).look(tri), sun + sky))
    sides = [(math.sin(a), 0, math.cos(a)) for a in np.arange(6) * math.pi / 3] + [(math.sin(a), 0.8, math.cos(a)) for a in (0.4, 2.5, 4.6)] + [(0, 1, 0.001)]

    def one(side):
        depth, which = Eye(lib, side, reach, cell).look(tri)
        at = np.argwhere(which >= 0)
        area = len(at) * cell**2
        at = at[np.random.default_rng(1).choice(len(at), min(len(at), 150000), replace=False)]
        own = which[at[:, 0], at[:, 1]]
        eye = frame(np.asarray(side, float))
        place = np.c_[(at[:, 1] + 0.5 - n / 2), (at[:, 0] + 0.5 - n / 2), depth[at[:, 0], at[:, 1]]] * cell @ eye
        facing = normal[own] * np.sign(normal[own] @ eye[2])[:, None]
        out = np.zeros((2, 4))
        for k, (d, (from_there, first, nearest)) in enumerate(zip(sun + sky, lights)):
            q = from_there.pixels(place)
            i, j = q[:, 0].astype(int).clip(0, n - 1), q[:, 1].astype(int).clip(0, n - 1)
            falls = ((nearest[j, i] == own) | (first[j, i] < q[:, 2] + 1.5)) * (facing @ d)
            if k < len(sun):
                level = d[[0, 2]] / np.linalg.norm(d[[0, 2]]) @ (np.asarray(side)[[0, 2]] / max(np.linalg.norm(np.asarray(side)[[0, 2]]), 1e-9))
                where = 0 if level > 0.5 else 2 if level < -0.5 else 1
            else:
                where = 3
            out[:, where] += np.maximum(falls, 0).mean(), np.maximum(-falls, 0).mean()
        out /= np.array([sum(1 for d in sun if (0 if (l := d[[0, 2]] / np.linalg.norm(d[[0, 2]]) @ (np.asarray(side)[[0, 2]] / max(np.linalg.norm(np.asarray(side)[[0, 2]]), 1e-9))) > 0.5 else 2 if l < -0.5 else 1) == w) or 1 for w in range(3)] + [len(sky)])
        return np.r_[area, area * out[0], area * out[1]]

    with ThreadPoolExecutor(5) as some:
        return np.array(list(some.map(one, sides)))


def clumps(tri, uv, count, rng):
    """Which clump each triangle is in: k-means over their middles, by area."""
    area = 0.5 * np.linalg.norm(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), axis=1)
    middle = tri.mean(1)
    centres = middle[rng.choice(len(tri), count, replace=False, p=area / area.sum())]
    for _ in range(12):
        near = cKDTree(centres).query(middle, workers=4)[1]
        weight = np.bincount(near, area, count)
        moved = np.stack([np.bincount(near, area * middle[:, k], count) for k in range(3)], 1) / np.maximum(weight, 1e-12)[:, None]
        centres = np.where(weight[:, None] > 0, moved, centres)
    return near, area


def gather(tri, uv, count, rng):
    near, area = clumps(tri, uv, count, rng)
    order = np.argsort(near, kind="stable")
    starts = np.searchsorted(near[order], np.arange(count + 1))
    normal = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-20)
    middles, arms, pictures = [], [], []
    for k in range(count):
        own = order[starts[k] : starts[k + 1]]
        if not len(own):
            continue
        w = area[own] / area[own].sum()
        p = tri[own].reshape(-1, 3)
        pw = np.repeat(w, 3) / 3
        c = pw @ p
        one = rng.choice(own, p=w)
        n = normal[one]
        # The clump's spread, flattened onto the plane of the one that lends its face.
        flat = (p - c) - ((p - c) @ n)[:, None] * n
        value, axis = np.linalg.eigh((flat * pw[:, None]).T @ flat)
        s = np.sqrt(np.maximum(value, 0))
        angle = rng.uniform(0, 2 * math.pi) + np.arange(3) * 2 * math.pi / 3
        middles.append(c)
        arms.append(math.sqrt(8) * (np.cos(angle)[:, None] * s[2] * axis[:, 2] + np.sin(angle)[:, None] * s[1] * axis[:, 1]))
        pictures.append(np.repeat(uv[one].mean(0)[None], 3, 0))
    return np.array(middles), np.array(arms), np.array(pictures)


def read(G, blob, mesh):
    p = G["meshes"][mesh]["primitives"][0]

    def of(i, kind, width):
        a = G["accessors"][i]
        v = G["bufferViews"][a["bufferView"]]
        return np.frombuffer(blob, kind, a["count"] * width, v.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, width)

    index = of(p["indices"], {5125: "<u4", 5123: "<u2"}[G["accessors"][p["indices"]]["componentType"]], 1)[:, 0]
    return of(p["attributes"]["POSITION"], "<f4", 3)[index].reshape(-1, 3, 3).astype(float), of(p["attributes"]["TEXCOORD_0"], "<f4", 2)[index].reshape(-1, 3, 2)


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("tree"), a.add_argument("out"), a.add_argument("triangles", type=int, nargs="+"), a.add_argument("--from", type=int, dest="source"), a.add_argument("--truth", type=int, default=0), a.add_argument("--keep", type=int), a.add_argument("--only-new", action="store_true", help="don't judge the levels it has")
    a = a.parse_args()
    G = json.load(open(a.tree))
    blob = open(os.path.join(os.path.dirname(a.tree), G["buffers"][0]["uri"]), "rb").read()
    keep = a.keep or len(G["meshes"])
    source = a.source if a.source is not None else max(keep - 1, 0)
    finest, _ = read(G, blob, a.truth)
    low, high = finest.reshape(-1, 3).min(0), finest.reshape(-1, 3).max(0)
    centre, reach = 0.5 * (low + high), 0.55 * float(np.linalg.norm(high - low))
    lib, rng = compiler(), np.random.default_rng(1)
    truth = judge(lib, finest, centre, reach)
    few = ((0, 0, 1), (1, 0, 0), (0.7, 0, 0.7), (0.7, 0, -0.7), (0.5, 1, 0.5), (0, 1, 0.001))
    covered = lambda t: sum(np.count_nonzero(Eye(lib, side, reach, 0.04).look(t - centre)[1] >= 0) for side in few)
    goal = covered(finest)
    weight = np.array([1, 1, 1, SKY])
    back, on = lambda t: t[:, 1:5].sum(0), lambda t: t[:, 5:9].sum(0)

    def marks(name, t, own=None):
        """`own`: whether it gets a material of its own; returns what that has to send back and let through."""
        got = judge(lib, t, centre, reach)
        less = ((weight * back(truth)).sum() / (weight * back(got)).sum(), (weight * on(truth)).sum() / (weight * on(got)).sum()) if own else (1.0, 1.0)
        cover, each = got[:, 0].sum() / truth[:, 0].sum(), got[:, 0] / truth[:, 0]
        light = (less[0] * back(got) + less[1] * THROUGH * on(got)) / (back(truth) + THROUGH * on(truth)) / cover
        print(f"{name}: {len(t)} triangles, covers {cover:.3f} (by side {each.min():.2f} to {each.max():.2f}), light with the sun behind the eye, beside, in front: {light[0]:.2f} {light[1]:.2f} {light[2]:.2f}, of the sky {light[3]:.2f}" + (f"; sends back {less[0]:.2f}, lets through {less[1]:.2f}" if own else ""), flush=True)
        return less

    for k in range(len(G["meshes"])):
        if k != a.truth and not a.only_new:
            marks(f"mesh {k}, as it was", read(G, blob, k)[0])
    tri, uv = read(G, blob, source)
    made = []
    for count in a.triangles:
        middles, arms, pictures = gather(tri, uv, count, rng)
        size = 0.8
        for _ in range(8):  # until it covers as much as the tree
            size *= (goal / covered(middles[:, None] + size * arms)) ** 0.7
        t = middles[:, None] + size * arms
        made.append((t, pictures, marks(f"mesh {keep + len(made)}, clumps {size:.2f} times their spread", t, True)))
    # Only what stays, and the new ones after it.
    G["meshes"] = G["meshes"][:keep]
    kept = bytearray()
    views, accessors = [], []
    for mesh in G["meshes"]:
        for p in mesh["primitives"]:
            for holder, key in [(p["attributes"], k) for k in p["attributes"]] + [(p, "indices")]:
                accessor = dict(G["accessors"][holder[key]])
                view = dict(G["bufferViews"][accessor["bufferView"]])
                start = view.get("byteOffset", 0)
                view["byteOffset"] = len(kept)
                kept += blob[start : start + view["byteLength"]]
                accessor["bufferView"] = len(views)
                views.append(view)
                holder[key] = len(accessors)
                accessors.append(accessor)
    blob, G["bufferViews"], G["accessors"] = kept, views, accessors
    G["nodes"] = [n for n in G["nodes"] if n.get("mesh", 0) < keep]
    G["materials"] = G["materials"][:1]
    for level, (t, pictures, less) in enumerate(made, keep):
        own = copy.deepcopy(G["materials"][0])
        own["name"] = f"level {level}"
        colour = own.setdefault("pbrMetallicRoughness", {})
        colour["baseColorFactor"] = [round(c * less[0], 4) for c in colour.get("baseColorFactor", [1, 1, 1, 1])[:3]] + [1]
        through = own.get("extensions", {}).get("KHR_materials_diffuse_transmission")
        if through:
            through["diffuseTransmissionColorFactor"] = [round(c * less[1], 4) for c in through.get("diffuseTransmissionColorFactor", [1, 1, 1])]
        G["materials"].append(own)
        normal = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        normal /= np.linalg.norm(normal, axis=1, keepdims=True)
        lists = [(t.reshape(-1, 3), "<f4", "VEC3", 5126, 34962), (np.repeat(normal, 3, 0), "<f4", "VEC3", 5126, 34962), (pictures.reshape(-1, 2), "<f4", "VEC2", 5126, 34962), (np.arange(3 * len(t)), "<u4", "SCALAR", 5125, 34963)]
        at = []
        for values, kind, shape, component, target in lists:
            data = values.astype(kind)
            G["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": data.nbytes, "target": target})
            blob.extend(data.tobytes())
            entry = {"bufferView": len(G["bufferViews"]) - 1, "componentType": component, "count": len(data), "type": shape}
            if not at:
                entry["min"], entry["max"] = data.min(0).tolist(), data.max(0).tolist()
            G["accessors"].append(entry)
            at.append(len(G["accessors"]) - 1)
        G["meshes"].append({"name": f"level {level}", "primitives": [{"attributes": {"POSITION": at[0], "NORMAL": at[1], "TEXCOORD_0": at[2]}, "indices": at[3], "material": len(G["materials"]) - 1}]})
        G["nodes"].append({"mesh": level, "name": f"level {level}"})
    G["scenes"] = [{"nodes": list(range(len(G["nodes"])))}]
    name = os.path.splitext(os.path.basename(a.out))[0]
    G["buffers"] = [{"uri": name + ".bin", "byteLength": len(blob)}]
    open(os.path.join(os.path.dirname(a.out), name + ".bin"), "wb").write(blob)
    json.dump(G, open(a.out, "w"))
