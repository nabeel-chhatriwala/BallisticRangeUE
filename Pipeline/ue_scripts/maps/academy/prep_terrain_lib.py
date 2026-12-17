# W14 ACADEMY terrain design library (numpy): noise, heights, berms, masks, splat painting. Used by prep_terrain.py / prep_veg.py.
# (was: W14 ACADEMY step 1 (numpy, WSL): heightfields, landscape hole mask, splat maps, canopy mask and the ground-z sampler.
#   ~/ai-video/venv/bin/python -I prep_terrain.py
# Writes data/: near.r16 (1017^2, 0.25 m, Range_Main's near frame), far.r16 + far_holes.r8 (1135^2, 2 m), splat_{near,mid,far}.png,
# splat2_{near,mid}.png, canopy.png, meta.json, heights.npz (quantised grids for the exact ground sampler), preview_*.png
import json, math, os, sys
import numpy as np
from PIL import Image
from scipy.interpolate import PchipInterpolator
from scipy.ndimage import gaussian_filter, distance_transform_edt

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as LY

OUT = HERE + "/data"
os.makedirs(OUT, exist_ok=True)
RNG = np.random.default_rng(1214)

# ------------------------------------------------------------------------------------------------ noise
_perm = RNG.permutation(4096)


def _hash2(ix, iy, seed):
    h = (ix.astype(np.int64) * 374761393 + iy.astype(np.int64) * 668265263 + seed * 2147483647) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF).astype(np.float64) / 65535.0


def vnoise(x, y, seed=0):
    ix = np.floor(x); iy = np.floor(y)
    fx = x - ix; fy = y - iy
    ux = fx * fx * (3 - 2 * fx); uy = fy * fy * (3 - 2 * fy)
    a = _hash2(ix, iy, seed); b = _hash2(ix + 1, iy, seed); c = _hash2(ix, iy + 1, seed); d = _hash2(ix + 1, iy + 1, seed)
    return (a * (1 - ux) + b * ux) * (1 - uy) + (c * (1 - ux) + d * ux) * uy


def fbm(x, y, oct=4, seed=0):
    s = 0.0; a = 0.5; f = 1.0; n = 0.0
    for o in range(oct):
        s = s + a * vnoise(x * f, y * f, seed + o * 17)
        n += a; a *= 0.5; f *= 2.03
    return s / n


def smooth01(t):
    t = np.clip(t, 0.0, 1.0)
    return t * t * (3 - 2 * t)


def rect_sd(x, y, x0, y0, x1, y1):
    """signed distance to an axis-aligned rect (negative inside)"""
    cx = (x0 + x1) * 0.5; cy = (y0 + y1) * 0.5; hx = (x1 - x0) * 0.5; hy = (y1 - y0) * 0.5
    qx = np.abs(x - cx) - hx; qy = np.abs(y - cy) - hy
    out = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0))
    ins = np.minimum(np.maximum(qx, qy), 0)
    return out + ins


def seg_dist(x, y, a, b):
    ax, ay = a; bx, by = b
    dx = bx - ax; dy = by - ay
    L2 = dx * dx + dy * dy
    t = np.clip(((x - ax) * dx + (y - ay) * dy) / max(L2, 1e-9), 0, 1)
    return np.hypot(x - (ax + t * dx), y - (ay + t * dy)), t


def poly_dist(x, y, pts):
    d = np.full(np.shape(x), 1e9)
    for a, b in zip(pts[:-1], pts[1:]):
        dd, _ = seg_dist(x, y, a, b)
        d = np.minimum(d, dd)
    return d


def in_poly(x, y, pts):
    """even-odd point in polygon (vectorised)"""
    ins = np.zeros(np.shape(x), bool)
    n = len(pts)
    for i in range(n):
        x0, y0 = pts[i]; x1, y1 = pts[(i + 1) % n]
        c = ((y0 > y) != (y1 > y)) & (x < (x1 - x0) * (y - y0) / ((y1 - y0) if y1 != y0 else 1e-9) + x0)
        ins ^= c
    return ins


# ------------------------------------------------------------------------------------------------ terrain design
PX = np.array([p[0] for p in LY.PROFILE]); PZ = np.array([p[1] for p in LY.PROFILE])
_prof = PchipInterpolator(PX, PZ, extrapolate=True)


def profile(x):
    return _prof(np.clip(x, PX[0], PX[-1]))


HILLS = [  # (cx, cy, radius, height)
    (520.0, -380.0, 300.0, 42.0), (300.0, -560.0, 260.0, 30.0), (820.0, -330.0, 320.0, 55.0), (1150.0, -420.0, 380.0, 60.0),
    (420.0, 470.0, 330.0, 40.0), (850.0, 520.0, 360.0, 62.0), (180.0, 420.0, 260.0, 26.0), (-200.0, 380.0, 300.0, 30.0),
    (-470.0, 120.0, 260.0, 26.0), (-520.0, -160.0, 220.0, 20.0), (-430.0, -560.0, 260.0, 24.0), (-150.0, -720.0, 300.0, 34.0),
    (200.0, -820.0, 320.0, 40.0), (600.0, -820.0, 340.0, 60.0), (-500.0, 650.0, 300.0, 32.0), (100.0, 760.0, 320.0, 44.0),
    (1500.0, 300.0, 400.0, 40.0), (1450.0, -300.0, 400.0, 45.0),
]


def field_mask(x, y):
    """1 inside the open rifle field corridor (x -40..1180), 0 outside, soft 40 m edge"""
    xx = np.maximum(x, 0.0)
    yl = -60.0 - 0.08 * xx; yr = 75.0 + 0.26 * xx
    d_out = np.maximum(yl - y, y - yr)                       # > 0 outside laterally
    d_out = np.maximum(d_out, np.maximum(-40.0 - x, x - 1180.0))
    return 1.0 - smooth01(d_out / 60.0)


def platform_w(x, y):
    w = np.zeros(np.shape(x)); z = np.zeros(np.shape(x))
    for (x0, y0, x1, y1, zz, fo) in LY.PLATFORMS:
        sd = rect_sd(x, y, x0, y0, x1, y1)
        wi = 1.0 - smooth01(sd / fo)
        z = np.where(wi > w, zz, z)
        w = np.maximum(w, wi)
    return w, z


def berm_profile(d, h, crest_half, slope):
    """height of a berm at lateral distance d from its centreline: flat crest +-crest_half, then 1:slope sides"""
    return np.clip(h - (np.abs(d) - crest_half) / slope, 0.0, h)


def ridge_berm(x, y, a, b, h, crest_half, slope, end_round=True):
    d, t = seg_dist(x, y, a, b)
    return berm_profile(d, h, crest_half, slope)


def berms(x, y):
    """all landscape berms (max-combined): pistol impact + side berms, rifle safety berm, KD100/200, car-park berm"""
    B = np.zeros(np.shape(x))
    P1x, P1y = LY.POSTS["P1"]
    bb = LY.BAY
    lx = x - P1x; ly = y - P1y
    # pistol impact berm: toe 28 -> crest 34 (6 m), crest to 36, back slope to 43; spans all bays (+ outer side berms)
    y_lo, y_hi = LY.SIDE_BERMS_Y[0] - 3.5, LY.SIDE_BERMS_Y[-1] + 3.5
    face = np.clip((lx - bb["impact_toe"]) / (bb["impact_crest"] - bb["impact_toe"]), 0, 1) * bb["impact_h"]
    back = np.clip((bb["impact_back"] - lx) / (bb["impact_back"] - bb["impact_top"]), 0, 1) * bb["impact_h"]
    imp = np.minimum(face, back)
    # rounded ends beyond the outer side berms
    dy_out = np.maximum(y_lo - ly, ly - y_hi)
    imp = np.minimum(imp, np.clip(bb["impact_h"] - np.maximum(dy_out, 0) * 1.0, 0, None))
    B = np.maximum(B, imp)
    # side berms (between bays and outside): 3.5 m, 1:1, crest 0.5 m, x -2..30 with sloped ends
    for sy in LY.SIDE_BERMS_Y:
        d = np.abs(ly - sy)
        sb = berm_profile(d, bb["side_h"], bb["side_crest"] * 0.5, 1.0)
        endc = np.clip((lx - bb["side_x0"]) / 2.5, 0, 1)            # front end ramps up over 2.5 m
        sb = np.minimum(sb, endc * bb["side_h"] + np.clip(lx - bb["side_x0"], 0, None))
        sb = np.where(lx < bb["side_x0"] - 4.0, 0.0, sb)
        sb = np.where(lx > bb["impact_top"], 0.0, sb)
        B = np.maximum(B, sb)
    # rifle left safety berm y -45, x 0..400 (4 m, crest 2 m, 1:1.25), rounded ends
    sbm = LY.SAFETY_BERM
    B = np.maximum(B, ridge_berm(x, y, (sbm["x0"], sbm["y"]), (sbm["x1"], sbm["y"]), sbm["h"], sbm["crest"] * 0.5, sbm["slope"]))
    # KD berms 100..800 (100 / 200 on the 0.25 m near landscape, 300..800 on the 2 m far one: the static-mesh berms of the
    # first build read as hedges through the scope; terrain berms take the landscape look + digs)
    kb = LY.KD_BERM
    for dkd in LY.KD_DIST:
        cx = dkd + kb["dx"]; cy = LY.KD_Y * (cx / dkd)
        dxl = np.abs(x - cx); dyl = np.abs(y - cy)
        hx = np.clip(kb["h"] - (dxl - kb["crest_dep"] * 0.5) / ((kb["base_dep"] - kb["crest_dep"]) * 0.5 / kb["h"]), 0, kb["h"])
        hy = np.clip(kb["h"] - (dyl - kb["crest_len"] * 0.5) / ((kb["base_len"] - kb["crest_len"]) * 0.5 / kb["h"]), 0, kb["h"])
        B = np.maximum(B, np.minimum(hx, hy))
    # car-park berm (P5 frame x 48..52): 1.8 m, crest x 49.4..50.6, ends taper 2 m (north toe at y -232)
    cb = LY.CARPARK_BERM
    cxm = (cb["crest0"] + cb["crest1"]) * 0.5
    d = np.abs(x - cxm)
    hb = berm_profile(d, cb["h"], (cb["crest1"] - cb["crest0"]) * 0.5, ((cb["x1"] - cb["x0"]) * 0.5 - (cb["crest1"] - cb["crest0"]) * 0.5) / cb["h"])
    endn = np.clip((cb["y_n"] - y) / 2.0, 0, 1); ends = np.clip((y - cb["y_s"]) / 2.0, 0, 1)
    B = np.maximum(B, hb * np.minimum(endn, ends))
    return B


def terrain(x, y):
    """final design height (m) at world x, y (arrays)"""
    fm = field_mask(x, y)
    # the ridge line wanders outside the field (inside it the UKD profile is exact)
    warp = (55.0 * np.sin(y / 230.0 + 0.7) + 70.0 * (fbm(y / 400.0, x / 900.0, 3, 41) - 0.5)) * (1.0 - fm)
    base = profile(x + warp)
    # hills away from the field
    hill = np.zeros(np.shape(x))
    for (cx, cy, r, h) in HILLS:
        d = np.hypot(x - cx, y - cy) / r
        hill = hill + h * np.clip(1 - d * d, 0, 1) ** 2
    # the valley sides rise away from the open field (both sides), never below the valley floor
    xx = np.maximum(x, 0.0)
    yl = -60.0 - 0.08 * xx; yr = 75.0 + 0.26 * xx
    d_side = np.maximum(np.maximum(yl - y, y - yr), 0.0)
    side = 26.0 * smooth01(d_side / 210.0) * smooth01((x + 120.0) / 260.0)
    n_big = fbm(x / 240.0, y / 240.0, 4, 3)                      # 0..1
    n_mid = fbm(x / 55.0, y / 55.0, 3, 7) - 0.5
    n_sm = fbm(x / 13.0, y / 13.0, 2, 11) - 0.5
    pw, pz = platform_w(x, y)
    outside = base + hill + side + n_big * 14.0 * smooth01(d_side / 90.0 + 0.25) + n_mid * 3.0 + n_sm * 0.5
    # inside the field: hummocks on the floor, gentle undulation on the UKD hillside (plates keep ~ the profile)
    und = smooth01((x - 330.0) / 120.0)
    inside = base + n_mid * (0.5 + 2.6 * und) + n_sm * (0.35 + 0.4 * und)
    h = outside * (1.0 - fm) + inside * fm
    h = h * (1.0 - pw) + pz * pw
    h = h + berms(x, y)
    return h



# ------------------------------------------------------------------------------------------------ splats
# channel semantics of M_BRTerrain_Landscape (terrain_custom_v2.hlsl): s = (meadow, dirt, gravel, forest litter),
# s2 = (road [asphalt/concrete, also needs gravel], mud, -, mud speckle). All zero = mown lawn.


def open_mask(x, y):
    """1 where there is NO forest: rifle field, platforms (campus/pistol), roads; soft noisy edge"""
    fm = field_mask(x, y)
    pw, _ = platform_w(x, y)
    o = np.maximum(fm, pw)
    for r in LY.ROADS:
        d = poly_dist(x, y, r["pts"])
        o = np.maximum(o, 1.0 - smooth01((d - r["w"] * 0.5 - 3.0) / 4.0))
    return o


def paint(x, y):
    """-> s (4 channels), s2 (4 channels) as float arrays in [0,1] at world x, y"""
    sh = np.shape(x)
    n1 = fbm(x / 9.0, y / 9.0, 3, 21); n2 = fbm(x / 35.0, y / 35.0, 3, 23); n3 = fbm(x / 3.0, y / 3.0, 2, 29)
    meadow = np.zeros(sh); dirt = np.zeros(sh); grav = np.zeros(sh); forest = np.zeros(sh)
    road = np.zeros(sh); mud = np.zeros(sh); speck = np.zeros(sh)
    op = open_mask(x, y)
    forest = smooth01((1.0 - op) * 1.6 - 0.2 + (n2 - 0.5) * 0.6)
    fm = field_mask(x, y)
    # rifle field: mown near the shed and along the KD lane, rough grass beyond, heather patches up the hill
    rough = smooth01((x - 40.0) / 60.0) * fm
    kd_strip = (1.0 - smooth01((np.abs(y - LY.KD_Y) - 7.0) / 3.0)) * (x > -5) * (x < 830)
    rough *= (1.0 - kd_strip * 0.85)
    meadow = np.maximum(meadow, rough * (0.75 + 0.5 * (n2 - 0.5)))
    heath = smooth01((x - 360.0) / 80.0) * fm * smooth01((n2 - 0.42) * 4.0)
    # moorland: rough tussock grass under the heather clumps (meadow), only a little needle-litter brown (forest layer)
    meadow = np.maximum(meadow, heath * (0.7 + 0.3 * n1))
    forest = np.maximum(forest, heath * 0.16 * n1)
    dirt = np.maximum(dirt, heath * smooth01((n1 - 0.66) * 5.0) * (0.25 + 0.35 * n3))   # sparse bare peat between heather clumps
    # firebreak terrace (mown)
    fb = in_poly(x, y, LY.FIREBREAK)
    meadow = np.where(fb, meadow * 0.15, meadow); forest = np.where(fb, forest * 0.2, forest)
    # campus surroundings outside the compound: rough grass margins
    pw, _ = platform_w(x, y)
    margin = smooth01((1.0 - pw) * 2.0) * (1.0 - fm) * op
    meadow = np.maximum(meadow, margin * 0.85)
    # roads
    for r in LY.ROADS:
        d = poly_dist(x, y, r["pts"])
        k = 1.0 - smooth01((d - r["w"] * 0.5 + 0.3) / 0.8)
        if r["surf"] == "asphalt":
            road = np.maximum(road, k); grav = np.maximum(grav, k)
            shoulder = (1.0 - smooth01((d - r["w"] * 0.5 - 0.9) / 0.8)) * (1.0 - k)
            grav = np.maximum(grav, shoulder * 0.9)
        else:
            grav = np.maximum(grav, k * (0.85 + 0.3 * (n1 - 0.5)))
            ruts = k * (1.0 - smooth01((np.abs(d - r["w"] * 0.22) - 0.25) / 0.3)) * 0.6
            dirt = np.maximum(dirt, ruts)
            mud = np.maximum(mud, ruts * smooth01((n2 - 0.55) * 4.0))
    # pad, car park, village pavements (asphalt), skid circle handled by a decal
    pad = rect_sd(x, y, LY.PAD["x0"], LY.PAD["y0"], LY.PAD["x1"], LY.PAD["y1"]) < 0
    cp = rect_sd(x, y, LY.CARPARK["x0"], LY.CARPARK["y0"], LY.CARPARK["x1"], LY.PAD["y0"]) < 0
    vil = rect_sd(x, y, LY.VILLAGE["x0"] - 6, LY.VILLAGE["street_y0"] - 3.5, LY.VILLAGE["x1"] + 6, LY.VILLAGE["street_y1"] + 3.5) < 0
    for m in (pad, cp, vil):
        road = np.where(m, 1.0, road); grav = np.where(m, 1.0, grav)
    # armoury apron / canopy, shed apron, tower base: concrete (road layer)
    for (x0, y0, x1, y1) in [(-3.0, -238.0, 2.5, -204.0), (LY.SHED["x0"] - 1.5, LY.SHED["y0"] - 1.0, LY.SHED["x1"] + 0.6, LY.SHED["y1"] + 1.0)]:
        m = rect_sd(x, y, x0, y0, x1, y1) < 0
        road = np.where(m, 1.0, road); grav = np.where(m, 1.0, grav)
    # pistol bays: rolled gravel floors x 1..28, ready areas x -12..-4 gravel, berm faces dirt
    P1x, P1y = LY.POSTS["P1"]
    lx = x - P1x; ly = y - P1y
    for by in LY.BAY_Y:
        floor = rect_sd(lx, ly, -12.5, by - 12.0, 28.5, by + 12.0) < 0
        grav = np.where(floor, np.maximum(grav, 0.92 + 0.08 * n1), grav)
        meadow = np.where(floor, 0.0, meadow); forest = np.where(floor, 0.0, forest)
    bh = berms(x, y)
    face = smooth01(bh / 0.8)
    pistol_zone = rect_sd(lx, ly, -20, -90, 50, 60) < 0
    impact_face = pistol_zone & (lx > 26) & (lx < 35.5)
    dirt = np.where(impact_face, np.maximum(dirt, face * (0.85 + 0.15 * n3)), dirt)
    mud = np.where(impact_face, np.maximum(mud, face * smooth01((n1 - 0.35) * 3.0) * 0.55), mud)   # darker wet face
    # berm tops / sides: rough grass, some dirt on the side-berm faces
    berm_side = pistol_zone & ~impact_face & (bh > 0.2)
    meadow = np.where(berm_side, np.maximum(meadow, 0.7), meadow)
    dirt = np.where(berm_side, np.maximum(dirt, smooth01((n1 - 0.55) * 4) * 0.6), dirt)
    grav = np.where(bh > 0.25, grav * 0.0, grav)
    # rifle safety berm: rough grass, dirt on the inner face
    sb = (np.abs(y - LY.SAFETY_BERM["y"]) < 7.0) & (x > -5) & (x < 410) & (bh > 0.2)
    meadow = np.where(sb, np.maximum(meadow, 0.8), meadow)
    # carpark berm: rough grass
    cbm = (x > 46) & (x < 54) & (y > -268) & (y < -230) & (bh > 0.1)
    meadow = np.where(cbm, np.maximum(meadow, 0.9), meadow); road = np.where(cbm, 0.0, road); grav = np.where(cbm, 0.0, grav)
    # worn dirt: firing-point aprons in front of the rifle shed, target footings, flag bases, around landmarks
    apron = (x > 0.4) & (x < 3.0) & (np.abs(y) < 16.5)
    dirt = np.where(apron, np.maximum(dirt, 0.55 + 0.4 * n3), dirt)
    for (px, py) in list(LY.UKD.values()) + list(LY.GLINT.values()) + list(LY.KD.values()):
        d = np.hypot(x - px, y - py)
        dirt = np.maximum(dirt, (1.0 - smooth01((d - 0.6) / 1.6)) * (0.7 + 0.3 * n3))
    for name, lm in LY.LANDMARKS.items():
        cx, cy = lm["c"]
        d = np.hypot(x - cx, y - cy)
        rr = {"stone_pen": 7.0, "bunker": 6.0, "car_hulk": 4.5, "radio_mast": 6.0}.get(name, 2.0)
        dirt = np.maximum(dirt, (1.0 - smooth01((d - rr) / 3.0)) * (0.45 + 0.5 * n1))
        if name in ("car_hulk",):
            mud = np.maximum(mud, (1.0 - smooth01((d - 2.5) / 2.0)) * 0.7)   # scorched ground
    # rock outcrops on the steep hill above the ridge line come from the material's slope rule (rock layer)
    s = np.stack([meadow, dirt, grav, forest], -1)
    s2 = np.stack([road, mud, np.zeros(sh), speck], -1)
    return np.clip(s, 0, 1), np.clip(s2, 0, 1)


def splat_grid(godot_x0, godot_z0, w_m, h_m, W, H):
    """pixel centres of a splat rect given in the Godot frame (x = UE Y, z = -UE X): returns world X, Y [row, col]"""
    gx = godot_x0 + (np.arange(W) + 0.5) * (w_m / W)
    gz = godot_z0 + (np.arange(H) + 0.5) * (h_m / H)
    GX, GZ = np.meshgrid(gx, gz, indexing="xy")
    return -GZ, GX
