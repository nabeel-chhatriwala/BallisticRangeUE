// W14 LAKE: Campaign_Lake frames (ue_scripts/maps/lake/hlsl_lake.py)
// ENV2: Nanite tessellation displacement for M_RangeLandscape (Nanite near landscape + Nanite berm meshes).
// Inputs: WPos (world cm, undisplaced), CamPos (cm), Berm (1 on berm meshes), Alb (Texture2DArray, layer height in .a), SN / S2N (near
//         splats), Env (ENV2 near mask: R wet, G wear, B ruts, A long grass).
// Return: displacement 0..1, 0.5 = surface (material Displacement magnitude MAG cm, centre 0.5) -> height = (D - 0.5) * MAG.
// Heights (cm): dirt 2.5 (mip +1), gravel 0.9 (mip +2: tessellated pebbles turned into shards), forest litter 2.0, road 2.0, mud 3.0 (Godot POM depths x ~1), turf 0.8 noise, tyre ruts -2.0,
// worn ground flattened, puddle hollows flattened.  Fades to the plain surface 16..28 m from the camera (POM takes over).
struct FD
{
	float hash12(float2 p) { float3 p3 = frac(p.xyx * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return frac((p3.x + p3.y) * p3.z); }
	float vnoise(float2 p)
	{
		float2 i = floor(p); float2 f = frac(p); float2 u = f * f * (3.0 - 2.0 * f);
		return lerp(lerp(hash12(i), hash12(i + float2(1, 0)), u.x), lerp(hash12(i + float2(0, 1)), hash12(i + float2(1, 1)), u.x), u.y);
	}
	float fbm3(float2 p) { return 0.5 * vnoise(p) + 0.3 * vnoise(p * 2.03 + 17.1) + 0.2 * vnoise(p * 4.07 + 3.7); }
	float2 rot2(float2 p) { return float2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8); }
	float lh(Texture2DArray A, SamplerState S, float l, float t, float2 p, float mixk, float mip)
	{
		float h = A.SampleLevel(S, float3(p / t, l), mip).a * (1.0 - mixk);
		float t2 = t * 2.9;
		h += A.SampleLevel(S, float3(rot2(p) / t2 + 0.37, l), mip - log2(2.9)).a * mixk;
		return h;
	}
};
FD D;
const float MAG = 12.0;
float3 dv = (WPos - CamPos) * 0.01;
float dist = length(dv);
float fade = 1.0 - smoothstep(16.0, 28.0, dist);
if (fade <= 0.0) return 0.5;
float2 p0 = float2(WPos.y, -WPos.x) * 0.01;
float2 un = (p0 - float2(-127.0, -226.0)) / 256.0;
if (any(un < 0.0) || any(un > 1.0)) return 0.5;
float4 s = SN.SampleLevel(SNSampler, un, 0);
float4 s2 = S2N.SampleLevel(S2NSampler, un, 0);
float4 env = Env.SampleLevel(EnvSampler, un, 0);
float nb = D.fbm3(float2(p0.x, -p0.y) * 0.45);
float nf = D.fbm3(float2(p0.x, -p0.y) * 2.6 + 23.0);
float dirt = saturate(s.g + (nb - 0.5) * 0.35 * step(0.02, s.g) + (nf - 0.5) * 0.9 * s.g * (1.0 - s.g));
float grav = saturate(s.b + (nb - 0.5) * 0.3 * step(0.02, s.b) + (nf - 0.5) * 1.1 * s.b * (1.0 - s.b));
float wy = WPos.z * 0.01;
float gberm = grav * Berm * smoothstep(0.05, 0.35, wy);
grav -= gberm; dirt = max(dirt, gberm);
dirt = max(dirt, Berm * 0.85);
dirt = max(dirt, smoothstep(0.3, 0.85, env.g + (nf - 0.5) * 0.35) * (1.0 - grav) * (1.0 - Berm));
float forest = s.a;
float road = min(grav, s2.r); grav -= road;
float mud = saturate(s2.g * (0.75 + 0.5 * (nb - 0.5))) * (road + dirt);
float lawn = saturate((1.0 - dirt) * (1.0 - grav) * (1.0 - road));
// mip from the tessellated edge length (~2 px)
float pix = dist * 0.0012;
float mixk = smoothstep(0.35, 0.65, D.fbm3(p0 / 17.0 + 4.0));
float h = 0.0;
float wsum = 1e-4;
if (dirt > 0.02) { float t = 3.0; h += (D.lh(Alb, AlbSampler, 2.0, t, p0, mixk, 1.0 + log2(max(pix / t * 2048.0, 1.0))) - 0.5) * 2.5 * dirt * (1.0 - mud); }
if (grav > 0.02) { float t = 2.0; h += (D.lh(Alb, AlbSampler, 3.0, t, p0, mixk, 2.0 + log2(max(pix / t * 2048.0, 1.0))) - 0.5) * 0.9 * grav; }
if (forest > 0.02) { float t = 2.0; h += (D.lh(Alb, AlbSampler, 4.0, t, p0, mixk, 1.0 + log2(max(pix / t * 2048.0, 1.0))) - 0.5) * 2.0 * forest * lawn; }
if (road > 0.02) { float t = 2.0; h += (D.lh(Alb, AlbSampler, 6.0, t, p0, mixk, log2(max(pix / t * 2048.0, 1.0))) - 0.5) * 2.0 * road; }
if (mud > 0.02) { float t = 2.25; h += (D.lh(Alb, AlbSampler, 7.0, t, p0, mixk, log2(max(pix / t * 2048.0, 1.0))) - 0.5) * 3.0 * mud; }
// turf: small clumpy relief (mown lawn is not a billiard table)
h += (D.fbm3(p0 * 3.1 + 5.0) - 0.5) * 1.6 * lawn * (1.0 - forest);
// worn / compacted ground is flatter, puddle hollows are smooth
h *= 1.0 - 0.55 * env.g;
h = lerp(h, -0.8, smoothstep(0.55, 0.8, env.r) * (1.0 - lawn));
// tyre ruts (env.b) + the berms' stone-scatter relief comes from the dirt layer
h -= 2.0 * smoothstep(0.05, 0.95, env.b) * (1.0 - Berm);
return saturate(0.5 + h * fade / MAG);
