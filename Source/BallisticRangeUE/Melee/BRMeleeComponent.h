// BRMeleeComponent.h -- W7 MELEE: the katana. A UBRCharacterExtension (priority 100) on the player: key 5 draws / sheathes,
// LMB hold = wind-up (mouse direction picks the cut line), release = cut, LMB tap = alternating cut, F = tsuki, RMB = guard.
// Swing = torque-limited servo of two joints (arm angle about the shoulder pivot, wrist angle of the blade) chasing a
// minimum-jerk path (Flash & Hogan 1985), blade edge swept every substep with line traces; contacts become FBRBladeCut.
// Data: Config/BRData/Melee/katana.json (+ katana_geometry.json from the Blender asset). Console: br.melee.Equip / Swing / Status.
#pragma once

#include "CoreMinimal.h"
#include "Weapon/BRCharacterExtension.h"
#include "Melee/BRMeleeTypes.h"
#include "BRMeleeComponent.generated.h"

class UStaticMeshComponent;
class UBRArmsComponent;
class UCameraComponent;
class ABRWeaponCharacter;

UENUM()
enum class EBRMeleePhase : uint8 { Holstered, Drawing, Ready, Winding, Cutting, Recover, Stuck, Guard, Sheathing };

UENUM()
enum class EBRCutKind : uint8 { Shomen, Kesa, Yoko, KiriAge, Tsuki };

UCLASS(ClassGroup = (BallisticRange))
class BALLISTICRANGEUE_API UBRMeleeComponent : public UBRCharacterExtension
{
	GENERATED_BODY()

public:
	UBRMeleeComponent();

	virtual int32 GetExtPriority() const override { return 100; }
	virtual bool HandleKey(const FKey& Key, bool bPressed) override;
	virtual bool HandlePrimary(bool bPressed) override;
	virtual bool HandleSecondary(bool bPressed) override;
	virtual bool HandleLook(FVector2D& Delta) override;
	virtual float GetMoveScale() const override;
	virtual bool OwnsHands() const override { return bEquipped; }

	virtual void BeginPlay() override;
	virtual void TickComponent(float Dt, ELevelTick Type, FActorComponentTickFunction* Fn) override;

	// ---- public API (TPS: draw the katana on the full body; tests: scripted swings) ----
	bool IsEquipped() const { return bEquipped; }
	void SetEquipped(bool bOn);
	/** World transform of the katana mesh (tsuba origin, +X blade, -Z edge) now: TPS may draw its own copy there. */
	FTransform GetKatanaWorld() const { return SwordXf; }
	/** Palm frames in world space (X fingers, Z back of the hand) the katana implies, for a full-body hand IK. */
	void GetGripWorld(FTransform& OutRightPalm, FTransform& OutLeftPalm) const;
	EBRMeleePhase GetPhase() const { return Phase; }
	/** World transform of the saya (origin = koiguchi, +X toward the kojiri, edge side -Z): on the left hip, or following the draw. TPS may draw its own copy. */
	FTransform GetSayaWorld() const { return SayaXf; }
	/** 0..1 blood on the blade (after cuts on people). */
	float GetBlade_Blood() const { return BloodAmount; }
	/** Scripted swing: Kind, power 0..1, aim offsets (deg) of the cut frame, side = +1 / -1 (mirror). Returns false if busy. */
	bool ScriptedSwing(EBRCutKind Kind, float Power, float YawDeg, float PitchDeg, int32 Side = 1, float RollDeg = 0.f);
	FString StatusString() const;
	/** Test / tuning: roll, blade yaw, blade pitch (alpha), hand offset right (cm), hand height pivot z (cm), yaw (deg), beta, reach. */
	void SetStance(float InRoll, float InBladeYaw, float InAlpha, float InPivotY, float InPivotZ, float InYaw, float InBeta, float InReach) { StanceRoll = InRoll; StanceBladeYaw = InBladeYaw; StanceAlpha = InAlpha; StancePivotY = InPivotY; PivotCm.Z = InPivotZ; StanceYaw = InYaw; StanceBeta = InBeta; StanceRh = InReach; bStanceLocked = true; }
	/** HUD: stamina 0..1 and the last cut as a short line ("tatami_omote  SEVERED  64 J"). */
	float GetStamina() const { return Stamina; }
	FString GetHudLine() const { return HudLast; }
	/** True while the weapon panel should show the katana instead of the gun. */
	bool IsHudActive() const { return bEquipped; }
	/** Latest contact summary (tests). */
	FString LastCutLog;

private:
	struct FDof { float X = 0, V = 0, Target = 0, TargetV = 0; };
	struct FPose { float Beta = 0, Alpha = 0, Psi = 0, Rh = 0, Roll = 0, Side = 0; };
	struct FSwingPlan
	{
		EBRCutKind Kind = EBRCutKind::Shomen;
		float Psi = 0, Beta0 = 0, Beta1 = 0, Wrist0 = 0, Wrist1 = 0, Rh0 = 0, Rh1 = 0;
		float Dir = -1.f;       // sign of the blade angle change (motion = Dir * normal)
		float Dur = 0.3f, Power = 1.f;
	};

	// config (katana.json)
	void LoadConfig();
	bool bCfgLoaded = false;
	double CfgLoadedAt = -1e9;
	float MassKg = 1.2f, ComCm = 12.f, IcomKgM2 = 0.045f, ArmMassKg = 3.0f;
	float EdgeSharpness = 0.95f, EdgeAngleDeg = 20.f, KasaneMm = 7.f;
	float ArmTorqueAcc = 320.f, WristTorqueAcc = 340.f;   // rad/s2 limits (torque / inertia)
	float StaminaDrainWind = 0.05f, StaminaCostCut = 0.08f, StaminaRegen = 0.12f;
	TArray<FVector> EdgeLocal;       // cm, mesh frame
	FVector GripRightCm = FVector(-4, 0, 0), GripLeftCm = FVector(-21, 0, 0);
	FVector HandBackR = FVector(0, 0.6, 0.8), HandFingR = FVector(0, -0.8, 0.6), HandBackL = FVector(0, -0.6, -0.8), HandFingL = FVector(0, 0.8, -0.6);
	float TsukaRadiusCm = 1.6f;
	FVector PivotCm = FVector(-5, 0, -14);   // camera space
	// W12 SWEEP: the arm pivot during a wind-up / cut (katana.json swingPivotCm; camera space). The stance keeps PivotCm (+6 cm, tuned
	// for the guard view); with that eye-high pivot the hands swept through the eye line ~40 cm out and the right sleeve passed
	// ~10 cm from the lens, covering ~60 % of the view mid-cut. SwingPivotBlend: 0 = stance pivot, 1 = swing pivot.
	FVector SwingPivotCm = FVector(-5, 0, -14);
	bool bSwingPivotData = false;
	float SwingPivotBlend = 0.f, SwingPivotRate = 22.f;
	float SwingReachAddCm = 0.f;   // W12 SWEEP: added to a cut's end hand reach (arms extend into the cut; katana.json swingReachAddCm)
	float SwingReachLead = 1.f;    // W12 SWEEP: the reach extension runs this many times faster than the arc (arms extended at the strike)
	float CutDistCm = 90.f;        // W12 SWEEP: where the cut plane crosses the aim line (the target under the crosshair, set per cut)
	float StuckFreeCm = 12.f;      // W12 SWEEP: a stuck blade comes free when what holds it moves this far (a body falling off the blade)
	FName StuckBone = NAME_None;
	FVector StuckRef = FVector::ZeroVector;
	void UpdateCutDist();
	float CutYawDeg = 0.f;
	FQuat CutFrame = FQuat::Identity;   // shoulder-to-aim rotation in view space
	float StepInCm = 0.f;              // small forward weight shift at the strike
	FTransform PrevView = FTransform::Identity;
	FVector StuckEye = FVector::ZeroVector;
	FTransform StuckXf = FTransform::Identity;
	float PendingSlashS = 0.f;         // one buffered press during draw or follow-through
	bool bCutYawSolved = false;
	float StanceRate = 7.f, StanceTarget = 1.f;   // W12 SWEEP: StanceBlend integrated per substep
	float CutBlendRate = 7.f;      // W12 SWEEP: how fast the guard's blade yaw / plane yaw give way to the cut plane once a cut starts (1/s)
	float AimMissCm = 1e9f, AimMissAlongCm = 0.f;   // W12 SWEEP diagnostics: closest approach of the edge to the aim point this swing
	void SolveCutYaw();

	// state
	bool bEquipped = false;
	EBRMeleePhase Phase = EBRMeleePhase::Holstered;
	float PhaseT = 0.f;
	float Stamina = 1.f;
	bool bLmb = false, bRmb = false;
	float HoldT = 0.f;
	FVector2D Mouse = FVector2D::ZeroVector;   // accumulated mouse counts during the wind-up
	FSwingPlan Plan;
	bool bScripted = false;
	float YawOfs = 0.f, PitchOfs = 0.f, RollOfs = 0.f;
	FDof Beta, Alpha, Rh, Psi, Roll;
	float SwingT = 0.f;
	float SwingScale = 1.f;   // velocity scale after losing energy in cuts
	float PullAccum = 0.f;
	float RecoilT = 0.f;
	float PrepS = 0.f;
	float SwingEnergyUsed = 0.f;
	FPose Wind;   // wind-up pose (target)
	FTransform SwordXf = FTransform::Identity, PrevSwordXf = FTransform::Identity;
	bool bHavePrev = false;
	TArray<FVector> PrevEdgeWorld;
	TSet<TWeakObjectPtr<UPrimitiveComponent>> HitThisSwing;
	TSet<TWeakObjectPtr<AActor>> HitActors;
	TWeakObjectPtr<UPrimitiveComponent> StuckIn;
	FVector StuckPoint = FVector::ZeroVector;
	struct FLookSample { double T; FVector2D D; };
	TArray<FLookSample> LookHist;
	float ClickSide = 1.f;
	FString HudLast;
	float StanceRoll = 25.f, StanceBladeYaw = 32.f, StanceAlpha = 30.f, StancePivotY = 16.f, StanceYaw = 4.f, StanceBeta = -6.f, StanceRh = 50.f;
	bool bStanceLocked = false;
	float StanceBlend = 1.f;   // 1 = stance (hands offset right, blade yawed to the centre), 0 = in a cut
	float LastSubstepH = 1.f / 120.f;
	float LastTipSpeed = 0.f, PeakTipSpeed = 0.f, LastEnergyJ = 0.f;
	int32 CutsDone = 0;
	double TickMsAvg = 0.0;

	// visuals
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> Katana;
	UPROPERTY(Transient) TObjectPtr<UBRArmsComponent> Arms;
	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> Saya;
	UPROPERTY(Transient) TMap<FString, TObjectPtr<class USoundBase>> SoundCache;
	TMap<FName, TArray<FString>> SoundPaths;
	FTransform SayaXf = FTransform::Identity;
	bool bWhooshed = false;
	void PlaySfx(FName Key, const FVector& Loc, float Vol = 1.f, float Pitch = 1.f);
	void ComputeDraw(float U, FTransform& OutSwordCam, FTransform& OutSayaCam) const;
	FPose StancePoseCant() const;
	UPROPERTY(Transient) TObjectPtr<class UMaterialInstanceDynamic> BladeMid;
	float BloodAmount = 0.f;
	bool EnsureVisuals();
	ABRWeaponCharacter* Chr() const;
	UCameraComponent* Cam() const;

	// logic
	void StartDraw();
	void StartSheathe();
	void BeginWind();
	void ReleaseCut();
	void StartSwing(const FSwingPlan& P);
	void Plan_FromMouse(FSwingPlan& P, bool bTsuki) const;
	void MakePlan(EBRCutKind K, float Side, float Power, FSwingPlan& P) const;
	void StepPhase(float Dt);
	void StepSubsteps(float Dt);
	void StepDof(FDof& D, float AccMax, float Dt);
	void UpdateTargets();
	FTransform ComputeSword(const FPose& Q, const FVector& F, const FVector& R, const FVector& U, const FVector& PivotW) const;
	void AimFrame(FVector& F, FVector& R, FVector& U, FVector& PivotW) const;
	FPose CurPose() const;
	FPose StancePose() const;
	FPose GuardPose() const;
	void SolveArms(float Dt);
	void SweepContacts(float H);
	void OnContact(const FHitResult& Hit, const FVector& PrevPt, const FVector& CurPt, float H, int32 EdgeIdx);
	float DeliverableEnergy(const FVector& ContactVel, const FVector& ContactPt, float& OutEffMass) const;
	FTransform EdgeToWorld(const FTransform& Sx, int32 I, FVector& Out) const;
	void FreeBlade();
	void OnDeflect(const FHitResult& Hit, const FBRBladeCut& Cut);
};
