// COVERAGE: mesh helpers (static mesh render LOD -> FDynamicMesh3, convex hulls, card materials, hashing).
#include "Destruction/BRCoverageImpl.h"

#include "CompGeom/ConvexHull3.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicMeshOverlay.h"
#include "Engine/StaticMesh.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "PhysicsEngine/ConvexElem.h"
#include "StaticMeshResources.h"

using namespace UE::Geometry;

namespace BRCoverage
{
bool MeshFromStaticMesh(const UStaticMesh* Mesh, int32 MaxTris, FDynamicMesh3& Out, int32* OutLod)
{
	const FStaticMeshRenderData* RD = Mesh ? Mesh->GetRenderData() : nullptr;
	if (!RD || RD->LODResources.Num() == 0)
	{
		return false;
	}
	int32 Lod = 0;
	while (Lod + 1 < RD->LODResources.Num() && RD->LODResources[Lod].GetNumTriangles() > MaxTris)
	{
		++Lod;
	}
	const FStaticMeshLODResources& L = RD->LODResources[Lod];
	if (L.GetNumTriangles() == 0 || L.GetNumTriangles() > MaxTris)
	{
		return false;
	}
	const FPositionVertexBuffer& Pos = L.VertexBuffers.PositionVertexBuffer;
	const FStaticMeshVertexBuffer& Vb = L.VertexBuffers.StaticMeshVertexBuffer;
	if (!Pos.GetVertexData() || Pos.GetNumVertices() == 0 || L.IndexBuffer.GetIndexDataSize() == 0 || !Vb.GetTangentData())
	{
		return false;   // CPU copies discarded (cooked build)
	}
	if (OutLod)
	{
		*OutLod = Lod;
	}
	const FIndexArrayView Idx = L.IndexBuffer.GetArrayView();
	const int32 NV = Pos.GetNumVertices();
	const int32 NumUV = FMath::Clamp(static_cast<int32>(Vb.GetNumTexCoords()), 1, 2);
	Out.Clear();
	Out.EnableTriangleGroups();
	Out.EnableAttributes();
	FDynamicMeshAttributeSet* At = Out.Attributes();
	At->SetNumUVLayers(NumUV);
	At->EnableMaterialID();
	At->EnableTangents();
	FDynamicMeshNormalOverlay* No = At->PrimaryNormals();
	FDynamicMeshNormalOverlay* Tx = At->PrimaryTangents();
	FDynamicMeshNormalOverlay* Ty = At->PrimaryBiTangents();
	FDynamicMeshMaterialAttribute* MatId = At->GetMaterialID();
	// weld render vertices by position (render data splits at UV / normal seams; the overlays keep the seams)
	TMap<FVector3f, int32> Weld;
	Weld.Reserve(NV);
	TArray<int32> VidOf;
	VidOf.SetNumUninitialized(NV);
	for (int32 I = 0; I < NV; ++I)
	{
		const FVector3f P = Pos.VertexPosition(I);
		if (const int32* F = Weld.Find(P))
		{
			VidOf[I] = *F;
		}
		else
		{
			const int32 V = Out.AppendVertex(FVector3d(P));
			Weld.Add(P, V);
			VidOf[I] = V;
		}
	}
	TArray<int32> ElemParent, ElemN, ElemT, ElemB, ElemU0, ElemU1;
	ElemParent.Init(INDEX_NONE, NV);
	ElemN.Init(INDEX_NONE, NV);
	ElemT.Init(INDEX_NONE, NV);
	ElemB.Init(INDEX_NONE, NV);
	ElemU0.Init(INDEX_NONE, NV);
	ElemU1.Init(INDEX_NONE, NV);
	auto Elements = [&](int32 Rv, int32 Vid, int32& En, int32& Et, int32& Eb, int32& E0, int32& E1)
	{
		if (ElemParent[Rv] == Vid)
		{
			En = ElemN[Rv];
			Et = ElemT[Rv];
			Eb = ElemB[Rv];
			E0 = ElemU0[Rv];
			E1 = ElemU1[Rv];
			return;
		}
		const FVector4f Tz = Vb.VertexTangentZ(Rv);
		En = No->AppendElement(FVector3f(Tz.X, Tz.Y, Tz.Z));
		No->SetParentVertex(En, Vid);
		const FVector4f TxV = Vb.VertexTangentX(Rv);
		Et = Tx->AppendElement(FVector3f(TxV.X, TxV.Y, TxV.Z));
		Tx->SetParentVertex(Et, Vid);
		Eb = Ty->AppendElement(Vb.VertexTangentY(Rv));
		Ty->SetParentVertex(Eb, Vid);
		E0 = At->GetUVLayer(0)->AppendElement(Vb.GetVertexUV(Rv, 0));
		At->GetUVLayer(0)->SetParentVertex(E0, Vid);
		E1 = INDEX_NONE;
		if (NumUV > 1)
		{
			E1 = At->GetUVLayer(1)->AppendElement(Vb.GetVertexUV(Rv, 1));
			At->GetUVLayer(1)->SetParentVertex(E1, Vid);
		}
		if (ElemParent[Rv] == INDEX_NONE)
		{
			ElemParent[Rv] = Vid;
			ElemN[Rv] = En;
			ElemT[Rv] = Et;
			ElemB[Rv] = Eb;
			ElemU0[Rv] = E0;
			ElemU1[Rv] = E1;
		}
	};
	for (const FStaticMeshSection& S : L.Sections)
	{
		for (uint32 T = 0; T < S.NumTriangles; ++T)
		{
			const int32 R0 = Idx[S.FirstIndex + T * 3 + 0], R1 = Idx[S.FirstIndex + T * 3 + 1], R2 = Idx[S.FirstIndex + T * 3 + 2];
			FIndex3i Tv(VidOf[R0], VidOf[R1], VidOf[R2]);
			if (Tv.A == Tv.B || Tv.B == Tv.C || Tv.A == Tv.C)
			{
				continue;
			}
			int32 Tid = Out.AppendTriangle(Tv);
			if (Tid < 0)
			{
				// non-manifold / duplicate (two-sided cards): this triangle gets its own vertices
				Tv = FIndex3i(Out.AppendVertex(Out.GetVertex(Tv.A)), Out.AppendVertex(Out.GetVertex(Tv.B)), Out.AppendVertex(Out.GetVertex(Tv.C)));
				Tid = Out.AppendTriangle(Tv);
				if (Tid < 0)
				{
					continue;
				}
			}
			int32 N0, N1, N2, T0, T1, T2, B0, B1, B2, U0, U1, U2, V0, V1, V2;
			Elements(R0, Tv.A, N0, T0, B0, U0, V0);
			Elements(R1, Tv.B, N1, T1, B1, U1, V1);
			Elements(R2, Tv.C, N2, T2, B2, U2, V2);
			No->SetTriangle(Tid, FIndex3i(N0, N1, N2));
			Tx->SetTriangle(Tid, FIndex3i(T0, T1, T2));
			Ty->SetTriangle(Tid, FIndex3i(B0, B1, B2));
			At->GetUVLayer(0)->SetTriangle(Tid, FIndex3i(U0, U1, U2));
			if (NumUV > 1)
			{
				At->GetUVLayer(1)->SetTriangle(Tid, FIndex3i(V0, V1, V2));
			}
			MatId->SetValue(Tid, S.MaterialIndex);
		}
	}
	return Out.TriangleCount() > 0;
}

double HullOf(const TArray<FVector3d>& PtsIn, int32 MaxPts, FKConvexElem& Out)
{
	if (PtsIn.Num() < 4)
	{
		return 0.0;
	}
	// farthest-point subset first (bounded cost on big point sets), then the exact hull of that subset
	TArray<FVector3d> Pts;
	const int32 Want = FMath::Clamp(MaxPts * 4, 16, 256);
	if (PtsIn.Num() > Want)
	{
		TArray<double> Dist;
		Dist.Init(TNumericLimits<double>::Max(), PtsIn.Num());
		int32 Next = 0;
		for (int32 K = 1; K < PtsIn.Num(); ++K)
		{
			if (PtsIn[K].Z < PtsIn[Next].Z)
			{
				Next = K;
			}
		}
		while (Pts.Num() < Want)
		{
			Pts.Add(PtsIn[Next]);
			double Best = -1.0;
			for (int32 K = 0; K < PtsIn.Num(); ++K)
			{
				Dist[K] = FMath::Min(Dist[K], FVector3d::DistSquared(PtsIn[K], Pts.Last()));
				if (Dist[K] > Best)
				{
					Best = Dist[K];
					Next = K;
				}
			}
			if (Best <= 1e-6)
			{
				break;
			}
		}
	}
	else
	{
		Pts = PtsIn;
	}
	FConvexHull3d Hull;
	if (Pts.Num() < 4 || !Hull.Solve(TArrayView<const FVector3d>(Pts)))
	{
		return 0.0;
	}
	TSet<int32> Used;
	for (const FIndex3i& T : Hull.GetTriangles())
	{
		Used.Add(T.A);
		Used.Add(T.B);
		Used.Add(T.C);
	}
	TArray<FVector3d> Hp;
	for (const int32 I : Used)
	{
		Hp.Add(Pts[I]);
	}
	if (Hp.Num() > MaxPts)
	{
		TArray<FVector3d> Sel;
		TArray<double> Dist;
		Dist.Init(TNumericLimits<double>::Max(), Hp.Num());
		int32 Next = 0;
		while (Sel.Num() < MaxPts)
		{
			Sel.Add(Hp[Next]);
			double Best = -1.0;
			for (int32 K = 0; K < Hp.Num(); ++K)
			{
				Dist[K] = FMath::Min(Dist[K], FVector3d::DistSquared(Hp[K], Sel.Last()));
				if (Dist[K] > Best)
				{
					Best = Dist[K];
					Next = K;
				}
			}
			if (Best <= 0.0)
			{
				break;
			}
		}
		Hp = MoveTemp(Sel);
	}
	FConvexHull3d H2;
	if (Hp.Num() < 4 || !H2.Solve(TArrayView<const FVector3d>(Hp)))
	{
		return 0.0;
	}
	Out.VertexData.Reset();
	TSet<int32> U2;
	for (const FIndex3i& T : H2.GetTriangles())
	{
		U2.Add(T.A);
		U2.Add(T.B);
		U2.Add(T.C);
	}
	FBox Bx(ForceInit);
	for (const int32 I : U2)
	{
		Out.VertexData.Add(FVector(Hp[I]));
		Bx += FVector(Hp[I]);
	}
	if (Out.VertexData.Num() < 4 || Bx.GetExtent().GetMin() < 0.05)
	{
		Out.VertexData.Reset();
		return 0.0;   // flat / needle: no rigid shape (Chaos NaN inertia)
	}
	Out.UpdateElemBox();
	double Vol = 0.0;
	const FVector3d C = FVector3d(Bx.GetCenter());
	for (const FIndex3i& T : H2.GetTriangles())
	{
		Vol += FMath::Abs((Hp[T.A] - C).Dot((Hp[T.B] - C).Cross(Hp[T.C] - C))) / 6.0;
	}
	return Vol;
}

bool IsCardMaterial(const UMaterialInterface* M)
{
	if (!M)
	{
		return false;
	}
	static TArray<FString> Bases, Keys;
	static int32 V = -1;
	static double T = -1.0;
	if (V != BRData::Version() || FPlatformTime::Seconds() - T > 2.0)
	{
		V = BRData::Version();
		T = FPlatformTime::Seconds();
		Bases = {TEXT("M_BR_Foliage"), TEXT("M_BR_Grass")};
		Keys = {TEXT("leaf"), TEXT("leaves"), TEXT("needle"), TEXT("grass"), TEXT("flower"), TEXT("foliage")};
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (const TSharedPtr<FJsonObject> Tr = BRData::Obj(Cfg(), TEXT("trees")))
		{
			if (Tr->TryGetArrayField(TEXT("cardBaseMaterials"), A) && A)
			{
				Bases.Reset();
				for (const TSharedPtr<FJsonValue>& X : *A)
				{
					Bases.Add(X->AsString());
				}
			}
			if (Tr->TryGetArrayField(TEXT("cardKeywords"), A) && A)
			{
				Keys.Reset();
				for (const TSharedPtr<FJsonValue>& X : *A)
				{
					Keys.Add(X->AsString().ToLower());
				}
			}
		}
	}
	if (const UMaterial* B = const_cast<UMaterialInterface*>(M)->GetBaseMaterial())
	{
		for (const FString& S : Bases)
		{
			if (B->GetName() == S)
			{
				return true;
			}
		}
	}
	const FString N = M->GetName().ToLower();
	for (const FString& K : Keys)
	{
		if (N.Contains(K))
		{
			return true;
		}
	}
	return false;
}

double Hash01(uint64 A, uint64 B)
{
	uint64 X = A * 0x9E3779B97F4A7C15ull ^ (B + 0x632BE59BD9B4E019ull + (A << 6) + (A >> 2));
	X ^= X >> 33;
	X *= 0xff51afd7ed558ccdull;
	X ^= X >> 33;
	X *= 0xc4ceb9fe1a85ec53ull;
	X ^= X >> 33;
	return static_cast<double>(X >> 11) * (1.0 / 9007199254740992.0);
}

FVector3d TriNormalOut(const FDynamicMesh3& M, int32 Tid)
{
	FVector3d A, B, C;
	M.GetTriVertices(Tid, A, B, C);
	// UE winding (left-handed): the outward normal is (C - A) x (B - A), as FDynamicMesh3::GetTriNormal / VectorUtil::Normal
	return (C - A).Cross(B - A).GetSafeNormal();
}
}
