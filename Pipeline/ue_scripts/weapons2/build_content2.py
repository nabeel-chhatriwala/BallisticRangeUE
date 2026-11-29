# Weapons agent (round 2, "AAA pass"): /Game/BRWeapons/** content.
#   M_BR_Gun  (rebuilt in place; the MI_Gun_* keep their paths)  hero gun master = port of the Godot gun_pbr / gun_scan /
#             p17_scan shaders: baked albedo / ARM / normal + material-class micro detail (detail_array, 8 layers, object-space
#             triplanar: anodised Al, coated steel, phosphate, bare steel, polymer, rubber, cerakote), wood pore / fibre detail
#             along the grain, large-scale value / sheen clouds, handling zones (rubbed bluing, worn shellac), blued finish,
#             dust-speck fix, specular AA, metal roughness floor. Used with static AND skeletal meshes (no usage warning).
#   M_BR_Arms (new) glove / sleeve: baked albedo / ORM (B = material id) / normal + per-id micro detail from detail_arms
#             (7 layers, UV space, metric UVs), cloth fuzz (Cloth shading model) per id, cavity grime, macro clouds, spec AA.
#   M_BR_Skin (new) forearm skin: tiling albedo / normal, mottling, pore detail, subsurface profile.
#   MI_Arms_<slot> for the fp_arms_mesh slots.
# Usage:  BRW_ONLY=mat|arms|fx|audio (default all)   ue-py-gpu /mnt/c/Users/confido_employee/ue_scripts/weapons2/build_content2.py
import os, unreal
L = unreal.log
MEL = unreal.MaterialEditingLibrary
AT = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
MP = unreal.MaterialProperty
ROOT = "/Game/BRWeapons"
MDIR = ROOT + "/Materials"
TEX = "/Game/Imported/Textures/guns/"
ATEX = "/Game/Imported/Textures/arms/"
ONLY = os.environ.get("BRW_ONLY", "")


def want(k):
    """BRW_ONLY: empty = everything, else a comma list (mpc,mat,arms,fx,audio,scope)."""
    return not ONLY or k in ONLY.split(",")
F1, F2, F3, F4 = (unreal.CustomMaterialOutputType.CMOT_FLOAT1, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                  unreal.CustomMaterialOutputType.CMOT_FLOAT3, unreal.CustomMaterialOutputType.CMOT_FLOAT4)
ST = unreal.MaterialSamplerType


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


def texobj(m, name, t, stype, x, y):
    e = E(m, unreal.MaterialExpressionTextureObjectParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("texture", t)
    e.set_editor_property("sampler_type", stype)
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
            L("BRW2 WIRE FAILED %s.%s -> %s" % (src.get_name(), out, name))


def new_mat(name, folder=MDIR):
    path = folder + "/" + name
    if eal.does_asset_exist(path):
        m = eal.load_asset(path)
        MEL.delete_all_material_expressions(m)
        return m
    return AT.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())


def usage(m, flags):
    for f in flags:
        try:
            m.set_editor_property(f, True)
        except Exception as ex:
            L("BRW2 usage %s: %s" % (f, ex))


def stype_of(t, kind):
    cs = t.get_editor_property("compression_settings")
    if kind == "normal" and cs == unreal.TextureCompressionSettings.TC_NORMALMAP:
        return ST.SAMPLERTYPE_NORMAL
    if cs == unreal.TextureCompressionSettings.TC_MASKS:
        return ST.SAMPLERTYPE_MASKS
    return ST.SAMPLERTYPE_COLOR if t.get_editor_property("srgb") else ST.SAMPLERTYPE_LINEAR_COLOR


def save(a):
    eal.save_loaded_asset(a)


def make_mi(name, parent, scalars=None, vectors=None, textures=None):
    path = MDIR + "/" + name
    mi = eal.load_asset(path) if eal.does_asset_exist(path) else None
    if mi is None:
        mi = AT.create_asset(name, MDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    MEL.clear_all_material_instance_parameters(mi)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(*v))
    for k, v in (textures or {}).items():
        MEL.set_material_instance_texture_parameter_value(mi, k, v)
    MEL.update_material_instance(mi)
    save(mi)
    return mi


# --------------------------------------------------------------------------------------------- viewmodel fill (round 3)
# MPC_BR_Viewmodel (set every frame by ABRWeaponCharacter::UpdateViewmodelLight): an exposure-relative ambient floor +
# fallback sky / sun reflection added as emissive on the gun / arms / skin masters, divided by the current eye
# adaptation so the viewmodel never collapses to a black silhouette whatever the exposure (backlit golden hour, shed).
MPC_PATH = MDIR + "/MPC_BR_Viewmodel"
VM_FILL = r"""
float3 n = normalize(N);
float3 v = normalize(V);
float up = saturate(n.z * 0.5 + 0.5);
float3 sky = Sky.rgb;
float3 diff = Base * (1.0 - Metal) * sky * lerp(0.3, 1.0, up) * Amb;
float3 r = reflect(-v, n);
float3 env = sky * lerp(0.18, 1.0, saturate(r.z * 0.5 + 0.5));
float ro = saturate(Rough);
float3 sd = SunD.xyz;
sd = sd / max(length(sd), 1e-4);
float sp = pow(saturate(dot(r, sd)), lerp(500.0, 6.0, ro)) * lerp(3.0, 0.12, ro);
float3 F0 = lerp(float3(0.04, 0.04, 0.04), Base, Metal);
float fr = pow(1.0 - saturate(dot(n, v)), 5.0);
float3 F = F0 + (1.0 - F0) * fr * (1.0 - ro);
float3 spec = F * (env * (1.0 - 0.7 * ro) + Sun.rgb * sp) * EnvK;
return max(diff + spec, 0.0) * AO / max(EA, 1e-6);
"""


def ensure_mpc():
    if eal.does_asset_exist(MPC_PATH):
        mpc = eal.load_asset(MPC_PATH)
    else:
        mpc = AT.create_asset("MPC_BR_Viewmodel", MDIR, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
    have_s = [p.get_editor_property("parameter_name") for p in mpc.get_editor_property("scalar_parameters")]
    have_v = [p.get_editor_property("parameter_name") for p in mpc.get_editor_property("vector_parameters")]
    sp = list(mpc.get_editor_property("scalar_parameters"))
    vp = list(mpc.get_editor_property("vector_parameters"))
    changed = False
    for n, v in [("Ambient", 0.3), ("Env", 0.4)]:
        if n not in [str(x) for x in have_s]:
            p = unreal.CollectionScalarParameter()
            p.set_editor_property("parameter_name", n)
            p.set_editor_property("default_value", v)
            sp.append(p); changed = True
    for n, v in [("SkyColor", (0.62, 0.75, 1.1, 1)), ("SunColor", (1, 0.8, 0.6, 1)), ("SunDir", (0, -0.6, 0.8, 0))]:
        if n not in [str(x) for x in have_v]:
            p = unreal.CollectionVectorParameter()
            p.set_editor_property("parameter_name", n)
            p.set_editor_property("default_value", unreal.LinearColor(*v))
            vp.append(p); changed = True
    if changed:
        mpc.set_editor_property("scalar_parameters", sp)
        mpc.set_editor_property("vector_parameters", vp)
        save(mpc)
    L("BRW2 MPC_BR_Viewmodel scalars %s vectors %s" % ([str(p.get_editor_property("parameter_name")) for p in mpc.get_editor_property("scalar_parameters")],
                                                     [str(p.get_editor_property("parameter_name")) for p in mpc.get_editor_property("vector_parameters")]))
    return mpc


def add_vm_fill(m, base, base_out, metal, metal_out, rough, rough_out, ao, ao_out, x=-300, y=500):
    """Emissive = exposure-relative ambient floor + fallback sky reflection (see VM_FILL)."""
    mpc = ensure_mpc()

    def cp(name, yy):
        e = E(m, unreal.MaterialExpressionCollectionParameter, x - 400, yy)
        e.set_editor_property("collection", mpc)
        e.set_editor_property("parameter_name", name)
        return e
    nrm = E(m, unreal.MaterialExpressionPixelNormalWS, x - 400, y)
    cam = E(m, unreal.MaterialExpressionCameraVectorWS, x - 400, y + 60)
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, x - 400, y + 120)
    P = {"Amb": cp("Ambient", y + 180), "EnvK": cp("Env", y + 240), "Sky": cp("SkyColor", y + 300), "Sun": cp("SunColor", y + 360),
         "SunD": cp("SunDir", y + 420)}
    c = custom(m, VM_FILL, ["Base", "Metal", "Rough", "AO", "N", "V", "EA"] + list(P), F3, x, y, "vm_fill")
    wire(m, c, [("Base", base, base_out), ("Metal", metal, metal_out), ("Rough", rough, rough_out), ("AO", ao, ao_out), ("N", nrm, ""),
                ("V", cam, ""), ("EA", ea, "")] + [(k, v, "") for k, v in P.items()])
    MEL.connect_material_property(c, "", MP.MP_EMISSIVE_COLOR)
    return c


# ------------------------------------------------------------------------------------------------------------------ gun
# Node 1: samples + classes + micro detail. Local position / normal are mesh-local UE cm (glTF bake: local = Godot gun
# (x, z, y) * 100, so the wood grain (Godot gun Z) runs along local Y).
GUN_N1 = r"""
struct H {
  float3 enc(float3 c) { c = saturate(c); return lerp(1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, c * 12.92, step(c, 0.0031308)); }
  float4 enc4(float4 c) { return float4(enc(c.rgb), c.a); }
};
H h;
// per class 0..9: 0 none 1 anodised Al 2 coated steel 3 phosphate 4 bare steel 5 polymer 6 rubber 7 cerakote 8 wood 9 cloth
static const float DT[10] = {1.6, 1.6, 1.6, 1.6, 1.6, 2.4, 2.4, 3.2, 1.0, 1.0};
static const float DN[10] = {0.0, 0.22, 0.3, 0.45, 0.3, 0.4, 0.35, 0.25, 0.0, 0.0};
static const float DR[10] = {0.0, 0.10, 0.10, 0.16, 0.08, 0.12, 0.08, 0.07, 0.0, 0.0};
static const float DA[10] = {0.0, 0.18, 0.15, 0.25, 0.10, 0.18, 0.15, 0.08, 0.0, 0.0};
static const float DM[10] = {0.0, 0.10, 0.08, 0.10, 0.05, 0.10, 0.06, 0.16, 0.10, 0.12};
static const float RM[10] = {1.0, 0.82, 0.85, 1.0, 1.0, 0.95, 1.0, 0.95, 1.0, 1.0};
float4 alb = Alb.Sample(AlbSampler, UV);
float3 arm = ArmIsMasks > 0.5 ? ArmM.Sample(ArmMSampler, UV).rgb : h.enc(ArmC.Sample(ArmCSampler, UV).rgb);
float armLo = ArmIsMasks > 0.5 ? ArmM.SampleLevel(ArmMSampler, UV, 6).g : h.enc(ArmC.SampleLevel(ArmCSampler, UV, 6).rgb).g;
float2 nxy = Nrm.Sample(NrmSampler, UV).xy * 2.0 - 1.0;
nxy.y *= (1.0 - 2.0 * FlipGreen);
nxy *= NormalStrength;
Nt = normalize(float3(nxy, sqrt(saturate(1.0 - dot(nxy, nxy)))));
float3 a = alb.rgb;
float metal = arm.b;
float rough = arm.g;
int cls = (int)FallbackCls;
if (ClsMode > 0.5 && ClsMode < 1.5) cls = clamp((int)(alb.a * 7.0 + 0.5), 0, 7);
if (ClsMode > 1.5 && ClsMode < 2.5) {
  uint cw, ch; ClsT.GetDimensions(cw, ch);
  float cv = h.enc(ClsT.Load(int3(frac(UV) * float2(cw, ch), 0)).rgb).r;
  cls = clamp((int)(cv * 15.0 + 0.5), 0, 9);
}
if (ClsMode > 2.5) cls = metal > 0.5 ? 2 : 0;     // p17 scan: metal -> fine grind / oxide, wood -> scan only
if (RoughContrast != 1.0) rough = armLo + (rough - armLo) * RoughContrast;
rough *= RM[cls] * RoughScale;
// p17 scan: blued finish over the scan's bare grey steel; bright worn texels keep their F0 (edge / handling wear)
float lum = dot(a, float3(0.2126, 0.7152, 0.0722));
if (FinishDark < 0.999) {
  float km = smoothstep(0.3, 0.7, metal);
  float wear = smoothstep(WearLo, WearHi, lum);
  float3 fin = a * FinishDark * FinishTint.rgb;
  a = lerp(a, lerp(fin, a, wear), km);
}
if (DustFix > 0.0) {
  float mx = max(a.r, max(a.g, a.b));
  float sat = (mx - min(a.r, min(a.g, a.b))) / max(mx, 1e-3);
  float dust = smoothstep(0.35, 0.6, sat) * smoothstep(0.3, 0.7, metal) * DustFix;
  metal = lerp(metal, 0.0, dust); rough = lerp(rough, 0.8, dust);
}
float3 dObj = 0;
float3 w = pow(abs(normalize(LN)), 4.0); w /= (w.x + w.y + w.z);
float4 d = float4(0.5, 0.5, 0.5, 0.5);
float sN = 0, sR = 0, sA = 0;
float3 p = LP;
if (cls >= 1 && cls <= 7) {
  float s = 1.0 / DT[cls];
  float L = cls;
  float2 uvs[3] = {p.yz * s, p.xz * s, p.xy * s};
  float4 t[3];
  [unroll] for (int i = 0; i < 3; i++) {
    float2 u = uvs[i];
    float2 lu = float2(frac(u.x), (L + frac(u.y)) / 8.0);
    t[i] = h.enc4(Det.SampleGrad(DetSampler, lu, ddx(u) * float2(1, 0.125), ddy(u) * float2(1, 0.125)));
  }
  float2 g0 = t[0].xy * 2 - 1, g1 = t[1].xy * 2 - 1, g2 = t[2].xy * 2 - 1;
  dObj = w.x * float3(0, g0.x, g0.y) + w.y * float3(g1.x, 0, g1.y) + w.z * float3(g2.x, g2.y, 0);
  d = w.x * t[0] + w.y * t[1] + w.z * t[2];
  sN = DN[cls]; sR = DR[cls]; sA = DA[cls];
}
if (cls == 8) {
  float2 inv = 1.0 / WoodTile.xy;      // (across, along the grain) in cm
  float2 uvs[3] = {float2(p.z * inv.x, p.y * inv.y), float2(p.x, p.z) * inv.x, float2(p.x * inv.x, p.y * inv.y)};
  float4 t[3];
  [unroll] for (int i = 0; i < 3; i++) t[i] = h.enc4(Wood.Sample(WoodSampler, uvs[i]));
  float2 g0 = t[0].xy * 2 - 1, g1 = t[1].xy * 2 - 1, g2 = t[2].xy * 2 - 1;
  dObj = w.x * float3(0, g0.y, g0.x) + w.y * float3(g1.x, 0, g1.y) + w.z * float3(g2.x, g2.y, 0);
  d = w.x * t[0] + w.y * t[1] + w.z * t[2];
  sN = WoodParams.x; sR = WoodParams.y; sA = WoodParams.z;
}
DetLocal = dObj * sN * DetailNormal;
rough += (d.b - 0.5) * 2.0 * sR * DetailRough;
a *= 1.0 + (d.a - 0.5) * 2.0 * sA * DetailAlbedo;
if (Macro > 0.0) {
  float2 mu = MacroUV > 0 ? UV * MacroUV : float2(p.y + p.x, p.z + p.x) * 0.033;
  float2 lu = float2(frac(mu.x), (7.0 + frac(mu.y)) / 8.0);
  float mv = (h.enc4(Det.SampleGrad(DetSampler, lu, ddx(mu) * float2(1, 0.125), ddy(mu) * float2(1, 0.125))).b - 0.5) * 2.0 * Macro;
  a *= 1.0 + mv * DM[cls];
  rough -= mv * DM[cls] * 0.6;
}
// handling zones (local cm): steel bluing rubbed toward bare steel and burnished; wood shellac worn duller / paler
float hp = 0;
float4 hz[4] = {Hz0, Hz1, Hz2, Hz3};
[unroll] for (int k = 0; k < 4; k++) if (hz[k].w > 0) hp = max(hp, 1.0 - smoothstep(hz[k].w * 0.35, hz[k].w, distance(p, hz[k].xyz)));
hp *= HandlePolish;
if (hp > 0) {
  if (cls == 8) { rough = lerp(rough, min(rough + 0.16, 0.75), hp); a *= 1.0 + 0.08 * hp; }
  else if (cls == 2 || cls == 4) { float rub = hp * 0.2; a = lerp(a, float3(0.5, 0.5, 0.51), rub); metal = lerp(metal, 1.0, rub); rough = lerp(rough, rough * 0.8, hp); }
}
// wood: oiled / shellac sheen (no clear-coat model here): a little smoother where the film is intact
if (cls == 8) rough = lerp(rough, rough * (1.0 - WoodParams.w), 1.0 - 0.6 * smoothstep(0.62, 0.85, arm.g));
// plain (untextured) parts
float3 tint = BaseTint.rgb;
if (UseTex < 0.5) { a = float3(1, 1, 1); metal = MetalC; rough = RoughC; arm.r = 1; Nt = float3(0, 0, 1); }
Metal = saturate(metal * MetalScale + (UseTex < 0.5 ? 0 : 0));
Rough = rough;
AO = arm.r;
return saturate(a * tint);
"""
# Node 2: tangent-space normal + detail (already in tangent space) + specular AA + metal roughness floor
GUN_N2 = r"""
float3 n = Nt;
float3 dt = Dt - n * dot(Dt, n);
n = normalize(n + dt);
float3 nw = normalize(mul(n, (float3x3)Parameters.TangentToWorld));
float3 dx = ddx(nw), dy = ddy(nw);
float var = 0.25 * (dot(dx, dx) + dot(dy, dy));
float r = sqrt(saturate(Rough * Rough + min(2.0 * var * SpecAA, 0.2)));
r = max(r, lerp(0.04, SteelFloor, smoothstep(0.25, 0.6, Metal)));
RoughOut = clamp(r, 0.04, 1.0);
return n;
"""


def build_gun_master(texs):
    m = new_mat("M_BR_Gun")
    usage(m, ("used_with_nanite", "used_with_static_lighting", "used_with_skeletal_mesh", "used_with_instanced_static_meshes"))
    m.set_editor_property("two_sided", True)   # the scans are authored double-sided (burlap strips, stamped sheet parts)
    x0 = -1900
    lp = E(m, unreal.MaterialExpressionLocalPosition, x0, -900)
    vn = E(m, unreal.MaterialExpressionVertexNormalWS, x0 - 300, -800)
    ln = E(m, unreal.MaterialExpressionTransform, x0, -800)
    ln.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
    ln.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_LOCAL)
    MEL.connect_material_expressions(vn, "", ln, "")
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, x0, -1000)
    T = {
        "Alb": texobj(m, "BaseColorTex", texs["ar15_albedo"], ST.SAMPLERTYPE_COLOR, x0, -600),
        "ArmC": texobj(m, "ARMTex", texs["ar15_orm"], ST.SAMPLERTYPE_COLOR, x0, -450),
        "ArmM": texobj(m, "ARMMaskTex", texs["m700_scan_arm"], ST.SAMPLERTYPE_MASKS, x0, -300),
        "Nrm": texobj(m, "NormalTex", texs["ar15_normal"], ST.SAMPLERTYPE_NORMAL, x0, -150),
        "ClsT": texobj(m, "ClassTex", texs["m700_scan_cls"], ST.SAMPLERTYPE_COLOR, x0, 0),
        "Det": texobj(m, "DetailArray", texs["detail_array"], ST.SAMPLERTYPE_COLOR, x0, 150),
        "Wood": texobj(m, "WoodDetail", texs["m700_wood_detail"], ST.SAMPLERTYPE_COLOR, x0, 300),
    }
    S = {}
    sc = [("UseTex", 1.0), ("ArmIsMasks", 0.0), ("FlipGreen", 1.0), ("NormalStrength", 1.0), ("ClsMode", 1.0), ("FallbackCls", 1.0),
          ("RoughContrast", 1.0), ("RoughScale", 1.0), ("MetalScale", 1.0), ("FinishDark", 1.0), ("WearLo", 0.19), ("WearHi", 0.33),
          ("DustFix", 0.0), ("DetailNormal", 1.0), ("DetailRough", 1.0), ("DetailAlbedo", 1.0), ("Macro", 1.0), ("MacroUV", 0.0),
          ("HandlePolish", 1.0), ("RoughC", 0.5), ("MetalC", 0.0)]
    for i, (n, v) in enumerate(sc):
        S[n] = scalar(m, n, v, x0 - 600, -1000 + i * 70)
    V = {
        "FinishTint": vec(m, "FinishTint", (0.97, 0.985, 1.02, 1), x0 - 900, -1000),
        "WoodTile": vec(m, "WoodTile", (2.4, 9.6, 0, 0), x0 - 900, -900),
        "WoodParams": vec(m, "WoodParams", (0.45, 0.14, 0.16, 0.25), x0 - 900, -800),   # normal, rough, albedo, sheen
        "BaseTint": vec(m, "BaseTint", (1, 1, 1, 1), x0 - 900, -700),
    }
    for i in range(4):
        V["Hz%d" % i] = vec(m, "Handle%d" % i, (0, 0, 0, 0), x0 - 900, -600 + i * 100)
    n1_inputs = ["UV", "LP", "LN"] + list(T.keys()) + list(S.keys()) + list(V.keys())
    n1 = custom(m, GUN_N1, n1_inputs, F3, -900, -400, "gun_surface",
                outs=[("Nt", F3), ("DetLocal", F3), ("Metal", F1), ("Rough", F1), ("AO", F1)])
    wire(m, n1, [("UV", uv, ""), ("LP", lp, ""), ("LN", ln, "")] + [(k, v, "") for k, v in T.items()] +
         [(k, v, "") for k, v in S.items()] + [(k, v, "RGBA") for k, v in V.items()])
    dt = E(m, unreal.MaterialExpressionTransform, -600, 0)
    dt.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
    dt.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    MEL.connect_material_expressions(n1, "DetLocal", dt, "")
    saa = scalar(m, "SpecAA", 1.0, -600, 200)
    sfl = scalar(m, "SteelFloor", 0.32, -600, 280)
    n2 = custom(m, GUN_N2, ["Nt", "Dt", "Rough", "Metal", "SpecAA", "SteelFloor"], F3, -300, 0, "gun_normal", outs=[("RoughOut", F1)])
    wire(m, n2, [("Nt", n1, "Nt"), ("Dt", dt, ""), ("Rough", n1, "Rough"), ("Metal", n1, "Metal"), ("SpecAA", saa, ""), ("SteelFloor", sfl, "")])
    MEL.connect_material_property(n1, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(n1, "Metal", MP.MP_METALLIC)
    MEL.connect_material_property(n1, "AO", MP.MP_AMBIENT_OCCLUSION)
    MEL.connect_material_property(n2, "", MP.MP_NORMAL)
    MEL.connect_material_property(n2, "RoughOut", MP.MP_ROUGHNESS)
    add_vm_fill(m, n1, "", n1, "Metal", n2, "RoughOut", n1, "AO")
    MEL.recompile_material(m)
    save(m)
    return m


def gz(v):
    """Godot gun-space handling zone (m: x, y, z, r) -> UE mesh-local cm (x, z, y, r)."""
    return (v[0] * 100.0, v[2] * 100.0, v[1] * 100.0, v[3] * 100.0)


# MI -> (albedo, arm, normal, scalars, vectors, extra textures)
GUN = {
    # gun_pbr atlases: class id in albedo alpha
    "p17_atlas": ("p17_albedo", "p17_orm", "p17_normal", {"ClsMode": 1, "RoughContrast": 1.7}, {}, {}),
    "ar15_atlas": ("ar15_albedo", "ar15_orm", "ar15_normal", {"ClsMode": 1, "RoughContrast": 1.7}, {}, {}),
    "m700_atlas": ("m700_albedo", "m700_orm", "m700_normal", {"ClsMode": 1, "RoughContrast": 1.7}, {}, {}),
    "m82_atlas": ("m82_albedo", "m82_orm", "m82_normal", {"ClsMode": 1, "RoughContrast": 1.7}, {}, {}),
    "scope_lr_atlas": ("scope_lr_albedo", "scope_lr_orm", "scope_lr_normal", {"ClsMode": 1, "RoughContrast": 1.5}, {}, {}),
    "scope_lpvo_atlas": ("scope_lpvo_albedo", "scope_lpvo_orm", "scope_lpvo_normal", {"ClsMode": 1, "RoughContrast": 1.5}, {}, {}),
    # p17 scan (P38): blued finish, dust specks dielectric, family from the metallic map
    "p17_scan_atlas": ("p17_scan_diff", "p17_scan_arm", "p17_scan_nor_gl", {"ClsMode": 3, "FinishDark": 0.5, "DustFix": 1.0, "RoughContrast": 1.2}, {}, {}),
    # m700 scan (Mosin-pattern): class map, wood detail along the grain, handling zones from m700_scan_atlas.tres
    "m700_scan_atlas": ("m700_scan_albedo", "m700_scan_arm", "m700_scan_normal", {"ClsMode": 2, "MacroUV": 1.85},
                        {"Handle0": gz((0.014, -0.04, 0.196, 0.065)), "Handle1": gz((0.0, -0.028, -0.29, 0.1)),
                         "Handle2": gz((0.034, -0.029, 0.072, 0.022)), "Handle3": gz((0.0, -0.07, 0.048, 0.04))},
                        {"ClassTex": "m700_scan_cls"}),
    "m700_acc_atlas": ("m700_acc_albedo", "m700_acc_arm", "m700_acc_normal", {"ClsMode": 2, "MacroUV": 1.85}, {}, {"ClassTex": "m700_acc_cls"}),
}
PLAIN = {
    "dark": ({"Roughness": 0.55, "MetalC": 0.2, "RoughC": 0.55, "FallbackCls": 7, "ClsMode": 0}, (0.012, 0.012, 0.013, 1)),
    "lens": ({"RoughC": 0.04, "MetalC": 0.0, "FallbackCls": 0, "ClsMode": 0}, (0.02, 0.03, 0.025, 1)),
    "watch_resin": ({"RoughC": 0.42, "MetalC": 0.0, "FallbackCls": 5, "ClsMode": 0}, (0.035, 0.036, 0.038, 1)),
    "watch_dial": ({"RoughC": 0.6, "MetalC": 0.0, "FallbackCls": 0, "ClsMode": 0}, (0.03, 0.03, 0.035, 1)),
    "watch_glass": ({"RoughC": 0.04, "MetalC": 0.0, "FallbackCls": 0, "ClsMode": 0}, (0.01, 0.012, 0.014, 1)),
    "watch_strap": ({"RoughC": 0.7, "MetalC": 0.0, "FallbackCls": 6, "ClsMode": 0}, (0.03, 0.03, 0.025, 1)),
    # legacy names still referenced by the old arms fallback path
    "glove": ({"RoughC": 0.75, "MetalC": 0.0, "FallbackCls": 6, "ClsMode": 0}, (0.035, 0.034, 0.032, 1)),
    "skin": ({"RoughC": 0.55, "MetalC": 0.0, "FallbackCls": 0, "ClsMode": 0}, (0.48, 0.32, 0.24, 1)),
    "sleeve": ({"RoughC": 0.9, "MetalC": 0.0, "FallbackCls": 0, "ClsMode": 0}, (0.085, 0.09, 0.06, 1)),
}


def build_gun_materials():
    names = set(["detail_array", "m700_wood_detail", "m700_scan_cls", "m700_acc_cls"])
    for k, (a, r, n, s, v, x) in GUN.items():
        names.update([a, r, n]); names.update(x.values())
    texs = {t: eal.load_asset(TEX + t) for t in names}
    m = build_gun_master(texs)
    for k, (a, r, n, s, v, x) in GUN.items():
        nt = texs[n]
        masks = texs[r].get_editor_property("compression_settings") == unreal.TextureCompressionSettings.TC_MASKS
        sc = {"UseTex": 1.0, "FlipGreen": 0.0 if nt.get_editor_property("flip_green_channel") else 1.0, "ArmIsMasks": 1.0 if masks else 0.0}
        sc.update(s)
        tx = {"BaseColorTex": texs[a], ("ARMMaskTex" if masks else "ARMTex"): texs[r], "NormalTex": nt}
        for p, t in x.items():
            tx[p] = texs[t]
        make_mi("MI_Gun_" + k, m, sc, v, tx)
        L("BRW2 MI_Gun_%s %s" % (k, sc))
    for k, (sc, tint) in PLAIN.items():
        s = {"UseTex": 0.0}; s.update(sc)
        make_mi("MI_Gun_" + k, m, s, {"BaseTint": tint})


# ----------------------------------------------------------------------------------------------------------------- arms
ARMS_N = r"""
struct H {
  float3 enc(float3 c) { c = saturate(c); return lerp(1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, c * 12.92, step(c, 0.0031308)); }
  float4 enc4(float4 c) { return float4(enc(c.rgb), c.a); }
};
H h;
float4 layer = IdLayer, tile = IdTile, dnS = IdDN, drS = IdDR, daS = IdDA, shS = IdSheen;
float3 alb = Alb.Sample(AlbSampler, UV).rgb;
float l0 = dot(alb, float3(0.2126, 0.7152, 0.0722));
alb = lerp(float3(l0, l0, l0), alb, Saturation);
float3 orm = h.enc(Orm.Sample(OrmSampler, UV).rgb);
float2 bn = (Nrm.Sample(NrmSampler, UV).xy * 2.0 - 1.0) * NormalScale;
bn.y *= (1.0 - 2.0 * FlipGreen);
float idf = clamp(orm.b * 3.0, 0.0, 3.0);
int i0 = (int)floor(idf + 0.02);
float t = saturate(idf - i0);
int i1 = min(i0 + 1, 3);
float4 d = 0;
float dn = 0, dr = 0, da = 0, sh = 0;
[unroll] for (int k = 0; k < 2; k++) {
  int id = k == 0 ? i0 : i1;
  float wk = k == 0 ? 1.0 - t : t;
  float2 u = UV * UvM / tile[id];
  float2 lu = float2(frac(u.x), (layer[id] + frac(u.y)) / 7.0);
  float4 s = h.enc4(Det.SampleGrad(DetSampler, lu, ddx(u) * float2(1, 1.0 / 7.0), ddy(u) * float2(1, 1.0 / 7.0)));
  d += s * wk; dn += dnS[id] * wk; dr += drS[id] * wk; da += daS[id] * wk; sh += shS[id] * wk;
}
if (Macro > 0.0) {
  float2 u = UV * UvM / MacroTile;
  float2 lu = float2(frac(u.x), (MacroLayer + frac(u.y)) / 7.0);
  float mv = (h.enc4(Det.SampleLevel(DetSampler, lu, 5)).b - 0.5) * 2.0 * Macro;
  alb *= 1.0 + mv * 0.5;
  orm.g = saturate(orm.g + mv * 0.12);
}
if (Cavity > 0.0) {
  float cav = saturate((0.92 - orm.r) * 3.0) * Cavity;
  alb *= 1.0 - cav * 0.35;
  orm.g = lerp(orm.g, 1.0, cav * 0.3);
}
float2 dd = (d.xy * 2.0 - 1.0) * dn;
float3 n = normalize(float3(bn + dd, 1.0));
float3 nw = normalize(mul(n, (float3x3)Parameters.TangentToWorld));
float3 dx = ddx(nw), dy = ddy(nw);
float rough = orm.g * RoughMul + (d.b - 0.5) * 2.0 * dr;
rough = sqrt(saturate(rough * rough + min(0.5 * (dot(dx, dx) + dot(dy, dy)), 0.2)));
Rough = clamp(rough, 0.05, 1.0);
AO = orm.r;
NOut = n;
Fuzz = saturate(sh * 4.0);
FuzzColor = lerp(float3(1, 1, 1), alb * 2.0, SheenTint) * 0.5;
// fibre sheen at grazing angles (Godot RIM): brighten toward the fuzz colour where the surface turns away from the eye
float3 nv = normalize(Parameters.TangentToWorld[2]);
float g = pow(1.0 - saturate(abs(dot(nv, Parameters.CameraVector))), 3.0);
float3 a = saturate(alb * (1.0 + (d.a - 0.5) * 2.0 * da));
return lerp(a, max(a, FuzzColor * 0.6), saturate(sh * 3.0) * g);
"""

SKIN_N = r"""
struct H {
  float3 enc(float3 c) { c = saturate(c); return lerp(1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, c * 12.92, step(c, 0.0031308)); }
  float4 enc4(float4 c) { return float4(enc(c.rgb), c.a); }
};
H h;
float2 uv = UV * UvScale;
float3 alb = Alb.Sample(AlbSampler, uv).rgb * Tone.rgb;
float2 lu1 = UV / 0.09; float4 low = h.enc4(Det.SampleGrad(DetSampler, float2(frac(lu1.x), (1 + frac(lu1.y)) / 7.0), ddx(lu1) * float2(1, 1.0/7), ddy(lu1) * float2(1, 1.0/7)));
float2 lu2 = UV / DetTile; float4 d = h.enc4(Det.SampleGrad(DetSampler, float2(frac(lu2.x), (2 + frac(lu2.y)) / 7.0), ddx(lu2) * float2(1, 1.0/7), ddy(lu2) * float2(1, 1.0/7)));
float blot = (low.b - 0.5) * 2.0;
float3 red = float3(1.0 + 0.5 * Mottling, 1.0 - 0.4 * Mottling, 1.0 - 0.5 * Mottling);
alb *= lerp(2.0 - red, red, saturate(0.5 + blot * 0.6));
float2 bn = (Nrm.Sample(NrmSampler, uv).xy * 2.0 - 1.0) * NormalScale;
bn.y *= (1.0 - 2.0 * FlipGreen);
float2 dn = (d.xy * 2.0 - 1.0) * DetN;
float3 n = normalize(float3(bn + dn, 1.0));
float rough = RoughBase + blot * 0.08 + (d.b - 0.5) * 0.2;
Rough = clamp(rough, 0.3, 0.8);
NOut = n;
return saturate(alb * (1.0 + (d.a - 0.5) * 0.3));
"""


def build_arms():
    at = {t: eal.load_asset(ATEX + t) for t in ["glove_albedo", "glove_orm", "glove_normal", "sleeve_albedo", "sleeve_orm", "sleeve_normal",
                                                 "skin_albedo", "skin_normal", "detail_arms"]}
    m = new_mat("M_BR_Arms")
    usage(m, ("used_with_skeletal_mesh",))
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)   # cloth sheen faked below (CustomData0 not scriptable)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1500, -900)
    T = {"Alb": texobj(m, "AlbedoTex", at["glove_albedo"], ST.SAMPLERTYPE_COLOR, -1500, -700),
         "Orm": texobj(m, "ORMTex", at["glove_orm"], ST.SAMPLERTYPE_COLOR, -1500, -550),
         "Nrm": texobj(m, "NormalTex", at["glove_normal"], ST.SAMPLERTYPE_NORMAL, -1500, -400),
         "Det": texobj(m, "DetailArray", at["detail_arms"], ST.SAMPLERTYPE_COLOR, -1500, -250)}
    S = {n: scalar(m, n, v, -1800, -900 + i * 70) for i, (n, v) in enumerate([
        ("UvM", 0.377), ("NormalScale", 1.0), ("FlipGreen", 1.0), ("RoughMul", 1.0), ("SheenTint", 0.5), ("Macro", 0.2),
        ("MacroTile", 0.08), ("MacroLayer", 1.0), ("Cavity", 0.3), ("Saturation", 1.0)])}
    V = {"IdLayer": vec(m, "IdLayer", (3, 1, 5, 6), -2100, -900), "IdTile": vec(m, "IdTile", (0.008, 0.012, 0.01, 0.006), -2100, -800),
         "IdDN": vec(m, "IdDetailNormal", (0.4, 0.4, 0.22, 0.7), -2100, -700), "IdDR": vec(m, "IdDetailRough", (0.1, 0.12, 0.1, 0.06), -2100, -600),
         "IdDA": vec(m, "IdDetailAlbedo", (0.12, 0.08, 0.05, 0.25), -2100, -500), "IdSheen": vec(m, "IdSheen", (0.1, 0.03, 0.0, 0.14), -2100, -400)}
    n = custom(m, ARMS_N, ["UV"] + list(T) + list(S) + list(V), F3, -800, -500, "arms_surface",
               outs=[("Rough", F1), ("AO", F1), ("NOut", F3), ("Fuzz", F1), ("FuzzColor", F3)])
    wire(m, n, [("UV", uv, "")] + [(k, v, "") for k, v in T.items()] + [(k, v, "") for k, v in S.items()] + [(k, v, "RGBA") for k, v in V.items()])
    MEL.connect_material_property(n, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(n, "Rough", MP.MP_ROUGHNESS)
    MEL.connect_material_property(n, "AO", MP.MP_AMBIENT_OCCLUSION)
    MEL.connect_material_property(n, "NOut", MP.MP_NORMAL)
    # (cloth sheen is faked in ARMS_N: the Cloth shading model's CustomData0 input is not scriptable from Python)
    zero = E(m, unreal.MaterialExpressionConstant, -300, -100)
    MEL.connect_material_property(zero, "", MP.MP_METALLIC)
    add_vm_fill(m, n, "", zero, "", n, "Rough", n, "AO")
    MEL.recompile_material(m); save(m)

    s = new_mat("M_BR_Skin")
    usage(s, ("used_with_skeletal_mesh",))
    s.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SUBSURFACE_PROFILE)
    uv = E(s, unreal.MaterialExpressionTextureCoordinate, -1500, -900)
    T = {"Alb": texobj(s, "AlbedoTex", at["skin_albedo"], ST.SAMPLERTYPE_COLOR, -1500, -700),
         "Nrm": texobj(s, "NormalTex", at["skin_normal"], ST.SAMPLERTYPE_NORMAL, -1500, -400),
         "Det": texobj(s, "DetailArray", at["detail_arms"], ST.SAMPLERTYPE_COLOR, -1500, -250)}
    S = {n: scalar(s, n, v, -1800, -900 + i * 70) for i, (n, v) in enumerate([
        ("UvScale", 25.0), ("DetTile", 0.010), ("Mottling", 0.12), ("RoughBase", 0.48), ("NormalScale", 0.8), ("DetN", 0.45), ("FlipGreen", 1.0)])}
    V = {"Tone": vec(s, "ToneTint", (1, 1, 1, 1), -2100, -900)}
    n = custom(s, SKIN_N, ["UV"] + list(T) + list(S) + list(V), F3, -800, -500, "skin_surface", outs=[("Rough", F1), ("NOut", F3)])
    wire(s, n, [("UV", uv, "")] + [(k, v, "") for k, v in T.items()] + [(k, v, "") for k, v in S.items()] + [(k, v, "RGBA") for k, v in V.items()])
    MEL.connect_material_property(n, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(n, "Rough", MP.MP_ROUGHNESS)
    MEL.connect_material_property(n, "NOut", MP.MP_NORMAL)
    sp = E(s, unreal.MaterialExpressionConstant, -300, -100); sp.set_editor_property("r", 0.35)
    MEL.connect_material_property(sp, "", MP.MP_SPECULAR)
    op = E(s, unreal.MaterialExpressionConstant, -300, 0); op.set_editor_property("r", 0.55)
    MEL.connect_material_property(op, "", MP.MP_OPACITY)   # SSS strength
    z0 = E(s, unreal.MaterialExpressionConstant, -300, 100)
    o1 = E(s, unreal.MaterialExpressionConstant, -300, 160); o1.set_editor_property("r", 1.0)
    add_vm_fill(s, n, "", z0, "", n, "Rough", o1, "")
    MEL.recompile_material(s); save(s)

    def flip(t):
        return 0.0 if t.get_editor_property("flip_green_channel") else 1.0
    make_mi("MI_Arms_glove", m, {"UvM": 0.377, "FlipGreen": flip(at["glove_normal"]), "Macro": 0.2, "MacroTile": 0.08, "Cavity": 0.3},
            {"IdLayer": (3, 1, 5, 6), "IdTile": (0.008, 0.012, 0.01, 0.006), "IdDetailNormal": (0.4, 0.4, 0.22, 0.7),
             "IdDetailRough": (0.1, 0.12, 0.1, 0.06), "IdDetailAlbedo": (0.12, 0.08, 0.05, 0.25), "IdSheen": (0.1, 0.03, 0.0, 0.14)},
            {"AlbedoTex": at["glove_albedo"], "ORMTex": at["glove_orm"], "NormalTex": at["glove_normal"], "DetailArray": at["detail_arms"]})
    make_mi("MI_Arms_sleeve", m, {"UvM": 0.6, "FlipGreen": flip(at["sleeve_normal"]), "Macro": 0.2, "MacroTile": 0.12, "MacroLayer": 4,
                                  "Cavity": 0.4, "SheenTint": 0.45},
            {"IdLayer": (4, 3, 4, 6), "IdTile": (0.02, 0.008, 0.02, 0.006), "IdDetailNormal": (0.6, 0.45, 0.6, 0.7),
             "IdDetailRough": (0.1, 0.1, 0.1, 0.06), "IdDetailAlbedo": (0.1, 0.1, 0.1, 0.22), "IdSheen": (0.08, 0.08, 0.08, 0.14)},
            {"AlbedoTex": at["sleeve_albedo"], "ORMTex": at["sleeve_orm"], "NormalTex": at["sleeve_normal"], "DetailArray": at["detail_arms"]})
    make_mi("MI_Arms_skin", s, {"FlipGreen": flip(at["skin_normal"])}, {"ToneTint": (0.8, 0.66, 0.56, 1)}, {"AlbedoTex": at["skin_albedo"], "NormalTex": at["skin_normal"],
                                                                         "DetailArray": at["detail_arms"]})
    L("BRW2 arms materials done")


# ------------------------------------------------------------------------------------------------------------------- FX
# ISM sprite particles (UBRFxSubsystem): per-instance custom data
#   0 size cm, 1 rotation rad (billboard) | streak pivot (axial), 2-4 rgb, 5 alpha, 6 atlas cell / flipbook 0..1, 7 axial length cm
FXDIR = ROOT + "/FX"
FXTEX = "/Game/Imported/Textures/fx/"
WPO_CODE = r"""
float2 c = UV - 0.5;
float3 R = ResolvedView.ViewToTranslatedWorld[0].xyz;
float3 U = ResolvedView.ViewToTranslatedWorld[1].xyz;
float3 F = ResolvedView.ViewToTranslatedWorld[2].xyz;
float3 o;
if (C7 > 0.0) {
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
ADD_CODE = r"""
float2 uv = JetUV > 0.5 ? float2(UV.y, 1.0 - UV.x) : UV;
float cell = floor(C6 + 0.5);
float2 cc = float2(fmod(cell, Cols), floor(cell / Cols));
float2 tuv = (cc + clamp(uv, 0.003, 0.997)) / float2(Cols, Rows);
float4 t = Tex.Sample(TexSampler, tuv);
float m = t.a;
if (Proc > 1.5) { float r = abs(UV.y - 0.5) * 2.0; m = exp(-r * r * 4.0) * saturate(1.0 - r); t.rgb = 1; }   // round 3: trail ribbon (profile across only)
else if (Proc > 0.5) { float r = length(UV - 0.5) * 2.0; m = exp(-r * r * 6.0) * saturate(1.0 - r); t.rgb = 1; }
float near = saturate((PD - 4.0) / 6.0);
return t.rgb * m * float3(C2, C3, C4) * C5 * Gain * near / max(EA, 1e-8);
"""
SMOKE_CODE = r"""
float n = Cols * Rows;
float f = saturate(C6) * (n - 1.0);
float f0 = floor(f); float fr = f - f0; float f1 = min(f0 + 1.0, n - 1.0);
float2 uv = clamp(UV, 0.002, 0.998);
float2 a0 = (float2(fmod(f0, Cols), floor(f0 / Cols)) + uv) / float2(Cols, Rows);
float2 a1 = (float2(fmod(f1, Cols), floor(f1 / Cols)) + uv) / float2(Cols, Rows);
// flipbook mips: clamp the LOD so far / small sprites never average neighbouring cells into a solid square
uint tw, th; Tex.GetDimensions(tw, th);
float2 dx = ddx(UV) * tw / Cols, dy = ddy(UV) * th / Rows;
float lod = clamp(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0, log2(tw / Cols) - 3.0);
float4 t = lerp(Tex.SampleLevel(TexSampler, a0, lod), Tex.SampleLevel(TexSampler, a1, lod), fr);
float near = saturate((PD - NearA) / max(NearB - NearA, 1.0));
float soft = saturate((SD - PD) / SoftDist);
// cell-edge vignette: wide late frames reach the cell borders; never show a straight edge (bottom kept for ground-anchored columns)
float2 e = min(UV, 1.0 - UV);
float edge = smoothstep(0.0, 0.14, e.x) * smoothstep(0.0, 0.14, UV.y) * smoothstep(0.0, BottomFade, 1.0 - UV.y);
Op = saturate(t.a * C5 * near * soft * edge * OpacityGain);
return float3(C2, C3, C4) * lerp(0.7, 1.15, saturate(t.r * 2.2));
"""
CHUNK_CODE = r"""
float r = length(UV - 0.5) * 2.0;
float near = saturate((PD - 6.0) / 10.0);
float soft = saturate((SD - PD) / 3.0);
Op = saturate((1.0 - r) * 3.0) * C5 * near * soft;
return float3(C2, C3, C4);
"""


def fx_common(m):
    """WPO billboard / axial quads from the per-instance custom data. Returns {name: node} for C0..C7."""
    usage(m, ("used_with_instanced_static_meshes",))
    m.set_editor_property("two_sided", True)
    try:
        m.set_editor_property("max_world_position_offset_displacement", 3000.0)
    except Exception as ex:
        L("BRW2 maxwpo: %s" % ex)
    C = {}
    for i in range(8):
        e = E(m, unreal.MaterialExpressionPerInstanceCustomData, -1500, -600 + i * 80)
        e.set_editor_property("data_index", i)
        C["C%d" % i] = e
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1500, -800)
    lp = E(m, unreal.MaterialExpressionLocalPosition, -1800, 200)
    lpw = E(m, unreal.MaterialExpressionTransform, -1500, 200)
    lpw.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
    lpw.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    MEL.connect_material_expressions(lp, "", lpw, "")
    x = E(m, unreal.MaterialExpressionConstant3Vector, -1800, 300); x.set_editor_property("constant", unreal.LinearColor(1, 0, 0, 0))
    ax = E(m, unreal.MaterialExpressionTransform, -1500, 300)
    ax.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL)
    ax.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    MEL.connect_material_expressions(x, "", ax, "")
    w = custom(m, WPO_CODE, ["UV", "LPW", "AX", "C0", "C1", "C7"], F3, -1000, 200, "fx_wpo")
    wire(m, w, [("UV", uv, ""), ("LPW", lpw, ""), ("AX", ax, ""), ("C0", C["C0"], ""), ("C1", C["C1"], ""), ("C7", C["C7"], "")])
    MEL.connect_material_property(w, "", MP.MP_WORLD_POSITION_OFFSET)
    pd = E(m, unreal.MaterialExpressionPixelDepth, -1500, 450)
    return C, uv, pd


def build_fx_materials():
    if not eal.does_directory_exist(FXDIR):
        eal.make_directory(FXDIR)
    ft = {t: eal.load_asset(FXTEX + t) for t in ["flash_side", "flash_front", "flash_star", "flash_burst", "flash_brake", "flash_tongue",
                                                 "spark", "smoke_flipbook", "dust_flipbook", "decal_wood", "decal_wood_n", "decal_concrete",
                                                 "decal_concrete_n"]}
    # additive (flash layers, sparks)
    m = new_mat("M_BR_FX_Add", FXDIR)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ADDITIVE)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    C, uv, pd = fx_common(m)
    tx = texobj(m, "Tex", ft["flash_side"], ST.SAMPLERTYPE_COLOR, -1500, -1000)
    S = {n: scalar(m, n, v, -1800, -1000 + i * 70) for i, (n, v) in enumerate([("Cols", 2.0), ("Rows", 2.0), ("JetUV", 0.0), ("Gain", 1.0), ("Proc", 0.0)])}
    ea = E(m, unreal.MaterialExpressionEyeAdaptation, -1500, 550)
    a = custom(m, ADD_CODE, ["UV", "Tex", "C2", "C3", "C4", "C5", "C6", "EA", "PD"] + list(S), F3, -700, -400, "fx_add")
    wire(m, a, [("UV", uv, ""), ("Tex", tx, ""), ("EA", ea, ""), ("PD", pd, "")] + [(k, C[k], "") for k in ("C2", "C3", "C4", "C5", "C6")] +
         [(k, v, "") for k, v in S.items()])
    MEL.connect_material_property(a, "", MP.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m); save(m)
    # lit smoke / dust (flipbooks), volumetric non-directional translucency lighting, soft-particle depth fade
    sm = new_mat("M_BR_FX_Smoke", FXDIR)
    sm.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    sm.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    try:
        sm.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_VOLUMETRIC_NON_DIRECTIONAL)
    except Exception as ex:
        L("BRW2 tlm: %s" % ex)
    C, uv, pd = fx_common(sm)
    tx = texobj(sm, "Tex", ft["smoke_flipbook"], ST.SAMPLERTYPE_COLOR, -1500, -1000)
    S = {n: scalar(sm, n, v, -1800, -1000 + i * 70) for i, (n, v) in enumerate([("Cols", 8.0), ("Rows", 8.0), ("NearA", 15.0), ("NearB", 60.0),
                                                                                  ("OpacityGain", 1.0), ("SoftDist", 25.0), ("BottomFade", 0.14)])}
    sd = E(sm, unreal.MaterialExpressionSceneDepth, -1500, 650)
    c = custom(sm, SMOKE_CODE, ["UV", "Tex", "C2", "C3", "C4", "C5", "C6", "PD", "SD"] + list(S), F3, -700, -400, "fx_smoke", outs=[("Op", F1)])
    wire(sm, c, [("UV", uv, ""), ("Tex", tx, ""), ("PD", pd, ""), ("SD", sd, "")] + [(k, C[k], "") for k in ("C2", "C3", "C4", "C5", "C6")] + [(k, v, "") for k, v in S.items()])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Op", MP.MP_OPACITY)
    r = E(sm, unreal.MaterialExpressionConstant, -400, 0); r.set_editor_property("r", 1.0)
    MEL.connect_material_property(r, "", MP.MP_ROUGHNESS)
    MEL.recompile_material(sm); save(sm)
    # lit chunks / spray (clods, splinters, lead, chips)
    ch = new_mat("M_BR_FX_Chunk", FXDIR)
    ch.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    ch.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    try:
        ch.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_VOLUMETRIC_NON_DIRECTIONAL)
    except Exception:
        pass
    C, uv, pd = fx_common(ch)
    sd = E(ch, unreal.MaterialExpressionSceneDepth, -1500, 650)
    c = custom(ch, CHUNK_CODE, ["UV", "C2", "C3", "C4", "C5", "PD", "SD"], F3, -700, -400, "fx_chunk", outs=[("Op", F1)])
    wire(ch, c, [("UV", uv, ""), ("PD", pd, ""), ("SD", sd, "")] + [(k, C[k], "") for k in ("C2", "C3", "C4", "C5")])
    MEL.connect_material_property(c, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(c, "Op", MP.MP_OPACITY)
    MEL.recompile_material(ch); save(ch)

    def fxmi(name, parent, tex, sc):
        path = FXDIR + "/" + name
        mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, FXDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        MEL.set_material_instance_parent(mi, parent)
        MEL.clear_all_material_instance_parameters(mi)
        if tex is not None:
            MEL.set_material_instance_texture_parameter_value(mi, "Tex", tex)
        for k, v in sc.items():
            MEL.set_material_instance_scalar_parameter_value(mi, k, float(v))
        MEL.update_material_instance(mi); save(mi)
    fxmi("MI_FX_FlashSide", m, ft["flash_side"], {"Cols": 2, "Rows": 2})
    fxmi("MI_FX_FlashFront", m, ft["flash_front"], {"Cols": 2, "Rows": 2})
    fxmi("MI_FX_FlashStar", m, ft["flash_star"], {"Cols": 2, "Rows": 2})
    fxmi("MI_FX_Burst", m, ft["flash_burst"], {"Cols": 2, "Rows": 2, "Gain": 0.8})
    fxmi("MI_FX_Brake", m, ft["flash_brake"], {"Cols": 2, "Rows": 2, "JetUV": 1})
    fxmi("MI_FX_Tongue", m, ft["flash_tongue"], {"Cols": 2, "Rows": 2})
    fxmi("MI_FX_Spark", m, ft["spark"], {"Cols": 1, "Rows": 1, "Proc": 1})
    fxmi("MI_FX_Trail", m, ft["spark"], {"Cols": 1, "Rows": 1, "Proc": 2})
    fxmi("MI_FX_Smoke", sm, ft["smoke_flipbook"], {"Cols": 8, "Rows": 8})
    fxmi("MI_FX_Dust", sm, ft["dust_flipbook"], {"Cols": 8, "Rows": 8, "NearA": 40, "NearB": 150, "BottomFade": 0.03})
    fxmi("MI_FX_Chunk", ch, None, {})

    # textured bullet-hole decals (wood / concrete), Godot fx decal_* sets
    d = new_mat("M_BR_FX_DecalTex", FXDIR)
    d.set_editor_property("material_domain", unreal.MaterialDomain.MD_DEFERRED_DECAL)
    d.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    uv = E(d, unreal.MaterialExpressionTextureCoordinate, -1200, 0)
    ta = E(d, unreal.MaterialExpressionTextureSampleParameter2D, -900, -200)
    ta.set_editor_property("parameter_name", "Tex"); ta.set_editor_property("texture", ft["decal_wood"])
    tn = E(d, unreal.MaterialExpressionTextureSampleParameter2D, -900, 200)
    tn.set_editor_property("parameter_name", "NormalTex"); tn.set_editor_property("texture", ft["decal_wood_n"])
    tn.set_editor_property("sampler_type", ST.SAMPLERTYPE_NORMAL)
    MEL.connect_material_expressions(uv, "", ta, "UVs"); MEL.connect_material_expressions(uv, "", tn, "UVs")
    MEL.connect_material_property(ta, "RGB", MP.MP_BASE_COLOR)
    MEL.connect_material_property(ta, "A", MP.MP_OPACITY)
    MEL.connect_material_property(tn, "RGB", MP.MP_NORMAL)
    rg = E(d, unreal.MaterialExpressionConstant, -500, 300); rg.set_editor_property("r", 0.85)
    MEL.connect_material_property(rg, "", MP.MP_ROUGHNESS)
    MEL.recompile_material(d); save(d)
    for name, a, n in (("MI_FX_DecalWood", "decal_wood", "decal_wood_n"), ("MI_FX_DecalConcrete", "decal_concrete", "decal_concrete_n")):
        path = FXDIR + "/" + name
        mi = eal.load_asset(path) if eal.does_asset_exist(path) else AT.create_asset(name, FXDIR, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        MEL.set_material_instance_parent(mi, d)
        MEL.set_material_instance_texture_parameter_value(mi, "Tex", ft[a])
        MEL.set_material_instance_texture_parameter_value(mi, "NormalTex", ft[n])
        MEL.update_material_instance(mi); save(mi)
    L("BRW2 fx materials done")


# ---------------------------------------------------------------------------------------------------------------- audio
AUD = "C:/Users/confido_employee/BallisticRange/audio/"
ADIR = ROOT + "/Audio"
GUN_FOLEY = ["mag_release", "mag_out", "mag_drop", "mag_in_start", "mag_in_seat", "mag_tap", "dry_fire", "gun_pickup", "hand_grip",
             "slide_rack_back", "slide_forward", "slide_release", "charging_handle_back", "charging_handle_forward", "bolt_lift", "bolt_back",
             "bolt_forward", "bolt_down", "bolt_release", "safety_on", "safety_off", "selector", "trigger_reset", "rest_settle", "bipod_deploy"]
COMMON_FOLEY = ["step_concrete", "step_dirt", "step_gravel", "step_grass", "step_wood", "gear_rattle", "shoulder", "cloth_rustle",
                "zoom_ring", "parallax_ring", "lens_cap_open", "lens_cap_close"]


def build_audio():
    import glob, re
    tasks = []
    def task(src, dest):
        t = unreal.AssetImportTask()
        t.set_editor_property("filename", src)
        t.set_editor_property("destination_path", ADIR)
        t.set_editor_property("destination_name", dest)
        t.set_editor_property("replace_existing", True)
        t.set_editor_property("automated", True)
        t.set_editor_property("save", True)
        tasks.append(t)
    for f in sorted(glob.glob(AUD + "sfx/*.wav")):
        n = os.path.basename(f)[:-4]
        task(f, "SW_" + n)
    for g in ("p17", "ar15", "m700", "m82"):
        for f in sorted(glob.glob(AUD + "foley/%s/*.wav" % g)):
            n = os.path.basename(f)[:-4]
            base = re.sub(r"_\d+$", "", n)
            if base in GUN_FOLEY:
                task(f, "SW_%s_%s" % (g, n))
    for f in sorted(glob.glob(AUD + "foley/common/*.wav")):
        n = os.path.basename(f)[:-4]
        if re.sub(r"_\d+$", "", n) in COMMON_FOLEY:
            task(f, "SW_" + n)
    for n in ("amb_wind", "amb_birds", "amb_insects"):
        task(AUD + "amb/%s.ogg" % n, "SW_" + n)
    L("BRW2 audio: importing %d files" % len(tasks))
    AT.import_asset_tasks(tasks)
    ok = 0
    for t in tasks:
        ok += 1 if list(t.get_editor_property("imported_object_paths")) else 0
    for n in ("amb_wind", "amb_birds", "amb_insects"):
        p = ADIR + "/SW_" + n
        if eal.does_asset_exist(p):
            w = eal.load_asset(p)
            w.set_editor_property("looping", True)
            save(w)
    L("BRW2 audio imported %d / %d" % (ok, len(tasks)))


# ---------------------------------------------------------------------------------------------------------------- scope
# UI material drawn by ABRWeaponHUD over the projected ocular lens: the scope SceneCapture render target (already tonemapped,
# so it is composited after the main tonemapper = no double tone curve), FFP MRAD reticle at the true field of view,
# eyebox shadow (the exit pupil follows the eye), edge chromatic aberration, coating tint / reflection, illuminated centre.
LENS_CODE = r"""
// round 3 (weapons3): crisp optic. q = lens radii (the quad spans +-Quad radii: room for the eyepiece housing)
struct L3 {
  float3 lin(float3 c) { c = saturate(c); return lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c)); }
  float3 enc(float3 c) { c = saturate(c); return lerp(c * 12.92, 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055, step(0.0031308, c)); }
  // box-filtered coverage of a line of half width hw at distance d (all in mrad), pixel size px; >= ~1 px wide
  float cov(float d, float hw, float px) { float w = max(hw, 0.6 * px); return saturate((min(d + 0.5 * px, w) - max(d - 0.5 * px, -w)) / px); }
};
L3 l3;
float2 q = (UV - 0.5) * 2.0 * Quad;
float r = length(q);
float pxr = max(fwidth(r), 1e-5);
float2 eo = EyeOff.xy;
// ---- image: parallax (the image slides against the reticle when the eye is off the axis), slight barrel, edge CA
float2 iq = q - eo * Parallax;
// mirage: heat shimmer boiling upward, only noticeable at high power in daylight (Mirage 0..1 from the HUD)
float2 mw = float2(sin(iq.y * 61.0 + Time * 5.3) + 0.6 * sin(iq.y * 137.0 - Time * 7.9 + iq.x * 23.0),
                   sin(iq.x * 47.0 + Time * 3.7) * 0.4 + 0.5 * sin(iq.y * 89.0 + Time * 6.1));
iq += mw * Mirage * 0.0016;
float rr = dot(iq, iq);
float2 c0 = 0.5 + iq * 0.5 * (1.0 + 0.025 * rr);
float2 ca = iq * 0.5 * 0.0045 * rr;
float3 s;
s.r = Tex.SampleLevel(TexSampler, saturate(c0 + ca), 0).r;
s.g = Tex.SampleLevel(TexSampler, saturate(c0), 0).g;
s.b = Tex.SampleLevel(TexSampler, saturate(c0 - ca), 0).b;
float3 nb = Tex.SampleLevel(TexSampler, saturate(c0 + float2(Texel, 0)), 0).rgb + Tex.SampleLevel(TexSampler, saturate(c0 - float2(Texel, 0)), 0).rgb
          + Tex.SampleLevel(TexSampler, saturate(c0 + float2(0, Texel)), 0).rgb + Tex.SampleLevel(TexSampler, saturate(c0 - float2(0, Texel)), 0).rgb;
s = s + (s - nb * 0.25) * Sharp;
// work in display space for contrast / saturation (the capture is tonemapped already)
float3 d = Decode > 0.5 ? saturate(s) : l3.enc(s);
d = saturate(0.5 + (d - 0.5) * Contrast);
float lu = dot(d, float3(0.2126, 0.7152, 0.0722));
d = saturate(lerp(lu.xxx, d, Saturation));
float3 img = l3.lin(d) * Tint.rgb;
// natural vignette + exit-pupil (eyebox) shadow: a crescent opposite the eye offset
img *= 1.0 - 0.2 * pow(smoothstep(0.45, 1.0, r), 1.5);
img *= 1.0 - smoothstep(0.80 - Eyebox * 0.04, 1.03, length(q + eo));
// ---- sun: veiling glare, halo around the sun, ghosts mirrored through the axis
float g = Sun.z, inF = Sun.w;
float2 sp = Sun.xy;
float ds = length(q - sp);
float3 st = float3(1.0, 0.9, 0.76);
img = img * (1.0 - 0.25 * saturate(g)) + st * (g * 0.05 + g * 0.22 * exp(-ds * 2.5) + inF * 1.4 * exp(-ds * 9.0));
float rg1 = length(q + sp * 0.45), rg2 = length(q + sp * 0.9), rg3 = length(q - sp * 0.28);
img += g * (float3(0.3, 0.5, 1.0) * 0.10 * exp(-pow((rg1 - 0.16) / 0.025, 2.0)) + float3(1.0, 0.6, 0.25) * 0.07 * smoothstep(0.09, 0.05, rg2)
          + float3(0.5, 1.0, 0.6) * 0.05 * exp(-pow((rg3 - 0.32) / 0.03, 2.0)));
// ---- reticle (fixed to the axis: q), in mrad, x right / y down
float2 m = q / max(RadPerMrad, 1e-6);
float px = max(fwidth(m.x), 1e-5);
float ax = abs(m.x), ay = abs(m.y);
float hwT = 0.04;
float ink = 0.0, lit = 0.0;
if (Reticle < 0.5) {
  // long range MRAD: fine crosshair inside +-10 (floating centre dot), heavy posts outside, 1 / 0.5 mrad hashes, hold-off tree
  float gap = 0.32;
  ink = max(ink, l3.cov(ay, ax > 10.0 ? 0.28 : hwT, px) * step(gap, ax) * step(m.y, 0.0 + 99.0));
  ink = max(ink, l3.cov(ax, ay > 10.0 ? 0.28 : hwT, px) * step(gap, ay));
  float fx = abs(m.x - round(m.x)), fy = abs(m.y - round(m.y));
  float lx = fmod(abs(round(m.x)), 5.0) < 0.5 ? 0.5 : 0.3;
  float ly = fmod(abs(round(m.y)), 5.0) < 0.5 ? 0.5 : 0.3;
  ink = max(ink, l3.cov(fx, hwT, px) * step(ay, lx) * step(ax, 10.2) * step(0.6, ax));
  ink = max(ink, l3.cov(fy, hwT, px) * step(ax, ly) * step(ay, 10.2) * step(0.6, ay));
  float hx = abs(m.x - (floor(m.x) + 0.5)), hy = abs(m.y - (floor(m.y) + 0.5));
  float halfOn = step(px, 0.09);
  ink = max(ink, l3.cov(hx, hwT, px) * step(ay, 0.16) * step(ax, 10.0) * halfOn);
  ink = max(ink, l3.cov(hy, hwT, px) * step(ax, 0.16) * step(ay, 10.0) * halfOn);
  // hold-off tree: dots every mil, rows 2..8 mil low, row width grows with the drop
  float2 gd = round(m);
  float rowOk = step(1.5, gd.y) * step(gd.y, 8.5) * step(fmod(gd.y, 2.0), 0.5) * step(0.5, abs(gd.x)) * step(abs(gd.x), gd.y * 0.5 + 0.1);
  ink = max(ink, rowOk * l3.cov(length(m - gd), 0.06, px));
  // floating centre dot
  float cd = l3.cov(length(m), 0.08, px);
  ink = max(ink, cd);
  lit = cd * Illum;
} else {
  // LPVO: centre dot + horseshoe circle (lit), fine crosshair +-12 mil with BDC hashes, posts outside the circle
  float cd = l3.cov(length(m), 0.3, px);
  float ang = atan2(m.x, m.y);   // 0 = straight down
  float circ = l3.cov(abs(length(m) - 60.0), 1.1, px) * step(0.4, abs(ang));
  float th = 0.05;
  float cross_ = max(l3.cov(ay, th, px) * step(1.4, ax) * step(ax, 12.0), l3.cov(ax, th, px) * step(1.4, ay) * step(ay, 12.0));
  float posts = max(l3.cov(ay, 0.9, px) * step(75.0, ax), l3.cov(ax, 0.9, px) * step(75.0, ay));
  float fy = abs(m.y - round(m.y)), fx = abs(m.x - round(m.x));
  float bdc = l3.cov(fy, th, px) * step(ax, 0.35 + 0.08 * round(m.y)) * step(1.5, m.y) * step(m.y, 10.5) * step(fmod(round(m.y), 2.0), 0.5);
  float hh = l3.cov(fx, th, px) * step(ay, 0.4) * step(1.5, ax) * step(ax, 10.5) * step(fmod(round(m.x), 2.0), 0.5);
  ink = max(max(max(cd, circ), max(cross_, posts)), max(bdc, hh));
  lit = max(cd, circ) * (0.6 + 0.4 * Illum);   // daylight-bright dot / circle
}
ink = saturate(ink);
float3 litc = float3(1.0, 0.05, 0.02) * lerp(1.5, 6.0, Illum);
img = lerp(img, float3(0.004, 0.004, 0.004), ink);
img = lerp(img, litc, saturate(lit));
// ---- field stop (slightly soft black edge) and the eyepiece housing outside it
float inside = 1.0 - smoothstep(1.0 - 1.5 * pxr, 1.0 + 0.5 * pxr, r);
img *= 1.0 - 0.9 * smoothstep(0.955, 1.0, r);
float hr = saturate((r - 1.0) / max(Quad - 1.0, 1e-3));
float top = saturate(0.5 - q.y / max(r, 1e-3) * 0.5);
float lip = exp(-pow((hr - 0.42) / 0.11, 2.0));
float3 hc = float3(0.006, 0.006, 0.007) + float3(0.045, 0.05, 0.056) * lip * (0.2 + 0.8 * top) + float3(0.01, 0.01, 0.011) * smoothstep(0.1, 0.9, hr);
float hA = 1.0 - smoothstep(0.72, 1.0, hr);
float3 col = lerp(hc, img, inside);
Op = saturate(max(inside, hA) * Opacity);
return l3.enc(col);
"""


def build_scope():
    m = new_mat("M_BR_ScopeLens")
    m.set_editor_property("material_domain", unreal.MaterialDomain.MD_UI)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    uv = E(m, unreal.MaterialExpressionTextureCoordinate, -1200, -400)
    rt = eal.load_asset("/Game/Imported/Textures/fx/spark")   # placeholder; the HUD binds the scope render target
    tx = texobj(m, "Tex", rt, ST.SAMPLERTYPE_COLOR, -1200, -250)
    S = {n: scalar(m, n, v, -1500, -400 + i * 70) for i, (n, v) in enumerate([
        ("RadPerMrad", 0.01), ("Illum", 0.0), ("Opacity", 1.0), ("Eyebox", 1.0), ("Quad", 1.2), ("Reticle", 0.0), ("Decode", 0.0),
        ("Sharp", 0.45), ("Contrast", 1.04), ("Saturation", 1.08), ("Parallax", 0.12), ("Texel", 1.0 / 1024.0), ("Mirage", 0.0)])}
    V = {"EyeOff": vec(m, "EyeOffset", (0, 0, 0, 0), -1800, -400), "Tint": vec(m, "Tint", (0.985, 1.0, 0.975, 1), -1800, -300),
         "Sun": vec(m, "Sun", (0, 0, 0, 0), -1800, -200)}
    tm = E(m, unreal.MaterialExpressionTime, -1200, -100)
    c = custom(m, LENS_CODE, ["UV", "Tex", "Time"] + list(S) + list(V), F3, -700, -300, "scope_lens", outs=[("Op", F1)])
    wire(m, c, [("UV", uv, ""), ("Tex", tx, ""), ("Time", tm, "")] + [(k, v, "") for k, v in S.items()] + [(k, v, "RGBA") for k, v in V.items()])
    MEL.connect_material_property(c, "", MP.MP_EMISSIVE_COLOR)
    MEL.connect_material_property(c, "Op", MP.MP_OPACITY)
    MEL.recompile_material(m); save(m)
    L("BRW2 scope lens material done")


if want("mpc"):
    ensure_mpc()
if want("mat"):
    build_gun_materials()
if want("arms"):
    build_arms()
if want("fx"):
    build_fx_materials()
if want("audio"):
    build_audio()
if want("scope"):
    build_scope()
L("BRW2 DONE")
