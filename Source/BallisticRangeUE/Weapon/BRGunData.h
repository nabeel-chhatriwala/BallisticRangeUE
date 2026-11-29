// BRGunData.h — ARMORY wave 6: the gun catalogue read from Config/BRData/Guns/*.json (optics, ammo, zero ranges, handling).
// Ballistic constants (barrel, twist, MV, magazine, sight height) are NOT here: they come from BallisticCore's gun table by id.
#pragma once

#include "CoreMinimal.h"

enum class EBROpticKind : uint8 { Iron, RedDot, Scope };

/** One sight / optic a gun can carry. */
struct FBROpticDef
{
	FName Id = "iron";
	FString Name = TEXT("Iron sights");
	EBROpticKind Kind = EBROpticKind::Iron;
	/** Scope: keep the gun's own scope meshes (FBRGunDef::ScopeDir) and draw the lens view. */
	bool bUseGunScope = false;
	float MagMin = 1.0f, MagMax = 1.0f, MagStart = 1.0f;
	float ClickMrad = 0.1f;
	float TrueFovDegAtMin = 0.0f;
	/** 0 = the long-range mrad tree (M_BR_ScopeLens Reticle 0), 1 = the LPVO reticle. */
	int32 Reticle = 0;
	bool bFfp = true;
	/** SFP: the magnification at which the reticle subtensions are true (0 = the minimum). */
	float RefMag = 0.0f;
	/** Sight height over the bore (m); < 0 = the gun's own. Matters for near zeros. */
	float SightHeightM = -1.0f;
	/** Gun-space eye anchor override (Godot gun space mm); bHasEye false = the gun's. */
	bool bHasEye = false;
	FVector EyeMm = FVector::ZeroVector;
	/** Red dot: dot diameter in MOA. */
	float DotMoa = 2.0f;
};

/** One catalogue entry. */
struct FBRGunData
{
	FName Id;
	FString Name, Calibre, Description, Trigger, FireModes;
	float RecoilMech = 1.0f;          // muzzle-rise multiplier over free recoil
	float TacticalReloadRate = 1.3f;  // reload animation speed-up when the chamber is still loaded (mag swap only)
	TArray<FBROpticDef> Optics;       // first = default
	TArray<FName> Ammo;               // first = default
	TArray<int32> ZeroRangesM;        // first = default
	int32 DefaultZeroM = 0;
};

namespace BRGunData
{
/** Every gun with a JSON file, in the fixed menu order p17, ar15, m700, m82 then any other (alphabetical). Hot reloads on file change. */
const TArray<FBRGunData>& All();
const FBRGunData* Find(FName Id);
const FBROpticDef* FindOptic(FName GunId, FName OpticId);
/** The optic that fits (OpticId, else the gun's first). */
const FBROpticDef& OpticOrDefault(FName GunId, FName OpticId);
/** Free-recoil velocity of the gun (m/s) with a cartridge: (m_bullet v + 1.5 m_powder v) / m_gun, brake factored by the caller. */
float RecoilVelocityMs(FName GunId, FName AmmoId);
}
