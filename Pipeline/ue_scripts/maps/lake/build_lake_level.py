# W14 LAKE step 3 (ue-py-gpu): /Game/Maps/Campaign/Lake/Campaign_Lake (persistent) + Lake_Terrain (both landscapes) and the
# empty Lake_Structures / Lake_Veg / Lake_Clutter / Lake_Light_afternoon sublevels the later steps fill.
# Re-runnable: existing sublevels are emptied (deleting a loaded, referenced world leaves its package behind), the persistent
# level is kept (its posts are respawned, missing sublevels added).
import os, sys, time
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/lake")
import importlib, lakelib
importlib.reload(lakelib)
from lakelib import *

les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
lib = unreal.RangeTerrainEditorLibrary
KEEP = ('WorldSettings', 'Brush', 'DefaultPhysicsVolume', 'LevelBounds', 'GameplayDebuggerPlayerManager', 'AbstractNavData')
ONLY = os.environ.get("LAKE_LEVEL_ONLY", "")
_sf = HERE + "/out/level_steps.txt"
STEPS = (open(_sf).read().strip() if os.path.exists(_sf) else "terrain,empties,persist").split(",")
L("LAKE level steps %s" % STEPS)


def world():
    return ues.get_editor_world()


def save_map(path):
    for i in range(10):
        if unreal.EditorLoadingAndSavingUtils.save_map(world(), path):
            L("LAKE saved %s" % path)
            return
        L("LAKE save retry %d %s" % (i, path)); time.sleep(5)
    raise RuntimeError("save failed " + path)


def fresh(path):
    if eal.does_asset_exist(path):
        assert unreal.EditorLoadingAndSavingUtils.load_map(path), path
        n = 0
        for a in unreal.GameplayStatics.get_all_actors_of_class(world(), unreal.Actor):
            if a.get_class().get_name() in KEEP:
                continue
            eas.destroy_actor(a); n += 1
        L("LAKE emptied %s (%d actors)" % (path, n))
    else:
        assert les.new_level(path, False), path
    return world()


ensure_dir(MAPS)
M = meta()
# ================================================================ Lake_Terrain
if "terrain" in STEPS:
    w = fresh(SUB["Terrain"])
    mi_near = unreal.load_asset(TERR + "/MI_M_BRTerrain_Landscape_Lake_Near")
    mi_far = unreal.load_asset(TERR + "/MI_M_BRTerrain_Landscape_Lake_Far")
    assert mi_near and mi_far
    lands = {}
    for key, mat, lab in (("near", mi_near, "Landscape_LakeNear"), ("far", mi_far, "Landscape_LakeFar")):
        d = M[key]
        ls = lib.create_landscape_from_raw(w, DATA + "/" + d["file"], d["size"], d["sections"], d["quads"], V(*d["location_cm"]),
                                           V(*d["scale"]), mat, None, "", lab)
        assert ls, key
        ls.set_folder_path("Terrain")
        lands[key] = ls
    # the near (0.25 m) landscape keeps full detail further out (as Range_Main's Landscape_RangeNear)
    n = lands["near"]
    for prop, v in (("lod0_screen_size", 2.0), ("lod0_distribution_setting", 3.0), ("lod_distribution_setting", 3.0)):
        try:
            n.set_editor_property(prop, v)
        except Exception as ex:
            L("LAKE near %s: %s" % (prop, ex))
    # far: a bit more detail at range (the far shore is scope-viewed at 350-550 m)
    f_ = lands["far"]
    for prop, v in (("lod0_distribution_setting", 1.75), ("lod_distribution_setting", 2.0)):
        try:
            f_.set_editor_property(prop, v)
        except Exception as ex:
            L("LAKE far %s: %s" % (prop, ex))
    for ls in lands.values():
        L("LAKE landscape %s up_to_date=%s" % (ls.get_actor_label(), lib.force_landscape_update(ls)))
    save_map(SUB["Terrain"])

# ================================================================ empty sublevels (filled by the later steps)
if "empties" in STEPS:
    for k in ("Structures", "Veg", "Clutter", "Light_afternoon"):
        if not eal.does_asset_exist(SUB[k]):
            assert les.new_level(SUB[k], False), SUB[k]
            save_map(SUB[k])

# ================================================================ persistent
if "persist" in STEPS:
    ALWAYS = ("Terrain", "Structures", "Veg", "Clutter")
    if eal.does_asset_exist(PERSIST):
        assert unreal.EditorLoadingAndSavingUtils.load_map(PERSIST), PERSIST
        pw = world()
        for a in unreal.GameplayStatics.get_all_actors_of_class(pw, unreal.PlayerStart):
            eas.destroy_actor(a)
    else:
        assert les.new_level(PERSIST, False), PERSIST
        pw = world()
    for k in ("Terrain", "Structures", "Veg", "Clutter", "Light_afternoon"):
        nm = "Lake_" + k
        ls = unreal.GameplayStatics.get_streaming_level(pw, nm)
        if not ls:
            cls = unreal.LevelStreamingAlwaysLoaded if k in ALWAYS else unreal.LevelStreamingDynamic
            ls = unreal.EditorLevelUtils.add_level_to_world(pw, SUB[k], cls)
        assert ls, nm
        if k not in ALWAYS:
            for prop in ("initially_loaded", "initially_visible"):
                try:
                    ls.set_editor_property(prop, False)
                except Exception as ex:
                    L("LAKE %s.%s: %s" % (nm, prop, ex))
        L("LAKE sublevel %s -> %s" % (nm, ls.get_class().get_name()))
    les.set_current_level_by_name("Campaign_Lake")
    px, py, pz = Lo.POST
    ps = eas.spawn_actor_from_class(unreal.PlayerStart, V(px * 100.0, py * 100.0, pz * 100.0 + 100.0), R(0, 0, 0))
    ps.set_editor_property("player_start_tag", "BRPost_L0")
    ps.tags = ["Bench", "BRPost_L0"]
    ps.set_actor_label("PlayerStart_L0")
    ps.set_folder_path("Posts")
    L("LAKE post L0 at %s level %s" % (ps.get_actor_location(), ps.get_level().get_outer().get_name()))
    try:
        pw.get_world_settings().set_editor_property("kill_z", -5000.0)
    except Exception as ex:
        L("LAKE kill_z: %s" % ex)
    save_map(PERSIST)
L("LAKE_LEVEL_DONE")
