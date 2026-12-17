// W14 TOWN: Vellmont landscape surface (Custom node body). The constants block below is inserted by build_assets.py.
// Inputs: WPos (absolute world position, cm), CamPos (cm), VNrm (vertex normal WS), Alb / Nrao (Texture2DArray, 8 slices:
//   alb RGB + height A; nrao = normal xy (DX convention, u along +X, v along +Y), roughness, ao), SA / SB (splat weights of
//   layers 0-3 / 4-7, world-mapped over the landscape), Wet (0 dry .. 1 rain-soaked), Grime (0..1 urban dirt)
// Outputs: return = base colour; Rough, AOut, NrmWS (world normal), Spec
@CONSTS@
struct FTown
{
    float h12(float2 p) { float3 p3 = frac(p.xyx * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return frac((p3.x + p3.y) * p3.z); }
    float vn(float2 p)
    {
        float2 i = floor(p); float2 f = frac(p); float2 u = f * f * (3.0 - 2.0 * f);
        return lerp(lerp(h12(i), h12(i + float2(1, 0)), u.x), lerp(h12(i + float2(0, 1)), h12(i + float2(1, 1)), u.x), u.y);
    }
};
FTown F;
float2 P = WPos.xy;
float2 suv = (P - LS_O) / LS_EXT;
float4 wa = SA.SampleLevel(SASampler, suv, 0);
float4 wb = SB.SampleLevel(SBSampler, suv, 0);
float W[8] = { wa.r, wa.g, wa.b, wa.a, wb.r, wb.g, wb.b, wb.a };
float TILE[8] = { TILE0, TILE1, TILE2, TILE3, TILE4, TILE5, TILE6, TILE7 };
// porosity (how much water darkens) and how "natural" (anti-tiling double sample) each layer is
float PORO[8] = { 0.35, 0.35, 0.75, 0.55, 0.6, 0.75, 0.55, 0.6 };
float NAT[8] = { 1, 1, 1, 1, 0, 0, 0, 0 };
float dist = length(P - CamPos.xy);
float macroA = F.vn(P / 700.0);
float macroB = F.vn(P / 2300.0 + 17.0);
float macroC = F.vn(P / 160.0 + 5.0);
float2 dx0 = ddx(P), dy0 = ddy(P);
float4 A[8]; float4 N[8]; float Hh[8];
float hmax = -10.0;
[unroll] for (int i = 0; i < 8; i++)
{
    A[i] = float4(0, 0, 0, 0); N[i] = float4(0.5, 0.5, 0.8, 1); Hh[i] = -10.0;
    [branch] if (W[i] > 0.004)
    {
        float t = TILE[i];
        float2 uv = P / t;
        float4 a = Alb.SampleGrad(AlbSampler, float3(uv, i), dx0 / t, dy0 / t);
        float4 n = Nrao.SampleGrad(NraoSampler, float3(uv, i), dx0 / t, dy0 / t);
        if (NAT[i] > 0.5)
        {
            // second, rotated and larger sample blended by noise: hides the 2-3 m repeat of the natural layers
            float2 uv2 = float2(uv.x * 0.809 - uv.y * 0.588, uv.x * 0.588 + uv.y * 0.809) * 0.37 + 0.31;
            float4 a2 = Alb.SampleGrad(AlbSampler, float3(uv2, i), dx0 / t * 0.37, dy0 / t * 0.37);
            float4 n2 = Nrao.SampleGrad(NraoSampler, float3(uv2, i), dx0 / t * 0.37, dy0 / t * 0.37);
            float k = smoothstep(0.3, 0.7, macroC);
            // rotate the second normal back into world axes
            float2 nn2 = n2.xy * 2.0 - 1.0;
            nn2 = float2(nn2.x * 0.809 + nn2.y * 0.588, -nn2.x * 0.588 + nn2.y * 0.809);
            n2.xy = nn2 * 0.5 + 0.5;
            a = lerp(a, a2, k); n = lerp(n, n2, k);
        }
        A[i] = a; N[i] = n;
        Hh[i] = a.a * 0.6 + W[i] * 1.6;
        hmax = max(hmax, Hh[i]);
    }
}
float3 col = 0; float4 nr = 0; float ws = 0; float poro = 0; float hgt = 0;
[unroll] for (int j = 0; j < 8; j++)
{
    float b = max(Hh[j] - (hmax - 0.25), 0.0);
    col += A[j].rgb * b; nr += N[j] * b; poro += PORO[j] * b; hgt += A[j].a * b; ws += b;
}
col /= max(ws, 1e-4); nr /= max(ws, 1e-4); poro /= max(ws, 1e-4); hgt /= max(ws, 1e-4);
// macro variation (breaks up large uniform areas seen from far away)
col *= lerp(0.86, 1.10, macroA) * lerp(0.93, 1.05, macroB);
// urban grime: darker, warmer near the low (joint) areas
col *= lerp(1.0, lerp(0.78, 1.0, saturate(hgt * 1.6)), Grime);
float2 nxy = (nr.xy * 2.0 - 1.0);
float rough = nr.z;
float ao = nr.w;
// wetness: porous darkening, glossy film, puddles in the joints and low spots
float puddle = saturate((0.42 - hgt) * 5.0 + (macroA * 0.7 + macroC * 0.3 - 0.52) * 7.0) * saturate(Wet * 1.4 - 0.3);
col *= lerp(1.0, 1.0 - 0.55 * poro, Wet);
col *= lerp(1.0, 0.82, puddle);
rough = lerp(rough, lerp(0.32, 0.16, poro), Wet);
rough = lerp(rough, 0.03, puddle);
nxy *= (1.0 - puddle * 0.92) * (1.0 - Wet * 0.25);
// distance fade of the fine normal (no shimmering setts at 100 m)
nxy *= lerp(1.0, 0.45, saturate((dist - 3000.0) / 9000.0));
float nz = sqrt(saturate(1.0 - dot(nxy, nxy)));
float3 Nw = normalize(float3(VNrm.xy * nz + nxy * VNrm.z, VNrm.z * nz));
Rough = saturate(rough);
AOut = lerp(1.0, ao, 0.85);
NrmWS = Nw;
Spec = lerp(0.5, 0.6, Wet);
return saturate(col);
