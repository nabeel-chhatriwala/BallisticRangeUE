"""CLUTTER decal atlases (RGBA sRGB colour + opacity, *_n OpenGL normal) -> C:/Users/confido_employee/ue_assets_clutter/decals
  T_CLT_Ground  4x4 x 512: 0-2 cracked dry mud, 3-4 burnt ground, 5-7 leaf litter, 8-9 gravel spill fans, 10-11 dirt scuffs,
                12 withered grass litter, 13 moss, 14 wood splinters / snips, 15 dust drift (elongated)        (+ _n)
  T_CLT_Wet     2x2 x 512: puddles / wet stains (colour = muddy water, alpha = water mask; low roughness in the MI)
  T_CLT_Wall    4x2 x 512: 0-1 rust run streaks, 2-3 water / grime stains under edges, 4-5 base dirt gradient, 6-7 chipped paint
  T_CLT_Stencil 4x2 x 512: spray-painted range markings (white; tinted in the MI)
  T_CLT_Paper   2x2 x 512: torn target paper / cardboard scraps (for ground decals)
  T_CLT_Tyre, T_CLT_Dust, T_CLT_Splash: copies of the Godot range decals (tyre tracks 2x6 m, contact dust, soil splash)
Sources: Poly Haven CC0 textures in ue_assets_clutter/dl (see CREDITS.md).  run: ~/ai-video/venv/bin/python -I gen_decals.py"""
import os, shutil, numpy as np, cv2
from PIL import Image, ImageDraw, ImageFont, ImageFilter
OUT = '/mnt/c/Users/confido_employee/ue_assets_clutter/decals'
DL = '/mnt/c/Users/confido_employee/ue_assets_clutter/dl'
GD = '/mnt/c/Users/confido_employee/BallisticRange/assets/textures/range/structures/decals'
FONT = '/mnt/c/Users/confido_employee/BallisticRange/range/fonts/DejaVuSans-Bold.ttf'
os.makedirs(OUT, exist_ok=True)
rng = np.random.default_rng(11)
C = 512


def fbm(h, w, scale, oct=5, seed=0):
    r = np.random.default_rng(seed); out = np.zeros((h, w), np.float32); amp = 1.0; tot = 0.0
    for o in range(oct):
        sx = max(2, int(scale * 2 ** o * w / max(h, w))); sy = max(2, int(scale * 2 ** o * h / max(h, w)))
        g = r.random((sy + 1, sx + 1)).astype(np.float32)
        out += cv2.resize(g, (w, h), interpolation=cv2.INTER_CUBIC) * amp; tot += amp; amp *= 0.5
    return out / tot


def ss(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0 + 1e-6), 0, 1); return t * t * (3 - 2 * t)


def tex(name, kind, flip=False):
    p = f'{DL}/{name}/{name}_{kind}_1k.jpg'
    a = cv2.imread(p, cv2.IMREAD_COLOR)[..., ::-1].astype(np.float32) / 255.0
    return a


def crop(a, seed, size=C, scale=1.0):
    r = np.random.default_rng(seed); h, w = a.shape[:2]
    s = int(min(h, w) * min(1.0, scale)); y = r.integers(0, h - s + 1); x = r.integers(0, w - s + 1)
    c = cv2.resize(a[y:y + s, x:x + s], (size, size), interpolation=cv2.INTER_AREA)
    k = r.integers(0, 4)
    return np.rot90(c, k).copy(), k


def blob(seed, rx=0.42, ry=0.42, rough=0.35, soft=0.08, scale=3, cx=0.5, cy=0.5):
    yy, xx = np.mgrid[0:C, 0:C].astype(np.float32) / C
    d = np.sqrt(((xx - cx) / rx) ** 2 + ((yy - cy) / ry) ** 2)
    n = fbm(C, C, scale, 5, seed) - 0.5
    return ss(1.0 + soft, 1.0 - soft, d + n * rough * 2.0)


def rot_n(n, k):
    """rotate an OpenGL tangent normal map image by k*90 deg (np.rot90 CCW) -> rotate the xy vector too"""
    x = n[..., 0] * 2 - 1; y = n[..., 1] * 2 - 1
    for _ in range(k):
        x, y = -y, x
    return np.dstack([x * 0.5 + 0.5, y * 0.5 + 0.5, n[..., 2]])


def edge_fade():
    yy, xx = np.mgrid[0:C, 0:C].astype(np.float32) / C
    return ss(0.0, 0.06, xx) * ss(1.0, 0.94, xx) * ss(0.0, 0.06, yy) * ss(1.0, 0.94, yy)


def save_rgba(name, rgb, a):
    rgb8 = (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint8); a8 = (np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)
    cv2.imwrite(f'{OUT}/{name}.png', np.dstack([rgb8[..., 2], rgb8[..., 1], rgb8[..., 0], a8]))


def save_n(name, n):
    n8 = (np.clip(n, 0, 1) * 255 + 0.5).astype(np.uint8); cv2.imwrite(f'{OUT}/{name}.png', n8[..., ::-1])


def atlas(cells, cols, rows, name, normals=None):
    rgb = np.zeros((rows * C, cols * C, 3), np.float32); al = np.zeros((rows * C, cols * C), np.float32)
    nn = np.dstack([np.full((rows * C, cols * C), 0.5, np.float32)] * 2 + [np.ones((rows * C, cols * C), np.float32)])
    for i, cell in enumerate(cells):
        x, y = (i % cols) * C, (i // cols) * C
        rgb[y:y + C, x:x + C] = cell[0]; al[y:y + C, x:x + C] = cell[1] * edge_fade()
        if len(cell) > 2 and cell[2] is not None:
            nn[y:y + C, x:x + C] = cell[2]
    save_rgba(name, rgb, al)
    if normals:
        save_n(name + '_n', nn)


def surface(src, seed, mask, scale=1.0, gain=1.0):
    d, k = crop(tex(src, 'Diffuse'), seed, scale=scale)
    n, _ = crop(tex(src, 'nor_gl'), seed, scale=scale)
    n = rot_n(n, k)
    n = np.dstack([0.5 + (n[..., 0] - 0.5) * gain, 0.5 + (n[..., 1] - 0.5) * gain, n[..., 2]])
    return d, mask, n


# ---------------------------------------------------------------- ground atlas
G = []
for s in range(3):       # cracked dry mud: alpha follows the crack plates, broken edge
    d, k = crop(tex('mud_cracked_dry_03', 'Diffuse'), 100 + s, scale=0.7)
    lum = d.mean(-1); cracks = ss(0.55, 0.25, lum / (cv2.GaussianBlur(lum, (0, 0), 12) + 1e-3))
    m = blob(10 + s, 0.44, 0.40, 0.45, 0.12, 3) * (0.82 + 0.18 * cracks)
    d = d * np.array([0.92, 0.86, 0.78]) * 0.85
    n, _ = crop(tex('mud_cracked_dry_03', 'nor_gl'), 100 + s, scale=0.7); n = rot_n(n, k)
    G.append((d, m, n))
for s in range(2):       # burnt ground (old burn barrel / tracer fire patch)
    G.append(surface('burned_ground_01', 200 + s, blob(20 + s, 0.43, 0.38, 0.5, 0.15, 4) ** 0.8))
for s in range(3):       # leaf litter: patchy, alpha from leaf density
    d, m, n = surface('dry_decay_leaves', 300 + s, blob(30 + s, 0.45, 0.42, 0.55, 0.2, 4), scale=0.6)
    lum = d.mean(-1); m = m * ss(0.08, 0.25, lum) * (0.6 + 0.4 * (fbm(C, C, 8, 3, 33 + s) > 0.45))
    G.append((d * 0.95, m, n))
for s in range(2):       # gravel spill fan: half-disc from the top edge, dense at the source
    yy, xx = np.mgrid[0:C, 0:C].astype(np.float32) / C
    r = np.sqrt((xx - 0.5) ** 2 + (yy - 0.02) ** 2 * 1.4)
    fan = ss(0.62, 0.15, r + (fbm(C, C, 6, 4, 40 + s) - 0.5) * 0.35)
    d, _, n = surface('gravel_floor', 400 + s, fan, scale=0.5)
    grains = ss(0.35, 0.65, fbm(C, C, 60, 2, 41 + s) * 0.6 + d.mean(-1) * 0.8)
    G.append((d * 0.92, fan * (0.55 + 0.45 * grains), n))
for s in range(2):       # dirt scuffs / trampled soil
    G.append(surface('brown_mud_dry', 500 + s, blob(50 + s, 0.46, 0.30, 0.55, 0.2, 5) * 0.95))
G.append(surface('withered_grass', 600, blob(60, 0.45, 0.43, 0.6, 0.25, 5) * 0.9))
d, m, n = surface('concrete_moss', 700, blob(70, 0.40, 0.33, 0.6, 0.2, 5))
G.append((d * np.array([0.8, 0.85, 0.7]), m * ss(0.3, 0.6, fbm(C, C, 10, 4, 71)), n))
d, m, n = surface('aerial_wood_snips', 800, blob(80, 0.44, 0.40, 0.6, 0.2, 4), scale=0.5)
lum = d.mean(-1); G.append((d, m * ss(0.25, 0.45, lum), n))
yy, xx = np.mgrid[0:C, 0:C].astype(np.float32) / C       # dust drift: elongated soft wedge, densest along the top edge (the object)
dd = ss(0.75, 0.0, yy + (fbm(C, C, 5, 4, 90) - 0.5) * 0.4) * ss(0.0, 0.25, xx) * ss(1.0, 0.75, xx)
d, _, n = surface('brown_mud_dry', 900, dd)
G.append((d * 1.15 + 0.06, dd ** 1.3 * 0.9, np.dstack([0.5 + (n[..., 0] - 0.5) * 0.4, 0.5 + (n[..., 1] - 0.5) * 0.4, n[..., 2]])))
atlas(G, 4, 4, 'T_CLT_Ground', normals=True)

# ---------------------------------------------------------------- puddles / wet stains
Wt = []
for s in range(4):
    m = blob(120 + s, 0.42 if s < 2 else 0.30, 0.30 if s < 2 else 0.42, 0.45, 0.05, 3)
    core = blob(120 + s, 0.34 if s < 2 else 0.22, 0.22 if s < 2 else 0.34, 0.45, 0.05, 3)
    mud, _ = crop(tex('brown_mud_dry', 'Diffuse'), 130 + s)
    col = mud * 0.35 * (1 - core[..., None] * 0.35) + np.array([0.02, 0.02, 0.015]) * core[..., None]
    Wt.append((col, np.maximum(m * 0.75, core)))
atlas(Wt, 2, 2, 'T_CLT_Wet')

# ---------------------------------------------------------------- wall wear
yy, xx = np.mgrid[0:C, 0:C].astype(np.float32) / C
Wl = []
rust, _ = crop(tex('rusty_metal_02', 'Diffuse'), 1)
for s in range(2):       # rust run streaks hanging from a seam/bolt line at the top
    n1 = fbm(C, C, 4, 3, 200 + s)
    streak = np.zeros((C, C), np.float32)
    for k in range(7 + s * 3):
        x0 = rng.uniform(0.1, 0.9); w = rng.uniform(0.02, 0.07); ln = rng.uniform(0.35, 0.98)
        streak = np.maximum(streak, ss(w, 0.0, np.abs(xx - x0 - (n1 - 0.5) * 0.06)) * ss(ln, 0.0, yy) * rng.uniform(0.5, 1.0))
    streak = cv2.GaussianBlur(streak, (0, 0), 2.0)
    src = ss(0.08, 0.0, yy) * 0.8 * (fbm(C, C, 20, 2, 210 + s) > 0.4)
    col = rust * np.array([0.75, 0.55, 0.38]) + np.array([0.08, 0.03, 0.0])
    Wl.append((col, np.clip(streak * 1.25 + src, 0, 1)))
for s in range(2):       # water / grime stains under a roof edge or sill: grey-brown, tide line, drips
    n1 = fbm(C, C, 6, 4, 220 + s)
    body = ss(0.55 + n1 * 0.35, 0.0, yy) * ss(0.0, 0.12, xx) * ss(1.0, 0.88, xx)
    drips = np.zeros((C, C), np.float32)
    for k in range(14):
        x0 = rng.uniform(0.05, 0.95); ln = rng.uniform(0.3, 0.98)
        drips = np.maximum(drips, ss(0.008, 0.0, np.abs(xx - x0)) * ss(ln, 0.0, yy))
    a = np.clip(body * 0.6 + cv2.GaussianBlur(drips, (0, 0), 1.5) * 0.7, 0, 1)
    col = np.dstack([0.16 + n1 * 0.05, 0.15 + n1 * 0.05, 0.13 + n1 * 0.04])
    Wl.append((col, a))
for s in range(2):       # base dirt / splash-back gradient rising from the bottom edge
    n1 = fbm(C, C, 7, 5, 240 + s); mud, _ = crop(tex('brown_mud_dry', 'Diffuse'), 241 + s)
    a = ss(0.25 + n1 * 0.45, 1.0, yy) * (0.75 + 0.25 * fbm(C, C, 30, 2, 243 + s))
    Wl.append((mud * 0.8, a))
for s in range(2):       # chipped paint: small chips showing dark primer / bare steel
    n1 = fbm(C, C, 18, 4, 260 + s); n2 = fbm(C, C, 3, 3, 261 + s)
    chips = ss(0.62, 0.66, n1 + (n2 - 0.5) * 0.4)
    col = np.dstack([0.13 + rust[..., 0] * 0.25, 0.12 + rust[..., 1] * 0.15, 0.11 + rust[..., 2] * 0.1])
    Wl.append((col, chips))
atlas(Wl, 4, 2, 'T_CLT_Wall')

# ---------------------------------------------------------------- spray stencils
TXT = ['LANE 3', 'NO GO', '\u2192', 'X', '25', '100', 'DANGER', 'COLD']
S = []
for i, t in enumerate(TXT):
    im = Image.new('L', (C, C), 0); dr = ImageDraw.Draw(im)
    fs = 330 if len(t) <= 2 else (150 if len(t) <= 4 else 105)
    f = ImageFont.truetype(FONT, fs)
    bb = dr.textbbox((0, 0), t, font=f); w, h = bb[2] - bb[0], bb[3] - bb[1]
    dr.text(((C - w) / 2 - bb[0], (C - h) / 2 - bb[1]), t, fill=255, font=f)
    if t == '\u2192':
        im = Image.new('L', (C, C), 0); dr = ImageDraw.Draw(im)
        dr.polygon([(60, 210), (330, 210), (330, 120), (470, 256), (330, 392), (330, 302), (60, 302)], fill=255)
    if t == 'X':
        im = Image.new('L', (C, C), 0); dr = ImageDraw.Draw(im)
        dr.line([(100, 100), (412, 412)], fill=255, width=60); dr.line([(412, 100), (100, 412)], fill=255, width=60)
    a = np.asarray(im, np.float32) / 255.0
    over = cv2.GaussianBlur(a, (0, 0), 7) * 0.35                     # overspray halo
    speck = (fbm(C, C, 90, 1, 300 + i) > 0.62) * cv2.GaussianBlur(a, (0, 0), 14) * 0.5
    wear = ss(0.25, 0.55, fbm(C, C, 9, 5, 310 + i))                  # faded / scuffed
    drips = np.zeros((C, C), np.float32)
    for k in range(5):
        x0 = rng.integers(60, 450); col_ = a[:, x0]
        ys = np.nonzero(col_ > 0.5)[0]
        if len(ys):
            y0 = ys.max(); ln = rng.integers(15, 70)
            drips[y0:y0 + ln, x0 - 2:x0 + 3] = np.linspace(1, 0, min(ln, C - y0))[:, None]
    al = np.clip(np.maximum(a * (0.45 + 0.55 * wear), over) + speck + drips * 0.8, 0, 1)
    S.append((np.ones((C, C, 3), np.float32) * 0.92, al))
atlas(S, 4, 2, 'T_CLT_Stencil')

# ---------------------------------------------------------------- torn paper / cardboard scraps
P = []
for i in range(4):
    yy, xx = np.mgrid[0:C, 0:C].astype(np.float32) / C
    torn = blob(400 + i, rng.uniform(0.2, 0.42), rng.uniform(0.15, 0.38), 0.25, 0.01, 6, rng.uniform(0.45, 0.55), rng.uniform(0.45, 0.55))
    if i < 3:      # target paper: off-white, grid + ring fragments, a few holes, dirt
        col = np.ones((C, C, 3), np.float32) * np.array([0.86, 0.85, 0.8])
        grid = ((np.abs(((xx * 12) % 1) - 0.5) > 0.47) | (np.abs(((yy * 12) % 1) - 0.5) > 0.47))
        col[grid] *= np.array([0.75, 0.8, 0.9])
        r = np.sqrt((xx - rng.uniform(0.2, 0.8)) ** 2 + (yy - rng.uniform(0.2, 0.8)) ** 2)
        ring = np.abs(((r * 14) % 1) - 0.5) > 0.45; col[ring] *= 0.35
        for k in range(rng.integers(2, 6)):
            hx, hy = rng.uniform(0.25, 0.75), rng.uniform(0.25, 0.75)
            torn *= ss(0.012, 0.02, np.sqrt((xx - hx) ** 2 + (yy - hy) ** 2))
    else:          # wet cardboard scrap
        mud, _ = crop(tex('brown_mud_dry', 'Diffuse'), 410)
        col = np.ones((C, C, 3), np.float32) * np.array([0.55, 0.42, 0.28])
        col *= (0.85 + 0.15 * ((np.sin(xx * 160) > 0)[..., None]))
    dirt = fbm(C, C, 6, 4, 420 + i)[..., None]
    col = col * (0.75 + 0.3 * dirt)
    P.append((col, torn))
atlas(P, 2, 2, 'T_CLT_Paper')

for src, dst in (('tyre_tracks.png', 'T_CLT_Tyre.png'), ('contact_dust.png', 'T_CLT_Dust.png'), ('splash_soil.png', 'T_CLT_Splash.png')):
    shutil.copy(f'{GD}/{src}', f'{OUT}/{dst}')
print('done', sorted(os.listdir(OUT)))
