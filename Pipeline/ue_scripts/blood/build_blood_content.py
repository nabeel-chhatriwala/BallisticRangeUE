# W4 BLOOD content build (headless UnrealEditor-Cmd -run=pythonscript on the BLOOD shadow; Content is a junction into the
# real project, so this writes ONLY new assets under /Game/BRHuman/Blood and never saves anything else).
# Idempotent: re-running replaces our own assets.  BRB_ONLY=tex,mesh,mpc,drop,stain,pool,zone,dot,splat,plug,mf,skin limits it.
#   T_BRB_Stains / T_BRB_TissueD / T_BRB_TissueN      gen_blood_assets.py
#   SM_BRB_Drop / SM_BRB_PlugEntry / SM_BRB_PlugExit   gen_blood_assets.py (OBJ)
#   MPC_BRB            BloodTime (s, shader clock incl. br.blood.Age offset), Humidity, TempC
#   M_BRB_Drop         instanced translucent drop (custom data 0 opacity, 1 brightness)
#   M_BRB_Stain        deferred decal: stain atlas cell + HbO2 ageing + drying (DecalColor: cell(+16 soft), deposit t, thickness um, opacity)
#   M_BRB_Pool         deferred decal: irregular puddle, wet gloss, rim drying, serum fringe, soil soak (DecalColor: t0, dry, absorbed, serum)
#   M_BRB_Zone         deferred decal reading a world blood render target (ZoneRT: coverage, deposit time, thickness)
#   M_BRB_Dot          canvas material for the world RT dots (translucent: coverage, BloodTime, thickness from vertex colour)
#   M_BRB_Splat        canvas material for the character masks: capsule vs bind-pose position map, AlphaComposite (RGB add, A over)
#   M_BRB_WoundPlug    wound channel / everted exit tissue
#   MF_BRB_WoundLayers layered tissue + blood (skin: dermis -> fat -> muscle -> cavity by depth, POM inside the mask only, PDO;
#                      cloth: masked holes + soak), <= 12 texture samples
#   M_BRB_TestSkin     test skin for the template mannequin (calls the MF)
import os
import unreal

L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
CMOT = unreal.CustomMaterialOutputType
DIR = "/Game/BRHuman/Blood"
SRC = "C:/Users/confido_employee/ue_scripts/blood/"
ONLY = os.environ.get("BRB_ONLY", "")
SUF = os.environ.get("BRB_SUF", "V2")
if SUF == "NONE":
    SUF = ""   # W5: new assets beside the old ones (other agents' games lock the old files); switch = blood.json render.*
SAVED = []
STATS = []


def want(k):
    return not ONLY or k in ONLY.split(",")


def save(a):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(DIR), p
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)


if not eal.does_directory_exist(DIR):
    eal.make_directory(DIR)


def task(f, dest, name):
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", f)
    t.set_editor_property("destination_path", dest)
    t.set_editor_property("destination_name", name)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("automated", True)
    t.set_editor_property("save", False)
    return t


# ─── textures / meshes ───────────────────────────────────────────────────────────────────────────────────────────────
if want("tex"):
    names = ["T_BRB_StainsV2"]   # W5: the other textures are unchanged (and locked by running games)
    AT.import_asset_tasks([task(SRC + "tex/" + n + ".png", DIR, n) for n in names])
    for n in names:
        t = eal.load_asset(DIR + "/" + n)
        if not t:
            L("BRB build: texture %s missing" % n)
            continue
        if n == "T_BRB_TissueD":
            t.set_editor_property("srgb", True)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        else:
            t.set_editor_property("srgb", False)
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        save(t)

if want("mesh"):
    names = ["SM_BRB_Drop", "SM_BRB_PlugEntry", "SM_BRB_PlugExit"]
    AT.import_asset_tasks([task(SRC + "meshes/" + n + ".obj", DIR, n) for n in names])
    for n in names:
        sm = eal.load_asset(DIR + "/" + n)
        if not sm or not isinstance(sm, unreal.StaticMesh):
            L("BRB build: mesh %s missing (found %s)" % (n, [a for a in eal.list_assets(DIR, recursive=False) if n.lower() in a.lower()]))
            continue
        try:
            ns = sm.get_editor_property("nanite_settings")
            ns.set_editor_property("enabled", False)
            sm.set_editor_property("nanite_settings", ns)
        except Exception as ex:
            L("BRB build: nanite %s: %s" % (n, ex))
        b = sm.get_bounding_box()
        L("BRB build: mesh %s bounds %s .. %s" % (n, b.min, b.max))
        save(sm)


# ─── graph helpers ───────────────────────────────────────────────────────────────────────────────────────────────────
def new_mat(name):
    p = DIR + "/" + name
    if eal.does_asset_exist(p):
        eal.delete_asset(p)
    return AT.create_asset(name, DIR, unreal.Material, unreal.MaterialFactoryNew())


def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def EF(f, cls, x, y):
    return MEL.create_material_expression_in_function(f, cls, x, y)


def scalar(m, name, v, x, y, f=None):
    e = (EF(f, unreal.MaterialExpressionScalarParameter, x, y) if f else E(m, unreal.MaterialExpressionScalarParameter, x, y))
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", v)
    return e


def vec(m, name, v, x, y):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", unreal.LinearColor(*v))
    return e


def vec4(m, name, v, x, y):
    """vector parameter as float4 (the default output of a vector parameter is RGB only: .w would not compile)"""
    p = vec(m, name, v, x, y)
    a = E(m, unreal.MaterialExpressionAppendVector, x + 220, y)
    MEL.connect_material_expressions(p, "", a, "A")
    MEL.connect_material_expressions(p, "A", a, "B")
    return a


def texobj(m, name, path, x, y, linear=False):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    t = eal.load_asset(path) if path else None
    if t:
        e.set_editor_property("texture", t)
    if linear:
        setp(e, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    return e


def mpc_param(m, name, x, y, f=None):
    e = EF(f, unreal.MaterialExpressionCollectionParameter, x, y) if f else E(m, unreal.MaterialExpressionCollectionParameter, x, y)
    c = eal.load_asset(DIR + "/MPC_BRB")
    if c:
        e.set_editor_property("collection", c)
    e.set_editor_property("parameter_name", name)
    return e


def custom(m, code, inputs, out_type, extra_outs, x, y, desc="BRB", f=None):
    c = EF(f, unreal.MaterialExpressionCustom, x, y) if f else E(m, unreal.MaterialExpressionCustom, x, y)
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
        if not MEL.connect_material_expressions(src[0], src[1], c, n):
            L("BRB build: connect %s -> %s.%s FAILED" % (src[0].get_name(), desc, n))
    return c


def conn(a, aout, prop):
    if not MEL.connect_material_property(a, aout, prop):
        L("BRB build: property %s from %s.%s FAILED" % (prop, a.get_name(), aout))


def finish(m, name):
    MEL.recompile_material(m)
    try:
        st = MEL.get_statistics(m)
        s = "%s: ps %d instr, vs %d, samplers %d, pixel tex samples %d, vertex tex samples %d" % (
            name, st.num_pixel_shader_instructions, st.num_vertex_shader_instructions, st.num_samplers, st.num_pixel_texture_samples, st.num_vertex_texture_samples)
        STATS.append(s)
        L("BRB stats " + s)
    except Exception as ex:
        L("BRB stats %s failed: %s" % (name, ex))
    save(m)


def setp(o, k, v):
    try:
        o.set_editor_property(k, v)
    except Exception as ex:
        L("BRB build: %s.%s: %s" % (o.get_name(), k, ex))


def abs_world_pos(m, x, y):
    e = E(m, unreal.MaterialExpressionWorldPosition, x, y)
    return e


# shared HLSL: Bremmer biphasic HbO2 (rates log-linear in T between -20 and 37 C) -> albedo (by eye: no RGB chart exists)
HLSL_AGE = r"""
float tT = saturate((TempC + 20.0) / 57.0);
float kf = exp(lerp(log(6.3), log(37.5), tT)) / 86400.0;
float ks = exp(lerp(log(0.02), log(0.36), tT)) / 86400.0;
float P = lerp(0.22, 0.39, tT);
float hb = P * exp(-kf * age) + (1.0 - P) * exp(-ks * age);
// W5 BLOODFX: blood is a absorber, not a pigment. Beer-Lambert per channel (tau = film thickness / 30 um):
// oxy-Hb transmits red and absorbs green / blue strongly (Prahl haemoglobin spectra; whole blood ~150 g/L Hb); methaemoglobin
// (the HbO2 ageing product) also absorbs red, i.e. brown. A film is thin = scarlet and translucent, thick = near-black.
float3 kAbs = lerp(float3(0.95, 1.9, 2.1), float3(0.30, 2.5, 3.0), hb);
float3 bloodCol = exp(-2.0 * kAbs * 2.6) + float3(0.0035, 0.0010, 0.0008);   // an opaque-ish film (tau 2.6): dark red
"""

# ─── MPC ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
if want("mpc"):
    p = DIR + "/MPC_BRB"
    c = eal.load_asset(p) if eal.does_asset_exist(p) else AT.create_asset("MPC_BRB", DIR, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    sp = []
    for n, v in (("BloodTime", 0.0), ("Humidity", 0.5), ("TempC", 22.0)):
        s = unreal.CollectionScalarParameter()
        s.set_editor_property("parameter_name", n)
        s.set_editor_property("default_value", v)
        sp.append(s)
    c.set_editor_property("scalar_parameters", sp)
    save(c)

# ─── drop ────────────────────────────────────────────────────────────────────────────────────────────────────────────
if want("drop"):
    m = new_mat("M_BRB_Drop" + SUF)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    setp(m, "translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    setp(m, "used_with_instanced_static_meshes", True)
    c0 = E(m, unreal.MaterialExpressionPerInstanceCustomData, -900, 0)
    c0.set_editor_property("data_index", 0)
    c1 = E(m, unreal.MaterialExpressionPerInstanceCustomData, -900, 100)
    c1.set_editor_property("data_index", 1)
    nw = E(m, unreal.MaterialExpressionVertexNormalWS, -900, 200)
    cv = E(m, unreal.MaterialExpressionCameraVectorWS, -900, 300)
    code = r"""
float f = saturate(abs(dot(normalize(Nw), normalize(Cv))));
Op = saturate(Alpha * lerp(1.35, 0.8, f));
float tis = Bright > 2.5 ? 1.0 : 0.0;     // W5: tissue fleck marker (Bright = 4): opaque pink-grey chunk
Op = lerp(Op, 1.0, tis * 0.9);
Em = Col * 0.06 * Bright * (1.0 - tis);
return lerp(Col * Bright, float3(0.40, 0.17, 0.14), tis);
"""
    c = custom(m, code, [("Alpha", (c0, "")), ("Bright", (c1, "")), ("Nw", (nw, "")), ("Cv", (cv, "")),
                         ("Col", (vec(m, "DropColor", (0.32, 0.012, 0.01, 1), -900, 400), ""))],
               CMOT.CMOT_FLOAT3, [("Op", CMOT.CMOT_FLOAT1), ("Em", CMOT.CMOT_FLOAT3)], -500, 0, "BRB_Drop")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Op", MP.MP_OPACITY)
    conn(c, "Em", MP.MP_EMISSIVE_COLOR)
    conn(scalar(m, "Roughness", 0.06, -300, 300), "", MP.MP_ROUGHNESS)
    conn(scalar(m, "Specular", 0.6, -300, 360), "", MP.MP_SPECULAR)
    finish(m, "M_BRB_Drop" + SUF)

# ─── stain decal ─────────────────────────────────────────────────────────────────────────────────────────────────────
HLSL_STAIN = r"""
float4 dc = DC;
float code = floor(dc.r + 0.5);
// W11 BLOOD (V4): size LOD. BLOOD draws fine stains larger than they are so they stay visible at range (walls: >= 1.8 mm) and
// writes physical / drawn into the fraction of R (0.4 (1 - ratio)). Close up, where the stain covers enough pixels, it shrinks
// back toward its true size inside the decal box (no uniform "sticker dots" at inspection range); far away it keeps >= ~2.5 px.
float frc = max(dc.r - code, 0.0);
float physK = saturate(1.0 - frc / 0.4);
float2 uvd = max(abs(ddx(UV)), abs(ddy(UV)));
float pxAcross = 1.0 / max(max(uvd.x, uvd.y), 1e-6);
float kk = clamp(2.5 / max(pxAcross * 0.62, 1e-3), physK, 1.0);
float2 uvk = (UV - 0.5) / kk + 0.5;
float inK = (all(uvk >= 0.0) && all(uvk <= 1.0)) ? 1.0 : 0.0;
float tis = code >= 31.5 ? 1.0 : 0.0;        // W5: >= 32 = tissue fleck (rifle exit): pale pink-grey, matte-wet
code -= 32.0 * tis;
float cellf = fmod(code, 16.0);
float soft = code >= 15.5 ? 1.0 : 0.0;
float2 cell = float2(fmod(cellf, 4.0), floor(cellf / 4.0)) * 0.25;
float2 uv = clamp(uvk, 0.004, 0.996);
float4 s = Tex.Sample(TexSampler, cell + uv * 0.25) * inK;
float age = max(0.0, Now - dc.g);
""" + HLSL_AGE + r"""
// W5 BLOODFX. thickness (um) -> optical depth; the atlas G channel is the film profile (dome + coffee-ring rim), A the fine detail
// (spines / satellites / fibres are thin). Thin edges are translucent (alpha ~ 1 - exp(-1.6 tau)) and scarlet, the body of a drop
// is dark red, a thick stain near black; drying (Laan: constant evaporation flux ~0.17 mm/h, 21 % solids) goes brown-black from
// the rim inward and kills the gloss.
float thick = max(dc.b, 1.0) * (0.35 + 1.15 * s.g);
float tau = thick / 30.0;
float tdry = max(60.0, 0.79 * thick * 1e-6 / (0.17e-3 / 3600.0));
float dryRim = saturate(age / (tdry * 0.45));
float dry = saturate(age / tdry);
float d = saturate(max(dry, dryRim * s.b));
float3 T = exp(-kAbs * tau);
float3 c = T * T * 0.85 + float3(0.0035, 0.0010, 0.0008);
// dried blood: opaque brown-black, a lighter flaky rim where it dried first
float3 dryCol = float3(0.050, 0.013, 0.007) * (0.7 + 0.6 * s.a) + float3(0.03, 0.012, 0.006) * s.b;
c = lerp(c, dryCol, d * 0.85);
// absorbent (soil / fabric / paper): the blood is in the fibres: darker, desaturated brown-maroon, matte, fibrous breakup
float3 fibre = (T * T * float3(0.55, 0.9, 0.9) + float3(0.004, 0.002, 0.0015)) * (0.55 + 0.6 * s.a);
c = lerp(c, fibre, soft);
// tissue: skin / fat / muscle fragment, pink-grey with a thin blood film, never dries to black
float3 tc = lerp(float3(0.30, 0.14, 0.12), float3(0.46, 0.27, 0.22), s.a) * (0.8 + 0.4 * s.g);
c = lerp(c, tc, tis);
Rough = lerp(lerp(lerp(0.055, 0.5, d), 0.82, soft), 0.32, tis);
Spec = lerp(0.55, 0.3, max(d, soft));
float film = 1.0 - exp(-tau * 1.6);
Alpha = saturate(s.r * dc.a * Opacity * lerp(lerp(film, 0.35 + 0.65 * film, soft), 0.95, tis));
return c;
"""

if want("stain"):
    m = new_mat("M_BRB_Stain" + SUF)
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    dc = E(m, unreal.MaterialExpressionDecalColor, -1200, 0)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1200, -100)
    ins = [("DC", (dc, "RGBA")), ("UV", (uv, "")), ("Now", (mpc_param(m, "BloodTime", -1200, 100), "")), ("TempC", (mpc_param(m, "TempC", -1200, 200), "")),
           ("Tex", (texobj(m, "StainAtlas", DIR + "/T_BRB_StainsV2", -1200, 300), "")), ("Opacity", (scalar(m, "Opacity", 1.0, -1200, 420), ""))]
    c = custom(m, HLSL_STAIN, ins, CMOT.CMOT_FLOAT3, [("Rough", CMOT.CMOT_FLOAT1), ("Spec", CMOT.CMOT_FLOAT1), ("Alpha", CMOT.CMOT_FLOAT1)], -600, 0, "BRB_Stain")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Rough", MP.MP_ROUGHNESS)
    conn(c, "Spec", MP.MP_SPECULAR)
    conn(c, "Alpha", MP.MP_OPACITY)
    finish(m, "M_BRB_Stain" + SUF)

# ─── pool decal ──────────────────────────────────────────────────────────────────────────────────────────────────────
HLSL_POOL = r"""
struct FBRB
{
    float h2(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
    float2 h22(float2 p) { return float2(h2(p), h2(p + 17.31)); }
    float vn(float2 x) { float2 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(h2(i), h2(i + float2(1, 0)), f.x), lerp(h2(i + float2(0, 1)), h2(i + float2(1, 1)), f.x), f.y); }
    float fbm(float2 p) { return vn(p) * 0.55 + vn(p * 2.3 + 7.1) * 0.3 + vn(p * 5.1 + 3.3) * 0.15; }
    // F2 - F1 of a jittered grid: thin ridges = desiccation cracks
    float crack(float2 p) { float2 i = floor(p), f = frac(p); float d1 = 9, d2 = 9;
        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { float2 g = float2(x, y); float2 o = h22(i + g); float dd = length(g + o - f);
            if (dd < d1) { d2 = d1; d1 = dd; } else if (dd < d2) d2 = dd; }
        return d2 - d1; }
};
FBRB F;
float4 dc = DC;
float2 q = UV * 2.0 - 1.0;
// W5 BLOODFX: irregular outline. Low-frequency domain warp + angular lobes + fine fbm (Laan pools spread with a lobed, slightly
// fingered front); all from WORLD position, so the shape is stable while the pool grows and different for every pool.
float2 wq = Wp.xy / 23.0;
float2 warp = float2(F.fbm(wq + 3.1), F.fbm(wq + 9.7)) - 0.5;
float2 qq = q + warp * 0.55;
float r = length(qq);
float ang = atan2(qq.y, qq.x);
float n = F.fbm(Wp.xy / 6.5);
float lobes = 0.13 * sin(ang * 2.0 + F.fbm(wq * 0.7) * 6.0) + 0.09 * sin(ang * 3.0 + n * 4.0) + 0.05 * sin(ang * 7.0 + n * 9.0);
float edge = 0.68 * (1.0 + lobes + 0.14 * (n - 0.5) * 2.0);
float cov = 1.0 - smoothstep(edge - 0.012, edge + 0.014, r);
// small satellites thrown off the pool edge (spurts / drips landing around it)
float2 sg = Wp.xy / 5.5;
float2 sc = floor(sg);
float2 so = F.h22(sc);
float sd = length(frac(sg) - (0.2 + 0.6 * so));
float sr = 0.07 + 0.17 * F.h2(sc + 5.3);
float satMask = (F.h2(sc + 11.7) > 0.72 ? 1.0 : 0.0) * smoothstep(edge + 0.02, edge + 0.07, r) * (1.0 - smoothstep(0.78, 0.96, r));
cov = max(cov, satMask * (1.0 - smoothstep(sr * 0.8, sr, sd)));
float age = max(0.0, Now - dc.r);
""" + HLSL_AGE + r"""
float dry = saturate(dc.g);
float absb = saturate(dc.b);
// film profile: capillary puddle with a thin meniscus at the contact line (height ~ sqrt of distance from the edge), a thick
// optically opaque centre -> near-black red body, scarlet translucent rim
float dep = saturate((edge - r) / max(edge, 0.05));
float tau = 0.5 + 16.0 * pow(dep, 0.5) * (0.8 + 0.4 * n);
float3 T = exp(-kAbs * tau);
float3 c = T * T * 0.85 + float3(0.0020, 0.0006, 0.0005);
float rim = 1.0 - smoothstep(0.0, 0.2, dep);
// drying: the rim blackens first, then crazes (cracks) as it shrinks; dried blood is opaque, dull brown-black
float dryAmt = saturate(dry * 1.5 - 0.25 * (1.0 - rim)) ;
float ck = F.crack(Wp.xy / 3.2 + n * 2.0);
float cracks = (1.0 - smoothstep(0.0, 0.06, ck)) * saturate(dry * 2.0 - 0.6);
float3 dryCol = float3(0.040, 0.0095, 0.006) * (0.7 + 0.6 * n) * (1.0 + 0.5 * rim) * (1.0 - 0.6 * cracks);
c = lerp(c, dryCol, saturate(dryAmt));
// soaked into soil / grass: a dark matte maroon stain, no pool: speckled by the substrate, no glossy meniscus
float soilBreak = 0.55 + 0.45 * F.fbm(Wp.xy / 1.7);
float3 soakCol = float3(0.060, 0.0085, 0.0060) * (0.6 + 0.9 * soilBreak);   // dark maroon with a red cast (wet blood-soaked earth / grass)
c = lerp(c, soakCol, absb * 0.85);
// serum fringe (clot retraction, pools > 10 mL)
float serum = dc.a * (smoothstep(edge - 0.005, edge + 0.02, r) - smoothstep(edge + 0.02, edge + 0.07, r));
c = lerp(c, float3(0.50, 0.36, 0.13) * 0.5, serum * 0.5);
Rough = lerp(lerp(0.025, 0.08, rim), 0.7, max(saturate(dryAmt * 1.3), absb));
Rough = lerp(Rough, 0.9, cracks * 0.6);
Spec = lerp(0.6, 0.35, absb);
float film = 1.0 - exp(-tau * 1.3);
float soakA = (0.70 + 0.30 * soilBreak) * smoothstep(0.0, 0.22, dep + 0.10);   // W5: a soaked area must read (grass blades hide a faint decal)
Alpha = saturate(max(cov * lerp(film, soakA, absb), serum * 0.35)) * Opacity;
return c;
"""

if want("pool"):
    m = new_mat("M_BRB_Pool" + SUF)
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    dc = E(m, unreal.MaterialExpressionDecalColor, -1200, 0)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1200, -100)
    wp = abs_world_pos(m, -1200, 300)
    ins = [("DC", (dc, "RGBA")), ("UV", (uv, "")), ("Wp", (wp, "")), ("Now", (mpc_param(m, "BloodTime", -1200, 100), "")),
           ("TempC", (mpc_param(m, "TempC", -1200, 200), "")), ("Opacity", (scalar(m, "Opacity", 1.0, -1200, 420), ""))]
    c = custom(m, HLSL_POOL, ins, CMOT.CMOT_FLOAT3, [("Rough", CMOT.CMOT_FLOAT1), ("Spec", CMOT.CMOT_FLOAT1), ("Alpha", CMOT.CMOT_FLOAT1)], -600, 0, "BRB_Pool")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Rough", MP.MP_ROUGHNESS)
    conn(c, "Spec", MP.MP_SPECULAR)
    conn(c, "Alpha", MP.MP_OPACITY)
    finish(m, "M_BRB_Pool" + SUF)

# ─── world blood RT zone decal ───────────────────────────────────────────────────────────────────────────────────────
HLSL_ZONE = r"""
struct FBRB
{
    float h2(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
    float2 h22(float2 p) { return float2(h2(p), h2(p + 17.31)); }
};
FBRB F;
float2 uv = (Wp.xy - ZoneMin.xy) / max(ZoneMin.z, 1.0);
if (any(uv < 0.0) || any(uv > 1.0)) { Alpha = 0; Rough = 1; Spec = 0.5; return 0; }
float4 s = Tex.SampleLevel(TexSampler, uv, 0);
float3 dp = cross(ddx(Wp), ddy(Wp));
float up = abs(normalize(dp + float3(0, 0, 1e-9)).z);
float age = max(0.0, Now - s.g);
""" + HLSL_AGE + r"""
// W5 BLOODFX: the world RT stores sub-texel coverage of micro stains (a 4 m zone at 1024 px = 4 mm texels, drops are 0.1-1 mm).
// Resolve it as discrete speckle: ~2.5 mm cells, each lit with probability = coverage, a 0.4-1 mm round dot at a random place
// in the cell; a (nearly) fully covered texel is solid. Reads as spatter close up, and as the right average haze at range.
float cov = saturate(s.r);
float2 g = Wp.xy / 0.25;
float2 ci = floor(g);
float2 o = F.h22(ci);
float dd = length(frac(g) - (0.2 + 0.6 * o));
float rr = 0.28 + 0.34 * F.h2(ci + 3.7);   // 0.7-1.5 mm radius dots (area-preserving: probability = coverage / mean dot area)
float on = F.h2(ci + 91.3) < saturate(cov * 1.55) ? 1.0 : 0.0;
float dots = on * (1.0 - smoothstep(rr * 0.65, rr, dd));
float solid = smoothstep(0.55, 0.95, cov);
float thick = max(s.b * 300.0, 5.0);
float tau = thick / 30.0 * (0.8 + 0.5 * F.h2(ci + 7.7));
float tdry = max(60.0, 0.79 * thick * 1e-6 / (0.17e-3 / 3600.0));
float dry = saturate(age / tdry);
float3 T = exp(-kAbs * tau);
float3 c = lerp(T * T * 0.85 + float3(0.0035, 0.0010, 0.0008), float3(0.05, 0.012, 0.007), dry * 0.85);
Rough = lerp(0.07, 0.6, dry);
Spec = 0.5;
Alpha = saturate(max(dots, solid)) * smoothstep(0.35, 0.6, up) * Opacity;
return c;
"""

if want("zone"):
    m = new_mat("M_BRB_Zone" + SUF)
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    wp = abs_world_pos(m, -1200, 0)
    ins = [("Wp", (wp, "")), ("ZoneMin", (vec(m, "ZoneMin", (0, 0, 400, 0), -1200, 100), "")), ("Tex", (texobj(m, "ZoneRT", DIR + "/T_BRB_LinearBlack", -1200, 200, True), "")),
           ("Now", (mpc_param(m, "BloodTime", -1200, 300), "")), ("TempC", (mpc_param(m, "TempC", -1200, 380), "")), ("Opacity", (scalar(m, "Opacity", 1.0, -1200, 460), ""))]
    c = custom(m, HLSL_ZONE, ins, CMOT.CMOT_FLOAT3, [("Rough", CMOT.CMOT_FLOAT1), ("Spec", CMOT.CMOT_FLOAT1), ("Alpha", CMOT.CMOT_FLOAT1)], -600, 0, "BRB_Zone")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Rough", MP.MP_ROUGHNESS)
    conn(c, "Spec", MP.MP_SPECULAR)
    conn(c, "Alpha", MP.MP_OPACITY)
    finish(m, "M_BRB_Zone" + SUF)

# ─── world RT dot (canvas) ───────────────────────────────────────────────────────────────────────────────────────────
if want("dot"):
    m = new_mat("M_BRB_Dot")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    for prop in ("use_translucency_vertex_fog", "compute_fog_per_pixel", "apply_cloud_fogging"):
        setp(m, prop, False)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    vc = E(m, unreal.MaterialExpressionVertexColor, -900, 100)
    code = r"""
float r = length(UV * 2.0 - 1.0);
Op = (1.0 - smoothstep(0.75, 1.0, r)) * VA;
return float3(1.0, Now, VC.r);
"""
    c = custom(m, code, [("UV", (uv, "")), ("VC", (vc, "")), ("VA", (vc, "A")), ("Now", (mpc_param(m, "BloodTime", -900, 200), ""))], CMOT.CMOT_FLOAT3, [("Op", CMOT.CMOT_FLOAT1)], -500, 0, "BRB_Dot")
    conn(c, "", MP.MP_EMISSIVE_COLOR)
    conn(c, "Op", MP.MP_OPACITY)
    finish(m, "M_BRB_Dot")

# ─── character mask splat (canvas) ───────────────────────────────────────────────────────────────────────────────────
HLSL_SPLAT = r"""
struct FBRB
{
    float h3(float3 p) { p = frac(p * 0.3183099 + 0.1); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
    float vn(float3 x) { float3 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(lerp(h3(i), h3(i + float3(1,0,0)), f.x), lerp(h3(i + float3(0,1,0)), h3(i + float3(1,1,0)), f.x), f.y),
                    lerp(lerp(h3(i + float3(0,0,1)), h3(i + float3(1,0,1)), f.x), lerp(h3(i + float3(0,1,1)), h3(i + float3(1,1,1)), f.x), f.y), f.z); }
};
FBRB F;
float res = PosMin.w;
int2 px = int2(clamp(floor(UV * res), 0, res - 1));
float4 pm = PosMap.Load(int3(px, 0));
Op = 0;
if (Shape.x > 8.5) return float3(pm.a, frac(pm.x * 7.0), 0.5);   // debug: posmap binding (br.blood.CanvasTest)
if (pm.a < 0.25) return 0;
float3 p = PosMin.xyz + pm.xyz * PosSize.xyz;
float3 a = CapA.xyz, b = CapB.xyz;
float3 ab = b - a;
float t = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-6));
float3 c = a + ab * t;
float d = length(p - c);
float r = max(CapA.w, 0.01);
float ring = max(CapB.w, r);
int type = (int)(Shape.x + 0.5);
float seed = Shape.y;
float rag = Shape.z;
float cloth = Shape.w;
float n1 = F.vn(p * 2.3 + seed);
float n2 = F.vn(p * 7.1 + seed * 1.7);
float4 o = 0;
if (type == 0)
{
    // entry: tract cone (depth 1 at the centre), abrasion collar r..abrK r, bruise to ring (Chan.a carries abrK)
    float dn = d + (n2 - 0.5) * rag * r;
    float depth = cloth > 0.5 ? (1.0 - smoothstep(r * 0.9, r * 1.05, dn)) : pow(saturate(1.0 - dn / r), 0.6);
    float abrK = max(Chan.a, 1.0);
    float abr = (1.0 - smoothstep(r * abrK * 0.85, r * abrK, d + (n1 - 0.5) * 0.25 * r)) * (1.0 - depth * 0.6);
    float bruise = (1.0 - smoothstep(r, ring, d)) * 0.35 * (0.7 + 0.6 * n1);
    float blood = (1.0 - smoothstep(r * 0.6, r * 2.2, d + n1 * r * 0.5)) * 0.9;
    o = float4(depth * Chan.r, saturate(abr + bruise) * Chan.g, blood * Chan.b, 0);
}
else if (type == 1)
{
    // exit: larger, ragged / stellate tears, everted margin, little abrasion
    float3 axis = normalize(ab + 1e-6);
    float3 rr = (p - c) - axis * dot(p - c, axis);
    float3 u = normalize(cross(axis, abs(axis.z) < 0.9 ? float3(0, 0, 1) : float3(1, 0, 0)));
    float ang = atan2(dot(rr, cross(axis, u)), dot(rr, u));
    float lobes = 3.0 + floor(n1 * 5.0);
    float star = pow(abs(sin(ang * lobes + seed)), 4.0) * (0.5 + 0.9 * n2) + 0.45 * pow(abs(sin(ang * (lobes * 2.3) + seed * 1.7)), 8.0);   // W5: ragged radial tears + short tendrils
    float re = r * (1.0 + rag * (star * 2.2 + (n2 - 0.5)));
    float depth = cloth > 0.5 ? (1.0 - smoothstep(re * 0.85, re, d)) : pow(saturate(1.0 - d / re), 0.5);
    float bruise = (1.0 - smoothstep(re, ring, d)) * 0.3;
    float blood = (1.0 - smoothstep(re * 0.7, re * 2.5, d + n1 * r)) * 1.0;
    o = float4(depth * Chan.r, saturate(bruise + depth * 0.2) * Chan.g, blood * Chan.b, 0);
}
else if (type == 2)
{
    // soft film (blood on skin / rivulet)
    float k = 1.0 - smoothstep(r * 0.55, r, d + (n1 - 0.5) * 0.3 * r);
    o = Chan * k;
    o.a = 0;
}
else if (type == 3)
{
    // soak (cloth wicking): soft fibrous front
    float k = 1.0 - smoothstep(r * 0.65, r * 1.05, d + (n1 - 0.5) * 0.35 * r + (n2 - 0.5) * 0.12 * r);
    o = Chan * k;
    o.a = 0;
}
else if (type == 4)
{
    // powder stippling / burn: dark specks densest near the entry
    float cellv = F.h3(floor(p * 9.0) + seed);
    float k = (1.0 - smoothstep(0.0, r, d)) ;
    float speck = step(1.0 - 0.18 * k, cellv);
    float soot = (1.0 - smoothstep(0.0, r * 0.35, d)) * 0.5;
    o = float4(0, 0, 0, saturate(speck + soot) * Chan.a);
}
else
{
    // spatter dot landing on the body
    float k = 1.0 - smoothstep(r * 0.7, r, d);
    o = Chan * k;
    o.a = 0;
}
Op = saturate(o.a);
return o.rgb;
"""

if want("splat"):
    m = new_mat("M_BRB_Splat" + SUF)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ALPHA_COMPOSITE)
    for prop in ("use_translucency_vertex_fog", "compute_fog_per_pixel", "apply_cloud_fogging"):
        setp(m, prop, False)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1200, 0)
    # the position map is a 16-bit UNORM linear texture: "linear color" sampler with a linear default texture
    ins = [("UV", (uv, "")), ("PosMap", (texobj(m, "PosMap", DIR + "/T_BRB_LinearBlack", -1200, 100, True), "")),
           ("PosMin", (vec4(m, "PosMin", (0, 0, 0, 1024), -1200, 200), "")), ("PosSize", (vec4(m, "PosSize", (1, 1, 1, 0), -1200, 260), "")),
           ("CapA", (vec4(m, "CapA", (0, 0, 0, 1), -1200, 320), "")), ("CapB", (vec4(m, "CapB", (0, 0, 0, 2), -1200, 380), "")),
           ("Chan", (vec4(m, "Chan", (1, 1, 1, 0), -1200, 440), "")), ("Shape", (vec4(m, "Shape", (0, 0, 0, 0), -1200, 500), ""))]
    c = custom(m, HLSL_SPLAT, ins, CMOT.CMOT_FLOAT3, [("Op", CMOT.CMOT_FLOAT1)], -600, 0, "BRB_Splat")
    conn(c, "", MP.MP_EMISSIVE_COLOR)
    conn(c, "Op", MP.MP_OPACITY)
    finish(m, "M_BRB_Splat" + SUF)

# ─── wound plug ──────────────────────────────────────────────────────────────────────────────────────────────────────
if want("plug"):
    m = new_mat("M_BRB_WoundPlug" + SUF)
    m.set_editor_property("two_sided", True)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1200, 0)
    wp = abs_world_pos(m, -1200, 100)
    code = r"""
float depth = saturate(UV.y);
// W5 BLOODFX: a bullet entry is a DARK hole: the channel is shadowed and filled with clotting blood (near-black red, tau >> 1);
// only the first few mm of the rim are a thin wet film (dark crimson, a bruised-skin tint), never a bright red disc.
float3 rim = float3(0.115, 0.016, 0.013), deep = float3(0.010, 0.0012, 0.0010);
float f = frac(sin(dot(floor(Wp.xyz * 3.0), float3(12.9898, 78.233, 37.719))) * 43758.5453);
float3 c = lerp(rim, deep, pow(depth, 0.45)) * (0.75 + 0.5 * f);
Rough = lerp(0.18, 0.08, depth);
return c;
"""
    c = custom(m, code, [("UV", (uv, "")), ("Wp", (wp, ""))], CMOT.CMOT_FLOAT3, [("Rough", CMOT.CMOT_FLOAT1)], -600, 0, "BRB_Plug")
    conn(c, "", MP.MP_BASE_COLOR)
    conn(c, "Rough", MP.MP_ROUGHNESS)
    conn(scalar(m, "Specular", 0.55, -400, 300), "", MP.MP_SPECULAR)
    finish(m, "M_BRB_WoundPlug" + SUF)

# ─── layered wound / blood material functions (HUMANASSET takeover protocol, board 19:51) ─────────────────────────────
# MF_BRB_SkinLayers(BaseColor V3, Normal V3, Roughness S, Specular S, WoundMask V4, BloodMask V4, Wetness S, UV0 V2
#                   [+ optional WoundMaskTex T2D (parallax), BloodT0 S, PomDepth S, PdoCm S])
#   -> BaseColor, Normal, Roughness, Specular, SssOpacity, PixelDepthOffset
# MF_BRB_ClothLayers(same 8 inputs [+ BloodT0]) -> BaseColor, Normal, Roughness, Specular, OpacityMask
# WoundMask: R wound depth, G bruise / abrasion, B fresh blood, A burn / stipple. BloodMask: R film / soak, G spatter, B clotted.
# Texture samples: skin MF 6 sites (mask re-sample for parallax x2 + tissue albedo x2 + tissue normal x2) + the master's own
# WoundMask / BloodMask / base textures (<= 4) -> <= 12 (Dead Island 2 ceiling, report).
HLSL_SKIN = r"""
float4 w = W;
float4 bm = BM;
float2 uv = UV;
float age = max(0.0, Now - BloodT0);
""" + HLSL_AGE + r"""
float3 col = BaseColor;
float3 nrm = Normal;
float rough = Roughness;
float spec = Specular;
float depth = w.r;
float2 puv = uv;
if (depth > 0.01 && PomDepth > 0)
{
    // parallax only inside the mask: height = 1 - depth along the tangent-space view ray
    float3 V = normalize(CamT);
    float2 dir = -V.xy / max(V.z, 0.3) * PomDepth;
    float t = 0, hPrev = 1.0 - depth, prevT = 0;
    [loop] for (int i = 1; i <= 10; i++)
    {
        t = i / 10.0;
        float h = 1.0 - WTex.SampleLevel(WTexSampler, uv + dir * t, 0).r;
        if (1.0 - t <= h) { float a0 = (1.0 - prevT) - hPrev, b0 = (1.0 - t) - h; t = lerp(prevT, t, saturate(a0 / max(a0 - b0, 1e-4))); break; }
        prevT = t; hPrev = h;
    }
    puv = uv + dir * t;
    depth = max(depth, WTex.SampleLevel(WTexSampler, puv, 0).r * 0.98);
}
// tissue by depth: dermis (0.03-0.15) -> yellow lobular fat (-0.4) -> striated muscle (-0.75) -> clotted cavity / bone glints
float l = depth;
float li = l < 0.15 ? 0.0 : (l < 0.4 ? 1.0 : (l < 0.75 ? 2.0 : 3.0));
float l0 = li == 0.0 ? 0.03 : (li == 1.0 ? 0.15 : (li == 2.0 ? 0.4 : 0.75));
float l1 = li == 0.0 ? 0.15 : (li == 1.0 ? 0.4 : (li == 2.0 ? 0.75 : 1.0));
float bl = smoothstep(0.7, 1.0, saturate((l - l0) / max(l1 - l0, 1e-3)));
float liB = min(li + 1.0, 3.0);
float2 tuv = frac(puv * TissueTile) * 0.5;
float2 cA = float2(fmod(li, 2.0), floor(li / 2.0)) * 0.5, cB = float2(fmod(liB, 2.0), floor(liB / 2.0)) * 0.5;
float3 dA = TD.Sample(TDSampler, cA + tuv).rgb;
float3 dB = TD.Sample(TDSampler, cB + tuv).rgb;
float4 nA = TN.Sample(TNSampler, cA + tuv);
float4 nB = TN.Sample(TNSampler, cB + tuv);
float3 td = lerp(dA, dB, bl) * float3(0.8, 0.72, 0.72);
float4 tn = lerp(nA, nB, bl);
float3 tnrm = normalize(float3((tn.xy * 2.0 - 1.0) * 1.2, 1.0));
float wound = smoothstep(0.02, 0.08, depth);
td = lerp(td, td * bloodCol * 3.0, 0.35) * lerp(1.0, tn.a, 0.5);   // wet tissue glazed with fresh blood
col = lerp(col, td, wound);
nrm = normalize(lerp(nrm, tnrm, wound));
rough = lerp(rough, 0.22, wound);
spec = lerp(spec, 0.45, wound);
float sss = 1.0 - wound;
Pdo = depth * PdoCm * wound;
// abrasion collar / bruise (G); powder stippling / soot (A)
float abr = saturate(w.g) * (1.0 - wound);
col = lerp(col, col * float3(0.62, 0.30, 0.27), saturate(abr * 1.3));
rough = lerp(rough, 0.6, abr * 0.5);
col = lerp(col, float3(0.04, 0.035, 0.03), saturate(1.0 - w.a));   // stipple stored as transmittance (RT cleared to A = 1)
// blood on skin is a wet film on top, never a soak (TLOU2): B fresh at the wound + mask R film / rivulets + G spatter
float film = saturate(w.b * 0.9 + bm.r * 1.4 + bm.g + bm.b * 0.6);
// W5 BLOODFX: a film on skin is translucent: thin = the skin shows through, tinted scarlet (col * T); a run / a pool in a
// wound is thick = dark red (T^2), clots near black. Optical depth from the film amount, never a flat red.
float tauF = 0.25 + 3.2 * saturate(film) + 2.0 * saturate(bm.b) + 2.5 * saturate(w.b);
float3 Tf = exp(-kAbs * tauF);
float3 fc = lerp(col * Tf, Tf * Tf * 0.85 + float3(0.003, 0.001, 0.0008), saturate(tauF * 0.45));
fc = lerp(fc, fc * 0.5 + float3(0.01, 0.003, 0.002), saturate(bm.b));   // clotted = darker, gel
col = lerp(col, fc, saturate(film * 2.2));
rough = lerp(rough, lerp(0.05, 0.35, saturate(bm.b)), saturate(film * 1.7));
rough = lerp(rough, rough * 0.5, saturate(Wetness));
spec = lerp(spec, 0.55, saturate(film));
Sss = sss * (1.0 - saturate(film * 0.8));
Rough = saturate(rough);
Spec = spec;
NrmOut = nrm;
return col;
"""

HLSL_CLOTH = r"""
struct FBRB
{
    float h2(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
    float vn(float2 x) { float2 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(h2(i), h2(i + float2(1, 0)), f.x), lerp(h2(i + float2(0, 1)), h2(i + float2(1, 1)), f.x), f.y); }
};
FBRB F;
float4 w = W;
float4 bm = BM;
float2 uv = UV;
float age = max(0.0, Now - BloodT0);
""" + HLSL_AGE + r"""
float3 col = BaseColor;
// W5 BLOODFX: capillary wicking follows the weave. Threads run along both UV axes (warp / weft), so the wet front is noise
// stretched along u OR v (a fringed, plus-shaped, irregular edge) plus a coarser fibre-bundle term; never a round disc. 1 UV ~ 1.7 m
// of garment: the stretched noise has ~1 x 7 mm features, the coarse one ~1.5 cm.
float nWarp = F.vn(uv * float2(220.0, 1700.0));
float nWeft = F.vn(uv * float2(1700.0, 220.0));
float nBun  = F.vn(uv * float2(95.0, 95.0) + 5.3);
float wk = max(nWarp, nWeft) * 0.62 + nBun * 0.38;
// W11b: one isotropic fibrous noise for the hole fray and the soak edge (rotated octaves: no u / v crosshatch); the W5 warp / weft
// noise above is only left for the (dead) W5 branch and compiles out
float2 ruv = float2(uv.x * 0.8 - uv.y * 0.6, uv.x * 0.6 + uv.y * 0.8);
float nf = F.vn(uv * 520.0 + 3.1) * 0.6 + F.vn(ruv * 1350.0 + 7.7) * 0.4;
wk = nf;
// hole: frayed edge (threads pushed in, ragged), then the torn / scorched fringe
float frayAmt = smoothstep(0.04, 0.3, w.r);
Opac = 1.0 - smoothstep(0.45, 0.55, w.r + (wk - 0.5) * 0.34 * frayAmt);
float ringFib = smoothstep(0.08, 0.45, w.r) * (1.0 - smoothstep(0.5, 0.75, w.r));    // fibres bent into the hole: darker, lifted
col = lerp(col, col * 0.3, saturate(w.g * 0.8));
col = lerp(col, col * 0.45, ringFib * 0.7);
// the amount of blood in the fibres (the mask: wound blood B, soak R, spatter G, clots B of the blood mask)
float amt = saturate(bm.r * 1.6 + bm.g * 0.8 + w.b * 0.5 + bm.b * 0.5);
float wet = 0.0, wetCore = 0.0;
// W11 BLOOD: the W11 soak is the only path. (An earlier W11 draft chose between W11 / W5 by the BloodMask alpha, but the canvas
// splat draws overwrite the alpha inside every drawn rect: rectangular W5 patches in b2n. Rollback = patch_cloth_w11.py
// BRB_CLOTH_CODE=w5, the exact W5 code.)
if (true)
{
    // W11 BLOOD: blood in a cotton weave. The soak is
    // graded (BLOOD paints ~soakK ln(R / d)): optical depth ~ amt^1.35, so the fringe the wicking front just reached is a
    // light, soft-edged pink-red and the core around the wound a saturated dark crimson. No dark rim on a fresh stain: the
    // coffee-ring tide line only forms as it dries. The weave breaks the front only where little blood has arrived.
    // W11b (LEAD review: square criss-cross steps at the edge, also at scope range): the warp / weft noise (stretched along u OR v)
    // made a plus-shaped stepped fringe and the 512^2 mask's bilinear contour showed texel steps. The edge threshold is now
    // warped by an isotropic fibrous noise (two value-noise octaves on rotated UVs: ~3 mm and ~1.2 mm features, no grid axis),
    // over a wider soft ramp; the mask itself is 1024^2 now (blood.json masks.clothRes).
    float fld = amt + (nf - 0.5) * 0.24 * (1.0 - smoothstep(0.25, 0.70, amt));
    wet = smoothstep(0.03, 0.32, fld);
    float a2 = saturate(amt);
    float tauC = (0.12 + 4.4 * pow(a2, 1.35)) * wet;
    float3 Tc = exp(-kAbs * tauC);
    float3 dyed = col * Tc * lerp(0.95, 0.80, a2);                    // the fibres still scatter: the knit stays visible in the stain
    // plasma halo: serum wicks a little ahead of the cells (a faint yellow-pink fringe on a fresh stain)
    float halo = smoothstep(0.02, 0.10, fld) * (1.0 - smoothstep(0.10, 0.30, fld)) * (1.0 - saturate(age / 1800.0));
    col = lerp(col, col * float3(0.97, 0.90, 0.85), halo * 0.4);
    dyed = lerp(dyed, dyed * 0.5 + float3(0.008, 0.002, 0.0015), saturate(bm.b));   // clotted = darker, gel
    // drying (tens of minutes): a darker tide line at the dried front
    float dry = saturate(age / 2400.0);
    float tide = dry * (1.0 - smoothstep(0.30, 0.55, fld)) * smoothstep(0.12, 0.28, fld);
    dyed *= 1.0 - 0.35 * tide;
    col = lerp(col, dyed, wet);
    wetCore = wet * smoothstep(0.45, 0.90, a2) * (1.0 - 0.8 * dry);
}
else
{
    // W5 BLOODFX look (BloodMask alpha 1): wet front = the field thresholded against the weave noise near its edge
    float fld = amt + (wk - 0.5) * 0.6 * (1.0 - smoothstep(0.55, 0.95, amt));
    wet = smoothstep(0.22, 0.36, fld);
    // the wet fringe is darker still: dye concentrates at the evaporating / wicking front
    float front = wet * (1.0 - smoothstep(0.36, 0.62, fld));
    float tauC = (0.35 + 4.2 * amt + 1.6 * front) * wet;
    float3 Tc = exp(-kAbs * tauC);
    float3 dyed = col * Tc * 0.82;                                      // fabric under a blood-filled weave: wet = darker, red
    dyed = lerp(dyed, dyed * 0.5 + float3(0.008, 0.002, 0.0015), saturate(bm.b));
    col = lerp(col, dyed, wet);
    wetCore = wet * smoothstep(0.5, 0.95, amt);
}
Rough = saturate(lerp(Roughness, 0.5, wet * 0.6) - wetCore * 0.2 - saturate(Wetness) * 0.15);
Spec = lerp(Specular, 0.45, wetCore);
NrmOut = Normal;
return col;
"""


def make_mf(name, code, extra_inputs, outs, desc):
    p = DIR + "/" + name
    if eal.does_asset_exist(p):
        eal.delete_asset(p)
    f = AT.create_asset(name, DIR, unreal.MaterialFunction, unreal.MaterialFunctionFactoryNew())
    setp(f, "description", desc)
    setp(f, "expose_to_library", True)
    FI = unreal.FunctionInputType
    base = [("BaseColor", FI.FUNCTION_INPUT_VECTOR3, None), ("Normal", FI.FUNCTION_INPUT_VECTOR3, None), ("Roughness", FI.FUNCTION_INPUT_SCALAR, None),
            ("Specular", FI.FUNCTION_INPUT_SCALAR, None), ("WoundMask", FI.FUNCTION_INPUT_VECTOR4, None), ("BloodMask", FI.FUNCTION_INPUT_VECTOR4, None),
            ("Wetness", FI.FUNCTION_INPUT_SCALAR, 0.0), ("UV0", FI.FUNCTION_INPUT_VECTOR2, None)]
    pins = {"BaseColor": "BaseColor", "Normal": "Normal", "Roughness": "Roughness", "Specular": "Specular", "WoundMask": "W", "BloodMask": "BM", "Wetness": "Wetness", "UV0": "UV",
            "WoundMaskTex": "WTex"}
    ins = []
    for i, (n, t, dflt) in enumerate(base + extra_inputs):
        e = EF(f, unreal.MaterialExpressionFunctionInput, -1800, i * 110)
        e.set_editor_property("input_name", n)
        e.set_editor_property("input_type", t)
        e.set_editor_property("sort_priority", i)
        if dflt is not None:
            e.set_editor_property("use_preview_value_as_default", True)
            if isinstance(dflt, str):
                tobj = EF(f, unreal.MaterialExpressionTextureObject, -2100, i * 110)
                tex = eal.load_asset(dflt)
                if tex:
                    tobj.set_editor_property("texture", tex)
                if not MEL.connect_material_expressions(tobj, "", e, "Preview"):
                    L("BRB build: %s preview %s FAILED" % (name, n))
            else:
                pv = e.get_editor_property("preview_value")
                for k in ("x", "y", "z", "w"):
                    try:
                        setattr(pv, k, float(dflt))
                    except Exception:
                        pass
                e.set_editor_property("preview_value", pv)
        ins.append((pins.get(n, n), (e, "")))
    cv = EF(f, unreal.MaterialExpressionCameraVectorWS, -1800, 1700)
    tr = EF(f, unreal.MaterialExpressionTransform, -1550, 1700)
    tr.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
    tr.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    MEL.connect_material_expressions(cv, "", tr, "")
    ins.append(("CamT", (tr, "")))
    ins.append(("Now", (mpc_param(None, "BloodTime", -1800, 1800, f), "")))
    ins.append(("TempC", (mpc_param(None, "TempC", -1800, 1880, f), "")))
    for tn, tp, y in (("TD", DIR + "/T_BRB_TissueD", 1960), ("TN", DIR + "/T_BRB_TissueN", 2060)):
        to = EF(f, unreal.MaterialExpressionTextureObject, -1800, y)
        t = eal.load_asset(tp)
        if t:
            to.set_editor_property("texture", t)
        ins.append((tn, (to, "")))
    tile = EF(f, unreal.MaterialExpressionConstant, -1800, 2160)
    tile.set_editor_property("r", 40.0)
    ins.append(("TissueTile", (tile, "")))
    c = custom(None, code, ins, CMOT.CMOT_FLOAT3, [(o[1], o[2]) for o in outs if o[1]], -900, 600, name, f)
    for i, (n, pin, _) in enumerate(outs):
        o = EF(f, unreal.MaterialExpressionFunctionOutput, -300, i * 110)
        o.set_editor_property("output_name", n)
        o.set_editor_property("sort_priority", i)
        if not MEL.connect_material_expressions(c, pin, o, ""):
            L("BRB build: %s output %s FAILED" % (name, n))
    MEL.update_material_function(f)
    save(f)
    return f


if want("mf"):
    FI = unreal.FunctionInputType
    make_mf("MF_BRB_SkinLayers" + SUF, HLSL_SKIN,
            [("WoundMaskTex", FI.FUNCTION_INPUT_TEXTURE2D, "/Engine/EngineResources/Black"), ("BloodT0", FI.FUNCTION_INPUT_SCALAR, 0.0),
             ("PomDepth", FI.FUNCTION_INPUT_SCALAR, 0.004), ("PdoCm", FI.FUNCTION_INPUT_SCALAR, 3.0)],
            [("BaseColor", "", None), ("Normal", "NrmOut", CMOT.CMOT_FLOAT3), ("Roughness", "Rough", CMOT.CMOT_FLOAT1), ("Specular", "Spec", CMOT.CMOT_FLOAT1),
             ("SssOpacity", "Sss", CMOT.CMOT_FLOAT1), ("PixelDepthOffset", "Pdo", CMOT.CMOT_FLOAT1)],
            "W4 BLOOD skin layers: wound depth -> dermis / fat / muscle / cavity (parallax inside the mask only, PDO), abrasion / bruise, stipple, wet blood film with HbO2 ageing.")
    make_mf("MF_BRB_ClothLayers" + SUF, HLSL_CLOTH, [("BloodT0", FI.FUNCTION_INPUT_SCALAR, 0.0)],
            [("BaseColor", "", None), ("Normal", "NrmOut", CMOT.CMOT_FLOAT3), ("Roughness", "Rough", CMOT.CMOT_FLOAT1), ("Specular", "Spec", CMOT.CMOT_FLOAT1),
             ("OpacityMask", "Opac", CMOT.CMOT_FLOAT1)],
            "W4 BLOOD cloth layers: masked bullet holes + torn fringe, blood soak (dye darkening, stays rough), HbO2 ageing.")
    old = DIR + "/MF_BRB_WoundLayers"
    if eal.does_asset_exist(old):
        eal.delete_asset(old)

# ─── test skin (template mannequin): calls MF_BRB_SkinLayers exactly like HUMANASSET's skin master ───────────────────
if want("skin"):
    m = new_mat("M_BRB_TestSkin" + SUF)
    setp(m, "used_with_skeletal_mesh", True)
    m.set_editor_property("tangent_space_normal", True)
    f = eal.load_asset(DIR + "/MF_BRB_SkinLayers" + SUF)
    call = E(m, unreal.MaterialExpressionMaterialFunctionCall, -400, 0)
    call.set_editor_property("material_function", f)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    wm = texobj(m, "WoundMask", "/Engine/EngineResources/Black", -1400, 240)
    bmk = texobj(m, "BloodMask", "/Engine/EngineResources/Black", -1400, 340)
    ws = E(m, unreal.MaterialExpressionTextureSample, -1100, 240)
    MEL.connect_material_expressions(wm, "", ws, "Tex")
    MEL.connect_material_expressions(uv, "", ws, "UVs")
    bs = E(m, unreal.MaterialExpressionTextureSample, -1100, 340)
    MEL.connect_material_expressions(bmk, "", bs, "Tex")
    MEL.connect_material_expressions(uv, "", bs, "UVs")
    nflat = E(m, unreal.MaterialExpressionConstant3Vector, -1100, 60)
    nflat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
    wires = [("BaseColor", vec(m, "SkinColor", (0.42, 0.27, 0.21, 1), -1100, -200), ""), ("Normal", nflat, ""),
             ("Roughness", scalar(m, "SkinRoughness", 0.5, -1100, 120), ""), ("Specular", scalar(m, "SkinSpecular", 0.35, -1100, 180), ""),
             ("WoundMask", ws, "RGBA"), ("BloodMask", bs, "RGBA"), ("Wetness", scalar(m, "Wetness", 0.0, -1100, 640), ""), ("UV0", uv, ""),
             ("WoundMaskTex", wm, ""), ("BloodT0", scalar(m, "BloodT0", 0.0, -1100, 700), ""),
             ("PomDepth", scalar(m, "PomDepth", 0.004, -1100, 880), ""), ("PdoCm", scalar(m, "PdoCm", 3.0, -1100, 940), "")]
    for pin, src, so in wires:
        if not MEL.connect_material_expressions(src, so, call, pin):
            L("BRB build: TestSkin -> MF.%s FAILED" % pin)
    m.set_editor_property("use_material_attributes", True)
    mk = E(m, unreal.MaterialExpressionMakeMaterialAttributes, 0, 0)
    for out, pin in (("BaseColor", "BaseColor"), ("Normal", "Normal"), ("Roughness", "Roughness"), ("Specular", "Specular"), ("PixelDepthOffset", "PixelDepthOffset")):
        if not MEL.connect_material_expressions(call, out, mk, pin):
            L("BRB build: TestSkin MF.%s -> attributes.%s FAILED" % (out, pin))
    conn(mk, "", MP.MP_MATERIAL_ATTRIBUTES)
    finish(m, "M_BRB_TestSkin" + SUF)

# ─── test cloth (shadow tests: a clothing section without HUMANASSET's masters) ──────────────────────────────────────
if want("cloth"):
    m = new_mat("M_BRB_TestCloth" + SUF)
    setp(m, "used_with_skeletal_mesh", True)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("two_sided", True)
    f = eal.load_asset(DIR + "/MF_BRB_ClothLayers" + SUF)
    call = E(m, unreal.MaterialExpressionMaterialFunctionCall, -400, 0)
    call.set_editor_property("material_function", f)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    wm = texobj(m, "WoundMask", "/Engine/EngineResources/Black", -1400, 240)
    bmk = texobj(m, "BloodMask", "/Engine/EngineResources/Black", -1400, 340)
    ws = E(m, unreal.MaterialExpressionTextureSample, -1100, 240)
    MEL.connect_material_expressions(wm, "", ws, "Tex")
    MEL.connect_material_expressions(uv, "", ws, "UVs")
    bs = E(m, unreal.MaterialExpressionTextureSample, -1100, 340)
    MEL.connect_material_expressions(bmk, "", bs, "Tex")
    MEL.connect_material_expressions(uv, "", bs, "UVs")
    nflat = E(m, unreal.MaterialExpressionConstant3Vector, -1100, 60)
    nflat.set_editor_property("constant", unreal.LinearColor(0, 0, 1, 0))
    for pin, src, so in [("BaseColor", vec(m, "ClothColor", (0.32, 0.36, 0.42, 1), -1100, -200), ""), ("Normal", nflat, ""),
                         ("Roughness", scalar(m, "ClothRoughness", 0.85, -1100, 120), ""), ("Specular", scalar(m, "ClothSpecular", 0.3, -1100, 180), ""),
                         ("WoundMask", ws, "RGBA"), ("BloodMask", bs, "RGBA"), ("Wetness", scalar(m, "Wetness", 0.0, -1100, 640), ""), ("UV0", uv, ""),
                         ("BloodT0", scalar(m, "BloodT0", 0.0, -1100, 700), "")]:
        if not MEL.connect_material_expressions(src, so, call, pin):
            L("BRB build: TestCloth -> MF.%s FAILED" % pin)
    for out, prop in (("BaseColor", MP.MP_BASE_COLOR), ("Normal", MP.MP_NORMAL), ("Roughness", MP.MP_ROUGHNESS), ("Specular", MP.MP_SPECULAR), ("OpacityMask", MP.MP_OPACITY_MASK)):
        conn(call, out, prop)
    finish(m, "M_BRB_TestCloth" + SUF)

L("BRB build DONE (%d saved: %s)" % (len(SAVED), ", ".join(sorted(set(x.split("/")[-1] for x in SAVED)))))
for s in STATS:
    L("BRB STAT " + s)
