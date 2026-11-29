#include "Boom/BRBoomFx.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"
#include "Weapon/BRShotSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBoomFx, Log, All);

// ─── camera shake ────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBoomShakePattern::GetShakePatternInfoImpl(FCameraShakeInfo& OutInfo) const
{
	OutInfo.Duration = FCameraShakeDuration(Dur);
}

void UBRBoomShakePattern::StartShakePatternImpl(const FCameraShakePatternStartParams& Params)
{
	T = 0.0f;
	Seed = FMath::FRandRange(0.0f, 100.0f);
}

void UBRBoomShakePattern::UpdateShakePatternImpl(const FCameraShakePatternUpdateParams& Params, FCameraShakePatternUpdateResult& OutResult)
{
	T += Params.DeltaTime;
	// a sharp punch (the front) then a decaying rumble: pitch kick up, small random yaw / roll, a few mm of translation
	const float Punch = FMath::Exp(-T / 0.05f);
	const float Rumble = FMath::Exp(-T / (Dur * 0.35f));
	const float W = 2.0f * PI;
	const float N1 = FMath::Sin(W * 13.0f * T + Seed) * 0.6f + FMath::Sin(W * 23.0f * T + Seed * 1.7f) * 0.4f;
	const float N2 = FMath::Sin(W * 17.0f * T + Seed * 2.3f) * 0.6f + FMath::Sin(W * 29.0f * T + Seed * 0.7f) * 0.4f;
	OutResult.Rotation = FRotator(0.9f * Punch + 0.35f * N1 * Rumble, 0.25f * N2 * Rumble, 0.3f * N1 * Rumble);
	OutResult.Location = FVector(-0.6f * Punch, 0.25f * N2 * Rumble, 0.25f * N1 * Rumble);
}

UBRBoomShake::UBRBoomShake(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UBRBoomShakePattern>(TEXT("RootShakePattern")))
{
	bSingleInstance = false;
}

// ─── host ────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
const TCHAR* GBoomKindMat[] = {TEXT("MI_FX_Burst"), TEXT("MI_FX_FlashStar"), TEXT("MI_FX_Spark"), TEXT("MI_FX_Smoke"), TEXT("MI_FX_Smoke"), TEXT("MI_FX_Dust"), TEXT("MI_FX_Chunk")};
constexpr int32 GBoomMaxParts = 6000;
constexpr int32 GBoomMaxDecals = 90;
}

void UBRBoomFx::Init(UWorld* InWorld)
{
	World = InWorld;
	// render the instances after every tick of the frame: particles emitted by a hit this frame show this frame
	PostTickHandle = FWorldDelegates::OnWorldPostActorTick.AddUObject(this, &UBRBoomFx::OnPostActorTick);
}

void UBRBoomFx::BeginDestroy()
{
	FWorldDelegates::OnWorldPostActorTick.Remove(PostTickHandle);
	Super::BeginDestroy();
}

void UBRBoomFx::OnPostActorTick(UWorld* InWorld, ELevelTick TickType, float Dt)
{
	if (bDirty && InWorld == World.Get())
	{
		bDirty = false;
		Render();
	}
}

bool UBRBoomFx::EnsureHost()
{
	if (Host && IsValid(Host))
	{
		return true;
	}
	UWorld* W = World.Get();
	if (bHostFailed || !W)
	{
		return false;
	}
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (!Plane)
	{
		bHostFailed = true;
		return false;
	}
	FActorSpawnParameters P;
	P.ObjectFlags = RF_Transient;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Host = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
	if (!Host)
	{
		bHostFailed = true;
		return false;
	}
	USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("BoomFxRoot"));
	Root->SetMobility(EComponentMobility::Movable);
	Host->SetRootComponent(Root);
	Root->RegisterComponent();
	Ism.Reset();
	for (int32 K = 0; K < KNum; ++K)
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Host, FName(*FString::Printf(TEXT("BoomIsm_%d"), K)));
		C->SetMobility(EComponentMobility::Movable);
		C->SetupAttachment(Root);
		C->SetStaticMesh(Plane);
		C->NumCustomDataFloats = 8;
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(false);
		C->bReceivesDecals = false;
		C->SetGenerateOverlapEvents(false);
		C->bAffectDistanceFieldLighting = false;
		C->bVisibleInRayTracing = false;
		C->SetCanEverAffectNavigation(false);
		C->TranslucencySortPriority = (K == KSmoke || K == KSmokeBig || K == KDust) ? 0 : 2;
		UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/BRWeapons/FX/%s.%s"), GBoomKindMat[K], GBoomKindMat[K]), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (M && (K == KSmoke || K == KSmokeBig || K == KDust))
		{
			// big explosion sprites: wide soft-particle fade against the ground, no near-camera cut for close stills
			UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(M, Host);
			Mid->SetScalarParameterValue(TEXT("SoftDist"), K == KSmoke ? 40.0f : 220.0f);
			Mid->SetScalarParameterValue(TEXT("NearA"), K == KSmoke ? 4.0f : 30.0f);
			Mid->SetScalarParameterValue(TEXT("NearB"), K == KSmoke ? 15.0f : 150.0f);
			M = Mid;
		}
		if (M)
		{
			C->SetMaterial(0, M);
		}
		else
		{
			UE_LOG(LogBRBoomFx, Warning, TEXT("FX material %s missing"), GBoomKindMat[K]);
		}
		C->RegisterComponent();
		Ism.Add(C);
	}
	for (int32 I = 0; I < 3; ++I)
	{
		UPointLightComponent* L = NewObject<UPointLightComponent>(Host, FName(*FString::Printf(TEXT("BoomLight_%d"), I)));
		L->SetupAttachment(Root);
		L->SetMobility(EComponentMobility::Movable);
		L->SetIntensityUnits(ELightUnits::Candelas);
		L->SetIntensity(0.0f);
		L->SetCastShadows(false);
		L->SetVisibility(false);
		L->RegisterComponent();
		Lights.Add(L);
		LightT.Add(-1.0f);
		LightDur.Add(0.1f);
		LightPeak.Add(0.0f);
	}
	DecalBase = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRBoom/Materials/M_BRBoom_Decal.M_BRBoom_Decal"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!DecalBase)
	{
		UE_LOG(LogBRBoomFx, Warning, TEXT("M_BRBoom_Decal missing (run ue_scripts/boom/import_boom.py): fallback impact decal"));
		DecalBase = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	return true;
}

void UBRBoomFx::Clear()
{
	Parts.Reset();
	for (UDecalComponent* D : Decals)
	{
		if (IsValid(D))
		{
			D->DestroyComponent();
		}
	}
	Decals.Reset();
	for (int32 I = 0; I < Lights.Num(); ++I)
	{
		LightT[I] = -1.0f;
		if (Lights[I]) Lights[I]->SetVisibility(false);
	}
	Render();
}

FVector UBRBoomFx::Listener() const
{
	if (const UWorld* W = World.Get())
	{
		if (const APlayerController* Pc = W->GetFirstPlayerController())
		{
			if (Pc->PlayerCameraManager)
			{
				return Pc->PlayerCameraManager->GetCameraLocation();
			}
		}
	}
	return FVector::ZeroVector;
}

FVector UBRBoomFx::WindAt(const FVector& P) const
{
	if (const UWorld* W = World.Get())
	{
		if (const UBRShotSubsystem* S = W->GetSubsystem<UBRShotSubsystem>())
		{
			return S->WindAt(P, S->GetSimTime());
		}
	}
	return FVector::ZeroVector;
}

float UBRBoomFx::GroundZ(const FVector& P, float MaxDropCm, FVector* OutNormal, AActor** OutActor) const
{
	const UWorld* W = World.Get();
	if (!W)
	{
		return -1e9f;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBoomGround), true);
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	FHitResult Hit;
	// world-static only: terrain, berms, structures (not the BOOM stands / targets / debris)
	if (W->LineTraceSingleByObjectType(Hit, P + FVector(0, 0, 10.0), P - FVector(0, 0, MaxDropCm), FCollisionObjectQueryParams(ECC_WorldStatic), Q))
	{
		if (OutNormal) *OutNormal = Hit.ImpactNormal;
		if (OutActor) *OutActor = Hit.GetActor();
		return Hit.ImpactPoint.Z;
	}
	return -1e9f;
}

// ─── particles ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBoomFx::Emit(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& RightIn)
{
	if (!EnsureHost())
	{
		return;
	}
	const FVector Z = Dir.GetSafeNormal().IsNearlyZero() ? FVector::UpVector : Dir.GetSafeNormal();
	FVector X = (RightIn - Z * FVector::DotProduct(RightIn, Z)).GetSafeNormal();
	if (X.IsNearlyZero())
	{
		X = FVector::CrossProduct(FMath::Abs(Z.Z) < 0.95 ? FVector::UpVector : FVector::ForwardVector, Z).GetSafeNormal();
	}
	const FVector Y = FVector::CrossProduct(Z, X);
	for (int32 I = 0; I < E.Count && Parts.Num() < GBoomMaxParts; ++I)
	{
		FVector D;
		const float Phi = Rng.FRandRange(0.0f, 2.0f * PI);
		if (E.DirMode == 2)
		{
			const float El = E.ElevMin + Rng.FRand() * E.Spread;
			D = (X * FMath::Cos(Phi) + Y * FMath::Sin(Phi)) * FMath::Cos(El) + Z * FMath::Sin(El);
		}
		else
		{
			const float C = FMath::Lerp(1.0f, FMath::Cos(E.Spread), Rng.FRand());
			const float S = FMath::Sqrt(FMath::Max(0.0f, 1.0f - C * C));
			D = Z * C + (X * FMath::Cos(Phi) + Y * FMath::Sin(Phi)) * S;
		}
		const float Sp = FMath::Lerp(E.SpeedMin, E.SpeedMax, FMath::Pow(Rng.FRand(), E.SpeedPow)) * 100.0f;
		FPart P;
		P.Kind = E.Kind;
		P.P = Origin + Rng.GetUnitVector() * E.PosJitter * 100.0f * FMath::Pow(Rng.FRand(), 0.5f);
		P.V = D * Sp;
		P.Life = FMath::Max(0.02f, E.Life * (1.0f + E.LifeRand * (Rng.FRand() * 2.0f - 1.0f) * 0.5f));
		P.Delay = E.Delay;
		const float Sr = 1.0f + E.SizeRand * (Rng.FRand() * 2.0f - 1.0f);
		P.Size0 = E.Size0 * 100.0f * Sr;
		P.Size1 = E.Size1 * 100.0f * Sr;
		P.SizePow = E.SizePow;
		P.Rot = Rng.FRandRange(0.0f, 2.0f * PI);
		P.RotV = E.Kind == KDust ? 0.0f : Rng.FRandRange(-1.0f, 1.0f) * E.Spin * 2.0f;
		if (E.Kind == KDust)
		{
			P.Rot = 0.0f;
		}
		P.Drag = E.Drag;
		P.DragLate = E.DragLate;
		P.Buoy = E.Buoy;
		P.Grav = E.Grav;
		P.Wind = E.Wind;
		const float Cr = 1.0f + E.ColorRand * (Rng.FRand() * 2.0f - 1.0f);
		P.C0 = E.C0 * Cr;
		P.C1 = E.C1 * Cr;
		P.C0.A = P.C1.A = 1.0f;
		P.Alpha = E.Alpha;
		P.FadeIn = E.FadeIn;
		P.FadePow = E.FadePow;
		P.Frame0 = E.Frame0;
		P.FramePow = E.FramePow;
		P.Stretch = E.Stretch;
		P.GroundZ = E.GroundZ;
		P.Land = E.Land;
		Parts.Add(P);
	}
	bDirty = true;
}

void UBRBoomFx::Tick(float DtIn)
{
	const float Dt = FMath::Min(DtIn, 0.05f);
	JuiceDecalClock += Dt;
	if (JuiceDecalClock > 1.0f)
	{
		JuiceDecalClock = 0.0f;
		JuiceDecalsThisSec = 0;
	}
	for (int32 I = 0; I < Lights.Num(); ++I)
	{
		if (LightT[I] < 0.0f || !Lights[I])
		{
			continue;
		}
		LightT[I] += Dt;
		if (LightT[I] > LightDur[I])
		{
			LightT[I] = -1.0f;
			Lights[I]->SetVisibility(false);
		}
		else
		{
			const float K = FMath::Exp(-3.0f * LightT[I] / LightDur[I]);
			Lights[I]->SetIntensity(LightPeak[I] * K);
		}
	}
	if (Parts.Num() == 0)
	{
		bool bAny = false;
		for (int32 K = 0; K < KNum; ++K) bAny |= LastCounts[K] > 0;
		if (bAny) bDirty = true;
		return;
	}
	TArray<TPair<FVector, FVector>> NewJuice;
	for (int32 I = Parts.Num() - 1; I >= 0; --I)
	{
		FPart& P = Parts[I];
		if (P.Delay > 0.0f)
		{
			P.Delay -= Dt;
			continue;
		}
		P.Age += Dt;
		if (P.Age >= P.Life)
		{
			Parts.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		if (P.bLanded)
		{
			continue;
		}
		const float X = P.Age / P.Life;
		const float D = P.DragLate >= 0.0f ? FMath::Lerp(P.Drag, P.DragLate, FMath::SmoothStep(0.0f, 0.5f, X)) : P.Drag;
		P.V = P.Wind + (P.V - P.Wind) * FMath::Exp(-D * Dt);
		P.V.Z += (P.Buoy - P.Grav) * 100.0f * Dt;
		P.P += P.V * Dt;
		P.Rot += P.RotV * Dt;
		const float Sz = FMath::Lerp(P.Size0, P.Size1, FMath::Pow(X, P.SizePow));
		const float Floor = P.GroundZ + (P.Stretch > 0.0f || P.Land ? 0.3f : Sz * 0.25f);
		if (P.P.Z < Floor)
		{
			P.P.Z = Floor;
			if (P.Land)
			{
				if (P.Land == 1 && P.V.Z < -150.0f && NewJuice.Num() < 3 && JuiceDecalsThisSec < 10 && Rng.FRand() < 0.12f)
				{
					NewJuice.Add(TPair<FVector, FVector>(P.P, P.V));
				}
				P.bLanded = true;
				P.V = FVector::ZeroVector;
				P.Stretch = 0.0f;
				// a drop that landed lingers briefly as a wet dot
				P.Life = FMath::Min(P.Life, P.Age + FMath::FRandRange(0.6f, 2.0f));
				continue;
			}
			P.V.Z = FMath::Max(P.V.Z, 0.0f) * 0.2f;
			P.V.X *= 0.6f;
			P.V.Y *= 0.6f;
		}
	}
	for (const TPair<FVector, FVector>& J : NewJuice)
	{
		++JuiceDecalsThisSec;
		Decal(EBRBoomDecal::Juice, J.Key, FVector::UpVector, FMath::FRandRange(8.0f, 22.0f), 0.85f);
	}
	bDirty = true;
}

void UBRBoomFx::Render()
{
	if (!EnsureHost())
	{
		return;
	}
	const FVector Cam = Listener();
	struct FInst
	{
		float D;
		FTransform X;
		float C[8];
	};
	TArray<FInst> L[KNum];
	for (const FPart& P : Parts)
	{
		if (P.Delay > 0.0f)
		{
			continue;
		}
		const float X = FMath::Clamp(P.Age / FMath::Max(1e-4f, P.Life), 0.0f, 1.0f);
		const float Size = FMath::Lerp(P.Size0, P.Size1, FMath::Pow(X, P.SizePow));
		const float A = P.Alpha * (P.FadeIn > 0.0f ? FMath::Min(1.0f, X / P.FadeIn) : 1.0f) * FMath::Pow(1.0f - X, P.FadePow);
		if (A <= 0.002f)
		{
			continue;
		}
		const FLinearColor C = FMath::Lerp(P.C0, P.C1, X);
		float Len = 0.0f;
		FVector Axis = FVector::ForwardVector;
		float Pivot = 0.5f;
		if (P.Stretch > 0.0f)
		{
			const float Sp = P.V.Size();
			if (Sp > 1.0f)
			{
				Len = FMath::Max(Size, Sp * P.Stretch);
				Axis = P.V / Sp;
				Pivot = 1.0f;
			}
		}
		const bool bFlip = P.Kind == KSmoke || P.Kind == KSmokeBig || P.Kind == KDust;
		const float Frame = bFlip ? FMath::Clamp(P.Frame0 + (1.0f - P.Frame0) * FMath::Pow(X, P.FramePow), 0.0f, 0.999f) : 0.0f;
		const float S = FMath::Max(Size, Len) / 100.0f;
		const FQuat Q = Len > 0.0f ? FRotationMatrix::MakeFromX(Axis).ToQuat() : FQuat::Identity;
		const FVector Pos = P.Kind == KDust ? P.P + FVector(0.0, 0.0, Size * 0.47f) : P.P;
		FInst In;
		In.D = FVector::DistSquared(Pos, Cam);
		In.X = FTransform(Q, Pos, FVector(FMath::Max(S, 0.001f)));
		In.C[0] = Size; In.C[1] = Len > 0.0f ? Pivot : P.Rot; In.C[2] = C.R; In.C[3] = C.G; In.C[4] = C.B; In.C[5] = A; In.C[6] = Frame; In.C[7] = Len;
		L[P.Kind].Add(In);
	}
	for (int32 K = 0; K < KNum && K < Ism.Num(); ++K)
	{
		UInstancedStaticMeshComponent* C = Ism[K];
		if (!C)
		{
			continue;
		}
		// back to front inside a kind (translucent instances draw in instance order)
		L[K].Sort([](const FInst& A, const FInst& B) { return A.D > B.D; });
		const int32 N = L[K].Num();
		LastCounts[K] = N;
		TArray<FTransform> Xf;
		Xf.Reserve(N);
		for (const FInst& In : L[K]) Xf.Add(In.X);
		if (C->GetInstanceCount() != N)
		{
			C->ClearInstances();
			if (N > 0)
			{
				C->AddInstances(Xf, false, true, false);
			}
		}
		else if (N > 0)
		{
			C->BatchUpdateInstancesTransforms(0, Xf, true, false, true);
		}
		for (int32 I = 0; I < N; ++I)
		{
			C->SetCustomData(I, TArray<float>(L[K][I].C, 8), false);
		}
		C->MarkRenderStateDirty();
	}
}

FString UBRBoomFx::Stats() const
{
	return FString::Printf(TEXT("parts %d (burst %d star %d spark %d smoke %d big %d dust %d chunk %d) decals %d"), Parts.Num(), LastCounts[KBurst], LastCounts[KStar],
	                       LastCounts[KSpark], LastCounts[KSmoke], LastCounts[KSmokeBig], LastCounts[KDust], LastCounts[KChunk], Decals.Num());
}

// ─── decals / lights ─────────────────────────────────────────────────────────────────────────────────────────────────
UDecalComponent* UBRBoomFx::Decal(EBRBoomDecal Kind, const FVector& Pos, const FVector& NormalIn, float SizeCm, float Opacity, USceneComponent* AttachTo, float DepthCm)
{
	UWorld* W = World.Get();
	if (!W || !EnsureHost())
	{
		return nullptr;
	}
	const FVector N = NormalIn.GetSafeNormal().IsNearlyZero() ? FVector::UpVector : NormalIn.GetSafeNormal();
	UMaterialInterface* Base = DecalBase;
	if (Kind == EBRBoomDecal::Soil)
	{
		static const TCHAR* SoilMi[] = {TEXT("MI_BR_Decal_splash_soil_10_11"), TEXT("MI_BR_Decal_splash_soil_10_13"), TEXT("MI_BR_Decal_splash_soil_10_14"),
		                                TEXT("MI_BR_Decal_splash_soil_10_15"), TEXT("MI_BR_Decal_splash_soil_10_16"), TEXT("MI_BR_Decal_splash_soil_10_17")};
		const TCHAR* Nm = SoilMi[Rng.RandRange(0, 5)];
		if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/Range/Content/MI/%s.%s"), Nm, Nm), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Base = M;
		}
	}
	if (!Base)
	{
		return nullptr;
	}
	const FRotator Rot = (FRotationMatrix::MakeFromX(-N).ToQuat() * FQuat(FVector::XAxisVector, Rng.FRandRange(0.0f, 2.0f * PI))).Rotator();
	const FVector Ext(DepthCm > 0.0f ? DepthCm : FMath::Max(6.0f, SizeCm * 0.25f), SizeCm * 0.5f, SizeCm * 0.5f);
	UDecalComponent* D = AttachTo ? UGameplayStatics::SpawnDecalAttached(Base, Ext, AttachTo, NAME_None, Pos, Rot, EAttachLocation::KeepWorldPosition, 0.0f)
	                              : UGameplayStatics::SpawnDecalAtLocation(W, Base, Ext, Pos, Rot, 0.0f);
	if (!D)
	{
		return nullptr;
	}
	if (Base == DecalBase && Kind != EBRBoomDecal::Soil)
	{
		if (UMaterialInstanceDynamic* Mid = D->CreateDynamicMaterialInstance())
		{
			float Cell = 0.0f, Rough = 0.5f;
			FLinearColor C(0.1f, 0.1f, 0.1f);
			switch (Kind)
			{
			case EBRBoomDecal::Juice: Cell = 0; C = FLinearColor(0.13f, 0.008f, 0.014f) * Rng.FRandRange(0.8f, 1.2f); Rough = 0.42f; break;
			case EBRBoomDecal::Scorch: Cell = 1; C = FLinearColor(0.02f, 0.018f, 0.016f); Rough = 0.95f; break;
			case EBRBoomDecal::Crack: Cell = 2; C = FLinearColor(0.035f, 0.045f, 0.02f); Rough = 0.6f; break;
			case EBRBoomDecal::Powder: Cell = 3; C = FLinearColor(0.62f, 0.62f, 0.6f); Rough = 0.95f; break;
			case EBRBoomDecal::Hole: Cell = 1; C = FLinearColor(0.008f, 0.008f, 0.008f); Rough = 0.9f; break;
			default: break;
			}
			Mid->SetScalarParameterValue(TEXT("Cell"), Cell);
			Mid->SetVectorParameterValue(TEXT("Color"), C);
			Mid->SetScalarParameterValue(TEXT("Opacity"), Opacity);
			Mid->SetScalarParameterValue(TEXT("Roughness"), Rough);
			// fallback material (M_BR_ImpactDecal) parameters
			Mid->SetScalarParameterValue(TEXT("Seed"), Rng.FRand());
			Mid->SetScalarParameterValue(TEXT("Core"), 0.25f);
		}
	}
	D->SetFadeScreenSize(0.0f);
	D->SortOrder = Kind == EBRBoomDecal::Scorch ? 1 : (Kind == EBRBoomDecal::Juice ? 3 : 2);
	Decals.Add(D);
	while (Decals.Num() > GBoomMaxDecals)
	{
		if (UDecalComponent* Old = Decals[0])
		{
			Old->DestroyComponent();
		}
		Decals.RemoveAt(0);
	}
	return D;
}

void UBRBoomFx::Flash(const FVector& Pos, float Candela, float RadiusCm, float Dur, const FLinearColor& Color)
{
	if (!EnsureHost() || Lights.Num() == 0)
	{
		return;
	}
	int32 Best = 0;
	for (int32 I = 0; I < Lights.Num(); ++I)
	{
		if (LightT[I] < 0.0f)
		{
			Best = I;
			break;
		}
		if (LightT[I] > LightT[Best]) Best = I;
	}
	UPointLightComponent* L = Lights[Best];
	L->SetWorldLocation(Pos);
	L->SetAttenuationRadius(RadiusCm);
	L->SetLightColor(Color);
	L->SetSourceRadius(RadiusCm * 0.02f);
	L->SetIntensity(Candela);
	L->SetVisibility(true);
	LightT[Best] = 0.0f;
	LightDur[Best] = Dur;
	LightPeak[Best] = Candela;
}

// ─── audio ───────────────────────────────────────────────────────────────────────────────────────────────────────────
USoundAttenuation* UBRBoomFx::Attenuation(bool bNear)
{
	TObjectPtr<USoundAttenuation>& A = bNear ? AttNear : AttFar;
	if (!A)
	{
		A = NewObject<USoundAttenuation>(this);
		FSoundAttenuationSettings& S = A->Attenuation;
		S.bAttenuate = true;
		S.bSpatialize = true;
		S.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		S.AttenuationShape = EAttenuationShape::Sphere;
		S.bAttenuateWithLPF = true;
		S.bEnableReverbSend = true;
		if (bNear)
		{
			// melon splats: audible to ~150 m, dull with distance
			S.AttenuationShapeExtents = FVector(150.0f, 0.0f, 0.0f);
			S.FalloffDistance = 20000.0f;
			S.dBAttenuationAtMax = -46.0f;
			S.LPFRadiusMin = 1500.0f;
			S.LPFRadiusMax = 12000.0f;
			S.LPFFrequencyAtMin = 20000.0f;
			S.LPFFrequencyAtMax = 2500.0f;
		}
		else
		{
			// explosions: heard across the whole range; air absorption takes the top end off with distance
			S.AttenuationShapeExtents = FVector(1500.0f, 0.0f, 0.0f);
			S.FalloffDistance = 300000.0f;
			S.dBAttenuationAtMax = -34.0f;
			S.LPFRadiusMin = 4000.0f;
			S.LPFRadiusMax = 90000.0f;
			S.LPFFrequencyAtMin = 20000.0f;
			S.LPFFrequencyAtMax = 1400.0f;
		}
	}
	return A;
}

void UBRBoomFx::Play(const FString& Prefix, const FVector& Pos, float Volume, float Pitch, float DelayS, bool bNear)
{
	UWorld* W = World.Get();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	TArray<USoundBase*> Vars;
	for (int32 I = 1; I <= 8; ++I)
	{
		const FString Nm = FString::Printf(TEXT("SW_%s_%d"), *Prefix, I);
		TObjectPtr<USoundBase>* F = SoundCache.Find(Nm);
		if (!F)
		{
			USoundBase* S = LoadObject<USoundBase>(nullptr, *FString::Printf(TEXT("/Game/BRBoom/Audio/%s.%s"), *Nm, *Nm), nullptr, LOAD_NoWarn | LOAD_Quiet);
			F = &SoundCache.Add(Nm, S);
		}
		if (*F)
		{
			Vars.Add(*F);
		}
		else if (I > 1)
		{
			break;
		}
	}
	if (Vars.Num() == 0)
	{
		return;
	}
	int32& Last = LastVariant.FindOrAdd(Prefix, -1);
	int32 Ix = Rng.RandRange(0, Vars.Num() - 1);
	if (Vars.Num() > 1 && Ix == Last) Ix = (Ix + 1) % Vars.Num();
	Last = Ix;
	USoundBase* S = Vars[Ix];
	USoundAttenuation* A = Attenuation(bNear);
	UE_LOG(LogBRBoomFx, Log, TEXT("BRBOOM audio %s vol %.2f pitch %.2f delay %.3f s dist %.1f m %s"), *S->GetName(), Volume, Pitch, DelayS, FVector::Dist(Pos, Listener()) / 100.0f,
	       bNear ? TEXT("near") : TEXT("far"));
	if (DelayS <= 0.005f)
	{
		UGameplayStatics::PlaySoundAtLocation(W, S, Pos, FRotator::ZeroRotator, Volume, Pitch, 0.0f, A);
		return;
	}
	TWeakObjectPtr<USoundBase> Ws = S;
	TWeakObjectPtr<USoundAttenuation> Wa = A;
	TWeakObjectPtr<UWorld> Ww = W;
	FTimerHandle H;
	W->GetTimerManager().SetTimer(H, FTimerDelegate::CreateLambda([Ws, Wa, Ww, Pos, Volume, Pitch]()
	{
		if (Ww.IsValid() && Ws.IsValid())
		{
			UGameplayStatics::PlaySoundAtLocation(Ww.Get(), Ws.Get(), Pos, FRotator::ZeroRotator, Volume, Pitch, 0.0f, Wa.Get());
		}
	}), DelayS, false);
}

void UBRBoomFx::Preload()
{
	EnsureHost();
	static const TCHAR* Names[] = {TEXT("boom_near"), TEXT("boom_far"), TEXT("boom_big"), TEXT("debris_rain"), TEXT("melon_hit"), TEXT("melon_burst"), TEXT("splat_land"), TEXT("jar_hit")};
	for (const TCHAR* N : Names)
	{
		for (int32 I = 1; I <= 4; ++I)
		{
			const FString Nm = FString::Printf(TEXT("SW_%s_%d"), N, I);
			if (!SoundCache.Contains(Nm))
			{
				SoundCache.Add(Nm, LoadObject<USoundBase>(nullptr, *FString::Printf(TEXT("/Game/BRBoom/Audio/%s.%s"), *Nm, *Nm), nullptr, LOAD_NoWarn | LOAD_Quiet));
			}
		}
	}
	Attenuation(true);
	Attenuation(false);
}

void UBRBoomFx::Shake(float Scale, float DelayS)
{
	UWorld* W = World.Get();
	if (!W || Scale < 0.01f)
	{
		return;
	}
	TWeakObjectPtr<UWorld> Ww = W;
	auto Go = [Ww, Scale]()
	{
		if (UWorld* Wd = Ww.Get())
		{
			if (APlayerController* Pc = Wd->GetFirstPlayerController())
			{
				if (Pc->PlayerCameraManager)
				{
					Pc->PlayerCameraManager->StartCameraShake(UBRBoomShake::StaticClass(), FMath::Min(Scale, 3.0f));
				}
			}
		}
	};
	if (DelayS <= 0.005f)
	{
		Go();
		return;
	}
	FTimerHandle H;
	W->GetTimerManager().SetTimer(H, FTimerDelegate::CreateLambda(Go), DelayS, false);
}
