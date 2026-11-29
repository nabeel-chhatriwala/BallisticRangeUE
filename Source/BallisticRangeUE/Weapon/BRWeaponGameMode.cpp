#include "Weapon/BRWeaponGameMode.h"

#include "Camera/PlayerCameraManager.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerStart.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Weapon/BRWeaponHUD.h"

ABRWeaponGameMode::ABRWeaponGameMode()
{
	DefaultPawnClass = ABRWeaponCharacter::StaticClass();
	PlayerControllerClass = ABRWeaponPlayerController::StaticClass();
	HUDClass = ABRWeaponHUD::StaticClass();
}

AActor* ABRWeaponGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
	APlayerStart* Fallback = nullptr;
	for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
	{
		APlayerStart* S = *It;
		bool bBench = S->PlayerStartTag == FName("Bench") || S->GetName().Contains(TEXT("Bench"));
#if WITH_EDITOR
		bBench |= S->GetActorLabel().Contains(TEXT("Bench"));
#endif
		if (bBench)
		{
			return S;
		}
		if (!Fallback)
		{
			Fallback = S;
		}
	}
	return Fallback ? Fallback : Super::ChoosePlayerStart_Implementation(Player);
}

ABRWeaponPlayerController::ABRWeaponPlayerController()
{
	bShowMouseCursor = false;
}

void ABRWeaponPlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (IsLocalPlayerController())
	{
		SetInputMode(FInputModeGameOnly());
		bShowMouseCursor = false;
		if (PlayerCameraManager)
		{
			PlayerCameraManager->ViewPitchMin = -85.0f;
			PlayerCameraManager->ViewPitchMax = 85.0f;
		}
	}
}
