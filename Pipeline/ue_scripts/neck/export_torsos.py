# W9 NECK: export the in-game torso/head section meshes to FBX (read-only) + LOD / morph info -> out/export_info.json
import unreal, json, os
OUT = r"C:\Users\confido_employee\ue_scripts\neck\out"
eal = unreal.EditorAssetLibrary
ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
ASSETS = {
 "m02_torso": "/Game/BRHuman/m02/SKM_BRH_m02_torso", "f02_torso": "/Game/BRHuman/f02/SKM_BRH_f02_torso",
 "m04h_torso": "/Game/BRHuman2/m04h/SKM_BRH_m04h_torso", "m01h_torso": "/Game/BRHuman2/m01h/SKM_BRH_m01h_torso",
 "m02_head": "/Game/BRHuman3/m02/SKM_BRH_m02_head", "f02_head": "/Game/BRHuman3/f02/SKM_BRH_f02_head",
 "m04h_head": "/Game/BRHuman3/m04h/SKM_BRH_m04h_head",
}
info = {}
for k, p in ASSETS.items():
    m = eal.load_asset(p)
    if m is None:
        info[k] = "missing"; continue
    d = {"lods": ss.get_lod_count(m), "verts": [ss.get_num_verts(m, i) for i in range(ss.get_lod_count(m))],
         "morphs": len(m.get_editor_property("morph_targets") or []),
         "mats": [str(x.get_editor_property("material_slot_name")) for x in m.get_editor_property("materials")]}
    try:
        d["lod_settings"] = str(m.get_editor_property("lod_settings").get_path_name()) if m.get_editor_property("lod_settings") else None
    except Exception as e:
        d["lod_settings"] = str(e)
    try:
        ai = m.get_editor_property("asset_import_data")
        d["src"] = [str(f) for f in ai.extract_filenames()] if ai else None
    except Exception as e:
        d["src"] = str(e)
    t = unreal.AssetExportTask()
    t.object = m; t.filename = os.path.join(OUT, k + ".fbx"); t.automated = True; t.prompt = False; t.replace_identical = True
    o = unreal.FbxExportOption(); o.set_editor_property("export_morph_targets", False); o.set_editor_property("level_of_detail", False)
    o.set_editor_property("ascii", False)
    t.options = o
    d["export_ok"] = unreal.Exporter.run_asset_export_task(t)
    info[k] = d
    unreal.log("BRNECK %s %s" % (k, d))
json.dump(info, open(os.path.join(OUT, "export_info.json"), "w"), indent=1)
unreal.log("BRNECK DONE")
