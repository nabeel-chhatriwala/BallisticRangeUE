# W2 VFX: baked dust flipbooks for the forward-lit (per-pixel VSM shadowed) dust material.
#   T_BRV_Puff  8x8 frames x 128 px: an impact puff that bursts, billows, expands and thins into wisps
#   T_BRV_Haze  4x4 frames x 128 px: soft drifting haze (lingering powder)
# Channels: R,G = sprite-space normal x,y (0.5 + 0.5 n; derived from the optical-depth height field, so the puff shades like a
# billowing volume under a per-pixel light), B = self-occlusion (thick core darker for the ambient term), A = opacity.
# usage: ~/ai-video/venv/bin/python -I gen_flipbooks.py  -> tex/*.png (+ tex/preview_*.png lit with a fake sun)
import os
import numpy as np
from PIL import Image

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tex")
os.makedirs(OUT, exist_ok=True)
rng = np.random.default_rng(1126)
LAT = rng.random((64, 64, 64)).astype(np.float32)


def vnoise(x, y, z):
    """smooth 3D value noise on a periodic 64^3 lattice; x, y, z float arrays"""
    xi, yi, zi = np.floor(x).astype(int), np.floor(y).astype(int), np.floor(z).astype(int)
    xf, yf, zf = x - xi, y - yi, z - zi
    u, v, w = xf * xf * (3 - 2 * xf), yf * yf * (3 - 2 * yf), zf * zf * (3 - 2 * zf)
    def L(a, b, c):
        return LAT[a % 64, b % 64, c % 64]
    c000, c100, c010, c110 = L(xi, yi, zi), L(xi + 1, yi, zi), L(xi, yi + 1, zi), L(xi + 1, yi + 1, zi)
    c001, c101, c011, c111 = L(xi, yi, zi + 1), L(xi + 1, yi, zi + 1), L(xi, yi + 1, zi + 1), L(xi + 1, yi + 1, zi + 1)
    x00 = c000 + (c100 - c000) * u; x10 = c010 + (c110 - c010) * u
    x01 = c001 + (c101 - c001) * u; x11 = c011 + (c111 - c011) * u
    y0 = x00 + (x10 - x00) * v; y1 = x01 + (x11 - x01) * v
    return y0 + (y1 - y0) * w


def fbm(x, y, z, oct=5, lac=2.03, gain=0.5):
    s, a, f, n = 0.0, 1.0, 1.0, 0.0
    for o in range(oct):
        s = s + a * vnoise(x * f + o * 17.3, y * f + o * 9.1, z * f + o * 5.7)
        n += a
        a *= gain
        f *= lac
    return s / n


def frame(t, kind, R):
    """optical depth tau over [-0.5, 0.5]^2 at life fraction t"""
    g = (np.arange(R) + 0.5) / R - 0.5
    X, Y = np.meshgrid(g, -g)   # Y up
    tt = t * 3.0                 # noise time
    # domain warp: billows curl outward as it grows
    wx = fbm(X * 4 + 3.1, Y * 4 + 1.7, tt + 0.0, 4) - 0.5
    wy = fbm(X * 4 + 8.3, Y * 4 + 4.2, tt + 2.0, 4) - 0.5
    Xw, Yw = X + wx * (0.10 + 0.12 * t), Y + wy * (0.10 + 0.12 * t)
    tau = np.zeros_like(X)
    if kind == "puff":
        brng = np.random.default_rng(7)
        nb = 18
        grow = 1.0 - (1.0 - t) ** 2.4          # fast at first, then stalls
        # fine turbulent warp on top of the billow warp: torn, wispy edges instead of cotton balls
        fx = fbm(Xw * 11 + 5.0, Yw * 11 + 2.0, tt * 1.8 + 4, 3) - 0.5
        fy = fbm(Xw * 11 + 9.0, Yw * 11 + 7.0, tt * 1.8 + 6, 3) - 0.5
        Xf, Yf = Xw + fx * (0.03 + 0.05 * t), Yw + fy * (0.03 + 0.05 * t)
        for k in range(nb):
            a = brng.uniform(0, 2 * np.pi)
            d = brng.uniform(0.0, 1.0) ** 0.6
            cx = np.cos(a) * d * 0.24 * grow
            cy = np.sin(a) * d * 0.19 * grow + 0.05 * grow - 0.05
            r = (0.025 + 0.15 * grow) * brng.uniform(0.5, 1.15)
            amp = brng.uniform(0.5, 1.2) * (0.35 + 0.65 * (1 - t) ** 1.4) / (r / 0.1) ** 1.1
            tau += amp * np.exp(-((Xf - cx) ** 2 + (Yf - cy) ** 2) / (r * r))
        tau *= 0.6
        # erosion: high-frequency breakup grows as it thins (wisps, holes)
        n = fbm(Xf * 9 + 11.0, Yf * 9 + 3.0, tt * 1.6 + 7, 5)
        n2 = fbm(Xf * 22 + 1.0, Yf * 22 + 8.0, tt * 2.0 + 2, 3)
        tau *= np.clip(0.2 + 1.5 * n + 0.35 * (n2 - 0.5) - 0.6 * t, 0, None) ** (1.0 + 1.8 * t)
        tau *= 5.0
    else:  # haze
        n = fbm(Xw * 3 + 2.0, Yw * 3 + 5.0, tt * 0.5 + 3, 5)
        n2 = fbm(Xw * 9 + 6.0, Yw * 9 + 1.0, tt * 0.7 + 9, 4)
        r2 = X * X + Y * Y
        env = np.exp(-r2 / (0.045 + 0.02 * t))
        tau = env * np.clip(n * 1.8 - 0.45 + 0.5 * (n2 - 0.5), 0, None) ** 1.3 * (2.2 - 0.6 * t)
    # window: never reach the cell border
    e = np.minimum(np.minimum(X + 0.5, 0.5 - X), np.minimum(Y + 0.5, 0.5 - Y))
    tau *= np.clip(e / 0.12, 0, 1) ** 1.5
    return tau


def blur(a, k=2):
    for _ in range(k):
        a = (a + np.roll(a, 1, 0) + np.roll(a, -1, 0) + np.roll(a, 1, 1) + np.roll(a, -1, 1)) / 5.0
    return a


def bake(kind, cols, rows, R, name):
    N = cols * rows
    img = np.zeros((rows * R, cols * R, 4), np.float32)
    prev = np.zeros((rows * R, cols * R, 3), np.float32)
    L = np.array([0.55, 0.65, 0.52]); L /= np.linalg.norm(L)
    for i in range(N):
        t = i / (N - 1)
        tau = frame(t, kind, R)
        alpha = 1.0 - np.exp(-tau)
        h = blur(np.sqrt(np.maximum(tau, 0)), 6)            # height field of the thickness
        gy, gx = np.gradient(h)
        s = 6.0 if kind == "puff" else 3.0
        # soft, bounded normals: a dusty volume scatters a lot (no hard terminator)
        nx, ny = np.tanh(-gx * R / s * 0.18) * 0.8, np.tanh(gy * R / s * 0.18) * 0.8   # image rows go down: +ny = up
        nz = np.ones_like(nx)
        ln = np.sqrt(nx * nx + ny * ny + nz * nz)
        nx, ny, nz = nx / ln, ny / ln, nz / ln
        occ = 0.55 + 0.45 * np.exp(-0.25 * tau)
        r0, c0 = (i // cols) * R, (i % cols) * R
        img[r0:r0 + R, c0:c0 + R, 0] = nx * 0.5 + 0.5
        img[r0:r0 + R, c0:c0 + R, 1] = ny * 0.5 + 0.5
        img[r0:r0 + R, c0:c0 + R, 2] = occ
        img[r0:r0 + R, c0:c0 + R, 3] = alpha
        lit = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1) * 0.8 * (0.5 + 0.5 * occ) + 0.25 * occ
        for ch, col in enumerate((0.78, 0.74, 0.68)):
            bg = 0.12 if (i // cols + i % cols) % 2 else 0.2
            prev[r0:r0 + R, c0:c0 + R, ch] = bg * (1 - alpha) + lit * col * alpha
    Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(OUT, name + ".png"))
    Image.fromarray((np.clip(prev, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8), "RGB").save(os.path.join(OUT, "preview_" + name + ".png"))
    print(name, img.shape, "alpha max", float(img[..., 3].max()))


bake("puff", 8, 8, 128, "T_BRV_Puff2")
bake("haze", 4, 4, 128, "T_BRV_Haze2")
