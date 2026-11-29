"""W2 SURFACE: procedural impact-mark texture sets (2x2 atlas = 4 variants per set, 512 px per variant).

usage: ~/ai-video/venv/bin/python -I gen_surface.py <out_dir> [set ...]

Per set <S> three textures (all procedural, no third-party content):
  T_BRS_<S>_L   linear RGBA  R = inner layer (fresh material / bare metal / raw wood), G = mid layer (powder, crushed fibre,
                             primer, lead, stress whitening), B = core darkness (void / lead smear / bullet wipe), A = opacity
  T_BRS_<S>_H   linear RGBA  R = height (1 = top, SURF = undamaged surface level, 0 = deepest), G = albedo detail (0.5 =
                             neutral), B = roughness detail (0.5 = neutral), A = cavity AO (1 = open)
  T_BRS_<S>_N   normal map   from the height (x = +U slope, y = +V slope: image rows go +V); the decal material builds its
                             own frame from screen derivatives, so no tangent-space convention is involved.
Variant cell (cx, cy) in [0,1]^2: variant i -> (i % 2, i // 2). Every mark is centred in its cell and fades to zero
opacity well inside the cell border. Grain / long axis of wood sets = +U.
"""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.spatial import cKDTree

S = 512          # px per variant
SURF = 0.92      # height of the undamaged surface (room for raised splinters / petals / lips above it)


# ─── helpers ─────────────────────────────────────────────────────────────────────────────────────────────────────────
def grid():
    y, x = np.mgrid[0:S, 0:S].astype(np.float64)
    x = (x + 0.5) / S * 2 - 1
    y = (y + 0.5) / S * 2 - 1
    return x, y, np.hypot(x, y), np.arctan2(y, x)


def fbm(rng, base=4, octaves=5, gain=0.5, shape=(S, S)):
    acc = np.zeros(shape)
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        n = int(base * 2 ** o)
        g = rng.standard_normal((n + 3, n + 3))
        z = ndimage.zoom(g, (shape[0] / (n + 1), shape[1] / (n + 1)), order=3)
        acc += amp * z[:shape[0], :shape[1]]
        tot += amp
        amp *= gain
    acc /= tot
    return (acc - acc.min()) / (acc.max() - acc.min() + 1e-9)


def angular(rng, th, freq=8, octaves=4, gain=0.55):
    """periodic 1D noise over the angle, evaluated at th (radians) -> [-1, 1] (table of 4096 + interpolation)"""
    t = np.linspace(-np.pi, np.pi, 4097)
    out = np.zeros_like(t)
    amp = 1.0
    for o in range(octaves):
        k = freq * 2 ** o
        ph = rng.uniform(0, 2 * np.pi, size=k)
        a = rng.standard_normal(k) / np.sqrt(np.arange(1, k + 1))
        j = np.arange(1, k + 1)[:, None]
        out += amp * (a[:, None] * np.cos(j * t[None, :] + ph[:, None])).sum(0) / k ** 0.5
        amp *= gain
    out /= np.abs(out).max() + 1e-9
    return np.interp(th, t, out)


def polar_noise(rng, th, r, nth=64, nr=12, octaves=3):
    """noise in (angle, radius): radial streaks when nth >> nr"""
    acc = np.zeros_like(r)
    amp = 1.0
    for o in range(octaves):
        a, b = nth * 2 ** o, nr * 2 ** o
        g = rng.standard_normal((b + 4, a))
        g = np.concatenate([g, g[:, :3]], axis=1)   # wrap in angle
        u = (th + np.pi) / (2 * np.pi) * a
        v = np.clip(r, 0, 1.5) / 1.5 * b + 1
        acc += amp * ndimage.map_coordinates(g, [v, u], order=3, mode="nearest")
        amp *= 0.5
    return (acc - acc.min()) / (acc.max() - acc.min() + 1e-9)


def sstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0 + 1e-12), 0, 1)
    return t * t * (3 - 2 * t)


def voronoi(rng, n, x, y, jitter_box=1.0):
    pts = rng.uniform(-jitter_box, jitter_box, size=(n, 2))
    tree = cKDTree(pts)
    d, i = tree.query(np.stack([x.ravel(), y.ravel()], -1), k=2)
    return d[:, 0].reshape(x.shape), d[:, 1].reshape(x.shape), i[:, 0].reshape(x.shape), pts


def line_mask(shape, segs, width_px):
    """anti-aliased polyline mask; segs: list of (x0, y0, x1, y1, w0, w1) in [-1,1] coords"""
    m = np.zeros(shape)
    for (x0, y0, x1, y1, w0, w1) in segs:
        p0 = ((np.array([x0, y0]) + 1) / 2 * S)
        p1 = ((np.array([x1, y1]) + 1) / 2 * S)
        n = int(np.hypot(*(p1 - p0)) * 1.5) + 2
        for t in np.linspace(0, 1, n):
            px, py = p0 + (p1 - p0) * t
            w = (w0 + (w1 - w0) * t) * width_px
            r = int(w + 2)
            xi, yi = int(px), int(py)
            ys, xs = np.mgrid[max(0, yi - r):min(S, yi + r + 1), max(0, xi - r):min(S, xi + r + 1)]
            if ys.size == 0:
                continue
            dd = np.hypot(xs + 0.5 - px, ys + 0.5 - py)
            v = np.clip(w - dd + 0.5, 0, 1)
            m[ys, xs] = np.maximum(m[ys, xs], v)
    return m


def crack_walk(rng, x, y, ang, length, step=0.02, wiggle=0.35, branch=0.1, w=1.2, depth=0, segs=None):
    if segs is None:
        segs = []
    n = int(length / step)
    for k in range(n):
        ang += rng.normal(0, wiggle * 0.35)
        nx, ny = x + np.cos(ang) * step, y + np.sin(ang) * step
        ww = w * (1 - k / max(n, 1)) + 0.25
        segs.append((x, y, nx, ny, ww, ww * 0.97))
        x, y = nx, ny
        if abs(x) > 0.95 or abs(y) > 0.95:
            break
        if depth < 2 and rng.random() < branch:
            crack_walk(rng, x, y, ang + rng.choice([-1, 1]) * rng.uniform(0.4, 1.0), length * (1 - k / n) * 0.5, step, wiggle, branch * 0.5,
                       ww * 0.7, depth + 1, segs)
    return segs


def cavity(h, r1=3, r2=10):
    b = ndimage.gaussian_filter(h, r2)
    return np.clip(1.0 - np.clip(b - h, 0, 1) * 4.0, 0.25, 1.0)


class Cell:
    def __init__(self):
        self.inner = np.zeros((S, S))
        self.mid = np.zeros((S, S))
        self.core = np.zeros((S, S))
        self.alpha = np.zeros((S, S))
        self.h = np.full((S, S), SURF)
        self.alb = np.full((S, S), 0.5)
        self.rough = np.full((S, S), 0.5)
        self.ao = None


def finish(c, fade_r=0.92, keep_relief=False):
    x, y, r, th = grid()
    edge = 1 - sstep(fade_r - 0.12, fade_r, r)
    c.alpha *= edge
    c.inner *= edge
    c.mid *= edge
    # outside the mark the height returns to the surface level (no parallax seam at the decal border)
    if not keep_relief:
        c.h = np.where(c.alpha > 0.002, c.h, SURF)
    else:
        c.h = SURF + (c.h - SURF) * (1 - sstep(fade_r - 0.2, fade_r, r))
    c.h = ndimage.gaussian_filter(c.h, 0.7)
    if c.ao is None:
        c.ao = cavity(c.h)
    return c


def normals(h, depth_ratio):
    """height (0..1) -> normal; depth_ratio = full height range / variant width (physical)"""
    k = depth_ratio * S   # height units per px across the variant
    gy, gx = np.gradient(h)
    nx, ny, nz = -gx * k, -gy * k, np.ones_like(h)
    l = np.sqrt(nx * nx + ny * ny + nz * nz)
    return nx / l, ny / l, nz / l


def save_set(out, name, cells, depth_ratio):
    W = 2 * S
    L = np.zeros((W, W, 4))
    H = np.zeros((W, W, 4))
    N = np.zeros((W, W, 3))
    for i, c in enumerate(cells):
        ox, oy = (i % 2) * S, (i // 2) * S
        L[oy:oy + S, ox:ox + S] = np.stack([c.inner, c.mid, c.core, c.alpha], -1)
        H[oy:oy + S, ox:ox + S] = np.stack([c.h, c.alb, c.rough, c.ao], -1)
        nx, ny, nz = normals(c.h, depth_ratio)
        N[oy:oy + S, ox:ox + S] = np.stack([nx, ny, nz], -1)
    L = np.clip(L, 0, 1)
    H = np.clip(H, 0, 1)
    Image.fromarray((L * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(out, "T_BRS_%s_L.png" % name))
    Image.fromarray((H * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(out, "T_BRS_%s_H.png" % name))
    Image.fromarray(((N * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(out, "T_BRS_%s_N.png" % name))
    # preview: grey surface, inner = light, mid = pale, core = dark, lit by the normal from the upper left
    light = np.array([-0.5, -0.6, 0.62]); light /= np.linalg.norm(light)
    sh = np.clip((N * light).sum(-1), 0, 1) * H[..., 3]
    base = np.full((W, W, 3), 0.35)
    col = base * (1 - L[..., 3:4]) + L[..., 3:4] * (
        base * (1 - L[..., 0:1]) + L[..., 0:1] * np.array([0.75, 0.7, 0.62]))
    col = col * (1 - L[..., 1:2] * L[..., 3:4] * 0.8) + L[..., 1:2] * L[..., 3:4] * 0.8 * np.array([0.85, 0.85, 0.82])
    col = col * (1 - L[..., 2:3] * L[..., 3:4]) + L[..., 2:3] * L[..., 3:4] * 0.03
    col = col * (H[..., 1:2] * 2) * (0.25 + 0.95 * sh[..., None])
    Image.fromarray((np.clip(col, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8), "RGB").save(os.path.join(out, "preview_%s.jpg" % name), quality=88)


# ─── sets ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
def masonry(rng, v):
    """concrete / brick / stone / ceramic: spall crater of tilted conchoidal facets with grit and angular aggregate, lead
    smear core, flaked skin at the rim, soft radial powder; v: 0 typical, 1 oblique (sheared along +U), 2 cracked,
    3 big shallow scab (exit / .50)"""
    c = Cell()
    x, y, r, th = grid()
    if v == 1:
        x = x * 0.75
        r = np.hypot(x, y); th = np.arctan2(y, x)
    rc = {0: 0.30, 1: 0.27, 2: 0.31, 3: 0.46}[v]
    rim_lo = rc * (1 + 0.2 * angular(rng, th, 3, 3))
    rim = rim_lo * (1 + 0.07 * angular(rng, th, 20, 3))
    q_lo = r / rim_lo
    q = r / rim
    inside = 1 - sstep(0.94, 1.02, q)
    # facets: each voronoi cell is a tilted fracture plane (conchoidal flakes), small near the centre
    d1, d2, idx, pts = voronoi(rng, 200 if v != 3 else 300, x, y, 0.95)
    g = rng.normal(0, 0.55, size=(len(pts), 2))
    off = rng.normal(0, 1, size=len(pts))
    fac = (g[idx, 0] * (x - pts[idx, 0]) + g[idx, 1] * (y - pts[idx, 1])) + 0.025 * off[idx]
    seam = np.clip((d2 - d1) * 60, 0, 1)
    p = {0: 1.1, 1: 1.0, 2: 1.2, 3: 0.7}[v]
    depth = 0.8 if v != 3 else 0.5
    prof = np.clip(1 - q_lo, 0, 1) ** p
    grit = (fbm(rng, 28, 4) - 0.5) * 0.07 + (fbm(rng, 90, 2) - 0.5) * 0.04
    # angular aggregate stones (cut / exposed) standing a little proud inside the crater
    ad1, ad2, aidx, apts = voronoi(rng, 90, x, y, 0.9)
    asz = rng.uniform(0.015, 0.05, len(apts))
    stone = ((ad1 < asz[aidx]) & (rng.uniform(0, 1, len(apts))[aidx] > 0.4)).astype(float)
    stone = ndimage.gaussian_filter(stone, 0.8)
    h_cr = SURF - depth * prof + 0.3 * fac * (0.25 + prof) - 0.006 * (1 - seam) + grit + 0.04 * stone
    # flaked skin just outside the rim (attached to the crater)
    sk = fbm(rng, 14, 4)
    skin = ((q > 0.9) & (q < 1.15 + 0.45 * sk) & (sk > 0.45)).astype(float)
    skin = ndimage.gaussian_filter(skin, 0.9) * (1 - inside)
    h = inside * h_cr + (1 - inside) * (SURF - 0.03 * skin + 0.3 * grit * skin)
    core_r = rc * (0.2 + 0.05 * angular(rng, th, 5))
    core = (1 - sstep(core_r * 0.5, core_r, r)) * (0.7 + 0.3 * fbm(rng, 36, 2))
    h -= 0.07 * (1 - sstep(0, core_r, r))
    c.core = core * (0.8 if v != 3 else 0.35)
    c.inner = np.clip(np.maximum(inside, 0.75 * skin), 0, 1)
    streak = polar_noise(rng, th, r, 36, 5, 3)
    blot = fbm(rng, 10, 3)
    pw = (1 - sstep(rc * 1.0, 0.75, r)) ** 1.5 * sstep(rc * 0.8, rc * 1.1, r)
    powder = pw * (0.35 + 0.35 * streak + 0.3 * blot) * 0.8
    pits = ((fbm(rng, 110, 2) > 0.8) & (r > rc) & (r < 0.75)).astype(float)
    pits = ndimage.gaussian_filter(pits, 0.6)
    h -= 0.03 * pits
    c.mid = np.clip(np.maximum(powder, 0.6 * pits) + 0.45 * inside * prof, 0, 1)
    if v in (2, 3):
        segs = []
        for k in range(rng.integers(4, 7)):
            a = rng.uniform(0, 2 * np.pi)
            r0 = rc * 0.95
            crack_walk(rng, np.cos(a) * r0, np.sin(a) * r0, a, rng.uniform(0.2, 0.5), wiggle=0.4, branch=0.1, w=1.3, segs=segs)
        cm = line_mask((S, S), segs, 1.0)
        h -= 0.05 * cm
        c.core = np.maximum(c.core, 0.22 * cm)     # hairline cracks: shadowed grooves, not ink lines
    c.alpha = np.clip(np.maximum.reduce([inside, skin, c.mid * 0.85, c.core]), 0, 1)
    c.h = h
    c.alb = 0.5 + 0.16 * (fbm(rng, 50, 3) - 0.5) + 0.12 * stone * inside - 0.1 * (1 - seam) * inside
    c.rough = 0.5 + 0.2 * inside - 0.25 * c.core
    return finish(c)


def aniso(rng, sx, sy, octaves=4):
    """fbm stretched: sx, sy = feature counts across the cell along U / V (sx < sy -> streaks along U)"""
    n = fbm(rng, 1, octaves, shape=(int(sy) + 8, int(sx) + 8))
    acc = np.zeros((S, S))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        g = rng.standard_normal((int(sy * 2 ** o) + 4, int(sx * 2 ** o) + 4))
        z = ndimage.zoom(g, (S / (g.shape[0] - 3), S / (g.shape[1] - 3)), order=3)[:S, :S]
        acc += amp * z
        tot += amp
        amp *= 0.5
    acc /= tot
    return (acc - acc.min()) / (acc.max() - acc.min() + 1e-9)


def splinters(rng, x, y, n, x0s, y0s, Lr, wr, ang_sd=0.08):
    """straight slivers along +-U from start points, raised towards the free tip; returns (mask, raise)"""
    m = np.zeros((S, S))
    rz = np.zeros((S, S))
    for k in range(n):
        side = 1 if x0s[k] >= 0 else -1
        L = rng.uniform(*Lr)
        w = rng.uniform(*wr)
        ang = rng.normal(0, ang_sd)
        along = (x - x0s[k]) * side
        across = (y - y0s[k]) - along * ang
        t = np.clip(along / L, 0, 1)
        prof = (along > 0) & (along < L) & (np.abs(across) < w * (1 - 0.85 * t))
        m = np.maximum(m, prof.astype(float))
        rz = np.maximum(rz, prof * (0.3 + 0.7 * t) * rng.uniform(0.5, 1.0))
    return ndimage.gaussian_filter(m, 0.6), ndimage.gaussian_filter(rz, 0.6)


def wood_in(rng, v):
    """entry hole in wood (grain along +U): hole with fibre teeth, crushed ring, surface torn open in streaks along the
    grain (fresh wood), short straight splinters lifted at the rim"""
    c = Cell()
    x, y, r, th = grid()
    rh = rng.uniform(0.09, 0.12)
    ex = 1.15
    re = np.hypot(x / ex, y)
    th2 = np.arctan2(y, x / ex)
    teeth = 0.1 * angular(rng, th2, 10) + 0.08 * np.abs(np.cos(th2)) * angular(rng, th2, 40)
    hole = 1 - sstep(rh * (0.93 + teeth), rh * (1.03 + teeth), re)
    crush = (1 - sstep(rh * 1.1, rh * 1.8, re)) * (1 - hole)
    st = aniso(rng, 3, 40)
    ell = np.hypot(x / (rh * rng.uniform(2.4, 3.6)), y / (rh * rng.uniform(1.2, 1.6)))
    torn = ((st > 0.42 + 0.35 * np.clip(ell - 0.5, 0, 1)) & (ell < 1.15)).astype(float) * (1 - hole)
    torn = ndimage.gaussian_filter(torn, 0.8)
    n = int(rng.integers(4, 9))
    ys = rng.uniform(-rh, rh, n)
    xs = np.sign(rng.uniform(-1, 1, n)) * np.sqrt(np.maximum((rh * ex) ** 2 - ys ** 2, 0)) * 0.95
    spl, srz = splinters(rng, x, y, n, xs, ys, (0.05, 0.18), (0.006, 0.016))
    grain = aniso(rng, 2, 60)
    c.inner = np.clip(np.maximum.reduce([torn, spl, 0.8 * hole]), 0, 1)
    c.mid = np.clip(crush * (0.5 + 0.5 * grain) * (1 - torn), 0, 1)
    c.core = np.clip(hole * (0.9 + 0.1 * fbm(rng, 20, 2)), 0, 1)
    c.h = SURF - 0.12 * crush - 0.05 * torn - (SURF - 0.04) * hole * sstep(rh * 1.0, rh * 0.45, re) ** 0.6
    c.h += 0.08 * srz * (1 - hole)
    c.h += 0.03 * (grain - 0.5) * (c.inner + crush)
    c.alpha = np.clip(np.maximum.reduce([hole, crush * 0.85, torn, spl]), 0, 1)
    c.alb = 0.5 + 0.22 * (grain - 0.5) + 0.06 * srz
    c.rough = 0.55 + 0.1 * torn
    return finish(c)


def wood_out(rng, v):
    """exit in wood: big crater torn out along the grain, fibre bundles on the floor, long straight splinters lifted"""
    c = Cell()
    x, y, r, th = grid()
    ex = rng.uniform(1.6, 2.3)
    rh = rng.uniform(0.2, 0.27)
    re = np.hypot(x / ex, y)
    th2 = np.arctan2(y, x / ex)
    rim = rh * (1 + 0.25 * angular(rng, th2, 4) + 0.15 * np.abs(np.cos(th2)) * angular(rng, th2, 36))
    q = re / rim
    inside = 1 - sstep(0.92, 1.02, q)
    grain = aniso(rng, 3, 50)
    fine = aniso(rng, 6, 140, 3)
    floor = SURF - 0.6 * np.clip(1 - q, 0, 1) ** 0.6 + 0.2 * (grain - 0.5) + 0.1 * (fine - 0.5)
    hole = (1 - sstep(rh * 0.3, rh * 0.45, re)) * (0.75 + 0.25 * fbm(rng, 30, 2))
    n = int(rng.integers(9, 16))
    ys = rng.uniform(-rh * 0.9, rh * 0.9, n)
    xs = np.sign(rng.uniform(-1, 1, n)) * rh * ex * rng.uniform(0.3, 0.9, n)
    spl, srz = splinters(rng, x, y, n, xs, ys, (0.12, 0.45), (0.01, 0.03), 0.1)
    h = inside * floor + (1 - inside) * SURF
    h = np.where(spl > 0.3, np.maximum(h, SURF - 0.04 + 0.12 * srz), h)
    c.h = np.minimum(h, 1.0) - 0.45 * hole
    c.inner = np.clip(np.maximum(inside, spl), 0, 1)
    rimz = (1 - sstep(1.0, 1.45, q)) * (1 - inside) * (1 - spl)
    c.mid = np.clip(rimz * 0.7 * (0.4 + grain), 0, 1)
    c.core = np.clip(hole, 0, 1)
    c.alpha = np.clip(np.maximum.reduce([inside, spl, c.mid]), 0, 1)
    c.alb = 0.5 + 0.25 * (grain - 0.5) + 0.12 * (fine - 0.5) - 0.1 * inside * np.clip(1 - q, 0, 1)
    c.rough = 0.6 + 0.0 * c.h
    return finish(c)


def metal_in(rng, v):
    """entry hole in painted sheet: dark hole, dished (dented) rim, bright bare-metal ring with radial jacket scuffs,
    primer edge, chipped paint boundary + loose paint chips"""
    c = Cell()
    x, y, r, th = grid()
    rh = rng.uniform(0.085, 0.11)
    hole = 1 - sstep(rh * (0.95 + 0.06 * angular(rng, th, 9)), rh * 1.05, r)
    rb = rh * rng.uniform(1.9, 2.6) * (1 + 0.28 * angular(rng, th, 5) + 0.12 * angular(rng, th, 22))
    chipn = fbm(rng, 24, 4)
    bare = (r < rb * (0.9 + 0.25 * chipn)).astype(float)
    # loose chips: little islands of bare metal outside the ring
    ch = (fbm(rng, 40, 3) > 0.74) & (r < rb * 1.9) & (r > rb * 0.8)
    bare = np.maximum(bare, ch.astype(float))
    bare = ndimage.gaussian_filter(bare, 0.6)
    primer = ndimage.gaussian_filter((ndimage.binary_dilation(bare > 0.5, iterations=4) & ~(bare > 0.5)).astype(float), 0.6)
    dish = (1 - sstep(rh, rb.mean() * 1.6 + 0.15, r)) ** 1.6
    c.h = SURF - 0.28 * dish - 0.04 * bare - (SURF - 0.05) * hole
    # inward-bent lip: petals of the hole edge going down
    pet = 0.5 + 0.5 * np.cos(th * rng.integers(4, 7) + rng.uniform(0, 6))
    lip = (r < rh * 1.6) * (1 - hole)
    c.h -= 0.08 * lip * pet
    scuff = polar_noise(rng, th, r, 160, 3, 2)
    c.inner = np.clip(bare * (1 - hole), 0, 1)
    c.mid = np.clip(primer * (1 - c.inner), 0, 1)
    c.core = hole
    c.alpha = np.clip(np.maximum.reduce([hole, bare, primer]), 0, 1)
    c.alb = 0.5 + 0.14 * (scuff - 0.5) * bare - 0.12 * lip
    c.rough = 0.5 + 0.25 * (scuff - 0.5) * bare + 0.15 * (1 - bare)
    return finish(c, keep_relief=True)


def metal_out(rng, v):
    """exit in sheet: central hole, 4-7 triangular petals torn along radial tears and bent outwards, bare metal on the
    petals (paint cracked off by the strain), dark tear gaps, crazed paint around"""
    c = Cell()
    x, y, r, th = grid()
    npet = int(rng.integers(4, 8))
    rh = rng.uniform(0.06, 0.085)
    rp = rng.uniform(0.2, 0.28)
    ph = rng.uniform(0, 2 * np.pi)
    jit = rng.uniform(-0.25, 0.25, npet)
    a = (th - ph) * npet / (2 * np.pi)
    k = np.floor(a).astype(int) % npet
    f = a - np.floor(a) + jit[k] * 0.0
    plen = rp * (0.7 + 0.5 * rng.uniform(0, 1, npet))[k] * (1 + 0.06 * angular(rng, th, 30))
    tw = 0.10 * np.clip(1 - (r - rh) / (plen - rh + 1e-6), 0, 1) + 0.015      # tear width (fraction of the sector)
    tear = (np.minimum(f, 1 - f) < tw) & (r < plen) & (r > rh * 0.8)
    hole = (r < rh * (1 + 0.15 * angular(rng, th, 9))).astype(float)
    petal = ((r < plen) & ~tear).astype(float) * (1 - hole)
    petal = ndimage.gaussian_filter(petal, 0.6)
    gap = np.clip(hole + ndimage.gaussian_filter(tear.astype(float), 0.6), 0, 1)
    w = 1 - np.abs(f - 0.5) * 2
    bend = np.clip((plen - r) / (plen - rh + 1e-6), 0, 1)   # tips (near the hole) bent out most
    c.h = SURF + 0.08 * petal * bend * (0.5 + 0.5 * w) - (SURF - 0.04) * gap
    cr = ndimage.gaussian_filter(((r < rp * 1.7) * (fbm(rng, 30, 3) > 0.64)).astype(float), 0.6) * (1 - petal) * (1 - gap)
    c.inner = np.clip(petal + 0.9 * cr, 0, 1)
    c.mid = np.clip(ndimage.gaussian_filter((ndimage.binary_dilation(c.inner > 0.5, iterations=3) & ~(c.inner > 0.5)).astype(float), 0.6), 0, 1)
    c.core = gap
    c.alpha = np.clip(np.maximum.reduce([c.inner, c.mid, gap]), 0, 1)
    scr = polar_noise(rng, th, r, 140, 4, 2)
    c.alb = 0.5 + 0.12 * (scr - 0.5) * petal - 0.15 * bend * petal
    c.rough = 0.48 + 0.25 * (scr - 0.5) * petal
    return finish(c)


def lead(rng, v):
    """lead splash on hard steel (AR500 target): paint blasted off in a ragged disc (bare steel), grey lead smear in the
    middle, thin irregular radial jets broken into droplets + a fine speckle, shallow dimple"""
    c = Cell()
    x, y, r, th = grid()
    rd = rng.uniform(0.13, 0.19) * (1 + 0.22 * angular(rng, th, 7) + 0.08 * angular(rng, th, 30))
    disc = 1 - sstep(rd * 0.9, rd * 1.03, r)
    jets = polar_noise(rng, th, r, 220, 2, 2)
    reach = 0.35 + 0.5 * polar_noise(rng, th, r * 0 + 0.3, 40, 1, 2)
    jet = (jets > 0.6) & (r < reach) & (r > rd * 0.8)
    breakup = fbm(rng, 60, 2) > 0.3 + 0.4 * np.clip((r - rd) / 0.5, 0, 1)   # jets break into droplets outwards
    drops = (fbm(rng, 110, 2) > 0.8) & (r < 0.8) & (r > rd)
    spl = ndimage.gaussian_filter(((jet & breakup) | drops).astype(float), 0.6)
    smear = (1 - sstep(rd * 0.35, rd * 0.85, r)) * (0.6 + 0.4 * fbm(rng, 40, 3))
    c.inner = np.clip(disc * (1 - smear * 0.9), 0, 1)
    c.mid = np.clip(np.maximum(smear, spl * 0.85), 0, 1)
    c.core = np.clip((1 - sstep(0, rd * 0.25, r)) * 0.2, 0, 1)
    c.h = SURF - 0.1 * (1 - sstep(0, rd * 0.9, r)) ** 1.5 + 0.015 * spl
    c.alpha = np.clip(np.maximum(disc, c.mid), 0, 1)
    c.alb = 0.5 + 0.1 * (fbm(rng, 70, 2) - 0.5)
    c.rough = 0.5 + 0.1 * (jets - 0.5)
    return finish(c)


def glass(rng, v):
    """glass: radial cracks from the impact, irregular concentric rings (edge-held pane), crushed white cone, hole;
    R = crack lines, G = crushed frosting, B = hole (transparent), A = overall"""
    c = Cell()
    x, y, r, th = grid()
    nrad = int(rng.integers(5, 12))
    segs = []
    angs = np.sort(rng.uniform(0, 2 * np.pi, nrad))
    for a in angs:
        crack_walk(rng, np.cos(a) * 0.03, np.sin(a) * 0.03, a, rng.uniform(0.5, 0.9), step=0.025, wiggle=0.18, branch=0.05, w=1.1, segs=segs)
    rings = np.cumsum(rng.uniform(0.08, 0.2, size=4)) + 0.06
    for rr in rings[: (1 if v == 0 else 2 if v == 1 else 3)]:
        a0 = rng.uniform(0, 2 * np.pi)
        n = 60
        for k in range(n):
            if rng.random() < 0.35:
                continue
            a1, a2 = a0 + 2 * np.pi * k / n, a0 + 2 * np.pi * (k + 1) / n
            r1, r2 = rr * (1 + 0.08 * np.sin(a1 * 3)), rr * (1 + 0.08 * np.sin(a2 * 3))
            segs.append((np.cos(a1) * r1, np.sin(a1) * r1, np.cos(a2) * r2, np.sin(a2) * r2, 0.7, 0.7))
    cm = line_mask((S, S), segs, 1.0)
    crush = (1 - sstep(0.04, 0.12 + 0.03 * angular(rng, th, 7), r)) * (0.6 + 0.4 * fbm(rng, 50, 2))
    hole = 1 - sstep(0.018, 0.03, r)
    c.inner = np.clip(cm, 0, 1)
    c.mid = np.clip(crush, 0, 1)
    c.core = hole
    c.alpha = np.clip(np.maximum(cm, crush), 0, 1)
    c.h = SURF - 0.1 * cm - 0.1 * crush
    c.alb = 0.5 + 0.0 * r
    c.rough = 0.5 + 0.0 * r
    return finish(c, 0.98)


def plastic(rng, v):
    """polymer: punched hole, stress-whitened crazing ring, radial cracks (brittle variants), raised lip"""
    c = Cell()
    x, y, r, th = grid()
    rh = rng.uniform(0.08, 0.11)
    hole = 1 - sstep(rh * (0.95 + 0.08 * angular(rng, th, 11)), rh * 1.04, r)
    rw = rh * rng.uniform(2.2, 3.2) * (1 + 0.2 * angular(rng, th, 6))
    craze = polar_noise(rng, th, r, 120, 4, 3)
    white = (1 - sstep(rh, rw, r)) * (0.45 + 0.55 * craze) * (1 - hole)
    cm = np.zeros((S, S))
    if v >= 2:
        segs = []
        for k in range(rng.integers(3, 6)):
            a = rng.uniform(0, 2 * np.pi)
            crack_walk(rng, np.cos(a) * rh, np.sin(a) * rh, a, rng.uniform(0.2, 0.5), wiggle=0.25, branch=0.06, w=1.0, segs=segs)
        cm = line_mask((S, S), segs, 1.0)
    lip = np.exp(-((r - rh * 1.25) / (rh * 0.3)) ** 2)
    c.mid = np.clip(np.maximum(white, cm * 0.9), 0, 1)
    c.core = hole
    c.inner = np.zeros((S, S))
    c.h = SURF + 0.05 * lip - (SURF - 0.05) * hole - 0.06 * cm
    c.alpha = np.clip(np.maximum.reduce([hole, white, cm]), 0, 1)
    c.alb = 0.5 + 0.05 * (craze - 0.5)
    c.rough = 0.5 + 0.2 * white
    return finish(c)


def rubber(rng, v):
    """rubber: small self-closing star slit, abraded lighter scuff, shallow crater"""
    c = Cell()
    x, y, r, th = grid()
    n = int(rng.integers(3, 6))
    ph = rng.uniform(0, 6)
    star = 0.05 + 0.07 * np.abs(np.cos(th * n / 2 + ph)) ** 6
    slit = 1 - sstep(star * 0.8, star, r)
    scuff = (1 - sstep(0.12, 0.3 + 0.08 * angular(rng, th, 6), r)) * (0.4 + 0.6 * fbm(rng, 40, 3))
    c.core = slit
    c.mid = np.clip(scuff * (1 - slit), 0, 1)
    c.inner = np.zeros((S, S))
    c.h = SURF - 0.15 * (1 - sstep(0, 0.25, r)) - 0.5 * slit
    c.alpha = np.clip(np.maximum(slit, scuff), 0, 1)
    c.alb = 0.5 + 0.1 * (fbm(rng, 60, 2) - 0.5)
    c.rough = 0.5 + 0.1 * scuff
    return finish(c)


def fabric(rng, v):
    """woven fabric / sacking / tarp: frayed hole with loose threads across it, bullet wipe ring (grey), fill showing"""
    c = Cell()
    x, y, r, th = grid()
    rh = rng.uniform(0.1, 0.14)
    edge = rh * (1 + 0.25 * angular(rng, th, 9) + 0.1 * angular(rng, th, 40))
    hole = 1 - sstep(edge * 0.95, edge * 1.03, r)
    weave = (0.5 + 0.5 * np.sin(x * S * 0.45)) * (0.5 + 0.5 * np.sin(y * S * 0.45))
    # loose threads: warp / weft ends hanging into the hole
    th_m = np.zeros((S, S))
    segs = []
    for k in range(rng.integers(6, 14)):
        a = rng.uniform(0, 2 * np.pi)
        ax = rng.choice([0, np.pi / 2]) + rng.normal(0, 0.25)
        x0, y0 = np.cos(a) * rh * 1.05, np.sin(a) * rh * 1.05
        L = rng.uniform(0.04, 0.12)
        segs.append((x0, y0, x0 - np.cos(ax) * L * np.sign(np.cos(a) + 1e-3), y0 - np.sin(ax) * L * np.sign(np.sin(a) + 1e-3), 0.9, 0.6))
    th_m = line_mask((S, S), segs, 1.0)
    wipe = np.exp(-((r - edge * 1.15) / (rh * 0.35)) ** 2) * (1 - hole)
    c.core = np.clip(hole * (1 - th_m) + 0.5 * wipe, 0, 1)
    c.inner = np.clip(th_m + 0.6 * (1 - sstep(edge, edge * 1.35, r)) * (1 - hole), 0, 1)    # frayed lighter fibres
    c.mid = np.zeros((S, S))
    c.h = SURF - 0.1 * (1 - sstep(edge, edge * 1.6, r)) - (SURF - 0.1) * hole * (1 - th_m) + 0.03 * (weave - 0.5)
    c.alpha = np.clip(np.maximum.reduce([hole, wipe * 0.9, c.inner]), 0, 1)
    c.alb = 0.5 + 0.1 * (weave - 0.5)
    c.rough = 0.5 + 0.0 * r
    return finish(c)


def paper(rng, v):
    """paper / cardboard: torn hole with a lighter fibrous edge flap, dark bullet-wipe ring, corrugation inside (v>=2)"""
    c = Cell()
    x, y, r, th = grid()
    rh = rng.uniform(0.08, 0.12)
    edge = rh * (1 + 0.15 * angular(rng, th, 12) + 0.08 * angular(rng, th, 50))
    hole = 1 - sstep(edge * 0.96, edge * 1.02, r)
    torn = (r < edge * (1.25 + 0.35 * fbm(rng, 30, 3))) * (1 - hole)
    torn = ndimage.gaussian_filter(torn.astype(float), 0.7)
    wipe = np.exp(-((r - edge * 1.1) / (rh * 0.3)) ** 2) * (1 - hole)
    flute = 0.5 + 0.5 * np.sin(x * 2 * np.pi / 0.05)
    c.core = np.clip(hole * (0.75 if v >= 2 else 1.0) + 0.45 * wipe, 0, 1)
    c.inner = np.clip(np.maximum(torn * 0.9, hole * flute * (0.6 if v >= 2 else 0.0)), 0, 1)
    c.mid = np.zeros((S, S))
    c.h = SURF - 0.04 * torn - 0.6 * hole * (1 - 0.3 * flute * (v >= 2))
    c.alpha = np.clip(np.maximum.reduce([hole, torn, wipe * 0.9]), 0, 1)
    c.alb = 0.5 + 0.08 * (fbm(rng, 70, 2) - 0.5)
    c.rough = 0.5 + 0.0 * r
    return finish(c)


def bark(rng, v):
    """tree trunk: bark knocked off in a ragged patch (recessed by the bark thickness), red-brown inner bark at the torn
    edge, fresh pale wood inside, dark hole"""
    c = Cell()
    x, y, r, th = grid()
    ex = 1.25
    re = np.hypot(x / ex, y)
    th2 = np.arctan2(y, x / ex)
    rp = rng.uniform(0.3, 0.42) * (1 + 0.3 * angular(rng, th2, 5) + 0.12 * angular(rng, th2, 26))
    patch = 1 - sstep(rp * 0.95, rp * 1.02, re)
    inner_bark = ndimage.gaussian_filter((ndimage.binary_dilation(patch > 0.5, iterations=6) & ~(patch > 0.5)).astype(float), 1.0)
    hole = 1 - sstep(0.06, 0.09, re)
    grain = fbm(rng, 6, 4, shape=(S // 48 + 8, S))
    grain = ndimage.zoom(grain, (S / grain.shape[0], 1), order=1)[:S, :S]
    c.inner = np.clip(patch * (1 - hole), 0, 1)
    c.mid = np.clip(inner_bark, 0, 1)
    c.core = hole
    c.h = SURF - 0.3 * patch - 0.5 * hole + 0.04 * (grain - 0.5) * patch + 0.05 * inner_bark
    c.alpha = np.clip(np.maximum.reduce([patch, inner_bark]), 0, 1)
    c.alb = 0.5 + 0.2 * (grain - 0.5) * patch
    c.rough = 0.55 + 0.0 * r
    return finish(c)


SETS = {
    # name: (generator, depth_ratio = full height range / variant width, for the baked normal)
    "Masonry": (masonry, 0.35),
    "WoodIn": (wood_in, 0.25),
    "WoodOut": (wood_out, 0.35),
    "MetalIn": (metal_in, 0.12),
    "MetalOut": (metal_out, 0.12),
    "Lead": (lead, 0.06),
    "Glass": (glass, 0.05),
    "Plastic": (plastic, 0.15),
    "Rubber": (rubber, 0.15),
    "Fabric": (fabric, 0.12),
    "Paper": (paper, 0.1),
    "Bark": (bark, 0.3),
}


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    want = sys.argv[2:] or list(SETS)
    for i, name in enumerate(SETS):
        if name not in want:
            continue
        gen, dr = SETS[name]
        cells = [gen(np.random.default_rng(1000 + 17 * i + v), v) for v in range(4)]
        save_set(out, name, cells, dr)
        print("set", name)


if __name__ == "__main__":
    main()
