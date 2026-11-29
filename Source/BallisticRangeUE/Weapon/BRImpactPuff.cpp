#include "Weapon/BRImpactPuff.h"

#include "Components/MaterialBillboardComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

ABRImpactPuff::ABRImpactPuff()
{
	PrimaryActorTick.bCanEverTick = true;
	Sprite = CreateDefaultSubobject<UMaterialBillboardComponent>(TEXT("Sprite"));
	Sprite->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Sprite->SetCastShadow(false);
	RootComponent = Sprite;
	SetCanBeDamaged(false);
}

void ABRImpactPuff::Init(float SizeCm, const FVector& DriftCmS, const FLinearColor& Color, float LifeS)
{
	Size = SizeCm;
	Drift = DriftCmS;
	Life = FMath::Max(0.3f, LifeS);
	UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRWeapons/Materials/M_BR_FX_Dust.M_BR_FX_Dust"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!M)
	{
		SetLifeSpan(0.1f);
		return;
	}
	MidA = UMaterialInstanceDynamic::Create(M, this);
	MidB = UMaterialInstanceDynamic::Create(M, this);
	for (UMaterialInstanceDynamic* Mid : {MidA.Get(), MidB.Get()})
	{
		Mid->SetVectorParameterValue(TEXT("Color"), Color);
		Mid->SetScalarParameterValue(TEXT("Seed"), FMath::FRand());
		Mid->SetScalarParameterValue(TEXT("Opacity"), 0.0f);
	}
	TArray<FMaterialSpriteElement> Els;
	FMaterialSpriteElement A;
	A.Material = MidA;
	A.BaseSizeX = A.BaseSizeY = Size * 0.2f;
	Els.Add(A);
	FMaterialSpriteElement B = A;
	B.Material = MidB;
	Els.Add(B);
	Sprite->SetElements(Els);
	SetLifeSpan(Life + 0.2f);
}

void ABRImpactPuff::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Age += DeltaSeconds;
	const float X = FMath::Clamp(Age / Life, 0.0f, 1.0f);
	if (Sprite->Elements.Num() >= 2)
	{
		// fast burst then slow spread; the second, larger layer lags and lifts
		const float Grow = 1.0f - FMath::Pow(1.0f - FMath::Min(1.0f, X * 2.5f), 3.0f);
		Sprite->Elements[0].BaseSizeX = Sprite->Elements[0].BaseSizeY = Size * (0.25f + 0.75f * Grow);
		Sprite->Elements[1].BaseSizeX = Sprite->Elements[1].BaseSizeY = Size * (0.15f + 1.05f * Grow * X);
		Sprite->MarkRenderStateDirty();
	}
	const float FadeIn = FMath::Min(1.0f, Age / 0.04f);
	const float Fade = FadeIn * FMath::Square(1.0f - X);
	if (MidA)
	{
		MidA->SetScalarParameterValue(TEXT("Opacity"), 0.85f * Fade);
	}
	if (MidB)
	{
		MidB->SetScalarParameterValue(TEXT("Opacity"), 0.45f * Fade);
	}
	AddActorWorldOffset((Drift + FVector(0, 0, 30.0f * (1.0f - X))) * DeltaSeconds);
	if (Age > Life)
	{
		Destroy();
	}
}
