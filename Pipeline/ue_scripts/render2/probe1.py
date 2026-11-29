import unreal
L = unreal.log
m = unreal.load_asset('/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst')
mel = unreal.MaterialEditingLibrary
for f, n in ((mel.get_scalar_parameter_names, 'S'), (mel.get_vector_parameter_names, 'V'), (mel.get_texture_parameter_names, 'T')):
    for p in f(m):
        try:
            v = mel.get_material_instance_scalar_parameter_value(m, p) if n == 'S' else (mel.get_material_instance_vector_parameter_value(m, p) if n == 'V' else '')
        except Exception as e:
            v = '?'
        L('R2P cloudparam %s %s = %s' % (n, p, v))
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    lb = a.get_actor_label()
    low = lb.lower()
    smc = a.get_component_by_class(unreal.StaticMeshComponent)
    mesh = smc.static_mesh.get_name() if smc and smc.static_mesh else ''
    if any(k in (low + mesh.lower()) for k in ('lamp', 'light', 'bulb', 'fixture')) or isinstance(a, unreal.Light):
        o, e = a.get_actor_bounds(False)
        L('R2P lamp %s | %s | %s | loc %s | bounds %s %s | lvl %s' % (lb, a.get_class().get_name(), mesh, a.get_actor_location(), o, e, a.get_level().get_outer().get_name()))
vc = [a for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.VolumetricCloud)][0]
c = vc.get_component_by_class(unreal.VolumetricCloudComponent)
for p in ['material', 'layer_bottom_altitude', 'layer_height', 'view_sample_count_scale', 'reflection_view_sample_count_scale', 'shadow_view_sample_count_scale', 'shadow_reflection_view_sample_count_scale', 'shadow_tracing_distance', 'tracing_max_distance', 'tracing_start_max_distance', 'sky_light_cloud_bottom_occlusion', 'stop_tracing_transmittance_threshold']:
    try: L('R2P cloud %s = %s' % (p, c.get_editor_property(p)))
    except Exception as e: L('R2P cloud %s ? %s' % (p, e))
L('R2P_DONE')
