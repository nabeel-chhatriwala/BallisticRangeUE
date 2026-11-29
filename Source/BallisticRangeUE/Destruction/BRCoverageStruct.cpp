// COVERAGE: multi-part structures (coverage.json "assemblies": shed posts / rafters / purlins / roof, gun table frame + top,
// marker post + board). One BRStress graph spans every member of an assembly instance (FBuildInput::Parts; joints between
// members are contact bonds with fastener capacity), so damage anywhere loads the whole structure: cut posts let the roof
// sag (plastic hinges -> BRStress::DeformMesh, visible droop) and then come down (release / falling islands). Coverage owns
// these members end to end (hook H1 routes their hits here; CORE never converts them): hollow steel sections are two walls
// for the ballistics (Penetrate per wall), every hit cuts the member's own dynamic-mesh copy (BRMeshOps::ApplyDamage), the
// graph steps on a worker while it has overstress left, failures become geometry (BRStress::ApplyFailure: member-local cut,
// falling islands, sag), released members and fallen parts are handed to CORE as fragments (breakable again).
#include "Destruction/BRCoverageImpl.h"
#if BRCOV_WIP

#include "Async/Async.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDamageSurface.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRStress.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/MeshTransforms.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRFxSubsystem.h"
#include "DynamicMeshEditor.h"
#include "DynamicSubmesh3.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCovStruct, Log, All);

using namespace UE::Geometry;

namespace BRCoverage
{
struct FMemberSnap
{
	FDynamicMesh3 Mesh;
	TUniquePtr<FDynamicMeshAABBTree3> Tree;
	FBox Bounds = FBox(ForceInit);
	double Sign = 1.0;            // -1: the mesh is wound inside-out (TriNormalOut points inward)
	double AreaCm2 = 0.0, VolCm3 = 0.0;
	bool bClosed = false;
	FVector3d N(int32 Tid) const { return BRCoverage::TriNormalOut(Mesh, Tid) * Sign; }
};
/** A ground-standing column of an anchored member (a shed post, a table leg, a marker post): its own section stations. */
struct FLeg
{
	FBox Box = FBox(ForceInit);   // member frame
	int32 Axis = 2;               // member-frame axis closest to world up
	double Sg = 1.0;              // +1: up is +Axis
	double Lo = 0.0;              // foot coordinate along up (Sg * P[Axis])
	double Height = 0.0, A0 = 0.0, St = 5.0;
	TArray<float> Removed;
	TArray<uint8> Cut;
	int32 CutK = INDEX_NONE;
	bool bSplit = false;
};
struct FMember
{
	TWeakObjectPtr<UStaticMeshComponent> Source;
	FString Name;
	FName MatId;
	EBRDestMat Arch = EBRDestMat::Wood;
	double WallCm = 0.0;        // hollow section wall (0 = solid)
	uint8 Anchor = 0;           // BRStress::EAnchor of its bottom (0 none: it rests on other members)
	FTransform Frame;           // rotation + location at load; scale baked into Mesh
	TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
	TSharedPtr<const FMemberSnap, ESPMode::ThreadSafe> Snap;
	TWeakObjectPtr<UDynamicMeshComponent> Comp;
	TArray<TWeakObjectPtr<UMaterialInterface>> Materials;
	int32 InteriorId = 0;
	bool bGone = false;
	bool bSourceVisible = true;
	uint8 SourceCollision = 0;
	FKAggregateGeom Hull;
	double MassKg = 0.0;
	double LastRenderT = -1e9;
	bool bRenderDirty = false;      // geometry changed but the (big) component was not refreshed yet (sag throttling)
	// member section model (local frame): long axis, extent along it, gross section area, material removed per station
	int32 Axis = 2;
	double S0 = 0.0, S1 = 0.0, SecW = 10.0, SecD = 10.0, SecA0 = 0.0;
	FVector3d SecCenter = FVector3d::Zero();
	TArray<float> SecRemoved;
	TArray<uint8> SecCut;
	TArray<FLeg> Legs;              // anchored members: the columns standing on the ground
};
struct FStructWork
{
	int32 Member = INDEX_NONE;
	BRMeshOps::FLocalHit LH;    // member frame
	bool bGeom = true;
	FVector PosMain = FVector::ZeroVector, DirMain = FVector::ForwardVector, ImpulseMain = FVector::ZeroVector;
	double Radius = 0.0, Depth = 0.0;
};
struct FStructPiece
{
	int32 Member = INDEX_NONE;
	FDynamicMesh3 Mesh;
	double MassKg = 0.0;
	bool bWhole = false;
};
struct FStructJob
{
	uint32 Gen = 0;
	TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe> G;
	bool bBuild = false;
	BRStress::FBuildInput In;                      // bBuild (meshes point into Meshes)
	TArray<TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe>> Meshes;
	TArray<BRMeshOps::FMaterialParams> Params;
	TArray<int32> InteriorIds;
	TArray<FStructWork> Items;
	TArray<uint8> ForceRender;
	bool bStep = false;
	double Dt = 1.0 / 30.0;
	int32 Iterations = 12;
	double RebuildPieceCm = 15.0;
	// out
	TArray<uint8> Changed;
	TArray<FDynamicMesh3> Render;
	TArray<TSharedPtr<const FMemberSnap, ESPMode::ThreadSafe>> Snaps;
	TArray<FKAggregateGeom> Hulls;
	TArray<FStructPiece> Pieces;
	TArray<FString> Log;
	bool bNeedsStep = false;
	std::atomic<bool> bDone{false};
	double Ms = 0.0;
};
struct FStructMeshBuild
{
	int32 Si = INDEX_NONE;
	TArray<TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe>> Meshes;
	std::atomic<bool> bDone{false};
};
struct FStructure
{
	FString Id, Group;
	TArray<FMember> Members;
	TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe> G;
	TSharedPtr<FStructJob, ESPMode::ThreadSafe> Job;
	TArray<FStructWork> Queue;
	bool bMeshesReady = false, bBuilt = false, bNeedsStep = false;
	double StepT = 0.0;
	int32 Hits = 0;
	// member-level collapse (CheckStructCollapse): the roof assembly hinges down over the intact support line
	bool bCheckCollapse = false;
	uint8 Collapse = 0;                 // 0 standing, 1 sagging, 2 falling, 3 down
	double CollT = 0.0, Theta = 0.0, Omega = 0.0, ThetaStop = 1.0, IslandI = 1.0, IslandM = 0.0, SagRad = 0.07, SagS = 1.5;
	FVector HingeP = FVector::ZeroVector, HingeAx = FVector::ForwardVector, IslandCoM0 = FVector::ZeroVector, Edge0 = FVector::ZeroVector;
	double GroundZ = 0.0;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> IslandComps;
	TArray<FTransform> IslandT0;
	TArray<int32> IslandMembers;        // member per IslandComps entry (INDEX_NONE: an upper post piece)
};
}

namespace
{
using FCovStruct = BRCoverage::FStructure;
using FCovMember = BRCoverage::FMember;
using FCovStructJob = BRCoverage::FStructJob;
using FCovStructWork = BRCoverage::FStructWork;
using FCovMemberSnap = BRCoverage::FMemberSnap;

TSharedPtr<const FCovMemberSnap, ESPMode::ThreadSafe> CovMakeSnap(const FDynamicMesh3& M)
{
	TSharedPtr<FCovMemberSnap, ESPMode::ThreadSafe> S = MakeShared<FCovMemberSnap, ESPMode::ThreadSafe>();
	S->Mesh.Copy(M, false, false, false, false);
	S->Tree = MakeUnique<FDynamicMeshAABBTree3>(&S->Mesh, true);
	// signed volume about the box centre and about a far corner: equal (origin-independent) only for a geometrically closed
	// surface; render meshes are split at UV seams, so topological closedness (IsClosed) says nothing
	const FAxisAlignedBox3d B = S->Mesh.GetBounds();
	const FVector3d Cc = B.Center(), Co = B.Min - FVector3d(B.Extents().Length() + 10.0);
	double V = 0.0, Vo = 0.0, A = 0.0;
	for (const int32 T : S->Mesh.TriangleIndicesItr())
	{
		FVector3d Pa, Pb, Pc;
		S->Mesh.GetTriVertices(T, Pa, Pb, Pc);
		V += (Pa - Cc).Dot((Pc - Cc).Cross(Pb - Cc)) / 6.0;   // UE winding: positive for an outward-wound closed mesh
		Vo += (Pa - Co).Dot((Pc - Co).Cross(Pb - Co)) / 6.0;
		A += S->Mesh.GetTriArea(T);
	}
	S->Sign = V < 0.0 ? -1.0 : 1.0;
	S->VolCm3 = FMath::Abs(V);
	S->AreaCm2 = A;
	S->bClosed = FMath::Abs(V - Vo) <= 0.02 * FMath::Max(FMath::Abs(V), 1.0);
	S->Bounds = FBox(FVector(B.Min), FVector(B.Max));
	return S;
}

FKAggregateGeom CovMemberHull(const FDynamicMesh3& M)
{
	FKAggregateGeom Agg;
	TArray<FVector3d> Pts;
	for (const int32 V : M.VertexIndicesItr())
	{
		Pts.Add(M.GetVertex(V));
	}
	FKConvexElem E;
	if (BRCoverage::HullOf(Pts, 24, E) > 0.0)
	{
		Agg.ConvexElems.Add(MoveTemp(E));
	}
	return Agg;
}

/** Mass and section of a member from its mesh. Hollow (WallCm > 0): a mesh that models the wall itself (outer + inner
 *  surface: 2 V / A ~ wall) weighs A / 2 x wall; a closed outer skin (SHS modelled as a box) or an open sheet weighs
 *  A x wall; sheets (sheet_steel roof, gutters) use the gauge on one side of a closed slab. Solids: volume. The section
 *  model works per member station along the long axis (gross area: wall ring or V / L). */
void CovFindLegs(FCovMember& Mb);
void CovMemberSection(FCovMember& Mb)
{
	const FCovMemberSnap& S = *Mb.Snap;
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Mb.MatId, Mb.Arch);
	const FVector Ext = S.Bounds.GetSize();
	Mb.Axis = Ext.Z >= Ext.X && Ext.Z >= Ext.Y ? 2 : (Ext.X >= Ext.Y ? 0 : 1);
	const double L = FMath::Max(1.0, static_cast<double>(Ext[Mb.Axis]));
	Mb.SecW = Ext[(Mb.Axis + 1) % 3];
	Mb.SecD = Ext[(Mb.Axis + 2) % 3];
	Mb.S0 = S.Bounds.Min[Mb.Axis];
	Mb.S1 = S.Bounds.Max[Mb.Axis];
	Mb.SecCenter = FVector3d(S.Bounds.GetCenter());
	const double A = S.AreaCm2, V = S.VolCm3;
	const bool bWallModelled = S.bClosed && A > 0.0 && Mb.WallCm > 0.0 && 2.0 * V / A < 3.0 * Mb.WallCm;
	double CmCube = 0.0;
	if (Mb.WallCm > 0.0)
	{
		const bool bSheet = Def.Archetype == EBRDestMat::SheetMetal;
		CmCube = (bWallModelled || (bSheet && S.bClosed) ? 0.5 : 1.0) * A * Mb.WallCm;
		Mb.SecA0 = bWallModelled ? V / L : (A / L) * Mb.WallCm;
	}
	else
	{
		CmCube = S.bClosed ? V : 0.0;
		Mb.SecA0 = S.bClosed ? V / L : 0.785 * Mb.SecW * Mb.SecD;
		if (CmCube <= 0.0)
		{
			// open render surfaces: a flat face (sign board) = its area x the material's board thickness; a member built
			// from open parts (a post with its bolted backing board) = ~15 % of its box (the marker post + backing: 12 %)
			const FVector Ex = S.Bounds.GetSize();
			const double Thin = FMath::Min3(Ex.X, Ex.Y, Ex.Z);
			CmCube = Thin < 1.0 ? 0.5 * A * FMath::Max(0.6, static_cast<double>(Def.ThicknessCm)) : 0.15 * Ex.X * Ex.Y * Ex.Z;
		}
	}
	Mb.MassKg = CmCube * 1e-6 * Def.DensityKgM3;
	const double St = FMath::Max(1.0, BRCoverage::Num(TEXT("structures.stationCm"), 5.0));
	const int32 NS = FMath::Clamp(FMath::CeilToInt((Mb.S1 - Mb.S0) / St), 1, 2000);
	Mb.SecRemoved.Init(0.f, NS);
	Mb.SecCut.Init(0, NS);
	CovFindLegs(Mb);
}

/** Legs of an anchored member: connected parts (vertices welded by position) that stand on the member's lowest level and
 *  are slender columns (height >= 20 cm and >= 2 x their width). Gross section: the wall ring of a hollow section, else
 *  its solid cross-section. */
void CovFindLegs(FCovMember& Mb)
{
	Mb.Legs.Reset();
	if (Mb.Anchor == 0 || !Mb.Snap.IsValid())
	{
		return;
	}
	const FDynamicMesh3& Ms = Mb.Snap->Mesh;
	const FVector3d UpL = FVector3d(Mb.Frame.InverseTransformVectorNoScale(FVector::UpVector));
	const int32 Ax = FMath::Abs(UpL.Z) >= FMath::Abs(UpL.X) && FMath::Abs(UpL.Z) >= FMath::Abs(UpL.Y) ? 2 : (FMath::Abs(UpL.X) >= FMath::Abs(UpL.Y) ? 0 : 1);
	const double Sg = UpL[Ax] >= 0.0 ? 1.0 : -1.0;
	TArray<int32> Par;
	Par.SetNum(Ms.MaxVertexID());
	TMap<FIntVector, int32> Weld;
	for (const int32 V : Ms.VertexIndicesItr())
	{
		const FVector3d P = Ms.GetVertex(V);
		const FIntVector Q(FMath::RoundToInt32(P.X * 20.0), FMath::RoundToInt32(P.Y * 20.0), FMath::RoundToInt32(P.Z * 20.0));
		const int32* W = Weld.Find(Q);
		Par[V] = W ? *W : V;
		if (!W)
		{
			Weld.Add(Q, V);
		}
	}
	auto Find = [&Par](int32 X)
	{
		while (Par[X] != X)
		{
			Par[X] = Par[Par[X]];
			X = Par[X];
		}
		return X;
	};
	for (const int32 T : Ms.TriangleIndicesItr())
	{
		const FIndex3i Tv = Ms.GetTriangle(T);
		const int32 A = Find(Tv.A), B = Find(Tv.B), C = Find(Tv.C);
		Par[B] = A;
		Par[Find(C)] = Find(A);
	}
	TMap<int32, FBox> Comps;
	double MinUp = TNumericLimits<double>::Max();
	for (const int32 V : Ms.VertexIndicesItr())
	{
		const FVector P(Ms.GetVertex(V));
		Comps.FindOrAdd(Find(V), FBox(ForceInit)) += P;
		MinUp = FMath::Min(MinUp, Sg * P[Ax]);
	}
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Mb.MatId, Mb.Arch);
	for (const TPair<int32, FBox>& Kv : Comps)
	{
		const FBox& Bx = Kv.Value;
		const FVector E = Bx.GetSize();
		const double H = E[Ax], Wd = E[(Ax + 1) % 3], Dp = E[(Ax + 2) % 3];
		const double Lo = Sg > 0.0 ? Bx.Min[Ax] : -Bx.Max[Ax];
		if (Lo > MinUp + BRCoverage::Num(TEXT("structures.footBandCm"), 3.0) || H < 20.0 || H < 2.0 * FMath::Max(Wd, Dp))
		{
			continue;
		}
		BRCoverage::FLeg& L = Mb.Legs.AddDefaulted_GetRef();
		L.Box = Bx;
		L.Axis = Ax;
		L.Sg = Sg;
		L.Lo = Lo;
		L.Height = H;
		L.A0 = Mb.WallCm > 0.0 ? 2.0 * (Wd + Dp) * Mb.WallCm : 0.9 * Wd * Dp;
		L.St = FMath::Max(1.0, BRCoverage::Num(TEXT("structures.stationCm"), 5.0));
		const int32 N = FMath::Clamp(FMath::CeilToInt(H / L.St), 1, 2000);
		L.Removed.Init(0.f, N);
		L.Cut.Init(0, N);
	}
	(void)Def;
}

void CovRunStructJob(FCovStructJob& J)
{
	const double T0 = FPlatformTime::Seconds();
	const int32 NM = J.Meshes.Num();
	J.Changed.Init(0, NM);
	J.Render.SetNum(NM);
	J.Snaps.SetNum(NM);
	J.Hulls.SetNum(NM);
	if (J.bBuild)
	{
		J.In.Mesh = J.Meshes.IsValidIndex(0) && J.Meshes[0].IsValid() ? J.Meshes[0].Get() : nullptr;
		for (BRStress::FPartInput& P : J.In.Parts)
		{
			P.Mesh = J.Meshes.IsValidIndex(P.SourceId) && J.Meshes[P.SourceId].IsValid() ? J.Meshes[P.SourceId].Get() : nullptr;
		}
		J.G = BRStress::Build(J.In);
		J.Log.Add(FString::Printf(TEXT("graph built: %s"), J.G.IsValid() ? *BRStress::Describe(*J.G) : TEXT("FAILED")));
	}
	bool bLoaded = false;
	for (const FCovStructWork& W : J.Items)
	{
		if (!J.Meshes.IsValidIndex(W.Member) || !J.Meshes[W.Member].IsValid())
		{
			continue;
		}
		if (W.bGeom)
		{
			BRMeshOps::FResult R = BRMeshOps::ApplyDamage(*J.Meshes[W.Member], J.Params[W.Member], W.LH, J.InteriorIds[W.Member]);
			J.Changed[W.Member] |= R.bChanged ? 1 : 0;
			// the graph re-derives its topology (a voxel rebuild: ~1 s for the shed) only when the member lost real material;
			// bullet holes / spall chips reach it as OnDamage holes
			bool bBig = R.bDestroyed;
			for (const FDynamicMesh3& Pc : R.Pieces)
			{
				bBig |= Pc.GetBounds().MaxDim() > J.RebuildPieceCm;
			}
			for (FDynamicMesh3& P : R.Pieces)
			{
				BRCoverage::FStructPiece& Sp = J.Pieces.AddDefaulted_GetRef();
				Sp.Member = W.Member;
				Sp.Mesh = MoveTemp(P);
			}
			if (J.G.IsValid() && bBig)
			{
				BRStress::OnPartMeshChanged(*J.G, W.Member, *J.Meshes[W.Member]);
			}
		}
		if (J.G.IsValid())
		{
			if (W.Radius > 0.0)
			{
				BRStress::OnDamage(*J.G, W.PosMain, W.DirMain, W.Radius, W.Depth);
			}
			if (!W.ImpulseMain.IsNearlyZero())
			{
				BRStress::AddImpulse(*J.G, W.PosMain, W.ImpulseMain);
			}
			bLoaded = true;
		}
	}
	if (J.G.IsValid() && (bLoaded || J.bStep || BRStress::NeedsStep(*J.G)))
	{
		TArray<BRStress::FFailure> Fails;
		BRStress::Step(*J.G, J.Dt, J.Iterations, Fails);
		int32 Seed = 977;
		for (const BRStress::FFailure& F : Fails)
		{
			TArray<int32> Srcs;
			Srcs.Add(F.SourceId);
			for (const int32 O : F.OtherSources)
			{
				Srcs.AddUnique(O);
			}
			J.Log.Add(FString::Printf(TEXT("%s %s on member %d (+%d carried) overstress %.2f%s%s%s"), F.bSagOnly ? TEXT("sag") : TEXT("failure"), BRStress::ModeName(F.Mode),
			                          F.SourceId, F.OtherSources.Num(), F.Overstress, F.bDetached ? TEXT(" detached") : TEXT(""), F.bRelease ? TEXT(" released") : TEXT(""),
			                          F.bJoint ? TEXT(" joint") : TEXT("")));
			for (const int32 Src : Srcs)
			{
				if (!J.Meshes.IsValidIndex(Src) || !J.Meshes[Src].IsValid())
				{
					continue;
				}
				BRStress::FApplyResult AR = BRStress::ApplyFailure(*J.G, F, Src, *J.Meshes[Src], J.Params[Src], J.InteriorIds[Src], Seed++);
				J.Changed[Src] |= AR.bMeshChanged ? 1 : 0;
				if (AR.bSimulateWhole)
				{
					BRCoverage::FStructPiece& Sp = J.Pieces.AddDefaulted_GetRef();
					Sp.Member = Src;
					Sp.Mesh = *J.Meshes[Src];
					Sp.bWhole = true;
					Sp.MassKg = F.DetachedMassKg;
				}
				for (int32 K = 0; K < AR.Falling.Num(); ++K)
				{
					BRCoverage::FStructPiece& Sp = J.Pieces.AddDefaulted_GetRef();
					Sp.Member = Src;
					Sp.Mesh = MoveTemp(AR.Falling[K]);
					Sp.MassKg = AR.FallingMassKg.IsValidIndex(K) ? AR.FallingMassKg[K] : 0.0;
				}
			}
		}
		J.bNeedsStep = BRStress::NeedsStep(*J.G);
	}
	for (int32 K = 0; K < NM; ++K)
	{
		if (J.ForceRender.IsValidIndex(K) && J.ForceRender[K])
		{
			J.Changed[K] = 1;
		}
		if (J.Changed[K] && J.Meshes[K].IsValid())
		{
			J.Render[K] = *J.Meshes[K];
			J.Snaps[K] = CovMakeSnap(*J.Meshes[K]);
			J.Hulls[K] = CovMemberHull(*J.Meshes[K]);
		}
	}
	J.Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
}

FString CovLabel(const AActor* A)
{
#if WITH_EDITOR
	return A ? A->GetActorLabel() : FString();
#else
	return A ? A->GetName() : FString();
#endif
}
}

// ─── setup ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCoverageSubsystem::BuildStructures()
{
	UWorld* W = GetWorld();
	Structures.Reset();
	StructIndex.Reset();
	StructMeshBuilds.Reset();
	const TSharedPtr<FJsonObject> Cfg = BRCoverage::Cfg();
	const TArray<TSharedPtr<FJsonValue>>* As = nullptr;
	if (!W || !Cfg.IsValid() || !BRData::Bool(Cfg, TEXT("structures.enabled"), true) || !Cfg->TryGetArrayField(TEXT("assemblies"), As) || !As)
	{
		return;
	}
	struct FMemberDef
	{
		FString Match, Material;
		double WallCm = 0.0;
		uint8 Anchor = 0;
	};
	struct FAsmDef
	{
		FString Id;
		TArray<FMemberDef> Members;
	};
	TArray<FAsmDef> Defs;
	for (const TSharedPtr<FJsonValue>& V : *As)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		if (!V.IsValid() || !V->TryGetObject(O) || !O)
		{
			continue;
		}
		FAsmDef& D = Defs.AddDefaulted_GetRef();
		D.Id = BRData::Str(*O, TEXT("id"));
		const TArray<TSharedPtr<FJsonValue>>* Ms = nullptr;
		if ((*O)->TryGetArrayField(TEXT("members"), Ms) && Ms)
		{
			for (const TSharedPtr<FJsonValue>& Mv : *Ms)
			{
				const TSharedPtr<FJsonObject>* Mo = nullptr;
				if (Mv.IsValid() && Mv->TryGetObject(Mo) && Mo)
				{
					FMemberDef& Md = D.Members.AddDefaulted_GetRef();
					Md.Match = BRData::Str(*Mo, TEXT("match")).ToLower();
					Md.Material = BRData::Str(*Mo, TEXT("material"));
					Md.WallCm = BRData::Num(*Mo, TEXT("wallCm"), 0.0);
					const FString A = BRData::Str(*Mo, TEXT("anchor"));
					Md.Anchor = A == TEXT("fixed") ? 2 : (A == TEXT("rest") ? 1 : 0);
				}
			}
		}
	}
	// group the level actors: <group prefix><member match>...; one structure per (assembly, group prefix)
	TMap<FString, int32> GroupIdx;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		AActor* A = *It;
		const FString Label = CovLabel(A).ToLower();
		for (int32 Ai = 0; Ai < Defs.Num(); ++Ai)
		{
			// the member keyword that ENDS the label names the member ("marker_post2_82_board_face" is a board, not a post);
			// what precedes it is the instance prefix
			int32 BestAt = INDEX_NONE, BestMd = INDEX_NONE;
			for (int32 Mk = 0; Mk < Defs[Ai].Members.Num(); ++Mk)
			{
				const FString& Kw = Defs[Ai].Members[Mk].Match;
				const int32 At2 = Kw.IsEmpty() ? INDEX_NONE : Label.Find(Kw, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
				if (At2 != INDEX_NONE && (At2 > BestAt || (At2 == BestAt && BestMd != INDEX_NONE && Kw.Len() > Defs[Ai].Members[BestMd].Match.Len())))
				{
					BestAt = At2;
					BestMd = Mk;
				}
			}
			if (BestMd == INDEX_NONE)
			{
				continue;
			}
			{
				const FMemberDef& Md = Defs[Ai].Members[BestMd];
				const int32 At = BestAt;
				TInlineComponentArray<UStaticMeshComponent*> Smcs(A);
				for (UStaticMeshComponent* S : Smcs)
				{
					if (!S || !S->GetStaticMesh() || S->IsA<UInstancedStaticMeshComponent>() || !S->IsVisible())
					{
						continue;
					}
					const FString Key = Defs[Ai].Id + TEXT("|") + Label.Left(At);
					int32* Si = GroupIdx.Find(Key);
					if (!Si)
					{
						Si = &GroupIdx.Add(Key, Structures.Add(MakeShared<FCovStruct>()));
						Structures[*Si]->Id = Defs[Ai].Id;
						Structures[*Si]->Group = Label.Left(At);
					}
					FCovStruct& St = *Structures[*Si];
					FCovMember& M = St.Members.AddDefaulted_GetRef();
					M.Source = S;
					M.Name = CovLabel(A);
					const FBRMaterialDef* Def = BRData::FindMaterial(FName(*Md.Material));
					M.MatId = Def ? Def->Id : FName(*Md.Material);
					M.Arch = Def ? Def->Archetype : EBRDestMat::Wood;
					M.WallCm = Md.WallCm;
					M.Anchor = Md.Anchor;
					M.Frame = FTransform(S->GetComponentRotation(), S->GetComponentLocation());
					M.bSourceVisible = S->IsVisible();
					M.SourceCollision = static_cast<uint8>(S->GetCollisionEnabled());
					for (int32 K = 0; K < FMath::Max(1, S->GetNumMaterials()); ++K)
					{
						M.Materials.Add(S->GetMaterial(K));
					}
					M.InteriorId = M.Materials.Num();
					M.Materials.Add(nullptr);
				}
				break;
			}
		}
	}
	// member meshes (scale baked) on a worker each structure; the graph is built with the first hit
	int32 NMem = 0;
	for (int32 Si = 0; Si < Structures.Num(); ++Si)
	{
		FCovStruct& St = *Structures[Si];
		for (int32 K = 0; K < St.Members.Num(); ++K)
		{
			StructIndex.Add(FObjectKey(St.Members[K].Source.Get()), TPair<int32, int32>(Si, K));
			++NMem;
		}
		TArray<const UStaticMesh*> Ms;
		TArray<FVector> Sc;
		for (const FCovMember& M : St.Members)
		{
			Ms.Add(M.Source.IsValid() ? M.Source->GetStaticMesh() : nullptr);
			Sc.Add(M.Source.IsValid() ? M.Source->GetComponentScale() : FVector::OneVector);
		}
		TSharedPtr<BRCoverage::FStructMeshBuild, ESPMode::ThreadSafe> Bd = MakeShared<BRCoverage::FStructMeshBuild, ESPMode::ThreadSafe>();
		Bd->Si = Si;
		Bd->Meshes.SetNum(Ms.Num());
		StructMeshBuilds.Add(Bd);
		Async(EAsyncExecution::ThreadPool, [Ms, Sc, Bd]()
		{
			for (int32 K = 0; K < Ms.Num(); ++K)
			{
				TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> M = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
				if (Ms[K] && BRCoverage::MeshFromStaticMesh(Ms[K], 200000, *M))
				{
					MeshTransforms::Scale(*M, FVector3d(Sc[K]), FVector3d::ZeroVector, true);
					Bd->Meshes[K] = M;
				}
			}
			Bd->bDone = true;
		});
	}
	UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structures: %d assembly instances, %d members"), Structures.Num(), NMem);
	for (const TSharedPtr<FCovStruct>& St : Structures)
	{
		FString Names;
		for (const FCovMember& M : St->Members)
		{
			Names += M.Name + TEXT("(") + M.MatId.ToString() + TEXT(") ");
		}
		UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': %s"), *St->Id, *St->Group, *Names);
	}
}

bool UBRCoverageSubsystem::IsStructMember(const UPrimitiveComponent* C, int32* OutS, int32* OutM) const
{
	const TPair<int32, int32>* P = C ? StructIndex.Find(FObjectKey(C)) : nullptr;
	if (!P)
	{
		return false;
	}
	if (OutS)
	{
		*OutS = P->Key;
	}
	if (OutM)
	{
		*OutM = P->Value;
	}
	return Structures.IsValidIndex(P->Key) && Structures[P->Key].IsValid() && !Structures[P->Key]->Members[P->Value].bGone;
}

void UBRCoverageSubsystem::LaunchStructJob(int32 Si, bool bStepOnly)
{
	if (Structures.IsValidIndex(Si) && Structures[Si]->Collapse != 0)
	{
		Structures[Si]->Queue.Reset();   // the roof is coming down as one assembly: the graph no longer applies
		return;
	}
	if (bStepOnly && Structures.IsValidIndex(Si) && Structures[Si]->bCheckCollapse)
	{
		return;   // a member was just cut through: the support-line check runs first (it needs the meshes home)
	}
	FCovStruct& St = *Structures[Si];
	if (St.Job.IsValid() || !St.bMeshesReady || (St.Queue.Num() == 0 && !bStepOnly && St.bBuilt))
	{
		return;
	}
	TSharedPtr<FCovStructJob, ESPMode::ThreadSafe> J = MakeShared<FCovStructJob, ESPMode::ThreadSafe>();
	J->Gen = Gen;
	J->G = St.G;
	J->bStep = bStepOnly;
	J->Iterations = static_cast<int32>(BRCoverage::Num(TEXT("structures.iterations"), 12));
	J->RebuildPieceCm = BRCoverage::Num(TEXT("structures.rebuildPieceCm"), 15.0);
	J->Dt = 1.0 / FMath::Max(1.0, BRCoverage::Num(TEXT("structures.stepHz"), 30.0));
	for (FCovMember& M : St.Members)
	{
		J->Meshes.Add(M.bGone ? nullptr : M.Mesh);
		J->ForceRender.Add(M.bRenderDirty ? 1 : 0);
		M.Mesh.Reset();
		J->Params.Add(BRMeshOps::ResolveParams(M.Arch, M.MatId));
		J->InteriorIds.Add(M.InteriorId);
	}
	bool bLegs = false;
	for (const FCovMember& Mx : St.Members)
	{
		bLegs |= Mx.Legs.Num() > 0;
	}
	if (!St.bBuilt && bLegs && !BRCoverage::Bool(TEXT("structures.graphWithLegs"), false))
	{
		// a structure on tracked legs is decided by the member model (sections per leg, span / stability / release):
		// no voxel graph (it would release whole members on its own -- a post with its buried foot)
		St.bBuilt = true;
	}
	if (!St.bBuilt)
	{
		// the graph spans every member: main = member 0, the others are parts (their frames into member 0's)
		St.bBuilt = true;
		J->bBuild = true;
		const FTransform F0 = St.Members[0].Frame;
		J->In.ToWorld = F0;
		J->In.Params = BRStress::ResolveParams(St.Members[0].Arch, St.Members[0].MatId);
		J->In.GravityLocal = F0.InverseTransformVectorNoScale(FVector(0, 0, -980.0));
		J->In.ShellWallCm = St.Members[0].WallCm;
		J->In.MassKg = St.Members[0].MassKg;
		J->In.bAutoAnchors = true;
		for (int32 K = 0; K < St.Members.Num(); ++K)
		{
			const FCovMember& M = St.Members[K];
			if (K > 0)
			{
				BRStress::FPartInput P;
				P.ToMain = M.Frame * F0.Inverse();
				P.Params = BRStress::ResolveParams(M.Arch, M.MatId);
				P.ShellWallCm = M.WallCm;
				P.MassKg = M.MassKg;
				P.SourceId = K;
				J->In.Parts.Add(P);
			}
			// members set in the ground / bolted: anchors at their lowest points (main frame)
			const TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe>& Mm = J->Meshes[K];
			if (M.Anchor != 0 && Mm.IsValid())
			{
				const FAxisAlignedBox3d B = Mm->GetBounds();
				const FVector WorldBottom = M.Frame.TransformPosition(FVector(B.Center().X, B.Center().Y, B.Min.Z));
				J->In.AnchorPointsLocal.Add(F0.InverseTransformPosition(WorldBottom));
				J->In.AnchorModes.Add(M.Anchor);
			}
		}
		J->In.bAutoAnchors = J->In.AnchorPointsLocal.Num() == 0;
	}
	J->Items = MoveTemp(St.Queue);
	St.Queue.Reset();
	St.Job = J;
	StructJobs.AddUnique(Si);
	Async(EAsyncExecution::ThreadPool, [J]()
	{
		CovRunStructJob(*J);
		J->bDone = true;
	});
}

// ─── hits ──────────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRCoverageSubsystem::HandleStructHit(const FHitResult& Hit, const FBRDestHit& BIn, float DistM, bool bReplay, FBRHitResponse& Out)
{
	int32 Si = INDEX_NONE, Mi = INDEX_NONE;
	UPrimitiveComponent* C = Hit.GetComponent();
	if (const int32* Own = StructCompIndex.Find(FObjectKey(C)))
	{
		Si = *Own >> 16;
		Mi = *Own & 0xffff;
	}
	else if (!IsStructMember(C, &Si, &Mi))
	{
		return false;
	}
	FCovStruct& St = *Structures[Si];
	FCovMember& M = St.Members[Mi];
	UWorld* World = GetWorld();
	const double H0 = FPlatformTime::Seconds();
	const FBRMaterialDef& Def = BRData::ResolveMaterial(M.MatId, M.Arch);
	const FVector Dir = BIn.Dir.GetSafeNormal();
	const FVector P(Hit.ImpactPoint);
	Out.bHandled = true;
	const TSharedPtr<const FCovMemberSnap, ESPMode::ThreadSafe> Snap = M.Snap;
	if (!Snap.IsValid())
	{
		// meshes still building at level load: FX only (never hand the member to the generic pipeline)
		if (!bReplay)
		{
			FBRPenetration Pen;
			BRDestFx::Impact(World, Def.Archetype, BIn, Pen, false, DistM);
		}
		return true;
	}
	// span along the shot on the member's current geometry (bark-like query; hollow sections: two walls)
	const FTransform& F = M.Frame;
	const FVector3d Ol(F.InverseTransformPosition(P - Dir * 20.0));
	const FVector3d Dl = FVector3d(F.InverseTransformVectorNoScale(Dir)).GetSafeNormal();
	TArray<MeshIntersection::FHitIntersectionResult> Hs;
	Snap->Tree->FindAllHitTriangles(FRay3d(Ol, Dl), Hs, IMeshSpatial::FQueryOptions(400.0));
	Hs.Sort([](const MeshIntersection::FHitIntersectionResult& A, const MeshIntersection::FHitIntersectionResult& B) { return A.Distance < B.Distance; });
	double En = -1.0, Ex = -1.0;
	FVector3d ExitN = Dl, EnN = -Dl;
	for (const MeshIntersection::FHitIntersectionResult& H : Hs)
	{
		const FVector3d N = Snap->N(H.TriangleId);
		if (En < 0.0 && N.Dot(Dl) < 0.0 && H.Distance > 12.0)
		{
			En = H.Distance;
			EnN = N;
		}
		else if (En >= 0.0 && N.Dot(Dl) > 0.0)
		{
			Ex = H.Distance;
			ExitN = N;
			break;
		}
	}
	if (En < 0.0)
	{
		// this physics surface is stale (the member was cut there): the bullet flies on
		Out.bPerforated = true;
		Out.ExitPointCm = P + Dir * 0.5;
		Out.ExitDir = Dir;
		Out.ExitSpeedMs = BIn.SpeedMs;
		return true;
	}
	// a hollow section's far wall is within its depth; a farther exit face belongs to another part of the member
	if (Ex > En && M.WallCm > 0.0 && Ex - En > BRCoverage::Num(TEXT("structures.maxSectionCm"), 40.0))
	{
		Ex = -1.0;
	}
	const double Span = Ex > En ? Ex - En : (M.WallCm > 0.0 ? M.WallCm : 2.0);
	const bool bTwoWalls = M.WallCm > 0.0 && Span > 3.0 * M.WallCm;
	const double Wall = bTwoWalls ? M.WallCm : Span;
	const FVector3d EntryL = Ol + Dl * En;
	FBRDestHit B = BIn;
	B.MaterialId = Def.Id;
	B.PointCm = F.TransformPosition(FVector(EntryL));
	B.Normal = F.TransformVectorNoScale(FVector(EnN));
	const FBRPenetration Pen = BRMeshOps::Penetrate(Def.Archetype, B, static_cast<float>(Wall));
	FBRDestHit B2 = B;
	FBRPenetration Pen2;
	const bool bFar = bTwoWalls && Pen.bPerforates && Pen.ExitSpeedMs > 25.f;
	if (bFar)
	{
		B2.PointCm = F.TransformPosition(FVector(Ol + Dl * (Ex - M.WallCm)));
		B2.Normal = -F.TransformVectorNoScale(FVector(ExitN));
		B2.SpeedMs = Pen.ExitSpeedMs;
		B2.EnergyJ = 0.5f * B.MassKg * B2.SpeedMs * B2.SpeedMs;
		Pen2 = BRMeshOps::Penetrate(Def.Archetype, B2, static_cast<float>(M.WallCm));
	}
	const FBRPenetration& PenOut = bFar ? Pen2 : Pen;
	Out.bPerforated = (bTwoWalls ? bFar : true) && PenOut.bPerforates && PenOut.ExitSpeedMs > 25.f;
	if (Out.bPerforated)
	{
		Out.ExitPointCm = B.PointCm + Dir * (Span + 0.2);
		Out.ExitDir = Dir;
		Out.ExitSpeedMs = PenOut.ExitSpeedMs;
	}
	if (bReplay)
	{
		return true;
	}
	++St.Hits;
	BRDestFx::Impact(World, Def.Archetype, B, Pen, false, DistM);
	if (Out.bPerforated)
	{
		FBRDestHit Bx = bFar ? B2 : B;
		Bx.PointCm = B.PointCm + Dir * Span;
		Bx.Normal = F.TransformVectorNoScale(FVector(ExitN));
		Bx.SpeedMs = Out.ExitSpeedMs;
		BRDestFx::Impact(World, Def.Archetype, Bx, PenOut, true, DistM);
	}
	// geometry (entry wall, far wall) + the graph's loads (main frame)
	const FTransform F0 = St.Members[0].Frame;
	bool bLegModel = false;
	for (const FCovMember& Mx : St.Members)
	{
		bLegModel |= Mx.Legs.Num() > 0;
	}
	auto Work = [&](const FBRDestHit& Bh, const FBRPenetration& Ph, const FVector3d& Pl, const FVector3d& Nl, double ThickCm, bool bLoad)
	{
		FCovStructWork W;
		W.Member = Mi;
		W.LH.Point = Pl;
		W.LH.Normal = Nl;
		W.LH.Dir = Dl;
		W.LH.World = Bh;
		W.LH.Pen = Ph;
		W.LH.ThicknessCm = static_cast<float>(ThickCm);
		W.LH.Seed = St.Hits * 11 + 3;
		W.LH.UpLocal = FVector3d(F.InverseTransformVectorNoScale(FVector::UpVector));
		W.bGeom = Ph.DepositedJ > 2.f || Ph.bPerforates;
		if (bLoad)
		{
			W.PosMain = F0.InverseTransformPosition(Bh.PointCm);
			W.DirMain = F0.InverseTransformVectorNoScale(Dir);
			const float Vout = Out.bPerforated ? Out.ExitSpeedMs : 0.f;
			W.ImpulseMain = W.DirMain * (B.MassKg * FMath::Max(0.f, B.SpeedMs - Vout));
			// structures on tracked legs: the member section model decides about support loss (stub stays, the rest falls);
			// the graph's own hole accounting would release whole members (a post with its buried foot) first
			W.Radius = bLegModel && !BRCoverage::Bool(TEXT("structures.graphHoles"), false) ? 0.0 : FMath::Max(Pen.EntryRadiusCm, PenOut.ExitRadiusCm);
			W.Depth = Out.bPerforated ? Span : Pen.DepthCm;
		}
		St.Queue.Add(W);
	};
	Work(B, Pen, EntryL, EnN, Wall, true);
	if (bFar)
	{
		Work(B2, Pen2, Ol + Dl * (Ex - M.WallCm), -ExitN, M.WallCm, false);
	}
	// member section model (per leg): the steel / wood a bullet removes from a leg's section at its station. A light roof
	// / table top loads each leg to a few % of its net-section capacity (fy A), so a leg holds until it is nearly cut
	// through; the last ligaments (< structures.severFrac of the section) tear / buckle locally under the load's sway:
	// severed (CheckStructCollapse decides what that support loss does to the structure)
	FString SecNote;
	int32 Li = INDEX_NONE;
	for (int32 L = 0; L < M.Legs.Num() && Li == INDEX_NONE; ++L)
	{
		if (M.Legs[L].Box.ExpandBy(1.5).IsInsideOrOn(FVector(EntryL)))
		{
			Li = L;
		}
	}
	if (Li != INDEX_NONE && M.Legs[Li].A0 > 0.0)
	{
		BRCoverage::FLeg& Lg = M.Legs[Li];
		const double Wh = 2.0 * FMath::Max3(static_cast<double>(Pen.EntryRadiusCm), static_cast<double>(PenOut.ExitRadiusCm), BIn.DiameterM * 50.0) *
		                  BRCoverage::Num(TEXT("structures.holeWidthFactor"), 1.4);
		const double Path = Out.bPerforated || bTwoWalls ? Span : FMath::Min(Span, static_cast<double>(Pen.DepthCm));
		double Removed;
		if (bTwoWalls)
		{
			Removed = (bFar ? 2.0 : 1.0) * Wh * M.WallCm;                 // crossed the near (+ far) wall of an outer-skin tube
		}
		else if (M.WallCm > 0.0)
		{
			Removed = Path <= 3.0 * M.WallCm ? Wh * FMath::Min(Path, 2.0 * M.WallCm)   // through a wall
			                                 : Path * FMath::Min(Wh, M.WallCm);       // along a wall: a slot
		}
		else
		{
			Removed = Path * Wh;                                             // tunnel through a solid leg
		}
		const double Sc = Lg.Sg * EntryL[Lg.Axis] - Lg.Lo;
		const int32 K = FMath::Clamp(FMath::FloorToInt(Sc / Lg.St), 0, Lg.Removed.Num() - 1);
		Lg.Removed[K] += static_cast<float>(Removed);
		const double Left = FMath::Max(0.0, 1.0 - Lg.Removed[K] / Lg.A0);
		SecNote = FString::Printf(TEXT(" | leg %d station %d: %.1f cm2 off, %.0f%% of %.1f cm2 left"), Li, K, Removed, 100.0 * Left, Lg.A0);
		if (Left < BRCoverage::Num(TEXT("structures.severFrac"), 0.12) && !Lg.Cut[K])
		{
			Lg.Cut[K] = 1;
			if (Lg.CutK == INDEX_NONE)
			{
				Lg.CutK = K;
			}
			// (the stress graph is NOT told: CheckStructCollapse decides what the support loss does -- stub stays, the rest
			// goes -- instead of the graph releasing the whole member)
			if (BRCoverage::Bool(TEXT("structures.graphSever"), false))
			{
				FVector3d Cl = FVector3d(Lg.Box.GetCenter());
				Cl[Lg.Axis] = (Lg.Lo + (K + 0.5) * Lg.St) * Lg.Sg;
				const FVector Le = Lg.Box.GetSize();
				const double Wd = FMath::Max(Le[(Lg.Axis + 1) % 3], Le[(Lg.Axis + 2) % 3]);
				FCovStructWork W;
				W.Member = Mi;
				W.bGeom = false;
				W.PosMain = F0.InverseTransformPosition(F.TransformPosition(FVector(Cl)) - Dir * (0.6 * Wd + 2.0));
				W.DirMain = F0.InverseTransformVectorNoScale(Dir);
				W.Radius = 1.1 * Wd + 2.0;
				W.Depth = 1.2 * Wd + 4.0;
				St.Queue.Add(W);
			}
			SecNote += TEXT(" -> SEVERED");
			St.bCheckCollapse = true;
			UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s: %s leg %d cut through at station %d (%.0f cm above its foot), %.0f%% of the section left"), *St.Id, *M.Name,
			       Li, K, (K + 0.5) * Lg.St, 100.0 * Left);
		}
	}
	LaunchStructJob(Si, false);
	const double Ms = (FPlatformTime::Seconds() - H0) * 1000.0;
	HitMs.Add(static_cast<float>(Ms));
	UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s hit %s [%s%s] %.0f m/s: span %.1f cm%s -> %s exit %.0f m/s%s | %.2f ms"), *St.Id, *M.Name, *Def.Id.ToString(),
	       bTwoWalls ? *FString::Printf(TEXT(", 2 walls x %.2f cm"), M.WallCm) : TEXT(""), BIn.SpeedMs, Span, bFar ? TEXT(" (far wall hit)") : TEXT(""),
	       Out.bPerforated ? TEXT("PERFORATED") : TEXT("stopped"), Out.ExitSpeedMs, *SecNote, Ms);
	return true;
}

// ─── tick / apply ──────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCoverageSubsystem::TickStructures()
{
	// member meshes landing (level load)
	for (int32 K = StructMeshBuilds.Num() - 1; K >= 0; --K)
	{
		if (!StructMeshBuilds[K]->bDone)
		{
			continue;
		}
		const int32 Si = StructMeshBuilds[K]->Si;
		if (Structures.IsValidIndex(Si))
		{
			FCovStruct& St = *Structures[Si];
			for (int32 Mi = 0; Mi < St.Members.Num() && Mi < StructMeshBuilds[K]->Meshes.Num(); ++Mi)
			{
				const TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe>& Mm = StructMeshBuilds[K]->Meshes[Mi];
				if (Mm.IsValid())
				{
					FCovMember& Mb = St.Members[Mi];
					Mb.Mesh = Mm;
					Mb.Snap = CovMakeSnap(*Mm);
					Mb.Hull = CovMemberHull(*Mm);
					CovMemberSection(Mb);
				}
			}
			St.bMeshesReady = true;
			double Tot = 0.0;
			FString Ms;
			for (const FCovMember& Mb : St.Members)
			{
				Tot += Mb.MassKg;
				if (Ms.Len() < 900)
				{
					Ms += FString::Printf(TEXT(" %s %.1f kg%s;"), *Mb.Name.RightChop(St.Group.Len()), Mb.MassKg,
					                      Mb.Legs.Num() > 0 ? *FString::Printf(TEXT(", %d leg(s) A %.1f cm2"), Mb.Legs.Num(), Mb.Legs[0].A0) : TEXT(""));
				}
			}
			UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': members %.0f kg:%s"), *St.Id, *St.Group, Tot, *Ms);
			LaunchStructJob(Si, true);   // the shared graph is built at load (workers), not at the first hit
		}
		StructMeshBuilds.RemoveAt(K);
	}
	UWorld* World = GetWorld();
	for (int32 K = StructJobs.Num() - 1; K >= 0; --K)
	{
		const int32 Si = StructJobs[K];
		if (!Structures.IsValidIndex(Si) || !Structures[Si]->Job.IsValid())
		{
			StructJobs.RemoveAt(K);
			continue;
		}
		FCovStruct& St = *Structures[Si];
		if (!St.Job->bDone)
		{
			continue;
		}
		StructJobs.RemoveAt(K);
		TSharedPtr<FCovStructJob, ESPMode::ThreadSafe> J = MoveTemp(St.Job);
		if (J->Gen != Gen)
		{
			continue;
		}
		St.G = J->G;
		St.bNeedsStep = J->bNeedsStep;
		St.StepT = Now;
		for (const FString& L : J->Log)
		{
			UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': %s"), *St.Id, *St.Group, *L);
		}
		TSet<int32> Released;
		for (const BRCoverage::FStructPiece& Pc : J->Pieces)
		{
			if (Pc.bWhole)
			{
				Released.Add(Pc.Member);
			}
		}
		for (int32 Mi = 0; Mi < St.Members.Num(); ++Mi)
		{
			FCovMember& M = St.Members[Mi];
			M.Mesh = J->Meshes.IsValidIndex(Mi) ? J->Meshes[Mi] : nullptr;
			if (M.bGone || !J->Changed.IsValidIndex(Mi) || !J->Changed[Mi] || Released.Contains(Mi))
			{
				continue;
			}
			M.Snap = J->Snaps[Mi];
			M.Hull = J->Hulls[Mi];
			UStaticMeshComponent* S = M.Source.Get();
			UDynamicMeshComponent* C = M.Comp.Get();
			// a big member that keeps sagging (a 50k-tri corrugated roof) refreshes its render proxy at most every
			// structures.bigRefreshS: the proxy rebuild is the game-thread cost, the droop needs no 30 Hz updates
			if (C && J->Render[Mi].TriangleCount() > static_cast<int32>(BRCoverage::Num(TEXT("structures.bigTris"), 8000)) && St.bNeedsStep &&
			    Now - M.LastRenderT < BRCoverage::Num(TEXT("structures.bigRefreshS"), 0.25))
			{
				M.bRenderDirty = true;
				continue;
			}
			M.bRenderDirty = false;
			M.LastRenderT = Now;
			if (!C && S)
			{
				AActor* Owner = S->GetOwner();
				UObject* Outer = Owner ? static_cast<UObject*>(Owner) : static_cast<UObject*>(GetHost());
				C = NewObject<UDynamicMeshComponent>(Outer, MakeUniqueObjectName(Outer, UDynamicMeshComponent::StaticClass(), FName(TEXT("CovMember"))), RF_Transient);
				C->SetMobility(EComponentMobility::Movable);
				TArray<UMaterialInterface*> Mats;
				for (const TWeakObjectPtr<UMaterialInterface>& Mt : M.Materials)
				{
					Mats.Add(Mt.Get());
				}
				if (Mats.IsValidIndex(M.InteriorId))
				{
					Mats[M.InteriorId] = BRDamageSurface::InteriorMaterial(BRData::ResolveMaterial(M.MatId, M.Arch), C);
					M.Materials[M.InteriorId] = Mats[M.InteriorId];
				}
				const bool bTan = J->Render[Mi].HasAttributes() && J->Render[Mi].Attributes()->HasTangentSpace();
				C->bDeferCollisionUpdates = true;
				C->bEnableComplexCollision = false;
				C->CollisionType = CTF_UseSimpleAsComplex;
				C->SetMesh(MoveTemp(J->Render[Mi]));
				C->SetTangentsType(bTan ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
				C->ConfigureMaterialSet(Mats);
				C->SetSimpleCollisionShapes(M.Hull, false);
				C->SetCollisionProfileName(TEXT("BlockAll"));
				C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
				C->SetCastShadow(S->CastShadow);
				C->SetWorldTransform(M.Frame);
				C->bDeferCollisionUpdates = false;
				C->UpdateCollision(false);
				UBRDestructionSubsystem::SetupDrawPath(C, false);
				C->RegisterComponent();
				if (Owner)
				{
					Owner->AddInstanceComponent(C);
				}
				Owned.Add(C);
				M.Comp = C;
				StructCompIndex.Add(FObjectKey(C), (Si << 16) | Mi);
				S->SetVisibility(false);
				S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
			else if (C)
			{
				*C->GetMesh() = MoveTemp(J->Render[Mi]);
				C->NotifyMeshUpdated();
				C->SetSimpleCollisionShapes(M.Hull, true);
			}
		}
		// fallen parts / released members -> CORE fragments (breakable again, budgeted, floated)
		UBRDestructionSubsystem* D = World ? World->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		for (BRCoverage::FStructPiece& Pc : J->Pieces)
		{
			if (!St.Members.IsValidIndex(Pc.Member) || Pc.Mesh.TriangleCount() == 0 || !D)
			{
				continue;
			}
			FCovMember& M = St.Members[Pc.Member];
			const FBRMaterialDef& Def = BRData::ResolveMaterial(M.MatId, M.Arch);
			FBRFragmentDesc Fd;
			Fd.MatId = Def.Id;
			Fd.Arch = Def.Archetype;
			for (const TWeakObjectPtr<UMaterialInterface>& Mt : M.Materials)
			{
				Fd.Materials.Add(Mt.Get());
			}
			if (!Fd.Materials.IsValidIndex(M.InteriorId) || !Fd.Materials[M.InteriorId])
			{
				Fd.Materials.SetNum(M.InteriorId + 1);
				Fd.Materials[M.InteriorId] = BRDamageSurface::InteriorMaterial(Def, GetHost());
			}
			Fd.InteriorSlot = M.InteriorId;
			Fd.MassKg = static_cast<float>(Pc.MassKg);
			Fd.bShell = M.WallCm > 0.0;
			Fd.WallCm = static_cast<float>(M.WallCm);
			Fd.bFx = true;
			if (Pc.bWhole)
			{
				// the whole member lost its support: it leaves its place as one body
				M.bGone = true;
				if (UDynamicMeshComponent* C = M.Comp.Get())
				{
					StructCompIndex.Remove(FObjectKey(C));
					C->DestroyComponent();
				}
				if (UStaticMeshComponent* S = M.Source.Get())
				{
					S->SetVisibility(false);
					S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				}
				UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s: %s released (%.0f kg) -> falls"), *St.Id, *M.Name, Pc.MassKg);
			}
			D->SpawnFragment(MoveTemp(Pc.Mesh), M.Frame, FVector::ZeroVector, FVector::ZeroVector, Fd, true);
		}
		if (St.Queue.Num() > 0)
		{
			LaunchStructJob(Si, false);
		}
	}
	// keep stepping while the graph has overstress left (sag grows, failures propagate)
	const double Hz = FMath::Max(1.0, BRCoverage::Num(TEXT("structures.stepHz"), 30.0));
	const double NowS = FPlatformTime::Seconds();
	const double DtS = FMath::Clamp(NowS - LastStructTickT, 0.0, 0.05);
	LastStructTickT = NowS;
	for (int32 Si = 0; Si < Structures.Num(); ++Si)
	{
		FCovStruct& St = *Structures[Si];
		if (St.Collapse != 0)
		{
			TickStructCollapse(Si, DtS);
			continue;
		}
		if (St.Job.IsValid() || !St.bMeshesReady)
		{
			continue;
		}
		if (St.bCheckCollapse)
		{
			St.bCheckCollapse = false;
			CheckStructCollapse(Si);
			if (St.Collapse != 0)
			{
				continue;
			}
		}
		bool bDirty = false;
		for (const FCovMember& M : St.Members)
		{
			bDirty |= M.bRenderDirty && Now - M.LastRenderT >= BRCoverage::Num(TEXT("structures.bigRefreshS"), 0.25);
		}
		if (St.Queue.Num() > 0)
		{
			LaunchStructJob(Si, false);   // hits that arrived while the member meshes were still building
		}
		else if ((St.bNeedsStep || bDirty) && St.G.IsValid() && Now - St.StepT >= 1.0 / Hz)
		{
			LaunchStructJob(Si, true);
		}
	}
}

void UBRCoverageSubsystem::RestoreStructures()
{
	for (const TSharedPtr<FCovStruct>& St : Structures)
	{
		for (FCovMember& M : St->Members)
		{
			if (UDynamicMeshComponent* C = M.Comp.Get())
			{
				C->DestroyComponent();
			}
			if (UStaticMeshComponent* S = M.Source.Get())
			{
				S->SetVisibility(M.bSourceVisible);
				S->SetCollisionEnabled(static_cast<ECollisionEnabled::Type>(M.SourceCollision));
			}
		}
	}
	StructCompIndex.Reset();
	StructJobs.Reset();
	// fresh copies (meshes rebuilt from the sources, graph rebuilt at the next hit)
	BuildStructures();
}

bool UBRCoverageSubsystem::TraceStructures(const FVector& From, const FVector& To, FHitResult& Out) const
{
	bool bAny = false;
	double Best = TNumericLimits<double>::Max();
	const FVector Seg = To - From;
	const double Len = Seg.Size();
	if (Len < 1e-3)
	{
		return false;
	}
	const FVector Dir = Seg / Len;
	for (const TPair<FObjectKey, int32>& Kv : StructCompIndex)
	{
		const int32 Si = Kv.Value >> 16, Mi = Kv.Value & 0xffff;
		if (!Structures.IsValidIndex(Si))
		{
			continue;
		}
		const FCovMember& M = Structures[Si]->Members[Mi];
		const UDynamicMeshComponent* C = M.Comp.Get();
		if (!C || !M.Snap.IsValid() || M.bGone)
		{
			continue;
		}
		const FTransform Xf = C->GetComponentTransform();
		const FBox Wb = M.Snap->Bounds.TransformBy(Xf).ExpandBy(2.0);
		FVector Hp, Hn;
		float Ht;
		if (!Wb.IsInsideOrOn(From) && !FMath::LineExtentBoxIntersection(Wb, From, To, FVector::ZeroVector, Hp, Hn, Ht))
		{
			continue;
		}
		double Tm = 0;
		int32 Tid = INDEX_NONE;
		const FVector3d Ol(Xf.InverseTransformPosition(From));
		const FVector3d Dl = FVector3d(Xf.InverseTransformVectorNoScale(Dir)).GetSafeNormal();
		if (!M.Snap->Tree->FindNearestHitTriangle(FRay3d(Ol, Dl), Tm, Tid, IMeshSpatial::FQueryOptions(Len)) || Tid < 0 || Tm > Len || Tm >= Best)
		{
			continue;
		}
		Best = Tm;
		FVector N = Xf.TransformVectorNoScale(FVector(M.Snap->N(Tid)));
		if (FVector::DotProduct(N, Dir) > 0.0)
		{
			N = -N;
		}
		const FVector Pw = From + Dir * Tm;
		Out = FHitResult();
		Out.bBlockingHit = true;
		Out.Component = const_cast<UDynamicMeshComponent*>(C);
		Out.HitObjectHandle = FActorInstanceHandle(C->GetOwner());
		Out.Item = INDEX_NONE;
		Out.FaceIndex = INDEX_NONE;
		Out.ImpactPoint = Pw;
		Out.Location = Pw;
		Out.ImpactNormal = N;
		Out.Normal = N;
		Out.Distance = static_cast<float>(Tm);
		Out.Time = static_cast<float>(Tm / Len);
		Out.TraceStart = From;
		Out.TraceEnd = To;
		bAny = true;
	}
	return bAny;
}

// ─── member-level collapse ─────────────────────────────────────────────────────────────────────────────────────────────
UDynamicMeshComponent* UBRCoverageSubsystem::EnsureMemberComp(int32 Si, int32 Mi)
{
	FCovStruct& St = *Structures[Si];
	FCovMember& M = St.Members[Mi];
	if (UDynamicMeshComponent* C = M.Comp.Get())
	{
		return C;
	}
	UStaticMeshComponent* S = M.Source.Get();
	if (!S || !M.Mesh.IsValid())
	{
		return nullptr;
	}
	AActor* Owner = S->GetOwner();
	UObject* Outer = Owner ? static_cast<UObject*>(Owner) : static_cast<UObject*>(GetHost());
	UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(Outer, MakeUniqueObjectName(Outer, UDynamicMeshComponent::StaticClass(), FName(TEXT("CovMember"))), RF_Transient);
	C->SetMobility(EComponentMobility::Movable);
	TArray<UMaterialInterface*> Mats;
	for (const TWeakObjectPtr<UMaterialInterface>& Mt : M.Materials)
	{
		Mats.Add(Mt.Get());
	}
	if (Mats.IsValidIndex(M.InteriorId))
	{
		Mats[M.InteriorId] = BRDamageSurface::InteriorMaterial(BRData::ResolveMaterial(M.MatId, M.Arch), C);
		M.Materials[M.InteriorId] = Mats[M.InteriorId];
	}
	FDynamicMesh3 R = *M.Mesh;
	const bool bTan = R.HasAttributes() && R.Attributes()->HasTangentSpace();
	C->bDeferCollisionUpdates = true;
	C->bEnableComplexCollision = false;
	C->CollisionType = CTF_UseSimpleAsComplex;
	C->SetMesh(MoveTemp(R));
	C->SetTangentsType(bTan ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
	C->ConfigureMaterialSet(Mats);
	C->SetSimpleCollisionShapes(M.Hull, false);
	C->SetCollisionProfileName(TEXT("BlockAll"));
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	C->SetCastShadow(S->CastShadow);
	C->SetWorldTransform(M.Frame);
	C->bDeferCollisionUpdates = false;
	C->UpdateCollision(false);
	UBRDestructionSubsystem::SetupDrawPath(C, true);
	C->RegisterComponent();
	if (Owner)
	{
		Owner->AddInstanceComponent(C);
	}
	Owned.Add(C);
	M.Comp = C;
	StructCompIndex.Add(FObjectKey(C), (Si << 16) | Mi);
	S->SetVisibility(false);
	S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	return C;
}

// A roof assembly is carried by lines of posts (front / rear); its purlins / eaves beams span between them. Bending in a
// span grows with its square (w L^2 / 8; a cantilever end w L^2 / 2 ~ a span of 2 L), and light steel sheds are designed
// with a utilisation of ~0.4-0.6 under dead load + snow / wind, so a line whose longest unsupported span grows beyond
// structures.spanFailFactor (1.6, i.e. ~2.5x the moment) of its design span cannot carry its half of the roof: the
// connections over the intact line yield (plastic hinge: the roof sags for structures.sagS), then the roof rotates down
// over that line under its own weight (rigid body about the hinge: I theta'' = -M g dz/dtheta) until the dropped edge
// meets the ground.
void UBRCoverageSubsystem::CheckStructCollapse(int32 Si)
{
	FCovStruct& St = *Structures[Si];
	if (St.Collapse != 0)
	{
		return;
	}
	struct FPost
	{
		int32 Mi, Li;
		FVector Base, Top, CutP;
		bool bIntact;
	};
	TArray<FPost> Posts;
	FBox Roof(ForceInit);
	bool bFrame = false;
	int32 NCut = 0;
	for (int32 Mi = 0; Mi < St.Members.Num(); ++Mi)
	{
		const FCovMember& M = St.Members[Mi];
		if (!M.Snap.IsValid() || M.bGone)
		{
			continue;
		}
		if (M.Anchor == 0)
		{
			Roof += M.Snap->Bounds.TransformBy(M.Frame);
			continue;
		}
		bFrame |= M.Legs.Num() >= 2;
		for (int32 Li = 0; Li < M.Legs.Num(); ++Li)
		{
			const BRCoverage::FLeg& Lg = M.Legs[Li];
			FVector3d Lo = FVector3d(Lg.Box.GetCenter()), Hi = Lo, Cp = Lo;
			Lo[Lg.Axis] = Lg.Lo * Lg.Sg;
			Hi[Lg.Axis] = (Lg.Lo + Lg.Height) * Lg.Sg;
			Cp[Lg.Axis] = (Lg.Lo + (FMath::Max(0, Lg.CutK) + 0.5) * Lg.St) * Lg.Sg;
			Posts.Add({Mi, Li, M.Frame.TransformPosition(FVector(Lo)), M.Frame.TransformPosition(FVector(Hi)), M.Frame.TransformPosition(FVector(Cp)), Lg.CutK == INDEX_NONE});
			NCut += Lg.CutK != INDEX_NONE ? 1 : 0;
		}
	}
	if (NCut == 0 || Posts.Num() == 0)
	{
		return;
	}
	enum class EMode : uint8 { None, Hinge, Release };
	EMode Mode = EMode::None;
	FVector Hp = FVector::ZeroVector, Ax = FVector::ForwardVector, Ep = FVector::ZeroVector;
	double Gz = 0.0, SagDeg = 0.0;
	FString Why;
	TArray<int32> TearOut;   // span mode: posts left standing in the failed line (torn out by the roof)
	const int32 NIntact = Posts.Num() - NCut;
	if (NIntact == 0)
	{
		Mode = EMode::Release;
		Why = FString::Printf(TEXT("all %d supports cut"), Posts.Num());
	}
	else if (!bFrame)
	{
		// separate posts carrying beams (shed): the beams' spans between intact posts vs their design spans
		// (bending ~ w L^2 / 8, a cantilever end w L^2 / 2 ~ a span of 2 L; light steel sheds are designed with a
		// utilisation of ~0.4-0.6, so a span grown past structures.spanFailFactor = 1.6 (~2.5 x the moment) fails)
		FVector2D C0(0, 0);
		for (const FPost& P : Posts)
		{
			C0 += FVector2D(P.Base);
		}
		C0 /= Posts.Num();
		double Sxx = 0, Sxy = 0, Syy = 0;
		for (const FPost& P : Posts)
		{
			const FVector2D D = FVector2D(P.Base) - C0;
			Sxx += D.X * D.X;
			Sxy += D.X * D.Y;
			Syy += D.Y * D.Y;
		}
		const double Ang = 0.5 * FMath::Atan2(2.0 * Sxy, Sxx - Syy);
		const FVector Ld(FMath::Cos(Ang), FMath::Sin(Ang), 0.0), Sd(-Ld.Y, Ld.X, 0.0);
		Posts.Sort([&](const FPost& A, const FPost& B) { return FVector::DotProduct(A.Base, Sd) < FVector::DotProduct(B.Base, Sd); });
		TArray<TArray<int32>> Lines;
		for (int32 K = 0; K < Posts.Num(); ++K)
		{
			if (K == 0 || FVector::DotProduct(Posts[K].Base - Posts[K - 1].Base, Sd) > BRCoverage::Num(TEXT("structures.lineGapCm"), 100.0))
			{
				Lines.AddDefaulted();
			}
			Lines.Last().Add(K);
		}
		double RoofLo = TNumericLimits<double>::Max(), RoofHi = -TNumericLimits<double>::Max();
		if (Roof.IsValid)
		{
			for (int32 Cx = 0; Cx < 8; ++Cx)
			{
				const FVector Cn((Cx & 1) ? Roof.Max.X : Roof.Min.X, (Cx & 2) ? Roof.Max.Y : Roof.Min.Y, (Cx & 4) ? Roof.Max.Z : Roof.Min.Z);
				RoofLo = FMath::Min(RoofLo, FVector::DotProduct(Cn, Ld));
				RoofHi = FMath::Max(RoofHi, FVector::DotProduct(Cn, Ld));
			}
		}
		auto SpanOf = [&](const TArray<int32>& Line, bool bIntactOnly)
		{
			TArray<double> Xs;
			for (const int32 K : Line)
			{
				if (!bIntactOnly || Posts[K].bIntact)
				{
					Xs.Add(FVector::DotProduct(Posts[K].Base, Ld));
				}
			}
			if (Xs.Num() == 0)
			{
				return TNumericLimits<double>::Max();
			}
			Xs.Sort();
			double L = Roof.IsValid ? FMath::Max(2.0 * FMath::Max(0.0, Xs[0] - RoofLo), 2.0 * FMath::Max(0.0, RoofHi - Xs.Last())) : 0.0;
			for (int32 K = 1; K < Xs.Num(); ++K)
			{
				L = FMath::Max(L, Xs[K] - Xs[K - 1]);
			}
			return L;
		};
		const double Fac = BRCoverage::Num(TEXT("structures.spanFailFactor"), 1.6);
		int32 Fail = INDEX_NONE;
		double Worst = 0.0, L0F = 0.0, LnF = 0.0;
		for (int32 L = 0; L < Lines.Num(); ++L)
		{
			const double L0 = FMath::Max(1.0, SpanOf(Lines[L], false)), Ln = SpanOf(Lines[L], true);
			if (Ln / L0 > Fac && Ln / L0 > Worst)
			{
				Worst = Ln / L0;
				Fail = L;
				L0F = L0;
				LnF = Ln;
			}
		}
		if (Fail == INDEX_NONE)
		{
			return;
		}
		int32 Hinge = INDEX_NONE;
		double Far = -1.0;
		const double FailS = FVector::DotProduct(Posts[Lines[Fail][0]].Base, Sd);
		for (int32 L = 0; L < Lines.Num(); ++L)
		{
			const double D = FMath::Abs(FVector::DotProduct(Posts[Lines[L][0]].Base, Sd) - FailS);
			if (L != Fail && SpanOf(Lines[L], true) <= Fac * FMath::Max(1.0, SpanOf(Lines[L], false)) && D > Far)
			{
				Far = D;
				Hinge = L;
			}
		}
		Why = FString::Printf(TEXT("support line %d: unsupported span %.1f m vs %.1f m design (x%.1f > %.1f)"), Fail, LnF < 1e8 ? LnF * 0.01 : 999.0, L0F * 0.01,
		                      Worst < 1e8 ? Worst : 999.0, Fac);
		if (Hinge == INDEX_NONE)
		{
			Mode = EMode::Release;
		}
		else
		{
			Mode = EMode::Hinge;
			int32 Nh = 0;
			Gz = TNumericLimits<double>::Max();
			for (const int32 K : Lines[Hinge])
			{
				if (Posts[K].bIntact)
				{
					Hp += Posts[K].Top;
					++Nh;
				}
			}
			for (const int32 K : Lines[Fail])
			{
				Ep += Posts[K].Top;
				Gz = FMath::Min(Gz, Posts[K].Base.Z);
				if (Posts[K].bIntact)
				{
					TearOut.Add(K);
				}
			}
			Hp /= FMath::Max(1, Nh);
			Ep /= Lines[Fail].Num();
			Hp += Ld * FVector::DotProduct(Ep - Hp, Ld);
			Ax = Ld;
			SagDeg = BRCoverage::Num(TEXT("structures.sagDeg"), 4.0);
		}
	}
	else
	{
		// a rigid frame on legs (table, two-leg sign): it stands while the centre of mass of what the legs carry stays over
		// the support polygon of the intact feet (static stability); once it does not, it tips over the polygon's nearest
		// edge (hinge at the feet) until the cut side meets the ground
		double Mass = 0.0;
		FVector Mom = FVector::ZeroVector;
		for (const FCovMember& M : St.Members)
		{
			if (M.Snap.IsValid() && !M.bGone && (M.Anchor == 0 || M.Legs.Num() >= 2))
			{
				const double Kg = FMath::Max(1.0, M.MassKg);
				Mass += Kg;
				Mom += M.Snap->Bounds.TransformBy(M.Frame).GetCenter() * Kg;
			}
		}
		const FVector Cm = Mom / FMath::Max(1e-3, Mass);
		TArray<FVector2D> Feet;
		double Fz = TNumericLimits<double>::Max();
		Gz = TNumericLimits<double>::Max();
		int32 Nc = 0;
		for (const FPost& P : Posts)
		{
			if (P.bIntact)
			{
				Feet.Add(FVector2D(P.Base));
				Fz = FMath::Min(Fz, P.Base.Z);
			}
			else
			{
				Ep += P.CutP;
				Gz = FMath::Min(Gz, P.Base.Z);
				++Nc;
			}
		}
		Ep /= FMath::Max(1, Nc);
		// convex hull of the feet (monotone chain)
		Feet.Sort([](const FVector2D& A, const FVector2D& B) { return A.X < B.X || (A.X == B.X && A.Y < B.Y); });
		TArray<FVector2D> Hull;
		auto Cross2 = [](const FVector2D& O, const FVector2D& A, const FVector2D& B) { return (A.X - O.X) * (B.Y - O.Y) - (A.Y - O.Y) * (B.X - O.X); };
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const int32 Start = Hull.Num();
			for (int32 K = 0; K < Feet.Num(); ++K)
			{
				const FVector2D& Q = Pass == 0 ? Feet[K] : Feet[Feet.Num() - 1 - K];
				while (Hull.Num() >= Start + 2 && Cross2(Hull[Hull.Num() - 2], Hull.Last(), Q) <= 0.0)
				{
					Hull.Pop();
				}
				Hull.Add(Q);
			}
			Hull.Pop();
		}
		const FVector2D C2(Cm);
		const double Margin = BRCoverage::Num(TEXT("structures.tipMarginCm"), 2.0);
		bool bInside = Hull.Num() >= 3;
		for (int32 K = 0; K < Hull.Num() && bInside; ++K)
		{
			const FVector2D A = Hull[K], B = Hull[(K + 1) % Hull.Num()];
			bInside = Cross2(A, B, C2) / FMath::Max(1e-6, (B - A).Size()) >= Margin;
		}
		if (bInside)
		{
			UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': %d of %d legs cut, the centre of mass stays over the intact feet: it stands"), *St.Id, *St.Group, NCut,
			       Posts.Num());
			return;
		}
		// nearest hull edge (or the segment / point the intact feet make) to the centre of mass
		FVector2D Ha = Hull.Num() > 0 ? Hull[0] : FVector2D(Posts[0].Base), Hb = Ha;
		double Best = TNumericLimits<double>::Max();
		for (int32 K = 0; K < Hull.Num(); ++K)
		{
			const FVector2D A = Hull[K], B = Hull[(K + 1) % Hull.Num()];
			const FVector2D Ab = B - A;
			const double T = Ab.SizeSquared() > 1e-6 ? FMath::Clamp(FVector2D::DotProduct(C2 - A, Ab) / Ab.SizeSquared(), 0.0, 1.0) : 0.0;
			const double D = FVector2D::Distance(A + Ab * T, C2);
			if (D < Best)
			{
				Best = D;
				Ha = A;
				Hb = B;
			}
		}
		const FVector2D Ed = (Hb - Ha).GetSafeNormal();
		const FVector2D Ab2 = Hb - Ha;
		const double Tp = Ab2.SizeSquared() > 1e-6 ? FMath::Clamp(FVector2D::DotProduct(C2 - Ha, Ab2) / Ab2.SizeSquared(), 0.0, 1.0) : 0.0;
		const FVector2D Pp = Ha + Ab2 * Tp;
		Hp = FVector(Pp.X, Pp.Y, Fz);
		Ax = Ed.IsNearlyZero() ? FVector::CrossProduct(FVector::UpVector, FVector(C2 - Pp, 0.0)).GetSafeNormal() : FVector(Ed, 0.0);
		Mode = EMode::Hinge;
		SagDeg = 0.0;
		Why = FString::Printf(TEXT("%d of %d legs cut: the centre of mass (%.0f kg) is %.0f cm outside the intact feet"), NCut, Posts.Num(), Mass, Best);
	}
	// split every cut leg at its cut: the stub stays standing, the rest of its member goes with what falls
	TSet<int32> IslandSet;
	for (int32 Mi = 0; Mi < St.Members.Num(); ++Mi)
	{
		const FCovMember& M = St.Members[Mi];
		if (!M.Snap.IsValid() || M.bGone)
		{
			continue;
		}
		bool bCut = false;
		for (const BRCoverage::FLeg& Lg : M.Legs)
		{
			bCut |= Lg.CutK != INDEX_NONE;
		}
		if (M.Anchor == 0 || bCut || (bFrame && M.Legs.Num() >= 2))
		{
			IslandSet.Add(Mi);
		}
	}
	int32 NStubs = 0;
	for (const int32 Mi : IslandSet)
	{
		FCovMember& M = St.Members[Mi];
		if (!M.Mesh.IsValid())
		{
			continue;
		}
		bool bChanged = false;
		for (BRCoverage::FLeg& Lg : M.Legs)
		{
			if (Lg.CutK == INDEX_NONE || Lg.bSplit)
			{
				continue;
			}
			FDynamicMesh3& Mesh = *M.Mesh;
			const FBox Bx = Lg.Box.ExpandBy(1.0);
			TArray<int32> Tris;
			for (const int32 T : Mesh.TriangleIndicesItr())
			{
				FVector3d Ta, Tb, Tc;
				Mesh.GetTriVertices(T, Ta, Tb, Tc);
				if (Bx.IsInsideOrOn(FVector((Ta + Tb + Tc) / 3.0)))
				{
					Tris.Add(T);
				}
			}
			if (Tris.Num() == 0)
			{
				UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s: %s cut leg has no triangles in its box: no stub"), *St.Id, *M.Name);
				continue;
			}
			FDynamicSubmesh3 Sub(&Mesh, Tris, static_cast<int>(UE::Geometry::EMeshComponents::All), true);
			FDynamicMesh3 Stub = MoveTemp(Sub.GetSubmesh());
			FVector3d P0 = FVector3d(Lg.Box.GetCenter());
			P0[Lg.Axis] = (Lg.Lo + (Lg.CutK + 0.5) * Lg.St) * Lg.Sg;
			FVector3d Nl = FVector3d::Zero();
			Nl[Lg.Axis] = Lg.Sg;
			BRMeshOps::FResult R = BRMeshOps::SplitAtPlane(Stub, BRMeshOps::ResolveParams(M.Arch, M.MatId), P0, Nl, M.InteriorId, 31 + Mi);
			if (R.Pieces.Num() == 0 || Stub.TriangleCount() == 0)
			{
				UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s: %s leg split at %.0f cm failed (%d tris, %d pieces, stub %d tris)"), *St.Id, *M.Name, (Lg.CutK + 0.5) * Lg.St,
				       Tris.Num(), R.Pieces.Num(), Stub.TriangleCount());
				continue;
			}
			for (const int32 T : Tris)
			{
				Mesh.RemoveTriangle(T, true, false);
			}
			{
				FDynamicMeshEditor Ed(&Mesh);
				for (const FDynamicMesh3& Up : R.Pieces)
				{
					FMeshIndexMappings Map;
					Ed.AppendMesh(&Up, Map);
				}
			}
			Lg.bSplit = true;
			bChanged = true;
			// the stub: a static piece of the member where it stood
			UObject* Outer = GetHost();
			UDynamicMeshComponent* Cs = NewObject<UDynamicMeshComponent>(Outer, MakeUniqueObjectName(Outer, UDynamicMeshComponent::StaticClass(), FName(TEXT("CovStub"))), RF_Transient);
			Cs->SetMobility(EComponentMobility::Movable);
			TArray<UMaterialInterface*> Mats;
			for (const TWeakObjectPtr<UMaterialInterface>& Mt : M.Materials)
			{
				Mats.Add(Mt.Get());
			}
			if (Mats.IsValidIndex(M.InteriorId) && !Mats[M.InteriorId])
			{
				Mats[M.InteriorId] = BRDamageSurface::InteriorMaterial(BRData::ResolveMaterial(M.MatId, M.Arch), Cs);
			}
			const FKAggregateGeom Hs = CovMemberHull(Stub);
			Cs->bDeferCollisionUpdates = true;
			Cs->bEnableComplexCollision = false;
			Cs->CollisionType = CTF_UseSimpleAsComplex;
			Cs->SetMesh(MoveTemp(Stub));
			Cs->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
			Cs->ConfigureMaterialSet(Mats);
			Cs->SetSimpleCollisionShapes(Hs, false);
			Cs->SetCollisionProfileName(TEXT("BlockAll"));
			Cs->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
			Cs->SetWorldTransform(M.Frame);
			Cs->bDeferCollisionUpdates = false;
			Cs->UpdateCollision(false);
			UBRDestructionSubsystem::SetupDrawPath(Cs, false);
			Cs->RegisterComponent();
			if (AActor* H = GetHost())
			{
				H->AddInstanceComponent(Cs);
			}
			Owned.Add(Cs);
			++NStubs;
		}
		if (bChanged)
		{
			M.Snap = CovMakeSnap(*M.Mesh);
			M.Hull = CovMemberHull(*M.Mesh);
			if (UDynamicMeshComponent* C = EnsureMemberComp(Si, Mi))
			{
				*C->GetMesh() = *M.Mesh;
				C->NotifyMeshUpdated();
				C->SetSimpleCollisionShapes(M.Hull, true);
			}
		}
	}
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	auto ReleaseMember = [&](int32 Mi, const FVector& Vel)
	{
		FCovMember& M = St.Members[Mi];
		if (!D || !M.Mesh.IsValid() || M.bGone || M.Mesh->TriangleCount() == 0)
		{
			return;
		}
		const FBRMaterialDef& Def = BRData::ResolveMaterial(M.MatId, M.Arch);
		FBRFragmentDesc Fd;
		Fd.MatId = Def.Id;
		Fd.Arch = Def.Archetype;
		for (const TWeakObjectPtr<UMaterialInterface>& Mt : M.Materials)
		{
			Fd.Materials.Add(Mt.Get());
		}
		if (!Fd.Materials.IsValidIndex(M.InteriorId) || !Fd.Materials[M.InteriorId])
		{
			Fd.Materials.SetNum(M.InteriorId + 1);
			Fd.Materials[M.InteriorId] = BRDamageSurface::InteriorMaterial(Def, GetHost());
		}
		Fd.InteriorSlot = M.InteriorId;
		Fd.MassKg = static_cast<float>(FMath::Max(0.5, M.MassKg));
		Fd.bShell = M.WallCm > 0.0;
		Fd.WallCm = static_cast<float>(M.WallCm);
		FDynamicMesh3 Whole = *M.Mesh;
		D->SpawnFragment(MoveTemp(Whole), M.Frame, Vel, FVector::ZeroVector, Fd, true);
		M.bGone = true;
		if (UDynamicMeshComponent* C = M.Comp.Get())
		{
			StructCompIndex.Remove(FObjectKey(C));
			C->DestroyComponent();
		}
		if (UStaticMeshComponent* S = M.Source.Get())
		{
			S->SetVisibility(false);
			S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
	};
	if (Mode == EMode::Release)
	{
		// nothing left to hinge on: what the cut supports carried falls free as ONE body (a sign board is bolted to its
		// post: they go together), breakable again (CORE fragment)
		FDynamicMesh3 All;
		bool bFirst = true;
		FTransform Fr0;
		TArray<UMaterialInterface*> Mats;
		double Kg = 0.0;
		int32 Interior = 0, N = 0;
		EBRDestMat Arch = EBRDestMat::Wood;
		FName MatId;
		for (const int32 Mi : IslandSet)
		{
			FCovMember& M = St.Members[Mi];
			if (M.bGone || !M.Mesh.IsValid() || M.Mesh->TriangleCount() == 0)
			{
				continue;
			}
			FDynamicMesh3 Cp = *M.Mesh;
			if (bFirst)
			{
				Fr0 = M.Frame;
				Interior = M.InteriorId;
				Arch = M.Arch;
				MatId = M.MatId;
			}
			else
			{
				MeshTransforms::ApplyTransform(Cp, FTransformSRT3d(M.Frame * Fr0.Inverse()), true);
			}
			const int32 Off = Mats.Num();
			for (const TWeakObjectPtr<UMaterialInterface>& Mt : M.Materials)
			{
				Mats.Add(Mt.Get());
			}
			if (Off > 0 && Cp.HasAttributes() && Cp.Attributes()->HasMaterialID())
			{
				FDynamicMeshMaterialAttribute* Ma = Cp.Attributes()->GetMaterialID();
				for (const int32 T : Cp.TriangleIndicesItr())
				{
					Ma->SetValue(T, Ma->GetValue(T) + Off);
				}
			}
			if (bFirst)
			{
				All = MoveTemp(Cp);
				bFirst = false;
			}
			else
			{
				FDynamicMeshEditor Ed(&All);
				FMeshIndexMappings Map;
				Ed.AppendMesh(&Cp, Map);
			}
			Kg += FMath::Max(0.5, M.MassKg);
			++N;
			M.bGone = true;
			if (UDynamicMeshComponent* C = M.Comp.Get())
			{
				StructCompIndex.Remove(FObjectKey(C));
				C->DestroyComponent();
			}
			if (UStaticMeshComponent* S = M.Source.Get())
			{
				S->SetVisibility(false);
				S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
		}
		if (D && N > 0 && All.TriangleCount() > 0)
		{
			const FBRMaterialDef& Def = BRData::ResolveMaterial(MatId, Arch);
			FBRFragmentDesc Fd;
			Fd.MatId = Def.Id;
			Fd.Arch = Def.Archetype;
			Fd.Materials = Mats;
			if (!Fd.Materials.IsValidIndex(Interior) || !Fd.Materials[Interior])
			{
				Fd.Materials.SetNum(FMath::Max(Fd.Materials.Num(), Interior + 1));
				Fd.Materials[Interior] = BRDamageSurface::InteriorMaterial(Def, GetHost());
			}
			Fd.InteriorSlot = Interior;
			Fd.MassKg = static_cast<float>(Kg);
			D->SpawnFragment(MoveTemp(All), Fr0, FVector(0, 0, -10.0), FVector::ZeroVector, Fd, true);
		}
		St.Collapse = 3;
		St.Queue.Reset();
		UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': %s -> %d part(s) fall free as one %.0f kg body (%d stub(s) stay)"), *St.Id, *St.Group, *Why, N, Kg, NStubs);
		return;
	}
	// hinge: posts left standing in a failed line are torn out by the roof coming down
	for (const int32 K : TearOut)
	{
		if (!IslandSet.Contains(Posts[K].Mi))
		{
			ReleaseMember(Posts[K].Mi, FVector(Ep - Hp).GetSafeNormal2D() * 120.0 + FVector(0, 0, -50.0));
		}
	}
	if (FQuat(Ax, 0.1).RotateVector(Ep - Hp).Z > (Ep - Hp).Z)
	{
		Ax = -Ax;   // positive rotation must lower the failed side
	}
	St.IslandComps.Reset();
	St.IslandT0.Reset();
	St.IslandMembers.Reset();
	double Mass = 0.0, Ik = 0.0;
	FVector Mom = FVector::ZeroVector;
	for (const int32 Mi : IslandSet)
	{
		FCovMember& M = St.Members[Mi];
		if (M.bGone || !M.Snap.IsValid())
		{
			continue;
		}
		UDynamicMeshComponent* C = EnsureMemberComp(Si, Mi);
		if (!C)
		{
			continue;
		}
		const FBox Wb = M.Snap->Bounds.TransformBy(M.Frame);
		const double Kg = FMath::Max(1.0, M.MassKg);
		St.IslandComps.Add(C);
		St.IslandT0.Add(C->GetComponentTransform());
		St.IslandMembers.Add(Mi);
		const FVector Cc = Wb.GetCenter();
		Mass += Kg;
		Mom += Cc * Kg;
		const FVector Rr = (Cc - Hp) - Ax * FVector::DotProduct(Cc - Hp, Ax);
		Ik += Kg * (Rr.SizeSquared() + Wb.GetSize().SizeSquared() / 12.0) * 1e-4;   // kg m^2
	}
	if (Mass <= 0.0 || St.IslandComps.Num() == 0)
	{
		return;
	}
	St.HingeP = Hp;
	St.HingeAx = Ax;
	St.IslandM = Mass;
	St.IslandI = FMath::Max(1.0, Ik);
	St.IslandCoM0 = Mom / Mass;
	St.Edge0 = Ep;
	St.GroundZ = Gz;
	St.SagRad = FMath::DegreesToRadians(SagDeg);
	St.SagS = SagDeg > 0.0 ? FMath::Max(0.1, BRCoverage::Num(TEXT("structures.sagS"), 1.5)) : 0.01;
	St.ThetaStop = FMath::DegreesToRadians(80.0);
	for (double Th = 0.0; Th < FMath::DegreesToRadians(80.0); Th += 0.005)
	{
		if (Hp.Z + FQuat(Ax, Th).RotateVector(Ep - Hp).Z <= Gz + BRCoverage::Num(TEXT("structures.restCm"), 5.0))
		{
			St.ThetaStop = Th;
			break;
		}
	}
	St.Collapse = 1;
	St.CollT = FPlatformTime::Seconds();
	St.Theta = 0.0;
	St.Omega = 0.0;
	St.Queue.Reset();
	UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': %s -> %d bodies (%.0f kg, I %.0f kg m2) %s over the hinge to %.0f deg (%d stub(s) stay)"), *St.Id, *St.Group, *Why,
	       St.IslandComps.Num(), Mass, St.IslandI, SagDeg > 0.0 ? TEXT("sag, then come down") : TEXT("tip"), FMath::RadiansToDegrees(St.ThetaStop), NStubs);
}

void UBRCoverageSubsystem::TickStructCollapse(int32 Si, double Dt)
{
	FCovStruct& St = *Structures[Si];
	if (St.Collapse == 0 || St.Collapse == 3)
	{
		return;
	}
	const double T = FPlatformTime::Seconds() - St.CollT;
	if (St.Collapse == 1)
	{
		// the connections over the hinge line yield first: a slow, growing sag
		St.Theta = St.SagRad * FMath::Square(FMath::Min(1.0, T / St.SagS));
		if (T >= St.SagS)
		{
			St.Collapse = 2;
			// (a frame balanced on the support edge needs the slightest disturbance to start tipping)
			St.Omega = FMath::Max(2.0 * St.SagRad / St.SagS, 0.05);
			UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': sagged %.1f deg -> the hinge gives, the roof comes down"), *St.Id, *St.Group, FMath::RadiansToDegrees(St.Theta));
		}
	}
	else
	{
		// rigid rotation about the hinge under gravity: I theta'' = -M g dz_cm / dtheta
		const double E = 0.01;
		const double Z1 = FQuat(St.HingeAx, St.Theta + E).RotateVector(St.IslandCoM0 - St.HingeP).Z;
		const double Z0 = FQuat(St.HingeAx, St.Theta - E).RotateVector(St.IslandCoM0 - St.HingeP).Z;
		const double Alpha = -St.IslandM * 9.81 * ((Z1 - Z0) / (2.0 * E) * 0.01) / St.IslandI;
		St.Omega = FMath::Max(0.0, St.Omega + Alpha * Dt);
		St.Theta += St.Omega * Dt;
		if (St.Theta >= St.ThetaStop)
		{
			St.Theta = St.ThetaStop;
			St.Collapse = 3;
			const FVector Ed = St.HingeP + FQuat(St.HingeAx, St.Theta).RotateVector(St.Edge0 - St.HingeP);
			if (UWorld* World = GetWorld())
			{
				for (int32 K = -2; K <= 2; ++K)
				{
					BRDestFx::Break(World, EBRDestMat::SheetMetal, Ed + St.HingeAx * (K * 300.0), 180.f, NAME_None);
				}
			}
			UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s '%s': roof down at %.0f deg after %.1f s (edge speed %.1f m/s)"), *St.Id, *St.Group, FMath::RadiansToDegrees(St.Theta), T,
			       St.Omega * (St.Edge0 - St.HingeP).Size() * 0.01);
		}
	}
	const FQuat R(St.HingeAx, St.Theta);
	for (int32 K = 0; K < St.IslandComps.Num(); ++K)
	{
		UPrimitiveComponent* C = St.IslandComps[K].Get();
		if (!C)
		{
			continue;
		}
		const FTransform& T0 = St.IslandT0[K];
		const FTransform Tn(R * T0.GetRotation(), St.HingeP + R.RotateVector(T0.GetLocation() - St.HingeP), T0.GetScale3D());
		C->SetWorldTransform(Tn, false, nullptr, ETeleportType::TeleportPhysics);
		if (St.Members.IsValidIndex(St.IslandMembers[K]) && St.IslandMembers[K] != INDEX_NONE)
		{
			St.Members[St.IslandMembers[K]].Frame = FTransform(Tn.GetRotation(), Tn.GetLocation());
		}
	}
}

static FAutoConsoleCommandWithWorldAndArgs GBrCovStruct(TEXT("br.cov.Struct"), TEXT("Logs the coverage structures (assemblies), their members and graphs."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			UE_LOG(LogBRCovStruct, Display, TEXT("%s"), *S->DescribeStructures());
		}
	}));

FString UBRCoverageSubsystem::DescribeStructures() const
{
	FString S;
	for (const TSharedPtr<FCovStruct>& St : Structures)
	{
		S += FString::Printf(TEXT("structure %s '%s': %d members, hits %d, graph %s\n"), *St->Id, *St->Group, St->Members.Num(), St->Hits,
		                     St->G.IsValid() ? *BRStress::Describe(*St->G) : TEXT("(not built)"));
		for (const FCovMember& M : St->Members)
		{
			const FVector L = M.Frame.GetLocation();
			S += FString::Printf(TEXT("   %s [%s wall %.2f anchor %d] at (%.0f %.0f %.0f)%s%s\n"), *M.Name, *M.MatId.ToString(), M.WallCm, M.Anchor, L.X, L.Y, L.Z,
			                     M.Comp.IsValid() ? TEXT(" converted") : TEXT(""), M.bGone ? TEXT(" GONE") : TEXT(""));
		}
	}
	return S;
}

bool UBRCoverageSubsystem::FindMember(const FString& Id, const FString& Filter, FBox& OutWorldBox) const
{
	for (const TSharedPtr<FCovStruct>& St : Structures)
	{
		if (!Id.IsEmpty() && St->Id != Id)
		{
			continue;
		}
		for (const FCovMember& M : St->Members)
		{
			if (M.bGone || !M.Name.ToLower().Contains(Filter.ToLower()))
			{
				continue;
			}
			if (const UPrimitiveComponent* C = M.Comp.IsValid() ? static_cast<const UPrimitiveComponent*>(M.Comp.Get()) : static_cast<const UPrimitiveComponent*>(M.Source.Get()))
			{
				OutWorldBox = M.Snap.IsValid() ? M.Snap->Bounds.TransformBy(M.Frame) : C->Bounds.GetBox();
				return true;
			}
		}
	}
	return false;
}

bool UBRCoverageSubsystem::FindLegs(const FString& Id, const FString& Filter, TArray<FVector>& OutFoot, TArray<FVector>& OutTop, TArray<float>& OutWidth,
                                     TArray<int32>& OutSide, FVector& OutAcross) const
{
	for (const TSharedPtr<FCovStruct>& St : Structures)
	{
		if (!Id.IsEmpty() && St->Id != Id)
		{
			continue;
		}
		for (const FCovMember& M : St->Members)
		{
			if (M.bGone || M.Legs.Num() == 0 || !M.Name.ToLower().Contains(Filter.ToLower()))
			{
				continue;
			}
			struct FL
			{
				FVector Foot, Top;
				float W;
			};
			TArray<FL> Ls;
			FVector2D C0(0, 0);
			for (const BRCoverage::FLeg& Lg : M.Legs)
			{
				FVector3d Lo = FVector3d(Lg.Box.GetCenter()), Hi = Lo;
				Lo[Lg.Axis] = Lg.Lo * Lg.Sg;
				Hi[Lg.Axis] = (Lg.Lo + Lg.Height) * Lg.Sg;
				const FVector E = Lg.Box.GetSize();
				Ls.Add({M.Frame.TransformPosition(FVector(Lo)), M.Frame.TransformPosition(FVector(Hi)), static_cast<float>(FMath::Max(E[(Lg.Axis + 1) % 3], E[(Lg.Axis + 2) % 3]))});
				C0 += FVector2D(Ls.Last().Foot);
			}
			C0 /= Ls.Num();
			// the structure's long axis: the whole member's plan extent
			const FBox Wb = M.Snap.IsValid() ? M.Snap->Bounds.TransformBy(M.Frame) : FBox(ForceInit);
			const FVector Ld = Wb.GetSize().X >= Wb.GetSize().Y ? FVector(1, 0, 0) : FVector(0, 1, 0);
			OutAcross = FVector(-Ld.Y, Ld.X, 0.0);
			const FVector Across = OutAcross;
			Ls.Sort([&](const FL& A, const FL& B)
			{
				const double Sa = FVector::DotProduct(A.Foot - FVector(C0, 0.0), Across), Sb = FVector::DotProduct(B.Foot - FVector(C0, 0.0), Across);
				if (FMath::Abs(Sa - Sb) > 20.0)
				{
					return Sa < Sb;
				}
				return FVector::DotProduct(A.Foot, Ld) < FVector::DotProduct(B.Foot, Ld);
			});
			for (const FL& L : Ls)
			{
				OutFoot.Add(L.Foot);
				OutTop.Add(L.Top);
				OutWidth.Add(L.W);
				OutSide.Add(FVector::DotProduct(L.Foot - FVector(C0, 0.0), Across) < -10.0 ? -1 : (FVector::DotProduct(L.Foot - FVector(C0, 0.0), Across) > 10.0 ? 1 : 0));
			}
			return true;
		}
	}
	return false;
}

// br.cov.FireLeg <gun> <structureId> <memberFilter> <side -1|0|1|all> <k> <heightCm> [lateralCm] [distM]: shoots the k-th leg
// of that side (offset across the structure's long axis), horizontally from outside that side, heightCm above its foot
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireLeg(TEXT("br.cov.FireLeg"), TEXT("br.cov.FireLeg <gun> <structureId> <memberFilter> <side -1|0|1|all> <k> <heightCm> [lateralCm] [distM]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 6)
		{
			return;
		}
		TArray<FVector> Foot, Top;
		TArray<float> Wd;
		TArray<int32> Side;
		FVector Across;
		if (!S->FindLegs(A[1], A[2], Foot, Top, Wd, Side, Across))
		{
			UE_LOG(LogBRCovStruct, Warning, TEXT("BRCOVTEST no legs %s/%s"), *A[1], *A[2]);
			return;
		}
		TArray<int32> Pick;
		for (int32 K = 0; K < Foot.Num(); ++K)
		{
			if (A[3] == TEXT("all") || Side[K] == FCString::Atoi(*A[3]))
			{
				Pick.Add(K);
			}
		}
		if (Pick.Num() == 0)
		{
			return;
		}
		const int32 L = Pick[FMath::Clamp(FCString::Atoi(*A[4]), 0, Pick.Num() - 1)];
		const double H = FCString::Atod(*A[5]);
		const double Lat = A.Num() > 6 ? FCString::Atod(*A[6]) : 0.0;
		const double Dist = (A.Num() > 7 ? FCString::Atod(*A[7]) : 6.0) * 100.0;
		const FVector Up = (Top[L] - Foot[L]).GetSafeNormal();
		FVector Out = Side[L] != 0 ? Across * Side[L] : Across;
		if (A.Num() > 8 && A[8] == TEXT("row"))
		{
			// along the row of legs of that side (from beyond its end leg): one bullet passes every leg of the row
			const FVector Ld(Across.Y, -Across.X, 0.0);
			double Mean = 0.0;
			for (const int32 K : Pick)
			{
				Mean += FVector::DotProduct(Foot[K], Ld) / Pick.Num();
			}
			Out = FVector::DotProduct(Foot[L], Ld) <= Mean ? -Ld : Ld;
		}
		const FVector Lat3 = FVector::CrossProduct(Up, Out).GetSafeNormal();
		const FVector T = Foot[L] + Up * H + Lat3 * Lat;
		const FVector F = T + Out * Dist;
		const FString Cmd = FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], F.X, F.Y, F.Z, T.X, T.Y, T.Z);
		UE_LOG(LogBRCovStruct, Log, TEXT("BRCOVTEST leg %d of %d (side %d, width %.1f cm): %s"), L, Foot.Num(), Side[L], Wd[L], *Cmd);
		if (GEngine)
		{
			GEngine->Exec(W, *Cmd);
		}
	}));

bool UBRCoverageSubsystem::HandleBlast(UPrimitiveComponent* C, int32 Instance, const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS)
{
	if (!C)
	{
		return false;
	}
	int32 Si = INDEX_NONE, Mi = INDEX_NONE;
	if (const int32* Own = StructCompIndex.Find(FObjectKey(C)))
	{
		Si = *Own >> 16;
		Mi = *Own & 0xffff;
	}
	else if (!IsStructMember(C, &Si, &Mi))
	{
		// trees / cards / felled pieces: the blast's FX and throw are enough here (branch stripping by blast: future)
		return TreeCompIndex.Contains(FObjectKey(C)) || Cards.Contains(FObjectKey(C));
	}
	FCovStruct& St = *Structures[Si];
	FCovMember& M = St.Members[Mi];
	if (!M.Snap.IsValid() || M.bGone)
	{
		return true;
	}
	// the member's exposed face takes impulse I x A (reflected ~2x) toward away from the charge: a load into the graph
	const FBox Wb = M.Snap->Bounds.TransformBy(M.Frame);
	const FVector Ctr = Wb.GetCenter();
	const FVector Dir = (Ctr - PosCm).GetSafeNormal();
	const FVector E = Wb.GetExtent() * 2.0;
	const double AreaM2 = FMath::Max3(E.X * E.Y, E.Y * E.Z, E.X * E.Z) * 1e-4;
	const double J = 2.0 * ImpulsePaS * AreaM2;   // N s
	FCovStructWork W;
	W.Member = Mi;
	W.bGeom = false;
	const FTransform F0 = St.Members[0].Frame;
	W.PosMain = F0.InverseTransformPosition(Ctr);
	W.DirMain = F0.InverseTransformVectorNoScale(Dir);
	W.ImpulseMain = W.DirMain * J;
	St.Queue.Add(W);
	LaunchStructJob(Si, false);
	UE_LOG(LogBRCovStruct, Log, TEXT("BRCOV structure %s: blast %.2f kg at %.1f m loads %s with %.0f N s (%.0f kPa)"), *St.Id, TntKg, FVector::Dist(PosCm, Ctr) / 100.0, *M.Name, J,
	       OverpressureKPa);
	return true;
}
#endif   // BRCOV_WIP
