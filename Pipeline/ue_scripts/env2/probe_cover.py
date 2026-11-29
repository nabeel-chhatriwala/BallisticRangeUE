import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Veg")
w = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.Actor):
    lab = a.get_actor_label()
    if "cover_tree" not in lab and "cover_Plane_2" not in lab:
        continue
    for c in a.get_components_by_class(unreal.InstancedStaticMeshComponent):
        sm = c.static_mesh; b = sm.get_bounding_box()
        n = c.get_instance_count()
        sc = [c.get_instance_transform(i, True).scale3d.z for i in range(0, n, max(1, n // 50))]
        L("ENV2CV %s mesh=%s size=(%.0f %.0f %.0f) n=%d scale %.2f..%.2f cull %d-%d mats=%s tris=%d" % (lab, sm.get_name(), b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z, n,
              min(sc), max(sc), c.get_editor_property("instance_start_cull_distance"), c.get_editor_property("instance_end_cull_distance"),
              [m.get_name() for m in c.get_materials()], sm.get_num_triangles(0)))
