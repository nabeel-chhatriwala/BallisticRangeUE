# Offscreen stills for the VEG2 work (terrain agent's RangeTerrainEditorLibrary.capture_view).
#   edit veg2/cap.json then: run.sh gpu capture_v2.py
# cap.json: {"shots": [...view names or {"name","eye","tgt","vfov"} godot coords...], "tod": null|hours, "res": [w,h],
#            "frames": n, "tag": "_x", "spawn": [{"mesh": path, "at": [gx, gy, gz], "yaw": deg, "scale": s}], "hide": [label prefixes],
#            "cvars": ["r.X 1", ...]}
import json, math, os, sys, time, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
from v2lib import L
HERE = "C:/Users/confido_employee/ue_scripts/env2"
SHOTS = "C:/Users/confido_employee/ue_shots/env2"
lib = unreal.RangeTerrainEditorLibrary
V = unreal.Vector
cfg = json.load(open(HERE + "/cap.json"))
VIEWS = {   # godot eye, godot target, vertical fov
    "bench": ((0, 1.25, 1.2), (0, 0.9, -200), 55.0),
    "standing": ((0, 1.62, 1.2), (0, 0.9, -200), 60.0),
    "veg_edge": ((0, 1.62, 1.2), (-60, 8, -250), 60.0),
    "forest": ((-120, 40, -300), (-300, 0, -600), 65.0),
    "conifers": ((240, 3, 35), (262, 6, 12), 70.0),
    "broadleaf": ((-70, 3, -40), (-87, 5, -62), 70.0),
    "shrubs": ((-8, 1.6, -128), (-12.5, 0.5, -137.5), 65.0),
    "lawn": ((2.0, 0.45, -2.2), (5.0, 0.0, -9.0), 60.0),
    "lawn_std": ((6.0, 1.62, -3.0), (12.0, 0.0, -14.0), 60.0),
    "meadow": ((30.0, 1.62, -30.0), (45.0, 0.0, -50.0), 60.0),
    "gravel": ((-1.0, 1.62, -2.0), (-3.0, 0.0, -8.0), 60.0),
    "aerial": ((40, 35, 40), (0, 0, -10), 60.0),
    "hills": ((0, 1.62, 1.2), (-300, 30, -900), 40.0),
    "scope800": ((0, 1.25, 1.2), (39.19, 1.4, -800), 2.5),
    # ENV2 views
    "g50": ((0, 1.62, 1.2), (8, 0, -50), 30.0),
    "g150": ((0, 1.62, 1.2), (20, 0, -150), 14.0),
    "g400": ((0, 1.62, 1.2), (45, 0, -400), 6.0),
    "drone_mid": ((25, 22, -30), (25, 0, -150), 60.0),
    "fence_r": ((30.5, 1.62, 8.0), (34.0, 0.2, -6.0), 60.0),
    "fl_left": ((2.0, 1.62, -2.6), (-12.0, 0.3, -4.0), 60.0),
    "fl_low": ((-1.5, 0.9, -2.2), (2.0, 0.0, -5.5), 65.0),
    "lane25": ((-2.0, 1.62, -12.0), (-5.0, 0.4, -26.0), 60.0),
    "berm_foot": ((-5.0, 1.62, -6.0), (-9.5, 0.6, -18.0), 60.0),
    "berm_top": ((-10.5, 4.3, -6.0), (-10.5, 2.4, -30.0), 60.0),
    "yard": ((10.0, 1.62, 16.0), (20.0, 0.3, 10.0), 60.0),
    "edge_near": ((-40, 1.62, -60), (-70, 4, -90), 60.0),
    "tree_close": ((-75, 1.7, -50), (-87, 4, -62), 60.0),
}
W, H = cfg.get("res", [1600, 900])
FRAMES = int(cfg.get("frames", 40))
TAG = cfg.get("tag", "")

unreal.EditorLoadingAndSavingUtils.load_map(cfg.get("map", "/Game/Maps/Range_Main"))
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor)
sun = [a for a in actors if a.get_actor_label() == "Sun"]


def g2u(x, y, z):
    return V(-z * 100.0, x * 100.0, y * 100.0)


def solar_rot(hours):
    lat = math.radians(45.0); dec = math.radians(18.0)
    Hh = math.radians(15.0 * (hours - 13.0))
    sel = math.sin(lat) * math.sin(dec) + math.cos(lat) * math.cos(dec) * math.cos(Hh)
    el = max(math.asin(sel), math.radians(0.6))
    az = math.atan2(-math.sin(Hh) * math.cos(dec), (math.sin(dec) - sel * math.sin(lat)) / math.cos(lat))
    gd = (math.sin(az) * math.cos(el), math.sin(el), -math.cos(az) * math.cos(el))
    f = (gd[2], -gd[0], -gd[1])
    return unreal.Rotator(0, math.degrees(math.asin(f[2])), math.degrees(math.atan2(f[1], f[0])))


hl = cfg.get("hide_levels", [])
for a in actors:
    lv = a.get_outer().get_outermost().get_name() if a.get_outer() else ""
    if any(lv.endswith(h) for h in hl) or a.get_actor_label() in cfg.get("hide_exact", []):
        a.set_actor_hidden_in_game(True)
        a.set_is_temporarily_hidden_in_editor(True)
        for c in a.get_components_by_class(unreal.PrimitiveComponent):
            c.set_visibility(False)
for pre in cfg.get("hide", []):
    for a in actors:
        if a.get_actor_label().startswith(pre):
            a.set_actor_hidden_in_game(True)
            a.set_is_temporarily_hidden_in_editor(True)
            for c in a.get_components_by_class(unreal.PrimitiveComponent):
                c.set_visibility(False)
for sp in cfg.get("spawn", []):
    sm = unreal.load_asset(sp["mesh"])
    a = eas.spawn_actor_from_class(unreal.StaticMeshActor, g2u(*sp["at"]), unreal.Rotator(0, 0, sp.get("yaw", 90.0)))
    a.static_mesh_component.set_mobility(unreal.ComponentMobility.MOVABLE)
    a.static_mesh_component.set_static_mesh(sm)
    s = sp.get("scale", 1.0)
    a.set_actor_scale3d(V(s, s, s))
    L("ECAP spawned %s" % sp["mesh"])
for lg_ in cfg.get("lgt_empty", []):     # in-memory: drop all varieties of these grass types (A/B, not saved)
    o_ = unreal.load_asset("/Game/Range/Content/Veg2/Grass/LGT_V2_" + lg_)
    o_.set_editor_property("grass_varieties", [])
for mo in cfg.get("mi_vec", []):       # in-memory MI overrides for A/B (not saved): [mi path, param, [r,g,b,a]]
    mi_ = unreal.load_asset(mo[0])
    unreal.MaterialEditingLibrary.set_material_instance_vector_parameter_value(mi_, mo[1], unreal.LinearColor(*mo[2]))
    unreal.MaterialEditingLibrary.update_material_instance(mi_)
for mo in cfg.get("mi_scalar", []):    # in-memory MI scalar overrides for A/B: [mi path, param, value]
    mi_ = unreal.load_asset(mo[0])
    unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(mi_, mo[1], mo[2])
    unreal.MaterialEditingLibrary.update_material_instance(mi_)
for cv in ["r.TextureStreaming 0"] + cfg.get("cvars", []):
    unreal.SystemLibrary.execute_console_command(world, cv)
if cfg.get("tod") is not None and sun:
    sun[0].set_actor_rotation(solar_rot(cfg["tod"]), False)
os.makedirs(SHOTS, exist_ok=True)
if hasattr(unreal, "RangeVegLibrary") and cfg.get("grass", True):
    # Config/DefaultDeviceProfiles.ini sets runtime grass-map generation (needed by -game); editor captures need the
    # editor-built maps instead (with runtime generation on, RegenerateGrass finds no grass data -> 0 instances)
    unreal.SystemLibrary.execute_console_command(world, "grass.GrassMap.UseRuntimeGeneration 0")
    t0 = time.time()
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()      # landscape shaders must exist or grass maps stay pending
    unreal.RangeVegLibrary.build_grass_maps(world)
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    unreal.RangeVegLibrary.build_grass_maps(world)
    L("ECAP grass maps built %.1fs" % (time.time() - t0))
for sh in cfg.get("shots", ["bench"]):
    if isinstance(sh, dict):
        name, eye, tgt, vfov = sh["name"], sh["eye"], sh["tgt"], sh.get("vfov", 60.0)
    else:
        name = sh
        eye, tgt, vfov = VIEWS[sh]
    e = g2u(*eye); t = g2u(*tgt)
    rot = unreal.MathLibrary.make_rot_from_x(t - e)
    hfov = math.degrees(2 * math.atan(math.tan(math.radians(vfov) / 2) * W / H))
    path = "%s/%s%s.png" % (SHOTS, name, TAG)
    t0 = time.time()
    if hasattr(unreal, "RangeVegLibrary") and cfg.get("grass", True):
        ng = unreal.RangeVegLibrary.regenerate_grass_around(world, [e], True)
        L("ECAP grass around %s: %d instances (%.1fs)" % (name, ng, time.time() - t0))
    ok = lib.capture_view(world, e, rot, hfov, W, H, FRAMES, path)
    if hasattr(unreal, "RangeVegLibrary"):
        L("ECAP grass after %s: %d" % (name, unreal.RangeVegLibrary.count_grass_instances(world)))
    L("ECAP %s ok=%s %.1fs" % (path, ok, time.time() - t0))
if cfg.get("grass_debug", False) and hasattr(unreal, "RangeVegLibrary"):
    L("ECAP gdesc %s" % unreal.RangeVegLibrary.describe_grass(world))
if False:
    for lp in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.LandscapeProxy):
        try:
            fcs = lp.get_editor_property("foliage_components")
        except Exception as ex:
            L("ECAP gdbg %s no foliage_components (%s)" % (lp.get_actor_label(), ex)); fcs = []
        L("ECAP gdbg %s loc=%s scale=%s comps=%d" % (lp.get_actor_label(), lp.get_actor_location(), lp.get_actor_scale3d(), len(fcs)))
        for c in list(fcs)[:400]:
            n = c.get_instance_count()
            if n == 0:
                continue
            zs = []
            for i in range(0, n, max(1, n // 20)):
                zs.append(c.get_instance_transform(i, True).translation.z)
            L("ECAP gdbg  %s %s n=%d z=%s" % (c.get_name(), c.static_mesh.get_name() if c.static_mesh else None, n, [int(z) for z in zs[:8]]))
if cfg.get("grass_stats", True):
    tot = {}
    for lp in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.LandscapeProxy):
        for c in lp.get_components_by_class(unreal.InstancedStaticMeshComponent):
            sm = c.static_mesh
            k = sm.get_name() if sm else "?"
            tot[k] = tot.get(k, 0) + c.get_instance_count()
    L("ECAP grass instances %s total=%d" % (sorted(tot.items()), sum(tot.values())))
L("ECAP DONE")
