// CORE (wave 3): INFINITE DESTRUCTION -- every piece produced by a break is a full destructible object.
//
//  - Pieces live as lightweight FDebris (a rigid body + its dynamic mesh; no master / query copies).
//  - A bullet / blast on a piece at least frag.promoteCm big PROMOTES it (PromoteDebris): it becomes a damage record like a
//    converted level object. Lazy: nothing is copied on the game thread -- the record's first job copies the piece's
//    mesh on a worker (bAdopt: AdoptSrc points at the component's mesh, no-op deleter; the component is held in AdoptComps
//    and nobody writes its mesh while the job runs), builds the query snapshot and runs the hit's ApplyDamage. The result
//    lands through the normal render-swap branch, its pieces become FDebris again one generation deeper (Depth).
//  - Below frag.promoteCm a hit CRUSHES the piece to dust (energy >= frag.crushJPerKg x mass, or perforated; materials
//    with frag.pulverize false -- metals, rubber -- are pushed / dented instead). Below frag.dustCm nothing is a body.
//  - Idle fragment records HIBERNATE back to FDebris (fragments.hibernateS): memory stays bounded.
//  - Public API for other areas (BOOM melon shells / shards / boards, TERRAIN soil clumps, COVERAGE branches):
//    RegisterFragment (latent: the caller's body stays as it is until the first damaging hit / blast), SpawnFragment
//    (immediate), IsFragment, OnFragmentReplaced.
// Sizes per material: Materials/frag.json (MATS) frag.dustCm / frag.promoteCm / frag.crushJPerKg / frag.pulverize, resolved by
// MATS (BRMeshOps::ResolveParams: material -> archetype default -> code default; wave-3 plan: glass 0.6 / 1.5, concrete &
// stone 1.5 / 3, wood 1 / 2.5, soft 2 / 4, melon 1.5 / 3, metals / rubber pulverize false).
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Pipe.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRDamageSurface.h"

#include "Components/DynamicMeshComponent.h"
#include "Data/BRGameData.h"
#include "DynamicMesh/MeshTransforms.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "MeshQueries.h"
#include "Misc/App.h"
#include "Perf/BRPerfGovernor.h"
#include "Weapon/BRFxSubsystem.h"
#include "LandscapeProxy.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "PBDRigidsSolver.h"
#include "PhysicsEngine/BodySetup.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Materials/MaterialInterface.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFrag, Log, All);

using namespace UE::Geometry;

namespace
{
double FSec()
{
	return FPlatformTime::Seconds();
}
}

// ─── per-material sizes ──────────────────────────────────────────────────────────────────────────────────────────────
UBRDestructionSubsystem::FFragParams UBRDestructionSubsystem::FragParams(const FBRMaterialDef& Def)
{
	static TMap<FName, FFragParams> Cache;
	static int32 CacheV = -1;
	if (CacheV != BRData::Version())
	{
		Cache.Reset();
		CacheV = BRData::Version();
	}
	if (const FFragParams* Hit = Cache.Find(Def.Id))
	{
		return *Hit;
	}
	// MATS resolves Materials/frag.json frag.* (material -> archetype default -> code default) into FMaterialParams:
	// one source of truth for the worker ops and the substrate
	const BRMeshOps::FMaterialParams Mp = BRMeshOps::ResolveParams(Def.Archetype, Def.Id);
	FFragParams P;
	P.DustCm = FMath::Max(0.1f, static_cast<float>(Mp.FragDustCm));
	P.PromoteCm = FMath::Max(P.DustCm, static_cast<float>(Mp.FragPromoteCm));
	P.CrushJPerKg = FMath::Max(1.f, static_cast<float>(Mp.FragCrushJPerKg));
	P.bPulverize = Mp.bFragPulverize;
	P.VisBlockCm = FMath::Min(BRDestCfg::Get().VisBlockRadiusCm, 0.5f * P.PromoteCm);
	// whole-piece break (follow-up item 7): MATS' frag.breakJPerKg, applied by ApplyDamage for LH.bWholePiece (HandleHit)
	P.BreakJPerKg = static_cast<float>(Mp.FragBreakJPerKg);
	Cache.Add(Def.Id, P);
	return P;
}

// ─── FDebris bookkeeping ─────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::AddDebris(FDebris&& Db)
{
	UDynamicMeshComponent* C = Db.Comp.Get();
	const int32 I = Debris.Add(MoveTemp(Db));
	if (C)
	{
		DebrisIndex.Add(FObjectKey(C), I);
	}
	return I;
}

void UBRDestructionSubsystem::RemoveDebrisAt(int32 I)
{
	if (Debris.IsValidIndex(I))
	{
		Debris.RemoveAt(I);   // keeps the age order (INDEX_NONE: only rebuild the index)
	}
	DebrisIndex.Reset();
	for (int32 K = 0; K < Debris.Num(); ++K)
	{
		if (UDynamicMeshComponent* C = Debris[K].Comp.Get())
		{
			DebrisIndex.Add(FObjectKey(C), K);
		}
	}
}

void BRFloatDropRiders(USceneComponent* C, bool bDestroyTagged);   // W11 FLOAT (BRDestructionSubsystem_Float.cpp)
void BRFloatHideRiders(USceneComponent* C);                         // W11 FLOAT (BRDestructionSubsystem_Float.cpp)

void UBRDestructionSubsystem::DeferDestroy(UPrimitiveComponent* C, double DelayS)
{
	if (C)
	{
		if (C->GetCollisionEnabled() != ECollisionEnabled::NoCollision && C->Bounds.SphereRadius >= 1.5f)
		{
			QueueWake(C->Bounds.GetBox(), 4.f);   // FLOAT: whatever rests on this piece must not hang where it was
		}
		C->SetVisibility(false);
		BRFloatHideRiders(C);   // W11 FLOAT: the hair of a severed head (BRRideOnPiece) goes out with the piece at once
		if (C->IsSimulatingPhysics())
		{
			C->SetSimulatePhysics(false);   // first: NoCollision on a simulating body logs "Invalid Simulate Options" twice
		}
		C->BodyInstance.bSimulatePhysics = false;
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		DeferredKill.Add(TPair<TWeakObjectPtr<UPrimitiveComponent>, double>(C, Now + DelayS));
	}
}

void UBRDestructionSubsystem::DustPiece(UPrimitiveComponent* C, EBRDestMat Mat, FName MatId, float SizeCm, float MassKg, bool bLoud)
{
	UWorld* W = GetWorld();
	if (!C || !W)
	{
		return;
	}
	const FVector P = C->Bounds.Origin;
	const FVector V = C->IsSimulatingPhysics() ? C->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	const FBRMaterialDef& Def = BRData::ResolveMaterial(MatId, Mat);
	const FFragParams Fp = FragParams(Def);
	if (bLoud)
	{
		BRDestFx::Break(W, Mat, P, SizeCm, MatId);
	}
	if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
	{
		// crumbs of about dust size: as many as the piece's volume holds (capped), so a fist-sized chunk makes a real puff
		const float Crumb = FMath::Max(0.3f, Fp.DustCm);
		const int32 N = FMath::Clamp(FMath::RoundToInt(FMath::Pow(SizeCm / Crumb, 2.f)), 2, 24);
		Fx->SpawnDebrisParticles(MatId, static_cast<uint8>(Mat), P, V, FMath::Min(SizeCm * 2.f, Crumb * 2.f), N);
	}
	OnFragmentReplaced.Broadcast(C, nullptr);
	DeferDestroy(C, 0.0);
	(void)MassKg;
}

bool UBRDestructionSubsystem::LandscapeZ(const FVector& XY, double ZFrom, double ZTo, double& OutZ) const
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return false;
	}
	TArray<FHitResult> Hits;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRPieceGround), false);
	W->LineTraceMultiByObjectType(Hits, FVector(XY.X, XY.Y, ZFrom), FVector(XY.X, XY.Y, ZTo), FCollisionObjectQueryParams(ECC_WorldStatic), Q);
	// W12 DEST: a dug crater is a terrain-dig patch (trimesh) over a landscape collision HOLE. Small fast pieces tunnel
	// through the thin patch surface, and this trace went through the hole too: no ground found -> never flagged
	// underground (a laminated-glass piece fell to z -343 m, still simulating, with the pane's parts attached; long1 S1).
	// The patch surface counts as the ground. destruction.json fragments.groundPatches false = landscape only (old).
	const bool bPatches = BRDestCfg::Get().bGroundPatches;
	for (const FHitResult& H : Hits)
	{
		const AActor* Ha = H.GetActor();
		if (Ha && (Ha->IsA<ALandscapeProxy>() || (bPatches && Ha->ActorHasTag(TEXT("BRTerrainPatch")))))
		{
			OutZ = H.ImpactPoint.Z;
			return true;
		}
	}
	return false;
}

void UBRDestructionSubsystem::CheckUnderground()
{
	// CORE follow-up (QA i2 / i3): small children ended up 3-5 m under the near landscape (resting on the far one), so the
	// generation they carry dropped out of the world. Every piece is checked: the landscape surface ABOVE it (first
	// landscape hit tracing down from high above) more than max(15 cm, its size) higher means it went through -> dust.
	// New pieces first (most tunnel in their first second), then round robin, at most fragments.groundChecksPerPass.
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const int32 Max = FMath::Max(1, Cfg.GroundChecksPerPass);
	int32 Checks = 0;
	TArray<int32> Gone;
	auto Under = [this](const UPrimitiveComponent* C, float SizeCm)
	{
		const FVector P = C->Bounds.Origin;
		double Gz = 0.0;
		// W12 DEST: + a floor far below any ground (fragments.lostBelowZ, cm): whatever fell that deep is lost for sure
		const double LostZ = BRDestCfg::Get().LostBelowZ;
		const bool bUnder = (LostZ < 0.0 && P.Z < LostZ) || (LandscapeZ(P, P.Z + 50000.0, P.Z - 1.0, Gz) && Gz > P.Z + FMath::Max(15.0, static_cast<double>(SizeCm)));
		if (bUnder && Lost < 40)
		{
			const FBodyInstance* Bi = C->GetBodyInstance();
			UE_LOG(LogBRFrag, Display, TEXT("BRFRAG underground %s: r %.1f cm at z %.0f, ground %.0f, v %s cm/s, ccd %d, %s -> dust"), *C->GetName(), SizeCm, P.Z, Gz,
			       C->IsSimulatingPhysics() ? *C->GetPhysicsLinearVelocity().ToCompactString() : TEXT("-"), Bi ? static_cast<int32>(Bi->bUseCCD) : -1,
			       const_cast<UPrimitiveComponent*>(C)->GetBodySetup() && const_cast<UPrimitiveComponent*>(C)->GetBodySetup()->AggGeom.BoxElems.Num() > 0 ? TEXT("box") : TEXT("hull"));
		}
		return bUnder;
	};
	auto Check = [&](int32 I)
	{
		const UDynamicMeshComponent* C = Debris[I].Comp.Get();
		if (!C || Gone.Contains(I))
		{
			return;
		}
		++Checks;
		if (Under(C, Debris[I].SizeCm))
		{
			Gone.Add(I);
		}
	};
	for (int32 I = Debris.Num() - 1; I >= 0 && Checks < Max; --I)
	{
		const double Age = Now - Debris[I].Born;
		const UDynamicMeshComponent* Fc = Debris[I].Comp.Get();
		// falling fast (> 15 m/s down): a piece that went through is falling, check it every pass
		const bool bFalling = Fc && Fc->IsSimulatingPhysics() && Fc->GetPhysicsLinearVelocity().Z < -1500.0;
		if (bFalling || (Age >= Cfg.GroundCheckS && Age < 4.0 * Cfg.GroundCheckS + Cfg.BudgetIntervalS))
		{
			Check(I);
		}
	}
	for (int32 K = 0; K < Debris.Num() && Checks < Max; ++K)
	{
		GroundCursor = (GroundCursor + 1) % FMath::Max(1, Debris.Num());
		Check(GroundCursor);
	}
	Gone.Sort([](int32 L, int32 R) { return L > R; });
	for (const int32 I : Gone)
	{
		if (UDynamicMeshComponent* C = Debris[I].Comp.Get())
		{
			OnFragmentReplaced.Broadcast(C, nullptr);
			DeferDestroy(C, 0.0);   // under the ground nobody sees a puff: quietly to dust
		}
		Debris.RemoveAt(I);
		++Lost;
	}
	// promoted pieces (not while a worker cuts them)
	for (int32 K = FragRecs.Num() - 1; K >= 0 && Checks < Max + 16; --K)
	{
		const int32 R = FragRecs[K];
		if (!Damaged.IsValidIndex(R) || Damaged[R].Job.IsValid() || Damaged[R].Queue.Num() > 0)
		{
			continue;
		}
		UDynamicMeshComponent* C = Damaged[R].Comp.Get();
		if (!C || AdoptComps.Contains(C))
		{
			continue;
		}
		++Checks;
		if (Under(C, Damaged[R].SizeCm))
		{
			FreeRec(R);
			OnFragmentReplaced.Broadcast(C, nullptr);
			DeferDestroy(C, 0.0);
			++Lost;
		}
	}
	if (Gone.Num() > 0)
	{
		RemoveDebrisAt(INDEX_NONE);
	}
}

// ─── promotion / hibernation ─────────────────────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::PromoteDebris(int32 DebrisIdx)
{
	if (!Debris.IsValidIndex(DebrisIdx))
	{
		return INDEX_NONE;
	}
	const double T0 = FSec();
	FDebris Db = Debris[DebrisIdx];
	UDynamicMeshComponent* C = Db.Comp.Get();
	if (!C || !C->GetMesh() || C->GetMesh()->TriangleCount() == 0 || C->IsBeingDestroyed())
	{
		return INDEX_NONE;
	}
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Db.MatId, Db.Mat);
	if (Db.bFrozen)
	{
		C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		C->SetSimulatePhysics(true);
	}
	FDamaged D;
	D.Comp = C;
	D.bConverted = true;
	D.bFragment = true;
	D.Mat = Def.Archetype;
	D.MatId = Def.Id;
	D.Name = Db.Name.IsEmpty() ? FString::Printf(TEXT("piece/d%d"), Db.Depth) : Db.Name;
	D.Depth = Db.Depth;
	D.SizeCm = Db.RuleCm();   // round 4: records use their bounding size (as after every cut)
	D.MassKg = Db.MassKg;
	D.bShell = Db.bShell;
	D.WallCm = Db.bShell ? Db.WallCm : GaugeCm(Def);
	D.VolCm3 = Db.VolCm3;
	D.BornT = Db.Born;
	D.LastHitT = Now;
	D.bSimulating = C->IsSimulatingPhysics();
	D.bLoose = true;
	D.CollVersion = 0;   // its hull is live
	D.BaseTris = C->GetMesh()->TriangleCount();
	// damage memory (BOOM 16:19): what this piece took before it hibernated; MATS' BRHitLog rides in the mesh itself
	D.Hits = Db.Hits;
	D.DepositedJ = Db.DepositedJ;
	D.OriginTris = Db.OriginTris > 0 ? Db.OriginTris : D.BaseTris;
	const int32 LoggedHits = BRMeshOps::GetRecordedHitCount(*C->GetMesh());
	const FBoxSphereBounds Lb = static_cast<const USceneComponent*>(C)->CalcBounds(FTransform::Identity);   // cached mesh bounds
	D.LocalBox = Lb.GetBox();
	for (int32 I = 0; I < C->GetNumMaterials(); ++I)
	{
		D.Materials.Add(C->GetMaterial(I));
	}
	D.InteriorId = Db.InteriorId;
	if (!D.Materials.IsValidIndex(D.InteriorId))
	{
		// a foreign piece without a cut-face slot: append the material's interior (one proxy rebuild, once)
		TArray<UMaterialInterface*> Mats;
		for (const TWeakObjectPtr<UMaterialInterface>& M : D.Materials)
		{
			Mats.Add(M.Get());
		}
		D.InteriorId = Mats.Num();
		Mats.Add(InteriorMaterial(Def, nullptr));
		C->ConfigureMaterialSet(Mats);
		D.Materials.Add(Mats.Last());
	}
	// no stress graph (a free body) and no plastic lattice (its draw path is the cached static one)
	D.bStressWanted = false;
	D.bPlasticWanted = false;
	RemoveDebrisAt(DebrisIdx);
	const int32 Idx = Damaged.Add(MoveTemp(D));
	CompIndex.Add(FObjectKey(C), Idx);
	FragRecs.Add(Idx);
	++Promotions;
	UE_LOG(LogBRFrag, Log, TEXT("BRFRAG promote %s [%s] r %.1f cm %.3f kg depth %d, %d tris (origin %d), memory: %d hits %.0f J, mesh hit log %d -> record %d (%.3f ms)"),
	       *Damaged[Idx].Name, *Def.Id.ToString(), Damaged[Idx].SizeCm, Damaged[Idx].MassKg, Damaged[Idx].Depth, Damaged[Idx].BaseTris, Damaged[Idx].OriginTris,
	       Damaged[Idx].Hits, Damaged[Idx].DepositedJ, LoggedHits, Idx, (FSec() - T0) * 1000.0);
	return Idx;
}

void UBRDestructionSubsystem::HibernateRec(int32 DIdx)
{
	if (!Damaged.IsValidIndex(DIdx) || !Damaged[DIdx].bFragment)
	{
		return;
	}
	FDamaged& D = Damaged[DIdx];
	UDynamicMeshComponent* C = D.Comp.Get();
	if (!C || D.bDestroyed || C->IsBeingDestroyed())
	{
		FreeRec(DIdx);
		return;
	}
	FDebris Db;
	Db.Comp = C;
	Db.Born = D.BornT;
	Db.LastFx = 0.0;
	Db.Mat = D.Mat;
	Db.MatId = D.MatId;
	Db.SizeCm = D.SizeCm;
	Db.BoundCm = D.SizeCm;   // a record's SizeCm is its bounds' size
	Db.MassKg = D.MassKg;
	Db.bFrozen = !C->IsSimulatingPhysics();
	Db.InteriorId = D.InteriorId;
	Db.Depth = D.Depth;
	Db.bShell = D.bShell;
	Db.WallCm = D.WallCm;
	Db.VolCm3 = D.VolCm3;
	Db.Name = D.Name;
	Db.Hits = D.Hits;
	Db.DepositedJ = D.DepositedJ;
	Db.OriginTris = D.OriginTris;
	FreeRec(DIdx);   // master / query / hull go with the record (no restore entry for pieces)
	AddDebris(MoveTemp(Db));
	++Hibernations;
}

void UBRDestructionSubsystem::WaitAdoptJobs(double TimeoutS)
{
	const double T0 = FSec();
	for (const TSharedPtr<FBRJob, ESPMode::ThreadSafe>& J : AdoptJobs)
	{
		while (J.IsValid() && !J->bDone && FSec() - T0 < TimeoutS)
		{
			FPlatformProcess::Sleep(0.0005f);
		}
	}
	AdoptJobs.Reset();
	AdoptComps.Reset();
}

void UBRDestructionSubsystem::TickFragments()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	TickPendingBodies();
	TickWake();
	// round 3: for a few seconds after a blast the pile is put to sleep piece by piece as soon as it is slow
	if (Cfg.bFragments && BlastPieceRules() && BRDestPipe::PiecePhysBit(16) && Now - LastBlastT < Cfg.PostBlastSleepS && Now - LastSleepPassT >= Cfg.PostBlastSleepIntervalS)
	{
		LastSleepPassT = Now;
		SleepPass(Cfg.PostBlastSleepCmS, true);
	}
	// workers done copying a piece's mesh: release the components
	for (int32 K = AdoptJobs.Num() - 1; K >= 0; --K)
	{
		if (!AdoptJobs[K].IsValid() || AdoptJobs[K]->bDone)
		{
			AdoptJobs.RemoveAtSwap(K, EAllowShrinking::No);
			if (AdoptComps.IsValidIndex(K))
			{
				AdoptComps.RemoveAtSwap(K, EAllowShrinking::No);
			}
		}
	}
	for (int32 K = PendingFree.Num() - 1; K >= 0; --K)
	{
		const FBRRec H = PendingFree[K];
		if (Damaged.IsLive(H) && Damaged[H.Idx].Job.IsValid())
		{
			continue;   // a job still holds it: next tick
		}
		PendingFree.RemoveAtSwap(K, EAllowShrinking::No);
		if (Damaged.IsLive(H) && Damaged[H.Idx].bDestroyed)
		{
			FreeRec(H.Idx);
		}
	}
	// hidden pieces: destroyed once their own pieces are out and no worker reads their mesh
	for (int32 K = DeferredKill.Num() - 1; K >= 0; --K)
	{
		UPrimitiveComponent* C = DeferredKill[K].Key.Get();
		if (!C)
		{
			DeferredKill.RemoveAtSwap(K, EAllowShrinking::No);
			continue;
		}
		if (Now < DeferredKill[K].Value || AdoptComps.Contains(Cast<UDynamicMeshComponent>(C)))
		{
			continue;
		}
		BRFloatDropRiders(C, true);   // W11 FLOAT: hair cards / marks on it go too (not left hanging where it was)
		C->DestroyComponent();
		DeferredKill.RemoveAtSwap(K, EAllowShrinking::No);
	}
	// SpawnFragment calls that were over a frame's body cap
	for (int32 K = 0; K < PendingFragments.Num() && BodiesThisFrame < Cfg.MaxBodiesPerFrame; )
	{
		TFunction<void()> Fn = MoveTemp(PendingFragments[K]);
		PendingFragments.RemoveAt(K, EAllowShrinking::No);
		Fn();
	}
	FragTickT += FApp::GetDeltaTime();
	if (FragTickT < 0.25)
	{
		return;
	}
	FragTickT = 0.0;
	// registered bodies their owner destroyed meanwhile (its own budget / reset)
	for (auto It = Latent.CreateIterator(); It; ++It)
	{
		const UPrimitiveComponent* B = It.Value().Body.Get();
		if (!B || B->IsBeingDestroyed())
		{
			It.RemoveCurrent();
		}
	}
	if (FragRecs.Num() == 0)
	{
		return;
	}
	// idle promoted records go back to lightweight FDebris; past the record budget the longest-idle go first
	const UBRPerfGovernor* Gov = UBRPerfGovernor::Get(this);
	const float Scale = FMath::Clamp(Gov ? Gov->GetBudgetScale() : 1.f, Cfg.BudgetMinScale, 1.f);
	const int32 MaxRecs = FMath::Max(8, FMath::RoundToInt(Cfg.BudgetRecords * Scale));
	TArray<TPair<double, int32>> Idle;
	for (int32 K = FragRecs.Num() - 1; K >= 0; --K)
	{
		const int32 I = FragRecs[K];
		if (!Damaged.IsValidIndex(I) || !Damaged[I].bFragment)
		{
			FragRecs.RemoveAtSwap(K, EAllowShrinking::No);
			continue;
		}
		const FDamaged& D = Damaged[I];
		const bool bBusy = D.Job.IsValid() || D.Queue.Num() > 0 || D.Carves.Num() > 0 || D.bStressBusy || D.bStressBuilding;
		if (!bBusy)
		{
			Idle.Add(TPair<double, int32>(D.LastHitT, I));
		}
	}
	Idle.Sort([](const TPair<double, int32>& L, const TPair<double, int32>& R) { return L.Key < R.Key; });
	int32 Live = FragRecs.Num();
	for (const TPair<double, int32>& It : Idle)
	{
		if (Now - It.Key < Cfg.HibernateS && Live <= MaxRecs)
		{
			break;
		}
		HibernateRec(It.Value);
		--Live;
	}
}

// ─── hits on pieces ──────────────────────────────────────────────────────────────────────────────────────────────────
FBRHitResponse UBRDestructionSubsystem::HitPiece(int32 DebrisIdx, const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, int32& OutRecord)
{
	OutRecord = INDEX_NONE;
	if (!Debris.IsValidIndex(DebrisIdx))
	{
		return FBRHitResponse();
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const FDebris& Db = Debris[DebrisIdx];
	const FFragParams Fp = FragParams(BRData::ResolveMaterial(Db.MatId, Db.Mat));
	// round 4 (QA F1: a 9 mm dusted 3-5 cm pieces): the piece's BOUNDING size decides -- a flat / long piece at least
	// promoteCm across is promoted (MATS' whole-piece break splits it), only crumbs smaller than that are crushed
	if (Cfg.bFragments && Db.RuleCm() >= Fp.PromoteCm)
	{
		OutRecord = PromoteDebris(DebrisIdx);
		if (OutRecord != INDEX_NONE)
		{
			return FBRHitResponse();   // the record path takes the hit (real cut on a worker)
		}
	}
	return HitDebris(DebrisIdx, Hit, Bullet, DistM);   // crumb-sized: crushed to dust or pushed
}

// ─── public fragment API ─────────────────────────────────────────────────────────────────────────────────────────────
UDynamicMeshComponent* UBRDestructionSubsystem::MakeFragment(FDynamicMesh3&& Mesh, const FTransform& Xf, const FVector& LinVelCmS, const FVector& AngVelRadS,
                                                             const FBRFragmentDesc& Desc, float MassOverrideKg)
{
	if (Mesh.TriangleCount() == 0 || Xf.ContainsNaN())
	{
		return nullptr;
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Desc.MatId, Desc.Arch);
	const FFragParams Fp = FragParams(Def);
	FBRPieceOut P;
	P.Mesh = MoveTemp(Mesh);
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
	if (!FMath::IsFinite(Ctr.X) || !FMath::IsFinite(Ctr.Y) || !FMath::IsFinite(Ctr.Z))
	{
		return nullptr;
	}
	MeshTransforms::Translate(P.Mesh, -Ctr);
	P.CentreLocal = Ctr;
	const FAxisAlignedBox3d Bb = P.Mesh.GetBounds();
	P.Radius = static_cast<float>(Bb.Extents().Length());
	P.BoundRadius = P.Radius;   // round 4: the visible size (visibility / promote rules), Radius may shrink to the effective one
	if (!FMath::IsFinite(P.Radius) || P.Radius < Fp.DustCm * 0.5f)
	{
		return nullptr;   // crumb: the caller's FX covers it
	}
	const FVector2d VA = TMeshQueries<FDynamicMesh3>::GetVolumeArea(P.Mesh);
	if (!Desc.bShell && P.Mesh.IsClosed() && FMath::Abs(VA.X) > 0.0)
	{
		// size of a solid piece = min(bounding radius, 1.4 x equal-volume sphere radius): slivers are not "big"
		P.Radius = FMath::Min(P.Radius, static_cast<float>(1.4 * FMath::Pow(3.0 * FMath::Abs(VA.X) / (4.0 * UE_DOUBLE_PI), 1.0 / 3.0)));
	}
	TArray<FVector3d> Pts;
	Pts.Reserve(P.Mesh.VertexCount());
	for (const int32 V : P.Mesh.VertexIndicesItr())
	{
		Pts.Add(P.Mesh.GetVertex(V));
	}
	const double HullVol = BRDestPipe::MakeHull(Pts, BRDestPipe::PiecePhysBit(2) ? Cfg.PieceHullPoints : Cfg.HullMaxPoints, P.Agg, Bb);
	P.VolCm3 = FMath::Abs(VA.X);
	if (!P.Mesh.IsClosed() || P.VolCm3 <= 0.0)
	{
		P.VolCm3 = FMath::Min(HullVol, VA.Y * 0.5 * (Desc.bShell && Desc.WallCm > 0.f ? Desc.WallCm : GaugeCm(Def)));
	}
	P.MassKg = MassOverrideKg > 0.f ? MassOverrideKg : (Desc.MassKg > 0.f ? Desc.MassKg : FMath::Max(0.002, P.VolCm3 * 1e-6 * Def.DensityKgM3));
	if (!FMath::IsFinite(P.MassKg) || !FMath::IsFinite(HullVol) || HullVol <= 0.0)
	{
		return nullptr;
	}
	TArray<UMaterialInterface*> Mats = Desc.Materials;
	int32 Interior = Desc.InteriorSlot;
	if (!Mats.IsValidIndex(Interior))
	{
		Interior = Mats.Num();
		Mats.Add(InteriorMaterial(Def, nullptr));   // shared per material (SURFACE)
	}
	UDynamicMeshComponent* C = SpawnPiece(P, Xf, LinVelCmS, Def, Mats, Desc.bFx);
	if (!C)
	{
		return nullptr;
	}
	if (!AngVelRadS.IsNearlyZero() && !AngVelRadS.ContainsNaN())
	{
		C->SetPhysicsAngularVelocityInRadians(AngVelRadS);
	}
	if (const int32* Di = DebrisIndex.Find(FObjectKey(C)))
	{
		FDebris& Db = Debris[*Di];
		Db.InteriorId = Interior;
		Db.Depth = Desc.Depth;
		Db.bShell = Desc.bShell;
		Db.WallCm = Desc.WallCm;
		Db.VolCm3 = P.VolCm3;
		Db.Name = FString::Printf(TEXT("%s/d%d"), *Desc.MatId.ToString(), Desc.Depth);
	}
	return C;
}

void UBRDestructionSubsystem::RegisterFragment(UPrimitiveComponent* Body, TSharedPtr<const FDynamicMesh3, ESPMode::ThreadSafe> MeshInBodyFrame, const FBRFragmentDesc& Desc)
{
	if (!Body || !MeshInBodyFrame.IsValid() || MeshInBodyFrame->TriangleCount() == 0)
	{
		return;
	}
	FLatentFrag L;
	L.Body = Body;
	L.Mesh = MeshInBodyFrame;
	L.Desc = Desc;
	for (UMaterialInterface* M : Desc.Materials)
	{
		L.Mats.Add(M);
	}
	L.Desc.Materials.Reset();   // raw pointers are not kept: Mats (weak) is
	Latent.Add(FObjectKey(Body), MoveTemp(L));
}

UDynamicMeshComponent* UBRDestructionSubsystem::ReplaceLatent(UPrimitiveComponent* Body)
{
	FLatentFrag L;
	if (!Body || !Latent.RemoveAndCopyValue(FObjectKey(Body), L) || !L.Mesh.IsValid())
	{
		return nullptr;
	}
	if (!IsValid(Body) || Body->IsBeingDestroyed())
	{
		return nullptr;
	}
	const FTransform Bx = Body->GetComponentTransform();
	const FTransform Xf(Bx.GetRotation(), Bx.GetLocation());   // MeshInBodyFrame: body frame, unscaled
	const bool bSim = Body->IsSimulatingPhysics();
	const FVector Lin = bSim ? Body->GetPhysicsLinearVelocity() : FVector::ZeroVector;
	const FVector Ang = bSim ? Body->GetPhysicsAngularVelocityInRadians() : FVector::ZeroVector;
	const float Mass = bSim ? Body->GetMass() : 0.f;
	FBRFragmentDesc Desc = L.Desc;
	for (const TWeakObjectPtr<UMaterialInterface>& M : L.Mats)
	{
		Desc.Materials.Add(M.Get());
	}
	Desc.bFx = false;   // the hit's own FX play
	FDynamicMesh3 Copy = *L.Mesh;
	UDynamicMeshComponent* New = MakeFragment(MoveTemp(Copy), Xf, Lin, Ang, Desc, Mass);
	if (!New)
	{
		return nullptr;
	}
	QueueWake(Body->Bounds.GetBox(), 6.f);   // FLOAT: its shape changes (BOOM's box / sphere -> the piece's hull): what rests on it must re-settle
	Body->SetVisibility(false);
	if (bSim)
	{
		Body->SetSimulatePhysics(false);   // W11 FLOAT: physics off BEFORE collision off (else "Invalid Simulate Options" x2)
	}
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	OnFragmentReplaced.Broadcast(Body, New);
	Body->DestroyComponent();
	++LatentReplaced;
	return New;
}

UDynamicMeshComponent* UBRDestructionSubsystem::SpawnFragment(FDynamicMesh3&& Mesh, const FTransform& Xf, const FVector& LinVelCmS, const FVector& AngVelRadS,
                                                              const FBRFragmentDesc& Desc, bool bNow)
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (bNow || BodiesThisFrame < Cfg.MaxBodiesPerFrame)
	{
		return MakeFragment(MoveTemp(Mesh), Xf, LinVelCmS, AngVelRadS, Desc, 0.f);
	}
	// over this frame's body cap: queued like a separated piece (prepared on the game thread, cheap for small meshes)
	FBRFragmentDesc D = Desc;
	TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> Held = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(Mesh));
	TWeakObjectPtr<UBRDestructionSubsystem> WeakThis(this);
	TArray<TWeakObjectPtr<UMaterialInterface>> Mats;
	for (UMaterialInterface* M : Desc.Materials)
	{
		Mats.Add(M);
	}
	D.Materials.Reset();
	PendingFragments.Add([WeakThis, Held, Xf, LinVelCmS, AngVelRadS, D, Mats]() mutable
	{
		if (UBRDestructionSubsystem* S = WeakThis.Get())
		{
			for (const TWeakObjectPtr<UMaterialInterface>& M : Mats)
			{
				D.Materials.Add(M.Get());
			}
			S->MakeFragment(MoveTemp(*Held), Xf, LinVelCmS, AngVelRadS, D, 0.f);
		}
	});
	return nullptr;
}

bool UBRDestructionSubsystem::IsFragment(const UPrimitiveComponent* C) const
{
	if (!C)
	{
		return false;
	}
	const FObjectKey K(C);
	if (Latent.Contains(K) || DebrisIndex.Contains(K))
	{
		return true;
	}
	const int32* R = CompIndex.Find(K);
	return R && Damaged.IsValidIndex(*R) && Damaged[*R].bFragment;
}

// ─── console ─────────────────────────────────────────────────────────────────────────────────────────────────────────
// br.dest.Pieces [N] [minRadiusCm]: the N biggest live pieces (FDebris + promoted records): id / material / radius /
// depth / location, so tests can aim br.Fire at the largest remaining piece.
static FAutoConsoleCommandWithWorldAndArgs GBrDestPieces(TEXT("br.dest.Pieces"), TEXT("br.dest.Pieces [count=20] [minRadiusCm=0]: logs the biggest live pieces (BRFRAG piece ...)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->LogPieces(A.Num() > 0 ? FCString::Atoi(*A[0]) : 20, A.Num() > 1 ? FCString::Atof(*A[1]) : 0.f);
		}
	}));

void UBRDestructionSubsystem::LogPieces(int32 Count, float MinRadiusCm) const
{
	struct FRow
	{
		FString Kind, Name;
		FName Mat;
		float R = 0.f, Kg = 0.f;
		int32 Depth = 0, Tris = 0;
		FVector P = FVector::ZeroVector;
		bool bAwake = false;
	};
	TArray<FRow> Rows;
	for (const FDebris& Db : Debris)
	{
		const UDynamicMeshComponent* C = Db.Comp.Get();
		if (!C || Db.SizeCm < MinRadiusCm)
		{
			continue;
		}
		FRow R;
		R.Kind = Db.bFrozen ? TEXT("frozen") : TEXT("debris");
		R.Name = Db.Name;
		R.Mat = Db.MatId;
		R.R = Db.SizeCm;
		R.Kg = Db.MassKg;
		R.Depth = Db.Depth;
		R.Tris = C->GetMesh() ? C->GetMesh()->TriangleCount() : 0;
		R.P = C->Bounds.Origin;
		R.bAwake = C->IsSimulatingPhysics() && C->RigidBodyIsAwake();
		Rows.Add(R);
	}
	for (const int32 I : FragRecs)
	{
		if (!Damaged.IsValidIndex(I))
		{
			continue;
		}
		const FDamaged& D = Damaged[I];
		const UDynamicMeshComponent* C = D.Comp.Get();
		if (!C || D.bDestroyed || D.SizeCm < MinRadiusCm)
		{
			continue;
		}
		FRow R;
		R.Kind = TEXT("record");
		R.Name = D.Name;
		R.Mat = D.MatId;
		R.R = D.SizeCm;
		R.Kg = D.MassKg;
		R.Depth = D.Depth;
		R.Tris = C->GetMesh() ? C->GetMesh()->TriangleCount() : 0;
		R.P = C->Bounds.Origin;
		R.bAwake = C->IsSimulatingPhysics() && C->RigidBodyIsAwake();
		Rows.Add(R);
	}
	Rows.Sort([](const FRow& L, const FRow& R) { return L.R > R.R; });
	UE_LOG(LogBRFrag, Display, TEXT("BRFRAG pieces: %d debris + %d records live (promoted %d, hibernated %d, crushed %d, evicted %d, latent replaced %d, latent waiting %d)"), Debris.Num(),
	       FragRecs.Num(), Promotions, Hibernations, Pulverized, Evicted, LatentReplaced, Latent.Num());
	for (int32 K = 0; K < Rows.Num() && K < Count; ++K)
	{
		const FRow& R = Rows[K];
		UE_LOG(LogBRFrag, Display, TEXT("BRFRAG piece %d %s mat=%s r=%.2f kg=%.3f depth=%d tris=%d at=%.1f,%.1f,%.1f %s name=%s"), K, *R.Kind, *R.Mat.ToString(), R.R, R.Kg, R.Depth, R.Tris,
		       R.P.X, R.P.Y, R.P.Z, R.bAwake ? TEXT("awake") : TEXT("asleep"), *R.Name.Replace(TEXT(" "), TEXT("_")));
	}
}

FName UBRDestructionSubsystem::PieceMaterial(const UPrimitiveComponent* C) const
{
	if (!C)
	{
		return NAME_None;
	}
	if (const int32* Di = DebrisIndex.Find(FObjectKey(C)))
	{
		return Debris.IsValidIndex(*Di) ? Debris[*Di].MatId : NAME_None;
	}
	if (const int32* R = CompIndex.Find(FObjectKey(C)))
	{
		return Damaged.IsValidIndex(*R) ? Damaged[*R].MatId : NAME_None;
	}
	if (const FLatentFrag* L = Latent.Find(FObjectKey(C)))
	{
		return L->Desc.MatId;
	}
	return NAME_None;
}

void UBRDestructionSubsystem::GetPieces(TArray<FPieceInfo>& Out, bool bWithBroken) const
{
	Out.Reset();
	for (const FDebris& Db : Debris)
	{
		UDynamicMeshComponent* C = Db.Comp.Get();
		if (!C || !C->IsVisible())
		{
			continue;
		}
		FPieceInfo I;
		I.Comp = C;
		I.Centre = C->Bounds.Origin;
		I.RadiusCm = Db.SizeCm;
		I.MassKg = Db.MassKg;
		I.Depth = Db.Depth;
		I.MatId = Db.MatId;
		I.PromoteCm = FragParams(BRData::ResolveMaterial(Db.MatId, Db.Mat)).PromoteCm;
		I.SpeedCmS = C->IsSimulatingPhysics() ? static_cast<float>(C->GetPhysicsLinearVelocity().Size()) : 0.f;
		Out.Add(I);
	}
	for (const int32 R : FragRecs)
	{
		if (!Damaged.IsValidIndex(R) || Damaged[R].bDestroyed)
		{
			continue;
		}
		const FDamaged& D = Damaged[R];
		UDynamicMeshComponent* C = D.Comp.Get();
		if (!C || !C->IsVisible())
		{
			continue;
		}
		FPieceInfo I;
		I.Comp = C;
		I.Centre = C->Bounds.Origin;
		I.RadiusCm = D.SizeCm;
		I.MassKg = D.MassKg;
		I.Depth = D.Depth;
		I.MatId = D.MatId;
		I.PromoteCm = FragParams(BRData::ResolveMaterial(D.MatId, D.Mat)).PromoteCm;
		I.bRecord = true;
		I.SpeedCmS = C->IsSimulatingPhysics() ? static_cast<float>(C->GetPhysicsLinearVelocity().Size()) : 0.f;
		Out.Add(I);
	}
	if (bWithBroken)
	{
		// the remaining body of loose objects that already lost pieces (generation 0)
		for (int32 R = 0; R < Damaged.Num(); ++R)
		{
			if (!Damaged.IsValidIndex(R))
			{
				continue;
			}
			const FDamaged& D = Damaged[R];
			UDynamicMeshComponent* C = D.Comp.Get();
			if (D.bFragment || D.bDestroyed || D.Hits == 0 || !C || !C->IsVisible())
			{
				continue;
			}
			FPieceInfo I;
			I.Comp = C;
			I.Centre = C->Bounds.Origin;
			I.RadiusCm = D.SizeCm;
			I.MassKg = D.MassKg;
			I.Depth = D.Depth;
			I.MatId = D.MatId;
			I.PromoteCm = FragParams(BRData::ResolveMaterial(D.MatId, D.Mat)).PromoteCm;
			I.bRecord = true;
			I.SpeedCmS = static_cast<float>(C->GetPhysicsLinearVelocity().Size());
			Out.Add(I);
		}
	}
}

// ─── follow-up round: reset / physics diagnostics ─────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::RestoreIsmInstance(UInstancedStaticMeshComponent* Ism, int32 Instance, const FTransform& InstanceRel)
{
	if (!Ism)
	{
		return;
	}
	// ours = at the original location, scaled to ~0 (CreateReplacement / a first-hit shatter scale it by 1e-3)
	const double OrigScale = FMath::Max(1e-6, InstanceRel.GetScale3D().GetAbsMax());
	auto IsOurHidden = [&](int32 I)
	{
		FTransform T;
		if (!Ism->GetInstanceTransform(I, T, false))
		{
			return false;
		}
		// same place in XY; Z may differ (TERRAIN lets small level instances follow a dug ground)
		const FVector D = T.GetLocation() - InstanceRel.GetLocation();
		return FVector2D(D.X, D.Y).Size() < 1.0 && FMath::Abs(D.Z) < 150.0 && T.GetScale3D().GetAbsMax() < OrigScale * 0.01;
	};
	int32 Target = INDEX_NONE;
	if (Instance != INDEX_NONE && Ism->IsValidInstance(Instance) && IsOurHidden(Instance))
	{
		Target = Instance;
	}
	else
	{
		// QA soak: 7 instances stayed hidden after key H -- the component's instance order can change under us (another
		// system adds / removes instances): find our hidden one by its place
		for (int32 I = 0; I < Ism->GetInstanceCount(); ++I)
		{
			if (IsOurHidden(I))
			{
				Target = I;
				break;
			}
		}
		if (Target != INDEX_NONE)
		{
			UE_LOG(LogBRFrag, Log, TEXT("BRDEST reset: %s instance %d had moved to index %d (restored there)"), *Ism->GetName(), Instance, Target);
		}
	}
	if (Target != INDEX_NONE)
	{
		Ism->UpdateInstanceTransform(Target, InstanceRel, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
	}
}

static FAutoConsoleCommandWithWorldAndArgs GBrDestPhysStats(TEXT("br.dest.PhysStats"), TEXT("Logs the piece bodies: awake, CCD, box / hull shapes, hull points, light bodies (BRFRAG phys ...)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (const UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->LogPhysStats();
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrDestCheckHidden(TEXT("br.dest.CheckHidden"), TEXT("Logs every ISM instance scaled to ~0 (hidden) in the world (BRDEST hidden ...)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (const UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->LogHiddenInstances();
		}
	}));

void UBRDestructionSubsystem::LogPhysStats() const
{
	int32 N = 0, Awake = 0, Ccd = 0, Box = 0, Hull = 0, HullPts = 0, Light = 0, Frozen = 0, Under = 0, Small = 0, VisIgnoreBig = 0, Pending = PendingBodies.Num();
	auto One = [&](const UDynamicMeshComponent* C, float MassKg, bool bFrozen, FName MatId, EBRDestMat Mat)
	{
		if (!C)
		{
			return;
		}
		++N;
		Small += C->GetCollisionObjectType() == ECC_Destructible ? 1 : 0;
		// round 3 (QA rec_pine / rec_glass): a piece that LOOKS at least promote-sized must stop bullets
		const FFragParams Fp = FragParams(BRData::ResolveMaterial(MatId, Mat));
		VisIgnoreBig += C->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block && C->Bounds.SphereRadius >= Fp.PromoteCm ? 1 : 0;
		double Gz = 0.0;
		const FVector P = C->Bounds.Origin;
		Under += LandscapeZ(P, P.Z + 50000.0, P.Z - 1.0, Gz) && Gz > P.Z + 15.0 ? 1 : 0;
		Frozen += bFrozen ? 1 : 0;
		Awake += C->IsSimulatingPhysics() && C->RigidBodyIsAwake() ? 1 : 0;
		if (const FBodyInstance* Bi = C->GetBodyInstance())
		{
			Ccd += Bi->bUseCCD ? 1 : 0;
		}
		if (const UBodySetup* Bs = const_cast<UDynamicMeshComponent*>(C)->GetBodySetup())
		{
			Box += Bs->AggGeom.BoxElems.Num() > 0 ? 1 : 0;
			Hull += Bs->AggGeom.ConvexElems.Num() > 0 ? 1 : 0;
			for (const FKConvexElem& E : Bs->AggGeom.ConvexElems)
			{
				HullPts += E.VertexData.Num();
			}
		}
		Light += MassKg < 0.01f ? 1 : 0;
	};
	for (const FDebris& Db : Debris)
	{
		One(Db.Comp.Get(), Db.MassKg, Db.bFrozen, Db.MatId, Db.Mat);
	}
	for (const int32 R : FragRecs)
	{
		if (Damaged.IsValidIndex(R))
		{
			One(Damaged[R].Comp.Get(), Damaged[R].MassKg, false, Damaged[R].MatId, Damaged[R].Mat);
		}
	}
	UE_LOG(LogBRFrag, Display, TEXT("BRFRAG phys: pieces=%d awake=%d frozen=%d ccd=%d box=%d hull=%d hullPtsAvg=%.1f light(<10g)=%d underground_now=%d lost=%d small_debris=%d pending_bodies=%d vis_ignore_promote_sized=%d"), N, Awake, Frozen,
	       Ccd, Box, Hull, Hull > 0 ? static_cast<double>(HullPts) / Hull : 0.0, Light, Under, Lost, Small, Pending, VisIgnoreBig);
}

static TAutoConsoleVariable<float> CVarSpikeLogMs(TEXT("br.dest.SpikeLogMs"), 250.f,
	TEXT("CORE (P1): after a frame longer than this (ms) the simulating bodies are logged once (BRDEST spike: count, awake, "
	     "overlapping bound pairs, the most crowded / fastest / largest / most complex bodies); at most 20 per session. 0 = off."));

void UBRDestructionSubsystem::SpikeCheck()
{
	const double Wall = FPlatformTime::Seconds();
	const double DtMs = SpikeLastWall > 0.0 ? (Wall - SpikeLastWall) * 1000.0 : 0.0;
	SpikeLastWall = Wall;
	const float Th = CVarSpikeLogMs.GetValueOnGameThread();
	UWorld* W = GetWorld();
	if (Th <= 0.f || DtMs < Th || SpikeDumps >= 20 || Now - SpikeLastT < 0.2 || !W)
	{
		return;
	}
	++SpikeDumps;
	SpikeLastT = Now;
	TSet<const UPrimitiveComponent*> Ours;
	for (const FDebris& Db : Debris)
	{
		Ours.Add(Db.Comp.Get());
	}
	for (const int32 R : FragRecs)
	{
		if (Damaged.IsValidIndex(R))
		{
			Ours.Add(Damaged[R].Comp.Get());
		}
	}
	struct FB
	{
		const UPrimitiveComponent* C = nullptr;
		FBox Box;
		float Speed = 0.f, Mass = 0.f, R = 0.f;
		int32 Hulls = 0, Pts = 0, Prims = 0, Nb = 0;
		bool bAwake = false, bCcd = false, bOurs = false, bTri = false;
	};
	TArray<FB> Bs;
	int32 Awake = 0, AwakeOurs = 0;
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		UPrimitiveComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->IsSimulatingPhysics())
		{
			continue;
		}
		FB B;
		B.C = C;
		B.Box = C->Bounds.GetBox().ExpandBy(1.0);
		B.R = static_cast<float>(C->Bounds.SphereRadius);
		B.bAwake = C->RigidBodyIsAwake();
		B.bOurs = Ours.Contains(C);
		B.Speed = static_cast<float>(C->GetPhysicsLinearVelocity().Size() * 0.01);
		if (const FBodyInstance* Bi = C->GetBodyInstance())
		{
			B.bCcd = Bi->bUseCCD;
			B.Mass = Bi->GetBodyMass();
		}
		if (const UBodySetup* S = C->GetBodySetup())
		{
			B.Hulls = S->AggGeom.ConvexElems.Num();
			for (const FKConvexElem& E : S->AggGeom.ConvexElems)
			{
				B.Pts += E.VertexData.Num();
			}
			B.Prims = S->AggGeom.BoxElems.Num() + S->AggGeom.SphereElems.Num() + S->AggGeom.SphylElems.Num();
			B.bTri = S->GetCollisionTraceFlag() == CTF_UseComplexAsSimple;
		}
		Awake += B.bAwake ? 1 : 0;
		AwakeOurs += B.bAwake && B.bOurs ? 1 : 0;
		Bs.Add(B);
	}
	// overlapping bounds (sweep on X): every such pair is a broadphase pair (and a midphase) in Chaos
	Bs.Sort([](const FB& A, const FB& B) { return A.Box.Min.X < B.Box.Min.X; });
	int64 Pairs = 0, ActivePairs = 0;
	for (int32 I = 0; I < Bs.Num(); ++I)
	{
		for (int32 J = I + 1; J < Bs.Num() && Bs[J].Box.Min.X <= Bs[I].Box.Max.X; ++J)
		{
			if (Bs[I].Box.Intersect(Bs[J].Box))
			{
				++Pairs;
				ActivePairs += Bs[I].bAwake || Bs[J].bAwake ? 1 : 0;
				++Bs[I].Nb;
				++Bs[J].Nb;
			}
		}
	}
	auto Line = [](const FB& B)
	{
		const AActor* O = B.C->GetOwner();
		return FString::Printf(TEXT("%s/%s%s %s %.2f kg %.1f m/s r %.0f cm hulls %d pts %d prims %d%s%s nb %d at %s"), O ? *O->GetName() : TEXT("-"),
		                       *B.C->GetName(), B.bOurs ? TEXT(" (piece)") : TEXT(""), B.bAwake ? TEXT("awake") : TEXT("asleep"), B.Mass, B.Speed, B.R,
		                       B.Hulls, B.Pts, B.Prims, B.bTri ? TEXT(" TRIMESH") : TEXT(""), B.bCcd ? TEXT(" ccd") : TEXT(""), B.Nb,
		                       *B.C->Bounds.Origin.ToCompactString());
	};
	auto Top = [&](const TCHAR* What, TFunctionRef<float(const FB&)> Key)
	{
		TArray<int32> Ix;
		for (int32 I = 0; I < Bs.Num(); ++I)
		{
			Ix.Add(I);
		}
		Ix.Sort([&](int32 A, int32 B) { return Key(Bs[A]) > Key(Bs[B]); });
		for (int32 K = 0; K < FMath::Min(3, Ix.Num()); ++K)
		{
			UE_LOG(LogBRFrag, Display, TEXT("BRDEST spike   %s #%d: %s"), What, K + 1, *Line(Bs[Ix[K]]));
		}
	};
	UE_LOG(LogBRFrag, Display, TEXT("BRDEST spike %d: frame %.0f ms (Chaos step %.0f ms) at t %.1f s | simulating bodies %d (awake %d; pieces %d, awake %d) | overlapping bound pairs %lld (with an awake body %lld) | pending %d, last blast %.1f s ago"),
	       SpikeDumps, DtMs, PhysTimer.IsValid() ? FPlatformTime::ToMilliseconds64(PhysTimer->LastCycles.load(std::memory_order_relaxed)) : 0.0, Now, Bs.Num(), Awake, Ours.Num(), AwakeOurs, Pairs, ActivePairs, PendingBodies.Num(), Now - LastBlastT);
	Top(TEXT("crowded"), [](const FB& B) { return static_cast<float>(B.Nb); });
	Top(TEXT("fastest"), [](const FB& B) { return B.Speed; });
	Top(TEXT("largest"), [](const FB& B) { return B.R; });
	Top(TEXT("complex"), [](const FB& B) { return static_cast<float>(B.Pts + B.Prims * 8) + (B.bTri ? 1e6f : 0.f); });
	UE_LOG(LogBRFrag, Display, TEXT("BRDEST spike   (dump %.1f ms)"), (FPlatformTime::Seconds() - Wall) * 1000.0);
}

static TAutoConsoleVariable<int32> CVarPhysGuard(TEXT("br.dest.PhysGuard"), 1,
	TEXT("CORE (P1): 1 = a Chaos step longer than fragments.physics.guardStepMs calms (sleep, CCD off) and then thins (dust) the awake pieces; >= 2 = the same with this threshold in ms (tests); 0 = off (A/B). The step is timed either way (stats physmax_ms)."));

static TAutoConsoleVariable<int32> CVarAirDrag(TEXT("br.dest.AirDrag"), 1,
	TEXT("CORE (P1): 1 = fast pieces get air drag (fragments.physics.airDragK) and the runaway clamp (guardMaxSpeedMs); 0 = neither (A/B)."));

void UBRDestructionSubsystem::PhysGuardUnbind()
{
	UWorld* W = GetWorld();
	FPhysScene* Ps = W ? W->GetPhysicsScene() : nullptr;
	if (Ps && static_cast<const void*>(Ps) == PhysBoundScene)
	{
		if (Chaos::FPhysicsSolver* So = Ps->GetSolver())
		{
			So->RemovePreAdvanceCallback(PhysPreHandle);
			So->RemovePostAdvanceCallback(PhysPostHandle);
		}
	}
	PhysBoundScene = nullptr;
	PhysPreHandle.Reset();
	PhysPostHandle.Reset();
}

void UBRDestructionSubsystem::PhysGuardTick()
{
	UWorld* W = GetWorld();
	FPhysScene* Ps = W ? W->GetPhysicsScene() : nullptr;
	if (Ps && static_cast<const void*>(Ps) != PhysBoundScene)
	{
		PhysGuardUnbind();
		if (Chaos::FPhysicsSolver* So = Ps->GetSolver())
		{
			// the solver's own advance (physics thread): game-thread work during physics is not counted
			if (!PhysTimer.IsValid())
			{
				PhysTimer = MakeShared<FBRPhysTimer, ESPMode::ThreadSafe>();
			}
			TSharedPtr<FBRPhysTimer, ESPMode::ThreadSafe> Tm = PhysTimer;
			PhysPreHandle = So->AddPreAdvanceCallback(FSolverPreAdvance::FDelegate::CreateLambda([Tm](Chaos::FReal)
			{
				Tm->Start.store(FPlatformTime::Cycles64(), std::memory_order_relaxed);
			}));
			PhysPostHandle = So->AddPostAdvanceCallback(FSolverPostAdvance::FDelegate::CreateLambda([Tm](Chaos::FReal)
			{
				const uint64 S = Tm->Start.load(std::memory_order_relaxed);
				if (S != 0)
				{
					Tm->LastCycles.store(FPlatformTime::Cycles64() - S, std::memory_order_relaxed);
					Tm->Steps.fetch_add(1, std::memory_order_release);
				}
			}));
			PhysBoundScene = Ps;
		}
	}
	if (PhysTimer.IsValid())
	{
		const uint32 Steps = PhysTimer->Steps.load(std::memory_order_acquire);
		if (Steps != PhysStepsSeen)
		{
			PhysStepsSeen = Steps;
			PhysLastStepMs = FPlatformTime::ToMilliseconds64(PhysTimer->LastCycles.load(std::memory_order_relaxed));
			bPhysStepNew = true;
		}
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	// air drag + runaway clamp (P1: light chips thrown at 160-280 m/s by blasts flew 50-170 m+ and came down ~30 s later
	// somewhere in the level at ~150 m/s with CCD on). Every frame for 10 s after a blast or while something is fast, else
	// every 0.25 s
	if ((Cfg.AirDragK > 0.f || Cfg.PhysGuardMaxSpeedMs > 0.f) && CVarAirDrag.GetValueOnGameThread() != 0 && (bAirFast || Now - LastBlastT < 10.0 || Now - RunawayCheckT >= 0.25))
	{
		const double Dt = FMath::Clamp(Now - RunawayCheckT, 0.0, 0.25);
		RunawayCheckT = Now;
		bAirFast = false;
		const double Min2 = FMath::Square(Cfg.AirDragMinMs * 100.0);
		const double Cap = Cfg.PhysGuardMaxSpeedMs * 100.0;
		auto Air = [&](UDynamicMeshComponent* C, float RadiusCm, const FString& Name, FName MatId)
		{
			if (!C || !C->IsSimulatingPhysics() || !C->RigidBodyIsAwake())
			{
				return;
			}
			FVector V = C->GetPhysicsLinearVelocity();
			const double V2 = V.SizeSquared();
			if (V2 < Min2)
			{
				return;
			}
			bAirFast = true;
			double Sp = FMath::Sqrt(V2) * 0.01;   // m/s
			double NewSp = Sp;
			if (Cfg.PhysGuardMaxSpeedMs > 0.f && Sp > Cfg.PhysGuardMaxSpeedMs)
			{
				++Runaways;
				if (Runaways <= 20)
				{
					UE_LOG(LogBRFrag, Display, TEXT("BRDEST runaway piece %s [%s] r %.1f cm: %.0f m/s at %s -> clamped to %.0f m/s"), *Name, *MatId.ToString(), RadiusCm, Sp,
					       *C->Bounds.Origin.ToCompactString(), Cfg.PhysGuardMaxSpeedMs);
				}
				NewSp = Cfg.PhysGuardMaxSpeedMs;
			}
			const FBodyInstance* Bi = C->GetBodyInstance();
			const double M = Bi ? FMath::Max(0.001, static_cast<double>(Bi->GetBodyMass())) : 0.0;
			if (Cfg.AirDragK > 0.f && M > 0.0 && Dt > 0.0)
			{
				const double R = FMath::Max(0.002, RadiusCm * 0.01);
				const double K = Cfg.AirDragK * UE_DOUBLE_PI * R * R / M;   // 1/m
				NewSp = FMath::Max(static_cast<double>(Cfg.AirDragMinMs), NewSp / (1.0 + K * NewSp * Dt));   // exact for v' = -K v^2
			}
			if (NewSp < Sp - 0.01)
			{
				C->SetPhysicsLinearVelocity(V * (NewSp / Sp));
			}
		};
		for (const FDebris& Db : Debris)
		{
			Air(Db.Comp.Get(), Db.SizeCm, Db.Name, Db.MatId);
		}
		for (const int32 R : FragRecs)
		{
			if (Damaged.IsValidIndex(R))
			{
				Air(Damaged[R].Comp.Get(), Damaged[R].SizeCm, Damaged[R].Name, Damaged[R].MatId);
			}
		}
	}
	if (!bPhysStepNew)
	{
		return;
	}
	bPhysStepNew = false;
	if (Now < 5.0)
	{
		return;   // level start: streaming / first cooks land in the first steps
	}
	PhysMaxStepMs = FMath::Max(PhysMaxStepMs, PhysLastStepMs);
	// br.dest.PhysGuard: 0 off, 1 = guardStepMs, >= 2 = that threshold in ms (tests)
	const int32 Mode = CVarPhysGuard.GetValueOnGameThread();
	const float StepMs = Mode >= 2 ? static_cast<float>(Mode) : Cfg.PhysGuardStepMs;
	if (Mode == 0 || StepMs <= 0.f || PhysLastStepMs < StepMs)
	{
		PhysSlowSteps = 0;
		return;
	}
	++PhysSlowSteps;
	++PhysGuardActs;
	const double T0 = FPlatformTime::Seconds();
	// 1) calm: awake pieces that are not flying are put down (and stop sweeping)
	int32 Awake = 0, Slept = 0;
	struct FSmall
	{
		int32 DebrisIdx;
		float SizeCm;
	};
	TArray<FSmall> Small;
	const float Calm2 = FMath::Square(Cfg.PhysGuardCalmCmS);
	auto Calm = [&](UDynamicMeshComponent* C) -> bool
	{
		if (!C || !C->IsSimulatingPhysics() || !C->RigidBodyIsAwake())
		{
			return false;
		}
		++Awake;
		if (C->GetPhysicsLinearVelocity().SizeSquared() < Calm2)
		{
			if (FBodyInstance* Bi = C->GetBodyInstance())
			{
				if (Bi->bUseCCD)
				{
					Bi->SetUseCCD(false);
				}
			}
			C->PutRigidBodyToSleep();
			++Slept;
		}
		return true;
	};
	for (int32 I = 0; I < Debris.Num(); ++I)
	{
		FDebris& Db = Debris[I];
		if (Calm(Db.Comp.Get()))
		{
			Small.Add({I, Db.RuleCm()});
		}
	}
	for (const int32 R : FragRecs)
	{
		if (Damaged.IsValidIndex(R))
		{
			Calm(Damaged[R].Comp.Get());
		}
	}
	// 2) still slow on the next step: the smallest awake pieces go (the budget's dust path)
	int32 Dusted = 0;
	if (PhysSlowSteps >= 2 && Cfg.PhysGuardDustMax > 0 && Small.Num() > 0)
	{
		Small.Sort([](const FSmall& A, const FSmall& B) { return A.SizeCm < B.SizeCm; });
		TArray<int32> Gone;
		for (int32 K = 0; K < FMath::Min(Cfg.PhysGuardDustMax, Small.Num()); ++K)
		{
			const FDebris& Db = Debris[Small[K].DebrisIdx];
			if (UDynamicMeshComponent* C = Db.Comp.Get())
			{
				DustPiece(C, Db.Mat, Db.MatId, Db.SizeCm, Db.MassKg, false);
			}
			Gone.Add(Small[K].DebrisIdx);
			++Dusted;
		}
		Gone.Sort([](int32 A, int32 B) { return A > B; });
		for (const int32 I : Gone)
		{
			Debris.RemoveAt(I);
		}
		RemoveDebrisAt(INDEX_NONE);   // rebuild the index once
		Evicted += Dusted;
	}
	PhysGuardSlept += Slept;
	PhysGuardDusted += Dusted;
	UE_LOG(LogBRFrag, Display, TEXT("BRDEST physguard: Chaos step %.0f ms (slow x%d) | awake pieces %d: %d put to sleep, %d dusted | %.2f ms"), PhysLastStepMs, PhysSlowSteps, Awake,
	       Slept, Dusted, (FPlatformTime::Seconds() - T0) * 1000.0);
}

// CORE P1 test: br.dest.TestRunaway <count> <speed m/s> <x> <y> <z> [dx dy dz] -- the smallest pieces are put at x y z
// (spread 30 cm) and thrown along dx dy dz (default straight down): what a light chip thrown up by a blast does when it
// comes back down half a minute later (Chaos step time: stats physmax_ms, BRDEST spike / physguard lines)
static FAutoConsoleCommandWithWorldAndArgs GBrDestTestRunaway(TEXT("br.dest.TestRunaway"), TEXT("br.dest.TestRunaway <count> <speed m/s> <x> <y> <z> [dx dy dz]: throws the smallest pieces from there (P1 test)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (!D || A.Num() < 5)
		{
			return;
		}
		const FVector Dir = A.Num() >= 8 ? FVector(FCString::Atod(*A[5]), FCString::Atod(*A[6]), FCString::Atod(*A[7])) : FVector(0, 0, -1);
		D->TestRunaway(FCString::Atoi(*A[0]), FCString::Atof(*A[1]), FVector(FCString::Atod(*A[2]), FCString::Atod(*A[3]), FCString::Atod(*A[4])), Dir);
	}));

void UBRDestructionSubsystem::TestRunaway(int32 Count, float SpeedMs, const FVector& At, const FVector& Dir)
{
	TArray<int32> Ix;
	for (int32 I = 0; I < Debris.Num(); ++I)
	{
		UDynamicMeshComponent* C = Debris[I].Comp.Get();
		if (C && C->IsSimulatingPhysics() && C->IsVisible())
		{
			Ix.Add(I);
		}
	}
	Ix.Sort([this](int32 L, int32 R) { return Debris[L].SizeCm < Debris[R].SizeCm; });
	const FVector U = Dir.GetSafeNormal(UE_SMALL_NUMBER, FVector(0, 0, -1));
	int32 N = 0;
	for (int32 K = 0; K < FMath::Min(Count, Ix.Num()); ++K)
	{
		FDebris& Db = Debris[Ix[K]];
		UDynamicMeshComponent* C = Db.Comp.Get();
		const FVector P = At + FVector(FMath::FRandRange(-30.0, 30.0), FMath::FRandRange(-30.0, 30.0), FMath::FRandRange(-30.0, 30.0));
		C->SetWorldLocation(P, false, nullptr, ETeleportType::TeleportPhysics);
		C->WakeAllRigidBodies();
		C->SetPhysicsLinearVelocity(U * SpeedMs * 100.0);
		++N;
	}
	UE_LOG(LogBRFrag, Display, TEXT("BRDEST TestRunaway: %d pieces from %s at %.0f m/s along %s"), N, *At.ToCompactString(), SpeedMs, *U.ToCompactString());
}

void UBRDestructionSubsystem::LogHiddenInstances() const
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	int32 NComp = 0, NInst = 0, NHidden = 0;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (const UInstancedStaticMeshComponent* I : Isms)
		{
			// pooled FX instances (BRFxSubsystem FxIsm_*) park at scale 1e-3 by design
			if (!I || I->GetName().StartsWith(TEXT("FxIsm")))
			{
				continue;
			}
			++NComp;
			for (int32 K = 0; K < I->GetInstanceCount(); ++K)
			{
				FTransform T;
				if (!I->GetInstanceTransform(K, T, false))
				{
					continue;
				}
				++NInst;
				if (T.GetScale3D().GetAbsMax() < 0.01)
				{
					if (NHidden < 40)
					{
						UE_LOG(LogBRFrag, Display, TEXT("BRDEST hidden: %s / %s #%d at %s scale %s"), *It->GetName(), *I->GetName(), K, *T.GetLocation().ToString(),
						       *T.GetScale3D().ToString());
					}
					++NHidden;
				}
			}
		}
	}
	UE_LOG(LogBRFrag, Display, TEXT("BRDEST hidden instances (level, FX pools excluded): %d of %d (%d ISM components)"), NHidden, NInst, NComp);
}

FVector UBRDestructionSubsystem::GroundSafeImpulse(UPrimitiveComponent* C, const FVector& ImpulseKgCmS, float MassKg) const
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (!C || !Cfg.bFragments || !BRDestPipe::PiecePhysBit(256))
	{
		return ImpulseKgCmS;
	}
	const double M = FMath::Max(0.002, static_cast<double>(MassKg));
	FVector Out = ImpulseKgCmS;
	// QA i2 / i3 (#55, #74-#81): 3-7 cm children 3-4.5 m under the landscape. A blast above a resting piece (or a round
	// fired down at it) pushed it into the heightfield at tens of m/s: a heightfield has no thickness, one step later the
	// piece is below it and falls for ever. The ground takes the part of the push that points into it.
	const double MaxI = static_cast<double>(Cfg.PushMaxDvMs) * 100.0 * M;
	if (Out.SizeSquared() > MaxI * MaxI)
	{
		Out = Out.GetSafeNormal() * MaxI;
	}
	const FBoxSphereBounds& B = C->Bounds;
	if (Out.Z < 0.0)
	{
		const double Drop = -Out.Z / M / 60.0;   // cm in one 1/60 s step
		double Gz = 0.0;
		if (LandscapeZ(B.Origin, B.Origin.Z + B.BoxExtent.Z + 50.0, B.Origin.Z - B.BoxExtent.Z - 20.0 - 2.0 * Drop, Gz))
		{
			Out.Z = 0.15 * -Out.Z;   // a little bounce off the ground instead
		}
	}
	const double Dv = Out.Size() / M;   // cm/s
	if (FBodyInstance* Bi = C->GetBodyInstance())
	{
		if (!Bi->bUseCCD && Dv / 60.0 > Cfg.CcdTravelFrac * FMath::Max(0.5, B.SphereRadius))
		{
			Bi->SetUseCCD(true);
		}
	}
	return Out;
}

// CORE follow-up (damage memory through hibernation, BOOM 16:19): br.dest.TestHibernate hibernates the promoted piece with
// the most hits and promotes it again at once; both BRFRAG lines show what it remembers (hits, J, origin tris, mesh hit log)
static FAutoConsoleCommandWithWorldAndArgs GBrDestTestHibernate(TEXT("br.dest.TestHibernate"), TEXT("Hibernates the most-hit promoted piece and promotes it again (logs its damage memory)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->TestHibernate();
		}
	}));

void UBRDestructionSubsystem::TestHibernate()
{
	int32 Best = INDEX_NONE;
	for (const int32 R : FragRecs)
	{
		if (Damaged.IsValidIndex(R) && !Damaged[R].Job.IsValid() && Damaged[R].Queue.Num() == 0 && (Best == INDEX_NONE || Damaged[R].Hits > Damaged[Best].Hits))
		{
			Best = R;
		}
	}
	if (Best == INDEX_NONE)
	{
		UE_LOG(LogBRFrag, Warning, TEXT("BRFRAG testhibernate: no idle promoted piece"));
		return;
	}
	UDynamicMeshComponent* C = Damaged[Best].Comp.Get();
	const int32 HitLog = C && C->GetMesh() ? BRMeshOps::GetRecordedHitCount(*C->GetMesh()) : -1;
	UE_LOG(LogBRFrag, Display, TEXT("BRFRAG testhibernate %s: before: %d hits %.0f J, origin %d tris, %d tris now, mesh hit log %d"), *Damaged[Best].Name, Damaged[Best].Hits,
	       Damaged[Best].DepositedJ, Damaged[Best].OriginTris, C && C->GetMesh() ? C->GetMesh()->TriangleCount() : -1, HitLog);
	HibernateRec(Best);
	const int32* Di = C ? DebrisIndex.Find(FObjectKey(C)) : nullptr;
	if (!Di)
	{
		UE_LOG(LogBRFrag, Warning, TEXT("BRFRAG testhibernate: piece not found after hibernation"));
		return;
	}
	UE_LOG(LogBRFrag, Display, TEXT("BRFRAG testhibernate: hibernated as debris %d (hits %d, %.0f J) -> promoting again"), *Di, Debris[*Di].Hits, Debris[*Di].DepositedJ);
	PromoteDebris(*Di);   // logs "BRFRAG promote ... memory: N hits ..."
}

// ─── round 3: sleep passes, async-cooked piece bodies, preload ─────────────────────────────────────────────────────────
void UBRDestructionSubsystem::SleepPass(float LinCmS, bool bPostBlast)
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	for (FDebris& D : Debris)
	{
		UDynamicMeshComponent* C = D.Comp.Get();
		if (!C || D.bFrozen || !C->IsSimulatingPhysics() || !C->RigidBodyIsAwake())
		{
			D.bSlowLast = false;
			continue;
		}
		// small debris may be put down sooner: nobody sees gravel settle the last few cm/s
		const float Lin = bPostBlast && D.SizeCm < Cfg.SmallDebrisCm ? LinCmS * 1.5f : LinCmS;
		const FVector V = C->GetPhysicsLinearVelocity();
		const bool bSlow = V.SizeSquared() < FMath::Square(Lin) && C->GetPhysicsAngularVelocityInRadians().SizeSquared() < (bPostBlast ? 1.0 : 0.36);
		if (bSlow && D.bSlowLast)
		{
			// FLOAT: a slow piece in mid-air (the apex of its flight) must not sleep: only one that touches something
			if (FloatFixOn() && (SupportChecksLeft <= 0 || (--SupportChecksLeft, !PieceSupported(C))))
			{
				++FloatSleepDeferred;   // asked again next pass (no budget left: also next pass)
			}
			else
			{
				C->PutRigidBodyToSleep();
				D.bSlowLast = false;
				PostBlastSlept += bPostBlast ? 1 : 0;
			}
		}
		else
		{
			D.bSlowLast = bSlow;
		}
		if (!bPostBlast)
		{
			// CCD sweeps every step: big pieces drop it once slow (small ones keep it: Chaos sweeps only bodies that move more
			// than a fraction of their bounds per step, so it costs ~nothing on a resting chip, and a sliding chip needs it)
			if (FBodyInstance* Bi = C->GetBodyInstance())
			{
				const double Sp = V.Size();
				if (Bi->bUseCCD && D.SizeCm >= Cfg.CcdRadiusCm && Sp < Cfg.CcdOffBelowCmS && Sp / 60.0 < 0.5 * Cfg.CcdTravelFrac * FMath::Max(1.0, static_cast<double>(D.SizeCm)))
				{
					Bi->SetUseCCD(false);
				}
			}
		}
	}
}

void UBRDestructionSubsystem::TickPendingBodies()
{
	for (int32 K = PendingBodies.Num() - 1; K >= 0; --K)
	{
		FPendingBody& Pb = PendingBodies[K];
		UDynamicMeshComponent* C = Pb.Comp.Get();
		// gone or dusted meanwhile (DeferDestroy hides it): nothing to create
		if (!C || C->IsBeingDestroyed() || !C->IsVisible())
		{
			PendingBodies.RemoveAtSwap(K, EAllowShrinking::No);
			continue;
		}
		const UBodySetup* Bs = C->GetBodySetup();
		const bool bCooked = Bs && Bs->AggGeom.ConvexElems.Num() > 0 && Bs->AggGeom.ConvexElems[0].GetChaosConvexMesh().IsValid();
		if (!bCooked)
		{
			if (Now - Pb.T < 1.0)
			{
				continue;
			}
			// the async cook never landed (aborted / failed): cook it here once
			C->bUseAsyncCooking = false;
			C->UpdateCollision(false);
			++AsyncCookFallbacks;
		}
		else
		{
			++AsyncCooked;
		}
		C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		if (!C->GetBodyInstance() || !C->GetBodyInstance()->IsValidBodyInstance())
		{
			C->RecreatePhysicsState();
		}
		const int32* Di = DebrisIndex.Find(FObjectKey(C));
		if (!Di || !Debris[*Di].bFrozen)   // (frozen by the budget meanwhile: a static body that still stops bullets)
		{
			C->SetSimulatePhysics(true);
			C->SetPhysicsLinearVelocity(Pb.Vel);
			C->SetPhysicsAngularVelocityInRadians(Pb.AngVel);
		}
		PendingBodies.RemoveAtSwap(K, EAllowShrinking::No);
	}
}

void UBRDestructionSubsystem::PreloadAssets()
{
	// QA t_sus_med: a synchronous load of 11-27 ms at the first blasts. Everything this subsystem (and BRDestFx /
	// BRDamageSurface, which it drives) loads by path on first use is loaded here, at the first world tick
	const double T0 = FSec();
	auto Keep = [this](UObject* O)
	{
		if (O)
		{
			Preloaded.AddUnique(O);
		}
	};
	Keep(LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Range/Materials/M_BR_PBR.M_BR_PBR"), nullptr, LOAD_NoWarn | LOAD_Quiet));
	Keep(LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal"), nullptr, LOAD_NoWarn | LOAD_Quiet));
	const IAssetRegistry& Ar = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	int32 N = 0, NSkip = 0;
	for (const TCHAR* Dir : {TEXT("/Game/BRDestruction/FX"), TEXT("/Game/BRDestruction/Surface")})
	{
		TArray<FAssetData> As;
		Ar.GetAssetsByPath(FName(Dir), As, true);
		for (const FAssetData& A : As)
		{
			if (A.AssetClassPath.GetAssetName().ToString().Contains(TEXT("Material")))
			{
				// W12 DEST: not the superseded v1 damage wraps (M_BRS_Wrap_* / MI_BRS_WrapDef*: surface.json maps every wrap
				// to the v2 set). Loading them only made them fail to compile on SM6 (16 LogMaterial warnings per run).
				// destruction.json preload.skipPrefixes [] = load every material again (old).
				const FString Nm = A.AssetName.ToString();
				bool bSkip = false;
				for (const FString& Pre : BRDestCfg::Get().PreloadSkip)
				{
					bSkip |= !Pre.IsEmpty() && Nm.StartsWith(Pre);
				}
				if (bSkip)
				{
					++NSkip;
					continue;
				}
				Keep(A.GetAsset());
				++N;
			}
		}
	}
	// the debris physical materials of every material with a destruction archetype are created now, not at a blast
	for (int32 K = 0; K <= static_cast<int32>(EBRDestMat::Soil); ++K)
	{
		DebrisPhysMaterial(BRData::ResolveMaterial(NAME_None, static_cast<EBRDestMat>(K)));
	}
	UE_LOG(LogBRFrag, Log, TEXT("BRDEST preload: %d assets kept (%d destruction FX / surface materials, %d superseded skipped), %.1f ms"), Preloaded.Num(), N, NSkip,
	       (FSec() - T0) * 1000.0);
}

// ─── round 4: settled crumbs -> one render-only mesh per cell ──────────────────────────────────────────────────────────
// QA F1 (Medium): the 1 % low is render-thread bound with ~1,600 live pieces (worst 1 %: RT 42 ms). Most of them are
// crumbs below frag.promoteCm that will never break again (a hit only crushes them). Once such a crumb has been asleep /
// frozen for fragments.bake.settleS it is appended (world-space triangles, normals, UV0, material slot) to the static,
// collision-free mesh of its 4 m cell and its own component goes away: one proxy per cell instead of one per crumb.
// Bigger pieces (still breakable) and moving pieces are never baked. Key H removes the cells.
void UBRDestructionSubsystem::BakePass()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (!Cfg.bFragments || !Cfg.bBake || Debris.Num() == 0)
	{
		return;
	}
	struct FItem
	{
		int32 Idx;
		FIntVector Cell;
	};
	TArray<FItem> Items;
	for (int32 I = 0; I < Debris.Num() && Items.Num() < Cfg.BakeMaxPerPass; ++I)
	{
		FDebris& Db = Debris[I];
		UDynamicMeshComponent* C = Db.Comp.Get();
		if (!C || C->IsBeingDestroyed() || !C->IsVisible() || C->GetCollisionEnabled() == ECollisionEnabled::NoCollision || !C->GetMesh())
		{
			continue;
		}
		const bool bRest = Db.bFrozen || (C->IsSimulatingPhysics() && !C->RigidBodyIsAwake());
		if (!bRest)
		{
			Db.AsleepSince = -1.0;
			continue;
		}
		if (Db.AsleepSince < 0.0)
		{
			Db.AsleepSince = Now;
			continue;
		}
		if (Now - Db.AsleepSince < Cfg.BakeSettleS)
		{
			continue;
		}
		const FFragParams Fp = FragParams(BRData::ResolveMaterial(Db.MatId, Db.Mat));
		if (Db.RuleCm() >= Fp.PromoteCm)
		{
			continue;   // still breakable: stays a piece
		}
		if (FloatFixOn())
		{
			// FLOAT: a baked crumb has no body any more: only one that rests on the world (not on another piece) is baked,
			// and it comes back as a body when WakeRegion finds nothing under it
			bool bStatic = false;
			if (Now < Db.BakeRecheckT || SupportChecksLeft <= 0)
			{
				continue;
			}
			--SupportChecksLeft;
			if (!PieceSupported(C, nullptr, nullptr, &bStatic) || !bStatic)
			{
				Db.BakeRecheckT = Now + 3.0;
				continue;
			}
		}
		const FVector P = C->Bounds.Origin;
		const FIntVector Cell(FMath::FloorToInt(P.X / Cfg.BakeCellCm), FMath::FloorToInt(P.Y / Cfg.BakeCellCm), FMath::FloorToInt(P.Z / Cfg.BakeCellCm));
		const FBakeCell* Bc = BakeCells.Find(Cell);
		if (Bc && Bc->Tris + C->GetMesh()->TriangleCount() > Cfg.BakeMaxTrisPerCell)
		{
			continue;   // cell full: the crumb stays a piece (budget / eviction as before)
		}
		Items.Add({I, Cell});
	}
	if (Items.Num() == 0)
	{
		return;
	}
	// a few cells per pass (each update re-uploads that cell's mesh)
	TArray<FIntVector> Cells;
	for (const FItem& It : Items)
	{
		if (!Cells.Contains(It.Cell))
		{
			if (Cells.Num() >= Cfg.BakeMaxCellUpdatesPerPass)
			{
				continue;
			}
			Cells.Add(It.Cell);
		}
	}
	const double T0 = FSec();
	TArray<int32> Gone;
	AActor* HostA = GetHost();
	for (const FIntVector& Key : Cells)
	{
		FBakeCell& Bc = BakeCells.FindOrAdd(Key);
		const FVector Origin = FVector(Key) * Cfg.BakeCellCm;
		UDynamicMeshComponent* Cc = Bc.Comp.Get();
		if (!Cc)
		{
			if (!HostA)
			{
				continue;
			}
			Cc = NewObject<UDynamicMeshComponent>(HostA, NAME_None, RF_Transient);
			Cc->SetMobility(EComponentMobility::Movable);
			Cc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Cc->SetCastShadow(false);
			Cc->bAffectDistanceFieldLighting = false;
			Cc->LDMaxDrawDistance = Cfg.BakeCullCm;
			Cc->CachedMaxDrawDistance = Cfg.BakeCullCm;
			Cc->SetWorldTransform(FTransform(Origin));
			Cc->SetTangentsType(EDynamicMeshComponentTangentsMode::NoTangents);
			FDynamicMesh3 Empty;
			Empty.EnableAttributes();
			Empty.Attributes()->EnableMaterialID();
			Cc->SetMesh(MoveTemp(Empty));
			BRDestPipe::SetupDrawPath(Cc, false);
			Cc->RegisterComponent();
			HostA->AddInstanceComponent(Cc);
			Bc.Comp = Cc;
			Bc.Mats.Reset();
		}
		bool bMatsChanged = false;
		Cc->EditMesh([&](FDynamicMesh3& Out)
		{
			if (!Out.HasAttributes())
			{
				Out.EnableAttributes();
			}
			if (!Out.Attributes()->HasMaterialID())
			{
				Out.Attributes()->EnableMaterialID();
			}
			FDynamicMeshUVOverlay* Uv = Out.Attributes()->PrimaryUV();
			FDynamicMeshNormalOverlay* Nm = Out.Attributes()->PrimaryNormals();
			FDynamicMeshMaterialAttribute* Ma = Out.Attributes()->GetMaterialID();
			for (const FItem& It : Items)
			{
				if (It.Cell != Key)
				{
					continue;
				}
				FDebris& Db = Debris[It.Idx];
				FBakedPiece Bp;
				Bp.Box = Debris[It.Idx].Comp.IsValid() ? Debris[It.Idx].Comp->Bounds.GetBox() : FBox(ForceInit);
				Bp.MatId = Db.MatId;
				Bp.Mat = Db.Mat;
				Bp.MassKg = Db.MassKg;
				Bp.SizeCm = Db.SizeCm;
				Bp.Depth = Db.Depth;
				UDynamicMeshComponent* C = Db.Comp.Get();
				const FDynamicMesh3* M = C ? C->GetMesh() : nullptr;
				if (!M)
				{
					continue;
				}
				const FTransform Xf = C->GetComponentTransform();
				const FDynamicMeshUVOverlay* Pu = M->HasAttributes() && M->Attributes()->NumUVLayers() > 0 ? M->Attributes()->GetUVLayer(0) : nullptr;
				const FDynamicMeshNormalOverlay* Pn = M->HasAttributes() ? M->Attributes()->PrimaryNormals() : nullptr;
				const FDynamicMeshMaterialAttribute* Pm = M->HasAttributes() && M->Attributes()->HasMaterialID() ? M->Attributes()->GetMaterialID() : nullptr;
				// the piece's materials -> cell slots (a per-piece MID is baked as its parent: crumbs carry no marks)
				TArray<int32> SlotOf;
				for (int32 S = 0; S < FMath::Max(1, C->GetNumMaterials()); ++S)
				{
					UMaterialInterface* Mi = C->GetMaterial(S);
					if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Mi))
					{
						if (Mid->Parent && !InteriorMids.Contains(Mid))
						{
							Mi = Mid->Parent;
						}
					}
					Bp.PieceMats.Add(Mi);
					int32 Slot = Bc.Mats.IndexOfByKey(Mi);
					if (Slot == INDEX_NONE)
					{
						Slot = Bc.Mats.Add(Mi);
						bMatsChanged = true;
					}
					SlotOf.Add(Slot);
				}
				for (const int32 T : M->TriangleIndicesItr())
				{
					const FIndex3i Tv = M->GetTriangle(T);
					const int32 A = Out.AppendVertex(Xf.TransformPosition(FVector(M->GetVertex(Tv.A))) - Origin);
					const int32 B = Out.AppendVertex(Xf.TransformPosition(FVector(M->GetVertex(Tv.B))) - Origin);
					const int32 Cv = Out.AppendVertex(Xf.TransformPosition(FVector(M->GetVertex(Tv.C))) - Origin);
					const int32 Nt = Out.AppendTriangle(A, B, Cv);
					if (Nt < 0)
					{
						continue;
					}
					FVector2f U0(0, 0), U1(0, 0), U2(0, 0);
					if (Pu && Pu->IsSetTriangle(T))
					{
						Pu->GetTriElements(T, U0, U1, U2);
					}
					Uv->SetTriangle(Nt, FIndex3i(Uv->AppendElement(U0), Uv->AppendElement(U1), Uv->AppendElement(U2)));
					FVector3f N0, N1, N2;
					if (Pn && Pn->IsSetTriangle(T))
					{
						Pn->GetTriElements(T, N0, N1, N2);
					}
					else
					{
						N0 = N1 = N2 = FVector3f(M->GetTriNormal(T));
					}
					auto Rot = [&Xf](const FVector3f& V) { return FVector3f(Xf.TransformVectorNoScale(FVector(V)).GetSafeNormal()); };
					Nm->SetTriangle(Nt, FIndex3i(Nm->AppendElement(Rot(N0)), Nm->AppendElement(Rot(N1)), Nm->AppendElement(Rot(N2))));
					const int32 Src = Pm ? Pm->GetValue(T) : 0;
					Ma->SetValue(Nt, SlotOf.IsValidIndex(Src) ? SlotOf[Src] : SlotOf[0]);
					Bp.Tris.Add(Nt);
					Bp.TriSlot.Add(static_cast<uint8>(FMath::Clamp(SlotOf.IsValidIndex(Src) ? Src : 0, 0, 255)));
				}
				Bc.Tris = Out.TriangleCount();
				++Bc.Pieces;
				Bc.Items.Add(MoveTemp(Bp));
				Gone.Add(It.Idx);
			}
		});
		if (bMatsChanged)
		{
			TArray<UMaterialInterface*> Ms;
			for (const TObjectPtr<UMaterialInterface>& Mi : Bc.Mats)
			{
				Ms.Add(Mi.Get());
			}
			Cc->ConfigureMaterialSet(Ms);
		}
	}
	if (Gone.Num() == 0)
	{
		return;
	}
	Gone.Sort([](int32 L, int32 R) { return L > R; });
	for (const int32 I : Gone)
	{
		if (UDynamicMeshComponent* C = Debris[I].Comp.Get())
		{
			OnFragmentReplaced.Broadcast(C, nullptr);
			DeferDestroy(C, 0.0);   // its triangles live on in the cell mesh
		}
		Debris.RemoveAt(I);
		++BakedPieces;
	}
	RemoveDebrisAt(INDEX_NONE);
	UE_LOG(LogBRFrag, Verbose, TEXT("BRFRAG bake: %d crumbs into %d cells (%.2f ms)"), Gone.Num(), Cells.Num(), (FSec() - T0) * 1000.0);
}

void UBRDestructionSubsystem::ResetBake()
{
	for (TPair<FIntVector, FBakeCell>& K : BakeCells)
	{
		if (UDynamicMeshComponent* C = K.Value.Comp.Get())
		{
			C->DestroyComponent();
		}
	}
	BakeCells.Reset();
}

// ─── round 5: moving static meshes out of the distance-field scene ─────────────────────────────────────────────────────
// QA F2 (Insights, Medium): the render-thread spikes (60-80 ms, to 350) spend ~31 ms in PrepareDistanceFieldScene
// (UpdateDistanceFieldObjectBuffers 18-20 + GlobalDistanceFieldUpdate 11-13) while the GPU idles. Every primitive WITH a
// mesh distance field that moves re-dirties its object buffer entry and the global SDF clipmaps every frame. Movable
// static meshes (props, swinging plates, BOOM's stand boards / jars, spawned objects) are tracked; one that moves (or is
// an awake simulating body) leaves the DF scene -- one change, at most fragments.df.perFrame per frame -- and comes back
// after it has rested fragments.df.restoreAfterS. Pieces / replacements are dynamic meshes without a mesh DF anyway.
static TAutoConsoleVariable<int32> CVarIsmMarkDirty(TEXT("br.dest.IsmMarkDirty"), 1,
	TEXT("CORE round 5: 1 (default; QA F3 measured it BETTER) = ISM instance hides / restores rebuild the whole component, 0 = incremental instance updates (experiment)."));

bool UBRDestructionSubsystem::IsmFullRebuild()
{
	return CVarIsmMarkDirty.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarDfGuard(TEXT("br.dest.DfGuard"), 0, TEXT("CORE round 5: moving static meshes leave the distance-field scene while they move (1, experiment) or not (0, default: QA F3 measured 1 as worse)."));

void UBRDestructionSubsystem::DfTrackComp(UPrimitiveComponent* C)
{
	UStaticMeshComponent* S = Cast<UStaticMeshComponent>(C);
	if (!S || S->Mobility != EComponentMobility::Movable || !S->bAffectDistanceFieldLighting || !S->GetStaticMesh() || S->IsA<UInstancedStaticMeshComponent>())
	{
		return;
	}
	for (const FDfTrack& T : DfTracked)
	{
		if (T.C.Get() == C)
		{
			return;
		}
	}
	FDfTrack T;
	T.C = C;
	T.LastPos = C->GetComponentLocation();
	T.LastMoveT = Now;
	DfTracked.Add(T);
}

void UBRDestructionSubsystem::DfInit()
{
	bDfInit = true;
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		TInlineComponentArray<UStaticMeshComponent*> Ss(*It);
		for (UStaticMeshComponent* S : Ss)
		{
			DfTrackComp(S);
		}
	}
	DfSpawnHandle = W->AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateWeakLambda(this, [this](AActor* A)
	{
		if (!A)
		{
			return;
		}
		TInlineComponentArray<UStaticMeshComponent*> Ss(A);
		for (UStaticMeshComponent* S : Ss)
		{
			DfTrackComp(S);
		}
	}));
	UE_LOG(LogBRFrag, Log, TEXT("BRDEST df guard: %d movable static meshes with distance fields tracked"), DfTracked.Num());
}

void UBRDestructionSubsystem::ExcludeFromDistanceFields(UPrimitiveComponent* C)
{
	if (!C || !C->bAffectDistanceFieldLighting || CVarDfGuard.GetValueOnGameThread() == 0)
	{
		return;
	}
	for (const FDfOp& Op : DfOps)
	{
		if (Op.C.Get() == C && Op.bExclude)
		{
			return;
		}
	}
	FDfOp Op;
	Op.C = C;
	Op.bExclude = true;
	DfOps.Add(Op);
	DfTrackComp(C);   // so that it comes back once it rests
	for (FDfTrack& T : DfTracked)
	{
		if (T.C.Get() == C)
		{
			T.bExcluded = true;
			T.LastMoveT = Now;
		}
	}
}

void UBRDestructionSubsystem::DfPass()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (CVarDfGuard.GetValueOnGameThread() == 0)
	{
		return;
	}
	for (int32 K = DfTracked.Num() - 1; K >= 0; --K)
	{
		FDfTrack& T = DfTracked[K];
		UPrimitiveComponent* C = T.C.Get();
		if (!C || C->IsBeingDestroyed() || !C->IsRegistered())
		{
			DfTracked.RemoveAtSwap(K, EAllowShrinking::No);
			continue;
		}
		const FVector P = C->GetComponentLocation();
		const bool bMoving = FVector::DistSquared(P, T.LastPos) > FMath::Square(Cfg.DfMoveCm) || (C->IsSimulatingPhysics() && C->RigidBodyIsAwake());
		T.LastPos = P;
		if (bMoving)
		{
			T.LastMoveT = Now;
			if (!T.bExcluded && C->bAffectDistanceFieldLighting)
			{
				FDfOp Op;
				Op.C = C;
				Op.bExclude = true;
				DfOps.Add(Op);
				T.bExcluded = true;
			}
		}
		else if (T.bExcluded && Now - T.LastMoveT > Cfg.DfRestoreAfterS && C->IsVisible())
		{
			FDfOp Op;
			Op.C = C;
			Op.bExclude = false;
			DfOps.Add(Op);
			T.bExcluded = false;
		}
	}
}

void UBRDestructionSubsystem::DfTick()
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (!bDfInit)
	{
		DfInit();
	}
	int32 N = 0;
	while (DfOps.Num() > 0 && N < Cfg.DfPerFrame)
	{
		const FDfOp Op = DfOps[0];
		DfOps.RemoveAt(0, 1, EAllowShrinking::No);
		UPrimitiveComponent* C = Op.C.Get();
		if (!C || C->IsBeingDestroyed() || C->bAffectDistanceFieldLighting == !Op.bExclude)
		{
			continue;
		}
		C->SetAffectDistanceFieldLighting(!Op.bExclude);   // one render-state change
		Op.bExclude ? ++DfExclusions : ++DfRestores;
		++N;
	}
}

void UBRDestructionSubsystem::DfResetAll()
{
	// key H: everything back in the DF scene (spread like any other change)
	for (FDfTrack& T : DfTracked)
	{
		UPrimitiveComponent* C = T.C.Get();
		if (C && T.bExcluded)
		{
			FDfOp Op;
			Op.C = C;
			Op.bExclude = false;
			DfOps.Add(Op);
			T.bExcluded = false;
			T.LastPos = C->GetComponentLocation();
		}
	}
}
