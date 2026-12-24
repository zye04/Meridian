# /// script
# dependencies = ["laspy>=2.5", "lazrs", "numpy", "scipy", "pillow"]
# ///
"""The real trees of a piece of land, from airborne laser points: tree-survey.py PLACE.json OUT.trees --cache DIR TILE.laz...

Single trees are the tops of a 0.5 m map of heights above ground, sought in a window that grows with the height
(Popescu and Wynne 2004); holes where a pulse fell through a crown are filled first (after Khosravipour and others
2014). What each one carries, needles or leaves, comes from the infrared aerial photo and the crown's shape: a linear
discriminant taught on squares named in PLACE.json, whose result on other squares is printed. Read
docs/designs/forest.md for what this can and can't see. Run with `uv run`, which fetches what it needs.

OUT.trees, little endian, read by forest/tree_survey.cpp:
  "MTRS", u32 version, u32 trees, u32 squares, u32 kinds, u32 bytes of text
  squares: 4 x f32 west, north, east, south (what was surveyed), m of the place
  text: the kinds' names and then the source, each ended by a zero
  trees: f32 x, f32 z, u16 height, u16 crown width (cm), u16 kind, u16 0; by row and column of a 1 m grid, one a square
"""
import argparse, io, json, math, os, struct, urllib.request
from concurrent.futures import ThreadPoolExecutor

import laspy
import numpy as np
from PIL import Image
from scipy import ndimage as nd
from scipy.spatial import cKDTree

CELL = 0.5
SMALLEST = 2.0  # m: lower ones are bushes, or stones
STEEP = 47.0  # degrees: what stands out of such a slope by more than a tree's height is its edge
VERSION = 1


def lonlat(x, y, zone):
    """From UTM (WGS 84, north), degrees."""
    a, e2, k = 6378137.0, 0.00669438, 0.9996
    e1 = (1 - math.sqrt(1 - e2)) / (1 + math.sqrt(1 - e2))
    mu = y / k / (a * (1 - e2 / 4 - 3 * e2**2 / 64 - 5 * e2**3 / 256))
    f = mu + (3 * e1 / 2 - 27 * e1**3 / 32) * math.sin(2 * mu) + (21 * e1**2 / 16 - 55 * e1**4 / 32) * math.sin(4 * mu) + 151 * e1**3 / 96 * math.sin(6 * mu)
    ep = e2 / (1 - e2)
    c, t = ep * math.cos(f) ** 2, math.tan(f) ** 2
    n, r = a / math.sqrt(1 - e2 * math.sin(f) ** 2), a * (1 - e2) / (1 - e2 * math.sin(f) ** 2) ** 1.5
    d = (x - 500000) / (n * k)
    lon = (d - (1 + 2 * t + c) * d**3 / 6) / math.cos(f)
    lat = f - n * math.tan(f) / r * (d * d / 2 - (5 + 3 * t + 10 * c - 4 * c * c - 9 * ep) * d**4 / 24)
    return math.degrees(lon) + zone * 6 - 183, math.degrees(lat)


def infrared(place, west, north, width, height, cache):
    """Near infrared, red and green of the aerial photo, 1 m a pixel on the place's own grid."""
    file = os.path.join(cache, f"infrared-{place['photo_year']}_{west:.0f}_{north:.0f}_{width}x{height}.npy")
    if os.path.exists(file):
        return np.load(file)
    api, side = "https://planetarycomputer.microsoft.com/api/", 500

    def get(url, data=None):
        request = urllib.request.Request(url, data=data, headers={"User-Agent": "tree-survey", "Content-Type": "application/json"})
        return urllib.request.urlopen(request, timeout=60).read()

    at = lambda x, z: lonlat(place["east"] + x, place["north"] - z, place["zone"])
    corners = np.array([at(west + i * width, north + j * height) for i in (0, 1) for j in (0, 1)])
    query = {"collections": ["naip"], "bbox": [*corners.min(0), *corners.max(0)], "limit": 100}
    photos = [f for f in json.loads(get(api + "stac/v1/search", json.dumps(query).encode()))["features"] if f["properties"]["datetime"][:4] == str(place["photo_year"])]
    if not photos:
        raise SystemExit("no aerial photo of that year here")
    whole = np.zeros((height, width, 3), "uint8")

    def piece(corner):
        x, z = corner
        c = np.array([at(west + x + i * side, north + z + j * side) for i in (-0.02, 1.02) for j in (-0.02, 1.02)])
        box = [*c.min(0), *c.max(0)]
        # Degrees are straight enough over 500 m: a plane through nine places.
        p = np.array([[1, a * side / 2, b * side / 2, *at(west + x + a * side / 2, north + z + b * side / 2)] for a in range(3) for b in range(3)])
        plane = np.linalg.lstsq(p[:, :3], p[:, 3:], rcond=None)[0]
        gx, gz = np.meshgrid(np.arange(side) + 0.5, np.arange(side) + 0.5)
        degrees = np.stack([np.ones_like(gx), gx, gz], -1) @ plane
        i = ((degrees[..., 0] - box[0]) / (box[2] - box[0]) * 1000).astype(int).clip(0, 999)
        j = ((box[3] - degrees[..., 1]) / (box[3] - box[1]) * 1000).astype(int).clip(0, 999)
        got = np.zeros((side, side, 3), "uint8")
        for photo in photos:
            b = photo["bbox"]
            if b[2] < box[0] or b[0] > box[2] or b[3] < box[1] or b[1] > box[3]:
                continue
            url = f"{api}data/v1/item/bbox/{box[0]},{box[1]},{box[2]},{box[3]}/1000x1000.png?collection=naip&item={photo['id']}&assets=image&asset_bidx=image%7C4%2C1%2C2"
            image = np.asarray(Image.open(io.BytesIO(get(url))).convert("RGB"))[j, i]
            got = np.where(got.max(-1, keepdims=True) == 0, image, got)
        return x, z, got

    with ThreadPoolExecutor(6) as pool:
        for x, z, got in pool.map(piece, [(x, z) for x in range(0, width, side) for z in range(0, height, side)]):
            whole[z : z + side, x : x + side] = got[: height - z, : width - x]
    np.save(file, whole)
    return whole


def heights_over_ground(tile):
    """A tile's map of heights over the ground, its ground, and its north-west corner in the file's own metres."""
    points = laspy.read(tile)
    kind = np.asarray(points.classification)
    good = ~np.isin(kind, (7, 18)) & (np.asarray(points.withheld) == 0)  # noise
    x, y, z = (np.asarray(v)[good] for v in (points.x, points.y, points.z))
    kind, first = kind[good], np.asarray(points.return_number)[good] == 1
    west, north = np.floor(x.min()), np.ceil(y.max())
    wide, tall = int(np.ceil((x.max() - west) / CELL)), int(np.ceil((north - y.min()) / CELL))
    at = np.minimum(((north - y) / CELL).astype(int), tall - 1) * wide + np.minimum(((x - west) / CELL).astype(int), wide - 1)

    def filled(grid, there):
        nearest = nd.distance_transform_edt(~there, return_distances=False, return_indices=True)
        return grid[tuple(nearest)]

    n = np.bincount(at[kind == 2], minlength=wide * tall)
    ground = (np.bincount(at[kind == 2], z[kind == 2], wide * tall) / np.maximum(n, 1)).reshape(tall, wide)
    ground = nd.gaussian_filter(filled(ground, (n > 0).reshape(tall, wide)), 1.0)
    top = np.full(wide * tall, -np.inf, np.float32)
    np.maximum.at(top, at[first], z[first].astype(np.float32))
    top = top.reshape(tall, wide)
    over = np.clip(filled(np.where(np.isfinite(top), top - ground, 0), np.isfinite(top)), 0, 60)
    for _ in range(2):
        lid = nd.grey_closing(over, size=(3, 3))
        hole = (lid - over > 1.5) & (over < 0.6 * lid)
        over = np.where(hole, np.minimum(lid, nd.percentile_filter(over, 70, size=3)), over)
    return over, ground, west, north


def tops(over):
    """Rows, columns, heights and crown widths of the trees in a map of heights over the ground."""
    smooth, found = nd.gaussian_filter(over, 0.8), np.zeros(over.shape, bool)
    for low, high in ((SMALLEST, 5), (5, 9), (9, 14), (14, 20), (20, 28), (28, 60)):
        w = max(3, int(round((1.2 + 0.055 * (low + high)) / CELL)) | 1)  # about a crown of that height
        yy, xx = np.mgrid[-(w // 2) : w // 2 + 1, -(w // 2) : w // 2 + 1]
        highest = nd.maximum_filter(smooth, footprint=xx**2 + yy**2 <= (w / 2) ** 2)
        found |= (smooth == highest) & (over >= low) & (over < high)
    row, column = np.nonzero(found)
    height = nd.maximum_filter(over, 3)[row, column]
    # A crown is what lies nearest to its top, for its size, and over a third of its height.
    cy, cx = np.nonzero(over > 1.2)
    distance, which = cKDTree(np.c_[row, column]).query(np.c_[cy, cx], k=4, distance_upper_bound=16)
    own, best = np.full(len(cy), -1), np.full(len(cy), np.inf)
    for k in range(4):
        there = np.isfinite(distance[:, k])
        tree = np.where(there, which[:, k], 0)
        d = distance[:, k] * CELL
        fits = there & (over[cy, cx] > 0.35 * height[tree]) & (d < 0.22 * height[tree] + 1.2)
        score = np.where(fits, d / (0.12 * height[tree] + 1.0), np.inf)
        own, best = np.where(score < best, tree, own), np.minimum(best, score)
    area = np.bincount(own[own >= 0], minlength=len(row)) * CELL * CELL
    return row, column, height, 2 * np.sqrt(area / np.pi)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("place")
    parser.add_argument("out")
    parser.add_argument("tiles", nargs="+")
    parser.add_argument("--cache", required=True)
    options = parser.parse_args()
    place = json.load(open(options.place))
    os.makedirs(options.cache, exist_ok=True)
    trees, squares = [], []
    for tile in options.tiles:
        over, ground, west, north = heights_over_ground(tile)
        x0, z0 = west - place["east"], place["north"] - north
        tall, wide = (int(round(n * CELL)) for n in over.shape)
        squares.append((x0, z0, x0 + wide, z0 + tall))
        row, column, height, width = tops(over)
        x, z = x0 + (column + 0.5) * CELL, z0 + (row + 0.5) * CELL
        gz, gx = np.gradient(nd.gaussian_filter(ground, 6), CELL)
        steep = np.degrees(np.arctan(np.hypot(gx, gz)))[row, column]
        photo = infrared(place, x0, z0, wide, tall, options.cache).astype("f4")
        i, j = np.clip((x - x0).astype(int), 0, wide - 1), np.clip((z - z0).astype(int), 0, tall - 1)
        n5, r5, g5 = (nd.uniform_filter(photo[..., k], 5) for k in range(3))
        green = (n5 - r5) / (n5 + r5 + 1)
        yy, xx = np.mgrid[-4:5, -4:5]
        ring = ((xx**2 + yy**2 > 6) & (xx**2 + yy**2 <= 16)).astype("f4")
        around = nd.convolve(over, ring / ring.sum())[row, column]
        uneven = np.sqrt(np.maximum(nd.uniform_filter(over**2, 9) - nd.uniform_filter(over, 9) ** 2, 0))[row, column]
        features = np.stack(
            [n5[j, i] / 50, nd.percentile_filter(photo[..., 0], 20, size=7)[j, i] / 50, nd.percentile_filter(photo[..., 0], 80, size=5)[j, i] / 50, (n5 / (g5 + 1))[j, i], green[j, i] * 4,
             (height - around) / np.maximum(height, 1) * 3, uneven / np.maximum(height, 1) * 3, np.log(height)], 1)
        plant = (green[j, i] > 0.10) & ~((steep > STEEP) & (height > 25)) & (nd.uniform_filter(photo.sum(-1), 5)[j, i] > 130)  # else it is a cliff in its own shade
        trees.append(np.c_[x, z, height, width, features][plant])
        print(f"{os.path.basename(tile)}: {len(x)} tops, {plant.sum()} of them plants")
    trees = np.concatenate(trees)
    x, z, features = trees[:, 0], trees[:, 1], trees[:, 4:]

    def inside(square):
        w, e, n, s = square
        return (x > w) & (x < e) & (z > n) & (z < s) & (trees[:, 2] > 4)

    first, second = (features[np.any([inside(s) for s in place["taught"][k]], 0)] for k in place["kinds"])
    spread = (np.cov(first.T) + np.cov(second.T)) / 2 + 1e-3 * np.eye(features.shape[1])
    way = np.linalg.solve(spread, second.mean(0) - first.mean(0))
    kind = (features @ way > way @ (first.mean(0) + second.mean(0)) / 2).astype(int)
    for k, name in enumerate(place["kinds"]):
        for square in place["tested"][name]:
            print(f"  not taught, {name} {square}: {100 * (kind[inside(square)] == k).mean():.0f} % right of {inside(square).sum()}")
    # One a square metre, the tallest: its square is its name for ever (world/key.h).
    row, column = np.floor(z).astype(int), np.floor(x).astype(int)
    order = np.lexsort((-trees[:, 2], column, row))
    order = order[np.r_[True, (np.diff(row[order]) != 0) | (np.diff(column[order]) != 0)]]
    out = np.zeros(len(order), np.dtype([("x", "<f4"), ("z", "<f4"), ("height", "<u2"), ("width", "<u2"), ("kind", "<u2"), ("zero", "<u2")]))
    out["x"], out["z"], out["kind"] = x[order], z[order], kind[order]
    out["height"], out["width"] = np.round(trees[order, 2] * 100), np.round(trees[order, 3] * 100)
    text = b"".join(s.encode() + b"\0" for s in (*place["kinds"], place["source"]))
    with open(options.out, "wb") as file:
        file.write(b"MTRS" + struct.pack("<5I", VERSION, len(out), len(squares), len(place["kinds"]), len(text)))
        file.write(np.array(squares, "<f4").tobytes() + text + out.tobytes())
    print(f"{options.out}: {len(out)} trees,", ", ".join(f"{(out['kind'] == k).sum()} with {name}" for k, name in enumerate(place["kinds"])))


main()
