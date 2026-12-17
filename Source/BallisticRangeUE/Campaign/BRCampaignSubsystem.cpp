// BRCampaignSubsystem.cpp — W13 CORE: the campaign's screens API, mission control, HUD polling and events. The state lives in
// FBRCampaignRuntime (Campaign/Runtime/BRCampaignRuntime.*); the running mission is FBRCampaignMission (the "campaign" mode).
#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/BRCampaignTravel.h"   // W14 CORE

#include "Campaign/Runtime/BRCampaignRuntime.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "Game/BRLoadoutSubsystem.h"
#include "Game/BRModeSubsystem.h"
#include "Game/Modes/BRModeRuntime.h"

namespace BRCampSubLocal
{
FString Str(const TSharedPtr<FJsonObject>& O, const TCHAR* K, const FString& Def = FString())
{
	FString V;
	return (O.IsValid() && O->TryGetStringField(K, V)) ? V : Def;
}
double Num(const TSharedPtr<FJsonObject>& O, const TCHAR* K, double Def)
{
	double V = Def;
	return (O.IsValid() && O->TryGetNumberField(K, V)) ? V : Def;
}
TSharedPtr<FJsonObject> Obj(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TSharedPtr<FJsonObject>* P = nullptr;
	return (O.IsValid() && O->TryGetObjectField(K, P) && P) ? *P : nullptr;
}
const TArray<TSharedPtr<FJsonValue>>* Arr(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
	return (O.IsValid() && O->TryGetArrayField(K, P)) ? P : nullptr;
}
FText T(const FString& S) { return FText::FromString(S); }
}

UBRCampaignSubsystem* UBRCampaignSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRCampaignSubsystem>() : nullptr;
}

void UBRCampaignSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Runtime = MakeShared<FBRCampaignRuntime>(this);
	Runtime->LoadSave();
	Runtime->RecoverLoadout();   // a game that died mid-mission: the player's own loadout comes back
}

void UBRCampaignSubsystem::Deinitialize()
{
	if (Runtime.IsValid())
	{
		Runtime->Active = nullptr;
	}
	Runtime.Reset();
	Super::Deinitialize();
}

// ─── screens ────────────────────────────────────────────────────────────────────────────────────────────────────────
FText UBRCampaignSubsystem::GetCampaignTitle() const
{
	return BRCampSubLocal::T(Runtime.IsValid() ? BRCampSubLocal::Str(Runtime->Campaign(), TEXT("title"), TEXT("MANDATE")) : FString(TEXT("MANDATE")));
}

FText UBRCampaignSubsystem::GetCampaignTagline() const
{
	return Runtime.IsValid() ? BRCampSubLocal::T(BRCampSubLocal::Str(Runtime->Campaign(), TEXT("tagline"))) : FText::GetEmpty();
}

void UBRCampaignSubsystem::GetChapters(TArray<FBRCampaignChapterInfo>& Out) const
{
	using namespace BRCampSubLocal;
	Out.Reset();
	if (!Runtime.IsValid())
	{
		return;
	}
	const TSharedPtr<FJsonObject> Acts = Obj(Runtime->Campaign(), TEXT("acts"));
	int32 I = 0;
	for (const FName& Id : Runtime->ChapterIds())
	{
		const TSharedPtr<FJsonObject> M = Runtime->MissionCached(Id);
		const TSharedPtr<FJsonObject> S = Runtime->MissionSave(Id, false);
		FBRCampaignChapterInfo C;
		C.Id = Id;
		C.Index = ++I;
		C.Act = static_cast<int32>(Num(M, TEXT("act"), 1.0));
		C.ActTitle = T(Str(Acts, *FString::FromInt(C.Act), FString::Printf(TEXT("Act %d"), C.Act)));
		C.Title = T(Str(M, TEXT("title"), Id.ToString()));
		C.Subtitle = T(Str(M, TEXT("subtitle"), Str(M, TEXT("location"))));
		C.Date = T(Str(M, TEXT("date")));
		C.bUnlocked = Runtime->IsUnlocked(Id) && M.IsValid();
		C.bCompleted = Runtime->IsCompleted(Id);
		C.BestGrade = Str(S, TEXT("bestGrade"));
		C.BestScore = static_cast<int32>(Num(S, TEXT("bestScore"), 0.0));
		Out.Add(C);
	}
}

bool UBRCampaignSubsystem::GetBriefing(FName MissionId, FBRBriefingInfo& Out) const
{
	using namespace BRCampSubLocal;
	Out = FBRBriefingInfo();
	if (!Runtime.IsValid())
	{
		return false;
	}
	const TSharedPtr<FJsonObject> M = Runtime->MissionCached(MissionId);
	if (!M.IsValid())
	{
		return false;
	}
	const TSharedPtr<FJsonObject> B = Obj(M, TEXT("briefing"));
	Out.MissionId = MissionId;
	Out.Title = T(Str(M, TEXT("title"), MissionId.ToString()));
	Out.Subtitle = T(Str(M, TEXT("subtitle")));
	Out.Date = T(Str(M, TEXT("date")));
	Out.Location = T(Str(M, TEXT("location")));
	FString Summary = Str(B, TEXT("summary"));
	if (const TArray<TSharedPtr<FJsonValue>>* V = Arr(M, TEXT("variants")))
	{
		for (const TSharedPtr<FJsonValue>& E : *V)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (E.IsValid() && E->TryGetObject(O) && O && Runtime->EvalStatic(Str(*O, TEXT("when"), TEXT("false")), FString::Printf(TEXT("%s variants"), *MissionId.ToString())))
			{
				const FString App = Str(*O, TEXT("summary_append"));
				if (!App.IsEmpty()) { Summary += (Summary.IsEmpty() ? TEXT("") : TEXT("\n\n")) + App; }
			}
		}
	}
	Out.Summary = T(Summary);
	if (const TArray<TSharedPtr<FJsonValue>>* Ob = Arr(B, TEXT("objectives")))
	{
		for (const TSharedPtr<FJsonValue>& V : *Ob) { if (V.IsValid()) { Out.Objectives.Add(T(V->AsString())); } }
	}
	if (const TArray<TSharedPtr<FJsonValue>>* L = Arr(B, TEXT("lines")))
	{
		for (const TSharedPtr<FJsonValue>& V : *L) { if (V.IsValid()) { Out.Lines.Add(FName(*V->AsString())); } }
	}
	if (const TArray<TSharedPtr<FJsonValue>>* F = Arr(B, TEXT("facts")))
	{
		for (const TSharedPtr<FJsonValue>& V : *F)
		{
			if (!V.IsValid() || V->Type != EJson::Array || V->AsArray().Num() < 2) { continue; }
			FBRHudLine Ln;
			Ln.Label = T(V->AsArray()[0]->AsString());
			Ln.Value = T(V->AsArray()[1]->AsString());
			Out.Facts.Add(Ln);
		}
	}
	// intel: shown codex files are unlocked when the briefing opens
	if (const TArray<TSharedPtr<FJsonValue>>* In = Arr(B, TEXT("intel")))
	{
		TArray<TSharedPtr<FJsonObject>> Codex;
		Runtime->GatherCodex(Codex);
		bool bChanged = false;
		// UI also asks for LOCKED chapters (Campaign screen teaser): their intel stays as it is until the mission is playable
		const bool bPlayable = Runtime->IsUnlocked(MissionId) || !Runtime->ChapterIds().Contains(MissionId);
		for (const TSharedPtr<FJsonValue>& V : *In)
		{
			const FString Id = V.IsValid() ? V->AsString() : FString();
			for (const TSharedPtr<FJsonObject>& E : Codex)
			{
				if (Str(E, TEXT("id")) != Id) { continue; }
				bool bUn = Runtime->IsCodexUnlocked(E);
				if (!bUn && bPlayable) { Runtime->UnlockCodex(Id); bChanged = true; bUn = true; }
				Out.Intel.Add(Runtime->MakeCodex(E, bUn));
			}
		}
		if (bChanged) { Runtime->WriteSave(); }
	}
	// W13 CORE: the mission's people start loading while the player reads the briefing (no synchronous loads in spawn frames)
	if (Runtime->IsUnlocked(MissionId) || !Runtime->ChapterIds().Contains(MissionId))
	{
		Runtime->PreloadMission(MissionId);
	}
	// loadout text
	const TSharedPtr<FJsonObject> L = Obj(M, TEXT("loadout"));
	Out.bLoadoutLocked = !L.IsValid() || !L->HasField(TEXT("locked")) || L->GetBoolField(TEXT("locked"));
	if (const TArray<TSharedPtr<FJsonValue>>* Slots = Arr(L, TEXT("slots")))
	{
		const UBRLoadoutSubsystem* Lo = UBRLoadoutSubsystem::Get(this);
		TArray<FString> Parts;
		for (const TSharedPtr<FJsonValue>& V : *Slots)
		{
			const TSharedPtr<FJsonObject>* So = nullptr;
			if (!V.IsValid() || !V->TryGetObject(So) || !So) { continue; }
			const FName Gun(*Str(*So, TEXT("gun")));
			const FBRGunInfo* G = Lo ? Lo->FindGun(Gun) : nullptr;
			FString P = G ? G->Name.ToString() : Gun.ToString();
			auto NameOf = [](const TArray<FName>& Ids, const TArray<FText>& Names, const FString& Id) -> FString
			{
				const int32 I = Ids.IndexOfByKey(FName(*Id));
				return Names.IsValidIndex(I) ? Names[I].ToString() : Id;
			};
			const FString Op = Str(*So, TEXT("optic")), Am = Str(*So, TEXT("ammo"));
			if (!Op.IsEmpty()) { P += TEXT(", ") + (G ? NameOf(G->Optics, G->OpticNames, Op) : Op); }
			if (!Am.IsEmpty()) { P += TEXT(", ") + (G ? NameOf(G->Ammo, G->AmmoNames, Am) : Am); }
			const int32 Zero = static_cast<int32>(Num(*So, TEXT("zero"), 0.0));
			if (Zero > 0) { P += FString::Printf(TEXT(", zeroed at %d m"), Zero); }
			Parts.Add(P);
		}
		Out.LoadoutText = T(FString::Join(Parts, TEXT("; ")) + (Out.bLoadoutLocked ? TEXT(" (issued)") : TEXT("")));
	}
	else
	{
		Out.LoadoutText = T(TEXT("Your own loadout"));
		Out.bLoadoutLocked = false;
	}
	return true;
}

FName UBRCampaignSubsystem::GetContinueMission() const
{
	if (!Runtime.IsValid())
	{
		return NAME_None;
	}
	const TArray<FName> Ch = Runtime->ChapterIds();
	for (const FName& Id : Ch)
	{
		if (Runtime->IsUnlocked(Id) && !Runtime->IsCompleted(Id) && Runtime->MissionCached(Id).IsValid())
		{
			return Id;
		}
	}
	return Ch.Num() ? Ch.Last() : NAME_None;
}

bool UBRCampaignSubsystem::HasProgress() const
{
	return Runtime.IsValid() && Runtime->Save.IsValid() && Runtime->Save->HasField(TEXT("started")) && Runtime->Save->GetBoolField(TEXT("started"));
}

void UBRCampaignSubsystem::NewCampaign()
{
	if (!Runtime.IsValid())
	{
		return;
	}
	if (IsMissionActive())
	{
		AbortMission();
	}
	const int32 D = Runtime->Difficulty();
	const TSharedPtr<FJsonObject> Backup = BRCampSubLocal::Obj(Runtime->Save, TEXT("loadoutBackup"));
	Runtime->Save = MakeShared<FJsonObject>();
	Runtime->Save->SetNumberField(TEXT("version"), 1);
	Runtime->Save->SetNumberField(TEXT("difficulty"), D);
	Runtime->Save->SetObjectField(TEXT("missions"), MakeShared<FJsonObject>());
	Runtime->Save->SetObjectField(TEXT("flags"), MakeShared<FJsonObject>());
	Runtime->Save->SetArrayField(TEXT("codex"), TArray<TSharedPtr<FJsonValue>>());
	if (Backup.IsValid()) { Runtime->Save->SetObjectField(TEXT("loadoutBackup"), Backup); }
	Runtime->WriteSave();
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN new campaign: progress, flags, codex and ending wiped (difficulty %d kept)"), D);
}

EBRDifficulty UBRCampaignSubsystem::GetDifficulty() const
{
	return static_cast<EBRDifficulty>(Runtime.IsValid() ? Runtime->Difficulty() : 1);
}

void UBRCampaignSubsystem::SetDifficulty(EBRDifficulty D)
{
	if (Runtime.IsValid() && Runtime->Save.IsValid())
	{
		Runtime->Save->SetNumberField(TEXT("difficulty"), static_cast<int32>(D));
		Runtime->WriteSave();
	}
}

void UBRCampaignSubsystem::GetCodex(TArray<FBRCodexEntry>& Out) const
{
	Out.Reset();
	if (!Runtime.IsValid())
	{
		return;
	}
	TArray<TSharedPtr<FJsonObject>> Codex;
	Runtime->GatherCodex(Codex);
	for (const TSharedPtr<FJsonObject>& E : Codex)
	{
		Out.Add(Runtime->MakeCodex(E, Runtime->IsCodexUnlocked(E)));
	}
}

bool UBRCampaignSubsystem::GetPrologue(TArray<FName>& OutLines, FText& OutText) const
{
	OutLines.Reset();
	const TSharedPtr<FJsonObject> P = Runtime.IsValid() ? BRCampSubLocal::Obj(Runtime->Campaign(), TEXT("prologue")) : nullptr;
	if (!P.IsValid())
	{
		OutText = FText::GetEmpty();
		return false;
	}
	OutText = BRCampSubLocal::T(BRCampSubLocal::Str(P, TEXT("text")));
	if (const TArray<TSharedPtr<FJsonValue>>* L = BRCampSubLocal::Arr(P, TEXT("lines")))
	{
		for (const TSharedPtr<FJsonValue>& V : *L) { if (V.IsValid()) { OutLines.Add(FName(*V->AsString())); } }
	}
	return true;
}

bool UBRCampaignSubsystem::GetEnding(FBREndingInfo& Out) const
{
	return Runtime.IsValid() && Runtime->FillEnding(Out);
}

// ─── mission control ────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRCampaignSubsystem::StartMission(FName MissionId, bool bForce)
{
	return Runtime.IsValid() && Runtime->Start(MissionId, bForce);
}

void UBRCampaignSubsystem::RetryMission()
{
	if (!Runtime.IsValid() || Runtime->LastMission.IsNone())
	{
		return;
	}
	for (const TPair<FName, FString>& KV : Runtime->LastOpts)
	{
		if (KV.Key != FName("mission") && KV.Key != FName("difficulty")) { Runtime->NextExtra.Add(KV.Key, KV.Value); }
	}
	Runtime->Start(Runtime->LastMission, true);
}

void UBRCampaignSubsystem::AbortMission()
{
	UBRModeSubsystem* Ms = GetWorld() ? GetWorld()->GetSubsystem<UBRModeSubsystem>() : nullptr;
	if (Ms && Ms->GetActiveMode() == FName("campaign"))
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN abort requested"));
		// W14 CORE: on a mission map the abort goes back to the menu map's Campaign screen (the travel ends the mission first)
		UBRCampaignTravel* Tr = UBRCampaignTravel::ShouldReturnToMenu(GetWorld()) ? UBRCampaignTravel::Get(this) : nullptr;
		if (Tr && Tr->ReturnToMenu(GetWorld(), EBRScreen::Campaign, NAME_None))
		{
			return;
		}
		Ms->EndMode(false);   // back to Free Range; the mission's End() restores the loadout, wind, combat
	}
}

bool UBRCampaignSubsystem::IsMissionActive() const { return Runtime.IsValid() && Runtime->Active && Runtime->Active->IsRunning(); }
FName UBRCampaignSubsystem::GetActiveMission() const { return Runtime.IsValid() && Runtime->Active ? Runtime->Active->MissionId : NAME_None; }
const FBRDebriefInfo& UBRCampaignSubsystem::GetLastDebrief() const { return LastDebrief; }

// ─── HUD ────────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignSubsystem::GetObjectives(TArray<FBRObjective>& Out) const
{
	Out.Reset();
	if (Runtime.IsValid() && Runtime->Active)
	{
		Runtime->Active->GetObjectives(Out);
	}
}

bool UBRCampaignSubsystem::GetTimer(FText& OutLabel, float& OutRemainingS) const
{
	return Runtime.IsValid() && Runtime->Active && Runtime->Active->GetTimer(OutLabel, OutRemainingS);
}

FText UBRCampaignSubsystem::GetMissionTitle() const { return Runtime.IsValid() && Runtime->Active ? Runtime->Active->Title : FText::GetEmpty(); }
float UBRCampaignSubsystem::GetMissionTimeS() const { return Runtime.IsValid() && Runtime->Active ? static_cast<float>(Runtime->Active->MissionTime()) : 0.0f; }

// ─── plumbing ───────────────────────────────────────────────────────────────────────────────────────────────────────
FString UBRCampaignSubsystem::GetFlag(FName Key) const
{
	if (!Runtime.IsValid())
	{
		return FString();
	}
	return Runtime->Active ? Runtime->Active->GetFlag(Key.ToString()) : Runtime->PersistedFlag(Key.ToString());
}

void UBRCampaignSubsystem::SetFlag(FName Key, const FString& Value)
{
	if (!Runtime.IsValid())
	{
		return;
	}
	if (Runtime->Active && Runtime->Active->IsRunning())
	{
		Runtime->Active->SetRunFlag(Key.ToString(), Value);   // committed on success
	}
	else
	{
		Runtime->SetPersistedFlag(Key.ToString(), Value);
		Runtime->WriteSave();
	}
}

FName UBRCampaignSubsystem::GetActorName(const AActor* A) const { return Runtime.IsValid() && Runtime->Active ? Runtime->Active->ActorNameOf(A) : NAME_None; }
AActor* UBRCampaignSubsystem::FindActor(FName Name) const { return Runtime.IsValid() && Runtime->Active ? Runtime->Active->FindActorByName(Name) : nullptr; }
EBRCampaignRole UBRCampaignSubsystem::GetRole(const AActor* A) const { return Runtime.IsValid() && Runtime->Active ? Runtime->Active->RoleOf(A) : EBRCampaignRole::None; }
