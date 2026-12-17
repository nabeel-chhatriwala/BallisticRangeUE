// W4 BLOOD: per-target blood (report phases 4 + 5). Owned by BLOOD. Created by ABRHumanTarget from Human/human.json
// "components" ("BRBloodComponent"); talks to the other areas only through ABRHumanTarget (OnWound, Vitals, bind-pose
// helpers).
//
//  * OnWound: back-spatter at the entry, forward spatter at the exit (UBRBloodSubsystem), capsule splats into the
//    character's WoundMask / BloodMask render targets through bind-pose position maps (body + every clothing section:
//    clothing holes punch through the layer the bullet crossed), entry / exit wound plugs on the hit bones, bleed sites.
//  * Every tick: external outflow = Vitals.ExternalBleedMlMin exactly, distributed over the open external bleeds (hole
//    area x kind weight); arterial sites spurt at the heart rate with Bernoulli exit speed from the instantaneous
//    pressure (shrinking with MAP); venous / capillary sites run down the skin along gravity in reference space (rivulets
//    painted into the BloodMask) or soak the covering clothing (wicking, capacity), and drip from the low point.
//  * Masks (2 x RGBA8 per mesh, allocated on the first hit): WoundMask R depth, G bruise / abrasion, B fresh blood,
//    A burn / stipple; BloodMask R wet film / soak, G spatter dots, B clotted, A reserved. Sub-rectangle canvas draws,
//    batched once per frame, AlphaComposite blending (RGB additive; A over).
#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRHumanTypes.h"
#include "BRBloodComponent.generated.h"

class ABRHumanTarget;
class USkeletalMeshComponent;
class UStaticMeshComponent;
class UTexture2D;
class UTextureRenderTarget2D;
class UMaterialInstanceDynamic;
namespace BRBlood { struct FPosMap; }
class UBRMHFaceComponent;

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRBloodComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRBloodComponent();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** OnWound handler (also callable directly by tests). */
	void HandleWound(const FBRWoundEvent& W);
	/** OnSever (GORE): openings on the severed subtree move to the stump (parent bone, at the joint), uncovered; wound
	 *  plugs on the subtree move to the severed Part (same bone on its mesh; removed when there is no Part, e.g. the
	 *  head); the stump edge gets a torn / bruised, fresh-blood ring in the masks; drips / rivulets avoid the lost limb. */
	void HandleSever(FName Joint, USkeletalMeshComponent* Part);
	/** Blood that landed on this target (spatter / spurts from itself or a neighbour): spatter dots in the BloodMask. */
	void AddSurfaceBlood(const FVector& WorldPos, FName Bone, float Ml, const FVector& VelCms = FVector::ZeroVector, const FVector& NormalWorld = FVector::ZeroVector);
	FString Describe() const;
	int32 GetLedger() const { return LedgerId; }

	// ─── tests (br.blood.*) ───────────────────────────────────────────────────────────────────────────────────────
	/** Test-only physiology when no WOUND vitals component drives Vitals (br.blood.TestWound): pressure-driven leaks of the
	 *  fabricated bleeds, Q = 0.3 A sqrt(2 MAP / rho) capped by the vessel baseline (report "Leaks"), MAP flat to 20 % loss. */
	bool bFakeVitals = false;
	/** Seam check: reads the masks back, compares texels on both sides of UV seams that map to the same reference point. */
	FString RunSeamTest(int32 PaintSplats = 0);
	/** Splat cost: N capsule splats on the body (game-thread ms + drawn texels). */
	FString RunSplatBench(int32 N);
	/** Canvas / blend sanity check: splat debug modes into a small RT, read back (posmap binding, RGB add, alpha). */
	FString RunCanvasTest();
	/** Number of mask sets (body + sections) and whether their position maps are ready. */
	int32 NumMaskSets() const { return Sets.Num(); }
	bool MasksReady() const;

	// ─── W9 MHGORE (ADD): MetaHuman head (UBRMHFaceComponent, MHRIG) ──────────────────────────────────────────────
	/** Binds a MetaHuman face: one more mask set ("mhskin") over the face's skin slots (every LOD slot), position map
	 *  baked from the face's LOD0 skin in the BODY's reference component space (AlignCS: face ref CS -> body ref CS), the
	 *  render targets bound on the given dynamic instances (MHRIG's). Hits / spatter / rivulets / drips / stumps then show
	 *  on the face; the hidden MakeHuman head's triangles are no longer painted. Called from UBRMHFaceComponent::OnReady
	 *  (or late, when the face is already active); tests may call it directly. */
	void BindMHFace(USkeletalMeshComponent* Face, const TArray<UMaterialInstanceDynamic*>& SkinMids, const FTransform& AlignCS);
	/** The face's mask set index (INDEX_NONE when no MetaHuman face is bound). */
	int32 GetMHSet() const { return MHSet; }
	USkeletalMeshComponent* GetMHFaceMesh() const { return MHFace.Get(); }
	/** Swap the face's skin dynamic instances (GORE / SLICE replaced them, e.g. with clip-plane copies): the masks follow. */
	void RebindMHMids(const TArray<UMaterialInstanceDynamic*>& SkinMids);
	/** Diagnostics: the face set, its map, texels / splats, align. */
	FString DescribeMH() const;
	/** Per-hit cost (OnWound handler, mask flush) of this human (MetaHuman vs old head comparisons). */
	FString DescribePerf() const;
	/** RunSeamTest on the MetaHuman face's masks (readback; paints PaintSplats film splats at random face points first). */
	FString RunMHSeamTest(int32 PaintSplats);

private:
	struct FSplat
	{
		FVector3f A = FVector3f::ZeroVector, B = FVector3f::ZeroVector;
		float R = 1.f;              // cm (core radius)
		float Ring = 2.f;           // cm (abrasion / bruise / soak extent)
		uint8 Type = 0;             // 0 entry, 1 exit, 2 soft film, 3 soak, 4 stipple, 5 dot
		uint8 Target = 0;           // 0 wound mask, 1 blood mask
		FLinearColor Chan = FLinearColor(1, 1, 1, 0);
		float Seed = 0.f;
		float Ragged = 0.f;
	};
	struct FSlotRef
	{
		TWeakObjectPtr<USkeletalMeshComponent> Comp;
		int32 Slot = 0;
	};
	/** One UV0 atlas (HUMANASSET: one skin atlas + one clothing atlas per character, shared by every modular section). */
	struct FMaskSet
	{
		FName Atlas;
		TArray<FSlotRef> Slots;
		FString Key;
		bool bCloth = false;
		bool bAllocated = false;
		int32 Res = 1024;
		TSharedPtr<BRBlood::FPosMap, ESPMode::ThreadSafe> Map;
		TObjectPtr<UTexture2D> PosTex;
		TObjectPtr<UTextureRenderTarget2D> Wound;
		TObjectPtr<UTextureRenderTarget2D> Blood;
		TArray<TObjectPtr<UMaterialInstanceDynamic>> Mids;
		TArray<FSplat> Pending;
		TArray<float> Wet;          // CPU mirror of the BloodMask film (coarse): the drip spawner reads it
		int32 Splats = 0, Texels = 0;
		mutable TArray<bool> Gone;  // per position-map bone (BoneNames): on a severed subtree (GORE), see GoneFor
		mutable int32 GoneGen = -1;
	};
	struct FSite
	{
		FName Bone;
		int32 BoneIdx = INDEX_NONE;
		FVector BoneLocal = FVector::ZeroVector;
		FVector BoneLocalN = FVector::UpVector;
		EBRBleedKind Kind = EBRBleedKind::Venous;
		float AreaMm2 = 1.f;
		float Weight = 1.f;
		float Phase = 0.f;
		double JetAcc = 0.0, VisAcc = 0.0, DripAcc = 0.0;
		double RunoffMl = 0.0;    // finite initial spill carried with this opening as the pose changes
		double NextDrip = 0.0;
		int32 Cover = -1;           // mask set of the covering clothing (-1 = bare skin)
		int32 FlowSet = 0;          // set the rivulet / drip walk runs on
		double ClothMl = 0.0, FilmMl = 0.0, FilmCap = 0.0;
		float SoakDrawnCm = 0.f, SoakVisCm = 0.f;
		FVector3f RefPos = FVector3f::ZeroVector;
		TArray<FVector3f> Path;     // rivulet in reference pose
		int32 PathDrawn = 0;
		FVector3f DripRef = FVector3f::ZeroVector;
		FName DripBone;
		bool bDripFromMask = false;
		bool bStump = false;        // re-homed to a sever stump (GORE): the opening sits at the joint, inside the limb
		double NextWalk = 0.0;
		// W11 BLOOD: skin runs grow from the wound at a finite front speed (bleeding.venous.growCmS) instead of appearing
		// whole; cloth paints no thin rivulet, only a broad run while the fabric overflows (bleeding.clothing.run*)
		float RunLenCm = 0.f;       // length of the skin run front along Path (cm)
		float RunDrawnCm = 0.f;     // how much of it is painted
		float ClothRunMlS = 0.f;    // overflow running over the outside of the fabric (EMA, mL/s)
		int32 PathMain = 0;         // Path points on FlowSet (the rest: MetaHuman face -> body continuation on set 0)
		FVector3f WalkG = FVector3f::ZeroVector;   // gravity (reference space, at the site's bone) of the last walk
		int32 WoundId = -1, BleedIndex = -1;   // FBRVitals::Leaks key (WOUND's per-opening flows)
		double QMlMin = 0.0;                    // this tick's outflow through this opening
		// fake vitals (tests)
		float BaselineMlMin = 300.f;
		bool bTransected = false;
	};

	ABRHumanTarget* Target() const;
	void InitSets();
	void PrepareMids();
	bool EnsureMasks(FMaskSet& S);
	void QueueWoundSplats(const FBRWoundEvent& W, bool bClose, float MuzzleCm);
	void Queue(int32 SetIdx, const FSplat& S);
	void QueueAll(const FSplat& S, bool bSkinOnly, bool bClothOnly);
	void FlushSplats();
	void SpawnPlug(const FVector& Pos, const FVector& Axis, FName Bone, float RadiusCm, bool bExit);
	/** A plug (owned by the target, on Body) re-created on a severed part's mesh at the same bone; false = no such bone. */
	bool MovePlugToPart(UStaticMeshComponent* Plug, USkeletalMeshComponent* Part, FName Bone);
	void AddSites(const FBRWoundEvent& W);
	void TickBleeding(float Dt);
	void TickFakeVitals(float Dt);
	void Walk(FSite& S);
	/** W11 BLOOD: paints the run along S.Path from RunDrawnCm to RunLenCm (skin film / broad cloth run). */
	void PaintRun(FSite& S, bool bCloth);
	void MirrorSplat(FMaskSet& Set, const FSplat& Sp);
	bool LowestWetPoint(const FSite& S, FVector3f& OutRef, FName& OutBone, float& OutZ) const;
	FVector3f ToRef(int32 SetIdx, FName Bone, const FVector& World) const;
	FVector FromRef(int32 SetIdx, FName Bone, const FVector3f& Ref) const;
	FVector3f GravityRef(FName Bone) const;
	int32 CoveringCloth(const FVector3f& Ref, float MaxCm) const;
	/** The physics-asset hit point can sit 1-3 cm off the render mesh: where the shot line crosses the skin (reference pose). */
	FVector SnapToSkin(FName Bone, const FVector& World, const FVector& DirWorld, bool bExit) const;
	FVector SiteWorld(const FSite& S, FVector* OutN = nullptr) const;

	TArray<FMaskSet> Sets;
	TArray<FSite> Sites;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Keep;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> Plugs;
	int32 LedgerId = -1;
	double FirstBloodT = -1.0;
	bool bSetsInit = false;
	FDelegateHandle WoundHandle, SeverHandle;
	TArray<FName> SeveredJoints;
	TMap<FName, TWeakObjectPtr<USkeletalMeshComponent>> SeveredParts;   // joint -> GORE's part (plugs of later events)
	TArray<TPair<TWeakObjectPtr<UStaticMeshComponent>, TWeakObjectPtr<UPrimitiveComponent>>> PartPlugs;   // plug -> part / its CORE piece
	TArray<bool> GoneBody;      // per body bone: on a severed subtree
	int32 SeverGen = 0;
	void RehomeIfSevered(FSite& S) const;
	bool IsGoneBone(int32 BodyBoneIdx) const { return GoneBody.IsValidIndex(BodyBoneIdx) && GoneBody[BodyBoneIdx]; }
	bool IsGoneBone(FName Bone) const;
	/** Severed joint whose subtree contains Bone (NAME_None if none). */
	FName SeveredJointOf(FName Bone) const;
	/** Per position-map bone "severed" flags of a set (null before any sever). */
	const TArray<bool>* GoneFor(const FMaskSet& S) const;
	/** Torn, bruised skin edge + fresh blood around the stump of a severed joint (every mask set); returns the skin's
	 *  limb radius at the cut (cm, -1 if unknown). */
	float QueueStumpSplats(FName Joint);
	/** A severed part only drains: the blood it holds runs out of its cut by gravity (no pressure), decaying. */
	struct FDrain
	{
		TWeakObjectPtr<UPrimitiveComponent> Part;     // GORE's skeletal part, later the CORE piece it was promoted to
		FName Joint;                                  // cut joint bone on the skeletal part (NAME_None on a rigid piece)
		FName StumpJoint;                             // the severed joint (its socket on the body = the stump)
		FVector CutPosLocal = FVector::ZeroVector;    // cut centre in the bone's / piece's frame
		FVector CutNLocal = FVector::ForwardVector;   // cut face normal (out of the part) in the same frame
		float RimCm = 3.f;
		double V0Ml = 0.0, LeftMl = 0.0, Acc = 0.0, EmittedMl = 0.0;
		float Kg = 0.f;
		FVector LastEmit = FVector::ZeroVector;
		float LastQMlMin = 0.f;
	};
	TArray<FDrain> Drains;
	void TickDrains(float Dt);
	/** CORE promoted a part (or a piece) to a new piece / dust: plugs and the drain move to New, or go. */
	void HandleFragmentReplaced(UPrimitiveComponent* Old, UPrimitiveComponent* New);
	FDelegateHandle FragHandle;
	/** World transform of a drain's cut (centre, normal out of the part); false if its component is gone. */
	bool DrainCut(const FDrain& D, FVector& OutP, FVector& OutN) const;
	// ─── W9 MHGORE (ADD) state (BRBloodMH.cpp) ──────────────────────────────────────────────────────────────────
	void HookMH();
	void HandleMHReady(UBRMHFaceComponent* F);
	void AddMHSet();
	void TickMH(float Dt);
	/** Mask set a skin snap at this point should use: the face set where the face's surface is within MaxCm, else Si0. */
	int32 MHSnapSet(int32 Si0, const FVector3f& Ref, float MaxCm) const;
	/** Flow set of a new bleed opening: the face set when its surface is within MaxCm (InOutRef snaps onto it), else Si0. */
	int32 MHFlowSet(int32 Si0, FVector3f& InOutRef, float MaxCm) const;
	/** The old head (hidden under the face): per-input skip flags of set 0 (empty = nothing skipped). */
	const TArray<bool>* MHSkipInputs(int32 SetIdx) const;
	/** Rivulet continuation from the bottom of the face onto the body (set 0); appends to Path, queues the splats. */
	void MHWalkOn(FSite& S, TArray<FVector3f>& Path, float LenLeft);
	int32 MHSet = INDEX_NONE;
	TWeakObjectPtr<USkeletalMeshComponent> MHFace;
	TWeakObjectPtr<UBRMHFaceComponent> MHComp;
	FName MHWalkBone;            // body bone where the last face-to-body run continuation ended
	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> MHMids;
	TArray<int32> MHSlots;
	FTransform MHAlign = FTransform::Identity;
	bool bMHAlignFromComp = false;
	TArray<bool> MHSkipSet0;     // set 0 inputs hidden by the face (the MakeHuman head section)
	FDelegateHandle MHReadyHandle;
	int32 MHWaitFrames = 0;
	double PerfFlushSum = 0.0, PerfWoundSum = 0.0;   // per-hit cost comparisons (br.mhgore.Perf), every human
	int32 PerfWoundN = 0, PerfFlushFrames = 0;
	float PerfLastWound = 0.f;
	double MHHookNextT = 0.0;
	float MHParamT = 0.f;
	float MHLastBleed = -1.f;
	double MHLastWoundT = -1.0;
	bool bMHLastWoundDirty = false;
	int32 MHHits = 0;
	float MHBindMs = 0.f;
	/** Blood from the nose / mouth (a head wound: epistaxis from skull-base / facial fractures; a lung wound: haemoptysis):
	 *  a run painted from a nostril / a mouth corner on the face a moment after the wound (masks only: the volume stays
	 *  WOUND's internal bleeding, the ledger is untouched). */
	struct FMHOrifice
	{
		double T = 0.0;
		FVector2f UV = FVector2f::ZeroVector;
		int32 WoundId = -1;
		bool bMouth = false;
	};
	TArray<FMHOrifice> MHOrifices;
	int32 MHOrificeRuns = 0;
	void MHQueueOrifices(const FBRWoundEvent& W);
	void MHRunOrifice(const FMHOrifice& O);
	float FlushMs = 0.f, MaxFlushMs = 0.f;
	int32 FlushRound = 0;   // W11: round-robin start set of the mask flush (budget fairness)
	float LastWoundMs = 0.f, MaxWoundMs = 0.f;
	int32 TotalSplats = 0;
	double LastTexelsDrawn = 0.0;
	FRandomStream Rng = FRandomStream(4711);
	float MidT = 0.f;
};
