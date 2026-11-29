# dump the Range_Terrain lighting actors (read-only)
import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Terrain')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    L('POL actor %s %s %s %s' % (a.get_actor_label(), a.get_class().get_name(), a.get_actor_location(), a.get_actor_rotation()))
    if isinstance(a, unreal.PostProcessVolume):
        s = a.get_editor_property('settings')
        for p in dir(s):
            if p.startswith('override_') and s.get_editor_property(p):
                n = p[len('override_'):]
                try: L('POL   pp %s = %s' % (n, s.get_editor_property(n)))
                except Exception as e: L('POL   pp %s ?' % n)
    for c in a.get_components_by_class(unreal.ActorComponent):
        if isinstance(c, (unreal.LightComponentBase, unreal.SkyAtmosphereComponent, unreal.ExponentialHeightFogComponent, unreal.VolumetricCloudComponent)):
            for p in ['intensity','light_color','use_temperature','temperature','mobility','atmosphere_sun_light','light_source_angle','volumetric_scattering_intensity','fog_density','fog_height_falloff','fog_inscattering_luminance','fog_inscattering_color','directional_inscattering_luminance','start_distance','enable_volumetric_fog','volumetric_fog_scattering_distribution','volumetric_fog_extinction_scale','volumetric_fog_albedo','mie_scattering_scale','mie_absorption_scale','rayleigh_scattering_scale','multi_scattering_factor','aerial_pespective_view_distance_scale','height_fog_contribution','real_time_capture','source_type','lower_hemisphere_is_black','fog_max_opacity','second_fog_data','layer_bottom_altitude','layer_height','cast_shadows','contact_shadow_length','bloom_scale','enable_light_shaft_bloom','enable_light_shaft_occlusion','sky_luminance_factor','sky_atmosphere_ambient_contribution_color_scale','transmittance_min_light_elevation_angle','cast_cloud_shadows','dynamic_shadow_distance_movable_light','shadow_amount','indirect_lighting_intensity','specular_scale','atmosphere_sun_disk_color_scale']:
                try: L('POL   %s.%s = %s' % (c.get_class().get_name(), p, c.get_editor_property(p)))
                except Exception: pass
L('POL_DONE')
