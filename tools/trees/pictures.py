"""What a conifer wears: its bark, its bare wood once it is dead, its needles and twigs. Colours are linear, reflectances.

A *sheet* is for wood: 2048 x 2048, two metres tall and closed in height; on it lie tiles that are closed around, too: one for trunks
(a metre around) and three for boughs (a quarter of a metre around). Wood of another girth wears them larger or smaller.
"""
import math, os
import numpy as np
from PIL import Image
from scipy import ndimage as nd
from cards import linear_to_srgb, srgb_to_linear

SIZE, PAD = 2048, 16
TRUNK = (PAD, 1024)  # first column, columns
BOUGHS = [(1024 + 3 * PAD + k * (256 + 2 * PAD), 256) for k in range(3)]
TALL = 2.0  # m; and as many texels a metre both ways
TEXELS = SIZE / TALL


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


def step(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def noise(rng, h, w, down, across):
    """Smooth noise of about -1 to 1, closed in both directions; as large as `down` and `across` texels."""
    n = nd.gaussian_filter(rng.normal(size=(h, w)), (down * 0.42, across * 0.42), mode="wrap")
    return n / max(n.std(), 1e-9) * 0.5


def closed(layers, x, wide, over):
    """Columns x to x + wide of pictures, so that the last goes on in the first: over `over` columns another part is laid over them,
    cut where the two differ least."""
    a = [p[:, x : x + wide].astype(np.float32) for p in layers]
    b = [p[:, x + wide : x + wide + over].astype(np.float32) for p in layers]
    off = sum(((p[:, :over] - q) ** 2).sum(-1) for p, q in zip(a, b))
    h = len(off)
    cost = np.concatenate([off, off, off]).copy()  # three times over: in the middle the cut is closed in height
    way = np.zeros(cost.shape, np.int8)
    for y in range(1, len(cost)):
        near = np.stack([np.r_[np.inf, cost[y - 1][:-1]], cost[y - 1], np.r_[cost[y - 1][1:], np.inf]])
        k = near.argmin(0)
        way[y] = k.astype(np.int8) - 1
        cost[y] += near[k, np.arange(over)]
    at = int(cost[-1].argmin())
    cut = np.zeros(len(cost))
    for y in range(len(cost) - 1, -1, -1):
        cut[y] = at
        at = int(np.clip(at + int(way[y][at]), 0, over - 1))
    cut = cut[h : 2 * h]
    own = np.clip((np.arange(over)[None] - cut[:, None]) / 3 + 0.5, 0, 1)[..., None]  # left of the cut: what follows the last column
    for p, q in zip(a, b):
        p[:, :over] = q * (1 - own) + p[:, :over] * own
    return a


def lay(sheet, tile, place):
    x, wide = place
    assert tile.shape[1] == wide
    sheet[:, x - PAD : x + wide + PAD] = np.concatenate([tile[:, -PAD:], tile, tile[:, :PAD]], 1)


def sheet_of(colour, orm, normal, height, tiles):
    """`tiles`: for each place on the sheet, the first column of the pictures it is cut from."""
    out = [np.zeros((SIZE, SIZE, c.shape[-1]), np.float32) for c in (colour, orm, normal, height)]
    for place, x in tiles:
        for sheet, tile in zip(out, closed([colour, orm, normal, height], x, place[1], place[1] // 4)):
            lay(sheet, tile, place)
    return out


def bark(prefix, times):
    """Living bark, from a scan of two metres by two (files PREFIX + BaseColor.jpg and so on)."""
    read = lambda n, mode="RGB": np.asarray(Image.open(prefix + n + ".jpg").convert(mode).resize((SIZE, SIZE), Image.LANCZOS), np.float32) / 255
    colour = srgb_to_linear(read("BaseColor")) * np.asarray(times, np.float32)
    orm = np.stack([read("AO", "L"), read("Roughness", "L"), np.zeros((SIZE, SIZE), np.float32)], -1)
    return sheet_of(colour, orm, read("Normal") * 2 - 1, read("Displacement", "L")[..., None], [(TRUNK, 100)] + [(b, x) for b, x in zip(BOUGHS, (1200, 1420, 1650))])


def slopes(height, texel):
    """A normal map (green up in the picture) of heights in metres."""
    du = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / (2 * texel)
    dv = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / (2 * texel)
    return unit(np.stack([-du, dv, np.ones_like(du)], -1))


def bare(rng, living):
    """Wood that has stood dead for decades: grey, its fibres showing, split by the sun in long cracks that wind around a little; some
    bark still holds on. `living`: the bark's sheet, for that."""
    H, W = SIZE, 1024
    warp = noise(rng, H, W, 700, 260) * 14
    ys, xs = np.indices((H, W))
    along = lambda n: nd.map_coordinates(n, [ys, xs + warp + 0.055 * ys], order=1, mode="grid-wrap")  # they wind around it
    fibre = along(noise(rng, H, W, 130, 2.2)) * 0.6 + along(noise(rng, H, W, 420, 7)) * 0.5
    broad = noise(rng, H, W, 500, 120)
    cracks = np.zeros((H, W), np.float32)
    for _ in range(330):
        long_ = min(math.exp(rng.normal(5.3, 0.75)), 1500)  # texels, a millimetre each
        wide = rng.uniform(0.5, 1.1) * (long_ / 200) ** 0.55
        y0, x0 = rng.uniform(0, H), rng.uniform(0, W)
        t = np.arange(int(long_))
        x = x0 - 0.055 * t + np.cumsum(nd.gaussian_filter1d(rng.normal(0, 0.55, len(t)), 9))
        half = wide * np.sin(np.pi * (t + 0.5) / len(t)) ** 0.7
        row = (y0 + t).astype(int) % H
        for k in range(-7, 8):
            c = np.floor(x).astype(int) + k
            deep = np.clip(1.2 - np.abs(c + 0.5 - x) / np.maximum(half, 0.3), 0, 1) * np.minimum(half, 3) / 3
            np.maximum.at(cracks, (row, c % W), deep)
    grey = 0.27 * np.exp(0.26 * fibre + 0.22 * broad + 0.10 * noise(rng, H, W, 4, 1.5))
    tone = np.array([1.05, 0.985, 0.90]) + noise(rng, H, W, 260, 90)[..., None] * np.array([0.05, 0.0, -0.05])
    colour = grey[..., None] * tone
    brown = step(0.35, 0.9, noise(rng, H, W, 220, 60))[..., None]  # where the bark fell not long ago
    colour = colour * (1 - 0.5 * brown) + np.array([0.20, 0.135, 0.085]) * np.exp(0.25 * fibre)[..., None] * 0.5 * brown
    colour = colour * (1 - 0.86 * np.clip(cracks * 1.6, 0, 1))[..., None]
    height = 0.0006 * fibre - 0.009 * cracks
    held = noise(rng, H, W, 170, 70) + 0.35 * noise(rng, H, W, 22, 12)
    held = step(0.86, 0.94, held)[..., None]  # bark that still holds on
    x, wide = TRUNK
    colour = colour * (1 - held) + living[0][:, x : x + wide] * 1.25 * held
    height = height + held[..., 0] * (0.004 + 0.012 * living[3][:, x : x + wide, 0])
    rough = np.clip(0.86 - 0.08 * fibre, 0.6, 1)
    shade = 1 - 0.75 * np.clip(cracks * 1.4, 0, 1)
    normal = slopes(height, 1 / TEXELS)
    pad = lambda a: np.concatenate([a, a, a[:, :64]], 1)  # it is closed around already
    full = [pad(v.astype(np.float32)) for v in (colour, np.stack([shade, rough, 0 * rough], -1), normal, (0.5 + height / 0.05)[..., None])]
    out = sheet_of(*full, [(b, x) for b, x in zip(BOUGHS, (40, 400, 700))])
    for sheet, tile in zip(out, full):
        lay(sheet, tile[:, :1024], TRUNK)
    return out


# ---- needles and twigs ----
ROWS = 16      # painted needles, each with its four faces: 0 to 3 new ones, 4 to 11 of some years, 12 to 15 old
NEEDLES = 0.5  # so much of the picture's height is theirs; below: young wood, twigs of some years, buds, dead twigs
STRIPS = dict(young=(0.5, 0.125), twig=(0.625, 0.125), bud=(0.75, 0.125), dead=(0.875, 0.125))
LETS = 0.5     # the share of light that needles let through, against what they send back


def twig_pictures(rng, reflect, through, living, dead):
    """Needles above, wood below, in one picture: a branch is one thing to the renderer. Returns colour, through, orm."""
    W, H = 1024, 2048
    colour, on, orm = np.zeros((H, W, 3)), np.zeros((H, W, 3)), np.zeros((H, W, 3))
    orm[..., 0] = 1
    h = int(H * NEEDLES) // ROWS
    x = (np.arange(W) + 0.5) / W
    face = (np.arange(h) + 0.5) / h * 4 % 1
    band = np.exp(-(((face - 0.5) / 0.24) ** 4))  # each face: a pale band of breathing pores between two green, shining edges
    lines = sum(np.exp(-(((face - at) / 0.035) ** 2)) for at in (0.34, 0.45, 0.56, 0.67))
    for q in range(ROWS):
        new, old = q < 4, q >= 12
        light = (1.22 if new else 0.66 if old else 0.94) * math.exp(rng.normal(0, 0.16))
        yellow = rng.normal(0.12 if new else 0.05 if old else 0.0, 0.07)
        green = np.asarray(reflect) * light * np.array([1 + yellow * 1.5, 1 + yellow * 0.4, 1 - yellow])
        dots = np.clip(0.55 + 0.9 * noise(rng, h, W, 1.6, 7), 0, 1.4)
        pale = (0.30 * band[:, None] + 0.75 * lines[:, None] * dots) * step(0.03, 0.14, x) * step(0.985, 0.88, x) * (0.75 if new else 1.0)
        c = green * (0.80 + 0.10 * noise(rng, h, W, 30, 200))[..., None] + pale[..., None] * np.array([0.074, 0.086, 0.072])
        edge = np.exp(-((np.minimum(face, 1 - face) / 0.10) ** 2))[:, None, None]
        c = c * (1 - 0.35 * edge) + green * np.array([1.35, 1.45, 1.1]) * 0.35 * edge
        t = np.asarray(through) * (1 + 0.5 * (light - 1)) * np.ones((h, W, 3))
        foot, tip = step(0.09, 0, x)[None, :, None], step(0.965, 1, x)[None, :, None]
        c = c * (1 - 0.8 * foot) + np.array([0.19, 0.155, 0.06]) * 0.8 * foot
        c = c * (1 - 0.8 * tip) + np.array([0.27, 0.20, 0.08]) * 0.8 * tip
        worn = max(0.0, rng.normal(-0.2, 0.5)) * step(0.70, 1.0, x)[None, :, None]
        c = c * (1 - 0.4 * worn) + np.array([0.17, 0.13, 0.03]) * 0.4 * worn
        rows = slice(q * h, (q + 1) * h)
        colour[rows], on[rows] = c / (1 - LETS), t * (1 - 0.5 * foot) / LETS
        orm[rows, :, 1] = 0.58 + 0.14 * band[:, None] + 0.05 * noise(rng, h, W, 20, 90)
    strip = lambda name: slice(int(STRIPS[name][0] * H), int((STRIPS[name][0] + STRIPS[name][1]) * H))
    # Young wood: orange-brown, in ridges that run down from every needle's peg.
    ys, xs = np.indices((256, W))
    ridges = np.abs(((ys / 256 * 9 + xs / W * 5) % 1) - 0.5) * 2
    pegs = noise(rng, 256, W, 9, 26)
    young = np.array([0.175, 0.088, 0.035]) * (0.62 + 0.55 * ridges + 0.35 * pegs)[..., None]
    colour[strip("young")] = np.clip(young, 0.01, 1)
    orm[strip("young"), :, 1] = 0.75
    # Older twigs and dead ones: a bough's tile lying on its side, as long as four times around.
    for name, sheet, times in (("twig", living, 1.15), ("dead", dead, 0.85)):
        x0, wide = BOUGHS[1]
        tile = sheet[0][: 4 * wide, x0 : x0 + wide]
        over = 96
        ease = step(0, over, np.arange(over))[:, None, None]  # closed along as well
        tile = tile.copy()
        tile[:over] = tile[:over] * ease + sheet[0][4 * wide : 4 * wide + over, x0 : x0 + wide] * (1 - ease)
        colour[strip(name)] = tile.transpose(1, 0, 2) * times
        orm[strip(name), :, 1] = 0.85
    k = noise(rng, 256, W, 24, 90)
    end = step(0.30, 0.95, x)[None, :, None]
    bud = np.array([0.105, 0.050, 0.020]) * (1 + 0.8 * k)[..., None]
    colour[strip("bud")] = np.clip(bud * (1 - 0.8 * end) + np.array([0.24, 0.14, 0.065]) * 0.8 * end, 0.005, 1)
    orm[strip("bud"), :, 1] = 0.5
    wood = slice(int(NEEDLES * H), H)
    colour[wood] = np.clip(colour[wood] / (1 - LETS), 0, 1)  # the material sends that much less back; wood lets nothing through
    return colour.astype(np.float32), on.astype(np.float32), orm.astype(np.float32)


def save(folder, name, picture, kind):
    """kind: color, data or normal; to be cooked with `meridian-cook --texture`."""
    v = linear_to_srgb(picture) if kind == "color" else 0.5 + 0.5 * unit(picture) if kind == "normal" else picture
    Image.fromarray((np.clip(v, 0, 1) * 255 + 0.5).astype("uint8")).save(os.path.join(folder, name + ".png"))
