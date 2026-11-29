# W7 MELEE POLISH content build (headless UnrealEditor-Cmd python on the content-only tmp project; saves ONLY /Game/Melee/Targets/** and
# edits /Game/Melee/Katana/M_Katana_Steel in place).  TAME_ONLY=tex,mesh,mat,steel (default all).  Idempotent.
import os
import unreal
L = unreal.log
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty
CMOT = unreal.CustomMaterialOutputType
DIR = "/Game/Melee/Targets"
TDIR = DIR + "/Textures"
SRC = "C:/Users/confido_employee/ue_scripts/tame/"
ONLY = os.environ.get("TAME_ONLY", "")
SAVED = []
VS = unreal.MaterialVectorCoordTransformSource
VT = unreal.MaterialVectorCoordTransform


def want(k):
    return not ONLY or k in ONLY.split(",")


def save(a, root=DIR):
    p = a.get_path_name().split(".")[0]
    assert p.startswith(root) or p.startswith("/Game/Melee/Katana/M_Katana_Steel"), p
    eal.save_asset(p, only_if_is_dirty=False)
    SAVED.append(p)


def setp(o, k, v):
    try:
        o.set_editor_property(k, v)
    except Exception as ex:
        L("KAT tame warn: %s.%s: %s" % (o.get_name(), k, ex))


for d in (DIR, TDIR):
    if not eal.does_directory_exist(d):
        eal.make_directory(d)


def itask(f, dest, name):
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", f)
    t.set_editor_property("destination_path", dest)
    t.set_editor_property("destination_name", name)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("automated", True)
    t.set_editor_property("save", False)
    return t


# ---------------------------------------------------------------------------------------------------------------- textures
TEX = {"T_Tame_Wood_D": "color", "T_Tame_Wood_N": "normal", "T_Tame_Wood_ORM": "mask", "T_Tame_Tatami_D": "color", "T_Tame_Tatami_N": "normal",
       "T_Tame_Bamboo_D": "color", "T_Tame_Bamboo_N": "normal"}
if want("tex"):
    AT.import_asset_tasks([itask(SRC + "tex/" + n + ".png", TDIR, n) for n in TEX])
    for n, kind in TEX.items():
        t = eal.load_asset(TDIR + "/" + n)
        if not t:
            L("KAT tame ERROR texture %s missing" % n)
            continue
        if kind == "normal":
            setp(t, "compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            setp(t, "srgb", False)
            setp(t, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD_NORMAL_MAP)
        elif kind == "mask":
            setp(t, "compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            setp(t, "srgb", False)
            setp(t, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        else:
            setp(t, "compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
            setp(t, "srgb", True)
            setp(t, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
        setp(t, "max_texture_size", 1024)
        L("KAT tame tex %s %dx%d" % (n, t.blueprint_get_size_x(), t.blueprint_get_size_y()))
        save(t)


# ---------------------------------------------------------------------------------------------------------------- graph helpers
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


def texobj(m, name, path, x, y):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    t = eal.load_asset(path)
    if t:
        e.set_editor_property("texture", t)
    else:
        L("KAT tame ERROR texture %s not found" % path)
    setp(e, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    return e


def custom(m, code, inputs, out_type, extra_outs, x, y, desc="TAME"):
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
        if not MEL.connect_material_expressions(src[0], src[1], c, n):
            L("KAT tame ERROR connect %s -> %s.%s FAILED" % (src[0].get_name(), desc, n))
    return c


def conn(a, aout, prop):
    if not MEL.connect_material_property(a, aout, prop):
        L("KAT tame ERROR property %s from %s.%s FAILED" % (prop, a.get_name(), aout))


def local_pos(m, x, y):
    wp = E(m, unreal.MaterialExpressionWorldPosition, x - 250, y)
    t = E(m, unreal.MaterialExpressionTransformPosition, x, y)
    t.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    t.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    MEL.connect_material_expressions(wp, "", t, "")
    return t


def xform_vec(m, src, src_out, frm, to, x, y):
    t = E(m, unreal.MaterialExpressionTransform, x, y)
    t.set_editor_property("transform_source_type", frm)
    t.set_editor_property("transform_type", to)
    MEL.connect_material_expressions(src, src_out, t, "")
    return t


def local_normal(m, x, y):
    vn = E(m, unreal.MaterialExpressionVertexNormalWS, x - 200, y)
    return xform_vec(m, vn, "", VS.TRANSFORMSOURCE_WORLD, VT.TRANSFORM_LOCAL, x, y)


def finish(m, name):
    MEL.recompile_material(m)
    try:
        st = MEL.get_statistics(m)
        L("KAT tame stats %s: ps %d instr, samplers %d, tex samples %d" % (name, st.num_pixel_shader_instructions, st.num_samplers, st.num_pixel_texture_samples))
    except Exception as ex:
        L("KAT tame stats %s failed: %s" % (name, ex))
    save(m)


# ---------------------------------------------------------------------------------------------------------------- HLSL
HELP = r"""
struct FT
{
    float h1(float3 p) { p = frac(p * 0.3183099 + 0.1); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
    float3 h3(float3 p) { return float3(h1(p), h1(p + 31.7), h1(p + 57.3)); }
    float vn(float3 x)
    {
        float3 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(lerp(h1(i), h1(i + float3(1,0,0)), f.x), lerp(h1(i + float3(0,1,0)), h1(i + float3(1,1,0)), f.x), f.y),
                    lerp(lerp(h1(i + float3(0,0,1)), h1(i + float3(1,0,1)), f.x), lerp(h1(i + float3(0,1,1)), h1(i + float3(1,1,1)), f.x), f.y), f.z);
    }
    // 3D cellular: x = distance to the nearest feature point (cell units), y = that cell's random id
    float2 vor(float3 g)
    {
        float3 gi = floor(g), gf = frac(g);
        float best = 9.0, id = 0.0;
        for (int k = -1; k <= 1; k++) for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++)
        {
            float3 o = float3(i, j, k);
            float3 pt = o + h3(gi + o) * 0.8 + 0.1;
            float d = length(pt - gf);
            if (d < best) { best = d; id = h1(gi + o + 11.0); }
        }
        return float2(best, id);
    }
    // rolled igusa mat seen end-on (cut perpendicular-ish to the roll axis): one Archimedean spiral of layers, p in cm, axis Z
    void spiral(float3 p, out float3 col, out float rough, out float ao)
    {
        float r = length(p.xy); float th = atan2(p.y, p.x);
        float rn = r + (vn(float3(p.xy * 0.8, p.z * 0.1)) - 0.5) * 0.10;
        float s = (rn - 0.50) / 0.36 - th / 6.2831853;
        float d = frac(s);
        float lh = vn(float3(r * 0.9, 0.5, 2.0));
        float gap = smoothstep(0.0, 0.10, d) * (1.0 - smoothstep(0.88, 1.0, d));
        float3 straw = float3(0.52, 0.44, 0.17) * (0.80 + 0.40 * lh);
        float st = vn(float3(d * 7.0, p.z * 1.3, r * 0.5));
        straw *= 0.86 + 0.28 * st;
        float sp = step(0.84, vn(float3(p.xy * 6.0, p.z * 6.0)));
        straw = lerp(straw, float3(0.78, 0.68, 0.36), sp * 0.65);
        float3 dark = float3(0.095, 0.075, 0.028);
        col = lerp(dark, straw, gap);
        float core = 1.0 - smoothstep(0.30, 0.60, r);
        col = lerp(col, float3(0.05, 0.04, 0.02), core);
        rough = 0.86 + 0.1 * (1.0 - gap);
        ao = lerp(0.5, 1.0, gap);
    }
    // bamboo wall cut face (outer R 3.0, wall 0.8): dark green rim, cream fibrous wall with vascular bundles, paler lining; mask 0 = hollow
    void bcut(float3 p, out float3 col, out float rough, out float ao, out float mask)
    {
        float r = length(p.xy);
        float3 cream = float3(0.56, 0.43, 0.17) * (0.88 + 0.24 * vn(p * 2.5));
        float2 v = vor(p * 6.0);
        float t = saturate((r - 2.2) / 0.8);
        float dens = lerp(0.30, 0.80, t);
        float dotm = step(v.y, dens) * (1.0 - smoothstep(0.14, 0.26, v.x));
        col = lerp(cream, float3(0.22, 0.12, 0.04), dotm * 0.8);
        float fib = vn(float3(p.xy * 9.0, p.z * 0.6));
        col *= 0.93 + 0.14 * fib;
        float lin = 1.0 - smoothstep(2.25, 2.5, r);
        col = lerp(col, float3(0.64, 0.52, 0.26), lin * 0.7);
        float rim = smoothstep(2.84, 2.90, r);
        col = lerp(col, float3(0.012, 0.055, 0.010), rim);
        rough = lerp(0.62, 0.38, rim);
        ao = lerp(0.8, 1.0, t);
        mask = (r > 2.2) ? 1.0 : 0.0;
    }
};
FT F;
"""

HLSL_TATAMI_SKIN = HELP + r"""
float3 Ln2 = normalize(Ln + 1e-6);
float3 NormalOut = Ln2;
float3 col; float rgh; float ao;
float th = UV.x * 6.2831853;                 // mesh UV: u = angle / 2pi, v = height from the bottom / 25 cm (survives the cut: pieces are re-centred, local z is not)
float zb = UV.y * 25.0;
if (abs(Ln2.z) > 0.7)
{
    F.spiral(Lp, col, rgh, ao);
    col *= 1.05;
}
else
{
    float2 uvT = float2(zb / 14.15, UV.x * 2.0);          // texture U (strand direction) runs along the roll axis, V around it
    float3 d = TexD.Sample(TexDSampler, uvT).rgb;
    float2 tn = TexN.Sample(TexNSampler, uvT).xy * 2 - 1;
    float big = F.vn(float3(th * 1.3, zb * 0.05, 3.0));
    d *= (0.82 + 0.36 * big) * float3(1.0, 0.99 + 0.04 * big, 0.92 + 0.12 * (1 - big));
    d *= 1.12;
    // thin dark-green binding stripes near both ends (the mat edge tape)
    float e1 = min(abs(zb - 2.3), abs(zb - 87.7));
    float e2 = min(abs(zb - 3.3), abs(zb - 86.7));
    float stripe = saturate(1.0 - e1 / 0.22) + 0.6 * saturate(1.0 - e2 / 0.12);
    d = lerp(d, float3(0.020, 0.045, 0.012), saturate(stripe) * 0.9);
    // two straw cord ties at 1/4 and 3/4 of the length: twisted, slightly raised
    float cz = min(abs(zb - 22.5), abs(zb - 67.5));
    float cord = saturate((0.62 - cz) / 0.10);
    float twist = 0.5 + 0.5 * sin((th * 4.5 + (zb - 22.5) * 5.0) * 4.0);
    float3 cc = float3(0.12, 0.085, 0.045) * (0.75 + 0.55 * twist);
    d = lerp(d, cc, cord);
    float zs = (zb < 45.0) ? (zb - 22.5) : (zb - 67.5);
    float hz = exp(-(zs * zs) / (0.45 * 0.45));
    float dhdz = -2.0 * zs / (0.45 * 0.45) * hz * 0.30;
    float3 around = float3(-sin(th), cos(th), 0);
    NormalOut = normalize(Ln2 + float3(0, 0, 1) * (tn.x * 0.5 - dhdz * 0.8) + around * tn.y * 0.5);
    col = d;
    rgh = lerp(0.90, 0.72, cord) - 0.05 * stripe;
    ao = 1.0 - 0.3 * cord;
}
Rough = rgh; AOO = ao; NormalL = NormalOut;
return col;
"""

HLSL_TATAMI_INT = HELP + r"""
float3 col; float rgh; float ao;
F.spiral(Lp, col, rgh, ao);
Rough = rgh; AOO = ao;
return col;
"""

HLSL_BAMBOO_SKIN = HELP + r"""
float3 Ln2 = normalize(Ln + 1e-6);
float3 NormalOut = Ln2;
float3 col; float rgh; float ao; float mk = 1.0;
float th = UV.x * 6.2831853;                 // UV (u = angle / 2pi, v = height from the bottom / 25 cm) is the culm's own frame and survives cuts
float zb = UV.y * 25.0;
if (TwoSide < 0.0)
{
    // inside the hollow culm: smooth pale cream-yellow wall, faint longitudinal fibre
    float fb = F.vn(float3(th * 40.0, 0.5, zb * 0.3));
    col = float3(0.50, 0.40, 0.16) * (0.86 + 0.28 * fb);
    rgh = 0.5; ao = 0.65;
    NormalOut = -Ln2;
}
else if (abs(Ln2.z) > 0.7)
{
    F.bcut(Lp, col, rgh, ao, mk);
}
else
{
    float3 d = TexD.Sample(TexDSampler, UV).rgb * 1.4;
    float2 tn = TexN.Sample(TexNSampler, UV).xy * 2 - 1;
    float dz = 99.0;
    float nds[4] = {17.0, 40.0, 63.0, 90.0};
    for (int i = 0; i < 4; i++) { float q = zb - nds[i]; if (abs(q) < abs(dz)) dz = q; }
    float band = exp(-((dz + 0.9) / 1.7) * ((dz + 0.9) / 1.7));            // paler, powdery band just below the node
    float ring = exp(-(dz / 0.42) * (dz / 0.42));                           // the node ring itself
    float sheath = exp(-((dz - 1.5) / 0.22) * ((dz - 1.5) / 0.22));         // sheath scar ridge above it
    d = lerp(d, float3(0.115, 0.20, 0.050), 0.62 * band);
    d = lerp(d, float3(0.16, 0.17, 0.045), 0.7 * ring);
    d = lerp(d, float3(0.20, 0.23, 0.06), 0.55 * sheath);
    float dr = F.vn(float3(th * 1.5, zb * 0.06, 1.0));
    d *= 0.82 + 0.36 * dr;
    d = lerp(d, d * float3(1.25, 1.1, 0.5), saturate((dr - 0.55) * 2.0) * 0.5);        // yellow-green drifts
    col = d;
    rgh = 0.25 + 0.20 * band + 0.18 * ring;
    ao = 1.0 - 0.25 * ring;
    float3 around = float3(-sin(th), cos(th), 0);
    NormalOut = normalize(Ln2 + around * tn.x * 0.45 + float3(0, 0, 1) * tn.y * 0.45);
}
Rough = rgh; AOO = ao; Mask = mk; NormalL = NormalOut;
return col;
"""

HLSL_BAMBOO_INT = HELP + r"""
float3 col; float rgh; float ao; float mk = 1.0;
if (TwoSide < 0.0)
{
    float th = atan2(Lp.y, Lp.x);
    float fb = F.vn(float3(th * 40.0, 0.5, Lp.z * 0.3));
    col = float3(0.50, 0.40, 0.16) * (0.86 + 0.28 * fb);
    rgh = 0.5; ao = 0.65;
}
else
{
    F.bcut(Lp, col, rgh, ao, mk);
}
Rough = rgh; AOO = ao; Mask = mk;
return col;
"""

# watermelon section.  Pieces are re-centred on their vertex centroid, so the cut face cannot know where the melon centre is from the local frame.  The tameshigiri melon
# is a fixed layout object (br layout: pos 500,-480 centre z 88.05, yaw 40; generator pinned to 28 x 22.2 cm, ratio 0.98 -> semi axes 14 / 11.1 / 10.88): while the fragment
# lies inside 1.2 x that ellipsoid in WORLD space we draw the rind ring from the true depth, anywhere else (thrown pieces, other melons) a frame-independent flesh section
# (red, fibre, seeds, no rind).  The proper fix is the BR_PieceOffset request in INTERIOR_REQUEST.md.
HLSL_MELON_INT = HELP + r"""
float yaw = YawDeg * 0.0174533;
float3 dw = Wp - float3(CenX, CenY, CenZ);
float3 q = float3(cos(yaw) * dw.x + sin(yaw) * dw.y, -sin(yaw) * dw.x + cos(yaw) * dw.y, dw.z);
float nr3 = length(float3(q.x / SemiA, q.y / SemiB, q.z / SemiC));
float known = 1.0 - smoothstep(1.12, 1.25, nr3);
float nr = lerp(0.45, nr3 + (F.vn(float3(Lp * 0.45)) - 0.5) * 0.020, known);
float dcm = (1.0 - nr) * SemiB;                // depth below the skin in cm
float3 skin = float3(0.012, 0.075, 0.016);
float3 rindG = float3(0.06, 0.26, 0.055);
float3 rindW = float3(0.50, 0.62, 0.34);
float3 flP = float3(0.55, 0.22, 0.19);
float3 flR = float3(0.36, 0.018, 0.030);
float3 flH = float3(0.50, 0.050, 0.060);
float fn = F.vn(Lp * float3(2.2, 2.2, 2.2));
float fn2 = F.vn(Lp * float3(9.0, 9.0, 9.0));
float3 dir = normalize(float3(q.x, q.y, 0.0) + 1e-4);
float fib = F.vn(float3(atan2(q.y, q.x) * 9.0, nr * 2.5, 1.7));
float3 flesh = lerp(flR, flH, smoothstep(0.55, 0.12, nr) * known);
flesh = lerp(flesh, flP, smoothstep(2.6, 1.55, dcm) * 0.9 * known);
flesh *= 0.90 + 0.10 * fib + 0.08 * fn + 0.06 * fn2;
float spark = step(0.82, F.vn(Lp * 8.0));
flesh = lerp(flesh, flesh * 1.5 + 0.02, spark * 0.5);
float rgh = lerp(0.20, 0.30, fib) - 0.08 * spark;
float rindT = smoothstep(1.25, 0.95, dcm) * known;
float3 rc = lerp(rindW, rindG, smoothstep(0.55, 0.12, dcm));
rc *= 0.94 + 0.12 * F.vn(Lp * float3(5, 5, 5));
float3 col = lerp(flesh, rc, rindT);
float skinT = smoothstep(0.10, 0.045, dcm) * known;
col = lerp(col, skin, skinT);
rgh = lerp(rgh, 0.5, rindT);
rgh = lerp(rgh, 0.35, skinT);
float inZone = lerp(1.0, smoothstep(0.22, 0.34, nr) * smoothstep(0.86, 0.76, nr), known);
float2 v = F.vor(Lp / 1.6);
float seed = step(0.68, v.y) * inZone * (1.0 - smoothstep(0.20, 0.30, v.x));
col = lerp(col, float3(0.006, 0.005, 0.005), seed);
rgh = lerp(rgh, 0.28, seed);
Rough = rgh;
AOO = lerp(1.0, 0.7, seed);
return col;
"""


def build_materials():
    # --- wood (UV based, for the stand mesh)
    m = new_mat("M_Tame_Wood")
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    def ts(name, path, y, typ):
        e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, -600, y)
        e.set_editor_property("parameter_name", name)
        t = eal.load_asset(path)
        if t:
            e.set_editor_property("texture", t)
        setp(e, "sampler_type", typ)
        MEL.connect_material_expressions(uv, "", e, "UVs")
        return e
    d = ts("WoodD", TDIR + "/T_Tame_Wood_D", -200, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    n = ts("WoodN", TDIR + "/T_Tame_Wood_N", 0, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    o = ts("WoodORM", TDIR + "/T_Tame_Wood_ORM", 200, unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    tint = vec(m, "WoodTint", (1.0, 1.0, 1.0, 1), -600, -380)
    mul = E(m, unreal.MaterialExpressionMultiply, -300, -200)
    MEL.connect_material_expressions(d, "RGB", mul, "A")
    MEL.connect_material_expressions(tint, "", mul, "B")
    conn(mul, "", MP.MP_BASE_COLOR)
    conn(n, "RGB", MP.MP_NORMAL)
    conn(o, "G", MP.MP_ROUGHNESS)
    conn(o, "R", MP.MP_AMBIENT_OCCLUSION)
    conn(scalar(m, "WoodSpec", 0.3, -300, 100), "", MP.MP_SPECULAR)
    finish(m, "M_Tame_Wood")

    def surf_mat(name, code, tex_d, tex_n, masked, two_sided):
        m = new_mat(name)
        m.set_editor_property("tangent_space_normal", False)
        if masked:
            m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property("two_sided", two_sided)
        lp = local_pos(m, -1500, -300)
        ln = local_normal(m, -1500, -150)
        ins = [("Lp", (lp, "")), ("Ln", (ln, "")), ("UV", (E(m, unreal.MaterialExpressionTextureCoordinate, -1500, -450), ""))]
        if tex_d:
            ins += [("TexD", (texobj(m, "TexD", TDIR + "/" + tex_d, -1500, 0), "")), ("TexN", (texobj(m, "TexN", TDIR + "/" + tex_n, -1500, 100), ""))]
        if two_sided:
            ins += [("TwoSide", (E(m, unreal.MaterialExpressionTwoSidedSign, -1500, 200), ""))]
        outs = [("NormalL", CMOT.CMOT_FLOAT3), ("Rough", CMOT.CMOT_FLOAT1), ("AOO", CMOT.CMOT_FLOAT1)] + ([("Mask", CMOT.CMOT_FLOAT1)] if masked else [])
        c = custom(m, code, ins, CMOT.CMOT_FLOAT3, outs, -800, 0, name)
        conn(c, "", MP.MP_BASE_COLOR)
        conn(c, "Rough", MP.MP_ROUGHNESS)
        conn(c, "AOO", MP.MP_AMBIENT_OCCLUSION)
        if masked:
            conn(c, "Mask", MP.MP_OPACITY_MASK)
        nw = xform_vec(m, c, "NormalL", VS.TRANSFORMSOURCE_LOCAL, VT.TRANSFORM_WORLD, -300, 200)
        conn(nw, "", MP.MP_NORMAL)
        conn(scalar(m, "Spec", 0.45, -300, 300), "", MP.MP_SPECULAR)
        finish(m, name)
        return m

    def int_mat(name, code, masked, two_sided, extra=(), world=False):
        m = new_mat(name)
        if masked:
            m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property("two_sided", two_sided)
        lp = local_pos(m, -1500, -300)
        ins = [("Lp", (lp, ""))]
        if world:
            ins += [("Wp", (E(m, unreal.MaterialExpressionWorldPosition, -1500, -420), ""))]
        if two_sided:
            ins += [("TwoSide", (E(m, unreal.MaterialExpressionTwoSidedSign, -1500, 200), ""))]
        for (pn, pv, py) in extra:
            ins += [(pn, (scalar(m, pn, pv, -1500, py), ""))]
        outs = [("Rough", CMOT.CMOT_FLOAT1), ("AOO", CMOT.CMOT_FLOAT1)] + ([("Mask", CMOT.CMOT_FLOAT1)] if masked else [])
        c = custom(m, code, ins, CMOT.CMOT_FLOAT3, outs, -800, 0, name)
        conn(c, "", MP.MP_BASE_COLOR)
        conn(c, "Rough", MP.MP_ROUGHNESS)
        conn(c, "AOO", MP.MP_AMBIENT_OCCLUSION)
        if masked:
            conn(c, "Mask", MP.MP_OPACITY_MASK)
        conn(scalar(m, "Spec", 0.45, -300, 300), "", MP.MP_SPECULAR)
        finish(m, name)

    surf_mat("M_Tame_Tatami", HLSL_TATAMI_SKIN, "T_Tame_Tatami_D", "T_Tame_Tatami_N", False, False)
    surf_mat("M_Tame_Bamboo", HLSL_BAMBOO_SKIN, "T_Tame_Bamboo_D", "T_Tame_Bamboo_N", True, True)
    int_mat("M_Tame_Int_Tatami", HLSL_TATAMI_INT, False, False)
    int_mat("M_Tame_Int_Bamboo", HLSL_BAMBOO_INT, True, True)
    int_mat("M_Tame_Int_Melon", HLSL_MELON_INT, False, False, [("SemiA", 14.0, -120), ("SemiB", 11.1, -60), ("SemiC", 10.88, 0), ("CenX", 500.0, 60), ("CenY", -480.0, 120), ("CenZ", 88.05, 180), ("YawDeg", 40.0, 240)], world=True)


if want("mat"):
    build_materials()


# ---------------------------------------------------------------------------------------------------------------- meshes
SME = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.EditorStaticMeshLibrary


def build_mesh(name, mat):
    if eal.does_asset_exist(DIR + "/" + name):
        eal.delete_asset(DIR + "/" + name)
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_textures", False)
    ui.set_editor_property("import_materials", False)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("import_animations", False)
    setp(ui, "automated_import_should_detect_type", False)
    setp(ui, "mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    d = ui.static_mesh_import_data
    setp(d, "combine_meshes", True)
    setp(d, "generate_lightmap_u_vs", False)
    setp(d, "auto_generate_collision", False)
    setp(d, "build_nanite", False)
    setp(d, "normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    t = itask(SRC + "fbx/%s.fbx" % name, DIR, name)
    t.set_editor_property("options", ui)
    AT.import_asset_tasks([t])
    sm = eal.load_asset(DIR + "/" + name)
    if not sm:
        L("KAT tame ERROR mesh %s missing" % name)
        return
    mt = eal.load_asset(DIR + "/" + mat)
    if mt:
        sm.set_material(0, mt)
    try:
        ns = sm.get_editor_property("nanite_settings")
        ns.set_editor_property("enabled", False)
        sm.set_editor_property("nanite_settings", ns)
    except Exception as ex:
        L("KAT tame nanite %s: %s" % (name, ex))
    b = sm.get_bounding_box()
    try:
        ag = sm.get_editor_property("body_setup").get_editor_property("agg_geom")
        coll = "convex %d box %d" % (len(ag.convex_elems), len(ag.box_elems))
    except Exception as ex:
        coll = "? %s" % ex
    L("KAT tame mesh %s bounds %s .. %s tris %d slots %d collision %s" % (name, b.min, b.max, sm.get_num_triangles(0), len(sm.static_materials), coll))
    save(sm)


if want("mesh"):
    build_mesh("SM_Tameshi_Stand", "M_Tame_Wood")
    build_mesh("SM_Tameshi_Tatami", "M_Tame_Tatami")
    build_mesh("SM_Tameshi_Bamboo", "M_Tame_Bamboo")


# ---------------------------------------------------------------------------------------------------------------- steel (edit in place)
HLSL_STEEL2 = r"""
float2 uv = UV;
float4 mk = Tex.Sample(TexSampler, uv);
float4 mt = Tex.Sample(TexSampler, uv * float2(3.0, 2.0) + float2(0.31, 0.17));
float s = min(uv.y, 1.0 - uv.y) * 2.0;           // 0 at the cutting edge, 1 at the mune
float hamon = mk.r; float scr = mk.g; float hada = mk.b;
float wear = saturate(Wear);
// polished folded steel (metal: base colour = reflectance).  ji: dark, cool, near-mirror with fine hada;  ha (the hardened band): bright, hazy
// (nioi: a scatter of micro-crystals = higher roughness, whiter), with a thin bright habuchi line riding the soft boundary.
float3 ji = float3(0.27, 0.285, 0.315) * (0.80 + 0.40 * hada);
float3 ha = float3(0.88, 0.89, 0.90) * (0.94 + 0.10 * hada);
float hz = smoothstep(0.0, 1.0, hamon);
float3 base = lerp(ji, ha, hz);
float nie = saturate(4.0 * hamon * (1.0 - hamon));              // 1 on the boundary
base += float3(0.30, 0.31, 0.32) * nie * (0.4 + 0.9 * hada);   // habuchi
base += 0.40 * saturate(1.0 - s / 0.035);                       // freshly polished cutting bevel (bright line)
float scrAmt = scr * (0.45 + 0.9 * wear);
base *= 1.0 - 0.42 * scrAmt;
base *= 1.0 - 0.20 * wear;
// streaky sheen along the blade: roughness modulated by the grain (anisotropy look)
float streak = abs(hada - 0.5);
float rough = lerp(0.085 + 0.05 * streak, 0.32 + 0.12 * streak, hz) + scrAmt * 0.22 + wear * 0.10;
rough = lerp(rough, 0.05, saturate(1.0 - s / 0.035));
float pool = lerp(0.35, 1.0, saturate(uv.x * 1.25 - 0.05));
float edgeB = saturate(1.0 - s * 1.5);
float tip = smoothstep(0.80, 1.0, uv.x);
float n = lerp(mt.b, 1.0 - mt.g, 0.35);
float t = BloodAmount * (0.50 * pool + 0.30 * edgeB + 0.60 * tip + 0.05) * 1.25 - (1.0 - n) * 0.90;
float bm = smoothstep(0.0, 0.22, t) * step(0.001, BloodAmount);
float thick = saturate(t * 1.5);
float3 bc = lerp(float3(0.22, 0.006, 0.004), float3(0.045, 0.0015, 0.001), thick);
Rough = lerp(rough, 0.055, bm);
Metal = lerp(1.0, 0.0, bm);
return lerp(base, bc, bm);
"""
if want("steel"):
    sm = eal.load_asset("/Game/Melee/Katana/M_Katana_Steel")
    done = False
    for e in MEL.get_material_expressions(sm):
        if isinstance(e, unreal.MaterialExpressionCustom) and "KAT_Steel" in str(e.get_editor_property("description")):
            e.set_editor_property("code", HLSL_STEEL2)
            done = True
    L("KAT tame steel code replaced: %s" % done)
    MEL.recompile_material(sm)
    save(sm)
L("KAT tame saved: %s" % SAVED)
