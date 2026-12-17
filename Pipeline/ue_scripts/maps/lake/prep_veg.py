# W14 LAKE: vegetation placement (offline, numpy).  ~/ai-video/venv/bin/python -I prep_veg.py  -> out/veg.json
# Groups (one Actor per group in Lake_Veg; HISM components with camera-distance bands, like Range_Veg):
#   trees    forest + parkland + north woods (species bands: full-detail SM_Env2_* Nanite 0-250 m, SM_BR_*_LOD2 Nanite beyond)
#   edge     the rifleman's forest edge (within 45 m): full-detail trees + shrubs with NO distance band (25x scope at 534 m),
#            a 3 m gap kept along the post -> rifleman line (bearing +16.6) for trunks, shrubs and grass
#   limes    2 x 10 clipped limes along the park cross walks
#   shrubs   forest-edge mantle + understory
#   reeds    shoreline belts (W14 LAKE helper's SM_Lake_Reed_A/B/C), ground within -0.8 .. +0.25 m of the water level
#   grass    hand-placed meadow / margin grass around every threat spot and the hay-bale meadow (end cull 900 m)
#   flowers  park flower beds
# Rules: no tree inside bearings +8..+20 for x 110..500 (layout.in_sector), none on roads / paths / pads / buildings / lake.
import json, math, os, sys
import numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as Lo
import structs as St          # gz() + building footprints

OUT = os.path.join(HERE, "out")
rng = np.random.default_rng(1414)


def load_splat(name, frame):
    a = np.asarray(Image.open(os.path.join(HERE, "data", "%s.png" % name)).convert("RGBA")).astype(np.float32) / 255.0
    return a, frame


SM, FM = load_splat("splat_mid", Lo.SPLAT_MID)
SF, FF = load_splat("splat_far", Lo.SPLAT_FAR)
S2M, _ = load_splat("s2_mid", Lo.SPLAT_MID)


def samp(img_fr, x, y):
    a, (x0, y0, sx, sy) = img_fr
    n = a.shape[0]
    r = np.clip(((x0 + sx - x) / sx * n).astype(int), 0, n - 1)
    c = np.clip(((y - y0) / sy * n).astype(int), 0, n - 1)
    return a[r, c]


def splat(x, y):
    x = np.asarray(x, float); y = np.asarray(y, float)
    inmid = (x >= FM[0]) & (x < FM[0] + FM[2]) & (y >= FM[1]) & (y < FM[1] + FM[3])
    s = np.where(inmid[..., None], samp((SM, FM), x, y), samp((SF, FF), x, y))
    s2 = np.where(inmid[..., None], samp((S2M, FM), x, y), 0.0)
    return s, s2


def gzv(xs, ys):
    return np.array([St.gz(float(a), float(b)) for a, b in zip(xs, ys)])


def vnoise(x, y, scale, seed):
    # cheap smooth noise from a few sines (deterministic)
    r = np.random.default_rng(seed); k = r.uniform(0.6, 1.4, 6); ph = r.uniform(0, 6.28, 6)
    t = (np.sin(x / scale * k[0] + ph[0]) * np.cos(y / scale * k[1] + ph[1]) + np.sin((x + y) / scale * k[2] + ph[2]) * 0.6
         + np.cos((x - y) / scale * k[3] * 1.7 + ph[3]) * 0.4)
    return 0.5 + 0.25 * t


# ---------------------------------------------------------------------------------------------- exclusions
BUILD = [  # (cx, cy, half-x, half-y, pad m)
    (Lo.BOATHOUSE[0], Lo.BOATHOUSE[1], 12.0, 5.0, 6.0), (Lo.KIOSK[0], Lo.KIOSK[1], 6.0, 3.0, 6.0), (356.5, 52.5, 1.5, 9.5, 4.0),
    (Lo.TOOL_SHED[0], Lo.TOOL_SHED[1], 2.0, 1.5, 6.0), (Lo.VILLA[0], Lo.VILLA[1], 7.0, 7.0, 9.0), (Lo.HUNTERS_STAND[0], Lo.HUNTERS_STAND[1], 1.0, 1.0, 3.0),
    (Lo.CAMPSITE[0], Lo.CAMPSITE[1] - 6.0, 22.0, 18.0, 4.0), (-17.2, 0.0, 12.0, 40.0, 10.0),          # hotel
    (Lo.FOUNTAIN[0], Lo.FOUNTAIN[1], 7.0, 7.0, 3.0), (Lo.BOATHOUSE_APRON[0] / 2 + Lo.BOATHOUSE_APRON[1] / 2, 52.5, 20.0, 5.5, 2.0),
]


def blocked(x, y, extra=0.0):
    m = np.zeros(np.shape(x), bool)
    for cx, cy, hx, hy, p in BUILD:
        m |= (np.abs(x - cx) < hx + p + extra) & (np.abs(y - cy) < hy + p + extra)
    return m


def los_dist(x, y, tx, ty):
    """distance from (x, y) to the post -> target line, and the along-line distance"""
    d = math.hypot(tx, ty); ux, uy = tx / d, ty / d
    along = x * ux + y * uy
    perp = np.abs(-x * uy + y * ux)
    return perp, along


RX, RY = Lo.RIFLEMAN
RD = math.hypot(RX, RY)


def rifle_gap(x, y, half, back=40.0):
    """the rifleman's firing lane towards L0: trunks / shrubs keep 40 m clear; grass only a 1 m loophole for the last 5 m
    (a longer mown lane through the long grass would point at him in a 25x scope)"""
    perp, along = los_dist(x, y, RX, RY)
    return (perp < half) & (along > RD - back) & (along < RD + 1.0)


def sector_block(x, y):
    b = np.degrees(np.arctan2(y, x))
    return (b > Lo.SECTOR_BEARINGS[0] - 1.0) & (b < Lo.SECTOR_BEARINGS[1] + 1.0) & (x > Lo.SECTOR_X[0] - 5.0) & (x < Lo.SECTOR_X[1])


def jitter_grid(x0, x1, y0, y1, step, jit=0.45):
    xs = np.arange(x0, x1, step); ys = np.arange(y0, y1, step)
    X, Y = np.meshgrid(xs, ys)
    X = X + rng.uniform(-jit, jit, X.shape) * step; Y = Y + rng.uniform(-jit, jit, Y.shape) * step
    return X.ravel(), Y.ravel()


# ---------------------------------------------------------------------------------------------- trees
TREE_SP = ["broad_a", "broad_b", "fir_a", "fir_b", "pine_a", "pine_b"]
HT = {"broad_a": (13.0, 20.0), "broad_b": (9.0, 14.0), "fir_a": (17.0, 26.0), "fir_b": (16.0, 24.0), "pine_a": (16.0, 24.0), "pine_b": (15.0, 22.0)}
trees = {sp: [] for sp in TREE_SP}
edge_trees = {sp: [] for sp in TREE_SP}
FAR = (Lo.FAR["origin"][0] + 3, Lo.FAR["origin"][0] + (Lo.FAR["size"] - 1) - 3, Lo.FAR["origin"][1] + 3, Lo.FAR["origin"][1] + (Lo.FAR["size"] - 1) - 3)
for (x0, x1, y0, y1, step) in ((FAR[0], FAR[1], FAR[2], FAR[3], 7.5),):
    X, Y = jitter_grid(x0, x1, y0, y1, step)
    dist = np.hypot(X, Y)
    # sparser further out (beyond 750 m from the post: every second candidate)
    keep = (dist < 750) | (rng.random(X.shape) < 0.55)
    X, Y = X[keep], Y[keep]; dist = dist[keep]
    s, s2 = splat(X, Y)
    forest = s[:, 3]; grav = s[:, 2]; road = s2[:, 0]
    clump = vnoise(X, Y, 18.0, 3)
    p = np.clip(forest * 1.25 - 0.15, 0, 1) * np.clip(0.55 + 0.9 * (clump - 0.5), 0.15, 1.0)
    ok = (rng.random(X.shape) < p) & (grav < 0.25) & (road < 0.2) & ~blocked(X, Y) & ~sector_block(X, Y)
    X, Y = X[ok], Y[ok]
    Z = gzv(X, Y)
    ok2 = Z > Lo.WATER_Z + 0.4
    X, Y, Z = X[ok2], Y[ok2], Z[ok2]
    edge = np.hypot(X - RX, Y - RY) < 45.0
    gap = rifle_gap(X, Y, 1.9)
    for x, y, z, e, g in zip(X, Y, Z, edge, gap):
        if g:
            continue
        hi = z > 35.0
        r = rng.random()
        if hi:
            sp = "fir_a" if r < 0.3 else "fir_b" if r < 0.55 else "pine_a" if r < 0.75 else "pine_b" if r < 0.85 else "broad_a"
        else:
            sp = "broad_a" if r < 0.36 else "broad_b" if r < 0.66 else "fir_a" if r < 0.78 else "fir_b" if r < 0.88 else "pine_a" if r < 0.95 else "pine_b"
        h = rng.uniform(*HT[sp]) * (1.0 + 0.1 * (vnoise(np.array([x]), np.array([y]), 40.0, 9)[0] - 0.5))
        (edge_trees if e else trees)[sp].append([round(float(x), 2), round(float(y), 2), round(float(z) - 0.15, 2), round(float(rng.uniform(0, 360)), 1), round(float(h), 2)])
# park specimen trees (NW parkland + park flanks), outside the sector, off the paths
spec = [(18, 58), (34, 61), (52, 57), (70, 60), (86, 58), (14, -58), (30, -61), (48, -57), (66, -60), (84, -58), (-40, 62), (-44, -66),
        (100, 76), (112, 88), (128, 70), (95, 100), (60, 96), (30, 92), (140, 95)]
for x, y in spec:
    if sector_block(np.array([x]), np.array([y]))[0] or Lo.point_in_poly(x, y, Lo.LAKE):
        continue
    sp = "broad_b" if (x + y) % 3 else "broad_a"
    hh = rng.uniform(15, 19) if sp == "broad_a" else rng.uniform(10, 13)
    trees[sp].append([x, y, round(St.gz(x, y) - 0.15, 2), round(float(rng.uniform(0, 360)), 1), round(float(hh), 2)])
limes = [[float(x), float(y), round(St.gz(x, y) - 0.1, 2), round(float(rng.uniform(0, 360)), 1), 9.5] for x, y in Lo.LIME_ROWS]

# ---------------------------------------------------------------------------------------------- shrubs (mantle + understory)
shrubs = {"shrub_a": [], "shrub_b": [], "sapling": []}
edge_shrubs = {"shrub_a": [], "shrub_b": [], "sapling": []}
X, Y = jitter_grid(250, 1000, -400, 700, 4.0)
s, s2 = splat(X, Y)
forest = s[:, 3]
mantle = np.clip(1.0 - np.abs(forest - 0.45) / 0.35, 0, 1)
p = 0.55 * mantle + 0.06 * (forest > 0.8)
ok = (rng.random(X.shape) < p) & (s[:, 2] < 0.2) & (s2[:, 0] < 0.2) & ~blocked(X, Y, 1.0) & ~sector_block(X, Y) & ~rifle_gap(X, Y, 2.8)
X, Y = X[ok], Y[ok]; Z = gzv(X, Y)
for x, y, z in zip(X, Y, Z):
    if z < Lo.WATER_Z + 0.5:
        continue
    r = rng.random(); sp = "shrub_a" if r < 0.45 else "shrub_b" if r < 0.85 else "sapling"
    e = math.hypot(x - RX, y - RY) < 45.0
    (edge_shrubs if e else shrubs)[sp].append([round(float(x), 2), round(float(y), 2), round(float(z) - 0.05, 2), round(float(rng.uniform(0, 360)), 1),
                                               round(float(rng.uniform(1.2, 2.6) if sp != "sapling" else rng.uniform(3.0, 5.5)), 2)])

# ---------------------------------------------------------------------------------------------- reeds
reeds = {"SM_Lake_Reed_A": [], "SM_Lake_Reed_B": [], "SM_Lake_Reed_C": []}
X, Y = jitter_grid(Lo.LAKE_BOX[0] - 4, Lo.LAKE_BOX[1] + 4, Lo.LAKE_BOX[2] - 4, Lo.LAKE_BOX[3] + 12, 0.75, 0.5)
Z = gzv(X, Y)
band = (Z > Lo.WATER_Z - 0.95) & (Z < Lo.WATER_Z + 0.3)
X, Y, Z = X[band], Y[band], Z[band]
qd = np.array([Lo.polyline_dist(float(a), float(b), q) for a, b in zip(X, Y) for q in [Lo.QUAY[0]]])
qd2 = np.array([Lo.polyline_dist(float(a), float(b), Lo.QUAY[1]) for a, b in zip(X, Y)])
beach = np.array([Lo.point_in_poly(float(a), float(b), Lo.BEACH) for a, b in zip(X, Y)])
bd = np.array([Lo.polyline_dist(float(a), float(b), Lo.BEACH + [Lo.BEACH[0]]) for a, b in zip(X, Y)])
(prx, pry), (phx, phy), pw = Lo.PIER
pier = (X > phx - 6) & (X < prx + 6) & (np.abs(Y - pry) < 7)
bh = (np.abs(X - Lo.BOATHOUSE[0]) < 16) & (Y > Lo.BOATHOUSE[1] - 10) & (Y < Lo.BOATHOUSE[1] + 9)
launch = np.hypot(X - Lo.POLICE_LAUNCH[0], Y - Lo.POLICE_LAUNCH[1]) < 10
clump = vnoise(X, Y, 7.0, 21)
belt = vnoise(X, Y, 35.0, 22)
p = np.clip((clump - 0.22) * 2.6, 0, 1) * np.clip((belt - 0.15) * 3.0, 0, 1)
ok = (rng.random(X.shape) < p) & (qd > 4.0) & (qd2 > 4.0) & ~beach & (bd > 4.0) & ~pier & ~bh & ~launch
X, Y, Z = X[ok], Y[ok], Z[ok]
for x, y, z in zip(X, Y, Z):
    deep = z < Lo.WATER_Z - 0.3
    r = rng.random()
    m = ("SM_Lake_Reed_A" if r < 0.6 else "SM_Lake_Reed_C") if deep else ("SM_Lake_Reed_A" if r < 0.4 else "SM_Lake_Reed_B" if r < 0.75 else "SM_Lake_Reed_C")
    reeds[m].append([round(float(x), 2), round(float(y), 2), round(float(z), 2), round(float(rng.uniform(0, 360)), 1), round(float(rng.uniform(0.8, 1.25)), 2)])

# ---------------------------------------------------------------------------------------------- hand-placed grass (scope)
# VEG2 grass clumps (Nanite duplicates in /Game/BRMaps/Lake/Veg, build_lake_veg.py), end cull 900 m: the landscape grass ends at
# ~55 m, the far-shore threats are read at 350-540 m through a 25x scope.
#   pass 1 uncut long grass (0.42 m grid): the forest-edge margin band, 22 m around the rifleman, around the shed / stand
#   pass 2 mown meadow (0.75 m grid): short clumps across the meadow, denser within 25 m of the groundskeeper
V2G = "/Game/Range/Content/Veg2/Grass/%s/StaticMeshes/%s"
G = {k: V2G % (k, k) for k in ("grass_meadow_a", "grass_meadow_b", "grass_tuft_weed", "grass_lawn_b")}
grass = {g: [] for g in G.values()}


def keep_clear(X, Y, ok):
    for bx, by in Lo.HAY_BALES:
        ok &= np.hypot(X - bx, Y - by) > 1.1
    return ok & ~blocked(X, Y, -2.0) & ~rifle_gap(X, Y, 0.5, 5.0)


def put(X, Y, pick, srng):
    Z = gzv(X, Y)
    for x, y, z in zip(X, Y, Z):
        if z < Lo.WATER_Z + 0.3:
            continue
        grass[G[pick(rng.random())]].append([round(float(x), 2), round(float(y), 2), round(float(z) - 0.03, 2),
                                              round(float(rng.uniform(0, 360)), 1), round(float(rng.uniform(*srng)), 2)])


X, Y = jitter_grid(338, 585, 15, 235, 0.42, 0.5)
s, s2 = splat(X, Y)
forest = s[:, 3]; grav = s[:, 2]; sand = s2[:, 1]; road = s2[:, 0]
near_f = np.zeros(X.shape)       # forest within 3-9 m (the uncut margin outside the edge), 1 = 3 m, 0.5 = 9 m
for rad, wgt in ((3.0, 1.0), (6.0, 0.8), (9.0, 0.5)):
    for k in range(8):
        a_ = k * math.pi / 4
        near_f = np.maximum(near_f, (splat(X + rad * math.cos(a_), Y + rad * math.sin(a_))[0][:, 3] > 0.5) * wgt)
margin = np.maximum(np.clip(1.0 - np.abs(forest - 0.3) / 0.25, 0, 1), near_f * (forest < 0.5))
d_r = np.hypot(X - RX, Y - RY)
d_s = np.minimum(np.hypot(X - Lo.TOOL_SHED[0], Y - Lo.TOOL_SHED[1]), np.hypot(X - Lo.HUNTERS_STAND[0], Y - Lo.HUNTERS_STAND[1]))
dense = np.maximum.reduce([margin, np.clip(1.4 - d_r / 18.0, 0, 1), np.clip(1.3 - d_s / 6.0, 0, 1) * 0.8])
p = dense * (grav < 0.3) * (sand < 0.3) * (road < 0.2) * np.where(forest > 0.75, 0.35, 1.0)
ok = keep_clear(X, Y, rng.random(X.shape) < p)
put(X[ok], Y[ok], lambda r: "grass_meadow_b" if r < 0.5 else "grass_meadow_a" if r < 0.82 else "grass_tuft_weed", (1.1, 1.7))
n1 = int(ok.sum())
X, Y = jitter_grid(338, 585, 15, 235, 0.75, 0.5)
s, s2 = splat(X, Y)
meadow = s[:, 0]; forest = s[:, 3]; grav = s[:, 2]; sand = s2[:, 1]; road = s2[:, 0]
d_g = np.hypot(X - Lo.GROUNDSKEEPER[0], Y - Lo.GROUNDSKEEPER[1])
p = np.clip(meadow * 0.6 + 0.4 * np.clip(1.2 - d_g / 25.0, 0, 1), 0, 0.95) * (forest < 0.3) * (grav < 0.3) * (sand < 0.3) * (road < 0.2)
ok = keep_clear(X, Y, rng.random(X.shape) < p)
put(X[ok], Y[ok], lambda r: "grass_meadow_a" if r < 0.6 else "grass_lawn_b" if r < 0.9 else "grass_tuft_weed", (0.8, 1.15))
print("GRASS uncut %d mown %d" % (n1, int(ok.sum())))

# ---------------------------------------------------------------------------------------------- flower beds (park)
FLOW = ["/Game/Range/Content/Veg/SM_BR_flower_daisy_LOD0", "/Game/Range/Content/Veg/SM_BR_flower_buttercup_LOD0",
        "/Game/Range/Content/Veg/SM_BR_flower_clover_LOD0", "/Game/Range/Content/Veg/SM_BR_flower_dandelion_LOD0"]
flowers = {f: [] for f in FLOW}
beds = [(46.0, 88.0, 4.6, 8.4), (46.0, 88.0, -8.4, -4.6), (24.0, 30.0, -12.0, -7.0), (24.0, 30.0, 7.0, 12.0), (38.0, 44.0, -12.0, -7.0), (38.0, 44.0, 7.0, 12.0)]
for x0, x1, y0, y1 in beds:
    X, Y = jitter_grid(x0, x1, y0, y1, 0.35, 0.5)
    for x, y in zip(X, Y):
        f = FLOW[int(rng.integers(0, 2))] if rng.random() < 0.8 else FLOW[int(rng.integers(2, 4))]
        flowers[f].append([round(float(x), 2), round(float(y), 2), round(St.gz(float(x), float(y)) - 0.02, 2), round(float(rng.uniform(0, 360)), 1),
                           round(float(rng.uniform(1.0, 1.6)), 2)])

V = {"trees": trees, "edge_trees": edge_trees, "limes": limes, "shrubs": shrubs, "edge_shrubs": edge_shrubs, "reeds": reeds,
     "grass": grass, "flowers": flowers}
json.dump(V, open(os.path.join(OUT, "veg.json"), "w"))
print("VEG trees %s edge %s limes %d shrubs %s edge_shrubs %s reeds %s grass %d flowers %d" % (
    {k: len(v) for k, v in trees.items()}, {k: len(v) for k, v in edge_trees.items()}, len(limes), {k: len(v) for k, v in shrubs.items()},
    {k: len(v) for k, v in edge_shrubs.items()}, {k: len(v) for k, v in reeds.items()}, sum(len(v) for v in grass.values()),
    sum(len(v) for v in flowers.values())))
