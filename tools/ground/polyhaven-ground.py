#!/usr/bin/env python3
"""polyhaven-ground.py NAME METRES OUT.surface [--keep FOLDER]

A ground of Poly Haven (CC0) as the engine's .surface: linear colour and height in metres. Poly Haven gives the height without a
unit; it is found by holding its slopes against the scan's own normal map. METRES is the side of the scan as its page gives it.
Needs numpy, scipy, Pillow."""
import argparse, json, os, tempfile, urllib.request

import numpy as np
from PIL import Image
from scipy import ndimage as nd

SIZE = 2048
MAPS = {"colour": ("Diffuse", "jpg"), "height": ("Displacement", "png"), "normal": ("nor_gl", "png")}


def get(url):
    return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "generic-asset-client/1.0"}), timeout=100).read()


a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
a.add_argument("name"), a.add_argument("metres", type=float), a.add_argument("out"), a.add_argument("--keep", help="where the downloads are kept")
a = a.parse_args()
folder = a.keep or tempfile.mkdtemp()
os.makedirs(folder, exist_ok=True)
Image.MAX_IMAGE_PIXELS = None
if not all(os.path.exists(f"{folder}/{k}.{e}") for k, (_, e) in MAPS.items()):
    files = json.loads(get("https://api.polyhaven.com/files/" + a.name))
    for kind, (theirs, ending) in MAPS.items():
        url = files[theirs]["4k"][ending]["url"]
        assert url.startswith("https://dl.polyhaven.org/"), url
        open(f"{folder}/{kind}.{ending}", "wb").write(get(url))

colour = np.asarray(Image.open(folder + "/colour.jpg").convert("RGB").resize((SIZE, SIZE), Image.LANCZOS)) / 255.0
colour = np.where(colour <= 0.04045, colour / 12.92, ((colour + 0.055) / 1.055) ** 2.4)
height = np.asarray(Image.open(folder + "/height.png")).astype(float)
height = height if height.ndim == 2 else height[..., 0]
height /= 65535.0 if height.max() > 255 else 255.0
height = height.reshape(SIZE, height.shape[0] // SIZE, SIZE, height.shape[1] // SIZE).mean((1, 3))
normal = np.asarray(Image.open(folder + "/normal.png").convert("RGB").resize((SIZE, SIZE), Image.BOX)) / 255.0 * 2 - 1

cell = a.metres / SIZE
soft = lambda x: nd.gaussian_filter(x, 2, mode="wrap")
gx, gy = (soft((np.roll(height, -1, k) - np.roll(height, 1, k)) / (2 * cell)) for k in (1, 0))
up = np.maximum(normal[..., 2], 0.2)
sx, sy = soft(-normal[..., 0] / up), soft(normal[..., 1] / up)
metres = (gx * sx + gy * sy).sum() / (gx**2 + gy**2).sum()
agree = np.corrcoef(np.r_[gx.ravel()[::7], gy.ravel()[::7]], np.r_[sx.ravel()[::7], sy.ravel()[::7]])[0, 1]
height = height * metres
height -= height.mean()
with open(a.out, "wb") as f:
    f.write(b"MSF1")
    np.array([SIZE], "<u4").tofile(f), np.array([a.metres], "<f4").tofile(f)
    np.dstack([colour, height]).astype("<f4").tofile(f)
print(f"{a.name}: {1000 * metres:.0f} mm from black to white (slopes and normals agree {agree:.2f}), mean colour {colour.mean((0, 1)).round(3)}")
