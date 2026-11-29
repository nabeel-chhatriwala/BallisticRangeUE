// BRAmmo.h — ARMORY wave 6: the ammunition table. Each cartridge id is the SAME id as in Config/BRData/Human/cartridges.json
// (WOUND's terminal-ballistics data), so the choice made in the loadout reaches the solver (mass, diameter, BC, drag
// model, muzzle velocity by barrel length) AND the wound model (FBRShotRequest::AmmoId -> FBRDestHit::AmmoId).
// The gun's own table row (BR::kGuns) stays the reference: the gun's DEFAULT cartridge reproduces it exactly, so the
// solver parity tests (BallisticRange.*) and every old script behave as before.
#pragma once

#include "CoreMinimal.h"
#include "BallisticsTypes.h"

/** One loadable cartridge. Data + sources are in BRAmmo.cpp (published values, source in a comment per row). */
struct FBRAmmoDef
{
	FName Id;                  // "556_m193" (cartridges.json id)
	FName CaliberId;           // BR::Caliber id: "9x19" | "556" | "308" | "50bmg"
	FString Name;              // "5.56x45 M193 55 gr FMJ"
	FString ShortName;         // "M193 55 gr"
	FString Description;       // one line for the loadout screen
	double MassKg = 0.0;
	double DiameterM = 0.0;
	double LengthM = 0.0;
	double BC = 0.0;
	EBallisticDragModel Drag = EBallisticDragModel::G1;
	/** Muzzle velocity from the reference barrel; MvSlopeMsPerM = change per metre of barrel length. */
	double MvRefMs = 0.0, RefBarrelM = 0.0, MvSlopeMsPerM = 0.0;
};

namespace BRAmmo
{
const TArray<FBRAmmoDef>& All();
const FBRAmmoDef* Find(FName Id);
/** The cartridge a gun fires when nothing is chosen (the BR::kGuns row). */
FName DefaultFor(FName GunId);
/** Cartridges that fit the gun's calibre, default first. */
TArray<FName> ForGun(FName GunId);
/** The gun's projectile loaded with AmmoId (None / unknown / the gun's default = exactly MakeGunProjectile). The muzzle
 *  velocity is the cartridge's at this gun's barrel length plus the same temperature correction MakeGunProjectile applies. */
bool MakeProjectile(FName GunId, FName AmmoId, double TemperatureC, FBallisticProjectile& Out);
/** Bullet mass / diameter (kg, m) actually fired: the cartridge's, else the gun's calibre row. */
bool BulletDims(FName GunId, FName AmmoId, double& MassKg, double& DiameterM);
/** Muzzle velocity at 15 C of this gun with this ammo (m/s). */
double MuzzleVelocity(FName GunId, FName AmmoId);
}
