// BRCampaignCond.h — W13 CORE: the condition language of the campaign missions (Config/BRData/Campaign/SCHEMA.md
// "Conditions"): atoms combined with && || ! and parentheses; atoms compare with == != >= <= > <.
// Parsing is pure (no world); evaluation of an atom is done by the caller (mission runtime / static progress context).
#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

namespace BRCampaignCond
{
/** What an atom name expects. */
enum class EKind : uint8
{
	Const,      // true / false
	Bool,       // lines_done, player_down, vip_hit, objectives_done, commanded, do_done
	Num,        // t>12, mt>300, shots>=3, phase_shots>=1, qual>=80, difficulty>=1
	ArgBool,    // down:<a>, line_done:<id>, all_down:<sel>, key:<Key>, ...
	ArgNum,     // stat:<k>>=N, total:<k>>=N, course:<id>>=N, count_neutralized:<sel>>=N, near:<a><=m, ...
	Flag,       // flag:<k>, flag:<k>=<v>, flag:<k>!=<v>
	Unknown,
};

struct FAtom
{
	FString Raw;       // as written (spaces around operators removed)
	FString Name;      // "t", "down", "stat", ...
	FString Arg;       // "h1", "role=hostile", "civ_hits", "m2_witness", ...
	FString Op;        // ">=" "<=" "==" "!=" ">" "<" or "" (none)
	FString Rhs;       // right-hand side text (flag value or number)
	double Num = 0.0;  // Rhs as a number (numeric kinds)
	EKind Kind = EKind::Unknown;
	FString Error;     // non-empty: malformed atom (still evaluates false)
};

struct FNode
{
	enum class EType : uint8 { Atom, Not, And, Or };
	EType Type = EType::Atom;
	FAtom A;
	TArray<TSharedPtr<FNode>> Kids;
};

/** Parses a condition; null + OutErr on a syntax error (unbalanced parentheses, dangling operator, empty). */
TSharedPtr<FNode> Parse(const FString& Text, FString& OutErr);
/** Cached Parse (game thread). Errors are logged once per text when bLogErrors. */
TSharedPtr<FNode> ParseCached(const FString& Text, FString* OutErr = nullptr);
EKind KindOf(const FString& Name);
/** Every known atom name (Validate, docs). */
void KnownNames(TArray<FString>& Out);
bool Compare(double L, const FString& Op, double R);
void CollectAtoms(const TSharedPtr<FNode>& N, TArray<const FAtom*>& Out);
bool Eval(const TSharedPtr<FNode>& N, TFunctionRef<bool(const FAtom&)> AtomFn);
}
