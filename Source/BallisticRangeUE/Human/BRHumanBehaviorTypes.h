// BRHumanBehaviorTypes.h — LEAD wave 8 (2026-11-28) contract between W8 BEHAVIOR (brain, movement, animation, body weight),
// W8 FACE (facial expressions, blinks, gaze, lip sync) and W8 VOICE (voice lines, pain / breathing sounds). ADD-only.
// The three components live on ABRHumanTarget (created from Config/BRData/Human/human.json "components") and find each
// other with GetOwner()->FindComponentByClass<...>().
#pragma once

#include "CoreMinimal.h"

/** High-level behaviour state of a human target. BEHAVIOR owns the transitions; FACE and VOICE react to them. */
enum class EBRHumanState : uint8
{
	Calm,           // idle life, unaware of a threat
	Alert,          // noticed something (gunshot nearby, the player looking / walking at them)
	Afraid,         // a gun is pointed at them, deciding (freeze / back away)
	Surrender,      // hands up, compliant
	Pleading,       // surrender + begging (voice)
	Fleeing,        // running away
	Cowering,       // crouched, covering the head
	Hurt,           // wounded, conscious, still moving (limping, holding the wound, crawling)
	Incapacitated,  // down, conscious (cannot stand)
	Unconscious,
	Dead,
};

/** Expression / voice drivers, 0..1 (BEHAVIOR fills it from perception + WOUND / VITALS; FACE renders it; VOICE uses it). */
struct FBRHumanAffect
{
	float Fear = 0.0f;
	float Pain = 0.0f;
	float Anger = 0.0f;
	float Shock = 0.0f;           // surprise / startle
	float Exertion = 0.0f;        // breathing effort (running, blood loss, lung injury)
	float Consciousness = 1.0f;   // 1 awake, 0 unconscious / dead (slack face, eyes half open)
};

/** One viseme key for lip sync (15-viseme set: 0 sil, 1 PP, 2 FF, 3 TH, 4 DD, 5 kk, 6 CH, 7 SS, 8 nn, 9 RR, 10 aa, 11 E,
 *  12 ih, 13 oh, 14 ou). TimeS from the start of the line. */
struct FBRViseme
{
	float TimeS = 0.0f;
	uint8 Viseme = 0;
	float Weight = 1.0f;
};

/** A voice line VOICE starts playing (broadcast on start so FACE can lip-sync and open the jaw by loudness). */
struct FBRVoiceLineInfo
{
	FName Category;               // "alarm", "plead", "surrender", "panic", "pain_light", "pain_severe", "scream", "breath_heavy", ...
	FName LineId;
	FString Text;                 // transcript (empty for non-verbal sounds)
	float DurationS = 0.0f;
	TArray<FBRViseme> Visemes;    // empty for non-verbal sounds (FACE then drives the jaw / mouth from Loudness)
	TArray<float> Loudness;       // optional RMS envelope 0..1 at 30 Hz
	bool bVerbal = true;
};

DECLARE_MULTICAST_DELEGATE_TwoParams(FBROnHumanStateChanged, EBRHumanState /*Old*/, EBRHumanState /*New*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnHumanVoiceLine, const FBRVoiceLineInfo& /*Line*/);
