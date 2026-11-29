import unreal
L = unreal.log
ar = unreal.AssetRegistryHelpers.get_asset_registry()
for root in ["/Game/Imported/Guns/m700", "/Game/Imported/Guns/p17", "/Game/Guns/P17", "/Game/Imported/Guns/scope_lr", "/Game/Imported/Guns/ar15", "/Game/Imported/Arms"]:
    for a in ar.get_assets_by_path(root, recursive=True):
        if str(a.asset_class_path.asset_name) != "MaterialInstanceConstant":
            continue
        mi = a.get_asset()
        par = mi.get_editor_property("parent")
        tex = [(str(p.parameter_info.name), p.parameter_value.get_path_name() if p.parameter_value else None) for p in mi.get_editor_property("texture_parameter_values")]
        sc = [(str(p.parameter_info.name), round(p.parameter_value, 3)) for p in mi.get_editor_property("scalar_parameter_values")]
        ve = [(str(p.parameter_info.name), str(p.parameter_value)) for p in mi.get_editor_property("vector_parameter_values")]
        L("PMAT %s parent=%s tex=%s sc=%s vec=%s" % (a.package_name, par.get_path_name() if par else None, tex, sc, ve))
for p in ["/Game/Range/Materials/M_BR_PBR"]:
    m = unreal.load_asset(p)
    L("PMAT master %s params scalar=%s vec=%s tex=%s" % (p, unreal.MaterialEditingLibrary.get_scalar_parameter_names(m), unreal.MaterialEditingLibrary.get_vector_parameter_names(m), unreal.MaterialEditingLibrary.get_texture_parameter_names(m)))
sk = unreal.load_asset("/Game/Imported/Arms/fp_arms_mesh/SkeletalMeshes/fp_arms_mesh")
skel = sk.get_editor_property("skeleton")
L("PMAT arms bounds=%s" % sk.get_bounds())
try:
    n = sk.get_editor_property("skeleton").get_reference_pose
except Exception: pass
L("PMAT arms bones=%s" % [str(skel.get_bone_name(i)) if hasattr(skel,'get_bone_name') else '' for i in range(0)])
L("PMAT arms mats=%s" % [m.material_interface.get_path_name() if m.material_interface else None for m in sk.materials])
L("PMAT DONE")
