// BallisticsCoordinates.h — the ONLY place that converts between Unreal and the BallisticCore solver (namespace BR).
// Tested by Tests/BallisticsCoordinatesTest.cpp ("BallisticRange.Ballistics.Coordinates").
//
//   Unreal : cm, cm/s, left-handed, X forward (downrange), Y right, Z up.
//   Solver : m,  m/s,  right-handed, −Z downrange, +X right, +Y up (see Source/BallisticCore/README.md).
//
//   UE(X, Y, Z) = 100 · (−z, x, y)        solver(x, y, z) = (Y, Z, −X) / 100
//
// The same mapping applies to positions, velocities and wind (cm/s ↔ m/s). Unitless directions use the axis
// mapping without the scale. Consequences that callers rely on:
//   * the solver's range (origin.z − z) is the world +X distance from the muzzle, in m;
//   * the solver's ground plane y = ground_y is the world plane Z = GroundZCm;
//   * the solver's bearing_deg (compass bearing of −Z) is FBallisticEnvironment::BearingDeg (compass bearing of +X);
//   * angles (aero jump, dope MOA/MRAD) and scalars in SI (s, J, kg, Mach) pass through unchanged.

#pragma once

#include "CoreMinimal.h"
#include "BallisticsTypes.h"

#include "Ballistics.h" // Source/BallisticCore (private include path of this module)

#include <limits>

namespace BallisticsCoords
{
inline constexpr double CmPerM = 100.0;

// ─── Vectors ──────────────────────────────────────────────────────────────────────────────────────────────────────
/** Axis mapping only (unitless directions). */
inline BR::Vec3 AxesToSolver(const FVector& V) { return BR::Vec3(V.Y, V.Z, -V.X); }
inline FVector AxesToUE(const BR::Vec3& V) { return FVector(-V.z, V.x, V.y); }

/** Positions (cm → m), velocities and wind (cm/s → m/s). */
inline BR::Vec3 ToSolverM(const FVector& Cm) { return AxesToSolver(Cm) / CmPerM; }
/** Positions (m → cm), velocities and wind (m/s → cm/s). */
inline FVector ToUECm(const BR::Vec3& M) { return AxesToUE(M) * CmPerM; }

/** World Z (cm) of a horizontal plane → solver y (m). */
inline double HeightToSolverM(double ZCm) { return ZCm / CmPerM; }
inline double HeightToUECm(double YM) { return YM * CmPerM; }

/** The solver's range (origin.z − z, m) of a world point fired from MuzzleCm. */
inline double RangeM(const FVector& PosCm, const FVector& MuzzleCm) { return (PosCm.X - MuzzleCm.X) / CmPerM; }

// ─── Environment helpers ──────────────────────────────────────────────────────────────────────────────────────────
/** World wind (cm/s) from a speed and the clock direction it blows FROM relative to downrange (+X):
 *  0 = headwind, 90 = from the right, 180 = tailwind, 270 = from the left. Same as the Godot game's mean_wind(). */
inline FVector WindFromDirection(double SpeedMs, double FromDeg)
{
	const double A = FMath::DegreesToRadians(FromDeg);
	return ToUECm(BR::Vec3(-FMath::Sin(A) * SpeedMs, 0.0, FMath::Cos(A) * SpeedMs));
}

/** Station pressure at AltitudeM from sea-level (QNH) pressure, ISA troposphere (T0 288.15 K, L 6.5 K/km). */
inline double StationPressureHpa(double SeaLevelHpa, double AltitudeM)
{
	return SeaLevelHpa * FMath::Pow(1.0 - BR::LAPSE * AltitudeM / 288.15, 5.255877);
}

// ─── Enums ────────────────────────────────────────────────────────────────────────────────────────────────────────
inline BR::DragModel ToSolver(EBallisticDragModel M) { return M == EBallisticDragModel::G7 ? BR::DragModel::G7 : BR::DragModel::G1; }
inline EBallisticDragModel ToUE(BR::DragModel M) { return M == BR::DragModel::G7 ? EBallisticDragModel::G7 : EBallisticDragModel::G1; }
inline EBallisticEndReason ToUE(BR::EndReason R)
{
	switch (R)
	{
	case BR::EndReason::Ground: return EBallisticEndReason::Ground;
	case BR::EndReason::MaxDistance: return EBallisticEndReason::MaxDistance;
	default: return EBallisticEndReason::MaxTime;
	}
}

// ─── Parameters ───────────────────────────────────────────────────────────────────────────────────────────────────
inline void ApplyProjectile(BR::ShotParams& P, const FBallisticProjectile& Proj)
{
	P.muzzle_velocity_ms = Proj.MuzzleVelocityMs;
	P.bc = Proj.BC;
	P.drag_model = ToSolver(Proj.DragModel);
	P.mass_kg = Proj.MassKg;
	P.diameter_m = Proj.DiameterM;
	P.length_m = Proj.LengthM;
	P.twist_m = Proj.TwistM;
	P.twist_dir = Proj.bLeftHandTwist ? -1 : 1;
}

inline FBallisticProjectile ToUEProjectile(const BR::ShotParams& P)
{
	FBallisticProjectile Proj;
	Proj.MuzzleVelocityMs = P.muzzle_velocity_ms;
	Proj.BC = P.bc;
	Proj.DragModel = ToUE(P.drag_model);
	Proj.MassKg = P.mass_kg;
	Proj.DiameterM = P.diameter_m;
	Proj.LengthM = P.length_m;
	Proj.TwistM = P.twist_m;
	Proj.bLeftHandTwist = P.twist_dir == -1;
	return Proj;
}

inline void ApplyEnvironment(BR::ShotParams& P, const FBallisticEnvironment& Env)
{
	P.temp_c = Env.TemperatureC;
	P.pressure_hpa = Env.bPressureIsSeaLevel ? StationPressureHpa(Env.PressureHpa, Env.AltitudeM) : Env.PressureHpa;
	P.humidity = Env.HumidityPct;
	P.wind = ToSolverM(Env.WindCmS);
	P.latitude_deg = Env.bUseLatitude ? std::optional<double>(Env.LatitudeDeg) : std::nullopt;
	P.bearing_deg = Env.BearingDeg;
	P.gravity = Env.bOverrideGravity ? std::optional<double>(Env.GravityMs2) : std::nullopt;
	P.enable = BR::EffectFlags{Env.bDrag, Env.bWind, Env.bCoriolis, Env.bSpinDrift, Env.bAeroJump};
}

inline void ApplyLimits(BR::ShotParams& P, const FBallisticShotLimits& L)
{
	P.max_time = L.MaxTimeS;
	P.max_distance = L.MaxDistanceM;
	P.ground_y = L.bHasGround ? HeightToSolverM(L.GroundZCm) : -std::numeric_limits<double>::infinity();
	P.step_s = L.StepS;
}

/** A world-space wind field (cm/s at a world position in cm, time since the shot in s) as a solver WindFn. */
inline BR::WindFn ToSolverWind(TFunction<FVector(const FVector& PosCm, double TimeS)> Field)
{
	if (!Field)
		return {};
	return [F = MoveTemp(Field)](const BR::Vec3& PosM, double T) { return ToSolverM(F(ToUECm(PosM), T)); };
}

inline BR::ShotParams MakeShotParams(const FBallisticProjectile& Proj, const FVector& MuzzleCm, const FVector& Direction,
                                     const FBallisticEnvironment& Env, const FBallisticShotLimits& Limits)
{
	BR::ShotParams P;
	ApplyProjectile(P, Proj);
	ApplyEnvironment(P, Env);
	ApplyLimits(P, Limits);
	P.origin = ToSolverM(MuzzleCm);
	P.direction = AxesToSolver(Direction);
	return P;
}

// ─── Results ──────────────────────────────────────────────────────────────────────────────────────────────────────
/** Copies the arrays and the diagnostics of a solver result (impact/dope fields are filled by the subsystem). */
inline void ToUETrajectory(const BR::ShotResult& R, FBallisticShotResult& Out)
{
	const int32 N = static_cast<int32>(R.size());
	Out.TimesS.SetNumUninitialized(N);
	Out.PositionsCm.SetNumUninitialized(N);
	Out.VelocitiesCmS.SetNumUninitialized(N);
	Out.Mach.SetNumUninitialized(N);
	Out.EnergyJ.SetNumUninitialized(N);
	for (int32 I = 0; I < N; ++I)
	{
		Out.TimesS[I] = R.t[I];
		Out.PositionsCm[I] = ToUECm(R.pos[I]);
		Out.VelocitiesCmS[I] = ToUECm(R.vel[I]);
		Out.Mach[I] = R.mach[I];
		Out.EnergyJ[I] = R.energy[I];
	}
	Out.MuzzleCm = ToUECm(R.origin);
	Out.EndReason = ToUE(R.end_reason);
	Out.StabilitySg = R.sg;
	Out.bStable = R.stable;
	Out.GravityMs2 = R.gravity;
	Out.AirDensityKgM3 = R.air.rho;
	Out.SpeedOfSoundMs = R.air.speed_of_sound;
	Out.DensityAltitudeM = R.air.density_altitude_m;
	Out.SpinDriftCm = ToUECm(R.components.spin_drift_m);
	Out.CoriolisCm = ToUECm(R.components.coriolis_m);
	Out.AeroJumpHorizontalRad = R.components.aero_jump_rad.horizontal;
	Out.AeroJumpVerticalRad = R.components.aero_jump_rad.vertical;
}

/** The parts of a world-space result that BR::SampleAtRange reads (t, pos, vel, mach, origin). */
inline BR::ShotResult ToSolverTrajectory(const FBallisticShotResult& In)
{
	BR::ShotResult R;
	const int32 N = In.PositionsCm.Num();
	if (In.TimesS.Num() != N || In.VelocitiesCmS.Num() != N || In.Mach.Num() != N)
		return R;
	R.t.assign(In.TimesS.GetData(), In.TimesS.GetData() + N);
	R.mach.assign(In.Mach.GetData(), In.Mach.GetData() + N);
	R.pos.resize(N);
	R.vel.resize(N);
	for (int32 I = 0; I < N; ++I)
	{
		R.pos[I] = ToSolverM(In.PositionsCm[I]);
		R.vel[I] = ToSolverM(In.VelocitiesCmS[I]);
	}
	R.origin = ToSolverM(In.MuzzleCm);
	return R;
}

inline FBallisticRangeSample ToUE(const BR::RangeSample& S)
{
	FBallisticRangeSample Out;
	Out.TimeS = S.t;
	Out.PositionCm = ToUECm(S.pos);
	Out.VelocityCmS = ToUECm(S.vel);
	Out.SpeedMs = S.speed;
	Out.Mach = S.mach;
	return Out;
}

inline FBallisticDopeRow ToUE(const BR::DopeRow& D)
{
	FBallisticDopeRow Out;
	Out.RangeM = D.range_m;
	Out.DropM = D.drop_m;
	Out.DropMRAD = D.drop_mrad;
	Out.DropMOA = D.drop_moa;
	Out.WindM = D.wind_m;
	Out.WindMRAD = D.wind_mrad;
	Out.WindMOA = D.wind_moa;
	Out.TimeOfFlightS = D.tof_s;
	Out.VelocityMs = D.velocity_ms;
	Out.EnergyJ = D.energy_j;
	Out.Mach = D.mach;
	return Out;
}

} // namespace BallisticsCoords
