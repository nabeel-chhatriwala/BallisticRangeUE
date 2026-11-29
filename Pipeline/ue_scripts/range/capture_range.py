# Offscreen stills of Range_Main (+ my sublevels) via the terrain agent's RangeTerrainEditorLibrary.capture_view.
#   ue-py-gpu capture_range.py     config: ue_scripts/range/capture_cfg.json {"shots": [...], "tods": [..], "res": [w,h], "tag": ""}
import json, math, os, unreal
HERE = "C:/Users/confido_employee/ue_scripts/range"
OUT = "C:/Users/confido_employee/ue_shots/range"
L = unreal.log
lib = unreal.RangeTerrainEditorLibrary
V = unreal.Vector
cfg = json.load(open(HERE + "/capture_cfg.json")) if os.path.exists(HERE + "/capture_cfg.json") else {}
VIEWS = {   # godot eye, godot target, vertical fov
    "bench": ((0, 1.25, 1.2), (0, 0.9, -200), 55.0),
    "shed": ((-6, 1.7, -9), (0, 1.5, 3), 70.0),
    "shed_in": ((-9, 1.6, 5.5), (4, 1.0, 0), 75.0),
    "steel7": ((-1.5, 1.4, -3.5), (-2.98, 1.0, -7.0), 50.0),
    "targets25": ((0, 1.5, -18), (-3, 1.0, -25), 50.0),
    "paper100": ((2, 1.6, -95), (-1.8, 1.2, -100), 45.0),
    "yard": ((8, 6, 2), (22, 0.5, 12), 65.0),
    "aerial": ((40, 35, 40), (0, 0, -10), 60.0),
    "flags": ((5, 2.5, -80), (12.8, 3, -100), 50.0),
    "scope800": ((0, 1.25, 1.2), (39.19, 1.4, -800), 2.5),
    "veg_edge": ((0, 1.62, 1.2), (-60, 8, -250), 60.0),
    "forest": ((-120, 40, -300), (-300, 0, -600), 65.0),
    "conifers": ((240, 3, 35), (262, 6, 12), 70.0),
    "broadleaf": ((-70, 3, -40), (-87, 5, -62), 70.0),
    "shrubs": ((-8, 1.6, -128), (-12.5, 0.5, -137.5), 65.0),
    "lawn": ((2.0, 0.45, -2.2), (5.0, 0.0, -9.0), 60.0),
}
SHOTS = [s for s in cfg.get("shots", ["bench", "shed", "steel7", "targets25", "yard", "aerial"]) if s in VIEWS]
TODS = cfg.get("tods", [14.0])
W, H = cfg.get("res", [1600, 900])
FRAMES = int(cfg.get("frames", 32))
TAG = cfg.get("tag", "")

unreal.EditorLoadingAndSavingUtils.load_map(cfg.get("map", "/Game/Maps/Range_Main"))
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
levels = unreal.EditorLevelUtils.get_levels(world)
L("BRCAP levels %s" % [l.get_path_name() for l in levels])
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
sun = [a for a in actors if a.get_actor_label() == "Sun"]


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


def solar_rot(hours):
    lat = math.radians(45.0); dec = math.radians(18.0)
    Hh = math.radians(15.0 * (hours - 13.0))
    sel = math.sin(lat) * math.sin(dec) + math.cos(lat) * math.cos(dec) * math.cos(Hh)
    el = math.asin(sel)
    az = math.atan2(-math.sin(Hh) * math.cos(dec), (math.sin(dec) - sel * math.sin(lat)) / math.cos(lat))
    el = max(el, math.radians(0.6))
    gd = (math.sin(az) * math.cos(el), math.sin(el), -math.cos(az) * math.cos(el))
    f = (gd[2], -gd[0], -gd[1])
    return unreal.Rotator(0, math.degrees(math.asin(f[2])), math.degrees(math.atan2(f[1], f[0])))


unreal.SystemLibrary.execute_console_command(world, "r.TextureStreaming 0")   # full-res mips in short offscreen captures
os.makedirs(OUT, exist_ok=True)
for tod in TODS:
    if sun:
        sun[0].set_actor_rotation(solar_rot(tod), False)
    for name in SHOTS:
        eye, tgt, vfov = VIEWS[name]
        e = g2u(*eye); t = g2u(*tgt)
        rot = unreal.MathLibrary.make_rot_from_x(t - e)
        hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
        path = "%s/%s_t%s%s.png" % (OUT, name, ("%.1f" % tod).replace(".", "p"), TAG)
        ok = lib.capture_view(world, e, rot, hfov, W, H, FRAMES, path)
        L("BRCAP %s ok=%s" % (path, ok))
L("BRCAP DONE")
