import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
import importlib, v2lib
importlib.reload(v2lib)
from v2lib import *
D = V2 + "/Test"
def mk(n):
    m = new_asset(n, D, unreal.Material, unreal.MaterialFactoryNew())
    usage(m)
    return m
def fin(m):
    MEL.recompile_material(m); eal.save_loaded_asset(m)
# a: MPC param -> WPO
m = mk("M_T_mpc"); p = mpc_param(m, "WindDir", -400, 0)
mask = E(m, unreal.MaterialExpressionComponentMask, -200, 0); mask.set_editor_property("r", True); mask.set_editor_property("g", True); mask.set_editor_property("b", True)
MEL.connect_material_expressions(p, "", mask, ""); MEL.connect_material_property(mask, "", MP.MP_WORLD_POSITION_OFFSET); fin(m)
L("BIS mpc name=%s" % p.get_editor_property("parameter_name"))
# b: LocalPosition -> WPO * 0
m = mk("M_T_lpos"); lp = E(m, unreal.MaterialExpressionLocalPosition, -400, 0)
MEL.connect_material_property(op(m, unreal.MaterialExpressionMultiply, lp, "", const(m, 0.0, -400, 100), "", -200, 0), "", MP.MP_WORLD_POSITION_OFFSET); fin(m)
# c: custom wind with constants (no MPC)
m = mk("M_T_wind")
wp = E(m, unreal.MaterialExpressionWorldPosition, -800, 0); pv = E(m, unreal.MaterialExpressionObjectPositionWS, -800, 60)
lp = E(m, unreal.MaterialExpressionLocalPosition, -800, 120); tm = E(m, unreal.MaterialExpressionTime, -800, 180)
rn = E(m, unreal.MaterialExpressionPerInstanceRandom, -800, 240)
c4 = vec(m, "C4", (0, -1, 0, 0), -800, 300)
pr = vec(m, "WindPrm", (2000.0, 300.0, 0.0077, 6.0), -800, 360)
cu = custom(m, WIND_HLSL, [("WPos", wp, ""), ("Pivot", pv, ""), ("LPos", lp, ""), ("T", tm, ""), ("Rnd", rn, ""), ("Wind", c4, "RGBA"),
    ("WSpd", const(m, 4.0, -800, 420), ""), ("Gust", const(m, 0.25, -800, 480), ""), ("Prm", pr, "RGBA"), ("Flut", const(m, 1.0, -800, 540), "")], F3, -400, 0)
MEL.connect_material_property(cu, "", MP.MP_WORLD_POSITION_OFFSET); fin(m)
# d: transform local->tangent -> normal
m = mk("M_T_xform"); lp = E(m, unreal.MaterialExpressionLocalPosition, -800, 0)
tr = E(m, unreal.MaterialExpressionTransform, -500, 0)
tr.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
tr.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
MEL.connect_material_expressions(lp, "", tr, "Input"); MEL.connect_material_property(tr, "", MP.MP_NORMAL); fin(m)
# e: foliage pixel custom
m = mk("M_T_pix")
bt = E(m, unreal.MaterialExpressionVectorParameter, -800, 0)
cu = custom(m, FOL_PIX_HLSL, [("Tex", bt, "RGBA"), ("Tint", bt, ""), ("VarA", bt, ""), ("VarB", bt, ""), ("Rnd", E(m, unreal.MaterialExpressionPerInstanceRandom, -800, 100), ""),
    ("Pivot", E(m, unreal.MaterialExpressionObjectPositionWS, -800, 160), ""), ("LPos", E(m, unreal.MaterialExpressionLocalPosition, -800, 220), ""), ("Crown", vec(m, "Crown", (1, 2, 3, 4), -800, 280), "RGBA")],
    F3, -400, 0, [("AO", F1)])
MEL.connect_material_property(cu, "", MP.MP_BASE_COLOR); MEL.connect_material_property(cu, "AO", MP.MP_AMBIENT_OCCLUSION); fin(m)
# f: custom with LWC WPos only
m = mk("M_T_lwc"); wp = E(m, unreal.MaterialExpressionWorldPosition, -800, 0)
cu = custom(m, "return frac(WPos * 0.001);", [("WPos", wp, "")], F3, -400, 0); MEL.connect_material_property(cu, "", MP.MP_BASE_COLOR); fin(m)
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("BIS DONE")
