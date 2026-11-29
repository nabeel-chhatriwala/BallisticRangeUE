"""W2 SURFACE: tileable interior (cut-face) textures for M_BRS_Interior (object-space triplanar).

usage: ~/ai-video/venv/bin/python -I gen_interior.py <poly_haven_dir> <out_dir>
Per set <S>: T_BRSI_<S>_D (sRGB RGB detail, per-channel mean 0.5 -> the material multiplies 2*D by the material's interior
colour, so the physical colour stays data-driven), T_BRSI_<S>_N (normal, x = +U, y = +V/rows-down = DirectX convention),
T_BRSI_<S>_R (linear: R roughness, G AO, B height).
Sources: Poly Haven CC0 (polyhaven.com, CC0 1.0): plywood (Wood side grain), gravel_embedded_concrete (Concrete), rock_01
(Rock); everything else procedural.
"""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

S = 1024


def load(path, mode="RGB"):
    im = Image.open(path).convert(mode).resize((S, S), Image.LANCZOS)
    return np.asarray(im).astype(np.float64) / 255.0


def tile_fbm(rng, base, octaves=5, gain=0.5, aniso=(1, 1)):
    """tileable fbm via FFT-filtered noise; aniso (sx, sy) stretches features"""
    acc = np.zeros((S, S))
    amp, tot = 1.0, 0.0
    fy = np.fft.fftfreq(S)[:, None] * S
    fx = np.fft.fftfreq(S)[None, :] * S
    for o in range(octaves):
        f = base * 2 ** o
        k = np.exp(-((fx * aniso[0]) ** 2 + (fy * aniso[1]) ** 2) / (2 * f * f)) - np.exp(-((fx * aniso[0]) ** 2 + (fy * aniso[1]) ** 2) / (2 * (f * 0.5) ** 2))
        n = np.real(np.fft.ifft2(np.fft.fft2(rng.standard_normal((S, S))) * k))
        n /= n.std() + 1e-9
        acc += amp * n
        tot += amp
        amp *= gain
    acc /= tot
    return (acc - acc.min()) / (acc.max() - acc.min() + 1e-9)


def norm_from_height(h, k):
    gy, gx = np.gradient(np.pad(h, 1, mode="wrap"))
    gy, gx = gy[1:-1, 1:-1], gx[1:-1, 1:-1]
    n = np.stack([-gx * k, -gy * k, np.ones_like(h)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)


def save(out, name, d, n, r):
    d = np.clip(d, 0, 1)
    m = d.reshape(-1, 3).mean(0)
    d = np.clip(d * (0.5 / np.maximum(m, 1e-3)), 0, 1)        # per-channel mean 0.5 (the material supplies the colour)
    Image.fromarray((d * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(out, "T_BRSI_%s_D.png" % name))
    Image.fromarray(((n * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(out, "T_BRSI_%s_N.png" % name))
    Image.fromarray((np.clip(r, 0, 1) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(out, "T_BRSI_%s_R.png" % name))
    print("interior", name)


def from_ph(src, out, name, asset, rough_k=1.0):
    d = load(os.path.join(src, "ph_%s/%s_diff_2k.jpg" % (asset, asset)))
    n = load(os.path.join(src, "ph_%s/%s_nor_gl_2k.jpg" % (asset, asset))) * 2 - 1
    n[..., 1] *= -1                                               # OpenGL -> rows-down (DirectX)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    arm = load(os.path.join(src, "ph_%s/%s_arm_2k.jpg" % (asset, asset)))
    h = load(os.path.join(src, "ph_%s/%s_disp_2k.jpg" % (asset, asset)), "L")
    r = np.stack([np.clip(arm[..., 1] * rough_k, 0, 1), arm[..., 0], h], -1)
    save(out, name, d, n, r)


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    rng = np.random.default_rng(7)
    # wood: plywood face veneer = clean side grain (fresh, unweathered); grain must run along U
    from_ph(src, out, "Wood", "plywood")
    from_ph(src, out, "Concrete", "gravel_embedded_concrete")
    from_ph(src, out, "Rock", "rock_01")
    # bare steel: ground / torn surface - fine anisotropic scratches + grain + a few deeper gouges
    s1 = tile_fbm(rng, 3, 4, aniso=(0.08, 1.0))
    s2 = tile_fbm(rng, 30, 3)
    h = 0.6 * s1 + 0.4 * s2
    d = np.stack([0.5 + 0.12 * (s1 - 0.5) + 0.05 * (s2 - 0.5)] * 3, -1)
    save(out, "Steel", d, norm_from_height(h, 1.5), np.stack([0.3 + 0.25 * s2, np.ones((S, S)), h], -1))
    # brick (fired clay): fine porous body, small voids, sand grains
    g = tile_fbm(rng, 40, 4)
    pores = (tile_fbm(rng, 120, 2) > 0.8).astype(float)
    grains = (tile_fbm(rng, 90, 2) > 0.78).astype(float)
    h = 0.6 * g - 0.5 * pores + 0.2 * grains
    d = np.stack([0.55 + 0.15 * (g - 0.5) - 0.25 * pores + 0.1 * grains,
                  0.5 + 0.12 * (g - 0.5) - 0.25 * pores + 0.12 * grains,
                  0.45 + 0.1 * (g - 0.5) - 0.2 * pores + 0.15 * grains], -1)
    save(out, "Brick", d, norm_from_height(ndimage.gaussian_filter(h, 0.8), 4.0), np.stack([0.85 + 0.1 * g, 1 - 0.5 * pores, h], -1))
    # glass edge: conchoidal ripples (fracture surface of a pane edge) - nearly smooth
    rip = tile_fbm(rng, 6, 3, aniso=(1.0, 0.15))
    d = np.full((S, S, 3), 0.5)
    save(out, "Glass", d, norm_from_height(rip, 0.6), np.stack([0.05 + 0.1 * rip, np.ones((S, S)), rip], -1))
    # plastic / foam: smooth with stress-whitened streaks and micro-voids
    st = tile_fbm(rng, 8, 4, aniso=(0.3, 1.0))
    vo = (tile_fbm(rng, 140, 2) > 0.82).astype(float)
    d = np.stack([0.5 + 0.15 * (st - 0.5) - 0.2 * vo] * 3, -1)
    save(out, "Plastic", d, norm_from_height(0.5 * st - 0.5 * vo, 1.5), np.stack([0.45 + 0.2 * st, 1 - 0.3 * vo, st], -1))
    # rubber: matte, fine tearing texture
    t = tile_fbm(rng, 50, 3)
    d = np.stack([0.5 + 0.08 * (t - 0.5)] * 3, -1)
    save(out, "Rubber", d, norm_from_height(t, 2.0), np.stack([0.85 + 0.1 * t, np.ones((S, S)), t], -1))
    # fibre (cardboard / fabric / paper / sacking): fibrous mat
    f1 = tile_fbm(rng, 4, 4, aniso=(0.1, 1.0))
    f2 = tile_fbm(rng, 4, 4, aniso=(1.0, 0.12))
    fb = np.maximum(f1, f2)
    d = np.stack([0.5 + 0.2 * (fb - 0.5)] * 3, -1)
    save(out, "Fibre", d, norm_from_height(fb, 2.0), np.stack([0.9 + 0.05 * fb, np.ones((S, S)), fb], -1))
    # sand (sandbag fill)
    gr = tile_fbm(rng, 150, 2)
    d = np.stack([0.5 + 0.25 * (gr - 0.5)] * 3, -1)
    save(out, "Sand", d, norm_from_height(gr, 3.0), np.stack([0.95 + 0.0 * gr, 0.7 + 0.3 * gr, gr], -1))


if __name__ == "__main__":
    main()
