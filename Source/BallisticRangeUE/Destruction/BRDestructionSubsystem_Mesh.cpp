// SUBSTRATE: geometry side of UBRDestructionSubsystem -- static mesh source -> FDynamicMesh3 (render LOD CPU copies or
// MeshDescription), exact ray thickness, replacement dynamic-mesh components, physics debris pieces.
// PIPE (wave 2): sources are built on workers with an immutable query snapshot (AABB tree for big meshes), volume / area
// and the members of merged meshes; ray thickness runs on query snapshots; the replacement component itself is created
// by the pipeline (BRDestructionSubsystem_Pipe.cpp) when the worker's conversion lands.
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Pipe.h"

#include "Async/Async.h"
#include "CompGeom/ConvexHull3.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Destruction/BRDestructionFx.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicMeshOverlay.h"
#include "DynamicMesh/MeshTransforms.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MeshQueries.h"
#include "Selections/MeshConnectedComponents.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "PhysicsEngine/BodySetup.h"
#include "Rendering/NaniteResources.h"
#include "StaticMeshResources.h"
#include "Water/BRWaterSubsystem.h"
#include "Destruction/BRDamageSurface.h"
#include "Materials/Material.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#if WITH_EDITOR
#include "MeshDescription.h"
#include "MeshDescriptionToDynamicMesh.h"
#include "StaticMeshAttributes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogBRDestMesh, Log, All);

static TAutoConsoleVariable<int32> CVarPiecePhys(TEXT("br.dest.PiecePhys"), 1,
	TEXT("CORE: physics of pieces created from now on. 0 = the 13:00 setup (32-point hulls, CCD small OR fast, engine sleep), "
	     "1 = fragments.physics.tuneMask (destruction.json), >= 2 = bit mask of single tunings for A/B: 2 hull points, 4 debris sleep thresholds, 8 solver "
	     "iterations, 16 force sleep + CCD off when slow, 32 gravel ignores bodies, 64 mass floor, 128 CCD small AND fast, "
	     "256 ground-safe pushes, 512 box below boxBelowCm."));

static int32 PiecePhysMask()
{
	if (!BRDestCfg::Get().bFragments)
	{
		return 0;
	}
	const int32 V = CVarPiecePhys.GetValueOnGameThread();
	return V == 1 ? BRDestCfg::Get().PieceTuneMask : (V <= 0 ? 0 : V);
}

bool BRDestPipe::PiecePhysTuned()
{
	return PiecePhysMask() != 0;
}

bool BRDestPipe::PiecePhysBit(int32 Bit)
{
	return (PiecePhysMask() & Bit) != 0;
}

using namespace UE::Geometry;

/** Convex hull of Pts reduced to MaxPts vertices (farthest-point sampling of the hull vertices): cheap physics cooking.
 *  Falls back to the bounding box. Returns the hull volume (cm3). */
double BRDestPipe::MakeHull(const TArray<FVector3d>& Pts, int32 MaxPts, FKAggregateGeom& Agg, const FAxisAlignedBox3d& Bb)
{
	double Vol = 0.0;
	FConvexHull3d Hull;
	if (Pts.Num() >= 4 && Hull.Solve(TArrayView<const FVector3d>(Pts)))
	{
		TSet<int32> UsedSet;
		for (const FIndex3i& T : Hull.GetTriangles())
		{
			UsedSet.Add(T.A);
			UsedSet.Add(T.B);
			UsedSet.Add(T.C);
		}
		TArray<FVector3d> Hp;
		for (const int32 I : UsedSet)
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
			FConvexHull3d H2;
			if (Sel.Num() >= 4 && H2.Solve(TArrayView<const FVector3d>(Sel)))
			{
				Hull = MoveTemp(H2);
				Hp = MoveTemp(Sel);
			}
			else
			{
				Hp.SetNum(0);
			}
		}
		if (Hp.Num() >= 4)
		{
			// volume from the final hull's triangles (indices into Hp when reduced, Pts otherwise)
			const TArray<FVector3d>& Src = Hp.Num() <= MaxPts && UsedSet.Num() > MaxPts ? Hp : Pts;
			for (const FIndex3i& T : Hull.GetTriangles())
			{
				Vol += FVector3d::DotProduct(Src[T.A], FVector3d::CrossProduct(Src[T.B], Src[T.C])) / 6.0;
			}
			FKConvexElem E;
			for (const FVector3d& P : Hp)
			{
				E.VertexData.Add(FVector(P));
			}
			E.UpdateElemBox();
			Agg.ConvexElems.Add(E);
			Vol = FMath::Abs(Vol);
		}
	}
	if (Agg.ConvexElems.Num() == 0 || Vol < 0.05)
	{
		Agg.ConvexElems.Reset();
		FKBoxElem Box(FMath::Max(0.6, Bb.Width()), FMath::Max(0.6, Bb.Height()), FMath::Max(0.6, Bb.Depth()));
		Box.Center = FVector(Bb.Center());
		Agg.BoxElems.Add(Box);
		Vol = FMath::Max(0.6, Bb.Width()) * FMath::Max(0.6, Bb.Height()) * FMath::Max(0.6, Bb.Depth());
	}
	return Vol;
}

// ─── source geometry ─────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRDestructionSubsystem::BuildFromRenderData(UStaticMesh* Mesh, int32 MaxTris, FDynamicMesh3& Out, FString& Origin)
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
	if (L.GetNumTriangles() > MaxTris || L.GetNumTriangles() == 0)
	{
		return false;
	}
	const FPositionVertexBuffer& Pos = L.VertexBuffers.PositionVertexBuffer;
	const FStaticMeshVertexBuffer& Vb = L.VertexBuffers.StaticMeshVertexBuffer;
	if (!Pos.GetVertexData() || Pos.GetNumVertices() == 0 || L.IndexBuffer.GetIndexDataSize() == 0 || !Vb.GetTangentData())
	{
		return false;   // CPU copies discarded (cooked build)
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
	At->EnableTangents();   // the built (MikkT) tangent frame: auto tangents darken faces with mirrored UVs
	FDynamicMeshNormalOverlay* No = At->PrimaryNormals();
	FDynamicMeshNormalOverlay* Tx = At->PrimaryTangents();
	FDynamicMeshNormalOverlay* Ty = At->PrimaryBiTangents();
	FDynamicMeshMaterialAttribute* MatId = At->GetMaterialID();

	// weld render vertices by position (render data splits at UV / normal seams; overlays keep the seams)
	TMap<FVector3f, int32> Weld;
	Weld.Reserve(NV);
	TArray<int32> VidOf;
	VidOf.SetNumUninitialized(NV);
	for (int32 I = 0; I < NV; ++I)
	{
		const FVector3f P = Pos.VertexPosition(I);
		if (const int32* Found = Weld.Find(P))
		{
			VidOf[I] = *Found;
		}
		else
		{
			const int32 V = Out.AppendVertex(FVector3d(P));
			Weld.Add(P, V);
			VidOf[I] = V;
		}
	}
	// overlay elements per (render vertex), created lazily with the parent vertex they were first used with
	TArray<int32> ElemN, ElemUV0, ElemUV1, ElemParent, ElemTx, ElemTy;
	ElemN.Init(INDEX_NONE, NV);
	ElemTx.Init(INDEX_NONE, NV);
	ElemTy.Init(INDEX_NONE, NV);
	ElemUV0.Init(INDEX_NONE, NV);
	ElemUV1.Init(INDEX_NONE, NV);
	ElemParent.Init(INDEX_NONE, NV);
	auto Elements = [&](int32 Rv, int32 Vid, int32& En, int32& E0, int32& E1, int32& Et, int32& Eb)
	{
		if (ElemParent[Rv] == Vid)
		{
			En = ElemN[Rv];
			E0 = ElemUV0[Rv];
			E1 = ElemUV1[Rv];
			Et = ElemTx[Rv];
			Eb = ElemTy[Rv];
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
			ElemUV0[Rv] = E0;
			ElemUV1[Rv] = E1;
			ElemTx[Rv] = Et;
			ElemTy[Rv] = Eb;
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
				continue;   // degenerate after welding
			}
			int32 Tid = Out.AppendTriangle(Tv);
			if (Tid < 0)
			{
				// non-manifold / duplicate: give this triangle its own vertices
				Tv = FIndex3i(Out.AppendVertex(Out.GetVertex(Tv.A)), Out.AppendVertex(Out.GetVertex(Tv.B)), Out.AppendVertex(Out.GetVertex(Tv.C)));
				Tid = Out.AppendTriangle(Tv);
				if (Tid < 0)
				{
					continue;
				}
			}
			int32 N0, N1, N2, U0, U1, U2, V0, V1, V2, T0, T1, T2, B0, B1, B2;
			Elements(R0, Tv.A, N0, U0, V0, T0, B0);
			Elements(R1, Tv.B, N1, U1, V1, T1, B1);
			Elements(R2, Tv.C, N2, U2, V2, T2, B2);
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
	Origin = FString::Printf(TEXT("%s lod%d"), Mesh->IsNaniteEnabled() && Lod == 0 ? TEXT("nanite-fallback") : TEXT("render"), Lod);
	return Out.TriangleCount() > 0;
}

bool UBRDestructionSubsystem::BuildFromMeshDescription(UStaticMesh* Mesh, int32 MaxTris, FDynamicMesh3& Out, FString& Origin)
{
#if WITH_EDITOR
	// game thread only (loads the bulk data)
	if (!Mesh || !Mesh->IsNaniteEnabled() || Mesh->GetNumSourceModels() == 0)
	{
		return false;
	}
	if (Mesh->GetSourceModel(0).BuildSettings.bRecomputeNormals)
	{
		return false;   // the source normals are not the rendered ones (recomputed at build): use the render data
	}
	const FStaticMeshRenderData* RD = Mesh->GetRenderData();
	if (!RD || !RD->HasValidNaniteData())
	{
		return false;
	}
	const int32 InTris = RD->NaniteResourcesPtr.IsValid() ? static_cast<int32>(RD->NaniteResourcesPtr->NumInputTriangles) : TNumericLimits<int32>::Max();
	if (InTris > MaxTris)
	{
		return false;
	}
	const double L0 = FPlatformTime::Seconds();
	const FMeshDescription* Md = Mesh->GetMeshDescription(0);
	const double LoadMs = (FPlatformTime::Seconds() - L0) * 1000.0;
	if (!Md || Md->Triangles().Num() == 0 || Md->Triangles().Num() > MaxTris)
	{
		return false;
	}
	FMeshDescriptionToDynamicMesh Conv;
	Conv.bPrintDebugMessages = false;
	Conv.bEnableOutputGroups = false;
	Conv.Convert(Md, Out, false);
	if (!Out.HasAttributes() || Out.TriangleCount() == 0)
	{
		return false;
	}
	// polygon group -> material slot (by imported slot name, else by index)
	FStaticMeshConstAttributes Attr(*Md);
	TPolygonGroupAttributesConstRef<FName> SlotNames = Attr.GetPolygonGroupMaterialSlotNames();
	TMap<int32, int32> Remap;
	for (const FPolygonGroupID G : Md->PolygonGroups().GetElementIDs())
	{
		int32 Slot = Mesh->GetMaterialIndexFromImportedMaterialSlotName(SlotNames[G]);
		if (Slot == INDEX_NONE)
		{
			Slot = FMath::Clamp(G.GetValue(), 0, FMath::Max(0, Mesh->GetStaticMaterials().Num() - 1));
		}
		Remap.Add(G.GetValue(), Slot);
	}
	if (FDynamicMeshMaterialAttribute* M = Out.Attributes()->GetMaterialID())
	{
		for (const int32 T : Out.TriangleIndicesItr())
		{
			if (const int32* S = Remap.Find(M->GetValue(T)))
			{
				M->SetValue(T, *S);
			}
		}
	}
	Origin = FString::Printf(TEXT("meshdesc (load %.1f ms)"), LoadMs);
	return true;
#else
	return false;
#endif
}

// ─── query snapshots / merged-mesh members (pure, worker-thread safe) ───────────────────────────────────────────────
TSharedPtr<FBRQuerySnap, ESPMode::ThreadSafe> FBRQuerySnap::Make(const FDynamicMesh3& M, int32 TreeMinTris)
{
	TSharedPtr<FBRQuerySnap, ESPMode::ThreadSafe> Q = MakeShared<FBRQuerySnap, ESPMode::ThreadSafe>();
	Q->Mesh.Copy(M, false, false, false, false);   // positions + triangles only
	const FAxisAlignedBox3d B = Q->Mesh.GetBounds();
	Q->Bounds = B.IsEmpty() ? FBox(ForceInit) : FBox(FVector(B.Min), FVector(B.Max));
	if (Q->Mesh.TriangleCount() >= TreeMinTris)
	{
		Q->Tree = MakeUnique<FDynamicMeshAABBTree3>(&Q->Mesh, true);
	}
	// winding: the signed volume of a (mostly) closed mesh tells which way (B-A)x(C-A) points; holes barely change it
	double Vol6 = 0.0;
	for (const int32 Tid : Q->Mesh.TriangleIndicesItr())
	{
		FVector3d Va, Vb, Vc;
		Q->Mesh.GetTriVertices(Tid, Va, Vb, Vc);
		Vol6 += Va.Dot(Vb.Cross(Vc));
	}
	const double BoxVol = B.IsEmpty() ? 0.0 : B.Volume();
	if (BoxVol > 1e-6 && FMath::Abs(Vol6 / 6.0) > 0.02 * BoxVol)
	{
		Q->WindingSign = Vol6 > 0.0 ? 1.0 : -1.0;
	}
	return Q;
}

void FBRQuerySnap::RayAll(const FVector3d& O, const FVector3d& U, double SMin, double SMax, TArray<FHit, TInlineAllocator<32>>& Out) const
{
	Out.Reset();
	if (Tree.IsValid())
	{
		TArray<MeshIntersection::FHitIntersectionResult> Hits;
		IMeshSpatial::FQueryOptions Opt;
		Opt.MaxDistance = SMax - SMin;
		Tree->FindAllHitTriangles(FRay3d(O + U * SMin, U), Hits, Opt);
		for (const MeshIntersection::FHitIntersectionResult& H : Hits)
		{
			const double S = SMin + H.Distance;
			if (S <= SMax && Mesh.IsTriangle(H.TriangleId))
			{
				// NOT GetTriNormal(): that is (C-A)x(B-A) (UE reverses it for its left-handed space); everything here
				// (linear scan, WindingSign) uses (B-A)x(C-A)
				FVector3d A, B, C;
				Mesh.GetTriVertices(H.TriangleId, A, B, C);
				Out.Add({S, H.TriangleId, (B - A).Cross(C - A).GetSafeNormal()});
			}
		}
		return;
	}
	for (const int32 Tid : Mesh.TriangleIndicesItr())
	{
		FVector3d A, B, C;
		Mesh.GetTriVertices(Tid, A, B, C);
		const FVector3d E1 = B - A, E2 = C - A;
		const FVector3d P = U.Cross(E2);
		const double Det = E1.Dot(P);
		if (FMath::Abs(Det) < 1e-12)
		{
			continue;
		}
		const double Inv = 1.0 / Det;
		const FVector3d Tv = O - A;
		const double Uu = Tv.Dot(P) * Inv;
		if (Uu < -1e-6 || Uu > 1.0 + 1e-6)
		{
			continue;
		}
		const FVector3d Qv = Tv.Cross(E1);
		const double V = U.Dot(Qv) * Inv;
		if (V < -1e-6 || Uu + V > 1.0 + 1e-6)
		{
			continue;
		}
		const double S = E2.Dot(Qv) * Inv;
		if (S < SMin || S > SMax)
		{
			continue;
		}
		Out.Add({S, Tid, E1.Cross(E2).GetSafeNormal()});
	}
	Out.Sort([](const FHit& L, const FHit& R) { return L.T < R.T; });
}

void BRDestPipe::FindMembers(const FDynamicMesh3& M, double JoinGapCm, int32 MinMembers, int32 MaxMembers, double MinRadiusCm, TArray<TArray<int32>>& Out)
{
	Out.Reset();
	const FAxisAlignedBox3d Whole = M.GetBounds();
	const double WholeR = Whole.Extents().Length();
	if (WholeR < MinRadiusCm)
	{
		return;
	}
	FMeshConnectedComponents Cc(&M);
	Cc.FindConnectedTriangles();
	const int32 NC = Cc.Num();
	if (NC < MinMembers || NC > 4000)
	{
		return;
	}
	TArray<FAxisAlignedBox3d> Boxes;
	Boxes.SetNum(NC);
	for (int32 I = 0; I < NC; ++I)
	{
		FAxisAlignedBox3d Bx = FAxisAlignedBox3d::Empty();
		for (const int32 T : Cc[I].Indices)
		{
			const FIndex3i Tri = M.GetTriangle(T);
			Bx.Contain(M.GetVertex(Tri.A));
			Bx.Contain(M.GetVertex(Tri.B));
			Bx.Contain(M.GetVertex(Tri.C));
		}
		Bx.Expand(JoinGapCm);
		Boxes[I] = Bx;
	}
	// parts mostly inside another part's box (bolts, plates, flags on a pole) join it; members that only touch at a
	// joint (beams of a frame, wires of a power line) stay separate
	TArray<int32> Parent;
	Parent.SetNum(NC);
	for (int32 I = 0; I < NC; ++I)
	{
		Parent[I] = I;
	}
	auto Find = [&Parent](int32 X)
	{
		while (Parent[X] != X)
		{
			Parent[X] = Parent[Parent[X]];
			X = Parent[X];
		}
		return X;
	};
	for (int32 I = 0; I < NC; ++I)
	{
		for (int32 J = I + 1; J < NC; ++J)
		{
			const FAxisAlignedBox3d X = Boxes[I].Intersect(Boxes[J]);
			if (X.IsEmpty())
			{
				continue;
			}
			const double Vi = Boxes[I].Volume(), Vj = Boxes[J].Volume();
			if (X.Volume() >= 0.5 * FMath::Min(Vi, Vj))
			{
				Parent[Find(I)] = Find(J);
			}
		}
	}
	TMap<int32, int32> ClusterOf;
	for (int32 I = 0; I < NC; ++I)
	{
		const int32 R = Find(I);
		int32* K = ClusterOf.Find(R);
		if (!K)
		{
			K = &ClusterOf.Add(R, Out.Num());
			Out.AddDefaulted();
		}
		Out[*K].Append(Cc[I].Indices);
	}
	double MaxR = 0.0;
	for (const TArray<int32>& Tris : Out)
	{
		FAxisAlignedBox3d Bx = FAxisAlignedBox3d::Empty();
		for (const int32 T : Tris)
		{
			const FIndex3i Tri = M.GetTriangle(T);
			Bx.Contain(M.GetVertex(Tri.A));
			Bx.Contain(M.GetVertex(Tri.B));
			Bx.Contain(M.GetVertex(Tri.C));
		}
		MaxR = FMath::Max(MaxR, Bx.Extents().Length());
	}
	if (Out.Num() < MinMembers || Out.Num() > MaxMembers || MaxR > 0.75 * WholeR)
	{
		Out.Reset();   // one object (or a heap of tiny bits): no member split
	}
}

void UBRDestructionSubsystem::FinishSourceBuild(FAsyncBuild& B, int32 TreeMinTris, bool bMembers, double JoinGapCm, int32 MinMembers, int32 MaxMembers, double MinRadiusCm)
{
	BRDEST_SCOPE(WSource);
	if (!B.bOk)
	{
		return;
	}
	B.Query = FBRQuerySnap::Make(B.Mesh, TreeMinTris);
	const FVector2d VA = TMeshQueries<FDynamicMesh3>::GetVolumeArea(B.Mesh);
	B.VolumeCm3 = FMath::Abs(VA.X);
	B.AreaCm2 = VA.Y;
	B.bClosed = B.Mesh.IsClosed();
	if (bMembers)
	{
		BRDestPipe::FindMembers(B.Mesh, JoinGapCm, MinMembers, MaxMembers, MinRadiusCm, B.Members);
	}
}

UBRDestructionSubsystem::FSource* UBRDestructionSubsystem::GetSource(UStaticMesh* Mesh, bool bAllowSync)
{
	if (!Mesh)
	{
		return nullptr;
	}
	TSharedPtr<FSource, ESPMode::ThreadSafe>& Sp = Sources.FindOrAdd(Mesh);
	if (!Sp.IsValid())
	{
		Sp = MakeShared<FSource, ESPMode::ThreadSafe>();
	}
	FSource& S = *Sp;
	S.LastUse = Now;
	if (S.bReady || S.bFailed || S.bBuilding)
	{
		return &S;
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const FStaticMeshRenderData* RD = Mesh->GetRenderData();
	const int32 Tris0 = RD && RD->LODResources.Num() > 0 ? RD->LODResources[0].GetNumTriangles() : 0;
	const double T0 = FPlatformTime::Seconds();
	auto Land = [&S](FAsyncBuild& B)
	{
		S.bBuilding = false;
		S.BuildMs = B.Ms;
		if (B.bOk)
		{
			S.Mesh = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(B.Mesh));
			S.Bounds = FBox(FVector(S.Mesh->GetBounds().Min), FVector(S.Mesh->GetBounds().Max));
			S.Query = B.Query;
			S.NumTris = S.Mesh->TriangleCount();
			S.Origin = B.Origin;
			S.VolumeCm3 = B.VolumeCm3;
			S.AreaCm2 = B.AreaCm2;
			S.bClosed = B.bClosed;
			if (B.Members.Num() > 0)
			{
				for (const TArray<int32>& Tris : B.Members)
				{
					FBox Bx(ForceInit);
					for (const int32 T : Tris)
					{
						FVector3d A, Bv, C;
						S.Mesh->GetTriVertices(T, A, Bv, C);
						Bx += FVector(A);
						Bx += FVector(Bv);
						Bx += FVector(C);
					}
					S.MemberBoxes.Add(Bx);
				}
				S.Members = MakeShared<const TArray<TArray<int32>>, ESPMode::ThreadSafe>(MoveTemp(B.Members));
			}
			S.bReady = true;
		}
		else
		{
			S.bFailed = true;
		}
	};
	// small Nanite meshes: their full-quality source (the fallback mesh can be visibly coarser)
	if (Cfg.bUseMeshDescription)
	{
		FAsyncBuild B;
		if (BuildFromMeshDescription(Mesh, Cfg.MdMaxTris, B.Mesh, B.Origin))
		{
			B.bOk = true;
			FinishSourceBuild(B, Cfg.QueryTreeMinTris, Cfg.bMembers, Cfg.MemberJoinGapCm, Cfg.MemberMin, Cfg.MemberMax, Cfg.MemberMinRadiusCm);
			B.Ms = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
			Land(B);
			UE_LOG(LogBRDestMesh, Log, TEXT("BRDEST source %s: %s, %d tris, %.2f ms (sync)"), *Mesh->GetName(), *S.Origin, S.NumTris, S.BuildMs);
			return &S;
		}
	}
	if (bAllowSync && Tris0 > 0 && Tris0 <= Cfg.SyncTris)
	{
		FAsyncBuild B;
		B.bOk = BuildFromRenderData(Mesh, Cfg.MaxTris, B.Mesh, B.Origin);
		FinishSourceBuild(B, Cfg.QueryTreeMinTris, Cfg.bMembers, Cfg.MemberJoinGapCm, Cfg.MemberMin, Cfg.MemberMax, Cfg.MemberMinRadiusCm);
		B.Ms = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
		Land(B);
		UE_LOG(LogBRDestMesh, Log, TEXT("BRDEST source %s: %s, %d tris, %.2f ms (sync)%s"), *Mesh->GetName(), *S.Origin, S.NumTris, S.BuildMs,
		       S.bFailed ? TEXT(" FAILED (no CPU render data / over budget) -> local damage only") : TEXT(""));
		return &S;
	}
	// worker thread (the render data CPU arrays are immutable while the level is loaded)
	S.bBuilding = true;
	S.Async = MakeShared<FAsyncBuild, ESPMode::ThreadSafe>();
	TSharedPtr<FAsyncBuild, ESPMode::ThreadSafe> Job = S.Async;
	UStaticMesh* RawMesh = Mesh;
	const int32 MaxTris = Cfg.MaxTris, TreeMin = Cfg.QueryTreeMinTris, MinM = Cfg.MemberMin, MaxM = Cfg.MemberMax;
	const bool bMembers = Cfg.bMembers;
	const double Gap = Cfg.MemberJoinGapCm, MinR = Cfg.MemberMinRadiusCm;
	AsyncPool(*BRDestPipe::JobPool(), [Job, RawMesh, MaxTris, TreeMin, bMembers, Gap, MinM, MaxM, MinR]()
	{
		const double J0 = FPlatformTime::Seconds();
		Job->bOk = BuildFromRenderData(RawMesh, MaxTris, Job->Mesh, Job->Origin);
		FinishSourceBuild(*Job, TreeMin, bMembers, Gap, MinM, MaxM, MinR);
		Job->Ms = static_cast<float>((FPlatformTime::Seconds() - J0) * 1000.0);
		Job->bDone = true;
	});
	UE_LOG(LogBRDestMesh, Verbose, TEXT("BRDEST source %s: %d tris at lod0 -> async build"), *Mesh->GetName(), Tris0);
	return &S;
}

void UBRDestructionSubsystem::PollAsyncBuilds()
{
	TArray<UStaticMesh*> Landed;
	for (TPair<TObjectKey<UStaticMesh>, TSharedPtr<FSource, ESPMode::ThreadSafe>>& It : Sources)
	{
		FSource& S = *It.Value;
		if (S.bBuilding && S.Async.IsValid() && S.Async->bDone)
		{
			FAsyncBuild& B = *S.Async;
			S.bBuilding = false;
			S.BuildMs = B.Ms;
			if (B.bOk)
			{
				S.Mesh = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(B.Mesh));
				S.Bounds = FBox(FVector(S.Mesh->GetBounds().Min), FVector(S.Mesh->GetBounds().Max));
			S.Bounds = FBox(FVector(S.Mesh->GetBounds().Min), FVector(S.Mesh->GetBounds().Max));
				S.Query = B.Query;
				S.NumTris = S.Mesh->TriangleCount();
				S.Origin = B.Origin;
				S.VolumeCm3 = B.VolumeCm3;
				S.AreaCm2 = B.AreaCm2;
				S.bClosed = B.bClosed;
				if (B.Members.Num() > 0)
				{
					for (const TArray<int32>& Tris : B.Members)
					{
						FBox Bx(ForceInit);
						for (const int32 T : Tris)
						{
							FVector3d A, Bv, C;
							S.Mesh->GetTriVertices(T, A, Bv, C);
							Bx += FVector(A);
							Bx += FVector(Bv);
							Bx += FVector(C);
						}
						S.MemberBoxes.Add(Bx);
					}
					S.Members = MakeShared<const TArray<TArray<int32>>, ESPMode::ThreadSafe>(MoveTemp(B.Members));
				}
				S.bReady = true;
			}
			else
			{
				S.bFailed = true;
			}
			S.Async.Reset();
			UStaticMesh* M = It.Key.ResolveObjectPtr();
			UE_LOG(LogBRDestMesh, Log, TEXT("BRDEST source %s: %s, %d tris, %.2f ms (worker%s)%s%s"), M ? *M->GetName() : TEXT("?"), *S.Origin, S.NumTris, S.BuildMs,
			       S.bPre ? TEXT(", pre-conversion") : TEXT(""), S.Members.IsValid() ? *FString::Printf(TEXT(", %d members"), S.Members->Num()) : TEXT(""),
			       S.bFailed ? TEXT(" FAILED -> local damage only") : TEXT(""));
			if (M)
			{
				Landed.Add(M);
			}
		}
	}
	if (Landed.Num() == 0 || PendingConv.Num() == 0)
	{
		return;
	}
	// replay the hits that waited for this geometry (damage only: FX and the bullet already happened)
	for (int32 I = PendingConv.Num() - 1; I >= 0; --I)
	{
		if (!Landed.Contains(PendingConv[I].Mesh.Get()))
		{
			continue;
		}
		FPendingConv P = MoveTemp(PendingConv[I]);
		PendingConv.RemoveAt(I);
		UPrimitiveComponent* Src = P.Source.Get();
		const TSharedPtr<FSource, ESPMode::ThreadSafe>* S = Sources.Find(P.Mesh.Get());
		if (!Src || !S || !(*S)->bReady)
		{
			continue;
		}
		for (const FPendingHit& H : P.Hits)
		{
			HandleHit(H.Hit, H.Bullet, H.DistM, true);
		}
	}
}

// ─── thickness ───────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
double CurrentWinding = 0.0;   // game thread: winding of the query snapshot scanned linearly (RayThickness(Q) without a tree)
struct FRayX
{
	double T;
	double Facing;   // sign relative to the ray: entering faces share the sign of the entry nearest t = 0
	FVector3d N;
};

/** Entry nearest t = 0 and the next exit (opposite facing) along a sorted intersection list (world t). Facing < 0 =
 *  against (B-A)x(C-A). WindingSign (query snapshots of closed meshes): which facing sign enters the material. */
bool EvalThickness(TArray<FRayX, TInlineAllocator<32>>& Xs, const FTransform& Xf, const FVector& Dir, float& OutEntry, float& OutExit, FVector& OutExitNormal,
                   bool bOuter, double WindingSign = 0.0)
{
	if (Xs.Num() == 0)
	{
		return false;
	}
	if (WindingSign != 0.0)
	{
		// known winding: a face enters the material when its outward normal opposes the ray. The surface nearest the
		// impact being an EXIT face means the bullet came through a hole and meets a skin from behind (multi-layer
		// boards, crater floors): no material in front of it -> zero span (not the air gap up to the next layer)
		const double EnterSignW = -WindingSign;
		int32 Near = 0;
		double BestAbsW = TNumericLimits<double>::Max();
		for (int32 I = 0; I < Xs.Num(); ++I)
		{
			if (FMath::Abs(Xs[I].T) < BestAbsW)
			{
				BestAbsW = FMath::Abs(Xs[I].T);
				Near = I;
			}
		}
		if (FMath::Sign(Xs[Near].Facing) != EnterSignW)
		{
			OutEntry = static_cast<float>(Xs[Near].T);
			OutExit = OutEntry + 0.01f;
			FVector N = Xf.TransformVectorNoScale(FVector(Xs[Near].N).GetSafeNormal());
			OutExitNormal = FVector::DotProduct(N, Dir) < 0.0 ? -N : N;
			return true;
		}
	}
	// UE static meshes are clockwise-front: rather than trust the winding of every asset, take the entry as the hit
	// closest to the impact (t ~ 0) and its facing sign as "entering"; the exit is the next hit with the opposite sign.
	int32 Entry = 0;
	double BestAbs = TNumericLimits<double>::Max();
	for (int32 I = 0; I < Xs.Num(); ++I)
	{
		if (FMath::Abs(Xs[I].T) < BestAbs)
		{
			BestAbs = FMath::Abs(Xs[I].T);
			Entry = I;
		}
	}
	const double EnterSign = FMath::Sign(Xs[Entry].Facing);
	OutEntry = static_cast<float>(Xs[Entry].T);
	auto ExitN = [&](int32 I)
	{
		FVector N = Xf.TransformVectorNoScale(FVector(Xs[I].N).GetSafeNormal());
		return FVector::DotProduct(N, Dir) < 0.0 ? -N : N;   // outward at the exit (along the flight)
	};
	if (bOuter)
	{
		// filled objects (sand bags, stacks): the whole extent along the ray, wherever their inner surfaces are
		for (int32 I = Xs.Num() - 1; I > Entry; --I)
		{
			if (FMath::Sign(Xs[I].Facing) != EnterSign && Xs[I].T > Xs[Entry].T + 0.005)
			{
				OutExit = static_cast<float>(Xs[I].T);
				OutExitNormal = ExitN(I);
				return true;
			}
		}
	}
	for (int32 I = Entry + 1; I < Xs.Num(); ++I)
	{
		if (FMath::Sign(Xs[I].Facing) != EnterSign && Xs[I].T > Xs[Entry].T + 0.005)
		{
			OutExit = static_cast<float>(Xs[I].T);
			OutExitNormal = ExitN(I);
			return true;
		}
	}
	OutExit = -1.f;   // entered, no exit: open surface
	return true;
}
}

bool UBRDestructionSubsystem::RayThickness(const FDynamicMesh3& Mesh, const FTransform& Xf, const FVector& OriginCm, const FVector& Dir, float MaxCm,
                                           float& OutEntry, float& OutExit, FVector& OutExitNormal, bool bOuter)
{
	// ray into mesh space keeping the WORLD parametrisation (unnormalised direction): t == world cm
	const FVector O = Xf.InverseTransformPosition(OriginCm);
	const FVector D = Xf.InverseTransformVector(Dir);
	const FVector S3 = Xf.GetScale3D();
	const double Flip = (S3.X * S3.Y * S3.Z) < 0.0 ? -1.0 : 1.0;
	TArray<FRayX, TInlineAllocator<32>> Xs;
	const double TMin = -2.0, TMax = MaxCm;
	for (const int32 Tid : Mesh.TriangleIndicesItr())
	{
		FVector3d A, B, C;
		Mesh.GetTriVertices(Tid, A, B, C);
		const FVector3d E1 = B - A, E2 = C - A;
		const FVector3d P = FVector3d::CrossProduct(D, E2);
		const double Det = FVector3d::DotProduct(E1, P);
		if (FMath::Abs(Det) < 1e-12)
		{
			continue;
		}
		const double Inv = 1.0 / Det;
		const FVector3d Tv = O - A;
		const double U = FVector3d::DotProduct(Tv, P) * Inv;
		if (U < -1e-6 || U > 1.0 + 1e-6)
		{
			continue;
		}
		const FVector3d Q = FVector3d::CrossProduct(Tv, E1);
		const double V = FVector3d::DotProduct(D, Q) * Inv;
		if (V < -1e-6 || U + V > 1.0 + 1e-6)
		{
			continue;
		}
		const double T = FVector3d::DotProduct(E2, Q) * Inv;
		if (T < TMin || T > TMax)
		{
			continue;
		}
		const FVector3d N = FVector3d::CrossProduct(E1, E2);
		Xs.Add({T, FVector3d::DotProduct(N, D) * Flip, N});
	}
	Xs.Sort([](const FRayX& L, const FRayX& R) { return L.T < R.T; });
	return EvalThickness(Xs, Xf, Dir, OutEntry, OutExit, OutExitNormal, bOuter, CurrentWinding);
}

bool UBRDestructionSubsystem::RayThickness(const FBRQuerySnap& Q, const FTransform& Xf, const FVector& OriginCm, const FVector& Dir, float MaxCm,
                                           float& OutEntry, float& OutExit, FVector& OutExitNormal, bool bOuter)
{
	if (!Q.Tree.IsValid())
	{
		CurrentWinding = Q.WindingSign;
		const bool bR = RayThickness(Q.Mesh, Xf, OriginCm, Dir, MaxCm, OutEntry, OutExit, OutExitNormal, bOuter);
		CurrentWinding = 0.0;
		return bR;
	}
	// local unit ray: world t = s / L (L = local length of a world cm along the ray)
	const FVector O = Xf.InverseTransformPosition(OriginCm);
	const FVector Dl = Xf.InverseTransformVector(Dir);
	const double L = Dl.Size();
	if (L < 1e-9)
	{
		return false;
	}
	const FVector S3 = Xf.GetScale3D();
	const double Flip = (S3.X * S3.Y * S3.Z) < 0.0 ? -1.0 : 1.0;
	TArray<FBRQuerySnap::FHit, TInlineAllocator<32>> Hits;
	Q.RayAll(FVector3d(O), FVector3d(Dl / L), -2.0 * L, MaxCm * L, Hits);
	TArray<FRayX, TInlineAllocator<32>> Xs;
	for (const FBRQuerySnap::FHit& H : Hits)
	{
		Xs.Add({H.T / L, H.N.Dot(FVector3d(Dl)) * Flip, H.N});
	}
	return EvalThickness(Xs, Xf, Dir, OutEntry, OutExit, OutExitNormal, bOuter, Q.WindingSign);
}

float UBRDestructionSubsystem::TraceThickness(UPrimitiveComponent* C, int32 Instance, const FVector& PointCm, const FVector& Dir, float MaxCm, FVector& OutExitNormal) const
{
	// back-trace from beyond the hit to the entry against this body only (complex): the far face of a solid object
	if (!C)
	{
		return -1.f;
	}
	FBodyInstance* Body = nullptr;
	if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C))
	{
		const TArray<FBodyInstance*>& Bodies = Ism->GetInstanceBodies();
		Body = Bodies.IsValidIndex(Instance) ? Bodies[Instance] : nullptr;
	}
	else
	{
		Body = C->GetBodyInstance();
	}
	// growing back-traces: the first L whose back-trace finds a face clearly past the entry is the first exit (a shorter L
	// starts inside the material and finds nothing / the entry face); avoids the far branches of a tree crown
	for (float L = 4.f; ; L = FMath::Min(L * 2.f, MaxCm))
	{
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRDestThick), true);
		const bool bHit = Body ? Body->LineTrace(H, PointCm + Dir * L, PointCm + Dir * 0.05f, true, false)
		                       : C->LineTraceComponent(H, PointCm + Dir * L, PointCm + Dir * 0.05f, Q);
		if (bHit)
		{
			const float T = static_cast<float>(FVector::Dist(PointCm, FVector(H.ImpactPoint)));
			if (T > 0.3f)
			{
				OutExitNormal = -FVector(H.ImpactNormal);
				if (FVector::DotProduct(OutExitNormal, Dir) < 0.0)
				{
					OutExitNormal = Dir;
				}
				return T;
			}
		}
		if (L >= MaxCm)
		{
			break;
		}
	}
	return -1.f;
}

float UBRDestructionSubsystem::OpenSurfaceThickness(EBRDestMat M)
{
	switch (M)
	{
	case EBRDestMat::SteelPlate: return 0.95f;
	case EBRDestMat::SheetMetal: return 0.12f;
	case EBRDestMat::Wood: return 2.0f;
	case EBRDestMat::Concrete: return 15.0f;
	case EBRDestMat::Stone: return 30.0f;
	case EBRDestMat::Glass: return 0.4f;
	case EBRDestMat::Ceramic: return 0.8f;
	case EBRDestMat::Plastic: return 0.25f;
	case EBRDestMat::Rubber: return 1.2f;
	case EBRDestMat::Soft: return 0.2f;
	case EBRDestMat::Foliage: return 4.0f;
	case EBRDestMat::Soil: return 1000.0f;
	}
	return 1.0f;
}

float UBRDestructionSubsystem::GaugeCm(const FBRMaterialDef& Def)
{
	return Def.ThicknessCm > 0.f ? Def.ThicknessCm : OpenSurfaceThickness(Def.Archetype);
}

bool UBRDestructionSubsystem::IsShellObject(const FBRMaterialDef& Def, const FString& LowerName, const AActor* Actor, float* OutWallCm)
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	float Wall = GaugeCm(Def);
	bool bShell = false;
	// spawned object: its spec says ("hollow": {"wallCm": ...})
	if (Actor)
	{
		for (const FName& Tag : Actor->Tags)
		{
			FString T = Tag.ToString();
			if (T.RemoveFromStart(TEXT("BRSpawn=")))
			{
				if (const FBRSpawnDef* Sd = BRData::FindSpawnable(FName(*T)))
				{
					if (Sd->Json.IsValid() && BRData::Obj(Sd->Json, TEXT("hollow")).IsValid())
					{
						if (OutWallCm)
						{
							*OutWallCm = static_cast<float>(BRData::Num(Sd->Json, TEXT("hollow.wallCm"), Wall));
						}
						return true;
					}
					if (OutWallCm)
					{
						*OutWallCm = Wall;
					}
					return false;   // spawned without "hollow": solid
				}
			}
		}
	}
	if (BRDestCfg::AnyOf(LowerName, Cfg.SolidKw))
	{
		bShell = false;
	}
	else if (Cfg.ShellArch[static_cast<int32>(Def.Archetype)])
	{
		bShell = true;
	}
	else if (BRDestCfg::AnyOf(LowerName, Cfg.HollowKw) && (Def.Archetype == EBRDestMat::Wood || Def.Archetype == EBRDestMat::SteelPlate))
	{
		bShell = true;
		Wall = Def.Archetype == EBRDestMat::Wood ? (Def.ThicknessCm > 0.f ? Def.ThicknessCm : Cfg.WoodWallCm) : Wall;
	}
	if (OutWallCm)
	{
		*OutWallCm = Wall;
	}
	return bShell;
}

float UBRDestructionSubsystem::ObjectMassKg(const FDynamicMesh3& M, const FBRMaterialDef& Def, bool bShell, float WallCm)
{
	const FAxisAlignedBox3d Bb = M.GetBounds();
	const FVector2d VA = TMeshQueries<FDynamicMesh3>::GetVolumeArea(M);
	double Cm3;
	if (bShell)
	{
		Cm3 = VA.Y * WallCm;   // area x wall
		Cm3 = FMath::Min(Cm3, Bb.Volume());
	}
	else
	{
		Cm3 = FMath::Abs(VA.X);
		const double BoxCm3 = Bb.Volume();
		if (!M.IsClosed() || Cm3 < BoxCm3 * 0.02 || Cm3 > BoxCm3 * 1.05)
		{
			Cm3 = BoxCm3 * 0.45;   // open shells: what they enclose ~ half their box
		}
	}
	return FMath::Max(0.01f, static_cast<float>(Cm3 * 1e-6) * Def.DensityKgM3);
}

float UBRDestructionSubsystem::MassFromVolume(double VolumeCm3, double AreaCm2, const FBox& Box, bool bClosed, const FBRMaterialDef& Def, bool bShell, float WallCm)
{
	const double BoxCm3 = Box.IsValid ? Box.GetVolume() : 0.0;
	double Cm3;
	if (bShell)
	{
		Cm3 = FMath::Min(AreaCm2 * WallCm, BoxCm3);   // area x wall
	}
	else
	{
		Cm3 = VolumeCm3;
		if (!bClosed || Cm3 < BoxCm3 * 0.02 || Cm3 > BoxCm3 * 1.05)
		{
			Cm3 = BoxCm3 * 0.45;   // open shells: what they enclose ~ half their box
		}
	}
	return FMath::Max(0.01f, static_cast<float>(Cm3 * 1e-6) * Def.DensityKgM3);
}

// ─── replacement ─────────────────────────────────────────────────────────────────────────────────────────────────────
UMaterialInterface* UBRDestructionSubsystem::InteriorMaterial(const FBRMaterialDef& Def, UObject* Outer)
{
	// SURFACE's cut-face material (triplanar fresh material + damage bands); the LEAD stub returns the engine default
	// material, then the flat-colour MID below stands in
	{
		BRDEST_SCOPE(Surface);
		UMaterialInterface* S = BRDamageSurface::InteriorMaterial(Def, Outer ? Outer : static_cast<UObject*>(this));
		if (S && S != UMaterial::GetDefaultMaterial(MD_Surface))
		{
			return S;
		}
	}
	if (const int32* I = InteriorMidIndex.Find(Def.Id))
	{
		if (InteriorMids.IsValidIndex(*I) && InteriorMids[*I])
		{
			return InteriorMids[*I];
		}
	}
	UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Range/Materials/M_BR_PBR.M_BR_PBR"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Base)
	{
		return nullptr;
	}
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, this);
	const bool bMetal = Def.Archetype == EBRDestMat::SteelPlate || Def.Archetype == EBRDestMat::SheetMetal;
	const float DefRough = bMetal ? 0.35f : (Def.Archetype == EBRDestMat::Glass ? 0.08f : 0.85f);
	// flat fresh-material colour: no texture / ARM / normal map (the M_BR_PBR defaults would show a grid pattern)
	Mid->SetScalarParameterValue(TEXT("UseBaseTex"), 0.f);
	Mid->SetScalarParameterValue(TEXT("UseARM"), 0.f);
	Mid->SetScalarParameterValue(TEXT("NormalStrength"), 0.f);
	Mid->SetScalarParameterValue(TEXT("AOStrength"), 0.f);
	Mid->SetScalarParameterValue(TEXT("UseAlpha"), 0.f);
	Mid->SetScalarParameterValue(TEXT("Opacity"), 1.f);
	Mid->SetVectorParameterValue(TEXT("BaseTint"), Def.InteriorColor * static_cast<float>(BRDestCfg::Get().InteriorAlbedoScale));
	Mid->SetScalarParameterValue(TEXT("Roughness"), static_cast<float>(Def.Num(TEXT("interiorRoughness"), DefRough)));
	Mid->SetScalarParameterValue(TEXT("Metallic"), static_cast<float>(Def.Num(TEXT("interiorMetallic"), bMetal ? 1.0 : 0.0)));
	InteriorMidIndex.Add(Def.Id, InteriorMids.Add(Mid));
	return Mid;
}

void UBRDestructionSubsystem::MakeSimulating(FDamaged& D)
{
	UDynamicMeshComponent* C = D.Comp.Get();
	if (!C || D.bSimulating)
	{
		return;
	}
	// convex hull of the whole (damaged) object as its simple collision (worker hull; reduced: cheap cooking)
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	FKAggregateGeom Agg;
	double HullCm3 = D.HullCm3;
	if (D.Hull.IsValid())
	{
		Agg = *D.Hull;
	}
	else
	{
		const FDynamicMesh3* M = D.Master.IsValid() ? D.Master.Get() : C->GetMesh();
		TArray<FVector3d> Pts;
		for (const int32 V : M->VertexIndicesItr())
		{
			Pts.Add(M->GetVertex(V));
		}
		HullCm3 = BRDestPipe::MakeHull(Pts, Cfg.HullMaxPoints, Agg, M->GetBounds());
	}
	C->bUseAsyncCooking = false;
	C->bEnableComplexCollision = false;      // no trimesh cooking (10+ ms): the hull is the collision of a loose prop
	C->CollisionType = CTF_UseSimpleAsComplex;
	C->SetSimpleCollisionShapes(Agg, false);
	D.bSimplePhysics = false;
	C->SetCollisionProfileName(TEXT("PhysicsActor"));
	C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	C->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	C->UpdateCollision(false);
	C->BodyInstance.SetMaxDepenetrationVelocity(Cfg.LooseMaxDepenetrationCmS);   // 0: a prop in a stack / half buried does not pop out
	C->SetSimulatePhysics(true);
	C->SetMassOverrideInKg(NAME_None, D.MassKg, true);
	C->SetLinearDamping(Cfg.LooseLinDamp);
	C->SetAngularDamping(Cfg.LooseAngDamp);
	C->SetNotifyRigidBodyCollision(true);
	C->OnComponentHit.AddUniqueDynamic(this, &UBRDestructionSubsystem::OnDebrisHit);
	D.bSimulating = true;
	D.CollVersion = D.Version;   // the hull is live now (sync cook of a few points)
	D.CookVersion = -1;
	D.bCollDirty = false;
	if (UBRWaterSubsystem* W = GetWorld()->GetSubsystem<UBRWaterSubsystem>())
	{
		// whole object: its mass over the volume it displaces (a closed empty drum floats, a sandbag sinks)
		W->RegisterFloater(C, static_cast<float>(D.MassKg / FMath::Max(1e-6, HullCm3 * 1e-6) / 1000.0));
	}
	++ThrownCount;
	UE_LOG(LogBRDestMesh, Log, TEXT("BRDEST %s now a rigid body (%.2f kg, %d hull verts, rel. density %.2f)"), *D.Name, D.MassKg,
	       Agg.ConvexElems.Num() ? Agg.ConvexElems[0].VertexData.Num() : 8, D.MassKg / FMath::Max(1e-6, HullCm3 * 1e-6) / 1000.0);
}

void UBRDestructionSubsystem::RestoreDamaged(FDamaged& D)
{
	if (UDynamicMeshComponent* C = D.Comp.Get())
	{
		CompIndex.Remove(FObjectKey(C));
		C->DestroyComponent();
	}
	D.Comp.Reset();
	UPrimitiveComponent* S = D.Source.Get();
	if (!S || (D.MemberOf != INDEX_NONE && D.MemberOf != D.Self))
	{
		return;   // members of a merged mesh: the head restores the original
	}
	if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(S))
	{
		RestoreIsmInstance(Ism, D.Instance, D.InstanceRel);
	}
	else
	{
		S->SetVisibility(D.bSourceVisible);
		S->SetCollisionEnabled(static_cast<ECollisionEnabled::Type>(D.SourceCollision));
		if (D.bWasSimulating && D.bConverted)
		{
			// a spawned physics prop: the spawner (ResetAll) puts it back; at least do not leave it frozen in the air
			S->SetSimulatePhysics(true);
		}
	}
}

// ─── spawned dynamic-mesh objects (generators) ─────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::AdoptExternal(UDynamicMeshComponent* C, const FBRMaterialDef& Def)
{
	if (!C || !C->GetMesh())
	{
		return INDEX_NONE;
	}
	AActor* Owner = C->GetOwner();
	FDamaged D;
	D.Comp = C;
	D.bExternal = true;
	D.bConverted = true;
	D.Mat = Def.Archetype;
	D.MatId = Def.Id;
	D.Name = Owner ? Owner->GetName() : C->GetName();
	D.SizeCm = static_cast<float>(C->GetMesh()->GetBounds().Extents().Length());
	D.bShell = IsShellObject(Def, D.Name.ToLower(), Owner, &D.WallCm);
	D.bSimulating = C->IsSimulatingPhysics();
	D.bLoose = D.bSimulating;
	D.MassKg = D.bSimulating ? FMath::Max(0.01f, C->GetMass()) : ObjectMassKg(*C->GetMesh(), Def, D.bShell, D.WallCm);
	// generator meshes are small: the master / query copies are made here
	D.Master = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(*C->GetMesh());
	D.Query = FBRQuerySnap::Make(*D.Master, BRDestCfg::Get().QueryTreeMinTris);
	D.BaseTris = D.Master->TriangleCount();
	D.LocalBox = D.Query->Bounds;
	{
		// spawned structures (melon table, stands, posts) get a stress graph like level objects
		const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
		D.bStressWanted = Cfg.bStress && Cfg.StressArch[static_cast<int32>(Def.Archetype)] && !D.bSimulating && !D.bShell && D.SizeCm >= Cfg.StressMinSizeCm;
	}
	D.CollVersion = 0;   // its own collision is live
	TArray<UMaterialInterface*> Mats;
	for (int32 I = 0; I < C->GetNumMaterials(); ++I)
	{
		Mats.Add(C->GetMaterial(I));
	}
	// CORE (wave 3): adopted again after a reset (the spawner keeps its component): reuse its interior slot, do not append
	const int32* Known = ExtInteriorSlot.Find(FObjectKey(C));
	if (Known && Mats.IsValidIndex(*Known))
	{
		D.InteriorId = *Known;
	}
	else
	{
		D.InteriorId = Mats.Num();
		Mats.Add(InteriorMaterial(Def, C));
		C->ConfigureMaterialSet(Mats, false);
		ExtInteriorSlot.Add(FObjectKey(C), D.InteriorId);
	}
	for (UMaterialInterface* Mi : Mats)
	{
		D.Materials.Add(Mi);
	}
	if (D.bSimulating)
	{
		C->SetNotifyRigidBodyCollision(true);
		C->OnComponentHit.AddUniqueDynamic(this, &UBRDestructionSubsystem::OnDebrisHit);
	}
	else if (C->bEnableComplexCollision)
	{
		C->bDeferCollisionUpdates = true;    // our scheduler cooks (async, throttled) after edits
		C->bUseAsyncCooking = true;
	}
	const int32 Idx = Damaged.Add(MoveTemp(D));
	CompIndex.Add(FObjectKey(C), Idx);
	UE_LOG(LogBRDestMesh, Log, TEXT("BRDEST adopt spawned %s (%s / %s%s): %d tris, %.2f kg, %s"), *Damaged[Idx].Name, MatName(Def.Archetype), *Def.Id.ToString(),
	       Damaged[Idx].bShell ? TEXT(", shell") : TEXT(""), C->GetMesh()->TriangleCount(), Damaged[Idx].MassKg, Damaged[Idx].bSimulating ? TEXT("simulating") : TEXT("static"));
	return Idx;
}

// ─── debris ──────────────────────────────────────────────────────────────────────────────────────────────────────────
UDynamicMeshComponent* UBRDestructionSubsystem::SpawnDebris(FDynamicMesh3&& Piece, const FTransform& Xf, const FVector& VelWorldCmS, const FBRMaterialDef& Def,
                                                           const TArray<UMaterialInterface*>& Materials, bool bFx)
{
	// public synchronous variant (BOOM fragments): prepare the piece here, then the same body creation as the pipeline
	if (Piece.TriangleCount() == 0)
	{
		return nullptr;
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	FBRPieceOut P;
	P.Mesh = MoveTemp(Piece);
	FVector3d Ctr = FVector3d::Zero();
	int32 N = 0;
	for (const int32 V : P.Mesh.VertexIndicesItr())
	{
		Ctr += P.Mesh.GetVertex(V);
		++N;
	}
	if (N == 0)
	{
		return nullptr;
	}
	Ctr /= N;
	MeshTransforms::Translate(P.Mesh, -Ctr);
	P.CentreLocal = Ctr;
	const FAxisAlignedBox3d Bb = P.Mesh.GetBounds();
	P.Radius = static_cast<float>(Bb.Extents().Length());
	P.BoundRadius = P.Radius;
	if (P.Radius < Cfg.DebrisMinRadiusCm)
	{
		return nullptr;   // a chip: FX particle, not a rigid body
	}
	const FVector2d VA = TMeshQueries<FDynamicMesh3>::GetVolumeArea(P.Mesh);
	TArray<FVector3d> Pts;
	Pts.Reserve(P.Mesh.VertexCount());
	for (const int32 V : P.Mesh.VertexIndicesItr())
	{
		Pts.Add(P.Mesh.GetVertex(V));
	}
	const double HullVol = BRDestPipe::MakeHull(Pts, Cfg.HullMaxPoints, P.Agg, Bb);
	P.VolCm3 = FMath::Abs(VA.X);
	if (!P.Mesh.IsClosed() || P.VolCm3 <= 0.0)
	{
		P.VolCm3 = FMath::Min(HullVol, VA.Y * 0.5 * GaugeCm(Def));
	}
	P.MassKg = FMath::Max(0.002, P.VolCm3 * 1e-6 * Def.DensityKgM3);
	return SpawnPiece(P, Xf, VelWorldCmS, Def, Materials, bFx);
}

UDynamicMeshComponent* UBRDestructionSubsystem::SpawnPiece(FBRPieceOut& P, const FTransform& Xf, const FVector& VelWorldCmS, const FBRMaterialDef& Def,
                                                          const TArray<UMaterialInterface*>& Materials, bool bFx)
{
	BRDEST_SCOPE(Debris);
	UWorld* World = GetWorld();
	if (!World || P.Mesh.TriangleCount() == 0)
	{
		return nullptr;
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const EBRDestMat Mat = Def.Archetype;
	const float Radius = P.Radius;
	const float Mass = static_cast<float>(FMath::Max(0.002, P.MassKg));
	const FVector WorldPos = Xf.TransformPosition(FVector(P.CentreLocal));
	if (!FMath::IsFinite(Radius) || !FMath::IsFinite(Mass) || WorldPos.ContainsNaN() || Xf.ContainsNaN() || P.Agg.GetElementCount() == 0)
	{
		UE_LOG(LogBRDestMesh, Warning, TEXT("BRDEST debris piece rejected (non-finite mass / transform / hull)"));
		return nullptr;   // never hand NaN to Chaos
	}
	FVector SafeVel = VelWorldCmS.ContainsNaN() ? FVector::ZeroVector : VelWorldCmS.GetClampedToMaxSize(6000.0);
	// CORE follow-up (physics cost + tunnelling): a small piece collides as its (inflated) box -- cheap against the
	// landscape heightfield / other pieces and no sliver for the solver to tunnel with; bigger pieces keep their hull
	const int32 OriginTris = P.Mesh.TriangleCount();
	if (BRDestPipe::PiecePhysBit(512) && Radius < Cfg.PieceBoxBelowCm)
	{
		const FAxisAlignedBox3d Bb = P.Mesh.GetBounds();
		const double Mh = Cfg.PieceBoxMinHalfCm;
		FKBoxElem Box(static_cast<float>(FMath::Max(Bb.Width(), 2.0 * Mh)), static_cast<float>(FMath::Max(Bb.Height(), 2.0 * Mh)),
		              static_cast<float>(FMath::Max(Bb.Depth(), 2.0 * Mh)));
		Box.Center = FVector(Bb.Center());
		P.Agg.EmptyElements();
		P.Agg.BoxElems.Add(Box);
	}
	UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(GetHost(), NAME_None, RF_Transient);
	C->SetMobility(EComponentMobility::Movable);
	C->bUseAsyncCooking = false;
	C->bDeferCollisionUpdates = true;          // no cook from SetMesh: the hull below is the collision
	C->bEnableComplexCollision = false;
	C->CollisionType = CTF_UseSimpleAsComplex;
	const bool bHasTangents = P.Mesh.HasAttributes() && P.Mesh.Attributes()->HasTangentSpace();
	C->SetMesh(MoveTemp(P.Mesh));
	C->SetTangentsType(bHasTangents ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
	C->ConfigureMaterialSet(Materials);
	C->SetSimpleCollisionShapes(P.Agg, false);
	C->SetCollisionProfileName(TEXT("PhysicsActor"));
	C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	// CORE (wave 3): every piece that may be hit again blocks bullets (frag: min(visibilityBlockRadiusCm, 0.5 x promoteCm))
	// round 3 (QA: 8 cm pine splinters / 2 cm glass shards ignored the trace): the BOUNDING radius decides, not the
	// effective (volume) radius a splinter gets for its physics -- a piece that looks >= promoteCm stops bullets
	// round 4 (QA F1: 2.5-3.3 cm drum / pine pieces ignored the trace -- they came through MakeFragment, which did not
	// fill BoundRadius, so the effective radius of a thin piece decided): bounding radius always known here, threshold
	// never above promoteCm
	const float BoundR = FMath::Max3(Radius, P.BoundRadius, C->GetMesh() ? static_cast<float>(C->GetMesh()->GetBounds().Extents().Length()) : 0.f);
	const float VisBlock = Cfg.bFragments ? FMath::Min(FragParams(Def).VisBlockCm, FragParams(Def).PromoteCm) : Cfg.VisBlockRadiusCm;
	C->SetCollisionResponseToChannel(ECC_Visibility, BoundR >= VisBlock ? ECR_Block : ECR_Ignore);
	C->SetWorldTransform(FTransform(Xf.GetRotation(), WorldPos));
	if (UPhysicalMaterial* Pm = DebrisPhysMaterial(Def))
	{
		C->SetPhysMaterialOverride(Pm);   // debris bounces deliberately less than real (Control)
	}
	C->bDeferCollisionUpdates = false;
	// round 3: the hull is cooked on a worker (UBodySetup::CreatePhysicsMeshesAsync); the piece registers without
	// collision and gets its body + velocity when the cook lands (TickPendingBodies, 1-3 frames)
	const bool bAsyncCook = Cfg.bFragments && Cfg.bAsyncPieceCook;
	C->bUseAsyncCooking = bAsyncCook;
	if (!bAsyncCook)
	{
		C->UpdateCollision(false);      // cook the few hull points before the body exists: one physics-state creation
	}
	C->BodyInstance.SetMaxDepenetrationVelocity(Cfg.DebrisMaxDepenetrationCmS);
	// CORE (wave 3): a fast piece (more than ccdTravelFrac x its size per 1/60 s) would tunnel through the landscape
	// heightfield (m82 spall flies at tens of m/s). Follow-up: CCD sweeps every step for every flagged body, so only
	// for small AND fast pieces (mode 2). FOLLOW-UP FIX: the flag has to be on the BodyInstance BEFORE the body is created
	// -- assigning bUseCCD on a live body never reached the physics particle (BOOM found the same in its debris), so CCD
	// was off for every piece and small children tunnelled the near landscape (QA i2 / i3)
	const bool bCcdSmall = Radius < Cfg.CcdRadiusCm;
	const bool bCcdFast = Cfg.bFragments && SafeVel.Size() / 60.0 > Cfg.CcdTravelFrac * Radius;
	const int32 CcdMode = BRDestPipe::PiecePhysBit(128) ? Cfg.PieceCcdMode : 1;
	const bool bCcd = CcdMode == 0 ? false : (CcdMode == 1 ? (bCcdSmall || bCcdFast) : (bCcdSmall && bCcdFast));
	C->BodyInstance.bUseCCD = bCcd;
	// round 3 (QA t_sus_med: Chaos narrow phase between ~600 piled pieces after a blast): small debris is its own object
	// channel (Destructible) that ignores itself -- small pieces rest on the world and on big pieces, big pieces still
	// stack on each other, but gravel never builds contact graphs (or islands) with gravel
	if (BRDestPipe::PiecePhysBit(32) && Radius < Cfg.SmallDebrisCm)
	{
		C->SetCollisionObjectType(ECC_Destructible);
		C->SetCollisionResponseToChannel(ECC_Destructible, ECR_Ignore);
	}
	else
	{
		C->SetCollisionResponseToChannel(ECC_Destructible, ECR_Block);
	}
	if (bAsyncCook)
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);   // no body until the cooked hull lands
	}
	C->bAffectDistanceFieldLighting = false;   // round 3 (QA memreport): ~500 pieces grew the DF object upload buffers
	// round 4 (QA F1: Medium 1 % low render-thread bound at ~1,600 pieces): small pieces cast no dynamic shadow, and every
	// piece is drawn only out to a distance that scales with its size (a 2 cm chip is ~3 px at 8 m)
	if (Cfg.bFragments)
	{
		C->SetCastShadow(BoundR >= Cfg.PieceShadowMinCm);
		const float Cull = FMath::Max(Cfg.PieceCullMinCm, Cfg.PieceCullPerCm * BoundR);
		C->LDMaxDrawDistance = Cull;
		C->CachedMaxDrawDistance = Cull;
	}
	BRDestPipe::SetupDrawPath(C, false);   // LEAD wave 3: before registration
	C->RegisterComponent();
	if (AActor* H = GetHost())
	{
		H->AddInstanceComponent(C);
	}
	if (bAsyncCook)
	{
		C->UpdateCollision(false);      // registered (game world): async cook request; simulation starts with the body
	}
	else
	{
		C->SetSimulatePhysics(true);
	}
	// physics mass floor: a 2 g chip against a 300 kg block is a 1:150000 mass ratio the solver iterates on forever
	C->SetMassOverrideInKg(NAME_None, BRDestPipe::PiecePhysBit(64) ? FMath::Max(Mass, Cfg.MinBodyMassKg) : Mass, true);
	C->SetLinearDamping(Cfg.DebLinDamp);
	C->SetAngularDamping(Cfg.DebAngDamp);
	if (FBodyInstance* Bi = C->GetBodyInstance())
	{
		if (Bi->bUseCCD != bCcd)
		{
			Bi->SetUseCCD(bCcd);
		}
		if (BRDestPipe::PiecePhysBit(8) && Cfg.PieceSolverIterations > 0)
		{
			Bi->SetPositionSolverIterationCount(static_cast<uint8>(FMath::Clamp(Cfg.PieceSolverIterations, 1, 32)));
		}
	}
	const float Spin = FMath::Clamp(static_cast<float>(SafeVel.Size()) / FMath::Max(Radius, 1.f), 0.f, Cfg.MaxSpinRadS);
	const FVector AngVel = FVector(FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f)).GetSafeNormal() * Spin;
	if (bAsyncCook)
	{
		FPendingBody Pb;
		Pb.Comp = C;
		Pb.Vel = SafeVel;
		Pb.AngVel = AngVel;
		Pb.T = Now;
		PendingBodies.Add(Pb);
	}
	else
	{
		C->SetPhysicsLinearVelocity(SafeVel);
		C->SetPhysicsAngularVelocityInRadians(AngVel);
	}
	C->SetNotifyRigidBodyCollision(true);
	C->OnComponentHit.AddUniqueDynamic(this, &UBRDestructionSubsystem::OnDebrisHit);
	Spawned.Add(C);
	FDebris Db;
	Db.Comp = C;
	Db.Born = Now;
	Db.Mat = Mat;
	Db.MatId = Def.Id;
	Db.SizeCm = Radius;
	Db.BoundCm = BoundR;
	Db.MassKg = Mass;
	Db.VolCm3 = P.VolCm3;
	Db.OriginTris = OriginTris;
	AddDebris(MoveTemp(Db));
	if (UBRWaterSubsystem* W = World->GetSubsystem<UBRWaterSubsystem>())
	{
		W->RegisterFloater(C, Def.DensityKgM3 / 1000.f);
	}
	if (bFx)
	{
		BRDestFx::Break(World, Mat, C->GetComponentLocation(), Radius, Def.Id);
	}
	++AcctBodies;
	++BodiesThisFrame;
	return C;
}
