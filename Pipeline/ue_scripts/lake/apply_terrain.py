# LAKE: write the carved lake basin (out/carve_*.r16 from carve.py) into the landscapes of /Game/Maps/Range_Terrain,
# rebuild the near landscape's Nanite mesh and save Range_Terrain. Shadow project only (lk.sh gpu apply_terrain.py).
import unreal, json
OUT = 'C:/Users/confido_employee/ue_scripts/lake/out'
cfg = json.load(open(OUT + '/carve.json'))
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
lib = unreal.BRLakeEditorLibrary
nx1, ny1, nx2, ny2 = cfg['near_rect']
mx1, my1, mx2, my2 = cfg['main_rect']
ok1 = lib.set_landscape_heights_region(world, 'Landscape_RangeNear', OUT + '/carve_near.r16', nx1, ny1, nx2, ny2)
ok2 = lib.set_landscape_heights_region(world, 'Landscape_Range', OUT + '/carve_main.r16', mx1, my1, mx2, my2)
unreal.log('LAKE terrain set near=%s main=%s' % (ok1, ok2))
n = unreal.RangeEnv2Library.build_landscape_nanite(world, True)
unreal.log('LAKE nanite up to date: %d | %s' % (n, unreal.RangeEnv2Library.describe_landscapes(world)))
# verify by re-export
for lab, key in (('Landscape_RangeNear', 'near'), ('Landscape_Range', 'main')):
    unreal.log('LAKE reexport %s %s' % (key, lib.export_landscape_heights(world, lab, OUT + '/h_%s_after.r16' % key, True)))
dirty = [p.get_name() for p in unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages()]
unreal.log('LAKE dirty maps: %s' % dirty)
if ok1 and ok2:
    for p in unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        if p.get_name().endswith('Range_Terrain'):
            r = unreal.EditorLoadingAndSavingUtils.save_packages([p], True)
            unreal.log('LAKE saved %s: %s' % (p.get_name(), r))
