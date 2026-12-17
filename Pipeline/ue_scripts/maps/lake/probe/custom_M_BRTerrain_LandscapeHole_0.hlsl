// M_RangeLandscape Custom node body: port of BallisticRange range/shaders/terrain.gdshader (Phase 4) fragment().
// Computes in the GODOT frame: p0 = (x, z) metres, y up; UE (X, Y, Z) cm = (-z, x, y) * 100.
// Inputs: WPos (absolute world pos, cm), CamPos (cm), VNrm (world normal), Alb / Nrao (Texture2DArray, 8 layers),
//         SN / SM / SF (splat near/mid/far), S2N / S2M (splat2 near/mid), Can (canopy mask), Berm (1 on berm meshes), HoleRect (x0, z0, x1, z1; x1 < x0 = none)
// Outputs: return = base colour; Rough, Spec, AOut, NrmWS (world-space UE normal), Mask (opacity mask, 0 in the hole rect)
// VEG2 changes: near micro-relief normal flattening, POM (no sun self-shadow) + boot prints ported from Godot, forest-floor
// moss + far canopy tone (see "VEG2:" comments).
// ENV2 changes (see "ENV2:" comments): near-field environment mask Env (wet low spots / wear / - / unmown long grass), service
// track tyre ruts, lawn macro variation (dry, lush, clover, wet, long grass, stronger mower stripes), damp hollows + puddles, dust.
// Not ported: POM sun self-shadow, scope-zoom turf detail, near thatch under 3D blades, water ripples.
struct FRT
{
	float hash12(float2 p) { float3 p3 = frac(p.xyx * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return frac((p3.x + p3.y) * p3.z); }
	float vnoise(float2 p)
	{
		float2 i = floor(p); float2 f = frac(p); float2 u = f * f * (3.0 - 2.0 * f);
		return lerp(lerp(hash12(i), hash12(i + float2(1, 0)), u.x), lerp(hash12(i + float2(0, 1)), hash12(i + float2(1, 1)), u.x), u.y);
	}
	float fbm3(float2 p) { return 0.5 * vnoise(p) + 0.3 * vnoise(p * 2.03 + 17.1) + 0.2 * vnoise(p * 4.07 + 3.7); }
	float fbm3_bl(float2 q, float fp)
	{
		float a = lerp(0.5, vnoise(q), 1.0 - smoothstep(0.35, 0.9, fp));
		float b = lerp(0.5, vnoise(q * 2.03 + 17.1), 1.0 - smoothstep(0.35, 0.9, fp * 2.03));
		float c = lerp(0.5, vnoise(q * 4.07 + 3.7), 1.0 - smoothstep(0.35, 0.9, fp * 4.07));
		return 0.5 * a + 0.3 * b + 0.2 * c;
	}
	float fbm_v(float2 la, float f, float2 off, float fp, float kiso)
	{
		float r = 0.0;
		if (kiso < 0.999) r = fbm3(float2(la.x * f, la.y * min(f, 0.12 / fp)) + off) * (1.0 - kiso);
		if (kiso > 0.001) r += fbm3_bl(la * f + off, f * fp) * kiso;
		return r;
	}
	float vn_v(float2 la, float f, float2 off, float fp, float kiso)
	{
		float r = 0.0;
		if (kiso < 0.999) r = vnoise(float2(la.x * f, la.y * min(f, 0.12 / fp)) + off) * (1.0 - kiso);
		if (kiso > 0.001) r += lerp(0.5, vnoise(la * f + off), 1.0 - smoothstep(0.35, 0.9, f * fp)) * kiso;
		return r;
	}
	float edge_k(float2 u, float m) { float2 e = min(u, 1.0 - u); return saturate(min(e.x, e.y) / m); }
	float2 rot2(float2 p) { return float2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8); }
	// VEG2: Godot layer_h (two-scale height of layer l at p) for the parallax march
	float layer_h(Texture2DArray A, SamplerState S, float l, float t, float2 p, float mixk, float2 gx, float2 gy)
	{
		float h = 0.0;
		if (mixk < 0.99) h = A.SampleGrad(S, float3(p / t, l), gx / t, gy / t).a * (1.0 - mixk);
		if (mixk > 0.01)
		{
			float t2 = t * 2.9;
			h += A.SampleGrad(S, float3(rot2(p) / t2 + 0.37, l), rot2(gx) / t2, rot2(gy) / t2).a * mixk;
		}
		return h;
	}
	// VEG2: Godot boot_prints: q = (distance along the path, signed lateral offset) -> print depth 0..1
	float boot_prints(float2 q, float seed)
	{
		float stride = 0.36;
		float k = floor(q.x / stride);
		float d = 0.0;
		[unroll] for (int j = 0; j < 2; j++)
		{
			float kk = k + float(j);
			float hsh = hash12(float2(kk, seed));
			if (hsh < 0.25) continue;
			float side = (kk - 2.0 * floor(kk * 0.5)) * 2.0 - 1.0;
			float2 c = float2(kk * stride + (hsh - 0.5) * 0.08, side * 0.11 + (hash12(float2(seed, kk)) - 0.5) * 0.12);
			float ang = (hash12(float2(kk * 1.7, seed + 3.0)) - 0.5) * 0.5 + side * 0.12;
			float2 r = q - c;
			r = float2(r.x * cos(ang) - r.y * sin(ang), r.x * sin(ang) + r.y * cos(ang));
			float sole = 1.0 - smoothstep(0.8, 1.0, length(float2((r.x - 0.04) / 0.10, r.y / (0.048 + 0.012 * r.x / 0.1))));
			float heel = 1.0 - smoothstep(0.8, 1.0, length(float2((r.x + 0.10) / 0.045, r.y / 0.042)));
			float lug = 0.75 + 0.25 * step(0.5, frac(r.x * 28.0 + step(0.0, r.y) * 0.5));
			d = max(d, max(sole, heel) * lug * (0.5 + 0.5 * hsh));
		}
		return d;
	}
	float4 grass_tone(float2 p, float meadow, float fp, float kiso)
	{
		const float3 G_OLIVE = float3(0.130, 0.1625, 0.070);
		const float3 G_LUSH = float3(0.100, 0.150, 0.0575);
		const float3 G_DRY = float3(0.36, 0.30, 0.156);
		float big = fbm_v(p, 1.0 / 190.0, float2(11, 11), fp, kiso);
		float mid = fbm_v(p, 1.0 / 47.0, float2(5, 5), fp, kiso);
		float lush = fbm_v(p, 1.0 / 8.5, float2(7, 7), fp, kiso);
		float sm = vn_v(p, 0.65, float2(3, 3), fp, kiso);
		float hue = fbm_v(p, 1.0 / 23.0, float2(31, 31), fp, kiso);
		float kept = 1.0 - smoothstep(60.0, 220.0, length(p - float2(0.0, -40.0)));   // called with p0 = (x, z) as in Godot
		float dry = saturate((big - 0.5) * 2.6 + (mid - 0.5) * 1.6 - 0.14 + 0.3 * meadow - 0.3 * kept);
		float3 t = lerp(G_OLIVE, G_DRY, smoothstep(0.25, 0.9, dry) * 0.6);
		t = lerp(t, G_LUSH, smoothstep(0.52, 0.7, lush) * (1.0 - dry) * 0.8);
		t *= 0.88 + 0.24 * sm;
		t *= lerp(float3(1.04, 1.0, 0.92), float3(0.95, 1.0, 1.08), smoothstep(0.3, 0.7, hue));
		return float4(t, dry);
	}
};
FRT R;

const float TILE[8] = {2.4, 3.4, 3.0, 2.0, 2.0, 4.0, 2.0, 2.25};
const float2 ROUGHR[8] = {float2(0.78, 0.97), float2(0.82, 0.98), float2(0.70, 1.0), float2(0.60, 0.98), float2(0.72, 1.0), float2(0.55, 0.98), float2(0.70, 1.0), float2(0.55, 0.95)};
const float HBIAS[8] = {0.0, 0.0, -0.08, 0.12, 0.0, 0.05, 0.0, -0.12};
const float LMEAN[2] = {0.147, 0.094};
const float3 CMEAN[2] = {float3(0.881, 1.112, 0.240), float3(0.654, 1.179, 0.243)};
const float3 LUMA = float3(0.2126, 0.7152, 0.0722);
const float3 G_DRY = float3(0.36, 0.30, 0.156);
// worn foot paths (RangeWorld.PATHS / PATH_W)
const float4 PATHS[5] = {float4(-12.6, -1.4, -9.0, -38.0), float4(-9.0, -38.0, -4.0, -94.0), float4(14.2, -1.4, 13.2, -60.0), float4(13.2, -60.0, 12.6, -97.0), float4(-15.5, -1.0, -12.6, -1.6)};
const float PATH_W[5] = {0.75, 0.6, 0.55, 0.45, 0.9};
// ENV2: service track (yard -> downrange along the right side), godot (x, z)
const float2 TRACK[9] = {float2(21.0, 9.0), float2(25.5, 2.0), float2(27.0, -20.0), float2(28.5, -80.0), float2(30.5, -160.0),
	float2(33.0, -240.0), float2(38.0, -400.0), float2(45.0, -600.0), float2(52.0, -900.0)};
const float4 PARKING = float4(-46.0, 14.0, -16.0, 40.0);   // x0, z0, x1, z1

// ---- godot frame
float3 wpos = float3(WPos.y, WPos.z, -WPos.x) * 0.01;
float3 cam = float3(CamPos.y, CamPos.z, -CamPos.x) * 0.01;
float3 gn = normalize(float3(VNrm.y, VNrm.z, -VNrm.x));
// VEG2: the 0.25 m near heightmap carries +-2 cm micro-relief (hm_near noise, p99 1.8 cm) that reads as lumpy shading on the
// gravel / lawn: flatten near-field slopes under ~5 deg (fading 5..9 deg and 40..80 m), real slopes / berms untouched.
{
	float d_c = length(float3(CamPos.y, CamPos.z, -CamPos.x) * 0.01 - float3(WPos.y, WPos.z, -WPos.x) * 0.01);
	float flat = (1.0 - smoothstep(0.004, 0.0125, 1.0 - gn.y)) * (1.0 - smoothstep(40.0, 80.0, d_c)) * (1.0 - Berm);
	gn = normalize(lerp(gn, float3(0, 1, 0), flat * 0.9));
}
float2 p0 = wpos.xz;
float3 vdir = normalize(cam - wpos);
Mask = (HoleRect.z > HoleRect.x && p0.x > HoleRect.x && p0.x < HoleRect.z && p0.y > HoleRect.y && p0.y < HoleRect.w) ? 0.0 : 1.0;

float2 gx = ddx(p0), gy = ddy(p0);
{
	float lx = length(gx), ly = length(gy);
	float mj = max(lx, ly) / 16.0;
	if (lx < mj) gx *= mj / max(lx, 1e-9);
	if (ly < mj) gy *= mj / max(ly, 1e-9);
}
float3 gx3 = ddx(wpos), gy3 = ddy(wpos);
float lat = p0.x;
float alg = -p0.y;
float pix_ang = 2.0 / (abs(View.ViewToClip[1][1]) * View.ViewSizeAndInvSize.y);
float dist_c = length(cam - wpos);
float fp_lat = max(dist_c * pix_ang, 1e-5);
float cos_v = max(max(vdir.y, dot(vdir, gn)), 0.003);
float fp_alg = fp_lat / cos_v;
float2 rayh = normalize((wpos - cam).xz + float2(1e-5, 1e-5));
float kiso = smoothstep(0.3, 0.6, abs(rayh.x));
float2 la = float2(lat, alg);

// ---- splat maps (far < mid < near, soft edges)
float4 s = SF.Sample(SFSampler, (p0 - float2(-4096.0, -6144.0)) / float2(8192.0, 8192.0));
{
	float2 um = (p0 - float2(-1024.0, -2304.0)) / float2(2048.0, 2560.0);
	float km = R.edge_k(um, 0.02);
	if (km > 0.0) s = lerp(s, SM.SampleGrad(SMSampler, um, ddx(p0) / float2(2048.0, 2560.0), ddy(p0) / float2(2048.0, 2560.0)), km);
	float2 un = (p0 - float2(-128.0, -232.0)) / 256.0;
	float kn = R.edge_k(un, 0.06);
	if (kn > 0.0) s = lerp(s, SN.SampleGrad(SNSampler, un, ddx(p0) / 256.0, ddy(p0) / 256.0), kn);
}
float4 s2 = float4(0, 0, 0, 0);
{
	float2 um = (p0 - float2(-1024.0, -2304.0)) / float2(2048.0, 2560.0);
	float km = R.edge_k(um, 0.01);
	if (km > 0.0) s2 = S2M.SampleGrad(S2MSampler, um, ddx(p0) / float2(2048.0, 2560.0), ddy(p0) / float2(2048.0, 2560.0)) * km;
	float2 un = (p0 - float2(-128.0, -232.0)) / 256.0;
	float kn = R.edge_k(un, 0.03);
	if (kn > 0.0) s2 = lerp(s2, S2N.SampleGrad(S2NSampler, un, ddx(p0) / 256.0, ddy(p0) / 256.0), kn);
}
float nb = R.fbm_v(la, 0.45, float2(0, 0), fp_alg, kiso);
float nm = R.fbm_v(la, 1.0 / 23.0, float2(0, 0), fp_alg, kiso);
float nf = R.fbm_v(la, 2.6, float2(23, 23), fp_alg, kiso);
float dirt = saturate(s.g + (nb - 0.5) * 0.35 * step(0.02, s.g) + (nf - 0.5) * 0.9 * s.g * (1.0 - s.g));
float grav = saturate(s.b + (nb - 0.5) * 0.3 * step(0.02, s.b) + (nf - 0.5) * 1.1 * s.b * (1.0 - s.b));
// berms are pushed-up earth: no gravel (or lawn) on their faces even where the splat says gravel
float gberm = grav * Berm * smoothstep(0.05, 0.35, wpos.y);
grav -= gberm;
dirt = max(dirt, gberm);
float meadow = saturate(s.r + (nm - 0.5) * 0.5 * step(0.02, s.r) * step(s.r, 0.98));
float forest = s.a;
float2 ucn = (p0 - float2(-128.0, -232.0)) / 256.0;
float canopy = (ucn.x > 0.0 && ucn.y > 0.0 && ucn.x < 1.0 && ucn.y < 1.0) ? Can.SampleGrad(CanSampler, ucn, ddx(p0) / 256.0, ddy(p0) / 256.0).r : 0.0;
forest = max(forest, smoothstep(0.3, 0.8, canopy + (nb - 0.5) * 0.45 + (nf - 0.5) * 0.25));
// worn foot paths
float pw = 0.0;
float prints = 0.0;
float2 pr_dx = float2(0.0, 0.0);
[loop] for (int pi = 0; pi < 5; pi++)
{
	float2 a = PATHS[pi].xy, b = PATHS[pi].zw;
	float2 pa = p0 - a, ba = b - a;
	float hh = saturate(dot(pa, ba) / dot(ba, ba));
	float raw = length(pa - ba * hh);
	if (raw > PATH_W[pi] * 1.5 + 0.8) continue;
	float dd = (raw + (R.fbm3(p0 * 0.21 + float(pi) * 5.0) - 0.5) * 1.4) / (PATH_W[pi] * (0.8 + 0.5 * R.fbm3(p0 * 0.09 + 1.0)));
	pw = max(pw, 1.0 - smoothstep(0.35 + 0.35 * nb, 1.0 + 0.3 * nb, dd));
	if (dist_c < 14.0 && dd < 0.9)
	{
		// VEG2: footprints in the trampled dirt (near field only)
		float2 dir = normalize(ba);
		float2 q = float2(dot(pa, dir), dir.x * pa.y - dir.y * pa.x);
		float e = 0.012;
		float b0 = R.boot_prints(q, float(pi));
		float bx = R.boot_prints(q + float2(e, 0.0), float(pi)), by = R.boot_prints(q + float2(0.0, e), float(pi));
		float fk = (1.0 - smoothstep(9.0, 14.0, dist_c)) * (1.0 - smoothstep(0.5, 0.9, dd));
		if (b0 * fk > prints)
		{
			prints = b0 * fk;
			float2 gq = float2(bx - b0, by - b0) / e * fk;
			pr_dx = dir * gq.x + float2(-dir.y, dir.x) * gq.y;
		}
	}
}
dirt = max(dirt, pw * 0.92);
float slope = 1.0 - gn.y;
float rock = smoothstep(0.30, 0.48, slope + (nb - 0.5) * 0.12) * (1.0 - Berm);
dirt = max(dirt, smoothstep(0.14, 0.4, slope + (nb - 0.5) * 0.3 + (nf - 0.5) * 0.35) * Berm
	* (1.0 - smoothstep(0.0, 1.0, wpos.y - 3.5 + (nm - 0.5) * 3.0 + (nf - 0.5) * 1.2)));
float road = min(grav, s2.r);
grav -= road;
float mud = saturate(s2.g * (0.75 + 0.5 * (nb - 0.5))) * (road + dirt);
mud = max(mud, s2.a * smoothstep(0.35, 0.65, R.fbm3(p0 * 0.8 + 9.0)) * 0.7);

// ENV2: near-field environment mask (R wet low spots, G wear / compaction, A unmown long grass) + service-track ruts
float4 env = float4(0, 0, 0, 0);
{
	float2 ue = (p0 - float2(-128.0, -232.0)) / 256.0;
	float ke = R.edge_k(ue, 0.02);
	if (ke > 0.0) env = Env.SampleGrad(EnvSampler, ue, ddx(p0) / 256.0, ddy(p0) / 256.0) * ke;
}
float rut = 0.0, trk = 0.0;
if (p0.x > 10.0 && p0.x < 60.0 && p0.y < 12.0)
{
	[loop] for (int ti = 0; ti < 8; ti++)
	{
		float2 a = TRACK[ti], b = TRACK[ti + 1];
		float2 pa = p0 - a, ba = b - a;
		float hh = saturate(dot(pa, ba) / dot(ba, ba));
		float2 dv = pa - ba * hh;
		float dd = length(dv);
		if (dd > 2.5) continue;
		float sd = dot(dv, normalize(float2(-ba.y, ba.x)));
		float wob = (R.vnoise(p0 * 0.17 + 3.0) - 0.5) * 0.25;
		float tyre = 1.0 - smoothstep(0.07, 0.2, abs(abs(sd + wob) - 0.82));
		rut = max(rut, tyre * (0.55 + 0.45 * R.vnoise(p0 * 0.6 + 11.0)));
		trk = max(trk, 1.0 - smoothstep(0.6, 1.8, dd));
	}
	float tfade = (1.0 - smoothstep(600.0, 1100.0, -p0.y)) * (1.0 - Berm);
	rut *= tfade; trk *= tfade;
}
// trampled turf -> bare soil at firing points / target approaches; near ruts = compacted soil lines in the turf
dirt = max(dirt, smoothstep(0.3, 0.85, env.g + (nf - 0.5) * 0.35) * (1.0 - grav) * (1.0 - Berm));
dirt = max(dirt, smoothstep(0.35, 0.9, rut + (nf - 0.5) * 0.5) * 0.8 * (1.0 - smoothstep(50.0, 140.0, dist_c)) * (1.0 - grav));

float w[8];
w[0] = (1.0 - meadow) * (1.0 - forest);
w[1] = meadow * (1.0 - forest);
w[4] = forest;
float keep = (1.0 - dirt) * (1.0 - grav) * (1.0 - road) * (1.0 - rock);
w[0] *= keep; w[1] *= keep; w[4] *= keep;
w[2] = dirt * (1.0 - rock) * (1.0 - mud);
w[3] = grav * (1.0 - dirt) * (1.0 - rock);
w[5] = rock;
w[6] = road * (1.0 - mud) * (1.0 - rock);
w[7] = mud * (1.0 - rock);

float mixk = smoothstep(0.35, 0.65, R.fbm3(p0 / 17.0 + 4.0));
// VEG2: near-field parallax occlusion mapping on dirt / gravel / forest litter / road / mud (Godot terrain.gdshader port;
// the sun self-shadow is approximated as a cavity darkening of the albedo)
const float POM_D[8] = {0.0, 0.0, 0.035, 0.022, 0.025, 0.0, 0.03, 0.035};
float2 pp = p0;
float pom_occ = 0.0;
{
	float pom_k = 1.0 - smoothstep(22.0 * 0.6, 22.0, dist_c);
	int l1 = 0, l2 = 0; float w1 = 0.0, w2 = 0.0, wtot = 0.0;
	[unroll] for (int i = 0; i < 8; i++)
	{
		float wi = POM_D[i] > 0.0 ? w[i] : 0.0;
		if (wi > w1) { l2 = l1; w2 = w1; l1 = i; w1 = wi; } else if (wi > w2) { l2 = i; w2 = wi; }
		wtot += w[i];
	}
	pom_k *= smoothstep(0.15, 0.45, (w1 + w2) / max(wtot, 1e-4));
		pom_k *= 1.0 - 0.6 * env.g;      // ENV2: compacted (worn) gravel / soil is flatter
	if (pom_k > 0.01)
	{
		float k2 = w2 / max(w1 + w2, 1e-4);
		float d1 = POM_D[l1], d2 = POM_D[l2];
		float dsum = max(lerp(d1, d2, k2), 1e-4);
		float dmax = dsum * pom_k;
		float3 tT = normalize(float3(1, 0, 0) - gn * gn.x);
		float3 tB = normalize(cross(gn, tT));
		float3 vt = float3(dot(vdir, tT), dot(vdir, tB), dot(vdir, gn));
		float vz = max(vt.z, 0.12);
		float2 shift = -vt.xy / vz * dmax;
		float nsteps = lerp(16.0, 6.0, vz);
		float dstep = 1.0 / nsteps;
		float ray = 1.0, prev_ray = 1.0, hcur = 0.0, hprev = 0.0;
		float2 off = float2(0, 0), prev_off = float2(0, 0);
		[loop] for (int st = 0; st < 16; st++)
		{
			if (float(st) >= nsteps) break;
			float2 q = p0 + tT.xz * off.x + tB.xz * off.y;
			float hq = R.layer_h(Alb, AlbSampler, l1, TILE[l1], q, mixk, gx, gy) * d1;
			if (k2 > 0.01) hq = lerp(hq, R.layer_h(Alb, AlbSampler, l2, TILE[l2], q, mixk, gx, gy) * d2, k2);
			hcur = hq / dsum;
			if (hcur >= ray) break;
			hprev = hcur; prev_ray = ray; prev_off = off;
			ray -= dstep;
			off += shift * dstep;
		}
		float e0 = prev_ray - hprev, e1 = hcur - ray;
		float tt = saturate(e0 / max(e0 + e1, 1e-5));
		off = lerp(prev_off, off, tt);
		pp = p0 + tT.xz * off.x + tB.xz * off.y;
		// cavity: deep spots of the height field darker (stands in for the Godot sun self-shadow)
		pom_occ = pom_k * (1.0 - saturate(lerp(prev_ray, ray, tt)));
	}
}
float4 ah[8]; float4 nr[8];
float mx = -10.0;
[unroll] for (int i = 0; i < 8; i++)
{
	ah[i] = float4(0, 0, 0, 0); nr[i] = float4(0.5, 0.5, 1.0, 1.0);
	if (w[i] > 0.003)
	{
		if (i == 5)
		{
			float3 bw = pow(abs(gn), 4.0); bw /= (bw.x + bw.y + bw.z);
			float t = TILE[5];
			float4 ax = Alb.SampleGrad(AlbSampler, float3(wpos.zy / t, 5.0), gx3.zy / t, gy3.zy / t);
			float4 ay = Alb.SampleGrad(AlbSampler, float3(wpos.xz / t, 5.0), gx3.xz / t, gy3.xz / t);
			float4 az = Alb.SampleGrad(AlbSampler, float3(wpos.xy / t, 5.0), gx3.xy / t, gy3.xy / t);
			float4 rx = Nrao.SampleGrad(NraoSampler, float3(wpos.zy / t, 5.0), gx3.zy / t, gy3.zy / t);
			float4 ry = Nrao.SampleGrad(NraoSampler, float3(wpos.xz / t, 5.0), gx3.xz / t, gy3.xz / t);
			float4 rz = Nrao.SampleGrad(NraoSampler, float3(wpos.xy / t, 5.0), gx3.xy / t, gy3.xy / t);
			ah[i] = ax * bw.x + ay * bw.y + az * bw.z;
			nr[i] = rx * bw.x + ry * bw.y + rz * bw.z;
			nr[i].xy = lerp(float2(0.5, 0.5), nr[i].xy, bw.y);
		}
		else
		{
			float t = TILE[i];
			float4 a1 = Alb.SampleGrad(AlbSampler, float3(pp / t, i), gx / t, gy / t);
			float4 n1 = Nrao.SampleGrad(NraoSampler, float3(pp / t, i), gx / t, gy / t);
			float t2 = t * 2.9;
			float3 uv2 = float3(R.rot2(pp) / t2 + 0.37, i);
			float2 g2x = R.rot2(gx) / t2, g2y = R.rot2(gy) / t2;
			float4 a2 = Alb.SampleGrad(AlbSampler, uv2, g2x, g2y);
			float4 n2 = Nrao.SampleGrad(NraoSampler, uv2, g2x, g2y);
			float2 nn2 = n2.xy * 2.0 - 1.0;
			nn2 = float2(nn2.x * 0.8 + nn2.y * 0.6, -nn2.x * 0.6 + nn2.y * 0.8);
			n2.xy = nn2 * 0.5 + 0.5;
			ah[i] = lerp(a1, a2, mixk);
			nr[i] = lerp(n1, n2, mixk);
		}
		mx = max(mx, ah[i].a * 0.6 + HBIAS[i] + w[i]);
	}
}
float wsum = 0.0;
[unroll] for (int j = 0; j < 8; j++)
{
	float k = w[j] > 0.003 ? max(ah[j].a * 0.6 + HBIAS[j] + w[j] - mx + 0.22, 0.0) : 0.0;
	w[j] = k; wsum += k;
}
wsum = max(wsum, 1e-4);
float3 alb = float3(0, 0, 0); float2 nxy = float2(0, 0); float rough = 0.0; float ao = 0.0; float hb = 0.0;
float4 gt = R.grass_tone(p0, meadow, fp_alg, kiso);
float3 mead_tone = lerp(gt.rgb, G_DRY * 0.92, 0.22) * 0.93;
[unroll] for (int m = 0; m < 8; m++)
{
	if (w[m] <= 0.0) continue;
	float k = w[m] / wsum;
	float3 a;
	if (m <= 1)
	{
		float l = max(dot(ah[m].rgb, LUMA), 1e-4);
		float3 hue_dev = lerp(float3(1, 1, 1), (ah[m].rgb / l) / CMEAN[m], 0.4);
		a = (m == 0 ? gt.rgb : mead_tone) * lerp(1.0, l / LMEAN[m], 0.85) * hue_dev;
	}
	else
	{
		a = ah[m].rgb;
	}
	alb += a * k;
	nxy += (nr[m].xy * 2.0 - 1.0) * k;
	rough += lerp(ROUGHR[m].x, ROUGHR[m].y, nr[m].z) * k;
	ao += nr[m].w * k;
	hb += ah[m].a * k;
}
// ENV2: lawn macro variation (reads at 20-400 m): dry straw patches, lush damp patches, clover, wet low spots, unmown long
// grass (fences / posts / berm feet), service-track strips; near field: clover flower heads
{
	float turf = (w[0] + w[1]) / wsum;
	if (turf > 0.0)
	{
		// (same terms as the grass-blade colour in M_BR_Grass, grass_env2.py MACRO)
		float dryp = smoothstep(0.52, 0.70, R.fbm_v(la, 1.0 / 29.0, float2(41, 41), fp_alg, kiso) + (R.fbm_v(la, 1.0 / 5.3, float2(43, 43), fp_alg, kiso) - 0.5) * 0.35);
		float lushp = smoothstep(0.56, 0.74, R.fbm_v(la, 1.0 / 17.0, float2(63, 63), fp_alg, kiso)) * (1.0 - dryp);
		float clov = smoothstep(0.60, 0.70, R.fbm_v(la, 1.0 / 3.7, float2(57, 57), fp_alg, kiso)) * (1.0 - dryp) * (1.0 - meadow * 0.7);
		float bigt = R.fbm_v(la, 1.0 / 83.0, float2(71, 71), fp_alg, kiso);
		float wetk = saturate(env.r * 1.2);
		float longk = env.a;
		float3 a0 = alb;
		alb *= lerp(0.82, 1.14, smoothstep(0.3, 0.7, bigt));
		alb = lerp(alb, alb * float3(1.45, 1.2, 0.6) + float3(0.015, 0.01, 0.0), dryp * 0.7);
		alb = lerp(alb, alb * float3(0.72, 0.9, 0.66), lushp * 0.7);
		alb = lerp(alb, alb * float3(0.8, 1.0, 0.98), clov * 0.7);
		alb = lerp(alb, alb * float3(0.72, 0.88, 0.70), wetk * 0.75);
		alb = lerp(alb, alb * float3(0.82, 0.92, 0.66) + float3(0.02, 0.016, 0.004) * smoothstep(0.5, 0.8, R.vnoise(p0 * 3.1)), longk * 0.8);
		alb = lerp(alb, alb * float3(1.12, 1.08, 0.86), trk * 0.35);
		alb = lerp(alb, alb * float3(0.86, 0.84, 0.70), rut * 0.6);
		if (fp_lat < 0.012 && clov > 0.2)
		{
			float2 cc = floor(p0 / 0.11);
			float hh = R.hash12(cc + 7.0);
			float2 cp = (cc + 0.5 + (float2(R.hash12(cc + 1.3), R.hash12(cc + 2.9)) - 0.5) * 0.6) * 0.11;
			float fl = (1.0 - smoothstep(0.012, 0.022, length(p0 - cp))) * step(0.82, hh) * clov;
			alb = lerp(alb, float3(0.62, 0.6, 0.55), fl * (1.0 - smoothstep(0.006, 0.012, fp_lat)));
		}
		alb = lerp(a0, alb, turf);
		rough = lerp(rough, min(rough + 0.05, 1.0), longk * turf);
	}
}
// macro variation
float m1 = R.fbm_v(la, 1.0 / 41.0, float2(0, 0), fp_alg, kiso);
float m3 = R.fbm_v(la, 1.0 / 7.3, float2(2, 2), fp_alg, kiso);
float grassk = saturate((1.0 - dirt) * (1.0 - grav) * (1.0 - road) * (1.0 - rock) * (1.0 - forest));
// VEG2: footprints = compacted darker / smoother soil; POM cavity darkening
float soil_here = 1.0 - grassk;
alb *= 1.0 - 0.14 * prints * soil_here;
rough = clamp(rough - 0.08 * prints * soil_here, 0.05, 1.0);
alb *= 1.0 - 0.35 * pom_occ * pom_occ;
alb *= lerp(lerp(1.0, 0.86 + 0.28 * m1, 0.8) * (0.94 + 0.12 * m3), 1.0, grassk * 0.75);
// mowing stripes along the line of fire
float lawnk = w[0] / wsum;
float pass_ = sin(p0.x * 3.14159 / 1.6 + (R.vnoise(float2(p0.x * 0.2, p0.y * 0.02)) - 0.5) * 0.9);
float lay = smoothstep(-0.3, 0.3, pass_) * 2.0 - 1.0;
float sk = (1.0 - smoothstep(0.4, 1.0, fp_lat)) * (1.0 - smoothstep(400.0, 900.0, -p0.y)) * (0.6 + 0.4 * R.vnoise(float2(p0.x * 0.05, p0.y * 0.004)));
alb *= 1.0 + 0.16 * lay * rayh.y * sk * lawnk * (1.0 - env.a);     // ENV2: 0.09 -> 0.16
// grazing turf: blade sides
float graze = 1.0 - smoothstep(0.03, 0.45, max(lerp(vdir.y, cos_v, smoothstep(150.0, 300.0, dist_c)), 0.0));
float grass_all = grassk;
float clump = R.fbm_v(la, 1.7, float2(3.3, 3.3), fp_alg, kiso) * 0.65 + R.fbm_v(la, 6.1, float2(0, 0), fp_alg, kiso) * 0.35;
float3 blade = lerp(gt.rgb, mead_tone, meadow) * float3(0.92, 0.97, 0.95);
blade *= 0.62 + 0.75 * clump;
alb = lerp(alb, blade, graze * grass_all);
// distant meadow / field patches
float far_k = smoothstep(300.0, 1500.0, length(wpos.xz - cam.xz)) * grass_all;
float patches = R.fbm_v(la, 1.0 / 63.0, float2(21, 21), fp_alg, kiso) * 0.6 + R.fbm_v(la, 1.0 / 19.0, float2(4, 4), fp_alg, kiso) * 0.4;
alb *= lerp(1.0, 0.72 + 0.6 * patches, far_k);
alb = lerp(alb, alb * float3(1.12, 1.04, 0.78), smoothstep(0.6, 0.8, R.fbm3(p0 / 140.0 + 2.0)) * far_k * 0.6);
alb *= lerp(1.0, 0.8, w[4] / wsum * smoothstep(0.2, 0.8, forest));
// VEG2: forest floor. Near/mid: moss / needle-litter green patches over the red-brown leaf litter. Far (the hills): the
// floor between the instanced trees read as bare red-brown soil -> blend to a canopy-shadow green-brown (the canopy the
// sparse far LODs do not cover), so wooded hills read as continuous forest.
{
	float fw = w[4] / wsum;
	float mossn = R.fbm_v(la, 1.0 / 3.1, float2(13, 13), fp_alg, kiso);
	alb = lerp(alb, alb * float3(0.78, 0.98, 0.62), fw * smoothstep(0.45, 0.7, mossn) * 0.8);
	float fk = fw * smoothstep(0.35, 0.8, forest) * smoothstep(110.0, 420.0, dist_c);
	float3 canopy = float3(0.046, 0.056, 0.024) * (0.75 + 0.5 * R.fbm_v(la, 1.0 / 11.0, float2(5, 5), fp_alg, kiso));
	alb = lerp(alb, canopy, fk * 0.88);
	rough = lerp(rough, 0.95, fk);
}
float det = 1.0 - smoothstep(0.06, 0.5, fp_alg);
alb = lerp(alb, alb * 0.97, 1.0 - det);
float spec = lerp(0.35, 0.0, grass_all * (0.5 + 0.5 * graze));
// oil stains in the parking
float2 pk = smoothstep(PARKING.xy, PARKING.xy + 3.0, p0) * (1.0 - smoothstep(PARKING.zw - 3.0, PARKING.zw, p0));
float oil = pk.x * pk.y * smoothstep(0.62, 0.7, R.fbm3(p0 * 0.45 + 41.0)) * smoothstep(0.4, 0.6, R.fbm3(p0 * 3.0 + 7.0)) * (1.0 - grass_all);
alb *= 1.0 - 0.55 * oil;
rough = lerp(rough, 0.45, oil * 0.7);
// damp soil / puddles (br_wetness = 0: dry weather)
float soilk = 1.0 - grass_all;
float damp = saturate(max(s2.g * 0.6, s2.b) * 0.8) * soilk;
float level = s2.b * 0.55 - 0.05;
float water = smoothstep(0.0, 0.06, level - hb * 0.6) * step(0.02, s2.b) * soilk;
// ENV2: damp low spots on soil + puddles in the deepest dirt / road / mud hollows; dry dust on worn firing-point ground
{
	float dmp2 = smoothstep(0.25, 0.7, env.r + (nb - 0.5) * 0.3) * soilk;
	alb *= lerp(1.0, 0.7, dmp2);
	rough = lerp(rough, rough * 0.6, dmp2);
	float pud = smoothstep(0.62, 0.75, env.r + (nf - 0.5) * 0.25 - hb * 0.35) * soilk * (1.0 - grav * 0.7);
	water = max(water, pud);
	float dust = smoothstep(0.2, 0.7, env.g) * soilk * (1.0 - dmp2);
	alb = lerp(alb, alb * 1.12 + float3(0.025, 0.022, 0.018), dust * 0.6);
	rough = lerp(rough, min(rough + 0.08, 1.0), dust);
}
alb *= lerp(1.0, 0.62, damp);
rough = lerp(rough, rough * 0.55, damp);
alb *= lerp(1.0, 0.85, water);
rough = lerp(rough, 0.03, water);
spec = lerp(spec, 0.5, max(damp * 0.6, water));
// normal: tangent frame T = +x, B = -z (OpenGL green-up, image up = downrange)
float3 T = normalize(float3(1, 0, 0) - gn * gn.x);
float3 B = -normalize(cross(T, gn));
float2 nn = nxy * det * (1.0 - water);
nn += float2(pr_dx.x, -pr_dx.y) * 0.02 * soil_here;      // VEG2: print walls
float3 n = normalize(T * nn.x + B * nn.y + gn * max(0.25, sqrt(max(0.0, 1.0 - dot(nn, nn)))));
n = normalize(lerp(gn, n, 0.9));
n = normalize(lerp(n, float3(0, 1, 0), water * 0.8));
n = normalize(lerp(n, float3(0, 1, 0), grass_all * graze * 0.75));

Rough = lerp(rough, 1.0, grass_all * graze);
Spec = spec;
AOut = lerp(1.0, ao, 0.85 * det) * lerp(1.0, 0.55, grass_all * graze);
NrmWS = float3(-n.z, n.x, n.y);
return saturate(alb);
