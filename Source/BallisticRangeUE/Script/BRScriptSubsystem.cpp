#include "Script/BRScriptSubsystem.h"

#include "Data/BRBehaviour.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CoreMisc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Script/BRLua.h"
#include "Script/BRScriptBehaviour.h"

DEFINE_LOG_CATEGORY(LogBRScript);

namespace BRScriptApi
{
	/** Script/BRScriptBindings.cpp: creates the global `br` table and the object metatable "BRObj". */
	void Open(lua_State* L);
}

namespace
{
	// ─── VM plumbing (plain C callbacks) ────────────────────────────────────────────────────────────────────────────
	void* LuaAlloc(void* Ud, void* Ptr, size_t OSize, size_t NSize)
	{
		UBRScriptSubsystem::FMem* M = static_cast<UBRScriptSubsystem::FMem*>(Ud);
		const size_t Old = Ptr ? OSize : 0;
		if (NSize == 0)
		{
			if (Ptr)
			{
				M->Used -= Old;
				FMemory::Free(Ptr);
			}
			return nullptr;
		}
		if (M->bEnforce && NSize > Old && M->Used + (NSize - Old) > M->Limit)
		{
			return nullptr;   // Lua raises "not enough memory" (caught by the protected call)
		}
		void* P = FMemory::Realloc(Ptr, NSize);
		if (P)
		{
			M->Used = M->Used - Old + NSize;
			M->Peak = FMath::Max(M->Peak, M->Used);
		}
		return P;
	}

	void CountHook(lua_State* L, lua_Debug*)
	{
		UBRScriptSubsystem* S = UBRScriptSubsystem::FromLua(L);
		if (!S || S->Budget.Depth <= 0)
		{
			return;
		}
		UBRScriptSubsystem::FBudget& B = S->Budget;
		B.Instr += 1000;
		const bool bInstr = B.Instr > B.MaxInstr;
		if (bInstr || FPlatformTime::Seconds() > B.Deadline)
		{
			if (!B.bTripped)
			{
				B.bTripped = true;
				if (bInstr)
				{
					FCStringAnsi::Snprintf(B.TripMsg, sizeof(B.TripMsg), "script stopped: more than %lld million instructions in one call (endless loop?)",
					                       static_cast<long long>(B.MaxInstr / 1000000));
				}
				else
				{
					FCStringAnsi::Strncpy(B.TripMsg, "script stopped: one call ran longer than its time budget (endless loop / too much work per call)", sizeof(B.TripMsg));
				}
			}
			luaL_error(L, "%s", B.TripMsg);
		}
	}

	int MsgHandler(lua_State* L)
	{
		UBRScriptSubsystem* S = UBRScriptSubsystem::FromLua(L);
		const bool bWas = S ? S->Mem.bEnforce : false;
		if (S)
		{
			S->Mem.bEnforce = false;   // the traceback may need memory after an out-of-memory error
		}
		const char* Msg = lua_tostring(L, 1);
		if (!Msg)
		{
			if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING)
			{
				Msg = lua_tostring(L, -1);
			}
			else
			{
				Msg = lua_pushfstring(L, "(error object is a %s value)", luaL_typename(L, 1));
			}
		}
		luaL_traceback(L, L, Msg, 1);
		if (S)
		{
			S->Mem.bEnforce = bWas;
		}
		return 1;
	}

	int Panic(lua_State* L)
	{
		const char* Msg = lua_tostring(L, -1);
		UE_LOG(LogBRScript, Fatal, TEXT("Lua panic (unprotected error): %s"), Msg ? UTF8_TO_TCHAR(Msg) : TEXT("?"));
		return 0;
	}

	struct FWarnState
	{
		FString Acc;
	};
	FWarnState GLuaWarn;
	void WarnFn(void* Ud, const char* Msg, int ToCont)
	{
		UBRScriptSubsystem* S = static_cast<UBRScriptSubsystem*>(Ud);
		if (GLuaWarn.Acc.IsEmpty() && !ToCont && Msg && Msg[0] == '@')
		{
			return;   // control message (@on / @off)
		}
		GLuaWarn.Acc += UTF8_TO_TCHAR(Msg ? Msg : "");
		if (!ToCont)
		{
			if (S)
			{
				S->Report(2, FString::Printf(TEXT("Lua warning: %s"), *GLuaWarn.Acc));
			}
			GLuaWarn.Acc.Reset();
		}
	}

	// pcall / xpcall / coroutine.resume that cannot swallow the budget error (a tripped budget is re-raised)
	int GuardK(lua_State* L, int Status, lua_KContext Ctx)
	{
		UBRScriptSubsystem* S = UBRScriptSubsystem::FromLua(L);
		if (S && S->Budget.bTripped)
		{
			return luaL_error(L, "%s", S->Budget.TripMsg);
		}
		return lua_gettop(L);
	}
	int Guarded(lua_State* L)
	{
		lua_pushvalue(L, lua_upvalueindex(1));
		lua_insert(L, 1);
		lua_callk(L, lua_gettop(L) - 1, LUA_MULTRET, 0, GuardK);
		return GuardK(L, LUA_OK, 0);
	}

	int SafeLoad(lua_State* L)
	{
		size_t Len = 0;
		const char* Src = lua_type(L, 1) == LUA_TSTRING ? lua_tolstring(L, 1, &Len) : nullptr;
		if (!Src)
		{
			lua_pushnil(L);
			lua_pushliteral(L, "load: only source strings are allowed in the sandbox");
			return 2;
		}
		const char* Name = luaL_optstring(L, 2, "=(load)");
		if (luaL_loadbufferx(L, Src, Len, Name, "t") != LUA_OK)
		{
			lua_pushnil(L);
			lua_insert(L, -2);
			return 2;
		}
		if (lua_type(L, 4) == LUA_TTABLE)
		{
			lua_pushvalue(L, 4);
		}
		else
		{
			UBRScriptSubsystem* S = UBRScriptSubsystem::FromLua(L);
			lua_newtable(L);
			if (S)
			{
				lua_rawgeti(L, LUA_REGISTRYINDEX, S->EnvMtRef);
				lua_setmetatable(L, -2);
			}
		}
		if (!lua_setupvalue(L, -2, 1))
		{
			lua_pop(L, 1);
		}
		return 1;
	}

	int SafeCollect(lua_State* L)
	{
		const char* Opt = luaL_optstring(L, 1, "collect");
		if (FCStringAnsi::Strcmp(Opt, "count") == 0)
		{
			lua_pushnumber(L, lua_gc(L, LUA_GCCOUNT) + lua_gc(L, LUA_GCCOUNTB) / 1024.0);
			return 1;
		}
		if (FCStringAnsi::Strcmp(Opt, "collect") == 0 || FCStringAnsi::Strcmp(Opt, "step") == 0)
		{
			lua_gc(L, LUA_GCSTEP, 0);
			lua_pushinteger(L, 0);
			return 1;
		}
		return luaL_error(L, "collectgarbage('%s') is not available in the sandbox", Opt);
	}

	void CopyTable(lua_State* L, int Src)
	{
		Src = lua_absindex(L, Src);
		lua_newtable(L);
		if (lua_type(L, Src) != LUA_TTABLE)
		{
			return;
		}
		lua_pushnil(L);
		while (lua_next(L, Src) != 0)
		{
			lua_pushvalue(L, -2);
			lua_insert(L, -2);
			lua_rawset(L, -4);
		}
	}

	struct FProtCtx
	{
		TFunctionRef<void(lua_State*)>* Fn;
	};
	int ProtTrampoline(lua_State* L)
	{
		FProtCtx* C = static_cast<FProtCtx*>(lua_touserdata(L, 1));
		lua_settop(L, 0);
		(*C->Fn)(L);
		return 0;
	}

	// trusted prelude: vectors + small helpers (runs in the base environment before any script)
	const char* GPrelude = R"LUA(
local br, setmetatable, getmetatable, type, sqrt, string, rawequal = br, setmetatable, getmetatable, type, math.sqrt, string, rawequal
local V = {}
V.__index = V
V.__metatable = false
local function vec(x, y, z)
  if type(x) == "table" then return setmetatable({x = x.x or x[1] or 0, y = x.y or x[2] or 0, z = x.z or x[3] or 0}, V) end
  if type(x) == "userdata" then return x:pos() end
  return setmetatable({x = x or 0, y = y or 0, z = z or 0}, V)
end
V.__add = function(a, b) return vec(a.x + b.x, a.y + b.y, a.z + b.z) end
V.__sub = function(a, b) return vec(a.x - b.x, a.y - b.y, a.z - b.z) end
V.__mul = function(a, b)
  if type(a) == "number" then return vec(a * b.x, a * b.y, a * b.z) end
  if type(b) == "number" then return vec(a.x * b, a.y * b, a.z * b) end
  return vec(a.x * b.x, a.y * b.y, a.z * b.z)
end
V.__div = function(a, b) return vec(a.x / b, a.y / b, a.z / b) end
V.__unm = function(a) return vec(-a.x, -a.y, -a.z) end
V.__eq = function(a, b) return a.x == b.x and a.y == b.y and a.z == b.z end
V.__tostring = function(a) return string.format("(%.1f, %.1f, %.1f)", a.x, a.y, a.z) end
function V.len(a) return sqrt(a.x * a.x + a.y * a.y + a.z * a.z) end
function V.len2d(a) return sqrt(a.x * a.x + a.y * a.y) end
function V.norm(a) local l = sqrt(a.x * a.x + a.y * a.y + a.z * a.z); if l < 1e-9 then return vec(0, 0, 0) end return vec(a.x / l, a.y / l, a.z / l) end
function V.dot(a, b) return a.x * b.x + a.y * b.y + a.z * b.z end
function V.cross(a, b) return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x) end
function V.dist(a, b) local dx, dy, dz = a.x - b.x, a.y - b.y, a.z - b.z; return sqrt(dx * dx + dy * dy + dz * dz) end
function V.copy(a) return vec(a.x, a.y, a.z) end
function V.with(a, t) return vec(t.x or a.x, t.y or a.y, t.z or a.z) end
br.vec = vec
br.isvec = function(v) return type(v) == "table" and getmetatable(v) == false and v.x ~= nil and v.y ~= nil and v.z ~= nil end
br.M = 100
br.G = 980
function br.shoot(target, gun)
  local p = br.player()
  if not p then return nil, "no player" end
  local to = type(target) == "userdata" and target:pos() or vec(target)
  return br.fire(gun or "ar15", p.eye, to)
end
function br.forward(dist_m, side_m)
  local p = br.player()
  local f = vec(p.dir.x, p.dir.y, 0):norm()
  local r = vec(-f.y, f.x, 0)
  return p.pos + f * ((dist_m or 10) * 100) + r * ((side_m or 0) * 100)
end
return V
)LUA";

	const char* GHandlerNames[] = {"on_spawn", "on_hit", "on_blast", "on_tick", "on_reset", "on_shot", "on_destroy"};

	FString DataRoot()
	{
		return FPaths::ConvertRelativePathToFull(BRData::Root());
	}

	FString ShortError(const FString& Err)
	{
		// first line + the traceback lines that point into scripts (max 3)
		TArray<FString> Ls;
		Err.ParseIntoArrayLines(Ls);
		FString Out = Ls.Num() > 0 ? Ls[0] : Err;
		int32 N = 0;
		for (int32 I = 1; I < Ls.Num() && N < 3; ++I)
		{
			const FString T = Ls[I].TrimStartAndEnd();
			if (T.Contains(TEXT(".lua:")) || T.StartsWith(TEXT("console:")))
			{
				Out += TEXT(" | ") + T;
				++N;
			}
		}
		return Out;
	}

	void AppendOutboxFile(const FString& Text)
	{
		const FString Path = FPaths::ProjectSavedDir() / TEXT("BRLive") / TEXT("outbox.txt");
		FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
	}
}

// ─── lifecycle ──────────────────────────────────────────────────────────────────────────────────────────────────────
UBRScriptSubsystem* UBRScriptSubsystem::Get(const UObject* WorldContext)
{
	UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRScriptSubsystem>() : nullptr;
}

UBRScriptSubsystem* UBRScriptSubsystem::FromLua(lua_State* InL)
{
	return InL ? *static_cast<UBRScriptSubsystem**>(lua_getextraspace(InL)) : nullptr;
}

void UBRScriptSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	ReadConfig();
	CreateVM();
}

void UBRScriptSubsystem::Deinitialize()
{
	CloseVM();
	Super::Deinitialize();
}

void UBRScriptSubsystem::ReadConfig()
{
	FString Err;
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("ask.json"), &Err);
	ConfigVersion = BRData::Version();
	Mem.Limit = static_cast<SIZE_T>(FMath::Clamp(BRData::Num(J, TEXT("lua.memoryMB"), 64.0), 4.0, 1024.0) * 1024.0 * 1024.0);
	MaxInstr = static_cast<int64>(FMath::Clamp(BRData::Num(J, TEXT("lua.maxMillionInstructions"), 20.0), 0.1, 2000.0) * 1e6);
	HandlerMs = FMath::Clamp(BRData::Num(J, TEXT("lua.handlerMs"), 40.0), 1.0, 5000.0);
	TickMs = FMath::Clamp(BRData::Num(J, TEXT("lua.tickMs"), 20.0), 1.0, 1000.0);
	ConsoleMs = FMath::Clamp(BRData::Num(J, TEXT("lua.consoleMs"), 3000.0), 10.0, 60000.0);
	MaxSpawnsPerCall = static_cast<int32>(FMath::Clamp(BRData::Num(J, TEXT("lua.maxSpawnsPerCall"), 300.0), 1.0, 5000.0));
	MaxTimers = static_cast<int32>(FMath::Clamp(BRData::Num(J, TEXT("lua.maxTimers"), 2000.0), 10.0, 100000.0));
}

void UBRScriptSubsystem::CreateVM()
{
	Mem.Used = 0;
	Mem.Peak = 0;
	Mem.bEnforce = false;
	L = lua_newstate(&LuaAlloc, &Mem);
	if (!L)
	{
		UE_LOG(LogBRScript, Error, TEXT("could not create the Lua state"));
		return;
	}
	*static_cast<UBRScriptSubsystem**>(lua_getextraspace(L)) = this;
	lua_atpanic(L, &Panic);
	lua_setwarnf(L, &WarnFn, this);
	lua_sethook(L, &CountHook, LUA_MASKCOUNT, 1000);

	FString Err;
	const bool bOk = Protected(ConsoleMs, [this](lua_State* S)
	{
		luaL_requiref(S, "_G", luaopen_base, 1);
		lua_pop(S, 1);
		luaL_requiref(S, LUA_COLIBNAME, luaopen_coroutine, 1);
		lua_pop(S, 1);
		luaL_requiref(S, LUA_MATHLIBNAME, luaopen_math, 1);
		lua_pop(S, 1);
		luaL_requiref(S, LUA_STRLIBNAME, luaopen_string, 1);
		lua_pop(S, 1);
		luaL_requiref(S, LUA_TABLIBNAME, luaopen_table, 1);
		lua_pop(S, 1);
		luaL_requiref(S, LUA_UTF8LIBNAME, luaopen_utf8, 1);
		lua_pop(S, 1);

		// strip / wrap what could escape the sandbox or swallow the budget error
		lua_pushnil(S);
		lua_setglobal(S, "dofile");
		lua_pushnil(S);
		lua_setglobal(S, "loadfile");
		lua_pushcfunction(S, &SafeLoad);
		lua_setglobal(S, "load");
		lua_pushcfunction(S, &SafeCollect);
		lua_setglobal(S, "collectgarbage");
		lua_getglobal(S, "string");
		lua_pushnil(S);
		lua_setfield(S, -2, "dump");
		lua_pop(S, 1);
		for (const char* Name : {"pcall", "xpcall"})
		{
			lua_getglobal(S, Name);
			lua_pushcclosure(S, &Guarded, 1);
			lua_setglobal(S, Name);
		}
		lua_getglobal(S, "coroutine");
		lua_getfield(S, -1, "resume");
		lua_pushcclosure(S, &Guarded, 1);
		lua_setfield(S, -2, "resume");
		lua_pop(S, 1);
		// protect the shared string metatable
		lua_pushliteral(S, "");
		if (lua_getmetatable(S, -1))
		{
			lua_pushboolean(S, 0);
			lua_setfield(S, -2, "__metatable");
			lua_pop(S, 1);
		}
		lua_pop(S, 1);

		// registry: object cache (weak values), per-object data, timer / listener functions
		lua_newtable(S);
		lua_newtable(S);
		lua_pushliteral(S, "v");
		lua_setfield(S, -2, "__mode");
		lua_setmetatable(S, -2);
		ObjCacheRef = luaL_ref(S, LUA_REGISTRYINDEX);
		lua_newtable(S);
		ObjDataRef = luaL_ref(S, LUA_REGISTRYINDEX);
		lua_newtable(S);
		TimerFnRef = luaL_ref(S, LUA_REGISTRYINDEX);

		BRScriptApi::Open(S);   // global `br` + metatable "BRObj"

		// prelude (vectors, helpers) -> returns the vector metatable
		if (luaL_loadbufferx(S, GPrelude, FCStringAnsi::Strlen(GPrelude), "=prelude", "t") != LUA_OK)
		{
			lua_error(S);
		}
		lua_call(S, 0, 1);
		VecMtRef = luaL_ref(S, LUA_REGISTRYINDEX);

		// print -> br.log
		lua_getglobal(S, "br");
		lua_getfield(S, -1, "log");
		lua_setglobal(S, "print");
		lua_pop(S, 1);

		// environment metatable: globals of a script fall back to the (protected) base
		lua_pushglobaltable(S);
		BaseRef = luaL_ref(S, LUA_REGISTRYINDEX);
		lua_newtable(S);
		lua_pushglobaltable(S);
		lua_setfield(S, -2, "__index");
		lua_pushboolean(S, 0);
		lua_setfield(S, -2, "__metatable");
		EnvMtRef = luaL_ref(S, LUA_REGISTRYINDEX);
	}, &Err);
	if (!bOk)
	{
		UE_LOG(LogBRScript, Error, TEXT("Lua VM setup failed: %s"), *Err);
		CloseVM();
		return;
	}

	// the persistent console environment
	TSharedPtr<FInstance> C = MakeShared<FInstance>();
	C->Id = ConsoleId = NextInstance++;
	C->Kind = EKind::Console;
	Instances.Add(C->Id, C);
	FString CErr;
	LoadInstance(C, CErr);
	UE_LOG(LogBRScript, Log, TEXT("%s VM ready (memory cap %.0f MB, %lld M instructions / call, handler budget %.0f ms)"),
	       UTF8_TO_TCHAR(LUA_RELEASE), Mem.Limit / 1048576.0, static_cast<long long>(MaxInstr / 1000000), HandlerMs);
}

void UBRScriptSubsystem::CloseVM()
{
	if (L)
	{
		for (auto& KV : Instances)
		{
			KV.Value->bDead = true;
			KV.Value->EnvRef = -1;
		}
		Instances.Reset();
		Timers.Reset();
		Listeners.Reset();
		Budget = FBudget();
		Mem.bEnforce = false;
		lua_close(L);
		L = nullptr;
	}
}

void UBRScriptSubsystem::ResetVM()
{
	// keep the object instances (their components stay), rebuild their environments in a fresh VM
	TArray<TSharedPtr<FInstance>> Keep;
	for (auto& KV : Instances)
	{
		if (KV.Value->Kind != EKind::Console && !KV.Value->bDead)
		{
			Keep.Add(KV.Value);
		}
	}
	CloseVM();
	ReadConfig();
	CreateVM();
	for (const TSharedPtr<FInstance>& I : Keep)
	{
		I->bDead = false;
		I->EnvRef = -1;
		I->Disabled = 0;
		I->Errors = 0;
		Instances.Add(I->Id, I);
		ReloadInstance(I);
	}
	Report(0, FString::Printf(TEXT("Lua VM restarted (%d scripts reloaded)"), Keep.Num()));
}

// ─── protected calls ────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRScriptSubsystem::Protected(double BudgetMs, TFunctionRef<void(lua_State*)> Fn, FString* OutErr)
{
	if (!L)
	{
		if (OutErr) *OutErr = TEXT("Lua is not running");
		return false;
	}
	const int Top = lua_gettop(L);
	if (!lua_checkstack(L, 8))
	{
		if (OutErr) *OutErr = TEXT("Lua stack exhausted");
		return false;
	}
	const bool bOuter = Budget.Depth == 0;
	if (bOuter)
	{
		Budget.Deadline = FPlatformTime::Seconds() + BudgetMs / 1000.0;
		Budget.Instr = 0;
		Budget.MaxInstr = MaxInstr;
		Budget.bTripped = false;
		Budget.TripMsg[0] = 0;
		SpawnsThisCall = 0;
	}
	++Budget.Depth;
	const bool bWasEnforce = Mem.bEnforce;
	Mem.bEnforce = true;
	lua_pushcfunction(L, &MsgHandler);
	lua_pushcfunction(L, &ProtTrampoline);
	FProtCtx Ctx{&Fn};
	lua_pushlightuserdata(L, &Ctx);
	const int Status = lua_pcall(L, 1, 0, Top + 1);
	Mem.bEnforce = bWasEnforce;
	--Budget.Depth;
	bool bOk = Status == LUA_OK;
	if (!bOk && OutErr)
	{
		const char* M = lua_tostring(L, -1);
		*OutErr = Status == LUA_ERRMEM ? FString::Printf(TEXT("out of script memory (cap %.0f MB, Config/BRData/ask.json lua.memoryMB)"), Mem.Limit / 1048576.0)
		        : Status == LUA_ERRERR ? TEXT("error while reporting an error")
		        : FString(UTF8_TO_TCHAR(M ? M : "unknown Lua error"));
	}
	lua_settop(L, Top);
	if (bOuter)
	{
		Budget.bTripped = false;
	}
	return bOk;
}

bool UBRScriptSubsystem::Invoke(const TSharedPtr<FInstance>& I, const char* Name, uint32 Bit, TFunctionRef<int(lua_State*)> Push,
                                TFunctionRef<void(lua_State*)> Read, double BudgetMs)
{
	if (!L || !I.IsValid() || I->bDead || I->EnvRef < 0 || !(I->Has & Bit) || (I->Disabled & Bit))
	{
		return false;
	}
	TSharedPtr<FInstance> Keep = I;
	const int32 Prev = Current;
	Current = I->Id;
	FString Err;
	bool bCalled = false;
	const int32 EnvRef = I->EnvRef;
	const bool bOk = Protected(BudgetMs, [&](lua_State* S)
	{
		lua_rawgeti(S, LUA_REGISTRYINDEX, EnvRef);
		lua_pushstring(S, Name);
		lua_rawget(S, -2);
		if (lua_type(S, -1) != LUA_TFUNCTION)
		{
			return;
		}
		const int N = Push(S);
		lua_call(S, N, 1);
		bCalled = true;
		Read(S);
	}, &Err);
	Current = Prev;
	if (!bOk)
	{
		HandlerError(Keep, Name, Bit, Err);
	}
	return bOk && bCalled;
}

void UBRScriptSubsystem::HandlerError(const TSharedPtr<FInstance>& I, const char* Name, uint32 Bit, const FString& Err)
{
	++I->Errors;
	const bool bOff = Bit == HTick || Bit == HShot || I->Errors >= 3;
	if (bOff)
	{
		I->Disabled |= Bit;
	}
	FString Who = I->File.IsEmpty() ? TEXT("console") : I->File;
	if (AActor* A = I->Owner.Get())
	{
		Who += FString::Printf(TEXT(" on %s"), *A->GetName());
	}
	Report(1, FString::Printf(TEXT("Lua error in %s %s(): %s%s"), *Who, UTF8_TO_TCHAR(Name), *ShortError(Err),
	                          bOff ? TEXT("  [handler switched off until the script file changes]") : TEXT("")));
	UE_LOG(LogBRScript, Verbose, TEXT("full traceback: %s"), *Err);
}

// ─── instances ──────────────────────────────────────────────────────────────────────────────────────────────────────
FString UBRScriptSubsystem::ResolveScriptPath(const FString& File) const
{
	FString F = File.TrimStartAndEnd();
	F.ReplaceInline(TEXT("\\"), TEXT("/"));
	F.RemoveFromStart(TEXT("Config/BRData/"));
	F.RemoveFromStart(TEXT("/"));
	if (F.IsEmpty() || F.Contains(TEXT("..")) || F.Contains(TEXT(":")))
	{
		return FString();
	}
	if (!F.StartsWith(TEXT("Scripts/")))
	{
		F = TEXT("Scripts/") + F;
	}
	if (!F.EndsWith(TEXT(".lua")))
	{
		F += TEXT(".lua");
	}
	return F;
}

bool UBRScriptSubsystem::ReadScript(const FString& RelFile, TArray<ANSICHAR>& Out, FString& OutErr) const
{
	const FString Full = DataRoot() / RelFile;
	TArray<uint8> Bytes;
	if (RelFile.IsEmpty() || !FFileHelper::LoadFileToArray(Bytes, *Full, FILEREAD_Silent))
	{
		OutErr = FString::Printf(TEXT("script file not found: Config/BRData/%s"), *RelFile);
		return false;
	}
	int32 Skip = 0;
	if (Bytes.Num() >= 3 && Bytes[0] == 0xEF && Bytes[1] == 0xBB && Bytes[2] == 0xBF)
	{
		Skip = 3;   // UTF-8 BOM
	}
	Out.SetNumUninitialized(Bytes.Num() - Skip);
	if (Out.Num() > 0)
	{
		FMemory::Memcpy(Out.GetData(), Bytes.GetData() + Skip, Out.Num());
	}
	return true;
}

bool UBRScriptSubsystem::LoadInstance(const TSharedPtr<FInstance>& I, FString& OutErr)
{
	if (!L)
	{
		OutErr = TEXT("Lua is not running");
		return false;
	}
	TArray<ANSICHAR> Src;
	if (I->Kind != EKind::Console && !ReadScript(I->File, Src, OutErr))
	{
		return false;
	}
	const FTCHARToUTF8 ChunkName(*(TEXT("@") + I->File));
	const FTCHARToUTF8 FileUtf8(*I->File);
	const int32 Prev = Current;
	Current = I->Id;
	AActor* Owner = I->Owner.Get();
	const bool bOk = Protected(FMath::Max(HandlerMs * 4.0, 200.0), [&](lua_State* S)
	{
		lua_newtable(S);
		const int Env = lua_gettop(S);
		lua_rawgeti(S, LUA_REGISTRYINDEX, EnvMtRef);
		lua_setmetatable(S, Env);
		for (const char* Lib : {"string", "math", "table", "coroutine", "utf8", "br"})
		{
			lua_rawgeti(S, LUA_REGISTRYINDEX, BaseRef);
			lua_getfield(S, -1, Lib);
			CopyTable(S, -1);
			lua_setfield(S, Env, Lib);
			lua_pop(S, 2);
		}
		lua_pushvalue(S, Env);
		lua_setfield(S, Env, "_G");
		if (Owner)
		{
			PushObject(S, Owner);
			lua_setfield(S, Env, "self");
		}
		PushJsonObject(S, I->Params);
		lua_setfield(S, Env, "params");
		lua_pushstring(S, FileUtf8.Get());
		lua_setfield(S, Env, "SCRIPT");
		lua_pushvalue(S, Env);
		I->EnvRef = luaL_ref(S, LUA_REGISTRYINDEX);
		if (Src.Num() > 0)
		{
			if (luaL_loadbufferx(S, Src.GetData(), Src.Num(), ChunkName.Get(), "t") != LUA_OK)
			{
				lua_error(S);
			}
			lua_pushvalue(S, Env);
			lua_setupvalue(S, -2, 1);
			lua_call(S, 0, 0);
		}
		I->Has = 0;
		for (int32 B = 0; B < UE_ARRAY_COUNT(GHandlerNames); ++B)
		{
			lua_pushstring(S, GHandlerNames[B]);
			lua_rawget(S, Env);
			if (lua_type(S, -1) == LUA_TFUNCTION)
			{
				I->Has |= 1u << B;
			}
			lua_pop(S, 1);
		}
	}, &OutErr);
	Current = Prev;
	return bOk;
}

void UBRScriptSubsystem::UnloadInstance(const TSharedPtr<FInstance>& I)
{
	for (FTimer& T : Timers)
	{
		if (T.Owner == I->Id)
		{
			T.bDead = true;
		}
	}
	for (FListener& Ls : Listeners)
	{
		if (Ls.Owner == I->Id)
		{
			Ls.bDead = true;
		}
	}
	if (L && I->EnvRef >= 0)
	{
		luaL_unref(L, LUA_REGISTRYINDEX, I->EnvRef);
	}
	I->EnvRef = -1;
	I->Has = 0;
}

void UBRScriptSubsystem::ReloadInstance(const TSharedPtr<FInstance>& I)
{
	UnloadInstance(I);
	I->Disabled = 0;
	I->Errors = 0;
	FString Err;
	if (!LoadInstance(I, Err))
	{
		Report(1, FString::Printf(TEXT("Lua: %s failed to load: %s"), *I->File, *ShortError(Err)));
		return;
	}
	Invoke(I, "on_spawn", HSpawn, [](lua_State* S) { lua_pushboolean(S, 1); return 1; }, [](lua_State*) {}, HandlerMs * 4.0);
}

int32 UBRScriptSubsystem::CreateObjectInstance(const FString& File, AActor* Owner, const TSharedPtr<FJsonObject>& Params)
{
	const FString Rel = ResolveScriptPath(File);
	TSharedPtr<FInstance> I = MakeShared<FInstance>();
	I->Id = NextInstance++;
	I->Kind = EKind::Object;
	I->File = Rel;
	I->Owner = Owner;
	I->Params = Params;
	Instances.Add(I->Id, I);
	if (Rel.IsEmpty())
	{
		Report(1, FString::Printf(TEXT("Lua: bad script path '%s' on %s (use \"Scripts/name.lua\")"), *File, Owner ? *Owner->GetName() : TEXT("?")));
		return I->Id;
	}
	FString Err;
	if (!LoadInstance(I, Err))
	{
		Report(1, FString::Printf(TEXT("Lua: %s failed to load on %s: %s"), *Rel, Owner ? *Owner->GetName() : TEXT("?"), *ShortError(Err)));
		return I->Id;
	}
	Invoke(I, "on_spawn", HSpawn, [](lua_State* S) { lua_pushboolean(S, 0); return 1; }, [](lua_State*) {}, HandlerMs * 4.0);
	return I->Id;
}

void UBRScriptSubsystem::DestroyInstance(int32 Id, bool bCallOnDestroy)
{
	TSharedPtr<FInstance>* P = Instances.Find(Id);
	if (!P)
	{
		return;
	}
	TSharedPtr<FInstance> I = *P;
	if (!I->bDead && bCallOnDestroy)
	{
		Invoke(I, "on_destroy", HDestroy, [](lua_State*) { return 0; }, [](lua_State*) {}, HandlerMs);
	}
	I->bDead = true;
	UnloadInstance(I);
	Instances.Remove(Id);
}

FBRHitResponse UBRScriptSubsystem::CallHit(int32 Id, const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	FBRHitResponse R;
	TSharedPtr<FInstance>* P = Instances.Find(Id);
	if (!P)
	{
		return R;
	}
	const FBRMaterialDef* Mat = UBRSpawnSubsystem::MaterialOf(Hit.GetActor());
	const FString MatId = !Bullet.MaterialId.IsNone() ? Bullet.MaterialId.ToString() : Mat ? Mat->Id.ToString() : FString();
	const FTCHARToUTF8 MatUtf8(*MatId);
	const FVector Pos = Hit.ImpactPoint.IsNearlyZero() ? Bullet.PointCm : FVector(Hit.ImpactPoint);
	const FVector Nrm = FVector(Hit.ImpactNormal).IsNearlyZero() ? Bullet.Normal : FVector(Hit.ImpactNormal);
	++HitDepth;
	Invoke(*P, "on_hit", HHit, [&](lua_State* S)
	{
		lua_createtable(S, 0, 12);
		PushVec(S, Pos);
		lua_setfield(S, -2, "pos");
		PushVec(S, Nrm);
		lua_setfield(S, -2, "normal");
		PushVec(S, Bullet.Dir);
		lua_setfield(S, -2, "dir");
		lua_pushnumber(S, Bullet.SpeedMs);
		lua_setfield(S, -2, "speed");
		lua_pushnumber(S, Bullet.EnergyJ);
		lua_setfield(S, -2, "energy");
		lua_pushnumber(S, Bullet.MassKg);
		lua_setfield(S, -2, "mass");
		lua_pushnumber(S, Bullet.DiameterM * 1000.0);
		lua_setfield(S, -2, "calibre_mm");
		lua_pushnumber(S, DistM);
		lua_setfield(S, -2, "dist");
		lua_pushstring(S, MatUtf8.Get());
		lua_setfield(S, -2, "material");
		PushVec(S, Bullet.Dir * (Bullet.MassKg * Bullet.SpeedMs * 100.0));
		lua_setfield(S, -2, "momentum");
		return 1;
	}, [&R](lua_State* S)
	{
		if (lua_type(S, -1) == LUA_TBOOLEAN)
		{
			R.bHandled = lua_toboolean(S, -1) != 0;
		}
		else if (lua_type(S, -1) == LUA_TSTRING)
		{
			R.bHandled = FCStringAnsi::Stricmp(lua_tostring(S, -1), "handled") == 0;
		}
	}, HandlerMs);
	--HitDepth;
	return R;
}

void UBRScriptSubsystem::CallBlast(int32 Id, const FVector& PosCm, float TntKg, float KPa, float ImpulsePaS)
{
	if (TSharedPtr<FInstance>* P = Instances.Find(Id))
	{
		Invoke(*P, "on_blast", HBlast, [&](lua_State* S)
		{
			lua_createtable(S, 0, 4);
			PushVec(S, PosCm);
			lua_setfield(S, -2, "pos");
			lua_pushnumber(S, TntKg);
			lua_setfield(S, -2, "kg");
			lua_pushnumber(S, KPa);
			lua_setfield(S, -2, "kpa");
			lua_pushnumber(S, ImpulsePaS);
			lua_setfield(S, -2, "impulse");
			return 1;
		}, [](lua_State*) {}, HandlerMs);
	}
}

void UBRScriptSubsystem::CallReset(int32 Id)
{
	if (TSharedPtr<FInstance>* P = Instances.Find(Id))
	{
		Invoke(*P, "on_reset", HReset, [](lua_State*) { return 0; }, [](lua_State*) {}, HandlerMs);
	}
}

int32 UBRScriptSubsystem::AddScriptTo(AActor* A, const FString& File, const TSharedPtr<FJsonObject>& Params, FString& OutErr)
{
	if (!IsValid(A))
	{
		OutErr = TEXT("object is gone");
		return 0;
	}
	const FString Rel = ResolveScriptPath(File);
	if (Rel.IsEmpty() || !IFileManager::Get().FileExists(*(DataRoot() / Rel)))
	{
		OutErr = FString::Printf(TEXT("script not found: Config/BRData/%s"), *Rel);
		return 0;
	}
	TInlineComponentArray<UBRScriptBehaviour*> Existing(A);
	for (UBRScriptBehaviour* E : Existing)
	{
		if (IsValid(E) && ResolveScriptPath(E->File) == Rel)
		{
			// same file already running: merge the new params and reload (no second copy)
			TSharedPtr<FJsonObject> Merged = BRData::Merge(E->GetParams(), Params);
			Merged->SetStringField(TEXT("file"), Rel);
			E->Configure(Merged, nullptr);
			if (TSharedPtr<FInstance>* I = Instances.Find(E->GetInstanceId()))
			{
				(*I)->Params = Merged;
				ReloadInstance(*I);
			}
			return E->GetInstanceId();
		}
	}
	UBRScriptBehaviour* B = NewObject<UBRScriptBehaviour>(A, MakeUniqueObjectName(A, UBRScriptBehaviour::StaticClass(), TEXT("BR_script")));
	B->Type = TEXT("script");
	TSharedPtr<FJsonObject> P = Params.IsValid() ? Params : MakeShared<FJsonObject>();
	P->SetStringField(TEXT("file"), Rel);
	B->Configure(P, nullptr);
	A->AddInstanceComponent(B);
	B->RegisterComponent();   // BeginPlay -> instance + on_spawn
	return B->GetInstanceId();
}

int32 UBRScriptSubsystem::RemoveScriptsFrom(AActor* A, const FString& File)
{
	if (!IsValid(A))
	{
		return 0;
	}
	const FString Rel = File.IsEmpty() ? FString() : ResolveScriptPath(File);
	TInlineComponentArray<UBRScriptBehaviour*> Bs(A);
	int32 N = 0;
	for (UBRScriptBehaviour* B : Bs)
	{
		if (IsValid(B) && (Rel.IsEmpty() || ResolveScriptPath(B->File) == Rel))
		{
			B->DestroyComponent();   // EndPlay -> DestroyInstance (on_destroy)
			++N;
		}
	}
	return N;
}

TArray<FString> UBRScriptSubsystem::ScriptsOn(AActor* A) const
{
	TArray<FString> Out;
	if (IsValid(A))
	{
		TInlineComponentArray<UBRScriptBehaviour*> Bs(A);
		for (UBRScriptBehaviour* B : Bs)
		{
			if (IsValid(B))
			{
				Out.Add(ResolveScriptPath(B->File));
			}
		}
	}
	return Out;
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
FString UBRScriptSubsystem::RunConsole(const FString& Code, bool& bOk)
{
	bOk = false;
	TSharedPtr<FInstance>* C = Instances.Find(ConsoleId);
	if (!L || !C)
	{
		return TEXT("Lua is not running");
	}
	FString Out;
	FString* PrevCapture = Capture;
	Capture = &Out;
	const FTCHARToUTF8 AsExpr(*(TEXT("return ") + Code));
	const FTCHARToUTF8 AsStmt(*Code);
	const int32 EnvRef = (*C)->EnvRef;
	const int32 Prev = Current;
	Current = ConsoleId;
	FString Err;
	bOk = Protected(ConsoleMs, [&](lua_State* S)
	{
		if (luaL_loadbufferx(S, AsExpr.Get(), AsExpr.Length(), "=console", "t") != LUA_OK)
		{
			lua_pop(S, 1);
			if (luaL_loadbufferx(S, AsStmt.Get(), AsStmt.Length(), "=console", "t") != LUA_OK)
			{
				lua_error(S);
			}
		}
		lua_rawgeti(S, LUA_REGISTRYINDEX, EnvRef);
		lua_setupvalue(S, -2, 1);
		const int Base = lua_gettop(S) - 1;
		lua_call(S, 0, LUA_MULTRET);
		const int N = lua_gettop(S) - Base;
		for (int K = 1; K <= N; ++K)
		{
			const char* T = luaL_tolstring(S, Base + K, nullptr);
			TakeOutput(UTF8_TO_TCHAR(T));
			lua_pop(S, 1);
		}
	}, &Err);
	Current = Prev;
	Capture = PrevCapture;
	if (!bOk)
	{
		Out += ShortError(Err);
		Report(1, FString::Printf(TEXT("Lua error (console): %s"), *ShortError(Err)));
	}
	return Out.TrimEnd();
}

FString UBRScriptSubsystem::RunFile(const FString& RelFile, bool& bOk)
{
	bOk = false;
	FString Rel = RelFile.TrimStartAndEnd();
	Rel.ReplaceInline(TEXT("\\"), TEXT("/"));
	Rel.RemoveFromStart(TEXT("Config/BRData/"));
	if (Rel.IsEmpty() || Rel.Contains(TEXT("..")) || Rel.Contains(TEXT(":")) || !Rel.EndsWith(TEXT(".lua")))
	{
		return TEXT("usage: lua.run Scripts/<file>.lua");
	}
	TArray<ANSICHAR> Src;
	FString Err;
	if (!ReadScript(Rel, Src, Err))
	{
		return Err;
	}
	TSharedPtr<FInstance>* C = Instances.Find(ConsoleId);
	if (!L || !C)
	{
		return TEXT("Lua is not running");
	}
	FString Out;
	FString* PrevCapture = Capture;
	Capture = &Out;
	const FTCHARToUTF8 Name(*(TEXT("@") + Rel));
	const int32 EnvRef = (*C)->EnvRef;
	const int32 Prev = Current;
	Current = ConsoleId;
	bOk = Protected(ConsoleMs, [&](lua_State* S)
	{
		if (luaL_loadbufferx(S, Src.GetData(), Src.Num(), Name.Get(), "t") != LUA_OK)
		{
			lua_error(S);
		}
		lua_rawgeti(S, LUA_REGISTRYINDEX, EnvRef);
		lua_setupvalue(S, -2, 1);
		lua_call(S, 0, 0);
	}, &Err);
	Current = Prev;
	Capture = PrevCapture;
	if (!bOk)
	{
		Out += ShortError(Err);
		Report(1, FString::Printf(TEXT("Lua error in %s: %s"), *Rel, *ShortError(Err)));
	}
	else
	{
		Out += FString::Printf(TEXT("ran %s"), *Rel);
	}
	return Out.TrimEnd();
}

FString UBRScriptSubsystem::CheckAll(int32& OutErrors)
{
	OutErrors = 0;
	TArray<FString> Problems;
	int32 NJson = 0, NLua = 0;
	const FString Root = DataRoot();
	TArray<FString> Files;
	IFileManager::Get().FindFilesRecursive(Files, *Root, TEXT("*.json"), true, false);
	for (const FString& F : Files)
	{
		++NJson;
		FString Err;
		if (!BRData::LoadJsonFile(F, &Err))
		{
			FString Rel = F;
			FPaths::MakePathRelativeTo(Rel, *(Root / TEXT("")));
			Problems.Add(FString::Printf(TEXT("JSON  %s: %s"), *Rel, *Err));
		}
	}
	TArray<FString> Scripts;
	IFileManager::Get().FindFilesRecursive(Scripts, *(Root / TEXT("Scripts")), TEXT("*.lua"), true, false);
	for (const FString& F : Scripts)
	{
		++NLua;
		FString Rel = F;
		FPaths::MakePathRelativeTo(Rel, *(Root / TEXT("")));
		TArray<ANSICHAR> Src;
		FString Err;
		if (!ReadScript(Rel, Src, Err))
		{
			Problems.Add(FString::Printf(TEXT("LUA   %s: %s"), *Rel, *Err));
			continue;
		}
		const FTCHARToUTF8 Name(*(TEXT("@") + Rel));
		if (!Protected(ConsoleMs, [&](lua_State* S)
		{
			if (luaL_loadbufferx(S, Src.GetData(), Src.Num(), Name.Get(), "t") != LUA_OK)
			{
				lua_error(S);
			}
		}, &Err))
		{
			Problems.Add(FString::Printf(TEXT("LUA   %s"), *ShortError(Err)));
		}
	}
	// spawnables: behaviours exist, script files exist
	BRData::EnsureLoaded();
	for (const FName Id : BRData::SpawnableIds())
	{
		const FBRSpawnDef* D = BRData::FindSpawnable(Id);
		const TArray<TSharedPtr<FJsonValue>>* Bs = nullptr;
		if (!D || !D->Json || !D->Json->TryGetArrayField(TEXT("behaviours"), Bs))
		{
			continue;
		}
		int32 NScript = 0;
		for (const TSharedPtr<FJsonValue>& B : *Bs)
		{
			const FString Type = B->Type == EJson::String ? B->AsString() : B->Type == EJson::Object ? BRData::Str(B->AsObject(), TEXT("type")) : FString();
			if (!BRBehaviours::Find(Type))
			{
				Problems.Add(FString::Printf(TEXT("SPAWN %s: unknown behaviour '%s' (known: %s)"), *Id.ToString(), *Type, *FString::Join(BRBehaviours::Types(), TEXT(", "))));
				continue;
			}
			if (Type.Equals(TEXT("script"), ESearchCase::IgnoreCase))
			{
				++NScript;
				const FString File = B->Type == EJson::Object ? BRData::Str(B->AsObject(), TEXT("file")) : FString();
				const FString Rel = ResolveScriptPath(File);
				if (Rel.IsEmpty() || !IFileManager::Get().FileExists(*(Root / Rel)))
				{
					Problems.Add(FString::Printf(TEXT("SPAWN %s: script file '%s' not found"), *Id.ToString(), *File));
				}
			}
		}
		if (NScript > 1)
		{
			Problems.Add(FString::Printf(TEXT("SPAWN %s: more than one \"script\" behaviour (use one script file per spawnable)"), *Id.ToString()));
		}
	}
	OutErrors = Problems.Num();
	FString Out = FString::Printf(TEXT("br.lua.check: %d JSON files, %d Lua scripts, %d spawnables, %d materials (data v%d): %s"), NJson, NLua,
	                              BRData::SpawnableIds().Num(), BRData::MaterialIds().Num(), BRData::Version(), Problems.Num() == 0 ? TEXT("OK") : TEXT("PROBLEMS"));
	for (const FString& P : Problems)
	{
		Out += TEXT("\n  ") + P;
	}
	const TArray<FString> Recent = RecentErrors(120.0);
	if (Recent.Num() > 0)
	{
		Out += FString::Printf(TEXT("\n  runtime errors in the last 2 min (%d):"), Recent.Num());
		for (int32 I = FMath::Max(0, Recent.Num() - 6); I < Recent.Num(); ++I)
		{
			Out += TEXT("\n    ") + Recent[I];
		}
	}
	return Out;
}

FString UBRScriptSubsystem::Status() const
{
	int32 NObj = 0, NWorld = 0;
	TMap<FString, int32> PerFile;
	for (const auto& KV : Instances)
	{
		if (KV.Value->Kind == EKind::Object) ++NObj;
		if (KV.Value->Kind == EKind::World) ++NWorld;
		if (!KV.Value->File.IsEmpty()) PerFile.FindOrAdd(KV.Value->File)++;
	}
	FString Files;
	for (const auto& KV : PerFile)
	{
		Files += FString::Printf(TEXT(" %s x%d;"), *KV.Key, KV.Value);
	}
	int32 NTimers = 0;
	for (const FTimer& T : Timers) NTimers += T.bDead ? 0 : 1;
	return FString::Printf(TEXT("%s: %d object scripts, %d world scripts, %d timers, %d listeners, memory %.2f / %.0f MB (peak %.2f);%s"),
	                       UTF8_TO_TCHAR(LUA_RELEASE), NObj, NWorld, NTimers, Listeners.Num(), Mem.Used / 1048576.0, Mem.Limit / 1048576.0,
	                       Mem.Peak / 1048576.0, *Files);
}

// ─── messages ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRScriptSubsystem::Report(uint8 Kind, const FString& Text)
{
	if (Kind == 1)
	{
		UE_LOG(LogBRScript, Error, TEXT("%s"), *Text);
	}
	else if (Kind == 2)
	{
		UE_LOG(LogBRScript, Warning, TEXT("%s"), *Text);
	}
	else
	{
		UE_LOG(LogBRScript, Display, TEXT("%s"), *Text);
	}
	FBRScriptLine Ln;
	Ln.Serial = ++LineSerial;
	Ln.Time = FPlatformTime::Seconds();
	Ln.Kind = Kind;
	Ln.Text = Text;
	Lines.Add(MoveTemp(Ln));
	if (Lines.Num() > 300)
	{
		Lines.RemoveAt(0, Lines.Num() - 300);
	}
	PendingOutbox.Add(FString::Printf(TEXT("[%s] %s%s"), *FDateTime::Now().ToString(TEXT("%H:%M:%S")),
	                                  Kind == 1 ? TEXT("LUA ERROR: ") : Kind == 2 ? TEXT("lua warning: ") : TEXT("lua: "), *Text));
}

TArray<FString> UBRScriptSubsystem::RecentErrors(double WithinS) const
{
	TArray<FString> Out;
	const double Now = FPlatformTime::Seconds();
	for (const FBRScriptLine& Ln : Lines)
	{
		if (Ln.Kind == 1 && Now - Ln.Time <= WithinS)
		{
			Out.Add(Ln.Text);
		}
	}
	return Out;
}

void UBRScriptSubsystem::FlushOutbox()
{
	if (PendingOutbox.Num() > 0)
	{
		AppendOutboxFile(FString::Join(PendingOutbox, TEXT("\n")) + TEXT("\n"));
		PendingOutbox.Reset();
	}
}

// ─── objects / helpers for the bindings ─────────────────────────────────────────────────────────────────────────────
void UBRScriptSubsystem::PushObject(lua_State* S, AActor* A)
{
	if (!IsValid(A))
	{
		lua_pushnil(S);
		return;
	}
	int32 Id;
	if (const int32* H = HandleOf.Find(A))
	{
		Id = *H;
	}
	else
	{
		Id = NextHandle++;
		HandleOf.Add(A, Id);
		Handles.Add(Id, A);
	}
	lua_rawgeti(S, LUA_REGISTRYINDEX, ObjCacheRef);
	if (lua_rawgeti(S, -1, Id) == LUA_TUSERDATA)
	{
		lua_remove(S, -2);
		return;
	}
	lua_pop(S, 1);
	int32* U = static_cast<int32*>(lua_newuserdatauv(S, sizeof(int32), 0));
	*U = Id;
	luaL_setmetatable(S, "BRObj");
	lua_pushvalue(S, -1);
	lua_rawseti(S, -3, Id);
	lua_remove(S, -2);
}

AActor* UBRScriptSubsystem::ToActor(lua_State* S, int Idx) const
{
	const int32* U = static_cast<const int32*>(luaL_testudata(S, Idx, "BRObj"));
	if (!U)
	{
		return nullptr;
	}
	const TWeakObjectPtr<AActor>* W = Handles.Find(*U);
	AActor* A = W ? W->Get() : nullptr;
	return IsValid(A) && !IsPendingDestroy(A) ? A : nullptr;
}

void UBRScriptSubsystem::PushVec(lua_State* S, const FVector& V) const
{
	lua_createtable(S, 0, 3);
	lua_pushnumber(S, V.X);
	lua_setfield(S, -2, "x");
	lua_pushnumber(S, V.Y);
	lua_setfield(S, -2, "y");
	lua_pushnumber(S, V.Z);
	lua_setfield(S, -2, "z");
	lua_rawgeti(S, LUA_REGISTRYINDEX, VecMtRef);
	lua_setmetatable(S, -2);
}

void UBRScriptSubsystem::PushJson(lua_State* S, const TSharedPtr<FJsonValue>& V, int32 Depth) const
{
	if (!V.IsValid() || Depth > 24)
	{
		lua_pushnil(S);
		return;
	}
	luaL_checkstack(S, 4, "JSON too deep");
	switch (V->Type)
	{
	case EJson::Boolean:
		lua_pushboolean(S, V->AsBool() ? 1 : 0);
		break;
	case EJson::Number:
	{
		const double D = V->AsNumber();
		if (FMath::Abs(D) < 9.0e15 && D == FMath::FloorToDouble(D))
		{
			lua_pushinteger(S, static_cast<lua_Integer>(D));
		}
		else
		{
			lua_pushnumber(S, D);
		}
		break;
	}
	case EJson::String:
		lua_pushstring(S, TCHAR_TO_UTF8(*V->AsString()));
		break;
	case EJson::Array:
	{
		const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
		lua_createtable(S, A.Num(), 0);
		for (int32 I = 0; I < A.Num(); ++I)
		{
			PushJson(S, A[I], Depth + 1);
			lua_rawseti(S, -2, I + 1);
		}
		break;
	}
	case EJson::Object:
		PushJsonObject(S, V->AsObject());
		break;
	default:
		lua_pushnil(S);
		break;
	}
}

void UBRScriptSubsystem::PushJsonObject(lua_State* S, const TSharedPtr<FJsonObject>& O) const
{
	lua_createtable(S, 0, O.IsValid() ? O->Values.Num() : 0);
	if (!O.IsValid())
	{
		return;
	}
	for (const auto& KV : O->Values)
	{
		lua_pushstring(S, TCHAR_TO_UTF8(*FString(KV.Key)));
		PushJson(S, KV.Value, 1);
		lua_rawset(S, -3);
	}
}

TSharedPtr<FJsonValue> UBRScriptSubsystem::ToJson(lua_State* S, int Idx, int32 Depth) const
{
	Idx = lua_absindex(S, Idx);
	switch (lua_type(S, Idx))
	{
	case LUA_TBOOLEAN:
		return MakeShared<FJsonValueBoolean>(lua_toboolean(S, Idx) != 0);
	case LUA_TNUMBER:
		return MakeShared<FJsonValueNumber>(lua_tonumber(S, Idx));
	case LUA_TSTRING:
		return MakeShared<FJsonValueString>(UTF8_TO_TCHAR(lua_tostring(S, Idx)));
	case LUA_TUSERDATA:
		if (AActor* A = ToActor(S, Idx))
		{
			return MakeShared<FJsonValueString>(A->GetName());
		}
		return MakeShared<FJsonValueNull>();
	case LUA_TTABLE:
	{
		if (Depth > 24 || !lua_checkstack(S, 4))
		{
			return MakeShared<FJsonValueNull>();
		}
		// vector -> [x, y, z]
		if (lua_getmetatable(S, Idx))
		{
			lua_rawgeti(S, LUA_REGISTRYINDEX, VecMtRef);
			const bool bVec = lua_rawequal(S, -1, -2) != 0;
			lua_pop(S, 2);
			if (bVec)
			{
				TArray<TSharedPtr<FJsonValue>> A;
				for (const char* K : {"x", "y", "z"})
				{
					lua_getfield(S, Idx, K);
					A.Add(MakeShared<FJsonValueNumber>(lua_tonumber(S, -1)));
					lua_pop(S, 1);
				}
				return MakeShared<FJsonValueArray>(A);
			}
		}
		const lua_Unsigned N = lua_rawlen(S, Idx);
		int32 Count = 0;
		lua_pushnil(S);
		while (lua_next(S, Idx) != 0)
		{
			++Count;
			lua_pop(S, 1);
		}
		if (N > 0 && static_cast<lua_Unsigned>(Count) == N)
		{
			TArray<TSharedPtr<FJsonValue>> A;
			for (lua_Unsigned I = 1; I <= N; ++I)
			{
				lua_rawgeti(S, Idx, static_cast<lua_Integer>(I));
				A.Add(ToJson(S, -1, Depth + 1));
				lua_pop(S, 1);
			}
			return MakeShared<FJsonValueArray>(A);
		}
		TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
		lua_pushnil(S);
		while (lua_next(S, Idx) != 0)
		{
			FString Key;
			if (lua_type(S, -2) == LUA_TSTRING)
			{
				Key = UTF8_TO_TCHAR(lua_tostring(S, -2));
			}
			else if (lua_type(S, -2) == LUA_TNUMBER)
			{
				Key = FString::Printf(TEXT("%lld"), static_cast<long long>(lua_tointeger(S, -2)));
			}
			if (!Key.IsEmpty())
			{
				O->SetField(Key, ToJson(S, -1, Depth + 1));
			}
			lua_pop(S, 1);
		}
		return MakeShared<FJsonValueObject>(O);
	}
	default:
		return MakeShared<FJsonValueNull>();
	}
}

const TArray<TWeakObjectPtr<AActor>>& UBRScriptSubsystem::SpawnedActors()
{
	if (SpawnedFrame != GFrameCounter)
	{
		SpawnedFrame = GFrameCounter;
		SpawnedCache.Reset();
		if (UWorld* W = GetWorld())
		{
			static const FName Tag(TEXT("BRSpawned"));
			for (TActorIterator<AActor> It(W); It; ++It)
			{
				if (IsValid(*It) && It->ActorHasTag(Tag) && !IsPendingDestroy(*It))
				{
					SpawnedCache.Add(*It);
				}
			}
		}
	}
	return SpawnedCache;
}

void UBRScriptSubsystem::DestroyLater(AActor* A)
{
	if (IsValid(A) && !IsPendingDestroy(A))
	{
		A->SetActorHiddenInGame(true);
		A->SetActorEnableCollision(false);
		if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(A->GetRootComponent()))
		{
			P->SetSimulatePhysics(false);
		}
		PendingDestroy.Add(A);
		SpawnedFrame = 0;
	}
}

UPrimitiveComponent* UBRScriptSubsystem::ObjectBody(AActor* A)
{
	if (!IsValid(A))
	{
		return nullptr;
	}
	UPrimitiveComponent* Root = Cast<UPrimitiveComponent>(A->GetRootComponent());
	if (Root && Root->IsVisible() && Root->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
	{
		return Root;
	}
	TInlineComponentArray<UPrimitiveComponent*> Ps(A);
	UPrimitiveComponent* Best = nullptr;
	for (UPrimitiveComponent* P : Ps)
	{
		if (!P->IsRegistered() || !P->IsVisible())
		{
			continue;
		}
		if (P->IsSimulatingPhysics())
		{
			return P;
		}
		if (!Best && P->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
		{
			Best = P;
		}
	}
	return Best ? Best : Root ? Root : A->FindComponentByClass<UPrimitiveComponent>();
}

FVector UBRScriptSubsystem::ObjectPos(AActor* A)
{
	UPrimitiveComponent* B = ObjectBody(A);
	return B && B != A->GetRootComponent() ? B->GetComponentLocation() : A->GetActorLocation();
}

void UBRScriptSubsystem::QueueKick(AActor* A, uint8 Kind, const FVector& V, const FVector& At, bool bAt)
{
	FKick K;
	K.Actor = A;
	K.Kind = Kind;
	K.V = V;
	K.At = At;
	K.bAt = bAt;
	Kicks.Add(K);
}

void UBRScriptSubsystem::ApplyKicks()
{
	TArray<FKick> Now = MoveTemp(Kicks);
	Kicks.Reset();
	for (const FKick& K : Now)
	{
		UPrimitiveComponent* B = ObjectBody(K.Actor.Get());
		if (!B || !B->IsSimulatingPhysics())
		{
			continue;
		}
		switch (K.Kind)
		{
		case 0: B->AddImpulse(K.V, NAME_None, true); break;
		case 1: if (K.bAt) B->AddImpulseAtLocation(K.V, K.At); else B->AddImpulse(K.V); break;
		case 2: B->SetPhysicsLinearVelocity(K.V); break;
		case 3: B->AddImpulse(K.V * (1.0 / 60.0)); break;
		case 4: B->SetPhysicsAngularVelocityInDegrees(K.V); break;
		default: break;
		}
	}
}

int32 UBRScriptSubsystem::NoteSpawn()
{
	return ++SpawnsThisCall;
}

double UBRScriptSubsystem::GameTime() const
{
	const UWorld* W = GetWorld();
	return W ? W->GetTimeSeconds() : 0.0;
}

int32 UBRScriptSubsystem::AddTimer(double DelayS, double IntervalS, int Fn)
{
	int32 Live = 0;
	for (const FTimer& T : Timers) Live += T.bDead ? 0 : 1;
	if (!L || Live >= MaxTimers)
	{
		return 0;
	}
	Fn = lua_absindex(L, Fn);
	FTimer T;
	T.Id = NextTimer++;
	T.Owner = Current;
	T.Next = GameTime() + FMath::Max(0.0, DelayS);
	T.Interval = IntervalS > 0.0 ? FMath::Max(0.02, IntervalS) : 0.0;
	lua_rawgeti(L, LUA_REGISTRYINDEX, TimerFnRef);
	lua_pushvalue(L, Fn);
	lua_rawseti(L, -2, T.Id);
	lua_pop(L, 1);
	Timers.Add(T);
	return T.Id;
}

bool UBRScriptSubsystem::CancelTimer(int32 Id)
{
	for (FTimer& T : Timers)
	{
		if (T.Id == Id && !T.bDead)
		{
			T.bDead = true;
			return true;
		}
	}
	return false;
}

int32 UBRScriptSubsystem::AddListener(FName Event, int Fn)
{
	if (!L)
	{
		return 0;
	}
	Fn = lua_absindex(L, Fn);
	FListener Ls;
	Ls.Id = NextTimer++;
	Ls.Owner = Current;
	Ls.Event = Event;
	lua_rawgeti(L, LUA_REGISTRYINDEX, TimerFnRef);
	lua_pushvalue(L, Fn);
	lua_rawseti(L, -2, Ls.Id);
	lua_pop(L, 1);
	Listeners.Add(Ls);
	return Ls.Id;
}

bool UBRScriptSubsystem::RemoveListener(int32 Id)
{
	for (FListener& Ls : Listeners)
	{
		if (Ls.Id == Id && !Ls.bDead)
		{
			Ls.bDead = true;
			return true;
		}
	}
	return CancelTimer(Id);
}

// ─── tick: deferred destroys, files, timers, events ─────────────────────────────────────────────────────────────────
void UBRScriptSubsystem::Tick(float DeltaTime)
{
	Dt = DeltaTime;
	if (!L)
	{
		return;
	}
	ApplyKicks();
	for (const TWeakObjectPtr<AActor>& W : PendingDestroy)
	{
		if (AActor* A = W.Get())
		{
			A->Destroy();
		}
	}
	PendingDestroy.Reset();

	if (ConfigVersion != BRData::Version())
	{
		const SIZE_T OldLimit = Mem.Limit;
		ReadConfig();
		if (OldLimit != Mem.Limit)
		{
			UE_LOG(LogBRScript, Log, TEXT("Lua memory cap now %.0f MB"), Mem.Limit / 1048576.0);
		}
	}

	if (!bWorldStarted)
	{
		const UBRSpawnSubsystem* Sp = GetWorld()->GetSubsystem<UBRSpawnSubsystem>();
		if (Sp && Sp->IsWorldReady())
		{
			bWorldStarted = true;
			StartWorldScripts();
		}
	}

	PollT += DeltaTime;
	if (PollT >= 1.0f)
	{
		PollT = 0.f;
		PollFiles();
		// forget handles of destroyed actors
		for (auto It = Handles.CreateIterator(); It; ++It)
		{
			if (!It.Value().IsValid())
			{
				lua_rawgeti(L, LUA_REGISTRYINDEX, ObjDataRef);
				lua_pushnil(L);
				lua_rawseti(L, -2, It.Key());
				lua_pop(L, 1);
				It.RemoveCurrent();
			}
		}
		for (auto It = HandleOf.CreateIterator(); It; ++It)
		{
			if (!It.Key().ResolveObjectPtr())
			{
				It.RemoveCurrent();
			}
		}
	}

	RunTimers();
	PollShots();
	DispatchEvent(TEXT("tick"), HTick, "on_tick", [DeltaTime](lua_State* S)
	{
		lua_pushnumber(S, DeltaTime);
		return 1;
	});

	// object instances whose actor vanished without EndPlay (level unload, Destroy from elsewhere)
	TArray<int32> Gone;
	for (const auto& KV : Instances)
	{
		if (KV.Value->Kind == EKind::Object && !KV.Value->Owner.IsValid())
		{
			Gone.Add(KV.Key);
		}
	}
	for (int32 Id : Gone)
	{
		TSharedPtr<FInstance> I = Instances[Id];
		I->bDead = true;
		UnloadInstance(I);
		Instances.Remove(Id);
	}
	FlushOutbox();
}

void UBRScriptSubsystem::ScanScripts(TMap<FString, FDateTime>& Out) const
{
	const FString Root = DataRoot();
	const FString Dir = Root / TEXT("Scripts");
	IFileManager::Get().IterateDirectoryStatRecursively(*Dir, [&Out, &Root](const TCHAR* Path, const FFileStatData& Stat)
	{
		FString P(Path);
		if (!Stat.bIsDirectory && P.EndsWith(TEXT(".lua")))
		{
			P.ReplaceInline(TEXT("\\"), TEXT("/"));
			FPaths::MakePathRelativeTo(P, *(Root / TEXT("")));
			Out.Add(P, Stat.ModificationTime);
		}
		return true;
	});
}

void UBRScriptSubsystem::PollFiles()
{
	TMap<FString, FDateTime> Now;
	ScanScripts(Now);
	TSet<FString> Changed;
	for (const auto& KV : Now)
	{
		const FDateTime* Old = Stamps.Find(KV.Key);
		if (!Old || *Old != KV.Value)
		{
			Changed.Add(KV.Key);
		}
	}
	TSet<FString> Removed;
	for (const auto& KV : Stamps)
	{
		if (!Now.Contains(KV.Key))
		{
			Removed.Add(KV.Key);
		}
	}
	const bool bFirst = Stamps.Num() == 0 && Now.Num() > 0 && !bWorldStarted;
	Stamps = MoveTemp(Now);
	if (bFirst || (Changed.Num() == 0 && Removed.Num() == 0))
	{
		return;
	}
	TArray<TSharedPtr<FInstance>> ToReload, ToKill;
	for (const auto& KV : Instances)
	{
		const TSharedPtr<FInstance>& I = KV.Value;
		if (I->Kind == EKind::Console || I->bDead)
		{
			continue;
		}
		if (Changed.Contains(I->File))
		{
			ToReload.Add(I);
		}
		else if (Removed.Contains(I->File) && I->Kind == EKind::World)
		{
			ToKill.Add(I);
		}
	}
	TMap<FString, int32> Count;
	for (const TSharedPtr<FInstance>& I : ToReload)
	{
		ReloadInstance(I);
		Count.FindOrAdd(I->File)++;
	}
	for (const TSharedPtr<FInstance>& I : ToKill)
	{
		DestroyInstance(I->Id);
	}
	// new world scripts
	if (bWorldStarted)
	{
		for (const FString& F : Changed)
		{
			if (F.StartsWith(TEXT("Scripts/autorun/")) && !Count.Contains(F))
			{
				TSharedPtr<FInstance> I = MakeShared<FInstance>();
				I->Id = NextInstance++;
				I->Kind = EKind::World;
				I->File = F;
				Instances.Add(I->Id, I);
				ReloadInstance(I);
				Count.Add(F, 1);
			}
		}
	}
	for (const FString& F : Changed)
	{
		Report(0, Count.Contains(F) ? FString::Printf(TEXT("%s reloaded (%d running)"), *F, Count[F]) : FString::Printf(TEXT("%s saved (not used by anything yet)"), *F));
	}
}

void UBRScriptSubsystem::StartWorldScripts()
{
	TMap<FString, FDateTime> Now;
	ScanScripts(Now);
	if (Stamps.Num() == 0)
	{
		Stamps = Now;
	}
	int32 N = 0;
	for (const auto& KV : Now)
	{
		if (KV.Key.StartsWith(TEXT("Scripts/autorun/")))
		{
			TSharedPtr<FInstance> I = MakeShared<FInstance>();
			I->Id = NextInstance++;
			I->Kind = EKind::World;
			I->File = KV.Key;
			Instances.Add(I->Id, I);
			ReloadInstance(I);
			++N;
		}
	}
	UE_LOG(LogBRScript, Log, TEXT("world ready: %d autorun scripts started; %s"), N, *Status());
}

void UBRScriptSubsystem::RunTimers()
{
	const double Now = GameTime();
	const int32 N = Timers.Num();
	for (int32 Idx = 0; Idx < N && Idx < Timers.Num(); ++Idx)
	{
		if (Timers[Idx].bDead || Timers[Idx].Next > Now)
		{
			continue;
		}
		const int32 Owner = Timers[Idx].Owner;
		const TSharedPtr<FInstance>* OwnerI = Instances.Find(Owner);
		if (!OwnerI || (*OwnerI)->bDead)
		{
			Timers[Idx].bDead = true;
			continue;
		}
		const int32 Id = Timers[Idx].Id;
		const int32 Prev = Current;
		Current = Owner;
		FString Err;
		const bool bOk = Protected(HandlerMs, [&](lua_State* S)
		{
			lua_rawgeti(S, LUA_REGISTRYINDEX, TimerFnRef);
			lua_rawgeti(S, -1, Id);
			lua_call(S, 0, 0);
		}, &Err);
		Current = Prev;
		FTimer& T = Timers[Idx];
		if (!bOk)
		{
			++T.Errors;
			const bool bStop = T.Interval <= 0.0 || T.Errors >= 3;
			const FString Who = (*OwnerI)->File.IsEmpty() ? FString(TEXT("console")) : (*OwnerI)->File;
			Report(1, FString::Printf(TEXT("Lua error in a timer of %s: %s%s"), *Who, *ShortError(Err), bStop && T.Interval > 0.0 ? TEXT("  [timer cancelled]") : TEXT("")));
			if (bStop)
			{
				T.bDead = true;
			}
		}
		if (T.Interval > 0.0)
		{
			T.Next = FMath::Max(T.Next + T.Interval, Now);
		}
		else
		{
			T.bDead = true;
		}
	}
	// drop dead timers / listeners and their functions
	bool bAny = false;
	for (const FTimer& T : Timers) bAny |= T.bDead;
	for (const FListener& Ls : Listeners) bAny |= Ls.bDead;
	if (bAny && L)
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, TimerFnRef);
		for (const FTimer& T : Timers)
		{
			if (T.bDead)
			{
				lua_pushnil(L);
				lua_rawseti(L, -2, T.Id);
			}
		}
		for (const FListener& Ls : Listeners)
		{
			if (Ls.bDead)
			{
				lua_pushnil(L);
				lua_rawseti(L, -2, Ls.Id);
			}
		}
		lua_pop(L, 1);
		Timers.RemoveAll([](const FTimer& T) { return T.bDead; });
		Listeners.RemoveAll([](const FListener& Ls) { return Ls.bDead; });
	}
}

void UBRScriptSubsystem::DispatchEvent(FName Event, uint32 Bit, const char* Handler, TFunctionRef<int(lua_State*)> Push)
{
	// listeners registered with br.on(event, fn)
	const int32 N = Listeners.Num();
	for (int32 Idx = 0; Idx < N && Idx < Listeners.Num(); ++Idx)
	{
		if (Listeners[Idx].bDead || Listeners[Idx].Event != Event)
		{
			continue;
		}
		const int32 Id = Listeners[Idx].Id;
		const int32 Owner = Listeners[Idx].Owner;
		const TSharedPtr<FInstance>* OwnerI = Instances.Find(Owner);
		if (!OwnerI || (*OwnerI)->bDead)
		{
			Listeners[Idx].bDead = true;
			continue;
		}
		const int32 Prev = Current;
		Current = Owner;
		FString Err;
		const bool bOk = Protected(Bit == HTick ? TickMs : HandlerMs, [&](lua_State* S)
		{
			lua_rawgeti(S, LUA_REGISTRYINDEX, TimerFnRef);
			lua_rawgeti(S, -1, Id);
			const int NA = Push(S);
			lua_call(S, NA, 0);
		}, &Err);
		Current = Prev;
		if (!bOk)
		{
			Listeners[Idx].bDead = true;
			Report(1, FString::Printf(TEXT("Lua error in br.on('%s') handler: %s  [handler removed]"), *Event.ToString(), *ShortError(Err)));
		}
	}
	// handlers defined by scripts (on_tick, on_shot)
	TArray<TSharedPtr<FInstance>> Targets;
	for (const auto& KV : Instances)
	{
		if ((KV.Value->Has & Bit) && !(KV.Value->Disabled & Bit) && !KV.Value->bDead)
		{
			Targets.Add(KV.Value);
		}
	}
	for (const TSharedPtr<FInstance>& I : Targets)
	{
		Invoke(I, Handler, Bit, Push, [](lua_State*) {}, Bit == HTick ? TickMs : HandlerMs);
	}
}

void UBRScriptSubsystem::PollShots()
{
	UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>();
	if (!Sh)
	{
		return;
	}
	const FBRShotCard& C = Sh->GetLastCard();
	if (C.N == 0 || C.N == LastCardN)
	{
		return;
	}
	LastCardN = C.N;
	Shots.Add(C);
	if (Shots.Num() > 8)
	{
		Shots.RemoveAt(0);
	}
	const FTCHARToUTF8 Gun(*C.Gun);
	const FTCHARToUTF8 Res(*C.Result);
	DispatchEvent(TEXT("shot"), HShot, "on_shot", [&](lua_State* S)
	{
		lua_createtable(S, 0, 9);
		lua_pushinteger(S, C.N);
		lua_setfield(S, -2, "n");
		lua_pushstring(S, Gun.Get());
		lua_setfield(S, -2, "gun");
		lua_pushstring(S, Res.Get());
		lua_setfield(S, -2, "result");
		PushVec(S, C.ImpactCm);
		lua_setfield(S, -2, "impact");
		lua_pushnumber(S, C.RangeM);
		lua_setfield(S, -2, "range");
		lua_pushnumber(S, C.TofS);
		lua_setfield(S, -2, "tof");
		lua_pushnumber(S, C.ImpactVelMs);
		lua_setfield(S, -2, "speed");
		lua_pushnumber(S, C.EnergyJ);
		lua_setfield(S, -2, "energy");
		lua_pushboolean(S, C.bHitTarget ? 1 : 0);
		lua_setfield(S, -2, "hit_target");
		return 1;
	});
}

// ─── console commands ───────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
	UBRScriptSubsystem* ScriptsOf(UWorld* W)
	{
		if (!W && GEngine)
		{
			for (const FWorldContext& C : GEngine->GetWorldContexts())
			{
				if (C.WorldType == EWorldType::Game || C.WorldType == EWorldType::PIE)
				{
					W = C.World();
					break;
				}
			}
		}
		return W ? W->GetSubsystem<UBRScriptSubsystem>() : nullptr;
	}

	void Emit(FOutputDevice& Ar, UBRScriptSubsystem* S, const FString& Header, const FString& Text)
	{
		TArray<FString> Ls;
		Text.ParseIntoArrayLines(Ls, false);
		for (const FString& Ln : Ls)
		{
			Ar.Log(Ln);
		}
		// results go to the outbox AFTER the inbox echo (Saved/BRLive): flushed by the subsystem's tick
		S->QueueOutbox(FString::Printf(TEXT("%s\n%s"), *Header, *Text));
	}

	bool LuaExec(UWorld* InWorld, const TCHAR* Cmd, FOutputDevice& Ar)
	{
		const TCHAR* Str = Cmd;
		while (FChar::IsWhitespace(*Str)) ++Str;
		FString Tok;
		while (*Str && !FChar::IsWhitespace(*Str)) Tok.AppendChar(*Str++);
		const FString Rest = FString(Str).TrimStartAndEnd();
		const bool bLua = Tok.Equals(TEXT("lua"), ESearchCase::IgnoreCase);
		const bool bRun = Tok.Equals(TEXT("lua.run"), ESearchCase::IgnoreCase);
		if (!bLua && !bRun)
		{
			return false;
		}
		UBRScriptSubsystem* S = ScriptsOf(InWorld);
		if (!S)
		{
			Ar.Log(TEXT("lua: no game world"));
			return true;
		}
		bool bOk = false;
		const FString Out = bRun ? S->RunFile(Rest, bOk) : (Rest.IsEmpty() ? FString(TEXT("usage: lua <code>   e.g. lua for _,o in ipairs(br.objects('steel_drum')) do o:add_vel(br.vec(0,0,600)) end")) : S->RunConsole(Rest, bOk));
		Emit(Ar, S, FString::Printf(TEXT("[%s] %s %s => %s"), *FDateTime::Now().ToString(TEXT("%H:%M:%S")), *Tok, *Rest.Left(160), bOk ? TEXT("ok") : TEXT("ERROR")), Out.IsEmpty() ? FString(TEXT("(no output)")) : Out);
		return true;
	}
	FStaticSelfRegisteringExec GLuaExec(&LuaExec);

	FAutoConsoleCommandWithWorldAndArgs GLuaCheck(TEXT("br.lua.check"), TEXT("Validate every Config/BRData JSON file, compile every Lua script, check spawnable script references"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
		{
			if (UBRScriptSubsystem* S = ScriptsOf(W))
			{
				int32 N = 0;
				BRData::Reload();
				Emit(*GLog, S, FString::Printf(TEXT("[%s] br.lua.check"), *FDateTime::Now().ToString(TEXT("%H:%M:%S"))), S->CheckAll(N));
			}
		}));
	FAutoConsoleCommandWithWorldAndArgs GLuaStatus(TEXT("br.lua.status"), TEXT("Lua scripts / memory / timers"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
		{
			if (UBRScriptSubsystem* S = ScriptsOf(W))
			{
				Emit(*GLog, S, TEXT("br.lua.status"), S->Status());
			}
		}));
	FAutoConsoleCommandWithWorldAndArgs GLuaErrors(TEXT("br.lua.errors"), TEXT("Recent Lua / data errors (last 10 min)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
		{
			if (UBRScriptSubsystem* S = ScriptsOf(W))
			{
				const TArray<FString> E = S->RecentErrors(600.0);
				Emit(*GLog, S, TEXT("br.lua.errors"), E.Num() == 0 ? FString(TEXT("no Lua errors in the last 10 min")) : FString::Join(E, TEXT("\n")));
			}
		}));
	FAutoConsoleCommandWithWorldAndArgs GLuaReset(TEXT("br.lua.reset"), TEXT("Restart the Lua VM (every script reloads)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
		{
			if (UBRScriptSubsystem* S = ScriptsOf(W))
			{
				S->ResetVM();
				Emit(*GLog, S, TEXT("br.lua.reset"), S->Status());
			}
		}));
}
