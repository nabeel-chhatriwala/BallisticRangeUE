// BRModeSubsystem.h — LEAD wave 6 gameplay contract. OWNER: MODES agent (implements BRModeSubsystem.cpp and anything under
// Game/Modes/). The UI agent lists / starts modes and draws GetHudLines / GetCenterPrompt; the player character forwards
// keys through HandleKey. Signatures below are the contract: ADD-only.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Game/BRGameTypes.h"
#include "BRModeSubsystem.generated.h"

struct FKey;
class FBRModeRuntime;

DECLARE_MULTICAST_DELEGATE_OneParam(FBROnModeFinished, const FBRModeResult& /*Result*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnModeChanged, FName /*NewModeId (NAME_None = none)*/);

UCLASS()
class BALLISTICRANGEUE_API UBRModeSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UBRModeSubsystem* Get(const UObject* WorldContext);

	// MODES (wave 6) additions -------------------------------------------------------------------------------------
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	/** A mode finished its run: logs the result and broadcasts OnModeFinished (modes call this). */
	void NotifyFinished(const FBRModeResult& Result);
	/** Modes: spawn / remove the map's layout objects (melons, tables, binary targets) so a mode gets a clean range. */
	void SetLayoutPresent(bool bOn);
	/** Test helper (br.mode.Fire): the active mode's target point. */
	bool TestPoint(int32 Index, float UCm, float VCm, FVector& Out) const;
	/** The human setup chosen in the Humans screen (empty = the default preset). Free Range reads it when it starts. */
	const TMap<FName, FString>& GetHumanSetup() const { return HumanSetup; }

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRModeSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }

	/** Every mode, in menu order. */
	const TArray<FBRModeInfo>& GetModes() const;

	/** Ends the active mode (no results) and starts Id with the menu's option values (Key -> one of the option's Values).
	 *  Missing keys take the option's Default. Returns false for an unknown id. */
	bool StartMode(FName Id, const TMap<FName, FString>& Options);
	/** Same mode, same options, from the start. */
	void RestartMode();
	/** Ends the active mode. bShowResults: broadcast OnModeFinished with the run so far (e.g. "End run" in the pause menu). */
	void EndMode(bool bShowResults = false);
	FName GetActiveMode() const;
	const TMap<FName, FString>& GetActiveOptions() const;

	/** Mode panel for the HUD (UI polls every frame). Empty = no panel. */
	void GetHudLines(TArray<FBRHudLine>& Out) const;
	/** Big centre prompt ("STANDBY", "Shooter ready", "3", ...); empty = none. */
	FText GetCenterPrompt() const;

	/** Human target setup (menu "Humans" screen): option list + apply (spawns / clears humans for the current mode). */
	const TArray<FBRModeOption>& GetHumanOptions() const;
	void ApplyHumans(const TMap<FName, FString>& Options);

	/** The player character calls this first for its gameplay keys (H, R, ...); true = the mode consumed the key. */
	bool HandleKey(const FKey& Key);

	FBROnModeFinished OnModeFinished;
	FBROnModeChanged OnModeChanged;

private:
	// MODES agent: private state goes here (or in a pimpl under Game/Modes/).
	TSharedPtr<FBRModeRuntime> Active;
	FDelegateHandle ShotFiredH, ShotFinishedH;
	bool bLayoutOn = true;
	bool bBooted = false;
	FName PendingId;
	TMap<FName, FString> PendingOpts;
	TMap<FName, FString> HumanSetup;
	void TeardownActive();
	TArray<FBRModeInfo> Modes;
	TArray<FBRModeOption> HumanOptions;
	TMap<FName, FString> ActiveOptions;
	FName ActiveMode;
};
