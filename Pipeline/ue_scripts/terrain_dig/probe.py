# TERRAIN probe (read-only): landscape materials graph + landscape settings. td.sh py probe.py
import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
for path in ("/Game/Range/Materials/M_RangeLandscape", "/Game/Range/Materials/M_RangeLandscape_Hole", "/Game/Range/Materials/MI_RangeBerm"):
    m = eal.load_asset(path)
    L("TDP %s class %s" % (path, m.get_class().get_name()))
    if isinstance(m, unreal.MaterialInstance):
        L("TDP   parent %s" % m.get_editor_property("parent").get_path_name())
        continue
    L("TDP   blend %s shading %s two_sided %s tess %s" % (m.get_editor_property("blend_mode"), m.get_editor_property("shading_model"),
                                                     m.get_editor_property("two_sided"), m.get_editor_property("enable_tessellation")))
    for prop in ("MP_BASE_COLOR", "MP_ROUGHNESS", "MP_NORMAL", "MP_OPACITY_MASK", "MP_SPECULAR", "MP_AMBIENT_OCCLUSION", "MP_METALLIC"):
        n = MEL.get_material_property_input_node(m, getattr(MP, prop))
        o = MEL.get_material_property_input_node_output_name(m, getattr(MP, prop)) if n else ""
        L("TDP   %s <- %s %s [%s]" % (prop, n.get_class().get_name() if n else None, n.get_name() if n else "", o))
    for e in MEL.get_material_expressions(m):
        extra = ""
        if isinstance(e, unreal.MaterialExpressionCustom):
            extra = "desc=%s outputs=%s inputs=%s" % (e.get_editor_property("description"), [str(x.get_editor_property("output_name")) for x in e.get_editor_property("additional_outputs")],
                                                     [str(i.get_editor_property("input_name")) for i in e.get_editor_property("inputs")])
        elif hasattr(e, "parameter_name"):
            try:
                extra = "param=%s" % e.get_editor_property("parameter_name")
            except Exception:
                pass
        L("TDP   expr %s %s %s" % (e.get_class().get_name(), e.get_name(), extra))
    for u in ("used_with_nanite", "used_with_static_lighting", "used_with_instanced_static_meshes"):
        try:
            L("TDP   %s=%s" % (u, m.get_editor_property(u)))
        except Exception as ex:
            L("TDP   %s ?" % u)
unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Terrain")
w = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
L("TDP landscapes: %s" % unreal.RangeEnv2Library.describe_landscapes(w))
for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.LandscapeProxy):
    vals = []
    for p in ("landscape_material", "landscape_hole_material", "collision_mip_level", "simple_collision_mip_level", "use_dynamic_material_instance",
              "enable_nanite", "nanite_max_edge_length_factor", "component_size_quads"):
        try:
            v = a.get_editor_property(p)
            vals.append("%s=%s" % (p, v.get_path_name() if hasattr(v, "get_path_name") else v))
        except Exception as ex:
            vals.append("%s=?" % p)
    L("TDP %s %s loc %s scale %s | %s" % (a.get_actor_label(), a.get_class().get_name(), a.get_actor_location(), a.get_actor_scale3d(), " ".join(vals)))

for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.StaticMeshActor):
    lab = a.get_actor_label()
    if "berm" in lab.lower() or lab.startswith("B_"):
        o, e = a.get_actor_bounds(False)
        L("TDP berm %s at %s bounds origin %s extent %s" % (lab, a.get_actor_location(), o, e))
L("TDP DONE2")
