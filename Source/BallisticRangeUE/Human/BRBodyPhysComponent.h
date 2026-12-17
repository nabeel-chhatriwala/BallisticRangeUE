// WAVE 4 BODYPHYS (report phase 3): always-on Physics Control powered ragdoll for ABRHumanTarget.
//
// One UBRBodyPhysComponent per human target (created from Config/BRData/Human/human.json "components"). It owns a
// UPhysicsControlComponent that it ticks MANUALLY right after the body mesh (same TG_PrePhysics group, tick
// prerequisite on the mesh: the documented "missing bone data" pitfall), so it can read the idle-animation targets,
// layer its reactions on them and then apply the controls:
//   - every physics-asset body simulated (body modifiers), parent-space angular motors on every joint with the idle
//     animation as target, weak world-space support on the pelvis (+ chest) while the target can stand;
//   - per hit (FBRWoundEvent via ABRHumanTarget::OnWound): the real deposited momentum as an impulse at the entry point
//     (N*s x 100 = kg*cm/s), a local tone drop on the hit body and its parent, a bilateral startle at U(70,120) ms
//     (none for CNS hits), a protective response from ~200 ms (hand to the wound, hunch), structural give-way,
//     CNS flaccid collapse in the same frame, circulatory / hypovolemic collapse keyed to FBRVitals (legs first),
//     passive ragdoll with joint damping when unconscious / dead, weak movement while lying conscious, sleep when settled.
// Every number lives in Config/BRData/Human/reactions.json (cached per BRData::Version(); sources cited there).
// Logs: "BRBODYPHYS ..." lines. Console (BRBodyPhysTest.cpp): br.human.TestHit / TestVitals / PhysSuite / PhysInfo.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRHumanTypes.h"
#include "BRBodyPhysComponent.generated.h"

class ABRHumanTarget;
class UBRHumanAnimInstance;
class UAnimSequence;
class UPhysicsControlComponent;
class USkeletalMeshComponent;
class UPrimitiveComponent;
class AActor;
class UPhysicalMaterial;
struct FHitResult;
struct FBRBodyPhysCfg;

/** Reaction state of one body. */
enum class EBRBodyMode : uint8
{
	Off,        // not set up yet (waiting for the mesh / the spawner's ground snap)
	Standing,   // powered idle; hit reactions layer on top
	GiveWay,    // structural / lower-cord loss: a leg (or both) buckles, the upper body stays active
	Collapse,   // circulatory / hypovolemic / unconscious collapse profile (legs first)
	Flaccid,    // CNS: every motor zero in the same frame, passive joint damping only
	Kneel,      // psychological stop: a controlled (voluntary-looking) drop, strengths kept high
	Down,       // on the ground: conscious = weak tone + small movements, else passive
	Settled,    // asleep: controls off, bodies sleeping (woken by the next hit)
	Animated    // WAVE 8: healthy and animation-driven (kinematic bodies follow the pose; the brain moves the actor); a hit switches to Standing
};
const TCHAR* BRBodyModeName(EBRBodyMode M);

/** Muscle groups (each control belongs to one). */
enum class EBRBodyGroup : uint8 { Spine, Head, ArmL, ArmR, LegL, LegR, Num };

/** Telemetry for the automated tests (br.human.PhysSuite): per-tick samples + event times (world seconds). */
struct FBRBodyPhysProbe
{
	struct FSample
	{
		float T = 0.f;                 // world seconds
		FVector3f Com = FVector3f::ZeroVector, ComVel = FVector3f::ZeroVector;   // cm, cm/s
		float PelvisZ = 0.f, HeadZ = 0.f, ShoulderElev = 0.f, NeckFlexDeg = 0.f;
		FVector3f FootL = FVector3f::ZeroVector, FootR = FVector3f::ZeroVector;
		FVector3f BallL = FVector3f::ZeroVector, BallR = FVector3f::ZeroVector;
		uint8 Mode = 0;
	};
	bool bOn = false;
	TArray<FSample> S;
	double HitT = -1.0, StartleT = -1.0, StartleEndT = -1.0, ProtectT = -1.0, CollapseT = -1.0, GroundT = -1.0, SettleT = -1.0;
	FName GroundBone;
	FVector HitDir = FVector::ForwardVector;
	float HitNs = 0.f;                 // applied impulse magnitude (N*s)
	float MassKg = 0.f;                // simulated mass
	void Reset() { *this = FBRBodyPhysProbe(); }
};

UCLASS(ClassGroup = (BRHuman), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRBodyPhysComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRBodyPhysComponent();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Bound to ABRHumanTarget::OnWound / OnIncap / OnDeath (tests call them directly). */
	void HandleWound(const FBRWoundEvent& W);
	void HandleIncap(FName Cause, bool bInstant);
	void HandleDeath();
	/** GORE: a limb / the head came off at Joint (bone whose parent joint is the sever point). */
	void HandleSever(FName Joint, USkeletalMeshComponent* Part);
	/** W11 MOTION: SLICE (katana) sever: the cut bodies leave the ragdoll (DetachSubtree: their bones stay attached with the
	 *  animated pose under SLICE's clipped / hidden sections) + the same reaction as a GORE sever (leg -> give-way, head ->
	 *  flaccid, arm -> unusable). Returns true if bodies were detached. */
	bool HandleSliceSever(FName Joint);

	/** Tests: use these vitals instead of the target's (WOUND's physiology may not exist yet). */
	void SetVitalsOverride(const FBRVitals& V) { VitalsOverride = V; bVitalsOverride = true; }
	void ClearVitalsOverride() { bVitalsOverride = false; }
	FBRVitals* GetVitalsOverride() { return bVitalsOverride ? &VitalsOverride : nullptr; }

	bool IsReady() const { return Mode != EBRBodyMode::Off; }
	EBRBodyMode GetMode() const { return Mode; }
	ABRHumanTarget* GetTarget() const { return Target.Get(); }
	/** Mass-weighted centre of mass of the simulated bodies (world cm), its velocity (cm/s) and the total mass. */
	FVector GetCom(FVector* OutVel = nullptr, float* OutMassKg = nullptr) const;
	/** Nearest ancestor bone (inclusive) that owns a physics-asset body. */
	FName BodyBoneFor(FName Bone) const;
	FString Describe() const;
	/** WAVE 5: the motor program in force (for tests / logs): "idle", "flinch", "cord", "hemorrhagic", "cns", ... */
	FName GetProgram() const { return Program; }
	FBRBodyPhysProbe Probe;

	// ---- WAVE 8 BEHAVIOR ----
	/** Healthy, animation-driven (kinematic bodies): the brain may move the actor. */
	bool IsAnimated() const { return Mode == EBRBodyMode::Animated; }
	/** The brain may walk / turn the actor (animated and not blending back from physics). */
	bool CanLocomote() const { return Mode == EBRBodyMode::Animated; }
	/** True while a physics -> animation blend runs (the body is still simulated). */
	bool IsReturning() const { return ReturnT0 >= 0.0; }
	/** Animated -> powered ragdoll now (hit, blast, collapse). Returns true if it switched. */
	bool EnsurePhysics(const TCHAR* Why);
	/** The mover's current velocity (world cm/s): the bodies keep it when physics takes over (a running body falls forward). */
	void SetAnimatedVelocity(const FVector& V) { AnimVel = V; }
	double GetLastHitTime() const { return LastHitT; }
	/** SLICE / GORE: the bodies of RootBone's subtree leave the simulation (controls, constraints, collision, mass) but their
	 *  bones stay attached to the remaining body with their animated local pose (never collapse to the origin). */
	bool DetachSubtree(FName RootBone);
	/** Mesh forward in component space (anatomical frame check). */
	FVector GetForwardCS() const { return FwdCS; }

	/** Global substepping refcount (all awake human targets): applied from reactions.json solver.*. */
	static int32 NumAwake();
	static void SetSubstepOverride(int32 Mode);   // -1 = data, 0 = force off, 1 = force on

protected:
	UFUNCTION()
	void OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

private:
	struct FCtl
	{
		FName Name;                 // physics control name
		FName Bone, ParentBone;     // child body bone / parent body bone (none for world-space)
		FName Type;                 // bone type ("spine", "thigh", "upperarm" ...) for pose terms
		EBRBodyGroup Group = EBRBodyGroup::Spine;
		int8 Side = 0;              // -1 left, +1 right, 0 centre
		uint8 Kind = 0;             // 0 parent-space, 1 pelvis support, 2 chest support, 3 reach
		int32 ChainCount = 1;       // bodies of the same type on this side (chain terms are split over them)
		bool bChainHead = true;     // first body of its type from the root (the anatomical joint of a split segment)
		bool bSevered = false;      // its body (or parent body) was cut off: control destroyed, skipped everywhere
		float BaseAngHz = 0.f, BaseLinHz = 0.f;
		float LoadScale = 1.f;      // sqrt(I_load / I_eff): Hz in the data = natural frequency of the loaded joint
		// local tone drop (hit on this body or its child)
		double DropT0 = -1.0; float DropDepth = 1.f, DropRecS = 0.2f;
		// writhe noise (lying conscious)
		float WrPeriod = 2.f, WrPhase = 0.f;
		// applied (to skip redundant updates)
		float AppAng = -1.f, AppLin = -1.f, AppDamp = -1.f;
		float AppVelMul = -1.f;     // W11 MOTION: applied animation target-velocity multiplier of the damping
		FQuat AppQ = FQuat::Identity; FVector AppPos = FVector::ZeroVector; bool bAppTarget = false;
	};
	struct FReach
	{
		bool bOn = false;
		double T0 = 0.0;
		FName WoundBone;
		FVector LocalPos = FVector::ZeroVector, LocalNormal = FVector::ZeroVector;   // wound in bone space
		float Weight = 1.f;
	};
	struct FStartle
	{
		double T0 = -1.0; float Dur = 0.2f; float Amp = 1.f;
	};

	bool SeverImpl(FName Joint, USkeletalMeshComponent* Part, bool bForceDetach);
	void TrySetup();
	void BuildControls();
	void ApplyMasses();
	void ApplySolverSettings();
	const FBRBodyPhysCfg& C() const;
	FBRVitals CurVitals() const;
	void UpdateMode(double Now, const FBRVitals& V);
	void EnterMode(EBRBodyMode M, double Now, const TCHAR* Why);
	void ComputeTones(double Now, const FBRVitals& V, float OutG[(int32)EBRBodyGroup::Num], float& OutSupport, float& OutPassive) const;
	FQuat PoseOffset(const FCtl& Ct, double Now, const FBRVitals& V) const;
	FVector PelvisDropOffset(double Now) const;
	void UpdateReach(double Now, const FBRVitals& V, float ArmTone[2]);
	void ApplyAll(double Now, float Dt, const FBRVitals& V);
	void UpdateSettle(double Now, float Dt, const FBRVitals& V);
	void Sleep(double Now);
	void SetSleepMultiplier(float Mul);   // <= 0: the asset's own value
	double SleepCheckT = 0.0;
	int32 ReSleeps = 0;
	void Wake(double Now);
	void SetGroundNotify(bool bOn);
	void RecordProbe(double Now);
	void AcquireAwake();
	void ReleaseAwake();
	bool IsConscious(const FBRVitals& V) const { return V.State == EBRConsciousness::Alert || V.State == EBRConsciousness::Impaired; }
	/** Conscious and able to act: vitals Alert / Impaired, not dead, no CNS incapacitation (a CNS hit is unconscious
	 *  whatever the vitals say this frame). */
	bool Conscious(const FBRVitals& V) const { return IsConscious(V) && !bDead && !bCNS; }
	FVector CompAxis(int32 Which) const;   // 0 forward, 1 up, 2 right (world, from the component)

	TWeakObjectPtr<ABRHumanTarget> Target;
	TWeakObjectPtr<USkeletalMeshComponent> Body;
	UPROPERTY(Transient)
	TObjectPtr<UPhysicsControlComponent> PC;
	TArray<FCtl> Ctls;
	TMap<FName, int32> CtlOfBone;          // parent-space control index by child bone
	TMap<FName, FName> BodyParent;         // body bone -> parent body bone
	TArray<FName> BodyBones;
	FName PelvisBone, ChestBone, HeadBone, HandBone[2], FootBone[2], ShoulderBone[2];
	FVector FwdCS = FVector(0, 1, 0);      // anatomical forward in component space (checked against hand_l -> hand_r)
	int32 ReachCtl[2] = { INDEX_NONE, INDEX_NONE };
	int32 SupportCtl = INDEX_NONE, ChestCtl = INDEX_NONE;
	FReach Reach[2];
	FStartle Startle;
	double ProtectT0 = -1.0;               // protective response onset (world s)
	float ProtectAmp = 0.f;
	double ModeT0 = 0.0;
	EBRBodyMode Mode = EBRBodyMode::Off;
	double SpawnT = -1.0;
	FVector SpawnLoc = FVector::ZeroVector;
	// collapse parameters sampled at onset
	float ColLegS = 0.2f, ColSpineS = 0.4f;
	// structural / cord: per-group lock (1 = intact; ramps to the lock value)
	float GroupLock[(int32)EBRBodyGroup::Num] = { 1, 1, 1, 1, 1, 1 };
	double GroupLockT0[(int32)EBRBodyGroup::Num] = { -1, -1, -1, -1, -1, -1 };
	bool bArmUnusable[2] = { false, false };
	int8 GiveWaySide = 0;                  // -1 left / +1 right leg gave way (the body falls toward it), 0 both / none
	TArray<TPair<FName, TPair<FName, FName>>> NoColCtls;   // inert collision-filter controls (name, bone pair)
	TSet<FName> SeveredBones;
	bool bCNS = false, bDead = false, bIncap = false;
	FName IncapCause;
	bool bAwake = false;
	bool bSubWant = false;   // W12 MOTION: counted in the substepping demand
	void UpdateSubWant();
	bool bGroundNotify = false;
	float SettleTimer = 0.f;
	float ToneS = 1.f;                     // Vitals.Tone ramped by BODYPHYS (WOUND publishes a step target)
	float CachedMassKg = 0.f;
	int32 CfgVersion = -1;
	FRandomStream Rng;
	bool bVitalsOverride = false;
	FBRVitals VitalsOverride;
	int32 WoundsSeen = 0;
	// divergence guard
	TArray<FTransform> GuardSnapshot;
	double GuardSnapT = -1.0;
	TArray<double> GuardRestores;
	void GuardDivergence(double Now);
	// ---- W11 MOTION: settle / sleep of every body (not only the pelvis) ----
	/** Max linear (cm/s) and angular (rad/s) speed over the simulated bodies. */
	float MaxBodySpeed(float* OutAngRadS = nullptr) const;
	/** True when every body is still (or only vibrates in place) for the settle hold time. */
	bool AllBodiesStill(double Now, float Dt);
	TArray<FVector> StillRef;              // body positions at the start of the still window
	double StillRefT = -1.0;
	int32 SlowAwakeChecks = 0;             // settled: consecutive 0.5 s checks that found an awake but slow body
	// W11 MOTION (integration fix): calm COM test of a slumped / rocking corpse; sleep entry without the joint-damping drop
	float CalmTimer = 0.f;                 // down + passive: time the COM has been slower than settle.calmComCmS
	double SleepT0 = -1.0;                 // when Sleep() ran (after-sleep watch)
	bool bCtlOffPending = false;           // controls (passive damping) stay on until the bodies are asleep
	int32 SleepTicks = 0, SleepAwakeTicks = 0, SleepFirstAsleep = -1, SleepReSleeps = 0;
	void SettledWatch(double Now);
	void ControlsOff();

	// ---- WAVE 8 BEHAVIOR ----
	void EnterAnimated(double Now, const TCHAR* Why);
	void UpdateAnimated(double Now, float Dt, const FBRVitals& V);
	bool WantReturn(double Now, const FBRVitals& V) const;
	void SetBodyDamping(float Lin, float Ang);
	void ApplyContactMaterial();
	void CollectSubtree(FName RootBone, TArray<FName>& OutCut, TArray<FName>& OutTops) const;
	void RemoveControlsOf(const TArray<FName>& Cut);
	UPROPERTY(Transient)
	TObjectPtr<UPhysicalMaterial> ContactMat;
	TArray<FVector2f> AssetDamping;        // per BodyBones entry: the asset's (linear, angular) damping
	FVector AnimVel = FVector::ZeroVector;
	double LastHitT = -1.0;
	double ReturnT0 = -1.0;                // physics -> animation blend start (world s), -1 = none
	double KneelLieT0 = -1.0;              // psych / weakening kneel: when the lie-down starts
	int32 DampState = -1;                  // 0 stand, 1 fall, 2 down (applied body damping)
	double PhysT0 = -1.0;                  // when the powered ragdoll last took over from the animation (-1: always physics)
	// Preserve each contact point when several hits arrive on the first simulated frame.
	struct FPendingImpact
	{
		FVector Impulse, Point;
		FName Bone;
	};
	TArray<FPendingImpact> PendingImpacts;
	// Brief voluntary withdrawal and recovery layered on the powered joints.
	struct FWithdrawal
	{
		double Onset = -1.0;
		EBRBodyGroup Group = EBRBodyGroup::Spine;
		float Forward = 0.f, Right = 0.f, Twist = 0.f, Side = 0.f, Gain = 0.f;
	};
	FWithdrawal Withdrawal[3];
	int32 NextWithdrawal = 0;

	// ---- WAVE 5 MOTION ----
	UPROPERTY(Transient)
	TMap<FString, TObjectPtr<UAnimSequence>> ClipCache;
	TWeakObjectPtr<UBRHumanAnimInstance> Anim;
	UAnimSequence* Clip(const FString& Path);
	UAnimSequence* PickClip(const TArray<FString>& Paths);
	void SetupAnim();
	void ScheduleReact(const FBRWoundEvent& W, bool bReactive);
	void StartFall(double Now, bool bConsciousFall, const TCHAR* Why);
	void SetProgram(FName P);
	FName Program = TEXT("idle");
	bool bAnimReady = false;
	// pending hit-reaction clip (starts at the startle onset)
	double ReactAt = -1.0;
	TWeakObjectPtr<UAnimSequence> ReactClip;
	float ReactAmp = 1.f, ReactRate = 1.f;
	FVector LastHitDir = FVector::ForwardVector;   // bullet travel direction of the last wound (world)
	// life (idle breathing / sway), per body
	float BreathHz = 0.25f, BreathPh = 0.f, SwayPeriod = 8.f, SwayPh = 0.f, DriftPh[3] = { 0, 1.3f, 2.7f };
	// injury classification (WOUND flags): spinal cord below C3 only = conscious, legs fail (not a CNS drop)
	bool bCordOnly = false, bWoundCNS = false;
	bool bFallConscious = false;
	float WeakStartTone = 1.f;
};
