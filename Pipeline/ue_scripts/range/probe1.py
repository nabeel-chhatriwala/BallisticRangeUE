import unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
def info(path):
    sm = eal.load_asset(path)
    if not sm:
        L("PROBE missing %s" % path); return
    bb = sm.get_bounding_box()
    L("PROBE SM %s min=%s max=%s lods=%d" % (path, bb.min, bb.max, sm.get_num_lods()))
    try:
        ns = sm.get_editor_property("nanite_settings")
        L("PROBE   nanite enabled=%s" % ns.get_editor_property("enabled"))
    except Exception as e:
        L("PROBE   nanite err %s" % e)
    for i, m in enumerate(sm.static_materials):
        mi = m.material_interface
        L("PROBE   slot %d %s -> %s (%s)" % (i, m.material_slot_name, mi.get_path_name() if mi else None, mi.get_class().get_name() if mi else None))
        if mi and isinstance(mi, unreal.MaterialInstance):
            par = mi.get_editor_property("parent")
            L("PROBE     parent %s" % (par.get_path_name() if par else None))
            for tp in mi.get_editor_property("texture_parameter_values"):
                L("PROBE     tex %s = %s" % (tp.parameter_info.name, tp.parameter_value.get_path_name() if tp.parameter_value else None))
            for sp in mi.get_editor_property("scalar_parameter_values"):
                L("PROBE     scalar %s = %s" % (sp.parameter_info.name, sp.parameter_value))
            for vp in mi.get_editor_property("vector_parameter_values"):
                L("PROBE     vec %s = %s" % (vp.parameter_info.name, vp.parameter_value))
            sw = mi.get_editor_property("static_parameters") if hasattr(mi, "static_parameters") else None

base = "/Game/Imported/Range/Models/"
for p in ["structures/shed/StaticMeshes/shed_post_front0", "structures/shed/StaticMeshes/shed_post_front5",
          "structures/shed/StaticMeshes/shed_slab", "structures/shed/StaticMeshes/shed_roof",
          "structures/bench/StaticMeshes/bench", "structures/marker_post/StaticMeshes/marker_post"]:
    info(base + p)
for d in ["veg", "props/Barrel_01", "props/modular_chainlink_fence", "ground/cover", "structures/timber_backstop"]:
    assets = eal.list_assets(base + d, recursive=True, include_folder=False)
    L("PROBE DIR %s n=%d" % (d, len(assets)))
    for a in assets[:60]:
        L("PROBE   %s" % a)
for p in eal.list_assets(base + "veg", recursive=True, include_folder=False):
    if "fir_a_lod0" in p and ".fir" in p:
        pass
vs = [a for a in eal.list_assets(base + "veg", recursive=True) if "/StaticMeshes/" in a]
for a in vs[:3]:
    info(a.split(".")[0])
L("PROBE maps %s" % eal.list_assets("/Game/Maps", recursive=True) if eal.does_directory_exist("/Game/Maps") else "PROBE no maps dir")
for n in ["MaterialEditingLibrary", "StaticMeshEditorSubsystem", "LevelEditorSubsystem", "EditorLevelUtils",
          "HierarchicalInstancedStaticMeshComponent", "InstancedStaticMeshComponent", "LevelStreamingDynamic", "EditorActorSubsystem",
          "UnrealEditorSubsystem", "AutomationLibrary", "MaterialExpressionTextureSampleParameter2D", "NaniteSettings"]:
    L("PROBE api %s %s" % (n, hasattr(unreal, n)))
L("PROBE nanite fields %s" % [m for m in dir(unreal.MeshNaniteSettings) if not m.startswith("_")])
L("PROBE DONE")
