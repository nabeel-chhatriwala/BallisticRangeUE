// WAVE 4 BODYPHYS test behaviour "bodyphys_testhit": turns a real bullet hit (UBRShotSubsystem -> DispatchBulletHit)
// into a minimal FBRWoundEvent for UBRBodyPhysComponent, so the real shot path can be tested before WOUND's "human"
// behaviour exists. Used only by the test spawnable bodyphys_test (shadow); WOUND's behaviour replaces it.
#pragma once

#include "CoreMinimal.h"
#include "Data/BRBehaviour.h"
#include "BRBodyPhysTestBehaviour.generated.h"

UCLASS()
class BALLISTICRANGEUE_API UBRBodyPhysTestHitBehaviour : public UBRBehaviour
{
	GENERATED_BODY()
public:
	virtual void Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec) override;
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) override;

private:
	float DepositFraction = 1.f;   // share of the bullet momentum left in the body (1 = retained bullet)
};
