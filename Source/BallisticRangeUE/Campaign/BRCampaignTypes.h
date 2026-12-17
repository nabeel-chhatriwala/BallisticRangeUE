// BRCampaignTypes.h — LEAD wave 13 (2026-12-05) CAMPAIGN contract: plain structs shared by CORE (mission runtime +
// progress), UI (campaign screens, briefing, debrief, subtitles, objective tracker), VOICE (dialogue playback), HOSTILE
// (armed people, player vitals) and MISSIONS (data). ADD-only: new fields at the END of a struct, new types at the END of
// the file; never rename or remove. Spec: Source/BallisticRangeUE/Campaign/CAMPAIGN_CONTRACT.md, data language:
// Config/BRData/Campaign/SCHEMA.md.
#pragma once

#include "CoreMinimal.h"
#include "Game/BRGameTypes.h"

/** What a person in a mission is, for the use-of-force judgment and the HUD. */
enum class EBRCampaignRole : uint8
{
	None,        // props, scenery
	Civilian,    // unarmed bystander (may hold a phone / camera / radio / wallet / tool)
	Vip,         // the protectee (Senator Varga). Hitting her is a catastrophic failure.
	Agent,       // friendly armed agent / officer on our side
	Suspect,     // armed person who MAY comply (stand down, drop the weapon) — judgment call
	Hostile,     // armed attacker
};

/** Campaign difficulty (threat timers, hostile accuracy, player toughness: HOSTILE's table in Config/BRData/Campaign/hostile.json). */
enum class EBRDifficulty : uint8
{
	Recruit,     // generous threat timers
	Agent,       // default, research-calibrated timings
	Veteran,     // real-world action/reaction timings, one hit can end it
};

/** Ruling on one player shot that hit a person (CORE's judgment ledger). */
enum class EBRRuling : uint8
{
	Justified,          // the person was an active threat (weapon presented / drawing / aiming / firing) when the trigger was pressed
	JustifiedLate,      // justified, but the threat had already fired
	Premature,          // armed but no weapon presented yet (pre-attack cues only): not yet a deadly-force threat
	Surrendered,        // shot after a stand-down / surrender / dropping the weapon
	Excessive,          // shot an already incapacitated person
	Civilian,           // hit an unarmed bystander (directly or through over-penetration)
	Agent,              // hit a friendly agent
	Vip,                // hit the protectee
};

/** One HUD objective (tracker panel + briefing screen). */
struct FBRObjective
{
	enum class EState : uint8 { Active, Done, Failed };
	FName Id;
	FText Text;
	int32 Count = 0;               // > 0: shows "Progress / Count"
	int32 Progress = 0;
	EState State = EState::Active;
	bool bOptional = false;
};

/** One judgment-ledger entry (HUD toast while playing, debrief list after). */
struct FBRJudgmentEvent
{
	double WorldTimeS = 0.0;       // trigger pull
	double MissionTimeS = 0.0;     // since mission start
	FName Actor;                   // mission actor name ("h1", "morrow", ...)
	FText ActorName;               // "Armed man, rope line"
	EBRCampaignRole Role = EBRCampaignRole::None;
	EBRRuling Ruling = EBRRuling::Justified;
	int32 Points = 0;
	FText Text;                    // "Justified: weapon presented 0.42 s before the shot"
	bool bThrough = false;         // the person was hit by a bullet that passed through someone / something else first
};

/** A codex / intel file (unlocked by missions; shown on the briefing, debrief and Intel screens). */
struct FBRCodexEntry
{
	FName Id;
	FText Title;                   // "Interior Security Directorate"
	FText Category;                // "People" | "Organisations" | "Evidence" | "Transcripts" | "News"
	FText Body;                    // multi-paragraph
	bool bUnlocked = false;
};

/** Chapter list entry (Campaign screen). */
struct FBRCampaignChapterInfo
{
	FName Id;                      // mission id ("m1_qualification")
	int32 Index = 0;               // 1-based mission number
	int32 Act = 1;
	FText ActTitle;                // "Act I — The Detail"
	FText Title;                   // "Qualification"
	FText Subtitle;                // "Ridgeline Federal Training Range"
	FText Date;                    // "30 days before the election"
	bool bUnlocked = false;
	bool bCompleted = false;
	FString BestGrade;             // "S" "A" "B" "C" "D" or "" (never completed)
	int32 BestScore = 0;
};

/** Briefing screen data. */
struct FBRBriefingInfo
{
	FName MissionId;
	FText Title, Subtitle, Date, Location;
	FText Summary;                 // dossier text, paragraphs separated by blank lines
	TArray<FText> Objectives;
	TArray<FName> Lines;           // voiced briefing lines (UBRCampaignDialogue::Play with bForce2D)
	TArray<FBRCodexEntry> Intel;   // codex entries attached to this briefing (unlocked ones)
	FText LoadoutText;             // "P17 pistol, 9x19 mm JHP (issued)"
	TArray<FBRHudLine> Facts;      // label / value rows: "Protectee" "Sen. Elena Varga", "Weather" "Wind 4 m/s from 3 o'clock"
	bool bLoadoutLocked = true;
};

/** Debrief / mission-failed screen data (CORE fills it; UI shows it on OnMissionEnded). */
struct FBRDebriefInfo
{
	FName MissionId;
	FText Title;
	bool bSuccess = false;
	FText FailReason;              // "The protectee was hit." / "Agent down." / "Unauthorized use of force."
	FString Grade;                 // "S" .. "D" (success only)
	int32 Score = 0;
	bool bNewBest = false;
	TArray<FBRHudLine> Lines;      // breakdown: time, accuracy, threats neutralized, civilian hits, rulings, qualification %, ...
	TArray<FBRJudgmentEvent> Rulings;
	FText StoryText;               // the after-action narrative (chosen by flags)
	TArray<FBRCodexEntry> Unlocked;
	FName NextMission;             // None = none / campaign over
	bool bCampaignComplete = false;   // true: UI shows the Ending screen after the debrief
	TArray<FName> VoiceLines;      // voiced debrief lines (optional; UBRCampaignDialogue::Play with bForce2D)
	// news interlude after the mission (research: headlines that change with what the player did)
	FText NewsHeadline;            // "AGENT HALTS ATTACK AT RIDGELINE OPEN DAY"
	FText NewsTicker;              // scrolling ticker text
	TArray<FName> NewsLines;       // voiced anchor lines
};

/** Ending screen data. */
struct FBREndingInfo
{
	FName Id;                      // "mandate" | "martyr" | "emergency"
	FText Title;                   // "THE MANDATE"
	FText Text;                    // epilogue narrative, paragraphs
	TArray<FName> Lines;           // voiced epilogue (news anchor etc.)
	TArray<FBRHudLine> Stats;      // campaign totals
	/** Character fate cards (Label = "Dana Reyes", Value = one or two sentences), chosen by flags. */
	TArray<FBRHudLine> Fates;
	/** Evidence board at the end: collected / lost pieces (Label = piece, Value = "Collected" / "Lost: ..."). */
	TArray<FBRHudLine> Evidence;
};

/** Subtitle the HUD draws (UBRCampaignDialogue::GetSubtitle). */
struct FBRSubtitle
{
	enum class EChannel : uint8 { World, Radio, News, Briefing, Player };
	FName LineId;
	FName Speaker;                 // character id ("reyes")
	FText SpeakerName;             // "Reyes"
	FText Callsign;                // "WARDEN ACTUAL" (radio)
	FText Text;
	FLinearColor Color = FLinearColor::White;
	EChannel Channel = EChannel::World;
	float Progress = 0.0f;         // 0..1 through the line (karaoke / fade)
	float Alpha = 1.0f;            // fade in / out
};

/** Hostile (or VIP / agent) fired: HOSTILE broadcasts, CORE scores, UI flashes the direction. */
struct FBRHostileShot
{
	TWeakObjectPtr<AActor> Shooter;
	TWeakObjectPtr<AActor> Target;     // the player pawn, the VIP, an agent
	FVector Muzzle = FVector::ZeroVector;
	FVector Impact = FVector::ZeroVector;
	bool bHit = false;
	float Damage = 0.0f;               // health points removed (player target)
	FName Weapon;                      // "pistol" | "rifle" | "sniper"
};

/** Player hit (HOSTILE's UBRPlayerVitalsComponent). */
struct FBRPlayerHit
{
	FVector FromWorld = FVector::ZeroVector;   // the shooter's muzzle
	float Damage = 0.0f;
	float HealthAfter = 100.0f;
	FName Zone;                        // "vest" | "limb" | "head" | "unprotected"
	bool bFatal = false;
};

DECLARE_MULTICAST_DELEGATE_OneParam(FBROnMissionStarted, FName /*MissionId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnMissionEnded, const FBRDebriefInfo& /*Debrief*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnJudgment, const FBRJudgmentEvent& /*Ruling*/);
DECLARE_MULTICAST_DELEGATE(FBROnObjectivesChanged);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnHostileShot, const FBRHostileShot& /*Shot*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnPlayerHit, const FBRPlayerHit& /*Hit*/);
