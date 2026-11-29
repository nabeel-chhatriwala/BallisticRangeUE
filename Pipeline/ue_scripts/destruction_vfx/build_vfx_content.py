# W2 VFX content (headless, idempotent; NEW assets only under /Game/BRDestruction/VFX):
#   Meshes/SM_BRV_*      debris meshes (gen_meshes.py OBJ): chips, splinters, shards, flakes, clods, slivers (no Nanite, no collision)
#   Textures/T_BRV_Puff  8x8 dust puff flipbook (RG normal, B occlusion, A opacity), T_BRV_Haze 4x4 haze flipbook (gen_flipbooks.py)
#   M_BRV_Debris         opaque-masked DefaultLit mesh-particle master (ISM custom data: rgb, roughness, metallic, fade, specular, heat)
#   M_BRV_Dust           lit translucent "Surface ForwardShading" + per-pixel VSM directional shadow (TranslucentDirectionalLightShadowQuality)
#                        camera-facing ISM sprite flipbook with world-space normals from the baked flipbook -> billows shade with the sun,
#                        dust in shade is dark, dust inside a shaft through a hole is lit
#   M_BRV_DustVol        the same with the classic volumetric (non-directional) translucency lighting (A/B reference)
#   M_BRV_FogBlob        Volume-domain material (volumetric fog injection) for the lingering haze: sphere density x noise
#   MI_BRV_Puff / MI_BRV_Haze / MI_BRV_PuffVol / MI_BRV_HazeVol
# usage: run_build.sh [BRV_ONLY=mesh,tex,mat]
import glob
import json
import os
import unreal

L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
SRC = "C:/Users/confido_employee/ue_scripts/destruction_vfx/"
ROOT = "/Game/BRDestruction/VFX"
MDIR, TDIR = ROOT + "/Meshes", ROOT + "/Textures"
ONLY = os.environ.get("BRV_ONLY", "")
F1, F2, F3, F4 = (unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                  unreal.CustomMaterialOutputType.CMOT_FLOAT3, unreal.CustomMaterialOutputType.CMOT_FLOAT4)


def want(k):
    return not ONLY or k in ONLY.split(",")


for d in (ROOT, MDIR, TDIR):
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


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", val)
    return e


def custom(m, code, inputs, otype, x, y, desc="c", outs=()):
    c = E(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code)
    c.set_editor_property("output_type", otype)
    c.set_editor_property("description", desc)
    ins = []
    for n in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        ins.append(ci)
    c.set_editor_property("inputs", ins)
    if outs:
        ol = []
        for n, t in outs:
            co = unreal.CustomOutput()
            co.set_editor_property("output_name", n)
            co.set_editor_property("output_type", t)
            ol.append(co)
        c.set_editor_property("additional_outputs", ol)
    return c


def wire(m, node, pairs):
    for name, src, out in pairs:
        if not MEL.connect_material_expressions(src, out, node, name):
            L("BRV WIRE FAILED %s.%s -> %s" % (src.get_name(), out, name))


def new_mat(name, folder=ROOT):
    path = folder + "/" + name
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
        return m
    return AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())


def setp(o, k, v):
    try:
        o.set_editor_property(k, v)
    except Exception as ex:
        L("BRV setp %s.%s: %s" % (o.get_name(), k, ex))


def make_mi(name, parent, scalars=None, textures=None):
    path = ROOT + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, ROOT, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.clear_all_material_instance_parameters(mi)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (textures or {}).items():
        MEL.set_material_instance_texture_parameter_value(mi, k, v)
    MEL.update_material_instance(mi)
    eal.save_loaded_asset(mi)
    return mi


def cdata(m, n, x=-1500, y=-600):
    C = {}
    for i in range(n):
        e = E(m, unreal.MaterialExpressionPerInstanceCustomData, x, y + i * 80)
        e.set_editor_property("data_index", i)
        C["C%d" % i] = e
    return C


# ------------------------------------------------------------------------------------------------------------- meshes
if want("mesh"):
    files = sorted(glob.glob(SRC + "meshes/SM_BRV_*.obj"))
    AT.import_asset_tasks([task(f, MDIR, os.path.basename(f)[:-4]) for f in files])
    sms = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    info = {}
    for f in files:
        name = os.path.basename(f)[:-4]
        sm = eal.load_asset(MDIR + "/" + name)
        if not sm or not isinstance(sm, unreal.StaticMesh):
            # Interchange may name the asset after the OBJ object
            found = [a for a in eal.list_assets(MDIR, recursive=False) if name.lower() in a.lower()]
            L("BRV mesh %s missing (found %s)" % (name, found))
            continue
        try:
            ns = sm.get_editor_property("nanite_settings")
            ns.set_editor_property("enabled", False)
            sm.set_editor_property("nanite_settings", ns)
        except Exception as ex:
            L("BRV nanite %s: %s" % (name, ex))
        try:
            bs = sm.get_editor_property("body_setup")
            if bs:
                bs.set_editor_property("collision_trace_flag", unreal.CollisionTraceFlag.CTF_USE_SIMPLE_AS_COMPLEX)
        except Exception as ex:
            L("BRV collision %s: %s" % (name, ex))
        b = sm.get_bounding_box()
        ext = b.max - b.min
        info[name] = [round(ext.x, 3), round(ext.y, 3), round(ext.z, 3)]
        eal.save_loaded_asset(sm)
    L("BRV meshes: %d %s" % (len(info), json.dumps(info)))

# ----------------------------------------------------------------------------------------------------------- textures
if want("tex"):
    files = sorted(glob.glob(SRC + "tex/T_BRV_*.png"))
    AT.import_asset_tasks([task(f, TDIR, os.path.basename(f)[:-4]) for f in files])
    for f in files:
        name = os.path.basename(f)[:-4]
        t = eal.load_asset(TDIR + "/" + name)
        if not t:
            L("BRV texture %s missing" % name)
            continue
        t.set_editor_property("srgb", False)
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)   # BGRA8: normals + alpha stay clean
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_EFFECTS)
        eal.save_loaded_asset(t)
    L("BRV textures: %d" % len(files))

# ---------------------------------------------------------------------------------------------------------- materials
# ISM sprite custom data (same layout as UBRFxSubsystem::Render): 0 size cm, 1 rotation rad | streak pivot, 2-4 rgb, 5 alpha,
# 6 flipbook 0..1, 7 axial length cm
WPO_CODE = r"""
float2 c = UV - 0.5;
float3 R = ResolvedView.ViewToTranslatedWorld[0].xyz;
float3 U = ResolvedView.ViewToTranslatedWorld[1].xyz;
float3 F = ResolvedView.ViewToTranslatedWorld[2].xyz;
float3 o;
if (C7 > 0.0) {
  // velocity-stretched (jet / streak): axial quad along the instance X axis, C7 long, C0 wide, facing the camera
  float3 ax = normalize(AX);
  float3 w = cross(ax, F);
  w = dot(w, w) > 1e-6 ? normalize(w) : U;
  o = ax * (UV.x - C1) * C7 + w * c.y * C0;
} else {
  float s, co; sincos(C1, s, co);
  float2 r = float2(c.x * co - c.y * s, c.x * s + c.y * co);
  o = (R * r.x - U * r.y) * C0;
}
return o - LPW;
"""
# flipbook (frame blend, mip clamp) -> rgb = world normal, a = opacity; Occ out
DUST_CODE = r"""
float n = Cols * Rows;
float f = saturate(C6) * (n - 1.0);
float f0 = floor(f); float fr = f - f0; float f1 = min(f0 + 1.0, n - 1.0);
float2 uv = clamp(UV, 0.002, 0.998);
float2 a0 = (float2(fmod(f0, Cols), floor(f0 / Cols)) + uv) / float2(Cols, Rows);
float2 a1 = (float2(fmod(f1, Cols), floor(f1 / Cols)) + uv) / float2(Cols, Rows);
uint tw, th; Tex.GetDimensions(tw, th);
float2 dx = ddx(UV) * tw / Cols, dy = ddy(UV) * th / Rows;
float lod = clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0, log2(tw / Cols) - 3.0);
float4 t = lerp(Tex.SampleLevel(TexSampler, a0, lod), Tex.SampleLevel(TexSampler, a1, lod), fr);
// sprite-space normal -> world (camera basis, rotated with the sprite), softened toward the viewer (Soft)
float2 nn = (t.rg * 2.0 - 1.0) * NormalK;
float s, co; sincos(C7 > 0.0 ? 0.0 : C1, s, co);
float2 nr = float2(nn.x * co + nn.y * s, -nn.x * s + nn.y * co);
float3 R = ResolvedView.ViewToTranslatedWorld[0].xyz;
float3 Up = ResolvedView.ViewToTranslatedWorld[1].xyz;
float3 F = ResolvedView.ViewToTranslatedWorld[2].xyz;
float nz = sqrt(saturate(1.0 - dot(nr, nr)));
WN = normalize(R * nr.x + Up * nr.y - F * nz);
float near = saturate((PD - NearA) / max(NearB - NearA, 1.0));
float soft = saturate((SD - PD) / SoftDist);
float2 e = min(UV, 1.0 - UV);
float edge = smoothstep(0.0, 0.1, e.x) * smoothstep(0.0, 0.1, e.y);
Op = saturate(t.a * C5 * near * soft * edge * OpacityGain);
return float3(C2, C3, C4) * lerp(OccK, 1.0, t.b);
"""
DEBRIS_CODE = r"""
// per-facet mottling (mesh units: the debris meshes are 10 units across)
float3 q = floor(LP * 0.55 + 0.5);
float h = frac(sin(dot(q, float3(12.9898, 78.233, 37.719))) * 43758.5453);
return float3(C0, C1, C2) * lerp(0.84, 1.12, h);
"""
FOG_CODE = r"""
// LP = position in the sphere mesh's local space (BasicShapes/Sphere: radius 50): the blob follows the component transform
float r = length(LP) / 50.0;
float n = 0.0, a = 0.5, fq = 1.0 / max(Scale, 1.0);
float3 p = WP * fq + float3(0.0, 0.0, -T * 0.05);
for (int i = 0; i < 3; i++) { float3 s = sin(p * float3(1.7, 2.3, 1.9) + float3(1.3, 0.7, 2.1) * i) ; n += a * (s.x * s.y + s.z * 0.5); p = p * 2.07 + 3.1; a *= 0.5; }
float m = saturate(1.0 - r);
return Density * m * m * saturate(0.6 + 0.8 * n);
"""

if want("mat"):
    puff = eal.load_asset(TDIR + "/T_BRV_Puff2")   # v2 names: the v1 texture files stay locked by other agents' running games
    haze = eal.load_asset(TDIR + "/T_BRV_Haze2")

    # --- debris (mesh particles) -------------------------------------------------------------------------------------
    m = new_mat("M_BRV_Debris")
    setp(m, "blend_mode", unreal.BlendMode.BLEND_MASKED)
    setp(m, "shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    setp(m, "two_sided", True)
    setp(m, "used_with_instanced_static_meshes", True)
    setp(m, "opacity_mask_clip_value", 0.5)
    C = cdata(m, 8)
    lp = E(m, unreal.MaterialExpressionLocalPosition, -1500, 300)
    c = custom(m, DEBRIS_CODE, ["LP", "C0", "C1", "C2"], F3, -900, -500, "debris_col")
    wire(m, c, [("LP", lp, ""), ("C0", C["C0"], ""), ("C1", C["C1"], ""), ("C2", C["C2"], "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(C["C3"], "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(C["C4"], "", MP.MP_METALLIC)
    MEL.connect_material_property(C["C6"], "", MP.MP_SPECULAR)
    # dithered fade (interleaved gradient noise, animated per frame so TSR resolves it to a smooth fade)
    dth = custom(m, "float2 p = floor(Parameters.SvPosition.xy); float d = frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))) + View.StateFrameIndexMod8 * 0.618034); return A - d + 0.499;",
                 ["A"], F1, -900, 200, "dither")
    wire(m, dth, [("A", C["C5"], "")])
    MEL.connect_material_property(dth, "", MP.MP_OPACITY_MASK)
    # heat glow (hot jacket / spall fragments): C7 * orange, exposure-relative so it reads at noon and at dusk
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, -1200, 450)
    hc = custom(m, "return C7 * float3(1.0, 0.32, 0.06) * 3.0 / max(EA, 1e-6);", ["C7", "EA"], F3, -900, 400, "heat")
    wire(m, hc, [("C7", C["C7"], ""), ("EA", ea, "")])
    MEL.connect_material_property(hc, "", MP.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m); eal.save_loaded_asset(m)

    # --- dust sprites (two lighting variants) ------------------------------------------------------------------------
    def dust(name, per_pixel):
        d = new_mat(name)
        setp(d, "blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
        setp(d, "shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
        setp(d, "two_sided", True)
        setp(d, "used_with_instanced_static_meshes", True)
        setp(d, "tangent_space_normal", False)
        try:
            d.set_editor_property("max_world_position_offset_displacement", 3000.0)
        except Exception as ex:
            L("BRV maxwpo: %s" % ex)
        if per_pixel:
            setp(d, "translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
            setp(d, "translucent_directional_light_shadow_quality", 1.0)
        else:
            setp(d, "translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_VOLUMETRIC_NON_DIRECTIONAL)
        C = cdata(d, 8)
        uv = E(d, unreal.MaterialExpressionTextureCoordinate, -1500, -800)
        lpp = E(d, unreal.MaterialExpressionLocalPosition, -1800, 200)
        lpw = E(d, unreal.MaterialExpressionTransform, -1500, 200)
        lpw.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
        lpw.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
        MEL.connect_material_expressions(lpp, "", lpw, "")
        xv = E(d, unreal.MaterialExpressionConstant3Vector, -1800, 300); xv.set_editor_property("constant", unreal.LinearColor(1, 0, 0, 0))
        ax = E(d, unreal.MaterialExpressionTransform, -1500, 300)
        ax.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
        ax.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
        MEL.connect_material_expressions(xv, "", ax, "")
        w = custom(d, WPO_CODE, ["UV", "LPW", "AX", "C0", "C1", "C7"], F3, -1000, 200, "brv_wpo")
        wire(d, w, [("UV", uv, ""), ("LPW", lpw, ""), ("AX", ax, ""), ("C0", C["C0"], ""), ("C1", C["C1"], ""), ("C7", C["C7"], "")])
        MEL.connect_material_property(w, "", MP.MP_WORLD_POSITION_OFFSET)
        tx = E(d, unreal.MaterialExpressionTextureObjectParameter, -1500, -1000)
        tx.set_editor_property("parameter_name", "Tex"); tx.set_editor_property("texture", puff)
        tx.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
        S = {n: scalar(d, n, v, -1800, -1000 + i * 70) for i, (n, v) in enumerate([("Cols", 8.0), ("Rows", 8.0), ("NearA", 15.0), ("NearB", 60.0),
                                                                                  ("OpacityGain", 1.0), ("SoftDist", 20.0), ("NormalK", 0.75), ("OccK", 0.75)])}
        pd = E(d, unreal.MaterialExpressionPixelDepth, -1500, 450)
        sd = E(d, unreal.MaterialExpressionSceneDepth, -1500, 650)
        c = custom(d, DUST_CODE, ["UV", "Tex", "C1", "C2", "C3", "C4", "C5", "C6", "C7", "PD", "SD"] + list(S), F3, -700, -400, "brv_dust",
                   outs=[("Op", F1), ("WN", F3)])
        wire(d, c, [("UV", uv, ""), ("Tex", tx, ""), ("PD", pd, ""), ("SD", sd, "")] +
             [(k, C[k], "") for k in ("C1", "C2", "C3", "C4", "C5", "C6", "C7")] + [(k, v, "") for k, v in S.items()])
        MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
        MEL.connect_material_property(c, "Op", MP.MP_OPACITY)
        MEL.connect_material_property(c, "WN", MP.MP_NORMAL)
        r = E(d, unreal.MaterialExpressionConstant, -400, 0); r.set_editor_property("r", 1.0)
        MEL.connect_material_property(r, "", MP.MP_ROUGHNESS)
        sp = E(d, unreal.MaterialExpressionConstant, -400, 80); sp.set_editor_property("r", 0.1)
        MEL.connect_material_property(sp, "", MP.MP_SPECULAR)
        MEL.recompile_material(d); eal.save_loaded_asset(d)
        return d
    dpp = dust("M_BRV_Dust", True)
    dvol = dust("M_BRV_DustVol", False)
    make_mi("MI_BRV_Puff", dpp, {"Cols": 8, "Rows": 8}, {"Tex": puff})
    make_mi("MI_BRV_Haze", dpp, {"Cols": 4, "Rows": 4, "NormalK": 0.6, "OccK": 0.85, "SoftDist": 60, "NearA": 40, "NearB": 160}, {"Tex": haze})
    make_mi("MI_BRV_PuffVol", dvol, {"Cols": 8, "Rows": 8}, {"Tex": puff})
    make_mi("MI_BRV_HazeVol", dvol, {"Cols": 4, "Rows": 4, "NormalK": 0.6, "OccK": 0.85, "SoftDist": 60, "NearA": 40, "NearB": 160}, {"Tex": haze})

    # --- volumetric fog blob (lingering haze that the sun shafts light) --------------------------------------------
    v = new_mat("M_BRV_FogBlob")
    setp(v, "material_domain", unreal.MaterialDomain.MD_VOLUME)
    setp(v, "blend_mode", unreal.BlendMode.BLEND_ADDITIVE)
    setp(v, "shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    wp = E(v, unreal.MaterialExpressionWorldPosition, -1200, 0)
    lp = E(v, unreal.MaterialExpressionTransformPosition, -900, 100)
    lp.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    lp.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    MEL.connect_material_expressions(wp, "", lp, "")
    tm = E(v, unreal.MaterialExpressionTime, -1200, 300)
    den = scalar(v, "Density", 0.5, -1200, 400)
    scl = scalar(v, "Scale", 60.0, -1200, 480)
    c = custom(v, FOG_CODE, ["WP", "LP", "T", "Density", "Scale"], F1, -700, 100, "fogblob")
    wire(v, c, [("WP", wp, ""), ("LP", lp, ""), ("T", tm, ""), ("Density", den, ""), ("Scale", scl, "")])
    alb = E(v, unreal.MaterialExpressionVectorParameter, -700, -200)
    alb.set_editor_property("parameter_name", "Albedo"); alb.set_editor_property("default_value", unreal.LinearColor(0.6, 0.58, 0.55, 1))
    MEL.connect_material_property(alb, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "", MP.MP_OPACITY)   # volume domain: Opacity = extinction
    MEL.recompile_material(v); eal.save_loaded_asset(v)
    L("BRV materials done")

L("BRV build done")
