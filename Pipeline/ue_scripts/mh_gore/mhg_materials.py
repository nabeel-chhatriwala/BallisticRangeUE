# W9 MHGORE: BR layers for MetaHuman face materials.
#
#   MF_BRMH_FaceLayers   MaterialAttributes in -> out. Keeps every MetaHuman attribute (subsurface profile shading, animated
#                        wrinkle / blood-flow maps, micro normal, cavity: all upstream, untouched) and adds on top:
#                        1. skin state (MHEXPR drives): BR_Pallor, BR_Cyanosis, BR_Flush, BR_Sweat, BR_TearL, BR_TearR
#                        2. BLOOD's wound / blood layers (MF_BRB_SkinLayers, W4/W5 BLOOD: WoundMask / BloodMask render targets,
#                           tissue by depth + parallax + PDO, Beer-Lambert blood film, HbO2 ageing)
#                        3. drying of the film on skin (thin spatter in minutes, runs in ~0.5 h; active bleeding stays wet)
#   MF_BRMH_EyeLayers    BR_EyeRed (crying: conjunctival hyperaemia, peripheral > limbal) on the eyeball's sclera.
#   M_BRMH_<base>        a copy of a MetaHuman base material (e.g. M_skin_unified_baked) with the layer function inserted
#                        right before the MaterialAttributes output. Same parameters, same usage flags (+ skeletal mesh / morph).
#
# Physiology notes (sources in the HLSL comments):
#   pallor: haemorrhagic shock -> cutaneous vasoconstriction, pale / ashen skin and pale lips (ATLS 10th ed., class III-IV signs)
#   cyanosis: visible when deoxy-Hb > ~5 g/dL in capillary blood; central (lips, tongue) + peripheral (ears, nose, lids)
#             (Lundsgaard & Van Slyke 1923; McMullen & Patrick, "Cyanosis", Am J Med 2013)
#   flush: dermal vasodilation of the "blush region" (cheeks, nose, ears, forehead, neck) (Drummond 1997, Int J Psychophysiol)
#   sweat: eccrine density highest on the forehead (~180 glands/cm2) (Taylor & Machado-Moreira 2013, Extrem Physiol Med)
#   tears: overflow at the lower lid runs down the cheek; crying reddens the lid margins and conjunctiva
#   drying: evaporation ~0.17 mm/h for blood at room temperature (Laan et al. 2016 / BLOOD's pool model), faster on 33 C skin
from mhg_common import *

MF_FACE = DIR + "/MF_BRMH_FaceLayers"
# Bremmer biphasic HbO2 ageing + Beer-Lambert blood optics (copied from W4/W5 BLOOD's ue_scripts/blood/build_blood_content.py)
HLSL_AGE_TXT = r"""
float tT = saturate((TempC + 20.0) / 57.0);
float kf = exp(lerp(log(6.3), log(37.5), tT)) / 86400.0;
float ks = exp(lerp(log(0.02), log(0.36), tT)) / 86400.0;
float P = lerp(0.22, 0.39, tT);
float hb = P * exp(-kf * age) + (1.0 - P) * exp(-ks * age);
float3 kAbs = lerp(float3(0.95, 1.9, 2.1), float3(0.30, 2.5, 3.0), hb);
float3 bloodCol = exp(-2.0 * kAbs * 2.6) + float3(0.0035, 0.0010, 0.0008);
"""
MF_EYE = DIR + "/MF_BRMH_EyeLayers"

# The face layer is THREE custom nodes, because a MetaHuman base colour may depend on PixelNormalWS (MF_skin_fuzzApply's
# Fresnel): nothing that feeds the Normal output may read BaseColor / Roughness / Specular ("Invalid node PixelNormalWS
# used for Normal input"). Parallax -> (Normal node: wound tissue normal, film flattening, sweat beads) and
# (Colour node: skin state, wound tissue / abrasion / stipple / blood film (MF_BRB_SkinLayers' model, W4/W5 BLOOD), drying).
HLSL_FN = r"""
struct FBRMH
{
    float h1(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
    float2 h2(float2 p) { float3 q = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yzx + 33.33); return frac((q.xx + q.yz) * q.zy); }
    float vn(float2 x) { float2 i = floor(x), f = frac(x); f = f * f * (3 - 2 * f);
        return lerp(lerp(h1(i), h1(i + float2(1, 0)), f.x), lerp(h1(i + float2(0, 1)), h1(i + float2(1, 1)), f.x), f.y); }
    float ell(float2 uv, float2 c, float2 r) { float2 d = (uv - c) / r; float e = saturate(1.0 - dot(d, d)); return e * e * (3 - 2 * e); }
    // sweat beads (diaphoresis): ~2.2 mm cells, 1-3 mm droplets (1 UV ~ 0.5 m on a MetaHuman head); x = height, yz = slope
    float3 bead(float2 uv, float sw)
    {
        float2 g = uv * 260.0;
        float2 gi = floor(g), gf = frac(g);
        float b = 0.0; float2 bd = 0.0;
        [unroll] for (int j = -1; j <= 1; j++)
        {
            [unroll] for (int i = -1; i <= 1; i++)
            {
                float2 o = float2(i, j);
                if (h1(gi + o + 17.0) < sw)
                {
                    float2 cp = o + 0.2 + 0.6 * h2(gi + o);
                    float r = 0.12 + 0.22 * h1(gi + o + 3.1);
                    float2 dv = (gf - cp) / r;
                    float dd = dot(dv, dv);
                    if (dd < 1.0 && sqrt(1.0 - dd) > b) { b = sqrt(1.0 - dd); bd = dv; }
                }
            }
        }
        return float3(b, bd);
    }
};
FBRMH F;
float2 uv = UV;
// MetaHuman head UV0 is shared by every MetaHuman (one topology). Landmarks measured on the engine's T_region_face_wet_default:
// eyes centred (0.379, 0.383) / (0.620, 0.381), lips (0.49, 0.583). EyeA = the character's right eye (image-left), EyeB = left.
float2 eA = EyeA.xy, eB = EyeB.xy;
float lips = F.ell(uv, float2(0.490, 0.583), float2(0.080, 0.030));
float cheeks = saturate(F.ell(uv, float2(0.360, 0.470), float2(0.080, 0.065)) + F.ell(uv, float2(0.640, 0.470), float2(0.080, 0.065)));
float nose = F.ell(uv, float2(0.500, 0.470), float2(0.040, 0.075));
float ears = saturate(F.ell(uv, float2(0.140, 0.440), float2(0.050, 0.095)) + F.ell(uv, float2(0.855, 0.440), float2(0.050, 0.095)));
float fore = F.ell(uv, float2(0.500, 0.275), float2(0.160, 0.065));
float peri = saturate(F.ell(uv, eA + float2(0, 0.010), float2(0.085, 0.050)) + F.ell(uv, eB + float2(0, 0.010), float2(0.085, 0.050)));
float upLip = F.ell(uv, float2(0.490, 0.548), float2(0.070, 0.022));
float temple = saturate(F.ell(uv, float2(0.265, 0.300), float2(0.050, 0.085)) + F.ell(uv, float2(0.735, 0.300), float2(0.050, 0.085)));
float neck = saturate((uv.y - 0.72) * 5.0);
// SWEAT - eccrine density highest on the forehead (~180 glands/cm2; Taylor & Machado-Moreira 2013): sheen, then beads
float sw = saturate(Swe * (0.25 + 1.0 * fore + 0.9 * upLip + 0.7 * temple + 0.6 * nose + 0.4 * neck));
// beads appear above ~0.35 (MHEXPR: 0.3 sheen, 0.6 beads on forehead / upper lip, 1 drenched = beads everywhere)
float beadP = saturate((Swe - 0.35) / 0.65) * saturate(1.0 * fore + 0.9 * upLip + 0.7 * temple + 0.5 * nose + 0.3 * neck + 0.6 * saturate((Swe - 0.85) / 0.15));
float3 bd3 = F.bead(uv, beadP * 0.7);
// tissue by depth (MF_BRB_SkinLayers, W4/W5 BLOOD): dermis (0.03-0.15) -> yellow lobular fat (-0.4) -> striated muscle (-0.75) -> cavity
float l = Depth;
float li = l < 0.15 ? 0.0 : (l < 0.4 ? 1.0 : (l < 0.75 ? 2.0 : 3.0));
float l0 = li == 0.0 ? 0.03 : (li == 1.0 ? 0.15 : (li == 2.0 ? 0.4 : 0.75));
float l1 = li == 0.0 ? 0.15 : (li == 1.0 ? 0.4 : (li == 2.0 ? 0.75 : 1.0));
float bl = smoothstep(0.7, 1.0, saturate((l - l0) / max(l1 - l0, 1e-3)));
float liB = min(li + 1.0, 3.0);
float2 tuv = frac(PUV * Tile) * 0.5;
float2 cA = float2(fmod(li, 2.0), floor(li / 2.0)) * 0.5, cB = float2(fmod(liB, 2.0), floor(liB / 2.0)) * 0.5;
float4 nA = TN.Sample(TNSampler, cA + tuv);
float4 nB = TN.Sample(TNSampler, cB + tuv);
float4 tn = lerp(nA, nB, bl);
float wound = smoothstep(0.02, 0.08, Depth);
float film = saturate(W.b * 0.9 + BM.r * 1.4 + BM.g + BM.b * 0.6);
"""

HLSL_PAR = r"""
// parallax only inside the wound mask (MF_BRB_SkinLayers): height = 1 - depth along the tangent-space view ray
float depth = W.r;
float2 puv = UV;
if (depth > 0.01 && PomDepth > 0)
{
    float3 V = normalize(CamT);
    float2 dir = -V.xy / max(V.z, 0.3) * PomDepth;
    float t = 0, hPrev = 1.0 - depth, prevT = 0;
    [loop] for (int i = 1; i <= 10; i++)
    {
        t = i / 10.0;
        float h = 1.0 - WTex.SampleLevel(WTexSampler, UV + dir * t, 0).r;
        if (1.0 - t <= h) { float a0 = (1.0 - prevT) - hPrev, b0 = (1.0 - t) - h; t = lerp(prevT, t, saturate(a0 / max(a0 - b0, 1e-4))); break; }
        prevT = t; hPrev = h;
    }
    puv = UV + dir * t;
    depth = max(depth, WTex.SampleLevel(WTexSampler, puv, 0).r * 0.98);
}
Depth = depth;
return puv;
"""

HLSL_NRM = HLSL_FN + r"""
float3 n = N;
float3 tnrm = normalize(float3((tn.xy * 2.0 - 1.0) * 1.2, 1.0));
n = normalize(lerp(n, tnrm, wound));
// a liquid film fills the pores: wet blood / a thick run flattens the skin's micro relief
n = normalize(lerp(n, float3(0, 0, 1), saturate(film * 1.3) * 0.55 * (1.0 - wound)));
if (bd3.x > 0.0)
{
    float3 bn = normalize(float3(bd3.yz * 0.9, bd3.x + 0.15));
    n = normalize(lerp(n, bn, saturate(bd3.x * 4.0)));
}
return n;
"""

HLSL_COL = HLSL_FN + r"""
float age = max(0.0, Now - T0);
""" + HLSL_AGE_TXT + r"""
float3 c = C;
float rg = Rg, sp = Sp;
float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
float red = saturate(c.r - 0.5 * (c.g + c.b));   // the part of the skin colour carried by dermal (oxy)haemoglobin
// PALLOR - haemorrhagic shock: cutaneous vasoconstriction empties the dermal plexus -> less red, desaturated, ashen on dark
// skin; lips / mucosa lose most (ATLS 10th ed. class III-IV: pale, cool, clammy)
float pw = saturate(Pal * (0.70 + 0.60 * lips + 0.25 * cheeks + 0.15 * ears));
float3 pale = lerp(c, lum.xxx * float3(1.02, 1.0, 0.96), 0.6) * (1.0 + 0.06 * Pal);
pale.r = max(0.0, pale.r - red * 0.30);
c = lerp(c, pale, pw);
// CYANOSIS - deoxy-Hb > ~5 g/dL (Lundsgaard & Van Slyke 1923): blue-violet, central (lips) + peripheral (ears, nose, lids)
float cw = saturate(Cya * (0.22 + 1.0 * lips + 0.6 * ears + 0.35 * peri + 0.3 * nose));
c = lerp(c, c * float3(0.60, 0.67, 1.06) + float3(0.0, 0.0, 0.010), cw);
// FLUSH - exertion / anger / screaming: dermal vasodilation of the blush region (Drummond 1997)
float fw = saturate(Flu * (0.22 + 0.95 * cheeks + 0.6 * nose + 0.7 * ears + 0.45 * fore + 0.55 * neck));
c = lerp(c, c * float3(1.17, 0.84, 0.86), fw);
// TEARS - overflow at the lower lid runs down the cheek by gravity (+v is down on the face); crying wets and reddens the lid margin
float tearW = 0.0;
[unroll] for (int s = 0; s < 2; s++)
{
    float amt = s == 0 ? TA : TB;
    float2 e = s == 0 ? eA : eB;
    float side = s == 0 ? -1.0 : 1.0;
    float v0 = e.y + 0.018;
    float len = 0.02 + amt * 0.20;
    float t = (uv.y - v0) / len;
    float x0 = e.x + side * 0.006 + 0.012 * side * saturate(t) + 0.0018 * sin(uv.y * 110.0 + s * 2.3);
    float w = 0.0026 + 0.0018 * F.vn(float2(uv.y * 80.0, s * 7.0));
    float track = (1.0 - smoothstep(w * 0.45, w, abs(uv.x - x0))) * step(0.0, t) * (1.0 - smoothstep(0.8, 1.0, t));
    float lid = F.ell(uv, e + float2(0.0, 0.0145), float2(0.048, 0.0065));
    float a = saturate(amt * 1.6);
    tearW = max(tearW, max(track * step(0.15, amt), lid) * a);
    c = lerp(c, c * float3(1.10, 0.84, 0.84), saturate(lid * 1.5 + F.ell(uv, e + float2(0, 0.012), float2(0.06, 0.02)) * 0.4) * amt * 0.55);
}
// a tear film darkens the skin under it a little (wet skin: less diffuse scatter) and is very glossy
c *= 1.0 - 0.06 * tearW;
rg = lerp(rg, 0.035, tearW);
sp = lerp(sp, 0.6, tearW);
rg = lerp(rg, rg * 0.5, sw);
sp = lerp(sp, max(sp, 0.5), sw * 0.6);
rg = lerp(rg, 0.03, saturate(bd3.x * 4.0));
sp = lerp(sp, 0.6, saturate(bd3.x * 4.0));
// ─── wounds (MF_BRB_SkinLayers model, W4/W5 BLOOD): tissue by depth, abrasion collar / bruise, stipple, wet film ───────
float3 dA = TD.Sample(TDSampler, cA + tuv).rgb;
float3 dB = TD.Sample(TDSampler, cB + tuv).rgb;
float3 td = lerp(dA, dB, bl) * float3(0.8, 0.72, 0.72);
td = lerp(td, td * bloodCol * 3.0, 0.35) * lerp(1.0, tn.a, 0.5);   // wet tissue glazed with fresh blood
c = lerp(c, td, wound);
rg = lerp(rg, 0.22, wound);
sp = lerp(sp, 0.45, wound);
float sss = 1.0 - wound;
Pdo = Depth * PdoCm * wound;
float abr = saturate(W.g) * (1.0 - wound);
c = lerp(c, c * float3(0.62, 0.30, 0.27), saturate(abr * 1.3));
rg = lerp(rg, 0.6, abr * 0.5);
c = lerp(c, float3(0.04, 0.035, 0.03), saturate(1.0 - W.a));   // stipple stored as transmittance (render target cleared to A = 1)
// blood on skin is a wet translucent film (thin = scarlet, the skin shows through; thick = dark red; clot = near black)
float tauF = 0.25 + 3.2 * saturate(film) + 2.0 * saturate(BM.b) + 2.5 * saturate(W.b);
float3 Tf = exp(-kAbs * tauF);
float3 fc = lerp(c * Tf, Tf * Tf * 0.85 + float3(0.003, 0.001, 0.0008), saturate(tauF * 0.45));
fc = lerp(fc, fc * 0.5 + float3(0.01, 0.003, 0.002), saturate(BM.b));
c = lerp(c, fc, saturate(film * 2.2));
rg = lerp(rg, lerp(0.05, 0.35, saturate(BM.b)), saturate(film * 1.7));
rg = lerp(rg, rg * 0.5, saturate(Wet));
sp = lerp(sp, 0.55, saturate(film));
// ─── drying: time ~ thickness / evaporation flux (~0.17 mm/h for blood at room temperature, Laan et al. 2016; faster on ~33 C
// skin): thin spatter / films (10-30 um) dry in minutes, a run or a wound pool (100-200 um) in ~0.5-1 h; an actively bleeding
// wound keeps its blood wet. Dried blood on skin: thin = translucent brown-red stain, thick = dark brown-black crust, matte.
if (film > 0.003)
{
    float ageA = max(0.0, Now - T0);
    float ageL = max(0.0, Now - max(T0, TL));
    float thick = saturate(BM.r * 1.1 + W.b * 1.4 + BM.b * 0.5);
    float tdry = 150.0 + 2600.0 * thick;
    float agel = lerp(ageA, ageL, saturate(W.b * 2.0));
    float fresh = saturate(W.b * 2.5) * saturate(Bleed);
    float dry = smoothstep(0.0, 1.0, saturate(agel / tdry)) * (1.0 - fresh);
    float3 dried = lerp(c * float3(0.70, 0.48, 0.44), float3(0.050, 0.014, 0.009), saturate(thick * 1.4));
    float k = saturate(film * 2.0) * dry;
    c = lerp(c, dried, k);
    rg = lerp(rg, 0.5 + 0.15 * thick, k);
}
if (Dbg > 1.5)
{
    // UV debug: u red, v green, a line every 0.05, a bright line every 0.25
    float2 gl = abs(frac(uv * 20.0 + 0.5) - 0.5) / fwidth(uv * 20.0);
    float2 gm = abs(frac(uv * 4.0 + 0.5) - 0.5) / fwidth(uv * 4.0);
    float gline = 1.0 - saturate(min(gl.x, gl.y));
    float mline = 1.0 - saturate(min(gm.x, gm.y) * 0.5);
    c = float3(uv.x, uv.y, 0.0) * 0.6 + gline * 0.25 + mline * 0.6;
}
else if (Dbg > 0.5)
{
    c = float3(saturate(lips + ears * 0.5), saturate(cheeks + nose * 0.5), saturate(fore + peri * 0.6 + tearW + temple * 0.5));
}
Sss = Opac * sss * (1.0 - saturate(film * 0.8));
RgO = saturate(rg);
SpO = saturate(sp);
return c;
"""

HLSL_CLIP = r"""
// SLICE convention (W7 SLICE clip masters): up to three world-space planes SlicePlaneA/B/C, xyz = normal, w = d; a pixel is
// kept while dot(worldPos, n) + d >= 0 for every plane; default (0,0,0,1) keeps everything. Only the Masked clip master uses it.
float k = 1.0;
k *= (dot(Wp, A.xyz) + A.w >= 0.0) ? 1.0 : 0.0;
k *= (dot(Wp, B.xyz) + B.w >= 0.0) ? 1.0 : 0.0;
k *= (dot(Wp, C.xyz) + C.w >= 0.0) ? 1.0 : 0.0;
return Om * k;
"""

HLSL_EYE = r"""
// BR_EyeRed (crying / irritation): conjunctival hyperaemia - the bulbar conjunctiva reddens, most toward the fornices
// (periphery) and less at the limbus; engorged vessels become visible.
float r = length(UV - Centre.xy);
float sclera = smoothstep(Centre.z, Centre.z + 0.05, r);
float periph = smoothstep(Centre.z + 0.02, Centre.z + 0.30, r);
float veins = saturate(1.0 - dot(Vn.rgb, float3(0.0, 0.8, 0.2)));   // T_Veins_D: vessels are the dark-in-green lines
float a = saturate(Red) * sclera;
float3 c = C;
c = lerp(c, c * float3(1.0, 0.70, 0.68), a * (0.35 + 0.65 * periph));
c = lerp(c, float3(0.55, 0.05, 0.05), saturate(veins * 1.6) * a * (0.25 + 0.75 * periph));
if (Dbg > 0.5) { c = float3(sclera, periph, veins); }
return c;
"""


def build_face_mf():
    ensure_dir(DIR)
    p = MF_FACE
    f = eal.load_asset(p) if eal.does_asset_exist(p) else None
    if f:
        MEL.delete_all_material_expressions_in_function(f)
    else:
        f = AT.create_asset("MF_BRMH_FaceLayers", DIR, unreal.MaterialFunction, unreal.MaterialFunctionFactoryNew())
    setp(f, "description", "W9 MHGORE: BR layers on a MetaHuman face: skin state (BR_Pallor/Cyanosis/Flush/Sweat/TearL/TearR), BLOOD wound + blood masks (MF_BRB_SkinLayers model), drying. MaterialAttributes in/out.")
    a_in = fn_input(f, "Attr", FI.FUNCTION_INPUT_MATERIAL_ATTRIBUTES, 0, -2600, 0)
    brk = EF(f, unreal.MaterialExpressionBreakMaterialAttributes, -2300, 0)
    MEL.connect_material_expressions(a_in, "", brk, "Attr") or MEL.connect_material_expressions(a_in, "", brk, "")
    uv = EF(f, unreal.MaterialExpressionTextureCoordinate, -2300, 900)
    wm = texobj_param(f, "WoundMask", "/Engine/EngineResources/Black", -2300, 1000)
    bm = texobj_param(f, "BloodMask", "/Engine/EngineResources/Black", -2300, 1150)
    ws = texsample(f, wm, uv, -2000, 1000, clamp=True)
    bs = texsample(f, bm, uv, -2000, 1150, clamp=True)
    td = EF(f, unreal.MaterialExpressionTextureObject, -2300, 1300)
    td.set_editor_property("texture", eal.load_asset("/Game/BRHuman/Blood/T_BRB_TissueD"))
    tn = EF(f, unreal.MaterialExpressionTextureObject, -2300, 1400)
    tn.set_editor_property("texture", eal.load_asset("/Game/BRHuman/Blood/T_BRB_TissueN"))
    pal = scalar(f, "BR_Pallor", 0.0, -2300, 1550)
    cya = scalar(f, "BR_Cyanosis", 0.0, -2300, 1620)
    flu = scalar(f, "BR_Flush", 0.0, -2300, 1690)
    swe = scalar(f, "BR_Sweat", 0.0, -2300, 1760)
    tl = scalar(f, "BR_TearL", 0.0, -2300, 1830)
    tr = scalar(f, "BR_TearR", 0.0, -2300, 1900)
    dbg = scalar(f, "BR_RegionDebug", 0.0, -2300, 1970)
    tile = scalar(f, "BR_TissueTile", 15.0, -2300, 2040)
    eyeL = X(f, unreal.MaterialExpressionVectorParameter, -2300, 2110)
    eyeL.set_editor_property("parameter_name", "BR_EyeLeftUV")
    eyeL.set_editor_property("default_value", unreal.LinearColor(0.620, 0.381, 0, 0))
    setp(eyeL, "group", "BR")
    eyeR = X(f, unreal.MaterialExpressionVectorParameter, -2300, 2230)
    eyeR.set_editor_property("parameter_name", "BR_EyeRightUV")
    eyeR.set_editor_property("default_value", unreal.LinearColor(0.379, 0.383, 0, 0))
    setp(eyeR, "group", "BR")
    wet = scalar(f, "Wetness", 0.0, -2300, 2350)
    t0 = scalar(f, "BloodT0", 0.0, -2300, 2420)
    pom = scalar(f, "PomDepth", 0.010, -2300, 2490)
    pdo = scalar(f, "PdoCm", 3.0, -2300, 2560)
    tlast = scalar(f, "BR_LastWoundT", 0.0, -2300, 2630)
    bleed = scalar(f, "BR_FaceBleed", 0.0, -2300, 2700)
    now = mpc_param(f, "BloodTime", -2300, 2770)
    tempc = mpc_param(f, "TempC", -2300, 2840)
    cv = EF(f, unreal.MaterialExpressionCameraVectorWS, -2300, 2910)
    trn = EF(f, unreal.MaterialExpressionTransform, -2050, 2910)
    trn.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD)
    trn.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_TANGENT)
    MEL.connect_material_expressions(cv, "", trn, "")
    par = custom(f, HLSL_PAR, [("UV", (uv, "")), ("W", (ws, "RGBA")), ("CamT", (trn, "")), ("WTex", (wm, "")), ("PomDepth", (pom, ""))],
                 CMOT.CMOT_FLOAT2, [("Depth", CMOT.CMOT_FLOAT1)], -1700, 1200, "BRMH_Parallax")
    common = [("UV", (uv, "")), ("PUV", (par, "")), ("Depth", (par, "Depth")), ("W", (ws, "RGBA")), ("BM", (bs, "RGBA")), ("TN", (tn, "")),
              ("Tile", (tile, "")), ("Swe", (swe, "")), ("EyeA", (eyeR, "")), ("EyeB", (eyeL, ""))]
    nrm = custom(f, HLSL_NRM, [("N", (brk, "Normal"))] + common, CMOT.CMOT_FLOAT3, [], -1300, 600, "BRMH_Normal")
    col = custom(f, HLSL_COL, [("C", (brk, "BaseColor")), ("Rg", (brk, "Roughness")), ("Sp", (brk, "Specular")), ("Opac", (brk, "Opacity")),
                               ("TD", (td, "")), ("Now", (now, "")), ("T0", (t0, "")), ("TL", (tlast, "")), ("Bleed", (bleed, "")), ("TempC", (tempc, "")),
                               ("Wet", (wet, "")), ("PdoCm", (pdo, "")), ("Pal", (pal, "")), ("Cya", (cya, "")), ("Flu", (flu, "")), ("TA", (tr, "")),
                               ("TB", (tl, "")), ("Dbg", (dbg, ""))] + common,
                 CMOT.CMOT_FLOAT3, [("RgO", CMOT.CMOT_FLOAT1), ("SpO", CMOT.CMOT_FLOAT1), ("Sss", CMOT.CMOT_FLOAT1), ("Pdo", CMOT.CMOT_FLOAT1)],
                 -1300, 0, "BRMH_Colour")
    pdoa = EF(f, unreal.MaterialExpressionAdd, -900, 700)
    MEL.connect_material_expressions(brk, "PixelDepthOffset", pdoa, "A")
    MEL.connect_material_expressions(col, "Pdo", pdoa, "B")
    # clip planes (only the Masked clip master uses OpacityMask; opaque masters compile it out)
    wp = EF(f, unreal.MaterialExpressionWorldPosition, -1700, 3100)
    planes = []
    for i, nm in enumerate(["SlicePlaneA", "SlicePlaneB", "SlicePlaneC"]):
        vp = X(f, unreal.MaterialExpressionVectorParameter, -1900, 3200 + i * 150)
        vp.set_editor_property("parameter_name", nm)
        vp.set_editor_property("default_value", unreal.LinearColor(0, 0, 0, 1))
        setp(vp, "group", "BR")
        ap = EF(f, unreal.MaterialExpressionAppendVector, -1700, 3200 + i * 150)
        MEL.connect_material_expressions(vp, "RGB", ap, "A")
        MEL.connect_material_expressions(vp, "A", ap, "B")
        planes.append(ap)
    clip = custom(f, HLSL_CLIP, [("Wp", (wp, "")), ("A", (planes[0], "")), ("B", (planes[1], "")), ("C", (planes[2], "")), ("Om", (brk, "OpacityMask"))],
                  CMOT.CMOT_FLOAT1, [], -1300, 3200, "BRMH_Clip")
    mk = EF(f, unreal.MaterialExpressionMakeMaterialAttributes, -500, 0)
    mod = {"BaseColor": (col, ""), "Roughness": (col, "RgO"), "Specular": (col, "SpO"), "Normal": (nrm, ""), "Opacity": (col, "Sss"),
           "PixelDepthOffset": (pdoa, ""), "OpacityMask": (clip, "")}
    for pin, (src, so) in mod.items():
        if not MEL.connect_material_expressions(src, so, mk, pin):
            log("FaceLayers: Make.%s FAILED" % pin)
    ok, bad = passthrough(f, brk, mk, set(mod.keys()))
    log("FaceLayers passthrough ok %d %s, missing %s" % (len(ok), ok, bad))
    out = fn_output(f, "Result", 0, -200, 0)
    MEL.connect_material_expressions(mk, "", out, "")
    MEL.update_material_function(f)
    save(f)
    return f


def build_eye_mf():
    ensure_dir(DIR)
    p = MF_EYE
    f = eal.load_asset(p) if eal.does_asset_exist(p) else None
    if f:
        MEL.delete_all_material_expressions_in_function(f)
    else:
        f = AT.create_asset("MF_BRMH_EyeLayers", DIR, unreal.MaterialFunction, unreal.MaterialFunctionFactoryNew())
    setp(f, "description", "W9 MHGORE: BR_EyeRed on a MetaHuman eyeball (conjunctival hyperaemia). MaterialAttributes in/out.")
    a_in = fn_input(f, "Attr", FI.FUNCTION_INPUT_MATERIAL_ATTRIBUTES, 0, -1600, 0)
    brk = EF(f, unreal.MaterialExpressionBreakMaterialAttributes, -1300, 0)
    MEL.connect_material_expressions(a_in, "", brk, "Attr") or MEL.connect_material_expressions(a_in, "", brk, "")
    uv = EF(f, unreal.MaterialExpressionTextureCoordinate, -1300, 700)
    veins = texture_const_sample(f, "/MetaHumanCharacter/Lookdev_UHM/Eye/Textures/T_Veins_D", uv, -1100, 700)
    red = scalar(f, "BR_EyeRed", 0.0, -1300, 900)
    dbg = scalar(f, "BR_EyeDebug", 0.0, -1300, 970)
    ctr = X(f, unreal.MaterialExpressionVectorParameter, -1300, 1040)
    ctr.set_editor_property("parameter_name", "BR_ScleraCentre")
    ctr.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.165, 0))   # x, y = iris centre (UV), z = limbus radius (UV)
    setp(ctr, "group", "BR")
    c = custom(f, HLSL_EYE, [("C", (brk, "BaseColor")), ("UV", (uv, "")), ("Vn", (veins, "RGB")), ("Red", (red, "")), ("Dbg", (dbg, "")), ("Centre", (ctr, ""))],
               CMOT.CMOT_FLOAT3, [], -800, 0, "BRMH_EyeRed")
    mk = EF(f, unreal.MaterialExpressionMakeMaterialAttributes, -500, 0)
    MEL.connect_material_expressions(c, "", mk, "BaseColor")
    ok, bad = passthrough(f, brk, mk, {"BaseColor"})
    log("EyeLayers passthrough ok %d, missing %s" % (len(ok), bad))
    out = fn_output(f, "Result", 0, -200, 0)
    MEL.connect_material_expressions(mk, "", out, "")
    MEL.update_material_function(f)
    save(f)
    return f


def br_name(base):
    n = base.get_name()
    return "M_BRMH_" + (n[2:] if n.startswith("M_") else n)


def brify_base(base, kind, rebuild=False):
    """kind 'skin' | 'eye'. Returns the BR copy of a MetaHuman base material (created if missing / rebuild)."""
    name = br_name(base)
    p = DIR + "/" + name
    if eal.does_asset_exist(p) and not rebuild:
        return eal.load_asset(p)
    if eal.does_asset_exist(p):
        if not eal.delete_asset(p):
            log("brify: cannot delete %s (locked?) - reusing it" % p)
            return eal.load_asset(p)
    m = eal.duplicate_asset(base.get_path_name().split(".")[0], p)
    if not m:
        log("brify: duplicate of %s FAILED" % base.get_path_name())
        return None
    node = MEL.get_material_property_input_node(m, MP.MP_MATERIAL_ATTRIBUTES)
    pin = ""
    try:
        pin = MEL.get_material_property_input_node_output_name(m, MP.MP_MATERIAL_ATTRIBUTES)
    except Exception as ex:
        log("brify: output name api missing (%s): using default pin" % ex)
    if not node:
        log("brify: %s has no MaterialAttributes output - not supported" % name)
        return None
    call = E(m, unreal.MaterialExpressionMaterialFunctionCall, node.get_editor_property("material_expression_editor_x") + 400,
             node.get_editor_property("material_expression_editor_y"))
    call.set_editor_property("material_function", eal.load_asset(MF_FACE if kind == "skin" else MF_EYE))
    if not MEL.connect_material_expressions(node, pin, call, "Attr"):
        log("brify: %s -> layers input FAILED (pin '%s')" % (name, pin))
    if not MEL.connect_material_property(call, "Result", MP.MP_MATERIAL_ATTRIBUTES):
        log("brify: layers -> output FAILED")
    for k in ("used_with_skeletal_mesh", "used_with_morph_targets"):
        setp(m, k, True)
    MEL.recompile_material(m)
    stats(m, name)
    save(m)
    log("brify: %s from %s (pin '%s' of %s)" % (name, base.get_name(), pin, node.get_name()))
    if kind == "skin":
        clip_master(m, rebuild=True)
    return m


def clip_master(br, rebuild=False):
    """M_BRMH_<base>_Clip: the BR skin master as BlendMode Masked (GORE / SLICE cut a MetaHuman head with BR_ClipOn / P / N)."""
    p = DIR + "/" + br.get_name() + "_Clip"
    if eal.does_asset_exist(p) and not rebuild:
        return eal.load_asset(p)
    if eal.does_asset_exist(p) and not eal.delete_asset(p):
        log("clip: cannot delete %s (locked?) - reusing it" % p)
        return eal.load_asset(p)
    m = eal.duplicate_asset(br.get_path_name().split(".")[0], p)
    if not m:
        log("clip: duplicate FAILED " + p)
        return None
    setp(m, "blend_mode", unreal.BlendMode.BLEND_MASKED)
    setp(m, "opacity_mask_clip_value", 0.5)
    MEL.recompile_material(m)
    save(m)
    log("clip: %s" % m.get_name())
    return m
