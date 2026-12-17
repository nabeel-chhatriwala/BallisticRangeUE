# W10 MHWEAR (read-only): export the MetaHuman archetype body + default garment meshes to FBX, dump skeleton ref poses.
import unreal, json, os
OUT = r"C:\Users\confido_employee\ue_scripts\wear\out\mh_export"
os.makedirs(OUT, exist_ok=True)
L = lambda s: unreal.log("MHWEAR " + s)
eal = unreal.EditorAssetLibrary
ar = unreal.AssetRegistryHelpers.get_asset_registry()
APE = unreal.AnimPoseExtensions
res = {"assets": {}, "skel": {}}
# 1. inventory of the default garment + body folders
for folder in ["/MetaHumanCharacter/Optional/Clothing", "/MetaHumanCharacter/Body"]:
    for p in eal.list_assets(folder, recursive=True, include_folder=False):
        d = ar.get_asset_by_object_path(p) if hasattr(ar, "get_asset_by_object_path") else None
        cls = str(d.asset_class_path.asset_name) if d else "?"
        res["assets"][p] = cls
L("inventory %d" % len(res["assets"]))
EXP = ["/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body",
       "/MetaHumanCharacter/Optional/Clothing/DefaultGarment/SourceBodies/archetype_SkelMesh"]
for p, c in res["assets"].items():
    if ("bodyShapeA/Meshes/" in p and ("LOD0" in p or "combined" in p)) or "DF_mtd_archetype_Import" in p:
        if c in ("SkeletalMesh", "StaticMesh"):
            EXP.append(p.split(".")[0])
res["exported"] = {}
for p in EXP:
    a = eal.load_asset(p)
    if a is None:
        L("missing " + p); continue
    name = p.split("/")[-1]
    t = unreal.AssetExportTask()
    t.object = a; t.filename = os.path.join(OUT, name + ".fbx"); t.automated = True; t.prompt = False; t.replace_identical = True
    t.exporter = unreal.SkeletalMeshExporterFBX() if isinstance(a, unreal.SkeletalMesh) else unreal.StaticMeshExporterFBX()
    try:
        opt = unreal.FbxExportOption(); opt.set_editor_property("level_of_detail", False); opt.set_editor_property("collision", False)
        t.options = opt
    except Exception as e:
        L("opt " + str(e))
    ok = unreal.Exporter.run_asset_export_task(t)
    info = {"ok": bool(ok), "class": a.get_class().get_name()}
    if isinstance(a, unreal.SkeletalMesh):
        sk = a.get_editor_property("skeleton")
        info["skeleton"] = sk.get_path_name() if sk else None
        info["mats"] = [str(x.get_editor_property("material_slot_name")) for x in a.get_editor_property("materials")]
        try:
            pose = APE.get_reference_pose(sk)
            names = [str(n) for n in APE.get_bone_names(pose)]
            bones = {}
            for n in names:
                W = APE.get_ref_bone_pose(pose, n, unreal.AnimPoseSpaces.WORLD)
                par = str(APE.get_parent_bone_name(pose, n)) if hasattr(APE, "get_parent_bone_name") else ""
                bones[n] = {"parent": par, "wq": [W.rotation.x, W.rotation.y, W.rotation.z, W.rotation.w], "wt": [W.translation.x, W.translation.y, W.translation.z]}
            res["skel"][name] = {"skeleton": info["skeleton"], "order": names, "bones": bones}
        except Exception as e:
            L("pose " + str(e))
    res["exported"][p] = info
    L("export %s %s" % (p, info))
json.dump(res, open(os.path.join(OUT, "export.json"), "w"), indent=1)
L("done")
