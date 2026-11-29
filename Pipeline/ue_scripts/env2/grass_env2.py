# ENV2 versions of the VEG2 grass HLSL (ue_scripts/veg2/grass_hlsl.py):
#  GRASS_COL_ENV2     blade colour + the terrain v3 lawn macro terms (dry / lush / clover / big tone), env mask (wet, long grass),
#                     stronger mown stripes.  New Custom input: Env (Texture object, T_Env2_NearMask).
#  GRASS_WEIGHTS_ENV2 landscape grass weights + env mask: no turf on worn ground / tyre ruts, long meadow grass + weeds in the
#                     unmown strips (fences, posts, berm feet).  New Custom input: Env.
import importlib.util, os
_spec = importlib.util.spec_from_file_location("grass_hlsl_v2", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "veg2", "grass_hlsl.py"))
_g = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_g)

MACRO_BLADE = r"""
// ENV2: lawn macro variation (identical terms to terrain_custom_v3.hlsl, la = (x, -z))
float2 la = float2(p.x, -p.y);
float dryp = smoothstep(0.52, 0.70, G.fbm3(la / 29.0 + 41.0) + (G.fbm3(la / 5.3 + 43.0) - 0.5) * 0.35);
float lushp = smoothstep(0.56, 0.74, G.fbm3(la / 17.0 + 63.0)) * (1.0 - dryp);
float clov = smoothstep(0.60, 0.70, G.fbm3(la / 3.7 + 57.0)) * (1.0 - dryp) * (1.0 - Mead * 0.7);
float bigt = G.fbm3(la / 83.0 + 71.0);
float4 env = float4(0, 0, 0, 0);
{
	float2 ue = (p - float2(-128.0, -232.0)) / 256.0;
	float2 ee = min(ue, 1.0 - ue);
	float ke = saturate(min(ee.x, ee.y) / 0.02);
	if (ke > 0.0) env = Env.SampleLevel(EnvSampler, ue, 0) * ke;
}
c *= lerp(0.82, 1.14, smoothstep(0.3, 0.7, bigt));
c = lerp(c, c * float3(1.45, 1.2, 0.6) + float3(0.015, 0.01, 0.0), dryp * 0.7);
c = lerp(c, c * float3(0.72, 0.9, 0.66), lushp * 0.7);
c = lerp(c, c * float3(0.8, 1.0, 0.98), clov * 0.7);
c = lerp(c, c * float3(0.72, 0.88, 0.70), saturate(env.r * 1.2) * 0.75);
c = lerp(c, c * float3(0.86, 0.94, 0.7) + float3(0.02, 0.016, 0.004) * VC.r, env.a * 0.8);
"""

_c = _g.GRASS_COL
_c = _c.replace("c *= 1.0 + 0.07 * lay * (1.0 - Mead)", "c *= 1.0 + 0.14 * lay * (1.0 - Mead)")
_c = _c.replace("float ao = lerp(0.35, 1.0, saturate(VC.r * 1.4));", MACRO_BLADE + "float ao = lerp(0.35, 1.0, saturate(VC.r * 1.4));")
assert "ENV2" in _c and "0.14 * lay" in _c
GRASS_COL_ENV2 = _c

_w = _g.GRASS_WEIGHTS
_w = _w.replace("float bare = saturate(max(max(dirt, grav), max(road, pw)));", """float4 env = float4(0, 0, 0, 0);
if (kn > 0.0) env = Env.SampleLevel(EnvSampler, un, 0) * kn;
// ENV2: worn ground (firing points, target approaches, yard) and tyre ruts carry no turf
pw = max(pw, smoothstep(0.3, 0.75, env.g));
pw = max(pw, smoothstep(0.35, 0.8, env.b) * 0.8);
float bare = saturate(max(max(dirt, grav), max(road, pw)));""")
_w = _w.replace("Meadow = meadow * (1.0 - forest) * keep;", """Meadow = meadow * (1.0 - forest) * keep;
// ENV2: unmown strips (fence lines, posts, berm feet, walls) -> long meadow grass + weeds
Meadow = max(Meadow, env.a * 0.95 * keep * (1.0 - forest));""")
_w = _w.replace("Weeds = saturate(grav * (1.0 - grav) * 3.0 + dirt * (1.0 - dirt) * 2.0) * (1.0 - road) * (1.0 - pw);",
                "Weeds = saturate(grav * (1.0 - grav) * 3.0 + dirt * (1.0 - dirt) * 2.0 + env.a * 0.6) * (1.0 - road) * (1.0 - pw);")
_w = _w.replace("return (1.0 - meadow) * (1.0 - forest) * keep;", "return (1.0 - meadow) * (1.0 - forest) * keep * (1.0 - env.a * 0.8);")
assert _w.count("env.") >= 5, _w.count("env.")
GRASS_WEIGHTS_ENV2 = _w
