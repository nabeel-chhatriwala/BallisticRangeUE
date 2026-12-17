// BRCampaignCond.cpp — W13 CORE: parser of the mission condition language (see BRCampaignCond.h, SCHEMA.md).
#include "Campaign/Runtime/BRCampaignCond.h"

namespace BRCampaignCond
{
namespace
{
struct FCondNameKind
{
	const TCHAR* Name;
	EKind Kind;
};
// SCHEMA.md "Conditions" + CORE "Additions" (SCHEMA.md): keep in sync with FBRCampaignMission::EvalAtom.
const FCondNameKind GCondNames[] = {
	{TEXT("true"), EKind::Const}, {TEXT("false"), EKind::Const},
	{TEXT("lines_done"), EKind::Bool}, {TEXT("player_down"), EKind::Bool}, {TEXT("vip_hit"), EKind::Bool},
	{TEXT("objectives_done"), EKind::Bool}, {TEXT("commanded"), EKind::Bool}, {TEXT("do_done"), EKind::Bool},
	{TEXT("course_live"), EKind::Bool},
	{TEXT("t"), EKind::Num}, {TEXT("mt"), EKind::Num}, {TEXT("shots"), EKind::Num}, {TEXT("phase_shots"), EKind::Num},
	{TEXT("qual"), EKind::Num}, {TEXT("difficulty"), EKind::Num}, {TEXT("hits"), EKind::Num}, {TEXT("health"), EKind::Num},
	{TEXT("line_done"), EKind::ArgBool}, {TEXT("line_started"), EKind::ArgBool}, {TEXT("down"), EKind::ArgBool},
	{TEXT("neutralized"), EKind::ArgBool}, {TEXT("surrendered"), EKind::ArgBool}, {TEXT("threat"), EKind::ArgBool},
	{TEXT("fired"), EKind::ArgBool}, {TEXT("hit"), EKind::ArgBool}, {TEXT("aimed"), EKind::ArgBool},
	{TEXT("all_down"), EKind::ArgBool}, {TEXT("all_neutralized"), EKind::ArgBool}, {TEXT("any_threat"), EKind::ArgBool},
	{TEXT("any_down"), EKind::ArgBool}, {TEXT("any_hit"), EKind::ArgBool}, {TEXT("any_aimed"), EKind::ArgBool},
	{TEXT("rt_hit"), EKind::ArgBool}, {TEXT("course_done"), EKind::ArgBool}, {TEXT("objective_done"), EKind::ArgBool},
	{TEXT("objective_failed"), EKind::ArgBool}, {TEXT("timer_done"), EKind::ArgBool}, {TEXT("timer_running"), EKind::ArgBool},
	{TEXT("key"), EKind::ArgBool}, {TEXT("dead"), EKind::ArgBool}, {TEXT("spawned"), EKind::ArgBool}, {TEXT("moving"), EKind::ArgBool},
	{TEXT("phase"), EKind::ArgBool}, {TEXT("visited"), EKind::ArgBool}, {TEXT("ruled"), EKind::ArgBool},
	{TEXT("count_neutralized"), EKind::ArgNum}, {TEXT("count_down"), EKind::ArgNum}, {TEXT("count_hit"), EKind::ArgNum},
	{TEXT("rt_hits"), EKind::ArgNum}, {TEXT("course"), EKind::ArgNum}, {TEXT("course_pct"), EKind::ArgNum},
	{TEXT("flags"), EKind::ArgNum}, {TEXT("stat"), EKind::ArgNum}, {TEXT("total"), EKind::ArgNum}, {TEXT("near"), EKind::ArgNum},
	{TEXT("timer"), EKind::ArgNum}, {TEXT("progress"), EKind::ArgNum}, {TEXT("dist"), EKind::ArgNum},
	{TEXT("flag"), EKind::Flag},
};

bool IsOpChar(TCHAR C) { return C == TEXT('<') || C == TEXT('>') || C == TEXT('='); }

/** Reads a comparison operator at S[I] (">=", "<=", "==", "!=", ">", "<", "=" -> "=="). Returns its length (0 = none). */
int32 ReadOp(const FString& S, int32 I, FString& Op)
{
	if (I >= S.Len())
	{
		return 0;
	}
	const TCHAR C = S[I];
	const TCHAR N = I + 1 < S.Len() ? S[I + 1] : 0;
	if ((C == TEXT('>') || C == TEXT('<') || C == TEXT('=') || C == TEXT('!')) && N == TEXT('='))
	{
		Op = FString::Chr(C) + TEXT("=");
		return 2;
	}
	if (C == TEXT('>') || C == TEXT('<'))
	{
		Op = FString::Chr(C);
		return 1;
	}
	if (C == TEXT('='))
	{
		Op = TEXT("==");
		return 1;
	}
	return 0;
}

bool ParseNumber(const FString& In, double& Out)
{
	const FString S = In.TrimStartAndEnd();
	if (S.IsEmpty() || !S.IsNumeric())
	{
		return false;
	}
	Out = FCString::Atod(*S);
	return true;
}

void ParseAtom(const FString& Raw, FAtom& A)
{
	A.Raw = Raw;
	FString Rest;
	int32 Colon = INDEX_NONE;
	if (Raw.FindChar(TEXT(':'), Colon))
	{
		A.Name = Raw.Left(Colon).ToLower();
		Rest = Raw.Mid(Colon + 1);
	}
	else
	{
		int32 I = 0;
		while (I < Raw.Len() && (FChar::IsAlnum(Raw[I]) || Raw[I] == TEXT('_')))
		{
			++I;
		}
		A.Name = Raw.Left(I).ToLower();
		Rest = Raw.Mid(I);
	}
	A.Kind = KindOf(A.Name);
	switch (A.Kind)
	{
	case EKind::Const:
	case EKind::Bool:
	case EKind::Num:
	{
		if (A.Kind == EKind::Bool && Colon != INDEX_NONE)
		{
			A.Arg = Rest.TrimStartAndEnd();   // commanded:<a>
			return;
		}
		if (Rest.IsEmpty())
		{
			if (A.Kind == EKind::Num)
			{
				A.Error = FString::Printf(TEXT("'%s' needs a comparison (e.g. %s>=1)"), *A.Name, *A.Name);
			}
			return;
		}
		const int32 L = ReadOp(Rest, 0, A.Op);
		if (L == 0 || !ParseNumber(Rest.Mid(L), A.Num))
		{
			A.Error = FString::Printf(TEXT("bad comparison '%s'"), *Rest);
			return;
		}
		A.Rhs = Rest.Mid(L).TrimStartAndEnd();
		return;
	}
	case EKind::ArgBool:
		A.Arg = Rest.TrimStartAndEnd();
		if (A.Arg.IsEmpty())
		{
			A.Error = FString::Printf(TEXT("'%s:' needs an argument"), *A.Name);
		}
		return;
	case EKind::ArgNum:
	{
		// the comparison is the LAST operator whose right side is a number ("count_neutralized:role=hostile>=2")
		for (int32 P = Rest.Len() - 1; P >= 1; --P)
		{
			if (!IsOpChar(Rest[P]))
			{
				continue;
			}
			int32 Start = P;
			if (Rest[P] == TEXT('=') && P > 0 && (IsOpChar(Rest[P - 1]) || Rest[P - 1] == TEXT('!')))
			{
				Start = P - 1;
			}
			FString Op;
			const int32 L = ReadOp(Rest, Start, Op);
			double V = 0.0;
			if (L > 0 && ParseNumber(Rest.Mid(Start + L), V))
			{
				A.Arg = Rest.Left(Start).TrimStartAndEnd();
				A.Op = Op;
				A.Num = V;
				A.Rhs = Rest.Mid(Start + L).TrimStartAndEnd();
				break;
			}
		}
		if (A.Op.IsEmpty())
		{
			A.Arg = Rest.TrimStartAndEnd();   // no comparison: "> 0"
			A.Op = TEXT(">");
			A.Num = 0.0;
		}
		if (A.Arg.IsEmpty())
		{
			A.Error = FString::Printf(TEXT("'%s:' needs an argument"), *A.Name);
		}
		return;
	}
	case EKind::Flag:
	{
		int32 I = 0;
		for (; I < Rest.Len(); ++I)
		{
			if (Rest[I] == TEXT('=') || (Rest[I] == TEXT('!') && I + 1 < Rest.Len() && Rest[I + 1] == TEXT('=')))
			{
				break;
			}
		}
		A.Arg = Rest.Left(I).TrimStartAndEnd();
		if (I < Rest.Len())
		{
			const int32 L = ReadOp(Rest, I, A.Op);
			A.Rhs = Rest.Mid(I + FMath::Max(1, L)).TrimStartAndEnd();
		}
		if (A.Arg.IsEmpty())
		{
			A.Error = TEXT("'flag:' needs a key");
		}
		return;
	}
	default:
		A.Arg = Rest;
		A.Error = FString::Printf(TEXT("unknown condition '%s'"), *A.Name);
		return;
	}
}

enum class ETok : uint8 { Atom, LParen, RParen, And, Or, Not, End };
struct FTok
{
	ETok T = ETok::End;
	FString S;
};

bool Tokenize(const FString& In, TArray<FTok>& Out, FString& Err)
{
	int32 I = 0;
	const int32 N = In.Len();
	auto IsStop = [&](int32 K) -> bool
	{
		const TCHAR C = In[K];
		return FChar::IsWhitespace(C) || C == TEXT('(') || C == TEXT(')') || (C == TEXT('&') && K + 1 < N && In[K + 1] == TEXT('&')) ||
		       (C == TEXT('|') && K + 1 < N && In[K + 1] == TEXT('|'));
	};
	while (I < N)
	{
		const TCHAR C = In[I];
		if (FChar::IsWhitespace(C)) { ++I; continue; }
		if (C == TEXT('(')) { Out.Add({ETok::LParen, TEXT("(")}); ++I; continue; }
		if (C == TEXT(')')) { Out.Add({ETok::RParen, TEXT(")")}); ++I; continue; }
		if (C == TEXT('&') && I + 1 < N && In[I + 1] == TEXT('&')) { Out.Add({ETok::And, TEXT("&&")}); I += 2; continue; }
		if (C == TEXT('|') && I + 1 < N && In[I + 1] == TEXT('|')) { Out.Add({ETok::Or, TEXT("||")}); I += 2; continue; }
		if (C == TEXT('!') && !(I + 1 < N && In[I + 1] == TEXT('='))) { Out.Add({ETok::Not, TEXT("!")}); ++I; continue; }
		// an atom; spaces around a comparison operator are joined ("t > 12" == "t>12")
		FString A;
		for (;;)
		{
			while (I < N && !IsStop(I))
			{
				A.AppendChar(In[I]);
				++I;
			}
			int32 J = I;
			while (J < N && FChar::IsWhitespace(In[J])) { ++J; }
			const bool bEndsOp = A.Len() > 0 && (IsOpChar(A[A.Len() - 1]) || A[A.Len() - 1] == TEXT('!'));
			const bool bNextOp = J < N && (IsOpChar(In[J]) || (In[J] == TEXT('!') && J + 1 < N && In[J + 1] == TEXT('=')));
			if (J < N && J > I && (bEndsOp || bNextOp))
			{
				I = J;
				continue;
			}
			if (bEndsOp && J < N && J == I && !IsStop(J))
			{
				continue;
			}
			break;
		}
		if (A.IsEmpty())
		{
			Err = FString::Printf(TEXT("unexpected '%c' at %d"), In[I], I);
			return false;
		}
		Out.Add({ETok::Atom, A});
	}
	Out.Add({ETok::End, FString()});
	return true;
}

struct FCondParser
{
	const TArray<FTok>& T;
	int32 P = 0;
	FString Err;
	explicit FCondParser(const TArray<FTok>& In) : T(In) {}

	TSharedPtr<FNode> ParseOr()
	{
		TSharedPtr<FNode> L = ParseAnd();
		while (L && T[P].T == ETok::Or)
		{
			++P;
			TSharedPtr<FNode> R = ParseAnd();
			if (!R) { return nullptr; }
			TSharedPtr<FNode> N = MakeShared<FNode>();
			N->Type = FNode::EType::Or;
			N->Kids = {L, R};
			L = N;
		}
		return L;
	}
	TSharedPtr<FNode> ParseAnd()
	{
		TSharedPtr<FNode> L = ParseUnary();
		while (L && T[P].T == ETok::And)
		{
			++P;
			TSharedPtr<FNode> R = ParseUnary();
			if (!R) { return nullptr; }
			TSharedPtr<FNode> N = MakeShared<FNode>();
			N->Type = FNode::EType::And;
			N->Kids = {L, R};
			L = N;
		}
		return L;
	}
	TSharedPtr<FNode> ParseUnary()
	{
		const FTok& K = T[P];
		if (K.T == ETok::Not)
		{
			++P;
			TSharedPtr<FNode> In = ParseUnary();
			if (!In) { return nullptr; }
			TSharedPtr<FNode> N = MakeShared<FNode>();
			N->Type = FNode::EType::Not;
			N->Kids = {In};
			return N;
		}
		if (K.T == ETok::LParen)
		{
			++P;
			TSharedPtr<FNode> In = ParseOr();
			if (!In) { return nullptr; }
			if (T[P].T != ETok::RParen)
			{
				Err = TEXT("missing ')'");
				return nullptr;
			}
			++P;
			return In;
		}
		if (K.T == ETok::Atom)
		{
			++P;
			TSharedPtr<FNode> N = MakeShared<FNode>();
			N->Type = FNode::EType::Atom;
			ParseAtom(K.S, N->A);
			return N;
		}
		Err = K.T == ETok::End ? TEXT("unexpected end of condition") : FString::Printf(TEXT("unexpected '%s'"), *K.S);
		return nullptr;
	}
};
}

EKind KindOf(const FString& Name)
{
	for (const FCondNameKind& K : GCondNames)
	{
		if (Name.Equals(K.Name, ESearchCase::IgnoreCase))
		{
			return K.Kind;
		}
	}
	return EKind::Unknown;
}

void KnownNames(TArray<FString>& Out)
{
	for (const FCondNameKind& K : GCondNames)
	{
		Out.Add(K.Name);
	}
}

TSharedPtr<FNode> Parse(const FString& Text, FString& OutErr)
{
	TArray<FTok> Toks;
	if (!Tokenize(Text, Toks, OutErr))
	{
		return nullptr;
	}
	if (Toks.Num() <= 1)
	{
		OutErr = TEXT("empty condition");
		return nullptr;
	}
	FCondParser P(Toks);
	TSharedPtr<FNode> N = P.ParseOr();
	if (!N)
	{
		OutErr = P.Err;
		return nullptr;
	}
	if (Toks[P.P].T != ETok::End)
	{
		OutErr = FString::Printf(TEXT("unexpected '%s'"), *Toks[P.P].S);
		return nullptr;
	}
	return N;
}

TSharedPtr<FNode> ParseCached(const FString& Text, FString* OutErr)
{
	struct FEntry
	{
		TSharedPtr<FNode> N;
		FString Err;
	};
	static TMap<FString, FEntry> Cache;
	if (const FEntry* E = Cache.Find(Text))
	{
		if (OutErr) { *OutErr = E->Err; }
		return E->N;
	}
	if (Cache.Num() > 4096)
	{
		Cache.Reset();
	}
	FEntry E;
	E.N = Parse(Text, E.Err);
	Cache.Add(Text, E);
	if (OutErr) { *OutErr = E.Err; }
	return E.N;
}

bool Compare(double L, const FString& Op, double R)
{
	constexpr double Eps = 1e-6;
	if (Op == TEXT(">=")) return L >= R - Eps;
	if (Op == TEXT("<=")) return L <= R + Eps;
	if (Op == TEXT(">")) return L > R + Eps;
	if (Op == TEXT("<")) return L < R - Eps;
	if (Op == TEXT("!=")) return FMath::Abs(L - R) > Eps;
	if (Op == TEXT("==")) return FMath::Abs(L - R) <= Eps;
	return L != 0.0;   // no operator: truthy
}

void CollectAtoms(const TSharedPtr<FNode>& N, TArray<const FAtom*>& Out)
{
	if (!N)
	{
		return;
	}
	if (N->Type == FNode::EType::Atom)
	{
		Out.Add(&N->A);
	}
	for (const TSharedPtr<FNode>& K : N->Kids)
	{
		CollectAtoms(K, Out);
	}
}

bool Eval(const TSharedPtr<FNode>& N, TFunctionRef<bool(const FAtom&)> AtomFn)
{
	if (!N)
	{
		return false;
	}
	switch (N->Type)
	{
	case FNode::EType::Atom: return AtomFn(N->A);
	case FNode::EType::Not: return !Eval(N->Kids[0], AtomFn);
	case FNode::EType::And: return Eval(N->Kids[0], AtomFn) && Eval(N->Kids[1], AtomFn);
	case FNode::EType::Or: return Eval(N->Kids[0], AtomFn) || Eval(N->Kids[1], AtomFn);
	}
	return false;
}
}
