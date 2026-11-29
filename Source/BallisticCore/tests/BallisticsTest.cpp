// BallisticsTest.cpp — standalone parity + physics test for the C++ ballistics port.
// C++ port of the Godot test tests/ballistics_test.gd: every check there is reproduced here against the same
// reference data (tests/ballistics_ref.json, generated from the validated JS solver by tests/ballistics_ref.mjs).
// Tolerances are the GDScript ones or tighter (see the "tighter than GD" notes).
//
// Usage: BallisticsTest [path/to/ballistics_ref.json] [quick=1] [reps=N]       exit code 0 = pass, 1 = fail
// Build: ../build_test.sh (MSVC from WSL).
//
// Not part of the engine module: exclude tests/ from the Unreal build (it defines main()).
#if !defined(WITH_ENGINE)

#include "../Ballistics.h"
#include "../GunData.h"
#include "MiniJson.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace BR;
using MiniJson::Value;

namespace
{

constexpr double YD = 0.9144;
constexpr double IN = 0.0254;
constexpr double FPS = 0.3048;
constexpr double GR = 6.479891e-5;
constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
constexpr double Inf = std::numeric_limits<double>::infinity();

int g_pass = 0;
int g_fail = 0;
std::map<std::string, std::string> g_args;

std::string Fmt(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	char buf[1024];
	std::vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	return buf;
}

void Check(const std::string& name, bool ok, const std::string& detail = "")
{
	(ok ? g_pass : g_fail)++;
	std::printf("%s  %s%s\n", ok ? " ok " : "FAIL", name.c_str(), detail.empty() ? "" : ("  — " + detail).c_str());
}

std::string E(double x) { return x != 0.0 ? Fmt("%.3e", x) : "0"; }

Vec3 V(const Value& a) { return {a[0].Num(), a[1].Num(), a[2].Num()}; }
double NumOrNaN(const Value& v) { return v.IsNull() ? NaN : v.Num(); }

// Wind fields mirrored from tests/ballistics_ref.mjs (WIND_AT).
Vec3 WindGust(const Vec3& p, double t)
{
	const double r = -p.z;
	return {4.0 + 2.0 * std::sin(r * 0.004) + std::sin(t * 1.7), 0.5 * std::sin(r * 0.01 + 1.0), -1.5 + 0.001 * r};
}
Vec3 WindShear(const Vec3& p, double /*t*/) { return {1.5 + 0.6 * (p.y + 2.0), 0.0, 0.5}; }

// GD: to_params. JSON (snake_case GDScript form) → ShotParams. Unknown keys are an error, so nothing is silently lost.
ShotParams ToParams(const Value& q)
{
	ShotParams p;
	for (const auto& [k, v] : q.Obj())
	{
		if (k == "origin") p.origin = V(v);
		else if (k == "direction") p.direction = V(v);
		else if (k == "wind") p.wind = V(v);
		else if (k == "wind_at")
		{
			if (v.Str() == "gust") p.wind_at = WindGust;
			else if (v.Str() == "shear") p.wind_at = WindShear;
			else throw std::runtime_error("unknown wind_at " + v.Str());
		}
		else if (k == "muzzle_velocity_ms") p.muzzle_velocity_ms = v.Num();
		else if (k == "bc") p.bc = v.Num();
		else if (k == "drag_model")
		{
			if (!ParseDragModel(v.Str(), p.drag_model)) throw std::runtime_error("bad drag_model " + v.Str());
		}
		else if (k == "mass_kg") p.mass_kg = v.Num();
		else if (k == "diameter_m") p.diameter_m = v.Num();
		else if (k == "length_m") p.length_m = v.Num();
		else if (k == "twist_m") p.twist_m = v.Num();
		else if (k == "twist_dir") p.twist_dir = static_cast<int>(v.Num());
		else if (k == "temp_c") p.temp_c = v.Num();
		else if (k == "pressure_hpa") p.pressure_hpa = v.Num();
		else if (k == "humidity") p.humidity = v.Num();
		else if (k == "latitude_deg") p.latitude_deg = v.Num();
		else if (k == "bearing_deg") p.bearing_deg = v.Num();
		else if (k == "max_time") p.max_time = v.Num();
		else if (k == "max_distance") p.max_distance = v.Num();
		else if (k == "ground_y") p.ground_y = v.Num();
		else if (k == "gravity") p.gravity = v.Num();
		else if (k == "enable")
		{
			for (const auto& [ek, ev] : v.Obj())
			{
				if (ek == "drag") p.enable.drag = ev.Bool();
				else if (ek == "wind") p.enable.wind = ev.Bool();
				else if (ek == "coriolis") p.enable.coriolis = ev.Bool();
				else if (ek == "spin_drift") p.enable.spin_drift = ev.Bool();
				else if (ek == "aero_jump") p.enable.aero_jump = ev.Bool();
				else throw std::runtime_error("unknown enable key " + ek);
			}
		}
		else throw std::runtime_error("unknown param key " + k);
	}
	return p;
}

// GD: _gun_params (gun + standard atmosphere)
ShotParams GunParams(const char* id)
{
	const Gun* g = FindGun(id);
	if (!g)
		throw std::runtime_error(std::string("unknown gun ") + id);
	ShotParams p = MakeShotParams(*g);
	p.temp_c = 15.0;
	p.pressure_hpa = 1013.25;
	p.humidity = 0.0;
	return p;
}

const Vec3& Last(const ShotResult& tr) { return tr.pos.back(); }

double Hypot2(double a, double b) { return std::sqrt(a * a + b * b); }

// ------------------------------------------------------------------------------------------------ scalar functions
void ScalarParity(const Value& ref)
{
	std::printf("\n=== Scalar functions (atmosphere, gravity, drag, stability) ===\n");
	double worst = 0.0;
	for (const Value& a : ref["atmospheres"].Arr())
	{
		const Atmosphere g = ComputeAtmosphere(a["temp_c"].Num(), a["pressure_hpa"].Num(), a["humidity"].Num());
		const std::pair<double, double> rel[] = {{g.rho, a["rho"].Num()},
		                                         {g.speed_of_sound, a["speed_of_sound"].Num()},
		                                         {g.vapor_pressure_hpa, a["vapor_pressure_hpa"].Num()}};
		for (const auto& [mine, theirs] : rel)
			worst = std::max(worst, std::abs(mine - theirs) / std::max(std::abs(theirs), 1e-12));
		worst = std::max(worst, std::abs(g.density_altitude_m - a["density_altitude_m"].Num()) / 1000.0);
	}
	Check("atmosphere() matches JS (rel ≤ 1e-12)", worst <= 1e-12, "max rel " + E(worst));
	worst = 0.0;
	for (const Value& gv : ref["gravity"].Arr())
		worst = std::max(worst, std::abs(NormalGravity(gv[0].Num()) - gv[1].Num()));
	Check("normal_gravity() matches JS (≤ 1e-12)", worst <= 1e-12, "max " + E(worst));
	worst = 0.0;
	for (const Value& d : ref["drag"].Arr())
	{
		DragModel m{};
		if (!ParseDragModel(d[0].Str(), m))
			throw std::runtime_error("bad drag model in ref");
		worst = std::max(worst, std::abs(DragCd(m, d[1].Num()) - d[2].Num()));
	}
	Check(Fmt("drag_cd() G1/G7 grids match JS (%d Mach points, ≤ 1e-12)", int(ref["drag"].size())), worst <= 1e-12,
	      "max " + E(worst));
	worst = 0.0;
	for (const Value& s : ref["stability"].Arr())
	{
		const double sg = StabilityFactor(s[1].Num(), s[2].Num(), s[3].Num(), s[4].Num(), s[5].Num(), s[6].Num(), s[7].Num());
		worst = std::max(worst, std::abs(sg - s[8].Num()) / s[8].Num());
	}
	Check("stability_factor() matches JS (rel ≤ 1e-12)", worst <= 1e-12, "max rel " + E(worst));
}

// ------------------------------------------------------------------------------------------------ GunData
void GunDataParity(const Value& ref)
{
	std::printf("\n=== GunData vs the gun parameters in the reference (guns.js) ===\n");
	bool ok = kNumGuns == 4 && kNumCalibers == 4;
	std::string why;
	for (const Gun& g : kGuns)
		if (!FindCaliber(g.caliber)) { ok = false; why += Fmt(" %s:caliber", g.id); }
	int n = 0;
	for (const Value& z : ref["zeros"].Arr())
	{
		const std::string id = z["id"].Str();
		const Gun* g = FindGun(id.substr(0, id.find('/')));
		if (!g) { ok = false; why += " " + id; continue; }
		const ShotParams q = ToParams(z["params"]);
		const ShotParams p = MakeShotParams(*g);
		// guns.gd stores mass as N·GRAIN; the reference stores the JS product. Allow 1 ulp-ish for that one.
		const bool same = p.muzzle_velocity_ms == q.muzzle_velocity_ms && p.bc == q.bc && p.drag_model == q.drag_model
		               && std::abs(p.mass_kg - q.mass_kg) <= 1e-15 * q.mass_kg && p.diameter_m == q.diameter_m
		               && p.length_m == q.length_m && p.twist_m == q.twist_m && p.twist_dir == q.twist_dir
		               && g->sight_height_m == z["sight_height_m"].Num();
		if (!same) { ok = false; why += " " + id; }
		++n;
	}
	Check(Fmt("GunData: %d guns / %d calibers; ballistic fields equal the reference in %d zero cases", int(kNumGuns),
	          int(kNumCalibers), n), ok, why);
}

// ------------------------------------------------------------------------------------------------ trajectories
double TolPos(double r, double defl) { return r <= 1000.0 ? 0.001 : std::max(0.001, 0.005 * defl); }

std::string Reason(const std::string& js)
{
	if (js == "maxDistance") return "max_distance";
	if (js == "maxTime") return "max_time";
	return js;
}

void ShotParity(const Value& ref)
{
	const Value& shots = ref["shots"];
	std::printf("\n=== simulate_shot + sample_at_range vs JS (%d shots; samples every 100 m to 2000 m) ===\n", int(shots.size()));
	std::printf("tolerance: |Δx|,|Δy| ≤ 1 mm at ≤ 1000 m, ≤ max(1 mm, 0.5 %% of deflection from bore line) beyond; TOF ≤ 20 µs/0.05 %%; v ≤ 0.01 m/s/0.05 %%\n");
	std::printf("%-34s %6s %6s %-12s | %9s %9s | %9s %7s | %8s %8s | %7s %7s | %s\n", "shot", "pts", "Δpts", "end",
	            "≤1000 mm", "@far mm", "far %defl", "far m", "ΔTOF µs", "Δv mm/s", "Δcor mm", "Δsd mm", "");
	double g_near = 0.0, g_far_pct = 0.0, g_t = 0.0, g_v = 0.0, g_cor = 0.0, g_sd = 0.0, g_jump = 0.0, g_mach = 0.0;
	int n_bad = 0;
	for (const Value& s : shots.Arr())
	{
		const ShotParams p = ToParams(s["params"]);
		const ShotResult tr = SimulateShot(p);
		const Value& R = s["ref"];
		const Vec3 origin = p.origin;
		const Vec3 d0 = p.direction.Normalized();
		double near = 0.0, far_mm = 0.0, far_pct = 0.0, far_r = 0.0, dt_max = 0.0, dv_max = 0.0;
		bool ok = true;
		std::string why;
		for (const Value& smp : R["samples"].Arr())
		{
			if (smp.IsNull())
				continue;
			const double r = smp[0].Num();
			const auto q = SampleAtRange(tr, r);
			if (!q)
			{
				ok = false;
				why += Fmt(" missing@%d", int(r));
				continue;
			}
			const double e = std::max(std::abs(q->pos.x - smp[2].Num()), std::abs(q->pos.y - smp[3].Num()));
			const double lk = r / -d0.z;
			const double defl = Hypot2(smp[2].Num() - (origin.x + d0.x * lk), smp[3].Num() - (origin.y + d0.y * lk));
			if (e > TolPos(r, defl)) { ok = false; why += Fmt(" pos@%d", int(r)); }
			const double et = std::abs(q->t - smp[1].Num());
			const double ev = (q->vel - Vec3{smp[5].Num(), smp[6].Num(), smp[7].Num()}).Length();
			const double tol_t = r <= 1000.0 ? 2e-5 : std::max(2e-5, 5e-4 * smp[1].Num());
			const double tol_v = r <= 1000.0 ? 0.01 : std::max(0.01, 5e-4 * smp[8].Num());
			if (et > tol_t) { ok = false; why += Fmt(" tof@%d", int(r)); }
			if (ev > tol_v) { ok = false; why += Fmt(" v@%d", int(r)); }
			const double em = std::abs(q->mach - smp[9].Num());
			if (em > 1e-4) { ok = false; why += Fmt(" mach@%d", int(r)); }
			g_mach = std::max(g_mach, em);
			dt_max = std::max(dt_max, et);
			dv_max = std::max(dv_max, ev);
			if (r <= 1000.0)
				near = std::max(near, e);
			if (r >= far_r)
			{
				far_r = r;
				far_mm = e * 1000.0;
				far_pct = 100.0 * e / std::max(defl, 1e-9);
			}
		}
		// end point / reason / components
		const Value& end_ref = R["end_cmp"];
		const Vec3 endp = Last(tr);
		const std::string reason = ToString(tr.end_reason);
		if (reason != Reason(R["end_reason"].Str()))
		{
			ok = false;
			why += " reason(" + reason + " vs " + R["end_reason"].Str() + ")";
		}
		const double r_end = origin.z - endp.z;
		const double e_end = (endp - Vec3{end_ref[1].Num(), end_ref[2].Num(), end_ref[3].Num()}).Length();
		if (e_end > TolPos(r_end, std::abs(r_end * 0.05)) + 2e-4) { ok = false; why += Fmt(" endpos(%.3f mm)", e_end * 1000.0); }
		if (std::abs(tr.tof_s - end_ref[0].Num()) > std::max(2e-5, 5e-4 * end_ref[0].Num())) { ok = false; why += " tof_end"; }
		const long npts = static_cast<long>(tr.size());
		const long ref_pts = static_cast<long>(R["n_points"].Num());
		if (std::labs(npts - ref_pts) > 1) { ok = false; why += " npts"; }
		if (std::abs(tr.sg - R["sg"].Num()) > 1e-12 * R["sg"].Num()) { ok = false; why += " sg"; }
		if (tr.stable != R["stable"].Bool()) { ok = false; why += " stable"; } // tighter than GD: also checked
		const Value& rc = R["components"];
		const double e_cor = (tr.components.coriolis_m - V(rc["coriolis_m"])).Length();
		// JS's max_time end point is 0.5 ms later than ours: scale its Litz offset (∝ t^1.83) to our end time
		const Vec3 sd_ref = V(rc["spin_drift_m"]) * std::pow(tr.tof_s / R["tof_s"].Num(), 1.83);
		const double e_sd = (tr.components.spin_drift_m - sd_ref).Length();
		if (e_cor > std::max(5e-5, 0.01 * V(rc["coriolis_m"]).Length())) { ok = false; why += " coriolis"; }
		if (e_sd > 1e-4) { ok = false; why += " spin"; }
		// Tighter than GD (1e-6 rel there, because Godot's wind Vector3 is float32): everything here is double.
		const AeroJump& aj = tr.components.aero_jump_rad;
		const double rh = rc["aero_jump_rad"][0].Num(), rv = rc["aero_jump_rad"][1].Num();
		if (std::abs(aj.horizontal - rh) > 1e-12 * std::abs(rh) + 1e-15 || std::abs(aj.vertical - rv) > 1e-12 * std::abs(rv) + 1e-15)
		{
			ok = false;
			why += " jump";
		}
		g_jump = std::max({g_jump, std::abs(aj.horizontal - rh) / std::max(std::abs(rh), 1e-300),
		                   std::abs(aj.vertical - rv) / std::max(std::abs(rv), 1e-300)});
		g_near = std::max(g_near, near);
		g_far_pct = std::max(g_far_pct, far_pct);
		g_t = std::max(g_t, dt_max);
		g_v = std::max(g_v, dv_max);
		g_cor = std::max(g_cor, e_cor);
		g_sd = std::max(g_sd, e_sd);
		if (!ok)
			++n_bad;
		std::printf("%-34s %6ld %6ld %-12s | %9.4f %9.4f | %9.5f %7d | %8.3f %8.3f | %7.4f %7.4f | %s\n",
		            s["id"].Str().substr(0, 34).c_str(), npts, npts - ref_pts, reason.c_str(), near * 1000.0, far_mm,
		            far_pct, int(far_r), dt_max * 1e6, dv_max * 1000.0, e_cor * 1000.0, e_sd * 1000.0,
		            ok ? "ok" : ("FAIL" + why).c_str());
	}
	Check(Fmt("trajectory parity: %d shots", int(shots.size())), n_bad == 0,
	      Fmt("%d failing; worst ≤1000 m %.4f mm, worst far %.5f %% of deflection, ΔTOF %.2f µs, Δv %.2f mm/s, Δcoriolis %.4f mm",
	          n_bad, g_near * 1000.0, g_far_pct, g_t * 1e6, g_v * 1000.0, g_cor * 1000.0));
	std::printf("     (also: worst ΔMach %.2e, Δspin drift %.4f mm, aero-jump rel %.2e)\n", g_mach, g_sd * 1000.0, g_jump);
}

void ZeroParity(const Value& ref)
{
	const Value& zeros = ref["zeros"];
	std::printf("\n=== solve_zero_angle vs JS (%d cases, tolerance 1 µrad) ===\n", int(zeros.size()));
	double worst = 0.0;
	std::string worst_id;
	int bad = 0;
	for (const Value& z : zeros.Arr())
	{
		const double th = SolveZeroAngle(ToParams(z["params"]), z["zero_range_m"].Num(), z["sight_height_m"].Num());
		const double e = std::abs(th - z["theta"].Num());
		if (e > worst) { worst = e; worst_id = z["id"].Str(); }
		if (e > 1e-6)
		{
			++bad;
			std::printf("FAIL zero %s: %.9f vs %.9f rad\n", z["id"].Str().c_str(), th, z["theta"].Num());
		}
	}
	Check(Fmt("zero angles: %d cases within 1 µrad", int(zeros.size())), bad == 0,
	      Fmt("max |Δθ| = %.4f µrad (%s)", worst * 1e6, worst_id.c_str()));
}

void DopeParity(const Value& ref)
{
	const Value& dopes = ref["dopes"];
	std::printf("\n=== dope_table vs JS (%d tables) ===\n", int(dopes.size()));
	std::printf("%-28s | %10s %10s | %10s %10s | %9s %9s %9s\n", "table", "Δdrop≤1k", "Δwind≤1k", "Δdrop far", "Δwind far",
	            "Δmrad", "ΔTOF µs", "Δv mm/s");
	int bad = 0;
	double w_near = 0.0, w_far = 0.0;
	for (const Value& d : dopes.Arr())
	{
		std::vector<double> ranges;
		for (const Value& r : d["ranges"].Arr())
			ranges.push_back(r.Num());
		const std::vector<DopeRow> rows = DopeTable(ToParams(d["params"]), d["zero_range_m"].Num(), d["sight_height_m"].Num(), ranges);
		double dn = 0.0, wn = 0.0, df = 0.0, wf = 0.0, dm = 0.0, dt = 0.0, dv = 0.0;
		bool ok = rows.size() == d["rows"].size(); // tighter than GD: row count checked too
		for (std::size_t i = 0; i < rows.size() && ok; ++i)
		{
			const DopeRow& g = rows[i];
			const Value& j = d["rows"][i];
			const double r = j["range_m"].Num();
			if (g.range_m != r)
				ok = false;
			if (j["drop_m"].IsNull())
			{
				if (!std::isnan(g.drop_m))
					ok = false;
				continue;
			}
			const double jd = j["drop_m"].Num(), jw = j["wind_m"].Num();
			const double e_d = std::abs(g.drop_m - jd);
			const double e_w = std::abs(g.wind_m - jw);
			const double tol_d = r <= 1000.0 ? 0.001 : std::max(0.001, 0.005 * std::abs(jd));
			const double tol_w = r <= 1000.0 ? 0.001 : std::max(0.001, 0.005 * std::max(std::abs(jw), std::abs(jd) * 0.05));
			if (e_d > tol_d || e_w > tol_w)
				ok = false;
			if (std::abs(g.tof_s - j["tof_s"].Num()) > (r <= 1000.0 ? 2e-5 : 5e-4 * j["tof_s"].Num()))
				ok = false;
			if (std::abs(g.velocity_ms - j["velocity_ms"].Num()) > (r <= 1000.0 ? 0.01 : 5e-4 * j["velocity_ms"].Num()))
				ok = false;
			if (r <= 1000.0)
			{
				dn = std::max(dn, e_d);
				wn = std::max(wn, e_w);
			}
			else
			{
				df = std::max(df, e_d / std::abs(jd));
				wf = std::max(wf, e_w);
			}
			dm = std::max(dm, std::max(std::abs(g.drop_mrad - j["drop_mrad"].Num()), std::abs(g.wind_mrad - j["wind_mrad"].Num())));
			dt = std::max(dt, std::abs(g.tof_s - j["tof_s"].Num()));
			dv = std::max(dv, std::abs(g.velocity_ms - j["velocity_ms"].Num()));
		}
		w_near = std::max(w_near, std::max(dn, wn));
		w_far = std::max(w_far, df);
		if (!ok)
			++bad;
		std::printf("%-28s | %8.4fmm %8.4fmm | %9.5f%% %8.4fmm | %9.6f %9.3f %9.3f %s\n", d["id"].Str().substr(0, 28).c_str(),
		            dn * 1000.0, wn * 1000.0, df * 100.0, wf * 1000.0, dm, dt * 1e6, dv * 1000.0, ok ? "" : "FAIL");
	}
	Check(Fmt("dope tables: %d tables", int(dopes.size())), bad == 0,
	      Fmt("worst ≤1000 m %.4f mm, worst far drop %.5f %%", w_near * 1000.0, w_far * 100.0));
}

// ------------------------------------------------------------------------------------------------ physics checks
// (ported from ~/gunrange/tests/ballistics.test.mjs via ballistics_test.gd)
ShotParams Load(double mv_fps, double bc, DragModel model, double gr, double d_in, double l_in, double twist_in = 10.0)
{
	ShotParams p;
	p.muzzle_velocity_ms = mv_fps * FPS;
	p.bc = bc;
	p.drag_model = model;
	p.mass_kg = gr * GR;
	p.diameter_m = d_in * IN;
	p.length_m = l_in * IN;
	p.twist_m = twist_in * IN;
	p.twist_dir = 1;
	p.enable.coriolis = p.enable.spin_drift = p.enable.aero_jump = false;
	return p;
}

EffectFlags Off() // GD: OFF = {coriolis, spin_drift, aero_jump: false}
{
	EffectFlags f;
	f.coriolis = f.spin_drift = f.aero_jump = false;
	return f;
}

struct RefRow
{
	double yd, drop_in, wind_in, vel_fps; // NaN = not given
};
struct RefCase
{
	ShotParams p;
	double zero_yd, sight_in, tol_drop, tol_wind, tol_vel;
	std::vector<RefRow> rows;
};

void PhysicsChecks()
{
	std::printf("\n=== Reference comparisons (published / py-ballisticcalc), same as the JS suite ===\n");
	const ShotParams smk = Load(2600, 0.243, DragModel::G7, 175, 0.308, 1.24);
	const ShotParams smk_g1 = Load(2600, 0.505, DragModel::G1, 175, 0.308, 1.24);
	const ShotParams m855 = Load(3025, 0.151, DragModel::G7, 62, 0.224, 0.906, 7);
	const ShotParams amax = Load(2815, 1.050, DragModel::G1, 750, 0.510, 2.43, 15);
	const std::vector<RefCase> refs = {
		{smk, 100, 1.5, 0.02, 0.03, 0.01, {{300, 15.86, 7.32, 2073.4}, {600, 104.68, 33.09, 1609.8}, {1000, 432.05, 112.15, 1088.1}}},
		{smk_g1, 100, 1.5, 0.03, 0.05, 0.01, {{100, 0, 0.6, 2427}, {200, 4.4, 2.9, 2262}, {300, 15.7, 6.9, 2102}, {400, NaN, 12.5, 1949}, {500, NaN, 20.3, 1803}}},
		{smk_g1, 200, 1.5, 0.03, 1, 1, {{100, -2.2, NaN, NaN}, {300, 9.1, NaN, NaN}, {400, 25.8, NaN, NaN}, {500, 51.8, NaN, NaN}}},
		{m855, 100, 1.5, 0.02, 0.03, 0.01, {{300, 12.53, 10.02, 2133.0}, {500, 56.41, 31.73, 1630.7}, {600, 96.53, 49.19, 1402.1}}},
		{amax, 200, 1.8, 0.03, 1, 0.01, {{100, -1.4, NaN, 2727}, {300, 6.4, NaN, 2557}, {400, 18.2, NaN, 2474}, {500, 35.6, NaN, 2393}}},
		{amax, 200, 1.8, 0.02, 0.03, 0.01, {{500, 35.69, 8.12, 2385.3}, {1000, 224.11, 35.37, 1995.4}}},
	};
	for (const RefCase& R : refs)
	{
		ShotParams p = R.p;
		p.wind = {10 * MPH, 0, 0};
		std::vector<double> rr;
		for (const RefRow& row : R.rows)
			rr.push_back(row.yd * YD);
		const std::vector<DopeRow> dope = DopeTable(p, R.zero_yd * YD, R.sight_in * IN, rr);
		for (std::size_t i = 0; i < R.rows.size(); ++i)
		{
			const RefRow& row = R.rows[i];
			const DopeRow& d = dope[i];
			const double d_in = d.drop_m / IN, w_in = d.wind_m / IN, v_f = d.velocity_ms / FPS;
			const std::string tag = Fmt("%s %dgr @%dyd", ToString(p.drag_model), int(std::lround(p.mass_kg / GR)), int(row.yd));
			if (!std::isnan(row.drop_in))
				Check(tag + " drop", std::abs(d_in - row.drop_in) <= std::max(R.tol_drop * std::abs(row.drop_in), 0.3),
				      Fmt("%.2f vs %g in", d_in, row.drop_in));
			if (!std::isnan(row.wind_in))
				Check(tag + " wind", std::abs(w_in - row.wind_in) <= std::max(R.tol_wind * row.wind_in, 0.15),
				      Fmt("%.2f vs %g in", w_in, row.wind_in));
			if (!std::isnan(row.vel_fps))
				Check(tag + " velocity", std::abs(v_f - row.vel_fps) / row.vel_fps <= R.tol_vel, Fmt("%.1f vs %g fps", v_f, row.vel_fps));
		}
	}

	std::printf("\n=== Atmosphere / gravity / drag / stability ===\n");
	const Atmosphere s = ComputeAtmosphere();
	Check("ICAO density ≈ 1.2250", std::abs(s.rho - 1.2250) < 0.0015, Fmt("%.5f", s.rho));
	Check("ICAO speed of sound ≈ 340.294 m/s", std::abs(s.speed_of_sound - 340.294) < 0.05, Fmt("%.3f", s.speed_of_sound));
	Check("density altitude at STD = 0", std::abs(s.density_altitude_m) < 1e-6, Fmt("%.4f", s.density_altitude_m));
	const Atmosphere h50 = ComputeAtmosphere(20, 1013.25, 50);
	Check("CIPM 20°C/1013.25 hPa/50% ≈ 1.1992", std::abs(h50.rho - 1.1992) < 0.0005, Fmt("%.5f", h50.rho));
	Check("vapour pressure 20°C/50% ≈ 11.7 hPa", std::abs(h50.vapor_pressure_hpa - 11.74) < 0.1, Fmt("%.3f", h50.vapor_pressure_hpa));
	double prev = Inf, prev_c = 0.0;
	bool mono = true, mono_c = true;
	for (int rh = 0; rh <= 100; rh += 10)
	{
		const Atmosphere a = ComputeAtmosphere(25, 1000, rh);
		if (!(a.rho < prev)) mono = false;
		if (!(a.speed_of_sound > prev_c)) mono_c = false;
		prev = a.rho;
		prev_c = a.speed_of_sound;
	}
	Check("density decreases with humidity", mono);
	Check("speed of sound increases with humidity", mono_c);
	const Atmosphere hot = ComputeAtmosphere(30, 1013.25, 0);
	const double rule_ft = 118.8 * 15.0;
	Check("density altitude 30°C ≈ rule of thumb (±15%)", std::abs(hot.density_altitude_m / 0.3048 - rule_ft) / rule_ft < 0.15,
	      Fmt("%.0f ft", hot.density_altitude_m / 0.3048));
	const Atmosphere hi = ComputeAtmosphere(15 - 0.0065 * 1500, 1013.25 * std::pow(1 - 0.0065 * 1500 / 288.15, 5.25588), 0);
	Check("ISA 1500 m → density altitude ≈ 1500 m", std::abs(hi.density_altitude_m - 1500) < 5, Fmt("%.1f", hi.density_altitude_m));
	Check("normal gravity equator", std::abs(NormalGravity(0) - 9.7803253359) < 1e-9);
	Check("normal gravity pole", std::abs(NormalGravity(90) - 9.8321849378) < 1e-7);
	Check("normal gravity 45°", std::abs(NormalGravity(45) - 9.80620) < 2e-5);
	Check("drag table nodes exact", std::abs(DragCd(DragModel::G1, 1.0) - 0.4805) < 1e-6 && std::abs(DragCd(DragModel::G7, 1.0) - 0.3803) < 1e-6
	                                    && std::abs(DragCd(DragModel::G7, 2.5) - 0.2697) < 1e-6 && std::abs(DragCd(DragModel::G1, 0.5) - 0.2032) < 1e-6);
	bool within = true;
	for (int i = 0; i < 26; ++i)
	{
		const double c = DragCd(DragModel::G7, 0.95 + i * 0.001);
		if (c < 0.2054 - 1e-9 || c > 0.2993 + 1e-9) within = false;
	}
	Check("PCHIP: no overshoot across the transonic knee", within);
	const double tcal = 10.0 / 0.308, lcal = 1.24 / 0.308;
	const double sg_hand = 30.0 * 175.0 / (tcal * tcal * std::pow(0.308, 3) * lcal * (1 + lcal * lcal)) * std::pow(2600.0 / 2800.0, 1.0 / 3.0) * (29.92 / 29.9213);
	const double sg = StabilityFactor(175 * GR, 0.308 * IN, 1.24 * IN, 10 * IN, 2600 * FPS, 15, 1013.25);
	Check("Miller Sg .308 175 SMK 1:10 = hand calc", std::abs(sg - sg_hand) / sg_hand < 1e-3, Fmt("%.3f vs %.3f", sg, sg_hand));
	const double sg_cold = StabilityFactor(175 * GR, 0.308 * IN, 1.24 * IN, 10 * IN, 2600 * FPS, -10, 1013.25);
	const double sg_high = StabilityFactor(175 * GR, 0.308 * IN, 1.24 * IN, 10 * IN, 2600 * FPS, 15, 800);
	Check("Sg lower when cold, higher at altitude", sg_cold < sg && sg_high > sg);

	std::printf("\n=== Trajectory physics ===\n");
	ShotParams base = GunParams("m700");
	base.wind = {};
	base.origin = {0, 1.2, 0};
	base.direction = {0, 0, -1};
	base.max_distance = 2500.0;
	base.max_time = 8.0;
	base.ground_y = -1e9;
	// vacuum parabola
	{
		const double th = 0.05, v0 = 800.0, gg = 9.80665;
		ShotParams p = base;
		p.muzzle_velocity_ms = v0;
		p.direction = {0, std::sin(th), -std::cos(th)};
		p.enable = EffectFlags::AllOff();
		p.gravity = gg;
		p.ground_y = 0.0;
		p.max_distance = 1e9;
		p.max_time = 20.0;
		const ShotResult tr = SimulateShot(p);
		double max_rel = 0.0, max_abs = 0.0;
		for (std::size_t i = 0; i < tr.size(); ++i)
		{
			const double t = tr.t[i];
			const double ye = 1.2 + v0 * std::sin(th) * t - 0.5 * gg * t * t;
			const double ze = -v0 * std::cos(th) * t;
			// GD tolerance (float32 output there): 20 µm + 1 float32 ulp. Here the output is double.
			max_rel = std::max({max_rel, std::abs(tr.pos[i].y - ye) / (2e-5 + 1.2e-7 * std::abs(ye)),
			                    std::abs(tr.pos[i].z - ze) / (2e-5 + 1.2e-7 * std::abs(ze))});
			max_abs = std::max({max_abs, std::abs(tr.pos[i].y - ye), std::abs(tr.pos[i].z - ze)});
		}
		Check("vacuum mode matches analytic parabola at every point (to float32 precision)", max_rel <= 1.0,
		      Fmt("max err / tol %.3g (max abs err %.2e m)", max_rel, max_abs));
		const double vy = v0 * std::sin(th);
		const double tg = (vy + std::sqrt(vy * vy + 2 * gg * 1.2)) / gg;
		Check("ground impact time/point exact", tr.end_reason == EndReason::Ground && std::abs(tr.tof_s - tg) < 1e-6 && std::abs(Last(tr).y) < 1e-6,
		      Fmt("t=%.6f vs %.6f", tr.tof_s, tg));
		bool spacing = tr.t[0] == 0.0 && std::abs(tr.pos[0].y - 1.2) < 1e-6;
		for (std::size_t i = 1; i < 50; ++i)
			if (std::abs(tr.t[i] - tr.t[i - 1] - 0.001) > 1e-9) spacing = false;
		Check("points every 1 ms; first point at origin", spacing);
	}
	{
		ShotParams p = base;
		p.direction = {0, 0.02, -1};
		p.max_distance = 1234.0;
		p.enable = Off();
		const ShotResult tr = SimulateShot(p);
		// GD tolerance 1.5e-4 m (float32 output); tighter here.
		Check("max_distance termination lands on range (float32)", tr.end_reason == EndReason::MaxDistance && std::abs(-Last(tr).z - 1234.0) < 1e-9,
		      Fmt("|Δ| = %.2e m", std::abs(-Last(tr).z - 1234.0)));
	}
	// atmosphere effects
	auto drop_at = [&](const std::function<void(ShotParams&)>& f) {
		ShotParams p = base;
		p.enable = Off();
		f(p);
		return DopeTable(p, 100, 0.0445, {1000})[0].drop_m;
	};
	const double d_std = drop_at([](ShotParams&) {});
	const double d_hot = drop_at([](ShotParams& p) { p.temp_c = 35.0; });
	const double d_high = drop_at([](ShotParams& p) { p.pressure_hpa = 850.0; });
	const double d_hum = drop_at([](ShotParams& p) { p.humidity = 100.0; });
	Check("hotter air → less drop", d_hot < d_std, Fmt("%.3f < %.3f m", d_hot, d_std));
	Check("lower pressure → less drop", d_high < d_std);
	Check("humid air → slightly less drop (<2%)", d_hum < d_std && d_std - d_hum < 0.02 * d_std);
	auto dope_w = [&](const Vec3& w) {
		ShotParams p = base;
		p.enable = Off();
		p.wind = w;
		return DopeTable(p, 100, 0.0445, {1000})[0];
	};
	const DopeRow calm = dope_w({0, 0, 0});
	const DopeRow right = dope_w({4.47, 0, 0});
	Check("crosswind toward +X drifts bullet +X", right.wind_m > 0.5, Fmt("%.3f m", right.wind_m));
	const DopeRow head = dope_w({0, 0, 4.47});
	const DopeRow tail = dope_w({0, 0, -4.47});
	Check("headwind → more drop, tailwind → less", head.drop_m > calm.drop_m && tail.drop_m < calm.drop_m);
	Check("head/tail effect < 3% of drop", std::abs(head.drop_m - calm.drop_m) < 0.03 * calm.drop_m);
	{
		ShotParams pz = base;
		pz.enable = Off();
		ShotParams pv = pz;
		pv.wind_at = [](const Vec3&, double) { return Vec3{4.47, 0, 0}; };
		ShotParams pc = pz;
		pc.wind = {4.47, 0, 0};
		const ShotResult varying = SimulateShot(pv);
		const ShotResult constant = SimulateShot(pc);
		Check("wind_at(const) ≡ constant wind", std::abs(SampleAtRange(varying, 1000)->pos.x - SampleAtRange(constant, 1000)->pos.x) < 1e-9);
	}
	// Coriolis
	ShotParams pc = base;
	pc.enable.spin_drift = pc.enable.aero_jump = false;
	pc.latitude_deg = 45.0;
	pc.direction = {0, 0.009, -1};
	pc.max_distance = 1000.0;
	std::map<int, Vec3> res;
	for (int b : {0, 90, 180, 270})
	{
		ShotParams q = pc;
		q.bearing_deg = b;
		res[b] = SimulateShot(q).components.coriolis_m;
	}
	Check("NH 45°N deflects right for N/E/S/W", res[0].x > 0 && res[90].x > 0 && res[180].x > 0 && res[270].x > 0,
	      Fmt("%.2f/%.2f/%.2f/%.2f cm", res[0].x * 100, res[90].x * 100, res[180].x * 100, res[270].x * 100));
	{
		ShotParams q = pc;
		q.latitude_deg = -45.0;
		q.bearing_deg = 0;
		Check("SH 45°S deflects left", SimulateShot(q).components.coriolis_m.x < 0);
	}
	Check("Eötvös: east high, west low", res[90].y > 0 && res[270].y < 0);
	Check("firing north: negligible vertical", std::abs(res[0].y) < 0.1 * std::abs(res[90].y));
	{
		ShotParams q = pc;
		q.latitude_deg.reset();
		const ShotResult tr = SimulateShot(q);
		double I = 0.0;
		for (std::size_t i = 1; i < tr.size(); ++i)
			I += 0.5 * (-tr.pos[i - 1].z - tr.pos[i].z) * (tr.t[i] - tr.t[i - 1]);
		const double X = -Last(tr).z, TT = tr.tof_s;
		const double hz = 2 * EARTH_OMEGA * std::sin(kPi / 4) * (X * TT - I);
		const double vt = 2 * EARTH_OMEGA * std::cos(kPi / 4) * (X * TT - I);
		Check("Coriolis horizontal = 2Ω sinφ (X·T − ∫x dt) (±2%)", std::abs(res[0].x - hz) / hz < 0.02, Fmt("%.3f vs %.3f cm", res[0].x * 100, hz * 100));
		Check("Eötvös vertical (east) = 2Ω cosφ (X·T − ∫x dt) (±2%)", std::abs(res[90].y - vt) / vt < 0.02, Fmt("%.3f vs %.3f cm", res[90].y * 100, vt * 100));
	}
	Check("1000 m @45°N: horizontal Coriolis 3–15 cm", res[0].x > 0.03 && res[0].x < 0.15);
	for (int b : {0, 90})
	{
		ShotParams q2 = pc;
		q2.bearing_deg = b;
		ShotParams q1 = q2;
		q1.enable = Off();
		const ShotResult o1 = SimulateShot(q1), o2 = SimulateShot(q2);
		const Vec3 dd = Last(o2) - Last(o1);
		const Vec3 c = o2.components.coriolis_m;
		Check(Fmt("components.coriolis_m = full rerun difference, bearing %d° (<0.2 mm)", b), std::abs(dd.x - c.x) < 2e-4 && std::abs(dd.y - c.y) < 2e-4,
		      Fmt("(%.3f, %.3f) vs (%.3f, %.3f) mm", dd.x * 1000, dd.y * 1000, c.x * 1000, c.y * 1000));
	}
	// spin drift
	ShotParams ps = base;
	ps.enable.coriolis = ps.enable.aero_jump = false;
	ps.direction = {0, 0.009, -1};
	ps.max_distance = 1000.0;
	{
		const ShotResult rh = SimulateShot(ps);
		ShotParams q = ps;
		q.twist_dir = -1;
		const ShotResult lh = SimulateShot(q);
		const double lit = 1.25 * (rh.sg + 1.2) * std::pow(rh.tof_s, 1.83) * 0.0254;
		Check("spin drift right for RH, left for LH", Last(rh).x > 0 && Last(lh).x < 0);
		Check("spin drift = Litz 1.25(Sg+1.2)TOF^1.83 in", std::abs(Last(rh).x - lit) < 1e-3 && std::abs(LitzSpinDriftM(rh.sg, rh.tof_s) - lit) < 1e-12,
		      Fmt("%.2f vs %.2f cm", Last(rh).x * 100, lit * 100));
		Check("components.spin_drift_m matches", std::abs(rh.components.spin_drift_m.x - lit) < 1e-3);
	}
	{
		ShotParams p9 = GunParams("p17");
		p9.origin = ps.origin;
		p9.wind = ps.wind;
		p9.enable = ps.enable;
		p9.max_time = ps.max_time;
		p9.ground_y = ps.ground_y;
		p9.direction = {0, 0.01, -1};
		p9.max_distance = 100.0;
		const ShotResult pis = SimulateShot(p9);
		const double capped = LitzSpinDriftM(SG_EMPIRICAL_MAX, pis.tof_s);
		Check("pistol (Sg ≫ 3): spin drift uses Sg capped at 3", pis.sg > 3 && std::abs(pis.components.spin_drift_m.x - capped) < 1e-4, Fmt("Sg %.1f", pis.sg));
	}
	// aero jump
	{
		ShotParams pj = base;
		pj.enable.coriolis = pj.enable.spin_drift = false;
		pj.max_distance = 300.0;
		ShotParams ql = pj, qr = pj, qn = pj;
		ql.wind = {4.47, 0, 0};
		qr.wind = {-4.47, 0, 0};
		qn.wind = {4.47, 0, 0};
		qn.enable = Off();
		const ShotResult from_left = SimulateShot(ql), from_right = SimulateShot(qr), no_jump = SimulateShot(qn);
		const double Y = LitzJumpMoaPerMph(from_left.sg, pj.length_m / pj.diameter_m) * (4.47 / MPH) * kPi / 10800;
		const double jl = from_left.components.aero_jump_rad.vertical;
		Check("aero jump RH: wind from left → low, from right → high", jl < 0 && from_right.components.aero_jump_rad.vertical > 0);
		Check("aero jump angle = Litz formula", std::abs(std::abs(jl) - Y) < 1e-6 * Y + 1e-9, Fmt("%.4f mrad", jl * 1000));
		const double dy = Last(from_left).y - Last(no_jump).y;
		Check("aero jump shifts impact ≈ angle × range (±15%)", std::abs(dy + Y * 300) / (Y * 300) < 0.15, Fmt("%.2f vs %.2f cm", dy * 100, -Y * 300 * 100));
	}
	// zero solve for every gun
	for (const Gun& g : kGuns)
	{
		ShotParams p = GunParams(g.id);
		p.latitude_deg = 45.0;
		p.bearing_deg = 0.0;
		const double tz = SolveZeroAngle(p, g.zero_range_m, g.sight_height_m);
		ShotParams q = p;
		q.origin = {};
		q.direction = {0, std::sin(tz), -std::cos(tz)};
		q.ground_y = -1e9;
		q.max_distance = g.zero_range_m + 10;
		q.enable.coriolis = q.enable.spin_drift = q.enable.aero_jump = q.enable.wind = false;
		const auto sz = SampleAtRange(SimulateShot(q), g.zero_range_m);
		Check(Fmt("zero solve %s crosses LOS at %d m within 1 mm", g.id, int(g.zero_range_m)), sz && std::abs(sz->pos.y - g.sight_height_m) < 1e-3,
		      Fmt("θ = %.4f mrad", tz * 1000));
	}
	// dope monotonic
	for (const Gun& g : kGuns)
	{
		ShotParams p = GunParams(g.id);
		p.latitude_deg = 45.0;
		p.bearing_deg = 0.0;
		p.wind = {10 * MPH, 0, 0};
		const std::vector<DopeRow> rows = DopeTable(p, g.zero_range_m, g.sight_height_m, {100, 300, 600, 1000, 1500});
		std::vector<DopeRow> fin;
		for (const DopeRow& r : rows)
			if (std::isfinite(r.drop_m)) fin.push_back(r);
		bool okm = fin.size() >= 4;
		for (std::size_t i = 2; i < fin.size(); ++i)
			if (!(fin[i].drop_m > fin[i - 1].drop_m && fin[i].tof_s > fin[i - 1].tof_s)) okm = false;
		Check(Fmt("dope %s: drop and TOF increase with range beyond zero", g.id), okm);
	}
}

// GD: _async_check (simulate_shot_async). There is no engine thread pool here; instead show that SimulateShot is
// reentrant: several std::threads run shots concurrently (one with a wind_at callback) and every result is
// bit-identical to the same shot run on the main thread.
bool SameResult(const ShotResult& a, const ShotResult& b)
{
	return a.t == b.t && a.pos == b.pos && a.vel == b.vel && a.mach == b.mach && a.energy == b.energy && a.tof_s == b.tof_s
	    && a.end_reason == b.end_reason && a.components.coriolis_m == b.components.coriolis_m
	    && a.components.spin_drift_m == b.components.spin_drift_m;
}

void ThreadCheck()
{
	std::vector<ShotParams> shots;
	for (const Gun& g : kGuns)
	{
		ShotParams p = GunParams(g.id);
		p.origin = {0, 1.2, 0};
		p.direction = {0, 0.03, -1};
		p.latitude_deg = 45.0;
		p.wind = {3, 0, 1};
		p.max_distance = 2000.0;
		p.ground_y = -1e9;
		shots.push_back(p);
		p.wind_at = WindGust;
		shots.push_back(p);
	}
	std::vector<ShotResult> sync;
	for (const ShotParams& p : shots)
		sync.push_back(SimulateShot(p));
	constexpr int kThreads = 8, kRounds = 5;
	std::vector<int> mismatches(kThreads, 0);
	std::vector<std::thread> pool;
	for (int i = 0; i < kThreads; ++i)
		pool.emplace_back([&, i] {
			for (int r = 0; r < kRounds; ++r)
				for (std::size_t k = 0; k < shots.size(); ++k)
				{
					const std::size_t idx = (k + i) % shots.size();
					if (!SameResult(SimulateShot(shots[idx]), sync[idx]))
						++mismatches[i];
				}
		});
	for (std::thread& t : pool)
		t.join();
	int bad = 0;
	for (int m : mismatches)
		bad += m;
	Check(Fmt("SimulateShot on %d concurrent threads: identical results (%d shots)", kThreads, int(kThreads * kRounds * shots.size())),
	      bad == 0, Fmt("%d mismatches", bad));
}

// ------------------------------------------------------------------------------------------------ timings
struct Bench
{
	double mean_ms, min_ms;
};

template <class F>
Bench Time(F&& f, int reps)
{
	using Clock = std::chrono::steady_clock;
	for (int i = 0; i < 3; ++i)
		f();
	double total = 0.0, best = 1e300;
	for (int i = 0; i < reps; ++i)
	{
		const auto t0 = Clock::now();
		f();
		const double dt = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
		total += dt;
		best = std::min(best, dt);
	}
	return {total / reps, best};
}

void Timings(const Value& ref)
{
	const int reps = g_args.count("reps") ? std::stoi(g_args["reps"]) : 200;
	std::printf("\n=== Timings (this machine, MSVC /O2, %d reps after warm-up; mean / min) ===\n", reps);
	std::printf("%-6s %-28s %8s %7s %-12s %10s %10s\n", "gun", "shot", "TOF s", "pts", "end", "mean ms", "min ms");
	struct Spec { const char* id; double elev, max_d; };
	for (const Spec& sp : {Spec{"p17", 0.10, 2600.0}, Spec{"ar15", 0.03, 2000.0}, Spec{"m700", 0.03, 2000.0}, Spec{"m82", 0.03, 2000.0}})
	{
		ShotParams p = GunParams(sp.id);
		p.origin = {0, 1.2, 0};
		p.direction = {0, sp.elev, -1};
		p.latitude_deg = 45.0;
		p.bearing_deg = 30.0;
		p.wind = {3, 0, 1};
		p.max_distance = sp.max_d;
		p.max_time = 8.0;
		p.ground_y = -1e9;
		ShotResult tr;
		const Bench b = Time([&] { tr = SimulateShot(p); }, reps);
		const std::string desc = tr.end_reason == EndReason::MaxDistance ? Fmt("%d m, all effects", int(sp.max_d))
		                                                                  : Fmt("%.0f m in 8 s (max_time)", -Last(tr).z);
		std::string lim;
		if (std::string(sp.id) == "m700")
		{
			// GD requires < 8 ms; the C++ port's target is well under 1 ms.
			lim = Fmt("  (< 1 ms required: %s)", b.mean_ms < 1.0 ? "ok" : "SLOW");
			Check("2000 m .308 simulate_shot < 1 ms", b.mean_ms < 1.0, Fmt("%.3f ms mean", b.mean_ms));
		}
		std::printf("%-6s %-28s %8.3f %7d %-12s %10.3f %10.3f%s\n", sp.id, desc.c_str(), tr.tof_s, int(tr.size()), ToString(tr.end_reason),
		            b.mean_ms, b.min_ms, lim.c_str());
	}
	{
		ShotParams pw = GunParams("m700");
		pw.origin = {0, 1.2, 0};
		pw.direction = {0, 0.03, -1};
		pw.latitude_deg = 45.0;
		pw.bearing_deg = 30.0;
		pw.wind_at = WindGust;
		pw.max_distance = 2000.0;
		pw.ground_y = -1e9;
		ShotResult tr;
		const Bench b = Time([&] { tr = SimulateShot(pw); }, reps);
		std::printf("%-6s %-28s %8.3f %7d %-12s %10.3f %10.3f\n", "m700", "2000 m, wind_at callback", tr.tof_s, int(tr.size()),
		            ToString(tr.end_reason), b.mean_ms, b.min_ms);
	}
	ShotParams pz = GunParams("m700");
	pz.latitude_deg = 45.0;
	volatile double sink = 0.0;
	Bench b = Time([&] { sink = SolveZeroAngle(pz, 100, 0.0445); }, reps);
	std::printf("m700   solve_zero_angle(100 m)                                  %10.3f %10.3f\n", b.mean_ms, b.min_ms);
	b = Time([&] { sink = SolveZeroAngle(pz, 1000, 0.0445); }, reps);
	std::printf("m700   solve_zero_angle(1000 m)                                 %10.3f %10.3f\n", b.mean_ms, b.min_ms);
	b = Time([&] { sink = DopeTable(pz, 100, 0.0445, {100, 300, 600, 1000, 1500, 2000})[0].drop_m; }, reps);
	std::printf("m700   dope_table(6 ranges to 2000 m)                           %10.3f %10.3f\n", b.mean_ms, b.min_ms);
	(void)sink;
	std::printf("(JS reference, Node %s: 2000 m .308 simulateShot %.2f ms)\n", ref["node"].Str().c_str(), ref["js_timing_ms_308_2000m"].Num());
}

} // namespace

int main(int argc, char** argv)
{
	std::string path = "ballistics_ref.json";
	for (int i = 1; i < argc; ++i)
	{
		const std::string a = argv[i];
		const auto eq = a.find('=');
		if (eq != std::string::npos && a.find_first_of("/\\") == std::string::npos)
			g_args[a.substr(0, eq)] = a.substr(eq + 1);
		else
			path = a;
	}
	try
	{
		std::ifstream f(path, std::ios::binary);
		if (!f)
		{
			std::fprintf(stderr, "cannot read %s\n", path.c_str());
			return 1;
		}
		std::stringstream ss;
		ss << f.rdbuf();
		const Value ref = MiniJson::Parse(ss.str());
		std::printf("\n### Ballistics C++ port — parity vs JS (%s, node %s, generated %s)\n", ref["source"].Str().c_str(),
		            ref["node"].Str().c_str(), ref["generated"].Str().c_str());
		WarmUp();
		ScalarParity(ref);
		GunDataParity(ref);
		ShotParity(ref);
		ZeroParity(ref);
		DopeParity(ref);
		PhysicsChecks();
		ThreadCheck();
		if (!(g_args.count("quick") && g_args["quick"] == "1"))
			Timings(ref);
	}
	catch (const std::exception& e)
	{
		std::printf("FAIL  exception: %s\n", e.what());
		++g_fail;
	}
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail > 0 ? 1 : 0;
}

#endif // !WITH_ENGINE
