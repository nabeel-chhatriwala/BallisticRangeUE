# W14 ACADEMY step 1b (numpy, WSL): vegetation scatter -> data/veg/*.bin (10 float32 per instance: loc cm xyz, quat xyzw, scale xyz)
# + data/veg/veg.json (species -> mesh / kind / file / count) + data/canopy.png (near-frame canopy mask) + data/preview_veg.png
#   ~/ai-video/venv/bin/python -I prep_veg.py
# Rules: no tree in the m3 firing wedge (bearing -6..+13 deg from R0 out to 1150 m) or the open field / platforms / roads; the
# lone pine is a landmark (Structures); heather on the UKD hillside keeps a 1.6 m corridor clear on every plate's line of sight.
import json, math, os, sys
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import layout as LY
from groundlib import Ground
import prep_terrain_lib as PT

OUT = HERE + "/data/veg"
os.makedirs(OUT, exist_ok=True)
G = Ground()
rng = np.random.default_rng(77)

ENV2 = "/Game/Range/Content/Env2/Trees/"
VEG = "/Game/Range/Content/Veg/"
PH = "/Game/Range/Content/Env2/PH/"
SPECIES = {
    "fir_a": dict(kind="conifer", mesh=ENV2 + "SM_Env2_fir_a"),
    "fir_b": dict(kind="conifer", mesh=ENV2 + "SM_Env2_fir_b_v2"),
    "pine_a": dict(kind="conifer", mesh=VEG + "SM_BR_pine_a_LOD0", lods=[VEG + "SM_BR_pine_a_LOD1", VEG + "SM_BR_pine_a_LOD2"]),
    "pine_b": dict(kind="conifer", mesh=VEG + "SM_BR_pine_b_LOD0", lods=[VEG + "SM_BR_pine_b_LOD1", VEG + "SM_BR_pine_b_LOD2"]),
    "broad_a": dict(kind="broadleaf", mesh=ENV2 + "SM_Env2_broad_a"),
    "broad_b": dict(kind="broadleaf", mesh=ENV2 + "SM_Env2_broad_b"),
    "shrub_a": dict(kind="shrub", mesh=VEG + "SM_BR_shrub_a_LOD0", lods=[VEG + "SM_BR_shrub_a_LOD1", VEG + "SM_BR_shrub_a_LOD2"]),
    "shrub_b": dict(kind="shrub", mesh=VEG + "SM_BR_shrub_b_LOD0", lods=[VEG + "SM_BR_shrub_b_LOD1", VEG + "SM_BR_shrub_b_LOD2"]),
    "sapling": dict(kind="shrub", mesh=VEG + "SM_BR_sapling_LOD0", lods=[VEG + "SM_BR_sapling_LOD1", VEG + "SM_BR_sapling_LOD2"]),
    "heather_a": dict(kind="heather", mesh=PH + "shrub_02/shrub_02/StaticMeshes/shrub_02_a"),
    "heather_b": dict(kind="heather", mesh=PH + "shrub_02/shrub_02/StaticMeshes/shrub_02_b"),
    "heather_c": dict(kind="heather", mesh=PH + "shrub_02/shrub_02/StaticMeshes/shrub_02_c"),
    "grass_a": dict(kind="grass", mesh="/Game/Range/Content/Env2/Detail/SM_Env2_grass_dry_a"),
    "grass_c": dict(kind="grass", mesh="/Game/Range/Content/Env2/Detail/SM_Env2_grass_dry_c"),
    "grass_e": dict(kind="grass", mesh="/Game/Range/Content/Env2/Detail/SM_Env2_grass_dry_e"),
    "grass_m": dict(kind="grass", mesh=PH + "grass_medium_02/grass_medium_02/StaticMeshes/grass_medium_02_a"),
    "nettle": dict(kind="grass", mesh=PH + "nettle_plant/nettle_plant/StaticMeshes/nettle_plant_medium_a_LOD0"),
    "lawn_a": dict(kind="lawn", mesh="/Game/Range/Content/Veg2/Grass/grass_lawn_a/StaticMeshes/grass_lawn_a"),
    "lawn_b": dict(kind="lawn", mesh="/Game/Range/Content/Veg2/Grass/grass_lawn_b/StaticMeshes/grass_lawn_b"),
    "meadow_a": dict(kind="lawn", mesh="/Game/Range/Content/Veg2/Grass/grass_meadow_a/StaticMeshes/grass_meadow_a"),
}

X0, X1 = LY.FAR["x0"] + 4, LY.FAR["x0"] + LY.FAR["quad"] * (LY.far_size() - 1) - 4
Y0, Y1 = LY.FAR["y0"] + 4, LY.FAR["y0"] + LY.FAR["quad"] * (LY.far_size() - 1) - 4


def poisson_like(n, x0, x1, y0, y1):
    return rng.uniform(x0, x1, n), rng.uniform(y0, y1, n)


def in_wedge(x, y, margin=0.0):
    b = np.degrees(np.arctan2(y, x)); d = np.hypot(x, y)
    return (x > -5) & (b > LY.WEDGE[0] - margin) & (b < LY.WEDGE[1] + margin) & (d < LY.WEDGE[2])


def keepout(x, y, r_build=1.0):
    """True where nothing tall may grow: buildings / campus / pistol / roads / fences / landmarks"""
    ko = np.zeros(np.shape(x), bool)
    for (x0, y0, x1, y1, z, fo) in LY.PLATFORMS:
        ko |= PT.rect_sd(x, y, x0, y0, x1, y1) < 4.0
    for r in LY.ROADS:
        ko |= PT.poly_dist(x, y, r["pts"]) < r["w"] * 0.5 + 4.0
    for (px, py) in list(LY.UKD.values()) + list(LY.GLINT.values()) + list(LY.KD.values()):
        ko |= np.hypot(x - px, y - py) < 6.0
    for k, lm in LY.LANDMARKS.items():
        ko |= np.hypot(x - lm["c"][0], y - lm["c"][1]) < (14.0 if k == "radio_mast" else 9.0)
    ko |= PT.poly_dist(x, y, LY.FENCE_UKD) < 2.5
    ko |= PT.poly_dist(x, y, LY.PERIMETER) < 2.5
    return ko


def los_clear(x, y, width=1.6, tail=160.0):
    """inside a plate's line-of-sight corridor (R0 -> plate, last `tail` m)"""
    bad = np.zeros(np.shape(x), bool)
    for (px, py) in list(LY.UKD.values()) + list(LY.GLINT.values()):
        d, t = PT.seg_dist(x, y, (0.0, 0.0), (px, py))
        L_ = math.hypot(px, py)
        bad |= (d < width) & (t * L_ > L_ - tail)
    return bad


def xf(x, y, z, yaw, s, sz=None):
    n = len(x)
    out = np.zeros((n, 10), np.float32)
    out[:, 0] = x * 100.0; out[:, 1] = y * 100.0; out[:, 2] = z * 100.0
    h = np.radians(yaw) * 0.5
    out[:, 5] = np.sin(h); out[:, 6] = np.cos(h)
    out[:, 7] = s; out[:, 8] = s; out[:, 9] = s if sz is None else sz
    return out


INST = {k: [] for k in SPECIES}

# ------------------------------------------------------------------------------------------------ forest
AREA = (X1 - X0) * (Y1 - Y0)
n_try = int(AREA / 26.0)
x, y = poisson_like(n_try, X0, X1, Y0, Y1)
op = PT.open_mask(x, y)
dist_open = np.zeros_like(x)
# density: dense along the visible edges (within 260 m of the posts' sight), sparser deep in the hills
clump = PT.fbm(x / 70.0, y / 70.0, 3, 91)
near_post = np.minimum.reduce([np.hypot(x - px, y - py) for (px, py) in LY.POSTS.values()] + [np.abs(y - 20.0) + np.maximum(0, x - 1100)])
dens = np.where(near_post < 450.0, 0.55, 0.28) * (0.45 + 1.1 * clump)
keep = (rng.uniform(0, 1, n_try) < dens) & (op < 0.15) & ~in_wedge(x, y, 0.0) & ~keepout(x, y)
x, y = x[keep], y[keep]
# thin out where a tree would stand too close to another (simple grid hash, 3.2 m)
cell = 3.2
key = np.floor(x / cell).astype(np.int64) * 100003 + np.floor(y / cell).astype(np.int64)
_, first = np.unique(key, return_index=True)
x, y = x[first], y[first]
z = G(x, y)
# species by altitude / position: broadleaf low and near campus, pine on the drier slopes, fir everywhere
slope_alt = (z - 0) / 120.0
u = rng.uniform(0, 1, len(x))
pb = np.clip(0.30 - slope_alt * 0.25 + (np.hypot(x + 30, y + 230) < 420) * 0.15, 0.05, 0.45)
pp = np.clip(0.25 + slope_alt * 0.2, 0.15, 0.45)
sp = np.where(u < pb, np.where(rng.uniform(0, 1, len(x)) < 0.5, "broad_a", "broad_b"),
              np.where(u < pb + pp, np.where(rng.uniform(0, 1, len(x)) < 0.5, "pine_a", "pine_b"),
                       np.where(rng.uniform(0, 1, len(x)) < 0.5, "fir_a", "fir_b")))
scale = rng.uniform(0.8, 1.25, len(x)) * np.where(np.char.startswith(sp.astype(str), "broad"), 0.95, 1.0)
yaw = rng.uniform(0, 360, len(x))
for k in ("fir_a", "fir_b", "pine_a", "pine_b", "broad_a", "broad_b"):
    m = sp == k
    INST[k].append(xf(x[m], y[m], z[m] - 0.25, yaw[m], scale[m], scale[m] * rng.uniform(0.95, 1.1, m.sum())))
trees_xy = np.stack([x, y], 1)
print("trees", len(x), {k: int((sp == k).sum()) for k in ("fir_a", "fir_b", "pine_a", "pine_b", "broad_a", "broad_b")})

# ------------------------------------------------------------------------------------------------ forest-edge shrubs / saplings
n_try = int(AREA / 8.0)
x, y = poisson_like(n_try, X0, X1, Y0, Y1)
op = PT.open_mask(x, y)
edge = (op > 0.02) & (op < 0.6)
keep = edge & ~in_wedge(x, y, -1.0) & ~keepout(x, y) & (rng.uniform(0, 1, n_try) < 0.55)
# fence / berm-foot shrubs on the pistol + campus side: allowed in the outer platform falloff only (op < 0.6 handles it)
x, y = x[keep], y[keep]
z = G(x, y)
u = rng.uniform(0, 1, len(x))
for k, (a, b) in (("shrub_a", (0, 0.4)), ("shrub_b", (0.4, 0.75)), ("sapling", (0.75, 1.0))):
    m = (u >= a) & (u < b)
    s = rng.uniform(0.7, 1.2, m.sum())
    INST[k].append(xf(x[m], y[m], z[m] - 0.05, rng.uniform(0, 360, m.sum()), s))
print("edge shrubs", len(x))

# ------------------------------------------------------------------------------------------------ UKD hillside heather / gorse
hx0, hx1 = 330.0, 1160.0
n_try = 70000
x, y = poisson_like(n_try, hx0, hx1, -160.0, 420.0)
fm = PT.field_mask(x, y)
patch = PT.fbm(x / 22.0, y / 22.0, 3, 131)
keep = (fm > 0.5) & (patch > 0.48) & ~keepout(x, y) & ~los_clear(x, y) & ~PT.in_poly(x, y, LY.FIREBREAK) & \
       (np.abs(y - LY.KD_Y) > 9.0) & (rng.uniform(0, 1, n_try) < 0.85)
x, y = x[keep], y[keep]
z = G(x, y)
u = rng.uniform(0, 1, len(x))
for k, (a, b) in (("heather_a", (0, 0.34)), ("heather_b", (0.34, 0.67)), ("heather_c", (0.67, 1.0))):
    m = (u >= a) & (u < b)
    s = rng.uniform(0.55, 1.0, m.sum())
    INST[k].append(xf(x[m], y[m], z[m] - 0.05, rng.uniform(0, 360, m.sum()), s, s * rng.uniform(0.6, 0.9, m.sum())))
print("heather", len(x))

# ------------------------------------------------------------------------------------------------ tall grass clumps (far landscape only)
NX0, NX1, NY0, NY1 = LY.NEAR["x0"], LY.NEAR["x0"] + 254.0, LY.NEAR["y0"], LY.NEAR["y0"] + 254.0
zones = [(-140.0, -500.0, 0.0, -300.0, 0.28),       # pistol bays + surroundings
         (-160.0, -340.0, 250.0, -100.0, 0.16),     # campus margins
         (232.0, -90.0, 420.0, 160.0, 0.22),        # rifle field beyond the near landscape
         (-40.0, -110.0, 232.0, -60.0, 0.18)]       # between campus and the rifle floor (outside the near rect part)
for (x0, y0, x1, y1, dens) in zones:
    n_try = int((x1 - x0) * (y1 - y0) * dens)
    x, y = poisson_like(n_try, x0, x1, y0, y1)
    innear = (x > NX0 + 1) & (x < NX1 - 1) & (y > NY0 + 1) & (y < NY1 - 1)
    s, s2 = PT.paint(x, y)
    meadow = s[:, 0]; grav = s[:, 2]; road = s2[:, 0]
    # where the material shows meadow / rough grass, not on gravel / roads / pads / berm faces
    bh = PT.berms(x, y)
    keep = ~innear & (meadow > 0.45) & (grav < 0.2) & (road < 0.1) & (rng.uniform(0, 1, n_try) < meadow) & ~los_clear(x, y)
    # pistol lanes: never in front of the firing line inside a bay (x -4..28 of the P1 frame)
    lx = x - LY.POSTS["P1"][0]; ly = y - LY.POSTS["P1"][1]
    keep &= ~((lx > -13) & (lx < 28.5) & (ly > -87) & (ly < 52))
    keep &= ~((bh > 0.3) & (lx > 26) & (lx < 36) & (ly > -87) & (ly < 52))
    x, y = x[keep], y[keep]
    z = G(x, y)
    u = rng.uniform(0, 1, len(x))
    for k, (a, b) in (("grass_a", (0, 0.3)), ("grass_c", (0.3, 0.55)), ("grass_e", (0.55, 0.8)), ("grass_m", (0.8, 0.96)), ("nettle", (0.96, 1.0))):
        m = (u >= a) & (u < b)
        sc = rng.uniform(0.8, 1.3, m.sum())
        INST[k].append(xf(x[m], y[m], z[m] - 0.03, rng.uniform(0, 360, m.sum()), sc))
    print("grass zone", (x0, y0, x1, y1), len(x))

# ------------------------------------------------------------------------------------------------ short lawn grass near P1 / P5 (far landscape)
for (x0, y0, x1, y1, dens) in [(-118.0, -470.0, -18.0, -290.0, 3.0), (-60.0, -300.0, 110.0, -125.0, 2.2)]:
    n_try = int((x1 - x0) * (y1 - y0) * dens)
    x, y = poisson_like(n_try, x0, x1, y0, y1)
    s, s2 = PT.paint(x, y)
    meadow, dirt, grav, road = s[:, 0], s[:, 1], s[:, 2], s2[:, 0]
    keep = (grav < 0.15) & (road < 0.05) & (dirt < 0.35) & (s[:, 3] < 0.4)
    lx = x - LY.POSTS["P1"][0]; ly = y - LY.POSTS["P1"][1]
    keep &= ~((lx > 26) & (lx < 36.5) & (ly > -87) & (ly < 52))           # impact berm face
    x, y, mead = x[keep], y[keep], meadow[keep]
    z = G(x, y)
    u = rng.uniform(0, 1, len(x))
    tall = (u < mead * 0.8)
    for k, m in (("meadow_a", tall), ("lawn_a", ~tall & (u < 0.6)), ("lawn_b", ~tall & (u >= 0.6))):
        sc = rng.uniform(0.85, 1.2, m.sum())
        INST[k].append(xf(x[m], y[m], z[m] - 0.02, rng.uniform(0, 360, m.sum()), sc))
    print("lawn zone", (x0, y0, x1, y1), len(x))

# ------------------------------------------------------------------------------------------------ write
J = {"species": []}
total = 0
for k, lst in INST.items():
    arr = np.concatenate(lst, 0) if lst else np.zeros((0, 10), np.float32)
    arr.astype(np.float32).tofile(OUT + "/%s.bin" % k)
    d = dict(SPECIES[k]); d.update(id=k, file="%s.bin" % k, n=int(len(arr)))
    J["species"].append(d)
    total += len(arr)
json.dump(J, open(OUT + "/veg.json", "w"), indent=1)
print("total instances", total)

# canopy mask in the near frame (1024^2, 0.25 m, godot x -128..128, z -232..24): tree crowns darken the lawn
Xc, Yc = PT.splat_grid(-128.0, -232.0, 256.0, 256.0, 1024, 1024)
can = np.zeros(Xc.shape, np.float32)
for (tx, ty) in trees_xy:
    if NX0 - 8 < tx < NX1 + 8 and NY0 - 8 < ty < NY1 + 8:
        col = int((ty + 128.0) / 0.25); row = int((232.0 - tx) / 0.25)
        if 0 <= row < 1024 and 0 <= col < 1024:
            can[row, col] += 1.0
can = np.clip(gaussian_filter(can, 9.0) * 220.0, 0, 1)
Image.fromarray((can * 255).astype(np.uint8), "L").save(HERE + "/data/canopy.png")

# preview: tree dots over the mid splat region
im = np.full((1280, 1024, 3), 235, np.uint8)
def px(xw, yw):
    return ((yw + 1024.0) / 2.0).astype(int), ((2304.0 - xw) / 2.0).astype(int)
for k, lst in INST.items():
    if not lst:
        continue
    arr = np.concatenate(lst, 0)
    c, r = px(arr[:, 0] / 100.0, arr[:, 1] / 100.0)
    ok = (c >= 0) & (c < 1024) & (r >= 0) & (r < 1280)
    col = {"conifer": (20, 80, 30), "broadleaf": (90, 140, 40), "shrub": (140, 160, 60), "heather": (150, 60, 140), "grass": (200, 190, 80), "lawn": (120, 200, 120)}[SPECIES[k]["kind"]]
    im[r[ok], c[ok]] = col
Image.fromarray(im).save(HERE + "/data/preview_veg.png")
print("PREP_VEG_DONE")
