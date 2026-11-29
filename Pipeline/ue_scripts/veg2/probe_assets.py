import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
sme = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
def T(t):
    if t is None: return "None"
    out = [t.get_path_name()]
    for f in ("compression_settings", "srgb", "lod_group", "mip_gen_settings", "lod_bias", "max_texture_size", "do_scale_mips_for_alpha_coverage", "alpha_coverage_thresholds", "never_stream", "compression_no_alpha"):
        try: out.append("%s=%s" % (f, t.get_editor_property(f)))
        except Exception as e: out.append("%s=ERR" % f)
    try: out.append("size=%dx%d" % (t.blueprint_get_size_x(), t.blueprint_get_size_y()))
    except Exception: pass
    return " ".join(out)
for sp in ["fir_a", "pine_a", "broad_a", "shrub_a"]:
    for lod in (0, 1, 2):
        p = "/Game/Range/Content/Veg/SM_BR_%s_LOD%d" % (sp, lod)
        sm = eal.load_asset(p)
        if not sm: L("PA missing %s" % p); continue
        ns = sm.get_editor_property("nanite_settings")
        b = sm.get_bounding_box()
        L("PA %s lods=%d nanite=%s tris0=%s bounds=%s..%s" % (p, sm.get_num_lods(), ns.enabled, sm.get_num_triangles(0), b.min, b.max))
        for i, s in enumerate(sm.static_materials):
            m = s.material_interface
            L("PA   slot%d %s -> %s parent=%s" % (i, s.material_slot_name, m.get_path_name() if m else None, m.get_editor_property("parent").get_name() if isinstance(m, unreal.MaterialInstance) and m.get_editor_property("parent") else ""))
            if isinstance(m, unreal.MaterialInstance) and lod == 0:
                for tp in m.get_editor_property("texture_parameter_values"):
                    L("PA     tex %s %s" % (tp.parameter_info.name, T(tp.parameter_value)))
                for sp_ in m.get_editor_property("scalar_parameter_values"):
                    L("PA     scal %s %s" % (sp_.parameter_info.name, sp_.parameter_value))
                for vp in m.get_editor_property("vector_parameter_values"):
                    L("PA     vec %s %s" % (vp.parameter_info.name, vp.parameter_value))
# landscape grass/material info
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Main")
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.GameplayStatics.flush_level_streaming(world)
for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.LandscapeProxy):
    L("PA landscape %s mat=%s nanite=%s comps=%d" % (a.get_actor_label(), a.get_editor_property("landscape_material").get_name(), a.get_editor_property("enable_nanite"), len(a.get_components_by_class(unreal.LandscapeComponent))))
    for f in ("lod0_screen_size", "lod0_distribution_setting", "lod_distribution_setting", "static_lighting_lod", "component_screen_size_to_use_sub_sections", "runtime_virtual_textures", "virtual_texture_render_passes", "grass_types"):
        try: L("PA    %s=%s" % (f, a.get_editor_property(f)))
        except Exception as e: L("PA    %s ERR" % f)
veg = [a for a in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Actor) if a.get_actor_label().startswith("Veg_")]
tot = 0
for a in veg[:20]:
    for c in a.get_components_by_class(unreal.HierarchicalInstancedStaticMeshComponent):
        L("PA veg %s %s n=%d cull=%d-%d shadow=%s wpo=%s" % (a.get_actor_label(), c.static_mesh.get_name(), c.get_instance_count(), c.instance_start_cull_distance, c.instance_end_cull_distance, c.cast_shadow, c.get_editor_property("evaluate_world_position_offset")))
L("PA DONE")
