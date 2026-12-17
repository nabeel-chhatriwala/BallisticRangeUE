// BRHostileTypes.h — W13 HOSTILE (wave 13 campaign): internal types of UBRHostileComponent (Human/BRHostileComponent.h, LEAD's
// contract) and the player agent (Campaign/BRPlayerAgentComponent.h): the hostile.json config, the per-person state (pimpl,
// also the brain driver), held items, the fire model. OWNER: W13 HOSTILE. Not a contract: other areas use the contract headers.
#pragma once

#include "CoreMinimal.h"
#include "Human/BRHostileComponent.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanAnim.h"

class ABRHumanTarget;
class UBRHumanBrainComponent;
class UBRHumanAnimInstance;
class USceneComponent;
class UPrimitiveComponent;
class FJsonObject;

DECLARE_LOG_CATEGORY_EXTERN(LogBRHostile, Log, All);

/** hostile.json (Config/BRData/Campaign/hostile.json), reloaded when any BRData file changes. Rows: [Recruit, Agent, Veteran]. */
struct FBRHostileCfg
{
	int32 Version = -1;
	bool bEnabled = true;
	TSharedPtr<FJsonObject> Json;

	struct FCarryTiming
	{
		float Draw[3] = { 0.6f, 0.4f, 0.25f };
		float Aim[3] = { 0.5f, 0.25f, 0.15f };
		float Unsling[3] = { 0.f, 0.f, 0.f };
	};
	struct FWeapon
	{
		TMap<FName, FCarryTiming> Carry;            // concealed | holstered | low_ready | slung | aimed
		FVector2D Interval[3] = { FVector2D(1.2, 1.8), FVector2D(0.7, 1.1), FVector2D(0.4, 0.7) };
		float SigmaMrad = 50.f;
		FName Gun = TEXT("p17");
		float MvMs = 360.f;
		FString Caliber = TEXT("9x19");
		// player damage by zone
		float DmgVest = 10.f, DmgUnprot = 30.f, DmgLimb = 20.f, DmgHead = 100.f;
	};
	TMap<FName, FWeapon> Weapons;                   // pistol | rifle | sniper
	float TelegraphScale[3] = { 1.4f, 1.f, 0.8f };
	FVector2D TelegraphDefault = FVector2D(1.2, 2.0);
	FVector2D SecurityCheckS = FVector2D(5.0, 10.0);
	FVector2D GlanceS = FVector2D(2.0, 4.0);
	float CommandFactor = 1.f, AimedFactor = 0.5f, AimedEveryS = 2.f;
	FVector2D StanddownS = FVector2D(1.4, 2.0);
	float DropAtFrac = 0.55f;
	FVector2D HesitateS = FVector2D(2.0, 3.5);
	float CommandRadiusM = 40.f;
	float AccDifficulty[3] = { 1.6f, 1.f, 0.7f };
	float MovePenalty = 0.5f, FirstShotPenalty = 0.25f, HurtPenalty = 0.8f;
	float NearMissM = 2.5f;
	// player
	float MaxHealth[3] = { 150.f, 100.f, 70.f };
	float VestCover = 0.82f;
	float DamageScale[3] = { 0.65f, 1.f, 1.25f };
	float RegenPerS[3] = { 4.f, 0.f, 0.f };
	float RegenDelayS = 8.f;
	float SuppNearMiss = 0.35f, SuppHit = 0.6f, SuppDecayS = 2.5f;
	float CommandRepeatS = 2.f;
	TArray<FName> CommandCycle = { TEXT("drop"), TEXT("hands"), TEXT("down") };
	float NpcBodyWidthCm = 45.f;
	bool bCiviliansHearShots = true;
	bool bRoundsDamageWorld = true;   // hostile rounds that strike cover / the ground go through the destruction path
	float MoveStallS = 4.f, MoveTimeoutK = 3.f, MoveTimeoutMinS = 8.f;
	bool bDetailTrustsAgent = true;   // the VIP / agents never fear the player / agents; a scripted move wins over fear for them   // scripted moves: give up after no progress / too long
	FVector2D HitFlinchS = FVector2D(0.45, 0.8);   // a hit on an attacker delays its draw / next shot (startle + flinch)
	float HitFlinchPerKJ = 0.25f;                  // ... + this many s per kJ deposited (a rifle hit staggers longer)
	FBRHeldPoseTuning Pose;                          // shared tuning (per item: grip / tilt / support from "items")
	struct FItem
	{
		FName Kind = TEXT("prop");                   // weapon | prop
		FName Gun;
		FVector GripCm = FVector(8.5, 1.0, 2.6);
		float TiltDeg = 18.f, MassKg = 1.f, SupportFwdCm = 30.f;
		TSharedPtr<FJsonObject> Json;
	};
	TMap<FName, FItem> Items;

	const FWeapon* Weapon(FName W) const { return Weapons.Find(W); }
	const FItem* Item(FName I) const { return Items.Find(I); }
};
const FBRHostileCfg& BRHostileCfg();

inline FVector BRHostileYawDir(float Deg)
{
	const float R = FMath::DegreesToRadians(Deg);
	return FVector(FMath::Cos(R), FMath::Sin(R), 0.0);
}

/** Held item kinds (FBRPoseIntent::HeldKind). */
namespace BRHeld
{
	enum EKind : uint8 { None = 0, Pistol = 1, Rifle = 2, Sniper = 3, Phone = 4, Camera = 5, Radio = 6, Wallet = 7, Tool = 8, Charge = 9 };
	uint8 KindOf(FName Item);
	bool IsWeapon(FName Item);
	/** Where the item rides: in the strong hand, at the waistband (holstered: visible), on the sling (chest), hidden. */
	enum class EMount : uint8 { Hidden, Hand, Waist, Sling };
}

/** Per-person runtime state of UBRHostileComponent (pimpl) + the brain driver. Game thread only. */
struct FBRHostileImpl : public IBRBrainDriver
{
	UBRHostileComponent* Owner = nullptr;
	TWeakObjectPtr<ABRHumanTarget> Human;
	TWeakObjectPtr<UBRHumanBrainComponent> Brain;

	// spec (SCHEMA.md "arm")
	FName Weapon;                    // pistol | rifle | sniper | None
	FName Prop;                      // phone | camera_long | radio | wallet | tool | None
	FName Carry = TEXT("concealed"); // concealed | holstered | low_ready | slung | aimed
	FName TargetName = TEXT("player");
	FName Behaviour = TEXT("attack");// attack | standdown | passive | flee
	bool bManual = false;
	FVector2D Delay = FVector2D(2.0, 5.0);
	FVector2D Telegraph = FVector2D(-1.0, -1.0);
	float StanddownP = 0.f;
	float StanddownAimP = -1.f;      // spec "standdownAim": per aimedEveryS aimed at (-1 = standdown x aimedFactor)
	FName Stance = TEXT("stand");    // stand | kneel | prone
	float AccuracyMul = 1.f;
	float SpeedMul = 1.f;
	int32 Difficulty = 1;
	FRandomStream Rng;

	// state machine
	double StateT0 = 0.0;            // when the current state started
	double NextT = -1.0;             // when the current state's timed step happens (-1 = none)
	double AutoT = -1.0;             // auto trigger: when the telegraph starts (-1 = none / manual)
	double FireNextT = -1.0;         // next shot while Aiming / Firing
	double DropT = -1.0;             // StandingDown: when the weapon leaves the hand
	bool bHeld = false;              // Hold(true)
	double HoldT0 = 0.0;
	bool bThreatStarted = false;
	double NextAimRollT = 0.0;
	double HesitateUntil = -1.0;
	double LastCmdT = -100.0;
	FName LastCmd;
	bool bKneelOnSurrender = false;
	bool bDownLogged = false;
	TWeakObjectPtr<AActor> TargetActor;
	bool bTargetResolved = false;

	// cues (telegraph / concealed)
	double NextSecurityT = 0.0, SecurityEndT = -1.0;
	double NextGlanceT = 0.0, GlanceEndT = -1.0;
	FVector GlanceAt = FVector::ZeroVector;
	bool bNervous = false;

	// scripted movement
	bool bMoving = false;
	FVector MoveGoal = FVector::ZeroVector;
	float MoveSpeedMs = 1.4f;
	double MoveStartT = 0.0;
	bool bFaceTarget = true;
	float MoveStartDist = 0.f, MoveBestDist = -1.f;  // stall detector (cm)
	double MoveProgressT = 0.0, MoveActiveS = 0.0, MoveLastT = 0.0;
	void GiveUpMove(const TCHAR* Why);

	// spec "lookAt": "<actor>" (a rally crowd watching the speaker): resolved lazily, no cost when absent
	FName LookAtName;
	TWeakObjectPtr<AActor> LookAtActor;
	double NextLookResolveT = 0.0;
	FVector LookAtPoint() const;

	// held item
	BRHeld::EMount Mount = BRHeld::EMount::Hidden;
	TWeakObjectPtr<USceneComponent> ItemRoot;        // attached to hand_r / pelvis / spine (one scene root + mesh parts)
	FName ItemBuilt;                                 // what ItemRoot holds
	TArray<TWeakObjectPtr<AActor>> Dropped;          // dropped physics props (destroyed with the person)
	TWeakObjectPtr<AActor> ChargeActor;              // "charge": the live explosive spawnable carried at the chest
	bool bChargeSpawned = false;
	FVector MuzzleLocal = FVector(40, 0, 6);         // item space (cm): muzzle
	float ItemStockCm = 25.f, ItemBoreUpCm = 6.f;
	double ReachUntil = -1.0;                        // civilians: hand into the jacket before an item appears
	bool bPropHidden = false;                        // an unarmed person's prop stays in the pocket until StartThreat (the reach)
	FName ReachItem;

	// fire model bookkeeping
	struct FPendingShot
	{
		double At = 0.0;
		FVector Muzzle = FVector::ZeroVector, Dir = FVector::ForwardVector, Impact = FVector::ZeroVector, PassPoint = FVector::ZeroVector;
		TWeakObjectPtr<AActor> Target, HitActor;
		bool bHit = false, bNearMiss = false, bTargetIsPlayer = false;
		FName Zone;
		float Damage = 0.f;
		FName Weapon;
		FHitResult WorldHit;
		bool bWorldHit = false;
	};
	TArray<FPendingShot> Pending;
	FDelegateHandle WoundH;
	double FlinchUntil = -1.0;
	void OnWound(const struct FBRWoundEvent& W);

	// perf
	static double GTickMs;
	static int32 GTicks;

	// ── IBRBrainDriver ──
	virtual bool BrainNoFear() const override;
	virtual bool BrainIdleMoves() const override { return false; }
	virtual bool BrainMoveGoal(FVector& OutGoal, float& OutSpeedMs) const override;
	virtual void BrainMoveDone(bool bArrived) override;
	virtual bool BrainFaceYaw(float& OutYawDeg) const override;
	virtual bool BrainLook(FVector& OutWorld) const override;
	virtual void BrainAffect(FBRHumanAffect& InOut) const override;
	virtual void BrainPose(FBRPoseIntent& InOut) const override;
	virtual bool BrainTrustsPlayer() const override;

	// ── helpers (BRHostileComponent.cpp) ──
	double Now() const;
	bool IsArmed() const { return !Weapon.IsNone(); }
	AActor* ResolveTarget();
	FVector TargetAimPoint(AActor* T) const;
	FVector EyePos() const;
	const FBRHostileCfg::FCarryTiming* CarryTiming() const;
	float DrawTime() const;
	float AimTime() const;
	FVector2D FireInterval() const;
	float TelegraphTime();
	void Tick(float Dt);
	void UpdateCues(double T);
	void UpdateMount();
	void BeginStanddown(const TCHAR* Why);
	void RollStanddown(float P, const TCHAR* Why);
	void Say(FName Category, float Prio = 0.6f) const;

	// ── items (BRHostileItems.cpp) ──
	void EnsureItem();
	void DestroyItem();
	void DropItem(const TCHAR* Why);
	FTransform MuzzleWorld() const;
	FVector FacingDir() const;

	// ── fire model (BRHostileFire.cpp) ──
	void FireShot();
	void UpdatePending(double T);
	/** A person hit by a hostile round collapses WITHOUT a wound (story rule): BODYPHYS collapse through a vitals override. */
	static void CollapseNoWound(ABRHumanTarget* V, const TCHAR* Why);

	// ── tests / contact sheets (br.hostile.Pose): a fixed pose + item in the hand, the state machine untouched ──
	FName DebugPose;
	FVector DebugAim = FVector::ZeroVector;
	static void SetDebugPose(UBRHostileComponent* C, FName Pose);
	static void SetLookAt(UBRHostileComponent* C, AActor* A);
};

/** Registry of live components (console / tests). */
namespace BRHostileReg
{
	void All(const UWorld* W, TArray<UBRHostileComponent*>& Out);
	const TCHAR* StateName(EBRThreatState S);
}

namespace BRHostileFire
{
	/** Hit roll statistics of the fire model (br.hostile.HitTest): fraction of hits of N simulated shots of Weapon at a target at DistM. */
	float SimulateHitRate(UWorld* W, FName Weapon, int32 Difficulty, float DistM, bool bCover, int32 N, const FVector* MuzzleOverride = nullptr, const FVector* TargetOverride = nullptr);
	/** Player body model: does the ray (world) hit the player's body (stance-aware)? Out: impact point + zone. */
	bool RayHitsPlayerBody(UWorld* W, const FVector& From, const FVector& Dir, FVector& OutImpact, FName& OutZone, float& OutAlong, FVector& OutPass);
}

namespace BRHostileItems
{
	/** Builds the held item's components on Human (root attached per Mount). Returns the root. */
	USceneComponent* BuildHeld(ABRHumanTarget* Human, FName Item, FVector& OutMuzzleLocal, float& OutStockCm, float& OutBoreUpCm);
	/** The item's grip transform relative to hand_r (hand frame from the knuckles + hostile.json grip). */
	bool HandGripTransform(ABRHumanTarget* Human, FName Item, FTransform& OutRel);
	/** Spawns the dropped physics prop of Item at World (spawnable br_held_<item>, destructible). */
	AActor* SpawnDropped(UWorld* W, FName Item, const FTransform& World, const FVector& Vel);
}

/** Player agent helpers (Campaign/BRPlayerAgentComponent.cpp). */
namespace BRPlayerAgent
{
	/** The fire model passes the traced impact point for the next ApplyHit (zone from the real point instead of a roll). */
	void SetNextImpact(const FVector& ImpactWorld, FName Zone);
	bool IsGod();
}
