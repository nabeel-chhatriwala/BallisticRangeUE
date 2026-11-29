# VEG2: snap the dumped Godot ground-scatter rocks / stones / debris (Range_Veg Veg_MM_*scatter* HISMs) onto the UE
# surfaces (berm meshes / landscape) with downward line traces. The Godot scatter was snapped to Godot's berm raster, which
# sits up to ~1-2 m above the UE berm meshes in places -> floating rocks. Run after build_veg2.py.   run.sh gpu snap_scatter.py
import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
from v2lib import *

unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
SL = unreal.SystemLibrary
moved = 0; checked = 0; nohit = 0
veg_level = None
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lab = a.get_actor_label()
    if not (lab.startswith("Veg_MM_") and "_scatter_" in lab):
        continue
    veg_level = a.get_outer()
    for c in a.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
        n = c.get_instance_count()
        for i in range(n):
            xf = c.get_instance_transform(i, True)
            p = xf.translation
            checked += 1
            hit = SL.line_trace_single(world, unreal.Vector(p.x, p.y, p.z + 40.0), unreal.Vector(p.x, p.y, p.z - 900.0),
                                       unreal.TraceTypeQuery.TRACE_TYPE_QUERY1, True, [], unreal.DrawDebugTrace.NONE, True)
            if isinstance(hit, tuple):
                hit = hit[-1] if not isinstance(hit[0], bool) or hit[0] else None
            if hit is None:
                nohit += 1
                continue
            hr = hit.to_tuple()
            if not hr[0]:
                nohit += 1
                continue
            hz = hr[4].z      # location (== impact point for a line trace)
            if p.z - hz > 25.0:
                xf.translation = unreal.Vector(p.x, p.y, hz - 3.0)
                c.update_instance_transform(i, xf, True, False, True)
                moved += 1
        c.update_instance_transform(0, c.get_instance_transform(0, True), True, True, True) if n else None
L("VEG2S scatter instances checked=%d moved=%d nohit=%d" % (checked, moved, nohit))
if veg_level is not None and moved:
    pkg = veg_level.get_outermost()
    ok = unreal.EditorLoadingAndSavingUtils.save_packages([pkg], False)
    L("VEG2S saved %s ok=%s" % (pkg.get_name(), ok))
L("VEG2S DONE")
