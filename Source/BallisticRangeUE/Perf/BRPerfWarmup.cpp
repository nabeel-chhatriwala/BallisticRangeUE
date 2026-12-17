// W11 STUTTER: asset warm-up (see BRPerfWarmup.h). Measured in the user's scenario (wave 11 baseline, CSV events): 48 sync
// FlushAsyncLoading in 4 minutes, the frames around them 0.25-0.94 s (first m700 942 ms, ar15 808 ms, m82 653 ms, katana
// 248 ms, key H respawn 806 + 188 + 216 ms).
#include "Perf/BRPerfWarmup.h"
#include "Campaign/BRCampaignTravel.h"   // W14 CORE
#include "Perf/BRPerfLoad.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/UObjectHash.h"
#include "UObject/UObjectGlobals.h"
#include "Components/SceneCaptureComponent2D.h"   // W12 STUTTER
#include "EngineUtils.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWarm, Log, All);

static TAutoConsoleVariable<int32> CVarBRPerfArProbe(TEXT("br.perf.ArProbe"), 1,
	TEXT("W11 STUTTER: 1 = BRPerfLoad::LoadIfExists asks the asset registry before LoadObject (no FlushAsyncLoading for missing variants); 0 = plain LoadObject."));
static int32 GBRPerfProbeSkips = 0;

bool BRPerfLoad::MayExist(const FString& ObjectPath)
{
	if (CVarBRPerfArProbe.GetValueOnGameThread() == 0 || ObjectPath.IsEmpty())
	{
		return true;
	}
	// a file-system probe of the package (what LoadObject does for a missing name, minus its FlushAsyncLoading), cached per
	// package. Not the asset registry: in the uncooked -game it does not know every package yet when the player's arms are
	// built (wave 11 A/B: the hero arms rendered with their untextured import materials).
	static TMap<FString, bool> GExists;
	const FString Pkg = FPackageName::ObjectPathToPackageName(ObjectPath);
	if (const bool* Known = GExists.Find(Pkg))
	{
		return *Known;
	}
	const bool bExists = FindPackage(nullptr, *Pkg) != nullptr || FPackageName::DoesPackageExist(Pkg);
	GExists.Add(Pkg, bExists);
	if (!bExists)
	{
		++GBRPerfProbeSkips;
	}
	return bExists;
}

static TAutoConsoleVariable<int32> CVarBRWarmup(TEXT("br.perf.Warmup"), -1,
	TEXT("W11 STUTTER asset warm-up at world start: -1 = perf.json warmup.enabled, 0 = off (rollback), 1 = on. Read at BeginPlay."));

namespace BRWarmImpl
{
float CommitGB()
{
	return static_cast<float>(static_cast<double>(FPlatformMemory::GetStats().UsedVirtual) / (1024.0 * 1024.0 * 1024.0));
}

TArray<FString> StrArr(const TSharedPtr<FJsonObject>& J, const FString& Path)
{
	TArray<FString> R;
	const TSharedPtr<FJsonValue> V = BRData::Get(J, Path);
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (V.IsValid() && V->TryGetArray(A) && A)
	{
		for (const TSharedPtr<FJsonValue>& E : *A)
		{
			FString S;
			if (E.IsValid() && E->TryGetString(S) && !S.IsEmpty() && !S.StartsWith(TEXT("_")))
			{
				R.Add(S);
			}
		}
	}
	return R;
}

FString LearnedPath()
{
	return FPaths::ProjectSavedDir() / TEXT("BRPerf") / TEXT("warmup_learned.json");
}

bool Excluded(const FString& Pkg, const TArray<FString>& Exclude)
{
	if (!Pkg.StartsWith(TEXT("/")) || Pkg.StartsWith(TEXT("/Script/")) || Pkg.StartsWith(TEXT("/Temp/")) || Pkg.StartsWith(TEXT("/Memory/")) ||
	    Pkg.Contains(TEXT("__ExternalActors__")) || Pkg.Contains(TEXT("__ExternalObjects__")))
	{
		return true;
	}
	for (const FString& E : Exclude)
	{
		if (!E.IsEmpty() && Pkg.StartsWith(E))
		{
			return true;
		}
	}
	return false;
}
}

static FAutoConsoleCommandWithWorldAndArgs GBrWarmStatus(TEXT("br.perf.warm.status"), TEXT("W11 STUTTER: asset warm-up progress / result and the sync loads seen in play."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRPerfWarmup* S = UBRPerfWarmup::Get(W))
		{
			UE_LOG(LogBRWarm, Display, TEXT("%s"), *S->StatusString());
		}
	}));

UBRPerfWarmup* UBRPerfWarmup::Get(const UObject* WorldContext)
{
	UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRPerfWarmup>() : nullptr;
}

void UBRPerfWarmup::LoadCfg()
{
	FString Err;
	TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("perf.json"), &Err);
	if (!J.IsValid())
	{
		J = MakeShared<FJsonObject>();
	}
	FCfg C;
	C.bEnabled = BRData::Bool(J, TEXT("warmup.enabled"), C.bEnabled);
	C.StartDelayS = static_cast<float>(BRData::Num(J, TEXT("warmup.startDelayS"), C.StartDelayS));
	C.MaxInFlight = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("warmup.maxInFlight"), C.MaxInFlight)), 1, 64);
	C.bLearn = BRData::Bool(J, TEXT("warmup.learn"), C.bLearn);
	C.bLogSync = BRData::Bool(J, TEXT("warmup.logSyncLoads"), C.bLogSync);
	C.MaxLearned = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("warmup.maxLearned"), C.MaxLearned)), 0, 20000);
	C.LearnAfterS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("warmup.learnAfterS"), C.LearnAfterS)));
	C.bPrewarmCaptures = BRData::Bool(J, TEXT("warmup.prewarmCaptures"), C.bPrewarmCaptures);
	C.PrewarmCaptureFrame = static_cast<int32>(BRData::Num(J, TEXT("warmup.prewarmCaptureFrame"), C.PrewarmCaptureFrame));   // W12 STUTTER
	C.Folders = BRWarmImpl::StrArr(J, TEXT("warmup.folders"));
	C.Classes = BRWarmImpl::StrArr(J, TEXT("warmup.classes"));
	C.Packages = BRWarmImpl::StrArr(J, TEXT("warmup.packages"));
	C.Exclude = BRWarmImpl::StrArr(J, TEXT("warmup.exclude"));
	Cfg = MoveTemp(C);
}

void UBRPerfWarmup::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	LoadCfg();
	// remembered sync loads of earlier sessions
	FString Text;
	if (FFileHelper::LoadFileToString(Text, *BRWarmImpl::LearnedPath()))
	{
		TSharedPtr<FJsonObject> J;
		const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
		const TSharedPtr<FJsonObject>* P = nullptr;
		if (FJsonSerializer::Deserialize(R, J) && J.IsValid() && J->TryGetObjectField(TEXT("packages"), P) && P && P->IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Kv : (*P)->Values)
			{
				double N = 1.0;
				if (Kv.Value.IsValid())
				{
					Kv.Value->TryGetNumber(N);
				}
				Learned.Add(Kv.Key, FMath::Max(1, static_cast<int32>(N)));
			}
		}
	}
	SyncHandle = FCoreDelegates::OnSyncLoadPackage.AddUObject(this, &UBRPerfWarmup::OnSyncLoad);
}

// W14 CORE: the held assets survive a campaign map travel (no unload + reload of the same weapons / FX / materials); the
// next world's warm-up releases them once it is done (it holds what it needs itself by then)
namespace BRWarmCarry
{
struct FHolder : public FGCObject
{
	TArray<TObjectPtr<UObject>> Objs;
	virtual void AddReferencedObjects(FReferenceCollector& C) override { C.AddReferencedObjects(Objs); }
	virtual FString GetReferencerName() const override { return TEXT("BRPerfWarmupTravelCarry"); }
};
FHolder& Holder()
{
	static FHolder* H = new FHolder();   // module lifetime
	return *H;
}
void Release(const TCHAR* Why)
{
	if (Holder().Objs.Num() > 0)
	{
		UE_LOG(LogBRWarm, Display, TEXT("BRWARM released %d assets carried over the map travel (%s)"), Holder().Objs.Num(), Why);
		Holder().Objs.Reset();
	}
}
}

void UBRPerfWarmup::Deinitialize()
{
	FCoreDelegates::OnSyncLoadPackage.Remove(SyncHandle);
	SaveLearned();
	if (UBRCampaignTravel::IsTravelling() && Keep.Num() > 0)
	{
		BRWarmCarry::Holder().Objs.Append(Keep);   // W14 CORE
		UE_LOG(LogBRWarm, Display, TEXT("BRWARM carrying %d held assets over the map travel"), Keep.Num());
	}
	Keep.Reset();
	Super::Deinitialize();
}

void UBRPerfWarmup::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	LoadCfg();
	const int32 Ov = CVarBRWarmup.GetValueOnGameThread();
	bActive = Ov < 0 ? Cfg.bEnabled : Ov > 0;
	FString V;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRWarmup="), V))
	{
		bActive = !(V == TEXT("0") || V.Equals(TEXT("off"), ESearchCase::IgnoreCase));
	}
	BeginT = FPlatformTime::Seconds();
	bStarted = true;   // from here on a sync load is a hitch the player can see (or the warm-up's own wait)
	UE_LOG(LogBRWarm, Display, TEXT("BRWARM %s: %d folders, %d classes, %d listed + %d learned packages"), bActive ? TEXT("on") : TEXT("off (rollback)"),
	       Cfg.Folders.Num(), Cfg.Classes.Num(), Cfg.Packages.Num(), Learned.Num());
	if (!bActive)
	{
		BRWarmCarry::Release(TEXT("warm-up off"));   // W14 CORE
	}
}

void UBRPerfWarmup::BuildQueue()
{
	IAssetRegistry& Ar = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	TSet<FName> Pk;
	TSet<FName> Maps;
	auto Consider = [&](const FAssetData& A)
	{
		if (A.AssetClassPath.GetAssetName() == TEXT("World"))
		{
			Maps.Add(A.PackageName);
			return;
		}
		if (Cfg.Classes.Num() > 0 && !Cfg.Classes.Contains(A.AssetClassPath.GetAssetName().ToString()))
		{
			return;
		}
		Pk.Add(A.PackageName);
	};
	for (const FString& F : Cfg.Folders)
	{
		TArray<FAssetData> A;
		Ar.GetAssetsByPath(FName(*F), A, true);
		for (const FAssetData& D : A)
		{
			Consider(D);
		}
	}
	TArray<FString> Extra = Cfg.Packages;
	for (const TPair<FString, int32>& Kv : Learned)
	{
		Extra.Add(Kv.Key);
	}
	for (const FString& P : Extra)
	{
		TArray<FAssetData> A;
		Ar.GetAssetsByPackageName(FName(*P), A);
		bool bMap = false;
		for (const FAssetData& D : A)
		{
			bMap |= D.AssetClassPath.GetAssetName() == TEXT("World");
		}
		if (!bMap && A.Num() > 0)
		{
			Pk.Add(FName(*P));   // explicit / learned: any class
		}
	}
	for (const FName& P : Pk)
	{
		const FString S = P.ToString();
		if (Maps.Contains(P) || BRWarmImpl::Excluded(S, Cfg.Exclude) || Requested.Contains(P))
		{
			continue;
		}
		Requested.Add(P);
		if (UPackage* Existing = FindObjectFast<UPackage>(nullptr, P); Existing && Existing->IsFullyLoaded())
		{
			// already in (map / startup): hold its assets so the GC cannot drop them before their first use
			ForEachObjectWithPackage(Existing, [this](UObject* O)
			{
				if (O && O->IsAsset())
				{
					Keep.Add(O);
				}
				return true;
			}, EGetObjectsFlags::None);
			++AlreadyIn;
			continue;
		}
		Queue.Add(P);
	}
	CommitStartGB = BRWarmImpl::CommitGB();
	StartT = FPlatformTime::Seconds();
	UE_LOG(LogBRWarm, Display, TEXT("BRWARM start: %d packages to load (%d already resident), commit %.2f GB"), Queue.Num(), AlreadyIn, CommitStartGB);
}

void UBRPerfWarmup::Pump()
{
	while (InFlight < Cfg.MaxInFlight && Queue.Num() > 0)
	{
		const FName P = Queue.Pop(EAllowShrinking::No);
		++InFlight;
		TWeakObjectPtr<UBRPerfWarmup> Weak(this);
		LoadPackageAsync(P.ToString(), FLoadPackageAsyncDelegate::CreateLambda([Weak](const FName& Name, UPackage* Pkg, EAsyncLoadingResult::Type R)
		{
			UBRPerfWarmup* S = Weak.Get();
			if (!S)
			{
				return;
			}
			--S->InFlight;
			if (R == EAsyncLoadingResult::Succeeded && Pkg)
			{
				++S->Loaded;
				ForEachObjectWithPackage(Pkg, [S](UObject* O)
				{
					if (O && O->IsAsset())
					{
						S->Keep.Add(O);
					}
					return true;
				}, EGetObjectsFlags::None);
			}
			else
			{
				++S->Failed;
				UE_LOG(LogBRWarm, Verbose, TEXT("BRWARM failed %s"), *Name.ToString());
			}
		}));
	}
}

void UBRPerfWarmup::Tick(float DeltaTime)
{
	if (!bStarted || !bActive)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (StartT < 0.0)
	{
		if (Now - BeginT < Cfg.StartDelayS)
		{
			return;
		}
		IAssetRegistry& Ar = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		if (Ar.IsLoadingAssets() && Now - BeginT < 60.0)
		{
			return;   // the registry is still gathering: folder queries would be partial
		}
		BuildQueue();
	}
	if (!bDone)
	{
		Pump();
		if (Queue.Num() == 0 && InFlight == 0)
		{
			bDone = true;
			DoneT = Now;
			BRWarmCarry::Release(TEXT("this world's warm-up is done"));   // W14 CORE
			UE_LOG(LogBRWarm, Display, TEXT("BRWARM done: %d packages loaded, %d failed, %d already resident in %.1f s; %d assets held; commit %.2f -> %.2f GB"), Loaded, Failed,
			       AlreadyIn, DoneT - StartT, Keep.Num(), CommitStartGB, BRWarmImpl::CommitGB());
		}
	}
	if (bLearnedDirty && Now - LastSaveT > 60.0)
	{
		SaveLearned();
	}
	if (!bCapturesWarmed && Cfg.bPrewarmCaptures && GFrameCounter >= static_cast<uint64>(FMath::Max(1, Cfg.PrewarmCaptureFrame)))
	{
		// W12 STUTTER: the scope's scene capture rendered its FIRST frame on the player's first ADS: 152 + 205 + 253 ms (compute
		// PSO compiles 111 ms + RDG set-up of a new view family; Insights). One capture of every idle capture component (render
		// target set, not capturing every frame) moves that cost to the start-up frames (layout spawn, first humans: frames are
		// long there anyway). First placed after the warm-up: that was a 72 ms frame (perf run) / an 886 ms RHI stall (shared
		// GPU, w12_v2) in the middle of play, so it runs at engine frame warmup.prewarmCaptureFrame (30) now.
		bCapturesWarmed = true;
		int32 N = 0;
		for (TObjectIterator<USceneCaptureComponent2D> It; It; ++It)
		{
			USceneCaptureComponent2D* C = *It;
			if (C && C->GetWorld() == GetWorld() && C->IsRegistered() && C->TextureTarget && !C->bCaptureEveryFrame)
			{
				C->CaptureScene();
				++N;
			}
		}
		if (N == 0 && GFrameCounter < static_cast<uint64>(FMath::Max(1, Cfg.PrewarmCaptureFrame)) + 600)
		{
			bCapturesWarmed = false;   // the player's capture is not set up yet: try again next frame (for ~10 s)
			return;
		}
		UE_LOG(LogBRWarm, Display, TEXT("BRWARM prewarmed %d scene capture(s) (scope) at frame %llu"), N, static_cast<unsigned long long>(GFrameCounter));
	}
}

void UBRPerfWarmup::OnSyncLoad(const FString& PackageName)
{
	if (!bStarted || BRWarmImpl::Excluded(PackageName, Cfg.Exclude))
	{
		return;   // map load / startup: not a hitch in play
	}
	const double Now = FPlatformTime::Seconds();
	if (PackageName == LastSyncName && Now - LastSyncT < 0.002)
	{
		return;   // the loader announces some packages twice
	}
	LastSyncName = PackageName;
	LastSyncT = Now;
	if (Now - BeginT < Cfg.LearnAfterS)
	{
		UE_LOG(LogBRWarm, Verbose, TEXT("BRWARM start-up sync load %s (%.1f s)"), *PackageName, Now - BeginT);
		return;   // the level's own start-up loads (not a hitch in play, and too early to warm)
	}
	++SyncLoadsInPlay;
	if (Cfg.bLogSync)
	{
		UE_LOG(LogBRWarm, Display, TEXT("BRWARM sync load %s (%.1f s after begin play%s)"), *PackageName, Now - BeginT,
		       !bActive ? TEXT(", warm-up off") : !bDone ? TEXT(", during warm-up") : TEXT(""));
	}
	if (Cfg.bLearn && bActive)
	{
		int32& N = Learned.FindOrAdd(PackageName);
		N = N + 1;
		bLearnedDirty = true;
	}
}

void UBRPerfWarmup::SaveLearned()
{
	if (!bLearnedDirty || !Cfg.bLearn)
	{
		return;
	}
	LastSaveT = FPlatformTime::Seconds();
	bLearnedDirty = false;
	TArray<TPair<FString, int32>> L;
	for (const TPair<FString, int32>& Kv : Learned)
	{
		L.Add(Kv);
	}
	L.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value; });
	if (L.Num() > Cfg.MaxLearned)
	{
		L.SetNum(Cfg.MaxLearned);
	}
	TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
	for (const TPair<FString, int32>& Kv : L)
	{
		P->SetNumberField(Kv.Key, Kv.Value);
	}
	TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetStringField(TEXT("_doc"), TEXT("W11 STUTTER: packages that were sync-loaded during play (-> hitches); UBRPerfWarmup async-loads them at the next start. Safe to delete."));
	J->SetObjectField(TEXT("packages"), P);
	FString Out;
	const TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(J, W);
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(BRWarmImpl::LearnedPath()), true);
	FFileHelper::SaveStringToFile(Out, *BRWarmImpl::LearnedPath());
}

FString UBRPerfWarmup::StatusString() const
{
	return FString::Printf(TEXT("BRWARM %s%s: queued %d, in flight %d, loaded %d, failed %d, already resident %d, held %d assets%s; sync loads in play %d, learned %d, missing-asset probes skipped %d"),
	                       bActive ? TEXT("on") : TEXT("off"), bDone ? TEXT(" (done)") : TEXT(""), Queue.Num(), InFlight, Loaded, Failed, AlreadyIn, Keep.Num(),
	                       bDone ? *FString::Printf(TEXT(" in %.1f s"), DoneT - StartT) : TEXT(""), SyncLoadsInPlay, Learned.Num(), GBRPerfProbeSkips);
}
