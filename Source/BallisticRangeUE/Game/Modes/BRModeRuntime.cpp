#include "Game/Modes/BRModeRuntime.h"

#include "Engine/World.h"
#include "Game/BRModeSubsystem.h"

FBRModeRuntime::FBRModeRuntime(UBRModeSubsystem* InSub, UWorld* InWorld, FName InId, const TMap<FName, FString>& InOpts)
	: Sub(InSub), World(InWorld), ModeId(InId), Opts(InOpts)
{
	const FVector S = BRModes::Station(InWorld);
	St = FVector2D(S.X, S.Y);
}

FString FBRModeRuntime::O(const TCHAR* Key, const TCHAR* Default) const
{
	const FString* V = Opts.Find(FName(Key));
	return V ? *V : FString(Default);
}

double FBRModeRuntime::Now() const { return World ? World->GetTimeSeconds() : 0.0; }

void FBRModeRuntime::End() { BRModes::Despawn(World, Props); }

void FBRModeRuntime::Finish()
{
	if (bFinished)
	{
		return;
	}
	bFinished = true;
	FBRModeResult R;
	R.ModeId = ModeId;
	if (BuildResult(R) && Sub)
	{
		Sub->NotifyFinished(R);
	}
}

TArray<FBRHudLine> FBRModeRuntime::HeaderLines() const { return TArray<FBRHudLine>(); }
