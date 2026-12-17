// W12 SWEEP: test-only probes for player-like sweep runs (no gameplay change; console commands only).
//   br.sweep.Player            logs the player's weapon / movement state (gun, rounds, ads, scope, reload, brass ...)
//   br.sweep.Actors <substr>   logs actor name, class, location, actor yaw and root-component yaw of matching actors
#include "CoreMinimal.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRThirdPerson.h"
#include "Weapon/BRViewmodelComponent.h"
#include "Weapon/BRWeaponCharacter.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRSweep, Log, All);

namespace BRSweepProbeNS
{
	FAutoConsoleCommandWithWorldAndArgs GPlayer(TEXT("br.sweep.Player"), TEXT("W12 SWEEP test probe: logs the player's weapon / movement state"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
			ABRWeaponCharacter* C = PC ? Cast<ABRWeaponCharacter>(PC->GetPawn()) : nullptr;
			if (!C)
			{
				UE_LOG(LogBRSweep, Display, TEXT("W12SWEEP player: none"));
				return;
			}
			const UBRViewmodelComponent* V = C->Viewmodel;
			const UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>();
			const UBRThirdPersonComponent* Tps = C->FindComponentByClass<UBRThirdPersonComponent>();
			const UCharacterMovementComponent* Mv = C->GetCharacterMovement();
			FVector Eye;
			FRotator Rot;
			PC->GetPlayerViewPoint(Eye, Rot);
			const FString Tag = Args.Num() > 0 ? Args[0] : FString();
			UE_LOG(LogBRSweep, Display,
			       TEXT("W12SWEEP player %s gun=%s rounds=%d/%d ads=%.2f scopeView=%d mag=%.2f vfov=%.1f reload=%d (%.2f) cycling=%d gunAge=%.2f brass=%d particles=%d tps=%d pos=%s vel=%.0f falling=%d crouched=%d eye=%s rot=%s"),
			       *Tag, *C->GetGunId().ToString(), C->GetRounds(), C->GetCapacityTotal(), C->GetAds(), C->IsScopeView() ? 1 : 0, C->GetScopeMag(), C->GetCurrentVFov(),
			       V && V->IsReloading() ? 1 : 0, V ? V->GetReloadTime() : -1.0f, V && V->IsCycling() ? 1 : 0, C->GetGunAge(), Fx ? Fx->GetBrassCount() : -1,
			       Fx ? Fx->GetParticleCount() : -1, Tps && Tps->IsThirdPerson() ? 1 : 0, *C->GetActorLocation().ToCompactString(), C->GetVelocity().Size(),
			       Mv && Mv->IsFalling() ? 1 : 0, Mv && Mv->IsCrouching() ? 1 : 0, *Eye.ToCompactString(), *Rot.ToCompactString());
		}));

	FAutoConsoleCommandWithWorldAndArgs GActors(TEXT("br.sweep.Actors"), TEXT("W12 SWEEP test probe: br.sweep.Actors <name substring>: actor yaw vs root component yaw"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (!W || Args.Num() < 1)
			{
				return;
			}
			int32 N = 0;
			for (TActorIterator<AActor> It(W); It; ++It)
			{
				AActor* A = *It;
				if (!IsValid(A) || !A->GetName().Contains(Args[0]))
				{
					continue;
				}
				const USceneComponent* R = A->GetRootComponent();
				UE_LOG(LogBRSweep, Display, TEXT("W12SWEEP actor %s (%s) at %s actorYaw=%.1f rootYaw=%.1f hidden=%d"), *A->GetName(), *A->GetClass()->GetName(),
				       *A->GetActorLocation().ToCompactString(), A->GetActorRotation().Yaw, R ? R->GetComponentRotation().Yaw : 0.0, A->IsHidden() ? 1 : 0);
				if (++N >= 40)
				{
					break;
				}
			}
		}));
}
