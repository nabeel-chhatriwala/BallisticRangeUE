// PIPE (wave 2): private types of the asynchronous cutting pipeline of UBRDestructionSubsystem (included by the
// BRDestructionSubsystem*.cpp files only). Everything here is plain data: worker-thread safe, no UObject access.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRStress.h"
#include "Destruction/BRPlastic.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAABBTree3.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "Stats/Stats.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include <atomic>

// STRESS's richer API (ApplyFailure / NeedsStep / ModeName) is declared in BRStress.h but only linkable once BRStress.cpp
// defines it: STRESS adds `#define BRSTRESS_V2 1` to BRStress.h at that point and PIPE switches to it. Until then failures
// are cut with BRMeshOps::SplitAtPlane and the graph is stepped while it was loaded recently.
#ifndef BRSTRESS_V2
#define BRSTRESS_V2 0
#endif

// ─── Phase 0: stat / Insights scopes on every hit stage (`stat BRDest`, Unreal Insights CPU track "BRDest_*") ─────
DECLARE_STATS_GROUP(TEXT("BRDest"), STATGROUP_BRDest, STATCAT_Advanced);
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit (game thread, sync)"), STAT_BRDest_Hit, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit: classify"), STAT_BRDest_Classify, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit: source / record"), STAT_BRDest_Source, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit: thickness"), STAT_BRDest_Thick, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit: penetration"), STAT_BRDest_Pen, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit: FX"), STAT_BRDest_Fx, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Hit: enqueue / launch"), STAT_BRDest_Enqueue, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Bullet trace refine"), STAT_BRDest_Refine, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Tick"), STAT_BRDest_Tick, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Apply (time-sliced)"), STAT_BRDest_Apply, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Apply: SetMesh"), STAT_BRDest_SetMesh, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Apply: proxy rebuild"), STAT_BRDest_Proxy, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Apply: conversion component"), STAT_BRDest_Replace, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Collision cook request"), STAT_BRDest_Coll, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Debris bodies"), STAT_BRDest_Debris, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Blast (game thread)"), STAT_BRDest_Blast, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Surface hooks"), STAT_BRDest_Surface, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: job"), STAT_BRDest_WJob, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: conversion copy"), STAT_BRDest_WConvert, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: mesh ops"), STAT_BRDest_WOps, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: cleanup / render copy"), STAT_BRDest_WRender, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: query snapshot"), STAT_BRDest_WQuery, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: hulls / pieces"), STAT_BRDest_WHull, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: stress"), STAT_BRDest_WStress, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: plastic"), STAT_BRDest_WPlastic, STATGROUP_BRDest, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Worker: source build"), STAT_BRDest_WSource, STATGROUP_BRDest, );

#define BRDEST_SCOPE(Name) SCOPE_CYCLE_COUNTER(STAT_BRDest_##Name); TRACE_CPUPROFILER_EVENT_SCOPE(BRDest_##Name)

/** Immutable ray-query geometry (positions + triangles, AABB tree when big). Never moved after Make (the tree points at Mesh). */
struct FBRQuerySnap
{
	UE::Geometry::FDynamicMesh3 Mesh;
	TUniquePtr<UE::Geometry::FDynamicMeshAABBTree3> Tree;
	FBox Bounds = FBox(ForceInit);
	/** +1: outward normals are (B-A)x(C-A), -1: the opposite, 0: unknown (open / flat mesh). From the signed volume. */
	double WindingSign = 0.0;
	struct FHit
	{
		double T = 0.0;          // local ray parameter (unit direction)
		int32 Tid = INDEX_NONE;
		FVector3d N = FVector3d::UnitZ();   // (B-A) x (C-A) of the triangle, normalised
	};
	static TSharedPtr<FBRQuerySnap, ESPMode::ThreadSafe> Make(const UE::Geometry::FDynamicMesh3& M, int32 TreeMinTris);
	/** Every hit of the local ray O + s U (U unit) with s in [SMin, SMax], sorted by s. */
	void RayAll(const FVector3d& O, const FVector3d& U, double SMin, double SMax, TArray<FHit, TInlineAllocator<32>>& Out) const;
};

/** A piece that separated (worker output): recentred mesh + hull + mass. */
struct FBRPieceOut
{
	UE::Geometry::FDynamicMesh3 Mesh;
	FVector3d CentreLocal = FVector3d::Zero();   // centroid in the record frame
	FVector VelLocalCmS = FVector::ZeroVector;
	FKAggregateGeom Agg;
	double VolCm3 = 0.0, MassKg = 0.0;
	float Radius = 0.f;
	float BoundRadius = 0.f;                     // CORE round 3: bounding radius (Radius may be the smaller effective one)
	bool bChip = false;                          // too small for a rigid body: FX
	int32 ItemIdx = 0;                           // work item that produced it
	FName MatId;                                 // MATS (wave 3) FResult::PieceMaterialIds: None = the parent's material
	bool bSag = false;                           // hangs from a yielding hinge (breakable constraint), record frame
	FVector HingeLocal = FVector::ZeroVector, HingeAxisLocal = FVector::RightVector;
	double SagDeg = 0.0;
};

/** One worker job on one record: the record's master mesh is moved in and comes back with the results. */
struct FBRJob
{
	// in
	FBRRec Rec;                           // the record (a freed / reused slot never matches: the result is dropped)
	uint32 Gen = 0;
	int32 InVersion = 0;
	bool bConvert = false;
	TSharedPtr<const UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Source;   // conversion: cached source (unscaled)
	TSharedPtr<const TArray<TArray<int32>>, ESPMode::ThreadSafe> Members;        // conversion of one member of a merged mesh
	int32 MemberIdx = INDEX_NONE;
	FVector Scale = FVector::OneVector;
	// CORE (wave 3) promotion of a piece: its component's mesh is copied HERE (worker), the component is kept alive by the
	// subsystem (AdoptComps) and nobody writes that mesh while the job runs (no-op deleter: we do not own it)
	bool bAdopt = false;
	bool bInvalidMesh = false;            // the adopted (foreign) mesh failed FDynamicMesh3 / overlay validity: no cut on it
	TSharedPtr<const UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> AdoptSrc;
	TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;            // master in / out
	BRMeshOps::FMaterialParams Params;
	int32 InteriorId = 0;
	TArray<FBRWorkItem> Items;
	int32 TriCap = 0;
	double DecimateTarget = 0.7;          // CORE wave 3: over TriCap -> BRMeshOps::Decimate to this fraction of the cap
	double DecimateLockCm = 6.0;          // vertices this close to a hit of this job keep their detail
	int32 DecimateFlags = 6;              // W12 DEST: BRMeshOps::DecimateWith flags (destruction.json damage.decimateFlags)
	double DecimateMaxErrorCm = 0.0;      // W12 DEST: shape envelope of flag 256 (damage.decimateMaxErrorCm)
	int32 TreeMinTris = 3000;
	bool bWantHull = false, bHullIfPieces = false;
	int32 HullMaxPts = 32;
	double DensityKgM3 = 1000.0, SheetCm = 0.2, MinPieceRadiusCm = 0.5;
	bool bShellPieces = false;            // CORE (wave 3): pieces of a shell keep their bounding radius (thin sheets)
	int32 PieceHullMaxPts = 32;           // convex hull points of separated pieces
	int32 SmallHullPts = 32;              // CORE round 3: ... of pieces below SmallPieceCm
	bool bClosedIn = false;               // CORE round 4: the record's mesh was closed (its volume means something)
	float SmallPieceCm = 0.f;
	bool bEffectiveRadius = false;        // CORE (wave 3): solid pieces: size = min(bounding radius, 1.4 x volume radius)
	double SliverMinCm = 0.05;
	// stress / plastic (the job is the only user of these while it runs)
	TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe> Stress;
	bool bStressBuild = false;
	bool bStressCopy = false;             // hand a copy of the result to a separate graph build (not in this job: up to ~0.4 s)
	bool bStressResync = false;           // the graph was built from an older version of the mesh: OnMeshChanged first
	TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> StressMesh;
	BRStress::FParams StressParams;
	TArray<FVector> StressAnchors;
	FVector GravityLocal = FVector(0, 0, -980.0);
	FTransform ToWorld;
	double MassKg = 1.0;
	int32 StressIterations = 6;
	double StressDt = 1.0 / 30.0;
	double ShellWallCm = 0.0;
	TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe> Plastic;
	bool bPlasticBuild = false;
	BRPlastic::FParams PlasticParams;
	double PlasticRadiusCm = 30.0;
	// out
	UE::Geometry::FDynamicMesh3 Render;
	bool bRender = false;
	TSharedPtr<FBRQuerySnap, ESPMode::ThreadSafe> Query;
	TArray<TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe>> Pieces;
	TSharedPtr<FKAggregateGeom, ESPMode::ThreadSafe> Hull;
	double HullCm3 = 0.0;
	bool bChanged = false, bOpsChanged = false, bDestroyed = false, bPlasticMoving = false;
	bool bSimulateWhole = false;          // a stress release: the whole remaining object becomes a rigid body
	int32 NumStressFailures = 0;
	TArray<FVector> CutPlanesLocal;       // point, normal pairs of stress cuts (SURFACE cut-edge bands)
	// CORE (wave 3): what is left after the edits (mass ratio of the record = VolOut / VolIn; size / bounds)
	bool bTrackVolume = false;            // compute VolIn / VolOut (records whose mass matters: loose / simulating / pieces)
	double VolIn = 0.0, VolOut = 0.0;     // closed-mesh volume before / after (0 = unknown: open mesh)
	double PiecesVolCm3 = 0.0;            // volume that left as pieces / chips (fallback for open meshes)
	FBox BoundsOut = FBox(ForceInit);
	int32 NumDecimated = 0, TrisBeforeDecimate = 0;
	FString ShapeLog;                     // W12 DEST diagnostic: stages that grew the mesh bounds by > 2 cm (logged on the game thread)
	FBox HullBox = FBox(ForceInit);       // W12 DEST: the loose prop's current hull (local), for the shrink test below
	double HullShrinkCm = 0.0;            // W12 DEST: > 0: a hull face this far outside the edited mesh rebuilds the hull
	bool bHullShrunk = false;             // W12 DEST: the hull was rebuilt because the mesh shrank away from it
	bool bPlasticReset = false;           // decimation renumbered the vertices: the lattice is dropped (rebuilt at the next hit)
	int32 NumCapped = 0, TrisOut = 0, NumTears = 0;
	double WorkerMs = 0, ConvMs = 0, OpsMs = 0, RenderMs = 0, QueryMs = 0, HullMs = 0, StressMs = 0, PlasticMs = 0;
	double LaunchSec = 0.0, DoneSec = 0.0;
	uint64 LaunchFrame = 0;
	bool bInline = false;                 // ran on the game thread (pipeline.async = false): its worker time is game-thread time
	std::atomic<bool> bDone{false};
};

/** Stress solve of one graph on a worker (one at a time per graph). */
struct FBRStressTask
{
	FBRRec Rec;
	uint32 Gen = 0;
	bool bBuild = false;                  // graph build (BRStress::Build on its own mesh copy) instead of a Step
	TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
	BRStress::FBuildInput In;
	int32 Version = 0;
	TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe> G;
	double Dt = 0.0;
	int32 Iterations = 8;
	TArray<BRStress::FFailure> Failures;
	double Ms = 0.0;
	std::atomic<bool> bDone{false};
};

namespace BRDestPipe
{
	/** Executes a job (worker thread, or inline when pipeline.async = false). */
	void RunJob(FBRJob& J);
	/** Convex hull of Pts reduced to MaxPts (farthest-point sampling), box fallback; returns the volume (cm3). Pure. */
	double MakeHull(const TArray<FVector3d>& Pts, int32 MaxPts, FKAggregateGeom& Agg, const UE::Geometry::FAxisAlignedBox3d& Bb);
	/** Merged mesh: triangle lists of the separate members (connected components grouped by touching bounds). Empty =
	 *  one object. Pure. */
	void FindMembers(const UE::Geometry::FDynamicMesh3& M, double JoinGapCm, int32 MinMembers, int32 MaxMembers, double MinRadiusCm,
	                 TArray<TArray<int32>>& Out);
	/** LEAD (wave 3 phase 0), game thread, BEFORE RegisterComponent: cached static draw path + rigid virtual-shadow-map
	 *  caching for replacements / pieces whose mesh changes only on applied jobs (br.dest.StaticDraw 0 = the old dynamic
	 *  path, for A/B benches). bFrequentUpdates (plastic lattices stepping every frame) keeps the dynamic path. Setting the
	 *  draw path after registration would flush the render thread (BaseDynamicMeshComponent.cpp SetMeshDrawPath). */
	void SetupDrawPath(class UDynamicMeshComponent* C, bool bFrequentUpdates);
	/** CORE follow-up: br.dest.PiecePhys -- the cost-tuned piece physics setup (1, default) or the 13:00 one (0) for A/B. */
	bool PiecePhysTuned();
	/** CORE round 4: destruction's own worker threads. GThreadPool is backed by the task scheduler, whose waiting threads --
	 *  the GAME thread inside every task wait (EndPhysics, render sync) -- execute queued jobs inline: a 30-250 ms plastic /
	 *  decimate / cut job then ran ON the game thread (QA F1 soak). Jobs on this pool never run on the game thread. */
	class FQueuedThreadPool* JobPool();
	/** Jobs that nevertheless ran on the game thread (count, total ms), for br.dest.Stats. */
	int32 JobsOnGameThread();
	double JobsOnGameThreadMs();
	/** One tuning of br.dest.PiecePhys (bit mask, see the cvar help). */
	bool PiecePhysBit(int32 Bit);
	/** Simple collision of a static mesh scaled like a replacement copy (convex verts baked, boxes / spheres / capsules scaled). */
	void ScaleSimpleGeom(const FKAggregateGeom& In, const FVector& Scale, FKAggregateGeom& Out);
}
