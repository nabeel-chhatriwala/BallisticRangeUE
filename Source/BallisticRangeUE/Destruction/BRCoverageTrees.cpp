// COVERAGE: trees. Model (worker) -> parts / hierarchy / trunk profile; hit policy (game thread) -> bark ray, terminal
// ballistics, cross-section rasters, snap / fell decisions; geometry jobs (worker) -> craters (ApplyDamage), breaks
// (SplitAtPlane), separated parts, render / query / hull / mass; apply (game thread) -> replacement component, rigid pieces,
// felling hinge. Numbers: Config/BRData/coverage.json "trees".
//
// Physics (sources):
//  - Green-wood strength (12 % MC values are higher): Wood Handbook, FPL-GTR-190 (2010), table 5-3a "green" columns, e.g.
//    ponderosa pine MOR 35 MPa / compression parallel 16.9 MPa, eastern white pine 34 / 16.8, Douglas-fir (coast) 53 / 26.1,
//    red oak 57 / 23.7. Defaults: conifers MOR 40 / comp. 20 MPa, broadleaves MOR 55 / 25 MPa.
//  - Green density (living stems, ~100 % moisture content): ~800-1000 kg/m3 for pines / firs (FPL-GTR-190 ch. 4: green mass
//    = basic SG x (1 + MC) x 1000; basic SG 0.38-0.45 for pines, MC 80-120 % in sapwood).
//  - Foliage mass: Jenkins et al. 2003 (Forest Science 49(1)) component ratio for softwoods
//    ratio = exp(-2.9584 + 4.4766 / dbh_cm) of above-ground biomass (~6 % at 30 cm dbh); hardwoods exp(-4.0813 + 5.8816 / dbh).
//  - Failure: remaining section of the member at the damaged station (rasterised) under the bending moment of everything it
//    carries (crown weight x offset of its centre of mass from the remaining wood's centroid + lean) plus axial compression:
//    N / (A fc) + M c / (I MOR) > 1, or less than severFrac of the section left (shattered through). A notch on the shooter's
//    side moves the remaining centroid away from him: the crown leans over the notch and the tree falls toward the shooter,
//    hinging on the remaining wood (constraint released at hingeBreakDeg) - the directional-felling mechanism.
#include "Destruction/BRCoverageImpl.h"

#include "Async/Async.h"
#include "HAL/LowLevelMemTracker.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDamageSurface.h"
#include "Destruction/BRDestructionFx.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/MeshIndexMappings.h"
#include "DynamicMesh/MeshTransforms.h"
#include "DynamicMeshEditor.h"
#include "DynamicSubmesh3.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "MeshQueries.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/ConvexElem.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "Water/BRWaterSubsystem.h"
#include "Weapon/BRFxSubsystem.h"


using namespace UE::Geometry;

// W11 FLOAT: leaf cards whose nearest part is the trunk had an attach height at the trunk base, so a felling cut never took
// them: they stayed at full height over the stump. Now they split by side of the cut like a snapped branch's cards.
static TAutoConsoleVariable<int32> CVarBRCovTrunkCards(TEXT("br.cov.TrunkCardsFall"), 1, TEXT("W11 FLOAT: 1 (default) = a trunk cut takes the trunk's own leaf cards above the cut with the falling top; 0 = old behaviour."));

namespace BRCoverage
{
// ─── model ───────────────────────────────────────────────────────────────────────────────────────────────────────────
bool FTreeModel::IsCardTri(int32 Tid) const
{
	const FDynamicMeshMaterialAttribute* Ma = Mesh.HasAttributes() ? Mesh.Attributes()->GetMaterialID() : nullptr;
	const int32 M = Ma ? Ma->GetValue(Tid) : 0;
	return CardMat.IsValidIndex(M) && CardMat[M] != 0;
}

double FTreeModel::TrunkRadiusAt(double Z) const
{
	if (BinRadius.Num() == 0)
	{
		return 10.0;
	}
	const int32 I = FMath::Clamp(FMath::FloorToInt32(Z / BinCm), 0, BinRadius.Num() - 1);
	return BinRadius[I];
}

FVector2d FTreeModel::TrunkCenterAt(double Z) const
{
	if (BinCenter.Num() == 0)
	{
		return FVector2d::Zero();
	}
	const int32 I = FMath::Clamp(FMath::FloorToInt32(Z / BinCm), 0, BinCenter.Num() - 1);
	return BinCenter[I];
}

namespace
{
struct FComp
{
	TArray<int32> Tris;
	TArray<int32> Verts;
	double Vol = 0.0;           // enclosed volume (open tubes: divergence of the sides x 1.5)
	FBox3d Box = FBox3d(ForceInit);
	FVector3d Centroid = FVector3d::Zero();
	FVector3d Axis = FVector3d::UnitZ();
	FVector3d E0 = FVector3d::Zero(), E1 = FVector3d::Zero();
	double R0 = 1.0, R1 = 1.0, Len = 0.0;
	bool bTrunkMat = false;
	double Area = 0.0;
};

int32 FindRoot(TArray<int32>& P, int32 X)
{
	while (P[X] != X)
	{
		P[X] = P[P[X]];
		X = P[X];
	}
	return X;
}

/** Connected components of the triangles selected by Pred (vertex sharing). */
void Components(const FDynamicMesh3& M, TFunctionRef<bool(int32)> Pred, TArray<FComp>& Out)
{
	TArray<int32> P;
	P.SetNumUninitialized(M.MaxVertexID());
	for (int32 I = 0; I < P.Num(); ++I)
	{
		P[I] = I;
	}
	for (const int32 T : M.TriangleIndicesItr())
	{
		if (!Pred(T))
		{
			continue;
		}
		const FIndex3i Tv = M.GetTriangle(T);
		const int32 A = FindRoot(P, Tv.A), B = FindRoot(P, Tv.B), C = FindRoot(P, Tv.C);
		P[B] = A;
		P[FindRoot(P, C)] = FindRoot(P, A);
	}
	TMap<int32, int32> RootComp;
	for (const int32 T : M.TriangleIndicesItr())
	{
		if (!Pred(T))
		{
			continue;
		}
		const int32 R = FindRoot(P, M.GetTriangle(T).A);
		int32* Ci = RootComp.Find(R);
		if (!Ci)
		{
			Ci = &RootComp.Add(R, Out.Num());
			Out.AddDefaulted();
		}
		Out[*Ci].Tris.Add(T);
	}
	for (FComp& C : Out)
	{
		TSet<int32> Vs;
		for (const int32 T : C.Tris)
		{
			const FIndex3i Tv = M.GetTriangle(T);
			Vs.Add(Tv.A);
			Vs.Add(Tv.B);
			Vs.Add(Tv.C);
			C.Area += M.GetTriArea(T);
		}
		C.Verts = Vs.Array();
		FVector3d S = FVector3d::Zero();
		for (const int32 V : C.Verts)
		{
			const FVector3d P3 = M.GetVertex(V);
			C.Box += P3;
			S += P3;
		}
		C.Centroid = S / FMath::Max(1, C.Verts.Num());
		double V = 0.0;
		bool bOpen = false;
		for (const int32 T : C.Tris)
		{
			FVector3d A, B, Cc;
			M.GetTriVertices(T, A, B, Cc);
			V += (A - C.Centroid).Dot((B - C.Centroid).Cross(Cc - C.Centroid)) / 6.0;
			if (!bOpen)
			{
				const FIndex3i E = M.GetTriEdges(T);
				bOpen = M.IsBoundaryEdge(E.A) || M.IsBoundaryEdge(E.B) || M.IsBoundaryEdge(E.C);
			}
		}
		// an open / branching surface can make the divergence sum meaningless: a member fills at most ~1/4 of its box
		const FVector3d Ext = C.Box.Max - C.Box.Min;
		C.Vol = FMath::Min(FMath::Abs(V) * (bOpen ? 1.5 : 1.0), 0.5 * Ext.X * Ext.Y * Ext.Z);
	}
}

/** Principal axis (power iteration on the covariance), the two ends and their radii. */
void Skeleton(const FDynamicMesh3& M, FComp& C)
{
	double Cxx = 0, Cxy = 0, Cxz = 0, Cyy = 0, Cyz = 0, Czz = 0;
	for (const int32 V : C.Verts)
	{
		const FVector3d D = M.GetVertex(V) - C.Centroid;
		Cxx += D.X * D.X;
		Cxy += D.X * D.Y;
		Cxz += D.X * D.Z;
		Cyy += D.Y * D.Y;
		Cyz += D.Y * D.Z;
		Czz += D.Z * D.Z;
	}
	FVector3d A = C.Box.GetExtent().X >= C.Box.GetExtent().Y && C.Box.GetExtent().X >= C.Box.GetExtent().Z ? FVector3d::UnitX()
	              : (C.Box.GetExtent().Y >= C.Box.GetExtent().Z ? FVector3d::UnitY() : FVector3d::UnitZ());
	for (int32 It = 0; It < 24; ++It)
	{
		const FVector3d N(Cxx * A.X + Cxy * A.Y + Cxz * A.Z, Cxy * A.X + Cyy * A.Y + Cyz * A.Z, Cxz * A.X + Cyz * A.Y + Czz * A.Z);
		const double L = N.Length();
		if (L < 1e-12)
		{
			break;
		}
		A = N / L;
	}
	double TMin = TNumericLimits<double>::Max(), TMax = -TNumericLimits<double>::Max();
	for (const int32 V : C.Verts)
	{
		const double T = (M.GetVertex(V) - C.Centroid).Dot(A);
		TMin = FMath::Min(TMin, T);
		TMax = FMath::Max(TMax, T);
	}
	C.Axis = A;
	C.Len = FMath::Max(0.1, TMax - TMin);
	const double Band = 0.15 * C.Len;
	double R0 = 0, R1 = 0;
	int32 N0 = 0, N1 = 0;
	FVector3d S0 = FVector3d::Zero(), S1 = FVector3d::Zero();
	for (const int32 V : C.Verts)
	{
		const FVector3d P = M.GetVertex(V);
		const double T = (P - C.Centroid).Dot(A);
		const double R = ((P - C.Centroid) - A * T).Length();
		if (T < TMin + Band)
		{
			R0 += R;
			S0 += C.Centroid + A * T;
			++N0;
		}
		if (T > TMax - Band)
		{
			R1 += R;
			S1 += C.Centroid + A * T;
			++N1;
		}
	}
	C.E0 = N0 ? S0 / N0 : C.Centroid + A * TMin;
	C.E1 = N1 ? S1 / N1 : C.Centroid + A * TMax;
	C.R0 = N0 ? FMath::Max(0.2, R0 / N0) : 1.0;
	C.R1 = N1 ? FMath::Max(0.2, R1 / N1) : 1.0;
}

double SegDist(const FVector3d& P, const FVector3d& A, const FVector3d& B, double* OutT = nullptr)
{
	const FVector3d Ab = B - A;
	const double L2 = Ab.SquaredLength();
	const double T = L2 > 1e-12 ? FMath::Clamp((P - A).Dot(Ab) / L2, 0.0, 1.0) : 0.0;
	if (OutT)
	{
		*OutT = T;
	}
	return (P - (A + Ab * T)).Length();
}

/** Closest distance between segments P0P1 and Q0Q1; OutS = parameter on P (0..1). */
double SegSegDist(const FVector3d& P0, const FVector3d& P1, const FVector3d& Q0, const FVector3d& Q1, double& OutS)
{
	const FVector3d D1 = P1 - P0, D2 = Q1 - Q0, R = P0 - Q0;
	const double A = D1.SquaredLength(), E = D2.SquaredLength(), F = D2.Dot(R);
	double S = 0, T = 0;
	if (A <= 1e-12 && E <= 1e-12)
	{
		OutS = 0;
		return R.Length();
	}
	if (A <= 1e-12)
	{
		T = FMath::Clamp(F / E, 0.0, 1.0);
	}
	else
	{
		const double C = D1.Dot(R);
		if (E <= 1e-12)
		{
			S = FMath::Clamp(-C / A, 0.0, 1.0);
		}
		else
		{
			const double B = D1.Dot(D2), Den = A * E - B * B;
			S = Den > 1e-12 ? FMath::Clamp((B * F - C * E) / Den, 0.0, 1.0) : 0.0;
			T = (B * S + F) / E;
			if (T < 0.0)
			{
				T = 0.0;
				S = FMath::Clamp(-C / A, 0.0, 1.0);
			}
			else if (T > 1.0)
			{
				T = 1.0;
				S = FMath::Clamp((B - C) / A, 0.0, 1.0);
			}
		}
	}
	OutS = S;
	return ((P0 + D1 * S) - (Q0 + D2 * T)).Length();
}
}

double PartWoodFloored(const FPart& Pt)
{
	if (Pt.Kind != EPart::Branch)
	{
		return Pt.WoodCm3;
	}
	// base radius capped at 8 % of the length + 1 cm against mis-measured junctions
	const double Rb = FMath::Min(Pt.RadiusBase, 0.08 * Pt.Length + 1.0), Rt = FMath::Min(Pt.RadiusTip, Rb);
	return FMath::Max(Pt.WoodCm3, PI / 3.0 * Pt.Length * (Rb * Rb + Rb * Rt + Rt * Rt));
}

void BuildStemTable(FTreeModel& M)
{
	// the bark cut by horizontal planes every StemStepCm up to 4 m: each closed loop of the cut is one stem; its perimeter
	// / pi is that stem's diameter (a twin-stemmed broadleaf is two stems, not one fat one)
	M.StemD.Reset();
	const int32 NH = FMath::Clamp(FMath::CeilToInt(FMath::Min(400.0, M.TopZ > 0 ? M.TopZ : 400.0) / M.StemStepCm), 1, 60);
	M.StemD.SetNum(NH + 1);
	for (int32 Hi = 1; Hi <= NH; ++Hi)
	{
		const double H = Hi * M.StemStepCm;
		TArray<TPair<FVector2d, FVector2d>> Seg;
		for (const int32 T : M.Mesh.TriangleIndicesItr())
		{
			if (M.IsCardTri(T))
			{
				continue;
			}
			FVector3d V[3];
			M.Mesh.GetTriVertices(T, V[0], V[1], V[2]);
			FVector2d Pts[2];
			int32 N = 0;
			for (int32 E = 0; E < 3 && N < 2; ++E)
			{
				const FVector3d& A = V[E];
				const FVector3d& B = V[(E + 1) % 3];
				if ((A.Z - H) * (B.Z - H) < 0.0)
				{
					const double Tt = (H - A.Z) / (B.Z - A.Z);
					Pts[N++] = FVector2d(A.X + (B.X - A.X) * Tt, A.Y + (B.Y - A.Y) * Tt);
				}
			}
			if (N == 2)
			{
				Seg.Add(TPair<FVector2d, FVector2d>(Pts[0], Pts[1]));
			}
		}
		// loops: segments joined through shared (welded) end points
		TMap<FIntPoint, int32> Weld;
		TArray<int32> Par;
		auto Key = [](const FVector2d& P) { return FIntPoint(FMath::RoundToInt32(P.X * 10.0), FMath::RoundToInt32(P.Y * 10.0)); };
		auto Node = [&](const FVector2d& P)
		{
			const FIntPoint K = Key(P);
			if (const int32* I = Weld.Find(K))
			{
				return *I;
			}
			const int32 I = Par.Add(Par.Num());
			Weld.Add(K, I);
			return I;
		};
		auto Find = [&Par](int32 X)
		{
			while (Par[X] != X)
			{
				Par[X] = Par[Par[X]];
				X = Par[X];
			}
			return X;
		};
		TArray<int32> SegA;
		for (const TPair<FVector2d, FVector2d>& S : Seg)
		{
			const int32 A = Node(S.Key), B = Node(S.Value);
			SegA.Add(A);
			Par[Find(B)] = Find(A);
		}
		TMap<int32, double> Perim;
		TMap<int32, FBox2D> LoopBox;
		for (int32 K = 0; K < Seg.Num(); ++K)
		{
			const int32 R = Find(SegA[K]);
			Perim.FindOrAdd(R) += (Seg[K].Value - Seg[K].Key).Length();
			FBox2D& Bx = LoopBox.FindOrAdd(R, FBox2D(ForceInit));
			Bx += FVector2D(Seg[K].Key);
			Bx += FVector2D(Seg[K].Value);
		}
		for (const TPair<int32, double>& Kv : Perim)
		{
			// a clean stem: perimeter / pi; a cut that also caught sprouts / twigs welded to the bark has a long, ragged
			// perimeter around a stem-sized box: the box's mean width is the stem
			const FVector2D Bs = LoopBox[Kv.Key].GetSize();
			const double D = FMath::Min(Kv.Value / PI, 0.5 * (Bs.X + Bs.Y));
			if (D > 4.0)
			{
				M.StemD[Hi].Add(D);
			}
		}
	}
	double Raw = 0.0, Floored = 0.0;
	for (const FPart& P : M.Parts)
	{
		Raw += P.Kind == EPart::Branch ? P.WoodCm3 : 0.0;
		Floored += P.Kind == EPart::Branch ? PartWoodFloored(P) : 0.0;
	}
	const double Trunk = M.Parts.Num() > 0 ? M.Parts[0].WoodCm3 : 0.0;
	M.WoodFloorK = Floored + Trunk > 0.0 ? (Raw + Trunk) / (Floored + Trunk) : 1.0;
}

void BuildTreeModel(FTreeModel& M, const TArray<uint8>& TrunkMat)
{
	const double T0 = FPlatformTime::Seconds();
	const FDynamicMesh3& Mesh = M.Mesh;
	const FDynamicMeshMaterialAttribute* Ma = Mesh.HasAttributes() ? Mesh.Attributes()->GetMaterialID() : nullptr;
	auto MatOf = [Ma](int32 T) { return Ma ? Ma->GetValue(T) : 0; };
	auto IsCard = [&](int32 T) { const int32 Mi = MatOf(T); return M.CardMat.IsValidIndex(Mi) && M.CardMat[Mi] != 0; };
	TArray<FComp> Bark, Cards;
	Components(Mesh, [&](int32 T) { return !IsCard(T); }, Bark);
	Components(Mesh, [&](int32 T) { return IsCard(T); }, Cards);
	M.PartOfTri.Init(INDEX_NONE, Mesh.MaxTriangleID());
	if (Bark.Num() == 0)
	{
		M.Error = TEXT("no bark triangles");
		return;
	}
	FBox3d All(ForceInit);
	for (const FComp& C : Bark)
	{
		All += C.Box;
	}
	M.Height = FMath::Max(1.0, All.Max.Z - FMath::Min(0.0, All.Min.Z));
	const double H = M.Height;
	for (FComp& C : Bark)
	{
		Skeleton(Mesh, C);
		int32 NTrunk = 0;
		for (const int32 T : C.Tris)
		{
			const int32 Mi = MatOf(T);
			NTrunk += TrunkMat.IsValidIndex(Mi) && TrunkMat[Mi] ? 1 : 0;
		}
		C.bTrunkMat = NTrunk * 2 > C.Tris.Num();
	}
	const bool bAnyTrunkMat = Bark.ContainsByPredicate([](const FComp& C) { return C.bTrunkMat; });
	// trunk column: vertical parts standing near the axis, stacked from the ground up (trunk-material parts when the
	// mesh names them, else any bark); low trunk-material parts off the axis are root flares (never fall)
	TArray<int32> Column, Roots;
	const double Near = 0.06 * H + 30.0;
	auto Candidates = [&](bool bMatOnly)
	{
		TArray<int32> Out;
		for (int32 I = 0; I < Bark.Num(); ++I)
		{
			const FComp& C = Bark[I];
			const double Hz = C.Box.Max.Z - C.Box.Min.Z;
			const double Wxy = FMath::Max(C.Box.Max.X - C.Box.Min.X, C.Box.Max.Y - C.Box.Min.Y);
			const double Dxy = FVector2d(C.Centroid.X, C.Centroid.Y).Length();
			if ((!bMatOnly || C.bTrunkMat) && Dxy < Near && Hz > 0.6 * Wxy && C.Box.Min.Z < 0.6 * H)
			{
				Out.Add(I);
			}
		}
		Out.Sort([&Bark](int32 A, int32 B) { return Bark[A].Box.Min.Z < Bark[B].Box.Min.Z; });
		// stack from the lowest grounded one upward
		TArray<int32> Col;
		double Top = -1.0;
		for (const int32 I : Out)
		{
			if (Col.Num() == 0 ? Bark[I].Box.Min.Z < 0.08 * H + 30.0 : Bark[I].Box.Min.Z <= Top + 0.04 * H + 10.0)
			{
				Col.Add(I);
				Top = FMath::Max(Top, Bark[I].Box.Max.Z);
			}
		}
		return Col;
	};
	if (bAnyTrunkMat)
	{
		Column = Candidates(true);
	}
	if (Column.Num() == 0)
	{
		Column = Candidates(false);
	}
	if (Column.Num() == 0)
	{
		M.Error = TEXT("no grounded trunk");
		return;
	}
	for (int32 I = 0; I < Bark.Num(); ++I)
	{
		if (!Column.Contains(I) && Bark[I].Box.Max.Z < FMath::Max(0.1 * H, 60.0) && (Bark[I].bTrunkMat || !bAnyTrunkMat))
		{
			Roots.Add(I);
		}
	}
	// trunk part + profile
	FPart Trunk;
	Trunk.Kind = EPart::Trunk;
	TArray<FVector3d> TV;
	for (const int32 I : Column)
	{
		for (const int32 V : Bark[I].Verts)
		{
			TV.Add(Mesh.GetVertex(V));
		}
		for (const int32 T : Bark[I].Tris)
		{
			M.PartOfTri[T] = 0;
		}
		Trunk.NumTris += Bark[I].Tris.Num();
	}
	double ZTop = 0;
	for (const FVector3d& P : TV)
	{
		ZTop = FMath::Max(ZTop, P.Z);
	}
	M.TopZ = ZTop;
	M.BinCm = FMath::Clamp(ZTop / 160.0, 5.0, 25.0);
	const int32 NB = FMath::Max(1, FMath::CeilToInt32(ZTop / M.BinCm));
	TArray<TArray<FVector3d>> Bins;
	Bins.SetNum(NB);
	for (const FVector3d& P : TV)
	{
		Bins[FMath::Clamp(FMath::FloorToInt32(P.Z / M.BinCm), 0, NB - 1)].Add(P);
	}
	M.BinCenter.SetNum(NB);
	M.BinRadius.SetNum(NB);
	for (int32 B = 0; B < NB; ++B)
	{
		if (Bins[B].Num() < 3)
		{
			M.BinRadius[B] = -1;
			continue;
		}
		FVector2d C = FVector2d::Zero();
		for (const FVector3d& P : Bins[B])
		{
			C += FVector2d(P.X, P.Y);
		}
		C /= Bins[B].Num();
		TArray<double> R;
		for (const FVector3d& P : Bins[B])
		{
			R.Add((FVector2d(P.X, P.Y) - C).Length());
		}
		R.Sort();
		M.BinCenter[B] = C;
		M.BinRadius[B] = FMath::Max(0.5, R[FMath::Min(R.Num() - 1, (R.Num() * 3) / 4)]);
	}
	for (int32 B = 0; B < NB; ++B)
	{
		if (M.BinRadius[B] < 0)
		{
			int32 K = 1;
			while (K < NB && (B - K < 0 || M.BinRadius[B - K] < 0) && (B + K >= NB || M.BinRadius[B + K] < 0))
			{
				++K;
			}
			const int32 S = B - K >= 0 && M.BinRadius[B - K] >= 0 ? B - K : FMath::Min(NB - 1, B + K);
			M.BinRadius[B] = M.BinRadius[S] >= 0 ? M.BinRadius[S] : 5.0;
			M.BinCenter[B] = M.BinCenter[S];
		}
	}
	for (int32 B = 0; B < NB; ++B)
	{
		Trunk.WoodCm3 += PI * M.BinRadius[B] * M.BinRadius[B] * M.BinCm;
	}
	Trunk.Base = FVector3d(M.BinCenter[0].X, M.BinCenter[0].Y, 0);
	Trunk.Tip = FVector3d(M.BinCenter.Last().X, M.BinCenter.Last().Y, ZTop);
	Trunk.Axis = (Trunk.Tip - Trunk.Base).GetSafeNormal();
	Trunk.Length = ZTop;
	Trunk.RadiusBase = M.BinRadius[0];
	Trunk.RadiusTip = M.BinRadius.Last();
	M.Parts.Add(Trunk);
	M.Trunk = 0;
	// every other bark component: a branch / limb (or a root flare that never falls)
	TArray<int32> CompPart;
	CompPart.Init(INDEX_NONE, Bark.Num());
	for (const int32 I : Column)
	{
		CompPart[I] = 0;
	}
	for (int32 I = 0; I < Bark.Num(); ++I)
	{
		if (CompPart[I] != INDEX_NONE)
		{
			continue;
		}
		FPart P;
		P.Kind = Roots.Contains(I) ? EPart::Root : EPart::Branch;
		P.Base = Bark[I].E0;
		P.Tip = Bark[I].E1;
		P.RadiusBase = Bark[I].R0;
		P.RadiusTip = Bark[I].R1;
		P.Length = Bark[I].Len;
		P.Axis = (P.Tip - P.Base).GetSafeNormal();
		P.WoodCm3 = Bark[I].Vol;
		P.Centroid = Bark[I].Centroid;
		P.NumTris = Bark[I].Tris.Num();
		CompPart[I] = M.Parts.Add(P);
		for (const int32 T : Bark[I].Tris)
		{
			M.PartOfTri[T] = CompPart[I];
		}
	}
	M.PartVerts.SetNum(M.Parts.Num());
	for (int32 I = 0; I < Bark.Num(); ++I)
	{
		if (M.PartVerts.IsValidIndex(CompPart[I]))
		{
			M.PartVerts[CompPart[I]].Append(Bark[I].Verts);
		}
	}
	{
		FVector3d S = FVector3d::Zero();
		for (const int32 V : M.PartVerts[0])
		{
			S += Mesh.GetVertex(V);
		}
		M.Parts[0].Centroid = M.PartVerts[0].Num() ? S / M.PartVerts[0].Num() : FVector3d::Zero();
	}
	// hierarchy: greedy growth from the trunk; a part hangs on the member its nearer end touches (capsule distance)
	auto DistToPart = [&M](const FVector3d& E, int32 J) -> double
	{
		const FPart& Pj = M.Parts[J];
		if (Pj.Kind == EPart::Trunk)
		{
			const double Z = FMath::Clamp(E.Z, 0.0, M.TopZ);
			const double Dxy = (FVector2d(E.X, E.Y) - M.TrunkCenterAt(Z)).Length() - M.TrunkRadiusAt(Z);
			const double Dz = E.Z > M.TopZ ? E.Z - M.TopZ : (E.Z < 0 ? -E.Z : 0.0);
			return FMath::Max(0.0, FMath::Sqrt(FMath::Square(FMath::Max(0.0, Dxy)) + Dz * Dz));
		}
		double T = 0;
		const double D = SegDist(E, Pj.Base, Pj.Tip, &T);
		return FMath::Max(0.0, D - FMath::Lerp(Pj.RadiusBase, Pj.RadiusTip, T));
	};
	const int32 NP = M.Parts.Num();
	TArray<double> BestD;
	TArray<int32> BestJ, BestEnd;
	TArray<uint8> In;
	BestD.Init(TNumericLimits<double>::Max(), NP);
	BestJ.Init(INDEX_NONE, NP);
	BestEnd.Init(0, NP);
	In.Init(0, NP);
	In[0] = 1;
	auto Relax = [&](int32 J)
	{
		for (int32 I = 1; I < NP; ++I)
		{
			if (In[I])
			{
				continue;
			}
			const double D0 = DistToPart(M.Parts[I].Base, J), D1 = DistToPart(M.Parts[I].Tip, J);
			const double D = FMath::Min(D0, D1);
			if (D < BestD[I])
			{
				BestD[I] = D;
				BestJ[I] = J;
				BestEnd[I] = D1 < D0 ? 1 : 0;
			}
		}
	};
	Relax(0);
	for (int32 Step = 1; Step < NP; ++Step)
	{
		int32 Pick = INDEX_NONE;
		double D = TNumericLimits<double>::Max();
		for (int32 I = 1; I < NP; ++I)
		{
			if (!In[I] && BestD[I] < D)
			{
				D = BestD[I];
				Pick = I;
			}
		}
		if (Pick == INDEX_NONE)
		{
			break;
		}
		In[Pick] = 1;
		FPart& P = M.Parts[Pick];
		P.Parent = BestJ[Pick];
		if (BestEnd[Pick] == 1)
		{
			Swap(P.Base, P.Tip);
			Swap(P.RadiusBase, P.RadiusTip);
			P.Axis = -P.Axis;
		}
		M.Parts[P.Parent].Children.Add(Pick);
		Relax(Pick);
	}
	// cards: each card cluster hangs on the nearest bark part; one Cards part per bark part
	TArray<int32> CardsOf;
	CardsOf.Init(INDEX_NONE, NP);
	for (const FComp& C : Cards)
	{
		int32 Best = 0;
		double BestDist = DistToPart(C.Centroid, 0);
		for (int32 J = 1; J < NP; ++J)
		{
			const FPart& Pj = M.Parts[J];
			// cheap reject: bounding distance of the capsule
			const FVector3d Mid = 0.5 * (Pj.Base + Pj.Tip);
			if ((C.Centroid - Mid).Length() - 0.5 * Pj.Length - Pj.RadiusBase > BestDist)
			{
				continue;
			}
			const double D = DistToPart(C.Centroid, J);
			if (D < BestDist)
			{
				BestDist = D;
				Best = J;
			}
		}
		int32& Cp = CardsOf[Best];
		if (Cp == INDEX_NONE)
		{
			FPart P;
			P.Kind = EPart::Cards;
			P.Parent = Best;
			P.Base = M.Parts[Best].Base;
			P.Tip = M.Parts[Best].Tip;
			P.Axis = M.Parts[Best].Axis;
			Cp = M.Parts.Add(P);
			M.Parts[Best].Children.Add(Cp);
		}
		M.Parts[Cp].CardAreaCm2 += 0.5 * C.Area;   // one-sided (cards are double-sided quads)
		M.Parts[Cp].NumTris += C.Tris.Num();
		M.CardAreaCm2 += 0.5 * C.Area;
		M.NumCardTris += C.Tris.Num();
		for (const int32 T : C.Tris)
		{
			M.PartOfTri[T] = Cp;
		}
	}
	M.PartVerts.SetNum(M.Parts.Num());
	// attach heights (a trunk cut falls everything whose top-level ancestor meets the trunk above it)
	for (int32 I = 0; I < M.Parts.Num(); ++I)
	{
		FPart& P = M.Parts[I];
		if (P.Kind == EPart::Trunk || P.Kind == EPart::Root)
		{
			P.AttachZ = 0;
			continue;
		}
		int32 A = I, Guard = 0;
		while (M.Parts[A].Parent != INDEX_NONE && M.Parts[A].Parent != 0 && Guard++ < 4096)
		{
			A = M.Parts[A].Parent;
		}
		P.AttachZ = M.Parts[A].Kind == EPart::Root ? 0.0 : M.Parts[A].Base.Z;
		if (P.Kind != EPart::Cards)
		{
			M.WoodCm3 += P.WoodCm3;
		}
	}
	M.WoodCm3 += M.Parts[0].WoodCm3;
	M.NumBark = Mesh.TriangleCount() - M.NumCardTris;
	for (const int32 T : Mesh.TriangleIndicesItr())
	{
		if (M.PartOfTri[T] == INDEX_NONE)
		{
			M.PartOfTri[T] = 0;
		}
	}
	M.Tree = MakeUnique<FDynamicMeshAABBTree3>(&M.Mesh, true);
	M.bOk = true;
	M.BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

bool LocalMemberAt(const FTreeModel& M, int32 Part, const FVector3d& PModel, double SearchR, FVector3d& OutCenter, FVector3d& OutAxis, double& OutRadius,
                   double* OutFracBeyond, FVector3d* OutCentroidBeyond)
{
	if (!M.PartVerts.IsValidIndex(Part) || !M.Parts.IsValidIndex(Part))
	{
		return false;
	}
	const TArray<int32>& Vs = M.PartVerts[Part];
	TArray<FVector3d> Near;
	const double R2 = SearchR * SearchR;
	for (const int32 V : Vs)
	{
		const FVector3d P = M.Mesh.GetVertex(V);
		if ((P - PModel).SquaredLength() < R2)
		{
			Near.Add(P);
		}
	}
	if (Near.Num() < 6)
	{
		return false;
	}
	FVector3d C = FVector3d::Zero();
	for (const FVector3d& P : Near)
	{
		C += P;
	}
	C /= Near.Num();
	double Cxx = 0, Cxy = 0, Cxz = 0, Cyy = 0, Cyz = 0, Czz = 0;
	for (const FVector3d& P : Near)
	{
		const FVector3d D = P - C;
		Cxx += D.X * D.X; Cxy += D.X * D.Y; Cxz += D.X * D.Z; Cyy += D.Y * D.Y; Cyz += D.Y * D.Z; Czz += D.Z * D.Z;
	}
	const FPart& Pt = M.Parts[Part];
	FVector3d A = (Pt.Tip - Pt.Base).GetSafeNormal();
	if (A.IsNearlyZero())
	{
		A = FVector3d::UnitZ();
	}
	for (int32 It = 0; It < 24; ++It)
	{
		const FVector3d N(Cxx * A.X + Cxy * A.Y + Cxz * A.Z, Cxy * A.X + Cyy * A.Y + Cyz * A.Z, Cxz * A.X + Cyz * A.Y + Czz * A.Z);
		const double L = N.Length();
		if (L < 1e-12)
		{
			break;
		}
		A = N / L;
	}
	if (A.Dot(Pt.Tip - Pt.Base) < 0.0)
	{
		A = -A;
	}
	TArray<double> Rs;
	for (const FVector3d& P : Near)
	{
		const FVector3d D = P - C;
		Rs.Add((D - A * D.Dot(A)).Length());
	}
	Rs.Sort();
	OutCenter = C;
	OutAxis = A;
	OutRadius = FMath::Max(0.3, Rs[Rs.Num() / 2]);
	if (OutFracBeyond || OutCentroidBeyond)
	{
		int32 N = 0;
		FVector3d S = FVector3d::Zero();
		for (const int32 V : Vs)
		{
			const FVector3d P = M.Mesh.GetVertex(V);
			if ((P - C).Dot(A) > 0.0)
			{
				++N;
				S += P;
			}
		}
		if (OutFracBeyond)
		{
			*OutFracBeyond = Vs.Num() ? static_cast<double>(N) / Vs.Num() : 0.0;
		}
		if (OutCentroidBeyond)
		{
			*OutCentroidBeyond = N ? S / N : C;
		}
	}
	return true;
}

// ─── cross-section raster ──────────────────────────────────────────────────────────────────────────────────────────────
void FSection::Init(int32 InPart, int32 InStation, const FVector3d& C, const FVector3d& Ax, double R)
{
	Part = InPart;
	Station = InStation;
	Center = C;
	Axis = Ax.GetSafeNormal();
	Radius = FMath::Max(0.3, R);
	U = (FMath::Abs(Axis.Z) < 0.9 ? FVector3d::UnitZ() : FVector3d::UnitX()).Cross(Axis).GetSafeNormal();
	V = Axis.Cross(U);
	Cells0 = 0;
	for (int32 J = 0; J < N; ++J)
	{
		for (int32 I = 0; I < N; ++I)
		{
			const double X = ((I + 0.5) / N * 2.0 - 1.0), Y = ((J + 0.5) / N * 2.0 - 1.0);
			Cells[J * N + I] = X * X + Y * Y <= 1.0 ? 1 : 0;
			Cells0 += Cells[J * N + I];
		}
	}
}

int32 FSection::Carve(const FVector3d& A, const FVector3d& B, double Ra, double Rb, double SlabHalfCm)
{
	int32 Removed = 0;
	const double Cs = 2.0 * Radius / N;
	for (int32 J = 0; J < N; ++J)
	{
		for (int32 I = 0; I < N; ++I)
		{
			uint8& Cl = Cells[J * N + I];
			if (!Cl)
			{
				continue;
			}
			const double X = ((I + 0.5) / N * 2.0 - 1.0) * Radius, Y = ((J + 0.5) / N * 2.0 - 1.0) * Radius;
			const FVector3d P = Center + U * X + V * Y;
			double S = 0;
			const double D = SegSegDist(A, B, P - Axis * SlabHalfCm, P + Axis * SlabHalfCm, S);
			if (D <= FMath::Lerp(Ra, Rb, S) + 0.35 * Cs)
			{
				Cl = 0;
				++Removed;
			}
		}
	}
	return Removed;
}

double FSection::AreaFrac() const
{
	int32 Nw = 0;
	for (int32 K = 0; K < N * N; ++K)
	{
		Nw += Cells[K];
	}
	return Cells0 > 0 ? static_cast<double>(Nw) / Cells0 : 0.0;
}

double FSection::AreaCm2() const
{
	int32 Nw = 0;
	for (int32 K = 0; K < N * N; ++K)
	{
		Nw += Cells[K];
	}
	const double Cs = 2.0 * Radius / N;
	return Nw * Cs * Cs;
}

FVector3d FSection::Centroid() const
{
	double Sx = 0, Sy = 0;
	int32 Nw = 0;
	for (int32 J = 0; J < N; ++J)
	{
		for (int32 I = 0; I < N; ++I)
		{
			if (Cells[J * N + I])
			{
				Sx += ((I + 0.5) / N * 2.0 - 1.0) * Radius;
				Sy += ((J + 0.5) / N * 2.0 - 1.0) * Radius;
				++Nw;
			}
		}
	}
	return Nw ? Center + U * (Sx / Nw) + V * (Sy / Nw) : Center;
}

double FSection::Modulus(const FVector3d& InPlaneDir, FVector3d* OutEdge) const
{
	const double Cs = 2.0 * Radius / N;
	const FVector3d C = Centroid();
	const double Cx = (C - Center).Dot(U), Cy = (C - Center).Dot(V);
	const double Dx = InPlaneDir.Dot(U), Dy = InPlaneDir.Dot(V);
	const double Dl = FMath::Max(1e-9, FMath::Sqrt(Dx * Dx + Dy * Dy));
	double I2 = 0, SMax = 0, SMin = 0;
	int32 Nw = 0;
	for (int32 J = 0; J < N; ++J)
	{
		for (int32 I = 0; I < N; ++I)
		{
			if (!Cells[J * N + I])
			{
				continue;
			}
			const double X = ((I + 0.5) / N * 2.0 - 1.0) * Radius - Cx, Y = ((J + 0.5) / N * 2.0 - 1.0) * Radius - Cy;
			const double S = (X * Dx + Y * Dy) / Dl;
			I2 += S * S;
			SMax = FMath::Max(SMax, S);
			SMin = FMath::Min(SMin, S);
			++Nw;
		}
	}
	if (Nw == 0)
	{
		if (OutEdge)
		{
			*OutEdge = Center;
		}
		return 0.0;
	}
	const double A = Cs * Cs;
	const double I = A * (I2 + Nw * Cs * Cs / 12.0);
	const double Cmax = FMath::Max(SMax, -SMin) + 0.5 * Cs;
	if (OutEdge)
	{
		*OutEdge = C + (U * Dx + V * Dy) / Dl * (SMax + 0.5 * Cs);
	}
	return I / FMath::Max(Cmax, 1e-6);
}

FTransform FTree::Frame() const
{
	if (const UDynamicMeshComponent* C = Comp.Get())
	{
		return C->GetComponentTransform();
	}
	return FTransform(InstanceWorld.GetRotation(), InstanceWorld.GetLocation());
}

// ─── worker job ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
using FMeshPtr = TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe>;

FVector3d ScalePt(const FVector3d& P, const FVector& S)
{
	return FVector3d(P.X * S.X, P.Y * S.Y, P.Z * S.Z);
}

/** Splits every edge longer than MaxEdge whose closest approach to the segment A-B is within Radius (repeated until none is
 *  left or MaxSplits): crater cuts on decimated members then remove small triangles only. */
void RefineAlongPath(FDynamicMesh3& M, const FVector3d& A, const FVector3d& B, double Radius, double MaxEdge, int32 MaxSplits)
{
	const FVector3d Ab = B - A;
	const double Ab2 = FMath::Max(Ab.SquaredLength(), 1e-9);
	auto SegDist = [&](const FVector3d& P, const FVector3d& Q)
	{
		// closest distance between segments P-Q and A-B, sampled along P-Q (edges are short next to the radius)
		double Best = TNumericLimits<double>::Max();
		for (int32 K = 0; K <= 8; ++K)
		{
			const FVector3d X = P + (Q - P) * (K / 8.0);
			const double T = FMath::Clamp((X - A).Dot(Ab) / Ab2, 0.0, 1.0);
			Best = FMath::Min(Best, (A + Ab * T - X).Length());
		}
		return Best;
	};
	int32 N = 0;
	for (int32 Pass = 0; Pass < 12 && N < MaxSplits; ++Pass)
	{
		TArray<int32> Long;
		for (const int32 E : M.EdgeIndicesItr())
		{
			const FIndex2i Ev = M.GetEdgeV(E);
			const FVector3d P = M.GetVertex(Ev.A), Q = M.GetVertex(Ev.B);
			if ((P - Q).SquaredLength() > MaxEdge * MaxEdge && SegDist(P, Q) <= Radius)
			{
				Long.Add(E);
			}
		}
		if (Long.Num() == 0)
		{
			break;
		}
		for (const int32 E : Long)
		{
			if (M.IsEdge(E))
			{
				FDynamicMesh3::FEdgeSplitInfo Info;
				if (M.SplitEdge(E, Info) == EMeshResult::Ok && ++N >= MaxSplits)
				{
					break;
				}
			}
		}
	}
}

/** Moves the Base triangles of Part into its own mesh (first edit of a member). */
FMeshPtr EnsureEdited(FDynamicMesh3& Base, TArray<int32>& BasePart, TMap<int32, FMeshPtr>& Edited, int32 Part)
{
	if (FMeshPtr* E = Edited.Find(Part))
	{
		return *E;
	}
	TArray<int32> Tris;
	for (const int32 T : Base.TriangleIndicesItr())
	{
		if (BasePart.IsValidIndex(T) && BasePart[T] == Part)
		{
			Tris.Add(T);
		}
	}
	FMeshPtr P = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
	if (Tris.Num() > 0)
	{
		FDynamicSubmesh3 Sub(&Base, Tris, static_cast<int>(EMeshComponents::All), true);
		*P = MoveTemp(Sub.GetSubmesh());
		for (const int32 T : Tris)
		{
			Base.RemoveTriangle(T, true, false);
		}
	}
	Edited.Add(Part, P);
	return P;
}

void SubtreeParts(const FTreeModel& M, int32 Root, TArray<int32>& Out)
{
	Out.Add(Root);
	for (int32 K = Out.Num() - 1; K < Out.Num(); ++K)
	{
		for (const int32 C : M.Parts[Out[K]].Children)
		{
			Out.AddUnique(C);
		}
	}
}

/** Render mesh, query snapshot, hulls, mass of a tree state. */
void Assemble(const FTreeModel& M, const FVector& S, const FDynamicMesh3& Base, const TArray<int32>& BasePart, const TMap<int32, FMeshPtr>& Edited,
              const TArray<uint8>& Alive, double Density, double FoliagePerCm2, int32 HullMaxPts, int32 MaxHulls, bool bFree, FDynamicMesh3& OutRender,
              TSharedPtr<FTreeSnap, ESPMode::ThreadSafe>& OutSnap, FKAggregateGeom& OutAgg, double& OutMass, FVector3d& OutCoM)
{
	OutRender = Base;
	TArray<int32> PartOf;
	PartOf.Init(INDEX_NONE, OutRender.MaxTriangleID());
	for (const int32 T : OutRender.TriangleIndicesItr())
	{
		PartOf[T] = BasePart.IsValidIndex(T) ? BasePart[T] : 0;
	}
	{
		FDynamicMeshEditor Ed(&OutRender);
		for (const TPair<int32, FMeshPtr>& E : Edited)
		{
			if (!E.Value.IsValid() || E.Value->TriangleCount() == 0 || !Alive.IsValidIndex(E.Key) || !Alive[E.Key])
			{
				continue;
			}
			FMeshIndexMappings Map;
			Ed.AppendMesh(E.Value.Get(), Map);
			PartOf.SetNum(OutRender.MaxTriangleID());
			for (const int32 T : E.Value->TriangleIndicesItr())
			{
				const int32 Nt = Map.GetNewTriangle(T);
				if (Nt >= 0)
				{
					if (!PartOf.IsValidIndex(Nt))
					{
						PartOf.SetNum(Nt + 1);
					}
					PartOf[Nt] = E.Key;
				}
			}
		}
	}
	PartOf.SetNum(OutRender.MaxTriangleID());
	// query snapshot: the BARK only (cards never stop a bullet; every query filters them out), positions + triangles
	TSharedPtr<FTreeSnap, ESPMode::ThreadSafe> Snap = MakeShared<FTreeSnap, ESPMode::ThreadSafe>();
	{
		TArray<int32> Vm;
		Vm.Init(INDEX_NONE, OutRender.MaxVertexID());
		for (const int32 T : OutRender.TriangleIndicesItr())
		{
			const int32 P = PartOf.IsValidIndex(T) ? PartOf[T] : 0;
			if (M.Parts.IsValidIndex(P) && M.Parts[P].Kind == EPart::Cards)
			{
				continue;
			}
			const FIndex3i Tv = OutRender.GetTriangle(T);
			FIndex3i Nv;
			for (int32 C = 0; C < 3; ++C)
			{
				int32& V = Vm[Tv[C]];
				if (V == INDEX_NONE)
				{
					V = Snap->Mesh.AppendVertex(OutRender.GetVertex(Tv[C]));
				}
				Nv[C] = V;
			}
			int32 Nt = Snap->Mesh.AppendTriangle(Nv);
			if (Nt < 0)
			{
				Nt = Snap->Mesh.AppendTriangle(FIndex3i(Snap->Mesh.AppendVertex(Snap->Mesh.GetVertex(Nv.A)), Snap->Mesh.AppendVertex(Snap->Mesh.GetVertex(Nv.B)),
				                                        Snap->Mesh.AppendVertex(Snap->Mesh.GetVertex(Nv.C))));
			}
			if (Nt >= 0)
			{
				if (Nt >= Snap->PartOfTri.Num())
				{
					Snap->PartOfTri.SetNum(Nt + 1);
				}
				Snap->PartOfTri[Nt] = P;
			}
		}
	}
	Snap->Tree = MakeUnique<FDynamicMeshAABBTree3>(&Snap->Mesh, true);
	const FAxisAlignedBox3d Bb = OutRender.GetBounds();
	Snap->Bounds = FBox(FVector(Bb.Min), FVector(Bb.Max));
	OutSnap = Snap;
	// mass: wood per part (unedited: the model's estimate, edited: scaled by its remaining extent) + foliage per card area
	const double Vs = FMath::Abs(S.X * S.Y * S.Z);
	double Mass = 0;
	FVector3d Mom = FVector3d::Zero();
	TArray<TArray<FVector3d>> PartPts;
	PartPts.SetNum(M.Parts.Num());
	// up to ~2000 points per part, sampled over ALL of its triangles (a part's extent / centre must see the whole part:
	// the first 2000 triangles of a 20 k-triangle trunk are one end of it)
	TArray<int32> PartTris, PartSeen;
	PartTris.Init(0, M.Parts.Num());
	PartSeen.Init(0, M.Parts.Num());
	for (const int32 T : OutRender.TriangleIndicesItr())
	{
		const int32 P = PartOf.IsValidIndex(T) ? PartOf[T] : 0;
		if (M.Parts.IsValidIndex(P))
		{
			++PartTris[P];
		}
	}
	for (const int32 T : OutRender.TriangleIndicesItr())
	{
		const int32 P = PartOf.IsValidIndex(T) ? PartOf[T] : 0;
		if (!M.Parts.IsValidIndex(P) || M.Parts[P].Kind == EPart::Cards)
		{
			continue;
		}
		const int32 Stride = FMath::Max(1, PartTris[P] / 2000);
		if ((PartSeen[P]++ % Stride) != 0)
		{
			continue;
		}
		const FIndex3i Tv = OutRender.GetTriangle(T);
		PartPts[P].Add(OutRender.GetVertex(Tv.A));
	}
	double CardArea = 0;
	FVector3d CardMom = FVector3d::Zero();
	for (const int32 T : OutRender.TriangleIndicesItr())
	{
		const int32 P = PartOf.IsValidIndex(T) ? PartOf[T] : 0;
		if (M.Parts.IsValidIndex(P) && M.Parts[P].Kind == EPart::Cards)
		{
			const double A = 0.5 * OutRender.GetTriArea(T);
			CardArea += A;
			CardMom += OutRender.GetTriCentroid(T) * A;
		}
	}
	for (int32 P = 0; P < M.Parts.Num(); ++P)
	{
		const FPart& Pt = M.Parts[P];
		if (!Alive.IsValidIndex(P) || !Alive[P] || Pt.Kind == EPart::Cards || PartPts[P].Num() == 0)
		{
			continue;
		}
		double Frac = 1.0;
		const FVector3d Ax = ScalePt(Pt.Axis, S).GetSafeNormal();
		if (Edited.Contains(P))
		{
			double Lo = TNumericLimits<double>::Max(), Hi = -TNumericLimits<double>::Max();
			for (const FVector3d& X : PartPts[P])
			{
				Lo = FMath::Min(Lo, X.Dot(Ax));
				Hi = FMath::Max(Hi, X.Dot(Ax));
			}
			const double L0 = (ScalePt(Pt.Tip, S) - ScalePt(Pt.Base, S)).Length();
			Frac = L0 > 1e-3 ? FMath::Clamp((Hi - Lo) / L0, 0.02, 1.0) : 1.0;
		}
		FVector3d Ctr = FVector3d::Zero();
		for (const FVector3d& X : PartPts[P])
		{
			Ctr += X;
		}
		Ctr /= PartPts[P].Num();
		// a branch's open bark surface under-reports its divergence volume: a falling piece's parts weigh at least their
		// frustum of wood, normalised (WoodFloorK) so that the whole tree still weighs the model's (allometry-calibrated) total
		const double Kg = (bFree ? BRCoverage::PartWoodFloored(Pt) * M.WoodFloorK : Pt.WoodCm3) * Vs * Frac * 1e-6 * Density;
		Mass += Kg;
		Mom += Ctr * Kg;
	}
	const double FolKg = CardArea * FoliagePerCm2;
	Mass += FolKg;
	if (CardArea > 0)
	{
		Mom += (CardMom / CardArea) * FolKg;
	}
	OutMass = FMath::Max(0.05, Mass);
	OutCoM = Mass > 0 ? Mom / Mass : FVector3d(Bb.Center());
	// hulls: the trunk in segments (standing tree: physics blocker + FX probe; pieces: their body), then the biggest limbs
	OutAgg = FKAggregateGeom();
	auto AddHull = [&](const TArray<FVector3d>& Pts)
	{
		if (OutAgg.ConvexElems.Num() >= MaxHulls || Pts.Num() < 4)
		{
			return;
		}
		FKConvexElem E;
		if (HullOf(Pts, HullMaxPts, E) > 0.0)
		{
			OutAgg.ConvexElems.Add(MoveTemp(E));
		}
	};
	if (Alive.IsValidIndex(0) && Alive[0] && PartPts[0].Num() >= 4)
	{
		// all trunk vertices (PartPts holds one per triangle: enough), split along its axis into ~1.5 m segments
		TArray<FVector3d> TP;
		for (const int32 T : OutRender.TriangleIndicesItr())
		{
			if (PartOf.IsValidIndex(T) && PartOf[T] == 0)
			{
				const FIndex3i Tv = OutRender.GetTriangle(T);
				TP.Add(OutRender.GetVertex(Tv.A));
				TP.Add(OutRender.GetVertex(Tv.B));
				TP.Add(OutRender.GetVertex(Tv.C));
			}
		}
		// the trunk axis in the tree frame (pieces keep the parent's frame, so a cut log uses it too)
		const FVector3d Ax = ScalePt(M.Parts[0].Axis, S).GetSafeNormal();
		double Lo = TNumericLimits<double>::Max(), Hi = -TNumericLimits<double>::Max();
		for (const FVector3d& P : TP)
		{
			Lo = FMath::Min(Lo, P.Dot(Ax));
			Hi = FMath::Max(Hi, P.Dot(Ax));
		}
		const int32 NSeg = FMath::Clamp(FMath::CeilToInt32((Hi - Lo) / 150.0), 1, FMath::Max(1, MaxHulls / 2));
		for (int32 K = 0; K < NSeg; ++K)
		{
			const double A = Lo + (Hi - Lo) * K / NSeg - 2.0, B = Lo + (Hi - Lo) * (K + 1) / NSeg + 2.0;
			TArray<FVector3d> Seg;
			for (const FVector3d& P : TP)
			{
				const double D = P.Dot(Ax);
				if (D >= A && D <= B)
				{
					Seg.Add(P);
				}
			}
			AddHull(Seg);
		}
	}
	if (bFree)
	{
		// limbs, biggest first: a felled crown rests on its branches, not on a blob
		TArray<TPair<double, int32>> Limbs;
		for (int32 P = 1; P < M.Parts.Num(); ++P)
		{
			if (Alive.IsValidIndex(P) && Alive[P] && M.Parts[P].Kind == EPart::Branch && PartPts[P].Num() >= 4)
			{
				Limbs.Add(TPair<double, int32>(M.Parts[P].WoodCm3, P));
			}
		}
		Limbs.Sort([](const TPair<double, int32>& L, const TPair<double, int32>& R) { return L.Key > R.Key; });
		for (const TPair<double, int32>& L : Limbs)
		{
			AddHull(PartPts[L.Value]);
		}
		if (OutAgg.ConvexElems.Num() == 0)
		{
			TArray<FVector3d> AllPts;
			for (const int32 V : OutRender.VertexIndicesItr())
			{
				AllPts.Add(OutRender.GetVertex(V));
			}
			AddHull(AllPts);
		}
	}
}
}

void RunTreeJob(FTreeJob& J)
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageTrees"));   // memory pass 2: converted-tree geometry by name in -LLM runs
	const double T0 = FPlatformTime::Seconds();
	const FTreeModel& M = *J.Model;
	if (J.bBuildBase || !J.Base.IsValid())
	{
		// the unedited, alive triangles of this tree / piece, rebuilt from the (conversion) model each job: nothing keeps a
		// full copy between jobs (memory pass 2); parts gone (snapped off, a piece's parts it does not own) or carried by
		// their own edited mesh are left out
		J.Base = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(M.GeomMesh());
		MeshTransforms::Scale(*J.Base, FVector3d(J.Scale), FVector3d::ZeroVector, true);
		J.BasePart = M.GeomPartOfTri();
		TArray<int32> Drop;
		for (const int32 T : J.Base->TriangleIndicesItr())
		{
			const int32 P = J.BasePart.IsValidIndex(T) ? J.BasePart[T] : 0;
			if (!J.Alive.IsValidIndex(P) || !J.Alive[P] || J.Edited.Contains(P))
			{
				Drop.Add(T);
			}
		}
		for (const int32 T : Drop)
		{
			J.Base->RemoveTriangle(T, true, false);
		}
	}
	FDynamicMesh3& Base = *J.Base;
	BRMeshOps::FMaterialParams Prm = J.Params;
	Prm.SnapFraction = 10.0;   // members are severed by the section model (Split items), never by ApplyDamage's own snap
	const double CardArea0 = M.GeomCardAreaCm2();   // the cards this geometry carries (conversion mesh: a grown share)
	const double FoliagePerCm2 = CardArea0 > 0 ? J.FoliageRatio * M.WoodCm3 * FMath::Abs(J.Scale.X * J.Scale.Y * J.Scale.Z) * 1e-6 * J.DensityKgM3 /
	                                                 (CardArea0 * FMath::Abs(J.Scale.X * J.Scale.Y))
	                                           : 0.0;
	for (int32 Ii = 0; Ii < J.Items.Num(); ++Ii)
	{
		const FTreeWork& W = J.Items[Ii];
		if (!M.Parts.IsValidIndex(W.Part) || !J.Alive.IsValidIndex(W.Part) || !J.Alive[W.Part])
		{
			continue;
		}
		FMeshPtr Pm = EnsureEdited(Base, J.BasePart, J.Edited, W.Part);
		if (!Pm.IsValid() || Pm->TriangleCount() == 0)
		{
			continue;
		}
		if (W.Kind == FTreeWork::Damage)
		{
			if (J.RefineEdgeCm > 0.0)
			{
				// a decimated member has big triangles: one that a crater touches is removed whole (a hole far bigger
				// than the crater). Split the long edges along the bullet's path through the member first.
				RefineAlongPath(*Pm, W.LH.Point, W.LH.Point + W.LH.Dir.GetSafeNormal() * FMath::Max(1.0, static_cast<double>(W.LH.ThicknessCm)),
				                FMath::Max(J.RefineRadiusCm, 3.0 * static_cast<double>(FMath::Max(W.LH.Pen.EntryRadiusCm, W.LH.Pen.ExitRadiusCm))), J.RefineEdgeCm, 20000);
			}
			BRMeshOps::FResult R = BRMeshOps::ApplyDamage(*Pm, Prm, W.LH, J.InteriorId);
			for (FDynamicMesh3& Pc : R.Pieces)
			{
				const FAxisAlignedBox3d B = Pc.GetBounds();
				J.ChipsLocal.Add(FVector(B.Center()));
			}
			continue;
		}
		// split: the member breaks at the station; what it carries beyond the break falls with it
		BRMeshOps::FResult R = BRMeshOps::SplitAtPlane(*Pm, Prm, W.PlanePoint, W.PlaneNormal.GetSafeNormal(), J.InteriorId, W.Seed);
		J.BreakPointsLocal.Add(FVector(W.PlanePoint));
		if (R.Pieces.Num() == 0)
		{
			continue;
		}
		for (int32 K = 1; K < R.Pieces.Num(); ++K)
		{
			J.ChipsLocal.Add(FVector(R.Pieces[K].GetBounds().Center()));   // splinters
		}
		TSharedPtr<FTreePieceOut, ESPMode::ThreadSafe> Out = MakeShared<FTreePieceOut, ESPMode::ThreadSafe>();
		Out->Alive.Init(0, M.Parts.Num());
		Out->RootPart = W.Part;
		Out->bFell = W.bFell;
		Out->HingePoint = W.HingePoint;
		Out->HingeAxis = W.HingeAxis;
		Out->KickCmS = W.KickCmS;
		Out->ItemIdx = Ii;
		TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> Cut = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(R.Pieces[0]));
		{
			// other components of the same member lying wholly beyond the break (a trunk modelled as stacked tubes) go too
			TArray<FComp> Rest;
			Components(*Pm, [](int32) { return true; }, Rest);
			TArray<int32> Away;
			for (const FComp& K : Rest)
			{
				bool bAll = K.Verts.Num() > 0;
				for (const int32 V : K.Verts)
				{
					if ((Pm->GetVertex(V) - W.PlanePoint).Dot(W.PlaneNormal) <= 0.0)
					{
						bAll = false;
						break;
					}
				}
				if (bAll)
				{
					Away.Append(K.Tris);
				}
			}
			if (Away.Num() > 0 && Away.Num() < Pm->TriangleCount())
			{
				FDynamicSubmesh3 Sub3(Pm.Get(), Away, static_cast<int>(EMeshComponents::All), true);
				FDynamicMeshEditor Ed3(Cut.Get());
				FMeshIndexMappings Map3;
				Ed3.AppendMesh(&Sub3.GetSubmesh(), Map3);
				for (const int32 T : Away)
				{
					Pm->RemoveTriangle(T, true, false);
				}
			}
		}
		Out->Edited.Add(W.Part, Cut);
		Out->Alive[W.Part] = 1;
		// parts that go along: trunk cut -> everything meeting the trunk above the plane; branch snap -> its subtree beyond
		TArray<int32> Move;
		const FVector3d N = W.PlaneNormal.GetSafeNormal();
		if (M.Parts[W.Part].Kind == EPart::Trunk)
		{
			for (int32 P = 1; P < M.Parts.Num(); ++P)
			{
				if (J.Alive[P] && M.Parts[P].Kind != EPart::Root)
				{
					const FVector3d Attach = ScalePt(FVector3d(M.TrunkCenterAt(M.Parts[P].AttachZ).X, M.TrunkCenterAt(M.Parts[P].AttachZ).Y, M.Parts[P].AttachZ), J.Scale);
					if ((Attach - W.PlanePoint).Dot(N) > 0.0)
					{
						Move.Add(P);
					}
				}
			}
		}
		else
		{
			TArray<int32> Sub;
			for (const int32 C : M.Parts[W.Part].Children)
			{
				if (!J.Alive[C])
				{
					continue;
				}
				if (M.Parts[C].Kind == EPart::Cards)
				{
					continue;   // the snapped member's own cards: split by side below
				}
				if ((ScalePt(M.Parts[C].Base, J.Scale) - W.PlanePoint).Dot(N) > 0.0)
				{
					SubtreeParts(M, C, Sub);
				}
			}
			for (const int32 P : Sub)
			{
				if (J.Alive[P])
				{
					Move.AddUnique(P);
				}
			}
		}
		// the member's own card clusters (a snapped branch's; W11 FLOAT: also the trunk's own on a felling cut): by side of
		// the break plane (per connected card cluster)
		if (M.Parts[W.Part].Kind != EPart::Trunk || CVarBRCovTrunkCards.GetValueOnAnyThread() != 0)
		{
			for (const int32 C : M.Parts[W.Part].Children)
			{
				if (!J.Alive[C] || M.Parts[C].Kind != EPart::Cards)
				{
					continue;
				}
				FMeshPtr Cm = EnsureEdited(Base, J.BasePart, J.Edited, C);
				TArray<FComp> Cl;
				Components(*Cm, [](int32) { return true; }, Cl);
				TArray<int32> Away;
				for (const FComp& K : Cl)
				{
					if ((K.Centroid - W.PlanePoint).Dot(N) > 0.0)
					{
						Away.Append(K.Tris);
					}
				}
				if (Away.Num() > 0)
				{
					FDynamicSubmesh3 Sub2(Cm.Get(), Away, static_cast<int>(EMeshComponents::All), true);
					Out->Edited.Add(C, MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(Sub2.GetSubmesh())));
					Out->Alive[C] = 1;
					for (const int32 T : Away)
					{
						Cm->RemoveTriangle(T, true, false);
					}
				}
			}
		}
		// move: edited part meshes change owner; unedited Base triangles are extracted into the piece's Base
		TArray<int32> MoveTris;
		TSet<int32> MoveSet(Move);
		for (const int32 T : Base.TriangleIndicesItr())
		{
			if (J.BasePart.IsValidIndex(T) && MoveSet.Contains(J.BasePart[T]))
			{
				MoveTris.Add(T);
			}
		}
		if (MoveTris.Num() > 0)
		{
			FDynamicSubmesh3 Sub(&Base, MoveTris, static_cast<int>(EMeshComponents::All), true);
			Out->Base = MoveTemp(Sub.GetSubmesh());
			Out->BasePart.Init(0, Out->Base.MaxTriangleID());
			for (const int32 T : Out->Base.TriangleIndicesItr())
			{
				const int32 Bt = Sub.MapTriangleToBaseMesh(T);
				Out->BasePart[T] = J.BasePart.IsValidIndex(Bt) ? J.BasePart[Bt] : W.Part;
			}
			for (const int32 T : MoveTris)
			{
				Base.RemoveTriangle(T, true, false);
			}
		}
		else
		{
			Out->Base.EnableAttributes();
			Out->Base.Attributes()->EnableMaterialID();
			if (Base.HasAttributes())
			{
				Out->Base.Attributes()->EnableMatchingAttributes(*Base.Attributes());
			}
		}
		for (const int32 P : Move)
		{
			Out->Alive[P] = 1;
			J.Alive[P] = 0;
			if (FMeshPtr* E = J.Edited.Find(P))
			{
				Out->Edited.Add(P, *E);
				J.Edited.Remove(P);
			}
		}
		J.Pieces.Add(Out);
	}
	// the tree as it stands now
	FVector3d TreeCoM = FVector3d::Zero();
	Assemble(M, J.Scale, Base, J.BasePart, J.Edited, J.Alive, J.DensityKgM3, FoliagePerCm2, J.HullMaxPts, J.MaxHulls, false, J.Render, J.Snap, J.Agg, J.MassKg,
	         TreeCoM);
	J.bRender = true;
	for (TSharedPtr<FTreePieceOut, ESPMode::ThreadSafe>& P : J.Pieces)
	{
		Assemble(M, J.Scale, P->Base, P->BasePart, P->Edited, P->Alive, J.DensityKgM3, FoliagePerCm2, J.HullMaxPts, J.MaxHulls, true, P->Render, P->Snap, P->Agg,
		         P->MassKg, P->CoM);
		const FAxisAlignedBox3d B = P->Render.GetBounds();
		P->Radius = B.Extents().Length();
		P->bSmall = P->Radius < J.SmallPieceCm && P->Agg.ConvexElems.Num() <= 1;
	}
	J.WorkerMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

void BuildConvMesh(FTreeModel& M, int32 BarkTris, int32 CardTris, double MaxLeafScale, double DecimateBudgetMs, double KeepRadiusCm)
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageModels"));
	const double T0 = FPlatformTime::Seconds();
	M.ConvMesh.Clear();
	M.ConvPartOfTri.Reset();
	M.ConvCardAreaCm2 = 0.0;
	if (M.Mesh.TriangleCount() <= BarkTris + CardTris || M.PartOfTri.Num() == 0)
	{
		M.ConvNote = FString::Printf(TEXT("conversion = the model (%d tris)"), M.Mesh.TriangleCount());
		return;
	}
	auto IsCardT = [&M](int32 T) { const int32 P = M.PartOfTri.IsValidIndex(T) ? M.PartOfTri[T] : 0; return M.Parts.IsValidIndex(P) && M.Parts[P].Kind == EPart::Cards; };
	FDynamicMesh3 Out;
	Out.EnableMatchingAttributes(M.Mesh);
	TArray<int32> OutPart;
	auto AppendPart = [&Out, &OutPart](const FDynamicMesh3& Src, const TArray<int32>& SrcPart)
	{
		FDynamicMeshEditor Ed(&Out);
		FMeshIndexMappings Map;
		Ed.AppendMesh(&Src, Map);
		OutPart.SetNum(Out.MaxTriangleID());
		for (const int32 T : Src.TriangleIndicesItr())
		{
			const int32 Nt = Map.GetNewTriangle(T);
			if (Nt >= 0)
			{
				if (Nt >= OutPart.Num())
				{
					OutPart.SetNum(Nt + 1);
				}
				OutPart[Nt] = SrcPart.IsValidIndex(T) ? SrcPart[T] : 0;
			}
		}
	};
	// bark: the trunk, roots and limbs of at least KeepRadiusCm stay at the model's resolution (craters / cuts happen there:
	// on a coarse cylinder a crater removes whole quads and leaves holes far bigger than the section bookkeeping says);
	// the thinner branches are decimated (surviving triangles keep their ids, so their part)
	int32 Bark0 = 0, Bark1 = 0, Kept = 0;
	{
		auto IsKept = [&M, KeepRadiusCm](int32 T)
		{
			const int32 P = M.PartOfTri.IsValidIndex(T) ? M.PartOfTri[T] : 0;
			if (!M.Parts.IsValidIndex(P))
			{
				return true;
			}
			const FPart& Pt = M.Parts[P];
			return Pt.Kind != EPart::Cards && Pt.RadiusBase >= KeepRadiusCm;
		};
		TArray<int32> Tris, KeptTris;
		for (const int32 T : M.Mesh.TriangleIndicesItr())
		{
			if (!IsCardT(T))
			{
				(IsKept(T) ? KeptTris : Tris).Add(T);
			}
		}
		Bark0 = Tris.Num() + KeptTris.Num();
		Kept = KeptTris.Num();
		if (KeptTris.Num() > 0)
		{
			FDynamicSubmesh3 Sub(&M.Mesh, KeptTris, static_cast<int>(EMeshComponents::All), true);
			FDynamicMesh3 K = MoveTemp(Sub.GetSubmesh());
			TArray<int32> KPart;
			KPart.Init(0, K.MaxTriangleID());
			for (const int32 T : K.TriangleIndicesItr())
			{
				const int32 Bt = Sub.MapTriangleToBaseMesh(T);
				KPart[T] = M.PartOfTri.IsValidIndex(Bt) ? M.PartOfTri[Bt] : 0;
			}
			AppendPart(K, KPart);
		}
		BarkTris = FMath::Max(BarkTris / 4, BarkTris - Kept);
		// every bark part decimated ON ITS OWN: a member stays one closed piece of surface with its own triangles (one
		// decimation over all bark collapsed edges across parts, so the "trunk" triangles no longer closed the trunk and
		// a crater cut on them removed far more than the crater)
		TMap<int32, TArray<int32>> PartTris;
		for (const int32 T : Tris)
		{
			PartTris.FindOrAdd(M.PartOfTri.IsValidIndex(T) ? M.PartOfTri[T] : 0).Add(T);
		}
		const double Ratio = Tris.Num() > 0 ? FMath::Clamp(static_cast<double>(BarkTris) / Tris.Num(), 0.0, 1.0) : 1.0;
		Bark1 = Kept;
		for (const TPair<int32, TArray<int32>>& Pt : PartTris)
		{
			FDynamicSubmesh3 Sub(&M.Mesh, Pt.Value, static_cast<int>(EMeshComponents::All), true);
			FDynamicMesh3 B = MoveTemp(Sub.GetSubmesh());
			const int32 Target = FMath::Max(12, FMath::RoundToInt32(Pt.Value.Num() * Ratio));
			if (B.TriangleCount() > Target && B.TriangleCount() > 24)
			{
				// time budget by the part's share of the bark (the trunk needs most of it), never unbounded
				const double PartMs = DecimateBudgetMs > 0.0 ? FMath::Max(30.0, 4.0 * DecimateBudgetMs * Pt.Value.Num() / FMath::Max(1, Tris.Num())) : 0.0;
				BRMeshOps::FDecimateParams Dp;
				Dp.TargetTris = Target;
				BRMeshOps::DecimateWith(B, Dp, BRMeshOps::DecimateDefaultFlags, PartMs);
			}
			TArray<int32> BPart;
			BPart.Init(Pt.Key, B.MaxTriangleID());
			Bark1 += B.TriangleCount();
			AppendPart(B, BPart);
		}
	}
	// cards: whole elements, a deterministic share kept, each grown about its centre so the crown keeps its cover
	int32 Card0 = 0, Card1 = 0;
	double Keep = 1.0, Grow = 1.0;
	{
		TArray<FComp> Cl;
		Components(M.Mesh, [&IsCardT](int32 T) { return IsCardT(T); }, Cl);
		for (const FComp& K : Cl)
		{
			Card0 += K.Tris.Num();
		}
		Keep = Card0 > 0 ? FMath::Clamp(static_cast<double>(CardTris) / Card0, 0.0, 1.0) : 1.0;
		Grow = FMath::Min(MaxLeafScale, 1.0 / FMath::Sqrt(FMath::Max(Keep, 1e-4)));
		TArray<int32> Tris;
		TMap<int32, int32> VertElem;   // model vertex -> element
		for (int32 E = 0; E < Cl.Num(); ++E)
		{
			if (Cl[E].Tris.Num() == 0 || Hash01(static_cast<uint64>(Cl[E].Tris[0]), 991) >= Keep)
			{
				continue;
			}
			Tris.Append(Cl[E].Tris);
			for (const int32 V : Cl[E].Verts)
			{
				VertElem.Add(V, E);
			}
		}
		if (Tris.Num() > 0)
		{
			FDynamicSubmesh3 Sub(&M.Mesh, Tris, static_cast<int>(EMeshComponents::All), true);
			FDynamicMesh3 C = MoveTemp(Sub.GetSubmesh());
			if (Grow > 1.0)
			{
				for (const int32 V : C.VertexIndicesItr())
				{
					if (const int32* E = VertElem.Find(Sub.MapVertexToBaseMesh(V)))
					{
						const FVector3d Cn = Cl[*E].Centroid;
						C.SetVertex(V, Cn + (C.GetVertex(V) - Cn) * Grow);
					}
				}
			}
			TArray<int32> CPart;
			CPart.Init(0, C.MaxTriangleID());
			for (const int32 T : C.TriangleIndicesItr())
			{
				const int32 Bt = Sub.MapTriangleToBaseMesh(T);
				CPart[T] = M.PartOfTri.IsValidIndex(Bt) ? M.PartOfTri[Bt] : 0;
				M.ConvCardAreaCm2 += 0.5 * C.GetTriArea(T);
			}
			Card1 = C.TriangleCount();
			AppendPart(C, CPart);
		}
	}
	OutPart.SetNum(Out.MaxTriangleID());
	M.ConvMesh = MoveTemp(Out);
	M.ConvPartOfTri = MoveTemp(OutPart);
	M.ConvNote = FString::Printf(TEXT("conversion mesh %d tris: bark %d -> %d (trunk / roots / limbs >= %.0f cm kept whole: %d), cards %d -> %d (kept %.0f %% of the elements, grown x%.2f, cover %.0f %%), %.0f ms"),
	                             M.ConvMesh.TriangleCount(), Bark0, Bark1, KeepRadiusCm, Kept, Card0, Card1, 100.0 * Keep, Grow, 100.0 * FMath::Min(1.0, Keep * Grow * Grow),
	                             (FPlatformTime::Seconds() - T0) * 1000.0);
}

}
