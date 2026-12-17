# W14 LAKE step 1 (WSL numpy): heightmaps, splat maps and the sand terrain slice for Campaign_Lake.
#   ~/ai-video/venv/bin/python -I prep_lake.py        -> data/  (near.r16, far.r16, splat_*.png, s2_*.png, env_near.png,
#                                                         canopy.png, alb_7.png, nrao_7.png, meta.json, preview_*.png)
# Heights are ONE continuous function H(x, y) of world metres (layout.py), sampled on both landscapes:
#   near 0.25 m (1017^2, x -30..224, y -127..127), far 1 m (1639^2, x -330..1308, y -620..1018, sunk FAR_DROP under the near).
import json, math, os, sys
import numpy as np
from scipy import ndimage
import cv2
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as Lo

OUT = os.path.join(HERE, "data")
os.makedirs(OUT, exist_ok=True)
RNG = np.random.default_rng(1411)


def softplus(v, k):
    return k * np.logaddexp(0.0, v / k)


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


# ------------------------------------------------------------------ value noise (deterministic, any point set)
_PERM = RNG.permutation(4096)


def _hash(ix, iy, seed):
    h = _PERM[(ix * 7919 + iy * 104729 + seed * 1543) % 4096]
    return _PERM[(h + iy * 31 + ix * 17 + seed) % 4096] / 4095.0


def vnoise(x, y, seed=0):
    ix = np.floor(x).astype(np.int64); iy = np.floor(y).astype(np.int64)
    fx = x - ix; fy = y - iy
    ux = fx * fx * (3 - 2 * fx); uy = fy * fy * (3 - 2 * fy)
    a = _hash(ix, iy, seed); b = _hash(ix + 1, iy, seed); c = _hash(ix, iy + 1, seed); d = _hash(ix + 1, iy + 1, seed)
    return (a + (b - a) * ux) * (1 - uy) + (c + (d - c) * ux) * uy


def fbm(x, y, seed=0, octaves=4):
    v = 0.0; amp = 0.5; tot = 0.0
    for o in range(octaves):
        v = v + amp * (vnoise(x * (2.0 ** o) + 13.7 * o, y * (2.0 ** o) - 7.1 * o, seed + o) * 2.0 - 1.0)
        tot += amp; amp *= 0.5
    return v / tot


# ------------------------------------------------------------------ geometry helpers (vectorised)
def seg_nearest(x, y, pts):
    """distance, arc length of the nearest point, signed side (+ = left of travel) to a polyline"""
    best = np.full(x.shape, 1e9); arc = np.zeros(x.shape); side = np.zeros(x.shape)
    acc = 0.0
    for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
        dx, dy = bx - ax, by - ay
        L2 = dx * dx + dy * dy; L = math.sqrt(L2)
        t = np.clip(((x - ax) * dx + (y - ay) * dy) / L2, 0.0, 1.0)
        px = x - ax - t * dx; py = y - ay - t * dy
        d = np.hypot(px, py)
        m = d < best
        best = np.where(m, d, best); arc = np.where(m, acc + t * L, arc)
        side = np.where(m, np.sign(dx * py - dy * px), side)
        acc += L
    return best, arc, side


def poly_mask_dist(x, y, poly):
    """exact distance to the polygon boundary and inside flag"""
    pts = list(poly) + [poly[0]]
    d, _, _ = seg_nearest(x, y, pts)
    inside = np.zeros(x.shape, bool)
    n = len(poly)
    for i in range(n):
        xi, yi = poly[i]; xj, yj = poly[i - 1]
        c = ((yi > y) != (yj > y)) & (x < (xj - xi) * (y - yi) / (yj - yi + 1e-12) + xi)
        inside ^= c
    return d, inside


def rect_w(x, y, r, feather):
    x0, x1, y0, y1 = r
    dx = np.maximum(np.maximum(x0 - x, x - x1), 0.0); dy = np.maximum(np.maximum(y0 - y, y - y1), 0.0)
    return 1.0 - smoothstep(0.0, feather, np.hypot(dx, dy)) if feather > 0 else ((dx == 0) & (dy == 0)).astype(float)


def chunked(fn, x, y, n=400000):
    out = None
    xf = x.ravel(); yf = y.ravel()
    res = []
    for i in range(0, xf.size, n):
        res.append(fn(xf[i:i + n], yf[i:i + n]))
    if isinstance(res[0], tuple):
        return tuple(np.concatenate([r[k] for r in res]).reshape(x.shape) for k in range(len(res[0])))
    return np.concatenate(res).reshape(x.shape)


# ------------------------------------------------------------------ signed distance to the waterline (+ = land)
FX0, FY0 = Lo.FAR["origin"]; FN = Lo.FAR["size"]
# coarse field (1 m, EDT) for the whole far landscape; exact polygon distance within 70 m of the lake
gx = FX0 + np.arange(FN, dtype=np.float64); gy = FY0 + np.arange(FN, dtype=np.float64)
lake_px = np.zeros((FN, FN), np.uint8)
cv2.fillPoly(lake_px, [np.array([[(x - FX0) * 16, (y - FY0) * 16] for x, y in Lo.LAKE], np.int32)], 1, shift=4)
SD_COARSE = (ndimage.distance_transform_edt(lake_px == 0) - ndimage.distance_transform_edt(lake_px == 1)).astype(np.float32)
LBX = (min(p[0] for p in Lo.LAKE) - 70, max(p[0] for p in Lo.LAKE) + 70, min(p[1] for p in Lo.LAKE) - 70, max(p[1] for p in Lo.LAKE) + 70)


def sd_at(x, y):
    fxp = np.clip(x - FX0, 0, FN - 1.001); fyp = np.clip(y - FY0, 0, FN - 1.001)
    sd = ndimage.map_coordinates(SD_COARSE, [fyp.ravel(), fxp.ravel()], order=1).reshape(x.shape).astype(np.float64)
    m = (x > LBX[0]) & (x < LBX[1]) & (y > LBX[2]) & (y < LBX[3])
    if m.any():
        d, ins = chunked(lambda a, b: poly_mask_dist(a, b, Lo.LAKE), x[m], y[m])
        sd[m] = np.where(ins, -d, d)
    return sd


# forest edge (east), extended so the half-planes are clean; + = into the forest
FE = [(440.0, -700.0)] + list(Lo.FOREST_EDGE) + [(760.0, 1200.0)]


def forest_s(x, y):
    d, _, side = seg_nearest(x, y, FE)
    return -side * d     # travel north-east: the forest (+x) is on the right = side -1


# ------------------------------------------------------------------ the height function
QUAYS = Lo.QUAY


def quay_dist(x, y):
    d = np.full(x.shape, 1e9)
    for q in QUAYS:
        d = np.minimum(d, seg_nearest(x, y, q)[0])
    return d


def base_height(x, y):
    """terrain before road flattening (metres)"""
    sd = sd_at(x, y)
    s = forest_s(x, y)
    n1 = fbm(x / 210.0, y / 210.0, 1)
    n2 = fbm(x / 47.0, y / 47.0, 2, 3)
    n3 = fbm(x / 9.0, y / 9.0, 3, 2)
    land = np.maximum(sd, 0.0)
    # ---- generic land: shore bank, slow valley rise, valley sides closing the view (east forest slope, west hill
    #      behind the hotel, north / south flanks), large-scale noise
    wx = x + 55.0 * fbm(x / 300.0 + 3.1, y / 300.0, 11, 3); wy = y + 55.0 * fbm(x / 300.0, y / 300.0 - 5.3, 12, 3)
    valley = 0.17 * (softplus(wx - 480.0, 70.0) - softplus(wx - 900.0, 90.0)) + 0.09 * softplus(wx - 900.0, 90.0) \
        + 0.09 * softplus(-60.0 - wx, 60.0) + 0.10 * softplus(wy - 220.0, 70.0) + 0.12 * softplus(-150.0 - wy, 70.0)
    gen = Lo.WATER_Z + 1.55 * smoothstep(0.0, 9.0, land) + 0.032 * (softplus(land - 9.0, 6.0) - softplus(land - 269.0, 60.0)) + valley \
        + (9.0 * n1 * smoothstep(150.0, 400.0, land) + 1.4 * n2) * smoothstep(25.0, 90.0, land)
    # ---- east (far shore): sand beach -> hay meadow -> forest-edge bank -> forest slope to the hills
    beach = Lo.WATER_Z + 1.7 * smoothstep(0.0, 16.0, land)
    sdb = np.clip(land - 16.0, 0.0, None); sneg = np.clip(-s, 0.0, None)
    t = sdb / (sdb + sneg + 1e-3)
    meadow = -2.8 + 11.1 * t ** 1.15 + 3.0 * smoothstep(-12.0, 0.0, s) + 0.5 * n2 * smoothstep(20.0, 40.0, land) * (1 - smoothstep(-15.0, 0.0, s))
    inner = 11.3 + 0.25 * np.clip(s, 0.0, 8.0) + 0.17 * np.clip(s - 8.0, 0.0, 300.0) + 0.09 * np.clip(s - 308.0, 0.0, None) \
        + (3.0 * n1 + 1.2 * n2) * smoothstep(10.0, 80.0, s)
    flank = (0.10 * softplus(wy - 220.0, 70.0) + 0.12 * softplus(-150.0 - wy, 70.0)) * (smoothstep(200.0, 260.0, y) + smoothstep(-120.0, -170.0, y))
    east = np.where(land < 16.0, beach, np.where(s <= 0.0, meadow, inner)) + flank
    w_east = smoothstep(250.0, 330.0, x) * (1.0 - smoothstep(230.0, 340.0, y)) * (1.0 - smoothstep(-120.0, -220.0, y))
    hgt = gen * (1 - w_east) + east * w_east
    # ---- the hotel park: plateau z 0 (x <= 13), lawn slope to the promenade (PROM_Z at x 92)
    park = np.where(x < 13.0, 0.0, Lo.PROM_Z * np.clip((x - 13.0) / 79.0, 0.0, 1.0))
    w_park = rect_w(x, y, (-46.0, 92.0, -64.0, 62.0), 16.0) * (land > 0)
    hgt = hgt * (1 - w_park) + park * w_park
    # ---- promenade / bastion / north quay strip: flat PROM_Z
    w_prom = np.maximum(rect_w(x, y, Lo.PROMENADE, 4.0), rect_w(x, y, Lo.BASTION, 0.0))
    dq = quay_dist(x, y)
    w_prom = np.maximum(w_prom, 1.0 - smoothstep(9.0, 14.0, dq))
    w_prom *= (land > 0)
    hgt = hgt * (1 - w_prom) + Lo.PROM_Z * w_prom
    # ---- lake bed
    din = np.clip(-sd, 0.0, None)
    depth_nat = 3.6 * (1.0 - np.exp(-din / 14.0)) + 0.12 * n3
    depth_q = (2.1 + 1.4 * smoothstep(0.0, 30.0, dq)) * (1.0 - smoothstep(25.0, 40.0, dq))
    bed = Lo.WATER_Z - np.maximum(depth_nat, depth_q) - 0.25 * n2 * smoothstep(5.0, 30.0, din)
    hgt = np.where(sd < 0.0, bed, hgt)
    return hgt, sd, s


# ------------------------------------------------------------------ roads: flat cross-section, smooth long profile
ROADS = [(Lo.SOUTH_DRIVE, Lo.ROAD_HW, 2.5), (Lo.SHORE_ROAD, Lo.ROAD_HW, 2.5), (Lo.LAYBY, Lo.LAYBY_HW, 1.5),
         (Lo.NORTH_PATH, Lo.NORTH_PATH_HW, 1.2), (Lo.FARM_TRACK, Lo.FARM_TRACK_HW, 1.5)]


def road_profile(pts, sigma=7.0):
    seg = [math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(pts[:-1], pts[1:])]
    total = sum(seg)
    s = np.arange(0.0, total + 1.0, 1.0)
    xs = np.interp(s, np.concatenate([[0], np.cumsum(seg)]), [p[0] for p in pts])
    ys = np.interp(s, np.concatenate([[0], np.cumsum(seg)]), [p[1] for p in pts])
    z, _, _ = base_height(xs, ys)
    z = np.maximum(z, Lo.PROM_Z)       # never below the promenade (the road meets the water at a wall / bank)
    z = ndimage.gaussian_filter1d(z, sigma, mode="nearest")
    return s, z


PROFILES = [(pts, hw, fe, road_profile(pts)) for pts, hw, fe in ROADS]


def height_roads(x, y):
    hgt, sd, s = base_height(x, y)
    for pts, hw, fe, (ps, pz) in PROFILES:
        d, arc, _ = seg_nearest(x, y, pts)
        zc = np.interp(arc, ps, pz)
        w = (1.0 - smoothstep(hw, hw + fe, d)) * (sd > 1.0)
        hgt = hgt * (1 - w) + zc * w
    return hgt, sd, s


# flat building pads (z = the road-flattened ground at the pad centre unless given) + the boathouse apron
PAD_Z = [(p_, float(height_roads(np.array([p_[0]]), np.array([p_[1]]))[0][0]) if p_[5] is None else p_[5]) for p_ in Lo.PADS]


def height(x, y):
    hgt, sd, s = height_roads(x, y)
    w = rect_w(x, y, Lo.BOATHOUSE_APRON, 3.0) * smoothstep(0.0, 0.6, sd)
    hgt = hgt * (1 - w) + Lo.BOATHOUSE_FLOOR_Z * w
    for (cx, cy, sx, sy, yaw, _z, fe), z in PAD_Z:
        c_, s_ = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        lx = (x - cx) * c_ + (y - cy) * s_; ly = -(x - cx) * s_ + (y - cy) * c_
        w = rect_w(lx, ly, (-sx / 2, sx / 2, -sy / 2, sy / 2), fe) * smoothstep(0.0, 0.6, sd)
        hgt = hgt * (1 - w) + z * w
    return hgt, sd, s


# ------------------------------------------------------------------ sample both landscapes
def grid(origin, quad, size):
    xs = origin[0] + quad * np.arange(size); ys = origin[1] + quad * np.arange(size)
    return np.meshgrid(xs, ys)          # [iy, ix]


print("far grid ...", flush=True)
FXg, FYg = grid(Lo.FAR["origin"], 1.0, FN)
HF, SDF, SF_ = chunked(height, FXg, FYg)
wsm = smoothstep(170.0, 260.0, SDF) * (1.0 - rect_w(FXg, FYg, (-40.0, 600.0, -160.0, 280.0), 40.0))
HF = HF * (1 - wsm) + ndimage.gaussian_filter(HF, 5.0) * wsm
NX0, NY0 = Lo.NEAR["origin"]; NN = Lo.NEAR["size"]; NQ = Lo.NEAR["quad"]
print("near grid ...", flush=True)
NXg, NYg = grid(Lo.NEAR["origin"], NQ, NN)
HN, SDN, SN_ = chunked(height, NXg, NYg)
# near border: blend to the far landscape's bilinear surface over the outer 2 m (no cracks between the landscapes)
far_bil = ndimage.map_coordinates(HF, [(NYg - FY0).ravel(), (NXg - FX0).ravel()], order=1).reshape(NXg.shape)
edge = np.minimum(np.minimum(NXg - NX0, NX0 + (NN - 1) * NQ - NXg), np.minimum(NYg - NY0, NY0 + (NN - 1) * NQ - NYg))
wb = 1.0 - smoothstep(0.0, 2.0, edge)
HN = HN * (1 - wb) + far_bil * wb
# far: sink everything strictly inside the near rect (the near landscape renders there)
inn = (FXg > NX0 + 0.5) & (FXg < NX0 + (NN - 1) * NQ - 0.5) & (FYg > NY0 + 0.5) & (FYg < NY0 + (NN - 1) * NQ - 0.5)
HF_out = np.where(inn, HF - Lo.FAR_DROP, HF)


def quant(h, zscale_cm):
    v = np.round(h * 100.0 / zscale_cm * 128.0 + 32768.0)
    assert v.min() >= 0 and v.max() <= 65535, (h.min(), h.max())
    return v.astype("<u2")


qn = quant(HN, Lo.NEAR["zscale_cm"]); qf = quant(HF_out, Lo.FAR["zscale_cm"])
qn.tofile(os.path.join(OUT, "near.r16")); qf.tofile(os.path.join(OUT, "far.r16"))
print("heights near %.2f..%.2f far %.2f..%.2f" % (HN.min(), HN.max(), HF.min(), HF.max()))
for name, (px, py) in (("post", (0, 0)), ("stage", Lo.STAGE), ("photographer", Lo.PHOTOGRAPHER), ("groundskeeper", Lo.GROUNDSKEEPER),
                       ("rifleman", Lo.RIFLEMAN), ("hunters_stand", Lo.HUNTERS_STAND), ("boathouse_door", Lo.BOATHOUSE_SHORE_DOOR),
                       ("team_car", Lo.TEAM_CAR[:2]), ("kiosk", Lo.KIOSK[:2]), ("villa", Lo.VILLA[:2]), ("suv1", Lo.SUVS[0]),
                       ("coach2", Lo.COACHES[1][:2]), ("x650", (650, 150)), ("x900", (900, 150)), ("x1250", (1250, 150))):
    h, sd, s = height(np.array([float(px)]), np.array([float(py)]))
    print("  z %-14s (%7.1f, %7.1f) = %6.2f  sd %6.1f  s %6.1f" % (name, px, py, h[0], sd[0], s[0]))


# ------------------------------------------------------------------ splat channels (any point set)
def splats(x, y):
    hgt, sd, s = height(x, y)
    land = sd > 0.0
    n = fbm(x / 6.0, y / 6.0, 7, 3); nb = fbm(x / 23.0, y / 23.0, 8, 3)
    meadow = np.zeros(x.shape); dirt = np.zeros(x.shape); grav = np.zeros(x.shape); forest = np.zeros(x.shape)
    road = np.zeros(x.shape); sand = np.zeros(x.shape); damp = np.zeros(x.shape); mudp = np.zeros(x.shape)
    # land cover: lawn in the hotel park, forest floor in the woods, hay meadow everywhere else on land
    lawn = rect_w(x, y, (-46.0, 92.0, -64.0, 62.0), 0.0)
    fe = smoothstep(-2.0, 4.0, s + 2.5 * n) * smoothstep(250.0, 300.0, x)
    north_w = smoothstep(0.0, 14.0, y - (112.0 + 0.32 * np.clip(x - 200.0, 0.0, None)) + 6 * nb) * (x > 120)
    nw_park = smoothstep(0.0, 10.0, y - 64.0) * (x <= 120) * np.maximum(smoothstep(0.05, 0.3, nb), smoothstep(0.0, 25.0, y - 100.0))
    south_w = smoothstep(0.0, 8.0, -(y + 142.0) + 4 * nb)
    west_w = smoothstep(0.0, 14.0, -(x + 56.0) + 6 * nb)
    far_w = smoothstep(0.0, 30.0, np.hypot(x - 222.0, (y + 30.0) / 1.12) - 620.0)
    forest = np.clip(np.maximum.reduce([fe, north_w, nw_park, south_w, west_w, far_w]), 0, 1) * land * (1 - lawn)
    meadow = np.clip(land * (1 - lawn) * (1 - forest) * smoothstep(2.0, 6.0, sd + 2 * n), 0, 1)
    # natural shore band: muddy, damp (reed belts); lake bed silt
    nat = (sd > -1.0) & (sd < 3.0)
    dirt = np.where(nat, np.maximum(dirt, (1 - smoothstep(1.0, 3.0, sd)) * 0.75), dirt)
    damp = np.where(nat, np.maximum(damp, (1 - smoothstep(0.0, 2.5, sd)) * 0.45), damp)
    dirt = np.where(sd <= -1.0, 1.0, dirt); damp = np.where(sd <= -1.0, 0.55, damp)
    # beach (sand): polygon + feathered edge
    bd, bin_ = poly_mask_dist(x, y, Lo.BEACH)
    bw = np.where(bin_, 1.0, 1.0 - smoothstep(0.0, 2.5 + 1.5 * n, bd)) * (sd > -6.0)
    sand = np.maximum(sand, bw); dirt = np.maximum(dirt, bw)
    damp = np.where(bw > 0.5, np.where(sd < 1.2, 0.35, 0.0), damp)
    # gravel: promenade, bastion, hotel terrace + forecourt, park paths, fountain ring, north path
    g = np.maximum(rect_w(x, y, Lo.PROMENADE, 0.0), rect_w(x, y, Lo.BASTION, 0.0))
    g = np.maximum(g, (quay_dist(x, y) < 10.0) * 1.0)
    g = np.maximum(g, rect_w(x, y, Lo.HOTEL_TERRACE, 0.0))
    g = np.maximum(g, rect_w(x, y, (-46.0, -22.0, -20.0, 40.0), 0.0))                 # forecourt (land side)
    for pts, hw in Lo.PARK_PATHS:
        d = seg_nearest(x, y, pts)[0]
        g = np.maximum(g, 1.0 - smoothstep(hw - 0.08, hw + 0.08, d))
    fd = np.hypot(x - Lo.FOUNTAIN[0], y - Lo.FOUNTAIN[1])
    g = np.maximum(g, (1.0 - smoothstep(9.8, 10.0, fd)))                               # paved ring around the basin
    d = seg_nearest(x, y, Lo.NORTH_PATH)[0]
    g = np.maximum(g, 1.0 - smoothstep(Lo.NORTH_PATH_HW - 0.2, Lo.NORTH_PATH_HW + 0.3 + 0.3 * n, d))
    g *= land
    grav = np.maximum(grav, g)
    # roads (asphalt = gravel x road selector)
    rd = np.zeros(x.shape)
    for pts, hw in ((Lo.SOUTH_DRIVE, Lo.ROAD_HW), (Lo.SHORE_ROAD, Lo.ROAD_HW), (Lo.LAYBY, Lo.LAYBY_HW)):
        d = seg_nearest(x, y, pts)[0]
        rd = np.maximum(rd, 1.0 - smoothstep(hw - 0.1, hw + 0.1, d))
    rd = np.maximum(rd, rect_w(x, y, Lo.CAR_PARK, 0.0))
    grav = np.maximum(grav, rd); road = np.maximum(road, rd)
    # dirt: farm track verge, tool shed apron, campsite wear, kiosk back
    dt = seg_nearest(x, y, Lo.FARM_TRACK)[0]
    dirt = np.maximum(dirt, (1.0 - smoothstep(0.4, Lo.FARM_TRACK_HW + 0.6, dt)) * 0.55)
    for (cx, cy), r, a in ((Lo.TOOL_SHED[:2], 4.0, 0.8), (Lo.CAMPSITE, 22.0, 0.35), ((Lo.KIOSK[0] + 2, Lo.KIOSK[1] + 5), 4.0, 0.5)):
        dirt = np.maximum(dirt, (1.0 - smoothstep(r * 0.5, r, np.hypot(x - cx, y - cy) + 2 * n)) * a)
    # mud patches on the lake bed near the reed shores (dark silt)
    mudp = np.where(sd < -1.0, 0.0, mudp)
    forest *= (1 - grav); meadow *= (1 - grav)
    S = np.stack([meadow, dirt, grav, forest], -1)
    S2 = np.stack([road, sand, damp, mudp], -1)
    return np.clip(S, 0, 1), np.clip(S2, 0, 1), hgt, sd


def raster(frame, px_x, px_y):
    """pixel centres of a splat frame; row 0 = max world X (texture v = godot z = -X), column 0 = min world Y"""
    x0, y0, sx, sy = frame
    cols = y0 + (np.arange(px_x) + 0.5) * sy / px_x
    rows = x0 + sx - (np.arange(px_y) + 0.5) * sx / px_y
    Y, X = np.meshgrid(cols, rows)
    return X, Y


def save_rgba(arr, path):
    Image.fromarray((np.clip(arr, 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA").save(path)


for name, frame, res in (("near", Lo.SPLAT_NEAR, 2048), ("mid", Lo.SPLAT_MID, 2048), ("far", Lo.SPLAT_FAR, 512)):
    print("splat", name, flush=True)
    X, Y = raster(frame, res, res)
    outs = []
    for i in range(0, res, 128):
        outs.append(splats(X[i:i + 128], Y[i:i + 128]))
    S = np.concatenate([o[0] for o in outs]); S2 = np.concatenate([o[1] for o in outs]); hgt = np.concatenate([o[2] for o in outs])
    save_rgba(S, os.path.join(OUT, "splat_%s.png" % name))
    save_rgba(S2, os.path.join(OUT, "s2_%s.png" % name))
    # preview (rgb = meadow / gravel / forest, sand yellow, water blue)
    pv = np.zeros(S.shape[:2] + (3,))
    pv[..., 1] = 0.35 + 0.3 * S[..., 0]; pv[..., 0] = 0.25 + 0.5 * S[..., 2]; pv[..., 2] = 0.2 + 0.5 * S[..., 2]
    pv = pv * (1 - S[..., 3:4]) + np.array([0.1, 0.25, 0.08]) * S[..., 3:4]
    pv = pv * (1 - S2[..., 1:2]) + np.array([0.9, 0.8, 0.5]) * S2[..., 1:2]
    pv = pv * (1 - S2[..., 0:1]) + np.array([0.15, 0.15, 0.15]) * S2[..., 0:1]
    pv = np.where((hgt < Lo.WATER_Z)[..., None], np.array([0.1, 0.25, 0.5]), pv)
    Image.fromarray((pv * 255).astype(np.uint8)).resize((1024, 1024)).save(os.path.join(OUT, "preview_%s.png" % name))

# env near (R wet, G wear, B ruts, A long grass): long grass along the park margins, a little wear at the bastion steps
X, Y = raster(Lo.SPLAT_NEAR, 1024, 1024)
env = np.zeros(X.shape + (4,))
park_edge = rect_w(X, Y, (2.0, 92.0, -46.0, 58.0), 0.0) * (1 - rect_w(X, Y, (2.0, 92.0, -42.0, 54.0), 1.5))
env[..., 3] = park_edge * 0.7
save_rgba(env, os.path.join(OUT, "env_near.png"))
Image.fromarray(np.zeros((64, 64), np.uint8), "L").save(os.path.join(OUT, "canopy.png"))

# ------------------------------------------------------------------ sand terrain slice (slot 7 of the Lake texture arrays)
SAND = "/mnt/c/Users/confido_employee/ue_assets_w14/lake/ph/coast_sand_01/coast_sand_01_%s_2k.jpg"
diff = np.asarray(Image.open(SAND % "diff").convert("RGB")).astype(np.float32) / 255.0
disp = np.asarray(Image.open(SAND % "disp").convert("L")).astype(np.float32) / 255.0
nor = np.asarray(Image.open(SAND % "nor_gl").convert("RGB")).astype(np.float32) / 255.0
rough = np.asarray(Image.open(SAND % "rough").convert("L")).astype(np.float32) / 255.0
ao = np.asarray(Image.open(SAND % "ao").convert("L")).astype(np.float32) / 255.0
# lake-lido sand: lighter, warmer than the coast scan; keep the range's slice brightness conventions (alb mean ~0.5)
lum = diff.mean()
diff = np.clip(diff * (0.56 / max(lum, 1e-3)) * np.array([1.06, 1.0, 0.86]), 0, 1)
disp = (disp - disp.min()) / max(disp.max() - disp.min(), 1e-3)
alb = np.dstack([diff, disp])
nrao = np.dstack([nor[..., 0], nor[..., 1], np.clip(rough * 1.0, 0, 1), ao])
Image.fromarray((alb * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(OUT, "alb_7.png"))
Image.fromarray((nrao * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(OUT, "nrao_7.png"))

# ------------------------------------------------------------------ meta (frames for the UE scripts and the shader constants)
nq = Lo.NEAR["quad"] * 100.0; fq = Lo.FAR["quad"] * 100.0
fo = (Lo.FAR["origin"][0] * 100.0, Lo.FAR["origin"][1] * 100.0)
fc = (Lo.FAR_CENTER[0] * 100.0, Lo.FAR_CENTER[1] * 100.0)
fox = math.floor((fc[0] - fo[0]) / fq) - Lo.MASK_FAR[0] // 2
foy = math.floor((fc[1] - fo[1]) / fq) - Lo.MASK_FAR[1] // 2
meta = {
    "near": {"file": "near.r16", "size": NN, "sections": Lo.NEAR["sections"], "quads": Lo.NEAR["quads"],
             "location_cm": [NX0 * 100.0, NY0 * 100.0, 0.0], "scale": [nq, nq, Lo.NEAR["zscale_cm"]]},
    "far": {"file": "far.r16", "size": FN, "sections": Lo.FAR["sections"], "quads": Lo.FAR["quads"],
            "location_cm": [fo[0], fo[1], 0.0], "scale": [fq, fq, Lo.FAR["zscale_cm"]]},
    "mask": {"near": [NX0 * 100.0, NY0 * 100.0, nq, Lo.MASK_NEAR[0], Lo.MASK_NEAR[1]],
             "far": [fo[0] + fox * fq, fo[1] + foy * fq, fq, Lo.MASK_FAR[0], Lo.MASK_FAR[1]]},
    "splat": {"near": Lo.SPLAT_NEAR, "mid": Lo.SPLAT_MID, "far": Lo.SPLAT_FAR},
    "heights_m": [float(min(HN.min(), HF.min())), float(max(HN.max(), HF.max()))],
}
json.dump(meta, open(os.path.join(OUT, "meta.json"), "w"), indent=1)
# a height lookup for the placement scripts (far 1 m, unsunk) + near 0.25 m
np.save(os.path.join(OUT, "hf.npy"), HF.astype(np.float32)); np.save(os.path.join(OUT, "hn.npy"), HN.astype(np.float32))
# preview of the heights
gyy, gxx = np.gradient(HF)
shade = np.clip(0.55 + 2.2 * (-gxx * 0.6 - gyy * 0.4) / np.sqrt(1 + gxx ** 2 + gyy ** 2), 0, 1)
pv = np.clip((HF - (-9)) / 130.0, 0, 1) * 0.5 + shade * 0.5
pvi = (np.dstack([pv, pv, pv]) * 255).astype(np.uint8)
pvi[HF < Lo.WATER_Z] = (40, 80, 160)
Image.fromarray(pvi[::-1]).resize((1024, 1024)).save(os.path.join(OUT, "preview_heights.png"))
print("PREP_DONE", json.dumps(meta["mask"]))
