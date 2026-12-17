// World subsystem: turns hit level objects (static meshes, instanced / HISM instances) into damageable dynamic meshes,
// runs BRMeshOps, manages physics debris, budgets and reset. Agent SUBSTRATE owns this .h (may ADD members; must keep
// the public API below) and BRDestructionSubsystem*.cpp / BRDestructionClassify*.cpp.
//
// How it works (SUBSTRATE):
//  - Classify(hit): material of the struck face (face material slot name + mesh / actor names, keyword tables in
//    BRDestructionClassify.cpp). Leaves / grass / chain-link mesh are "pass-through" (IsPassThrough): bullets ignore them.
//  - Geometry source per UStaticMesh asset (cached, shared by all its instances): the render LOD (CPU copies exist in the
//    uncooked editor -game; LOD chosen under a triangle budget; Nanite meshes: their fallback mesh) or, WITH_EDITOR, the
//    MeshDescription of small Nanite meshes (full quality). Big meshes convert on a worker thread; their first hits are
//    replayed when the conversion lands (~1-3 frames later).
//  - Thickness along the shot: exact ray / triangle parity on that geometry (handles hollow objects: a drum gets two
//    holes), physics back-trace for local-only objects (trees, huge rocks).
//  - First damaging hit (or a light loose prop that the bullet's momentum would visibly move): the static mesh component
//    / ISM instance is hidden and replaced by a UDynamicMeshComponent with the same transform (scale baked into the
//    vertices), materials (+ an interior material for cut faces), collision. BRMeshOps edits it; separated pieces become
//    physics debris (convex hull, mass = volume x density, collide with the world, not the pawn, budgeted, floaters).
//  - ApplyBlast: Kinney-Graham free-air overpressure / impulse at the scaled distance (surface burst x1.8), reflected
//    pressure on the faces, occlusion by a trace; glass breaks, thin things tear, loose props / debris are thrown.
//
// WAVE 2 (PIPE): asynchronous cutting pipeline (BRDestructionSubsystem_Pipe.cpp). The game thread never edits a mesh:
//  - at the hit: classification, thickness on an immutable query snapshot of the object's latest geometry (AABB tree),
//    pending carves (holes still in flight), terminal ballistics (BRMeshOps::Penetrate, exact), FX, then the hit is
//    appended to the object's work queue (hits arriving while its job runs are coalesced, in order, into the next job).
//  - worker: conversion (copy + scale of the cached source), ApplyDamage / SplitAtPlane / TearAt, BRStress / BRPlastic,
//    render copy, query snapshot, piece hulls / masses.
//  - game thread, time-sliced (destruction.json pipeline.applyBudgetMs): swap the render mesh, build the proxy inside the
//    measured slice, throttled async collision cooks (one in flight per object), debris bodies capped per frame.
//  - bullets: UBRShotSubsystem's trace asks QueryBulletHit / TraceUncooked, so a stale collision body or a hole whose job is
//    still running never changes terminal ballistics (rapid fire passes through fresh holes).
//  - every stage has a stat / Insights scope (stat BRDest); per hit / frame / blast "BRPIPE ..." log lines.
#pragma once
#include "CoreMinimal.h"
#include "Engine/HitResult.h"   // FHitResult by value (LEAD 2026-11-28: header was not self-contained outside unity)
#include "Subsystems/WorldSubsystem.h"
#include "Destruction/BRDestructionTypes.h"
#include "Destruction/BRMeshOps.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "UObject/ObjectKey.h"
#include <atomic>
#include "BRDestructionSubsystem.generated.h"

class UDynamicMeshComponent;
class UPrimitiveComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UBodySetup;
class UPhysicalMaterial;
class UPhysicsConstraintComponent;
struct FBRMaterialDef;
struct FBRQuerySnap;
struct FBRJob;
struct FBRPieceOut;
struct FKAggregateGeom;
struct FBRStressTask;
namespace BRStress { struct FGraph; struct FFailure; }
namespace BRPlastic { struct FLattice; }

/** One unit of geometry work on an object, executed in order by its next job. */
enum class EBRWork : uint8 { Damage, Split, Tear, PlasticStep };
struct FBRWorkItem
{
	EBRWork Kind = EBRWork::Damage;
	BRMeshOps::FLocalHit LH;            // Damage: the hit (local frame of the record); Split / Tear: Point + Dir = plane / tear
	double LenCm = 0.0;                 // Tear length
	bool bBlast = false;
	bool bSag = false;                  // Split from a stress sag: the far part hangs on a breakable constraint
	FVector HingeAxisLocal = FVector::RightVector;
	double SagDeg = 0.0;
	FVector ImpulseLocalNs = FVector::ZeroVector;   // load of this hit for BRStress / BRPlastic (N*s, local)
	double ContactRadiusCm = 0.0;
	double PlasticDt = 0.0;
	FVector PieceKickWorldCmS = FVector::ZeroVector;   // blast: extra throw of separated pieces
	int32 HitId = 0;                    // BRPIPE hit log (0 = none)
	int32 Seq = 0;                      // pending carve of this item (0 = none)
	TSharedPtr<BRStress::FFailure, ESPMode::ThreadSafe> Failure;   // Split from a stress failure: BRStress::ApplyFailure
};
/** A hole whose geometry job has not been applied yet (record frame). */
struct FBRCarve
{
	FVector P = FVector::ZeroVector, D = FVector::ForwardVector;
	float RadiusCm = 0.f, LenCm = 0.f;
	bool bThrough = false;
	int32 Seq = 0;
};

/** WAVE 3 (LEAD): a piece handed to the destruction subsystem by another system (BOOM melon shells / chunks / shards /
 *  boards, TERRAIN soil clumps, COVERAGE branches ...). From then on it is a normal fragment: hittable, recursively
 *  breakable down to its material's frag.dustCm, budgeted, floated, reset by key H. */
struct FBRFragmentDesc
{
	FName MatId;                                     // BRData material id (frag.* / pen.* / dmg.* knobs, FX, density)
	EBRDestMat Arch = EBRDestMat::Soft;              // archetype of MatId (BRData::ResolveMaterial(MatId, Arch))
	TArray<UMaterialInterface*> Materials;           // render slots used by the mesh's MaterialIDs
	int32 InteriorSlot = INDEX_NONE;                 // slot for faces cut later; INDEX_NONE = append the material's interior
	float MassKg = 0.f;                              // 0 = volume x density
	bool bShell = false;                             // hollow (wall WallCm)
	float WallCm = 0.f;
	uint8 Depth = 1;                                 // break generation (1 = first pieces of an intact object)
	bool bFx = true;                                 // break FX (dust / sound) when it appears
};
/** Old component (BOOM's body, or a hibernated piece) replaced by New (the live dynamic-mesh piece; null = it turned to
 *  dust). Listeners retarget their per-piece state (juice leaks, landing FX). */
DECLARE_MULTICAST_DELEGATE_TwoParams(FBROnFragmentReplaced, UPrimitiveComponent* /*Old*/, UPrimitiveComponent* /*New*/);

/** WAVE 3 (CORE): handle of a damage record that outlives a call (worker jobs, stress tasks, queued debris spawns): the
 *  record's slot plus the slot's serial when the handle was taken. A freed (and maybe reused) slot never matches an old
 *  handle, so a stale result is dropped instead of landing on another object. */
struct FBRRec
{
	int32 Idx = INDEX_NONE;
	uint32 Serial = 0;
	bool IsSet() const { return Idx != INDEX_NONE; }
};

struct FBRHitResponse
{
	bool bHandled = false;       // destruction took this hit (and spawned its FX): the caller skips its own impact FX
	bool bPerforated = false;    // bullet continues
	FVector ExitPointCm = FVector::ZeroVector;
	FVector ExitDir = FVector::ForwardVector;
	float ExitSpeedMs = 0.f;
};

UCLASS()
class BALLISTICRANGEUE_API UBRDestructionSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRDestructionSubsystem, STATGROUP_Tickables); }

	/** A bullet struck Hit.Component (Hit.Item = instance index for ISM). */
	FBRHitResponse ApplyBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM);
	/** Blast wave from an explosion (TNT equivalent kg): damages / throws objects and debris with distance falloff. */
	void ApplyBlast(const FVector& PosCm, float TntKg);
	/** LEAD wave 7 contract (W7 MELEE implements it in BRDestructionSubsystem_Blade.cpp): a blade cut / stab on a destructible
	 *  component (objects, fragments, debris, trees, melons): plane cut through the mesh when the edge energy / alignment beat
	 *  the material, else a notch, a stuck blade or a deflection. Returns false if the component is not destructible. */
	bool ApplyBladeCut(UPrimitiveComponent* Comp, const struct FBRBladeCut& Cut, struct FBRBladeCutResult& Out);
	/** Restores every damaged object and removes all debris (key H, with ClearMarks). */
	void ResetAll();
	/** Material of what a hit struck. */
	static EBRDestMat Classify(const FHitResult& Hit);

	int32 GetDamagedCount() const;
	int32 GetDebrisCount() const;

	// ─── SUBSTRATE additions ───────────────────────────────────────────────────────────────────────────────────────
	virtual bool IsTickableInEditor() const override { return false; }
	virtual void Deinitialize() override;

	/** Leaves, grass, flowers, chain-link wire mesh: bullets pass (the caller continues its trace past the hit). */
	static bool IsPassThrough(const FHitResult& Hit);
	/** Data material of a hit (BRMat tag -> classify.json overrides / keywords -> archetype default). Valid until the next
	 *  BRData reload: copy what you keep. bOutKnown = false when nothing matched. */
	static const FBRMaterialDef& HitMaterial(const FHitResult& Hit, bool* bOutKnown = nullptr);
	/** W12 DEST: the material of a component this subsystem made (a record's replacement or a debris piece), else null. */
	const FBRMaterialDef* KnownMaterialOf(const UPrimitiveComponent* C) const;
	/** Classification from names only (face material first, then object names). Null if nothing matched. */
	static const FBRMaterialDef* ClassifyNamesDef(const FString& MaterialName, const FString& ObjectName);
	static EBRDestMat ClassifyNames(const FString& MaterialName, const FString& ObjectName, bool& bKnown);
	static const TCHAR* MatName(EBRDestMat M);
	/** Density kg/m3 of the archetype's default material. */
	static float SolidDensity(EBRDestMat M);
	/** Wall / sheet gauge (cm) of a material: its thicknessCm, else the archetype's typical value. */
	static float GaugeCm(const FBRMaterialDef& Def);
	/** Hollow although modelled closed (drums, cans, crates, bottles, spawnables with "hollow")? */
	static bool IsShellObject(const FBRMaterialDef& Def, const FString& LowerName, const AActor* Actor, float* OutWallCm = nullptr);

	/** Once the sublevels are in: query collision for clutter / detail ISMs that matter. Idempotent. */
	void PrepareWorld();
	/** Is this component one of ours (replacement or debris)? */
	bool IsOwnComponent(const UPrimitiveComponent* C) const;
	/** Dumps the classification of every primitive in the world (console br.dest.Survey). */
	void Survey();
	FString StatsString() const;
	/** Readable name of a struck component (the original object's name for our replacements). */
	FString DescribeComponent(const UPrimitiveComponent* C) const;

	/** Spawns a physics debris piece (mesh in the frame Xf, scale 1). Public: BOOM may use it for fragments. */
	UDynamicMeshComponent* SpawnDebris(UE::Geometry::FDynamicMesh3&& Piece, const FTransform& Xf, const FVector& VelWorldCmS,
	                                   const FBRMaterialDef& Def, const TArray<UMaterialInterface*>& Materials, bool bFx);

	// ─── PIPE (wave 2): bullet-trace refinement used by UBRShotSubsystem ───────────────────────────────────────────
	/** Is Hit on an object whose geometry is managed by the pipeline (converted copy, or an original whose conversion /
	 *  damage job is still running)? Such hits must be refined with QueryBulletHit. */
	bool IsTracked(const FHitResult& Hit) const;
	/** First hit of the segment From->To on the CURRENT geometry of the object struck by PhysHit (its query snapshot,
	 *  minus holes still in flight). false = the segment does not touch that object's real geometry (stale collision /
	 *  hole): the caller ignores the stale surface and traces on. Out is a full blocking hit on the object. */
	bool QueryBulletHit(const FHitResult& PhysHit, const FVector& From, const FVector& To, FHitResult& Out) const;
	/** Objects converted this moment whose collision body is not cooked yet: hit test of the segment on their geometry. */
	bool TraceUncooked(const FVector& From, const FVector& To, FHitResult& Out) const;
	/** A perforating hole still in flight on an unconverted original contains Point (ray Dir): resume point past it. */
	bool PassesPendingCarve(const FHitResult& Hit, const FVector& Dir, FVector& OutResume) const;
	/** Waits (max TimeoutS, game thread) until every queued / running job and debris spawn is applied (tests). */
	void FlushPipeline(double TimeoutS = 2.0);
	int32 GetJobsInFlight() const;
	/** Console br.dest.BenchProxy: game-thread cost split of a new replacement component. */
	void BenchProxy(const FString& Key, int32 Count);
	/** Shot number (FBRShotCard::N) of the bullet whose hits follow (BRPIPE hit shot=; 0 = none). */
	void SetCurrentShot(int32 ShotN) { CurrentShot = ShotN; }
	/** LEAD wave 3: call BEFORE RegisterComponent on any UDynamicMeshComponent whose mesh changes only now and then (pieces,
	 *  replacements, spawned objects, BOOM fragments, TERRAIN patches): cached static draw path + rigid VSM caching
	 *  (br.dest.StaticDraw). bFrequentUpdates = mesh rewritten every frame (keeps the dynamic path). */
	static void SetupDrawPath(UDynamicMeshComponent* C, bool bFrequentUpdates);

	// ─── WAVE 3 public fragment API (declared by LEAD, implemented by CORE in BRDestructionSubsystem_Fragments.cpp) ───
	/** LATENT: Body (any simulating primitive the caller owns; it must block ECC_Visibility) keeps rendering and simulating
	 *  as it is; the first damaging bullet hit or blast on it promotes it to a full destructible piece (MeshInBodyFrame,
	 *  expressed in Body's component frame, unscaled) and destroys / hides Body (OnFragmentReplaced fires). Cheap: nothing
	 *  is built until a piece is actually hit, so a 50-piece burst costs nothing extra. The mesh must outlive the call
	 *  (shared, immutable). */
	void RegisterFragment(UPrimitiveComponent* Body, TSharedPtr<const UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> MeshInBodyFrame,
	                      const FBRFragmentDesc& Desc);
	/** IMMEDIATE: a dynamic-mesh piece on the destruction host (queued under the per-frame body cap unless bNow). Mesh is in
	 *  the frame Xf (scale 1). Returns the component when created now, else null (it appears within a few frames). */
	UDynamicMeshComponent* SpawnFragment(UE::Geometry::FDynamicMesh3&& Mesh, const FTransform& Xf, const FVector& LinVelCmS,
	                                     const FVector& AngVelRadS, const FBRFragmentDesc& Desc, bool bNow = false);
	/** Is C a registered (latent) fragment body, or a live piece of ours? */
	bool IsFragment(const UPrimitiveComponent* C) const;
	FBROnFragmentReplaced OnFragmentReplaced;
	/** CORE: console br.dest.Pieces -- logs the biggest live pieces (id / material / radius / depth / location). */
	void LogPieces(int32 Count, float MinRadiusCm) const;
	/** CORE: every live piece (lightweight debris + promoted records), for tests / tools (br.FirePiece). */
	struct FPieceInfo
	{
		UPrimitiveComponent* Comp = nullptr;
		FVector Centre = FVector::ZeroVector;
		float RadiusCm = 0.f, MassKg = 0.f, PromoteCm = 0.f;
		int32 Depth = 0;
		FName MatId;
		bool bRecord = false;
		float SpeedCmS = 0.f;
	};
	/** bWithBroken: also damaged objects (depth 0: converted level / spawned objects that were hit, their remaining body). */
	void GetPieces(TArray<FPieceInfo>& Out, bool bWithBroken = false) const;
	/** Material id of one of our pieces / replacements (NAME_None if C is not ours). */
	FName PieceMaterial(const UPrimitiveComponent* C) const;
	/** CORE: simulating, awake piece bodies (debris + promoted records). */
	int32 AwakeBodies() const;
	/** CORE: console br.dest.PhysStats -- piece bodies: awake, CCD, box / hull shapes, hull points, light bodies. */
	void LogPhysStats() const;
	/** CORE: console br.dest.CheckHidden -- ISM instances scaled to ~0 (hidden) anywhere in the world. */
	void LogHiddenInstances() const;
	/** Test: hibernate the most-hit promoted piece and promote it again (br.dest.TestHibernate). */
	void TestHibernate();
	/** CORE (P1): after a frame longer than br.dest.SpikeLogMs, logs the simulating bodies (BRDEST spike). */
	void SpikeCheck();
	/** CORE (P1): times each Chaos solver step; a slow step calms / dusts pieces. Also air drag + the runaway clamp. */
	void PhysGuardTick();
	/** Test (br.dest.TestRunaway): the Count smallest pieces are put at At and thrown along Dir at SpeedMs. */
	void TestRunaway(int32 Count, float SpeedMs, const FVector& At, const FVector& Dir);
	void PhysGuardUnbind();

	// ─── WAVE 5 FLOAT ("destroyed objects float in the air") ───
	/** FLOAT: a support (a piece, a replaced / cut / dug / reverted object) went away or changed inside WorldBox: every
	 *  sleeping / frozen body within MarginCm of it wakes (Chaos never wakes a sleeper when what it rests on disappears).
	 *  Immediate; returns the number of bodies woken. QueueWake batches it to the next tick (cheap to call from anywhere). */
	int32 WakeRegion(const FBox& WorldBox, float MarginCm = 4.f);
	void QueueWake(const FBox& WorldBox, float MarginCm = 4.f);
	/** FLOAT: does C touch something solid within ~3 cm below / beside it? GapCm = distance to the first thing under it
	 *  (sweep of its own shape, up to 300 cm; negative = nothing). Why: the thing it touches, or why not. */
	bool PieceSupported(UPrimitiveComponent* C, FString* Why = nullptr, float* GapCm = nullptr, bool* bOnStatic = nullptr) const;
	/** FLOAT: console br.dest.FloatCheck [log=1]: every resting (asleep / frozen / kinematic / baked) physics piece in the
	 *  world is checked for support; BRFLOAT lines + summary. Returns the unsupported count. */
	int32 FloatCheck(bool bLog);
	/** FLOAT: pieces slept / frozen only when supported (br.dest.FloatFix 0 = the wave-4 behaviour, for A/B). */
	static bool FloatFixOn();

private:
	/** Worker-thread geometry build of a source (the game thread polls bDone). */
	struct FAsyncBuild
	{
		UE::Geometry::FDynamicMesh3 Mesh;
		TSharedPtr<FBRQuerySnap, ESPMode::ThreadSafe> Query;
		TArray<TArray<int32>> Members;   // merged mesh: triangle lists of its separate members (empty = one object)
		FString Origin;
		float Ms = 0.f;
		double VolumeCm3 = 0.0, AreaCm2 = 0.0;
		bool bClosed = false;
		bool bOk = false;
		std::atomic<bool> bDone{false};
	};
	/** Per UStaticMesh geometry, mesh-local, unscaled (shared by all instances; immutable once ready). */
	struct FSource
	{
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
		TSharedPtr<const FBRQuerySnap, ESPMode::ThreadSafe> Query;   // ray queries (AABB tree for big meshes)
		TSharedPtr<FAsyncBuild, ESPMode::ThreadSafe> Async;
		TSharedPtr<const TArray<TArray<int32>>, ESPMode::ThreadSafe> Members;   // merged mesh members (null = one object)
		TArray<FBox> MemberBoxes;                // unscaled local bounds per member
		int32 NumTris = 0;
		float BuildMs = 0.f;
		double VolumeCm3 = 0.0, AreaCm2 = 0.0;   // unscaled (mass estimates without touching the mesh)
		FBox Bounds = FBox(ForceInit);           // unscaled local bounds
		bool bClosed = false;
		bool bReady = false;
		bool bFailed = false;
		bool bBuilding = false;
		bool bPre = false;                       // built ahead of time (pre-conversion at level load)
		FString Origin;          // "lod0" / "lod2" / "nanite-fallback" / "meshdesc"
		double LastUse = 0.0;
	};
	struct FPendingHit
	{
		FHitResult Hit;
		FBRDestHit Bullet;
		float DistM = 0.f;
	};
	/** Per-hit timing record until its job is applied (BRPIPE hit line). */
	struct FHitLog
	{
		double T = 0.0;
		uint64 Frame = 0;
		FString Obj;
		FName Mat;
		EBRDestMat Arch = EBRDestMat::Wood;
		FString Kind;
		int32 Shot = 0;
		double Sync = 0, Class = 0, Conv = 0, Thick = 0, Pen = 0, Fx = 0, Enq = 0;
		int32 Depth = 0;           // CORE (wave 3): break generation of the struck object / piece
		bool bPromo = false;       // this hit promoted a piece / latent body
	};
	struct FDamaged
	{
		TWeakObjectPtr<UPrimitiveComponent> Source;
		int32 Instance = INDEX_NONE;
		FTransform SourceWorld;                 // with scale
		FTransform InstanceRel;                 // ISM: original instance transform (component space)
		bool bSourceVisible = true;
		uint8 SourceCollision = 0;              // ECollisionEnabled::Type
		TWeakObjectPtr<UStaticMesh> Mesh;
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		EBRDestMat Mat = EBRDestMat::Wood;
		FName MatId;                            // BRData material (resolve with BRData::ResolveMaterial(MatId, Mat))
		int32 InteriorId = 0;
		TArray<TWeakObjectPtr<UMaterialInterface>> Materials;
		bool bExternal = false;                 // a spawned dynamic-mesh object damaged in place (the spawner resets it)
		bool bShell = false;
		float WallCm = 0.f;
		int32 BaseTris = 0;                     // triangle count when converted (per-object edit budget)
		float MassKg = 1.f;
		float SizeCm = 10.f;                    // bounding radius
		bool bLoose = false;
		bool bSimulating = false;
		bool bDestroyed = false;
		int32 Hits = 0;
		float DepositedJ = 0.f;
		FString Name;
		// ─── PIPE ───
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Master;   // latest geometry (null while a job holds it)
		TSharedPtr<const FBRQuerySnap, ESPMode::ThreadSafe> Query;           // ray queries on the latest APPLIED geometry
		TSharedPtr<FBRJob, ESPMode::ThreadSafe> Job;                          // running / finished, not applied yet
		TArray<FBRWorkItem> Queue;                                             // waiting for the next job (coalesced)
		TArray<FBRCarve> Carves;                                               // holes in flight
		int32 Version = 0;                      // applied jobs
		bool bConverted = false;                // replacement exists (else the original is still the visible object)
		bool bWasSimulating = false;            // the original was a simulating body (spawned physics prop)
		TSharedPtr<FSource, ESPMode::ThreadSafe> SrcHold;   // keeps the source alive for the conversion job
		FVector Scale = FVector::OneVector;     // baked into the copy
		FBox LocalBox = FBox(ForceInit);        // record-frame bounds (scale baked)
		// members of a merged source mesh: this record is one member (MemberOf = head record, or itself)
		int32 MemberOf = INDEX_NONE;
		int32 MemberIdx = INDEX_NONE;
		TArray<int32> MemberRecs;               // head: every member record (incl. itself)
		// collision of a static replacement (complex, async cook, one in flight)
		int32 CollVersion = -1;                 // version of the live collision (-1: not cooked yet)
		int32 CookVersion = -1;                 // version being cooked (-1: none)
		double CookT = 0.0, LastCookT = -1e9;
		TWeakObjectPtr<UBodySetup> CookBefore;
		bool bCollDirty = false, bCollUrgent = false;
		uint8 WantCollision = 0;                // ECollisionEnabled of the replacement once its first cook landed
		// rigid body hand-over (needs the component + a worker hull)
		bool bWantSimulate = false;
		TArray<TPair<FVector, FVector>> PendingImpulses;   // world point, impulse (kg cm/s)
		TSharedPtr<FKAggregateGeom, ESPMode::ThreadSafe> Hull;
		double HullCm3 = 0.0;
		// BRStress / BRPlastic (used by one thread at a time: the record's job or its stress step)
		TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe> Stress;
		bool bStressWanted = false, bStressBusy = false, bStressBuilding = false, bStressStale = false;
		double StressActiveUntil = 0.0, StressLastT = 0.0;
		TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe> Plastic;
		bool bPlasticWanted = false, bPlasticMoving = false;
		double PlasticLastT = 0.0;
		int32 Pieces = 0;
		// ─── CORE (wave 3) ───
		int32 Self = INDEX_NONE;                // own slot (set by FRecStore::Add)
		bool bFragment = false;                 // a promoted piece (FDebris -> record): freed back to FDebris when idle (hibernation)
		uint8 Depth = 0;                        // break generation: 0 = intact level / spawned object, 1 = its first pieces ...
		double LastHitT = 0.0;                  // last hit / blast / applied job (hibernation of idle fragment records)
		double BornT = 0.0;                     // when the piece first appeared (budget eviction: oldest first)
		double VolCm3 = 0.0;                    // current solid volume (mass ratio after splits), 0 = unknown
		int32 OriginTris = 0;                   // pieces: triangles when the piece first appeared (triangle cap by size)
		bool bSimplePhysics = false;            // static replacement: physics uses the source's simple shapes, traces the mesh
	};
	/** Record slots: heap records (stable addresses while live), per-slot serials, a free list. Indexed like an array;
	 *  IsValidIndex is false for a freed slot. */
	struct FRecStore
	{
		TArray<TUniquePtr<FDamaged>> Slots;
		TArray<uint32> Serials;
		TArray<int32> FreeSlots;
		int32 Live = 0;
		int32 Num() const { return Slots.Num(); }
		int32 LiveNum() const { return Live; }
		bool IsValidIndex(int32 I) const { return Slots.IsValidIndex(I) && Slots[I].IsValid(); }
		FDamaged& operator[](int32 I) { return *Slots[I]; }
		const FDamaged& operator[](int32 I) const { return *Slots[I]; }
		FBRRec Handle(int32 I) const { FBRRec H; if (IsValidIndex(I)) { H.Idx = I; H.Serial = Serials[I]; } return H; }
		bool IsLive(const FBRRec& H) const { return IsValidIndex(H.Idx) && Serials[H.Idx] == H.Serial; }
		int32 Add(FDamaged&& D)
		{
			int32 I;
			if (FreeSlots.Num() > 0)
			{
				I = FreeSlots.Pop(EAllowShrinking::No);
			}
			else
			{
				I = Slots.AddDefaulted();
				Serials.Add(1);
			}
			Slots[I] = MakeUnique<FDamaged>(MoveTemp(D));
			Slots[I]->Self = I;
			++Live;
			return I;
		}
		void Free(int32 I)
		{
			if (IsValidIndex(I))
			{
				Slots[I].Reset();
				++Serials[I];
				FreeSlots.Add(I);
				--Live;
			}
		}
		void Reset()
		{
			// serials survive (bumped): handles taken before the reset never match a new record in the same slot
			for (int32 I = 0; I < Slots.Num(); ++I)
			{
				Slots[I].Reset();
				++Serials[I];
			}
			FreeSlots.Reset();
			for (int32 I = Slots.Num() - 1; I >= 0; --I)
			{
				FreeSlots.Add(I);   // lowest slot reused first (same indices as a fresh array)
			}
			Live = 0;
		}
	};
	/** A freed level-object record: what key H needs to show the original again (and the replacement to remove). */
	struct FRestore
	{
		TWeakObjectPtr<UPrimitiveComponent> Source;
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		int32 Instance = INDEX_NONE;
		FTransform InstanceRel;
		bool bSourceVisible = true;
		uint8 SourceCollision = 0;
		bool bWasSimulating = false, bConverted = false;
	};
	/** Object waiting for its worker-thread SOURCE geometry; its hits are replayed (damage only) when it lands. */
	struct FPendingConv
	{
		TWeakObjectPtr<UPrimitiveComponent> Source;
		int32 Instance = INDEX_NONE;
		EBRDestMat Mat = EBRDestMat::Wood;
		FName MatId;
		TWeakObjectPtr<UStaticMesh> Mesh;
		TArray<FPendingHit> Hits;
	};
	struct FDebris
	{
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		double Born = 0.0;
		double LastFx = 0.0;
		EBRDestMat Mat = EBRDestMat::Wood;
		FName MatId;
		float SizeCm = 1.f;                     // effective radius (physics: CCD, small-debris channel, budget)
		float BoundCm = 0.f;                    // round 4: bounding radius -- the size gameplay rules see (promote / crush / visibility)
		float RuleCm() const { return FMath::Max(SizeCm, BoundCm); }
		double AsleepSince = -1.0;              // round 4: asleep / frozen since (bake pass)
		float MassKg = 0.1f;
		bool bFrozen = false;
		// ─── CORE (wave 3): what a promotion to a full record needs (the component holds mesh + materials) ───
		int32 InteriorId = INDEX_NONE;          // material slot of cut faces (the parent's)
		uint8 Depth = 1;                        // break generation
		bool bShell = false;
		float WallCm = 0.f;
		double VolCm3 = 0.0;
		FString Name;                           // "<parent>/d<depth>" for logs
		// damage memory kept through hibernation (the mesh keeps MATS' BRHitLog attribute itself)
		int32 Hits = 0;
		float DepositedJ = 0.f;
		int32 OriginTris = 0;                   // triangles when the piece first appeared (its triangle cap)
		bool bSlowLast = false;                 // awake but slow in the last budget pass (put to sleep if still so)
		double BakeRecheckT = 0.0;              // FLOAT: not supported by the world: no bake support check before this time
	};
	/** A separated piece waiting for its rigid body (bodies per frame cap; waits for its parent's new collision). */
	struct FDebrisSpawn
	{
		TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe> Piece;
		FTransform Xf;                          // piece mesh frame -> world (scale 1)
		FVector VelWorldCmS = FVector::ZeroVector;
		FName MatId;
		EBRDestMat Mat = EBRDestMat::Wood;
		TArray<TWeakObjectPtr<UMaterialInterface>> Mats;
		bool bFx = false;
		FBRRec Parent;                          // record whose collision must land first (stale collision would shove it)
		FBRRec ParentRec;                       // record it came from
		int32 ParentVersion = 0;
		// CORE (wave 3): carried into the piece's FDebris (promotion)
		int32 InteriorId = INDEX_NONE;
		uint8 Depth = 1;
		bool bShell = false;
		float WallCm = 0.f;
		FString Name;
		int32 WaitFrames = 0;
		bool bSag = false;                      // hangs on a breakable constraint at the hinge
		FVector HingeWorld = FVector::ZeroVector, HingeAxisWorld = FVector::RightVector;
		double SagDeg = 0.0;
		int32 HitId = 0;
	};
	struct FHitTiming
	{
		double Classify = 0, Convert = 0, Thick = 0, Pen = 0, Fx = 0, Enq = 0, Ops = 0, Debris = 0, Apply = 0, Total = 0;
	};
	/** A blast whose objects are loaded as its shock front arrives (time-sliced fan-out). */
	// A wave can reach an uncached mesh before its worker finishes. Keep the load
	// measured at arrival, including occlusion, without repeating the overlap or trace.
	struct FBlastLoad
	{
		TWeakObjectPtr<UPrimitiveComponent> Component;
		TWeakObjectPtr<UStaticMesh> Mesh;
		int32 Instance = INDEX_NONE;
		FBox Box = FBox(ForceInit);
		double Pr = 0.0, Ir = 0.0, AreaM2 = 0.0, Dv = 0.0;
		FVector Dir = FVector::ZeroVector, ThrowDir = FVector::ZeroVector;
		FName MatId;
		EBRDestMat Mat = EBRDestMat::Wood;
		bool bBreak = false, bThrow = false;
	};
	struct FBlastWork
	{
		FVector PosCm = FVector::ZeroVector;
		float TntKg = 0.f;
		double T0 = 0.0;
		int32 Id = 0;
		TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>> Raw;     // async overlap results (+ glass candidates)
		int32 Pending = 0;                      // async overlaps still running
		bool bListed = false;
		double RstrongCm = 0.0;
		TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>> Items;   // sorted by distance
		TArray<double> ArriveS;
		TArray<FBlastLoad> Deferred;
		int32 Next = 0;
		TSet<TPair<FObjectKey, int32>> Seen;
		int32 NObj = 0, NBroken = 0, NThrown = 0, NDebris = 0, NOccluded = 0, NConverted = 0, NSkipped = 0, NJobs = 0, NPromoted = 0;
		double MaxPr = 0.0, GtMs = 0.0;
	};

	FBRHitResponse HandleHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay);
	/** Any material slot of the component classified as glass (cached per static mesh; blast outer ring). */
	bool HasGlassSlot(UPrimitiveComponent* C);
	TMap<FObjectKey, bool> GlassSlotCache;
	FBRHitResponse HitDebris(int32 DebrisIdx, const FHitResult& Hit, const FBRDestHit& Bullet, float DistM);
	/** Ensures a FSource for the mesh: sync if small (returns ready), else starts an async build (returns not ready). */
	FSource* GetSource(UStaticMesh* Mesh, bool bAllowSync);
	static bool BuildFromRenderData(UStaticMesh* Mesh, int32 MaxTris, UE::Geometry::FDynamicMesh3& Out, FString& Origin);
	static bool BuildFromMeshDescription(UStaticMesh* Mesh, int32 MaxTris, UE::Geometry::FDynamicMesh3& Out, FString& Origin);
	/** Worker side of a source build: query snapshot, volume / area, merged-mesh members. */
	static void FinishSourceBuild(FAsyncBuild& B, int32 TreeMinTris, bool bMembers, double JoinGapCm, int32 MinMembers, int32 MaxMembers, double MinRadiusCm);
	/** A spawned object's own dynamic mesh (generator): damaged in place. */
	int32 AdoptExternal(UDynamicMeshComponent* C, const FBRMaterialDef& Def);
	/** Mass of a whole object: shell = area x wall x density, solid = volume x density (or the physics body's mass). */
	static float ObjectMassKg(const UE::Geometry::FDynamicMesh3& M, const FBRMaterialDef& Def, bool bShell, float WallCm);
	static float MassFromVolume(double VolumeCm3, double AreaCm2, const FBox& Box, bool bClosed, const FBRMaterialDef& Def, bool bShell, float WallCm);
	void MakeSimulating(FDamaged& D);
	void RestoreDamaged(FDamaged& D);
	/** Ray (world) through mesh (frame Xf with scale): entry / exit distances. false = no geometry hit. */
	static bool RayThickness(const UE::Geometry::FDynamicMesh3& Mesh, const FTransform& Xf, const FVector& OriginCm, const FVector& Dir,
	                         float MaxCm, float& OutEntry, float& OutExit, FVector& OutExitNormal, bool bOuter = false);
	static bool RayThickness(const FBRQuerySnap& Q, const FTransform& Xf, const FVector& OriginCm, const FVector& Dir,
	                         float MaxCm, float& OutEntry, float& OutExit, FVector& OutExitNormal, bool bOuter = false);
	/** Back-trace from beyond the hit against that component / ISM instance body only (solid objects without geometry). */
	float TraceThickness(UPrimitiveComponent* C, int32 Instance, const FVector& PointCm, const FVector& Dir, float MaxCm, FVector& OutExitNormal) const;
	static float OpenSurfaceThickness(EBRDestMat M);
	UMaterialInterface* InteriorMaterial(const FBRMaterialDef& Def, UObject* Outer = nullptr);
	AActor* GetHost();
	void BudgetDebris();
	void PollAsyncBuilds();
	bool IsTargetPlate(const UPrimitiveComponent* C) const;
	static bool IsAnchoredName(const FString& Name);

	// ─── PIPE (BRDestructionSubsystem_Pipe.cpp) ─────────────────────────────────────────────────────────────────────
	/** Record for (Source, Instance) from its cached geometry: cheap, no component yet (the conversion job builds it). */
	int32 CreateRecord(UPrimitiveComponent* Source, int32 Instance, const FBRMaterialDef& Def, FSource& Src, int32 Member = INDEX_NONE);
	/** Record index for a struck component (replacement, or an original whose conversion is running). */
	int32 FindRecord(const UPrimitiveComponent* C, int32 Item, const FVector* Point = nullptr) const;
	/** Record-local frame (scale baked into the mesh) -> world, now. */
	FTransform RecordFrame(const FDamaged& D) const;
	/** Query geometry + its frame for a record (its own snapshot, else its source's with the source transform). */
	bool RecordQuery(const FDamaged& D, const FBRQuerySnap*& OutQ, FTransform& OutXf) const;
	void Enqueue(int32 DIdx, FBRWorkItem&& Item, const FBRCarve* Carve);
	void LaunchJob(int32 DIdx);
	void PollJobs();
	void ApplyJob(int32 DIdx, FBRJob& J, double& OutSetMeshMs, double& OutProxyMs);
	void CreateReplacement(int32 DIdx, FBRJob& J);
	void ScheduleCollision();
	void RequestCook(FDamaged& D, UDynamicMeshComponent* C);
	void ProcessDebrisQueue();
	UDynamicMeshComponent* SpawnPiece(FBRPieceOut& P, const FTransform& Xf, const FVector& VelWorldCmS, const FBRMaterialDef& Def,
	                                  const TArray<UMaterialInterface*>& Materials, bool bFx);
	void AttachSag(UDynamicMeshComponent* Piece, UDynamicMeshComponent* ParentComp, const FVector& HingeWorld, const FVector& AxisWorld, double SagDeg);
	void StepStress();
	void StepPlastic();
	void PollStressTasks();
	void ProcessBlasts();
	void BlastObject(FBlastWork& Bw, UPrimitiveComponent* C, int32 Inst);
	void ApplyBlastLoad(FBlastWork& Bw, const FBlastLoad& Load, int32 DIdx, FSource* Src);
	/** Pending carve containing a world point on a record (ray Dir); nullptr if none. */
	const FBRCarve* FindCarve(const FDamaged& D, const FTransform& Xf, const FVector& P, const FVector& Dir, bool bThroughOnly) const;
	void EmitHitLogs(const FBRJob& J, double ApplyShareMs);
	/** BRPIPE hit line for a hit that needs no geometry job (local damage, soil, target plate, no damage, ...). */
	void EmitImmediate(const FHitTiming& Tm, const FString& Obj, FName Mat, EBRDestMat Arch, const TCHAR* Kind, int32 Depth = 0, bool bPromo = false, bool bPulv = false);
	void AcctFrame(double Ms);
	void FlushFrameLine(float DeltaTime);
	UPhysicalMaterial* DebrisPhysMaterial(const FBRMaterialDef& Def);
	void PreconvertTick();

	UFUNCTION()
	void OnDebrisHit(UPrimitiveComponent* HitComp, AActor* Other, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	// ─── CORE (wave 3): record lifetime + active lists (no per-tick scan of every record) ──────────────────────────────
	/** Drops record Idx (merged-mesh head: its members first, head last): every index / list / map entry goes, a level
	 *  object leaves a slim FRestore so key H still shows the original. The component is the caller's business. */
	void FreeRec(int32 Idx);
	static void AddSorted(TArray<int32>& List, int32 Idx);
	void NoteCollActive(int32 Idx) { AddSorted(CollActive, Idx); }
	// ─── CORE (wave 3): fragments (BRDestructionSubsystem_Fragments.cpp) ─────────────────────────────────────────────
	/** Per-material piece sizes (Materials/frag.json frag.*, code defaults per archetype). */
	struct FFragParams
	{
		float DustCm = 1.f;        // smaller pieces are dust / crumbs (VFX), never bodies
		float PromoteCm = 2.5f;    // a hit on a piece at least this big (bounding radius) breaks it like an object
		float CrushJPerKg = 1000.f;
		bool bPulverize = true;    // below PromoteCm a hit crushes it to dust (false: metals / rubber are dented / pushed)
		float VisBlockCm = 1.25f;  // pieces at least this big block bullets (ECC_Visibility)
		float BreakJPerKg = 0.f;   // MATS frag.breakJPerKg: a struck piece breaks apart whole above this J per kg (0 = never)
	};
	static FFragParams FragParams(const FBRMaterialDef& Def);
	/** Bullet hit on an FDebris piece: promote it to a full record (>= promoteCm) or crush / push it. */
	FBRHitResponse HitPiece(int32 DebrisIdx, const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, int32& OutRecord);
	/** FDebris piece -> full damage record (lazy: its mesh is copied by the record's first job on a worker). */
	int32 PromoteDebris(int32 DebrisIdx);
	/** Idle fragment record -> lightweight FDebris again (drops master / query / hull). */
	void HibernateRec(int32 DIdx);
	void TickFragments();
	/** A piece turns to dust (crushed by a hit / blast, or evicted by the budget): FX scaled by its mass, gone. */
	void DustPiece(UPrimitiveComponent* C, EBRDestMat Mat, FName MatId, float SizeCm, float MassKg, bool bLoud);
	int32 AddDebris(FDebris&& Db);
	void RemoveDebrisAt(int32 I);
	/** A latent registered body was hit / blasted: its live piece now (OnFragmentReplaced fired), null if it failed. */
	UDynamicMeshComponent* ReplaceLatent(UPrimitiveComponent* Body);
	/** Piece from a caller's mesh (frame Xf, scale 1): prepare (centre, hull, mass) + body. */
	UDynamicMeshComponent* MakeFragment(UE::Geometry::FDynamicMesh3&& Mesh, const FTransform& Xf, const FVector& LinVelCmS, const FVector& AngVelRadS,
	                                    const FBRFragmentDesc& Desc, float MassOverrideKg);
	/** Waits (game thread, max TimeoutS) for workers still copying a piece's mesh (reset / teardown). */
	void WaitAdoptJobs(double TimeoutS);
	void DeferDestroy(UPrimitiveComponent* C, double DelayS);
	/** Height of the landscape at (X, Y) within [ZFrom, ZTo] (heightfields are what fast pieces tunnel through). */
	bool LandscapeZ(const FVector& XY, double ZFrom, double ZTo, double& OutZ) const;
	/** Pieces that ended up under the landscape (tunnelled) turn to dust: new pieces first, then round robin. */
	void CheckUnderground();
	/** An impulse on a piece resting on the landscape never drives it INTO the ground (the ground takes that part) and a
	 *  piece is never pushed faster than fragments.pushMaxDvMs by one hit; CCD while it is fast. */
	FVector GroundSafeImpulse(UPrimitiveComponent* C, const FVector& ImpulseKgCmS, float MassKg) const;
	static bool ReplacementSimplePhysics();
	int32 GroundCursor = 0;
	/** ISM instances we hid for a replacement are found again at reset even if the component's instance order changed. */
	void RestoreIsmInstance(class UInstancedStaticMeshComponent* Ism, int32 Instance, const FTransform& InstanceRel);
	int32 Lost = 0;                           // pieces found under the landscape (tunnelled) and removed
	// CORE round 3: blasts only touch pieces they push noticeably; pile sleeps fast afterwards; piece hulls cook async
	int32 BlastQuiet = 0;                     // pieces a blast reached but left alone (beyond blast.pieceMaxScaledDistance / < pieceMinDvMs)
	double LastBlastT = -1e9, LastSleepPassT = 0.0;
	int32 PostBlastSlept = 0;
	/** SpikeCheck: wall clock of the previous tick, dumps so far, last dump (world s). */
	double SpikeLastWall = 0.0;
	int32 SpikeDumps = 0;
	double SpikeLastT = -10.0;
	/** PhysGuardTick: the scene whose solver the step timer is bound to, the timer (written by the solver's pre / post
	 *  advance callbacks on the physics thread; the lambdas hold the shared pointer, never this), last step (ms),
	 *  consecutive slow steps, stats. */
	struct FBRPhysTimer
	{
		std::atomic<uint64> Start{0};
		std::atomic<uint64> LastCycles{0};
		std::atomic<uint32> Steps{0};
	};
	TSharedPtr<FBRPhysTimer, ESPMode::ThreadSafe> PhysTimer;
	uint32 PhysStepsSeen = 0;
	const void* PhysBoundScene = nullptr;
	FDelegateHandle PhysPreHandle, PhysPostHandle;
	double PhysLastStepMs = 0.0, PhysMaxStepMs = 0.0;
	bool bPhysStepNew = false;
	int32 PhysSlowSteps = 0, PhysGuardActs = 0, PhysGuardSlept = 0, PhysGuardDusted = 0, Runaways = 0;
	double RunawayCheckT = 0.0;
	bool bAirFast = false;
	struct FPendingBody
	{
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		FVector Vel = FVector::ZeroVector, AngVel = FVector::ZeroVector;
		double T = 0.0;
	};
	TArray<FPendingBody> PendingBodies;
	int32 AsyncCooked = 0, AsyncCookFallbacks = 0;
	bool bPreloaded = false;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Preloaded;
	void SleepPass(float LinCmS, bool bPostBlast);
	// FLOAT
	TArray<FBox> WakeQueue;
	void TickWake();
	int32 FloatWoken = 0, FloatSleepDeferred = 0, FloatFreezeDeferred = 0, FloatWakeCalls = 0;
	int32 SupportChecksLeft = 0;
	/** FLOAT safety net (every budget pass): a few resting pieces / baked crumbs per pass are checked for support (round
	 *  robin); one that rests on nothing wakes (frozen: unfreezes, baked: comes back as a body). Catches every support
	 *  removal no hook saw. */
	void FloatNet();
	int32 FloatNetCursor = 0, FloatNetBakeCursor = 0, FloatNetRecCursor = 0, FloatNetWoken = 0, FloatUnbaked = 0;
	void TickPendingBodies();
	void PreloadAssets();
	// round 4: settled crumbs merged into one render-only mesh per cell (1,600 pieces != 1,600 scene proxies)
	/** FLOAT: what a baked crumb needs to become a body again when what it rested on goes away. */
	struct FBakedPiece
	{
		FBox Box = FBox(ForceInit);             // world bounds when baked
		TArray<int32> Tris;                     // its triangle ids in the cell mesh (ids stay stable: no compaction)
		TArray<uint8> TriSlot;                  // per triangle: material slot of the piece (index into PieceMats)
		TArray<TWeakObjectPtr<UMaterialInterface>> PieceMats;
		FName MatId;
		EBRDestMat Mat = EBRDestMat::Wood;
		float MassKg = 0.01f, SizeCm = 1.f;
		uint8 Depth = 1;
	};
	struct FBakeCell
	{
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		TArray<TObjectPtr<UMaterialInterface>> Mats;
		int32 Tris = 0, Pieces = 0;
		TArray<FBakedPiece> Items;
	};
	/** FLOAT: baked crumbs inside Box that no longer touch anything come back as bodies (at most MaxPieces). */
	int32 UnbakeRegion(const FBox& Box, int32 MaxPieces);
	bool BakedTouches(const FBakedPiece& Bp) const;
	int32 UnbakeItem(const FIntVector& Key, int32 I);
public:
	int32 UnbakeAllForTest();
private:
	TMap<FIntVector, FBakeCell> BakeCells;
	int32 BakedPieces = 0;
	void BakePass();
	void ResetBake();
	// round 5 (QA F2 Insights: render-thread spikes of 60-80 ms, ~31 ms of them distance-field scene updates): movable
	// static meshes with a mesh distance field leave the DF scene while they move (one batched change, a few per frame) and
	// come back once they have rested for fragments.df.restoreAfterS
	struct FDfTrack
	{
		TWeakObjectPtr<UPrimitiveComponent> C;
		FVector LastPos = FVector::ZeroVector;
		double LastMoveT = 0.0;
		bool bExcluded = false;
	};
	struct FDfOp
	{
		TWeakObjectPtr<UPrimitiveComponent> C;
		bool bExclude = true;
	};
	TArray<FDfTrack> DfTracked;
	TArray<FDfOp> DfOps;
	int32 DfExclusions = 0, DfRestores = 0;
	bool bDfInit = false;
	FDelegateHandle DfSpawnHandle;
public:
	/** Take a component out of the distance-field scene now-ish (batched; CORE / COVERAGE / BOOM may call it). */
	void ExcludeFromDistanceFields(UPrimitiveComponent* C);
	/** round 5: ISM instance hides / restores rebuild the whole component's render state (old, A/B only: br.dest.IsmMarkDirty 1)
	 *  instead of the incremental instance update. */
	static bool IsmFullRebuild();
private:
	void DfTrackComp(UPrimitiveComponent* C);
	void DfInit();
	void DfPass();
	void DfTick();
	void DfResetAll();
	static bool BlastPieceRules();
	struct FLatentFrag
	{
		TWeakObjectPtr<UPrimitiveComponent> Body;
		TSharedPtr<const UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
		FBRFragmentDesc Desc;
		TArray<TWeakObjectPtr<UMaterialInterface>> Mats;
	};
	TMap<FObjectKey, FLatentFrag> Latent;     // registered bodies (RegisterFragment), replaced on their first damaging hit
	TArray<int32> FragRecs;                   // live promoted (fragment) records
	TArray<TSharedPtr<FBRJob, ESPMode::ThreadSafe>> AdoptJobs;   // parallel to AdoptComps: worker still reads that mesh
	TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, double>> DeferredKill;   // hidden now, destroyed later (pieces queued)
	TArray<TFunction<void()>> PendingFragments;   // SpawnFragment calls over this frame's body cap
	TArray<FBRRec> PendingFree;               // fragment records that broke up completely (freed next tick)
	double FragTickT = 0.0;
	int32 Promotions = 0, Hibernations = 0, Pulverized = 0, Evicted = 0, LatentReplaced = 0;

	TArray<int32> Waiting;                    // records with queued work (launched when their job / stress step ends)
	TArray<int32> CollActive;                 // static replacements with a cook in flight or dirty collision
	TArray<int32> StressActive;               // records with a stress graph
	TArray<int32> PlasticActive;              // records whose plastic lattice is moving
	TArray<FRestore> Restores;                // freed level objects (key H)
	TMap<FObjectKey, int32> ExtInteriorSlot;  // spawned dynamic meshes we appended an interior slot to (kept across resets)

	TMap<TObjectKey<UStaticMesh>, TSharedPtr<FSource, ESPMode::ThreadSafe>> Sources;
	FRecStore Damaged;
	TMap<TPair<FObjectKey, int32>, int32> DamagedIndex;
	TMap<FObjectKey, int32> CompIndex;        // replacement component -> Damaged index
	TArray<FPendingConv> PendingConv;
	TArray<FDebris> Debris;
	TMap<FObjectKey, int32> DebrisIndex;
	TArray<FDebrisSpawn> DebrisQueue;
	TArray<int32> JobOrder;                   // records with a job, in launch order (applied in this order)
	TArray<int32> Uncooked;                   // converted records whose first collision cook has not landed
	TMap<int32, FHitLog> HitLogs;
	TArray<FBlastWork> Blasts;
	TArray<TSharedPtr<FBRStressTask, ESPMode::ThreadSafe>> StressTasks;
	TArray<TWeakObjectPtr<UStaticMesh>> PreQueue;   // pre-conversion candidates (closest first)
	bool bPreScanned = false;
	int32 CurrentShot = 0;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> GlassComps;   // components with a glass slot (blast outer ring), from the pre-conversion scan
	uint32 Gen = 1;                           // bumped by ResetAll: results of older jobs are dropped
	int32 HitIdCounter = 0, CarveSeq = 0, BlastCounter = 0;
	// frame accounting (BRPIPE frame lines)
	uint64 AcctFrameN = 0;
	double AcctGtMs = 0.0;
	int32 AcctHits = 0, AcctApplies = 0, AcctBodies = 0, AcctCooks = 0;
	double AcctApplyMs = 0.0, AcctDebrisMs = 0.0, AcctCollMs = 0.0;
	int32 BodiesThisFrame = 0;
	double BudgetT = 0.0;

	UPROPERTY(Transient) TObjectPtr<AActor> Host;
	UPROPERTY(Transient) TArray<TObjectPtr<UPrimitiveComponent>> Spawned;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> InteriorMids;
	UPROPERTY(Transient) TMap<FName, TObjectPtr<UPhysicalMaterial>> DebrisPhysMats;
	UPROPERTY(Transient) TArray<TObjectPtr<UPhysicsConstraintComponent>> SagConstraints;
	UPROPERTY(Transient) TArray<TObjectPtr<UDynamicMeshComponent>> AdoptComps;   // pieces whose mesh a worker is copying
	TMap<FName, int32> InteriorMidIndex;

	bool bPrepared = false;
	int32 PreparedLevels = 0;
	double PrepareCheckT = 0.0;
	int32 PreparedCollisionComps = 0;
	double Now = 0.0;
	int32 HitCount = 0;
	int32 SeedCounter = 1;
	// timing stats (ms) of ApplyBulletHit (sync part) on already-converted objects / first hits
	TArray<float> HitMsConverted, HitMsFirst;
	// pipeline stats (BRPIPE): per-hit game-thread ms (sync + apply share), worker ms, latency frames; blasts
	TArray<float> PipeGtMs, PipeWorkerMs, PipeLatFrames;
	int32 JobsLaunched = 0, JobsApplied = 0, JobsStale = 0, OverflowFx = 0, CooksRequested = 0, StressFailures = 0;
	int32 ThrownCount = 0;
};
