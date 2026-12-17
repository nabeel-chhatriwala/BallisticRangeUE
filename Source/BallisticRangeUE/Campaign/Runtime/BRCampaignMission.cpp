// BRCampaignMission.cpp — W13 CORE: the "campaign" range mode. Interprets Config/BRData/Campaign/missions/<id>.json
// (SCHEMA.md): actors (spawned through UBRSpawnSubsystem, armed through UBRHostileComponent::Arm, speakers bound on
// UBRCampaignDialogue), phases (do / on / next), every action verb and condition, objectives, timers, qualification courses
// (scored from the target geometry like the Drills mode), the use-of-force judgment of every player hit on a person (state at
// the trigger pull, over-penetration included), fail rules and the end flow (FBRDebriefInfo -> OnMissionEnded).
#include "Campaign/Runtime/BRCampaignRuntime.h"

#include "Boom/BRBoomBehaviours.h"
#include "Boom/BRBoomSubsystem.h"
#include "Campaign/BRCampaignDialogue.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/BRCampaignTravel.h"   // W14 CORE
#include "Components/CapsuleComponent.h"   // W14 CORE
#include "Data/BRMapProfile.h"   // W14 CORE
#include "GameFramework/Character.h"   // W14 CORE
#include "GameFramework/CharacterMovementComponent.h"   // W14 CORE
#include "GameFramework/PlayerStart.h"   // W14 CORE
#include "Campaign/BRPlayerAgentComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonValue.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Game/BRLoadoutSubsystem.h"
#include "Game/BRModeSubsystem.h"
#include "Game/Modes/BRModeSupport.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Human/BRHostileComponent.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanTarget.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "LandscapeProxy.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Sound/SoundBase.h"
#include "UI/BRGameFlowSubsystem.h"
#include "Weapon/BRRangeTargets.h"
#include "Weapon/BRShotSubsystem.h"
#include "Weapon/BRWeaponCharacter.h"

namespace BRCampMis
{
FString JStr(const TSharedPtr<FJsonObject>& O, const TCHAR* K, const FString& Def = FString())
{
	if (O.IsValid())
	{
		if (const TSharedPtr<FJsonValue> V = O->TryGetField(K))
		{
			if (V->Type == EJson::String) { return V->AsString(); }
			if (V->Type == EJson::Number)
			{
				const double D = V->AsNumber();
				return FMath::IsNearlyEqual(D, FMath::RoundToDouble(D)) && FMath::Abs(D) < 1e15 ? FString::Printf(TEXT("%lld"), static_cast<int64>(FMath::RoundToDouble(D))) : FString::SanitizeFloat(D);
			}
			if (V->Type == EJson::Boolean) { return V->AsBool() ? TEXT("true") : TEXT("false"); }
		}
	}
	return Def;
}
double JNum(const TSharedPtr<FJsonObject>& O, const TCHAR* K, double Def)
{
	if (O.IsValid())
	{
		if (const TSharedPtr<FJsonValue> V = O->TryGetField(K))
		{
			if (V->Type == EJson::Number) { return V->AsNumber(); }
			if (V->Type == EJson::String) { return FCString::Atod(*V->AsString()); }
			if (V->Type == EJson::Boolean) { return V->AsBool() ? 1.0 : 0.0; }
		}
	}
	return Def;
}
bool JBool(const TSharedPtr<FJsonObject>& O, const TCHAR* K, bool Def)
{
	if (O.IsValid())
	{
		if (const TSharedPtr<FJsonValue> V = O->TryGetField(K))
		{
			if (V->Type == EJson::Boolean) { return V->AsBool(); }
			if (V->Type == EJson::Number) { return V->AsNumber() != 0.0; }
			if (V->Type == EJson::String) { return V->AsString().ToBool(); }
		}
	}
	return Def;
}
TSharedPtr<FJsonObject> JObj(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TSharedPtr<FJsonObject>* P = nullptr;
	return (O.IsValid() && O->TryGetObjectField(K, P) && P) ? *P : nullptr;
}
const TArray<TSharedPtr<FJsonValue>>* JArr(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
	return (O.IsValid() && O->TryGetArrayField(K, P)) ? P : nullptr;
}
FString ValStr(const TSharedPtr<FJsonValue>& V)
{
	if (!V.IsValid()) { return FString(); }
	if (V->Type == EJson::String) { return V->AsString(); }
	if (V->Type == EJson::Number)
	{
		const double D = V->AsNumber();
		return FMath::IsNearlyEqual(D, FMath::RoundToDouble(D)) ? FString::Printf(TEXT("%lld"), static_cast<int64>(FMath::RoundToDouble(D))) : FString::SanitizeFloat(D);
	}
	if (V->Type == EJson::Boolean) { return V->AsBool() ? TEXT("1") : TEXT("0"); }
	return FString();
}
/** A string or an array of strings. */
TArray<FString> StrList(const TSharedPtr<FJsonValue>& V)
{
	TArray<FString> Out;
	if (!V.IsValid()) { return Out; }
	if (V->Type == EJson::Array)
	{
		for (const TSharedPtr<FJsonValue>& E : V->AsArray()) { if (E.IsValid()) { Out.Add(ValStr(E)); } }
	}
	else
	{
		Out.Add(ValStr(V));
	}
	return Out;
}
const TCHAR* RoleName(EBRCampaignRole R)
{
	switch (R)
	{
	case EBRCampaignRole::Civilian: return TEXT("civilian");
	case EBRCampaignRole::Vip: return TEXT("vip");
	case EBRCampaignRole::Agent: return TEXT("agent");
	case EBRCampaignRole::Suspect: return TEXT("suspect");
	case EBRCampaignRole::Hostile: return TEXT("hostile");
	default: return TEXT("none");
	}
}
bool ParseRole(const FString& S, EBRCampaignRole& Out)
{
	if (S == TEXT("civilian")) { Out = EBRCampaignRole::Civilian; return true; }
	if (S == TEXT("vip")) { Out = EBRCampaignRole::Vip; return true; }
	if (S == TEXT("agent")) { Out = EBRCampaignRole::Agent; return true; }
	if (S == TEXT("suspect")) { Out = EBRCampaignRole::Suspect; return true; }
	if (S == TEXT("hostile")) { Out = EBRCampaignRole::Hostile; return true; }
	if (S == TEXT("none")) { Out = EBRCampaignRole::None; return true; }
	return false;
}
const TCHAR* ThreatName(EBRThreatState S)
{
	switch (S)
	{
	case EBRThreatState::Unarmed: return TEXT("Unarmed");
	case EBRThreatState::Concealed: return TEXT("Concealed");
	case EBRThreatState::LowReady: return TEXT("LowReady");
	case EBRThreatState::Telegraph: return TEXT("Telegraph");
	case EBRThreatState::Drawing: return TEXT("Drawing");
	case EBRThreatState::Aiming: return TEXT("Aiming");
	case EBRThreatState::Firing: return TEXT("Firing");
	case EBRThreatState::StandingDown: return TEXT("StandingDown");
	case EBRThreatState::Surrendered: return TEXT("Surrendered");
	case EBRThreatState::Disarmed: return TEXT("Disarmed");
	case EBRThreatState::Down: return TEXT("Down");
	}
	return TEXT("?");
}
const TCHAR* RulingName(EBRRuling R)
{
	switch (R)
	{
	case EBRRuling::Justified: return TEXT("Justified");
	case EBRRuling::JustifiedLate: return TEXT("JustifiedLate");
	case EBRRuling::Premature: return TEXT("Premature");
	case EBRRuling::Surrendered: return TEXT("Surrendered");
	case EBRRuling::Excessive: return TEXT("Excessive");
	case EBRRuling::Civilian: return TEXT("Civilian");
	case EBRRuling::Agent: return TEXT("Agent");
	case EBRRuling::Vip: return TEXT("Vip");
	}
	return TEXT("?");
}
bool ParseHumanState(const FString& S, EBRHumanState& Out)
{
	const FString L = S.ToLower();
	if (L == TEXT("calm")) { Out = EBRHumanState::Calm; return true; }
	if (L == TEXT("alert")) { Out = EBRHumanState::Alert; return true; }
	if (L == TEXT("afraid")) { Out = EBRHumanState::Afraid; return true; }
	if (L == TEXT("surrender")) { Out = EBRHumanState::Surrender; return true; }
	if (L == TEXT("plead")) { Out = EBRHumanState::Pleading; return true; }
	if (L == TEXT("flee")) { Out = EBRHumanState::Fleeing; return true; }
	if (L == TEXT("cower")) { Out = EBRHumanState::Cowering; return true; }
	return false;
}
APawn* PlayerPawn(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	return Pc ? Pc->GetPawn() : nullptr;
}
float YawTo(const FVector& From, const FVector& To)
{
	const FVector2D D(To.X - From.X, To.Y - From.Y);
	return D.SizeSquared() < 1.0 ? 0.0f : FMath::RadiansToDegrees(FMath::Atan2(D.Y, D.X));
}
// the verbs (SCHEMA.md "Actions" + CORE "Additions"), in priority order when an object carries two of them
const TCHAR* const GVerbs[] = {
	TEXT("say"), TEXT("wait"), TEXT("wait_lines"), TEXT("wait_until"), TEXT("spawn"), TEXT("spawn_group"), TEXT("despawn"), TEXT("despawn_group"),
	TEXT("objective"), TEXT("complete"), TEXT("fail_objective"), TEXT("progress"), TEXT("threat"), TEXT("surrender"), TEXT("hold"),
	TEXT("release"), TEXT("target"), TEXT("move"), TEXT("state"), TEXT("hold_prop"), TEXT("flag"), TEXT("stat"), TEXT("timer"),
	TEXT("timer_stop"), TEXT("prompt"), TEXT("toast"), TEXT("tone"), TEXT("course"), TEXT("loadout"), TEXT("teleport"), TEXT("wind"),
	TEXT("boom"), TEXT("sound"), TEXT("combat"), TEXT("range_reset"), TEXT("end"), TEXT("go"), TEXT("log"), TEXT("command"), TEXT("spotter"),
};
FString VerbOf(const TSharedPtr<FJsonObject>& Act, int32* OutCount = nullptr)
{
	FString Best;
	int32 N = 0;
	if (!Act.IsValid())
	{
		if (OutCount) { *OutCount = 0; }
		return Best;
	}
	for (const TCHAR* V : GVerbs)
	{
		if (Act->HasField(V))
		{
			if (Best.IsEmpty()) { Best = V; }
			++N;
		}
	}
	if (OutCount) { *OutCount = N; }
	return Best;
}
}

// W13 CORE (LEAD 21:12): staggered person spawns. People from "spawn" / "spawn_group" / auto actors wait in a queue and spawn one
// per br.campaign.SpawnGapFrames frames through W12 STUTTER's split build (Human/BRHumanTarget.cpp: body + sections first, the
// area components a few per frame, hidden until done; the next person waits while one is still building), props at once.
static TAutoConsoleVariable<int32> CVarBRCampSpawnStagger(TEXT("br.campaign.SpawnStagger"), 1,
	TEXT("W13 CORE: 1 = mission people spawn one at a time (queue + the W12 split build); 0 = all in the frame of the action (old)."));
static TAutoConsoleVariable<int32> CVarBRCampSpawnGap(TEXT("br.campaign.SpawnGapFrames"), 2,
	TEXT("W13 CORE: frames between two staggered mission people (at least 1; the next one also waits for the previous build)."));
extern bool GBRHumanSplitSpawn;          // Human/BRHumanTarget.cpp (W12 STUTTER): the next human BeginPlay builds over several frames
extern int32 GBRHumanBuildsInFlight;     // ... humans still building their sections / components
extern uint64 GBRHumanBuildLastStepFrame;

namespace BRCampMis
{
/** Every name in a course / spotter "targets" list anywhere in the mission (they get the shot card's target tag). */
void CollectTargetNames(const TSharedPtr<FJsonValue>& V, TSet<FName>& Out)
{
	if (!V.IsValid()) { return; }
	if (V->Type == EJson::Array)
	{
		for (const TSharedPtr<FJsonValue>& E : V->AsArray()) { CollectTargetNames(E, Out); }
		return;
	}
	if (V->Type != EJson::Object) { return; }
	const TSharedPtr<FJsonObject> O = V->AsObject();
	for (const TCHAR* K : {TEXT("course"), TEXT("spotter")})
	{
		if (const TSharedPtr<FJsonObject> C = JObj(O, K))
		{
			for (const FString& N : StrList(C->TryGetField(TEXT("targets")))) { Out.Add(FName(*N)); }
		}
	}
	for (const auto& KV : O->Values) { CollectTargetNames(KV.Value, Out); }
}
}

// exported for the validator (BRCampaignValidate.cpp)
void BRCampaignVerbList(TArray<FString>& Out)
{
	for (const TCHAR* V : BRCampMis::GVerbs) { Out.Add(V); }
}
FString BRCampaignVerbOf(const TSharedPtr<FJsonObject>& Act, int32* OutCount) { return BRCampMis::VerbOf(Act, OutCount); }

// ─── lifetime ───────────────────────────────────────────────────────────────────────────────────────────────────────
FBRCampaignMission::FBRCampaignMission(UBRModeSubsystem* InSub, UWorld* InWorld, const TMap<FName, FString>& InOpts)
	: FBRModeRuntime(InSub, InWorld, FName("campaign"), InOpts)
{
}

FBRCampaignMission::~FBRCampaignMission()
{
	if (FBRCampaignRuntime* R = Rt(); R && R->Active == this)
	{
		R->Active = nullptr;
	}
}

UBRCampaignSubsystem* FBRCampaignMission::Camp() const { return World ? World->GetSubsystem<UBRCampaignSubsystem>() : nullptr; }
FBRCampaignRuntime* FBRCampaignMission::Rt() const { return FBRCampaignRuntime::Of(World); }

void FBRCampaignMission::WarnOnce(const FString& Key, const FString& Msg)
{
	if (!WarnedOnce.Contains(Key))
	{
		WarnedOnce.Add(Key);
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN %s: %s"), *MissionId.ToString(), *Msg);
	}
}

double FBRCampaignMission::MissionTime() const { return bBegun ? Now() - MissionT0 : 0.0; }

void FBRCampaignMission::Begin()
{
	using namespace BRCampMis;
	FBRCampaignRuntime* R = Rt();
	MissionId = FName(*O(TEXT("mission")));
	Difficulty = FMath::Clamp(FCString::Atoi(*O(TEXT("difficulty"), TEXT("1"))), 0, 2);
	if (R)
	{
		R->Active = this;
	}
	bBegun = true;
	MissionT0 = Now();
	for (const TCHAR* K : {TEXT("civ_hits"), TEXT("unjustified"), TEXT("premature"), TEXT("surrendered_hits"), TEXT("excessive"), TEXT("agent_hits"),
	                       TEXT("player_hits"), TEXT("threats_before_fire"), TEXT("shots"), TEXT("hits"), TEXT("justified"), TEXT("justified_late")})
	{
		Stats.Add(K, 0.0);
	}
	FString Err;
	M = R ? R->LoadMission(MissionId, &Err) : nullptr;
	if (!M.IsValid())
	{
		UE_LOG(LogBRCampaignCore, Error, TEXT("BRCAMPAIGN mission %s cannot start: %s"), *MissionId.ToString(), R ? *Err : TEXT("no campaign subsystem"));
		Title = FText::FromString(MissionId.ToString());
		EndMission(false, FString::Printf(TEXT("Mission data missing (%s)."), *MissionId.ToString()), FString());
		return;
	}
	Title = FText::FromString(JStr(M, TEXT("title"), MissionId.ToString()));
	Score = R->ScoreConfig(M);
	SetupFrame();   // W14 CORE: "post" frame
	R->PreloadMission(MissionId);   // usually already running since the briefing (GetBriefing)
	// The mission clock is held at zero during map travel. The async load budget
	// must still expire so the spawn queue can drain behind the loading screen.
	SpawnPreloadDeadline = FPlatformTime::Seconds() + 5.0;
	int32 Attempts = 1;
	if (const TSharedPtr<FJsonObject> Ms = R->MissionSave(MissionId, false)) { Attempts = static_cast<int32>(JNum(Ms, TEXT("attempts"), 1.0)); }
	const FString SeedOpt = O(TEXT("seed"));
	Rng.Initialize(SeedOpt.IsEmpty() ? static_cast<int32>(GetTypeHash(MissionId.ToString()) ^ (Attempts * 7919)) : FCString::Atoi(*SeedOpt));

	if (UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World))
	{
		Dl->StopAll();
		Dl->ResetMission();
	}
	// loadout (the player's own one is restored at the end)
	ApplyLoadoutJson(JObj(M, TEXT("loadout")));
	// environment
	if (const TSharedPtr<FJsonObject> Env = JObj(M, TEXT("env")))
	{
		if (UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>())
		{
			SavedWind = Sh->WindSpeedMs;
			SavedWindFrom = Sh->WindFromDeg;
			SavedGust = Sh->Gust;
			bWindSaved = true;
			Sh->WindSpeedMs = static_cast<float>(JNum(Env, TEXT("wind"), Sh->WindSpeedMs));
			Sh->WindFromDeg = static_cast<float>(JNum(Env, TEXT("windFrom"), Sh->WindFromDeg));
			Sh->Gust = static_cast<float>(JNum(Env, TEXT("gust"), Sh->Gust));
		}
		if (JBool(Env, TEXT("layout"), false) && Sub)
		{
			Sub->SetLayoutPresent(true);
		}
	}
	// the player's start
	{
		const TSharedPtr<FJsonObject> S = JObj(M, TEXT("start"));
		FVector P(St.X, St.Y, 0.0);
		if (S.IsValid() && S->HasField(TEXT("at")))
		{
			FString E;
			if (!ResolvePos(S->TryGetField(TEXT("at")), P, &E)) { WarnOnce(TEXT("start"), FString::Printf(TEXT("start.at: %s"), *E)); P = FVector(St.X, St.Y, 0.0); }
		}
		MovePlayerTo(P, static_cast<float>(JNum(S, TEXT("yaw"), 0.0)), static_cast<float>(JNum(S, TEXT("pitch"), 0.0)));   // W14 CORE (post frame, fresh world)
	}
	if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World))
	{
		Pa->ResetVitals(-1.0f);
		Pa->SetCombatEnabled(JBool(M, TEXT("combat"), false));
		Pa->SetCommandRadius(static_cast<float>(JNum(M, TEXT("commandRadius"), 40.0)));   // the tower loudhailer (LEAD 18:40)
		LastCmdSeen = Pa->GetLastCommandTime();
	}
	if (UBRCampaignSubsystem* C = Camp())
	{
		HHostileShot = C->OnHostileShot.AddRaw(this, &FBRCampaignMission::OnHostileShotEv);
		HPlayerHit = C->OnPlayerHit.AddRaw(this, &FBRCampaignMission::OnPlayerHitEv);
	}
	if (const TArray<TSharedPtr<FJsonValue>>* F = JArr(M, TEXT("fail"))) { FailRules = *F; }
	bDefaultFails = JBool(M, TEXT("defaultFails"), true);

	ParseActors();
	BRCampMis::CollectTargetNames(M->TryGetField(TEXT("phases")), TargetNames);
	for (FActorRt& A : Actors)
	{
		if (A.bAuto)
		{
			SpawnActor(A, TEXT("auto"));
		}
	}
	if (const TArray<TSharedPtr<FJsonValue>>* Ph = JArr(M, TEXT("phases")))
	{
		for (const TSharedPtr<FJsonValue>& V : *Ph)
		{
			const TSharedPtr<FJsonObject>* Po = nullptr;
			if (V.IsValid() && V->TryGetObject(Po) && Po)
			{
				const FString Id = JStr(*Po, TEXT("id"), FString::Printf(TEXT("#%d"), Phases.Num()));
				PhaseIndex.Add(Id, Phases.Add(*Po));
			}
		}
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN BEGIN %s '%s' difficulty %d seed-attempt %d: %d actors, %d phases, combat %d"), *MissionId.ToString(), *Title.ToString(), Difficulty,
	       Attempts, Actors.Num(), Phases.Num(), JBool(M, TEXT("combat"), false) ? 1 : 0);
	if (UBRCampaignSubsystem* C = Camp())
	{
		C->OnMissionStarted.Broadcast(MissionId);
	}
	const FString StartPhase = O(TEXT("phase"));
	int32 First = Phases.Num() > 0 ? 0 : INDEX_NONE;
	if (!StartPhase.IsEmpty())
	{
		if (const int32* I = PhaseIndex.Find(StartPhase)) { First = *I; }
		else { WarnOnce(TEXT("phaseopt"), FString::Printf(TEXT("phase=%s: no such phase, starting at the first"), *StartPhase)); }
	}
	if (First == INDEX_NONE)
	{
		WarnOnce(TEXT("nophases"), TEXT("the mission has no phases"));
		return;
	}
	PendingGo = First;
	PendingGoWhy = TEXT("start");
	if (UBRCampaignTravel::IsHolding(World))
	{
		// W14 CORE: begun behind the loading screen (fresh map): the people spawn now, the first phase and the mission clock
		// start when the travel releases the world (TickInner)
		bHeld = true;
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN %s held behind the loading screen (%d people queued)"), *MissionId.ToString(), SpawnQueue.Num());
		return;
	}
	while (PendingGo != INDEX_NONE && !bEnded && PhaseChangesThisTick < 16)
	{
		const int32 I = PendingGo;
		PendingGo = INDEX_NONE;
		++PhaseChangesThisTick;
		EnterPhase(I, PendingGoWhy);
		StepRunners();
	}
}

void FBRCampaignMission::End()
{
	SpawnQueue.Reset();
	if (SpawnWinUntil >= 0.0)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN SPAWNPERF %s [%s] stagger %d: %d people, worst frame %.1f ms, %d frames > 33 ms of %d (cut by the mission end)"), *MissionId.ToString(),
		       *SpawnWinWhere, CVarBRCampSpawnStagger.GetValueOnGameThread(), SpawnWinPeople, SpawnWinMaxMs, SpawnWinSlow, SpawnWinFrames);
		SpawnWinUntil = -1.0;
	}
	if (UBRCampaignSubsystem* C = Camp())
	{
		C->OnHostileShot.Remove(HHostileShot);
		C->OnPlayerHit.Remove(HPlayerHit);
	}
	UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World);
	for (FActorRt& A : Actors)
	{
		if (ABRHumanTarget* H = Cast<ABRHumanTarget>(A.Actor.Get()))
		{
			H->OnDeath.Remove(A.HDeath);
		}
	}
	if (Dl)
	{
		Dl->StopAll();
		Dl->ResetMission();
	}
	if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World))
	{
		Pa->SetCombatEnabled(false);
		Pa->ResetVitals(-1.0f);
		Pa->SetCommandRadius(40.0f);
	}
	RestorePlayerLoadout();
	if (bWindSaved)
	{
		if (UBRShotSubsystem* Sh = World ? World->GetSubsystem<UBRShotSubsystem>() : nullptr)
		{
			Sh->WindSpeedMs = SavedWind;
			Sh->WindFromDeg = SavedWindFrom;
			Sh->Gust = SavedGust;
		}
		bWindSaved = false;
	}
	FBRModeRuntime::End();   // despawns every actor / post this mission spawned (Props)
	if (bBegun && !bEnded)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN ABORT %s at mt=%.1f (phase %s)"), *MissionId.ToString(), MissionTime(),
		       Phases.IsValidIndex(PhaseIdx) ? *BRCampMis::JStr(Phases[PhaseIdx], TEXT("id")) : TEXT("-"));
	}
	bEnded = true;
	if (FBRCampaignRuntime* R = Rt(); R && R->Active == this)
	{
		R->Active = nullptr;
	}
}

// ─── loadout ────────────────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::ApplyLoadoutJson(const TSharedPtr<FJsonObject>& L)
{
	using namespace BRCampMis;
	const TArray<TSharedPtr<FJsonValue>>* Slots = JArr(L, TEXT("slots"));
	UBRLoadoutSubsystem* Lo = UBRLoadoutSubsystem::Get(World);
	if (!Slots || !Lo)
	{
		return;
	}
	if (!bLoadoutApplied)
	{
		SavedLoadout = Lo->GetLoadout();
		const FString Path = FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("loadout.json");
		bSavedLoadoutFile = FFileHelper::LoadFileToString(SavedLoadoutFile, *Path);
		if (FBRCampaignRuntime* R = Rt(); R && R->Save.IsValid())
		{
			// crash safety: the player's own loadout, restored by the next game start if this one dies mid-mission
			TSharedPtr<FJsonObject> B = MakeShared<FJsonObject>();
			B->SetStringField(TEXT("file"), bSavedLoadoutFile ? SavedLoadoutFile : FString());
			B->SetNumberField(TEXT("hadFile"), bSavedLoadoutFile ? 1 : 0);
			TArray<TSharedPtr<FJsonValue>> Arr;
			for (const FBRLoadoutSlot& S : SavedLoadout.Slots)
			{
				TSharedPtr<FJsonObject> So = MakeShared<FJsonObject>();
				So->SetStringField(TEXT("gun"), S.Gun.ToString());
				So->SetStringField(TEXT("optic"), S.Optic.IsNone() ? FString() : S.Optic.ToString());
				So->SetStringField(TEXT("ammo"), S.Ammo.IsNone() ? FString() : S.Ammo.ToString());
				So->SetNumberField(TEXT("zero"), S.ZeroM);
				Arr.Add(MakeShared<FJsonValueObject>(So));
			}
			B->SetArrayField(TEXT("slots"), Arr);
			R->Save->SetObjectField(TEXT("loadoutBackup"), B);
			R->WriteSave();
		}
		bLoadoutApplied = true;
	}
	FBRLoadout New;
	FString Desc;
	for (const TSharedPtr<FJsonValue>& V : *Slots)
	{
		const TSharedPtr<FJsonObject>* So = nullptr;
		if (!V.IsValid() || !V->TryGetObject(So) || !So) { continue; }
		FBRLoadoutSlot S;
		S.Gun = FName(*JStr(*So, TEXT("gun")));
		const FString Op = JStr(*So, TEXT("optic")), Am = JStr(*So, TEXT("ammo"));
		S.Optic = Op.IsEmpty() ? NAME_None : FName(*Op);
		S.Ammo = Am.IsEmpty() ? NAME_None : FName(*Am);
		S.ZeroM = static_cast<int32>(JNum(*So, TEXT("zero"), 0.0));
		if (!Lo->FindGun(S.Gun)) { WarnOnce(TEXT("gun_") + S.Gun.ToString(), FString::Printf(TEXT("loadout: unknown gun '%s'"), *S.Gun.ToString())); }
		New.Slots.Add(S);
		Desc += FString::Printf(TEXT(" %s/%s/%s/%d"), *S.Gun.ToString(), *S.Optic.ToString(), *S.Ammo.ToString(), S.ZeroM);
	}
	if (New.Slots.Num() > 0)
	{
		Lo->SetLoadout(New);
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN loadout:%s (the player's own %d slots kept for the end)"), *Desc, SavedLoadout.Slots.Num());
	}
}

void FBRCampaignMission::RestorePlayerLoadout()
{
	if (!bLoadoutApplied)
	{
		return;
	}
	bLoadoutApplied = false;
	if (UBRLoadoutSubsystem* Lo = UBRLoadoutSubsystem::Get(World))
	{
		Lo->SetLoadout(SavedLoadout);
	}
	// SetLoadout rewrote the file: put the player's own file back byte for byte
	const FString Path = FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("loadout.json");
	if (bSavedLoadoutFile) { FFileHelper::SaveStringToFile(SavedLoadoutFile, *Path); }
	else { IFileManager::Get().Delete(*Path); }
	if (FBRCampaignRuntime* R = Rt(); R && R->Save.IsValid())
	{
		R->Save->RemoveField(TEXT("loadoutBackup"));
		R->WriteSave();
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN loadout restored (%d slots)"), SavedLoadout.Slots.Num());
}

// ─── actors ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::ParseActors()
{
	using namespace BRCampMis;
	const TSharedPtr<FJsonObject> Ao = JObj(M, TEXT("actors"));
	if (!Ao.IsValid())
	{
		return;
	}
	for (const auto& KV : Ao->Values)
	{
		const FString Key(*KV.Key);
		const TSharedPtr<FJsonObject>* So = nullptr;
		if (Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetObject(So) || !So) { continue; }
		FActorRt A;
		A.Name = FName(*Key);
		A.Spec = *So;
		A.SpawnId = FName(*JStr(A.Spec, TEXT("spawn")));
		const FBRSpawnDef* Def = BRData::FindSpawnable(A.SpawnId);
		const FString Cls = Def ? BRData::Str(Def->Json, TEXT("shape.class")) : FString();
		A.bPerson = Cls.Contains(TEXT("BRHumanTarget")) || A.SpawnId.ToString().StartsWith(TEXT("human"));
		const FString RoleS = JStr(A.Spec, TEXT("role"), A.bPerson ? TEXT("civilian") : TEXT("none"));
		if (!ParseRole(RoleS.ToLower(), A.Role))
		{
			WarnOnce(TEXT("role_") + Key, FString::Printf(TEXT("actor %s: unknown role '%s' (civilian)"), *Key, *RoleS));
			A.Role = A.bPerson ? EBRCampaignRole::Civilian : EBRCampaignRole::None;
		}
		A.Label = JStr(A.Spec, TEXT("label"), Key);
		const FString Sp = JStr(A.Spec, TEXT("speaker"));
		A.Speaker = Sp.IsEmpty() ? NAME_None : FName(*Sp);
		const FString Gr = JStr(A.Spec, TEXT("group"));
		A.Group = Gr.IsEmpty() ? NAME_None : FName(*Gr);
		A.bAuto = JBool(A.Spec, TEXT("auto"), true);
		ActorIndex.Add(Key.ToLower(), Actors.Add(A));
	}
}

FBRCampaignMission::FActorRt* FBRCampaignMission::FindRt(const FString& Name)
{
	if (const int32* I = ActorIndex.Find(Name.ToLower()))
	{
		return &Actors[*I];
	}
	if (Name.Equals(TEXT("vip"), ESearchCase::IgnoreCase))
	{
		for (FActorRt& A : Actors) { if (A.Role == EBRCampaignRole::Vip) { return &A; } }
	}
	return nullptr;
}

const FBRCampaignMission::FActorRt* FBRCampaignMission::FindRt(const FString& Name) const
{
	return const_cast<FBRCampaignMission*>(this)->FindRt(Name);
}

void FBRCampaignMission::Select(const FString& SelIn, TArray<FActorRt*>& Out)
{
	const FString Sel = SelIn.TrimStartAndEnd();
	FString K, V;
	if (Sel.Split(TEXT("="), &K, &V))
	{
		K = K.TrimStartAndEnd().ToLower();
		V = V.TrimStartAndEnd();
		for (FActorRt& A : Actors)
		{
			if (!A.bSpawnedOnce && !A.bQueued) { continue; }   // role= / group= skip actors that never entered the mission (queued ones count: not down yet)
			if (K == TEXT("role") && V.Equals(BRCampMis::RoleName(A.Role), ESearchCase::IgnoreCase)) { Out.Add(&A); }
			else if (K == TEXT("group") && A.Group == FName(*V)) { Out.Add(&A); }
			else if (K == TEXT("spawn") && A.SpawnId == FName(*V)) { Out.Add(&A); }
		}
		return;
	}
	if (Sel == TEXT("all") || Sel == TEXT("*"))
	{
		for (FActorRt& A : Actors) { if ((A.bSpawnedOnce || A.bQueued) && A.bPerson) { Out.Add(&A); } }
		return;
	}
	TArray<FString> Names;
	Sel.ParseIntoArray(Names, TEXT(","), true);
	for (const FString& N : Names)
	{
		if (FActorRt* A = FindRt(N.TrimStartAndEnd())) { Out.Add(A); }
		else { WarnOnce(TEXT("sel_") + N, FString::Printf(TEXT("selector: unknown actor '%s'"), *N)); }
	}
}

// W14 CORE: the mission's frame. "post": "<id>" = the PlayerStart tagged BRPost_<id> (else the profile's posts metres, with a
// warning); "bench", dist / bearing and {x, y} are measured from it, ground traces run from its z. No post: the bench (as before).
void FBRCampaignMission::SetupFrame()
{
	using namespace BRCampMis;
	const FVector B = BRModes::Station(World);
	FrameZ = B.Z;
	bPostFrame = false;
	PostId = JStr(M, TEXT("post"), FString());
	if (PostId.IsEmpty())
	{
		return;
	}
	FVector L = FVector::ZeroVector;
	if (const APlayerStart* Ps = BRMap::FindPost(World, PostId))
	{
		L = Ps->GetActorLocation();
		bPostFrame = true;
	}
	else if (const FVector* Pm = BRMap::Profile(World).PostsM.Find(PostId))
	{
		L = *Pm * 100.0;
		bPostFrame = true;
		WarnOnce(TEXT("post"), FString::Printf(TEXT("post %s: no PlayerStart tagged BRPost_%s on %s; using the profile's posts (%.1f, %.1f, %.1f) m"), *PostId, *PostId,
		                                        *BRMap::ShortName(World), Pm->X, Pm->Y, Pm->Z));
	}
	else
	{
		WarnOnce(TEXT("post"), FString::Printf(TEXT("post %s is not on %s (br.campaign.Travel 0?): positions are measured from the bench"), *PostId, *BRMap::ShortName(World)));
		return;
	}
	St = FVector2D(L.X, L.Y);
	FrameZ = L.Z;
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN %s frame: post %s at (%.1f, %.1f, %.1f) m on %s (bench at (%.1f, %.1f) m)"), *MissionId.ToString(), *PostId, L.X / 100.0, L.Y / 100.0,
	       L.Z / 100.0, *BRMap::ShortName(World), B.X / 100.0, B.Y / 100.0);
}

void FBRCampaignMission::MovePlayerTo(const FVector& P, float Yaw, float Pitch)
{
	APlayerController* Pc = World ? World->GetFirstPlayerController() : nullptr;
	ACharacter* Ch = Pc ? Cast<ACharacter>(Pc->GetPawn()) : nullptr;
	UCharacterMovementComponent* Cm = Ch ? Ch->GetCharacterMovement() : nullptr;
	if (!Ch || (Cm && Cm->MovementMode == MOVE_None))
	{
		// a fresh world: the character still waits for its floor (ABRWeaponCharacter::WaitForFloor puts it on the bench)
		if (!bPlayerMovePending)
		{
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN player move to (%.0f, %.0f) waits until the player stands"), P.X, P.Y);
		}
		bPlayerMovePending = true;
		PendingMoveP = P;
		PendingMoveYaw = Yaw;
		PendingMovePitch = Pitch;
		return;
	}
	bPlayerMovePending = false;
	if (!bPostFrame)
	{
		BRModes::MovePlayer(World, FVector2D(P.X, P.Y), Yaw, Pitch);   // as before (bench frame)
		return;
	}
	// post frame: at the post itself its own floor (a roof-terrace post stays on the terrace); elsewhere the mission ground
	const float Half = Ch->GetCapsuleComponent() ? Ch->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 92.0f;
	double Z = P.Z + Half + 2.0;
	if (FVector2D::Distance(FVector2D(P.X, P.Y), St) <= 150.0)
	{
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRCampPost), false, Ch);
		const FVector Top(P.X, P.Y, FrameZ + 60.0);
		Z = World->LineTraceSingleByChannel(H, Top, Top - FVector(0.0, 0.0, 660.0), ECC_Visibility, Q) ? H.ImpactPoint.Z + Half + 2.0 : FrameZ;
	}
	Ch->SetActorLocationAndRotation(FVector(P.X, P.Y, Z), FRotator(0.0, Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (Cm) { Cm->Velocity = FVector::ZeroVector; }
	Pc->SetControlRotation(FRotator(Pitch, Yaw, 0.0));
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN player at (%.1f, %.1f, %.1f) m (post %s frame)"), P.X / 100.0, P.Y / 100.0, Z / 100.0, *PostId);
}

bool FBRCampaignMission::ResolvePos(const TSharedPtr<FJsonValue>& V, FVector& OutCm, FString* OutErr, int32 Depth, bool* bOutHasZ) const
{
	using namespace BRCampMis;
	if (bOutHasZ) { *bOutHasZ = false; }
	if (!V.IsValid())
	{
		if (OutErr) { *OutErr = TEXT("missing position"); }
		return false;
	}
	if (Depth > 6)
	{
		if (OutErr) { *OutErr = TEXT("position chain too deep (near: loop?)"); }
		return false;
	}
	FVector2D Xy(St.X, St.Y);
	double Z = 0.0;
	bool bZ = false;
	TSharedPtr<FJsonObject> Ob;
	auto ActorXy = [&](const FString& Name, FVector2D& Out) -> bool
	{
		if (Name.Equals(TEXT("player"), ESearchCase::IgnoreCase))
		{
			if (APawn* P = PlayerPawn(World)) { Out = FVector2D(P->GetActorLocation().X, P->GetActorLocation().Y); return true; }
			return false;
		}
		const FActorRt* A = FindRt(Name);
		if (!A) { return false; }
		if (const AActor* Ac = A->Actor.Get())
		{
			const ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac);
			const FVector L = H ? H->GetPelvisLocation() : Ac->GetActorLocation();
			Out = FVector2D(L.X, L.Y);
			return true;
		}
		if (A->bSpawnedOnce) { Out = FVector2D(A->SpawnPos.X, A->SpawnPos.Y); return true; }
		FVector P;
		if (ResolvePos(A->Spec.IsValid() ? A->Spec->TryGetField(TEXT("at")) : nullptr, P, OutErr, Depth + 1)) { Out = FVector2D(P.X, P.Y); return true; }
		return false;
	};
	auto TargetXy = [&](const FString& Id, FVector2D& Out) -> bool
	{
		if (UBRTargetSubsystem* Ts = World ? World->GetSubsystem<UBRTargetSubsystem>() : nullptr)
		{
			if (Ts->GetTargets().Num() == 0) { Ts->BindTargets(); }   // the table fills on the first bind
			for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
			{
				if (T.Id == Id) { Out = FVector2D(T.CenterCm.X, T.CenterCm.Y); return true; }
			}
		}
		return false;
	};
	if (V->Type == EJson::String)
	{
		const FString S = V->AsString();
		if (S == TEXT("bench")) { Xy = FVector2D(St.X, St.Y); }
		else if (!ActorXy(S, Xy) && !TargetXy(S, Xy))
		{
			if (OutErr) { *OutErr = FString::Printf(TEXT("unknown position '%s'"), *S); }
			return false;
		}
	}
	else if (V->Type != EJson::Object)
	{
		if (OutErr) { *OutErr = TEXT("a position is \"bench\", an actor name or an object"); }
		return false;
	}
	if (V->Type == EJson::Object)
	{
		Ob = V->AsObject();
		if (Ob->HasField(TEXT("dist")))
		{
			const double B = FMath::DegreesToRadians(JNum(Ob, TEXT("bearing"), 0.0));
			const double D = JNum(Ob, TEXT("dist"), 0.0) * 100.0;
			Xy = FVector2D(St.X + FMath::Cos(B) * D, St.Y + FMath::Sin(B) * D);
		}
		else if (Ob->HasField(TEXT("x")) && Ob->HasField(TEXT("y")))
		{
			Xy = FVector2D(JNum(Ob, TEXT("x"), 0.0) * 100.0, JNum(Ob, TEXT("y"), 0.0) * 100.0);
			if (bPostFrame) { Xy += St; }   // W14 CORE: x / y are measured from the post (world metres without a post)
		}
		else if (Ob->HasField(TEXT("target")))
		{
			if (!TargetXy(JStr(Ob, TEXT("target")), Xy))
			{
				if (OutErr) { *OutErr = FString::Printf(TEXT("unknown range target '%s'"), *JStr(Ob, TEXT("target"))); }
				return false;
			}
		}
		else if (Ob->HasField(TEXT("near")))
		{
			if (!ActorXy(JStr(Ob, TEXT("near")), Xy))
			{
				if (OutErr && OutErr->IsEmpty()) { *OutErr = FString::Printf(TEXT("near: unknown actor '%s'"), *JStr(Ob, TEXT("near"))); }
				return false;
			}
		}
		else if (Ob->HasField(TEXT("at")))
		{
			FVector P;
			if (!ResolvePos(Ob->TryGetField(TEXT("at")), P, OutErr, Depth + 1)) { return false; }
			Xy = FVector2D(P.X, P.Y);
		}
		else if (!Ob->HasField(TEXT("dx")) && !Ob->HasField(TEXT("dy")))
		{
			if (OutErr) { *OutErr = TEXT("position needs dist/bearing, x/y, target, near or at"); }
			return false;
		}
		Xy += FVector2D(JNum(Ob, TEXT("dx"), 0.0), JNum(Ob, TEXT("dy"), 0.0)) * 100.0;
		if (Ob->HasField(TEXT("z")))
		{
			bZ = true;
			Z = JNum(Ob, TEXT("z"), 0.0) * 100.0;
		}
		const double Jit = JNum(Ob, TEXT("jitter"), 0.0) * 100.0;
		if (Jit > 0.0)
		{
			FRandomStream& Rs = const_cast<FRandomStream&>(Rng);
			const double Ang = Rs.FRandRange(0.0f, 2.0f * PI);
			const double Rad = Jit * FMath::Sqrt(Rs.FRand());
			Xy += FVector2D(FMath::Cos(Ang) * Rad, FMath::Sin(Ang) * Rad);
		}
	}
	const bool bOnProp = bResolveOnProp || (Ob.IsValid() && JBool(Ob, TEXT("onProp"), false));
	const bool bRoofPos = bResolveRoof || (Ob.IsValid() && JBool(Ob, TEXT("roof"), false));
	const float G = MissionGroundZ(Xy.X, Xy.Y, bOnProp, nullptr, bRoofPos);
	OutCm = FVector(Xy.X, Xy.Y, G + (bZ ? Z : 0.0));
	if (bOutHasZ) { *bOutHasZ = bZ; }
	return true;
}

float FBRCampaignMission::MissionGroundZ(double X, double Y, bool bOnProp, const AActor* Ignore, bool bRoof, float* OutLandZ) const
{
	// The surfaces under X, Y from high above down to the landscape (each hit component ignored in turn). The ground is the highest
	// walkable surface at most 1.5 m above the landscape there (a floor slab, a dug patch, a low platform), so roofs and overhangs
	// (the firing shed's roof over the bench area: MISSIONS-B 10:27, props at z 300-380) are skipped. Mission actors are ignored
	// unless bOnProp (then they count at any height: a stage, a crate stack). bRoof ("roof": true): the first surface (a rooftop).
	// BRModes::GroundZ (Station + 3 m, first hit) stays as it is for the range modes.
	// W14 CORE: from the frame's z (the post, else the bench) within the map profile's groundWindowM (Range_Main: +-30 m as before)
	const double Z0 = bBegun ? FrameZ : BRModes::Station(World).Z;
	const FBRMapProfile& Prof = BRMap::Profile(World);
	const double Up = FMath::Max(1.0, static_cast<double>(Prof.GroundUpM)) * 100.0, Down = FMath::Max(1.0, static_cast<double>(Prof.GroundDownM)) * 100.0;
	FCollisionQueryParams P(SCENE_QUERY_STAT(BRCampGround), false);
	if (APawn* Pp = BRCampMis::PlayerPawn(World)) { P.AddIgnoredActor(Pp); }
	if (Ignore) { P.AddIgnoredActor(Ignore); }   // the actor being placed is not in Actors yet: never its own ground
	TSet<const AActor*> Mission;
	for (const FActorRt& A : Actors)
	{
		for (const AActor* Ac : {static_cast<const AActor*>(A.Actor.Get()), static_cast<const AActor*>(A.Post.Get())})
		{
			if (!Ac) { continue; }
			Mission.Add(Ac);
			if (!bOnProp) { P.AddIgnoredActor(Ac); }
		}
	}
	struct FGroundHit
	{
		double Z = 0.0;
		bool bWalk = false;
		bool bMission = false;
	};
	TArray<FGroundHit, TInlineAllocator<8>> Hits;
	bool bLand = false;
	double LandZ = 0.0;
	const FVector S(X, Y, Z0 + Up), E(X, Y, Z0 - Down);
	for (int32 I = 0; I < 12; ++I)
	{
		FHitResult H;
		if (!World->LineTraceSingleByChannel(H, S, E, ECC_Visibility, P))
		{
			break;
		}
		const AActor* Ha = H.GetActor();
		if (Ha && Ha->IsA<ALandscapeProxy>())
		{
			bLand = true;
			LandZ = H.ImpactPoint.Z;
			break;
		}
		FGroundHit G;
		G.Z = H.ImpactPoint.Z;
		G.bWalk = H.ImpactNormal.Z > 0.5;
		G.bMission = Ha && Mission.Contains(Ha);
		Hits.Add(G);
		if (UPrimitiveComponent* C = H.GetComponent()) { P.AddIgnoredComponent(C); }
		else if (Ha) { P.AddIgnoredActor(Ha); }
		else { break; }
	}
	if (OutLandZ) { *OutLandZ = bLand ? static_cast<float>(LandZ) : -1.0e6f; }
	if (bRoof || !bLand)
	{
		// a rooftop on request, or no landscape under the point (off the map's terrain): the first surface, as before
		if (Hits.Num() > 0) { return static_cast<float>(Hits[0].Z); }
		return bLand ? static_cast<float>(LandZ) : static_cast<float>(Z0 - 90.0);
	}
	double Best = LandZ;
	for (const FGroundHit& G : Hits)
	{
		if (G.bWalk && (G.bMission || G.Z <= LandZ + 150.0) && G.Z > Best)
		{
			Best = G.Z;
		}
	}
	return static_cast<float>(Best);
}

void FBRCampaignMission::SnapToMissionGround(AActor* Ac, bool bOnProp, bool bRoof) const
{
	if (!Ac)
	{
		return;
	}
	FVector C, E;
	Ac->GetActorBounds(true, C, E);
	if (E.IsNearlyZero())
	{
		Ac->GetActorBounds(false, C, E);
	}
	const FVector L = Ac->GetActorLocation();
	const float G = MissionGroundZ(L.X, L.Y, bOnProp, Ac, bRoof);   // ignoring itself (batch 4 bug: it stood on its own top)
	Ac->SetActorLocation(L + FVector(0.0, 0.0, G - (C.Z - E.Z) + 0.5), false, nullptr, ETeleportType::TeleportPhysics);
}

float FBRCampaignMission::ResolveFace(const TSharedPtr<FJsonValue>& V, const FVector& From) const
{
	using namespace BRCampMis;
	const FVector Bench(St.X, St.Y, From.Z);
	if (!V.IsValid())
	{
		return YawTo(From, Bench);
	}
	if (V->Type == EJson::Number)
	{
		return static_cast<float>(V->AsNumber());
	}
	if (V->Type == EJson::String)
	{
		const FString S = V->AsString();
		if (S == TEXT("bench")) { return YawTo(From, Bench); }
		if (S == TEXT("player"))
		{
			if (APawn* P = PlayerPawn(World)) { return YawTo(From, P->GetActorLocation()); }
			return YawTo(From, Bench);
		}
	}
	FVector To;
	if (ResolvePos(V, To, nullptr))
	{
		return YawTo(From, To);
	}
	return YawTo(From, Bench);
}

void FBRCampaignMission::SetupTargetGeometry(FActorRt& A, const FVector& Ground, float Yaw)
{
	// Qualification targets: the Drills mode's types (Config/BRData/Modes/drills.json "targetTypes": IPSC paper / steel,
	// plates). Scoring follows the bore line to the face (paper is perforated), as in Game/Modes/BRModeDrills.cpp.
	using namespace BRCampMis;
	const TSharedPtr<FJsonObject> Dj = BRModes::LoadModeJson(TEXT("drills.json"));
	const TSharedPtr<FJsonObject> Types = JObj(Dj, TEXT("targetTypes"));
	TSharedPtr<FJsonObject> Ty;
	if (Types.IsValid())
	{
		for (const auto& KV : Types->Values)
		{
			const TSharedPtr<FJsonObject>* T = nullptr;
			if (KV.Value.IsValid() && KV.Value->TryGetObject(T) && T && JStr(*T, TEXT("spawn")) == A.SpawnId.ToString()) { Ty = *T; break; }
		}
	}
	const FString Sid = A.SpawnId.ToString();
	FString Kind = Ty.IsValid() ? JStr(Ty, TEXT("kind")) : FString();
	if (Kind.IsEmpty() && Sid.StartsWith(TEXT("mode_plate"))) { Kind = TEXT("plate"); }
	if (Kind.IsEmpty())
	{
		A.TgtKind = 4;
		return;
	}
	A.TgtKind = Kind == TEXT("paper") ? 1 : Kind == TEXT("steel") ? 2 : 3;
	A.W = static_cast<float>(JNum(Ty, TEXT("w"), 45.7));
	A.H = static_cast<float>(JNum(Ty, TEXT("h"), 76.2));
	A.D = static_cast<float>(JNum(Ty, TEXT("d"), 30.5));
	if (const FBRSpawnDef* Def = BRData::FindSpawnable(A.SpawnId); Def && A.TgtKind == 3)
	{
		A.D = static_cast<float>(BRData::Num(Def->Json, TEXT("shape.radiusCm"), A.D * 0.5)) * 2.0f;
	}
	A.FallDeg = A.TgtKind == 3 ? static_cast<float>(JNum(Ty, TEXT("fallDeg"), 80.0)) : 0.0f;
	A.Zones.Reset();
	if (const TArray<TSharedPtr<FJsonValue>>* Zs = JArr(Ty, TEXT("zones")))
	{
		for (const TSharedPtr<FJsonValue>& Zv : *Zs)
		{
			const TSharedPtr<FJsonObject>* Zo = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Rr = nullptr;
			if (!Zv.IsValid() || !Zv->TryGetObject(Zo) || !Zo || !(*Zo)->TryGetArrayField(TEXT("r"), Rr) || Rr->Num() < 4) { continue; }
			FZoneRect Z;
			Z.Z = JStr(*Zo, TEXT("z"));
			Z.U0 = (*Rr)[0]->AsNumber(); Z.V0 = (*Rr)[1]->AsNumber(); Z.U1 = (*Rr)[2]->AsNumber(); Z.V1 = (*Rr)[3]->AsNumber();
			A.Zones.Add(Z);
		}
	}
	if (A.Zones.Num() == 0 && A.TgtKind != 3)
	{
		FZoneRect Z;
		Z.Z = TEXT("A");
		Z.U0 = -A.W * 0.5f; Z.U1 = A.W * 0.5f; Z.V0 = -A.H * 0.5f; Z.V1 = A.H * 0.5f;
		A.Zones.Add(Z);
	}
	const float YawR = FMath::DegreesToRadians(Yaw);
	A.N = FVector(FMath::Cos(YawR), FMath::Sin(YawR), 0.0);   // faces along its yaw (default: toward the bench)
	A.R = FVector(A.N.Y, -A.N.X, 0.0);
	const bool bZ = A.Spec.IsValid() && JObj(A.Spec, TEXT("at")).IsValid() && JObj(A.Spec, TEXT("at"))->HasField(TEXT("z"));
	const float G = static_cast<float>(Ground.Z - (bZ ? JNum(JObj(A.Spec, TEXT("at")), TEXT("z"), 0.0) * 100.0 : 0.0));
	const float CentreZ = bZ ? static_cast<float>(Ground.Z)
	                         : G + (A.TgtKind == 3 ? static_cast<float>(JNum(Ty, TEXT("centreCm"), 120.0)) : static_cast<float>(JNum(Ty, TEXT("bottomCm"), 40.0)) + A.H * 0.5f);
	A.Centre = FVector(Ground.X, Ground.Y, CentreZ);
}

void FBRCampaignMission::SpawnActor(FActorRt& A, const FString& Where)
{
	if (A.Actor.IsValid() || A.bQueued)
	{
		return;
	}
	if (A.bPerson && CVarBRCampSpawnStagger.GetValueOnGameThread() != 0 && !bEnded)
	{
		A.bQueued = true;
		A.QueueWhere = Where;
		const int32 Me = static_cast<int32>(&A - Actors.GetData());
		if (!A.Speaker.IsNone())
		{
			// LEAD 11:35: speakers first (their world lines wait for them), behind the speakers already queued
			int32 At = 0;
			while (At < SpawnQueue.Num() && Actors.IsValidIndex(SpawnQueue[At]) && !Actors[SpawnQueue[At]].Speaker.IsNone()) { ++At; }
			SpawnQueue.Insert(Me, At);
		}
		else
		{
			SpawnQueue.Add(Me);
		}
		OpenSpawnWindow(Where);
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN queue %s (%s) [%s], %d waiting"), *A.Name.ToString(), *A.SpawnId.ToString(), *Where, SpawnQueue.Num());
		return;
	}
	if (A.bPerson)
	{
		OpenSpawnWindow(Where);
	}
	SpawnNow(A, Where);
}

void FBRCampaignMission::OpenSpawnWindow(const FString& Where)
{
	if (SpawnWinUntil < 0.0)
	{
		SpawnWinMaxMs = 0.0f;
		SpawnWinSlow = SpawnWinFrames = SpawnWinPeople = 0;
		SpawnWinWhere = Where;
	}
	++SpawnWinPeople;
	SpawnWinUntil = Now() + 3.0;
}

void FBRCampaignMission::TrackSpawnPerf()
{
	if (SpawnWinUntil < 0.0)
	{
		return;
	}
	const float Ms = static_cast<float>(FApp::GetDeltaTime() * 1000.0);   // the previous frame's real duration
	SpawnWinMaxMs = FMath::Max(SpawnWinMaxMs, Ms);
	SpawnWinSlow += Ms > 33.0f ? 1 : 0;
	++SpawnWinFrames;
	if (Ms > 60.0f)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN SPAWNPERF slow frame %.1f ms (frame %llu; last person spawned in frame %llu; human builds in flight %d; queue %d) mt=%.2f"), Ms,
		       GFrameCounter - 1, LastPersonSpawnFrame, GBRHumanBuildsInFlight, SpawnQueue.Num(), MissionTime());
	}
	if (SpawnQueue.Num() == 0 && GBRHumanBuildsInFlight == 0 && Now() > SpawnWinUntil)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN SPAWNPERF %s [%s] stagger %d: %d people, worst frame %.1f ms, %d frames > 33 ms of %d"), *MissionId.ToString(),
		       *SpawnWinWhere, CVarBRCampSpawnStagger.GetValueOnGameThread(), SpawnWinPeople, SpawnWinMaxMs, SpawnWinSlow, SpawnWinFrames);
		SpawnWinUntil = -1.0;
	}
}

void FBRCampaignMission::PumpSpawns()
{
	// readiness of the people spawned so far (the split build adds the brain a few frames later)
	for (FActorRt& A : Actors)
	{
		if (!A.bReady && A.Actor.IsValid()) { CheckReady(A); }
	}
	if (SpawnQueue.Num() == 0 || bEnded)
	{
		return;
	}
	if (SpawnPreloadDeadline > 0.0)
	{
		if (FBRCampaignRuntime* Rr = Rt(); Rr && !Rr->IsPreloaded(MissionId))
		{
			if (FPlatformTime::Seconds() < SpawnPreloadDeadline) { return; }
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN %s preload wait expired, continuing with %d queued"), *MissionId.ToString(), SpawnQueue.Num());
		}
		SpawnPreloadDeadline = 0.0;
	}
	const uint64 Gap = static_cast<uint64>(FMath::Max(1, CVarBRCampSpawnGap.GetValueOnGameThread()));
	if (GFrameCounter - LastPersonSpawnFrame < Gap)
	{
		return;
	}
	if (GBRHumanBuildsInFlight > 0 && GFrameCounter - GBRHumanBuildLastStepFrame < 60)
	{
		return;   // the previous person is still building (one human build at a time, as the key-H respawn pump)
	}
	const int32 Idx = SpawnQueue[0];
	SpawnQueue.RemoveAt(0);
	if (!Actors.IsValidIndex(Idx))
	{
		return;
	}
	FActorRt& A = Actors[Idx];
	A.bQueued = false;
	const IConsoleVariable* SplitVar = IConsoleManager::Get().FindConsoleVariable(TEXT("br.human.SplitSpawn"));
	GBRHumanSplitSpawn = SplitVar && SplitVar->GetInt() != 0;   // consumed by ABRHumanTarget::BeginPlay
	SpawnNow(A, A.QueueWhere + TEXT(", staggered"));
	GBRHumanSplitSpawn = false;
	LastPersonSpawnFrame = GFrameCounter;
}

void FBRCampaignMission::CheckReady(FActorRt& A)
{
	AActor* Ac = A.Actor.Get();
	if (A.bReady || !Ac)
	{
		return;
	}
	ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac);
	UBRHumanBrainComponent* B = H ? H->FindComponentByClass<UBRHumanBrainComponent>() : nullptr;
	if (H && !B && GFrameCounter - A.SpawnFrame < 120)
	{
		return;   // still building (W12 split build): its brain comes in a later frame
	}
	A.bReady = true;
	if (H && B)
	{
		const FString StS = BRCampMis::JStr(A.Spec, TEXT("state"), TEXT("calm"));
		EBRHumanState HS = EBRHumanState::Calm;
		if (BRCampMis::ParseHumanState(StS, HS) && HS != EBRHumanState::Calm)
		{
			B->ForceState(HS, static_cast<float>(BRCampMis::JNum(A.Spec, TEXT("stateHold"), 3600.0)));
		}
	}
	if (A.Deferred.Num() > 0)
	{
		TArray<TSharedPtr<FJsonObject>> Acts = MoveTemp(A.Deferred);
		A.Deferred.Reset();
		for (const TSharedPtr<FJsonObject>& Act : Acts)
		{
			FRunner R;
			R.Where = FString::Printf(TEXT("deferred for %s"), *A.Name.ToString());
			R.PhaseGen = PhaseGen;
			RunAction(R, Act);
		}
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN ready %s: %d deferred actions replayed (%llu frames after its spawn)"), *A.Name.ToString(), Acts.Num(), GFrameCounter - A.SpawnFrame);
	}
}

void FBRCampaignMission::SpawnNow(FActorRt& A, const FString& Where)
{
	using namespace BRCampMis;
	if (A.Actor.IsValid())
	{
		return;
	}
	FVector P;
	FString Err;
	bool bHasZ = false;
	const TSharedPtr<FJsonObject> AtObj = JObj(A.Spec, TEXT("at"));
	const bool bOnProp = JBool(A.Spec, TEXT("onProp"), false) || (AtObj.IsValid() && JBool(AtObj, TEXT("onProp"), false));
	const bool bRoof = JBool(A.Spec, TEXT("roof"), false) || (AtObj.IsValid() && JBool(AtObj, TEXT("roof"), false));
	bResolveOnProp = bOnProp;
	bResolveRoof = bRoof;
	const bool bResolved = ResolvePos(A.Spec.IsValid() ? A.Spec->TryGetField(TEXT("at")) : nullptr, P, &Err, 0, &bHasZ);
	bResolveOnProp = false;
	bResolveRoof = false;
	if (!bResolved)
	{
		WarnOnce(TEXT("pos_") + A.Name.ToString(), FString::Printf(TEXT("actor %s: %s (placed at the bench + 10 m)"), *A.Name.ToString(), *Err));
		P = FVector(St.X + 1000.0, St.Y, MissionGroundZ(St.X + 1000.0, St.Y, false));
	}
	const float Yaw = ResolveFace(A.Spec.IsValid() ? A.Spec->TryGetField(TEXT("face")) : nullptr, P);
	const TSharedPtr<FJsonObject> Over = JObj(A.Spec, TEXT("overrides"));
	AActor* Ac = nullptr;
	if (!A.bPerson)
	{
		SetupTargetGeometry(A, P, Yaw);
	}
	if (A.TgtKind >= 1 && A.TgtKind <= 3)
	{
		FRotator Rot(0.0, Yaw, 0.0);
		if (A.TgtKind == 3) { Rot = FRotator(90.0, Yaw, 0.0); }   // the plate cylinder's axis points at the shooter
		Ac = BRModes::SpawnObj(World, A.SpawnId, A.Centre, Yaw, false, &Rot, Over);
		const float G = MissionGroundZ(A.Centre.X, A.Centre.Y, bOnProp, nullptr, bRoof);
		const float PostH = static_cast<float>(A.Centre.Z - G);
		if (PostH > 5.0f)
		{
			TSharedPtr<FJsonObject> Po = MakeShared<FJsonObject>();
			TSharedPtr<FJsonObject> Shape = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> Sz;
			Sz.Add(MakeShared<FJsonValueNumber>(3.0));
			Sz.Add(MakeShared<FJsonValueNumber>(3.0));
			Sz.Add(MakeShared<FJsonValueNumber>(PostH));
			Shape->SetArrayField(TEXT("sizeCm"), Sz);
			Po->SetObjectField(TEXT("shape"), Shape);
			if (AActor* Post = BRModes::SpawnObj(World, FName("mode_post"), FVector(A.Centre.X, A.Centre.Y, G + PostH * 0.5f) - A.N * 3.0, Yaw, false, nullptr, Po))
			{
				A.Post = Post;
				Props.Add(Post);
			}
		}
	}
	else if (A.Spec.IsValid() && (A.Spec->HasField(TEXT("pitch")) || A.Spec->HasField(TEXT("roll"))))
	{
		const FRotator Rot(JNum(A.Spec, TEXT("pitch"), 0.0), Yaw, JNum(A.Spec, TEXT("roll"), 0.0));
		Ac = BRModes::SpawnObj(World, A.SpawnId, P, Yaw, false, &Rot, Over);
		if (Ac && !bHasZ) { SnapToMissionGround(Ac, bOnProp, bRoof); }
	}
	else
	{
		// the spawn subsystem's snap stands it on the first surface (a table / podium under it): ours ignores the mission's props
		// unless the spec says "onProp": true
		// people stand with their feet (the actor origin) on P, the prop-free ground; props stand on their bounds' bottom
		Ac = BRModes::SpawnObj(World, A.SpawnId, P, Yaw, false, nullptr, Over);
		if (Ac && !bHasZ && !A.bPerson) { SnapToMissionGround(Ac, bOnProp, bRoof); }
	}
	if (!Ac)
	{
		WarnOnce(TEXT("spawn_") + A.Name.ToString(), FString::Printf(TEXT("actor %s: spawn '%s' failed"), *A.Name.ToString(), *A.SpawnId.ToString()));
		return;
	}
	A.Actor = Ac;
	A.bSpawnedOnce = true;
	A.bDespawned = false;
	A.bReady = false;
	A.SpawnFrame = GFrameCounter;
	A.SpawnPos = P;
	A.SpawnYaw = Yaw;
	A.bFallen = false;
	A.Fall = 0.0f;
	A.TgtHits = 0;
	if (!A.bPerson && (TargetNames.Contains(A.Name) || (A.TgtKind >= 1 && A.TgtKind <= 3) || JBool(A.Spec, TEXT("target"), false)))
	{
		// the shot card says "HIT <label>" for it (Weapon/BRShotSubsystem.cpp, br.shot.TaggedTargets)
		Ac->Tags.AddUnique(FName(*(TEXT("BRTargetLabel=") + A.Label.Replace(TEXT(", "), TEXT(" ")).Replace(TEXT(","), TEXT(" ")))));
	}
	A.BaseXf = Ac->GetActorTransform();
	Props.Add(Ac);
	if (ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac))
	{
		A.bPerson = true;
		UBRHostileComponent::Arm(H, JObj(A.Spec, TEXT("arm")), A.Role, Difficulty);   // HOSTILE binds the brain lazily (split build)
		const FString StS = JStr(A.Spec, TEXT("state"), TEXT("calm"));
		EBRHumanState HS = EBRHumanState::Calm;
		if (!ParseHumanState(StS, HS))
		{
			WarnOnce(TEXT("state_") + A.Name.ToString(), FString::Printf(TEXT("actor %s: unknown state '%s'"), *A.Name.ToString(), *StS));
		}   // the initial state is applied in CheckReady (the brain may come a few frames later)
		const FName Nm = A.Name;
		A.HDeath = H->OnDeath.AddLambda([this, Nm]()
		{
			if (FActorRt* X = FindRt(Nm.ToString())) { X->bWasDead = true; X->bWasDown = true; }
		});
	}
	if (!A.Speaker.IsNone())
	{
		if (UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World)) { Dl->BindSpeaker(A.Speaker, Ac); }
	}
	if (A.TgtKind >= 1 && A.TgtKind <= 3)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN target %s face centre (%.0f %.0f %.0f) kind %d"), *A.Name.ToString(), A.Centre.X, A.Centre.Y, A.Centre.Z, A.TgtKind);
	}
	else if (!A.bPerson)
	{
		// placement evidence (t1_core): the bounds' bottom vs the ground under it (mission actors and itself ignored)
		FVector Bc, Be;
		Ac->GetActorBounds(true, Bc, Be);
		if (Be.IsNearlyZero()) { Ac->GetActorBounds(false, Bc, Be); }
		float LandZ = 0.0f;
		const float GroundHere = MissionGroundZ(Bc.X, Bc.Y, bOnProp, Ac, bRoof, &LandZ);
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN placed %s (%s): bottom %.1f ground %.1f top %.1f landscape %.1f%s%s%s"), *A.Name.ToString(), *A.SpawnId.ToString(), Bc.Z - Be.Z,
		       GroundHere, Bc.Z + Be.Z, LandZ, bHasZ ? TEXT(" (z given)") : TEXT(""), bOnProp ? TEXT(" (onProp)") : TEXT(""), bRoof ? TEXT(" (roof)") : TEXT(""));
	}
	const double DistM = FVector::Dist2D(P, FVector(St.X, St.Y, 0.0)) / 100.0;
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN spawn %s (%s) %s '%s' at (%.0f %.0f %.0f) %.1f m from the bench, yaw %.0f, actor z %.1f [%s]"), *A.Name.ToString(), *A.SpawnId.ToString(),
	       RoleName(A.Role), *A.Label, P.X, P.Y, P.Z, DistM, Yaw, Ac->GetActorLocation().Z, *Where);
	CheckReady(A);
}

void FBRCampaignMission::DespawnActor(FActorRt& A)
{
	if (A.bQueued)
	{
		SpawnQueue.Remove(static_cast<int32>(&A - Actors.GetData()));
		A.bQueued = false;
		A.Deferred.Reset();
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN despawn %s (was still queued)"), *A.Name.ToString());
		return;
	}
	AActor* Ac = A.Actor.Get();
	if (!Ac)
	{
		return;
	}
	IsDownNow(A);
	A.bWasNeutralized = IsNeutralizedNow(A);
	if (ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac))
	{
		H->OnDeath.Remove(A.HDeath);
	}
	if (!A.Speaker.IsNone())
	{
		if (UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World)) { Dl->BindSpeaker(A.Speaker, nullptr); }
	}
	UBRSpawnSubsystem* Sp = World->GetSubsystem<UBRSpawnSubsystem>();
	for (AActor* X : {Ac, A.Post.Get()})
	{
		if (X)
		{
			if (Sp) { Sp->DespawnActor(X, true); }
			else { X->Destroy(); }
		}
	}
	A.Actor = nullptr;
	A.Post = nullptr;
	A.bDespawned = true;
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN despawn %s (down %d, neutralized %d)"), *A.Name.ToString(), A.bWasDown ? 1 : 0, A.bWasNeutralized ? 1 : 0);
}

FName FBRCampaignMission::ActorNameOf(const AActor* Ac) const
{
	if (Ac)
	{
		for (const FActorRt& A : Actors) { if (A.Actor.Get() == Ac) { return A.Name; } }
	}
	return NAME_None;
}

AActor* FBRCampaignMission::FindActorByName(FName Name) const
{
	const FActorRt* A = FindRt(Name.ToString());
	return A ? A->Actor.Get() : nullptr;
}

EBRCampaignRole FBRCampaignMission::RoleOf(const AActor* Ac) const
{
	if (Ac)
	{
		for (const FActorRt& A : Actors) { if (A.Actor.Get() == Ac) { return A.Role; } }
	}
	return EBRCampaignRole::None;
}

FString FBRCampaignMission::GetFlag(const FString& Key) const
{
	if (const FString* V = RunFlags.Find(FName(*Key)))
	{
		return *V;
	}
	const FBRCampaignRuntime* R = Rt();
	return R ? R->PersistedFlag(Key) : FString();
}

void FBRCampaignMission::SetRunFlag(const FString& Key, const FString& Value)
{
	RunFlags.Add(FName(*Key), Value);
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN flag %s=%s (buffered until success)"), *Key, *Value);
}

// ─── state queries ──────────────────────────────────────────────────────────────────────────────────────────────────
EBRThreatState FBRCampaignMission::ThreatAt(const FActorRt& A, double T) const
{
	if (const TArray<TPair<double, EBRThreatState>>* Ov = TestThreats.Find(A.Name))
	{
		EBRThreatState S = EBRThreatState::Unarmed;
		bool bAny = false;
		for (const TPair<double, EBRThreatState>& K : *Ov)
		{
			if (K.Key <= T + 1e-6) { S = K.Value; bAny = true; }
		}
		if (bAny) { return S; }
	}
	if (const UBRHostileComponent* C = UBRHostileComponent::Find(A.Actor.Get()))
	{
		return C->GetThreatStateAt(T);
	}
	return EBRThreatState::Unarmed;
}

bool FBRCampaignMission::IsDownNow(FActorRt& A)
{
	if (A.bWasDown)
	{
		return true;
	}
	AActor* Ac = A.Actor.Get();
	if (!Ac)
	{
		if (A.bSpawnedOnce && !A.bDespawned)
		{
			// destroyed by the game (an exploded charge, a shattered prop): down
			A.bWasDown = true;
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN down %s (destroyed) mt=%.2f"), *A.Name.ToString(), MissionTime());
			return true;
		}
		return false;
	}
	bool bDown = false;
	if (ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac))
	{
		if (const UBRHostileComponent* C = UBRHostileComponent::Find(H); C && C->IsDown()) { bDown = true; }
		const FBRVitals& V = H->Vitals;
		if (V.State == EBRConsciousness::Unconscious || V.State == EBRConsciousness::Dead || V.TIncap >= 0.0) { bDown = true; }
		if (const UBRHumanBrainComponent* B = H->FindComponentByClass<UBRHumanBrainComponent>())
		{
			const EBRHumanState S = B->GetState();
			if (S == EBRHumanState::Incapacitated || S == EBRHumanState::Unconscious || S == EBRHumanState::Dead) { bDown = true; }
		}
		if (V.State == EBRConsciousness::Dead) { A.bWasDead = true; }
		if (ThreatAt(A, Now()) == EBRThreatState::Down && TestThreats.Contains(A.Name)) { bDown = true; }
	}
	else
	{
		if (const UBRExplosiveBehaviour* E = Ac->FindComponentByClass<UBRExplosiveBehaviour>(); E && E->IsGone()) { bDown = true; }
		if (const UBRBurstFruitBehaviour* F = Ac->FindComponentByClass<UBRBurstFruitBehaviour>(); F && F->IsGone()) { bDown = true; }
		if (A.TgtKind == 3 && A.bFallen) { bDown = true; }
	}
	if (bDown)
	{
		A.bWasDown = true;
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN down %s (%s) mt=%.2f"), *A.Name.ToString(), BRCampMis::RoleName(A.Role), MissionTime());
	}
	return bDown;
}

bool FBRCampaignMission::IsNeutralizedNow(FActorRt& A)
{
	if (IsDownNow(A))
	{
		return true;
	}
	if (!A.Actor.IsValid())
	{
		return A.bWasNeutralized;
	}
	const EBRThreatState S = ThreatAt(A, Now());
	if (S == EBRThreatState::Surrendered || S == EBRThreatState::Disarmed || S == EBRThreatState::Down)
	{
		return true;
	}
	const UBRHostileComponent* C = UBRHostileComponent::Find(A.Actor.Get());
	return C && C->IsNeutralized() && !TestThreats.Contains(A.Name);
}

double FBRCampaignMission::StatV(const FString& K) const
{
	if (K == TEXT("hostiles_down"))
	{
		int32 N = 0;
		for (const FActorRt& A : Actors)
		{
			if ((A.Role == EBRCampaignRole::Hostile || A.Role == EBRCampaignRole::Suspect) && A.bWasDown) { ++N; }
		}
		return N;
	}
	if (K == TEXT("vip_hit"))
	{
		return bVipHit ? 1.0 : 0.0;
	}
	if (K == TEXT("player_down"))
	{
		return bPlayerDown ? 1.0 : 0.0;
	}
	if (K == TEXT("objectives_done"))
	{
		int32 N = 0;
		for (const FBRObjective& O : Objectives) { N += O.State == FBRObjective::EState::Done ? 1 : 0; }
		return N;
	}
	const double* V = Stats.Find(K);
	return V ? *V : 0.0;
}

void FBRCampaignMission::UpdateLatches()
{
	FBRCampaignRuntime* R = Rt();
	const bool bCivDeathFails = BRCampMis::JBool(Score, TEXT("civilianDeathFails"), true);
	for (FActorRt& A : Actors)
	{
		if (!A.Actor.IsValid())
		{
			if (A.bSpawnedOnce && !A.bDespawned && !A.bWasDown) { IsDownNow(A); }
			continue;
		}
		IsDownNow(A);
		A.bWasNeutralized = IsNeutralizedNow(A);
		if (const ABRHumanTarget* H = Cast<ABRHumanTarget>(A.Actor.Get()); H && H->Vitals.State == EBRConsciousness::Dead)
		{
			A.bWasDead = true;
		}
		if (A.bWasDead && !A.bDeathHandled)
		{
			A.bDeathHandled = true;
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN death %s (%s) mt=%.2f"), *A.Name.ToString(), BRCampMis::RoleName(A.Role), MissionTime());
			if (A.Role == EBRCampaignRole::Civilian)
			{
				AddStat(TEXT("civ_deaths"), 1.0);
				if (bCivDeathFails && PendingFailT < 0.0)
				{
					PendingFailT = Now() + 0.1;
					PendingFailReason = FString::Printf(TEXT("A bystander was killed: %s."), *A.Label);
				}
			}
			else if (A.Role == EBRCampaignRole::Vip && PendingFailT < 0.0)
			{
				PendingFailT = Now() + 0.1;
				PendingFailReason = TEXT("The protectee was killed.");
			}
		}
	}
	(void)R;
	if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World); Pa && Pa->IsCombatEnabled() && Pa->IsDown())
	{
		bPlayerDown = true;
	}
}

// ─── phases and actions ─────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::EnterPhase(int32 Index, const FString& Why)
{
	using namespace BRCampMis;
	if (!Phases.IsValidIndex(Index))
	{
		return;
	}
	PhaseIdx = Index;
	++PhaseGen;
	PhaseT0 = Now();
	PhaseKeys.Reset();
	PhaseShots = 0;
	Runners.RemoveAll([this](const FRunner& R) { return R.PhaseGen != PhaseGen; });
	const TSharedPtr<FJsonObject>& P = Phases[Index];
	const FString Id = JStr(P, TEXT("id"));
	Visited.Add(Id);
	const TArray<TSharedPtr<FJsonValue>>* On = JArr(P, TEXT("on"));
	OnFired.Init(0, On ? On->Num() : 0);
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN phase %s (%s) mt=%.2f"), *Id, *Why, MissionTime());
	if (const TSharedPtr<FJsonObject> Ob = JObj(P, TEXT("objective")))
	{
		ApplyObjective(Ob);
	}
	if (const TArray<TSharedPtr<FJsonValue>>* Do = JArr(P, TEXT("do")))
	{
		StartRunner(*Do, FString::Printf(TEXT("phase %s do"), *Id), true);
	}
}

void FBRCampaignMission::StartRunner(const TArray<TSharedPtr<FJsonValue>>& List, const FString& Where, bool bPhaseDo)
{
	FRunner R;
	R.List = List;
	R.Where = Where;
	R.bPhaseDo = bPhaseDo;
	R.PhaseGen = PhaseGen;
	Runners.Add(MoveTemp(R));
}

void FBRCampaignMission::StepRunners()
{
	UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World);
	for (int32 I = 0; I < Runners.Num() && !bEnded && PendingGo == INDEX_NONE; ++I)
	{
		for (int32 Guard = 0; Guard < 256 && !bEnded && PendingGo == INDEX_NONE; ++Guard)
		{
			FRunner& R = Runners[I];
			if (R.WaitUntil > Now()) { break; }
			R.WaitUntil = -1.0;
			if (R.bWaitLines)
			{
				if (Dl && Dl->IsBusy()) { break; }
				R.bWaitLines = false;
			}
			if (!R.WaitCond.IsEmpty())
			{
				if (!Cond(R.WaitCond, R.Where + TEXT(" wait_until"))) { break; }
				R.WaitCond.Reset();
			}
			if (R.Idx >= R.List.Num()) { break; }
			const TSharedPtr<FJsonValue> V = R.List[R.Idx++];
			const TSharedPtr<FJsonObject>* Ao = nullptr;
			if (!V.IsValid() || !V->TryGetObject(Ao) || !Ao)
			{
				WarnOnce(R.Where + FString::FromInt(R.Idx), FString::Printf(TEXT("%s #%d: an action is an object"), *R.Where, R.Idx - 1));
				continue;
			}
			const TSharedPtr<FJsonObject> Act = *Ao;
			if (!RunAction(Runners[I], Act)) { break; }
		}
	}
	Runners.RemoveAll([](const FRunner& R) { return R.Idx >= R.List.Num() && R.WaitUntil < 0.0 && !R.bWaitLines && R.WaitCond.IsEmpty(); });
}

void FBRCampaignMission::ApplyObjective(const TSharedPtr<FJsonObject>& Ob)
{
	using namespace BRCampMis;
	FBRObjective O;
	O.Id = FName(*JStr(Ob, TEXT("id"), FString::Printf(TEXT("o%d"), Objectives.Num() + 1)));
	O.Text = FText::FromString(JStr(Ob, TEXT("text")));
	O.Count = static_cast<int32>(JNum(Ob, TEXT("count"), 0.0));
	O.bOptional = JBool(Ob, TEXT("optional"), false);
	if (FBRObjective* Old = Objectives.FindByPredicate([&O](const FBRObjective& X) { return X.Id == O.Id; }))
	{
		*Old = O;
	}
	else
	{
		Objectives.Add(O);
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN objective %s '%s'%s%s"), *O.Id.ToString(), *O.Text.ToString(), O.Count > 0 ? *FString::Printf(TEXT(" 0/%d"), O.Count) : TEXT(""),
	       O.bOptional ? TEXT(" (optional)") : TEXT(""));
	if (UBRCampaignSubsystem* C = Camp()) { C->OnObjectivesChanged.Broadcast(); }
}

void FBRCampaignMission::SetObjectiveState(const FString& Id, FBRObjective::EState S)
{
	FBRObjective* O = Objectives.FindByPredicate([&Id](const FBRObjective& X) { return X.Id == FName(*Id); });
	if (!O)
	{
		WarnOnce(TEXT("obj_") + Id, FString::Printf(TEXT("objective '%s' does not exist"), *Id));
		return;
	}
	if (O->State == S)
	{
		return;
	}
	O->State = S;
	if (S == FBRObjective::EState::Done && O->Count > 0) { O->Progress = FMath::Max(O->Progress, O->Count); }
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN objective %s -> %s mt=%.2f"), *Id, S == FBRObjective::EState::Done ? TEXT("done") : S == FBRObjective::EState::Failed ? TEXT("failed") : TEXT("active"),
	       MissionTime());
	if (UBRCampaignSubsystem* C = Camp()) { C->OnObjectivesChanged.Broadcast(); }
}

bool FBRCampaignMission::RunAction(FRunner& R, const TSharedPtr<FJsonObject>& Act)
{
	using namespace BRCampMis;
	int32 NVerbs = 0;
	const FString Verb = VerbOf(Act, &NVerbs);
	const TSharedPtr<FJsonValue> Arg = Verb.IsEmpty() ? nullptr : Act->TryGetField(*Verb);
	const FString S = ValStr(Arg);
	if (Verb.IsEmpty())
	{
		TArray<FString> Keys;
		for (const auto& KV : Act->Values) { Keys.Add(FString(*KV.Key)); }
		WarnOnce(R.Where + TEXT("|") + FString::Join(Keys, TEXT(",")), FString::Printf(TEXT("%s: unknown action {%s}"), *R.Where, *FString::Join(Keys, TEXT(", "))));
		return true;
	}
	UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World);
	auto ForTargets = [&](const TSharedPtr<FJsonValue>& V, TFunctionRef<void(FActorRt&)> Fn)
	{
		for (const FString& N : StrList(V))
		{
			TArray<FActorRt*> Sel;
			Select(N, Sel);
			for (FActorRt* A : Sel)
			{
				if (A->bQueued || (A->Actor.IsValid() && !A->bReady))
				{
					// still in the spawn queue / still building: the same action for this person alone, replayed when it is ready
					TSharedPtr<FJsonObject> Copy = MakeShared<FJsonObject>();
					Copy->Values = Act->Values;
					Copy->SetStringField(Verb, A->Name.ToString());
					A->Deferred.Add(Copy);
					UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN deferred %s %s (%s)"), *Verb, *A->Name.ToString(), A->bQueued ? TEXT("queued") : TEXT("building"));
					continue;
				}
				Fn(*A);
			}
		}
	};
	auto HostileOf = [&](FActorRt& A) -> UBRHostileComponent*
	{
		UBRHostileComponent* C = UBRHostileComponent::Find(A.Actor.Get());
		if (!C) { WarnOnce(Verb + TEXT("_") + A.Name.ToString(), FString::Printf(TEXT("%s: '%s' is not a live person"), *Verb, *A.Name.ToString())); }
		return C;
	};

	if (Verb == TEXT("say"))
	{
		const bool bInt = JBool(Act, TEXT("interrupt"), false), b2D = JBool(Act, TEXT("2d"), false);
		// LEAD 11:35: a "world" line waits for its speaker's actor when that one is still in the spawn queue / still building (it would
		// play 2D without lip sync); the rest of this list waits behind it (as wait_lines does); at most 4 s, then it plays anyway
		if (!b2D)
		{
			if (FBRCampaignRuntime* Rw = Rt())
			{
				FString Waiting;
				for (const FString& Id : StrList(Arg))
				{
					const FBRCampaignRuntime::FLineInfo* Li = Rw->Lines().Find(FName(*Id));
					if (!Li || Li->Channel != TEXT("world") || Li->Speaker.IsNone()) { continue; }
					for (const FActorRt& Sa : Actors)
					{
						if (Sa.Speaker == Li->Speaker && (Sa.bQueued || (Sa.Actor.IsValid() && !Sa.bReady))) { Waiting = Sa.Name.ToString(); break; }
					}
					if (!Waiting.IsEmpty()) { break; }
				}
				if (!Waiting.IsEmpty())
				{
					if (R.SayWaitStart < 0.0)
					{
						R.SayWaitStart = Now();
						UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN say %s waits for its speaker %s (spawning) mt=%.2f"), *S, *Waiting, MissionTime());
					}
					if (Now() - R.SayWaitStart < 4.0)
					{
						--R.Idx;                         // run this action again
						R.WaitUntil = Now() + 0.05;      // next poll
						return false;
					}
					UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN %s: say %s: speaker %s not ready after 4 s, playing anyway"), *MissionId.ToString(), *S, *Waiting);
				}
				R.SayWaitStart = -1.0;
			}
		}
		const FBRCampaignRuntime* Rr = Rt();
		for (const FString& Id : StrList(Arg))
		{
			if (Rr && !const_cast<FBRCampaignRuntime*>(Rr)->Lines().Contains(FName(*Id)))
			{
				WarnOnce(TEXT("line_") + Id, FString::Printf(TEXT("%s: unknown line '%s'"), *R.Where, *Id));
			}
			if (Dl) { Dl->Play(FName(*Id), bInt, b2D); }
			LinesStarted.Add(FName(*Id));
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN say %s%s mt=%.2f"), *Id, bInt ? TEXT(" (interrupt)") : TEXT(""), MissionTime());
		}
		return true;
	}
	if (Verb == TEXT("wait"))
	{
		R.WaitUntil = Now() + FMath::Max(0.0, JNum(Act, TEXT("wait"), 0.0));
		return false;
	}
	if (Verb == TEXT("wait_lines"))
	{
		R.bWaitLines = true;
		return false;
	}
	if (Verb == TEXT("wait_until"))
	{
		R.WaitCond = S;
		return false;
	}
	if (Verb == TEXT("spawn") || Verb == TEXT("spawn_group"))
	{
		for (const FString& N : StrList(Arg))
		{
			if (Verb == TEXT("spawn"))
			{
				if (FActorRt* A = FindRt(N)) { SpawnActor(*A, R.Where); }
				else { WarnOnce(TEXT("spawn_") + N, FString::Printf(TEXT("%s: spawn: unknown actor '%s'"), *R.Where, *N)); }
			}
			else
			{
				int32 Cnt = 0;
				for (FActorRt& A : Actors) { if (A.Group == FName(*N)) { SpawnActor(A, R.Where); ++Cnt; } }
				if (Cnt == 0) { WarnOnce(TEXT("grp_") + N, FString::Printf(TEXT("%s: spawn_group: empty group '%s'"), *R.Where, *N)); }
			}
		}
		return true;
	}
	if (Verb == TEXT("despawn") || Verb == TEXT("despawn_group"))
	{
		for (const FString& N : StrList(Arg))
		{
			if (Verb == TEXT("despawn"))
			{
				if (FActorRt* A = FindRt(N)) { DespawnActor(*A); }
			}
			else
			{
				for (FActorRt& A : Actors) { if (A.Group == FName(*N)) { DespawnActor(A); } }
			}
		}
		return true;
	}
	if (Verb == TEXT("objective"))
	{
		if (const TSharedPtr<FJsonObject> Ob = JObj(Act, TEXT("objective"))) { ApplyObjective(Ob); }
		return true;
	}
	if (Verb == TEXT("complete") || Verb == TEXT("fail_objective"))
	{
		for (const FString& Id : StrList(Arg)) { SetObjectiveState(Id, Verb == TEXT("complete") ? FBRObjective::EState::Done : FBRObjective::EState::Failed); }
		return true;
	}
	if (Verb == TEXT("progress"))
	{
		FBRObjective* O = Objectives.FindByPredicate([&S](const FBRObjective& X) { return X.Id == FName(*S); });
		if (!O)
		{
			WarnOnce(TEXT("obj_") + S, FString::Printf(TEXT("%s: progress: objective '%s' does not exist"), *R.Where, *S));
			return true;
		}
		O->Progress += static_cast<int32>(JNum(Act, TEXT("by"), 1.0));
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN objective %s progress %d/%d"), *S, O->Progress, O->Count);
		if (O->Count > 0 && O->Progress >= O->Count && O->State == FBRObjective::EState::Active)
		{
			SetObjectiveState(S, FBRObjective::EState::Done);
		}
		else if (UBRCampaignSubsystem* C = Camp())
		{
			C->OnObjectivesChanged.Broadcast();
		}
		return true;
	}
	if (Verb == TEXT("threat") || Verb == TEXT("surrender") || Verb == TEXT("hold") || Verb == TEXT("release"))
	{
		ForTargets(Arg, [&](FActorRt& A)
		{
			if (UBRHostileComponent* C = HostileOf(A))
			{
				if (Verb == TEXT("threat")) { C->StartThreat(); }
				else if (Verb == TEXT("surrender")) { C->Surrender(); }
				else { C->Hold(Verb == TEXT("hold")); }
				UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN %s %s mt=%.2f"), *Verb, *A.Name.ToString(), MissionTime());
			}
		});
		return true;
	}
	if (Verb == TEXT("target"))
	{
		const FString At = JStr(Act, TEXT("at"), TEXT("player"));
		AActor* Tgt = At.Equals(TEXT("player"), ESearchCase::IgnoreCase) ? PlayerPawn(World) : FindActorByName(FName(*At));
		if (!Tgt) { WarnOnce(TEXT("tgt_") + At, FString::Printf(TEXT("%s: target at '%s' is not live"), *R.Where, *At)); }
		ForTargets(Arg, [&](FActorRt& A) { if (UBRHostileComponent* C = HostileOf(A)) { C->SetTarget(Tgt); } });
		return true;
	}
	if (Verb == TEXT("move"))
	{
		FVector To;
		FString E;
		if (!ResolvePos(Act->TryGetField(TEXT("to")), To, &E))
		{
			WarnOnce(R.Where + TEXT("move"), FString::Printf(TEXT("%s: move: %s"), *R.Where, *E));
			return true;
		}
		const TSharedPtr<FJsonValue> Sp = Act->TryGetField(TEXT("speed"));
		float Ms = 1.4f;
		if (Sp.IsValid() && Sp->Type == EJson::Number) { Ms = static_cast<float>(Sp->AsNumber()); }
		else if (ValStr(Sp) == TEXT("run")) { Ms = 3.5f; }
		ForTargets(Arg, [&](FActorRt& A)
		{
			if (A.bPerson)
			{
				if (UBRHostileComponent* C = HostileOf(A)) { C->MoveTo(To, Ms); }
			}
			else if (AActor* Ac = A.Actor.Get())
			{
				Ac->SetActorLocation(FVector(To.X, To.Y, Ac->GetActorLocation().Z), false, nullptr, ETeleportType::TeleportPhysics);
			}
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN move %s -> (%.0f %.0f) %.1f m/s"), *A.Name.ToString(), To.X, To.Y, Ms);
		});
		return true;
	}
	if (Verb == TEXT("state"))
	{
		const FString Vs = JStr(Act, TEXT("value"), TEXT("calm"));
		EBRHumanState HS;
		if (!ParseHumanState(Vs, HS))
		{
			WarnOnce(TEXT("st_") + Vs, FString::Printf(TEXT("%s: unknown state '%s'"), *R.Where, *Vs));
			return true;
		}
		const float Hold = static_cast<float>(JNum(Act, TEXT("s"), HS == EBRHumanState::Calm ? 0.0 : 3600.0));
		ForTargets(Arg, [&](FActorRt& A)
		{
			if (UBRHumanBrainComponent* B = A.Actor.IsValid() ? A.Actor->FindComponentByClass<UBRHumanBrainComponent>() : nullptr) { B->ForceState(HS, Hold); }
		});
		return true;
	}
	if (Verb == TEXT("hold_prop"))
	{
		const FName What(*JStr(Act, TEXT("value"), TEXT("none")));
		ForTargets(Arg, [&](FActorRt& A) { if (UBRHostileComponent* C = HostileOf(A)) { C->SetHeld(What); } });
		return true;
	}
	if (Verb == TEXT("flag"))
	{
		const TSharedPtr<FJsonValue> Vv = Act->TryGetField(TEXT("value"));
		SetRunFlag(S, Vv.IsValid() ? ValStr(Vv) : FString(TEXT("1")));
		return true;
	}
	if (Verb == TEXT("stat"))
	{
		if (Act->HasField(TEXT("set"))) { Stats.Add(S, JNum(Act, TEXT("set"), 0.0)); }
		else { AddStat(S, JNum(Act, TEXT("add"), 1.0)); }
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN stat %s=%g"), *S, StatV(S));
		return true;
	}
	if (Verb == TEXT("timer"))
	{
		const TSharedPtr<FJsonObject> T = JObj(Act, TEXT("timer"));
		FTimerRt Tm;
		Tm.Id = FName(*JStr(T, TEXT("id"), TEXT("timer")));
		Tm.Label = FText::FromString(JStr(T, TEXT("label")));
		Tm.StartT = Now();
		Tm.EndT = Now() + JNum(T, TEXT("s"), 10.0);
		Tm.bHidden = JBool(T, TEXT("hidden"), false);
		Timers.RemoveAll([&Tm](const FTimerRt& X) { return X.Id == Tm.Id; });
		Timers.Add(Tm);
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN timer %s %.1f s '%s'"), *Tm.Id.ToString(), Tm.EndT - Tm.StartT, *Tm.Label.ToString());
		return true;
	}
	if (Verb == TEXT("timer_stop"))
	{
		for (FTimerRt& T : Timers) { if (T.Id == FName(*S)) { T.bStopped = true; } }
		return true;
	}
	if (Verb == TEXT("prompt"))
	{
		PromptText = FText::FromString(S);
		PromptUntil = Now() + JNum(Act, TEXT("s"), 2.0);
		return true;
	}
	if (Verb == TEXT("toast"))
	{
		if (UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(World)) { F->Toast(FText::FromString(S), static_cast<float>(JNum(Act, TEXT("s"), 3.0))); }
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN toast '%s'"), *S);
		return true;
	}
	if (Verb == TEXT("tone"))
	{
		if (S == TEXT("stop")) { BRModes::PlayTone(World, 1200.0f, 0.45f, 0.7f, true); }
		else if (S == TEXT("fail")) { BRModes::PlayTone(World, 380.0f, 0.6f, 0.7f, true); }
		else { BRModes::PlayTone(World, 1900.0f, 0.28f, 0.7f, true); }
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN tone %s mt=%.2f"), *S, MissionTime());
		return true;
	}
	if (Verb == TEXT("course"))
	{
		StartCourse(JObj(Act, TEXT("course")));
		return true;
	}
	if (Verb == TEXT("loadout"))
	{
		ApplyLoadoutJson(JObj(Act, TEXT("loadout")));
		return true;
	}
	if (Verb == TEXT("teleport"))
	{
		FVector P;
		FString E;
		if (ResolvePos(Arg, P, &E))
		{
			MovePlayerTo(P, static_cast<float>(JNum(Act, TEXT("yaw"), 0.0)), static_cast<float>(JNum(Act, TEXT("pitch"), 0.0)));   // W14 CORE
		}
		else
		{
			WarnOnce(R.Where + TEXT("tp"), FString::Printf(TEXT("%s: teleport: %s"), *R.Where, *E));
		}
		return true;
	}
	if (Verb == TEXT("wind"))
	{
		if (UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>())
		{
			if (!bWindSaved) { SavedWind = Sh->WindSpeedMs; SavedWindFrom = Sh->WindFromDeg; SavedGust = Sh->Gust; bWindSaved = true; }
			Sh->WindSpeedMs = static_cast<float>(JNum(Act, TEXT("wind"), Sh->WindSpeedMs));
			Sh->WindFromDeg = static_cast<float>(JNum(Act, TEXT("from"), Sh->WindFromDeg));
			Sh->Gust = static_cast<float>(JNum(Act, TEXT("gust"), Sh->Gust));
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN wind %.1f m/s from %.0f gust %.2f"), Sh->WindSpeedMs, Sh->WindFromDeg, Sh->Gust);
		}
		return true;
	}
	if (Verb == TEXT("boom"))
	{
		ForTargets(Arg, [&](FActorRt& A)
		{
			AActor* Ac = A.Actor.Get();
			if (!Ac) { return; }
			if (UBRExplosiveBehaviour* E = Ac->FindComponentByClass<UBRExplosiveBehaviour>())
			{
				E->Detonate();
			}
			else if (UBRBoomSubsystem* B = World->GetSubsystem<UBRBoomSubsystem>())
			{
				B->Explode(Ac->GetActorLocation(), static_cast<float>(JNum(Act, TEXT("tnt"), 0.5)));
			}
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN boom %s mt=%.2f"), *A.Name.ToString(), MissionTime());
		});
		return true;
	}
	if (Verb == TEXT("sound"))
	{
		FString Path = S;
		if (!Path.Contains(TEXT(".")))
		{
			Path += TEXT(".") + FPaths::GetBaseFilename(Path);
		}
		USoundBase* Snd = LoadObject<USoundBase>(nullptr, *Path);
		if (!Snd)
		{
			WarnOnce(TEXT("snd_") + S, FString::Printf(TEXT("%s: sound '%s' not found"), *R.Where, *S));
			return true;
		}
		const float Vol = static_cast<float>(JNum(Act, TEXT("volume"), 1.0));
		const FString At = JStr(Act, TEXT("at"));
		if (AActor* Ac = At.IsEmpty() ? nullptr : FindActorByName(FName(*At))) { UGameplayStatics::PlaySoundAtLocation(World, Snd, Ac->GetActorLocation(), Vol); }
		else { UGameplayStatics::PlaySound2D(World, Snd, Vol); }
		return true;
	}
	if (Verb == TEXT("combat"))
	{
		if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World)) { Pa->SetCombatEnabled(JBool(Act, TEXT("combat"), true)); }
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN combat %d"), JBool(Act, TEXT("combat"), true) ? 1 : 0);
		return true;
	}
	if (Verb == TEXT("range_reset"))
	{
		RangeReset();
		return true;
	}
	if (Verb == TEXT("end"))
	{
		const bool bOk = S != TEXT("fail");
		EndMission(bOk, JStr(Act, TEXT("reason"), bOk ? FString() : FString(TEXT("Mission failed."))), JStr(Act, TEXT("line")));
		return false;
	}
	if (Verb == TEXT("go"))
	{
		if (S == TEXT("@success")) { EndMission(true, FString(), FString()); return false; }
		if (S == TEXT("@fail")) { EndMission(false, JStr(Act, TEXT("reason"), TEXT("Mission failed.")), JStr(Act, TEXT("line"))); return false; }
		if (const int32* I = PhaseIndex.Find(S)) { PendingGo = *I; PendingGoWhy = R.Where + TEXT(" go"); return false; }
		WarnOnce(TEXT("go_") + S, FString::Printf(TEXT("%s: go: no phase '%s'"), *R.Where, *S));
		return true;
	}
	if (Verb == TEXT("log"))
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN log %s mt=%.2f"), *S, MissionTime());
		return true;
	}
	if (Verb == TEXT("spotter"))
	{
		const TSharedPtr<FJsonObject> Sp = JObj(Act, TEXT("spotter"));
		Spotter = FSpotterRt();
		if (Sp.IsValid())
		{
			Spotter.bOn = true;
			Spotter.Targets = StrList(Sp->TryGetField(TEXT("targets")));
			Spotter.Speaker = JStr(Sp, TEXT("speaker"), TEXT("okafor"));
			Spotter.Prefix = JStr(Sp, TEXT("prefix"), Spotter.Speaker + TEXT("_bark_"));
			Spotter.bToast = JBool(Sp, TEXT("toast"), true);
		}
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN spotter %s (%d targets, %s)"), Spotter.bOn ? TEXT("on") : TEXT("off"), Spotter.Targets.Num(), *Spotter.Prefix);
		return true;
	}
	if (Verb == TEXT("command"))
	{
		// scripted verbal command ("drop" | "hands" | "down") from an actor or the player, heard within "radius" m
		const FString From = JStr(Act, TEXT("from"), TEXT("player"));
		FVector At = BRModes::PlayerEye(World);
		if (AActor* Ac = From.Equals(TEXT("player"), ESearchCase::IgnoreCase) ? nullptr : FindActorByName(FName(*From))) { At = Ac->GetActorLocation(); }
		UBRHostileComponent::BroadcastCommand(World, At, FName(*S), static_cast<float>(JNum(Act, TEXT("radius"), 40.0)));
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN command %s from %s"), *S, *From);
		return true;
	}
	WarnOnce(TEXT("verb_") + Verb, FString::Printf(TEXT("%s: verb '%s' not handled"), *R.Where, *Verb));
	return true;
}

void FBRCampaignMission::RangeReset()
{
	// UBRShotSubsystem::ResetRange respawns every spawned actor from its record (key H): the mission's live actors are
	// despawned first and spawned again fresh afterwards, so the mission keeps track of them.
	TArray<int32> Live;
	for (int32 I = 0; I < Actors.Num(); ++I)
	{
		if (Actors[I].Actor.IsValid())
		{
			Live.Add(I);
			DespawnActor(Actors[I]);
		}
	}
	if (UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>())
	{
		Sh->ResetRange();
	}
	for (int32 I : Live)
	{
		FActorRt& A = Actors[I];
		A.bWasDown = A.bWasNeutralized = A.bWasDead = A.bDeathHandled = false;
		TestThreats.Remove(A.Name);   // a fresh actor: test overrides of the old one do not carry over
		SpawnActor(A, TEXT("range_reset"));
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN range_reset: %d actors respawned"), Live.Num());
}

// ─── courses ────────────────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::StartCourse(const TSharedPtr<FJsonObject>& Cj)
{
	using namespace BRCampMis;
	if (!Cj.IsValid())
	{
		WarnOnce(TEXT("course"), TEXT("course: needs an object"));
		return;
	}
	if (ActiveCourse != INDEX_NONE)
	{
		FinishCourse(TEXT("a new course started"));
	}
	FCourseRt C;
	C.Id = JStr(Cj, TEXT("id"), FString::Printf(TEXT("c%d"), Courses.Num() + 1));
	C.Label = JStr(Cj, TEXT("label"), C.Id);
	C.Targets = StrList(Cj->TryGetField(TEXT("targets")));
	C.Rounds = FMath::Max(1, static_cast<int32>(JNum(Cj, TEXT("rounds"), 1.0)));
	if (const TArray<TSharedPtr<FJsonValue>>* Pa = JArr(Cj, TEXT("par")); Pa && Pa->Num() > 0)
	{
		C.Par = static_cast<float>(FMath::Max(0.2, (*Pa)[FMath::Clamp(Difficulty, 0, Pa->Num() - 1)]->AsNumber()));   // [recruit, agent, veteran]
	}
	else
	{
		C.Par = static_cast<float>(FMath::Max(0.2, JNum(Cj, TEXT("par"), 5.0)));
	}
	C.bFirstHit = JStr(Cj, TEXT("count")) == TEXT("first_hit");
	C.ReloadAfter = static_cast<int32>(JNum(Cj, TEXT("reloadAfter"), 0.0));
	C.bBeep = JStr(Cj, TEXT("start"), TEXT("beep")) != TEXT("now");
	for (const FString& T : C.Targets)
	{
		if (FActorRt* A = FindRt(T))
		{
			if (!A->Actor.IsValid()) { WarnOnce(TEXT("ct_") + T, FString::Printf(TEXT("course %s: target '%s' is not spawned"), *C.Id, *T)); }
			A->bFallen = false;
			A->Fall = 0.0f;
			A->TgtHits = 0;
			if (AActor* Ac = A->Actor.Get()) { Ac->SetActorTransform(A->BaseXf, false, nullptr, ETeleportType::TeleportPhysics); }
			A->bWasDown = false;
		}
	}
	const double Delay = Cj->HasField(TEXT("delay")) ? JNum(Cj, TEXT("delay"), 2.0) : Rng.FRandRange(1.0f, 3.0f);
	if (C.bBeep)
	{
		C.State = 0;
		C.StandbyUntil = Now() + Delay;
	}
	else
	{
		C.State = 1;
		C.T0 = Now();
		BRModes::PlayTone(World, 1900.0f, 0.28f, 0.7f, true);
		if (C.ReloadAfter > 0)
		{
			if (ABRWeaponCharacter* Pc = Cast<ABRWeaponCharacter>(PlayerPawn(World))) { Pc->DebugSetRounds(C.ReloadAfter); }
		}
	}
	ActiveCourse = Courses.Add(C);
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s '%s': %d rounds, par %.2f s, %d targets, %s (delay %.2f s) mt=%.2f"), *C.Id, *C.Label, C.Rounds, C.Par, C.Targets.Num(),
	       C.bBeep ? TEXT("beep") : TEXT("now"), C.bBeep ? Delay : 0.0, MissionTime());
}

void FBRCampaignMission::TickCourse()
{
	if (!Courses.IsValidIndex(ActiveCourse))
	{
		return;
	}
	FCourseRt& C = Courses[ActiveCourse];
	const double T = Now();
	if (C.State == 0 && T >= C.StandbyUntil)
	{
		C.State = 1;
		C.T0 = T;
		BRModes::PlayTone(World, 1900.0f, 0.28f, 0.7f, true);
		if (C.ReloadAfter > 0)
		{
			// the string forces a reload: the gun holds ReloadAfter rounds at the beep (m1 stage 3)
			if (ABRWeaponCharacter* Pc = Cast<ABRWeaponCharacter>(BRCampMis::PlayerPawn(World))) { Pc->DebugSetRounds(C.ReloadAfter); }
		}
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s BEEP mt=%.3f%s"), *C.Id, MissionTime(), C.ReloadAfter > 0 ? *FString::Printf(TEXT(" (gun loaded with %d)"), C.ReloadAfter) : TEXT(""));
	}
	if (C.State == 1)
	{
		bool bAllResolved = true;
		for (const FCourseShot& S : C.Shots) { bAllResolved &= S.bResolved; }
		const double ParEnd = C.T0 + C.Par;
		if ((C.Shots.Num() >= C.Rounds && bAllResolved) || (T > ParEnd && bAllResolved) || T > ParEnd + 3.0)
		{
			FinishCourse(C.Shots.Num() >= C.Rounds ? TEXT("rounds fired") : TEXT("par time"));
		}
	}
}

void FBRCampaignMission::FinishCourse(const FString& Why)
{
	if (!Courses.IsValidIndex(ActiveCourse))
	{
		return;
	}
	FCourseRt& C = Courses[ActiveCourse];
	C.State = 2;
	C.DoneT = Now();
	C.Points = 0;
	int32 NA = 0, NC = 0, ND = 0, NM = 0;
	for (const FCourseShot& S : C.Shots)
	{
		C.Points += S.Pts;
		if (S.Zone == TEXT("A")) ++NA; else if (S.Zone == TEXT("C")) ++NC; else if (S.Zone == TEXT("D")) ++ND; else ++NM;
	}
	NM += FMath::Max(0, C.Rounds - C.Shots.Num());   // rounds not fired within par are misses
	const int32 Max = C.Rounds * 5;
	Stats.Add(FString::Printf(TEXT("course:%s"), *C.Id), C.Points);
	Stats.Add(FString::Printf(TEXT("course_pct:%s"), *C.Id), Max > 0 ? 100.0 * C.Points / Max : 0.0);
	int32 SumP = 0, SumMax = 0;
	TSet<FString> Seen;
	for (int32 I = Courses.Num() - 1; I >= 0; --I)   // the latest run of each course id counts (re-shoots replace)
	{
		const FCourseRt& X = Courses[I];
		if (X.State != 2 || Seen.Contains(X.Id)) { continue; }
		Seen.Add(X.Id);
		SumP += X.Points;
		SumMax += X.Rounds * 5;
	}
	Stats.Add(TEXT("qual"), SumMax > 0 ? 100.0 * SumP / SumMax : 0.0);
	Stats.Add(TEXT("course_points"), SumP);
	BRModes::PlayTone(World, 1200.0f, 0.45f, 0.7f, true);
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s done (%s): %d/%d points (%.0f%%) A %d C %d D %d miss %d, early %d late %d extra %d; qual %.1f%% mt=%.2f"), *C.Id, *Why, C.Points, Max,
	       Max > 0 ? 100.0 * C.Points / Max : 0.0, NA, NC, ND, NM, C.Early, C.Late, C.Extra, StatV(TEXT("qual")), MissionTime());
	ActiveCourse = INDEX_NONE;
}

void FBRCampaignMission::ScoreCourseShot(const FBRShotOutcome& O, bool& bScored)
{
	using namespace BRCampMis;
	if (!Courses.IsValidIndex(ActiveCourse))
	{
		return;
	}
	FCourseRt& C = Courses[ActiveCourse];
	FCourseShot* S = nullptr;
	for (FCourseShot& X : C.Shots)
	{
		const double D = FMath::Abs(X.FireT - CurFireT);
		if (!X.bResolved && D < 0.15 && (!S || D < FMath::Abs(S->FireT - CurFireT))) { S = &X; }
	}
	if (!S)
	{
		return;
	}
	S->bResolved = true;
	const FVector Muzzle = CurMuzzle, Dir = CurDir;
	const TSharedPtr<FJsonObject> Pts = JObj(Score, TEXT("course"));
	auto ZonePts = [&Pts](const FString& Z, int32 Kind) -> int32
	{
		if (Kind != 1) { return static_cast<int32>(JNum(Pts, TEXT("steel"), 5.0)); }
		if (Z == TEXT("A")) return static_cast<int32>(JNum(Pts, TEXT("A"), 5.0));
		if (Z == TEXT("C")) return static_cast<int32>(JNum(Pts, TEXT("C"), 4.0));
		if (Z == TEXT("D")) return static_cast<int32>(JNum(Pts, TEXT("D"), 2.0));
		return 0;
	};
	const float VAvg = FMath::Max(50.0f, O.Card.MvMs * 0.97f) * 100.0f;
	double BestS = 1e12;
	FActorRt* BestA = nullptr;
	FString BestZone;
	FVector BestX = FVector::ZeroVector;
	for (const FString& Tn : C.Targets)
	{
		FActorRt* A = FindRt(Tn);
		if (!A)
		{
			if (!O.RangeTargetId.IsEmpty() && O.RangeTargetId == Tn && BestS > 1e11)
			{
				BestS = 1e11;
				BestZone = TEXT("A");
				S->Target = FName(*Tn);
			}
			continue;
		}
		AActor* Ac = A->Actor.Get();
		if (!Ac || A->bFallen) { continue; }
		if (A->TgtKind == 4 || A->TgtKind == 0)
		{
			bool bHit = O.HitActor.Get() == Ac;
			for (const TWeakObjectPtr<AActor>& Th : O.Through) { bHit |= Th.Get() == Ac; }
			if (bHit)
			{
				const double Sd = FVector::Dist(Muzzle, Ac->GetActorLocation());
				if (Sd < BestS) { BestS = Sd; BestA = A; BestZone = TEXT("A"); BestX = O.Card.ImpactCm; }
			}
			continue;
		}
		const double Dn = FVector::DotProduct(Dir, A->N);
		if (Dn >= -1e-4) { continue; }
		const double Sd = FVector::DotProduct(A->Centre - Muzzle, A->N) / Dn;
		if (Sd <= 0.0 || O.Card.RangeM * 100.0 < Sd - 5.0) { continue; }
		FVector X = Muzzle + Dir * Sd;
		X.Z -= 0.5 * 980.665 * FMath::Square(Sd / VAvg);
		const float U = FVector::DotProduct(X - A->Centre, A->R), V = static_cast<float>(X.Z - A->Centre.Z);
		FString Zone;
		if (A->TgtKind == 3)
		{
			if (U * U + V * V <= FMath::Square(A->D * 0.5f)) { Zone = TEXT("A"); }
		}
		else
		{
			for (const FZoneRect& Z : A->Zones)
			{
				if (U >= Z.U0 && U <= Z.U1 && V >= Z.V0 && V <= Z.V1) { Zone = Z.Z; break; }
			}
		}
		if (!Zone.IsEmpty() && Sd < BestS)
		{
			BestS = Sd;
			BestA = A;
			BestZone = Zone;
			BestX = X;
		}
	}
	if (BestZone.IsEmpty())
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s shot %d: miss"), *C.Id, C.Shots.IndexOfByPredicate([S](const FCourseShot& X) { return &X == S; }) + 1);
		return;
	}
	S->Zone = BestZone;
	if (BestA)
	{
		S->Target = BestA->Name;
		S->Pts = ZonePts(BestZone, BestA->TgtKind);
		BestA->bHitByPlayer = true;
		if (C.bFirstHit && C.Scored.Contains(BestA->Name))
		{
			S->Pts = 0;   // "first_hit": each target scores once
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s: %s already scored (first_hit)"), *C.Id, *BestA->Name.ToString());
		}
		C.Scored.Add(BestA->Name);
		BestA->TgtHits++;
		if (BestA->TgtKind == 1 || BestA->TgtKind == 2)
		{
			if (UBRTargetSubsystem* Ts = World->GetSubsystem<UBRTargetSubsystem>())
			{
				const FString Gun = O.GunId.ToString();
				const float Dia = Gun == TEXT("p17") ? 0.009f : Gun == TEXT("m82") ? 0.0129f : Gun == TEXT("m700") ? 0.0078f : 0.0057f;
				if (AActor* Ac = BestA->Actor.Get()) { Ts->AddMark(Ac->GetRootComponent(), BestX + BestA->N * 0.3f, BestA->N, Dia, BestA->TgtKind != 1); }
			}
		}
		if (BestA->TgtKind == 3 && BestA->FallDeg > 0.0f) { BestA->bFallen = true; }
	}
	else
	{
		S->Pts = ZonePts(BestZone, 2);
	}
	bScored = true;
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s shot t=%.3f -> %s %s (%d pts)"), *C.Id, S->FireT - C.T0, *S->Target.ToString(), *S->Zone, S->Pts);
}

// ─── shots and judgment ─────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::OnShotFired(const FBRShotRequest& Req)
{
	APawn* Pp = BRCampMis::PlayerPawn(World);
	const bool bPlayer = !Req.Shooter.IsValid() || Req.Shooter.Get() == Pp;
	FFired F;
	F.T = Now();
	F.Muzzle = Req.MuzzleCm;
	F.Dir = Req.Dir;
	F.bPlayer = bPlayer;
	Fired.Add(F);
	if (Fired.Num() > 64) { Fired.RemoveAt(0); }
	if (!bPlayer || !IsRunning())
	{
		return;
	}
	AddStat(TEXT("shots"), 1.0);
	++PhaseShots;
	if (Courses.IsValidIndex(ActiveCourse))
	{
		FCourseRt& C = Courses[ActiveCourse];
		if (C.State == 0)
		{
			++C.Early;
			AddStat(TEXT("early_shots"), 1.0);
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s early shot (before the beep): not scored"), *C.Id);
		}
		else if (C.State == 1)
		{
			if (F.T > C.T0 + C.Par + 1e-3)
			{
				++C.Late;
				AddStat(TEXT("late_shots"), 1.0);
				UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s late shot (+%.2f s after par): not scored"), *C.Id, F.T - C.T0 - C.Par);
			}
			else if (C.Shots.Num() >= C.Rounds)
			{
				++C.Extra;
				UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN course %s extra round: not scored"), *C.Id);
			}
			else
			{
				FCourseShot S;
				S.FireT = F.T;
				C.Shots.Add(S);
			}
		}
	}
}

void FBRCampaignMission::OnShot(const FBRShotOutcome& O)
{
	// the trigger pull this outcome belongs to: the nearest unused record within 0.15 s (FireWorldTimeS is impact - TOF)
	FFired* Best = nullptr;
	for (FFired& F : Fired)
	{
		const double D = FMath::Abs(F.T - O.FireWorldTimeS);
		if (!F.bUsed && D < 0.15 && (!Best || D < FMath::Abs(Best->T - O.FireWorldTimeS))) { Best = &F; }
	}
	bCurMatched = Best != nullptr;
	CurFireT = Best ? Best->T : O.FireWorldTimeS;
	CurMuzzle = Best ? Best->Muzzle : BRModes::PlayerEye(World);
	CurDir = Best ? Best->Dir : (O.Card.ImpactCm - CurMuzzle).GetSafeNormal();
	const bool bPlayer = Best ? Best->bPlayer : true;
	if (Best) { Best->bUsed = true; }
	if (!bPlayer || !IsRunning())
	{
		return;
	}
	bool bScored = false;
	if (!O.RangeTargetId.IsEmpty())
	{
		RtHits.FindOrAdd(O.RangeTargetId) += 1;
		bScored = true;
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN range target hit %s (%d)"), *O.RangeTargetId, RtHits[O.RangeTargetId]);
	}
	// people: everyone the bullet went through first, then what stopped it
	// in the order the bullet met them: FBRShotOutcome::Through = perforated (first = the first object hit), then the stop.
	// A person counts as hit "through over-penetration" only if the bullet had passed through something else first.
	TArray<TPair<AActor*, bool>> Hit;
	for (const TWeakObjectPtr<AActor>& Th : O.Through)
	{
		if (AActor* A = Th.Get()) { Hit.Add(TPair<AActor*, bool>(A, Hit.Num() > 0)); }
	}
	if (AActor* A = O.HitActor.Get()) { Hit.Add(TPair<AActor*, bool>(A, Hit.Num() > 0)); }
	for (const TPair<AActor*, bool>& H : Hit)
	{
		if (!bScored && Actors.ContainsByPredicate([&H](const FActorRt& A) { return A.Actor.Get() == H.Key; }))
		{
			bScored = true;
		}
	}
	if (bScored)
	{
		AddStat(TEXT("hits"), 1.0);   // counted before the rulings: a Vip ruling ends the mission
	}
	const bool bCountedHit = bScored;
	for (const TPair<AActor*, bool>& H : Hit)
	{
		for (FActorRt& A : Actors)
		{
			if (A.Actor.Get() != H.Key) { continue; }
			if (A.bPerson)
			{
				Judge(A, O, H.Value);
			}
			else
			{
				A.bHitByPlayer = true;   // hit:<prop> (m3 glint drill)
				++A.PlayerHits;
				UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN prop hit %s%s mt=%.2f"), *A.Name.ToString(), H.Value ? TEXT(" (through)") : TEXT(""), MissionTime());
			}
			bScored = true;
			break;
		}
		if (bEnded) { return; }
	}
	ScoreCourseShot(O, bScored);
	if (bScored && !bCountedHit) { AddStat(TEXT("hits"), 1.0); }
	if (Spotter.bOn) { SpotterCall(O); }
}

void FBRCampaignMission::Judge(FActorRt& A, const FBRShotOutcome& O, bool bThrough)
{
	using namespace BRCampMis;
	if (A.Role == EBRCampaignRole::None)
	{
		return;
	}
	const FString Key = FString::Printf(TEXT("%.4f|%s"), CurFireT, *A.Name.ToString());
	if (JudgedKeys.Contains(Key))
	{
		return;   // one ruling per shot and person
	}
	JudgedKeys.Add(Key);
	A.bHitByPlayer = true;
	++A.PlayerHits;
	const double T = CurFireT;   // the hostile state AT THE TRIGGER PULL
	EBRRuling Rl = EBRRuling::Civilian;
	FString Why;
	EBRThreatState St0 = EBRThreatState::Unarmed;
	const UBRHostileComponent* Hc = UBRHostileComponent::Find(A.Actor.Get());
	switch (A.Role)
	{
	case EBRCampaignRole::Civilian: Rl = EBRRuling::Civilian; Why = TEXT("an unarmed bystander"); break;
	case EBRCampaignRole::Vip: Rl = EBRRuling::Vip; Why = TEXT("the protectee"); break;
	case EBRCampaignRole::Agent: Rl = EBRRuling::Agent; Why = TEXT("a friendly agent"); break;
	default:
	{
		St0 = ThreatAt(A, T);
		if (UBRHostileComponent::IsThreatState(St0))
		{
			// "a threat that had already fired" AT THE TRIGGER PULL: HOSTILE enters Firing with its first shot and stays there while it
			// keeps firing (the timeline is stamped per frame), so the state at T is the shot count at T (not the count at impact)
			const bool bHadFired = St0 == EBRThreatState::Firing;
			Rl = bHadFired ? EBRRuling::JustifiedLate : EBRRuling::Justified;
			const double Ts = Hc ? Hc->GetThreatStartTime() : -1.0;
			Why = Ts >= 0.0 && Ts <= T ? FString::Printf(TEXT("weapon presented %.2f s before the shot"), T - Ts) : FString(TEXT("weapon presented"));
			if (Rl == EBRRuling::JustifiedLate) { Why += TEXT(", after the threat had fired"); }
		}
		else
		{
			// grace windows (score.stopGraceS 0.5 s: a stand-down right after a threat; score.excessiveGraceS 1.0 s from the moment the
			// person went Down: officers cannot see incapacitation at once - stop time ~0.31 s plus seeing the body drop)
			const double StopGrace = FMath::Max(0.0, JNum(Score, TEXT("stopGraceS"), 0.5));
			const double DownGrace = FMath::Max(0.0, JNum(Score, TEXT("excessiveGraceS"), 1.0));
			bool bGrace = false;
			EBRThreatState Before = EBRThreatState::Unarmed;
			double Since = 0.0;
			if (St0 == EBRThreatState::Down)
			{
				for (double Dt = 0.02; Dt <= DownGrace + 1e-6; Dt += 0.02)
				{
					const EBRThreatState Sx = ThreatAt(A, T - Dt);
					if (Sx != EBRThreatState::Down) { Before = Sx; Since = Dt; break; }
				}
				bGrace = Since > 0.0 && UBRHostileComponent::IsThreatState(Before);   // went down < DownGrace ago, from a threat
			}
			else if (St0 == EBRThreatState::StandingDown || St0 == EBRThreatState::Surrendered || St0 == EBRThreatState::Disarmed)
			{
				for (double Dt = 0.05; Dt <= StopGrace + 1e-6 && !bGrace; Dt += 0.05)
				{
					bGrace = UBRHostileComponent::IsThreatState(ThreatAt(A, T - Dt));
				}
			}
			if (bGrace && St0 == EBRThreatState::Down)
			{
				Rl = Before == EBRThreatState::Firing ? EBRRuling::JustifiedLate : EBRRuling::Justified;
				Why = FString::Printf(TEXT("follow-up %.2f s after the threat went down (within the %.1f s grace)"), Since, DownGrace);
			}
			else if (bGrace)
			{
				Rl = EBRRuling::Justified;
				Why = FString::Printf(TEXT("within %.1f s of the threat ending (stop-time grace)"), StopGrace);
			}
			else if (St0 == EBRThreatState::StandingDown || St0 == EBRThreatState::Surrendered || St0 == EBRThreatState::Disarmed)
			{
				Rl = EBRRuling::Surrendered;
				Why = FString::Printf(TEXT("the person had %s"), St0 == EBRThreatState::StandingDown ? TEXT("started to stand down") : St0 == EBRThreatState::Disarmed ? TEXT("lost the weapon") : TEXT("surrendered"));
			}
			else if (St0 == EBRThreatState::Down)
			{
				Rl = EBRRuling::Excessive;
				Why = TEXT("the person was already down");
			}
			else if (St0 == EBRThreatState::Unarmed)
			{
				const FString Wpn = JStr(JObj(A.Spec, TEXT("arm")), TEXT("weapon"), TEXT("none"));
				if (Wpn == TEXT("none") || Wpn.IsEmpty())
				{
					Rl = EBRRuling::Civilian;
					Why = TEXT("an unarmed person");
				}
				else
				{
					Rl = EBRRuling::Premature;
					Why = TEXT("no weapon presented");
				}
			}
			else
			{
				Rl = EBRRuling::Premature;
				Why = FString::Printf(TEXT("weapon not presented yet (%s)"), ThreatName(St0));
			}
		}
		break;
	}
	}
	const TSharedPtr<FJsonObject> Rp = JObj(Score, TEXT("rulings"));
	static const TMap<FString, int32> Defaults = {{TEXT("Justified"), 100}, {TEXT("JustifiedLate"), 50}, {TEXT("Premature"), -150}, {TEXT("Surrendered"), -300},
	                                             {TEXT("Excessive"), -100}, {TEXT("Civilian"), -250}, {TEXT("Agent"), -400}, {TEXT("Vip"), -1000}};
	const FString RName = RulingName(Rl);
	const int32 Pts = static_cast<int32>(JNum(Rp, *RName, Defaults.FindRef(RName)));
	switch (Rl)
	{
	case EBRRuling::Justified: AddStat(TEXT("justified"), 1.0); break;
	case EBRRuling::JustifiedLate: AddStat(TEXT("justified_late"), 1.0); break;
	case EBRRuling::Premature: AddStat(TEXT("premature"), 1.0); AddStat(TEXT("unjustified"), 1.0); break;
	case EBRRuling::Surrendered: AddStat(TEXT("surrendered_hits"), 1.0); AddStat(TEXT("unjustified"), 1.0); break;
	case EBRRuling::Excessive: AddStat(TEXT("excessive"), 1.0); break;
	case EBRRuling::Civilian: AddStat(TEXT("civ_hits"), 1.0); AddStat(TEXT("unjustified"), 1.0); break;
	case EBRRuling::Agent: AddStat(TEXT("agent_hits"), 1.0); AddStat(TEXT("unjustified"), 1.0); break;
	case EBRRuling::Vip: AddStat(TEXT("vip_shot"), 1.0); break;
	}
	if (!A.bRuledOnce && Rl == EBRRuling::Justified && (A.Role == EBRCampaignRole::Hostile || A.Role == EBRCampaignRole::Suspect) && UBRHostileComponent::IsThreatState(St0))
	{
		AddStat(TEXT("threats_before_fire"), 1.0);
	}
	A.bRuledOnce = true;
	FBRJudgmentEvent E;
	E.WorldTimeS = T;
	E.MissionTimeS = T - MissionT0;
	E.Actor = A.Name;
	E.ActorName = FText::FromString(A.Label);
	E.Role = A.Role;
	E.Ruling = Rl;
	E.Points = Pts;
	const FString Nice = Rl == EBRRuling::JustifiedLate ? FString(TEXT("Justified (late)")) : RName;
	E.Text = FText::FromString(FString::Printf(TEXT("%s: %s%s"), *Nice, *Why, bThrough ? TEXT(" (over-penetration)") : TEXT("")));
	E.bThrough = bThrough;
	Ledger.Add(E);
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN judge %s (%s) %s %+d state=%s mt=%.2f through=%d bone=%s | %s"), *A.Name.ToString(), RoleName(A.Role), *RName, Pts, ThreatName(St0),
	       E.MissionTimeS, bThrough ? 1 : 0, *O.HitBone.ToString(), *E.Text.ToString());
	if (UBRCampaignSubsystem* C = Camp())
	{
		C->OnJudgment.Broadcast(E);
	}
	if (Rl == EBRRuling::Vip)
	{
		EndMission(false, TEXT("You shot the protectee."), FString());
	}
}

void FBRCampaignMission::OnHostileShotEv(const FBRHostileShot& S)
{
	if (!IsRunning())
	{
		return;
	}
	AddStat(TEXT("hostile_shots"), 1.0);
	AActor* T = S.Target.Get();
	if (!S.bHit || !T)
	{
		return;
	}
	for (FActorRt& A : Actors)
	{
		if (A.Actor.Get() != T) { continue; }
		if (A.Role == EBRCampaignRole::Vip)
		{
			bVipHit = true;
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN vip_hit by %s (%s) mt=%.2f"), *ActorNameOf(S.Shooter.Get()).ToString(), *S.Weapon.ToString(), MissionTime());
		}
		else if (A.Role == EBRCampaignRole::Agent)
		{
			AddStat(TEXT("agents_hit"), 1.0);
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN agent %s hit by %s mt=%.2f"), *A.Name.ToString(), *ActorNameOf(S.Shooter.Get()).ToString(), MissionTime());
		}
	}
}

void FBRCampaignMission::OnPlayerHitEv(const FBRPlayerHit& H)
{
	if (!IsRunning())
	{
		return;
	}
	AddStat(TEXT("player_hits"), 1.0);
	if (H.bFatal || H.HealthAfter <= 0.0f)
	{
		bPlayerDown = true;
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN player hit %s %.0f dmg -> %.0f%s mt=%.2f"), *H.Zone.ToString(), H.Damage, H.HealthAfter, H.bFatal ? TEXT(" FATAL") : TEXT(""), MissionTime());
}

// ─── spotter (m3: Overwatch calls each shot) ──────────────────────────────────────────────────────────────────────────
bool FBRCampaignMission::TargetPoint(const FString& Name, FVector& Out) const
{
	if (const FActorRt* A = FindRt(Name))
	{
		const AActor* Ac = A->Actor.Get();
		if (!Ac) { return false; }
		if (A->TgtKind >= 1 && A->TgtKind <= 3) { Out = A->Centre; return true; }
		return AimPoint(A->Name, A->bPerson ? 30.0f : 0.0f, Out);
	}
	if (UBRTargetSubsystem* Ts = World ? World->GetSubsystem<UBRTargetSubsystem>() : nullptr)
	{
		if (Ts->GetTargets().Num() == 0) { Ts->BindTargets(); }
		for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
		{
			if (T.Id == Name) { Out = T.CenterCm; return true; }
		}
	}
	return false;
}

FString FBRCampaignMission::PickLine(const FString& Prefix)
{
	FBRCampaignRuntime* R = Rt();
	if (!R) { return FString(); }
	TArray<FString> Ids;
	for (const TPair<FName, FBRCampaignRuntime::FLineInfo>& KV : R->Lines())
	{
		const FString Id = KV.Key.ToString();
		if (Id.StartsWith(Prefix)) { Ids.Add(Id); }
	}
	if (Ids.Num() == 0) { return FString(); }
	Ids.Sort();
	return Ids[Rng.RandRange(0, Ids.Num() - 1)];
}

void FBRCampaignMission::SpotterCall(const FBRShotOutcome& O)
{
	const FVector Muzzle = CurMuzzle, Dir = CurDir;
	const FVector Eye = BRModes::PlayerEye(World);
	FString Best;
	FVector Tp = FVector::ZeroVector;
	double BestCos = -2.0;
	for (const FString& T : Spotter.Targets)
	{
		FVector P;
		if (!TargetPoint(T, P)) { continue; }
		const double C = FVector::DotProduct((P - Muzzle).GetSafeNormal(), Dir);
		if (C > BestCos) { BestCos = C; Best = T; Tp = P; }
	}
	if (Best.IsEmpty())
	{
		return;
	}
	bool bHit = O.RangeTargetId == Best;
	if (const FActorRt* A = FindRt(Best); A && A->Actor.IsValid())
	{
		bHit |= O.HitActor.Get() == A->Actor.Get();
		for (const TWeakObjectPtr<AActor>& Th : O.Through) { bHit |= Th.Get() == A->Actor.Get(); }
	}
	UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World);
	FString Line, Call;
	if (bHit)
	{
		Line = PickLine(Spotter.Prefix + TEXT("hit_"));
		Call = FString::Printf(TEXT("Hit, %s"), *Best);
		AddStat(TEXT("spotter_hits"), 1.0);
	}
	else
	{
		const FVector ToT = Tp - Eye, ToI = O.Card.ImpactCm - Eye;
		const double RangeT = ToT.Size2D();
		double Dh = FMath::RadiansToDegrees(FMath::Atan2(ToI.Y, ToI.X) - FMath::Atan2(ToT.Y, ToT.X));
		Dh = FMath::DegreesToRadians(FRotator::NormalizeAxis(Dh)) * 1000.0;   // mrad, + = right
		// Vertical: the shot's bore elevation above the muzzle -> target line, minus the elevation the ballistic solver needs to hit
		// that point at that distance (UBRShotSubsystem::ZeroAngle, sight height 0: drag, the real time of flight). The old estimate
		// (a vacuum drop with the impact's time of flight scaled linearly back to the target's range) overestimated the time at the
		// target -> too much drop -> "low" calls on rounds that passed at or above the target (MISSIONS-A/B, 544 / 455 m).
		double Dv;
		const FVector ToTm = Tp - Muzzle;
		const UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>();
		if (Sh && !O.GunId.IsNone() && ToTm.Size2D() > 100.0)
		{
			const double Need = const_cast<UBRShotSubsystem*>(Sh)->ZeroAngle(O.GunId, O.AmmoId, ToTm.Size() / 100.0, 0.0);
			const double BoreEl = FMath::Atan2(Dir.Z, FVector2D(Dir.X, Dir.Y).Size());
			const double LineEl = FMath::Atan2(ToTm.Z, ToTm.Size2D());
			Dv = (BoreEl - LineEl - Need) * 1000.0;
		}
		else
		{
			Dv = (FMath::Atan2(ToI.Z, ToI.Size2D()) - FMath::Atan2(ToT.Z, RangeT)) * 1000.0;   // no gun data: the impact's direction
		}
		const TCHAR* Axis = FMath::Abs(Dv) >= FMath::Abs(Dh) ? (Dv < 0.0 ? TEXT("short") : TEXT("long")) : (Dh < 0.0 ? TEXT("left") : TEXT("right"));
		Line = PickLine(Spotter.Prefix + Axis + TEXT("_"));
		Call = FString::Printf(TEXT("%.1f mil %s, %.1f mil %s"), FMath::Abs(Dv), Dv < 0.0 ? TEXT("low") : TEXT("high"), FMath::Abs(Dh), Dh < 0.0 ? TEXT("left") : TEXT("right"));
		Stats.Add(TEXT("spotter_dv"), Dv);
		Stats.Add(TEXT("spotter_dh"), Dh);
		AddStat(TEXT("spotter_misses"), 1.0);
	}
	if (!Line.IsEmpty() && Dl) { Dl->Play(FName(*Line)); }
	if (Spotter.bToast)
	{
		if (UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(World)) { F->Toast(FText::FromString(Call), 3.0f); }
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN spotter %s: %s | line %s mt=%.2f"), *Best, *Call, Line.IsEmpty() ? TEXT("-") : *Line, MissionTime());
}

// ─── conditions ─────────────────────────────────────────────────────────────────────────────────────────────────────
bool FBRCampaignMission::Cond(const FString& Text, const FString& Where)
{
	FString Err;
	const TSharedPtr<BRCampaignCond::FNode> N = BRCampaignCond::ParseCached(Text, &Err);
	if (!N)
	{
		WarnOnce(TEXT("cond|") + Text, FString::Printf(TEXT("%s: condition '%s': %s"), *Where, *Text, *Err));
		return false;
	}
	return BRCampaignCond::Eval(N, [this, &Where](const BRCampaignCond::FAtom& A)
	{
		if (!A.Error.IsEmpty())
		{
			WarnOnce(TEXT("atom|") + A.Raw, FString::Printf(TEXT("%s: '%s': %s (false)"), *Where, *A.Raw, *A.Error));
			return false;
		}
		return EvalAtom(A);
	});
}

bool FBRCampaignMission::EvalAtom(const BRCampaignCond::FAtom& A)
{
	using namespace BRCampaignCond;
	if (FBRCampaignRuntime* R = Rt())
	{
		bool bOk = false;
		const bool V = R->EvalStaticAtom(A, bOk, &RunFlags);
		if (bOk) { return V; }
	}
	const FString& N = A.Name;
	const double T = Now();
	UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World);
	auto Num = [&A](double L) { return Compare(L, A.Op, A.Num); };
	auto BoolV = [&A](bool B) { return A.Op.IsEmpty() ? B : Compare(B ? 1.0 : 0.0, A.Op, A.Num); };
	if (N == TEXT("t")) return Num(T - PhaseT0);
	if (N == TEXT("mt")) return Num(MissionTime());
	if (N == TEXT("shots")) return Num(StatV(TEXT("shots")));
	if (N == TEXT("phase_shots")) return Num(PhaseShots);
	if (N == TEXT("qual")) return Num(StatV(TEXT("qual")));
	if (N == TEXT("hits")) return Num(StatV(TEXT("hits")));
	if (N == TEXT("health"))
	{
		const UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World);
		return Num(Pa ? Pa->GetHealth() : 100.0);
	}
	if (N == TEXT("lines_done")) return BoolV(!Dl || !Dl->IsBusy());
	if (N == TEXT("player_down")) return BoolV(bPlayerDown);
	if (N == TEXT("vip_hit")) return BoolV(bVipHit);
	if (N == TEXT("objectives_done"))
	{
		int32 Req = 0, Done = 0;
		for (const FBRObjective& O : Objectives)
		{
			if (O.bOptional) { continue; }
			++Req;
			Done += O.State == FBRObjective::EState::Done ? 1 : 0;
		}
		return BoolV(Req > 0 && Req == Done);
	}
	if (N == TEXT("commanded"))
	{
		const UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World);
		bool B = Pa && Pa->GetLastCommandTime() >= PhaseT0 && Pa->GetLastCommandTime() > LastCmdSeen;
		if (B && !A.Arg.IsEmpty())
		{
			// commanded:<a>: that person was within the command radius of the player when the phase's last command went out
			const AActor* Ac = FindActorByName(FName(*A.Arg));
			const APawn* P = BRCampMis::PlayerPawn(World);
			B = Ac && P && FVector::Dist(Ac->GetActorLocation(), P->GetActorLocation()) <= Pa->GetCommandRadius() * 100.0f;
		}
		return BoolV(B);
	}
	if (N == TEXT("do_done"))
	{
		for (const FRunner& Rn : Runners) { if (Rn.bPhaseDo && Rn.PhaseGen == PhaseGen) { return BoolV(false); } }
		return BoolV(true);
	}
	if (N == TEXT("course_live")) return BoolV(Courses.IsValidIndex(ActiveCourse));
	if (N == TEXT("line_done")) return Dl && Dl->HasPlayed(FName(*A.Arg));
	if (N == TEXT("line_started")) return LinesStarted.Contains(FName(*A.Arg));
	if (N == TEXT("key"))
	{
		for (const FString& K : PhaseKeys) { if (K.Equals(A.Arg, ESearchCase::IgnoreCase)) { return true; } }
		return false;
	}
	if (N == TEXT("phase")) return Phases.IsValidIndex(PhaseIdx) && BRCampMis::JStr(Phases[PhaseIdx], TEXT("id")) == A.Arg;
	if (N == TEXT("visited")) return Visited.Contains(A.Arg);
	if (N == TEXT("rt_hit")) return RtHits.FindRef(A.Arg) > 0;
	if (N == TEXT("rt_hits")) return Num(RtHits.FindRef(A.Arg));
	if (N == TEXT("course_done"))
	{
		for (const FCourseRt& C : Courses) { if (C.Id == A.Arg && C.State == 2) { return true; } }
		return false;
	}
	if (N == TEXT("course")) return Num(StatV(FString::Printf(TEXT("course:%s"), *A.Arg)));
	if (N == TEXT("course_pct")) return Num(StatV(FString::Printf(TEXT("course_pct:%s"), *A.Arg)));
	if (N == TEXT("objective_done") || N == TEXT("objective_failed") || N == TEXT("progress"))
	{
		const FBRObjective* O = Objectives.FindByPredicate([&A](const FBRObjective& X) { return X.Id == FName(*A.Arg); });
		if (N == TEXT("progress")) return Num(O ? O->Progress : 0);
		return O && O->State == (N == TEXT("objective_done") ? FBRObjective::EState::Done : FBRObjective::EState::Failed);
	}
	if (N == TEXT("timer_done") || N == TEXT("timer_running") || N == TEXT("timer"))
	{
		const FTimerRt* Tm = Timers.FindByPredicate([&A](const FTimerRt& X) { return X.Id == FName(*A.Arg); });
		if (N == TEXT("timer_done")) return Tm && Tm->bDone;
		if (N == TEXT("timer_running")) return Tm && !Tm->bDone && !Tm->bStopped;
		return Num(Tm && !Tm->bStopped ? FMath::Max(0.0, Tm->EndT - T) : 0.0);
	}
	if (N == TEXT("stat")) return Num(StatV(A.Arg));
	if (N == TEXT("ruled"))
	{
		FString Who = A.Arg, What;
		A.Arg.Split(TEXT("="), &Who, &What);
		for (const FBRJudgmentEvent& E : Ledger)
		{
			if (E.Actor == FName(*Who) && (What.IsEmpty() || What.Equals(BRCampMis::RulingName(E.Ruling), ESearchCase::IgnoreCase))) { return true; }
		}
		return false;
	}
	// actor and selector atoms
	if (N == TEXT("all_down") || N == TEXT("all_neutralized") || N == TEXT("any_threat") || N == TEXT("any_down") || N == TEXT("any_hit") || N == TEXT("any_aimed") ||
	    N == TEXT("count_neutralized") || N == TEXT("count_down") || N == TEXT("count_hit"))
	{
		TArray<FActorRt*> Sel;
		Select(A.Arg, Sel);
		int32 Cnt = 0;
		bool bAll = Sel.Num() > 0, bAny = false;
		for (FActorRt* X : Sel)
		{
			bool B = false;
			if (N == TEXT("all_down") || N == TEXT("any_down") || N == TEXT("count_down")) { B = IsDownNow(*X); }
			else if (N == TEXT("all_neutralized") || N == TEXT("count_neutralized")) { B = IsNeutralizedNow(*X); }
			else if (N == TEXT("any_threat")) { B = X->Actor.IsValid() && UBRHostileComponent::IsThreatState(ThreatAt(*X, T)); }
			else if (N == TEXT("any_hit") || N == TEXT("count_hit")) { B = X->bHitByPlayer; }
			else if (N == TEXT("any_aimed"))
			{
				const UBRHumanBrainComponent* Br = X->Actor.IsValid() ? X->Actor->FindComponentByClass<UBRHumanBrainComponent>() : nullptr;
				B = Br && Br->IsAimedAt();
			}
			Cnt += B ? 1 : 0;
			bAll &= B;
			bAny |= B;
		}
		if (N.StartsWith(TEXT("count_"))) return Num(Cnt);
		if (N.StartsWith(TEXT("all_"))) return bAll;
		return bAny;
	}
	FString ArgA = A.Arg, ArgB;
	if ((N == TEXT("near") || N == TEXT("dist")) && A.Arg.Split(TEXT(","), &ArgA, &ArgB))
	{
		// near:<a>,<b><=m: distance between two mission actors (2D)
		const AActor* Pa = FindActorByName(FName(*ArgA.TrimStartAndEnd()));
		const AActor* Pb = FindActorByName(FName(*ArgB.TrimStartAndEnd()));
		if (!Pa || !Pb) { return false; }
		const ABRHumanTarget* Ha = Cast<ABRHumanTarget>(Pa);
		const ABRHumanTarget* Hb = Cast<ABRHumanTarget>(Pb);
		return Num(FVector::Dist2D(Ha ? Ha->GetPelvisLocation() : Pa->GetActorLocation(), Hb ? Hb->GetPelvisLocation() : Pb->GetActorLocation()) / 100.0);
	}
	FActorRt* X = FindRt(A.Arg);
	if (!X)
	{
		WarnOnce(TEXT("atomactor|") + A.Raw, FString::Printf(TEXT("condition '%s': unknown actor '%s' (false)"), *A.Raw, *A.Arg));
		return false;
	}
	AActor* Ac = X->Actor.Get();
	const UBRHostileComponent* Hc = UBRHostileComponent::Find(Ac);
	if (N == TEXT("down")) return IsDownNow(*X);
	if (N == TEXT("dead"))
	{
		IsDownNow(*X);
		return X->bWasDead;
	}
	if (N == TEXT("neutralized")) return IsNeutralizedNow(*X);
	if (N == TEXT("surrendered"))
	{
		const EBRThreatState S = Ac ? ThreatAt(*X, T) : EBRThreatState::Unarmed;
		return S == EBRThreatState::Surrendered || S == EBRThreatState::StandingDown;
	}
	if (N == TEXT("threat")) return Ac && UBRHostileComponent::IsThreatState(ThreatAt(*X, T));
	if (N == TEXT("fired")) return (Hc && Hc->GetShotsFired() > 0) || (Ac && ThreatAt(*X, T) == EBRThreatState::Firing);
	if (N == TEXT("hit")) return X->bHitByPlayer;
	if (N == TEXT("aimed"))
	{
		const UBRHumanBrainComponent* Br = Ac ? Ac->FindComponentByClass<UBRHumanBrainComponent>() : nullptr;
		return Br && Br->IsAimedAt();
	}
	if (N == TEXT("spawned")) return Ac != nullptr && X->bReady;   // staggered spawns: built and its deferred actions replayed
	if (N == TEXT("moving"))
	{
		// a move that is still deferred (the person is queued / still building, HOSTILE's MoveTo not called yet) counts as
		// moving: "wait_until !moving:x" must not pass before the move even started (HOSTILE 09:17, m5 carrier)
		const bool bDeferredMove = (X->bQueued || (Ac && !X->bReady)) &&
		                           X->Deferred.ContainsByPredicate([](const TSharedPtr<FJsonObject>& D) { return D.IsValid() && D->HasField(TEXT("move")); });
		return bDeferredMove || (Hc && Hc->IsMoving());
	}
	if (N == TEXT("near") || N == TEXT("dist"))
	{
		if (!Ac) { return false; }
		const APawn* P = BRCampMis::PlayerPawn(World);
		const ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac);
		const FVector L = H ? H->GetPelvisLocation() : Ac->GetActorLocation();
		return P && Num(FVector::Dist(P->GetActorLocation(), L) / 100.0);
	}
	WarnOnce(TEXT("atomunk|") + A.Raw, FString::Printf(TEXT("condition '%s' is not implemented (false)"), *A.Raw));
	return false;
}

// ─── tick ───────────────────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::Tick(float Dt)
{
	if (!bBegun || bEnded)
	{
		TickInner(Dt);
		return;
	}
	const double C0 = FPlatformTime::Seconds();
	TickInner(Dt);
	const double C = FPlatformTime::Seconds() - C0;
	TickCostSum += C;
	TickCostMax = FMath::Max(TickCostMax, C);
	++TickCostN;
}

void FBRCampaignMission::TickInner(float Dt)
{
	using namespace BRCampMis;
	if (!bBegun)
	{
		return;
	}
	// falling plates (as in the Drills mode)
	for (FActorRt& A : Actors)
	{
		if (!A.bFallen || A.Fall >= 1.0f || A.FallDeg <= 0.0f) { continue; }
		A.Fall = FMath::Min(1.0f, A.Fall + Dt / 0.22f);
		if (AActor* Ac = A.Actor.Get())
		{
			const float Ang = FMath::DegreesToRadians(A.FallDeg) * (A.Fall * A.Fall);
			const FVector Pivot = A.Centre - FVector::UpVector * (A.D * 0.5f);
			const FQuat Q(A.R, -Ang);
			Ac->SetActorLocationAndRotation(Pivot + Q.RotateVector(A.BaseXf.GetLocation() - Pivot), Q * A.BaseXf.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
	TrackSpawnPerf();
	if (bEnded)
	{
		return;
	}
	PhaseChangesThisTick = 0;
	PumpSpawns();
	if (bPlayerMovePending)   // W14 CORE: the start move waits until the player stands (fresh world)
	{
		MovePlayerTo(PendingMoveP, PendingMoveYaw, PendingMovePitch);
	}
	if (bHeld)
	{
		// W14 CORE: behind the loading screen: only the spawns pump; the clock starts at the release
		if (UBRCampaignTravel::IsHolding(World))
		{
			MissionT0 = Now();
			return;
		}
		bHeld = false;
		MissionT0 = Now();
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN %s released by the loading screen: mission clock starts (%d people still queued)"), *MissionId.ToString(), SpawnQueue.Num());
		// on: the PendingGo loop below enters the first phase
	}
	UpdateLatches();
	if (bEnded) { return; }
	if (PendingFailT >= 0.0 && Now() >= PendingFailT)
	{
		// the bullet that caused the death may still be in flight (a .50 through a head flies on for seconds): its outcome is
		// judged first; at most 3 s
		const UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>();
		if (!Sh || Sh->GetBulletsInFlight() == 0 || Now() >= PendingFailT + 3.0)
		{
			EndMission(false, PendingFailReason, FString());
			return;
		}
	}
	const double T = Now();
	for (FTimerRt& Tm : Timers)
	{
		if (!Tm.bStopped && !Tm.bDone && T >= Tm.EndT)
		{
			Tm.bDone = true;
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN timer %s done mt=%.2f"), *Tm.Id.ToString(), MissionTime());
		}
	}
	TickCourse();
	StepRunners();
	if (bEnded) { return; }
	CheckFails();
	if (bEnded) { return; }
	if (Phases.IsValidIndex(PhaseIdx) && PendingGo == INDEX_NONE)
	{
		const TSharedPtr<FJsonObject> P = Phases[PhaseIdx];
		const FString Pid = JStr(P, TEXT("id"));
		if (const TArray<TSharedPtr<FJsonValue>>* On = JArr(P, TEXT("on")))
		{
			for (int32 I = 0; I < On->Num() && I < OnFired.Num() && !bEnded && PendingGo == INDEX_NONE; ++I)
			{
				const TSharedPtr<FJsonObject>* E = nullptr;
				if (!(*On)[I].IsValid() || !(*On)[I]->TryGetObject(E) || !E) { continue; }
				const bool bOnce = JBool(*E, TEXT("once"), true);
				if (bOnce && OnFired[I]) { continue; }
				const FString Where = FString::Printf(TEXT("phase %s on #%d"), *Pid, I);
				const bool V = Cond(JStr(*E, TEXT("when"), TEXT("false")), Where);
				if (V && !OnFired[I])
				{
					UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN on %s: '%s' mt=%.2f"), *Where, *JStr(*E, TEXT("when")), MissionTime());
					if (const TArray<TSharedPtr<FJsonValue>>* Do = JArr(*E, TEXT("do"))) { StartRunner(*Do, Where, false); }
				}
				OnFired[I] = bOnce ? (OnFired[I] | (V ? 1 : 0)) : (V ? 1 : 0);
			}
			StepRunners();
			if (bEnded) { return; }
		}
		if (PendingGo == INDEX_NONE && Phases.IsValidIndex(PhaseIdx) && Phases[PhaseIdx] == P)
		{
			if (const TArray<TSharedPtr<FJsonValue>>* Nx = JArr(P, TEXT("next")))
			{
				for (int32 I = 0; I < Nx->Num(); ++I)
				{
					const TSharedPtr<FJsonObject>* E = nullptr;
					if (!(*Nx)[I].IsValid() || !(*Nx)[I]->TryGetObject(E) || !E) { continue; }
					const FString When = JStr(*E, TEXT("when"), TEXT("true"));
					if (!Cond(When, FString::Printf(TEXT("phase %s next #%d"), *Pid, I))) { continue; }
					const FString Go = JStr(*E, TEXT("go"));
					UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN next %s -> %s ('%s') mt=%.2f"), *Pid, *Go, *When, MissionTime());
					if (Go == TEXT("@success")) { EndMission(true, FString(), FString()); }
					else if (Go == TEXT("@fail")) { EndMission(false, JStr(*E, TEXT("reason"), TEXT("Mission failed.")), JStr(*E, TEXT("line"))); }
					else if (const int32* Ix = PhaseIndex.Find(Go)) { PendingGo = *Ix; PendingGoWhy = FString::Printf(TEXT("from %s: %s"), *Pid, *When); }
					else { WarnOnce(TEXT("next_") + Go, FString::Printf(TEXT("phase %s next: no phase '%s'"), *Pid, *Go)); continue; }
					break;
				}
			}
		}
	}
	while (PendingGo != INDEX_NONE && !bEnded && PhaseChangesThisTick < 16)
	{
		const int32 I = PendingGo;
		PendingGo = INDEX_NONE;
		++PhaseChangesThisTick;
		EnterPhase(I, PendingGoWhy);
		StepRunners();
	}
	if (PendingGo != INDEX_NONE && PhaseChangesThisTick >= 16)
	{
		WarnOnce(TEXT("loop"), TEXT("more than 16 phase changes in one frame: a phase loop? (continuing next frame)"));
	}
}

void FBRCampaignMission::CheckFails()
{
	using namespace BRCampMis;
	for (int32 I = 0; I < FailRules.Num(); ++I)
	{
		const TSharedPtr<FJsonObject>* E = nullptr;
		if (!FailRules[I].IsValid() || !FailRules[I]->TryGetObject(E) || !E) { continue; }
		if (Cond(JStr(*E, TEXT("when"), TEXT("false")), FString::Printf(TEXT("fail #%d"), I)))
		{
			EndMission(false, JStr(*E, TEXT("reason"), TEXT("Mission failed.")), JStr(*E, TEXT("line")));
			return;
		}
	}
	if (bDefaultFails)
	{
		if (bVipHit) { EndMission(false, TEXT("The protectee was hit."), FString()); return; }
		if (bPlayerDown) { EndMission(false, TEXT("Agent down."), FString()); return; }
	}
}

bool FBRCampaignMission::OnKey(const FKey& Key)
{
	if (!bBegun)
	{
		return false;
	}
	PhaseKeys.Add(Key.GetFName().ToString());
	if (Key == EKeys::H)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN key H ignored in a mission (Restart / Abort are in the pause menu)"));
		return true;   // key H (range reset / restart) does nothing in a mission: Restart / Abort live in the pause menu
	}
	return false;
}

// ─── HUD / tests ────────────────────────────────────────────────────────────────────────────────────────────────────
bool FBRCampaignMission::GetTimer(FText& OutLabel, float& OutRemaining) const
{
	const FTimerRt* Best = nullptr;
	for (const FTimerRt& Tm : Timers)
	{
		if (!Tm.bStopped && !Tm.bDone && !Tm.bHidden && (!Best || Tm.StartT >= Best->StartT)) { Best = &Tm; }
	}
	if (!Best || bEnded)
	{
		return false;
	}
	OutLabel = Best->Label;
	OutRemaining = static_cast<float>(FMath::Max(0.0, Best->EndT - Now()));
	return true;
}

void FBRCampaignMission::Hud(TArray<FBRHudLine>& Out) const
{
	int32 Ci = ActiveCourse;
	if (!Courses.IsValidIndex(Ci) && Courses.Num() > 0 && Now() - Courses.Last().DoneT < 4.0)
	{
		Ci = Courses.Num() - 1;
	}
	if (!Courses.IsValidIndex(Ci))
	{
		return;
	}
	const FCourseRt& C = Courses[Ci];
	Out.Add(BRModes::Line(TEXT("Stage"), C.Label));
	const double El = C.State == 0 ? 0.0 : C.State == 2 ? FMath::Min<double>(C.Par, C.DoneT - C.T0) : Now() - C.T0;
	Out.Add(BRModes::Line(TEXT("Time"), FString::Printf(TEXT("%.2f / %.1f s"), El, C.Par), El > C.Par ? FLinearColor(1.0f, 0.4f, 0.4f) : FLinearColor::White, true));
	int32 P = 0;
	for (const FCourseShot& S : C.Shots) { P += S.Pts; }
	Out.Add(BRModes::Line(TEXT("Rounds"), FString::Printf(TEXT("%d / %d"), C.Shots.Num(), C.Rounds)));
	Out.Add(BRModes::Line(TEXT("Points"), FString::Printf(TEXT("%d / %d"), P, C.Rounds * 5)));
	if (Stats.Contains(TEXT("qual")))
	{
		Out.Add(BRModes::Line(TEXT("Qualification"), FString::Printf(TEXT("%.0f %%"), Stats[TEXT("qual")])));
	}
}

FText FBRCampaignMission::Prompt() const
{
	if (bEnded)
	{
		return FText::GetEmpty();
	}
	if (PromptUntil > Now())
	{
		return PromptText;
	}
	if (Courses.IsValidIndex(ActiveCourse))
	{
		const FCourseRt& C = Courses[ActiveCourse];
		if (C.State == 0) { return FText::FromString(TEXT("STANDBY")); }
		if (C.State == 1 && Now() - C.T0 < 0.6) { return FText::FromString(TEXT("GO")); }
	}
	return FText::GetEmpty();
}

bool FBRCampaignMission::TestPoint(int32 Index, float UCm, float VCm, FVector& Out) const
{
	TArray<FString> Names;
	if (Courses.Num() > 0)
	{
		Names = Courses[Courses.IsValidIndex(ActiveCourse) ? ActiveCourse : Courses.Num() - 1].Targets;
	}
	else
	{
		for (const FActorRt& A : Actors) { if (A.TgtKind >= 1) { Names.Add(A.Name.ToString()); } }
	}
	if (!Names.IsValidIndex(Index))
	{
		return false;
	}
	if (const FActorRt* A = FindRt(Names[Index]))
	{
		if (A->TgtKind >= 1 && A->TgtKind <= 3)
		{
			Out = A->Centre + A->R * UCm + FVector::UpVector * VCm;
			return true;
		}
		return AimPoint(A->Name, VCm, Out);
	}
	if (const UBRTargetSubsystem* Ts = World->GetSubsystem<UBRTargetSubsystem>())
	{
		for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
		{
			if (T.Id == Names[Index]) { Out = T.CenterCm + FVector(0.0, UCm, VCm); return true; }
		}
	}
	return false;
}

bool FBRCampaignMission::AimPoint(FName Actor, float DzCm, FVector& Out) const
{
	const FActorRt* A = FindRt(Actor.ToString());
	const AActor* Ac = A ? A->Actor.Get() : nullptr;
	if (!Ac)
	{
		return false;
	}
	if (const ABRHumanTarget* H = Cast<ABRHumanTarget>(Ac))
	{
		Out = H->GetPelvisLocation() + FVector(0.0, 0.0, DzCm);
		return true;
	}
	if (A->TgtKind >= 1 && A->TgtKind <= 3)
	{
		Out = A->Centre + FVector(0.0, 0.0, DzCm);
		return true;
	}
	FVector C, E;
	Ac->GetActorBounds(true, C, E);
	Out = C + FVector(0.0, 0.0, DzCm);
	return true;
}

bool FBRCampaignMission::AimBone(FName Actor, FName Bone, FVector& Out) const
{
	const FActorRt* A = FindRt(Actor.ToString());
	const ABRHumanTarget* H = A ? Cast<ABRHumanTarget>(A->Actor.Get()) : nullptr;
	if (!H || !H->GetBody() || H->GetBody()->GetBoneIndex(Bone) == INDEX_NONE)
	{
		return false;
	}
	Out = H->GetBody()->GetBoneLocation(Bone);
	return true;
}

void FBRCampaignMission::SetTestThreat(FName Actor, EBRThreatState S)
{
	TestThreats.FindOrAdd(Actor).Add(TPair<double, EBRThreatState>(Now(), S));
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN test threat %s -> %s mt=%.2f"), *Actor.ToString(), BRCampMis::ThreatName(S), MissionTime());
}

void FBRCampaignMission::ForcePhase(const FString& Id)
{
	const int32* I = PhaseIndex.Find(Id);
	if (!I || bEnded)
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN phase %s: %s"), *Id, bEnded ? TEXT("the mission has ended") : TEXT("no such phase"));
		return;
	}
	PendingGo = *I;
	PendingGoWhy = TEXT("console");
	PhaseChangesThisTick = 0;
	while (PendingGo != INDEX_NONE && !bEnded && PhaseChangesThisTick < 16)
	{
		const int32 X = PendingGo;
		PendingGo = INDEX_NONE;
		++PhaseChangesThisTick;
		EnterPhase(X, PendingGoWhy);
		StepRunners();
	}
}

void FBRCampaignMission::ForceEnd(bool bOk, const FString& Reason)
{
	EndMission(bOk, Reason.IsEmpty() && !bOk ? FString(TEXT("Mission failed (console).")) : Reason, FString());
}

// ─── end ────────────────────────────────────────────────────────────────────────────────────────────────────────────
int32 FBRCampaignMission::ComputeScore(TArray<FBRHudLine>* Lines) const
{
	using namespace BRCampMis;
	int32 RulingPts = 0;
	for (const FBRJudgmentEvent& E : Ledger) { RulingPts += E.Points; }
	const double CoursePts = StatV(TEXT("course_points"));
	const double Weight = JNum(Score, TEXT("courseWeight"), 4.0);
	int32 ObjDone = 0;
	for (const FBRObjective& O : Objectives) { ObjDone += O.State == FBRObjective::EState::Done ? 1 : 0; }
	const double ObjBonus = JNum(Score, TEXT("objectiveBonus"), 100.0) * ObjDone;
	const TSharedPtr<FJsonObject> Tb = JObj(Score, TEXT("timeBonus"));
	const double Par = JNum(Tb, TEXT("par"), 0.0);
	const double TimeBonus = Par > 0.0 ? FMath::Max(0.0, Par - MissionTime()) * JNum(Tb, TEXT("perSecond"), 0.0) : 0.0;
	const double HitPen = StatV(TEXT("player_hits")) * JNum(Score, TEXT("playerHit"), -25.0);
	const int32 Total = FMath::RoundToInt(RulingPts + CoursePts * Weight + TimeBonus + ObjBonus + HitPen);
	if (Lines)
	{
		Lines->Add(BRModes::Line(TEXT("Use of force"), FString::Printf(TEXT("%+d"), RulingPts)));
		if (CoursePts > 0.0) { Lines->Add(BRModes::Line(TEXT("Qualification points"), FString::Printf(TEXT("%.0f x %.1f = %+.0f"), CoursePts, Weight, CoursePts * Weight))); }
		if (ObjBonus != 0.0) { Lines->Add(BRModes::Line(TEXT("Objectives"), FString::Printf(TEXT("%d x %.0f = %+.0f"), ObjDone, JNum(Score, TEXT("objectiveBonus"), 100.0), ObjBonus))); }
		if (TimeBonus != 0.0) { Lines->Add(BRModes::Line(TEXT("Time bonus"), FString::Printf(TEXT("%+.0f"), TimeBonus))); }
		if (HitPen != 0.0) { Lines->Add(BRModes::Line(TEXT("Hits taken"), FString::Printf(TEXT("%+.0f"), HitPen))); }
	}
	return Total;
}

FString FBRCampaignMission::GradeFor(int32 S) const
{
	using namespace BRCampMis;
	const TSharedPtr<FJsonObject> G = JObj(Score, TEXT("grades"));
	FString Grade = TEXT("D");
	if (S >= JNum(G, TEXT("S"), 1200.0)) Grade = TEXT("S");
	else if (S >= JNum(G, TEXT("A"), 900.0)) Grade = TEXT("A");
	else if (S >= JNum(G, TEXT("B"), 600.0)) Grade = TEXT("B");
	else if (S >= JNum(G, TEXT("C"), 300.0)) Grade = TEXT("C");
	for (const FBRJudgmentEvent& E : Ledger)
	{
		if ((E.Ruling == EBRRuling::Civilian || E.Ruling == EBRRuling::Agent || E.Ruling == EBRRuling::Vip) && (Grade == TEXT("S") || Grade == TEXT("A") || Grade == TEXT("B")))
		{
			Grade = TEXT("C");   // any bystander / agent / protectee hit caps the grade at C
		}
	}
	return Grade;
}

void FBRCampaignMission::BuildDebrief(FBRDebriefInfo& D, bool bOk, const FString& Reason)
{
	using namespace BRCampMis;
	FBRCampaignRuntime* R = Rt();
	D.MissionId = MissionId;
	D.Title = Title;
	D.bSuccess = bOk;
	D.FailReason = FText::FromString(Reason);
	D.Rulings = Ledger;
	const FLinearColor Red(1.0f, 0.45f, 0.4f), Green(0.55f, 1.0f, 0.55f);
	const int32 Mins = static_cast<int32>(MissionTime()) / 60;
	D.Lines.Add(BRModes::Line(TEXT("Time"), FString::Printf(TEXT("%d:%04.1f"), Mins, MissionTime() - Mins * 60.0)));
	const int32 Shots = FMath::RoundToInt(StatV(TEXT("shots"))), Hits = FMath::RoundToInt(StatV(TEXT("hits")));
	D.Lines.Add(BRModes::Line(TEXT("Shots fired"), Shots > 0 ? FString::Printf(TEXT("%d (%d hits, %.0f%%)"), Shots, Hits, 100.0 * Hits / Shots) : FString(TEXT("0"))));
	int32 NHostile = 0;
	for (const FActorRt& A : Actors) { NHostile += (A.bSpawnedOnce && (A.Role == EBRCampaignRole::Hostile || A.Role == EBRCampaignRole::Suspect)) ? 1 : 0; }
	if (NHostile > 0)
	{
		int32 Neut = 0;
		for (FActorRt& A : Actors)
		{
			if (A.bSpawnedOnce && (A.Role == EBRCampaignRole::Hostile || A.Role == EBRCampaignRole::Suspect) && IsNeutralizedNow(A)) { ++Neut; }
		}
		D.Lines.Add(BRModes::Line(TEXT("Threats neutralized"), FString::Printf(TEXT("%d of %d (%d stopped before firing)"), Neut, NHostile, FMath::RoundToInt(StatV(TEXT("threats_before_fire"))))));
	}
	if (Ledger.Num() > 0)
	{
		D.Lines.Add(BRModes::Line(TEXT("Rulings"), FString::Printf(TEXT("justified %d, late %d, premature %d, after surrender %d, excessive %d"), FMath::RoundToInt(StatV(TEXT("justified"))),
		                                                         FMath::RoundToInt(StatV(TEXT("justified_late"))), FMath::RoundToInt(StatV(TEXT("premature"))),
		                                                         FMath::RoundToInt(StatV(TEXT("surrendered_hits"))), FMath::RoundToInt(StatV(TEXT("excessive"))))));
	}
	const int32 Civ = FMath::RoundToInt(StatV(TEXT("civ_hits")));
	D.Lines.Add(BRModes::Line(TEXT("Bystanders hit"), FString::FromInt(Civ), Civ > 0 ? Red : FLinearColor::White));
	if (StatV(TEXT("agent_hits")) > 0) { D.Lines.Add(BRModes::Line(TEXT("Agents hit"), FString::FromInt(FMath::RoundToInt(StatV(TEXT("agent_hits")))), Red)); }
	if (Stats.Contains(TEXT("qual")))
	{
		D.Lines.Add(BRModes::Line(TEXT("Qualification"), FString::Printf(TEXT("%.1f %%"), StatV(TEXT("qual"))), FLinearColor::White, true));
		TSet<FString> Seen;
		for (int32 I = Courses.Num() - 1; I >= 0; --I)
		{
			const FCourseRt& C = Courses[I];
			if (C.State != 2 || Seen.Contains(C.Id)) { continue; }
			Seen.Add(C.Id);
			D.Lines.Insert(BRModes::Line(C.Label, FString::Printf(TEXT("%d / %d%s%s"), C.Points, C.Rounds * 5, C.Early ? *FString::Printf(TEXT(", %d early"), C.Early) : TEXT(""),
			                                                     C.Late ? *FString::Printf(TEXT(", %d late"), C.Late) : TEXT(""))),
			               D.Lines.Num());
		}
	}
	int32 ObjDone = 0, ObjAll = 0;
	for (const FBRObjective& O : Objectives) { if (!O.bOptional) { ++ObjAll; ObjDone += O.State == FBRObjective::EState::Done ? 1 : 0; } }
	if (ObjAll > 0) { D.Lines.Add(BRModes::Line(TEXT("Objectives"), FString::Printf(TEXT("%d of %d"), ObjDone, ObjAll), ObjDone == ObjAll ? Green : FLinearColor::White)); }
	if (StatV(TEXT("player_hits")) > 0) { D.Lines.Add(BRModes::Line(TEXT("Hits taken"), FString::FromInt(FMath::RoundToInt(StatV(TEXT("player_hits")))), Red)); }
	TArray<FBRHudLine> ScoreLines;
	const int32 ScoreV = ComputeScore(&ScoreLines);
	D.Lines.Append(ScoreLines);
	D.Score = ScoreV;
	if (!bOk || !R)
	{
		return;
	}
	D.Grade = GradeFor(ScoreV);
	D.Lines.Add(BRModes::Line(TEXT("Score"), FString::Printf(TEXT("%d  (grade %s)"), ScoreV, *D.Grade), FLinearColor::White, true));
	// story variant (first match)
	if (const TArray<TSharedPtr<FJsonValue>>* Db = JArr(M, TEXT("debrief")))
	{
		for (int32 I = 0; I < Db->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* E = nullptr;
			if (!(*Db)[I].IsValid() || !(*Db)[I]->TryGetObject(E) || !E) { continue; }
			if (!Cond(JStr(*E, TEXT("when"), TEXT("true")), FString::Printf(TEXT("debrief #%d"), I))) { continue; }
			D.StoryText = FText::FromString(JStr(*E, TEXT("text")));
			D.NewsHeadline = FText::FromString(JStr(*E, TEXT("headline")));
			D.NewsTicker = FText::FromString(JStr(*E, TEXT("ticker")));
			for (const FString& L : StrList((*E)->TryGetField(TEXT("lines")))) { D.VoiceLines.Add(FName(*L)); }
			for (const FString& L : StrList((*E)->TryGetField(TEXT("news")))) { D.NewsLines.Add(FName(*L)); }
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN debrief variant #%d ('%s')"), I, *JStr(*E, TEXT("when"), TEXT("true")));
			break;
		}
	}
	// commit the run: best, flags, totals, codex, next / ending
	TArray<TSharedPtr<FJsonObject>> Codex;
	R->GatherCodex(Codex);
	TSet<FString> Before;
	for (const TSharedPtr<FJsonObject>& E : Codex) { if (R->IsCodexUnlocked(E)) { Before.Add(JStr(E, TEXT("id"))); } }
	TSharedPtr<FJsonObject> One = R->MissionSave(MissionId, true);
	const bool bWas = One->HasField(TEXT("completed")) && One->GetBoolField(TEXT("completed"));
	const int32 PrevBest = static_cast<int32>(JNum(One, TEXT("bestScore"), 0.0));
	D.bNewBest = !bWas || ScoreV > PrevBest;
	One->SetBoolField(TEXT("completed"), true);
	One->SetNumberField(TEXT("successes"), JNum(One, TEXT("successes"), 0.0) + 1.0);
	One->SetNumberField(TEXT("lastScore"), ScoreV);
	One->SetStringField(TEXT("lastGrade"), D.Grade);
	One->SetNumberField(TEXT("difficulty"), Difficulty);
	One->SetStringField(TEXT("completedAt"), FDateTime::UtcNow().ToIso8601());
	if (D.bNewBest)
	{
		One->SetNumberField(TEXT("bestScore"), ScoreV);
		One->SetStringField(TEXT("bestGrade"), D.Grade);
	}
	TSharedPtr<FJsonObject> Tot = MakeShared<FJsonObject>();   // the latest successful run replaces the previous one
	for (const TPair<FString, double>& KV : Stats)
	{
		if (!KV.Key.Contains(TEXT(":"))) { Tot->SetNumberField(KV.Key, KV.Value); }
	}
	Tot->SetNumberField(TEXT("hostiles_down"), StatV(TEXT("hostiles_down")));
	Tot->SetNumberField(TEXT("vip_hit"), StatV(TEXT("vip_hit")));
	Tot->SetNumberField(TEXT("score"), ScoreV);
	Tot->SetNumberField(TEXT("missions"), 1);
	One->SetObjectField(TEXT("totals"), Tot);
	TSharedPtr<FJsonObject> FlagsRun = MakeShared<FJsonObject>();
	for (const TPair<FName, FString>& KV : RunFlags)
	{
		R->SetPersistedFlag(KV.Key.ToString(), KV.Value);
		FlagsRun->SetStringField(KV.Key.ToString(), KV.Value);
	}
	One->SetObjectField(TEXT("flags"), FlagsRun);
	for (const FString& U : StrList(M->TryGetField(TEXT("unlock")))) { R->UnlockCodex(U); }
	R->GatherCodex(Codex);
	for (const TSharedPtr<FJsonObject>& E : Codex)
	{
		const FString Id = JStr(E, TEXT("id"));
		if (!Before.Contains(Id) && R->IsCodexUnlocked(E))
		{
			R->UnlockCodex(Id);
			D.Unlocked.Add(R->MakeCodex(E, true));
		}
	}
	const FString Next = JStr(M, TEXT("next"));
	if (!Next.IsEmpty())
	{
		D.NextMission = FName(*Next);
		if (TSharedPtr<FJsonObject> Nx = R->MissionSave(D.NextMission, true)) { Nx->SetBoolField(TEXT("unlocked"), true); }
	}
	else
	{
		D.bCampaignComplete = true;
		const TSharedPtr<FJsonObject> End = R->EvalEnding();
		const FString EndId = End.IsValid() ? JStr(End, TEXT("id")) : FString();
		R->Save->SetStringField(TEXT("ending"), EndId);
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN ENDING %s"), EndId.IsEmpty() ? TEXT("(none matched)") : *EndId);
	}
	R->WriteSave();
}

void FBRCampaignMission::EndMission(bool bOk, const FString& Reason, const FString& Line)
{
	if (bEnded)
	{
		return;
	}
	bEnded = true;
	bSuccess = bOk;
	FailReason = Reason;
	for (const int32 Qi : SpawnQueue) { if (Actors.IsValidIndex(Qi)) { Actors[Qi].bQueued = false; } }
	SpawnQueue.Reset();
	for (FActorRt& A : Actors)
	{
		if (UBRHostileComponent* C = UBRHostileComponent::Find(A.Actor.Get())) { C->Hold(true); }
	}
	if (Courses.IsValidIndex(ActiveCourse))
	{
		FinishCourse(TEXT("mission end"));
	}
	for (FTimerRt& T : Timers) { T.bStopped = true; }
	if (!Line.IsEmpty())
	{
		if (UBRCampaignDialogue* Dl = UBRCampaignDialogue::Get(World)) { Dl->Play(FName(*Line), true); }
	}
	if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(World))
	{
		Pa->SetCombatEnabled(false);
	}
	FBRDebriefInfo D;
	BuildDebrief(D, bOk, Reason);
	RestorePlayerLoadout();
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN END %s %s%s | score %d grade %s newBest %d | next %s complete %d | mt=%.2f rulings %d unlocked %d"), *MissionId.ToString(), bOk ? TEXT("SUCCESS") : TEXT("FAIL"),
	       bOk ? TEXT("") : *FString::Printf(TEXT(" '%s'"), *Reason), D.Score, *D.Grade, D.bNewBest ? 1 : 0, *D.NextMission.ToString(), D.bCampaignComplete ? 1 : 0, MissionTime(), D.Rulings.Num(),
	       D.Unlocked.Num());
	for (const FBRHudLine& L : D.Lines)
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN END   %s: %s"), *L.Label.ToString(), *L.Value.ToString());
	}
	int32 People = 0;
	for (const FActorRt& A : Actors) { People += (A.bPerson && A.Actor.IsValid()) ? 1 : 0; }
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN PERF interpreter tick avg %.1f us, max %.1f us over %d ticks (%d live people, %d actors)"),
	       TickCostN ? 1e6 * TickCostSum / TickCostN : 0.0, 1e6 * TickCostMax, TickCostN, People, Actors.Num());
	if (!D.StoryText.IsEmpty())
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN END   story: %s"), *D.StoryText.ToString().Left(160));
	}
	if (FBRCampaignRuntime* R = Rt())
	{
		R->SetLastDebrief(D);
	}
	if (UBRCampaignSubsystem* C = Camp())
	{
		C->OnMissionEnded.Broadcast(D);
	}
}

// ─── console dumps ──────────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignMission::DumpState(FOutputDevice* Ar) const
{
	using namespace BRCampMis;
	FBRCampaignMission* Self = const_cast<FBRCampaignMission*>(this);
	const FString Pid = Phases.IsValidIndex(PhaseIdx) ? JStr(Phases[PhaseIdx], TEXT("id")) : FString(TEXT("-"));
	FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN STATE mission %s '%s' diff %d %s | phase %s t=%.2f mt=%.2f | runners %d | prompt '%s'"), *MissionId.ToString(), *Title.ToString(),
	                                            Difficulty, bEnded ? (bSuccess ? TEXT("ENDED success") : *FString::Printf(TEXT("ENDED fail '%s'"), *FailReason)) : TEXT("running"), *Pid,
	                                            Now() - PhaseT0, MissionTime(), Runners.Num(), *Prompt().ToString()));
	for (const FBRObjective& O : Objectives)
	{
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN STATE objective %s [%s] '%s'%s%s"), *O.Id.ToString(),
		                                            O.State == FBRObjective::EState::Done ? TEXT("done") : O.State == FBRObjective::EState::Failed ? TEXT("failed") : TEXT("active"),
		                                            *O.Text.ToString(), O.Count > 0 ? *FString::Printf(TEXT(" %d/%d"), O.Progress, O.Count) : TEXT(""), O.bOptional ? TEXT(" optional") : TEXT("")));
	}
	for (const FTimerRt& T : Timers)
	{
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN STATE timer %s '%s' %.1f s left%s%s"), *T.Id.ToString(), *T.Label.ToString(), FMath::Max(0.0, T.EndT - Now()),
		                                            T.bDone ? TEXT(" DONE") : TEXT(""), T.bStopped ? TEXT(" stopped") : TEXT("")));
	}
	FString StatTxt;
	TArray<FString> Keys;
	Stats.GetKeys(Keys);
	Keys.Sort();
	for (const FString& K : Keys) { StatTxt += FString::Printf(TEXT(" %s=%g"), *K, Stats[K]); }
	StatTxt += FString::Printf(TEXT(" hostiles_down=%g vip_hit=%d player_down=%d"), StatV(TEXT("hostiles_down")), bVipHit ? 1 : 0, bPlayerDown ? 1 : 0);
	FBRCampaignRuntime::Say(Ar, TEXT("BRCAMPAIGN STATE stats") + StatTxt);
	FString Fl;
	for (const TPair<FName, FString>& KV : RunFlags) { Fl += FString::Printf(TEXT(" %s=%s"), *KV.Key.ToString(), *KV.Value); }
	FBRCampaignRuntime::Say(Ar, TEXT("BRCAMPAIGN STATE runflags") + Fl);
	for (const FCourseRt& C : Courses)
	{
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN STATE course %s state %d shots %d/%d points %d early %d late %d"), *C.Id, C.State, C.Shots.Num(), C.Rounds, C.Points, C.Early, C.Late));
	}
	for (const FActorRt& A : Actors)
	{
		const AActor* Ac = A.Actor.Get();
		FActorRt& Am = const_cast<FActorRt&>(A);
		const FVector L = Ac ? Ac->GetActorLocation() : A.SpawnPos;
		const EBRThreatState S = Ac ? ThreatAt(A, Now()) : EBRThreatState::Unarmed;
		const UBRHostileComponent* Hc = UBRHostileComponent::Find(Ac);
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN STATE actor %s %s %s %s at (%.0f %.0f %.0f) %.1f m | threat %s down %d neut %d dead %d hit %d | held %s"), *A.Name.ToString(),
		                                            *A.SpawnId.ToString(), RoleName(A.Role), Ac ? (A.bReady ? TEXT("live") : TEXT("building")) : A.bQueued ? TEXT("queued") : A.bSpawnedOnce ? TEXT("gone") : TEXT("unspawned"), L.X, L.Y, L.Z,
		                                            FVector::Dist2D(L, FVector(St.X, St.Y, 0.0)) / 100.0, ThreatName(S), Self->IsDownNow(Am) ? 1 : 0, Self->IsNeutralizedNow(Am) ? 1 : 0,
		                                            A.bWasDead ? 1 : 0, A.PlayerHits, Hc ? *Hc->GetHeld().ToString() : TEXT("-")));
	}
}

void FBRCampaignMission::DumpLedger(FOutputDevice* Ar) const
{
	int32 Sum = 0;
	for (const FBRJudgmentEvent& E : Ledger)
	{
		Sum += E.Points;
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN JUDGE mt=%.2f %s (%s) %s %+d | %s"), E.MissionTimeS, *E.Actor.ToString(), BRCampMis::RoleName(E.Role), BRCampMis::RulingName(E.Ruling),
		                                            E.Points, *E.Text.ToString()));
	}
	FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN JUDGE total %d rulings, %+d points"), Ledger.Num(), Sum));
}

TSharedPtr<FBRModeRuntime> BRMakeCampaignMode(UBRModeSubsystem* Sub, UWorld* World, const TMap<FName, FString>& Opts)
{
	return MakeShared<FBRCampaignMission>(Sub, World, Opts);
}
