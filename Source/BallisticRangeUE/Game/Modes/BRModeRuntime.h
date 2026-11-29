// BRModeRuntime.h — W6 MODES: one running range mode (plain C++ object owned by UBRModeSubsystem). Each mode is a subclass
// in its own Game/Modes/BRMode*.cpp and registered in BRModeSubsystem.cpp. Everything a mode shows goes through Hud() /
// Prompt() / BuildResult(); everything it needs from the game arrives as OnShotFired / OnShot / OnKey / Tick.
#pragma once

#include "CoreMinimal.h"
#include "Game/BRGameTypes.h"
#include "Game/Modes/BRModeSupport.h"
#include "Weapon/BRShotSubsystem.h"

class UBRModeSubsystem;
struct FKey;

class FBRModeRuntime
{
public:
	FBRModeRuntime(UBRModeSubsystem* InSub, UWorld* InWorld, FName InId, const TMap<FName, FString>& InOpts);
	virtual ~FBRModeRuntime() {}

	/** Spawns the mode's props / moves the player. The layout + range are already reset when this runs. */
	virtual void Begin() = 0;
	/** Removes everything the mode spawned (called before the next mode starts and on EndMode). */
	virtual void End();
	virtual void Tick(float Dt) {}
	virtual void OnShotFired(const FBRShotRequest& Req) {}
	virtual void OnShot(const FBRShotOutcome& Out) {}
	virtual bool OnKey(const FKey& Key) { return false; }
	/** Human setup screen: true = this mode re-planned its humans with Options. */
	virtual bool ApplyHumans(const TMap<FName, FString>& Options) { return false; }
	virtual void Hud(TArray<FBRHudLine>& Out) const = 0;
	virtual FText Prompt() const { return FText::GetEmpty(); }
	/** Test hook (br.mode.Fire): world point of target Index, offset U cm right / V cm up of its centre. */
	virtual bool TestPoint(int32 Index, float UCm, float VCm, FVector& Out) const { return false; }
	/** The run's results (also for a run ended early). false = this mode has no results. */
	virtual bool BuildResult(FBRModeResult& Out) { return false; }

	/** BuildResult + broadcast, once. */
	void Finish();
	bool IsFinished() const { return bFinished; }
	FName GetId() const { return ModeId; }

protected:
	FString O(const TCHAR* Key, const TCHAR* Default = TEXT("")) const;
	double Now() const;
	TArray<FBRHudLine> HeaderLines() const;

	UBRModeSubsystem* Sub = nullptr;
	UWorld* World = nullptr;
	FName ModeId;
	TMap<FName, FString> Opts;
	TArray<TWeakObjectPtr<AActor>> Props;
	FVector2D St = FVector2D::ZeroVector;     // bench xy (the shooting position all ranges are measured from)
	bool bFinished = false;
};

// factories (one per mode, defined in the mode's cpp)
TSharedPtr<FBRModeRuntime> BRMakeFreeMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);
TSharedPtr<FBRModeRuntime> BRMakeDrillMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);
TSharedPtr<FBRModeRuntime> BRMakeLongRangeMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);
TSharedPtr<FBRModeRuntime> BRMakeLabMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);
TSharedPtr<FBRModeRuntime> BRMakeHumansMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);
TSharedPtr<FBRModeRuntime> BRMakeDemolitionMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);
TSharedPtr<FBRModeRuntime> BRMakeZeroingMode(UBRModeSubsystem*, UWorld*, const TMap<FName, FString>&);

/** The mode catalogue (menu order), built from the code + Config/BRData/Modes/*.json. */
void BRBuildModeCatalogue(TArray<FBRModeInfo>& Out);
