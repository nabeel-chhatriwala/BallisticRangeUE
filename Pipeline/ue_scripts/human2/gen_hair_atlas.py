# LOOK (wave 5): procedural hair-card atlas (CC0 by construction: drawn here, no source image). 2048x2048 RGBA, 4 columns of 512 px:
# 0 straight, 1 wavy, 2 curly/coily, 3 opaque scalp fill. Root at the image BOTTOM (UV v=0), tip at the top (alpha tapers).
# RGB = grey strand value (mean ~0.5; the material tints it), A = strand coverage.
import numpy as np, random, math, sys
from PIL import Image, ImageDraw, ImageFilter
SS = 2
W = 4096 * SS; H = 2048 * SS
COL = 512 * SS
rng = random.Random(7)
img = Image.new("RGBA", (W, H), (128, 128, 128, 0))
d = ImageDraw.Draw(img)
def strand(c, kind):
    x0 = c * COL + min(0.95, max(0.05, rng.gauss(0.5, 0.2))) * COL
    drift = rng.uniform(-1, 1) * 10 * SS
    amp = {0: 6, 1: 26, 2: 46}[kind] * SS * rng.uniform(0.6, 1.2)
    freq = {0: 1.2, 1: 2.6, 2: 6.5}[kind] * rng.uniform(0.8, 1.2)
    ph = rng.uniform(0, 6.28)
    base = rng.uniform(0.6, 0.85)
    wid = rng.uniform(2.5, 5.0) * SS
    length = rng.uniform(0.78, 1.0)
    n = 160
    pts = []
    for i in range(n + 1):
        t = i / n
        if t > length: break
        x = x0 + amp * math.sin(ph + t * freq * 6.28) + t * drift
        x = min(max(x, c * COL + 3 * SS), (c + 1) * COL - 3 * SS)
        y = H - t * H * 0.995
        pts.append((x, y, t))
    for (xa, ya, ta), (xb, yb, tb) in zip(pts[:-1], pts[1:]):
        v = base * (0.55 + 0.45 * min(1, ta * 3)) * (0.9 + 0.1 * math.sin(ta * 40))   # darker at the root
        a = 255 if tb < 0.7 else int(255 * max(0.0, 1 - (tb - 0.7) / (length - 0.7 + 1e-6)) ** 0.8)
        g = int(255 * min(1, v))
        w = wid * (1.0 - 0.6 * max(0, tb - 0.6) / 0.4)
        d.line([(xa, ya), (xb, yb)], fill=(g, g, g, a), width=max(1, int(w)))
for c, kind, n in ((0, 0, 150), (1, 1, 130), (2, 2, 110)):
    for _ in range(n):
        strand(c, kind)
img = img.resize((4096, 2048), Image.LANCZOS)
al0 = np.array(img.split()[3]).astype(np.float32) / 255
bl = np.array(Image.fromarray((al0 * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(7))).astype(np.float32) / 255
newal = np.clip(al0 + 2.2 * bl, 0, 1)
rgbb = np.array(img.convert("RGB").filter(ImageFilter.GaussianBlur(5))).astype(np.float32)
arr = np.array(img).astype(np.float32)
m = (al0 < 0.5)[..., None]
arr[..., :3] = np.where(m, np.clip(rgbb * 0.9, 0, 255), arr[..., :3])
arr[..., 3] = newal * 255
img = Image.fromarray(arr.astype(np.uint8), "RGBA")
# bleed RGB into transparent texels (no dark fringes after mips)
a = np.array(img); rgb = a[..., :3].astype(np.float32); al = a[..., 3:] .astype(np.float32) / 255
rgb = np.where(al < 0.02, 118.0, rgb)
a[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
Image.fromarray(a, "RGBA").save("/mnt/c/Users/confido_employee/ue_assets_human2/tex/T_BRH2_HairCards_base.png")
print("ok")
