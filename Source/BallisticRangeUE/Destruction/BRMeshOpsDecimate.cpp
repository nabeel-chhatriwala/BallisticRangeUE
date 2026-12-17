// WAVE 3 (MATS): BRMeshOps::Decimate, declared by LEAD in BRMeshOps.h. Replaces the old per-object triangle cap ("mesh
// unchanged" after N triangles): an object that has accumulated many damage triangles is simplified instead, so it keeps
// changing under fire forever.
//
// Method: Garland-Heckbert quadric simplification with attribute (normal) quadrics, UE::Geometry::FAttrMeshSimplification,
// set up like Epic's GeometryScript SimplifyMesh (GeometryScriptingCore/Private/MeshSimplifyFunctions.cpp, DoSimplifyMesh):
//  - Attributes()->SplitAllBowties() first, edge-flip tolerance 1e-5;
//  - FMeshConstraintsUtil::ConstrainAllBoundariesAndSeams: mesh boundaries and material boundaries NoFlip (collapses along
//    the boundary only, bPreserveBoundaryShape keeps boundary vertices on the boundary, and FDynamicMesh3::CollapseEdge
//    refuses hole-closing collapses - holes stay holes), UV / normal / tangent / colour seams may COLLAPSE along the seam
//    but never split or smooth (seam quadrics weight 256 keep them in place), seam-end edges never collapse (colour seam
//    ends added here: the util only checks UV + normal layers);
//  - MaxResultTriangleCount = P.MaxTris: a hard ceiling that overrides every stopping criterion.
//  - Vertices within LockRadiusCm of any LockPoint are FullyConstrained (never collapsed, never moved): fresh damage keeps
//    its detail; collapses toward them from outside are allowed (the locked vertex stays where it is).
// After the collapse pass the tangent frame of every overlay element of a KEPT vertex is re-orthonormalised (the overlays
// lerp element values on collapse - non-unit normals / tangents); untouched elements keep the source's MikkT frame
// (the pipeline builds meshes with externally provided tangents, BRDestructionSubsystem_Mesh.cpp BuildFromRenderData).
// The "BRHitLog" attached attribute (BRMeshOpsLocal.cpp) is position-based and survives collapses untouched.
// The mesh is NOT compacted: vertex / triangle ids of untouched elements stay valid (freed ids are reused by later edits).
//
// Pure geometry, worker-thread safe: no UObject, no registry, no logging.
#include "Destruction/BRMeshOps.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicMeshOverlay.h"
#include "MeshSimplification.h"
#include "MeshConstraints.h"
#include "MeshConstraintsUtil.h"
#include "ProjectionTargets.h"
#include "DynamicMesh/DynamicMeshAABBTree3.h"
#include "Util/ProgressCancel.h"
#include "HAL/PlatformTime.h"

namespace BRMeshOpsDecimateImpl
{
	using namespace UE::Geometry;

	/** Simplifier that remembers which vertices survived a collapse (their overlay values were lerped). BaseT =
	 *  FAttrMeshSimplification (normal-attribute quadrics, default) or FQEMSimplification (plain quadrics, faster). */
	template<typename BaseT>
	class TBRSimplifier : public BaseT
	{
	public:
		explicit TBRSimplifier(FDynamicMesh3* M) : BaseT(M) {}
		TBitArray<> Kept;
	protected:
		virtual void OnEdgeCollapse(int EdgeID, int VKeep, int VRemove, const FDynamicMesh3::FEdgeCollapseInfo& Info) override
		{
			if (VKeep >= 0)
			{
				if (VKeep >= Kept.Num()) Kept.Add(false, VKeep + 1 - Kept.Num());
				Kept[VKeep] = true;
			}
		}
	};

	/** Re-orthonormalises the normal / tangent / bitangent elements used at the corners of V (Gram-Schmidt, sign of the
	 *  bitangent kept). Elements are shared across corners: accumulate the normal per tangent element first. */
	static void FixFrame(FDynamicMesh3& M, int32 V, TMap<int32, FVector3d>& NAccT, TMap<int32, FVector3d>& NAccB)
	{
		FDynamicMeshAttributeSet* A = M.Attributes();
		FDynamicMeshNormalOverlay* N0 = A->PrimaryNormals();
		if (!N0) return;
		FDynamicMeshNormalOverlay* T1 = A->NumNormalLayers() > 1 ? A->GetNormalLayer(1) : nullptr;
		FDynamicMeshNormalOverlay* B2 = A->NumNormalLayers() > 2 ? A->GetNormalLayer(2) : nullptr;
		NAccT.Reset();
		NAccB.Reset();
		TArray<int32, TInlineAllocator<16>> NormElems;
		M.EnumerateVertexTriangles(V, [&](int32 T)
		{
			if (!N0->IsSetTriangle(T)) return;
			const FIndex3i Tv = M.GetTriangle(T);
			const int32 K = Tv.A == V ? 0 : (Tv.B == V ? 1 : 2);
			const int32 En = N0->GetTriangle(T)[K];
			NormElems.AddUnique(En);
			FVector3d Nv = FVector3d(N0->GetElement(En));
			if (Nv.SquaredLength() < 1e-12) Nv = M.GetTriNormal(T);
			if (T1 && T1->IsSetTriangle(T)) NAccT.FindOrAdd(T1->GetTriangle(T)[K], FVector3d::Zero()) += Nv;
			if (B2 && B2->IsSetTriangle(T)) NAccB.FindOrAdd(B2->GetTriangle(T)[K], FVector3d::Zero()) += Nv;
		});
		// normals: renormalise (lerped values on split elements are shorter than 1)
		for (int32 En : NormElems)
		{
			FVector3f Nv = N0->GetElement(En);
			if (Nv.Normalize()) N0->SetElement(En, Nv);
		}
		if (T1)
		{
			for (const TPair<int32, FVector3d>& KV : NAccT)
			{
				const FVector3d Nn = KV.Value.GetSafeNormal();
				if (Nn.SquaredLength() < 0.5) continue;
				const FVector3d T = FVector3d(T1->GetElement(KV.Key));
				FVector3d To = (T - Nn * T.Dot(Nn)).GetSafeNormal();
				if (To.SquaredLength() < 0.5)
				{
					const FVector3d Ax = FMath::Abs(Nn.Z) < 0.9 ? FVector3d::UnitZ() : FVector3d::UnitX();
					To = Nn.Cross(Ax).GetSafeNormal();
				}
				T1->SetElement(KV.Key, FVector3f(To));
			}
		}
		if (B2)
		{
			for (const TPair<int32, FVector3d>& KV : NAccB)
			{
				const FVector3d Nn = KV.Value.GetSafeNormal();
				if (Nn.SquaredLength() < 0.5) continue;
				const FVector3d B = FVector3d(B2->GetElement(KV.Key));
				FVector3d Bo = (B - Nn * B.Dot(Nn)).GetSafeNormal();
				if (Bo.SquaredLength() < 0.5) continue;   // degenerate: keep (rendering normalises)
				B2->SetElement(KV.Key, FVector3f(Bo));
			}
			// bitangent orthogonal to the tangent of the same corner (keeps the handedness sign of the source)
			M.EnumerateVertexTriangles(V, [&](int32 T)
			{
				if (!T1 || !T1->IsSetTriangle(T) || !B2->IsSetTriangle(T) || !N0->IsSetTriangle(T)) return;
				const FIndex3i Tv = M.GetTriangle(T);
				const int32 K = Tv.A == V ? 0 : (Tv.B == V ? 1 : 2);
				const int32 Eb = B2->GetTriangle(T)[K];
				const FVector3d Nn = FVector3d(N0->GetElement(N0->GetTriangle(T)[K])).GetSafeNormal();
				const FVector3d Tt = FVector3d(T1->GetElement(T1->GetTriangle(T)[K])).GetSafeNormal();
				const FVector3d B = FVector3d(B2->GetElement(Eb));
				const FVector3d C = Nn.Cross(Tt);
				if (C.SquaredLength() < 0.25) return;
				const double Sgn = B.Dot(C) < 0 ? -1.0 : 1.0;
				const FVector3d Bo = (B - Tt * B.Dot(Tt) - Nn * B.Dot(Nn)).GetSafeNormal();
				B2->SetElement(Eb, FVector3f(Bo.SquaredLength() > 0.5 ? Bo : C.GetSafeNormal() * Sgn));
			});
		}
	}
}

bool BRMeshOps::Decimate(UE::Geometry::FDynamicMesh3& Mesh, const FDecimateParams& P)
{
	return DecimateWith(Mesh, P, DecimateDefaultFlags, -1.0);
}

namespace BRMeshOpsDecimateImpl
{
static thread_local BRMeshOps::FDecimateStats GDecStats;

/** The constraint set both passes use: boundaries / material boundaries NoFlip, seams collapse-only, colour seam ends
 *  fixed, vertices near the lock points fully constrained. */
static void BuildConstraints(const UE::Geometry::FDynamicMesh3& Mesh, const BRMeshOps::FDecimateParams& P, UE::Geometry::FMeshConstraints& C)
{
	using namespace UE::Geometry;
	FMeshConstraintsUtil::ConstrainAllBoundariesAndSeams(C, Mesh, EEdgeRefineFlags::NoFlip, EEdgeRefineFlags::NoConstraint, EEdgeRefineFlags::NoFlip,
		/*bAllowSeamSplits*/ false, /*bAllowSeamSmoothing*/ false, /*bAllowSeamCollapse*/ true, /*bParallel*/ false);
	// colour seam ends: the overlay cannot collapse them sensibly (DynamicMeshOverlay.cpp OnCollapseEdge) and the util only
	// protects UV / normal seam ends
	if (Mesh.HasAttributes() && Mesh.Attributes()->HasPrimaryColors())
	{
		const FDynamicMeshColorOverlay* Col = Mesh.Attributes()->PrimaryColors();
		for (int32 E : Mesh.EdgeIndicesItr())
		{
			if (Col->IsSeamEndEdge(E))
			{
				FEdgeConstraint Ec = C.GetEdgeConstraint(E);
				Ec.RefineFlags = EEdgeRefineFlags(int(Ec.RefineFlags) | int(EEdgeRefineFlags::NoCollapse) | int(EEdgeRefineFlags::NoFlip));
				C.SetOrUpdateEdgeConstraint(E, Ec);
			}
		}
	}
	// fresh damage: lock every vertex near a lock point
	if (P.LockPoints.Num() > 0 && P.LockRadiusCm > 0.0)
	{
		const double R2 = P.LockRadiusCm * P.LockRadiusCm;
		FAxisAlignedBox3d LockBox = FAxisAlignedBox3d::Empty();
		for (const FVector3d& L : P.LockPoints) LockBox.Contain(L);
		LockBox.Expand(P.LockRadiusCm);
		for (int32 V : Mesh.VertexIndicesItr())
		{
			const FVector3d X = Mesh.GetVertex(V);
			if (!LockBox.Contains(X)) continue;
			for (const FVector3d& L : P.LockPoints)
			{
				if (FVector3d::DistSquared(X, L) <= R2)
				{
					C.SetOrUpdateVertexConstraint(V, FVertexConstraint::FullyConstrained());
					break;
				}
			}
		}
	}
}

template<typename SimpT>
static void SetupSimplifier(TBRSimplifier<SimpT>& S, const UE::Geometry::FDynamicMesh3& Mesh, FProgressCancel* Cancel)
{
	using namespace UE::Geometry;
	S.ProjectionMode = FMeshRefinerBase::ETargetProjectionMode::NoProjection;
	S.DEBUG_CHECK_LEVEL = 0;
	S.bAllowSeamCollapse = true;
	S.bPreserveBoundaryShape = true;
	S.SetEdgeFlipTolerance(1.e-5);
	S.Kept.Init(false, Mesh.MaxVertexID());
	// the simplifier re-derives constraints for edges touched by a collapse from these three flags: keep them identical
	// to BuildConstraints
	S.MeshBoundaryConstraint = EEdgeRefineFlags::NoFlip;
	S.GroupBoundaryConstraint = EEdgeRefineFlags::NoConstraint;
	S.MaterialBoundaryConstraint = EEdgeRefineFlags::NoFlip;
	S.Progress = Cancel;
}

static void MergeKept(TBitArray<>& Into, const TBitArray<>& From)
{
	if (Into.Num() < From.Num()) Into.Add(false, From.Num() - Into.Num());
	for (TConstSetBitIterator<> It(From); It; ++It) Into[It.GetIndex()] = true;
}

template<typename SimpT>
static bool DoDecimate(UE::Geometry::FDynamicMesh3& Mesh, const BRMeshOps::FDecimateParams& P, int32 Flags, double BudgetMs)
{
	using namespace UE::Geometry;
	using FBRSimplifier = TBRSimplifier<SimpT>;
	const double TStart = FPlatformTime::Seconds();
	GDecStats = BRMeshOps::FDecimateStats();

	const int32 T0 = Mesh.TriangleCount();
	int32 Target = P.TargetTris > 0 ? P.TargetTris : P.MaxTris;
	if (P.MaxTris > 0) Target = FMath::Min(Target, P.MaxTris);
	if (Target <= 0 || T0 <= Target || T0 < 8) return false;
	Target = FMath::Max(Target, 4);

	if (Mesh.HasAttributes())
	{
		Mesh.Attributes()->SplitAllBowties(false);   // seam collapses need bowtie-free overlays
	}
	// worker time budget: a pass stops early (valid mesh, fewer collapses); the next call continues
	FProgressCancel Cancel;
	FProgressCancel* CancelPtr = nullptr;
	if (BudgetMs > 0.0)
	{
		Cancel.CancelF = [TStart, BudgetMs]() { return (FPlatformTime::Seconds() - TStart) * 1000.0 > BudgetMs; };
		CancelPtr = &Cancel;
	}
	TBitArray<> Kept;
	Kept.Init(false, Mesh.MaxVertexID());
	double TSetup = FPlatformTime::Seconds();

	// 1) shape-preserving pass (flag 64): collapse every vertex whose one-ring is planar / a straight crease to a neighbour
	//    (positions and attribute values of the kept vertices stay exactly as they were). The damage bloat is mostly
	//    graded refinement on flat faces: this removes it at a fraction of the quadric pass' cost. Plain-QEM simplifier
	//    (its UpdateVertexAttributes is a no-op; the attribute one reads edge quadrics this pass never builds).
	if (Flags & 64)
	{
		// stops at the target too (it would otherwise collapse every planar vertex, building slow high-valence fans)
		FProgressCancel PlanarCancel;
		const int32 PlanarTarget = Target;
		PlanarCancel.CancelF = [&Mesh, PlanarTarget, TStart, BudgetMs]()
		{
			return Mesh.TriangleCount() <= PlanarTarget || (BudgetMs > 0.0 && (FPlatformTime::Seconds() - TStart) * 1000.0 > BudgetMs);
		};
		TBRSimplifier<FQEMSimplification> Sp(&Mesh);
		SetupSimplifier(Sp, Mesh, &PlanarCancel);
		FMeshConstraints Cp;
		BuildConstraints(Mesh, P, Cp);
		Sp.SetExternalConstraints(MoveTemp(Cp));
		GDecStats.SetupMs += (FPlatformTime::Seconds() - TSetup) * 1000.0;
		const double Tp = FPlatformTime::Seconds();
		Sp.SimplifyToMinimalPlanar((Flags & 128) ? 2.0 : 0.5);
		GDecStats.PlanarMs = (FPlatformTime::Seconds() - Tp) * 1000.0;
		GDecStats.TrisAfterPlanar = Mesh.TriangleCount();
		MergeKept(Kept, Sp.Kept);
		TSetup = FPlatformTime::Seconds();
	}

	// 2) quadric pass down to the target (skipped when the planar pass already got there)
	double TSimp = FPlatformTime::Seconds();
	if (Mesh.TriangleCount() > Target && !Cancel.Cancelled())
	{
		FBRSimplifier S(&Mesh);
		SetupSimplifier(S, Mesh, CancelPtr);
		S.bRetainQuadricMemory = (Flags & 2) != 0;
		// flat regions leave the quadric error under-determined (all zero): without a regulariser the collapses pile up
		// into high-valence fans whose neighbourhood updates get very slow (42 s for a flat 62k sheet). Position
		// regulariser ~ shortest-edge-first there.
		switch ((Flags >> 2) & 3)
		{
		case 1: S.RegularizeWeight = 0.01; S.RegularizeMethod = ERegularizeSimplificationMethod::Position; break;
		case 2: S.RegularizeWeight = 0.1; S.RegularizeMethod = ERegularizeSimplificationMethod::Position; break;
		case 3: S.RegularizeWeight = 0.1; S.RegularizeMethod = ERegularizeSimplificationMethod::NormalLine; break;
		default: break;
		}
		S.bPreventTinyTriangles = (Flags & 16) != 0;
		if (Flags & 32) S.CollapseMode = decltype(S.CollapseMode)::MinimalExistingVertexError;
		S.MaxResultTriangleCount = P.MaxTris;
		FMeshConstraints C;
		BuildConstraints(Mesh, P, C);
		S.SetExternalConstraints(MoveTemp(C));
		// W12 DEST (flag 256): shape envelope. Collapses along a curved hard edge (a drum's rim) turned a circle into a
		// pentagon / wedge: every collapse below MaxTris must keep the new vertex, the new edge midpoints and the changed
		// triangle centres within MaxErrorCm of the input surface (UE's PredictedPointToProjectionTarget check; above
		// MaxTris the simplifier ignores the envelope, so the cap still holds).
		TUniquePtr<FDynamicMesh3> EnvMesh;
		TUniquePtr<FDynamicMeshAABBTree3> EnvTree;
		TUniquePtr<FMeshProjectionTarget> EnvTarget;
		if ((Flags & 256) && P.MaxErrorCm > 0.0)
		{
			EnvMesh = MakeUnique<FDynamicMesh3>();
			EnvMesh->Copy(Mesh, false, false, false, false);   // positions + triangles only
			EnvTree = MakeUnique<FDynamicMeshAABBTree3>(EnvMesh.Get(), true);
			EnvTarget = MakeUnique<FMeshProjectionTarget>(EnvMesh.Get(), EnvTree.Get());
			S.SetProjectionTarget(EnvTarget.Get());
			S.ProjectionMode = FMeshRefinerBase::ETargetProjectionMode::NoProjection;   // measure only, never move vertices onto it
			S.GeometricErrorConstraint = decltype(S.GeometricErrorConstraint)::PredictedPointToProjectionTarget;
			S.GeometricErrorTolerance = P.MaxErrorCm;
			// the envelope guards the silhouette features (seams, hard edges, open / material boundaries); an interior
			// collapse is left to the quadrics (scale 0 = always passes, no projection queries: half the cost)
			S.CustomGeometricErrorScaleF = [](const FDynamicMesh3& M, int VA, int VB) -> double
			{
				const FDynamicMeshAttributeSet* At = M.Attributes();
				const bool bA = M.IsBoundaryVertex(VA) || (At && At->IsSeamVertex(VA, true));
				const bool bB = M.IsBoundaryVertex(VB) || (At && At->IsSeamVertex(VB, true));
				return (bA || bB) ? 1.0 : 0.0;
			};
		}
		const double TQ = FPlatformTime::Seconds();
		GDecStats.SetupMs += (TQ - TSetup) * 1000.0;
		S.SimplifyToTriangleCount(Target);
		TSimp = FPlatformTime::Seconds();
		GDecStats.SimplifyMs = (TSimp - TQ) * 1000.0;
		MergeKept(Kept, S.Kept);
	}
	GDecStats.bBudgetHit = BudgetMs > 0.0 && Cancel.Cancelled();

	const bool bChanged = Mesh.TriangleCount() < T0;
	if (bChanged && Mesh.HasAttributes() && Mesh.Attributes()->PrimaryNormals())
	{
		TMap<int32, FVector3d> NAccT, NAccB;
		for (TConstSetBitIterator<> It(Kept); It; ++It)
		{
			const int32 V = It.GetIndex();
			if (Mesh.IsVertex(V)) { FixFrame(Mesh, V, NAccT, NAccB); ++GDecStats.KeptVerts; }
		}
	}
	GDecStats.FixMs = (FPlatformTime::Seconds() - TSimp) * 1000.0;
	GDecStats.TrisBefore = T0;
	GDecStats.TrisAfter = Mesh.TriangleCount();
	return bChanged;
}
}

BRMeshOps::FDecimateStats BRMeshOps::LastDecimateStats()
{
	return BRMeshOpsDecimateImpl::GDecStats;
}

bool BRMeshOps::DecimateWith(UE::Geometry::FDynamicMesh3& Mesh, const FDecimateParams& P, int32 Flags, double BudgetMs)
{
	using namespace BRMeshOpsDecimateImpl;
	if (BudgetMs < 0.0) BudgetMs = DecimateDefaultBudgetMs;
	return (Flags & 1) ? DoDecimate<UE::Geometry::FQEMSimplification>(Mesh, P, Flags, BudgetMs)
	                   : DoDecimate<UE::Geometry::FAttrMeshSimplification>(Mesh, P, Flags, BudgetMs);
}
