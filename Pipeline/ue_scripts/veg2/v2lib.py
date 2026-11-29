# Shared helpers for the VEG2 (ground + vegetation quality) UE scripts.
import json, math, os, unreal

L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MP = unreal.MaterialProperty
HERE = "C:/Users/confido_employee/ue_scripts/veg2"
RANGE = "C:/Users/confido_employee/ue_scripts/range"
V2 = "/Game/Range/Content/Veg2"
MAT = "/Game/Range/Materials"
MPC_PATH = V2 + "/MPC_BR_Wind"
SHOTS = "C:/Users/confido_employee/ue_shots/veg2"
MANIFEST = "C:/Users/confido_employee/BallisticRange/range/models/veg/veg_manifest.json"


def manifest():
    return {a["id"]: a for a in json.load(open(MANIFEST))["assets"]}


def load(p):
    return eal.load_asset(p) if eal.does_asset_exist(p) else None


def new_asset(name, folder, cls, factory):
    path = folder + "/" + name
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    return AT.create_asset(name, folder, cls, factory)


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", val)
    return e


def vec(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", unreal.LinearColor(*val))
    return e


def tex(m, name, t, stype, x, y, uv=None):
    e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("texture", t)
    e.set_editor_property("sampler_type", stype)
    if uv is not None:
        MEL.connect_material_expressions(uv, "", e, "UVs")
    return e


def op(m, cls, a, a_out, b, b_out, x, y):
    e = E(m, cls, x, y)
    MEL.connect_material_expressions(a, a_out, e, "A")
    MEL.connect_material_expressions(b, b_out, e, "B")
    return e


def lerp(m, a, a_out, b, b_out, al, al_out, x, y):
    e = E(m, unreal.MaterialExpressionLinearInterpolate, x, y)
    MEL.connect_material_expressions(a, a_out, e, "A")
    MEL.connect_material_expressions(b, b_out, e, "B")
    MEL.connect_material_expressions(al, al_out, e, "Alpha")
    return e


def const(m, v, x, y):
    e = E(m, unreal.MaterialExpressionConstant, x, y)
    e.set_editor_property("r", v)
    return e


def custom(m, code, inputs, out_type, x, y, extra_outs=(), desc=""):
    """inputs: list of (name, expr, out_pin) ; extra_outs: list of (name, CustomMaterialOutputType)"""
    cu = E(m, unreal.MaterialExpressionCustom, x, y)
    cu.set_editor_property("code", code)
    cu.set_editor_property("description", desc)
    cu.set_editor_property("output_type", out_type)
    ins = []
    for n, _, _ in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        ins.append(ci)
    cu.set_editor_property("inputs", ins)
    outs = []
    for n, t in extra_outs:
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", n)
        co.set_editor_property("output_type", t)
        outs.append(co)
    if outs:
        cu.set_editor_property("additional_outputs", outs)
    for n, ex, pin in inputs:
        if ex is not None:
            MEL.connect_material_expressions(ex, pin, cu, n)
    return cu


def mpc_param(m, name, x, y):
    e = E(m, unreal.MaterialExpressionCollectionParameter, x, y)
    e.set_editor_property("collection", load(MPC_PATH))
    e.set_editor_property("parameter_name", name)
    return e


def usage(m, nanite=True):
    for f in ("used_with_instanced_static_meshes", "used_with_static_lighting") + (("used_with_nanite",) if nanite else ()):
        try:
            m.set_editor_property(f, True)
        except Exception as ex:
            L("VEG2 usage %s: %s" % (f, ex))


F1 = unreal.CustomMaterialOutputType.CMOT_FLOAT1
F2 = unreal.CustomMaterialOutputType.CMOT_FLOAT2
F3 = unreal.CustomMaterialOutputType.CMOT_FLOAT3
F4 = unreal.CustomMaterialOutputType.CMOT_FLOAT4

# ------------------------------------------------------------------------------------------------ wind (WPO, world cm)
# Inputs: WPos (world pos, pre-WPO), Pivot (instance origin WS), LPos (local position cm), T (time s), Rnd (per-instance random),
#         Wind (MPC WindDir: xy = direction the wind blows toward), WSpd (MPC WindSpeed m/s), Gust (MPC Gust 0..1),
#         Prm (Height cm local, CrownR cm local, Sway, Branch), Flut (leaf flutter cm), Cam (camera WS), Band (LOD band switch)
# Trunk: steady lean + slow oscillation, quadratic in height.  Branch: radial^2, ~5 m spatial phase.  Leaves: flutter.
# The bark material evaluates the same trunk + branch terms, so leaves stay attached to their branches.
WIND_HLSL = r"""
float2 wd = Wind.xy / max(length(Wind.xy), 1e-4);
float s = clamp(WSpd / 4.0, 0.0, 3.0);
float hn = saturate(LPos.z / max(Prm.x, 1.0));
float zw = max(WPos.z - Pivot.z, 0.0);
float ph = Rnd * 6.2831853;
float gx = dot(Pivot.xy, wd) * 0.00045 - T * WSpd * 0.045;
float g = 1.0 + Gust * (sin(gx * 6.2831853) * 0.65 + sin(gx * 2.31 + 1.7) * 0.35);
float osc = sin(T * (0.55 + 0.25 * Rnd) * 2.4 + ph) * 0.65 + sin(T * 1.9 + ph * 1.7) * 0.35;
float trunk = Prm.z * s * g * hn * hn * zw * (0.55 + 0.45 * osc);
float3 off = float3(wd * trunk, -0.25 * abs(trunk) * hn);
float r = saturate(length(LPos.xy) / max(Prm.y, 1.0));
float bph = dot(WPos.xyz, float3(0.0019, 0.0016, 0.0011)) * 6.2831853;
float br = Prm.w * s * g * r * r * (sin(T * 2.1 + bph + ph) * 0.7 + sin(T * 3.4 + bph * 1.3) * 0.3);
off += float3(wd * br * 0.7, br * 0.45);
float fl = Flut * s * g * r * sin(T * 8.7 + dot(WPos.xyz, float3(0.031, 0.027, 0.019)) * 6.2831853);
off += float3(float2(-wd.y, wd.x) * fl * 0.6, fl);
// distance: wind fades out 45..80 m; per-instance LOD band switch (Band = centre cm, width cm, mode: +1 hide beyond, -1 hide inside)
float dcam = length(Pivot.xyz - Cam.xyz);
float thr = Band.x + (frac(Rnd * 7.31) - 0.5) * Band.y;
bool hide = (Band.z > 0.5 && dcam > thr) || (Band.z < -0.5 && dcam <= thr);
float wf = 1.0 - saturate((dcam - 4500.0) / 3500.0);
#if SHADOW_DEPTH_SHADER
hide = false;
wf = 1.0;
#endif
off *= wf;
return hide ? (Pivot.xyz - WPos.xyz) : off;
"""

# ------------------------------------------------------------------------------------------------ foliage pixel colour
# Inputs: Tex (albedo rgba), Tint, VarA, VarB (per-instance colour range), Rnd, Pivot (WS cm), LPos (local cm),
#         Crown (CrownZ cm, CrownR cm, Height cm, InnerDark 0..1)
# Returns base colour; AO output = crown self-occlusion (interior + lower crown darker).
FOL_PIX_HLSL = r"""
float3 c = Tex.rgb * Tint.rgb;
float3 v = lerp(VarA.rgb, VarB.rgb, Rnd);
float pn = 0.5 + 0.5 * sin(Pivot.x * 0.00041 + 1.3) * sin(Pivot.y * 0.00037 + 0.4);
v *= lerp(float3(1.03, 1.0, 0.92), float3(0.95, 1.0, 1.06), pn);
float3 d = LPos - float3(0, 0, Crown.x);
float rr = saturate(length(float3(d.xy, d.z * 0.6)) / max(Crown.y, 1.0));
float hn = saturate(LPos.z / max(Crown.z, 1.0));
AO = lerp(1.0 - Crown.w, 1.0, saturate(rr * 0.85 + hn * 0.35));
return c * v * lerp(0.82, 1.0, AO);
"""

# ------------------------------------------------------------------------------------------------ stochastic alpha
# A = texture alpha (mip average = coverage), K = dither amount (0 = plain threshold).  Clip value 0.5.
# Interleaved gradient noise with the TAA frame index: per-pixel coverage == alpha, resolved by TSR.
DITHER_HLSL = r"""
float2 sp = Parameters.SvPosition.xy + 5.588238 * float(View.StateFrameIndexMod8);
float n = frac(52.9829189 * frac(dot(sp, float2(0.06711056, 0.00583715))));
return A + (n - 0.5) * K;
"""


def save(asset, tries=40, wait=15.0):
    """save_loaded_asset with retries: another UE process that loaded the package holds the file open (error 32)."""
    import time
    for i in range(tries):
        if eal.save_loaded_asset(asset, False):
            return True
        L("VEG2 save retry %d %s" % (i, asset.get_path_name()))
        time.sleep(wait)
    L("VEG2 SAVE FAILED %s" % asset.get_path_name())
    return False


def save_map(world, path, tries=40, wait=15.0):
    import time
    for i in range(tries):
        if unreal.EditorLoadingAndSavingUtils.save_map(world, path):
            return True
        L("VEG2 map save retry %d %s" % (i, path))
        time.sleep(wait)
    L("VEG2 MAP SAVE FAILED %s" % path)
    return False


def add_component(actor, cls):
    sds = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    handles = sds.k2_gather_subobject_data_for_instance(actor)
    p = unreal.AddNewSubobjectParams(parent_handle=handles[0], new_class=cls, blueprint_context=None)
    h, fail = sds.add_new_subobject(p)
    data = unreal.SubobjectDataBlueprintFunctionLibrary.get_data(h)
    return unreal.SubobjectDataBlueprintFunctionLibrary.get_object(data)
