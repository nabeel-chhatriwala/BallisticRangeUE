#include "Weapon/BRWeaponGameMode.h"

#include "Camera/PlayerCameraManager.h"
#include "Data/BRMapProfile.h"   // W14 CORE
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
	// W14 CORE: BRMap::FindBench: PlayerStartTag or actor tag "Bench" (cooked-safe), then the name / editor label, then any
	// PlayerStart; a campaign map without a bench logs an Error (once per world).
	if (APlayerStart* S = BRMap::FindBench(GetWorld()))
	{
		return S;
	}
	return Super::ChoosePlayerStart_Implementation(Player);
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
