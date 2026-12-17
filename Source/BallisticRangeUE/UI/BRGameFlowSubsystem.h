// BRGameFlowSubsystem.h + UBRSettingsSubsystem — LEAD wave 6 gameplay contract. OWNER: UI agent (implements the .cpp files,
// the Slate menus / game HUD overlay under UI/, input mode switching, pause). MODES and ARMORY call the small API below.
// Signatures are the contract: ADD-only.
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Subsystems/WorldSubsystem.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Game/BRGameTypes.h"
#include "BRGameFlowSubsystem.generated.h"

UENUM()
enum class EBRScreen : uint8
{
	None,          // playing, no menu
	Main,          // title / main menu (game start)
	Modes,         // mode select + options + briefing
	Loadout,       // guns, optics, ammo, zero
	Humans,        // human target setup
	Settings,
	Controls,      // key reference
	Pause,
	Results,
	// LEAD wave 13 CAMPAIGN (ADD-only; owner of the screens: W13 UI)
	Campaign,      // chapter select, difficulty, continue / new campaign, intel
	Briefing,      // mission dossier, objectives, voiced briefing, Begin
	Debrief,       // after-action report: grade, rulings, story, unlocked intel, next mission
	MissionFailed, // fail reason, Retry / Briefing / Campaign
	Codex,         // intel files
	Ending,        // the campaign epilogue
};

class SBRMenu;
class SBRGameHud;
class FBRMenuInput;
class ACameraActor;

DECLARE_MULTICAST_DELEGATE_OneParam(FBROnScreenChanged, EBRScreen /*Screen*/);
DECLARE_MULTICAST_DELEGATE(FBROnSettingsChanged);

UCLASS()
class BALLISTICRANGEUE_API UBRGameFlowSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UBRGameFlowSubsystem* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRGameFlowSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }

	/** Shows a screen (game input off, mouse cursor on); EBRScreen::None returns to play. */
	void Open(EBRScreen Screen);
	EBRScreen GetScreen() const { return Screen; }
	bool IsMenuOpen() const { return Screen != EBRScreen::None; }

	/** Results screen for a finished mode run. */
	void ShowResults(const FBRModeResult& Result);
	/** Short message at the top of the screen (replaces the character's Msg for game-flow messages). */
	void Toast(const FText& Text, float Seconds = 3.0f);

	FBROnScreenChanged OnScreenChanged;

	// ── UI internals (menu widgets / console / input pre-processor call these; not part of the cross-agent contract) ────────
	/** False in automation runs (-BRScript -BRDestTest -BRLab -nullrhi -unattended -BRNoMenu -ExecCmds ...) unless -BRMenuTest / -BRMenu=<screen> forces it. */
	bool IsUiEnabled() const { return bUiEnabled; }
	/** -BRMenuTest: the screens fall back to demo data when the MODES / ARMORY lists are still empty. */
	bool IsDemo() const { return bDemo; }
	/** Opens Screen on top of the current one (Back returns). */
	void Push(EBRScreen NewScreen);
	/** One screen back: stack, else resume play (Pause / sub-screens) or nothing (Main). */
	void Back();
	void CloseMenu() { Open(EBRScreen::None); }
	/** Pause menu -> Main menu: ends the mode, unpauses, fly-by again. */
	void GoMainMenu();
	void QuitGame();
	const FBRModeResult& GetLastResult() const;
	bool HandleMenuKey(const FKey& Key);
	bool CanOpenPause() const;
	SBRMenu* GetMenu() const { return Menu.Get(); }
	SBRGameHud* GetHud() const { return Hud.Get(); }
	bool InMainFlow() const { return bMainFlow; }
	/** Menu is up but the world is not paused (-BRMenuTest: scripts keep running). */
	void SetNoPause(bool bIn) { bNoPause = bIn; }
	void SetDemoPrompt(const FString& P) { DemoPrompt = P; }
	FString DebugState() const;
	void TestPause(float RealSeconds);

private:
	void EnsureWidgets();
	void Go(EBRScreen NewScreen);
	void EnterFlyBy();
	void LeaveFlyBy();
	void UpdateFlyBy(float Dt);
	void SetInputForMenu(bool bMenu);
	void ApplyPause(EBRScreen S);
	void OnModeFinished(const FBRModeResult& Result);
	void UpdateHud(float Dt);

	EBRScreen Screen = EBRScreen::None;
	TArray<EBRScreen> Stack;
	TSharedPtr<SBRMenu> Menu;
	TSharedPtr<SBRGameHud> Hud;
	TSharedPtr<FBRMenuInput> InputProc;
	TWeakObjectPtr<ACameraActor> FlyCam;
	TWeakObjectPtr<AActor> HiddenPawn;
	FBRModeResult LastResult;
	FDelegateHandle ModeFinishedHandle;
	bool bUiEnabled = false;
	bool bDemo = false;
	bool bMainFlow = false;
	bool bPausedByUs = false;
	bool bNoPause = false;
	bool bAutoOpened = false;
	bool bHudWasShown = true;
	bool bWidgetsAdded = false;
	bool bKeyHintShown = false;   // LEAD: first-play key hint toast
	int32 WaitFrames = 0;
	float FlyT = 0.f;
	FVector FlyOrigin = FVector::ZeroVector;
	FVector FlyFwd = FVector::ForwardVector;
	float Fps = 60.f;
	double LastTickMs = 0.0;
	FString StartScreenName;
	FString DemoPrompt;
};

UCLASS()
class BALLISTICRANGEUE_API UBRSettingsSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	static UBRSettingsSubsystem* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	virtual void Deinitialize() override;

	const FBRSettings& GetSettings() const { return Settings; }
	/** Stores, saves (Saved/BRData/settings.json), applies engine-side settings (quality, volume), broadcasts. */
	void SetSettings(const FBRSettings& NewSettings);

	// ── UI additions (ADD-only) ──────────────────────────────────────────────────────────────────────────────────────────
	/** Window / resolution preferences (persisted in settings.json "display"; applied through UGameUserSettings). */
	struct FDisplayPrefs
	{
		int32 ResX = 0, ResY = 0;     // 0 = leave the engine's current resolution
		int32 WindowMode = -1;        // EWindowMode: 0 fullscreen, 1 windowed fullscreen, 2 windowed; -1 = leave
		int32 VSync = -1;             // -1 leave, 0 off, 1 on
	};
	const FDisplayPrefs& GetDisplay() const { return Display; }
	void SetDisplay(const FDisplayPrefs& Prefs);
	/** Pushes the engine-side settings (quality through the perf governor, volumes) into World. No-op in automation runs. */
	void ApplyToWorld(UWorld* World);
	void ResetToDefaults();
	/** Resolution / window mode at game start (skipped when the command line sets one). */
	void ApplyDisplayAtStart();
	/** Writes settings.json now (otherwise a short debounce after the last change). */
	void FlushSave();
	/** True when this run is automation / a test (settings stay at the defaults and nothing is saved or applied). */
	static bool IsAutomationRun();

	FBROnSettingsChanged OnSettingsChanged;

private:
	void Load();
	void ScheduleSave();
	void ApplyAudio();
	FBRSettings Settings;
	FDisplayPrefs Display;
	int32 AppliedQuality = -2;
	bool bAutomation = false;
	bool bDirty = false;
	FTSTicker::FDelegateHandle SaveTicker;
};
