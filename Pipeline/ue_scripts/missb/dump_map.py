# W13 MISSIONS-B: dump every actor of Range_Main (+ sublevels) with label, class, mesh, location, bounds -> JSON (read-only, no save)
import json, unreal
OUT = "C:/Users/confido_employee/ue_scripts/missb/map_actors.json"
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
try:
    for sl in unreal.EditorLevelUtils.get_levels(world):
        pass
except Exception as e:
    unreal.log("MISSB levels err %s" % e)
# make sure every streaming sublevel is loaded
try:
    for s in world.get_streaming_levels():
        s.set_editor_property("should_be_loaded", True)
        s.set_editor_property("should_be_visible", True)
    unreal.EditorLevelLibrary.editor_invalidate_viewports()
except Exception as e:
    unreal.log("MISSB stream err %s" % e)
acts = unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
rows = []
for a in acts:
    try:
        loc = a.get_actor_location()
        o, e = a.get_actor_bounds(False)
        mesh = ""
        try:
            smc = a.get_component_by_class(unreal.StaticMeshComponent)
            if smc and smc.static_mesh:
                mesh = smc.static_mesh.get_path_name()
        except Exception:
            pass
        ninst = 0
        try:
            for c in a.get_components_by_class(unreal.InstancedStaticMeshComponent):
                ninst += c.get_instance_count()
        except Exception:
            pass
        lvl = a.get_outer().get_outer().get_name() if a.get_outer() else ""
        rows.append({"label": a.get_actor_label(), "name": a.get_name(), "cls": a.get_class().get_name(), "lvl": lvl, "mesh": mesh,
                     "loc": [loc.x / 100.0, loc.y / 100.0, loc.z / 100.0], "yaw": a.get_actor_rotation().yaw,
                     "bo": [o.x / 100.0, o.y / 100.0, o.z / 100.0], "be": [e.x / 100.0, e.y / 100.0, e.z / 100.0], "tags": [str(t) for t in a.tags], "inst": ninst})
    except Exception as ex:
        unreal.log("MISSB err %s" % ex)
json.dump(rows, open(OUT, "w"), indent=0)
unreal.log("MISSB dumped %d actors -> %s" % (len(rows), OUT))
