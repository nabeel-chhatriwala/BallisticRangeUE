# HC-VIEWMODEL: offscreen framing sweep (shadow build; correct capture BRLookDevLibrary.capture_view_ex mode 1).
#   ue_scripts/viewmodel3/shadow.sh py ue_scripts/viewmodel3/frames.py 2400
# cfg (env VM3CFG, default frames_cfg.json):
#   {"tag": "f1", "tod": "19", "frames": 32, "res": [1600, 900], "spot": [x,y,z], "yaw": 0, "pitch": -1,
#    "variants": [{"name": "a", "gun": "ar15", "cvars": {"br.vm.Frame": 0, "br.vm.HipOfs": "...", "br.vm.FovOfs": 0}, "ads": 0,
#                  "reload": -1, "cycle": -1, "view": "fp"}]}
# The still uses the viewmodel's hip VFOV (GetHipVFovDeg) as the capture FOV (= what the first-person pass draws).
import json, math, os, unreal
L = unreal.log
V = unreal.Vector
R = unreal.Rotator
T = unreal.BRWeaponTestLibrary
HERE = "C:/Users/confido_employee/ue_scripts/viewmodel3"
cfg = json.load(open(HERE + "/" + os.environ.get("VM3CFG", "frames_cfg.json")))
OUT = cfg.get("out", "C:/Users/confido_employee/ue_shots/hc_viewmodel/off")
os.makedirs(OUT, exist_ok=True)
FR = int(cfg.get("frames", 32))
RES = cfg.get("res", [1600, 900])
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for c in ("r.TextureStreaming 0", "r.Streaming.FullyLoadUsedTextures 1", "r.Nanite.Streaming.ForceLoad 1"):
    unreal.SystemLibrary.execute_console_command(world, c)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
TOD = None
if hasattr(unreal, "BRTimeOfDay"):
    TOD = eas.spawn_actor_from_class(unreal.BRTimeOfDay, V(0, 0, 600), R(0, 0, 0))
    TOD.set_editor_property("look_dev", True)
    TOD.bind_targets()
    TOD.set_preset(TOD.find_preset(cfg.get("tod", "19")), True)


def hfov(v):
    return math.degrees(2 * math.atan(math.tan(math.radians(v) / 2) * RES[0] / RES[1]))


eye = V(*cfg.get("spot", [-120.0, 0.0, 162.0]))
DEF = {"br.vm.Frame": 1, "br.vm.HipOfs": "", "br.vm.FovOfs": 0, "br.vm.ShOfsR": "", "br.vm.ShOfsL": "", "br.vm.Arms": 1}
for v in cfg["variants"]:
    cv = dict(DEF)
    cv.update(cfg.get("cvars", {}))
    cv.update(v.get("cvars", {}))
    for k, val in cv.items():
        unreal.SystemLibrary.execute_console_command(world, '%s "%s"' % (k, val) if isinstance(val, str) else "%s %s" % (k, val))
    rot = R(pitch=v.get("pitch", cfg.get("pitch", -1.0)), yaw=v.get("yaw", cfg.get("yaw", 0.0)), roll=0.0)
    T.fx_clear(world)
    a = T.spawn_viewmodel_preview_ex(world, v.get("gun", "ar15"), eye, rot, v.get("ads", 0.0), -1.0, True,
                                     v.get("reload", -1.0), v.get("cycle", -1.0), False)
    vf = 46.0
    for c in a.get_components_by_class(unreal.BRViewmodelComponent):
        vf = c.get_hip_v_fov_deg()
    if v.get("ads", 0.0) > 0.5:
        vf = v.get("vfov", 34.0)
    path = "%s/%s_%s.png" % (OUT, cfg.get("tag", "f"), v["name"])
    ok = unreal.BRLookDevLibrary.capture_view_ex(world, eye, rot, hfov(vf), RES[0], RES[1], FR, path, 1)
    L("VM3 %s vfov %.1f ok=%s" % (path, vf, ok))
    a.destroy_actor()
L("VM3 DONE")
