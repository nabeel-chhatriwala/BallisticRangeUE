# HUMANASSET: import the generated humans into /Game/BRHuman/** (NEW content only) on the HUMANASSET shadow.
#   ~/.../ue_scripts/human/hu.sh gpu import_humans.py 3600      (gpu: material shader compile + thumbnails; py works too)
# Reads ue_assets_human2/<id>/{manifest.json, physics.json, *.fbx, *.exr}, ue_assets_human2/tex/*, variants listed in
# ue_scripts/human/import_list.txt (one id per line; default: every folder with a manifest).
# Creates: master materials /Game/BRHuman/Materials/M_BRH_*, SP_BRH_Skin, shared textures /Game/BRHuman/Textures/**,
# skeleton /Game/BRHuman/Skeleton/SK_BRHuman (compatible with SK_Mannequin), per variant /Game/BRHuman/<id>/:
# SKM_BRH_<id>_<section> (torso = leader), Caps/SKM_BRH_<id>_cap_<joint>, Sev/SKM_BRH_<id>_<section>_sev,
# Materials/MI_BRH_<id>_<slot>, Textures/T_BRH_<id>_Pos{Skin,Cloth}, PA_BRH_<id>.
import unreal, json, os, glob, time
L = unreal.log
W = unreal.log_warning
MEL = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
MP = unreal.MaterialProperty
SRC = r"C:\Users\confido_employee\ue_assets_human2"
ROOT = "/Game/BRHuman2"
SKROOT = "/Game/BRHuman"   # shared skeleton lives in the old folder (never re-created)
OLD = "/Game/BRHuman"
SCRIPTS = r"C:\Users\confido_employee\ue_scripts\human2"
T0 = time.time()
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX false")
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.PNG false")
unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.EXR false")


def log(s):
    L("HUMANASSET %6.1fs %s" % (time.time() - T0, s))


def save(a):
    eal.save_loaded_asset(a, False)


# ------------------------------------------------------------------------------------------------ textures
def import_texture(path, dest_dir, kind):
    name = os.path.splitext(os.path.basename(path))[0]
    ap = dest_dir + "/" + name
    if eal.does_asset_exist(ap) and kind != "force":
        t = eal.load_asset(ap)
    else:
        task = unreal.AssetImportTask()
        task.filename = path; task.destination_path = dest_dir; task.destination_name = name
        task.automated = True; task.replace_existing = True; task.save = False
        AT.import_asset_tasks([task])
        t = eal.load_asset(ap)
    if t is None:
        W("HUMANASSET texture import failed %s" % path)
        return None
    if kind == "normal":
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property("srgb", False)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_NORMAL_MAP)
    elif kind == "mask":
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        t.set_editor_property("srgb", False)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER_SPECULAR)
    elif kind == "linear":
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property("srgb", False)
    elif kind == "position":
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_HDR)
        t.set_editor_property("srgb", False)
        t.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        t.set_editor_property("filter", unreal.TextureFilter.TF_NEAREST)
        t.set_editor_property("never_stream", True)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_16_BIT_DATA)
    else:
        # explicit: UE's import heuristic flags mostly-blue images (e.g. blue denim overalls) as normal maps -> BC5 drops blue
        t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property("srgb", True)
        t.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_CHARACTER)
    save(t)
    return t


def tex_kind(fname):
    f = fname.upper()
    if f.endswith("_L.PNG"):
        return "linear"
    if f.endswith("_M.PNG"):
        return "mask"
    if f.endswith("_C.PNG"):
        return "color"
    if f.endswith("_N.PNG") or "_N." in f:
        return "normal"
    if "_S." in f or "_AO." in f or "_A." in f:
        return "mask"
    return "color"


# ------------------------------------------------------------------------------------------------ materials
def E(m, cls, x, y):
    return MEL.create_material_expression(m, cls, x, y)


def scalar(m, name, val, x, y, group="BRHuman"):
    e = E(m, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", val); e.set_editor_property("group", group)
    return e


def vec(m, name, val, x, y, group="BRHuman"):
    e = E(m, unreal.MaterialExpressionVectorParameter, x, y)
    e.set_editor_property("parameter_name", name); e.set_editor_property("default_value", unreal.LinearColor(*val)); e.set_editor_property("group", group)
    return e


def tsp(m, name, tex, stype, uv, x, y, group="BRHuman"):
    e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("texture", tex)
    e.set_editor_property("sampler_type", stype)
    e.set_editor_property("group", group)
    if uv is not None:
        MEL.connect_material_expressions(uv, "", e, "UVs")
    return e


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


def wire(m, node, pairs):
    bad = 0
    for name, src, out in pairs:
        if not MEL.connect_material_expressions(src, out, node, name):
            W("HUMANASSET WIRE FAILED %s.%s -> %s" % (src.get_name(), out, name))
            bad += 1
    return bad


MF_SKIN = OLD + "/Blood/MF_BRB_SkinLayers"   # BLOOD-owned layered wound / blood functions (used when they exist)
MF_CLOTH = OLD + "/Blood/MF_BRB_ClothLayers"


def mf_call(m, path, x, y):
    if not eal.does_asset_exist(path):
        return None
    fc = E(m, unreal.MaterialExpressionMaterialFunctionCall, x, y)
    fc.set_editor_property("material_function", eal.load_asset(path))
    return fc


def zero4(m, x, y):
    z = E(m, unreal.MaterialExpressionConstant4Vector, x, y)
    z.set_editor_property("constant", unreal.LinearColor(0, 0, 0, 0))
    return z


def outp(m, src, out, prop):
    if not MEL.connect_material_property(src, out, prop):
        W("HUMANASSET PROPERTY WIRE FAILED %s.%s -> %s" % (src.get_name(), out, prop))
        return 1
    return 0


def new_material(path):
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
        return m
    d, n = path.rsplit("/", 1)
    return AT.create_asset(n, d, unreal.Material, unreal.MaterialFactoryNew())


F1, F3, F4 = unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT3, unreal.CustomMaterialOutputType.CMOT_FLOAT4
ST = unreal.MaterialSamplerType
BLACK = WHITE = WHITEM = None  # set in main() from T_BRH_Default*: masks need LINEAR (non-sRGB) defaults
BLACK0 = eal.load_asset("/Engine/EngineResources/Black")
WHITE0 = eal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
FLATN = None  # set in main() from the shared T_BRH_FlatNormal_N (no flat-normal texture in /Engine is stable across versions)
GREY = eal.load_asset("/Engine/EngineMaterials/DefaultDiffuse")


def uvc(m, idx, x, y):
    u = E(m, unreal.MaterialExpressionTextureCoordinate, x, y)
    u.set_editor_property("coordinate_index", idx)
    return u


def mask_params(m, uv0, x, y):
    # WoundMask / BloodMask: render targets owned by WOUND / BLOOD at runtime (UV0 space); default black = no effect
    wm = tsp(m, "WoundMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, x, y, "Damage")
    bm = tsp(m, "BloodMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, x, y + 260, "Damage")
    wet = scalar(m, "Wetness", 0.0, x, y + 520, "Damage")
    return wm, bm, wet


SKIN_CODE = r"""
float3 c = Base * Tint;
float wound = saturate(WM.r);
float bruise = saturate(WM.g);
float blood = saturate(max(BM.r, BM.b));
// LOOK wave 5: two pore scales (tilings 120 / 37, non-integer ratio hides the repeat), cavity darkening, roughness
// variation, low-frequency redness / mottling (real skin is never a flat colour)
float cav = lerp(1.0, Msk.r * Msk2.r, PoreStr);
float mot = (Msk.b - 0.5) * 0.6 + (Msk2.b - 0.5) * 1.0;
c *= lerp(0.90, 1.0, cav);
c *= 1.0 + mot * MottleStr;
c = lerp(c, c * float3(0.55, 0.38, 0.48), bruise * 0.6);
c = lerp(c, WoundCol, wound);
c = lerp(c, BloodCol, blood * 0.85);
float3 n1 = float3(Nrm.xy * NrmStr, Nrm.z);
float2 dxy = (Det.xy + Det2.xy * 0.7) * DetStr * (1 - wound);
Normal = normalize(float3(n1.xy + dxy, n1.z));
float wet = saturate(Wet + blood * 0.8 + wound * 0.6);
float r = Rough * (0.88 + 0.24 * Msk.g * Msk2.g * 2.0) + (1.0 - cav) * 0.18;
r = r * lerp(1.0, 1.35 - Spec.r * 0.7, SpecUse);
Roughness = lerp(saturate(r), 0.12, wet);
Specular = lerp(0.32, 0.55, wet);
SssAmt = 1.0 - wound * 0.7;
return c;
"""


def build_skin_material(sp, use_mf=True):
    m = new_material(ROOT + "/Materials/M_BRH_Skin")
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE_PROFILE)
    m.set_editor_property("subsurface_profile", sp)
    m.set_editor_property("used_with_skeletal_mesh", True)
    uv0 = uvc(m, 0, -1800, 0)
    dt = scalar(m, "DetailTiling", 120.0, -1800, 200)
    mul = E(m, unreal.MaterialExpressionMultiply, -1600, 200); wire(m, mul, [("A", uv0, ""), ("B", dt, "")])
    base = tsp(m, "BaseColorTex", GREY, ST.SAMPLERTYPE_COLOR, uv0, -1400, -400)
    nrm = tsp(m, "NormalTex", FLATN, ST.SAMPLERTYPE_NORMAL, uv0, -1400, -140)
    spec = tsp(m, "SpecTex", WHITEM, ST.SAMPLERTYPE_MASKS, uv0, -1400, 120)
    def tobj(name, tex, stype, y):
        o = E(m, unreal.MaterialExpressionTextureObjectParameter, -1700, y)
        o.set_editor_property("parameter_name", name); o.set_editor_property("texture", tex)
        o.set_editor_property("sampler_type", stype)
        return o
    def samp(obj, uvn, stype, x, y):
        t = E(m, unreal.MaterialExpressionTextureSample, x, y)
        t.set_editor_property("sampler_type", stype)
        if not MEL.connect_material_expressions(obj, "", t, "Tex"):
            MEL.connect_material_expressions(obj, "", t, "TextureObject")
        MEL.connect_material_expressions(uvn, "", t, "UVs")
        return t
    dt2 = scalar(m, "DetailTiling2", 37.0, -1800, 260)
    mul2 = E(m, unreal.MaterialExpressionMultiply, -1600, 260); wire(m, mul2, [("A", uv0, ""), ("B", dt2, "")])
    dno = tobj("DetailNormalTex", FLATN, ST.SAMPLERTYPE_NORMAL, 1500)
    dmo = tobj("DetailMaskTex", WHITEM, ST.SAMPLERTYPE_MASKS, 1700)
    det = samp(dno, mul, ST.SAMPLERTYPE_NORMAL, -1400, 380)
    det2 = samp(dno, mul2, ST.SAMPLERTYPE_NORMAL, -1400, 520)
    mskt = samp(dmo, mul, ST.SAMPLERTYPE_MASKS, -1400, 700)
    msk2 = samp(dmo, mul2, ST.SAMPLERTYPE_MASKS, -1400, 900)
    pores = scalar(m, "PoreStrength", 0.6, -1000, 100)
    mott = scalar(m, "MottleStrength", 0.08, -1000, 200)
    fc = mf_call(m, MF_SKIN, -200, 0) if use_mf else None
    if fc is not None:
        # WoundMask as ONE texture-object parameter: sampled for the mask input and passed as WoundMaskTex (parallax)
        wmo = E(m, unreal.MaterialExpressionTextureObjectParameter, -1400, 640)
        wmo.set_editor_property("parameter_name", "WoundMask"); wmo.set_editor_property("texture", BLACK)
        wmo.set_editor_property("sampler_type", ST.SAMPLERTYPE_LINEAR_COLOR); wmo.set_editor_property("group", "Damage")
        wm = E(m, unreal.MaterialExpressionTextureSample, -1150, 640)
        wm.set_editor_property("sampler_type", ST.SAMPLERTYPE_LINEAR_COLOR)
        if not MEL.connect_material_expressions(wmo, "", wm, "Tex"):
            MEL.connect_material_expressions(wmo, "", wm, "TextureObject")
        MEL.connect_material_expressions(uv0, "", wm, "UVs")
        bm = tsp(m, "BloodMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 900, "Damage")
        wet = scalar(m, "Wetness", 0.0, -1400, 1160, "Damage")
    else:
        wm, bm, wet = mask_params(m, uv0, -1400, 640)
    tint = vec(m, "Tint", (1, 1, 1, 1), -1000, -600)
    rough = scalar(m, "Roughness", 0.52, -1000, -500)
    dets = scalar(m, "DetailStrength", 0.55, -1000, -400)
    nrms = scalar(m, "NormalStrength", 1.0, -1000, -300)
    spu = scalar(m, "SpecFromMap", 0.0, -1000, -200)
    wc = vec(m, "WoundColor", (0.16, 0.012, 0.01, 1), -1000, -100, "Damage")
    bc = vec(m, "BloodColor", (0.12, 0.005, 0.004, 1), -1000, 0, "Damage")
    c = custom(m, SKIN_CODE, ["Base", "Nrm", "Det", "Spec", "WM", "BM", "Tint", "Wet", "Rough", "DetStr", "NrmStr", "SpecUse", "WoundCol", "BloodCol", "Det2", "Msk", "Msk2", "PoreStr", "MottleStr"],
               F3, -500, 0, "BRH skin composite", [("Normal", F3), ("Roughness", F1), ("Specular", F1), ("SssAmt", F1)])
    z = zero4(m, -800, 300) if fc is not None else None
    bad = wire(m, c, [("Base", base, "RGB"), ("Nrm", nrm, "RGB"), ("Det", det, "RGB"), ("Spec", spec, "RGB"),
                      ("WM", z if z else wm, "" if z else "RGBA"), ("BM", z if z else bm, "" if z else "RGBA"),
                      ("Tint", tint, ""), ("Wet", wet, ""), ("Rough", rough, ""), ("DetStr", dets, ""), ("NrmStr", nrms, ""), ("SpecUse", spu, ""),
                      ("WoundCol", wc, ""), ("BloodCol", bc, ""),
                      ("Det2", det2, "RGB"), ("Msk", mskt, "RGB"), ("Msk2", msk2, "RGB"), ("PoreStr", pores, ""), ("MottleStr", mott, "")])
    if fc is not None:
        bad += wire(m, fc, [("BaseColor", c, ""), ("Normal", c, "Normal"), ("Roughness", c, "Roughness"), ("Specular", c, "Specular"),
                            ("WoundMask", wm, "RGBA"), ("BloodMask", bm, "RGBA"), ("Wetness", wet, ""), ("UV0", uv0, ""), ("WoundMaskTex", wmo, "")])
        sss = E(m, unreal.MaterialExpressionMultiply, 100, 300)
        bad += wire(m, sss, [("A", c, "SssAmt"), ("B", fc, "SssOpacity")])
        for out, prop in (("BaseColor", MP.MP_BASE_COLOR), ("Normal", MP.MP_NORMAL), ("Roughness", MP.MP_ROUGHNESS), ("Specular", MP.MP_SPECULAR)):
            bad += outp(m, fc, out, prop)
        bad += outp(m, sss, "", MP.MP_OPACITY)
        pdo = getattr(MP, "MP_PIXEL_DEPTH_OFFSET", None)
        if pdo is not None:
            outp(m, fc, "PixelDepthOffset", pdo)
        elif hasattr(unreal.BRHumanAssetLib, "connect_pixel_depth_offset"):
            log("skin: " + unreal.BRHumanAssetLib.connect_pixel_depth_offset(m, fc, "PixelDepthOffset"))
        else:
            try:  # MaterialProperty has no PDO entry in 5.8 Python: set the material input struct directly
                inp = m.get_editor_property("pixel_depth_offset")
                inp.set_editor_property("expression", fc)
                outs = [o.get_editor_property("output_name") for o in fc.get_editor_property("outputs")] if hasattr(fc, "get_editor_property") else []
                inp.set_editor_property("output_index", [str(o) for o in outs].index("PixelDepthOffset") if "PixelDepthOffset" in [str(o) for o in outs] else 5)
                m.set_editor_property("pixel_depth_offset", inp)
                log("skin: PixelDepthOffset wired through the material input struct")
            except Exception as e:
                W("HUMANASSET skin: Pixel Depth Offset not wired (%s) - BLOOD: PDO stays 0" % e)
        if bad:
            W("HUMANASSET skin: MF_BRB_SkinLayers wiring failed (%d) - placeholder mask logic instead" % bad)
            return build_skin_material(sp, use_mf=False)
        log("M_BRH_Skin uses %s" % MF_SKIN)
    else:
        MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
        MEL.connect_material_property(c, "Normal", MP.MP_NORMAL)
        MEL.connect_material_property(c, "Roughness", MP.MP_ROUGHNESS)
        MEL.connect_material_property(c, "Specular", MP.MP_SPECULAR)
        MEL.connect_material_property(c, "SssAmt", MP.MP_OPACITY)
    MEL.recompile_material(m); save(m)
    return m


CLOTH_CODE = r"""
float3 b = Base;
float lum = dot(b, float3(0.3, 0.59, 0.11));
float3 c = lerp(b * Tint, lum * Tint * 2.2, Recolor) * lerp(1.0, AO.r, AOStr);
// LOOK wave 5: fabric micro-structure (thread cavity, tone + roughness variation) at two non-integer tilings
float cav = lerp(1.0, FM.r * FM2.r, FabAO);
c *= lerp(0.8, 1.0, cav) * (1.0 + (FM.b + FM2.b - 1.0) * 0.12);
float hole = saturate(WM.r);
float fray = smoothstep(0.15, 0.5, hole);
float soak = saturate(max(BM.r, BM.b));
c = lerp(c, c * 0.45, fray * 0.8);
c = lerp(c, c * float3(0.32, 0.05, 0.05) + BloodCol * 0.4, soak * 0.9);
float wet = saturate(Wet + soak);
Roughness = lerp(saturate(Rough * (0.85 + 0.3 * FM.g * FM2.g * 2.0)), Rough * 0.55, wet);
Normal = normalize(float3(Nrm.xy * NrmStr + (FN.xy + FN2.xy * 0.6) * FabStr, Nrm.z));
OpacityMask = 1.0 - step(HoleClip, hole);
return c;
"""


def fabric_kind(slot):
    sl = slot.lower()
    if any(k in sl for k in ("shoe", "boot")):
        return "Leather"
    if any(k in sl for k in ("sweater", "tshirt", "polo")):
        return "Knit"
    return "Weave"


def build_cloth_material(use_mf=True):
    m = new_material(ROOT + "/Materials/M_BRH_Cloth")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("two_sided", True)
    m.set_editor_property("used_with_skeletal_mesh", True)
    uv0 = uvc(m, 0, -1800, 0); uv1 = uvc(m, 1, -1800, -300)
    base = tsp(m, "BaseColorTex", GREY, ST.SAMPLERTYPE_COLOR, uv1, -1400, -400)
    nrm = tsp(m, "NormalTex", FLATN, ST.SAMPLERTYPE_NORMAL, uv1, -1400, -140)
    ao = tsp(m, "AOTex", WHITEM, ST.SAMPLERTYPE_MASKS, uv1, -1400, 120)
    wm, bm, wet = mask_params(m, uv0, -1400, 400)
    def tobj(name, tex, stype, y):
        o = E(m, unreal.MaterialExpressionTextureObjectParameter, -1700, y)
        o.set_editor_property("parameter_name", name); o.set_editor_property("texture", tex); o.set_editor_property("sampler_type", stype)
        return o
    def samp(obj, uvn, stype, x, y):
        t = E(m, unreal.MaterialExpressionTextureSample, x, y); t.set_editor_property("sampler_type", stype)
        if not MEL.connect_material_expressions(obj, "", t, "Tex"):
            MEL.connect_material_expressions(obj, "", t, "TextureObject")
        MEL.connect_material_expressions(uvn, "", t, "UVs")
        return t
    ft = scalar(m, "FabricTiling", 45.0, -1800, -600); ft2 = scalar(m, "FabricTiling2", 13.0, -1800, -700)
    fm1 = E(m, unreal.MaterialExpressionMultiply, -1600, -600); wire(m, fm1, [("A", uv1, ""), ("B", ft, "")])
    fm2 = E(m, unreal.MaterialExpressionMultiply, -1600, -700); wire(m, fm2, [("A", uv1, ""), ("B", ft2, "")])
    fno = tobj("FabricNormalTex", FLATN, ST.SAMPLERTYPE_NORMAL, 1500); fmo = tobj("FabricMaskTex", WHITEM, ST.SAMPLERTYPE_MASKS, 1700)
    fn1 = samp(fno, fm1, ST.SAMPLERTYPE_NORMAL, -1400, 1000); fn2 = samp(fno, fm2, ST.SAMPLERTYPE_NORMAL, -1400, 1150)
    fa1 = samp(fmo, fm1, ST.SAMPLERTYPE_MASKS, -1400, 1300); fa2 = samp(fmo, fm2, ST.SAMPLERTYPE_MASKS, -1400, 1450)
    fstr = scalar(m, "FabricStrength", 0.55, -1000, -800); fao = scalar(m, "FabricAO", 0.35, -1000, -900)
    tint = vec(m, "Tint", (1, 1, 1, 1), -1000, -600)
    rec = scalar(m, "Recolor", 0.0, -1000, -500)
    rough = scalar(m, "Roughness", 0.85, -1000, -400)
    nrms = scalar(m, "NormalStrength", 1.0, -1000, -300)
    aos = scalar(m, "AOStrength", 0.8, -1000, -200)
    clip = scalar(m, "HoleClip", 0.5, -1000, -100, "Damage")
    bc = vec(m, "BloodColor", (0.12, 0.005, 0.004, 1), -1000, 0, "Damage")
    fc = mf_call(m, MF_CLOTH, -200, 0) if use_mf else None
    z = zero4(m, -800, 300) if fc is not None else None
    c = custom(m, CLOTH_CODE, ["Base", "Nrm", "AO", "WM", "BM", "Tint", "Recolor", "Rough", "NrmStr", "AOStr", "Wet", "HoleClip", "BloodCol", "FN", "FN2", "FM", "FM2", "FabStr", "FabAO"], F3, -500, 0,
               "BRH cloth composite", [("Normal", F3), ("Roughness", F1), ("OpacityMask", F1)])
    bad = wire(m, c, [("Base", base, "RGB"), ("Nrm", nrm, "RGB"), ("AO", ao, "RGB"), ("WM", z if z else wm, "" if z else "RGBA"),
                      ("BM", z if z else bm, "" if z else "RGBA"), ("Tint", tint, ""), ("Recolor", rec, ""), ("Rough", rough, ""), ("NrmStr", nrms, ""),
                      ("AOStr", aos, ""), ("Wet", wet, ""), ("HoleClip", clip, ""), ("BloodCol", bc, ""),
                      ("FN", fn1, "RGB"), ("FN2", fn2, "RGB"), ("FM", fa1, "RGB"), ("FM2", fa2, "RGB"), ("FabStr", fstr, ""), ("FabAO", fao, "")])
    if fc is not None:
        sp_ = scalar(m, "Specular", 0.4, -500, 300)
        bad += wire(m, fc, [("BaseColor", c, ""), ("Normal", c, "Normal"), ("Roughness", c, "Roughness"), ("Specular", sp_, ""),
                            ("WoundMask", wm, "RGBA"), ("BloodMask", bm, "RGBA"), ("Wetness", wet, ""), ("UV0", uv0, "")])
        for out, prop in (("BaseColor", MP.MP_BASE_COLOR), ("Normal", MP.MP_NORMAL), ("Roughness", MP.MP_ROUGHNESS), ("Specular", MP.MP_SPECULAR),
                          ("OpacityMask", MP.MP_OPACITY_MASK)):
            bad += outp(m, fc, out, prop)
        if bad:
            W("HUMANASSET cloth: MF_BRB_ClothLayers wiring failed (%d) - placeholder mask logic instead" % bad)
            return build_cloth_material(use_mf=False)
        log("M_BRH_Cloth uses %s" % MF_CLOTH)
    else:
        MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
        MEL.connect_material_property(c, "Normal", MP.MP_NORMAL)
        MEL.connect_material_property(c, "Roughness", MP.MP_ROUGHNESS)
        MEL.connect_material_property(c, "OpacityMask", MP.MP_OPACITY_MASK)
    MEL.recompile_material(m); save(m)
    return m


CARD_CODE = r"""
float lum = dot(Base.rgb, float3(0.3, 0.59, 0.11));
float3 c = lerp(Base.rgb * Tint, lum * Tint * 1.25, Recolor);
float blood = saturate(max(BM.r, BM.b));
c = lerp(c, c * float3(0.3, 0.04, 0.04), blood * 0.8);
OpacityMask = Base.a;
Roughness = lerp(Rough, 0.2, saturate(Wet + blood));
return c;
"""


def build_card_material(path, rough_default, two_sided=True, spec=0.22):
    # hair cards / eyebrows / eyelashes: masked (alpha from the diffuse texture), two-sided, BloodMask darkens
    m = new_material(path)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    m.set_editor_property("two_sided", two_sided)
    m.set_editor_property("dithered_lod_transition", False)
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("opacity_mask_clip_value", 0.35)
    if path.endswith("M_BRH_Hair"):
        m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)   # light scatters through the cards
    uv0 = uvc(m, 0, -1800, 0); uv1 = uvc(m, 1, -1800, -300)
    base = tsp(m, "BaseColorTex", WHITE, ST.SAMPLERTYPE_COLOR, uv1, -1400, -400)
    nrm = tsp(m, "NormalTex", FLATN, ST.SAMPLERTYPE_NORMAL, uv1, -1400, -140)
    bm = tsp(m, "BloodMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 120, "Damage")
    wm = tsp(m, "WoundMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 380, "Damage")
    wet = scalar(m, "Wetness", 0.0, -1400, 640, "Damage")
    tint = vec(m, "Tint", (1, 1, 1, 1), -1000, -600)
    rec = scalar(m, "Recolor", 0.0, -1000, -500)
    rough = scalar(m, "Roughness", rough_default, -1000, -400)
    c = custom(m, CARD_CODE, ["Base", "BM", "Tint", "Recolor", "Rough", "Wet"], F3, -500, 0, "BRH card", [("OpacityMask", F1), ("Roughness", F1)])
    wire(m, c, [("Base", base, "RGBA"), ("BM", bm, "RGBA"), ("Tint", tint, ""), ("Recolor", rec, ""), ("Rough", rough, ""), ("Wet", wet, "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "OpacityMask", MP.MP_OPACITY_MASK)
    MEL.connect_material_property(c, "Roughness", MP.MP_ROUGHNESS)
    sp_ = scalar(m, "Specular", spec, -1000, -300)
    MEL.connect_material_property(sp_, "", MP.MP_SPECULAR)
    if path.endswith("M_BRH_Hair"):
        ssk = scalar(m, "TransmissionStrength", 0.4, -1000, -200)
        ssm = E(m, unreal.MaterialExpressionMultiply, -300, 300); wire(m, ssm, [("A", c, ""), ("B", ssk, "")])
        MEL.connect_material_property(ssm, "", MP.MP_SUBSURFACE_COLOR)
    MEL.connect_material_property(nrm, "RGB", MP.MP_NORMAL)
    MEL.recompile_material(m); save(m)
    return m


def build_simple_material(path, rough, spec, sss=False, clearcoat=False, masked=False):
    # eyes / teeth / tongue: textured, UV1
    m = new_material(path)
    m.set_editor_property("used_with_skeletal_mesh", True)
    if clearcoat:
        m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_CLEAR_COAT)
    if masked:  # MakeHuman eyes: the cornea shell maps to a transparent texel block
        m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
        m.set_editor_property("opacity_mask_clip_value", 0.5)
    uv1 = uvc(m, 1, -1800, -300); uv0 = uvc(m, 0, -1800, 0)
    base = tsp(m, "BaseColorTex", WHITE, ST.SAMPLERTYPE_COLOR, uv1, -1400, -400)
    bm = tsp(m, "BloodMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 120, "Damage")
    wm = tsp(m, "WoundMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 380, "Damage")
    wet = scalar(m, "Wetness", 0.0, -1400, 640, "Damage")
    tint = vec(m, "Tint", (1, 1, 1, 1), -1000, -600)
    r = scalar(m, "Roughness", rough, -1000, -400)
    s = scalar(m, "Specular", spec, -1000, -300)
    mul = E(m, unreal.MaterialExpressionMultiply, -700, -400); wire(m, mul, [("A", base, "RGB"), ("B", tint, "")])
    MEL.connect_material_property(mul, "", MP.MP_BASE_COLOR)
    if masked:
        MEL.connect_material_property(base, "A", MP.MP_OPACITY_MASK)
    MEL.connect_material_property(r, "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(s, "", MP.MP_SPECULAR)
    if clearcoat:
        cc = scalar(m, "ClearCoat", 1.0, -1000, -200); ccr = scalar(m, "ClearCoatRoughness", 0.02, -1000, -100)
        MEL.connect_material_property(cc, "", MP.MP_CUSTOM_DATA0)
        MEL.connect_material_property(ccr, "", MP.MP_CUSTOM_DATA1)
    MEL.recompile_material(m); save(m)
    return m


CAP_CODE = r"""
float3 c = Cap.rgb * Tint;
float blood = saturate(max(BM.r, BM.b) + BloodAll);
c = lerp(c, c * float3(0.55, 0.12, 0.1), blood * 0.6);
Roughness = lerp(Rough, 0.1, saturate(Wet + blood));
Normal = float3(CapN.xy * NStr, CapN.z);
return c;
"""


def build_cap_material():
    # stump / limb caps: per-variant cross-section textures (bone, marrow, muscle bundles, fat, skin, vessels) in the cut plane
    m = new_material(ROOT + "/Materials/M_BRH_Cap")
    m.set_editor_property("used_with_skeletal_mesh", True)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE_PROFILE)
    m.set_editor_property("subsurface_profile", eal.load_asset(ROOT + "/Materials/SP_BRH_Flesh"))
    uv0 = uvc(m, 0, -1800, 0)
    cap = tsp(m, "CapTex", GREY, ST.SAMPLERTYPE_COLOR, uv0, -1400, -400)
    capn = tsp(m, "CapNormalTex", FLATN, ST.SAMPLERTYPE_NORMAL, uv0, -1400, -140)
    bm = tsp(m, "BloodMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 120, "Damage")
    wm = tsp(m, "WoundMask", BLACK, ST.SAMPLERTYPE_LINEAR_COLOR, uv0, -1400, 380, "Damage")
    wet = scalar(m, "Wetness", 0.6, -1400, 640, "Damage")
    tint = vec(m, "Tint", (1, 1, 1, 1), -1000, -600)
    rough = scalar(m, "Roughness", 0.35, -1000, -500)
    nstr = scalar(m, "NormalStrength", 1.0, -1000, -400)
    ba = scalar(m, "BloodAll", 0.0, -1000, -300, "Damage")
    c = custom(m, CAP_CODE, ["Cap", "CapN", "BM", "Tint", "Rough", "NStr", "BloodAll", "Wet"], F3, -500, 0, "BRH cap", [("Roughness", F1), ("Normal", F3)])
    wire(m, c, [("Cap", cap, "RGB"), ("CapN", capn, "RGB"), ("BM", bm, "RGBA"), ("Tint", tint, ""), ("Rough", rough, ""), ("NStr", nstr, ""),
                ("BloodAll", ba, ""), ("Wet", wet, "")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Roughness", MP.MP_ROUGHNESS)
    MEL.connect_material_property(c, "Normal", MP.MP_NORMAL)
    MEL.recompile_material(m); save(m)
    return m


def subsurface_profile(path, scatter_radius_cm=None, tint=None):
    """UE's default Burley profile IS a human-skin profile; earlier custom world-unit / mean-free-path values made the
    screen-space scatter far too wide (red vertical streaks on faces). Only the flesh profile gets a tint."""
    if eal.does_asset_exist(path):
        sp = eal.load_asset(path)
    else:
        d, n = path.rsplit("/", 1)
        sp = AT.create_asset(n, d, unreal.SubsurfaceProfile, unreal.SubsurfaceProfileFactory())
    s = unreal.SubsurfaceProfileStruct()  # engine defaults
    if tint:
        try:
            s.set_editor_property("tint", unreal.LinearColor(*tint))
        except Exception as e:
            W("HUMANASSET SSS tint: %s" % e)
    if path.endswith("SP_BRH2_Skin"):
        # LOOK wave 5: wider dual-lobe specular (oil + sheen), bleed of red at shadow boundaries, a little transmission (ears / nose
        # glow when back-lit at golden hour). Scatter radius stays at the engine default (custom values gave red streaks in wave 4).
        for k, v in (("roughness0", 0.78), ("roughness1", 1.6), ("lobe_mix", 0.72), ("extinction_scale", 1.5), ("ior", 1.4)):
            try:
                s.set_editor_property(k, v)
            except Exception as e:
                W("HUMANASSET SSS %s: %s" % (k, e))
        for k, v in (("boundary_color_bleed", (0.9, 0.35, 0.25, 1)), ("transmission_tint_color", (0.95, 0.45, 0.3, 1))):
            try:
                s.set_editor_property(k, unreal.LinearColor(*v))
            except Exception as e:
                W("HUMANASSET SSS %s: %s" % (k, e))
    sp.set_editor_property("settings", s)
    save(sp)
    return sp


def build_interior_materials():
    """Triplanar (world/local-position based, no UV) cut-face materials for WOUND / GORE dynamic cuts:
    M_BRH_Flesh (skin band -> yellow lobular fat -> striated muscle, by the CutDepthCm parameter or vertex colour R),
    M_BRH_Bone (cortical white + red-yellow marrow by vertex colour G), M_BRH_Organ (generic glossy organ tissue)."""
    out = {}
    specs = {
        "M_BRH_Flesh": r"""
float3 p = LocalPos * Scale;
float n1 = frac(sin(dot(floor(p * 0.9), float3(12.9898, 78.233, 37.719))) * 43758.5453);
float fib = 0.5 + 0.5 * sin(p.z * 14.0 + sin(p.x * 3.1) * 2.0 + sin(p.y * 2.7) * 2.0);
float depth = max(Depth, VC.r * MaxDepth * UseVC);
float3 skin = float3(0.62, 0.42, 0.36);
float3 fat = lerp(float3(0.85, 0.72, 0.38), float3(0.95, 0.85, 0.55), n1);
float3 muscle = lerp(float3(0.32, 0.03, 0.03), float3(0.5, 0.08, 0.07), fib * 0.7 + n1 * 0.3);
float3 c = depth < SkinCm ? skin : (depth < SkinCm + FatCm ? fat : muscle);
Roughness = depth < SkinCm + FatCm ? 0.4 : 0.25;
return c;""",
        "M_BRH_Bone": r"""
float3 p = LocalPos * Scale;
float n1 = frac(sin(dot(floor(p * 3.0), float3(12.9898, 78.233, 37.719))) * 43758.5453);
float marrow = VC.g * UseVC;
float3 cort = lerp(float3(0.86, 0.82, 0.72), float3(0.95, 0.92, 0.85), n1);
float3 mar = lerp(float3(0.55, 0.12, 0.08), float3(0.8, 0.55, 0.25), n1);
Roughness = lerp(0.45, 0.3, marrow);
return lerp(cort, mar, marrow);""",
        "M_BRH_Organ": r"""
float3 p = LocalPos * Scale;
float n1 = 0.5 + 0.5 * sin(p.x * 5.3 + sin(p.y * 4.1) * 1.7) * sin(p.z * 4.7 + sin(p.x * 3.3));
Roughness = 0.15;
return lerp(OrganCol * 0.7, OrganCol, n1);"""}
    for name, code in specs.items():
        m = new_material(ROOT + "/Materials/" + name)
        m.set_editor_property("used_with_skeletal_mesh", True)
        m.set_editor_property("used_with_static_lighting", False)
        try:
            m.set_editor_property("used_with_geometry_collections", True)
        except Exception:
            pass
        lp = E(m, unreal.MaterialExpressionLocalPosition, -1200, 0)
        vc = E(m, unreal.MaterialExpressionVertexColor, -1200, 200)
        sc = scalar(m, "Scale", 0.5, -1200, -200)
        uvc_ = scalar(m, "UseVertexColor", 1.0, -1200, -300)
        ins = [("LocalPos", lp, ""), ("VC", vc, ""), ("Scale", sc, ""), ("UseVC", uvc_, "")]
        if name == "M_BRH_Flesh":
            for i, (pn, dv) in enumerate([("Depth", 0.0), ("MaxDepth", 6.0), ("SkinCm", 0.25), ("FatCm", 1.0)]):
                ins.append((pn, scalar(m, pn, dv, -1200, 400 + i * 100), ""))
        if name == "M_BRH_Organ":
            ins.append(("OrganCol", vec(m, "OrganColor", (0.45, 0.12, 0.1, 1), -1200, 400), ""))
        c = custom(m, code, [n for n, _, _ in ins], F3, -600, 0, name, [("Roughness", F1)])
        wire(m, c, [(n, s, o) for n, s, o in ins])
        MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
        MEL.connect_material_property(c, "Roughness", MP.MP_ROUGHNESS)
        MEL.recompile_material(m); save(m)
        out[name] = m
    return out


def make_mi(path, parent, tex=None, scalars=None, vectors=None):
    if eal.does_asset_exist(path):
        mi = eal.load_asset(path)
    else:
        d, n = path.rsplit("/", 1)
        mi = AT.create_asset(n, d, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    for k, t in (tex or {}).items():
        if t is not None:
            MEL.set_material_instance_texture_parameter_value(mi, k, t)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, v)
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    MEL.update_material_instance(mi)
    save(mi)
    return mi


# ------------------------------------------------------------------------------------------------ meshes
def import_skm(fbx, dest, name, skeleton, create_pa=False):
    t = unreal.AssetImportTask()
    t.filename = fbx; t.destination_path = dest; t.destination_name = name
    t.automated = True; t.replace_existing = True; t.save = False
    o = unreal.FbxImportUI()
    o.import_mesh = True; o.import_as_skeletal = True; o.import_animations = False; o.import_materials = False; o.import_textures = False
    o.create_physics_asset = create_pa
    o.mesh_type_to_import = unreal.FBXImportType.FBXIT_SKELETAL_MESH
    if skeleton is not None:
        o.skeleton = skeleton
    sm = o.skeletal_mesh_import_data
    sm.set_editor_property("import_morph_targets", False)
    sm.set_editor_property("update_skeleton_reference_pose", False)
    sm.set_editor_property("use_t0_as_ref_pose", False)
    sm.set_editor_property("convert_scene", True)
    sm.set_editor_property("force_front_x_axis", False)
    sm.set_editor_property("convert_scene_unit", False)
    sm.set_editor_property("import_meshes_in_bone_hierarchy", True)
    sm.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    sm.set_editor_property("normal_generation_method", unreal.FBXNormalGenerationMethod.MIKK_T_SPACE)
    sm.set_editor_property("preserve_smoothing_groups", True)
    t.options = o
    AT.import_asset_tasks([t])
    mesh = eal.load_asset(dest + "/" + name)
    if not isinstance(mesh, unreal.SkeletalMesh):
        W("HUMANASSET import failed %s -> %s (%s)" % (fbx, name, list(t.imported_object_paths)))
        return None
    return mesh


def assign_materials(mesh, mis):
    mats = mesh.get_editor_property("materials")
    out = []
    for sm in mats:
        slot = str(sm.get_editor_property("material_slot_name"))
        mi = mis.get(slot)
        if mi is None:
            W("HUMANASSET no material for slot %s on %s" % (slot, mesh.get_name()))
        else:
            sm.set_editor_property("material_interface", mi)
        out.append(sm)
    mesh.set_editor_property("materials", out)


TISSUE_COL = {"brain": (0.72, 0.55, 0.52), "heart": (0.42, 0.06, 0.05), "lung": (0.72, 0.42, 0.45), "liver": (0.3, 0.06, 0.04),
              "spleen": (0.32, 0.04, 0.1), "kidney": (0.4, 0.1, 0.07), "stomach": (0.68, 0.42, 0.38), "bowel": (0.7, 0.48, 0.42),
              "bladder": (0.78, 0.62, 0.52), "artery": (0.55, 0.04, 0.03), "vein": (0.22, 0.03, 0.09), "cord": (0.86, 0.82, 0.72),
              "airway": (0.84, 0.76, 0.7), "esophagus": (0.62, 0.32, 0.3)}
LOD_PCT = [1.0, 0.30, 0.10, 0.04]   # LOD0 is the subdivided body (~165k tris)
LOD_SCREEN = [1.0, 0.42, 0.18, 0.07]


def setup_lods(mesh, nlods=4):
    ss = unreal.get_editor_subsystem(unreal.SkeletalMeshEditorSubsystem)
    ok = False
    try:
        lodset = eal.load_asset(ROOT + "/Settings/LODS_BRHuman")
        if lodset is None:
            lodset = AT.create_asset("LODS_BRHuman", ROOT + "/Settings", unreal.SkeletalMeshLODSettings, None)
            groups = []
            for i in range(nlods):
                g = unreal.SkeletalMeshLODGroupSettings()
                g.set_editor_property("screen_size", unreal.PerPlatformFloat(LOD_SCREEN[i]))
                r = g.get_editor_property("reduction_settings")
                r.set_editor_property("num_of_triangles_percentage", LOD_PCT[i])
                for k in ("lock_edges", "b_lock_edges", "lock_mesh_edges"):
                    try:
                        r.set_editor_property(k, True)
                        break
                    except Exception:
                        pass
                g.set_editor_property("reduction_settings", r)
                groups.append(g)
            lodset.set_editor_property("lod_groups", groups)
            save(lodset)
        mesh.set_editor_property("lod_settings", lodset)
        ok = ss.regenerate_lod(mesh, nlods, False, False)
    except Exception as e:
        W("HUMANASSET LOD generation failed on %s: %s" % (mesh.get_name(), e))
    try:
        n = ss.get_lod_count(mesh)
    except Exception:
        n = -1
    return ok, n


def set_cpu_access(mesh):
    return  # SkeletalMesh.lod_info is not exposed to Python in 5.8; uncooked -game keeps the mesh source data anyway
    try:
        infos = mesh.get_editor_property("lod_info")
        for li in infos:
            li.set_editor_property("allow_cpu_access", True)
        mesh.set_editor_property("lod_info", infos)
    except Exception as e:
        W("HUMANASSET cpu access: %s" % e)


# ------------------------------------------------------------------------------------------------ main
def physics_only(ids):
    """import_mode.txt = 'physics': rebuild only PA_BRH_<id> from ue_assets_human2/<id>/physics.json (fast iteration)."""
    for vid in ids:
        D = ROOT + "/" + vid
        pa = eal.load_asset(D + "/PA_BRH_%s" % vid)
        torso = eal.load_asset(D + "/SKM_BRH_%s_torso" % vid)
        if pa is None or torso is None:
            W("HUMANASSET physics-only: missing assets for %s" % vid)
            continue
        log(unreal.BRHumanAssetLib.build_physics_asset(pa, torso, open(os.path.join(SRC, vid, "physics.json")).read()))
        save(pa); save(torso)
    log("ALL DONE (physics only)")


def main():
    ids = []
    lst = os.path.join(SCRIPTS, "import_list.txt")
    if os.path.exists(lst):
        ids = [l.strip() for l in open(lst) if l.strip() and not l.startswith("#")]
    if not ids:
        ids = sorted(os.path.basename(os.path.dirname(p)) for p in glob.glob(os.path.join(SRC, "*", "manifest.json")))
    log("variants: %s" % ids)
    mode_f = os.path.join(SCRIPTS, "import_mode.txt")
    mode = open(mode_f).read().strip() if os.path.exists(mode_f) else ""
    if mode == "physics":
        return physics_only(ids)
    materials_only = mode == "materials"
    if mode == "fresh":
        # re-create the skeleton and the per-variant folders (never touches Materials / Textures / Blood / other areas)
        for d in [ROOT + "/" + v for v in ids]:
            if eal.does_directory_exist(d):
                ok = eal.delete_directory(d)
                log("fresh: deleted %s -> %s" % (d, ok))
    # shared
    sp_skin = subsurface_profile(ROOT + "/Materials/SP_BRH2_Skin")
    tex = {}
    for f in sorted(glob.glob(os.path.join(SRC, "tex", "*.png"))):
        k = tex_kind(os.path.basename(f))
        if "Hair_" in f or "HairCards" in f:
            k = "force"
        tex[os.path.basename(f)] = import_texture(f, ROOT + "/Textures/Shared", k)
    log("shared textures: %d" % len(tex))
    global FLATN, BLACK, WHITE, WHITEM, GREY
    FLATN = tex.get("T_BRH_FlatNormal_N.png")
    BLACK = tex.get("T_BRH_DefaultBlack_L.png")
    WHITE = tex.get("T_BRH_DefaultWhite_C.png")
    WHITEM = tex.get("T_BRH_DefaultWhite_M.png")
    GREY = tex.get("T_BRH_DefaultGrey_C.png")
    M = {"skin": build_skin_material(sp_skin), "cloth": build_cloth_material(),
         "hair": build_card_material(ROOT + "/Materials/M_BRH_Hair", 0.55), "brow": build_card_material(ROOT + "/Materials/M_BRH_Brow", 0.6),
         "eye": build_simple_material(ROOT + "/Materials/M_BRH_Eye", 0.06, 0.7, masked=True),
         "mouth": build_simple_material(ROOT + "/Materials/M_BRH_Mouth", 0.3, 0.5), "cap": eal.load_asset(OLD + "/Materials/M_BRH_Cap")}
    for _n in ("M_BRH_Flesh", "M_BRH_Bone", "M_BRH_Organ"):
        M[_n] = eal.load_asset(OLD + "/Materials/" + _n)
    log("materials built")
    detail = tex.get("T_BRH2_SkinDetail_N.png")
    skel = eal.load_asset(SKROOT + "/Skeleton/SK_BRHuman") if eal.does_asset_exist(SKROOT + "/Skeleton/SK_BRHuman") else None
    mann = eal.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
    summary = {}
    for vid in ids:
        man = json.load(open(os.path.join(SRC, vid, "manifest.json")))
        spec = open(os.path.join(SRC, vid, "physics.json")).read()
        D = ROOT + "/" + vid
        # per-variant material instances
        mis = {}
        for slot, mm in man["materials"].items():
            def T(key):
                f = mm.get(key)
                return tex.get(f) if f else None
            if slot == "skin":
                mis[slot] = make_mi(D + "/Materials/MI_BRH_%s_skin" % vid, M["skin"],
                                    {"BaseColorTex": T("D"), "NormalTex": T("N"), "SpecTex": T("S"), "DetailNormalTex": detail, "DetailMaskTex": tex.get("T_BRH2_SkinDetail_M.png")},
                                    {"SpecFromMap": 1.0 if mm.get("S") else 0.0, "NormalStrength": 1.0 if mm.get("N") else 0.0})
            elif slot.startswith("cloth"):
                tint = mm.get("tint")
                kind = fabric_kind(slot)
                mis[slot] = make_mi(D + "/Materials/MI_BRH_%s_%s" % (vid, slot), M["cloth"], {"BaseColorTex": T("D"), "NormalTex": T("N"), "AOTex": T("AO"),
                                    "FabricNormalTex": tex.get("T_BRH2_Fabric%s_N.png" % kind), "FabricMaskTex": tex.get("T_BRH2_Fabric%s_M.png" % kind)},
                                    {"Recolor": 1.0 if tint else 0.0, "NormalStrength": 1.0 if mm.get("N") else 0.0,
                                     "FabricTiling": 22.0 if kind == "Leather" else 45.0, "FabricStrength": 0.5 if kind == "Leather" else 0.55},
                                    {"Tint": tuple(tint) + (1,) if tint else (1, 1, 1, 1)})
            elif slot == "hair":
                tint = mm.get("tint")
                mis[slot] = make_mi(D + "/Materials/MI_BRH_%s_hair" % vid, M["hair"], {"BaseColorTex": T("D"), "NormalTex": T("N")},
                                    {"Recolor": 0.85 if tint else 0.0}, {"Tint": tuple(tint) + (1,) if tint else (1, 1, 1, 1)})
            elif slot in ("eyebrows", "eyelashes"):
                hcol = man["materials"].get("hair", {}).get("tint")
                mis[slot] = make_mi(D + "/Materials/MI_BRH_%s_%s" % (vid, slot), M["brow"], {"BaseColorTex": T("D")},
                                    {"Recolor": 0.6 if hcol else 0.0}, {"Tint": tuple(hcol) + (1,) if hcol else (1, 1, 1, 1)})
            elif slot == "eyes":
                mis[slot] = make_mi(D + "/Materials/MI_BRH_%s_eyes" % vid, M["eye"], {"BaseColorTex": T("D")})
            elif slot in ("teeth", "tongue"):
                mis[slot] = make_mi(D + "/Materials/MI_BRH_%s_%s" % (vid, slot), M["mouth"], {"BaseColorTex": T("D")},
                                    {"Roughness": 0.25 if slot == "teeth" else 0.35})
        for j in man.get("caps", {}):
            capt = capn = None
            fc = os.path.join(SRC, vid, "caps", "T_BRH_%s_cap_%s.png" % (vid, j))
            if os.path.exists(fc):
                capt = import_texture(fc, D + "/Textures", "force")
                capt.set_editor_property("srgb", True); save(capt)
                capn = import_texture(fc.replace(".png", "_N.png"), D + "/Textures", "normal")
            mis["cap_" + j] = make_mi(D + "/Materials/MI_BRH_%s_cap_%s" % (vid, j), M["cap"], {"CapTex": capt, "CapNormalTex": capn})
        if materials_only:
            log("variant %s: materials only" % vid)
            continue
        # position maps
        pos = {}
        for k in ("Skin", "Cloth"):
            f = os.path.join(SRC, vid, "T_BRH_%s_Pos%s.exr" % (vid, k))
            if os.path.exists(f):
                pos[k] = import_texture(f, D + "/Textures", "position")
        # meshes: torso first (creates the shared skeleton on the very first import)
        secs = ["torso"] + [s for s in man["sections"] if s != "torso"]
        meshes = {}
        for s in secs:
            name = "SKM_BRH_%s_%s" % (vid, s)
            first = skel is None
            mesh = import_skm(os.path.join(SRC, vid, "BRH_%s_%s.fbx" % (vid, s)), D, name, skel,
                              create_pa=(s == "torso" and not eal.does_asset_exist(D + "/PA_BRH_%s" % vid)))
            if mesh is None:
                continue
            if first:
                sk = mesh.get_editor_property("skeleton")
                eal.rename_asset(sk.get_path_name().split(".")[0], SKROOT + "/Skeleton/SK_BRHuman")
                skel = eal.load_asset(SKROOT + "/Skeleton/SK_BRHuman")
                log(unreal.BRHumanAssetLib.configure_skeleton(skel, mann))
                save(skel)
            if s == "torso" and vid == ids[0]:
                # keep the shared skeleton's ref pose / retarget modes / compatibility current (root scale must be 1)
                log(unreal.BRHumanAssetLib.configure_skeleton(skel, mann, mesh))
                save(skel)
            assign_materials(mesh, mis)
            ok, n = setup_lods(mesh)
            set_cpu_access(mesh)
            save(mesh)
            meshes[s] = mesh
            log("%s: lods %s/%d" % (name, ok, n))
        for j, c in man.get("caps", {}).items():
            for kind, fname, dest, nm in (("stump", "BRH_%s_cap_%s.fbx" % (vid, j), D + "/Caps", "SKM_BRH_%s_cap_%s" % (vid, j)),
                                          ("sev", "BRH_%s_%s_sev.fbx" % (vid, c["distal"]), D + "/Sev", "SKM_BRH_%s_%s_sev" % (vid, c["distal"]))):
                mesh = import_skm(os.path.join(SRC, vid, fname), dest, nm, skel)
                if mesh is None:
                    continue
                assign_materials(mesh, mis)
                if kind == "sev":
                    setup_lods(mesh)
                save(mesh)
        # internal anatomy (hidden in play: X-ray / viscera / tissue map)
        fa = os.path.join(SRC, vid, "BRH_%s_anatomy.fbx" % vid)
        if os.path.exists(fa) and "anatomy" in man:
            for t in man["anatomy"]["tissues"]:
                if t == "bone":
                    mis["anat_bone"] = make_mi(ROOT + "/Materials/Anatomy/MI_BRH_anat_bone", M["M_BRH_Bone"], None, {"UseVertexColor": 0.0})
                else:
                    mis["anat_" + t] = make_mi(ROOT + "/Materials/Anatomy/MI_BRH_anat_" + t, M["M_BRH_Organ"], None, {"UseVertexColor": 0.0},
                                               {"OrganColor": TISSUE_COL.get(t, (0.5, 0.1, 0.1)) + (1,)})
            am = import_skm(fa, D, "SKM_BRH_%s_anatomy" % vid, skel)
            if am is not None:
                assign_materials(am, mis)
                save(am)
        # physics asset (FBX import made <torso>_PhysicsAsset: rebuild it from the spec, rename to PA_BRH_<id>)
        torso = meshes.get("torso")
        pa = eal.load_asset(D + "/PA_BRH_%s" % vid)
        if pa is None:
            auto = torso.get_editor_property("physics_asset") if torso else None
            if auto is not None:
                eal.rename_asset(auto.get_path_name().split(".")[0], D + "/PA_BRH_%s" % vid)
                pa = eal.load_asset(D + "/PA_BRH_%s" % vid)
        if pa is not None and torso is not None:
            rep = unreal.BRHumanAssetLib.build_physics_asset(pa, torso, spec)
            log(rep)
            save(pa); save(torso)
            # sections share the body's physics asset for bounds only (no collision on followers)
        summary[vid] = {"meshes": sorted(meshes.keys()), "pa": pa.get_path_name() if pa else None}
        log("variant %s done: %s" % (vid, summary[vid]))
    # reference dump of the template mannequin physics asset (read-only)
    try:
        ref = unreal.BRHumanAssetLib.dump_physics_asset(eal.load_asset("/Game/Characters/Mannequins/Rigs/PA_Mannequin"))
        open(os.path.join(SRC, "ref", "PA_Mannequin_dump.json"), "w").write(ref)
    except Exception as e:
        W("HUMANASSET PA dump: %s" % e)
    if eal.does_directory_exist(ROOT + "/_Dev"):
        eal.delete_directory(ROOT + "/_Dev")  # round-trip test assets (rt_test.py) are not deliverables
    json.dump(summary, open(os.path.join(SRC, "import_summary.json"), "w"), indent=1)
    log("ALL DONE")


main()
