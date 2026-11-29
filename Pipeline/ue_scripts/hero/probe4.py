import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.StaticMeshEditorSubsystem()
L("HP4 sub=%s" % sub)
p = "/Game/BRWeapons/Hero/scope_lpvo/StaticMeshes/scope_lpvo_main_mesh"
m = eal.load_asset(p)
bs = sub.get_lod_build_settings(m, 0)
L("HP4 before recompute_normals=%s nanite=%s" % (bs.get_editor_property("recompute_normals"), m.get_editor_property("nanite_settings").enabled))
bs.set_editor_property("recompute_normals", False)
sub.set_lod_build_settings(m, 0, bs)
bs2 = sub.get_lod_build_settings(m, 0)
L("HP4 after set recompute_normals=%s" % bs2.get_editor_property("recompute_normals"))
ns = m.get_editor_property("nanite_settings"); ns.enabled = False
sub.set_nanite_settings(m, ns, True) if hasattr(sub, "set_nanite_settings") else m.set_editor_property("nanite_settings", ns)
L("HP4 after nanite=%s has_set=%s" % (m.get_editor_property("nanite_settings").enabled, hasattr(sub, "set_nanite_settings")))
L("HP4 tris lod0 %s" % (m.get_num_triangles(0)))
m.modify()
eal.save_loaded_asset(m, False)
m2 = eal.load_asset(p)
L("HP4 reload recompute_normals=%s nanite=%s" % (sub.get_lod_build_settings(m2, 0).get_editor_property("recompute_normals"), m2.get_editor_property("nanite_settings").enabled))
L("HP4 DONE")
