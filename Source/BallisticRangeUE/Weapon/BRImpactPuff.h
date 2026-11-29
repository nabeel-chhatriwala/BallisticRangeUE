// BRImpactPuff.h — cheap bullet-impact dust puff (weapons agent): two camera-facing translucent sprites that grow,
// rise / drift with the wind and fade out, then the actor destroys itself. No Niagara dependency.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "BRImpactPuff.generated.h"

class UMaterialBillboardComponent;
class UMaterialInstanceDynamic;

UCLASS(NotPlaceable)
class BALLISTICRANGEUE_API ABRImpactPuff : public AActor
{
	GENERATED_BODY()

public:
	ABRImpactPuff();

	/** SizeCm: final puff diameter; Drift: cm/s (wind); Color: soil colour (linear). */
	void Init(float SizeCm, const FVector& DriftCmS, const FLinearColor& Color, float LifeS = 1.6f);

	virtual void Tick(float DeltaSeconds) override;

private:
	UPROPERTY(VisibleAnywhere, Category = "Puff") TObjectPtr<UMaterialBillboardComponent> Sprite;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> MidA;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> MidB;
	float Age = 0.0f;
	float Life = 1.6f;
	float Size = 60.0f;
	FVector Drift = FVector::ZeroVector;
};
