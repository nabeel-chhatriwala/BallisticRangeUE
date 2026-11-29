// BallisticsTypes.h — Blueprint-facing types for the ballistics solver (Source/BallisticCore, namespace BR).
//
// Unreal conventions everywhere in these types: positions in cm, velocities (and wind) in cm/s, Unreal world axes
// (X forward/downrange, Y right, Z up). Scalars keep the unit in their name (…M, …Ms, …S, …J, …Deg, …Hpa).
// The mapping to the solver's SI, Y-up, downrange = −Z frame lives only in BallisticsCoordinates.h.
//
// The solver's range axis is world +X: "range" means (X − MuzzleX) / 100 and MaxDistanceM is measured along +X,
// exactly as the Godot game measures it along −Z. BearingDeg is the compass bearing of world +X.

#pragma once

#include "CoreMinimal.h"
#include "BallisticsTypes.generated.h"

UENUM(BlueprintType)
enum class EBallisticDragModel : uint8
{
	G1,
	G7,
};

UENUM(BlueprintType)
enum class EBallisticEndReason : uint8
{
	Ground,      // crossed the ground plane (FBallisticShotLimits::GroundZCm)
	MaxDistance, // reached MaxDistanceM downrange (+X)
	MaxTime,     // flew for MaxTimeS
};

/** Ballistic description of one load fired from one barrel (BR::ShotParams' projectile fields). */
USTRUCT(BlueprintType)
struct FBallisticProjectile
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double MuzzleVelocityMs = 800.0;
	/** Ballistic coefficient, lb/in², against DragModel. Non-positive → 0.5. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double BC = 0.5;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") EBallisticDragModel DragModel = EBallisticDragModel::G1;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double MassKg = 0.0;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double DiameterM = 0.0;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double LengthM = 0.0;
	/** Barrel twist, metres per turn (0 = no spin effects). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double TwistM = 0.0;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") bool bLeftHandTwist = false;
};

/** Atmosphere, wind and location (BR::ShotParams' environment fields) plus the effect switches. */
USTRUCT(BlueprintType)
struct FBallisticEnvironment
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double TemperatureC = 15.0;
	/** Station pressure at the muzzle, unless bPressureIsSeaLevel. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double PressureHpa = 1013.25;
	/** If true, PressureHpa is sea-level (QNH) pressure and the station pressure is derived from AltitudeM (ISA). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") bool bPressureIsSeaLevel = false;
	/** Muzzle altitude above sea level. Only used when bPressureIsSeaLevel (as in the Godot game, where it is informational). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double AltitudeM = 0.0;
	/** Relative humidity, %. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double HumidityPct = 0.0;
	/** Air velocity, cm/s, world axes. Wind from the left (blowing toward +Y) has Y > 0; a headwind has X < 0. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") FVector WindCmS = FVector::ZeroVector;
	/** If false: no Coriolis and g = 9.80665 (the solver's "latitude unset"). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") bool bUseLatitude = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double LatitudeDeg = 45.0;
	/** Compass bearing of world +X (0 = north, 90 = east). Only used for Coriolis. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double BearingDeg = 0.0;
	/** Overrides g (m/s², magnitude) when true. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") bool bOverrideGravity = false;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double GravityMs2 = 9.80665;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics|Effects") bool bDrag = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics|Effects") bool bWind = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics|Effects") bool bCoriolis = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics|Effects") bool bSpinDrift = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics|Effects") bool bAeroJump = true;
};

/** When the simulation stops. */
USTRUCT(BlueprintType)
struct FBallisticShotLimits
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double MaxTimeS = 8.0;
	/** Measured along world +X from the muzzle. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double MaxDistanceM = 2600.0;
	/** The shot ends when it falls through the horizontal plane Z = GroundZCm (world). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") bool bHasGround = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double GroundZCm = 0.0;
	/** RK4 step; rounded to whole ms and clamped to 1..50 ms. Output samples are always 1 ms apart. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ballistics") double StepS = 0.02;
};

/** A simulated trajectory in world space (cm, cm/s) with its impact and dope summary. */
USTRUCT(BlueprintType)
struct FBallisticShotResult
{
	GENERATED_BODY()

	/** Sample times, s (1 ms apart; the last one is exactly on the termination). */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") TArray<double> TimesS;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") TArray<FVector> PositionsCm;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") TArray<FVector> VelocitiesCmS;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") TArray<double> Mach;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") TArray<double> EnergyJ;

	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FVector MuzzleCm = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") EBallisticEndReason EndReason = EBallisticEndReason::MaxTime;
	/** Last sample (the impact point when EndReason == Ground). */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") FVector ImpactPointCm = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") double ImpactTimeS = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") FVector ImpactVelocityCmS = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") double ImpactSpeedMs = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") double ImpactEnergyJ = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") double ImpactMach = 0.0;
	/** Horizontal distance from the muzzle to the impact along the shot's horizontal heading, m. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Impact") double ImpactRangeM = 0.0;

	/** Impact relative to the bore line (muzzle + direction), at ImpactRangeM. Drop > 0 = below (hold/dial UP). */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Dope") double DropM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Dope") double DropMOA = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Dope") double DropMRAD = 0.0;
	/** Wind > 0 = right of the bore line (hold/dial LEFT). */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Dope") double WindM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Dope") double WindMOA = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Dope") double WindMRAD = 0.0;

	/** Miller gyroscopic stability at the muzzle. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double StabilitySg = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") bool bStable = false;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double GravityMs2 = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double AirDensityKgM3 = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double SpeedOfSoundMs = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double DensityAltitudeM = 0.0;
	/** Litz spin drift at the end point (already included in the positions), cm, world axes. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") FVector SpinDriftCm = FVector::ZeroVector;
	/** Linearised Coriolis/Eötvös displacement at the end point (included in the positions), cm, world axes. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") FVector CoriolisCm = FVector::ZeroVector;
	/** Launch-angle change from aerodynamic jump, rad (+ = right / up in the bore frame). */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double AeroJumpHorizontalRad = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics|Diagnostics") double AeroJumpVerticalRad = 0.0;
};

/** Linear interpolation of a trajectory at a downrange distance (BR::RangeSample). */
USTRUCT(BlueprintType)
struct FBallisticRangeSample
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double TimeS = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FVector PositionCm = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FVector VelocityCmS = FVector::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double SpeedMs = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double Mach = 0.0;
};

/** One row of a zeroed rifle's dope table (BR::DopeRow). NaN fields = range not reached within 20 s. */
USTRUCT(BlueprintType)
struct FBallisticDopeRow
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double RangeM = 0.0;
	/** > 0 = below the line of sight: dial/hold UP. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double DropM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double DropMRAD = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double DropMOA = 0.0;
	/** > 0 = right of the line of sight: dial/hold LEFT. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double WindM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double WindMRAD = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double WindMOA = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double TimeOfFlightS = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double VelocityMs = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double EnergyJ = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double Mach = 0.0;
};

USTRUCT(BlueprintType)
struct FBallisticOpticInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString Name;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double MinMagnification = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double MaxMagnification = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double ClickMRAD = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString Reticle;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") bool bFirstFocalPlane = false;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double TrueFovDegAtMinMag = 0.0;
};

/** A row of BR::kCalibers (guns.gd CALIBERS). */
USTRUCT(BlueprintType)
struct FBallisticCaliberInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FName Id;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString Name;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString BulletName;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double MassKg = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double DiameterM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double LengthM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double BC = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") EBallisticDragModel DragModel = EBallisticDragModel::G1;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double CaseLengthM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double OverallLengthM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double RimDiameterM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double BaseDiameterM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double NeckDiameterM = 0.0;
	/** 0 = straight-walled case. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double ShoulderDiameterM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FName BulletStyle;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double PowderKg = 0.0;
};

/** A row of BR::kGuns (guns.gd GUNS). */
USTRUCT(BlueprintType)
struct FBallisticGunInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FName Id;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString Name;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString ShortName;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FName CaliberId;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FName Mechanism;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double BarrelLengthM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double TwistM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") bool bLeftHandTwist = false;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") int32 MagCapacity = 0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double MassKg = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double SightHeightM = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double ZeroRangeM = 0.0;
	/** False = iron sights; Optic is then default. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") bool bHasOptic = false;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FBallisticOpticInfo Optic;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double MuzzleVelocityMs = 0.0;
	/** Muzzle-velocity change per °C away from 15 °C. */
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double MvTempSensMsPerC = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") double RateLimitS = 0.0;
	UPROPERTY(BlueprintReadOnly, Category = "Ballistics") FString Description;
};
