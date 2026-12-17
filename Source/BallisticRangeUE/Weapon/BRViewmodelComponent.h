// BRViewmodelComponent.h — first-person gun presentation (weapons agent). Port of anim/viewmodel_rig.gd (hip <-> ADS
// path about the gun's eye anchor, breathing / walk bob / sprint / look + move inertia, visual recoil springs, camera
// punch) plus the gun's moving parts and the hand choreography.
//
// Round 2 (AAA pass):
//  - per-gun timed RELOAD SEQUENCES (procedural keyframes): gun tilt, mag release / withdraw along the well axis, mag
//    dropped, new mag from the belt, insert + seat + palm tap, then slide rack (p17) / charging handle (AR-15) /
//    bolt cycle with the right hand (m700) / charging knob (M82), each with its foley at the mechanical moment;
//  - m700: the right hand leaves the grip and works the bolt after every shot (lift, back, eject, forward, down);
//  - hand targets (palm frames + finger presets + trigger press) for UBRArmsComponent every frame;
//  - brass ejection (from the visible ejection port) and the muzzle FX through UBRFxSubsystem.
//
// Attach to the camera at identity. All of the gun's part meshes are FirstPerson primitives (UE first-person rendering:
// the owner camera draws them through FirstPersonFieldOfView, see GetViewmodelVFov) — the components' world transforms
// stay physically true, so the muzzle anchor is the real muzzle (game.gd fires from it).
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "Weapon/BRWeaponTypes.h"
#include "BRViewmodelComponent.generated.h"

class UStaticMeshComponent;
class UMaterialInterface;

UCLASS(ClassGroup = (BallisticRange), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRViewmodelComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UBRViewmodelComponent();

	struct FInputs
	{
		float Dt = 0.0f;
		bool bWantAds = false;
		bool bSprint = false;
		bool bCrouch = false;
		bool bRested = false;
		bool bOnFloor = true;
		FVector2D MoveLocal = FVector2D::ZeroVector;   // m/s, x right, y forward
		float VelZ = 0.0f;                              // m/s
		FVector2D LookDelta = FVector2D::ZeroVector;    // rad this frame: x = turn right, y = look up
		bool bHoldBreath = false;
		bool bTriggerHeld = false;
		bool bEmpty = false;
		bool bHandsBusy = false;
		FVector OwnerVelocityCmS = FVector::ZeroVector; // world, for the brass
	};

	/** Builds the part meshes of a gun (replaces the previous one). Returns false if no mesh could be loaded. */
	UFUNCTION(BlueprintCallable, Category = "Viewmodel")
	bool SetGun(FName GunId);

	const FBRGunDef* GetGun() const { return Gun; }
	FName GetGunId() const { return Gun ? Gun->Id : NAME_None; }

	void UpdatePose(const FInputs& In);

	/** Visual recoil (viewmodel_rig.gd kick) + action cycle + muzzle FX + brass. */
	void Fire(float Strength = 1.0f);

	/** Starts a reload sequence. */
	void StartReload(float Rate = 1.0f, bool bEmpty = true);
	bool IsReloading() const { return ReloadT >= 0.0f; }
	bool IsCycling() const { return BoltT >= 0.0f; }
	/** True for one call after a reload completed. */
	bool ConsumeReloadDone();
	/** Seconds into the current reload (-1 = none) and its length. */
	float GetReloadTime() const { return ReloadT; }
	float GetReloadLength() const;

	/** Eased ADS amount 0..1 (rig _ads_e). */
	UFUNCTION(BlueprintPure, Category = "Viewmodel")
	float GetAds() const { return AdsE; }

	/** Viewmodel vertical FOV for this frame: VM.fov at the hip, blends to the world FOV at full ADS. */
	float GetViewmodelVFov(float WorldVFov) const;
	/** Round 4: hip viewmodel vertical FOV of the current gun (framing table + br.vm.FovOfs); offscreen stills use it. */
	UFUNCTION(BlueprintPure, Category = "Viewmodel")
	float GetHipVFovDeg() const { return Gun ? BRWeapon::GetFraming(*Gun).VmFovDeg : 46.0f; }

	/** Camera presentation layers (never the aim): roll deg, FOV punch deg, camera-local shake offset cm, pitch kick deg. */
	float GetCamRollDeg() const;
	float GetFovPunchDeg() const { return FovP; }
	FVector GetShakeOffsetCm() const;
	FRotator GetShakeRot() const;

	/** True muzzle (world). */
	UFUNCTION(BlueprintPure, Category = "Viewmodel")
	FVector GetMuzzleWorld() const;
	FVector GetMuzzleDirWorld() const;
	/** Gun root relative to the camera (this component sits on the camera at identity). */
	FTransform GetGunRootInCamera() const;
	/** Eye anchor (world) — on the camera at full ADS. */
	FVector GetEyeWorld() const;
	/** Where a true world point near the gun appears on screen, as a world point (first-person FOV / depth scale). */
	FVector VisibleFromTrue(const FVector& TrueWorld) const;

	/** Ocular lens of the optic (true world centre, radius cm). False for iron sights. */
	bool GetOcular(FVector& OutCenter, float& OutRadiusCm) const;

	/** Hand targets (camera space) for the arms this frame. */
	void GetHandTargets(FBRHandTarget& OutRight, FBRHandTarget& OutLeft) const;
	/** Round 3: home palm frames in camera space for the current gun pose: 0 = right grip, 1 = left support (hip), 2 = left
	 *  ADS support (false if the gun has none). */
	bool GetHomePalmCam(int32 Which, FTransform& Out) const;
	/** W2 BODY: palm-contact corrections of the home holds (0 grip, 1 hip support, 2 ADS support), camera-space offsets
	 *  measured at the current gun pose (stored in gun-root space). */
	void ClearHomeCorrections() { HomeCorr[0] = HomeCorr[1] = HomeCorr[2] = FVector::ZeroVector; }
	void SetHomeCorrection(int32 Which, const FVector& OffsetCam);
	/** Round 3: the gun's visible part meshes (finger closure probes). */
	void GetPartComponents(TArray<class UPrimitiveComponent*>& Out) const;

	/** Hides the first-person gun (full-screen scope view). The third-person (shadow) gun stays. */
	void SetGunHidden(bool bHidden);

	// ─── W2 BODY: third-person gun (world-space representation twins, carried by the full body) ──────────────────────
	/** Third-person gun root in CAMERA space this frame (FBRBodyStance: shouldered low ready, eye anchor at full ADS). */
	FTransform GetGun3PInCamera() const { return Gun3PCam; }
	/** Places the third-person gun (world transform of its root); moving parts follow the first-person ones. */
	void SetThirdPersonGun(const FTransform& RootWorld);
	/** Debug views: hide / show the third-person gun. */
	void SetThirdPersonHidden(bool bHidden);
	/** A camera-space palm frame of the first-person gun expressed relative to its gun root (re-target onto another gun). */
	FTransform PalmInGunRoot(const FTransform& PalmCam) const { return PalmCam.GetRelativeTransform(GetGunRootInCamera()); }

	/** Debug / offscreen tests: jump the ADS state and the springs to rest. */
	UFUNCTION(BlueprintCallable, Category = "Viewmodel")
	void SetAdsImmediate(float Ads);

	/** Offscreen tests: scene captures ignore FirstPerson primitives' FOV; turn first-person rendering off. */
	UFUNCTION(BlueprintCallable, Category = "Viewmodel")
	void SetFirstPersonRendering(bool bOn);

	/** Offscreen tests: run the reload to time T (s) immediately (no sounds / FX). */
	UFUNCTION(BlueprintCallable, Category = "Viewmodel")
	void DebugReloadAt(float T);
	/** Offscreen tests: run the bolt / slide cycle to time T (s). */
	UFUNCTION(BlueprintCallable, Category = "Viewmodel")
	void DebugCycleAt(float T);

	/** Camera (world-FOV) data needed to place FX at the visible gun. Set by the character. */
	void SetRenderFovs(float WorldHFovDeg, float FirstPersonHFovDeg, float FirstPersonScale);

	/** Mute sounds / FX (offscreen stills). */
	bool bQuiet = false;

private:
	void ClearGun();
	USceneComponent* MakeRoot(USceneComponent* Parent, const FName& Name, const FTransform& Rel);
	UStaticMeshComponent* AddPart(UStaticMesh* Mesh, USceneComponent* Parent, const FVector& RelLoc, bool bFirstPersonPart = true, bool bTwin = true);
	UMaterialInterface* GunMaterial(UMaterialInterface* Source);
	void UpdateMotion(const FInputs& In);
	void ProceduralOffsets(const FInputs& In, FVector& Pos, FVector& Rot, const FBRBodyStance* Body3P = nullptr) const;
	void UpdateActions(float Dt);
	void EvalReload(float Tr, float Dt, bool bEvents);
	void EvalBolt(float Tb, bool bEvents);
	void ApplyParts();
	void Jolt(const FVector& Vel, const FVector& RotVel);
	void Event(int32 Bit, float At, float Now, TFunctionRef<void()> Fn, bool bEvents);
	void Foley(const TCHAR* Name, float Vol = 1.0f);
	void EjectCase(bool bLive);
	void MuzzleFx();
	FTransform PalmInRoot(int32 Anchor) const;
	FTransform HipSupportFrame() const;
	FTransform RootToCam(const FTransform& InRoot) const;

	const FBRGunDef* Gun = nullptr;

	UPROPERTY(Transient) TObjectPtr<USceneComponent> GunRoot;
	UPROPERTY(Transient) TObjectPtr<USceneComponent> SlideRoot;
	UPROPERTY(Transient) TObjectPtr<USceneComponent> BoltRotRoot;
	UPROPERTY(Transient) TObjectPtr<USceneComponent> MagRoot;
	UPROPERTY(Transient) TObjectPtr<USceneComponent> ChargeRoot;
	UPROPERTY(Transient) TArray<TObjectPtr<USceneComponent>> ExtraRoots;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> Parts;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> MagParts;
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> OcularPart;
	/** World-space shadow twins of the first-person parts (owner-no-see, cast the gun's shadow onto the bench / ground). */
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> ShadowParts;
	TMap<UStaticMeshComponent*, UStaticMeshComponent*> ShadowTwinOf;
	// W2 BODY: mirror of the part roots for the third-person twins (GunRoot3P sits on the owner's root, placed per frame)
	UPROPERTY(Transient) TObjectPtr<USceneComponent> GunRoot3P;
	UPROPERTY(Transient) TArray<TObjectPtr<USceneComponent>> Roots3P;
	TMap<USceneComponent*, USceneComponent*> Root3POf;   // first-person root -> third-person mirror
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> MagTwins;
	FTransform Gun3PCam = FTransform::Identity;
	FVector HomeCorr[3] = {FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector};
	bool bHidden3P = false;
	UPROPERTY(Transient) TMap<FString, TObjectPtr<UMaterialInterface>> MaterialCache;

	FVector MuzzleLocal = FVector::ZeroVector;
	FVector FlashLocal = FVector::ZeroVector;
	FVector EyeLocal = FVector::ZeroVector;
	FVector GripLocal = FVector::ZeroVector;
	bool bFirstPerson = true;
	bool bHiddenGun = false;
	float WorldHFov = 102.0f, FpHFov = 80.0f, FpScale = 1.0f;

	// rig state (Godot camera space: m, deg)
	float T = 0.0f;
	float Ads = 0.0f, AdsE = 0.0f, Sprint = 0.0f, Crouch = 0.0f, Rest = 0.0f;
	float Phase = 0.0f, BobA = 0.0f;
	FVector2D Lw = FVector2D::ZeroVector;
	FVector Lag = FVector::ZeroVector, LagV = FVector::ZeroVector;
	FVector VelPrev = FVector::ZeroVector, Acc = FVector::ZeroVector;
	FVector MvP = FVector::ZeroVector, MvV = FVector::ZeroVector;
	float Strafe = 0.0f, Air = 0.0f;
	FVector2D Land = FVector2D::ZeroVector, LandV = FVector2D::ZeroVector;
	bool bWasFloor = true;
	float VyPrev = 0.0f;
	FVector KtP = FVector::ZeroVector, KtR = FVector::ZeroVector;
	FVector RcP = FVector::ZeroVector, RcPV = FVector::ZeroVector, RcR = FVector::ZeroVector, RcRV = FVector::ZeroVector;
	float CRoll = 0.0f, CRollV = 0.0f, FovP = 0.0f, Shake = 0.0f;
	FVector CamKick = FVector::ZeroVector, CamKickV = FVector::ZeroVector;   // deg: pitch up, yaw, roll (camera-only spring)
	FVector StP = FVector::ZeroVector, StPV = FVector::ZeroVector, StR = FVector::ZeroVector, StRV = FVector::ZeroVector;

	// actions
	float SlideT = -1.0f;     // semi-auto slide / carrier cycle
	float BoltT = -1.0f;      // m700 bolt cycle (hand on the knob)
	float ReloadT = -1.0f;
	float ReloadRate = 1.0f;   // W6 ARMORY: reload animation speed (tactical reloads run faster)
	bool bReloadDone = false;
	bool bReloadEmpty = true;
	bool bReloadQueued = false;
	bool bHoldOpen = false;
	uint64 ActionEvents = 0;  // bit flags of events already fired in the current action
	float FireAge = 10.0f;    // s since the last shot (trigger finger / pose)
	bool bTriggerHeld = false;
	FVector OwnerVel = FVector::ZeroVector;

	// part channels (0..1) + reload presentation
	float ActW = 0.0f;        // round 4: smoothed reload / bolt-cycle weight (framing push-out)
	float SlideBack = 0.0f, BoltLift = 0.0f, ChargeBack = 0.0f, MagOut = 0.0f;
	enum class EMag : uint8 { Seated, InHand, Falling, Hidden };
	EMag MagState = EMag::Seated;
	FVector MagFallPos = FVector::ZeroVector, MagFallVel = FVector::ZeroVector;   // gun-root space cm, cm/s
	FRotator MagFallRot = FRotator::ZeroRotator;
	FVector ReloadPos = FVector::ZeroVector, ReloadRot = FVector::ZeroVector;     // Godot camera space m / deg
	// hand choreography (anchor ids, blend weights) evaluated in UpdateActions
	struct FHandStep { int32 Anchor = 0; FName Pose; float W = 0.0f; };
	TArray<FHandStep> LeftPath, RightPath;   // sequential (anchor, weight) blends on top of the home pose
};
