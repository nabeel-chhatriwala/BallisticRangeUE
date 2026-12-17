# W13 MISSIONS-A round 2: own simple materials under /Game/BRCampaign/Set/Act1 (M_BR_PBR's BaseColorTex is tinted / replaced by
# the BRData material's default look colour that UBRSpawnSubsystem::ApplyLook writes into BaseColor/BaseTint/Tint/Color).
#   M_A1_Tex   : BaseColor = TextureSampleParameter2D "A1Tex" (sRGB) ; Roughness = scalar "Roughness" ; Metallic 0. No tint params.
#   MI_A1_IPSC2 / MI_A1_Banner2 / MI_A1_Placard2 : children of M_A1_Tex with the Act I textures.
#   M_A1_Glint2: unlit, Emissive = "GlintColor" x "Glow" x (0.55 + 0.45 sin(time x Rate)).
import unreal
L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
DIR = "/Game/BRCampaign/Set/Act1"
saved = []
def save(a):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(DIR), p
    eal.save_asset(p, only_if_is_dirty=False)
    saved.append(p)
def fresh(name, cls, fac):
    p = DIR + "/" + name
    if eal.does_asset_exist(p):
        eal.delete_asset(p)
    return AT.create_asset(name, DIR, cls, fac)
# --- textured material
m = fresh("M_A1_Tex", unreal.Material, unreal.MaterialFactoryNew())
tex = MEL.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -600, 0)
tex.set_editor_property("parameter_name", "A1Tex")
tex.set_editor_property("texture", eal.load_asset(DIR + "/T_A1_IPSC"))
rough = MEL.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -600, 300)
rough.set_editor_property("parameter_name", "Roughness")
rough.set_editor_property("default_value", 0.85)
ok1 = MEL.connect_material_property(tex, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
ok2 = MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
MEL.recompile_material(m)
save(m)
L("MISSA M_A1_Tex connect basecolor %s roughness %s; basecolor input node %s" % (ok1, ok2, MEL.get_material_property_input_node(m, unreal.MaterialProperty.MP_BASE_COLOR)))
for mi_name, tex_name in (("MI_A1_IPSC2", "T_A1_IPSC"), ("MI_A1_Banner2", "T_A1_Banner"), ("MI_A1_Placard2", "T_A1_Placard")):
    mi = fresh(mi_name, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, m)
    okt = MEL.set_material_instance_texture_parameter_value(mi, "A1Tex", eal.load_asset(DIR + "/" + tex_name))
    MEL.update_material_instance(mi)
    save(mi)
    L("MISSA %s tex set %s -> %s" % (mi_name, okt, MEL.get_material_instance_texture_parameter_value(mi, "A1Tex")))
# --- glint
g = fresh("M_A1_Glint2", unreal.Material, unreal.MaterialFactoryNew())
g.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
col = MEL.create_material_expression(g, unreal.MaterialExpressionVectorParameter, -900, 0)
col.set_editor_property("parameter_name", "GlintColor")
col.set_editor_property("default_value", unreal.LinearColor(1.0, 0.93, 0.78, 1))
glow = MEL.create_material_expression(g, unreal.MaterialExpressionScalarParameter, -900, 200)
glow.set_editor_property("parameter_name", "Glow")
glow.set_editor_property("default_value", 40.0)
rate = MEL.create_material_expression(g, unreal.MaterialExpressionScalarParameter, -1300, 400)
rate.set_editor_property("parameter_name", "Rate")
rate.set_editor_property("default_value", 2.2)
tm = MEL.create_material_expression(g, unreal.MaterialExpressionTime, -1300, 300)
mt = MEL.create_material_expression(g, unreal.MaterialExpressionMultiply, -1100, 350)
a = MEL.connect_material_expressions(tm, "", mt, "A")
b = MEL.connect_material_expressions(rate, "", mt, "B")
sn = MEL.create_material_expression(g, unreal.MaterialExpressionSine, -950, 350)
c = MEL.connect_material_expressions(mt, "", sn, "")
sc = MEL.create_material_expression(g, unreal.MaterialExpressionMultiply, -800, 350)
d = MEL.connect_material_expressions(sn, "", sc, "A")
sc.set_editor_property("const_b", 0.45)
ad = MEL.create_material_expression(g, unreal.MaterialExpressionAdd, -650, 350)
e = MEL.connect_material_expressions(sc, "", ad, "A")
ad.set_editor_property("const_b", 0.55)
m1 = MEL.create_material_expression(g, unreal.MaterialExpressionMultiply, -500, 100)
f = MEL.connect_material_expressions(col, "", m1, "A")
h = MEL.connect_material_expressions(glow, "", m1, "B")
m2 = MEL.create_material_expression(g, unreal.MaterialExpressionMultiply, -350, 200)
i = MEL.connect_material_expressions(m1, "", m2, "A")
j = MEL.connect_material_expressions(ad, "", m2, "B")
k = MEL.connect_material_property(m2, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
MEL.recompile_material(g)
save(g)
L("MISSA M_A1_Glint2 connections %s; emissive input %s" % ([a, b, c, d, e, f, h, i, j, k], MEL.get_material_property_input_node(g, unreal.MaterialProperty.MP_EMISSIVE_COLOR)))
old = eal.load_asset(DIR + "/M_A1_Glint")
L("MISSA old M_A1_Glint emissive input %s shading %s" % (MEL.get_material_property_input_node(old, unreal.MaterialProperty.MP_EMISSIVE_COLOR), old.get_editor_property("shading_model")))
L("MISSA saved %d assets: %s" % (len(saved), saved))
