// WAVE 3 quality governor (agent QA). See Perf/BRPerfGovernor.h for the design; tunables in Config/BRData/perf.json.
//
// Why ECVF_SetByCode: DefaultEngine.ini [SystemSettings] sets sg.*=4 with ECVF_SetBySystemSettingsIni (0x05000000).
// IConsoleManager.h sorts the SetBy flags weak -> strong: Scalability 0x02 < SystemSettingsIni 0x05 < ... < Code 0x0E <
// Console 0x10. Scalability::SetQualityLevels ("scalability N", GameUserSettings) uses ECVF_SetByScalability, so in
// this project it is dropped by FConsoleVariableBase::CanChange (ConsoleManager.cpp, Verbose log only). The governor
// sets with ECVF_SetByCode (outranks the ini) and never overrides a value the user typed in the console
// (ECVF_SetByConsole outranks it; we detect that and pause).
#include "Perf/BRPerfGovernor.h"
#include "Perf/SBRPerfNotice.h"
#include "Campaign/BRCampaignTravel.h"   // W14 CORE
#include "HAL/PlatformMemory.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "Engine/LevelStreaming.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "CoreGlobals.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "RenderTimer.h"
#include "Scalability.h"
#include "ShaderCompiler.h"
#include "UObject/UObjectGlobals.h"
#include "DynamicResolutionState.h"   // W11 STUTTER: GDynamicPrimaryResolutionFraction
#include "Components/SceneCaptureComponent2D.h"   // W12 STUTTER: scope lens = a capture rendering every frame
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRPerf, Log, All);

static TAutoConsoleVariable<int32> CVarPerfLog(TEXT("br.perf.log"), 0,
	TEXT("Quality governor: 1 = a stat line per second (frame / game / render / GPU p50 p90, level, budget)."));
// verification only (QA): synthetic load so the stepping can be checked end to end in a real -game run
static TAutoConsoleVariable<float> CVarPerfSimGt(TEXT("br.perf.SimGameMs"), 0.f,
	TEXT("TEST: busy-waits this many ms on the game thread every frame (a real game-thread-bound load for the governor)."));
static TAutoConsoleVariable<float> CVarPerfSimGpu(TEXT("br.perf.SimGpuMs"), 0.f,
	TEXT("TEST: adds this many ms to the governor's GPU and frame samples (a simulated GPU-bound load; nothing is rendered more)."));
static TAutoConsoleVariable<float> CVarPerfFakeFreeCommit(TEXT("br.perf.FakeFreeCommitGB"), -1.f,
	TEXT("TEST: pretend the system has this much free commit (GB) for the governor's commit guard; -1 = the real value."));
static TAutoConsoleVariable<int32> CVarPerfTail(TEXT("br.perf.tail"), -1,
	TEXT("Tail trigger override: -1 = perf.json tail.enabled, 0 = off, 1 = on (A/B runs from the console / -ExecCmds)."));
static TAutoConsoleVariable<float> CVarPerfSimSpikeMs(TEXT("br.perf.SimSpikeMs"), 0.f,
	TEXT("TEST: busy-waits this many ms on the game thread every br.perf.SimSpikeEvery frames (a slow tail with a fine p90, for the tail trigger)."));
static TAutoConsoleVariable<int32> CVarPerfSimSpikeEvery(TEXT("br.perf.SimSpikeEvery"), 50,
	TEXT("TEST: frame interval of br.perf.SimSpikeMs (50 = 2 % of frames)."));

namespace BRPerfImpl
{
// W12 STUTTER: the player's view is scoped when a scene capture on the pawn renders every frame (BRWeaponCharacter's ScopeCapture)
bool PlayerScoped(UWorld* W)
{
	const APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = Pc ? Pc->GetPawn() : nullptr;
	if (!P)
	{
		return false;
	}
	TInlineComponentArray<USceneCaptureComponent2D*> Caps(P);
	for (const USceneCaptureComponent2D* C : Caps)
	{
		if (C && C->bCaptureEveryFrame && C->IsRegistered())
		{
			return true;
		}
	}
	return false;
}

const TCHAR* const GAllGroups[] = {TEXT("ViewDistanceQuality"), TEXT("AntiAliasingQuality"), TEXT("ShadowQuality"), TEXT("GlobalIlluminationQuality"),
                                   TEXT("ReflectionQuality"), TEXT("PostProcessQuality"), TEXT("TextureQuality"), TEXT("EffectsQuality"),
                                   TEXT("FoliageQuality"), TEXT("ShadingQuality"), TEXT("LandscapeQuality")};

const TCHAR* LevelName(int32 L)
{
	switch (L)
	{
	case 0: return TEXT("Low");
	case 1: return TEXT("Medium");
	case 2: return TEXT("High");
	case 3: return TEXT("Epic");
	default: return TEXT("Cinematic");
	}
}

uint32 PriorityOf(const IConsoleVariable* V)
{
	return V ? (static_cast<uint32>(V->GetFlags()) & static_cast<uint32>(ECVF_SetByMask)) : 0u;
}

int32 LevelOf(const Scalability::FQualityLevels& Q, const FString& Group)
{
	if (Group == TEXT("ViewDistanceQuality")) return Q.ViewDistanceQuality;
	if (Group == TEXT("AntiAliasingQuality")) return Q.AntiAliasingQuality;
	if (Group == TEXT("ShadowQuality")) return Q.ShadowQuality;
	if (Group == TEXT("GlobalIlluminationQuality")) return Q.GlobalIlluminationQuality;
	if (Group == TEXT("ReflectionQuality")) return Q.ReflectionQuality;
	if (Group == TEXT("PostProcessQuality")) return Q.PostProcessQuality;
	if (Group == TEXT("TextureQuality")) return Q.TextureQuality;
	if (Group == TEXT("EffectsQuality")) return Q.EffectsQuality;
	if (Group == TEXT("FoliageQuality")) return Q.FoliageQuality;
	if (Group == TEXT("ShadingQuality")) return Q.ShadingQuality;
	if (Group == TEXT("LandscapeQuality")) return Q.LandscapeQuality;
	return -1;
}

TArray<FString> StrList(const TSharedPtr<FJsonObject>& O, const FString& Path, const TArray<FString>& Default)
{
	const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (!V.IsValid() || !V->TryGetArray(A) || !A)
	{
		return Default;
	}
	TArray<FString> R;
	for (const TSharedPtr<FJsonValue>& E : *A)
	{
		FString S;
		if (E.IsValid() && E->TryGetString(S) && !S.IsEmpty())
		{
			R.Add(S);
		}
	}
	return R;
}

template <typename T>
TArray<T> NumList(const TSharedPtr<FJsonObject>& O, const FString& Path, const TArray<T>& Default)
{
	const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (!V.IsValid() || !V->TryGetArray(A) || !A || A->Num() == 0)
	{
		return Default;
	}
	TArray<T> R;
	for (const TSharedPtr<FJsonValue>& E : *A)
	{
		double D = 0.0;
		if (E.IsValid() && E->TryGetNumber(D))
		{
			R.Add(static_cast<T>(D));
		}
	}
	return R.Num() ? R : Default;
}
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
static FAutoConsoleCommandWithWorldAndArgs GBrPerfStatus(TEXT("br.perf.status"), TEXT("Quality governor state: levels, budget, bottleneck, frame-time percentiles."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRPerfGovernor* G = UBRPerfGovernor::Get(W))
		{
			UE_LOG(LogBRPerf, Display, TEXT("%s"), *G->StatusString());
		}
		else
		{
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF no governor in this world"));
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrPerfEnable(TEXT("br.perf.enable"), TEXT("br.perf.enable 0|1 - automatic quality stepping off / on (1 also resumes after a manual setting)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRPerfGovernor* G = UBRPerfGovernor::Get(W))
		{
			G->SetEnabled(Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0);
			UE_LOG(LogBRPerf, Display, TEXT("%s"), *G->ShortStatus());
		}
	}));
// W12 STUTTER (GPU budget at the laptop's 80 W): in AUTOMATIC mode some scalability groups stop below the level the governor
// runs at (perf.json autoGroupCaps, e.g. Shadow + GI at High while everything else is Epic). Measured in windowed in-run A/Bs
// (wave12/stutter/STATUS.md): sg.ShadowQuality 3 -> 2 = GPU -2.1 ms / frame -1.6..-2.5 ms, sg.GlobalIlluminationQuality 3 -> 2 =
// GPU -2.2 / frame -1.9..-6 ms, both without a visible change at play distances (shots/ab_shd.jpg, ab_gi.jpg). A level the
// player pins (br.perf.force / the settings menu) is not capped. br.perf.AutoGroupCaps 0 = off (rollback, or delete the key).
static TMap<FString, int32> GBRPerfAutoGroupCaps;
static TAutoConsoleVariable<int32> CVarPerfAutoGroupCaps(TEXT("br.perf.AutoGroupCaps"), 1,
	TEXT("W12 STUTTER: 1 = perf.json autoGroupCaps limit those scalability groups in automatic mode (not when a level is pinned); 0 = off."));

// W12 STUTTER (see the sample exclusion in Tick)
static TAutoConsoleVariable<int32> CVarPerfHoldWhileScoped(TEXT("br.perf.HoldWhileScoped"), 1,
	TEXT("W12 STUTTER: 1 = frames with the scope lens on (a second scene render) are not used for quality level decisions (no step down / up while scoped); 0 = old."));
static int32 ScopedFrames = 0;

static FAutoConsoleCommandWithWorldAndArgs GBrPerfForce(TEXT("br.perf.force"), TEXT("br.perf.force <1..4> - pin the quality level (1 Medium .. 4 Cinematic); 0 = automatic."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRPerfGovernor* G = UBRPerfGovernor::Get(W))
		{
			G->Force(Args.Num() ? FCString::Atoi(*Args[0]) : 0);
			UE_LOG(LogBRPerf, Display, TEXT("%s"), *G->ShortStatus());
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBrPerfBudget(TEXT("br.perf.budget"), TEXT("br.perf.budget <0.25..1> - pin the destruction budget scale; -1 = automatic."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRPerfGovernor* G = UBRPerfGovernor::Get(W))
		{
			G->ForceBudget(Args.Num() ? FCString::Atof(*Args[0]) : -1.f);
			UE_LOG(LogBRPerf, Display, TEXT("%s"), *G->ShortStatus());
		}
	}));

// ─── LEAD API ───────────────────────────────────────────────────────────────────────────────────────────────────────
UBRPerfGovernor* UBRPerfGovernor::Get(const UObject* WorldContext)
{
	UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRPerfGovernor>() : nullptr;
}

float UBRPerfGovernor::GetBudgetScale() const
{
	const float B = ForcedBudget > 0.f ? ForcedBudget : BudgetScale;
	return bMemPanic ? FMath::Min(B, Cfg.PanicBudget) : B;   // commit panic: fewer pieces / records until commit recovers
}

int32 UBRPerfGovernor::GetQualityLevel() const
{
	const int32 Costly = CostlyNow();
	return FMath::Min3(GpuLevel, CpuLevel, Costly);
}

// ─── lifetime ───────────────────────────────────────────────────────────────────────────────────────────────────────
// W14 CORE: a campaign map travel keeps the session's true start levels and the governor's current levels (no restore + re-apply:
// each scalability switch is a render stall); the next world's governor takes them in CaptureStart
namespace BRGovCarry
{
struct FCarry
{
	bool bValid = false;
	TMap<FString, int32> Start;
	int32 StartScreenPct = 100;
	int32 Gpu = 4, Cpu = 4, Costly = 4;
	bool bCostlyDown = false, bChanged = false;
};
FCarry G;
bool bCarriedIn = false;   // the governor being initialized took a carry (CaptureStart)
}

void UBRPerfGovernor::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	LoadConfig(true);
	bEnabled = Cfg.bEnabled;
	FString V;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRPerf="), V))
	{
		bEnabled = !(V == TEXT("0") || V.Equals(TEXT("off"), ESearchCase::IgnoreCase));
	}
	int32 F = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRPerfForce="), F))
	{
		ForcedLevel = F > 0 ? FMath::Clamp(F, FMath::Max(1, Cfg.FloorLevel), 4) : 0;
	}
	float B = -1.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRPerfBudget="), B) && B > 0.f)
	{
		ForcedBudget = FMath::Clamp(B, 0.25f, 1.f);
	}
	bLog = FParse::Param(FCommandLine::Get(), TEXT("BRPerfLog"));
	ScalabilityHandle = Scalability::OnScalabilitySettingsChanged.AddUObject(this, &UBRPerfGovernor::OnScalabilityChanged);
	StartT = FPlatformTime::Seconds();
	if (Cfg.bV2 && FApp::CanEverRender())
	{
		// W11 STUTTER: take the start levels now, before the world has any render state, so the automatic top (Epic) costs no
		// scalability switch (each switch in play is a 0.5-2 s render-thread stall in this uncooked game)
		CaptureStart();
		if (ForcedLevel == 0 && !bUserPaused && bEnabled && AutoTop() < TopLevel)
		{
			GpuLevel = FMath::Min(GpuLevel, AutoTop());
			CpuLevel = FMath::Min(CpuLevel, AutoTop());
			CostlyLevel = BRGovCarry::bCarriedIn ? FMath::Min(CostlyLevel, AutoTop()) : AutoTop();   // W14 CORE: carried levels stay
			bCostlyDown = CostlyLevel < TopLevel;
			ApplyLevels(FString::Printf(TEXT("start at the automatic top %s (perf.json autoMaxLevel %d; br.perf.force 4 / the settings menu pin Cinematic)"),
			                            BRPerfImpl::LevelName(AutoTop()), Cfg.AutoMaxLevel));
		}
		ApplyDynRes(Cfg.bDynRes && bEnabled && ForcedLevel == 0);
	}
	BRGovCarry::bCarriedIn = false;   // W14 CORE
}

void UBRPerfGovernor::Deinitialize()
{
	Scalability::OnScalabilitySettingsChanged.Remove(ScalabilityHandle);
	if (bScreenMsgsHidden)
	{
		GAreScreenMessagesEnabled = true;   // W11 STUTTER (PIE / next world: back to the engine default)
		bScreenMsgsHidden = false;
	}
	ApplyDynRes(false);
	if (Notice.IsValid() && NoticeVp.IsValid())
	{
		NoticeVp->RemoveViewportWidgetContent(Notice.ToSharedRef());
	}
	Notice.Reset();
	const bool bCarry = bCaptured && !bUserPaused && UBRCampaignTravel::IsTravelling() && !IsEngineExitRequested();   // W14 CORE
	if (bCarry)
	{
		BRGovCarry::G = BRGovCarry::FCarry();
		BRGovCarry::G.bValid = true;
		for (const FGroup& G : Groups) { BRGovCarry::G.Start.Add(G.Name, G.Start); }
		BRGovCarry::G.StartScreenPct = StartScreenPct;
		BRGovCarry::G.Gpu = GpuLevel;
		BRGovCarry::G.Cpu = CpuLevel;
		BRGovCarry::G.Costly = CostlyLevel;
		BRGovCarry::G.bCostlyDown = bCostlyDown;
		BRGovCarry::G.bChanged = bChanged;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF map travel: levels kept (gpu %d, cpu %d, costly %d%s) for the next world"), GpuLevel, CpuLevel, CostlyLevel, bCostlyDown ? TEXT(" down") : TEXT(""));
	}
	else if (bCaptured && bChanged && Cfg.bRestoreOnExit && !bUserPaused && !IsEngineExitRequested())
	{
		// leave the session's quality as it was before the governor (PIE ends -> editor viewports at their own levels)
		bApplying = true;
		for (FGroup& G : Groups)
		{
			SetGroup(G, G.Start, false);
		}
		SetScreenPct(StartScreenPct, false);
		ApplyFloorCvars(false);
		bApplying = false;
		UE_LOG(LogBRPerf, Log, TEXT("BRPERF restored the start levels on exit"));
	}
	Super::Deinitialize();
}

// ─── config: Config/BRData/perf.json (hot reload, mtime checked once a second) ──────────────────────────────────────
void UBRPerfGovernor::LoadConfig(bool bForce)
{
	const double Now = FPlatformTime::Seconds();
	if (!bForce && Now - CfgCheckT < 1.0)
	{
		return;
	}
	CfgCheckT = Now;
	const FString Path = BRData::Root() / TEXT("perf.json");
	const FDateTime Ts = IFileManager::Get().GetTimeStamp(*Path);
	if (!bForce && Ts == CfgStamp)
	{
		return;
	}
	CfgStamp = Ts;
	FString Err;
	TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(Path, &Err);
	if (!J.IsValid())
	{
		UE_LOG(LogBRPerf, Warning, TEXT("BRPERF config %s: %s (code defaults)"), *Path, *Err);
		J = MakeShared<FJsonObject>();
	}
	FCfg C;
	C.bEnabled = BRData::Bool(J, TEXT("enabled"), C.bEnabled);
	const float Fps = static_cast<float>(BRData::Num(J, TEXT("targetFps"), 30.0));
	C.DownMs = static_cast<float>(BRData::Num(J, TEXT("down.ms"), 1000.0 / FMath::Max(5.f, Fps)));
	C.DownPct = static_cast<float>(BRData::Num(J, TEXT("down.percentile"), C.DownPct));
	C.DownWindowS = static_cast<float>(BRData::Num(J, TEXT("down.windowS"), C.DownWindowS));
	C.ExplainFrac = static_cast<float>(BRData::Num(J, TEXT("down.explainFrac"), C.ExplainFrac));
	C.PanicMs = static_cast<float>(BRData::Num(J, TEXT("down.panicMs"), C.PanicMs));
	C.PanicWindowS = static_cast<float>(BRData::Num(J, TEXT("down.panicWindowS"), C.PanicWindowS));
	C.HitchMs = static_cast<float>(BRData::Num(J, TEXT("down.hitchMs"), C.HitchMs));
	C.JumpRatio = static_cast<float>(BRData::Num(J, TEXT("down.jumpRatio"), C.JumpRatio));
	C.FloorRatio = static_cast<float>(BRData::Num(J, TEXT("down.floorRatio"), C.FloorRatio));
	C.UpMs = static_cast<float>(BRData::Num(J, TEXT("up.ms"), C.UpMs));
	C.UpPct = static_cast<float>(BRData::Num(J, TEXT("up.percentile"), C.UpPct));
	C.UpWindowS = static_cast<float>(BRData::Num(J, TEXT("up.windowS"), C.UpWindowS));
	C.ProbationS = static_cast<float>(BRData::Num(J, TEXT("up.probationS"), C.ProbationS));
	C.MaxBackoff = static_cast<float>(BRData::Num(J, TEXT("up.maxBackoff"), C.MaxBackoff));
	C.BackoffResetS = static_cast<float>(BRData::Num(J, TEXT("up.backoffResetS"), C.BackoffResetS));
	C.SettleS = static_cast<float>(BRData::Num(J, TEXT("settleS"), C.SettleS));
	C.EvalHz = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("evalHz"), C.EvalHz)), 0.5f, 30.f);
	C.WarmupS = static_cast<float>(BRData::Num(J, TEXT("warmupS"), C.WarmupS));
	// "never below Medium" (user, 2026-11-27): the floor cannot be configured lower than 1
	C.FloorLevel = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("floorLevel"), 1.0)), 1, 4);
	C.MaxTrackSplit = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("maxTrackSplit"), 1.0)), 0, 3);
	C.GpuGroups = BRPerfImpl::StrList(J, TEXT("tracks.gpu"), {TEXT("ShadowQuality"), TEXT("GlobalIlluminationQuality"), TEXT("ReflectionQuality"), TEXT("PostProcessQuality"),
	                                              TEXT("ShadingQuality"), TEXT("AntiAliasingQuality")});
	C.CpuGroups = BRPerfImpl::StrList(J, TEXT("tracks.cpu"), {TEXT("ViewDistanceQuality"), TEXT("FoliageQuality"), TEXT("EffectsQuality"), TEXT("LandscapeQuality")});
	GBRPerfAutoGroupCaps.Reset();   // W12 STUTTER
	if (const TSharedPtr<FJsonObject> Caps = BRData::Obj(J, TEXT("autoGroupCaps")); Caps.IsValid())
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Kv : Caps->Values)
		{
			if (!Kv.Key.StartsWith(TEXT("_")) && Kv.Value.IsValid() && Kv.Value->Type == EJson::Number)
			{
				GBRPerfAutoGroupCaps.Add(Kv.Key, FMath::Clamp(static_cast<int32>(Kv.Value->AsNumber()), 0, 4));
			}
		}
	}
	C.CostlyGroups = BRPerfImpl::StrList(J, TEXT("costlyGroups"), {TEXT("ShadowQuality"), TEXT("GlobalIlluminationQuality"), TEXT("AntiAliasingQuality"), TEXT("EffectsQuality")});
	C.CostlyUpHoldS = static_cast<float>(BRData::Num(J, TEXT("up.costlyHoldS"), C.CostlyUpHoldS));
	C.CostlyMinGapS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("up.costlyMinGapS"), C.CostlyMinGapS)));
	C.CostlyProbationS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("up.costlyProbationS"), C.CostlyProbationS)));
	C.CostlyMaxHoldS = FMath::Max(C.CostlyUpHoldS, static_cast<float>(BRData::Num(J, TEXT("up.costlyMaxHoldS"), C.CostlyMaxHoldS)));
	C.CostlyResetS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("up.costlyResetS"), C.CostlyResetS)));
	C.CostlySettleS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("down.costlySettleS"), C.CostlySettleS)));
	C.LevelMemoryS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("up.levelMemoryS"), C.LevelMemoryS)));
	C.LevelHeadroomRatio = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("up.levelHeadroomRatio"), C.LevelHeadroomRatio)), 0.1f, 1.f);
	C.MinFreeCommitGB = static_cast<float>(BRData::Num(J, TEXT("memory.minFreeCommitGB"), C.MinFreeCommitGB));
	C.PanicFreeCommitGB = FMath::Min(C.MinFreeCommitGB, static_cast<float>(BRData::Num(J, TEXT("memory.panicFreeCommitGB"), C.PanicFreeCommitGB)));
	C.PanicRecoverS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("memory.panicRecoverS"), C.PanicRecoverS)));
	C.PanicBudget = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("memory.panicBudget"), C.PanicBudget)), 0.25f, 1.f);
	C.bMemPanicDown = BRData::Bool(J, TEXT("memory.panicStepDown"), C.bMemPanicDown);
	C.MemLogS = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("memory.logS"), C.MemLogS)));
	C.FloorScreenPct = BRPerfImpl::NumList<int32>(J, TEXT("floorScreenPercent"), {100});
	C.BudgetSteps = BRPerfImpl::NumList<float>(J, TEXT("budgetSteps"), {1.f, 0.75f, 0.5f, 0.35f, 0.25f});
	for (float& S : C.BudgetSteps)
	{
		S = FMath::Clamp(S, 0.25f, 1.f);
	}
	for (int32& S : C.FloorScreenPct)
	{
		S = FMath::Clamp(S, 50, 100);
	}
	C.bGtBudgetFirst = BRData::Bool(J, TEXT("gtBoundBudgetFirst"), C.bGtBudgetFirst);
	C.bIgnoreCompiling = BRData::Bool(J, TEXT("ignoreWhileCompiling"), C.bIgnoreCompiling);
	C.bHonourScalability = BRData::Bool(J, TEXT("honourScalabilityCommand"), C.bHonourScalability);
	C.bRestoreOnExit = BRData::Bool(J, TEXT("restoreOnExit"), C.bRestoreOnExit);
	C.bOnScreen = BRData::Bool(J, TEXT("onScreen"), C.bOnScreen);
	C.OnScreenS = static_cast<float>(BRData::Num(J, TEXT("onScreenSeconds"), C.OnScreenS));
	C.bNoticeGame = !BRData::Str(J, TEXT("onScreenStyle"), TEXT("game")).Equals(TEXT("debug"), ESearchCase::IgnoreCase);
	{
		const TSharedPtr<FJsonObject>* Fc = nullptr;
		if (J->TryGetObjectField(TEXT("floorCvars"), Fc) && Fc && Fc->IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Kv : (*Fc)->Values)
			{
				if (Kv.Key.StartsWith(TEXT("_")) || !Kv.Value.IsValid())
				{
					continue;
				}
				FString V;
				if (Kv.Value->Type == EJson::Number)
				{
					const double D = Kv.Value->AsNumber();
					V = FMath::IsNearlyEqual(D, FMath::RoundToDouble(D)) ? FString::Printf(TEXT("%lld"), static_cast<long long>(FMath::RoundToDouble(D))) : FString::SanitizeFloat(D);
				}
				else
				{
					V = Kv.Value->AsString();
				}
				C.FloorCvars.Add(TPair<FString, FString>(Kv.Key, V));
			}
		}
	}
	C.StatLogS = static_cast<float>(BRData::Num(J, TEXT("statLogS"), C.StatLogS));
	C.bTail = BRData::Bool(J, TEXT("tail.enabled"), C.bTail);
	{
		const FString Stat = BRData::Str(J, TEXT("tail.stat"), C.bTailLow1 ? TEXT("low1") : TEXT("percentile"));
		C.bTailLow1 = !Stat.Equals(TEXT("percentile"), ESearchCase::IgnoreCase) && !Stat.Equals(TEXT("p"), ESearchCase::IgnoreCase);
	}
	C.TailPct = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("tail.percentile"), C.TailPct)), 50.f, 99.9f);
	C.TailMs = FMath::Max(1.f, static_cast<float>(BRData::Num(J, TEXT("tail.ms"), C.TailMs)));
	C.TailWindowS = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("tail.windowS"), C.TailWindowS)), 2.f, 60.f);
	C.TailUpMs = FMath::Min(C.TailMs, static_cast<float>(BRData::Num(J, TEXT("tail.upMs"), C.TailUpMs)));   // hysteresis: up threshold <= down
	C.TailUpWindowS = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("tail.upWindowS"), C.TailUpWindowS)), 2.f, 60.f);
	C.TailMinFrames = FMath::Max(20, static_cast<int32>(BRData::Num(J, TEXT("tail.minFrames"), C.TailMinFrames)));
	C.bTailQuality = BRData::Bool(J, TEXT("tail.qualityAfterBudget"), C.bTailQuality);
	// W11 STUTTER: policy v2 (see the header); "policy": "v1" = the wave-3 governor unchanged (rollback)
	C.bV2 = !BRData::Str(J, TEXT("policy"), TEXT("v2")).Equals(TEXT("v1"), ESearchCase::IgnoreCase);
	C.AutoMaxLevel = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("autoMaxLevel"), C.AutoMaxLevel)), 1, 4);
	C.SustainS = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("down.sustainS"), C.SustainS)), 0.f, 10.f);
	C.RtGroups = BRPerfImpl::StrList(J, TEXT("tracks.renderThread"), {TEXT("ViewDistanceQuality"), TEXT("FoliageQuality"), TEXT("LandscapeQuality")});
	C.bDynRes = BRData::Bool(J, TEXT("dynamicRes.enabled"), C.bDynRes);
	C.DynResBudgetMs = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("dynamicRes.budgetMs"), C.DynResBudgetMs)), 8.f, 50.f);
	C.DynResMinPct = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("dynamicRes.minPct"), C.DynResMinPct)), 50.f, 100.f);
	C.DynResMaxPct = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("dynamicRes.maxPct"), C.DynResMaxPct)), C.DynResMinPct, 100.f);
	C.DynResMinFrac = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("dynamicRes.stepBelowFrac"), C.DynResMinFrac)), 0.4f, 1.f);
	C.UpGpuFracMin = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("dynamicRes.upAtFrac"), C.UpGpuFracMin)), 0.4f, 1.f);
	C.bExcludePause = BRData::Bool(J, TEXT("excludePause"), C.bExcludePause);
	C.bHideScreenMessages = BRData::Bool(J, TEXT("hideEngineScreenMessages"), C.bHideScreenMessages);
	C.CostlyDownSeverity = FMath::Max(1.f, static_cast<float>(BRData::Num(J, TEXT("down.costlySeverity"), C.CostlyDownSeverity)));
	C.CostlyUpHoldV2S = FMath::Max(0.f, static_cast<float>(BRData::Num(J, TEXT("up.costlyHoldV2S"), C.CostlyUpHoldV2S)));
	const bool bGroupsChanged = C.GpuGroups != Cfg.GpuGroups || C.CpuGroups != Cfg.CpuGroups || C.CostlyGroups != Cfg.CostlyGroups;
	const bool bWasEnabled = Cfg.bEnabled;
	Cfg = MoveTemp(C);
	if (bWasEnabled != Cfg.bEnabled && bCaptured)
	{
		bEnabled = Cfg.bEnabled;
	}
	if (bGroupsChanged && bCaptured)
	{
		// re-map the managed groups (levels kept)
		for (FGroup& G : Groups)
		{
			G.bGpu = !Cfg.CpuGroups.Contains(G.Name);
			G.bCostly = Cfg.CostlyGroups.Contains(G.Name);
		}
	}
	BudgetIdx = FMath::Clamp(BudgetIdx, 0, FMath::Max(0, Cfg.BudgetSteps.Num() - 1));
	ScreenStep = FMath::Clamp(ScreenStep, 0, FMath::Max(0, Cfg.FloorScreenPct.Num() - 1));
	if (bCaptured)
	{
		ApplyDynRes(Cfg.bV2 && Cfg.bDynRes && bEnabled);   // W11 STUTTER: hot reload
	}
	if (Cfg.bHideScreenMessages != bScreenMsgsHidden && FApp::CanEverRender())
	{
		// W11 STUTTER: engine on-screen debug text (VSM overflow, map warnings, "BRData reloaded") stays in the log only
		GAreScreenMessagesEnabled = !Cfg.bHideScreenMessages;
		bScreenMsgsHidden = Cfg.bHideScreenMessages;
	}
	UE_LOG(LogBRPerf, Log, TEXT("BRPERF config: down p%.0f > %.1f ms for %.1f s, up p%.0f < %.1f ms for %.1f s, floor %d, gpu [%s], cpu [%s], budget steps %d"),
	       Cfg.DownPct, Cfg.DownMs, Cfg.DownWindowS, Cfg.UpPct, Cfg.UpMs, Cfg.UpWindowS, Cfg.FloorLevel, *FString::Join(Cfg.GpuGroups, TEXT(",")),
	       *FString::Join(Cfg.CpuGroups, TEXT(",")), Cfg.BudgetSteps.Num());
	UE_LOG(LogBRPerf, Log, TEXT("BRPERF config: tail %s: %s > %.1f ms over %.0f s -> budget%s; up only when < %.1f ms over %.0f s (min %d frames)"),
	       Cfg.bTail ? TEXT("on") : TEXT("off"), Cfg.bTailLow1 ? TEXT("worst-1 % mean") : *FString::Printf(TEXT("p%.1f"), Cfg.TailPct), Cfg.TailMs, Cfg.TailWindowS,
	       Cfg.bTailQuality ? TEXT(", then costly groups") : TEXT(""), Cfg.TailUpMs, Cfg.TailUpWindowS, Cfg.TailMinFrames);
}

void UBRPerfGovernor::CaptureStart()
{
	// the levels the session started with (DefaultEngine.ini [SystemSettings]: mostly 4, view distance / foliage 3) are
	// the top of the ladder; a group never goes above its start level
	Groups.Reset();
	TopLevel = 1;
	for (const TCHAR* Name : BRPerfImpl::GAllGroups)
	{
		const FString N(Name);
		if (!Cfg.GpuGroups.Contains(N) && !Cfg.CpuGroups.Contains(N))
		{
			continue;   // unmanaged (texture quality by default: memory, not frame time)
		}
		FGroup G;
		G.Name = N;
		G.CVar = IConsoleManager::Get().FindConsoleVariable(*(TEXT("sg.") + N));
		if (!G.CVar)
		{
			continue;
		}
		G.Start = FMath::Clamp(G.CVar->GetInt(), 0, 4);
		G.Applied = G.Start;
		G.OkPri = FMath::Max(static_cast<uint32>(ECVF_SetByCode), BRPerfImpl::PriorityOf(G.CVar));
		if (BRPerfImpl::PriorityOf(G.CVar) > static_cast<uint32>(ECVF_SetByCode) && ForcedLevel == 0)
		{
			bUserPaused = true;   // set by hand (console / -ExecCmds) before the game started: the user's choice
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF sg.%s = %d was set by %s: governor paused (br.perf.enable 1 resumes)"), *N, G.Start,
			       GetConsoleVariableSetByName(static_cast<EConsoleVariableFlags>(BRPerfImpl::PriorityOf(G.CVar))));
		}
		G.bGpu = !Cfg.CpuGroups.Contains(N);
		G.bCostly = Cfg.CostlyGroups.Contains(N);
		if (const int32* Carried = BRGovCarry::G.bValid ? BRGovCarry::G.Start.Find(N) : nullptr)
		{
			G.Start = *Carried;   // W14 CORE: the cvar holds the last world's applied level; the session's start is the carried one
		}
		TopLevel = FMath::Max(TopLevel, G.Start);
		Groups.Add(G);
	}
	TopLevel = FMath::Max(TopLevel, Cfg.FloorLevel);
	StartTop = TopLevel;
	int32 Cap = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRPerfMax="), Cap) && Cap > 0)
	{
		CapLevel = Cap;
		TopLevel = FMath::Clamp(FMath::Min(StartTop, Cap), Cfg.FloorLevel, 4);
	}
	GpuLevel = CpuLevel = TopLevel;
	ScreenPctVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
	StartScreenPct = ScreenPctVar ? FMath::Clamp(FMath::RoundToInt(ScreenPctVar->GetFloat()), 10, 400) : 100;
	CurScreenPct = StartScreenPct;
	if (BRGovCarry::G.bValid)   // W14 CORE: continue where the last world's governor was
	{
		CurScreenPct = StartScreenPct;
		StartScreenPct = BRGovCarry::G.StartScreenPct;
		GpuLevel = FMath::Clamp(BRGovCarry::G.Gpu, Cfg.FloorLevel, TopLevel);
		CpuLevel = FMath::Clamp(BRGovCarry::G.Cpu, Cfg.FloorLevel, TopLevel);
		CostlyLevel = FMath::Clamp(BRGovCarry::G.Costly, Cfg.FloorLevel, TopLevel);
		bCostlyDown = BRGovCarry::G.bCostlyDown && CostlyLevel < TopLevel;
		bChanged = BRGovCarry::G.bChanged;
		BRGovCarry::G.bValid = false;
		BRGovCarry::bCarriedIn = true;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF map travel: continuing at gpu %d, cpu %d, costly %d (start levels of the session kept)"), GpuLevel, CpuLevel, CostlyLevel);
	}
	bCaptured = true;
	FString Gs;
	for (const FGroup& G : Groups)
	{
		Gs += FString::Printf(TEXT("%s%s=%d(%s)"), Gs.IsEmpty() ? TEXT("") : TEXT(" "), *G.Name, G.Start, G.bGpu ? TEXT("gpu") : TEXT("cpu"));
	}
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF start: top level %d, screen %d %%, %s, %s%s"), TopLevel, StartScreenPct, *Gs,
	       bEnabled ? TEXT("automatic") : TEXT("disabled"), ForcedLevel ? *FString::Printf(TEXT(", forced level %d"), ForcedLevel) : TEXT(""));
	if (ForcedLevel > 0)
	{
		GpuLevel = CpuLevel = FMath::Min(ForcedLevel, TopLevel);
		CostlyLevel = FMath::Clamp(ForcedLevel, Cfg.FloorLevel, TopLevel);
		bCostlyDown = CostlyLevel < TopLevel;
		ApplyLevels(FString::Printf(TEXT("forced %d (command line)"), ForcedLevel));
	}
}

// ─── cvar writes ────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRPerfGovernor::SetGroup(FGroup& G, int32 Value, bool bOverridePriority)
{
	if (!G.CVar)
	{
		return;
	}
	const uint32 Pri = BRPerfImpl::PriorityOf(G.CVar);
	if (Pri > static_cast<uint32>(ECVF_SetByCode))
	{
		if (!bOverridePriority)
		{
			return;   // set by the user in the console: theirs
		}
		G.CVar->Set(Value, static_cast<EConsoleVariableFlags>(Pri));
	}
	else
	{
		G.CVar->Set(Value, ECVF_SetByCode);
	}
	G.Applied = G.CVar->GetInt();
	G.OkPri = FMath::Max(G.OkPri, BRPerfImpl::PriorityOf(G.CVar));
	bChanged = true;
}

void UBRPerfGovernor::SetScreenPct(int32 Percent, bool bOverridePriority)
{
	if (!ScreenPctVar || FMath::RoundToInt(ScreenPctVar->GetFloat()) == Percent)
	{
		CurScreenPct = ScreenPctVar ? FMath::RoundToInt(ScreenPctVar->GetFloat()) : Percent;
		return;
	}
	const uint32 Pri = BRPerfImpl::PriorityOf(ScreenPctVar);
	if (Pri > static_cast<uint32>(ECVF_SetByCode))
	{
		if (!bOverridePriority)
		{
			return;
		}
		ScreenPctVar->Set(static_cast<float>(Percent), static_cast<EConsoleVariableFlags>(Pri));
	}
	else
	{
		ScreenPctVar->Set(static_cast<float>(Percent), ECVF_SetByCode);
	}
	CurScreenPct = FMath::RoundToInt(ScreenPctVar->GetFloat());
	bChanged = true;
}

void UBRPerfGovernor::ApplyLevels(const FString& Reason)
{
	bApplying = true;
	const bool bOverride = ForcedLevel > 0;   // an explicit br.perf.force / -BRPerfForce wins over an earlier console value
	for (FGroup& G : Groups)
	{
		// costly groups (render-thread stall on every switch) move only as a bundle: forced level, else floor / top
		const int32 Lc = CostlyNow();
		const int32 L = FMath::Max(Cfg.FloorLevel, G.bCostly ? Lc : G.bGpu ? GpuLevel : CpuLevel);
		int32 Want = FMath::Min(G.Start, L);
		if (ForcedLevel <= 0 && CVarPerfAutoGroupCaps.GetValueOnGameThread() != 0)
		{
			if (const int32* Cap = GBRPerfAutoGroupCaps.Find(G.Name))
			{
				Want = FMath::Max(Cfg.FloorLevel, FMath::Min(Want, *Cap));   // W12 STUTTER
			}
		}
		if (G.CVar && G.CVar->GetInt() != Want)
		{
			SetGroup(G, Want, bOverride);
		}
		else
		{
			G.Applied = G.CVar ? G.CVar->GetInt() : Want;
		}
	}
	const int32 Percent = (GetQualityLevel() <= Cfg.FloorLevel && Cfg.FloorScreenPct.IsValidIndex(ScreenStep)) ? FMath::Min(StartScreenPct, Cfg.FloorScreenPct[ScreenStep])
	                                                                                                          : StartScreenPct;
	SetScreenPct(Percent, bOverride);
	BudgetScale = Cfg.BudgetSteps.IsValidIndex(BudgetIdx) ? Cfg.BudgetSteps[BudgetIdx] : 1.f;
	// floor render bundle: on while the costly groups sit at the Medium floor (forced Medium, capped at Medium, or stepped down)
	{
		ApplyFloorCvars(CostlyNow() <= Cfg.FloorLevel);
	}
	bApplying = false;

	FEvent E;
	E.T = FPlatformTime::Seconds();
	E.WorldT = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	E.GpuLevel = GpuLevel;
	E.CpuLevel = CpuLevel;
	E.ScreenPct = CurScreenPct;
	E.Budget = GetBudgetScale();
	E.Reason = Reason;
	Timeline.Add(E);
	if (Timeline.Num() > 4000)
	{
		Timeline.RemoveAt(0, 1000);
	}
	++Changes;
	LastChangeT = E.T;
	ClearWindow(E.T);
	SampleMemory(FPlatformTime::Seconds());
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF level gpu %d cpu %d (%s) screen %d %% budget %.2f | commit proc %.1f GB, free %.1f GB | %s"), GpuLevel, CpuLevel,
	       BRPerfImpl::LevelName(GetQualityLevel()), CurScreenPct, GetBudgetScale(), ProcCommitGB, FreeCommitGB, *Reason);
	{
		TArray<FString> Sub;
		Sub.Add(ForcedLevel > 0 ? TEXT("FIXED") : TEXT("AUTO"));
		if (GpuLevel != CpuLevel)
		{
			Sub.Add(TEXT("MIXED"));
		}
		if (CurScreenPct < StartScreenPct)
		{
			Sub.Add(FString::Printf(TEXT("RESOLUTION %d %%"), CurScreenPct));
		}
		if (GetBudgetScale() < 0.999f)
		{
			Sub.Add(FString::Printf(TEXT("DEBRIS BUDGET %.0f %%"), GetBudgetScale() * 100.f));
		}
		Announce(FString(TEXT("QUALITY  ")) + FString(BRPerfImpl::LevelName(GetQualityLevel())).ToUpper(), FString::Join(Sub, TEXT("   /   ")), true);
	}
}

void UBRPerfGovernor::Announce(const FString& Title, const FString& Sub, bool bChange)
{
	if (!Cfg.bOnScreen)
	{
		return;
	}
	if (Cfg.bNoticeGame)
	{
		if (SBRPerfNotice* N = EnsureNotice())
		{
			N->Show(Title, Sub, Cfg.OnScreenS);
		}
		return;
	}
	if (GEngine)
	{
		// onScreenStyle "debug": one key, a new message replaces the previous one; small, grey, a few seconds
		GEngine->AddOnScreenDebugMessage(static_cast<uint64>(0x42525045524Full), Cfg.OnScreenS, FColor(190, 190, 190),
		                                 Sub.IsEmpty() ? Title : Title + TEXT("  ") + Sub, false, FVector2D(0.9f, 0.9f));
	}
}

void UBRPerfGovernor::CostlyToFloor(double Now)
{
	if (Now - LastCostlyUpT < Cfg.CostlyProbationS)
	{
		++CostlyFailures;   // straight to the floor within the probation of a costly step up: that step failed too
		LastCostlyUpT = -1e9;
	}
	bCostlyDown = true;
	CostlyLevel = Cfg.FloorLevel;
	LastCostlyT = Now;
}

float UBRPerfGovernor::CostlyHold() const
{
	return FMath::Min(Cfg.CostlyMaxHoldS, Cfg.CostlyUpHoldS * FMath::Pow(2.f, static_cast<float>(FMath::Min(CostlyFailures, 16))));
}

void UBRPerfGovernor::SampleMemory(double Now)
{
	LastMemT = Now;
	const FPlatformMemoryStats St = FPlatformMemory::GetStats();
	ProcCommitGB = static_cast<float>(static_cast<double>(St.UsedVirtual) / (1024.0 * 1024.0 * 1024.0));
	FreeCommitGB = -1.f;
#if PLATFORM_WINDOWS
	MEMORYSTATUSEX Ms;
	Ms.dwLength = sizeof(Ms);
	if (::GlobalMemoryStatusEx(&Ms))
	{
		FreeCommitGB = static_cast<float>(static_cast<double>(Ms.ullAvailPageFile) / (1024.0 * 1024.0 * 1024.0));   // system commit limit - commit charge
	}
#endif
	if (const float Fake = CVarPerfFakeFreeCommit.GetValueOnGameThread(); Fake >= 0.f)
	{
		FreeCommitGB = Fake;
	}
}

bool UBRPerfGovernor::UpBlockedByCommit(const TCHAR* What)
{
	SampleMemory(FPlatformTime::Seconds());
	if (FreeCommitGB < 0.f || FreeCommitGB >= Cfg.MinFreeCommitGB)
	{
		bUpBlocked = false;
		return false;
	}
	if (!bUpBlocked)
	{
		bUpBlocked = true;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF up blocked: free commit %.1f GB < %.1f (no step into %s; process commit %.1f GB)"), FreeCommitGB, Cfg.MinFreeCommitGB, What,
		       ProcCommitGB);
	}
	return true;
}

void UBRPerfGovernor::ApplyFloorCvars(bool bOn)
{
	IConsoleManager& Cm = IConsoleManager::Get();
	if (bOn)
	{
		for (const TPair<FString, FString>& Kv : Cfg.FloorCvars)
		{
			IConsoleVariable* V = Cm.FindConsoleVariable(*Kv.Key);
			if (!V)
			{
				continue;
			}
			if (!FloorSaved.Contains(Kv.Key))
			{
				FloorSaved.Add(Kv.Key, V->GetString());
			}
			if (V->GetString() != Kv.Value)
			{
				V->Set(*Kv.Value, ECVF_SetByCode);
			}
		}
		if (!bFloorCvarsOn && Cfg.FloorCvars.Num() > 0)
		{
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF floor render bundle ON (%d cvars)"), Cfg.FloorCvars.Num());
		}
		bFloorCvarsOn = Cfg.FloorCvars.Num() > 0;
		return;
	}
	if (!bFloorCvarsOn && FloorSaved.Num() == 0)
	{
		return;
	}
	for (const TPair<FString, FString>& Kv : FloorSaved)
	{
		if (IConsoleVariable* V = Cm.FindConsoleVariable(*Kv.Key))
		{
			V->Set(*Kv.Value, ECVF_SetByCode);
		}
	}
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF floor render bundle OFF (%d cvars restored)"), FloorSaved.Num());
	FloorSaved.Reset();
	bFloorCvarsOn = false;
}

SBRPerfNotice* UBRPerfGovernor::EnsureNotice()
{
	UWorld* W = GetWorld();
	UGameViewportClient* Vp = W ? W->GetGameViewport() : nullptr;
	if (!Vp || !FSlateApplication::IsInitialized())
	{
		return nullptr;   // offscreen / headless / server: nothing to show
	}
	if (!Notice.IsValid() || NoticeVp.Get() != Vp)
	{
		if (Notice.IsValid() && NoticeVp.IsValid())
		{
			NoticeVp->RemoveViewportWidgetContent(Notice.ToSharedRef());
		}
		Notice = SNew(SBRPerfNotice);
		NoticeVp = Vp;
		Vp->AddViewportWidgetContent(Notice.ToSharedRef(), 30);
	}
	return Notice.Get();
}

// ─── public controls ────────────────────────────────────────────────────────────────────────────────────────────────
void UBRPerfGovernor::SetEnabled(bool bOn)
{
	bEnabled = bOn;
	if (bOn && bUserPaused)
	{
		// resume after a manual setting: take the current values as ours (their priority may now be SetByConsole, so later
		// steps override with that priority; br.perf.enable 1 is the user's explicit consent)
		bUserPaused = false;
		for (FGroup& G : Groups)
		{
			G.Applied = G.CVar ? G.CVar->GetInt() : G.Applied;
			G.OkPri = FMath::Max(static_cast<uint32>(ECVF_SetByCode), BRPerfImpl::PriorityOf(G.CVar));
		}
		int32 MinG = 4, MinC = 4;
		for (const FGroup& G : Groups)
		{
			(G.bGpu ? MinG : MinC) = FMath::Min(G.bGpu ? MinG : MinC, G.Applied);
		}
		bool bAnyCostlyLow = false;
		int32 MinCostly = TopLevel;
		for (const FGroup& G : Groups)
		{
			bAnyCostlyLow |= G.bCostly && G.Applied < G.Start;
			MinCostly = G.bCostly ? FMath::Min(MinCostly, G.Applied) : MinCostly;
		}
		bCostlyDown = bAnyCostlyLow;
		CostlyLevel = FMath::Clamp(MinCostly, Cfg.FloorLevel, TopLevel);
		GpuLevel = FMath::Clamp(MinG, Cfg.FloorLevel, TopLevel);
		CpuLevel = FMath::Clamp(MinC, Cfg.FloorLevel, TopLevel);
		ForcedLevel = 0;
		ApplyLevels(TEXT("resumed by br.perf.enable 1"));
	}
	ClearWindow(FPlatformTime::Seconds());
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF %s"), bOn ? TEXT("enabled") : TEXT("disabled (levels stay)"));
}

void UBRPerfGovernor::Force(int32 Level)
{
	if (!bCaptured)
	{
		CaptureStart();
	}
	if (Level <= 0)
	{
		const bool bWasForced = ForcedLevel > 0;
		ForcedLevel = 0;
		bUserPaused = false;
		ClearWindow(FPlatformTime::Seconds());
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF automatic again (level gpu %d cpu %d, costly %s)"), GpuLevel, CpuLevel, bCostlyDown ? TEXT("down") : TEXT("top"));
		if (Cfg.bV2)
		{
			// W11 STUTTER: automatic = at most the automatic top (a pinned Cinematic comes back to Epic once, from the menu)
			if (bWasForced && (GpuLevel > AutoTop() || CpuLevel > AutoTop() || CostlyNow() > AutoTop()))
			{
				GpuLevel = FMath::Min(GpuLevel, AutoTop());
				CpuLevel = FMath::Min(CpuLevel, AutoTop());
				CostlyLevel = FMath::Min(CostlyNow(), AutoTop());
				bCostlyDown = CostlyLevel < TopLevel;
				ApplyLevels(TEXT("automatic again: capped at the automatic top"));
			}
			ApplyDynRes(Cfg.bDynRes && bEnabled);
		}
		return;
	}
	ForcedLevel = FMath::Clamp(Level, Cfg.FloorLevel, 4);
	bUserPaused = false;
	GpuLevel = CpuLevel = FMath::Min(ForcedLevel, TopLevel);
	CostlyLevel = FMath::Clamp(ForcedLevel, Cfg.FloorLevel, TopLevel);
	bCostlyDown = CostlyLevel < TopLevel;
	ScreenStep = 0;
	BudgetIdx = 0;
	if (Cfg.bV2)
	{
		ApplyDynRes(false);   // W11 STUTTER: a pinned level renders at native resolution (benches, the settings menu)
	}
	ApplyLevels(FString::Printf(TEXT("forced %d (br.perf.force)"), ForcedLevel));
}

void UBRPerfGovernor::SetMaxLevel(int32 Level)
{
	if (!bCaptured)
	{
		CaptureStart();
	}
	CapLevel = Level > 0 ? Level : 0;
	TopLevel = CapLevel > 0 ? FMath::Clamp(FMath::Min(StartTop, CapLevel), Cfg.FloorLevel, 4) : StartTop;
	if (GpuLevel > TopLevel || CpuLevel > TopLevel)
	{
		GpuLevel = FMath::Min(GpuLevel, TopLevel);
		CpuLevel = FMath::Min(CpuLevel, TopLevel);
		ApplyLevels(FString::Printf(TEXT("capped at %d"), TopLevel));
	}
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF max level %d"), TopLevel);
}

void UBRPerfGovernor::ForceBudget(float Scale)
{
	ForcedBudget = Scale > 0.f ? FMath::Clamp(Scale, 0.25f, 1.f) : -1.f;
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF budget %s"), ForcedBudget > 0.f ? *FString::Printf(TEXT("pinned at %.2f"), ForcedBudget) : TEXT("automatic"));
}

// ─── manual-setting detection ───────────────────────────────────────────────────────────────────────────────────────
void UBRPerfGovernor::OnScalabilityChanged(const Scalability::FQualityLevels& Levels)
{
	if (bApplying || !bCaptured)
	{
		return;
	}
	// "scalability N" / a settings menu (Scalability::SetQualityLevels): the user's choice. In this project the engine
	// drops it (ECVF_SetByScalability < the ini's SystemSettings priority), so honour it here, then stay out of the way.
	bUserPaused = true;
	if (Cfg.bHonourScalability)
	{
		bApplying = true;
		FString Got;
		for (FGroup& G : Groups)
		{
			const int32 L = BRPerfImpl::LevelOf(Levels, G.Name);
			if (L >= 0 && G.CVar && G.CVar->GetInt() != L)
			{
				SetGroup(G, L, false);
				Got += FString::Printf(TEXT(" %s=%d"), *G.Name, G.CVar->GetInt());
			}
		}
		bApplying = false;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF manual scalability request honoured (the ini would ignore it):%s. Governor paused - br.perf.enable 1 resumes"),
		       Got.IsEmpty() ? TEXT(" (no change)") : *Got);
	}
	else
	{
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF manual scalability request: governor paused - br.perf.enable 1 resumes"));
	}
	Announce(TEXT("QUALITY  MANUAL"), TEXT("AUTO QUALITY PAUSED"), true);
}

bool UBRPerfGovernor::DetectManualChange()
{
	for (FGroup& G : Groups)
	{
		if (!G.CVar)
		{
			continue;
		}
		const int32 Cur = G.CVar->GetInt();
		const uint32 Pri = BRPerfImpl::PriorityOf(G.CVar);
		if (Cur != G.Applied || (Pri > G.OkPri && ForcedLevel == 0))
		{
			bUserPaused = true;
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF sg.%s = %d set outside the governor (%s, was %d): paused, the user's setting stays - br.perf.enable 1 resumes"), *G.Name,
			       Cur, GetConsoleVariableSetByName(static_cast<EConsoleVariableFlags>(Pri)), G.Applied);
			for (FGroup& O : Groups)
			{
				O.Applied = O.CVar ? O.CVar->GetInt() : O.Applied;
				O.OkPri = FMath::Max(O.OkPri, BRPerfImpl::PriorityOf(O.CVar));
			}
			Announce(TEXT("QUALITY  MANUAL"), TEXT("AUTO QUALITY PAUSED"), true);
			return true;
		}
	}
	return false;
}

// ─── measurement + decisions ────────────────────────────────────────────────────────────────────────────────────────
void UBRPerfGovernor::ClearWindow(double Now)
{
	Samples.Reset();
	LastChangeT = FMath::Max(LastChangeT, Now - 1e-3);
}

float UBRPerfGovernor::Pct(TArray<float>& V, float P)
{
	if (V.Num() == 0)
	{
		return -1.f;
	}
	V.Sort();
	const int32 K = FMath::Clamp(FMath::CeilToInt(P / 100.f * V.Num()) - 1, 0, V.Num() - 1);
	return V[K];
}

float UBRPerfGovernor::WindowPercentile(int32 Series, float P, float WindowS, bool bAll) const
{
	const double T0 = FPlatformTime::Seconds() - WindowS;
	TArray<float> V;
	V.Reserve(Samples.Num());
	for (int32 I = Samples.Num() - 1; I >= 0; --I)
	{
		const FSample& S = Samples[I];
		if (S.T < T0)
		{
			break;
		}
		if (S.bExcluded && !bAll)
		{
			continue;
		}
		V.Add(Series == SFrame ? S.FrameMs : Series == SGame ? S.GtMs : Series == SRender ? S.RtMs : S.GpuMs);
	}
	return Pct(V, P);
}

const TCHAR* UBRPerfGovernor::BottleneckName(EBottleneck B)
{
	switch (B)
	{
	case EBottleneck::Game: return TEXT("game-thread");
	case EBottleneck::Render: return TEXT("render-thread");
	case EBottleneck::Gpu: return TEXT("GPU");
	case EBottleneck::Stall: return TEXT("stall");
	default: return TEXT("none");
	}
}

void UBRPerfGovernor::Tick(float DeltaTime)
{
	const double Now = FPlatformTime::Seconds();
	LoadConfig(false);
	if (!bCaptured)
	{
		CaptureStart();
	}
	// one sample per frame (the engine's thread times are those of the previous frame or two: fine for windows of seconds)
	FSample S;
	S.T = Now;
	S.FrameMs = LastTickT > 0.0 ? static_cast<float>((Now - LastTickT) * 1000.0) : 0.f;
	LastTickT = Now;
	S.GtMs = static_cast<float>(FPlatformTime::ToMilliseconds(GGameThreadTime));
	S.RtMs = static_cast<float>(FMath::Max(FPlatformTime::ToMilliseconds(GRenderThreadTime), FPlatformTime::ToMilliseconds(GRHIThreadTime)));
	S.RhiMs = static_cast<float>(FPlatformTime::ToMilliseconds(GRHIThreadTime));
	if (Cfg.bV2)
	{
		// W11 STUTTER: the render thread alone (the RHI thread waits on the GPU / present; v1 called those frames render-bound)
		S.RtMs = static_cast<float>(FPlatformTime::ToMilliseconds(GRenderThreadTime));
	}
	bool bPausedSpan = false;
	if (Cfg.bExcludePause)
	{
		// W11 STUTTER: the governor does not tick while the game is paused (chat / pause menu), so the first frame after a
		// pause spans it (user's log: an 891 ms "hitch" = the chat screen). Such a frame is neither a sample nor a hitch.
		if (const UWorld* W = GetWorld())
		{
			const double PausedS = W->GetRealTimeSeconds() - W->GetUnpausedTimeSeconds();
			bPausedSpan = LastPauseRealT >= 0.0 && PausedS - LastPauseRealT > 0.01;
			LastPauseRealT = PausedS;
		}
		if (bPausedSpan)
		{
			++PauseFrames;
			S.FrameMs = 0.f;
		}
	}
	S.GpuMs = static_cast<float>(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0)));
	bGpuTiming |= S.GpuMs > 0.01f;
	if (const float SimGpu = CVarPerfSimGpu.GetValueOnGameThread(); SimGpu > 0.f)
	{
		S.GpuMs += SimGpu;
		S.FrameMs = FMath::Max(S.FrameMs, S.GpuMs + 1.f);
		bGpuTiming = true;
	}
	if (const float SimSpike = CVarPerfSimSpikeMs.GetValueOnGameThread(); SimSpike > 0.f && GFrameCounter % static_cast<uint64>(FMath::Max(2, CVarPerfSimSpikeEvery.GetValueOnGameThread())) == 0)
	{
		const double Until = FPlatformTime::Seconds() + FMath::Min(SimSpike, 200.f) / 1000.0;
		while (FPlatformTime::Seconds() < Until)
		{
			FPlatformProcess::YieldThread();
		}
	}
	if (const float SimGt = CVarPerfSimGt.GetValueOnGameThread(); SimGt > 0.f)
	{
		const double Until = FPlatformTime::Seconds() + FMath::Min(SimGt, 200.f) / 1000.0;
		while (FPlatformTime::Seconds() < Until)
		{
			FPlatformProcess::YieldThread();
		}
	}
	bool bCompiling = GShaderCompilingManager && GShaderCompilingManager->IsCompiling();
	if (bCompiling)
	{
		CompilingSinceT = CompilingSinceT < 0.0 ? Now : CompilingSinceT;
		bCompiling = Now - CompilingSinceT < 20.0;   // a compile backlog that never ends must not blind the governor
	}
	else
	{
		CompilingSinceT = -1.0;
	}
	// warm-up counts from the moment the world is in play with every streaming level in (loading hitches of the first seconds
	// must not step the quality down - gov1 test 13:2x stepped to Medium during level streaming without it)
	if (WorldSettled() || Now - StartT > 90.0)   // (a level kept unloaded on purpose must not keep the governor off forever)
	{
		ReadySinceT = ReadySinceT < 0.0 ? Now : ReadySinceT;
	}
	else
	{
		ReadySinceT = -1.0;
	}
	const bool bHitch = Cfg.HitchMs > 0.f && S.FrameMs > Cfg.HitchMs;
	Hitches += bHitch ? 1 : 0;
	if (bHitch && ReadySinceT > 0.0)
	{
		// (log only: the thread split and how long after a level change - a scalability step itself can stall the render thread)
		UE_LOG(LogBRPerf, Log, TEXT("BRPERF hitch %.0f ms (game %.1f render %.1f gpu %.1f) %.1f s after the last level change%s"), S.FrameMs, S.GtMs, S.RtMs, S.GpuMs,
		       Now - LastChangeT, bCompiling ? TEXT(", shaders compiling") : TEXT(""));
	}
	S.bExcluded = S.FrameMs <= 0.f || bHitch || Now - LastChangeT < Cfg.SettleS || (Cfg.bIgnoreCompiling && bCompiling) || ReadySinceT < 0.0 ||
	              Now - ReadySinceT < Cfg.WarmupS;
	// W12 STUTTER: no level decisions from scoped frames. The scope lens is a second full scene render (GPU 40-55 ms while
	// scoped, windowed user-style sessions); 8 s in the scope stepped the GPU groups down and back up minutes later, and every
	// quality flip itself hitches (landscape grass regeneration + render flush = 78 ms, PSOs of the new permutations 20-45 ms
	// each). Scoping is short and deliberate: dynamic resolution still reacts, the quality levels hold. br.perf.HoldWhileScoped 0 = old.
	if (CVarPerfHoldWhileScoped.GetValueOnGameThread() != 0 && BRPerfImpl::PlayerScoped(GetWorld()))
	{
		S.bExcluded = true;
		++ScopedFrames;
	}
	Last = S;
	if (S.FrameMs > 0.f)
	{
		Samples.Add(S);
	}
	// trailing window: max(up, down) + slack
	const double Keep = FMath::Max(FMath::Max(Cfg.UpWindowS, Cfg.DownWindowS), FMath::Max(Cfg.TailWindowS, Cfg.TailUpWindowS)) + 2.0;   // (tail windows kept even when off: br.perf.tail 1 may turn it on)
	int32 Drop = 0;
	while (Drop < Samples.Num() && Samples[Drop].T < Now - Keep)
	{
		++Drop;
	}
	if (Drop > 0)
	{
		Samples.RemoveAt(0, Drop, EAllowShrinking::No);
	}

	if ((bLog || CVarPerfLog.GetValueOnGameThread() > 0 || Cfg.StatLogS > 0.f) && Now - LastStatT >= (Cfg.StatLogS > 0.f ? Cfg.StatLogS : 1.0))
	{
		LastStatT = Now;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF s %s"), *ShortStatus());
	}
	if (Cfg.MemLogS > 0.f && Now - LastMemLogT >= Cfg.MemLogS)
	{
		// commit trend in every log (the user's crash 11-28: "paging file too small"): process commit, system free commit, working set
		LastMemLogT = Now;
		SampleMemory(Now);
		const double WsGB = static_cast<double>(FPlatformMemory::GetStats().UsedPhysical) / (1024.0 * 1024.0 * 1024.0);
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF mem: commit proc %.2f GB, free %.2f GB, working set %.2f GB | level %d budget %.2f%s"), ProcCommitGB, FreeCommitGB, WsGB,
		       GetQualityLevel(), GetBudgetScale(), bMemPanic ? TEXT(" | COMMIT PANIC") : TEXT(""));
	}
	if (Now - LastEvalT >= 1.0 / Cfg.EvalHz)
	{
		LastEvalT = Now;
		Evaluate(Now);
	}
}

bool UBRPerfGovernor::WorldSettled() const
{
	const UWorld* W = GetWorld();
	if (!W || !W->HasBegunPlay() || IsAsyncLoading())
	{
		return false;
	}
	for (const ULevelStreaming* L : W->GetStreamingLevels())
	{
		if (L && L->ShouldBeLoaded() && !L->IsLevelVisible())
		{
			return false;
		}
	}
	return true;
}

void UBRPerfGovernor::Evaluate(double Now)
{
	if (!bCaptured || bUserPaused)
	{
		return;
	}
	if (!bApplying && DetectManualChange())
	{
		return;
	}
	// commit headroom: below the panic line -> Medium floor bundle + budget cap; ends after PanicRecoverS at >= MinFreeCommitGB
	SampleMemory(Now);
	if (FreeCommitGB >= 0.f)
	{
		if (!bMemPanic && FreeCommitGB < Cfg.PanicFreeCommitGB)
		{
			bMemPanic = true;
			MemOkSinceT = -1.0;
			const FString PanicWhy = FString::Printf(TEXT("commit panic: free commit %.1f GB < %.1f (process %.1f GB) -> budget <= %.2f"), FreeCommitGB, Cfg.PanicFreeCommitGB,
			                                         ProcCommitGB, Cfg.PanicBudget);
			if (Cfg.bMemPanicDown && bEnabled && ForcedLevel == 0 && (GpuLevel > Cfg.FloorLevel || CpuLevel > Cfg.FloorLevel || !bCostlyDown))
			{
				GpuLevel = CpuLevel = Cfg.FloorLevel;
				CostlyToFloor(Now);
				LastDownT = Now;
				ApplyLevels(TEXT("down (straight to the Medium floor bundle): ") + PanicWhy);
			}
			else
			{
				ApplyLevels(TEXT("budget cap: ") + PanicWhy);
			}
			return;
		}
		if (bMemPanic)
		{
			if (FreeCommitGB >= Cfg.MinFreeCommitGB)
			{
				MemOkSinceT = MemOkSinceT < 0.0 ? Now : MemOkSinceT;
				if (Now - MemOkSinceT >= Cfg.PanicRecoverS)
				{
					bMemPanic = false;
					ApplyLevels(FString::Printf(TEXT("commit recovered: free commit %.1f GB >= %.1f for %.0f s (budget cap lifted)"), FreeCommitGB, Cfg.MinFreeCommitGB,
					                            Cfg.PanicRecoverS));
					return;
				}
			}
			else
			{
				MemOkSinceT = -1.0;
			}
		}
	}
	if (!bEnabled || ForcedLevel > 0 || Now - LastChangeT < Cfg.SettleS || ReadySinceT < 0.0 || Now - ReadySinceT < Cfg.WarmupS)
	{
		return;
	}
	// p90 down decisions ignore the first costlySettleS after a costly change (GDF / VSM page pool rebuild, PSO / shader compiles);
	// the panic rule (p50 over 1 s) still sees those frames
	const double DownMinT = LastCostlyT + Cfg.CostlySettleS;
	auto Collect = [this, Now](float WindowS, TArray<float>* F, TArray<float>* G, TArray<float>* R, TArray<float>* Gp, double MinT)
	{
		for (int32 I = Samples.Num() - 1; I >= 0; --I)
		{
			const FSample& S = Samples[I];
			if (S.T < Now - WindowS || S.T < MinT)
			{
				break;
			}
			if (S.bExcluded)
			{
				continue;
			}
			if (F) F->Add(S.FrameMs);
			if (G) G->Add(S.GtMs);
			if (R) R->Add(S.RtMs);
			if (Gp) Gp->Add(S.GpuMs);
		}
	};
	// the window must be mostly covered by usable frames (>= 60 % of its span, at least 8 frames)
	auto Covered = [this, Now](float WindowS, double MinT)
	{
		double Span = 0.0;
		int32 N = 0;
		for (int32 I = Samples.Num() - 1; I >= 0 && Samples[I].T >= Now - WindowS && Samples[I].T >= MinT; --I)
		{
			if (!Samples[I].bExcluded)
			{
				Span += Samples[I].FrameMs / 1000.0;
				++N;
			}
		}
		return N >= 8 && Span >= 0.6 * WindowS;
	};
	auto Bottleneck = [this](TArray<float>& G, TArray<float>& R, TArray<float>& Gp, float& OutG, float& OutR, float& OutGp)
	{
		OutG = Pct(G, Cfg.DownPct);
		OutR = Pct(R, Cfg.DownPct);
		OutGp = bGpuTiming ? Pct(Gp, Cfg.DownPct) : -1.f;
		const float M = FMath::Max3(OutG, OutR, OutGp);
		if (bGpuTiming && M < Cfg.ExplainFrac * Cfg.DownMs)
		{
			return EBottleneck::Stall;   // slow frames none of the three explains (hitches, waits): quality would not help
		}
		if (!bGpuTiming && M < Cfg.ExplainFrac * Cfg.DownMs)
		{
			return EBottleneck::Gpu;     // no GPU timer (should not happen with a real RHI): assume GPU
		}
		return OutGp >= OutG && OutGp >= OutR ? EBottleneck::Gpu : OutR >= OutG ? EBottleneck::Render : EBottleneck::Game;
	};

	if (Cfg.bV2)
	{
		// ─── W11 STUTTER: policy v2 ─────────────────────────────────────────────────────────────────────────────────
		// down: frame p90 over budget over BOTH the short window and the sustain window (a burst of slow frames right after a
		// shot / a respawn is not a reason for a scalability switch that itself stalls 0.5-2 s); panic: p50 > panicMs over 1 s
		// and over 2 s. The bottleneck comes from the sustain window: GPU when the GPU p90 is within 10 % of the slowest.
		auto BottleneckV2 = [this](TArray<float>& G, TArray<float>& R, TArray<float>& Gp, float& OutG, float& OutR, float& OutGp)
		{
			OutG = Pct(G, Cfg.DownPct);
			OutR = Pct(R, Cfg.DownPct);
			OutGp = bGpuTiming ? Pct(Gp, Cfg.DownPct) : -1.f;
			const float M = FMath::Max3(OutG, OutR, OutGp);
			if (M < Cfg.ExplainFrac * Cfg.DownMs)
			{
				return bGpuTiming ? EBottleneck::Stall : EBottleneck::Gpu;
			}
			// GPU when the GPU is the slowest, or within 15 % of the render thread: the render thread waits for the GPU's
			// occlusion-query results of the last frame (wave 11 A/B at forced Epic: RT = GPU + 1 ms in every phase, RT -10.8 ms
			// with occlusion queries off), so an "RT-bound" frame with the GPU right behind it is a GPU-bound frame
			if (OutGp >= OutG && OutGp >= 0.85f * OutR)
			{
				return EBottleneck::Gpu;
			}
			return OutR >= OutG ? EBottleneck::Render : EBottleneck::Game;
		};
		const float SusS = FMath::Max(Cfg.DownWindowS, Cfg.SustainS);
		bool bDownV2 = false;
		float SevV2 = 1.f;
		FString WhyV2;
		if (Covered(Cfg.DownWindowS, DownMinT) && Covered(SusS, DownMinT))
		{
			TArray<float> F2, F5;
			Collect(Cfg.DownWindowS, &F2, nullptr, nullptr, nullptr, DownMinT);
			Collect(SusS, &F5, nullptr, nullptr, nullptr, DownMinT);
			const float P2 = Pct(F2, Cfg.DownPct), P5 = Pct(F5, Cfg.DownPct);
			if (P2 > Cfg.DownMs && P5 > Cfg.DownMs)
			{
				bDownV2 = true;
				SevV2 = FMath::Min(P2, P5) / FMath::Max(1.f, Cfg.DownMs);
				WhyV2 = FString::Printf(TEXT("frame p%.0f %.1f ms (%.0f s) / %.1f ms (%.0f s) > %.1f"), Cfg.DownPct, P2, Cfg.DownWindowS, P5, SusS, Cfg.DownMs);
				const int32 Cl = CostlyNow();
				if (Cl >= 0 && Cl < 5)
				{
					SteadyP90[Cl] = P5;
					SteadyT[Cl] = Now;
				}
			}
		}
		if (!bDownV2 && Cfg.PanicMs > 0.f && Covered(2.f * Cfg.PanicWindowS, -1e9) && Now - LastChangeT > Cfg.SettleS + 2.f * Cfg.PanicWindowS)
		{
			TArray<float> F1, F2;
			Collect(Cfg.PanicWindowS, &F1, nullptr, nullptr, nullptr, -1e9);
			Collect(2.f * Cfg.PanicWindowS, &F2, nullptr, nullptr, nullptr, -1e9);
			const float P1 = Pct(F1, 50.f), P2 = Pct(F2, 50.f);
			if (P1 > Cfg.PanicMs && P2 > Cfg.PanicMs)
			{
				bDownV2 = true;
				SevV2 = FMath::Min(P1, P2) / FMath::Max(1.f, Cfg.DownMs);
				WhyV2 = FString::Printf(TEXT("panic: frame p50 %.1f / %.1f ms > %.1f over %.0f / %.0f s"), P1, P2, Cfg.PanicMs, Cfg.PanicWindowS, 2.f * Cfg.PanicWindowS);
			}
		}
		if (bDownV2)
		{
			TArray<float> G, R, Gp;
			Collect(SusS, nullptr, &G, &R, &Gp, -1e9);
			float Pg = 0.f, Pr = 0.f, Pgp = 0.f;
			const EBottleneck B = BottleneckV2(G, R, Gp, Pg, Pr, Pgp);
			LastBottleneck = B;
			LastDownGpuP90 = Pgp;   // W12 STUTTER
			const float Fr = DynResFraction();
			WhyV2 += FString::Printf(TEXT("; game %.1f render %.1f gpu %.1f ms (p%.0f)%s -> %s-bound"), Pg, Pr, Pgp, Cfg.DownPct,
			                         Fr > 0.f ? *FString::Printf(TEXT(", resolution %.0f %%"), Fr * 100.f) : TEXT(""), BottleneckName(B));
			if (B == EBottleneck::Stall)
			{
				if (Now - LastNoteT > 10.0)
				{
					LastNoteT = Now;
					UE_LOG(LogBRPerf, Log, TEXT("BRPERF over budget but no thread / GPU explains it (stalls): no change | %s"), *WhyV2);
				}
				return;
			}
			if (StepDownV2(B, WhyV2, SevV2))
			{
				if (Now - LastUpT < Cfg.ProbationS)
				{
					UpHoldMul = FMath::Min(UpHoldMul * 2.f, Cfg.MaxBackoff);
				}
				LastDownT = Now;
				LastDownBottleneck = B;
			}
			return;
		}
		// up: p90 comfortably under budget for the (backed-off) hold
		if (Now - LastDownT > Cfg.BackoffResetS)
		{
			UpHoldMul = 1.f;
		}
		if (CostlyFailures > 0 && Now - LastCostlyT >= Cfg.CostlyResetS && Now - LastDownT >= Cfg.CostlyResetS)
		{
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF costly backoff reset (%d failures; level %s held %.0f s)"), CostlyFailures, BRPerfImpl::LevelName(CostlyNow()), Now - LastCostlyT);
			CostlyFailures = 0;
		}
		const float HoldV2 = Cfg.UpWindowS * UpHoldMul;
		if (Now - LastChangeT >= HoldV2 && Covered(Cfg.UpWindowS, -1e9))
		{
			// per track: each group comes back when ITS thread has headroom (with dynamic resolution the frame p90 sits near the
			// GPU budget, so a frame-time rule would keep the cheap render-thread groups down for good)
			TArray<float> F, G, R, Gp;
			Collect(Cfg.UpWindowS, &F, &G, &R, &Gp, -1e9);
			const float P = Pct(F, Cfg.UpPct), Pg = Pct(G, Cfg.UpPct), Pr = Pct(R, Cfg.UpPct), Pgp = bGpuTiming ? Pct(Gp, Cfg.UpPct) : -1.f;
			LastUpP90 = P;
			if (P >= 0.f && P < Cfg.DownMs)
			{
				const int32 Cl = CostlyNow();
				if (P < Cfg.UpMs && Cl >= 0 && Cl < 5 && Now - LastCostlyT >= Cfg.CostlySettleS + Cfg.UpWindowS)
				{
					SteadyP90[Cl] = P;
					SteadyT[Cl] = Now;
				}
				if (StepUpV2(FString::Printf(TEXT("p%.0f over %.0f s: frame %.1f game %.1f render %.1f gpu %.1f ms (up < %.1f)"), Cfg.UpPct, HoldV2, P, Pg, Pr, Pgp, Cfg.UpMs), Pg, Pr, Pgp))
				{
					LastUpT = Now;
				}
			}
		}
		return;
	}
	// down: p90 of the frame time over the last ~2 s above the 30 FPS frame (or a panic: p50 over 1 s > 50 ms)
	bool bDown = false;
	float Severity = 1.f;
	FString Why;
	if (Covered(Cfg.DownWindowS, DownMinT))
	{
		TArray<float> F, G, R, Gp;
		Collect(Cfg.DownWindowS, &F, &G, &R, &Gp, DownMinT);
		const float P = Pct(F, Cfg.DownPct);
		if (P > Cfg.DownMs)
		{
			bDown = true;
			Severity = P / FMath::Max(1.f, Cfg.DownMs);
			Why = FString::Printf(TEXT("frame p%.0f %.1f ms > %.1f over %.1f s"), Cfg.DownPct, P, Cfg.DownMs, Cfg.DownWindowS);
			// steady p90 of this costly level (after its settle): over budget -> not retried for levelMemoryS
			const int32 Cl = CostlyNow();
			if (Cl >= 0 && Cl < 5)
			{
				SteadyP90[Cl] = P;
				SteadyT[Cl] = Now;
			}
		}
	}
	if (!bDown && Cfg.PanicMs > 0.f && Covered(FMath::Min(Cfg.PanicWindowS, Cfg.DownWindowS), -1e9) && Now - LastChangeT > Cfg.SettleS + Cfg.PanicWindowS)
	{
		TArray<float> F;
		Collect(Cfg.PanicWindowS, &F, nullptr, nullptr, nullptr, -1e9);
		const float P = Pct(F, 50.f);
		if (P > Cfg.PanicMs)
		{
			bDown = true;
			Severity = P / FMath::Max(1.f, Cfg.DownMs);
			Why = FString::Printf(TEXT("panic: frame p50 %.1f ms > %.1f over %.1f s"), P, Cfg.PanicMs, Cfg.PanicWindowS);
		}
	}
	if (bDown)
	{
		TArray<float> G, R, Gp;
		Collect(Cfg.DownWindowS, nullptr, &G, &R, &Gp, -1e9);
		float Pg = 0.f, Pr = 0.f, Pgp = 0.f;
		const EBottleneck B = Bottleneck(G, R, Gp, Pg, Pr, Pgp);
		LastBottleneck = B;
		Why += FString::Printf(TEXT("; game %.1f render %.1f gpu %.1f ms (p%.0f) -> %s-bound"), Pg, Pr, Pgp, Cfg.DownPct, BottleneckName(B));
		if (B == EBottleneck::Stall)
		{
			if (Now - LastNoteT > 10.0)
			{
				LastNoteT = Now;
				UE_LOG(LogBRPerf, Log, TEXT("BRPERF over budget but no thread / GPU explains it (stalls): no change | %s"), *Why);
			}
			return;
		}
		if (StepDown(B, Why, Severity))
		{
			if (Now - LastUpT < Cfg.ProbationS)
			{
				UpHoldMul = FMath::Min(UpHoldMul * 2.f, Cfg.MaxBackoff);   // the last step up did not hold: wait longer next time
			}
			LastDownT = Now;
			LastDownBottleneck = B;
		}
		return;
	}
	// tail: p90 is fine but the slow tail (worst 1 % / p99) over the last ~10 s is over budget -> budget, then costly groups.
	// One step per full window after the last change (the window must not contain frames from before it).
	const int32 TailOv = CVarPerfTail.GetValueOnGameThread();
	const bool bTailOn = TailOv < 0 ? Cfg.bTail : TailOv > 0;
	if (bTailOn && Now - LastChangeT >= Cfg.TailWindowS && Covered(Cfg.TailWindowS, DownMinT))
	{
		int32 N = 0;
		const float T = TailValue(Now, Cfg.TailWindowS, N);
		LastTail = T;
		if (N >= Cfg.TailMinFrames && T > Cfg.TailMs)
		{
			TArray<float> F;
			Collect(Cfg.TailWindowS, &F, nullptr, nullptr, nullptr, -1e9);
			const float P90 = Pct(F, Cfg.DownPct);
			const FString TailWhy = FString::Printf(TEXT("tail: %s %.1f ms > %.1f over %.0f s (%d frames; p%.0f %.1f ms is fine)"),
			                                    Cfg.bTailLow1 ? TEXT("worst-1 % mean") : *FString::Printf(TEXT("p%.1f"), Cfg.TailPct), T, Cfg.TailMs,
			                                    Cfg.TailWindowS, N, Cfg.DownPct, P90);
			if (TailStepDown(TailWhy))
			{
				if (Now - LastUpT < Cfg.ProbationS)
				{
					UpHoldMul = FMath::Min(UpHoldMul * 2.f, Cfg.MaxBackoff);
				}
				LastDownT = Now;
				LastTailT = Now;
				++TailSteps;
			}
			return;
		}
	}
	// up: p90 over the last ~10 s comfortably under budget, and nothing changed for that long (x backoff)
	if (Now - LastDownT > Cfg.BackoffResetS)
	{
		UpHoldMul = 1.f;
	}
	const float Hold = Cfg.UpWindowS * UpHoldMul;
	// hysteresis for the tail: no step up (budget or quality) while the tail is not comfortably under budget
	bool bTailOk = true;
	if (bTailOn)
	{
		int32 N = 0;
		const float T = TailValue(Now, Cfg.TailUpWindowS, N);
		bTailOk = N < Cfg.TailMinFrames || T < Cfg.TailUpMs;
	}
	// costly failures are forgotten once the costly level held costlyResetS with no step down
	if (CostlyFailures > 0 && Now - LastCostlyT >= Cfg.CostlyResetS && Now - LastDownT >= Cfg.CostlyResetS)
	{
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF costly backoff reset (%d failures; level %s held %.0f s)"), CostlyFailures, BRPerfImpl::LevelName(CostlyNow()), Now - LastCostlyT);
		CostlyFailures = 0;
	}
	if (bTailOk && Now - LastChangeT >= Hold && Covered(Cfg.UpWindowS, -1e9))
	{
		TArray<float> F;
		Collect(Cfg.UpWindowS, &F, nullptr, nullptr, nullptr, -1e9);
		const float P = Pct(F, Cfg.UpPct);
		LastUpP90 = P;
		if (P >= 0.f && P < Cfg.UpMs)
		{
			// a healthy window: the steady p90 of the current costly level
			const int32 Cl = CostlyNow();
			if (Cl >= 0 && Cl < 5 && Now - LastCostlyT >= Cfg.CostlySettleS + Cfg.UpWindowS)
			{
				SteadyP90[Cl] = P;
				SteadyT[Cl] = Now;
			}
			if (StepUp(FString::Printf(TEXT("frame p%.0f %.1f ms < %.1f over %.0f s"), Cfg.UpPct, P, Cfg.UpMs, Hold)))
			{
				LastUpT = Now;
			}
		}
	}
}

bool UBRPerfGovernor::StepDown(EBottleneck B, const FString& Why, float Severity)
{
	const int32 Floor = Cfg.FloorLevel;
	{
		// over budget within the probation of a costly step up: that step failed - undo it first (one costly switch, the cause),
		// count the failure (the next costly up waits costlyHoldS x 2^failures) and remember the p90 measured at that level
		const double Nw = FPlatformTime::Seconds();
		if (Nw - LastCostlyUpT < Cfg.CostlyProbationS && ForcedLevel == 0)
		{
			const int32 Failed = CostlyNow();
			if (Failed >= 0 && Failed < 5)
			{
				SteadyP90[Failed] = WindowPercentile(SFrame, Cfg.DownPct, Cfg.DownWindowS, false);
				SteadyT[Failed] = Nw;
			}
			++CostlyFailures;
			LastCostlyUpT = -1e9;
			CostlyLevel = FMath::Clamp(LastCostlyUpFrom, Floor, TopLevel);
			bCostlyDown = CostlyLevel < TopLevel;
			LastCostlyT = Nw;
			ApplyLevels(FString::Printf(TEXT("down (costly step to %s undone, failure %d, next costly up in %.0f s): %s"), BRPerfImpl::LevelName(Failed), CostlyFailures,
			                            CostlyHold(), *Why));
			return true;
		}
	}
	// far over budget: fewer, bigger steps (in this uncooked build every scalability switch stalls the render thread ~1 s
	// while shaders / PSOs / render state are rebuilt - QA gov_steps test), so one change instead of several
	if (B != EBottleneck::Game || !Cfg.bGtBudgetFirst)
	{
		if (Severity >= Cfg.FloorRatio && (GpuLevel > Floor || CpuLevel > Floor || CostlyNow() > Floor))
		{
			GpuLevel = CpuLevel = Floor;
			CostlyToFloor(FPlatformTime::Seconds());
			ApplyLevels(FString::Printf(TEXT("down (straight to the floor, %.1fx budget): %s"), Severity, *Why));
			return true;
		}
		if (Severity >= Cfg.JumpRatio && CostlyNow() > Floor)
		{
			// the biggest single saving (shadows / GI / AA / effects) in the one stall it costs, plus a cheap step per track
			CostlyToFloor(FPlatformTime::Seconds());
			GpuLevel = FMath::Max(Floor, GpuLevel - 1);
			CpuLevel = FMath::Max(Floor, CpuLevel - 1);
			ApplyLevels(FString::Printf(TEXT("down (costly groups + both tracks, %.1fx budget): %s"), Severity, *Why));
			return true;
		}
		if (Severity >= Cfg.JumpRatio && GpuLevel > Floor && CpuLevel > Floor)
		{
			--GpuLevel;
			--CpuLevel;
			ApplyLevels(FString::Printf(TEXT("down (both tracks, %.1fx budget): %s"), Severity, *Why));
			return true;
		}
	}
	const bool bGpuPref = B == EBottleneck::Gpu;
	int32& Pref = bGpuPref ? GpuLevel : CpuLevel;
	int32& Other = bGpuPref ? CpuLevel : GpuLevel;
	const int32 LastBudget = FMath::Max(0, Cfg.BudgetSteps.Num() - 1);
	if (B == EBottleneck::Game && Cfg.bGtBudgetFirst && BudgetIdx < LastBudget)
	{
		++BudgetIdx;
		ApplyLevels(TEXT("down (budget, game-thread-bound): ") + Why);
		return true;
	}
	if (Pref > Floor && Pref - 1 >= Other - Cfg.MaxTrackSplit)
	{
		--Pref;
		ApplyLevels(FString::Printf(TEXT("down (%s track): %s"), bGpuPref ? TEXT("gpu") : TEXT("cpu"), *Why));
		return true;
	}
	if (Other > Floor)
	{
		--Other;
		ApplyLevels(FString::Printf(TEXT("down (%s track): %s"), bGpuPref ? TEXT("cpu") : TEXT("gpu"), *Why));
		return true;
	}
	if (CostlyNow() > Floor)
	{
		CostlyToFloor(FPlatformTime::Seconds());
		ApplyLevels(TEXT("down (costly groups: shadows / GI / AA / effects to the floor): ") + Why);
		return true;
	}
	if (B == EBottleneck::Gpu && ScreenStep + 1 < Cfg.FloorScreenPct.Num())
	{
		++ScreenStep;
		ApplyLevels(TEXT("down (screen percentage at the Medium floor): ") + Why);
		return true;
	}
	if (BudgetIdx < LastBudget)
	{
		++BudgetIdx;
		ApplyLevels(TEXT("down (destruction budget at the Medium floor): ") + Why);
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - LastNoteT > 10.0)
	{
		LastNoteT = Now;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF at the floor (Medium, minimum budget): no further step | %s"), *Why);
	}
	return false;
}

bool UBRPerfGovernor::StepUp(const FString& Why)
{
	if (bMemPanic)
	{
		return false;   // commit panic: nothing comes back up until free commit has recovered (then the budget cap lifts first)
	}
	// reverse order: budget back first (destruction persistence matters most to the user), then resolution, then quality
	if (BudgetIdx > 0)
	{
		--BudgetIdx;
		ApplyLevels(TEXT("up (destruction budget): ") + Why);
		return true;
	}
	if (ScreenStep > 0)
	{
		--ScreenStep;
		ApplyLevels(TEXT("up (screen percentage): ") + Why);
		return true;
	}
	if (GpuLevel >= TopLevel && CpuLevel >= TopLevel)
	{
		// the cheap groups are back at the top: the costly bundle last, after a long quiet spell (its switch stalls ~1 s)
		// the costly groups climb ONE level at a time (floor -> 2 -> 3 -> 4), each with its own probation; the hold doubles with every
		// failed step (costlyHoldS x 2^failures, capped at costlyMaxHoldS); a level measured over budget within levelMemoryS is skipped
		const double Nw = FPlatformTime::Seconds();
		const float Hold = CostlyHold();
		if (bCostlyDown && Nw - FMath::Max(LastCostlyT, LastDownT) >= Hold && Nw - LastCostlyT >= Cfg.CostlyMinGapS && Nw - LastChangeT >= Cfg.CostlyMinGapS)
		{
			const int32 From = CostlyLevel;
			const int32 To = FMath::Min(CostlyLevel + 1, TopLevel);
			if (UpBlockedByCommit(TEXT("costly groups")))
			{
				return false;
			}
			if (To >= 0 && To < 5 && SteadyP90[To] > Cfg.DownMs && Nw - SteadyT[To] < Cfg.LevelMemoryS &&
			    !(LastUpP90 > 0.f && SteadyBaseP90[To] > 0.f && LastUpP90 < Cfg.LevelHeadroomRatio * SteadyBaseP90[To]))
			{
				if (!bCostlySkipLogged)
				{
					bCostlySkipLogged = true;
					UE_LOG(LogBRPerf, Display, TEXT("BRPERF costly up to %s skipped: its p90 was %.1f ms (> %.1f) %.0f s ago; now %.1f ms vs %.1f before that step"),
					       BRPerfImpl::LevelName(To), SteadyP90[To], Cfg.DownMs, Nw - SteadyT[To], LastUpP90, SteadyBaseP90[To]);
				}
				return false;
			}
			bCostlySkipLogged = false;
			if (To >= 0 && To < 5)
			{
				SteadyBaseP90[To] = LastUpP90;
			}
			CostlyLevel = To;
			bCostlyDown = CostlyLevel < TopLevel;
			LastCostlyT = Nw;
			LastCostlyUpT = Nw;
			LastCostlyUpFrom = From;
			ApplyLevels(FString::Printf(TEXT("up (costly groups %s -> %s, hold was %.0f s, failures %d): %s"), BRPerfImpl::LevelName(From), BRPerfImpl::LevelName(To), Hold,
			                            CostlyFailures, *Why));
			return true;
		}
		return false;
	}
	// the lower track first; equal: the one that was not the last bottleneck
	bool bGpu = GpuLevel < CpuLevel;
	if (GpuLevel == CpuLevel)
	{
		bGpu = LastDownBottleneck != EBottleneck::Gpu;
	}
	int32& T = bGpu ? GpuLevel : CpuLevel;
	const int32 O = bGpu ? CpuLevel : GpuLevel;
	if (T >= TopLevel || T + 1 > O + Cfg.MaxTrackSplit)
	{
		bGpu = !bGpu;
	}
	int32& U = bGpu ? GpuLevel : CpuLevel;
	if (U >= TopLevel)
	{
		return false;
	}
	// into Cinematic (both tracks at 4 with the costly bundle up) only with commit headroom
	if (U + 1 >= 4 && CostlyNow() >= 4 && FMath::Min(bGpu ? CpuLevel : GpuLevel, U + 1) >= 4 && UpBlockedByCommit(TEXT("Cinematic")))
	{
		return false;
	}
	++U;
	ApplyLevels(FString::Printf(TEXT("up (%s track): %s"), bGpu ? TEXT("gpu") : TEXT("cpu"), *Why));
	return true;
}

// ─── W11 STUTTER: policy v2 steps ───────────────────────────────────────────────────────────────────────────────────
bool UBRPerfGovernor::StepDownV2(EBottleneck B, const FString& Why, float Severity)
{
	const int32 Floor = Cfg.FloorLevel;
	const double Nw = FPlatformTime::Seconds();
	const int32 LastBudget = FMath::Max(0, Cfg.BudgetSteps.Num() - 1);
	auto Note = [this, Nw](const FString& Msg)
	{
		if (Nw - LastNoteT > 10.0)
		{
			LastNoteT = Nw;
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF %s"), *Msg);
		}
	};
	// a costly step up that was followed by a GPU / render-thread overload within its probation: undo it first (v1 rule)
	if (B != EBottleneck::Game && Nw - LastCostlyUpT < Cfg.CostlyProbationS && ForcedLevel == 0)
	{
		const int32 Failed = CostlyNow();
		if (Failed >= 0 && Failed < 5)
		{
			SteadyP90[Failed] = WindowPercentile(SFrame, Cfg.DownPct, FMath::Max(Cfg.DownWindowS, Cfg.SustainS), false);
			SteadyT[Failed] = Nw;
		}
		++CostlyFailures;
		LastCostlyUpT = -1e9;
		CostlyLevel = FMath::Clamp(LastCostlyUpFrom, Floor, TopLevel);
		bCostlyDown = CostlyLevel < TopLevel;
		LastCostlyT = Nw;
		ApplyLevels(FString::Printf(TEXT("down (costly step to %s undone, failure %d, next costly up in %.0f s): %s"), BRPerfImpl::LevelName(Failed), CostlyFailures,
		                            CostlyHold(), *Why));
		return true;
	}
	if (B == EBottleneck::Game)
	{
		// no scalability group saves game-thread time worth a 0.5-2 s switch stall: only the destruction budget
		if (BudgetIdx < LastBudget)
		{
			++BudgetIdx;
			ApplyLevels(TEXT("down (destruction budget; game-thread-bound, quality kept): ") + Why);
			return true;
		}
		Note(TEXT("game-thread-bound at the minimum destruction budget: no quality group saves game-thread time, no change | ") + Why);
		return false;
	}
	if (B == EBottleneck::Render)
	{
		// draw-call groups only (view distance / foliage / landscape); never GI / reflections / shadows / AA / effects
		if (CpuLevel > Floor)
		{
			--CpuLevel;
			ApplyLevels(TEXT("down (render-thread groups: view distance / foliage / landscape): ") + Why);
			return true;
		}
		if (BudgetIdx < LastBudget)
		{
			++BudgetIdx;
			ApplyLevels(TEXT("down (destruction budget; render-thread-bound): ") + Why);
			return true;
		}
		Note(TEXT("render-thread-bound at the floor of its groups and the minimum budget: no change | ") + Why);
		return false;
	}
	// GPU-bound: TSR dynamic resolution first (no switch stall); visual groups only once it is near its minimum
	const float Fr = DynResFraction();
	if (bDynResOn && Fr > Cfg.DynResMinFrac && Severity < 1.6f)
	{
		Note(FString::Printf(TEXT("GPU-bound: dynamic resolution at %.0f %% handles it (groups step below %.0f %%) | %s"), Fr * 100.f, Cfg.DynResMinFrac * 100.f, *Why));
		return false;
	}
	if (GpuLevel > Floor)
	{
		--GpuLevel;
		ApplyLevels(TEXT("down (GPU groups: reflections / post): ") + Why);
		return true;
	}
	// the costly bundle only when far over budget: each of its switches stalls the render thread 1-2 s in this uncooked game
	// (wave 11 soak3: 1583 + 582 ms on the way down, 1464 + 714 ms on the way up a minute later)
	if (CostlyNow() > Floor && Severity >= Cfg.CostlyDownSeverity)
	{
		CostlyToFloor(Nw);
		ApplyLevels(TEXT("down (costly groups: shadows / GI / AA / effects to the floor): ") + Why);
		return true;
	}
	// W12 STUTTER: the destruction budget only when the GPU itself is over the line (pieces cost GPU draws); a GPU-bound frame at
	// ~33 ms with the GPU under it (render thread following the GPU) made the budget flap down / up every ~20 s (wave 11 soak4)
	if (BudgetIdx < LastBudget && LastDownGpuP90 > Cfg.DownMs)
	{
		++BudgetIdx;
		ApplyLevels(TEXT("down (destruction budget at the Medium floor): ") + Why);
		return true;
	}
	Note(TEXT("at the floor (Medium, minimum budget, lowest resolution): no further step | ") + Why);
	return false;
}

bool UBRPerfGovernor::StepUpV2(const FString& Why, float GtP90, float RtP90, float GpuP90)
{
	if (bMemPanic)
	{
		return false;
	}
	// the destruction budget comes back with game-thread headroom while the render thread is clear of the down line
	// W12 STUTTER: and the GPU clear of it too (else a GPU-bound budget step came straight back up and flapped)
	const bool bCpuRoom = GtP90 >= 0.f && GtP90 < Cfg.UpMs && RtP90 >= 0.f && RtP90 < 0.8f * Cfg.DownMs && (GpuP90 < 0.f || GpuP90 < 0.8f * Cfg.DownMs);
	if (BudgetIdx > 0 && bCpuRoom)
	{
		--BudgetIdx;
		ApplyLevels(TEXT("up (destruction budget): ") + Why);
		return true;
	}
	if (ScreenStep > 0 && bCpuRoom)
	{
		--ScreenStep;
		ApplyLevels(TEXT("up (screen percentage): ") + Why);
		return true;
	}
	const int32 Top = AutoTop();
	if (BudgetIdx > 0 || ScreenStep > 0)
	{
		return false;   // the budget / screen steps come back first (they wait for CPU headroom)
	}
	// render-thread groups first (cheap switches: ~25 ms grass regeneration, little GPU cost). Their thread has headroom when
	// its p90 is clear of the down line (0.8 x down.ms): the render thread follows the GPU (dynamic resolution keeps that near
	// its 22 ms budget), so up.ms alone would keep them down for good
	if (CpuLevel < Top && RtP90 >= 0.f && RtP90 < FMath::Max(Cfg.UpMs, 0.8f * Cfg.DownMs))
	{
		++CpuLevel;
		ApplyLevels(TEXT("up (render-thread groups): ") + Why);
		return true;
	}
	// GPU groups / the costly bundle only with GPU headroom: dynamic resolution back at (nearly) native and the GPU p90 under up.ms
	const float Fr = DynResFraction();
	const bool bGpuRoom = (!bDynResOn || Fr < 0.f || Fr >= Cfg.UpGpuFracMin) && (GpuP90 < 0.f || GpuP90 < Cfg.UpMs);
	if (!bGpuRoom)
	{
		return false;
	}
	if (GpuLevel < Top)
	{
		++GpuLevel;
		ApplyLevels(TEXT("up (GPU groups): ") + Why);
		return true;
	}
	const double Nw = FPlatformTime::Seconds();
	const float Hold = FMath::Max(CostlyHold(), Cfg.CostlyUpHoldV2S);   // W11 STUTTER: rare round trips (each switch stalls 1-2 s)
	if (bCostlyDown && CostlyLevel < Top && Nw - FMath::Max(LastCostlyT, LastDownT) >= Hold && Nw - LastCostlyT >= Cfg.CostlyMinGapS && Nw - LastChangeT >= Cfg.CostlyMinGapS)
	{
		const int32 From = CostlyLevel;
		const int32 To = FMath::Min(CostlyLevel + 1, Top);
		if (UpBlockedByCommit(TEXT("costly groups")))
		{
			return false;
		}
		if (To >= 0 && To < 5 && SteadyP90[To] > Cfg.DownMs && Nw - SteadyT[To] < Cfg.LevelMemoryS &&
		    !(LastUpP90 > 0.f && SteadyBaseP90[To] > 0.f && LastUpP90 < Cfg.LevelHeadroomRatio * SteadyBaseP90[To]))
		{
			if (!bCostlySkipLogged)
			{
				bCostlySkipLogged = true;
				UE_LOG(LogBRPerf, Display, TEXT("BRPERF costly up to %s skipped: its p90 was %.1f ms (> %.1f) %.0f s ago"), BRPerfImpl::LevelName(To), SteadyP90[To], Cfg.DownMs,
				       Nw - SteadyT[To]);
			}
			return false;
		}
		bCostlySkipLogged = false;
		if (To >= 0 && To < 5)
		{
			SteadyBaseP90[To] = LastUpP90;
		}
		CostlyLevel = To;
		bCostlyDown = CostlyLevel < TopLevel;
		LastCostlyT = Nw;
		LastCostlyUpT = Nw;
		LastCostlyUpFrom = From;
		ApplyLevels(FString::Printf(TEXT("up (costly groups %s -> %s, hold was %.0f s, failures %d): %s"), BRPerfImpl::LevelName(From), BRPerfImpl::LevelName(To), Hold,
		                            CostlyFailures, *Why));
		return true;
	}
	return false;
}

void UBRPerfGovernor::ApplyDynRes(bool bOn)
{
	IConsoleManager& Cm = IConsoleManager::Get();
	if (bOn)
	{
		const TPair<const TCHAR*, FString> Want[] = {
			{TEXT("r.DynamicRes.OperationMode"), FString(TEXT("2"))},
			{TEXT("r.DynamicRes.FrameTimeBudget"), FString::SanitizeFloat(Cfg.DynResBudgetMs)},
			{TEXT("r.DynamicRes.MinScreenPercentage"), FString::SanitizeFloat(Cfg.DynResMinPct)},
			{TEXT("r.DynamicRes.MaxScreenPercentage"), FString::SanitizeFloat(Cfg.DynResMaxPct)},
		};
		bool bAny = false;
		for (const TPair<const TCHAR*, FString>& Kv : Want)
		{
			IConsoleVariable* V = Cm.FindConsoleVariable(Kv.Key);
			if (!V || BRPerfImpl::PriorityOf(V) > static_cast<uint32>(ECVF_SetByCode))
			{
				continue;   // missing, or set by the user in the console: theirs
			}
			if (!DynResSaved.Contains(Kv.Key))
			{
				DynResSaved.Add(Kv.Key, V->GetString());
			}
			if (V->GetString() != Kv.Value)
			{
				V->Set(*Kv.Value, ECVF_SetByCode);
				bAny = true;
			}
		}
		if (!bDynResOn || bAny)
		{
			UE_LOG(LogBRPerf, Display, TEXT("BRPERF dynamic resolution ON: GPU budget %.1f ms, %.0f-%.0f %% (TSR)"), Cfg.DynResBudgetMs, Cfg.DynResMinPct, Cfg.DynResMaxPct);
		}
		bDynResOn = true;
		return;
	}
	if (!bDynResOn && DynResSaved.Num() == 0)
	{
		return;
	}
	for (const TPair<FString, FString>& Kv : DynResSaved)
	{
		if (IConsoleVariable* V = Cm.FindConsoleVariable(*Kv.Key); V && BRPerfImpl::PriorityOf(V) <= static_cast<uint32>(ECVF_SetByCode))
		{
			V->Set(*Kv.Value, ECVF_SetByCode);
		}
	}
	DynResSaved.Reset();
	bDynResOn = false;
	UE_LOG(LogBRPerf, Display, TEXT("BRPERF dynamic resolution OFF (restored)"));
}

float UBRPerfGovernor::DynResFraction() const
{
	if (!bDynResOn || !GEngine)
	{
		return -1.f;
	}
	FDynamicResolutionStateInfos I;
	GEngine->GetDynamicResolutionCurrentStateInfos(I);
	if (I.Status != EDynamicResolutionStatus::Enabled && I.Status != EDynamicResolutionStatus::DebugForceEnabled)
	{
		return -1.f;
	}
	return I.ResolutionFractionApproximations[GDynamicPrimaryResolutionFraction];
}

float UBRPerfGovernor::TailValue(double Now, float WindowS, int32& OutFrames) const
{
	TArray<float> V;
	V.Reserve(Samples.Num());
	for (int32 I = Samples.Num() - 1; I >= 0; --I)
	{
		const FSample& S = Samples[I];
		if (S.T < Now - WindowS)
		{
			break;
		}
		if (!S.bExcluded)
		{
			V.Add(S.FrameMs);
		}
	}
	OutFrames = V.Num();
	if (V.Num() == 0)
	{
		return -1.f;
	}
	if (!Cfg.bTailLow1)
	{
		return Pct(V, Cfg.TailPct);
	}
	// mean of the slowest 1 % (at least one frame): the "1 % low" the benches report, as a frame time
	V.Sort([](float A, float B) { return A > B; });
	const int32 K = FMath::Max(1, V.Num() / 100);
	double Sum = 0.0;
	for (int32 I = 0; I < K; ++I)
	{
		Sum += V[I];
	}
	return static_cast<float>(Sum / K);
}

bool UBRPerfGovernor::TailStepDown(const FString& Why)
{
	// destruction budget first (CORE scales live pieces / awake bodies / promotions by it: the F1 tail is the render cost of
	// ~1,600 pieces), and only when it is at its minimum the costly quality bundle (its switch itself stalls ~1 s)
	const int32 LastBudget = FMath::Max(0, Cfg.BudgetSteps.Num() - 1);
	if (BudgetIdx < LastBudget)
	{
		++BudgetIdx;
		ApplyLevels(TEXT("down (destruction budget): ") + Why);
		return true;
	}
	if (Cfg.bTailQuality && CostlyNow() > Cfg.FloorLevel)
	{
		CostlyToFloor(FPlatformTime::Seconds());
		ApplyLevels(TEXT("down (budget at its minimum -> costly groups to the floor): ") + Why);
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - LastNoteT > 10.0)
	{
		LastNoteT = Now;
		UE_LOG(LogBRPerf, Display, TEXT("BRPERF tail over budget at the minimum budget%s: no further step | %s"), bCostlyDown ? TEXT(" and costly groups down") : TEXT(""), *Why);
	}
	return false;
}

int32 UBRPerfGovernor::BudgetIndexOf(float Scale) const
{
	int32 Best = 0;
	for (int32 I = 0; I < Cfg.BudgetSteps.Num(); ++I)
	{
		if (FMath::Abs(Cfg.BudgetSteps[I] - Scale) < FMath::Abs(Cfg.BudgetSteps[Best] - Scale))
		{
			Best = I;
		}
	}
	return Best;
}

// ─── status ─────────────────────────────────────────────────────────────────────────────────────────────────────────
FString UBRPerfGovernor::ShortStatus() const
{
	const float F50 = WindowPercentile(SFrame, 50.f, 2.f, true), F90 = WindowPercentile(SFrame, 90.f, 2.f, true);
	const float G90 = WindowPercentile(SGame, 90.f, 2.f, true), R90 = WindowPercentile(SRender, 90.f, 2.f, true), P90 = WindowPercentile(SGpu, 90.f, 2.f, true);
	const float Fr = DynResFraction();
	return FString::Printf(TEXT("%s level %d (gpu %d cpu %d costly %s) screen %d %% res %.0f %% budget %.2f | frame p50 %.1f p90 %.1f | p90 game %.1f render %.1f gpu %.1f ms | %s%s"),
	                       bUserPaused ? TEXT("PAUSED(manual)") : ForcedLevel ? TEXT("FORCED") : bEnabled ? TEXT("auto") : TEXT("off"), GetQualityLevel(), GpuLevel,
	                       CpuLevel, bCostlyDown ? BRPerfImpl::LevelName(CostlyNow()) : TEXT("top"), CurScreenPct, Fr > 0.f ? Fr * 100.f : 100.f, GetBudgetScale(), F50, F90, G90, R90, P90,
	                       BottleneckName(LastBottleneck), Cfg.bV2 ? TEXT(" | v2") : TEXT(" | v1"));
}

FString UBRPerfGovernor::StatusString() const
{
	FString S = TEXT("BRPERF ") + ShortStatus() + TEXT("\n");
	{
		int32 N = 0;
		const float T = TailValue(FPlatformTime::Seconds(), Cfg.TailWindowS, N);
		S += FString::Printf(TEXT("  tail %s: %s %.1f ms over %.0f s (%d frames), down > %.1f, up < %.1f over %.0f s, tail steps %d\n"), Cfg.bTail ? TEXT("on") : TEXT("off"),
		                     Cfg.bTailLow1 ? TEXT("worst-1 % mean") : *FString::Printf(TEXT("p%.1f"), Cfg.TailPct), T, Cfg.TailWindowS, N, Cfg.TailMs, Cfg.TailUpMs,
		                     Cfg.TailUpWindowS, TailSteps);
	}
	S += FString::Printf(TEXT("  costly level %s, failures %d, next costly hold %.0f s; commit proc %.1f GB, free %.1f GB%s\n"), BRPerfImpl::LevelName(CostlyNow()),
	                     CostlyFailures, CostlyHold(), ProcCommitGB, FreeCommitGB, bMemPanic ? TEXT(" (COMMIT PANIC)") : TEXT(""));
	S += FString::Printf(TEXT("  changes %d, hitch frames ignored %d, up-hold x%.0f, gpu timing %s, top level %d, floor %d (%s)\n"), Changes, Hitches, UpHoldMul,
	                     bGpuTiming ? TEXT("yes") : TEXT("no"),
	                     TopLevel, Cfg.FloorLevel, BRPerfImpl::LevelName(Cfg.FloorLevel));
	for (const FGroup& G : Groups)
	{
		S += FString::Printf(TEXT("  sg.%s = %d (start %d, %s track, set by %s)\n"), *G.Name, G.CVar ? G.CVar->GetInt() : -1, G.Start, G.bGpu ? TEXT("gpu") : TEXT("cpu"),
		                     G.CVar ? GetConsoleVariableSetByName(static_cast<EConsoleVariableFlags>(BRPerfImpl::PriorityOf(G.CVar))) : TEXT("?"));
	}
	const int32 N = Timeline.Num();
	for (int32 I = FMath::Max(0, N - 8); I < N; ++I)
	{
		const FEvent& E = Timeline[I];
		S += FString::Printf(TEXT("  t=%.1f s gpu %d cpu %d screen %d budget %.2f | %s\n"), E.WorldT, E.GpuLevel, E.CpuLevel, E.ScreenPct, E.Budget, *E.Reason);
	}
	return S;
}
