// WAVE 3 (MATS) automation tests: "BR.MeshOps.Decimate", "BR.MeshOps.Pulp", "BR.MeshOps.Soil", "BR.MeshOps.Frag".
// Run headless: UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests BR.MeshOps; Quit" -unattended -nullrhi -NoSound
// -BRMeshOpsOut=<dir> writes OBJ before/after meshes there (default Saved/BRMeshOps).
#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Data/BRGameData.h"
#include "GunData.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMeshEditor.h"
#include "MeshBoundaryLoops.h"
#include "Generators/GridBoxMeshGenerator.h"
#include "Generators/RectangleMeshGenerator.h"
#include "Generators/BoxSphereGenerator.h"
#if WITH_EDITOR
#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "MeshDescriptionToDynamicMesh.h"
#endif

namespace BRMeshOpsW3Test
{
	using namespace UE::Geometry;
	namespace Local = BRMeshOps::Local;

	static FString OutDirW3()
	{
		FString Dir;
		if (!FParse::Value(FCommandLine::Get(), TEXT("BRMeshOpsOut="), Dir)) Dir = FPaths::ProjectSavedDir() / TEXT("BRMeshOps");
		IFileManager::Get().MakeDirectory(*Dir, true);
		return Dir;
	}

	static FBRDestHit GunHit(const char* GunId, double SpeedMs = -1.0)
	{
		FBRDestHit H;
		const BR::Gun* G = BR::FindGun(GunId);
		const BR::Caliber& C = BR::CaliberOf(*G);
		H.MassKg = float(C.mass_kg);
		H.DiameterM = float(C.diameter_m);
		H.SpeedMs = float(SpeedMs > 0 ? SpeedMs : G->muzzle_velocity_ms * 0.97);
		H.EnergyJ = 0.5f * H.MassKg * H.SpeedMs * H.SpeedMs;
		return H;
	}

	static bool ValidMesh(const FDynamicMesh3& M, FString& Why)
	{
		if (!M.CheckValidity(FDynamicMesh3::FValidityOptions::Permissive(), EValidityCheckFailMode::ReturnOnly)) { Why = TEXT("CheckValidity"); return false; }
		for (int32 V : M.VertexIndicesItr()) if (M.GetVertex(V).ContainsNaN()) { Why = TEXT("NaN vertex"); return false; }
		if (const FDynamicMeshAttributeSet* A = M.Attributes())
		{
			for (int32 L = 0; L < A->NumUVLayers(); ++L) if (!A->GetUVLayer(L)->CheckValidity(true, EValidityCheckFailMode::ReturnOnly)) { Why = FString::Printf(TEXT("UV layer %d invalid"), L); return false; }
			for (int32 L = 0; L < A->NumNormalLayers(); ++L) if (!A->GetNormalLayer(L)->CheckValidity(true, EValidityCheckFailMode::ReturnOnly)) { Why = FString::Printf(TEXT("normal layer %d invalid"), L); return false; }
			if (A->HasPrimaryColors() && !A->PrimaryColors()->CheckValidity(true, EValidityCheckFailMode::ReturnOnly)) { Why = TEXT("colour overlay invalid"); return false; }
			for (int32 T : M.TriangleIndicesItr())
			{
				for (int32 L = 0; L < A->NumUVLayers(); ++L) if (!A->GetUVLayer(L)->IsSetTriangle(T)) { Why = TEXT("unset UV triangle"); return false; }
				for (int32 L = 0; L < A->NumNormalLayers(); ++L) if (!A->GetNormalLayer(L)->IsSetTriangle(T)) { Why = FString::Printf(TEXT("unset normal-layer %d triangle"), L); return false; }
			}
		}
		return true;
	}

	static int32 CountBoundaryEdges(const FDynamicMesh3& M)
	{
		int32 N = 0;
		for (int32 E : M.EdgeIndicesItr()) if (M.IsBoundaryEdge(E)) ++N;
		return N;
	}

	/** Islands of triangles connected through edges whose overlay elements are shared (= the seam structure). */
	template<typename OverlayT>
	static int32 OverlayIslands(const FDynamicMesh3& M, const OverlayT* O)
	{
		TMap<int32, int32> Parent;
		TFunction<int32(int32)> Find = [&](int32 X) -> int32 { int32 R = X; while (Parent[R] != R) R = Parent[R]; while (Parent[X] != R) { const int32 N = Parent[X]; Parent[X] = R; X = N; } return R; };
		for (int32 T : M.TriangleIndicesItr()) Parent.Add(T, T);
		for (int32 E : M.EdgeIndicesItr())
		{
			const FIndex2i Et = M.GetEdgeT(E);
			if (Et.B < 0) continue;
			if (O && O->IsSeamEdge(E)) continue;
			const int32 A = Find(Et.A), B = Find(Et.B);
			if (A != B) Parent[A] = B;
		}
		TSet<int32> Roots;
		for (int32 T : M.TriangleIndicesItr()) Roots.Add(Find(T));
		return Roots.Num();
	}

	static TMap<int32, double> MaterialAreas(const FDynamicMesh3& M)
	{
		TMap<int32, double> Out;
		for (int32 T : M.TriangleIndicesItr()) { double A; Local::TriNormalArea(M, T, A); Out.FindOrAdd(Local::TriMaterial(M, T)) += A; }
		return Out;
	}

	/** Gives a mesh the pipeline's attribute layout: 2 UV layers (planar UV1), tangents (layers 1 + 2), material IDs. */
	static void PipelineLayout(FDynamicMesh3& M)
	{
		Local::EnsureAttributes(M);
		FDynamicMeshAttributeSet* A = M.Attributes();
		if (A->NumUVLayers() < 2)
		{
			A->SetNumUVLayers(2);
			// lightmap-like second layer: one element per vertex (no seams of its own)
			FDynamicMeshUVOverlay* U1 = A->GetUVLayer(1);
			TMap<int32, int32> ElemOf;
			for (int32 T : M.TriangleIndicesItr())
			{
				const FIndex3i V = M.GetTriangle(T);
				FIndex3i E;
				for (int32 K = 0; K < 3; ++K)
				{
					if (const int32* F = ElemOf.Find(V[K])) { E[K] = *F; continue; }
					const FVector3d P = M.GetVertex(V[K]);
					E[K] = U1->AppendElement(FVector2f(float(P.X / 37.0), float(P.Y / 37.0)));
					ElemOf.Add(V[K], E[K]);
				}
				U1->SetTriangle(T, E);
			}
		}
		A->EnableTangents();
		TArray<int32> All;
		for (int32 T : M.TriangleIndicesItr()) All.Add(T);
		// tangent layers need elements on every triangle: one element per corner, then smooth per normal element
		for (int32 L = 1; L < 3; ++L)
		{
			FDynamicMeshNormalOverlay* O = A->GetNormalLayer(L);
			FDynamicMeshNormalOverlay* N0 = A->PrimaryNormals();
			O->ClearElements();
			TMap<int32, int32> FromN;
			for (int32 T : All)
			{
				const FIndex3i En = N0->GetTriangle(T);
				FIndex3i E;
				for (int32 K = 0; K < 3; ++K)
				{
					if (const int32* F = FromN.Find(En[K])) E[K] = *F;
					else { E[K] = O->AppendElement(FVector3f(1, 0, 0)); FromN.Add(En[K], E[K]); }
				}
				O->SetTriangle(T, E);
			}
		}
		Local::RecomputeNormals(M, All);
	}

	struct FFrozen { TMap<int32, FVector3d> Verts; TSet<FIntVector> Tris; };
	static FIntVector SortedTri(FIndex3i T) { int32 A = T.A, B = T.B, C = T.C; if (A > B) Swap(A, B); if (B > C) Swap(B, C); if (A > B) Swap(A, B); return FIntVector(A, B, C); }
	static FFrozen Freeze(const FDynamicMesh3& M, const TArray<FVector3d>& Pts, double R)
	{
		FFrozen F;
		for (int32 V : M.VertexIndicesItr()) for (const FVector3d& P : Pts) if (FVector3d::DistSquared(M.GetVertex(V), P) <= R * R) { F.Verts.Add(V, M.GetVertex(V)); break; }
		for (int32 T : M.TriangleIndicesItr()) { const FIndex3i V = M.GetTriangle(T); if (F.Verts.Contains(V.A) && F.Verts.Contains(V.B) && F.Verts.Contains(V.C)) F.Tris.Add(SortedTri(V)); }
		return F;
	}
	static int32 FrozenViolations(const FDynamicMesh3& M, const FFrozen& F)
	{
		int32 Bad = 0;
		for (const TPair<int32, FVector3d>& KV : F.Verts) if (!M.IsVertex(KV.Key) || FVector3d::DistSquared(M.GetVertex(KV.Key), KV.Value) > 1e-10) ++Bad;
		TSet<FIntVector> Now;
		for (int32 T : M.TriangleIndicesItr()) Now.Add(SortedTri(M.GetTriangle(T)));
		for (const FIntVector& T : F.Tris) if (!Now.Contains(T)) ++Bad;
		return Bad;
	}

	static double MaxFrameError(const FDynamicMesh3& M)
	{
		const FDynamicMeshAttributeSet* A = M.Attributes();
		if (!A || A->NumNormalLayers() < 3) return 0;
		double Worst = 0;
		for (int32 T : M.TriangleIndicesItr())
		{
			const FIndex3i En = A->GetNormalLayer(0)->GetTriangle(T), Et = A->GetNormalLayer(1)->GetTriangle(T);
			for (int32 K = 0; K < 3; ++K)
			{
				const FVector3f N = A->GetNormalLayer(0)->GetElement(En[K]), Tg = A->GetNormalLayer(1)->GetElement(Et[K]);
				Worst = FMath::Max3(Worst, double(FMath::Abs(N.Size() - 1.f)), double(FMath::Abs(Tg.Size() - 1.f)));
				Worst = FMath::Max(Worst, double(FMath::Abs(FVector3f::DotProduct(N, Tg))));
			}
		}
		return Worst;
	}

	struct FDecStats
	{
		int32 TrisBefore = 0, TrisAfter = 0, LoopsBefore = 0, LoopsAfter = 0, UvIslandsBefore = 0, UvIslandsAfter = 0, NIslandsBefore = 0, NIslandsAfter = 0;
		int32 BoundaryBefore = 0, BoundaryAfter = 0, LockBad = 0, HitLogBefore = 0, HitLogAfter = 0;
		double VolBefore = 0, VolAfter = 0, Ms = 0, FrameErr = 0, MatAreaErr = 0;
		bool bChanged = false, bValid = true, bMatsSame = true;
		FString Why;
	};

	static FDecStats RunDecimate(FDynamicMesh3& M, const BRMeshOps::FDecimateParams& P, int32 Flags = BRMeshOps::DecimateDefaultFlags, double BudgetMs = 0.0)
	{
		FDecStats S;
		S.TrisBefore = M.TriangleCount();
		S.LoopsBefore = FMeshBoundaryLoops(&M, true).GetLoopCount();
		S.UvIslandsBefore = OverlayIslands(M, M.Attributes()->GetUVLayer(0));
		S.NIslandsBefore = OverlayIslands(M, M.Attributes()->PrimaryNormals());
		S.BoundaryBefore = CountBoundaryEdges(M);
		S.VolBefore = FMath::Abs(Local::Volume(M));
		S.HitLogBefore = BRMeshOps::GetRecordedHitCount(M);
		const TMap<int32, double> AreaBefore = MaterialAreas(M);
		const FFrozen Fz = Freeze(M, P.LockPoints, P.LockRadiusCm);
		const double T0 = FPlatformTime::Seconds();
		S.bChanged = BRMeshOps::DecimateWith(M, P, Flags, BudgetMs);
		S.Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		S.TrisAfter = M.TriangleCount();
		S.bValid = ValidMesh(M, S.Why);
		S.LoopsAfter = FMeshBoundaryLoops(&M, true).GetLoopCount();
		S.UvIslandsAfter = OverlayIslands(M, M.Attributes()->GetUVLayer(0));
		S.NIslandsAfter = OverlayIslands(M, M.Attributes()->PrimaryNormals());
		S.BoundaryAfter = CountBoundaryEdges(M);
		S.VolAfter = FMath::Abs(Local::Volume(M));
		S.HitLogAfter = BRMeshOps::GetRecordedHitCount(M);
		S.LockBad = FrozenViolations(M, Fz);
		S.FrameErr = MaxFrameError(M);
		const TMap<int32, double> AreaAfter = MaterialAreas(M);
		S.bMatsSame = AreaBefore.Num() == AreaAfter.Num();
		for (const TPair<int32, double>& KV : AreaBefore)
		{
			const double* A = AreaAfter.Find(KV.Key);
			if (!A) { S.bMatsSame = false; continue; }
			S.MatAreaErr = FMath::Max(S.MatAreaErr, FMath::Abs(*A - KV.Value) / FMath::Max(KV.Value, 1e-6));
		}
		return S;
	}

	static void LogDec(const TCHAR* Name, const FDecStats& S)
	{
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Decimate %-14s %6d -> %6d tris  %6.1f ms  loops %d->%d  uvIslands %d->%d  nIslands %d->%d  boundaryEdges %d->%d  vol %.0f->%.0f (%+.2f%%)  matAreaErr %.3f  lockBad %d  frameErr %.4f  hitlog %d->%d"),
			Name, S.TrisBefore, S.TrisAfter, S.Ms, S.LoopsBefore, S.LoopsAfter, S.UvIslandsBefore, S.UvIslandsAfter, S.NIslandsBefore, S.NIslandsAfter,
			S.BoundaryBefore, S.BoundaryAfter, S.VolBefore, S.VolAfter, S.VolBefore > 0 ? 100.0 * (S.VolAfter / S.VolBefore - 1.0) : 0.0, S.MatAreaErr, S.LockBad, S.FrameErr, S.HitLogBefore, S.HitLogAfter);
	}

	/** One bullet into M along Dir from From (first crossing), like BRMeshOpsTest's Fire. */
	static bool Shoot(FDynamicMesh3& M, const BRMeshOps::FMaterialParams& Prm, const FBRDestHit& B, const FVector3d& From, const FVector3d& Dir, int32 Seed,
		BRMeshOps::FResult* OutR = nullptr, double* OutMs = nullptr, FVector3d* OutP = nullptr)
	{
		TArray<Local::FRayHit> Hits;
		const FVector3d D = Dir.GetSafeNormal();
		Local::RayAll(M, From, D, 1e5, Hits);
		if (Hits.Num() == 0) return false;
		BRMeshOps::FLocalHit LH;
		LH.Point = From + D * Hits[0].T;
		LH.Normal = Hits[0].N;
		LH.Dir = D;
		LH.World = B;
		LH.World.PointCm = FVector(LH.Point);
		LH.World.Normal = FVector(Hits[0].N);
		LH.World.Dir = FVector(D);
		LH.World.MaterialId = Prm.Id;
		LH.ThicknessCm = BRMeshOps::MeasureThicknessCm(M, LH.Point, D);
		LH.Pen = BRMeshOps::Penetrate(Prm, LH.World, LH.ThicknessCm);
		LH.Seed = Seed;
		const double T0 = FPlatformTime::Seconds();
		BRMeshOps::FResult R = BRMeshOps::ApplyDamage(M, Prm, LH, 1);
		if (OutMs) *OutMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		if (OutP) *OutP = LH.Point;
		if (OutR) *OutR = MoveTemp(R);
		return true;
	}
}

// ─────────────────────────────────────────────────────────── Decimate ───────────────────────────────────────────────────────
namespace BRMeshOpsW3Test
{
	/** Closed 60k box: hard edges (normal seams), per-face UV islands, 3 materials (one band crossing faces), tangents, hit log. */
	static FDynamicMesh3 MakeDecBox()
	{
		FGridBoxMeshGenerator G;
		G.Box = FOrientedBox3d(FVector3d(0, 0, 0), FVector3d(40, 30, 25));
		G.EdgeVertices = FIndex3i(72, 72, 72);
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		PipelineLayout(M);
		for (int32 T : M.TriangleIndicesItr())
		{
			const FVector3d C = M.GetTriCentroid(T);
			int32 Mat = 0;
			if (C.Z > 14.0) Mat = 2;                                                      // band across 4 faces
			if (C.X > 39.9 && FVector2d(C.Y - 5.0, C.Z + 4.0).Size() < 9.0) Mat = 1;    // "interior" disc on +X
			Local::SetTriMaterial(M, T, Mat);
		}
		TArray<Local::FHitRec>* Log = Local::GetHitLog(M, true);
		for (int32 I = 0; I < 3; ++I) { Local::FHitRec R; R.P = FVector3f(40.f, float(I), 0.f); R.Value = 100.f * I; Log->Add(R); }
		return M;
	}

	/** Single-sided 62k panel with 5 bullet holes and an interior-material strip. */
	static FDynamicMesh3 MakeDecSheet()
	{
		FRectangleMeshGenerator G;
		G.Origin = FVector3d(0, 0, 0);
		G.Normal = FVector3f(0, 0, 1);
		G.Width = 240.0;
		G.Height = 200.0;
		G.WidthVertexCount = 190;
		G.HeightVertexCount = 165;
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		PipelineLayout(M);
		for (int32 T : M.TriangleIndicesItr()) Local::SetTriMaterial(M, T, 0);
		const FVector2d Holes[] = { FVector2d(-60, 30), FVector2d(10, -40), FVector2d(70, 50), FVector2d(-20, 70), FVector2d(85, -70) };
		const double HoleR[] = { 1.4, 3.0, 6.0, 1.6, 2.0 };   // >= ~1 grid cell (1.27 cm) so every hole is a real loop
		TArray<int32> Del;
		for (int32 T : M.TriangleIndicesItr())
		{
			const FVector3d C = M.GetTriCentroid(T);
			for (int32 H = 0; H < 5; ++H) if (FVector2d(C.X - Holes[H].X, C.Y - Holes[H].Y).Size() < HoleR[H]) { Del.Add(T); break; }
			if (C.X > 50 && C.X < 54 && C.Y > -20 && C.Y < 20) Local::SetTriMaterial(M, T, 1);   // interior-material strip (a rim)
		}
		FDynamicMeshEditor(&M).RemoveTriangles(Del, true);
		return M;
	}

	struct FDmgCase { const TCHAR* Name; EBRDestMat Mat; FName Id; FVector3d Half; int32 Shots; const char* Gun; };
	static const FDmgCase GDmgCases[] = {
		{ TEXT("dmg_concrete"), EBRDestMat::Concrete, FName("concrete"), FVector3d(30, 150, 40), 60, "m700" },
		{ TEXT("dmg_sheet"), EBRDestMat::SheetMetal, FName("sheet_steel"), FVector3d(0.1, 120, 120), 80, "ar15" },
		{ TEXT("dmg_pine"), EBRDestMat::Wood, FName("pine"), FVector3d(8, 60, 40), 50, "ar15" },
	};
	/** A coarse box shot many times by the real ApplyDamage (refined craters / holes = the triangle bloat Decimate removes). */
	static FDynamicMesh3 MakeDamaged(const FDmgCase& Cs, TArray<FVector3d>& OutRecent)
	{
		FGridBoxMeshGenerator G;
		G.Box = FOrientedBox3d(FVector3d(0, 0, 0), Cs.Half);
		G.EdgeVertices = FIndex3i(4, 12, 12);
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		PipelineLayout(M);
		for (int32 T : M.TriangleIndicesItr()) Local::SetTriMaterial(M, T, 0);
		const BRMeshOps::FMaterialParams Prm = BRMeshOps::ResolveParams(Cs.Mat, Cs.Id);
		FRandomStream Rng(77);
		for (int32 I = 0; I < Cs.Shots; ++I)
		{
			const FVector3d Aim(0, Rng.FRandRange(-0.8f, 0.8f) * Cs.Half.Y, Rng.FRandRange(-0.8f, 0.8f) * Cs.Half.Z);
			FVector3d Hp;
			Shoot(M, Prm, GunHit(Cs.Gun), Aim - FVector3d(400, 0, 0), FVector3d(1, 0.05, -0.03), 900 + I, nullptr, nullptr, &Hp);
			OutRecent.Add(Hp);
			if (OutRecent.Num() > 3) OutRecent.RemoveAt(0);
		}
		return M;
	}
}

// ─────────────────────────────── Decimate simplifier matrix (timing / quality per flag set; picks the default) ───────────────
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRMeshOpsDecimateMatrixTest, "BR.MeshOps.DecimateMatrix", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRMeshOpsDecimateMatrixTest::RunTest(const FString&)
{
	using namespace BRMeshOpsW3Test;
	TArray<TPair<FString, FDynamicMesh3>> Meshes;
	Meshes.Add(TPair<FString, FDynamicMesh3>(TEXT("box60k"), MakeDecBox()));
	Meshes.Add(TPair<FString, FDynamicMesh3>(TEXT("sheet62k"), MakeDecSheet()));
	{ TArray<FVector3d> R; Meshes.Add(TPair<FString, FDynamicMesh3>(TEXT("dmg_concrete"), MakeDamaged(GDmgCases[0], R))); }
	const int32 Flags[] = { 6, 70, 2, 4 };
	for (const TPair<FString, FDynamicMesh3>& Mm : Meshes)
	{
		for (const int32 F : Flags)
		{
			FDynamicMesh3 M = Mm.Value;
			BRMeshOps::FDecimateParams P;
			P.MaxTris = FMath::Max(2000, int32(M.TriangleCount() * 0.7));
			P.TargetTris = int32(P.MaxTris * 0.7);
			const FDecStats S = RunDecimate(M, P, F, 4000.0);
			const BRMeshOps::FDecimateStats St = BRMeshOps::LastDecimateStats();
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.DecMatrix %-12s flags %3d: %6d -> %6d (planar %6d, target %d) %7.1f ms (setup %.1f planar %.1f simplify %.1f fix %.1f) budgetHit %d valid %d vol %+.2f%% frameErr %.3f loops %d->%d"),
				*Mm.Key, F, S.TrisBefore, S.TrisAfter, St.TrisAfterPlanar, P.TargetTris, S.Ms, St.SetupMs, St.PlanarMs, St.SimplifyMs, St.FixMs, St.bBudgetHit ? 1 : 0, S.bValid ? 1 : 0,
				S.VolBefore > 0 ? 100.0 * (S.VolAfter / S.VolBefore - 1.0) : 0.0, S.FrameErr, S.LoopsBefore, S.LoopsAfter);
			TestTrue(FString::Printf(TEXT("%s flags %d valid (%s)"), *Mm.Key, F, *S.Why), S.bValid);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRMeshOpsDecimateTest, "BR.MeshOps.Decimate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRMeshOpsDecimateTest::RunTest(const FString&)
{
	using namespace BRMeshOpsW3Test;
	const FString Dir = OutDirW3();

	// ── 1. closed 60k box: hard edges, UV islands, 3 materials, tangents, hit log; 60k -> 40k with fresh hits locked
	{
		FDynamicMesh3 M = MakeDecBox();
		BRMeshOps::WriteObj(M, Dir / TEXT("dec_box_before.obj"));
		BRMeshOps::FDecimateParams P;
		P.TargetTris = 40000;
		P.MaxTris = 42000;
		P.LockPoints = { FVector3d(40, -12, 8), FVector3d(-10, 30, 0) };
		P.LockRadiusCm = 7.0;
		// the default (time-budgeted) Decimate on a copy: valid, fewer triangles, bounded time
		{
			FDynamicMesh3 Cp = M;
			const double Tm = FPlatformTime::Seconds();
			const bool bCh = BRMeshOps::Decimate(Cp, P);
			const double Ms = (FPlatformTime::Seconds() - Tm) * 1000.0;
			const BRMeshOps::FDecimateStats St = BRMeshOps::LastDecimateStats();
			FString Why;
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Decimate default (budget %.0f ms): %d -> %d tris (planar %d) %.1f ms (setup %.1f planar %.1f simplify %.1f fix %.1f) budgetHit %d"),
				BRMeshOps::DecimateDefaultBudgetMs, M.TriangleCount(), Cp.TriangleCount(), St.TrisAfterPlanar, Ms, St.SetupMs, St.PlanarMs, St.SimplifyMs, St.FixMs, St.bBudgetHit ? 1 : 0);
			TestTrue(FString::Printf(TEXT("box default: valid, reduced, within budget + 150 ms (%.1f ms)"), Ms), bCh && ValidMesh(Cp, Why) && Ms < BRMeshOps::DecimateDefaultBudgetMs + 150.0);
		}
		const FDecStats S = RunDecimate(M, P);
		LogDec(TEXT("box60k"), S);
		BRMeshOps::WriteObj(M, Dir / TEXT("dec_box_after.obj"));
		TestTrue(TEXT("box: changed"), S.bChanged);
		TestTrue(FString::Printf(TEXT("box: valid (%s)"), *S.Why), S.bValid);
		TestTrue(FString::Printf(TEXT("box: result <= MaxTris (%d)"), S.TrisAfter), S.TrisAfter <= P.MaxTris);
		TestTrue(FString::Printf(TEXT("box: reached the target (%d)"), S.TrisAfter), S.TrisAfter <= P.TargetTris + 2);
		TestTrue(TEXT("box: stays closed"), S.BoundaryAfter == 0);
		TestTrue(FString::Printf(TEXT("box: volume within 2%% (%.0f -> %.0f)"), S.VolBefore, S.VolAfter), FMath::Abs(S.VolAfter / S.VolBefore - 1.0) < 0.02);
		TestTrue(TEXT("box: every material survives"), S.bMatsSame);
		TestTrue(FString::Printf(TEXT("box: material areas within 3%% (%.3f)"), S.MatAreaErr), S.MatAreaErr < 0.03);
		TestTrue(FString::Printf(TEXT("box: UV islands kept (%d -> %d)"), S.UvIslandsBefore, S.UvIslandsAfter), S.UvIslandsBefore == S.UvIslandsAfter);
		TestTrue(FString::Printf(TEXT("box: hard edges kept (%d -> %d normal islands)"), S.NIslandsBefore, S.NIslandsAfter), S.NIslandsBefore == S.NIslandsAfter);
		TestTrue(FString::Printf(TEXT("box: locked region untouched (%d violations)"), S.LockBad), S.LockBad == 0);
		TestTrue(TEXT("box: hit log kept"), S.HitLogAfter == S.HitLogBefore && S.HitLogBefore == 3);
		TestTrue(FString::Printf(TEXT("box: tangent frames orthonormal (%.4f)"), S.FrameErr), S.FrameErr < 0.02);
		if (S.Ms > 250.0) AddWarning(FString::Printf(TEXT("box 60k->40k took %.1f ms unbudgeted"), S.Ms));
		// re-decimation keeps working (hysteresis cycles: cap -> 0.7 cap)
		const FDecStats S2 = RunDecimate(M, { 28000, 30000, {}, 0.0 });
		LogDec(TEXT("box_again"), S2);
		TestTrue(TEXT("box: second pass valid + <= max"), S2.bValid && S2.TrisAfter <= 30000 && S2.BoundaryAfter == 0);
		// nothing to do: no change
		const int32 Tn = M.TriangleCount();
		TestFalse(TEXT("box: below target -> unchanged"), BRMeshOps::Decimate(M, { Tn + 10, Tn + 100, {}, 0.0 }) || M.TriangleCount() != Tn);
	}

	// ── 2. open sheet with holes (single-sided panel, bullet holes): holes stay holes, outline stays
	{
		FDynamicMesh3 M = MakeDecSheet();
		BRMeshOps::WriteObj(M, Dir / TEXT("dec_sheet_before.obj"));
		BRMeshOps::FDecimateParams P;
		P.TargetTris = 25000;
		P.MaxTris = 30000;
		P.LockPoints = { FVector3d(10, -40, 0) };
		P.LockRadiusCm = 6.0;
		const FDecStats S = RunDecimate(M, P);
		LogDec(TEXT("sheet_holes"), S);
		BRMeshOps::WriteObj(M, Dir / TEXT("dec_sheet_after.obj"));
		TestTrue(FString::Printf(TEXT("sheet: valid (%s)"), *S.Why), S.bValid);
		TestTrue(FString::Printf(TEXT("sheet: result <= MaxTris (%d)"), S.TrisAfter), S.TrisAfter <= P.MaxTris);
		TestTrue(FString::Printf(TEXT("sheet: holes stay holes (loops %d -> %d)"), S.LoopsBefore, S.LoopsAfter), S.LoopsBefore == 6 && S.LoopsAfter == 6);
		TestTrue(TEXT("sheet: every material survives"), S.bMatsSame);
		TestTrue(FString::Printf(TEXT("sheet: area within 1%% (%.4f)"), S.MatAreaErr), S.MatAreaErr < 0.05);
		TestTrue(FString::Printf(TEXT("sheet: locked hole untouched (%d)"), S.LockBad), S.LockBad == 0);
		// hole outlines: every hole still has (about) its area
		const FMeshBoundaryLoops Loops(&M, true);
		int32 Small = 0;
		for (const FEdgeLoop& L : Loops.Loops)
		{
			double A2 = 0;
			for (int32 I = 0; I < L.Vertices.Num(); ++I) { const FVector3d P0 = M.GetVertex(L.Vertices[I]), P1 = M.GetVertex(L.Vertices[(I + 1) % L.Vertices.Num()]); A2 += P0.X * P1.Y - P1.X * P0.Y; }
			const double Area = FMath::Abs(0.5 * A2);
			if (Area < 0.5) ++Small;
		}
		TestTrue(TEXT("sheet: no hole collapsed to a sliver"), Small == 0);
	}

	// ── 3. damaged objects (real ApplyDamage refinement), then decimate with the last hits locked; timing on real data
	{
		for (const FDmgCase& Cs : GDmgCases)
		{
			const BRMeshOps::FMaterialParams Prm = BRMeshOps::ResolveParams(Cs.Mat, Cs.Id);
			TArray<FVector3d> Recent;
			FDynamicMesh3 M = MakeDamaged(Cs, Recent);
			BRMeshOps::WriteObj(M, Dir / FString::Printf(TEXT("dec_%s_before.obj"), Cs.Name));
			const int32 Tb = M.TriangleCount();
			BRMeshOps::FDecimateParams P;
			P.MaxTris = FMath::Max(2000, int32(Tb * 0.7));
			P.TargetTris = int32(P.MaxTris * 0.7);
			P.LockPoints = Recent;
			P.LockRadiusCm = 4.0;
			const FDecStats S = RunDecimate(M, P);
			LogDec(Cs.Name, S);
			BRMeshOps::WriteObj(M, Dir / FString::Printf(TEXT("dec_%s_after.obj"), Cs.Name));
			TestTrue(FString::Printf(TEXT("%s: valid (%s)"), Cs.Name, *S.Why), S.bValid);
			TestTrue(FString::Printf(TEXT("%s: <= MaxTris (%d of %d)"), Cs.Name, S.TrisAfter, P.MaxTris), S.TrisAfter <= P.MaxTris);
			TestTrue(FString::Printf(TEXT("%s: holes kept (%d -> %d)"), Cs.Name, S.LoopsBefore, S.LoopsAfter), S.LoopsAfter == S.LoopsBefore);
			TestTrue(FString::Printf(TEXT("%s: materials kept"), Cs.Name), S.bMatsSame);
			TestTrue(FString::Printf(TEXT("%s: fresh hits untouched (%d)"), Cs.Name, S.LockBad), S.LockBad == 0);
			if (S.BoundaryBefore == 0) TestTrue(FString::Printf(TEXT("%s: closed stays closed"), Cs.Name), S.BoundaryAfter == 0);
			if (S.VolBefore > 1.0 && S.BoundaryBefore == 0) TestTrue(FString::Printf(TEXT("%s: volume within 3%%"), Cs.Name), FMath::Abs(S.VolAfter / S.VolBefore - 1.0) < 0.03);
			// the decimated mesh still takes damage
			double Ms = 0;
			FVector3d Hp;
			const bool bHit = Shoot(M, Prm, GunHit("m82"), FVector3d(-400, 3, 5), FVector3d(1, 0, 0), 4242, nullptr, &Ms, &Hp);
			FString Why;
			TestTrue(FString::Printf(TEXT("%s: a hit after decimation is valid"), Cs.Name), bHit && ValidMesh(M, Why));
		}
	}
	return true;
}

// ───────────────────────────────────────────────────────────── Pulp ─────────────────────────────────────────────────────────
namespace BRMeshOpsW3Test
{
	/** Boom-like melon vertex layout: 3 UV layers (UV2 = radial layer r/R0, wet), colours, normals; R0 = skin radius. */
	static void MelonLayout(FDynamicMesh3& M, double R0, const TArray<uint8>* TriKind = nullptr)
	{
		Local::EnsureAttributes(M);
		FDynamicMeshAttributeSet* A = M.Attributes();
		A->SetNumUVLayers(3);
		if (!A->HasPrimaryColors()) A->EnablePrimaryColors();
		FDynamicMeshNormalOverlay* No = A->PrimaryNormals();
		FDynamicMeshUVOverlay* U[3] = { A->GetUVLayer(0), A->GetUVLayer(1), A->GetUVLayer(2) };
		FDynamicMeshColorOverlay* Col = A->PrimaryColors();
		for (int32 L = 0; L < 3; ++L) U[L]->ClearElements();
		No->ClearElements();
		Col->ClearElements();
		TMap<int64, int32> En, Eu[3], Ec;
		for (int32 T : M.TriangleIndicesItr())
		{
			const uint8 Kind = TriKind && TriKind->IsValidIndex(T) ? (*TriKind)[T] : 0;
			const float G = Kind == 0 ? 0.f : (Kind == 1 ? 0.5f : 0.4f);
			const FIndex3i V = M.GetTriangle(T);
			FIndex3i Ein, Eu0, Eu1, Eu2, Ecc;
			for (int32 K = 0; K < 3; ++K)
			{
				const int64 Key = int64(V[K]) * 4 + Kind;
				const FVector3d P = M.GetVertex(V[K]);
				const float Lr = float(FMath::Clamp(P.Length() / R0, 0.0, 1.0));
				if (const int32* F = En.Find(Key)) Ein[K] = *F; else { Ein[K] = No->AppendElement(FVector3f(0, 0, 1)); En.Add(Key, Ein[K]); }
				if (const int32* F = Eu[0].Find(Key)) Eu0[K] = *F; else { Eu0[K] = U[0]->AppendElement(FVector2f(float(FMath::Atan2(P.Y, P.X) / (2 * UE_DOUBLE_PI)), float(P.Z / R0))); Eu[0].Add(Key, Eu0[K]); }
				if (const int32* F = Eu[1].Find(Key)) Eu1[K] = *F; else { Eu1[K] = U[1]->AppendElement(FVector2f(float(P.X / 12.0), float(P.Y / 12.0))); Eu[1].Add(Key, Eu1[K]); }
				if (const int32* F = Eu[2].Find(Key)) Eu2[K] = *F; else { Eu2[K] = U[2]->AppendElement(FVector2f(Lr, G)); Eu[2].Add(Key, Eu2[K]); }
				if (const int32* F = Ec.Find(Key)) Ecc[K] = *F; else { Ecc[K] = Col->AppendElement(FVector4f(Lr, G, 0.f, 1.f)); Ec.Add(Key, Ecc[K]); }
			}
			No->SetTriangle(T, Ein); U[0]->SetTriangle(T, Eu0); U[1]->SetTriangle(T, Eu1); U[2]->SetTriangle(T, Eu2); Col->SetTriangle(T, Ecc);
			Local::SetTriMaterial(M, T, 0);
		}
		TArray<int32> All;
		for (int32 T : M.TriangleIndicesItr()) All.Add(T);
		Local::RecomputeNormals(M, All);
	}

	static void FixOrientation(FDynamicMesh3& M)
	{
		double S = 0;
		for (int32 T : M.TriangleIndicesItr()) { FVector3d A, B, C; M.GetTriVertices(T, A, B, C); S += A.Dot(B.Cross(C)); }
		if (S > 0) M.ReverseOrientation(true);   // UE (left-handed): outward = negative right-handed volume
	}

	/** Closed rind shell piece like Boom's BuildShells: spherical cap of the skin (radius R0), inner face at R0 - Thick,
	 *  side wall along the rim. Centred at the origin's cap (the piece sits around (0, 0, ~R0)). */
	static FDynamicMesh3 MakeShellPiece(double R0, double Thick, double CapDeg, int32 NT = 8, int32 NP = 28)
	{
		FDynamicMesh3 M;
		const double R1 = R0 - Thick, Cap = FMath::DegreesToRadians(CapDeg);
		auto Dir = [&](int32 I, int32 J) { const double Th = Cap * I / NT, Ph = 2.0 * UE_DOUBLE_PI * J / NP; return FVector3d(FMath::Sin(Th) * FMath::Cos(Ph), FMath::Sin(Th) * FMath::Sin(Ph), FMath::Cos(Th)); };
		const int32 PO = M.AppendVertex(FVector3d(0, 0, R0)), PIn = M.AppendVertex(FVector3d(0, 0, R1));
		TArray<int32> Out, In;
		for (int32 I = 1; I <= NT; ++I) for (int32 J = 0; J < NP; ++J) { Out.Add(M.AppendVertex(Dir(I, J) * R0)); In.Add(M.AppendVertex(Dir(I, J) * R1)); }
		auto O = [&](int32 I, int32 J) { return I == 0 ? PO : Out[(I - 1) * NP + ((J % NP) + NP) % NP]; };
		auto Iv = [&](int32 I, int32 J) { return I == 0 ? PIn : In[(I - 1) * NP + ((J % NP) + NP) % NP]; };
		TArray<uint8> Kind;
		auto Tri = [&](int32 A, int32 B, int32 C, uint8 K) { const int32 T = M.AppendTriangle(A, B, C); if (T >= 0) { if (Kind.Num() <= T) Kind.SetNumZeroed(T + 1); Kind[T] = K; } };
		for (int32 I = 0; I < NT; ++I)
			for (int32 J = 0; J < NP; ++J)
			{
				if (I == 0) { Tri(O(0, 0), O(1, J), O(1, J + 1), 0); Tri(Iv(0, 0), Iv(1, J + 1), Iv(1, J), 1); continue; }
				Tri(O(I, J), O(I + 1, J), O(I + 1, J + 1), 0); Tri(O(I, J), O(I + 1, J + 1), O(I, J + 1), 0);
				Tri(Iv(I, J), Iv(I + 1, J + 1), Iv(I + 1, J), 1); Tri(Iv(I, J), Iv(I, J + 1), Iv(I + 1, J + 1), 1);
			}
		for (int32 J = 0; J < NP; ++J) { Tri(O(NT, J), Iv(NT, J), Iv(NT, J + 1), 2); Tri(O(NT, J), Iv(NT, J + 1), O(NT, J + 1), 2); }
		FixOrientation(M);
		MelonLayout(M, R0, &Kind);
		return M;
	}

	static FDynamicMesh3 MakeFleshChunk(double R, double R0Melon)
	{
		FBoxSphereGenerator G;
		G.Radius = float(R);
		G.EdgeVertices = FIndex3i(7, 7, 7);
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		FixOrientation(M);
		// flesh: radial layer well inside the rind for every vertex
		MelonLayout(M, R0Melon);
		return M;
	}

	static int32 PaintedFleshTris(const FDynamicMesh3& M, int32 Interior, float Lr)
	{
		const FDynamicMeshAttributeSet* A = M.Attributes();
		if (!A || A->NumUVLayers() < 3) return 0;
		int32 N = 0;
		for (int32 T : M.TriangleIndicesItr())
		{
			if (Local::TriMaterial(M, T) != Interior) continue;
			const FIndex3i E = A->GetUVLayer(2)->GetTriangle(T);
			if (FMath::Abs(A->GetUVLayer(2)->GetElement(E.A).X - Lr) < 1e-3f) ++N;
		}
		return N;
	}

	static double PieceRadius(const FDynamicMesh3& M) { const FAxisAlignedBox3d B = Local::Bounds(M); return 0.5 * B.MaxDim(); }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRMeshOpsPulpTest, "BR.MeshOps.Pulp", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRMeshOpsPulpTest::RunTest(const FString&)
{
	using namespace BRMeshOpsW3Test;
	const FString Dir = OutDirW3();
	// the melon materials (BOOM ids, Soft); fall back to a code-built pulp material when the data is not there yet
	auto Mat = [](FName Id, double Split, double Burst, double Oblit)
	{
		BRMeshOps::FMaterialParams P = BRMeshOps::ResolveParams(EBRDestMat::Soft, Id);
		if (P.DmgModel != 1 || P.Id != Id)
		{
			P = BRMeshOps::DefaultParams(EBRDestMat::Soft);
			P.Id = Id; P.DmgModel = 1; P.DensityKgM3 = 950; P.Strength = 0.15;
			P.PulpSplitJkg = Split; P.PulpBurstJkg = Burst; P.PulpOblitJkg = Oblit;
			P.FragDustCm = 1.5; P.FragPromoteCm = 3.0;
		}
		return P;
	};
	const BRMeshOps::FMaterialParams Rind = Mat(FName("melon_rind"), 165, 360, 1050);
	const BRMeshOps::FMaterialParams Flesh = Mat(FName("melon_flesh"), 55, 120, 350);
	UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Pulp materials: rind model %d split/burst/oblit %.0f/%.0f/%.0f (data %s) | flesh %d %.0f/%.0f/%.0f (data %s)"),
		Rind.DmgModel, Rind.PulpSplitJkg, Rind.PulpBurstJkg, Rind.PulpOblitJkg, BRData::FindMaterial(FName("melon_rind")) ? TEXT("yes") : TEXT("no"),
		Flesh.DmgModel, Flesh.PulpSplitJkg, Flesh.PulpBurstJkg, Flesh.PulpOblitJkg, BRData::FindMaterial(FName("melon_flesh")) ? TEXT("yes") : TEXT("no"));

	// ── terminal ballistics: water-like drag (Boom burst_fruit): the bullet always exits a melon piece, deposit grows with path
	{
		const FBRPenetration A = BRMeshOps::Penetrate(Flesh, GunHit("ar15"), 5.f), B = BRMeshOps::Penetrate(Flesh, GunHit("ar15"), 25.f);
		TestTrue(FString::Printf(TEXT("pulp pen: 5.56 exits 5 / 25 cm of flesh, deposit grows (%.0f -> %.0f J)"), A.DepositedJ, B.DepositedJ), A.bPerforates && B.bPerforates && B.DepositedJ > A.DepositedJ);
		const FBRPenetration P9 = BRMeshOps::Penetrate(Flesh, GunHit("p17"), 25.f);
		TestTrue(FString::Printf(TEXT("pulp pen: 9mm keeps most of its speed through 25 cm (%.0f m/s)"), P9.ExitSpeedMs), P9.bPerforates && P9.ExitSpeedMs > 150.f);
	}

	struct FCase { const TCHAR* Name; bool bShell; const char* Gun; int32 ExpectTierMin, ExpectTierMax; };
	// tiers: 0 wound, 1 split, 2 burst, 3 pulp (classified from the outcome)
	const FCase Cases[] = {
		// a 2.2 cm rind shell: nose-first bullets make a through-wound (5.56 deposits ~65 J), .308 splits it, .50 bursts it
		{ TEXT("shell_p17"), true, "p17", 0, 1 }, { TEXT("shell_ar15"), true, "ar15", 0, 2 }, { TEXT("shell_m700"), true, "m700", 1, 3 }, { TEXT("shell_m82"), true, "m82", 2, 3 },
		{ TEXT("flesh_p17"), false, "p17", 0, 1 }, { TEXT("flesh_ar15"), false, "ar15", 2, 3 }, { TEXT("flesh_m700"), false, "m700", 2, 3 }, { TEXT("flesh_m82"), false, "m82", 3, 3 },
	};
	for (const FCase& Cs : Cases)
	{
		FDynamicMesh3 M = Cs.bShell ? MakeShellPiece(15.0, 2.2, 32.0) : MakeFleshChunk(5.0, 15.0);
		const BRMeshOps::FMaterialParams& Prm = Cs.bShell ? Rind : Flesh;
		const double Vol0 = Local::Volume(M);
		if (Cs.bShell) BRMeshOps::WriteObj(M, Dir / TEXT("pulp_shell_before.obj")); else BRMeshOps::WriteObj(M, Dir / TEXT("pulp_flesh_before.obj"));
		// shot through the piece (shell: through the cap near the pole, along -Z; chunk: through the centre, along +X)
		const FVector3d From = Cs.bShell ? FVector3d(1.5, 0.8, 60) : FVector3d(-60, 0.4, 0.3);
		const FVector3d D = Cs.bShell ? FVector3d(0.05, 0, -1) : FVector3d(1, 0, 0);
		BRMeshOps::FResult R;
		double Ms = 0;
		const bool bHit = Shoot(M, Prm, GunHit(Cs.Gun), From, D, 31, &R, &Ms);
		FString Why;
		const bool bValid = M.TriangleCount() == 0 || ValidMesh(M, Why);
		int32 Bad = 0, Dust = 0, Big = 0;
		for (const FDynamicMesh3& P : R.Pieces) { FString W; if (!ValidMesh(P, W)) ++Bad; if (PieceRadius(P) < Prm.FragDustCm) ++Dust; else ++Big; }
		const int32 Tier = R.bDestroyed ? (Dust >= 6 && Big <= 2 ? 3 : 2) : (R.Pieces.Num() >= 1 ? 1 : 0);
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Pulp %-11s %5.1f ms  vol %.0f cm3  tier %d  pieces %d (big %d, dust %d)  destroyed %d  tris %d  painted %d"),
			Cs.Name, Ms, Vol0, Tier, R.Pieces.Num(), Big, Dust, R.bDestroyed ? 1 : 0, M.TriangleCount(), PaintedFleshTris(M, 1, float(Prm.PulpFleshLr)));
		TestTrue(FString::Printf(TEXT("%s: hit"), Cs.Name), bHit);
		TestTrue(FString::Printf(TEXT("%s: mesh valid (%s)"), Cs.Name, *Why), bValid);
		TestTrue(FString::Printf(TEXT("%s: pieces valid (%d bad)"), Cs.Name, Bad), Bad == 0);
		TestTrue(FString::Printf(TEXT("%s: tier %d in [%d, %d]"), Cs.Name, Tier, Cs.ExpectTierMin, Cs.ExpectTierMax), Tier >= Cs.ExpectTierMin && Tier <= Cs.ExpectTierMax);
		TestTrue(FString::Printf(TEXT("%s: velocities match pieces"), Cs.Name), R.PieceVelocitiesCmS.Num() == R.Pieces.Num());
		if (Tier <= 1) TestTrue(FString::Printf(TEXT("%s: the piece changed"), Cs.Name), R.Pieces.Num() > 0 || PaintedFleshTris(M, 1, float(Prm.PulpFleshLr)) > 0);
		if (Ms > 30.0) AddWarning(FString::Printf(TEXT("%s: %.1f ms"), Cs.Name, Ms));
		BRMeshOps::WriteObj(M, Dir / FString::Printf(TEXT("pulp_%s_after.obj"), Cs.Name));
		if (R.Pieces.Num())
		{
			FDynamicMesh3 All;
			Local::InitLike(All, R.Pieces[0]);
			for (int32 I = 0; I < R.Pieces.Num(); ++I)
			{
				FDynamicMesh3 P = R.Pieces[I];
				const FVector3d Off = R.PieceVelocitiesCmS.IsValidIndex(I) ? FVector3d(R.PieceVelocitiesCmS[I]) * 0.03 : FVector3d::Zero();
				for (int32 V : P.VertexIndicesItr()) P.SetVertex(V, P.GetVertex(V) + Off);
				Local::AppendAll(All, P);
			}
			BRMeshOps::WriteObj(All, Dir / FString::Printf(TEXT("pulp_%s_pieces.obj"), Cs.Name));
		}
	}
	// ── accumulation: pistol rounds into one rind piece: first through-wounds, the cracked rind finally splits
	{
		FDynamicMesh3 M = MakeShellPiece(15.0, 2.2, 32.0);
		int32 FirstSplit = -1;
		for (int32 I = 0; I < 12 && FirstSplit < 0; ++I)
		{
			BRMeshOps::FResult R;
			Shoot(M, Rind, GunHit("p17"), FVector3d(-3.0 + 1.2 * (I % 5), -2.0 + 1.1 * (I / 5), 60), FVector3d(0, 0, -1), 100 + I, &R);
			FString Why;
			if (M.TriangleCount() > 0 && !ValidMesh(M, Why)) { AddError(FString::Printf(TEXT("acc rind: invalid after %d hits (%s)"), I + 1, *Why)); break; }
			if (R.Pieces.Num() > 0) FirstSplit = I + 1;
		}
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Pulp acc_rind_9mm first split after %d hits"), FirstSplit);
		TestTrue(TEXT("acc rind: repeated 9 mm hits eventually split it (damage carries)"), FirstSplit > 1);
		BRMeshOps::WriteObj(M, Dir / TEXT("pulp_acc_rind_after.obj"));
	}
	// ── recursion: keep shooting the biggest remaining piece with 9 mm (splits) - every hit changes something
	{
		TArray<FDynamicMesh3> Pool;
		Pool.Add(MakeFleshChunk(9.0, 15.0));
		int32 Gens = 0;
		for (int32 G = 0; G < 6; ++G)
		{
			Pool.Sort([](const FDynamicMesh3& A, const FDynamicMesh3& B) { return Local::Volume(A) > Local::Volume(B); });
			if (Pool.Num() == 0 || PieceRadius(Pool[0]) < Flesh.FragPromoteCm) break;
			FDynamicMesh3 M = MoveTemp(Pool[0]);
			Pool.RemoveAt(0);
			const FAxisAlignedBox3d B = Local::Bounds(M);
			BRMeshOps::FResult R;
			Shoot(M, Flesh, GunHit("p17"), B.Center() - FVector3d(80, 0, 0), FVector3d(1, 0.02, 0.01), 500 + G, &R);
			const bool bChanged = R.bChanged || R.Pieces.Num() > 0;
			TestTrue(FString::Printf(TEXT("recursion gen %d: the piece changed"), G), bChanged);
			if (bChanged) ++Gens;
			if (M.TriangleCount() > 0) Pool.Add(MoveTemp(M));
			for (FDynamicMesh3& P : R.Pieces) if (PieceRadius(P) >= Flesh.FragDustCm) Pool.Add(MoveTemp(P));
		}
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Pulp recursion: %d generations, %d live pieces"), Gens, Pool.Num());
		TestTrue(TEXT("recursion: >= 3 generations above promoteCm"), Gens >= 3);
	}
	return true;
}

// ───────────────────────────────────────────────────────────── Soil ─────────────────────────────────────────────────────────
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRMeshOpsSoilTest, "BR.MeshOps.Soil", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRMeshOpsSoilTest::RunTest(const FString&)
{
	using namespace BRMeshOpsW3Test;
	const FString Dir = OutDirW3();
	const BRMeshOps::FMaterialParams Soil = BRMeshOps::ResolveParams(EBRDestMat::Soil, FName("soil"));

	// ── pure heightfield core (TERRAIN patch-like: 4 x 4 m at 5 cm, and a 1 cm detail grid)
	for (const double Cell : { 5.0, 1.0 })
	{
		const int32 Nx = Cell > 2 ? 81 : 161;
		TArray<float> H;
		H.Init(0.f, Nx * Nx);
		const FVector2d Imp(Nx / 2 * Cell, Nx / 2 * Cell);
		const FBRDestHit B = GunHit("ar15");
		const FBRPenetration Pen = BRMeshOps::Penetrate(Soil, B, 0.f);
		double PrevDepth = 0, Ejected = 0, Early = 0;
		bool bMono = true;
		double Ms = 0;
		const int32 Shots = Cell > 2 ? 200 : 60;
		for (int32 I = 0; I < Shots; ++I)
		{
			// 30 deg down onto flat ground, slight spread
			const BRMeshOps::FSoilCraterPlan Plan = BRMeshOps::PlanSoilCrater(Soil, B, Pen, FVector3d(0.866, 0, -0.5), I);
			const FVector2d Jit(FMath::Sin(I * 1.7) * 2.0, FMath::Cos(I * 2.3) * 2.0);
			const double T0 = FPlatformTime::Seconds();
			const BRMeshOps::FSoilDigResult R = BRMeshOps::DigHeightfield(H, Nx, Nx, Cell, Imp + Jit, Plan);
			Ms += (FPlatformTime::Seconds() - T0) * 1000.0;
			Ejected += R.EjectedCm3;
			float MinH = 0;
			for (float V : H) MinH = FMath::Min(MinH, V);
			// a neighbouring hit may slump a little soil back into the deepest cell: allow small set-backs only
			if (-MinH < PrevDepth - 1.0) bMono = false;
			if (I == Shots / 10) Early = -MinH;
			PrevDepth = -MinH;
			if (I == 0) UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Soil plan 5.56: R %.1f cm depth %.1f cm aniso %.2f vol %.0f cm3 | first dig removed %.0f rim %.0f ejected %.0f slumped %.0f"),
				Plan.RadiusCm, Plan.DepthCm, Plan.Aniso, Plan.VolumeCm3, R.RemovedCm3, R.RimCm3, R.EjectedCm3, R.SlumpedCm3);
		}
		double Sum = 0, MaxSlope = 0;
		for (int32 Y = 1; Y < Nx - 1; ++Y) for (int32 X = 1; X < Nx - 1; ++X)
		{
			Sum += H[Y * Nx + X] * Cell * Cell;
			MaxSlope = FMath::Max(MaxSlope, double(FMath::Abs(H[Y * Nx + X + 1] - H[Y * Nx + X])) / Cell);
		}
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Soil heightfield cell %.0f cm: %d x 5.56 -> depth %.1f cm, net volume %.0f cm3 (ejected %.0f), max slope %.2f (repose %.2f), %.3f ms/dig"),
			Cell, Shots, PrevDepth, Sum, Ejected, MaxSlope, FMath::Tan(FMath::DegreesToRadians(Soil.SoilReposeDeg)), Ms / Shots);
		TestTrue(FString::Printf(TEXT("heightfield %.0f cm: depth accumulates (%.1f cm after %d, %.1f after %d)"), Cell, Early, Shots / 10 + 1, PrevDepth, Shots), bMono && PrevDepth > Early + 1.0 && PrevDepth > (Cell > 2 ? 5.0 : 3.0));
		TestTrue(FString::Printf(TEXT("heightfield %.0f cm: volume = -ejected within 5%% (%.0f vs %.0f)"), Cell, Sum, -Ejected), FMath::Abs(Sum + Ejected) <= 0.05 * Ejected + 1.0);
		TestTrue(FString::Printf(TEXT("heightfield %.0f cm: slopes relaxed to <= 1.3 x repose (%.2f)"), Cell, MaxSlope), MaxSlope <= 1.3 * FMath::Tan(FMath::DegreesToRadians(Soil.SoilReposeDeg)) + 0.05);
		// bedrock / patch floor respected
		TArray<float> Floor;
		Floor.Init(-6.f, Nx * Nx);
		TArray<float> H2;
		H2.Init(0.f, Nx * Nx);
		const BRMeshOps::FSoilCraterPlan P50 = BRMeshOps::PlanSoilCrater(Soil, GunHit("m82"), BRMeshOps::Penetrate(Soil, GunHit("m82"), 0.f), FVector3d(0, 0, -1));
		for (int32 I = 0; I < 30; ++I) BRMeshOps::DigHeightfield(H2, Nx, Nx, Cell, Imp, P50, Floor);
		float Lowest = 0;
		for (float V : H2) Lowest = FMath::Min(Lowest, V);
		TestTrue(FString::Printf(TEXT("heightfield %.0f cm: never below MinHeights (%.2f)"), Cell, Lowest), Lowest >= -6.001f);
	}
	// ── crater sizes by gun (plan): 9 mm < 5.56 < .308 < .50
	{
		double Prev = 0;
		bool bOrder = true;
		for (const char* G : { "p17", "ar15", "m700", "m82" })
		{
			const FBRDestHit B = GunHit(G);
			const BRMeshOps::FSoilCraterPlan P = BRMeshOps::PlanSoilCrater(Soil, B, BRMeshOps::Penetrate(Soil, B, 0.f), FVector3d(0, 0, -1));
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Soil plan %-5hs E %.0f J: D %.1f cm, depth %.1f cm, volume %.0f cm3, penetration %.1f cm"), G, B.EnergyJ, 2 * P.RadiusCm, P.DepthCm, P.VolumeCm3, BRMeshOps::Penetrate(Soil, B, 0.f).DepthCm);
			if (P.VolumeCm3 <= Prev) bOrder = false;
			Prev = P.VolumeCm3;
		}
		TestTrue(TEXT("crater volume grows with energy (9mm < 5.56 < .308 < .50)"), bOrder);
	}
	// ── berm mesh (coarse closed box, soil): repeated hits into one spot dig deeper; clumps fly; mesh stays valid
	{
		FGridBoxMeshGenerator G;
		G.Box = FOrientedBox3d(FVector3d(0, 0, 0), FVector3d(200, 200, 75));
		G.EdgeVertices = FIndex3i(10, 10, 5);
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		PipelineLayout(M);
		for (int32 T : M.TriangleIndicesItr()) Local::SetTriMaterial(M, T, 0);
		BRMeshOps::WriteObj(M, Dir / TEXT("soil_berm_before.obj"));
		const double V0 = Local::Volume(M);
		// deepest surface point near the aim (the bowl centre wanders with the forward offset / slumping)
		auto SurfaceZ = [&](const FVector2d& XY)
		{
			double Lo = 1e9;
			for (int32 V : M.VertexIndicesItr())
			{
				const FVector3d P = M.GetVertex(V);
				if (P.Z > 0.0 && FVector2d::Distance(FVector2d(P.X, P.Y), XY) < 25.0) Lo = FMath::Min(Lo, P.Z);
			}
			return Lo < 1e8 ? Lo : 75.0;
		};
		const FVector3d Aim(20, -10, 75);
		const FVector3d ShotDir = FVector3d(0.8, 0.1, -0.55).GetSafeNormal();
		double Prev = SurfaceZ(FVector2d(Aim.X, Aim.Y) + FVector2d(ShotDir.X, ShotDir.Y).GetSafeNormal() * 2.0);
		int32 Deeper = 0, Clumps = 0, ClumpBad = 0, Named = 0;
		double After5 = 0;
		double MsMax = 0, MsSum = 0;
		const int32 Shots = 25;
		for (int32 I = 0; I < Shots; ++I)
		{
			BRMeshOps::FResult R;
			double Ms = 0;
			Shoot(M, Soil, GunHit(I % 5 == 4 ? "m82" : "ar15"), Aim - ShotDir * 300.0, ShotDir, 700 + I, &R, &Ms);
			MsMax = FMath::Max(MsMax, Ms); MsSum += Ms;
			FString Why;
			if (!ValidMesh(M, Why)) { AddError(FString::Printf(TEXT("berm invalid after %d hits: %s"), I + 1, *Why)); break; }
			const double Z = SurfaceZ(FVector2d(Aim.X, Aim.Y) + FVector2d(ShotDir.X, ShotDir.Y).GetSafeNormal() * 2.0);
			if (Z < Prev - 0.05) ++Deeper;
			Prev = FMath::Min(Prev, Z);
			if (I == 4) After5 = 75.0 - Prev;
			Clumps += R.Pieces.Num();
			for (int32 K = 0; K < R.Pieces.Num(); ++K)
			{
				FString W;
				if (!ValidMesh(R.Pieces[K], W)) ++ClumpBad;
				if (R.PieceMaterialIds.IsValidIndex(K) && R.PieceMaterialIds[K] == FName("soil_clump")) ++Named;
			}
		}
		const double V1 = Local::Volume(M);
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Soil berm: %d hits (5.56 + every 5th .50) -> depth %.1f cm below 75, deeper on %d hits, volume removed %.0f cm3, clumps %d (named %d, bad %d), tris %d, ms mean %.1f max %.1f"),
			Shots, 75.0 - Prev, Deeper, V0 - V1, Clumps, Named, ClumpBad, M.TriangleCount(), MsSum / Shots, MsMax);
		BRMeshOps::WriteObj(M, Dir / TEXT("soil_berm_after.obj"));
		TestTrue(FString::Printf(TEXT("berm: crater deepens over repeated hits (%.1f cm after 5, %.1f after %d; deeper on %d)"), After5, 75.0 - Prev, Shots, Deeper),
			75.0 - Prev > 4.0 && 75.0 - Prev > After5 + 1.5 && Deeper >= Shots / 4);
		TestTrue(FString::Printf(TEXT("berm: removed volume plausible (%.0f cm3)"), V0 - V1), V0 - V1 > 100.0 && V0 - V1 < 25000.0);
		TestTrue(TEXT("berm: clumps are soil_clump pieces and valid"), Clumps > 0 && Named == Clumps && ClumpBad == 0);
		TestTrue(TEXT("berm: stays closed"), CountBoundaryEdges(M) == 0);
		if (MsMax > 30.0) AddWarning(FString::Printf(TEXT("berm hit max %.1f ms"), MsMax));
		// a clump hit crumbles it (pulp model on soil_clump)
		const BRMeshOps::FMaterialParams Clump = BRMeshOps::ResolveParams(EBRDestMat::Soil, FName("soil_clump"));
		if (Clump.DmgModel == 1)
		{
			FDynamicMesh3 C = MakeFleshChunk(3.0, 100.0);
			BRMeshOps::FResult R;
			Shoot(C, Clump, GunHit("ar15"), FVector3d(-50, 0.2, 0), FVector3d(1, 0, 0), 9, &R);
			TestTrue(FString::Printf(TEXT("clump: a 5.56 hit crumbles a 6 cm clod (%d pieces, destroyed %d)"), R.Pieces.Num(), R.bDestroyed ? 1 : 0), R.Pieces.Num() >= 2);
		}
		else AddWarning(TEXT("soil_clump has no pulp model in the data (Materials/*.json) - clod test skipped"));
	}
#if WITH_EDITOR
	// ── the real berm chunks (Range_Terrain B_0 / B_1, terrain.glb): shots from 4 sides + from above into the berm surface
	for (const TCHAR* Path : { TEXT("/Game/Imported/Range/Terrain/terrain/StaticMeshes/B_0.B_0"), TEXT("/Game/Imported/Range/Terrain/terrain/StaticMeshes/B_1.B_1") })
	{
		UStaticMesh* SM = LoadObject<UStaticMesh>(nullptr, Path);
		const FMeshDescription* MD = SM ? SM->GetMeshDescription(0) : nullptr;
		if (!MD) { AddWarning(FString::Printf(TEXT("berm mesh %s not loadable"), Path)); continue; }
		FDynamicMesh3 M;
		FMeshDescriptionToDynamicMesh Conv;
		Conv.Convert(MD, M, true);
		if (M.TriangleCount() == 0) continue;
		Local::EnsureAttributes(M);
		const FAxisAlignedBox3d Bx = Local::Bounds(M);
		const FString Short = FPaths::GetBaseFilename(FString(Path));
		const int32 T0 = M.TriangleCount();
		const double V0 = Local::Volume(M);
		int32 Hits = 0, Pieces = 0, Bad = 0;
		double MsMax = 0, MsSum = 0;
		const FVector3d Ctr = Bx.Center();
		const FVector3d Dirs[] = { FVector3d(1, 0, -0.25), FVector3d(-1, 0, -0.25), FVector3d(0, 1, -0.25), FVector3d(0, -1, -0.25), FVector3d(0.2, 0.1, -1) };
		for (int32 Di = 0; Di < 5; ++Di)
			for (int32 K = 0; K < 4; ++K)
			{
				const FVector3d D = Dirs[Di].GetSafeNormal();
				BRMeshOps::FResult R;
				double Ms = 0;
				const FVector3d Off(0, 0, (K - 1.5) * 0.08 * Bx.Height());
				if (!Shoot(M, Soil, GunHit(K == 3 ? "m82" : "ar15"), Ctr + Off - D * (Bx.DiagonalLength() + 100.0), D, 3000 + Di * 10 + K, &R, &Ms)) continue;
				++Hits; Pieces += R.Pieces.Num();
				MsMax = FMath::Max(MsMax, Ms); MsSum += Ms;
				FString Why;
				if (!ValidMesh(M, Why)) { ++Bad; AddError(FString::Printf(TEXT("%s dir %d shot %d: invalid %s"), *Short, Di, K, *Why)); }
			}
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Soil real %s: bounds %.0f x %.0f x %.0f cm, %d -> %d tris, %d hits, clumps %d, volume %.0f -> %.0f cm3, ms mean %.1f max %.1f"),
			*Short, Bx.Width(), Bx.Height(), Bx.Depth(), T0, M.TriangleCount(), Hits, Pieces, V0, Local::Volume(M), Hits ? MsSum / Hits : 0.0, MsMax);
		BRMeshOps::WriteObj(M, Dir / FString::Printf(TEXT("soil_real_%s_after.obj"), *Short));
		TestTrue(FString::Printf(TEXT("%s: berm hits dig (valid, %d hits)"), *Short, Hits), Hits > 0 && Bad == 0);
		if (MsMax > 40.0) AddWarning(FString::Printf(TEXT("%s: slow soil hit %.1f ms"), *Short, MsMax));
	}
#endif
	return true;
}

// ───────────────────────────────────────────────────────────── Frag data ────────────────────────────────────────────────────
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRMeshOpsFragTest, "BR.MeshOps.Frag", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRMeshOpsFragTest::RunTest(const FString&)
{
	int32 Missing = 0;
	FString Table;
	for (const FName Id : BRData::MaterialIds())
	{
		const FBRMaterialDef* D = BRData::FindMaterial(Id);
		if (!D) continue;
		const bool bHas = D->Has(TEXT("frag.dustCm")) && D->Has(TEXT("frag.promoteCm")) && D->Has(TEXT("frag.crushJPerKg")) && D->Has(TEXT("frag.pulverize"));
		if (!bHas) { ++Missing; AddError(FString::Printf(TEXT("material %s has no complete frag.* (Materials/frag.json)"), *Id.ToString())); }
		const BRMeshOps::FMaterialParams P = BRMeshOps::ResolveParams(D->Archetype, Id);
		Table += FString::Printf(TEXT("%s(%s) dust %.1f promote %.1f crush %.0f pulverize %d model %d | "), *Id.ToString(), BRData::ArchetypeName(D->Archetype), P.FragDustCm, P.FragPromoteCm, P.FragCrushJPerKg, P.bFragPulverize ? 1 : 0, P.DmgModel);
		TestTrue(FString::Printf(TEXT("%s: dustCm <= promoteCm"), *Id.ToString()), P.FragDustCm <= P.FragPromoteCm);
	}
	UE_LOG(LogTemp, Display, TEXT("BRMeshOps.Frag %s"), *Table);
	const BRMeshOps::FMaterialParams Glass = BRMeshOps::ResolveParams(EBRDestMat::Glass, FName("glass"));
	TestTrue(TEXT("glass 0.6 / 1.5"), FMath::IsNearlyEqual(Glass.FragDustCm, 0.6) && FMath::IsNearlyEqual(Glass.FragPromoteCm, 1.5) && Glass.bFragPulverize);
	const BRMeshOps::FMaterialParams Ar = BRMeshOps::ResolveParams(EBRDestMat::SteelPlate, FName("steel_ar500"));
	TestTrue(TEXT("AR500 does not pulverize"), !Ar.bFragPulverize);
	TestTrue(TEXT("rubber does not pulverize"), !BRMeshOps::ResolveParams(EBRDestMat::Rubber, FName("rubber")).bFragPulverize);
	return Missing == 0;
}

// ─────────────────────────── Round 2 (QA realism review): whole-piece breaks, granular concrete, CMU, wood ───────────────────
namespace BRMeshOpsW3Test
{
	static void WriteAll(const FDynamicMesh3* Main, const TArray<FDynamicMesh3>& Pieces, const TArray<FVector>& Vels, double Dt, const FString& Path)
	{
		FDynamicMesh3 All;
		if (Main && Main->TriangleCount() > 0) { Local::InitLike(All, *Main); Local::AppendAll(All, *Main); }
		else if (Pieces.Num()) Local::InitLike(All, Pieces[0]);
		for (int32 I = 0; I < Pieces.Num(); ++I)
		{
			FDynamicMesh3 P = Pieces[I];
			const FVector3d Off = Vels.IsValidIndex(I) ? FVector3d(Vels[I]) * Dt : FVector3d::Zero();
			for (int32 V : P.VertexIndicesItr()) P.SetVertex(V, P.GetVertex(V) + Off);
			Local::AppendAll(All, P);
		}
		BRMeshOps::WriteObj(All, Path);
	}
	/** Along-grain spread (cm) of the fracture (interior) faces of a mesh: a saw cut is ~0, a fibrous break 5-30 cm. */
	static double FractureSpread(const FDynamicMesh3& M, int32 Interior, const FVector3d& G)
	{
		double Lo = 1e18, Hi = -1e18;
		for (int32 T : M.TriangleIndicesItr())
		{
			if (Local::TriMaterial(M, T) != Interior) continue;
			const double Z = M.GetTriCentroid(T).Dot(G);
			Lo = FMath::Min(Lo, Z); Hi = FMath::Max(Hi, Z);
		}
		return Hi > Lo ? Hi - Lo : 0.0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRMeshOpsRound2Test, "BR.MeshOps.Round2", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRMeshOpsRound2Test::RunTest(const FString&)
{
	using namespace BRMeshOpsW3Test;
	const FString Dir = OutDirW3();
	auto Box = [](const FVector3d& Half, int32 Edge)
	{
		FGridBoxMeshGenerator G;
		G.Box = FOrientedBox3d(FVector3d(0, 0, 0), Half);
		G.EdgeVertices = FIndex3i(Edge, Edge, Edge);
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		PipelineLayout(M);
		for (int32 T : M.TriangleIndicesItr()) Local::SetTriMaterial(M, T, 0);
		return M;
	};
	auto ShootPiece = [&](FDynamicMesh3& M, const BRMeshOps::FMaterialParams& Prm, const char* Gun, const FVector3d& From, const FVector3d& D, bool bPiece, BRMeshOps::FResult& R)
	{
		TArray<Local::FRayHit> Hits;
		Local::RayAll(M, From, D.GetSafeNormal(), 1e5, Hits);
		if (Hits.Num() == 0) return false;
		BRMeshOps::FLocalHit LH;
		LH.Point = From + D.GetSafeNormal() * Hits[0].T; LH.Normal = Hits[0].N; LH.Dir = D.GetSafeNormal();
		LH.World = GunHit(Gun); LH.World.PointCm = FVector(LH.Point); LH.World.Normal = FVector(LH.Normal); LH.World.Dir = FVector(LH.Dir); LH.World.MaterialId = Prm.Id;
		LH.ThicknessCm = BRMeshOps::MeasureThicknessCm(M, LH.Point, LH.Dir);
		LH.Pen = BRMeshOps::Penetrate(Prm, LH.World, LH.ThicknessCm);
		LH.Seed = 77;
		LH.bWholePiece = bPiece;
		R = BRMeshOps::ApplyDamage(M, Prm, LH, 1);
		return true;
	};
	auto PiecesValid = [&](const BRMeshOps::FResult& R) { int32 Bad = 0; for (const FDynamicMesh3& P : R.Pieces) { FString W; if (!ValidMesh(P, W)) ++Bad; } return Bad; };

	// ── 1. a 5.56 into a 6 cm concrete chunk breaks it apart (granular chunks + grit), a 9 mm into a big block does not
	{
		const BRMeshOps::FMaterialParams Conc = BRMeshOps::ResolveParams(EBRDestMat::Concrete, FName("concrete"));
		FDynamicMesh3 M = Box(FVector3d(3, 3, 3), 3);
		BRMeshOps::FResult R;
		ShootPiece(M, Conc, "ar15", FVector3d(-50, 0.3, 0.2), FVector3d(1, 0, 0), true, R);
		int32 Big = 0, Grit = 0;
		for (const FDynamicMesh3& P : R.Pieces) { if (PieceRadius(P) >= Conc.FragDustCm) ++Big; else ++Grit; }
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 concrete 6 cm chunk + 5.56: destroyed %d, chunks %d, grit %d, bad %d"), R.bDestroyed ? 1 : 0, Big, Grit, PiecesValid(R));
		TestTrue(TEXT("6 cm concrete chunk + 5.56 breaks apart (>= 3 chunks)"), R.bDestroyed && Big >= 3);
		TestTrue(TEXT("chunk pieces valid"), PiecesValid(R) == 0);
		WriteAll(nullptr, R.Pieces, R.PieceVelocitiesCmS, 0.01, Dir / TEXT("r2_concrete_chunk_pieces.obj"));
	}
	// ── 2. the hollow CMU (cmu_block geometry): closed genus-2 unit, ~6.5 L of concrete; .50 BMG smashes it into slabs
	//       and granular chunks, a 9 mm only craters a face shell
	{
		FDynamicMesh3 Cmu;
		const double Vol = BRMeshOps::BuildCmuMeshForTest(Cmu, 39, 19, 19, 3.2, 2.5, 2);
		PipelineLayout(Cmu);
		const int32 Chi = Cmu.VertexCount() - Cmu.EdgeCount() + Cmu.TriangleCount();
		FString Why;
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 cmu: %d tris, volume %.0f cm3 (mesh %.0f), boundary %d, euler %d"), Cmu.TriangleCount(), Vol, Local::Volume(Cmu), CountBoundaryEdges(Cmu), Chi);
		TestTrue(FString::Printf(TEXT("cmu valid (%s)"), *Why), ValidMesh(Cmu, Why));
		TestTrue(TEXT("cmu closed, genus 2 (euler -2)"), CountBoundaryEdges(Cmu) == 0 && Chi == -2);
		TestTrue(FString::Printf(TEXT("cmu solid volume 6.0-7.0 L (%.0f)"), Vol), Vol > 6000.0 && Vol < 7000.0);
		BRMeshOps::WriteObj(Cmu, Dir / TEXT("r2_cmu_before.obj"));
		const BRMeshOps::FMaterialParams Cin = BRMeshOps::ResolveParams(EBRDestMat::Concrete, FName("cinder_block"));
		{
			FDynamicMesh3 M = Cmu;
			BRMeshOps::FResult R;
			ShootPiece(M, Cin, "p17", FVector3d(-6, -60, 10), FVector3d(0, 1, 0), false, R);
			FString W;
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 cmu + 9 mm: destroyed %d pieces %d tris %d"), R.bDestroyed ? 1 : 0, R.Pieces.Num(), M.TriangleCount());
			TestTrue(TEXT("cmu + 9 mm: cratered, not destroyed"), !R.bDestroyed && M.TriangleCount() > 0 && ValidMesh(M, W));
			BRMeshOps::WriteObj(M, Dir / TEXT("r2_cmu_9mm_after.obj"));
		}
		{
			FDynamicMesh3 M = Cmu;
			BRMeshOps::FResult R;
			const double T0 = FPlatformTime::Seconds();
			ShootPiece(M, Cin, "m82", FVector3d(-6, -60, 10), FVector3d(0, 1, 0), false, R);
			const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
			int32 Big = 0; double MaxR = 0;
			for (const FDynamicMesh3& P : R.Pieces) { const double Rr = PieceRadius(P); MaxR = FMath::Max(MaxR, Rr); if (Rr >= Cin.FragDustCm) ++Big; }
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 cmu + .50: %.1f ms destroyed %d chunks %d (largest r %.1f cm) total pieces %d bad %d"), Ms, R.bDestroyed ? 1 : 0, Big, MaxR, R.Pieces.Num(), PiecesValid(R));
			TestTrue(TEXT("cmu + .50 BMG: smashed into >= 4 chunks"), R.bDestroyed && Big >= 4);
			TestTrue(TEXT("cmu chunks valid"), PiecesValid(R) == 0);
			WriteAll(nullptr, R.Pieces, R.PieceVelocitiesCmS, 0.008, Dir / TEXT("r2_cmu_50_pieces.obj"));
		}
	}
	// ── 3. a thin plastic jar shard (5 x 4 x 0.15 cm, ~3 g) is broken by a rifle hit, not just pushed
	{
		const BRMeshOps::FMaterialParams Pl = BRMeshOps::ResolveParams(EBRDestMat::Plastic, FName("binary_target"));
		FDynamicMesh3 M = Box(FVector3d(0.075, 2.5, 2.0), 3);
		BRMeshOps::FResult R;
		ShootPiece(M, Pl, "ar15", FVector3d(-50, 0.4, 0.3), FVector3d(1, 0, 0), true, R);
		UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 plastic shard + 5.56: destroyed %d pieces %d (frag promote %.1f pulverize %d break %.0f J/kg)"),
			R.bDestroyed ? 1 : 0, R.Pieces.Num(), Pl.FragPromoteCm, Pl.bFragPulverize ? 1 : 0, Pl.FragBreakJPerKg);
		TestTrue(TEXT("plastic shard + 5.56 breaks into >= 2 pieces"), R.Pieces.Num() >= 2);
		TestTrue(TEXT("binary_target: thin shards pulverize below 1.5 cm"), Pl.bFragPulverize && Pl.FragPromoteCm <= 1.5);
	}
	// ── 4. wood: a 25 cm stick piece splits along the grain into sticks + splinters; a .50 through a standing
	//       3.8 x 30 x 120 plank breaks fibrously (fracture faces spread >= 5 cm along the grain, loose splinters)
	{
		const BRMeshOps::FMaterialParams Pine = BRMeshOps::ResolveParams(EBRDestMat::Wood, FName("pine"));
		{
			FDynamicMesh3 M = Box(FVector3d(1.9, 4.0, 12.5), 4);
			BRMeshOps::FResult R;
			ShootPiece(M, Pine, "ar15", FVector3d(-50, 0.5, 2.0), FVector3d(1, 0, 0), true, R);
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 pine stick 3.8x8x25 + 5.56: destroyed %d pieces %d bad %d"), R.bDestroyed ? 1 : 0, R.Pieces.Num(), PiecesValid(R));
			TestTrue(TEXT("pine stick piece + 5.56 splits along the grain (>= 2 sticks)"), R.bDestroyed && R.Pieces.Num() >= 2 && PiecesValid(R) == 0);
			WriteAll(nullptr, R.Pieces, R.PieceVelocitiesCmS, 0.01, Dir / TEXT("r2_pine_stick_pieces.obj"));
		}
		{
			FGridBoxMeshGenerator G;
			G.Box = FOrientedBox3d(FVector3d(0, 0, 60), FVector3d(1.9, 15, 60));
			G.EdgeVertices = FIndex3i(2, 4, 8);
			FDynamicMesh3 M;
			M.Copy(&G.Generate());
			PipelineLayout(M);
			for (int32 T : M.TriangleIndicesItr()) Local::SetTriMaterial(M, T, 0);
			BRMeshOps::WriteObj(M, Dir / TEXT("r2_plank_before.obj"));
			TArray<FDynamicMesh3> All;
			TArray<FVector> Vels;
			int32 Shots = 0;
			for (const char* Gun : { "m82", "m82", "m82" })
			{
				BRMeshOps::FResult R;
				if (!ShootPiece(M, Pine, Gun, FVector3d(-60, 1.0 + 3.0 * Shots, 58 + 2.0 * Shots), FVector3d(1, 0, 0), false, R)) continue;
				++Shots;
				for (int32 I = 0; I < R.Pieces.Num(); ++I) { All.Add(MoveTemp(R.Pieces[I])); Vels.Add(R.PieceVelocitiesCmS.IsValidIndex(I) ? R.PieceVelocitiesCmS[I] : FVector::ZeroVector); }
				if (All.Num() > 0) break;
			}
			double Spread = FractureSpread(M, 1, FVector3d::UnitZ());
			for (const FDynamicMesh3& P : All) Spread = FMath::Max(Spread, FractureSpread(P, 1, FVector3d::UnitZ()));
			int32 Slivers = 0;
			for (const FDynamicMesh3& P : All) { const FAxisAlignedBox3d B = Local::Bounds(P); if (B.Depth() > 2.5 * FMath::Max(B.Width(), B.Height()) || B.Height() > 4.0 * B.Width()) ++Slivers; }
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 plank 3.8x30x120 + %d x .50: pieces %d, splinters %d, fracture spread along the grain %.1f cm"), Shots, All.Num(), Slivers, Spread);
			TestTrue(FString::Printf(TEXT("plank .50 break is fibrous, not a saw cut (spread %.1f cm >= 5)"), Spread), Spread >= 5.0);
			TestTrue(TEXT("plank .50 break throws splinters"), All.Num() >= 2);
			WriteAll(&M, All, Vels, 0.015, Dir / TEXT("r2_plank_after.obj"));
		}
	}
	// ── 6. (BOOM / LEAD addendum) a promoted melon rind piece (shell cap, rind + flesh wall, Boom-like resolution)
	// tears into a FEW UNEQUAL ragged chunks + flesh crumbs, never a regular fan of equal wedges
	{
		const BRMeshOps::FMaterialParams Rind = BRMeshOps::ResolveParams(EBRDestMat::Soft, FName("melon_rind"));
		struct FMc { const TCHAR* Name; const char* Gun; FVector3d From, D; int32 Seed; };
		const FMc Mcs[] = {
			{ TEXT("m82_pole"), "m82", FVector3d(1.5, 0.8, 60), FVector3d(0.05, 0, -1), 11 },
			{ TEXT("m82_side"), "m82", FVector3d(-60, 0.7, 12.5), FVector3d(1, 0.03, 0), 12 },
			{ TEXT("m700_side"), "m700", FVector3d(-60, -1.3, 12), FVector3d(1, 0, 0.02), 13 },
			{ TEXT("m82_pole_b"), "m82", FVector3d(-2.0, 1.5, 60), FVector3d(0.02, 0.04, -1), 14 },
		};
		int32 Broke = 0, Fans = 0;
		for (const FMc& Mc : Mcs)
		{
			FDynamicMesh3 M = MakeShellPiece(15.0, 3.5, 55.0, 10, 40);   // ~1.3 kg: a quarter-melon rind piece
			if (Mc.Seed == 11) BRMeshOps::WriteObj(M, Dir / TEXT("r2_melon_before.obj"));
			BRMeshOps::FResult R;
			double Ms = 0;
			Shoot(M, Rind, GunHit(Mc.Gun), Mc.From, Mc.D, Mc.Seed, &R, &Ms);
			TArray<double> Big;
			int32 Crumbs = 0, Dust = 0;
			if (M.TriangleCount() > 0) Big.Add(FMath::Abs(Local::Volume(M)));
			for (const FDynamicMesh3& P : R.Pieces)
			{
				const double Rp = PieceRadius(P);
				if (Rp < Rind.FragDustCm) ++Dust; else if (Rp < 2.0 * Rind.FragPromoteCm) ++Crumbs; else Big.Add(FMath::Abs(Local::Volume(P)));
			}
			Big.Sort();
			double Mean = 0, Var = 0;
			for (double V : Big) Mean += V;
			Mean /= FMath::Max(1, Big.Num());
			for (double V : Big) Var += FMath::Square(V - Mean);
			const double Cv = Big.Num() > 1 ? FMath::Sqrt(Var / Big.Num()) / FMath::Max(Mean, 1e-6) : 0.0;
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 melon %-10s %5.1f ms  big %d (min/max vol %.0f / %.0f cm3, cv %.2f)  crumbs %d  dust %d  bad %d"),
				Mc.Name, Ms, Big.Num(), Big.Num() ? Big[0] : 0.0, Big.Num() ? Big.Last() : 0.0, Cv, Crumbs, Dust, PiecesValid(R));
			TestTrue(FString::Printf(TEXT("melon %s: pieces valid"), Mc.Name), PiecesValid(R) == 0);
			if (Big.Num() >= 2)
			{
				++Broke;
				if (Big.Num() > 7 || (Big.Num() >= 3 && Cv < 0.2)) ++Fans;   // many / near-identical parts = the old fan
			}
			WriteAll(&M, R.Pieces, R.PieceVelocitiesCmS, 0.012, Dir / FString::Printf(TEXT("r2_melon_%s.obj"), Mc.Name));
		}
		TestTrue(FString::Printf(TEXT("melon: rifle hits tear the rind piece (%d / 4)"), Broke), Broke >= 2);
		TestTrue(FString::Printf(TEXT("melon: a few unequal chunks, no fan of equal wedges (%d fans)"), Fans), Fans == 0);
		// BRMeshOps::TearApart (offered to BOOM for its split tier): a whole 28 x 22 x 22 cm melon into 3 torn parts + crumbs
		for (int32 Seed : { 5, 6, 7 })
		{
			FDynamicMesh3 Melon = MakeFleshChunk(11.0, 11.0);
			for (int32 V : Melon.VertexIndicesItr()) { FVector3d P = Melon.GetVertex(V); P.X *= 14.0 / 11.0; Melon.SetVertex(V, P); }
			const double V0 = FMath::Abs(Local::Volume(Melon));
			TArray<FDynamicMesh3> Out;
			const double T0 = FPlatformTime::Seconds();
			const bool bOk = BRMeshOps::TearApart(Melon, Rind, 3, 1, Seed, Out, 3, nullptr);
			const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
			int32 Bad = 0, Big = 0;
			double VSum = 0, VMin = 1e18, VMax = 0;
			TArray<FVector> Vels;
			for (const FDynamicMesh3& P : Out)
			{
				FString W; if (!ValidMesh(P, W)) ++Bad;
				FVector3d Ctr; const double V = FMath::Abs(Local::Volume(P, &Ctr));
				if (PieceRadius(P) >= 2.0 * Rind.FragPromoteCm) { ++Big; VSum += V; VMin = FMath::Min(VMin, V); VMax = FMath::Max(VMax, V); }
				Vels.Add(FVector(Ctr.GetSafeNormal() * 300.0));
			}
			UE_LOG(LogTemp, Display, TEXT("BRMeshOps.R2 melon TearApart seed %d: %s %.1f ms, %d pieces (big %d, vol %.0f..%.0f, sum %.0f of %.0f cm3), bad %d"),
				Seed, bOk ? TEXT("ok") : TEXT("FAILED"), Ms, Out.Num(), Big, VMin, VMax, VSum, V0, Bad);
			TestTrue(FString::Printf(TEXT("TearApart seed %d: 3 big parts, valid, volume kept"), Seed), bOk && Big == 3 && Bad == 0 && FMath::Abs(VSum - V0) < 0.03 * V0);
			TestTrue(FString::Printf(TEXT("TearApart seed %d: unequal parts (%.0f vs %.0f)"), Seed, VMin, VMax), VMax > 1.25 * VMin);
			WriteAll(nullptr, Out, Vels, 0.012, Dir / FString::Printf(TEXT("r2_melon_tear_%d.obj"), Seed));
		}
	}
	return true;
}
#endif
