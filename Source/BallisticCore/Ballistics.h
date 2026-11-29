// Ballistics.h — engine-independent C++17 port of the Ballistic Range external-ballistics solver
// (Godot: scripts/ballistics/ballistics.gd, itself a port of the validated JS solver ~/gunrange/src/ballistics.js).
//
// Model: 3-D point mass with standard G1/G7 drag (PCHIP through the BRL tables, baked to a 0.001-Mach grid),
// CIPM-2007 moist air, linearised ISA lapse above the muzzle, WGS-84 normal gravity, Coriolis/Eötvös (−2Ω×v),
// Miller stability, Litz spin drift and Litz aerodynamic jump. RK4 with a fixed step (default 20 ms); 1 ms output
// samples come from cubic Hermite interpolation; terminations and dope ranges are found by Newton on the Hermite cubic.
//
// ─── Coordinate convention (identical to the Godot code — NOT Unreal's) ───────────────────────────────────────────
//   * SI units throughout: metres, seconds, kilograms, m/s, radians (unless a name says _deg / _moa / _mrad / _hpa).
//   * Right-handed, +Y up, downrange is −Z, +X is the shooter's right.  Range = origin.z − z.
//   * `wind` / `wind_at` give the AIR velocity in world axes: wind from the left is wind.x > 0, a headwind is
//     wind.z > 0, an updraft is wind.y > 0.
//   * `bearing_deg` is the compass bearing of the −Z axis (0 = north, 90 = east).
//   Unreal is Z-up, left-handed and in centimetres. The engine integration layer converts; nothing here does.
//
// ─── Threading ──────────────────────────────────────────────────────────────────────────────────────────────────────
//   Every function is reentrant. The only shared state is the two drag grids and the standard-air density, built once
//   in function-local statics (thread-safe initialisation since C++11) and read-only afterwards. Call
//   BR::WarmUp() at module start-up if you want that one-off cost (well under 1 ms) off the first shot.
//   A `wind_at` callback is invoked on the calling thread; if you run shots on worker threads it must only read data.

#pragma once

#include <cmath>
#include <cstddef>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace BR
{

// ─── Small double-precision vector ────────────────────────────────────────────────────────────────────────────────
struct Vec3
{
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;

	constexpr Vec3() = default;
	constexpr Vec3(double X, double Y, double Z) : x(X), y(Y), z(Z) {}

	constexpr Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
	constexpr Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
	constexpr Vec3 operator-() const { return {-x, -y, -z}; }
	constexpr Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
	constexpr Vec3 operator/(double s) const { return {x / s, y / s, z / s}; }
	Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
	Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
	Vec3& operator*=(double s) { x *= s; y *= s; z *= s; return *this; }
	constexpr bool operator==(const Vec3& o) const { return x == o.x && y == o.y && z == o.z; }
	constexpr bool operator!=(const Vec3& o) const { return !(*this == o); }

	constexpr double Dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
	constexpr Vec3 Cross(const Vec3& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
	constexpr double LengthSquared() const { return Dot(*this); }
	double Length() const { return std::sqrt(LengthSquared()); }
	Vec3 Normalized() const { const double l = Length(); return l > 0.0 ? *this / l : Vec3{}; }
	static constexpr Vec3 Lerp(const Vec3& a, const Vec3& b, double f) { return a + (b - a) * f; }
};
constexpr Vec3 operator*(double s, const Vec3& v) { return v * s; }

// ─── Constants (same names/values as the GDScript class) ─────────────────────────────────────────────────────────
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double EARTH_OMEGA = 7.292115e-5;     // rad/s
inline constexpr double STD_TEMP_C = 15.0;
inline constexpr double STD_PRESSURE_HPA = 1013.25;
inline constexpr double STD_HUMIDITY = 0.0;
inline constexpr double SG_EMPIRICAL_MAX = 3.0;        // Sg fed to the Litz spin-drift / jump fits is capped here
inline constexpr double DEFAULT_STEP_S = 0.02;         // RK4 step (rounded to whole ms, 1..50 ms)
inline constexpr double SAMPLE_DT = 0.001;             // output sample spacing, s
inline constexpr double LBIN2_TO_KGM2 = 703.0695796;
inline constexpr double MPH = 0.44704;                 // m/s per mph
inline constexpr double MOA = kPi / (180.0 * 60.0);    // rad per true MOA
inline constexpr double GRAIN = 6.479891e-5;           // kg per grain
inline constexpr double INCH = 0.0254;                 // m per inch
inline constexpr double LAPSE = 0.0065;                // K/m (ISA troposphere)

// ─── Enums ─────────────────────────────────────────────────────────────────────────────────────────────────────────
enum class DragModel { G1, G7 };
enum class EndReason { Ground, MaxDistance, MaxTime };

// "G1" / "G7" (case-insensitive). Returns false (and leaves `out` alone) for anything else.
bool ParseDragModel(std::string_view name, DragModel& out);
const char* ToString(DragModel model);  // "G1" | "G7"
const char* ToString(EndReason reason); // "ground" | "max_distance" | "max_time"  (the GDScript strings)

// Air velocity (m/s, world axes) at a world position and time since the shot (s). Replaces `wind` when set.
using WindFn = std::function<Vec3(const Vec3& pos, double t)>;

// ─── Shot parameters (the GDScript Dictionary `p`, one field per key, same defaults) ────────────────────────────────
struct EffectFlags // the `enable` sub-dictionary
{
	bool drag = true;
	bool wind = true;
	bool coriolis = true;
	bool spin_drift = true;
	bool aero_jump = true;

	static constexpr EffectFlags AllOff() { return {false, false, false, false, false}; }
};

struct ShotParams
{
	Vec3 origin{0.0, 0.0, 0.0};
	Vec3 direction{0.0, 0.0, -1.0};      // need not be normalised
	double muzzle_velocity_ms = 800.0;   // apply MV temperature sensitivity yourself (Gun::mv_temp_sens_ms_per_c)
	double bc = 0.5;                     // lb/in²; non-positive → 0.5
	DragModel drag_model = DragModel::G1;
	double mass_kg = 0.0;
	double diameter_m = 0.0;
	double length_m = 0.0;
	double twist_m = 0.0;                // barrel twist, metres per turn
	int twist_dir = 1;                   // −1 = left-hand twist; anything else = right-hand
	double temp_c = STD_TEMP_C;          // at the muzzle
	double pressure_hpa = STD_PRESSURE_HPA; // station pressure
	double humidity = STD_HUMIDITY;      // relative humidity, %
	Vec3 wind{0.0, 0.0, 0.0};            // air velocity, world axes
	WindFn wind_at;                      // optional; replaces `wind`. Called 4× per RK4 step (+1 at the muzzle)
	std::optional<double> latitude_deg;  // unset → no Coriolis and g = 9.80665
	double bearing_deg = 0.0;            // compass bearing of −Z
	EffectFlags enable;
	double max_time = 8.0;               // s
	double max_distance = 2600.0;        // m downrange (JS default is 2500)
	double ground_y = 0.0;               // ground plane height; -INFINITY (or −1e9) = no ground
	std::optional<double> gravity;       // overrides g
	bool diagnostics = true;             // false skips the linearised Coriolis diagnostic (coriolis_m = 0)
	double step_s = DEFAULT_STEP_S;      // RK4 step; rounded to whole ms and clamped to 1..50 ms
};

// ─── Results ──────────────────────────────────────────────────────────────────────────────────────────────────────
struct Atmosphere
{
	double rho = 0.0;                // kg/m³
	double speed_of_sound = 0.0;     // m/s
	double density_altitude_m = 0.0;
	double vapor_pressure_hpa = 0.0;
};

struct AeroJump
{
	double horizontal = 0.0; // rad, + = toward the bore-frame right
	double vertical = 0.0;   // rad, + = up
};

struct ShotComponents
{
	Vec3 spin_drift_m;       // Litz spin-drift offset at the end point (already included in pos/vel)
	Vec3 coriolis_m;         // linearised Coriolis/Eötvös displacement at the end point (included in pos)
	AeroJump aero_jump_rad;  // launch-angle change from aerodynamic jump (included in pos)
};

// Struct of arrays; all arrays have size() entries. Samples are exactly SAMPLE_DT apart starting at the muzzle
// (t = 0); the last sample lies exactly on the termination (so its spacing from the previous one is ≤ 1 ms).
// pos/vel include Litz spin drift. Unlike Godot's PackedVector3Array, everything is double precision.
struct ShotResult
{
	std::vector<double> t;      // s since the shot
	std::vector<Vec3> pos;      // m, world
	std::vector<Vec3> vel;      // m/s, world (ground-relative)
	std::vector<double> mach;   // air-relative speed / local speed of sound
	std::vector<double> energy; // J, 0.5·mass_kg·|vel|²  (extra: not in the GDScript result)

	double sg = 0.0;            // Miller gyroscopic stability at the muzzle
	bool stable = false;        // sg ≥ 1
	EndReason end_reason = EndReason::MaxTime;
	double tof_s = 0.0;         // time of the last sample
	ShotComponents components;
	Vec3 origin;
	double gravity = 0.0;       // g used, m/s²
	Atmosphere air;             // air at the muzzle

	std::size_t size() const { return t.size(); }
};

// Linear interpolation of a ShotResult at a downrange distance.
struct RangeSample
{
	double t = 0.0;
	Vec3 pos;
	Vec3 vel;
	double speed = 0.0;
	double mach = 0.0;
};

// One dope-table row. drop > 0 = bullet below the line of sight (dial/hold UP); wind > 0 = bullet right of the LOS
// (dial/hold LEFT). MOA is true MOA. All fields except range_m are NaN when the range is not reached within 20 s.
struct DopeRow
{
	double range_m = 0.0;
	double drop_m = 0.0, drop_mrad = 0.0, drop_moa = 0.0;
	double wind_m = 0.0, wind_mrad = 0.0, wind_moa = 0.0;
	double tof_s = 0.0;
	double velocity_ms = 0.0;
	double energy_j = 0.0;
	double mach = 0.0;
};

// ─── API ──────────────────────────────────────────────────────────────────────────────────────────────────────────
// Builds the drag grids and standard-air density now (otherwise done lazily on first use). Optional.
void WarmUp();

// Standard-projectile drag coefficient at a Mach number (PCHIP grid, linear between 0.001-Mach nodes).
double DragCd(DragModel model, double mach);

// CIPM-2007 moist air. temp °C, station pressure hPa, relative humidity %.
Atmosphere ComputeAtmosphere(double temp_c = STD_TEMP_C, double pressure_hpa = STD_PRESSURE_HPA,
                             double humidity = STD_HUMIDITY);

// WGS-84 normal gravity on the ellipsoid (Somigliana), m/s².
double NormalGravity(double latitude_deg);

// Miller gyroscopic stability factor with velocity and atmosphere corrections. 0 if twist/diameter/length ≤ 0.
double StabilityFactor(double mass_kg, double diameter_m, double length_m, double twist_m,
                       double velocity_ms = 853.44, double temp_c = STD_TEMP_C,
                       double pressure_hpa = STD_PRESSURE_HPA);

// Litz empirical spin drift, m (positive toward the twist direction).
double LitzSpinDriftM(double sg, double tof_s);

// Litz aerodynamic-jump coefficient, MOA of vertical jump per mph of crosswind.
double LitzJumpMoaPerMph(double sg, double length_cal);

// Simulates one shot. Reentrant; allocates only the result arrays.
ShotResult SimulateShot(const ShotParams& p);

// Linear interpolation at range_m (range = origin.z − z). nullopt if the trajectory does not cover range_m.
std::optional<RangeSample> SampleAtRange(const ShotResult& traj, double range_m);

// Bore elevation (rad) so the bullet crosses the horizontal line of sight `sight_height_m` above the bore at
// zero_range_m. Wind, Coriolis, spin drift and aero jump are off while zeroing; drag follows p.enable.drag.
double SolveZeroAngle(const ShotParams& p, double zero_range_m, double sight_height_m);

// Dope table for a rifle zeroed at zero_range_m (canonical frame: bore through (0,0,0), horizontal LOS along −Z at
// y = sight_height_m; p.origin/direction are ignored). Rows are returned in the order of `ranges` (need not be sorted).
std::vector<DopeRow> DopeTable(const ShotParams& p, double zero_range_m, double sight_height_m,
                               const std::vector<double>& ranges);

} // namespace BR
