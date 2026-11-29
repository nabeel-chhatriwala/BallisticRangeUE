# HERO weapons: re-import the two Poly Haven scan guns (m700 = bolt_action_rifle_7_62, p17 = service_pistol) with
# Blender's normals KEPT (Interchange default recomputes them) and the upgraded textures from
# C:\Users\confido_employee\ue_assets_hero\<id>\tex (m700: 8K calibrated + sharpened scan set, 4K accessories; p17: sharpened
# 4K scan set). New MIs = duplicates of the round-3 MIs (same M_BR_Gun parameters) with the new textures.
# usage: HERO_IDS=m700,p17 WSLENV=HERO_IDS ue-py /mnt/c/Users/confido_employee/ue_scripts/hero/import_scan.py
import os, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
ROOT = "/Game/BRWeapons/Hero"
MDIR = "/Game/BRWeapons/Materials"
SRC = "C:/Users/confido_employee/ue_assets_hero"
GODOT = "C:/Users/confido_employee/BallisticRange/guns"
TC = unreal.TextureCompressionSettings
IDS = [s for s in os.environ.get("HERO_IDS", "m700,p17").split(",") if s]

# id -> {glTF material: (new MI, source MI to duplicate, {param: texture file stem}, extra scalars)}
CFG = {
    "m700": {"m700_scan_atlas": ("MI_Gun_m700h_scan_atlas", "MI_Gun_m700_scan_atlas",
                                 {"BaseColorTex": "m700h_scan_albedo", "ARMMaskTex": "m700h_scan_arm", "NormalTex": "m700h_scan_normal",
                                  "ClassTex": "m700h_scan_cls"}, {"ArmIsMasks": 1.0, "FlipGreen": 0.0}),
             "m700_acc_atlas": ("MI_Gun_m700h_acc_atlas", "MI_Gun_m700_acc_atlas",
                                {"BaseColorTex": "m700h_acc_albedo", "ARMMaskTex": "m700h_acc_arm", "NormalTex": "m700h_acc_normal",
                                 "ClassTex": "m700h_acc_cls"}, {"ArmIsMasks": 1.0, "FlipGreen": 0.0})},
    "p17": {"p17_scan_atlas": ("MI_Gun_p17h_scan_atlas", "MI_Gun_p17_scan_atlas",
                               {"BaseColorTex": "p17h_scan_diff", "ARMMaskTex": "p17h_scan_arm", "NormalTex": "p17h_scan_nor_gl"},
                               {"ArmIsMasks": 1.0, "FlipGreen": 0.0})},
}


def imp(src, dest):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    t.automated = True; t.save = True; t.replace_existing = True
    AT.import_asset_tasks([t])
    return list(t.imported_object_paths)


def tex_settings(t, stem):
    t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WEAPON if hasattr(unreal.TextureGroup, "TEXTUREGROUP_WEAPON") else unreal.TextureGroup.TEXTUREGROUP_WORLD)
    if stem.endswith("_cls"):
        # class ids: exact byte values, sampled with Load() -> uncompressed, no mips, no filtering, sRGB like the round-2 maps
        ref = eal.load_asset("/Game/Imported/Textures/guns/m700_scan_cls")
        for k in ("srgb", "compression_settings", "mip_gen_settings", "filter"):
            try:
                t.set_editor_property(k, ref.get_editor_property(k))
            except Exception as e:
                L("HEROSCAN cls prop %s: %s" % (k, e))
        t.set_editor_property("lod_group", ref.get_editor_property("lod_group"))
    elif stem.endswith(("_arm", "_orm")):
        t.set_editor_property("srgb", False); t.set_editor_property("compression_settings", TC.TC_MASKS)
    elif stem.endswith(("_normal", "_nor_gl")):
        t.set_editor_property("srgb", False); t.set_editor_property("compression_settings", TC.TC_NORMALMAP)
        t.set_editor_property("flip_green_channel", True)
    else:
        t.set_editor_property("srgb", True); t.set_editor_property("compression_settings", TC.TC_DEFAULT)
    eal.save_loaded_asset(t)


def fix_mesh(m, slot_map):
    ns = m.get_editor_property("nanite_settings"); ns.enabled = True
    m.set_editor_property("nanite_settings", ns)
    bs = unreal.EditorStaticMeshLibrary.get_lod_build_settings(m, 0)
    for k, v in (("recompute_normals", False), ("recompute_tangents", True), ("use_mikk_t_space", True), ("use_full_precision_u_vs", True),
                 ("use_high_precision_tangent_basis", True), ("generate_lightmap_u_vs", False), ("remove_degenerates", False)):
        bs.set_editor_property(k, v)
    unreal.EditorStaticMeshLibrary.set_lod_build_settings(m, 0, bs)
    mats = m.static_materials
    for i, sm in enumerate(mats):
        mi = sm.material_interface
        if mi is None:
            continue
        nm = mi.get_name()
        tgt = slot_map.get(nm) or (MDIR + "/MI_Gun_" + nm if eal.does_asset_exist(MDIR + "/MI_Gun_" + nm) else None)
        if tgt:
            sm.material_interface = eal.load_asset(tgt); mats[i] = sm
    m.set_editor_property("static_materials", mats)
    eal.save_loaded_asset(m)
    L("HEROSCAN mesh %s mats=%s" % (m.get_name(), [x.material_interface.get_name() if x.material_interface else None for x in m.static_materials]))


for gid in IDS:
    dest = "%s/%s" % (ROOT, gid)
    if eal.does_directory_exist(dest):
        eal.delete_directory(dest)
    objs = imp("%s/%s.glb" % (GODOT, gid), ROOT)
    L("HEROSCAN import %s.glb -> %d objects" % (gid, len(objs)))
    tdest = "%s/Textures/%s" % (ROOT, gid)
    slot_map = {}
    for gm, (mi_name, src_mi, texs, sc) in CFG.get(gid, {}).items():
        loaded = {}
        for p, stem in texs.items():
            f = None
            for ext in (".png", ".jpg"):
                if os.path.exists("%s/%s/tex/%s%s" % (SRC, gid, stem, ext)):
                    f = "%s/%s/tex/%s%s" % (SRC, gid, stem, ext); break
            if f is None:
                L("HEROSCAN missing %s" % stem); continue
            imp(f, tdest)
            t = eal.load_asset(tdest + "/" + stem)
            tex_settings(t, stem)
            loaded[p] = t
        path = MDIR + "/" + mi_name
        if eal.does_asset_exist(path):
            eal.delete_asset(path)
        mi = eal.duplicate_asset(MDIR + "/" + src_mi, path)
        for k, v in sc.items():
            MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
        for p, t in loaded.items():
            MEL.set_material_instance_texture_parameter_value(mi, p, t)
        MEL.update_material_instance(mi)
        eal.save_loaded_asset(mi)
        slot_map[gm] = path
        L("HEROSCAN %s <- %s textures %s" % (mi_name, src_mi, list(loaded)))
    for a in unreal.AssetRegistryHelpers.get_asset_registry().get_assets_by_path(dest + "/StaticMeshes", recursive=False):
        m = a.get_asset()
        if isinstance(m, unreal.StaticMesh):
            fix_mesh(m, slot_map)
L("HEROSCAN DONE")
