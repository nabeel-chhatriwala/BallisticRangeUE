// BRLightingSubsystem.h -- spawns a transient ABRTimeOfDay in game worlds that have none placed (RENDER2 agent).
// Disable with -BRNoToD on the command line.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRLightingSubsystem.generated.h"

UCLASS()
class BALLISTICRANGEUE_API UBRLightingSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override
	{
		return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
	}
	virtual void OnWorldBeginPlay(UWorld& World) override;
};
