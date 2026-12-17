# W14 LAKE: top-down diagnostic of the layout + placements (out/veg.json, out/structs.json) over the splat colours.
import json, math, os, sys
import numpy as np
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, HERE)
import layout as Lo
x0, x1, y0, y1, ppm = [float(a) for a in sys.argv[1:6]]
out = sys.argv[6]
W, H = int((y1 - y0) * ppm), int((x1 - x0) * ppm)
sp = np.asarray(Image.open(HERE + "/data/splat_mid.png").convert("RGBA")).astype(float) / 255
s2 = np.asarray(Image.open(HERE + "/data/s2_mid.png").convert("RGBA")).astype(float) / 255
fx0, fy0, fs, _ = Lo.SPLAT_MID
img = np.zeros((H, W, 3))
for r in range(H):
    X = x1 - (r + 0.5) / ppm
    Y = y0 + (np.arange(W) + 0.5) / ppm
    rr = np.full(W, int(np.clip((fx0 + fs - X) / fs * 2048, 0, 2047))); cc = np.clip(((Y - fy0) / fs * 2048).astype(int), 0, 2047)
    s = sp[rr, cc]; t = s2[rr, cc]
    col = np.array([0.35, 0.55, 0.25]) * (1 - s[:, 0:1]) + np.array([0.55, 0.6, 0.3]) * s[:, 0:1]
    col = col * (1 - s[:, 3:4]) + np.array([0.15, 0.3, 0.12]) * s[:, 3:4]
    col = col * (1 - s[:, 2:3]) + np.array([0.6, 0.58, 0.52]) * s[:, 2:3]
    col = col * (1 - t[:, 1:2]) + np.array([0.85, 0.8, 0.6]) * t[:, 1:2]
    img[r] = col
im = Image.fromarray((img * 255).astype(np.uint8)); d = ImageDraw.Draw(im)
def P(x, y):
    return ((y - y0) * ppm, (x1 - x) * ppm)
d.polygon([P(*p) for p in Lo.LAKE], outline=(40, 90, 200))
V = json.load(open(HERE + "/out/veg.json")); S = json.load(open(HERE + "/out/structs.json"))
for grp, col, r in (("trees", (10, 60, 10), 1.8), ("edge_trees", (255, 0, 255), 2.0), ("shrubs", (60, 110, 40), 0.8), ("edge_shrubs", (255, 120, 255), 0.8),
                    ("reeds", (200, 180, 60), 0.4), ("grass", (150, 200, 90), 0.15)):
    for k, L in V[grp].items():
        for t in L:
            if x0 <= t[0] <= x1 and y0 <= t[1] <= y1:
                a, b = P(t[0], t[1]); rr = max(r * ppm, 0.6)
                d.ellipse([a - rr, b - rr, a + rr, b + rr], fill=col)
for t in V["limes"]:
    a, b = P(t[0], t[1]); d.ellipse([a - 2 * ppm, b - 2 * ppm, a + 2 * ppm, b + 2 * ppm], fill=(0, 200, 0))
for a_ in S["actors"]:
    x, y = a_["loc"][:2]
    if x0 <= x <= x1 and y0 <= y <= y1:
        a, b = P(x, y); d.rectangle([a - 1, b - 1, a + 1, b + 1], fill=(200, 30, 30))
for g in S["gen"]:
    x, y = g["loc"][:2]
    if x0 <= x <= x1 and y0 <= y <= y1:
        a, b = P(x, y); d.rectangle([a - 1, b - 1, a + 1, b + 1], fill=(250, 140, 0))
for b in (Lo.SECTOR_BEARINGS[0], Lo.SECTOR_BEARINGS[1], 16.59):
    d.line([P(0, 0), P(1000 * math.cos(math.radians(b)), 1000 * math.sin(math.radians(b)))], fill=(255, 255, 255) if b != 16.59 else (255, 0, 0), width=1)
for nm, (x, y) in (("R", Lo.RIFLEMAN), ("P", Lo.PHOTOGRAPHER), ("G", Lo.GROUNDSKEEPER), ("H", Lo.HUNTERS_STAND)):
    a, b = P(x, y); d.ellipse([a - 4, b - 4, a + 4, b + 4], outline=(255, 0, 0), width=2); d.text((a + 5, b - 5), nm, fill=(255, 255, 255))
im.save(out, quality=88)
print(out, im.size)
