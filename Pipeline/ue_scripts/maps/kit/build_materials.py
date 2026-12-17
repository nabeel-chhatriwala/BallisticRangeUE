# W14 KIT: shared materials under /Game/BRMaps/Materials (run through ue-py; idempotent).
#  - imports the packed textures (ue_assets_w14/kit/gen/tex) -> /Game/BRMaps/Materials/Textures/<Set>/T_Kit_*
#  - MPC_Kit (NightFactor 0..1: lit windows / lamps; map agents set it for night scenes)
#  - M_Kit_Surface: tiling PBR master (BC / N / ARM), facade-continuous UVs (object offset along its local X), tint, weathering
#    0..2 (grime blotches, leak streaks, plaster damage at 2), rising damp from vertex colour G, world-XY mode for ground.
#  - M_Kit_Glass: opaque glossy window glass with an interior-mapped room (per-window random walls / blinds / night light).
#  - M_Kit_Decal (texture decals) + M_Kit_DecalMask (leak / grime mask decals).
#  - MIs per kit slot x colour x weathering, recorded in records/materials.json for kit.py.
import json, os, sys
sys.path.insert(0, "C:/Users/confido_employee/ue_scripts/maps/kit")
import unreal
import kitlib as K
import kit_layout as KL

L, W = unreal.log, unreal.log_warning
MEL, eal, AT = K.MEL, K.eal, K.AT
TEXSRC = "C:/Users/confido_employee/ue_assets_w14/kit/gen/tex"
MATS = K.MATS
TEXD = MATS + "/Textures"
FORCE_TEX = os.environ.get("KIT_FORCE_TEX") == "1"
REC = {}


# ------------------------------------------------------------------------------------------------ textures
def import_textures():
    tasks = []
    for sub in sorted(os.listdir(TEXSRC)):
        d = os.path.join(TEXSRC, sub)
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            if not f.lower().endswith((".jpg", ".png")):
                continue
            name = os.path.splitext(f)[0]
            dest = TEXD + "/" + sub
            if eal.does_asset_exist(dest + "/" + name) and not FORCE_TEX:
                continue
            t = unreal.AssetImportTask()
            t.set_editor_property("filename", d.replace("\\", "/") + "/" + f)
            t.set_editor_property("destination_path", dest)
            t.set_editor_property("destination_name", name)
            t.set_editor_property("automated", True)
            t.set_editor_property("replace_existing", True)
            t.set_editor_property("save", False)
            tasks.append(t)
    if tasks:
        AT.import_asset_tasks(tasks)
    n = 0
    for sub in sorted(os.listdir(TEXSRC)):
        d = os.path.join(TEXSRC, sub)
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            name = os.path.splitext(f)[0]
            p = TEXD + "/" + sub + "/" + name
            tex = eal.load_asset(p) if eal.does_asset_exist(p) else None
            if tex is None:
                W("KIT texture import failed %s" % p)
                continue
            if name.endswith("_N"):
                tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
                tex.set_editor_property("srgb", False)
            elif name.endswith("_ARM"):
                tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
                tex.set_editor_property("srgb", False)
            elif name in ("T_Kit_Leaks", "T_Kit_GrimeNoise"):
                tex.set_editor_property("srgb", False)
            tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
            K.save(tex)
            n += 1
    L("KIT textures imported %d new, %d total" % (len(tasks), n))


def T(set_, kind):
    return K.load("%s/%s/T_Kit_%s_%s" % (TEXD, set_, set_, kind))


# ------------------------------------------------------------------------------------------------ graph helpers
class G:
    def __init__(self, m):
        self.m = m

    def n(self, cls, x, y, **props):
        e = MEL.create_material_expression(self.m, cls, x, y)
        for k, v in props.items():
            e.set_editor_property(k, v)
        return e

    def c(self, a, ao, b, bi):
        ok = MEL.connect_material_expressions(a, ao, b, bi)
        if not ok:
            W("KIT connect failed %s.%s -> %s.%s" % (a.get_name(), ao, b.get_name(), bi))
        return ok

    def out(self, a, ao, prop):
        ok = MEL.connect_material_property(a, ao, prop)
        if not ok:
            W("KIT connect property failed %s.%s -> %s" % (a.get_name(), ao, prop))
        return ok

    def scalar(self, name, val, x, y, group="Kit"):
        return self.n(unreal.MaterialExpressionScalarParameter, x, y, parameter_name=name, default_value=float(val), group=group)

    def vec(self, name, val, x, y, group="Kit"):
        v = list(val) + [1.0] * (4 - len(val))
        return self.n(unreal.MaterialExpressionVectorParameter, x, y, parameter_name=name, default_value=unreal.LinearColor(*v),
                      group=group)

    def tex(self, name, t, x, y, stype):
        return self.n(unreal.MaterialExpressionTextureSampleParameter2D, x, y, parameter_name=name, texture=t, sampler_type=stype,
                      group="Textures")

    def custom(self, x, y, code, inputs, out_type, extra=(), desc="Kit"):
        e = self.n(unreal.MaterialExpressionCustom, x, y)
        e.set_editor_property("code", code)
        e.set_editor_property("description", desc)
        e.set_editor_property("output_type", out_type)
        ins = []
        for nm in inputs:
            ci = unreal.CustomInput()
            ci.set_editor_property("input_name", nm)
            ins.append(ci)
        e.set_editor_property("inputs", ins)
        outs = []
        for nm, ty in extra:
            co = unreal.CustomOutput()
            co.set_editor_property("output_name", nm)
            co.set_editor_property("output_type", ty)
            outs.append(co)
        if outs:
            e.set_editor_property("additional_outputs", outs)
        return e


F1 = unreal.CustomMaterialOutputType.CMOT_FLOAT1
F2 = unreal.CustomMaterialOutputType.CMOT_FLOAT2
F3 = unreal.CustomMaterialOutputType.CMOT_FLOAT3
ST_COL = unreal.MaterialSamplerType.SAMPLERTYPE_COLOR
ST_NRM = unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL
ST_MSK = unreal.MaterialSamplerType.SAMPLERTYPE_MASKS
ST_LIN = unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR


def fresh_material(name, folder):
    path = folder + "/" + name
    m = K.load(path)
    if m is None:
        m = AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
        K._cache[path] = m
    else:
        MEL.delete_all_material_expressions(m)
    for flag in ("used_with_nanite", "used_with_instanced_static_meshes", "used_with_static_lighting"):
        try:
            m.set_editor_property(flag, True)
        except Exception as ex:
            W("KIT %s flag %s: %s" % (name, flag, ex))
    return m


def mpc():
    path = MATS + "/MPC_Kit"
    c = K.load(path)
    if c is None:
        c = AT.create_asset("MPC_Kit", MATS, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
        K._cache[path] = c
    ps = []
    for nm, dv in (("NightFactor", 0.0), ("WetFactor", 0.0)):
        p = unreal.CollectionScalarParameter()
        p.set_editor_property("parameter_name", nm)
        p.set_editor_property("default_value", dv)
        ps.append(p)
    c.set_editor_property("scalar_parameters", ps)
    K.save(c)
    return c


# ------------------------------------------------------------------------------------------------ M_Kit_Surface
UV_CODE = r"""
float2 ax = AxisX.xy; float l = length(ax);
ax = l > 1e-4 ? ax / l : float2(1, 0);
float2 o = float2(dot(ObjPos.xy, ax), -ObjPos.z) * 0.01;
float2 uv = UV0 + o * ObjUV;
float2 wuv = float2(WP.x, -WP.y) * 0.01;
uv = lerp(uv, wuv, WorldXY);
return (uv + Offset.xy);
"""

WEATHER_CODE = r"""
float lum = dot(BC, float3(0.2126, 0.7152, 0.0722));
float3 base = lerp(BC, Tint * (lum / max(TintBase, 0.01)), TintAmount);
float w = saturate(Wt * 0.5);
float w2 = saturate(Wt - 1.0);
float dmg = DamageOn * saturate((Grime.r - 0.74 + 0.12 * w2) * 8.0) * w2;
base = lerp(base, DBC * (Tint * 0.35 + 0.65), dmg);
float3 n = lerp(Nrm, DN, dmg);
float g = saturate((Grime.g - 0.66 + 0.22 * w) * 2.6) * w;
float lk = saturate(Leak.r * 1.1 + Leak.b * 0.7 * w2) * w * LeakOn;
float dmp = Damp * DampOn * (0.45 + 0.55 * w);
float k = saturate(g * 0.5 + lk * 0.6 + (Grime.b - 0.5) * 0.2 * w);
float3 c = lerp(base, base * GrimeColor, k);
c *= (1.0 - 0.32 * dmp);
Rough = saturate(ARM.g * RoughMul + RoughAdd + k * 0.05 - dmp * 0.18);
Metal = saturate(ARM.b * MetalMul + MetalAdd);
AO = lerp(1.0, ARM.r, AOStrength);
NrmOut = normalize(lerp(float3(0, 0, 1), n, NormalStrength));
return c;
"""


def build_surface():
    m = fresh_material("M_Kit_Surface", MATS + "/Master")
    g = G(m)
    tc = g.n(unreal.MaterialExpressionTextureCoordinate, -2400, 0)
    op = g.n(unreal.MaterialExpressionObjectPositionWS, -2400, 120)
    one = g.n(unreal.MaterialExpressionConstant3Vector, -2600, 240, constant=unreal.LinearColor(1, 0, 0, 0))
    ax = g.n(unreal.MaterialExpressionTransform, -2400, 240,
             transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
             transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    g.c(one, "", ax, "")
    wp = g.n(unreal.MaterialExpressionWorldPosition, -2400, 360)
    objuv = g.scalar("ObjectUV", 1.0, -2400, 480)
    wxy = g.scalar("WorldXY", 0.0, -2400, 560)
    off = g.vec("UVOffset", (0, 0, 0, 0), -2400, 640)
    uvc = g.custom(-2100, 200, UV_CODE, ["UV0", "ObjPos", "AxisX", "WP", "ObjUV", "WorldXY", "Offset"], F2, desc="KitUV")
    for a, b in ((tc, "UV0"), (op, "ObjPos"), (ax, "AxisX"), (wp, "WP"), (objuv, "ObjUV"), (wxy, "WorldXY"), (off, "Offset")):
        g.c(a, "", uvc, b)
    sc = g.scalar("UVScale", 0.5, -2100, 400)
    uvt = g.n(unreal.MaterialExpressionMultiply, -1900, 200)
    g.c(uvc, "", uvt, "A"); g.c(sc, "", uvt, "B")
    bc = g.tex("BaseColorTex", T("Stucco", "BC"), -1600, -300, ST_COL)
    nm = g.tex("NormalTex", T("Stucco", "N"), -1600, 0, ST_NRM)
    arm = g.tex("ARMTex", T("Stucco", "ARM"), -1600, 300, ST_MSK)
    for t_ in (bc, nm, arm):
        g.c(uvt, "", t_, "UVs")
    dsc = g.scalar("DamageUVScale", 0.5, -2100, 700)
    uvd = g.n(unreal.MaterialExpressionMultiply, -1900, 700)
    g.c(uvc, "", uvd, "A"); g.c(dsc, "", uvd, "B")
    dbc = g.tex("DamageBCTex", T("PlasterDamaged", "BC"), -1600, 600, ST_COL)
    dn = g.tex("DamageNTex", T("PlasterDamaged", "N"), -1600, 900, ST_NRM)
    g.c(uvd, "", dbc, "UVs"); g.c(uvd, "", dn, "UVs")
    gsc = g.n(unreal.MaterialExpressionMultiply, -1900, 1100, const_b=0.085)
    g.c(uvc, "", gsc, "A")
    gr = g.tex("GrimeTex", K.load(TEXD + "/Weathering/T_Kit_GrimeNoise"), -1600, 1200, ST_LIN)
    g.c(gsc, "", gr, "UVs")
    lsc = g.n(unreal.MaterialExpressionMultiply, -1900, 1400)
    lk2 = g.n(unreal.MaterialExpressionConstant2Vector, -2100, 1450, r=0.3, g=0.22)
    g.c(uvc, "", lsc, "A"); g.c(lk2, "", lsc, "B")
    lk = g.tex("LeakTex", K.load(TEXD + "/Weathering/T_Kit_Leaks"), -1600, 1500, ST_LIN)
    g.c(lsc, "", lk, "UVs")
    vc = g.n(unreal.MaterialExpressionVertexColor, -1600, 1800)
    ins = ["BC", "ARM", "Nrm", "DBC", "DN", "Grime", "Leak", "Damp", "Wt", "Tint", "TintAmount", "TintBase", "GrimeColor", "RoughMul",
           "RoughAdd", "MetalMul", "MetalAdd", "NormalStrength", "AOStrength", "DampOn", "DamageOn", "LeakOn"]
    wc = g.custom(-900, 300, WEATHER_CODE, ins, F3, extra=[("Rough", F1), ("Metal", F1), ("AO", F1), ("NrmOut", F3)], desc="KitWeather")
    g.c(bc, "RGB", wc, "BC"); g.c(arm, "RGB", wc, "ARM"); g.c(nm, "RGB", wc, "Nrm"); g.c(dbc, "RGB", wc, "DBC")
    g.c(dn, "RGB", wc, "DN"); g.c(gr, "RGB", wc, "Grime"); g.c(lk, "RGBA", wc, "Leak"); g.c(vc, "G", wc, "Damp")
    params = [("Weathering", 1.0, "Wt"), ("TintAmount", 0.0, "TintAmount"), ("TintBase", 0.42, "TintBase"), ("RoughMul", 1.0, "RoughMul"),
              ("RoughAdd", 0.0, "RoughAdd"), ("MetalMul", 1.0, "MetalMul"), ("MetalAdd", 0.0, "MetalAdd"),
              ("NormalStrength", 1.0, "NormalStrength"), ("AOStrength", 1.0, "AOStrength"), ("VertexDamp", 0.0, "DampOn"),
              ("Damage", 0.0, "DamageOn"), ("Leaks", 1.0, "LeakOn")]
    y = -400
    for nm_, dv, pin in params:
        p = g.scalar(nm_, dv, -1250, y)
        g.c(p, "", wc, pin)
        y += 70
    tint = g.vec("Tint", (1, 1, 1, 1), -1250, y); g.c(tint, "", wc, "Tint")
    gcol = g.vec("GrimeColor", (0.42, 0.38, 0.33, 1), -1250, y + 90); g.c(gcol, "", wc, "GrimeColor")
    g.out(wc, "", unreal.MaterialProperty.MP_BASE_COLOR)
    g.out(wc, "Rough", unreal.MaterialProperty.MP_ROUGHNESS)
    g.out(wc, "Metal", unreal.MaterialProperty.MP_METALLIC)
    g.out(wc, "AO", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)
    g.out(wc, "NrmOut", unreal.MaterialProperty.MP_NORMAL)
    MEL.recompile_material(m)
    K.save(m)
    L("KIT M_Kit_Surface built; basecolor <- %s" % MEL.get_material_property_input_node(m, unreal.MaterialProperty.MP_BASE_COLOR))
    return m


# ------------------------------------------------------------------------------------------------ M_Kit_Glass (interior mapping)
GLASS_CODE = r"""
// pane UV 0..1 (u right, v down); V = camera vector in tangent space (x = +u, y = +v (down), z = out of the glass)
float sx = max(SizeX, 0.05), sz = max(SizeZ, 0.05);
float h = frac(sin(dot(Pos.xyz * 0.0137 + Variant, float3(12.9898, 78.233, 37.719))) * 43758.5453);
float h2 = frac(h * 7.31 + 0.17), h3 = frac(h * 13.7 + 0.61), h4 = frac(h * 3.17 + 0.43);
float3 ro = float3(UV.x * sx, UV.y * sz, 0.0);
float3 vd = normalize(V);
float3 rd = float3(-vd.x, -vd.y, max(vd.z, 0.02));
float x0 = -RoomMargin, x1 = sx + RoomMargin, y0 = -0.5, y1 = sz + SillDrop, dep = RoomDepth * (0.8 + 0.4 * h3);
float tx = rd.x > 0 ? (x1 - ro.x) / rd.x : (x0 - ro.x) / min(rd.x, -1e-4);
float ty = rd.y > 0 ? (y1 - ro.y) / rd.y : (y0 - ro.y) / min(rd.y, -1e-4);
float td = dep / rd.z;
float t = min(min(tx, ty), td);
float3 p = ro + rd * t;
float3 wallc = lerp(lerp(float3(0.62, 0.58, 0.50), float3(0.50, 0.55, 0.56), step(0.5, h)), float3(0.66, 0.60, 0.48), step(0.75, h2));
wallc *= WallTint;
float3 col;
float dfrac = saturate(p.z / dep);
if (t == td) {
    col = wallc;
    float cx = (x0 + x1) * 0.5 + (h2 - 0.5) * (x1 - x0) * 0.5;
    if (abs(p.x - cx) < 0.45 + 0.3 * h4 && p.y > y1 - 2.1 && p.y < y1 - 0.2) col *= lerp(0.35, 0.75, h3);   // door / cabinet
    if (p.y > y1 - 0.85 && abs(p.x - (x0 + x1) * 0.5 + (h - 0.5) * 1.5) < 0.9) col = lerp(col, float3(0.25, 0.18, 0.13), 0.8); // furniture
} else if (t == ty) {
    if (rd.y > 0) { float pl = frac(p.x * 5.0); col = float3(0.20, 0.13, 0.08) * lerp(0.8, 1.0, step(0.06, pl)) * FloorTint; }
    else col = float3(0.78, 0.77, 0.74);
} else {
    col = wallc * 0.85;
    if (p.y > y1 - 0.9 && p.z > dep * 0.35) col = lerp(col, float3(0.22, 0.17, 0.12), 0.7);
}
float shade = lerp(1.0, 0.45, dfrac);
// blinds / curtains on the glass plane
float blind = step(h4, BlindChance) * (0.15 + 0.7 * h2);
float isBlind = step(UV.y, blind);
float3 blindc = lerp(float3(0.82, 0.80, 0.74), float3(0.55, 0.45, 0.35), step(0.6, h3));
float lit = step(1.0 - LitFraction, h);
float3 lampc = lerp(float3(1.0, 0.78, 0.52), float3(0.92, 0.95, 1.0), CoolLight);
float ceilglow = lerp(1.0, 0.55, saturate((p.y - y0) / (y1 - y0)));
float3 interior = col * shade;
Emis = Night * lit * NightBright * lampc * lerp(interior * ceilglow, blindc * 0.55, isBlind);
return lerp(interior * DayBright, blindc * 0.5, isBlind);
"""


def build_glass(mpc_):
    m = fresh_material("M_Kit_Glass", MATS + "/Master")
    g = G(m)
    tc = g.n(unreal.MaterialExpressionTextureCoordinate, -1800, 0)
    cam = g.n(unreal.MaterialExpressionCameraVectorWS, -2000, 150)
    camt = g.n(unreal.MaterialExpressionTransform, -1800, 150,
               transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
               transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    g.c(cam, "", camt, "")
    op = g.n(unreal.MaterialExpressionObjectPositionWS, -1800, 300)
    ux = g.n(unreal.MaterialExpressionConstant3Vector, -2200, 420, constant=unreal.LinearColor(1, 0, 0, 0))
    uz = g.n(unreal.MaterialExpressionConstant3Vector, -2200, 540, constant=unreal.LinearColor(0, 0, 1, 0))
    tx = g.n(unreal.MaterialExpressionTransform, -2000, 420,
             transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
             transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    tz = g.n(unreal.MaterialExpressionTransform, -2000, 540,
             transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
             transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    g.c(ux, "", tx, ""); g.c(uz, "", tz, "")
    lx = g.n(unreal.MaterialExpressionLength, -1800, 420); g.c(tx, "", lx, "")
    lz = g.n(unreal.MaterialExpressionLength, -1800, 540); g.c(tz, "", lz, "")
    ins = ["UV", "V", "Pos", "SizeX", "SizeZ", "Night", "RoomDepth", "RoomMargin", "SillDrop", "LitFraction", "NightBright", "DayBright",
           "BlindChance", "CoolLight", "WallTint", "FloorTint", "Variant"]
    cu = g.custom(-1200, 200, GLASS_CODE, ins, F3, extra=[("Emis", F3)], desc="KitInterior")
    g.c(tc, "", cu, "UV"); g.c(camt, "", cu, "V"); g.c(op, "", cu, "Pos"); g.c(lx, "", cu, "SizeX"); g.c(lz, "", cu, "SizeZ")
    cp = g.n(unreal.MaterialExpressionCollectionParameter, -1600, 700, collection=mpc_, parameter_name="NightFactor")
    g.c(cp, "", cu, "Night")
    y = 800
    for nm_, dv in (("RoomDepth", 4.5), ("RoomMargin", 0.9), ("SillDrop", 0.95), ("LitFraction", 0.45), ("NightBright", 6.0),
                    ("DayBright", 0.22), ("BlindChance", 0.45), ("CoolLight", 0.0), ("Variant", 0.0)):
        p = g.scalar(nm_, dv, -1600, y)
        g.c(p, "", cu, nm_)
        y += 70
    wt = g.vec("WallTint", (1, 1, 1, 1), -1600, y); g.c(wt, "", cu, "WallTint")
    ft = g.vec("FloorTint", (1, 1, 1, 1), -1600, y + 90); g.c(ft, "", cu, "FloorTint")
    g.out(cu, "", unreal.MaterialProperty.MP_BASE_COLOR)
    g.out(cu, "Emis", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    r = g.scalar("Roughness", 0.04, -600, 400); g.out(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
    s = g.scalar("Specular", 0.6, -600, 480); g.out(s, "", unreal.MaterialProperty.MP_SPECULAR)
    MEL.recompile_material(m)
    K.save(m)
    L("KIT M_Kit_Glass built")
    return m


# ------------------------------------------------------------------------------------------------ lamps (emissive)
def build_emissive(mpc_):
    m = fresh_material("M_Kit_Lamp", MATS + "/Master")
    g = G(m)
    col = g.vec("LampColor", (1.0, 0.72, 0.42, 1), -900, 0)
    br = g.scalar("LampBright", 40.0, -900, 120)
    dayc = g.vec("DayColor", (0.75, 0.72, 0.62, 1), -900, 240)
    cp = g.n(unreal.MaterialExpressionCollectionParameter, -900, 360, collection=mpc_, parameter_name="NightFactor")
    m1 = g.n(unreal.MaterialExpressionMultiply, -650, 60); g.c(col, "", m1, "A"); g.c(br, "", m1, "B")
    m2 = g.n(unreal.MaterialExpressionMultiply, -450, 120); g.c(m1, "", m2, "A"); g.c(cp, "", m2, "B")
    g.out(m2, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    g.out(dayc, "", unreal.MaterialProperty.MP_BASE_COLOR)
    r = g.scalar("Roughness", 0.15, -450, 300); g.out(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.recompile_material(m)
    K.save(m)
    return m


# ------------------------------------------------------------------------------------------------ decals
def build_decals():
    m = fresh_material("M_Kit_Decal", MATS + "/Master")
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    g = G(m)
    bc = g.tex("BaseColorTex", K.load(TEXD + "/Decals/T_Kit_Decal_RoadLines_BCA"), -900, 0, ST_COL)
    nm = g.tex("NormalTex", K.load(TEXD + "/Decals/T_Kit_Decal_RoadLines_N"), -900, 300, ST_NRM)
    arm = g.tex("ARMTex", K.load(TEXD + "/Decals/T_Kit_Decal_RoadLines_ARM"), -900, 600, ST_MSK)
    tint = g.vec("Tint", (1, 1, 1, 1), -900, 900)
    op = g.scalar("Opacity", 1.0, -900, 1000)
    mb = g.n(unreal.MaterialExpressionMultiply, -500, 0); g.c(bc, "RGB", mb, "A"); g.c(tint, "", mb, "B")
    mo = g.n(unreal.MaterialExpressionMultiply, -500, 200); g.c(bc, "A", mo, "A"); g.c(op, "", mo, "B")
    g.out(mb, "", unreal.MaterialProperty.MP_BASE_COLOR)
    g.out(mo, "", unreal.MaterialProperty.MP_OPACITY)
    g.out(nm, "RGB", unreal.MaterialProperty.MP_NORMAL)
    g.out(arm, "G", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.recompile_material(m)
    K.save(m)
    mm = fresh_material("M_Kit_DecalMask", MATS + "/Master")
    mm.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    mm.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    g = G(mm)
    tc = g.n(unreal.MaterialExpressionTextureCoordinate, -1400, 0)
    lk = g.tex("MaskTex", K.load(TEXD + "/Weathering/T_Kit_Leaks"), -1100, 0, ST_LIN)
    g.c(tc, "", lk, "UVs")
    ch = g.vec("Channel", (1, 0, 0, 0), -1100, 300)
    dot = g.n(unreal.MaterialExpressionDotProduct, -800, 100); g.c(lk, "RGBA", dot, "A"); g.c(ch, "", dot, "B")
    # soft border so square decal boxes never show edges
    code = "float2 d = abs(UV - 0.5) * 2.0; float e = saturate((1.0 - max(d.x, d.y)) * Soft); return saturate(M * Gain) * e * Opacity;"
    cu = g.custom(-500, 100, code, ["UV", "M", "Gain", "Soft", "Opacity"], F1, desc="KitMask")
    g.c(tc, "", cu, "UV"); g.c(dot, "", cu, "M")
    for nm_, dv, y in (("Gain", 1.3, 300), ("Soft", 6.0, 380), ("Opacity", 0.85, 460)):
        p = g.scalar(nm_, dv, -800, y); g.c(p, "", cu, nm_)
    col = g.vec("DecalColor", (0.12, 0.10, 0.08, 1), -500, -200)
    g.out(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    g.out(cu, "", unreal.MaterialProperty.MP_OPACITY)
    r = g.scalar("Roughness", 0.75, -500, 300); g.out(r, "", unreal.MaterialProperty.MP_ROUGHNESS)
    MEL.recompile_material(mm)
    K.save(mm)
    return m, mm


# ------------------------------------------------------------------------------------------------ instances
def lin(hexs):
    return K.srgb_hex(hexs)


def surf_mi(name, folder, set_, scalars=None, vectors=None, extra_tex=None, rec_keys=()):
    tex = {"BaseColorTex": T(set_, "BC"), "NormalTex": T(set_, "N"), "ARMTex": T(set_, "ARM")}
    tex.update(extra_tex or {})
    mi = K.make_mi(name, MATS + "/Master/M_Kit_Surface", folder, scalars=scalars, vectors=vectors, textures=tex)
    p = mi.get_path_name().split(".")[0]
    for k in rec_keys:
        REC[k] = p
    return mi


def build_instances(glass_m, lamp_m, decal_m, mask_m):
    FAC = MATS + "/Facade"
    # plaster render per colour x weathering (tinted stucco, rising damp, damage at W2)
    for cname, hexs in KL.COLOURS.items():
        for w in (0, 1, 2):
            surf_mi("MI_Kit_Plaster_%s_W%d" % (cname.capitalize(), w), FAC, "Stucco",
                    scalars={"UVScale": 0.5, "TintAmount": 0.88, "TintBase": 0.419, "Weathering": w, "VertexDamp": 1, "Damage": 1,
                             "RoughAdd": 0.0, "NormalStrength": 0.8},
                    vectors={"Tint": lin(hexs)}, rec_keys=["Render/%s/%d" % (cname, w)] + (["Render/%s" % cname] if w == 1 else []))
    for w in (0, 1, 2):
        REC["Render/%d" % w] = REC["Render/cream/%d" % w]
    REC["Render"] = REC["Render/cream/1"]
    surf_mi("MI_Kit_Plaster_Inner", FAC, "PlasterSmooth", scalars={"UVScale": 0.5, "TintAmount": 0.6, "TintBase": 0.373, "Weathering": 0,
                                                                     "Leaks": 0},
            vectors={"Tint": lin("#D9D2C3")}, rec_keys=["Inner"])
    # stone trims (limestone-ish sandstone), rusticated ground floor
    for w in (0, 1, 2):
        surf_mi("MI_Kit_Stone_Trim_W%d" % w, FAC, "Sandstone",
                scalars={"UVScale": 0.7, "TintAmount": 0.55, "TintBase": 0.405, "Weathering": w, "VertexDamp": 1, "NormalStrength": 0.6},
                vectors={"Tint": lin("#D6CCB4")}, rec_keys=["Stone/%d" % w] + (["Stone"] if w == 1 else []))
        surf_mi("MI_Kit_Stone_Rustic_W%d" % w, FAC, "SandstoneRustic",
                scalars={"UVScale": 0.35, "TintAmount": 0.35, "TintBase": 0.39, "Weathering": w, "VertexDamp": 1, "RoughAdd": 0.2},
                vectors={"Tint": lin("#D2C8B2")}, rec_keys=["Rustic/%d" % w] + (["Rustic"] if w == 1 else []))
    # painted timber window frames / shopfront joinery: white by default, dark green / oxblood per colour set
    frames = {"white": "#E8E6DF", "green": "#2F4A3A", "oxblood": "#5A2522", "grey": "#5B6166"}
    for fn, hexs in frames.items():
        surf_mi("MI_Kit_WoodFrame_%s" % fn.capitalize(), FAC, "PaintedPlanks",
                scalars={"UVScale": 1.0, "TintAmount": 0.92, "TintBase": 0.197, "Weathering": 0, "Leaks": 0, "NormalStrength": 0.4,
                         "RoughMul": 0.6},
                vectors={"Tint": lin(hexs)}, rec_keys=["Frame/%s" % fn])
    REC["Frame"] = REC["Frame/white"]
    # colour-set aliases (never shadow the trim keys white / green / oxblood / grey that kit.py looks up)
    for cname in ("sage", "greyblue", "cream"):
        REC["Frame/%s" % cname] = REC["Frame/green"] if cname == "cream" else REC["Frame/white"]
    # shutters (painted timber slats), doors (oak), roller shutters
    for fn, hexs in (("Green", "#3E5B45"), ("Blue", "#4D6478"), ("Grey", "#8C8E86"), ("Oxblood", "#6B2B26")):
        surf_mi("MI_Kit_Wood_Shutter_%s" % fn, FAC, "PaintedPlanks",
                scalars={"UVScale": 1.0, "TintAmount": 0.8, "TintBase": 0.197, "Weathering": 1, "NormalStrength": 0.7},
                vectors={"Tint": lin(hexs)}, rec_keys=["Shutter/%s" % fn.lower()])
    REC["Shutter"] = REC["Shutter/green"]
    surf_mi("MI_Kit_Wood_DoorOak", FAC, "Timber", scalars={"UVScale": 0.8, "Weathering": 0, "Leaks": 0, "TintAmount": 0.3, "TintBase": 0.09},
            vectors={"Tint": lin("#4A2E1C")}, rec_keys=["Door"])
    surf_mi("MI_Kit_SheetSteel_Roller", FAC, "RollerShutter", scalars={"UVScale": 0.5, "Weathering": 1}, rec_keys=["Roller"])
    surf_mi("MI_Kit_SheetSteel_PaintedDark", FAC, "MetalPlate",
            scalars={"UVScale": 1.0, "TintAmount": 1.0, "TintBase": 0.035, "MetalMul": 0.0, "MetalAdd": 0.15, "RoughMul": 0.7, "Weathering": 0,
                     "Leaks": 0},
            vectors={"Tint": lin("#2B2D2F")}, rec_keys=["Metal"])
    surf_mi("MI_Kit_Alumin_Panel", FAC, "MetalPlate",
            scalars={"UVScale": 0.5, "TintAmount": 1.0, "TintBase": 0.035, "MetalMul": 0.0, "MetalAdd": 0.85, "RoughMul": 0.5, "Weathering": 0,
                     "Leaks": 0, "NormalStrength": 0.3},
            vectors={"Tint": lin("#8E9399")}, rec_keys=["Panel"])
    surf_mi("MI_Kit_Alumin_Sign", FAC, "MetalPlate",
            scalars={"UVScale": 0.5, "TintAmount": 1.0, "TintBase": 0.035, "MetalMul": 0.0, "MetalAdd": 0.0, "RoughMul": 0.6, "Weathering": 0,
                     "Leaks": 0, "NormalStrength": 0.2},
            vectors={"Tint": lin("#1F2A33")}, rec_keys=["Sign"])
    # roofs
    ROOF = MATS + "/Roof"
    for w in (0, 1, 2):
        surf_mi("MI_Kit_RoofTile_Clay_W%d" % w, ROOF, "ClayPantile", scalars={"UVScale": 0.5, "Weathering": w, "Leaks": 0, "TintAmount": 0.25,
                                                                               "TintBase": 0.085},
                vectors={"Tint": lin("#7A3A22")}, rec_keys=["RoofTile/%d" % w] + (["RoofTile"] if w == 1 else []))
        surf_mi("MI_Kit_Slate_W%d" % w, ROOF, "Slate", scalars={"UVScale": 0.5, "Weathering": w, "Leaks": 0, "TintAmount": 0.85, "TintBase": 0.251,
                                                                 "RoughMul": 0.85},
                vectors={"Tint": lin("#4F555C")}, rec_keys=["Slate/%d" % w] + (["Slate"] if w == 1 else []))
    surf_mi("MI_Kit_Copper_Patina", ROOF, "CopperPatina", scalars={"UVScale": 0.5, "Weathering": 0, "Leaks": 0, "TintAmount": 0.75, "TintBase": 0.066},
            vectors={"Tint": lin("#6E9C8A")}, rec_keys=["Copper"])
    surf_mi("MI_Kit_SheetSteel_Corrugated", ROOF, "Corrugated", scalars={"UVScale": 0.5, "Weathering": 1}, rec_keys=["Corrugated"])
    # masonry / concrete
    surf_mi("MI_Kit_Brick_Red", FAC, "Brick", scalars={"UVScale": 0.5, "Weathering": 1}, rec_keys=["Brick"])
    for w in (0, 1, 2):
        surf_mi("MI_Kit_Concrete_Slab_W%d" % w, FAC, "Concrete", scalars={"UVScale": 0.4, "Weathering": w, "ObjectUV": 1},
                rec_keys=["Concrete/%d" % w] + (["Concrete"] if w == 1 else []))
    PRE = MATS + "/Precast"
    for cname, hexs in KL.PRECAST_COLOURS.items():
        for w in (0, 1, 2):
            surf_mi("MI_Kit_PrecastConcrete_%s_W%d" % (cname.capitalize(), w), PRE, "PrecastConcrete",
                    scalars={"UVScale": 0.33, "TintAmount": 0.6, "TintBase": 0.237, "Weathering": w, "VertexDamp": 1},
                    vectors={"Tint": lin(hexs)}, rec_keys=["Precast/%s/%d" % (cname, w)] + (["Precast/%s" % cname] if w == 1 else []))
    for w in (0, 1, 2):
        REC["Precast/%d" % w] = REC["Precast/concrete/%d" % w]
    REC["Precast"] = REC["Precast/concrete/1"]
    # ground (world-XY UVs): granite setts, granite paving, asphalt
    GR = MATS + "/Ground"
    surf_mi("MI_Kit_Stone_GraniteSetts", GR, "Setts", scalars={"UVScale": 0.5, "WorldXY": 1, "ObjectUV": 0, "Weathering": 1, "Leaks": 0},
            rec_keys=["Ground/setts"])
    surf_mi("MI_Kit_Stone_GranitePaving", GR, "Granite", scalars={"UVScale": 0.5, "WorldXY": 1, "ObjectUV": 0, "Weathering": 1, "Leaks": 0},
            rec_keys=["Ground/paving"])
    surf_mi("MI_Kit_Asphalt_Road", GR, "Asphalt", scalars={"UVScale": 0.25, "WorldXY": 1, "ObjectUV": 0, "Weathering": 1, "Leaks": 0},
            rec_keys=["Ground/asphalt"])
    surf_mi("MI_Kit_Asphalt_Worn", GR, "AsphaltWorn", scalars={"UVScale": 0.25, "WorldXY": 1, "ObjectUV": 0, "Weathering": 1, "Leaks": 0},
            rec_keys=["Ground/asphalt_worn"])
    REC["Paving"] = REC["Ground/paving"]
    surf_mi("MI_Kit_Concrete_RoofDeck", ROOF, "Concrete", scalars={"UVScale": 0.3, "WorldXY": 1, "ObjectUV": 0, "Weathering": 1, "Leaks": 0,
                                                                  "TintAmount": 0.3, "TintBase": 0.12},
            vectors={"Tint": lin("#6E6A64")}, rec_keys=["RoofDeck"])
    surf_mi("MI_Kit_Concrete_Paving", GR, "Concrete", scalars={"UVScale": 0.3, "WorldXY": 1, "ObjectUV": 0, "Weathering": 1, "Leaks": 0},
            rec_keys=["Ground/concrete"])
    # clock dial (opal glass): own UVs
    dial = K.load(TEXD + "/Misc/T_Kit_ClockDial")
    mi = K.make_mi("MI_Kit_Glass_ClockFace", MATS + "/Master/M_Kit_Surface", FAC,
                   scalars={"UVScale": 1.0, "ObjectUV": 0, "Weathering": 0, "Leaks": 0, "NormalStrength": 0.0, "RoughMul": 0.0, "RoughAdd": 0.25,
                            "MetalMul": 0.0, "AOStrength": 0.0},
                   textures={"BaseColorTex": dial, "NormalTex": T("Stucco", "N"), "ARMTex": T("Stucco", "ARM")})
    REC["ClockFace"] = mi.get_path_name().split(".")[0]
    # glass
    GL = MATS + "/Glass"
    for nm_, sc, key in (("MI_Kit_Glass_Window", {}, "Glass"),
                         ("MI_Kit_Glass_Shop", {"RoomDepth": 7.0, "RoomMargin": 0.3, "SillDrop": 0.5, "LitFraction": 0.8, "BlindChance": 0.1,
                                                "DayBright": 0.3, "NightBright": 8.0, "Variant": 3.0}, "Glass/shop"),
                         ("MI_Kit_Glass_Office", {"RoomDepth": 6.0, "LitFraction": 0.6, "CoolLight": 1.0, "BlindChance": 0.6, "Variant": 7.0},
                          "Glass/office")):
        mi = K.make_mi(nm_, glass_m, GL, scalars=sc)
        REC[key] = mi.get_path_name().split(".")[0]
    mi = K.make_mi("MI_Kit_Glass_Lamp", lamp_m, GL)
    REC["Lamp"] = mi.get_path_name().split(".")[0]
    # decals
    DE = MATS + "/Decals"
    for nm_ in ("RoadLines", "AsphaltPatch", "Manhole"):
        mi = K.make_mi("MI_Kit_Decal_%s" % nm_, decal_m, DE, textures={"BaseColorTex": TEXD + "/Decals/T_Kit_Decal_%s_BCA" % nm_,
                                                                         "NormalTex": TEXD + "/Decals/T_Kit_Decal_%s_N" % nm_,
                                                                         "ARMTex": TEXD + "/Decals/T_Kit_Decal_%s_ARM" % nm_})
        REC["Decal/%s" % nm_.lower()] = mi.get_path_name().split(".")[0]
    for i, ch in enumerate(((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1))):
        mi = K.make_mi("MI_Kit_Decal_Leak%d" % (i + 1), mask_m, DE, vectors={"Channel": ch})
        REC["Decal/leak%d" % (i + 1)] = mi.get_path_name().split(".")[0]
    mi = K.make_mi("MI_Kit_Decal_Grime", mask_m, DE, vectors={"Channel": (0.5, 0.5, 0, 0), "DecalColor": (0.09, 0.08, 0.065, 1)},
                   scalars={"Gain": 1.1, "Soft": 2.0, "Opacity": 0.7}, textures={"MaskTex": TEXD + "/Weathering/T_Kit_GrimeNoise"})
    REC["Decal/grime"] = mi.get_path_name().split(".")[0]


def main():
    import_textures()
    c = mpc()
    surf = build_surface()
    glass = build_glass(c)
    lamp = build_emissive(c)
    dec, mask = build_decals()
    build_instances(glass, lamp, dec, mask)
    out = "C:/Users/confido_employee/ue_scripts/maps/kit/records/materials.json"
    tmp = out + ".tmp"
    with open(tmp, "w") as f:
        json.dump(REC, f, indent=1, sort_keys=True)
    os.replace(tmp, out)
    # verify a couple of MI params
    mi = K.load(REC["Render/oxide/2"])
    L("KIT check oxide W2 tint %s weathering %s" % (MEL.get_material_instance_vector_parameter_value(mi, "Tint"),
                                                   MEL.get_material_instance_scalar_parameter_value(mi, "Weathering")))
    bl = K.load(K.KIT + "/Blockout/MI_KitBlock_Plaster")
    if bl:
        L("KIT check blockout plaster Color %s" % MEL.get_material_instance_vector_parameter_value(bl, "Color"))
    L("KIT MATERIALS DONE %d records" % len(REC))


main()
