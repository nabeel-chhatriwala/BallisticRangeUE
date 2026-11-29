# TERRAIN (wave 3) content: run in the editor of the project to change (td.sh gpu build_content.py; apply_terrain_dig.sh
# --regen runs it on the real project). Idempotent: the dig materials are re-derived from the CURRENT landscape materials
# every run, the render targets / MPC are (re)configured, the landscapes get the dig materials, Landscape_RangeNear's Nanite
# mesh is rebuilt, and /Game/Maps/Range_Terrain is saved.
#   /Game/BRTerrain/RT_BRTerrain_MaskNear  R8 render target, 1 texel per near-landscape quad (0 = ground, 1 = hole)
#   /Game/BRTerrain/RT_BRTerrain_MaskFar   R8, 1 texel per far-landscape quad over the firing lanes (terrain.json mask.farCenterCm)
#   /Game/BRTerrain/MPC_BRTerrain          DigNear / DigNearSize / DigFar / DigFarSize (texel (0,0) corner XY cm, quad cm; size, 1/size)
#   /Game/BRTerrain/M_BRTerrain_Landscape      = M_RangeLandscape, MASKED, opacity mask = 1 - hole mask
#   /Game/BRTerrain/M_BRTerrain_LandscapeHole  = M_RangeLandscape_Hole, its mask x (1 - hole mask)
#   /Game/BRTerrain/M_BRTerrain_Patch          = M_RangeLandscape (opaque) + fresh-dug soil by vertex colour R (dig patches, clumps)
# Env: TD_STAGE = all (default) | assets (materials / RTs / MPC only) | map (landscape assignment + Nanite + save only)
#      TD_NANITE = 1 (default) rebuild Landscape_RangeNear's Nanite mesh
import os, json, time, unreal
L = unreal.log
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MP = unreal.MaterialProperty
ROOT = "/Game/BRTerrain"
SRC = "/Game/Range/Materials/M_RangeLandscape"
SRC_HOLE = "/Game/Range/Materials/M_RangeLandscape_Hole"
STAGE = os.environ.get("TD_STAGE", "all")
NANITE = os.environ.get("TD_NANITE", "1") == "1"
HERE = os.path.dirname(os.path.abspath(__file__))
# near landscape: 1017 verts at 0.25 m (1016 quads); far: 2 m quads -> 1536 x 1024 texels = 3.07 x 2.05 km over the lanes
NEAR_SIZE = (1016, 1016)
FAR_SIZE = (1536, 1024)
FAR_CENTER = (110000.0, 0.0)


def load(p):
    return eal.load_asset(p) if eal.does_asset_exist(p) else None


def save(a):
    eal.save_loaded_asset(a, False)


def make_rt(name, w, h):
    path = ROOT + "/" + name
    rt = load(path)
    if rt is None:
        rt = AT.create_asset(name, ROOT, unreal.TextureRenderTarget2D, unreal.TextureRenderTargetFactoryNew())
    rt.set_editor_property("render_target_format", unreal.TextureRenderTargetFormat.RTF_R8)
    rt.set_editor_property("size_x", w)
    rt.set_editor_property("size_y", h)
    rt.set_editor_property("clear_color", unreal.LinearColor(0, 0, 0, 0))
    rt.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
    rt.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    rt.set_editor_property("auto_generate_mips", False)
    rt.set_editor_property("filter", unreal.TextureFilter.TF_NEAREST)
    try:
        rt.set_editor_property("srgb", False)
    except Exception as ex:
        L("TDC   (srgb not settable on RT: %s)" % ex)
    save(rt)
    L("TDC rt %s %dx%d" % (path, w, h))
    return rt


def landscape_frames():
    """(origin xy cm, quad cm) per landscape label from the map (fallback: ue_scripts/terrain/data/meta.json)."""
    out = {}
    try:
        meta = json.load(open("C:/Users/confido_employee/ue_scripts/terrain/data/meta.json"))
        out["near"] = (meta["near"]["location_cm"][0], meta["near"]["location_cm"][1], meta["near"]["scale"][0])
        out["far"] = (meta["main"]["location_cm"][0], meta["main"]["location_cm"][1], meta["main"]["scale"][0])
    except Exception as ex:
        L("TDC meta.json: %s" % ex)
    return out


def make_mpc(frames):
    path = ROOT + "/MPC_BRTerrain"
    mpc = load(path)
    if mpc is None:
        mpc = AT.create_asset("MPC_BRTerrain", ROOT, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    nx, ny, nq = frames.get("near", (-2200.0, -12800.0, 25.0))
    fx, fy, fq = frames.get("far", (-211000.0, -415800.0, 200.0))
    # far mask origin quad: centred on FAR_CENTER (same formula as UBRTerrainDigSubsystem::EnsureScanned)
    import math
    fox = math.floor((FAR_CENTER[0] - fx) / fq) - FAR_SIZE[0] // 2
    foy = math.floor((FAR_CENTER[1] - fy) / fq) - FAR_SIZE[1] // 2
    vals = [("DigNear", (nx, ny, nq, 1.0)), ("DigNearSize", (NEAR_SIZE[0], NEAR_SIZE[1], 1.0 / NEAR_SIZE[0], 1.0 / NEAR_SIZE[1])),
            ("DigFar", (fx + fox * fq, fy + foy * fq, fq, 1.0)), ("DigFarSize", (FAR_SIZE[0], FAR_SIZE[1], 1.0 / FAR_SIZE[0], 1.0 / FAR_SIZE[1]))]
    vps = []
    for n, v in vals:
        p = unreal.CollectionVectorParameter()
        p.set_editor_property("parameter_name", n)
        p.set_editor_property("default_value", unreal.LinearColor(*[float(x) for x in v]))
        vps.append(p)
    mpc.set_editor_property("vector_parameters", vps)
    MASK_CONST.update(dict(nx=nx, ny=ny, nq=nq, nw=NEAR_SIZE[0], nh=NEAR_SIZE[1], fx=fx + fox * fq, fy=fy + foy * fq, fq=fq, fw=FAR_SIZE[0], fh=FAR_SIZE[1]))
    save(mpc)
    L("TDC mpc %s %s" % (path, vals))
    return mpc


MASK_HLSL_T = """// TERRAIN dig hole mask: 1 = keep the landscape pixel, 0 = a dig patch replaces it (1 texel per landscape quad, point sampled).
// The world mapping is baked as constants (UBRTerrainDigSubsystem derives the same from the landscape transforms + terrain.json
// mask.farCenterCm): material parameter collections are not visible to the Nanite programmable raster (measured: an MPC-driven
// mask clipped the non-Nanite landscape only).
const float3 NearP = float3(%(nx).1f, %(ny).1f, %(nq).1f);
const float4 NearS = float4(%(nw)d.0, %(nh)d.0, 1.0 / %(nw)d.0, 1.0 / %(nh)d.0);
const float3 FarP = float3(%(fx).1f, %(fy).1f, %(fq).1f);
const float4 FarS = float4(%(fw)d.0, %(fh)d.0, 1.0 / %(fw)d.0, 1.0 / %(fh)d.0);
float2 q = (WPos.xy - NearP.xy) / NearP.z;
if (q.x >= 0.0 && q.y >= 0.0 && q.x < NearS.x && q.y < NearS.y)
{
    return 1.0 - Near.SampleLevel(NearSampler, (floor(q) + 0.5) * NearS.zw, 0).r;
}
q = (WPos.xy - FarP.xy) / FarP.z;
if (q.x >= 0.0 && q.y >= 0.0 && q.x < FarS.x && q.y < FarS.y)
{
    return 1.0 - Far.SampleLevel(FarSampler, (floor(q) + 0.5) * FarS.zw, 0).r;
}
return 1.0;
"""
MASK_CONST = {}

FRESH_HLSL = """// TERRAIN fresh-dug soil over the landscape look (patches + clumps): vertex colour R = disturbed (1 = fresh loam)
float f = saturate(VC.r);
if (f <= 0.002) return C;
float2 p = float2(WPos.y, -WPos.x) * 0.01;
float3 d1 = Alb.Sample(AlbSampler, float3(p / 1.7, 2.0)).rgb;
float3 d2 = Alb.Sample(AlbSampler, float3(p / 0.55 + 0.37, 7.0)).rgb;
// moist, freshly turned loam is darker / more saturated than the sun-dried surface; crumbs from the mud layer
float3 fresh = lerp(d1, d2, 0.45) * float3(0.62, 0.55, 0.47);
return lerp(C, fresh, f);
"""


def custom(m, code, desc, inputs, out_type, x, y):
    cu = MEL.create_material_expression(m, unreal.MaterialExpressionCustom, x, y)
    cu.set_editor_property("code", code)
    cu.set_editor_property("description", desc)
    cu.set_editor_property("output_type", out_type)
    cis = []
    for n, _, _ in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        cis.append(ci)
    cu.set_editor_property("inputs", cis)
    for n, e, pin in inputs:
        MEL.connect_material_expressions(e, pin, cu, n)
    return cu


def mask_node(m, mpc, rt_near, rt_far, x, y):
    wp = MEL.create_material_expression(m, unreal.MaterialExpressionWorldPosition, x - 500, y)
    def tex(rt, yy):
        t = MEL.create_material_expression(m, unreal.MaterialExpressionTextureObject, x - 500, yy)
        t.set_editor_property("texture", rt)   # PostEditChange -> AutoSetSampleType (render target -> its own sampler type)
        L("TDC   texture object %s sampler %s" % (rt.get_name(), t.get_editor_property("sampler_type")))
        return t
    def col(name, yy):
        c = MEL.create_material_expression(m, unreal.MaterialExpressionCollectionParameter, x - 500, yy)
        c.set_editor_property("collection", mpc)
        c.set_editor_property("parameter_name", name)
        return c
    ins = [("WPos", wp, ""), ("Near", tex(rt_near, y + 60), ""), ("Far", tex(rt_far, y + 120), "")]
    return custom(m, MASK_HLSL_T % MASK_CONST, "BRTerrain dig mask", ins, unreal.CustomMaterialOutputType.CMOT_FLOAT1, x, y)


def fresh_dup(dst):
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    return eal.duplicate_asset(SRC if "Hole" not in dst else SRC_HOLE, dst)


def build_landscape_mat(dst, mpc, rt_near, rt_far):
    m = fresh_dup(dst)
    old = MEL.get_material_property_input_node(m, MP.MP_OPACITY_MASK)
    old_out = MEL.get_material_property_input_node_output_name(m, MP.MP_OPACITY_MASK) if old else ""
    mk = mask_node(m, mpc, rt_near, rt_far, -1800, 3200)
    if old:
        mul = MEL.create_material_expression(m, unreal.MaterialExpressionMultiply, -400, 3200)
        MEL.connect_material_expressions(old, old_out, mul, "A")
        MEL.connect_material_expressions(mk, "", mul, "B")
        MEL.connect_material_property(mul, "", MP.MP_OPACITY_MASK)
    else:
        MEL.connect_material_property(mk, "", MP.MP_OPACITY_MASK)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("opacity_mask_clip_value", 0.5)
    MEL.recompile_material(m)
    save(m)
    st = MEL.get_statistics(m)
    L("TDC material %s masked (old mask %s) ps=%s" % (dst, old.get_name() if old else None, st.num_pixel_shader_instructions))
    return m


def build_patch_mat(dst):
    m = fresh_dup(dst)
    base = MEL.get_material_property_input_node(m, MP.MP_BASE_COLOR)
    base_out = MEL.get_material_property_input_node_output_name(m, MP.MP_BASE_COLOR)
    if base_out == "return":
        base_out = ""   # the Custom node's main output
    alb = None
    for e in MEL.get_material_expressions(m):
        if isinstance(e, unreal.MaterialExpressionTextureObjectParameter) and str(e.get_editor_property("parameter_name")) == "Tex_Alb":
            alb = e
    vc = MEL.create_material_expression(m, unreal.MaterialExpressionVertexColor, -900, -400)
    wp = MEL.create_material_expression(m, unreal.MaterialExpressionWorldPosition, -900, -340)
    ins = [("C", base, base_out), ("VC", vc, ""), ("WPos", wp, ""), ("Alb", alb, "")]
    cu = custom(m, FRESH_HLSL, "BRTerrain fresh soil", ins, unreal.CustomMaterialOutputType.CMOT_FLOAT3, -500, -400)
    MEL.connect_material_property(cu, "", MP.MP_BASE_COLOR)
    # roughness -> 0.95 on fresh soil
    r = MEL.get_material_property_input_node(m, MP.MP_ROUGHNESS)
    r_out = MEL.get_material_property_input_node_output_name(m, MP.MP_ROUGHNESS) if r else ""
    if r:
        mask = MEL.create_material_expression(m, unreal.MaterialExpressionComponentMask, -700, -200)
        mask.set_editor_property("r", True); mask.set_editor_property("g", False); mask.set_editor_property("b", False); mask.set_editor_property("a", False)
        MEL.connect_material_expressions(vc, "", mask, "")
        c95 = MEL.create_material_expression(m, unreal.MaterialExpressionConstant, -700, -140)
        c95.set_editor_property("r", 0.95)
        lp = MEL.create_material_expression(m, unreal.MaterialExpressionLinearInterpolate, -450, -180)
        MEL.connect_material_expressions(r, r_out, lp, "A")
        MEL.connect_material_expressions(c95, "", lp, "B")
        MEL.connect_material_expressions(mask, "", lp, "Alpha")
        MEL.connect_material_property(lp, "", MP.MP_ROUGHNESS)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    MEL.recompile_material(m)
    save(m)
    st = MEL.get_statistics(m)
    L("TDC material %s (fresh soil, Tex_Alb %s) ps=%s" % (dst, alb.get_name() if alb else None, st.num_pixel_shader_instructions))
    return m


def assets():
    if not eal.does_directory_exist(ROOT):
        eal.make_directory(ROOT)
    rt_near = make_rt("RT_BRTerrain_MaskNear", *NEAR_SIZE)
    rt_far = make_rt("RT_BRTerrain_MaskFar", *FAR_SIZE)
    mpc = make_mpc(landscape_frames())
    m_land = build_landscape_mat(ROOT + "/M_BRTerrain_Landscape", mpc, rt_near, rt_far)
    m_hole = build_landscape_mat(ROOT + "/M_BRTerrain_LandscapeHole", mpc, rt_near, rt_far)
    m_patch = build_patch_mat(ROOT + "/M_BRTerrain_Patch")
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    return m_land, m_hole


def assign_map(m_land, m_hole):
    unreal.EditorLoadingAndSavingUtils.load_map("/Game/Maps/Range_Terrain")
    w = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    for a in unreal.GameplayStatics.get_all_actors_of_class(w, unreal.LandscapeProxy):
        lab = a.get_actor_label()
        before = (a.get_editor_property("landscape_material"), a.get_editor_property("landscape_hole_material"))
        if lab == "Landscape_RangeNear" or lab == "Landscape_Range":
            a.set_editor_property("landscape_material", m_land)
            if before[1] is not None:
                a.set_editor_property("landscape_hole_material", m_hole)
        L("TDC %s material %s -> %s | hole %s -> %s" % (lab, before[0].get_name() if before[0] else None, a.get_editor_property("landscape_material").get_name(),
                                                     before[1].get_name() if before[1] else None,
                                                     a.get_editor_property("landscape_hole_material").get_name() if a.get_editor_property("landscape_hole_material") else None))
    unreal.RangeTerrainEditorLibrary.finish_all_compilation()
    if NANITE:
        t0 = time.time()
        n = unreal.RangeEnv2Library.build_landscape_nanite(w, True)
        L("TDC nanite rebuilt: %d up to date, %.1f s" % (n, time.time() - t0))
    L("TDC landscapes: %s" % unreal.RangeEnv2Library.describe_landscapes(w))
    ok = False
    for i in range(20):
        ok = unreal.EditorLoadingAndSavingUtils.save_map(w, "/Game/Maps/Range_Terrain")
        if ok:
            break
        L("TDC save retry %d" % i)
        time.sleep(15)
    L("TDC saved Range_Terrain ok=%s" % ok)


if STAGE in ("all", "assets"):
    m_land, m_hole = assets()
else:
    m_land, m_hole = load(ROOT + "/M_BRTerrain_Landscape"), load(ROOT + "/M_BRTerrain_LandscapeHole")
if STAGE in ("all", "map"):
    assign_map(m_land, m_hole)
L("TDC DONE")
