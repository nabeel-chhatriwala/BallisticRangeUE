# LAKE: lake basin carve (run in WSL: ~/ai-video/venv/bin/python -I carve.py)
# Input : out/h_near_final.r16 (1017^2, 0.25 m, Landscape_RangeNear), out/h_main_final.r16 (4159^2, 2 m, Landscape_Range)
#         = the CURRENT landscape heights exported from the shadow (export_heights.py)
# Output: out/carve_near.r16 / out/carve_main.r16 (changed sub-rectangles), out/carve.json (rects + lake params),
#         out/lake_preview.png, out/lake_depth.png
# The lake: shoreline = smooth closed curve through PTS (UE metres) at water level LEVEL. Inside: shelving beach
# (slope 0.15) then a drop-off to ~3 m with low-frequency bottom relief; outside: a bank that rises from the waterline
# with a finite slope back to the original ground within 1.5..6 m. Objects (targets, signs, berm, rocks, road, poles)
# are protected (no height change in their footprint). The near/main seam at X = 232 m is kept exact by blending the
# near landscape's last 3 m to the main landscape's (new, quantised, triangle-interpolated) surface, like prep_terrain.
import json, math, sys
import numpy as np
from matplotlib.path import Path
from scipy import ndimage

O = '/mnt/c/Users/confido_employee/ue_scripts/lake/out/'
LEVEL = -0.45                       # water surface, m (UE Z / 100)
DMAX = 3.1                          # max depth scale, m
PTS = [(112, 40), (111.5, 30), (112, 18), (113.5, 9), (118, 5), (126, 3.5), (131.5, 0), (133, -8), (137, -16), (144, -20.5),
       (155, -22), (170, -21.5), (185, -22.5), (200, -22), (215, -21), (232, -22), (250, -21.5), (265, -20), (277, -16),
       (285, -8), (288, 2), (287, 14), (283, 26), (276, 36), (265, 41.5), (250, 43.5), (235, 43), (222, 41), (213, 34),
       (209, 22), (207, 11), (204.5, 5.5), (200, 4), (195.5, 5.5), (193, 11), (191.5, 22), (189, 33), (183, 41), (172, 44),
       (158, 45), (143, 44.5), (128, 44), (118, 43)]
# protected footprints: (x, y, r0) circles in m; rectangles (x0, x1, y0, y1)
PROT_C = [(200.2, 11.6, 2.5), (200.0, 37.3, 1.6), (100.0, 12.8, 1.2), (100.0, 19.8, 1.6), (107.1, -1.8, 1.4), (107.1, -16.5, 1.2),
          (107.2, 3.5, 1.6), (107.5, -12.7, 1.2), (107.5, -6.0, 1.2), (300.2, 28.0, 2.0), (300.0, 38.1, 1.2), (300.0, 53.8, 1.6)] + \
         [(x, -36.0 - (x - 70) * 0.004, 1.2) for x in (70, 103, 136, 169, 202, 235, 268, 301)]
PROT_R = [(107.0, 125.0, -21.0, 2.5),        # 100 m backstop berm (static mesh) footprint
          (60.0, 320.0, -34.0, -28.5)]       # gravel road
PROT_RAMP = 2.0


def catmull(pts, n=12):
    P = np.array(pts, float)
    out = []
    m = len(P)
    for i in range(m):
        p0, p1, p2, p3 = P[(i - 1) % m], P[i], P[(i + 1) % m], P[(i + 2) % m]
        for t in np.linspace(0, 1, n, endpoint=False):
            t2, t3 = t * t, t * t * t
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (-p0 + 3 * p1 - 3 * p2 + p3) * t3))
    return np.array(out)


SHORE = catmull(PTS)
# ---------------------------------------------------------------- signed distance on a 0.25 m working grid
G = 0.25
GX0, GX1, GY0, GY1 = 90.0, 310.0, -45.0, 70.0
gx = np.arange(GX0, GX1 + 1e-6, G); gy = np.arange(GY0, GY1 + 1e-6, G)
GXX, GYY = np.meshgrid(gx, gy)       # rows = Y
inside0 = Path(SHORE).contains_points(np.c_[GXX.ravel(), GYY.ravel()]).reshape(GXX.shape)


def sdf(mask):
    d_out = ndimage.distance_transform_edt(~mask) * G
    d_in = ndimage.distance_transform_edt(mask) * G
    return np.where(mask, -d_in + G * 0.5, d_out - G * 0.5)      # m, negative inside


SD = None   # set below, after fbm is defined


def bilin(A, x, y):
    fx = np.clip((x - GX0) / G, 0, A.shape[1] - 1.001); fy = np.clip((y - GY0) / G, 0, A.shape[0] - 1.001)
    ix = np.floor(fx).astype(int); iy = np.floor(fy).astype(int); tx = fx - ix; ty = fy - iy
    return (A[iy, ix] * (1 - tx) + A[iy, ix + 1] * tx) * (1 - ty) + (A[iy + 1, ix] * (1 - tx) + A[iy + 1, ix + 1] * tx) * ty


_NOISE = {}


def fbm(x, y, octaves):
    """smooth noise from summed random sines, deterministic per octave spec (same field on every call), ~[-1, 1]"""
    key = tuple(octaves)
    if key not in _NOISE:
        rng = np.random.default_rng(abs(hash(key)) % (2 ** 32))
        _NOISE[key] = [[(rng.uniform(0, 2 * math.pi), rng.uniform(0, 2 * math.pi)) for _ in range(n)] for (wl, n) in octaves]
    v = np.zeros_like(x)
    amp = 1.0; tot = 0.0
    for (wl, n), prm in zip(octaves, _NOISE[key]):
        for (a, ph) in prm:
            v += amp * np.sin((x * math.cos(a) + y * math.sin(a)) * 2 * math.pi / wl + ph) / n
        tot += amp; amp *= 0.5
    return v / tot


# irregular shoreline: perturb the smooth curve's distance field by low-frequency noise (coves / points, +-1.6 m)
SD0 = sdf(inside0)
SHORE_NOISE = 1.6 * fbm(GXX, GYY, [(31.0, 3), (12.0, 3), (5.0, 2)])
inside = (SD0 + SHORE_NOISE) < 0
SD = sdf(inside)


def protect(x, y):
    w = np.ones_like(x)
    for (cx, cy, r0) in PROT_C:
        d = np.hypot(x - cx, y - cy)
        w = np.minimum(w, np.clip((d - r0) / PROT_RAMP, 0, 1))
    for (x0, x1, y0, y1) in PROT_R:
        dx = np.maximum(np.maximum(x0 - x, x - x1), 0); dy = np.maximum(np.maximum(y0 - y, y - y1), 0)
        w = np.minimum(w, np.clip(np.hypot(dx, dy) / PROT_RAMP, 0, 1))
    return w * w * (3 - 2 * w)


# fixed noise fields (generated once so near / main sample the same function)
NB = None


def carve(x, y, z0):
    """new height (m) for points x, y (m) with current heights z0 (m)"""
    global NB
    d = bilin(SD, x, y)
    s = np.maximum(-d, 0.0)
    # ---- inside: shelving beach -> drop-off -> saturating to DMAX
    sig0, sig1 = 0.15, 0.32
    # integral of slope sig(s) = sig0 + (sig1-sig0)*smoothstep(1.5, 6, s)  (numeric closed form via cumulative approx)
    t = np.clip((s - 1.5) / 4.5, 0, 1)
    # integral of smoothstep over [1.5, s]: 4.5 * (t^3 - t^4/2)
    ism = 4.5 * (t ** 3 - 0.5 * t ** 4) + np.maximum(s - 6.0, 0)
    Draw = sig0 * s + (sig1 - sig0) * ism
    D = DMAX * np.tanh(Draw / DMAX)
    relief = 0.30 * fbm(x, y, [(38.0, 3), (17.0, 3)]) + 0.06 * fbm(x, y, [(4.5, 3), (2.2, 3)])
    D = D + relief * np.clip((s - 2.5) / 6.0, 0, 1) - 0.035 * fbm(x, y, [(1.6, 2), (0.9, 2)]) * np.clip(s / 1.5, 0, 1)
    zin = LEVEL - np.maximum(D, 0.02 * s)
    # ---- outside: bank back to the original ground, slope ~0.18 at the waterline
    rise = np.maximum(z0 - LEVEL, 0.10)
    Wb = np.clip(rise / 0.09, 1.5, 6.0)
    b = 1.0 - (1.0 - np.clip(d / Wb, 0, 1)) ** 2
    zout = LEVEL + rise * b
    zout = np.maximum(zout, LEVEL + 0.02 + 0.05 * np.maximum(d, 0))       # always dry outside the shoreline
    zout = np.where(d > Wb, np.maximum(z0, LEVEL + 0.02 + 0.05 * d), zout)
    znew = np.where(d < 0, zin, zout)
    # untouched far from the shore
    far = np.clip((d - 7.0) / 2.0, 0, 1)
    znew = znew * (1 - far) + z0 * far
    w = protect(x, y)
    return z0 + (znew - z0) * w


# ---------------------------------------------------------------- landscapes
def load(name, n):
    return np.fromfile(O + 'h_%s_orig.r16' % name, '<u2').reshape(n, n)


NN, NM = 1017, 4159
Hn_q = load('near', NN); Hm_q = load('main', NM)
# world mapping (cm): near X = -2200 + 25 ix, Y = -12800 + 25 iy, Z = (h-32768)*4/128 ; main X = -211000 + 200 ix, Y = -415800 + 200 iy,
#                      Z = 17200 + (h-32768)*75/128
def n_z(h): return (h.astype(np.float64) - 32768.0) * 4.0 / 128.0 / 100.0
def m_z(h): return ((h.astype(np.float64) - 32768.0) * 75.0 / 128.0 + 17200.0) / 100.0
def n_q(z): return np.clip(np.round(z * 100.0 * 128.0 / 4.0 + 32768.0), 0, 65535).astype(np.uint16)
def m_q(z): return np.clip(np.round((z * 100.0 - 17200.0) * 128.0 / 75.0 + 32768.0), 0, 65535).astype(np.uint16)


# main rect (vertex indices, inclusive) covering the far basin + bank + margin
MX1, MX2 = int((225 * 100 + 211000) / 200) - 2, int((300 * 100 + 211000) / 200) + 2
MY1, MY2 = int((-40 * 100 + 415800) / 200) - 2, int((62 * 100 + 415800) / 200) + 2
ix = np.arange(MX1, MX2 + 1); iy = np.arange(MY1, MY2 + 1)
IX, IY = np.meshgrid(ix, iy)
mx = (-211000 + 200.0 * IX) / 100; my = (-415800 + 200.0 * IY) / 100
mz0 = m_z(Hm_q[MY1:MY2 + 1, MX1:MX2 + 1])
mz1 = carve(mx, my, mz0)
Hm_new = Hm_q.copy()
Hm_new[MY1:MY2 + 1, MX1:MX2 + 1] = m_q(mz1)
Hm_new_z = m_z(Hm_new)

# near rect
NX1, NX2 = int((100 * 100 + 2200) / 25), 1016
NY1, NY2 = int((-40 * 100 + 12800) / 25), int((62 * 100 + 12800) / 25)
jx = np.arange(NX1, NX2 + 1); jy = np.arange(NY1, NY2 + 1)
JX, JY = np.meshgrid(jx, jy)
nx = (-2200 + 25.0 * JX) / 100; ny = (-12800 + 25.0 * JY) / 100
nz0 = n_z(Hn_q[NY1:NY2 + 1, NX1:NX2 + 1])
nz1 = carve(nx, ny, nz0)
# seam blend (near border at X = 232 m = ix 1016): main's new surface, UE triangle split along (0,0)-(1,1)
cf = (nx * 100 + 211000) / 200.0; rf = (ny * 100 + 415800) / 200.0
c0 = np.floor(cf).astype(int); r0 = np.floor(rf).astype(int); u = cf - c0; v = rf - r0
c1 = np.minimum(c0 + 1, NM - 1); r1 = np.minimum(r0 + 1, NM - 1)
h00 = Hm_new_z[r0, c0]; h11 = Hm_new_z[r1, c1]; h10 = Hm_new_z[r1, c0]; h01 = Hm_new_z[r0, c1]
main_at = np.where(u >= v, h00 + (h01 - h00) * u + (h11 - h01) * v, h00 + (h10 - h00) * v + (h11 - h10) * u)
edge = (232.0 - nx)                              # only the +X border is inside the edited rect
wb = np.clip(edge / 3.0, 0, 1); wb = wb * wb * (3 - 2 * wb)
nz2 = main_at * (1 - wb) + nz1 * wb
Hn_new = Hn_q.copy()
Hn_new[NY1:NY2 + 1, NX1:NX2 + 1] = n_q(nz2)

# ---------------------------------------------------------------- checks
seam = np.abs(n_z(Hn_new[NY1:NY2 + 1, NX2]) - main_at[:, -1])
print('seam max err (m)', seam.max())
print('near min z', n_z(Hn_new).min(), 'main rect min z', m_z(Hm_new[MY1:MY2 + 1, MX1:MX2 + 1]).min())
# dryness check: outside the shoreline (d > 0.3) nothing below LEVEL in the edit rects
dn = bilin(SD, nx, ny); dm = bilin(SD, mx, my)
zn = n_z(Hn_new[NY1:NY2 + 1, NX1:NX2 + 1]); zm = m_z(Hm_new[MY1:MY2 + 1, MX1:MX2 + 1])
holeX = mx <= 232.0
bad_n = ((dn > 0.3) & (zn < LEVEL + 0.005)).sum(); bad_m = ((dm > 0.3) & (zm < LEVEL + 0.005) & ~holeX).sum()
print('outside-but-wet vertices: near', bad_n, 'main', bad_m)
# protected objects unchanged
for (cx, cy, r0_) in PROT_C:
    if 100 <= cx <= 232:
        j = int(round((cx * 100 + 2200) / 25)); i = int(round((cy * 100 + 12800) / 25))
        print('prot near (%.0f,%.0f) dz=%.4f' % (cx, cy, n_z(Hn_new[i, j]) - n_z(Hn_q[i, j])))
area = inside.sum() * G * G
print('lake area m2 %.0f' % area)
Hn_new[NY1:NY2 + 1, NX1:NX2 + 1].tofile(O + 'carve_near.r16')
Hm_new[MY1:MY2 + 1, MX1:MX2 + 1].tofile(O + 'carve_main.r16')
json.dump({'level_cm': LEVEL * 100, 'near_rect': [NX1, NY1, NX2, NY2], 'main_rect': [MX1, MY1, MX2, MY2],
           'shore_m': SHORE.round(3).tolist(), 'bounds_m': [float(SHORE[:, 0].min()), float(SHORE[:, 1].min()),
                                                           float(SHORE[:, 0].max()), float(SHORE[:, 1].max())],
           'area_m2': float(area)}, open(O + 'carve.json', 'w'), indent=1)
# ---------------------------------------------------------------- preview (depth below level on the working grid)
from PIL import Image, ImageDraw
Zg = carve(GXX, GYY, np.zeros_like(GXX))
dep = np.clip((LEVEL - Zg) / DMAX, 0, 1)
img = np.zeros(GXX.shape + (3,), np.uint8)
img[..., 0] = (40 + 180 * (1 - dep)) * (Zg < LEVEL) + 120 * (Zg >= LEVEL)
img[..., 1] = (90 + 140 * (1 - dep)) * (Zg < LEVEL) + 160 * (Zg >= LEVEL)
img[..., 2] = (150 + 100 * (1 - dep)) * (Zg < LEVEL) + 90 * (Zg >= LEVEL)
im = Image.fromarray(img[::-1]).resize((GXX.shape[1] // 2, GXX.shape[0] // 2))
dr = ImageDraw.Draw(im)
for (cx, cy, r0_) in PROT_C:
    px = (cx - GX0) / G / 2; py = (GY1 - cy) / G / 2
    dr.ellipse([px - 3, py - 3, px + 3, py + 3], outline=(255, 0, 0))
im.save(O + 'lake_preview.png')
print('max depth', (LEVEL - Zg).max())
