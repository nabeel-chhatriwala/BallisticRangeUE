# HC-VIEWMODEL (round 4): import the HERO arms (blender/arms_hero -> C:\Users\confido_employee\ue_assets_arms) into
#   /Game/BRWeapons/ArmsHero/<glb name>/ (Interchange: SkeletalMeshes, Skeleton, Materials)  +  /Game/BRWeapons/ArmsHero/Textures
# and build MI_ArmsHero_glove / MI_ArmsHero_sleeve (parent M_BR_Arms, same scalar setup as weapons2 MI_Arms_*; skin + watch
# slots fall back to MI_Arms_* in UBRArmsComponent). Skeletal build settings: keep Blender normals, MikkT tangents.
#   ue_scripts/viewmodel3/shadow.sh py ue_scripts/viewmodel3/import_arms.py 1800
# env ARMS_SKIP_MESH=1 (textures + MIs only), ARMS_UVM_GLOVE / ARMS_UVM_SLEEVE (metres per UV unit, from the bake log)
import os, json, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
SRC = "C:/Users/confido_employee/ue_assets_arms"
ROOT = "/Game/BRWeapons/ArmsHero"
TDIR = ROOT + "/Textures"
MDIR = "/Game/BRWeapons/Materials"
cfg = json.load(open(SRC + "/ue_import.json")) if os.path.exists(SRC + "/ue_import.json") else {}


def imp(src, dest, name=None):
    t = unreal.AssetImportTask()
    t.filename = src; t.destination_path = dest
    if name:
        t.destination_name = name
    t.automated = True; t.save = True; t.replace_existing = True
    AT.import_asset_tasks([t])
    return list(t.imported_object_paths)


if os.environ.get("ARMS_SKIP_MESH", "") != "1":
    d = ROOT + "/fp_arms_hero"
    if eal.does_directory_exist(d):
        eal.delete_directory(d)
    objs = imp(SRC + "/fp_arms_hero.glb", ROOT)
    L("ARMSHERO imported %s" % objs)
    for p in objs:
        a = eal.load_asset(p)
        if isinstance(a, unreal.SkeletalMesh):
            sub = unreal.SkeletalMeshEditorSubsystem()
            try:
                bs = sub.get_lod_build_settings(a, 0)
                for k, v in (("recompute_normals", False), ("recompute_tangents", True), ("use_mikk_t_space", True),
                             ("use_full_precision_u_vs", True), ("use_high_precision_tangent_basis", True)):
                    try:
                        bs.set_editor_property(k, v)
                    except Exception as e:
                        L("ARMSHERO bs %s: %s" % (k, e))
                sub.set_lod_build_settings(a, 0, bs)
                L("ARMSHERO build settings %s" % sub.get_lod_build_settings(a, 0))
            except Exception as e:
                L("ARMSHERO build settings failed: %s (%s)" % (e, [m for m in dir(sub) if "lod" in m.lower()]))
            a.modify()
            eal.save_loaded_asset(a, False)
            L("ARMSHERO skeletal %s bones %d" % (p, a.get_editor_property("skeleton").get_editor_property("bone_tree").__len__() if False else -1))

# textures (settings = the weapons2 originals: albedo / ORM sRGB default compression, normal TC_NORMALMAP, no green flip)
tex = {}
MI_ONLY = os.environ.get("ARMS_MI_ONLY", "") == "1"   # reuse the imported textures, rebuild only the MIs
for f in ([] if MI_ONLY else sorted(os.listdir(SRC + "/textures"))):
    base, ext = os.path.splitext(f)
    if ext.lower() not in (".png", ".jpg") or not base.startswith(("glove_", "sleeve_")):
        continue
    name = "T_ArmsHero_" + base
    imp(SRC + "/textures/" + f, TDIR, name)
    t = eal.load_asset(TDIR + "/" + name)
    if base.endswith("normal"):
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD_NORMAL_MAP)
    else:
        t.set_editor_property("srgb", True)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
    t.set_editor_property("flip_green_channel", False)
    t.set_editor_property("never_stream", True)     # first-person: always full res (4k glove / sleeve)
    eal.save_loaded_asset(t, False)
    tex[base] = t
if MI_ONLY:
    for base in ("glove_albedo", "glove_orm", "glove_normal", "sleeve_albedo", "sleeve_orm", "sleeve_normal"):
        tex[base] = eal.load_asset(TDIR + "/T_ArmsHero_" + base)
L("ARMSHERO textures %s" % sorted(tex))


def make_mi(name, src_mi, scalars, textures, vectors=None):
    path = MDIR + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, MDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    src = eal.load_asset(MDIR + "/" + src_mi)
    MEL.set_material_instance_parent(mi, src.get_editor_property("parent"))
    MEL.clear_all_material_instance_parameters(mi)
    for p in src.get_editor_property("scalar_parameter_values"):
        MEL.set_material_instance_scalar_parameter_value(mi, p.parameter_info.name, p.parameter_value)
    for p in src.get_editor_property("vector_parameter_values"):
        MEL.set_material_instance_vector_parameter_value(mi, p.parameter_info.name, p.parameter_value)
    for p in src.get_editor_property("texture_parameter_values"):
        MEL.set_material_instance_texture_parameter_value(mi, p.parameter_info.name, p.parameter_value)
    for k, v in scalars.items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in textures.items():
        MEL.set_material_instance_texture_parameter_value(mi, k, v)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi, False)
    L("ARMSHERO MI %s" % name)
    return mi


g = cfg.get("glove", {})
make_mi("MI_ArmsHero_glove", "MI_Arms_glove", dict({"UvM": float(os.environ.get("ARMS_UVM_GLOVE", g.get("UvM", 0.377)))}, **g.get("scalars", {})),
        {"AlbedoTex": tex["glove_albedo"], "ORMTex": tex["glove_orm"], "NormalTex": tex["glove_normal"]}, g.get("vectors"))
s = cfg.get("sleeve", {})
make_mi("MI_ArmsHero_sleeve", "MI_Arms_sleeve", dict({"UvM": float(os.environ.get("ARMS_UVM_SLEEVE", s.get("UvM", 0.6)))}, **s.get("scalars", {})),
        {"AlbedoTex": tex["sleeve_albedo"], "ORMTex": tex["sleeve_orm"], "NormalTex": tex["sleeve_normal"]}, s.get("vectors"))
L("ARMSHERO DONE")
