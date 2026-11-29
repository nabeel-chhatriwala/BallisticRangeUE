// WAVE 5 MOTION / WAVE 8 BEHAVIOR: animation layers for the human targets (Human/BRBodyPhys*, Human/BRHumanBrain*).
//
// The body is "animation-driven with physics blending": while healthy the bodies are KINEMATIC and the mesh shows this pose
// (the brain moves the actor); after a hit the Physics Control motors track the same pose (UBRBodyPhysComponent reads
// PC->GetCachedBoneTransform), so everything the body should look like before physics gets its say lives here. A pure C++
// instance (no AnimBlueprint asset: FBRHumanAnimProxy::Evaluate override point) evaluates, every frame:
//   1. BASE   : idle loop (MM_Idle) blended with speed-matched locomotion (UE5 mannequin unarmed walk / jog, 8 directions,
//               one shared stride phase advanced by the distance actually travelled: no foot sliding) + in-place turn steps
//   2. REACT  : ADDITIVE hit-reaction clips (UE5 mannequin Rifle/HitReact set are LOCAL_SPACE_BASE additives)
//   3. DEATH  : a full-pose clip (UE5 mannequin Death set) blended in; root + pelvis of the base are kept
//   4. POSE   : WAVE 8 procedural layer in component space (no clips exist for these): hands-up surrender (palms out, elbows
//               at about shoulder height), pleading gestures in time with speech, forearms over the face, cowering (crouch +
//               arms over the head), hand on the wound, a limp arm, idle gestures (hands on hips / clasped / hand to face /
//               checking the wrist), weight shifts, breathing, look-at (spine -> neck -> head), fear tremor, limp lean.
//               Two-bone IK (law of cosines, pole vectors) for arms and legs, chain rotations for spine / neck / head.
// Game thread API below; the proxy copies a snapshot in PreUpdate (game thread) and Evaluate only reads that.
#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "BRHumanAnim.generated.h"

class UAnimSequence;

/** True while the motion layers are frozen for deterministic tests: cvar br.human.MotionFreeze 1, or for 180 s of wall time after a
 *  br.human.WoundTest / br.human.HitGrid / br.human.Probe console command (those assume a fixed pose: idle pinned at t=0, no life offsets). */
BALLISTICRANGEUE_API bool BRMotionFrozen();
/** W8 perf: total proxy Evaluate time (ms) and count since the last call (any thread; resets). */
BALLISTICRANGEUE_API void BRHumanAnimEvalStats(double& OutMs, int32& OutCount);

/** WAVE 8: what the brain wants the body to do (game thread). Every channel is a TARGET; the anim instance smooths it. */
struct FBRPoseIntent
{
	float Surrender = 0.f;      // hands up, palms out, elbows ~ shoulder height
	float HandsHigh = 0.f;      // 0 hands about head height .. 1 arms higher and straighter (gun close / ADS)
	float Plead = 0.f;          // hands in front of the chest, palms out, moving with the speech rhythm
	float Protect = 0.f;        // forearms in front of the face, head turned away
	float Cower = 0.f;          // crouched, arms over the head, head down
	float Crouch = 0.f;         // extra crouch (duck reflex) without the arm pose
	float Hunch = 0.f;          // fearful hunch: shoulders up, trunk forward
	float Freeze = 0.f;         // attentive immobility: no sway, breath held
	float Tremble = 0.f;        // fear tremor amplitude 0..1
	float Breath = 0.f;         // 0 rest (12-18 /min) .. 1 heavy (35-45 /min)
	float Talk = 0.f;           // gesturing with the speech (pleading)
	FVector LookWorld = FVector::ZeroVector;
	float Look = 0.f;           // weight of the look-at
	float LookAway = 0.f;       // head turned away from the threat (protect / cower)
	FVector ThreatWorld = FVector::ZeroVector;   // palms / forearms face it (ZeroVector = straight ahead)
	float Gesture[4] = { 0.f, 0.f, 0.f, 0.f };   // idle: 0 hands on hips, 1 hands clasped in front, 2 hand to face / neck, 3 checking the wrist
	int8 GestureSide = 1;       // the hand used by the one-hand gestures (-1 left, +1 right)
	float WeightShift = 0.f;    // -1 weight on the left leg .. +1 on the right leg
	FName HoldBone[2];          // [0] left hand, [1] right hand: hand pressed on the wound (bone-local point + outward normal)
	FVector HoldLocal[2] = { FVector::ZeroVector, FVector::ZeroVector };
	FVector HoldNormal[2] = { FVector::ZeroVector, FVector::ZeroVector };
	float Hold[2] = { 0.f, 0.f };
	float ArmLimp[2] = { 0.f, 0.f };   // an arm that cannot be used hangs
	float Limp = 0.f;           // a wounded leg: antalgic lean while it carries the weight
	int8 LimpSide = 0;          // -1 left leg, +1 right leg
};

struct FBRAnimSnapshot
{
	TWeakObjectPtr<UAnimSequence> Idle;
	float IdleT = 0.f;
	float IdleW = 1.f;
	struct FReact
	{
		TWeakObjectPtr<UAnimSequence> Clip;
		float T = 0.f, W = 0.f;
	};
	static constexpr int32 kMaxReact = 3;
	FReact React[kMaxReact];
	int32 NumReact = 0;
	TWeakObjectPtr<UAnimSequence> Death;
	float DeathT = 0.f, DeathW = 0.f;

	// WAVE 8: locomotion samples (shared stride phase) and the smoothed procedural pose
	struct FLoco
	{
		TWeakObjectPtr<UAnimSequence> Clip;
		float T = 0.f, W = 0.f;
	};
	static constexpr int32 kMaxLoco = 6;
	FLoco Loco[kMaxLoco];
	int32 NumLoco = 0;
	float LocoW = 0.f;               // total locomotion weight (0 standing .. 1 moving)
	TArray<TWeakObjectPtr<UAnimSequence>> Measure;   // clips whose speed this proxy should measure (one per frame)
	const void* MeshKey = nullptr;   // skeletal mesh asset (clip speeds are per body size)
	FBRPoseIntent P;                 // smoothed channels
	FVector FwdCS = FVector(0.0, 1.0, 0.0);   // the mesh's facing in component space (UE5 mannequin: +Y)
	FVector LookCS = FVector::ZeroVector, ThreatCS = FVector::ZeroVector;
	float Time = 0.f;                // seconds (tremor / life phases)
	float BreathPh = 0.f, TalkPh = 0.f, Seed = 0.f;
	bool bProc = false;              // run the procedural layer
	bool bFrozen = false;
};

UCLASS(Transient)
class BALLISTICRANGEUE_API UBRHumanAnimInstance : public UAnimInstance
{
	GENERATED_BODY()
public:
	/** Looping idle pose: start offset (s), play rate. */
	void SetIdle(UAnimSequence* Clip, float StartTime, float Rate);
	/** Add a hit reaction: an additive clip played once at Rate; Amp scales the delta (severity); BlendIn / BlendOut in s. */
	void PlayReact(UAnimSequence* Clip, float Amp, float Rate = 1.f, float BlendInS = 0.06f, float BlendOutFrac = 0.4f);
	/** Death layer: Clip is played from StartFrac of its length at Rate (clamped at its last frame); the weight moves to Weight over BlendS. */
	void SetDeath(UAnimSequence* Clip, float Weight, float BlendS, float Rate = 1.f, float StartFrac = 0.f);
	/** Only move the weight of the current death clip (no restart). */
	void SetDeathWeight(float Weight, float BlendS);
	bool HasDeath() const { return DeathClip.IsValid(); }
	float GetDeathWeight() const { return DeathW; }
	bool IsReacting() const { return NumReact > 0; }

	// ---- WAVE 8 BEHAVIOR ----
	/** Locomotion clips, 8 directions each: fwd, fwd-right, right, bwd-right, bwd, bwd-left, left, fwd-left. Speeds in m/s
	 *  (<= 0: measured from the clip on this body: the planted foot's speed relative to the root). */
	void SetLocoClips(const TArray<UAnimSequence*>& Walk8, const TArray<UAnimSequence*>& Jog8, float WalkMs, float JogMs, float WalkMaxMs, float JogFullMs);
	/** The actor's motion this frame: ground speed (m/s), direction relative to the facing (deg, 0 forward, 90 right), yaw rate (deg/s). */
	void SetLocomotion(float SpeedMs, float DirDeg, float YawRateDegS);
	/** Procedural pose targets (smoothed here with RaiseS / LowerS time constants). */
	void SetIntent(const FBRPoseIntent& Intent, float RaiseS = 0.22f, float LowerS = 0.8f);
	/** Per-body tremor / life seed (0..1). */
	void SetPersonal(float Seed01);
	/** The mesh's facing in component space (from BODYPHYS's anatomical frame check). */
	void SetForwardCS(const FVector& F) { FwdCSIn = F.GetSafeNormal2D().IsNearlyZero() ? FVector(0.0, 1.0, 0.0) : F.GetSafeNormal2D(); }
	float GetLocoSpeed() const { return SpeedS; }
	float GetStridePhase() const { return Phase; }
	/** Measured natural speed (cm/s) of a locomotion clip on a mesh, -1 if not measured yet (any thread). */
	static float ClipSpeedCms(const UAnimSequence* Clip, const void* MeshKey);
	static void SetClipSpeedCms(const UAnimSequence* Clip, const void* MeshKey, float Cms, float RootCms);

	/** Game thread, from the proxy's PreUpdate: advance every layer by Dt and fill the snapshot. */
	void TickLayers(float Dt, FBRAnimSnapshot& Out);

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
	virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;

private:
	struct FReactLayer
	{
		TWeakObjectPtr<UAnimSequence> Clip;
		float T = 0.f, Rate = 1.f, Amp = 1.f, InS = 0.06f, OutFrac = 0.4f, Len = 0.5f;
		float Weight() const;
	};
	void TickLoco(float Dt, FBRAnimSnapshot& Out);
	void TickPose(float Dt, FBRAnimSnapshot& Out);
	float ClipCms(const UAnimSequence* A, bool bJog) const;

	TWeakObjectPtr<UAnimSequence> IdleClip;
	float IdleT = 0.f, IdleRate = 1.f;
	FReactLayer Reacts[FBRAnimSnapshot::kMaxReact];
	int32 NumReact = 0;
	TWeakObjectPtr<UAnimSequence> DeathClip;
	float DeathT = 0.f, DeathRate = 1.f, DeathW = 0.f, DeathWTarget = 0.f, DeathWRate = 1.f;

	// strong references: key H forces a garbage collection (UBRDestructionSubsystem::ResetAll), and a clip only held by the
	// weak pointers above was collected -> the mesh fell back to the reference A-pose (pre-W8 bug, found in W8 testing)
	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> IdleClipRef;
	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> DeathClipRef;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> ReactClipRefs;
	// locomotion
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> WalkClips;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAnimSequence>> JogClips;
	float WalkMsData = 0.f, JogMsData = 0.f, WalkMaxMsData = 1.7f, JogFullMsData = 2.8f;
	float SpeedIn = 0.f, DirIn = 0.f, YawRateIn = 0.f;
	float SpeedS = 0.f;
	FVector2D DirS = FVector2D(1.0, 0.0);
	float Phase = 0.f;
	float TurnS = 0.f;
	// pose
	FBRPoseIntent IntentIn, IntentS;
	float RaiseTau = 0.22f, LowerTau = 0.8f;
	FVector LookS = FVector::ZeroVector;
	float BreathPh = 0.f, TalkPh = 0.f, LifeT = 0.f, Seed = 0.f;
	bool bHasIntent = false;
	FVector FwdCSIn = FVector(0.0, 1.0, 0.0);
};
