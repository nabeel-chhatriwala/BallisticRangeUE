# W14 ACADEMY step 2b (ue-py-gpu): the level skeleton.
#   - every Academy sublevel exists (created empty when missing; content of the others is kept)
#   - Academy_Terrain (rebuilt): far landscape (2 m, 2268 m square, holes under the near one) + near landscape (0.25 m, Range_Main's
#     near frame) with the Academy dig-capable landscape MIs
#   - Campaign_Academy (persistent, rebuilt): 4 always-loaded sublevels + 3 light sublevels (Blueprint streaming, not initially
#     loaded / visible), PlayerStarts BRPost_R0 (+ actor tags Bench, BRPost_R0), BRPost_P1, BRPost_P5, all facing +X. No lights.
import json, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/academy/ue")
import acalib as K
import layout as LY
import unreal
from acalib import L, V, R, eal, eas, les

for s in K.SUBLEVELS:
    if not eal.does_asset_exist(K.MAPDIR + "/" + s):
        K.open_level(s)
        K.save_level(s)

# ------------------------------------------------------------------------------------------------ terrain
w = K.open_level("Academy_Terrain", fresh=True)
meta = json.load(open(K.DATA + "/meta.json"))
T = K.ASSETS + "/Terrain"
m_land = K.load(T + "/MI_M_BRTerrain_Landscape_Academy")
m_hole = K.load(T + "/MI_M_BRTerrain_LandscapeHole_Academy")
assert m_land and m_hole, "run build_terrain_assets.py first"
lib = unreal.RangeTerrainEditorLibrary
fm, nm = meta["far"], meta["near"]
far = lib.create_landscape_from_raw(w, K.DATA + "/" + fm["file"], fm["size"], fm["sections"], fm["quads"], V(*fm["location_cm"]),
                                    V(*fm["scale"]), m_land, m_hole, K.DATA + "/" + fm["holes"], "Landscape_AcademyFar")
near = lib.create_landscape_from_raw(w, K.DATA + "/" + nm["file"], nm["size"], nm["sections"], nm["quads"], V(*nm["location_cm"]),
                                     V(*nm["scale"]), m_land, None, "", "Landscape_AcademyNear")
assert far and near, "landscape creation failed"
for a in (far, near):
    K.tagged(a, a.get_actor_label(), "Terrain")
near.set_editor_property("lod0_screen_size", 2.0)
near.set_editor_property("lod0_distribution_setting", 3.0)
near.set_editor_property("lod_distribution_setting", 3.0)
far.set_editor_property("lod0_screen_size", 1.0)
far.set_editor_property("lod0_distribution_setting", 1.75)
far.set_editor_property("lod_distribution_setting", 2.0)
for a in (far, near):
    L("ACA landscape %s up_to_date=%s" % (a.get_actor_label(), lib.force_landscape_update(a)))
try:
    L("ACA landscapes: %s" % unreal.RangeEnv2Library.describe_landscapes(w))
except Exception as ex:
    L("ACA describe_landscapes: %s" % ex)
K.save_level("Academy_Terrain")

# ------------------------------------------------------------------------------------------------ persistent
pw = K.open_level("Campaign_Academy", fresh=True)
for s in K.SUBLEVELS:
    cls = unreal.LevelStreamingAlwaysLoaded if s in K.ALWAYS else unreal.LevelStreamingDynamic
    ls = unreal.EditorLevelUtils.add_level_to_world(pw, K.MAPDIR + "/" + s, cls)
    if s not in K.ALWAYS and ls:
        for prop, val in (("initially_loaded", False), ("initially_visible", False)):
            try:
                ls.set_editor_property(prop, val)
            except Exception as ex:
                L("ACA %s.%s: %s" % (s, prop, ex))
        try:
            unreal.EditorLevelUtils.set_level_visibility(ls.get_loaded_level(), False, False)
        except Exception as ex:
            L("ACA hide %s: %s" % (s, ex))
    L("ACA sublevel %s -> %s" % (s, ls))
les.set_current_level_by_name("Campaign_Academy")
for pid, (x, y) in LY.POSTS.items():
    z = K.gz(x, y) + (LY.SHED["slab_top"] if pid == "R0" else 0.0)
    ps = eas.spawn_actor_from_class(unreal.PlayerStart, K.cm(x, y, z + 1.0), R(0, 0, 0))
    ps.set_editor_property("player_start_tag", "BRPost_" + pid)
    ps.tags = ["Bench", "BRPost_" + pid] if pid == "R0" else ["BRPost_" + pid]
    ps.set_actor_label("PlayerStart_" + pid)
    ps.set_folder_path("Posts")
    L("ACA post %s at %s level %s" % (pid, ps.get_actor_location(), ps.get_level().get_outer().get_name()))
ws = pw.get_world_settings()
try:
    ws.set_editor_property("kill_z", -10000.0)
except Exception as ex:
    L("ACA kill_z: %s" % ex)
K.save_level("Campaign_Academy")
L("ACA_LEVELS_DONE")
