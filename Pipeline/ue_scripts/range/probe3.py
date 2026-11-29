import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Structures")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    lab = a.get_actor_label()
    o, e = a.get_actor_bounds(False)
    if "roof" in lab or (o.z + e.z > 550 and abs(o.x) < 6000 and abs(o.y) < 6000 and o.z - e.z > 350):
        c = a.static_mesh_component
        L("PROBE3 %s o=(%.0f,%.0f,%.0f) e=(%.0f,%.0f,%.0f) mesh=%s mat0=%s" % (lab, o.x, o.y, o.z, e.x, e.y, e.z,
            c.static_mesh.get_name() if c.static_mesh else None, c.get_material(0).get_path_name() if c.get_material(0) else None))
L("PROBE3 DONE")
