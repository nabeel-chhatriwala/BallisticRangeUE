# weapons3 probe: level lights / PPV exposure, scope mesh materials, fonts.  ue-py probe_level.py
import unreal
L = unreal.log
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor):
    cls = a.get_class().get_name()
    if cls in ("DirectionalLight", "SkyLight", "PostProcessVolume", "SkyAtmosphere", "ExponentialHeightFog", "VolumetricCloud") or "Time" in cls:
        L("BRP actor %s %s rot %s" % (cls, a.get_name(), a.get_actor_rotation()))
        for c in a.get_components_by_class(unreal.LightComponent):
            L("BRP   light %s intensity %s color %s temp %s use_temp %s atmos_sun %s channels %s" % (c.get_name(), c.get_editor_property("intensity"), c.get_editor_property("light_color"),
              c.get_editor_property("temperature"), c.get_editor_property("use_temperature"), c.get_editor_property("atmosphere_sun_light") if hasattr(c, "atmosphere_sun_light") else "-", c.get_editor_property("lighting_channels")))
        for c in a.get_components_by_class(unreal.SkyLightComponent):
            L("BRP   sky %s intensity %s real_time %s" % (c.get_name(), c.get_editor_property("intensity"), c.get_editor_property("real_time_capture")))
        if cls == "PostProcessVolume":
            s = a.get_editor_property("settings")
            for k in ("auto_exposure_method", "auto_exposure_min_brightness", "auto_exposure_max_brightness", "auto_exposure_bias", "auto_exposure_apply_physical_camera_exposure",
                      "bloom_intensity", "film_grain_intensity", "scene_fringe_intensity", "vignette_intensity", "depth_of_field_focal_distance", "depth_of_field_fstop",
                      "motion_blur_amount", "local_exposure_highlight_contrast_scale", "local_exposure_shadow_contrast_scale", "sharpen"):
                try:
                    L("BRP   ppv %s = %s" % (k, s.get_editor_property(k)))
                except Exception as e:
                    L("BRP   ppv %s ERR %s" % (k, e))
for p in ["/Game/Imported/Guns/scope_lr/StaticMeshes/" + n for n in ("scope_lr_mesh", "scope_lr_dark_mesh", "ocular_lens", "objective_lens", "zoom_ring_mesh")] + \
         ["/Game/Imported/Guns/scope_lpvo/StaticMeshes/" + n for n in ("scope_lpvo_mesh", "ocular_lens")]:
    m = unreal.load_asset(p)
    if m:
        b = m.get_bounds()
        L("BRP mesh %s mats %s bounds o=%s e=%s" % (p.split("/")[-1], [s.get_editor_property("material_interface").get_name() if s.get_editor_property("material_interface") else None for s in m.static_materials], b.origin, b.box_extent))
for f in ("/Engine/EngineFonts/Roboto", "/Engine/EngineFonts/RobotoDistanceField", "/Engine/EngineFonts/DroidSansMono"):
    a = unreal.load_asset(f)
    L("BRP font %s -> %s %s" % (f, a, a.get_editor_property("font_cache_type") if a else None))
L("BRP DONE")
