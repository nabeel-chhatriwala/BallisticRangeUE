// SUBSTRATE: UBRDestructionSubsystem core -- bullet hits, momentum, damage dispatch to BRMeshOps, debris budget, reset,
// world preparation (query collision for clutter), console tools. Geometry: BRDestructionSubsystem_Mesh.cpp,
// blast: BRDestructionSubsystem_Blast.cpp, classification: BRDestructionClassify.cpp.
#include "Destruction/BRDestructionSubsystem.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRMeshOps.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRRangeTargets.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "Destruction/BRDestructionSubsystem_Pipe.h"
#include "Destruction/BRDamageSurface.h"
#include "Destruction/BRCoverage.h"   // COVERAGE hooks H1 / R1 (wave 3)
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Perf/BRPerfGovernor.h"
#include "TerrainDig/BRTerrainDigSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRDest, Log, All);

static TAutoConsoleVariable<int32> CVarDestEnable(TEXT("br.dest.Enable"), 1, TEXT("Destruction of level objects by bullets (0 = off)."));
static TAutoConsoleVariable<int32> CVarDestLog(TEXT("br.dest.Log"), 1, TEXT("Per-hit destruction log lines (classification, thickness, penetration, timings)."));
static TAutoConsoleVariable<float> CVarDestBudgetScale(TEXT("br.dest.BudgetScale"), -1.f,
	TEXT("CORE (wave 3): piece budget scale override for tests (-1 = UBRPerfGovernor::GetBudgetScale(); e.g. 0.05 forces eviction to dust)."));

namespace
{
/** Stand-in terminal ballistics while BRMeshOps::Penetrate is a stub: depth ~ K sqrt(E / 1 kJ) sqrt(7.62 mm / d). */
FBRPenetration FallbackPenetrate(EBRDestMat M, const FBRDestHit& B, float ThickCm)
{
	const float K = BRDestCfg::Get().FallbackK[static_cast<int32>(M)];
	const float Dmm = FMath::Max(1.f, B.DiameterM * 1000.f);
	const float Depth = K * FMath::Sqrt(FMath::Max(0.f, B.EnergyJ) / 1000.f) * FMath::Sqrt(7.62f / Dmm);
	FBRPenetration P;
	P.bPerforates = ThickCm < Depth;
	P.DepthCm = FMath::Min(Depth, ThickCm);
	P.ExitSpeedMs = P.bPerforates ? B.SpeedMs * FMath::Sqrt(FMath::Max(0.f, 1.f - ThickCm / Depth)) : 0.f;
	P.DepositedJ = FMath::Max(0.f, B.EnergyJ - 0.5f * B.MassKg * P.ExitSpeedMs * P.ExitSpeedMs);
	P.EntryRadiusCm = Dmm * 0.05f * (M == EBRDestMat::Glass ? 6.f : (M == EBRDestMat::Concrete || M == EBRDestMat::Stone ? 4.f : 0.6f));
	P.ExitRadiusCm = P.EntryRadiusCm * (M == EBRDestMat::Wood || M == EBRDestMat::Concrete ? 2.5f : 1.2f);
	return P;
}

/** Small random yaw / pitch of a bullet leaving a barrier: more for big speed loss and oblique entry. */
FVector Deflect(const FVector& Dir, const FVector& Normal, float SpeedIn, float SpeedOut, EBRDestMat M, const BRDestCfg::FCfg& Cfg)
{
	const float Loss = SpeedIn > 1.f ? FMath::Clamp(1.f - SpeedOut / SpeedIn, 0.f, 1.f) : 1.f;
	const float Oblique = 1.f - FMath::Abs(FVector::DotProduct(Dir, Normal));
	float SigmaDeg = Cfg.DeflBaseDeg + Cfg.DeflLossDeg * Loss + Cfg.DeflObliqueDeg * Oblique + (M == EBRDestMat::Glass ? Cfg.DeflGlassDeg : 0.f);
	SigmaDeg = FMath::Min(SigmaDeg, Cfg.DeflMaxDeg);
	auto Gauss = []() { return (FMath::FRand() + FMath::FRand() + FMath::FRand() - 1.5f) * 2.f; };   // ~N(0,1)
	const FVector Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
	const FVector Up = FVector::CrossProduct(Side, Dir).GetSafeNormal();
	const float Yaw = FMath::DegreesToRadians(Gauss() * SigmaDeg), Pitch = FMath::DegreesToRadians(Gauss() * SigmaDeg);
	return (Dir + Side * FMath::Tan(Yaw) + Up * FMath::Tan(Pitch)).GetSafeNormal();
}

bool IsStub(const FBRPenetration& P, const FBRDestHit& B)
{
	// the stub returns no depth / radii (DepositedJ = all): use the stand-in until BRMeshOps' real model is linked
	return !P.bPerforates && P.DepthCm == 0.f && P.EntryRadiusCm == 0.f && P.ExitSpeedMs == 0.f && B.EnergyJ > 1.f;
}

void Percentiles(TArray<float> V, float& P50, float& P95, float& Max)
{
	P50 = P95 = Max = 0.f;
	if (V.Num() == 0)
	{
		return;
	}
	V.Sort();
	P50 = V[V.Num() / 2];
	P95 = V[FMath::Min(V.Num() - 1, (V.Num() * 95) / 100)];
	Max = V.Last();
}
}

// ─── console tools ───────────────────────────────────────────────────────────────────────────────────────────────────
static FAutoConsoleCommandWithWorldAndArgs GBrDestSurvey(TEXT("br.dest.Survey"), TEXT("Logs the destruction material of every level primitive (unclassified names flagged)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->Survey();
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrDestReset(TEXT("br.dest.Reset"), TEXT("Restores every damaged object, removes debris."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->ResetAll();
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrDestStats(TEXT("br.dest.Stats"), TEXT("Logs destruction counters and per-hit timings."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			UE_LOG(LogBRDest, Display, TEXT("%s"), *D->StatsString());
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrBlast(TEXT("br.Blast"), TEXT("br.Blast <x> <y> <z> <tnt kg>: blast wave on the destruction (no FX; BOOM's Explode does the full thing)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (D && A.Num() >= 4)
		{
			D->ApplyBlast(FVector(FCString::Atod(*A[0]), FCString::Atod(*A[1]), FCString::Atod(*A[2])), FCString::Atof(*A[3]));
		}
	}));

// ─── lifecycle ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::Deinitialize()
{
	if (UWorld* W = GetWorld())
	{
		W->RemoveOnActorSpawnedHandler(DfSpawnHandle);
	}
	PhysGuardUnbind();
	// source builds read UStaticMesh render data on workers: let them finish before the world goes (jobs touch no UObject)
	const double T0 = FPlatformTime::Seconds();
	for (TPair<TObjectKey<UStaticMesh>, TSharedPtr<FSource, ESPMode::ThreadSafe>>& S : Sources)
	{
		while (S.Value->bBuilding && S.Value->Async.IsValid() && !S.Value->Async->bDone && FPlatformTime::Seconds() - T0 < 5.0)
		{
			FPlatformProcess::Sleep(0.002f);
		}
	}
	WaitAdoptJobs(5.0);   // CORE: workers copying a piece's mesh read the component's mesh
	++Gen;
	Sources.Reset();
	Super::Deinitialize();
}

AActor* UBRDestructionSubsystem::GetHost()
{
	if (Host && IsValid(Host))
	{
		return Host;
	}
	UWorld* W = GetWorld();
	if (!W)
	{
		return nullptr;
	}
	FActorSpawnParameters P;
	P.ObjectFlags |= RF_Transient;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Host = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
	if (Host)
	{
		USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("Root"));
		Root->SetMobility(EComponentMobility::Movable);
		Host->SetRootComponent(Root);
		Root->RegisterComponent();
		Host->Tags.Add(TEXT("BRDestructionHost"));
	}
	return Host;
}

bool UBRDestructionSubsystem::IsAnchoredName(const FString& Name)
{
	return BRDestCfg::AnyOf(Name.ToLower(), BRDestCfg::Get().AnchoredKw);
}

bool UBRDestructionSubsystem::IsTargetPlate(const UPrimitiveComponent* C) const
{
	UWorld* W = GetWorld();
	UBRTargetSubsystem* T = W ? W->GetSubsystem<UBRTargetSubsystem>() : nullptr;
	if (!T || !C)
	{
		return false;
	}
	return T->IsTargetComponent(C);   // COVERAGE hook P2 (wave 3): the plate or its damageable replacement
}

bool UBRDestructionSubsystem::IsOwnComponent(const UPrimitiveComponent* C) const
{
	return C && (CompIndex.Contains(FObjectKey(C)) || DebrisIndex.Contains(FObjectKey(C)) || Latent.Contains(FObjectKey(C)));
}

void UBRDestructionSubsystem::PrepareWorld()
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	const int32 NLevels = W->GetLevels().Num();
	if (bPrepared && NLevels == PreparedLevels)
	{
		return;
	}
	PreparedLevels = NLevels;
	bPrepared = true;
	const double T0 = FPlatformTime::Seconds();
	int32 NComp = 0, NInst = 0;
	// W14 CORE: the map profile's levels.prepare / levels.veg (absent: destruction.json prepare.levels / Range_Veg, today)
	const FBRMapProfile& Prof = BRMap::Profile(W);
	const TArray<FString>& PrepNames = Prof.bHasPrep ? Prof.PrepLevels : BRDestCfg::Get().PrepLevels;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		const ULevel* L = It->GetLevel();
		const FString Lvl = L ? L->GetOutermost()->GetName() : FString();
		const bool bVeg = Prof.bHasVeg ? BRMap::LevelIn(Lvl, Prof.VegLevels) : Lvl.Contains(TEXT("Range_Veg"));
		bool bListed = false;
		for (const FString& Name : PrepNames)
		{
			bListed |= Lvl.Contains(Name);
		}
		if (!bListed)
		{
			continue;
		}
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (UInstancedStaticMeshComponent* I : Isms)
		{
			UStaticMesh* M = I ? I->GetStaticMesh() : nullptr;
			if (!M || I->GetInstanceCount() == 0 || I->GetCollisionEnabled() != ECollisionEnabled::NoCollision || !M->GetBodySetup())
			{
				continue;   // trees already collide (QueryAndPhysics)
			}
			bool bCards = false;
			for (int32 K = 0; K < I->GetNumMaterials(); ++K)
			{
				UMaterialInterface* Mi = I->GetMaterial(K);
				const UMaterial* Base = Mi ? Mi->GetBaseMaterial() : nullptr;
				if (Base && (Base->GetName() == TEXT("M_BR_Foliage") || Base->GetName() == TEXT("M_BR_Grass")))
				{
					bCards = true;
				}
			}
			if (bCards)
			{
				continue;   // grass / flowers / shrub leaves: bullets pass
			}
			FTransform T;
			I->GetInstanceTransform(0, T, false);
			const float Ext = static_cast<float>(M->GetBounds().BoxExtent.GetMax() * T.GetScale3D().GetAbsMax());
			if (Ext < (bVeg ? BRDestCfg::Get().PrepMinExtVegCm : BRDestCfg::Get().PrepMinExtCm))
			{
				continue;   // brass, pebbles, chips: too small to matter
			}
			I->SetCollisionResponseToAllChannels(ECR_Ignore);
			I->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			I->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			++NComp;
			NInst += I->GetInstanceCount();
		}
	}
	PreparedCollisionComps += NComp;
	UE_LOG(LogBRDest, Log, TEXT("BRDEST prepare: %d levels, query collision ON for %d clutter / detail / scatter ISMs (%d instances), %.1f ms"), NLevels, NComp, NInst,
	       (FPlatformTime::Seconds() - T0) * 1000.0);
}

void UBRDestructionSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	BRDEST_SCOPE(Tick);
	const double T0 = FPlatformTime::Seconds();
	if (!bPreloaded)
	{
		bPreloaded = true;
		PreloadAssets();   // round 3: nothing destruction draws / creates is loaded synchronously at the first blast
	}
	DfTick();   // round 5: batched distance-field scene changes
	SpikeCheck();   // P1: log the physics scene after a long frame
	PhysGuardTick();   // P1: a slow Chaos step calms / thins the awake pieces
	if (GFrameCounter != AcctFrameN)
	{
		FlushFrameLine(DeltaTime);
		AcctFrameN = GFrameCounter;
	}
	BodiesThisFrame = 0;
	Now += DeltaTime;
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	PrepareCheckT += DeltaTime;
	if (PrepareCheckT > 1.0)
	{
		PrepareCheckT = 0.0;
		// W14 CORE: BRMap::StreamingSettled (every level that should be loaded is loaded + visible; no sublevels = settled):
		// the old "every streaming level" test never passed on a map with unloaded light / dress presets or no sublevels
		const bool bAll = BRMap::StreamingSettled(W);
		if (bAll && (!bPrepared || W->GetLevels().Num() != PreparedLevels))
		{
			PrepareWorld();
		}
	}
	PollAsyncBuilds();
	PreconvertTick();
	PollStressTasks();
	PollJobs();
	StepStress();
	StepPlastic();
	// records with queued work (CORE: active list, index order like the old full scan)
	for (int32 K = 0; K < Waiting.Num();)
	{
		const int32 I = Waiting[K];
		if (!Damaged.IsValidIndex(I) || Damaged[I].Queue.Num() == 0)
		{
			Waiting.RemoveAt(K, EAllowShrinking::No);
			continue;
		}
		const FDamaged& D = Damaged[I];
		if (!D.Job.IsValid() && !D.bStressBusy)
		{
			LaunchJob(I);   // waited for a stress step / a job applied by FlushPipeline
		}
		if (Damaged.IsValidIndex(I) && Damaged[I].Queue.Num() == 0)
		{
			Waiting.RemoveAt(K, EAllowShrinking::No);
			continue;
		}
		++K;
	}
	ScheduleCollision();
	ProcessDebrisQueue();
	ProcessBlasts();
	TickFragments();
	BudgetT += DeltaTime;
	if (BudgetT > BRDestCfg::Get().BudgetIntervalS)
	{
		BudgetT = 0.0;
		BudgetDebris();
	}
	AcctFrame((FPlatformTime::Seconds() - T0) * 1000.0);
}

// ─── bullet hits ─────────────────────────────────────────────────────────────────────────────────────────────────────
FBRHitResponse UBRDestructionSubsystem::ApplyBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	return HandleHit(Hit, Bullet, DistM, false);
}

FBRHitResponse UBRDestructionSubsystem::HandleHit(const FHitResult& Hit, const FBRDestHit& BIn, float DistM, bool bReplay)
{
	BRDEST_SCOPE(Hit);
	const double T0 = FPlatformTime::Seconds();
	FBRHitResponse Resp;
	UWorld* World = GetWorld();
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!World || !C || CVarDestEnable.GetValueOnGameThread() == 0)
	{
		return Resp;
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	// CORE (wave 3): fragments first -- a registered (latent) body or a piece of ours is a destructible object whatever
	// tags its host carries (BOOM's bodies sit on a BRNoDestruct host)
	if (!bReplay && Latent.Contains(FObjectKey(C)))
	{
		UDynamicMeshComponent* New = ReplaceLatent(C);   // the caller's body -> a live piece (OnFragmentReplaced)
		if (!New)
		{
			return Resp;
		}
		FHitResult H2 = Hit;
		H2.Component = New;
		H2.HitObjectHandle = FActorInstanceHandle(New->GetOwner());
		H2.Item = INDEX_NONE;
		H2.FaceIndex = INDEX_NONE;
		return HandleHit(H2, BIn, DistM, false);
	}
	AActor* Owner = C->GetOwner();
	const bool bOwnPiece = IsFragment(C);
	if (!bOwnPiece && Owner && (Owner->ActorHasTag(TEXT("BRMelon")) || Owner->ActorHasTag(TEXT("BRExplosive")) || Owner->ActorHasTag(TEXT("BRLake"))))
	{
		return Resp;
	}
	if (!bReplay)
	{
		PrepareWorld();
		++HitCount;
		++AcctHits;
	}
	// COVERAGE hook H1 (wave 3): trees, chain-link wire, clutter >= 1 cm and coverage pieces are resolved by their policies
	// (CORE: never for our own pieces)
	if (!bOwnPiece)
	{
		if (UBRCoverageSubsystem* Cov = UBRCoverageSubsystem::Get(World))
		{
			if (Cov->HandleBulletHit(Hit, BIn, DistM, bReplay, Resp))
			{
				AcctFrame((FPlatformTime::Seconds() - T0) * 1000.0);
				return Resp;
			}
		}
	}
	bool bPromoted = false;
	if (const int32* Di = DebrisIndex.Find(FObjectKey(C)))
	{
		int32 Promoted = INDEX_NONE;
		Resp = HitPiece(*Di, Hit, BIn, DistM, Promoted);
		if (Promoted == INDEX_NONE)
		{
			AcctFrame((FPlatformTime::Seconds() - T0) * 1000.0);
			return Resp;
		}
		bPromoted = true;   // promoted to a full record: the record path below cuts it (its mesh is copied by the job on a worker)
	}
	const FVector Dir = BIn.Dir.GetSafeNormal();
	FVector P = FVector(Hit.ImpactPoint);
	UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(C);
	UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C);
	const int32 Inst = Ism ? Hit.Item : INDEX_NONE;
	int32 DIdx = FindRecord(C, Hit.Item, &P);
	FHitTiming Tm;
	double Mark = FPlatformTime::Seconds();
	auto Lap = [&Mark]() { const double N = FPlatformTime::Seconds(); const double D = (N - Mark) * 1000.0; Mark = N; return D; };

	// material (data): the record's, else BRMat tag / classify.json
	const FBRMaterialDef* DefP = nullptr;
	bool bTarget = false, bNoDestruct = false, bPlate = false, bPlateMesh = false;
	UDynamicMeshComponent* ExtDyn = nullptr;
	{
		BRDEST_SCOPE(Classify);
		DefP = DIdx != INDEX_NONE ? &BRData::ResolveMaterial(Damaged[DIdx].MatId, Damaged[DIdx].Mat) : &HitMaterial(Hit);
		bTarget = DIdx == INDEX_NONE && IsTargetPlate(C);
		bPlate = IsTargetPlate(C);   // COVERAGE hook P1: steel plate (or its replacement), mesh-edited, FX by the target logic
		bPlateMesh = bPlate && DefP->Archetype == EBRDestMat::SteelPlate && BRCoverage::Bool(TEXT("targets.meshEdits"), true);
		bNoDestruct = Owner && Owner->ActorHasTag(TEXT("BRNoDestruct"));
		if (Owner && !bNoDestruct && Owner->ActorHasTag(TEXT("BRSpawned")))
		{
			for (const FName& Tag : Owner->Tags)
			{
				FString T = Tag.ToString();
				if (T.RemoveFromStart(TEXT("BRSpawn=")))
				{
					const FBRSpawnDef* Sd = BRData::FindSpawnable(FName(*T));
					bNoDestruct = Sd && Sd->Json.IsValid() && !BRData::Bool(Sd->Json, TEXT("destructible"), true);
				}
			}
		}
		// a spawned object's own dynamic mesh (generator): damaged in place
		ExtDyn = DIdx == INDEX_NONE && Owner && Owner->ActorHasTag(TEXT("BRSpawned")) ? Cast<UDynamicMeshComponent>(C) : nullptr;
		if (ExtDyn && DefP->Archetype == EBRDestMat::Soil)
		{
			const UBRTerrainDigSubsystem* Td = UBRTerrainDigSubsystem::Get(this);
			ExtDyn = Td && Td->IsPatch(C) ? nullptr : ExtDyn;   // TERRAIN's ground patches are dug by TERRAIN
		}
	}
	const FBRMaterialDef& Def = *DefP;
	const EBRDestMat Mat = Def.Archetype;
	FBRDestHit B = BIn;
	B.MaterialId = Def.Id;
	Tm.Classify = Lap();

	// geometry for thickness / damage
	UStaticMesh* SM = (DIdx == INDEX_NONE && Smc) ? Smc->GetStaticMesh() : nullptr;
	FTransform SrcXf = C->GetComponentTransform();
	if (Ism && Inst != INDEX_NONE && Ism->IsValidInstance(Inst))
	{
		Ism->GetInstanceTransform(Inst, SrcXf, true);
	}
	bool bLocal = DIdx == INDEX_NONE && (Cfg.LocalOnly[static_cast<int32>(Mat)] || (bTarget && !bPlateMesh) || bNoDestruct || (!SM && !ExtDyn) ||
	                                     C->Bounds.SphereRadius > Cfg.MaxRadiusCm * (Ism ? 1000.f : 1.f));
	FSource* Src = nullptr;
	bool bPendingConv = false;
	{
		BRDEST_SCOPE(Source);
		if (!bLocal && DIdx == INDEX_NONE && SM)
		{
			Src = GetSource(SM, true);
			if (!Src || Src->bFailed)
			{
				bLocal = true;
			}
			else if (!Src->bReady)
			{
				bPendingConv = true;
			}
		}
		if (!bLocal && ExtDyn)
		{
			DIdx = AdoptExternal(ExtDyn, Def);
			bLocal = DIdx == INDEX_NONE;
		}
	}
	Tm.Convert = Lap();

	// thickness on the object's latest geometry (query snapshot: AABB tree), else a physics back-trace
	const float MaxT = FMath::Clamp(static_cast<float>(C->Bounds.SphereRadius) * 2.2f, 5.f, 600.f);
	const FString LowerName = (DIdx != INDEX_NONE ? Damaged[DIdx].Name : (SM ? SM->GetName() : C->GetName()) + TEXT(" ") + (Owner ? Owner->GetName() : FString())).ToLower();
	float Span = -1.f, En = 0.f, Ex = -1.f, Thick = 0.f, WallCm = GaugeCm(Def);
	FVector ExitN = Dir;
	const TCHAR* How = TEXT("open");
	bool bTwoWalls = false, bShell = false, bThroughHole = false;
	FVector HoleExit = P;
	{
		BRDEST_SCOPE(Thick);
		const bool bFilled = BRDestCfg::AnyOf(LowerName, Cfg.SolidKw);   // sand bags, stacks: their whole extent counts
		const FBRQuerySnap* Q = nullptr;
		FTransform QXf;
		if (DIdx != INDEX_NONE)
		{
			RecordQuery(Damaged[DIdx], Q, QXf);
		}
		else if (Src && Src->bReady && Src->Query.IsValid())
		{
			Q = Src->Query.Get();
			QXf = SrcXf;
		}
		const UDynamicMeshComponent* FragComp = !Q && DIdx != INDEX_NONE && Damaged[DIdx].bFragment ? Damaged[DIdx].Comp.Get() : nullptr;
		if (Q && RayThickness(*Q, QXf, P, Dir, MaxT, En, Ex, ExitN, bFilled))
		{
			How = TEXT("mesh");
			Span = Ex >= 0.f ? Ex - En : -1.f;
		}
		else if (FragComp && FragComp->GetMesh() && RayThickness(*FragComp->GetMesh(), FragComp->GetComponentTransform(), P, Dir, MaxT, En, Ex, ExitN, bFilled))
		{
			// a piece promoted by this hit: its query snapshot comes with its first job; the piece mesh is small (exact scan).
			// The trace struck its convex hull: the round meets the real surface a little further on
			How = TEXT("mesh");
			Span = Ex >= 0.f ? Ex - En : -1.f;
			if (En > 0.05f && En < MaxT)
			{
				P += Dir * En;
			}
		}
		else if (Mat != EBRDestMat::Soil)
		{
			Span = TraceThickness(C, Inst, P, Dir, MaxT, ExitN);
			How = Span > 0.f ? TEXT("trace") : TEXT("open");
		}
		// shells (drums, cans, crates, bottles, panes...): near wall, air, far wall (second hole)
		bShell = DIdx != INDEX_NONE ? Damaged[DIdx].bShell : IsShellObject(Def, LowerName, Owner, &WallCm);
		if (DIdx != INDEX_NONE && Damaged[DIdx].bShell)
		{
			WallCm = Damaged[DIdx].WallCm;
		}
		Thick = Span;
		if (Thick < 0.01f)
		{
			Thick = bShell ? WallCm : OpenSurfaceThickness(Mat);
			How = TEXT("open");
		}
		else if (bShell && Thick > FMath::Max(Cfg.MinSpanCm, WallCm * Cfg.SpanFactor))
		{
			bTwoWalls = FCString::Strcmp(How, TEXT("mesh")) == 0;
			Thick = WallCm;
			How = bTwoWalls ? TEXT("shell") : TEXT("shell-near");
		}
		if (bTarget)
		{
			Thick = Mat == EBRDestMat::SteelPlate ? (P.X >= 100000.0 ? 1.27f : 0.95f) : 0.3f;   // AR500 3/8" (1/2" >= 1000 m) / paper on card
			How = TEXT("target");
			bTwoWalls = false;
		}
		// holes whose geometry is still in flight (rapid fire): a through hole passes the bullet, a crater thins the wall
		if (DIdx != INDEX_NONE)
		{
			const FTransform RF = RecordFrame(Damaged[DIdx]);
			if (const FBRCarve* Cv = FindCarve(Damaged[DIdx], RF, P, Dir, false))
			{
				const FVector Cp = RF.TransformPosition(Cv->P), Cd = RF.TransformVectorNoScale(Cv->D);
				const float Along = static_cast<float>(FVector::DotProduct(P - Cp, Cd));
				const float Gone = FMath::Max(0.f, Cv->LenCm - Along);
				if (Cv->bThrough)
				{
					bThroughHole = true;
					HoleExit = P + Dir * (Gone + 0.15f);
				}
				else if (Gone > 0.05f && !bTwoWalls && Mat != EBRDestMat::SteelPlate)   // steel: OPS' hit log hardens the spot itself
				{
					P += Dir * Gone;   // the bullet meets the crater floor
					Thick = FMath::Max(0.05f, Thick - Gone);
					How = TEXT("crater-in-flight");
				}
			}
		}
	}
	Tm.Thick = Lap();

	auto LogHit = [&](const TCHAR* What)
	{
		Tm.Total = (FPlatformTime::Seconds() - T0) * 1000.0;
		if (CVarDestLog.GetValueOnGameThread() == 0 || !Cfg.bLog)
		{
			return;
		}
		FString Name = Smc && Smc->GetStaticMesh() ? Smc->GetStaticMesh()->GetName() : C->GetName();
		if (DIdx != INDEX_NONE)
		{
			Name = Damaged[DIdx].Name;
		}
		UE_LOG(LogBRDest, Log, TEXT("BRDEST hit%s %s%s [%s / %s] %.0f m/s %.0f J d=%.1f mm | thick %.2f cm (%s) -> %s exit %.0f m/s | %s | ms: class %.2f conv %.2f thick %.2f pen %.2f fx %.2f enq %.2f total %.2f"),
		       bReplay ? TEXT("(replay)") : TEXT(""), *Name, Inst != INDEX_NONE ? *FString::Printf(TEXT("#%d"), Inst) : TEXT(""), MatName(Mat), *Def.Id.ToString(), B.SpeedMs,
		       B.EnergyJ, B.DiameterM * 1000.f, Thick, How, Resp.bPerforated ? TEXT("PERFORATED") : TEXT("stopped"), Resp.ExitSpeedMs, What, Tm.Classify, Tm.Convert,
		       Tm.Thick, Tm.Pen, Tm.Fx, Tm.Enq, Tm.Total);
	};
	auto Done = [&](const TCHAR* What, const TCHAR* Kind)
	{
		LogHit(What);
		if (!bReplay)
		{
			HitMsFirst.Add(static_cast<float>(Tm.Total));
			EmitImmediate(Tm, DIdx != INDEX_NONE ? Damaged[DIdx].Name : (SM ? SM->GetName() : C->GetName()), Def.Id, Mat, Kind, DIdx != INDEX_NONE ? Damaged[DIdx].Depth : 0, bPromoted);
			AcctFrame(Tm.Total);
		}
		return Resp;
	};

	if (bThroughHole)
	{
		// the material there is already gone (its job is running): no loss, no deflection, no FX
		Resp.bHandled = true;
		Resp.bPerforated = true;
		Resp.ExitPointCm = HoleExit;
		Resp.ExitDir = Dir;
		Resp.ExitSpeedMs = B.SpeedMs;
		How = TEXT("hole-in-flight");
		return Done(TEXT("through a hole still being cut"), TEXT("hole"));
	}

	B.PointCm = P;
	B.Normal = FVector(Hit.ImpactNormal);
	FBRPenetration Pen;
	FBRDestHit B2 = B;
	FBRPenetration Pen2;
	bool bFar = false;
	{
		BRDEST_SCOPE(Pen);
		Pen = BRMeshOps::Penetrate(Mat, B, Thick);
		if (IsStub(Pen, B))
		{
			Pen = FallbackPenetrate(Mat, B, Thick);
		}
		// far wall of a shell
		bFar = bTwoWalls && Pen.bPerforates && Pen.ExitSpeedMs > Cfg.MinExitSpeedMs;
		if (bFar)
		{
			B2.PointCm = P + Dir * (Span - WallCm);
			B2.Normal = -ExitN;
			B2.SpeedMs = Pen.ExitSpeedMs;
			B2.EnergyJ = 0.5f * B.MassKg * B2.SpeedMs * B2.SpeedMs;
			Pen2 = BRMeshOps::Penetrate(Mat, B2, WallCm);
			if (IsStub(Pen2, B2))
			{
				Pen2 = FallbackPenetrate(Mat, B2, WallCm);
			}
		}
	}
	const FBRPenetration& PenOut = bFar ? Pen2 : Pen;
	const float OutSpan = bFar ? Span : Thick;
	Resp.bPerforated = (bTwoWalls ? bFar : true) && PenOut.bPerforates && PenOut.ExitSpeedMs > Cfg.MinExitSpeedMs;
	if (Resp.bPerforated)
	{
		Resp.ExitPointCm = P + Dir * (OutSpan + 0.15f);
		Resp.ExitDir = Deflect(Dir, FVector(Hit.ImpactNormal), B.SpeedMs, PenOut.ExitSpeedMs, Mat, Cfg);
		Resp.ExitSpeedMs = PenOut.ExitSpeedMs;
	}
	const float FinalSpeed = Resp.bPerforated ? Resp.ExitSpeedMs : 0.f;
	const float Dp = B.MassKg * FMath::Max(0.f, B.SpeedMs - FinalSpeed);   // kg m/s into the object
	const float DepositedJ = FMath::Max(0.f, B.EnergyJ - 0.5f * B.MassKg * FinalSpeed * FinalSpeed);
	Tm.Pen = Lap();

	// soil: the GROUND (landscapes, TERRAIN's deformable patches) digs in TERRAIN (UBRTerrainDigSubsystem::OnSoilHit);
	// soil MESHES (berms) go through the normal pipeline below (CORE wave 3: conversion.soilMeshes)
	UBRTerrainDigSubsystem* Dig = Mat == EBRDestMat::Soil ? UBRTerrainDigSubsystem::Get(this) : nullptr;
	const bool bGround = Mat == EBRDestMat::Soil && DIdx == INDEX_NONE && ((!SM && !ExtDyn) || (Dig && Dig->IsPatch(C)) || Cfg.LocalOnly[static_cast<int32>(EBRDestMat::Soil)]);
	if (bGround)
	{
		if (!bReplay && Dig)
		{
			FBRHitResponse Tr;
			if (Dig->OnSoilHit(Hit, B, DistM, Tr))
			{
				Resp = Tr;
				Resp.bHandled = true;
				Tm.Fx = Lap();
				return Done(TEXT("soil: terrain dig"), TEXT("soil"));
			}
		}
		Resp.bHandled = !bReplay && Cfg.bSoilFx;
		if (Resp.bHandled)
		{
			BRDEST_SCOPE(Fx);
			BRDestFx::Impact(World, Mat, B, Pen, false, DistM);
		}
		Tm.Fx = Lap();
		return Done(TEXT("soil"), TEXT("soil"));
	}
	if (bTarget && !bPlateMesh)
	{
		return Done(TEXT("target plate (target FX)"), TEXT("target"));
	}
	if (bPlate)
	{
		Resp.bHandled = !bReplay;   // COVERAGE hook P1: the target logic made the ring / sparks / splash
	}
	else if (!bReplay)
	{
		BRDEST_SCOPE(Fx);
		BRDestFx::Impact(World, Mat, B, Pen, false, DistM);
		if (Resp.bPerforated)
		{
			FBRDestHit Bx = B;
			Bx.PointCm = P + Dir * OutSpan;
			Bx.Normal = ExitN;
			Bx.Dir = Resp.ExitDir;
			Bx.SpeedMs = Resp.ExitSpeedMs;
			Bx.EnergyJ = 0.5f * B.MassKg * Resp.ExitSpeedMs * Resp.ExitSpeedMs;
			BRDestFx::Impact(World, Mat, Bx, PenOut, true, DistM);
		}
		Resp.bHandled = true;
	}
	Tm.Fx = Lap();
	if (bLocal)
	{
		if (Resp.bPerforated && !bReplay)
		{
			BRDEST_SCOPE(Surface);
			BRDamageSurface::AddPerforation(C, P, Dir, Pen.EntryRadiusCm);   // unconverted thin panel: masked hole
		}
		return Done(bNoDestruct ? TEXT("no-destruct: local damage") : (Mat == EBRDestMat::Foliage ? TEXT("tree: local damage") : TEXT("local damage")), TEXT("local"));
	}
	if (bPendingConv)
	{
		FPendingConv* Pc = PendingConv.FindByPredicate([C, Inst](const FPendingConv& X) { return X.Source.Get() == C && X.Instance == Inst; });
		if (!Pc)
		{
			Pc = &PendingConv.AddDefaulted_GetRef();
			Pc->Source = C;
			Pc->Instance = Inst;
			Pc->Mat = Mat;
			Pc->MatId = Def.Id;
			Pc->Mesh = SM;
		}
		FPendingHit& H = Pc->Hits.AddDefaulted_GetRef();
		H.Hit = Hit;
		H.Bullet = BIn;
		H.DistM = DistM;
		return Done(TEXT("source geometry building on a worker: damage replays when it lands"), TEXT("pending"));
	}

	const bool bDamaging = DepositedJ > Cfg.MinDamageJ || Resp.bPerforated;
	const bool bFirst = DIdx == INDEX_NONE;
	if (DIdx == INDEX_NONE)
	{
		// would the bullet visibly move this loose prop? (mass estimate from the cached source, before converting)
		bool bWouldMove = false;
		if (Src && Src->bReady)
		{
			bWouldMove = Smc->IsSimulatingPhysics();
			if (!bWouldMove && !IsAnchoredName(LowerName))
			{
				float Wall = 0.f;
				const bool bSh = IsShellObject(Def, LowerName, Owner, &Wall);
				const FVector S3 = SrcXf.GetScale3D().GetAbs();
				const double VS = S3.X * S3.Y * S3.Z;
				const FVector A = Src->Bounds.Min * S3, Bx = Src->Bounds.Max * S3;
				const float Kg = MassFromVolume(Src->VolumeCm3 * VS, Src->AreaCm2 * FMath::Pow(VS, 2.0 / 3.0), FBox(A.ComponentMin(Bx), A.ComponentMax(Bx)), Src->bClosed, Def,
				                                bSh, Wall);
				bWouldMove = Kg > 0.f && Kg < Cfg.LooseMaxMassKg && Dp / Kg > Cfg.MinDvMs;
			}
		}
		if (!bDamaging && !bWouldMove)
		{
			return Done(TEXT("no damage"), TEXT("nodmg"));
		}
		BRDEST_SCOPE(Source);
		if (Src->Members.IsValid() && Src->Members->Num() > 1)
		{
			// merged mesh: one record (component) per member; all convert in parallel and swap in together
			TArray<int32> Recs;
			for (int32 K = 0; K < Src->Members->Num(); ++K)
			{
				const int32 R = CreateRecord(C, Inst, Def, *Src, K);
				if (R != INDEX_NONE)
				{
					Recs.Add(R);
				}
			}
			if (Recs.Num() > 0)
			{
				const FVector Pl = SrcXf.InverseTransformPosition(P);
				int32 Head = Recs[0];
				double BestD = TNumericLimits<double>::Max();
				for (const int32 R : Recs)
				{
					const double Dd = Src->MemberBoxes[Damaged[R].MemberIdx].ComputeSquaredDistanceToPoint(Pl);
					if (Dd < BestD)
					{
						BestD = Dd;
						Head = R;
					}
				}
				for (const int32 R : Recs)
				{
					Damaged[R].MemberOf = Head;
				}
				Damaged[Head].MemberRecs = Recs;
				DamagedIndex.Add(TPair<FObjectKey, int32>(FObjectKey(C), Inst), Head);
				DIdx = Head;
			}
		}
		else
		{
			DIdx = CreateRecord(C, Inst, Def, *Src);
		}
		Tm.Convert += Lap();
		if (DIdx == INDEX_NONE)
		{
			return Done(TEXT("conversion failed"), TEXT("failed"));
		}
	}
	FDamaged& D = Damaged[DIdx];
	D.Hits++;
	D.DepositedJ += DepositedJ;
	D.LastHitT = Now;
	int32 HitId = 0;
	{
		BRDEST_SCOPE(Enqueue);
		if (bDamaging && !D.bDestroyed)
		{
			HitId = ++HitIdCounter;
			const FTransform RF = RecordFrame(D);
			auto Item = [&](const FBRDestHit& Bh, const FBRPenetration& Ph, float ThickCm)
			{
				FBRWorkItem It;
				It.Kind = EBRWork::Damage;
				It.LH.Point = FVector3d(RF.InverseTransformPosition(Bh.PointCm));
				It.LH.Normal = FVector3d(RF.InverseTransformVectorNoScale(Bh.Normal));
				It.LH.Dir = FVector3d(RF.InverseTransformVectorNoScale(Dir));
				It.LH.World = Bh;
				It.LH.Pen = Ph;
				It.LH.ThicknessCm = ThickCm;
				It.LH.Seed = ++SeedCounter;
				It.LH.UpLocal = FVector3d(RF.InverseTransformVectorNoScale(FVector::UpVector));
				// MATS round 2: a free piece breaks apart whole when the round leaves >= frag.breakJPerKg per kg in it
				It.LH.bWholePiece = D.bFragment;
				It.ImpulseLocalNs = RF.InverseTransformVectorNoScale(Dir) * (Bh.MassKg * FMath::Max(0.f, Bh.SpeedMs - (Ph.bPerforates ? Ph.ExitSpeedMs : 0.f)));
				It.ContactRadiusCm = FMath::Max(Ph.EntryRadiusCm, Bh.DiameterM * 50.f);
				It.HitId = HitId;
				FBRCarve Cv;
				Cv.P = FVector(It.LH.Point);
				Cv.D = FVector(It.LH.Dir);
				Cv.bThrough = Ph.bPerforates;
				Cv.LenCm = Ph.bPerforates ? ThickCm : Ph.DepthCm;
				// a perforation removes at least the calibre: rounds on the same line pass (line traces have no radius)
				Cv.RadiusCm = FMath::Max(Cfg.CarveRadiusFactor * (Ph.bPerforates ? FMath::Min(Ph.EntryRadiusCm, Ph.ExitRadiusCm > 0.f ? Ph.ExitRadiusCm : Ph.EntryRadiusCm)
				                                                                 : Ph.EntryRadiusCm),
				                         Bh.DiameterM * 50.f);
				Enqueue(DIdx, MoveTemp(It), &Cv);
			};
			Item(B, Pen, Thick);
			if (bFar)
			{
				Item(B2, Pen2, WallCm);   // exit hole in the far wall
			}
			// SURFACE: a see-through hole right now, dropped when the real cut lands (OnComponentReplaced)
			UPrimitiveComponent* Vis = D.bConverted && D.Comp.IsValid() ? static_cast<UPrimitiveComponent*>(D.Comp.Get()) : C;
			BRDEST_SCOPE(Surface);
			if (Pen.bPerforates)
			{
				BRDamageSurface::AddPerforation(Vis, B.PointCm, Dir, Pen.EntryRadiusCm);
			}
			if (bFar && Pen2.bPerforates)
			{
				BRDamageSurface::AddPerforation(Vis, B2.PointCm, Dir, Pen2.EntryRadiusCm);
			}
		}
		// momentum: light loose props move, structures stay (a not-yet-converted prop moves when its copy lands)
		if (!D.bDestroyed && D.bLoose)
		{
			const float Dv = Dp / FMath::Max(0.01f, D.MassKg);
			if (D.bSimulating && D.Comp.IsValid())
			{
				D.Comp->AddImpulseAtLocation(D.bFragment ? GroundSafeImpulse(D.Comp.Get(), Dir * Dp * 100.f, D.MassKg) : FVector(Dir * Dp * 100.f), P);
			}
			else if (Dv > Cfg.MinDvMs)
			{
				D.bWantSimulate = true;
				D.PendingImpulses.Add(TPair<FVector, FVector>(P, Dir * Dp * 100.f));
			}
		}
		if (HitId != 0)
		{
			FHitLog Lg;
			Lg.T = Now;
			Lg.Frame = GFrameCounter;
			Lg.Obj = D.Name;
			Lg.Mat = Def.Id;
			Lg.Arch = Mat;
			Lg.Kind = bReplay ? TEXT("replay") : (bFirst ? TEXT("first") : TEXT("conv"));
			Lg.Shot = bReplay ? 0 : CurrentShot;
			Lg.Class = Tm.Classify;
			Lg.Conv = Tm.Convert;
			Lg.Thick = Tm.Thick;
			Lg.Pen = Tm.Pen;
			Lg.Fx = Tm.Fx;
			Lg.Sync = (FPlatformTime::Seconds() - T0) * 1000.0;
			Lg.Depth = D.Depth;
			Lg.bPromo = bPromoted;
			HitLogs.Add(HitId, Lg);
		}
		LaunchJob(DIdx);
		if (bFirst && D.MemberRecs.Num() > 1)
		{
			for (const int32 M : Damaged[DIdx].MemberRecs)
			{
				LaunchJob(M);   // the other members of a merged mesh convert in parallel
			}
		}
	}
	Tm.Enq = Lap();
	FDamaged& D2 = Damaged[DIdx];
	const FString What = FString::Printf(TEXT("%s%s%s, %d queued, job %s"), bFirst ? TEXT("converting, ") : TEXT(""), HitId ? TEXT("mesh edit enqueued") : TEXT("no mesh edit"),
	                                     D2.bSimulating ? TEXT(", rigid body") : (D2.bWantSimulate ? TEXT(", becomes a rigid body") : TEXT("")), D2.Queue.Num(),
	                                     D2.Job.IsValid() ? TEXT("running") : TEXT("idle"));
	LogHit(*What);
	if (HitId != 0)
	{
		if (FHitLog* Lg = HitLogs.Find(HitId))
		{
			Lg->Enq = Tm.Enq;
			Lg->Sync = Tm.Total;
		}
	}
	if (!bReplay)
	{
		(bFirst ? HitMsFirst : HitMsConverted).Add(static_cast<float>(Tm.Total));
		AcctFrame(Tm.Total);
	}
	return Resp;
}

FBRHitResponse UBRDestructionSubsystem::HitDebris(int32 DebrisIdx, const FHitResult& Hit, const FBRDestHit& B, float DistM)
{
	FBRHitResponse Resp;
	if (!Debris.IsValidIndex(DebrisIdx))
	{
		return Resp;
	}
	const double HT0 = FPlatformTime::Seconds();
	FDebris& Db = Debris[DebrisIdx];
	UDynamicMeshComponent* C = Db.Comp.Get();
	if (!C)
	{
		return Resp;
	}
	const FVector Dir = B.Dir.GetSafeNormal();
	const FVector P = FVector(Hit.ImpactPoint);
	float En = 0.f, Ex = -1.f, Thick = Db.SizeCm;
	FVector ExitN = Dir;
	if (C->GetMesh() && RayThickness(*C->GetMesh(), C->GetComponentTransform(), P, Dir, Db.SizeCm * 3.f, En, Ex, ExitN) && Ex > En)
	{
		Thick = Ex - En;
	}
	FBRDestHit Bd = B;
	Bd.MaterialId = Db.MatId;
	Bd.PointCm = P;
	Bd.Normal = FVector(Hit.ImpactNormal);
	FBRPenetration Pen = BRMeshOps::Penetrate(Db.Mat, Bd, Thick);
	if (IsStub(Pen, Bd))
	{
		Pen = FallbackPenetrate(Db.Mat, Bd, Thick);
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	Resp.bHandled = true;
	Resp.bPerforated = Pen.bPerforates && Pen.ExitSpeedMs > Cfg.MinExitSpeedMs;
	if (Resp.bPerforated)
	{
		Resp.ExitPointCm = P + Dir * (Thick + 0.15f);
		Resp.ExitDir = Deflect(Dir, FVector(Hit.ImpactNormal), B.SpeedMs, Pen.ExitSpeedMs, Db.Mat, Cfg);
		Resp.ExitSpeedMs = Pen.ExitSpeedMs;
	}
	// CORE (wave 3): a crumb-sized piece (below frag.promoteCm) of a brittle / soft material is crushed when the round
	// deposits at least frag.crushJPerKg x its mass or goes through it; metals / rubber (frag.pulverize false) are pushed
	const FFragParams Fp = FragParams(BRData::ResolveMaterial(Db.MatId, Db.Mat));
	const float DepJ = FMath::Max(0.f, B.EnergyJ - 0.5f * B.MassKg * Resp.ExitSpeedMs * Resp.ExitSpeedMs);
	if (Cfg.bFragments && Fp.bPulverize && Db.RuleCm() < Fp.PromoteCm && (Pen.bPerforates || DepJ >= Fp.CrushJPerKg * Db.MassKg))
	{
		BRDestFx::Impact(GetWorld(), Db.Mat, Bd, Pen, false, DistM);
		if (CVarDestLog.GetValueOnGameThread() != 0 && Cfg.bLog)
		{
			UE_LOG(LogBRDest, Log, TEXT("BRDEST hit debris [%s] %.1f cm %.3f kg depth %d: %.0f J deposited (crush %.0f J) -> CRUSHED to dust%s"), *Db.MatId.ToString(), Db.SizeCm,
			       Db.MassKg, Db.Depth, DepJ, Fp.CrushJPerKg * Db.MassKg, Resp.bPerforated ? TEXT(", round continues") : TEXT(""));
		}
		const FDebris Gone = Db;
		RemoveDebrisAt(DebrisIdx);
		DustPiece(C, Gone.Mat, Gone.MatId, Gone.SizeCm, Gone.MassKg, true);
		++Pulverized;
		FHitTiming Tm;
		Tm.Total = (FPlatformTime::Seconds() - HT0) * 1000.0;
		EmitImmediate(Tm, Gone.Name.IsEmpty() ? FString(TEXT("piece")) : Gone.Name, Gone.MatId, Gone.Mat, TEXT("pulv"), Gone.Depth, false, true);
		return Resp;
	}
	if (Db.bFrozen)
	{
		C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		C->SetSimulatePhysics(true);
		Db.bFrozen = false;
	}
	const float Dp = B.MassKg * FMath::Max(0.f, B.SpeedMs - Resp.ExitSpeedMs);
	if (C->IsSimulatingPhysics())
	{
		C->AddImpulseAtLocation(GroundSafeImpulse(C, Dir * Dp * 100.f, Db.MassKg), P);
	}
	BRDestFx::Impact(GetWorld(), Db.Mat, Bd, Pen, false, DistM);
	if (CVarDestLog.GetValueOnGameThread() != 0 && Cfg.bLog)
	{
		UE_LOG(LogBRDest, Log, TEXT("BRDEST hit debris [%s] %.1f cm %.3f kg depth %d: thick %.1f cm -> %s, dp %.2f N.s (dv %.1f m/s)"), MatName(Db.Mat), Db.SizeCm, Db.MassKg, Db.Depth,
		       Thick, Resp.bPerforated ? TEXT("perforated") : TEXT("stopped"), Dp, Dp / FMath::Max(0.001f, Db.MassKg));
	}
	FHitTiming Tm;
	Tm.Total = (FPlatformTime::Seconds() - HT0) * 1000.0;
	EmitImmediate(Tm, Db.Name.IsEmpty() ? FString(TEXT("piece")) : Db.Name, Db.MatId, Db.Mat, TEXT("piece"), Db.Depth);
	return Resp;
}

// ─── debris budget / contacts ────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::BudgetDebris()
{
	// CORE (wave 3): ONE budget for every live piece (FDebris + promoted fragment records), scaled by the quality governor
	// at its Medium floor. Pieces stay until the budget forces them out; then the least valuable go first -- small, old,
	// far, out of view -- and turn to a dust puff (never just vanish). Too many awake bodies: the least valuable awake
	// pieces freeze (slow ones first). No time-based despawn.
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const double T0 = FPlatformTime::Seconds();
	BakePass();   // round 4: settled crumbs leave the piece list (and the render thread) first
	DfPass();     // round 5: moving static meshes out of / rested ones back into the distance-field scene
	bool bReindex = false;
	for (int32 I = Debris.Num() - 1; I >= 0; --I)
	{
		UDynamicMeshComponent* C = Debris[I].Comp.Get();
		if (!C || C->IsBeingDestroyed() || C->GetComponentLocation().Z < Cfg.KillZCm)
		{
			if (C && !C->IsBeingDestroyed())
			{
				DeferDestroy(C, 0.0);
			}
			Debris.RemoveAt(I);
			bReindex = true;
		}
	}
	if (Cfg.bFragments)
	{
		if (bReindex)
		{
			RemoveDebrisAt(INDEX_NONE);   // rebuild the index before the ground check uses it
		}
		CheckUnderground();
		bReindex = false;
	}
	const UBRPerfGovernor* Gov = UBRPerfGovernor::Get(this);
	const float Forced = CVarDestBudgetScale.GetValueOnGameThread();
	const float Scale = Forced >= 0.f ? Forced : FMath::Clamp(Gov ? Gov->GetBudgetScale() : 1.f, Cfg.BudgetMinScale, 1.f);
	const int32 MaxLive = FMath::Max(16, FMath::RoundToInt(Cfg.BudgetLive * Scale));
	const int32 MaxAwake = FMath::Max(8, FMath::RoundToInt(Cfg.BudgetAwake * Scale));
	{
		// the VFX mesh-particle tier (UBRFxSubsystem, cvar br.vfx.MaxDebris) follows budget.vfxParticles x the same scale;
		// SetByCode: a value typed in the console still wins
		static int32 LastVfx = -1;
		const int32 Vfx = FMath::Max(100, FMath::RoundToInt(Cfg.BudgetVfx * Scale));
		if (Vfx != LastVfx)
		{
			if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("br.vfx.MaxDebris")))
			{
				V->Set(Vfx, ECVF_SetByCode);
			}
			LastVfx = Vfx;
		}
	}
	FVector Eye = FVector::ZeroVector;
	if (UWorld* W = GetWorld())
	{
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			if (Pc->PlayerCameraManager)
			{
				Eye = Pc->PlayerCameraManager->GetCameraLocation();
			}
		}
	}
	struct FCand
	{
		int32 DebrisIdx = INDEX_NONE;
		int32 Rec = INDEX_NONE;
		double Score = 0.0;
		bool bAwake = false, bSeen = false;
		double SpeedCmS = 0.0;
	};
	auto Score = [&](const UPrimitiveComponent* C, float SizeCm, double Born, FName MatId, EBRDestMat Mat, bool& bOutSeen)
	{
		const float Dust = FragParams(BRData::ResolveMaterial(MatId, Mat)).DustCm;
		const double Age = FMath::Max(0.0, Now - Born);
		const double DistM = FVector::Dist(Eye, C->Bounds.Origin) / 100.0;
		bOutSeen = C->WasRecentlyRendered(0.5f);
		return Cfg.EvictSizeW * FMath::Log2(FMath::Max(0.25, static_cast<double>(SizeCm) / FMath::Max(0.1f, Dust))) - Cfg.EvictAgeW * FMath::Log2(1.0 + Age / 20.0) -
		       Cfg.EvictDistW * FMath::Log2(1.0 + DistM / 15.0) - (bOutSeen ? 0.0 : Cfg.EvictViewW);
	};
	// live pieces: counted cheaply; scores only when a budget is exceeded
	int32 Live = Debris.Num(), Awake = 0, NotFrozen = 0;
	for (const int32 R : FragRecs)
	{
		Live += Damaged.IsValidIndex(R) && !Damaged[R].bDestroyed && Damaged[R].Comp.IsValid() ? 1 : 0;
	}
	for (const FDebris& D : Debris)
	{
		NotFrozen += D.bFrozen ? 0 : 1;
	}
	TArray<FCand> Cands;
	if (Live > MaxLive)
	{
		Cands.Reserve(Debris.Num() + FragRecs.Num());
		for (int32 I = 0; I < Debris.Num(); ++I)
		{
			const FDebris& D = Debris[I];
			const UDynamicMeshComponent* C = D.Comp.Get();
			if (!C)
			{
				continue;
			}
			FCand Cd;
			Cd.DebrisIdx = I;
			Cd.Score = Score(C, D.SizeCm, D.Born, D.MatId, D.Mat, Cd.bSeen);
			Cands.Add(Cd);
		}
		for (const int32 R : FragRecs)
		{
			if (!Damaged.IsValidIndex(R) || Damaged[R].bDestroyed)
			{
				continue;
			}
			const FDamaged& D = Damaged[R];
			const UDynamicMeshComponent* C = D.Comp.Get();
			if (!C || D.Job.IsValid() || D.Queue.Num() > 0 || AdoptComps.Contains(D.Comp.Get()))
			{
				continue;   // being cut right now: not a candidate
			}
			FCand Cd;
			Cd.Rec = R;
			Cd.Score = Score(C, D.SizeCm, D.BornT, D.MatId, D.Mat, Cd.bSeen);
			Cands.Add(Cd);
		}
	}
	int32 NEvict = 0, NFreeze = 0;
	if (Live > MaxLive && Cands.Num() > 0)
	{
		Cands.Sort([](const FCand& L, const FCand& R) { return L.Score < R.Score; });
		const int32 N = FMath::Min3(Live - MaxLive, Cfg.EvictPerPass, Cands.Num());
		TArray<int32> GoneDebris;
		for (int32 K = 0; K < N; ++K)
		{
			const FCand& Cd = Cands[K];
			if (Cd.DebrisIdx != INDEX_NONE)
			{
				const FDebris& D = Debris[Cd.DebrisIdx];
				if (UDynamicMeshComponent* C = D.Comp.Get())
				{
					DustPiece(C, D.Mat, D.MatId, D.SizeCm, D.MassKg, Cd.bSeen);
				}
				GoneDebris.Add(Cd.DebrisIdx);
			}
			else if (Damaged.IsValidIndex(Cd.Rec))
			{
				FDamaged& D = Damaged[Cd.Rec];
				UDynamicMeshComponent* C = D.Comp.Get();
				const EBRDestMat M = D.Mat;
				const FName Id = D.MatId;
				const float Sz = D.SizeCm, Kg = D.MassKg;
				FreeRec(Cd.Rec);
				if (C)
				{
					DustPiece(C, M, Id, Sz, Kg, Cd.bSeen);
				}
			}
			++NEvict;
		}
		Evicted += NEvict;
		GoneDebris.Sort([](int32 L, int32 R) { return L > R; });
		for (const int32 I : GoneDebris)
		{
			Debris.RemoveAt(I);
		}
		bReindex |= GoneDebris.Num() > 0;
		Cands.RemoveAll([](const FCand& Cd) { return Cd.DebrisIdx != INDEX_NONE; });   // indices are stale now
	}
	if (bReindex)
	{
		DebrisIndex.Reset();
		for (int32 I = 0; I < Debris.Num(); ++I)
		{
			if (UDynamicMeshComponent* C = Debris[I].Comp.Get())
			{
				DebrisIndex.Add(FObjectKey(C), I);
			}
		}
	}
	Spawned.RemoveAll([](const TObjectPtr<UPrimitiveComponent>& P) { return !P || !IsValid(P) || P->IsBeingDestroyed(); });
	if (BRDestPipe::PiecePhysBit(16) && Cfg.ForceSleepSpeedCmS > 0.f)
	{
		SleepPass(Cfg.ForceSleepSpeedCmS, false);   // follow-up: creeping / rocking pieces -> asleep (slow twice in a row)
	}
	if (NotFrozen + FragRecs.Num() > MaxAwake)
	{
		// freeze: the least valuable awake FDebris, slow ones first (a piece frozen in flight would hang in the air)
		TArray<TPair<double, int32>> Fr;
		for (int32 I = 0; I < Debris.Num(); ++I)
		{
			const FDebris& D = Debris[I];
			const UDynamicMeshComponent* C = D.Comp.Get();
			if (!C || D.bFrozen || !C->IsSimulatingPhysics() || !C->RigidBodyIsAwake())
			{
				continue;
			}
			++Awake;
			bool bSeen = false;
			const double Sp = C->GetPhysicsLinearVelocity().Size();
			Fr.Add(TPair<double, int32>(Score(C, D.SizeCm, D.Born, D.MatId, D.Mat, bSeen) + (Sp > 50.0 ? 3.0 : 0.0), I));
		}
		for (const int32 R : FragRecs)
		{
			const UDynamicMeshComponent* C = Damaged.IsValidIndex(R) ? Damaged[R].Comp.Get() : nullptr;
			Awake += C && C->IsSimulatingPhysics() && C->RigidBodyIsAwake() ? 1 : 0;
		}
		Fr.Sort([](const TPair<double, int32>& L, const TPair<double, int32>& R) { return L.Key < R.Key; });
		for (int32 K = 0; K < Fr.Num() && Awake > MaxAwake; ++K)
		{
			FDebris& D = Debris[Fr[K].Value];
			if (FloatFixOn())
			{
				// FLOAT: freeze only a piece that rests on something (slow AND touching); a frozen piece in flight would hang there
				UDynamicMeshComponent* Cf = D.Comp.Get();
				if (!Cf || SupportChecksLeft <= 0 || Cf->GetPhysicsLinearVelocity().SizeSquared() > FMath::Square(60.0) || (--SupportChecksLeft, !PieceSupported(Cf)))
				{
					++FloatFreezeDeferred;
					continue;
				}
			}
			if (UDynamicMeshComponent* C = D.Comp.Get())
			{
				C->SetSimulatePhysics(false);
				C->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			}
			D.bFrozen = true;
			--Awake;
			++NFreeze;
		}
	}
	FloatNet();   // FLOAT: pieces resting on nothing wake (whatever removed their support)
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	if ((NEvict > 0 || NFreeze > 0) && Cfg.bLog)
	{
		UE_LOG(LogBRDest, Log, TEXT("BRDEST budget: live %d / %d, awake %d (not frozen %d) / %d (scale %.2f): %d turned to dust, %d frozen, %.2f ms"), Live - NEvict, MaxLive, Awake, NotFrozen, MaxAwake, Scale,
		       NEvict, NFreeze, Ms);
	}
	AcctFrame(Ms);
}

void UBRDestructionSubsystem::OnDebrisHit(UPrimitiveComponent* HitComp, AActor* Other, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (!HitComp)
	{
		return;
	}
	EBRDestMat Mat = EBRDestMat::Wood;
	float Size = 10.f, Mass = 1.f;
	double* LastFx = nullptr;
	static double DamagedLastFx = 0.0;
	if (const int32* I = DebrisIndex.Find(FObjectKey(HitComp)))
	{
		FDebris& D = Debris[*I];
		Mat = D.Mat;
		Size = D.SizeCm;
		Mass = D.MassKg;
		LastFx = &D.LastFx;
	}
	else if (const int32* J = CompIndex.Find(FObjectKey(HitComp)))
	{
		Mat = Damaged[*J].Mat;
		Size = Damaged[*J].SizeCm;
		Mass = Damaged[*J].MassKg;
		LastFx = &DamagedLastFx;
	}
	else
	{
		return;
	}
	const float Dv = static_cast<float>(NormalImpulse.Size() / 100.0) / FMath::Max(0.001f, Mass);   // m/s change at this contact
	if (Dv > BRDestCfg::Get().ContactMinDvMs && Now - *LastFx > BRDestCfg::Get().ContactIntervalS)
	{
		*LastFx = Now;
		BRDestFx::DebrisContact(GetWorld(), Mat, FVector(Hit.ImpactPoint), Dv, Size);
	}
}

// ─── reset / stats ───────────────────────────────────────────────────────────────────────────────────────────────────
void BRFloatDropRiders(USceneComponent* C, bool bDestroyTagged);   // W11 FLOAT (BRDestructionSubsystem_Float.cpp)

void UBRDestructionSubsystem::ResetAll()
{
	const int32 ND = Damaged.LiveNum() + Restores.Num(), NB = Debris.Num();
	++Gen;   // results of running jobs / stress steps are dropped when they land
	WaitAdoptJobs(2.0);   // CORE: workers still copying a piece's mesh (the components go below)
	for (TObjectPtr<UPhysicsConstraintComponent>& Pc : SagConstraints)
	{
		if (Pc)
		{
			Pc->BreakConstraint();
			Pc->DestroyComponent();
		}
	}
	SagConstraints.Reset();
	for (FDebris& D : Debris)
	{
		if (UDynamicMeshComponent* C = D.Comp.Get())
		{
			BRFloatDropRiders(C, true);   // W11 FLOAT: hair cards of a severed head etc. go with the piece
			C->DestroyComponent();
		}
	}
	Debris.Reset();
	DebrisIndex.Reset();
	DebrisQueue.Reset();
	for (int32 I = Damaged.Num() - 1; I >= 0; --I)
	{
		if (Damaged.IsValidIndex(I) && !Damaged[I].bExternal)
		{
			RestoreDamaged(Damaged[I]);
		}
	}
	// level objects whose records were freed (CORE): show the originals again
	for (int32 I = Restores.Num() - 1; I >= 0; --I)
	{
		const FRestore& R = Restores[I];
		if (UDynamicMeshComponent* C = R.Comp.Get())
		{
			C->DestroyComponent();
		}
		UPrimitiveComponent* S = R.Source.Get();
		if (!S)
		{
			continue;
		}
		if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(S))
		{
			RestoreIsmInstance(Ism, R.Instance, R.InstanceRel);
		}
		else
		{
			S->SetVisibility(R.bSourceVisible);
			S->SetCollisionEnabled(static_cast<ECollisionEnabled::Type>(R.SourceCollision));
			if (R.bWasSimulating && R.bConverted)
			{
				S->SetSimulatePhysics(true);
			}
		}
	}
	Restores.Reset();
	ExtInteriorSlot.Reset();
	ResetBake();
	DfResetAll();
	// QA soak (+1.5 GB after key H): source geometry built on demand during play (copies + query trees of every mesh that
	// was hit) is not kept past a reset; the pre-converted ones (built at level load, near the bench) stay
	int32 NSrcDropped = 0;
	for (auto It = Sources.CreateIterator(); It; ++It)
	{
		FSource& S = *It.Value();
		if (!S.bPre && !S.bBuilding)
		{
			It.RemoveCurrent();
			++NSrcDropped;
		}
	}
	auto Trim = [](TArray<float>& V) { if (V.Num() > 20000) { V.RemoveAt(0, V.Num() - 20000); } };
	Trim(PipeGtMs);
	Trim(PipeWorkerMs);
	Trim(PipeLatFrames);
	Trim(HitMsConverted);
	Trim(HitMsFirst);
	for (const TPair<TWeakObjectPtr<UPrimitiveComponent>, double>& K : DeferredKill)
	{
		if (UPrimitiveComponent* C = K.Key.Get())
		{
			C->DestroyComponent();
		}
	}
	DeferredKill.Reset();
	Latent.Reset();            // the registering systems reset their own bodies
	PendingFragments.Reset();
	PendingFree.Reset();
	FragRecs.Reset();
	Damaged.Reset();
	DamagedIndex.Reset();
	CompIndex.Reset();
	PendingConv.Reset();
	JobOrder.Reset();
	Uncooked.Reset();
	Waiting.Reset();
	CollActive.Reset();
	StressActive.Reset();
	PlasticActive.Reset();
	HitLogs.Reset();
	Blasts.Reset();
	StressTasks.Reset();
	Spawned.Reset();
	ThrownCount = 0;
	if (UWorld* W = GetWorld())
	{
		BRDEST_SCOPE(Surface);
		BRDamageSurface::ClearAll(W);
	}
	if (UBRCoverageSubsystem* Cov = UBRCoverageSubsystem::Get(GetWorld()))
	{
		Cov->ResetAll();   // COVERAGE hook R1 (wave 3): trees / wire / clutter / paper / coverage pieces
	}
	// every replacement / piece / query copy is unreferenced now: purge it at the next opportunity (key H is a deliberate
	// action, a GC here is better than a working set that keeps growing over a session)
	if (GEngine)
	{
		// W11 STUTTER: an incremental GC (reachability in gc.IncrementalReachabilityTimeLimit slices, purge spread over frames)
		// frees the same objects without the 0.4-0.6 s full-purge frame measured on key H; br.dest.ResetFullPurge 1 = the old one
		static IConsoleVariable* GFullPurgeCVar = IConsoleManager::Get().RegisterConsoleVariable(TEXT("br.dest.ResetFullPurge"), 0,
			TEXT("W11 STUTTER: 1 = key H forces a full-purge GC in one frame (old); 0 = an incremental GC (default)."), ECVF_Default);
		GEngine->ForceGarbageCollection(GFullPurgeCVar && GFullPurgeCVar->GetInt() != 0);
	}
	UE_LOG(LogBRDest, Log, TEXT("BRDEST reset: %d objects restored, %d debris removed, %d on-demand sources dropped (%d pre-converted kept)"), ND, NB,
	       NSrcDropped, Sources.Num());
}

int32 UBRDestructionSubsystem::GetDamagedCount() const
{
	return Damaged.LiveNum();
}

int32 UBRDestructionSubsystem::GetDebrisCount() const
{
	return Debris.Num() + FragRecs.Num();   // CORE: live pieces (lightweight + promoted)
}

FString UBRDestructionSubsystem::StatsString() const
{
	float A50, A95, AMax, B50, B95, BMax;
	Percentiles(HitMsConverted, A50, A95, AMax);
	Percentiles(HitMsFirst, B50, B95, BMax);
	int32 Active = 0;
	for (const FDebris& D : Debris)
	{
		Active += D.bFrozen ? 0 : 1;
	}
	int32 Ready = 0, Pre = 0;
	for (const TPair<TObjectKey<UStaticMesh>, TSharedPtr<FSource, ESPMode::ThreadSafe>>& S : Sources)
	{
		Ready += S.Value->bReady ? 1 : 0;
		Pre += S.Value->bPre && S.Value->bReady ? 1 : 0;
	}
	auto P = [](TArray<float> V, float Q)
	{
		if (V.Num() == 0)
		{
			return 0.f;
		}
		V.Sort();
		return V[FMath::Clamp(FMath::RoundToInt(Q / 100.f * (V.Num() - 1)), 0, V.Num() - 1)];
	};
	return FString::Printf(TEXT("BRDEST stats: hits %d | damaged objects %d (rigid %d) | debris %d (active %d, waiting %d) | sources %d ready / %d (%d pre-converted) | sync hit ms converted p50 %.2f p95 %.2f max %.2f (n=%d) | first-hit ms p50 %.2f p95 %.2f max %.2f (n=%d) | BRPIPE gt ms p50 %.2f p90 %.2f p99 %.2f max %.2f (n=%d), worker ms p50 %.1f p99 %.1f, latency frames p50 %.0f p99 %.0f max %.0f | jobs %d launched %d applied %d stale, cooks %d, overflow FX %d, stress failures %d | clutter collision comps %d | pieces %d debris + %d records (promoted %d, hibernated %d, crushed %d, evicted %d, latent %d waiting / %d replaced)"),
	                       HitCount, Damaged.LiveNum(), ThrownCount, Debris.Num(), Active, DebrisQueue.Num(), Ready, Sources.Num(), Pre, A50, A95, AMax, HitMsConverted.Num(), B50, B95,
	                       BMax, HitMsFirst.Num(), P(PipeGtMs, 50), P(PipeGtMs, 90), P(PipeGtMs, 99), P(PipeGtMs, 100), PipeGtMs.Num(), P(PipeWorkerMs, 50), P(PipeWorkerMs, 99),
	                       P(PipeLatFrames, 50), P(PipeLatFrames, 99), P(PipeLatFrames, 100), JobsLaunched, JobsApplied, JobsStale, CooksRequested, OverflowFx, StressFailures,
	                       PreparedCollisionComps, Debris.Num(), FragRecs.Num(), Promotions, Hibernations, Pulverized, Evicted, Latent.Num(), LatentReplaced) +
	       // QA (wave 3) k=v tokens sampled by the bench
	       FString::Printf(TEXT(" | pieces=%d awake=%d records=%d hib=%d dust=%d crushed=%d promo=%d lost=%d srcs=%d recslots=%d blastquiet=%d postblastslept=%d asynccooked=%d cookfallback=%d jobsongt=%d jobsongt_ms=%.0f baked=%d ws_mb=%.0f physmax_ms=%.0f physguard=%d physslept=%d physdusted=%d runaways=%d"), Debris.Num() + FragRecs.Num(),
	                       AwakeBodies(), FragRecs.Num(), Hibernations, Evicted, Pulverized, Promotions, Lost, Sources.Num(), Damaged.Num(), BlastQuiet, PostBlastSlept,
	                       AsyncCooked, AsyncCookFallbacks, BRDestPipe::JobsOnGameThread(), BRDestPipe::JobsOnGameThreadMs(), BakedPieces,
	                       static_cast<double>(FPlatformMemory::GetStats().UsedPhysical) / (1024.0 * 1024.0), PhysMaxStepMs, PhysGuardActs, PhysGuardSlept, PhysGuardDusted, Runaways);
}

int32 UBRDestructionSubsystem::AwakeBodies() const
{
	int32 N = 0;
	for (const FDebris& D : Debris)
	{
		const UDynamicMeshComponent* C = D.Comp.Get();
		N += C && !D.bFrozen && C->IsSimulatingPhysics() && C->RigidBodyIsAwake() ? 1 : 0;
	}
	for (const int32 R : FragRecs)
	{
		const UDynamicMeshComponent* C = Damaged.IsValidIndex(R) ? Damaged[R].Comp.Get() : nullptr;
		N += C && C->IsSimulatingPhysics() && C->RigidBodyIsAwake() ? 1 : 0;
	}
	return N;
}

FString UBRDestructionSubsystem::DescribeComponent(const UPrimitiveComponent* C) const
{
	if (!C)
	{
		return TEXT("?");
	}
	if (const int32* I = CompIndex.Find(FObjectKey(C)))
	{
		return Damaged[*I].Name;
	}
	if (const int32* Di = DebrisIndex.Find(FObjectKey(C)))
	{
		const FDebris& Db = Debris[*Di];
		return Db.Name.IsEmpty() ? FString::Printf(TEXT("debris (%s)"), MatName(Db.Mat)) : FString::Printf(TEXT("piece %s"), *Db.Name);
	}
	if (const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C))
	{
		if (Sm->GetStaticMesh())
		{
			return Sm->GetStaticMesh()->GetName();
		}
	}
	return C->GetOwner() ? C->GetOwner()->GetName() : C->GetName();
}

void UBRDestructionSubsystem::Survey()
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	PrepareWorld();
	TMap<FString, int32> PerMat;
	TSet<FString> Unknown;
	int32 NComp = 0;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		TInlineComponentArray<UStaticMeshComponent*> Comps(*It);
		for (UStaticMeshComponent* C : Comps)
		{
			if (!C || !C->GetStaticMesh() || IsOwnComponent(C))
			{
				continue;
			}
			++NComp;
			FString Obj = C->GetStaticMesh()->GetName() + TEXT(" ") + C->GetName() + TEXT(" ") + It->GetName();
#if WITH_EDITOR
			Obj += TEXT(" ") + It->GetActorLabel();
#endif
			for (int32 K = 0; K < C->GetNumMaterials(); ++K)
			{
				UMaterialInterface* Mi = C->GetMaterial(K);
				const UMaterial* Base = Mi ? Mi->GetBaseMaterial() : nullptr;
				if (Base && (Base->GetName() == TEXT("M_BR_Foliage") || Base->GetName() == TEXT("M_BR_Grass")))
				{
					PerMat.FindOrAdd(TEXT("pass-through"))++;
					continue;
				}
				const FBRMaterialDef* D = ClassifyNamesDef(Mi ? Mi->GetName() : FString(), Obj);
				PerMat.FindOrAdd(D ? D->Id.ToString() : FString(TEXT("UNCLASSIFIED")))++;
				if (!D)
				{
					Unknown.Add(FString::Printf(TEXT("%s | %s"), Mi ? *Mi->GetName() : TEXT("-"), *Obj));
				}
			}
		}
	}
	FString S;
	for (const TPair<FString, int32>& P : PerMat)
	{
		S += FString::Printf(TEXT("%s=%d "), *P.Key, P.Value);
	}
	UE_LOG(LogBRDest, Display, TEXT("BRDEST survey: %d mesh components; slots per material: %s; unclassified %d"), NComp, *S, Unknown.Num());
	for (const FString& U : Unknown)
	{
		UE_LOG(LogBRDest, Display, TEXT("BRDEST survey unclassified: %s"), *U);
	}
}
