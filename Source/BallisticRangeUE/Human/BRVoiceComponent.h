// BRVoiceComponent.h — LEAD wave 8 contract. OWNER: W8 VOICE (voice lines, pain / breathing sounds, 3D playback, lip-sync
// data). BEHAVIOR may call Say(); FACE binds OnVoiceLine. ADD-only.
//
// W8 VOICE (2026-11-28): one designed (fictional) voice per variant, lines in /Game/BRHuman/Voice/<voice>/<category>/,
// line data (text, duration, 15-viseme timeline, 30 Hz loudness) in Config/BRData/Human/voice_lines.json, tunables in
// Config/BRData/Human/voice.json (categories: priority / cool-down / attenuation / consciousness gate, wound reactions,
// breathing, gore-level content rules, state fallbacks). Pain reactions come from ABRHumanTarget::OnWound even without
// BEHAVIOR; CNS hits and death mean silence (agonal gasps only while unconscious and alive).
// Console: br.voice.Say <category|line=id> [target=i|all] [prio=p], br.voice.List, br.voice.Stats, br.voice.Log 0|1,
//          br.voice.Test [target=i], br.voice.Reload.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRHumanBehaviorTypes.h"
#include "BRVoiceComponent.generated.h"

class ABRHumanTarget;
class UAudioComponent;
class USoundBase;
struct FBRWoundEvent;

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRVoiceComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UBRVoiceComponent();

	/** Plays a line of Category (variant's voice, random take, no immediate repeats). Priority > current line's interrupts it.
	 *  Returns false if suppressed (cool-down, unconscious, lower priority). */
	bool Say(FName Category, float Priority = 0.5f);
	bool IsSpeaking() const { return bSpeaking; }
	void StopSpeaking();

	FBROnHumanVoiceLine OnVoiceLine;

	// ── W8 VOICE additions (ADD-only) ───────────────────────────────────────────────────────────────────────────────
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Plays one specific line (voice_lines.json id), same gates as Say (tests / scripted moments). */
	bool SayLine(FName LineId, float Priority = 0.5f);
	/** The line playing now (valid while IsSpeaking()). FACE can sync its lip sync to GetPlaybackTime(). */
	const FBRVoiceLineInfo& GetCurrentLine() const { return Current; }
	/** Seconds since the current line started (game clock: pauses with the game), -1 if silent. */
	float GetPlaybackTime() const;
	/** Voice id of this person ("m01" ... "f03"; the 'h' LOOK variants share their base voice). */
	FName GetVoiceId() const { return VoiceId; }
	FName GetCurrentCategory() const { return bSpeaking ? Current.Category : NAME_None; }
	/** True after a CNS hit / death: the person makes no more sounds (agonal gasps excepted while alive). */
	bool IsSilenced() const { return bSilenced || bDead; }
	/** One-line state for br.voice.List. */
	FString Describe() const;
	/** Game-thread cost counters (all voice components): Say calls, ticks, seconds spent. */
	static void GetCostStats(int64& OutSays, int64& OutTicks, double& OutSayS, double& OutTickS, int32& OutActive);

	// ── W13 VOICE additions (ADD-only, 2026-12-05): campaign dialogue through this person's own voice (lip sync) ────
	/** Plays an external line (UBRCampaignDialogue "world" / radio lip sync) from this person's head, so FACE / MH face
	 *  lip-sync from Info (visemes, loudness) exactly as for the person's own lines (OnVoiceLine fires). Sound may be null:
	 *  the face still talks for Info.DurationS (the audio plays elsewhere: a 2D PA relay or the radio). No pitch change (the
	 *  campaign waves are baked at this voice's in-game pitch), no cool-down. Refused when dead, CNS-silenced, unconscious
	 *  or already speaking at >= Priority. Attenuation = a voice.json profile ("speech", "shout"; None = "speech"). */
	bool PlayExternalLine(USoundBase* Sound, const FBRVoiceLineInfo& Info, float Priority = 0.8f, float VolumeScale = 1.f, FName Attenuation = NAME_None);

protected:
	bool bSpeaking = false;

	// ── W8 VOICE state ──
	bool StartLine(int32 LineIndex, float Priority, bool bForce);
	bool PassesGates(FName Category, float Priority, FString* OutWhy) const;
	int32 PickLine(FName Category);
	void HandleWound(const FBRWoundEvent& W);
	void HandleIncap(FName Cause, bool bInstant);
	void HandleDeath();
	void HandleStateChanged(EBRHumanState Old, EBRHumanState New);
	void UpdateBreathing(double Now);
	void UpdateAmbient(double Now);
	void Schedule(FName Category, float Priority, float DelayS, bool bReaction);
	ABRHumanTarget* Target() const;
	int32 ConsciousnessLevel() const;   // 0 alert, 1 impaired, 2 unconscious, 3 dead
	FName ResolveCategory(FName Category) const;   // gore-level substitutions

	UPROPERTY(Transient) TMap<FName, TObjectPtr<USoundBase>> SoundCache;
	TWeakObjectPtr<UAudioComponent> Audio;
	FBRVoiceLineInfo Current;
	float CurrentPriority = 0.f;
	double StartedAt = -1.0;
	double EndsAt = -1.0;
	double LastLineEnd = -100.0;
	FName VoiceId;
	TMap<FName, double> LastSaid;
	TMap<FName, TArray<int32>> RecentPicks;
	struct FPendingSay { double At = 0.0; FName Category; float Priority = 0.f; bool bReaction = false; };
	TArray<FPendingSay> Pending;
	bool bSilenced = false;
	bool bDead = false;
	bool bLungWound = false;
	bool bAbdomenWound = false;
	int32 WoundCount = 0;
	float WorstSeverity = 0.f;
	double LastWoundAt = -100.0;
	double NextAmbientAt = -1.0;
	double NextCoughAt = -1.0;
	double NextAgonalAt = -1.0;
	double NextStateRepeatAt = -1.0;
	EBRHumanState BrainState = EBRHumanState::Calm;
	int32 LastConsciousness = 0;
	float BreathGap = 0.3f;
	/** Async preload of this voice's SoundWaves at BeginPlay (no sync-load hitch on the first scream). */
	TSharedPtr<struct FStreamableHandle> Preload;
	TWeakObjectPtr<class UBRHumanBrainComponent> Brain;
	FDelegateHandle WoundHandle, IncapHandle, DeathHandle, StateHandle;
};
