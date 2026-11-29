// BRFaceComponent.h — LEAD wave 8 contract. OWNER: W8 FACE (morph-target / bone facial animation: expressions from affect,
// blinks, saccades, gaze at the look target, lip sync from VOICE lines, slack face when unconscious / dead). ADD-only.
//
// W8 FACE (2026-11-28): the head section of every in-game variant (/Game/BRHuman3/<v>/SKM_BRH_<v>_head) carries the 52 ARKit
// face units + 15 Meta visemes as morph targets (MakeHuman CC0 packs faceunits01 / visemes02, ue_scripts/human3). This
// component drives them on the game thread from the brain's affect / state / look target, VOICE's lines and the vitals.
// Tunables + sources: Config/BRData/Human/face.json. Console: br.face.Test / Say / Look / Blink / Morph / Stats / List.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRHumanBehaviorTypes.h"
#include "BRFaceComponent.generated.h"

class USkeletalMeshComponent;
class ABRHumanTarget;
class UBRHumanBrainComponent;
class UBRVoiceComponent;
class UBRMHFaceComponent;
struct FBRWoundEvent;
namespace BRFaceMH { class FDriver; }

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRFaceComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UBRFaceComponent();

	/** Explicit overrides (tests / scripted moments); normally the face follows the brain's affect and look target. */
	void SetAffectOverride(const FBRHumanAffect& Affect, float BlendS = 0.2f);
	void ClearAffectOverride();
	/** Plays lip sync for a line (normally bound to UBRVoiceComponent::OnVoiceLine automatically). */
	void PlayLine(const FBRVoiceLineInfo& Line);

	// ── W8 FACE additions (ADD-only) ────────────────────────────────────────────────────────────────────────────────
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Test / scripted: a named face.json expression preset (fear, shock, pain, plead, anger, exertion, cower, unconscious,
	 *  dead; "neutral" = relaxed but alive) at Intensity, replacing the affect-driven expression. NAME_None clears. */
	bool SetExpressionOverride(FName Expression, float Intensity = 1.f, float BlendS = 0.25f);
	/** World point to fixate instead of the brain's look target (ZeroVector clears). */
	void SetLookOverride(const FVector& WorldPoint);
	/** Synthetic line from text (grapheme -> 15-viseme rules + loudness) played through PlayLine (tests). */
	void SayText(const FString& Text);
	void ForceBlink();
	/** Direct morph override for tests (Weight < 0 removes the override). */
	void SetMorphOverride(FName Morph, float Weight);

	/** The face mesh (head section with the morph targets); null when this variant's head has none. */
	USkeletalMeshComponent* GetFaceMesh() const { return FaceMesh.Get(); }
	bool HasFaceRig() const { return bRig; }
	/** Eye-in-head gaze now (deg; X = yaw, + toward the person's left; Y = pitch, + up), and how far the look target lies
	 *  outside the eyes' range (deg, 0 = the eyes reach it): BEHAVIOR can turn the head by that much. */
	FVector2D GetEyeGazeDeg() const { return GazeCur; }
	float GetGazeOverflowDeg() const { return GazeOverflowDeg; }
	/** World centre of the face (between the eyes, nose bridge) and the face's forward direction now (follows the head bone). */
	bool GetFaceFrame(FVector& OutCenter, FVector& OutForward) const;
	/** Debug: where a world point lands in the face's reference frame and the per-eye angles it needs (br.face.Probe). */
	FString ProbeLook(const FVector& World) const;
	/** Last value sent to a morph (0 if unknown). */
	float GetMorphWeight(FName Morph) const;
	FString Describe() const;
	/** Game-thread cost of all face components: updates, seconds, faces with a rig. */
	static void GetCostStats(int64& OutUpdates, double& OutSeconds, int32& OutActive);
	static void ResetCostStats();

	// ── W9 MHEXPR additions (ADD-only) ──────────────────────────────────────────────────────────────────────────────
	// When the human wears a MetaHuman head (UBRMHFaceComponent::IsActive), this component drives the MetaHuman rig
	// directly in control space (Human/BRFaceMH.h, Config/BRData/Human/mh_expr.json): expressions, gaze, blinks, lip sync,
	// breathing, skin state and pupils. The morph path above is then idle (the old head is hidden); MHRIG's temporary
	// GetMorphWeight -> SetARKit bridge must skip the face while IsDrivingMetaHuman() is true.
	bool IsDrivingMetaHuman() const { return bMHDrive; }
	/** The face mesh animated now: the MetaHuman face while driving it, else the morph head (GetFaceMesh). */
	USkeletalMeshComponent* GetActiveFaceMesh() const;
	/** Last value the MetaHuman path sent to a rig control (short "browDownL" or full "CTRL_expressions_browDownL"). */
	float GetMHControl(FName Control) const;
	/** Test override of one MetaHuman control (Value < 0 removes it). */
	void SetMHControlOverride(FName Control, float Value);
	/** Test override of a skin / eye state (pallor, cyanosis, flush, sweat, tearL, tearR, eyeRed, pupilMm; Value < 0 removes). */
	void SetMHSkinOverride(FName State, float Value);
	/** Logs the main mouth / brow / lid controls every update for Seconds ("BRFACEMH TRACE ..."; lip-sync evidence). */
	void TraceMH(float Seconds);
	/** One line: channels, top controls, skin state, pupil, crying, counters. */
	FString DescribeMH() const;

protected:
	// ── W9 MHEXPR (ADD-only) ──
	/** Activates / deactivates the MetaHuman path when MHRIG's component changes state; true while driving it. */
	bool CheckMH();
	void UpdateFaceMH(float Dt, float DistM);
	TWeakObjectPtr<UBRMHFaceComponent> MHFace;
	TSharedPtr<BRFaceMH::FDriver> MHDriver;
	TMap<int32, float> MHControlOverrides;
	TMap<FName, float> MHSkinOverrides;
	bool bMHDrive = false;
	bool bMHSearched = false;
	double LastWoundAt = -100.0;
	float LastWoundSeverity = 0.f;
	double DeathAt = -1.0;
	double MHEyeRefAt = -1.0;
	double MHTraceUntil = -1.0;
	TWeakObjectPtr<class UBRVitalsComponent> MHVitals;
	void RefreshMHEyeRefs();

protected:
	void ResolveLinks();
	void LinkLate();
	void UpdateFace(float Dt, float DistM);
	void HandleWound(const FBRWoundEvent& W);
	void HandleDeath();
	void HandleVoiceLine(const FBRVoiceLineInfo& Line);
	void HandleSever(FName Joint, USkeletalMeshComponent* Part);
	void StartSaccade(const FVector2D& To, double Now);
	void ScheduleBlink(double Now, float RatePerMin);

	TWeakObjectPtr<USkeletalMeshComponent> FaceMesh;
	TWeakObjectPtr<ABRHumanTarget> Human;
	TWeakObjectPtr<UBRHumanBrainComponent> Brain;
	TWeakObjectPtr<UBRVoiceComponent> Voice;
	FDelegateHandle VoiceHandle, WoundHandle, DeathHandle, SeverHandle;
	bool bRig = false;
	bool bResolved = false;
	bool bCounted = false;
	bool bLateLinked = false;   // brain / voice are created after this component (human.json order): bound on the first tick
	FName VariantId;

	// overrides
	bool bAffectOverride = false;
	FBRHumanAffect OverrideAffect;
	float OverrideBlendS = 0.2f;
	double OverrideSince = 0.0;
	FName ExprOverride;
	float ExprOverrideK = 1.f;
	bool bLookOverride = false;
	FVector LookOverride = FVector::ZeroVector;
	TMap<FName, float> MorphOverrides;

	// layers (one float per channel: 52 ARKit units + 15 visemes, order of BRFace::Names())
	TArray<float> ExprCur;
	TArray<float> Applied;
	TArray<float> MicroPhase;
	TArray<float> LipCur;
	double LastUpdate = -1.0;
	float BreathPhase = 0.f;
	float LastShock = 0.f;
	float FallbackPain = 0.f;
	float FallbackShock = 0.f;
	bool bDeadLatched = false;
	bool bCnsDeath = false;
	FRandomStream Rng;

	// blink
	double NextBlinkAt = 0.0;
	double BlinkStart = -10.0;
	float BlinkAmp = 1.f, BlinkCloseS = 0.085f, BlinkHoldS = 0.04f, BlinkOpenS = 0.19f;

	// gaze (cyclopean eye-in-head yaw / pitch, deg)
	FVector2D GazeCur = FVector2D::ZeroVector;
	FVector2D SaccFrom = FVector2D::ZeroVector;
	FVector2D SaccTo = FVector2D::ZeroVector;
	FVector2D ScanOffsetDeg = FVector2D::ZeroVector;
	double SaccStart = -10.0;
	float SaccDurS = 0.f;
	double NextFixAt = 0.0;
	float GazeOverflowDeg = 0.f;
	FVector EyeRefL = FVector::ZeroVector, EyeRefR = FVector::ZeroVector;
	bool bAverted = false;

	// lip sync
	FBRVoiceLineInfo CurLine;
	double LineStart = -1.0;
	bool bLineActive = false;
	bool bTalking = false;
	int32 LineCategoryIndex = -1;
};
