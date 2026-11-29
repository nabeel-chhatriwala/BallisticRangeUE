# W2 SURFACE content build (headless UnrealEditor-Cmd -run=pythonscript on the SURFACE shadow; Content is a junction into
# the real project, so this writes ONLY new assets under /Game/BRDestruction/Surface and never saves anything else).
# Idempotent: re-running replaces our own assets.  BRS_ONLY=tex,decal,glass,interior,wrap limits the steps.
#   textures  T_BRS_<set>_{L,H,N}   impact-mark sets (gen_surface.py, procedural)
#             T_BRSI_<set>_{D,N,R}  interior sets (gen_interior.py; Poly Haven CC0 plywood / gravel_embedded_concrete / rock_01 + procedural)
#   M_BRS_ImpactDecal   deferred decal (DBuffer colour+normal+roughness+metallic): layer masks coloured by parameters, POM
#                       with a frame from screen derivatives, world-space normal, back-face / grazing fade
#   M_BRS_ImpactRelief  normal-only deferred decal (dish / crushed ring around the mark)
#   M_BRS_GlassMark     translucent crack quad for glass (DBuffer decals do not apply to translucent surfaces)
#   M_BRS_Interior      object-space triplanar cut-face material (+ damage bands)
#   M_BRS_Wrap_PBR(+_Masked), M_BRS_Wrap_Default(+_Masked): copies of M_BR_PBR / M_Default_Project with the hit-list damage
#                       bands spliced in before the outputs (runtime MIDs copy every parameter of the original MI)
import glob
import os

import unreal

L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
CMOT = unreal.CustomMaterialOutputType
DIR = "/Game/BRDestruction/Surface"
SRC = "C:/Users/confido_employee/ue_scripts/surface/"
ONLY = os.environ.get("BRS_ONLY", "")
SAVED = []


def want(k):
    return not ONLY or k in ONLY.split(",")


def save(a):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(DIR), p
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)


if not eal.does_directory_exist(DIR):
    eal.make_directory(DIR)


# ─── textures ────────────────────────────────────────────────────────────────────────────────────────────────────────
def import_tex(files):
    tasks = []
    for f in files:
        t = unreal.AssetImportTask()
        t.set_editor_property("filename", f)
        t.set_editor_property("destination_path", DIR)
        t.set_editor_property("destination_name", os.path.basename(f)[:-4])
        t.set_editor_property("replace_existing", True)
        t.set_editor_property("automated", True)
        t.set_editor_property("save", False)
        tasks.append(t)
    AT.import_asset_tasks(tasks)
    n = 0
    for f in files:
        name = os.path.basename(f)[:-4]
        t = eal.load_asset(DIR + "/" + name)
        if not t:
            L("BRS build: texture %s missing" % name)
            continue
        if name.endswith("_N"):
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            t.set_editor_property("srgb", False)
        elif name.endswith("_D"):
            t.set_editor_property("srgb", True)
        elif name.endswith("_R"):
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            t.set_editor_property("srgb", False)
        else:   # _L / _H: linear RGBA masks
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_BC7)
            t.set_editor_property("srgb", False)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        save(t)
        n += 1
    L("BRS build: %d textures" % n)


if want("tex"):
    import_tex(sorted(glob.glob(SRC + "tex/T_BRS_*.png")) + sorted(glob.glob(SRC + "itex/T_BRSI_*.png")))


# ─── graph helpers ───────────────────────────────────────────────────────────────────────────────────────────────────
def new_mat(name):
    p = DIR + "/" + name
    if eal.does_asset_exist(p):
        eal.delete_asset(p)
    return AT.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, v, x, y):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", v)
    return e


def vec(m, name, v, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", unreal.LinearColor(*v))
    return e


def vec4(m, name, v, x, y):
    """vector parameter as float4 (RGB appended with A)"""
    p = vec(m, name, v, x, y)
    a = E(m, unreal.MaterialExpressionAppendVector, x + 220, y)
    MEL.connect_material_expressions(p, "", a, "A")
    MEL.connect_material_expressions(p, "A", a, "B")
    return a


def texobj(m, name, path, x, y):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    t = eal.load_asset(path)
    if t:
        e.set_editor_property("texture", t)
    return e


def custom(m, code, inputs, out_type, extra_outs, x, y, desc="BRS"):
    """inputs: list of (name, (expr, outname)); extra_outs: list of (name, CMOT)"""
    c = E(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code)
    c.set_editor_property("description", desc)
    c.set_editor_property("output_type", out_type)
    ins = []
    for n, _ in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", n)
        ins.append(ci)
    c.set_editor_property("inputs", ins)
    outs = []
    for n, t in extra_outs:
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", n)
        co.set_editor_property("output_type", t)
        outs.append(co)
    c.set_editor_property("additional_outputs", outs)
    for n, src in inputs:
        if src is None:
            continue
        ok = MEL.connect_material_expressions(src[0], src[1], c, n)
        if not ok:
            L("BRS build: connect %s -> %s.%s FAILED" % (src[0].get_name(), desc, n))
    return c


def conn(a, aout, prop):
    ok = MEL.connect_material_property(a, aout, prop)
    if not ok:
        L("BRS build: property %s from %s.%s FAILED" % (prop, a.get_name(), aout))


def cam_rel_pos(m, x, y):
    e = E(m, unreal.MaterialExpressionWorldPosition, x, y)
    e.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE)
    return e


def local_pos(m, x, y):
    wp = E(m, unreal.MaterialExpressionWorldPosition, x - 250, y)
    t = E(m, unreal.MaterialExpressionTransformPosition, x, y)
    t.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    t.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    if not MEL.connect_material_expressions(wp, "", t, ""):
        L("BRS build: TransformPosition input FAILED")
    return t


def xform_vec(m, src, src_out, frm, to, x, y):
    t = E(m, unreal.MaterialExpressionTransform, x, y)
    t.set_editor_property("transform_source_type", frm)
    t.set_editor_property("transform_type", to)
    if not MEL.connect_material_expressions(src, src_out, t, ""):
        L("BRS build: Transform input FAILED")
    return t


VS = unreal.MaterialVectorCoordTransformSource
VT = unreal.MaterialVectorCoordTransform

# ─── HLSL ────────────────────────────────────────────────────────────────────────────────────────────────────────────
HLSL_DECAL_FRAME = r"""
float2 uv = UV;
float3 dpx = ddx(Pc), dpy = ddy(Pc);
float2 dux = ddx(uv), duy = ddy(uv);
float3 HN = normalize(HitN + float3(0, 0, 1e-6));
float3 Ng = cross(dpx, dpy);
float ngl = length(Ng);
Ng = ngl > 1e-14 ? Ng / ngl : HN;
if (dot(Ng, Vc) < 0) Ng = -Ng;
float3 dp2perp = cross(dpy, Ng);
float3 dp1perp = cross(Ng, dpx);
float3 T = dp2perp * dux.x + dp1perp * duy.x;
float3 B = dp2perp * dux.y + dp1perp * duy.y;
float3 Tn = normalize(T + 1e-12), Bn = normalize(B + 1e-12);
float fade = saturate((dot(Ng, HN) - FadeDot) / 0.25);
float vi = floor(Variant + 0.5);
float2 cell = float2(fmod(vi, 2.0), floor(vi / 2.0)) * 0.5;
float2 gx = dux * 0.5, gy = duy * 0.5;
float2 uvp = uv;
int steps = (int)PomSteps;
if (steps > 0 && PomDepth > 0)
{
    float3 Vt = float3(dot(Vc, Tn), dot(Vc, Bn), dot(Vc, Ng));
    float2 dir = -Vt.xy / max(Vt.z, 0.3) * PomDepth;
    float2 uv0 = uv - dir * (1.0 - 0.92);
    float stepT = 1.0 / (float)steps;
    float t = 0, prevT = 0, hPrev = 1.0, h = 1.0;
    [loop] for (int i = 0; i < 64; i++)
    {
        if (i >= steps) break;
        h = TexH.SampleGrad(TexHSampler, cell + clamp(uv0 + dir * t, 0.002, 0.998) * 0.5, gx, gy).r;
        if (1.0 - t <= h) break;
        prevT = t; hPrev = h;
        t += stepT;
    }
    float a = (1.0 - prevT) - hPrev, b = (1.0 - t) - h;
    float w = saturate(a / max(a - b, 1e-5));
    uvp = uv0 + dir * lerp(prevT, t, w);
}
float2 auv = cell + clamp(uvp, 0.002, 0.998) * 0.5;
float edgeFade = 1.0 - smoothstep(0.42, 0.5, max(abs(uvp.x - 0.5), abs(uvp.y - 0.5)));
"""

HLSL_DECAL = HLSL_DECAL_FRAME + r"""
float4 Lm = TexL.SampleGrad(TexLSampler, auv, gx, gy);
float4 Hm = TexH.SampleGrad(TexHSampler, auv, gx, gy);
float2 nxy = (TexN.SampleGrad(TexNSampler, auv, gx, gy).xy * 2 - 1) * NormalK;
float nz = sqrt(saturate(1 - dot(nxy, nxy)));
NormalWS = normalize(Tn * nxy.x + Bn * nxy.y + Ng * max(nz, 0.05));
float wIn = Lm.r * MidOnInner;
float3 c = lerp(MidColor, InnerColor, Lm.r);
c = lerp(c, MidColor, Lm.g * wIn);
c = lerp(c, CoreColor, Lm.b);
c *= lerp(1.0, Hm.g * 2.0, DetailK) * lerp(1.0, Hm.a, AOK);
float r = lerp(MidRough, InnerRough, Lm.r); r = lerp(r, MidRough, Lm.g * wIn); r = lerp(r, CoreRough, Lm.b);
Rough = saturate(r + (Hm.b - 0.5) * RoughDetail);
float mt = lerp(MidMetal, InnerMetal, Lm.r); mt = lerp(mt, MidMetal, Lm.g * wIn); mt = lerp(mt, CoreMetal, Lm.b);
Metal = saturate(mt);
float midOnly = saturate(Lm.g - Lm.r - Lm.b);
Alpha = saturate(Lm.a * lerp(1.0, MidAlpha, midOnly) * fade * edgeFade * Opacity);
return max(c, 0);
"""

HLSL_RELIEF = HLSL_DECAL_FRAME + r"""
float2 nxy = (TexN.SampleGrad(TexNSampler, auv, gx, gy).xy * 2 - 1) * NormalK;
float nz = sqrt(saturate(1 - dot(nxy, nxy)));
float rr = length(uv * 2 - 1);
Alpha = saturate((1.0 - smoothstep(0.55, 0.92, rr)) * fade * ReliefK * Opacity);
return normalize(Tn * nxy.x + Bn * nxy.y + Ng * max(nz, 0.05));
"""

HLSL_GLASS = r"""
float vi = floor(Variant + 0.5);
float2 cell = float2(fmod(vi, 2.0), floor(vi / 2.0)) * 0.5;
float2 auv = cell + clamp(UV, 0.002, 0.998) * 0.5;
float4 Lm = TexL.Sample(TexLSampler, auv);
float2 nxy = (TexN.Sample(TexNSampler, auv).xy * 2 - 1) * 3.0;
NormalT = normalize(float3(nxy, 1));
float crack = Lm.r, crush = Lm.g, hole = Lm.b;
Alpha = saturate(max(crack * CrackAlpha, crush * CrushAlpha) * (1 - hole));
Rgh = lerp(Rough, 0.55, crush);
return lerp(CrushColor, CrackColor, saturate(crack - crush * 0.5));
"""

# hit-list damage bands (shared by the wrap masters and the interior): q = distance to the nearest hit in hit radii
# (planes: 1 at the cut + distance / band), noisy edge; out = (l1 exposed under-layer, l2 crushed / primer, l3 stain, hole)
HLSL_BANDS = r"""
struct FBRS
{
    float h3(float3 p) { p = frac(p * 0.3183099 + 0.1); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
    float vn(float3 x)
    {
        float3 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(lerp(h3(i), h3(i + float3(1,0,0)), f.x), lerp(h3(i + float3(0,1,0)), h3(i + float3(1,1,0)), f.x), f.y),
                    lerp(lerp(h3(i + float3(0,0,1)), h3(i + float3(1,0,1)), f.x), lerp(h3(i + float3(0,1,1)), h3(i + float3(1,1,1)), f.x), f.y), f.z);
    }
};
FBRS F;
float4 Hs[16] = { H0, H1, H2, H3, H4, H5, H6, H7, H8, H9, H10, H11, H12, H13, H14, H15 };
float4 Ps[4] = { P0, P1, P2, P3 };
float best = 1e6; float3 g = 0; float holeQ = 1e6;
int nh = (int)NumHits;
[loop] for (int i = 0; i < 16; i++)
{
    if (i >= nh) break;
    float4 h = Hs[i];
    float r = abs(h.w);
    if (r <= 1e-4) continue;
    float3 d = Lp - h.xyz;
    float dist = length(d);
    float q = dist / r;
    if (h.w < 0) holeQ = min(holeQ, q);
    if (q < best) { best = q; g = d / max(dist, 1e-4); }
}
int np = (int)NumPlanes;
float pb = max(PlaneBand, 0.01);
[loop] for (int j = 0; j < 4; j++)
{
    if (j >= np) break;
    float4 p = Ps[j];
    float s = dot(Lp, p.xyz) - p.w;
    float q = 1.0 + abs(s) / pb * (Bands.y - 1.0);
    if (q < best) { best = q; g = p.xyz * sign(s); }
}
float n1 = 0.5;
if (best < Bands.z + Bands.w + 0.5 || holeQ < 2.0)
{
    float3 np3 = Lp * NoiseScale;
    n1 = F.vn(np3) * 0.6 + F.vn(np3 * 2.7 + 11.3) * 0.3 + F.vn(np3 * 7.1 + 3.7) * 0.1;
}
float qn = best + (n1 - 0.5) * 2.0 * Bands.w;
float l1 = 1.0 - smoothstep(Bands.x - 0.06, Bands.x + 0.06, qn);
float l2 = (1.0 - smoothstep(Bands.y - 0.08, Bands.y + 0.08, qn)) * (1.0 - l1);
float l3 = (1.0 - smoothstep(Bands.y, Bands.z, qn)) * (1.0 - l1 - l2);
float hole = 1.0 - step(1.0 + (n1 - 0.5) * 0.5, holeQ);
Grad = g;
Noise = n1;
return float4(l1, l2, l3, hole);
"""

HLSL_COMPOSE = r"""
float l1 = Bd.x, l2 = Bd.y, l3 = Bd.z, hole = Bd.w;
float k = 0.85 + 0.3 * Noise;
float3 c = lerp(BaseColor, L1Color * k, l1);
c = lerp(c, L2Color * k, l2);
c = lerp(c, L3Color, l3 * L3K);
RoughO = lerp(lerp(lerp(Rough, L1Rough, l1), L2Rough, l2), saturate(Rough + 0.15), l3 * L3K);
MetalO = lerp(lerp(Metal, L1Metal, l1), L2Metal, l2);
AOO = AO * (1.0 - 0.35 * l1);
MaskO = Mask * (1.0 - hole);
return c;
"""

# the normal is composed in its own node: it must not depend on base colour (glTF iridescence reads PixelNormalWS)
HLSL_COMPOSE_N = r"""
float l1 = Bd.x;
// edge: the paint / skin step at the l1 boundary faces the hole
float e = saturate(l1 * (1.0 - l1) * 4.0) * Edge;
float2 gt = GradT.xy;
float gl = length(gt);
float3 n = NormalT;
if (gl > 1e-4) n.xy -= gt / gl * e;
n.xy += (Noise - 0.5) * 0.6 * l1;
return normalize(n);
"""

HLSL_INTERIOR = r"""
struct FBRI
{
    float h3(float3 p) { p = frac(p * 0.3183099 + 0.1); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
    float vn(float3 x)
    {
        float3 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(lerp(h3(i), h3(i + float3(1,0,0)), f.x), lerp(h3(i + float3(0,1,0)), h3(i + float3(1,1,0)), f.x), f.y),
                    lerp(lerp(h3(i + float3(0,0,1)), h3(i + float3(1,0,1)), f.x), lerp(h3(i + float3(0,1,1)), h3(i + float3(1,1,1)), f.x), f.y), f.z);
    }
};
FBRI F;
float3 G = GrainAxis.w > 0.5 ? normalize(GrainAxis.xyz + 1e-6) : float3(0, 0, 1);
float3 A = normalize(abs(G.z) < 0.9 ? cross(G, float3(0, 0, 1)) : cross(G, float3(1, 0, 0)));
float3 Bv = cross(G, A);
float3 Ln2 = normalize(Ln + 1e-6);
float3 pc = float3(dot(Lp, A), dot(Lp, Bv), dot(Lp, G));
float3 q = pc / max(TileCm, 0.1);
float3 nq = float3(dot(Ln2, A), dot(Ln2, Bv), dot(Ln2, G));
float3 w = pow(abs(nq), 4.0); w /= (w.x + w.y + w.z + 1e-5);
float2 uvX = float2(q.z, q.y), uvY = float2(q.z, q.x), uvZ = float2(q.x, q.y);
float3 dX = TexD.Sample(TexDSampler, uvX).rgb, dY = TexD.Sample(TexDSampler, uvY).rgb, dZ = TexD.Sample(TexDSampler, uvZ).rgb;
float3 rX = TexR.Sample(TexRSampler, uvX).rgb, rY = TexR.Sample(TexRSampler, uvY).rgb, rZ = TexR.Sample(TexRSampler, uvZ).rgb;
float3 tX = TexN.Sample(TexNSampler, uvX).xyz * 2 - 1, tY = TexN.Sample(TexNSampler, uvY).xyz * 2 - 1, tZ = TexN.Sample(TexNSampler, uvZ).xyz * 2 - 1;
tX.z = sqrt(saturate(1 - dot(tX.xy, tX.xy))); tY.z = sqrt(saturate(1 - dot(tY.xy, tY.xy))); tZ.z = sqrt(saturate(1 - dot(tZ.xy, tZ.xy)));
tX.xy *= NormalK; tY.xy *= NormalK; tZ.xy *= NormalK;
if (RingsPerCm > 0 && GrainAxis.w > 0.5)
{
    // end grain: growth rings around a pith outside the member (arcs across a board), earlywood / latewood, pores
    float2 pp = pc.xy - float2(-23.0, -31.0);
    float rr = length(pp) + (F.vn(float3(pc.xy * 0.35, 1.7)) - 0.5) * 1.6;
    float ring = frac(rr * RingsPerCm);
    float late = smoothstep(0.62, 0.8, ring) * (1.0 - smoothstep(0.9, 1.0, ring));
    float pores = step(0.82, F.vn(float3(pc.xy * 9.0, 3.1)));
    dZ = (0.56 - 0.2 * late - 0.12 * pores).xxx * float3(1.02, 1.0, 0.97);
    rZ = float3(0.92, 1.0 - 0.3 * pores, 0.5 - 0.2 * late);
    tZ = normalize(float3((F.vn(float3(pc.xy * 3.0, 0.5)) - 0.5) * 0.3, (F.vn(float3(pc.xy * 3.0, 7.5)) - 0.5) * 0.3, 1));
}
float3 d = dX * w.x + dY * w.y + dZ * w.z;
float3 rr3 = rX * w.x + rY * w.y + rZ * w.z;
float3 sg = sign(nq + 1e-6);
float3 nX = float3(sg.x * tX.z, tX.y, tX.x);
float3 nY = float3(tY.y, sg.y * tY.z, tY.x);
float3 nZ = float3(tZ.x, tZ.y, sg.z * tZ.z);
float3 nf = normalize(nX * w.x + nY * w.y + nZ * w.z);
NormalL = normalize(A * nf.x + Bv * nf.y + G * nf.z);
RoughO = saturate(Rough * (0.6 + 0.8 * rr3.r));
AOO = rr3.g;
float3 c = Tint * (1.0 + (d * 2.0 - 1.0) * DetailK);
// damage bands continue onto the cut face: crushed / dusty near the hits
c = lerp(c, L3Color, Bd.z * L3K * 0.6);
c = lerp(c, c * 1.25, Bd.x * 0.5);
return max(c, 0);
"""

HIT_INPUTS = ["H%d" % i for i in range(16)]
PLANE_INPUTS = ["P%d" % i for i in range(4)]


def band_node(m, x, y):
    """hit-list + plane parameters -> BRS_Bands custom node (output float4 bands + Grad + Noise)"""
    lp = local_pos(m, x - 400, y)
    ins = [("Lp", (lp, ""))]
    for i, n in enumerate(HIT_INPUTS):
        ins.append((n, (vec4(m, "BRS_" + n, (0, 0, 0, 0), x - 900, y + 60 * i), "")))
    for i, n in enumerate(PLANE_INPUTS):
        ins.append((n, (vec4(m, "BRS_" + n, (0, 0, 0, 0), x - 900, y + 1000 + 60 * i), "")))
    ins.append(("NumHits", (scalar(m, "BRS_NumHits", 0.0, x - 600, y + 1300), "")))
    ins.append(("NumPlanes", (scalar(m, "BRS_NumPlanes", 0.0, x - 600, y + 1360), "")))
    ins.append(("Bands", (vec4(m, "BRS_Bands", (1.35, 1.8, 3.0, 0.35), x - 600, y + 1420), "")))
    ins.append(("NoiseScale", (scalar(m, "BRS_NoiseScale", 0.35, x - 600, y + 1480), "")))
    ins.append(("PlaneBand", (scalar(m, "BRS_PlaneBand", 2.5, x - 600, y + 1540), "")))
    return custom(m, HLSL_BANDS, ins, CMOT.CMOT_FLOAT4, [("Grad", CMOT.CMOT_FLOAT3), ("Noise", CMOT.CMOT_FLOAT1)], x, y, "BRS_Bands")


def halo_params(m, x, y):
    return [("L1Color", (vec(m, "BRS_L1Color", (0.4, 0.4, 0.4, 1), x, y), "")),
            ("L2Color", (vec(m, "BRS_L2Color", (0.5, 0.5, 0.5, 1), x, y + 60), "")),
            ("L3Color", (vec(m, "BRS_L3Color", (0.5, 0.5, 0.48, 1), x, y + 120), "")),
            ("L1Rough", (scalar(m, "BRS_L1Rough", 0.85, x, y + 180), "")),
            ("L1Metal", (scalar(m, "BRS_L1Metal", 0.0, x, y + 240), "")),
            ("L2Rough", (scalar(m, "BRS_L2Rough", 0.9, x, y + 300), "")),
            ("L2Metal", (scalar(m, "BRS_L2Metal", 0.0, x, y + 360), "")),
            ("L3K", (scalar(m, "BRS_L3K", 0.35, x, y + 420), "")),
            ("Edge", (scalar(m, "BRS_Edge", 0.6, x, y + 480), ""))]


# ─── decal masters ───────────────────────────────────────────────────────────────────────────────────────────────────
DC_MODE = False   # v2 decal masters: per-decal data (hit normal, variant, POM steps) come from the decal's DecalColor


def dc_hlsl(code):
    """per-decal values from DecalColor (RGB = hit normal, A = variant + 4 x POM steps): one shared MID per material"""
    if not DC_MODE:
        return code
    code = code.replace("float3 HN = normalize(HitN + float3(0, 0, 1e-6));", "float3 HN = normalize(DC.xyz + float3(0, 0, 1e-6));")
    code = code.replace("float vi = floor(Variant + 0.5);", "float vi = fmod(floor(DC.w + 0.5), 4.0);")
    code = code.replace("int steps = (int)PomSteps;", "int steps = (int)floor((DC.w + 0.5) / 4.0);")
    return code


def decal_common_inputs(m):
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1600, -300)
    pc = cam_rel_pos(m, -1600, -200)
    vc = E(m, unreal.MaterialExpressionCameraVectorWS, -1600, -100)
    first = DIR + "/T_BRS_Masonry_"
    if DC_MODE:
        dc = E(m, unreal.MaterialExpressionDecalColor, -1600, 0)
        per = [("DC", (dc, "RGBA"))]
    else:
        per = [("HitN", (vec(m, "HitN", (0, 0, 1, 0), -1600, 0), "")),
               ("Variant", (scalar(m, "Variant", 0.0, -1600, 60), "")),
               ("PomSteps", (scalar(m, "PomSteps", 0.0, -1600, 180), ""))]
    return [("UV", (uv, "")), ("Pc", (pc, "")), ("Vc", (vc, ""))] + per + [
            ("PomDepth", (scalar(m, "PomDepth", 0.12, -1600, 120), "")),
            ("FadeDot", (scalar(m, "FadeDot", 0.2, -1600, 240), "")),
            ("NormalK", (scalar(m, "NormalK", 1.0, -1600, 300), "")),
            ("Opacity", (scalar(m, "Opacity", 1.0, -1600, 360), "")),
            ("TexH", (texobj(m, "TexH", first + "H", -1600, 420), "")),
            ("TexN", (texobj(m, "TexN", first + "N", -1600, 520), ""))]


def build_decal(name="M_BRS_ImpactDecal"):
    m = new_mat(name)
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("tangent_space_normal", False)
    ins = decal_common_inputs(m)
    ins += [("TexL", (texobj(m, "TexL", DIR + "/T_BRS_Masonry_L", -1600, 620), "")),
            ("InnerColor", (vec(m, "InnerColor", (0.3, 0.3, 0.3, 1), -1300, -300), "")),
            ("MidColor", (vec(m, "MidColor", (0.5, 0.5, 0.48, 1), -1300, -240), "")),
            ("CoreColor", (vec(m, "CoreColor", (0.02, 0.02, 0.02, 1), -1300, -180), ""))]
    for i, (n, d) in enumerate((("InnerRough", 0.9), ("MidRough", 0.95), ("CoreRough", 0.7), ("InnerMetal", 0.0), ("MidMetal", 0.0), ("CoreMetal", 0.0),
                                ("MidOnInner", 0.5), ("DetailK", 1.0), ("AOK", 1.0), ("RoughDetail", 0.4), ("MidAlpha", 1.0))):
        ins.append((n, (scalar(m, n, d, -1300, -100 + 60 * i), "")))
    c = custom(m, dc_hlsl(HLSL_DECAL), ins, CMOT.CMOT_FLOAT3, [("Rough", CMOT.CMOT_FLOAT1), ("Metal", CMOT.CMOT_FLOAT1), ("NormalWS", CMOT.CMOT_FLOAT3), ("Alpha", CMOT.CMOT_FLOAT1)],
               -600, 0, "BRS_Decal")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Rough", MP.MP_ROUGHNESS)
    conn(c, "Metal", MP.MP_METALLIC)
    conn(c, "NormalWS", MP.MP_NORMAL)
    conn(c, "Alpha", MP.MP_OPACITY)
    MEL.recompile_material(m)
    save(m)


def build_relief(name="M_BRS_ImpactRelief"):
    m = new_mat(name)
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("tangent_space_normal", False)
    ins = decal_common_inputs(m)
    ins.append(("ReliefK", (scalar(m, "ReliefK", 1.0, -1300, 0), "")))
    c = custom(m, dc_hlsl(HLSL_RELIEF), ins, CMOT.CMOT_FLOAT3, [("Alpha", CMOT.CMOT_FLOAT1)], -600, 0, "BRS_Relief")
    conn(c, "", MP.MP_NORMAL)
    conn(c, "Alpha", MP.MP_OPACITY)
    MEL.recompile_material(m)
    save(m)


def build_glass():
    m = new_mat("M_BRS_GlassMark")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1300, -200)
    ins = [("UV", (uv, "")), ("Variant", (scalar(m, "Variant", 0.0, -1300, -100), "")),
           ("TexL", (texobj(m, "TexL", DIR + "/T_BRS_Glass_L", -1300, 0), "")),
           ("TexN", (texobj(m, "TexN", DIR + "/T_BRS_Glass_N", -1300, 100), "")),
           ("CrackColor", (vec(m, "CrackColor", (0.8, 0.85, 0.85, 1), -1300, 200), "")),
           ("CrushColor", (vec(m, "CrushColor", (0.75, 0.78, 0.78, 1), -1300, 260), "")),
           ("CrackAlpha", (scalar(m, "CrackAlpha", 0.75, -1300, 320), "")),
           ("CrushAlpha", (scalar(m, "CrushAlpha", 0.85, -1300, 380), "")),
           ("Rough", (scalar(m, "Rough", 0.15, -1300, 440), ""))]
    c = custom(m, HLSL_GLASS, ins, CMOT.CMOT_FLOAT3, [("NormalT", CMOT.CMOT_FLOAT3), ("Alpha", CMOT.CMOT_FLOAT1), ("Rgh", CMOT.CMOT_FLOAT1)], -600, 0, "BRS_Glass")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "NormalT", MP.MP_NORMAL)
    conn(c, "Alpha", MP.MP_OPACITY)
    conn(c, "Rgh", MP.MP_ROUGHNESS)
    sp = E(m, unreal.MaterialExpressionConstant, -300, 300)
    sp.set_editor_property("r", 0.8)
    conn(sp, "", MP.MP_SPECULAR)
    MEL.recompile_material(m)
    save(m)


def build_interior():
    m = new_mat("M_BRS_Interior")
    m.set_editor_property("tangent_space_normal", False)
    lp = local_pos(m, -1800, -400)
    vn = E(m, unreal.MaterialExpressionVertexNormalWS, -2000, -300)
    ln = xform_vec(m, vn, "", VS.TRANSFORMSOURCE_WORLD, VT.TRANSFORM_LOCAL, -1800, -300)
    bands = band_node(m, -1300, 600)
    ins = [("Lp", (lp, "")), ("Ln", (ln, "")),
           ("TexD", (texobj(m, "TexD", DIR + "/T_BRSI_Concrete_D", -1800, -200), "")),
           ("TexN", (texobj(m, "TexN", DIR + "/T_BRSI_Concrete_N", -1800, -100), "")),
           ("TexR", (texobj(m, "TexR", DIR + "/T_BRSI_Concrete_R", -1800, 0), "")),
           ("Tint", (vec(m, "Tint", (0.3, 0.3, 0.3, 1), -1500, -400), "")),
           ("GrainAxis", (vec4(m, "GrainAxis", (0, 0, 1, 0), -1500, -340), "")),
           ("TileCm", (scalar(m, "TileCm", 40.0, -1500, -280), "")),
           ("RingsPerCm", (scalar(m, "RingsPerCm", 0.0, -1500, -220), "")),
           ("Rough", (scalar(m, "Rough", 0.85, -1500, -160), "")),
           ("NormalK", (scalar(m, "NormalK", 1.0, -1500, -100), "")),
           ("DetailK", (scalar(m, "DetailK", 1.0, -1500, -40), "")),
           ("Bd", (bands, "")),
           ("L3Color", (vec(m, "BRS_L3Color", (0.5, 0.5, 0.48, 1), -1500, 20), "")),
           ("L3K", (scalar(m, "BRS_L3K", 0.35, -1500, 80), ""))]
    c = custom(m, HLSL_INTERIOR, ins, CMOT.CMOT_FLOAT3, [("NormalL", CMOT.CMOT_FLOAT3), ("RoughO", CMOT.CMOT_FLOAT1), ("AOO", CMOT.CMOT_FLOAT1)], -700, 0, "BRS_Interior")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "RoughO", MP.MP_ROUGHNESS)
    conn(c, "AOO", MP.MP_AMBIENT_OCCLUSION)
    nw = xform_vec(m, c, "NormalL", VS.TRANSFORMSOURCE_LOCAL, VT.TRANSFORM_WORLD, -300, 200)
    conn(nw, "", MP.MP_NORMAL)
    conn(scalar(m, "Metal", 0.0, -300, 300), "", MP.MP_METALLIC)
    conn(scalar(m, "Specular", 0.5, -300, 360), "", MP.MP_SPECULAR)
    MEL.recompile_material(m)
    save(m)


# ─── wraps: copy a project master, splice the bands in front of its outputs ──────────────────────────────────────────
def prop_input(m, prop):
    n = MEL.get_material_property_input_node(m, prop)
    if not n:
        return None
    return (n, str(MEL.get_material_property_input_node_output_name(m, prop)))


def build_wrap(src, name, masked, force_switches=False):
    dst = DIR + "/" + name
    if eal.does_asset_exist(dst):
        eal.delete_asset(dst)
    m = eal.duplicate_asset(src, dst)
    if not m:
        L("BRS build: duplicate %s -> %s FAILED" % (src, dst))
        return
    if masked:
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    for f in ("used_with_nanite", "used_with_instanced_static_meshes"):
        m.set_editor_property(f, True)
    ins = {}
    for key, prop in (("BaseColor", MP.MP_BASE_COLOR), ("Rough", MP.MP_ROUGHNESS), ("Metal", MP.MP_METALLIC), ("NormalT", MP.MP_NORMAL),
                      ("AO", MP.MP_AMBIENT_OCCLUSION), ("Mask", MP.MP_OPACITY_MASK)):
        ins[key] = prop_input(m, prop)
    defaults = {"BaseColor": (0.5, 0.5, 0.5), "Rough": 0.6, "Metal": 0.0, "NormalT": (0, 0, 1), "AO": 1.0, "Mask": 1.0}
    for k, v in defaults.items():
        if ins[k] is None:
            if isinstance(v, tuple):
                c = E(m, unreal.MaterialExpressionConstant3Vector, -900, 0)
                c.set_editor_property("constant", unreal.LinearColor(v[0], v[1], v[2], 1))
            else:
                c = E(m, unreal.MaterialExpressionConstant, -900, 0)
                c.set_editor_property("r", v)
            ins[k] = (c, "")
    bands = band_node(m, 1500, 1200)
    gt = xform_vec(m, bands, "Grad", VS.TRANSFORMSOURCE_LOCAL, VT.TRANSFORM_TANGENT, 1800, 1100)
    hp = halo_params(m, 1800, 1300)
    cins = [(k, ins[k]) for k in ("BaseColor", "Rough", "Metal", "AO", "Mask")]
    cins += [("Bd", (bands, "")), ("Noise", (bands, "Noise"))]
    cins += [x for x in hp if x[0] != "Edge"]
    c = custom(m, HLSL_COMPOSE, cins, CMOT.CMOT_FLOAT3, [("RoughO", CMOT.CMOT_FLOAT1), ("MetalO", CMOT.CMOT_FLOAT1),
                                                        ("AOO", CMOT.CMOT_FLOAT1), ("MaskO", CMOT.CMOT_FLOAT1)], 2300, 600, "BRS_Compose")
    nins = [("NormalT", ins["NormalT"]), ("Bd", (bands, "")), ("GradT", (gt, "")), ("Noise", (bands, "Noise"))] + [x for x in hp if x[0] == "Edge"]
    cn = custom(m, HLSL_COMPOSE_N, nins, CMOT.CMOT_FLOAT3, [], 2300, 1000, "BRS_ComposeN")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "RoughO", MP.MP_ROUGHNESS)
    conn(c, "MetalO", MP.MP_METALLIC)
    conn(cn, "", MP.MP_NORMAL)
    conn(c, "AOO", MP.MP_AMBIENT_OCCLUSION)
    if masked:
        conn(c, "MaskO", MP.MP_OPACITY_MASK)
    MEL.recompile_material(m)
    save(m)
    L("BRS build: wrap %s from %s (masked %s)" % (name, src, masked))


def set_switch_defaults(m, value):
    """static switch parameter defaults of a material (the glTF master): all on"""
    n = 0
    exprs = MEL.get_material_expressions(m)
    L("BRS build: %s has %d expressions, switches %s" % (m.get_name(), len(exprs), [str(x) for x in MEL.get_static_switch_parameter_names(m)]))
    for e in exprs:
        if isinstance(e, unreal.MaterialExpressionStaticSwitchParameter):
            nm = str(e.get_editor_property("parameter_name"))
            if nm.startswith("bHas") and "Iridescence" not in nm and "Anisotropy" not in nm:
                e.set_editor_property("default_value", value)
                n += 1
    return n


if want("decal"):
    build_decal()
    build_relief()
if want("decal2"):
    DC_MODE = True
    build_decal("M_BRS_ImpactDecal2")
    build_relief("M_BRS_ImpactRelief2")
    DC_MODE = False
if want("glass"):
    build_glass()
if want("interior"):
    build_interior()
# v2 names: the v1 wrap assets (M_BRS_Wrap_*) may be loaded by other agents' running games (file locks) - superseded
WV = os.environ.get("BRS_WRAPV", "2")
if want("wrap"):
    build_wrap("/Game/Range/Materials/M_BR_PBR", "M_BRS_Wrap%s_PBR" % WV, False)
    build_wrap("/Game/Range/Materials/M_BR_PBR", "M_BRS_Wrap%s_PBR_Masked" % WV, True)
    for nm, masked in (("M_BRS_Wrap%s_Default" % WV, False), ("M_BRS_Wrap%s_Default_Masked" % WV, True)):
        build_wrap("/Game/Range/Materials/EngineCopies/M_Default_Project", nm, masked)
        mm = eal.load_asset(DIR + "/" + nm)
        k = set_switch_defaults(mm, True)
        MEL.recompile_material(mm)
        save(mm)
        L("BRS build: %s static switches on: %d" % (nm, k))

# glTF master copies: static switches cannot be set on a runtime MID -> one MIC per switch combination used in the project
GLTF_SW = ["bHasBaseColorTexture", "bHasMetallicRoughnessTexture", "bHasNormalTexture", "bHasOcclusionTexture", "bHasEmissiveTexture", "bHasSpecularTexture"]


def build_gltf_combos():
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    flt = unreal.ARFilter(class_paths=[unreal.TopLevelAssetPath("/Script/Engine", "MaterialInstanceConstant")], package_paths=["/Game"], recursive_paths=True)
    combos = set()
    for a in ar.get_assets(flt):
        p = str(a.package_name)
        if p.startswith(DIR):
            continue
        try:
            mi = unreal.load_asset(p)
            b = mi.get_base_material()
        except Exception:
            continue
        if not b or "M_Default" not in b.get_name():
            continue
        bits = ""
        for n in GLTF_SW:
            try:
                v = MEL.get_material_instance_static_switch_parameter_value(mi, n)
            except Exception:
                v = False
            bits += "1" if v else "0"
        combos.add(bits)
    n = 0
    for bits in sorted(combos):
        for par, pre in (("M_BRS_Wrap%s_Default" % WV, "MI_BRS_Wrap%sDef_" % WV), ("M_BRS_Wrap%s_Default_Masked" % WV, "MI_BRS_Wrap%sDefM_" % WV)):
            name = pre + bits
            path = DIR + "/" + name
            mic = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, DIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
            MEL.set_material_instance_parent(mic, eal.load_asset(DIR + "/" + par))
            for i, sw in enumerate(GLTF_SW):
                MEL.set_material_instance_static_switch_parameter_value(mic, sw, bits[i] == "1")
            MEL.update_material_instance(mic)
            save(mic)
            n += 1
    L("BRS build: glTF switch combos %s -> %d MICs" % (sorted(combos), n))


if want("gltf"):
    build_gltf_combos()

HLSL_WINDOW = r"""
float3 N = normalize(Nw);
float3 V = normalize(Vc);
float f = pow(1.0 - saturate(abs(dot(N, V))), 5.0);
Op = lerp(OpFacing, OpGrazing, f);
return lerp(Tint, EdgeTint, saturate(f * 1.5));
"""


def build_window_glass(name="M_BRS_WindowGlass"):
    """clear float glass: translucent, forward-shaded surface lighting (sharp sky / sun reflections), Fresnel opacity,
    faint green edge tint at grazing angles; no refraction (cheap)"""
    m = new_mat(name)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    for prop, val in (("screen_space_reflections", True), ("contact_shadows", False), ("used_with_instanced_static_meshes", True)):
        try:
            m.set_editor_property(prop, val)
        except Exception as ex:
            L("BRS build: glass property %s: %s" % (prop, ex))
    nw = E(m, unreal.MaterialExpressionVertexNormalWS, -1300, -200)
    vc = E(m, unreal.MaterialExpressionCameraVectorWS, -1300, -120)
    ins = [("Nw", (nw, "")), ("Vc", (vc, "")),
           ("Tint", (vec(m, "Tint", (0.02, 0.03, 0.026, 1), -1300, -40), "")),
           ("EdgeTint", (vec(m, "EdgeTint", (0.05, 0.11, 0.08, 1), -1300, 20), "")),
           ("OpFacing", (scalar(m, "OpacityFacing", 0.07, -1300, 80), "")),
           ("OpGrazing", (scalar(m, "OpacityGrazing", 0.6, -1300, 140), ""))]
    c = custom(m, HLSL_WINDOW, ins, CMOT.CMOT_FLOAT3, [("Op", CMOT.CMOT_FLOAT1)], -700, 0, "BRS_WindowGlass")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Op", MP.MP_OPACITY)
    conn(scalar(m, "Roughness", 0.03, -400, 200), "", MP.MP_ROUGHNESS)
    conn(scalar(m, "Specular", 0.6, -400, 260), "", MP.MP_SPECULAR)
    conn(scalar(m, "Metallic", 0.0, -400, 320), "", MP.MP_METALLIC)
    MEL.recompile_material(m)
    save(m)


if want("windowglass"):
    build_window_glass()

L("BRS build DONE (%d saved: %s)" % (len(SAVED), ", ".join(sorted(set(x.split("/")[-1] for x in SAVED)))))
