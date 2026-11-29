// WAVE 4 GORE (report phase 6): calibre-realistic dismemberment and cranial destruction for ABRHumanTarget.
//
// One UBRGoreComponent per human target (Config/BRData/Human/human.json "components"). It listens to the target's
// OnWound (WOUND's FBRWoundEvent) and gates on WOUND's SeverJoint (an authored sever point whose bone this hit destroyed)
// + SeverEnergyJ (energy deposited in that body segment) against per-joint thresholds in Config/BRData/Human/gore.json.
// No calibre tags: the thresholds sit above what 9 mm .. 7.62 x 51 can deposit in a limb segment (they essentially never
// sever) and below what a .50 BMG deposits in hands / forearms / feet / shins (report "Modular sections with authored
// caps beat runtime skeletal slicing": no source quantifies severing, so it is gated on energy + bone destruction).
//
// Sever at an authored point (HUMANASSET's 13 sever points, variants.json "sever"):
//   - the distal follower sections are hidden on the body, the joint's stump cap (Leader Pose follower) is shown;
//   - the severed part = HUMANASSET's _sev mesh (+ the further distal sections / caps it still carries) as a new skeletal
//     component on its own ABRGorePart actor, in the current pose, with a physics asset holding exactly the body's
//     bodies / constraints / de Leva masses of that chain, the cut bones' velocities + a share of the bullet momentum;
//   - ABRHumanTarget::OnSever(Joint = the sever bone, Part) is broadcast: BODYPHYS removes the cut bodies from the body's
//     simulation (masses, contacts; a lost leg gives way), BLOOD may follow the stump / part. Bleeding stays WOUND's
//     (the transected vessels are in the same FBRWoundEvent): GORE adds none.
//   - the part is handed to the destruction pipeline at once as a LATENT fragment (UBRDestructionSubsystem::
//     RegisterFragment, material human_flesh, interior faces M_BRH_Flesh) built from its posed skin on a worker; while it
//     flies the posed mesh is refreshed, once it settles it sleeps and goes static (no simulation, no tick). A hit or a
//     blast promotes it to a normal destructible piece (infinite destructibility, CORE's budget / dust eviction).
// Cranial destruction (head sever point + gore.json head threshold, gore level 3): the head section is hidden, the neck
// stump cap shown, the posed head is broken (worker) into scalp + calvarium plates and brain pieces, thrown as
// destruction fragments (SpawnFragment: human_bone / human_brain) with a few % of the deposited energy as kinetic energy
// (no cartoon gibs); BLOOD's spatter comes from the wound event.
// Budgets (gore.json limb.*): severed parts simulating <= maxSimulating (oldest forced to sleep / static), parts alive
// <= maxParts (oldest handed to CORE's piece budget). Sever event cost is logged (BRGORE sever ... gt=ms).
// Gore level: human.json "goreLevel" (0 blood only, 1 + wounds, 2 + dismemberment, 3 everything).
// Console: br.gore.Status / Parts / Sever / Head / Shoot / Suite (BRGoreTest.cpp). Logs: "BRGORE ..." lines.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "Human/BRHumanTypes.h"
#include "Human/BRGoreMesh.h"
#include "BRGoreComponent.generated.h"

class ABRHumanTarget;
class USkeletalMesh;
class USkeletalMeshComponent;
class UPhysicsAsset;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;

/** A severed body part (its own actor so that the human behaviour never sees hits on it). */
UCLASS(NotBlueprintable, Transient)
class BALLISTICRANGEUE_API ABRGorePart : public AActor
{
	GENERATED_BODY()
public:
	ABRGorePart();
	UPROPERTY(VisibleAnywhere) TObjectPtr<USkeletalMeshComponent> Limb;
	UPROPERTY(Transient) TArray<TObjectPtr<USkeletalMeshComponent>> Followers;   // further distal sections / carried caps
};

UCLASS(ClassGroup = (BRHuman), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRGoreComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRGoreComponent();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Bound to ABRHumanTarget::OnWound. */
	void HandleWound(const FBRWoundEvent& W);

	/** Tests: sever at an authored joint ("wrist_l", "knee_r" ...) / destroy the head, bypassing the gate. */
	bool ForceSever(FName JointKey, const FVector& MomentumNs, FString* OutWhy = nullptr);
	bool ForceHead(const FVector& DirWorld, float EnergyJ, FString* OutWhy = nullptr);

	ABRHumanTarget* GetTarget() const { return Target.Get(); }
	FString Describe() const;
	int32 NumPartsAlive() const;
	bool IsJointSevered(FName JointKey) const { return SeveredJoints.Contains(JointKey); }
	bool IsHeadDestroyed() const { return bHeadDone; }
	/** World centres of this target's live severed parts (tests aim at them). */
	void GetPartCentres(TArray<FVector>& Out, TArray<FName>* OutJoints = nullptr) const;

	/** Every live gore component (game thread). */
	static void GetAll(UWorld* World, TArray<UBRGoreComponent*>& Out);
	/** Last sever event game-thread costs (ms), for tests / the bench. */
	static const TArray<float>& SeverCostsMs();
	/** The same without the other areas' OnSever handlers (GORE's own game-thread work per frame of a sever). */
	static const TArray<float>& OwnSeverCostsMs();

	/** Copy of a skeletal mesh's LOD0 for CPU posing (cached per asset; game thread; null without editor data). */
	static BRGore::FSkinSourcePtr SkinSource(const USkeletalMesh* Mesh);

private:
	struct FJoint
	{
		FName Key;            // "wrist_l"
		FName Kind;           // "wrist" (gore.json joints.<kind>)
		FName Bone;           // sever bone = root bone of the distal section ("hand_l")
		FName Proximal, Distal;
		FString StumpCapPath, SevPath;
		float CapRadiusCm = 0.f;
	};
	struct FPart
	{
		TWeakObjectPtr<ABRGorePart> Actor;
		FName Joint, Bone;
		double SpawnT = 0.0, SettleClock = 0.0, LastRegT = -1.0;
		int32 State = 0;                 // 0 hidden (revealed next tick), 1 flying, 2 static
		float MassKg = 0.f;
		int32 Bodies = 0;
		bool bCollideBodies = false;     // PhysicsBody response restored after limb.ignoreBodyS
		bool bReplaced = false;
		bool bRegistered = false;
		bool bWantMesh = false;          // a (new) posed mesh is wanted: built as soon as no job is in flight
		int32 RegJob = 0;                // pending posed-mesh job id (0 none)
		uint64 SpawnFrame = 0;
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;   // last registered posed mesh
		TArray<TWeakObjectPtr<UMaterialInterface>> MeshMats;                  // its material list (slot order, interior last)
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> HideOnReveal;   // body sections hidden when the part appears
		TArray<TWeakObjectPtr<USkeletalMeshComponent>> RevealComps;     // stump cap(s) shown at the same moment
		// built in the reveal frame (spreads the sever's game-thread cost over two frames): further distal sections and the
		// stump caps the part carries (body components to copy the materials from), the frozen idle pose
		TArray<TPair<FName, TWeakObjectPtr<USkeletalMeshComponent>>> PendingFollowers;
		bool bAnimPending = false;
		// the bullet crossed the severed part itself (hand / foot / shin hit): once the part is a latent fragment the same
		// shot is replayed on it through the destruction pipeline (bone-local entry / direction), so it is torn as well
		bool bPendingHit = false;
		FName HitBone;
		FVector HitLocal = FVector::ZeroVector, HitDirLocal = FVector::ForwardVector;
		float HitSpeedMs = 0.f, HitMassKg = 0.f, HitDiamM = 0.f;
	};
	struct FJob;   // worker job (posed mesh / head pieces)

	void Setup();
	void LoadJoints();
	void PrewarmStep();
	const FJoint* FindJointByBone(FName Bone) const;
	const FJoint* FindJoint(FName Key) const;
	/** Sections distal of (and including) Section, in chain order. */
	void DistalSections(FName Section, TArray<FName>& Out) const;
	UPhysicsAsset* PartPhysicsAsset(const FJoint& J);
	USkeletalMesh* LoadMesh(const FString& Path);
	bool DoSever(const FJoint& J, const FVector& MomentumNs, const FVector& HitWorld, FString* OutWhy, const FBRWoundEvent* W = nullptr);
	bool StartHead(const FBRWoundEvent* W, const FVector& DirWorld, float EnergyJ, FString* OutWhy);
	void FinishHead(FJob& J);
	void TickParts(double Now, float Dt);
	void RevealPart(FPart& P);
	void SettlePart(FPart& P, const TCHAR* Why);
	void RequestPartMesh(FPart& P);
	void FinishPartMesh(FJob& J);
	void HandOffPart(FPart& P, const TCHAR* Why);
	void ReplayHit(FPart& P);
	void DestroyPart(FPart& P);
	void OnFragmentReplaced(UPrimitiveComponent* Old, UPrimitiveComponent* New);
	static void EnforceBudgets(UWorld* World, double Now);
	UMaterialInterface* GoreMaterial(int32 Which);   // 0 flesh interior, 1 scalp band, 2 bone, 3 brain, 4 cap MID base
	UMaterialInstanceDynamic* CapMid(UMaterialInterface* Base);
	USkeletalMeshComponent* TakeStumpCap(const FJoint& J, bool bVisible);
	USkeletalMeshComponent* MakeFollower(AActor* OwnerActor, USceneComponent* Parent, USkinnedMeshComponent* Leader, USkeletalMesh* Mesh, FName Name,
	                                     const USkeletalMeshComponent* CopyMatsFrom, bool bVisible, bool bCap);

	TWeakObjectPtr<ABRHumanTarget> Target;
	TArray<FJoint> Joints;
	TMap<FName, FName> SectionProximal;   // distal section -> proximal section ("hand_l" -> "lowerarm_l")
	TSet<FName> SeveredJoints;
	TSet<FName> GoneSections;             // body sections hidden (severed / destroyed)
	TMap<FName, TWeakObjectPtr<USkeletalMeshComponent>> StumpCaps;   // joint -> cap component on the body
	TArray<FPart> Parts;
	TArray<TSharedPtr<FJob, ESPMode::ThreadSafe>> Jobs;
	int32 NextJobId = 1;
	bool bSetup = false, bHeadDone = false, bHeadPending = false;
	int32 PrewarmIdx = 0;
	TArray<FString> PrewarmPaths;
	FDelegateHandle WoundHandle, ReplacedHandle;
	FRandomStream Rng;
	double LastBudgetT = -1.0;
	TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, double>> IgnoringPieces;   // head pieces not yet colliding with physics bodies

	UPROPERTY(Transient) TArray<TObjectPtr<USkeletalMesh>> LoadedMeshes;
	UPROPERTY(Transient) TMap<FName, TObjectPtr<UPhysicsAsset>> PartPAs;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> GoreMats;
	UPROPERTY(Transient) TArray<TObjectPtr<USkeletalMeshComponent>> CapComps;
	/** Stump caps created hidden during the prewarm (one per sever point): a sever only shows one. */
	UPROPERTY(Transient) TMap<FName, TObjectPtr<USkeletalMeshComponent>> CapPool;
	/** One shared wet / bloody MID per cap material (the parameters are the same for every cap). */
	UPROPERTY(Transient) TMap<TObjectPtr<UMaterialInterface>, TObjectPtr<UMaterialInstanceDynamic>> CapMids;
	/** W9 MHGORE: the MetaHuman face's clip / hide materials, loaded by the prewarm (first cut / head event). */
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> MHKeep;
	bool bMHPrewarmed = false;
	double MHPrewarmNextT = 0.0;
};
