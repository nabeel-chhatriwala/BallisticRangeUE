# W13 MISSIONS-A: content for Act I under /Game/BRCampaign/Set/Act1 ONLY (headless UnrealEditor-Cmd -run=pythonscript on the missa
# shadow; Content is a junction into the real project). Idempotent: re-running replaces our own assets.
#   T_A1_IPSC / T_A1_Banner / T_A1_Placard   source PNGs from ~/.cache/ue_destruction/wave13/missa/tools/gen_act1_textures.py
#   MI_A1_IPSC / MI_A1_Banner / MI_A1_Placard  children of /Game/Range/Materials/M_BR_PBR (BaseColorTex set)
#   M_A1_Glint   unlit emissive "glint" with a slow twinkle (params Glow, Rate, Color) for the m3 reflective tab
import unreal
L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
DIR = "/Game/BRCampaign/Set/Act1"
SRC = "C:/Users/confido_employee/ue_scripts/campaign_act1/"
if not eal.does_directory_exist(DIR):
    eal.make_directory(DIR)
saved = []
def save(a):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(DIR), p
    eal.save_asset(p, only_if_is_dirty=False)
    saved.append(p)
# textures
for name in ("T_A1_IPSC", "T_A1_Banner", "T_A1_Placard"):
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", SRC + name + ".png")
    t.set_editor_property("destination_path", DIR)
    t.set_editor_property("destination_name", name)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("automated", True)
    t.set_editor_property("save", False)
    AT.import_asset_tasks([t])
    tex = eal.load_asset(DIR + "/" + name)
    tex.set_editor_property("srgb", True)
    tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
    save(tex)
# material instances of M_BR_PBR
parent = eal.load_asset("/Game/Range/Materials/M_BR_PBR")
for mi_name, tex_name, rough in (("MI_A1_IPSC", "T_A1_IPSC", 0.92), ("MI_A1_Banner", "T_A1_Banner", 0.85), ("MI_A1_Placard", "T_A1_Placard", 0.6)):
    path = DIR + "/" + mi_name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(mi_name, DIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.set_material_instance_texture_parameter_value(mi, "BaseColorTex", eal.load_asset(DIR + "/" + tex_name))
    MEL.set_material_instance_scalar_parameter_value(mi, "Roughness", rough)
    MEL.set_material_instance_scalar_parameter_value(mi, "Metallic", 0.0)
    MEL.set_material_instance_vector_parameter_value(mi, "BaseTint", unreal.LinearColor(1, 1, 1, 1))
    MEL.update_material_instance(mi)
    save(mi)
    L("MISSA MI %s params: %s" % (mi_name, [str(p) for p in MEL.get_texture_parameter_names(parent)]))
# glint material
gp = DIR + "/M_A1_Glint"
if eal.does_asset_exist(gp):
    eal.delete_asset(gp)
m = AT.create_asset("M_A1_Glint", DIR, unreal.Material, unreal.MaterialFactoryNew())
m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
col = MEL.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -900, 0)
col.set_editor_property("parameter_name", "Color")
col.set_editor_property("default_value", unreal.LinearColor(1.0, 0.93, 0.78, 1))
glow = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -900, 200)
glow.set_editor_property("parameter_name", "Glow")
glow.set_editor_property("default_value", 30.0)
rate = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -1300, 400)
rate.set_editor_property("parameter_name", "Rate")
rate.set_editor_property("default_value", 2.2)
tm = MEL.create_material_expression(m, unreal.MaterialExpressionTime, -1300, 300)
mul_t = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -1100, 350)
MEL.connect_material_expressions(tm, "", mul_t, "A")
MEL.connect_material_expressions(rate, "", mul_t, "B")
sn = MEL.create_material_expression(m, unreal.MaterialExpressionSine, -950, 350)
sn.set_editor_property("period", 1.0)
MEL.connect_material_expressions(mul_t, "", sn, "")
# twinkle = 0.55 + 0.45 * sine
sc = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -800, 350)
MEL.connect_material_expressions(sn, "", sc, "A")
sc.set_editor_property("const_b", 0.45)
ad = MEL.create_material_expression(m, unreal.MaterialExpressionAdd, -650, 350)
MEL.connect_material_expressions(sc, "", ad, "A")
ad.set_editor_property("const_b", 0.55)
m1 = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -500, 100)
MEL.connect_material_expressions(col, "", m1, "A")
MEL.connect_material_expressions(glow, "", m1, "B")
m2 = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -350, 200)
MEL.connect_material_expressions(m1, "", m2, "A")
MEL.connect_material_expressions(ad, "", m2, "B")
MEL.connect_material_property(m2, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
MEL.recompile_material(m)
save(m)
L("MISSA saved %d assets: %s" % (len(saved), saved))
