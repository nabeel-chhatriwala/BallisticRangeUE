// WORLD3 M_W3_SteelPlate Custom node: port of BallisticRange range/shaders/steel_plate.gdshader (AR500 plate, painted white)
// + a static set of fresh / painted-over lead hits (the dynamic hit array is not ported: impacts are the weapons FX decals).
// Inputs: UV (plate-local metres, u right, v up, centre 0), PS (plate W, H), Shape (0 gong, 1 ipsc, 2 square), Seed, Wear,
//         NFresh (fresh hits), NOld (painted-over hits)
// Outputs: return = base colour (linear); Rough, Metal, NrmT (tangent-space normal, +Z out of the face)
struct FSP
{
	float hash12(float2 p) { float3 p3 = frac(p.xyx * 0.1031); p3 += dot(p3, p3.yzx + 33.33); return frac((p3.x + p3.y) * p3.z); }
	float2 hash22(float2 p) { float3 p3 = frac(p.xyx * float3(0.1031, 0.1030, 0.0973)); p3 += dot(p3, p3.yzx + 33.33); return frac((p3.xx + p3.yz) * p3.zy); }
	float vnoise(float2 p)
	{
		float2 i = floor(p); float2 f = frac(p); float2 u = f * f * (3.0 - 2.0 * f);
		return lerp(lerp(hash12(i), hash12(i + float2(1, 0)), u.x), lerp(hash12(i + float2(0, 1)), hash12(i + float2(1, 1)), u.x), u.y);
	}
	float2 ipsc(int i, float W)
	{
		const float2 IP[12] = {float2(-0.333, -0.835), float2(0.333, -0.835), float2(0.5, -0.5), float2(0.5, 0.17), float2(0.333, 0.5),
			float2(0.167, 0.5), float2(0.167, 0.835), float2(-0.167, 0.835), float2(-0.167, 0.5), float2(-0.333, 0.5), float2(-0.5, 0.17), float2(-0.5, -0.5)};
		return IP[i] * W;
	}
	// signed distance to the outline (> 0 inside)
	float edge_dist(float2 p, float2 ps, float shape)
	{
		if (shape < 0.5) return ps.x * 0.5 - length(p);
		if (shape > 1.5) return min(ps.x * 0.5 - abs(p.x), ps.y * 0.5 - abs(p.y));
		float d = 1e9; bool inside = false;
		[unroll] for (int i = 0; i < 12; i++)
		{
			float2 a = ipsc(i, ps.x); float2 b = ipsc((i + 1) % 12, ps.x);
			float2 pa = p - a, ba = b - a;
			float h = saturate(dot(pa, ba) / dot(ba, ba));
			d = min(d, length(pa - ba * h));
			if (((a.y > p.y) != (b.y > p.y)) && (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)) inside = !inside;
		}
		return inside ? d : -d;
	}
	// lead strike: splash star + flaked paint + spall halo + crater, composited onto col / rough / metal / h; k = opacity
	void strike(float2 p, float2 c, float R, float sd, float k, inout float3 col, inout float rough, inout float metal, inout float h)
	{
		float2 d = p - c;
		float rr = length(d) / R;
		if (rr > 4.5) return;
		float a = atan2(d.y, d.x);
		float spokes = pow(vnoise(float2(a * 4.0 + sd * 31.0, sd * 7.0)), 3.0) * 1.6 + pow(vnoise(float2(a * 11.0 - sd * 13.0, 3.0)), 4.0) * 1.3;
		float splash = 1.0 - smoothstep(0.55 + spokes, 0.75 + spokes * 1.2, rr);
		float speck = step(0.82, vnoise(d * 900.0 / max(R, 0.01) * 0.02 + sd * 9.0)) * (1.0 - smoothstep(1.0, 2.6 + spokes, rr));
		splash = max(splash * (0.75 + 0.25 * vnoise(d * 400.0)), speck * 0.8);
		float3 lead = float3(0.42, 0.43, 0.45) * (0.75 + 0.35 * vnoise(d * 300.0 + sd));
		col = lerp(col, lead, splash * 0.92 * k);
		rough = lerp(rough, 0.42, splash * k);
		metal = max(metal, splash * 0.55 * k);
		float flake_r = 0.32 + 0.22 * vnoise(float2(a * 2.5 + sd * 17.0, sd * 3.0));
		float flake = (1.0 - smoothstep(flake_r, flake_r + 0.05, rr)) * step(0.5, vnoise(d * 700.0 / max(R, 0.01) * 0.02 + sd * 4.0) + 0.35);
		col = lerp(col, float3(0.26, 0.26, 0.27) * (0.8 + 0.4 * vnoise(d * 500.0)), flake * 0.85 * k);
		rough = lerp(rough, 0.5, flake * k);
		metal = max(metal, flake * 0.6 * k);
		float halo = 1.0 - smoothstep(1.0, 4.5 + spokes, rr * (d.y < 0.0 ? 0.7 : 1.25));
		float dustsp = step(0.72, vnoise(d * 1300.0 + sd * 21.0)) * halo;
		col = lerp(col, float3(0.32, 0.32, 0.33), dustsp * 0.45 * k);
		float crater = 1.0 - smoothstep(0.07, 0.12, rr);
		float rim = (1.0 - smoothstep(0.12, 0.2, rr)) * (1.0 - crater);
		col = lerp(col, float3(0.10, 0.10, 0.11), rim * k);
		col = lerp(col, float3(0.62, 0.62, 0.63), crater * k);
		rough = lerp(rough, 0.28, crater * k);
		metal = max(metal, crater * k);
		h += (-0.25 * R * 0.12 * crater + 0.25 * R * 0.05 * rim) * (0.3 + 0.7 * k);
	}
	float3 shade(float2 p, float2 ps, float shape, float sd, float wear, float nf, float no, out float rough, out float metal, out float h)
	{
		h = 0.0; metal = 0.0;
		float3 paint = float3(0.70, 0.70, 0.66);
		float3 col = paint * (0.96 + 0.06 * vnoise(p * 40.0) + 0.03 * vnoise(float2(p.x * 4.0, p.y * 60.0)));
		rough = 0.5 + 0.25 * vnoise(p * 25.0);
		float blotch = vnoise(p * 9.0 + 3.0) * 0.6 + vnoise(p * 23.0) * 0.4;
		col *= 0.9 + 0.13 * blotch;
		float runs = smoothstep(0.78, 0.95, vnoise(float2(p.x * 70.0, p.y * 2.5 + 4.0))) * smoothstep(-0.2, 0.3, p.y / ps.y);
		col *= 1.0 - 0.12 * runs;
		float lowk = smoothstep(0.1, -0.5, p.y / ps.y);
		col = lerp(col, col * float3(0.86, 0.80, 0.70), lowk * (0.35 + 0.3 * vnoise(p * 14.0)));
		rough = lerp(rough, 0.8, lowk * 0.6);
		// old pockmarks under fresh paint (3 cm cells)
		float2 cell = floor(p / 0.03);
		[unroll] for (int j = -1; j <= 1; j++)
		[unroll] for (int i = -1; i <= 1; i++)
		{
			float2 c = cell + float2(i, j);
			float2 r = hash22(c * 1.37 + 5.1 + sd);
			if (r.x > 0.22 * wear) continue;
			float2 cp = (c + hash22(c * 3.1 + 1.7)) * 0.03;
			float rad = 0.0025 + 0.0045 * r.y;
			float dd = length(p - cp) / (rad * (0.85 + 0.3 * vnoise(p * 900.0)));
			h -= 0.18 * rad * (1.0 - smoothstep(0.0, 1.1, dd));
			h += 0.04 * rad * smoothstep(0.9, 1.1, dd) * (1.0 - smoothstep(1.1, 1.6, dd));
			col *= 1.0 - 0.05 * (1.0 - smoothstep(0.5, 1.3, dd));
			rough = lerp(rough, 0.62, 0.4 * (1.0 - smoothstep(0.4, 1.2, dd)));
		}
		// rust bleeding from the chain eyes / shackle bolts, streaking down
		float ax = (shape > 0.5 && shape < 1.5 ? 0.12 : 0.3) * ps.x;
		float ay = shape < 0.5 ? sqrt(max(0.0, ps.x * ps.x * 0.25 - ax * ax)) - 0.02 * ps.x : ps.y * 0.5 - 0.02 * ps.x;
		[unroll] for (int e = 0; e < 2; e++)
		{
			float2 ep = float2(e == 0 ? -ax : ax, ay);
			float2 dq = p - ep;
			float rr = length(dq) / 0.018;
			float bloom = 1.0 - smoothstep(0.4, 1.0 + 0.5 * vnoise(p * 300.0), rr);
			float run = (1.0 - smoothstep(0.004, 0.011, abs(dq.x + 0.003 * sin(dq.y * 120.0)))) * smoothstep(0.01, 0.0, dq.y)
				* (1.0 - smoothstep(0.0, 0.07 + 0.05 * vnoise(float2(ep.x * 50.0, 1.0)), -dq.y));
			float rust = saturate(max(bloom, run * (0.35 + 0.4 * vnoise(float2(p.x * 400.0, p.y * 30.0)))));
			col = lerp(col, float3(0.30, 0.13, 0.05) * (0.7 + 0.5 * vnoise(p * 220.0)), rust * 0.85);
			rough = lerp(rough, 0.85, rust);
		}
		// chipped paint at the flame-cut edges
		float ed = edge_dist(p, ps, shape);
		float chip = 1.0 - smoothstep(0.002, 0.004 + 0.008 * vnoise(p * 90.0), abs(ed));
		col = lerp(col, float3(0.20, 0.17, 0.14) * (0.8 + 0.4 * vnoise(p * 200.0)), chip);
		rough = lerp(rough, 0.7, chip);
		// hits: painted-over (old) then fresh; clustered around the aim point, only inside the outline
		float Rb = clamp(0.06 * ps.x, 0.012, 0.05);
		[loop] for (int k = 0; k < 24; k++)
		{
			float fk = float(k);
			if (fk >= nf + no) break;
			float2 r = hash22(float2(fk * 7.13 + 1.0, sd * 3.7 + 2.0));
			float2 r2 = hash22(float2(fk * 3.1 + 9.0, sd + 5.0));
			float2 c = ((r + r2) * 0.5 - 0.5) * ps * float2(0.95, 0.75);      // triangular distribution: centre-heavy
			if (edge_dist(c, ps, shape) < Rb * 0.6) continue;
			float R = Rb * (0.7 + 0.6 * hash12(float2(fk, sd + 11.0)));
			bool old = fk >= nf;
			strike(p, c, R, hash12(float2(fk + 0.5, sd)) * 10.0, old ? 0.28 : 1.0, col, rough, metal, h);
		}
		return col;
	}
};
FSP S;
float rough, metal, h;
float3 col = S.shade(UV, PS, Shape, Seed, Wear, NFresh, NOld, rough, metal, h);
// height -> tangent-space normal via screen derivatives (UV metres = tangent frame u right, v up)
float2 dux = ddx(UV), duy = ddy(UV);
float dhx = ddx(h), dhy = ddy(h);
float det = dux.x * duy.y - dux.y * duy.x;
float2 g = abs(det) > 1e-12 ? float2(dhx * duy.y - dhy * dux.y, dhy * dux.x - dhx * duy.x) / det : float2(0, 0);
g = clamp(g, -2.0, 2.0);
NrmT = normalize(float3(-g.x, -g.y, 1.0));
Rough = rough;
Metal = metal;
return col;
