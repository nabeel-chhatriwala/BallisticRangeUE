# W14 ACADEMY step 4 (ue-py): Academy_Structures -- rifle range (shed, tower, KD lane, UKD landmarks, radio mast, wind flags),
# pistol bays (canopies, rails, turning frames, booth + Mendel's wall, loading tables, ammo bunker, line markers), backdrop.
# Every piece is its own StaticMeshActor (destructible), collision on (complex-as-simple meshes), tags BRAcademy + BRA_<group>.
# Re-run safe: clears the folders it owns (Rifle/, Pistol/, UKD/, Backdrop/). The campus (KIT buildings) is build_campus.py.
import json, math, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import acalib as K
import layout as LY
import unreal
from acalib import L, gz

K.open_level("Academy_Structures")
for f in ("Rifle", "Pistol", "UKD", "Backdrop"):
    K.clear(f)
P = K.part
N = {"n": 0}
REPORT = {}
MISSING = []


def put(mesh, x, y, z=None, yaw=0.0, folder="Rifle", label=None, scale=(1, 1, 1), dz=0.0, mats=None, collision="BlockAll",
        cast_shadow=True, cull=0.0, tags=()):
    if z is None:
        z = gz(x, y)
    N["n"] += 1
    lab = label or "%s_%d" % ((mesh if isinstance(mesh, str) else "Mesh").replace("SM_ACA_", ""), N["n"])
    try:
        m = P(mesh) if isinstance(mesh, str) and mesh.startswith("SM_ACA_") else mesh
        return K.spawn_mesh(m, x, y, z + dz, yaw, lab, folder, scale, mats, collision, cast_shadow=cast_shadow, cull=cull, tags=tags)
    except AssertionError as ex:
        unreal.log_warning("ACA MISSING mesh for %s: %s" % (lab, ex))
        MISSING.append(lab)
        return None


def rotxy(x, y, yaw):
    c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    return (x * c - y * s, x * s + y * c)


# =========================================================================================== rifle firing shed (R0 frame = world)
z0 = gz(0.0, 0.0)
put("SM_ACA_ShedSlab", 0, 0, z0, folder="Rifle/Shed", label="Shed_Slab")
slab = z0 + LY.SHED["slab_top"]
# 11 bays of 3.0 m (the parts are 3.3 m bays, scaled): posts at y = -16.5 + 3k sit BETWEEN the firing points (-15 + 3k), so
# no post stands on a shooter's line (the first build had 3.3 m bays and a post right in front of R0)
NB, BW = 11, 3.0
for k in range(NB + 1):
    y = LY.SHED["y0"] + BW * k
    put("SM_ACA_PostSHS_2p4", 0.35, y, slab, folder="Rifle/Shed", label="Shed_PostF_%d" % k, scale=(1, 1, 2.16 / 2.4))
    put("SM_ACA_PostSHS_2p8", -5.85, y, slab, folder="Rifle/Shed", label="Shed_PostB_%d" % k, scale=(1, 1, 2.53 / 2.8))
    if k < NB:
        put("SM_ACA_ShedRoofBay", 0, y, z0, folder="Rifle/Shed", label="Shed_RoofBay_%d" % k, scale=(1, BW / 3.3, 1))
        put("SM_ACA_ShedBackWallBay", 0, y, z0, folder="Rifle/Shed", label="Shed_BackWall_%d" % k, scale=(1, BW / 3.3, 1))
    else:
        put("SM_ACA_ShedRafter", 0, y, z0, folder="Rifle/Shed", label="Shed_RafterEnd")
put("SM_ACA_ShedSideWall", 0, LY.SHED["y0"], z0, folder="Rifle/Shed", label="Shed_EndWall_L")
put("SM_ACA_ShedSideWall", 0, LY.SHED["y1"], z0, folder="Rifle/Shed", label="Shed_EndWall_R", scale=(1, -1, 1))
for k in range(10):
    put("SM_ACA_ShedDivider", 0, -13.5 + 3.0 * k, z0, folder="Rifle/Shed", label="Shed_Divider_%d" % k)
mat = "/Game/Range/Hero/Rebake/rubber_mat/rubber_mat/StaticMeshes/rubber_mat"
for k, (px, py) in enumerate(LY.SHED_POINTS):
    put("SM_ACA_Num_%d" % (k + 1), 1.03, py, z0 + 2.27, folder="Rifle/Shed", label="Shed_PointNo_%d" % (k + 1))
    if K.load(mat):
        put(mat, -0.2, py, slab, yaw=0.0, folder="Rifle/Shed", label="Shed_Mat_%d" % (k + 1))
REPORT["shed_points"] = {str(k + 1): [px, py, round(slab, 2)] for k, (px, py) in enumerate(LY.SHED_POINTS)}

# control tower
cx, cy = LY.TOWER["c"]
tz = gz(cx, cy)
put("SM_ACA_TowerFrame", cx, cy, tz, folder="Rifle/Tower", label="Tower_Frame")
put("SM_ACA_TowerDeck", cx, cy, tz, folder="Rifle/Tower", label="Tower_Deck")
put("SM_ACA_TowerCabSide", cx + 2.3, cy, tz, 0.0, folder="Rifle/Tower", label="Tower_Cab_E")
put("SM_ACA_TowerCabSide", cx, cy + 2.3, tz, 90.0, folder="Rifle/Tower", label="Tower_Cab_S")
put("SM_ACA_TowerCabSideDoor", cx - 2.3, cy, tz, 180.0, folder="Rifle/Tower", label="Tower_Cab_W")
put("SM_ACA_TowerCabSide", cx, cy - 2.3, tz, 270.0, folder="Rifle/Tower", label="Tower_Cab_N")
put("SM_ACA_TowerRoof", cx, cy, tz, folder="Rifle/Tower", label="Tower_Roof")
put("SM_ACA_TowerStair", cx - 7.2, cy + 0.1, gz(cx - 7.2, cy), folder="Rifle/Tower", label="Tower_Stair")
fp = put("SM_ACA_Flagpole12", cx + 3.4, cy - 3.2, folder="Rifle/Tower", label="Tower_Flagpole")
red = K.load("/Game/Range/Hero/MI/MI_W3_FlagRed")
fl = put("SM_ACA_Flag_a", cx + 3.4 + 0.07, cy - 3.2, gz(cx + 3.4, cy - 3.2) + 11.9, folder="Rifle/Tower", label="Tower_RedFlag",
         mats=[red] if red else None, collision="NoCollision", tags=("BRA_RangeLiveFlag",))
put("SM_ACA_Windsock", cx + 3.2, cy + 4.0, yaw=200.0, folder="Rifle/Tower", label="Tower_Windsock")

# =========================================================================================== KD lane
kd_rep = {}
for d in LY.KD_DIST:
    px, py = LY.KD["kd%d" % d]
    put("SM_ACA_PlateFooting", px, py, folder="Rifle/KD", label="KD_Footing_%d" % d)
    cxb = d + LY.KD_BERM["dx"]; cyb = LY.KD_Y * cxb / d
    # number board on the berm crest (butts-style, above and left of the plate), squared to R0
    bx, by = cxb, cyb + LY.KD_BOARD_DY
    put("SM_ACA_KDBoard_%d" % d, bx, by, yaw=math.degrees(math.atan2(by, bx)), folder="Rifle/KD", label="KD_Board_%d" % d)
    kd_rep[str(d)] = {"plate": [px, py, round(gz(px, py), 2)], "board": [bx, by, round(gz(bx, by), 2)], "berm": [round(cxb, 2), round(cyb, 2)],
                      "berm_kind": "landscape (near 0.25 m)" if d < 300 else "landscape (far 2 m)"}
REPORT["kd"] = kd_rep

# left safety berm is landscape (prep_terrain); wind flags: proc_WindFlags pole + flag pairs re-positioned
WF = "/Game/Range/Content/Dump/proc_WindFlags/proc_WindFlags/StaticMeshes/"
wf = []
for a in K.eal.list_assets("/Game/Range/Content/Dump/proc_WindFlags/proc_WindFlags/StaticMeshes", recursive=False, include_folder=False):
    m = K.eal.load_asset(a.split(".")[0])
    if isinstance(m, unreal.StaticMesh):
        b = m.get_bounding_box()
        lc = ((b.min.x + b.max.x) / 200.0, (b.min.y + b.max.y) / 200.0)
        wc = rotxy(lc[0], lc[1], 90.0)          # the baked actors use yaw 90
        size = ((b.max.x - b.min.x) / 100.0, (b.max.y - b.min.y) / 100.0, (b.max.z - b.min.z) / 100.0)
        wf.append(dict(m=m, c=wc, zmin=b.min.z / 100.0, zmax=b.max.z / 100.0, size=size, name=m.get_name()))
poles = [w for w in wf if max(w["size"][0], w["size"][1]) < 0.35 and w["size"][2] > 1.5]
flags = [w for w in wf if w not in poles]
pairs = []
for p_ in poles:
    near = [f for f in flags if math.hypot(f["c"][0] - p_["c"][0], f["c"][1] - p_["c"][1]) < 4.0]
    pairs.append((p_, near))
pairs.sort(key=lambda t: -t[0]["size"][2])
L("ACA windflag poles %s" % [(p_["name"][:15], round(p_["size"][2], 1), len(n)) for p_, n in pairs])
want = [(x, LY.FLAGS_Y) for x in LY.FLAGS_KD] + [(x, LY.FLAGS_Y - 4.0) for x in LY.FLAGS_PAIR] + list(LY.FLAGS_UKD)
flag_rep = []
for i, (fx, fy) in enumerate(want if pairs else []):
    p_, near = pairs[i % max(1, min(len(pairs), 6))]
    off = (fx - p_["c"][0], fy - p_["c"][1])
    zb = gz(fx, fy) - p_["zmin"]
    for w in [p_] + near:
        a = K.spawn_mesh(w["m"], off[0], off[1], zb, 90.0, "WindFlag_%d_%s" % (i, w["name"][:14]), "Rifle/WindFlags",
                         collision="BlockAll" if w is p_ else "NoCollision")
    flag_rep.append([fx, fy, round(p_["size"][2], 1)])
REPORT["wind_flags"] = flag_rep

# =========================================================================================== UKD hillside
for k, (px, py) in list(LY.UKD.items()) + list(LY.GLINT.items()):
    put("SM_ACA_PlateFooting", px, py, folder="UKD/Stands", label="UKD_Footing_%s" % k)
REPORT["ukd_plates"] = {k: [round(v[0], 2), round(v[1], 2), round(gz(*v), 2), round(math.hypot(*v), 1), round(math.degrees(math.atan2(v[1], v[0])), 2)]
                        for k, v in list(LY.UKD.items()) + list(LY.GLINT.items())}
lm = LY.LANDMARKS
# white boulder: hero boulder, whitewashed
bx, by = lm["white_boulder"]["c"]
bmesh = "/Game/Range/Hero/Rocks/boulder_01/boulder_01/StaticMeshes/boulder_01"
bm = K.load(bmesh)
# whitewash = flat lime paint over the rock's normal / AO (the first tint-only version read tan at 460 m)
wmi = K.make_mi("MI_ACA_Rock_Whitewash", "/Game/Range/Hero/MI/MI_W3_Rock_boulder_01", K.ASSETS + "/Materials",
                scalars={"UseBaseTex": 0.0, "Roughness": 0.88}, vectors={"BaseTint": (0.74, 0.73, 0.69)})
L("ACA whitewash parent params: %s" % [str(x) for x in K.MEL.get_scalar_parameter_names(K.load("/Game/Range/Hero/MI/MI_W3_Rock_boulder_01"))])
if bm:
    b = bm.get_bounding_box()
    h = (b.max.z - b.min.z) / 100.0
    s = 2.6 / max(h, 0.1)
    put(bm, bx, by, gz(bx, by) - b.min.z / 100.0 * s - 0.25, yaw=35.0, folder="UKD/Landmarks", label="UKD_WhiteBoulder", scale=(s, s, s), mats=[wmi])
# lone pine (big single pine; the veg pass keeps the wedge otherwise clear)
px_, py_ = lm["lone_pine"]["c"]
put("/Game/Range/Content/Veg/SM_BR_pine_a_LOD0", px_, py_, gz(px_, py_) - 0.3, yaw=70.0, folder="UKD/Landmarks", label="UKD_LonePine",
    scale=(1.35, 1.35, 1.5))
hx, hy = lm["car_hulk"]["c"]
put("SM_ACA_CarHulk", hx, hy, gz(hx, hy) - 0.08, yaw=lm["car_hulk"]["yaw"], folder="UKD/Landmarks", label="UKD_CarHulk")
# fence line with the corner post
pts = LY.FENCE_UKD
for si in range(len(pts) - 1):
    (ax, ay), (bx2, by2) = pts[si], pts[si + 1]
    L_ = math.hypot(bx2 - ax, by2 - ay); yaw = math.degrees(math.atan2(by2 - ay, bx2 - ax))
    n = int(round(L_ / 3.0))
    for k in range(n):
        t = k / n
        x = ax + (bx2 - ax) * t; y = ay + (by2 - ay) * t
        if si > 0 and k == 0:
            continue
        sc = (L_ / n) / 3.0
        put("SM_ACA_FencePostBay", x, y, yaw=yaw, folder="UKD/Fence", label="UKD_Fence_%d_%d" % (si, k), scale=(sc, 1, 1))
    if si == len(pts) - 2:
        put("SM_ACA_FenceCornerPost", bx2, by2, yaw=yaw + 180.0, folder="UKD/Fence", label="UKD_Fence_EndPost")
cx2, cy2 = pts[1]
put("SM_ACA_FenceCornerPost", cx2, cy2, yaw=-45.0, folder="UKD/Fence", label="UKD_Fence_CornerPost")
# stone pen ruin
pcx, pcy = lm["stone_pen"]["c"]; pyaw = lm["stone_pen"]["yaw"]; hs = lm["stone_pen"]["size"] * 0.5
for i, (wn, lx, ly, wy) in enumerate((("A", -hs, -hs, 0.0), ("B", hs, -hs, 90.0), ("C", hs, hs, 180.0), ("D", -hs, hs, 270.0))):
    ox, oy = rotxy(lx, ly, pyaw)
    x, y = pcx + ox, pcy + oy
    ex, ey = rotxy(lx + 8.0 * math.cos(math.radians(wy)), ly + 8.0 * math.sin(math.radians(wy)), pyaw)
    zz = min(gz(x, y), gz(pcx + ex, pcy + ey), gz((x + pcx + ex) * 0.5, (y + pcy + ey) * 0.5))
    put("SM_ACA_PenWall" + wn, x, y, zz, yaw=pyaw + wy, folder="UKD/StonePen", label="UKD_PenWall_" + wn)
rx, ry = rotxy(hs + 1.5, hs - 2.0, pyaw)
put("SM_ACA_StoneRubble", pcx + rx, pcy + ry, yaw=pyaw + 20, folder="UKD/StonePen", label="UKD_PenRubble")
# observation bunker (long side faces the shooter)
bx, by = lm["bunker"]["c"]; bz = gz(bx, by)
put("SM_ACA_BunkerRoof", bx, by, bz, folder="UKD/Bunker", label="Bunker_Roof")
put("SM_ACA_BunkerWallSlit", bx, by, bz, folder="UKD/Bunker", label="Bunker_WallSlit")
put("SM_ACA_BunkerWallDoor", bx, by, bz, folder="UKD/Bunker", label="Bunker_WallDoor")
put("SM_ACA_BunkerWallEnd", bx, by, bz, folder="UKD/Bunker", label="Bunker_WallEnd_R")
put("SM_ACA_BunkerWallEnd", bx, by, bz, folder="UKD/Bunker", label="Bunker_WallEnd_L", scale=(1, -1, 1))
# radio mast on the ridge
mx, my = lm["radio_mast"]["c"]; mz = gz(mx, my)
put("SM_ACA_MastBase", mx, my, mz, folder="UKD/Mast", label="Mast_Base")
# aviation obstruction marking: alternate red / white 10 m sections (also what makes the lattice read through a scope at 1150 m)
mred, mwhite = K.load(K.ASSETS + "/Materials/MI_ACA_Steel_PaintRed"), K.load(K.ASSETS + "/Materials/MI_ACA_Steel_PaintWhite")
CYL = K.load("/Engine/BasicShapes/Cylinder")
assert CYL, "engine cylinder"
for k in range(6):
    put("SM_ACA_MastSection", mx, my, mz + 0.35 + 10.0 * k, yaw=0.0, folder="UKD/Mast", label="Mast_Section_%d" % k,
        mats=[mred if k % 2 else mwhite])
    # solid 0.3 m feeder / ladder core in the same band colour: the 7 cm lattice legs are ~0.5 px at 1150 m in a 10x scope and
    # broke up into dots; the core keeps the mast a continuous banded line at range (engine cylinder: 1 m x 1 m, pivot at centre)
    put(CYL, mx, my, mz + 0.35 + 10.0 * k + 5.0, yaw=0.0, folder="UKD/Mast", label="Mast_Core_%d" % k, scale=(0.3, 0.3, 10.0),
        mats=[mred if k % 2 else mwhite])
put("SM_ACA_MastTop", mx, my, mz + 60.35, folder="UKD/Mast", label="Mast_Top")
REPORT["landmarks"] = {k: [round(v["c"][0], 2), round(v["c"][1], 2), round(gz(*v["c"]), 2), round(math.hypot(*v["c"]), 1),
                           round(math.degrees(math.atan2(v["c"][1], v["c"][0])), 2)] for k, v in lm.items()}
REPORT["fence_ukd"] = [list(p_) for p_ in LY.FENCE_UKD]

# =========================================================================================== pistol bays (P1 frame)
P1x, P1y = LY.POSTS["P1"]
B = LY.BAY
pist = {"bays": {}}
for bi, by_ in enumerate(LY.BAY_Y):
    fold = "Pistol/Bay%d" % (bi + 1)
    wy0 = P1y + by_
    # canopy bays = lanes (3.4 m; the 4 m roof part scaled): posts on the lane BOUNDARIES, never on a lane (the first build had
    # 4 m bays with a front post 1 m in front of P1 = lane 4)
    LW = LY.LANE_Y[1] - LY.LANE_Y[0]; NL = len(LY.LANE_Y)
    for k in range(NL + 1):
        y = wy0 + LY.LANE_Y[0] - 0.5 * LW + LW * k
        put("SM_ACA_PostSHS_3p0", P1x - 3.5, y, folder=fold, label="P_Bay%d_PostB_%d" % (bi + 1, k))
        put("SM_ACA_PostSHS_3p0", P1x + 1.0, y, folder=fold, label="P_Bay%d_PostF_%d" % (bi + 1, k), scale=(1, 1, 0.925))
        if k < NL:
            put("SM_ACA_CanopyRoofBay", P1x, y, folder=fold, label="P_Bay%d_Roof_%d" % (bi + 1, k), scale=(1, LW / 4.0, 1))
        else:
            put("SM_ACA_CanopyRafter", P1x, y, folder=fold, label="P_Bay%d_RafterEnd" % (bi + 1))
    for j, ly in enumerate(LY.LANE_Y):
        put("SM_ACA_CarrierRail", P1x + B["rail_x0"], wy0 + ly + B["rail_dy"], folder=fold, label="P_Bay%d_Rail_%d" % (bi + 1, j + 1))
        put("SM_ACA_TurningFrame", P1x + B["frame_x"], wy0 + ly + B["frame_dy"], folder=fold, label="P_Bay%d_Frame_%d" % (bi + 1, j + 1))
    for (tx, ty) in LY.LOAD_TABLES:
        put("SM_ACA_LoadingTable", P1x + tx, wy0 + ty, folder=fold, label="P_Bay%d_LoadTable_%d" % (bi + 1, int(ty)))
    for d in LY.BAY_LINES:
        put("SM_ACA_LineMarker_%d" % d, P1x + d, wy0 - 11.6, folder=fold, label="P_Bay%d_Line_%d" % (bi + 1, d))
    pist["bays"][str(bi + 1)] = {"centre_y": wy0, "lanes_y": [round(wy0 + l, 2) for l in LY.LANE_Y],
                                 "rails_y": [round(wy0 + l + B["rail_dy"], 2) for l in LY.LANE_Y], "frames_x": P1x + B["frame_x"]}
# range-master booth + Mendel's wall (bay 3), ammo bunker, windsock on the impact berm
bx, by = P1x + LY.BOOTH["c"][0], P1y + LY.BOOTH["c"][1]; bz = gz(bx, by)
put("SM_ACA_BoothRoof", bx, by, bz, folder="Pistol/Booth", label="Booth_RoofFloor")
put("SM_ACA_BoothWallWindow", bx + 1.5, by, bz, 180.0, folder="Pistol/Booth", label="Booth_Wall_Range")
put("SM_ACA_BoothWallDoor", bx - 1.5, by, bz, 0.0, folder="Pistol/Booth", label="Booth_Wall_Door")
put("SM_ACA_BoothWallPlain", bx, by - 1.5, bz, 90.0, folder="Pistol/Booth", label="Booth_Wall_L")
put("SM_ACA_BoothWallPlain", bx, by + 1.5, bz, 270.0, folder="Pistol/Booth", label="Booth_Wall_R")
put("SM_ACA_HonourBoard", bx, by + 1.5, bz, 180.0, folder="Pistol/Booth", label="Booth_MendelsWall", tags=("BRA_MendelsWall",))
ax, ay = P1x + LY.AMMO_BUNKER["c"][0], P1y + LY.AMMO_BUNKER["c"][1]
put("SM_ACA_AmmoBunker", ax, ay, folder="Pistol/Booth", label="Pistol_AmmoBunker")
wx, wy = P1x + B["impact_crest"] + 1.0, P1y + 0.0
put("SM_ACA_Windsock", wx, wy, yaw=160.0, folder="Pistol/Booth", label="Pistol_Windsock")
pist["booth"] = [bx, by, round(bz, 2)]; pist["mendels_wall"] = [bx, round(by + 1.53, 2), round(bz + 1.65, 2)]
pist["ammo_bunker"] = [ax, ay]; pist["impact_berm"] = {"toe_x": P1x + B["impact_toe"], "crest_x": P1x + B["impact_crest"], "h": B["impact_h"]}
REPORT["pistol"] = pist

# =========================================================================================== backdrop hill ring (no collision)
bmi = K.make_mi("MI_ACA_Backdrop_Forest", K.M_PBR, K.ASSETS + "/Materials", scalars={"UseBaseTex": 0.0, "Roughness": 0.95, "Metallic": 0.0},
                vectors={"BaseTint": (0.035, 0.05, 0.03)})
put("SM_ACA_Backdrop", 613.0, -1.0, 0.0, folder="Backdrop", label="Backdrop_Hills", collision="NoCollision", cast_shadow=False, mats=[bmi])

K.save_level("Academy_Structures")
json.dump(REPORT, open(K.DATA + "/report_structures.json", "w"), indent=1)
L("ACA_STRUCTURES_DONE actors=%d missing=%d %s" % (N["n"], len(MISSING), MISSING[:20]))
