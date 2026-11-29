"""Restore the near bound of authored, co-located tree and shrub LOD bands."""
import unreal

path="/Game/Maps/Range_Veg"
unreal.EditorLoadingAndSavingUtils.load_map(path)
world=unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
count=0
for actor in unreal.GameplayStatics.get_all_actors_of_class(world,unreal.Actor):
    if not actor.get_actor_label().startswith(("Veg_","VegU_")): continue
    comps=actor.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent)
    near=[c for c in comps if c.static_mesh and (c.static_mesh.get_name().endswith("LOD0") or c.static_mesh.get_name().startswith("SM_Env2_"))]
    if not near: continue
    for c in comps:
        mesh=c.static_mesh
        if not mesh or not mesh.get_name().endswith(("LOD1","LOD2")): continue
        distance=c.get_editor_property("instance_start_cull_distance")
        if distance<=0 or c.get_instance_count()!=near[0].get_instance_count(): continue
        if c.get_editor_property("instance_min_draw_distance")==distance: continue
        c.modify()
        c.set_editor_property("instance_min_draw_distance",distance)
        unreal.log("FIDELITY_TREE %s %s minimum=%d instances=%d"%(actor.get_actor_label(),mesh.get_name(),distance,c.get_instance_count()))
        count+=1
if count and not unreal.EditorLoadingAndSavingUtils.save_map(world,path): raise RuntimeError("saving "+path)
unreal.log("FIDELITY forest saved; bands changed = %d"%count)
