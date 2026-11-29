# WORLD3: keep the authored (Blender / Poly Haven) split normals on every range structure / prop / hero mesh.
# Interchange glTF imported them with Build Settings "Recompute Normals" ON (faceted shading, dashed seams; the baked normal
# maps were made against the Blender normals). Per mesh LOD0: recompute_normals False, MikkT tangents, full-precision UVs,
# high-precision tangent basis. Nanite state unchanged except NANITE_ON list (re-test of the shed roof).
# Uses a constructed StaticMeshEditorSubsystem (get_editor_subsystem returns None in -run=pythonscript; see HERO-WEAPONS BOARD
# note / ue_scripts/hero/mesh_settings.py).   run.sh cpu fix_normals.py   (W3SHOTS=root1,root2 limits the roots)
import json, os, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
SUB = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.StaticMeshEditorSubsystem()
HERE = "C:/Users/confido_employee/ue_scripts/world3"
ARGS = json.load(open(HERE + "/_args.json")) if os.path.exists(HERE + "/_args.json") else {}
ROOTS = [s for s in (ARGS.get("shots") or "").split(",") if s] or [
    "/Game/Range/Hero/Rebake", "/Game/Range/Hero/Targets", "/Game/Range/Hero/Rocks",
    "/Game/Imported/Range/Models/structures", "/Game/Imported/Range/Models/props", "/Game/Range/Content/Dump"]
NANITE_ON = ["shed_roof"]
reg = unreal.AssetRegistryHelpers.get_asset_registry()
log = {}
n = 0
for root in ROOTS:
    for ad in reg.get_assets_by_path(root, recursive=True):
        if str(ad.asset_class_path.asset_name) != "StaticMesh":
            continue
        m = ad.get_asset()
        name = m.get_name()
        if name.endswith("-colonly") or name.endswith("_colonly"):
            continue
        bs = SUB.get_lod_build_settings(m, 0)
        was = bs.get_editor_property("recompute_normals")
        for k, v in (("recompute_normals", False), ("recompute_tangents", True), ("use_mikk_t_space", True), ("use_full_precision_u_vs", True),
                     ("use_high_precision_tangent_basis", True), ("remove_degenerates", False)):
            bs.set_editor_property(k, v)
        SUB.set_lod_build_settings(m, 0, bs)
        if name in NANITE_ON:
            ns = m.get_editor_property("nanite_settings"); ns.enabled = True
            SUB.set_nanite_settings(m, ns, True)
        m.modify()
        eal.save_loaded_asset(m, False)
        now = SUB.get_lod_build_settings(m, 0).get_editor_property("recompute_normals")
        log[m.get_path_name().split(".")[0]] = {"was_recompute": was, "now": now, "nanite": m.get_editor_property("nanite_settings").enabled}
        n += 1
json.dump(log, open(HERE + "/normals_fixed.json", "w"), indent=0)
L("W3NRM fixed %d meshes, previously recomputing: %d, still recomputing: %d" % (n, sum(1 for v in log.values() if v["was_recompute"]),
                                                                              sum(1 for v in log.values() if v["now"])))
