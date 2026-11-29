// UBRScriptBehaviour (ASK) — behaviour type "script": gives a spawnable / level actor logic written in Lua.
//   "behaviours": [{"type": "script", "file": "Scripts/bounce_to_player.lua", "speed": 900}]
// The file is relative to Config/BRData (the "Scripts/" prefix and ".lua" suffix may be omitted). Every other key is
// passed to the script as `params`. Use ONE script behaviour per spawnable. See Script/BRScriptSubsystem.h.
#pragma once

#include "CoreMinimal.h"
#include "Data/BRBehaviour.h"
#include "BRScriptBehaviour.generated.h"

UCLASS()
class BALLISTICRANGEUE_API UBRScriptBehaviour : public UBRBehaviour
{
	GENERATED_BODY()
public:
	virtual void Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec) override;
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) override;
	virtual void OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS) override;
	virtual void OnReset() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	int32 GetInstanceId() const { return InstanceId; }
	const TSharedPtr<FJsonObject>& GetParams() const { return Params; }

	UPROPERTY(VisibleAnywhere, Category = "BR") FString File;

private:
	TSharedPtr<FJsonObject> Params;
	int32 InstanceId = 0;
};
