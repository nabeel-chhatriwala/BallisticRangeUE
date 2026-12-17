// W14 LAKE: Campaign_Lake frames (ue_scripts/maps/lake/hlsl_lake.py)
// TERRAIN dig hole mask: 1 = keep the landscape pixel, 0 = a dig patch replaces it (1 texel per landscape quad, point sampled).
// The world mapping is baked as constants (UBRTerrainDigSubsystem derives the same from the landscape transforms + terrain.json
// mask.farCenterCm): material parameter collections are not visible to the Nanite programmable raster (measured: an MPC-driven
// mask clipped the non-Nanite landscape only).
const float3 NearP = float3(-3000.0, -12700.0, 25.0);
const float4 NearS = float4(1016.0, 1016.0, 1.0 / 1016.0, 1.0 / 1016.0);
const float3 FarP = float3(-31800.0, -36200.0, 100.0);
const float4 FarS = float4(1536.0, 1024.0, 1.0 / 1536.0, 1.0 / 1024.0);
float2 q = (WPos.xy - NearP.xy) / NearP.z;
if (q.x >= 0.0 && q.y >= 0.0 && q.x < NearS.x && q.y < NearS.y)
{
    return 1.0 - Near.SampleLevel(NearSampler, (floor(q) + 0.5) * NearS.zw, 0).r;
}
q = (WPos.xy - FarP.xy) / FarP.z;
if (q.x >= 0.0 && q.y >= 0.0 && q.x < FarS.x && q.y < FarS.y)
{
    return 1.0 - Far.SampleLevel(FarSampler, (floor(q) + 0.5) * FarS.zw, 0).r;
}
return 1.0;
