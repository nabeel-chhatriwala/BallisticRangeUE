// BRPostFx.h -- post-process helpers for gameplay code (RENDER2 agent). Weapons code calls these; nothing here edits Weapon/**.
//
//  ADS depth of field (physically based Diaphragm DOF on the player camera's own PostProcessSettings):
//    every tick while aiming:  UBRPostFx::SetADSFocus(Camera, UBRPostFx::TraceFocusDistance(Camera, 150000.f, this), AdsAlpha);
//    when not aiming:          UBRPostFx::ClearADSFocus(Camera);      (or SetADSFocus(.., 0) -- Amount <= 0 clears)
//    Amount 0..1 sets the blur of the near viewmodel (NearRefCm in front of the lens, default 35 cm) to Amount x 1.1 % of the
//    screen width (~21 px at 1080p) at the current camera FOV; the far target stays sharp, the near gun / arms soften.
//    NOTE: with first-person rendering the viewmodel depth is FirstPersonScale x its distance (0.6 -> ~20 cm): NearRefCm is
//    the depth to calibrate at (the default already accounts for 0.6).
//  Scope capture look (lens / PiP scope SceneCapture): UBRPostFx::ApplyScopeLook(ScopeCapture) copies the level's unbound
//    PostProcessVolume (follows the time of day: call it on ABRTimeOfDay::OnChanged or simply every time the scope is shown)
//    and adds the scope grade (no film grain / CA / vignette / motion blur / DOF; extra local contrast against the long-range haze).
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "BRPostFx.generated.h"

class UCameraComponent;
class USceneCaptureComponent2D;
struct FPostProcessSettings;

UCLASS()
class BALLISTICRANGEUE_API UBRPostFx : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** ADS depth of field on Camera->PostProcessSettings. FocusDistanceCm: distance to keep sharp; Amount 0..1 (0 = off). */
	UFUNCTION(BlueprintCallable, Category = "BR|PostFx")
	static void SetADSFocus(UCameraComponent* Camera, float FocusDistanceCm, float Amount, float NearRefCm = 22.0f);

	/** Removes the ADS DOF overrides from Camera->PostProcessSettings. */
	UFUNCTION(BlueprintCallable, Category = "BR|PostFx")
	static void ClearADSFocus(UCameraComponent* Camera);

	/** Complex line trace along the camera forward vector; returns the hit distance (cm) or MaxDistanceCm. */
	UFUNCTION(BlueprintCallable, Category = "BR|PostFx")
	static float TraceFocusDistance(UCameraComponent* Camera, float MaxDistanceCm = 150000.0f, AActor* IgnoreActor = nullptr);

	/** Scope SceneCapture: level PPV settings (current time of day) + scope grade. */
	UFUNCTION(BlueprintCallable, Category = "BR|PostFx")
	static void ApplyScopeLook(USceneCaptureComponent2D* Capture);

	/** Adds the scope grade to arbitrary settings (used by ApplyScopeLook; also usable for the full-screen scope camera). */
	static void AddScopeGrade(FPostProcessSettings& S);
};
