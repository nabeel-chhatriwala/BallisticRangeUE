# W14 ACADEMY step 4d (ue-py): Academy_Clutter -- loose props (existing /Game/Range/Hero/Rebake meshes, by reference): range
# signs, bins, ammo cans, pallets, sandbags, a storage container, wooden barricades, stools. Missions spawn their own jerseys /
# plates (phase 2) -- nothing here sits on a scripted corridor (layout.CORRIDORS) or a firing lane.
import json, math, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import acalib as K
import layout as LY
import unreal
from acalib import L, gz

K.open_level("Academy_Clutter")
K.clear(None, only_tag=False)
N = {"n": 0}
REP = []


def rb(name, mesh=None):
    return "/Game/Range/Hero/Rebake/%s/%s/StaticMeshes/%s" % (name, name, mesh or name)


def put(name, x, y, yaw=0.0, folder="Clutter", z=None, mesh=None, label=None, dz=0.0):
    N["n"] += 1
    lab = label or "%s_%d" % (mesh or name, N["n"])
    z = gz(x, y) if z is None else z
    try:
        a = K.spawn_mesh(rb(name, mesh), x, y, z + dz, yaw, lab, folder)
    except AssertionError as ex:
        unreal.log_warning("ACA clutter mesh missing %s: %s" % (lab, ex)); return None
    REP.append([lab, round(x, 2), round(y, 2), round(z + dz, 2), yaw])
    return a


def corridor_clear(x, y, half=1.8):
    for pts in LY.CORRIDORS.values():
        for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
            dx, dy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / max(1e-9, dx * dx + dy * dy)))
            if math.hypot(x - ax - dx * t, y - ay - dy * t) < half:
                return False
    return True


# ------------------------------------------------------------------------------------------------ rifle range
slab = gz(0.0, 0.0) + LY.SHED["slab_top"]
put("range_signs", -8.0, -17.5, 180.0, "Clutter/Rifle", mesh="sign_cease", label="Rifle_Sign_Cease")
put("range_signs", -8.0, 17.5, 180.0, "Clutter/Rifle", mesh="sign_ppe", label="Rifle_Sign_PPE")
for i, y in enumerate((-12.0, 13.0)):
    put("trash_barrel", -7.6, y, 0.0, "Clutter/Rifle", label="Rifle_Bin_%d" % i)
for k in (1, 3, 7, 9):                       # shed points 2, 4, 8, 10 (R0 = point 6 stays clear)
    px, py = LY.SHED_POINTS[k]
    put("ammo_can", -1.5, py + 0.85, 25.0 * (k % 3), "Clutter/Rifle", z=slab, label="Shed_AmmoCan_%d" % (k + 1))
put("pallet", -13.5, 25.5, 10.0, "Clutter/Rifle", label="Tower_Pallet")
put("sandbag_stack", -13.5, 25.5, 10.0, "Clutter/Rifle", dz=0.14, label="Tower_Sandbags_0")
put("sandbag_stack", -11.0, 27.6, 95.0, "Clutter/Rifle", label="Tower_Sandbags_1")
put("container", -34.0, -18.0, 90.0, "Clutter/Rifle", label="RangePark_Container")

# ------------------------------------------------------------------------------------------------ pistol bays
P1x, P1y = LY.POSTS["P1"]
for bi, by_ in enumerate(LY.BAY_Y):
    wy0 = P1y + by_
    put("trash_barrel", P1x - 9.5, wy0 + 13.0, 0.0, "Clutter/Pistol", label="P_Bay%d_Bin" % (bi + 1))
    put("stool", P1x - 9.4, wy0 + 6.0, 15.0 * bi, "Clutter/Pistol", label="P_Bay%d_Stool" % (bi + 1))
    put("barricade_wood", P1x - 5.5, wy0 - 14.0, 0.0, "Clutter/Pistol", label="P_Bay%d_Barricade" % (bi + 1))
put("range_signs", P1x - 13.0, P1y - 6.0, 180.0, "Clutter/Pistol", mesh="sign_cease", label="P_Sign_Cease")
put("range_signs", P1x - 13.0, P1y + 6.0, 180.0, "Clutter/Pistol", mesh="sign_ppe", label="P_Sign_PPE")

# ------------------------------------------------------------------------------------------------ campus / motor pool / village
for i, (x, y) in enumerate(((-30.0, -268.0), (-30.0, -270.6))):
    put("pallet", x, y, 0.0, "Clutter/Campus", label="MotorPool_Pallet_%d" % i)
put("sandbag_stack", -30.0, -268.0, 0.0, "Clutter/Campus", dz=0.14, label="MotorPool_Sandbags")
for i, x in enumerate((-31.0, -29.6)):
    put("trash_barrel", x, -273.0, 0.0, "Clutter/Campus", label="MotorPool_Barrel_%d" % i)
put("container", -18.0, -276.0, 0.0, "Clutter/Campus", label="MotorPool_Container")
put("trash_barrel", 103.6, -239.0, 0.0, "Clutter/Campus", label="Hut_Bin")
V_ = LY.VILLAGE
for i, (x, y, yaw) in enumerate(((50.0, -291.2, 0.0), (50.0, -298.8, 0.0), (168.0, -291.2, 180.0))):
    put("sandbag_stack", x, y, yaw, "Clutter/Village", label="Village_Sandbags_%d" % i)
for i, (x, y, yaw) in enumerate(((100.0, -291.6, 0.0), (126.0, -298.4, 0.0))):
    put("barricade_wood", x, y, yaw, "Clutter/Village", label="Village_Barricade_%d" % i)

bad = [r for r in REP if not corridor_clear(r[1], r[2])]
if bad:
    unreal.log_warning("ACA clutter ON A CORRIDOR: %s" % bad)
K.save_level("Academy_Clutter")
json.dump(REP, open(K.DATA + "/report_clutter.json", "w"), indent=1)
L("ACA_CLUTTER_DONE n=%d" % len(REP))
