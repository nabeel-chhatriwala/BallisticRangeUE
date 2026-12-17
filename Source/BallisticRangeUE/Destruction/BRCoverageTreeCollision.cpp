// COVERAGE (memory pass, 2026-11-28): level trees without a physics body per instance.
//
// Range_Veg's LOD0 tree bands (conifer / broadleaf / shrub: 202,602 instances) gave the game 202,602 of its ~209k
// physics bodies (an FBodyInstance + a Chaos particle + its acceleration-structure entry and shape data each; QA's LLM
// breakdown: Physics 1.34 GB + Chaos ~0.9 GB). Only 2,682 of those trees stand within 500 m of the range (veg.json), and
// nothing touches a tree 3 km away except a bullet. So:
//   - bullets, every distance: a 2D grid of the tree instances (centre + radius) answers each bullet segment
//     (TraceSegment, CORE hook T1) on the tree MODEL's bark (cards pass: the leaves never stopped a bullet), the model
//     HandleTreeHit cuts; the hit carries the source ISM + instance, as the old physics hit did;
//   - everything else (the pawn, falling pieces / debris, brass, the viewmodel's sun / sky probes, focus, echo, blast and
//     shrapnel traces, ...): REAL instance bodies, the source ISM's own collision (same mesh body setup, object type and
//     channel responses), on hidden ISMs owned by the same Veg_ actor, for every standing tree within
//     trees.nearBodies.playerRadiusM of the player, impactRadiusM of fresh bullet impacts and around falling tree pieces.
//     Bullets look past those bodies (CORE T1: OwnsComponent) and take the bark hit.
// A species' source bodies are released only once its bark model is ready (Nanite species ~25 s after load), so a bullet
// never passes a tree. trees.instanceCollision = "bodies" keeps the old per-instance bodies. The content apply script
// (ue_scripts/coverage_mem/apply_tree_nocollision.py) stops the source bodies being created at load at all.
#include "Destruction/BRCoverageImpl.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/LowLevelMemTracker.h"
#include "Kismet/GameplayStatics.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCovTreeCol, Log, All);

namespace BRCoverage
{
const FName TreeBodiesTag(TEXT("BRCovTreeBodies"));
}

namespace
{
double CovTcNum(const TCHAR* Key, double Def)
{
	return BRCoverage::Num(*FString::Printf(TEXT("trees.nearBodies.%s"), Key), Def);
}

FIntPoint CovTcCell(double X, double Y, double C)
{
	return FIntPoint(FMath::FloorToInt32(X / C), FMath::FloorToInt32(Y / C));
}
}

bool UBRCoverageSubsystem::IsTreeBand0(const UInstancedStaticMeshComponent* I) const
{
	// the band that holds every tree of a species at full detail (cull start 0); its LOD1 / LOD2 siblings never collided.
	// Grass / flower / ground-cover bands and VEG2's understory shrubs (VegU_, same SM_BR_shrub meshes) also start at 0,
	// classify as foliage and never collided: a tree band is one that collides (the level as built), one indexed here, or
	// one the content script switched off -- it tags them BRCovTreeBodies (names would also catch the understory)
	if (!I || !I->GetStaticMesh() || I->GetInstanceCount() == 0 || I->InstanceStartCullDistance != 0 || NearCompIndex.Contains(FObjectKey(I)))
	{
		return false;
	}
	if (TreeBand0Set.Contains(FObjectKey(I)))
	{
		return true;
	}
	if (!IsTreeComponent(I))
	{
		return false;
	}
	if (I->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
	{
		return true;
	}
	return I->ComponentHasTag(BRCoverage::TreeBodiesTag);
}

bool UBRCoverageSubsystem::TreeModelReady(int32 Ci) const
{
	const UInstancedStaticMeshComponent* I = TreeInstComps.IsValidIndex(Ci) ? TreeInstComps[Ci].Get() : nullptr;
	if (!I)
	{
		return false;
	}
	const TSharedPtr<BRCoverage::FTreeModel, ESPMode::ThreadSafe>* Mm = Models.Find(I->GetStaticMesh());
	return Mm && Mm->IsValid() && (*Mm)->bDone && (*Mm)->bOk && (*Mm)->Tree.IsValid();
}

bool UBRCoverageSubsystem::TreeInstStanding(int32 Id) const
{
	// a converted / felled / restored-away tree has its own components; the level instance is no longer the tree
	const BRCoverage::FTreeInst& Ti = TreeInst[Id];
	const UInstancedStaticMeshComponent* I = TreeInstComps.IsValidIndex(Ti.Comp) ? TreeInstComps[Ti.Comp].Get() : nullptr;
	if (!I)
	{
		return false;
	}
	if (const int32* Rec = TreeIndex.Find(TPair<FObjectKey, int32>(FObjectKey(I), Ti.Instance)))
	{
		if (Trees.IsValidIndex(*Rec) && Trees[*Rec].IsValid() && (Trees[*Rec]->bConverted || Trees[*Rec]->bDead))
		{
			return false;
		}
	}
	return true;
}

void UBRCoverageSubsystem::BuildTreeInstanceIndex()
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	TreeInst.Reset();
	TreeInstComps.Reset();
	TreeInstCompIndex.Reset();
	TreeIdOfInstance.Reset();
	TreeGrid.Reset();
	TreeBand0Set.Reset();
	CompBodiless.Reset();
	TreeCompReleased.Reset();
	CompResponses.Reset();
	CompObjType.Reset();
	CompEnabled.Reset();
	TreeCellCm = CovTcNum(TEXT("instanceCellCm"), 2000.0);
	const FString Mode = BRCoverage::Str(TEXT("trees.instanceCollision"), TEXT("nearBodies"));
	const bool bNear = Mode == TEXT("nearBodies") || Mode == TEXT("proxies");
	int32 NComps = 0, NPre = 0;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (UInstancedStaticMeshComponent* I : Isms)
		{
			if (!IsTreeBand0(I))
			{
				continue;
			}
			UStaticMesh* M = I->GetStaticMesh();
			const FBoxSphereBounds Mb = M->GetBounds();
			const int32 Ci = TreeInstComps.Add(I);
			TreeInstCompIndex.Add(FObjectKey(I), Ci);
			TreeBand0Set.Add(FObjectKey(I));
			// how the instances block: kept by SetCollisionEnabled(NoCollision) (content script / runtime switch), so the near
			// bodies copy object type + channel responses from the source even when it no longer collides
			CompResponses.Add(I->GetCollisionResponseToChannels());
			CompObjType.Add(I->GetCollisionObjectType());
			const bool bColl = I->GetCollisionEnabled() != ECollisionEnabled::NoCollision;
			CompEnabled.Add(bColl ? I->GetCollisionEnabled() : ECollisionEnabled::QueryAndPhysics);
			CompBodiless.Add(bNear && !bColl ? 1 : 0);   // already bodiless in content: near bodies from the first update
			TreeCompReleased.Add(0);
			NPre += bNear && !bColl ? 1 : 0;
			TArray<int32>& IdOf = TreeIdOfInstance.AddDefaulted_GetRef();
			IdOf.Init(INDEX_NONE, I->GetInstanceCount());
			++NComps;
			for (int32 K = 0; K < I->GetInstanceCount(); ++K)
			{
				FTransform Xf;
				if (!I->GetInstanceTransform(K, Xf, true) || Xf.GetScale3D().GetAbsMax() < 0.01)
				{
					continue;
				}
				BRCoverage::FTreeInst Ti;
				Ti.Comp = Ci;
				Ti.Instance = K;
				Ti.Center = FVector3f(Xf.TransformPosition(Mb.Origin));
				Ti.Radius = static_cast<float>(Mb.SphereRadius * Xf.GetScale3D().GetAbsMax());
				const int32 Id = TreeInst.Add(Ti);
				IdOf[K] = Id;
				const FIntPoint C0 = CovTcCell(Ti.Center.X - Ti.Radius, Ti.Center.Y - Ti.Radius, TreeCellCm);
				const FIntPoint C1 = CovTcCell(Ti.Center.X + Ti.Radius, Ti.Center.Y + Ti.Radius, TreeCellCm);
				for (int32 X = C0.X; X <= C1.X; ++X)
				{
					for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
					{
						TreeGrid.FindOrAdd(FIntPoint(X, Y)).Add(Id);
					}
				}
			}
		}
	}
	NearComps.SetNum(TreeInstComps.Num());
	NearIds.SetNum(TreeInstComps.Num());
	bTreeProxies = bNear;
	bNearDirty = true;
	UE_LOG(LogBRCovTreeCol, Log, TEXT("BRCOV tree instances: %d in %d band-0 ISMs, %d grid cells @%.0f m, %.1f ms | mode %s (%d ISMs already bodiless in content)"),
	       TreeInst.Num(), NComps, TreeGrid.Num(), TreeCellCm * 0.01, (FPlatformTime::Seconds() - T0) * 1000.0,
	       bNear ? TEXT("nearBodies: bullets on the model bark, bodies only near the player / impacts") : TEXT("bodies (per-instance, unchanged)"), NPre);
	if (bNear && NPre > 0)
	{
		UpdateNearBodies(true);   // the pawn must stand on / bump into the trees from the first frame
	}
}

bool UBRCoverageSubsystem::TraceTreeInstances(const FVector& From, const FVector& To, FHitResult& Out) const
{
	if (!bTreeProxies || TreeInst.Num() == 0)
	{
		return false;
	}
	const double T0 = FPlatformTime::Seconds();
	const FVector Seg = To - From;
	const double Len = Seg.Size();
	if (Len < 1e-3)
	{
		return false;
	}
	const FVector Dir = Seg / Len;
	// cells along the segment (2D DDA)
	TArray<int32, TInlineAllocator<64>> Cand;
	{
		const double C = TreeCellCm;
		FIntPoint Cell = CovTcCell(From.X, From.Y, C);
		const FIntPoint End = CovTcCell(To.X, To.Y, C);
		const int32 Sx = Dir.X > 0 ? 1 : -1, Sy = Dir.Y > 0 ? 1 : -1;
		const double Dtx = FMath::Abs(Dir.X) > 1e-9 ? C / FMath::Abs(Dir.X) : TNumericLimits<double>::Max();
		const double Dty = FMath::Abs(Dir.Y) > 1e-9 ? C / FMath::Abs(Dir.Y) : TNumericLimits<double>::Max();
		double Tx = FMath::Abs(Dir.X) > 1e-9 ? ((Sx > 0 ? (Cell.X + 1) * C : Cell.X * C) - From.X) / Dir.X : TNumericLimits<double>::Max();
		double Ty = FMath::Abs(Dir.Y) > 1e-9 ? ((Sy > 0 ? (Cell.Y + 1) * C : Cell.Y * C) - From.Y) / Dir.Y : TNumericLimits<double>::Max();
		for (int32 Guard = 0; Guard < 4096; ++Guard)
		{
			if (const TArray<int32>* L = TreeGrid.Find(Cell))
			{
				for (const int32 Id : *L)
				{
					Cand.AddUnique(Id);
				}
			}
			if (Cell == End)
			{
				break;
			}
			if (Tx < Ty)
			{
				if (Tx > Len)
				{
					break;
				}
				Cell.X += Sx;
				Tx += Dtx;
			}
			else
			{
				if (Ty > Len)
				{
					break;
				}
				Cell.Y += Sy;
				Ty += Dty;
			}
		}
	}
	double Best = TNumericLimits<double>::Max();
	bool bAny = false;
	for (const int32 Id : Cand)
	{
		const BRCoverage::FTreeInst& Ti = TreeInst[Id];
		// sphere vs segment
		const FVector Cv(Ti.Center);
		const double Tc = FMath::Clamp(FVector::DotProduct(Cv - From, Dir), 0.0, Len);
		if (FVector::DistSquared(From + Dir * Tc, Cv) > FMath::Square(Ti.Radius) || Tc - Ti.Radius > Best)
		{
			continue;
		}
		UInstancedStaticMeshComponent* I = TreeInstComps.IsValidIndex(Ti.Comp) ? TreeInstComps[Ti.Comp].Get() : nullptr;
		if (!I || !CompBodiless.IsValidIndex(Ti.Comp) || !CompBodiless[Ti.Comp] || I->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
		{
			continue;   // still on its instance bodies: the physics trace finds it
		}
		if (!TreeInstStanding(Id))
		{
			continue;   // converted / felled trees are traced on their own components (TraceTrees)
		}
		const TSharedPtr<BRCoverage::FTreeModel, ESPMode::ThreadSafe>* Mm = Models.Find(I->GetStaticMesh());
		if (!Mm || !Mm->IsValid() || !(*Mm)->bDone || !(*Mm)->bOk || !(*Mm)->Tree.IsValid())
		{
			continue;   // content-bodiless species whose model is still building: its near bodies take the hit (H1)
		}
		const BRCoverage::FTreeModel& M = **Mm;
		FTransform Xf;
		if (!I->GetInstanceTransform(Ti.Instance, Xf, true) || Xf.GetScale3D().GetAbsMax() < 0.01)
		{
			continue;
		}
		// the segment in the model's (unscaled) frame
		const FVector3d Om(Xf.InverseTransformPosition(From));
		const FVector3d Em(Xf.InverseTransformPosition(To));
		const FVector3d Dm = Em - Om;
		const double Lm = Dm.Length();
		if (Lm < 1e-6)
		{
			continue;
		}
		const FVector3d Dn = Dm / Lm;
		double Tm = 0.0;
		int32 Tid = INDEX_NONE;
		UE::Geometry::IMeshSpatial::FQueryOptions Q(Lm, [&M](int Tr) { return !M.IsCardTri(Tr); });
		if (!M.Tree->FindNearestHitTriangle(FRay3d(Om, Dn), Tm, Tid, Q) || Tid < 0 || Tm > Lm)
		{
			continue;
		}
		const FVector Hw = Xf.TransformPosition(FVector(Om + Dn * Tm));
		const double Dw = FVector::Dist(From, Hw);
		if (Dw >= Best)
		{
			continue;
		}
		Best = Dw;
		FVector N = Xf.TransformVector(FVector(BRCoverage::TriNormalOut(M.Mesh, Tid))).GetSafeNormal();
		if (FVector::DotProduct(N, Dir) > 0.0)
		{
			N = -N;
		}
		Out = FHitResult();
		Out.bBlockingHit = true;
		Out.Component = I;
		Out.HitObjectHandle = FActorInstanceHandle(I->GetOwner());
		Out.Item = Ti.Instance;
		Out.FaceIndex = INDEX_NONE;
		Out.ImpactPoint = Hw;
		Out.Location = Hw;
		Out.ImpactNormal = N;
		Out.Normal = N;
		Out.Distance = static_cast<float>(Dw);
		Out.Time = static_cast<float>(Dw / Len);
		Out.TraceStart = From;
		Out.TraceEnd = To;
		bAny = true;
	}
	TreeTraceN += 1;
	TreeTraceMs += (FPlatformTime::Seconds() - T0) * 1000.0;
	return bAny;
}

void UBRCoverageSubsystem::NoteTreeImpact(const FVector& P)
{
	// any bullet impact can throw debris (chunks, clutter, tree pieces) into the trees around it: bodies there for a while
	if (!bTreeProxies || TreeInst.Num() == 0)
	{
		return;
	}
	const double Merge = FMath::Square(CovTcNum(TEXT("impactMergeM"), 5.0) * 100.0);
	for (TPair<FVector, double>& E : TreeImpacts)
	{
		if (FVector::DistSquared(E.Key, P) < Merge)
		{
			E.Value = Now;
			return;
		}
	}
	TreeImpacts.Add(TPair<FVector, double>(P, Now));
	if (TreeImpacts.Num() > static_cast<int32>(CovTcNum(TEXT("impactMax"), 16)))
	{
		TreeImpacts.RemoveAt(0);
	}
	// inside the player's disk nothing changes; further out the impact's trees get bodies on the next update
	if (FVector2D::DistSquared(FVector2D(P), FVector2D(NearScanAt)) > FMath::Square(CovTcNum(TEXT("playerRadiusM"), 600.0) * 100.0 - CovTcNum(TEXT("impactRadiusM"), 30.0) * 100.0))
	{
		bNearDirty = true;
	}
}

UInstancedStaticMeshComponent* UBRCoverageSubsystem::EnsureNearComp(int32 Ci)
{
	if (!NearComps.IsValidIndex(Ci))
	{
		return nullptr;
	}
	if (NearComps[Ci])
	{
		return NearComps[Ci];
	}
	UInstancedStaticMeshComponent* Src = TreeInstComps[Ci].Get();
	AActor* Owner = Src ? Src->GetOwner() : nullptr;
	if (!Owner)
	{
		return nullptr;
	}
	// same actor (hits report the Veg_ actor as before), same mesh body setup / object type / responses; never rendered
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Owner, MakeUniqueObjectName(Owner, UInstancedStaticMeshComponent::StaticClass(), FName(*(Src->GetName() + TEXT("_CovBodies")))), RF_Transient);
	C->SetStaticMesh(Src->GetStaticMesh());
	C->SetMobility(Src->Mobility);
	C->SetRemoveSwap();
	C->SetVisibility(false);
	C->SetHiddenInGame(true);
	C->SetCastShadow(false);
	C->bCastHiddenShadow = false;
	C->bAffectDistanceFieldLighting = false;
	C->bAffectDynamicIndirectLighting = false;
	C->bVisibleInReflectionCaptures = false;
	C->bVisibleInRealTimeSkyCaptures = false;
	C->SetVisibleInRayTracing(false);
	C->bReceivesDecals = false;
	C->SetCanEverAffectNavigation(false);
	C->SetGenerateOverlapEvents(Src->GetGenerateOverlapEvents());
	C->SetCollisionObjectType(CompObjType[Ci]);
	C->SetCollisionResponseToChannels(CompResponses[Ci]);
	C->SetCollisionEnabled(CompEnabled[Ci]);
	C->SetWorldTransform(Src->GetComponentTransform());
	C->RegisterComponent();
	Owner->AddInstanceComponent(C);
	NearComps[Ci] = C;
	NearCompIndex.Add(FObjectKey(C), Ci);
	return C;
}

void UBRCoverageSubsystem::RemoveNearInstance(int32 Id)
{
	const int32* Ni = NearOfId.Find(Id);
	if (!Ni)
	{
		return;
	}
	const int32 Ci = TreeInst[Id].Comp, K = *Ni;
	NearOfId.Remove(Id);
	UInstancedStaticMeshComponent* C = NearComps.IsValidIndex(Ci) ? NearComps[Ci].Get() : nullptr;
	TArray<int32>& Ids = NearIds[Ci];
	if (!C || !Ids.IsValidIndex(K))
	{
		return;
	}
	// remove-at-swap (SetRemoveSwap): the last instance moves into K
	C->RemoveInstance(K);
	const int32 Last = Ids.Num() - 1;
	if (K != Last)
	{
		Ids[K] = Ids[Last];
		NearOfId.Add(Ids[K], K);
	}
	Ids.Pop(EAllowShrinking::No);
	++NearRemoves;
}

void UBRCoverageSubsystem::DropNearBody(const UInstancedStaticMeshComponent* Src, int32 Instance)
{
	const int32* Ci = Src ? TreeInstCompIndex.Find(FObjectKey(Src)) : nullptr;
	if (!Ci || !TreeIdOfInstance[*Ci].IsValidIndex(Instance))
	{
		return;
	}
	const int32 Id = TreeIdOfInstance[*Ci][Instance];
	if (Id != INDEX_NONE)
	{
		RemoveNearInstance(Id);
	}
}

bool UBRCoverageSubsystem::MapNearBodyHit(const FHitResult& Hit, FHitResult& Out) const
{
	// a hit on a near body (a system other than the bullets, or a bullet while the species' model builds) is a hit on the
	// level tree it stands for
	const int32* Ci = Hit.GetComponent() ? NearCompIndex.Find(FObjectKey(Hit.GetComponent())) : nullptr;
	if (!Ci || !NearIds[*Ci].IsValidIndex(Hit.Item))
	{
		return false;
	}
	const BRCoverage::FTreeInst& Ti = TreeInst[NearIds[*Ci][Hit.Item]];
	UInstancedStaticMeshComponent* Src = TreeInstComps[*Ci].Get();
	if (!Src)
	{
		return false;
	}
	Out = Hit;
	Out.Component = Src;
	Out.Item = Ti.Instance;
	return true;
}

void UBRCoverageSubsystem::UpdateNearBodies(bool bForce)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(BRCov_UpdateNearBodies);   // W12 DEST
	UWorld* W = GetWorld();
	if (!W || TreeInst.Num() == 0)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	// the player (pawn, else the camera, else the range origin before anyone spawned)
	FVector Pc = FVector::ZeroVector;
	if (APawn* P = UGameplayStatics::GetPlayerPawn(W, 0))
	{
		Pc = P->GetActorLocation();
	}
	else if (APlayerCameraManager* Cm = UGameplayStatics::GetPlayerCameraManager(W, 0))
	{
		Pc = Cm->GetCameraLocation();
	}
	const double Rp = CovTcNum(TEXT("playerRadiusM"), 600.0) * 100.0, Hy = CovTcNum(TEXT("hysteresisM"), 50.0) * 100.0;
	const double Ri = CovTcNum(TEXT("impactRadiusM"), 30.0) * 100.0, Hold = CovTcNum(TEXT("impactHoldS"), 20.0);
	// impacts expire; falling tree pieces get bodies around them while they move
	for (int32 K = TreeImpacts.Num() - 1; K >= 0; --K)
	{
		if (Now - TreeImpacts[K].Value > Hold)
		{
			TreeImpacts.RemoveAt(K);
			bNearDirty = true;
		}
	}
	TArray<TPair<FVector, double>> Extra;
	for (const TPair<FVector, double>& E : TreeImpacts)
	{
		Extra.Add(TPair<FVector, double>(E.Key, Ri));
	}
	for (const TSharedPtr<BRCoverage::FTree>& T : Trees)
	{
		if (T.IsValid() && T->bFree && !T->bDead && T->Comp.IsValid() && T->Comp->IsSimulatingPhysics())
		{
			const FVector O = T->Comp->Bounds.Origin;
			if (FVector2D::DistSquared(FVector2D(O), FVector2D(Pc)) > FMath::Square(Rp - T->Comp->Bounds.SphereRadius))
			{
				Extra.Add(TPair<FVector, double>(O, T->Comp->Bounds.SphereRadius + CovTcNum(TEXT("pieceMarginM"), 10.0) * 100.0));
				bNearDirty = true;
			}
		}
	}
	const bool bMoved = FVector2D::DistSquared(FVector2D(Pc), FVector2D(NearScanAt)) > FMath::Square(Hy * 0.5);
	if (!bForce && !bMoved && !bNearDirty)
	{
		return;
	}
	bNearDirty = false;
	NearScanAt = Pc;
	++NearScans;
	auto InDisk = [this](int32 Id, const FVector& C, double R)
	{
		return FVector2D::DistSquared(FVector2D(TreeInst[Id].Center.X, TreeInst[Id].Center.Y), FVector2D(C)) < FMath::Square(R + TreeInst[Id].Radius * 0.25);
	};
	// 1. drop the bodies no centre wants any more (player disk + hysteresis, impact / piece disks)
	TArray<int32> Drop;
	TArray<TPair<double, int32>> DropD;
	for (const TPair<int32, int32>& Kv : NearOfId)
	{
		const int32 Id = Kv.Key;
		const bool bStanding = TreeInstStanding(Id) && CompBodiless[TreeInst[Id].Comp];
		bool bKeep = bStanding && InDisk(Id, Pc, Rp + Hy);
		for (int32 E = 0; E < Extra.Num() && !bKeep && bStanding; ++E)
		{
			bKeep = InDisk(Id, Extra[E].Key, Extra[E].Value + Hy * 0.2);
		}
		if (!bKeep)
		{
			// felled / restored-away trees first, then the farthest
			DropD.Add(TPair<double, int32>(bStanding ? FVector2D::DistSquared(FVector2D(TreeInst[Id].Center.X, TreeInst[Id].Center.Y), FVector2D(Pc)) : TNumericLimits<double>::Max(), Id));
		}
	}
	const int32 MaxRem = bForce ? TNumericLimits<int32>::Max() : static_cast<int32>(CovTcNum(TEXT("maxRemovesPerUpdate"), 150));
	if (DropD.Num() > MaxRem)
	{
		DropD.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key > B.Key; });
		DropD.SetNum(MaxRem);
		bNearDirty = true;   // the rest on the next update
	}
	for (const TPair<double, int32>& D : DropD)
	{
		Drop.Add(D.Value);
	}
	// per component, highest near index first (remove-at-swap moves the last one down)
	Drop.Sort([this](int32 A, int32 B) { return NearOfId[A] > NearOfId[B]; });
	for (const int32 Id : Drop)
	{
		RemoveNearInstance(Id);
	}
	// 2. add the standing trees of bodiless species inside a disk, nearest the player first
	TArray<TPair<double, int32>> Add;
	TSet<int32> Seen;
	auto Gather = [&](const FVector& C, double R)
	{
		const FIntPoint C0 = CovTcCell(C.X - R, C.Y - R, TreeCellCm), C1 = CovTcCell(C.X + R, C.Y + R, TreeCellCm);
		for (int32 X = C0.X; X <= C1.X; ++X)
		{
			for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
			{
				const TArray<int32>* L = TreeGrid.Find(FIntPoint(X, Y));
				if (!L)
				{
					continue;
				}
				for (const int32 Id : *L)
				{
					if (NearOfId.Contains(Id) || !CompBodiless[TreeInst[Id].Comp] || !InDisk(Id, C, R) || Seen.Contains(Id))
					{
						continue;
					}
					Seen.Add(Id);
					if (TreeInstStanding(Id))
					{
						Add.Add(TPair<double, int32>(FVector2D::DistSquared(FVector2D(TreeInst[Id].Center.X, TreeInst[Id].Center.Y), FVector2D(Pc)), Id));
					}
				}
			}
		}
	};
	Gather(Pc, Rp);
	for (const TPair<FVector, double>& E : Extra)
	{
		Gather(E.Key, E.Value);
	}
	Add.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	const int32 MaxAdd = bForce ? TNumericLimits<int32>::Max() : static_cast<int32>(CovTcNum(TEXT("maxAddsPerUpdate"), 150));
	if (Add.Num() > MaxAdd)
	{
		Add.SetNum(MaxAdd);
		bNearDirty = true;   // the rest on the next update
	}
	TMap<int32, TPair<TArray<FTransform>, TArray<int32>>> PerComp;
	for (const TPair<double, int32>& A : Add)
	{
		const BRCoverage::FTreeInst& Ti = TreeInst[A.Value];
		UInstancedStaticMeshComponent* Src = TreeInstComps[Ti.Comp].Get();
		FTransform Xf;
		if (!Src || !Src->GetInstanceTransform(Ti.Instance, Xf, true))
		{
			continue;
		}
		TPair<TArray<FTransform>, TArray<int32>>& Pk = PerComp.FindOrAdd(Ti.Comp);
		Pk.Key.Add(Xf);
		Pk.Value.Add(A.Value);
	}
	for (TPair<int32, TPair<TArray<FTransform>, TArray<int32>>>& Kv : PerComp)
	{
		UInstancedStaticMeshComponent* C = EnsureNearComp(Kv.Key);
		if (!C)
		{
			continue;
		}
		const TArray<int32> Idx = C->AddInstances(Kv.Value.Key, true, true, false);
		TArray<int32>& Ids = NearIds[Kv.Key];
		for (int32 K = 0; K < Idx.Num() && K < Kv.Value.Value.Num(); ++K)
		{
			if (Idx[K] >= Ids.Num())
			{
				Ids.SetNum(Idx[K] + 1);
			}
			Ids[Idx[K]] = Kv.Value.Value[K];
			NearOfId.Add(Kv.Value.Value[K], Idx[K]);
		}
		NearAdds += Idx.Num();
	}
	ProxyUpdateMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	ProxyMaxMs = FMath::Max(ProxyMaxMs, ProxyUpdateMs);
	if (bForce || Drop.Num() + Add.Num() > 500)
	{
		UE_LOG(LogBRCovTreeCol, Log, TEXT("BRCOV tree near bodies: +%d -%d -> %d bodies (player %.0f m disk at %.0f %.0f, %d impact / piece disks), %.1f ms"), Add.Num(), Drop.Num(),
		       NearOfId.Num(), Rp * 0.01, Pc.X * 0.01, Pc.Y * 0.01, Extra.Num(), ProxyUpdateMs);
	}
}

void UBRCoverageSubsystem::TickTreeProxies(float DeltaTime)
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageNear"));
	if (!bTreeProxies || TreeInst.Num() == 0)
	{
		return;
	}
	ProxyT += DeltaTime;
	if (ProxyT < CovTcNum(TEXT("updateS"), 0.25))
	{
		return;
	}
	ProxyT = 0.0;
	// release the source bodies of each species once its bark model is ready (Nanite sources: ~25 s after load): the near
	// bodies go in first (same update), then the source stops colliding. For a few minutes after load also undo another
	// system's load-time pass that switches collision back on.
	ReassertT += 0.25;
	TArray<int32> Release;
	if (ReassertT < CovTcNum(TEXT("releaseWindowS"), 600.0))
	{
		for (int32 Ci = 0; Ci < TreeInstComps.Num(); ++Ci)
		{
			UInstancedStaticMeshComponent* I = TreeInstComps[Ci].Get();
			if (!I || I->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
			{
				continue;
			}
			if (CompBodiless[Ci] || TreeModelReady(Ci))
			{
				if (!CompBodiless[Ci])
				{
					CompBodiless[Ci] = 1;
					bNearDirty = true;
				}
				Release.Add(Ci);
				break;   // one species per update: destroying ~50k instance bodies is a hitch of its own, spread them
			}
		}
	}
	UpdateNearBodies(Release.Num() > 0);   // a release: the species' near set complete before its source stops colliding
	for (const int32 Ci : Release)
	{
		UInstancedStaticMeshComponent* I = TreeInstComps[Ci].Get();
		TreeBodiesFreed += I->GetInstanceCount();
		I->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		UE_LOG(LogBRCovTreeCol, Log, TEXT("BRCOV tree instances: %s %s -> NoCollision (%d instance bodies released, %.0f s after load; %d near bodies in all)%s"), I->GetOwner() ? *I->GetOwner()->GetName() : TEXT("?"),
		       *I->GetStaticMesh()->GetName(), I->GetInstanceCount(), ReassertT, NearOfId.Num(), TreeCompReleased[Ci] ? TEXT(" -- AGAIN: another pass had switched it back on") : TEXT(""));
		TreeCompReleased[Ci] = 1;
	}
}

bool UBRCoverageSubsystem::IsTreeProxy(const UPrimitiveComponent* C) const
{
	return C && NearCompIndex.Contains(FObjectKey(C));
}

FString UBRCoverageSubsystem::DescribeTreeCollision() const
{
	int32 NBodiless = 0, NSourceBodies = 0;
	for (int32 Ci = 0; Ci < TreeInstComps.Num(); ++Ci)
	{
		const UInstancedStaticMeshComponent* I = TreeInstComps[Ci].Get();
		NBodiless += CompBodiless.IsValidIndex(Ci) && CompBodiless[Ci] ? 1 : 0;
		NSourceBodies += I && I->GetCollisionEnabled() != ECollisionEnabled::NoCollision ? I->GetInstanceCount() : 0;
	}
	return FString::Printf(TEXT("BRCOV tree collision: mode %s, %d tree instances in %d band-0 ISMs (%d bodiless), source instance bodies %d (released %d), near bodies %d "
	                            "(+%d -%d over %d scans, last %.2f ms, max %.2f ms), impact disks %d, bullet tree traces %lld (%.2f us avg)"),
	                       bTreeProxies ? TEXT("nearBodies") : TEXT("bodies"), TreeInst.Num(), TreeInstComps.Num(), NBodiless, NSourceBodies, TreeBodiesFreed, NearOfId.Num(), NearAdds,
	                       NearRemoves, NearScans, ProxyUpdateMs, ProxyMaxMs, TreeImpacts.Num(), TreeTraceN, TreeTraceN > 0 ? 1000.0 * TreeTraceMs / TreeTraceN : 0.0);
}

// br.cov.TreeCollision [bench n]: state of the bodiless level trees; with bench, n random 15 m bullet segments through the
// tree instances (trace cost)
static FAutoConsoleCommandWithWorldAndArgs GBrCovTreeCollision(TEXT("br.cov.TreeCollision"), TEXT("br.cov.TreeCollision [bench n]: near-body / instance-trace state (log)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S)
		{
			return;
		}
		if (A.Num() > 1 && A[0] == TEXT("bench"))
		{
			S->BenchTreeTrace(FCString::Atoi(*A[1]));
		}
		if (A.Num() > 0 && A[0] == TEXT("probe"))
		{
			S->ProbeTreeCollision(A.Num() > 1 ? FCString::Atof(*A[1]) : 0.f);
		}
		UE_LOG(LogBRCovTreeCol, Display, TEXT("%s"), *S->DescribeTreeCollision());
	}));

void UBRCoverageSubsystem::BenchTreeTrace(int32 N)
{
	if (TreeInst.Num() == 0)
	{
		return;
	}
	int32 Hits = 0;
	const double T0 = FPlatformTime::Seconds();
	for (int32 K = 0; K < N; ++K)
	{
		const BRCoverage::FTreeInst& Ti = TreeInst[static_cast<int32>(BRCoverage::Hash01(K, 41) * (TreeInst.Num() - 1))];
		const double A = BRCoverage::Hash01(K, 42) * 2.0 * PI;
		const FVector D(FMath::Cos(A), FMath::Sin(A), -0.01);
		const FVector C = FVector(Ti.Center) + FVector(0, 0, -FMath::Max(0.0f, Ti.Radius * 0.6f));
		FHitResult H;
		Hits += TraceTreeInstances(C - D * 750.0, C + D * 750.0, H) ? 1 : 0;
	}
	UE_LOG(LogBRCovTreeCol, Display, TEXT("BRCOV tree trace bench: %d segments of 15 m through tree positions, %d hits, %.2f us / segment"), N, Hits,
	       N > 0 ? (FPlatformTime::Seconds() - T0) * 1e6 / N : 0.0);
}

// br.cov.TreeCollision probe [minDistM]: the standing level tree nearest the player (at least minDistM away): a pawn capsule
// swept at its trunk, a Visibility probe (not a bullet) and a bullet segment through it -- what meets it and where
void UBRCoverageSubsystem::ProbeTreeCollision(float MinDistM)
{
	UWorld* W = GetWorld();
	APawn* Pw = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
	const FVector Pc = Pw ? Pw->GetActorLocation() : FVector::ZeroVector;
	int32 Best = INDEX_NONE;
	double Bd = TNumericLimits<double>::Max();
	for (int32 Id = 0; Id < TreeInst.Num(); ++Id)
	{
		const double D = FVector2D::Distance(FVector2D(TreeInst[Id].Center.X, TreeInst[Id].Center.Y), FVector2D(Pc));
		if (D >= MinDistM * 100.0 && D < Bd && TreeInst[Id].Radius > 300.f && TreeInstStanding(Id))
		{
			Bd = D;
			Best = Id;
		}
	}
	if (Best == INDEX_NONE || !W)
	{
		return;
	}
	const BRCoverage::FTreeInst& Ti = TreeInst[Best];
	UInstancedStaticMeshComponent* Src = TreeInstComps[Ti.Comp].Get();
	FTransform Xf;
	if (!Src || !Src->GetInstanceTransform(Ti.Instance, Xf, true))
	{
		return;
	}
	const FVector Base = Xf.GetLocation() + FVector(0, 0, 120.0);
	const FVector From = Base - (Base - Pc).GetSafeNormal2D() * 400.0, To = Base + (Base - Pc).GetSafeNormal2D() * 400.0;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRCovProbe), true, Pw);
	FHitResult Hc, Hv, Hb;
	const bool bCap = W->SweepSingleByChannel(Hc, From, To, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(34.f, 88.f), Q);
	const bool bVis = W->LineTraceSingleByChannel(Hv, From, To, ECC_Visibility, Q);
	const bool bBul = TraceTreeInstances(From, To, Hb);
	const int32* Ni = NearOfId.Find(Best);
	UE_LOG(LogBRCovTreeCol, Display, TEXT("BRCOV tree probe: %s #%d (%.0f m from the player, near body %s): pawn sweep %s %s at %.0f cm | visibility %s %s at %.0f cm | bullet bark %s at %.0f cm"),
	       *Src->GetStaticMesh()->GetName(), Ti.Instance, Bd * 0.01, Ni ? TEXT("yes") : TEXT("no"), bCap ? TEXT("BLOCKED by") : TEXT("free"), bCap && Hc.GetComponent() ? *Hc.GetComponent()->GetName() : TEXT("-"),
	       bCap ? Hc.Distance : -1.f, bVis ? TEXT("HIT") : TEXT("clear"), bVis && Hv.GetComponent() ? *Hv.GetComponent()->GetName() : TEXT("-"), bVis ? Hv.Distance : -1.f,
	       bBul ? TEXT("HIT") : TEXT("miss"), bBul ? Hb.Distance : -1.f);
}

void UBRCoverageSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	UWorld* W = GetWorld();
	if (W && FParse::Param(FCommandLine::Get(), TEXT("BRCovTreeBodiesOffAtLoad")))
	{
		for (ULevelStreaming* L : W->GetStreamingLevels())
		{
			if (L)
			{
				L->OnLevelLoaded.AddUniqueDynamic(this, &UBRCoverageSubsystem::OnCovLevelLoaded);
			}
		}
		UE_LOG(LogBRCovTreeCol, Log, TEXT("BRCOV emulate content NoCollision: bound to %d streaming levels"), W->GetStreamingLevels().Num());
	}
}

void UBRCoverageSubsystem::OnCovLevelLoaded()
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	for (ULevelStreaming* L : W->GetStreamingLevels())
	{
		ULevel* Lv = L ? L->GetLoadedLevel() : nullptr;
		if (!Lv)
		{
			continue;
		}
		for (AActor* A : Lv->Actors)
		{
			if (!A)
			{
				continue;
			}
			TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(A);
			for (UInstancedStaticMeshComponent* I : Isms)
			{
				// only components not registered yet: the bodies are never created, as with the flag saved in content
				if (I && !I->IsRegistered() && I->GetCollisionEnabled() != ECollisionEnabled::NoCollision && IsTreeBand0(I))
				{
					I->ComponentTags.AddUnique(BRCoverage::TreeBodiesTag);
					I->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					++EmulatedOffComps;
					EmulatedOffInst += I->GetInstanceCount();
				}
			}
		}
	}
	UE_LOG(LogBRCovTreeCol, Log, TEXT("BRCOV emulate content NoCollision: %d band-0 tree ISMs (%d instances) switched off before registration"), EmulatedOffComps, EmulatedOffInst);
}
