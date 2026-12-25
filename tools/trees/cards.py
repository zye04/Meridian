"""Real branches as small pictures of themselves: from some metres off nobody can tell. Each is gathered into clumps, each clump
flattened onto two cards that cross along it: what lies flat goes on the one, what stands up on the other. The pictures keep every
needle's colour, the way it faces and the light that shines through it."""
import math
import numpy as np
from scipy import ndimage as nd
from scipy.spatial import cKDTree
from wood import Things, frame, lib, normals, pointer, unit

TEXEL = 0.0015  # m
CELL = 3        # texels: opacity maps are about so coarse; whether there is something is right for such a cell
MORE = 1.12     # so much more of a card is there than its needles cover: flat on it, they hide one another more than in the round
LOOK = 2        # texels: so fine is what the cards are judged by
SHADE = 6       # texels: over so much needles shade one another
STROKE = 7      # texels to each side: how long the strokes are that a card is made of, as the needles point


def srgb_to_linear(a):
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(a):
    a = np.clip(a, 0, 1)
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055)


class Atlas:
    """Pictures side by side, in rows."""

    def __init__(self, size):
        self.size, self.x, self.y, self.high = size, 0, 0, 0
        self.colour, self.through, self.normal, self.orm = (np.zeros((size, size, 3), np.float32) for _ in range(4))
        self.alpha = np.zeros((size, size), np.float32)
        self.normal[..., 2] = 1
        self.orm[...] = (1, 0.8, 0)

    def place(self, h, w):
        gap = 6
        if self.x + w + gap > self.size:
            self.x, self.y, self.high = 0, self.y + self.high, 0
        if self.y + h + gap > self.size:
            raise RuntimeError("the cards don't fit into their picture: make it larger")
        at = (self.y + gap // 2, self.x + gap // 2)
        self.x += w + gap
        self.high = max(self.high, h + gap)
        return at


def clumps(tri, count, rng):
    area = 0.5 * np.linalg.norm(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), axis=1)
    middle = tri.mean(1)
    some = np.unique(rng.choice(len(tri), 30000, p=area / area.sum()))
    centres = middle[rng.choice(some, count, replace=False)]
    for _ in range(25):
        near = cKDTree(centres).query(middle[some])[1]
        centres = np.stack([middle[some][near == k].mean(0) if (near == k).any() else centres[k] for k in range(count)])
    return cKDTree(centres).query(middle)[1], area


def bake(atlas, tri, normal, uv, pictures, count, rng):
    """The cards of one branch: corners (cards x 4 x 3), their normals and places in the atlas; then what is left of them where their
    picture has something, as triangles with the relief's normals, to judge them by. `pictures`: linear colour, light let through and orm of the branch's own."""
    own, area = clumps(tri, count, rng)
    area = np.maximum(area, 1e-12)
    corners, facing, places, cells, reliefs = [], [], [], [], []
    whole = np.cov(tri.mean(1).T, aweights=area)
    for k in range(count):
        t, n, u, a = tri[own == k], normal[own == k], uv[own == k], area[own == k]
        if len(t) < 20:
            continue
        middle = (t.mean(1) * a[:, None]).sum(0) / a.sum()
        value, axis = np.linalg.eigh(np.cov(t.mean(1).T, aweights=a) + 1e-3 * whole)
        along, flat, up = axis[:, 2], axis[:, 1], axis[:, 0]
        # Longest edge: the way a needle points. It lies in the card that it is more parallel to.
        edges = np.stack([t[:, 1] - t[:, 0], t[:, 2] - t[:, 1], t[:, 0] - t[:, 2]], 1)
        long = edges[np.arange(len(t)), np.linalg.norm(edges, axis=2).argmax(1)]
        stands = np.abs(long @ up) > np.abs(long @ flat)
        for which, side, face in ((~stands, flat, up), (stands, up, flat)):
            if a[which].sum() < 0.02 * a.sum():
                continue
            M = np.stack([along, side, np.cross(along, side)])
            p = (t[which] - middle) @ M.T
            low, high = np.percentile(p[..., :2].reshape(-1, 2), [0.3, 99.7], axis=0)
            w, h = (int(v) for v in np.ceil((high - low) / TEXEL) + 2)
            fine = 4  # samples a texel, each way
            q = p.copy()
            q[..., :2] = (p[..., :2] - low) / TEXEL * fine + fine
            q[..., 2] /= TEXEL
            near, seen = np.empty((h * fine, w * fine), np.float32), np.empty((h * fine, w * fine), np.int32)
            c = lib()
            c.clear(near.size, pointer(near), pointer(seen))
            c.raster(pointer(np.ascontiguousarray(q, np.float32)), len(q), w * fine, h * fine, pointer(near), pointer(seen))
            hit = seen >= 0
            name = np.maximum(seen, 0)
            at = u[which][name].mean(2)  # one colour a triangle: needles are narrower than a texel
            size = pictures[0].shape
            y, x = (at[..., 1] % 1 * size[0]).astype(int).clip(0, size[0] - 1), (at[..., 0] % 1 * size[1]).astype(int).clip(0, size[1] - 1)
            to = n[which].mean(1)[name] @ M.T
            to = unit(np.where(to[..., 2:] < 0, -to, to))
            mean = lambda v: np.stack([(v[..., i] * hit).reshape(h, fine, w, fine).sum((1, 3)) for i in range(3)], -1) / np.maximum(hit.reshape(h, fine, w, fine).sum((1, 3)), 1)[..., None]
            cover = hit.reshape(h, fine, w, fine).mean((1, 3))
            y0, x0 = atlas.place(h, w)
            here = (slice(y0, y0 + h), slice(x0, x0 + w))
            empty = cover == 0
            fill = nd.distance_transform_edt(empty, return_distances=False, return_indices=True) if empty.any() and not empty.all() else np.indices(empty.shape)
            # What lies deeper than what is around it lies in its shade. The card as a whole stays as light.
            deep = np.where(hit, near, 0)
            around = nd.gaussian_filter(deep, SHADE * fine) / np.maximum(nd.gaussian_filter(hit.astype(np.float32), SHADE * fine), 1e-3)
            open_ = np.exp(np.clip((deep - around) / SHADE, -2, 0) + np.clip((deep - around) / (2 * SHADE), 0, 0.5))  # more is nearer to the eye
            open_ *= hit.sum() / max((open_ * hit).sum(), 1e-6)
            for to_, from_ in ((atlas.colour, pictures[0][y, x] * open_[..., None]), (atlas.through, pictures[1][y, x] * open_[..., None]), (atlas.orm, pictures[2][y, x]), (atlas.normal, to)):
                to_[here] = mean(from_)[tuple(fill)]
            # A place is there or not, by the chance its needles cover it, and in strokes as they point: one
            # border drawn around the best covered would make a leaf of it.
            points = (long[which][name] @ M.T)[fine // 2 :: fine, fine // 2 :: fine, :2]
            points = unit(np.dstack([points, np.zeros((h, w))]))[tuple(fill)]
            soft = nd.uniform_filter(cover, CELL)
            grain = nd.gaussian_filter(rng.normal(size=(h, w)), 0.9)
            ys, xs = np.indices((h, w))
            strokes = sum(nd.map_coordinates(grain, [ys + k * points[..., 1], xs + k * points[..., 0]], order=1, mode="reflect") for k in range(-STROKE, STROKE + 1))
            chance = (strokes.ravel().argsort().argsort().reshape(h, w) + 0.5) / strokes.size
            share = min(MORE * cover.mean(), 0.98)
            limit = np.quantile(np.where(soft > 0.02, chance / np.maximum(soft, 0.02), 1e9), share)
            atlas.alpha[here] = np.clip(0.5 + (min(limit, 1e3) * soft - chance) * 4, 0, 1) * (soft > 0.02)
            a0 = low - TEXEL
            a1 = a0 + np.array([w, h]) * TEXEL
            # What a ray finds: cells that are there or not.
            ch, cw = h // LOOK, w // LOOK
            there = atlas.alpha[here][: ch * LOOK, : cw * LOOK].reshape(ch, LOOK, cw, LOOK).mean((1, 3)) > 0.5
            j, i = np.nonzero(there)
            faces = unit(atlas.normal[here][: ch * LOOK, : cw * LOOK].reshape(ch, LOOK, cw, LOOK, 3).mean((1, 3)))[j, i] @ M
            o = low - TEXEL + np.c_[i, j] * LOOK * TEXEL
            e = LOOK * TEXEL
            q4 = np.stack([o, o + [e, 0], o + [e, e], o + [0, e]], 1)
            q4 = middle + np.dstack([q4, np.zeros(q4.shape[:2])]) @ M
            cells.append(np.concatenate([q4[:, [0, 1, 2]], q4[:, [0, 2, 3]]])), reliefs.append(np.concatenate([faces, faces]))
            corners.append(middle + np.array([[a0[0], a0[1], 0], [a1[0], a0[1], 0], [a1[0], a1[1], 0], [a0[0], a1[1], 0]]) @ M)
            facing.append(np.repeat(M[2][None], 4, 0))
            places.append(np.array([[x0, y0], [x0 + w, y0], [x0 + w, y0 + h], [x0, y0 + h]]) / atlas.size)
    return np.array(corners), np.array(facing), np.array(places), np.concatenate(cells), np.concatenate(reliefs)
