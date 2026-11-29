// WAVE 3 round 2 (MATS): "cmu_block" spawnable generator - a real hollow concrete masonry unit instead of a solid box, so a
// cinder block breaks the way real ones do (QA review W3_rec_cinder, reference Broken_Cinder_Block): face shells and webs
// come off as slabs around the two hollow cores.
// Geometry: nominal 8 x 8 x 16 in unit = actual 15 5/8 x 7 5/8 x 7 5/8 in (39 x 19 x 19 cm); two cores; face shells 1 1/4 in
// (3.2 cm) and webs 1 in (2.5 cm) - the ASTM C90 minimum face-shell / web thicknesses for an 8 in hollow load-bearing unit.
// Mass ~11-13 kg at the cinder_block density (1900 kg/m3, ~46 % hollow).
// Shape keys ("shape": {"type": "generator", "name": "cmu_block", ...}): sizeCm [L, W, H] (39, 19, 19), faceShellCm (3.2),
// webCm (2.5), cores (2), material (render material path; default the look material M_BR_PBR, coloured by the data look).
// Pivot = bottom centre (the actor stands on the ground). Closed 2-manifold of genus 2 (cores open at top and bottom),
// hard edges (normal seams per face), planar UVs (1 UV = 50 cm), material slot 0.
#include "CoreMinimal.h"
#include "Data/BRBehaviour.h"
#include "Data/BRGameData.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UObjectGlobals.h"

namespace BRMeshOpsCmu
{
	using namespace UE::Geometry;

	/** Builds the hollow unit into Out (cm, pivot at the bottom centre). Returns the solid volume (cm3). */
	static double BuildCmu(FDynamicMesh3& Out, double L, double W, double H, double Shell, double Web, int32 Cores)
	{
		Out = FDynamicMesh3();
		Out.EnableAttributes();
		Out.Attributes()->EnableMaterialID();
		Cores = FMath::Clamp(Cores, 1, 3);
		Shell = FMath::Clamp(Shell, 0.5, 0.45 * W);
		Web = FMath::Clamp(Web, 0.5, 0.3 * L);
		// plan grid: x breaks (end webs + cores + mid webs), y breaks (face shells)
		TArray<double> Xs;
		Xs.Add(-0.5 * L);
		const double CoreL = (L - (Cores + 1) * Web) / Cores;
		for (int32 K = 0; K < Cores; ++K)
		{
			const double X0 = -0.5 * L + Web + K * (CoreL + Web);
			Xs.Add(X0);
			Xs.Add(X0 + CoreL);
		}
		Xs.Add(0.5 * L);
		const double Ys[4] = { -0.5 * W, -0.5 * W + Shell, 0.5 * W - Shell, 0.5 * W };
		const int32 NX = Xs.Num(), NY = 4;
		auto IsCore = [&](int32 I, int32 J) { return J == 1 && (I % 2) == 1; };   // cells between X[2k+1] and X[2k+2], middle row
		TArray<int32> Vb, Vt;   // bottom / top grid vertices
		for (int32 J = 0; J < NY; ++J)
			for (int32 I = 0; I < NX; ++I)
			{
				Vb.Add(Out.AppendVertex(FVector3d(Xs[I], Ys[J], 0.0)));
				Vt.Add(Out.AppendVertex(FVector3d(Xs[I], Ys[J], H)));
			}
		auto Id = [NX](int32 I, int32 J) { return J * NX + I; };
		FDynamicMeshNormalOverlay* No = Out.Attributes()->PrimaryNormals();
		FDynamicMeshUVOverlay* Uv = Out.Attributes()->GetUVLayer(0);
		// one quad (A,B,C,D counter-clockwise seen from outside, right-handed) with its own face normal / UV elements
		auto Quad = [&](int32 A, int32 B, int32 C, int32 D, const FVector3f& Nrm)
		{
			const int32 Vv[4] = { A, B, C, D };
			int32 En[4], Eu[4];
			const FVector3d Nd(Nrm);
			const FVector3d Ax = FMath::Abs(Nd.Z) > 0.5 ? FVector3d::UnitX() : FVector3d::UnitZ();
			const FVector3d T1 = Ax.Cross(Nd).GetSafeNormal(), T2 = Nd.Cross(T1);
			for (int32 K = 0; K < 4; ++K)
			{
				const FVector3d P = Out.GetVertex(Vv[K]);
				En[K] = No->AppendElement(Nrm);
				Eu[K] = Uv->AppendElement(FVector2f(float(P.Dot(T1) / 50.0), float(P.Dot(T2) / 50.0)));
			}
			// UE: outward normal = (C-A) x (B-A): a right-handed CCW quad is emitted reversed
			const int32 Tri[2][3] = { { 0, 2, 1 }, { 0, 3, 2 } };
			for (int32 T = 0; T < 2; ++T)
			{
				const int32 Tid = Out.AppendTriangle(Vv[Tri[T][0]], Vv[Tri[T][1]], Vv[Tri[T][2]]);
				if (Tid < 0) continue;
				No->SetTriangle(Tid, FIndex3i(En[Tri[T][0]], En[Tri[T][1]], En[Tri[T][2]]));
				Uv->SetTriangle(Tid, FIndex3i(Eu[Tri[T][0]], Eu[Tri[T][1]], Eu[Tri[T][2]]));
				Out.Attributes()->GetMaterialID()->SetValue(Tid, 0);
			}
		};
		// top (+Z) and bottom (-Z) faces: every non-core cell
		for (int32 J = 0; J + 1 < NY; ++J)
			for (int32 I = 0; I + 1 < NX; ++I)
			{
				if (IsCore(I, J)) continue;
				Quad(Vt[Id(I, J)], Vt[Id(I + 1, J)], Vt[Id(I + 1, J + 1)], Vt[Id(I, J + 1)], FVector3f(0, 0, 1));
				Quad(Vb[Id(I, J)], Vb[Id(I, J + 1)], Vb[Id(I + 1, J + 1)], Vb[Id(I + 1, J)], FVector3f(0, 0, -1));
			}
		// outer walls (one quad per grid segment so they share the top / bottom edges)
		for (int32 I = 0; I + 1 < NX; ++I)
		{
			Quad(Vb[Id(I, 0)], Vb[Id(I + 1, 0)], Vt[Id(I + 1, 0)], Vt[Id(I, 0)], FVector3f(0, -1, 0));                     // -Y face
			Quad(Vb[Id(I + 1, NY - 1)], Vb[Id(I, NY - 1)], Vt[Id(I, NY - 1)], Vt[Id(I + 1, NY - 1)], FVector3f(0, 1, 0));   // +Y face
		}
		for (int32 J = 0; J + 1 < NY; ++J)
		{
			Quad(Vb[Id(NX - 1, J)], Vb[Id(NX - 1, J + 1)], Vt[Id(NX - 1, J + 1)], Vt[Id(NX - 1, J)], FVector3f(1, 0, 0));   // +X end
			Quad(Vb[Id(0, J + 1)], Vb[Id(0, J)], Vt[Id(0, J)], Vt[Id(0, J + 1)], FVector3f(-1, 0, 0));                     // -X end
		}
		// core walls (normals point into the core)
		for (int32 K = 0; K < Cores; ++K)
		{
			const int32 I0 = 1 + 2 * K, I1 = I0 + 1;
			Quad(Vb[Id(I1, 1)], Vb[Id(I0, 1)], Vt[Id(I0, 1)], Vt[Id(I1, 1)], FVector3f(0, 1, 0));    // core wall facing +Y (inner side of the -Y shell)
			Quad(Vb[Id(I0, 2)], Vb[Id(I1, 2)], Vt[Id(I1, 2)], Vt[Id(I0, 2)], FVector3f(0, -1, 0));   // facing -Y
			Quad(Vb[Id(I0, 1)], Vb[Id(I0, 2)], Vt[Id(I0, 2)], Vt[Id(I0, 1)], FVector3f(1, 0, 0));    // web side facing +X
			Quad(Vb[Id(I1, 2)], Vb[Id(I1, 1)], Vt[Id(I1, 1)], Vt[Id(I1, 2)], FVector3f(-1, 0, 0));   // facing -X
		}
		// orientation guard: the UE convention gives a negative right-handed signed volume for outward faces
		double S6 = 0;
		for (int32 T : Out.TriangleIndicesItr()) { FVector3d A, B, C; Out.GetTriVertices(T, A, B, C); S6 += A.Dot(B.Cross(C)); }
		if (S6 > 0) Out.ReverseOrientation(true);
		return FMath::Abs(S6) / 6.0;
	}

	static bool GenCmuBlock(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 Seed, FBRGenerated& Out)
	{
		const FVector Size = BRData::Vec(Shape, TEXT("sizeCm"), FVector(39.0, 19.0, 19.0));
		const double Shell = BRData::Num(Shape, TEXT("faceShellCm"), 3.2);
		const double Web = BRData::Num(Shape, TEXT("webCm"), 2.5);
		const int32 Cores = int32(BRData::Num(Shape, TEXT("cores"), 2.0));
		const double Vol = BuildCmu(Out.Mesh, Size.X, Size.Y, Size.Z, Shell, Web, Cores);
		if (Out.Mesh.TriangleCount() == 0) return false;
		const FString MatPath = BRData::Str(Shape, TEXT("material"), TEXT("/Game/Range/Materials/M_BR_PBR.M_BR_PBR"));
		Out.Materials.Add(LoadObject<UMaterialInterface>(nullptr, *MatPath));
		Out.VolumeCm3 = float(Vol);
		// simple collision: the outer box (bullets use the complex mesh, so they find the cores)
		TArray<FVector> Hull;
		for (int32 K = 0; K < 8; ++K)
			Hull.Add(FVector((K & 1) ? 0.5 * Size.X : -0.5 * Size.X, (K & 2) ? 0.5 * Size.Y : -0.5 * Size.Y, (K & 4) ? Size.Z : 0.0));
		Out.ConvexHulls.Add(MoveTemp(Hull));
		return true;
	}
}

BR_REGISTER_GENERATOR("cmu_block", BRMeshOpsCmu::GenCmuBlock)

namespace BRMeshOps
{
	/** Tests: the cmu_block geometry without the registry / materials. */
	double BuildCmuMeshForTest(UE::Geometry::FDynamicMesh3& Out, double L, double W, double H, double Shell, double Web, int32 Cores)
	{
		return BRMeshOpsCmu::BuildCmu(Out, L, W, H, Shell, Web, Cores);
	}
}
