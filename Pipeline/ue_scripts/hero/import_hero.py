# HERO weapon assets (round 3): import C:\Users\confido_employee\ue_assets_hero\<id>\<id>.glb + tex/*.png into
# /Game/BRWeapons/Hero/<id>/ (StaticMeshes + Materials from Interchange) and /Game/BRWeapons/Hero/Textures/<id>/,
# then build MI_Gun_<material> (parent M_BR_Gun, same inputs as weapons2/build_content2.py) for every baked texture set,
# and point the static-mesh slots at those MIs (the viewmodel also maps slot material X -> MI_Gun_X by name).
# usage: HERO_IDS=ar15,scope_lpvo WSLENV=HERO_IDS ue-py /mnt/c/Users/confido_employee/ue_scripts/hero/import_hero.py
# Texture conventions: albedo sRGB RGBA (alpha = material class / 7) BC7; ORM linear masks (R AO, G rough, B metal);
# normal = Blender bake (OpenGL, green up) -> flip_green_channel = True so UE samples DirectX (green down); FlipGreen = 0.
import os, json, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
SRC = "C:/Users/confido_employee/ue_assets_hero"
ROOT = "/Game/BRWeapons/Hero"
MDIR = "/Game/BRWeapons/Materials"
IDS = [s for s in os.environ.get("HERO_IDS", "ar15").split(",") if s]
SKIP_MESH = os.environ.get("HERO_SKIP_MESH", "") == "1"
SKIP_TEX = os.environ.get("HERO_SKIP_TEX", "") == "1"
TC = unreal.TextureCompressionSettings


def imp(src, dest, name=None):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    if name: t.destination_name = name
    t.automated = True; t.save = True; t.replace_existing = True
    AT.import_asset_tasks([t])
    return list(t.imported_object_paths)


# per-id MI tuning (scalars on top of the defaults below)
TUNE = json.load(open("C:/Users/confido_employee/ue_scripts/hero/mi_tune.json")) if os.path.exists("C:/Users/confido_employee/ue_scripts/hero/mi_tune.json") else {}


def make_mi(name, parent, scalars, textures, vectors=None):
    path = MDIR + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if mi is None:
        mi = AT.create_asset(name, MDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.clear_all_material_instance_parameters(mi)
    for k, v in scalars.items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in textures.items():
        MEL.set_material_instance_texture_parameter_value(mi, k, v)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi)
    return mi


def fix_tex(t, kind):
    t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WEAPON if hasattr(unreal.TextureGroup, "TEXTUREGROUP_WEAPON") else unreal.TextureGroup.TEXTUREGROUP_WORLD)
    if kind == "albedo":
        t.set_editor_property("srgb", True)
        t.set_editor_property("compression_settings", TC.TC_BC7)
    elif kind == "orm":
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", TC.TC_MASKS)
    elif kind == "normal":
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", TC.TC_NORMALMAP)
        t.set_editor_property("flip_green_channel", True)
    eal.save_loaded_asset(t)


master = eal.load_asset(MDIR + "/M_BR_Gun")
for gid in IDS:
    src = "%s/%s" % (SRC, gid)
    dest = "%s/%s" % (ROOT, gid)
    tdest = "%s/Textures/%s" % (ROOT, gid)
    if not SKIP_MESH:
        if eal.does_directory_exist(dest):
            eal.delete_directory(dest)          # node names may change between builds: no stale meshes
        objs = imp("%s/%s.glb" % (src, gid), ROOT)       # Interchange adds the <gid>/ folder itself
        L("HERO import %s.glb -> %d objects" % (gid, len(objs)))
    # textures
    sets = {}
    for f in sorted(os.listdir(src + "/tex")):
        if not f.endswith(".png") or f.endswith("_cls.png"):
            continue
        base = f[:-4]
        kind = base.rsplit("_", 1)[1]
        sname = base.rsplit("_", 1)[0]
        if kind not in ("albedo", "orm", "normal"):
            continue
        p = tdest + "/" + base
        if not SKIP_TEX or not eal.does_asset_exist(p):
            imp(src + "/tex/" + f, tdest)
            fix_tex(eal.load_asset(p), kind)
        sets.setdefault(sname, {})[kind] = eal.load_asset(p)
    # MIs per texture set: glTF material "<set>_atlas" -> MI_Gun_<set>_atlas
    for sname, tx in sets.items():
        if len(tx) < 3:
            L("HERO incomplete set %s %s" % (sname, list(tx))); continue
        sc = {"UseTex": 1.0, "ArmIsMasks": 1.0, "FlipGreen": 0.0, "ClsMode": 1.0, "RoughContrast": 1.3}
        sc.update(TUNE.get(gid, {}).get("scalars", {}))
        sc.update(TUNE.get(sname, {}).get("scalars", {}))
        mi = make_mi("MI_Gun_%s_atlas" % sname, master, sc,
                     {"BaseColorTex": tx["albedo"], "ARMMaskTex": tx["orm"], "NormalTex": tx["normal"]},
                     TUNE.get(sname, {}).get("vectors"))
        L("HERO MI_Gun_%s_atlas %s" % (sname, sc))
    # static mesh slots -> MIs (so the meshes also look right outside the viewmodel component)
    if not SKIP_MESH:
        for a in unreal.AssetRegistryHelpers.get_asset_registry().get_assets_by_path(dest + "/StaticMeshes", recursive=False):
            m = a.get_asset()
            if not isinstance(m, unreal.StaticMesh):
                continue
            ns = m.get_editor_property("nanite_settings"); ns.enabled = True
            m.set_editor_property("nanite_settings", ns)
            # keep Blender's weighted / hardened split normals (Interchange default recomputes them -> faceted, seams);
            # MikkTSpace tangents from those normals = the tangent frame the Blender normal bake used
            bs = unreal.EditorStaticMeshLibrary.get_lod_build_settings(m, 0)
            bs.set_editor_property("recompute_normals", False)
            bs.set_editor_property("recompute_tangents", True)
            bs.set_editor_property("use_mikk_t_space", True)
            bs.set_editor_property("use_full_precision_u_vs", True)
            bs.set_editor_property("use_high_precision_tangent_basis", True)
            bs.set_editor_property("generate_lightmap_u_vs", False)
            bs.set_editor_property("remove_degenerates", False)
            unreal.EditorStaticMeshLibrary.set_lod_build_settings(m, 0, bs)
            mats = m.static_materials
            for i, sm in enumerate(mats):
                src_m = sm.material_interface
                if src_m is None:
                    continue
                cand = MDIR + "/MI_Gun_" + src_m.get_name()
                if eal.does_asset_exist(cand):
                    sm.material_interface = eal.load_asset(cand)
                    mats[i] = sm
            m.set_editor_property("static_materials", mats)
            eal.save_loaded_asset(m)
            L("HERO mesh %s mats=%s" % (m.get_name(), [x.material_interface.get_name() if x.material_interface else None for x in m.static_materials]))
L("HERO DONE")
