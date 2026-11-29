# SURFACE (read-only probe): base materials of all project MIs + parameter lists of the main masters. Saves nothing.
import unreal, json
L = unreal.log
ar = unreal.AssetRegistryHelpers.get_asset_registry()
MEL = unreal.MaterialEditingLibrary
out = {"bases": {}, "params": {}}
flt = unreal.ARFilter(class_paths=[unreal.TopLevelAssetPath("/Script/Engine", "MaterialInstanceConstant")], package_paths=["/Game"], recursive_paths=True)
assets = ar.get_assets(flt)
L("SURFPROBE %d MICs" % len(assets))
for a in assets:
    p = str(a.package_name)
    if p.startswith("/Game/BRDestruction") or p.startswith("/Game/Sydney"):
        continue
    try:
        mi = unreal.load_asset(p)
        b = mi.get_base_material()
        bp = b.get_path_name() if b else "None"
    except Exception as ex:
        bp = "ERR"
    out["bases"].setdefault(bp, []).append(p)
for bp in ("/Game/Range/Materials/M_BR_PBR.M_BR_PBR", "/Game/Range/Materials/EngineCopies/M_Default_Project.M_Default_Project"):
    m = unreal.load_asset(bp.split(".")[0])
    if not m:
        continue
    d = {}
    for kind, fn in (("scalar", MEL.get_scalar_parameter_names), ("vector", MEL.get_vector_parameter_names),
                     ("texture", MEL.get_texture_parameter_names), ("switch", MEL.get_static_switch_parameter_names)):
        try:
            d[kind] = [str(x) for x in fn(m)]
        except Exception as ex:
            d[kind] = "ERR %s" % ex
    for prop in ("blend_mode", "two_sided", "used_with_nanite", "used_with_instanced_static_meshes", "tangent_space_normal", "shading_model"):
        try:
            d[prop] = str(m.get_editor_property(prop))
        except Exception as ex:
            d[prop] = "ERR"
    try:
        st = MEL.get_statistics(m)
        d["stats"] = "vs %d ps %d samplers %d" % (st.num_vertex_shader_instructions, st.num_pixel_shader_instructions, st.num_samplers)
    except Exception:
        pass
    # which expressions feed the outputs
    for mp in ("MP_BASE_COLOR", "MP_ROUGHNESS", "MP_METALLIC", "MP_NORMAL", "MP_AMBIENT_OCCLUSION", "MP_OPACITY_MASK", "MP_SPECULAR", "MP_EMISSIVE_COLOR"):
        try:
            n = MEL.get_material_property_input_node(m, getattr(unreal.MaterialProperty, mp))
            d["in_" + mp] = (n.get_class().get_name() + " " + str(MEL.get_material_property_input_node_output_name(m, getattr(unreal.MaterialProperty, mp)))) if n else None
        except Exception as ex:
            d["in_" + mp] = "ERR %s" % ex
    out["params"][bp] = d
# a few sample MIs of M_Default_Project: which params they override
samp = {}
for bp, lst in out["bases"].items():
    if "M_Default_Project" in bp or "M_BR_PBR" in bp:
        for p in lst[:6]:
            mi = unreal.load_asset(p)
            try:
                tp = [(str(x.parameter_info.name), str(x.parameter_value.get_path_name() if x.parameter_value else None)) for x in mi.get_editor_property("texture_parameter_values")]
                sp = [(str(x.parameter_info.name), x.parameter_value) for x in mi.get_editor_property("scalar_parameter_values")]
                vp = [(str(x.parameter_info.name), str(x.parameter_value)) for x in mi.get_editor_property("vector_parameter_values")]
                ov = mi.get_editor_property("base_property_overrides")
                samp[p] = {"tex": tp, "scalar": sp, "vec": vp, "parent": mi.get_editor_property("parent").get_path_name(),
                           "ovr_blend": ov.get_editor_property("override_blend_mode"), "blend": str(ov.get_editor_property("blend_mode")),
                           "ovr_2s": ov.get_editor_property("override_two_sided")}
            except Exception as ex:
                samp[p] = "ERR %s" % ex
out["samples"] = samp
out["counts"] = {k: len(v) for k, v in out["bases"].items()}
json.dump(out, open("C:/Users/confido_employee/ue_scripts/surface/probe_mats.json", "w"), indent=1, default=str)
L("SURFPROBE done")
