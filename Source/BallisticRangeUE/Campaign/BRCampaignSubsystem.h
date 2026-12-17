// BRCampaignSubsystem.h — LEAD wave 13 CAMPAIGN contract. OWNER: W13 CORE (implements BRCampaignSubsystem.cpp and the
// mission runtime under Campaign/Runtime/**: the "campaign" range mode, the mission interpreter for
// Config/BRData/Campaign/missions/*.json (SCHEMA.md), the judgment ledger, scoring / grades, progress in
// Saved/BRData/campaign.json, flags, codex, endings, console commands br.campaign.*).
// UI calls the screen API; MISSIONS writes data; HOSTILE / VOICE are called by the runtime. Signatures are the contract:
// ADD-only.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Campaign/BRCampaignTypes.h"
#include "BRCampaignSubsystem.generated.h"

class FBRCampaignRuntime;
class ABRHumanTarget;

UCLASS()
class BALLISTICRANGEUE_API UBRCampaignSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UBRCampaignSubsystem* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	// ── screens (UI) ─────────────────────────────────────────────────────────────────────────────────────────────────
	/** Campaign title ("MANDATE") and tagline for the Campaign screen header. */
	FText GetCampaignTitle() const;
	FText GetCampaignTagline() const;
	/** Every mission in order, with lock / completion / best grade from the save. */
	void GetChapters(TArray<FBRCampaignChapterInfo>& Out) const;
	bool GetBriefing(FName MissionId, FBRBriefingInfo& Out) const;
	/** First unlocked, not yet completed mission (else the last mission). None if the data is missing. */
	FName GetContinueMission() const;
	/** True once the player has started any mission (the main menu shows "Continue campaign"). */
	bool HasProgress() const;
	/** Wipes progress, flags, codex and ending (Saved/BRData/campaign.json). */
	void NewCampaign();
	EBRDifficulty GetDifficulty() const;
	void SetDifficulty(EBRDifficulty D);
	/** Every codex entry (locked ones have bUnlocked = false and empty Body). */
	void GetCodex(TArray<FBRCodexEntry>& Out) const;
	/** Prologue (news cold open) the Campaign screen plays once on a new campaign: lines + text. */
	bool GetPrologue(TArray<FName>& OutLines, FText& OutText) const;
	/** Ending reached by the last completed final mission (or the stored one). false = no ending yet. */
	bool GetEnding(FBREndingInfo& Out) const;

	// ── mission control ──────────────────────────────────────────────────────────────────────────────────────────────
	/** Starts the mission (UBRModeSubsystem::StartMode("campaign", {mission, difficulty})). false = unknown / locked
	 *  (bForce skips the lock: tests, br.campaign.Start). */
	bool StartMission(FName MissionId, bool bForce = false);
	/** Same mission from the start (fail screen "Retry", pause menu "Restart mission"). */
	void RetryMission();
	/** Ends the running mission without a debrief (pause menu "Abort mission"). */
	void AbortMission();
	bool IsMissionActive() const;
	FName GetActiveMission() const;
	const FBRDebriefInfo& GetLastDebrief() const;

	// ── HUD (UI polls every frame while a mission runs) ──────────────────────────────────────────────────────────────
	void GetObjectives(TArray<FBRObjective>& Out) const;
	/** Visible countdown ("Sniper settling", 12.4 s). false = none. */
	bool GetTimer(FText& OutLabel, float& OutRemainingS) const;
	/** Mission title + mission clock for the HUD header. */
	FText GetMissionTitle() const;
	float GetMissionTimeS() const;

	// ── events ───────────────────────────────────────────────────────────────────────────────────────────────────────
	FBROnMissionStarted OnMissionStarted;
	/** Success or failure. UI: success -> Debrief screen (then Ending when bCampaignComplete); failure -> Mission Failed. */
	FBROnMissionEnded OnMissionEnded;
	/** One ruling per player hit on a person (HUD toast: green justified, red unjustified). */
	FBROnJudgment OnJudgment;
	FBROnObjectivesChanged OnObjectivesChanged;
	/** HOSTILE broadcasts every hostile / agent shot here (CORE: VIP hit -> fail, stats; UI: muzzle direction cue). */
	FBROnHostileShot OnHostileShot;
	/** HOSTILE's UBRPlayerAgentComponent broadcasts every hit on the player (CORE: stats, "agent down" fail; UI: damage FX). */
	FBROnPlayerHit OnPlayerHit;

	// ── runtime plumbing (CORE internal + tests; other areas: read-only use) ────────────────────────────────────────
	/** Campaign flags (persisted on mission success; missions read flags of earlier missions). */
	FString GetFlag(FName Key) const;
	void SetFlag(FName Key, const FString& Value);
	/** Mission actor of a spawned person / prop (None if it is not a mission actor). */
	FName GetActorName(const AActor* A) const;
	AActor* FindActor(FName Name) const;
	EBRCampaignRole GetRole(const AActor* A) const;

	// CORE: private state below / in a pimpl under Campaign/Runtime/.
private:
	TSharedPtr<FBRCampaignRuntime> Runtime;
	FBRDebriefInfo LastDebrief;
	friend class FBRCampaignRuntime;
};

/** Factory of the "campaign" range mode (UBRModeSubsystem::StartMode). Defined by CORE in Campaign/Runtime/. */
class FBRModeRuntime;
class UBRModeSubsystem;
TSharedPtr<FBRModeRuntime> BRMakeCampaignMode(UBRModeSubsystem* Sub, UWorld* World, const TMap<FName, FString>& Opts);
