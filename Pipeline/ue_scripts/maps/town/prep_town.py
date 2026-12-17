# W14 TOWN step 1 (numpy, no UE): heightmap + splat maps + landscape texture slices for Vellmont.
#   ~/ai-video/venv/bin/python -I prep_town.py [--no-slices]
# Out (ue_scripts/maps/town/data/):
#   town.r16          LS_SIZE^2 uint16 little-endian, index = Y * size + X (world +X columns, +Y rows)
#   splat_a.png       RGBA8 SPLAT_RES^2, weights of layers 0..3 (grass, lawn, dirt, gravel)
#   splat_b.png       RGBA8, layers 4..7 (setts, asphalt, slabs, setts_small); row 0 = world y0 (no flip)
#   slices/alb_<i>.png  RGBA 2048 (RGB albedo, A height),  slices/nrao_<i>.png RGBA (normal x, y DX convention, rough, ao)
#   backdrop.json     hill ring parameters for the backdrop mesh (build_backdrop)
#   meta.json
import os, sys, json, math
import numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import town_layout as T

OUT = HERE + '/data'
os.makedirs(OUT + '/slices', exist_ok=True)
N = T.LS_SIZE
ox, oy = T.LS_ORIGIN
q = T.LS_QUAD


# ---------------------------------------------------------------------------------------------------- noise
def vnoise(x, y, seed):
    xi = np.floor(x).astype(np.int64); yi = np.floor(y).astype(np.int64)
    fx = x - xi; fy = y - yi
    ux = fx * fx * (3 - 2 * fx); uy = fy * fy * (3 - 2 * fy)

    def h(a, b):
        v = (a * 374761393 + b * 668265263 + seed * 2147483647) & 0xFFFFFFFF
        v = (v ^ (v >> 13)) * 1274126177 & 0xFFFFFFFF
        return ((v ^ (v >> 16)) & 0xFFFF) / 65535.0
    return (h(xi, yi) * (1 - ux) + h(xi + 1, yi) * ux) * (1 - uy) + (h(xi, yi + 1) * (1 - ux) + h(xi + 1, yi + 1) * ux) * uy


def fbm(x, y, seed, oct=5):
    s = 0.0; a = 0.5; f = 1.0; tot = 0.0
    for o in range(oct):
        s = s + a * vnoise(x * f, y * f, seed + o * 17)
        tot += a; a *= 0.5; f *= 2.03
    return s / tot


# ---------------------------------------------------------------------------------------------------- heights
xs = ox + np.arange(N) * q
ys = oy + np.arange(N) * q
X, Y = np.meshgrid(xs, ys)          # [row = y, col = x]
cx0, cx1, cy0, cy1 = T.TOWN_CORE
dx = np.maximum(np.maximum(cx0 - X, X - cx1), 0.0)
dy = np.maximum(np.maximum(cy0 - Y, Y - cy1), 0.0)
d = np.hypot(dx, dy)
# hill height by direction (angle from the town centre (110, 30))
ang = np.arctan2(Y - 30.0, X - 110.0)
# west 18 m, south 36 m, north 30 m, east 26 m (smoothly interpolated by angle)
hdir = 27 + 4.5 * np.cos(ang) - 3.0 * np.sin(ang)
hdir = np.clip(hdir, 16.0, 38.0)
reach = 110.0
t = np.clip(d / reach, 0, 1.4)
ramp = np.where(t < 1, t * t * (3 - 2 * t), 1 + (t - 1) * 0.5)
n1 = fbm(X / 90.0, Y / 90.0, 3)
n2 = fbm(X / 23.0, Y / 23.0, 9)
H = hdir * ramp * (0.75 + 0.5 * n1) + ramp * (n2 - 0.5) * 3.0
# a little lift right outside the core so the rows sit on a terrace (no visible cliff)
H += np.clip(d / 12.0, 0, 1) * 0.4

# town core: design street levels (flat setts, lowered carriageways), blended into the hills
Z = np.zeros_like(X)
for name, x0, x1, y0, y1, layer, zz in T.STREETS:
    m = (X >= x0 - 1e-6) & (X <= x1 + 1e-6) & (Y >= y0 - 1e-6) & (Y <= y1 + 1e-6)
    Z[m] = zz
# kerb edges: a carriageway vertex ON the kerb line stays at sidewalk level (the step happens on the road side)
for name, x0, x1, y0, y1, layer, zz in T.STREETS:
    if zz < 0:
        m = ((np.isclose(X, x0) | np.isclose(X, x1)) & (Y >= y0) & (Y <= y1)) | ((np.isclose(Y, y0) | np.isclose(Y, y1)) & (X >= x0) & (X <= x1))
        Z[m] = 0.0 if name != 'tracks' else zz
for x0, x1, y0, y1 in T.ROAD_RAMPS:
    m = (X >= x0) & (X <= x1) & (Y > y0) & (Y < y1)
    Z[m] = -T.ROAD_DROP * (X[m] - x0) / (x1 - x0)
# the tracks bed: soft edge
tr = [s for s in T.STREETS if s[0] == 'tracks'][0]
inside = (d <= 0)
Hall = np.where(inside, Z, Z * 0 + H)
heights_m = Hall
hmin, hmax = float(heights_m.min()), float(heights_m.max())
print('heights m: min %.2f max %.2f  (core z range %.2f..%.2f)' % (hmin, hmax, float(Z.min()), float(Z.max())))
units = np.round(heights_m * 100.0 * 128.0 / T.LS_ZSCALE + 32768.0)
assert units.min() >= 0 and units.max() <= 65535
units.astype('<u2').tofile(OUT + '/town.r16')

# ---------------------------------------------------------------------------------------------------- splats
S = T.SPLAT_RES
st = T.LS_EXTENT / S
sx = ox + (np.arange(S) + 0.5) * st
sy = oy + (np.arange(S) + 0.5) * st
SX, SY = np.meshgrid(sx, sy)
W = np.zeros((8, S, S), np.float32)
sdx = np.maximum(np.maximum(cx0 - SX, SX - cx1), 0.0)
sdy = np.maximum(np.maximum(cy0 - SY, SY - cy1), 0.0)
sd = np.hypot(sdx, sdy)
nn = fbm(SX / 7.0, SY / 7.0, 21)
nb = fbm(SX / 40.0, SY / 40.0, 33)
# outside: meadow grass with dirt/gravel patches; inside the core (yards, under buildings): dirt + gravel + lawn
grass = np.clip((nn - 0.2) * 5, 0, 1)
W[T.L['grass']] = grass
W[T.L['dirt']] = 1 - grass
core = sd <= 0
W[:, core] = 0
g = np.clip((nn[core] - 0.28) * 3, 0, 1)
gr = (1 - g) * np.clip(nb[core] * 1.2, 0, 1)
W[T.L['grass'], core] = g
W[T.L['gravel'], core] = gr
W[T.L['dirt'], core] = 1 - g - gr
# park lawn
px0, px1, py0, py1 = T.LIME_PARK
m = (SX >= px0) & (SX <= px1) & (SY >= py0) & (SY <= py1)
W[:, m] = 0; W[T.L['lawn'], m] = 1
for name, x0, x1, y0, y1, layer, zz in T.STREETS:
    m = (SX >= x0) & (SX <= x1) & (SY >= y0) & (SY <= y1)
    W[:, m] = 0
    W[T.L[layer], m] = 1
# tree pits (dirt) around avenue trees, lawn verge along Lime Walk
for kind, x, y in T.tree_spots():
    if kind == 'avenue':
        m = (np.abs(SX - x) < 0.75) & (np.abs(SY - y) < 0.75)
        W[:, m] = 0; W[T.L['dirt'], m] = 1
    elif kind == 'limewalk':
        m = (np.abs(SX - x) < 1.4) & (np.abs(SY - y) < 4.5)
        W[:, m] = 0; W[T.L['lawn'], m] = 1
W /= np.maximum(W.sum(0, keepdims=True), 1e-6)
a = (np.clip(W[0:4], 0, 1) * 255 + 0.5).astype(np.uint8).transpose(1, 2, 0)
b = (np.clip(W[4:8], 0, 1) * 255 + 0.5).astype(np.uint8).transpose(1, 2, 0)
Image.fromarray(a, 'RGBA').save(OUT + '/splat_a.png')
Image.fromarray(b, 'RGBA').save(OUT + '/splat_b.png')
# preview (layer colours)
pal = np.array([[90, 130, 50], [60, 120, 40], [130, 100, 70], [150, 150, 140], [120, 120, 125], [40, 40, 45], [190, 185, 175], [100, 95, 95]], np.float32)
prev = np.tensordot(W.transpose(1, 2, 0), pal, axes=1)
shade = (heights_m - hmin) / max(hmax - hmin, 1e-3)
Image.fromarray(np.clip(prev, 0, 255).astype(np.uint8)[::-1], 'RGB').resize((1024, 1024)).save(OUT + '/splat_preview.png')
Image.fromarray((shade * 255).astype(np.uint8)[::-1], 'L').save(OUT + '/height_preview.png')

# ---------------------------------------------------------------------------------------------------- slices
RANGE = 'C:/Users/confido_employee/ue_scripts/terrain/data/slices'.replace('C:/', '/mnt/c/')
PH = '/mnt/c/Users/confido_employee/ue_assets_w14/town/ph'
SRC = {   # layer -> ('range', slice index) | ('ph', id)
    'grass': ('range', 0), 'lawn': ('range', 1), 'dirt': ('range', 2), 'gravel': ('range', 3),
    'setts': ('ph', 'cobblestone_floor_08'), 'asphalt': ('ph', 'asphalt_02'), 'slabs': ('ph', 'concrete_pavement_02'),
    'setts_small': ('ph', 'cobblestone_03'),
}
if '--no-slices' not in sys.argv:
    for i, lay in enumerate(T.LAYERS):
        kind, sid = SRC[lay]
        if kind == 'range':
            alb = Image.open('%s/alb_%d.png' % (RANGE, sid)).convert('RGBA')
            nr = np.array(Image.open('%s/nrao_%d.png' % (RANGE, sid)).convert('RGBA'))
            nr[..., 1] = 255 - nr[..., 1]          # Godot (GL) normal -> DX convention
            nrao = Image.fromarray(nr, 'RGBA')
        else:
            p = '%s/%s/%s_%%s_2k.jpg' % (PH, sid, sid)
            diff = Image.open(p % 'diff').convert('RGB').resize((2048, 2048), Image.LANCZOS)
            disp = Image.open(p % 'disp').convert('L').resize((2048, 2048), Image.LANCZOS)
            nor = np.array(Image.open(p % 'nor_dx').convert('RGB').resize((2048, 2048), Image.LANCZOS))
            arm = np.array(Image.open(p % 'arm').convert('RGB').resize((2048, 2048), Image.LANCZOS))
            alb = Image.merge('RGBA', (*diff.split(), disp))
            nrao = Image.fromarray(np.stack([nor[..., 0], nor[..., 1], arm[..., 1], arm[..., 0]], -1), 'RGBA')
        alb.save(OUT + '/slices/alb_%d.png' % i)
        nrao.save(OUT + '/slices/nrao_%d.png' % i)
        print('slice', i, lay, kind, sid)

# extra slices for M_Town_Tri only (NOT in the landscape texture arrays): data/slices_extra/{alb,nrao}_<name>.png, 1024
EXTRA = {'wood': 'weathered_planks'}
os.makedirs(OUT + '/slices_extra', exist_ok=True)
for name, sid in EXTRA.items():
    p = '%s/%s/%s_%%s_2k.jpg' % (PH, sid, sid)
    R_ = 1024
    diff = Image.open(p % 'diff').convert('RGB').resize((R_, R_), Image.LANCZOS)
    disp = Image.open(p % 'disp').convert('L').resize((R_, R_), Image.LANCZOS)
    nor = np.array(Image.open(p % 'nor_dx').convert('RGB').resize((R_, R_), Image.LANCZOS))
    arm = np.array(Image.open(p % 'arm').convert('RGB').resize((R_, R_), Image.LANCZOS))
    Image.merge('RGBA', (*diff.split(), disp)).save(OUT + '/slices_extra/alb_%s.png' % name)
    Image.fromarray(np.stack([nor[..., 0], nor[..., 1], arm[..., 1], arm[..., 0]], -1), 'RGBA').save(OUT + '/slices_extra/nrao_%s.png' % name)
    print('extra slice', name, sid)

meta = dict(size=N, quad_m=q, origin_m=[ox, oy], zscale=T.LS_ZSCALE, location_cm=[ox * 100, oy * 100, 0.0],
            scale=[q * 100, q * 100, T.LS_ZSCALE], heights_m=[hmin, hmax], splat_res=S, layers=T.LAYERS)
json.dump(meta, open(OUT + '/meta.json', 'w'), indent=1)
print('PREP_DONE', meta)
