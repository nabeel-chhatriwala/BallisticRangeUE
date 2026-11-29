# BOOM agent: procedural textures for /Game/BRBoom (watermelon rind / flesh, decal atlas, binary-target jar label).
#   ~/ai-video/venv/bin/python -I /mnt/c/Users/confido_employee/ue_scripts/boom/gen_tex.py
# Output: ue_scripts/boom/tex/*.png (imported by import_boom.py).
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tex")
os.makedirs(OUT, exist_ok=True)
rng = np.random.default_rng(7)


def pnoise(h, w, scale_px, seed, aniso=(1.0, 1.0)):
    """Periodic (tileable) band-limited noise in [-1, 1]-ish, feature size ~scale_px (FFT filtered white noise)."""
    r = np.random.default_rng(seed)
    x = r.standard_normal((h, w))
    fy = np.fft.fftfreq(h)[:, None] * aniso[1]
    fx = np.fft.fftfreq(w)[None, :] * aniso[0]
    f = np.sqrt(fx * fx + fy * fy)
    f0 = 1.0 / max(scale_px, 1.0)
    filt = np.exp(-(f / f0) ** 2)
    y = np.real(np.fft.ifft2(np.fft.fft2(x) * filt))
    y /= (np.std(y) + 1e-9) * 2.5
    return y


def fbm(h, w, base_px, octaves, seed, gain=0.5, aniso=(1.0, 1.0)):
    acc = np.zeros((h, w)); amp = 1.0; tot = 0.0; s = base_px
    for o in range(octaves):
        acc += amp * pnoise(h, w, s, seed + o * 17, aniso); tot += amp
        amp *= gain; s = max(s / 2.0, 1.0)
    return acc / tot


def srgb_to_lin(c):
    c = np.asarray(c, float) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def lin_to_srgb8(c):
    c = np.clip(c, 0, 1)
    s = np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)
    return (np.clip(s, 0, 1) * 255 + 0.5).astype(np.uint8)


def save_rgb(lin, name):
    Image.fromarray(lin_to_srgb8(lin)).save(os.path.join(OUT, name))


def save_raw(arr8, name):
    Image.fromarray(arr8).save(os.path.join(OUT, name))


def height_to_normal(hm, strength):
    gx = (np.roll(hm, -1, 1) - np.roll(hm, 1, 1)) * 0.5 * strength
    gy = (np.roll(hm, -1, 0) - np.roll(hm, 1, 0)) * 0.5 * strength
    n = np.dstack([-gx, gy, np.ones_like(hm)])   # DirectX-style green (UE)
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    return ((n * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


# ───────────────────────────────────────────── rind (U = around the long axis, V = pole to pole)
def rind():
    H, W = 1024, 2048
    v = (np.arange(H)[:, None] + 0.5) / H
    u = (np.arange(W)[None, :] + 0.5) / W
    theta = v * np.pi
    nst = 14
    # stripe coordinate: wavy along the length, jagged edges (crimson-sweet / jubilee type dark stripes)
    wav = 0.022 * fbm(H, W, 220, 3, 11) + 0.010 * fbm(H, W, 60, 3, 12)
    su = (u + wav) * nst
    d = np.abs(su - np.round(su))                     # 0 at stripe centre, 0.5 between
    jag = 0.07 * fbm(H, W, 14, 4, 13, aniso=(1.0, 0.35)) + 0.05 * fbm(H, W, 5, 2, 14)
    width = 0.27 + 0.05 * fbm(H, W, 300, 2, 15) + 0.04 * np.sin(theta * 3.0)
    dark = 1.0 - smooth(width - 0.03, width + 0.03, d + jag)
    # thin vein network inside the light bands
    vein = smooth(0.25, 0.65, np.abs(fbm(H, W, 18, 3, 16, aniso=(1.0, 0.25))))
    vein = (1.0 - vein) * 0.55
    light_c = srgb_to_lin([88, 124, 52])
    dark_c = srgb_to_lin([17, 40, 14])
    mid_c = srgb_to_lin([46, 78, 30])
    base = light_c[None, None, :] * np.ones((H, W, 1))
    base = base * (1 - vein[..., None]) + mid_c * vein[..., None]
    col = base * (1 - dark[..., None]) + dark_c * dark[..., None]
    # mottling / speckle, slight hue drift
    mot = fbm(H, W, 40, 4, 17)
    col *= (1.0 + 0.16 * mot)[..., None]
    sp = pnoise(H, W, 1.5, 18)
    col *= (1.0 + 0.07 * sp)[..., None]
    # field spot (where it lay on the ground): bottom = U 0.75, middle of the length
    du = np.minimum(np.abs(u - 0.75), 1 - np.abs(u - 0.75)) / 0.075
    dv = (v - 0.5) / 0.20
    fs = np.exp(-(du ** 2 + dv ** 2) ** 1.4) * (0.85 + 0.25 * fbm(H, W, 30, 3, 19))
    fs = np.clip(fs, 0, 1)
    spot = srgb_to_lin([214, 196, 120])
    col = col * (1 - fs[..., None]) + spot * fs[..., None]
    # stem / blossom scars at the poles
    for v0, rad, c in ((0.0, 0.035, [96, 80, 42]), (1.0, 0.03, [120, 108, 66])):
        rr = np.abs(v - v0) / rad
        k = np.clip(1.0 - rr, 0, 1) ** 0.7
        col = col * (1 - k[..., None]) + srgb_to_lin(c) * k[..., None]
    save_rgb(col, "T_BRBoom_RindD.png")
    # normal: pores + faint ribbing along the stripes + bumpy field spot
    hm = 0.6 * pnoise(H, W, 1.2, 21) + 0.8 * fbm(H, W, 6, 3, 22) + 1.5 * fbm(H, W, 80, 2, 23) + 0.6 * dark + 1.2 * fs * fbm(H, W, 4, 2, 24)
    save_raw(height_to_normal(hm, 1.6), "T_BRBoom_RindN.png")


# ───────────────────────────────────────────── flesh (tileable, 12 cm per tile)
def flesh():
    N = 1024
    px_cm = N / 12.0
    yy, xx = np.mgrid[0:N, 0:N].astype(float)
    # crystalline cells (Worley F2-F1 on a periodic lattice)
    npts = 2600
    pts = rng.random((npts, 2)) * N
    from scipy.spatial import cKDTree
    tiles = np.concatenate([pts + np.array([dx, dy]) * N for dx in (-1, 0, 1) for dy in (-1, 0, 1)])
    tree = cKDTree(tiles)
    q = np.stack([xx.ravel(), yy.ravel()], 1)
    dd, ii = tree.query(q, k=2)
    f1 = dd[:, 0].reshape(N, N); f2 = dd[:, 1].reshape(N, N)
    cellid = (ii[:, 0] % npts).reshape(N, N)
    edge = smooth(0.0, 4.0, f2 - f1)                 # 0 on cell walls
    cellv = np.random.default_rng(3).random(npts)[cellid]
    red = srgb_to_lin([212, 40, 52])
    red2 = srgb_to_lin([235, 82, 88])
    deep = srgb_to_lin([168, 22, 34])
    lo = fbm(N, N, 90, 3, 31)
    col = red * np.ones((N, N, 1))
    col = col * (1 - (0.5 + 0.5 * lo)[..., None] * 0.5) + deep * ((0.5 + 0.5 * lo)[..., None] * 0.5)
    col = col * (0.88 + 0.18 * cellv[..., None]) * (1.0 + 0.10 * fbm(N, N, 2, 2, 33))[..., None]
    col = col * (1 - (1 - edge)[..., None] * 0.14) + red2 * ((1 - edge)[..., None] * 0.14)   # glistening cell walls
    hm = edge * 0.8 + cellv * 0.4 + 0.3 * fbm(N, N, 3, 2, 32)
    # seeds: black teardrops ~7 x 4.5 mm, a few pale immature ones
    seedmask = np.zeros((N, N)); seedcol = np.zeros((N, N, 3)); seedh = np.zeros((N, N))
    r2 = np.random.default_rng(5)
    for k in range(16):
        cx, cy = r2.random(2) * N
        ang = r2.random() * np.pi * 2
        L = (0.62 + 0.18 * r2.random()) * px_cm * (0.55 if k >= 12 else 1.0)
        Wd = L * 0.6
        for ox in (-N, 0, N):
            for oy in (-N, 0, N):
                X = xx - (cx + ox); Y = yy - (cy + oy)
                a = X * np.cos(ang) + Y * np.sin(ang); b = -X * np.sin(ang) + Y * np.cos(ang)
                t = a / (L * 0.5)
                wl = (Wd * 0.5) * np.clip(1 - t * t, 0, 1) ** 0.5 * (1 - 0.35 * t)   # teardrop
                inside = (np.abs(t) <= 1) & (np.abs(b) <= wl)
                m = np.where(inside, smooth(0.0, 0.25, 1 - np.abs(b) / np.maximum(wl, 1e-3)), 0)
                seedmask = np.maximum(seedmask, m)
                sc = srgb_to_lin([238, 226, 196]) if k >= 12 else srgb_to_lin([16, 11, 9])
                if k < 12:
                    hl = np.exp(-(((a - L * 0.1) / (L * 0.18)) ** 2 + ((b + wl * 0.3) / (Wd * 0.12 + 1e-3)) ** 2))
                    sc = sc[None, None, :] + 0.25 * hl[..., None] * inside[..., None]
                seedcol = np.where(m[..., None] > 0, sc if np.ndim(sc) == 3 else sc[None, None, :] * np.ones((N, N, 1)), seedcol)
                seedh = np.maximum(seedh, m * 2.0)
    col = col * (1 - seedmask[..., None]) + seedcol * seedmask[..., None]
    save_rgb(col, "T_BRBoom_FleshD.png")
    save_raw(height_to_normal(hm + seedh, 1.4), "T_BRBoom_FleshN.png")


# ───────────────────────────────────────────── decal atlas: 0 juice splat, 1 scorch, 2 rind cracks, 3 powder spill
def atlas():
    C = 1024
    out = np.zeros((2 * C, 2 * C, 4), np.uint8)
    yy, xx = np.mgrid[0:C, 0:C].astype(float)
    X = (xx + 0.5) / C * 2 - 1; Y = (yy + 0.5) / C * 2 - 1
    R = np.sqrt(X * X + Y * Y); A = np.arctan2(Y, X)

    def put(cell, gray, alpha):
        cx, cy = cell % 2, cell // 2
        g = (np.clip(gray, 0, 1) * 255 + 0.5).astype(np.uint8)
        a = (np.clip(alpha, 0, 1) * 255 + 0.5).astype(np.uint8)
        out[cy * C:(cy + 1) * C, cx * C:(cx + 1) * C] = np.dstack([g, g, g, a])

    # juice: main irregular blob + radial spatter droplets + thin streaks
    n1 = fbm(C, C, 60, 4, 41)
    blob = smooth(0.42, 0.36, R + 0.12 * n1)
    sp = np.zeros((C, C))
    r3 = np.random.default_rng(9)
    for i in range(150):
        ang = r3.random() * 2 * np.pi; dist = 0.3 + 0.62 * r3.random() ** 0.8
        rad = (0.006 + 0.03 * r3.random() ** 2.5) * (1.2 - dist)
        px, py = np.cos(ang) * dist, np.sin(ang) * dist
        el = 1.0 + 2.5 * r3.random()   # elongated along the radius
        ca, sa = np.cos(ang), np.sin(ang)
        a_ = (X - px) * ca + (Y - py) * sa; b_ = -(X - px) * sa + (Y - py) * ca
        d = np.sqrt((a_ / el) ** 2 + b_ ** 2)
        sp = np.maximum(sp, smooth(rad, rad * 0.6, d))
    streak = np.zeros((C, C))
    for i in range(26):
        ang = r3.random() * 2 * np.pi
        da = np.abs(np.angle(np.exp(1j * (A - ang))))
        w = 0.004 + 0.01 * r3.random()
        L = 0.45 + 0.45 * r3.random()
        streak = np.maximum(streak, smooth(w, 0, da * R) * smooth(L, L - 0.2, R) * smooth(0.25, 0.35, R))
    a = np.clip(np.maximum(blob, np.maximum(sp, streak * 0.8)), 0, 1)
    g = 0.55 + 0.35 * smooth(0.5, 0.0, R) + 0.1 * fbm(C, C, 8, 2, 42)
    put(0, g, a)
    # scorch: dark centre, streaky rays, soft ragged edge
    rays = 0.5 + 0.5 * fbm(C, C, 6, 3, 43, aniso=(1.0, 1.0))
    ang_n = np.interp((A + np.pi) / (2 * np.pi) * 512, np.arange(513), np.concatenate([r3.random(512), r3.random(1)]))
    ang_n = np.convolve(np.concatenate([ang_n] * 3), np.ones(5) / 5, "same")[len(ang_n):2 * len(ang_n)] if False else ang_n
    edge = 0.62 + 0.22 * ang_n + 0.08 * fbm(C, C, 30, 3, 44)
    a = smooth(edge, edge * 0.45, R) * (0.75 + 0.25 * rays)
    g = 0.15 + 0.5 * smooth(0.1, 0.9, R) + 0.15 * fbm(C, C, 10, 3, 45)
    put(1, g, a)
    # cracks: branching dark lines from the centre (random walks)
    img = Image.new("L", (C, C), 0); d = ImageDraw.Draw(img)
    for i in range(9):
        ang = r3.random() * 2 * np.pi
        x, y = C / 2 + r3.normal() * 8, C / 2 + r3.normal() * 8
        w = 7
        L = int(30 + 25 * r3.random())
        for s in range(L):
            ang += r3.normal() * 0.35
            nx, ny = x + np.cos(ang) * 11, y + np.sin(ang) * 11
            d.line([(x, y), (nx, ny)], fill=255, width=max(1, int(w)))
            if r3.random() < 0.08:
                ba = ang + (r3.random() - 0.5) * 2.0; bx, by = nx, ny
                for t in range(int(6 + 10 * r3.random())):
                    ba += r3.normal() * 0.4
                    ex, ey = bx + np.cos(ba) * 9, by + np.sin(ba) * 9
                    d.line([(bx, by), (ex, ey)], fill=200, width=max(1, int(w * 0.5)))
                    bx, by = ex, ey
            x, y = nx, ny
            w = max(1.0, w * 0.965)
            if x < 20 or y < 20 or x > C - 20 or y > C - 20:
                break
    cr = np.asarray(img.filter(ImageFilter.GaussianBlur(1.2)), float) / 255
    put(2, 0.15 + 0.2 * fbm(C, C, 6, 2, 46), cr * smooth(1.0, 0.8, R))
    # powder spill: granular grey speckle pile
    gr = pnoise(C, C, 1.0, 47)
    pile = smooth(0.7, 0.2, R + 0.15 * fbm(C, C, 40, 3, 48))
    a = np.clip(pile * (0.6 + 0.4 * (gr > -0.1)) + 0.5 * (gr > 0.45) * smooth(0.95, 0.6, R), 0, 1)
    put(3, 0.75 + 0.25 * gr, a)
    Image.fromarray(out, "RGBA").save(os.path.join(OUT, "T_BRBoom_DecalAtlas.png"))


# ───────────────────────────────────────────── jar label (U around, V bottom->top of the jar side)
def label():
    W, H = 1024, 512
    img = Image.new("RGB", (W, H), (236, 236, 230))
    d = ImageDraw.Draw(img)
    # translucent HDPE: faint vertical mould lines / mottling handled in the shader; label band 22..78 % of the height
    top, bot = int(H * 0.22), int(H * 0.78)
    d.rectangle([0, top, W, bot], fill=(250, 250, 246))
    d.rectangle([0, top, W, top + 34], fill=(224, 96, 24))
    d.rectangle([0, bot - 34, W, bot], fill=(224, 96, 24))
    try:
        fb = ImageFont.truetype("/mnt/c/Windows/Fonts/impact.ttf", 70)
        fm = ImageFont.truetype("/mnt/c/Windows/Fonts/arialbd.ttf", 26)
        fs = ImageFont.truetype("/mnt/c/Windows/Fonts/arial.ttf", 18)
    except Exception:
        fb = fm = fs = ImageFont.load_default()
    for x0 in (30, 30 + W // 2):
        d.text((x0, top + 48), "BINARY", font=fb, fill=(20, 20, 20))
        d.text((x0, top + 120), "EXPLODING TARGET", font=fm, fill=(20, 20, 20))
        d.text((x0, top + 158), "MIX BEFORE USE  -  RIFLE ONLY", font=fs, fill=(60, 60, 60))
        d.text((x0, top + 182), "SHOOT FROM 100 M OR MORE", font=fs, fill=(60, 60, 60))
        d.polygon([(x0 + 380, top + 60), (x0 + 440, top + 160), (x0 + 320, top + 160)], outline=(20, 20, 20), fill=(250, 200, 30))
        d.text((x0 + 372, top + 98), "!", font=fm, fill=(20, 20, 20))
    img.save(os.path.join(OUT, "T_BRBoom_Label.png"))


if __name__ == "__main__":
    which = sys.argv[1:] or ["rind", "flesh", "atlas", "label"]
    for w in which:
        globals()[w]()
        print("done", w)
