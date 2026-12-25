"""What the tree tools share: triangles seen from far away (a small rasterizer in C), and glTF files in and out."""
import ctypes, json, math, os, subprocess, tempfile
import numpy as np

RASTER = r"""
#include <math.h>
#include <string.h>
#define MIN3(a, b, c) fminf(a, fminf(b, c))
#define MAX3(a, b, c) fmaxf(a, fmaxf(b, c))
// Triangles (3 x 3 floats each, x and y in pixels, z towards the eye): the nearest one of each pixel, and how near.
static void one(const float *t, int name, int w, int h, float *near_, int *which) {
  float area = (t[3] - t[0]) * (t[7] - t[1]) - (t[6] - t[0]) * (t[4] - t[1]);
  if (fabsf(area) < 1e-9f) return;
  int x0 = (int)fmaxf(0, ceilf(MIN3(t[0], t[3], t[6]) - .5f)), x1 = (int)fminf(w - 1, floorf(MAX3(t[0], t[3], t[6]) - .5f));
  int y0 = (int)fmaxf(0, ceilf(MIN3(t[1], t[4], t[7]) - .5f)), y1 = (int)fminf(h - 1, floorf(MAX3(t[1], t[4], t[7]) - .5f));
  float over = 1 / area;
  for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
    float px = x + .5f - t[0], py = y + .5f - t[1];
    float b = (px * (t[7] - t[1]) - (t[6] - t[0]) * py) * over, c = ((t[3] - t[0]) * py - px * (t[4] - t[1])) * over;
    if (b < 0 || c < 0 || b + c > 1) continue;
    float z = t[2] + b * (t[5] - t[2]) + c * (t[8] - t[2]);
    if (z > near_[y * w + x]) { near_[y * w + x] = z; which[y * w + x] = name; }
  }
}
void clear(int n, float *near_, int *which) { for (int k = 0; k < n; k++) { near_[k] = -1e30f; which[k] = -1; } }
void raster(const float *t, int n, int w, int h, float *near_, int *which) { for (int k = 0; k < n; k++) one(t + 9 * k, k, w, h, near_, which); }
// The same of `n` triangles each set `sets` times by a matrix (3 x 4, to pixels); `names`: what the first triangle of each set is called.
void raster_sets(const float *t, int n, const float *m, const int *names, int sets, int w, int h, float *near_, int *which) {
  for (int s = 0; s < sets; s++, m += 12) for (int k = 0; k < n; k++) {
    float p[9];
    for (int c = 0; c < 3; c++) { const float *v = t + 9 * k + 3 * c; for (int r = 0; r < 3; r++) p[3 * c + r] = m[4 * r] * v[0] + m[4 * r + 1] * v[1] + m[4 * r + 2] * v[2] + m[4 * r + 3]; }
    if (MAX3(p[0], p[3], p[6]) < 0 || MIN3(p[0], p[3], p[6]) > w || MAX3(p[1], p[4], p[7]) < 0 || MIN3(p[1], p[4], p[7]) > h) continue;
    one(p, names[s] + k, w, h, near_, which);
  }
}
"""
_lib = None


def lib():
    global _lib
    if _lib is None:
        folder = tempfile.mkdtemp()
        open(folder + "/r.c", "w").write(RASTER)
        subprocess.check_call(["cc", "-O3", "-march=native", "-ffast-math", "-shared", "-fPIC", folder + "/r.c", "-o", folder + "/r.so", "-lm"])
        _lib = ctypes.CDLL(folder + "/r.so")
    return _lib


pointer = lambda a: a.ctypes.data_as(ctypes.c_void_p)
unit = lambda v: v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-20)


def frame(towards):
    """Right, up and `towards` as rows."""
    z = unit(np.asarray(towards, float))
    x = unit(np.cross([0, 1, 0] if abs(z[1]) < 0.99 else [1, 0, 0], z))
    return np.stack([x, np.cross(z, x), z])


def normals(tri):
    return unit(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]))


class Things:
    """Triangles, or a few meshes set many times (matrices 3 x 4): what an eye far away looks at. A mesh may bring normals of its
    own, one a triangle: those of the relief in a card's picture."""

    def __init__(self, tri=None, sets=()):
        self.loose = None if tri is None else np.ascontiguousarray(tri, np.float32)
        self.sets = [(np.ascontiguousarray(s[0], np.float32), np.asarray(s[1], float).reshape(-1, 3, 4)) for s in sets if len(s[1])]
        self.own = [normals(s[0].astype(float)) if len(s) < 3 else s[2] for s in sets if len(s[1])]
        self.count = 0 if tri is None else len(tri)
        self.names = []
        for t, m in self.sets:
            self.names.append(self.count + np.arange(len(m), dtype=np.int64) * len(t))
            self.count += len(t) * len(m)
        assert self.count < 2**31

    def look(self, towards, middle, cell, n):
        """From the side `towards`, n x n pixels of `cell` metres about `middle`: how near (pixels), and which."""
        M = frame(towards)
        near, which = np.empty((n, n), np.float32), np.empty((n, n), np.int32)
        c = lib()
        c.clear(n * n, pointer(near), pointer(which))
        shift = np.array([n / 2, n / 2, 0]) - M @ middle / cell
        if self.loose is not None:
            p = np.ascontiguousarray((self.loose @ M.T.astype(np.float32)) / cell + shift, np.float32)
            c.raster(pointer(p), len(p), n, n, pointer(near), pointer(which))
        for (t, m), names in zip(self.sets, self.names):
            q = np.empty((len(m), 3, 4))
            q[:, :, :3] = M @ m[:, :, :3] / cell
            q[:, :, 3] = m[:, :, 3] @ M.T / cell + shift
            q, k = np.ascontiguousarray(q, np.float32), names.astype(np.int32)
            c.raster_sets(pointer(t), len(t), pointer(q), pointer(k), len(m), n, n, pointer(near), pointer(which))
        return near, which

    def facing(self, which):
        """The normals of the triangles of these names."""
        out = np.zeros((len(which), 3))
        if self.loose is not None:
            own = which < len(self.loose)
            out[own] = normals(self.loose[which[own]].astype(float))
        for (t, m), names, n in zip(self.sets, self.names, self.own):
            own = (which >= names[0]) & (which < names[-1] + len(t))
            s, k = np.divmod(which[own] - names[0], len(t))
            out[own] = unit(np.einsum("nij,nj->ni", m[s, :, :3], n[k]))
        return out


def read_gltf(path):
    G = json.load(open(path))
    return G, open(os.path.join(os.path.dirname(path), G["buffers"][0]["uri"]), "rb").read()


def primitive(G, blob, mesh):
    """Positions, normals and picture places (triangles x 3), and the material."""
    p = G["meshes"][mesh]["primitives"][0]

    def of(i, kind, width):
        a = G["accessors"][i]
        v = G["bufferViews"][a["bufferView"]]
        return np.frombuffer(blob, kind, a["count"] * width, v.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, width)

    index = of(p["indices"], {5125: "<u4", 5123: "<u2"}[G["accessors"][p["indices"]]["componentType"]], 1)[:, 0]
    at = p["attributes"]
    return of(at["POSITION"], "<f4", 3)[index].reshape(-1, 3, 3), of(at["NORMAL"], "<f4", 3)[index].reshape(-1, 3, 3), of(at["TEXCOORD_0"], "<f4", 2)[index].reshape(-1, 3, 2), p.get("material", 0)


class Writer:
    """A glTF with one buffer beside it."""

    def __init__(self):
        self.blob, self.views, self.accessors, self.meshes, self.materials, self.images = bytearray(), [], [], [], [], []

    def mesh(self, name, p, n, uv, index, material):
        at = []
        for values, kind, shape, component, target in ((p, "<f4", "VEC3", 5126, 34962), (n, "<f4", "VEC3", 5126, 34962), (uv, "<f4", "VEC2", 5126, 34962), (index, "<u4", "SCALAR", 5125, 34963)):
            data = np.ascontiguousarray(values, kind)
            data = data.reshape(-1) if shape == "SCALAR" else data.reshape(-1, 3 if shape == "VEC3" else 2)
            self.views.append({"buffer": 0, "byteOffset": len(self.blob), "byteLength": data.nbytes, "target": target})
            self.blob += data.tobytes()
            entry = {"bufferView": len(self.views) - 1, "componentType": component, "count": len(data), "type": shape}
            if not at:
                entry["min"], entry["max"] = data.min(0).tolist(), data.max(0).tolist()
            self.accessors.append(entry)
            at.append(len(self.accessors) - 1)
        self.meshes.append({"name": name, "primitives": [{"attributes": {"POSITION": at[0], "NORMAL": at[1], "TEXCOORD_0": at[2]}, "indices": at[3], "material": material}]})
        return len(self.meshes) - 1

    def picture(self, name):
        if name not in self.images:
            self.images.append(name)
        return {"index": self.images.index(name)}

    def write(self, path):
        name = os.path.splitext(os.path.basename(path))[0]
        open(os.path.join(os.path.dirname(path), name + ".bin"), "wb").write(self.blob)
        json.dump({"asset": {"version": "2.0", "generator": "meridian tools/trees"}, "extensionsUsed": ["KHR_texture_basisu", "KHR_materials_diffuse_transmission"], "extensionsRequired": ["KHR_texture_basisu"],
                   "buffers": [{"uri": name + ".bin", "byteLength": len(self.blob)}], "bufferViews": self.views, "accessors": self.accessors, "meshes": self.meshes, "materials": self.materials,
                   "images": [{"uri": i, "mimeType": "image/ktx2"} for i in self.images], "textures": [{"extensions": {"KHR_texture_basisu": {"source": k}}} for k in range(len(self.images))],
                   "nodes": [{"mesh": k, "name": m["name"]} for k, m in enumerate(self.meshes)], "scenes": [{"nodes": list(range(len(self.meshes)))}], "scene": 0}, open(path, "w"))
