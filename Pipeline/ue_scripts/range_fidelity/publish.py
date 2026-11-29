from pathlib import Path
from collections import defaultdict
import json, sys
import unreal
sys.path.insert(0,"C:/Users/confido_employee/ue_scripts/range_fidelity")
from surface_edits import TERRAIN, GRASS, update

asset=unreal.EditorAssetLibrary
material=unreal.MaterialEditingLibrary
root=Path("C:/Users/confido_employee/ue_assets_world/waterworks")
destination="/Game/Range/Hero/Waterworks"
level="/Game/Maps/Range_W3Hero"
def required(value, label):
    if not value: raise RuntimeError(label)
    return value
def save(obj):
    required(asset.save_loaded_asset(obj, only_if_is_dirty=False),obj.get_path_name())

def scan_mesh():
    if not asset.does_directory_exist(destination):
        asset.make_directory(destination)
    meshes=[p for p in asset.list_assets(destination) if "/StaticMeshes/" in p]
    if not meshes:
        task=unreal.AssetImportTask()
        task.filename=str(root/"Reservoir.gltf")
        task.destination_path=destination
        task.automated=True
        task.save=True
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    meshes=[unreal.load_asset(p) for p in asset.list_assets(destination) if "/StaticMeshes/" in p]
    mesh=required(next((o for o in meshes if isinstance(o,unreal.StaticMesh)),None),"Water tower import")
    required(len(mesh.static_materials)==6,"Expected six water tower finishes")
    box=mesh.get_bounding_box()
    required(1230 < box.max.z-box.min.z < 1360, "Water tower metre conversion: "+str(box))
    mesh.get_editor_property("body_setup").set_editor_property("collision_trace_flag",unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    save(mesh)
    unreal.log("FIDELITY reservoir %s bounds %s tris %d" % (mesh.get_name(),box,mesh.get_num_triangles(0)))
    return mesh

def place(mesh):
    unreal.EditorLoadingAndSavingUtils.load_map(level)
    world=unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    editor=unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    # Only replace actors owned by this pass. The rock and other hand-placed actors share this level.
    for actor in unreal.GameplayStatics.get_all_actors_of_class(world,unreal.Actor):
        if "RangeWaterworks" in [str(t) for t in actor.tags]:
            editor.destroy_actor(actor)
    site=json.loads((root/"site.json").read_text())
    tower=editor.spawn_actor_from_class(unreal.StaticMeshActor,unreal.Vector(site["x"],site["y"],site["z"]),unreal.Rotator(0,0,16))
    tower.static_mesh_component.set_static_mesh(mesh)
    tower.set_actor_label("Alder Creek water tower")
    tower.set_folder_path("Service yard/Waterworks")
    tower.tags=["RangeWaterworks"]
    transforms=defaultdict(list)
    for species,variant,x,y,z,height,yaw in json.loads((root/"plants.json").read_text()):
        transforms[species,variant].append((x,y,z,height,yaw))
    subsystem=unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    for (species,v),instances in sorted(transforms.items()):
        name={"nettle_plant":["nettle_plant_small_a_LOD0","nettle_plant_small_b_LOD0","nettle_plant_medium_b_LOD0"],
              "grass_medium_02":["grass_medium_02_a","grass_medium_02_b","grass_medium_02_c"],
              "dandelion_01":["dandelion_01_a_LOD0","dandelion_01_b_LOD0","dandelion_01_c_LOD0"]}[species][v]
        mesh=required(unreal.load_asset("/Game/Range/Content/Env2/PH/%s/%s/StaticMeshes/%s"%(species,species,name)),name)
        box=mesh.get_bounding_box()
        actor=editor.spawn_actor_from_class(unreal.Actor,unreal.Vector(0,0,0))
        actor.tags=["RangeWaterworks"]
        actor.set_actor_label("Verge_"+name)
        actor.set_folder_path("Service yard/Verge")
        parent=subsystem.k2_gather_subobject_data_for_instance(actor)[0]
        handle,_=subsystem.add_new_subobject(unreal.AddNewSubobjectParams(parent_handle=parent,new_class=unreal.HierarchicalInstancedStaticMeshComponent,blueprint_context=None))
        lib=unreal.SubobjectDataBlueprintFunctionLibrary
        comp=lib.get_object(lib.get_data(handle))
        comp.set_static_mesh(mesh)
        comp.set_mobility(unreal.ComponentMobility.STATIC)
        comp.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        comp.set_editor_property("instance_start_cull_distance",4500)
        comp.set_editor_property("instance_end_cull_distance",6500)
        items=[]
        for x,y,z,h,yaw in instances:
            scale=h/max(1.,box.max.z-box.min.z)
            items.append(unreal.Transform(unreal.Vector(x,y,z-1.3-box.min.z*scale),unreal.Rotator(0,0,yaw),unreal.Vector(scale,scale,scale)))
        comp.add_instances(items,False,True)
    required(unreal.EditorLoadingAndSavingUtils.save_map(world,level),level)
    unreal.log("FIDELITY dressing saved")

def surfaces():
    changed=[]
    for name,changes in [("M_RangeLandscape",TERRAIN),("M_RangeLandscape_Hole",TERRAIN),("M_BR_Grass",GRASS)]:
        m=required(unreal.load_asset("/Game/Range/Materials/"+name),name)
        nodes=[n for n in material.get_material_expressions(m) if isinstance(n,unreal.MaterialExpressionCustom)]
        needle="Rough = lerp" if name.startswith("M_RangeLandscape") else "return float4(c * Tint.rgb"
        node=required(next((n for n in nodes if needle in n.get_editor_property("code")),None),needle)
        code=update(node.get_editor_property("code"),changes)
        if code!=node.get_editor_property("code"):
            node.set_editor_property("code",code)
            material.recompile_material(m)
            changed.append(m)
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    for m in changed: save(m)
    unreal.log("FIDELITY surface materials saved "+str(len(changed)))

if __name__ == "__main__":
    import runpy, traceback
    errors=[]
    for name, action in [("yard",lambda:place(scan_mesh())),("surfaces",surfaces),
                         ("forest",lambda:runpy.run_path(str(Path(__file__).with_name("forest.py"))))]:
        try: action()
        except Exception:
            errors.append(name)
            unreal.log_error(traceback.format_exc())
    if errors: raise RuntimeError("Incomplete: "+", ".join(errors))
    unreal.log("FIDELITY PUBLISHED")
