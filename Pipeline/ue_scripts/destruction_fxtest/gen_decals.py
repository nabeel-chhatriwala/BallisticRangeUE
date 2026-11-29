"""Procedural decal textures for destruction marks (agent FXTEST).

usage: ~/ai-video/venv/bin/python -I gen_decals.py <out_dir>
Writes T_BRD_<name>.png (RGBA, colour sRGB + opacity) and T_BRD_<name>_N.png (tangent-space normal, OpenGL->DirectX: +Y down)
  Crack      radial crack network around a crater (concrete, stone, ceramic): dark lines, groove normals
  Powder     the whitish splash of pulverised material around a strike on concrete / stone
  MetalHole  punched hole in painted sheet: black hole, petal lip, bright bare-metal ring with a chipped paint edge
  GlassCrack spider-web (radial + concentric) with the crushed white star at the centre
  Stress     stress-whitened plastic around a hole + a few radial cracks
"""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

S = 512


def grid():
    y, x = np.mgrid[0:S, 0:S].astype(np.float64)
    x = (x + 0.5) / S * 2 - 1
    y = (y + 0.5) / S * 2 - 1
    return x, y, np.hypot(x, y), np.arctan2(y, x)


def fbm(rng, octaves=5, base=4):
    acc = np.zeros((S, S))
    amp = 1.0
    for o in range(octaves):
        n = base * 2 ** o
        g = rng.standard_normal((n + 1, n + 1))
        acc += amp * ndimage.zoom(g, S / (n + 1), order=3)[:S, :S]
        amp *= 0.5
    return (acc - acc.min()) / (acc.max() - acc.min() + 1e-9)


def draw_line(img, x0, y0, x1, y1, w0, w1, val=1.0):
    """anti-aliased tapered segment in texture pixels"""
    n = int(max(abs(x1 - x0), abs(y1 - y0)) * 2) + 2
    for i in range(n):
        t = i / (n - 1)
        x = x0 + (x1 - x0) * t
        y = y0 + (y1 - y0) * t
        w = w0 + (w1 - w0) * t
        r = int(w + 2)
        xi, yi = int(x), int(y)
        ys, xs = np.mgrid[max(0, yi - r):min(S, yi + r + 1), max(0, xi - r):min(S, xi + r + 1)]
        d = np.hypot(xs - x, ys - y)
        v = np.clip(w - d + 0.5, 0, 1) * val
        img[ys, xs] = np.maximum(img[ys, xs], v)


def crack_walk(rng, img, x, y, ang, length, w, wiggle=0.35, branch=0.12, depth=0):
    step = 6.0
    for _ in range(int(length / step)):
        ang += rng.normal(0, wiggle * 0.4)
        nx, ny = x + np.cos(ang) * step, y + np.sin(ang) * step
        if not (0 <= nx < S and 0 <= ny < S):
            return
        draw_line(img, x, y, nx, ny, w, w * 0.97)
        x, y = nx, ny
        w *= 0.985
        if w < 0.35:
            return
        if depth < 2 and rng.uniform() < branch:
            crack_walk(rng, img, x, y, ang + rng.choice([-1, 1]) * rng.uniform(0.4, 1.1), length * 0.4, w * 0.7, wiggle, branch * 0.6, depth + 1)


def normal_from_height(h, k=3.0):
    gy, gx = np.gradient(h)
    n = np.stack([-gx * k, gy * k, np.ones_like(h)], -1)   # DirectX (+Y down) green
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return ((n * 0.5 + 0.5) * 255).astype(np.uint8)


def save(out, name, rgb, a, h):
    rgba = np.dstack([np.clip(rgb, 0, 1), np.clip(a, 0, 1)])
    Image.fromarray((rgba * 255).astype(np.uint8), "RGBA").save(os.path.join(out, "T_BRD_%s.png" % name))
    Image.fromarray(normal_from_height(h), "RGB").save(os.path.join(out, "T_BRD_%s_N.png" % name))


def crack(rng):
    x, y, r, a = grid()
    img = np.zeros((S, S))
    k = rng.integers(5, 8)
    for i in range(k):
        ang = i / k * 2 * np.pi + rng.uniform(-0.35, 0.35)
        r0 = rng.uniform(0.1, 0.16) * S / 2
        crack_walk(rng, img, S / 2 + np.cos(ang) * r0, S / 2 + np.sin(ang) * r0, ang, rng.uniform(0.4, 0.9) * S / 2, rng.uniform(1.6, 2.6), wiggle=0.22, branch=0.04)
    img *= np.clip(1.2 - r, 0, 1)
    n = fbm(rng)
    crater = np.clip(1 - r / 0.17, 0, 1) ** 0.6
    rgb = np.ones((S, S, 3)) * (0.16 + 0.06 * n)[..., None]
    rgb = rgb * (1 - crater[..., None] * 0.4)
    alpha = np.maximum(img * 0.9, crater * 0.0)
    h = -ndimage.gaussian_filter(img, 1.2) * 1.5
    return rgb, alpha, h


def powder(rng):
    x, y, r, a = grid()
    n = fbm(rng, 6, 3)
    rays = 0.5 + 0.5 * np.cos(a * rng.integers(9, 15) + n * 6)
    rad = np.clip(1 - r / (0.55 + 0.35 * n), 0, 1)
    alpha = (rad ** 1.6) * (0.55 + 0.45 * rays) * (0.6 + 0.4 * n)
    alpha = np.clip(alpha * 0.75, 0, 0.8)
    rgb = np.ones((S, S, 3)) * (0.78 + 0.1 * n)[..., None]
    h = np.zeros((S, S))
    return rgb, alpha, h


def metal_hole(rng):
    x, y, r, a = grid()
    n = fbm(rng, 6, 5)
    k = rng.integers(4, 7)
    hole_r = 0.34 + 0.03 * np.cos(a * k + rng.uniform(0, 6))
    hole = (r < hole_r).astype(float)
    ring_r = 0.72 + 0.2 * (n - 0.5) + 0.06 * np.cos(a * rng.integers(5, 9))
    ring = np.clip((ring_r - r) / 0.015, 0, 1)
    # petals: radial tears from the hole edge, the lip stands proud
    petals = np.clip(np.cos(a * k) * 0.5 + 0.5, 0, 1) ** 4 * np.clip(1 - np.abs(r - hole_r - 0.03) / 0.06, 0, 1)
    metal = 0.55 + 0.25 * n + 0.15 * petals
    rgb = np.ones((S, S, 3)) * metal[..., None]
    rgb[hole > 0.5] = 0.006
    scorch = np.clip(1 - (r - hole_r) / 0.1, 0, 1) * (1 - hole)
    rgb *= (1 - 0.45 * scorch)[..., None]
    alpha = np.maximum(ring, hole)
    lip = np.clip(1 - np.abs(r - hole_r - 0.02) / 0.05, 0, 1)
    h = lip * 1.0 + petals * 0.8 - hole * 0.6
    h = ndimage.gaussian_filter(h, 1.5)
    return rgb, alpha, h


def glass_crack(rng):
    x, y, r, a = grid()
    img = np.zeros((S, S))
    nr = rng.integers(10, 16)
    angs = np.sort(rng.uniform(0, 2 * np.pi, nr))
    for ang in angs:
        crack_walk(rng, img, S / 2, S / 2, ang, rng.uniform(0.6, 1.0) * S / 2, rng.uniform(0.9, 1.5), wiggle=0.12, branch=0.05)
    for ring_r in sorted(rng.uniform(0.12, 0.7, rng.integers(3, 6))):
        for i in range(nr):
            a0, a1 = angs[i], angs[(i + 1) % nr] + (2 * np.pi if i == nr - 1 else 0)
            if rng.uniform() < 0.75:
                rr = ring_r * S / 2 * rng.uniform(0.9, 1.1)
                p0 = (S / 2 + np.cos(a0) * rr, S / 2 + np.sin(a0) * rr)
                p1 = (S / 2 + np.cos(a1) * rr * rng.uniform(0.9, 1.1), S / 2 + np.sin(a1) * rr * rng.uniform(0.9, 1.1))
                draw_line(img, p0[0], p0[1], p1[0], p1[1], 0.8, 0.8)
    star = np.clip(1 - r / 0.07, 0, 1)
    alpha = np.clip(np.maximum(img * 0.75, star * 0.95), 0, 1)
    rgb = np.ones((S, S, 3)) * 0.92
    h = ndimage.gaussian_filter(img, 0.8) * 0.8
    return rgb, alpha, h


def stress(rng):
    x, y, r, a = grid()
    n = fbm(rng, 5, 4)
    img = np.zeros((S, S))
    for i in range(rng.integers(3, 6)):
        ang = rng.uniform(0, 2 * np.pi)
        crack_walk(rng, img, S / 2 + np.cos(ang) * S * 0.08, S / 2 + np.sin(ang) * S * 0.08, ang, rng.uniform(0.3, 0.8) * S / 2, 1.2, wiggle=0.2)
    white = np.clip(1 - r / (0.5 + 0.2 * n), 0, 1) ** 1.5 * (0.5 + 0.5 * (0.5 + 0.5 * np.cos(a * 11 + n * 5)))
    alpha = np.clip(np.maximum(white * 0.55, img * 0.8), 0, 1)
    rgb = np.ones((S, S, 3)) * 0.88
    rgb[img > 0.3] = 0.1
    h = -ndimage.gaussian_filter(img, 1.0)
    return rgb, alpha, h


def crater(rng):
    """spall crater in concrete / stone: dark pitted core, lighter freshly-broken zone, ragged edge"""
    x, y, r, a = grid()
    n = fbm(rng, 6, 4)
    n2 = fbm(rng, 6, 12)
    edge = 0.62 + 0.22 * (n - 0.5) + 0.06 * np.cos(a * rng.integers(5, 9) + n * 4)
    core = 0.2 + 0.06 * (n2 - 0.5)
    zone = np.clip((edge - r) / 0.16, 0, 1) ** 1.5      # soft, ragged rim (no sticker edge)
    pit = np.clip((core - r) / 0.06, 0, 1)
    fresh = 0.62 + 0.18 * n2                            # x Tint (material interiorColor) in the game
    rgb = np.ones((S, S, 3)) * fresh[..., None]
    rgb *= (1 - 0.75 * pit)[..., None]
    rgb *= (0.85 + 0.15 * (n2 > 0.45))[..., None]
    alpha = np.clip(zone * (0.55 + 0.45 * n2) * (0.6 + 0.4 * pit), 0, 1)
    h = -np.clip(1 - r / edge, 0, 1) ** 1.5 * 1.2 + (n2 - 0.5) * 0.6 * zone
    h = ndimage.gaussian_filter(h, 1.0)
    return rgb, alpha, h


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for name, fn, seed in (("Crack", crack, 3), ("Powder", powder, 5), ("MetalHole", metal_hole, 7), ("GlassCrack", glass_crack, 11), ("Stress", stress, 13), ("Crater", crater, 17)):
        rgb, a, h = fn(np.random.default_rng(seed))
        save(out, name, rgb, a, h)
        print(name, "alpha mean %.3f" % a.mean())


if __name__ == "__main__":
    main()
