// BRCampaignTravel.h — W14 CORE (2026-12-11): missions on their own maps.
//
// UBRCampaignTravel (game instance subsystem: survives the map change) moves the game between maps behind a loading screen:
//   - a mission whose "map" / env (lighting, dress) differs from the current world: FBRCampaignRuntime::Start routes here;
//     the current mode ends (loadout restored), the next map opens with the env streamed before its first frame, the mission
//     is COMMITTED in the new world (attempt counted once, "campaign" mode started) and HELD (spawns pump, clock stopped)
//     until the world is ready: streaming settled, layout spawned, warm-up done, the mission's spawn queue empty (max 30 s);
//   - back to the menu map (Range_Main) from a mission map: Main menu / Campaign root / a briefing (UBRGameFlowSubsystem::Go
//     routes those screens here; the menu map's flow opens the pending screen instead of its start screen);
//   - br.map.Travel <map> [post].
// The loading screen: MoviePlayer during LoadMap when the module is linked (Build.cs "MoviePlayer"), plus a Slate overlay on the
// game viewport from the click until the world is ready (it survives LoadMap).
// Also the session's -BRScript runner (lines "<world seconds> <console cmd>"; "@map [ShortName]" starts a segment timed from
// the next loaded world; -BRScriptWorld = the old per-world runner in UBRShotSubsystem).
// Rollback: br.campaign.Travel 0 = missions ignore "map" / "env.lighting" / "env.dress" and run on the current map; screens
// are never routed. Log prefix BRTRAVEL.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "UI/BRGameFlowSubsystem.h"
#include "BRCampaignTravel.generated.h"

class FJsonObject;
class SWidget;
class STextBlock;

/** Where a mission runs: its map, post and environment (mission keys "map", "post", "env.lighting", "env.dress"). */
struct BALLISTICRANGEUE_API FBRMissionMapPlan
{
	FString Map;              // short name (default: the menu map, Range_Main)
	FString MapPath;          // package path
	FString Post;             // "" = the bench frame (W13 behaviour)
	FString Light;            // the light preset (default: the profile's lighting.default; "" = the map has none)
	TArray<FString> Dress;    // dress variants streamed with the mission
	FString Title;            // the map's title (loading screen)
};

UCLASS()
class BALLISTICRANGEUE_API UBRCampaignTravel : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()

public:
	static UBRCampaignTravel* Get(const UObject* WorldContext);
	/** br.campaign.Travel (default 1). */
	static bool Enabled();
	/** A travel is under way (from the click until the new world is ready). */
	static bool IsTravelling();
	/** The old world is being left (modes must not restart Free Range). */
	static bool IsLeaving();
	/** W's mission is held behind the loading screen (spawns pump, mission clock and phases wait). */
	static bool IsHolding(const UWorld* W);
	/** The initial menu waits for a command-line mission to start or be refused. */
	bool IsBootMissionPending() const { return !bBootDone && !BootMission.IsEmpty(); }

	/** The mission's map plan. false + OutErr: unknown map / post / preset (the validator reports the same). */
	static bool PlanFor(const TSharedPtr<FJsonObject>& Mission, FBRMissionMapPlan& Out, FString* OutErr = nullptr);
	/** W is not on the plan's map, or its light / dress differ. */
	static bool NeedsTravel(UWorld* W, const FBRMissionMapPlan& Plan, FString* OutWhy = nullptr);
	/** W is a mission map (a profile that is not the menu map) and screens there route back to the menu map. */
	static bool ShouldReturnToMenu(const UWorld* W);

	bool TravelForMission(UWorld* W, FName Mission, bool bForce, const TMap<FName, FString>& Opts, const FBRMissionMapPlan& Plan, const FString& MissionTitle);
	/** Back to the menu map, opening Screen there (Main, Campaign, Briefing of Mission). Repeated calls while leaving update it. */
	bool ReturnToMenu(UWorld* W, EBRScreen Screen, FName Mission);
	bool TravelToMap(UWorld* W, const FString& ShortName, const FString& Post);
	/** The menu map's flow asks once for the screen to open (true = handled; Screen None = play). */
	bool TakeReturnScreen(const UWorld* W, EBRScreen& OutScreen, FName& OutMission);

	// UGameInstanceSubsystem
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	// FTickableGameObject (ticks every frame, also while paused and during the leave frames)
	virtual void Tick(float DeltaTime) override;
	virtual ETickableTickType GetTickableTickType() const override { return IsTemplate() ? ETickableTickType::Never : ETickableTickType::Always; }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRCampaignTravel, STATGROUP_Tickables); }
	virtual UWorld* GetTickableGameObjectWorld() const override { return nullptr; }

	void Describe(TArray<FString>& Out) const;

private:
	enum class EKind : uint8 { None, Mission, Menu, Map };
	enum class EState : uint8 { Idle, Leaving, Loading, Arrived };
	struct FReq
	{
		EKind Kind = EKind::None;
		FName Mission;
		bool bForce = false;
		TMap<FName, FString> Opts;
		FBRMissionMapPlan Plan;
		EBRScreen Screen = EBRScreen::None;
		FName ScreenMission;
		FString Title, Sub;
	};
	bool Begin(UWorld* W, FReq&& R);
	void OnPreLoadMap(const FString& MapName);
	void OnPostLoadMap(UWorld* W);
	void TickArrived(UWorld* W);
	void Finish(const TCHAR* Why);
	void ShowOverlay(bool bOn);
	void SetStatus(const FString& S);
	TSharedRef<SWidget> MakeLoadingWidget(bool bForMovie);
	void TickBootMission(UWorld* W);
	// -BRScript runner
	void LoadScript();
	void TickScript(UWorld* W);

	EState State = EState::Idle;
	FReq Req;
	FReq Pending;                 // a return screen waiting for the menu map's flow
	bool bPendingScreen = false;
	int32 LeaveFrames = 0;
	double T0 = 0.0, ArriveT = 0.0, LoadEndT = 0.0;
	TWeakObjectPtr<UWorld> FromWorld, ToWorld;
	bool bCommitted = false;
	TWeakObjectPtr<class APlayerController> InputPc;   // move / look input ignored while a mission is held
	FString LastStatus;
	TSharedPtr<SWidget> Overlay;
	TSharedPtr<STextBlock> StatusText;
	FDelegateHandle HPre, HPost;
	// -BRMission=<id>
	FString BootMission;
	bool bBootDone = false;
	// script runner
	struct FLine
	{
		double T = 0.0;
		FString Cmd;
		bool bLoad = false;   // timed from the world's begin play ("@load"); else from the end of the loading screen ("@ready")
	};
	struct FSegment
	{
		FString Map;     // "" = the first world
		TArray<FLine> Lines;
	};
	TArray<FSegment> Script;
	int32 ScriptSeg = -1;            // the segment running in ScriptWorld
	TWeakObjectPtr<UWorld> ScriptWorld;
	bool bScriptOn = false;
	bool ScriptActive = false;       // ScriptWorld runs segment ScriptSeg
	double ScriptLoadT0 = 0.0;       // world time the segment started (its world's begin play; 0 for the first world)
	double ScriptReadyT0 = -1.0;     // world time the loading screen went (-1: still up)
};
