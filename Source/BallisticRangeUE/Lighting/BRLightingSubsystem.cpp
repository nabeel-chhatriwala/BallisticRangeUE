// BRLightingSubsystem.cpp -- see BRLightingSubsystem.h (RENDER2 agent).
#include "Lighting/BRLightingSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Lighting/BRTimeOfDay.h"
#include "Misc/CommandLine.h"

void UBRLightingSubsystem::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	if (FParse::Param(FCommandLine::Get(), TEXT("BRNoToD")) || World.GetNetMode() == NM_DedicatedServer) { return; }
	for (TActorIterator<ABRTimeOfDay> It(&World); It; ++It) { return; }
	FActorSpawnParameters P;
	P.ObjectFlags = RF_Transient;
	P.bDeferConstruction = true;
	P.Name = TEXT("BRTimeOfDay_Auto");
	if (ABRTimeOfDay* T = World.SpawnActor<ABRTimeOfDay>(ABRTimeOfDay::StaticClass(), FTransform::Identity, P))
	{
		T->bAutoSpawned = true;
		T->FinishSpawning(FTransform::Identity);
	}
}
