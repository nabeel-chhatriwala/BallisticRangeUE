import unreal
L = unreal.log
for p in ["/Game/BRWeapons/Hero/ar15/StaticMeshes/ar15_stock_mesh", "/Game/Imported/Guns/ar15/StaticMeshes/ar15_mesh"]:
    m = unreal.EditorAssetLibrary.load_asset(p)
    sm = unreal.StaticMeshEditorSubsystem() if False else None
    try:
        bs = unreal.EditorStaticMeshLibrary.get_lod_build_settings(m, 0)
    except Exception as e:
        bs = None; L("HP2 err %s" % e)
    if bs:
        for k in ("recompute_normals", "recompute_tangents", "use_mikk_t_space", "compute_weighted_normals", "remove_degenerates", "use_full_precision_u_vs", "use_high_precision_tangent_basis", "generate_lightmap_u_vs"):
            try:
                L("HP2 %s %s=%s" % (p.split('/')[-1], k, bs.get_editor_property(k)))
            except Exception as e:
                L("HP2 %s %s ERR" % (p, k))
    ns = m.get_editor_property("nanite_settings")
    L("HP2 nanite %s" % [(k, ns.get_editor_property(k)) for k in ("enabled", "position_precision", "keep_percent_triangles", "fallback_percent_triangles") if hasattr(ns, k) or True])
L("HP2 DONE")
