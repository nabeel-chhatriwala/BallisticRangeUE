// BRWeaponTestLibrary.h — headless checks of the player weapons (weapons agent), callable from Python
// (unreal.BRWeaponTestLibrary.*) in the editor world: fire zeroed test shots through the full trajectory + trace
// pipeline, build a posed viewmodel in front of a camera for offscreen stills, bind / poke the range targets.
// Scripts: C:\Users\confido_employee\ue_scripts\weapons\test_*.py
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "BRWeaponTestLibrary.generated.h"

UCLASS()
class BALLISTICRANGEUE_API UBRWeaponTestLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Fires GunId from an eye (camera) at EyeCm looking along Aim, with the gun at full ADS (muzzle placed from the gun's
	 * eye anchor), zeroed, no dispersion, wind as in the game unless bNoWind. Traces the whole flight immediately.
	 * @return the shot card as text ("" if the gun is unknown).
	 */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static FString TestShot(UObject* WorldContextObject, FName GunId, FVector EyeCm, FRotator Aim, bool bNoWind, float ElevMrad);

	/** Elevation (mrad, dial UP) for RangeM in the game's current atmosphere, gun zeroed as in game (solver dope table). */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static float DopeMrad(UObject* WorldContextObject, FName GunId, float RangeM);

	/** Aim (rotator) from an eye to a world point. */
	UFUNCTION(BlueprintPure, Category = "BR Weapons|Test")
	static FRotator AimAt(FVector EyeCm, FVector TargetCm);

	/** Spawns an actor holding a posed viewmodel of GunId in front of the camera (Ads 0 = hip, 1 = ADS). */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static AActor* SpawnViewmodelPreview(UObject* WorldContextObject, FName GunId, FVector CamLoc, FRotator CamRot, float Ads,
	                                     float FireAgeS = -1.0f, bool bArms = true);

	/**
	 * Round 2: as SpawnViewmodelPreview, plus ReloadT >= 0 (pose at that time of the reload sequence), CycleT >= 0 (bolt /
	 * slide cycle time) and bMuzzleFx (fires the muzzle FX + brass through UBRFxSubsystem, flash held for the still).
	 */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static AActor* SpawnViewmodelPreviewEx(UObject* WorldContextObject, FName GunId, FVector CamLoc, FRotator CamRot, float Ads, float FireAgeS,
	                                       bool bArms, float ReloadT, float CycleT, bool bMuzzleFx);

	/** Impact FX by surface (0 dirt 1 grass 2 gravel 3 wood 4 concrete 5 steel 6 paper), simulated StepS seconds. */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static FString TestImpact(UObject* WorldContextObject, int32 Surface, FVector Pos, FVector Normal, FVector Dir, float DistM, float EnergyJ, float StepS);

	/** Ejects Count cases of GunId at Pos with Vel (cm/s) and simulates StepS seconds. */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static FString TestBrass(UObject* WorldContextObject, FName GunId, FVector Pos, FVector Vel, int32 Count, float StepS);

	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static void FxClear(UObject* WorldContextObject);

	/** One line per range target with its bound plate actor. */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static FString DescribeTargets(UObject* WorldContextObject);

	/** Hits target #Index at its centre with a bullet of EnergyJ / DiameterM and integrates the swing for Seconds. */
	UFUNCTION(BlueprintCallable, Category = "BR Weapons|Test", meta = (WorldContext = "WorldContextObject"))
	static FString PokeTarget(UObject* WorldContextObject, int32 Index, float EnergyJ, float DiameterM, float Seconds);

	/** Muzzle world position of a gun held at ADS by a camera (for tests). */
	UFUNCTION(BlueprintPure, Category = "BR Weapons|Test")
	static FVector AdsMuzzle(FName GunId, FVector CamLoc, FRotator CamRot);
};
