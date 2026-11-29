import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/env2")
from env2lib import *
w = editor_world()
P = g2u(-80.0, 0.0, -60.0)
for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.Actor):
    for c in a.get_components_by_class(unreal.InstancedStaticMeshComponent):
        n = 0
        for i in range(c.get_instance_count()):
            t = c.get_instance_transform(i, True).translation
            if abs(t.x - P.x) < 2500 and abs(t.y - P.y) < 2500:
                n += 1
        if n:
            L("ENV2PR %s | %s | vis=%s hid=%s cull=%d-%d n=%d" % (a.get_actor_label(), c.static_mesh.get_name() if c.static_mesh else None, c.is_visible(),
                c.get_editor_property("hidden_in_game"), c.get_editor_property("instance_start_cull_distance"), c.get_editor_property("instance_end_cull_distance"), n))
