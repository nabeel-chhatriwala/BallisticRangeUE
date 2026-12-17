// BRCampaignRuntime.cpp — W13 CORE: campaign data, progress (Saved/BRData/campaign.json), flags, codex, endings and the
// static (no running mission) condition context. See BRCampaignRuntime.h.
#include "Campaign/Runtime/BRCampaignRuntime.h"

#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/BRCampaignTravel.h"   // W14 CORE
#include "Data/BRMapProfile.h"   // W14 CORE
#include "Data/BRGameData.h"
#include "Dom/JsonValue.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Game/BRLoadoutSubsystem.h"
#include "Game/BRModeSubsystem.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRMHFaceComponent.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

DEFINE_LOG_CATEGORY(LogBRCampaignCore);

namespace BRCampRtLocal
{
FDateTime FileStamp(const FString& Path) { return IFileManager::Get().GetTimeStamp(*Path); }

FString JStr(const TSharedPtr<FJsonObject>& O, const TCHAR* K, const FString& Def = FString())
{
	FString S;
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

FString Serialize(const TSharedPtr<FJsonObject>& O)
{
	FString Out;
	const TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(O.ToSharedRef(), W);
	return Out;
}

bool FlagIsSet(const FString& V) { return !V.IsEmpty() && V != TEXT("0") && !V.Equals(TEXT("false"), ESearchCase::IgnoreCase); }
}

FBRCampaignRuntime::FBRCampaignRuntime(UBRCampaignSubsystem* InOwner) : Owner(InOwner) {}

FBRCampaignRuntime* FBRCampaignRuntime::Of(const UObject* WorldContext)
{
	UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(WorldContext);
	return S ? S->Runtime.Get() : nullptr;
}

UWorld* FBRCampaignRuntime::GetWorld() const { return Owner ? Owner->GetWorld() : nullptr; }

void FBRCampaignRuntime::Say(FOutputDevice* Ar, const FString& S)
{
	if (Ar)
	{
		Ar->Log(*S);
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("%s"), *S);
}

// ─── data ───────────────────────────────────────────────────────────────────────────────────────────────────────────
FString FBRCampaignRuntime::Dir() { return BRData::Root() / TEXT("Campaign"); }

TSharedPtr<FJsonObject> FBRCampaignRuntime::Campaign()
{
	const double NowS = FPlatformTime::Seconds();
	if (CampaignJson.IsValid() && CampaignCheckedAt > 0.0 && NowS - CampaignCheckedAt < 1.0)
	{
		return CampaignJson;
	}
	CampaignCheckedAt = NowS;
	const FString P = Dir() / TEXT("campaign.json");
	const FDateTime St = BRCampRtLocal::FileStamp(P);
	if (!CampaignJson.IsValid() || St != CampaignStamp)
	{
		FString Err;
		TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(P, &Err);
		if (!J.IsValid())
		{
			UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN campaign.json: %s"), *Err);
			if (!CampaignJson.IsValid()) { CampaignJson = MakeShared<FJsonObject>(); }
		}
		else
		{
			CampaignJson = J;
		}
		CampaignStamp = St;
	}
	return CampaignJson;
}

TSharedPtr<FJsonObject> FBRCampaignRuntime::LoadMission(FName Id, FString* OutErr) const
{
	const FString P = Dir() / TEXT("missions") / (Id.ToString() + TEXT(".json"));
	if (!IFileManager::Get().FileExists(*P))
	{
		if (OutErr) { *OutErr = FString::Printf(TEXT("no file %s"), *P); }
		return nullptr;
	}
	return BRData::LoadJsonFile(P, OutErr);
}

TSharedPtr<FJsonObject> FBRCampaignRuntime::MissionCached(FName Id)
{
	const double NowS = FPlatformTime::Seconds();
	FMissionCache* C = MissionCache.Find(Id);
	if (C && C->CheckedAt > 0.0 && NowS - C->CheckedAt < 1.0)
	{
		return C->J;
	}
	const FString P = Dir() / TEXT("missions") / (Id.ToString() + TEXT(".json"));
	const FDateTime St = BRCampRtLocal::FileStamp(P);
	if (C && C->Stamp == St)
	{
		C->CheckedAt = NowS;
		return C->J;
	}
	FMissionCache N;
	N.Stamp = St;
	N.CheckedAt = NowS;
	N.J = LoadMission(Id);
	MissionCache.Add(Id, N);
	return N.J;
}

TArray<FName> FBRCampaignRuntime::ChapterIds()
{
	TArray<FName> Out;
	if (const TArray<TSharedPtr<FJsonValue>>* A = BRCampRtLocal::JArr(Campaign(), TEXT("chapters")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			if (V.IsValid() && V->Type == EJson::String) { Out.Add(FName(*V->AsString())); }
			else if (V.IsValid() && V->Type == EJson::Object) { Out.Add(FName(*BRCampRtLocal::JStr(V->AsObject(), TEXT("id")))); }
		}
	}
	return Out;
}

TArray<FString> FBRCampaignRuntime::MissionFiles() const
{
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Dir() / TEXT("missions") / TEXT("*.json")), true, false);
	Files.Sort();
	return Files;
}

const TMap<FName, FBRCampaignRuntime::FLineInfo>& FBRCampaignRuntime::Lines()
{
	// re-scan the files at most every 2 s (Validate / screens call this often)
	const double Now = FPlatformTime::Seconds();
	if (LinesCheckT > 0.0 && Now - LinesCheckT < 2.0)
	{
		return LineMap;
	}
	LinesCheckT = Now;
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(Dir() / TEXT("dialogue*.json")), true, false);
	Files.Sort();
	Files.Remove(TEXT("dialogue.json"));
	Files.Remove(TEXT("dialogue_audio.json"));
	Files.Insert(TEXT("dialogue.json"), 0);
	bool bChanged = LineStamps.Num() != Files.Num();
	for (const FString& F : Files)
	{
		const FDateTime* Old = LineStamps.Find(F);
		if (!Old || *Old != BRCampRtLocal::FileStamp(Dir() / F)) { bChanged = true; }
	}
	if (!bChanged)
	{
		return LineMap;
	}
	LineMap.Reset();
	LineStamps.Reset();
	for (const FString& F : Files)
	{
		const FString P = Dir() / F;
		LineStamps.Add(F, BRCampRtLocal::FileStamp(P));
		FString Err;
		TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(P, &Err);
		if (!J.IsValid())
		{
			if (IFileManager::Get().FileExists(*P)) { UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN %s: %s"), *F, *Err); }
			continue;
		}
		const TSharedPtr<FJsonObject> L = BRCampRtLocal::JObj(J, TEXT("lines"));
		if (!L.IsValid()) { continue; }
		for (const auto& KV : L->Values)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!KV.Value.IsValid() || !KV.Value->TryGetObject(O) || !O) { continue; }
			FLineInfo I;
			I.Speaker = FName(*BRCampRtLocal::JStr(*O, TEXT("speaker")));
			I.Channel = BRCampRtLocal::JStr(*O, TEXT("channel"));
			I.Text = BRCampRtLocal::JStr(*O, TEXT("text"));
			I.File = F;
			LineMap.Add(FName(*KV.Key), I);
		}
	}
	return LineMap;
}

TSharedPtr<FJsonObject> FBRCampaignRuntime::ScoreConfig(const TSharedPtr<FJsonObject>& Mission)
{
	TSharedPtr<FJsonObject> Base = BRCampRtLocal::JObj(Campaign(), TEXT("score"));
	if (!Base.IsValid()) { Base = MakeShared<FJsonObject>(); }
	TSharedPtr<FJsonObject> Over = BRCampRtLocal::JObj(Mission, TEXT("score"));
	if (!Over.IsValid()) { return Base; }
	// one level deep merge (rulings / grades / timeBonus objects merge per key)
	TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
	Out->Values = Base->Values;
	for (const auto& KV : Over->Values)
	{
		const TSharedPtr<FJsonObject>* OB = nullptr;
		const TSharedPtr<FJsonObject>* OO = nullptr;
		if (KV.Value.IsValid() && KV.Value->TryGetObject(OO) && Base->TryGetObjectField(*KV.Key, OB))
		{
			TSharedPtr<FJsonObject> Mg = MakeShared<FJsonObject>();
			Mg->Values = (*OB)->Values;
			for (const auto& K2 : (*OO)->Values) { Mg->Values.Add(K2.Key, K2.Value); }
			Out->SetObjectField(*KV.Key, Mg);
		}
		else
		{
			Out->Values.Add(KV.Key, KV.Value);
		}
	}
	return Out;
}

// ─── progress ───────────────────────────────────────────────────────────────────────────────────────────────────────
FString FBRCampaignRuntime::SavePath() { return FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("campaign.json"); }

namespace BRCampRtLocal
{
bool IsCompleteProgress(const TSharedPtr<FJsonObject>& Progress)
{
	return Progress && Progress->HasTypedField<EJson::Object>(TEXT("missions")) &&
	       Progress->HasTypedField<EJson::Object>(TEXT("flags")) && Progress->HasTypedField<EJson::Array>(TEXT("codex"));
}

// A committed file wins over a leftover temporary file. During a replacement Unreal can
// remove the destination before the rename, leaving the complete new save in .tmp.
TSharedPtr<FJsonObject> ReadProgress(const FString& Path)
{
	IFileManager& Files = IFileManager::Get();
	TSharedPtr<FJsonObject> Current;
	if (Files.FileExists(*Path))
	{
		FString Err;
		Current = BRData::LoadJsonFile(Path, &Err);
		if (IsCompleteProgress(Current)) { return Current; }
		if (Current) { Err = TEXT("incomplete campaign data"); }
		const bool bKept = Files.Copy(*(Path + TEXT(".bad")), *Path) == COPY_OK;
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN invalid save %s (%s), %s"), *Path, *Err,
		       bKept ? TEXT("kept as .bad") : TEXT("could not preserve .bad copy"));
	}
	for (const TCHAR* Suffix : {TEXT(".tmp"), TEXT(".bak")})
	{
		const FString Candidate = Path + Suffix;
		if (!Files.FileExists(*Candidate)) { continue; }
		TSharedPtr<FJsonObject> Recovered = BRData::LoadJsonFile(Candidate);
		if (!IsCompleteProgress(Recovered))
		{
			UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN ignoring incomplete recovery file %s"), *Candidate);
			continue;
		}
		// Never move the backup. It remains usable if restoring the primary is interrupted.
		const bool bRestored = Files.Copy(*Path, *Candidate) == COPY_OK;
		if (bRestored && Candidate.EndsWith(TEXT(".tmp"))) { Files.Delete(*Candidate); }
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN recovered progress from %s"), *Candidate);
		if (!bRestored) { UE_LOG(LogBRCampaignCore, Error, TEXT("BRCAMPAIGN could not restore %s on disk"), *Path); }
		return Recovered;
	}
	// Keep any usable fields from older saves if there was no complete copy.
	return Current;
}

bool WriteProgress(const FString& Path, const TSharedPtr<FJsonObject>& Progress)
{
	IFileManager& Files = IFileManager::Get();
	Files.MakeDirectory(*FPaths::GetPath(Path), true);
	const FString Tmp = Path + TEXT(".tmp");
	if (!FFileHelper::SaveStringToFile(Serialize(Progress), *Tmp)) { return false; }
	// Only rotate a readable previous save. Never overwrite a good backup with a broken primary.
	if (Files.FileExists(*Path) && IsCompleteProgress(BRData::LoadJsonFile(Path)) &&
	    Files.Copy(*(Path + TEXT(".bak")), *Path) != COPY_OK)
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN could not back up %s"), *Path);
	}
	return Files.Move(*Path, *Tmp, true, true);
}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRCampaignSaveRecoveryTest, "BR.Campaign.SaveRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBRCampaignSaveRecoveryTest::RunTest(const FString& Parameters)
{
	using namespace BRCampRtLocal;
	IFileManager& Files = IFileManager::Get();
	const FString Path = FPaths::CreateTempFilename(*FPaths::ProjectSavedDir(), TEXT("BRCampaignTest"), TEXT(".json"));
	const FString Tmp = Path + TEXT(".tmp");
	const FString Backup = Path + TEXT(".bak");
	const FString Bad = Path + TEXT(".bad");
	auto ReadDifficulty = [&]() { return static_cast<int32>(JNum(ReadProgress(Path), TEXT("difficulty"), -1.0)); };
	TestEqual(TEXT("No progress on first launch"), ReadDifficulty(), -1);

	const TSharedPtr<FJsonObject> Progress = MakeShared<FJsonObject>();
	Progress->SetObjectField(TEXT("missions"), MakeShared<FJsonObject>());
	Progress->SetObjectField(TEXT("flags"), MakeShared<FJsonObject>());
	Progress->SetArrayField(TEXT("codex"), TArray<TSharedPtr<FJsonValue>>());
	Progress->SetNumberField(TEXT("difficulty"), 1);
	TestTrue(TEXT("Write initial save"), WriteProgress(Path, Progress));
	Progress->SetNumberField(TEXT("difficulty"), 2);
	TestTrue(TEXT("Update save"), WriteProgress(Path, Progress));
	TestTrue(TEXT("Seed stale temporary file"), Files.Copy(*Tmp, *Backup) == COPY_OK);
	TestEqual(TEXT("Committed progress wins"), ReadDifficulty(), 2);

	TestTrue(TEXT("Interrupt before rename"), Files.Move(*Tmp, *Path, true, true));
	TestEqual(TEXT("Complete temporary file wins over backup"), ReadDifficulty(), 2);
	TestTrue(TEXT("Primary restored"), Files.FileExists(*Path) && !Files.FileExists(*Tmp));
	TestTrue(TEXT("Damage primary"), FFileHelper::SaveStringToFile(TEXT("{"), *Path));
	TestTrue(TEXT("Leave incomplete temporary file"), FFileHelper::SaveStringToFile(TEXT("{}"), *Tmp));
	AddExpectedMessage(TEXT("BRCAMPAIGN invalid save"), ELogVerbosity::Warning);
	AddExpectedMessage(TEXT("BRCAMPAIGN ignoring incomplete recovery file"), ELogVerbosity::Warning);
	TestEqual(TEXT("Recover previous save"), ReadDifficulty(), 1);
	FString Contents;
	TestTrue(TEXT("Keep damaged file for inspection"), FFileHelper::LoadFileToString(Contents, *Bad) && Contents == TEXT("{"));
	TestTrue(TEXT("Keep backup after repair"), Files.FileExists(*Backup));
	TestEqual(TEXT("Repaired save survives reload"), ReadDifficulty(), 1);
	for (const FString& File : {Path, Tmp, Backup, Bad}) { Files.Delete(*File); }
	return true;
}
#endif

void FBRCampaignRuntime::LoadSave()
{
	Save = BRCampRtLocal::ReadProgress(SavePath());
	if (!Save.IsValid())
	{
		Save = MakeShared<FJsonObject>();
		Save->SetNumberField(TEXT("version"), 1);
		Save->SetNumberField(TEXT("difficulty"), 1);
	}
	if (!Save->HasTypedField<EJson::Object>(TEXT("missions"))) { Save->SetObjectField(TEXT("missions"), MakeShared<FJsonObject>()); }
	if (!Save->HasTypedField<EJson::Object>(TEXT("flags"))) { Save->SetObjectField(TEXT("flags"), MakeShared<FJsonObject>()); }
	if (!Save->HasTypedField<EJson::Array>(TEXT("codex"))) { Save->SetArrayField(TEXT("codex"), TArray<TSharedPtr<FJsonValue>>()); }
}

void FBRCampaignRuntime::WriteSave()
{
	if (!Save.IsValid())
	{
		return;
	}
	Save->SetStringField(TEXT("savedAt"), FDateTime::UtcNow().ToIso8601());
	if (!BRCampRtLocal::WriteProgress(SavePath(), Save))
	{
		UE_LOG(LogBRCampaignCore, Error, TEXT("BRCAMPAIGN could not save progress to %s"), *SavePath());
	}
}

TSharedPtr<FJsonObject> FBRCampaignRuntime::MissionSave(FName Id, bool bCreate)
{
	TSharedPtr<FJsonObject> Ms = BRCampRtLocal::JObj(Save, TEXT("missions"));
	if (!Ms.IsValid())
	{
		return nullptr;
	}
	TSharedPtr<FJsonObject> One = BRCampRtLocal::JObj(Ms, *Id.ToString());
	if (!One.IsValid() && bCreate)
	{
		One = MakeShared<FJsonObject>();
		Ms->SetObjectField(Id.ToString(), One);
	}
	return One;
}

TSharedPtr<FJsonObject> FBRCampaignRuntime::FlagsObj()
{
	TSharedPtr<FJsonObject> F = BRCampRtLocal::JObj(Save, TEXT("flags"));
	if (!F.IsValid() && Save.IsValid())
	{
		F = MakeShared<FJsonObject>();
		Save->SetObjectField(TEXT("flags"), F);
	}
	return F;
}

FString FBRCampaignRuntime::PersistedFlag(const FString& Key) const
{
	return BRCampRtLocal::JStr(BRCampRtLocal::JObj(Save, TEXT("flags")), *Key);
}

void FBRCampaignRuntime::SetPersistedFlag(const FString& Key, const FString& Value)
{
	if (TSharedPtr<FJsonObject> F = FlagsObj())
	{
		if (Value.IsEmpty()) { F->RemoveField(*Key); }
		else { F->SetStringField(Key, Value); }
	}
}

bool FBRCampaignRuntime::IsCompleted(FName Id)
{
	const TSharedPtr<FJsonObject> One = MissionSave(Id, false);
	return One.IsValid() && One->HasField(TEXT("completed")) && One->GetBoolField(TEXT("completed"));
}

bool FBRCampaignRuntime::IsUnlocked(FName Id)
{
	const TArray<FName> Ch = ChapterIds();
	const int32 I = Ch.IndexOfByKey(Id);
	if (I == 0)
	{
		return true;
	}
	const TSharedPtr<FJsonObject> One = MissionSave(Id, false);
	if (One.IsValid() && One->HasField(TEXT("unlocked")) && One->GetBoolField(TEXT("unlocked")))
	{
		return true;
	}
	if (I > 0 && IsCompleted(Ch[I - 1]))
	{
		return true;
	}
	// a mission whose "next" points here unlocks it on success
	for (const FName& C : Ch)
	{
		if (IsCompleted(C))
		{
			const TSharedPtr<FJsonObject> Mj = MissionCached(C);
			if (Mj.IsValid() && BRCampRtLocal::JStr(Mj, TEXT("next")) == Id.ToString()) { return true; }
		}
	}
	return false;
}

int32 FBRCampaignRuntime::Difficulty() const { return FMath::Clamp(static_cast<int32>(BRCampRtLocal::JNum(Save, TEXT("difficulty"), 1.0)), 0, 2); }

TMap<FString, double> FBRCampaignRuntime::Totals()
{
	TMap<FString, double> Out;
	const TSharedPtr<FJsonObject> Ms = BRCampRtLocal::JObj(Save, TEXT("missions"));
	if (!Ms.IsValid())
	{
		return Out;
	}
	for (const auto& KV : Ms->Values)
	{
		const TSharedPtr<FJsonObject>* One = nullptr;
		if (!KV.Value.IsValid() || !KV.Value->TryGetObject(One) || !One) { continue; }
		const TSharedPtr<FJsonObject> T = BRCampRtLocal::JObj(*One, TEXT("totals"));
		if (!T.IsValid()) { continue; }
		for (const auto& S : T->Values)
		{
			if (S.Value.IsValid() && S.Value->Type == EJson::Number) { Out.FindOrAdd(FString(*S.Key)) += S.Value->AsNumber(); }
		}
	}
	return Out;
}

// ─── codex ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignRuntime::GatherCodex(TArray<TSharedPtr<FJsonObject>>& Out)
{
	Out.Reset();
	TMap<FString, int32> Index;
	auto AddFrom = [&](const TSharedPtr<FJsonObject>& Src)
	{
		if (const TArray<TSharedPtr<FJsonValue>>* A = BRCampRtLocal::JArr(Src, TEXT("codex")))
		{
			for (const TSharedPtr<FJsonValue>& V : *A)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (!V.IsValid() || !V->TryGetObject(O) || !O) { continue; }
				const FString Id = BRCampRtLocal::JStr(*O, TEXT("id"));
				if (Id.IsEmpty()) { continue; }
				if (const int32* I = Index.Find(Id)) { Out[*I] = *O; }
				else { Index.Add(Id, Out.Add(*O)); }
			}
		}
	};
	AddFrom(Campaign());
	for (const FName& C : ChapterIds())
	{
		AddFrom(MissionCached(C));
	}
}

TSet<FString> FBRCampaignRuntime::UnlockedCodexIds()
{
	TSet<FString> S;
	if (const TArray<TSharedPtr<FJsonValue>>* A = BRCampRtLocal::JArr(Save, TEXT("codex")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			if (V.IsValid() && V->Type == EJson::String) { S.Add(V->AsString()); }
		}
	}
	return S;
}

bool FBRCampaignRuntime::IsCodexUnlocked(const TSharedPtr<FJsonObject>& E)
{
	const FString Id = BRCampRtLocal::JStr(E, TEXT("id"));
	if (UnlockedCodexIds().Contains(Id) || UnlockedCodexIds().Contains(TEXT("*")))
	{
		return true;
	}
	const FString U = BRCampRtLocal::JStr(E, TEXT("unlock"));
	if (U.IsEmpty())
	{
		return false;   // only by an explicit unlock (mission "unlock" / briefing "intel")
	}
	if (U == TEXT("start"))
	{
		return true;
	}
	if (ChapterIds().Contains(FName(*U)) || (!U.Contains(TEXT(":")) && !U.Contains(TEXT("=")) && MissionCached(FName(*U)).IsValid()))
	{
		return IsCompleted(FName(*U));
	}
	return EvalStatic(U, FString::Printf(TEXT("codex %s unlock"), *Id));
}

void FBRCampaignRuntime::UnlockCodex(const FString& Id)
{
	if (!Save.IsValid() || Id.IsEmpty() || UnlockedCodexIds().Contains(Id))
	{
		return;
	}
	TArray<TSharedPtr<FJsonValue>> A;
	if (const TArray<TSharedPtr<FJsonValue>>* Old = BRCampRtLocal::JArr(Save, TEXT("codex"))) { A = *Old; }
	A.Add(MakeShared<FJsonValueString>(Id));
	Save->SetArrayField(TEXT("codex"), A);
}

FBRCodexEntry FBRCampaignRuntime::MakeCodex(const TSharedPtr<FJsonObject>& E, bool bUnlocked) const
{
	FBRCodexEntry C;
	C.Id = FName(*BRCampRtLocal::JStr(E, TEXT("id")));
	C.Title = FText::FromString(BRCampRtLocal::JStr(E, TEXT("title"), C.Id.ToString()));
	C.Category = FText::FromString(BRCampRtLocal::JStr(E, TEXT("category"), TEXT("Intel")));
	C.Body = bUnlocked ? FText::FromString(BRCampRtLocal::JStr(E, TEXT("body"))) : FText::GetEmpty();
	C.bUnlocked = bUnlocked;
	return C;
}

// ─── endings ────────────────────────────────────────────────────────────────────────────────────────────────────────
TSharedPtr<FJsonObject> FBRCampaignRuntime::EvalEnding()
{
	if (const TArray<TSharedPtr<FJsonValue>>* A = BRCampRtLocal::JArr(Campaign(), TEXT("endings")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (V.IsValid() && V->TryGetObject(O) && O && EvalStatic(BRCampRtLocal::JStr(*O, TEXT("when"), TEXT("true")), FString::Printf(TEXT("ending %s"), *BRCampRtLocal::JStr(*O, TEXT("id")))))
			{
				return *O;
			}
		}
	}
	return nullptr;
}

bool FBRCampaignRuntime::FillEnding(FBREndingInfo& Out)
{
	Out = FBREndingInfo();
	const FString Stored = BRCampRtLocal::JStr(Save, TEXT("ending"));
	if (Stored.IsEmpty())
	{
		return false;
	}
	TSharedPtr<FJsonObject> E;
	if (const TArray<TSharedPtr<FJsonValue>>* A = BRCampRtLocal::JArr(Campaign(), TEXT("endings")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (V.IsValid() && V->TryGetObject(O) && O && BRCampRtLocal::JStr(*O, TEXT("id")) == Stored) { E = *O; break; }
		}
	}
	if (!E.IsValid())
	{
		return false;
	}
	Out.Id = FName(*Stored);
	Out.Title = FText::FromString(BRCampRtLocal::JStr(E, TEXT("title")));
	Out.Text = FText::FromString(BRCampRtLocal::JStr(E, TEXT("text")));
	if (const TArray<TSharedPtr<FJsonValue>>* L = BRCampRtLocal::JArr(E, TEXT("lines")))
	{
		for (const TSharedPtr<FJsonValue>& V : *L) { if (V.IsValid()) { Out.Lines.Add(FName(*V->AsString())); } }
	}
	if (const TArray<TSharedPtr<FJsonValue>>* F = BRCampRtLocal::JArr(E, TEXT("fates")))
	{
		for (const TSharedPtr<FJsonValue>& V : *F)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!V.IsValid() || !V->TryGetObject(O) || !O) { continue; }
			const FString When = BRCampRtLocal::JStr(*O, TEXT("when"));
			if (!When.IsEmpty() && !EvalStatic(When, TEXT("fate"))) { continue; }
			FBRHudLine Ln;
			Ln.Label = FText::FromString(BRCampRtLocal::JStr(*O, TEXT("name")));
			Ln.Value = FText::FromString(BRCampRtLocal::JStr(*O, TEXT("text")));
			Out.Fates.Add(Ln);
		}
	}
	if (const TArray<TSharedPtr<FJsonValue>>* Ev = BRCampRtLocal::JArr(Campaign(), TEXT("evidence")))
	{
		for (const TSharedPtr<FJsonValue>& V : *Ev)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!V.IsValid() || !V->TryGetObject(O) || !O) { continue; }
			const FString Id = BRCampRtLocal::JStr(*O, TEXT("id"));
			const FString Val = PersistedFlag(Id);
			FBRHudLine Ln;
			Ln.Label = FText::FromString(BRCampRtLocal::JStr(*O, TEXT("label"), Id));
			if (BRCampRtLocal::FlagIsSet(Val))
			{
				Ln.Value = FText::FromString(TEXT("Collected"));
				Ln.Color = FLinearColor(0.55f, 1.0f, 0.55f);
			}
			else if (!Val.IsEmpty())
			{
				const FString Lost = BRCampRtLocal::JStr(*O, TEXT("lost"));
				Ln.Value = FText::FromString(Lost.IsEmpty() ? FString(TEXT("Lost")) : FString::Printf(TEXT("Lost: %s"), *Lost));
				Ln.Color = FLinearColor(1.0f, 0.45f, 0.4f);
			}
			else
			{
				Ln.Value = FText::FromString(TEXT("Never found"));
				Ln.Color = FLinearColor(0.6f, 0.6f, 0.6f);
			}
			Out.Evidence.Add(Ln);
		}
	}
	const TMap<FString, double> T = Totals();
	auto Tot = [&T](const TCHAR* K) { const double* V = T.Find(K); return V ? FMath::RoundToInt(*V) : 0; };
	int32 Done = 0, Score = 0;
	for (const FName& C : ChapterIds())
	{
		if (IsCompleted(C))
		{
			++Done;
			Score += static_cast<int32>(BRCampRtLocal::JNum(MissionSave(C, false), TEXT("lastScore"), 0.0));
		}
	}
	auto Add = [&Out](const FString& L, const FString& V) { FBRHudLine Ln; Ln.Label = FText::FromString(L); Ln.Value = FText::FromString(V); Out.Stats.Add(Ln); };
	Add(TEXT("Missions"), FString::Printf(TEXT("%d of %d"), Done, ChapterIds().Num()));
	Add(TEXT("Campaign score"), FString::FromInt(Score));
	Add(TEXT("Shots fired"), FString::FromInt(Tot(TEXT("shots"))));
	Add(TEXT("Justified shots"), FString::FromInt(Tot(TEXT("justified")) + Tot(TEXT("justified_late"))));
	Add(TEXT("Unjustified shots"), FString::FromInt(Tot(TEXT("unjustified"))));
	Add(TEXT("Bystanders hit"), FString::FromInt(Tot(TEXT("civ_hits"))));
	Add(TEXT("Threats stopped before they fired"), FString::FromInt(Tot(TEXT("threats_before_fire"))));
	Add(TEXT("Hits taken"), FString::FromInt(Tot(TEXT("player_hits"))));
	return true;
}

// ─── static conditions ──────────────────────────────────────────────────────────────────────────────────────────────
bool FBRCampaignRuntime::EvalStaticAtom(const BRCampaignCond::FAtom& A, bool& bOk, const TMap<FName, FString>* RunFlags)
{
	using namespace BRCampaignCond;
	bOk = true;
	if (A.Kind == EKind::Const)
	{
		return A.Name == TEXT("true");
	}
	auto Flag = [&](const FString& K) -> FString
	{
		if (RunFlags)
		{
			if (const FString* V = RunFlags->Find(FName(*K))) { return *V; }
		}
		return PersistedFlag(K);
	};
	if (A.Name == TEXT("flag"))
	{
		const FString V = Flag(A.Arg);
		if (A.Op.IsEmpty()) { return BRCampRtLocal::FlagIsSet(V); }
		const bool bEq = V.Equals(A.Rhs, ESearchCase::IgnoreCase);
		return A.Op == TEXT("!=") ? !bEq : bEq;
	}
	if (A.Name == TEXT("flags"))
	{
		TSet<FString> Keys;
		if (const TSharedPtr<FJsonObject> F = BRCampRtLocal::JObj(Save, TEXT("flags")))
		{
			for (const auto& KV : F->Values) { Keys.Add(FString(*KV.Key)); }
		}
		if (RunFlags)
		{
			for (const auto& KV : *RunFlags) { Keys.Add(KV.Key.ToString()); }
		}
		int32 N = 0;
		for (const FString& K : Keys)
		{
			if (K.StartsWith(A.Arg) && BRCampRtLocal::FlagIsSet(Flag(K))) { ++N; }
		}
		return Compare(N, A.Op, A.Num);
	}
	if (A.Name == TEXT("total"))
	{
		const TMap<FString, double> T = Totals();
		const double* V = T.Find(A.Arg);
		return Compare(V ? *V : 0.0, A.Op, A.Num);
	}
	if (A.Name == TEXT("difficulty"))
	{
		const int32 D = Active ? Active->Difficulty : Difficulty();
		return Compare(D, A.Op, A.Num);
	}
	bOk = false;
	return false;
}

bool FBRCampaignRuntime::EvalStatic(const FString& Cond, const FString& Where)
{
	FString Err;
	const TSharedPtr<BRCampaignCond::FNode> N = BRCampaignCond::ParseCached(Cond, &Err);
	if (!N)
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN %s: condition '%s': %s"), *Where, *Cond, *Err);
		return false;
	}
	return BRCampaignCond::Eval(N, [this, &Where](const BRCampaignCond::FAtom& A)
	{
		bool bOk = false;
		const bool R = EvalStaticAtom(A, bOk, nullptr);
		if (!bOk)
		{
			UE_LOG(LogBRCampaignCore, Verbose, TEXT("BRCAMPAIGN %s: '%s' needs a running mission (false)"), *Where, *A.Raw);
		}
		return R;
	});
}

// ─── loadout crash safety ───────────────────────────────────────────────────────────────────────────────────────────
void FBRCampaignRuntime::RecoverLoadout()
{
	const TSharedPtr<FJsonObject> B = BRCampRtLocal::JObj(Save, TEXT("loadoutBackup"));
	if (!B.IsValid())
	{
		return;
	}
	const FString Text = BRCampRtLocal::JStr(B, TEXT("file"));
	const FString Path = FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("loadout.json");
	FBRLoadout L;
	if (const TArray<TSharedPtr<FJsonValue>>* Sl = BRCampRtLocal::JArr(B, TEXT("slots")))
	{
		for (const TSharedPtr<FJsonValue>& V : *Sl)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!V.IsValid() || !V->TryGetObject(O) || !O) { continue; }
			FBRLoadoutSlot S;
			S.Gun = FName(*BRCampRtLocal::JStr(*O, TEXT("gun")));
			S.Optic = FName(*BRCampRtLocal::JStr(*O, TEXT("optic")));
			S.Ammo = FName(*BRCampRtLocal::JStr(*O, TEXT("ammo")));
			S.ZeroM = static_cast<int32>(BRCampRtLocal::JNum(*O, TEXT("zero"), 0.0));
			L.Slots.Add(S);
		}
	}
	if (UBRLoadoutSubsystem* Lo = UBRLoadoutSubsystem::Get(Owner); Lo && L.Slots.Num() > 0)
	{
		Lo->SetLoadout(L);
	}
	if (!Text.IsEmpty())
	{
		FFileHelper::SaveStringToFile(Text, *Path);
	}
	else if (BRCampRtLocal::JNum(B, TEXT("hadFile"), 1.0) == 0.0)
	{
		IFileManager::Get().Delete(*Path);
	}
	Save->RemoveField(TEXT("loadoutBackup"));
	WriteSave();
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN restored the player's own loadout after an unfinished mission (%d slots)"), L.Slots.Num());
}

// ─── asset preload (spawn hitch) ────────────────────────────────────────────────────────────────────────────────────
static TAutoConsoleVariable<int32> CVarBRCampPreload(TEXT("br.campaign.Preload"), 1,
	TEXT("W13 CORE: 1 = the assets of a mission's person variants load asynchronously from the briefing / mission start (people wait for it, max 5 s); 0 = loaded on the first spawn (synchronous)."));

namespace BRCampRtLocal
{
void CollectGamePaths(const TSharedPtr<FJsonValue>& V, TSet<FString>& Out, bool bPostProcess = false)
{
	if (!V.IsValid()) { return; }
	if (V->Type == EJson::String)
	{
		const FString S = V->AsString();
		if (!S.StartsWith(TEXT("/Game/"))) { return; }
		// A package-only streamable handle can outlive its exports after GC. Keep the actual
		// assets, including the generated animation class used by the face on a retry.
		if (bPostProcess) { Out.Add(UBRMHFaceComponent::PostProcessClassPath(S)); }
		else { Out.Add(S.Contains(TEXT(".")) ? S : S + TEXT(".") + FPaths::GetCleanFilename(S)); }
	}
	else if (V->Type == EJson::Array)
	{
		for (const TSharedPtr<FJsonValue>& E : V->AsArray()) { CollectGamePaths(E, Out); }
	}
	else if (V->Type == EJson::Object)
	{
		for (const auto& KV : V->AsObject()->Values)
		{
			CollectGamePaths(KV.Value, Out, KV.Key == TEXT("postProcessAnimBP"));
		}
	}
}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRCampaignPreloadPathsTest, "BR.Campaign.PreloadPaths",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FBRCampaignPreloadPathsTest::RunTest(const FString& Parameters)
{
	const TSharedPtr<FJsonObject> Variant = MakeShared<FJsonObject>();
	Variant->SetStringField(TEXT("face"), TEXT("/Game/Test/Face"));
	Variant->SetStringField(TEXT("mesh"), TEXT("/Game/Test/Kit.Mesh"));
	Variant->SetStringField(TEXT("note"), TEXT("ignore"));
	TSet<FString> Assets;
	for (const TCHAR* Path : {TEXT("/Game/Test/Anim"), TEXT("/Game/Test/Anim.Anim"), TEXT("/Game/Test/Anim.Anim_C")})
	{
		Variant->SetStringField(TEXT("postProcessAnimBP"), Path);
		BRCampRtLocal::CollectGamePaths(MakeShared<FJsonValueObject>(Variant), Assets);
	}
	TestEqual(TEXT("Aliases resolve to three distinct exports"), Assets.Num(), 3);
	TestTrue(TEXT("Package resolves to the face mesh"), Assets.Contains(TEXT("/Game/Test/Face.Face")));
	TestTrue(TEXT("Qualified asset keeps its object name"), Assets.Contains(TEXT("/Game/Test/Kit.Mesh")));
	TestTrue(TEXT("Keep the class used by the face"), Assets.Contains(TEXT("/Game/Test/Anim.Anim_C")));
	return true;
}
#endif

void FBRCampaignRuntime::PreloadMission(FName Id)
{
	if (CVarBRCampPreload.GetValueOnGameThread() == 0 || Preloads.Contains(Id))
	{
		return;
	}
	const TSharedPtr<FJsonObject> M = MissionCached(Id);
	const TSharedPtr<FJsonObject> Actors = BRCampRtLocal::JObj(M, TEXT("actors"));
	if (!Actors.IsValid())
	{
		return;
	}
	TSet<FString> Variants;
	for (const auto& KV : Actors->Values)
	{
		const TSharedPtr<FJsonObject>* A = nullptr;
		if (!KV.Value.IsValid() || !KV.Value->TryGetObject(A) || !A) { continue; }
		const FBRSpawnDef* Def = BRData::FindSpawnable(FName(*BRCampRtLocal::JStr(*A, TEXT("spawn"))));
		const FString V = Def ? BRData::Str(Def->Json, TEXT("shape.variant")) : FString();
		if (!V.IsEmpty()) { Variants.Add(V); }
	}
	if (Variants.Num() == 0)
	{
		return;
	}
	const TSharedPtr<FJsonObject> VarFile = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("variants.json"));
	const TSharedPtr<FJsonObject> MhFile = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("mh_faces.json"));
	const TSharedPtr<FJsonObject> VarAll = BRCampRtLocal::JObj(VarFile, TEXT("variants"));
	const TSharedPtr<FJsonObject> MhAll = BRCampRtLocal::JObj(MhFile, TEXT("variants"));
	TSet<FString> Paths;
	for (const FString& V : Variants)
	{
		if (VarAll.IsValid()) { BRCampRtLocal::CollectGamePaths(VarAll->TryGetField(*V), Paths); }
		if (MhAll.IsValid()) { BRCampRtLocal::CollectGamePaths(MhAll->TryGetField(*V), Paths); }
	}
	TArray<FSoftObjectPath> Soft;
	for (const FString& P : Paths) { Soft.Add(FSoftObjectPath(P)); }
	if (Soft.Num() == 0)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	TSharedPtr<FStreamableHandle> H = UAssetManager::GetStreamableManager().RequestAsyncLoad(Soft, FStreamableDelegate::CreateLambda([Id, T0, N = Soft.Num()]()
	{
		UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN preload %s: %d assets loaded in %.2f s"), *Id.ToString(), N, FPlatformTime::Seconds() - T0);
	}));
	Preloads.Add(Id, H);
	PreloadOrder.Remove(Id);
	PreloadOrder.Add(Id);
	while (PreloadOrder.Num() > 3)
	{
		Preloads.Remove(PreloadOrder[0]);   // releases the oldest mission's handle (its assets may be collected again)
		PreloadOrder.RemoveAt(0);
	}
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN preload %s: %d variants, %d assets requested (async)"), *Id.ToString(), Variants.Num(), Soft.Num());
}

bool FBRCampaignRuntime::IsPreloaded(FName Id) const
{
	const TSharedPtr<FStreamableHandle>* H = Preloads.Find(Id);
	return !H || !H->IsValid() || (*H)->HasLoadCompleted() || (*H)->WasCanceled();
}

// ─── mission control ────────────────────────────────────────────────────────────────────────────────────────────────
bool FBRCampaignRuntime::Start(FName Id, bool bForce)
{
	// The travel request owns the next start. A second in-place start during the load would
	// otherwise change lastMission and consume an attempt in the world being left.
	if (UBRCampaignTravel::IsTravelling())
	{
		NextExtra.Reset();
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN start %s refused: map travel in progress"), *Id.ToString());
		return false;
	}
	UWorld* W = GetWorld();
	UBRModeSubsystem* Ms = W ? W->GetSubsystem<UBRModeSubsystem>() : nullptr;
	FString Err;
	const TSharedPtr<FJsonObject> Mission = Id.IsNone() ? nullptr : LoadMission(Id, &Err);
	if (!Ms || !Mission.IsValid())
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN start %s refused: %s"), *Id.ToString(), Err.IsEmpty() ? TEXT("no mode subsystem") : *Err);
		NextExtra.Reset();
		return false;
	}
	if (!bForce && !IsUnlocked(Id))
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN start %s refused: locked"), *Id.ToString());
		NextExtra.Reset();
		return false;
	}
	TMap<FName, FString> Extra = NextExtra;
	NextExtra.Reset();
	// W14 CORE: route. The mission's map / env (lighting, dress) differ from this world: travel there (loading screen); the
	// start is committed in the new world (one attempt). br.campaign.Travel 0 = rollback (missions run on the current map).
	if (UBRCampaignTravel::Enabled())
	{
		FBRMissionMapPlan Plan;
		FString PErr, Why;
		if (!UBRCampaignTravel::PlanFor(Mission, Plan, &PErr))
		{
			UE_LOG(LogBRCampaignCore, Error, TEXT("BRCAMPAIGN start %s refused: %s (br.campaign.Validate; br.campaign.Travel 0 runs it on this map)"), *Id.ToString(), *PErr);
			return false;
		}
		if (UBRCampaignTravel::NeedsTravel(W, Plan, &Why))
		{
			UBRCampaignTravel* T = UBRCampaignTravel::Get(W);
			FString Title;
			Mission->TryGetStringField(TEXT("title"), Title);
			UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN start %s: travel to %s (%s)"), *Id.ToString(), *Plan.Map, *Why);
			return T && T->TravelForMission(W, Id, bForce, Extra, Plan, Title);
		}
	}
	return Commit(Id, bForce, Extra);
}

bool FBRCampaignRuntime::Commit(FName Id, bool bForce, const TMap<FName, FString>& Extra)
{
	UWorld* W = GetWorld();
	UBRModeSubsystem* Ms = W ? W->GetSubsystem<UBRModeSubsystem>() : nullptr;
	FString Err;
	if (!Ms || Id.IsNone() || !LoadMission(Id, &Err).IsValid())
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN start %s refused: %s"), *Id.ToString(), Err.IsEmpty() ? TEXT("no mode subsystem") : *Err);
		return false;
	}
	if (!bForce && !IsUnlocked(Id))
	{
		UE_LOG(LogBRCampaignCore, Warning, TEXT("BRCAMPAIGN start %s refused: locked"), *Id.ToString());
		return false;
	}
	TMap<FName, FString> O;
	O.Add(FName("mission"), Id.ToString());
	O.Add(FName("difficulty"), FString::FromInt(Difficulty()));
	for (const TPair<FName, FString>& KV : Extra) { O.Add(KV.Key, KV.Value); }
	Save->SetBoolField(TEXT("started"), true);
	Save->SetStringField(TEXT("lastMission"), Id.ToString());
	if (TSharedPtr<FJsonObject> One = MissionSave(Id, true))
	{
		One->SetNumberField(TEXT("attempts"), BRCampRtLocal::JNum(One, TEXT("attempts"), 0.0) + 1.0);
	}
	WriteSave();
	LastMission = Id;
	LastOpts = O;
	UE_LOG(LogBRCampaignCore, Display, TEXT("BRCAMPAIGN start %s difficulty %s%s on %s"), *Id.ToString(), *O[FName("difficulty")], bForce ? TEXT(" (forced)") : TEXT(""), *BRMap::ShortName(W));
	return Ms->StartMode(FName("campaign"), O);
}

void FBRCampaignRuntime::SetLastDebrief(const FBRDebriefInfo& D)
{
	if (Owner)
	{
		Owner->LastDebrief = D;
	}
}

const FBRDebriefInfo& FBRCampaignRuntime::GetLastDebriefRef() const
{
	static FBRDebriefInfo Empty;
	return Owner ? Owner->LastDebrief : Empty;
}
