# WORLD3 offscreen stills with the CORRECT capture (BRLookDevLibrary.capture_view_ex mode 1, no double sRGB).
#   cap.json: {"shots": [view names | {"name","eye","tgt","vfov"}], "res": [w,h], "frames": n, "tag": "_x", "tod": null|hours,
#              "grass": true, "cvars": [...], "hide": [label prefixes], "mi_scalar": [[mi, param, v]], "map": "/Game/Maps/Range_Main"}
import json, math, os, sys, time, unreal
L = unreal.log
HERE = "C:/Users/confido_employee/ue_scripts/world3"
SHOTS = "C:/Users/confido_employee/ue_shots/world3"
V = unreal.Vector
_a = json.load(open(HERE + "/_args.json")) if os.path.exists(HERE + "/_args.json") else {}
cfg = json.load(open(HERE + "/" + _a.get("cap", "cap.json")))
VIEWS = {   # godot eye, godot target, vertical fov
    "bench": ((0, 1.25, 1.2), (0, 0.9, -200), 55.0),
    "standing": ((0, 1.62, 1.2), (0, 0.9, -200), 60.0),
    "shed_in": ((-8.0, 1.7, 6.5), (4.0, 2.5, -1.0), 70.0),
    "slab": ((-4.0, 1.7, 4.0), (-1.0, 0.0, 0.0), 60.0),
    "bench_cl": ((-4.3, 1.5, 1.5), (-3.0, 0.75, -0.1), 55.0),
    "tgt7": ((-1.0, 1.5, -4.0), (-2.98, 1.0, -7.0), 50.0),
    "tgt25": ((-4.0, 1.6, -21.0), (-5.8, 0.9, -25.0), 50.0),
    "backstop": ((-2.5, 1.7, -23.0), (-4.2, 1.2, -28.4), 55.0),
    "yard": ((16.5, 1.7, 4.5), (23.0, 1.0, 12.0), 60.0),
    "container_dr": ((26.5, 1.7, -56.5), (31.5, 1.2, -63.0), 60.0),
    "shed_ext": ((-21.0, 2.0, 13.0), (-6.0, 2.0, 3.0), 60.0),
    "gravel": ((-1.0, 1.62, -2.0), (-3.0, 0.0, -8.0), 60.0),
    "ground_lo": ((-1.5, 0.9, -2.2), (2.0, 0.0, -5.5), 65.0),
    "lawn_std": ((6.0, 1.62, -3.0), (12.0, 0.0, -14.0), 60.0),
    "g50": ((0, 1.62, 1.2), (8, 0, -50), 30.0),
    "g150": ((0, 1.62, 1.2), (20, 0, -150), 14.0),
    "drone_mid": ((25, 22, -30), (25, 0, -150), 60.0),
    "berm_foot": ((-5.0, 1.62, -6.0), (-9.5, 0.6, -18.0), 60.0),
    "track": ((24.0, 1.62, 0.0), (27.5, 0.0, -14.0), 60.0),
    "fence_r": ((30.5, 1.62, 8.0), (34.0, 0.2, -6.0), 60.0),
}
W, H = cfg.get("res", [1280, 720])
FRAMES = int(cfg.get("frames", 40))
TAG = cfg.get("tag", "")
unreal.EditorLoadingAndSavingUtils.load_map(cfg.get("map", "/Game/Maps/Range_Main"))
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


for pre in cfg.get("hide", []):
    for a in actors:
        if a.get_actor_label().startswith(pre):
            a.set_actor_hidden_in_game(True); a.set_is_temporarily_hidden_in_editor(True)
            for c in a.get_components_by_class(unreal.PrimitiveComponent):
                c.set_visibility(False)
for mo in cfg.get("mi_scalar", []):
    mi_ = unreal.load_asset(mo[0])
    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(mi_, mo[1], mo[2])
    unreal.MaterialEditingLibrary.update_material_instance(mi_)
for cv in ["r.TextureStreaming 0"] + cfg.get("cvars", []):
    unreal.SystemLibrary.execute_console_command(world, cv)
os.makedirs(SHOTS, exist_ok=True)
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
if hasattr(unreal, "RangeVegLibrary") and cfg.get("grass", True):
    unreal.SystemLibrary.execute_console_command(world, "grass.GrassMap.UseRuntimeGeneration 0")
    unreal.RangeVegLibrary.build_grass_maps(world)
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    unreal.RangeVegLibrary.build_grass_maps(world)
only = _a.get("shots")
for sh in cfg.get("shots", ["bench"]):
    if isinstance(sh, dict):
        name, eye, tgt, vfov = sh["name"], sh["eye"], sh["tgt"], sh.get("vfov", 60.0)
    else:
        name = sh; eye, tgt, vfov = VIEWS[sh]
    if only and name not in only.split(","):
        continue
    e = g2u(*eye); t = g2u(*tgt)
    rot = unreal.MathLibrary.make_rot_from_x(t - e)
    hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
    path = "%s/%s%s.png" % (SHOTS, name, TAG)
    t0 = time.time()
    if hasattr(unreal, "RangeVegLibrary") and cfg.get("grass", True):
        unreal.RangeVegLibrary.regenerate_grass_around(world, [e], True)
    ok = unreal.BRLookDevLibrary.capture_view_ex(world, e, rot, hfov, W, H, FRAMES, path, 1)
    L("W3CAP %s ok=%s %.1fs" % (path, ok, time.time() - t0))
L("W3CAP DONE")
