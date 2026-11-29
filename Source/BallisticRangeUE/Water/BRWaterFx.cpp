// LAKE agent: water FX (see BRWaterFx.h).
#include "Water/BRWaterFx.h"

#include "Water/BRWaterSubsystem.h"
#include "Water/BRLakeActor.h"
#include "Weapon/BRFxSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundAttenuation.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "TimerManager.h"

namespace
{
const TCHAR* GWaterKindMat[FBRWaterFx::KNum] = {TEXT("MI_BRW_Spray"), TEXT("MI_BRW_Drop"), TEXT("MI_BRW_Mist"), TEXT("MI_BRW_Foam"), TEXT("MI_BRW_Bubble"), TEXT("MI_BRW_Mud")};
const int32 GKindSort[FBRWaterFx::KNum] = {3, 4, 2, 1, 0, 0};
constexpr int32 GWaterMaxParts = 6000;
constexpr float GWaterGrav = 981.0f;
const FLinearColor GWaterWhite(0.82f, 0.86f, 0.87f);      // aerated water (lit, slightly blue-green)
const FLinearColor GMist(0.80f, 0.83f, 0.84f);
const FLinearColor GMudC(0.23f, 0.20f, 0.14f);
}

void FBRWaterFx::Init(UBRWaterSubsystem* InOwner, ABRLakeActor* InLake)
{
	Owner = InOwner;
	Lake = InLake;
	for (int32 K = 0; K < KNum; ++K)
	{
		UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/BRWater/FX/%s.%s"), GWaterKindMat[K], GWaterKindMat[K]), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!M)
		{
			UE_LOG(LogTemp, Warning, TEXT("BRWater FX material %s missing"), GWaterKindMat[K]);
		}
		Ism[K] = InLake ? InLake->MakeFxIsm(FName(*FString::Printf(TEXT("WaterFx_%s"), GWaterKindMat[K])), M, GKindSort[K]) : nullptr;
	}
	// preload the sounds now (a first splash must not hitch on disk loads)
	for (const TCHAR* Pre : {TEXT("splash_bullet"), TEXT("splash_heavy"), TEXT("splash_object"), TEXT("ricochet_water"), TEXT("splash_column"), TEXT("wade")})
	{
		LoadVariant(Pre);
	}
}

FBRWaterFx::FPart& FBRWaterFx::Add(EKind K)
{
	if (Parts.Num() >= GWaterMaxParts)
	{
		Parts.RemoveAt(0, Parts.Num() / 8, EAllowShrinking::No);   // drop the oldest
	}
	FPart& P = Parts.AddDefaulted_GetRef();
	P.Kind = K;
	P.Rot = Rng.FRandRange(0.0f, 2.0f * PI);
	return P;
}

FVector FBRWaterFx::Listener() const
{
	UWorld* W = Owner ? Owner->GetWorld() : nullptr;
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (PC && PC->PlayerCameraManager)
	{
		return PC->PlayerCameraManager->GetCameraLocation();
	}
	return FVector::ZeroVector;
}

float FBRWaterFx::PixScale(const FVector& P, float MaxK) const
{
	UWorld* W = Owner ? Owner->GetWorld() : nullptr;
	const UBRFxSubsystem* Fx = W ? W->GetSubsystem<UBRFxSubsystem>() : nullptr;
	const float PixRad = Fx ? Fx->ViewPixelRad : 0.0015f;
	// keep the smallest features >= ~1.2 px wherever they are seen from (scope views shrink PixRad)
	return FMath::Clamp(FVector::Dist(P, Listener()) * PixRad / 1.2f, 1.0f, MaxK);
}

// ------------------------------------------------------------------------------------------------------------ recipes
void FBRWaterFx::BulletSplash(const FVector& Pos, const FVector& Dir, float SpeedMs, float EnergyJ, float DiamM, float AngleDeg, bool bRicochet, float WaterDepthCm)
{
	const float S = FMath::Clamp(FMath::Pow(FMath::Max(EnergyJ, 30.0f) / 1500.0f, 1.0f / 3.0f), 0.42f, 2.7f);
	const float Steep = FMath::SmoothStep(7.0f, 45.0f, AngleDeg);
	FVector Dh(Dir.X, Dir.Y, 0.0);
	Dh = Dh.IsNearlyZero() ? FVector::ForwardVector : Dh.GetSafeNormal();
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Dh);
	const float Pix = PixScale(Pos, 6.0f);
	// column height: ~0.5 m (9 mm) .. ~1.1 m (5.56) .. ~1.5 m (.308) .. ~3.5 m (.50 BMG) for a steep entry; a shallow
	// entry throws a lower, longer, forward-leaning sheet; a skip throws a flat rooster tail along the new path.
	UBRWaterSubsystem& O = *Owner;
	const FLinearColor Spray = O.CfColor(TEXT("splash.sprayColor"), GWaterWhite);
	const float Hc = O.Cf(TEXT("splash.columnCm"), 105.0f) * FMath::Pow(S, O.Cf(TEXT("splash.columnExp"), 1.65f)) *
	                 FMath::Lerp(O.Cf(TEXT("splash.shallowColumn"), 0.55f), 1.0f, Steep) * (bRicochet ? O.Cf(TEXT("splash.ricochetColumn"), 0.55f) : 1.0f);
	const float V0 = FMath::Sqrt(2.0f * GWaterGrav * Hc);
	// 1) plume / column sheets
	const int32 NSheet = FMath::RoundToInt(O.Cf(TEXT("splash.sheets.0"), 5.0f) + O.Cf(TEXT("splash.sheets.1"), 9.0f) * S);
	for (int32 I = 0; I < NSheet; ++I)
	{
		FPart& P = Add(KSpray);
		const float U = Rng.FRand();
		FVector D = FVector::UpVector * FMath::Lerp(0.55f, 1.0f, Steep) + Dh * FMath::Lerp(1.1f, 0.12f, Steep) * (bRicochet ? 1.3f : 1.0f)
		          + Side * Rng.FRandRange(-0.22f, 0.22f) * FMath::Lerp(1.0f, 0.6f, Steep);
		D.Normalize();
		P.P = Pos + Side * Rng.FRandRange(-3.0f, 3.0f) * S + Dh * Rng.FRandRange(-2.0f, 6.0f) * S;
		P.V = D * V0 * FMath::Lerp(0.35f, 1.0f, FMath::Sqrt(U));
		P.Life = FMath::Max(0.35f, 2.0f * P.V.Z / GWaterGrav + 0.25f) * Rng.FRandRange(0.85f, 1.1f);
		P.Size0 = (4.0f + 6.0f * S) * FMath::Max(1.0f, Pix * 0.5f);
		P.Size1 = P.Size0 * Rng.FRandRange(1.8f, 2.8f);
		P.SizePow = 0.6f;
		P.Drag = 0.25f;
		P.C = Spray;
		P.Alpha = Rng.FRandRange(0.55f, 0.85f);
		P.FadeIn = 0.03f;
		P.FadePow = 1.3f;
		P.Cell = (float)Rng.RandRange(0, 15);
		P.Stretch = 0.11f;
		P.LandRipple = 0.0f;
	}
	// the spout: a few long streaks at the full column speed (the Worthington jet / forward sheet)
	for (int32 I = 0; I < 2 + FMath::RoundToInt(S); ++I)
	{
		FPart& P = Add(KSpray);
		FVector D = FVector::UpVector * FMath::Lerp(0.5f, 1.0f, Steep) + Dh * FMath::Lerp(1.0f, 0.06f, Steep) * (bRicochet ? 1.4f : 1.0f) + Side * Rng.FRandRange(-0.05f, 0.05f);
		D.Normalize();
		P.P = Pos;
		P.V = D * V0 * Rng.FRandRange(0.85f, 1.05f);
		P.Life = FMath::Max(0.3f, 2.0f * P.V.Z / GWaterGrav + 0.2f);
		P.Size0 = (5.0f + 5.0f * S) * FMath::Max(1.0f, Pix * 0.5f);
		P.Size1 = P.Size0 * 2.2f;
		P.Drag = 0.15f;
		P.C = Spray;
		P.Alpha = 0.8f;
		P.FadeIn = 0.02f;
		P.FadePow = 1.1f;
		P.Cell = (float)Rng.RandRange(0, 15);
		P.Stretch = 0.16f;
	}
	// 2) droplets: crown (steep) / forward fan (shallow) / jet
	const int32 NDrop = FMath::RoundToInt((O.Cf(TEXT("splash.drops.0"), 28.0f) + O.Cf(TEXT("splash.drops.1"), 70.0f) * S) * (bRicochet ? 0.8f : 1.0f));
	for (int32 I = 0; I < NDrop; ++I)
	{
		FPart& P = Add(KDrop);
		FVector D;
		float Sp;
		if (Rng.FRand() < Steep)
		{
			// crown ring + Worthington jet
			const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
			const float El = FMath::DegreesToRadians(Rng.FRandRange(48.0f, 82.0f));
			D = (FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * FMath::Cos(El) + FVector::UpVector * FMath::Sin(El)) + Dh * 0.25f;
			Sp = V0 * Rng.FRandRange(0.35f, 1.05f);
		}
		else
		{
			const float Az = FMath::DegreesToRadians(Rng.FRandRange(-38.0f, 38.0f) * (bRicochet ? 0.6f : 1.0f));
			const float El = FMath::DegreesToRadians(Rng.FRandRange(8.0f, bRicochet ? 26.0f : 42.0f));
			const FVector H = Dh * FMath::Cos(Az) + Side * FMath::Sin(Az);
			D = H * FMath::Cos(El) + FVector::UpVector * FMath::Sin(El);
			Sp = (250.0f + 650.0f * Rng.FRand()) * FMath::Sqrt(S) * (bRicochet ? 1.4f : 1.0f);
		}
		D.Normalize();
		P.P = Pos + Rng.VRand() * 2.0f * S;
		P.V = D * Sp;
		P.Life = 2.5f;
		P.Size0 = P.Size1 = Rng.FRandRange(0.6f, 1.6f) * FMath::Sqrt(S) * Pix;
		P.Drag = 0.15f;
		P.C = Spray * 1.1f;
		P.Alpha = 0.9f;
		P.FadeIn = 0.0f;
		P.FadePow = 0.3f;
		P.Stretch = 0.022f;
		P.LandRipple = 0.15f * S;
	}
	// 3) mist for rifles and up
	const int32 NMist = S > O.Cf(TEXT("splash.mistAboveS"), 0.7f) ? FMath::RoundToInt(1.0f + 2.5f * S) : 0;
	for (int32 I = 0; I < NMist; ++I)
	{
		FPart& P = Add(KMist);
		P.P = Pos + FVector::UpVector * Hc * Rng.FRandRange(0.2f, 0.6f) + Dh * Hc * (1.0f - Steep) * Rng.FRandRange(0.2f, 0.7f);
		P.V = FVector::UpVector * Rng.FRandRange(10.0f, 60.0f) + Dh * 40.0f * (1.0f - Steep);
		P.Life = Rng.FRandRange(1.4f, 2.4f);
		P.Size0 = 25.0f * S;
		P.Size1 = 110.0f * S;
		P.Grav = 0.0f;
		P.Drag = 1.5f;
		P.C = GMist;
		P.Alpha = O.Cf(TEXT("splash.mistAlpha"), 0.22f);
		P.FadeIn = 0.08f;
		P.Cell = Rng.FRandRange(0.0f, 0.2f);
	}
	// 4) aerated white water left on the surface
	for (int32 I = 0; I < (S > 0.8f ? 2 : 1); ++I)
	{
		FPart& P = Add(KFoam);
		P.P = Pos + Dh * Rng.FRandRange(0.0f, 20.0f) * S * (1.0f - Steep) + FVector(0, 0, 0.5f);
		P.Life = O.CfRand(TEXT("splash.foamLifeS"), 3.0f, 6.0f) * FMath::Sqrt(S);
		P.Size0 = 18.0f * S;
		P.Size1 = 70.0f * S;
		P.SizePow = 0.4f;
		P.Grav = 0.0f;
		P.Drag = 3.0f;
		P.C = FLinearColor(0.9f, 0.92f, 0.9f);
		P.Alpha = 0.85f;
		P.FadeIn = 0.02f;
		P.FadePow = 1.0f;
		P.Cell = (float)Rng.RandRange(0, 3);
	}
	// sound: ricochet skip = slap + whine, entry = plunk / slap by size
	if (bRicochet)
	{
		Play(TEXT("ricochet_water"), Pos, FMath::Clamp(0.45f + 0.25f * S, 0.3f, 1.0f), Rng.FRandRange(0.9f, 1.12f));
	}
	else
	{
		Play(S > 1.6f ? TEXT("splash_heavy") : TEXT("splash_bullet"), Pos, FMath::Clamp(0.35f + 0.3f * S, 0.25f, 1.0f), Rng.FRandRange(0.92f, 1.1f) / FMath::Pow(S, 0.15f));
	}
}

void FBRWaterFx::UnderwaterTrail(const FVector& A, const FVector& B, float EnergyJ, bool bBottom)
{
	const float Len = FVector::Dist(A, B);
	const float S = FMath::Clamp(FMath::Pow(FMath::Max(EnergyJ, 30.0f) / 1500.0f, 1.0f / 3.0f), 0.42f, 2.7f);
	const int32 N = FMath::Clamp(FMath::RoundToInt(Len / 2.5f), 4, 160);
	for (int32 I = 0; I < N; ++I)
	{
		const float T = (float)I / (float)N;
		FPart& P = Add(KBubble);
		P.bUnder = true;
		P.P = FMath::Lerp(A, B, T) + Rng.VRand() * 1.2f * S * (1.0f - 0.6f * T);
		P.V = Rng.VRand() * 8.0f + FVector(0, 0, 5.0f);
		P.Grav = 0.0f;
		P.Buoy = Rng.FRandRange(25.0f, 60.0f);
		P.Drag = 2.0f;
		P.Life = Rng.FRandRange(1.0f, 2.6f) * (1.0f - 0.5f * T);
		P.Size0 = Rng.FRandRange(0.8f, 2.6f) * S * (1.0f - 0.5f * T);
		P.Size1 = P.Size0 * 0.7f;
		P.C = FLinearColor(0.85f, 0.92f, 0.95f);
		P.Alpha = 0.9f;
		P.FadeIn = 0.0f;
		P.FadePow = 0.6f;
	}
	if (bBottom)
	{
		for (int32 I = 0; I < 3 + FMath::RoundToInt(3.0f * S); ++I)
		{
			FPart& P = Add(KMud);
			P.bUnder = true;
			P.P = B + Rng.VRand() * 5.0f * S + FVector(0, 0, 4.0f);
			P.V = Rng.VRand() * 25.0f * S + FVector(0, 0, 18.0f);
			P.Grav = 0.0f;
			P.Buoy = 2.0f;
			P.Drag = 2.5f;
			P.Life = Rng.FRandRange(2.5f, 4.5f);
			P.Size0 = 10.0f * S;
			P.Size1 = 55.0f * S;
			P.C = GMudC;
			P.Alpha = 0.8f;
			P.FadeIn = 0.03f;
			P.FadePow = 1.2f;
			P.Cell = Rng.FRandRange(0.0f, 0.3f);
		}
	}
}

void FBRWaterFx::Column(const FVector& Pos, float RadiusCm, float StrengthMs)
{
	// a contact / shallow underwater charge: a white dome then a tall plume, spray rain, base surge mist, foam ring
	UBRWaterSubsystem& O = *Owner;
	const FLinearColor Spray = O.CfColor(TEXT("splash.sprayColor"), GWaterWhite);
	const float H = FMath::Clamp(StrengthMs * StrengthMs / (2.0f * 9.81f) * 100.0f, 50.0f, O.Cf(TEXT("splash.explosionMaxCm"), 3500.0f));   // cm
	const float V0 = FMath::Sqrt(2.0f * GWaterGrav * H);
	const float K = FMath::Clamp(RadiusCm / 300.0f, 0.3f, 4.0f);
	for (int32 I = 0; I < FMath::RoundToInt(O.Cf(TEXT("splash.explosionSheets"), 40.0f) + 30.0f * K); ++I)
	{
		FPart& P = Add(KSpray);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		const float R = RadiusCm * 0.45f * FMath::Sqrt(Rng.FRand());
		const float Spread = Rng.FRandRange(0.0f, 0.35f);
		FVector D = FVector(FMath::Cos(Az) * Spread, FMath::Sin(Az) * Spread, 1.0f).GetSafeNormal();
		P.P = Pos + FVector(FMath::Cos(Az) * R, FMath::Sin(Az) * R, 0.0f);
		P.V = D * V0 * FMath::Lerp(0.3f, 1.0f, FMath::Sqrt(Rng.FRand()));
		P.Life = 2.0f * P.V.Z / GWaterGrav + 0.4f;
		P.Size0 = Rng.FRandRange(40.0f, 90.0f) * K;
		P.Size1 = P.Size0 * Rng.FRandRange(2.0f, 3.0f);
		P.Drag = 0.12f;
		P.C = GWaterWhite;
		P.Alpha = Rng.FRandRange(0.6f, 0.9f);
		P.FadeIn = 0.02f;
		P.FadePow = 1.2f;
		P.Cell = (float)Rng.RandRange(0, 15);
		P.Stretch = 0.05f;
	}
	// the first instant: a white dome of aerated water over the charge
	for (int32 I = 0; I < 14; ++I)
	{
		FPart& P = Add(KSpray);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		const float El = FMath::DegreesToRadians(Rng.FRandRange(25.0f, 80.0f));
		P.P = Pos;
		P.V = (FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * FMath::Cos(El) + FVector::UpVector * FMath::Sin(El)) * V0 * Rng.FRandRange(0.25f, 0.45f);
		P.Life = Rng.FRandRange(0.9f, 1.4f);
		P.Size0 = RadiusCm * 0.6f;
		P.Size1 = RadiusCm * Rng.FRandRange(1.4f, 2.0f);
		P.SizePow = 0.4f;
		P.Drag = 1.2f;
		P.C = Spray;
		P.Alpha = 0.9f;
		P.FadeIn = 0.01f;
		P.FadePow = 1.6f;
		P.Cell = (float)Rng.RandRange(0, 15);
	}
	for (int32 I = 0; I < FMath::RoundToInt(O.Cf(TEXT("splash.explosionDrops"), 250.0f) + 100.0f * K); ++I)
	{
		FPart& P = Add(KDrop);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		const float El = FMath::DegreesToRadians(Rng.FRandRange(50.0f, 88.0f));
		P.P = Pos + FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * RadiusCm * 0.3f * Rng.FRand();
		P.V = (FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * FMath::Cos(El) + FVector::UpVector * FMath::Sin(El)) * V0 * Rng.FRandRange(0.25f, 1.1f);
		P.Life = 6.0f;
		P.Size0 = P.Size1 = Rng.FRandRange(1.5f, 4.0f) * PixScale(Pos, 5.0f);
		P.Drag = 0.12f;
		P.C = GWaterWhite * 1.1f;
		P.Alpha = 0.9f;
		P.FadeIn = 0.0f;
		P.FadePow = 0.3f;
		P.Stretch = 0.025f;
		P.LandRipple = 0.35f;
	}
	for (int32 I = 0; I < FMath::RoundToInt(8.0f + 6.0f * K); ++I)
	{
		FPart& P = Add(KMist);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		const float R = RadiusCm * Rng.FRandRange(0.0f, 0.8f);
		P.P = Pos + FVector(FMath::Cos(Az) * R, FMath::Sin(Az) * R, H * Rng.FRandRange(0.0f, 0.7f));
		P.V = FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * Rng.FRandRange(150.0f, 600.0f) * K + FVector(0, 0, Rng.FRandRange(0.0f, 150.0f));
		P.Life = Rng.FRandRange(3.0f, 6.0f);
		P.Size0 = 120.0f * K;
		P.Size1 = 520.0f * K;
		P.Grav = 0.0f;
		P.Drag = 0.9f;
		P.C = GMist;
		P.Alpha = 0.32f;
		P.FadeIn = 0.05f;
		P.Cell = Rng.FRandRange(0.0f, 0.25f);
	}
	for (int32 I = 0; I < 5; ++I)
	{
		FPart& P = Add(KFoam);
		P.P = Pos + Rng.VRand() * FVector(1, 1, 0) * RadiusCm * 0.5f + FVector(0, 0, 0.5f);
		P.Life = Rng.FRandRange(8.0f, 14.0f);
		P.Size0 = RadiusCm * 0.8f;
		P.Size1 = RadiusCm * 3.0f;
		P.SizePow = 0.35f;
		P.Grav = 0.0f;
		P.Drag = 3.0f;
		P.C = FLinearColor(0.88f, 0.9f, 0.88f);
		P.Alpha = 0.9f;
		P.FadeIn = 0.15f;
		P.FadePow = 1.0f;
		P.Cell = (float)Rng.RandRange(0, 3);
	}
	Play(TEXT("splash_column"), Pos, 1.0f, Rng.FRandRange(0.93f, 1.05f));
}

void FBRWaterFx::ObjectSplash(const FVector& Pos, const FVector& VelCm, float MassKg, float SizeCm)
{
	const float VImp = FMath::Max(0.0f, -VelCm.Z) / 100.0f;
	const float E = 0.5f * MassKg * VImp * VImp;
	const float S = FMath::Clamp(FMath::Pow(FMath::Max(E, 0.5f) / 60.0f, 1.0f / 3.0f), 0.25f, 2.5f) * FMath::Clamp(SizeCm / 30.0f, 0.5f, 2.0f);
	const float V0 = FMath::Sqrt(2.0f * GWaterGrav * 40.0f * S);
	for (int32 I = 0; I < FMath::RoundToInt(14.0f + 30.0f * S); ++I)
	{
		FPart& P = Add(KDrop);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		const float El = FMath::DegreesToRadians(Rng.FRandRange(40.0f, 80.0f));
		P.P = Pos + FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * SizeCm * 0.5f;
		P.V = (FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * FMath::Cos(El) + FVector::UpVector * FMath::Sin(El)) * V0 * Rng.FRandRange(0.3f, 1.0f) + VelCm * FVector(0.2f, 0.2f, 0.0f);
		P.Life = 2.0f;
		P.Size0 = P.Size1 = Rng.FRandRange(0.6f, 1.8f) * FMath::Sqrt(S) * PixScale(Pos, 5.0f);
		P.Drag = 0.3f;
		P.C = GWaterWhite * 1.1f;
		P.Alpha = 0.85f;
		P.FadeIn = 0.0f;
		P.FadePow = 0.3f;
		P.Stretch = 0.02f;
		P.LandRipple = 0.08f;
	}
	for (int32 I = 0; I < FMath::RoundToInt(2.0f + 4.0f * S); ++I)
	{
		FPart& P = Add(KSpray);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		P.P = Pos + FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * SizeCm * 0.4f;
		P.V = (FVector(FMath::Cos(Az) * 0.4f, FMath::Sin(Az) * 0.4f, 1.0f)).GetSafeNormal() * V0 * Rng.FRandRange(0.4f, 0.9f);
		P.Life = 2.0f * P.V.Z / GWaterGrav + 0.2f;
		P.Size0 = (6.0f + 6.0f * S);
		P.Size1 = P.Size0 * 2.5f;
		P.Drag = 0.8f;
		P.C = GWaterWhite;
		P.Alpha = 0.6f;
		P.Cell = (float)Rng.RandRange(0, 15);
		P.Stretch = 0.04f;
	}
	{
		FPart& P = Add(KFoam);
		P.P = Pos + FVector(0, 0, 0.5f);
		P.Life = 3.0f + 2.0f * S;
		P.Size0 = SizeCm;
		P.Size1 = SizeCm * 2.5f + 40.0f * S;
		P.Grav = 0.0f;
		P.Drag = 3.0f;
		P.C = FLinearColor(0.9f, 0.92f, 0.9f);
		P.Alpha = 0.7f;
		P.FadeIn = 0.02f;
		P.FadePow = 1.0f;
		P.Cell = (float)Rng.RandRange(0, 3);
	}
	Play(S > 1.2f ? TEXT("splash_heavy") : TEXT("splash_object"), Pos, FMath::Clamp(0.25f + 0.35f * S, 0.15f, 1.0f), Rng.FRandRange(0.9f, 1.15f) / FMath::Sqrt(FMath::Max(S, 0.3f)));
}

void FBRWaterFx::Wade(const FVector& Pos, const FVector& VelCm)
{
	for (int32 I = 0; I < 6; ++I)
	{
		FPart& P = Add(KDrop);
		const float Az = Rng.FRandRange(0.0f, 2.0f * PI);
		P.P = Pos + FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * 8.0f;
		P.V = FVector(FMath::Cos(Az) * 60.0f, FMath::Sin(Az) * 60.0f, Rng.FRandRange(80.0f, 200.0f)) + VelCm * 0.6f;
		P.Life = 1.5f;
		P.Size0 = P.Size1 = Rng.FRandRange(0.4f, 0.9f);
		P.Drag = 0.3f;
		P.C = GWaterWhite * 1.1f;
		P.Alpha = 0.8f;
		P.FadeIn = 0.0f;
		P.FadePow = 0.3f;
		P.Stretch = 0.02f;
		P.LandRipple = 0.0f;
	}
	FPart& F = Add(KFoam);
	F.P = Pos + FVector(0, 0, 0.5f);
	F.Life = 2.5f;
	F.Size0 = 25.0f;
	F.Size1 = 70.0f;
	F.Grav = 0.0f;
	F.Drag = 3.0f;
	F.C = FLinearColor(0.9f, 0.92f, 0.9f);
	F.Alpha = 0.45f;
	F.Cell = (float)Rng.RandRange(0, 3);
}

// ------------------------------------------------------------------------------------------------------------ update
void FBRWaterFx::Tick(float Dt)
{
	const double T0 = FPlatformTime::Seconds();
	RipplesFromDropsThisFrame = 0;
	for (int32 I = Parts.Num() - 1; I >= 0; --I)
	{
		FPart& P = Parts[I];
		P.Age += Dt;
		bool bDie = P.Age >= P.Life;
		if (!bDie)
		{
			P.V *= FMath::Max(0.0f, 1.0f - P.Drag * Dt);
			P.V.Z += (-GWaterGrav * P.Grav + P.Buoy) * Dt;
			P.P += P.V * Dt;
			P.Rot += P.RotV * Dt;
			if (P.Kind == KFoam)
			{
				float Z;
				if (Owner && Owner->GetSurfaceHeight(P.P, Z))
				{
					P.P.Z = Z + 0.6f;
				}
			}
			else if (P.bUnder)
			{
				float Z;
				if (!Owner || !Owner->GetSurfaceHeight(P.P, Z) || P.P.Z > Z - 1.0f)
				{
					bDie = true;   // bubble reached the surface
				}
			}
			else if (P.V.Z < 0.0f && (P.LandRipple > 0.0f || P.Kind == KDrop || P.Kind == KSpray))
			{
				float Z;
				if (Owner && Owner->GetSurfaceHeight(P.P, Z) && P.P.Z < Z)
				{
					if (P.LandRipple > 0.0f && RipplesFromDropsThisFrame < 24)
					{
						Owner->AddSimImpulse(P.P, 18.0f, -P.LandRipple * FMath::Min(1.0f, -P.V.Z / 500.0f));
						++RipplesFromDropsThisFrame;
					}
					bDie = P.Kind == KDrop || P.Age > 0.3f;
				}
			}
		}
		if (bDie)
		{
			Parts.RemoveAtSwap(I, 1, EAllowShrinking::No);
		}
	}
	Render();
	LastStatMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

void FBRWaterFx::Render()
{
	TArray<FTransform> Xf[KNum];
	TArray<float> Cd[KNum];
	for (const FPart& P : Parts)
	{
		const float X = FMath::Clamp(P.Age / FMath::Max(1e-4f, P.Life), 0.0f, 1.0f);
		const float Size = FMath::Lerp(P.Size0, P.Size1, FMath::Pow(X, P.SizePow));
		const float A = P.Alpha * (P.FadeIn > 0.0f ? FMath::Min(1.0f, X / P.FadeIn) : 1.0f) * FMath::Pow(1.0f - X, P.FadePow);
		float Len = 0.0f;
		FVector Axis = FVector::ForwardVector;
		float Pivot = P.Rot;
		if (P.Stretch > 0.0f)
		{
			const float Sp = P.V.Size();
			if (Sp > 1.0f && Sp * P.Stretch > Size)
			{
				Len = Sp * P.Stretch;
				Axis = P.V / Sp;
				Pivot = 0.85f;
			}
		}
		const float Frame = (P.Kind == KMist || P.Kind == KMud) ? FMath::Clamp(P.Cell + (1.0f - P.Cell) * FMath::Pow(X, 0.7f), 0.0f, 0.999f) : P.Cell;
		const float S = FMath::Max(Size, Len) / 100.0f;
		FQuat Q = FQuat::Identity;
		if (Len > 0.0f)
		{
			Q = FRotationMatrix::MakeFromX(Axis).ToQuat();
		}
		else if (P.Kind == KFoam)
		{
			Q = FQuat(FVector::UpVector, P.Rot);
		}
		Xf[P.Kind].Add(FTransform(Q, P.P, FVector(FMath::Max(S, 0.001f))));
		TArray<float>& D = Cd[P.Kind];
		D.Add(Size);
		D.Add(Pivot);
		D.Add(P.C.R);
		D.Add(P.C.G);
		D.Add(P.C.B);
		D.Add(A);
		D.Add(Frame);
		D.Add(Len);
	}
	for (int32 K = 0; K < KNum; ++K)
	{
		UInstancedStaticMeshComponent* C = Ism[K].Get();
		if (!C)
		{
			continue;
		}
		const int32 N = Xf[K].Num();
		if (N == 0 && C->GetInstanceCount() == 0)
		{
			continue;
		}
		if (C->GetInstanceCount() != N)
		{
			C->ClearInstances();
			if (N > 0)
			{
				C->AddInstances(Xf[K], false, true, false);
			}
		}
		else
		{
			C->BatchUpdateInstancesTransforms(0, Xf[K], true, false, true);
		}
		for (int32 I = 0; I < N; ++I)
		{
			C->SetCustomData(I, TArray<float>(&Cd[K][I * 8], 8), false);
		}
		C->MarkRenderStateDirty();
	}
}

// ------------------------------------------------------------------------------------------------------------- audio
USoundBase* FBRWaterFx::LoadVariant(const TCHAR* Prefix)
{
	TArray<USoundBase*>* Arr = SoundCache.Find(Prefix);
	if (!Arr)
	{
		Arr = &SoundCache.Add(Prefix);
		for (int32 I = 1; I <= 8; ++I)
		{
			const FString Name = FString::Printf(TEXT("SW_BRW_%s_%d"), Prefix, I);
			USoundBase* S = LoadObject<USoundBase>(nullptr, *FString::Printf(TEXT("/Game/BRWater/Audio/%s.%s"), *Name, *Name), nullptr, LOAD_NoWarn | LOAD_Quiet);
			if (!S)
			{
				break;
			}
			Arr->Add(S);
			if (Owner)
			{
				Owner->KeepAlive.Add(S);
			}
		}
	}
	return Arr->Num() ? (*Arr)[Rng.RandRange(0, Arr->Num() - 1)] : nullptr;
}

void FBRWaterFx::Play(const TCHAR* Prefix, const FVector& Pos, float Volume, float Pitch, bool bDelay)
{
	UWorld* W = Owner ? Owner->GetWorld() : nullptr;
	USoundBase* S = LoadVariant(Prefix);
	if (!W || !S)
	{
		return;
	}
	USoundAttenuation* A = Owner->GetAttenuation();
	const float D = FVector::Dist(Pos, Listener()) / 100.0f;
	const float Delay = bDelay ? D / 343.0f : 0.0f;
	if (Delay < 0.02f)
	{
		UGameplayStatics::PlaySoundAtLocation(W, S, Pos, FRotator::ZeroRotator, Volume, Pitch, 0.0f, A);
		return;
	}
	TWeakObjectPtr<UWorld> Ww = W;
	TWeakObjectPtr<USoundBase> Ws = S;
	TWeakObjectPtr<USoundAttenuation> Wa = A;
	FTimerHandle H;
	W->GetTimerManager().SetTimer(H, FTimerDelegate::CreateLambda([Ww, Ws, Wa, Pos, Volume, Pitch]()
	{
		if (Ww.IsValid() && Ws.IsValid())
		{
			UGameplayStatics::PlaySoundAtLocation(Ww.Get(), Ws.Get(), Pos, FRotator::ZeroRotator, Volume, Pitch, 0.0f, Wa.Get());
		}
	}), Delay, false);
}
