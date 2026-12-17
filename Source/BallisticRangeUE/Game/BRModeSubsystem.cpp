// BRModeSubsystem.cpp — W6 MODES: the range-mode manager. Owns the active FBRModeRuntime (Game/Modes/BRMode*.cpp), feeds it
// the shot events, answers the UI (modes, HUD lines, centre prompt, human setup) and implements the br.mode.* console.
#include "Game/BRModeSubsystem.h"
#include "Campaign/BRCampaignTravel.h"   // W14 CORE

#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Game/Modes/BRModeRuntime.h"
#include "Game/Modes/BRModeSupport.h"   // W12 SWEEP
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Weapon/BRShotSubsystem.h"
#include "Campaign/BRCampaignSubsystem.h"   // LEAD wave 13: BRMakeCampaignMode

DEFINE_LOG_CATEGORY_STATIC(LogBRModes, Log, All);

static TAutoConsoleVariable<int32> CVarModeDebugHud(TEXT("br.mode.DebugHud"), 0, TEXT("1 = draw the mode panel / centre prompt with on-screen debug text (until the UI HUD is up)."));

UBRModeSubsystem* UBRModeSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRModeSubsystem>() : nullptr;
}

void UBRModeSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Collection.InitializeDependency(UBRShotSubsystem::StaticClass());
	Collection.InitializeDependency(UBRSpawnSubsystem::StaticClass());
	Super::Initialize(Collection);
	BRBuildModeCatalogue(Modes);
	HumanOptions = BRModes::HumanOptionList();
	if (UBRShotSubsystem* Shots = GetWorld()->GetSubsystem<UBRShotSubsystem>())
	{
		ShotFiredH = Shots->OnShotFired.AddLambda([this](const FBRShotRequest& R) { if (Active.IsValid()) { Active->OnShotFired(R); } });
		ShotFinishedH = Shots->OnShotFinished.AddLambda([this](const FBRShotOutcome& O) { if (Active.IsValid()) { Active->OnShot(O); } });
	}
}

void UBRModeSubsystem::Deinitialize()
{
	if (UBRShotSubsystem* Shots = GetWorld() ? GetWorld()->GetSubsystem<UBRShotSubsystem>() : nullptr)
	{
		Shots->OnShotFired.Remove(ShotFiredH);
		Shots->OnShotFinished.Remove(ShotFinishedH);
	}
	Active.Reset();
	Super::Deinitialize();
}

void UBRModeSubsystem::Tick(float DeltaTime)
{
	UBRSpawnSubsystem* Sp = GetWorld() ? GetWorld()->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	if (!bBooted && Sp && Sp->IsWorldReady())
	{
		bBooted = true;
		// the game starts in Free Range (today's behaviour) unless the menu already asked for something else
		const FName Id = PendingId.IsNone() ? FName("free") : PendingId;
		const TMap<FName, FString> Opts = PendingOpts;
		PendingId = NAME_None;
		PendingOpts.Reset();
		StartMode(Id, Opts);
	}
	BRModes::ResolveHumanStacks(GetWorld());   // W12 SWEEP: no person spawned onto a mode person's head (br.mode.HumanSpotClear)
	if (Active.IsValid())
	{
		Active->Tick(DeltaTime);
		if (CVarModeDebugHud.GetValueOnGameThread() && GEngine)
		{
			TArray<FBRHudLine> L;
			Active->Hud(L);
			int32 K = 0;
			const float Dur = FMath::Max(DeltaTime * 3.0f, 0.1f);
			for (const FBRHudLine& Ln : L)
			{
				GEngine->AddOnScreenDebugMessage(9100 + K++, Dur, Ln.bBig ? FColor::Yellow : Ln.Color.ToFColor(true),
				                                 FString::Printf(TEXT("%s: %s"), *Ln.Label.ToString(), *Ln.Value.ToString()), true, FVector2D(Ln.bBig ? 1.6 : 1.2, Ln.bBig ? 1.6 : 1.2));
			}
			const FText P = Active->Prompt();
			if (!P.IsEmpty())
			{
				GEngine->AddOnScreenDebugMessage(9190, Dur, FColor::Cyan, FString::Printf(TEXT("  >>>  %s  <<<"), *P.ToString()), true, FVector2D(3.0, 3.0));
			}
		}
	}
}

const TArray<FBRModeInfo>& UBRModeSubsystem::GetModes() const { return Modes; }

void UBRModeSubsystem::TeardownActive()
{
	if (Active.IsValid())
	{
		Active->End();
		Active.Reset();
	}
	ActiveMode = NAME_None;
}

void UBRModeSubsystem::SetLayoutPresent(bool bOn)
{
	UBRSpawnSubsystem* Sp = GetWorld() ? GetWorld()->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	if (!Sp || bOn == bLayoutOn)
	{
		return;
	}
	if (bOn)
	{
		Sp->SpawnLayout();
	}
	else
	{
		Sp->Despawn(TEXT("layout"));
	}
	bLayoutOn = bOn;
}

bool UBRModeSubsystem::StartMode(FName Id, const TMap<FName, FString>& Options)
{
	const FBRModeInfo* Info = Modes.FindByPredicate([Id](const FBRModeInfo& M) { return M.Id == Id; });
	// LEAD wave 13 CAMPAIGN: "campaign" is started from the Campaign screens (UBRCampaignSubsystem), never listed in Modes.
	static FBRModeInfo CampaignInfo = []() { FBRModeInfo I; I.Id = "campaign"; I.Name = FText::FromString(TEXT("Campaign")); I.Category = FText::FromString(TEXT("Campaign")); return I; }();
	if (!Info && Id == "campaign")
	{
		Info = &CampaignInfo;
	}
	if (!Info)
	{
		UE_LOG(LogBRModes, Warning, TEXT("StartMode: unknown mode '%s'"), *Id.ToString());
		return false;
	}
	UBRSpawnSubsystem* Sp = GetWorld()->GetSubsystem<UBRSpawnSubsystem>();
	if (!bBooted || !Sp || !Sp->IsWorldReady())
	{
		PendingId = Id;   // the range is still loading: start as soon as it is ready
		PendingOpts = Options;
		return true;
	}
	TeardownActive();
	TMap<FName, FString> Opts;
	for (const FBRModeOption& Op : Info->Options)
	{
		const FString* V = Options.Find(Op.Key);
		Opts.Add(Op.Key, V ? *V : (Op.Values.IsValidIndex(Op.Default) ? Op.Values[Op.Default] : FString()));
	}
	for (const TPair<FName, FString>& KV : Options)   // extra keys (seed=..., test hooks) pass through
	{
		if (!Opts.Contains(KV.Key)) { Opts.Add(KV.Key, KV.Value); }
	}
	TSharedPtr<FBRModeRuntime> Rt;
	if (Id == "free") Rt = BRMakeFreeMode(this, GetWorld(), Opts);
	else if (Id == "drills") Rt = BRMakeDrillMode(this, GetWorld(), Opts);
	else if (Id == "longrange") Rt = BRMakeLongRangeMode(this, GetWorld(), Opts);
	else if (Id == "lab") Rt = BRMakeLabMode(this, GetWorld(), Opts);
	else if (Id == "humans") Rt = BRMakeHumansMode(this, GetWorld(), Opts);
	else if (Id == "demolition") Rt = BRMakeDemolitionMode(this, GetWorld(), Opts);
	else if (Id == "zeroing") Rt = BRMakeZeroingMode(this, GetWorld(), Opts);
	else if (Id == "campaign") Rt = BRMakeCampaignMode(this, GetWorld(), Opts);   // LEAD wave 13 (Campaign/Runtime, CORE)
	if (!Rt.IsValid())
	{
		return false;
	}
	SetLayoutPresent(Id == "free");
	if (UBRShotSubsystem* Shots = GetWorld()->GetSubsystem<UBRShotSubsystem>())
	{
		Shots->ResetRange();   // marks, damage, melons / explosives, water: every mode starts on a clean range
	}
	ActiveMode = Id;
	ActiveOptions = Opts;
	Active = Rt;
	Active->Begin();
	UE_LOG(LogBRModes, Display, TEXT("MODE start %s"), *Id.ToString());
	OnModeChanged.Broadcast(Id);
	return true;
}

void UBRModeSubsystem::RestartMode()
{
	if (ActiveMode.IsNone())
	{
		return;
	}
	const FName Id = ActiveMode;
	const TMap<FName, FString> Opts = ActiveOptions;
	StartMode(Id, Opts);
}

void UBRModeSubsystem::EndMode(bool bShowResults)
{
	if (!Active.IsValid())
	{
		return;
	}
	if (bShowResults && !Active->IsFinished())
	{
		Active->Finish();
	}
	const bool bWasFree = ActiveMode == "free";
	if (bWasFree)
	{
		return;   // Free Range has no end: it stays the idle mode
	}
	if (UBRCampaignTravel::IsLeaving())
	{
		// W14 CORE: a campaign map travel is leaving this world: the mode ends (a mission restores the loadout, wind, combat)
		// and Free Range does not restart here (the next map boots its own)
		const FName Was = ActiveMode;
		TeardownActive();
		UE_LOG(LogBRModes, Display, TEXT("MODE end %s (map travel: no Free Range restart on this map)"), *Was.ToString());
		return;
	}
	StartMode("free", TMap<FName, FString>());
}

FName UBRModeSubsystem::GetActiveMode() const { return ActiveMode; }
const TMap<FName, FString>& UBRModeSubsystem::GetActiveOptions() const { return ActiveOptions; }

void UBRModeSubsystem::GetHudLines(TArray<FBRHudLine>& Out) const
{
	Out.Reset();
	if (Active.IsValid())
	{
		Active->Hud(Out);
	}
}

FText UBRModeSubsystem::GetCenterPrompt() const { return Active.IsValid() ? Active->Prompt() : FText::GetEmpty(); }
const TArray<FBRModeOption>& UBRModeSubsystem::GetHumanOptions() const { return HumanOptions; }

void UBRModeSubsystem::ApplyHumans(const TMap<FName, FString>& Options)
{
	HumanSetup = Options;
	if (Active.IsValid() && Active->ApplyHumans(Options))
	{
		return;
	}
	UE_LOG(LogBRModes, Display, TEXT("ApplyHumans: stored for Free Range (active mode '%s' keeps its own targets)"), *ActiveMode.ToString());
}

bool UBRModeSubsystem::TestPoint(int32 Index, float UCm, float VCm, FVector& Out) const
{
	return Active.IsValid() && Active->TestPoint(Index, UCm, VCm, Out);
}

bool UBRModeSubsystem::HandleKey(const FKey& Key)
{
	if (!Active.IsValid())
	{
		return false;
	}
	if (Active->OnKey(Key))
	{
		return true;
	}
	if (ActiveMode != "free" && Key == EKeys::H)
	{
		RestartMode();   // H restarts the drill / run; Free Range's H (range reset) stays with the character
		return true;
	}
	return false;
}

void UBRModeSubsystem::NotifyFinished(const FBRModeResult& R)
{
	UE_LOG(LogBRModes, Display, TEXT("MODE RESULT %s | %s | score %.3f | %s | newBest=%d | %s | passed=%d"), *R.ModeId.ToString(), *R.Title.ToString(), R.Score,
	       *R.ScoreText.ToString(), R.bNewBest ? 1 : 0, *R.BestText.ToString(), R.bPassed ? 1 : 0);
	for (const FBRHudLine& L : R.Lines)
	{
		UE_LOG(LogBRModes, Display, TEXT("MODE RESULT   %s: %s"), *L.Label.ToString(), *L.Value.ToString());
	}
	OnModeFinished.Broadcast(R);
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
UBRModeSubsystem* Mode(UWorld* W) { return W ? W->GetSubsystem<UBRModeSubsystem>() : nullptr; }

void ParseKv(const TArray<FString>& A, int32 First, TMap<FName, FString>& Out)
{
	for (int32 I = First; I < A.Num(); ++I)
	{
		FString K, V;
		if (A[I].Split(TEXT("="), &K, &V))
		{
			Out.Add(FName(*K), V);
		}
	}
}

void Say(FOutputDevice& Ar, const FString& S)
{
	Ar.Log(*S);
	UE_LOG(LogBRModes, Display, TEXT("%s"), *S);
}

void DumpHud(UBRModeSubsystem* M, FOutputDevice& Ar)
{
	TArray<FBRHudLine> L;
	M->GetHudLines(L);
	Say(Ar, FString::Printf(TEXT("MODE HUD [%s] prompt='%s'"), *M->GetActiveMode().ToString(), *M->GetCenterPrompt().ToString()));
	for (const FBRHudLine& Ln : L)
	{
		Say(Ar, FString::Printf(TEXT("MODE HUD   %s%s: %s"), Ln.bBig ? TEXT("* ") : TEXT(""), *Ln.Label.ToString(), *Ln.Value.ToString()));
	}
}
}

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeStart(TEXT("br.mode.Start"),
	TEXT("br.mode.Start <id> [key=value ...]: starts a range mode (free drills longrange lab humans demolition zeroing) with option values."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRModeSubsystem* M = Mode(W);
		if (!M || A.Num() < 1)
		{
			Say(Ar, TEXT("usage: br.mode.Start <id> [key=value ...]"));
			return;
		}
		TMap<FName, FString> O;
		ParseKv(A, 1, O);
		Say(Ar, FString::Printf(TEXT("br.mode.Start %s -> %s"), *A[0], M->StartMode(FName(*A[0]), O) ? TEXT("ok") : TEXT("unknown mode")));
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeEnd(TEXT("br.mode.End"), TEXT("br.mode.End [results]: ends the mode (results = also produce its result)."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRModeSubsystem* M = Mode(W))
		{
			M->EndMode(A.Num() > 0);
			Say(Ar, FString::Printf(TEXT("br.mode.End -> active '%s'"), *M->GetActiveMode().ToString()));
		}
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeStatus(TEXT("br.mode.Status"), TEXT("br.mode.Status: active mode and options."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRModeSubsystem* M = Mode(W))
		{
			FString S = FString::Printf(TEXT("MODE status: '%s'"), *M->GetActiveMode().ToString());
			for (const TPair<FName, FString>& KV : M->GetActiveOptions())
			{
				S += FString::Printf(TEXT(" %s=%s"), *KV.Key.ToString(), *KV.Value);
			}
			Say(Ar, S);
			for (const FBRModeInfo& I : M->GetModes())
			{
				Say(Ar, FString::Printf(TEXT("MODE list %s | %s | %s | %d options | %s"), *I.Id.ToString(), *I.Name.ToString(), *I.Category.ToString(), I.Options.Num(), *I.Description.ToString()));
			}
		}
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeHud(TEXT("br.mode.Hud"), TEXT("br.mode.Hud: logs the mode panel lines and the centre prompt."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRModeSubsystem* M = Mode(W))
		{
			DumpHud(M, Ar);
		}
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeHumans(TEXT("br.mode.Humans"), TEXT("br.mode.Humans [count=N band=7-15|15-30|30-100|mixed variants=mixed|male|female|m01.. arrangement=row|staggered|random seed=N]"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRModeSubsystem* M = Mode(W))
		{
			TMap<FName, FString> O;
			ParseKv(A, 0, O);
			M->ApplyHumans(O);
			Say(Ar, TEXT("br.mode.Humans applied"));
		}
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeKey(TEXT("br.mode.Key"), TEXT("br.mode.Key <key name, e.g. H or Enter>: sends the key through UBRModeSubsystem::HandleKey."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRModeSubsystem* M = Mode(W); M && A.Num() > 0)
		{
			Say(Ar, FString::Printf(TEXT("br.mode.Key %s -> consumed=%d"), *A[0], M->HandleKey(FKey(*A[0])) ? 1 : 0));
		}
	}));

// br.mode.Fire <gun> <targetIndex> [uCm vCm]: test helper. Fires the gun from the player's eye at the mode's target Index
// (drill target, long-range plate (0 = current), zeroing paper, human in the lab / lanes, demolition object).
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GModeFire(TEXT("br.mode.Fire"), TEXT("br.mode.Fire <gun> <targetIndex> [uCm vCm]: fires at the active mode's target (test helper)."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRModeSubsystem* M = Mode(W);
		if (!M || A.Num() < 2)
		{
			Say(Ar, TEXT("usage: br.mode.Fire <gun> <targetIndex> [uCm vCm]"));
			return;
		}
		FVector P;
		if (!M->TestPoint(FCString::Atoi(*A[1]), A.Num() > 2 ? FCString::Atof(*A[2]) : 0.0f, A.Num() > 3 ? FCString::Atof(*A[3]) : 0.0f, P))
		{
			Say(Ar, TEXT("br.mode.Fire: no such target"));
			return;
		}
		const FVector E = BRModes::PlayerEye(W) - FVector(0, 0, 3.0);
		GEngine->Exec(W, *FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], E.X, E.Y, E.Z, P.X, P.Y, P.Z));
	}));
