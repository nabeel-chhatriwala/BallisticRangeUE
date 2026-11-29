// TERRAIN (wave 3): crater physics + height-grid dig operations. PURE (worker-thread safe): no UObject, no registry,
// no logging. Parameters are resolved from Config/BRData/terrain.json on the game thread (UBRTerrainDigSubsystem) and
// passed by value. MATS may reuse ForBullet / ForBlast for soil MESHES (berms) so ground and berms dig alike.
//
// Physics (sources in BRTerrainCrater.cpp):
//  - bullet craters: Holsapple's strength-regime impact scaling for cohesive soil, V = K1 (m/rho) (Y / rho U^2)^(-3 mu / 2),
//    times a penetrator efficiency (a bullet tunnels: most of its energy is spent below the bowl), volume ~ sin(impact
//    angle) and elongation below ~15 deg (Gault & Wedekind 1978);
//  - blast craters: apparent diameter D = k W^(1/3) (Kinney & Graham 1985: k ~ 0.8 surface bursts; Ambrosini, Luccioni &
//    Danesi 2003: k = 0.42 charge lying on the ground, 0.61 energy centre at ground level), depth ~ D / 4, shrinking with
//    the scaled height of burst;
//  - ejecta blanket (rim) thickness ~ (r / R)^-3 (McGetchin, Settle & Head 1973) holding the bulked part of the excavated
//    volume that falls back; the rest is thrown (dust, clumps);
//  - slopes steeper than the soil's angle of repose slump (volume conserving relaxation); bedrock limit.
#pragma once
#include "CoreMinimal.h"

namespace BRTerrainCrater
{
	struct FSoil
	{
		double DensityKgM3 = 1600.0;     // bulk density of loam
		double StrengthPa = 1.8e5;       // Holsapple "dry soil" (cohesive) strength Y
		double K1 = 0.24;                // Holsapple dry soil
		double Mu = 0.41;                // Holsapple dry soil (velocity exponent)
		double BulletEff = 0.5;          // fraction of a blunt impactor's crater a penetrating bullet makes
		double DepthToRadius = 0.45;     // bowl depth / radius (bullets)
		double ObliqueCircularDeg = 15.0;// below this the crater elongates (Gault & Wedekind 1978)
		double MaxElong = 3.0;
		double Bulking = 1.25;           // loosened soil volume / in-place volume
		double RimFrac = 0.45;           // share of the excavated volume that falls back around the crater
		double RimOuter = 2.5;           // ejecta blanket outer radius / crater radius
		double ReposeDeg = 38.0;         // loose loam angle of repose
		double BedrockCm = 180.0;        // diggable soil depth below the original surface
		double MinVolumeCm3 = 2.0;       // smaller craters are ignored (dust only)
		// blasts
		double BlastDiamK = 0.61;        // m / kg^(1/3)
		double BlastDepthToDiam = 0.25;
		double BlastHobMaxScaled = 0.8;  // m / kg^(1/3): no crater above this scaled height of burst
		double BlastRimFrac = 0.35;
	};

	/** One crater to dig, world space (cm). */
	struct FCrater
	{
		FVector2d Center = FVector2d::ZeroVector;   // bowl centre (XY)
		FVector2d Axis = FVector2d(1, 0);           // horizontal elongation / downrange direction (unit)
		double RadiusCm = 0.0;                      // bowl radius across the axis
		double Elong = 1.0;                         // along-axis radius = RadiusCm * Elong
		double DepthCm = 0.0;                       // bowl depth below the current surface at the centre
		double VolumeCm3 = 0.0;                     // excavated (in place)
		double RimCm = 0.0;                         // ejecta thickness at the crater edge
		double RimOuter = 2.5;                      // blanket outer radius / RadiusCm
		double RimAsym = 0.0;                       // 0..1 more ejecta downrange (oblique hits)
		double ThrownCm3 = 0.0;                     // ejected beyond the blanket (dust / clumps), bulked
		bool bBlast = false;
		/** Outer radius of everything this crater changes (cm). */
		double FootprintCm() const { return RadiusCm * FMath::Max(1.0, Elong) * FMath::Max(1.0, RimOuter) + 1.0; }
	};

	/** Bullet impact (energy at the surface). Dir = unit flight direction, Normal = surface normal. */
	FCrater ForBullet(const FSoil& S, const FVector& PointCm, const FVector& Dir, const FVector& Normal, double MassKg, double SpeedMs, double DiameterM);
	/** Explosion of TntKg at HobCm above the ground (negative = buried, clamped to 0). Returns RadiusCm 0 = no crater. */
	FCrater ForBlast(const FSoil& S, const FVector& PosCm, double TntKg, double HobCm);

	/** A rectangular height grid (row-major, X fastest), world space cm. Free[i] = 0: vertex pinned (never changes). */
	struct FGrid
	{
		int32 Nx = 0, Ny = 0;
		double Step = 5.0;
		FVector2d Origin = FVector2d::ZeroVector;   // world XY of vertex (0, 0)
		TArray<float> H;          // current surface
		TArray<float> Base;       // original surface (bedrock limit reference)
		TArray<float> Fresh;      // 0..1 freshly disturbed soil (vertex colour)
		TArray<uint8> Free;
		FVector2d Pos(int32 X, int32 Y) const { return Origin + FVector2d(X * Step, Y * Step); }
		int32 Idx(int32 X, int32 Y) const { return Y * Nx + X; }
	};
	struct FDigStats
	{
		double RemovedCm3 = 0.0, DepositedCm3 = 0.0, MaxDepthCm = 0.0;
		FIntRect Changed = FIntRect(INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN);   // vertex rect (inclusive min, exclusive max)
	};
	/** Digs C into G (bowl relative to the current surface, rim deposit, bedrock clamp, fresh-soil marks). */
	void Dig(FGrid& G, const FCrater& C, const FSoil& S, FDigStats& Out);
	/** Angle-of-repose relaxation inside Rect (vertex coords), Iter passes; volume conserving between free vertices. */
	void Slump(FGrid& G, const FIntRect& Rect, double ReposeDeg, int32 Iter);
	/** Height of the grid's surface at world XY (bilinear); false outside. */
	bool Sample(const FGrid& G, const FVector2d& P, double& OutZ);
}
