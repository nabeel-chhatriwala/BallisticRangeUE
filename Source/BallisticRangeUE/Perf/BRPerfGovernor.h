// WAVE 3 quality governor (declared by LEAD; agent QA owns Perf/** and may ADD members, keeping this public API).
// User (2026-11-27): under heavy destruction it is OK for quality to drop to MEDIUM and the frame rate to 30 FPS - never
// lower. The governor watches smoothed game-thread / render-thread / GPU frame times and steps the scalability groups
// Cinematic(4) -> Epic(3) -> High(2) -> Medium(1) with hysteresis (sg.* set with ECVF_SetByCode, which outranks the
// [SystemSettings] sg.*=4 in DefaultEngine.ini), back up when there is headroom. At the Medium floor it lowers the
// destruction budgets instead (GetBudgetScale < 1: fewer awake bodies / live pieces, earlier dust). Tunables in
// Config/BRData/perf.json. Console: br.perf.* (status, force level, disable).
//
// QA implementation notes (BRPerfGovernor.cpp):
//  - Two tracks, stepped by the measured bottleneck (p90 over a window, never single frames): GPU-bound -> the "gpu"
//    groups (shadows, GI, reflections, post, shading, AA), render/game-thread-bound -> the "cpu" groups (view distance,
//    foliage, effects, landscape). The tracks stay within perf.json maxTrackSplit of each other. GetQualityLevel() =
//    the lower of the two. Below that (both at the Medium floor): an optional screen-percentage step (GPU-bound only),
//    then GetBudgetScale() steps 1 -> 0.25.
//  - Never fights the user: a scalability change it did not make (console sg.* / "scalability N" / a settings menu)
//    pauses it (br.perf.enable 1 resumes). "scalability N" alone is silently ignored by the engine in this project
//    (ECVF_SetByScalability < the ini's ECVF_SetBySystemSettingsIni), so the governor applies that request itself.
//  - Frames while shaders compile (uncooked -game) / while loading are not used for decisions.
//  - Command line: -BRPerf=0 (off), -BRPerfForce=1..4 (pinned level, e.g. benches), -BRPerfBudget=0.25..1, -BRPerfLog.
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRPerfGovernor.generated.h"

class IConsoleVariable;
class FJsonObject;
class SBRPerfNotice;
class UGameViewportClient;
namespace Scalability { struct FQualityLevels; }

UCLASS()
class BALLISTICRANGEUE_API UBRPerfGovernor : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRPerfGovernor, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	static UBRPerfGovernor* Get(const UObject* WorldContext);
	/** Multiplier (0.25 .. 1) for destruction budgets (awake bodies, live pieces, promotions). 1 = full budget. */
	float GetBudgetScale() const;
	/** Current scalability level the governor applied (1 Medium .. 4 Cinematic). */
	int32 GetQualityLevel() const;

	// ─── QA additions ─────────────────────────────────────────────────────────────────────────────────────────────
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	enum class EBottleneck : uint8 { None, Game, Render, Gpu, Stall };
	/** One frame: wall frame time, game thread (GGameThreadTime), render thread (max(GRenderThreadTime, GRHIThreadTime)),
	 *  GPU (RHIGetGPUFrameCycles), all ms. */
	struct FSample
	{
		double T = 0.0;
		float FrameMs = 0.f, GtMs = 0.f, RtMs = 0.f, GpuMs = 0.f;
		bool bExcluded = false;   // shader compiling / loading / settle frame: not used for decisions
		float RhiMs = 0.f;        // W11 STUTTER: RHI thread alone (v2: RtMs = render thread alone; v1: RtMs = max(RT, RHI))
	};
	/** A governor change (level timeline). */
	struct FEvent
	{
		double T = 0.0;          // FPlatformTime::Seconds()
		double WorldT = 0.0;     // world seconds
		int32 GpuLevel = 4, CpuLevel = 4, ScreenPct = 100;
		float Budget = 1.f;
		FString Reason;
	};
	enum ESeries : int32 { SFrame = 0, SGame = 1, SRender = 2, SGpu = 3 };

	/** Automatic stepping on / off (off = levels stay where they are). */
	void SetEnabled(bool bOn);
	bool IsEnabled() const { return bEnabled; }
	/** Pins every managed group to Level (1..4, clamped to the Medium floor) and stops automatic stepping; 0 = automatic. */
	void Force(int32 Level);
	int32 GetForcedLevel() const { return ForcedLevel; }
	/** Pins the budget scale (0.25..1); < 0 = automatic. */
	void ForceBudget(float Scale);
	/** Caps the automatic ladder at Level (1..4; 0 = the start levels), e.g. a Medium-only benchmark. */
	void SetMaxLevel(int32 Level);
	int32 GetMaxLevel() const { return TopLevel; }
	bool IsPausedByUser() const { return bUserPaused; }
	int32 GetGpuLevel() const { return GpuLevel; }
	bool AreCostlyGroupsDown() const { return bCostlyDown; }
	int32 GetCpuLevel() const { return CpuLevel; }
	int32 GetScreenPercent() const { return CurScreenPct; }
	EBottleneck GetLastBottleneck() const { return LastBottleneck; }
	static const TCHAR* BottleneckName(EBottleneck B);
	/** Multi-line status (br.perf.status). */
	FString StatusString() const;
	/** One-line status (on-screen / logs / bench). */
	FString ShortStatus() const;
	const TArray<FEvent>& GetTimeline() const { return Timeline; }
	const FSample& GetLastSample() const { return Last; }
	/** Percentile P (0..100) of Series over the last WindowS seconds (decision frames only unless bAll); -1 = no data. */
	float WindowPercentile(int32 Series, float P, float WindowS, bool bAll = false) const;
	/** Whether the GPU timer produced data in this session (false under -nullrhi). */
	bool HasGpuTiming() const { return bGpuTiming; }

private:
	struct FCfg
	{
		bool bEnabled = true;
		float DownMs = 1000.f / 30.f;
		float DownPct = 90.f;
		float DownWindowS = 2.f;
		float ExplainFrac = 0.7f;
		float PanicMs = 50.f;
		float PanicWindowS = 1.f;
		float HitchMs = 250.f;            // single frames slower than this (loading / PSO / GC stalls) are not used for decisions
		float JumpRatio = 1.6f;           // p90 >= JumpRatio x down.ms: both tracks down in ONE change (every switch costs a hitch)
		float FloorRatio = 2.5f;          // p90 >= FloorRatio x down.ms: straight to the Medium floor in one change
		float UpMs = 22.f;
		float UpPct = 90.f;
		float UpWindowS = 10.f;
		float ProbationS = 20.f;
		float MaxBackoff = 8.f;
		float BackoffResetS = 120.f;
		float SettleS = 2.f;
		float EvalHz = 4.f;
		float WarmupS = 8.f;
		int32 FloorLevel = 1;
		int32 MaxTrackSplit = 1;
		TArray<FString> GpuGroups, CpuGroups;
		TArray<FString> CostlyGroups;      // switching them stalls the render thread ~0.5-1.3 s: one bundled change, rare up
		float CostlyUpHoldS = 60.f;
		float CostlyMinGapS = 30.f;       // a costly step up waits this long after the previous costly change AND the last level change
		// (LEAD 11-28, idle oscillation floor <-> Cinematic every 3.5 min, +0.15-0.3 GB commit per round trip)
		float CostlyProbationS = 60.f;    // a step down within this long after a costly step up = that step failed (it is undone first)
		float CostlyMaxHoldS = 1800.f;    // cap of the costly backoff: hold = costlyHoldS x 2^failures
		float CostlyResetS = 300.f;       // failures forgotten after the costly level held this long with no step down
		float CostlySettleS = 5.f;        // frames this long after a costly change do not count for p90 down decisions (panic still does)
		float LevelMemoryS = 600.f;       // a costly level whose measured p90 was over budget is not retried for this long ...
		float LevelHeadroomRatio = 0.8f;  // ... unless the current p90 is below this x the p90 measured just before that failed step up
		// commit headroom (LEAD 11-28: the user's game died of "paging file too small" right after "up (costly groups back)")
		float MinFreeCommitGB = 6.f;      // no step up into the costly bundle / Cinematic below this free system commit
		float PanicFreeCommitGB = 3.f;    // below this: straight to the Medium floor bundle + budget cap (if bMemPanicDown)
		float PanicRecoverS = 20.f;       // panic ends after free commit stayed >= MinFreeCommitGB this long
		float PanicBudget = 0.5f;         // destruction budget cap while in commit panic
		bool bMemPanicDown = true;
		float MemLogS = 60.f;             // "BRPERF mem" trend line every N s (0 = off)
		TArray<int32> FloorScreenPct;     // GPU-bound steps at the floor, e.g. [100, 87]
		TArray<float> BudgetSteps;        // e.g. [1, 0.75, 0.5, 0.35, 0.25]
		bool bGtBudgetFirst = false;
		bool bIgnoreCompiling = true;
		bool bHonourScalability = true;
		bool bRestoreOnExit = true;
		bool bOnScreen = true;
		float OnScreenS = 3.f;
		bool bNoticeGame = true;          // onScreenStyle "game": the game-styled Slate notice; "debug": the engine debug message
		// render cvars set (SetByCode) while the costly bundle is at the Medium floor, restored above it (QA config search 11-28:
		// the global distance field's updates are the Medium render-thread tail; e.g. r.AOGlobalDistanceField 0)
		TArray<TPair<FString, FString>> FloorCvars;
		float StatLogS = 0.f;
		// tail trigger (LEAD after F1: the 1 % low misses 30 FPS while p90 is fine): when the slow tail of the frame-time
		// distribution over TailWindowS exceeds TailMs, shrink the destruction budget first, then (budget at its minimum) the
		// costly quality bundle. Recovery (any step up) waits until the tail is under TailUpMs over TailUpWindowS.
		bool bTail = true;
		bool bTailLow1 = true;            // statistic: true = mean of the worst 1 % of frames (what "1 % low" reports), false = percentile TailPct
		float TailPct = 99.f;
		float TailMs = 40.f;
		float TailWindowS = 10.f;
		float TailUpMs = 30.f;
		float TailUpWindowS = 20.f;
		int32 TailMinFrames = 200;        // fewer usable frames in the window: no tail decision (the worst 1 % of 200 = 2 frames)
		bool bTailQuality = true;         // budget at its minimum and the tail still over: step the costly bundle down
		// ─── W11 STUTTER: policy v2 (perf.json "policy": "v2"; "v1" = the wave-3 behaviour above, unchanged) ──────────
		// The user's session 11-29: Cinematic -> Medium in ~2 min, mostly through game-thread spikes right after shots that the
		// GPU groups cannot fix, each costly switch a 1-2 s render-thread stall. v2: game-thread-bound -> destruction budget
		// only; render-thread-bound -> the cheap draw-call groups (renderThreadGroups) only; GPU-bound -> TSR dynamic
		// resolution first (dynamicRes), then the cheap GPU groups, the costly bundle last. A down step needs the frame p90
		// over budget for down.sustainS as well as down.windowS; automatic levels never climb above autoMaxLevel.
		bool bV2 = true;
		int32 AutoMaxLevel = 3;            // automatic top (Epic); br.perf.force / the settings menu can still pin 4
		float SustainS = 5.f;
		TArray<FString> RtGroups;          // render-thread-bound steps (draw calls): view distance, foliage, landscape
		bool bDynRes = true;
		float DynResBudgetMs = 22.2f;      // GPU frame budget of the engine's dynamic resolution (45 fps)
		float DynResMinPct = 67.f;
		float DynResMaxPct = 100.f;
		float DynResMinFrac = 0.70f;       // GPU-bound quality steps wait until dynamic resolution is below this fraction
		float UpGpuFracMin = 0.97f;        // GPU groups / the costly bundle come back only with dynamic resolution at >= this
		bool bExcludePause = true;         // frames that span a pause (menus / chat) are not samples or hitches
		bool bHideScreenMessages = true;   // no engine debug text on screen (VSM overflow etc.; still logged)
		float CostlyDownSeverity = 1.35f;  // v2: the costly bundle steps down only at frame p90 >= this x down.ms (both windows)
		float CostlyUpHoldV2S = 300.f;     // v2: and comes back no sooner than this after the last costly change / step down
	};
	struct FGroup
	{
		FString Name;                     // e.g. ShadowQuality (cvar sg.ShadowQuality)
		IConsoleVariable* CVar = nullptr;
		int32 Start = 4;                  // level at startup (cap)
		int32 Applied = 4;                // last value we set / adopted
		uint32 OkPri = 0;                 // highest SetBy priority that is ours / adopted (higher = a manual setting)
		bool bGpu = true;
		bool bCostly = false;
	};

	void LoadConfig(bool bForce);
	void CaptureStart();
	void Evaluate(double Now);
	bool StepDown(EBottleneck B, const FString& Why, float Severity = 1.f);
	bool StepUp(const FString& Why);
	void ApplyLevels(const FString& Reason);
	void SetGroup(FGroup& G, int32 Value, bool bOverridePriority);
	void SetScreenPct(int32 Percent, bool bOverridePriority);
	bool DetectManualChange();
	void OnScalabilityChanged(const Scalability::FQualityLevels& Levels);
	void ClearWindow(double Now);
	bool WorldSettled() const;
	/** In-game notice of a level change (Title e.g. "QUALITY  MEDIUM", Sub e.g. "AUTO  /  DEBRIS BUDGET 75 %"). */
	void Announce(const FString& Title, const FString& Sub, bool bChange);
	/** The notice widget on this world's game viewport (created on first use; none without a game viewport / Slate). */
	SBRPerfNotice* EnsureNotice();
	/** Floor render bundle (Cfg.FloorCvars) on / off; remembers and restores the values it replaced. */
	void ApplyFloorCvars(bool bOn);
	int32 BudgetIndexOf(float Scale) const;
	static float Pct(TArray<float>& V, float P);
	/** Tail statistic of the usable frames in the trailing window (mean of the worst 1 %, or percentile TailPct); -1 if none. */
	float TailValue(double Now, float WindowS, int32& OutFrames) const;
	bool TailStepDown(const FString& Why);

	FCfg Cfg;
	FDateTime CfgStamp;
	double CfgCheckT = -1.0;
	TArray<FGroup> Groups;
	TArray<FSample> Samples;          // trailing ~12 s
	FSample Last;
	TArray<FEvent> Timeline;
	FDelegateHandle ScalabilityHandle;
	IConsoleVariable* ScreenPctVar = nullptr;
	int32 StartScreenPct = 100;
	int32 CurScreenPct = 100;
	int32 ScreenStep = 0;             // index into Cfg.FloorScreenPct
	int32 GpuLevel = 4, CpuLevel = 4;
	int32 TopLevel = 4;
	int32 StartTop = 4;               // top level captured at startup
	int32 CapLevel = 0;               // SetMaxLevel / -BRPerfMax (0 = none)
	int32 BudgetIdx = 0;
	bool bCostlyDown = false;         // costly groups below the top level (at CostlyLevel)
	int32 CostlyLevel = 4;            // level of the costly groups while bCostlyDown (they climb one level at a time)
	int32 CostlyFailures = 0;         // costly step ups undone within probation (exponential hold)
	double LastCostlyUpT = -1e9;      // last costly step UP (probation)
	int32 LastCostlyUpFrom = 0;       // costly level it came from (undo target)
	float SteadyP90[5] = {-1.f, -1.f, -1.f, -1.f, -1.f};      // last measured p90 at each costly level (ms)
	double SteadyT[5] = {-1e9, -1e9, -1e9, -1e9, -1e9};
	float SteadyBaseP90[5] = {-1.f, -1.f, -1.f, -1.f, -1.f};  // p90 just before the step up to that level
	float LastUpP90 = -1.f;           // p90 of the up window that triggered the current StepUp
	bool bCostlySkipLogged = false;
	int32 CostlyNow() const { return ForcedLevel > 0 ? ForcedLevel : bCostlyDown ? FMath::Min(CostlyLevel, TopLevel) : TopLevel; }
	void CostlyToFloor(double Now);
	float CostlyHold() const;
	double LastCostlyT = -1e9;
	float BudgetScale = 1.f;
	float ForcedBudget = -1.f;
	int32 ForcedLevel = 0;
	bool bEnabled = true;
	bool bUserPaused = false;
	bool bCaptured = false;
	bool bApplying = false;
	bool bChanged = false;            // we modified a cvar (restore on exit)
	bool bGpuTiming = false;
	bool bLog = false;
	EBottleneck LastBottleneck = EBottleneck::None;
	EBottleneck LastDownBottleneck = EBottleneck::None;
	double StartT = 0.0, LastTickT = 0.0, LastEvalT = 0.0, LastChangeT = -1e9, LastUpT = -1e9, LastDownT = -1e9, LastStatT = 0.0, LastNoteT = -1e9;
	float UpHoldMul = 1.f;
	double CompilingSinceT = -1.0;
	double ReadySinceT = -1.0;        // world in play, no streaming level pending, no async loading (warm-up counts from here)
	int32 Hitches = 0;
	int32 Changes = 0;
	TSharedPtr<SBRPerfNotice> Notice;
	TMap<FString, FString> FloorSaved;   // cvar -> value before the floor bundle
	// commit headroom
	float FreeCommitGB = -1.f;        // last sample (-1 = unknown / not Windows)
	float ProcCommitGB = -1.f;
	double LastMemT = -1e9;
	double LastMemLogT = -1e9;
	bool bUpBlocked = false;          // "up blocked" logged for the current episode
	bool bMemPanic = false;
	double MemOkSinceT = -1.0;
	void SampleMemory(double Now);
	/** true when free commit is known and below Cfg.MinFreeCommitGB (logs once per episode). */
	bool UpBlockedByCommit(const TCHAR* What);
	bool bFloorCvarsOn = false;
	TWeakObjectPtr<UGameViewportClient> NoticeVp;
	double LastTailT = -1e9;          // last tail-triggered step down
	int32 TailSteps = 0;
	float LastTail = -1.f;            // last evaluated tail value (status)
	// ─── W11 STUTTER (policy v2) ───────────────────────────────────────────────────────────────────────────────────────
	bool StepDownV2(EBottleneck B, const FString& Why, float Severity);
	bool StepUpV2(const FString& Why, float GtP90, float RtP90, float GpuP90);
	/** Engine dynamic resolution on (SetByCode r.DynamicRes.*) per Cfg; off restores what it replaced. */
	void ApplyDynRes(bool bOn);
	/** Current primary resolution fraction of the engine's dynamic resolution (1 = native, -1 = off / unknown). */
	float DynResFraction() const;
	int32 AutoTop() const { return Cfg.bV2 ? FMath::Clamp(FMath::Min(TopLevel, Cfg.AutoMaxLevel), Cfg.FloorLevel, 4) : TopLevel; }
	TMap<FString, FString> DynResSaved;
	bool bDynResOn = false;
	double LastPauseRealT = -1.0;     // world real - unpaused time at the last tick (pause detection)
	int32 PauseFrames = 0;
	bool bScreenMsgsHidden = false;
	float LastDownGpuP90 = -1.f;      // W12 STUTTER: GPU p90 of the last v2 down decision
};
