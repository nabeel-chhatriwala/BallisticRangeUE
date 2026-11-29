# ue-py probe: dump current values of the atmosphere / fog / PPV properties HC_GRADE tunes (Range_Main as saved).
import unreal, sys
sys.path.insert(0, 'C:/Users/confido_employee/ue_scripts/polish')
import polish_lib as P
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map('/Game/Maps/Range_Main')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
want = {
    'SkyAtmosphere': ('root', ['rayleigh_scattering_scale', 'rayleigh_scattering', 'rayleigh_exponential_distribution', 'mie_scattering_scale',
                               'mie_scattering', 'mie_absorption_scale', 'mie_absorption', 'mie_anisotropy', 'mie_exponential_distribution',
                               'multi_scattering_factor', 'sky_luminance_factor', 'aerial_pespective_view_distance_scale',
                               'height_fog_contribution', 'aerial_perspective_start_depth', 'ground_albedo', 'sky_and_aerial_perspective_luminance_factor']),
    'HeightFog': ('component', ['fog_density', 'fog_height_falloff', 'second_fog_data', 'fog_inscattering_luminance', 'fog_inscattering_color',
                                'directional_inscattering_luminance', 'directional_inscattering_exponent', 'directional_inscattering_start_distance',
                                'start_distance', 'fog_max_opacity', 'fog_cutoff_distance', 'volumetric_fog', 'volumetric_fog_albedo',
                                'volumetric_fog_emissive', 'volumetric_fog_extinction_scale', 'volumetric_fog_distance', 'volumetric_fog_start_distance',
                                'volumetric_fog_near_fade_in_distance', 'sky_atmosphere_ambient_contribution_color_scale']),
    'Sun': ('light_component', ['intensity', 'light_source_angle', 'light_source_soft_angle', 'atmosphere_sun_light', 'use_temperature', 'temperature',
                                'shadow_amount', 'specular_scale', 'indirect_lighting_intensity', 'volumetric_scattering_intensity']),
    'SkyLight': ('light_component', ['intensity', 'real_time_capture', 'lower_hemisphere_is_black', 'lower_hemisphere_color', 'indirect_lighting_intensity',
                                     'occlusion_max_distance', 'occlusion_exponent', 'min_occlusion', 'source_type']),
}
for label, (attr, props) in want.items():
    a = P.find_actor(world, label)
    if a is None:
        L('HCP missing %s' % label); continue
    obj = a.root_component if attr == 'root' else a.get_editor_property(attr)
    for k in props:
        try:
            L('HCP %s.%s = %s' % (label, k, obj.get_editor_property(k)))
        except Exception as e:
            L('HCP %s.%s ERR %s' % (label, k, str(e)[:80]))
s = P.find_actor(world, 'PostProcess_Range').get_editor_property('settings')
for k in ['film_slope', 'film_toe', 'film_shoulder', 'film_black_clip', 'film_white_clip', 'tone_curve_amount', 'sharpen', 'film_grain_intensity',
          'film_grain_intensity_shadows', 'film_grain_intensity_midtones', 'film_grain_intensity_highlights', 'film_grain_texel_size', 'film_grain_shadows_max',
          'local_exposure_method', 'local_exposure_detail_strength', 'local_exposure_blurred_luminance_blend', 'local_exposure_middle_grey_bias',
          'color_saturation_shadows', 'color_saturation_midtones', 'color_saturation_highlights', 'color_offset_shadows', 'color_gamma', 'white_tint',
          'blue_correction', 'expand_gamut', 'tone_curve_amount', 'bloom_threshold', 'bloom_size_scale', 'vignette_intensity', 'scene_fringe_intensity',
          'auto_exposure_histogram_log_min', 'auto_exposure_low_percent', 'auto_exposure_high_percent', 'color_correction_shadows_max', 'color_correction_highlights_min',
          'lumen_final_gather_lighting_update_speed', 'dynamic_global_illumination_method', 'indirect_lighting_intensity', 'ambient_occlusion_intensity']:
    try:
        L('HCP PPV.%s = %s (override %s)' % (k, s.get_editor_property(k), s.get_editor_property('override_' + k) if k else ''))
    except Exception as e:
        L('HCP PPV.%s ERR %s' % (k, str(e)[:80]))
L('HCP_DONE')
