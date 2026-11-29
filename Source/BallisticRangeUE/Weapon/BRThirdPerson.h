// BRThirdPerson.h — W7 TPS: third-person mode as a player extension (BRCharacterExtension.h, priority 50, body.json
// "extensions": ["BRThirdPersonComponent"]).
//
//  * F5 toggles first / third person, B swaps the shoulder (own key binding), br.tps.Toggle / Shoulder / Status.
//  * While in third person OwnsCamera() is true: the character keeps its first-person Camera inactive (it still computes
//    the eye, which carries the body's gun and hands) and THIS component's spring arm + camera (collision, lag, over the
//    right shoulder) is the view. The body is switched from the first-person world-space representation to a normal world
//    mesh (visible to the owner), and so are the third-person gun twins.
//  * Aim: the shot leaves the body's muzzle and passes through the point under the crosshair (trace from the camera, from
//    the camera ray's closest point to the player outward): GetShotOverride() (ARMORY's Fire() reads it). The body's gun is
//    rotated toward that point (a correction applied to the gun root and to the hand targets) so what is drawn is what flies.
//  * RMB (ADS, left to the character) pulls the camera in over the shoulder; for a magnifying optic the camera is handed
//    back to the first-person scope view at the end of the aim (OwnsCamera() false) and returns when the aim is released.
//  * Knobs: Config/BRData/thirdperson.json (hot-reloaded).
#pragma once

#include "CoreMinimal.h"
#include "Weapon/BRCharacterExtension.h"
#include "BRThirdPerson.generated.h"

class USpringArmComponent;
class UCameraComponent;
class ABRWeaponCharacter;
class UBRBodyComponent;
class UCanvas;
class APlayerController;
struct FBRShotOutcome;

UCLASS(ClassGroup = (BallisticRange))
class BALLISTICRANGEUE_API UBRThirdPersonComponent : public UBRCharacterExtension
{
	GENERATED_BODY()

public:
	UBRThirdPersonComponent();

	virtual int32 GetExtPriority() const override { return 50; }
	virtual bool HandleKey(const FKey& Key, bool bPressed) override;
	virtual bool OwnsCamera() const override;
	virtual bool GetShotOverride(FVector& OutMuzzleCm, FVector& OutTargetCm) const override;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisFn) override;

	void SetThirdPerson(bool bOn);
	void Toggle() { SetThirdPerson(!bTps); }
	bool IsThirdPerson() const { return bTps; }
	void SwapShoulder();
	FString Status() const;

	/** Test hooks (br.tps.*). */
	void LogShotOffsets(bool bOn) { bLogOffsets = bOn; }
	/** The point under the crosshair (world, cm) and its distance from the camera, valid after a tick in third person. */
	FVector GetAimPoint() const { return AimPoint; }
	/** Foot slide meter (br.tps.FootSlide): starts / reports the stance-foot world speed over the next Seconds. */
	void StartFootMeter(float Seconds);
	/** br.tps.Perf: average frame / game thread / render thread ms over the next Seconds. */
	void StartPerf(float Seconds);

private:
	struct FCfg
	{
		float HipVFov = 66.0f, AdsVFov = 52.0f;
		float HipArm = 190.0f, AdsArm = 90.0f;
		float HipShoulder = 52.0f, AdsShoulder = 34.0f;
		float HipUp = 14.0f, AdsUp = 8.0f;
		float LagSpeed = 16.0f;
		float Probe = 12.0f;
		float HideHeadCm = 42.0f;
		float HandoffIn = 0.97f, HandoffOut = 0.90f;
		float MaxGunCorrDeg = 28.0f;
		float GunCorrRate = 14.0f;
		float MinTargetCm = 150.0f, FarCm = 30000.0f;
		float SwapRate = 7.0f;
		bool bRightDefault = true;
		bool bCrosshairAds = true;
		bool bCrosshairDot = false;
		float CrosshairAlpha = 0.85f;
		FString ToggleKey = TEXT("F5"), ShoulderKey = TEXT("B");
	};
	void LoadCfg();
	ABRWeaponCharacter* Char() const;
	void EnsureComponents();
	void BindShoulderKey();
	void ApplyRenderMode(bool bThird);
	void UpdateCamera(float Dt);
	void UpdateGun(float Dt);
	bool TraceAim(FVector& OutTarget, float& OutDist) const;
	void DrawCrosshair(UCanvas* Canvas, APlayerController* PC);
	void OnShotFinished(const FBRShotOutcome& Out);
	void OnShoulderKey();
	void UpdateFootMeter(float Dt);

	FCfg Cfg;
	FDateTime CfgStamp;
	float CfgPoll = 0.0f;
	bool bTps = false;
	bool bRight = true;
	float Side = 1.0f;                  // smoothed shoulder: +1 right .. -1 left
	mutable bool bHandoff = false;      // scope view of a magnifying optic has the camera
	bool bRenderThird = false;          // current render mode applied to the body / twins
	bool bKeyBound = false;
	bool bHeadHidden = false;
	bool bMeleeShown = false;
	bool bLogOffsets = true;
	int32 TwinCount = -1;
	float TwinScan = 0.0f;
	float Alpha = 0.0f;                 // third-person camera blend 0..1 (for the HUD)
	FVector AimPoint = FVector::ZeroVector;
	float AimDist = 0.0f;
	FVector LastMuzzle = FVector::ZeroVector, LastTarget = FVector::ZeroVector, LastShotMuzzle = FVector::ZeroVector;
	float LastShotAds = 0.0f;
	float FootRestH = 8.0f, FootVelAcc = 0.0f;
	float PerfT = -1.0f;
	int32 PerfN = 0;
	double PerfFrame = 0, PerfGt = 0, PerfRt = 0, PerfMaxFrame = 0;
	FQuat GunCorr = FQuat::Identity;
	float CamDist = 0.0f;

	// foot meter
	float FootMeterT = -1.0f;
	TArray<float> FootSpeeds;
	float FootVelRef = 0.0f;
	FVector FootPrev[2] = {FVector::ZeroVector, FVector::ZeroVector};
	bool bFootPrev = false;

	UPROPERTY(Transient) TObjectPtr<USpringArmComponent> Arm;
	UPROPERTY(Transient) TObjectPtr<UCameraComponent> Cam;
	UPROPERTY(Transient) TObjectPtr<UBRBodyComponent> BodyC;
	UPROPERTY(Transient) TArray<TObjectPtr<UPrimitiveComponent>> Twins;   // the third-person gun twins (VMS_*)
	FDelegateHandle DrawHandle, ShotHandle;
};
