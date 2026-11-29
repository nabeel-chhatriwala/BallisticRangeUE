// BRPostFx.cpp -- see BRPostFx.h (RENDER2 agent).
#include "Lighting/BRPostFx.h"

#include "Camera/CameraComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"

void UBRPostFx::SetADSFocus(UCameraComponent* Camera, float FocusDistanceCm, float Amount, float NearRefCm)
{
	if (!Camera) { return; }
	if (Amount <= 0.001f) { ClearADSFocus(Camera); return; }
	FPostProcessSettings& S = Camera->PostProcessSettings;
	const float SensorMm = 24.576f;
	const float HFov = FMath::Clamp(Camera->FieldOfView, 0.5f, 170.0f);
	const float F = SensorMm * 0.5f / FMath::Tan(FMath::DegreesToRadians(HFov) * 0.5f);   // focal length (mm)
	const float Smm = FMath::Max(FocusDistanceCm, 50.0f) * 10.0f;                           // focus distance (mm)
	const float Dmm = FMath::Max(NearRefCm, 1.0f) * 10.0f;                                  // calibration depth (mm)
	const float CocMm = FMath::Clamp(Amount, 0.0f, 1.0f) * 0.011f * SensorMm;              // wanted CoC diameter on the sensor
	// thin lens: CoC = (F^2 / N) * |S - D| / (D * (S - F))  ->  N
	const float N = F * F * FMath::Abs(Smm - Dmm) / FMath::Max(Dmm * (Smm - F) * CocMm, 1e-3f);
	S.bOverride_DepthOfFieldFocalDistance = true;
	S.DepthOfFieldFocalDistance = FocusDistanceCm;
	S.bOverride_DepthOfFieldFstop = true;
	S.DepthOfFieldFstop = FMath::Clamp(N, 1.0f, 32.0f);
	S.bOverride_DepthOfFieldMinFstop = true;
	S.DepthOfFieldMinFstop = 1.0f;
	S.bOverride_DepthOfFieldSensorWidth = true;
	S.DepthOfFieldSensorWidth = SensorMm;
	S.bOverride_DepthOfFieldBladeCount = true;
	S.DepthOfFieldBladeCount = 7;
	Camera->PostProcessBlendWeight = 1.0f;
}

void UBRPostFx::ClearADSFocus(UCameraComponent* Camera)
{
	if (!Camera) { return; }
	FPostProcessSettings& S = Camera->PostProcessSettings;
	S.bOverride_DepthOfFieldFocalDistance = false;
	S.bOverride_DepthOfFieldFstop = false;
	S.bOverride_DepthOfFieldMinFstop = false;
	S.bOverride_DepthOfFieldSensorWidth = false;
	S.bOverride_DepthOfFieldBladeCount = false;
	S.DepthOfFieldFocalDistance = 0.0f;
}

float UBRPostFx::TraceFocusDistance(UCameraComponent* Camera, float MaxDistanceCm, AActor* IgnoreActor)
{
	if (!Camera || !Camera->GetWorld()) { return MaxDistanceCm; }
	const FVector A = Camera->GetComponentLocation();
	const FVector B = A + Camera->GetForwardVector() * MaxDistanceCm;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFocusTrace), true);
	Q.AddIgnoredActor(Camera->GetOwner());
	if (IgnoreActor) { Q.AddIgnoredActor(IgnoreActor); }
	FHitResult H;
	if (Camera->GetWorld()->LineTraceSingleByChannel(H, A, B, ECC_Visibility, Q))
	{
		return FMath::Max(H.Distance, 50.0f);
	}
	return MaxDistanceCm;
}

void UBRPostFx::AddScopeGrade(FPostProcessSettings& S)
{
	// long sight lines through ~1 km of haze lose contrast: lift micro / local contrast instead of removing the haze
	S.bOverride_LocalExposureDetailStrength = true; S.LocalExposureDetailStrength = 1.35f;
	S.bOverride_ColorContrast = true; S.ColorContrast = FVector4(1.08f, 1.08f, 1.08f, 1.0f);
	S.bOverride_Sharpen = true; S.Sharpen = 0.6f;
	S.bOverride_FilmGrainIntensity = true; S.FilmGrainIntensity = 0.0f;
	S.bOverride_SceneFringeIntensity = true; S.SceneFringeIntensity = 0.0f;
	S.bOverride_VignetteIntensity = true; S.VignetteIntensity = 0.0f;
	S.bOverride_MotionBlurAmount = true; S.MotionBlurAmount = 0.0f;
	S.bOverride_DepthOfFieldFocalDistance = true; S.DepthOfFieldFocalDistance = 0.0f;
	S.bOverride_LensFlareIntensity = true; S.LensFlareIntensity = 0.0f;
}

void UBRPostFx::ApplyScopeLook(USceneCaptureComponent2D* Capture)
{
	if (!Capture || !Capture->GetWorld()) { return; }
	for (TActorIterator<APostProcessVolume> It(Capture->GetWorld()); It; ++It)
	{
		if (It->bUnbound && It->bEnabled)
		{
			Capture->PostProcessSettings = It->Settings;
			Capture->PostProcessBlendWeight = 1.0f;
			break;
		}
	}
	AddScopeGrade(Capture->PostProcessSettings);
}
