// PIPE (wave 2): asynchronous cutting pipeline of UBRDestructionSubsystem.
//
//  game thread, at the hit (BRDestructionSubsystem.cpp HandleHit): thickness on the query snapshot, terminal ballistics,
//    FX, Enqueue() a work item (+ a pending carve). LaunchJob() moves the record's master mesh into a job and runs it on
//    the thread pool; hits that arrive meanwhile wait in the record's queue and are folded, in order, into the next job.
//  worker (BRDestPipe::RunJob): conversion copy (+ member extraction of merged meshes), BRMeshOps ApplyDamage /
//    SplitAtPlane / TearAt, BRStress build / OnDamage / AddImpulse / OnMeshChanged, BRPlastic build / Impulse / Step /
//    ApplyToMesh / TakeTears, render copy, query snapshot (AABB tree), piece hulls + masses, object hull.
//  game thread, Tick: PollJobs() applies finished jobs in launch order within pipeline.applyBudgetMs (>= 1 per frame):
//    swap the render mesh in, build the render proxy inside the measured slice, create the replacement on a conversion,
//    queue pieces; ScheduleCollision() cooks static replacements asynchronously (one cook in flight per object, throttled;
//    bullets never depend on it: QueryBulletHit / TraceUncooked); ProcessDebrisQueue() creates <= debris.maxBodiesPerFrame
//    rigid bodies per frame (overflow -> FX), low restitution; stress steps on workers; plastic steps; blast fan-out.
#include "Destruction/BRDestructionSubsystem_Pipe.h"

#include "Algo/BinarySearch.h"
#include "Async/Async.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDamageSurface.h"
#include "Destruction/BRDestructionFx.h"
#include "Weapon/BRFxSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "DynamicMesh/MeshTransforms.h"
#include "DynamicSubmesh3.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MeshQueries.h"
#include "Misc/App.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/BodySetup.h"
#include "Misc/QueuedThreadPool.h"
#include <atomic>
#include "PhysicsEngine/PhysicsConstraintComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRPipe, Log, All);

DEFINE_STAT(STAT_BRDest_Hit);
DEFINE_STAT(STAT_BRDest_Classify);
DEFINE_STAT(STAT_BRDest_Source);
DEFINE_STAT(STAT_BRDest_Thick);
DEFINE_STAT(STAT_BRDest_Pen);
DEFINE_STAT(STAT_BRDest_Fx);
DEFINE_STAT(STAT_BRDest_Enqueue);
DEFINE_STAT(STAT_BRDest_Refine);
DEFINE_STAT(STAT_BRDest_Tick);
DEFINE_STAT(STAT_BRDest_Apply);
DEFINE_STAT(STAT_BRDest_SetMesh);
DEFINE_STAT(STAT_BRDest_Proxy);
DEFINE_STAT(STAT_BRDest_Replace);
DEFINE_STAT(STAT_BRDest_Coll);
DEFINE_STAT(STAT_BRDest_Debris);
DEFINE_STAT(STAT_BRDest_Blast);
DEFINE_STAT(STAT_BRDest_Surface);
DEFINE_STAT(STAT_BRDest_WJob);
DEFINE_STAT(STAT_BRDest_WConvert);
DEFINE_STAT(STAT_BRDest_WOps);
DEFINE_STAT(STAT_BRDest_WRender);
DEFINE_STAT(STAT_BRDest_WQuery);
DEFINE_STAT(STAT_BRDest_WHull);
DEFINE_STAT(STAT_BRDest_WStress);
DEFINE_STAT(STAT_BRDest_WPlastic);
DEFINE_STAT(STAT_BRDest_WSource);

using namespace UE::Geometry;

static TAutoConsoleVariable<int32> CVarDestAsync(TEXT("br.dest.Async"), -1,
	TEXT("Cutting pipeline: -1 = destruction.json pipeline.async, 0 = synchronous (wave-1 behaviour, for A/B), 1 = worker jobs."));
static TAutoConsoleVariable<int32> CVarDestStaticDraw(TEXT("br.dest.StaticDraw"), 1,
	TEXT("Replacements / pieces created from now on: 1 = cached static draw path + rigid VSM caching (wave 3), 0 = dynamic draw path "
	     "+ per-frame shadow invalidation (wave 2 behaviour, for A/B benches), 2 = static path for the destruction's own components only "
	     "(not for other systems' meshes: spawns / BOOM / TERRAIN via UBRDestructionSubsystem::SetupDrawPath), 3 = only for those."));

void BRDestPipe::SetupDrawPath(UDynamicMeshComponent* C, bool bFrequentUpdates)
{
	const int32 Mode = CVarDestStaticDraw.GetValueOnGameThread();
	if (!C || bFrequentUpdates || Mode == 0 || Mode == 3)
	{
		return;
	}
	ensureMsgf(!C->IsRegistered(), TEXT("SetupDrawPath after RegisterComponent flushes the render thread"));
	C->SetMeshDrawPath(EDynamicMeshDrawPath::StaticDraw);
	// the dynamic-mesh proxy is "deformable" by default: with r.Shadow.Virtual.Cache.DeformableMeshesInvalidate every visible
	// piece re-rendered its VSM pages every frame. Rigid: invalidated only when it moves / is added / removed.
	C->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;
}

static TAutoConsoleVariable<int32> CVarReplacementSimple(TEXT("br.dest.ReplacementSimple"), -1,
	TEXT("CORE: static replacements created from now on: physics on the source's simple shapes (1) or on the damaged mesh "
	     "(0, complex-as-simple, wave 2); -1 = destruction.json collision.replacementSimplePhysics."));

bool UBRDestructionSubsystem::ReplacementSimplePhysics()
{
	const int32 V = CVarReplacementSimple.GetValueOnGameThread();
	return V < 0 ? BRDestCfg::Get().bReplacementSimplePhysics : V != 0;
}

void BRDestPipe::ScaleSimpleGeom(const FKAggregateGeom& In, const FVector& Scale, FKAggregateGeom& Out)
{
	const FVector S = Scale;
	const FVector A = Scale.GetAbs();
	const double M = A.GetMax();
	for (const FKConvexElem& E : In.ConvexElems)
	{
		FKConvexElem N;
		const FTransform T = E.GetTransform();
		for (const FVector& V : E.VertexData)
		{
			N.VertexData.Add(T.TransformPosition(V) * S);
		}
		if (N.VertexData.Num() >= 4)
		{
			N.UpdateElemBox();
			Out.ConvexElems.Add(MoveTemp(N));
		}
	}
	for (const FKBoxElem& B : In.BoxElems)
	{
		FKBoxElem N = B;
		N.Center = B.Center * S;
		N.X = static_cast<float>(B.X * A.X);
		N.Y = static_cast<float>(B.Y * A.Y);
		N.Z = static_cast<float>(B.Z * A.Z);
		Out.BoxElems.Add(N);
	}
	for (const FKSphereElem& Sp : In.SphereElems)
	{
		FKSphereElem N = Sp;
		N.Center = Sp.Center * S;
		N.Radius = static_cast<float>(Sp.Radius * M);
		Out.SphereElems.Add(N);
	}
	for (const FKSphylElem& Sy : In.SphylElems)
	{
		FKSphylElem N = Sy;
		N.Center = Sy.Center * S;
		N.Radius = static_cast<float>(Sy.Radius * FMath::Max(A.X, A.Y));
		N.Length = static_cast<float>(Sy.Length * A.Z);
		Out.SphylElems.Add(N);
	}
}

void UBRDestructionSubsystem::SetupDrawPath(UDynamicMeshComponent* C, bool bFrequentUpdates)
{
	// other systems' components (BRSpawnSubsystem spawns, BOOM, TERRAIN ...): br.dest.StaticDraw 1 / 3 (2 = ours only)
	const int32 Mode = CVarDestStaticDraw.GetValueOnGameThread();
	if (!C || bFrequentUpdates || Mode == 0 || Mode == 2)
	{
		return;
	}
	ensureMsgf(!C->IsRegistered(), TEXT("SetupDrawPath after RegisterComponent flushes the render thread"));
	C->SetMeshDrawPath(EDynamicMeshDrawPath::StaticDraw);
	C->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;
}

namespace
{
/** BRStress / BRPlastic ResolveParams read the data registry: cached per material, re-read on every BRData reload. */
template <typename TParams, typename TFn>
const TParams& CachedParams(TMap<FName, TParams>& Cache, int32& CacheVersion, EBRDestMat Arch, FName MatId, TFn&& Resolve)
{
	if (CacheVersion != BRData::Version())
	{
		Cache.Reset();
		CacheVersion = BRData::Version();
	}
	const FName Key(*FString::Printf(TEXT("%d/%s"), static_cast<int32>(Arch), *MatId.ToString()));
	if (const TParams* P = Cache.Find(Key))
	{
		return *P;
	}
	return Cache.Add(Key, Resolve(Arch, MatId));
}
TMap<FName, BRStress::FParams> GStressParams;
TMap<FName, BRPlastic::FParams> GPlasticParams;
int32 GStressParamsV = -1, GPlasticParamsV = -1;

double Sec()
{
	return FPlatformTime::Seconds();
}
double MsSince(double T0)
{
	return (FPlatformTime::Seconds() - T0) * 1000.0;
}
bool PipeAsync()
{
	const int32 V = CVarDestAsync.GetValueOnGameThread();
	return V < 0 ? BRDestCfg::Get().bAsync : V != 0;
}
float Pct(TArray<float> V, float P)
{
	if (V.Num() == 0)
	{
		return 0.f;
	}
	V.Sort();
	return V[FMath::Clamp(FMath::RoundToInt(P / 100.f * (V.Num() - 1)), 0, V.Num() - 1)];
}
FString NoSpaces(FString S)
{
	S.ReplaceInline(TEXT(" "), TEXT("_"));
	return S;
}

/** Recentre + hull + mass of a separated piece (worker). */
TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe> PreparePiece(FDynamicMesh3&& Piece, const FVector& VelLocal, const FBRJob& J, int32 ItemIdx)
{
	TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe> P = MakeShared<FBRPieceOut, ESPMode::ThreadSafe>();
	P->Mesh = MoveTemp(Piece);
	P->VelLocalCmS = VelLocal;
	P->ItemIdx = ItemIdx;
	FVector3d Ctr = FVector3d::Zero();
	int32 N = 0;
	for (const int32 V : P->Mesh.VertexIndicesItr())
	{
		Ctr += P->Mesh.GetVertex(V);
		++N;
	}
	if (N == 0 || P->Mesh.TriangleCount() == 0)
	{
		return nullptr;
	}
	Ctr /= N;
	if (!FMath::IsFinite(Ctr.X) || !FMath::IsFinite(Ctr.Y) || !FMath::IsFinite(Ctr.Z))
	{
		return nullptr;   // degenerate piece (NaN vertices): never reaches physics
	}
	if (P->VelLocalCmS.ContainsNaN())
	{
		P->VelLocalCmS = FVector::ZeroVector;
	}
	MeshTransforms::Translate(P->Mesh, -Ctr);
	P->CentreLocal = Ctr;
	const FAxisAlignedBox3d Bb = P->Mesh.GetBounds();
	P->Radius = static_cast<float>(Bb.Extents().Length());
	P->BoundRadius = P->Radius;
	if (!FMath::IsFinite(P->Radius))
	{
		return nullptr;
	}
	if (P->Radius < J.MinPieceRadiusCm)
	{
		P->bChip = true;   // FX particle, not a rigid body
		P->Mesh.Clear();
		return P;
	}
	const FVector2d VA = TMeshQueries<FDynamicMesh3>::GetVolumeArea(P->Mesh);
	if (J.bEffectiveRadius && !J.bShellPieces && P->Mesh.IsClosed() && FMath::Abs(VA.X) > 0.0)
	{
		// CORE (wave 3): a splinter / sliver is as "big" as its volume, not its length: size = min(bounding radius,
		// 1.4 x the radius of the equal-volume sphere) -- the factor makes a compact piece keep its bounding radius
		const double REq = FMath::Pow(3.0 * FMath::Abs(VA.X) / (4.0 * UE_DOUBLE_PI), 1.0 / 3.0);
		P->Radius = FMath::Min(P->Radius, static_cast<float>(1.4 * REq));
		if (P->Radius < J.MinPieceRadiusCm)
		{
			P->bChip = true;
			P->Mesh.Clear();
			return P;
		}
	}
	TArray<FVector3d> Pts;
	Pts.Reserve(P->Mesh.VertexCount());
	for (const int32 V : P->Mesh.VertexIndicesItr())
	{
		Pts.Add(P->Mesh.GetVertex(V));
	}
	const double HullVol = BRDestPipe::MakeHull(Pts, P->Radius < J.SmallPieceCm ? FMath::Min(J.PieceHullMaxPts, J.SmallHullPts) : J.PieceHullMaxPts, P->Agg, Bb);
	P->VolCm3 = FMath::Abs(VA.X);
	if (!P->Mesh.IsClosed() || P->VolCm3 <= 0.0)
	{
		P->VolCm3 = FMath::Min(HullVol, VA.Y * 0.5 * J.SheetCm);
	}
	P->MassKg = FMath::Max(0.002, P->VolCm3 * 1e-6 * J.DensityKgM3);
	// a sliver / zero-volume piece (flat, needle) or non-finite hull: no rigid body (Chaos NaN inertia), a particle instead
	bool bHullOk = FMath::IsFinite(HullVol) && HullVol > 0.0;
	for (const FKConvexElem& E : P->Agg.ConvexElems)
	{
		for (const FVector& V : E.VertexData)
		{
			bHullOk &= !V.ContainsNaN();
		}
	}
	const double MinDim = FMath::Min3(Bb.Width(), Bb.Height(), Bb.Depth());
	if (!FMath::IsFinite(P->MassKg) || !FMath::IsFinite(P->VolCm3) || !bHullOk || MinDim < (J.bShellPieces ? 0.05 : J.SliverMinCm))
	{
		P->bChip = true;
		P->Mesh.Clear();
	}
	return P;
}
}

// ─── worker ──────────────────────────────────────────────────────────────────────────────────────────────────────────
static TAutoConsoleVariable<int32> CVarOwnPool(TEXT("br.dest.OwnPool"), 1,
	TEXT("CORE round 4: destruction jobs on CORE's own worker threads (1) or on the engine thread pool (0, whose waiting game "
	     "thread may run them inline)."));
static std::atomic<int32> GJobsOnGT{0};
static std::atomic<int64> GJobsOnGTUs{0};

FQueuedThreadPool* BRDestPipe::JobPool()
{
	static FQueuedThreadPool* Pool = nullptr;
	if (CVarOwnPool.GetValueOnAnyThread() == 0)
	{
		return GThreadPool;
	}
	if (!Pool)
	{
		FQueuedThreadPool* P = FQueuedThreadPool::Allocate();   // classic pool: dedicated threads, no task-graph inlining
		const int32 N = FMath::Clamp(FPlatformMisc::NumberOfCoresIncludingHyperthreads() / 4, 2, 4);
		if (P && P->Create(N, 1024 * 1024, TPri_SlightlyBelowNormal, TEXT("BRDestJobs")))
		{
			Pool = P;
		}
		else
		{
			delete P;
			return GThreadPool;
		}
	}
	return Pool;
}

int32 BRDestPipe::JobsOnGameThread()
{
	return GJobsOnGT.load();
}

double BRDestPipe::JobsOnGameThreadMs()
{
	return static_cast<double>(GJobsOnGTUs.load()) / 1000.0;
}

void BRDestPipe::RunJob(FBRJob& J)
{
	BRDEST_SCOPE(WJob);
	const double T0 = Sec();
	struct FGtGuard
	{
		double T0;
		bool bGT, bInline;
		~FGtGuard()
		{
			if (bGT && !bInline)
			{
				++GJobsOnGT;
				GJobsOnGTUs += static_cast<int64>((Sec() - T0) * 1e6);
			}
		}
	} GtGuard{T0, IsInGameThread(), J.bInline};
	if (J.bConvert)
	{
		BRDEST_SCOPE(WConvert);
		const double C0 = Sec();
		J.Mesh = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
		if (J.Source.IsValid())
		{
			if (J.Members.IsValid() && J.Members->IsValidIndex(J.MemberIdx))
			{
				FDynamicSubmesh3 Sub(J.Source.Get(), (*J.Members)[J.MemberIdx], static_cast<int>(EMeshComponents::All), true);
				*J.Mesh = MoveTemp(Sub.GetSubmesh());
			}
			else
			{
				*J.Mesh = *J.Source;
			}
			if (!J.Scale.Equals(FVector::OneVector, 1e-4))
			{
				MeshTransforms::Scale(*J.Mesh, FVector3d(J.Scale), FVector3d::ZeroVector, true);
			}
		}
		J.bChanged = J.Mesh->TriangleCount() > 0;
		J.ConvMs = MsSince(C0);
	}
	if (J.bAdopt)
	{
		// CORE (wave 3): a promoted piece -- copy its component's mesh here, not on the game thread
		BRDEST_SCOPE(WConvert);
		const double C0 = Sec();
		J.Mesh = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
		if (J.AdoptSrc.IsValid())
		{
			*J.Mesh = *J.AdoptSrc;
		}
		J.AdoptSrc.Reset();
		// a piece another system built (BOOM shells, TERRAIN clumps ...) is checked once before any cut: a malformed mesh /
		// overlay would crash the geometry ops on this worker and take the game down (BOOM t2, FMeshPlaneCut::HoleFill)
		if (J.Mesh->TriangleCount() > 0)
		{
			// (FDynamicMesh3::CheckValidity also validates the attribute set / overlays, DynamicMesh3.cpp)
			const bool bOk = J.Mesh->CheckValidity(FDynamicMesh3::FValidityOptions::Permissive(), EValidityCheckFailMode::ReturnOnly);
			J.bInvalidMesh = !bOk;
		}
		J.ConvMs = MsSince(C0);
	}
	if (!J.Mesh.IsValid())
	{
		J.WorkerMs = MsSince(T0);
		return;
	}
	FDynamicMesh3& M = *J.Mesh;
	// CORE (wave 3): volume before the edits (mass ratio after splits / holes; closed meshes only)
	auto ClosedVolume = [](const FDynamicMesh3& X) -> double
	{
		if (X.TriangleCount() == 0 || !X.IsClosed())
		{
			return 0.0;
		}
		const double V = FMath::Abs(TMeshQueries<FDynamicMesh3>::GetVolumeArea(X).X);
		return FMath::IsFinite(V) ? V : 0.0;
	};
	if (J.bTrackVolume)
	{
		J.VolIn = ClosedVolume(M);
		J.bClosedIn = J.VolIn > 1e-3;
	}
	if (J.bStressResync && J.Stress.IsValid())
	{
		BRDEST_SCOPE(WStress);
		const double S0 = Sec();
		BRStress::OnMeshChanged(*J.Stress, M);   // holes cut while the graph was being built
		J.StressMs += MsSince(S0);
	}
	if (J.bStressBuild && !J.Stress.IsValid() && M.TriangleCount() > 0)
	{
		BRDEST_SCOPE(WStress);
		const double S0 = Sec();
		BRStress::FBuildInput In;
		In.Mesh = &M;
		In.ToWorld = J.ToWorld;
		In.Params = J.StressParams;
		In.AnchorPointsLocal = J.StressAnchors;
		In.GravityLocal = J.GravityLocal;
		In.MassKg = J.MassKg;
		In.ShellWallCm = J.ShellWallCm;
		J.Stress = BRStress::Build(In);
		J.StressMs += MsSince(S0);
	}
	bool bTopology = false, bStressLoaded = false;
	auto AddPieces = [&J, &bTopology](TArray<FDynamicMesh3>& Pieces, const TArray<FVector>* Vels, const TArray<double>* Masses, int32 ItemIdx,
	                                  const TArray<FName>* MatIds = nullptr)
	{
		BRDEST_SCOPE(WHull);
		const double H0 = Sec();
		bTopology = true;
		for (int32 K = 0; K < Pieces.Num(); ++K)
		{
			const FVector V = Vels && Vels->IsValidIndex(K) ? (*Vels)[K] : FVector::ZeroVector;
			if (TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe> P = PreparePiece(MoveTemp(Pieces[K]), V, J, ItemIdx))
			{
				if (Masses && Masses->IsValidIndex(K) && (*Masses)[K] > 0.0 && FMath::IsFinite((*Masses)[K]) && !P->bChip)
				{
					P->MassKg = (*Masses)[K];
				}
				if (MatIds && MatIds->IsValidIndex(K))
				{
					P->MatId = (*MatIds)[K];
				}
				J.Pieces.Add(P);
			}
		}
		J.HullMs += MsSince(H0);
	};
	// stress failure -> geometry (member-local cut + everything the falling island carries; sag deforms the mesh)
	auto ApplyStressFailure = [&](const BRStress::FFailure& F, int32 ItemIdx, int32 Seed)
	{
		if (!J.Stress.IsValid() || F.SourceId != 0)
		{
			return;   // parts of multi-mesh assemblies are not built by PIPE (yet)
		}
		BRDEST_SCOPE(WStress);
		const double S0 = Sec();
#if BRSTRESS_V2
		BRStress::FApplyResult AR = BRStress::ApplyFailure(*J.Stress, F, 0, M, J.Params, J.InteriorId, Seed);
#else
		// stub-era: a plain material-aware plane cut at the failing bond, the +N side falls
		struct FAR { bool bMeshChanged = false, bSimulateWhole = false; TArray<FDynamicMesh3> Falling; TArray<double> FallingMassKg; } AR;
		{
			BRMeshOps::FResult Rs = BRMeshOps::SplitAtPlane(M, J.Params, FVector3d(F.PlanePointLocal), FVector3d(F.PlaneNormalLocal.GetSafeNormal()), J.InteriorId, Seed);
			AR.bMeshChanged = Rs.bChanged;
			AR.Falling = MoveTemp(Rs.Pieces);
			BRStress::OnMeshChanged(*J.Stress, M);
		}
#endif
		J.StressMs += MsSince(S0);
		++J.NumStressFailures;
		J.bChanged |= AR.bMeshChanged;
		J.bOpsChanged |= AR.bMeshChanged;
		J.bSimulateWhole |= AR.bSimulateWhole;
		if (!F.bSagOnly)
		{
			J.CutPlanesLocal.Add(F.PlanePointLocal);
			J.CutPlanesLocal.Add(F.PlaneNormalLocal);
		}
		if (AR.Falling.Num() > 0)
		{
			const int32 First = J.Pieces.Num();
			AddPieces(AR.Falling, nullptr, &AR.FallingMassKg, ItemIdx);
			if (F.bSagOnly)
			{
				// the yielding member's far part hangs from the hinge until the constraint lets go
				for (int32 K = First; K < J.Pieces.Num(); ++K)
				{
					J.Pieces[K]->bSag = true;
					J.Pieces[K]->HingeLocal = F.HingePointLocal;
					J.Pieces[K]->HingeAxisLocal = F.HingeAxisLocal;
					J.Pieces[K]->SagDeg = F.SagAngleDeg;
				}
			}
		}
	};
	// W12 DEST diagnostic: a stage that pushes vertices far outside the object (a steel drum became a wedge after its
	// 3rd hit) is named in the log ("BRDEST shape grew")
	const UE::Geometry::FAxisAlignedBox3d ShapeB0 = M.GetBounds();
	// (bullet damage itself is allowed 25 cm: exit splinters / petals stand out of the surface by design)
	auto ShapeCheck = [&J, &M, &ShapeB0](const TCHAR* Stage, int32 Item, double LimitCm = 2.0)
	{
		if (ShapeB0.IsEmpty() || M.TriangleCount() == 0)
		{
			return;
		}
		const UE::Geometry::FAxisAlignedBox3d B = M.GetBounds();
		const double G = FMath::Max(FMath::Max3(ShapeB0.Min.X - B.Min.X, ShapeB0.Min.Y - B.Min.Y, ShapeB0.Min.Z - B.Min.Z),
		                            FMath::Max3(B.Max.X - ShapeB0.Max.X, B.Max.Y - ShapeB0.Max.Y, B.Max.Z - ShapeB0.Max.Z));
		if (G > LimitCm && J.ShapeLog.Len() < 400)
		{
			J.ShapeLog += FString::Printf(TEXT(" %s#%d +%.1f cm (%d tris);"), Stage, Item, G, M.TriangleCount());
		}
	};
	for (int32 I = 0; I < J.Items.Num() && !J.bInvalidMesh; ++I)
	{
		const FBRWorkItem It = J.Items[I];   // copy: tears append to Items
		BRMeshOps::FResult R;
		// CORE (wave 3): no "mesh unchanged" cap -- over the triangle budget the mesh is simplified (MATS'
		// BRMeshOps::Decimate) to DecimateTarget x the cap, keeping the detail around this job's hits; the edit then runs
		if (J.TriCap > 0 && J.DecimateTarget > 0.0 && M.TriangleCount() > J.TriCap)
		{
			BRDEST_SCOPE(WOps);
			const double O0 = Sec();
			BRMeshOps::FDecimateParams Dp;
			Dp.TargetTris = FMath::Max(64, static_cast<int32>(J.TriCap * J.DecimateTarget));
			Dp.MaxTris = J.TriCap;
			Dp.LockRadiusCm = J.DecimateLockCm;
			Dp.MaxErrorCm = J.DecimateMaxErrorCm;   // W12 DEST
			for (const FBRWorkItem& Li : J.Items)
			{
				if (Li.Kind == EBRWork::Damage || Li.Kind == EBRWork::Tear)
				{
					Dp.LockPoints.Add(Li.LH.Point);
				}
			}
			const int32 Before = M.TriangleCount();
			if (BRMeshOps::DecimateWith(M, Dp, J.DecimateFlags, -1.0))   // W12 DEST: flags from data (shape-safe default)
			{
				ShapeCheck(TEXT("decimate"), I);
				++J.NumDecimated;
				J.TrisBeforeDecimate = FMath::Max(J.TrisBeforeDecimate, Before);
				J.bChanged = true;
				J.bOpsChanged = true;
				if (J.Stress.IsValid())
				{
					BRStress::OnMeshChanged(*J.Stress, M);
				}
				if (J.Plastic.IsValid())
				{
					J.Plastic.Reset();   // the lattice indexes the old vertices: rebuilt from the simplified mesh at the next hit
					J.bPlasticReset = true;
					J.bPlasticMoving = false;
				}
			}
			J.OpsMs += MsSince(O0);
		}
		// safety net only (Decimate unavailable / fully constrained): far past the budget the edit is skipped (wave-2 cap)
		const bool bCapped = J.TriCap > 0 && M.TriangleCount() > J.TriCap * 3 / 2;
		switch (It.Kind)
		{
		case EBRWork::Damage:
		{
			// order (PLASTIC / MATERIALS / STRESS): the lattice dents first (ApplyDamage then skips its procedural dish),
			// ApplyDamage makes the hole, the graph loses the cross-section and takes the transferred momentum
			bool bDented = false;
			if (J.bPlasticBuild && !J.Plastic.IsValid())
			{
				BRDEST_SCOPE(WPlastic);
				const double P0 = Sec();
				BRPlastic::FBuildInput In;
				In.Mesh = &M;
				In.Params = J.PlasticParams;
				In.HitLocal = FVector(It.LH.Point);
				In.HitNormalLocal = FVector(It.LH.Normal);
				In.RadiusCm = J.PlasticRadiusCm;
				J.Plastic = BRPlastic::Build(In);
				J.PlasticMs += MsSince(P0);
			}
			if (J.Plastic.IsValid() && !It.ImpulseLocalNs.IsNearlyZero() && !bCapped)
			{
				BRDEST_SCOPE(WPlastic);
				const double P0 = Sec();
				// PLASTIC: the hit itself (calibre, speed, exit speed, deposited energy) sizes the dish
				BRPlastic::ImpulseHit(*J.Plastic, It.LH, It.ImpulseLocalNs.Size(), FMath::Max(0.3, It.ContactRadiusCm), It.bBlast);
				J.bPlasticMoving = true;
				bDented = true;
				J.PlasticMs += MsSince(P0);
			}
			if (bCapped)
			{
				++J.NumCapped;   // triangle budget: FX / decals only
			}
			else
			{
				BRDEST_SCOPE(WOps);
				const double O0 = Sec();
				BRMeshOps::FLocalHit LH = It.LH;
				LH.bSkipDish = bDented;
				R = BRMeshOps::ApplyDamage(M, J.Params, LH, J.InteriorId);
				J.OpsMs += MsSince(O0);
				ShapeCheck(TEXT("damage"), I, 25.0);
			}
			if (bDented && !R.bDestroyed)
			{
				// the dent lands with its hole (the lattice is built from the mesh with the hole), Step continues it
				BRDEST_SCOPE(WPlastic);
				const double P0 = Sec();
				if (BRPlastic::ApplyToMesh(*J.Plastic, M))
				{
					J.bChanged = true;
					J.bOpsChanged = true;
					ShapeCheck(TEXT("dent"), I, 10.0);
				}
				J.bPlasticMoving = !BRPlastic::IsSettled(*J.Plastic);
				J.PlasticMs += MsSince(P0);
			}
			if (J.Stress.IsValid())
			{
				BRDEST_SCOPE(WStress);
				const double S0 = Sec();
				if (R.Pieces.Num() > 0 || R.bDestroyed)
				{
					BRStress::OnMeshChanged(*J.Stress, M);   // a snapped member / chunk left the mesh
				}
				const double Rad = FMath::Max(It.LH.Pen.EntryRadiusCm, It.LH.Pen.ExitRadiusCm);
				const double Depth = It.LH.Pen.bPerforates ? FMath::Max(static_cast<double>(It.LH.ThicknessCm), static_cast<double>(It.LH.Pen.DepthCm)) : It.LH.Pen.DepthCm;
				BRStress::OnDamage(*J.Stress, FVector(It.LH.Point), FVector(It.LH.Dir), Rad, Depth);
				if (!It.ImpulseLocalNs.IsNearlyZero())
				{
					BRStress::AddImpulse(*J.Stress, FVector(It.LH.Point), It.ImpulseLocalNs);
				}
				bStressLoaded = true;
				J.StressMs += MsSince(S0);
			}
			break;
		}
		case EBRWork::Split:
		{
			if (It.Failure.IsValid() && J.Stress.IsValid())
			{
				ApplyStressFailure(*It.Failure, I, It.LH.Seed);
				break;
			}
			BRDEST_SCOPE(WOps);
			const double O0 = Sec();
			R = BRMeshOps::SplitAtPlane(M, J.Params, It.LH.Point, It.LH.Dir.GetSafeNormal(), J.InteriorId, It.LH.Seed);
			J.OpsMs += MsSince(O0);
			if (R.bChanged)
			{
				J.CutPlanesLocal.Add(FVector(It.LH.Point));
				J.CutPlanesLocal.Add(FVector(It.LH.Dir));
			}
			if (J.Stress.IsValid() && (R.Pieces.Num() > 0 || R.bChanged))
			{
				BRStress::OnMeshChanged(*J.Stress, M);
			}
			break;
		}
		case EBRWork::Tear:
		{
			if (bCapped)
			{
				++J.NumCapped;
				break;
			}
			BRDEST_SCOPE(WOps);
			const double O0 = Sec();
			R = BRMeshOps::TearAt(M, J.Params, It.LH.Point, It.LH.Dir.GetSafeNormal(), It.LenCm, J.InteriorId, It.LH.Seed);
			J.OpsMs += MsSince(O0);
			ShapeCheck(TEXT("tear"), I, 10.0);
			++J.NumTears;
			break;
		}
		case EBRWork::PlasticStep:
		{
			if (!J.Plastic.IsValid())
			{
				break;
			}
			if (bCapped)
			{
				J.bPlasticMoving = false;   // over the triangle budget: the dent stays as it is (ApplyToMesh refines)
				break;
			}
			BRDEST_SCOPE(WPlastic);
			const double P0 = Sec();
			J.bPlasticMoving = BRPlastic::Step(*J.Plastic, It.PlasticDt) && !BRPlastic::IsSettled(*J.Plastic);
			if (BRPlastic::ApplyToMesh(*J.Plastic, M))
			{
				J.bChanged = true;
				J.bOpsChanged = true;
				ShapeCheck(TEXT("plasticstep"), I, 10.0);
			}
			TArray<BRPlastic::FTear> Tears;
			BRPlastic::TakeTears(*J.Plastic, Tears);
			for (const BRPlastic::FTear& T : Tears)
			{
				FBRWorkItem Ti;
				Ti.Kind = EBRWork::Tear;
				Ti.LH.Point = FVector3d(T.PosLocal);
				Ti.LH.Dir = FVector3d(T.DirLocal);
				Ti.LH.Seed = It.LH.Seed + J.Items.Num();
				Ti.LenCm = T.LenCm;
				J.Items.Add(Ti);
			}
			J.PlasticMs += MsSince(P0);
			break;
		}
		}
		J.bChanged |= R.bChanged;
		J.bOpsChanged |= R.bChanged;
		J.bDestroyed |= R.bDestroyed;
		if (R.Pieces.Num() > 0)
		{
			AddPieces(R.Pieces, &R.PieceVelocitiesCmS, nullptr, I, &R.PieceMaterialIds);
		}
		if (J.bDestroyed)
		{
			break;
		}
	}
	// the hits' loads: one solve right here (failures become geometry in this same job), then the game thread keeps
	// stepping while BRStress::NeedsStep
	if (J.Stress.IsValid() && bStressLoaded && !J.bDestroyed)
	{
		TArray<BRStress::FFailure> Fails;
		{
			BRDEST_SCOPE(WStress);
			const double S0 = Sec();
			BRStress::Step(*J.Stress, J.StressDt, J.StressIterations, Fails);
			J.StressMs += MsSince(S0);
		}
		for (const BRStress::FFailure& F : Fails)
		{
			ApplyStressFailure(F, J.Items.Num() - 1, J.Items.Num() > 0 ? J.Items.Last().LH.Seed + 17 : 17);
		}
		ShapeCheck(TEXT("stress"), J.Items.Num(), 25.0);
	}
	// W12 DEST (FLOAT long1 / long2): a loose prop that lost a whole band of itself without a separated piece (a steel drum's
	// lower third torn / pulverised away) kept its whole-drum hull and slept 33 cm up on it: a hull face more than
	// HullShrinkCm outside the edited mesh's bounds rebuilds the hull (destruction.json collision.hullShrinkCm, 0 = old)
	if (J.bHullIfPieces && !bTopology && J.HullShrinkCm > 0.0 && J.HullBox.IsValid && !J.bDestroyed && M.VertexCount() >= 4)
	{
		const FAxisAlignedBox3d Bm = M.GetBounds();
		const double Gap = FMath::Max(FMath::Max3(Bm.Min.X - J.HullBox.Min.X, Bm.Min.Y - J.HullBox.Min.Y, Bm.Min.Z - J.HullBox.Min.Z),
		                              FMath::Max3(J.HullBox.Max.X - Bm.Max.X, J.HullBox.Max.Y - Bm.Max.Y, J.HullBox.Max.Z - Bm.Max.Z));
		if (Gap > J.HullShrinkCm)
		{
			bTopology = true;
			J.bHullShrunk = true;
		}
	}
	(void)bTopology;
	if (J.bTrackVolume && !J.bDestroyed && (J.bOpsChanged || J.bAdopt))
	{
		J.VolOut = J.bOpsChanged ? ClosedVolume(M) : J.VolIn;
		const FAxisAlignedBox3d Bo = M.GetBounds();
		if (Bo.Volume() >= 0.0 && M.VertexCount() > 0)
		{
			J.BoundsOut = FBox(FVector(Bo.Min), FVector(Bo.Max));
		}
	}
	for (const TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe>& Pc : J.Pieces)
	{
		J.PiecesVolCm3 += Pc.IsValid() ? Pc->VolCm3 : 0.0;
	}
	if (J.bChanged && !J.bDestroyed)
	{
		{
			BRDEST_SCOPE(WRender);
			const double R0 = Sec();
			J.Render = M;   // the component's copy (the master stays with the record for the next job)
			J.bRender = true;
			J.RenderMs = MsSince(R0);
		}
		BRDEST_SCOPE(WQuery);
		const double Q0 = Sec();
		J.Query = FBRQuerySnap::Make(M, J.TreeMinTris);
		J.QueryMs = MsSince(Q0);
	}
	else if (J.bAdopt && !J.bDestroyed && M.TriangleCount() > 0)
	{
		BRDEST_SCOPE(WQuery);
		const double Q0 = Sec();
		J.Query = FBRQuerySnap::Make(M, J.TreeMinTris);   // the promoted piece's first snapshot (the mesh itself is unchanged)
		J.QueryMs = MsSince(Q0);
	}
	if (!J.bDestroyed && (J.bWantHull || J.bSimulateWhole || (J.bHullIfPieces && bTopology)) && M.VertexCount() >= 4)
	{
		BRDEST_SCOPE(WHull);
		const double H0 = Sec();
		TArray<FVector3d> Pts;
		Pts.Reserve(M.VertexCount());
		for (const int32 V : M.VertexIndicesItr())
		{
			Pts.Add(M.GetVertex(V));
		}
		J.Hull = MakeShared<FKAggregateGeom, ESPMode::ThreadSafe>();
		J.HullCm3 = MakeHull(Pts, J.HullMaxPts, *J.Hull, M.GetBounds());
		J.HullMs += MsSince(H0);
	}
	if (J.bStressCopy && !J.bDestroyed && M.TriangleCount() > 0)
	{
		J.StressMesh = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
		J.StressMesh->Copy(M, false, false, false, false);   // positions + triangles are all the graph needs
	}
	J.TrisOut = M.TriangleCount();
	J.WorkerMs = MsSince(T0);
}

// ─── records ─────────────────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::FindRecord(const UPrimitiveComponent* C, int32 Item, const FVector* Point) const
{
	if (!C)
	{
		return INDEX_NONE;
	}
	if (const int32* R = CompIndex.Find(FObjectKey(C)))
	{
		return *R;
	}
	const int32 Inst = Cast<UInstancedStaticMeshComponent>(C) ? Item : INDEX_NONE;
	const int32* Si = DamagedIndex.Find(TPair<FObjectKey, int32>(FObjectKey(C), Inst));
	if (!Si || !Damaged.IsValidIndex(*Si))
	{
		return INDEX_NONE;
	}
	const FDamaged& H = Damaged[*Si];
	if (H.MemberRecs.Num() > 1 && Point && H.SrcHold.IsValid())
	{
		// merged mesh still shown as the original: the member nearest the point
		const FTransform SrcXf = H.SourceWorld;
		const FVector Pl = SrcXf.InverseTransformPosition(*Point);
		int32 Best = *Si;
		double BestD = TNumericLimits<double>::Max();
		for (const int32 M : H.MemberRecs)
		{
			if (!Damaged.IsValidIndex(M))
			{
				continue;
			}
			const FDamaged& Md = Damaged[M];
			if (!H.SrcHold->MemberBoxes.IsValidIndex(Md.MemberIdx))
			{
				continue;
			}
			const double Dd = H.SrcHold->MemberBoxes[Md.MemberIdx].ComputeSquaredDistanceToPoint(Pl);
			if (Dd < BestD)
			{
				BestD = Dd;
				Best = M;
			}
		}
		return Best;
	}
	return *Si;
}

FTransform UBRDestructionSubsystem::RecordFrame(const FDamaged& D) const
{
	if (D.bConverted || D.bExternal)
	{
		if (const UDynamicMeshComponent* C = D.Comp.Get())
		{
			return C->GetComponentTransform();
		}
	}
	FTransform Xf = D.SourceWorld;
	if (const UPrimitiveComponent* S = D.Source.Get())
	{
		if (const UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(S))
		{
			if (D.Instance != INDEX_NONE && Ism->IsValidInstance(D.Instance))
			{
				Ism->GetInstanceTransform(D.Instance, Xf, true);
			}
		}
		else
		{
			Xf = S->GetComponentTransform();
		}
	}
	return FTransform(Xf.GetRotation(), Xf.GetLocation());
}

bool UBRDestructionSubsystem::RecordQuery(const FDamaged& D, const FBRQuerySnap*& OutQ, FTransform& OutXf) const
{
	if (D.Query.IsValid())
	{
		OutQ = D.Query.Get();
		OutXf = RecordFrame(D);
		return true;
	}
	if (D.SrcHold.IsValid() && D.SrcHold->Query.IsValid())
	{
		OutQ = D.SrcHold->Query.Get();
		const FTransform F = RecordFrame(D);
		OutXf = FTransform(F.GetRotation(), F.GetLocation(), D.Scale);
		return true;
	}
	return false;
}

int32 UBRDestructionSubsystem::CreateRecord(UPrimitiveComponent* Source, int32 Instance, const FBRMaterialDef& Def, FSource& Src, int32 Member)
{
	BRDEST_SCOPE(Source);
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(Source);
	if (!Smc || !Src.bReady || !Src.Mesh.IsValid() || !Smc->GetStaticMesh())
	{
		return INDEX_NONE;
	}
	const TSharedPtr<FSource, ESPMode::ThreadSafe>* Held = Sources.Find(Smc->GetStaticMesh());
	if (!Held || Held->Get() != &Src)
	{
		return INDEX_NONE;
	}
	UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(Source);
	FDamaged D;
	D.Source = Source;
	D.Instance = Ism ? Instance : INDEX_NONE;
	D.Mesh = Smc->GetStaticMesh();
	D.Mat = Def.Archetype;
	D.MatId = Def.Id;
	D.SrcHold = *Held;
	D.MemberIdx = Member;
	if (Ism)
	{
		if (!Ism->IsValidInstance(Instance))
		{
			return INDEX_NONE;
		}
		Ism->GetInstanceTransform(Instance, D.InstanceRel, false);
		Ism->GetInstanceTransform(Instance, D.SourceWorld, true);
	}
	else
	{
		D.SourceWorld = Smc->GetComponentTransform();
	}
	D.bSourceVisible = Smc->IsVisible();
	D.SourceCollision = static_cast<uint8>(Smc->GetCollisionEnabled());
	AActor* Owner = Source->GetOwner();
	D.Name = Smc->GetStaticMesh()->GetName();
#if WITH_EDITOR
	if (Owner)
	{
		D.Name = Owner->GetActorLabel() + TEXT("/") + D.Name;
	}
#endif
	if (Member != INDEX_NONE)
	{
		D.Name += FString::Printf(TEXT("#m%d"), Member);
	}
	D.Scale = D.SourceWorld.GetScale3D();
	const FBox Unscaled = Member != INDEX_NONE && Src.MemberBoxes.IsValidIndex(Member) ? Src.MemberBoxes[Member] : Src.Bounds;
	const FVector A = Unscaled.Min * D.Scale, B = Unscaled.Max * D.Scale;
	D.LocalBox = FBox(A.ComponentMin(B), A.ComponentMax(B));
	D.SizeCm = static_cast<float>(D.LocalBox.GetExtent().Size());
	const FString Lower = (D.Name + TEXT(" ") + (Owner ? Owner->GetName() : FString())).ToLower();
	D.bShell = IsShellObject(Def, Lower, Owner, &D.WallCm);
	const double VS = FMath::Abs(D.Scale.X * D.Scale.Y * D.Scale.Z);
	if (Member == INDEX_NONE)
	{
		D.MassKg = MassFromVolume(Src.VolumeCm3 * VS, Src.AreaCm2 * FMath::Pow(VS, 2.0 / 3.0), D.LocalBox, Src.bClosed, Def, D.bShell, D.WallCm);
	}
	else
	{
		const FVector E = D.LocalBox.GetExtent() * 2.0;
		D.MassKg = MassFromVolume(0.0, 2.0 * (E.X * E.Y + E.Y * E.Z + E.X * E.Z), D.LocalBox, false, Def, D.bShell, D.WallCm);
	}
	const bool bSpawned = Owner && Owner->ActorHasTag(TEXT("BRSpawned"));
	D.bWasSimulating = !Ism && Smc->IsSimulatingPhysics();
	if (D.bWasSimulating)
	{
		D.MassKg = FMath::Max(0.01f, Smc->GetMass());   // the spawner's mass (spec massKg / hollow model)
	}
	D.bLoose = Member == INDEX_NONE && (bSpawned ? D.bWasSimulating
	                                             : (!IsAnchoredName(Lower) && D.SizeCm < Cfg.LooseMaxRadiusCm && D.MassKg < Cfg.LooseMaxMassKg &&
	                                                !Cfg.LocalOnly[static_cast<int32>(Def.Archetype)]));
	TArray<UMaterialInterface*> Mats;
	const int32 NumMats = FMath::Max(1, Smc->GetNumMaterials());
	for (int32 I = 0; I < NumMats; ++I)
	{
		Mats.Add(Smc->GetMaterial(I));
	}
	D.InteriorId = Mats.Num();
	Mats.Add(nullptr);   // the cut-face material is made with the replacement (SURFACE: per component), not on the hit
	for (UMaterialInterface* Mi : Mats)
	{
		D.Materials.Add(Mi);
	}
	D.BaseTris = Member != INDEX_NONE && Src.Members.IsValid() && Src.Members->IsValidIndex(Member) ? (*Src.Members)[Member].Num() : Src.NumTris;
	// no graph for shells (thin sheet / hollow objects modelled closed): a single pistol hole must not cut a panel apart
	D.bStressWanted = Cfg.bStress && Cfg.StressArch[static_cast<int32>(Def.Archetype)] && !D.bLoose && !D.bWasSimulating && !D.bShell &&
	                  D.SizeCm >= Cfg.StressMinSizeCm && !IsTargetPlate(Source);   // COVERAGE hook P3: a chain-hung plate has no ground support
	D.bPlasticWanted = Cfg.bPlastic && Cfg.PlasticArch[static_cast<int32>(Def.Archetype)] && !IsTargetPlate(Source) &&
	                   BRPlastic::WantsLattice(CachedParams(GPlasticParams, GPlasticParamsV, Def.Archetype, Def.Id,
	                                                        [](EBRDestMat A, FName M) { return BRPlastic::ResolveParams(A, M); }),
	                                           D.bShell ? D.WallCm : GaugeCm(Def));
	const int32 Idx = Damaged.Add(MoveTemp(D));
	Damaged[Idx].MemberOf = Member != INDEX_NONE ? Idx : INDEX_NONE;   // the caller links the members to their head
	if (Member == INDEX_NONE)
	{
		DamagedIndex.Add(TPair<FObjectKey, int32>(FObjectKey(Source), Damaged[Idx].Instance), Idx);
	}
	return Idx;
}

// ─── CORE (wave 3): record lifetime ──────────────────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::AddSorted(TArray<int32>& List, int32 Idx)
{
	const int32 At = Algo::LowerBound(List, Idx);
	if (!List.IsValidIndex(At) || List[At] != Idx)
	{
		List.Insert(Idx, At);
	}
}

void UBRDestructionSubsystem::FreeRec(int32 Idx)
{
	if (!Damaged.IsValidIndex(Idx))
	{
		return;
	}
	{
		FDamaged& D = Damaged[Idx];
		if (D.MemberOf != INDEX_NONE)
		{
			if (D.MemberOf == Idx)
			{
				// head of a merged mesh: the members go first, the head (which restores the original) last
				const TArray<int32> Members = D.MemberRecs;
				for (const int32 M : Members)
				{
					if (M != Idx && Damaged.IsValidIndex(M) && Damaged[M].MemberOf == Idx)
					{
						Damaged[M].MemberOf = INDEX_NONE;   // freed as a plain record (no group bookkeeping)
						FreeRec(M);
					}
				}
			}
			else if (Damaged.IsValidIndex(D.MemberOf))
			{
				Damaged[D.MemberOf].MemberRecs.Remove(Idx);
			}
		}
	}
	FDamaged& D = Damaged[Idx];
	if (const UDynamicMeshComponent* Fc = D.Comp.Get(); Fc && Fc->IsRegistered() && Fc->Bounds.SphereRadius >= 1.5f)
	{
		QueueWake(Fc->Bounds.GetBox(), 4.f);   // FLOAT
	}
	// a level object (not a piece, not a spawner's own mesh): key H must still show the original
	const bool bHead = D.MemberOf == INDEX_NONE || D.MemberOf == Idx;
	if (!D.bExternal && !D.bFragment && bHead && (D.Source.IsValid() || D.Comp.IsValid()))
	{
		FRestore& R = Restores.AddDefaulted_GetRef();
		R.Source = D.Source;
		R.Comp = D.Comp;
		R.Instance = D.Instance;
		R.InstanceRel = D.InstanceRel;
		R.bSourceVisible = D.bSourceVisible;
		R.SourceCollision = D.SourceCollision;
		R.bWasSimulating = D.bWasSimulating;
		R.bConverted = D.bConverted;
	}
	for (auto It = DamagedIndex.CreateIterator(); It; ++It)
	{
		if (It.Value() == Idx)
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = CompIndex.CreateIterator(); It; ++It)
	{
		if (It.Value() == Idx)
		{
			It.RemoveCurrent();
		}
	}
	for (const FBRWorkItem& It : D.Queue)
	{
		if (It.HitId != 0)
		{
			HitLogs.Remove(It.HitId);
		}
	}
	if (D.Job.IsValid())
	{
		for (const FBRWorkItem& It : D.Job->Items)
		{
			if (It.HitId != 0)
			{
				HitLogs.Remove(It.HitId);
			}
		}
	}
	JobOrder.Remove(Idx);
	Uncooked.Remove(Idx);
	Waiting.Remove(Idx);
	CollActive.Remove(Idx);
	StressActive.Remove(Idx);
	PlasticActive.Remove(Idx);
	FragRecs.Remove(Idx);
	// a running job / stress task keeps its own shared data alive and is dropped when it lands (serial mismatch)
	Damaged.Free(Idx);
}

void UBRDestructionSubsystem::Enqueue(int32 DIdx, FBRWorkItem&& Item, const FBRCarve* Carve)
{
	FDamaged& D = Damaged[DIdx];
	if (Carve && Carve->RadiusCm > 0.05f)
	{
		FBRCarve C = *Carve;
		C.Seq = ++CarveSeq;
		Item.Seq = C.Seq;
		D.Carves.Add(C);
	}
	D.Queue.Add(MoveTemp(Item));
	AddSorted(Waiting, DIdx);
}

void UBRDestructionSubsystem::LaunchJob(int32 DIdx)
{
	if (!Damaged.IsValidIndex(DIdx))
	{
		return;
	}
	FDamaged& D = Damaged[DIdx];
	if (D.Job.IsValid() || D.bStressBusy)
	{
		return;   // running (the queue waits for it) / the stress solver holds the graph
	}
	const bool bConvert = !D.bConverted && !D.bExternal;
	if (D.bDestroyed)
	{
		D.Queue.Reset();
		D.Carves.Reset();
		return;
	}
	const bool bHullOnly = D.bWantSimulate && !D.Hull.IsValid() && !D.bSimulating;
	if (D.Queue.Num() == 0 && !bConvert && !bHullOnly)
	{
		return;
	}
	// CORE (wave 3): the first job of a promoted piece copies the piece's own mesh on the worker (no master yet)
	const bool bAdopt = !bConvert && D.bFragment && !D.Master.IsValid();
	if (!bConvert && !bAdopt && !D.Master.IsValid())
	{
		return;
	}
	UDynamicMeshComponent* AdoptC = bAdopt ? D.Comp.Get() : nullptr;
	if (bAdopt && (!AdoptC || !AdoptC->GetMesh() || AdoptC->IsBeingDestroyed()))
	{
		return;
	}
	BRDEST_SCOPE(Enqueue);
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const FBRMaterialDef& Def = BRData::ResolveMaterial(D.MatId, D.Mat);
	TSharedPtr<FBRJob, ESPMode::ThreadSafe> J = MakeShared<FBRJob, ESPMode::ThreadSafe>();
	J->Rec = Damaged.Handle(DIdx);
	J->Gen = Gen;
	J->InVersion = D.Version;
	J->LaunchFrame = GFrameCounter;
	J->LaunchSec = Sec();
	if (bConvert)
	{
		if (!D.SrcHold.IsValid() || !D.SrcHold->Mesh.IsValid())
		{
			return;
		}
		J->bConvert = true;
		J->Source = D.SrcHold->Mesh;
		J->Scale = D.Scale;
		if (D.MemberIdx != INDEX_NONE)
		{
			J->Members = D.SrcHold->Members;
			J->MemberIdx = D.MemberIdx;
		}
	}
	else if (bAdopt)
	{
		J->bAdopt = true;
		// not ours to delete: the component keeps its mesh, AdoptComps keeps the component, nothing writes it meanwhile
		J->AdoptSrc = TSharedPtr<const FDynamicMesh3, ESPMode::ThreadSafe>(AdoptC->GetMesh(), [](const FDynamicMesh3*) {});
		AdoptComps.Add(AdoptC);
		AdoptJobs.Add(J);
	}
	else
	{
		J->Mesh = MoveTemp(D.Master);
	}
	J->Params = BRMeshOps::ResolveParams(D.Mat, D.MatId);
	J->InteriorId = D.InteriorId;
	const int32 N = FMath::Min(D.Queue.Num(), Cfg.CoalesceMax);
	J->Items.Append(D.Queue.GetData(), N);
	D.Queue.RemoveAt(0, N);
	const int32 Base = D.BaseTris > 0 ? D.BaseTris : (J->Mesh.IsValid() ? J->Mesh->TriangleCount() : 0);
	J->TriCap = FMath::Min(FMath::Max(Cfg.DamageMaxTris, static_cast<int32>(Base * Cfg.DamageMaxTrisFactor)), FMath::Max(Cfg.DamageMaxTrisAbs, Base + 2000));
	if (Cfg.bDecimate && Cfg.bFragments)
	{
		// follow-up (BOOM pulp pieces 1644 -> 17660 tris, drum 3k -> 17k): with decimation available the caps follow the
		// object -- a piece by its origin triangles / size (it only ever gets smaller), a small object by its own count
		if (D.bFragment)
		{
			const int32 Origin = D.OriginTris > 0 ? D.OriginTris : Base;
			const double BySize = Cfg.PieceCapPerCm2 * D.SizeCm * D.SizeCm;
			J->TriCap = FMath::Clamp(static_cast<int32>(FMath::Max(Cfg.PieceCapFactor * Origin, BySize)), Cfg.PieceCapMin, Cfg.PieceCapMax);
		}
		else
		{
			J->TriCap = FMath::Min(J->TriCap, FMath::Max(Cfg.ObjectCapMin, static_cast<int32>(Cfg.ObjectCapFactor * Base)));
		}
	}
	if (!Cfg.bDecimate)
	{
		J->TriCap = FMath::Max(1, J->TriCap * 2 / 3);   // decimation off: the safety-net cap (TriCap x 1.5) equals the wave-2 cap
	}
	J->DecimateTarget = Cfg.bDecimate ? Cfg.DecimateTarget : 0.0;
	if (D.Mat == EBRDestMat::Soil)
	{
		// round 4 (QA F1 Medium ter_berm: probes found no berm surface after the first decimation of the dug berm, impacts
		// 50 cm lower): soil records are never decimated -- digs add few triangles, and a simplified dug skin opened a
		// hole the bullets fell into. Over the cap a soil job stops refining (wave-2 behaviour) instead
		J->DecimateTarget = 0.0;
		J->TriCap = FMath::Max(J->TriCap, FMath::Max(Cfg.DamageMaxTrisAbs, D.BaseTris * 6));
	}
	J->DecimateLockCm = Cfg.DecimateLockCm;
	J->DecimateFlags = Cfg.DecimateFlags;   // W12 DEST
	J->DecimateMaxErrorCm = Cfg.DecimateMaxErrorCm;
	J->TreeMinTris = Cfg.QueryTreeMinTris;
	J->bWantHull = ((D.bLoose || D.bWasSimulating) && !D.bSimulating) || bHullOnly;
	J->bHullIfPieces = D.bSimulating;
	if (D.bSimulating && D.Hull.IsValid())
	{
		J->HullBox = D.Hull->CalcAABB(FTransform::Identity);   // W12 DEST
		J->HullShrinkCm = Cfg.HullShrinkCm;
	}
	J->HullMaxPts = Cfg.HullMaxPoints;
	J->PieceHullMaxPts = BRDestPipe::PiecePhysBit(2) ? Cfg.PieceHullPoints : Cfg.HullMaxPoints;
	J->SmallHullPts = Cfg.SmallHullPoints;
	J->SmallPieceCm = BRDestPipe::PiecePhysBit(2) ? Cfg.SmallDebrisCm : 0.f;
	J->DensityKgM3 = Def.DensityKgM3;
	J->SheetCm = GaugeCm(Def);
	// CORE (wave 3): pieces smaller than the material's crumb size are dust (VFX), the rest are bodies that break again
	J->MinPieceRadiusCm = Cfg.bFragments ? FragParams(Def).DustCm : Cfg.DebrisMinRadiusCm;
	J->MassKg = D.MassKg;
	J->bTrackVolume = Cfg.bFragments && (D.bFragment || D.bLoose || D.bSimulating || D.bWasSimulating);
	J->bShellPieces = D.bShell;
	J->bEffectiveRadius = Cfg.bFragments;
	J->SliverMinCm = Cfg.bFragments ? Cfg.SliverMinCm : 0.05;
	bool bHasDamage = false;
	for (const FBRWorkItem& It : J->Items)
	{
		bHasDamage |= It.Kind == EBRWork::Damage;
	}
	// BRStress: the graph is built with the conversion (anchors traced now: where the object rests on the static world)
	if (D.bStressWanted && !D.bSimulating)
	{
		J->Stress = D.Stress;
		J->StressIterations = Cfg.StressIterations;
		J->StressDt = 1.0 / Cfg.StressHz;
		J->ShellWallCm = D.bShell ? D.WallCm : 0.0;
		J->bStressResync = D.bStressStale && D.Stress.IsValid();
		D.bStressStale = false;
		if (!D.Stress.IsValid() && !D.bStressBuilding)
		{
			const FTransform Frame = RecordFrame(D);
			J->bStressCopy = true;   // the graph is built by its own worker task from this job's result (no extra latency)
			J->StressParams = CachedParams(GStressParams, GStressParamsV, D.Mat, D.MatId, [](EBRDestMat A, FName M) { return BRStress::ResolveParams(A, M); });
			J->ToWorld = Frame;
			J->GravityLocal = Frame.InverseTransformVectorNoScale(FVector(0, 0, -980.0));
			UWorld* W = GetWorld();
			const FBox Lb = D.LocalBox;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(BRStressAnchor), false);
			if (UPrimitiveComponent* S = D.Source.Get())
			{
				Q.AddIgnoredComponent(S);
			}
			if (UDynamicMeshComponent* C = D.Comp.Get())
			{
				Q.AddIgnoredComponent(C);
			}
			FCollisionObjectQueryParams Obj(ECC_WorldStatic);
			const FVector Down = -FVector::UpVector;
			for (int32 Ix = 0; Ix < 3 && W && Lb.IsValid; ++Ix)
			{
				for (int32 Iy = 0; Iy < 3; ++Iy)
				{
					// the lowest face of the local box in WORLD terms: pick the local corner plane facing down
					const FVector Pl(FMath::Lerp(Lb.Min.X, Lb.Max.X, (Ix + 0.5) / 3.0), FMath::Lerp(Lb.Min.Y, Lb.Max.Y, (Iy + 0.5) / 3.0), Lb.Min.Z);
					const FVector Pw = Frame.TransformPosition(Pl);
					FHitResult H;
					if (W->LineTraceSingleByObjectType(H, Pw + FVector::UpVector * 5.0, Pw + Down * Cfg.StressAnchorTraceCm, Obj, Q))
					{
						J->StressAnchors.Add(Frame.InverseTransformPosition(FVector(H.ImpactPoint)));
					}
				}
			}
			if (J->StressAnchors.Num() == 0 && IsAnchoredName(D.Name.ToLower()))
			{
				J->StressAnchors.Add(FVector(Lb.GetCenter().X, Lb.GetCenter().Y, Lb.Min.Z));   // founded below ground / on hidden geometry
			}
		}
	}
	// BRPlastic: lattice at the first hit of a plastic-capable sheet
	if (D.bPlasticWanted && (D.Plastic.IsValid() || bHasDamage))
	{
		J->Plastic = D.Plastic;
		if (!D.Plastic.IsValid())
		{
			J->bPlasticBuild = true;
			J->PlasticParams = CachedParams(GPlasticParams, GPlasticParamsV, D.Mat, D.MatId, [](EBRDestMat A, FName M) { return BRPlastic::ResolveParams(A, M); });
			J->PlasticRadiusCm = Cfg.PlasticRadiusCm;
		}
	}
	D.Job = J;
	JobOrder.Add(DIdx);
	++JobsLaunched;
	if (PipeAsync())
	{
		AsyncPool(*BRDestPipe::JobPool(), [J]()
		{
			BRDestPipe::RunJob(*J);
			J->DoneSec = Sec();
			J->bDone = true;
		});
	}
	else
	{
		// wave-1 behaviour for A/B: the job runs right here and is applied in the same frame
		J->bInline = true;
		BRDestPipe::RunJob(*J);
		J->DoneSec = Sec();
		J->bDone = true;
		JobOrder.Remove(DIdx);
		TSharedPtr<FBRJob, ESPMode::ThreadSafe> Jp = MoveTemp(D.Job);
		double S = 0, P = 0;
		const double A0 = Sec();
		ApplyJob(DIdx, *Jp, S, P);
		int32 NH = 0;
		for (const FBRWorkItem& It : Jp->Items)
		{
			NH += It.HitId != 0 ? 1 : 0;
		}
		EmitHitLogs(*Jp, MsSince(A0) / FMath::Max(1, NH));
		++JobsApplied;
	}
}

// ─── apply (game thread, time-sliced) ─────────────────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::PollJobs()
{
	BRDEST_SCOPE(Apply);
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const double T0 = Sec();
	int32 N = 0;
	for (int32 K = 0; K < JobOrder.Num();)
	{
		const int32 DIdx = JobOrder[K];
		if (!Damaged.IsValidIndex(DIdx) || !Damaged[DIdx].Job.IsValid())
		{
			JobOrder.RemoveAt(K);
			continue;
		}
		if (!Damaged[DIdx].Job->bDone)
		{
			++K;
			continue;
		}
		if (N > 0 && (MsSince(T0) > Cfg.ApplyBudgetMs || N >= Cfg.MaxAppliesPerFrame))
		{
			break;   // the rest next frame (at least one per frame)
		}
		JobOrder.RemoveAt(K);
		TSharedPtr<FBRJob, ESPMode::ThreadSafe> Jp = MoveTemp(Damaged[DIdx].Job);
		const double A0 = Sec();
		double SetMs = 0.0, ProxyMs = 0.0;
		ApplyJob(DIdx, *Jp, SetMs, ProxyMs);
		const double ApplyMs = MsSince(A0);
		int32 NH = 0;
		for (const FBRWorkItem& It : Jp->Items)
		{
			NH += It.HitId != 0 ? 1 : 0;
		}
		EmitHitLogs(*Jp, ApplyMs / FMath::Max(1, NH));
		++N;
		++AcctApplies;
		++JobsApplied;
		AcctApplyMs += ApplyMs;
		// the previous render mesh (now in the job) is freed on a worker
		AsyncPool(*BRDestPipe::JobPool(), [Jf = MoveTemp(Jp)]() mutable { Jf.Reset(); });
		LaunchJob(DIdx);   // hits that arrived meanwhile (coalesced)
	}
}

void UBRDestructionSubsystem::ApplyJob(int32 DIdx, FBRJob& J, double& OutSetMeshMs, double& OutProxyMs)
{
	OutSetMeshMs = OutProxyMs = 0.0;
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	FDamaged& D = Damaged[DIdx];
	if (J.Gen != Gen || J.InVersion != D.Version)
	{
		++JobsStale;
		UE_LOG(LogBRPipe, Warning, TEXT("BRPIPE stale job on %s (gen %u/%u version %d/%d): dropped"), *D.Name, J.Gen, Gen, J.InVersion, D.Version);
		if (J.Mesh.IsValid() && !D.Master.IsValid() && J.Gen == Gen)
		{
			D.Master = J.Mesh;
		}
		return;
	}
	D.Master = J.Mesh;
	if (J.Query.IsValid())
	{
		D.Query = J.Query;
	}
	++D.Version;
	if (J.Stress.IsValid())
	{
		D.Stress = J.Stress;
		AddSorted(StressActive, DIdx);
	}
	if (J.StressMesh.IsValid() && D.bStressWanted && !D.Stress.IsValid() && !D.bStressBuilding && !D.bSimulating)
	{
		TSharedPtr<FBRStressTask, ESPMode::ThreadSafe> T = MakeShared<FBRStressTask, ESPMode::ThreadSafe>();
		T->Rec = Damaged.Handle(DIdx);
		T->Gen = Gen;
		T->bBuild = true;
		T->Mesh = J.StressMesh;
		T->Version = D.Version;
		T->In.ToWorld = J.ToWorld;
		T->In.Params = J.StressParams;
		T->In.AnchorPointsLocal = J.StressAnchors;
		T->In.GravityLocal = J.GravityLocal;
		T->In.MassKg = J.MassKg;
		T->In.ShellWallCm = J.ShellWallCm;
		D.bStressBuilding = true;
		StressTasks.Add(T);
		AsyncPool(*BRDestPipe::JobPool(), [T]()
		{
			BRDEST_SCOPE(WStress);
			const double T0 = Sec();
			T->In.Mesh = T->Mesh.Get();
			T->G = BRStress::Build(T->In);
			T->Ms = MsSince(T0);
			T->bDone = true;
		});
	}
	if (J.Plastic.IsValid())
	{
		const bool bWasMoving = D.bPlasticMoving;
		D.Plastic = J.Plastic;
		D.bPlasticMoving = J.bPlasticMoving;
		if (D.bPlasticMoving)
		{
			AddSorted(PlasticActive, DIdx);
		}
		if (bWasMoving && !D.bPlasticMoving && !D.bSimulating)
		{
			// the patch is at rest (BRPlastic::IsSettled): refresh the collision now so ballistics and visuals agree
			D.bCollDirty = true;
			D.bCollUrgent = true;
		}
	}
	if (J.Hull.IsValid())
	{
		D.Hull = J.Hull;
		D.HullCm3 = J.HullCm3;
	}
	if (J.bInvalidMesh)
	{
		UE_LOG(LogBRPipe, Warning, TEXT("BRPIPE %s: adopted mesh failed the validity check (%d tris) -- not cut (FX / momentum only)"), *D.Name,
		       J.Mesh.IsValid() ? J.Mesh->TriangleCount() : 0);
	}
	if (J.bPlasticReset)
	{
		D.Plastic.Reset();   // decimated: rebuilt from the simplified mesh at the next hit
		D.bPlasticMoving = false;
	}
	// CORE follow-up: a replacement on its source's simple shapes that lost a real part of itself (a chunk cut off /
	// severed) goes back to its mesh for physics too, or pieces would rest on the missing part
	// W12 DEST: the same for an ADOPTED spawned static (melon table, stands, posts: the spawner's simple boxes are its
	// physics shape): FLOAT found the released table top asleep 85 cm up on the table's original box collision. From its
	// first lost part on (stress failure or any piece) its physics follows the edited mesh (complex as simple, recooked
	// after edits like its query collision). destruction.json collision.adoptedMeshPhysics false = the old behaviour.
	bool bExtLoss = false;
	if (D.bExternal && !D.bSimulating && D.Mat != EBRDestMat::Soil && BRDestCfg::Get().bAdoptedMeshPhysics && (J.NumStressFailures > 0 || J.Pieces.Num() > 0))
	{
		if (const UDynamicMeshComponent* Mx = D.Comp.Get())
		{
			bExtLoss = Mx->CollisionType != CTF_UseComplexAsSimple && Mx->bEnableComplexCollision;
		}
	}
	if (bExtLoss || (D.bSimplePhysics && !D.bSimulating && D.Mat != EBRDestMat::Soil && J.bClosedIn && ((J.VolIn > 1e-3 && J.VolOut > 1e-3 && J.VolOut < 0.92 * J.VolIn) || (D.VolCm3 > 1e-3 && J.PiecesVolCm3 > 0.08 * D.VolCm3))))
	{
		UE_CLOG(bExtLoss, LogBRPipe, Log, TEXT("BRPIPE %s: adopted static lost a part -> its physics follows its mesh"), *D.Name);
		if (UDynamicMeshComponent* Mc = D.Comp.Get())
		{
			Mc->ClearSimpleCollisionShapes(false);
			Mc->bEnableComplexCollision = true;
			Mc->CollisionType = CTF_UseComplexAsSimple;
		}
		D.bSimplePhysics = false;
		D.bCollDirty = true;
	}
	// CORE (wave 3): what is left after splits / holes -> mass (worker volume ratio, else the pieces' share), size, bounds
	if (J.bTrackVolume && J.BoundsOut.IsValid)
	{
		double Ratio = 1.0;
		if (!D.bShell && J.VolIn > 1e-3 && J.VolOut > 1e-3)
		{
			Ratio = J.VolOut / J.VolIn;   // a shell's ENCLOSED volume is not its material: a dented drum keeps its mass
		}
		else if (D.VolCm3 > 1e-3 && J.PiecesVolCm3 > 0.0)
		{
			Ratio = 1.0 - J.PiecesVolCm3 / D.VolCm3;
		}
		Ratio = FMath::Clamp(Ratio, 0.02, 1.0);
		if (Ratio < 0.995)
		{
			D.MassKg = FMath::Max(0.002f, static_cast<float>(D.MassKg * Ratio));
			D.VolCm3 = (!D.bShell && J.VolOut > 1e-3) ? J.VolOut : D.VolCm3 * Ratio;
			UDynamicMeshComponent* Mc = D.Comp.Get();
			if (D.bSimulating && Mc && Mc->IsSimulatingPhysics())
			{
				Mc->SetMassOverrideInKg(NAME_None, D.MassKg, true);
			}
		}
		else if (!D.bShell && D.VolCm3 <= 0.0 && J.VolOut > 1e-3)
		{
			D.VolCm3 = J.VolOut;
		}
		D.LocalBox = J.BoundsOut;
		D.SizeCm = static_cast<float>(J.BoundsOut.GetExtent().Size());
	}
	D.LastHitT = Now;
	// the holes of these items are real geometry now
	D.Carves.RemoveAll([&J](const FBRCarve& C)
	{
		return J.Items.ContainsByPredicate([&C](const FBRWorkItem& It) { return It.Seq == C.Seq; });
	});
	bool bDamage = false;
	for (const FBRWorkItem& It : J.Items)
	{
		bDamage |= It.Kind == EBRWork::Damage || It.Kind == EBRWork::Split;
	}
	if (D.Stress.IsValid() && bDamage)
	{
		D.StressActiveUntil = Now + Cfg.StressIdleS;
	}
	UWorld* World = GetWorld();
	if (D.Mat == EBRDestMat::Glass && !J.bOpsChanged && !J.bDestroyed && J.Items.ContainsByPredicate([](const FBRWorkItem& It) { return It.bBlast; }))
	{
		// the mesh ops have no blast response for this pane: it goes, FX shows the shards
		J.bDestroyed = true;
		BRDestFx::Break(World, D.Mat, RecordFrame(D).TransformPosition(D.LocalBox.GetCenter()), D.SizeCm, D.MatId);
	}
	if (J.bConvert)
	{
		if (J.bDestroyed || !J.bRender)
		{
			// gone on its first hit (glass, a shattered brick): no replacement, only the pieces
			if (UPrimitiveComponent* S = D.Source.Get())
			{
				if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(S))
				{
					FTransform Hidden = D.InstanceRel;
					Hidden.SetScale3D(D.InstanceRel.GetScale3D() * 1e-3);
					Ism->UpdateInstanceTransform(D.Instance, Hidden, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
				}
				else
				{
					// W12 DEST: simulation off BEFORE collision off (the other order logs "Invalid Simulate Options: Body
					// ... is set to simulate physics but Collision Enabled is incompatible" twice per shattered prop)
					if (D.bWasSimulating || S->IsSimulatingPhysics())
					{
						S->SetSimulatePhysics(false);
					}
					S->SetVisibility(false);
					S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				}
			}
			D.bConverted = true;
			D.bDestroyed = true;
			if (const UPrimitiveComponent* Sg = D.Source.Get())
			{
				QueueWake(Sg->Bounds.GetBox(), 6.f);   // FLOAT: the object is gone, what rested on it falls
			}
			if (D.Materials.IsValidIndex(D.InteriorId) && !D.Materials[D.InteriorId].IsValid())
			{
				D.Materials[D.InteriorId] = InteriorMaterial(BRData::ResolveMaterial(D.MatId, D.Mat), D.Source.Get());   // for the pieces
			}
		}
		else
		{
			CreateReplacement(DIdx, J);
		}
	}
	else if (J.bRender && !J.bDestroyed)
	{
		if (UDynamicMeshComponent* C = D.Comp.Get())
		{
			{
				BRDEST_SCOPE(SetMesh);
				const double S0 = Sec();
				FDynamicMesh3* Cm = C->GetMesh();
				// the old render mesh leaves with the job (freed on a worker). NOT Swap(): UE's Swap is bitwise for class types
				// and would leave the attribute sets pointing at the other mesh; FDynamicMesh3's move re-parents them
				FDynamicMesh3 Old = MoveTemp(*Cm);
				*Cm = MoveTemp(J.Render);
				J.Render = MoveTemp(Old);
				C->NotifyMeshUpdated();
				OutSetMeshMs = MsSince(S0);
			}
			if (Cfg.bProxyNow && C->IsRegistered())
			{
				BRDEST_SCOPE(Proxy);
				const double P0 = Sec();
				C->DoDeferredRenderUpdates_Concurrent();   // build the proxy now, inside the measured slice
				OutProxyMs = MsSince(P0);
			}
			if (!D.bSimulating && !D.bExternal)
			{
				D.bCollDirty = true;
			}
			else if (!D.bSimulating && D.bExternal && C->bEnableComplexCollision)
			{
				D.bCollDirty = true;
			}
			if (D.bSimulating && J.Hull.IsValid() && (J.Pieces.Num() > 0 || J.bHullShrunk))
			{
				UE_CLOG(J.bHullShrunk && J.Pieces.Num() == 0, LogBRPipe, Log, TEXT("BRPIPE %s: hull rebuilt (the mesh shrank away from its old hull)"), *D.Name);
				C->SetSimpleCollisionShapes(*J.Hull, true);   // what is left of a loose prop
			}
		}
	}
	UDynamicMeshComponent* DC = D.Comp.Get();
	const FVector ParentVel = D.bSimulating && DC && DC->IsSimulatingPhysics() ? DC->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	if (J.bDestroyed && DC && !J.bConvert)
	{
		D.bDestroyed = true;
		if (D.bFragment)
		{
			// a piece that broke up completely: its record goes next tick, the hidden component a bit later (its pieces
			// carry its materials until they are bodies)
			PendingFree.Add(Damaged.Handle(DIdx));
			DeferDestroy(DC, 2.0);
			OnFragmentReplaced.Broadcast(DC, nullptr);
		}
		DC->SetVisibility(false);
		DC->SetSimulatePhysics(false);   // W12 DEST: before collision off (see above)
		DC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Uncooked.Remove(DIdx);
	}
	// pieces -> rigid bodies (capped per frame by ProcessDebrisQueue)
	if (J.Pieces.Num() > 0)
	{
		if (DC)
		{
			QueueWake(DC->Bounds.GetBox(), 8.f);   // FLOAT: material left the object: what rested on the missing part falls
		}
		const FTransform Xf = RecordFrame(D);
		const FVector BaseVel = ParentVel;
		bool bFirst = true;
		// rigid bodies only for the biggest pieces of this job (splinter / shard showers would flood the physics scene);
		// the rest are VFX mesh particles
		J.Pieces.Sort([](const TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe>& L, const TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe>& R) { return L->Radius > R->Radius; });
		int32 NBodies = 0, NBig = 0;
		// CORE (wave 3): every piece that can break again (>= frag.promoteCm) is a body (the unified budget evicts the least
		// valuable ones to dust later); crumb-sized pieces (frag.dustCm .. promoteCm) up to debris.maxBodiesPerJob
		const FFragParams Fp = FragParams(BRData::ResolveMaterial(D.MatId, D.Mat));
		const uint8 ChildDepth = static_cast<uint8>(FMath::Min(255, D.Depth + 1));
		for (const TSharedPtr<FBRPieceOut, ESPMode::ThreadSafe>& P : J.Pieces)
		{
			const FBRWorkItem* It = J.Items.IsValidIndex(P->ItemIdx) ? &J.Items[P->ItemIdx] : nullptr;
			bool bBody;
			if (Cfg.bFragments)
			{
				const bool bBig = P->Radius >= Fp.PromoteCm;
				bBody = !P->bChip && (P->bSag || (bBig ? NBig < 4 * FMath::Max(1, Cfg.MaxBodiesPerJob) : NBodies - NBig < Cfg.MaxBodiesPerJob));
				NBig += bBody && bBig ? 1 : 0;
			}
			else
			{
				bBody = !P->bChip && (P->bSag || (P->Radius >= Cfg.ParticleRadiusCm && NBodies < Cfg.MaxBodiesPerJob));
			}
			NBodies += bBody ? 1 : 0;
			if (!bBody)
			{
				// tier 4: VFX mesh particles (collide + settle on a worker), no rigid body
				if (UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr)
				{
					const FVector V = BaseVel + Xf.TransformVectorNoScale(P->VelLocalCmS) + (It ? It->PieceKickWorldCmS : FVector::ZeroVector);
					Fx->SpawnDebrisParticles(D.MatId, static_cast<uint8>(D.Mat), Xf.TransformPosition(FVector(P->CentreLocal)), V, P->Radius * 2.f, 1);
				}
				continue;
			}
			FDebrisSpawn S;
			S.Piece = P;
			S.Xf = FTransform(Xf.GetRotation(), Xf.GetLocation());
			S.VelWorldCmS = BaseVel + Xf.TransformVectorNoScale(P->VelLocalCmS) + (It ? It->PieceKickWorldCmS : FVector::ZeroVector);
			S.MatId = D.MatId;
			S.Mat = D.Mat;
			if (!P->MatId.IsNone() && P->MatId != D.MatId)
			{
				// MATS: a piece of another material (soil digs throw "soil_clump")
				const FBRMaterialDef& Pm = BRData::ResolveMaterial(P->MatId, D.Mat);
				S.MatId = Pm.Id;
				S.Mat = Pm.Archetype;
			}
			S.Mats = D.Materials;
			S.bFx = bFirst;
			S.Parent = D.bSimulating ? FBRRec() : Damaged.Handle(DIdx);
			S.ParentRec = Damaged.Handle(DIdx);
			S.ParentVersion = D.Version;
			S.HitId = It ? It->HitId : 0;
			S.InteriorId = D.InteriorId;
			S.Depth = ChildDepth;
			S.bShell = D.bShell;
			S.WallCm = D.WallCm;
			S.Name = D.Name;
			if (P->bSag)
			{
				S.bSag = true;
				S.HingeWorld = Xf.TransformPosition(P->HingeLocal);
				S.HingeAxisWorld = Xf.TransformVectorNoScale(P->HingeAxisLocal).GetSafeNormal();
				S.SagDeg = P->SagDeg;
			}
			else if (It && It->bSag)
			{
				S.bSag = true;
				S.HingeWorld = Xf.TransformPosition(FVector(It->LH.Point));
				S.HingeAxisWorld = Xf.TransformVectorNoScale(It->HingeAxisLocal).GetSafeNormal();
				S.SagDeg = It->SagDeg;
			}
			DebrisQueue.Add(MoveTemp(S));
			bFirst = false;
		}
		if (!D.bSimulating)
		{
			D.bCollUrgent = true;   // the separated part must leave the static body before the pieces settle on it
		}
		D.Pieces += J.Pieces.Num();
	}
	if (J.bSimulateWhole && !D.bSimulating)
	{
		D.bWantSimulate = true;   // a stress release: the rest of the object lost its support and tips / falls as one body
		D.bLoose = true;
	}
	// SURFACE: cut faces of stress breaks get the damaged band; the masks of perforations whose cut just landed go
	if (UPrimitiveComponent* Sc = D.Comp.Get())
	{
		BRDEST_SCOPE(Surface);
		const FTransform Xs = RecordFrame(D);
		for (int32 K = 0; K + 1 < J.CutPlanesLocal.Num(); K += 2)
		{
			BRDamageSurface::AddCutEdge(Sc, Xs.TransformPosition(J.CutPlanesLocal[K]), Xs.TransformVectorNoScale(J.CutPlanesLocal[K + 1]), 0.f);
		}
		if (!J.bConvert && J.bRender)
		{
			BRDamageSurface::OnComponentReplaced(Sc, Sc);
		}
	}
	// rigid-body hand-over (needs the replacement + the worker hull)
	if (D.Comp.IsValid() && !D.bDestroyed && !D.bSimulating && (D.bWantSimulate || (J.bConvert && D.bWasSimulating)))
	{
		MakeSimulating(D);
		D.bWantSimulate = false;
	}
	if (D.bSimulating && D.Comp.IsValid() && D.PendingImpulses.Num() > 0)
	{
		for (const TPair<FVector, FVector>& Im : D.PendingImpulses)
		{
			D.Comp->AddImpulseAtLocation(GroundSafeImpulse(D.Comp.Get(), Im.Value, D.MassKg), Im.Key);
		}
		D.PendingImpulses.Reset();
	}
	if (!D.bSimulating && D.PendingImpulses.Num() > 0 && !D.bWantSimulate)
	{
		D.PendingImpulses.Reset();
	}
	if (D.bCollDirty)
	{
		NoteCollActive(DIdx);
	}
	if (J.NumCapped > 0 && Cfg.bLog)
	{
		UE_LOG(LogBRPipe, Verbose, TEXT("BRPIPE %s: %d edits over the triangle budget (FX only)"), *D.Name, J.NumCapped);
	}
}

void UBRDestructionSubsystem::CreateReplacement(int32 DIdx, FBRJob& J)
{
	BRDEST_SCOPE(Replace);
	FDamaged& D = Damaged[DIdx];
	UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(D.Source.Get());
	UWorld* World = GetWorld();
	if (!Smc || !World)
	{
		D.bDestroyed = true;
		return;
	}
	const double T0 = Sec();
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(Smc);
	AActor* Owner = Smc->GetOwner();
	const FTransform Frame = RecordFrame(D);   // the original NOW (a spawned physics prop moved since the hit)
	const FVector LinVel = D.bWasSimulating ? Smc->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	const FVector AngVel = D.bWasSimulating ? Smc->GetPhysicsAngularVelocityInRadians() : FVector::ZeroVector;
	TArray<UMaterialInterface*> Mats;
	for (const TWeakObjectPtr<UMaterialInterface>& Mi : D.Materials)
	{
		Mats.Add(Mi.Get());
	}
	UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(Owner ? static_cast<UObject*>(Owner) : static_cast<UObject*>(GetHost()), NAME_None, RF_Transient);
	C->SetMobility(EComponentMobility::Movable);
	if (Mats.IsValidIndex(D.InteriorId))
	{
		// SURFACE's per-component interior (its own grain axis for wood): outer = the new component
		Mats[D.InteriorId] = InteriorMaterial(BRData::ResolveMaterial(D.MatId, D.Mat), C);
		D.Materials[D.InteriorId] = Mats[D.InteriorId];
	}
	// collision is cooked by the scheduler (async, one in flight); SetMesh must not cook (it would be synchronous here)
	C->bDeferCollisionUpdates = true;
	C->bUseAsyncCooking = true;
	C->bEnableComplexCollision = true;
	C->CollisionType = CTF_UseComplexAsSimple;
	const bool bHasTangents = J.Render.HasAttributes() && J.Render.Attributes()->HasTangentSpace();
	double Tk = Sec();
	C->SetMesh(MoveTemp(J.Render));
	const double MsSet = MsSince(Tk);
	C->SetTangentsType(bHasTangents ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
	// LEAD (SURFACE perf): wrap the damage-band / see-through materials BEFORE registration, so no later swap rebuilds the proxy
	BRDamageSurface::PrepareMaterials(BRData::ResolveMaterial(D.MatId, D.Mat), Mats, C);
	C->ConfigureMaterialSet(Mats);
	C->SetCollisionProfileName(Smc->GetCollisionProfileName());
	// no body until the async cook lands: registering with collision would cook the trimesh synchronously here
	// (BodyInstance::InitBody -> CreatePhysicsMeshes); bullets use TraceUncooked meanwhile
	D.WantCollision = static_cast<uint8>(Smc->GetCollisionEnabled() == ECollisionEnabled::NoCollision ? ECollisionEnabled::QueryOnly : Smc->GetCollisionEnabled());
	// also for props that become rigid bodies: MakeSimulating gives them a hull (a few points, cheap) - a body created here
	// would cook the whole trimesh synchronously first (4-11 ms measured for 1.7-5k-tri thrown props)
	if (D.bWasSimulating || D.bWantSimulate)
	{
		C->bEnableComplexCollision = false;
		C->CollisionType = CTF_UseSimpleAsComplex;
	}
	else if (ReplacementSimplePhysics() && D.MemberIdx == INDEX_NONE)
	{
		// CORE follow-up (physics cost, QA sustained: Chaos narrow phase ~50 us per pair): pieces / bodies resting on a
		// damaged object's dense render mesh (complex-as-simple) generated contacts against hundreds of tiny crater / crack
		// triangles. Physics now uses the source mesh's own simple collision (scaled like the copy); bullets / blasts /
		// queries still trace the real mesh (complex)
		const UBodySetup* Sb = Smc->GetStaticMesh() ? Smc->GetStaticMesh()->GetBodySetup() : nullptr;
		if (Sb && Sb->GetCollisionTraceFlag() != CTF_UseComplexAsSimple && Sb->AggGeom.GetElementCount() > 0)
		{
			FKAggregateGeom Agg;
			BRDestPipe::ScaleSimpleGeom(Sb->AggGeom, D.Scale, Agg);
			if (Agg.GetElementCount() > 0)
			{
				C->SetSimpleCollisionShapes(Agg, false);
				C->CollisionType = CTF_UseSimpleAndComplex;
				D.bSimplePhysics = true;
			}
		}
	}
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCollisionObjectType(Smc->GetCollisionObjectType());
	C->SetCollisionResponseToChannels(Smc->GetCollisionResponseToChannels());
	C->SetCastShadow(Smc->CastShadow);
	C->SetWorldTransform(Frame);
	const bool bGroupPending = D.MemberOf != INDEX_NONE && Damaged.IsValidIndex(D.MemberOf) &&
	                           Damaged[D.MemberOf].MemberRecs.ContainsByPredicate([this, DIdx](int32 M) { return M != DIdx && Damaged.IsValidIndex(M) && !Damaged[M].bConverted; });
	if (bGroupPending)
	{
		C->SetVisibility(false);   // a member of a merged mesh: shown with all the others (the original stays until then)
	}
	BRDestPipe::SetupDrawPath(C, D.bPlasticWanted);   // LEAD wave 3: before registration
	Tk = Sec();
	C->RegisterComponent();   // builds the render proxy (inside this measured scope)
	const double MsReg = MsSince(Tk);
	if (Owner)
	{
		Owner->AddInstanceComponent(C);
	}
	Tk = Sec();
	Spawned.Add(C);
	D.Comp = C;
	D.bConverted = true;
	CompIndex.Add(FObjectKey(C), DIdx);
	auto HideOriginal = [this](FDamaged& R)
	{
		UStaticMeshComponent* S = Cast<UStaticMeshComponent>(R.Source.Get());
		if (!S)
		{
			return;
		}
		if (UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(S))
		{
			FTransform Hidden = R.InstanceRel;
			Hidden.SetScale3D(R.InstanceRel.GetScale3D() * 1e-3);
			I->UpdateInstanceTransform(R.Instance, Hidden, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
		}
		else
		{
			if (R.bWasSimulating)
			{
				S->SetSimulatePhysics(false);
			}
			S->SetVisibility(false);
			S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
	};
	auto Activate = [this](int32 RIdx)
	{
		if (!Damaged.IsValidIndex(RIdx))
		{
			return;
		}
		FDamaged& R = Damaged[RIdx];
		UDynamicMeshComponent* Rc = R.Comp.Get();
		if (!Rc)
		{
			return;
		}
		Rc->SetVisibility(true);
		if (!R.bWasSimulating && !(R.bWantSimulate && R.Hull.IsValid()))
		{
			RequestCook(R, Rc);          // first collision (async); bullets use TraceUncooked until it lands
			Uncooked.AddUnique(RIdx);
		}
	};
	if (!bGroupPending)
	{
		if (D.MemberOf != INDEX_NONE && Damaged.IsValidIndex(D.MemberOf) && Damaged[D.MemberOf].MemberRecs.Num() > 1)
		{
			// the last member of a merged mesh landed: swap the whole group in one frame
			for (const int32 M : Damaged[D.MemberOf].MemberRecs)
			{
				Activate(M);
			}
			HideOriginal(Damaged[D.MemberOf]);
		}
		else
		{
			Activate(DIdx);
			HideOriginal(D);
		}
	}
	QueueWake(C->Bounds.GetBox(), 8.f);   // FLOAT: the original's collision is gone / replaced (the new one lands with its cook)
	const double MsHide = MsSince(Tk);
	Tk = Sec();
	if (D.bWasSimulating)
	{
		// a spawned physics object keeps flying / rolling as its damageable copy
		MakeSimulating(D);
		C->SetPhysicsLinearVelocity(LinVel);
		C->SetPhysicsAngularVelocityInRadians(AngVel);
	}
	const double MsSim = MsSince(Tk);
	Tk = Sec();
	{
		BRDEST_SCOPE(Surface);
		BRDamageSurface::OnComponentReplaced(Smc, C);
	}
	const double MsSurf = MsSince(Tk);
	UE_LOG(LogBRPipe, Log, TEXT("BRDEST convert %s (%s / %s%s%s): %d tris %s, size %.0f cm, mass %.2f kg, %s, worker %.2f ms (copy %.2f), apply %.2f ms (setmesh %.2f register %.2f hide+cook %.2f sim %.2f surface %.2f)"), *D.Name,
	       MatName(D.Mat), *D.MatId.ToString(), D.bShell ? *FString::Printf(TEXT(", shell %.2f cm"), D.WallCm) : TEXT(""),
	       Ism ? *FString::Printf(TEXT(", instance %d"), D.Instance) : TEXT(""), C->GetMesh()->TriangleCount(),
	       D.SrcHold.IsValid() ? *D.SrcHold->Origin : TEXT(""), D.SizeCm, D.MassKg, D.bLoose ? TEXT("loose") : TEXT("anchored"), J.WorkerMs, J.ConvMs, MsSince(T0), MsSet, MsReg,
	       MsHide, MsSim, MsSurf);
	(void)Cfg;
}

// ─── collision (static replacements: async, one cook in flight, throttled) ────────────────────────────────────────────
void UBRDestructionSubsystem::RequestCook(FDamaged& D, UDynamicMeshComponent* C)
{
	BRDEST_SCOPE(Coll);
	const double T0 = Sec();
	D.CookBefore = C->GetBodySetup();
	C->UpdateCollision(false);   // async cook (game world): the triangles are gathered here, a worker cooks
	D.CookVersion = D.Version;
	D.CookT = Now;
	D.LastCookT = Now;
	D.bCollDirty = false;
	D.bCollUrgent = false;
	NoteCollActive(D.Self);
	++AcctCooks;
	++CooksRequested;
	AcctCollMs += MsSince(T0);
}

void UBRDestructionSubsystem::ScheduleCollision()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	int32 Cooks = 0;
	// CORE: only records with a cook in flight / dirty collision (active list, index order like the old full scan)
	for (int32 K = 0; K < CollActive.Num(); ++K)
	{
		const int32 I = CollActive[K];
		if (!Damaged.IsValidIndex(I))
		{
			CollActive.RemoveAt(K--, EAllowShrinking::No);
			continue;
		}
		FDamaged& D = Damaged[I];
		UDynamicMeshComponent* C = D.Comp.Get();
		if (D.bSimulating || D.bDestroyed || (!C && D.bConverted) || (D.CookVersion < 0 && !D.bCollDirty))
		{
			CollActive.RemoveAt(K--, EAllowShrinking::No);   // nothing (more) to cook for this record
			continue;
		}
		if (!C || !D.bConverted)
		{
			continue;
		}
		if (D.CookVersion >= 0)
		{
			const bool bLanded = C->GetBodySetup() != D.CookBefore.Get();
			if (bLanded || Now - D.CookT > Cfg.CollTimeoutS)
			{
				D.CollVersion = D.CookVersion;
				D.CookVersion = -1;
				QueueWake(C->Bounds.GetBox(), 6.f);   // FLOAT: new collision under whatever slept on the old one
				Uncooked.Remove(I);
				if (C->GetCollisionEnabled() == ECollisionEnabled::NoCollision && D.WantCollision != 0)
				{
					BRDEST_SCOPE(Coll);
					const double C0 = Sec();
					C->SetCollisionEnabled(static_cast<ECollisionEnabled::Type>(D.WantCollision));   // body from the cooked setup
					AcctCollMs += MsSince(C0);
				}
				if (!bLanded)
				{
					UE_LOG(LogBRPipe, Verbose, TEXT("BRPIPE cook of %s did not land in %.1f s (assumed live)"), *D.Name, Cfg.CollTimeoutS);
				}
				else if (const UBodySetup* Nb = C->GetBodySetup())
				{
					// round 4 (QA ter_berm): a cook that landed without any geometry would leave the object unhittable --
					// say so and cook again (the engine keeps the previous body only while a cook is in flight)
					if (Nb->AggGeom.GetElementCount() == 0 && Nb->TriMeshGeometries.Num() == 0 && D.WantCollision != 0)
					{
						UE_LOG(LogBRPipe, Warning, TEXT("BRPIPE cook of %s landed EMPTY (%d tris): cooking again"), *D.Name, C->GetMesh() ? C->GetMesh()->TriangleCount() : -1);
						D.bCollDirty = true;
						D.bCollUrgent = true;
					}
				}
			}
			continue;
		}
		if (!D.bCollDirty || Cooks >= Cfg.CollMaxPerFrame || !C->IsVisible())
		{
			continue;
		}
		// wait for a burst on this object to end (its next job is coming), unless pieces must leave the body
		const bool bBusy = D.Job.IsValid() || D.Queue.Num() > 0;
		if (!D.bCollUrgent && (Now - D.LastCookT < Cfg.CollMinIntervalS || (bBusy && Now - D.LastCookT < 4.0 * Cfg.CollMinIntervalS)))
		{
			continue;
		}
		RequestCook(D, C);
		++Cooks;
	}
}

// ─── debris bodies (per-frame cap, live cap, low restitution) ─────────────────────────────────────────────────────────
UPhysicalMaterial* UBRDestructionSubsystem::DebrisPhysMaterial(const FBRMaterialDef& Def)
{
	// per material (VFX profile fx.debris.restitution / friction, else destruction.json debris.*): debris bounces
	// deliberately less than real (Control); a new object when the numbers change (hot reload)
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const float Rest = static_cast<float>(Def.Num(TEXT("fx.debris.restitution"), Cfg.Restitution));
	const float Fric = static_cast<float>(Def.Num(TEXT("fx.debris.friction"), Cfg.Friction));
	// CORE follow-up (physics cost): pieces settle and SLEEP sooner than the engine's 1 cm/s / 0.05 rad/s thresholds
	const bool bTuned = BRDestPipe::PiecePhysBit(4);
	const float SleepLin = bTuned ? Cfg.SleepLinearCmS : 1.f;
	const float SleepAng = bTuned ? Cfg.SleepAngularRadS : 0.05f;
	const int32 SleepN = bTuned ? FMath::Max(1, Cfg.SleepFrames) : 4;
	TObjectPtr<UPhysicalMaterial>& Pm = DebrisPhysMats.FindOrAdd(Def.Id);
	if (!Pm || Pm->Restitution != Rest || Pm->Friction != Fric || Pm->SleepLinearVelocityThreshold != SleepLin || Pm->SleepAngularVelocityThreshold != SleepAng ||
	    Pm->SleepCounterThreshold != SleepN)
	{
		Pm = NewObject<UPhysicalMaterial>(this, NAME_None, RF_Transient);
		Pm->Restitution = Rest;
		Pm->Friction = Fric;
		Pm->bOverrideRestitutionCombineMode = true;
		Pm->RestitutionCombineMode = EFrictionCombineMode::Min;
		Pm->SleepLinearVelocityThreshold = SleepLin;
		Pm->SleepAngularVelocityThreshold = SleepAng;
		Pm->SleepCounterThreshold = SleepN;
	}
	return Pm;
}

void UBRDestructionSubsystem::ProcessDebrisQueue()
{
	if (DebrisQueue.Num() == 0)
	{
		return;
	}
	BRDEST_SCOPE(Debris);
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	UWorld* World = GetWorld();
	const double T0 = Sec();
	// far too many pieces waiting (a big blast): the smallest become FX, the bodies go to the big ones. CORE (wave 3):
	// graceful -- only pieces that cannot break again (below frag.promoteCm) and have waited debris.overflowMaxWaitFrames
	// turn to FX; promotable pieces always wait for their body
	if (Cfg.OverflowQueue > 0 && DebrisQueue.Num() > Cfg.OverflowQueue)
	{
		DebrisQueue.Sort([](const FDebrisSpawn& L, const FDebrisSpawn& R) { return L.Piece->Radius > R.Piece->Radius; });
		for (int32 I = DebrisQueue.Num() - 1; I >= Cfg.OverflowQueue; --I)
		{
			FDebrisSpawn& S = DebrisQueue[I];
			if (Cfg.bFragments)
			{
				const FFragParams Fq = FragParams(BRData::ResolveMaterial(S.MatId, S.Mat));
				if (S.Piece->Radius >= Fq.PromoteCm || ++S.WaitFrames < Cfg.OverflowMaxWaitFrames)
				{
					continue;
				}
			}
			if (UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr)
			{
				Fx->SpawnDebrisParticles(S.MatId, static_cast<uint8>(S.Mat), S.Xf.TransformPosition(FVector(S.Piece->CentreLocal)), S.VelWorldCmS,
				                         FMath::Min(S.Piece->Radius * 2.f, 12.f), FMath::Clamp(FMath::RoundToInt(S.Piece->Radius / 2.f), 1, 6));
			}
			++OverflowFx;
			DebrisQueue.RemoveAt(I, EAllowShrinking::No);
		}
	}
	int32 N = 0;
	for (int32 I = 0; I < DebrisQueue.Num() && BodiesThisFrame < Cfg.MaxBodiesPerFrame;)
	{
		FDebrisSpawn& S = DebrisQueue[I];
		if (Cfg.PieceWaitFrames > 0 && Damaged.IsLive(S.Parent) && S.WaitFrames < Cfg.PieceWaitFrames &&
		    Damaged[S.Parent.Idx].CollVersion < S.ParentVersion && !Damaged[S.Parent.Idx].bSimulating)
		{
			++S.WaitFrames;   // the parent's stale body would shove the piece out: wait for its new collision
			++I;
			continue;
		}
		if (N > 0 && MsSince(T0) > Cfg.DebrisSpawnBudgetMs)
		{
			break;
		}
		const FBRMaterialDef& Def = BRData::ResolveMaterial(S.MatId, S.Mat);
		TArray<UMaterialInterface*> Mats;
		for (const TWeakObjectPtr<UMaterialInterface>& M : S.Mats)
		{
			Mats.Add(M.Get());
		}
		if (Cfg.bFragments)
		{
			// CORE (wave 3): a piece cut from an object lying on the ground can start partly inside the landscape
			// heightfield, and a downward kick then pushes it through: lift it onto the surface, no velocity into it
			const FVector Ctr = S.Xf.TransformPosition(FVector(S.Piece->CentreLocal));
			const double R = FMath::Max(0.5, static_cast<double>(S.Piece->Radius));
			double Gz = 0.0;
			// first landscape surface tracing down from high above: a parent that went under the ground leaves its pieces
			// there -> they never spawn (dust nobody sees), QA i3 / underground log 18:48
			if (LandscapeZ(Ctr, Ctr.Z + 50000.0, Ctr.Z - R - 200.0, Gz) && Gz > Ctr.Z + FMath::Max(15.0, R))
			{
				++Lost;
				DebrisQueue.RemoveAt(I);   // the loop advances by removal
				continue;
			}
			if (Gz > Ctr.Z - R - 200.0 && Gz < Ctr.Z + R + 200.0)
			{
				// follow-up: the piece's LOWEST vertex (not its centre) must start above the heightfield -- a small child
				// starting a few mm inside it is pushed through by the solver, not out
				double MinZ = Ctr.Z;
				const FQuat Rq = S.Xf.GetRotation();
				for (const int32 V : S.Piece->Mesh.VertexIndicesItr())
				{
					MinZ = FMath::Min(MinZ, Ctr.Z + Rq.RotateVector(FVector(S.Piece->Mesh.GetVertex(V))).Z);
				}
				if (Gz > MinZ - 0.3)
				{
					S.Xf.AddToTranslation(FVector(0, 0, FMath::Min(Gz + 0.3 - MinZ, 2.0 * R + 5.0)));
					S.VelWorldCmS.Z = FMath::Max(0.0, S.VelWorldCmS.Z);
				}
				else if (S.VelWorldCmS.Z < 0.0 && MinZ - Gz < -S.VelWorldCmS.Z * 0.1 + 2.0 * R)
				{
					// follow-up (br.dest underground log: pieces 20-90 m under the ground at 40-65 m/s, CCD on): a blast
					// above a block kicks its lower pieces INTO the ground they lie on; the ground takes that, a small bounce
					S.VelWorldCmS.Z = 0.15 * -S.VelWorldCmS.Z;
				}
			}
		}
		UDynamicMeshComponent* Pc = SpawnPiece(*S.Piece, S.Xf, S.VelWorldCmS, Def, Mats, S.bFx);
		if (Pc)
		{
			if (const int32* Di = DebrisIndex.Find(FObjectKey(Pc)))
			{
				// CORE (wave 3): what its promotion needs later
				FDebris& Db = Debris[*Di];
				Db.InteriorId = S.InteriorId;
				Db.Depth = S.Depth;
				Db.bShell = S.bShell;
				Db.WallCm = S.WallCm;
				FString Base = S.Name;
				const int32 Cut = Base.Find(TEXT("/d"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
				if (Cut != INDEX_NONE && Cut + 2 < Base.Len() && Base.Mid(Cut + 2).IsNumeric())
				{
					Base.LeftInline(Cut);   // "<object>/d<generation>"
				}
				Db.Name = FString::Printf(TEXT("%s/d%d"), *Base, S.Depth);
			}
		}
		UDynamicMeshComponent* ParentComp = Damaged.IsLive(S.ParentRec) ? Damaged[S.ParentRec.Idx].Comp.Get() : nullptr;
		if (Pc && S.bSag)
		{
			AttachSag(Pc, ParentComp, S.HingeWorld, S.HingeAxisWorld, S.SagDeg);
		}
		if (Pc && ParentComp)
		{
			BRDEST_SCOPE(Surface);
			BRDamageSurface::OnPieceDetached(ParentComp, Pc);   // marks on the piece move with it
		}
		DebrisQueue.RemoveAt(I);
		++N;
	}
	if (N > 0 && !Cfg.bFragments)
	{
		BudgetDebris();   // wave 2: live-body cap every frame with spawns (CORE wave 3: the unified budget runs every budget.intervalS)
	}
	AcctDebrisMs += MsSince(T0);
}

void UBRDestructionSubsystem::AttachSag(UDynamicMeshComponent* Piece, UDynamicMeshComponent* ParentComp, const FVector& HingeWorld, const FVector& AxisWorld, double SagDeg)
{
	// The Finals-style sag before collapse: the separated part hangs on a soft, breakable hinge at the failed bond
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	AActor* H = GetHost();
	if (!Piece || !H)
	{
		return;
	}
	UPhysicsConstraintComponent* Pc = NewObject<UPhysicsConstraintComponent>(H, NAME_None, RF_Transient);
	Pc->SetWorldLocationAndRotation(HingeWorld, FRotationMatrix::MakeFromX(AxisWorld.IsNearlyZero() ? FVector::RightVector : AxisWorld).Rotator());
	Pc->SetLinearXLimit(LCM_Locked, 0.f);
	Pc->SetLinearYLimit(LCM_Locked, 0.f);
	Pc->SetLinearZLimit(LCM_Locked, 0.f);
	Pc->SetAngularTwistLimit(ACM_Limited, static_cast<float>(FMath::Clamp(SagDeg > 0.0 ? SagDeg : Cfg.SagMaxDeg, 1.0, Cfg.SagMaxDeg)));
	Pc->SetAngularSwing1Limit(ACM_Locked, 0.f);
	Pc->SetAngularSwing2Limit(ACM_Locked, 0.f);
	Pc->ConstraintInstance.ProfileInstance.TwistLimit.bSoftConstraint = true;
	Pc->ConstraintInstance.ProfileInstance.TwistLimit.Stiffness = Cfg.SagStiffness;
	Pc->ConstraintInstance.ProfileInstance.TwistLimit.Damping = Cfg.SagDamping;
	Pc->SetAngularBreakable(true, Cfg.SagBreakNm * 1e4f);   // N m -> kg cm2 / s2
	Pc->SetLinearBreakable(true, Cfg.SagBreakNm * 100.f);
	Pc->RegisterComponent();
	Pc->SetConstrainedComponents(Piece, NAME_None, ParentComp && ParentComp->IsSimulatingPhysics() ? ParentComp : nullptr, NAME_None);
	SagConstraints.Add(Pc);
	UE_LOG(LogBRPipe, Log, TEXT("BRPIPE sag: piece hangs on a breakable hinge at %s (axis %s, %.0f deg)"), *HingeWorld.ToString(), *AxisWorld.ToString(), SagDeg);
}

// ─── BRStress / BRPlastic stepping ─────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::StepStress()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (!Cfg.bStress)
	{
		return;
	}
	// CORE: records with a graph (active list, index order like the old full scan)
	for (int32 K = 0; K < StressActive.Num(); ++K)
	{
		const int32 I = StressActive[K];
		if (!Damaged.IsValidIndex(I) || !Damaged[I].Stress.IsValid() || Damaged[I].bDestroyed || Damaged[I].bSimulating)
		{
			StressActive.RemoveAt(K--, EAllowShrinking::No);
			continue;
		}
		FDamaged& D = Damaged[I];
		if (D.bStressBusy || D.Job.IsValid() || D.Queue.Num() > 0 || Now - D.StressLastT < 1.0 / Cfg.StressHz)
		{
			continue;
		}
#if BRSTRESS_V2
		if (!BRStress::NeedsStep(*D.Stress))
		{
			continue;   // settled (no new damage / load / leftover overstress)
		}
#else
		if (Now > D.StressActiveUntil)
		{
			continue;   // stub-era: step for stress.idleS after the last load
		}
#endif
		TSharedPtr<FBRStressTask, ESPMode::ThreadSafe> T = MakeShared<FBRStressTask, ESPMode::ThreadSafe>();
		T->Rec = Damaged.Handle(I);
		T->Gen = Gen;
		T->G = D.Stress;
		T->Dt = FMath::Clamp(Now - D.StressLastT, 1e-3, 0.1);
		T->Iterations = Cfg.StressIterations;
		D.StressLastT = Now;
		D.bStressBusy = true;
		StressTasks.Add(T);
		AsyncPool(*BRDestPipe::JobPool(), [T]()
		{
			BRDEST_SCOPE(WStress);
			const double T0 = Sec();
			BRStress::Step(*T->G, T->Dt, T->Iterations, T->Failures);
			T->Ms = MsSince(T0);
			T->bDone = true;
		});
	}
}

void UBRDestructionSubsystem::PollStressTasks()
{
	for (int32 K = StressTasks.Num() - 1; K >= 0; --K)
	{
		FBRStressTask& T = *StressTasks[K];
		if (!T.bDone)
		{
			continue;
		}
		if (T.Gen == Gen && Damaged.IsLive(T.Rec) && T.bBuild)
		{
			FDamaged& D = Damaged[T.Rec.Idx];
			D.bStressBuilding = false;
			if (!D.bDestroyed && !D.bSimulating && T.G.IsValid())
			{
				D.Stress = T.G;
				AddSorted(StressActive, T.Rec.Idx);
				D.bStressStale = D.Version > T.Version;   // edits landed meanwhile: the next job re-derives the bonds
				D.StressActiveUntil = Now + BRDestCfg::Get().StressIdleS;
			}
			UE_LOG(LogBRPipe, Log, TEXT("BRPIPE stress graph for %s built on a worker in %.1f ms%s"), *D.Name, T.Ms, D.bStressStale ? TEXT(" (re-sync with the next job)") : TEXT(""));
			StressTasks.RemoveAtSwap(K);
			continue;
		}
		if (T.Gen == Gen && Damaged.IsLive(T.Rec))
		{
			FDamaged& D = Damaged[T.Rec.Idx];
			D.bStressBusy = false;
			for (const BRStress::FFailure& F : T.Failures)
			{
				// overstressed bond -> a real cut through the mesh there; yielding -> the far part hangs on a breakable hinge
				FBRWorkItem It;
				It.Kind = EBRWork::Split;
				FVector N = F.PlaneNormalLocal.GetSafeNormal();
				It.LH.Point = FVector3d(F.bSagOnly ? F.HingePointLocal : F.PlanePointLocal);
				It.LH.Dir = FVector3d(N);
				It.LH.Seed = ++SeedCounter;
				// a yielding member bends in the mesh (BRStress::ApplyFailure -> DeformMesh); a yielding member whose far part
				// separated hangs from the hinge on a breakable constraint until it lets go
				It.bSag = F.bSagOnly && F.bDetached;
				It.HingeAxisLocal = F.HingeAxisLocal;
				It.SagDeg = F.SagAngleDeg;
				It.Failure = MakeShared<BRStress::FFailure, ESPMode::ThreadSafe>(F);
				Enqueue(T.Rec.Idx, MoveTemp(It), nullptr);
				++StressFailures;
#if BRSTRESS_V2
				const TCHAR* ModeS = BRStress::ModeName(F.Mode);
#else
				const TCHAR* ModeS = TEXT("-");
#endif
				UE_LOG(LogBRPipe, Log, TEXT("BRPIPE stress %s on %s: %s overstress %.2f at %s n %s%s%s"), F.bSagOnly ? TEXT("sag") : TEXT("failure"), *D.Name,
				       ModeS, F.Overstress, *F.PlanePointLocal.ToString(), *N.ToString(), F.bDetached ? TEXT(", detached") : TEXT(""),
				       F.bRelease ? TEXT(", released (tips over)") : TEXT(""));
			}
			if (T.Failures.Num() > 0)
			{
				D.StressActiveUntil = Now + BRDestCfg::Get().StressIdleS;
				LaunchJob(T.Rec.Idx);
			}
		}
		StressTasks.RemoveAtSwap(K);
	}
}

void UBRDestructionSubsystem::StepPlastic()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (!Cfg.bPlastic)
	{
		return;
	}
	int32 Active = 0;
	// CORE: moving lattices only (active list, index order like the old full scan)
	for (int32 K = 0; K < PlasticActive.Num() && Active < Cfg.PlasticMaxActive; ++K)
	{
		const int32 I = PlasticActive[K];
		if (!Damaged.IsValidIndex(I) || !Damaged[I].Plastic.IsValid() || !Damaged[I].bPlasticMoving || Damaged[I].bDestroyed)
		{
			PlasticActive.RemoveAt(K--, EAllowShrinking::No);
			continue;
		}
		FDamaged& D = Damaged[I];
		++Active;
		if (D.Job.IsValid() || D.Queue.Num() > 0 || Now - D.PlasticLastT < 1.0 / Cfg.PlasticHz)
		{
			continue;
		}
		FBRWorkItem It;
		It.Kind = EBRWork::PlasticStep;
		It.PlasticDt = FMath::Clamp(Now - D.PlasticLastT, 1e-3, 0.1);
		It.LH.Seed = ++SeedCounter;
		D.PlasticLastT = Now;
		Enqueue(I, MoveTemp(It), nullptr);
		LaunchJob(I);
	}
}

// ─── bullets: stale collision / holes in flight never change terminal ballistics ───────────────────────────────────────
const FBRCarve* UBRDestructionSubsystem::FindCarve(const FDamaged& D, const FTransform& Xf, const FVector& P, const FVector& Dir, bool bThroughOnly) const
{
	if (D.Carves.Num() == 0)
	{
		return nullptr;
	}
	const double CosMax = FMath::Cos(FMath::DegreesToRadians(BRDestCfg::Get().CarveMaxAngleDeg));
	for (const FBRCarve& Cv : D.Carves)
	{
		if (bThroughOnly && !Cv.bThrough)
		{
			continue;
		}
		const FVector Pw = Xf.TransformPosition(Cv.P);
		const FVector Dw = Xf.TransformVectorNoScale(Cv.D);
		if (FVector::DotProduct(Dw, Dir) < CosMax)
		{
			continue;
		}
		const FVector Rel = P - Pw;
		const double Along = FVector::DotProduct(Rel, Dw);
		if (Along < -1.0 || Along > Cv.LenCm + 1.0)
		{
			continue;
		}
		if ((Rel - Dw * Along).Size() < Cv.RadiusCm)
		{
			return &Cv;
		}
	}
	return nullptr;
}

bool UBRDestructionSubsystem::IsTracked(const FHitResult& Hit) const
{
	// CORE (wave 3): pieces and registered bodies too -- their collision is a convex hull / a loose box around the mesh
	return FindRecord(Hit.GetComponent(), Hit.Item, nullptr) != INDEX_NONE || IsFragment(Hit.GetComponent());
}

namespace
{
/** First triangle of M (frame Xf) hit by the world segment From->To (exact, linear: pieces / bodies are small meshes).
 *  Fills Out from PhysHit like QueryBulletHit. false = the segment misses the real mesh. */
bool MeshSegmentHit(const FDynamicMesh3& M, const FTransform& Xf, const FHitResult& PhysHit, const FVector& From, const FVector& To, FHitResult& Out)
{
	const FVector Seg = To - From;
	const double Len = Seg.Size();
	if (Len < 1e-3 || M.TriangleCount() == 0)
	{
		return false;
	}
	const FVector Dir = Seg / Len;
	const FVector3d O(Xf.InverseTransformPosition(From));
	const FVector3d D(Xf.InverseTransformVector(Seg));   // local segment: t in [0, 1]
	double BestT = 2.0;
	FVector3d BestN = FVector3d::UnitZ();
	for (const int32 Tid : M.TriangleIndicesItr())
	{
		FVector3d A, B, C;
		M.GetTriVertices(Tid, A, B, C);
		const FVector3d E1 = B - A, E2 = C - A;
		const FVector3d Pv = D.Cross(E2);
		const double Det = E1.Dot(Pv);
		if (FMath::Abs(Det) < 1e-12)
		{
			continue;
		}
		const double Inv = 1.0 / Det;
		const FVector3d Tv = O - A;
		const double U = Tv.Dot(Pv) * Inv;
		if (U < 0.0 || U > 1.0)
		{
			continue;
		}
		const FVector3d Qv = Tv.Cross(E1);
		const double V = D.Dot(Qv) * Inv;
		if (V < 0.0 || U + V > 1.0)
		{
			continue;
		}
		const double T = E2.Dot(Qv) * Inv;
		if (T >= 0.0 && T <= 1.0 && T < BestT)
		{
			BestT = T;
			BestN = E1.Cross(E2);
		}
	}
	if (BestT > 1.0)
	{
		return false;
	}
	const double Tw = BestT * Len;
	const FVector Pw = From + Dir * Tw;
	FVector Nw = Xf.TransformVectorNoScale(FVector(BestN)).GetSafeNormal();
	if (FVector::DotProduct(Nw, Dir) > 0.0)
	{
		Nw = -Nw;
	}
	Out = PhysHit;
	Out.bBlockingHit = true;
	Out.bStartPenetrating = false;
	Out.ImpactPoint = Pw;
	Out.Location = Pw;
	Out.ImpactNormal = Nw;
	Out.Normal = Nw;
	Out.Distance = static_cast<float>(Tw);
	Out.Time = static_cast<float>(BestT);
	Out.TraceStart = From;
	Out.TraceEnd = To;
	Out.FaceIndex = INDEX_NONE;
	return true;
}
}

bool UBRDestructionSubsystem::QueryBulletHit(const FHitResult& PhysHit, const FVector& From, const FVector& To, FHitResult& Out) const
{
	BRDEST_SCOPE(Refine);
	const FVector Ip(PhysHit.ImpactPoint);
	const UPrimitiveComponent* PC = PhysHit.GetComponent();
	const int32 DIdx = FindRecord(PC, PhysHit.Item, &Ip);
	if (DIdx == INDEX_NONE)
	{
		// CORE (wave 3): a lightweight piece (convex-hull body) or a registered body (BOOM: a loose box around a curved
		// shell): only its real mesh stops the round, a ray that misses it inside the body passes on
		if (const FLatentFrag* L = PC ? Latent.Find(FObjectKey(PC)) : nullptr)
		{
			if (L->Mesh.IsValid())
			{
				const FTransform Bx = PC->GetComponentTransform();
				return MeshSegmentHit(*L->Mesh, FTransform(Bx.GetRotation(), Bx.GetLocation()), PhysHit, From, To, Out);
			}
		}
		else if (PC && DebrisIndex.Contains(FObjectKey(PC)))
		{
			const UDynamicMeshComponent* Dc = Cast<UDynamicMeshComponent>(PC);
			if (Dc && Dc->GetMesh())
			{
				return MeshSegmentHit(*Dc->GetMesh(), Dc->GetComponentTransform(), PhysHit, From, To, Out);
			}
		}
		Out = PhysHit;
		return true;
	}
	const FDamaged& D = Damaged[DIdx];
	const FBRQuerySnap* Q = nullptr;
	FTransform Xf;
	if (!RecordQuery(D, Q, Xf) || !Q)
	{
		const UDynamicMeshComponent* Fc = D.bFragment ? D.Comp.Get() : nullptr;
		if (Fc && Fc->GetMesh())
		{
			return MeshSegmentHit(*Fc->GetMesh(), Fc->GetComponentTransform(), PhysHit, From, To, Out);   // promoted, first job running
		}
		Out = PhysHit;
		return true;
	}
	const FVector Seg = To - From;
	const double Len = Seg.Size();
	if (Len < 1e-3)
	{
		return false;
	}
	const FVector Dir = Seg / Len;
	const FVector Ol = Xf.InverseTransformPosition(From);
	const FVector Dl = Xf.InverseTransformVector(Dir);
	const double L = Dl.Size();
	if (L < 1e-9)
	{
		Out = PhysHit;
		return true;
	}
	TArray<FBRQuerySnap::FHit, TInlineAllocator<32>> Hits;
	Q->RayAll(FVector3d(Ol), FVector3d(Dl / L), 0.0, Len * L, Hits);
	const FTransform CarveXf = RecordFrame(D);
	for (const FBRQuerySnap::FHit& H : Hits)
	{
		const double T = H.T / L;
		const FVector Pw = From + Dir * T;
		if (FindCarve(D, CarveXf, Pw, Dir, true))
		{
			continue;   // inside a hole that is still being cut: no material there
		}
		FVector Nw = Xf.TransformVectorNoScale(FVector(H.N)).GetSafeNormal();
		if (FVector::DotProduct(Nw, Dir) > 0.0)
		{
			Nw = -Nw;
		}
		Out = PhysHit;
		Out.bBlockingHit = true;
		Out.bStartPenetrating = false;
		Out.ImpactPoint = Pw;
		Out.Location = Pw;
		Out.ImpactNormal = Nw;
		Out.Normal = Nw;
		Out.Distance = static_cast<float>(T);
		Out.Time = static_cast<float>(T / Len);
		Out.TraceStart = From;
		Out.TraceEnd = To;
		Out.FaceIndex = INDEX_NONE;   // the record knows its material
		return true;
	}
	return false;
}

bool UBRDestructionSubsystem::TraceUncooked(const FVector& From, const FVector& To, FHitResult& Out) const
{
	if (Uncooked.Num() == 0)
	{
		return false;
	}
	BRDEST_SCOPE(Refine);
	bool bAny = false;
	for (const int32 DIdx : Uncooked)
	{
		if (!Damaged.IsValidIndex(DIdx))
		{
			continue;
		}
		const FDamaged& D = Damaged[DIdx];
		UDynamicMeshComponent* C = D.Comp.Get();
		if (!C || !C->IsVisible() || D.bDestroyed || D.CollVersion >= 0)
		{
			continue;
		}
		FVector HitP, HitN;
		float HitT = 0.f;
		if (!FMath::LineExtentBoxIntersection(C->Bounds.GetBox(), From, To, FVector::ZeroVector, HitP, HitN, HitT))
		{
			continue;
		}
		FHitResult Fake;
		Fake.Component = C;
		Fake.HitObjectHandle = FActorInstanceHandle(C->GetOwner());
		Fake.Item = INDEX_NONE;
		Fake.ImpactPoint = HitP;
		FHitResult H;
		if (QueryBulletHit(Fake, From, To, H) && H.bBlockingHit && (!bAny || H.Distance < Out.Distance))
		{
			Out = H;
			bAny = true;
		}
	}
	return bAny;
}

bool UBRDestructionSubsystem::PassesPendingCarve(const FHitResult& Hit, const FVector& Dir, FVector& OutResume) const
{
	const FVector P(Hit.ImpactPoint);
	const int32 DIdx = FindRecord(Hit.GetComponent(), Hit.Item, &P);
	if (DIdx == INDEX_NONE || Damaged[DIdx].Carves.Num() == 0)
	{
		return false;
	}
	const FDamaged& D = Damaged[DIdx];
	const FTransform Xf = RecordFrame(D);
	if (const FBRCarve* Cv = FindCarve(D, Xf, P, Dir, true))
	{
		const FVector End = Xf.TransformPosition(Cv->P + Cv->D * Cv->LenCm);
		OutResume = P + Dir * (FMath::Max(0.0, FVector::DotProduct(End - P, Dir)) + 0.5);
		return true;
	}
	return false;
}

// ─── tests / stats ───────────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::GetJobsInFlight() const
{
	int32 N = 0;
	for (const int32 I : JobOrder)
	{
		N += Damaged.IsValidIndex(I) && Damaged[I].Job.IsValid() ? 1 : 0;
	}
	return N;
}

void UBRDestructionSubsystem::FlushPipeline(double TimeoutS)
{
	const double T0 = Sec();
	while (Sec() - T0 < TimeoutS)
	{
		bool bBusy = false;
		for (int32 K = JobOrder.Num() - 1; K >= 0; --K)
		{
			const int32 DIdx = JobOrder[K];
			bBusy |= Damaged.IsValidIndex(DIdx) && Damaged[DIdx].Job.IsValid();
		}
		if (!bBusy && DebrisQueue.Num() == 0)
		{
			return;
		}
		FPlatformProcess::Sleep(0.0005f);
		for (int32 K = 0; K < JobOrder.Num();)
		{
			const int32 DIdx = JobOrder[K];
			if (!Damaged.IsValidIndex(DIdx) || !Damaged[DIdx].Job.IsValid())
			{
				JobOrder.RemoveAt(K);
				continue;
			}
			if (!Damaged[DIdx].Job->bDone)
			{
				++K;
				continue;
			}
			JobOrder.RemoveAt(K);
			TSharedPtr<FBRJob, ESPMode::ThreadSafe> Jp = MoveTemp(Damaged[DIdx].Job);
			double S, P;
			ApplyJob(DIdx, *Jp, S, P);
			EmitHitLogs(*Jp, 0.0);
			++JobsApplied;
			LaunchJob(DIdx);
		}
		BodiesThisFrame = 0;
		ProcessDebrisQueue();
	}
}

void UBRDestructionSubsystem::EmitHitLogs(const FBRJob& J, double ApplyShareMs)
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	for (const FBRWorkItem& It : J.Items)
	{
		if (It.HitId == 0)
		{
			continue;
		}
		FHitLog Lg;
		if (!HitLogs.RemoveAndCopyValue(It.HitId, Lg))
		{
			continue;
		}
		const double Gt = Lg.Sync + ApplyShareMs + (J.bInline ? J.WorkerMs : 0.0);
		const int32 Lat = static_cast<int32>(GFrameCounter - Lg.Frame);
		PipeGtMs.Add(static_cast<float>(Gt));
		PipeWorkerMs.Add(static_cast<float>(J.WorkerMs));
		PipeLatFrames.Add(static_cast<float>(Lat));
		if (Cfg.bLogPipe)
		{
			UE_LOG(LogBRPipe, Log, TEXT("BRPIPE hit id=%d shot=%d f=%llu t=%.3f obj=%s mat=%s arch=%s kind=%s gt=%.3f sync=%.3f apply=%.3f worker=%.3f lat=%d coal=%d tris=%d pieces=%d depth=%d promo=%d pulv=0 | class=%.3f conv=%.3f thick=%.3f pen=%.3f fx=%.3f enq=%.3f | ops=%.3f copy=%.3f render=%.3f query=%.3f hull=%.3f stress=%.3f plastic=%.3f | capped=%d tears=%d decimated=%d"),
			       It.HitId, Lg.Shot, Lg.Frame, Lg.T, *NoSpaces(Lg.Obj), *Lg.Mat.ToString(), MatName(Lg.Arch), *Lg.Kind, Gt, Lg.Sync, ApplyShareMs, J.WorkerMs, Lat, J.Items.Num(), J.TrisOut,
			       J.Pieces.Num(), Lg.Depth, Lg.bPromo ? 1 : 0, Lg.Class, Lg.Conv, Lg.Thick, Lg.Pen, Lg.Fx, Lg.Enq, J.OpsMs, J.ConvMs, J.RenderMs, J.QueryMs, J.HullMs, J.StressMs,
			       J.PlasticMs, J.NumCapped, J.NumTears, J.NumDecimated);
		}
	}
	if (!J.ShapeLog.IsEmpty() && Damaged.IsLive(J.Rec))
	{
		UE_LOG(LogBRPipe, Warning, TEXT("BRDEST shape grew %s (mat %s):%s"), *Damaged[J.Rec.Idx].Name, *Damaged[J.Rec.Idx].MatId.ToString(), *J.ShapeLog);
	}
}

void UBRDestructionSubsystem::EmitImmediate(const FHitTiming& Tm, const FString& Obj, FName Mat, EBRDestMat Arch, const TCHAR* Kind, int32 Depth, bool bPromo, bool bPulv)
{
	PipeGtMs.Add(static_cast<float>(Tm.Total));
	if (BRDestCfg::Get().bLogPipe)
	{
		UE_LOG(LogBRPipe, Log, TEXT("BRPIPE hit id=%d shot=%d f=%llu t=%.3f obj=%s mat=%s arch=%s kind=%s gt=%.3f sync=%.3f apply=0 worker=0 lat=0 coal=0 tris=0 pieces=0 depth=%d promo=%d pulv=%d | class=%.3f conv=%.3f thick=%.3f pen=%.3f fx=%.3f enq=%.3f"),
		       ++HitIdCounter, CurrentShot, GFrameCounter, Now, *NoSpaces(Obj), *Mat.ToString(), MatName(Arch), Kind, Tm.Total, Tm.Total, Depth, bPromo ? 1 : 0, bPulv ? 1 : 0, Tm.Classify,
		       Tm.Convert, Tm.Thick, Tm.Pen, Tm.Fx, Tm.Enq);
	}
}

void UBRDestructionSubsystem::AcctFrame(double Ms)
{
	if (GFrameCounter != AcctFrameN)
	{
		FlushFrameLine(static_cast<float>(FApp::GetDeltaTime()));
		AcctFrameN = GFrameCounter;
	}
	AcctGtMs += Ms;
}

void UBRDestructionSubsystem::FlushFrameLine(float DeltaTime)
{
	if (AcctGtMs > 0.0 && BRDestCfg::Get().bLogFrames)
	{
		int32 Queued = 0;
		for (const int32 I : Waiting)
		{
			Queued += Damaged.IsValidIndex(I) ? Damaged[I].Queue.Num() : 0;
		}
		for (const int32 I : JobOrder)
		{
			Queued += Damaged.IsValidIndex(I) && Damaged[I].Job.IsValid() ? 1 : 0;
		}
		UE_LOG(LogBRPipe, Log, TEXT("BRPIPE frame n=%llu dt=%.2f gt=%.3f hits=%d applies=%d applyMs=%.3f bodies=%d debrisMs=%.3f cooks=%d collMs=%.3f queued=%d debrisWaiting=%d"),
		       AcctFrameN, DeltaTime * 1000.0, AcctGtMs, AcctHits, AcctApplies, AcctApplyMs, AcctBodies, AcctDebrisMs, AcctCooks, AcctCollMs, Queued, DebrisQueue.Num());
	}
	AcctGtMs = AcctApplyMs = AcctDebrisMs = AcctCollMs = 0.0;
	AcctHits = AcctApplies = AcctBodies = AcctCooks = 0;
}

// ─── pre-conversion: sources + query trees of the likely targets are built on workers at level load ──────────────────
void UBRDestructionSubsystem::PreconvertTick()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (!Cfg.bPre || !bPrepared)
	{
		return;
	}
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	if (!bPreScanned)
	{
		bPreScanned = true;
		const double T0 = Sec();
		struct FCand
		{
			UStaticMesh* Mesh;
			double DistSq;
			int32 Tris;
		};
		TMap<UStaticMesh*, FCand> Best;
		const double MaxD = Cfg.PreMaxDistM * 100.0;
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			if (It->ActorHasTag(TEXT("BRNoDestruct")) || It->ActorHasTag(TEXT("BRMelon")) || It->ActorHasTag(TEXT("BRExplosive")) || It->ActorHasTag(TEXT("BRLake")))
			{
				continue;
			}
			TInlineComponentArray<UStaticMeshComponent*> Comps(*It);
			for (UStaticMeshComponent* C : Comps)
			{
				UStaticMesh* M = C ? C->GetStaticMesh() : nullptr;
				if (!M || !C->IsVisible() || C->GetCollisionEnabled() == ECollisionEnabled::NoCollision || IsOwnComponent(C))
				{
					continue;
				}
				if (HasGlassSlot(C))
				{
					GlassComps.AddUnique(C);   // the blast's weak outer ring only looks at these
				}
				const FStaticMeshRenderData* RD = M->GetRenderData();
				const int32 Tris = RD && RD->LODResources.Num() > 0 ? RD->LODResources[0].GetNumTriangles() : 0;
				if (Tris <= 0 || Tris > Cfg.PreMaxTris || C->Bounds.SphereRadius > Cfg.MaxRadiusCm)
				{
					continue;
				}
				const double Dd = C->Bounds.GetBox().ComputeSquaredDistanceToPoint(FVector::ZeroVector);
				if (Dd > MaxD * MaxD)
				{
					continue;
				}
				FCand& Cd = Best.FindOrAdd(M, FCand{M, Dd, Tris});
				Cd.DistSq = FMath::Min(Cd.DistSq, Dd);
			}
		}
		TArray<FCand> List;
		Best.GenerateValueArray(List);
		List.Sort([](const FCand& L, const FCand& R) { return L.DistSq < R.DistSq; });
		int32 Total = 0;
		for (const FCand& Cd : List)
		{
			if (PreQueue.Num() >= Cfg.PreMaxMeshes || Total + Cd.Tris > Cfg.PreMaxTotalTris)
			{
				break;
			}
			// skip foliage / soil (never converted)
			bool bKnown = false;
			const EBRDestMat Arch = ClassifyNames(FString(), Cd.Mesh->GetName().ToLower(), bKnown);
			if (bKnown && Cfg.LocalOnly[static_cast<int32>(Arch)])
			{
				continue;
			}
			PreQueue.Add(Cd.Mesh);
			Total += Cd.Tris;
		}
		// first-use costs off the hit path: material params of every library (data registry reads) for every material
		const double W0 = Sec();
		for (const FName Id : BRData::MaterialIds())
		{
			if (const FBRMaterialDef* Def = BRData::FindMaterial(Id))
			{
				BRMeshOps::ResolveParams(Def->Archetype, Id);
				if (Cfg.bStress && Cfg.StressArch[static_cast<int32>(Def->Archetype)])
				{
					CachedParams(GStressParams, GStressParamsV, Def->Archetype, Id, [](EBRDestMat A, FName M) { return BRStress::ResolveParams(A, M); });
				}
				if (Cfg.bPlastic && Cfg.PlasticArch[static_cast<int32>(Def->Archetype)])
				{
					CachedParams(GPlasticParams, GPlasticParamsV, Def->Archetype, Id, [](EBRDestMat A, FName M) { return BRPlastic::ResolveParams(A, M); });
				}
			}
		}
		UE_LOG(LogBRPipe, Log, TEXT("BRPIPE pre-conversion: %d meshes (%d tris) within %.0f m queued for worker builds (scan %.1f ms, params prewarm %.1f ms)"), PreQueue.Num(),
		       Total, Cfg.PreMaxDistM, MsSince(T0), MsSince(W0));
	}
	int32 InFlight = 0;
	for (const TPair<TObjectKey<UStaticMesh>, TSharedPtr<FSource, ESPMode::ThreadSafe>>& S : Sources)
	{
		InFlight += S.Value->bBuilding && S.Value->bPre ? 1 : 0;
	}
	for (int32 K = 0; K < Cfg.PrePerTick && PreQueue.Num() > 0 && InFlight < Cfg.PrePerTick; ++K)
	{
		UStaticMesh* M = PreQueue[0].Get();
		PreQueue.RemoveAt(0);
		if (!M || Sources.Contains(M))
		{
			continue;
		}
		if (FSource* S = GetSource(M, false))
		{
			S->bPre = true;
			InFlight += S->bBuilding ? 1 : 0;
		}
	}
}

// ─── console ─────────────────────────────────────────────────────────────────────────────────────────────────────────
static FAutoConsoleCommandWithWorldAndArgs GBrDestRefChecks(TEXT("br.dest.RefChecks"),
	TEXT("Runs the terminal-ballistics reference checks (BRMeshOps::RunPenetrationReferenceChecks) in this game and logs PASS / FAIL."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld*)
	{
		TArray<FString> Lines;
		const bool bOk = BRMeshOps::RunPenetrationReferenceChecks(Lines);
		int32 Pass = 0, Fail = 0;
		for (const FString& L : Lines)
		{
			(L.StartsWith(TEXT("PASS")) ? Pass : Fail) += 1;
			if (!L.StartsWith(TEXT("PASS")))
			{
				UE_LOG(LogBRPipe, Warning, TEXT("BRPIPE refcheck %s"), *L);
			}
		}
		UE_LOG(LogBRPipe, Display, TEXT("BRPIPE refchecks %s: %d pass, %d fail"), bOk ? TEXT("OK") : TEXT("FAILED"), Pass, Fail);
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrDestFlush(TEXT("br.dest.Flush"), TEXT("Waits until every destruction job is applied (tests)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->FlushPipeline(3.0);
		}
	}));

// br.dest.BenchProxy <mesh name substring> [count]: where the game-thread cost of a new replacement goes (SetMesh /
// register hidden / proxy / proxy without ray tracing), on copies of a cached source.
static FAutoConsoleCommandWithWorldAndArgs GBrDestBenchProxy(TEXT("br.dest.BenchProxy"), TEXT("br.dest.BenchProxy <mesh substring> [count]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (D && A.Num() >= 1)
		{
			D->BenchProxy(A[0], A.Num() > 1 ? FCString::Atoi(*A[1]) : 5);
		}
	}));

void UBRDestructionSubsystem::BenchProxy(const FString& Key, int32 Count)
{
	UWorld* W = GetWorld();
	const FDynamicMesh3* Src = nullptr;
	FString Name;
	for (const TPair<TObjectKey<UStaticMesh>, TSharedPtr<FSource, ESPMode::ThreadSafe>>& S : Sources)
	{
		UStaticMesh* M = S.Key.ResolveObjectPtr();
		if (M && S.Value->bReady && M->GetName().ToLower().Contains(Key.ToLower()))
		{
			Src = S.Value->Mesh.Get();
			Name = M->GetName();
			break;
		}
	}
	if (!Src || !W)
	{
		UE_LOG(LogBRPipe, Warning, TEXT("BRPIPE benchproxy: no ready source matching %s"), *Key);
		return;
	}
	UMaterialInterface* Mat = UMaterial::GetDefaultMaterial(MD_Surface);
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		double SumSet = 0, SumReg = 0, SumProxy = 0, SumColl = 0;
		for (int32 I = 0; I < Count; ++I)
		{
			FDynamicMesh3 Copy = *Src;
			const double T0 = Sec();
			UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(GetHost(), NAME_None, RF_Transient);
			C->SetMobility(EComponentMobility::Movable);
			C->bDeferCollisionUpdates = true;
			C->bUseAsyncCooking = true;
			C->bEnableComplexCollision = true;
			C->CollisionType = CTF_UseComplexAsSimple;
			C->SetEnableRaytracing(Pass == 0);
			C->SetMesh(MoveTemp(Copy));
			C->SetTangentsType(EDynamicMeshComponentTangentsMode::ExternallyProvided);
			TArray<UMaterialInterface*> Mats;
			const int32 NM = Src->HasAttributes() && Src->Attributes()->HasMaterialID() ? 2 : 1;
			for (int32 K = 0; K < NM; ++K)
			{
				Mats.Add(Mat);
			}
			C->ConfigureMaterialSet(Mats);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetVisibility(false);
			C->SetWorldLocation(FVector(0, 0, -50000.0));
			BRDestPipe::SetupDrawPath(C, false);   // LEAD wave 3: measure what the game creates (br.dest.StaticDraw)
			const double T1 = Sec();
			C->RegisterComponent();
			const double T2 = Sec();
			C->SetVisibility(true);
			C->DoDeferredRenderUpdates_Concurrent();
			const double T3 = Sec();
			C->UpdateCollision(false);   // async cook request (gather on the game thread)
			const double T4 = Sec();
			SumSet += (T1 - T0) * 1000.0;
			SumReg += (T2 - T1) * 1000.0;
			SumProxy += (T3 - T2) * 1000.0;
			SumColl += (T4 - T3) * 1000.0;
			C->DestroyComponent();
		}
		UE_LOG(LogBRPipe, Log, TEXT("BRPIPE benchproxy %s (%d tris, raytracing %d): setmesh %.2f register(hidden) %.2f proxy %.2f cookreq %.2f ms (mean of %d)"), *Name,
		       Src->TriangleCount(), Pass == 0 ? 1 : 0, SumSet / Count, SumReg / Count, SumProxy / Count, SumColl / Count, Count);
	}
}
