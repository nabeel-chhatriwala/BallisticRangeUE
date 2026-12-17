// COVERAGE (WAVE 3): subsystem, data access, survey tool, reset. Policies: BRCoverageTrees.cpp, BRCoverageWire.cpp,
// BRCoverageClutter.cpp, BRCoverageTargets.cpp, BRCoverageAssembly.cpp.
#include "Destruction/BRCoverage.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "Destruction/BRCoverageImpl.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Engine/LevelStreaming.h"
#include "HAL/LowLevelMemTracker.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "UObject/Package.h"
#include "HAL/FileManager.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "Weapon/BRRangeTargets.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Rendering/StaticMeshVertexBuffer.h"
#include "Rendering/PositionVertexBuffer.h"
#include "StaticMeshResources.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCov, Log, All);

// ─── data ────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRCoverage
{
namespace
{
TSharedPtr<FJsonObject> GCfg;
int32 GCfgVersion = -1;
double GCfgCheckT = -1.0;
FDateTime GCfgStamp;
}

TSharedPtr<FJsonObject> Cfg()
{
	// coverage.json is not one of BRData's folders: re-read when its mtime changes (checked at most ~1 Hz) or BRData reloads
	const double Now = FPlatformTime::Seconds();
	if (GCfg.IsValid() && GCfgVersion == BRData::Version() && Now - GCfgCheckT < 1.0)
	{
		return GCfg;
	}
	GCfgCheckT = Now;
	const FString Path = BRData::Root() / TEXT("coverage.json");
	const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Path);
	if (!GCfg.IsValid() || GCfgVersion != BRData::Version() || Stamp != GCfgStamp)
	{
		FString Err;
		TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(Path, &Err);
		if (!J.IsValid())
		{
			if (!GCfg.IsValid())
			{
				UE_LOG(LogBRCov, Warning, TEXT("BRCOV coverage.json not loaded (%s): code defaults"), *Err);
			}
			J = GCfg.IsValid() ? GCfg : MakeShared<FJsonObject>();
		}
		GCfg = J;
		GCfgVersion = BRData::Version();
		GCfgStamp = Stamp;
	}
	return GCfg;
}

double Num(const TCHAR* Path, double Default)
{
	return BRData::Num(Cfg(), Path, Default);
}

bool Bool(const TCHAR* Path, bool Default)
{
	return BRData::Bool(Cfg(), Path, Default);
}

FString Str(const TCHAR* Path, const FString& Default)
{
	return BRData::Str(Cfg(), Path, Default);
}
}

// ─── subsystem ───────────────────────────────────────────────────────────────────────────────────────────────────────
UBRCoverageSubsystem* UBRCoverageSubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<UBRCoverageSubsystem>() : nullptr;
}

void UBRCoverageSubsystem::Deinitialize()
{
	// tree jobs / model builds hold only shared data (no UObject): let the running ones finish before the world goes
	const double T0 = FPlatformTime::Seconds();
	// LEAD 2026-11-29: queued model builds read the tree UStaticMesh (source description / render data) on workers; the engine
	// destroys those meshes right after this at exit. Abort the queued ones, then wait for the one that is loading (its
	// LoadMeshDescription holds the source-model lock and cannot be interrupted; a 4M-tri tree takes a few seconds).
	for (const TPair<TObjectKey<UStaticMesh>, TSharedPtr<BRCoverage::FTreeModel, ESPMode::ThreadSafe>>& M : Models)
	{
		M.Value->bAbort = true;
	}
	for (const TSharedPtr<BRCoverage::FTree>& T : Trees)
	{
		while (T.IsValid() && T->Job.IsValid() && !T->Job->bDone && FPlatformTime::Seconds() - T0 < 5.0)
		{
			FPlatformProcess::Sleep(0.002f);
		}
	}
	for (const TPair<TObjectKey<UStaticMesh>, TSharedPtr<BRCoverage::FTreeModel, ESPMode::ThreadSafe>>& M : Models)
	{
		while (!M.Value->bDone && FPlatformTime::Seconds() - T0 < 60.0)
		{
			FPlatformProcess::Sleep(0.002f);
		}
	}
	UE_CLOG(FPlatformTime::Seconds() - T0 > 0.25, LogTemp, Display, TEXT("BRCOV deinit waited %.2f s for tree jobs / model builds"),
	        FPlatformTime::Seconds() - T0);
	++Gen;
	Super::Deinitialize();
}

void UBRCoverageSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	Now += DeltaTime;
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	LevelCheckT += DeltaTime;
	if (!bLevelsReady && LevelCheckT > 1.0)
	{
		LevelCheckT = 0.0;
		// W14 CORE: BRMap::StreamingSettled (unloaded light / dress presets and maps without sublevels pass)
		const bool bAll = BRMap::StreamingSettled(W);
		if (bAll)
		{
			bLevelsReady = true;
			PrebuildTreeModels();
			BuildTreeInstanceIndex();
			BuildClutterIndex();
#if BRCOV_WIP
			BuildStructures();
#endif
		}
	}
	// W12 DEST (STUTTER request): named trace scopes -- the key-H frames showed 18-29 + 35-40 ms exclusive in this Tick;
	// a slow tick (> 8 ms) also logs its split ("BRCOV slow tick")
	double Tk[5] = {0, 0, 0, 0, 0};
	double Tq = FPlatformTime::Seconds();
	auto Lap = [&Tq](double& Slot)
	{
		const double N = FPlatformTime::Seconds();
		Slot = (N - Tq) * 1000.0;
		Tq = N;
	};
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(BRCov_TickTrees);
		TickTrees(DeltaTime);
	}
	Lap(Tk[0]);
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(BRCov_TickTreeProxies);
		TickTreeProxies(DeltaTime);
	}
	Lap(Tk[1]);
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(BRCov_TickClutter);
		TickClutter();
	}
	Lap(Tk[2]);
#if BRCOV_WIP
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(BRCov_TickCards);
		TickCards();
	}
	Lap(Tk[3]);
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(BRCov_TickStructures);
		TickStructures();
	}
	Lap(Tk[4]);
#endif
	const double TkSum = Tk[0] + Tk[1] + Tk[2] + Tk[3] + Tk[4];
	UE_CLOG(TkSum > 8.0, LogTemp, Log, TEXT("BRCOV slow tick %.1f ms: trees %.1f, tree proxies %.1f, clutter %.1f, cards %.1f, structures %.1f (near scans %d)"), TkSum, Tk[0], Tk[1], Tk[2], Tk[3],
	        Tk[4], NearScans);
}

bool UBRCoverageSubsystem::HandleBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, bool bReplay, FBRHitResponse& Out)
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageHits"));
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!C)
	{
		return false;
	}
	NoteTreeImpact(FVector(Hit.ImpactPoint));   // bodiless level trees: real bodies around fresh impacts (debris)
	{
		FHitResult Mapped;
		if (MapNearBodyHit(Hit, Mapped))
		{
			return HandleTreeHit(Mapped, Bullet, DistM, bReplay, Out);   // a near body stands for its level tree
		}
	}
#if BRCOV_WIP
	if (StructCompIndex.Contains(FObjectKey(C)) || IsStructMember(C))
	{
		return HandleStructHit(Hit, Bullet, DistM, bReplay, Out);
	}
#endif
	if (TreeCompIndex.Contains(FObjectKey(C)) || (Cast<UInstancedStaticMeshComponent>(C) && IsTreeComponent(C)))
	{
		return HandleTreeHit(Hit, Bullet, DistM, bReplay, Out);
	}
#if BRCOV_WIP
	if (UBRTargetSubsystem* Tg = GetWorld() ? GetWorld()->GetSubsystem<UBRTargetSubsystem>() : nullptr)
	{
		const int32 Ti = Tg->TargetOfComponent(C);
		if (Ti != INDEX_NONE && !Tg->GetTargets()[Ti].bSteel && HandlePaperHit(Hit, Bullet, DistM, bReplay, Out))
		{
			return true;
		}
	}
#endif
	if (IsWireHit(Hit))
	{
		return HandleWireHit(Hit, Bullet, DistM, bReplay, Out);
	}
	if (Cast<UInstancedStaticMeshComponent>(C) && HandleClutterHit(Hit, Bullet, DistM, bReplay, Out))
	{
		return true;
	}
	return false;
}

bool UBRCoverageSubsystem::TraceSegment(const FVector& From, const FVector& To, FHitResult& Out) const
{
	LLM_SCOPE_BYNAME(TEXT("BR/CoverageHits"));
	FHitResult A, B, Cs, Ti;
	bool bA = TraceTrees(From, To, A);
	// level trees without instance bodies: their bark, from the tree models (BRCoverageTreeCollision.cpp)
	if (TraceTreeInstances(From, To, Ti) && (!bA || Ti.Distance < A.Distance))
	{
		A = Ti;
		bA = true;
	}
	const bool bB = TraceClutter(From, To, B);
#if BRCOV_WIP
	if (TraceStructures(From, To, Cs) && (!bA || Cs.Distance < A.Distance))
	{
		A = Cs;
		bA = true;
	}
#endif
	if (bA && (!bB || A.Distance <= B.Distance))
	{
		Out = A;
		return true;
	}
	if (bB)
	{
		Out = B;
		return true;
	}
	return false;
}

bool UBRCoverageSubsystem::OwnsComponent(const UPrimitiveComponent* C) const
{
	if (const int32* Ci = C ? NearCompIndex.Find(FObjectKey(C)) : nullptr)
	{
		return TreeModelReady(*Ci);   // near tree bodies: bullets take the bark hit from TraceSegment (once the model is built)
	}
	return C && (TreeCompIndex.Contains(FObjectKey(C)) || StructCompIndex.Contains(FObjectKey(C)));
}

void UBRCoverageSubsystem::ResetAll()
{
	++Gen;
	bNearDirty = true;   // restored level trees get their near bodies back
	int32 NT = 0;
	for (const TSharedPtr<BRCoverage::FTree>& T : Trees)
	{
		if (T.IsValid() && !T->bDead)
		{
			RestoreTree(*T);
			++NT;
		}
	}
	for (TObjectPtr<UPhysicsConstraintComponent>& H : Hinges)
	{
		if (H)
		{
			H->DestroyComponent();
		}
	}
	Hinges.Reset();
	Trees.Reset();
	TreeIndex.Reset();
	TreeCompIndex.Reset();
	TreeJobOrder.Reset();
	for (TObjectPtr<UPrimitiveComponent>& C : Owned)
	{
		if (C && IsValid(C))
		{
			C->DestroyComponent();
		}
	}
	Owned.Reset();
	RestoreClutter();
#if BRCOV_WIP
	RestoreCards();
	RestoreStructures();
#endif
	Wires.Reset();
	UE_LOG(LogBRCov, Log, TEXT("BRCOV reset: %d trees restored"), NT);
}

void UBRCoverageSubsystem::Flush(double TimeoutS)
{
	const double T0 = FPlatformTime::Seconds();
	while (FPlatformTime::Seconds() - T0 < TimeoutS)
	{
		bool bBusy = false;
		for (const TSharedPtr<BRCoverage::FTree>& T : Trees)
		{
			bBusy |= T.IsValid() && T->Job.IsValid();
		}
		if (!bBusy)
		{
			return;
		}
		FPlatformProcess::Sleep(0.001f);
		TickTrees(0.f);
	}
}

FString UBRCoverageSubsystem::StatsString() const
{
	int32 Live = 0, Free = 0;
	for (const TSharedPtr<BRCoverage::FTree>& T : Trees)
	{
		Live += T.IsValid() && !T->bDead ? 1 : 0;
		Free += T.IsValid() && !T->bDead && T->bFree ? 1 : 0;
	}
	TArray<float> V = HitMs;
	V.Sort();
	return FString::Printf(TEXT("BRCOV stats: trees %d (pieces %d), hits %d (trees %d, snaps %d, fells %d, wire %d / cuts %d [crossings %d, on wire faces %d, intercepted %d], clutter %d), models %d, hit ms p50 %.2f p99 %.2f max %.2f"),
	                       Live, Free, HitCount, TreeHits, TreeSnaps, TreeFells, WireHits, WireCuts, WireChecks, WireFaces, WireIntercepts, ClutterHits, Models.Num(), V.Num() ? V[V.Num() / 2] : 0.f,
	                       V.Num() ? V[FMath::Min(V.Num() - 1, (V.Num() * 99) / 100)] : 0.f, V.Num() ? V.Last() : 0.f);
}

static FAutoConsoleCommandWithWorldAndArgs GBrCovStats(TEXT("br.cov.Stats"), TEXT("Coverage counters + per-hit timings (log)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			UE_LOG(LogBRCov, Display, TEXT("%s"), *S->StatsString());
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrCovReset(TEXT("br.cov.Reset"), TEXT("Coverage state back to the level as loaded (part of key H)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			S->ResetAll();
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrCovFlush(TEXT("br.cov.Flush"), TEXT("Waits until no coverage job is in flight (tests)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			S->Flush(3.0);
		}
	}));

// ─── survey ──────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
/** Connectivity of the render LOD0 per material section (welded by position): components, biggest component. */
FString CovSectionConnectivity(UStaticMesh* M)
{
	const FStaticMeshRenderData* RD = M ? M->GetRenderData() : nullptr;
	if (!RD || RD->LODResources.Num() == 0)
	{
		return TEXT("    (no render data)\n");
	}
	const FStaticMeshLODResources& L = RD->LODResources[0];
	const FPositionVertexBuffer& Pos = L.VertexBuffers.PositionVertexBuffer;
	if (!Pos.GetVertexData() || L.IndexBuffer.GetIndexDataSize() == 0)
	{
		return TEXT("    (no CPU render data)\n");
	}
	const FIndexArrayView Idx = L.IndexBuffer.GetArrayView();
	const int32 NV = Pos.GetNumVertices();
	TMap<FVector3f, int32> Weld;
	TArray<int32> Vid;
	Vid.SetNumUninitialized(NV);
	for (int32 I = 0; I < NV; ++I)
	{
		const FVector3f P = Pos.VertexPosition(I);
		if (const int32* F = Weld.Find(P))
		{
			Vid[I] = *F;
		}
		else
		{
			Vid[I] = Weld.Num();
			Weld.Add(P, Vid[I]);
		}
	}
	TArray<int32> Parent;
	Parent.SetNumUninitialized(Weld.Num());
	for (int32 I = 0; I < Parent.Num(); ++I)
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
	FString Out;
	for (int32 S = 0; S < L.Sections.Num(); ++S)
	{
		const FStaticMeshSection& Sec = L.Sections[S];
		for (int32 I = 0; I < Parent.Num(); ++I)
		{
			Parent[I] = I;
		}
		TSet<int32> Used;
		for (uint32 T = 0; T < Sec.NumTriangles; ++T)
		{
			const int32 A = Vid[Idx[Sec.FirstIndex + T * 3]], B = Vid[Idx[Sec.FirstIndex + T * 3 + 1]], C = Vid[Idx[Sec.FirstIndex + T * 3 + 2]];
			Used.Add(A);
			Used.Add(B);
			Used.Add(C);
			const int32 Ra = Find(A), Rb = Find(B), Rc = Find(C);
			Parent[Rb] = Ra;
			Parent[Find(Rc)] = Find(Ra);
		}
		TMap<int32, int32> CompTris;
		TMap<int32, FBox3f> CompBox;
		for (uint32 T = 0; T < Sec.NumTriangles; ++T)
		{
			const int32 I0 = Idx[Sec.FirstIndex + T * 3];
			const int32 R = Find(Vid[I0]);
			CompTris.FindOrAdd(R)++;
			FBox3f& Bx = CompBox.FindOrAdd(R, FBox3f(ForceInit));
			for (int32 K = 0; K < 3; ++K)
			{
				Bx += Pos.VertexPosition(Idx[Sec.FirstIndex + T * 3 + K]);
			}
		}
		int32 BigR = INDEX_NONE, BigN = 0;
		for (const TPair<int32, int32>& P : CompTris)
		{
			if (P.Value > BigN)
			{
				BigN = P.Value;
				BigR = P.Key;
			}
		}
		// size distribution of the components (median extent)
		TArray<float> Ext;
		for (const TPair<int32, FBox3f>& P : CompBox)
		{
			Ext.Add(P.Value.GetExtent().GetMax() * 2.f);
		}
		Ext.Sort();
		const FBox3f Big = BigR != INDEX_NONE ? CompBox[BigR] : FBox3f(ForceInit);
		Out += FString::Printf(TEXT("    sec %d mat %d: %u tris, %d comps (median extent %.1f cm, max %.1f), biggest %d tris box [%s]-[%s]\n"), S, Sec.MaterialIndex,
		                       Sec.NumTriangles, CompTris.Num(), Ext.Num() ? Ext[Ext.Num() / 2] : 0.f, Ext.Num() ? Ext.Last() : 0.f, BigN, *FVector(Big.Min).ToString(),
		                       *FVector(Big.Max).ToString());
	}
	return Out;
}
}

void UBRCoverageSubsystem::Survey(const FString& Filter)
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	const FString F = Filter.ToLower();
	FString Out;
	TSet<UStaticMesh*> Analysed;
	int32 N = 0;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		AActor* A = *It;
		const ULevel* L = A->GetLevel();
		const FString Lvl = L ? FPaths::GetBaseFilename(L->GetOutermost()->GetName()) : FString();
		FString ALabel = A->GetName();
#if WITH_EDITOR
		ALabel = A->GetActorLabel();
#endif
		TInlineComponentArray<UStaticMeshComponent*> Comps(A);
		for (UStaticMeshComponent* C : Comps)
		{
			UStaticMesh* M = C ? C->GetStaticMesh() : nullptr;
			if (!M)
			{
				continue;
			}
			const FString Names = (Lvl + TEXT(" ") + ALabel + TEXT(" ") + A->GetName() + TEXT(" ") + M->GetName() + TEXT(" ") + C->GetName()).ToLower();
			if (!F.IsEmpty() && F != TEXT("all") && !Names.Contains(F))
			{
				continue;
			}
			UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(C);
			const FStaticMeshRenderData* RD = M->GetRenderData();
			const int32 Tris = RD && RD->LODResources.Num() > 0 ? RD->LODResources[0].GetNumTriangles() : 0;
			FTransform T0 = C->GetComponentTransform();
			if (I && I->GetInstanceCount() > 0)
			{
				I->GetInstanceTransform(0, T0, true);
			}
			const FVector Ext = M->GetBounds().BoxExtent * T0.GetScale3D().GetAbs();
			Out += FString::Printf(TEXT("%s | %s | %s | %s | mesh %s | inst %d | tris %d lods %d nanite %d | coll %d obj %d vis %d | ext %s | loc %s | cull %d-%d\n"), *Lvl, *ALabel,
			                       *A->GetName(), *C->GetClass()->GetName(), *M->GetName(), I ? I->GetInstanceCount() : 1, Tris, RD ? RD->LODResources.Num() : 0,
			                       M->IsNaniteEnabled() ? 1 : 0, static_cast<int32>(C->GetCollisionEnabled()), static_cast<int32>(C->GetCollisionObjectType()),
			                       C->IsVisible() ? 1 : 0, *Ext.ToString(), *T0.GetLocation().ToString(), I ? I->InstanceStartCullDistance : 0, I ? I->InstanceEndCullDistance : 0);
			for (int32 K = 0; K < C->GetNumMaterials(); ++K)
			{
				UMaterialInterface* Mi = C->GetMaterial(K);
				const UMaterial* Base = Mi ? Mi->GetBaseMaterial() : nullptr;
				const FBRMaterialDef* D = UBRDestructionSubsystem::ClassifyNamesDef(Mi ? Mi->GetName() : FString(), Names);
				const TArray<FName> Slots = C->GetMaterialSlotNames();
				const FString SlotName = Slots.IsValidIndex(K) ? Slots[K].ToString() : FString(TEXT("?"));
				Out += FString::Printf(TEXT("    slot %d %s: %s (base %s, blend %d, twosided %d) -> %s\n"), K, *SlotName,
				                       Mi ? *Mi->GetName() : TEXT("null"), Base ? *Base->GetName() : TEXT("-"), Mi ? static_cast<int32>(Mi->GetBlendMode()) : -1,
				                       Mi && Mi->IsTwoSided() ? 1 : 0, D ? *D->Id.ToString() : TEXT("(unclassified)"));
			}
			if (!Analysed.Contains(M) && Tris > 0 && Tris < 400000 && (F == TEXT("veg") || F == TEXT("fence") || F == TEXT("target") || Names.Contains(TEXT("range_veg")) || Names.Contains(TEXT("chain"))))
			{
				Analysed.Add(M);
				Out += CovSectionConnectivity(M);
			}
			++N;
		}
	}
	const FString Path = FPaths::ProjectSavedDir() / TEXT("BRCov") / FString::Printf(TEXT("survey_%s.txt"), F.IsEmpty() ? TEXT("all") : *F);
	FFileHelper::SaveStringToFile(Out, *Path);
	UE_LOG(LogBRCov, Log, TEXT("BRCOV survey '%s': %d components -> %s"), *F, N, *Path);
}

static FAutoConsoleCommandWithWorldAndArgs GBrCovSurvey(TEXT("br.cov.Survey"), TEXT("br.cov.Survey [filter|all|veg|fence|target]: level primitives -> Saved/BRCov/survey_<filter>.txt"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			S->Survey(A.Num() > 0 ? A[0] : FString());
		}
	}));
