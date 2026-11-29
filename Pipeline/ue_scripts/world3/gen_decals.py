"""WORLD3 procedural decal atlases (RGBA: sRGB colour + opacity; *_n: OpenGL normal) -> C:/Users/confido_employee/ue_assets_world/decals
  T_W3_LaneNums   8 x 1 cells (lanes 1..7 + 'X'), worn yellow stencil paint, 2048 x 256
  T_W3_Oil        2 x 2 oil / fuel stains (dark core, dry halo), 2048
  T_W3_Holes      4 x 4 bullet holes in timber (black hole, torn fibres, lead smear), 2048 (+ _n normal)
  T_W3_RustRun    4 x 1 rust run-off streaks (vertical), 2048 x 1024
run: ~/ai-video/venv/bin/python -I gen_decals.py"""
import os, numpy as np, cv2
from PIL import Image, ImageDraw, ImageFont
OUT = '/mnt/c/Users/confido_employee/ue_assets_world/decals'
os.makedirs(OUT, exist_ok=True)
FONT = '/mnt/c/Users/confido_employee/BallisticRange/range/fonts/DejaVuSans-Bold.ttf'
rng = np.random.default_rng(7)


def fbm(h, w, scale, oct=5, seed=0):
    r = np.random.default_rng(seed)
    out = np.zeros((h, w), np.float32); amp = 1.0; tot = 0.0
    for o in range(oct):
        s = max(2, int(scale * 2 ** o)); sy = max(2, int(s * h / w)) if w >= h else s; sx = s if w >= h else max(2, int(s * w / h))
        g = r.random((sy + 1, sx + 1)).astype(np.float32)
        out += cv2.resize(g, (w, h), interpolation=cv2.INTER_CUBIC) * amp
        tot += amp; amp *= 0.5
    return out / tot


def save_rgba(name, rgb, a):
    rgb8 = (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint8); a8 = (np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)
    cv2.imwrite(f'{OUT}/{name}.png', np.dstack([rgb8[..., 2], rgb8[..., 1], rgb8[..., 0], a8]))


def save_normal(name, h, strength):
    gy, gx = np.gradient(h.astype(np.float32))
    n = np.dstack([-gx * strength, gy * strength, np.ones_like(h)])       # OpenGL: +Y up (image rows go down)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    n8 = ((n * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)
    cv2.imwrite(f'{OUT}/{name}.png', n8[..., ::-1])


# ---------------------------------------------------------------- lane numbers
C = 256
im = Image.new('L', (C * 8, C), 0); d = ImageDraw.Draw(im)
font = ImageFont.truetype(FONT, 200)
for i, t in enumerate(['1', '2', '3', '4', '5', '6', '7', 'X']):
    bb = d.textbbox((0, 0), t, font=font)
    d.text((i * C + (C - (bb[2] - bb[0])) / 2 - bb[0], (C - (bb[3] - bb[1])) / 2 - bb[1]), t, fill=255, font=font)
a = np.asarray(im).astype(np.float32) / 255.0
H, W = a.shape
edge = cv2.GaussianBlur(a, (0, 0), 1.6)
n1 = fbm(H, W, 24, 5, 1); n2 = fbm(H, W, 96, 3, 2)
a = np.clip((edge - 0.5 + (n2 - 0.5) * 0.35) * 6 + 0.5, 0, 1)                 # ragged stencil edge
wear = np.clip((n1 - 0.36) * 5.0, 0, 1) * np.clip((n2 - 0.25) * 4, 0, 1)       # foot-traffic wear
a *= 0.35 + 0.65 * wear
col = np.dstack([np.full_like(a, 0.84), np.full_like(a, 0.66), np.full_like(a, 0.13)]) * (0.85 + 0.25 * n2[..., None])
# floor decals project mirrored (seen from the receiving side): mirror every cell horizontally
for i in range(8):
    a[:, i * C:(i + 1) * C] = a[:, i * C:(i + 1) * C][:, ::-1].copy(); col[:, i * C:(i + 1) * C] = col[:, i * C:(i + 1) * C][:, ::-1].copy()
save_rgba('T_W3_LaneNums', col, a * 0.95)

# ---------------------------------------------------------------- oil stains
S = 1024
cells = []
for k in range(4):
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32) / S - 0.5
    n = fbm(S, S, 5, 6, 10 + k)
    r = np.hypot(xx * (1 + 0.3 * k % 2), yy) / 0.42
    blob = np.clip(1.0 - r + (n - 0.5) * 0.9, 0, 1)
    core = np.clip((blob - 0.35) * 3.0, 0, 1)
    halo = np.clip(blob * 2.5, 0, 1) * (1 - core)
    drops = (fbm(S, S, 60, 2, 20 + k) > 0.7).astype(np.float32) * np.clip(1.2 - r, 0, 1)
    a = np.clip(core * 0.92 + halo * 0.4 + drops * 0.5, 0, 1) * np.clip((0.5 - np.maximum(abs(xx), abs(yy))) * 12, 0, 1)
    rgb = np.dstack([np.full_like(a, 0.05), np.full_like(a, 0.045), np.full_like(a, 0.04)]) * (0.8 + 0.6 * n[..., None])
    rgb = rgb * core[..., None] + np.array([0.16, 0.14, 0.11]) * (1 - core[..., None])
    cells.append((rgb, a))
rgb = np.zeros((2 * S, 2 * S, 3), np.float32); A = np.zeros((2 * S, 2 * S), np.float32)
for k, (c, a) in enumerate(cells):
    y, x = (k // 2) * S, (k % 2) * S
    rgb[y:y + S, x:x + S] = c; A[y:y + S, x:x + S] = a
save_rgba('T_W3_Oil', rgb, A)

# ---------------------------------------------------------------- bullet holes in timber
S = 512
rgb = np.zeros((4 * S, 4 * S, 3), np.float32); A = np.zeros((4 * S, 4 * S), np.float32); Hh = np.zeros((4 * S, 4 * S), np.float32)
for k in range(16):
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32) / S - 0.5
    ang = np.arctan2(yy, xx); r = np.hypot(xx, yy)
    cal = 0.075 + 0.035 * rng.random()                                     # hole radius (cell = 1 -> decal size)
    spl = fbm(1, 720, 40, 4, 100 + k)[0]
    spl = spl[((ang + np.pi) / (2 * np.pi) * 719).astype(int)]
    tear = cal * (1.5 + 2.2 * spl ** 2)                                     # splinter ring radius per angle
    hole = (r < cal * (0.9 + 0.2 * spl)).astype(np.float32)
    ring = np.clip((tear - r) / (tear * 0.35), 0, 1) * (1 - hole)
    fib = fbm(S, S, 80, 3, 200 + k)
    lead = np.clip((cal * 3.2 - r) / (cal * 1.5), 0, 1) * (fbm(S, S, 30, 4, 300 + k) > 0.55)
    raw = np.array([0.55, 0.43, 0.30]) * (0.8 + 0.4 * fib[..., None])     # fresh torn wood (bright)
    c = raw * ring[..., None] + np.array([0.02, 0.018, 0.016]) * hole[..., None]
    c = c * (1 - lead[..., None] * 0.6) + np.array([0.25, 0.25, 0.26]) * lead[..., None] * 0.6
    a = np.clip(hole + ring * (0.6 + 0.4 * fib) + lead * 0.5, 0, 1)
    a *= np.clip((0.5 - np.maximum(abs(xx), abs(yy))) * 10, 0, 1)
    h = -hole * 1.0 + ring * (0.25 * fib) - np.clip(1 - r / (tear + 1e-3), 0, 1) * 0.15
    y, x = (k // 4) * S, (k % 4) * S
    rgb[y:y + S, x:x + S] = c; A[y:y + S, x:x + S] = a; Hh[y:y + S, x:x + S] = cv2.GaussianBlur(h, (0, 0), 1.2)
save_rgba('T_W3_Holes', rgb, A)
save_normal('T_W3_Holes_n', Hh, 40.0)

# ---------------------------------------------------------------- rust run-off streaks (vertical, source at the top)
Hh_, Ww = 1024, 512
rgb = np.zeros((Hh_, 4 * Ww, 3), np.float32); A = np.zeros((Hh_, 4 * Ww), np.float32)
for k in range(4):
    yy, xx = np.mgrid[0:Hh_, 0:Ww].astype(np.float32)
    v = yy / Hh_; u = xx / Ww - 0.5
    cols = fbm(1, Ww, 30, 4, 400 + k)[0]
    lenv = 0.35 + 0.65 * fbm(1, Ww, 8, 3, 500 + k)[0]                       # streak length per column
    streak = np.clip((cols[None, :] - 0.45) * 3, 0, 1) * np.clip((lenv[None, :] - v) / 0.25, 0, 1)
    streak *= np.clip(1 - abs(u) * 2.2, 0, 1) * np.clip(v * 30, 0, 1)
    n = fbm(Hh_, Ww, 20, 5, 600 + k)
    a = np.clip(streak * (0.55 + 0.6 * n), 0, 1)
    c = np.dstack([0.32 + 0.12 * n, 0.14 + 0.05 * n, 0.05 + 0.02 * n])
    rgb[:, k * Ww:(k + 1) * Ww] = c; A[:, k * Ww:(k + 1) * Ww] = a
save_rgba('T_W3_RustRun', rgb, A)
print('decals written', sorted(os.listdir(OUT)))
