// BRLightingSubsystem.cpp -- see BRLightingSubsystem.h (RENDER2 agent).
#include "Lighting/BRLightingSubsystem.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Lighting/BRTimeOfDay.h"
#include "Misc/CommandLine.h"

void UBRLightingSubsystem::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	if (FParse::Param(FCommandLine::Get(), TEXT("BRNoToD")) || World.GetNetMode() == NM_DedicatedServer) { return; }
	for (TActorIterator<ABRTimeOfDay> It(&World); It; ++It) { return; }
	// W14 CORE: campaign maps light themselves from their <M>_Light_<preset> sublevel (profile "timeOfDay": false)
	if (!BRMap::Profile(&World).bTimeOfDay)
	{
		UE_LOG(LogTemp, Log, TEXT("BRLighting: W14 CORE map %s: no time-of-day actor (profile timeOfDay false)"), *BRMap::ShortName(&World));
		return;
	}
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
