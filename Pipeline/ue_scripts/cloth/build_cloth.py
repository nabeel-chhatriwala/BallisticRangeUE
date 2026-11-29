# W9 MHCLOTH: builds the photoreal clothing content under /Game/BRHumanCloth (NEW assets only; nothing in /Game/BRHuman* is
# touched). Run through cl.sh (gpu mode compiles the shaders and reports instruction counts):
#   TAG=build ./cl.sh gpu build_cloth.py
# Steps (mode in ue_scripts/cloth/build_mode.txt: all | material | mis):
#   1. textures: fabrics (scanned CC0 tiles, never streamed: the custom node samples them with per-island UVs the streamer cannot
#      see) and per-garment macro / construction / island maps (streamed like the other character textures)
#   2. master M_BRHC_Cloth: Cloth shading model (fuzz / sheen), masked two-sided, BLOOD's MF_BRB_ClothLayers (WoundMask /
#      BloodMask / Wetness unchanged), SLICE clip planes SlicePlaneA/B/C built in, per-human Custom Primitive Data
#   3. one MI per variant garment slot: /Game/BRHumanCloth/<variant>/MI_BRHC_<variant>_<slot>
import unreal, json, os, time
L = lambda s: unreal.log("MHCLOTH " + s)
W = lambda s: unreal.log_warning("MHCLOTH " + s)
MEL = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MP = unreal.MaterialProperty
ST = unreal.MaterialSamplerType
F1, F3 = unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT3
SCR = r"C:\Users\confido_employee\ue_scripts\cloth"
TEXSRC = r"C:\Users\confido_employee\ue_assets_cloth"
ROOT = "/Game/BRHumanCloth"
MF_CLOTH = "/Game/BRHuman/Blood/MF_BRB_ClothLayers"
BLACK = "/Game/BRHuman2/Textures/Shared/T_BRH_DefaultBlack_L"
T0 = time.time()
MODE = open(os.path.join(SCR, "build_mode.txt")).read().strip() if os.path.exists(os.path.join(SCR, "build_mode.txt")) else "all"
FAB = json.load(open(os.path.join(SCR, "fabrics.json")))
GAR = json.load(open(os.path.join(SCR, "garments.json")))
TODAY = json.load(open(os.path.join(SCR, "dump_today.json")))
PLAN = json.load(open(os.path.join(SCR, "plan.json")))   # variant -> slot -> {garment, overrides}
for cv in ("Interchange.FeatureFlags.Import.PNG false",):
    unreal.SystemLibrary.execute_console_command(None, cv)


def save(a):
    eal.save_loaded_asset(a, False)


# ------------------------------------------------------------------------------------------------ 1. textures
def import_tex(fname, dest, kind):
    name = os.path.splitext(os.path.basename(fname))[0]
    ap = dest + "/" + name
    task = unreal.AssetImportTask()
    task.filename = fname; task.destination_path = dest; task.destination_name = name
    task.automated = True; task.replace_existing = True; task.save = False
    AT.import_asset_tasks([task])
    t = eal.load_asset(ap)
    if t is None:
        W("texture import failed %s" % fname); return None
    sp = t.set_editor_property
    if kind == "color":            # macro colour: sRGB, BC1
        sp("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT); sp("srgb", True)
        sp("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
    elif kind == "data":           # packed linear RGBA: BC7
        sp("compression_settings", unreal.TextureCompressionSettings.TC_BC7); sp("srgb", False)
        sp("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
    elif kind == "fabric":         # packed linear RGBA tiles, sampled in the custom node: never streamed
        sp("compression_settings", unreal.TextureCompressionSettings.TC_BC7); sp("srgb", False)
        sp("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER); sp("never_stream", True)
    elif kind == "island":         # island code / layer weight: BC7 linear, no streaming (1 MB)
        sp("compression_settings", unreal.TextureCompressionSettings.TC_BC7); sp("srgb", False)
        sp("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER); sp("never_stream", True)
    save(t)
    return t


TEX = {}
TOK = set(MODE.replace("all", "fab+garm+material+mis").split("+"))
if TOK & {"fab", "garm", "itex"}:
    for f in sorted(os.listdir(os.path.join(TEXSRC, "fab"))) if "fab" in TOK else []:
        TEX[f[:-4]] = import_tex(os.path.join(TEXSRC, "fab", f), ROOT + "/Fabrics", "fabric")
    for f in sorted(os.listdir(os.path.join(TEXSRC, "garm"))) if TOK & {"garm", "itex"} else []:
        if "garm" not in TOK and not f.endswith("_I.png"):
            continue
        g = f[len("T_BRHC_"):].rsplit("_", 1)[0]
        kind = {"C": "color", "K": "data", "I": "island"}[f[-5]]
        TEX[f[:-4]] = import_tex(os.path.join(TEXSRC, "garm", f), ROOT + "/Garments/" + g, kind)
    L("textures imported: %d (%.0f s)" % (len(TEX), time.time() - T0))


def tex(name):
    if name in TEX and TEX[name]:
        return TEX[name]
    for d in ("/Fabrics", "/Garments/" + name[len("T_BRHC_"):].rsplit("_", 1)[0]):
        p = ROOT + d + "/" + name
        if eal.does_asset_exist(p):
            TEX[name] = eal.load_asset(p); return TEX[name]
    W("missing texture " + name); return None


# ------------------------------------------------------------------------------------------------ 2. master
def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y, group="BRHC", cpd=None):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", val); e.set_editor_property("group", group)
    if cpd is not None:
        e.set_editor_property("use_custom_primitive_data", True); e.set_editor_property("primitive_data_index", cpd)
    return e


def vec(m, name, val, x, y, group="BRHC"):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", unreal.LinearColor(*val)); e.set_editor_property("group", group)
    return e


def tsp(m, name, t, stype, uv, x, y, group="BRHC"):
    e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("texture", t)
    e.set_editor_property("sampler_type", stype); e.set_editor_property("group", group)
    if uv is not None:
        MEL.connect_material_expressions(uv, "", e, "UVs")
    return e


def tobj(m, name, t, x, y):
    o = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    o.set_editor_property("parameter_name", name); o.set_editor_property("texture", t)
    o.set_editor_property("sampler_type", ST.SAMPLERTYPE_LINEAR_COLOR); o.set_editor_property("group", "BRHC Fabric")
    return o


def custom(m, code, inputs, otype, x, y, desc, outs=()):
    c = E(m, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property("code", code); c.set_editor_property("output_type", otype); c.set_editor_property("description", desc)
    ins = []
    for n in inputs:
        ci = unreal.CustomInput(); ci.set_editor_property("input_name", n); ins.append(ci)
    c.set_editor_property("inputs", ins)
    ol = []
    for n, t in outs:
        co = unreal.CustomOutput(); co.set_editor_property("output_name", n); co.set_editor_property("output_type", t); ol.append(co)
    c.set_editor_property("additional_outputs", ol)
    return c


def wire(node, pairs):
    bad = 0
    for name, src, out in pairs:
        if not MEL.connect_material_expressions(src, out, node, name):
            W("WIRE FAILED %s.%s -> %s" % (src.get_name(), out, name)); bad += 1
    return bad


DEBUG = os.path.exists(os.path.join(SCR, "debug_view.txt"))
DEBUG_CODE = r"""
// DebugView (br.cloth.Param DebugView <n>): 1 macro, 2 island code / layer, 3 CPD wear / dirt / lint, 4 fabric detail, 5 construction,
// 6 fabric normal / rough, 7 world normal, 8 CPD > 1.5 flags, 9 seed
[branch] if (Dbg > 0.5)
{
    float3 dv = c;
    if (Dbg < 1.5) dv = Mac.rgb;
    else if (Dbg < 2.5) dv = float3(code, region, 0.0);
    else if (Dbg < 3.5) dv = float3(saturate(CWear), saturate(CDirt), saturate(CLint));
    else if (Dbg < 4.5) dv = d.rgb;
    else if (Dbg < 5.5) dv = Con.rgb;
    else if (Dbg < 6.5) dv = n4.rgb;
    else if (Dbg < 7.5) dv = nW * 0.5 + 0.5;
    else if (Dbg < 8.5) dv = float3(CWear > 1.5 ? 1.0 : 0.0, CDirt > 1.5 ? 1.0 : 0.0, CLint > 1.5 ? 1.0 : 0.0);
    else dv = float3(CSeed, has, 0.0);
    c = dv; Fuzz = float3(0, 0, 0); Rough = 1.0; Spec = 0.0; ClothAmt = 0.0;
}
"""
CLOTH_CODE = r"""
// W9 MHCLOTH M_BRHC_Cloth (lean: ~160 instructions over the shared base). Isl: R = island texel density code (measured cm of
// garment per UV1 unit), G = fabric layer B weight, B = baked 3D grime / wear mottling (continuous across seams)
float code = Isl.r, region = Isl.g, mot = Isl.b;
float cmuv = exp2(4.0 + 5.0 * code);
float2 uvcm = UV * cmuv;
float2 gx = ddx(UV) * cmuv, gy = ddy(UV) * cmuv;
float2 off = frac(code * float2(37.13, 91.71)) * 16.0;
float4 dA = float4(0.5, 0.5, 0.5, 1.0), nA = float4(0.5, 0.5, 0.7, 0.5);
float4 dB = dA, nB = nA;
[branch] if (region < 0.999)
{
    float2 sA = 1.0 / TileA.xy; float2 u = uvcm * sA + off;
    dA = FAD.SampleGrad(FADSampler, u, gx * sA, gy * sA);
    nA = FAN.SampleGrad(FANSampler, u, gx * sA, gy * sA);
}
[branch] if (region > 0.001)
{
    float2 sB = 1.0 / TileB.xy; float2 u = uvcm * sB + off.yx;
    dB = FBD.SampleGrad(FBDSampler, u, gx * sB, gy * sB);
    nB = FBN.SampleGrad(FBNSampler, u, gx * sB, gy * sB);
}
float4 d = lerp(dA, dB, region);
float4 n4 = lerp(nA, nB, region);
float2 TL = lerp(TileA.zw, TileB.zw, region);        // detail amount, fabric normal strength
float4 SH = lerp(ShadeA, ShadeB, region);            // rough scale, rough bias, specular, cloth amount
float4 TH = lerp(ThreadA, ThreadB, region);
float4 LK = lerp(LookA, LookB, region);              // cavity darkening, wear, dirt, lint scales
float fz = lerp(FuzzA.a, FuzzB.a, region);
// per human (Custom Primitive Data; seed 0 = unset, e.g. severed pieces -> garment defaults)
float has = step(1e-4, CSeed);
float seed = lerp(0.37, CSeed, has);
float3 per = lerp(float3(0.35, 0.25, 0.4), float3(CWear, CDirt, CLint), has) * LK.yzw;
// colour: the garment's own low-passed colours / prints x the scanned fabric's weave-scale detail
float3 c = Mac.rgb * Tint.rgb;
c *= lerp(1.0, d.rgb * 2.0, TL.x) * lerp(1.0, d.a, 0.6);
float cav = Con.b * 2.0 - 1.0;
c *= 1.0 + min(cav, 0.0) * LK.x;
// wear on seam / fold ridges and the fabric's high points (dye fades toward the fibre colour), grime in cavities / mottling
float tw = abs(frac(mot * 1.7 + seed) * 2.0 - 1.0);
float wm = saturate((max(cav, 0.0) * 1.6 + (n4.a - 0.62) * 0.9) * per.x * (0.55 + 0.9 * tw));
float lc = dot(c, float3(0.3, 0.59, 0.11));
c = lerp(c, lc.xxx * 1.45 + 0.01, wm * 0.5);
float dm = saturate((lerp(mot, tw, 0.45) - 0.45) * 2.0 + max(-cav, 0.0) * 0.8) * per.y;
c *= lerp(float3(1, 1, 1), DirtCol.rgb, dm * DirtCol.a);
// lint / pilling: forms on the raised fibres (fabric height peaks), patchy (mottle), light fluff on dark cloth, dull pills on light
float pill = saturate((n4.a - 1.0 + 0.1 * per.z) * 20.0) * step(0.55, frac(mot * 7.0 + seed * 3.0));
c = lerp(c, max(c, 0.42), pill * 0.5);   // light fluff shows on dark cloth
// stitching thread (tonal or its own colour)
c = lerp(c, lerp(c * TH.rgb, TH.rgb * 0.75, TH.a), Con.a);
// normal: construction (seams, hems, folds, the garment's own normal map) + scanned fabric, in the UV1 tangent frame from screen
// derivatives (the mesh tangents follow UV0 = BLOOD's mask atlas), then into the vertex tangent frame
float2 nxy = (Con.rg * 2.0 - 1.0) * ConsStr + (n4.rg * 2.0 - 1.0) * TL.y;
float3 Nv = Parameters.TangentToWorld[2];
float3 dp1 = ddx(Pos), dp2 = ddy(Pos);
float2 du1 = ddx(UV), du2 = ddy(UV);
float sg = (du1.x * du2.y - du1.y * du2.x) < 0.0 ? -1.0 : 1.0;
float3 T1 = dp1 * du2.y - dp2 * du1.y;
float3 B1 = dp2 * du1.x - dp1 * du2.x;
float3 nW = (T1 * nxy.x + B1 * nxy.y) * (sg * rsqrt(max(0.5 * (dot(T1, T1) + dot(B1, B1)), 1e-30))) + Nv;   // conformal-ish UVs: one scale
Nrm = normalize(mul(Parameters.TangentToWorld, nW));
Rough = saturate(lerp(n4.b * SH.x + SH.y + dm * 0.06, 0.45, Con.a * 0.5));
Spec = SH.z;
// blood-soaked / wet fabric clumps -> its sheen goes (same blood amount as BLOOD's cloth layer)
float wet = saturate(smoothstep(0.22, 0.36, saturate(BM.r * 1.6 + BM.g * 0.8 + WM.b * 0.5 + BM.b * 0.5)) + Wet);
Fuzz = c * (1.5 * fz * (1.0 - 0.85 * wet));
ClothAmt = SH.w * (1.0 - 0.75 * wet);
@@DEBUG@@return c;
"""

CLOTH_CODE = CLOTH_CODE.replace("@@DEBUG@@", DEBUG_CODE if DEBUG else "")
POST_CODE = r"""
// W9 MHCLOTH: blood-soaked / wet fabric clumps -> its sheen (fuzz) goes; same blood amount BLOOD's cloth layer uses
float amt = saturate(BM.r * 1.6 + BM.g * 0.8 + WM.b * 0.5 + BM.b * 0.5);
float w = saturate(smoothstep(0.22, 0.36, amt) + Wet);
ClothOut = Cl * (1.0 - 0.75 * w);
return Fz * (1.0 - 0.85 * w);
"""


def build_master(path=ROOT + "/Materials/M_BRHC_Cloth", code=None, keep=True):
    code = code or CLOTH_CODE
    if eal.does_asset_exist(path):
        m = eal.load_asset(path); MEL.delete_all_material_expressions(m)
    else:
        m = AT.create_asset(path.rsplit("/", 1)[1], path.rsplit("/", 1)[0], unreal.Material, unreal.MaterialFactoryNew())
    sp = m.set_editor_property
    sp("shading_model", unreal.MaterialShadingModel.MSM_CLOTH)
    sp("blend_mode", unreal.BlendMode.BLEND_MASKED)
    sp("two_sided", True)
    sp("opacity_mask_clip_value", 0.3333)
    sp("used_with_skeletal_mesh", True)
    sp("used_with_morph_targets", True)
    black = eal.load_asset(BLACK)
    fab0d, fab0n = tex("T_BRHC_F_Jersey_D"), tex("T_BRHC_F_Jersey_N")
    uv0 = E(m, unreal.MaterialExpressionTextureCoordinate, -2600, 600); uv0.set_editor_property("coordinate_index", 0)
    uv1 = E(m, unreal.MaterialExpressionTextureCoordinate, -2600, -600); uv1.set_editor_property("coordinate_index", 1)
    pos = E(m, unreal.MaterialExpressionWorldPosition, -2600, -800)
    try:
        pos.set_editor_property("world_position_shader_offset", unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE)
    except Exception as e:
        W("camera-relative world position not set: %s" % e)
    mac = tsp(m, "MacroTex", tex("T_BRHC_casualsuit06_C"), ST.SAMPLERTYPE_COLOR, uv1, -2200, -900, "BRHC Garment")
    con = tsp(m, "ConstructionTex", tex("T_BRHC_casualsuit06_K"), ST.SAMPLERTYPE_LINEAR_COLOR, uv1, -2200, -650, "BRHC Garment")
    isl = tsp(m, "IslandTex", tex("T_BRHC_casualsuit06_I"), ST.SAMPLERTYPE_LINEAR_COLOR, uv1, -2200, -400, "BRHC Garment")
    fad = tobj(m, "FabricA_D", fab0d, -2200, -150); fan = tobj(m, "FabricA_N", fab0n, -2200, 0)
    fbd = tobj(m, "FabricB_D", fab0d, -2200, 150); fbn = tobj(m, "FabricB_N", fab0n, -2200, 300)
    P = {}
    y = -1600
    for name, val, grp in (("TileA", (26.4, 26.4, 0.8, 1.0), "BRHC Fabric"), ("TileB", (26.4, 26.4, 0.8, 1.0), "BRHC Fabric"),
                           ("ShadeA", (1.0, 0.0, 0.5, 0.8), "BRHC Fabric"), ("ShadeB", (1.0, 0.0, 0.5, 0.8), "BRHC Fabric"),
                           ("FuzzA", (1.4, 1.4, 1.4, 0.7), "BRHC Fabric"), ("FuzzB", (1.4, 1.4, 1.4, 0.7), "BRHC Fabric"),
                           ("ThreadA", (1, 1, 1, 0), "BRHC Garment"), ("ThreadB", (1, 1, 1, 0), "BRHC Garment"),
                           ("LookA", (0.35, 0.5, 0.5, 0.5), "BRHC Look"), ("LookB", (0.35, 0.5, 0.5, 0.5), "BRHC Look"),
                           ("Tint", (1, 1, 1, 1), "BRHC Garment"), ("DirtCol", (0.55, 0.5, 0.42, 1.0), "BRHC Look")):
        P[name] = vec(m, name, val, -1700, y, grp); y += 110
    P["ConsStr"] = scalar(m, "ConstructionStrength", 1.0, -1700, y, "BRHC Garment"); y += 90
    P["Dbg"] = scalar(m, "DebugView", 0.0, -1700, y, "BRHC Debug"); y += 90
    for i, n in enumerate(("CSeed", "CWear", "CDirt", "CLint")):
        P[n] = scalar(m, "PerHuman" + n[1:], 0.0, -1700, y, "BRHC PerHuman (CPD)", cpd=8 + i); y += 90
    c = custom(m, code, ["Pos", "UV", "Mac", "Con", "Isl", "FAD", "FAN", "FBD", "FBN", "TileA", "TileB", "ShadeA", "ShadeB", "FuzzA", "FuzzB",
                               "ThreadA", "ThreadB", "LookA", "LookB", "Tint", "DirtCol", "ConsStr", "Dbg", "CSeed", "CWear", "CDirt", "CLint", "WM", "BM", "Wet"],
               F3, -1100, 0, "BRHC cloth (W9 MHCLOTH)", [("Nrm", F3), ("Rough", F1), ("Spec", F1), ("Fuzz", F3), ("ClothAmt", F1)])
    bad = wire(c, [("Pos", pos, ""), ("UV", uv1, ""), ("Mac", mac, "RGBA"), ("Con", con, "RGBA"), ("Isl", isl, "RGBA"),
                   ("FAD", fad, ""), ("FAN", fan, ""), ("FBD", fbd, ""), ("FBN", fbn, "")] +
               [(n, P[n], "RGBA") for n in ("TileA", "TileB", "ShadeA", "ShadeB", "FuzzA", "FuzzB", "ThreadA", "ThreadB", "LookA", "LookB", "Tint", "DirtCol")] +
               [("ConsStr", P["ConsStr"], ""), ("Dbg", P["Dbg"], "")] + [(n, P[n], "") for n in ("CSeed", "CWear", "CDirt", "CLint")])
    # BLOOD: masks in UV0 (render targets bound by BRBloodComponent), same parameter names / groups as M_BRH_Cloth
    wm = tsp(m, "WoundMask", black, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1100, 700, "Damage")
    bm = tsp(m, "BloodMask", black, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1100, 960, "Damage")
    wet = scalar(m, "Wetness", 0.0, -1100, 1220, "Damage")
    scalar(m, "IsCloth", 1.0, -1100, 1300, "Damage")
    scalar(m, "BloodT0", 0.0, -1100, 1380, "Damage")
    bad += wire(c, [("WM", wm, "RGBA"), ("BM", bm, "RGBA"), ("Wet", wet, "")])
    fc = E(m, unreal.MaterialExpressionMaterialFunctionCall, -500, 0)
    fc.set_editor_property("material_function", eal.load_asset(MF_CLOTH))
    bad += wire(fc, [("BaseColor", c, ""), ("Normal", c, "Nrm"), ("Roughness", c, "Rough"), ("Specular", c, "Spec"),
                     ("WoundMask", wm, "RGBA"), ("BloodMask", bm, "RGBA"), ("Wetness", wet, ""), ("UV0", uv0, "")])
    # SLICE clip planes (same contract as ue_scripts/slice/clip_masters.py: keep while dot(worldPos, n) + d >= 0 for A, B, C)
    wp = E(m, unreal.MaterialExpressionWorldPosition, -1100, 1600)
    one = E(m, unreal.MaterialExpressionConstant, -1100, 1760); one.set_editor_property("r", 1.0)
    app = E(m, unreal.MaterialExpressionAppendVector, -900, 1650)
    MEL.connect_material_expressions(wp, "", app, "A"); MEL.connect_material_expressions(one, "", app, "B")
    keep = None
    for i, nm in enumerate(["SlicePlaneA", "SlicePlaneB", "SlicePlaneC"]):
        vp = vec(m, nm, (0, 0, 0, 1), -1100, 1900 + i * 200, "Slice")
        pa = E(m, unreal.MaterialExpressionAppendVector, -900, 1900 + i * 200)
        MEL.connect_material_expressions(vp, "RGB", pa, "A"); MEL.connect_material_expressions(vp, "A", pa, "B")
        dt = E(m, unreal.MaterialExpressionDotProduct, -700, 1800 + i * 200)
        MEL.connect_material_expressions(app, "", dt, "A"); MEL.connect_material_expressions(pa, "", dt, "B")
        if keep is None:
            keep = dt
        else:
            mn = E(m, unreal.MaterialExpressionMin, -500, 1800 + i * 200)
            MEL.connect_material_expressions(keep, "", mn, "A"); MEL.connect_material_expressions(dt, "", mn, "B")
            keep = mn
    one2 = E(m, unreal.MaterialExpressionConstant, -500, 2500); one2.set_editor_property("r", 1.0)
    zero = E(m, unreal.MaterialExpressionConstant, -500, 2560); zero.set_editor_property("r", 0.0)
    iff = E(m, unreal.MaterialExpressionIf, -300, 2300)
    for pin, src in (("A", keep), ("B", zero), ("A > B", one2), ("A == B", one2), ("A < B", zero)):
        MEL.connect_material_expressions(src, "", iff, pin)
    mul = E(m, unreal.MaterialExpressionMultiply, -100, 1300)
    MEL.connect_material_expressions(fc, "OpacityMask", mul, "A"); MEL.connect_material_expressions(iff, "", mul, "B")
    # outputs through MakeMaterialAttributes: its ClearCoat pin is CustomData0 = the Cloth amount of the Cloth shading model
    # (MP_CUSTOM_DATA0 is not exposed to Python in 5.8)
    sp("use_material_attributes", True)
    mma = E(m, unreal.MaterialExpressionMakeMaterialAttributes, 200, 0)
    bad += wire(mma, [("BaseColor", fc, "BaseColor"), ("Normal", fc, "Normal"), ("Roughness", fc, "Roughness"), ("Specular", fc, "Specular"),
                      ("SubsurfaceColor", c, "Fuzz"), ("ClearCoat", c, "ClothAmt"), ("OpacityMask", mul, "")])
    if not MEL.connect_material_property(mma, "", MP.MP_MATERIAL_ATTRIBUTES):
        W("PROPERTY WIRE FAILED MaterialAttributes"); bad += 1
    MEL.recompile_material(m)
    if keep:
        save(m)
    L("master %s built, wiring failures %d" % (path, bad))
    try:
        st = MEL.get_statistics(m)
        L("master stats: PS instr %s, VS instr %s, PS samples %s, VS samples %s, interpolators %s" % (
            st.num_pixel_shader_instructions, st.num_vertex_shader_instructions, st.num_pixel_texture_samples, st.num_vertex_texture_samples,
            st.num_interpolator_scalars))
    except Exception as e:
        W("stats: %s" % e)
    return m


DETAIL = {"Denim": 1.0, "Jersey": 0.85, "Pique": 0.75, "Canvas": 0.9, "WoolRib": 1.0, "Suiting": 0.85, "Leather": 0.7, "LeatherWorn": 0.7, "Suede": 0.85, "Rubber": 0.5}
NSTR = {"Denim": 1.0, "Jersey": 0.9, "Pique": 0.55, "Canvas": 1.0, "WoolRib": 1.1, "Suiting": 0.8, "Leather": 0.8, "LeatherWorn": 1.0, "Suede": 0.6, "Rubber": 0.6}
LOOK = {"Denim": (0.35, 1.0, 0.8, 0.3), "Jersey": (0.3, 0.4, 0.4, 1.0), "Pique": (0.3, 0.4, 0.45, 0.8), "Canvas": (0.35, 0.8, 1.0, 0.5),
        "WoolRib": (0.4, 0.3, 0.5, 1.4), "Suiting": (0.3, 0.4, 0.5, 1.0), "Leather": (0.35, 0.6, 0.7, 0.0), "LeatherWorn": (0.4, 0.8, 1.0, 0.0),
        "Suede": (0.35, 0.6, 0.9, 0.3), "Rubber": (0.4, 0.3, 1.4, 0.0)}


def make_mi(variant, slot, spec):
    g = spec["garment"]; gi = GAR[g]; lay = gi["layers"]
    la, lb = lay[0], lay[-1]
    path = "%s/%s/MI_BRHC_%s_%s" % (ROOT, variant, variant, slot)
    d, n = path.rsplit("/", 1)
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(n, d, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, eal.load_asset(ROOT + "/Materials/M_BRHC_Cloth"))
    MEL.clear_all_material_instance_parameters(mi)
    T = lambda k, t: MEL.set_material_instance_texture_parameter_value(mi, k, t)
    V = lambda k, v: MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    S = lambda k, v: MEL.set_material_instance_scalar_parameter_value(mi, k, v)
    tinted = eal.does_asset_exist("%s/Garments/%s_%s/T_BRHC_%s_%s_C" % (ROOT, g, variant, g, variant))
    T("MacroTex", tex("T_BRHC_%s_%s_C" % (g, variant)) if tinted else tex("T_BRHC_%s_C" % g))
    T("ConstructionTex", tex("T_BRHC_%s_K" % g)); T("IslandTex", tex("T_BRHC_%s_I" % g))
    T("FabricA_D", tex("T_BRHC_F_%s_D" % la)); T("FabricA_N", tex("T_BRHC_F_%s_N" % la))
    T("FabricB_D", tex("T_BRHC_F_%s_D" % lb)); T("FabricB_N", tex("T_BRHC_F_%s_N" % lb))
    ov = spec.get("overrides", {})
    for key, fab in (("A", la), ("B", lb)):
        f = FAB[fab]
        V("Tile" + key, (f["tile_cm"][0], f["tile_cm"][1], ov.get("detail" + key, DETAIL[fab]), ov.get("normal" + key, NSTR[fab])))
        V("Shade" + key, (ov.get("roughScale" + key, 1.0), ov.get("roughBias" + key, 0.0), f["specular"], f["cloth"]))
        V("Fuzz" + key, (1.5, 1.5, 1.5, f["fuzz"]))
        th = gi["thread"][0 if key == "A" else -1]
        V("Thread" + key, tuple(ov.get("thread" + key, th)))
        V("Look" + key, tuple(ov.get("look" + key, LOOK[fab])))
    mi_today = TODAY["variants"].get(variant, {}).get(slot, {}).get("mi", {})
    tint = (mi_today.get("vectors") or {}).get("Tint", [1, 1, 1, 1])
    V("Tint", (1, 1, 1, 1) if tinted else tuple(tint))   # today's Tint / Recolor are baked into the tinted macro (tint_macros.py)
    MEL.update_material_instance(mi)
    save(mi)
    return path


if "material" in TOK:
    build_master()
if "costexp" in TOK:
    import re
    V = {"full": CLOTH_CODE}
    V["no_frame"] = CLOTH_CODE.replace("Nrm = normalize(mul(Parameters.TangentToWorld, nW));", "Nrm = nT;")
    a = CLOTH_CODE.index("// lint / pills"); b = CLOTH_CODE.index("// stitching thread")
    V["no_lint"] = CLOTH_CODE[:a] + CLOTH_CODE[b:]
    a2 = CLOTH_CODE.index("// wear: abrasion"); b2 = CLOTH_CODE.index("// lint / pills")
    V["no_wear_dirt"] = CLOTH_CODE[:a2] + "float wm = 0.0, dm = 0.0;\n" + CLOTH_CODE[b2:]
    V["no_fabB"] = CLOTH_CODE.replace("[branch] if (region > 0.001)", "[branch] if (region > 9.0)")
    V["minimal"] = "Nrm = float3(0,0,1); Rough = 0.5; Spec = 0.5; Fuzz = Mac.rgb; ClothAmt = 1.0; return Mac.rgb * Con.b + Isl.r;"
    for k, code in V.items():
        mm = build_master(ROOT + "/_tmp/M_BRHC_Exp_" + k, code, keep=False)
        st = MEL.get_statistics(mm)
        L("COST %-14s PS instr %s samples %s" % (k, st.num_pixel_shader_instructions, st.num_pixel_texture_samples))
        eal.delete_asset(ROOT + "/_tmp/M_BRHC_Exp_" + k)
mis = {}
if TOK & {"material", "mis"}:
    for v, slots in PLAN["variants"].items():
        for slot, spec in slots.items():
            mis.setdefault(v, {})[slot] = make_mi(v, slot, spec)
    json.dump(mis, open(os.path.join(SCR, "built_mis.json"), "w"), indent=1)
    L("MIs built: %d (%.0f s)" % (sum(len(x) for x in mis.values()), time.time() - T0))
L("done %.0f s" % (time.time() - T0))
