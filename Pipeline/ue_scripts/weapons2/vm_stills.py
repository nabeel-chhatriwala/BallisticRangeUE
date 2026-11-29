# Offscreen viewmodel stills (weapons agent round 2). Run on the SHADOW project (needs the weapons C++):
#   ue_scripts/weapons/shadow_py.sh ue_scripts/weapons2/vm_stills.py
# cfg: ue_scripts/weapons2/stills_cfg.json {"tag": "...", "shots": [[gun, ads, vfov, fire_age, view], ...], "frames": 24}
#   view: "fp" = first-person camera, "insp" = close 3/4 inspection camera looking at the gun from the right
import json, math, os, unreal
L = unreal.log
V = unreal.Vector
R = unreal.Rotator
T = unreal.BRWeaponTestLibrary
cap = unreal.RangeTerrainEditorLibrary
OUT = "C:/Users/confido_employee/ue_shots/weapons2"
HERE = "C:/Users/confido_employee/ue_scripts/weapons2"
cfg = json.load(open(HERE + "/stills_cfg.json"))
FR = int(cfg.get("frames", 24))
RES = cfg.get("res", [1280, 720])
TAG = cfg.get("tag", "v")
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
unreal.SystemLibrary.execute_console_command(world, "r.TextureStreaming 0")
os.makedirs(OUT, exist_ok=True)
EYE = V(-120.0, 0.0, 162.0)
cam_rot = R(pitch=-1.0, yaw=0.0, roll=0.0)


def hfov(v):
    return math.degrees(2 * math.atan(math.tan(math.radians(v) / 2) * 16.0 / 9.0))


for row in cfg["shots"]:
    gid, ads, vf, fire, view = row[:5]
    rel = row[5] if len(row) > 5 else -1.0
    cyc = row[6] if len(row) > 6 else -1.0
    fx = bool(row[7]) if len(row) > 7 else False
    T.fx_clear(world)
    a = T.spawn_viewmodel_preview_ex(world, gid, EYE, cam_rot, ads, fire, not view.endswith('na'), rel, cyc, fx)
    tag = "%s_%s_%s%s" % (TAG, gid, view, ("_ads" if ads > 0.9 else "") + ("_fire%02d" % int(fire * 100) if fire >= 0 else "") +
                          ("_rel%03d" % int(rel * 100) if rel >= 0 else "") + ("_cyc%03d" % int(cyc * 100) if cyc >= 0 else ""))
    if view == "fp":
        loc, rot, fov = EYE, cam_rot, hfov(vf)
    elif view.startswith("side") or view.startswith("top") or view.startswith("back"):
        # third-person look at the whole rig (arms + gun) from the right / above / behind-right
        d = {"side": V(30.0, 150.0, 5.0), "top": V(40.0, 30.0, 140.0), "back": V(-80.0, 70.0, 40.0)}[view.rstrip("na")]
        tgt = EYE + V(40.0, 5.0, -15.0)
        loc = tgt + d
        rot = T.aim_at(loc, tgt)
        fov = 60.0
    else:
        # inspection: from the shooter's right, slightly above and forward, looking back-left at the action
        tg = cfg.get("insp_t", {}).get(gid, [45.0, 12.0, -22.0])
        d = cfg.get("insp_d", {}).get(view, [-8.0, 38.0, 14.0])
        tgt = EYE + V(tg[0], tg[1], tg[2])
        loc = tgt + V(d[0], d[1], d[2])
        rot = T.aim_at(loc, tgt)
        fov = vf
    ok = cap.capture_view(world, loc, rot, fov, RES[0], RES[1], FR, "%s/%s.png" % (OUT, tag))
    L("BRWS %s ok=%s" % (tag, ok))
    if a:
        a.destroy_actor()
L("BRWS DONE")
