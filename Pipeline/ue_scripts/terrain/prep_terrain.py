# Pre-processing for the UE terrain port (run in WSL: ~/ai-video/venv/bin/python -I prep_terrain.py)
# Writes C:\Users\confido_employee\ue_scripts\terrain\data\:
#   main.r16 (4159x4159 uint16, 2 m, row = godot x, col = -godot z), main_holes.r8 (visibility 255 = hole)
#   near.r16 (1017x1017 uint16, 0.25 m), canopy.png (L8 0.5 m crown mask), slices/{alb,nrao}_<i>.png (8 layers each)
#   meta.json (landscape transforms / scales; read by build_terrain_level.py) + error stats
import json, os, sys
import numpy as np
from PIL import Image

BR = '/mnt/c/Users/confido_employee/BallisticRange'
OUT = '/mnt/c/Users/confido_employee/ue_scripts/terrain/data'
os.makedirs(OUT + '/slices', exist_ok=True)
L = json.load(open(BR + '/range/data/layout.json'))

maps = []
for h in L['heightmaps']:
    a = np.fromfile(BR + '/range/data/' + h['file'].split('/')[-1], '<f4').reshape(h['nz'], h['nx']).astype(np.float64)
    a *= h['spacing']                       # stored in units of the grid spacing (height_unit) -> metres
    maps.append(dict(a=a, **h))
# maps order = near, fine0, fine1, coarse (finest first, as RangeWorld.height_at)


def samp(m, x, z):
    """bilinear like RangeWorld.height_at (coordinates clamped into the map)"""
    sp = m['spacing']
    fx = np.clip((x - m['x0']) / sp, 0, m['nx'] - 1 - 1e-9)
    fz = np.clip((z - m['z0']) / sp, 0, m['nz'] - 1 - 1e-9)
    ix = np.floor(fx).astype(np.int64); iz = np.floor(fz).astype(np.int64)
    tx = fx - ix; tz = fz - iz
    a = m['a']
    return (a[iz, ix] * (1 - tx) + a[iz, ix + 1] * tx) * (1 - tz) + (a[iz + 1, ix] * (1 - tx) + a[iz + 1, ix + 1] * tx) * tz


def inside_w(m, x, z, feather):
    """1 inside the map, ramping to 0 over `feather` metres at its edges (0 outside)"""
    sp = m['spacing']
    w = (m['nx'] - 1) * sp; d = (m['nz'] - 1) * sp
    dx = np.minimum(x - m['x0'], m['x0'] + w - x)
    dz = np.minimum(z - m['z0'], m['z0'] + d - z)
    e = np.minimum(dx, dz)
    if feather <= 0:
        return (e >= 0).astype(np.float64)
    return np.clip(e / feather, 0, 1)


def height_at_exact(x, z):
    """RangeWorld.height_at: first map (finest) containing the point, no blending"""
    out = np.full(np.shape(x), np.nan)
    for m in maps:
        sp = m['spacing']
        fx = (x - m['x0']) / sp; fz = (z - m['z0']) / sp
        ok = (fx >= 0) & (fz >= 0) & (fx < m['nx'] - 1) & (fz < m['nz'] - 1) & np.isnan(out)
        if ok.any():
            out[ok] = samp(m, x[ok], z[ok])
    return out


def samp_fine(x, z):
    """fine0 (z >= -2048) and fine1 abut at z = -2048 (match to < 1 mm): one 2 m map"""
    return np.where(z >= -2048.0, samp(maps[1], x, z), samp(maps[2], x, z))


def rect_w(x, z, x0, z0, x1, z1, feather):
    e = np.minimum(np.minimum(x - x0, x1 - x), np.minimum(z - z0, z1 - z))
    return np.clip(e / feather, 0, 1)


def composite(x, z):
    h = samp(maps[3], np.clip(x, -4096, 4096), np.clip(z, -6144, 2048))   # coarse 8 m, edge-extended into the padding
    w = rect_w(x, z, -1024, -4096, 1024, 0, 16.0)                          # fine 2 m, 16 m blend band at its outer edge
    if (w > 0).any():
        h = np.where(w > 0, h * (1 - w) + samp_fine(x, z) * w, h)
    w = rect_w(x, z, -128, -232, 128, 24, 4.0)                             # near 0.25 m (point-sampled every 2 m here)
    if (w > 0).any():
        h = np.where(w > 0, h * (1 - w) + samp(maps[0], x, z) * w, h)
    return h


# ---------------------------------------------------------------- main landscape: 33x33 components of 2x2 sections x 63 quads
QPS, SPC, NCOMP = 63, 2, 33
N = NCOMP * QPS * SPC + 1                      # 4159 vertices
SP = 2.0
XMIN = -4096.0 - 62.0                          # godot x of row 0   (rows: +x  = UE +Y)
ZMAX = 2048.0 + 62.0                           # godot z of column 0 (cols: -z = UE +X)
SCALEZ_MAIN = 75.0                             # cm per (1/128 local unit): quantum 0.586 cm, range +-192 m
ZLOC_MAIN = 17200.0                            # actor Z (cm): covers -20.05 m .. 363.95 m
gx = XMIN + SP * np.arange(N)                  # per row
gz = ZMAX - SP * np.arange(N)                  # per column
Hm = np.empty((N, N))
for r0 in range(0, N, 512):
    r1 = min(N, r0 + 512)
    X, Z = np.meshgrid(gx[r0:r1], gz, indexing='ij')
    Hm[r0:r1] = composite(X, Z)


def quant(h_m, zloc, scalez):
    v = np.round((h_m * 100.0 - zloc) * 128.0 / scalez + 32768.0)
    assert v.min() >= 0 and v.max() <= 65535, (v.min(), v.max())
    return v.astype(np.uint16)


def dequant(v, zloc, scalez):
    return ((v.astype(np.float64) - 32768.0) * scalez / 128.0 + zloc) / 100.0


Qm = quant(Hm, ZLOC_MAIN, SCALEZ_MAIN)
Qm.tofile(OUT + '/main.r16')
Hm_q = dequant(Qm, ZLOC_MAIN, SCALEZ_MAIN)

# ---------------------------------------------------------------- near landscape: 8x8 components of 1 section x 127 quads
NQ, NC = 127, 8
NN = NQ * NC + 1                               # 1017 vertices, 0.25 m -> 254 m
NSP = 0.25
NX0, NZMAX = -128.0, 22.0                      # rows: x -128..126, cols: z 22..-232 (both on the main 2 m grid)
SCALEZ_NEAR = 4.0                              # quantum 0.031 cm, range +-10.24 m
ZLOC_NEAR = 0.0
nx_ = NX0 + NSP * np.arange(NN)
nz_ = NZMAX - NSP * np.arange(NN)
XN, ZN = np.meshgrid(nx_, nz_, indexing='ij')
Hn = samp(maps[0], XN, ZN)                     # exact near samples (0.25 m grid coincides with hm_near)
# main surface (as quantised + linearly interpolated along the main grid) at the near vertices
r_main = (XN - XMIN) / SP; c_main = (ZMAX - ZN) / SP
r0 = np.floor(r_main).astype(int); c0 = np.floor(c_main).astype(int)
tr = r_main - r0; tc = c_main - c0
r1 = np.minimum(r0 + 1, N - 1); c1 = np.minimum(c0 + 1, N - 1)
# UE landscape triangulation inside a quad: split along (0,0)-(1,1) diagonal -> use the matching triangle interpolation
h00 = Hm_q[r0, c0]; h11 = Hm_q[r1, c1]; h10 = Hm_q[r1, c0]; h01 = Hm_q[r0, c1]
# local quad coords: u = column frac (UE X), v = row frac (UE Y); tri A (u>=v): 00,10u,11 ; tri B: 00,01v,11
u = tc; v = tr
Hmain_at_near = np.where(u >= v, h00 + (h01 - h00) * u + (h11 - h01) * v, h00 + (h10 - h00) * v + (h11 - h10) * u)
# blend band: border vertices = main surface exactly, ramp to the true near data over 3 m
edge = np.minimum.reduce([XN - NX0, (NX0 + NSP * (NN - 1)) - XN, NZMAX - ZN, ZN - (NZMAX - NSP * (NN - 1))])
wb = np.clip(edge / 3.0, 0, 1)
wb = wb * wb * (3 - 2 * wb)
Hn_b = Hmain_at_near * (1 - wb) + Hn * wb
Qn = quant(Hn_b, ZLOC_NEAR, SCALEZ_NEAR)
Qn.tofile(OUT + '/near.r16')
Hn_q = dequant(Qn, ZLOC_NEAR, SCALEZ_NEAR)

# hole in the main landscape: quads whose min corner lies in [r_a, r_b) x [c_a, c_b)
r_a = int(round((NX0 - XMIN) / SP)); r_b = int(round((NX0 + NSP * (NN - 1) - XMIN) / SP))
c_a = int(round((ZMAX - NZMAX) / SP)); c_b = int(round((ZMAX - (NZMAX - NSP * (NN - 1))) / SP))
holes = np.zeros((N, N), np.uint8)
holes[r_a:r_b, c_a:c_b] = 255
holes.tofile(OUT + '/main_holes.r8')

# ---------------------------------------------------------------- error stats vs RangeWorld.height_at
stats = {}
X, Z = np.meshgrid(gx, gz, indexing='ij')
inside = (X >= -4096) & (X < 4088) & (Z >= -6136) & (Z < 2048)
ex = height_at_exact(X[inside], Z[inside])
d = Hm_q[inside] - ex
stats['main_vertex_err_m'] = dict(max=float(np.nanmax(np.abs(d))), rms=float(np.sqrt(np.nanmean(d ** 2))),
                                  p99=float(np.nanpercentile(np.abs(d), 99)))
outside_feather = np.abs(Hm[inside] - ex)
mask_q = np.abs(Hm_q[inside] - Hm[inside])
stats['main_quantisation_err_m'] = float(mask_q.max())
dn = Hn_q - Hn
stats['near_vertex_err_m'] = dict(max=float(np.abs(dn).max()), rms=float(np.sqrt((dn ** 2).mean())),
                                  interior_max=float(np.abs(dn[wb >= 1]).max()))
# random off-grid points in the fine (2 m) area: triangle interpolation vs bilinear source
rng = np.random.default_rng(1)
px = rng.uniform(-1000, 1000, 200000); pz = rng.uniform(-4090, -240, 200000)
rr = (px - XMIN) / SP; cc = (ZMAX - pz) / SP
ra = np.floor(rr).astype(int); ca = np.floor(cc).astype(int); v = rr - ra; u = cc - ca
a00 = Hm_q[ra, ca]; a11 = Hm_q[ra + 1, ca + 1]; a10 = Hm_q[ra + 1, ca]; a01 = Hm_q[ra, ca + 1]
tri = np.where(u >= v, a00 + (a01 - a00) * u + (a11 - a01) * v, a00 + (a10 - a00) * v + (a11 - a10) * u)
do = tri - height_at_exact(px, pz)
stats['fine_area_offgrid_err_m'] = dict(max=float(np.abs(do).max()), rms=float(np.sqrt((do ** 2).mean())))
print(json.dumps(stats, indent=1))

meta = dict(
    main=dict(file='main.r16', holes='main_holes.r8', size=N, sections=SPC, quads=QPS,
              location_cm=[-ZMAX * 100.0, XMIN * 100.0, ZLOC_MAIN], scale=[SP * 100, SP * 100, SCALEZ_MAIN],
              hole_rect_godot=[NX0, NZMAX - NSP * (NN - 1), NSP * (NN - 1), NSP * (NN - 1)]),
    near=dict(file='near.r16', size=NN, sections=1, quads=NQ,
              location_cm=[-NZMAX * 100.0, NX0 * 100.0, ZLOC_NEAR], scale=[NSP * 100, NSP * 100, SCALEZ_NEAR]),
    heights_m=[float(Hm.min()), float(Hm.max())], stats=stats)
json.dump(meta, open(OUT + '/meta.json', 'w'), indent=1)

# ---------------------------------------------------------------- canopy mask (RangeGround._build_canopy_mask)
CR = (-128.0, -232.0, 256.0, 256.0); CT = 0.5
W = int(CR[2] / CT); H = int(CR[3] / CT)
px_ = np.zeros((H, W), np.float32)
radii = [2.871, 3.299, 2.958, 2.943, 7.561, 4.232, 0.916, 0.531, 0.472]
veg = L['veg']; buf = np.fromfile(BR + '/range/data/veg.bin', '<f4')
ntree = 0
for g in veg['groups']:
    if g['cls'] not in ('conifer', 'broadleaf'):
        continue
    layer = int(veg['layer_offset'].get(g['cls'], 0)) + int(g.get('variant', 0))
    br = radii[layer] if layer < len(radii) else 3.0
    for i in range(int(g['count'])):
        o = (int(g['start']) + i) * 16
        tx, tz = buf[o + 3], buf[o + 11]
        r = br * float(np.linalg.norm([buf[o], buf[o + 4], buf[o + 8]]))
        if not (CR[0] - r <= tx <= CR[0] + CR[2] + r and CR[1] - r <= tz <= CR[1] + CR[3] + r):
            continue
        ntree += 1
        i0 = max(int((tx - r * 1.1 - CR[0]) / CT), 0); i1 = min(int((tx + r * 1.1 - CR[0]) / CT) + 1, W - 1)
        j0 = max(int((tz - r * 1.1 - CR[1]) / CT), 0); j1 = min(int((tz + r * 1.1 - CR[1]) / CT) + 1, H - 1)
        if i1 < i0 or j1 < j0:
            continue
        ii, jj = np.meshgrid(np.arange(i0, i1 + 1), np.arange(j0, j1 + 1))
        d = np.hypot(CR[0] + (ii + 0.5) * CT - tx, CR[1] + (jj + 0.5) * CT - tz) / r
        t = np.clip((d - 0.35) / 0.7, 0, 1); val = 1 - t * t * (3 - 2 * t)
        px_[j0:j1 + 1, i0:i1 + 1] = np.maximum(px_[j0:j1 + 1, i0:i1 + 1], val)
Image.fromarray((np.clip(px_, 0, 1) * 255).astype(np.uint8), 'L').save(OUT + '/canopy.png')
print('canopy trees', ntree)

# ---------------------------------------------------------------- terrain texture slices (2 cols x 4 rows of 2048)
if '--no-slices' not in sys.argv:
    for name, tag in (('terrain_albedo_h', 'alb'), ('terrain_nrao', 'nrao')):
        im = Image.open(BR + '/assets/textures/range/terrain/%s.webp' % name).convert('RGBA')
        S = 2048
        for i in range(8):
            c, r = i % 2, i // 2
            im.crop((c * S, r * S, c * S + S, r * S + S)).save(OUT + '/slices/%s_%d.png' % (tag, i))
        print('sliced', name, im.size)
