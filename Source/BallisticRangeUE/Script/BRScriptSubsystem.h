// BRScriptSubsystem (ASK) — sandboxed Lua 5.4 game logic that hot-loads while the game runs.
//
// Where scripts come from (all under Config/BRData/, hot reloaded ~1 s after a file changes):
//   Scripts/**/*.lua        object scripts: a spawnable gets one with the behaviour {"type": "script", "file":
//                           "Scripts/x.lua", ...params}. One instance per object (own globals); `self` = the object,
//                           `params` = the behaviour JSON. Handlers: on_spawn(reloaded) on_hit(hit) on_blast(blast)
//                           on_tick(dt) on_shot(shot) on_reset() on_destroy(). on_hit returning true = "handled" (the
//                           generic destruction / impact FX of that hit are skipped).
//   Scripts/autorun/*.lua   world scripts: run once the level is in (on_spawn / on_tick / on_shot).
//   console                 `lua <code>` (persistent console environment), `lua.run <file>` runs a file once in it.
// The Lua API (`br.*`, object methods) is documented in Source/BallisticRangeUE/Ask/ASK_GUIDE.md.
//
// Sandbox: one lua_State per game world with base / math / string / table / coroutine / utf8 only (io / os / package /
// debug / dofile / loadfile / string.dump are not even compiled in or are removed; load() is text-only). Every call
// into Lua is protected (pcall) and runs under an instruction + wall-clock budget (count hook) and a memory cap
// (custom allocator). Errors go to the log (LogBRScript), the chat panel and Saved/BRLive/outbox.txt; a handler that
// keeps failing is switched off until its file changes. Knobs: Config/BRData/ask.json "lua".
//
// Console: lua <code> | lua.run <file> | br.lua.check (validate all JSON + compile all Lua) | br.lua.status |
//          br.lua.reset (new VM, everything reloads) | br.lua.errors
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Weapon/BRShotSubsystem.h"
#include "BRScriptSubsystem.generated.h"

struct lua_State;
class FJsonObject;
class FJsonValue;

BALLISTICRANGEUE_API DECLARE_LOG_CATEGORY_EXTERN(LogBRScript, Log, All);

/** A line for the chat panel (br.say, script errors, reload notes). */
struct FBRScriptLine
{
	int32 Serial = 0;
	double Time = 0.0;      // FPlatformTime::Seconds()
	uint8 Kind = 0;         // 0 info, 1 error, 2 warning, 3 say (from a script)
	FString Text;
};

UCLASS()
class BALLISTICRANGEUE_API UBRScriptSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	enum EHandler : uint32 { HSpawn = 1, HHit = 2, HBlast = 4, HTick = 8, HReset = 16, HShot = 32, HDestroy = 64 };
	enum class EKind : uint8 { Object, World, Console };

	struct FInstance
	{
		int32 Id = 0;
		EKind Kind = EKind::Object;
		FString File;                        // "Scripts/x.lua" relative to Config/BRData; "" = console
		TWeakObjectPtr<AActor> Owner;
		TSharedPtr<FJsonObject> Params;
		int32 EnvRef = -1;
		uint32 Has = 0;                      // EHandler bits defined by the script
		uint32 Disabled = 0;                 // EHandler bits switched off after errors
		int32 Errors = 0;
		bool bDead = false;
	};

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRScriptSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	static UBRScriptSubsystem* Get(const UObject* WorldContext);

	// ─── object scripts (UBRScriptBehaviour) ────────────────────────────────────────────────────────────────────────
	int32 CreateObjectInstance(const FString& File, AActor* Owner, const TSharedPtr<FJsonObject>& Params);
	void DestroyInstance(int32 Id, bool bCallOnDestroy = true);
	FBRHitResponse CallHit(int32 Id, const FHitResult& Hit, const FBRDestHit& Bullet, float DistM);
	void CallBlast(int32 Id, const FVector& PosCm, float TntKg, float KPa, float ImpulsePaS);
	void CallReset(int32 Id);

	// ─── console / tools ────────────────────────────────────────────────────────────────────────────────────────────
	/** Runs code in the persistent console environment; returns printed output + results, or the error. */
	FString RunConsole(const FString& Code, bool& bOk);
	/** Runs a file (relative to Config/BRData) once in the console environment. */
	FString RunFile(const FString& RelFile, bool& bOk);
	/** Validates every Config/BRData JSON file, compiles every script, checks script references of spawnables. */
	FString CheckAll(int32& OutErrors);
	FString Status() const;
	/** Re-creates the VM: every instance reloads. */
	void ResetVM();

	// ─── messages (chat panel, outbox, ask context) ─────────────────────────────────────────────────────────────────
	void Report(uint8 Kind, const FString& Text);
	const TArray<FBRScriptLine>& GetLines() const { return Lines; }
	TArray<FString> RecentErrors(double WithinS) const;
	const TArray<FBRShotCard>& RecentShots() const { return Shots; }

	// ─── internal: used by the Lua bindings (Script/BRScriptBindings.cpp) ──────────────────────────────────────────
	static UBRScriptSubsystem* FromLua(lua_State* L);
	lua_State* GetLua() const { return L; }
	void PushObject(lua_State* InL, AActor* A);
	AActor* ToActor(lua_State* InL, int Idx) const;
	void PushVec(lua_State* InL, const FVector& V) const;
	void PushJson(lua_State* InL, const TSharedPtr<FJsonValue>& V, int32 Depth = 0) const;
	void PushJsonObject(lua_State* InL, const TSharedPtr<FJsonObject>& O) const;
	TSharedPtr<FJsonValue> ToJson(lua_State* InL, int Idx, int32 Depth = 0) const;
	const TArray<TWeakObjectPtr<AActor>>& SpawnedActors();
	void DestroyLater(AActor* A);
	int32 AddTimer(double DelayS, double IntervalS, int Fn);   // Fn = stack index of the function
	bool CancelTimer(int32 Id);
	int32 AddListener(FName Event, int Fn);
	bool RemoveListener(int32 Id);
	/** Adds a script to an object; if it already runs that file, its params are updated (merged) and it reloads. */
	int32 AddScriptTo(AActor* A, const FString& File, const TSharedPtr<FJsonObject>& Params, FString& OutErr);
	/** Removes the object's script(s) running File ("" = all scripts). Returns the count. */
	int32 RemoveScriptsFrom(AActor* A, const FString& File);
	TArray<FString> ScriptsOn(AActor* A) const;
	FString ResolveScriptPath(const FString& File) const;   // -> relative "Scripts/x.lua" ("" if outside the data folder)
	int32 CurrentInstance() const { return Current; }
	double GameTime() const;
	float LastDt() const { return Dt; }
	int32 NoteSpawn();                                       // returns the count in this top-level call (cap check)
	int32 GetMaxSpawnsPerCall() const { return MaxSpawnsPerCall; }
	void TakeOutput(const FString& S) { if (Capture) { Capture->Append(S); Capture->AppendChar(TEXT('\n')); } }
	void QueueOutbox(const FString& S) { PendingOutbox.Add(S); }
	bool IsPendingDestroy(const AActor* A) const { return PendingDestroy.ContainsByPredicate([A](const TWeakObjectPtr<AActor>& W) { return W.Get() == A; }); }
	/** The object's live physics / visual body: the destruction system replaces a hit mesh by a simulating copy. */
	static UPrimitiveComponent* ObjectBody(AActor* A);
	static FVector ObjectPos(AActor* A);
	/** Velocity / impulse requests made inside on_hit are applied next tick to the body that exists then. */
	bool InBulletHit() const { return HitDepth > 0; }
	void QueueKick(AActor* A, uint8 Kind, const FVector& V, const FVector& At, bool bAt);
	int32 VecMtRef = -1, ObjMtRef = -1, ObjCacheRef = -1, ObjDataRef = -1, TimerFnRef = -1, EnvMtRef = -1, BaseRef = -1;

	struct FBudget
	{
		int32 Depth = 0;
		double Deadline = 0.0;
		int64 Instr = 0;
		int64 MaxInstr = 0;
		bool bTripped = false;
		char TripMsg[160] = {0};
	};
	struct FMem
	{
		SIZE_T Used = 0;
		SIZE_T Peak = 0;
		SIZE_T Limit = 64ull << 20;
		bool bEnforce = false;
	};
	FBudget Budget;
	FMem Mem;

private:
	struct FTimer
	{
		int32 Id = 0;
		int32 Owner = 0;
		double Next = 0.0;
		double Interval = 0.0;   // 0 = once
		int32 Errors = 0;
		bool bDead = false;
	};
	struct FListener
	{
		int32 Id = 0;
		int32 Owner = 0;
		FName Event;
		bool bDead = false;
	};

	void CreateVM();
	void CloseVM();
	void ReadConfig();
	/** Runs Fn(L) inside lua_pcall under the budget. OutErr gets "msg + traceback". */
	bool Protected(double BudgetMs, TFunctionRef<void(lua_State*)> Fn, FString* OutErr);
	/** Calls the instance's handler Name (if defined and enabled) with the pushed args; Read gets the results. */
	bool Invoke(const TSharedPtr<FInstance>& I, const char* Name, uint32 Bit, TFunctionRef<int(lua_State*)> Push, TFunctionRef<void(lua_State*)> Read, double BudgetMs);
	bool LoadInstance(const TSharedPtr<FInstance>& I, FString& OutErr);
	void UnloadInstance(const TSharedPtr<FInstance>& I);
	void ReloadInstance(const TSharedPtr<FInstance>& I);
	bool ReadScript(const FString& RelFile, TArray<ANSICHAR>& Out, FString& OutErr) const;
	void ScanScripts(TMap<FString, FDateTime>& Out) const;
	void PollFiles();
	void StartWorldScripts();
	void RunTimers();
	void DispatchEvent(FName Event, uint32 Bit, const char* Handler, TFunctionRef<int(lua_State*)> Push);
	void PollShots();
	void HandlerError(const TSharedPtr<FInstance>& I, const char* Name, uint32 Bit, const FString& Err);
	void FlushOutbox();

	lua_State* L = nullptr;
	TMap<int32, TSharedPtr<FInstance>> Instances;
	int32 NextInstance = 1;
	int32 ConsoleId = 0;
	int32 Current = 0;
	TArray<FTimer> Timers;
	TArray<FListener> Listeners;
	int32 NextTimer = 1;
	TMap<int32, TWeakObjectPtr<AActor>> Handles;
	TMap<TObjectKey<AActor>, int32> HandleOf;
	int32 NextHandle = 1;
	TArray<TWeakObjectPtr<AActor>> PendingDestroy;
	struct FKick
	{
		TWeakObjectPtr<AActor> Actor;
		uint8 Kind = 0;   // 0 add_vel, 1 impulse, 2 set_vel, 3 force, 4 set_ang_vel
		FVector V = FVector::ZeroVector, At = FVector::ZeroVector;
		bool bAt = false;
	};
	TArray<FKick> Kicks;
	int32 HitDepth = 0;
	void ApplyKicks();
	TArray<TWeakObjectPtr<AActor>> SpawnedCache;
	uint64 SpawnedFrame = 0;
	TMap<FString, FDateTime> Stamps;
	TArray<FBRScriptLine> Lines;
	int32 LineSerial = 0;
	TArray<FString> PendingOutbox;
	TArray<FBRShotCard> Shots;
	int32 LastCardN = 0;
	FString* Capture = nullptr;
	float PollT = 0.f, Dt = 0.f;
	bool bWorldStarted = false;
	int32 SpawnsThisCall = 0;
	int32 ConfigVersion = -1;
	// knobs (ask.json "lua")
	double HandlerMs = 40.0, ConsoleMs = 3000.0, TickMs = 20.0;
	int64 MaxInstr = 20000000;
	int32 MaxSpawnsPerCall = 300, MaxTimers = 2000;
};
