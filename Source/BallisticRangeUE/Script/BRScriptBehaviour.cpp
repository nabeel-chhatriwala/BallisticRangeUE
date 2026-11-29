#include "Script/BRScriptBehaviour.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Script/BRScriptSubsystem.h"

BR_REGISTER_BEHAVIOUR("script", UBRScriptBehaviour)

void UBRScriptBehaviour::Configure(const TSharedPtr<FJsonObject>& InParams, const TSharedPtr<FJsonObject>& Spec)
{
	Params = InParams.IsValid() ? InParams : MakeShared<FJsonObject>();
	File = BRData::Str(Params, TEXT("file"));
	Priority = static_cast<int32>(BRData::Num(Params, TEXT("priority"), 10.0));   // before the built-in behaviours by default
}

void UBRScriptBehaviour::BeginPlay()
{
	Super::BeginPlay();
	UWorld* W = GetWorld();
	if (W && W->IsGameWorld() && InstanceId == 0)
	{
		if (UBRScriptSubsystem* S = W->GetSubsystem<UBRScriptSubsystem>())
		{
			InstanceId = S->CreateObjectInstance(File, GetOwner(), Params);
		}
	}
}

void UBRScriptBehaviour::EndPlay(const EEndPlayReason::Type Reason)
{
	if (InstanceId != 0)
	{
		if (UBRScriptSubsystem* S = UBRScriptSubsystem::Get(this))
		{
			S->DestroyInstance(InstanceId, Reason == EEndPlayReason::Destroyed || Reason == EEndPlayReason::RemovedFromWorld);
		}
		InstanceId = 0;
	}
	Super::EndPlay(Reason);
}

FBRHitResponse UBRScriptBehaviour::OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	UBRScriptSubsystem* S = InstanceId != 0 ? UBRScriptSubsystem::Get(this) : nullptr;
	return S ? S->CallHit(InstanceId, Hit, Bullet, DistM) : FBRHitResponse();
}

void UBRScriptBehaviour::OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS)
{
	if (UBRScriptSubsystem* S = InstanceId != 0 ? UBRScriptSubsystem::Get(this) : nullptr)
	{
		S->CallBlast(InstanceId, PosCm, TntKg, OverpressureKPa, ImpulsePaS);
	}
}

void UBRScriptBehaviour::OnReset()
{
	if (UBRScriptSubsystem* S = InstanceId != 0 ? UBRScriptSubsystem::Get(this) : nullptr)
	{
		S->CallReset(InstanceId);
	}
}
