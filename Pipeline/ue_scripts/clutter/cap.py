# CLUTTER offscreen stills, CORRECT capture (BRLookDevLibrary.capture_view_ex mode 1).  run.sh gpu cap.py  (CARGS: cap json, tag, ab)
#   cap json: {"shots": [view | {"name","eye","tgt","vfov"}], "res": [w,h], "frames": n}
#   CARGS: {"cap": "cap_bench.json", "tag": "_i01", "ab": true -> also renders each shot with all Clutter_* actors hidden (tag _off)}
import json, math, os, sys, time, unreal
L = unreal.log
HERE = "C:/Users/confido_employee/ue_scripts/clutter"
SHOTS = "C:/Users/confido_employee/ue_shots/hc_clutter"
V = unreal.Vector
_a = json.load(open(HERE + "/_args.json")) if os.path.exists(HERE + "/_args.json") else {}
cfg = json.load(open(HERE + "/" + _a.get("cap", "cap_bench.json")))
VIEWS = json.load(open(HERE + "/views.json"))
W, H = cfg.get("res", [1920, 1080])
FRAMES = int(_a.get("frames", cfg.get("frames", 40)))
TAG = _a.get("tag", cfg.get("tag", ""))
unreal.EditorLoadingAndSavingUtils.load_map(cfg.get("map", "/Game/Maps/Range_Main"))
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


def set_hidden(prefixes, hide):
    n = 0
    for a in actors:
        lab = a.get_actor_label()
        if any(lab.startswith(p) for p in prefixes):
            a.set_actor_hidden_in_game(hide); a.set_is_temporarily_hidden_in_editor(hide)
            for c in a.get_components_by_class(unreal.SceneComponent):
                try:
                    c.set_visibility(not hide)
                except Exception:
                    pass
            n += 1
    return n


set_hidden(cfg.get("hide", []) + _a.get("hide", []), True)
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
AB = bool(_a.get("ab"))
WARM = int(_a.get("warm", 16 if AB else 0))
for sh in cfg.get("shots", ["bench"]):
    if isinstance(sh, dict):
        name, eye, tgt, vfov = sh["name"], sh["eye"], sh["tgt"], sh.get("vfov", 60.0)
    else:
        name = sh; eye, tgt, vfov = VIEWS[sh]
    if only and name not in only:
        continue
    e = g2u(*eye); t = g2u(*tgt)
    rot = unreal.MathLibrary.make_rot_from_x(t - e)
    hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
    if hasattr(unreal, "RangeVegLibrary") and cfg.get("grass", True):
        unreal.RangeVegLibrary.regenerate_grass_around(world, [e], True)
    # per shot: warm-up (same view, discarded) -> ON -> (ab) OFF with Clutter_*/CltDecal_* hidden: both passes see the same history
    if WARM:
        unreal.BRLookDevLibrary.capture_view_ex(world, e, rot, hfov, W, H, WARM, "%s/_warm.png" % SHOTS, 1)
    VAR = [("", None)] + ([("_off", ["Clutter_", "CltDecal_"])] if AB else []) + [(v[0], v[1]) for v in _a.get("variants", [])]
    for ptag, hide in VAR:
        if hide:
            set_hidden(hide, True)
        t0 = time.time()
        path = "%s/%s%s%s.png" % (SHOTS, name, TAG, ptag)
        ok = unreal.BRLookDevLibrary.capture_view_ex(world, e, rot, hfov, W, H, FRAMES, path, 1)
        L("CLTCAP %s ok=%s %.1fs" % (path, ok, time.time() - t0))
        if hide:
            set_hidden(hide, False)
L("CLTCAP DONE")
