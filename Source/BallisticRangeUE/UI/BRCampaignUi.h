// BRCampaignUi.h -- W13 UI (2026-12-05): the UI side of the MANDATE campaign. NOT a contract header (UI/** is the UI area).
//  - UBRCampaignUi (world subsystem): the glue between UBRCampaignSubsystem (CORE) / UBRCampaignDialogue (VOICE) /
//    UBRPlayerAgentComponent (HOSTILE) and the Slate menu + HUD: mission end -> Debrief / MissionFailed / Ending, judgment
//    toasts, the per-frame campaign HUD feed, 2D line playback for the menu screens, and DEMO data (-BRMenuTest or
//    -BRMenu=<screen>) while CORE / VOICE are still stubs, so every screen can be rendered and judged early.
//  - UBRCampaignCameraMod: the suppression post-process (desaturation + vignette), weight 0 outside campaign missions.
// Rollback: br.ui.camp.Hud 0 (old mode panel, no campaign HUD layer), br.ui.camp.PP 0 (no suppression post-process).
#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraModifier.h"
#include "Containers/Ticker.h"
#include "Campaign/BRCampaignTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRCampaignUi.generated.h"

class UBRGameFlowSubsystem;
class SBRGameHud;
class FJsonObject;

UCLASS()
class BALLISTICRANGEUE_API UBRCampaignCameraMod : public UCameraModifier
{
	GENERATED_BODY()
public:
	float Suppression01 = 0.f;
	virtual void ModifyPostProcess(float DeltaTime, float& PostProcessBlendWeight, FPostProcessSettings& PostProcessSettings) override;
};

UCLASS()
class BALLISTICRANGEUE_API UBRCampaignUi : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UBRCampaignUi* Get(const UObject* WorldContext);
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** Called by UBRGameFlowSubsystem::Tick (real delta) while the UI is enabled. */
	void TickUi(float RealDt, UBRGameFlowSubsystem* Flow, SBRGameHud* Hud);

	// ── state ─────────────────────────────────────────────────────────────────────────────────────────────────────────
	/** A campaign mission is running (CORE), or the demo mission (-BRMenuTest "Begin" while CORE is a stub). */
	bool IsCampaignActive() const;
	/** Demo data allowed (-BRMenuTest or -BRMenu=<screen>): used only where CORE / VOICE return nothing. */
	bool DemoAllowed() const { return bDemoData; }
	bool IsDemoMission() const { return bDemoMission; }
	/** A mission ended and the banner runs before the Debrief / MissionFailed screen opens. */
	bool IsEndPending() const { return PendingT >= 0.f; }

	// ── screens data (CORE, demo fallback) ───────────────────────────────────────────────────────────────────────────
	FText Title() const;
	FText Tagline() const;
	void Chapters(TArray<FBRCampaignChapterInfo>& Out) const;
	bool Briefing(FName MissionId, FBRBriefingInfo& Out) const;
	FName ContinueMission() const;
	bool HasProgress() const;
	void Codex(TArray<FBRCodexEntry>& Out) const;
	bool Prologue(TArray<FName>& OutLines, FText& OutText) const;
	bool Ending(FBREndingInfo& Out) const;
	/** The debrief the Debrief / MissionFailed screens show (the last OnMissionEnded, else CORE's, else demo). */
	const FBRDebriefInfo& Debrief() const;
	EBRDifficulty Difficulty() const;
	void SetDifficulty(EBRDifficulty D);
	static FText DifficultyName(EBRDifficulty D);
	static FText DifficultyHelp(EBRDifficulty D);
	/** Briefing "Begin": CORE StartMission (or the demo mission). true = the menu may close. */
	bool BeginMission(FName MissionId);
	void RetryMission();
	void AbortMission();
	void NewCampaign();
	FName ActiveMission() const;
	FText MissionTitle(FName MissionId) const;

	// ── dialogue on menu screens (2D) ────────────────────────────────────────────────────────────────────────────────
	/** Plays lines 2D (UBRCampaignDialogue::Play(id, first && bInterrupt, true)); the demo player stands in while VOICE is a stub. */
	void PlayLines(const TArray<FName>& Lines, bool bInterrupt = true);
	void StopLines();
	void SkipLine();
	bool LinesBusy() const;
	/** The current subtitle (VOICE, else the demo player); false = nothing. Ignores the Subtitles setting. */
	bool Subtitle(FBRSubtitle& Out) const;
	bool SubtitlesOn() const;
	FText LineText(FName Id) const;

	struct FChar
	{
		FString Name;
		FString Callsign;
		FString Title;
		FLinearColor Color = FLinearColor::White;
	};
	/** campaign.json "characters" (read-only, for colours and names). */
	const FChar* Character(FName Id) const;
	FLinearColor SpeakerColor(const FBRSubtitle& S) const;
	/** "RADIO" / "ANN" / "" for a channel. */
	static FString ChannelTag(FBRSubtitle::EChannel C);
	static FText RulingText(EBRRuling R);
	static FLinearColor RulingColor(EBRRuling R);
	static FLinearColor GradeColor(const FString& Grade);

	// ── UI navigation state (owned by the menu screens) ──────────────────────────────────────────────────────────────
	FName BriefingMission;          // the mission the Briefing screen shows
	FName CodexFocus;               // the Codex screen opens on this entry
	bool bPrologueShown = false;    // the prologue played once this session (it only plays while there is no progress)
	bool bCampaignRoot = false;     // the Campaign screen was opened with Open() (Esc -> main menu instead of Back)
	bool bEndingFromDebrief = false;

	/** The running mission's objectives (CORE, demo objectives for the demo mission). */
	void Objectives(TArray<FBRObjective>& Out) const;
	/** Rulings of the running mission so far (collected from OnJudgment; reset at each mission start). */
	const TArray<FBRJudgmentEvent>& MissionRulings() const { return Rulings; }

	/** br.ui.camp.Demo <what>: demo HUD / screen states (see .cpp). */
	void Demo(const TArray<FString>& Args);
	FString StatusLine() const;

private:
	void OnMissionEnded(const FBRDebriefInfo& D);
	void OnMissionStarted(FName Id);
	void OnJudgment(const FBRJudgmentEvent& E);
	void OnPlayerHit(const FBRPlayerHit& H);
	void BindEvents();
	void LoadData() const;
	void FeedHud(float RealDt, UBRGameFlowSubsystem* Flow, SBRGameHud* Hud);
	void TickDemoLines(float RealDt);
	void UpdateCameraMod(float Suppression);
	void PushJudgment(const FBRJudgmentEvent& E);
	const FBRDebriefInfo& DemoDebrief(bool bSuccess) const;

	// demo dialogue player (VOICE stub)
	TArray<FName> DemoQueue;
	FName DemoLine;
	float DemoT = 0.f;
	float DemoDur = 0.f;

	// mission end hand-off
	FBRDebriefInfo Last;
	bool bHaveLast = false;
	float PendingT = -1.f;
	bool bPendingSuccess = false;
	FString EndBanner;

	// HUD extras
	TArray<FBRJudgmentEvent> Rulings;
	FVector LastHitFromEvt = FVector::ZeroVector;
	double LastHitEvtT = -1.0e9;
	bool bCommandUsed = false;
	double MissionStartReal = 0.0;
	FName LastMissionSeen;

	// demo HUD state (br.ui.camp.Demo)
	bool bDemoData = false;
	bool bDemoMission = false;
	FName DemoMissionId;
	double DemoMissionT0 = 0.0;
	float DemoHealth01 = 1.f;
	float DemoHitAge = 1.0e9f;
	float DemoHitYaw = 0.f;
	float DemoSuppression = 0.f;
	bool bDemoDown = false;
	bool bDemoTimer = false;
	bool bDemoHint = false;
	int32 DemoObjStep = 0;
	bool bStressEnding = false;   // br.ui.camp.Demo stress ending: the Ending screen shows the overflow stress data
	EBRDifficulty DemoDifficulty = EBRDifficulty::Agent;

	FDelegateHandle HEnded, HStarted, HJudg, HHit;
	FTSTicker::FDelegateHandle DemoTicker;
	bool bBound = false;
	TWeakObjectPtr<UBRCampaignCameraMod> CamMod;

	// read-only data (campaign.json, dialogue*.json, missions/*.json): loaded lazily for colours, names and demo screens
	mutable bool bDataLoaded = false;
	mutable TMap<FName, FChar> Chars;
	mutable TMap<FName, TSharedPtr<FJsonObject>> LineJson;
	mutable TSharedPtr<FJsonObject> CampJson;
	mutable FBRDebriefInfo DemoOk, DemoFail;
	mutable bool bDemoDebriefBuilt = false;
};
