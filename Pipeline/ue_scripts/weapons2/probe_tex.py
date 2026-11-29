import unreal
L = unreal.log
ar = unreal.AssetRegistryHelpers.get_asset_registry()
for root in ["/Game/Imported/Textures/guns", "/Game/Imported/Textures/arms", "/Game/Imported/Textures/fx"]:
    for a in ar.get_assets_by_path(root, recursive=False):
        t = a.get_asset()
        cls = t.get_class().get_name()
        info = ""
        try:
            info = "srgb=%s comp=%s size=%dx%d" % (t.get_editor_property("srgb"), t.get_editor_property("compression_settings"), t.blueprint_get_size_x(), t.blueprint_get_size_y())
        except Exception as ex:
            info = "err %s" % ex
        try:
            info += " alpha=%s" % (t.get_editor_property("compression_no_alpha"),)
        except Exception:
            pass
        try:
            info += " src=%s" % (t.get_editor_property("asset_import_data").get_first_filename(),)
        except Exception:
            pass
        L("PTEX %s %s %s" % (a.package_name, cls, info))
sk = unreal.load_asset("/Game/Imported/Arms/fp_arms_mesh/SkeletalMeshes/fp_arms_mesh")
L("PTEX arms mats=%s" % [(str(m.material_slot_name), m.material_interface.get_path_name() if m.material_interface else None) for m in sk.materials])
for p in ["/Game/Imported/Guns/ammo/308_case", "/Game/Imported/Guns/ammo/9x19_case", "/Game/Imported/Guns/ammo/556_case", "/Game/Imported/Guns/ammo/50bmg_case"]:
    for a in ar.get_assets_by_path(p, recursive=True):
        o = a.get_asset()
        s = ""
        if isinstance(o, unreal.StaticMesh):
            s = "bounds=%s mats=%s" % (o.get_bounds(), [m.material_interface.get_path_name() if m.material_interface else None for m in o.static_materials])
        L("PTEX ammo %s %s %s" % (a.package_name, o.get_class().get_name(), s))
L("PTEX DONE")
