// COVERAGE (WAVE 3): destruction for the object families the generic pipeline does not cover by itself -- trees (branch
// snaps, trunk section loss -> felling), AR500 / paper range targets, chain-link wire, clutter >= 1 cm, multi-part STRESS
// assemblies (shed, gun table, marker post + board). Agent COVERAGE owns Destruction/BRCoverage*.{h,cpp} and
// Config/BRData/coverage.json. Everything here is a self-contained POLICY: CORE's hit / trace path calls the narrow entry
// points of UBRCoverageSubsystem below (hooks: ~/.cache/ue_destruction/wave3/coverage/HOOKS.md); nothing here edits CORE's
// records. Tunables: Config/BRData/coverage.json (read at use time, hot reload).
//
// Trees (BRCoverageTrees.cpp): a per-mesh tree MODEL is built on a worker (render LOD -> parts: trunk column with a radius
// profile, branch tubes, leaf-card groups; hierarchy by capsule contact; wood volume -> green mass, foliage mass by the
// Jenkins et al. 2003 component ratio). A hit on a tree is resolved on the model's bark (cards never stop bullets), terminal
// ballistics from BRMeshOps::Penetrate, and the wood it removes is rasterised into the member's cross-section at that
// station: remaining area, centroid, weakest section modulus. Felling / snapping = the remaining section cannot carry the
// bending moment of what it holds (MOR of green wood, Wood Handbook FPL-GTR-190 table 5-3a) or less than severFrac is left.
// The first damaging hit converts the instance into a replacement UDynamicMeshComponent (craters cut by
// BRMeshOps::ApplyDamage on the member, snaps / severs by BRMeshOps::SplitAtPlane); separated tops / branches are rigid
// bodies of their own (compound hull collision from trunk segments + big limbs, mass = wood + foliage) that stay
// breakable by the same policy; small separated wood goes to UBRDestructionSubsystem::SpawnFragment.
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Engine/EngineTypes.h"
#include "Engine/HitResult.h"   // BRDestructionSubsystem.h uses FHitResult without including it (standalone compiles)
#include "Destruction/BRDestructionTypes.h"
#include "Destruction/BRDestructionSubsystem.h"
#include <atomic>
#include "BRCoverage.generated.h"

class UInstancedStaticMeshComponent;
class UStaticMeshComponent;
class UPrimitiveComponent;
class UDynamicMeshComponent;
class UStaticMesh;
class UPhysicsConstraintComponent;
class FJsonObject;

namespace BRCoverage
{
	/** coverage.json (merged object; hot reload). Never null after the first call (empty object if the file is missing). */
	BALLISTICRANGEUE_API TSharedPtr<FJsonObject> Cfg();
	BALLISTICRANGEUE_API double Num(const TCHAR* Path, double Default);
	BALLISTICRANGEUE_API bool Bool(const TCHAR* Path, bool Default);
	BALLISTICRANGEUE_API FString Str(const TCHAR* Path, const FString& Default = FString());

	struct FTreeModel;
	struct FTree;
	struct FTreeJob;
	struct FClutterIndex;
	struct FWireState;
	struct FCard;
	struct FCardWork;
	struct FStructure;
	struct FStructMeshBuild;
	struct FCollapseJob;   // W12 DEST
	/** A level tree instance in the bodiless tree index (BRCoverageTreeCollision.cpp). */
	struct FTreeInst
	{
		int32 Comp = INDEX_NONE;      // index into UBRCoverageSubsystem::TreeInstComps
		int32 Instance = INDEX_NONE;
		FVector3f Center = FVector3f::ZeroVector;
		float Radius = 0.f;
	};
}

UCLASS()
class BALLISTICRANGEUE_API UBRCoverageSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRCoverageSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	static UBRCoverageSubsystem* Get(const UWorld* World);

	// ─── hook entry points (called from CORE's files, see HOOKS.md) ───────────────────────────────────────────────────
	/** HOOK H1 (UBRDestructionSubsystem::HandleHit, top): trees, chain-link wire hits, small clutter, coverage pieces.
	 *  true = handled (Out filled: FX done, perforation / exit); false = generic destruction continues. */
	bool HandleBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out);
	/** HOOK T1 (UBRShotSubsystem::TraceSolid, before its loop): nearest hit of the segment on geometry coverage resolves
	 *  itself (converted trees / felled pieces on their real bark, small clutter without physics bodies). */
	bool TraceSegment(const FVector& From, const FVector& To, FHitResult& Out) const;
	/** HOOK T1: a physics hit on a component coverage traces itself (TraceSegment): the caller ignores it and traces on. */
	bool OwnsComponent(const UPrimitiveComponent* C) const;
	/** HOOK T2 (TraceSolid, pass-through branch): the bullet meets a pass-through face (chain-link wire card). true = it
	 *  strikes a wire (probability = the mesh's wire coverage at this incidence): the caller does NOT skip the hit. */
	bool InterceptPassThrough(const FHitResult& Hit, const FVector& Dir, float BulletDiameterM, int32 BulletN) const;
	/** HOOK R1 (UBRDestructionSubsystem::ResetAll): key H -- trees, wire, clutter, paper, pieces back to the level as loaded. */
	void ResetAll();

	/** Console br.cov.Survey [filter]: level primitives (mesh, tris, slots, classification, connectivity) ->
	 *  Saved/BRCov/survey_<filter>.txt. */
	void Survey(const FString& Filter);
	FString StatsString() const;
	/** Tests: nearest live clutter item whose mesh name contains Filter (world centre, bounding radius). */
	bool FindClutterItem(const FString& Filter, const FVector& Near, FVector& OutCenter, float& OutRadius) const;
	/** Tests: world bounds of the first live member of structure Id whose name contains Filter. */
	bool FindMember(const FString& Id, const FString& Filter, FBox& OutWorldBox) const;
	/** Tests: the legs of the first member matching Filter (structure Id): world foot / top / width, sorted by side (offset
	 *  across the structure's long axis) then along it; OutSide = -1 / +1 per leg. */
	bool FindLegs(const FString& Id, const FString& Filter, TArray<FVector>& OutFoot, TArray<FVector>& OutTop, TArray<float>& OutWidth, TArray<int32>& OutSide,
	              FVector& OutAcross) const;
	/** HOOK B1 (UBRDestructionSubsystem::BlastObject): objects coverage owns take the blast load themselves (true = done). */
	bool HandleBlast(UPrimitiveComponent* C, int32 Instance, const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS);
	/** Console br.cov.Struct: the coverage structures (assemblies), members and their stress graphs. */
	FString DescribeStructures() const;
	/** Console br.cov.ClutterBench [n]: cost of n bullet segments on the clutter hash vs physics query collision. */
	void ClutterBench(int32 NSeg);
	/** Tests / bench: waits (max TimeoutS) until no tree job is in flight. */
	void Flush(double TimeoutS = 2.0);

	// ─── trees (BRCoverageTrees.cpp) ─────────────────────────────────────────────────────────────────────────────────
	/** Model of a tree mesh (null while it builds on a worker / not a tree). bStart: start the build if missing. */
	TSharedPtr<const BRCoverage::FTreeModel, ESPMode::ThreadSafe> TreeModel(UStaticMesh* Mesh, UPrimitiveComponent* Comp, bool bStart);
	/** Is (Comp, Instance) a tree this policy handles (Range_Veg tree HISM with a tree material / name)? */
	bool IsTreeComponent(const UPrimitiveComponent* Comp) const;
	/** Tests: the tree record (converted or hit) standing nearest to XY: its original instance transform + model. */
	bool TreeNear(const FVector2D& XY, FTransform& OutWorldScaled, TSharedPtr<const BRCoverage::FTreeModel, ESPMode::ThreadSafe>& OutModel) const;
	/** Console br.cov.Tree <x y z>: describes the nearest tree (model, parts, sections, state). */
	FString DescribeTreeNear(const FVector& PosCm) const;
	/** Tests: the free tree pieces (felled tops, snapped limbs): mass, tilt from vertical, world bounds, speed; the
	 *  heaviest one's bounds centre in OutHeaviest. */
	FString DescribeTreePieces(FVector* OutHeaviest = nullptr) const;

private:
	// trees
	bool HandleTreeHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out);
	BRCoverage::FTree* FindTree(const UPrimitiveComponent* C, int32 Item);
	BRCoverage::FTree* TreeFor(UPrimitiveComponent* C, int32 Item, bool bCreate);
	void TickTrees(float Dt);
	void LaunchTreeJob(int32 TreeIdx);
	void ApplyTreeJob(int32 TreeIdx, BRCoverage::FTreeJob& J);
	void ConvertTree(BRCoverage::FTree& T, BRCoverage::FTreeJob& J);
	void SpawnTreePiece(BRCoverage::FTree& Parent, BRCoverage::FTreeJob& J, int32 PieceIdx);
	void RestoreTree(BRCoverage::FTree& T);
	// memory pass 2 (BRCoverageTreesGT.cpp): converted-tree budget (trees.budget.*), LRU revert / dust
	void BudgetConvertedTrees();
	void RevertTree(int32 TreeIdx);
	void DustTreePiece(int32 TreeIdx);
	int64 EstimateTreeBytes(const BRCoverage::FTree& T) const;
	int64 ConvBytesOf(int32 TreeIdx) const;
	double BudgetT = 0.0;
	int32 ApplyingTreeIdx = INDEX_NONE;
	int32 TreeConversions = 0, DeferredHits = 0, TreeReverts = 0, TreeDusts = 0;
	int64 ConvBytesLive = 0, ConvBytesPeak = 0, ConvBudgetBytes = 0;
	double ConvBudgetScale = 1.0;
public:
	/** br.cov.ForceConvert: converts the N standing level trees nearest Near whose mesh name contains Filter (no damage). */
	int32 ForceConvertNear(int32 N, const FString& Filter, const FVector2D& Near);
	FString DescribeTreeMem() const;
	FString DebugTraceTrees(const FVector& From, const FVector& To) const;
private:
	void PrebuildTreeModels();
	void BudgetTreePieces();
	bool TraceTrees(const FVector& From, const FVector& To, FHitResult& Out) const;

	// chain-link wire (BRCoverageWire.cpp)
	bool IsWireHit(const FHitResult& Hit) const;
	bool HandleWireHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out);

	// cards: paper target faces + chain-link fabric with accumulating real holes (BRCoverageCards.cpp)
	BRCoverage::FCard* CardFor(UStaticMeshComponent* C, uint8 Kind, FName MatId);
	void EnqueueCard(BRCoverage::FCard& Cd, BRCoverage::FCardWork&& W);
	void LaunchCardJob(BRCoverage::FCard& Cd);
	void TickCards();
	void RestoreCards();
	void DropPaper(UStaticMeshComponent* Sheet, UDynamicMeshComponent* Body);
	/** A hole (+ the tears it is linked with) at a bullet hit on a card. */
	void CardHole(BRCoverage::FCard& Cd, const FHitResult& Hit, const FBRDestHit& B, const FBRPenetration& Pen, float HoleRadiusCm, float SheetCm, float LinkCm, int32 Seed);
	bool IsInCardHole(const UPrimitiveComponent* C, const FVector& PointCm) const;
	bool HandlePaperHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out);

	// structures: assemblies with one shared stress graph (BRCoverageStruct.cpp)
	void BuildStructures();
	bool IsStructMember(const UPrimitiveComponent* C, int32* OutS = nullptr, int32* OutM = nullptr) const;
	void LaunchStructJob(int32 Si, bool bStepOnly);
	bool HandleStructHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out);
	void TickStructures();
	void RestoreStructures();
	bool TraceStructures(const FVector& From, const FVector& To, FHitResult& Out) const;
	/** Member-level support-line check after a member was cut through (spans between intact posts vs the design span). */
	void CheckStructCollapse(int32 Si);
	void ApplyStructCollapse(int32 Si);   // W12 DEST: lands the worker half of a collapse (CheckStructCollapse launches it)
	/** The roof assembly of a failed support line hinges down over the intact line (sag, then free rotation). */
	void TickStructCollapse(int32 Si, double Dt);
	class UDynamicMeshComponent* EnsureMemberComp(int32 Si, int32 Mi);
	double LastStructTickT = 0.0;

	// clutter (BRCoverageClutter.cpp)
	void BuildClutterIndex();
	bool TraceClutter(const FVector& From, const FVector& To, FHitResult& Out) const;
	bool HandleClutterHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out);
	void RestoreClutter();
	void TickClutter();
public:
	/** Hidden (scale < 1 %) instances of the indexed clutter components; per component in OutReport. */
	int32 CountHiddenClutter(FString* OutReport = nullptr) const;
private:

	TMap<TObjectKey<UStaticMesh>, TSharedPtr<BRCoverage::FTreeModel, ESPMode::ThreadSafe>> Models;
	TArray<TSharedPtr<BRCoverage::FTree>> Trees;
	TMap<TPair<FObjectKey, int32>, int32> TreeIndex;     // (HISM, instance) -> tree
	TMap<FObjectKey, int32> TreeCompIndex;               // replacement / piece component -> tree

	// level trees without per-instance bodies (BRCoverageTreeCollision.cpp): bullets on the tree models' bark everywhere,
	// real instance bodies (hidden ISMs, the source's own collision) only for the trees near the player / fresh impacts
	void BuildTreeInstanceIndex();
	bool TraceTreeInstances(const FVector& From, const FVector& To, FHitResult& Out) const;
	void NoteTreeImpact(const FVector& P);
	void TickTreeProxies(float DeltaTime);
	void UpdateNearBodies(bool bForce);
	UInstancedStaticMeshComponent* EnsureNearComp(int32 Ci);
	void RemoveNearInstance(int32 Id);
	/** A tree was converted (own collision now): its near body goes at once (a falling trunk must not meet its own copy). */
	void DropNearBody(const UInstancedStaticMeshComponent* Src, int32 Instance);
	bool MapNearBodyHit(const FHitResult& Hit, FHitResult& Out) const;
	bool TreeModelReady(int32 Ci) const;
	bool TreeInstStanding(int32 Id) const;
	TArray<BRCoverage::FTreeInst> TreeInst;
	TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>> TreeInstComps;   // Ci -> source band-0 ISM
	TMap<FObjectKey, int32> TreeInstCompIndex;                             // source ISM -> Ci
	TArray<TArray<int32>> TreeIdOfInstance;                                 // Ci -> source instance -> tree id (or -1)
	TMap<FIntPoint, TArray<int32>> TreeGrid;
	TSet<FObjectKey> TreeBand0Set;
	double TreeCellCm = 2000.0;
	bool bTreeProxies = false;
	int32 TreeBodiesFreed = 0;
	// per Ci: source bodies released (near bodies carry the collision), source collision settings
	TArray<uint8> CompBodiless, TreeCompReleased;
	TArray<FCollisionResponseContainer> CompResponses;
	TArray<TEnumAsByte<ECollisionChannel>> CompObjType;
	TArray<TEnumAsByte<ECollisionEnabled::Type>> CompEnabled;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> NearComps;   // Ci -> hidden body ISM
	TMap<FObjectKey, int32> NearCompIndex;   // near ISM -> Ci
	TArray<TArray<int32>> NearIds;           // Ci -> near instance -> tree id
	TMap<int32, int32> NearOfId;             // tree id -> near instance
	TArray<TPair<FVector, double>> TreeImpacts;
	FVector NearScanAt = FVector(1e12);
	bool bNearDirty = true;
	int32 NearAdds = 0, NearRemoves = 0, NearScans = 0;
	double ProxyT = 0.0, ProxyUpdateMs = 0.0, ProxyMaxMs = 0.0, ReassertT = 0.0;
	mutable int64 TreeTraceN = 0;
	mutable double TreeTraceMs = 0.0;
public:
	/** The LOD0 tree band (cull start 0) of a species: the instances that carry trees for bullets / near bodies. */
	bool IsTreeBand0(const UInstancedStaticMeshComponent* I) const;
	/** One of the hidden ISMs that carry the near trees' bodies (never a tree of its own). */
	bool IsTreeProxy(const UPrimitiveComponent* C) const;
	FString DescribeTreeCollision() const;
	void BenchTreeTrace(int32 N);
	void ProbeTreeCollision(float MinDistM);
private:
	/** Test-only (-BRCovTreeBodiesOffAtLoad): a level's band-0 tree ISMs NoCollision before it registers its components,
	 *  i.e. what ue_scripts/coverage_mem/apply_tree_nocollision.py does in content -- to measure that script's saving. */
	UFUNCTION()
	void OnCovLevelLoaded();
	int32 EmulatedOffComps = 0, EmulatedOffInst = 0;
public:
private:
	TArray<int32> TreeJobOrder;
	uint32 Gen = 1;
	bool bModelsPrebuilt = false;
	double Now = 0.0, LevelCheckT = 0.0;
	bool bLevelsReady = false;
	int32 HitCount = 0, TreeHits = 0, TreeSnaps = 0, TreeFells = 0, WireHits = 0, WireCuts = 0, ClutterHits = 0;
	mutable int32 WireChecks = 0, WireFaces = 0, WireIntercepts = 0;   // fabric crossings asked / on wire faces / intercepted
	TArray<float> HitMs;

	TSharedPtr<BRCoverage::FClutterIndex> Clutter;
	TMap<FObjectKey, TSharedPtr<BRCoverage::FWireState>> Wires;
	TMap<FObjectKey, TSharedPtr<BRCoverage::FCard>> Cards;
	TArray<FObjectKey> CardJobs;
	TArray<TSharedPtr<BRCoverage::FStructure>> Structures;
	TMap<FObjectKey, TPair<int32, int32>> StructIndex;         // member source component -> (structure, member)
	TMap<FObjectKey, int32> StructCompIndex;                  // member replacement -> structure << 16 | member
	TArray<int32> StructJobs;
	TArray<TSharedPtr<BRCoverage::FStructMeshBuild, ESPMode::ThreadSafe>> StructMeshBuilds;

	UPROPERTY(Transient) TArray<TObjectPtr<UPrimitiveComponent>> Owned;     // replacements / pieces (GC root)
	TArray<TWeakObjectPtr<class UDecalComponent>> StructHiddenDecals;       // W12 DEST: level decals on collapsed members (back on reset)
	TArray<TWeakObjectPtr<class UTextRenderComponent>> StructHiddenText;   // W12 DEST: text labels (distance numbers) on collapsed members
	UPROPERTY(Transient) TArray<TObjectPtr<UPhysicsConstraintComponent>> Hinges;
	UPROPERTY(Transient) TObjectPtr<AActor> Host;
	AActor* GetHost();
};
