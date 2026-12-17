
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
float4 env = float4(0, 0, 0, 0);
if (kn > 0.0) env = Env.SampleLevel(EnvSampler, un, 0) * kn;
// ENV2: worn ground (firing points, target approaches, yard) and tyre ruts carry no turf
pw = max(pw, smoothstep(0.3, 0.75, env.g));
pw = max(pw, smoothstep(0.35, 0.8, env.b) * 0.8);
float bare = saturate(max(max(dirt, grav), max(road, pw)));
float keep = 1.0 - bare;
Meadow = meadow * (1.0 - forest) * keep;
// ENV2: unmown strips (fence lines, posts, berm feet, walls) -> long meadow grass + weeds
Meadow = max(Meadow, env.a * 0.95 * keep * (1.0 - forest));
Forest = forest * (1.0 - saturate(dirt * 1.5)) * (1.0 - road);
// weeds: gravel / dirt margins (not on the road surface itself)
Weeds = saturate(grav * (1.0 - grav) * 3.0 + dirt * (1.0 - dirt) * 2.0 + env.a * 0.6) * (1.0 - road) * (1.0 - pw);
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
return (1.0 - meadow) * (1.0 - forest) * keep * (1.0 - env.a * 0.8);
