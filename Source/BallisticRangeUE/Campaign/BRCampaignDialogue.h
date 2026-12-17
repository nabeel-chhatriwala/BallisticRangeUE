// BRCampaignDialogue.h — LEAD wave 13 CAMPAIGN contract. OWNER: W13 VOICE (implements BRCampaignDialogue.cpp; generates
// the voiced lines with Qwen3-TTS VoiceDesign into /Game/BRCampaign/Voice/**, writes Config/BRData/Campaign/
// dialogue_audio.json; radio / news processing baked into the waves).
//
// Data: Config/BRData/Campaign/dialogue.json (LEAD/MISSIONS: id -> speaker, text, channel) + dialogue_audio.json (VOICE:
// id -> asset, dur, vis, env). A line with no audio still plays: subtitle only, duration = 0.9 s + 0.065 s per character.
// Channels: "radio" (2D, radio-processed, squelch in/out), "news" (2D broadcast), "briefing" (2D, clean), "world" (3D at
// the speaker's bound actor; a human speaker lip-syncs through its UBRFaceComponent / UBRMHFaceComponent using the same
// FBRVoiceLineInfo the human voice system broadcasts), "player" (the player's own voice: verbal commands).
// Console: br.campaign.Say <lineId> [2d=1], br.campaign.SayStop, br.campaign.Lines (list + audio status).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Campaign/BRCampaignTypes.h"
#include "BRCampaignDialogue.generated.h"

DECLARE_MULTICAST_DELEGATE_OneParam(FBROnDialogueLine, FName /*LineId*/);

UCLASS()
class BALLISTICRANGEUE_API UBRCampaignDialogue : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UBRCampaignDialogue* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRCampaignDialogue, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	/** Keeps ticking while the game is paused only for 2D briefing / debrief playback on menu screens. */
	virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Always; }
	virtual bool IsTickableWhenPaused() const override { return true; }

	/** Queues a line (after the current one). bInterrupt: stops the current line and clears the queue first.
	 *  bForce2D: plays a world line as 2D (briefing / debrief screens, no actor). false = unknown line id. */
	bool Play(FName LineId, bool bInterrupt = false, bool bForce2D = false);
	/** Stops the current line and clears the queue. */
	void StopAll();
	/** A line is playing or queued. */
	bool IsBusy() const;
	/** The line finished playing (or was skipped) since the last ResetMission. */
	bool HasPlayed(FName LineId) const;
	/** Clears the played set, the queue and the speaker bindings (CORE: mission start / end). */
	void ResetMission();
	/** World speaker binding: lines of Speaker play from Actor (3D, lip sync if it is a human). CORE binds mission actors
	 *  that have "speaker" in their spec. Null Actor unbinds. */
	void BindSpeaker(FName Speaker, AActor* Actor);
	/** Current subtitle for the HUD; false = nothing to show. */
	bool GetSubtitle(FBRSubtitle& Out) const;
	/** Duration (s) of a line (audio length, or the text estimate). */
	float GetLineDuration(FName LineId) const;
	/** Text of a line ("" if unknown). */
	FText GetLineText(FName LineId) const;
	/** Skips the current line (Enter on a briefing screen); the next queued line starts. */
	void Skip();

	FBROnDialogueLine OnLineStarted;
	FBROnDialogueLine OnLineFinished;

	// VOICE: private state below.
private:
	TArray<FName> Queue;
	TSet<FName> Played;
	TMap<FName, TWeakObjectPtr<AActor>> Speakers;
};
