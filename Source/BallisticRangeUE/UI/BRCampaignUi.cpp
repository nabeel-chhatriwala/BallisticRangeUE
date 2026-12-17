// BRCampaignUi.cpp -- W13 UI (2026-12-05). See BRCampaignUi.h.
#include "UI/BRCampaignUi.h"

#include "Camera/PlayerCameraManager.h"
#include "Campaign/BRCampaignDialogue.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/BRPlayerAgentComponent.h"
#include "Containers/Ticker.h"
#include "Data/BRGameData.h"
#include "Game/BRModeSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Widgets/SViewport.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "UI/BRGameFlowSubsystem.h"
#include "UI/SBRGameHud.h"
#include "UI/SBRMenu.h"
#include "UI/SBRUITheme.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCampUI, Log, All);

static TAutoConsoleVariable<int32> CVarBRCampPP(TEXT("br.ui.camp.PP"), 1, TEXT("W13 UI: 1 (default) = suppression post-process (desaturation + vignette) in campaign missions; 0 = off"));

// ─── helpers ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRCampUiData
{
FText Tx(const FString& S) { return FText::FromString(S); }
FString JStr(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	FString S;
	if (O.IsValid()) { O->TryGetStringField(K, S); }
	return S;
}
const TArray<TSharedPtr<FJsonValue>>* JArr(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (O.IsValid() && O->TryGetArrayField(K, A)) { return A; }
	return nullptr;
}
TSharedPtr<FJsonObject> JObj(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TSharedPtr<FJsonObject>* P = nullptr;
	if (O.IsValid() && O->TryGetObjectField(K, P) && P) { return *P; }
	return nullptr;
}
TArray<FString> JStrings(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	TArray<FString> Out;
	if (const TArray<TSharedPtr<FJsonValue>>* A = JArr(O, K))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			FString S;
			if (V.IsValid() && V->TryGetString(S)) { Out.Add(S); }
		}
	}
	return Out;
}
FString CampDir() { return BRData::Root() / TEXT("Campaign"); }
double NowS() { return FPlatformTime::Seconds(); }
FString PtsStr(int32 P) { return P > 0 ? FString::Printf(TEXT("+%d"), P) : (P < 0 ? FString::Printf(TEXT("−%d"), -P) : FString(TEXT("0"))); }

struct FDemoChapter { const TCHAR* Id; int32 Act; const TCHAR* Title; const TCHAR* Sub; const TCHAR* Date; const TCHAR* Loc; const TCHAR* Summary; };
const FDemoChapter GDemoChapters[] = {
	{TEXT("m1_qualification"), 1, TEXT("Qualification"), TEXT("APS pistol qualification course"), TEXT("30 days before the election"), TEXT("Ridgeline Federal Training Range, near bay"),
	 TEXT("Range Master Gus Mendel runs today's Protective Service pistol qualification: four stages from three to twenty-five metres, from the holster, on the beep, then the plate rack.\n\nEighty percent passes. Ninety puts your name on his wall. Whoever passes today goes straight onto a candidate detail.")},
	{TEXT("m2_open_day"), 1, TEXT("Open Day"), TEXT("Rope line, veterans' open day"), TEXT("24 days before the election"), TEXT("Ridgeline, near bay rope line"),
	 TEXT("Senator Varga is shaking hands at Ridgeline's veterans' open day. You hold the end of the rope line: cover and observe.\n\nPhones, cameras and nervous hands. Most of them are nothing. Say the words before you press the trigger.")},
	{TEXT("m3_counterwatch"), 1, TEXT("Counterwatch"), TEXT("Unknown-distance rifle with Overwatch"), TEXT("17 days before the election"), TEXT("Ridgeline long range, bench tower"),
	 TEXT("Agent Teo Okafor, callsign OVERWATCH, spots for you: a cold-bore shot at 300 m, then unknown-distance steel out to 1000 m.\n\nThe advance plan for the lakeside rally came back from Hollis with the counter-sniper post moved. Reyes moved it back.")},
	{TEXT("m4_lakeside"), 2, TEXT("Lakeside"), TEXT("Counter-sniper overwatch"), TEXT("10 days before the election"), TEXT("Ridgeline Lake, east shore"),
	 TEXT("Senator Varga speaks on the near shore of the lake. You hold the bench tower with Okafor; the far shore is 300 to 420 m out and the treeline runs to 650 m.\n\nThree people on the far side could be holding a lens, a radio or a rifle. Only one of them is a threat.")},
	{TEXT("m5_custody"), 2, TEXT("Chain of Custody"), TEXT("Defend the evidence locker"), TEXT("9 days before the election"), TEXT("Ridgeline evidence shed"),
	 TEXT("The lakeside rifleman's credential sits in the Ridgeline evidence locker. The Directorate wants it. Reyes says the chain of custody stays with the Protective Service until a judge says otherwise.\n\nRange staff are still working the field.")},
	{TEXT("m6_article_nine"), 3, TEXT("Article Nine"), TEXT("Election eve"), TEXT("Election eve"), TEXT("Ridgeline range office"),
	 TEXT("Article Nine is in force and the election is postponed. Warrants name Reyes, Okafor and an unnamed agent.\n\nSenator Varga is recording a broadcast with the evidence. Directorate officers are coming across the field: some of them were lied to. Some of them were not.")},
};
const TCHAR* GActTitles[] = {TEXT("Act I — The Detail"), TEXT("Act II — The Rally"), TEXT("Act III — Mandate")};

/** missions/<id>.json (MISSIONS' files), cached for 3 s: the demo screens read them often. Null when missing. */
TSharedPtr<FJsonObject> MissionFile(const FString& Id)
{
	struct FEntry { TSharedPtr<FJsonObject> J; double T = -100.0; };
	static TMap<FString, FEntry> Cache;
	FEntry& E = Cache.FindOrAdd(Id);
	const double Now = FPlatformTime::Seconds();
	if (Now - E.T > 3.0)
	{
		E.T = Now;
		const FString P = CampDir() / TEXT("missions") / (Id + TEXT(".json"));
		E.J = FPaths::FileExists(P) ? BRData::LoadJsonFile(P) : nullptr;
	}
	return E.J;
}

// ─── overflow stress data (br.ui.camp.Demo stress briefing|debrief|ending; W13 UI overflow fix) ─────────────────────
const TCHAR* GStressPara = TEXT("The detail moves at first light. Every post reports twice an hour, every vehicle is logged at the gate, and nobody touches a weapon on the line without a reason they can say out loud. This paragraph is long on purpose: it checks that the dossier wraps and scrolls instead of running off the panel.");
FString StressText(int32 Paras)
{
	FString S;
	for (int32 I = 0; I < Paras; ++I) { S += FString::Printf(TEXT("%s%d. %s"), I ? TEXT("\n\n") : TEXT(""), I + 1, GStressPara); }
	return S;
}

FString GunName(const FString& Id)
{
	if (Id == TEXT("p17")) { return TEXT("P17 pistol"); }
	if (Id == TEXT("ar15")) { return TEXT("AR-15 carbine"); }
	if (Id == TEXT("m700")) { return TEXT("M700 rifle"); }
	if (Id == TEXT("m82")) { return TEXT("M82 rifle"); }
	return Id;
}
}

// ─── suppression post-process ───────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignCameraMod::ModifyPostProcess(float DeltaTime, float& PostProcessBlendWeight, FPostProcessSettings& PP)
{
	const float S = CVarBRCampPP.GetValueOnGameThread() != 0 ? FMath::Clamp(Suppression01, 0.f, 1.f) : 0.f;
	PostProcessBlendWeight = S;
	if (S <= 0.001f) { return; }
	PP.bOverride_ColorSaturation = true;
	PP.ColorSaturation = FVector4(0.35f, 0.35f, 0.35f, 1.f);
	PP.bOverride_VignetteIntensity = true;
	PP.VignetteIntensity = 1.1f;
}

// ─── lifecycle ──────────────────────────────────────────────────────────────────────────────────────────────────────
UBRCampaignUi* UBRCampaignUi::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRCampaignUi>() : nullptr;
}

void UBRCampaignUi::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UBRCampaignSubsystem>();
	Collection.InitializeDependency<UBRCampaignDialogue>();
	FString Tmp;
	bDemoData = FParse::Param(FCommandLine::Get(), TEXT("BRMenuTest")) || FParse::Value(FCommandLine::Get(), TEXT("BRMenu="), Tmp);
	// the demo line player runs on the core ticker: menu screens pause the world
	DemoTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float Dt) { TickDemoLines(Dt); return true; }));
}

void UBRCampaignUi::Deinitialize()
{
	if (UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		S->OnMissionEnded.Remove(HEnded);
		S->OnMissionStarted.Remove(HStarted);
		S->OnJudgment.Remove(HJudg);
		S->OnPlayerHit.Remove(HHit);
	}
	bBound = false;
	FTSTicker::GetCoreTicker().RemoveTicker(DemoTicker);
	Super::Deinitialize();
}

void UBRCampaignUi::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	BindEvents();
}

void UBRCampaignUi::BindEvents()
{
	if (bBound) { return; }
	UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	if (!S) { return; }
	HEnded = S->OnMissionEnded.AddUObject(this, &UBRCampaignUi::OnMissionEnded);
	HStarted = S->OnMissionStarted.AddUObject(this, &UBRCampaignUi::OnMissionStarted);
	HJudg = S->OnJudgment.AddUObject(this, &UBRCampaignUi::OnJudgment);
	HHit = S->OnPlayerHit.AddUObject(this, &UBRCampaignUi::OnPlayerHit);
	bBound = true;
}

void UBRCampaignUi::LoadData() const
{
	using namespace BRCampUiData;
	if (bDataLoaded) { return; }
	bDataLoaded = true;
	CampJson = BRData::LoadJsonFile(CampDir() / TEXT("campaign.json"));
	if (TSharedPtr<FJsonObject> Cs = JObj(CampJson, TEXT("characters")))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& P : Cs->Values)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!P.Value.IsValid() || !P.Value->TryGetObject(O) || !O) { continue; }
			FChar C;
			C.Name = JStr(*O, TEXT("name"));
			C.Callsign = JStr(*O, TEXT("callsign"));
			C.Title = JStr(*O, TEXT("title"));
			C.Color = BRData::Color(*O, TEXT("color"), FLinearColor::White);
			Chars.Add(FName(*P.Key), C);
		}
	}
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(CampDir() / TEXT("dialogue*.json")), true, false);
	Files.Sort();
	Files.Remove(TEXT("dialogue.json"));
	Files.Insert(TEXT("dialogue.json"), 0);
	for (const FString& F : Files)
	{
		if (F.Equals(TEXT("dialogue_audio.json"), ESearchCase::IgnoreCase)) { continue; }
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(CampDir() / F);
		const TSharedPtr<FJsonObject> L = JObj(J, TEXT("lines"));
		if (!L.IsValid()) { continue; }
		for (const TPair<FString, TSharedPtr<FJsonValue>>& P : L->Values)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (P.Value.IsValid() && P.Value->TryGetObject(O) && O) { LineJson.Add(FName(*P.Key), *O); }
		}
	}
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI data: %d characters, %d lines (%d dialogue files)"), Chars.Num(), LineJson.Num(), Files.Num());
}

const UBRCampaignUi::FChar* UBRCampaignUi::Character(FName Id) const
{
	LoadData();
	return Chars.Find(Id);
}

FLinearColor UBRCampaignUi::SpeakerColor(const FBRSubtitle& S) const
{
	if (!S.Color.Equals(FLinearColor::White)) { return S.Color; }
	const FChar* C = Character(S.Speaker);
	return C ? C->Color : BRUI::Get().Accent;
}

FString UBRCampaignUi::ChannelTag(FBRSubtitle::EChannel C)
{
	switch (C)
	{
	case FBRSubtitle::EChannel::Radio: return TEXT("RADIO");
	case FBRSubtitle::EChannel::News: return TEXT("ANN");
	default: return FString();
	}
}

FText UBRCampaignUi::RulingText(EBRRuling R)
{
	switch (R)
	{
	case EBRRuling::Justified: return FText::FromString(TEXT("JUSTIFIED"));
	case EBRRuling::JustifiedLate: return FText::FromString(TEXT("JUSTIFIED, LATE"));
	case EBRRuling::Premature: return FText::FromString(TEXT("PREMATURE"));
	case EBRRuling::Surrendered: return FText::FromString(TEXT("SURRENDERED"));
	case EBRRuling::Excessive: return FText::FromString(TEXT("EXCESSIVE"));
	case EBRRuling::Civilian: return FText::FromString(TEXT("CIVILIAN"));
	case EBRRuling::Agent: return FText::FromString(TEXT("FRIENDLY AGENT"));
	case EBRRuling::Vip: return FText::FromString(TEXT("PROTECTEE"));
	}
	return FText::GetEmpty();
}

FLinearColor UBRCampaignUi::RulingColor(EBRRuling R)
{
	const BRUI::FTheme& Th = BRUI::Get();
	switch (R)
	{
	case EBRRuling::Justified: return Th.Good;
	case EBRRuling::JustifiedLate: return FMath::Lerp(Th.Good, Th.Accent, 0.45f);
	case EBRRuling::Excessive: return FLinearColor::FromSRGBColor(FColor(236, 140, 64));
	default: return Th.Danger;
	}
}

FLinearColor UBRCampaignUi::GradeColor(const FString& G)
{
	const BRUI::FTheme& Th = BRUI::Get();
	if (G == TEXT("S")) { return Th.Accent; }
	if (G == TEXT("A")) { return Th.Good; }
	if (G == TEXT("B")) { return FLinearColor::FromSRGBColor(FColor(127, 184, 255)); }
	if (G == TEXT("C")) { return FLinearColor::FromSRGBColor(FColor(214, 196, 120)); }
	if (G == TEXT("D")) { return Th.Danger; }
	return Th.Dim;
}

FText UBRCampaignUi::DifficultyName(EBRDifficulty D)
{
	switch (D)
	{
	case EBRDifficulty::Recruit: return FText::FromString(TEXT("Recruit"));
	case EBRDifficulty::Veteran: return FText::FromString(TEXT("Veteran"));
	default: return FText::FromString(TEXT("Agent"));
	}
}

FText UBRCampaignUi::DifficultyHelp(EBRDifficulty D)
{
	switch (D)
	{
	case EBRDifficulty::Recruit: return FText::FromString(TEXT("Generous threat timers and forgiving hostiles. Learn to read the cues."));
	case EBRDifficulty::Veteran: return FText::FromString(TEXT("Real-world action and reaction times. One hit can end it."));
	default: return FText::FromString(TEXT("Research-calibrated timings. The intended experience."));
	}
}

// ─── screens data ───────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRCampUiData
{
int32 GDemoProgress = 2;   // demo: completed missions (m1, m2)
FString GDemoEnding = TEXT("mandate");
}

FText UBRCampaignUi::Title() const
{
	using namespace BRCampUiData;
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	FText T = S ? S->GetCampaignTitle() : FText::GetEmpty();
	if (T.IsEmpty()) { LoadData(); T = Tx(JStr(CampJson, TEXT("title"))); }
	return T.IsEmpty() ? Tx(TEXT("MANDATE")) : T;
}

FText UBRCampaignUi::Tagline() const
{
	using namespace BRCampUiData;
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	FText T = S ? S->GetCampaignTagline() : FText::GetEmpty();
	if (T.IsEmpty()) { LoadData(); T = Tx(JStr(CampJson, TEXT("tagline"))); }
	return T;
}

void UBRCampaignUi::Chapters(TArray<FBRCampaignChapterInfo>& Out) const
{
	using namespace BRCampUiData;
	Out.Reset();
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this)) { S->GetChapters(Out); }
	if (Out.Num() > 0 || !bDemoData) { return; }
	LoadData();
	static const TCHAR* Grades[] = {TEXT("A"), TEXT("B"), TEXT("S"), TEXT("A"), TEXT("B"), TEXT("A")};
	static const int32 Scores[] = {1140, 760, 1310, 980, 690, 1020};
	for (int32 I = 0; I < static_cast<int32>(UE_ARRAY_COUNT(GDemoChapters)); ++I)
	{
		const FDemoChapter& D = GDemoChapters[I];
		FBRCampaignChapterInfo C;
		C.Id = FName(D.Id);
		C.Index = I + 1;
		C.Act = D.Act;
		C.ActTitle = Tx(GActTitles[FMath::Clamp(D.Act - 1, 0, 2)]);
		C.Title = Tx(D.Title);
		C.Subtitle = Tx(D.Sub);
		C.Date = Tx(D.Date);
		// a mission file from MISSIONS wins over the built-in demo text
		if (const TSharedPtr<FJsonObject> M = MissionFile(D.Id))
		{
			if (!JStr(M, TEXT("title")).IsEmpty()) { C.Title = Tx(JStr(M, TEXT("title"))); }
			if (!JStr(M, TEXT("subtitle")).IsEmpty()) { C.Subtitle = Tx(JStr(M, TEXT("subtitle"))); }
			if (!JStr(M, TEXT("date")).IsEmpty()) { C.Date = Tx(JStr(M, TEXT("date"))); }
		}
		C.bCompleted = I < GDemoProgress;
		C.bUnlocked = I <= GDemoProgress;
		C.BestGrade = C.bCompleted ? Grades[I] : TEXT("");
		C.BestScore = C.bCompleted ? Scores[I] : 0;
		Out.Add(C);
	}
}

FName UBRCampaignUi::ContinueMission() const
{
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		const FName N = S->GetContinueMission();
		if (!N.IsNone()) { return N; }
	}
	TArray<FBRCampaignChapterInfo> Ch;
	Chapters(Ch);
	for (const FBRCampaignChapterInfo& C : Ch) { if (C.bUnlocked && !C.bCompleted) { return C.Id; } }
	return Ch.Num() > 0 ? Ch.Last().Id : NAME_None;
}

bool UBRCampaignUi::HasProgress() const
{
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	if (S && S->HasProgress()) { return true; }
	TArray<FBRCampaignChapterInfo> Core;
	if (S) { S->GetChapters(Core); }
	return Core.Num() == 0 && bDemoData && BRCampUiData::GDemoProgress > 0;
}

FText UBRCampaignUi::MissionTitle(FName Id) const
{
	if (Id.IsNone()) { return FText::GetEmpty(); }
	TArray<FBRCampaignChapterInfo> Ch;
	Chapters(Ch);
	for (const FBRCampaignChapterInfo& C : Ch)
	{
		if (C.Id == Id) { return FText::FromString(FString::Printf(TEXT("%d  ·  %s"), C.Index, *C.Title.ToString())); }
	}
	return FText::FromString(Id.ToString());
}

bool UBRCampaignUi::Briefing(FName MissionId, FBRBriefingInfo& Out) const
{
	using namespace BRCampUiData;
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		if (S->GetBriefing(MissionId, Out)) { return true; }
	}
	if (MissionId == FName(TEXT("_stress")))
	{
		// overflow stress briefing: 10 facts, 4 intel cards, 9 objectives, a 4-line loadout, 6 long paragraphs
		Out = FBRBriefingInfo();
		Out.MissionId = MissionId;
		Out.Title = Tx(TEXT("Overflow Drill"));
		Out.Subtitle = Tx(TEXT("Stress briefing: every list longer than any mission's"));
		Out.Date = Tx(TEXT("9 days before the election"));
		Out.Location = Tx(TEXT("Ridgeline Federal Training Range, evidence shed and the far field"));
		Out.Summary = Tx(StressText(6));
		for (int32 I = 1; I <= 9; ++I) { Out.Objectives.Add(Tx(FString::Printf(TEXT("Objective %d: hold the line, report, and keep every shot justified (a long objective that wraps)"), I))); }
		for (int32 I = 1; I <= 10; ++I)
		{
			FBRHudLine L;
			L.Label = Tx(FString::Printf(TEXT("Fact %d"), I));
			L.Value = Tx(I % 3 == 0 ? FString(TEXT("A long value: WARDEN (SAC Reyes), Agent Hollis and two range staff on the line")) : FString::Printf(TEXT("Value %d"), I));
			Out.Facts.Add(L);
		}
		TArray<FBRCodexEntry> Cx;
		Codex(Cx);
		for (int32 I = 0; I < Cx.Num() && Out.Intel.Num() < 4; ++I)
		{
			FBRCodexEntry U = Cx[I];
			U.bUnlocked = true;
			if (U.Body.IsEmpty()) { U.Body = Tx(GStressPara); }
			Out.Intel.Add(U);
		}
		Out.LoadoutText = Tx(TEXT("AR-15 carbine, LPVO 1-6x, 5.56 mm M855 (issued)\nM700 rifle, 5-25x56 FFP mrad, .308 175 gr SMK, zeroed at 100 m\nP17 pistol, 9x19 mm JHP 147 gr (duty)\nSpare magazines: 4 + 3 + 2"));
		Out.bLoadoutLocked = true;
		return true;
	}
	if (!bDemoData || MissionId.IsNone()) { return false; }
	LoadData();
	const FDemoChapter* D = nullptr;
	for (const FDemoChapter& C : GDemoChapters) { if (MissionId == FName(C.Id)) { D = &C; } }
	if (!D) { return false; }
	Out = FBRBriefingInfo();
	Out.MissionId = MissionId;
	Out.Title = Tx(D->Title);
	Out.Subtitle = Tx(D->Sub);
	Out.Date = Tx(D->Date);
	Out.Location = Tx(D->Loc);
	Out.Summary = Tx(D->Summary);
	const FString Short = MissionId.ToString().Left(2);   // "m4"
	const TSharedPtr<FJsonObject> M = MissionFile(MissionId.ToString());
	const TSharedPtr<FJsonObject> B = JObj(M, TEXT("briefing"));
	if (M.IsValid())
	{
		if (!JStr(M, TEXT("title")).IsEmpty()) { Out.Title = Tx(JStr(M, TEXT("title"))); }
		if (!JStr(M, TEXT("subtitle")).IsEmpty()) { Out.Subtitle = Tx(JStr(M, TEXT("subtitle"))); }
		if (!JStr(M, TEXT("date")).IsEmpty()) { Out.Date = Tx(JStr(M, TEXT("date"))); }
		if (!JStr(M, TEXT("location")).IsEmpty()) { Out.Location = Tx(JStr(M, TEXT("location"))); }
	}
	if (B.IsValid() && !JStr(B, TEXT("summary")).IsEmpty()) { Out.Summary = Tx(JStr(B, TEXT("summary"))); }
	for (const FString& O : JStrings(B, TEXT("objectives"))) { Out.Objectives.Add(Tx(O)); }
	if (Out.Objectives.Num() == 0)
	{
		Out.Objectives = {Tx(TEXT("Protect Senator Varga")), Tx(TEXT("Identify the threat before you fire: every shot is ruled on")), Tx(TEXT("Use the verbal command on armed people who may comply"))};
	}
	if (const TArray<TSharedPtr<FJsonValue>>* Fa = JArr(B, TEXT("facts")))
	{
		for (const TSharedPtr<FJsonValue>& V : *Fa)
		{
			const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
			if (V.IsValid() && V->TryGetArray(P) && P && P->Num() >= 2)
			{
				FBRHudLine L;
				FString K, Vs;
				(*P)[0]->TryGetString(K);
				(*P)[1]->TryGetString(Vs);
				L.Label = Tx(K);
				L.Value = Tx(Vs);
				Out.Facts.Add(L);
			}
		}
	}
	if (Out.Facts.Num() == 0)
	{
		auto F = [&](const TCHAR* K, const TCHAR* V) { FBRHudLine L; L.Label = Tx(K); L.Value = Tx(V); Out.Facts.Add(L); };
		F(TEXT("Protectee"), TEXT("Sen. Elena Varga"));
		F(TEXT("Detail leader"), TEXT("SAC Dana Reyes (WARDEN ACTUAL)"));
		F(TEXT("Your callsign"), TEXT("WARDEN SIX"));
		F(TEXT("Rules of engagement"), TEXT("Deadly force only against a presented weapon"));
	}
	for (const FString& L : JStrings(B, TEXT("lines"))) { Out.Lines.Add(FName(*L)); }
	if (Out.Lines.Num() == 0)
	{
		TArray<FName> Keys;
		LineJson.GetKeys(Keys);
		Keys.Sort([](const FName& A, const FName& Bn) { return A.LexicalLess(Bn); });
		for (const FName& K : Keys) { if (K.ToString().Contains(FString::Printf(TEXT("_%s_brief"), *Short))) { Out.Lines.Add(K); } }
	}
	TArray<FString> Intel = JStrings(B, TEXT("intel"));
	if (Intel.Num() == 0) { Intel = {TEXT("varga"), TEXT("isd")}; }
	TArray<FBRCodexEntry> Cx;
	Codex(Cx);
	for (const FString& Id : Intel) { for (const FBRCodexEntry& E : Cx) { if (E.Id == FName(*Id)) { FBRCodexEntry U = E; U.bUnlocked = true; Out.Intel.Add(U); } } }
	FString Lo;
	if (const TSharedPtr<FJsonObject> LO = JObj(M, TEXT("loadout")))
	{
		if (const TArray<TSharedPtr<FJsonValue>>* Sl = JArr(LO, TEXT("slots")))
		{
			for (const TSharedPtr<FJsonValue>& V : *Sl)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (V.IsValid() && V->TryGetObject(O) && O) { Lo += (Lo.IsEmpty() ? TEXT("") : TEXT(",  ")) + GunName(JStr(*O, TEXT("gun"))); }
			}
		}
	}
	Out.LoadoutText = Tx(Lo.IsEmpty() ? (Short == TEXT("m3") || Short == TEXT("m4") ? TEXT("M700 rifle, 5-25x scope, .308 M118LR,  P17 pistol") : TEXT("P17 pistol, 9x19 mm JHP")) : Lo);
	Out.bLoadoutLocked = true;
	return true;
}

void UBRCampaignUi::Codex(TArray<FBRCodexEntry>& Out) const
{
	using namespace BRCampUiData;
	Out.Reset();
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this)) { S->GetCodex(Out); }
	if (Out.Num() > 0 || !bDemoData) { return; }
	LoadData();
	if (const TArray<TSharedPtr<FJsonValue>>* A = JArr(CampJson, TEXT("codex")))
	{
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!V.IsValid() || !V->TryGetObject(O) || !O) { continue; }
			FBRCodexEntry E;
			E.Id = FName(*JStr(*O, TEXT("id")));
			E.Title = Tx(JStr(*O, TEXT("title")));
			E.Category = Tx(JStr(*O, TEXT("category")));
			const FString U = JStr(*O, TEXT("unlock"));
			int32 MI = 99;
			for (int32 I = 0; I < static_cast<int32>(UE_ARRAY_COUNT(GDemoChapters)); ++I) { if (U == GDemoChapters[I].Id) { MI = I; } }
			E.bUnlocked = U == TEXT("start") || MI < GDemoProgress || (U.StartsWith(TEXT("flag:")) && GDemoProgress >= 2 && U.Contains(TEXT("m2_witness")));
			if (E.bUnlocked) { E.Body = Tx(JStr(*O, TEXT("body"))); }
			Out.Add(E);
		}
	}
}

bool UBRCampaignUi::Prologue(TArray<FName>& OutLines, FText& OutText) const
{
	using namespace BRCampUiData;
	OutLines.Reset();
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		if (S->GetPrologue(OutLines, OutText)) { return true; }
	}
	LoadData();
	const TSharedPtr<FJsonObject> P = JObj(CampJson, TEXT("prologue"));
	if (!P.IsValid()) { return false; }
	for (const FString& L : JStrings(P, TEXT("lines"))) { OutLines.Add(FName(*L)); }
	OutText = Tx(JStr(P, TEXT("text")));
	return !OutText.IsEmpty() || OutLines.Num() > 0;
}

bool UBRCampaignUi::Ending(FBREndingInfo& Out) const
{
	using namespace BRCampUiData;
	if (bStressEnding)
	{
		Out = FBREndingInfo();
		Out.Id = FName(TEXT("stress"));
		Out.Title = Tx(TEXT("OVERFLOW"));
		Out.Text = Tx(StressText(7));
		for (int32 I = 1; I <= 14; ++I) { FBRHudLine L; L.Label = Tx(FString::Printf(TEXT("Campaign stat %d"), I)); L.Value = Tx(FString::FromInt(I * 7)); Out.Stats.Add(L); }
		for (int32 I = 1; I <= 8; ++I) { FBRHudLine L; L.Label = Tx(FString::Printf(TEXT("Person %d"), I)); L.Value = Tx(TEXT("Two sentences of fate text that wrap inside the card. Then a second sentence so the card grows.")); Out.Fates.Add(L); }
		for (int32 I = 1; I <= 10; ++I) { FBRHudLine L; L.Label = Tx(FString::Printf(TEXT("Evidence piece %d"), I)); L.Value = Tx(I % 3 == 0 ? FString(TEXT("Lost: the piece was destroyed before it reached a judge.")) : (I % 3 == 1 ? FString(TEXT("Collected")) : FString(TEXT("Not found")))); Out.Evidence.Add(L); }
		return true;
	}
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		if (S->GetEnding(Out)) { return true; }
	}
	if (!bDemoData) { return false; }
	const UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(this);
	if (GDemoProgress < 6 && !(F && F->GetScreen() == EBRScreen::Ending)) { return false; }
	LoadData();
	const TArray<TSharedPtr<FJsonValue>>* A = JArr(CampJson, TEXT("endings"));
	if (!A) { return false; }
	for (const TSharedPtr<FJsonValue>& V : *A)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		if (!V.IsValid() || !V->TryGetObject(O) || !O || JStr(*O, TEXT("id")) != GDemoEnding) { continue; }
		Out = FBREndingInfo();
		Out.Id = FName(*GDemoEnding);
		Out.Title = Tx(JStr(*O, TEXT("title")));
		Out.Text = Tx(JStr(*O, TEXT("text")));
		for (const FString& L : JStrings(*O, TEXT("lines"))) { Out.Lines.Add(FName(*L)); }
		if (const TArray<TSharedPtr<FJsonValue>>* Fs = JArr(*O, TEXT("fates")))
		{
			for (const TSharedPtr<FJsonValue>& Fv : *Fs)
			{
				const TSharedPtr<FJsonObject>* Fo = nullptr;
				if (Fv.IsValid() && Fv->TryGetObject(Fo) && Fo) { FBRHudLine L; L.Label = Tx(JStr(*Fo, TEXT("name"))); L.Value = Tx(JStr(*Fo, TEXT("text"))); Out.Fates.Add(L); }
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Ev = JArr(CampJson, TEXT("evidence")))
		{
			int32 I = 0;
			for (const TSharedPtr<FJsonValue>& Evv : *Ev)
			{
				const TSharedPtr<FJsonObject>* Eo = nullptr;
				if (!Evv.IsValid() || !Evv->TryGetObject(Eo) || !Eo) { continue; }
				FBRHudLine L;
				L.Label = Tx(JStr(*Eo, TEXT("label")));
				const FString Lost = JStr(*Eo, TEXT("lost"));
				L.Value = Tx(I == 2 ? (TEXT("Lost: ") + Lost) : (I == 1 ? FString(TEXT("Collected")) : (I == 4 ? FString(TEXT("Not found")) : FString(TEXT("Collected")))));
				Out.Evidence.Add(L);
				++I;
			}
		}
		auto St = [&](const TCHAR* K, const TCHAR* Vv) { FBRHudLine L; L.Label = Tx(K); L.Value = Tx(Vv); Out.Stats.Add(L); };
		St(TEXT("Missions"), TEXT("6 / 6"));
		St(TEXT("Total score"), TEXT("5,900"));
		St(TEXT("Justified shots"), TEXT("23"));
		St(TEXT("Unjustified shots"), TEXT("0"));
		St(TEXT("Civilian hits"), TEXT("0"));
		St(TEXT("Verbal commands"), TEXT("17"));
		St(TEXT("Accuracy"), TEXT("71 %"));
		St(TEXT("Difficulty"), TEXT("Agent"));
		return true;
	}
	return false;
}

const FBRDebriefInfo& UBRCampaignUi::DemoDebrief(bool bSuccess) const
{
	using namespace BRCampUiData;
	if (!bDemoDebriefBuilt)
	{
		bDemoDebriefBuilt = true;
		LoadData();
		auto Ln = [](const TCHAR* A, const TCHAR* B, FLinearColor C = FLinearColor::White) { FBRHudLine L; L.Label = Tx(A); L.Value = Tx(B); L.Color = C; return L; };
		auto Ru = [](double T, const TCHAR* Who, EBRRuling R, int32 P, bool bThrough = false) { FBRJudgmentEvent E; E.MissionTimeS = T; E.ActorName = Tx(Who); E.Ruling = R; E.Points = P; E.bThrough = bThrough; return E; };
		const BRUI::FTheme& Th = BRUI::Get();
		DemoOk = FBRDebriefInfo();
		DemoOk.MissionId = FName(TEXT("m2_open_day"));
		DemoOk.Title = Tx(TEXT("Open Day"));
		DemoOk.bSuccess = true;
		DemoOk.Grade = TEXT("A");
		DemoOk.Score = 1020;
		DemoOk.bNewBest = true;
		DemoOk.Lines = {Ln(TEXT("Mission time"), TEXT("04:12")), Ln(TEXT("Shots / hits"), TEXT("3 / 2")), Ln(TEXT("Threats stopped"), TEXT("1 of 1")), Ln(TEXT("Verbal commands"), TEXT("2")),
		                Ln(TEXT("Witness"), TEXT("Alive, talking"), Th.Good), Ln(TEXT("Civilian hits"), TEXT("0"), Th.Good), Ln(TEXT("Rulings"), TEXT("+200 / −100")), Ln(TEXT("Objectives"), TEXT("3 of 3  +300"))};
		DemoOk.Rulings = {Ru(185.8, TEXT("Attacker, third row of the crowd"), EBRRuling::Justified, 100), Ru(186.1, TEXT("Attacker, third row of the crowd"), EBRRuling::Justified, 100),
		                  Ru(188.4, TEXT("Attacker, third row of the crowd (down)"), EBRRuling::Excessive, -100)};
		DemoOk.StoryText = Tx(TEXT("The man with the pistol in his waistband dropped it on your first command and knelt on the gravel. Everyone watched him. That was the point.\n\nThe second man drew from the third row with the Senator eleven metres away. Two rounds, no one else hit. Hollis had the package in the car before the echo came back off the berm.\n\nThe decoy is talking. A man with a Directorate lanyard paid him five hundred marks to wave a gun and run."));
		TArray<FBRCodexEntry> Cx;
		Codex(Cx);
		for (const FBRCodexEntry& E : Cx) { if (E.Id == FName(TEXT("morrow")) || E.Id == FName(TEXT("ev_witness"))) { FBRCodexEntry U = E; U.bUnlocked = true; DemoOk.Unlocked.Add(U); } }
		DemoOk.NextMission = FName(TEXT("m3_counterwatch"));
		DemoOk.NewsHeadline = Tx(TEXT("Agent stops gunman at Ridgeline open day; Senator unhurt"));
		DemoOk.NewsTicker = Tx(TEXT("VARGA: 'I WILL BE BACK ON THE ROPE LINE TOMORROW'   •   ISD PROMISES REVIEW OF CANDIDATE SECURITY   •   SECOND MAN DETAINED, RELEASED WITHOUT CHARGE"));
		TArray<FName> Keys;
		LineJson.GetKeys(Keys);
		Keys.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		for (const FName& K : Keys) { if (K.ToString().StartsWith(TEXT("anchor_m2"))) { DemoOk.NewsLines.Add(K); } }
		if (DemoOk.NewsLines.Num() == 0) { for (const FName& K : Keys) { if (K.ToString().StartsWith(TEXT("anchor_pro")) && DemoOk.NewsLines.Num() < 2) { DemoOk.NewsLines.Add(K); } } }
		for (const FName& K : Keys) { if (K.ToString().StartsWith(TEXT("reyes_m2_")) && DemoOk.VoiceLines.Num() < 1) { DemoOk.VoiceLines.Add(K); } }

		DemoFail = FBRDebriefInfo();
		DemoFail.MissionId = FName(TEXT("m4_lakeside"));
		DemoFail.Title = Tx(TEXT("Lakeside"));
		DemoFail.bSuccess = false;
		DemoFail.FailReason = Tx(TEXT("The protectee was hit. Package down."));
		DemoFail.Rulings = {Ru(48.2, TEXT("Photographer, far shore"), EBRRuling::Civilian, -250), Ru(61.7, TEXT("Rifleman, treeline"), EBRRuling::JustifiedLate, 50)};
	}
	return bSuccess ? DemoOk : DemoFail;
}

const FBRDebriefInfo& UBRCampaignUi::Debrief() const
{
	if (bHaveLast) { return Last; }
	if (const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		const FBRDebriefInfo& D = S->GetLastDebrief();
		if (!D.MissionId.IsNone() || !bDemoData) { return D; }
	}
	const UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(this);
	return DemoDebrief(!(F && F->GetScreen() == EBRScreen::MissionFailed));
}

EBRDifficulty UBRCampaignUi::Difficulty() const
{
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	TArray<FBRCampaignChapterInfo> Core;
	if (S) { S->GetChapters(Core); }
	if (S && (Core.Num() > 0 || !bDemoData)) { return S->GetDifficulty(); }
	return DemoDifficulty;
}

void UBRCampaignUi::SetDifficulty(EBRDifficulty D)
{
	DemoDifficulty = D;
	if (UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this)) { S->SetDifficulty(D); }
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI difficulty %s"), *DifficultyName(D).ToString());
}

// ─── mission control ────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRCampaignUi::BeginMission(FName MissionId)
{
	StopLines();
	UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	if (S && S->StartMission(MissionId))
	{
		bDemoMission = false;
		UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI begin %s (CORE)"), *MissionId.ToString());
		return true;
	}
	if (!bDemoData) { UE_LOG(LogBRCampUI, Warning, TEXT("BRCAMPUI begin %s: StartMission refused"), *MissionId.ToString()); return false; }
	// demo mission (CORE stub): the HUD layer runs on demo objectives / lines so the in-mission UI can be judged
	bDemoMission = true;
	Rulings.Reset();
	DemoMissionId = MissionId;
	DemoMissionT0 = BRCampUiData::NowS();
	MissionStartReal = DemoMissionT0;
	bHaveLast = false;
	PendingT = -1.f;
	DemoHealth01 = 1.f;
	DemoHitAge = 1.0e9f;
	DemoSuppression = 0.f;
	bDemoDown = false;
	LoadData();
	TArray<FName> Keys;
	LineJson.GetKeys(Keys);
	Keys.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
	const FString Tag = TEXT("_") + MissionId.ToString().Left(2) + TEXT("_");
	TArray<FName> L;
	for (const FName& K : Keys)
	{
		const FString Ks = K.ToString();
		if (Ks.Contains(Tag) && !Ks.Contains(TEXT("brief")) && !Ks.StartsWith(TEXT("anchor")) && L.Num() < 6) { L.Add(K); }
	}
	DemoQueue = L;
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI begin %s (DEMO mission: CORE did not start it), %d demo lines"), *MissionId.ToString(), L.Num());
	return true;
}

void UBRCampaignUi::RetryMission()
{
	if (bDemoMission) { BeginMission(DemoMissionId); return; }
	if (UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this))
	{
		bHaveLast = false;
		PendingT = -1.f;
		S->RetryMission();
	}
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI retry"));
}

void UBRCampaignUi::AbortMission()
{
	StopLines();
	PendingT = -1.f;
	if (bDemoMission) { bDemoMission = false; }
	else if (UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this)) { S->AbortMission(); }
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI abort"));
}

void UBRCampaignUi::NewCampaign()
{
	if (UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this)) { S->NewCampaign(); }
	BRCampUiData::GDemoProgress = 0;
	bHaveLast = false;
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI new campaign"));
}

bool UBRCampaignUi::IsCampaignActive() const
{
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	return (S && S->IsMissionActive()) || bDemoMission;
}

FName UBRCampaignUi::ActiveMission() const
{
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	if (S && S->IsMissionActive()) { return S->GetActiveMission(); }
	return bDemoMission ? DemoMissionId : NAME_None;
}

// ─── dialogue ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignUi::PlayLines(const TArray<FName>& Lines, bool bInterrupt)
{
	DemoQueue.Reset();
	DemoLine = NAME_None;
	bool bAny = false;
	if (UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this))
	{
		for (int32 I = 0; I < Lines.Num(); ++I) { bAny |= D->Play(Lines[I], bInterrupt && I == 0, true); }
	}
	if (!bAny && bDemoData)
	{
		LoadData();
		for (const FName& L : Lines) { if (LineJson.Contains(L)) { DemoQueue.Add(L); } }
	}
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI play %d line(s) %s"), Lines.Num(), bAny ? TEXT("(VOICE)") : (DemoQueue.Num() > 0 ? TEXT("(demo subtitles)") : TEXT("(nothing played)")));
}

void UBRCampaignUi::StopLines()
{
	if (UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this)) { D->StopAll(); }
	DemoQueue.Reset();
	DemoLine = NAME_None;
}

void UBRCampaignUi::SkipLine()
{
	if (UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this)) { D->Skip(); }
	if (!DemoLine.IsNone()) { DemoT = DemoDur; }
}

bool UBRCampaignUi::LinesBusy() const
{
	const UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this);
	return (D && D->IsBusy()) || !DemoLine.IsNone() || DemoQueue.Num() > 0;
}

FText UBRCampaignUi::LineText(FName Id) const
{
	if (const UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this))
	{
		const FText T = D->GetLineText(Id);
		if (!T.IsEmpty()) { return T; }
	}
	LoadData();
	const TSharedPtr<FJsonObject>* O = LineJson.Find(Id);
	return O ? FText::FromString(BRCampUiData::JStr(*O, TEXT("text"))) : FText::GetEmpty();
}

bool UBRCampaignUi::SubtitlesOn() const
{
	const UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(this);
	return !S || S->GetSettings().bSubtitles;
}

bool UBRCampaignUi::Subtitle(FBRSubtitle& Out) const
{
	if (const UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this))
	{
		if (D->GetSubtitle(Out))
		{
			if (Out.SpeakerName.IsEmpty()) { if (const FChar* C = Character(Out.Speaker)) { Out.SpeakerName = FText::FromString(C->Name); } }
			return true;
		}
	}
	if (DemoLine.IsNone()) { return false; }
	LoadData();
	const TSharedPtr<FJsonObject>* O = LineJson.Find(DemoLine);
	if (!O) { return false; }
	using namespace BRCampUiData;
	Out = FBRSubtitle();
	Out.LineId = DemoLine;
	Out.Speaker = FName(*JStr(*O, TEXT("speaker")));
	const FString Ch = JStr(*O, TEXT("channel"));
	Out.Channel = Ch == TEXT("radio") ? FBRSubtitle::EChannel::Radio : Ch == TEXT("news") ? FBRSubtitle::EChannel::News : Ch == TEXT("briefing") ? FBRSubtitle::EChannel::Briefing
	            : Ch == TEXT("player") ? FBRSubtitle::EChannel::Player : FBRSubtitle::EChannel::World;
	if (const FChar* C = Character(Out.Speaker))
	{
		Out.SpeakerName = Tx(C->Name);
		Out.Callsign = Out.Channel == FBRSubtitle::EChannel::Radio ? Tx(C->Callsign) : FText::GetEmpty();
		Out.Color = C->Color;
	}
	Out.Text = Tx(JStr(*O, TEXT("text")));
	Out.Progress = DemoDur > 0.f ? FMath::Clamp(DemoT / DemoDur, 0.f, 1.f) : 0.f;
	Out.Alpha = FMath::Clamp(FMath::Min(DemoT / 0.15f, (DemoDur - DemoT) / 0.2f), 0.f, 1.f);
	return true;
}

void UBRCampaignUi::TickDemoLines(float Dt)
{
	if (DemoLine.IsNone() && DemoQueue.Num() > 0)
	{
		DemoLine = DemoQueue[0];
		DemoQueue.RemoveAt(0);
		const int32 N = LineText(DemoLine).ToString().Len();
		DemoDur = FMath::Max(1.5f, 0.9f + 0.065f * N);
		DemoT = 0.f;
	}
	if (DemoLine.IsNone()) { return; }
	DemoT += Dt;
	if (DemoT >= DemoDur) { DemoLine = NAME_None; }
}

// ─── events ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignUi::OnMissionStarted(FName Id)
{
	bDemoMission = false;
	bHaveLast = false;
	PendingT = -1.f;
	Rulings.Reset();
	MissionStartReal = BRCampUiData::NowS();
	if (UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(this)) { if (SBRGameHud* H = F->GetHud()) { H->Judgments.Reset(); } }
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI mission started %s"), *Id.ToString());
}

void UBRCampaignUi::OnMissionEnded(const FBRDebriefInfo& D)
{
	Last = D;
	bHaveLast = true;
	bPendingSuccess = D.bSuccess;
	const UBRPlayerAgentComponent* P = UBRPlayerAgentComponent::Get(this);
	EndBanner = D.bSuccess ? TEXT("MISSION COMPLETE") : ((P && P->IsDown()) ? TEXT("AGENT DOWN") : TEXT("MISSION FAILED"));
	UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(this);
	const bool bNow = !F || !F->IsUiEnabled() || F->IsMenuOpen();
	PendingT = bNow ? 1000.f : 0.f;
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI mission ended %s success=%d grade=%s score=%d rulings=%d next=%s complete=%d reason='%s'"), *D.MissionId.ToString(), D.bSuccess, *D.Grade, D.Score,
	       D.Rulings.Num(), *D.NextMission.ToString(), D.bCampaignComplete, *D.FailReason.ToString());
}

void UBRCampaignUi::OnJudgment(const FBRJudgmentEvent& E)
{
	Rulings.Add(E);
	PushJudgment(E);
}

void UBRCampaignUi::Objectives(TArray<FBRObjective>& Out) const
{
	Out.Reset();
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	if (S && S->IsMissionActive()) { S->GetObjectives(Out); return; }
	if (!bDemoMission) { return; }
	auto Ob = [&Out](const TCHAR* T, FBRObjective::EState St, int32 Cnt = 0, int32 Pr = 0, bool bOpt = false)
	{
		FBRObjective O; O.Text = FText::FromString(T); O.State = St; O.Count = Cnt; O.Progress = Pr; O.bOptional = bOpt; Out.Add(O);
	};
	Ob(TEXT("Protect Senator Varga"), FBRObjective::EState::Active);
	Ob(TEXT("Watch the rope line from the end post"), FBRObjective::EState::Done);
	Ob(TEXT("Clear the people reaching into their jackets"), DemoObjStep > 0 ? FBRObjective::EState::Done : FBRObjective::EState::Active, 3, DemoObjStep > 0 ? 3 : 2);
	Ob(TEXT("Keep the man with the waistband gun alive"), FBRObjective::EState::Active, 0, 0, true);
	Ob(TEXT("Stay off the vehicles' route"), FBRObjective::EState::Failed);
}

void UBRCampaignUi::PushJudgment(const FBRJudgmentEvent& E)
{
	UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(this);
	SBRGameHud* H = F ? F->GetHud() : nullptr;
	FString Head;
	switch (E.Ruling)
	{
	case EBRRuling::Justified: Head = TEXT("JUSTIFIED"); break;
	case EBRRuling::JustifiedLate: Head = TEXT("JUSTIFIED  ·  LATE"); break;
	case EBRRuling::Premature: Head = TEXT("UNJUSTIFIED  —  NO WEAPON PRESENTED"); break;
	case EBRRuling::Surrendered: Head = TEXT("UNJUSTIFIED  —  SURRENDERED"); break;
	case EBRRuling::Excessive: Head = TEXT("EXCESSIVE  —  ALREADY DOWN"); break;
	case EBRRuling::Civilian: Head = TEXT("UNJUSTIFIED  —  CIVILIAN"); break;
	case EBRRuling::Agent: Head = TEXT("FRIENDLY FIRE  —  AGENT"); break;
	case EBRRuling::Vip: Head = TEXT("PROTECTEE HIT"); break;
	}
	FString Sub = E.ActorName.ToString();
	if (E.bThrough) { Sub += Sub.IsEmpty() ? TEXT("through another person") : TEXT("   ·   through"); }
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI judgment %s %d '%s'"), *Head, E.Points, *Sub);
	if (H) { H->AddJudgment(Head, BRCampUiData::PtsStr(E.Points), Sub, RulingColor(E.Ruling)); }
}

void UBRCampaignUi::OnPlayerHit(const FBRPlayerHit& Hit)
{
	LastHitFromEvt = Hit.FromWorld;
	LastHitEvtT = BRCampUiData::NowS();
}

// ─── per frame ──────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignUi::TickUi(float RealDt, UBRGameFlowSubsystem* Flow, SBRGameHud* Hud)
{
	BindEvents();
	DemoHitAge += RealDt;
	if (PendingT >= 0.f && Flow)
	{
		PendingT += RealDt;
		static float OkDelay = -1.f, FailDelay = -1.f;
		if (OkDelay < 0.f)
		{
			const TSharedPtr<FJsonObject> U = BRData::LoadJsonFile(BRData::Root() / TEXT("ui.json"));
			OkDelay = static_cast<float>(BRData::Num(U, TEXT("campaign.successDelayS"), 1.8));
			FailDelay = static_cast<float>(BRData::Num(U, TEXT("campaign.failDelayS"), 2.8));
		}
		if (PendingT >= (bPendingSuccess ? OkDelay : FailDelay))
		{
			PendingT = -1.f;
			bDemoMission = false;
			UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI -> %s"), bPendingSuccess ? TEXT("Debrief") : TEXT("MissionFailed"));
			if (Hud) { Hud->Toasts.Reset(); Hud->Judgments.Reset(); }   // the play-time toasts must not sit over the report's header
			Flow->Open(bPendingSuccess ? EBRScreen::Debrief : EBRScreen::MissionFailed);
		}
	}
	if (Hud) { FeedHud(RealDt, Flow, Hud); }
}

void UBRCampaignUi::FeedHud(float RealDt, UBRGameFlowSubsystem* Flow, SBRGameHud* Hud)
{
	SBRGameHud::FCampaignHud& C = Hud->Camp;
	const bool bMenu = Flow && Flow->IsMenuOpen();
	const bool bActive = !bMenu && (IsCampaignActive() || PendingT >= 0.f);
	C.bActive = bActive;
	if (!bActive)
	{
		C.bSub = false;
		C.EndFade = 0.f;
		UpdateCameraMod(0.f);
		return;
	}
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	const bool bCore = S && S->IsMissionActive();
	const double Now = BRCampUiData::NowS();
	const UBRModeSubsystem* Ms = UBRModeSubsystem::Get(this);
	C.bModeLines = Ms && Ms->GetActiveMode() == FName(TEXT("campaign"));
	if (bCore)
	{
		C.Title = S->GetMissionTitle().ToString();
		C.ClockS = S->GetMissionTimeS();
		TArray<FBRObjective> Os;
		S->GetObjectives(Os);
		C.Objectives.Reset();
		for (const FBRObjective& O : Os)
		{
			SBRGameHud::FCampObjective H;
			H.Text = O.Text.ToString() + (O.bOptional ? TEXT("  (optional)") : TEXT(""));
			H.State = static_cast<uint8>(O.State);
			H.Count = O.Count;
			H.Progress = O.Progress;
			H.bOptional = O.bOptional;
			C.Objectives.Add(H);
		}
		FText Lab;
		C.bTimer = S->GetTimer(Lab, C.TimerS);
		C.TimerLabel = Lab.ToString();
	}
	else if (bDemoMission)
	{
		TArray<FBRCampaignChapterInfo> Ch;
		Chapters(Ch);
		C.Title = DemoMissionId.ToString();
		for (const FBRCampaignChapterInfo& X : Ch) { if (X.Id == DemoMissionId) { C.Title = X.Title.ToString(); } }
		C.ClockS = static_cast<float>(Now - DemoMissionT0);
		TArray<FBRObjective> Os;
		Objectives(Os);
		C.Objectives.Reset();
		for (const FBRObjective& O : Os)
		{
			SBRGameHud::FCampObjective H;
			H.Text = O.Text.ToString() + (O.bOptional ? TEXT("  (optional)") : TEXT(""));
			H.State = static_cast<uint8>(O.State);
			H.Count = O.Count;
			H.Progress = O.Progress;
			H.bOptional = O.bOptional;
			C.Objectives.Add(H);
		}
		C.bTimer = bDemoTimer;
		C.TimerLabel = TEXT("Sniper settling");
		C.TimerS = FMath::Max(0.f, 40.f - FMath::Fmod(static_cast<float>(Now - DemoMissionT0), 40.f));
	}
	// subtitles
	FBRSubtitle Sb;
	C.bSub = SubtitlesOn() && Subtitle(Sb) && !Sb.Text.IsEmpty();
	if (C.bSub)
	{
		C.SubTag = ChannelTag(Sb.Channel);
		C.SubName = Sb.Channel == FBRSubtitle::EChannel::Player ? FString(TEXT("You")) : Sb.SpeakerName.ToString();
		C.SubText = Sb.Text.ToString();
		C.SubColor = SpeakerColor(Sb);
		C.SubAlpha = Sb.Alpha;
	}
	// vitals (HOSTILE's player agent), demo overrides
	const UBRPlayerAgentComponent* P = UBRPlayerAgentComponent::Get(this);
	C.Health01 = 1.f;
	C.HitAge = 1.0e9f;
	C.Suppression01 = 0.f;
	C.bDown = false;
	if (P)
	{
		C.Health01 = P->GetHealth01();
		C.HitAge = P->GetLastHitAge();
		C.Suppression01 = P->GetSuppression01();
		C.bDown = P->IsDown() && P->IsCombatEnabled();
		FVector From = P->GetLastHitFrom();
		if (Now - LastHitEvtT < 2.0 && C.HitAge > 1.0e8f) { C.HitAge = static_cast<float>(Now - LastHitEvtT); From = LastHitFromEvt; }
		if (C.HitAge < 3.f)
		{
			const APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
			if (PC && PC->PlayerCameraManager)
			{
				const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
				const float CamYaw = PC->PlayerCameraManager->GetCameraRotation().Yaw;
				const FVector Dir = From - Cam;
				C.HitYawDeg = FRotator::NormalizeAxis(FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X)) - CamYaw);
			}
		}
		if (P->GetLastCommandTime() > -1.0e8) { bCommandUsed = true; }
	}
	if (bDemoMission || DemoHitAge < 5.f || DemoSuppression > 0.f || bDemoDown || DemoHealth01 < 1.f)
	{
		C.Health01 = FMath::Min(C.Health01, DemoHealth01);
		if (DemoHitAge < C.HitAge) { C.HitAge = DemoHitAge; C.HitYawDeg = DemoHitYaw; }
		C.Suppression01 = FMath::Max(C.Suppression01, DemoSuppression);
		C.bDown = C.bDown || bDemoDown;
	}
	// first-time verbal-command hint (until the player has used it once this session)
	{
		static TArray<FString> HintMissions;
		static bool bHintCfg = false;
		if (!bHintCfg)
		{
			bHintCfg = true;
			const TSharedPtr<FJsonObject> U = BRData::LoadJsonFile(BRData::Root() / TEXT("ui.json"));
			HintMissions = BRCampUiData::JStrings(BRCampUiData::JObj(U, TEXT("campaign")), TEXT("commandHintMissions"));
		}
		const FName Act = ActiveMission();
		const bool bRelevant = (P && P->IsCombatEnabled()) || HintMissions.Contains(Act.ToString()) || bDemoHint;
		C.bHint = bRelevant && (bDemoHint || (!bCommandUsed && Now - MissionStartReal < 45.0));
		C.HintKeys = TEXT("MMB / Y");
		C.HintText = TEXT("Verbal command");
	}
	// mission end banner
	C.bEndFail = PendingT >= 0.f && !bPendingSuccess;
	C.EndFade = PendingT >= 0.f ? FMath::Clamp(PendingT / 0.7f, 0.f, 1.f) : 0.f;
	C.EndTitle = PendingT >= 0.f ? EndBanner : FString();
	C.EndSub = PendingT >= 0.f ? (bPendingSuccess ? Last.Title.ToString() : Last.FailReason.ToString()) : FString();
	{
		FString A = C.EndSub, B = C.EndTitle;
		A.TrimCharInline(TEXT('.'), nullptr);
		if (A.Equals(B, ESearchCase::IgnoreCase)) { C.EndSub.Reset(); }   // "AGENT DOWN" over "Agent down."
	}
	UpdateCameraMod(C.Suppression01);
}

void UBRCampaignUi::UpdateCameraMod(float Suppression)
{
	if (Suppression <= 0.f && !CamMod.IsValid()) { return; }
	if (!CamMod.IsValid())
	{
		APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
		if (!PC || !PC->PlayerCameraManager) { return; }
		CamMod = Cast<UBRCampaignCameraMod>(PC->PlayerCameraManager->AddNewCameraModifier(UBRCampaignCameraMod::StaticClass()));
	}
	if (CamMod.IsValid()) { CamMod->Suppression01 = Suppression; }
}

FString UBRCampaignUi::StatusLine() const
{
	const UBRCampaignSubsystem* S = UBRCampaignSubsystem::Get(this);
	return FString::Printf(TEXT("active=%d core=%d demoMission=%d mission=%s demoData=%d progress=%d pending=%.2f haveLast=%d lines=%d sub=%d root=%d"), IsCampaignActive(), S && S->IsMissionActive(),
	                       bDemoMission, *ActiveMission().ToString(), bDemoData, HasProgress(), PendingT, bHaveLast, LinesBusy(), [this]() { FBRSubtitle X; return Subtitle(X); }(), bCampaignRoot);
}

// ─── demo states (br.ui.camp.Demo) ──────────────────────────────────────────────────────────────────────────────────
void UBRCampaignUi::Demo(const TArray<FString>& A)
{
	using namespace BRCampUiData;
	UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(this);
	const FString W = A.Num() > 0 ? A[0].ToLower() : FString(TEXT("hud"));
	const float V = A.Num() > 1 ? FCString::Atof(*A[1]) : 1.f;
	if (W == TEXT("mission") || W == TEXT("hud"))
	{
		BeginMission(A.Num() > 1 ? FName(*A[1]) : FName(TEXT("m2_open_day")));
		if (F) { F->CloseMenu(); }
	}
	else if (W == TEXT("timer")) { bDemoTimer = V != 0.f; }
	else if (W == TEXT("hint")) { bDemoHint = V != 0.f; }
	else if (W == TEXT("obj")) { ++DemoObjStep; }
	else if (W == TEXT("stress"))
	{
		const FString What = A.Num() > 1 ? A[1].ToLower() : FString(TEXT("briefing"));
		if (What == TEXT("debrief"))
		{
			FBRDebriefInfo D = DemoDebrief(true);
			D.Title = FText::FromString(TEXT("Overflow Drill"));
			D.StoryText = FText::FromString(StressText(6));
			D.Lines.Reset();
			for (int32 I = 1; I <= 16; ++I) { FBRHudLine L; L.Label = FText::FromString(FString::Printf(TEXT("Breakdown line %d"), I)); L.Value = FText::FromString(FString::FromInt(I * 10)); D.Lines.Add(L); }
			D.Rulings.Reset();
			for (int32 I = 0; I < 22; ++I)
			{
				FBRJudgmentEvent E;
				E.MissionTimeS = 30.0 + I * 7.3;
				E.ActorName = FText::FromString(FString::Printf(TEXT("Person %d, with a long description of where they stood"), I + 1));
				E.Ruling = static_cast<EBRRuling>(I % 8);
				E.Points = (I % 8) < 2 ? 100 : -150;
				D.Rulings.Add(E);
			}
			TArray<FBRCodexEntry> Cx;
			Codex(Cx);
			D.Unlocked.Reset();
			for (int32 I = 0; I < Cx.Num() && D.Unlocked.Num() < 8; ++I) { FBRCodexEntry U = Cx[I]; U.bUnlocked = true; D.Unlocked.Add(U); }
			Last = D;
			bHaveLast = true;
			if (F) { F->Open(EBRScreen::Debrief); }
		}
		else if (What == TEXT("ending")) { bStressEnding = true; if (F) { F->Open(EBRScreen::Ending); } }
		else { BriefingMission = FName(TEXT("_stress")); if (F) { F->Open(EBRScreen::Briefing); } }
	}
	else if (W == TEXT("judge"))
	{
		auto E = [](EBRRuling R, int32 P, const TCHAR* Who) { FBRJudgmentEvent X; X.Ruling = R; X.Points = P; X.ActorName = FText::FromString(Who); return X; };
		OnJudgment(E(EBRRuling::Justified, 100, TEXT("Attacker, third row of the crowd")));
		OnJudgment(E(EBRRuling::Civilian, -250, TEXT("Woman with a camera, rope line")));
		OnJudgment(E(EBRRuling::Surrendered, -300, TEXT("Kneeling man, back of the crowd")));
	}
	else if (W == TEXT("hit")) { DemoHitAge = 0.f; DemoHitYaw = A.Num() > 1 ? V : 60.f; DemoHealth01 = A.Num() > 2 ? FCString::Atof(*A[2]) : 0.55f; }
	else if (W == TEXT("suppress")) { DemoSuppression = FMath::Clamp(V, 0.f, 1.f); }
	else if (W == TEXT("down")) { bDemoDown = V != 0.f; }
	else if (W == TEXT("debrief") || W == TEXT("fail"))
	{
		Last = DemoDebrief(W == TEXT("debrief"));
		bHaveLast = true;
		if (F) { F->Open(W == TEXT("debrief") ? EBRScreen::Debrief : EBRScreen::MissionFailed); }
	}
	else if (W == TEXT("end"))   // the whole hand-off: banner over the HUD, then the screen
	{
		const bool bOk = !(A.Num() > 1 && A[1].ToLower() == TEXT("fail"));
		if (!bDemoMission) { BeginMission(FName(bOk ? TEXT("m2_open_day") : TEXT("m4_lakeside"))); if (F) { F->CloseMenu(); } }
		OnMissionEnded(DemoDebrief(bOk));
	}
	else if (W == TEXT("ending")) { GDemoProgress = 6; if (A.Num() > 1) { GDemoEnding = A[1]; } if (F) { F->Open(EBRScreen::Ending); } }
	else if (W == TEXT("new")) { GDemoProgress = 0; bPrologueShown = false; }
	else if (W == TEXT("progress")) { GDemoProgress = FMath::Clamp(static_cast<int32>(V), 0, 6); }
	else if (W == TEXT("say"))
	{
		TArray<FName> L;
		for (int32 I = 1; I < A.Num(); ++I) { L.Add(FName(*A[I])); }
		PlayLines(L, true);
	}
	else if (W == TEXT("clear"))
	{
		bDemoMission = false; bDemoTimer = false; bDemoHint = false; DemoObjStep = 0; bStressEnding = false; DemoSuppression = 0.f; bDemoDown = false; DemoHealth01 = 1.f; DemoHitAge = 1.0e9f; PendingT = -1.f;
		StopLines();
	}
	UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI demo %s -> %s"), *W, *StatusLine());
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRCampUiCmd
{
FAutoConsoleCommandWithWorldAndArgs GDemo(TEXT("br.ui.camp.Demo"),
	TEXT("br.ui.camp.Demo <mission [id]|hud|timer 0/1|hint 0/1|obj|stress briefing/debrief/ending|judge|hit [yawDeg] [health01]|suppress 0..1|down 0/1|debrief|fail|end [ok|fail]|ending [id]|new|progress N|say <ids..>|clear>: campaign UI demo states (-BRMenuTest)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { if (UBRCampaignUi* C = UBRCampaignUi::Get(W)) { C->Demo(A); } }));
FAutoConsoleCommandWithWorldAndArgs GStatus(TEXT("br.ui.camp.Status"), TEXT("Logs the campaign UI state"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRCampaignUi* C = UBRCampaignUi::Get(W))
		{
			const UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(W);
			UE_LOG(LogBRCampUI, Display, TEXT("BRCAMPUI status %s | flow %s"), *C->StatusLine(), F ? *F->DebugState() : TEXT("-"));
		}
	}));
// REAL input through Slate (the same path as the keyboard: input pre-processors -> FBRMenuInput -> the menu)
FAutoConsoleCommandWithWorldAndArgs GPress(TEXT("br.ui.Press"), TEXT("br.ui.Press <Key>: a real Slate key down + up (through the input pre-processors, like the keyboard)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 1 || !FSlateApplication::IsInitialized()) { return; }
		const FKey K(*A[0]);
		if (!K.IsValid()) { UE_LOG(LogBRCampUI, Warning, TEXT("br.ui.Press: unknown key %s"), *A[0]); return; }
		const FString Key = A[0];
		// next frame: the console that ran this command must not see the event
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([K, Key, WW = TWeakObjectPtr<UWorld>(W)](float)
		{
			FSlateApplication& S = FSlateApplication::Get();
			const FKeyEvent Down(K, FModifierKeysState(), 0, false, 0, 0);
			const bool bH = S.ProcessKeyDownEvent(Down);
			const FKeyEvent Up(K, FModifierKeysState(), 0, false, 0, 0);
			S.ProcessKeyUpEvent(Up);
			const UBRGameFlowSubsystem* F = WW.IsValid() ? UBRGameFlowSubsystem::Get(WW.Get()) : nullptr;
			UE_LOG(LogBRCampUI, Display, TEXT("BRUI press %s handled=%d -> %s"), *Key, bH, F ? *F->DebugState() : TEXT("-"));
			return false;
		}), 0.f);
	}));
// REAL mouse wheel through Slate at a point of the game viewport (fractions 0..1); delta < 0 scrolls down (W13 UI overflow tests)
FAutoConsoleCommandWithWorldAndArgs GWheel(TEXT("br.ui.Wheel"), TEXT("br.ui.Wheel <fx> <fy> <delta>: a real Slate mouse move + wheel at (fx, fy) of the game viewport; delta < 0 = down"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 3 || !FSlateApplication::IsInitialized() || !GEngine || !GEngine->GameViewport) { return; }
		const float Fx = FCString::Atof(*A[0]), Fy = FCString::Atof(*A[1]), Dl = FCString::Atof(*A[2]);
		TWeakObjectPtr<UWorld> WW = W;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Fx, Fy, Dl, WW](float)
		{
			const TSharedPtr<SViewport> Vp = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetGameViewportWidget() : nullptr;
			if (!Vp.IsValid()) { return false; }
			const FGeometry G = Vp->GetCachedGeometry();
			const FVector2D P = FVector2D(G.LocalToAbsolute(FVector2f(G.GetLocalSize().X * Fx, G.GetLocalSize().Y * Fy)));
			FSlateApplication& S = FSlateApplication::Get();
			const TSet<FKey> None;
			S.ProcessMouseMoveEvent(FPointerEvent(0, P, P, None, FKey(), 0.f, FModifierKeysState()));
			const bool bH = S.ProcessMouseWheelOrGestureEvent(FPointerEvent(0, P, P, None, EKeys::MouseWheelAxis, Dl, FModifierKeysState()), nullptr);
			UE_LOG(LogBRCampUI, Display, TEXT("BRUI wheel %.2f,%.2f (%.0f,%.0f) delta %.1f handled=%d"), Fx, Fy, P.X, P.Y, Dl, bH);
			return false;
		}), 0.f);
	}));
FAutoConsoleCommandWithWorldAndArgs GClickText(TEXT("br.ui.ClickText"), TEXT("br.ui.ClickText <label substring>: a real mouse move + left click (Slate) at the centre of the menu row whose text contains it"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRGameFlowSubsystem* F = UBRGameFlowSubsystem::Get(W);
		if (A.Num() < 1 || !F || !F->GetMenu() || !FSlateApplication::IsInitialized()) { return; }
		const FString Sub = FString::Join(A, TEXT(" "));
		if (!F->IsMenuOpen()) { UE_LOG(LogBRCampUI, Warning, TEXT("BRUI click '%s': no menu is open"), *Sub); return; }
		TSharedPtr<SBRRow> Row = F->GetMenu()->FindRow(Sub);
		if (!Row.IsValid()) { UE_LOG(LogBRCampUI, Warning, TEXT("BRUI click '%s': no such row"), *Sub); return; }
		TWeakPtr<SBRRow> WRow = Row;
		TWeakObjectPtr<UWorld> WW = W;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WRow, Sub, WW](float)
		{
			TSharedPtr<SBRRow> R = WRow.Pin();
			if (!R.IsValid()) { return false; }
			const FGeometry G = R->GetCachedGeometry();
			const FVector2D P = FVector2D(G.LocalToAbsolute(G.GetLocalSize() * 0.5f));
			FSlateApplication& S = FSlateApplication::Get();
			const TSet<FKey> None;
			TSet<FKey> Pressed;
			Pressed.Add(EKeys::LeftMouseButton);
			const FPointerEvent Move(0, P, P, None, FKey(), 0.f, FModifierKeysState());
			S.ProcessMouseMoveEvent(Move);
			const FPointerEvent Down(0, P, P, Pressed, EKeys::LeftMouseButton, 0.f, FModifierKeysState());
			const bool bD = S.ProcessMouseButtonDownEvent(nullptr, Down);
			const FPointerEvent Up(0, P, P, None, EKeys::LeftMouseButton, 0.f, FModifierKeysState());
			const bool bU = S.ProcessMouseButtonUpEvent(Up);
			bool bDirect = false;
			if (!bD && WRow.IsValid())
			{
				// no window under the point (an off-screen render): deliver the same events to the row (its own mouse handlers)
				bDirect = true;
				R->OnMouseButtonDown(G, Down);
				R->OnMouseButtonUp(G, Up);
			}
			const UBRGameFlowSubsystem* F2 = WW.IsValid() ? UBRGameFlowSubsystem::Get(WW.Get()) : nullptr;
			UE_LOG(LogBRCampUI, Display, TEXT("BRUI click '%s' at %.0f,%.0f slate=%d/%d direct=%d -> %s"), *Sub, P.X, P.Y, bD, bU, bDirect, F2 ? *F2->DebugState() : TEXT("-"));
			return false;
		}), 0.f);
	}));
}
