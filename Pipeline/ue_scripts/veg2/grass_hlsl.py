# HLSL snippets for the VEG2 grass (M_BR_Grass v2) and the landscape grass weights.

# ---- grass blade colour: terrain grass_tone port (terrain_custom.hlsl / Godot terrain.gdshader) so blades match the ground.
# Inputs: Pivot (instance WS cm), VC (vertex colour: R height frac, G blade random, B radial), Mead (0 lawn .. 1 meadow),
#         Tint (multiplier rgb), Dry (extra dryness 0..1)
# Output: float4(base colour, AO) -- evaluated per VERTEX (VertexInterpolator), the noise is per instance anyway.
GRASS_COL = r"""
struct FG
{
	float hash12(float2 p) { float3 p3 = frac(p.xyx * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return frac((p3.x + p3.y) * p3.z); }
	float vnoise(float2 p)
	{
		float2 i = floor(p); float2 f = frac(p); float2 u = f * f * (3.0 - 2.0 * f);
		return lerp(lerp(hash12(i), hash12(i + float2(1, 0)), u.x), lerp(hash12(i + float2(0, 1)), hash12(i + float2(1, 1)), u.x), u.y);
	}
	float fbm3(float2 p) { return 0.5 * vnoise(p) + 0.3 * vnoise(p * 2.03 + 17.1) + 0.2 * vnoise(p * 4.07 + 3.7); }
};
FG G;
float2 p = float2(Pivot.y, -Pivot.x) * 0.01;
const float3 G_OLIVE = float3(0.130, 0.1625, 0.070);
const float3 G_LUSH = float3(0.100, 0.150, 0.0575);
const float3 G_DRY = float3(0.36, 0.30, 0.156);
float big = G.fbm3(p / 190.0 + 11.0);
float mid = G.fbm3(p / 47.0 + 5.0);
float lush = G.fbm3(p / 8.5 + 7.0);
float sm = G.vnoise(p * 0.65 + 3.0);
float hue = G.fbm3(p / 23.0 + 31.0);
float kept = 1.0 - smoothstep(60.0, 220.0, length(p - float2(0.0, -40.0)));
float dry = saturate((big - 0.5) * 2.6 + (mid - 0.5) * 1.6 - 0.14 + 0.3 * Mead - 0.3 * kept + Dry);
float3 t = lerp(G_OLIVE, G_DRY, smoothstep(0.25, 0.9, dry) * 0.6);
t = lerp(t, G_LUSH, smoothstep(0.52, 0.7, lush) * (1.0 - dry) * 0.8);
t *= 0.88 + 0.24 * sm;
t *= lerp(float3(1.04, 1.0, 0.92), float3(0.95, 1.0, 1.08), smoothstep(0.3, 0.7, hue));
// meadow: more straw, per-blade dry tips
float3 straw = G_DRY * 0.92;
t = lerp(t, lerp(t, straw, 0.22) * 0.93, Mead);
float bd = saturate((VC.g - 0.82) * 5.0) * (0.3 + 0.5 * Mead);         // some blades dead / dry
float3 c = lerp(t, straw * 1.05, bd * smoothstep(0.2, 1.0, VC.r));
c *= 0.85 + 0.3 * VC.g;                                                 // per-blade brightness
c *= lerp(float3(0.92, 0.95, 0.9), float3(1.05, 1.06, 0.96), VC.r);    // tips lighter
// mown stripes along the line of fire (terrain shader: pass = sin(x * pi / 1.6 + noise)); lawn blades a touch lighter / darker
float pass_ = sin(p.x * 3.14159 / 1.6 + (G.vnoise(float2(p.x * 0.2, p.y * 0.02)) - 0.5) * 0.9);
float lay = smoothstep(-0.3, 0.3, pass_) * 2.0 - 1.0;
c *= 1.0 + 0.07 * lay * (1.0 - Mead) * (1.0 - smoothstep(400.0, 900.0, -p.y));
float ao = lerp(0.35, 1.0, saturate(VC.r * 1.4));
return float4(c * Tint.rgb * lerp(0.6, 1.0, ao), ao);
"""

# ---- grass WPO: wind bend (height^2) + distance shrink before the cull distance.
# Inputs: WPos, Pivot, T, Rnd, Wind (MPC dir), WSpd, Gust, Cam (camera WS), Prm (BendCm per m height at 4 m/s, FadeStart cm, FadeEnd cm, -)
GRASS_WPO = r"""
float2 wd = Wind.xy / max(length(Wind.xy), 1e-4);
float s = clamp(WSpd / 4.0, 0.0, 3.0);
float zw = max(WPos.z - Pivot.z, 0.0);
float hn = zw * 0.01;                                       // metres above the pivot
float gx = dot(Pivot.xy, wd) * 0.0011 - T * WSpd * 0.11;
float g = 1.0 + Gust * (sin(gx * 6.2831853) * 0.7 + sin(gx * 2.7 + 1.1) * 0.3);
float ph = Rnd * 6.2831853 + dot(Pivot.xy, float2(0.013, 0.017));
float osc = sin(T * 2.3 + ph) * 0.6 + sin(T * 3.9 + ph * 1.6) * 0.4;
float bend = Prm.x * s * g * hn * hn * 100.0 * (0.6 + 0.4 * osc);
float3 off = float3(wd * bend, -0.35 * abs(bend) * saturate(hn * 2.0));
// mown lawn: blades laid alternately downrange / uprange per 1.6 m stripe (Prm.w = lean cm per cm of height)
float2 pg = float2(Pivot.y, -Pivot.x) * 0.01;
float stripe = smoothstep(-0.3, 0.3, sin(pg.x * 3.14159 / 1.6)) * 2.0 - 1.0;
off.x -= Prm.w * zw * stripe;
float d = length(Pivot.xyz - Cam.xyz);
float k = 1.0 - saturate((d - Prm.y) / max(Prm.z - Prm.y, 1.0));
#if SHADOW_DEPTH_SHADER
k = 1.0;
#endif
return off * k + (Pivot.xyz - WPos.xyz) * (1.0 - k);
"""

# ---- landscape grass weights (evaluated in the landscape grass-map pass): same splat logic as the terrain shader.
# Inputs: WPos, SN, SM, SF, S2N, S2M (splat texture objects), HoleMat (1 in M_RangeLandscape_Hole).
# Return lawn; outputs Meadow, Weeds, Forest, Gravel.
GRASS_WEIGHTS = r"""
float2 p0 = float2(WPos.y, -WPos.x) * 0.01;
float4 s = SF.SampleLevel(SFSampler, (p0 - float2(-4096.0, -6144.0)) / 8192.0, 0);
float2 um = (p0 - float2(-1024.0, -2304.0)) / float2(2048.0, 2560.0);
float2 em = min(um, 1.0 - um); float km = saturate(min(em.x, em.y) / 0.02);
if (km > 0.0) s = lerp(s, SM.SampleLevel(SMSampler, um, 0), km);
float2 un = (p0 - float2(-128.0, -232.0)) / 256.0;
float2 en = min(un, 1.0 - un); float kn = saturate(min(en.x, en.y) / 0.06);
if (kn > 0.0) s = lerp(s, SN.SampleLevel(SNSampler, un, 0), kn);
float4 s2 = float4(0, 0, 0, 0);
if (km > 0.0) s2 = S2M.SampleLevel(S2MSampler, um, 0) * km;
if (kn > 0.0) s2 = lerp(s2, S2N.SampleLevel(S2NSampler, un, 0), kn);
float meadow = saturate(s.r);
float dirt = saturate(s.g * 1.4);
float grav = saturate(s.b);
float road = min(grav, s2.r);
float forest = saturate(s.a);
// worn foot paths (RangeWorld.PATHS)
const float4 PATHS[5] = {float4(-12.6, -1.4, -9.0, -38.0), float4(-9.0, -38.0, -4.0, -94.0), float4(14.2, -1.4, 13.2, -60.0), float4(13.2, -60.0, 12.6, -97.0), float4(-15.5, -1.0, -12.6, -1.6)};
const float PATH_W[5] = {0.75, 0.6, 0.55, 0.45, 0.9};
float pw = 0.0;
[unroll] for (int i = 0; i < 5; i++)
{
	float2 a = PATHS[i].xy, b = PATHS[i].zw, pa = p0 - a, ba = b - a;
	float hh = saturate(dot(pa, ba) / dot(ba, ba));
	pw = max(pw, 1.0 - smoothstep(PATH_W[i] * 0.6, PATH_W[i] * 1.4, length(pa - ba * hh)));
}
float bare = saturate(max(max(dirt, grav), max(road, pw)));
float keep = 1.0 - bare;
Meadow = meadow * (1.0 - forest) * keep;
Forest = forest * (1.0 - saturate(dirt * 1.5)) * (1.0 - road);
// weeds: gravel / dirt margins (not on the road surface itself)
Weeds = saturate(grav * (1.0 - grav) * 3.0 + dirt * (1.0 - dirt) * 2.0) * (1.0 - road) * (1.0 - pw);
Gravel = saturate(grav * 1.3 - road * 0.6) * (1.0 - pw * 0.5);
// the main 2 m landscape's hole components (M_RangeLandscape_Hole) lie under the 0.25 m near landscape: no grass there
// (their grass came out 1.7-4.5 m above the ground)
// ... and the main landscape's grass came out 2-5 m ABOVE its ground everywhere (grass-map height error at its
// 2 m x 0.75 m/unit scale), so landscape grass is restricted to the 0.25 m near landscape (range compound + first 232 m)
bool in_near = p0.x > -127.5 && p0.x < 125.5 && p0.y > -231.5 && p0.y < 21.5;
if (HoleMat > 0.5 || !in_near)
{
	Meadow = 0.0; Forest = 0.0; Weeds = 0.0; Gravel = 0.0;
	return 0.0;
}
return (1.0 - meadow) * (1.0 - forest) * keep;
"""
