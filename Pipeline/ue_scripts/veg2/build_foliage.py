# VEG2 step 1: wind MPC, leaf-texture mip settings, M_BR_Foliage v2 (rebuilt IN PLACE so existing MIs keep their parent),
# M_BR_VegBark (tree bark with the same wind), and per-species MI parameters from the Godot veg manifest.
#   run.sh gpu build_foliage.py
import sys, unreal
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/veg2")
import importlib, v2lib
importlib.reload(v2lib)
from v2lib import *

# ------------------------------------------------------------------ MPC
if not eal.does_directory_exist(V2):
    eal.make_directory(V2)
mpc = load(MPC_PATH)
if mpc is None:
    mpc = AT.create_asset("MPC_BR_Wind", V2, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
sc = []
for n, v in (("WindSpeed", 4.0), ("Gust", 0.25)):
    p = unreal.CollectionScalarParameter()
    p.set_editor_property("parameter_name", n)
    p.set_editor_property("default_value", v)
    sc.append(p)
vp = unreal.CollectionVectorParameter()
vp.set_editor_property("parameter_name", "WindDir")
vp.set_editor_property("default_value", unreal.LinearColor(0.0, -1.0, 0.0, 0.0))   # 4 m/s from the right of downrange (+X) -> toward -Y
if len(mpc.get_editor_property("scalar_parameters")) != 2 or len(mpc.get_editor_property("vector_parameters")) != 1:
    mpc.set_editor_property("scalar_parameters", sc)
    mpc.set_editor_property("vector_parameters", [vp])
save(mpc)
L("VEG2 mpc %s scalars=%s" % (mpc.get_path_name(), [str(p.get_editor_property("parameter_name")) for p in mpc.get_editor_property("scalar_parameters")]))

# ------------------------------------------------------------------ leaf / card textures: alpha-coverage preserving mips
# The originals under /Game/Imported can be held open by other UE processes (save fails with error 32), so the leaf
# textures are DUPLICATED into /Game/Range/Content/Veg2/Textures (V2TEX[original path] = copy) and the MIs re-pointed.
TEXD = V2 + "/Textures"
V2TEX = {}


def v2_texture(t):
    if t is None or not isinstance(t, unreal.Texture2D):
        return t
    src = t.get_path_name().split(".")[0]
    if src.startswith(TEXD):
        return t
    if src in V2TEX:
        return V2TEX[src]
    parts = src.split("/")
    name = "T_V2_%s_%s" % (parts[-3], parts[-1])
    dst = TEXD + "/" + name
    c = load(dst)
    if c is None:
        c = eal.duplicate_asset(src, dst)
    # mips keep the AVERAGE coverage in alpha (no coverage scaling): the material turns it into stochastic (dithered,
    # TSR-resolved) coverage, so distant needle / leaf masses get soft, gappy edges instead of thresholded blobs
    c.set_editor_property("do_scale_mips_for_alpha_coverage", True)
    c.set_editor_property("alpha_coverage_thresholds", unreal.Vector4(0.0, 0.0, 0.0, 0.5))
    c.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SHARPEN4)
    c.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_BC7)
    c.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
    save(c)
    V2TEX[src] = c
    L("VEG2 tex %s -> %s" % (src, dst))
    return c


DEF_NRM = unreal.load_object(None, "/Engine/EngineMaterials/DefaultNormal.DefaultNormal")
DEF_W = load("/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_albedo")     # sRGB default (sampler Color)
DEF_ARM = load("/Game/Imported/Range/Models/structures/shed/Textures/shed_posts_orm")      # linear default (sampler LinearColor)


def wind_node(m, flutter_expr, x, y):
    wp = E(m, unreal.MaterialExpressionWorldPosition, x - 400, y)
    pv = E(m, unreal.MaterialExpressionObjectPositionWS, x - 400, y + 60)
    lp = E(m, unreal.MaterialExpressionLocalPosition, x - 400, y + 120)
    tm = E(m, unreal.MaterialExpressionTime, x - 400, y + 180)
    rn = E(m, unreal.MaterialExpressionPerInstanceRandom, x - 400, y + 240)
    wd = mpc_param(m, "WindDir", x - 400, y + 300)
    ws = mpc_param(m, "WindSpeed", x - 400, y + 360)
    gu = mpc_param(m, "Gust", x - 400, y + 420)
    pr = vec(m, "WindPrm", (2000.0, 300.0, 0.0077, 6.0), x - 400, y + 480)   # Height cm, CrownR cm, Sway, Branch cm
    cam = E(m, unreal.MaterialExpressionCameraPositionWS, x - 400, y + 540)
    band = vec(m, "Band", (0.0, 0.0, 0.0, 0.0), x - 400, y + 600)
    return custom(m, WIND_HLSL, [("WPos", wp, ""), ("Pivot", pv, ""), ("LPos", lp, ""), ("T", tm, ""), ("Rnd", rn, ""),
                                 ("Wind", wd, ""), ("WSpd", ws, ""), ("Gust", gu, ""), ("Prm", pr, "RGBA"), ("Flut", flutter_expr, ""),
                                 ("Cam", cam, ""), ("Band", band, "RGBA")],
                  F3, x, y, desc="BR tree wind")


def build_foliage():
    path = MAT + "/M_BR_Foliage"
    m = load(path)
    if m is None:
        m = AT.create_asset("M_BR_Foliage", MAT, unreal.Material, unreal.MaterialFactoryNew())
    MEL.delete_all_material_expressions(m)
    usage(m)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
    m.set_editor_property("dithered_lod_transition", True)
    m.set_editor_property("opacity_mask_clip_value", 0.5)
    tc = E(m, unreal.MaterialExpressionTextureCoordinate, -1700, -300)
    uvs = op(m, unreal.MaterialExpressionMultiply, tc, "", scalar(m, "UVScale", 1.0, -1700, -200), "", -1550, -250)
    bt = tex(m, "BaseColorTex", DEF_W, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -1350, -500, uvs)
    tint = vec(m, "BaseTint", (1, 1, 1, 1), -1350, -300)
    va = vec(m, "VarA", (0.86, 0.9, 0.8, 1), -1350, -220)
    vb = vec(m, "VarB", (1.1, 1.06, 0.95, 1), -1350, -140)
    rn = E(m, unreal.MaterialExpressionPerInstanceRandom, -1350, -60)
    pv = E(m, unreal.MaterialExpressionObjectPositionWS, -1350, 0)
    lp = E(m, unreal.MaterialExpressionLocalPosition, -1350, 60)
    crown = vec(m, "Crown", (1200.0, 300.0, 2000.0, 0.45), -1350, 120)      # CrownZ cm, CrownR cm, Height cm, InnerDark
    pix = custom(m, FOL_PIX_HLSL, [("Tex", bt, ""), ("Tint", tint, ""), ("VarA", va, ""), ("VarB", vb, ""), ("Rnd", rn, ""),
                                   ("Pivot", pv, ""), ("LPos", lp, ""), ("Crown", crown, "RGBA")], F3, -900, -300, [("AO", F1)], "BR foliage colour")
    MEL.connect_material_property(pix, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(pix, "AO", MP.MP_AMBIENT_OCCLUSION)
    # (a screen-space stochastic-alpha variant using Parameters.SvPosition made the Nanite far band vanish -> plain threshold)
    # far trees sample tiny mips whose averaged alpha sits under the 0.5 clip -> the forest vanished; boost alpha with distance
    amask = custom(m, "float k = saturate((length(WPos - Cam) - 4000.0) / 16000.0); return A * (1.0 + Boost * k);",
                   [("A", bt, "A"), ("WPos", E(m, unreal.MaterialExpressionWorldPosition, -1100, -700), ""),
                    ("Cam", E(m, unreal.MaterialExpressionCameraPositionWS, -1100, -640), ""),
                    ("Boost", scalar(m, "FarAlphaBoost", 1.2, -1100, -580), "")], F1, -700, -600, desc="BR far alpha")
    MEL.connect_material_property(amask, "", MP.MP_OPACITY_MASK)
    sss = op(m, unreal.MaterialExpressionMultiply, pix, "", vec(m, "SubsurfaceTint", (0.7, 0.8, 0.35, 1), -900, -100), "", -600, -150)
    MEL.connect_material_property(sss, "", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(scalar(m, "Roughness", 0.6, -600, -50), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(scalar(m, "Specular", 0.4, -600, 20), "", MP.MP_SPECULAR)
    # normal: leaf normal map blended toward a crown-sphere normal (soft volumetric crown shading, AAA foliage trick)
    nt = tex(m, "NormalTex", DEF_NRM, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -1350, 300, uvs)
    nrm_code = """
float s = (LPos.z > 50.0) ? (WPos.z - Pivot.z) / max(LPos.z, 1.0) : 1.0;
float3 sw = normalize(WPos - Pivot - float3(0, 0, CC * s) + float3(0, 0, 1e-3));
float3 st = mul(Parameters.TangentToWorld, sw);
return normalize(lerp(TexN, st, Blend));
"""
    cc = scalar(m, "CrownZ", 1200.0, -1350, 500)
    nn = custom(m, nrm_code, [("TexN", nt, "RGB"), ("WPos", E(m, unreal.MaterialExpressionWorldPosition, -1350, 560), ""),
                              ("Pivot", E(m, unreal.MaterialExpressionObjectPositionWS, -1350, 620), ""),
                              ("LPos", E(m, unreal.MaterialExpressionLocalPosition, -1350, 680), ""), ("CC", cc, ""),
                              ("Blend", scalar(m, "NormalBlend", 0.0, -1350, 740), "")], F3, -800, 450, desc="BR crown normal")
    MEL.connect_material_property(nn, "", MP.MP_NORMAL)
    w = wind_node(m, scalar(m, "Flutter", 1.0, -900, 800), -500, 800)
    MEL.connect_material_property(w, "", MP.MP_WORLD_POSITION_OFFSET)
    MEL.recompile_material(m)
    save(m)
    return m


def build_bark():
    m = load(MAT + "/M_BR_VegBark")
    if m is None:
        m = AT.create_asset("M_BR_VegBark", MAT, unreal.Material, unreal.MaterialFactoryNew())
    MEL.delete_all_material_expressions(m)
    usage(m)
    tc = E(m, unreal.MaterialExpressionTextureCoordinate, -1500, 0)
    uv = op(m, unreal.MaterialExpressionMultiply, tc, "", scalar(m, "UVScale", 1.0, -1500, 100), "", -1350, 50)
    bt = tex(m, "BaseColorTex", DEF_W, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -1100, -400, uv)
    one = const(m, 1.0, -900, -500)
    bsel = lerp(m, one, "", bt, "RGB", scalar(m, "UseBaseTex", 1.0, -1100, -200), "", -800, -400)
    tint = vec(m, "BaseTint", (1, 1, 1, 1), -800, -250)
    base = op(m, unreal.MaterialExpressionMultiply, bsel, "", tint, "", -650, -350)
    rn = E(m, unreal.MaterialExpressionPerInstanceRandom, -800, -150)
    var = lerp(m, vec(m, "VarA", (0.85, 0.85, 0.85, 1), -650, -200), "", vec(m, "VarB", (1.1, 1.08, 1.05, 1), -650, -120), "", rn, "", -500, -170)
    base2 = op(m, unreal.MaterialExpressionMultiply, base, "", var, "", -400, -300)
    MEL.connect_material_property(base2, "", MP.MP_BASE_COLOR)
    at = tex(m, "ARMTex", DEF_ARM, unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR, -1100, 0, uv)
    use_a = scalar(m, "UseARM", 1.0, -1100, 200)
    r_t = lerp(m, one, "", at, "G", use_a, "", -800, 0)
    MEL.connect_material_property(op(m, unreal.MaterialExpressionMultiply, r_t, "", scalar(m, "Roughness", 1.0, -800, 120), "", -600, 0), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(const(m, 0.0, -600, 120), "", MP.MP_METALLIC)
    MEL.connect_material_property(scalar(m, "Specular", 0.35, -600, 180), "", MP.MP_SPECULAR)
    ao = lerp(m, one, "", at, "R", use_a, "", -600, 260)
    MEL.connect_material_property(ao, "", MP.MP_AMBIENT_OCCLUSION)
    nt = tex(m, "NormalTex", DEF_NRM, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -1100, 400, uv)
    flat = E(m, unreal.MaterialExpressionConstant3Vector, -900, 550)
    flat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
    nrm = lerp(m, flat, "", nt, "RGB", scalar(m, "NormalStrength", 1.0, -900, 650), "", -600, 450)
    MEL.connect_material_property(nrm, "", MP.MP_NORMAL)
    alpha = lerp(m, one, "", bt, "A", scalar(m, "UseAlpha", 0.0, -900, 950), "", -600, 950)
    MEL.connect_material_property(alpha, "", MP.MP_OPACITY_MASK)
    w = wind_node(m, const(m, 0.0, -900, 800), -500, 800)
    MEL.connect_material_property(w, "", MP.MP_WORLD_POSITION_OFFSET)
    MEL.recompile_material(m)
    save(m)
    return m


m_fol = build_foliage()
m_bark = build_bark()
for m in (m_fol, m_bark):
    st = MEL.get_statistics(m)
    L("VEG2 %s vs=%s ps=%s samplers=%s" % (m.get_name(), st.num_vertex_shader_instructions, st.num_pixel_shader_instructions, st.num_samplers))

# ------------------------------------------------------------------ per-species MI parameters
MAN = manifest()
KIND_P = {   # Sway (cm/cm), Branch cm, Flutter cm, NormalBlend, InnerDark, VarA, VarB
    "conifer": (0.0075, 5.0, 1.2, 0.2, 0.6, (0.84, 0.9, 0.82), (1.08, 1.06, 0.98)),
    "broadleaf": (0.0085, 9.0, 2.0, 0.3, 0.6, (0.86, 0.9, 0.78), (1.12, 1.08, 0.9)),
    "shrub": (0.02, 3.5, 1.5, 0.2, 0.5, (0.85, 0.9, 0.8), (1.1, 1.06, 0.95)),
}


def set_s(mi, k, v):
    MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))


def set_v(mi, k, v):
    MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))


done = set()
for sid, a in MAN.items():
    kind = a["kind"]
    if kind not in KIND_P:
        continue
    sway, branch, flut, nblend, inner, va, vb = KIND_P[kind]
    H = a["height_m"] * 100.0
    CR = max(a.get("crown_radius_m", 1.0), 0.3) * 100.0
    CZ = a.get("crown_center_y_m", a["height_m"] * 0.6) * 100.0
    for lod in (0, 1, 2):
        sm = load("/Game/Range/Content/Veg/SM_BR_%s_LOD%d" % (sid, lod))
        if sm is None:
            continue
        for i, s in enumerate(sm.static_materials):
            mi = s.material_interface
            if not isinstance(mi, unreal.MaterialInstanceConstant) or mi.get_path_name() in done:
                continue
            par = mi.get_editor_property("parent")
            pname = par.get_name() if par else ""
            if pname == "M_BR_PBR":
                MEL.set_material_instance_parent(mi, m_bark)
                pname = "M_BR_VegBark"
            if pname not in ("M_BR_VegBark", "M_BR_Foliage"):
                continue
            set_v(mi, "WindPrm", (H, CR, sway, branch))
            if pname == "M_BR_Foliage":
                for tp in mi.get_editor_property("texture_parameter_values"):
                    if str(tp.parameter_info.name) == "BaseColorTex":
                        MEL.set_material_instance_texture_parameter_value(mi, "BaseColorTex", v2_texture(tp.parameter_value))
                set_s(mi, "Flutter", flut)
                set_s(mi, "NormalBlend", nblend)
                set_v(mi, "Crown", (CZ, CR, H, inner))
                set_s(mi, "CrownZ", CZ)
                set_v(mi, "VarA", va + (1.0,))
                set_v(mi, "VarB", vb + (1.0,))
                set_s(mi, "Roughness", 0.6)
            MEL.update_material_instance(mi)
            save(mi)
            done.add(mi.get_path_name())
            L("VEG2 mi %s (%s) H=%.0f CR=%.0f CZ=%.0f" % (mi.get_name(), pname, H, CR, CZ))
unreal.RangeTerrainEditorLibrary.finish_all_compilation()
L("VEG2 DONE foliage")
