# Offscreen check of gun orientation / scale / materials and of the viewmodel hip/ADS math (same formulas as
# Source/BallisticRangeUE/Weapon/BRWeaponMath.h), without needing the new C++ module.
#   ue-py-gpu /mnt/c/Users/confido_employee/ue_scripts/weapons/preview_guns.py
# Writes C:/Users/confido_employee/ue_shots/weapons/preview_<gun>_<pose>.png
import json, math, os, unreal
L = unreal.log
V = unreal.Vector
R = unreal.Rotator
OUT = "C:/Users/confido_employee/ue_shots/weapons"
HERE = "C:/Users/confido_employee/ue_scripts/weapons"
lib = unreal.RangeTerrainEditorLibrary
eal = unreal.EditorAssetLibrary
cfg = json.load(open(HERE + "/preview_cfg.json")) if os.path.exists(HERE + "/preview_cfg.json") else {}
FRAMES = int(cfg.get("frames", 24))
RES = cfg.get("res", [1280, 720])

GUNS = {
    "p17": {"dir": "/Game/Guns/P17/p17/StaticMeshes", "skip": [], "eye": (0, 16.7, 591.6), "muzzle": (0, 0, -138.0),
            "scope": None, "mount": None, "vfov": 50.0, "hip": ((0.35, -0.10, 0.04), (1.0, 25.0, 10.0))},
    "m700": {"dir": "/Game/Imported/Guns/m700/StaticMeshes", "skip": ["pu_scope_mesh"], "eye": (0, 44.5, 340.0),
             "muzzle": (0, 0, -748.2), "scope": "/Game/Imported/Guns/scope_lr/StaticMeshes", "mount": (0, 44.5, 256.0),
             "vfov": 44.0, "hip": ((0.20, -0.12, -0.36), (1.0, 8.0, -10.0))},
    "ar15": {"dir": "/Game/Imported/Guns/ar15/StaticMeshes", "skip": [], "eye": (0, 66.0, 280.5), "muzzle": (0, 0, -406.4),
             "scope": "/Game/Imported/Guns/scope_lpvo/StaticMeshes", "mount": (0, 66.0, 196.0), "vfov": 46.0,
             "hip": ((0.18, -0.09, -0.30), (1.0, 6.0, -8.0))},
    "m82": {"dir": "/Game/Imported/Guns/m82/StaticMeshes", "skip": [], "eye": (0, 68.0, 384.0), "muzzle": (0, 0, -737.0),
            "scope": "/Game/Imported/Guns/scope_lr/StaticMeshes", "mount": (0, 68.0, 300.0), "vfov": 50.0,
            "hip": ((0.085, -0.065, -0.01), (2.0, 7.0, -6.0))},
}


def gun_mm(p):        # Godot gun space mm -> UE gun-root local cm (X fwd, Y right, Z up)
    return V(-p[2] / 10.0, p[0] / 10.0, p[1] / 10.0)


def gcam(p):          # Godot camera space m -> UE camera local cm
    return V(-p[2] * 100.0, p[0] * 100.0, p[1] * 100.0)


def grot(e):          # Godot camera-space euler deg (x muzzle up, y muzzle left, z top rolled left) -> UE rotator
    return R(roll=-e[2], pitch=e[0], yaw=-e[1])


def vfov_to_h(v, aspect=16.0 / 9.0):
    return math.degrees(2.0 * math.atan(math.tan(math.radians(v) * 0.5) * aspect))


def meshes(d):
    out = []
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    for a in ar.get_assets_by_path(d, recursive=False):
        if str(a.asset_class_path.asset_name) == "StaticMesh":
            out.append(a.get_asset())
    return out


def mi_for(mat):
    if mat is None:
        return None
    n = mat.get_name()
    p = "/Game/BRWeapons/Materials/MI_Gun_" + n
    return eal.load_asset(p) if eal.does_asset_exist(p) else None


eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
unreal.SystemLibrary.execute_console_command(world, "r.TextureStreaming 0")
os.makedirs(OUT, exist_ok=True)


def spawn_gun(gid, root_xf):
    g = GUNS[gid]
    acts = []
    parts = [(m, unreal.Transform()) for m in meshes(g["dir"]) if m.get_name() not in g["skip"]]
    if g["scope"]:
        parts += [(m, unreal.Transform(gun_mm(g["mount"]), R(), V(1, 1, 1))) for m in meshes(g["scope"])]
    for m, local in parts:
        mesh_local = unreal.Transform(V(0, 0, 0), R(yaw=90.0), V(1, 1, 1)).multiply(local)
        w = mesh_local.multiply(root_xf)
        a = eas.spawn_actor_from_class(unreal.StaticMeshActor, w.translation, w.rotation.rotator())
        c = a.static_mesh_component
        c.set_mobility(unreal.ComponentMobility.MOVABLE)
        c.set_static_mesh(m)
        for k in range(len(m.static_materials)):
            mi = mi_for(m.get_material(k))
            if mi:
                c.set_material(k, mi)
        acts.append(a)
    return acts


EYE_Z = 162.0
cam_loc = V(-120.0, 0.0, EYE_Z)
cam_rot = R(pitch=-1.0, yaw=0.0, roll=0.0)
cam_xf = unreal.Transform(cam_loc, cam_rot, V(1, 1, 1))
shots = cfg.get("shots", ["p17:hip", "p17:ads", "m700:hip", "m700:ads", "p17:side", "m700:side"])
for s in shots:
    gid, pose = s.split(":")
    g = GUNS[gid]
    eye = gun_mm(g["eye"])
    if pose == "side":
        root = unreal.Transform(V(-120.0, 0.0, 140.0), R(), V(1, 1, 1))
        acts = spawn_gun(gid, root)
        span = 30.0 if gid == "p17" else 90.0
        loc = V(-120.0 - span * 0.15, span * 1.3, 140.0)
        ok = lib.capture_view(world, loc, R(yaw=-90.0), 40.0, RES[0], RES[1], FRAMES, "%s/preview_%s_side.png" % (OUT, gid))
    else:
        if pose == "hip":
            hp, hr = g["hip"]
            vr = grot(hr); vl = gcam(hp)
        else:
            vr = R(); vl = V(0, 0, 0)
        # gun root in camera space = (translate -eye) then V
        q = vr.quaternion()
        root_cam = unreal.Transform(vl + q.rotate_vector(V(-eye.x, -eye.y, -eye.z)), vr, V(1, 1, 1))
        root = root_cam.multiply(cam_xf)
        acts = spawn_gun(gid, root)
        mz = root.transform_location(gun_mm(g["muzzle"]))
        L("BRWPREV %s %s root=%s muzzle_world=%s" % (gid, pose, root.translation, mz))
        fov = vfov_to_h(g["vfov"] if pose == "hip" else (30.0 if g["scope"] else 52.0))
        ok = lib.capture_view(world, cam_loc, cam_rot, fov, RES[0], RES[1], FRAMES, "%s/preview_%s_%s.png" % (OUT, gid, pose))
    L("BRWPREV shot %s ok=%s" % (s, ok))
    for a in acts:
        a.destroy_actor()
L("BRWPREV DONE")
