// Local geometry toolkit for BRMeshOps (agent OPS). See BRMeshOpsLocal.h.
#include "Destruction/BRMeshOpsLocal.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicMeshOverlay.h"
#include "DynamicMesh/DynamicAttribute.h"
#include "DynamicMeshEditor.h"
#include "DynamicSubmesh3.h"
#include "Operations/MeshPlaneCut.h"
#include "ConstrainedDelaunay2.h"
#include "CompGeom/ConvexHull3.h"
#include "Curve/GeneralPolygon2.h"
#include "Algo/Reverse.h"

namespace BRMeshOps
{
namespace Local
{
	using namespace UE::Geometry;

	// ───────────────────────────── noise ─────────────────────────────
	static inline uint32 HashU(uint32 S, int32 X, int32 Y, int32 Z)
	{
		uint32 H = S ^ (uint32(X) * 0x8DA6B343u) ^ (uint32(Y) * 0xD8163841u) ^ (uint32(Z) * 0xCB1AB31Fu);
		H ^= H >> 16; H *= 0x7FEB352Du; H ^= H >> 15; H *= 0x846CA68Bu; H ^= H >> 16;
		return H;
	}
	double FNoise::Hash01(int32 X, int32 Y, int32 Z) const { return double(HashU(Seed, X, Y, Z)) / 4294967295.0; }
	double FNoise::Value3(const FVector3d& P) const
	{
		const double Fx = FMath::Floor(P.X), Fy = FMath::Floor(P.Y), Fz = FMath::Floor(P.Z);
		const int32 X = int32(Fx), Y = int32(Fy), Z = int32(Fz);
		auto Q = [](double T) { return T * T * T * (T * (T * 6.0 - 15.0) + 10.0); };
		const double U = Q(P.X - Fx), V = Q(P.Y - Fy), W = Q(P.Z - Fz);
		auto H = [&](int32 I, int32 J, int32 K) { return Hash01(X + I, Y + J, Z + K) * 2.0 - 1.0; };
		const double X00 = FMath::Lerp(H(0, 0, 0), H(1, 0, 0), U), X10 = FMath::Lerp(H(0, 1, 0), H(1, 1, 0), U);
		const double X01 = FMath::Lerp(H(0, 0, 1), H(1, 0, 1), U), X11 = FMath::Lerp(H(0, 1, 1), H(1, 1, 1), U);
		return FMath::Lerp(FMath::Lerp(X00, X10, V), FMath::Lerp(X01, X11, V), W);
	}
	double FNoise::Fbm3(const FVector3d& P, int32 Octaves) const
	{
		double Sum = 0, Amp = 1, Norm = 0;
		FVector3d Q = P;
		for (int32 I = 0; I < Octaves; ++I)
		{
			Sum += Amp * Value3(Q + FVector3d(17.3 * I, 5.1 * I, 11.7 * I));
			Norm += Amp; Amp *= 0.5; Q *= 2.03;
		}
		return Sum / FMath::Max(Norm, 1e-9);
	}
	double FNoise::Ang(double Theta, double Freq, double Salt) const
	{
		return Fbm3(FVector3d(FMath::Cos(Theta) * Freq, FMath::Sin(Theta) * Freq, Salt * 3.7 + 0.5), 2);
	}

	// ───────────────────────────── frame ─────────────────────────────
	void FFrame::Init(const FVector3d& Origin, const FVector3d& Normal, const FVector3d& Hint)
	{
		O = Origin;
		N = Normal.GetSafeNormal();
		if (N.SquaredLength() < 0.5) N = FVector3d::UnitZ();
		FVector3d T = Hint - N * Hint.Dot(N);
		if (T.SquaredLength() < 1e-8)
		{
			const FVector3d Ax = FMath::Abs(N.X) < 0.6 ? FVector3d::UnitX() : (FMath::Abs(N.Y) < 0.6 ? FVector3d::UnitY() : FVector3d::UnitZ());
			T = Ax - N * Ax.Dot(N);
		}
		T1 = T.GetSafeNormal();
		T2 = N.Cross(T1);
	}

	// ───────────────────────────── geometry helpers ─────────────────────────────
	double PointSegDistSq(const FVector3d& P, const FVector3d& A, const FVector3d& B, double* OutT)
	{
		const FVector3d AB = B - A;
		const double L2 = AB.SquaredLength();
		double T = L2 > 1e-18 ? FMath::Clamp((P - A).Dot(AB) / L2, 0.0, 1.0) : 0.0;
		if (OutT) *OutT = T;
		return (A + AB * T - P).SquaredLength();
	}

	double SegSegDistSq(const FVector3d& P1, const FVector3d& Q1, const FVector3d& P2, const FVector3d& Q2)
	{
		// Ericson, Real-Time Collision Detection 5.1.9
		const FVector3d D1 = Q1 - P1, D2 = Q2 - P2, R = P1 - P2;
		const double A = D1.SquaredLength(), E = D2.SquaredLength(), F = D2.Dot(R);
		double S, T;
		if (A <= 1e-18 && E <= 1e-18) return R.SquaredLength();
		if (A <= 1e-18) { S = 0; T = FMath::Clamp(F / E, 0.0, 1.0); }
		else
		{
			const double C = D1.Dot(R);
			if (E <= 1e-18) { T = 0; S = FMath::Clamp(-C / A, 0.0, 1.0); }
			else
			{
				const double B = D1.Dot(D2), Den = A * E - B * B;
				S = Den > 1e-18 ? FMath::Clamp((B * F - C * E) / Den, 0.0, 1.0) : 0.0;
				T = (B * S + F) / E;
				if (T < 0) { T = 0; S = FMath::Clamp(-C / A, 0.0, 1.0); }
				else if (T > 1) { T = 1; S = FMath::Clamp((B - C) / A, 0.0, 1.0); }
			}
		}
		return ((P1 + D1 * S) - (P2 + D2 * T)).SquaredLength();
	}

	double PointTriDistSq(const FVector3d& P, const FVector3d& A, const FVector3d& B, const FVector3d& C, FVector3d* OutClosest)
	{
		// Ericson 5.1.5
		const FVector3d AB = B - A, AC = C - A, AP = P - A;
		FVector3d Res;
		const double D1 = AB.Dot(AP), D2 = AC.Dot(AP);
		if (D1 <= 0 && D2 <= 0) Res = A;
		else
		{
			const FVector3d BP = P - B;
			const double D3 = AB.Dot(BP), D4 = AC.Dot(BP);
			if (D3 >= 0 && D4 <= D3) Res = B;
			else
			{
				const double VC = D1 * D4 - D3 * D2;
				if (VC <= 0 && D1 >= 0 && D3 <= 0) Res = A + AB * (D1 / (D1 - D3));
				else
				{
					const FVector3d CP = P - C;
					const double D5 = AB.Dot(CP), D6 = AC.Dot(CP);
					if (D6 >= 0 && D5 <= D6) Res = C;
					else
					{
						const double VB = D5 * D2 - D1 * D6;
						if (VB <= 0 && D2 >= 0 && D6 <= 0) Res = A + AC * (D2 / (D2 - D6));
						else
						{
							const double VA = D3 * D6 - D5 * D4;
							if (VA <= 0 && (D4 - D3) >= 0 && (D5 - D6) >= 0) Res = B + (C - B) * ((D4 - D3) / ((D4 - D3) + (D5 - D6)));
							else
							{
								const double Den = 1.0 / FMath::Max(VA + VB + VC, 1e-30);
								Res = A + AB * (VB * Den) + AC * (VC * Den);
							}
						}
					}
				}
			}
		}
		if (OutClosest) *OutClosest = Res;
		return (Res - P).SquaredLength();
	}

	bool RayTri(const FVector3d& O, const FVector3d& D, const FVector3d& A, const FVector3d& B, const FVector3d& C, double& OutT)
	{
		const FVector3d E1 = B - A, E2 = C - A, P = D.Cross(E2);
		const double Det = E1.Dot(P);
		if (FMath::Abs(Det) < 1e-14) return false;
		const double Inv = 1.0 / Det;
		const FVector3d S = O - A;
		const double U = S.Dot(P) * Inv;
		if (U < -1e-9 || U > 1.0 + 1e-9) return false;
		const FVector3d Q = S.Cross(E1);
		const double V = D.Dot(Q) * Inv;
		if (V < -1e-9 || U + V > 1.0 + 1e-9) return false;
		OutT = E2.Dot(Q) * Inv;
		return true;
	}

	FVector3d TriNormalArea(const FDynamicMesh3& Mesh, int32 Tid, double& OutArea)
	{
		FVector3d A, B, C;
		Mesh.GetTriVertices(Tid, A, B, C);
		const FVector3d X = (C - A).Cross(B - A);   // UE is left-handed: VectorUtil::Normal reverses the cross product
		const double L = X.Length();
		OutArea = 0.5 * L;
		return L > 1e-20 ? X / L : FVector3d::Zero();
	}

	FAxisAlignedBox3d FCapsule::Bounds() const
	{
		FAxisAlignedBox3d Bx(A, A);
		Bx.Contain(B);
		Bx.Min -= FVector3d(R, R, R);
		Bx.Max += FVector3d(R, R, R);
		return Bx;
	}

	bool FCapsule::TriIntersects(const FVector3d& V0, const FVector3d& V1, const FVector3d& V2) const
	{
		const double R2 = R * R;
		if (PointSegDistSq(V0, A, B) <= R2 || PointSegDistSq(V1, A, B) <= R2 || PointSegDistSq(V2, A, B) <= R2) return true;
		if (PointTriDistSq(A, V0, V1, V2) <= R2 || PointTriDistSq(B, V0, V1, V2) <= R2) return true;
		if (SegSegDistSq(A, B, V0, V1) <= R2 || SegSegDistSq(A, B, V1, V2) <= R2 || SegSegDistSq(A, B, V2, V0) <= R2) return true;
		const FVector3d D = B - A;
		const double L = D.Length();
		double T;
		return L > 1e-12 && RayTri(A, D / L, V0, V1, V2, T) && T >= 0 && T <= L;
	}

	// ───────────────────────────── mesh preparation / queries ─────────────────────────────
	void EnsureAttributes(FDynamicMesh3& Mesh)
	{
		if (!Mesh.HasAttributes()) Mesh.EnableAttributes();
		if (!Mesh.Attributes()->HasMaterialID()) Mesh.Attributes()->EnableMaterialID();
	}

	void InitLike(FDynamicMesh3& Out, const FDynamicMesh3& Like)
	{
		Out = FDynamicMesh3();
		if (Like.HasTriangleGroups()) Out.EnableTriangleGroups();
		if (Like.HasAttributes()) Out.EnableMatchingAttributes(Like, true, true);
		EnsureAttributes(Out);
		// the hit log is per damaged object, not per piece
		if (Out.Attributes()->HasAttachedAttribute(FName("BRHitLog"))) Out.Attributes()->RemoveAttribute(FName("BRHitLog"));
	}

	int32 TriMaterial(const FDynamicMesh3& Mesh, int32 Tid)
	{
		const FDynamicMeshAttributeSet* A = Mesh.Attributes();
		return (A && A->HasMaterialID()) ? A->GetMaterialID()->GetValue(Tid) : 0;
	}

	void SetTriMaterial(FDynamicMesh3& Mesh, int32 Tid, int32 Mat)
	{
		FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (A && A->HasMaterialID()) A->GetMaterialID()->SetValue(Tid, Mat);
	}

	int32 FindHitTriangle(const FDynamicMesh3& Mesh, const FVector3d& P, const FVector3d& Dir, double MaxDist)
	{
		int32 Best = -1;
		double BestScore = TNumericLimits<double>::Max();
		const double M2 = MaxDist * MaxDist;
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			FVector3d A, B, C;
			Mesh.GetTriVertices(Tid, A, B, C);
			const FVector3d Mn(FMath::Min3(A.X, B.X, C.X), FMath::Min3(A.Y, B.Y, C.Y), FMath::Min3(A.Z, B.Z, C.Z));
			const FVector3d Mx(FMath::Max3(A.X, B.X, C.X), FMath::Max3(A.Y, B.Y, C.Y), FMath::Max3(A.Z, B.Z, C.Z));
			if (P.X < Mn.X - MaxDist || P.Y < Mn.Y - MaxDist || P.Z < Mn.Z - MaxDist || P.X > Mx.X + MaxDist || P.Y > Mx.Y + MaxDist || P.Z > Mx.Z + MaxDist) continue;
			const double D2 = PointTriDistSq(P, A, B, C);
			if (D2 > M2) continue;
			const FVector3d Nrm = (C - A).Cross(B - A);
			const double Facing = Nrm.SquaredLength() > 1e-20 ? Nrm.GetSafeNormal().Dot(Dir) : 0.0;
			const double Score = FMath::Sqrt(D2) + (Facing > 0.05 ? 0.02 * MaxDist + 0.05 : 0.0);
			if (Score < BestScore) { BestScore = Score; Best = Tid; }
		}
		return Best;
	}

	void TrianglesInCapsule(const FDynamicMesh3& Mesh, const FCapsule& C, TArray<int32>& Out, const TSet<int32>* Scope)
	{
		Out.Reset();
		const FAxisAlignedBox3d Bx = C.Bounds();
		auto Test = [&](int32 Tid)
		{
			FVector3d A, B, D;
			Mesh.GetTriVertices(Tid, A, B, D);
			if (FMath::Max3(A.X, B.X, D.X) < Bx.Min.X || FMath::Min3(A.X, B.X, D.X) > Bx.Max.X) return;
			if (FMath::Max3(A.Y, B.Y, D.Y) < Bx.Min.Y || FMath::Min3(A.Y, B.Y, D.Y) > Bx.Max.Y) return;
			if (FMath::Max3(A.Z, B.Z, D.Z) < Bx.Min.Z || FMath::Min3(A.Z, B.Z, D.Z) > Bx.Max.Z) return;
			const FVector3d Ctr = (A + B + D) / 3.0;
			const double Dc = FMath::Sqrt(PointSegDistSq(Ctr, C.A, C.B));
			if (Dc <= C.R) { Out.Add(Tid); return; }
			const double Rt = FMath::Sqrt(FMath::Max3(FVector3d::DistSquared(Ctr, A), FVector3d::DistSquared(Ctr, B), FVector3d::DistSquared(Ctr, D)));
			if (Dc - Rt > C.R) return;
			if (C.TriIntersects(A, B, D)) Out.Add(Tid);
		};
		if (Scope) { for (int32 Tid : *Scope) if (Mesh.IsTriangle(Tid)) Test(Tid); }
		else { for (int32 Tid : Mesh.TriangleIndicesItr()) Test(Tid); }
	}

	double OpenEdgeFraction(const FDynamicMesh3& Mesh, const TArray<int32>& Tris)
	{
		int32 Open = 0, All = 0;
		for (int32 T : Tris)
		{
			if (!Mesh.IsTriangle(T)) continue;
			const FIndex3i E = Mesh.GetTriEdges(T);
			for (int32 K = 0; K < 3; ++K) { ++All; if (Mesh.IsBoundaryEdge(E[K])) ++Open; }
		}
		return All ? double(Open) / All : 1.0;
	}

	void FloodPart(const FDynamicMesh3& Mesh, int32 Seed, bool bSameMaterial, TArray<int32>& Out, int32 MaxTris, const TSet<int32>* Within)
	{
		Out.Reset();
		if (!Mesh.IsTriangle(Seed)) return;
		const int32 Mat = TriMaterial(Mesh, Seed);
		TSet<int32> Seen;
		Seen.Add(Seed);
		Out.Add(Seed);
		for (int32 I = 0; I < Out.Num() && Out.Num() < MaxTris; ++I)
		{
			const FIndex3i Nb = Mesh.GetTriNeighbourTris(Out[I]);
			for (int32 K = 0; K < 3; ++K)
			{
				const int32 T = Nb[K];
				if (T < 0 || Seen.Contains(T)) continue;
				if (Within && !Within->Contains(T)) continue;
				if (bSameMaterial && TriMaterial(Mesh, T) != Mat) continue;
				Seen.Add(T);
				Out.Add(T);
			}
		}
	}

	void RayAll(const FDynamicMesh3& Mesh, const FVector3d& O, const FVector3d& D, double L, TArray<FRayHit>& Out, const TArray<int32>* Subset)
	{
		Out.Reset();
		const FVector3d E = O + D * L;
		const FVector3d Mn(FMath::Min(O.X, E.X), FMath::Min(O.Y, E.Y), FMath::Min(O.Z, E.Z));
		const FVector3d Mx(FMath::Max(O.X, E.X), FMath::Max(O.Y, E.Y), FMath::Max(O.Z, E.Z));
		auto Test = [&](int32 Tid)
		{
			FVector3d A, B, C;
			Mesh.GetTriVertices(Tid, A, B, C);
			if (FMath::Max3(A.X, B.X, C.X) < Mn.X || FMath::Min3(A.X, B.X, C.X) > Mx.X) return;
			if (FMath::Max3(A.Y, B.Y, C.Y) < Mn.Y || FMath::Min3(A.Y, B.Y, C.Y) > Mx.Y) return;
			if (FMath::Max3(A.Z, B.Z, C.Z) < Mn.Z || FMath::Min3(A.Z, B.Z, C.Z) > Mx.Z) return;
			double T;
			if (RayTri(O, D, A, B, C, T) && T >= 0 && T <= L)
			{
				FRayHit H;
				H.T = T; H.Tid = Tid;
				H.N = (C - A).Cross(B - A).GetSafeNormal();
				H.Facing = H.N.Dot(D);
				Out.Add(H);
			}
		};
		if (Subset) { for (int32 Tid : *Subset) if (Mesh.IsTriangle(Tid)) Test(Tid); }
		else { for (int32 Tid : Mesh.TriangleIndicesItr()) Test(Tid); }
		Out.Sort([](const FRayHit& X, const FRayHit& Y) { return X.T < Y.T; });
	}

	// ───────────────────────────── local welding ─────────────────────────────
	int32 WeldBoundaryLocal(FDynamicMesh3& Mesh, const TArray<int32>& Tris, double Tol)
	{
		TSet<int32> BndSet;   // (a set: AddUnique on big soups was quadratic)
		for (int32 Tid : Tris)
		{
			if (!Mesh.IsTriangle(Tid)) continue;
			const FIndex3i E = Mesh.GetTriEdges(Tid);
			for (int32 K = 0; K < 3; ++K) if (Mesh.IsBoundaryEdge(E[K])) BndSet.Add(E[K]);
		}
		if (BndSet.Num() < 2) return 0;
		const TArray<int32> Bnd = BndSet.Array();
		auto Q = [Tol](const FVector3d& P) { return FIntVector(FMath::RoundToInt(P.X / Tol), FMath::RoundToInt(P.Y / Tol), FMath::RoundToInt(P.Z / Tol)); };
		auto Key = [&](int32 Eid)
		{
			FVector3d A, B;
			Mesh.GetEdgeV(Eid, A, B);
			FIntVector QA = Q(A), QB = Q(B);
			if (QB.X < QA.X || (QB.X == QA.X && (QB.Y < QA.Y || (QB.Y == QA.Y && QB.Z < QA.Z)))) Swap(QA, QB);
			return HashCombine(GetTypeHash(QA), GetTypeHash(QB));
		};
		TMultiMap<uint32, int32> Map;
		for (int32 E : Bnd) Map.Add(Key(E), E);
		int32 Merged = 0;
		for (int32 E : Bnd)
		{
			if (!Mesh.IsEdge(E) || !Mesh.IsBoundaryEdge(E)) continue;
			TArray<int32> Cands;
			Map.MultiFind(Key(E), Cands);
			FVector3d A, B;
			Mesh.GetEdgeV(E, A, B);
			for (int32 O : Cands)
			{
				if (O == E || !Mesh.IsEdge(O) || !Mesh.IsBoundaryEdge(O)) continue;
				FVector3d C, D;
				Mesh.GetEdgeV(O, C, D);
				const double T2 = Tol * Tol * 4.0;
				const bool bMatch = (FVector3d::DistSquared(A, C) < T2 && FVector3d::DistSquared(B, D) < T2) || (FVector3d::DistSquared(A, D) < T2 && FVector3d::DistSquared(B, C) < T2);
				if (!bMatch) continue;
				DynamicMeshInfo::FMergeEdgesInfo Info;
				if (Mesh.MergeEdges(E, O, Info, true) == EMeshResult::Ok) { ++Merged; break; }
			}
		}
		return Merged;
	}

	// ───────────────────────────── refinement ─────────────────────────────
	static double SegTriDistSq(const FVector3d& A, const FVector3d& B, const FVector3d& V0, const FVector3d& V1, const FVector3d& V2)
	{
		const FVector3d D = B - A;
		const double L = D.Length();
		double T;
		if (L > 1e-12 && RayTri(A, D / L, V0, V1, V2, T) && T >= 0 && T <= L) return 0.0;
		return FMath::Min(FMath::Min(PointTriDistSq(A, V0, V1, V2), PointTriDistSq(B, V0, V1, V2)),
			FMath::Min3(SegSegDistSq(A, B, V0, V1), SegSegDistSq(A, B, V1, V2), SegSegDistSq(A, B, V2, V0)));
	}

	/** Closest points of two segments: squared distance + parameter on the first segment. */
	static double SegSegClosest(const FVector3d& P1, const FVector3d& Q1, const FVector3d& P2, const FVector3d& Q2, double& OutS)
	{
		const FVector3d D1 = Q1 - P1, D2 = Q2 - P2, R = P1 - P2;
		const double A = D1.SquaredLength(), E = D2.SquaredLength(), F = D2.Dot(R);
		double S = 0, T = 0;
		if (A <= 1e-18) { S = 0; T = E > 1e-18 ? FMath::Clamp(F / E, 0.0, 1.0) : 0.0; }
		else
		{
			const double C = D1.Dot(R);
			if (E <= 1e-18) { T = 0; S = FMath::Clamp(-C / A, 0.0, 1.0); }
			else
			{
				const double B = D1.Dot(D2), Den = A * E - B * B;
				S = Den > 1e-18 ? FMath::Clamp((B * F - C * E) / Den, 0.0, 1.0) : 0.0;
				T = (B * S + F) / E;
				if (T < 0) { T = 0; S = FMath::Clamp(-C / A, 0.0, 1.0); }
				else if (T > 1) { T = 1; S = FMath::Clamp((B - C) / A, 0.0, 1.0); }
			}
		}
		OutS = S;
		return ((P1 + D1 * S) - (P2 + D2 * T)).SquaredLength();
	}

	int32 Refine(FDynamicMesh3& Mesh, const FRefine& P)
	{
		// Graded refinement driven by the triangles that touch Region. For each such triangle the edge that most exceeds
		// its target length (target = f(distance of THAT EDGE to the axis)) is split at the point closest to the axis
		// (clamped to [0.25, 0.75]): one huge triangle covering the hit (a 12-triangle box) gets refined, while the long
		// far parts of needle triangles (cylinder sides) are not bisected over and over (no sliver fans).
		TArray<int32> Tris;
		TrianglesInCapsule(Mesh, P.Region, Tris, P.Scope);
		if (Tris.Num() == 0) return 0;
		const double AxLen = FVector3d::Distance(P.Region.A, P.Region.B) + P.Region.R * 4.0 + 100.0;
		const FVector3d AxD = P.AxisD.GetSafeNormal();
		const FVector3d AxA = P.AxisP - AxD * AxLen, AxB = P.AxisP + AxD * AxLen;
		const FVector3d Mid = (P.Region.A + P.Region.B) * 0.5;
		const double RegR = P.Region.R;
		const double R2 = RegR * RegR;
		struct FItem { double Score; int32 Tid; };
		TArray<FItem> Heap;
		auto Pred = [](const FItem& X, const FItem& Y) { return X.Score > Y.Score; };
		auto Target = [&](double Rho) { return FMath::Clamp(P.H0 + P.Growth * FMath::Max(0.0, Rho - P.FlatRadius), P.H0, FMath::Max(P.HMax, P.H0)); };
		// score of the worst edge of Tid (> 1 = split it), its id and split parameter
		auto Eval = [&](int32 Tid, int32& OutEdge, double& OutT) -> double
		{
			FVector3d V[3];
			Mesh.GetTriVertices(Tid, V[0], V[1], V[2]);
			const FVector3d Ctr = (V[0] + V[1] + V[2]) / 3.0;
			const double Rt = FMath::Sqrt(FMath::Max3(FVector3d::DistSquared(Ctr, V[0]), FVector3d::DistSquared(Ctr, V[1]), FVector3d::DistSquared(Ctr, V[2])));
			const double DReg = FMath::Sqrt(PointSegDistSq(Ctr, P.Region.A, P.Region.B));
			if (DReg - Rt > RegR) return 0.0;
			if (DReg + Rt > RegR && !P.Region.TriIntersects(V[0], V[1], V[2])) return 0.0;
			if (P.VertexFilter)
			{
				FVector3d Cl;
				PointTriDistSq(Mid, V[0], V[1], V[2], &Cl);
				if (!P.VertexFilter(Cl)) return 0.0;
			}
			const FIndex3i E = Mesh.GetTriEdges(Tid);
			double Best = 0.0;
			for (int32 K = 0; K < 3; ++K)
			{
				const FVector3d& A = V[K];
				const FVector3d& B = V[(K + 1) % 3];
				const double L = FVector3d::Distance(A, B);
				if (L < P.H0) continue;
				// only the part of the edge inside the region matters
				if (SegSegDistSq(A, B, P.Region.A, P.Region.B) > R2) continue;
				double S;
				const double Rho = FMath::Sqrt(SegSegClosest(A, B, AxA, AxB, S));
				const double Score = L / Target(Rho);
				if (Score > Best)
				{
					Best = Score;
					OutEdge = E[K];
					// parameter along the mesh edge's own vertex order
					const FIndex2i Ev = Mesh.GetEdgeV(E[K]);
					const double Sp = FMath::Clamp(S, 0.25, 0.75);
					OutT = (Mesh.GetVertex(Ev.A) - A).SquaredLength() < 1e-18 ? Sp : 1.0 - Sp;
				}
			}
			// a triangle that covers the region but whose edges are all far: split its longest edge
			if (Best <= 1.0 && Rt > P.H0)
			{
				const double RhoC = FMath::Sqrt(SegTriDistSq(AxA, AxB, V[0], V[1], V[2]));
				if (RhoC < 1e-6 || Rt > 4.0 * Target(RhoC))
				{
					double Lmax = -1;
					for (int32 K = 0; K < 3; ++K)
					{
						const double L = FVector3d::DistSquared(V[K], V[(K + 1) % 3]);
						if (L > Lmax) { Lmax = L; OutEdge = E[K]; }
					}
					OutT = 0.5;
					Best = FMath::Max(Best, Rt / Target(RhoC));
				}
			}
			return Best;
		};
		auto Push = [&](int32 Tid)
		{
			if (Tid < 0 || !Mesh.IsTriangle(Tid)) return;
			int32 E = -1; double T = 0.5;
			const double S = Eval(Tid, E, T);
			if (S > 1.0) Heap.HeapPush(FItem{ S, Tid }, Pred);
		};
		for (int32 T : Tris) Push(T);
		int32 Splits = 0;
		while (Heap.Num() > 0 && Splits < P.MaxSplits)
		{
			FItem It;
			Heap.HeapPop(It, Pred);
			if (!Mesh.IsTriangle(It.Tid)) continue;
			int32 E = -1; double T = 0.5;
			if (Eval(It.Tid, E, T) <= 1.0 || E < 0) continue;
			const FIndex2i Et = Mesh.GetEdgeT(E);
			DynamicMeshInfo::FEdgeSplitInfo Info;
			if (Mesh.SplitEdge(E, Info, T) != EMeshResult::Ok) continue;
			++Splits;
			if (P.Scope) { P.Scope->Add(Info.NewTriangles.A); if (Info.NewTriangles.B >= 0) P.Scope->Add(Info.NewTriangles.B); }
			Push(Et.A); Push(Et.B); Push(Info.NewTriangles.A); Push(Info.NewTriangles.B);
		}
		return Splits;
	}

	void TriVerts(const FDynamicMesh3& Mesh, const TArray<int32>& Tris, TArray<int32>& OutVerts)
	{
		TSet<int32> S;
		for (int32 T : Tris) if (Mesh.IsTriangle(T)) { const FIndex3i V = Mesh.GetTriangle(T); S.Add(V.A); S.Add(V.B); S.Add(V.C); }
		OutVerts = S.Array();
	}

	void VertTris(const FDynamicMesh3& Mesh, const TArray<int32>& Verts, TArray<int32>& OutTris)
	{
		TSet<int32> S;
		for (int32 V : Verts) if (Mesh.IsVertex(V)) Mesh.EnumerateVertexTriangles(V, [&](int32 T) { S.Add(T); });
		OutTris = S.Array();
	}

	// ───────────────────────────── normals / tangents ─────────────────────────────
	struct FTriTan { FVector3d N, T, B; double Area; };
	static FTriTan ComputeTriTan(const FDynamicMesh3& Mesh, int32 Tid)
	{
		FTriTan R;
		R.N = TriNormalArea(Mesh, Tid, R.Area);
		FVector3d P0, P1, P2;
		Mesh.GetTriVertices(Tid, P0, P1, P2);
		const FDynamicMeshAttributeSet* A = Mesh.Attributes();
		const FDynamicMeshUVOverlay* UV = (A && A->NumUVLayers() > 0) ? A->GetUVLayer(0) : nullptr;
		R.T = FVector3d::Zero(); R.B = FVector3d::Zero();
		if (UV && UV->IsSetTriangle(Tid))
		{
			const FIndex3i E = UV->GetTriangle(Tid);
			const FVector2f U0 = UV->GetElement(E.A), U1 = UV->GetElement(E.B), U2 = UV->GetElement(E.C);
			const FVector3d E1 = P1 - P0, E2 = P2 - P0;
			const double Du1 = U1.X - U0.X, Dv1 = U1.Y - U0.Y, Du2 = U2.X - U0.X, Dv2 = U2.Y - U0.Y;
			const double Rr = Du1 * Dv2 - Du2 * Dv1;
			if (FMath::Abs(Rr) > 1e-14)
			{
				R.T = (E1 * Dv2 - E2 * Dv1) / Rr;
				R.B = (E2 * Du1 - E1 * Du2) / Rr;
			}
		}
		if (R.T.SquaredLength() < 1e-20)
		{
			FFrame F; F.Init(FVector3d::Zero(), R.N.SquaredLength() > 0.5 ? R.N : FVector3d::UnitZ(), FVector3d::UnitX());
			R.T = F.T1; R.B = F.T2;
		}
		return R;
	}

	template<typename OverlayT, typename FuncT>
	static void ForEachElementTri(const FDynamicMesh3& Mesh, const OverlayT* O, int32 Elem, FuncT&& Func)
	{
		const int32 V = O->GetParentVertex(Elem);
		if (!Mesh.IsVertex(V)) return;
		Mesh.EnumerateVertexTriangles(V, [&](int32 T)
		{
			if (!O->IsSetTriangle(T)) return;
			const FIndex3i E = O->GetTriangle(T);
			if (E.A == Elem || E.B == Elem || E.C == Elem) Func(T);
		});
	}

	void RecomputeNormals(FDynamicMesh3& Mesh, const TArray<int32>& Tris)
	{
		FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (!A || A->NumNormalLayers() == 0) return;
		TMap<int32, FTriTan> Cache;
		auto Get = [&](int32 T) -> const FTriTan&
		{
			if (const FTriTan* F = Cache.Find(T)) return *F;
			return Cache.Add(T, ComputeTriTan(Mesh, T));
		};
		for (int32 Layer = 0; Layer < FMath::Min(3, A->NumNormalLayers()); ++Layer)
		{
			FDynamicMeshNormalOverlay* O = A->GetNormalLayer(Layer);
			TSet<int32> Elems;
			for (int32 T : Tris) if (Mesh.IsTriangle(T) && O->IsSetTriangle(T)) { const FIndex3i E = O->GetTriangle(T); Elems.Add(E.A); Elems.Add(E.B); Elems.Add(E.C); }
			for (int32 E : Elems)
			{
				FVector3d N = FVector3d::Zero(), Tg = FVector3d::Zero(), Bt = FVector3d::Zero();
				ForEachElementTri(Mesh, O, E, [&](int32 T) { const FTriTan& F = Get(T); N += F.N * F.Area; Tg += F.T * F.Area; Bt += F.B * F.Area; });
				N = N.GetSafeNormal();
				if (N.SquaredLength() < 0.5) continue;
				FVector3d Out = N;
				if (Layer == 1) { Out = (Tg - N * Tg.Dot(N)).GetSafeNormal(); if (Out.SquaredLength() < 0.5) { FFrame F; F.Init(FVector3d::Zero(), N, FVector3d::UnitX()); Out = F.T1; } }
				if (Layer == 2)
				{
					const FVector3d T1 = (Tg - N * Tg.Dot(N)).GetSafeNormal();
					FVector3d B1 = (Bt - N * Bt.Dot(N) - T1 * Bt.Dot(T1)).GetSafeNormal();
					if (B1.SquaredLength() < 0.5) B1 = N.Cross(T1);
					Out = B1;
				}
				O->SetElement(E, FVector3f(Out));
			}
		}
	}

	/** Fills every overlay layer of Tid that is unset (tangents / colors after a hole fill, etc.). */
	static void FillUnset(FDynamicMesh3& Mesh, int32 Tid)
	{
		FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (!A || !Mesh.IsTriangle(Tid)) return;
		const FIndex3i V = Mesh.GetTriangle(Tid);
		for (int32 L = 0; L < A->NumUVLayers(); ++L)
		{
			FDynamicMeshUVOverlay* O = A->GetUVLayer(L);
			if (O->IsSetTriangle(Tid)) continue;
			FIndex3i E;
			for (int32 K = 0; K < 3; ++K) { const FVector3d P = Mesh.GetVertex(V[K]); E[K] = O->AppendElement(FVector2f(float(P.X / 50.0), float(P.Y / 50.0))); }
			O->SetTriangle(Tid, E);
		}
		const FTriTan F = ComputeTriTan(Mesh, Tid);
		for (int32 L = 0; L < A->NumNormalLayers(); ++L)
		{
			FDynamicMeshNormalOverlay* O = A->GetNormalLayer(L);
			if (O->IsSetTriangle(Tid)) continue;
			const FVector3d Val = L == 0 ? F.N : (L == 1 ? F.T.GetSafeNormal() : F.B.GetSafeNormal());
			FIndex3i E;
			for (int32 K = 0; K < 3; ++K) E[K] = O->AppendElement(FVector3f(Val));
			O->SetTriangle(Tid, E);
		}
		if (A->HasPrimaryColors() && !A->PrimaryColors()->IsSetTriangle(Tid))
		{
			FDynamicMeshColorOverlay* O = A->PrimaryColors();
			FIndex3i E;
			for (int32 K = 0; K < 3; ++K) E[K] = O->AppendElement(FVector4f(1, 1, 1, 1));
			O->SetTriangle(Tid, E);
		}
	}

	void Reskin(FDynamicMesh3& Mesh, const TArray<int32>& Tris, int32 MatID, const FFrame& Frame, double UVScale, bool bFlat)
	{
		FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (!A) return;
		TArray<int32> Valid;
		for (int32 T : Tris) if (Mesh.IsTriangle(T)) Valid.Add(T);
		for (int32 T : Valid) SetTriMaterial(Mesh, T, MatID);
		// UV layers: box projection in Frame (each triangle uses the frame plane most facing it, so steep crater walls and
		// tunnel sides are not streaked); elements are shared per (vertex, projection axis)
		for (int32 L = 0; L < A->NumUVLayers(); ++L)
		{
			FDynamicMeshUVOverlay* O = A->GetUVLayer(L);
			TMap<int64, int32> Map;
			for (int32 T : Valid)
			{
				const FIndex3i V = Mesh.GetTriangle(T);
				double Ar;
				const FVector3d Nl = Frame.ToLocal(Frame.O + TriNormalArea(Mesh, T, Ar));
				const FVector3d An(FMath::Abs(Nl.X), FMath::Abs(Nl.Y), FMath::Abs(Nl.Z));
				const int32 Axis = (An.Z >= An.X && An.Z >= An.Y) ? 2 : (An.X >= An.Y ? 0 : 1);
				FIndex3i E;
				for (int32 K = 0; K < 3; ++K)
				{
					const int64 Key = int64(V[K]) * 4 + Axis;
					if (const int32* Found = Map.Find(Key)) { E[K] = *Found; continue; }
					const FVector3d Lp = Frame.ToLocal(Mesh.GetVertex(V[K]));
					const FVector2d Uv = Axis == 2 ? FVector2d(Lp.X, Lp.Y) : (Axis == 0 ? FVector2d(Lp.Y, Lp.Z) : FVector2d(Lp.X, Lp.Z));
					E[K] = O->AppendElement(FVector2f(float(Uv.X / UVScale), float(Uv.Y / UVScale)));
					Map.Add(Key, E[K]);
				}
				O->SetTriangle(T, E);
			}
		}
		// normal layers: own elements
		TMap<int32, FTriTan> Tan;
		for (int32 T : Valid) Tan.Add(T, ComputeTriTan(Mesh, T));
		for (int32 L = 0; L < A->NumNormalLayers(); ++L)
		{
			FDynamicMeshNormalOverlay* O = A->GetNormalLayer(L);
			TMap<int32, FVector3d> AccN, AccT;
			if (!bFlat)
			{
				for (int32 T : Valid)
				{
					const FIndex3i V = Mesh.GetTriangle(T);
					const FTriTan& F = Tan[T];
					for (int32 K = 0; K < 3; ++K) { AccN.FindOrAdd(V[K], FVector3d::Zero()) += F.N * F.Area; AccT.FindOrAdd(V[K], FVector3d::Zero()) += (L == 2 ? F.B : F.T) * F.Area; }
				}
			}
			TMap<int32, int32> Map;
			for (int32 T : Valid)
			{
				const FIndex3i V = Mesh.GetTriangle(T);
				const FTriTan& F = Tan[T];
				FIndex3i E;
				for (int32 K = 0; K < 3; ++K)
				{
					if (!bFlat) { if (const int32* Found = Map.Find(V[K])) { E[K] = *Found; continue; } }
					FVector3d N = bFlat ? F.N : AccN[V[K]].GetSafeNormal();
					if (N.SquaredLength() < 0.5) N = F.N;
					FVector3d Val = N;
					if (L > 0)
					{
						const FVector3d Raw = bFlat ? (L == 2 ? F.B : F.T) : AccT[V[K]];
						Val = (Raw - N * Raw.Dot(N)).GetSafeNormal();
						if (Val.SquaredLength() < 0.5) { FFrame Fr; Fr.Init(FVector3d::Zero(), N, Frame.T1); Val = L == 1 ? Fr.T1 : Fr.T2; }
					}
					E[K] = O->AppendElement(FVector3f(Val));
					if (!bFlat) Map.Add(V[K], E[K]);
				}
				O->SetTriangle(T, E);
			}
		}
		if (A->HasPrimaryColors())
		{
			FDynamicMeshColorOverlay* O = A->PrimaryColors();
			TMap<int32, int32> Map;
			for (int32 T : Valid)
			{
				const FIndex3i V = Mesh.GetTriangle(T);
				FIndex3i E;
				for (int32 K = 0; K < 3; ++K)
				{
					if (const int32* Found = Map.Find(V[K])) { E[K] = *Found; continue; }
					E[K] = O->AppendElement(FVector4f(1, 1, 1, 1));
					Map.Add(V[K], E[K]);
				}
				O->SetTriangle(T, E);
			}
		}
	}

	// ───────────────────────────── patch builder ─────────────────────────────
	int32 FPatch::Add(int32 A, int32 B, int32 C)
	{
		const int32 Group = Mesh.HasTriangleGroups() ? 0 : 0;
		const int32 Tid = Mesh.AppendTriangle(FIndex3i(A, B, C), Group);
		if (Tid < 0) return Tid;
		Tris.Add(Tid);
		if (Scope) Scope->Add(Tid);
		FDynamicMeshAttributeSet* At = Mesh.Attributes();
		if (!At) return Tid;
		SetTriMaterial(Mesh, Tid, MatID);
		const FIndex3i V(A, B, C);
		for (int32 L = 0; L < FMath::Min(4, At->NumUVLayers()); ++L)
		{
			FDynamicMeshUVOverlay* O = At->GetUVLayer(L);
			FIndex3i E;
			for (int32 K = 0; K < 3; ++K)
			{
				if (const int32* F = VtxElem[L].Find(V[K])) { E[K] = *F; continue; }
				const FVector3d P = Mesh.GetVertex(V[K]);
				FVector2f Uv;
				if (UVFn) Uv = UVFn(V[K], P);
				else { const FVector3d Lp = Frame.ToLocal(P); Uv = FVector2f(float(Lp.X / UVScale), float(Lp.Y / UVScale)); }
				E[K] = O->AppendElement(Uv);
				VtxElem[L].Add(V[K], E[K]);
			}
			O->SetTriangle(Tid, E);
		}
		for (int32 L = 4; L < At->NumUVLayers(); ++L) FillUnset(Mesh, Tid);   // > 4 UV layers: per-corner planar
		for (int32 L = 0; L < FMath::Min(3, At->NumNormalLayers()); ++L)
		{
			FDynamicMeshNormalOverlay* O = At->GetNormalLayer(L);
			FIndex3i E;
			for (int32 K = 0; K < 3; ++K)
			{
				if (!bFlat) { if (const int32* F = VtxElem[4 + L].Find(V[K])) { E[K] = *F; continue; } }
				E[K] = O->AppendElement(FVector3f(0, 0, 1));
				if (!bFlat) VtxElem[4 + L].Add(V[K], E[K]);
			}
			O->SetTriangle(Tid, E);
		}
		if (At->HasPrimaryColors())
		{
			FDynamicMeshColorOverlay* O = At->PrimaryColors();
			FIndex3i E;
			for (int32 K = 0; K < 3; ++K)
			{
				if (const int32* F = VtxElem[7].Find(V[K])) { E[K] = *F; continue; }
				E[K] = O->AppendElement(FVector4f(1, 1, 1, 1));
				VtxElem[7].Add(V[K], E[K]);
			}
			O->SetTriangle(Tid, E);
		}
		for (int32 L = 0; L < At->NumPolygroupLayers(); ++L) At->GetPolygroupLayer(L)->SetValue(Tid, 0);
		return Tid;
	}

	void FPatch::Finish()
	{
		FDynamicMeshAttributeSet* At = Mesh.Attributes();
		if (!At || Tris.Num() == 0) return;
		TMap<int32, FTriTan> Tan;
		TMap<int32, FVector3d> AccN, AccT, AccB;
		for (int32 T : Tris)
		{
			if (!Mesh.IsTriangle(T)) continue;
			const FTriTan F = ComputeTriTan(Mesh, T);
			Tan.Add(T, F);
			const FIndex3i V = Mesh.GetTriangle(T);
			for (int32 K = 0; K < 3; ++K)
			{
				AccN.FindOrAdd(V[K], FVector3d::Zero()) += F.N * F.Area;
				AccT.FindOrAdd(V[K], FVector3d::Zero()) += F.T * F.Area;
				AccB.FindOrAdd(V[K], FVector3d::Zero()) += F.B * F.Area;
			}
		}
		for (int32 L = 0; L < FMath::Min(3, At->NumNormalLayers()); ++L)
		{
			FDynamicMeshNormalOverlay* O = At->GetNormalLayer(L);
			for (int32 T : Tris)
			{
				if (!Mesh.IsTriangle(T) || !O->IsSetTriangle(T)) continue;
				const FIndex3i V = Mesh.GetTriangle(T), E = O->GetTriangle(T);
				const FTriTan& F = Tan[T];
				for (int32 K = 0; K < 3; ++K)
				{
					FVector3d N = bFlat ? F.N : AccN[V[K]].GetSafeNormal();
					if (N.SquaredLength() < 0.5) N = F.N.SquaredLength() > 0.5 ? F.N : FVector3d::UnitZ();
					FVector3d Val = N;
					if (L > 0)
					{
						const FVector3d Raw = bFlat ? (L == 1 ? F.T : F.B) : (L == 1 ? AccT[V[K]] : AccB[V[K]]);
						Val = (Raw - N * Raw.Dot(N)).GetSafeNormal();
						if (Val.SquaredLength() < 0.5) { FFrame Fr; Fr.Init(FVector3d::Zero(), N, Frame.T1); Val = L == 1 ? Fr.T1 : Fr.T2; }
					}
					O->SetElement(E[K], FVector3f(Val));
				}
			}
		}
	}

	// ───────────────────────────── boundary loops / removal / zipping ─────────────────────────────
	void BoundaryLoopsNear(const FDynamicMesh3& Mesh, const TArray<int32>& Verts, TArray<TArray<int32>>& OutLoops, bool& bClean)
	{
		OutLoops.Reset();
		bClean = true;
		TSet<int32> Edges;
		for (int32 V : Verts)
		{
			if (!Mesh.IsVertex(V)) continue;
			Mesh.EnumerateVertexEdges(V, [&](int32 E) { if (Mesh.IsBoundaryEdge(E)) Edges.Add(E); });
		}
		TSet<int32> Used;
		auto NextEdges = [&](int32 V, TArray<int32>& Out)
		{
			Out.Reset();
			Mesh.EnumerateVertexEdges(V, [&](int32 E)
			{
				if (!Mesh.IsBoundaryEdge(E) || Used.Contains(E)) return;
				if (Mesh.GetOrientedBoundaryEdgeV(E).A == V) Out.Add(E);
			});
		};
		TArray<int32> Next;
		for (int32 E0 : Edges)
		{
			if (Used.Contains(E0)) continue;
			const FIndex2i EV = Mesh.GetOrientedBoundaryEdgeV(E0);
			TArray<int32> Loop;
			Loop.Add(EV.A);
			Used.Add(E0);
			int32 Cur = EV.B;
			bool bClosed = false;
			for (int32 Guard = 0; Guard < 20000; ++Guard)
			{
				if (Cur == EV.A) { bClosed = true; break; }
				Loop.Add(Cur);
				NextEdges(Cur, Next);
				if (Next.Num() == 0) break;
				if (Next.Num() > 1) bClean = false;
				Used.Add(Next[0]);
				Cur = Mesh.GetOrientedBoundaryEdgeV(Next[0]).B;
			}
			if (!bClosed) { bClean = false; continue; }
			OutLoops.Add(MoveTemp(Loop));
		}
	}

	int32 RemoveTris(FDynamicMesh3& Mesh, const TArray<int32>& Tris)
	{
		TArray<int32> Valid;
		TSet<int32> Around;
		for (int32 T : Tris)
		{
			if (!Mesh.IsTriangle(T)) continue;
			Valid.Add(T);
			const FIndex3i V = Mesh.GetTriangle(T);
			Around.Add(V.A); Around.Add(V.B); Around.Add(V.C);
		}
		FDynamicMeshEditor Ed(&Mesh);
		Ed.RemoveTriangles(Valid, true);
		int32 Removed = Valid.Num();
		// slivers left floating inside the hole (all three edges open)
		TArray<int32> Iso;
		for (int32 V : Around)
		{
			if (!Mesh.IsVertex(V)) continue;
			Mesh.EnumerateVertexTriangles(V, [&](int32 T)
			{
				const FIndex3i E = Mesh.GetTriEdges(T);
				if (Mesh.IsBoundaryEdge(E.A) && Mesh.IsBoundaryEdge(E.B) && Mesh.IsBoundaryEdge(E.C)) Iso.AddUnique(T);
			});
		}
		if (Iso.Num()) { Ed.RemoveTriangles(Iso, true); Removed += Iso.Num(); }
		return Removed;
	}

	static double LoopSweep(const FDynamicMesh3& Mesh, const TArray<int32>& L, const FFrame& F)
	{
		double Sum = 0;
		auto Ang = [&](int32 V) { const FVector3d P = F.ToLocal(Mesh.GetVertex(V)); return FMath::Atan2(P.Y, P.X); };
		for (int32 I = 0; I < L.Num(); ++I)
		{
			double D = Ang(L[(I + 1) % L.Num()]) - Ang(L[I]);
			while (D > UE_DOUBLE_PI) D -= 2 * UE_DOUBLE_PI;
			while (D < -UE_DOUBLE_PI) D += 2 * UE_DOUBLE_PI;
			Sum += D;
		}
		return Sum;
	}

	bool ZipLoops(FDynamicMesh3& Mesh, const TArray<int32>& LoopA, const TArray<int32>& LoopB, const FVector3d& AxisP, const FVector3d& AxisD, int32 MatID, TArray<int32>* OutTris, TSet<int32>* Scope)
	{
		if (LoopA.Num() < 3 || LoopB.Num() < 3 || LoopA.Num() + LoopB.Num() > 4000) return false;
		FFrame F;
		F.Init(AxisP, AxisD, FVector3d::UnitX());
		const double SA = LoopSweep(Mesh, LoopA, F), SB = LoopSweep(Mesh, LoopB, F);
		if (FMath::Abs(SA) < UE_DOUBLE_PI || FMath::Abs(SB) < UE_DOUBLE_PI) return false;     // a loop does not encircle the axis
		if ((SA > 0) == (SB > 0)) return false;                              // inconsistent orientation
		TArray<int32> A = LoopA, B = LoopB;
		Algo::Reverse(B);
		auto Ang = [&](int32 V) { const FVector3d P = F.ToLocal(Mesh.GetVertex(V)); return FMath::Atan2(P.Y, P.X); };
		const double A0 = Ang(A[0]);
		int32 Best = 0; double BestD = 1e9;
		for (int32 J = 0; J < B.Num(); ++J)
		{
			double D = FMath::Abs(Ang(B[J]) - A0);
			if (D > UE_DOUBLE_PI) D = 2 * UE_DOUBLE_PI - D;
			if (D < BestD) { BestD = D; Best = J; }
		}
		TArray<int32> Bp;
		for (int32 J = 0; J < B.Num(); ++J) Bp.Add(B[(Best + J) % B.Num()]);
		auto Params = [&](const TArray<int32>& L, TArray<double>& U)
		{
			U.SetNum(L.Num() + 1);
			U[0] = 0;
			for (int32 I = 0; I < L.Num(); ++I) U[I + 1] = U[I] + FVector3d::Distance(Mesh.GetVertex(L[I]), Mesh.GetVertex(L[(I + 1) % L.Num()]));
			const double Tot = FMath::Max(U.Last(), 1e-9);
			for (double& X : U) X /= Tot;
		};
		TArray<double> UA, UB;
		Params(A, UA);
		Params(Bp, UB);
		const double Circ = 2.0 * UE_DOUBLE_PI * FMath::Max(0.1, F.ToLocal(Mesh.GetVertex(A[0])).Size2D());
		FPatch P(Mesh);
		P.MatID = MatID;
		P.Frame = F;
		P.Scope = Scope;
		P.UVFn = [&](int32, const FVector3d& Pos)
		{
			const FVector3d L = F.ToLocal(Pos);
			double Th = FMath::Atan2(L.Y, L.X) - A0;
			while (Th < 0) Th += 2 * UE_DOUBLE_PI;
			return FVector2f(float(Th / (2 * UE_DOUBLE_PI) * Circ / 50.0), float(L.Z / 50.0));
		};
		const int32 NA = A.Num(), NB = Bp.Num();
		int32 I = 0, J = 0;
		bool bOk = true;
		while ((I < NA || J < NB) && bOk)
		{
			bool bAdvA;
			if (I >= NA) bAdvA = false;
			else if (J >= NB) bAdvA = true;
			else bAdvA = UA[I + 1] <= UB[J + 1];
			int32 R;
			if (bAdvA) { R = P.Add(A[(I + 1) % NA], A[I % NA], Bp[J % NB]); ++I; }
			else { R = P.Add(Bp[J % NB], Bp[(J + 1) % NB], A[I % NA]); ++J; }
			if (R < 0) bOk = false;
		}
		if (!bOk)
		{
			FDynamicMeshEditor Ed(&Mesh);
			Ed.RemoveTriangles(P.Tris, false);
			return false;
		}
		P.Finish();
		if (OutTris) OutTris->Append(P.Tris);
		return true;
	}

	// ───────────────────────────── copies / measures ─────────────────────────────
	void CopyTris(const FDynamicMesh3& Src, const TArray<int32>& Tris, FDynamicMesh3& Out)
	{
		TArray<int32> Valid;
		for (int32 T : Tris) if (Src.IsTriangle(T)) Valid.Add(T);
		InitLike(Out, Src);
		if (Valid.Num() == 0) return;
		FDynamicMeshEditor Ed(&Out);
		FMeshIndexMappings Maps;
		FDynamicMeshEditResult Res;
		Ed.AppendTriangles(&Src, Valid, Maps, Res, false);
	}

	void AppendAll(FDynamicMesh3& Dst, const FDynamicMesh3& Src) { AppendAllMapped(Dst, Src, nullptr); }

	void AppendAllMapped(FDynamicMesh3& Dst, const FDynamicMesh3& Src, TArray<int32>* OutNewTris)
	{
		// NOTE: FDynamicMeshEditor::AppendTriangles re-initialises the destination overlays (InitializeTriangles) and
		// is only safe into an EMPTY mesh; AppendMesh keeps the existing triangles' attributes.
		if (Src.TriangleCount() == 0 || &Src == &Dst) return;
		FDynamicMeshEditor Ed(&Dst);
		FMeshIndexMappings Maps;
		Ed.AppendMesh(&Src, Maps);
		// AppendMesh copies UV / normal / color overlays; make sure material ids and any extra layer are set too
		const FDynamicMeshAttributeSet* SA = Src.Attributes();
		FDynamicMeshAttributeSet* DA = Dst.Attributes();
		if (SA && DA && SA->HasMaterialID() && DA->HasMaterialID())
			for (int32 T : Src.TriangleIndicesItr())
				if (const int32* To = Maps.GetTriangleMap().FindTo(T)) DA->GetMaterialID()->SetValue(*To, SA->GetMaterialID()->GetValue(T));
		for (int32 T : Src.TriangleIndicesItr())
			if (const int32* To = Maps.GetTriangleMap().FindTo(T))
			{
				FillUnset(Dst, *To);
				if (OutNewTris) OutNewTris->Add(*To);
			}
	}

	int32 OpenEdgesOnPlane(const FDynamicMesh3& M, const FVector3d& O, const FVector3d& N, double Tol)
	{
		int32 Cnt = 0;
		for (int32 E : M.BoundaryEdgeIndicesItr())
		{
			const FIndex2i V = M.GetEdgeV(E);
			if (FMath::Abs((M.GetVertex(V.A) - O).Dot(N)) < Tol && FMath::Abs((M.GetVertex(V.B) - O).Dot(N)) < Tol) ++Cnt;
		}
		return Cnt;
	}

	void WalkEdgePath(const FDynamicMesh3& M, int32 Start, const FVector3d& Target, const FVector3d& SurfN, const FNoise& Noise,
	                  double Wiggle, double NoiseSalt, double StopDist, const TSet<int32>* Forbidden, TArray<int32>& OutPath)
	{
		OutPath.Reset();
		if (!M.IsVertex(Start)) return;
		OutPath.Add(Start);
		const FVector3d P0 = M.GetVertex(Start);
		FVector3d Dir = Target - P0;
		Dir -= SurfN * Dir.Dot(SurfN);
		const double Len = Dir.Length();
		if (Len < 1e-4) return;
		Dir /= Len;
		const FVector3d W = SurfN.Cross(Dir).GetSafeNormal();
		const double Lambda = FMath::Max(0.3, Len / 3.0);
		TSet<int32> Visited;
		Visited.Add(Start);
		int32 Cur = Start;
		for (int32 Step = 0; Step < 600; ++Step)
		{
			const FVector3d P = M.GetVertex(Cur);
			const double S = (P - P0).Dot(Dir);
			if (S >= Len - StopDist) break;
			int32 Best = -1;
			double BestScore = -1e18;
			for (int32 Nb : M.VtxVerticesItr(Cur))
			{
				if (Visited.Contains(Nb) || (Forbidden && Forbidden->Contains(Nb)) || M.IsBoundaryVertex(Nb)) continue;
				const FVector3d Q = M.GetVertex(Nb);
				const FVector3d Stp = Q - P;
				const double StepLen = Stp.Length();
				if (StepLen < 1e-6) continue;
				const double Sq = (Q - P0).Dot(Dir);
				const double Ds = Sq - S;
				if (Ds <= 1e-5) continue;                                     // must advance
				if (FMath::Abs(Stp.Dot(SurfN)) > 0.8 * StepLen) continue;     // stays on this surface (no wrap onto the other skin)
				const double Want = Wiggle * Noise.Value3(FVector3d(Sq / Lambda, NoiseSalt, 0.37 * NoiseSalt)) * FMath::Min(1.0, Sq / (0.3 * Len + 1e-3));
				const double Err = FMath::Abs((Q - P0).Dot(W) - Want);
				const double Score = Ds / StepLen - 0.9 * Err / StepLen;
				if (Score > BestScore) { BestScore = Score; Best = Nb; }
			}
			if (Best < 0) break;
			Visited.Add(Best);
			OutPath.Add(Best);
			Cur = Best;
		}
	}

	int32 SplitAlongPath(FDynamicMesh3& M, const TArray<int32>& Path, const FVector3d& SideN, bool bSplitFirst, TMap<int32, int32>* OutNewVerts)
	{
		int32 Splits = 0;
		for (int32 I = bSplitFirst ? 0 : 1; I < Path.Num() - 1; ++I)
		{
			const int32 V = Path[I], Nx = Path[I + 1];
			if (!M.IsVertex(V) || !M.IsVertex(Nx)) break;
			const int32 ENext = M.FindEdge(V, Nx);
			if (ENext == IndexConstants::InvalidID) break;
			const int32 EPrev = I > 0 ? M.FindEdge(V, Path[I - 1]) : IndexConstants::InvalidID;
			const FVector3d Pv = M.GetVertex(V);
			const FVector3d Side = SideN.Cross(M.GetVertex(Nx) - Pv);
			const FIndex2i Et = M.GetEdgeT(ENext);
			int32 TL = -1;
			for (int32 K = 0; K < 2; ++K)
			{
				const int32 T = Et[K];
				if (T < 0) continue;
				const int32 O = IndexUtil::FindTriOtherVtx(V, Nx, M.GetTriangle(T));
				if (O >= 0 && (M.GetVertex(O) - Pv).Dot(Side) > 0) { TL = T; break; }
			}
			if (TL < 0) break;
			// left fan around V: flood across edges incident to V, never across the chain edges
			TArray<int32> Left;
			Left.Add(TL);
			for (int32 Q = 0; Q < Left.Num() && Left.Num() < 64; ++Q)
			{
				const FIndex3i E = M.GetTriEdges(Left[Q]);
				for (int32 K = 0; K < 3; ++K)
				{
					if (E[K] == ENext || E[K] == EPrev) continue;
					const FIndex2i Ev = M.GetEdgeV(E[K]);
					if (Ev.A != V && Ev.B != V) continue;
					const FIndex2i Tt = M.GetEdgeT(E[K]);
					const int32 Other = Tt.A == Left[Q] ? Tt.B : Tt.A;
					if (Other >= 0 && !Left.Contains(Other)) Left.Add(Other);
				}
			}
			if (M.SplitVertexWouldLeaveIsolated(V, Left)) break;   // the chain did not separate the fan
			DynamicMeshInfo::FVertexSplitInfo Info;
			if (M.SplitVertex(V, Left, Info) != EMeshResult::Ok) break;
			if (OutNewVerts) OutNewVerts->Add(V, Info.NewVertex);
			++Splits;
		}
		return Splits;
	}

	void MakeDisc(FDynamicMesh3& Out, const FDynamicMesh3& Like, const FFrame& Frame, double R, double Th, int32 FaceMat, int32 SideMat, FRandomStream& Rng)
	{
		InitLike(Out, Like);
		TArray<FVector3d> Pts;
		const int32 Seg = 10;
		for (int32 Side = 0; Side < 2; ++Side)
			for (int32 I = 0; I < Seg; ++I)
			{
				const double A = 2.0 * UE_DOUBLE_PI * (I + 0.25 * Rng.FRandRange(-1.f, 1.f)) / Seg;
				const double Rr = R * Rng.FRandRange(0.9f, 1.0f);
				Pts.Add(Frame.FromLocal(FVector3d(FMath::Cos(A) * Rr, FMath::Sin(A) * Rr, (Side ? 0.5 : -0.5) * Th)));
			}
		TConvexHull3<double> Hull;
		if (!Hull.Solve(TArrayView<const FVector3d>(Pts))) return;
		TArray<int32> Vid;
		for (const FVector3d& P : Pts) Vid.Add(Out.AppendVertex(P));
		FPatch Pa(Out);
		Pa.Frame = Frame;
		Pa.bFlat = true;
		double Vol = 0;
		const FVector3d Ctr = Frame.O;
		for (const FIndex3i& T : Hull.GetTriangles()) Vol += (Pts[T.A] - Ctr).Dot((Pts[T.B] - Ctr).Cross(Pts[T.C] - Ctr));
		const bool bFlip = Vol > 0;
		for (const FIndex3i& T : Hull.GetTriangles())
		{
			const FVector3d N = (Pts[T.C] - Pts[T.A]).Cross(Pts[T.B] - Pts[T.A]).GetSafeNormal() * (bFlip ? -1.0 : 1.0);
			Pa.MatID = FMath::Abs(N.Dot(Frame.N)) > 0.7 ? FaceMat : SideMat;
			if (bFlip) Pa.Add(Vid[T.A], Vid[T.C], Vid[T.B]); else Pa.Add(Vid[T.A], Vid[T.B], Vid[T.C]);
		}
		Pa.Finish();
		TArray<int32> Unused;
		for (int32 V : Out.VertexIndicesItr()) if (Out.GetVtxEdgeCount(V) == 0) Unused.Add(V);
		for (int32 V : Unused) Out.RemoveVertex(V);
	}

	void Components(const FDynamicMesh3& M, const TArray<int32>* Tris, TArray<TArray<int32>>& Out)
	{
		Out.Reset();
		TSet<int32> Allowed;
		if (Tris) for (int32 T : *Tris) if (M.IsTriangle(T)) Allowed.Add(T);
		TSet<int32> Seen;
		auto Visit = [&](int32 Seed)
		{
			if (Seen.Contains(Seed)) return;
			TArray<int32>& Comp = Out.AddDefaulted_GetRef();
			Comp.Add(Seed);
			Seen.Add(Seed);
			for (int32 Q = 0; Q < Comp.Num(); ++Q)
			{
				const FIndex3i Nb = M.GetTriNeighbourTris(Comp[Q]);
				for (int32 K = 0; K < 3; ++K)
				{
					const int32 T = Nb[K];
					if (T < 0 || Seen.Contains(T) || (Tris && !Allowed.Contains(T))) continue;
					Seen.Add(T);
					Comp.Add(T);
				}
			}
		};
		if (Tris) { for (int32 T : Allowed) Visit(T); }
		else { for (int32 T : M.TriangleIndicesItr()) Visit(T); }
	}

	double Volume(const FDynamicMesh3& Mesh, FVector3d* OutCentroid)
	{
		double V = 0;
		FVector3d C = FVector3d::Zero();
		for (int32 T : Mesh.TriangleIndicesItr())
		{
			FVector3d A, B, D;
			Mesh.GetTriVertices(T, A, B, D);
			const double Vt = A.Dot(B.Cross(D)) / 6.0;
			V += Vt;
			C += (A + B + D) * (Vt / 4.0);
		}
		const FAxisAlignedBox3d Bx = Bounds(Mesh);
		if (FMath::Abs(V) < 1e-9 || !(Bx.Volume() > 0) || FMath::Abs(V) > Bx.Volume() * 1.01)
		{
			if (OutCentroid) *OutCentroid = Bx.Center();
			return FMath::Max(Bx.Volume() * 0.3, Area(Mesh) * 0.2);   // open / degenerate: rough shell-ish estimate
		}
		if (OutCentroid) *OutCentroid = C / V;
		return FMath::Abs(V);
	}

	FAxisAlignedBox3d Bounds(const FDynamicMesh3& Mesh)
	{
		FAxisAlignedBox3d B = FAxisAlignedBox3d::Empty();
		for (int32 V : Mesh.VertexIndicesItr()) B.Contain(Mesh.GetVertex(V));
		return B;
	}

	double Area(const FDynamicMesh3& Mesh)
	{
		double A = 0;
		for (int32 T : Mesh.TriangleIndicesItr()) A += Mesh.GetTriArea(T);
		return A;
	}

	// ───────────────────────────── plane clipping / caps ─────────────────────────────
	bool ClipKeepNegative(FDynamicMesh3& M, const FVector3d& O, const FVector3d& N, int32 CapMat, TArray<int32>* OutCap)
	{
		// quick classification
		bool bAnyPos = false, bAnyNeg = false;
		for (int32 V : M.VertexIndicesItr())
		{
			const double S = (M.GetVertex(V) - O).Dot(N);
			if (S > 1e-6) bAnyPos = true; else if (S < -1e-6) bAnyNeg = true;
			if (bAnyPos && bAnyNeg) break;
		}
		if (!bAnyPos) return M.TriangleCount() > 0;
		if (!bAnyNeg) { M = FDynamicMesh3(); return false; }
		FMeshPlaneCut Cut(&M, O, N);
		Cut.UVScaleFactor = 1.f / 50.f;
		if (!Cut.Cut()) return M.TriangleCount() > 0;
		Cut.HoleFill([](const FGeneralPolygon2d& Poly) { return ConstrainedDelaunayTriangulate<double>(Poly); }, false, -1, CapMat);
		for (const TArray<int>& Fill : Cut.HoleFillTriangles)
		{
			for (int T : Fill)
			{
				FillUnset(M, T);
				if (OutCap) OutCap->Add(T);
			}
		}
		return M.TriangleCount() > 0;
	}

	void RoughenCap(FDynamicMesh3& M, const TArray<int32>& CapTris, const FFrame& Frame, const FNoise& Noise, double Amp, double Scale, double Spiky, double Elong, int32 MaxSplits)
	{
		if (CapTris.Num() == 0 || Amp <= 0) return;
		TSet<int32> Cap;
		for (int32 T : CapTris) if (M.IsTriangle(T)) Cap.Add(T);
		// refine the cap so the height field has samples
		const double H = FMath::Max(Scale * 0.75, 0.35);
		for (int32 Pass = 0, Splits = 0; Pass < 8 && Splits < MaxSplits; ++Pass)
		{
			TArray<int32> Long;
			for (int32 T : Cap)
			{
				const FIndex3i E = M.GetTriEdges(T);
				for (int32 K = 0; K < 3; ++K)
				{
					FVector3d A, B;
					M.GetEdgeV(E[K], A, B);
					if (FVector3d::Distance(A, B) > H) Long.AddUnique(E[K]);
				}
			}
			if (Long.Num() == 0) break;
			for (int32 E : Long)
			{
				if (!M.IsEdge(E) || Splits >= MaxSplits) continue;
				FVector3d A, B;
				M.GetEdgeV(E, A, B);
				if (FVector3d::Distance(A, B) <= H) continue;
				const FIndex2i Tr = M.GetEdgeT(E);
				DynamicMeshInfo::FEdgeSplitInfo Info;
				if (M.SplitEdge(E, Info, 0.5) != EMeshResult::Ok) continue;
				++Splits;
				if (Cap.Contains(Tr.A)) Cap.Add(Info.NewTriangles.A);
				if (Tr.B >= 0 && Cap.Contains(Tr.B)) Cap.Add(Info.NewTriangles.B);
			}
		}
		// rim = edges between cap and non-cap (or open)
		TArray<TPair<FVector2d, FVector2d>> Rim;
		TSet<int32> RimV;
		for (int32 T : Cap)
		{
			const FIndex3i E = M.GetTriEdges(T);
			for (int32 K = 0; K < 3; ++K)
			{
				const FIndex2i Tr = M.GetEdgeT(E[K]);
				const int32 Other = Tr.A == T ? Tr.B : Tr.A;
				if (Other >= 0 && Cap.Contains(Other)) continue;
				const FIndex2i Ev = M.GetEdgeV(E[K]);
				RimV.Add(Ev.A); RimV.Add(Ev.B);
				const FVector3d A = Frame.ToLocal(M.GetVertex(Ev.A)), B = Frame.ToLocal(M.GetVertex(Ev.B));
				Rim.Add(TPair<FVector2d, FVector2d>(FVector2d(A.X, A.Y), FVector2d(B.X, B.Y)));
			}
		}
		TSet<int32> Inner;
		for (int32 T : Cap) { const FIndex3i V = M.GetTriangle(T); for (int32 K = 0; K < 3; ++K) if (!RimV.Contains(V[K])) Inner.Add(V[K]); }
		const double Taper = FMath::Max(Scale * 0.9, 0.3);
		for (int32 V : Inner)
		{
			const FVector3d L = Frame.ToLocal(M.GetVertex(V));
			const FVector2d P2(L.X, L.Y);
			double DMin = 1e18;
			for (const auto& S : Rim)
			{
				const FVector2d AB = S.Value - S.Key;
				const double T = FMath::Clamp((P2 - S.Key).Dot(AB) / FMath::Max(AB.SquaredLength(), 1e-12), 0.0, 1.0);
				DMin = FMath::Min(DMin, (S.Key + AB * T - P2).SquaredLength());
			}
			const double Tp = FMath::SmoothStep(0.0, Taper, FMath::Sqrt(DMin));
			const FVector3d Q(L.X / Scale, L.Y / (Scale * FMath::Max(Elong, 0.2)), 0.37);
			double Nz = Noise.Fbm3(Q, 3);
			Nz = FMath::Sign(Nz) * FMath::Pow(FMath::Abs(Nz) * 1.6, Spiky);
			M.SetVertex(V, M.GetVertex(V) + Frame.N * (Amp * Tp * FMath::Clamp(Nz, -1.5, 1.5)));
		}
		TArray<int32> CapArr = Cap.Array();
		if (CapArr.Num() > 0) Reskin(M, CapArr, TriMaterial(M, CapArr[0]), Frame, 50.0, false);
	}

	// ───────────────────────────── procedural chunk ─────────────────────────────
	void MakeChunk(FDynamicMesh3& Out, const FDynamicMesh3& Like, const FFrame& Frame, const FVector3d& HalfSize, int32 OuterMat, int32 InnerMat, FRandomStream& Rng)
	{
		InitLike(Out, Like);
		TArray<FVector3d> Pts;
		for (int32 I = 0; I < 14; ++I)
		{
			const FVector3d D = FVector3d(Rng.GetUnitVector()).GetSafeNormal();
			const double R = Rng.FRandRange(0.65f, 1.0f);
			Pts.Add(Frame.FromLocal(FVector3d(D.X * HalfSize.X * R, D.Y * HalfSize.Y * R, D.Z * HalfSize.Z * R)));
		}
		TConvexHull3<double> Hull;
		if (!Hull.Solve(TArrayView<const FVector3d>(Pts))) return;
		TArray<int32> Vid;
		for (const FVector3d& P : Pts) Vid.Add(Out.AppendVertex(P));
		FPatch P(Out);
		P.Frame = Frame;
		P.bFlat = true;
		// UE orientation: outward normal = (C-A) x (B-A), i.e. negative right-handed signed volume
		double Vol = 0;
		const FVector3d Ctr = Frame.O;
		for (const FIndex3i& T : Hull.GetTriangles()) Vol += (Pts[T.A] - Ctr).Dot((Pts[T.B] - Ctr).Cross(Pts[T.C] - Ctr));
		const bool bFlip = Vol > 0;
		for (const FIndex3i& T : Hull.GetTriangles())
		{
			const FVector3d N = (Pts[T.C] - Pts[T.A]).Cross(Pts[T.B] - Pts[T.A]).GetSafeNormal() * (bFlip ? -1.0 : 1.0);
			P.MatID = N.Dot(Frame.N) > 0.55 ? OuterMat : InnerMat;
			if (bFlip) P.Add(Vid[T.A], Vid[T.C], Vid[T.B]); else P.Add(Vid[T.A], Vid[T.B], Vid[T.C]);
		}
		P.Finish();
		// drop unused hull-interior points
		TArray<int32> Unused;
		for (int32 V : Out.VertexIndicesItr()) if (Out.GetVtxEdgeCount(V) == 0) Unused.Add(V);
		for (int32 V : Unused) Out.RemoveVertex(V);
	}

	// ───────────────────────────── hit log attribute ─────────────────────────────
	class FBRHitLogAttribute : public FDynamicMeshAttributeBase
	{
	public:
		TArray<FHitRec> Hits;
		FDynamicMesh3* Parent = nullptr;
		explicit FBRHitLogAttribute(FDynamicMesh3* InParent) : Parent(InParent) {}
		virtual FDynamicMeshAttributeBase* MakeCopy(FDynamicMesh3* ParentIn) const override
		{
			FBRHitLogAttribute* A = new FBRHitLogAttribute(ParentIn);
			A->CopyParentClassData(*this);
			A->Hits = Hits;
			return A;
		}
		virtual FDynamicMeshAttributeBase* MakeNew(FDynamicMesh3* ParentIn) const override
		{
			FBRHitLogAttribute* A = new FBRHitLogAttribute(ParentIn);
			A->CopyParentClassData(*this);
			return A;
		}
		virtual void CompactInPlace(const FCompactMaps&) override {}
		virtual void Reparent(FDynamicMesh3* NewParent) override { Parent = NewParent; }
		virtual bool CopyThroughMapping(const FDynamicMeshAttributeBase* Source, const FMeshIndexMappings&) override
		{
			Hits = static_cast<const FBRHitLogAttribute*>(Source)->Hits;
			return true;
		}
		virtual bool Append(const FDynamicMeshAttributeBase& Source, const FDynamicMesh3::FAppendInfo&) override { return true; }
		virtual void AppendDefaulted(const FDynamicMesh3::FAppendInfo&) override {}
		virtual bool CopyOut(int, void*, int) const override { return false; }
		virtual bool CopyIn(int, void*, int) override { return false; }
		virtual TUniquePtr<FDynamicMeshAttributeChangeBase> NewBlankChange() const override { return MakeUnique<FDynamicMeshAttributeChangeBase>(); }
		virtual SIZE_T GetByteCount() const override { return Hits.GetAllocatedSize(); }
	};

	TArray<FHitRec>* GetHitLog(FDynamicMesh3& Mesh, bool bCreate)
	{
		static const FName Name("BRHitLog");
		if (!Mesh.HasAttributes()) { if (!bCreate) return nullptr; Mesh.EnableAttributes(); }
		FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (!A->HasAttachedAttribute(Name))
		{
			if (!bCreate) return nullptr;
			FBRHitLogAttribute* L = new FBRHitLogAttribute(&Mesh);
			L->SetName(Name);
			A->AttachAttribute(Name, L);
		}
		return &static_cast<FBRHitLogAttribute*>(A->GetAttachedAttribute(Name))->Hits;
	}

	const TArray<FHitRec>* GetHitLog(const FDynamicMesh3& Mesh)
	{
		static const FName Name("BRHitLog");
		const FDynamicMeshAttributeSet* A = Mesh.Attributes();
		if (!A || !A->HasAttachedAttribute(Name)) return nullptr;
		return &static_cast<const FBRHitLogAttribute*>(A->GetAttachedAttribute(Name))->Hits;
	}
}
}
