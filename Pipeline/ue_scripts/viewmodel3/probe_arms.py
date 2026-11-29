import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
for n in ["glove_albedo", "glove_orm", "glove_normal", "sleeve_albedo", "sleeve_orm", "sleeve_normal"]:
    t = eal.load_asset("/Game/Imported/Textures/arms/" + n)
    L("PROBE tex %s srgb %s comp %s flip %s lod %s size %s" % (n, t.get_editor_property("srgb"), t.get_editor_property("compression_settings"),
      t.get_editor_property("flip_green_channel"), t.get_editor_property("lod_group"), t.blueprint_get_size_x()))
sk = eal.load_asset("/Game/Imported/Arms/fp_arms_mesh/SkeletalMeshes/fp_arms_mesh")
L("PROBE sk %s" % sk)
for m in sk.get_editor_property("materials"):
    L("PROBE slot %s %s" % (m.get_editor_property("material_slot_name"), m.get_editor_property("material_interface")))
try:
    li = sk.get_editor_property("lod_info")
    bs = li[0].get_editor_property("build_settings")
    L("PROBE build %s" % [(p, bs.get_editor_property(p)) for p in ("recompute_normals", "recompute_tangents", "use_mikk_t_space", "use_full_precision_u_vs", "use_high_precision_tangent_basis")])
except Exception as e:
    L("PROBE build err %s" % e)
for mi in ["MI_Arms_glove", "MI_Arms_sleeve"]:
    m = eal.load_asset("/Game/BRWeapons/Materials/" + mi)
    L("PROBE %s scalars %s" % (mi, [(p.parameter_info.name, p.parameter_value) for p in m.get_editor_property("scalar_parameter_values")]))
    L("PROBE %s vectors %s" % (mi, [(p.parameter_info.name, p.parameter_value) for p in m.get_editor_property("vector_parameter_values")]))
L("PROBE ue-sub %s" % unreal.SkeletalMeshEditorSubsystem)
