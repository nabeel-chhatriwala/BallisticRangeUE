// BRCampaignRuntime.h — W13 CORE: the campaign's private runtime (UBRCampaignSubsystem's pimpl) and the "campaign" range
// mode (FBRCampaignMission: the mission interpreter for Config/BRData/Campaign/missions/*.json, SCHEMA.md).
//   FBRCampaignRuntime  data (campaign.json, missions, dialogue ids), progress (Saved/BRData/campaign.json), flags, codex,
//                       endings, the screen API helpers; owned by UBRCampaignSubsystem::Runtime.
//   FBRCampaignMission  one running mission (FBRModeRuntime, owned by UBRModeSubsystem): actors, phases / actions /
//                       conditions, objectives, timers, qualification courses, the use-of-force judgment, the end flow.
// Log lines are prefixed BRCAMPAIGN.
#pragma once

#include "CoreMinimal.h"
#include "Campaign/BRCampaignTypes.h"
#include "Campaign/Runtime/BRCampaignCond.h"
#include "Dom/JsonObject.h"
#include "Game/Modes/BRModeRuntime.h"
#include "Human/BRHostileComponent.h"

class UBRCampaignSubsystem;
class UBRModeSubsystem;
struct FStreamableHandle;
class ABRHumanTarget;
class FBRCampaignMission;
class FJsonValue;

DECLARE_LOG_CATEGORY_EXTERN(LogBRCampaignCore, Log, All);

class FBRCampaignRuntime
{
public:
	explicit FBRCampaignRuntime(UBRCampaignSubsystem* InOwner);

	/** The runtime of World's campaign subsystem (null outside play). */
	static FBRCampaignRuntime* Of(const UObject* WorldContext);
	UBRCampaignSubsystem* Owner = nullptr;
	UWorld* GetWorld() const;

	// ── data (Config/BRData/Campaign) ───────────────────────────────────────────────────────────────────────────────
	static FString Dir();
	/** campaign.json (reloaded when the file changes). Never null (empty object if missing). */
	TSharedPtr<FJsonObject> Campaign();
	/** missions/<id>.json, read fresh (hot reload at every start). Null + OutErr if missing / invalid. */
	TSharedPtr<FJsonObject> LoadMission(FName Id, FString* OutErr = nullptr) const;
	/** Cached by mtime (screens poll). */
	TSharedPtr<FJsonObject> MissionCached(FName Id);
	TArray<FName> ChapterIds();
	struct FLineInfo
	{
		FName Speaker;
		FString Channel;
		FString Text;
		FString File;
	};
	/** dialogue.json, then every dialogue_*.json except dialogue_audio.json, in name order (later ids replace). */
	const TMap<FName, FLineInfo>& Lines();
	/** Every missions/*.json file name (with extension), sorted. */
	TArray<FString> MissionFiles() const;
	TSharedPtr<FJsonObject> ScoreConfig(const TSharedPtr<FJsonObject>& Mission);

	// ── progress (Saved/BRData/campaign.json) ───────────────────────────────────────────────────────────────────────
	static FString SavePath();
	void LoadSave();
	void WriteSave();
	TSharedPtr<FJsonObject> Save;
	TSharedPtr<FJsonObject> MissionSave(FName Id, bool bCreate);
	TSharedPtr<FJsonObject> FlagsObj();
	FString PersistedFlag(const FString& Key) const;
	void SetPersistedFlag(const FString& Key, const FString& Value);
	bool IsCompleted(FName Id);
	bool IsUnlocked(FName Id);
	int32 Difficulty() const;
	/** Campaign totals: the sum of each completed mission's stored run totals. */
	TMap<FString, double> Totals();
	/** Codex: campaign.json "codex" + every mission's "codex" (later ids replace). */
	void GatherCodex(TArray<TSharedPtr<FJsonObject>>& Out);
	bool IsCodexUnlocked(const TSharedPtr<FJsonObject>& Entry);
	void UnlockCodex(const FString& Id);
	TSet<FString> UnlockedCodexIds();
	FBRCodexEntry MakeCodex(const TSharedPtr<FJsonObject>& Entry, bool bUnlocked) const;
	/** First ending of campaign.json "endings" whose "when" holds (progress context). */
	TSharedPtr<FJsonObject> EvalEnding();
	bool FillEnding(FBREndingInfo& Out);
	/** Crash safety: the player's own loadout is kept here while a mission runs (restored at the next start if the game died). */
	void RecoverLoadout();

	// ── conditions in the progress context (briefing variants, codex unlocks, endings) ───────────────────────────────
	bool EvalStatic(const FString& Cond, const FString& Where);
	/** Atoms that do not need a running mission (flag, flags, total, difficulty, true / false). bOk = false: not static. */
	bool EvalStaticAtom(const BRCampaignCond::FAtom& A, bool& bOk, const TMap<FName, FString>* RunFlags);

	// ── mission control ─────────────────────────────────────────────────────────────────────────────────────────────
	FBRCampaignMission* Active = nullptr;
	FName LastMission;
	TMap<FName, FString> LastOpts;
	/** Extra options of the next StartMission (console: phase=, seed=, diff=). */
	TMap<FName, FString> NextExtra;
	/** Route (W14 CORE): a mission on another map / env travels there (UBRCampaignTravel) and commits after the load; else Commit. */
	bool Start(FName Id, bool bForce);
	/** W14 CORE: the start itself (save: started, lastMission, attempts + 1; "campaign" mode) in this world. Extra = NextExtra. */
	bool Commit(FName Id, bool bForce, const TMap<FName, FString>& Extra);
	void SetLastDebrief(const FBRDebriefInfo& D);
	const FBRDebriefInfo& GetLastDebriefRef() const;

	/** Async preload of the assets of every person variant a mission spawns (variants.json + mh_faces.json paths), so the first
	 *  spawn of a variant does not load them synchronously (W13 CORE spawn hitch). Started by GetBriefing and mission Begin. */
	void PreloadMission(FName Id);
	/** true = the preload of Id is complete (or none was needed / possible). */
	bool IsPreloaded(FName Id) const;
	TMap<FName, TSharedPtr<FStreamableHandle>> Preloads;   // the last few missions' handles (keep the assets resident for retries)
	TArray<FName> PreloadOrder;

	/** One BRCAMPAIGN line (log + optional console output). */
	static void Say(FOutputDevice* Ar, const FString& S);

private:
	TSharedPtr<FJsonObject> CampaignJson;
	FDateTime CampaignStamp;
	TMap<FName, FLineInfo> LineMap;
	TMap<FString, FDateTime> LineStamps;
	struct FMissionCache
	{
		FDateTime Stamp;
		TSharedPtr<FJsonObject> J;
		double CheckedAt = -1.0;   // FPlatformTime::Seconds of the last file stat (screens poll: at most 1 stat / s)
	};
	double CampaignCheckedAt = -1.0;
	TMap<FName, FMissionCache> MissionCache;
	double LinesCheckT = -1.0;
};

/** The "campaign" range mode: one running mission. */
class FBRCampaignMission : public FBRModeRuntime
{
public:
	FBRCampaignMission(UBRModeSubsystem* InSub, UWorld* InWorld, const TMap<FName, FString>& InOpts);
	virtual ~FBRCampaignMission() override;

	// FBRModeRuntime
	virtual void Begin() override;
	virtual void End() override;
	virtual void Tick(float Dt) override;
	void TickInner(float Dt);
	virtual void OnShotFired(const FBRShotRequest& Req) override;
	virtual void OnShot(const FBRShotOutcome& Out) override;
	virtual bool OnKey(const FKey& Key) override;
	virtual void Hud(TArray<FBRHudLine>& Out) const override;
	virtual FText Prompt() const override;
	virtual bool TestPoint(int32 Index, float UCm, float VCm, FVector& Out) const override;
	virtual bool BuildResult(FBRModeResult& Out) override { return false; }   // the campaign ends through OnMissionEnded
	// W14 CORE: the travel's loading screen waits for these (UBRCampaignTravel)
	bool HasBegun() const { return bBegun; }
	int32 QueuedSpawns() const { return SpawnQueue.Num(); }

	// ── state for the subsystem / console / UI ──────────────────────────────────────────────────────────────────────
	FName MissionId;
	FText Title;
	bool IsEnded() const { return bEnded; }
	bool IsRunning() const { return bBegun && !bEnded; }
	double MissionTime() const;
	void GetObjectives(TArray<FBRObjective>& Out) const { Out = Objectives; }
	bool GetTimer(FText& OutLabel, float& OutRemaining) const;
	FName ActorNameOf(const AActor* A) const;
	AActor* FindActorByName(FName Name) const;
	EBRCampaignRole RoleOf(const AActor* A) const;
	FString GetFlag(const FString& Key) const;
	void SetRunFlag(const FString& Key, const FString& Value);

	// console / tests
	void ForcePhase(const FString& Id);
	void ForceEnd(bool bSuccess, const FString& Reason);
	void DumpState(FOutputDevice* Ar) const;
	void DumpLedger(FOutputDevice* Ar) const;
	/** Test hook (br.campaign.TestThreat): the threat state of an actor from now on, when HOSTILE's component has none. */
	void SetTestThreat(FName Actor, EBRThreatState S);
	bool AimPoint(FName Actor, float DzCm, FVector& Out) const;
	/** Test helper: a bone of a mission person (e.g. "head"). */
	bool AimBone(FName Actor, FName Bone, FVector& Out) const;

	// ── interpreter types ───────────────────────────────────────────────────────────────────────────────────────────
	struct FZoneRect
	{
		FString Z;
		float U0 = 0, V0 = 0, U1 = 0, V1 = 0;
	};
	struct FActorRt
	{
		FName Name;
		TSharedPtr<FJsonObject> Spec;
		FName SpawnId;
		EBRCampaignRole Role = EBRCampaignRole::None;
		FString Label;
		FName Speaker;
		FName Group;
		bool bAuto = true;
		bool bPerson = false;
		TWeakObjectPtr<AActor> Actor;
		bool bSpawnedOnce = false;
		bool bDespawned = false;                  // removed by the mission (despawn); a vanished actor that was not = destroyed
		bool bQueued = false;                     // a person waiting in the staggered spawn queue (not down, not neutralized)
		bool bReady = false;                      // spawned and built (brain present): deferred actions have been replayed
		uint64 SpawnFrame = 0;
		FString QueueWhere;
		TArray<TSharedPtr<FJsonObject>> Deferred; // actions that targeted it while queued / still building (replayed when ready)
		FVector SpawnPos = FVector::ZeroVector;   // resolved ground point (cm)
		float SpawnYaw = 0.0f;
		// latched / observed
		bool bWasDown = false, bWasNeutralized = false, bWasDead = false, bHitByPlayer = false, bDeathHandled = false, bRuledOnce = false;
		int32 PlayerHits = 0;
		FDelegateHandle HDeath;
		// qualification target geometry (kind 0 = none, 1 paper, 2 steel, 3 plate, 4 any hit on the actor)
		int32 TgtKind = 0;
		FVector Centre = FVector::ZeroVector, N = FVector(-1, 0, 0), R = FVector(0, 1, 0);
		float W = 45.7f, H = 76.2f, D = 30.5f, FallDeg = 0.0f, Fall = 0.0f;
		TArray<FZoneRect> Zones;
		FTransform BaseXf;
		bool bFallen = false;
		int32 TgtHits = 0;
		TWeakObjectPtr<AActor> Post;
	};
	struct FRunner
	{
		TArray<TSharedPtr<FJsonValue>> List;
		int32 Idx = 0;
		double WaitUntil = -1.0;
		bool bWaitLines = false;
		FString WaitCond;
		FString Where;
		bool bPhaseDo = false;
		int32 PhaseGen = 0;
		double SayWaitStart = -1.0;   // a "say" waiting for its world speaker's actor (staggered spawn), max 4 s
	};
	struct FTimerRt
	{
		FName Id;
		FText Label;
		double StartT = 0.0, EndT = 0.0;
		bool bStopped = false, bHidden = false, bDone = false;
	};
	struct FCourseShot
	{
		double FireT = 0.0;
		bool bResolved = false;
		FString Zone = TEXT("M");
		int32 Pts = 0;
		FName Target;
	};
	struct FCourseRt
	{
		FString Id, Label;
		TArray<FString> Targets;
		int32 Rounds = 1;
		float Par = 5.0f;
		bool bBeep = true;
		int32 State = 0;   // 0 standby, 1 live, 2 done
		double StandbyUntil = 0.0, T0 = 0.0, DoneT = 0.0;
		TArray<FCourseShot> Shots;
		int32 Early = 0, Late = 0, Extra = 0, Points = 0;
		bool bFirstHit = false;       // "count": "first_hit": each target scores once
		int32 ReloadAfter = 0;        // > 0: the gun holds this many rounds at the beep (forced reload)
		TSet<FName> Scored;           // first_hit: targets already scored
	};
	struct FSpotterRt
	{
		bool bOn = false;
		TArray<FString> Targets;
		FString Speaker;
		FString Prefix;               // line id prefix, default "<speaker>_bark_"
		bool bToast = true;
	};

private:
	friend class FBRCampaignRuntime;
	FBRCampaignRuntime* Rt() const;
	UBRCampaignSubsystem* Camp() const;

	// setup
	void ParseActors();
	void SpawnActor(FActorRt& A, const FString& Where);
	void DespawnActor(FActorRt& A);
	void SpawnNow(FActorRt& A, const FString& Where);
	void PumpSpawns();
	void CheckReady(FActorRt& A);
	void OpenSpawnWindow(const FString& Where);
	void TrackSpawnPerf();
	void SetupTargetGeometry(FActorRt& A, const FVector& Ground, float Yaw);
	bool ResolvePos(const TSharedPtr<FJsonValue>& V, FVector& OutCm, FString* OutErr, int32 Depth = 0, bool* bOutHasZ = nullptr) const;
	float ResolveFace(const TSharedPtr<FJsonValue>& V, const FVector& From) const;
	/** Ground height (cm) under X, Y ignoring the mission's own actors (bOnProp: stand on them, the old behaviour). */
	float MissionGroundZ(double X, double Y, bool bOnProp, const AActor* Ignore = nullptr, bool bRoof = false, float* OutLandZ = nullptr) const;
	/** Stands a just-spawned actor on MissionGroundZ (its bounds' bottom), like the spawn subsystem's snap without the props. */
	void SnapToMissionGround(AActor* Ac, bool bOnProp, bool bRoof = false) const;
	void ApplyLoadoutJson(const TSharedPtr<FJsonObject>& L);
	void RestorePlayerLoadout();
	FActorRt* FindRt(const FString& Name);
	const FActorRt* FindRt(const FString& Name) const;
	void Select(const FString& Sel, TArray<FActorRt*>& Out);

	// phases / actions
	void EnterPhase(int32 Index, const FString& Why);
	void StartRunner(const TArray<TSharedPtr<FJsonValue>>& List, const FString& Where, bool bPhaseDo);
	void StepRunners();
	/** Runs one action; returns false when the list must pause (wait, wait_lines, wait_until). */
	bool RunAction(FRunner& R, const TSharedPtr<FJsonObject>& Act);
	void ApplyObjective(const TSharedPtr<FJsonObject>& O);
	void SetObjectiveState(const FString& Id, FBRObjective::EState S);
	void StartCourse(const TSharedPtr<FJsonObject>& C);
	void TickCourse();
	void FinishCourse(const FString& Why);
	void RangeReset();

	// conditions
	bool Cond(const FString& Text, const FString& Where);
	bool EvalAtom(const BRCampaignCond::FAtom& A);
	bool IsDownNow(FActorRt& A);
	bool IsNeutralizedNow(FActorRt& A);
	EBRThreatState ThreatAt(const FActorRt& A, double T) const;
	double StatV(const FString& K) const;
	void AddStat(const FString& K, double V) { Stats.FindOrAdd(K) += V; }
	void UpdateLatches();

	// judgment
	void Judge(FActorRt& A, const FBRShotOutcome& O, bool bThrough);
	void ScoreCourseShot(const FBRShotOutcome& O, bool& bScored);
	void OnHostileShotEv(const FBRHostileShot& S);
	void SpotterCall(const FBRShotOutcome& O);
	bool TargetPoint(const FString& Name, FVector& Out) const;
	FString PickLine(const FString& Prefix);
	void OnPlayerHitEv(const FBRPlayerHit& H);

	// end
	void CheckFails();
	void EndMission(bool bSuccess, const FString& Reason, const FString& Line);
	void BuildDebrief(FBRDebriefInfo& D, bool bSuccess, const FString& Reason);
	int32 ComputeScore(TArray<FBRHudLine>* Lines) const;
	FString GradeFor(int32 Score) const;

	// data
	TSharedPtr<FJsonObject> M;          // mission json
	TSharedPtr<FJsonObject> Score;      // merged score config
	TArray<TSharedPtr<FJsonObject>> Phases;
	TMap<FString, int32> PhaseIndex;
	TArray<FActorRt> Actors;
	TSet<FName> TargetNames;     // actors named in a course / spotter "targets" list (or "target": true): tagged BRTargetLabel=
	bool bResolveOnProp = false; // SpawnNow: the actor spec asks "onProp": true
	bool bResolveRoof = false;   // SpawnNow: the actor spec asks "roof": true (stand on a roof / overhang above the ground)
	TMap<FString, int32> ActorIndex;
	int32 Difficulty = 1;
	FRandomStream Rng;

	// W14 CORE: the mission's frame ("post": the PlayerStart tagged BRPost_<id>; else the bench) and the travel hold
	bool bPostFrame = false;
	FString PostId;
	double FrameZ = 0.0;           // the frame's z (post / bench PlayerStart): ground traces run from here (profile groundWindowM)
	bool bHeld = false;            // begun behind the loading screen: spawns pump, phases and the mission clock wait
	bool bPlayerMovePending = false;   // the player was still waiting for its floor (fresh world): moved once it stands
	FVector PendingMoveP = FVector::ZeroVector;
	float PendingMoveYaw = 0.0f, PendingMovePitch = 0.0f;
	void MovePlayerTo(const FVector& P, float Yaw, float Pitch);
	void SetupFrame();

	// state
	bool bBegun = false, bEnded = false, bSuccess = false, bLoadoutApplied = false, bWindSaved = false;
	double MissionT0 = 0.0;
	int32 PhaseIdx = INDEX_NONE;
	int32 PhaseGen = 0;
	double PhaseT0 = 0.0;
	TSet<FString> PhaseKeys;
	TSet<FString> Visited;
	double PhaseCmdT = -1.0;
	int32 PhaseShots = 0;
	TArray<uint8> OnFired;     // per "on" entry of the phase: fired (once) / last value (edge)
	TArray<FRunner> Runners;
	int32 PendingGo = INDEX_NONE;
	FString PendingGoWhy;
	TArray<FBRObjective> Objectives;
	TArray<FTimerRt> Timers;
	TMap<FString, double> Stats;
	TMap<FName, FString> RunFlags;
	TArray<FBRJudgmentEvent> Ledger;
	TSet<FString> JudgedKeys;
	TArray<FCourseRt> Courses;     // every course run this mission (the last one may be active)
	FSpotterRt Spotter;
	int32 ActiveCourse = INDEX_NONE;
	TMap<FString, int32> RtHits;   // range target id -> hits
	TSet<FName> LinesStarted;
	FText PromptText;
	double PromptUntil = -1.0;
	FString FailReason;
	TArray<TSharedPtr<FJsonValue>> FailRules;
	bool bDefaultFails = true;
	bool bVipHit = false, bPlayerDown = false;
	double LastCmdSeen = -1.0;
	struct FFired
	{
		double T = 0.0;
		FVector Muzzle = FVector::ZeroVector, Dir = FVector::ForwardVector;
		bool bPlayer = true;
		bool bUsed = false;
	};
	TArray<FFired> Fired;
	/** The trigger pull of the outcome being processed (FBRShotOutcome::FireWorldTimeS = impact - TOF is up to a frame off). */
	double CurFireT = 0.0;
	FVector CurMuzzle = FVector::ZeroVector, CurDir = FVector::ForwardVector;
	bool bCurMatched = false;
	TMap<FName, TArray<TPair<double, EBRThreatState>>> TestThreats;
	// saved player state
	FBRLoadout SavedLoadout;
	FString SavedLoadoutFile;
	bool bSavedLoadoutFile = false;
	float SavedWind = 0.0f, SavedWindFrom = 0.0f, SavedGust = 0.0f;
	FDelegateHandle HHostileShot, HPlayerHit;
	int32 PhaseChangesThisTick = 0;
	// staggered person spawns (br.campaign.SpawnStagger): FIFO of actor indices, one person per N frames via the W12 split build
	TArray<int32> SpawnQueue;
	double SpawnPreloadDeadline = 0.0;
	uint64 LastPersonSpawnFrame = 0;
	// spawn-burst frame-time window ("BRCAMPAIGN SPAWNPERF" log)
	double SpawnWinUntil = -1.0;
	float SpawnWinMaxMs = 0.0f;
	int32 SpawnWinSlow = 0, SpawnWinFrames = 0, SpawnWinPeople = 0;
	FString SpawnWinWhere;
	/** A death-caused fail waits until no bullet is in flight (max 3 s), so the bullet that caused it is judged first. */
	double PendingFailT = -1.0;
	FString PendingFailReason;
	double TickCostSum = 0.0, TickCostMax = 0.0;   // game-thread cost of the interpreter (s), reported at the end
	int32 TickCostN = 0;
	TSet<FString> WarnedOnce;
	void WarnOnce(const FString& Key, const FString& Msg);
};
