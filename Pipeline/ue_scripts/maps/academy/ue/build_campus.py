# W14 ACADEMY step 4b (ue-py): campus + driving pad + car park + tactical village in Academy_Structures, mostly KIT
# (kit.place_building / kit.place_prop; re-run after every KIT publish: same API, real modules replace the blockout).
# Own parts: entrance canopy (P5), instructor hut, fuel canopy + islands, carport, water tower, cones, flags, skid decal.
# Re-run safe: kit.clear_folder("Campus/...") + K.clear("Campus").
import json, math, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import importlib
import kit
importlib.reload(kit)
import acalib as K
import layout as LY
import unreal
from acalib import L, gz

K.open_level("Academy_Structures")
for f in ("Campus/Buildings", "Campus/Village", "Campus/Pad", "Campus/CarPark", "Campus/Props", "Campus/Fence", "Campus/Gate", "Campus"):
    try:
        kit.clear_folder(f)
    except Exception as ex:
        L("ACA kit.clear_folder %s: %s" % (f, ex))
K.clear("Campus")
REPORT = {"buildings": {}, "props": {}}
N = {"n": 0}


def put(mesh, x, y, z=None, yaw=0.0, folder="Campus/Own", label=None, scale=(1, 1, 1), mats=None, collision="BlockAll", tags=()):
    if z is None:
        z = gz(x, y)
    N["n"] += 1
    try:
        m = K.part(mesh) if isinstance(mesh, str) and mesh.startswith("SM_ACA_") else mesh
        return K.spawn_mesh(m, x, y, z, yaw, label or "%s_%d" % (str(mesh).replace("SM_ACA_", ""), N["n"]), folder, scale, mats, collision, tags=tags)
    except AssertionError as ex:
        unreal.log_warning("ACA MISSING mesh %s: %s" % (mesh, ex))
        return None


def prop(name, x, y, yaw, folder, z=None, scale=1.0, label=None):
    z = gz(x, y) if z is None else z
    try:
        a = kit.place_prop(name, [x, y, z], yaw, folder, scale)
    except Exception as ex:
        unreal.log_warning("ACA kit prop %s failed: %s" % (name, ex)); return None
    if a is not None:      # keep KIT's label (it carries the blockout material word for the classifier); add our tag
        K.tagged(a, a.get_actor_label(), str(a.get_folder_path()) or folder)
    REPORT["props"].setdefault(name, []).append([round(x, 2), round(y, 2), round(yaw, 1)])
    return a


def building(spec, folder):
    ox, oy = spec["origin"][:2]
    info = kit.building_info(dict(spec))
    # ground: lowest corner of the footprint (the kit plinth hides the rest on these flat platforms)
    try:
        corners = info.get("footprint") or info.get("corners") or [[ox, oy]]
        z = min(gz(c[0], c[1]) for c in corners)
    except Exception:
        z = gz(ox, oy)
    sp = dict(spec); sp["origin"] = [ox, oy, z]
    acts = kit.place_building(sp, folder)
    for a in acts or []:
        K.tagged(a, a.get_actor_label(), a.get_folder_path() and str(a.get_folder_path()) or folder)
    REPORT["buildings"][spec["label"]] = {"spec": sp, "info": json.loads(json.dumps(info, default=str))}
    L("ACA building %s %s actors=%d" % (spec["label"], spec["type"], len(acts or [])))
    return acts


# ------------------------------------------------------------------------------------------------ armoury + entrance canopy (P5)
A = LY.ARMOURY
building({"type": "armoury", "bays": A["bays"], "origin": [A["origin"][0], A["origin"][1], 0.0], "yaw": A["yaw"], "colour": "concrete",
          "weathering": 1, "seed": 5, "label": "Armoury", "door_bay": A["door_bay"]}, "Campus/Buildings/Armoury")
c = LY.CANOPY
put("SM_ACA_EntranceCanopy", 0.0, (c["y0"] + c["y1"]) * 0.5, gz(0.0, -220.0), folder="Campus/Buildings/Armoury", label="P5_Canopy")
for yy in (c["y0"] + 0.1, c["y1"] - 0.1):
    put("SM_ACA_PostSHS_3p2", -1.7, yy, folder="Campus/Buildings/Armoury", label="P5_CanopyPost_%d" % int(yy))
for b in LY.CAMPUS:
    building({"type": b["type"], "origin": [b["origin"][0], b["origin"][1], 0.0], "yaw": b["yaw"],
              "colour": {"precast_3": "buff", "precast_2": "pale", "garage": "concrete", "gatehouse": "pale"}.get(b["type"], "concrete"),
              "weathering": 1, "seed": len(b["label"]), "label": b["label"]}, "Campus/Buildings/" + b["label"])
# water tower (own part)
wx, wy = LY.WATER_TOWER["c"]
put("SM_ACA_WaterTower", wx, wy, folder="Campus/Own", label="WaterTower")
# west gate: barrier across the main road + three fictional flags
gx, gy = LY.GATE_WEST["barrier"]
prop("gate_barrier", gx, gy, 90.0, "Campus/Gate", label="Gate_Barrier")
for i, (fx, fy) in enumerate(LY.FLAGPOLES):
    put("SM_ACA_Flagpole8", fx, fy, folder="Campus/Gate", label="Gate_Flagpole_%d" % i)
    put("SM_ACA_Flag_%s" % "abc"[i], fx, fy + 0.07, gz(fx, fy) + 7.95, yaw=0.0, folder="Campus/Gate", label="Gate_Flag_%s" % "abc"[i],
        collision="NoCollision")
# armoury flagpole pair at the canopy (academy flag)
put("SM_ACA_Flagpole8", 6.0, -238.0, folder="Campus/Own", label="P5_Flagpole")
put("SM_ACA_Flag_a", 6.0, -237.93, gz(6.0, -238.0) + 7.95, folder="Campus/Own", label="P5_Flag", collision="NoCollision")

# ------------------------------------------------------------------------------------------------ driving pad
P = LY.PAD
for i, (fx, fy) in enumerate(LY.FLOODLIGHTS):
    prop("floodlight_mast", fx, fy, 0.0 if fy > -180 else 180.0, "Campus/Pad", label="Floodlight_Mast_%d" % i)
for i, (cx_, cy_) in enumerate(LY.COVER_CARS):
    brg = math.degrees(math.atan2(LY.POSTS["P5"][1] - cy_, LY.POSTS["P5"][0] - cx_))
    prop("car_sedan", cx_, cy_, brg + 90.0, "Campus/Pad", label="CoverCar_%d%s" % (i, "_red" if i == 1 else ""))
REPORT["cover_cars"] = [list(p_) for p_ in LY.COVER_CARS]
# cones: a slalom line and the skid-circle ring (clear of the staff / carrier / wave-1 corridors)
k = 0
for x in range(116, 162, 6):
    put("SM_ACA_Cone", float(x), -205.0, folder="Campus/Pad/Cones", label="Cone_%d" % k); k += 1
sx, sy = LY.SKID["c"]
for i in range(10):
    a = 2 * math.pi * i / 10
    x, y = sx + LY.SKID["r"] * math.cos(a), sy + LY.SKID["r"] * math.sin(a)
    if 160 < x < 200 and -180 < y < -150:      # the wave-1 cover-car approach stays clear
        continue
    put("SM_ACA_Cone", x, y, folder="Campus/Pad/Cones", label="Cone_%d" % k); k += 1
skid = K.load(K.ASSETS + "/Materials/MI_ACA_Decal_Skid")
if skid:
    d = K.eas.spawn_actor_from_class(unreal.DecalActor, K.cm(sx, sy, gz(sx, sy)), unreal.Rotator(0, -90, 0))
    d.decal.set_decal_material(skid)
    d.set_actor_scale3d(unreal.Vector(1.0, LY.SKID["r"] * 1.15, LY.SKID["r"] * 1.15))
    K.tagged(d, "Pad_SkidMarks", "Campus/Pad")
# fuel canopy + islands, instructor hut
fx, fy = LY.FUEL["c"]
put("SM_ACA_FlatRoof8x6", fx, fy, folder="Campus/Pad", label="Fuel_Canopy")
for dx in (-3.5, 3.5):
    for dy in (-2.5, 2.5):
        put("SM_ACA_PostSHS_4p5", fx + dx, fy + dy, folder="Campus/Pad", label="Fuel_Post_%d_%d" % (dx, dy))
put("SM_ACA_FuelIsland", fx, fy - 1.5, folder="Campus/Pad", label="Fuel_Island_A")
put("SM_ACA_FuelIsland", fx, fy + 1.5, folder="Campus/Pad", label="Fuel_Island_B")
hx, hy = LY.HUT["c"]
put("SM_ACA_Portacabin", hx, hy, folder="Campus/Pad", label="InstructorHut")
# carport (posts only at the ends + middle: Hollis starts inside at (68.5, -187)) + two vans parked nose-in
cp = LY.CARPORT
put("SM_ACA_CarportRoof", cp["x0"], cp["y0"], folder="Campus/CarPark", label="Carport_Roof")
for x in (cp["x0"], (cp["x0"] + cp["x1"]) * 0.5, cp["x1"]):
    for y in (cp["y0"], cp["y1"]):
        put("SM_ACA_PostSHS_3p0", x, y, folder="Campus/CarPark", label="Carport_Post_%d_%d" % (x, y), scale=(1, 1, 2.7 / 3.0))
for i, (vx, vy) in enumerate(((75.2, -186.0), (79.0, -186.0))):
    prop("van", vx, vy, 90.0, "Campus/CarPark", label="Carport_Van_%d" % i)
# car park
kinds = ["car_estate", "car_sedan", "car_suv", "car_sedan", "car_estate", "car_suv"]
for i, (x, y, yaw) in enumerate(LY.CARPARK_CARS):
    prop(kinds[i % len(kinds)], x, y, yaw, "Campus/CarPark", label="CarPark_Car_%d" % i)

# ------------------------------------------------------------------------------------------------ tactical village (8 facades)
V_ = LY.VILLAGE
bw = V_["bays"] * V_["bay_w"]
for i, x in enumerate(V_["xs"]):
    building({"type": "shell", "bays": V_["bays"], "origin": [x, V_["street_y1"], 0.0], "yaw": 0.0, "colour": ["concrete", "buff", "pale", "dark"][i % 4],
              "weathering": 2, "seed": 40 + i, "label": "Village_N%d" % i}, "Campus/Village")
    building({"type": "shell", "bays": V_["bays"], "origin": [x + bw, V_["street_y0"], 0.0], "yaw": 180.0, "colour": ["pale", "dark", "concrete", "buff"][i % 4],
              "weathering": 2, "seed": 50 + i, "label": "Village_S%d" % i}, "Campus/Village")

# ------------------------------------------------------------------------------------------------ perimeter fence (kit fence_panel, 3 m)
def in_gap(x, y):
    return any(x0 <= x <= x1 and y0 <= y <= y1 for (x0, y0, x1, y1) in LY.FENCE_GAPS)


nf = 0
pts = LY.PERIMETER
for i in range(len(pts) - 1):
    (ax, ay), (bx, by) = pts[i], pts[i + 1]
    L_ = math.hypot(bx - ax, by - ay); yaw = math.degrees(math.atan2(by - ay, bx - ax))
    n = int(L_ // 3.0)
    for k in range(n):
        t = (k + 0.5) / n
        x, y = ax + (bx - ax) * t, ay + (by - ay) * t
        if in_gap(x, y):
            continue
        # pistol bays: the fence runs behind the impact berm (x 0 of the outline) -> skip where it would cut the berm
        prop("fence_panel", x, y, yaw, "Campus/Fence", scale=1.0, label="Fence_%d" % nf); nf += 1
L("ACA fence panels %d" % nf)

# ------------------------------------------------------------------------------------------------ street furniture
for i, (x, y) in enumerate([(-30.0, -244.5), (-60.0, -251.5), (-100.0, -254.5), (-140.0, -257.5), (5.0, -244.5), (30.0, -250.0),
                            (-146.0, -230.0), (-146.0, -200.0), (-146.0, -170.0)]):
    prop("lamp_led", x, y + (-4.2 if i < 6 else 0.0), 0.0, "Campus/Props", label="Lamp_%d" % i)
for i, (x, y, yaw) in enumerate([(6.0, -228.0, 90.0), (6.0, -212.0, 90.0), (-40.0, -228.0, 0.0)]):
    prop("bench", x, y, yaw, "Campus/Props", label="Bench_%d" % i)
for i, (x, y) in enumerate([(4.0, -226.5), (-44.0, -228.0), (92.0, -236.0)]):
    prop("bin", x, y, 0.0, "Campus/Props", label="Bin_%d" % i)
prop("utility_cabinet", -2.6, -232.0, 90.0, "Campus/Props", label="UtilityCabinet_Armoury")
prop("sign_blank", 3.0, -232.5, 90.0, "Campus/Props", label="Sign_Armoury")

K.save_level("Academy_Structures")
json.dump(REPORT, open(K.DATA + "/report_campus.json", "w"), indent=1, default=str)
L("ACA_CAMPUS_DONE own=%d" % N["n"])
