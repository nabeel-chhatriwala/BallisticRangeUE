// BRWeaponCharacter.h — first-person shooter of the ballistic range (weapons agent). Port of the player / gun-handling
// half of scripts/main/game.gd: mouse look scaled by the zoom, WASD walk 1.5 m/s / sprint 3.4 m/s / crouch, aim sway
// and breath hold, aim recoil springs, ADS through the gun's own sights, the m700 / M82 / AR-15 scopes as a full-screen
// magnified view with an FFP MRAD reticle and 0.1 mrad turrets, gun switching, reloads, and firing real trajectories
// through UBRShotSubsystem (UBallisticsSubsystem solver).
//
// Input is bound directly to keys (no Enhanced Input assets): see SetupPlayerInputComponent / the HUD help line.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "BRWeaponCharacter.generated.h"

class UCameraComponent;
class UBRViewmodelComponent;
class UBRArmsComponent;
class UBRShotSubsystem;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
struct FBRGunDef;
class UBRCharacterExtension;
struct FBRLoadout;
struct FBROpticDef;

UCLASS()
class BALLISTICRANGEUE_API ABRWeaponCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	ABRWeaponCharacter();

	// ─── view settings (game.gd settings / constants; FOVs are VERTICAL degrees as in Godot) ──────────────────────────
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float WorldVFov = 70.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float AdsVFovIron = 52.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float AdsVFovScope = 30.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float EyeHeightCm = 162.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float CrouchDropCm = 40.0f;
	/** Godot look: 0.0022 rad per mouse count at sensitivity 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float Sensitivity = 1.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float AdsSensitivity = 1.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") bool bInvertY = false;
	/** UE first-person rendering depth scale of the viewmodel (keeps the gun out of walls / the bench). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float FirstPersonScale = 0.6f;
	/** Fraction of the screen height covered by the scope's ocular circle. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") float ScopeCircleFrac = 0.9f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapons") TArray<FName> GunOrder;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weapons") bool bAimSway = true;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components") TObjectPtr<UCameraComponent> Camera;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components") TObjectPtr<UBRViewmodelComponent> Viewmodel;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components") TObjectPtr<UBRArmsComponent> Arms;
	/** Round 2: the magnified view rendered THROUGH the ocular (scene capture -> render target, drawn by the HUD inside the
	 *  projected lens). V toggles back to the round-1 full-screen scope view. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components") TObjectPtr<USceneCaptureComponent2D> ScopeCapture;
	UPROPERTY(Transient) TObjectPtr<UTextureRenderTarget2D> ScopeRT;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") bool bScopeLensMode = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") int32 ScopeRTSize = 1024;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") bool bReticleIllum = false;
	/** First-person arms (procedural two-bone IK to the gun's hand anchors). Toggle in game with J. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") bool bShowArms = true;

	// ─── round 3 (weapons3): viewmodel light rig, camera feel, ADS depth of field ────────────────────────────────────
	/** Viewmodel-only fill (camera side) and rim (sun side, from in front of the gun) lights: lighting channel 1 only, so
	 *  they never touch the world. Intensities follow the sun / sky (and whether the gun is in shade). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components") TObjectPtr<class UPointLightComponent> VmFill;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components") TObjectPtr<class UPointLightComponent> VmRim;
	/** Depth of field on ADS focused at the aim point (camera PostProcessSettings, weighted by the ADS amount). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") bool bAdsDof = true;
	/** Footstep head bob / landing dip / handheld micro motion on the camera. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "View") bool bCameraFeel = true;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	// ─── HUD / tests ─────────────────────────────────────────────────────────────────────────────────────────────────
	UFUNCTION(BlueprintCallable, Category = "Weapons") bool SelectGun(FName GunId);
	UFUNCTION(BlueprintCallable, Category = "Weapons") void Fire();
	UFUNCTION(BlueprintCallable, Category = "Weapons") void Reload();
	/** Scripted tests (console br.LookAt): eye at EyeCm (flying, no gravity) looking at TargetCm. */
	void TestView(const FVector& EyeCm, const FVector& TargetCm);

	// ─── W6 ARMORY: loadout, optics, ammunition, handling ─────────────────────────────────────────────────────────────
	/** Applies a loadout (UBRLoadoutSubsystem): slot order = number keys, per-gun optic / ammo / zero. A changed optic rebuilds the carried gun. */
	void ApplyLoadout(const FBRLoadout& L);
	/** Test hooks (br.player.*): set the rounds in the gun, hold / release ADS. */
	void DebugSetRounds(int32 N) { State().Rounds = N; }
	void DebugSetAds(bool bOn) { bAdsHeld = bOn; }
	/** One line for br.loadout.Status. */
	FString DescribeLoadout() const;
	/** The optic fitted to the carried gun. */
	const FBROpticDef& GetOptic() const;
	/** Cartridge id loaded (the gun's default resolved), zero range (m) and sight height over the bore (m) of the carried gun. */
	FName GetAmmoId() const;
	int32 GetZeroM() const;
	float GetSightHeightM() const;
	/** A magnifying scope (lens view, zoom, turrets) / a red dot (HUD dot, no magnification). */
	bool IsMagOptic() const;
	bool IsRedDot() const;
	/** Rounds: GetRounds = in the gun including the chambered one, mag = in the magazine, capacity total = magazine + 1. */
	int32 GetCapacityTotal() const { return GetMagCapacity() + 1; }
	int32 GetMagRounds() const { return FMath::Max(0, GetRounds() - 1); }
	bool IsChambered() const { return GetRounds() > 0; }
	/** Aim kick (mrad) of one shot from the real recoil impulse, gun weight and brake (see Fire). */
	float GetRecoilKickMrad(bool bRested) const;
	/** Re-reads UBRSettingsSubsystem: mouse / ADS sensitivity, invert, hip FOV. */
	void ApplySettings();
	const FBRGunDef* GetGun() const;
	FName GetGunId() const;
	int32 GetRounds() const;
	int32 GetMagCapacity() const;
	bool HasOptic() const;
	/** Full-screen scope view active (gun hidden, HUD draws the ocular mask + reticle). */
	bool IsScopeView() const { return bScopeView; }
	/** Lens-scope mode active (HUD draws ScopeRT inside the ocular). Centre / radius in screen px, eye offset in lens radii. */
	bool IsScopeLens() const { return bScopeLens && LensWarm <= 0; }
	void GetScopeLens(FVector2D& OutCenterPx, float& OutRadiusPx, FVector2D& OutEyeOffset) const { OutCenterPx = LensCenterPx; OutRadiusPx = LensRadiusPx; OutEyeOffset = LensEyeOffset; }
	float GetScopeMag() const;
	float GetTrueFovDeg() const;
	float GetCurrentVFov() const { return CurrentVFov; }
	float GetTurretElevMrad() const;
	float GetTurretWindMrad() const;
	float GetAds() const;
	bool IsRested() const;
	bool IsHoldingBreath() const { return bHoldingBreath; }
	FString GetMessage(float& OutAge) const { OutAge = MessageAge; return Message; }
	UBRShotSubsystem* GetShots() const;
	FVector GetAimForward() const;

	// round 3 HUD / FX data
	/** F1: the old full debug text (gun / environment / shot card / controls). */
	bool IsDebugHud() const { return bDebugHud; }
	/** Breath left while holding (1 = full lungs, 0 = out), and the recover phase after running out. */
	float GetBreathFrac() const { return FMath::Clamp(1.0f - BreathT / 8.0f, 0.0f, 1.0f); }
	bool IsOutOfBreath() const { return BreathRecover > 0.0f; }
	/** Unit direction toward the sun (world), its linear colour * illuminance (lux) and visibility from the gun 0..1. */
	bool GetSun(FVector& OutDir, FLinearColor& OutColorLux, float& OutVisible) const;
	/** Current ADS focus distance (cm). */
	float GetFocusCm() const { return FocusCm; }
	/** Seconds since the player's last shot. */
	float GetTimeSinceShot() const { return LastFireAge; }
	/** Hip spread for the crosshair (0 still .. 1 moving / just fired). */
	float GetHipSpread() const { return HipSpread; }
	/** Seconds since the gun was selected (HUD gun-name flash). */
	float GetGunAge() const { return GunAge; }
	float GetSimTime() const { return SimT; }

private:
	struct FGunState
	{
		int32 Rounds = -1;
		double LastShot = -100.0;
		float Mag = 0.0f;
		float ElevMrad = 0.0f;
		float WindMrad = 0.0f;
		// W6 ARMORY
		FName Ammo;               // None = the gun's default cartridge
		FName Optic;              // None = the gun's first optic
		int32 ZeroM = 0;          // 0 = the gun's default zero
		bool bReloadEmpty = false;   // the running reload started on an empty gun (chamber to load too)
	};

	void OnMouseX(float V);
	void OnMouseY(float V);
	void OnKeyPressed(FKey Key);
	void OnKeyReleased(FKey Key);
	void OnFireReleased();
	// W7 extension point (BRCharacterExtension.h): components named in body.json "extensions", offered input first
	void CreateExtensions();
	bool OfferKey(const FKey& Key, bool bPressed);
	bool ExtOwnsHands() const;
	bool ExtOwnsCamera() const;
	float ExtMoveScale() const;
	UPROPERTY(Transient) TArray<TObjectPtr<UBRCharacterExtension>> Extensions;
	void OnFirePressed();
	void OnAdsPressed();
	void OnAdsReleased();
	void SwitchGun(int32 Dir);
	void Zoom(float Dir);
	void Turret(float DElev, float DWind);
	void Msg(const FString& Text);
	/** Game-flow message: a toast when the UI is there, else the canvas message. */
	void FlowMsg(const FString& Text);
	void RebuildCarriedGun();
	FDelegateHandle SettingsHandle;
	float BaseSensitivity = 1.0f;
	FGunState& State();
	const FGunState* StateConst() const;
	bool IsKeyDown(const FKey& K) const;
	FRotator AimRotation(bool bWithFx) const;
	void UpdateMovement(float Dt);
	/** Range_Structures meshes with one auto convex hull spanning a whole structure (shed steel, conductors...) would
	 *  trap / float the capsule: ignore them for movement (bullets trace complex collision and still hit them). */
	void IgnoreHullTraps();
	void UpdateAim(float Dt);
	void UpdateView(float Dt);
	/** -BRWeaponAutotest: scripted offscreen game session (aim, ADS, fire, scope, screenshots, quit). */
	void RunAutotest(float Dt);
	void RunAutotest2(float Dt);
	void Shot2(const FString& Name);
	void AimAtWorld(const FVector& TargetCm);
	void Shot(const FString& Name);
	/** Streaming sublevels (terrain / structures) are added after the pawn spawns in -game: hold until a floor exists. */
	void WaitForFloor(float Dt);
	bool bWaitFloor = true;
	float WaitFloorT = 0.0f;
	bool bAutotest = false;
	bool bAutotest2 = false;   // -BRWeaponAutotest2: round-2 session (reloads, bolt work, FX, brass) -> ue_shots/weapons2
	float StepDist = 0.0f;
	float AutoT = 0.0f;
	int32 AutoStep = 0;

	TMap<FName, FGunState> GunStates;
	TSet<FName> Unavailable;
	int32 GunIndex = 0;
	bool bAimInit = false;
	float AimYaw = 0.0f;     // deg
	float AimPitch = 0.0f;   // deg
	FVector2D MouseAccum = FVector2D::ZeroVector;    // raw axis values this frame
	FVector2D LookDeltaRad = FVector2D::ZeroVector;  // x right, y up
	bool bAdsHeld = false;
	bool bSprinting = false;
	bool bCrouching = false;
	bool bScopeView = false;
	bool bScopeLens = false;
	FVector2D LensCenterPx = FVector2D::ZeroVector;
	float LensRadiusPx = 0.0f;
	FVector2D LensEyeOffset = FVector2D::ZeroVector;
	FVector2D LensEyeOffsetS = FVector2D::ZeroVector;   // smoothed (parallax / eyebox shadow drift)
	int32 LensWarm = 0;          // frames to wait after the lens / FOV mode changed (the screen projection lags a frame)
	bool bLensModeWas = true;
	void UpdateScopeLens(float VFov);
	float CurrentVFov = 70.0f;
	float EyeDrop = 0.0f;
	FVector2D Sway = FVector2D::ZeroVector;          // rad: x = Godot yaw (left +), y = pitch (up +)
	float RecoilPitch = 0.0f, RecoilYaw = 0.0f, RecoilVp = 0.0f, RecoilVy = 0.0f;   // rad, rad/s
	bool bHoldingBreath = false;
	float BreathT = 0.0f, BreathRecover = 0.0f;
	float SimT = 0.0f;
	FVector BenchSpot = FVector::ZeroVector;
	FString Message;
	float MessageAge = 100.0f;

	// ─── round 3 ─────────────────────────────────────────────────────────────────────────────────────────────────────
	void UpdateViewmodelLight(float Dt);
	/** Camera-only presentation (never the aim): head bob, landing dip, handheld drift, breath-hold FOV. */
	void UpdateCameraFeel(float Dt);
	void UpdateDof(float Dt);
	void RunAutotest3(float Dt);
	void Shot3(const FString& Name);
	/** Test hook: sun pitch (deg, < 0 = above the horizon) / yaw. */
	void SetSunForTest(float PitchDeg, float YawDeg);
	bool bAutotest3 = false;     // -BRWeaponAutotest3: round-3 session (lighting / scope / HUD / feel) -> ue_shots/weapons3
	bool bDebugHud = false;
	UPROPERTY(Transient) TObjectPtr<class UMaterialParameterCollection> VmMpc;
	TWeakObjectPtr<class ADirectionalLight> SunActor;
	float SunFind = 0.0f;
	float SunVis = 1.0f, SunVisTarget = 1.0f, SunTraceT = 0.0f;
	float SkyOpen = 1.0f, SkyOpenTarget = 1.0f;          // fraction of the upper hemisphere open above the gun (roof = low)
	FVector FeelPos = FVector::ZeroVector;              // camera-local cm
	FRotator FeelRot = FRotator::ZeroRotator;
	float FeelFovMul = 1.0f;
	float BobPhase = 0.0f, BobAmp = 0.0f, StepBase = 0.0f;
	float LandZ = 0.0f, LandV = 0.0f, FallVz = 0.0f;
	bool bWasOnFloor = true;
	float HoldE = 0.0f;
	float FocusCm = 10000.0f;
	float LastFireAge = 100.0f;
	float HipSpread = 0.0f;
	float GunAge = 0.0f;
	float SprintE = 0.0f;
	float BaseVignette = 0.3f;
	FVector SunDirC = FVector::UpVector;
	FLinearColor SunColC = FLinearColor::Black;
	bool bAutoWalk = false;
	bool bAutoSprint = false;   // round 4 autotest (vm suite): sprint without keys
	bool bSprintBlock = false;
	TArray<TPair<float, TFunction<void()>>> Auto3;

	// ─── W2 BODY: full-body shadow caster + debug views ─────────────────────────────────────────────────────────────
	/** Full body (first-person world-space representation: invisible to the player, casts the sun shadow). */
	UPROPERTY(Transient) TObjectPtr<class UBRBodyComponent> Body;
	/** Debug / still camera (br.body.Cam): looks at the hands / gun / body from outside. */
	UPROPERTY(Transient) TObjectPtr<class ACameraActor> DebugCam;
	void UpdateBody(float Dt);
	void UpdateDebugCam();
	/** Autotest helper: sets br.body.Cam ("" = player view) and br.body.Debug. */
	void SetDebugCam(const FString& Spec, int32 Mode = 1);
	/** Autotest helper: (near) freeze of the world (time dilation) so stills of a moving pose can be taken from several views. */
	void Freeze(bool bOn);
	bool bAutoCrouch = false;
	bool bAutoRealTime = false;   // body suite: the script runs on real (undilated) time
	bool bDebugCamOn = false;
	bool bAutoTune = false;       // tune suite: poll the job file
	FDateTime TuneStamp;
	void PollTuneJob();
};
