// W11 STUTTER: asset warm-up behind the title menu (Perf/** owner). The uncooked -game loads every asset on first use with a
// synchronous FlushAsyncLoading on the game thread: the user's session (play.log 11:16-11:24) froze 0.6-1.1 s on the first
// switch to the m700 / ar15 / m82, 0.28 s on the first katana draw, 0.4 s on the first .50 casing, 0.3-0.8 s on a respawn.
// This subsystem async-loads those packages right after the world begins play (title menu / first seconds, which the
// player does not play through), keeps them resident (no GC -> no reload), and logs every sync load that still happens in
// play ("BRWARM sync load <pkg>"), so the list can be completed: those names are remembered in
// Saved/BRPerf/warmup_learned.json and warmed from the next start on.
// Tunables: Config/BRData/perf.json "warmup" (enabled, folders, classes, packages, maxInFlight, learn, logSyncLoads).
// Rollback: perf.json warmup.enabled false, or br.perf.Warmup 0 / -BRWarmup=0 (no loads, no logging).
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRPerfWarmup.generated.h"

UCLASS()
class BALLISTICRANGEUE_API UBRPerfWarmup : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRPerfWarmup, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool IsTickableWhenPaused() const override { return true; }   // keep loading while the title / pause menu shows
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	static UBRPerfWarmup* Get(const UObject* WorldContext);
	/** One-line status (br.perf.warm.status). */
	FString StatusString() const;
	bool IsDone() const { return bDone; }
	bool IsActive() const { return bActive; }   // W14 CORE: the warm-up runs on this world (campaign travel waits for IsDone)

private:
	void LoadCfg();
	void BuildQueue();
	void Pump();
	void OnSyncLoad(const FString& PackageName);
	void SaveLearned();

	struct FCfg
	{
		bool bEnabled = true;
		float StartDelayS = 0.5f;
		int32 MaxInFlight = 12;
		bool bLearn = true;
		bool bLogSync = true;
		int32 MaxLearned = 1500;
		float LearnAfterS = 15.f;      // sync loads in the first seconds after begin play are the level's own start-up loads
		bool bPrewarmCaptures = true;  // W12 STUTTER: render each idle scene capture (the scope) once in the start-up frames
		int32 PrewarmCaptureFrame = 30;   // W12 STUTTER: ... at this engine frame
		TArray<FString> Folders;
		TArray<FString> Classes;
		TArray<FString> Packages;
		TArray<FString> Exclude;
	} Cfg;

	/** Everything the warm-up loaded, held for the session (the GC would otherwise drop it and the next use loads again). */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UObject>> Keep;

	TArray<FName> Queue;               // packages still to request
	TSet<FName> Requested;
	int32 InFlight = 0;
	int32 Loaded = 0, Failed = 0, AlreadyIn = 0;
	double BeginT = -1.0, StartT = -1.0, DoneT = -1.0;
	float CommitStartGB = -1.f;
	bool bStarted = false, bDone = false, bActive = false;
	FDelegateHandle SyncHandle;
	TMap<FString, int32> Learned;      // package -> sync loads seen (this + earlier sessions)
	bool bLearnedDirty = false;
	int32 SyncLoadsInPlay = 0;
	bool bCapturesWarmed = false;   // W12 STUTTER
	FString LastSyncName;
	double LastSyncT = -1.0;
	double LastSaveT = -1e9;
};
