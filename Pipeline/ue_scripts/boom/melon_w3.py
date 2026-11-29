# BOOM wave 3: M_BRBoom_MelonW3 = the watermelon material with its look exposed as parameters (the game drives them from
# Config/BRData/boom.json "look.melon" through a dynamic material instance, so the look is tuned without content edits).
# Creates a NEW asset only (/Game/BRBoom/Materials/M_BRBoom_MelonW3); M_BRBoom_Melon stays untouched.
# Run headless on the BOOM shadow (Content = junction to the real Content; writes only that new asset):
#   ~/.cache/ue_destruction/heavy.sh 1200 cmd.exe /c C:\Users\confido_employee\ue_shadow_dest_boom\boom_py_w3.bat
# Why (QA review 2026-11-27): the old material rendered a dark-green rind texture (sRGB 53/75/32) as 182/206/158 and the
# deep red flesh texture (199/39/50) as 220/132/132 - a glossy sheen (roughness 0.34, specular 0.4), bright subsurface
# colours and a wide pink / white transition band washed it out.
import unreal
L = unreal.log
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MP = unreal.MaterialProperty
ST = unreal.MaterialSamplerType
F1, F3 = unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT3
ROOT = "/Game/BRBoom"


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", val)
    return e


def vec(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", unreal.LinearColor(*val))
    return e


def texobj(m, name, t, stype, x, y):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("texture", t)
    e.set_editor_property("sampler_type", stype)
    return e


def custom(m, code, inputs, otype, x, y, desc="c", outs=()):
    c = E(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code)
    c.set_editor_property("output_type", otype)
    c.set_editor_property("description", desc)
    ins = []
    for n in inputs:
        ci = unreal.CustomInput(); ci.set_editor_property("input_name", n); ins.append(ci)
    c.set_editor_property("inputs", ins)
    ol = []
    for n, t in outs:
        co = unreal.CustomOutput(); co.set_editor_property("output_name", n); co.set_editor_property("output_type", t); ol.append(co)
    c.set_editor_property("additional_outputs", ol)
    return c


def wire(m, node, pairs):
    for name, src, out in pairs:
        if not MEL.connect_material_expressions(src, out, node, name):
            L("BOOM WIRE FAILED %s.%s -> %s" % (src.get_name(), out, name))


def T(n):
    return eal.load_asset(ROOT + "/Textures/" + n)


# UV2 = (radial layer r / R_surface: 1 = outer skin, ~0.88-0.97 white rind, below red flesh; wet), vertex colour B = cavity
# darkening. UV0 = rind (U around the long axis, V pole to pole), UV1 = flesh (metric, 12 cm tile).
# Parameters: SkinTint / FleshTint (albedo multipliers), PithCol (white rind), Pith.xy (layer where the white rind starts /
# is full, Pith.z = pale transition strength), Rgh = (skin, flesh, wet) roughness, SssAmt = (skin, flesh) scattering
# (1 - subsurface opacity), SssSkin / SssFlesh (subsurface colours), Spec (specular).
CODE = r"""
float Lr = UV2.x;
float wet = saturate(UV2.y);
float hole = saturate(VC.b);
float3 rind = RindTex.Sample(RindTexSampler, UV0).rgb * SkinTint.rgb;
float3 flesh = FleshTex.Sample(FleshTexSampler, UV1).rgb * FleshTint.rgb;
float skin = smoothstep(0.962, 0.982, Lr);
float pith = smoothstep(Pith.x, Pith.y, Lr);
float3 pithc = lerp(PithCol.rgb, float3(0.34, 0.46, 0.20), smoothstep(0.92, 0.968, Lr));
float3 fl = flesh * lerp(0.85, 1.0, smoothstep(0.70, Pith.x, Lr));
fl = lerp(fl, float3(0.78, 0.26, 0.24) * FleshTint.rgb, smoothstep(Pith.x - 0.03, Pith.x, Lr) * Pith.z);
float3 c = lerp(fl, pithc, pith);
c = lerp(c, rind, skin);
c *= 1.0 - 0.88 * hole;
c *= lerp(1.0, lerp(0.86, 0.62, skin), wet);
c = lerp(c, c * float3(1.0, 0.55, 0.55) + float3(0.10, 0.0, 0.0), wet * skin * 0.35);
Rough = lerp(lerp(Rgh.y, 0.6, pith), Rgh.x, skin);
Rough = lerp(Rough, Rgh.z, wet * (1.0 - skin * 0.5));
Sss = 1.0 - lerp(lerp(SssAmt.y, 0.25, pith), SssAmt.x, skin) * (1.0 - hole);
SssC = lerp(lerp(SssFlesh.rgb, float3(0.45, 0.50, 0.30), pith), SssSkin.rgb, skin);
float2 rn = RindN.Sample(RindNSampler, UV0).xy * 2.0 - 1.0;
float2 fn = FleshN.Sample(FleshNSampler, UV1).xy * 2.0 - 1.0;
float2 n2 = lerp(fn * (1.0 - pith * 0.8), rn, skin) * lerp(1.0, 0.4, wet);
Nrm = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
return c;
"""

PARAMS_V = [  # name, default (r, g, b, a) - keep in sync with UBRBoomSubsystem::ApplyMelonLook defaults
    ("SkinTint", (1.0, 1.0, 1.0, 1.0)),
    ("FleshTint", (1.0, 1.0, 1.0, 1.0)),
    ("PithCol", (0.66, 0.70, 0.48, 1.0)),
    ("Pith", (0.875, 0.905, 0.25, 0.0)),
    ("Rgh", (0.5, 0.6, 0.38, 0.0)),
    ("SssAmt", (0.05, 0.22, 0.0, 0.0)),
    ("SssSkin", (0.04, 0.09, 0.02, 1.0)),
    ("SssFlesh", (0.55, 0.035, 0.035, 1.0)),
]


def build():
    folder = ROOT + "/Materials"
    name = "M_BRBoom_MelonW3"
    path = folder + "/" + name
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
    else:
        m = AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1600, -200)
    uv0 = E(m, unreal.MaterialExpressionTextureCoordinate, -1600, 0)
    uv1 = E(m, unreal.MaterialExpressionTextureCoordinate, -1600, 100); uv1.set_editor_property("coordinate_index", 1)
    uv2 = E(m, unreal.MaterialExpressionTextureCoordinate, -1600, 150); uv2.set_editor_property("coordinate_index", 2)
    t1 = texobj(m, "RindTex", T("T_BRBoom_RindD"), ST.SAMPLERTYPE_COLOR, -1600, 200)
    t2 = texobj(m, "FleshTex", T("T_BRBoom_FleshD"), ST.SAMPLERTYPE_COLOR, -1600, 350)
    t3 = texobj(m, "RindN", T("T_BRBoom_RindN"), ST.SAMPLERTYPE_NORMAL, -1600, 500)
    t4 = texobj(m, "FleshN", T("T_BRBoom_FleshN"), ST.SAMPLERTYPE_NORMAL, -1600, 650)
    pv = {}
    for i, (n, d) in enumerate(PARAMS_V):
        pv[n] = vec(m, n, d, -1300, -400 + 90 * i)
    inputs = ["VC", "UV0", "UV1", "UV2", "RindTex", "FleshTex", "RindN", "FleshN"] + [n for n, _ in PARAMS_V]
    c = custom(m, CODE, inputs, F3, -800, 0, "melon_w3",
               outs=[("Rough", F1), ("Sss", F1), ("SssC", F3), ("Nrm", F3)])
    wire(m, c, [("VC", vc, ""), ("UV0", uv0, ""), ("UV1", uv1, ""), ("UV2", uv2, ""), ("RindTex", t1, ""), ("FleshTex", t2, ""),
                ("RindN", t3, ""), ("FleshN", t4, "")] + [(n, pv[n], "") for n, _ in PARAMS_V])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Rough", MP.MP_ROUGHNESS)
    MEL.connect_material_property(c, "Sss", MP.MP_OPACITY)
    MEL.connect_material_property(c, "SssC", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(c, "Nrm", MP.MP_NORMAL)
    sp = scalar(m, "Spec", 0.3, -400, 300)
    MEL.connect_material_property(sp, "", MP.MP_SPECULAR)
    MEL.recompile_material(m)
    eal.save_loaded_asset(m)
    L("BOOM melon W3 material done: %s" % path)


build()
L("BOOM_W3_MAT_DONE")
