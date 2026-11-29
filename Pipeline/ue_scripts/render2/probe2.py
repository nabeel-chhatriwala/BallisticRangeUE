import unreal
L = unreal.log
path = '/Game/Range/Lighting/T_BR_LensDirt'
if not unreal.EditorAssetLibrary.does_asset_exist(path):
    t = unreal.AssetImportTask()
    t.filename = 'C:/Users/confido_employee/ue_scripts/render2/tex/T_BR_LensDirt.png'
    t.destination_path = '/Game/Range/Lighting'; t.destination_name = 'T_BR_LensDirt'
    t.automated = True; t.save = True; t.replace_existing = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([t])
    a = unreal.load_asset(path)
    a.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_EFFECTS)
    unreal.EditorAssetLibrary.save_loaded_asset(a)
L('R2P dirt %s' % unreal.EditorAssetLibrary.does_asset_exist(path))
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.StaticMeshActor):
    smc = a.static_mesh_component
    m = smc.static_mesh.get_name() if smc.static_mesh else ''
    if m in ('hanging_industrial_lamp', 'mounted_fluorescent_lights_a', 'mounted_fluorescent_lights_d'):
        o, e = a.get_actor_bounds(False)
        L('R2P lamp %s c=(%.0f,%.0f,%.0f) e=(%.0f,%.0f,%.0f)' % (m, o.x, o.y, o.z, e.x, e.y, e.z))
L('R2P_DONE')
