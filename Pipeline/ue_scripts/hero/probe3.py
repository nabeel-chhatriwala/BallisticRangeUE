import unreal
L = unreal.log
SML = unreal.EditorStaticMeshLibrary
for p in ["/Game/BRWeapons/Hero/scope_lpvo/StaticMeshes/scope_lpvo_main_mesh", "/Game/BRWeapons/Hero/ar15/StaticMeshes/ar15_stock_mesh",
          "/Game/BRWeapons/Hero/ar15/StaticMeshes/ar15_upper_mesh"]:
    m = unreal.EditorAssetLibrary.load_asset(p)
    n = SML.get_lod_count(m)
    L("HP3 %s lods=%d verts0=%d tris0=%s nanite=%s" % (p.split('/')[-1], n, SML.get_number_verts(m, 0),
      m.get_num_triangles(0) if hasattr(m, 'get_num_triangles') else '?', m.get_editor_property('nanite_settings').enabled))
    for i in range(n):
        L("HP3   lod%d verts=%d" % (i, SML.get_number_verts(m, i)))
    try:
        rs = SML.get_lod_reduction_settings(m, 0)
        L("HP3   reduction pct_tris=%s" % rs.get_editor_property("percent_triangles"))
    except Exception as e:
        L("HP3   red err %s" % e)
    bs = SML.get_lod_build_settings(m, 0)
    L("HP3   recompute_normals=%s" % bs.get_editor_property("recompute_normals"))
L("HP3 DONE")
