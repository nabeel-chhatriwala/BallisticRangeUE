// BallisticsSubsystem.h — Blueprint/C++ front end to the engine-independent solver in Source/BallisticCore.
//
// Everything here is in Unreal units and axes (cm, cm/s, X downrange, Y right, Z up); see BallisticsTypes.h for the
// conventions and BallisticsCoordinates.h for the (only) conversion to the solver's frame.
// All functions are reentrant and do not touch UObjects other than their arguments, so the C++ entry points may be
// called from worker threads (UE::Tasks) as well.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "BallisticsTypes.h"
#include "BallisticsSubsystem.generated.h"

/** World-space wind field for C++ callers: air velocity (cm/s) at a world position (cm) and time since the shot (s). */
using FBallisticWindField = TFunction<FVector(const FVector& PosCm, double TimeS)>;

UCLASS()
class BALLISTICRANGEUE_API UBallisticsSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	// ─── Shots ───────────────────────────────────────────────────────────────────────────────────────────────────
	/**
	 * Simulates a shot from one of the built-in guns with its standard load. The muzzle velocity is corrected for
	 * Environment.TemperatureC (Gun.MvTempSensMsPerC per °C away from 15 °C), as in the Godot game.
	 * @param Direction  bore direction, world axes (need not be normalised).
	 * @return false if GunId is unknown.
	 */
	UFUNCTION(BlueprintCallable, Category = "Ballistics", meta = (AutoCreateRefTerm = "Environment,Limits"))
	bool SimulateGunShot(FName GunId, FVector MuzzleCm, FVector Direction, const FBallisticEnvironment& Environment,
	                     const FBallisticShotLimits& Limits, FBallisticShotResult& Result);

	/** Simulates a shot with an explicit projectile. */
	UFUNCTION(BlueprintCallable, Category = "Ballistics", meta = (AutoCreateRefTerm = "Environment,Limits"))
	FBallisticShotResult SimulateProjectileShot(const FBallisticProjectile& Projectile, FVector MuzzleCm, FVector Direction,
	                                            const FBallisticEnvironment& Environment, const FBallisticShotLimits& Limits);

	/** C++ only: as SimulateProjectileShot, with a wind field that replaces Environment.WindCmS. */
	FBallisticShotResult SimulateProjectileShotInWindField(const FBallisticProjectile& Projectile, FVector MuzzleCm,
	                                                       FVector Direction, const FBallisticEnvironment& Environment,
	                                                       const FBallisticShotLimits& Limits,
	                                                       const FBallisticWindField& WindField);

	/** Linear interpolation of a trajectory at RangeM metres downrange (world +X from the muzzle). */
	UFUNCTION(BlueprintPure, Category = "Ballistics")
	static bool SampleAtRange(const FBallisticShotResult& Shot, double RangeM, FBallisticRangeSample& Sample);

	// ─── Zero and dope ───────────────────────────────────────────────────────────────────────────────────────────
	/**
	 * Bore elevation (rad above the horizontal line of sight) that zeroes the gun in this environment. Wind, Coriolis,
	 * spin drift and jump are ignored while zeroing. ZeroRangeM <= 0 / SightHeightM < 0 → the gun's own values.
	 */
	UFUNCTION(BlueprintCallable, Category = "Ballistics", meta = (AutoCreateRefTerm = "Environment"))
	bool SolveGunZeroAngle(FName GunId, const FBallisticEnvironment& Environment, double& ElevationRad,
	                       double ZeroRangeM = 0.0, double SightHeightM = -1.0);

	UFUNCTION(BlueprintCallable, Category = "Ballistics", meta = (AutoCreateRefTerm = "Environment"))
	double SolveProjectileZeroAngle(const FBallisticProjectile& Projectile, const FBallisticEnvironment& Environment,
	                                double ZeroRangeM, double SightHeightM);

	/**
	 * Dope table (drop/wind in m, MRAD and true MOA) for the gun zeroed at ZeroRangeM in this environment.
	 * Rows follow the order of RangesM. ZeroRangeM <= 0 / SightHeightM < 0 → the gun's own values.
	 */
	UFUNCTION(BlueprintCallable, Category = "Ballistics", meta = (AutoCreateRefTerm = "Environment"))
	bool GunDopeTable(FName GunId, const FBallisticEnvironment& Environment, const TArray<double>& RangesM,
	                  TArray<FBallisticDopeRow>& Rows, double ZeroRangeM = 0.0, double SightHeightM = -1.0);

	UFUNCTION(BlueprintCallable, Category = "Ballistics", meta = (AutoCreateRefTerm = "Environment"))
	TArray<FBallisticDopeRow> ProjectileDopeTable(const FBallisticProjectile& Projectile, const FBallisticEnvironment& Environment,
	                                              const TArray<double>& RangesM, double ZeroRangeM, double SightHeightM);

	/** C++ only: as ProjectileDopeTable with a wind field, evaluated in a frame where the bore is at the world origin
	 *  and the line of sight runs along +X at Z = SightHeightM·100. */
	TArray<FBallisticDopeRow> ProjectileDopeTableInWindField(const FBallisticProjectile& Projectile,
	                                                         const FBallisticEnvironment& Environment,
	                                                         const TArray<double>& RangesM, double ZeroRangeM,
	                                                         double SightHeightM, const FBallisticWindField& WindField);

	// ─── Gun and caliber tables (BR::kGuns / BR::kCalibers, from guns.gd) ────────────────────────────────────────────
	UFUNCTION(BlueprintPure, Category = "Ballistics|Data")
	static TArray<FName> GetGunIds();

	UFUNCTION(BlueprintPure, Category = "Ballistics|Data")
	static TArray<FBallisticGunInfo> GetAllGuns();

	UFUNCTION(BlueprintPure, Category = "Ballistics|Data")
	static bool FindGun(FName GunId, FBallisticGunInfo& Gun);

	UFUNCTION(BlueprintPure, Category = "Ballistics|Data")
	static TArray<FBallisticCaliberInfo> GetAllCalibers();

	UFUNCTION(BlueprintPure, Category = "Ballistics|Data")
	static bool FindCaliber(FName CaliberId, FBallisticCaliberInfo& Caliber);

	/** The gun's standard load; muzzle velocity corrected to TemperatureC (pass 15 for the nominal value). */
	UFUNCTION(BlueprintPure, Category = "Ballistics|Data")
	static bool MakeGunProjectile(FName GunId, double TemperatureC, FBallisticProjectile& Projectile);

	// ─── Helpers ─────────────────────────────────────────────────────────────────────────────────────────────────
	/** World wind (cm/s) from speed and the clock direction it blows from: 0 = headwind, 90 = from the right. */
	UFUNCTION(BlueprintPure, Category = "Ballistics")
	static FVector MakeWindFromDirection(double SpeedMs, double FromDeg);
};
