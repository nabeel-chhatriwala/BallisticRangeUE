// BRGameTypes.h — LEAD wave 6 (2026-11-28) gameplay contract: shared plain structs between the menu / HUD (UI agent),
// the range modes (MODES agent) and the loadout (ARMORY agent). ADD-only for agents (new fields at the end of a struct, new
// structs at the end of the file); never rename or remove. See Source/BallisticRangeUE/Destruction/CONTRACT.md "WAVE 6".
#pragma once

#include "CoreMinimal.h"

/** A choice the player sets in the menu (rendered as a left / right selector). Values are strings; Labels are shown. */
struct FBRModeOption
{
	FName Key;                     // "drill", "distance", "wind", "count", ...
	FText Label;                   // "Drill"
	TArray<FString> Values;        // machine values ("bill", "elpres", ...)
	TArray<FText> Labels;          // shown names, same length as Values (empty = show Values)
	int32 Default = 0;             // index into Values
	FText Help;                    // one line under the selector (optional)
};

/** A range mode as the menu lists it (UBRModeSubsystem::GetModes, menu order). */
struct FBRModeInfo
{
	FName Id;                      // "free", "drills", "longrange", "lab", "humans", "demolition", ...
	FText Name;                    // "Pistol Drills"
	FText Category;                // "Training" | "Challenge" | "Sandbox" | "Lab"
	FText Description;             // 1-3 sentences for the mode card
	FText Briefing;                // rules / scoring / controls for the briefing panel (multi-line ok)
	TArray<FBRModeOption> Options; // set before start
	TArray<FName> SuggestedGuns;   // loadout hint for the briefing (may be empty)
};

/** One HUD line (mode panel) or one result row. */
struct FBRHudLine
{
	FText Label;                   // "Time"
	FText Value;                   // "12.48 s"
	FLinearColor Color = FLinearColor::White;
	bool bBig = false;             // emphasised (big timer / score)
};

/** Results of a finished mode run (UBRModeSubsystem::OnModeFinished -> UI results screen). */
struct FBRModeResult
{
	FName ModeId;
	FText Title;                   // "Bill Drill — 7 m"
	float Score = 0.0f;
	FText ScoreText;               // "Hit factor 6.21"
	TArray<FBRHudLine> Lines;      // breakdown: splits, hits, accuracy, ...
	bool bNewBest = false;
	FText BestText;                // "Personal best 5.84"
	bool bPassed = true;
};

/** Gun catalogue entry for the loadout screen (UBRLoadoutSubsystem::GetGuns). */
struct FBRGunInfo
{
	FName Id;                      // p17 | ar15 | m700 | m82 (+ any new gun)
	FText Name;                    // "P17 pistol"
	FText Calibre;                 // "9x19 mm Parabellum"
	FText Description;             // 1-2 sentences
	TArray<FBRHudLine> Stats;      // "Barrel" "114 mm", "Muzzle velocity" "360 m/s", "Magazine" "17", "Weight" "0.9 kg"
	TArray<FName> Optics;          // option ids, first = default ("iron", "reddot", "lpvo_1_6", "scope_5_25", ...)
	TArray<FText> OpticNames;
	TArray<FName> Ammo;            // cartridge ids (Config/BRData/Human/cartridges.json: "9x19_fmj124", "556_m855", ...)
	TArray<FText> AmmoNames;
	TArray<int32> ZeroRangesM;     // selectable zero ranges, first = default
};

/** One loadout slot (number keys 1..4 select slots in order). */
struct FBRLoadoutSlot
{
	FName Gun;
	FName Optic;                   // NAME_None = gun default
	FName Ammo;                    // NAME_None = gun default
	int32 ZeroM = 0;               // 0 = gun default
};

struct FBRLoadout
{
	TArray<FBRLoadoutSlot> Slots;  // 1..4 entries
};

/** Player settings (UBRSettingsSubsystem). Consumers read them when OnSettingsChanged fires (and at BeginPlay). */
struct FBRSettings
{
	// controls
	float MouseSensitivity = 1.0f;     // multiplier of the character's look rate
	float AdsSensitivity = 1.0f;       // extra multiplier while aiming down sights / scoped
	bool bInvertY = false;
	float FovDeg = 90.0f;              // hip field of view (horizontal)
	// display
	int32 Quality = -1;                // -1 = automatic (perf governor), 1 Medium, 2 High, 3 Epic, 4 Cinematic
	bool bShowShotCard = true;         // shot card / dope panels
	bool bShowFps = false;
	bool bMetricUnits = true;
	// audio (0..1)
	float MasterVolume = 1.0f;
	float EffectsVolume = 1.0f;
	// content
	int32 GoreLevel = 2;               // 0 = no blood / gore, 1 = blood only, 2 = full
	// LEAD wave 13 CAMPAIGN (ADD-only)
	bool bSubtitles = true;            // campaign dialogue subtitles
	float VoiceVolume = 1.0f;          // campaign dialogue / radio volume (0..1)
};
