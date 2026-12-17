// BRCampaignValidate.cpp — W13 CORE: br.campaign.Validate, a lint of the mission files (SCHEMA.md). Flags unknown verbs /
// conditions / fields, missing actors / lines / spawnables / phases / codex ids / guns, malformed positions, unreachable
// phases. Output, per file:  BRCAMPAIGN VALIDATE <file> ERR|WARN <where>: <message>  and a summary line
//   BRCAMPAIGN VALIDATE <file> OK (n warnings)   |   BRCAMPAIGN VALIDATE <file> ERR (n errors, m warnings)
#include "Campaign/Runtime/BRCampaignRuntime.h"

#include "Campaign/BRCampaignTravel.h"   // W14 CORE
#include "Data/BRGameData.h"
#include "Data/BRMapProfile.h"   // W14 CORE
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "Game/BRLoadoutSubsystem.h"
#include "InputCoreTypes.h"
#include "Misc/PackageName.h"
#include "Weapon/BRRangeTargets.h"

void BRCampaignVerbList(TArray<FString>& Out);
FString BRCampaignVerbOf(const TSharedPtr<FJsonObject>& Act, int32* OutCount);

namespace BRCampVal
{
struct FCtx
{
	FBRCampaignRuntime* R = nullptr;
	FOutputDevice* Ar = nullptr;
	FString File;
	int32 Errors = 0, Warnings = 0;
	TSharedPtr<FJsonObject> M;
	TSet<FString> ActorNames, Groups, Phases, Courses, ObjectivesDef, Timers, RangeIds, CodexIds, Characters;
	TMap<FString, FString> ActorSpawn;
	TSet<FString> UsedObjectives;
	TSet<FString> StatsSet;   // stats a "stat" action of this mission sets

	void Err(const FString& Where, const FString& Msg)
	{
		++Errors;
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN VALIDATE %s ERR %s: %s"), *File, *Where, *Msg));
	}
	void Warn(const FString& Where, const FString& Msg)
	{
		++Warnings;
		FBRCampaignRuntime::Say(Ar, FString::Printf(TEXT("BRCAMPAIGN VALIDATE %s WARN %s: %s"), *File, *Where, *Msg));
	}
};

FString S(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	FString V;
	if (O.IsValid() && O->TryGetStringField(K, V)) { return V; }
	if (O.IsValid())
	{
		if (const TSharedPtr<FJsonValue> J = O->TryGetField(K); J.IsValid() && J->Type == EJson::Number) { return FString::SanitizeFloat(J->AsNumber()); }
	}
	return FString();
}
TSharedPtr<FJsonObject> Ob(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TSharedPtr<FJsonObject>* P = nullptr;
	return (O.IsValid() && O->TryGetObjectField(K, P) && P) ? *P : nullptr;
}
const TArray<TSharedPtr<FJsonValue>>* JA(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
	return (O.IsValid() && O->TryGetArrayField(K, P)) ? P : nullptr;
}
TArray<FString> List(const TSharedPtr<FJsonValue>& V)
{
	TArray<FString> Out;
	if (!V.IsValid()) { return Out; }
	if (V->Type == EJson::Array) { for (const TSharedPtr<FJsonValue>& E : V->AsArray()) { if (E.IsValid() && E->Type == EJson::String) { Out.Add(E->AsString()); } } }
	else if (V->Type == EJson::String) { Out.Add(V->AsString()); }
	return Out;
}

void CheckKeys(FCtx& C, const TSharedPtr<FJsonObject>& O, const TArray<FString>& Allowed, const FString& Where, bool bWarnOnly = false)
{
	if (!O.IsValid()) { return; }
	for (const auto& KV : O->Values)
	{
		const FString K(*KV.Key);
		if (K.StartsWith(TEXT("_")) || Allowed.Contains(K)) { continue; }
		if (bWarnOnly) { C.Warn(Where, FString::Printf(TEXT("unknown field '%s'"), *K)); }
		else { C.Err(Where, FString::Printf(TEXT("unknown field '%s' (allowed: %s; '_' keys are comments)"), *K, *FString::Join(Allowed, TEXT(" ")))); }
	}
}

bool LineExists(FCtx& C, const FString& Id) { return C.R->Lines().Contains(FName(*Id)); }

void CheckLine(FCtx& C, const FString& Id, const FString& Where)
{
	if (!LineExists(C, Id)) { C.Err(Where, FString::Printf(TEXT("unknown dialogue line '%s'"), *Id)); }
}

void CheckSelector(FCtx& C, const FString& SelIn, const FString& Where)
{
	const FString Sel = SelIn.TrimStartAndEnd();
	FString K, V;
	if (Sel.Split(TEXT("="), &K, &V))
	{
		K = K.TrimStartAndEnd().ToLower();
		V = V.TrimStartAndEnd();
		if (K == TEXT("role"))
		{
			static const TArray<FString> Roles = {TEXT("civilian"), TEXT("vip"), TEXT("agent"), TEXT("suspect"), TEXT("hostile"), TEXT("none")};
			if (!Roles.Contains(V.ToLower())) { C.Err(Where, FString::Printf(TEXT("selector: unknown role '%s'"), *V)); }
		}
		else if (K == TEXT("group")) { if (!C.Groups.Contains(V)) { C.Err(Where, FString::Printf(TEXT("selector: no actor in group '%s'"), *V)); } }
		else if (K != TEXT("spawn")) { C.Err(Where, FString::Printf(TEXT("selector: unknown key '%s' (role= group= spawn= or names)"), *K)); }
		return;
	}
	if (Sel == TEXT("all") || Sel == TEXT("*")) { return; }
	TArray<FString> Names;
	Sel.ParseIntoArray(Names, TEXT(","), true);
	for (const FString& N0 : Names)
	{
		const FString N = N0.TrimStartAndEnd().ToLower();
		if (!C.ActorNames.Contains(N) && N != TEXT("vip")) { C.Err(Where, FString::Printf(TEXT("unknown actor '%s'"), *N)); }
	}
}

void CheckActorRef(FCtx& C, const FString& Name, const FString& Where, bool bAllowPlayer = false)
{
	const FString N = Name.ToLower();
	if (bAllowPlayer && N == TEXT("player")) { return; }
	if (N == TEXT("vip")) { return; }
	if (!C.ActorNames.Contains(N)) { C.Err(Where, FString::Printf(TEXT("unknown actor '%s'"), *Name)); }
}

void CheckCond(FCtx& C, const FString& Text, const FString& Where)
{
	using namespace BRCampaignCond;
	if (Text.IsEmpty()) { C.Err(Where, TEXT("empty condition")); return; }
	FString Err;
	const TSharedPtr<FNode> N = Parse(Text, Err);
	if (!N) { C.Err(Where, FString::Printf(TEXT("condition '%s': %s"), *Text, *Err)); return; }
	TArray<const FAtom*> Atoms;
	CollectAtoms(N, Atoms);
	for (const FAtom* A : Atoms)
	{
		const FString W = FString::Printf(TEXT("%s '%s'"), *Where, *A->Raw);
		if (!A->Error.IsEmpty()) { C.Err(W, A->Error); continue; }
		const FString& Nm = A->Name;
		if ((Nm == TEXT("near") || Nm == TEXT("dist")) && A->Arg.Contains(TEXT(",")))
		{
			FString L, R;
			A->Arg.Split(TEXT(","), &L, &R);
			CheckActorRef(C, L.TrimStartAndEnd(), W);
			CheckActorRef(C, R.TrimStartAndEnd(), W);
		}
		else if (Nm == TEXT("down") || Nm == TEXT("dead") || Nm == TEXT("neutralized") || Nm == TEXT("surrendered") || Nm == TEXT("threat") || Nm == TEXT("fired") || Nm == TEXT("hit") ||
		    Nm == TEXT("aimed") || Nm == TEXT("spawned") || Nm == TEXT("moving") || Nm == TEXT("near") || Nm == TEXT("dist") || (Nm == TEXT("commanded") && !A->Arg.IsEmpty()))
		{
			CheckActorRef(C, A->Arg, W);
		}
		else if (Nm == TEXT("ruled"))
		{
			FString Who = A->Arg, What;
			A->Arg.Split(TEXT("="), &Who, &What);
			CheckActorRef(C, Who, W);
		}
		else if (Nm.StartsWith(TEXT("all_")) || Nm.StartsWith(TEXT("any_")) || Nm.StartsWith(TEXT("count_"))) { CheckSelector(C, A->Arg, W); }
		else if (Nm == TEXT("line_done") || Nm == TEXT("line_started")) { CheckLine(C, A->Arg, W); }
		else if (Nm == TEXT("course_done") || Nm == TEXT("course") || Nm == TEXT("course_pct")) { if (!C.Courses.Contains(A->Arg)) { C.Err(W, FString::Printf(TEXT("no course '%s' in this mission"), *A->Arg)); } }
		else if (Nm == TEXT("objective_done") || Nm == TEXT("objective_failed") || Nm == TEXT("progress"))
		{
			if (!C.ObjectivesDef.Contains(A->Arg)) { C.Err(W, FString::Printf(TEXT("no objective '%s' in this mission"), *A->Arg)); }
		}
		else if (Nm == TEXT("timer_done") || Nm == TEXT("timer_running") || Nm == TEXT("timer")) { if (!C.Timers.Contains(A->Arg)) { C.Err(W, FString::Printf(TEXT("no timer '%s' in this mission"), *A->Arg)); } }
		else if (Nm == TEXT("phase") || Nm == TEXT("visited")) { if (!C.Phases.Contains(A->Arg)) { C.Err(W, FString::Printf(TEXT("no phase '%s'"), *A->Arg)); } }
		else if (Nm == TEXT("rt_hit") || Nm == TEXT("rt_hits")) { if (!C.RangeIds.Contains(A->Arg)) { C.Err(W, FString::Printf(TEXT("unknown range target '%s'"), *A->Arg)); } }
		else if (Nm == TEXT("key")) { if (!FKey(*A->Arg).IsValid()) { C.Err(W, FString::Printf(TEXT("unknown key '%s' (EKeys names: Enter, SpaceBar, F, ...)"), *A->Arg)); } }
		else if (Nm == TEXT("stat") || Nm == TEXT("total"))
		{
			static const TArray<FString> Known = {TEXT("civ_hits"), TEXT("unjustified"), TEXT("premature"), TEXT("surrendered_hits"), TEXT("excessive"), TEXT("vip_hit"),
			                                      TEXT("agent_hits"), TEXT("player_hits"), TEXT("hostiles_down"), TEXT("threats_before_fire"), TEXT("shots"), TEXT("hits"),
			                                      TEXT("justified"), TEXT("justified_late"), TEXT("civ_deaths"), TEXT("agents_hit"), TEXT("hostile_shots"), TEXT("vip_shot"),
			                                      TEXT("qual"), TEXT("course_points"), TEXT("score"), TEXT("missions"), TEXT("early_shots"), TEXT("late_shots"),
			                                      TEXT("spotter_hits"), TEXT("spotter_misses"), TEXT("spotter_dv"), TEXT("spotter_dh")};
			if (!Known.Contains(A->Arg) && !A->Arg.StartsWith(TEXT("course")) && !(Nm == TEXT("stat") && C.StatsSet.Contains(A->Arg)))
			{
				C.Warn(W, FString::Printf(TEXT("'%s' is not a built-in stat (fine if a 'stat' action sets it)"), *A->Arg));
			}
		}
	}
}

void CheckPos(FCtx& C, const TSharedPtr<FJsonValue>& V, const FString& Where)
{
	if (!V.IsValid()) { C.Err(Where, TEXT("missing position")); return; }
	if (V->Type == EJson::String)
	{
		const FString Sx = V->AsString();
		if (Sx != TEXT("bench") && Sx != TEXT("player") && !C.ActorNames.Contains(Sx.ToLower()) && !C.RangeIds.Contains(Sx))
		{
			C.Err(Where, FString::Printf(TEXT("unknown position '%s' (bench | player | an actor | a range target id | an object)"), *Sx));
		}
		return;
	}
	if (V->Type != EJson::Object) { C.Err(Where, TEXT("a position is a string or an object")); return; }
	const TSharedPtr<FJsonObject> O = V->AsObject();
	CheckKeys(C, O, {TEXT("dist"), TEXT("bearing"), TEXT("x"), TEXT("y"), TEXT("z"), TEXT("target"), TEXT("near"), TEXT("dx"), TEXT("dy"), TEXT("jitter"), TEXT("at"), TEXT("onProp"), TEXT("roof")}, Where);
	const int32 Forms = (O->HasField(TEXT("dist")) ? 1 : 0) + ((O->HasField(TEXT("x")) || O->HasField(TEXT("y"))) ? 1 : 0) + (O->HasField(TEXT("target")) ? 1 : 0) +
	                    (O->HasField(TEXT("near")) ? 1 : 0) + (O->HasField(TEXT("at")) ? 1 : 0);
	if (Forms == 0 && !O->HasField(TEXT("dx")) && !O->HasField(TEXT("dy"))) { C.Err(Where, TEXT("position needs dist/bearing, x/y, target, near or at")); }
	if (Forms > 1) { C.Err(Where, TEXT("position mixes several forms (dist / x,y / target / near / at)")); }
	if ((O->HasField(TEXT("x")) != O->HasField(TEXT("y")))) { C.Err(Where, TEXT("x and y go together")); }
	if (O->HasField(TEXT("target")) && !C.RangeIds.Contains(S(O, TEXT("target")))) { C.Err(Where, FString::Printf(TEXT("unknown range target '%s'"), *S(O, TEXT("target")))); }
	if (O->HasField(TEXT("near"))) { CheckActorRef(C, S(O, TEXT("near")), Where, true); }
	if (O->HasField(TEXT("at"))) { CheckPos(C, O->TryGetField(TEXT("at")), Where + TEXT(".at")); }
	double D = 0.0;
	if (O->TryGetNumberField(TEXT("dist"), D) && (D < 0.0 || D > 2500.0)) { C.Warn(Where, FString::Printf(TEXT("dist %.0f m is outside the range (0..2500)"), D)); }
	double B = 0.0;
	if (O->TryGetNumberField(TEXT("bearing"), B) && FMath::Abs(B) > 180.0) { C.Warn(Where, FString::Printf(TEXT("bearing %.0f deg (expected -180..180)"), B)); }
}

void CheckFace(FCtx& C, const TSharedPtr<FJsonValue>& V, const FString& Where)
{
	if (!V.IsValid() || V->Type == EJson::Number) { return; }
	if (V->Type == EJson::String)
	{
		const FString Sx = V->AsString();
		if (Sx != TEXT("bench") && Sx != TEXT("player") && !C.ActorNames.Contains(Sx.ToLower())) { C.Err(Where, FString::Printf(TEXT("face: unknown '%s' (bench | player | an actor | a yaw)"), *Sx)); }
		return;
	}
	CheckPos(C, V, Where);
}

void CheckLoadout(FCtx& C, const TSharedPtr<FJsonObject>& L, const FString& Where)
{
	CheckKeys(C, L, {TEXT("slots"), TEXT("locked")}, Where);
	const TArray<TSharedPtr<FJsonValue>>* Slots = JA(L, TEXT("slots"));
	if (!Slots || Slots->Num() == 0) { C.Err(Where, TEXT("loadout needs \"slots\": [ {gun, optic, ammo, zero} ]")); return; }
	if (Slots->Num() > 4) { C.Err(Where, TEXT("at most 4 slots")); }
	UBRLoadoutSubsystem* Lo = UBRLoadoutSubsystem::Get(C.R->GetWorld());
	for (int32 I = 0; I < Slots->Num(); ++I)
	{
		const TSharedPtr<FJsonObject>* So = nullptr;
		const FString W = FString::Printf(TEXT("%s.slots[%d]"), *Where, I);
		if (!(*Slots)[I].IsValid() || !(*Slots)[I]->TryGetObject(So) || !So) { C.Err(W, TEXT("a slot is an object")); continue; }
		CheckKeys(C, *So, {TEXT("gun"), TEXT("optic"), TEXT("ammo"), TEXT("zero")}, W);
		const FString Gun = S(*So, TEXT("gun"));
		const FBRGunInfo* G = Lo ? Lo->FindGun(FName(*Gun)) : nullptr;
		if (Lo && !G) { C.Err(W, FString::Printf(TEXT("unknown gun '%s'"), *Gun)); continue; }
		if (!G) { continue; }
		const FString Op = S(*So, TEXT("optic")), Am = S(*So, TEXT("ammo"));
		if (!Op.IsEmpty() && !G->Optics.Contains(FName(*Op)))
		{
			TArray<FString> Ok;
			for (const FName& N : G->Optics) { Ok.Add(N.ToString()); }
			C.Err(W, FString::Printf(TEXT("%s has no optic '%s' (%s)"), *Gun, *Op, *FString::Join(Ok, TEXT(" "))));
		}
		if (!Am.IsEmpty() && !G->Ammo.Contains(FName(*Am)))
		{
			TArray<FString> Ok;
			for (const FName& N : G->Ammo) { Ok.Add(N.ToString()); }
			C.Err(W, FString::Printf(TEXT("%s has no ammo '%s' (%s)"), *Gun, *Am, *FString::Join(Ok, TEXT(" "))));
		}
	}
}

void CheckActions(FCtx& C, const TArray<TSharedPtr<FJsonValue>>* List, const FString& Where, TSet<FString>& OutGo);

void CheckAction(FCtx& C, const TSharedPtr<FJsonObject>& A, const FString& W, TSet<FString>& OutGo)
{
	int32 N = 0;
	const FString Verb = BRCampaignVerbOf(A, &N);
	if (Verb.IsEmpty())
	{
		TArray<FString> Keys;
		for (const auto& KV : A->Values) { Keys.Add(FString(*KV.Key)); }
		C.Err(W, FString::Printf(TEXT("unknown verb {%s}"), *FString::Join(Keys, TEXT(", "))));
		return;
	}
	if (N > 1) { C.Err(W, TEXT("one verb per action object")); }
	const TSharedPtr<FJsonValue> Arg = A->TryGetField(*Verb);
	const FString Sv = Arg.IsValid() && Arg->Type == EJson::String ? Arg->AsString() : FString();
	static const TMap<FString, TArray<FString>> Extra = {
		{TEXT("say"), {TEXT("interrupt"), TEXT("2d")}}, {TEXT("move"), {TEXT("to"), TEXT("speed")}}, {TEXT("target"), {TEXT("at")}}, {TEXT("state"), {TEXT("value"), TEXT("s")}},
		{TEXT("hold_prop"), {TEXT("value")}}, {TEXT("flag"), {TEXT("value")}}, {TEXT("stat"), {TEXT("set"), TEXT("add")}}, {TEXT("progress"), {TEXT("by")}},
		{TEXT("prompt"), {TEXT("s")}}, {TEXT("toast"), {TEXT("s")}}, {TEXT("teleport"), {TEXT("yaw"), TEXT("pitch")}}, {TEXT("wind"), {TEXT("from"), TEXT("gust")}},
		{TEXT("boom"), {TEXT("tnt")}}, {TEXT("sound"), {TEXT("at"), TEXT("volume")}}, {TEXT("end"), {TEXT("reason"), TEXT("line")}}, {TEXT("go"), {TEXT("reason"), TEXT("line")}},
		{TEXT("command"), {TEXT("from"), TEXT("radius")}},
	};
	TArray<FString> Allowed = {Verb};
	if (const TArray<FString>* E = Extra.Find(Verb)) { Allowed.Append(*E); }
	CheckKeys(C, A, Allowed, W);
	auto NeedStr = [&]() -> bool
	{
		if (Sv.IsEmpty() && !(Arg.IsValid() && Arg->Type == EJson::Array)) { C.Err(W, FString::Printf(TEXT("'%s' needs a name"), *Verb)); return false; }
		return true;
	};
	if (Verb == TEXT("say"))
	{
		const TArray<FString> Ids = List(Arg);
		if (Ids.Num() == 0) { C.Err(W, TEXT("say needs a line id")); }
		for (const FString& Id : Ids) { CheckLine(C, Id, W); }
	}
	else if (Verb == TEXT("wait")) { if (!Arg.IsValid() || Arg->Type != EJson::Number) { C.Err(W, TEXT("wait needs seconds")); } }
	else if (Verb == TEXT("wait_until")) { CheckCond(C, Sv, W); }
	else if (Verb == TEXT("spawn") || Verb == TEXT("despawn")) { if (NeedStr()) { for (const FString& Nm : List(Arg)) { CheckActorRef(C, Nm, W); } } }
	else if (Verb == TEXT("spawn_group") || Verb == TEXT("despawn_group"))
	{
		for (const FString& G : List(Arg)) { if (!C.Groups.Contains(G)) { C.Err(W, FString::Printf(TEXT("no actor in group '%s'"), *G)); } }
	}
	else if (Verb == TEXT("objective"))
	{
		const TSharedPtr<FJsonObject> O = Ob(A, TEXT("objective"));
		if (!O.IsValid() || S(O, TEXT("id")).IsEmpty()) { C.Err(W, TEXT("objective needs {id, text}")); }
		CheckKeys(C, O, {TEXT("id"), TEXT("text"), TEXT("count"), TEXT("optional")}, W);
	}
	else if (Verb == TEXT("complete") || Verb == TEXT("fail_objective") || Verb == TEXT("progress"))
	{
		for (const FString& Id : List(Arg)) { C.UsedObjectives.Add(Id); if (!C.ObjectivesDef.Contains(Id)) { C.Err(W, FString::Printf(TEXT("no objective '%s' in this mission"), *Id)); } }
	}
	else if (Verb == TEXT("threat") || Verb == TEXT("surrender") || Verb == TEXT("hold") || Verb == TEXT("release") || Verb == TEXT("hold_prop") || Verb == TEXT("state") || Verb == TEXT("move") ||
	         Verb == TEXT("target") || Verb == TEXT("boom"))
	{
		if (NeedStr()) { for (const FString& Nm : List(Arg)) { CheckSelector(C, Nm, W); } }
		if (Verb == TEXT("move")) { CheckPos(C, A->TryGetField(TEXT("to")), W + TEXT(".to")); }
		if (Verb == TEXT("target") && A->HasField(TEXT("at"))) { CheckActorRef(C, S(A, TEXT("at")), W + TEXT(".at"), true); }
		if (Verb == TEXT("state"))
		{
			static const TArray<FString> States = {TEXT("calm"), TEXT("alert"), TEXT("afraid"), TEXT("surrender"), TEXT("plead"), TEXT("flee"), TEXT("cower")};
			if (!States.Contains(S(A, TEXT("value")).ToLower())) { C.Err(W, FString::Printf(TEXT("state value '%s' (calm alert afraid surrender plead flee cower)"), *S(A, TEXT("value")))); }
		}
		if (Verb == TEXT("hold_prop"))
		{
			static const TArray<FString> Props = {TEXT("pistol"), TEXT("rifle"), TEXT("sniper"), TEXT("phone"), TEXT("camera_long"), TEXT("radio"), TEXT("wallet"), TEXT("tool"), TEXT("charge"), TEXT("none")};
			if (!Props.Contains(S(A, TEXT("value")))) { C.Warn(W, FString::Printf(TEXT("hold_prop value '%s' is not in SCHEMA's list"), *S(A, TEXT("value")))); }
		}
	}
	else if (Verb == TEXT("flag") || Verb == TEXT("stat") || Verb == TEXT("timer_stop") || Verb == TEXT("log") || Verb == TEXT("prompt") || Verb == TEXT("toast")) { NeedStr(); }
	else if (Verb == TEXT("timer"))
	{
		const TSharedPtr<FJsonObject> O = Ob(A, TEXT("timer"));
		if (!O.IsValid() || S(O, TEXT("id")).IsEmpty() || !O->HasField(TEXT("s"))) { C.Err(W, TEXT("timer needs {id, s, label}")); }
		CheckKeys(C, O, {TEXT("id"), TEXT("s"), TEXT("label"), TEXT("hidden")}, W);
	}
	else if (Verb == TEXT("tone"))
	{
		if (Sv != TEXT("start") && Sv != TEXT("stop") && Sv != TEXT("fail")) { C.Err(W, TEXT("tone is start | stop | fail")); }
	}
	else if (Verb == TEXT("course"))
	{
		const TSharedPtr<FJsonObject> O = Ob(A, TEXT("course"));
		if (!O.IsValid()) { C.Err(W, TEXT("course needs an object")); return; }
		CheckKeys(C, O, {TEXT("id"), TEXT("label"), TEXT("targets"), TEXT("rounds"), TEXT("par"), TEXT("start"), TEXT("from"), TEXT("delay"), TEXT("count"), TEXT("reloadAfter")}, W);
		const FString Cnt = S(O, TEXT("count"));
		if (!Cnt.IsEmpty() && Cnt != TEXT("first_hit") && Cnt != TEXT("all")) { C.Err(W, TEXT("course count is first_hit | all")); }
		const TArray<FString> Ts = List(O->TryGetField(TEXT("targets")));
		if (Ts.Num() == 0) { C.Err(W, TEXT("course needs targets")); }
		for (const FString& T : Ts)
		{
			if (!C.ActorNames.Contains(T.ToLower()) && !C.RangeIds.Contains(T)) { C.Err(W, FString::Printf(TEXT("course target '%s' is neither an actor nor a range target"), *T)); }
		}
		if (!O->HasField(TEXT("rounds")) || !O->HasField(TEXT("par"))) { C.Err(W, TEXT("course needs rounds and par")); }
		const FString St = S(O, TEXT("start"));
		if (!St.IsEmpty() && St != TEXT("beep") && St != TEXT("now")) { C.Err(W, TEXT("course start is beep | now")); }
	}
	else if (Verb == TEXT("loadout")) { CheckLoadout(C, Ob(A, TEXT("loadout")), W); }
	else if (Verb == TEXT("teleport")) { CheckPos(C, Arg, W); }
	else if (Verb == TEXT("sound"))
	{
		FString P = Sv;
		if (P.Contains(TEXT("."))) { P = FPaths::GetBaseFilename(P, false); }
		if (!FPackageName::DoesPackageExist(P)) { C.Warn(W, FString::Printf(TEXT("sound asset '%s' not found"), *Sv)); }
		if (A->HasField(TEXT("at"))) { CheckActorRef(C, S(A, TEXT("at")), W); }
	}
	else if (Verb == TEXT("end"))
	{
		if (Sv != TEXT("success") && Sv != TEXT("fail")) { C.Err(W, TEXT("end is success | fail")); }
		if (A->HasField(TEXT("line"))) { CheckLine(C, S(A, TEXT("line")), W); }
		OutGo.Add(Sv == TEXT("success") ? TEXT("@success") : TEXT("@fail"));
	}
	else if (Verb == TEXT("go"))
	{
		if (Sv != TEXT("@success") && Sv != TEXT("@fail") && !C.Phases.Contains(Sv)) { C.Err(W, FString::Printf(TEXT("go: no phase '%s'"), *Sv)); }
		OutGo.Add(Sv);
	}
	else if (Verb == TEXT("spotter"))
	{
		if (Arg.IsValid() && Arg->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> O = Arg->AsObject();
			CheckKeys(C, O, {TEXT("targets"), TEXT("speaker"), TEXT("prefix"), TEXT("toast")}, W);
			for (const FString& T : List(O->TryGetField(TEXT("targets"))))
			{
				if (!C.ActorNames.Contains(T.ToLower()) && !C.RangeIds.Contains(T)) { C.Err(W, FString::Printf(TEXT("spotter target '%s' is neither an actor nor a range target"), *T)); }
			}
			FString Prefix = S(O, TEXT("prefix"));
			if (Prefix.IsEmpty()) { Prefix = (S(O, TEXT("speaker")).IsEmpty() ? FString(TEXT("okafor")) : S(O, TEXT("speaker"))) + TEXT("_bark_"); }
			for (const TCHAR* K : {TEXT("hit_"), TEXT("short_"), TEXT("long_"), TEXT("left_"), TEXT("right_")})
			{
				bool bAny = false;
				for (const auto& KV : C.R->Lines()) { bAny |= KV.Key.ToString().StartsWith(Prefix + K); }
				if (!bAny) { C.Warn(W, FString::Printf(TEXT("no dialogue line starts with '%s%s'"), *Prefix, K)); }
			}
		}
		else if (!(Arg.IsValid() && Arg->Type == EJson::Boolean && !Arg->AsBool()))
		{
			C.Err(W, TEXT("spotter is {targets, speaker, prefix, toast} or false"));
		}
	}
	else if (Verb == TEXT("command"))
	{
		if (Sv != TEXT("drop") && Sv != TEXT("hands") && Sv != TEXT("down")) { C.Err(W, TEXT("command is drop | hands | down")); }
	}
}

void CheckActions(FCtx& C, const TArray<TSharedPtr<FJsonValue>>* L, const FString& Where, TSet<FString>& OutGo)
{
	if (!L) { return; }
	for (int32 I = 0; I < L->Num(); ++I)
	{
		const TSharedPtr<FJsonObject>* A = nullptr;
		const FString W = FString::Printf(TEXT("%s[%d]"), *Where, I);
		if (!(*L)[I].IsValid() || !(*L)[I]->TryGetObject(A) || !A) { C.Err(W, TEXT("an action is an object")); continue; }
		CheckAction(C, *A, W, OutGo);
	}
}

/** Pre-pass: collect objective / course / timer ids defined anywhere in a list of actions. */
void CollectDefs(FCtx& C, const TArray<TSharedPtr<FJsonValue>>* L)
{
	if (!L) { return; }
	for (const TSharedPtr<FJsonValue>& V : *L)
	{
		const TSharedPtr<FJsonObject>* A = nullptr;
		if (!V.IsValid() || !V->TryGetObject(A) || !A) { continue; }
		if (const TSharedPtr<FJsonObject> O = Ob(*A, TEXT("objective"))) { C.ObjectivesDef.Add(S(O, TEXT("id"))); }
		if (const TSharedPtr<FJsonObject> O = Ob(*A, TEXT("course"))) { C.Courses.Add(S(O, TEXT("id"))); }
		if (const TSharedPtr<FJsonObject> O = Ob(*A, TEXT("timer"))) { C.Timers.Add(S(O, TEXT("id"))); }
		if ((*A)->HasField(TEXT("stat"))) { C.StatsSet.Add(S(*A, TEXT("stat"))); }
	}
}

void AddRangeMainIds(FCtx& C);

void RangeTargetIds(FCtx& C)
{
	if (UWorld* W = C.R->GetWorld())
	{
		if (UBRTargetSubsystem* Ts = W->GetSubsystem<UBRTargetSubsystem>())
		{
			if (Ts->GetTargets().Num() == 0) { Ts->BindTargets(); }
			for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets()) { C.RangeIds.Add(T.Id); }
		}
	}
	if (C.RangeIds.Num() == 0)
	{
		AddRangeMainIds(C);
	}
}

void AddRangeMainIds(FCtx& C)
{
	{
		for (const TCHAR* Id : {TEXT("steel-7"), TEXT("steel-15"), TEXT("steel-25"), TEXT("paper-25"), TEXT("steel-100"), TEXT("paper-100"), TEXT("steel-200"), TEXT("steel-300"),
		                        TEXT("steel-400"), TEXT("steel-500"), TEXT("steel-600"), TEXT("steel-800"), TEXT("steel-1000"), TEXT("steel-1200"), TEXT("steel-1500"), TEXT("steel-2000")})
		{
			C.RangeIds.Add(Id);
		}
	}
}

int32 ValidateMission(FBRCampaignRuntime& R, const FString& FileName, FOutputDevice* Out)
{
	FCtx C;
	C.R = &R;
	C.Ar = Out;
	C.File = FileName;
	RangeTargetIds(C);
	const FString Path = FBRCampaignRuntime::Dir() / TEXT("missions") / FileName;
	FString PErr;
	C.M = BRData::LoadJsonFile(Path, &PErr);
	if (!C.M.IsValid())
	{
		C.Err(TEXT("file"), PErr);
		FBRCampaignRuntime::Say(Out, FString::Printf(TEXT("BRCAMPAIGN VALIDATE %s ERR (%d errors, %d warnings)"), *FileName, C.Errors, C.Warnings));
		return C.Errors;
	}
	const TSharedPtr<FJsonObject>& M = C.M;
	CheckKeys(C, M, {TEXT("id"), TEXT("title"), TEXT("subtitle"), TEXT("act"), TEXT("date"), TEXT("location"), TEXT("briefing"), TEXT("variants"), TEXT("loadout"), TEXT("start"),
	                 TEXT("env"), TEXT("combat"), TEXT("actors"), TEXT("phases"), TEXT("fail"), TEXT("score"), TEXT("debrief"), TEXT("unlock"), TEXT("codex"), TEXT("next"),
	                 TEXT("defaultFails"), TEXT("commandRadius"), TEXT("map"), TEXT("post")},   // W14 CORE: map, post
	          TEXT("mission"));
	// W14 CORE: "map" (a Config/BRData/Maps profile + an existing package), "post" (in that profile's posts), "env.lighting" /
	// "env.dress" (its presets / dress variants): unknown = ERR. Range target ids are those of the mission's map.
	{
		FBRMissionMapPlan Plan;
		FString MapErr;
		const bool bMapKeys = M->HasField(TEXT("map")) || M->HasField(TEXT("post"));
		if (!UBRCampaignTravel::PlanFor(M, Plan, &MapErr))
		{
			C.Err(M->HasField(TEXT("post")) && MapErr.StartsWith(TEXT("post")) ? TEXT("post") : MapErr.StartsWith(TEXT("env")) ? TEXT("env") : TEXT("map"), MapErr);
		}
		else
		{
			if (bMapKeys && !FPackageName::DoesPackageExist(Plan.MapPath))
			{
				C.Err(TEXT("map"), FString::Printf(TEXT("map %s: the package %s does not exist (yet)"), *Plan.Map, *Plan.MapPath));
			}
			const UWorld* W = C.R ? C.R->GetWorld() : nullptr;
			if (!W || !BRMap::ShortName(W).Equals(Plan.Map, ESearchCase::IgnoreCase))
			{
				const FBRMapProfile* P = BRMap::FindProfile(Plan.Map);
				C.RangeIds.Reset();
				if (!P || P->Targets == FBRMapProfile::ETargets::Range) { AddRangeMainIds(C); }
				else if (P->Targets == FBRMapProfile::ETargets::Inline) { for (const TPair<FString, FVector>& T : P->InlineTargetsM) { C.RangeIds.Add(T.Key); } }
			}
		}
	}
	if (S(M, TEXT("id")) != FPaths::GetBaseFilename(FileName)) { C.Err(TEXT("id"), FString::Printf(TEXT("id '%s' differs from the file name"), *S(M, TEXT("id")))); }
	if (S(M, TEXT("title")).IsEmpty()) { C.Warn(TEXT("title"), TEXT("no title")); }
	// codex ids (campaign + every mission) and characters
	TArray<TSharedPtr<FJsonObject>> Codex;
	R.GatherCodex(Codex);
	for (const TSharedPtr<FJsonObject>& E : Codex) { C.CodexIds.Add(S(E, TEXT("id"))); }
	if (const TArray<TSharedPtr<FJsonValue>>* Mc = JA(M, TEXT("codex")))
	{
		for (int32 I = 0; I < Mc->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* E = nullptr;
			const FString W = FString::Printf(TEXT("codex[%d]"), I);
			if (!(*Mc)[I].IsValid() || !(*Mc)[I]->TryGetObject(E) || !E) { C.Err(W, TEXT("a codex entry is an object")); continue; }
			CheckKeys(C, *E, {TEXT("id"), TEXT("title"), TEXT("category"), TEXT("body"), TEXT("unlock")}, W);
			C.CodexIds.Add(S(*E, TEXT("id")));
		}
	}
	if (const TSharedPtr<FJsonObject> Ch = Ob(R.Campaign(), TEXT("characters")))
	{
		for (const auto& KV : Ch->Values) { C.Characters.Add(FString(*KV.Key)); }
	}
	// actors (names first: positions and conditions refer to them)
	const TSharedPtr<FJsonObject> Actors = Ob(M, TEXT("actors"));
	int32 AutoPeople = 0;
	if (Actors.IsValid())
	{
		for (const auto& KV : Actors->Values)
		{
			const FString K(*KV.Key);
			if (K.StartsWith(TEXT("_"))) { continue; }
			C.ActorNames.Add(K.ToLower());
			const TSharedPtr<FJsonObject>* A = nullptr;
			if (KV.Value.IsValid() && KV.Value->TryGetObject(A) && A)
			{
				const FString G = S(*A, TEXT("group"));
				if (!G.IsEmpty()) { C.Groups.Add(G); }
				C.ActorSpawn.Add(K.ToLower(), S(*A, TEXT("spawn")));
			}
		}
		for (const auto& KV : Actors->Values)
		{
			const FString K(*KV.Key);
			if (K.StartsWith(TEXT("_"))) { continue; }
			const FString W = FString::Printf(TEXT("actors.%s"), *K);
			const TSharedPtr<FJsonObject>* A = nullptr;
			if (!KV.Value.IsValid() || !KV.Value->TryGetObject(A) || !A) { C.Err(W, TEXT("an actor is an object")); continue; }
			if (K != K.ToLower()) { C.Warn(W, TEXT("actor names should be lower case")); }
			if (K == TEXT("player")) { C.Err(W, TEXT("'player' is reserved")); }
			CheckKeys(C, *A, {TEXT("spawn"), TEXT("at"), TEXT("face"), TEXT("role"), TEXT("label"), TEXT("speaker"), TEXT("group"), TEXT("auto"), TEXT("arm"), TEXT("state"),
			                  TEXT("overrides"), TEXT("stateHold"), TEXT("pitch"), TEXT("roll"), TEXT("onProp"), TEXT("target"), TEXT("roof")},
			          W);
			const FString Sp = S(*A, TEXT("spawn"));
			const FBRSpawnDef* Def = BRData::FindSpawnable(FName(*Sp));
			if (Sp.IsEmpty()) { C.Err(W, TEXT("needs \"spawn\"")); }
			else if (!Def) { C.Err(W, FString::Printf(TEXT("unknown spawnable '%s'"), *Sp)); }
			const bool bPerson = (Def && BRData::Str(Def->Json, TEXT("shape.class")).Contains(TEXT("BRHumanTarget"))) || Sp.StartsWith(TEXT("human"));
			const FString Role = S(*A, TEXT("role"));
			static const TArray<FString> Roles = {TEXT("civilian"), TEXT("vip"), TEXT("agent"), TEXT("suspect"), TEXT("hostile"), TEXT("none")};
			if (!Role.IsEmpty() && !Roles.Contains(Role)) { C.Err(W, FString::Printf(TEXT("unknown role '%s'"), *Role)); }
			if (!bPerson && (Role == TEXT("hostile") || Role == TEXT("suspect") || Role == TEXT("civilian") || Role == TEXT("vip") || Role == TEXT("agent")))
			{
				C.Warn(W, FString::Printf(TEXT("role '%s' on a prop (%s)"), *Role, *Sp));
			}
			if (bPerson && (Role == TEXT("hostile") || Role == TEXT("suspect")) && !Ob(*A, TEXT("arm")).IsValid())
			{
				C.Warn(W, TEXT("an armed role without \"arm\" (HOSTILE defaults)"));
			}
			if (const TSharedPtr<FJsonObject> Arm = Ob(*A, TEXT("arm")))
			{
				CheckKeys(C, Arm, {TEXT("weapon"), TEXT("prop"), TEXT("carry"), TEXT("target"), TEXT("behaviour"), TEXT("trigger"), TEXT("delay"), TEXT("telegraph"), TEXT("standdown"),
				                   TEXT("stance"), TEXT("accuracy"), TEXT("speed"), TEXT("standdownAim"), TEXT("aimStanddown"), TEXT("lookAt")},
				          W + TEXT(".arm"), true);
				const FString Tg = S(Arm, TEXT("target"));
				if (!Tg.IsEmpty()) { CheckActorRef(C, Tg, W + TEXT(".arm.target"), true); }
				const FString La = S(Arm, TEXT("lookAt"));   // HOSTILE (LEAD 11:50): where the person looks
				if (!La.IsEmpty()) { CheckActorRef(C, La, W + TEXT(".arm.lookAt"), true); }
				static const TArray<FString> Weapons = {TEXT("pistol"), TEXT("rifle"), TEXT("sniper"), TEXT("none")};
				const FString Wp = S(Arm, TEXT("weapon"));
				if (!Wp.IsEmpty() && !Weapons.Contains(Wp)) { C.Err(W + TEXT(".arm"), FString::Printf(TEXT("weapon '%s' (pistol rifle sniper none)"), *Wp)); }
				const FString Tr = S(Arm, TEXT("trigger"));
				if (!Tr.IsEmpty() && Tr != TEXT("auto") && Tr != TEXT("manual")) { C.Err(W + TEXT(".arm"), TEXT("trigger is auto | manual")); }
			}
			CheckPos(C, (*A)->TryGetField(TEXT("at")), W + TEXT(".at"));
			CheckFace(C, (*A)->TryGetField(TEXT("face")), W + TEXT(".face"));
			const FString Spk = S(*A, TEXT("speaker"));
			if (!Spk.IsEmpty() && !C.Characters.Contains(Spk)) { C.Warn(W, FString::Printf(TEXT("speaker '%s' is not a campaign.json character"), *Spk)); }
			const FString St = S(*A, TEXT("state"));
			static const TArray<FString> States = {TEXT("calm"), TEXT("alert"), TEXT("afraid"), TEXT("surrender"), TEXT("plead"), TEXT("flee"), TEXT("cower")};
			if (!St.IsEmpty() && !States.Contains(St)) { C.Err(W, FString::Printf(TEXT("state '%s' (calm alert afraid surrender plead flee cower)"), *St)); }
			bool bAuto = true;
			(*A)->TryGetBoolField(TEXT("auto"), bAuto);
			AutoPeople += (bAuto && bPerson) ? 1 : 0;
		}
	}
	if (AutoPeople > 12) { C.Warn(TEXT("actors"), FString::Printf(TEXT("%d people spawn at the start (budget: 12 live per phase)"), AutoPeople)); }
	// phases: ids, then definitions, then the checks
	const TArray<TSharedPtr<FJsonValue>>* Phases = JA(M, TEXT("phases"));
	TArray<TSharedPtr<FJsonObject>> Ph;
	if (!Phases || Phases->Num() == 0) { C.Err(TEXT("phases"), TEXT("a mission needs at least one phase")); }
	else
	{
		for (int32 I = 0; I < Phases->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* P = nullptr;
			if (!(*Phases)[I].IsValid() || !(*Phases)[I]->TryGetObject(P) || !P) { C.Err(FString::Printf(TEXT("phases[%d]"), I), TEXT("a phase is an object")); continue; }
			const FString Id = S(*P, TEXT("id"));
			if (Id.IsEmpty()) { C.Err(FString::Printf(TEXT("phases[%d]"), I), TEXT("a phase needs an id")); }
			else if (C.Phases.Contains(Id)) { C.Err(FString::Printf(TEXT("phases[%d]"), I), FString::Printf(TEXT("duplicate phase id '%s'"), *Id)); }
			C.Phases.Add(Id);
			Ph.Add(*P);
			if (const TSharedPtr<FJsonObject> O = Ob(*P, TEXT("objective"))) { C.ObjectivesDef.Add(S(O, TEXT("id"))); }
			CollectDefs(C, JA(*P, TEXT("do")));
			if (const TArray<TSharedPtr<FJsonValue>>* On = JA(*P, TEXT("on")))
			{
				for (const TSharedPtr<FJsonValue>& E : *On)
				{
					const TSharedPtr<FJsonObject>* Eo = nullptr;
					if (E.IsValid() && E->TryGetObject(Eo) && Eo) { CollectDefs(C, JA(*Eo, TEXT("do"))); }
				}
			}
		}
	}
	TMap<FString, TSet<FString>> Edges;
	bool bAnySuccess = false;
	for (const TSharedPtr<FJsonObject>& P : Ph)
	{
		const FString Id = S(P, TEXT("id"));
		const FString W = FString::Printf(TEXT("phase %s"), *Id);
		CheckKeys(C, P, {TEXT("id"), TEXT("objective"), TEXT("do"), TEXT("on"), TEXT("next")}, W);
		TSet<FString>& Go = Edges.FindOrAdd(Id);
		if (const TSharedPtr<FJsonObject> O = Ob(P, TEXT("objective"))) { CheckKeys(C, O, {TEXT("id"), TEXT("text"), TEXT("count"), TEXT("optional")}, W + TEXT(".objective")); }
		CheckActions(C, JA(P, TEXT("do")), W + TEXT(".do"), Go);
		if (const TArray<TSharedPtr<FJsonValue>>* On = JA(P, TEXT("on")))
		{
			for (int32 I = 0; I < On->Num(); ++I)
			{
				const TSharedPtr<FJsonObject>* E = nullptr;
				const FString We = FString::Printf(TEXT("%s.on[%d]"), *W, I);
				if (!(*On)[I].IsValid() || !(*On)[I]->TryGetObject(E) || !E) { C.Err(We, TEXT("an on entry is an object")); continue; }
				CheckKeys(C, *E, {TEXT("when"), TEXT("do"), TEXT("once")}, We);
				CheckCond(C, S(*E, TEXT("when")), We + TEXT(".when"));
				CheckActions(C, JA(*E, TEXT("do")), We + TEXT(".do"), Go);
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* Nx = JA(P, TEXT("next")))
		{
			for (int32 I = 0; I < Nx->Num(); ++I)
			{
				const TSharedPtr<FJsonObject>* E = nullptr;
				const FString We = FString::Printf(TEXT("%s.next[%d]"), *W, I);
				if (!(*Nx)[I].IsValid() || !(*Nx)[I]->TryGetObject(E) || !E) { C.Err(We, TEXT("a next entry is an object")); continue; }
				CheckKeys(C, *E, {TEXT("when"), TEXT("go"), TEXT("reason"), TEXT("line")}, We);
				CheckCond(C, S(*E, TEXT("when")).IsEmpty() ? FString(TEXT("true")) : S(*E, TEXT("when")), We + TEXT(".when"));
				const FString G = S(*E, TEXT("go"));
				if (G.IsEmpty()) { C.Err(We, TEXT("next needs \"go\"")); }
				else if (G != TEXT("@success") && G != TEXT("@fail") && !C.Phases.Contains(G)) { C.Err(We, FString::Printf(TEXT("go: no phase '%s'"), *G)); }
				if ((*E)->HasField(TEXT("line"))) { CheckLine(C, S(*E, TEXT("line")), We); }
				Go.Add(G);
			}
		}
		bAnySuccess |= Go.Contains(TEXT("@success"));
	}
	// reachability from the first phase
	if (Ph.Num() > 0)
	{
		TSet<FString> Seen;
		TArray<FString> Stack = {S(Ph[0], TEXT("id"))};
		while (Stack.Num() > 0)
		{
			const FString X = Stack.Pop();
			if (Seen.Contains(X)) { continue; }
			Seen.Add(X);
			if (const TSet<FString>* E = Edges.Find(X)) { for (const FString& Y : *E) { if (C.Phases.Contains(Y)) { Stack.Add(Y); } } }
		}
		for (const TSharedPtr<FJsonObject>& P : Ph)
		{
			const FString Id = S(P, TEXT("id"));
			if (!Seen.Contains(Id)) { C.Err(FString::Printf(TEXT("phase %s"), *Id), TEXT("unreachable from the first phase (no next / go leads here)")); }
		}
		if (!bAnySuccess) { C.Err(TEXT("phases"), TEXT("no next / end / go leads to @success")); }
	}
	// the rest
	if (const TSharedPtr<FJsonObject> B = Ob(M, TEXT("briefing")))
	{
		CheckKeys(C, B, {TEXT("summary"), TEXT("objectives"), TEXT("facts"), TEXT("lines"), TEXT("intel")}, TEXT("briefing"));
		for (const FString& L : List(B->TryGetField(TEXT("lines")))) { CheckLine(C, L, TEXT("briefing.lines")); }
		for (const FString& I : List(B->TryGetField(TEXT("intel")))) { if (!C.CodexIds.Contains(I)) { C.Err(TEXT("briefing.intel"), FString::Printf(TEXT("unknown codex id '%s'"), *I)); } }
		if (const TArray<TSharedPtr<FJsonValue>>* F = JA(B, TEXT("facts")))
		{
			for (int32 I = 0; I < F->Num(); ++I)
			{
				if (!(*F)[I].IsValid() || (*F)[I]->Type != EJson::Array || (*F)[I]->AsArray().Num() != 2) { C.Err(FString::Printf(TEXT("briefing.facts[%d]"), I), TEXT("a fact is [label, value]")); }
			}
		}
	}
	else
	{
		C.Warn(TEXT("briefing"), TEXT("no briefing"));
	}
	if (const TArray<TSharedPtr<FJsonValue>>* V = JA(M, TEXT("variants")))
	{
		for (int32 I = 0; I < V->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* E = nullptr;
			const FString W = FString::Printf(TEXT("variants[%d]"), I);
			if (!(*V)[I].IsValid() || !(*V)[I]->TryGetObject(E) || !E) { C.Err(W, TEXT("a variant is an object")); continue; }
			CheckKeys(C, *E, {TEXT("when"), TEXT("summary_append")}, W);
			CheckCond(C, S(*E, TEXT("when")), W + TEXT(".when"));
		}
	}
	if (const TSharedPtr<FJsonObject> L = Ob(M, TEXT("loadout"))) { CheckLoadout(C, L, TEXT("loadout")); }
	if (const TSharedPtr<FJsonObject> St = Ob(M, TEXT("start")))
	{
		CheckKeys(C, St, {TEXT("at"), TEXT("yaw"), TEXT("pitch")}, TEXT("start"));
		if (St->HasField(TEXT("at"))) { CheckPos(C, St->TryGetField(TEXT("at")), TEXT("start.at")); }
	}
	if (const TSharedPtr<FJsonObject> E = Ob(M, TEXT("env"))) { CheckKeys(C, E, {TEXT("wind"), TEXT("windFrom"), TEXT("gust"), TEXT("layout"), TEXT("lighting"), TEXT("dress")}, TEXT("env")); }   // W14 CORE: lighting, dress
	if (const TArray<TSharedPtr<FJsonValue>>* F = JA(M, TEXT("fail")))
	{
		for (int32 I = 0; I < F->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* E = nullptr;
			const FString W = FString::Printf(TEXT("fail[%d]"), I);
			if (!(*F)[I].IsValid() || !(*F)[I]->TryGetObject(E) || !E) { C.Err(W, TEXT("a fail rule is an object")); continue; }
			CheckKeys(C, *E, {TEXT("when"), TEXT("reason"), TEXT("line")}, W);
			CheckCond(C, S(*E, TEXT("when")), W + TEXT(".when"));
			if (S(*E, TEXT("reason")).IsEmpty()) { C.Warn(W, TEXT("no reason text")); }
			if ((*E)->HasField(TEXT("line"))) { CheckLine(C, S(*E, TEXT("line")), W); }
		}
	}
	if (const TSharedPtr<FJsonObject> Sc = Ob(M, TEXT("score")))
	{
		CheckKeys(C, Sc, {TEXT("rulings"), TEXT("courseWeight"), TEXT("objectiveBonus"), TEXT("playerHit"), TEXT("timeBonus"), TEXT("civilianDeathFails"), TEXT("grades"), TEXT("course"),
		                  TEXT("excessiveGraceS"), TEXT("stopGraceS")},
		          TEXT("score"));
		CheckKeys(C, Ob(Sc, TEXT("rulings")), {TEXT("Justified"), TEXT("JustifiedLate"), TEXT("Premature"), TEXT("Surrendered"), TEXT("Excessive"), TEXT("Civilian"), TEXT("Agent"), TEXT("Vip")},
		          TEXT("score.rulings"));
		CheckKeys(C, Ob(Sc, TEXT("grades")), {TEXT("S"), TEXT("A"), TEXT("B"), TEXT("C")}, TEXT("score.grades"));
		CheckKeys(C, Ob(Sc, TEXT("timeBonus")), {TEXT("par"), TEXT("perSecond")}, TEXT("score.timeBonus"));
		CheckKeys(C, Ob(Sc, TEXT("course")), {TEXT("A"), TEXT("C"), TEXT("D"), TEXT("steel")}, TEXT("score.course"));
	}
	if (const TArray<TSharedPtr<FJsonValue>>* D = JA(M, TEXT("debrief")))
	{
		for (int32 I = 0; I < D->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* E = nullptr;
			const FString W = FString::Printf(TEXT("debrief[%d]"), I);
			if (!(*D)[I].IsValid() || !(*D)[I]->TryGetObject(E) || !E) { C.Err(W, TEXT("a debrief entry is an object")); continue; }
			CheckKeys(C, *E, {TEXT("when"), TEXT("text"), TEXT("lines"), TEXT("headline"), TEXT("ticker"), TEXT("news")}, W);
			if ((*E)->HasField(TEXT("when"))) { CheckCond(C, S(*E, TEXT("when")), W + TEXT(".when")); }
			for (const FString& L : List((*E)->TryGetField(TEXT("lines")))) { CheckLine(C, L, W + TEXT(".lines")); }
			for (const FString& L : List((*E)->TryGetField(TEXT("news")))) { CheckLine(C, L, W + TEXT(".news")); }
		}
	}
	for (const FString& U : List(M->TryGetField(TEXT("unlock"))))
	{
		if (!C.CodexIds.Contains(U)) { C.Err(TEXT("unlock"), FString::Printf(TEXT("unknown codex id '%s'"), *U)); }
	}
	const FString Next = S(M, TEXT("next"));
	if (!Next.IsEmpty() && !R.LoadMission(FName(*Next)).IsValid()) { C.Err(TEXT("next"), FString::Printf(TEXT("mission '%s' does not exist (yet)"), *Next)); }
	for (const FString& Od : C.ObjectivesDef) { if (Od.IsEmpty()) { C.Err(TEXT("objectives"), TEXT("an objective without an id")); } }
	if (C.Errors == 0) { FBRCampaignRuntime::Say(Out, FString::Printf(TEXT("BRCAMPAIGN VALIDATE %s OK (%d warnings)"), *FileName, C.Warnings)); }
	else { FBRCampaignRuntime::Say(Out, FString::Printf(TEXT("BRCAMPAIGN VALIDATE %s ERR (%d errors, %d warnings)"), *FileName, C.Errors, C.Warnings)); }
	return C.Errors;
}

int32 ValidateCampaign(FBRCampaignRuntime& R, FOutputDevice* Out)
{
	FCtx C;
	C.R = &R;
	C.Ar = Out;
	C.File = TEXT("campaign.json");
	const TSharedPtr<FJsonObject> J = R.Campaign();
	for (const FName& Id : R.ChapterIds())
	{
		if (!R.LoadMission(Id).IsValid()) { C.Warn(TEXT("chapters"), FString::Printf(TEXT("mission '%s' has no file yet"), *Id.ToString())); }
	}
	if (const TArray<TSharedPtr<FJsonValue>>* E = JA(J, TEXT("endings")))
	{
		for (int32 I = 0; I < E->Num(); ++I)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if ((*E)[I].IsValid() && (*E)[I]->TryGetObject(O) && O)
			{
				CheckCond(C, S(*O, TEXT("when")).IsEmpty() ? FString(TEXT("true")) : S(*O, TEXT("when")), FString::Printf(TEXT("endings[%d].when"), I));
				for (const FString& L : List((*O)->TryGetField(TEXT("lines")))) { CheckLine(C, L, FString::Printf(TEXT("endings[%d].lines"), I)); }
			}
		}
	}
	TArray<TSharedPtr<FJsonObject>> Codex;
	R.GatherCodex(Codex);
	for (const TSharedPtr<FJsonObject>& E : Codex)
	{
		const FString U = S(E, TEXT("unlock"));
		if (U.IsEmpty() || U == TEXT("start") || R.ChapterIds().Contains(FName(*U))) { continue; }
		if (!U.Contains(TEXT(":")) && R.LoadMission(FName(*U)).IsValid()) { continue; }
		CheckCond(C, U, FString::Printf(TEXT("codex %s.unlock"), *S(E, TEXT("id"))));
	}
	for (const FString& L : List(Ob(J, TEXT("prologue")).IsValid() ? Ob(J, TEXT("prologue"))->TryGetField(TEXT("lines")) : nullptr)) { CheckLine(C, L, TEXT("prologue.lines")); }
	if (C.Errors == 0) { FBRCampaignRuntime::Say(Out, FString::Printf(TEXT("BRCAMPAIGN VALIDATE campaign.json OK (%d warnings)"), C.Warnings)); }
	else { FBRCampaignRuntime::Say(Out, FString::Printf(TEXT("BRCAMPAIGN VALIDATE campaign.json ERR (%d errors, %d warnings)"), C.Errors, C.Warnings)); }
	return C.Errors;
}
}

/** br.campaign.Validate [mission|all]: returns the error count. */
int32 BRCampaignValidate(FBRCampaignRuntime& R, const FString& Which, FOutputDevice* Out)
{
	int32 Errs = 0;
	if (Which.IsEmpty() || Which == TEXT("all"))
	{
		Errs += BRCampVal::ValidateCampaign(R, Out);
		const TArray<FString> Files = R.MissionFiles();
		for (const FString& F : Files) { Errs += BRCampVal::ValidateMission(R, F, Out); }
		FBRCampaignRuntime::Say(Out, FString::Printf(TEXT("BRCAMPAIGN VALIDATE all: %d files, %d errors"), Files.Num() + 1, Errs));
		return Errs;
	}
	FString F = Which;
	if (!F.EndsWith(TEXT(".json"))) { F += TEXT(".json"); }
	return BRCampVal::ValidateMission(R, F, Out);
}
