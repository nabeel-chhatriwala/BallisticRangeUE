// BRTestLab.cpp -- see BRTestLab.h (TOOLS).
#include "Test/BRTestLab.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "CoreGlobals.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY(LogBRTestLab);

namespace BRTestLabPrivate
{
	// Code defaults when testlab.json is missing or has no "dropLevels".
	static const TCHAR* const DefaultDrops[] = {TEXT("Range_Veg"), TEXT("Range_Detail"), TEXT("Range_Clutter")};

	static void ParseList(const TCHAR* Key, TArray<FString>& Out)
	{
		FString V;
		if (FParse::Value(FCommandLine::Get(), Key, V, /*bShouldStopOnSeparator*/ false))
		{
			// FParse::Value stops at the first space; also accept ',' / ';' / '+' separated names
			V.ReplaceInline(TEXT(";"), TEXT(","));
			V.ReplaceInline(TEXT("+"), TEXT(","));
			TArray<FString> Parts;
			V.ParseIntoArray(Parts, TEXT(","), true);
			for (FString& P : Parts)
			{
				P.TrimStartAndEndInline();
				if (!P.IsEmpty())
				{
					Out.AddUnique(P);
				}
			}
		}
	}

	static FString ShortLevelName(const ULevelStreaming* L)
	{
		// /Game/Maps/Range_Veg -> Range_Veg (PIE prefixes like UEDPIE_0_ are stripped too)
		FString Name = FPackageName::GetShortName(L->GetWorldAssetPackageName());
		int32 Us = INDEX_NONE;
		if (Name.StartsWith(TEXT("UEDPIE_")) && Name.RightChop(7).FindChar(TEXT('_'), Us))
		{
			Name = Name.RightChop(7 + Us + 1);
		}
		return Name;
	}
}

bool UBRTestLabSubsystem::IsLabMode()
{
	static const bool bLab = FParse::Param(FCommandLine::Get(), TEXT("BRLab"));
	return bLab;
}

bool UBRTestLabSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return IsLabMode() && Super::ShouldCreateSubsystem(Outer);
}

void UBRTestLabSubsystem::PostInitialize()
{
	Super::PostInitialize();
	using namespace BRTestLabPrivate;
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	InitSeconds = FPlatformTime::Seconds() - GStartTime;

	// testlab.json (TOOLS' own data file); code defaults when it is missing
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("testlab.json"));
	TArray<FString> Drops;
	const TArray<TSharedPtr<FJsonValue>>* DropArr = nullptr;
	if (J.IsValid() && J->TryGetArrayField(TEXT("dropLevels"), DropArr) && DropArr)
	{
		for (const TSharedPtr<FJsonValue>& V : *DropArr)
		{
			FString S;
			if (V.IsValid() && V->TryGetString(S) && !S.IsEmpty())
			{
				Drops.AddUnique(S);
			}
		}
	}
	else
	{
		for (const TCHAR* D : DefaultDrops)
		{
			Drops.AddUnique(D);
		}
	}
	// W14 CORE: a map profile with levels.labDrop names this map's heavy sublevels (else levels.veg + levels.clutter)
	{
		const FBRMapProfile& Prof = BRMap::Profile(W);
		if (Prof.bHasLabDrop || ((Prof.bHasClutter || Prof.bHasVeg) && !Prof.IsLegacy()))
		{
			Drops.Reset();
			for (const FString& D : Prof.bHasLabDrop ? Prof.LabDropLevels : Prof.VegLevels) { Drops.AddUnique(D); }
			if (!Prof.bHasLabDrop) { for (const FString& D : Prof.ClutterLevels) { Drops.AddUnique(D); } }
		}
	}
	TArray<FString> Keep, More;
	ParseList(TEXT("BRLabKeep="), Keep);
	ParseList(TEXT("BRLabDrop="), More);
	for (const FString& M : More)
	{
		Drops.AddUnique(M);
	}
	Drops.RemoveAll([&Keep](const FString& D) { return Keep.ContainsByPredicate([&D](const FString& K) { return K.Equals(D, ESearchCase::IgnoreCase); }); });

	// Remove the streaming levels before LoadMap's FlushLevelStreaming loads the always-loaded ones.
	TArray<ULevelStreaming*> ToRemove;
	TArray<FString> Kept;
	for (ULevelStreaming* L : W->GetStreamingLevels())
	{
		if (!L)
		{
			continue;
		}
		const FString Short = ShortLevelName(L);
		const bool bDrop = Drops.ContainsByPredicate([&Short](const FString& D) { return D.Equals(Short, ESearchCase::IgnoreCase); });
		if (bDrop && !L->GetLoadedLevel())
		{
			ToRemove.Add(L);
			Dropped.Add(Short);
		}
		else
		{
			Kept.Add(Short);
		}
	}
	W->RemoveStreamingLevels(ToRemove);

	// Optional console variables for the lab ("cvars": {"grass.Enable": "0", ...}); set at code priority so the
	// usual -ExecCmds / br-live overrides still win.
	int32 NumCvars = 0;
	const TSharedPtr<FJsonObject>* Cv = nullptr;
	if (J.IsValid() && J->TryGetObjectField(TEXT("cvars"), Cv) && Cv && Cv->IsValid())
	{
		for (const auto& Pair : (*Cv)->Values)
		{
			const FString Name(*Pair.Key);
			if (Name.StartsWith(TEXT("_")) || !Pair.Value.IsValid())
			{
				continue;
			}
			FString Val;
			if (!Pair.Value->TryGetString(Val))
			{
				double D = 0.0;
				if (!Pair.Value->TryGetNumber(D))
				{
					continue;
				}
				Val = FString::SanitizeFloat(D);
			}
			if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(*Name))
			{
				C->Set(*Val, ECVF_SetByCode);
				++NumCvars;
			}
		}
	}

	UE_LOG(LogBRTestLab, Display, TEXT("BRLAB world %s: dropped %d sublevel(s) [%s], kept [%s], %d cvar(s); t=%.1f s since start"),
		*W->GetMapName(), Dropped.Num(), *FString::Join(Dropped, TEXT(",")), *FString::Join(Kept, TEXT(",")), NumCvars, InitSeconds);
}

// br.lab.Info: lab state of the current world (also the Live Coding probe of br-host: edit the text, br-host patch)
static FAutoConsoleCommandWithWorldAndArgs GBrLabInfo(TEXT("br.lab.Info"), TEXT("TOOLS: -BRLab state of this world (dropped sublevels)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		const UBRTestLabSubsystem* S = W ? W->GetSubsystem<UBRTestLabSubsystem>() : nullptr;
		UE_LOG(LogBRTestLab, Display, TEXT("BRLAB info v1: lab %d, world %s, dropped [%s]"), UBRTestLabSubsystem::IsLabMode() ? 1 : 0,
			W ? *W->GetMapName() : TEXT("-"), S ? *FString::Join(S->GetDropped(), TEXT(",")) : TEXT(""));
	}));

void UBRTestLabSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	int32 Actors = 0;
	for (const ULevel* L : InWorld.GetLevels())
	{
		Actors += L ? L->Actors.Num() : 0;
	}
	UE_LOG(LogBRTestLab, Display, TEXT("BRLAB begin play: %d level(s), %d actor(s), t=%.1f s since start"),
		InWorld.GetLevels().Num(), Actors, FPlatformTime::Seconds() - GStartTime);
}
