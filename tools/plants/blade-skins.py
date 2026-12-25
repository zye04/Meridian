# /// script
# dependencies = ["numpy", "scipy", "pillow"]
# ///
"""Scanned blades and seed heads on one sheet, for a grass that is grown: blade-skins.py SOURCES.json OUT.png

Every blade is laid straight, foot to the left and tip to the right, each in a row of its own as wide as the row, so that a ribbon wears it
without a cut-out; how wide it was along its way is kept beside it. Seed heads keep their outline in the alpha. OUT.json: `blades`
and `heads` by group: where on the sheet (v from, v to, u to), and the blades' `width` along them, 0 to 1.
SOURCES.json: a list of scans: `colour` (pictures, one for each group in `groups`), `alpha`, and `blades` and `heads`: boxes on it
(x, y, to x, to y), upright with the foot down; `turn`: quarter turns that stand such a box upright; `without`: boxes of what doesn't belong there.
"""
import json, os, sys
import numpy as np
from PIL import Image
from scipy import ndimage as nd

SIZE, ROW, EDGE = 2048, 32, 4


def largest(mask, near=4):
    names, count = nd.label(nd.binary_dilation(mask, iterations=near))
    if not count:
        return mask
    return mask & (names == 1 + np.argmax(nd.sum(mask, names, range(1, count + 1))))


def straight(colour, mask):
    """A blade as a row: from its foot up, each step across from edge to edge."""
    rows = np.flatnonzero(mask.sum(1) > 2)[::-1]
    middle, lines, wide = None, [], []
    for y in rows:
        names, count = nd.label(mask[y])
        ends = [(s[0].start, s[0].stop) for s in nd.find_objects(names)]
        x0, x1 = max(ends, key=lambda e: e[1] - e[0]) if middle is None else min(ends, key=lambda e: abs(0.5 * (e[0] + e[1]) - middle))
        if x1 - x0 < 3 or (len(wide) > 40 and x1 - x0 > 1.5 * np.median(wide[-40:])):  # its tip bends over
            continue
        middle = 0.5 * (x0 + x1)
        inside = 0.15 * (x1 - x0)  # not the edge: the ground it was scanned on shows there
        at = np.linspace(x0 + inside, x1 - 1 - inside, ROW - 2 * EDGE)
        lines.append(np.stack([np.interp(at, np.arange(mask.shape[1]), colour[y, :, k]) for k in range(3)], -1)), wide.append(x1 - x0)
    lines, wide = np.array(lines), np.array(wide, float)
    along = np.linspace(0, len(lines) - 1, SIZE)
    out = nd.map_coordinates(nd.gaussian_filter1d(lines, 0.35 * len(lines) / SIZE, axis=0), np.stack(np.meshgrid(along, np.arange(ROW - 2 * EDGE), np.arange(3), indexing="ij")), order=1)
    out = np.pad(out.transpose(1, 0, 2), ((EDGE, EDGE), (0, 0), (0, 0)), "edge")
    return out, nd.gaussian_filter1d(np.interp(np.linspace(0, len(wide) - 1, 24), np.arange(len(wide)), nd.gaussian_filter1d(wide, 30)), 0.6)


def main():
    here, out = os.path.dirname(os.path.abspath(sys.argv[1])), sys.argv[2]
    sheet, y = np.zeros((SIZE, SIZE, 4), np.uint8), 0
    table = {"blades": {}, "heads": {}}
    for source in json.load(open(sys.argv[1])):
        read = lambda p, kind: np.asarray(Image.open(os.path.join(here, os.path.expanduser(p))).convert(kind))
        alpha, first = read(source["alpha"], "L"), read(source["colour"][0], "RGB")
        alpha = alpha.copy()
        for x0, y0, x1, y1 in source.get("without", []):
            alpha[y0:y1, x0:x1] = 0
        for group, path in zip(source["groups"], source["colour"]):
            colour = read(path, "RGB")
            for x0, y0, x1, y1, *turn in source.get("blades", []):
                cut = lambda a: np.rot90(a[y0:y1, x0:x1], turn[0] if turn else 0)
                row, wide = straight(cut(colour).astype(float), largest(cut(alpha) > 110, 1))
                sheet[y : y + ROW, :, :3], sheet[y : y + ROW, :, 3] = row.clip(0, 255), 255
                table["blades"].setdefault(group, []).append({"v": [(y + EDGE) / SIZE, (y + ROW - EDGE) / SIZE], "u": 1.0, "width": (wide / wide.max()).round(3).tolist()})
                y += ROW
            for x0, y0, x1, y1 in source.get("heads", []):
                # Around it the scan's colours are drawn out to fill the sheet: dark where nothing was.
                there = (alpha[y0:y1, x0:x1] > 60) & (first[y0:y1, x0:x1].max(-1) > 46)
                there = largest(there)
                ys, xs = np.flatnonzero(there.any(1)), np.flatnonzero(there.any(0))
                part = (slice(ys[0], ys[-1] + 1), slice(xs[0], xs[-1] + 1))
                soft, c = np.where(there, alpha[y0:y1, x0:x1], 0)[part], colour[y0:y1, x0:x1][part]
                far = nd.distance_transform_edt(soft < 130, return_distances=False, return_indices=True)
                c = c[far[0], far[1]]  # no dark rim
                one = np.rot90(np.dstack([c, soft]), -1)  # foot to the left
                assert one.shape[1] <= SIZE and y + one.shape[0] + EDGE <= SIZE, "the sheet is full"
                sheet[y : y + one.shape[0], : one.shape[1]] = one
                base = one[:, :60, 3].sum(1)
                table["heads"].setdefault(group, []).append({"v": [y / SIZE, (y + one.shape[0]) / SIZE], "u": one.shape[1] / SIZE, "broad": round(one.shape[0] / one.shape[1], 3), "stem": round(float((base * np.arange(len(base))).sum() / max(base.sum(), 1) / len(base)), 3)})
                y += one.shape[0] + EDGE
    Image.fromarray(sheet).save(out)
    json.dump(table, open(os.path.splitext(out)[0] + ".json", "w"))
    print(out, f"{y} of {SIZE} rows", {k: {g: len(v) for g, v in t.items()} for k, t in table.items()})


if __name__ == "__main__":
    main()
