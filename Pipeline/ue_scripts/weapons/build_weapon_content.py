# Weapons agent: builds /Game/BRWeapons/** content (run with ue-py-gpu so the shaders compile; ue-py also works).
#   M_BR_Gun        gun PBR master: albedo * tint, ARM/ORM (R AO, G rough, B metal), OpenGL normals (FlipGreen),
#                   p17_scan-style blued finish (FinishDark on metal texels that are not bright worn steel)
#   MI_Gun_*        one MI per glTF material of every gun / optic (textures from /Game/Imported/Textures/guns)
#   M_BR_FX_Flash   additive unlit sprite (muzzle flash), M_BR_FX_Dust translucent sprite (impact puff),
#   M_BR_ImpactDecal deferred decal (bullet mark), M_BR_ScopeMask UI material (black outside the ocular circle)
#   /Game/BRWeapons/Audio/*  gunshots, tails, dry fire, mag in/out, bolt, slide, steel ring, dirt thud, turret click
# Re-runnable (overwrites). Usage: ue-py-gpu /mnt/c/Users/confido_employee/ue_scripts/weapons/build_weapon_content.py
import os, unreal
L = unreal.log
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MP = unreal.MaterialProperty
ROOT = "/Game/BRWeapons"   # NOT /Game/Weapons: that root is the template shared-content mount (Engine/Templates/.../Weapons)
MDIR = ROOT + "/Materials"
ADIR = ROOT + "/Audio"
TEX = "/Game/Imported/Textures/guns/"
BR_AUDIO = "C:/Users/confido_employee/BallisticRange/audio/sfx/"
ONLY = os.environ.get("BRW_ONLY", "")   # "mat", "fx", "audio" or "" = all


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


def tex(m, name, t, stype, x, y):
    e = E(m, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("texture", t)
    e.set_editor_property("sampler_type", stype)
    return e


def custom(m, code, inputs, otype, x, y, desc="c"):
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
    return c


def new_mat(name, folder=MDIR):
    path = folder + "/" + name
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)       # keep the asset (MIs reference it), rebuild its graph
        MEL.delete_all_material_expressions(m)
        return m
    return AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())


def save(a):
    eal.save_loaded_asset(a)


def sampler_for(t, kind):
    if kind == "normal":
        cs = t.get_editor_property("compression_settings")
        return unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL if cs == unreal.TextureCompressionSettings.TC_NORMALMAP else (
            unreal.MaterialSamplerType.SAMPLERTYPE_COLOR if t.get_editor_property("srgb") else unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    if kind == "masks":
        cs = t.get_editor_property("compression_settings")
        if cs == unreal.TextureCompressionSettings.TC_MASKS:
            return unreal.MaterialSamplerType.SAMPLERTYPE_MASKS
    return unreal.MaterialSamplerType.SAMPLERTYPE_COLOR if t.get_editor_property("srgb") else unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR


# ------------------------------------------------------------------------------------------------ gun master + MIs
GUN_TEX = {   # MI name -> (albedo, arm/orm, normal, overrides)
    "p17_atlas": ("p17_albedo", "p17_orm", "p17_normal", {}),
    # p17_scan.gdshader: blued finish = 0.5 x the scan's grey steel (bright worn texels keep their F0)
    "p17_scan_atlas": ("p17_scan_diff", "p17_scan_arm", "p17_scan_nor_gl", {"FinishDark": 0.5}),
    "ar15_atlas": ("ar15_albedo", "ar15_orm", "ar15_normal", {}),
    "m700_atlas": ("m700_albedo", "m700_orm", "m700_normal", {}),
    "m700_scan_atlas": ("m700_scan_albedo", "m700_scan_arm", "m700_scan_normal", {}),
    "m700_acc_atlas": ("m700_acc_albedo", "m700_acc_arm", "m700_acc_normal", {}),
    "m82_atlas": ("m82_albedo", "m82_orm", "m82_normal", {}),
    "scope_lr_atlas": ("scope_lr_albedo", "scope_lr_orm", "scope_lr_normal", {}),
    "scope_lpvo_atlas": ("scope_lpvo_albedo", "scope_lpvo_orm", "scope_lpvo_normal", {}),
}
PLAIN = {   # MI name -> scalars / tint (no textures)
    "dark": ({"Roughness": 0.55, "Metallic": 0.2}, (0.012, 0.012, 0.013, 1)),
    "lens": ({"Roughness": 0.04, "Metallic": 0.0}, (0.02, 0.03, 0.025, 1)),
    # first-person arms (/Game/Imported/Arms/fp_arms_mesh slot names): tactical gloves, olive sleeves
    "glove": ({"Roughness": 0.75, "Metallic": 0.0}, (0.035, 0.034, 0.032, 1)),
    "skin": ({"Roughness": 0.55, "Metallic": 0.0}, (0.48, 0.32, 0.24, 1)),
    "sleeve": ({"Roughness": 0.9, "Metallic": 0.0}, (0.085, 0.09, 0.06, 1)),
    "watch_resin": ({"Roughness": 0.5, "Metallic": 0.0}, (0.02, 0.02, 0.02, 1)),
    "watch_dial": ({"Roughness": 0.4, "Metallic": 0.0}, (0.03, 0.03, 0.035, 1)),
    "watch_glass": ({"Roughness": 0.05, "Metallic": 0.0}, (0.01, 0.01, 0.01, 1)),
    "watch_strap": ({"Roughness": 0.7, "Metallic": 0.0}, (0.03, 0.03, 0.025, 1)),
}


def build_gun_master(alb_t, arm_t, arm_m, nrm_t):
    m = new_mat("M_BR_Gun")
    for f in ("used_with_nanite", "used_with_static_lighting"):
        try:
            m.set_editor_property(f, True)
        except Exception as ex:
            L("BRW usage %s: %s" % (f, ex))
    bt = tex(m, "BaseColorTex", alb_t, sampler_for(alb_t, "color"), -1400, -400)
    # ORM/ARM maps come in two flavours: sRGB TC_DEFAULT (Godot-baked atlases: undo the sRGB decode) and linear TC_MASKS
    at_c = tex(m, "ARMTex", arm_t, sampler_for(arm_t, "color"), -1700, -50)
    at_m = tex(m, "ARMMaskTex", arm_m, unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -1700, 150)
    enc = custom(m, "float3 c = saturate(C.rgb); return lerp(1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, c * 12.92, step(c, 0.0031308));",
                 ["C"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -1450, -50, "srgb_encode")
    MEL.connect_material_expressions(at_c, "RGB", enc, "C")
    at = E(m, unreal.MaterialExpressionStaticSwitchParameter, -1250, 50)
    at.set_editor_property("parameter_name", "ARMIsMasks")
    at.set_editor_property("default_value", False)
    MEL.connect_material_expressions(at_m, "RGB", at, "True")
    MEL.connect_material_expressions(enc, "", at, "False")
    nt = tex(m, "NormalTex", nrm_t, sampler_for(nrm_t, "normal"), -1400, 450)
    L("BRW master samplers alb=%s arm=%s nrm=%s" % (bt.get_editor_property("sampler_type"), at_c.get_editor_property("sampler_type"), nt.get_editor_property("sampler_type")))
    use_t = scalar(m, "UseTex", 1.0, -1400, -560)
    tint = vec(m, "BaseTint", (1, 1, 1, 1), -1400, -700)
    fin = scalar(m, "FinishDark", 1.0, -1100, -650)
    rs = scalar(m, "RoughScale", 1.0, -1100, -150)
    ms = scalar(m, "MetalScale", 1.0, -1100, -50)
    rc = scalar(m, "Roughness", 0.5, -1100, 50)
    mc = scalar(m, "Metallic", 0.0, -1100, 150)
    flip = scalar(m, "FlipGreen", 1.0, -1100, 600)
    nstr = scalar(m, "NormalStrength", 1.0, -1100, 700)
    # base colour: blued finish on metal texels (km) except bright worn steel (wear) -- p17_scan.gdshader
    cb = custom(m, "float3 a = lerp(float3(1,1,1), Alb.rgb, UseTex) * Tint.rgb;\n"
                   "float km = smoothstep(0.3, 0.7, ARM.b * UseTex);\n"
                   "float lum = dot(a, float3(0.2126, 0.7152, 0.0722));\n"
                   "float wear = smoothstep(0.19, 0.33, lum);\n"
                   "float3 fin = a * Fin * float3(0.97, 0.985, 1.02);\n"
                   "return lerp(a, lerp(fin, a, wear), km * step(Fin, 0.999));",
                ["Alb", "ARM", "UseTex", "Tint", "Fin"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -700, -500, "gun_base")
    for n, s, o in (("Alb", bt, "RGB"), ("ARM", at, ""), ("UseTex", use_t, ""), ("Tint", tint, ""), ("Fin", fin, "")):
        MEL.connect_material_expressions(s, o, cb, n)
    MEL.connect_material_property(cb, "", MP.MP_BASE_COLOR)
    cr = custom(m, "return UseTex > 0.5 ? saturate(ARM.g * RS) : RC;", ["ARM", "UseTex", "RS", "RC"],
                unreal.CustomMaterialOutputType.CMOT_FLOAT1, -700, -50, "gun_rough")
    for n, s, o in (("ARM", at, ""), ("UseTex", use_t, ""), ("RS", rs, ""), ("RC", rc, "")):
        MEL.connect_material_expressions(s, o, cr, n)
    MEL.connect_material_property(cr, "", MP.MP_ROUGHNESS)
    cm = custom(m, "return UseTex > 0.5 ? saturate(ARM.b * MS) : MC;", ["ARM", "UseTex", "MS", "MC"],
                unreal.CustomMaterialOutputType.CMOT_FLOAT1, -700, 100, "gun_metal")
    for n, s, o in (("ARM", at, ""), ("UseTex", use_t, ""), ("MS", ms, ""), ("MC", mc, "")):
        MEL.connect_material_expressions(s, o, cm, n)
    MEL.connect_material_property(cm, "", MP.MP_METALLIC)
    ca = custom(m, "return lerp(1.0, ARM.r, UseTex);", ["ARM", "UseTex"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -700, 250, "gun_ao")
    MEL.connect_material_expressions(at, "", ca, "ARM"); MEL.connect_material_expressions(use_t, "", ca, "UseTex")
    MEL.connect_material_property(ca, "", MP.MP_AMBIENT_OCCLUSION)
    # normal: sampler NORMAL already unpacks; otherwise unpack *2-1. OpenGL (Godot/Blender) -> UE: flip green.
    unpack = "N.xyz" if nt.get_editor_property("sampler_type") == unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL else "float3(N.xy * 2 - 1, 1)"
    cn = custom(m, "float3 n = %s;\n"
                   "if (!(N.z > -2)) n = float3(0,0,1);\n"
                   "n.y *= (1 - 2 * Flip);\n"
                   "n.xy *= Str * UseTex;\n"
                   "return normalize(float3(n.xy, max(n.z, 0.05)));" % unpack,
                ["N", "Flip", "Str", "UseTex"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -700, 500, "gun_normal")
    for n, s, o in (("N", nt, "RGB"), ("Flip", flip, ""), ("Str", nstr, ""), ("UseTex", use_t, "")):
        MEL.connect_material_expressions(s, o, cn, n)
    MEL.connect_material_property(cn, "", MP.MP_NORMAL)
    MEL.recompile_material(m)
    save(m)
    return m


def make_mi(name, parent, scalars=None, vectors=None, textures=None):
    path = MDIR + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if mi is None:
        mi = AT.create_asset(name, MDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in (textures or {}).items():
        MEL.set_material_instance_texture_parameter_value(mi, k, v)
    MEL.update_material_instance(mi)
    save(mi)
    return mi


def build_gun_materials():
    texs = {}
    for k, (a, r, n, _) in GUN_TEX.items():
        for t in (a, r, n):
            if t not in texs:
                texs[t] = eal.load_asset(TEX + t)
                o = texs[t]
                L("BRW tex %-20s srgb=%s comp=%s flip=%s size=%s" % (t, o.get_editor_property("srgb"), o.get_editor_property("compression_settings"),
                                                                 o.get_editor_property("flip_green_channel"), o.blueprint_get_size_x()))
    m = build_gun_master(texs["ar15_albedo"], texs["ar15_orm"], texs["m700_scan_arm"], texs["ar15_normal"])
    for k, (a, r, n, ov) in GUN_TEX.items():
        nt = texs[n]
        sc = {"UseTex": 1.0, "FlipGreen": 0.0 if nt.get_editor_property("flip_green_channel") else 1.0}
        sc.update(ov)
        masks = texs[r].get_editor_property("compression_settings") == unreal.TextureCompressionSettings.TC_MASKS
        mi = make_mi("MI_Gun_" + k, m, sc, {}, {"BaseColorTex": texs[a], ("ARMMaskTex" if masks else "ARMTex"): texs[r], "NormalTex": nt})
        try:
            MEL.set_material_instance_static_switch_parameter_value(mi, "ARMIsMasks", masks)
        except Exception as ex:
            L("BRW static switch via MEL failed (%s); trying override" % ex)
        MEL.update_material_instance(mi)
        save(mi)
        sc["masks"] = masks
        L("BRW MI_Gun_%s %s" % (k, sc))
    for k, (sc, tint) in PLAIN.items():
        s = {"UseTex": 0.0}; s.update(sc)
        make_mi("MI_Gun_" + k, m, s, {"BaseTint": tint})


# ------------------------------------------------------------------------------------------------ FX materials
def set_domain_blend(m, blend, shading, two_sided=True):
    m.set_editor_property("blend_mode", blend)
    m.set_editor_property("shading_model", shading)
    m.set_editor_property("two_sided", two_sided)


def build_fx():
    # muzzle flash: additive, unlit, radial star (sprite UVs), colour * intensity * vertex colour
    m = new_mat("M_BR_FX_Flash")
    set_domain_blend(m, unreal.BlendMode.BLEND_ADDITIVE, unreal.MaterialShadingModel.MSM_UNLIT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    vc = E(m, unreal.MaterialExpressionVertexColor, -900, 200)
    col = vec(m, "Color", (1.0, 0.55, 0.22, 1), -900, -200)
    inten = scalar(m, "Intensity", 4.0, -900, -300)
    seed = scalar(m, "Seed", 0.0, -900, 350)
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, -900, 450)
    # Intensity is DISPLAY-referred (x white): divided by the eye-adaptation exposure so the flash reads in daylight
    c = custom(m, "float2 p = UV - 0.5; float r = length(p) * 2; float a = atan2(p.y, p.x);\n"
                  "float star = 0.55 + 0.45 * pow(abs(cos(a * 3.0 + Seed * 6.283)), 6.0);\n"
                  "float core = exp(-r * r * 18.0);\n"
                  "float glow = saturate(1 - r / star); glow *= glow;\n"
                  "return (core * 1.6 + glow) * Col.rgb * Inten * VC / max(EA, 1e-8);",
               ["UV", "VC", "Col", "Inten", "Seed", "EA"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -500, 0, "flash")
    for n, s, o in (("UV", uv, ""), ("VC", vc, "A"), ("Col", col, ""), ("Inten", inten, ""), ("Seed", seed, ""), ("EA", ea, "")):
        MEL.connect_material_expressions(s, o, c, n)
    MEL.connect_material_property(c, "", MP.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m); save(m)

    # dust puff: translucent, unlit-ish (emissive tinted by a sky/sun approximation), soft radial alpha with noise
    m = new_mat("M_BR_FX_Dust")
    set_domain_blend(m, unreal.BlendMode.BLEND_TRANSLUCENT, unreal.MaterialShadingModel.MSM_UNLIT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    vc = E(m, unreal.MaterialExpressionVertexColor, -900, 200)
    col = vec(m, "Color", (0.42, 0.36, 0.28, 1), -900, -200)
    op = scalar(m, "Opacity", 0.8, -900, -300)
    seed = scalar(m, "Seed", 0.0, -900, 350)
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, -900, 450)
    # display-referred dust colour (the puff reads the same in sun and shade; no lit translucency cost)
    ce = custom(m, "return Col.rgb / max(EA, 1e-8);", ["Col", "EA"], unreal.CustomMaterialOutputType.CMOT_FLOAT3, -500, -100, "dust_col")
    MEL.connect_material_expressions(col, "", ce, "Col")
    MEL.connect_material_expressions(ea, "", ce, "EA")
    MEL.connect_material_property(ce, "", MP.MP_EMISSIVE_COLOR)
    co = custom(m, "float2 p = UV - 0.5; float r = length(p) * 2; float a = atan2(p.y, p.x);\n"
                   "float lump = 0.75 + 0.25 * sin(a * 5 + Seed * 11.0) * sin(a * 3 - Seed * 7.0);\n"
                   "float d = saturate(1 - r / lump);\n"
                   "return saturate(d * d * (3 - 2 * d) * Op * VC);",
                ["UV", "VC", "Op", "Seed"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -500, 150, "dust_a")
    for n, s, o in (("UV", uv, ""), ("VC", vc, "A"), ("Op", op, ""), ("Seed", seed, "")):
        MEL.connect_material_expressions(s, o, co, n)
    MEL.connect_material_property(co, "", MP.MP_OPACITY)
    MEL.recompile_material(m); save(m)

    # impact decal: dark ragged spot, opacity radial (decal UVs)
    m = new_mat("M_BR_ImpactDecal")
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    col = vec(m, "Color", (0.035, 0.03, 0.025, 1), -900, -200)
    op = scalar(m, "Opacity", 0.9, -900, -300)
    seed = scalar(m, "Seed", 0.0, -900, 300)
    core = scalar(m, "Core", 0.35, -900, 400)
    MEL.connect_material_property(col, "", MP.MP_BASE_COLOR)
    rgh = E(m, unreal.MaterialExpressionConstant, -500, 300); rgh.set_editor_property("r", 0.9)
    MEL.connect_material_property(rgh, "", MP.MP_ROUGHNESS)
    co = custom(m, "float2 p = UV - 0.5; float r = length(p) * 2; float a = atan2(p.y, p.x);\n"
                   "float rag = 0.8 + 0.2 * sin(a * 7 + Seed * 13.0) * cos(a * 4 - Seed * 5.0);\n"
                   "float halo = saturate(1 - r / rag); halo = halo * halo * 0.55;\n"
                   "float hole = 1 - smoothstep(Core * 0.8, Core, r);\n"
                   "return saturate(max(halo, hole) * Op);",
                ["UV", "Op", "Seed", "Core"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -500, 100, "decal_a")
    for n, s in (("UV", uv), ("Op", op), ("Seed", seed), ("Core", core)):
        MEL.connect_material_expressions(s, "", co, n)
    MEL.connect_material_property(co, "", MP.MP_OPACITY)
    MEL.recompile_material(m); save(m)

    # scope mask (UI): black outside a circle of radius Radius (fraction of the screen height), soft edge
    m = new_mat("M_BR_ScopeMask")
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_UI)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -900, 0)
    asp = scalar(m, "Aspect", 1.7778, -900, 150)
    rad = scalar(m, "Radius", 0.45, -900, 250)
    off = vec(m, "Offset", (0, 0, 0, 0), -900, 350)
    blk = E(m, unreal.MaterialExpressionConstant3Vector, -500, -150); blk.set_editor_property("constant", unreal.LinearColor(0, 0, 0, 1))
    MEL.connect_material_property(blk, "", MP.MP_EMISSIVE_COLOR)
    co = custom(m, "float2 p = (UV - 0.5 - Off.xy) * float2(Asp, 1); float r = length(p);\n"
                   "float edge = smoothstep(Rad * 0.93, Rad, r);\n"
                   "float vign = smoothstep(Rad * 0.55, Rad * 0.98, r) * 0.55;\n"
                   "return saturate(max(edge, vign));",
                ["UV", "Asp", "Rad", "Off"], unreal.CustomMaterialOutputType.CMOT_FLOAT1, -500, 100, "scope_mask")
    for n, s in (("UV", uv), ("Asp", asp), ("Rad", rad), ("Off", off)):
        MEL.connect_material_expressions(s, "", co, n)
    MEL.connect_material_property(co, "", MP.MP_OPACITY)
    MEL.recompile_material(m); save(m)
    L("BRW fx materials done")


# ------------------------------------------------------------------------------------------------ audio
AUDIO = ["shot_9x19_1", "shot_9x19_2", "shot_556_1", "shot_556_2", "shot_308_1", "shot_308_2", "shot_50bmg_1", "shot_50bmg_2",
         "tail_9x19_1", "tail_556_1", "tail_308_1", "tail_50bmg_1", "dry_fire_1", "mag_out_1", "mag_in_1",
         "bolt_open_1", "bolt_close_1", "slide_back_1", "slide_forward_1", "steel_ring_1", "steel_ring_2", "steel_ring_3",
         "dirt_thud_1", "dirt_thud_2", "supersonic_crack_1", "turret_click_1"]


def build_audio():
    tasks = []
    for n in AUDIO:
        t = unreal.AssetImportTask()
        t.set_editor_property("filename", BR_AUDIO + n + ".wav")
        t.set_editor_property("destination_path", ADIR)
        t.set_editor_property("destination_name", "SW_" + n)
        t.set_editor_property("replace_existing", True)
        t.set_editor_property("automated", True)
        t.set_editor_property("save", True)
        tasks.append(t)
    AT.import_asset_tasks(tasks)
    for t in tasks:
        L("BRW audio %s -> %s" % (t.get_editor_property("filename"), list(t.get_editor_property("imported_object_paths"))))


if ONLY in ("", "mat"):
    build_gun_materials()
if ONLY in ("", "fx"):
    build_fx()
if ONLY in ("", "audio"):
    build_audio()
L("BRW DONE")
