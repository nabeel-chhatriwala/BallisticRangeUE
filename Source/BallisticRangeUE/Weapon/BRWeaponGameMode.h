// BRWeaponGameMode.h — project default game mode for the ballistic range (weapons agent): ABRWeaponCharacter +
// ABRWeaponPlayerController + ABRWeaponHUD, spawning at Range_Main's PlayerStart_Bench.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "BRWeaponGameMode.generated.h"

UCLASS()
class BALLISTICRANGEUE_API ABRWeaponGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ABRWeaponGameMode();
	virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;
};

UCLASS()
class BALLISTICRANGEUE_API ABRWeaponPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	ABRWeaponPlayerController();

protected:
	virtual void BeginPlay() override;
};
