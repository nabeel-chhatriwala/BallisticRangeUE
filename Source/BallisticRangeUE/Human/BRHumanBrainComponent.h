// BRHumanBrainComponent.h — LEAD wave 8 contract. OWNER: W8 BEHAVIOR (perception, state machine, movement, animation intent,
// body weight). FACE and VOICE read GetState / GetAffect / GetLookTarget and bind OnStateChanged. ADD-only.
//
// W8 BEHAVIOR (implementation, Human/BRHumanBrainComponent.cpp + BRHumanBrainConfig.* + Config/BRData/Human/behavior.json):
//   perception  - the player's aim ray on the body (> 0.25 s, within a few degrees), weighted by distance, ADS, whether the
//                 person can see the player (field of view + line of sight); a drawn katana close by; gunshots at their
//                 distance-based loudness (inverse-square, speed of sound delay, startle habituation); near misses (bullet
//                 path within ~2 m); other humans shot / falling nearby; the armed player approaching
//   states      - EBRHumanState: Calm -> Alert -> Afraid (startle + attentive freeze) -> Surrender / Pleading / Fleeing /
//                 Cowering by a per-person personality (seeded from the home spot + variant, data weights), slow
//                 de-escalation; Hurt / Incapacitated / Unconscious / Dead from WOUND's vitals and BODYPHYS's mode
//   outputs     - Affect (fear, pain, shock, exertion, consciousness), LookTarget, voice lines (UBRVoiceComponent::Say with
//                 cool-downs + a group limiter), pose intent + locomotion for UBRHumanAnimInstance, and the actor's motion
//                 (kinematic mover: capsule-sweep avoidance, ground trace, range bounds, lake avoidance)
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRHumanBehaviorTypes.h"
#include "Human/BRHumanTypes.h"
#include "BRHumanBrainComponent.generated.h"

class ABRHumanTarget;
class UBRBodyPhysComponent;
class UBRVoiceComponent;
class UBRHumanAnimInstance;
class UBRShotSubsystem;
struct FBRShotRequest;
struct FBRShotOutcome;

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRHumanBrainComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UBRHumanBrainComponent();

	EBRHumanState GetState() const { return State; }
	const FBRHumanAffect& GetAffect() const { return Affect; }
	/** World point the person looks at (the threat, the player, a sound); ZeroVector = no target (look ahead). */
	FVector GetLookTarget() const { return LookTarget; }

	FBROnHumanStateChanged OnStateChanged;

	// ---- W8 BEHAVIOR (ADD) ----
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Where the threat is (the player's eyes, a shooter's muzzle, a shot human); ZeroVector = none. */
	FVector GetThreatLocation() const { return ThreatLoc; }
	/** The player's gun has been on this person's body for longer than the dwell time (and they can see it). */
	bool IsAimedAt() const { return bAimedAt; }
	/** Ground speed of the person (m/s). */
	float GetSpeed() const { return static_cast<float>(Vel.Size2D()) / 100.f; }
	FString Describe() const;
	static const TCHAR* StateName(EBRHumanState S);
	/** Tests: hold a state for HoldS seconds (Calm .. Pleading / Fleeing / Cowering; the vitals still override). */
	void ForceState(EBRHumanState S, float HoldS);
	/** Another person was shot / fell at Where (BEHAVIOR broadcasts it to the brains in range). */
	void NotifyWitness(const FVector& Where, float Fear, bool bFall);
	/** All live brains of a world. */
	static void AllBrains(const UWorld* W, TArray<UBRHumanBrainComponent*>& Out);

protected:
	EBRHumanState State = EBRHumanState::Calm;
	FBRHumanAffect Affect;
	FVector LookTarget = FVector::ZeroVector;

private:
	struct FHeard
	{
		double At = 0.0;            // when the sound arrives (world s)
		FVector From = FVector::ZeroVector;
		float Db = 0.f;
		float DirFactor = 1.f;      // 1 = fired toward me
	};
	struct FShotRec
	{
		double FireT = 0.0;
		FVector Muzzle = FVector::ZeroVector, Dir = FVector::ForwardVector;
		FName Gun;
	};
	struct FWoundRec
	{
		FName Bone;
		FVector Local = FVector::ZeroVector, Normal = FVector::ZeroVector;
		double T = 0.0;
		float Severity = 0.f;
		int8 Side = 0;              // -1 left, +1 right, 0 midline
		bool bArm = false, bLeg = false;
	};
	enum class EGoal : uint8 { None, Point, Flee, Back, Away };

	void TrySetup();
	void SetupAnimInstance(uint32 Seed);
	void HandleWound(const FBRWoundEvent& W);
	void HandleShotFired(const FBRShotRequest& R);
	void HandleShotFinished(const FBRShotOutcome& O);
	void Perceive(double Now, float Dt);
	void ProcessSounds(double Now);
	void UpdateAffect(double Now, float Dt, const FBRVitals& V);
	bool UpdateGate(double Now, const FBRVitals& V);
	void UpdateStates(double Now, float Dt);
	void UpdateLook(double Now);
	void UpdateMovement(double Now, float Dt);
	void UpdatePose(double Now, float Dt);
	void SetState(EBRHumanState S, double Now, const TCHAR* Why);
	EBRHumanState Decide(double Now, bool bShots);
	bool Speak(FName Category, double Now);
	void Startle(double Now, float Amp, bool bDuck);
	void Event(double Now, const FVector& From, float FearLevel);
	FVector HeadPos() const;
	FVector ChestPos() const;
	float FacingYaw() const;
	FVector FacingDir() const;
	bool SeesPoint(const FVector& P, float HalfFovDeg) const;
	bool Walkable(const FVector& From, const FVector& To, float& OutZ) const;
	FVector Steer(const FVector& Want, float Speed) const;
	bool MoveAllowed() const;
	FVector ClampToArea(const FVector& P) const;
	float Rand(float Lo, float Hi) { return Rng.FRandRange(Lo, FMath::Max(Lo, Hi)); }

	TWeakObjectPtr<ABRHumanTarget> Target;
	TWeakObjectPtr<UBRBodyPhysComponent> BodyPhys;
	TWeakObjectPtr<UBRVoiceComponent> Voice;
	TWeakObjectPtr<UBRHumanAnimInstance> Anim;
	TWeakObjectPtr<UBRShotSubsystem> Shots;
	FDelegateHandle ShotFiredH, ShotFinishedH, WoundH;
	bool bReady = false;
	bool bMotionWasFrozen = false;

	// personality (0..1), seeded from the home spot + variant (stable across key-H respawns), spec "personality" overrides
	float Compliance = 0.5f, Flight = 0.5f, Timidity = 0.5f, Vocal = 0.5f, Fearful = 1.f, Fidget = 0.5f;
	FRandomStream Rng;
	int32 Episode = 0;

	uint32 PersonSeed = 0;
	FVector Home = FVector::ZeroVector;
	float HomeYaw = 0.f;
	float FwdYawOffset = 90.f;      // mesh forward (component space) as a yaw: facing yaw = actor yaw + this
	float FootOffsetZ = 0.f;        // actor origin above the ground

	// perception
	double NextPercept = 0.0, NextLos = 0.0;
	bool bLos = false, bSeesPlayer = false, bAimedAt = false, bAimSeen = false, bAds = false, bKatana = false;
	float AimTime = 0.f, PlayerDist = 1e9f, PlayerDistPrev = 1e9f, ClosingMs = 0.f;
	float AimThreat = 0.f, PresenceThreat = 0.f, KatanaThreatV = 0.f;
	FVector PlayerEye = FVector::ZeroVector, PlayerGun = FVector::ZeroVector;
	double LastAimT = -100.0, AimOnsetT = -100.0;
	float Habit = 0.f;
	TArray<FHeard> Pending;
	TArray<FShotRec> RecentShots;

	// affect
	float EventFear = 0.f, FearS = 0.f, ShockS = 0.f, PainS = 0.f, PainTarget = 0.f, Sens = 0.f;
	double PainStartT = -1.0, LastEventT = -100.0;
	FVector ThreatLoc = FVector::ZeroVector;

	// wounds
	TArray<FWoundRec> Wounds;
	bool bArmOut[2] = { false, false };
	int8 LegHurtSide = 0;
	float LegHurt = 0.f;

	// states
	double StateT0 = 0.0, FreezeEnd = 0.0, NextPleadT = 0.0, PleadEndT = 0.0, FleeEnd = 0.0, LowFearT = -1.0, NextVoiceT = 0.0;
	double DuckUntil = -1.0, ForcedUntil = -1.0, NextGlanceT = 0.0, GlanceEnd = 0.0, AlertT = -100.0;
	EBRHumanState Forced = EBRHumanState::Calm;
	float DuckAmp = 0.f, BackLeftCm = 0.f;
	bool bShotsContext = false, bWasDown = false, bFellNotified = false, bWoundedNotified = false;

	// mover
	EGoal Goal = EGoal::None;
	FVector GoalPos = FVector::ZeroVector;
	FVector Vel = FVector::ZeroVector;
	FVector SteerDir = FVector::ZeroVector;
	float YawDeg = 0.f, YawRate = 0.f, WantYaw = 0.f;
	bool bWantYaw = false;
	double NextProbe = 0.0, NextWander = 0.0, CalmSince = 0.0;

	// idle life
	double NextGesture = 0.0, GestureEnd = 0.0, NextLook = 0.0, NextShift = 0.0;
	int32 Gesture = -1;
	int8 GestureSide = 1;
	FVector AmbientLook = FVector::ZeroVector;
	float ShiftTarget = 0.f;

	// voice
	TMap<FName, double> LastSaid, LastTry;
	double LastAnySaid = -100.0;
};
