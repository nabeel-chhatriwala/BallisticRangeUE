// WAVE 3 round 2 (MATS): granular fracture of concrete / cinder block / brick / stone pieces. QA's realism review (W3_rec_cinder,
// reference Broken_Cinder_Block): our pieces were sharp, dark tetrahedral wedges; real CMU / concrete breaks into blocky,
// granular chunks whose fracture faces are rough at the aggregate scale and whose edges crumble (the cement paste between
// the aggregate fails first, so corners round off and grit falls away - see e.g. the aggregate-interlock / fracture-surface
// roughness of concrete: fracture surfaces have a roughness of the order of the maximum aggregate size).
// What GranulatePieces does to every new piece (fracture faces = the interior material):
//   1. refines the fracture faces to ~ a fifth of the piece size (so they can bend),
//   2. relaxes them (two light Laplacian passes): sharp cut edges and corners round off - the crumbly look,
//   3. adds an aggregate-scale bump field (fbm, amplitude ~ 0.25 x dmg.aggregateCm), then restores the piece volume
//      (the relaxation shrinks it slightly) so the mass the pipeline computes stays right.
// Original outer faces keep their shape (only their rim vertices move with the rounding). Worker-thread safe.
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	static void GranRound(FDynamicMesh3& M, int32 Interior, const FMaterialParams& Prm, const FNoise& Noise, int32 MaxSplits)
	{
		FAxisAlignedBox3d Bx = Bounds(M);
		const FVector3d Ext = Bx.Max - Bx.Min;
		const double MinExt = FMath::Min3(Ext.X, Ext.Y, Ext.Z), Size = FMath::Max(Ext.GetMax(), 0.1);
		if (M.TriangleCount() < 4 || M.TriangleCount() > 6000 || MinExt < 0.6) return;
		FVector3d Ctr0;
		const double Vol0 = Volume(M, &Ctr0);
		// 1) refine the fracture faces
		TSet<int32> Frac;
		for (int32 T : M.TriangleIndicesItr()) if (TriMaterial(M, T) == Interior) Frac.Add(T);
		if (Frac.Num() == 0) return;
		const double H = FMath::Clamp(0.2 * Size, 0.45, 3.0);
		int32 Splits = 0;
		for (int32 Pass = 0; Pass < 5 && Splits < MaxSplits; ++Pass)
		{
			TArray<int32> Long;
			for (int32 T : Frac)
			{
				if (!M.IsTriangle(T)) continue;
				const FIndex3i E = M.GetTriEdges(T);
				for (int32 K = 0; K < 3; ++K)
				{
					FVector3d A, B;
					M.GetEdgeV(E[K], A, B);
					if (FVector3d::DistSquared(A, B) > H * H) Long.AddUnique(E[K]);
				}
			}
			if (Long.Num() == 0) break;
			for (int32 E : Long)
			{
				if (!M.IsEdge(E) || Splits >= MaxSplits) continue;
				FVector3d A, B;
				M.GetEdgeV(E, A, B);
				if (FVector3d::DistSquared(A, B) <= H * H) continue;
				const FIndex2i Tr = M.GetEdgeT(E);
				DynamicMeshInfo::FEdgeSplitInfo Info;
				if (M.SplitEdge(E, Info, 0.5) != EMeshResult::Ok) continue;
				++Splits;
				if (Frac.Contains(Tr.A)) Frac.Add(Info.NewTriangles.A);
				if (Tr.B >= 0 && Frac.Contains(Tr.B)) Frac.Add(Info.NewTriangles.B);
			}
		}
		TArray<int32> FracArr = Frac.Array();
		TArray<int32> Verts;
		TriVerts(M, FracArr, Verts);
		if (Verts.Num() == 0) return;
		// 2) round: light Laplacian relaxation of the fracture-face vertices (thin pieces relax less)
		const double Lam = MinExt < 3.0 * H ? 0.18 : 0.32;
		for (int32 It = 0; It < 2; ++It)
		{
			TArray<FVector3d> NewP;
			NewP.SetNumUninitialized(Verts.Num());
			for (int32 I = 0; I < Verts.Num(); ++I)
			{
				const int32 V = Verts[I];
				const FVector3d P = M.GetVertex(V);
				FVector3d Avg = FVector3d::Zero();
				int32 Cnt = 0;
				for (int32 Nb : M.VtxVerticesItr(V)) { Avg += M.GetVertex(Nb); ++Cnt; }
				NewP[I] = Cnt > 0 ? FMath::Lerp(P, Avg / Cnt, Lam) : P;
			}
			for (int32 I = 0; I < Verts.Num(); ++I) M.SetVertex(Verts[I], NewP[I]);
		}
		// 3) aggregate bumps along the (area-weighted) vertex normal
		const double Amp = FMath::Clamp(0.25 * Prm.AggregateCm, 0.05, 0.12 * MinExt);
		const double Cell = FMath::Max(Prm.AggregateCm * 1.2, 0.4);
		for (int32 V : Verts)
		{
			FVector3d Nv = FVector3d::Zero();
			M.EnumerateVertexTriangles(V, [&](int32 T) { double A; Nv += TriNormalArea(M, T, A) * A; });
			Nv = Nv.GetSafeNormal();
			if (Nv.SquaredLength() < 0.5) continue;
			const FVector3d P = M.GetVertex(V);
			M.SetVertex(V, P + Nv * (Amp * Noise.Fbm3(P / Cell, 2)));
		}
		// keep the mass: scale back to the original volume about the centroid
		FVector3d Ctr1;
		const double Vol1 = Volume(M, &Ctr1);
		if (Vol0 > 1e-3 && Vol1 > 1e-3)
		{
			const double S = FMath::Clamp(FMath::Pow(Vol0 / Vol1, 1.0 / 3.0), 0.9, 1.15);
			if (FMath::Abs(S - 1.0) > 1e-3)
				for (int32 V : M.VertexIndicesItr()) M.SetVertex(V, Ctr1 + (M.GetVertex(V) - Ctr1) * S);
		}
		TArray<int32> Touch;
		VertTris(M, Verts, Touch);
		RecomputeNormals(M, Touch);
	}

	void GranulatePieces(FCtx& C, int32 First)
	{
		for (int32 K = FMath::Max(0, First); K < C.Pieces.Num(); ++K)
		{
			if (C.ElapsedMs() > 26.0) break;   // budget: later pieces keep their planar faces
			const FNoise Noise(uint32(C.Rng.GetCurrentSeed()) * 2654435761u + uint32(K) * 97u + 5u);
			GranRound(*C.Pieces[K], C.Interior, C.Prm, Noise, 260);
		}
	}
}
}
