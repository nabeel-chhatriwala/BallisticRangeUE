# CLUTTER: import the decal atlases (ue_assets_clutter/decals) -> /Game/Range/Clutter/Decals and build M_CLT_Decal
# (deferred decal, translucent DBuffer: colour * Tint, opacity = A * Strength, roughness scalar, atlas normal blended by NormalStrength;
#  atlas cell select Cell.xy / Grid.xy).  Called by build_clutter.py when the material is missing (or CARGS rebuild_mat).
import os, sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/clutter")
from clutlib import *
SRC = "C:/Users/confido_employee/ue_assets_clutter/decals"
DDIR = ROOT + "/Decals"
MD = ROOT + "/Materials/M_CLT_Decal"
for f in sorted(os.listdir(SRC)):
    if not f.endswith(".png"):
        continue
    n = f[:-4]
    imp(SRC + "/" + f, DDIR, name=n)
    t = eal.load_asset(DDIR + "/" + n)
    if n.endswith("_n"):
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property("flip_green_channel", True)
    else:
        t.set_editor_property("srgb", True)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property("compression_no_alpha", False)
    t.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    t.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    save(t)
    L("CLTDEC tex %s %dx%d" % (n, t.blueprint_get_size_x(), t.blueprint_get_size_y()))
if eal.does_asset_exist(MD):
    eal.delete_asset(MD)
m = AT.create_asset("M_CLT_Decal", ROOT + "/Materials", unreal.Material, unreal.MaterialFactoryNew())
m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
E = lambda cls, x, y: MEL.create_material_expression(m, cls, x, y)


def sp(name, val, x, y):
    e = E(unreal.MaterialExpressionScalarParameter, x, y); e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", val); return e


def vp(name, val, x, y):
    e = E(unreal.MaterialExpressionVectorParameter, x, y); e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", unreal.LinearColor(*val)); return e


def rg(src, x, y):
    c = E(unreal.MaterialExpressionComponentMask, x, y)
    c.set_editor_property("r", True); c.set_editor_property("g", True); c.set_editor_property("b", False); c.set_editor_property("a", False)
    MEL.connect_material_expressions(src, "", c, ""); return c


tc = E(unreal.MaterialExpressionTextureCoordinate, -1600, 0)
add = E(unreal.MaterialExpressionAdd, -1250, 50)
MEL.connect_material_expressions(tc, "", add, "A"); MEL.connect_material_expressions(rg(vp("Cell", (0, 0, 0, 0), -1600, 150), -1400, 120), "", add, "B")
div = E(unreal.MaterialExpressionDivide, -1100, 80)
MEL.connect_material_expressions(add, "", div, "A"); MEL.connect_material_expressions(rg(vp("Grid", (1, 1, 0, 0), -1600, 260), -1400, 220), "", div, "B")
t = E(unreal.MaterialExpressionTextureSampleParameter2D, -900, -100)
t.set_editor_property("parameter_name", "DecalTex"); t.set_editor_property("texture", eal.load_asset(DDIR + "/T_CLT_Ground"))
MEL.connect_material_expressions(div, "", t, "UVs")
base = E(unreal.MaterialExpressionMultiply, -600, -100)
MEL.connect_material_expressions(t, "RGB", base, "A"); MEL.connect_material_expressions(vp("Tint", (1, 1, 1, 1), -900, 120), "", base, "B")
MEL.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
op = E(unreal.MaterialExpressionMultiply, -600, 50)
MEL.connect_material_expressions(t, "A", op, "A"); MEL.connect_material_expressions(sp("Strength", 1.0, -900, 250), "", op, "B")
MEL.connect_material_property(op, "", unreal.MaterialProperty.MP_OPACITY)
MEL.connect_material_property(sp("Roughness", 0.8, -600, 200), "", unreal.MaterialProperty.MP_ROUGHNESS)
n = E(unreal.MaterialExpressionTextureSampleParameter2D, -900, 400)
n.set_editor_property("parameter_name", "NormalTex"); n.set_editor_property("texture", eal.load_asset(DDIR + "/T_CLT_Ground_n"))
n.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
MEL.connect_material_expressions(div, "", n, "UVs")
flat = E(unreal.MaterialExpressionConstant3Vector, -900, 600); flat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
lp = E(unreal.MaterialExpressionLinearInterpolate, -600, 450)
MEL.connect_material_expressions(flat, "", lp, "A"); MEL.connect_material_expressions(n, "RGB", lp, "B")
MEL.connect_material_expressions(sp("NormalStrength", 0.0, -900, 700), "", lp, "Alpha")
MEL.connect_material_property(lp, "", unreal.MaterialProperty.MP_NORMAL)
MEL.recompile_material(m)
save(m)
L("CLTDEC material %s" % MD)
