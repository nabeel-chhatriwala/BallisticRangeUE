// Ballistics.cpp — see Ballistics.h. Line-for-line port of scripts/ballistics/ballistics.gd; comments of the form
// "GD: name" point at the corresponding GDScript function.

#include "Ballistics.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <limits>
#include <numeric>

namespace BR
{
namespace
{

constexpr double R_GAS = 8.314472;
constexpr double MA = 28.96546e-3; // molar mass of dry air
constexpr double MV = 18.01528e-3; // molar mass of water
constexpr double GRID_STEP = 0.001;
constexpr int GRID_N = 5001;       // nodes 0 .. 5000 (Mach 0 .. 5) plus one guard entry at GRID_N
constexpr double GRID_LAST = 5000.0;
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
// Defensive upper bound on max_time (s). The GDScript has none and would loop forever on NaN/inf.
constexpr double MAX_TIME_LIMIT = 3600.0;

// Standard drag functions (Cd vs Mach), BRL/McCoy tables as shipped by JBM / py-ballisticcalc. Pairs (Mach, Cd).
constexpr double G1_TABLE[] = {
	0.00, 0.2629, 0.05, 0.2558, 0.10, 0.2487, 0.15, 0.2413, 0.20, 0.2344, 0.25, 0.2278,
	0.30, 0.2214, 0.35, 0.2155, 0.40, 0.2104, 0.45, 0.2061, 0.50, 0.2032, 0.55, 0.2020,
	0.60, 0.2034, 0.70, 0.2165, 0.725, 0.2230, 0.75, 0.2313, 0.775, 0.2417, 0.80, 0.2546,
	0.825, 0.2706, 0.85, 0.2901, 0.875, 0.3136, 0.90, 0.3415, 0.925, 0.3734, 0.95, 0.4084,
	0.975, 0.4448, 1.0, 0.4805, 1.025, 0.5136, 1.05, 0.5427, 1.075, 0.5677, 1.10, 0.5883,
	1.125, 0.6053, 1.15, 0.6191, 1.20, 0.6393, 1.25, 0.6518, 1.30, 0.6589, 1.35, 0.6621,
	1.40, 0.6625, 1.45, 0.6607, 1.50, 0.6573, 1.55, 0.6528, 1.60, 0.6474, 1.65, 0.6413,
	1.70, 0.6347, 1.75, 0.6280, 1.80, 0.6210, 1.85, 0.6141, 1.90, 0.6072, 1.95, 0.6003,
	2.00, 0.5934, 2.05, 0.5867, 2.10, 0.5804, 2.15, 0.5743, 2.20, 0.5685, 2.25, 0.5630,
	2.30, 0.5577, 2.35, 0.5527, 2.40, 0.5481, 2.45, 0.5438, 2.50, 0.5397, 2.60, 0.5325,
	2.70, 0.5264, 2.80, 0.5211, 2.90, 0.5168, 3.00, 0.5133, 3.10, 0.5105, 3.20, 0.5084,
	3.30, 0.5067, 3.40, 0.5054, 3.50, 0.5040, 3.60, 0.5030, 3.70, 0.5022, 3.80, 0.5016,
	3.90, 0.5010, 4.00, 0.5006, 4.20, 0.4998, 4.40, 0.4995, 4.60, 0.4992, 4.80, 0.4990,
	5.00, 0.4988,
};
constexpr double G7_TABLE[] = {
	0.00, 0.1198, 0.05, 0.1197, 0.10, 0.1196, 0.15, 0.1194, 0.20, 0.1193, 0.25, 0.1194,
	0.30, 0.1194, 0.35, 0.1194, 0.40, 0.1193, 0.45, 0.1193, 0.50, 0.1194, 0.55, 0.1193,
	0.60, 0.1194, 0.65, 0.1197, 0.70, 0.1202, 0.725, 0.1207, 0.75, 0.1215, 0.775, 0.1226,
	0.80, 0.1242, 0.825, 0.1266, 0.85, 0.1306, 0.875, 0.1368, 0.90, 0.1464, 0.925, 0.1660,
	0.95, 0.2054, 0.975, 0.2993, 1.0, 0.3803, 1.025, 0.4015, 1.05, 0.4043, 1.075, 0.4034,
	1.10, 0.4014, 1.125, 0.3987, 1.15, 0.3955, 1.20, 0.3884, 1.25, 0.3810, 1.30, 0.3732,
	1.35, 0.3657, 1.40, 0.3580, 1.50, 0.3440, 1.55, 0.3376, 1.60, 0.3315, 1.65, 0.3260,
	1.70, 0.3209, 1.75, 0.3160, 1.80, 0.3117, 1.85, 0.3078, 1.90, 0.3042, 1.95, 0.3010,
	2.00, 0.2980, 2.05, 0.2951, 2.10, 0.2922, 2.15, 0.2892, 2.20, 0.2864, 2.25, 0.2835,
	2.30, 0.2807, 2.35, 0.2779, 2.40, 0.2752, 2.45, 0.2725, 2.50, 0.2697, 2.55, 0.2670,
	2.60, 0.2643, 2.65, 0.2615, 2.70, 0.2588, 2.75, 0.2561, 2.80, 0.2533, 2.85, 0.2506,
	2.90, 0.2479, 2.95, 0.2451, 3.00, 0.2424, 3.10, 0.2368, 3.20, 0.2313, 3.30, 0.2258,
	3.40, 0.2205, 3.50, 0.2154, 3.60, 0.2106, 3.70, 0.2060, 3.80, 0.2017, 3.90, 0.1975,
	4.00, 0.1935, 4.20, 0.1861, 4.40, 0.1793, 4.60, 0.1730, 4.80, 0.1672, 5.00, 0.1618,
};

using DragGrid = std::array<double, GRID_N + 1>;

// GD: _build_grid. Monotone cubic (Fritsch–Carlson PCHIP) through the table, baked into a uniform 0.001-Mach grid.
template <std::size_t N>
DragGrid BuildGrid(const double (&flat)[N])
{
	static_assert(N % 2 == 0 && N >= 6, "table must hold (Mach, Cd) pairs");
	constexpr int n = static_cast<int>(N / 2);
	std::array<double, n> x{}, y{}, m{};
	std::array<double, n - 1> h{}, d{};
	for (int i = 0; i < n; ++i)
	{
		x[i] = flat[2 * i];
		y[i] = flat[2 * i + 1];
	}
	for (int i = 0; i < n - 1; ++i)
	{
		h[i] = x[i + 1] - x[i];
		d[i] = (y[i + 1] - y[i]) / h[i];
	}
	m[0] = d[0];
	m[n - 1] = d[n - 2];
	for (int i = 1; i < n - 1; ++i)
	{
		if (d[i - 1] * d[i] <= 0.0)
		{
			m[i] = 0.0;
		}
		else
		{
			const double w1 = 2.0 * h[i] + h[i - 1];
			const double w2 = h[i] + 2.0 * h[i - 1];
			m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i]);
		}
	}
	DragGrid grid{};
	int k = 0;
	for (int j = 0; j < GRID_N; ++j)
	{
		const double M = j * GRID_STEP;
		while (k < n - 2 && M > x[k + 1])
			++k;
		const double t = (M - x[k]) / h[k];
		const double t2 = t * t;
		const double t3 = t2 * t;
		grid[j] = (2.0 * t3 - 3.0 * t2 + 1.0) * y[k] + (t3 - 2.0 * t2 + t) * h[k] * m[k]
		        + (-2.0 * t3 + 3.0 * t2) * y[k + 1] + (t3 - t2) * h[k] * m[k + 1];
	}
	grid[GRID_N] = grid[GRID_N - 1];
	return grid;
}

const DragGrid& GridFor(DragModel model)
{
	static const DragGrid g1 = BuildGrid(G1_TABLE);
	static const DragGrid g7 = BuildGrid(G7_TABLE);
	return model == DragModel::G7 ? g7 : g1;
}

// Linear interpolation in a baked grid (GD: drag_cd and the inlined block in _integrate).
inline double CdFromGrid(const double* grid, double mach)
{
	if (!(mach > 0.0))
		return grid[0];
	const double u = mach / GRID_STEP;
	if (u >= GRID_LAST)
		return grid[GRID_N - 1];
	const int i = static_cast<int>(u);
	return grid[i] + (grid[i + 1] - grid[i]) * (u - i);
}

// GD: _cipm. CIPM-2007 moist air (Picard et al. 2008). p in Pa, rh in %.
struct Cipm
{
	double rho, xv, pv, T;
};

Cipm CipmAir(double temp_c, double p, double rh)
{
	const double T = temp_c + 273.15;
	const double t = temp_c;
	const double psv = std::exp(1.2378847e-5 * T * T - 1.9121316e-2 * T + 33.93711047 - 6.3431645e3 / T);
	const double f = 1.00062 + 3.14e-8 * p + 5.6e-7 * t * t;
	const double xv = std::clamp(rh / 100.0, 0.0, 1.0) * f * psv / p;
	const double Z = 1.0 - (p / T) * (1.58123e-6 - 2.9331e-8 * t + 1.1043e-10 * t * t + (5.707e-6 - 2.051e-8 * t) * xv
	                                  + (1.9898e-4 - 2.376e-6 * t) * xv * xv)
	               + (p * p) / (T * T) * (1.83e-11 - 0.765e-8 * xv * xv);
	const double rho = (p * MA) / (Z * R_GAS * T) * (1.0 - xv * (1.0 - MV / MA));
	return {rho, xv, xv * p, T};
}

double RhoStd()
{
	static const double rho = CipmAir(STD_TEMP_C, STD_PRESSURE_HPA * 100.0, STD_HUMIDITY).rho;
	return rho;
}

// ─── Parameter resolution (GD: _prepare) ──────────────────────────────────────────────────────────────────────────
struct Prepared
{
	EffectFlags en;
	double temp_c = 0.0;
	double pressure_hpa = 0.0;
	Atmosphere air;
	double g = 0.0;
	const double* grid = nullptr;
	double sg = 0.0;
	double Ox = 0.0, Oy = 0.0, Oz = 0.0;
	bool has_cor = false;
	bool has_drag = false;
	double K = 0.0;
	double rho0 = 0.0, c0 = 0.0, kRho = 0.0, kC = 0.0;
	int twist_dir = 1;
	Vec3 wind;
	const WindFn* wind_at = nullptr; // non-null only if wind is enabled and the callable is set
	int nsub = 20;
	double mv = 0.0;
};

Prepared Prepare(const ShotParams& p, const EffectFlags& en)
{
	Prepared C;
	C.en = en;
	C.temp_c = p.temp_c;
	C.pressure_hpa = p.pressure_hpa;
	C.air = ComputeAtmosphere(p.temp_c, p.pressure_hpa, p.humidity);
	const bool has_lat = p.latitude_deg.has_value() && std::isfinite(*p.latitude_deg);
	const double lat = has_lat ? *p.latitude_deg : 0.0;
	C.g = p.gravity ? *p.gravity : (has_lat ? NormalGravity(lat) : 9.80665);
	const double bc = p.bc > 0.0 ? p.bc : 0.5;
	const double bc_si = bc * LBIN2_TO_KGM2;
	C.grid = GridFor(p.drag_model).data();
	// Coriolis Ω in world axes: Ω (cosφ·north + sinφ·up); north = (−sinB, 0, −cosB).
	if (en.coriolis && has_lat)
	{
		const double phi = lat * kPi / 180.0;
		const double B = p.bearing_deg * kPi / 180.0;
		const double c = EARTH_OMEGA * std::cos(phi);
		C.Ox = -c * std::sin(B);
		C.Oy = EARTH_OMEGA * std::sin(phi);
		C.Oz = -c * std::cos(B);
	}
	C.has_cor = C.Ox != 0.0 || C.Oy != 0.0 || C.Oz != 0.0;
	C.mv = p.muzzle_velocity_ms;
	C.sg = StabilityFactor(p.mass_kg, p.diameter_m, p.length_m, p.twist_m, C.mv, p.temp_c, p.pressure_hpa);
	const double T0 = p.temp_c + 273.15;
	if (en.wind)
	{
		C.wind = p.wind;
		if (p.wind_at)
			C.wind_at = &p.wind_at;
	}
	const double steps = std::round(p.step_s / SAMPLE_DT); // NaN → 1 (as Godot's roundi + clampi)
	C.nsub = steps >= 50.0 ? 50 : (steps >= 1.0 ? static_cast<int>(steps) : 1);
	C.has_drag = en.drag;
	C.K = en.drag ? (kPi / 8.0) / bc_si : 0.0;
	C.rho0 = C.air.rho;
	C.c0 = C.air.speed_of_sound;
	C.kRho = 4.255876 * LAPSE / T0;
	C.kC = 0.5 * LAPSE / T0;
	C.twist_dir = p.twist_dir == -1 ? -1 : 1;
	return C;
}

// ─── Integrator ───────────────────────────────────────────────────────────────────────────────────────────────────
// Node state for Hermite interpolation: position, velocity, acceleration, Mach and dMach/dt.
struct Node
{
	double x, y, z, vx, vy, vz, ax, ay, az, mach, mdot;
};

// Interpolated state with spin drift applied (GD: the 10-float event record).
struct Event
{
	double t, x, y, z, vx, vy, vz, mach, spin_dx, spin_dz;
};

// GD: _hroot. Newton on the position Hermite cubic of one component: s ∈ [0,1] with p(s) = target.
double HermiteRoot(double p0, double v0, double p1, double v1, double h, double target)
{
	const double den = p0 - p1;
	double s = den != 0.0 ? (p0 - target) / den : 1.0;
	s = std::clamp(s, 0.0, 1.0);
	const double D = p1 - p0;
	for (int i = 0; i < 6; ++i)
	{
		const double s2 = s * s;
		const double s3 = s2 * s;
		const double f = p0 + (s3 - 2.0 * s2 + s) * h * v0 + (3.0 * s2 - 2.0 * s3) * D + (s3 - s2) * h * v1 - target;
		const double fp = (3.0 * s2 - 4.0 * s + 1.0) * h * v0 + (6.0 * s - 6.0 * s2) * D + (3.0 * s2 - 2.0 * s) * h * v1;
		if (fp == 0.0)
			break;
		const double ds = f / fp;
		s = std::clamp(s - ds, 0.0, 1.0);
		if (std::abs(ds) < 1e-13)
			break;
	}
	return s;
}

// GD: _herm
inline double Hermite(double s, double h, double p0, double v0, double p1, double v1)
{
	const double s2 = s * s;
	const double s3 = s2 * s;
	return p0 + (s3 - 2.0 * s2 + s) * h * v0 + (3.0 * s2 - 2.0 * s3) * (p1 - p0) + (s3 - s2) * h * v1;
}

// GD: _state_at. State at fraction s of the step [t, t+h], with spin drift applied.
Event StateAt(double s, double h, double t, const Node& n0, const Node& n1, double sd_coef)
{
	Event r{};
	const double tt = t + s * h;
	r.t = tt;
	r.x = Hermite(s, h, n0.x, n0.vx, n1.x, n1.vx);
	r.y = Hermite(s, h, n0.y, n0.vy, n1.y, n1.vy);
	r.z = Hermite(s, h, n0.z, n0.vz, n1.z, n1.vz);
	r.vx = Hermite(s, h, n0.vx, n0.ax, n1.vx, n1.ax);
	r.vy = Hermite(s, h, n0.vy, n0.ay, n1.vy, n1.ay);
	r.vz = Hermite(s, h, n0.vz, n0.az, n1.vz, n1.az);
	r.mach = Hermite(s, h, n0.mach, n0.mdot, n1.mach, n1.mdot);
	if (sd_coef != 0.0 && tt > 0.0)
	{
		const double hn = std::sqrt(r.vx * r.vx + r.vz * r.vz);
		if (hn > 0.0)
		{
			const double qx = -r.vz / hn;
			const double qz = r.vx / hn;
			const double sd = sd_coef * std::pow(tt, 1.83);
			const double sdot = 1.83 * sd / tt;
			r.x += sd * qx;
			r.z += sd * qz;
			r.vx += sdot * qx;
			r.vz += sdot * qz;
			r.spin_dx = sd * qx;
			r.spin_dz = sd * qz;
		}
	}
	return r;
}

struct IntegrateOut
{
	EndReason reason = EndReason::MaxTime;
	Event end{};
	Vec3 coriolis;
};

// Inputs of one integration that are not part of Prepared.
struct IntegrateArgs
{
	Vec3 origin;
	Vec3 dir;                       // launch direction (unit)
	double v0 = 0.0;
	double max_time = 0.0;
	double max_d = 0.0;
	double ground_y = 0.0;
	ShotResult* record = nullptr;   // non-null → fill t/pos/vel/mach at 1 ms
	bool track = false;             // Coriolis diagnostic
	const double* ranges = nullptr; // ascending downrange distances → events
	std::size_t n_ranges = 0;
	std::vector<Event>* events = nullptr;
	double sd_coef = 0.0;           // signed Litz coefficient (m/s^1.83); 0 disables spin drift
};

// GD: _integrate. RK4 with the node acceleration reused as stage 1 of the next step (4 evaluations per step).
IntegrateOut Integrate(const Prepared& C, const IntegrateArgs& A)
{
	const bool has_drag = C.has_drag;
	const double K = C.K;
	const double* grid = C.grid;
	const double g = C.g;
	const bool has_cor = C.has_cor;
	const double Ox = C.Ox, Oy = C.Oy, Oz = C.Oz;
	const double rho0 = C.rho0, c0 = C.c0, kRho = C.kRho, kC = C.kC;
	const WindFn* wind_at = C.wind_at;
	double wx = C.wind.x, wy = C.wind.y, wz = C.wind.z;
	const int nsub = C.nsub;
	const double h = nsub * SAMPLE_DT;
	const double h2 = 0.5 * h;
	const double h6 = h / 6.0;
	const double inv_n = 1.0 / nsub;
	const double inv_n2 = inv_n * inv_n;
	const double inv_n3 = inv_n2 * inv_n;
	const double sd_coef = A.sd_coef;
	const bool sd_on = sd_coef != 0.0;
	ShotResult* const rec = A.record;
	const bool track = A.track && has_cor;
	const double oy = A.origin.y;
	const double z0 = A.origin.z;
	const double gY = A.ground_y;
	const double maxD = A.max_d;
	const double max_time = std::isnan(A.max_time) ? 0.0 : std::min(A.max_time, MAX_TIME_LIMIT);
	const std::size_t n_ranges = A.n_ranges;
	std::size_t ri = 0;

	double x = A.origin.x, y = A.origin.y, z = A.origin.z;
	double vx = A.dir.x * A.v0, vy = A.dir.y * A.v0, vz = A.dir.z * A.v0;
	double t = 0.0;

	// Acceleration at (p, u, tt): drag on the air-relative velocity, gravity, Coriolis. Also returns Mach, the drag
	// factor kk (a = −kk·v_rel − g + …) and dMach/dt support values (GD: block "acc(px..uz, tt)").
	double ax = 0.0, ay = 0.0, az = 0.0, mach = 0.0, kk = 0.0;
	double rx = 0.0, ry = 0.0, rz = 0.0, vr = 0.0, dh = 0.0;
	auto acc = [&](double px, double py, double pz, double ux, double uy, double uz, double tt) {
		if (wind_at)
		{
			const Vec3 w = (*wind_at)(Vec3{px, py, pz}, tt);
			wx = w.x;
			wy = w.y;
			wz = w.z;
		}
		rx = ux - wx;
		ry = uy - wy;
		rz = uz - wz;
		vr = std::sqrt(rx * rx + ry * ry + rz * rz);
		dh = py - oy;
		mach = vr / (c0 * (1.0 - kC * dh));
		if (has_drag)
			kk = K * rho0 * (1.0 - kRho * dh) * CdFromGrid(grid, mach) * vr;
		ax = -kk * rx;
		ay = -kk * ry - g;
		az = -kk * rz;
		if (has_cor)
		{
			ax -= 2.0 * (Oy * uz - Oz * uy);
			ay -= 2.0 * (Oz * ux - Ox * uz);
			az -= 2.0 * (Ox * uy - Oy * ux);
		}
	};
	// dMach/dt at a node (air-relative speed change + lapse of c; wind time-variation neglected).
	auto mach_rate = [&](double uy) {
		return vr > 0.0 ? mach * ((rx * ax + ry * ay + rz * az) / (vr * vr) + kC * uy / (1.0 - kC * dh)) : 0.0;
	};

	// node 0
	acc(x, y, z, vx, vy, vz, 0.0);
	double a0x = ax, a0y = ay, a0z = az, m0 = mach, k0 = kk;
	double md0 = mach_rate(vy);
	double md1 = 0.0;

	// Coriolis perturbation diagnostic (linearised, Heun): δv' = −k δv − 2Ω×v
	double qx = 0.0, qy = 0.0, qz = 0.0, qvx = 0.0, qvy = 0.0, qvz = 0.0;

	std::int64_t kidx = 0;
	// spin-drift offsets at the step-start (0) and step-end (1) nodes: pos, vel, acc; horizontal x/z only
	double sp0x = 0.0, sp0z = 0.0, sv0x = 0.0, sv0z = 0.0, sa0x = 0.0, sa0z = 0.0;
	double sp1x = 0.0, sp1z = 0.0, sv1x = 0.0, sv1z = 0.0, sa1x = 0.0, sa1z = 0.0;
	if (rec)
	{
		const double cap = std::ceil(max_time / SAMPLE_DT) + nsub + 4;
		const std::size_t n = static_cast<std::size_t>(std::min(cap, 1.0e6));
		rec->t.reserve(n);
		rec->pos.reserve(n);
		rec->vel.reserve(n);
		rec->mach.reserve(n);
		rec->t.push_back(0.0);
		rec->pos.push_back({x, y, z});
		rec->vel.push_back({vx, vy, vz});
		rec->mach.push_back(m0);
	}

	IntegrateOut out;
	for (std::int64_t step = 1;; ++step)
	{
		// --- RK4 (stage 1 = node values) ---
		acc(x + h2 * vx, y + h2 * vy, z + h2 * vz, vx + h2 * a0x, vy + h2 * a0y, vz + h2 * a0z, t + h2);
		const double k2x = vx + h2 * a0x, k2y = vy + h2 * a0y, k2z = vz + h2 * a0z;
		const double l2x = ax, l2y = ay, l2z = az;
		acc(x + h2 * k2x, y + h2 * k2y, z + h2 * k2z, vx + h2 * l2x, vy + h2 * l2y, vz + h2 * l2z, t + h2);
		const double k3x = vx + h2 * l2x, k3y = vy + h2 * l2y, k3z = vz + h2 * l2z;
		const double l3x = ax, l3y = ay, l3z = az;
		const double k4x = vx + h * l3x, k4y = vy + h * l3y, k4z = vz + h * l3z;
		acc(x + h * k3x, y + h * k3y, z + h * k3z, k4x, k4y, k4z, t + h);
		const double nx = x + h6 * (vx + 2.0 * k2x + 2.0 * k3x + k4x);
		const double ny = y + h6 * (vy + 2.0 * k2y + 2.0 * k3y + k4y);
		const double nz = z + h6 * (vz + 2.0 * k2z + 2.0 * k3z + k4z);
		const double nvx = vx + h6 * (a0x + 2.0 * l2x + 2.0 * l3x + ax);
		const double nvy = vy + h6 * (a0y + 2.0 * l2y + 2.0 * l3y + ay);
		const double nvz = vz + h6 * (a0z + 2.0 * l2z + 2.0 * l3z + az);
		// --- new node: acceleration / Mach / drag factor (also stage 1 of the next step) ---
		acc(nx, ny, nz, nvx, nvy, nvz, t + h);
		md1 = mach_rate(nvy);
		const double t1 = step * h;
		const double pqx = qx, pqy = qy, pqz = qz;
		if (track)
		{
			const double c1x = -k0 * qvx - 2.0 * (Oy * vz - Oz * vy);
			const double c1y = -k0 * qvy - 2.0 * (Oz * vx - Ox * vz);
			const double c1z = -k0 * qvz - 2.0 * (Ox * vy - Oy * vx);
			const double ex = qvx + h * c1x, ey = qvy + h * c1y, ez = qvz + h * c1z;
			const double c2x = -kk * ex - 2.0 * (Oy * nvz - Oz * nvy);
			const double c2y = -kk * ey - 2.0 * (Oz * nvx - Ox * nvz);
			const double c2z = -kk * ez - 2.0 * (Ox * nvy - Oy * nvx);
			const double nqvx = qvx + h2 * (c1x + c2x);
			const double nqvy = qvy + h2 * (c1y + c2y);
			const double nqvz = qvz + h2 * (c1z + c2z);
			qx += h2 * (qvx + nqvx);
			qy += h2 * (qvy + nqvy);
			qz += h2 * (qvz + nqvz);
			qvx = nqvx;
			qvy = nqvy;
			qvz = nqvz;
		}

		// --- termination inside this step? (fraction s_end of the step) ---
		double s_end = 2.0;
		bool ends = false;
		EndReason reason = EndReason::MaxTime;
		if (ny < gY)
		{
			s_end = HermiteRoot(y, vy, ny, nvy, h, gY);
			reason = EndReason::Ground;
			ends = true;
		}
		if (z0 - nz >= maxD)
		{
			const double sd = HermiteRoot(z, vz, nz, nvz, h, z0 - maxD);
			if (!ends || sd < s_end)
			{
				s_end = sd;
				reason = EndReason::MaxDistance;
				ends = true;
			}
		}
		if (t1 >= max_time - 1e-9)
		{
			const double st = std::clamp((max_time - t) / h, 0.0, 1.0);
			if (!ends || st < s_end)
			{
				s_end = st;
				reason = EndReason::MaxTime;
				ends = true;
			}
		}

		// --- spin-drift offset of the output at the new node (Litz; horizontal, ⟂ heading) ---
		if (sd_on && (rec || n_ranges > 0))
		{
			const double hn = std::sqrt(nvx * nvx + nvz * nvz);
			if (hn > 0.0)
			{
				const double sqx = -nvz / hn;
				const double sqz = nvx / hn;
				const double sds = sd_coef * std::pow(t1, 1.83);
				const double sdv = 1.83 * sds / t1;
				const double sda = 0.83 * sdv / t1;
				sp1x = sds * sqx;
				sp1z = sds * sqz;
				sv1x = sdv * sqx;
				sv1z = sdv * sqz;
				sa1x = sda * sqx;
				sa1z = sda * sqz;
			}
		}

		const Node nd0{x, y, z, vx, vy, vz, a0x, a0y, a0z, m0, md0};
		const Node nd1{nx, ny, nz, nvx, nvy, nvz, ax, ay, az, mach, md1};

		// --- dope ranges reached in this step (range of the spin-shifted output, as JS samples it) ---
		while (ri < n_ranges && z0 - (nz + sp1z) >= A.ranges[ri])
		{
			const double sr = HermiteRoot(z + sp0z, vz + sv0z, nz + sp1z, nvz + sv1z, h, z0 - A.ranges[ri]);
			if (ends && sr > s_end)
				break;
			A.events->push_back(StateAt(sr, h, t, nd0, nd1, sd_coef));
			++ri;
		}

		if (rec)
		{
			int jmax = nsub;
			if (ends)
				jmax = std::clamp(static_cast<int>(std::floor(s_end * nsub - 1e-7)), 0, nsub);
			if (jmax > 0)
			{
				// Hermite cubic of the (spin-drift-shifted) output, relative to the step start, as forward
				// differences in the sample index j.
				const Vec3 P0{x + sp0x, y, z + sp0z};
				const Vec3 Dp{(nx + sp1x) - (x + sp0x), ny - y, (nz + sp1z) - (z + sp0z)};
				const Vec3 V0{vx + sv0x, vy, vz + sv0z};
				const Vec3 DV{(nvx + sv1x) - (vx + sv0x), nvy - vy, (nvz + sv1z) - (vz + sv0z)};
				const Vec3 hV0 = V0 * h;
				const Vec3 hV1 = Vec3{nvx + sv1x, nvy, nvz + sv1z} * h;
				const Vec3 hA0 = Vec3{a0x + sa0x, a0y, a0z + sa0z} * h;
				const Vec3 hA1 = Vec3{ax + sa1x, ay, az + sa1z} * h;
				const Vec3 b1 = hV0 * inv_n;
				const Vec3 b2 = (Dp * 3.0 - hV0 * 2.0 - hV1) * inv_n2;
				const Vec3 b3 = (hV0 + hV1 - Dp * 2.0) * inv_n3;
				Vec3 d1 = b1 + b2 + b3, d2 = b2 * 2.0 + b3 * 6.0;
				const Vec3 d3 = b3 * 6.0;
				const Vec3 e1 = hA0 * inv_n;
				const Vec3 e2 = (DV * 3.0 - hA0 * 2.0 - hA1) * inv_n2;
				const Vec3 e3 = (hA0 + hA1 - DV * 2.0) * inv_n3;
				Vec3 f1 = e1 + e2 + e3, f2 = e2 * 2.0 + e3 * 6.0;
				const Vec3 f3 = e3 * 6.0;
				const double hm0 = md0 * h;
				const double hm1 = md1 * h;
				const double DM = mach - m0;
				const double mb1 = hm0 * inv_n;
				const double mb2 = (3.0 * DM - 2.0 * hm0 - hm1) * inv_n2;
				const double mb3 = (hm0 + hm1 - 2.0 * DM) * inv_n3;
				double g1 = mb1 + mb2 + mb3, g2 = 2.0 * mb2 + 6.0 * mb3;
				const double g3 = 6.0 * mb3;
				Vec3 dp, dv;
				double mm = m0;
				for (int j = 0; j < jmax; ++j)
				{
					dp += d1;
					d1 += d2;
					d2 += d3;
					dv += f1;
					f1 += f2;
					f2 += f3;
					mm += g1;
					g1 += g2;
					g2 += g3;
					++kidx;
					rec->t.push_back(static_cast<double>(kidx) * SAMPLE_DT);
					rec->pos.push_back(P0 + dp);
					rec->vel.push_back(V0 + dv);
					rec->mach.push_back(mm);
				}
			}
		}

		if (ends)
		{
			out.reason = reason;
			out.coriolis = {pqx + s_end * (qx - pqx), pqy + s_end * (qy - pqy), pqz + s_end * (qz - pqz)};
			out.end = StateAt(s_end, h, t, nd0, nd1, sd_coef);
			if (rec)
			{
				const Event& e = out.end;
				rec->t.push_back(e.t);
				rec->pos.push_back({e.x, e.y, e.z});
				rec->vel.push_back({e.vx, e.vy, e.vz});
				rec->mach.push_back(e.mach);
			}
			return out;
		}

		// advance
		x = nx; y = ny; z = nz;
		vx = nvx; vy = nvy; vz = nvz;
		a0x = ax; a0y = ay; a0z = az;
		m0 = mach; md0 = md1; k0 = kk; t = t1;
		sp0x = sp1x; sp0z = sp1z; sv0x = sv1x; sv0z = sv1z; sa0x = sa1x; sa0z = sa1z;
	}
}

// GD: _launch. Bore-frame aerodynamic jump (Litz) → unit launch direction.
struct Launch
{
	Vec3 dir;
	double jump_h = 0.0;
	double jump_v = 0.0;
};

Launch ComputeLaunch(const Prepared& C, const ShotParams& p, const Vec3& origin, Vec3 d0)
{
	double nrm = d0.Length();
	if (nrm == 0.0)
		nrm = 1.0;
	d0 = d0 / nrm;
	const double hn = std::sqrt(d0.x * d0.x + d0.z * d0.z);
	const double rX = hn < 1e-9 ? 1.0 : -d0.z / hn;
	const double rZ = hn < 1e-9 ? 0.0 : d0.x / hn;
	// up = right × d0 (right.y = 0)
	const Vec3 up{-rZ * d0.y, rZ * d0.x - rX * d0.z, rX * d0.y};
	Launch L;
	if (C.en.aero_jump && C.en.wind && C.sg > 0.0)
	{
		const Vec3 w0 = C.wind_at ? (*C.wind_at)(origin, 0.0) : C.wind;
		const double cw = w0.x * rX + w0.z * rZ;
		const double wv = w0.Dot(up);
		const double Y = LitzJumpMoaPerMph(std::min(C.sg, SG_EMPIRICAL_MAX), p.length_m / p.diameter_m) * MOA;
		const double tw = static_cast<double>(C.twist_dir);
		L.jump_v = -tw * Y * (cw / MPH);
		L.jump_h = tw * Y * (wv / MPH);
	}
	const Vec3 e{d0.x + L.jump_v * up.x + L.jump_h * rX, d0.y + L.jump_v * up.y, d0.z + L.jump_v * up.z + L.jump_h * rZ};
	double en = e.Length();
	if (en == 0.0)
		en = 1.0;
	L.dir = e / en;
	return L;
}

// GD: _sd_coef
double SpinDriftCoef(const Prepared& C)
{
	if (!C.en.spin_drift || C.sg < 1.0)
		return 0.0;
	return static_cast<double>(C.twist_dir) * 1.25 * (std::min(C.sg, SG_EMPIRICAL_MAX) + 1.2) * INCH;
}

// GD: _height_at_range. Canonical frame, no wind/Coriolis/spin; NaN if the range is not reached in 20 s.
double HeightAtRange(const Prepared& C, double v0, double theta, double range_m)
{
	IntegrateArgs A;
	A.dir = {0.0, std::sin(theta), -std::cos(theta)};
	A.v0 = v0;
	A.max_time = 20.0;
	A.max_d = range_m;
	A.ground_y = -kInf;
	const IntegrateOut R = Integrate(C, A);
	return R.reason == EndReason::MaxDistance ? R.end.y : kNaN;
}

} // namespace

// ─── Public API ─────────────────────────────────────────────────────────────────────────────────────────────────
bool ParseDragModel(std::string_view name, DragModel& out)
{
	if (name.size() != 2 || std::toupper(static_cast<unsigned char>(name[0])) != 'G')
		return false;
	if (name[1] == '1')
		out = DragModel::G1;
	else if (name[1] == '7')
		out = DragModel::G7;
	else
		return false;
	return true;
}

const char* ToString(DragModel model) { return model == DragModel::G7 ? "G7" : "G1"; }

const char* ToString(EndReason reason)
{
	switch (reason)
	{
	case EndReason::Ground: return "ground";
	case EndReason::MaxDistance: return "max_distance";
	case EndReason::MaxTime: return "max_time";
	}
	return "max_time";
}

void WarmUp()
{
	(void)GridFor(DragModel::G1);
	(void)GridFor(DragModel::G7);
	(void)RhoStd();
}

double DragCd(DragModel model, double mach) { return CdFromGrid(GridFor(model).data(), mach); }

Atmosphere ComputeAtmosphere(double temp_c, double pressure_hpa, double humidity)
{
	const Cipm c = CipmAir(temp_c, pressure_hpa * 100.0, humidity);
	// Ideal-mixture speed of sound (dry air cp = 3.5R, vapour cp ≈ 4R).
	const double M = (1.0 - c.xv) * MA + c.xv * MV;
	const double cpR = (1.0 - c.xv) * 3.5 + c.xv * 4.0;
	const double gamma = cpR / (cpR - 1.0);
	Atmosphere a;
	a.rho = c.rho;
	a.speed_of_sound = std::sqrt(gamma * R_GAS * c.T / M);
	a.density_altitude_m = (288.15 / 0.0065) * (1.0 - std::pow(c.rho / RhoStd(), 1.0 / 4.255876));
	a.vapor_pressure_hpa = c.pv / 100.0;
	return a;
}

double NormalGravity(double latitude_deg)
{
	const double s = std::sin(latitude_deg * kPi / 180.0);
	const double s2 = s * s;
	return 9.7803253359 * (1.0 + 0.00193185265241 * s2) / std::sqrt(1.0 - 0.00669437999013 * s2);
}

double StabilityFactor(double mass_kg, double diameter_m, double length_m, double twist_m, double velocity_ms,
                       double temp_c, double pressure_hpa)
{
	if (!(twist_m > 0.0) || !(diameter_m > 0.0) || !(length_m > 0.0))
		return 0.0;
	const double m = mass_kg / GRAIN;
	const double d = diameter_m / INCH;
	const double t = twist_m / diameter_m;
	const double l = length_m / diameter_m;
	const double sg = 30.0 * m / (t * t * d * d * d * l * (1.0 + l * l));
	const double fv = std::pow((velocity_ms / 0.3048) / 2800.0, 1.0 / 3.0);
	const double tF = temp_c * 9.0 / 5.0 + 32.0;
	const double pIn = pressure_hpa / 33.8638866667;
	const double fa = ((tF + 460.0) / (59.0 + 460.0)) * (29.92 / pIn);
	return sg * fv * fa;
}

double LitzSpinDriftM(double sg, double tof_s) { return 1.25 * (sg + 1.2) * std::pow(tof_s, 1.83) * INCH; }

double LitzJumpMoaPerMph(double sg, double length_cal) { return 0.01 * sg - 0.0024 * length_cal + 0.032; }

ShotResult SimulateShot(const ShotParams& p)
{
	const Prepared C = Prepare(p, p.enable);
	const Launch L = ComputeLaunch(C, p, p.origin, p.direction);
	ShotResult res;
	IntegrateArgs A;
	A.origin = p.origin;
	A.dir = L.dir;
	A.v0 = C.mv;
	A.max_time = p.max_time;
	A.max_d = p.max_distance;
	A.ground_y = p.ground_y;
	A.record = &res;
	A.track = p.diagnostics;
	A.sd_coef = SpinDriftCoef(C);
	const IntegrateOut R = Integrate(C, A);

	res.energy.resize(res.vel.size());
	const double half_m = 0.5 * p.mass_kg;
	for (std::size_t i = 0; i < res.vel.size(); ++i)
		res.energy[i] = half_m * res.vel[i].LengthSquared();
	res.sg = C.sg;
	res.stable = C.sg >= 1.0;
	res.end_reason = R.reason;
	res.tof_s = R.end.t;
	res.components.spin_drift_m = {R.end.spin_dx, 0.0, R.end.spin_dz};
	res.components.coriolis_m = R.coriolis;
	res.components.aero_jump_rad = {L.jump_h, L.jump_v};
	res.origin = p.origin;
	res.gravity = C.g;
	res.air = C.air;
	return res;
}

std::optional<RangeSample> SampleAtRange(const ShotResult& traj, double range_m)
{
	const std::size_t cnt = traj.pos.size();
	if (cnt == 0 || traj.t.size() != cnt || traj.vel.size() != cnt || traj.mach.size() != cnt)
		return std::nullopt;
	const auto& pos = traj.pos;
	const double z0 = traj.origin.z;
	if (range_m < z0 - pos[0].z - 1e-9)
		return std::nullopt;
	if (z0 - pos[cnt - 1].z < range_m - 1e-9)
		return std::nullopt;
	std::size_t lo = 0, hi = cnt - 1;
	while (hi - lo > 1)
	{
		const std::size_t mid = (lo + hi) >> 1;
		if (z0 - pos[mid].z < range_m)
			lo = mid;
		else
			hi = mid;
	}
	const double ra = z0 - pos[lo].z;
	const double rb = z0 - pos[hi].z;
	const double f = rb > ra ? std::clamp((range_m - ra) / (rb - ra), 0.0, 1.0) : 0.0;
	RangeSample s;
	s.t = traj.t[lo] + f * (traj.t[hi] - traj.t[lo]);
	s.pos = Vec3::Lerp(pos[lo], pos[hi], f);
	s.vel = Vec3::Lerp(traj.vel[lo], traj.vel[hi], f);
	s.speed = s.vel.Length();
	s.mach = traj.mach[lo] + f * (traj.mach[hi] - traj.mach[lo]);
	return s;
}

double SolveZeroAngle(const ShotParams& p, double zero_range_m, double sight_height_m)
{
	EffectFlags en = p.enable;
	en.coriolis = false;
	en.spin_drift = false;
	en.aero_jump = false;
	en.wind = false;
	const Prepared C = Prepare(p, en);
	const double g = C.g;
	const double v0 = C.mv;
	double a0 = std::atan((sight_height_m + 0.5 * g * std::pow(zero_range_m / v0, 2.0)) / zero_range_m);
	double f0 = HeightAtRange(C, v0, a0, zero_range_m) - sight_height_m;
	double a1 = a0 + std::max(1e-4, std::abs(f0) / zero_range_m);
	double f1 = HeightAtRange(C, v0, a1, zero_range_m) - sight_height_m;
	for (int i = 0; i < 30 && std::abs(f1) > 1e-7; ++i)
	{
		if (!std::isfinite(f1) || f1 == f0)
			break;
		const double a2 = a1 - f1 * (a1 - a0) / (f1 - f0);
		a0 = a1;
		f0 = f1;
		a1 = a2;
		f1 = HeightAtRange(C, v0, a1, zero_range_m) - sight_height_m;
	}
	return a1;
}

std::vector<DopeRow> DopeTable(const ShotParams& p, double zero_range_m, double sight_height_m,
                               const std::vector<double>& ranges)
{
	const double theta = SolveZeroAngle(p, zero_range_m, sight_height_m);
	const std::size_t nr = ranges.size();
	std::vector<std::size_t> order(nr);
	std::iota(order.begin(), order.end(), std::size_t{0});
	std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return ranges[a] < ranges[b]; });
	std::vector<double> sorted;
	sorted.reserve(nr);
	double max_r = 0.0;
	for (std::size_t i : order)
	{
		sorted.push_back(ranges[i]);
		max_r = std::max(max_r, ranges[i]);
	}
	const Prepared C = Prepare(p, p.enable);
	const Launch L = ComputeLaunch(C, p, Vec3{}, Vec3{0.0, std::sin(theta), -std::cos(theta)});
	std::vector<Event> events;
	events.reserve(nr);
	IntegrateArgs A;
	A.dir = L.dir;
	A.v0 = C.mv;
	A.max_time = std::max(p.max_time, 20.0);
	A.max_d = max_r + 0.5;
	A.ground_y = -kInf;
	A.ranges = sorted.data();
	A.n_ranges = nr;
	A.events = &events;
	A.sd_coef = SpinDriftCoef(C);
	Integrate(C, A);

	std::vector<DopeRow> rows(nr);
	for (std::size_t k = 0; k < nr; ++k)
	{
		DopeRow& row = rows[order[k]];
		row.range_m = sorted[k];
		if (k >= events.size())
		{
			row.drop_m = row.drop_mrad = row.drop_moa = kNaN;
			row.wind_m = row.wind_mrad = row.wind_moa = kNaN;
			row.tof_s = row.velocity_ms = row.energy_j = row.mach = kNaN;
			continue;
		}
		const Event& e = events[k];
		const double speed = std::sqrt(e.vx * e.vx + e.vy * e.vy + e.vz * e.vz);
		const double r = row.range_m;
		row.drop_m = sight_height_m - e.y;
		row.wind_m = e.x;
		const double drop_rad = std::atan2(row.drop_m, r);
		const double wind_rad = std::atan2(row.wind_m, r);
		row.drop_mrad = drop_rad * 1000.0;
		row.drop_moa = drop_rad / MOA;
		row.wind_mrad = wind_rad * 1000.0;
		row.wind_moa = wind_rad / MOA;
		row.tof_s = e.t;
		row.velocity_ms = speed;
		row.energy_j = 0.5 * p.mass_kg * speed * speed;
		row.mach = e.mach;
	}
	return rows;
}

} // namespace BR
