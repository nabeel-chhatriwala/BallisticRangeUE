# Re-runnable: adds Range_Structures / Range_Veg / Range_Detail to /Game/Maps/Range_Main as always-loaded streaming sublevels
# (the terrain agent's `level` step recreates Range_Main, so run this again afterwards).  ue-py add_sublevels.py
import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MAIN = "/Game/Maps/Range_Main"
SUBS = ["/Game/Maps/Range_Structures", "/Game/Maps/Range_Veg", "/Game/Maps/Range_Detail", "/Game/Maps/Range_W3Hero",
        "/Game/Maps/Range_Clutter"]   # Range_Detail: ENV2 agent; Range_W3Hero: WORLD3 agent (berm boulders); Range_Clutter: HC-CLUTTER agent (debris / decals)
unreal.EditorLoadingAndSavingUtils.load_map(MAIN)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
have = set()
unreal.GameplayStatics.flush_level_streaming(world)
for lv in unreal.EditorLevelUtils.get_levels(world):
    have.add(lv.get_outermost().get_name())
L("BRSUB existing streaming levels: %s" % sorted(have))
changed = False
for s in SUBS:
    if s in have:
        L("BRSUB already present %s" % s); continue
    if not eal.does_asset_exist(s):
        L("BRSUB skip (no asset) %s" % s); continue
    ls = unreal.EditorLevelUtils.add_level_to_world(world, s, unreal.LevelStreamingAlwaysLoaded)
    L("BRSUB added %s -> %s" % (s, ls))
    changed = True
if changed:
    unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).set_current_level_by_name("Range_Main")
    ok = unreal.EditorLoadingAndSavingUtils.save_map(world, MAIN)
    L("BRSUB saved %s ok=%s" % (MAIN, ok))
L("BRSUB DONE")
