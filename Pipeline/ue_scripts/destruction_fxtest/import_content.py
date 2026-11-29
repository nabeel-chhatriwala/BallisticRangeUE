# FXTEST: imports the destruction FX content into NEW folders only (idempotent, replace_existing):
#   /Game/BRDestruction/FX     T_BRD_* decal textures (+ _N normals), M_BRD_Decal (deferred decal master: Tex rgb*Tint, Tex.a*Opacity,
#                              NormalTex, Metallic, Roughness), MI_BRD_Decal{Crack,Powder,MetalHole,GlassCrack,Stress,Crater}
#   /Game/BRDestruction/Audio  SW_dest_* sound waves (gen_audio.py)
# Run headless on the FXTEST shadow (Content = junction to the real project):  see run_import.sh
import glob
import os
import unreal

L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
SRC = "C:/Users/confido_employee/ue_scripts/destruction_fxtest/"
FX = "/Game/BRDestruction/FX"
AUD = "/Game/BRDestruction/Audio"
ONLY = os.environ.get("BRD_ONLY", "")


def want(k):
    return not ONLY or k in ONLY.split(",")


for d in (FX, AUD):
    if not eal.does_directory_exist(d):
        eal.make_directory(d)


def task(src, dest_dir, name):
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", src)
    t.set_editor_property("destination_path", dest_dir)
    t.set_editor_property("destination_name", name)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("automated", True)
    t.set_editor_property("save", True)
    return t


if want("tex"):
    tasks = [task(f, FX, os.path.basename(f)[:-4]) for f in sorted(glob.glob(SRC + "decals/T_BRD_*.png"))]
    AT.import_asset_tasks(tasks)
    n = 0
    for f in sorted(glob.glob(SRC + "decals/T_BRD_*.png")):
        name = os.path.basename(f)[:-4]
        t = eal.load_asset(FX + "/" + name)
        if not t:
            L("BRD import: texture %s missing" % name)
            continue
        n += 1
        if name.endswith("_N"):
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            t.set_editor_property("srgb", False)
        else:
            t.set_editor_property("srgb", True)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        eal.save_loaded_asset(t)
    L("BRD import: %d textures" % n)

if want("mat"):
    path = FX + "/M_BRD_Decal"
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
    else:
        m = AT.create_asset("M_BRD_Decal", FX, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    tex = eal.load_asset(FX + "/T_BRD_Crack")
    nrm = eal.load_asset(FX + "/T_BRD_Crack_N")
    uv = MEL.create_material_expression(m, unreal.MaterialExpressionTextureCoordinate, -1100, 0)
    ta = MEL.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -800, -250)
    ta.set_editor_property("parameter_name", "Tex")
    ta.set_editor_property("texture", tex)
    tn = MEL.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -800, 250)
    tn.set_editor_property("parameter_name", "NormalTex")
    tn.set_editor_property("texture", nrm)
    tn.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    MEL.connect_material_expressions(uv, "", ta, "UVs")
    MEL.connect_material_expressions(uv, "", tn, "UVs")
    tint = MEL.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -800, -450)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1, 1, 1, 1))
    mul = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -450, -300)
    MEL.connect_material_expressions(ta, "RGB", mul, "A")
    MEL.connect_material_expressions(tint, "", mul, "B")
    MEL.connect_material_property(mul, "", MP.MP_BASE_COLOR)
    op = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -800, -50)
    op.set_editor_property("parameter_name", "Opacity")
    op.set_editor_property("default_value", 1.0)
    mo = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -450, -100)
    MEL.connect_material_expressions(ta, "A", mo, "A")
    MEL.connect_material_expressions(op, "", mo, "B")
    MEL.connect_material_property(mo, "", MP.MP_OPACITY)
    for i, (pn, dv, prop) in enumerate((("Metallic", 0.0, MP.MP_METALLIC), ("Roughness", 0.85, MP.MP_ROUGHNESS))):
        s = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -450, 100 + i * 120)
        s.set_editor_property("parameter_name", pn)
        s.set_editor_property("default_value", dv)
        MEL.connect_material_property(s, "", prop)
    MEL.connect_material_property(tn, "RGB", MP.MP_NORMAL)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)
    mis = {
        "MI_BRD_DecalCrack": ("T_BRD_Crack", {"Roughness": 0.9}),
        "MI_BRD_DecalCrater": ("T_BRD_Crater", {"Roughness": 0.95}),
        "MI_BRD_DecalPowder": ("T_BRD_Powder", {"Roughness": 1.0, "Opacity": 0.8}),
        "MI_BRD_DecalMetalHole": ("T_BRD_MetalHole", {"Roughness": 0.38, "Metallic": 0.85}),
        "MI_BRD_DecalGlassCrack": ("T_BRD_GlassCrack", {"Roughness": 0.25}),
        "MI_BRD_DecalStress": ("T_BRD_Stress", {"Roughness": 0.6}),
    }
    for name, (tx, sc) in mis.items():
        p = FX + "/" + name
        mi = eal.load_asset(p) if eal.does_asset_exist(p) else AT.create_asset(name, FX, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        MEL.set_material_instance_parent(mi, m)
        MEL.clear_all_material_instance_parameters(mi)
        MEL.set_material_instance_texture_parameter_value(mi, "Tex", eal.load_asset(FX + "/" + tx))
        MEL.set_material_instance_texture_parameter_value(mi, "NormalTex", eal.load_asset(FX + "/" + tx + "_N"))
        for k, v in sc.items():
            MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
        MEL.update_material_instance(mi)
        eal.save_loaded_asset(mi)
    L("BRD import: decal material + %d MIs" % len(mis))

if want("audio"):
    fs = sorted(glob.glob(SRC + "audio/dest_*.wav"))
    tasks = [task(f, AUD, "SW_" + os.path.basename(f)[:-4]) for f in fs]
    AT.import_asset_tasks(tasks)
    ok = sum(1 for t in tasks if list(t.get_editor_property("imported_object_paths")))
    L("BRD import: audio %d / %d" % (ok, len(tasks)))

L("BRD import DONE")
