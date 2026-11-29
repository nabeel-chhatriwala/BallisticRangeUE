"""ENV2: near-field environment mask T_Env2_NearMask (1024^2 RGBA8, 0.25 m, godot x -128..128, z -232..24; row j <-> z, col i <-> x
like the canopy mask).  R = low-spot wetness (depressions of the near heightmap), G = wear / compaction (firing points, target
approaches, yard, gates), B = tyre-track ruts (service track), A = unmown long grass (fence lines, posts, berm feet, walls).
Run (WSL): python prep_envmask.py  -> ue_assets_env2/packed_data/T_Env2_NearMask.png + preview"""
import json, os, numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
TD = os.path.join(HERE, '..', 'terrain', 'data')
DUMP = os.path.join(HERE, '..', 'range', 'dump')
OUT = '/mnt/c/Users/confido_employee/ue_assets_env2/packed_data'
os.makedirs(OUT, exist_ok=True)
N = 1024; CT = 0.25; X0, Z0 = -128.0, -232.0
xs = X0 + (np.arange(N) + 0.5) * CT
zs = Z0 + (np.arange(N) + 0.5) * CT
GX, GZ = np.meshgrid(xs, zs)          # [j, i]
rng = np.random.default_rng(7)


def ss(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1); return t * t * (3 - 2 * t)


def blur(a, sigma_px):
    """gaussian blur via FFT (periodic padding by reflection)"""
    p = int(3 * sigma_px) + 2
    b = np.pad(a, p, mode='reflect')
    ky = np.fft.fftfreq(b.shape[0])[:, None]; kx = np.fft.fftfreq(b.shape[1])[None, :]
    g = np.exp(-2 * (np.pi * sigma_px) ** 2 * (kx ** 2 + ky ** 2))
    return np.real(np.fft.ifft2(np.fft.fft2(b) * g))[p:-p, p:-p]


def noise(scale_m, seed):
    """smooth value-ish noise 0..1 at a feature scale (m)"""
    r = np.random.default_rng(seed).random((N, N))
    n = blur(r, scale_m / CT / 2.5)
    n = (n - n.mean()) / (n.std() + 1e-9)
    return np.clip(0.5 + n * 0.18, 0, 1)


def seg_dist(ax, az, bx, bz):
    vx, vz = bx - ax, bz - az
    t = np.clip(((GX - ax) * vx + (GZ - az) * vz) / max(vx * vx + vz * vz, 1e-9), 0, 1)
    return np.hypot(GX - ax - vx * t, GZ - az - vz * t), t


# ------------------------------------------------------------------ heights (near.r16: row = iy (godot x), col = ix (godot z))
meta = json.load(open(os.path.join(TD, 'meta.json')))['near']
S = meta['size']
H = np.fromfile(os.path.join(TD, 'near.r16'), '<u2').reshape(S, S).astype(np.float64)
H = (H - 32768.0) * meta['scale'][2] / 128.0            # cm
iy = np.clip(np.round((GX + 128.0) / 0.25).astype(int), 0, S - 1)
ix = np.clip(np.round((22.0 - GZ) / 0.25).astype(int), 0, S - 1)
h = H[iy, ix]                                            # cm at mask texels
hs = blur(h, 0.75 / CT)                                  # drop the +-2 cm hm_near micro noise first
low1 = blur(hs, 3.0 / CT) - hs                           # 3 m basin depth (cm)
low2 = blur(hs, 10.0 / CT) - hs                          # 10 m basin depth
wet = np.clip(ss(1.5, 5.0, low1) * 0.75 + ss(5.0, 16.0, low2) * 0.4, 0, 1)
wet *= 0.6 + 0.8 * noise(4.0, 11)
wet = np.clip(wet, 0, 1)

# ------------------------------------------------------------------ placements
P = json.load(open(os.path.join(DUMP, 'places.json')))
pos = {}
for p in P:
    k = p['file'].split('/')[-1].split('.')[0]
    pos.setdefault(k, []).append((p['xf'][9], p['xf'][10], p['xf'][11]))

wear = np.zeros((N, N))
# firing points: compacted gravel in front of / beside each bench, strongest at the shooter's feet
for (x, y, z) in pos.get('bench', []):
    for dx, dz, r, k in ((0.0, -1.3, 1.6, 1.0), (0.9, 0.9, 1.0, 0.7), (-0.9, 0.9, 1.0, 0.7)):
        d = np.hypot((GX - x - dx) / 1.0, (GZ - z - dz) / 0.75) / r
        wear = np.maximum(wear, k * (1 - ss(0.4, 1.0, d)))
# shed slab front edge (everyone walks along the line)
d, _ = seg_dist(-13.0, -1.9, 13.0, -1.9)
wear = np.maximum(wear, 0.75 * (1 - ss(0.4, 1.6, d)))
# target stands: approach patch on the firing-line side + trampled ring
for key in ('target_sandbag', 'paper_frame_060', 'paper_frame_100', 'timber_backstop'):
    for (x, y, z) in pos.get(key, []):
        if not (X0 < x < X0 + 256 and Z0 < z < Z0 + 256):
            continue
        d = np.hypot((GX - x) / 1.4, (GZ - z - 1.3) / 1.0)
        wear = np.maximum(wear, 0.85 * (1 - ss(0.5, 1.4, d)))
        d2 = np.hypot(GX - x, GZ - z)
        wear = np.maximum(wear, 0.45 * (1 - ss(1.0, 2.4, d2)))
# yard (containers / generator / pallets) + gate path
for (cx, cz, rx, rz, k) in ((19.5, 11.0, 5.0, 3.5, 0.9), (-15.5, 18.0, 2.5, 4.5, 0.7), (-20.0, 24.0, 6.0, 3.0, 0.6)):
    d = np.hypot((GX - cx) / rx, (GZ - cz) / rz)
    wear = np.maximum(wear, k * (1 - ss(0.5, 1.1, d)))
wear *= 0.65 + 0.7 * noise(1.5, 21)
wear = np.clip(wear, 0, 1)

# ------------------------------------------------------------------ service-track tyre ruts (same polyline as the shader TRACK)
TRACK = [(21.0, 9.0), (25.5, 2.0), (27.0, -20.0), (28.5, -80.0), (30.5, -160.0), (33.0, -240.0)]
GAUGE = 0.82; TYRE = 0.16
ruts = np.zeros((N, N)); strip = np.zeros((N, N))
for a, b in zip(TRACK[:-1], TRACK[1:]):
    vx, vz = b[0] - a[0], b[1] - a[1]; L = np.hypot(vx, vz); nx, nz = -vz / L, vx / L
    for side in (-1, 1):
        ox, oz = nx * GAUGE * side, nz * GAUGE * side
        d, _ = seg_dist(a[0] + ox, a[1] + oz, b[0] + ox, b[1] + oz)
        wob = (noise(6.0, 31) - 0.5) * 0.25
        ruts = np.maximum(ruts, 1 - ss(TYRE * 0.5, TYRE * 1.6, np.abs(d + wob)))
    d, _ = seg_dist(a[0], a[1], b[0], b[1])
    strip = np.maximum(strip, 1 - ss(0.5, 1.6, d))
ruts *= 0.55 + 0.9 * noise(3.0, 33)
ruts = np.clip(ruts, 0, 1)

# ------------------------------------------------------------------ unmown long grass: fence lines, posts, berm feet, walls
longg = np.zeros((N, N))
for (x, y, z) in pos.get('modular_chainlink_fence', []):
    d = np.hypot(GX - x, GZ - z)
    longg = np.maximum(longg, 1 - ss(0.5, 1.6, d))
for key, r in (('marker_post', 0.9), ('modular_electricity_poles', 1.2), ('fence_sign', 0.8), ('barricade_wood', 0.9),
               ('sleeper_wall', 1.4), ('concrete_road_barrier_02', 1.0), ('container', 2.5), ('barrier_jersey', 1.0)):
    for (x, y, z) in pos.get(key, []):
        d = np.hypot(GX - x, GZ - z)
        longg = np.maximum(longg, 1 - ss(r * 0.5, r * 1.4, d))
# berm feet: from the berm splat-free footprints in terrain.glb (dist to footprint boundary)
try:
    import sys
    sys.path.insert(0, HERE)
    import glb
    for n, Pm, I, *_ in glb.read('/mnt/c/Users/confido_employee/BallisticRange/range/data/terrain.glb'):
        if not n.startswith('B_'):
            continue
        lo, hi = Pm.min(0), Pm.max(0)
        # footprint approximated by the AABB inset (the berms are long trapezoids)
        dx = np.maximum(np.maximum(lo[0] - GX, GX - hi[0]), 0); dz = np.maximum(np.maximum(lo[2] - GZ, GZ - hi[2]), 0)
        d = np.hypot(dx, dz)
        inside = (GX > lo[0]) & (GX < hi[0]) & (GZ > lo[2]) & (GZ < hi[2])
        longg = np.maximum(longg, np.where(inside, 0.0, 1 - ss(0.3, 1.8, d)))
except Exception as ex:
    print('berm feet skipped', ex)
longg *= ss(0.25, 0.75, noise(2.0, 41) + 0.25)
longg = np.clip(longg * (1 - wear) * (1 - ruts), 0, 1)

img = np.stack([wet, wear, np.maximum(ruts, strip * 0.25), longg], -1)
Image.fromarray((img * 255 + 0.5).astype(np.uint8), 'RGBA').save(OUT + '/T_Env2_NearMask.png')
prev = (np.stack([wet, wear, ruts], -1) * 255).astype(np.uint8)
Image.fromarray(prev[::-1], 'RGB').save(OUT + '/preview_wet_wear_ruts.png')
Image.fromarray((longg[::-1] * 255).astype(np.uint8), 'L').save(OUT + '/preview_long.png')
print('wet mean %.3f p99 %.2f | wear %.3f | ruts %.3f | long %.3f' % (wet.mean(), np.percentile(wet, 99), wear.mean(), ruts.mean(), longg.mean()))
