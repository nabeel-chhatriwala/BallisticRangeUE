import unreal
L = unreal.log
ar = unreal.AssetRegistryHelpers.get_asset_registry()
for root in ["/Game/Imported/Guns/ar15", "/Game/Imported/Guns/scope_lpvo", "/Game/BRWeapons/Hero"]:
    for a in ar.get_assets_by_path(root, recursive=True):
        cls = str(a.asset_class_path.asset_name)
        line = "HPROBE %s %s" % (cls, a.package_name)
        if cls == "StaticMesh":
            o = a.get_asset()
            ns = o.get_editor_property("nanite_settings")
            line += " nanite=%s tris=%d mats=%s" % (ns.enabled, unreal.EditorStaticMeshLibrary.get_number_verts(o, 0) if False else 0,
                                                 [str(m.material_slot_name) + ":" + (m.material_interface.get_name() if m.material_interface else "None") for m in o.static_materials])
        L(line)
for t in ["/Game/Imported/Textures/guns/ar15_albedo", "/Game/Imported/Textures/guns/ar15_orm", "/Game/Imported/Textures/guns/ar15_normal"]:
    x = unreal.EditorAssetLibrary.load_asset(t)
    L("HPROBE tex %s srgb=%s cs=%s flip=%s lod=%s mip=%s" % (t, x.get_editor_property("srgb"), x.get_editor_property("compression_settings"),
      x.get_editor_property("flip_green_channel"), x.get_editor_property("lod_group"), x.get_editor_property("mip_gen_settings")))
L("HPROBE DONE")
