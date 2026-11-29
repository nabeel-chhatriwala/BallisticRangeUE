# BOOM agent: /Game/BRBoom content (textures, materials, audio). Run headless on the BOOM shadow project (its Content is a
# junction to the real Content; this script only writes under /Game/BRBoom):
#   ~/.cache/ue_destruction/heavy.sh 1200 cmd.exe /c C:\Users\confido_employee\ue_shadow_dest_boom\boom_py.bat
# Env BOOM_ONLY=tex,mat,audio (default all).
import os, glob, unreal
L = unreal.log
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MP = unreal.MaterialProperty
ST = unreal.MaterialSamplerType
F1, F2, F3, F4 = (unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                  unreal.CustomMaterialOutputType.CMOT_FLOAT3, unreal.CustomMaterialOutputType.CMOT_FLOAT4)
ROOT = "/Game/BRBoom"
HERE = "C:/Users/confido_employee/ue_scripts/boom/"
ONLY = os.environ.get("BOOM_ONLY", "")


def want(k):
    return not ONLY or k in ONLY.split(",")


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
    if outs:
        ol = []
        for n, t in outs:
            co = unreal.CustomOutput(); co.set_editor_property("output_name", n); co.set_editor_property("output_type", t); ol.append(co)
        c.set_editor_property("additional_outputs", ol)
    return c


def wire(m, node, pairs):
    for name, src, out in pairs:
        if not MEL.connect_material_expressions(src, out, node, name):
            L("BOOM WIRE FAILED %s.%s -> %s" % (src.get_name(), out, name))


def new_mat(name, folder):
    path = folder + "/" + name
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
        return m
    return AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())


def make_mi(name, folder, parent, scalars=None, vectors=None, textures=None):
    path = folder + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.clear_all_material_instance_parameters(mi)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in (textures or {}).items():
        MEL.set_material_instance_texture_parameter_value(mi, k, v)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi)
    return mi


# ─────────────────────────────────────────────────────────────────────────────────────────────── textures
TEXS = {  # name: (srgb, compression)
    "T_BRBoom_RindD": (True, unreal.TextureCompressionSettings.TC_DEFAULT),
    "T_BRBoom_RindN": (False, unreal.TextureCompressionSettings.TC_NORMALMAP),
    "T_BRBoom_FleshD": (True, unreal.TextureCompressionSettings.TC_DEFAULT),
    "T_BRBoom_FleshN": (False, unreal.TextureCompressionSettings.TC_NORMALMAP),
    "T_BRBoom_DecalAtlas": (True, unreal.TextureCompressionSettings.TC_DEFAULT),
    "T_BRBoom_Label": (True, unreal.TextureCompressionSettings.TC_DEFAULT),
}


def import_textures():
    tasks = []
    for n in TEXS:
        t = unreal.AssetImportTask()
        t.set_editor_property("filename", HERE + "tex/" + n + ".png")
        t.set_editor_property("destination_path", ROOT + "/Textures")
        t.set_editor_property("destination_name", n)
        t.set_editor_property("replace_existing", True)
        t.set_editor_property("automated", True)
        t.set_editor_property("save", False)
        tasks.append(t)
    AT.import_asset_tasks(tasks)
    for n, (srgb, cs) in TEXS.items():
        p = ROOT + "/Textures/" + n
        tx = eal.load_asset(p)
        if not tx:
            L("BOOM texture import FAILED %s" % n); continue
        tx.set_editor_property("srgb", srgb)
        tx.set_editor_property("compression_settings", cs)
        if n == "T_BRBoom_DecalAtlas":
            tx.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
            tx.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        eal.save_loaded_asset(tx)
    L("BOOM textures imported")


def T(n):
    return eal.load_asset(ROOT + "/Textures/" + n)


# ─────────────────────────────────────────────────────────────────────────────────────────────── melon
# UV2 = (radial layer r / R_surface: 1 = outer skin, ~0.88-0.97 white rind, < 0.86 red flesh; wet = juice), vertex colour
# B = cavity darkening (bullet holes). UV0 = rind (U around the long axis, V pole to pole), UV1 = flesh (metric, 12 cm tile).
MELON_CODE = r"""
float Lr = UV2.x;
float wet = saturate(UV2.y);
float hole = saturate(VC.b);
float3 rind = RindTex.Sample(RindTexSampler, UV0).rgb;
float3 flesh = FleshTex.Sample(FleshTexSampler, UV1).rgb;
float skin = smoothstep(0.962, 0.982, Lr);
float pith = smoothstep(0.835, 0.875, Lr);
float3 pithc = lerp(float3(0.78, 0.80, 0.60), float3(0.42, 0.56, 0.26), smoothstep(0.905, 0.968, Lr));
float3 fl = flesh * lerp(0.85, 1.0, smoothstep(0.70, 0.845, Lr));
fl = lerp(fl, float3(0.80, 0.38, 0.36), smoothstep(0.80, 0.86, Lr) * 0.55);
float3 c = lerp(fl, pithc, pith);
c = lerp(c, rind, skin);
c *= 1.0 - 0.88 * hole;
c *= lerp(1.0, lerp(0.86, 0.62, skin), wet);
c = lerp(c, c * float3(1.0, 0.55, 0.55) + float3(0.10, 0.0, 0.0), wet * skin * 0.35);
Rough = lerp(lerp(0.4, 0.55, pith), 0.34, skin);
Rough = lerp(Rough, 0.22, wet);
// subsurface model: Opacity = subsurface OPACITY (1 = little scattering): skin nearly opaque, flesh / white rind translucent
Sss = 1.0 - lerp(lerp(0.4, 0.3, pith), 0.08, skin) * (1.0 - hole);
SssC = lerp(lerp(float3(0.95, 0.12, 0.10), float3(0.75, 0.85, 0.45), pith), float3(0.25, 0.45, 0.12), skin);
float2 rn = RindN.Sample(RindNSampler, UV0).xy * 2.0 - 1.0;
float2 fn = FleshN.Sample(FleshNSampler, UV1).xy * 2.0 - 1.0;
float2 n2 = lerp(fn * (1.0 - pith * 0.8), rn, skin) * lerp(1.0, 0.4, wet);
Nrm = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
return c;
"""


def build_melon():
    m = new_mat("M_BRBoom_Melon", ROOT + "/Materials")
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1400, -200)
    uv0 = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    uv1 = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 100); uv1.set_editor_property("coordinate_index", 1)
    uv2 = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 150); uv2.set_editor_property("coordinate_index", 2)
    t1 = texobj(m, "RindTex", T("T_BRBoom_RindD"), ST.SAMPLERTYPE_COLOR, -1400, 200)
    t2 = texobj(m, "FleshTex", T("T_BRBoom_FleshD"), ST.SAMPLERTYPE_COLOR, -1400, 350)
    t3 = texobj(m, "RindN", T("T_BRBoom_RindN"), ST.SAMPLERTYPE_NORMAL, -1400, 500)
    t4 = texobj(m, "FleshN", T("T_BRBoom_FleshN"), ST.SAMPLERTYPE_NORMAL, -1400, 650)
    c = custom(m, MELON_CODE, ["VC", "UV0", "UV1", "UV2", "RindTex", "FleshTex", "RindN", "FleshN"], F3, -800, 0, "melon",
               outs=[("Rough", F1), ("Sss", F1), ("SssC", F3), ("Nrm", F3)])
    wire(m, c, [("VC", vc, ""), ("UV0", uv0, ""), ("UV1", uv1, ""), ("UV2", uv2, ""), ("RindTex", t1, ""), ("FleshTex", t2, ""), ("RindN", t3, ""), ("FleshN", t4, "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Rough", MP.MP_ROUGHNESS)
    MEL.connect_material_property(c, "Sss", MP.MP_OPACITY)
    MEL.connect_material_property(c, "SssC", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(c, "Nrm", MP.MP_NORMAL)
    sp = E(m, unreal.MaterialExpressionConstant, -400, 300); sp.set_editor_property("r", 0.4)
    MEL.connect_material_property(sp, "", MP.MP_SPECULAR)
    MEL.recompile_material(m); eal.save_loaded_asset(m)
    L("BOOM melon material done")


# ─────────────────────────────────────────────────────────────────────────────────────────────── plastic (jar / lid / bucket)
PLASTIC_CODE = r"""
float3 lab = LabelTex.Sample(LabelTexSampler, UV0).rgb;
float3 c = lerp(Color.rgb, lab * Color.rgb, UseLabel);
// moulded HDPE: faint vertical flow lines + soft mottling
float fl = 0.97 + 0.03 * sin(UV0.x * 6.2831 * 37.0 + sin(UV0.y * 9.0) * 1.3);
c *= fl * (1.0 - 0.8 * saturate(VC.b));
Rough = Roughness + 0.08 * (1.0 - fl);
return c;
"""


def build_plastic():
    m = new_mat("M_BRBoom_Plastic", ROOT + "/Materials")
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE)
    uv0 = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    vc = E(m, unreal.MaterialExpressionVertexColor, -1400, -150)
    lt = texobj(m, "LabelTex", T("T_BRBoom_Label"), ST.SAMPLERTYPE_COLOR, -1400, 150)
    col = vec(m, "Color", (0.85, 0.85, 0.82, 1), -1400, 300)
    rough = scalar(m, "Roughness", 0.42, -1400, 400)
    use = scalar(m, "UseLabel", 1.0, -1400, 470)
    sss = scalar(m, "Subsurface", 0.7, -1400, 540)
    c = custom(m, PLASTIC_CODE, ["UV0", "VC", "LabelTex", "Color", "Roughness", "UseLabel"], F3, -800, 0, "plastic", outs=[("Rough", F1)])
    wire(m, c, [("UV0", uv0, ""), ("VC", vc, ""), ("LabelTex", lt, ""), ("Color", col, ""), ("Roughness", rough, ""), ("UseLabel", use, "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Rough", MP.MP_ROUGHNESS)
    MEL.connect_material_property(sss, "", MP.MP_OPACITY)
    MEL.connect_material_property(col, "", MP.MP_SUBSURFACE_COLOR)
    MEL.recompile_material(m); eal.save_loaded_asset(m)
    d = ROOT + "/Materials"
    make_mi("MI_BRBoom_JarBody", d, m, {"Roughness": 0.4, "UseLabel": 1.0, "Subsurface": 0.65}, {"Color": (0.86, 0.86, 0.83, 1)})
    make_mi("MI_BRBoom_JarLid", d, m, {"Roughness": 0.32, "UseLabel": 0.0, "Subsurface": 0.92}, {"Color": (0.025, 0.09, 0.38, 1)})
    make_mi("MI_BRBoom_Bucket", d, m, {"Roughness": 0.45, "UseLabel": 1.0, "Subsurface": 0.7}, {"Color": (0.80, 0.80, 0.78, 1)})
    make_mi("MI_BRBoom_BucketLid", d, m, {"Roughness": 0.4, "UseLabel": 0.0, "Subsurface": 0.92}, {"Color": (0.55, 0.12, 0.03, 1)})
    L("BOOM plastic materials done")


# ─────────────────────────────────────────────────────────────────────────────────────────────── decals
DECAL_CODE = r"""
float cell = floor(Cell + 0.5);
float2 cc = float2(fmod(cell, 2.0), floor(cell / 2.0));
float2 uv = (cc + clamp(UV, 0.002, 0.998)) * 0.5;
float4 t = Atlas.Sample(AtlasSampler, uv);
Op = saturate(t.a * Opacity);
Rough = Roughness;
return Color.rgb * lerp(0.55, 1.25, t.r);
"""


def build_decal():
    d = new_mat("M_BRBoom_Decal", ROOT + "/Materials")
    d.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    d.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    uv = E(d, unreal.MaterialExpressionTextureCoordinate, -1200, 0)
    at = texobj(d, "Atlas", T("T_BRBoom_DecalAtlas"), ST.SAMPLERTYPE_COLOR, -1200, 120)
    cell = scalar(d, "Cell", 0.0, -1200, 260)
    col = vec(d, "Color", (0.2, 0.012, 0.018, 1), -1200, 330)
    op = scalar(d, "Opacity", 1.0, -1200, 430)
    ro = scalar(d, "Roughness", 0.15, -1200, 500)
    c = custom(d, DECAL_CODE, ["UV", "Atlas", "Cell", "Color", "Opacity", "Roughness"], F3, -700, 0, "decal", outs=[("Op", F1), ("Rough", F1)])
    wire(d, c, [("UV", uv, ""), ("Atlas", at, ""), ("Cell", cell, ""), ("Color", col, ""), ("Opacity", op, ""), ("Roughness", ro, "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Op", MP.MP_OPACITY)
    MEL.connect_material_property(c, "Rough", MP.MP_ROUGHNESS)
    MEL.recompile_material(d); eal.save_loaded_asset(d)
    L("BOOM decal material done")


# ─────────────────────────────────────────────────────────────────────────────────────────────── wood (stands, fragments)
WOOD_CODE = r"""
float2 uv = UV0 * Tiling;
float3 c = Diff.Sample(DiffSampler, uv).rgb * Tint.rgb;
float3 arm = Arm.Sample(ArmSampler, uv).rgb;
float2 n2 = Nrm.Sample(NrmSampler, uv).xy * 2.0 - 1.0;
n2.y = -n2.y;   // OpenGL normal map
Nout = normalize(float3(n2, sqrt(saturate(1.0 - dot(n2, n2)))));
Rough = saturate(arm.g * RoughK);
Ao = arm.r;
return c;
"""


def build_wood():
    T2 = lambda p: eal.load_asset(p)
    d = "/Game/Imported/Textures/range/targets/"
    diff, nor, arm = T2(d + "weathered_planks_diff"), T2(d + "weathered_planks_nor_gl"), T2(d + "weathered_planks_arm")
    if not (diff and nor and arm):
        L("BOOM wood textures missing"); return
    m = new_mat("M_BRBoom_Wood", ROOT + "/Materials")
    uv0 = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    td = texobj(m, "Diff", diff, stype_of(diff), -1400, 150)
    ta = texobj(m, "Arm", arm, stype_of(arm), -1400, 300)
    tn = texobj(m, "Nrm", nor, stype_of(nor), -1400, 450)
    til = scalar(m, "Tiling", 0.8, -1400, 600)
    rk = scalar(m, "RoughK", 1.0, -1400, 670)
    tint = vec(m, "Tint", (1.0, 1.0, 1.0, 1), -1400, 740)
    c = custom(m, WOOD_CODE, ["UV0", "Diff", "Arm", "Nrm", "Tiling", "RoughK", "Tint"], F3, -800, 0, "wood", outs=[("Nout", F3), ("Rough", F1), ("Ao", F1)])
    wire(m, c, [("UV0", uv0, ""), ("Diff", td, ""), ("Arm", ta, ""), ("Nrm", tn, ""), ("Tiling", til, ""), ("RoughK", rk, ""), ("Tint", tint, "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Nout", MP.MP_NORMAL)
    MEL.connect_material_property(c, "Rough", MP.MP_ROUGHNESS)
    MEL.connect_material_property(c, "Ao", MP.MP_AMBIENT_OCCLUSION)
    MEL.recompile_material(m); eal.save_loaded_asset(m)
    L("BOOM wood material done")


def stype_of(t):
    cs = t.get_editor_property("compression_settings")
    if cs == unreal.TextureCompressionSettings.TC_NORMALMAP:
        return ST.SAMPLERTYPE_NORMAL
    if cs == unreal.TextureCompressionSettings.TC_MASKS:
        return ST.SAMPLERTYPE_MASKS
    return ST.SAMPLERTYPE_COLOR if t.get_editor_property("srgb") else ST.SAMPLERTYPE_LINEAR_COLOR


# ─────────────────────────────────────────────────────────────────────────────────────────────── audio
def import_audio():
    tasks = []
    for f in sorted(glob.glob(HERE + "audio/SW_*.wav")):
        n = os.path.basename(f)[:-4]
        t = unreal.AssetImportTask()
        t.set_editor_property("filename", f)
        t.set_editor_property("destination_path", ROOT + "/Audio")
        t.set_editor_property("destination_name", n)
        t.set_editor_property("replace_existing", True)
        t.set_editor_property("automated", True)
        t.set_editor_property("save", True)
        tasks.append(t)
    AT.import_asset_tasks(tasks)
    ok = sum(1 for t in tasks if list(t.get_editor_property("imported_object_paths")))
    L("BOOM audio imported %d / %d" % (ok, len(tasks)))


if want("tex"):
    import_textures()
if want("mat"):
    build_melon(); build_plastic(); build_decal(); build_wood()
if want("audio"):
    import_audio()
L("BOOM_IMPORT_DONE")
