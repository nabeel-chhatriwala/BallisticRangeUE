# writes the C++ ABRTimeOfDay::DefaultPresets() into ue_scripts/render2/tod_presets.json (source for look_params "_tod")
import json, unreal
out = []
fields = None
for p in unreal.BRTimeOfDay.default_presets():
    d = {}
    for k in ['name', 'hours', 'overcast', 'sun_lux', 'sun_color', 'sun_volumetric_scattering', 'sun_shaft_bloom_scale', 'sun_shaft_bloom_threshold',
              'sun_disk_scale', 'sun_source_angle', 'sky_light_intensity', 'sky_light_color', 'sky_luminance_factor', 'mie_scattering_scale',
              'mie_anisotropy', 'aerial_perspective_scale', 'fog_density', 'fog_height_falloff', 'mist_density', 'mist_height_falloff',
              'vol_fog_scattering_distribution', 'vol_fog_extinction_scale', 'vol_fog_albedo', 'cloud_coverage', 'cloud_density',
              'cloud_sky_occlusion', 'exposure_bias', 'exposure_min_ev100', 'exposure_max_ev100', 'white_temp', 'saturation', 'contrast',
              'gain_shadows', 'gain_highlights', 'bloom_intensity', 'local_exposure_highlights', 'local_exposure_shadows', 'practicals']:
        v = p.get_editor_property(k)
        if isinstance(v, unreal.LinearColor):
            v = [round(v.r, 4), round(v.g, 4), round(v.b, 4), round(v.a, 4)]
        elif isinstance(v, float):
            v = round(v, 6)
        d[k] = v
    out.append(d)
json.dump(out, open('C:/Users/confido_employee/ue_scripts/render2/tod_presets.json', 'w'), indent=1)
unreal.log('R2 dumped %d presets' % len(out))
