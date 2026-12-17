// BRMapProfile.h — W14 CORE (2026-12-11): per-map profiles and the map world subsystem.
//
// A map profile is Config/BRData/Maps/<short map name>.json (schema: ~/.cache/ue_destruction/wave14/MAPS_CONTRACT.md section 2;
// CORE additions in Config/BRData/Campaign/SCHEMA.md "Additions"). It tells the engine which Range_Main assumptions hold on
// a map: range targets, layout / Free Range humans, the lake, terrain-dig centre, the sublevels each system scans, posts,
// lighting / dressing presets, the menu fly-by and whether the time-of-day actor runs. No file = today's Range_Main values
// (a missing key, too); an explicit null switches a feature off ("lake": null, "freeHumans": null, "layout": []).
//
// UBRMapSubsystem (world): streams the profile's default light preset (or the travelling mission's env) before the first
// level flush, switches light / dress presets at runtime, finds posts (PlayerStart tag BRPost_<id>) and the bench, and owns
// the console:  br.map.Info | br.map.Light <preset> | br.map.Dress <variant> [0|1] | br.map.Post <id> |
//               br.map.Travel <short name> [post]
// Log prefix BRMAP.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRMapProfile.generated.h"

class FJsonObject;
class APlayerStart;
class ULevelStreaming;

BALLISTICRANGEUE_API DECLARE_LOG_CATEGORY_EXTERN(LogBRMap, Log, All);

/** One map's profile (Config/BRData/Maps/<ShortName>.json). Copy what you keep; the cached object is replaced on file changes. */
struct BALLISTICRANGEUE_API FBRMapProfile
{
	FString ShortName;                     // "Range_Main", "Campaign_Town"
	FString MapPath;                       // "/Game/Maps/Range_Main" (package path; profile "map")
	FString Title;
	bool bFromFile = false;                // false: no profile file (every value below is today's Range_Main default)
	bool bMenuMap = true;                  // the boot / menu / Free Range map (Range_Main)
	bool bFreeRange = true;                // Free Range is a normal way to play this map (campaign maps: false)
	TMap<FString, FVector> PostsM;         // "T0" -> (x, y, z) metres (informational: the PlayerStart tagged BRPost_<id> is the truth)
	float GroundUpM = 30.0f;               // campaign ground traces: up / down from the frame's z (today: +-30 m)
	float GroundDownM = 30.0f;
	enum class ETargets : uint8 { Range, None, Inline };
	ETargets Targets = ETargets::Range;    // "range" = Range_Main's 16-target table, "none", or inline {"id": [x, y, z] m}
	TArray<TPair<FString, FVector>> InlineTargetsM;
	bool bLayoutAll = true;                // no "layout" key: every Config/BRData/Layout/*.json (today)
	TArray<FString> LayoutFiles;           // "layout": [file names under Layout/] (empty = no layout objects)
	FString FreeHumans = TEXT("humans_default.json");   // Modes/<file> Free Range spawns at start; empty = nobody
	bool bLakeLegacy = true;               // the lake from water.json (no "lake" key, or "lake": "water.json")
	bool bLake = true;                     // false: "lake": null (no lake on this map)
	float LakeX0 = 0, LakeX1 = 0, LakeY0 = 0, LakeY1 = 0, LakeLevelM = 0;   // "lake": {"box": [x0, x1, y0, y1], "level": z} metres
	bool bLakeProbe = false;
	FVector2D LakeProbeM = FVector2D::ZeroVector;     // optional "probe": [x, y] (default: the box centre)
	bool bDig = true;                      // terrain.dig
	bool bFarCenter = false;               // terrain.farCenterM given (else terrain.json mask.farCenterCm)
	FVector2D FarCenterM = FVector2D(1100.0, 0.0);
	FString PatchMaterial;                 // terrain.patchMaterial: the dig patch material on this map ("" = terrain.json content.patchMaterial)
	// sublevel short names (matched with Contains on the level's package name, as the systems did with "Range_*"); bHas* false =
	// the system's own list (destruction.json prepare.levels, the hard-coded Range_ lists, testlab.json dropLevels)
	bool bHasPrep = false, bHasClutter = false, bHasVeg = false, bHasLabDrop = false;
	TArray<FString> PrepLevels, ClutterLevels, VegLevels, LabDropLevels;
	FString DefaultLight;                  // lighting.default ("" = the map has no light presets)
	TArray<FString> LightPresets;          // lighting.presets
	TArray<FString> Dress;                 // dress variants
	TSharedPtr<FJsonObject> Flyby;         // keys as ui.json "flyby" (centerCm, radiusCm, ...); null = ui.json
	bool bTimeOfDay = true;                // false: no auto-spawned ABRTimeOfDay (the light preset sublevel is the lighting)
	TSharedPtr<FJsonObject> Json;          // the whole file (null without one)

	/** Range_Main / no-profile behaviour for the range modes (targets, layout, the lake ...). */
	bool IsLegacy() const { return !bFromFile || bMenuMap; }
};

namespace BRMap
{
	/** "Range_Main" for /Game/Maps/Range_Main (PIE prefix stripped). Empty without a world. */
	BALLISTICRANGEUE_API FString ShortName(const UWorld* W);
	/** The profile of W's map (cached; the file is re-read when it changes, checked at most every 2 s). Never fails. */
	BALLISTICRANGEUE_API const FBRMapProfile& Profile(const UWorld* W);
	/** The profile of a map by short name (null when there is no Config/BRData/Maps/<ShortName>.json). */
	BALLISTICRANGEUE_API const FBRMapProfile* FindProfile(const FString& ShortName);
	/** Every profile file's short name (sorted). */
	BALLISTICRANGEUE_API TArray<FString> ProfileNames();
	/** Package path of a map short name: its profile "map", else a /Game package of that name found on disk. Empty if unknown. */
	BALLISTICRANGEUE_API FString MapPathOf(const FString& ShortName);
	/** The boot / menu map's short name (the first profile with "menuMap": true; Range_Main). */
	BALLISTICRANGEUE_API FString MenuMapName();

	/** Every streaming level that should be loaded is loaded and visible (no streaming levels = settled). The readiness gates
	 *  of the spawn / destruction / coverage / test subsystems use this (zero-sublevel and Blueprint-streamed presets pass). */
	BALLISTICRANGEUE_API bool StreamingSettled(const UWorld* W);
	/** Short name of a streaming level (PIE prefix stripped). */
	BALLISTICRANGEUE_API FString LevelShortName(const ULevelStreaming* L);
	/** True if LevelPackageName contains one of Names (the systems' old "Range_Veg" style test). */
	BALLISTICRANGEUE_API bool LevelIn(const FString& LevelPackageName, const TArray<FString>& Names);

	/** The bench: the PlayerStart with PlayerStartTag or an actor tag "Bench" (also its name / editor label "Bench" for
	 *  Range_Main). bLoud: on a campaign map (profile file, not the menu map) a missing bench logs an Error once per world.
	 *  Null if none. */
	BALLISTICRANGEUE_API APlayerStart* FindBench(UWorld* W, bool bLoud = true);
	/** The post Id ("T0"): the PlayerStart whose PlayerStartTag or actor tags contain "BRPost_<Id>". Null if none. */
	BALLISTICRANGEUE_API APlayerStart* FindPost(UWorld* W, const FString& Id);
	/** Teleports the player to a post (feet on the floor under it), facing +X. */
	BALLISTICRANGEUE_API bool MovePlayerToPost(UWorld* W, const FString& Id, FString* OutWhy = nullptr);
}

/** br.map.Travel goes through this when set (W14 CORE campaign travel: loading screen); returns true if it took the travel. */
BALLISTICRANGEUE_API void BRMapSetTravelHook(TFunction<bool(UWorld* /*W*/, const FString& /*ShortMap*/, const FString& /*Post*/)> Hook);

/** W14 CORE: the map's presets, posts and br.map.* console (one per game world). */
UCLASS()
class BALLISTICRANGEUE_API UBRMapSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UBRMapSubsystem* Get(const UObject* WorldContext);
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRMapSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool IsTickableWhenPaused() const override { return true; }

	/** Streams <M>_Light_<Preset> and drops the current one once the new one is visible. bNow: before the world's first level
	 *  flush (set both flags at once; the flush loads it). false: no such preset sublevel (logged). */
	bool SetLight(const FString& Preset, bool bNow = false);
	/** Streams (bOn) or removes <M>_Dress_<Variant>. */
	bool SetDress(const FString& Variant, bool bOn);
	/** The light preset that is loaded and visible ("" while none / switching). */
	FString GetLight() const;
	FString GetWantedLight() const { return WantLight; }
	TArray<FString> GetDressOn() const;
	/** Every light preset / dress sublevel present in the map (by name suffix). */
	TArray<FString> LightLevels() const;
	TArray<FString> DressLevels() const;
	/** The requested light / dress sublevels are loaded and visible (and the old light preset is gone). */
	bool PresetsSettled() const;
	/** br.map.Info lines. */
	void Describe(TArray<FString>& Out) const;

	/** Applied at OnWorldBeginPlay instead of the profile defaults (set by the campaign travel for the next world). */
	static void SetNextWorldEnv(const FString& Map, const FString& Light, const TArray<FString>& Dress, const FString& Post);
	static void ClearNextWorldEnv();

private:
	ULevelStreaming* FindSub(const FString& Suffix) const;
	void FinishLightSwap();

	FString WantLight;
	FString OldLight;            // the preset being replaced (unloaded once WantLight is visible)
	bool bLightPending = false;  // also true for a direct load with no previous preset
	TSet<FString> DressOn;
	FString PendingPost;         // teleport the player there once the character stands (br.map.Travel ... <post>)
	double PostT0 = -1.0;
	bool bBegun = false;
};
