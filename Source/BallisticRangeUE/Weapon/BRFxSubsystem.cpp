#include "Weapon/BRFxSubsystem.h"
#include "Perf/BRPerfLoad.h"   // W11 STUTTER: no FlushAsyncLoading for assets that do not exist

#include "Camera/PlayerCameraManager.h"
#include "Components/AudioComponent.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "LandscapeProxy.h"
#include "Materials/Material.h"   // W12 SWEEP
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundWaveProcedural.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"
#include "Weapon/BRShotSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFx, Log, All);
static TAutoConsoleVariable<int32> CVarAudioLog(TEXT("br.audio.Log"), 0, TEXT("Log every weapons sound event (name, volume, delay, distance)."));
// W11 FLOAT: a resting case is re-checked ~4 times a second: what it lay on (a table, a piece, a body, the ground before a
// crater) can break, fall, move or be dug out, and the case must then fall again instead of hanging in the air.
// W12 SWEEP: the AR-15 / M700 / M82 case materials are Interchange glTF instances whose engine base material lacks the
// InstancedStaticMeshes / Nanite usage, which -game cannot add: "missing usage flag ... Default Material will be used in game"
// (user play.log 11:19:26 + 11:21:45) = grey cases. Such slots get a dynamic instance of the project copy of that base material
// (the one LEAD's usage_fix.py gave the 9x19 case on 11-26) with the case's own parameter values.
static TAutoConsoleVariable<int32> CVarBrassPrewarm(TEXT("br.fx.BrassPrewarm"), 1, TEXT("W12 DEST: 1 = every gun's brass ISM (and its usage-safe material) is made at world start, not at the first shot (which recreated the level trees' render state: a 190 ms distance-field frame); 0 = old."));
static TAutoConsoleVariable<int32> CVarBrassDistanceField(TEXT("br.fx.BrassDistanceField"), 0, TEXT("W12 DEST: 1 = spent casings are distance-field objects (old; their first use re-ran the DF object buffers), 0 = excluded like every other FX instance."));
static TAutoConsoleVariable<int32> CVarBrassMatFix(TEXT("br.fx.BrassMatFix"), 1, TEXT("W12 SWEEP: 1 (default) = case material slots without instanced / Nanite usage are drawn with a usage-safe copy of their base material; 0 = old (engine default material)."));
static TAutoConsoleVariable<int32> CVarBrassRecheck(TEXT("br.fx.BrassRecheck"), 1, TEXT("W11 FLOAT: 1 (default) = resting brass falls again when its support goes; 0 = old behaviour (rests forever)."));

namespace
{
const TCHAR* GKindMat[] = {TEXT("MI_FX_FlashSide"), TEXT("MI_FX_FlashFront"), TEXT("MI_FX_FlashStar"), TEXT("MI_FX_Burst"), TEXT("MI_FX_Brake"),
                           TEXT("MI_FX_Tongue"), TEXT("MI_FX_Spark"), TEXT("MI_FX_Smoke"), TEXT("MI_FX_Dust"), TEXT("MI_FX_Chunk"), TEXT("MI_FX_Trail"), TEXT("MI_FX_Spark"),
                           TEXT("MI_FX_Smoke"), TEXT("MI_FX_Smoke")};   // KPuff / KHaze: fallbacks (EnsureHost loads /Game/BRDestruction/VFX first)
static_assert(UE_ARRAY_COUNT(GKindMat) == UBRFxSubsystem::KNum, "one material per particle kind");
bool IsFlipbookKind(uint8 K) { return K == UBRFxSubsystem::KSmoke || K == UBRFxSubsystem::KDust || K == UBRFxSubsystem::KPuff || K == UBRFxSubsystem::KHaze; }
constexpr int32 GMaxParts = 5000;
constexpr int32 GMaxBrass = 80;
constexpr int32 GMaxDecals = 192;
constexpr float GFlashLife = 0.034f;   // fx.gd: the shot frame + one decaying secondary frame
const FLinearColor GSoil(0.60f, 0.52f, 0.42f);

FLinearColor FxLighten(const FLinearColor& C, float K) { return C + (FLinearColor::White - C) * K; }
FLinearColor FxDarken(const FLinearColor& C, float K) { return C * (1.0f - K); }
float EnergyK(float E) { return FMath::Clamp(FMath::Pow(FMath::Max(E, 1.0f) / 2600.0f, 1.0f / 3.0f), 0.55f, 1.9f); }
float FxVisScale(float D) { return FMath::Clamp(1.0f + (D - 300.0f) / 5600.0f, 1.0f, 1.3f); }

// FXTEST: destruction sounds live in /Game/BRDestruction/Audio/SW_<prefix>_<n> (random variant, no immediate repeat)
USoundBase* LoadDestVariant(const FString& Prefix)
{
	static TMap<FString, TArray<TWeakObjectPtr<USoundBase>>> Cache;
	static TMap<FString, int32> Last;
	TArray<TWeakObjectPtr<USoundBase>>* Found = Cache.Find(Prefix);
	if (Found)
	{
		for (const TWeakObjectPtr<USoundBase>& W : *Found)
		{
			if (!W.IsValid())
			{
				Found = nullptr;   // unloaded (GC): rebuild
				break;
			}
		}
	}
	if (!Found)
	{
		TArray<TWeakObjectPtr<USoundBase>> List;
		for (int32 I = 1; I <= 8; ++I)
		{
			const FString N = FString::Printf(TEXT("SW_%s_%d"), *Prefix, I);
			// W2 VFX: variants are numbered 1..n: stop at the first missing one (looking up a package that does not exist forces a
			// FlushAsyncLoading: the first wood hit cost 26 ms in -game while level streaming was in flight)
			USoundBase* S = FindObject<USoundBase>(nullptr, *FString::Printf(TEXT("/Game/BRDestruction/Audio/%s.%s"), *N, *N));
			if (!S)
			{
				S = BRPerfLoad::LoadIfExists<USoundBase>(FString::Printf(TEXT("/Game/BRDestruction/Audio/%s.%s"), *N, *N));   // W11 STUTTER
			}
			if (!S)
			{
				break;
			}
			List.Add(S);
		}
		Found = &Cache.Add(Prefix, List);
	}
	if (Found->Num() == 0)
	{
		return nullptr;
	}
	int32& L = Last.FindOrAdd(Prefix, -1);
	int32 I = FMath::RandRange(0, Found->Num() - 1);
	if (Found->Num() > 1 && I == L)
	{
		I = (I + 1) % Found->Num();
	}
	L = I;
	return (*Found)[I].Get();
}
}

// ─── host / rendering ───────────────────────────────────────────────────────────────────────────────────────────────
bool UBRFxSubsystem::EnsureHost()
{
	if (Host && IsValid(Host))
	{
		return true;
	}
	if (bHostFailed)
	{
		return false;
	}
	UWorld* W = GetWorld();
	if (!W)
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
	USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("FxRoot"));
	Root->SetMobility(EComponentMobility::Movable);
	Host->SetRootComponent(Root);
	Root->RegisterComponent();
	Ism.Reset();
	for (int32 K = 0; K < KNum; ++K)
	{
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Host, FName(*FString::Printf(TEXT("FxIsm_%d_%s"), K, GKindMat[K])));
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
		C->TranslucencySortPriority = IsFlipbookKind(K) ? 0 : 2;
		UMaterialInterface* M = nullptr;
		if (K == KPuff || K == KHaze)
		{
			const TCHAR* N = K == KPuff ? TEXT("MI_BRV_Puff") : TEXT("MI_BRV_Haze");
			M = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/BRDestruction/VFX/%s.%s"), N, N), nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (!M)
		{
			M = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/BRWeapons/FX/%s.%s"), GKindMat[K], GKindMat[K]), nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (M)
		{
			C->SetMaterial(0, M);
		}
		else
		{
			UE_LOG(LogBRFx, Warning, TEXT("FX material %s missing"), GKindMat[K]);
		}
		C->RegisterComponent();
		Ism.Add(C);
	}
	MuzzleLight = NewObject<UPointLightComponent>(Host, TEXT("FxMuzzleLight"));
	MuzzleLight->SetupAttachment(Root);
	MuzzleLight->SetIntensityUnits(ELightUnits::Candelas);
	MuzzleLight->SetIntensity(0.0f);
	MuzzleLight->SetLightColor(FLinearColor(1.0f, 0.66f, 0.36f));
	MuzzleLight->SetSourceRadius(3.0f);
	MuzzleLight->SetCastShadows(false);
	MuzzleLight->SetVisibility(false);
	MuzzleLight->RegisterComponent();
	ImpactLight = NewObject<UPointLightComponent>(Host, TEXT("FxImpactLight"));
	ImpactLight->SetupAttachment(Root);
	ImpactLight->SetIntensityUnits(ELightUnits::Candelas);
	ImpactLight->SetIntensity(0.0f);
	ImpactLight->SetLightColor(FLinearColor(1.0f, 0.9f, 0.75f));
	ImpactLight->SetCastShadows(false);
	ImpactLight->SetVisibility(false);
	ImpactLight->RegisterComponent();
	return true;
}

void UBRFxSubsystem::Deinitialize()
{
	ClearDebris();   // joins the debris worker
	if (Host && IsValid(Host))
	{
		Host->Destroy();
	}
	Host = nullptr;
	Super::Deinitialize();
}

void UBRFxSubsystem::ClearAll()
{
	Parts.Reset();
	Streams.Reset();
	Contacts.Reset();
	Brass.Reset();
	for (UDecalComponent* D : Decals)
	{
		if (D)
		{
			D->DestroyComponent();
		}
	}
	Decals.Reset();
	ClearDebris();
	Render();
}

FVector UBRFxSubsystem::WindAt(const FVector& P) const
{
	if (const UWorld* W = GetWorld())
	{
		if (const UBRShotSubsystem* S = W->GetSubsystem<UBRShotSubsystem>())
		{
			return S->WindAt(P, S->GetSimTime());
		}
	}
	return FVector::ZeroVector;
}

float UBRFxSubsystem::GroundBelow(const FVector& P, float MaxDropCm, EBRSurface* OutSurface) const
{
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFxGround), true);
	Q.bReturnFaceIndex = true;
	if (const UWorld* W = GetWorld())
	{
		if (const APlayerController* Pc = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(Pc->GetPawn());
		}
		if (W->LineTraceSingleByChannel(Hit, P + FVector(0, 0, 5.0), P - FVector(0, 0, MaxDropCm), ECC_Visibility, Q))
		{
			if (OutSurface)
			{
				*OutSurface = ClassifyHit(Hit);
			}
			return Hit.ImpactPoint.Z;
		}
	}
	return -1e9f;
}

FVector UBRFxSubsystem::ListenerPos() const
{
	if (const UWorld* W = GetWorld())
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

void UBRFxSubsystem::AddFlashQuad(uint8 Kind, const FVector& Pos, const FVector& Axis, float LenCm, float WidCm, float Pivot, const FLinearColor& C, float Alpha,
                                  float Cell, float Life)
{
	FPart P;
	P.Kind = Kind;
	P.P = Pos;
	P.Axis = Axis.GetSafeNormal();
	P.AxisLen = LenCm;
	P.Size0 = P.Size1 = WidCm;
	P.Pivot = Pivot;
	P.C0 = P.C1 = C;
	P.Alpha = Alpha;
	P.FadeIn = 0.0f;
	P.FadePow = 0.6f;
	P.Cell = Cell;
	P.Rot = Rng.FRandRange(0.0f, 2.0f * PI);
	P.Life = DebugHoldFlash > 0.0f ? DebugHoldFlash : Life;
	P.bFlash = true;
	Parts.Add(P);
}

void UBRFxSubsystem::Emit(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& RightIn)
{
	const FVector Z = Dir.GetSafeNormal();
	FVector X = (RightIn - Z * FVector::DotProduct(RightIn, Z)).GetSafeNormal();
	if (X.IsNearlyZero())
	{
		X = FVector::CrossProduct(FVector::UpVector, Z).GetSafeNormal();
		if (X.IsNearlyZero())
		{
			X = FVector::RightVector;
		}
	}
	const FVector Y = FVector::CrossProduct(Z, X);
	for (int32 I = 0; I < E.Count && Parts.Num() < GMaxParts; ++I)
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
			const FVector Ax = E.DirMode == 1 ? (Rng.FRand() < 0.5f ? X : -X) : Z;
			const FVector B1 = E.DirMode == 1 ? Y : X;
			const FVector B2 = E.DirMode == 1 ? Z : Y;
			const float C = FMath::Lerp(1.0f, FMath::Cos(E.Spread), Rng.FRand());
			const float S = FMath::Sqrt(FMath::Max(0.0f, 1.0f - C * C));
			D = Ax * C + (B1 * FMath::Cos(Phi) + B2 * FMath::Sin(Phi)) * S;
		}
		D = (D + X * E.Lift.X + Y * E.Lift.Y + Z * E.Lift.Z).GetSafeNormal();
		const float Sp = FMath::Lerp(E.SpeedMin, E.SpeedMax, FMath::Pow(Rng.FRand(), E.SpeedPow)) * 100.0f;
		FPart P;
		P.Kind = E.Kind;
		P.P = Origin + FMath::VRand() * E.PosJitter * 100.0f * Rng.FRand();
		P.V = D * Sp;
		P.Life = E.Life * (1.0f + E.LifeRand * (Rng.FRand() * 2.0f - 1.0f) * 0.5f);
		const float Sr = 1.0f + E.SizeRand * (Rng.FRand() * 2.0f - 1.0f);
		P.Size0 = E.Size0 * 100.0f * Sr;
		P.Size1 = E.Size1 * 100.0f * Sr;
		P.SizePow = E.SizePow;
		P.Rot = E.Kind == KDust ? 0.0f : Rng.FRandRange(0.0f, 2.0f * PI);
		P.RotV = E.Kind == KDust ? 0.0f : Rng.FRandRange(-1.0f, 1.0f) * E.Spin * 2.0f;
		P.Drag = E.Drag;
		P.DragLate = E.DragLate;
		P.Buoy = E.Buoy;
		P.Grav = E.Grav;
		P.Wind = E.Wind;
		P.C0 = E.C0;
		P.C1 = E.C1;
		P.Alpha = E.Alpha;
		P.FadeIn = E.FadeIn;
		P.FadePow = E.FadePow;
		P.Frame0 = E.Frame0;
		P.FramePow = E.FramePow;
		P.Stretch = E.Stretch;
		P.GroundZ = E.GroundZ;
		P.Bounce = E.Bounce;
		if (E.ColorRand > 0.0f)
		{
			const float Cr = 1.0f + E.ColorRand * (Rng.FRand() * 2.0f - 1.0f);
			P.C0 = FLinearColor(P.C0.R * Cr, P.C0.G * Cr, P.C0.B * Cr, P.C0.A);
			P.C1 = FLinearColor(P.C1.R * Cr, P.C1.G * Cr, P.C1.B * Cr, P.C1.A);
		}
		if (E.StickLen > 0.0f)
		{
			// a tumbling stick (splinter, sliver): axial quad of fixed length, random orientation, spins about a perpendicular axis
			P.AxisLen = E.StickLen * 100.0f * FMath::Max(0.3f, Sr * Rng.FRandRange(0.6f, 1.4f));
			P.Axis = FMath::VRand();
			P.SpinAxis = FVector::CrossProduct(P.Axis, FMath::VRand()).GetSafeNormal();
			P.StickSpin = E.StickSpin * Rng.FRandRange(0.4f, 1.3f) * (Rng.FRand() < 0.5f ? -1.0f : 1.0f);
			P.Pivot = 0.5f;
		}
		if (E.Flutter > 0.0f)
		{
			P.Flutter = E.Flutter * Rng.FRandRange(0.6f, 1.4f);
			const float A = Rng.FRandRange(0.0f, 2.0f * PI);
			P.FlutterDir = FVector(FMath::Cos(A), FMath::Sin(A), 0.0f);
			P.Rot = Rng.FRandRange(0.0f, 2.0f * PI);
		}
		P.Twinkle = E.Twinkle;
		Parts.Add(P);
	}
}

void UBRFxSubsystem::UpdateParticles(float Dt)
{
	for (int32 I = Parts.Num() - 1; I >= 0; --I)
	{
		FPart& P = Parts[I];
		P.Age += Dt;
		if (P.bFlash)
		{
			// the shot frame + one decaying secondary frame, whatever the frame rate (fx.gd FLASH_MIN_S)
			P.Frames++;
			if (P.Frames > 2 && P.Age >= P.Life)
			{
				Parts.RemoveAtSwap(I, EAllowShrinking::No);
			}
			continue;
		}
		if (P.Age >= P.Life)
		{
			Parts.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		const float X = P.Age / P.Life;
		const float D = P.DragLate >= 0.0f ? FMath::Lerp(P.Drag, P.DragLate, FMath::SmoothStep(0.0f, 0.5f, X)) : P.Drag;
		P.V = P.Wind + (P.V - P.Wind) * FMath::Exp(-D * Dt);
		P.V.Z += (P.Buoy - P.Grav) * 100.0f * Dt;
		if (P.Flutter > 0.0f && !P.bLanded)
		{
			// flakes / paper: side-to-side sway while they sink (phase from the random rotation)
			const float Ph = P.Age * (5.0f + 3.0f * FMath::Frac(P.Rot)) + P.Rot * 3.0f;
			P.V += P.FlutterDir * (FMath::Sin(Ph) * P.Flutter * 100.0f * Dt);
		}
		P.P += P.V * Dt;
		P.Rot += P.RotV * Dt;
		if (P.StickSpin != 0.0f && !P.bLanded)
		{
			P.Axis = FQuat(P.SpinAxis, P.StickSpin * Dt).RotateVector(P.Axis);
		}
		const float Sz = FMath::Lerp(P.Size0, P.Size1, FMath::Pow(X, P.SizePow));
		const float Floor = P.GroundZ + (P.Stretch > 0.0f || P.AxisLen > 0.0f ? 0.4f : Sz * 0.25f);
		if (P.P.Z < Floor)
		{
			P.P.Z = Floor;
			P.V.Z = P.V.Z < 0.0f ? -P.V.Z * P.Bounce : P.V.Z * 0.2f;
			P.V.X *= 0.6f;
			P.V.Y *= 0.6f;
			if (!P.bLanded && P.V.Z < 40.0f && (P.AxisLen > 0.0f || P.Flutter > 0.0f || P.Bounce > 0.0f))
			{
				// settled: sticks lie flat, flakes stop swaying
				P.bLanded = true;
				P.V = FVector(P.V.X * 0.3f, P.V.Y * 0.3f, 0.0f);
				if (P.AxisLen > 0.0f)
				{
					const FVector H(P.Axis.X, P.Axis.Y, 0.0f);
					P.Axis = H.IsNearlyZero() ? FVector::ForwardVector : H.GetSafeNormal();
				}
			}
		}
	}
}

void UBRFxSubsystem::Render()
{
	if (!EnsureHost())
	{
		return;
	}
	const double RenderT0 = FPlatformTime::Seconds();
	TArray<FTransform> Xf[KNum];
	TArray<float> Cd[KNum];
	for (const FPart& P : Parts)
	{
		const float X = FMath::Clamp(P.Age / FMath::Max(1e-4f, P.Life), 0.0f, 1.0f);
		float Size = FMath::Lerp(P.Size0, P.Size1, FMath::Pow(X, P.SizePow));
		float A = P.Alpha * (P.FadeIn > 0.0f ? FMath::Min(1.0f, X / P.FadeIn) : 1.0f) * FMath::Pow(1.0f - X, P.FadePow);
		if (P.bFlash)
		{
			// secondary frame: the flash decays to ~45 % on the frame after the shot (fx.gd _flash_second_frame)
			A = P.Alpha * (DebugHoldFlash > 0.0f ? 1.0f : (P.Frames <= 1 ? 1.0f : 0.45f));
		}
		if (P.Twinkle > 0.0f)
		{
			// glints: a facet catches the light now and then (sharp peaks of a per-particle oscillation)
			const float G = 0.12f + 2.4f * FMath::Pow(FMath::Max(0.0f, FMath::Sin(P.Age * (14.0f + 10.0f * FMath::Frac(P.Rot)) + P.Rot * 5.0f)), 10.0f);
			A *= FMath::Lerp(1.0f, G, P.Twinkle);
		}
		const FLinearColor C = FMath::Lerp(P.C0, P.C1, X);
		float Len = 0.0f;
		FVector Axis = P.Axis;
		float Pivot = P.Pivot;
		if (P.AxisLen > 0.0f)
		{
			Len = P.AxisLen;
		}
		else if (P.Stretch > 0.0f)
		{
			const float Sp = P.V.Size();
			// W2 VFX: dust puffs are streaks only while the jet is fast (then round billboards: a slow axial puff smears its flipbook)
			if (Sp > 1.0f && (!IsFlipbookKind(P.Kind) || Sp * P.Stretch > Size * 1.2f))
			{
				Len = FMath::Max(Size, Sp * P.Stretch);
				Axis = P.V / Sp;
				Pivot = IsFlipbookKind(P.Kind) ? 0.55f : 1.0f;   // the head leads, the streak trails (dust jets: centred)
			}
		}
		const float Frame = IsFlipbookKind(P.Kind) ? FMath::Clamp(P.Frame0 + (1.0f - P.Frame0) * FMath::Pow(X, P.FramePow), 0.0f, 0.999f) : P.Cell;
		const float S = FMath::Max(Size, Len) / 100.0f;
		const FQuat Q = Len > 0.0f ? FRotationMatrix::MakeFromX(Axis).ToQuat() : FQuat::Identity;
		// dust columns stand on the ground: the flipbook cell's bottom edge sits at the particle position
		const FVector Pos = P.Kind == KDust ? P.P + FVector(0.0, 0.0, Size * 0.47f) : P.P;
		Xf[P.Kind].Add(FTransform(Q, Pos, FVector(FMath::Max(S, 0.001f))));
		TArray<float>& D = Cd[P.Kind];
		D.Add(Size);
		D.Add(Len > 0.0f ? Pivot : P.Rot);
		D.Add(C.R);
		D.Add(C.G);
		D.Add(C.B);
		D.Add(A);
		D.Add(Frame);
		D.Add(Len);
	}
	// W2 VFX: grow-only instance pools with delta updates (the old path cleared / re-added instances whenever the count
	// changed and called MarkRenderStateDirty every frame = a full scene-proxy rebuild of every FX ISM per frame).
	// Unused instances get a 1e-3 scale + zero size / alpha in their custom data (the WPO quad collapses, alpha 0).
	IsmUsed.SetNumZeroed(Ism.Num());
	bool bAnyBig = false;
	for (int32 K = 0; K < KNum && K < Ism.Num(); ++K)
	{
		UInstancedStaticMeshComponent* C = Ism[K];
		if (!C)
		{
			continue;
		}
		const int32 N = Xf[K].Num();
		int32 Have = C->GetInstanceCount();
		const int32 Prev = FMath::Min(IsmUsed[K], Have);
		if (N == 0 && Prev == 0)
		{
			continue;
		}
		bAnyBig |= Have > 256;
		if (Have > 256 && N < Have / 4 && IsmShrinkT > 3.0f)
		{
			// a big burst is over: give the pool back
			C->ClearInstances();
			Have = 0;
		}
		if (N > Have)
		{
			TArray<FTransform> Add;
			Add.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1e-3)), FMath::Max(N - Have, FMath::Min(64, N)));
			C->AddInstances(Add, false, false, false);
			Have = C->GetInstanceCount();
		}
		const int32 Upd = FMath::Min(FMath::Max(N, Prev), Have);
		for (int32 I = N; I < Upd; ++I)
		{
			const FVector Keep = C->PerInstanceSMData.IsValidIndex(I) ? FVector(C->PerInstanceSMData[I].Transform.GetOrigin()) : FVector::ZeroVector;
			Xf[K].Add(FTransform(FQuat::Identity, Keep, FVector(1e-3)));
			Cd[K].AddZeroed(8);
		}
		if (Upd > 0)
		{
			C->BatchUpdateInstancesTransforms(0, TArrayView<const FTransform>(Xf[K].GetData(), Upd), false, false, true);
			C->SetCustomData(0, Upd - 1, TConstArrayView<float>(Cd[K].GetData(), Upd * 8), false);
		}
		IsmUsed[K] = N;
	}
	IsmShrinkT = bAnyBig ? IsmShrinkT : 0.0f;
	SpriteMs = static_cast<float>((FPlatformTime::Seconds() - RenderT0) * 1000.0);
	// brass
	TArray<TArray<FTransform>> Bx;
	Bx.SetNum(BrassIsm.Num());
	for (const FBrass& B : Brass)
	{
		if (Bx.IsValidIndex(B.Mesh))
		{
			const float S = FMath::Lerp(B.Scale0, 1.0f, FMath::Clamp(B.Age / 0.15f, 0.0f, 1.0f));
			Bx[B.Mesh].Add(FTransform(B.Q, B.P, FVector(S)));
		}
	}
	for (int32 M = 0; M < BrassIsm.Num(); ++M)
	{
		UInstancedStaticMeshComponent* C = BrassIsm[M];
		if (!C)
		{
			continue;
		}
		if (C->GetInstanceCount() != Bx[M].Num())
		{
			C->ClearInstances();
			if (Bx[M].Num() > 0)
			{
				C->AddInstances(Bx[M], false, true, false);
			}
		}
		else if (Bx[M].Num() > 0)
		{
			C->BatchUpdateInstancesTransforms(0, Bx[M], true, false, true);
		}
	}
}

void UBRFxSubsystem::StepForTest(float Seconds, float Dt)
{
	for (float T = 0.0f; T < Seconds; T += Dt)
	{
		UpdateParticles(Dt);
		UpdateBrass(Dt);
		TickDebris(Dt);   // W2 VFX: joins + relaunches the debris worker each step
		TickFog(Dt);
	}
	Render();
}

void UBRFxSubsystem::Tick(float DeltaTime)
{
	const float Dt = FMath::Min(DeltaTime, 0.05f);
	BrassSoundsThisFrame = 0;
	UpdateEars(Dt);
	// W2 VFX: mesh debris (worker thread, joined + pushed here) and volumetric-fog haze blobs
	TickDebris(Dt);
	TickFog(Dt);
	IsmShrinkT += Dt;
	if (Parts.Num() == 0 && Brass.Num() == 0 && Streams.Num() == 0 && LightT < 0.0f && ImpactLightT < 0.0f)
	{
		return;
	}
	UpdateStreams(Dt);
	UpdateParticles(Dt);
	UpdateBrass(Dt);
	if (MuzzleLight && LightT >= 0.0f)
	{
		LightT += Dt;
		const float Hold = DebugHoldFlash > 0.0f ? DebugHoldFlash : 0.05f;
		if (LightT > Hold && LightFrames >= 2)
		{
			LightT = -1.0f;
			MuzzleLight->SetVisibility(false);
		}
		else
		{
			// two-frame flicker: full on the shot frame, then a ragged decay
			LightFrames++;
			const float K = DebugHoldFlash > 0.0f ? 1.0f : (LightFrames <= 1 ? 1.0f : 0.4f * FMath::FRandRange(0.6f, 1.2f));
			MuzzleLight->SetIntensity(LightPeak * K);
		}
	}
	if (ImpactLight && ImpactLightT >= 0.0f)
	{
		ImpactLightT += Dt;
		if (ImpactLightT > 0.06f)
		{
			ImpactLightT = -1.0f;
			ImpactLight->SetVisibility(false);
		}
	}
	Render();
}

// ─── muzzle ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRFxSubsystem::Muzzle(const FBRGunDef& G, const FVector& Vis, const FVector& FwdIn, const FVector& RightIn, float Scale, const FVector& TruePos, bool bOwner)
{
	if (!EnsureHost())
	{
		return;
	}
	const FVector Fwd = FwdIn.GetSafeNormal();
	const FVector Right = (RightIn - Fwd * FVector::DotProduct(RightIn, Fwd)).GetSafeNormal();
	const FVector Up = FVector::CrossProduct(Fwd, Right);
	const UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	const double Since = Now - LastShotTime;
	const bool bFirst = Since > 5.0;      // cold bore: bigger fireball (fx.gd FIRST_ROUND_GAIN)
	const bool bRapid = Since < 0.5;
	RapidN = bRapid ? RapidN + 1 : 0;
	LastShotTime = Now;
	const float Gain = bFirst ? 1.35f : 1.0f;
	const float S = Scale * 100.0f;        // m -> cm at the first-person depth scale
	const bool bBrake = G.MuzzleDevice == "brake";
	const bool bA2 = G.MuzzleDevice == "a2";
	// view weighting: from behind the gun the front star dominates, from the side the flame
	FVector CamFwd = Fwd;
	if (W)
	{
		if (const APlayerController* Pc = W->GetFirstPlayerController())
		{
			if (Pc->PlayerCameraManager)
			{
				CamFwd = Pc->PlayerCameraManager->GetCameraRotation().Vector();
			}
		}
	}
	const float Front = FMath::Abs(FVector::DotProduct(CamFwd, Fwd));
	const FLinearColor Hot(1.0f, 0.74f, 0.44f);
	const float Fi = 5.0f * Gain;
	const float FwdScale = bBrake ? 0.45f : 1.0f;
	const float Len = G.FlashLenM * S * Rng.FRandRange(0.85f, 1.25f) * Gain * FwdScale;
	AddFlashQuad(KFlashSide, Vis, Fwd, Len * 1.6f, G.FlashWidM * S * 1.5f, 0.0f, Hot * Fi, 1.0f - 0.55f * Front, (float)Rng.RandRange(0, 3), GFlashLife);
	AddFlashQuad(KFlashFront, Vis + Fwd * Len * 0.15f, Fwd, 0.0f, G.StarM * S * 2.6f * Gain, 0.5f, Hot * Fi, 0.35f + 0.65f * Front, (float)Rng.RandRange(0, 3), GFlashLife);
	AddFlashQuad(KFlashStar, Vis + Fwd * Len * 0.1f, Fwd, 0.0f, G.StarM * S * 3.2f * Gain, 0.5f, Hot * Fi * 0.8f, 0.25f + 0.75f * Front, (float)Rng.RandRange(0, 3), GFlashLife);
	AddFlashQuad(KBurst, Vis + Fwd * Len * 0.3f, Fwd, 0.0f, G.BurstM * S * 1.6f * Gain, 0.5f, FLinearColor(1.0f, 0.6f, 0.3f) * Fi * 0.35f, 1.0f, (float)Rng.RandRange(0, 3), GFlashLife);
	AddFlashQuad(KPowder, Vis, Fwd, 0.0f, G.StarM * S * 0.7f, 0.5f, FLinearColor(1.0f, 0.95f, 0.85f) * Fi * 3.0f, 1.0f, 0.0f, GFlashLife * 0.6f);   // white-hot core
	if (bA2)
	{
		// A2 birdcage: five slots, bottom closed (angles from gun-right, counter-clockwise)
		const float Slots[] = {90.0f, 30.0f, 150.0f, -30.0f, 210.0f};
		for (float A : Slots)
		{
			const float R = FMath::DegreesToRadians(A);
			const FVector D = (Right * FMath::Cos(R) + Up * FMath::Sin(R) + Fwd * 0.35f).GetSafeNormal();
			AddFlashQuad(KTongue, Vis - Fwd * 1.0f * Scale, D, 4.5f * S / 100.0f * Rng.FRandRange(0.7f, 1.2f) * 100.0f / 100.0f * 1.0f, 2.2f * Scale, 0.0f, Hot * Fi * 0.8f,
			             0.8f, (float)Rng.RandRange(0, 3), GFlashLife);
		}
	}
	if (bBrake)
	{
		for (float Side : {1.0f, -1.0f})
		{
			const FVector D = (Right * Side - Fwd * 0.25f + Up * 0.05f).GetSafeNormal();
			const float Bl = 0.32f * S * Rng.FRandRange(0.85f, 1.2f) * Gain;
			AddFlashQuad(KBrake, Vis - Fwd * 3.0f * Scale, D, Bl, 0.24f * S, 0.0f, Hot * Fi * 1.1f, 1.0f, (float)Rng.RandRange(0, 3), GFlashLife);
		}
	}
	// hot powder grains
	{
		FEmit E;
		E.Kind = KPowder;   // round 3: own ISM, hidden from the scope capture (a grain 40 cm from the eye is a slash across a 2-degree view)
		E.Count = FMath::RoundToInt(G.Sparks * Rng.FRandRange(0.6f, 1.2f));
		E.Life = 0.2f;
		E.LifeRand = 0.6f;
		E.DirMode = bBrake ? 1 : 0;
		E.Spread = bBrake ? 0.45f : 0.28f;
		E.Lift = bBrake ? FVector(0.0f, 0.0f, -0.4f) : FVector::ZeroVector;
		// born a few tens of cm from the eye (first-person muzzle): short streaks, or they slash across the whole screen
		E.SpeedMin = 10.0f; E.SpeedMax = 34.0f; E.SpeedPow = 1.4f;
		E.Size0 = 0.0025f; E.Size1 = 0.0015f; E.SizeRand = 0.5f;
		E.Drag = 3.5f; E.Grav = 3.0f; E.Stretch = 0.0035f; E.PosJitter = 0.005f;
		E.C0 = FLinearColor(1.0f, 0.78f, 0.45f) * 3.5f; E.C1 = FLinearColor(1.0f, 0.38f, 0.08f) * 2.5f;
		E.FadeIn = 0.0f; E.FadePow = 1.0f;
		Emit(E, Vis, Fwd, Right);
	}
	const FVector WindV = WindAt(TruePos);
	EBRSurface GroundS = EBRSurface::Dirt;
	const float Gz = GroundBelow(TruePos, 300.0f, &GroundS);
	const float GzC = Gz > -1e8f ? FMath::Min(Gz, TruePos.Z - 2.0f) : -1e9f;
	// forward gas jet that stalls within ~1 m, then hangs and drifts
	{
		FEmit E;
		E.Kind = KSmoke;
		E.Count = FMath::RoundToInt(G.GasN * (bRapid ? 0.6f : 1.0f));
		E.Life = G.GasLifeS; E.LifeRand = 0.45f;
		E.Spread = 0.3f;
		E.SpeedMin = G.GasSpeed * 0.2f * FwdScale; E.SpeedMax = G.GasSpeed * FwdScale; E.SpeedPow = 1.3f;
		E.Size0 = G.GasSizeM * 0.1f; E.Size1 = G.GasSizeM * (bBrake ? 0.8f : 1.0f); E.SizePow = 0.4f; E.SizeRand = 0.35f;
		E.Spin = 0.6f; E.Drag = 9.0f; E.DragLate = 2.0f; E.Buoy = 0.12f; E.PosJitter = 0.01f;
		E.GroundZ = GzC; E.Wind = WindV;
		E.C0 = E.C1 = FLinearColor(0.86f, 0.85f, 0.83f);
		E.Alpha = G.GasOpacity * 1.6f; E.FadeIn = 0.02f; E.FadePow = 1.5f; E.Frame0 = 0.2f; E.FramePow = 0.55f;
		Emit(E, Vis + Fwd * 2.0f, Fwd, Right);
	}
	if (G.GasN >= 9 && RapidN % 3 == 0)
	{
		FEmit E;
		E.Kind = KSmoke;
		E.Count = bBrake ? 6 : (G.GasN >= 10 ? 4 : 3);
		E.Life = G.GasLifeS * 2.6f; E.LifeRand = 0.3f;
		E.Spread = 0.5f;
		E.SpeedMin = 0.5f; E.SpeedMax = G.GasSpeed * 0.15f * FwdScale + 0.6f;
		E.Size0 = G.GasSizeM * 0.5f; E.Size1 = G.GasSizeM * 2.4f; E.SizePow = 0.6f; E.SizeRand = 0.3f;
		E.Spin = 0.25f; E.Drag = 4.0f; E.DragLate = 1.2f; E.Buoy = 0.06f; E.PosJitter = G.GasSizeM * 0.2f;
		E.GroundZ = GzC; E.Wind = WindV;
		E.C0 = E.C1 = FLinearColor(0.88f, 0.88f, 0.87f);
		E.Alpha = G.GasOpacity * 0.6f; E.FadeIn = 0.08f; E.FadePow = 1.2f; E.Frame0 = 0.3f; E.FramePow = 1.0f;
		Emit(E, Vis + Fwd * G.GasSizeM * 60.0f, Fwd, Right);
	}
	if (bBrake && G.BrakeSideGas > 0)
	{
		// brake side blast: fast lateral jets angled rearward, then a broad hanging cloud either side
		FEmit E;
		E.Kind = KSmoke;
		E.Count = G.BrakeSideGas;
		E.Life = G.GasLifeS * 1.1f; E.LifeRand = 0.5f;
		E.DirMode = 1; E.Spread = 0.3f; E.Lift = FVector(0.0f, 0.1f, -0.5f);
		E.SpeedMin = G.GasSpeed * 0.5f; E.SpeedMax = G.GasSpeed * 1.6f; E.SpeedPow = 1.2f;
		E.Size0 = G.GasSizeM * 0.25f; E.Size1 = G.GasSizeM * 1.3f; E.SizePow = 0.35f;
		E.Spin = 0.5f; E.Drag = 8.0f; E.DragLate = 1.6f; E.Buoy = 0.1f; E.PosJitter = 0.02f;
		E.GroundZ = GzC; E.Wind = WindV;
		E.C0 = E.C1 = FLinearColor(0.85f, 0.84f, 0.82f);
		E.Alpha = G.GasOpacity * 1.5f; E.FadeIn = 0.015f; E.FadePow = 1.4f; E.Frame0 = 0.25f; E.FramePow = 0.5f;
		Emit(E, Vis - Fwd * 3.0f * Scale, Fwd, Right);
	}
	if (bBrake && G.BrakeDust > 0.0f && Gz > -1e8f)
	{
		// the brake blast slams the ground: lateral dust sheets, a low radial skirt, flung grit
		const float H = (TruePos.Z - Gz) / 100.0f;
		const float K = FMath::Clamp((G.BrakeDust * 1.1f - H) / (G.BrakeDust * 0.9f), 0.0f, 1.0f) * G.BrakeDust;
		if (K > 0.05f)
		{
			FVector Fh = FVector(Fwd.X, Fwd.Y, 0.0f).GetSafeNormal();
			const FVector Rh = FVector(Right.X, Right.Y, 0.0f).GetSafeNormal();
			const FVector Centre(TruePos.X + Fh.X * 5.0f, TruePos.Y + Fh.Y * 5.0f, Gz);
			const FLinearColor Soil = GroundS == EBRSurface::Concrete ? FLinearColor(0.86f, 0.85f, 0.82f) : FxLighten(GSoil, 0.12f);
			const float Kc = FMath::Min(K, 1.0f);
			FEmit E;
			E.Kind = KSmoke;
			E.Count = FMath::RoundToInt(10 + 22 * Kc);
			E.Life = 4.0f + 2.0f * Kc; E.LifeRand = 0.5f;
			E.DirMode = 1; E.Spread = 0.55f; E.Lift = FVector(0.0f, 0.0f, 0.45f);
			E.SpeedMin = 1.5f * K; E.SpeedMax = 8.0f * K; E.SpeedPow = 1.4f;
			E.Size0 = 0.1f; E.Size1 = 0.5f + 0.55f * Kc; E.SizePow = 0.45f;
			E.Spin = 0.35f; E.Drag = 3.2f; E.DragLate = 1.0f; E.Buoy = 0.22f; E.PosJitter = 0.1f;
			E.GroundZ = Gz; E.Wind = WindV;
			E.C0 = E.C1 = Soil; E.Alpha = 0.26f * FMath::Min(1.0f, K + 0.3f); E.FadeIn = 0.03f; E.FadePow = 1.2f; E.Frame0 = 0.1f;
			Emit(E, Centre, FVector::UpVector, Rh);
			FEmit R = E;
			R.Count = FMath::RoundToInt(8 + 18 * Kc);
			R.Life = 2.2f + 1.2f * Kc; R.DirMode = 2; R.Spread = 0.12f; R.ElevMin = 0.02f; R.Lift = FVector::ZeroVector;
			R.SpeedMin = 3.0f * K; R.SpeedMax = 9.0f * K; R.SpeedPow = 0.8f;
			R.Size0 = 0.08f; R.Size1 = 0.3f + 0.3f * Kc; R.Drag = 5.0f; R.DragLate = 1.5f; R.Buoy = 0.08f;
			R.Alpha = 0.18f * FMath::Min(1.0f, K + 0.3f);
			Emit(R, Centre, FVector::UpVector, Rh);
			FEmit Sp;
			Sp.Kind = KChunk;
			Sp.Count = FMath::RoundToInt(10 + 20 * Kc);
			Sp.Life = 0.9f; Sp.DirMode = 1; Sp.Spread = 0.6f; Sp.Lift = FVector(0.0f, 0.0f, 0.8f);
			Sp.SpeedMin = 1.5f * K; Sp.SpeedMax = 6.0f * K; Sp.Size0 = Sp.Size1 = 0.004f; Sp.SizeRand = 0.5f;
			Sp.Drag = 1.5f; Sp.Grav = 9.81f; Sp.GroundZ = Gz; Sp.Stretch = 0.006f;
			Sp.C0 = FxDarken(GSoil, 0.5f); Sp.C1 = FLinearColor(0.3f, 0.33f, 0.2f); Sp.FadeIn = 0.0f; Sp.FadePow = 0.5f;
			Emit(Sp, Centre, FVector::UpVector, Rh);
		}
	}
	if (!bBrake && G.MuzzleDevice != "pistol" && Gz > -1e8f)
	{
		// round 3: muzzle blast over the ground / bench in front of a rifle close to it: a low dust skirt (calibre scaled)
		const float H = (TruePos.Z - Gz) / 100.0f;
		const float Cal = G.Caliber == TEXT("308") ? 0.55f : 0.4f;
		const float Hmax = 0.4f + Cal;
		const float K = FMath::Clamp((Hmax - H) / Hmax, 0.0f, 1.0f) * Cal;
		if (K > 0.03f && GroundS != EBRSurface::Steel)
		{
			const FVector Fh = FVector(Fwd.X, Fwd.Y, 0.0f).GetSafeNormal();
			const FVector Rh = FVector(Right.X, Right.Y, 0.0f).GetSafeNormal();
			const FVector Centre(TruePos.X + Fh.X * 25.0f, TruePos.Y + Fh.Y * 25.0f, Gz);
			const bool bHard = GroundS == EBRSurface::Concrete || GroundS == EBRSurface::Wood;
			const FLinearColor Soil = bHard ? FLinearColor(0.82f, 0.8f, 0.76f) : FxLighten(GSoil, 0.12f);
			FEmit E;
			E.Kind = KSmoke;
			E.Count = FMath::RoundToInt(4 + 14 * K);
			E.Life = 2.0f + 2.0f * K; E.LifeRand = 0.5f;
			E.DirMode = 2; E.Spread = 0.15f; E.ElevMin = 0.05f;
			E.SpeedMin = 1.0f + 2.0f * K; E.SpeedMax = 3.0f + 7.0f * K; E.SpeedPow = 1.3f;
			E.Size0 = 0.06f; E.Size1 = 0.3f + 0.5f * K; E.SizePow = 0.45f;
			E.Spin = 0.3f; E.Drag = 4.5f; E.DragLate = 1.2f; E.Buoy = 0.1f; E.PosJitter = 0.08f;
			E.GroundZ = Gz; E.Wind = WindV;
			E.C0 = E.C1 = Soil; E.Alpha = (bHard ? 0.16f : 0.3f) * FMath::Min(1.0f, K * 2.0f + 0.2f); E.FadeIn = 0.04f; E.FadePow = 1.3f; E.Frame0 = 0.15f;
			Emit(E, Centre, FVector::UpVector, Rh);
			if (!bHard)
			{
				FEmit Sp;
				Sp.Kind = KChunk;
				Sp.Count = FMath::RoundToInt(4 + 10 * K);
				Sp.Life = 0.7f; Sp.DirMode = 2; Sp.Spread = 0.5f; Sp.ElevMin = 0.15f;
				Sp.SpeedMin = 1.0f; Sp.SpeedMax = 4.0f * K + 1.0f; Sp.Size0 = Sp.Size1 = 0.003f; Sp.SizeRand = 0.5f;
				Sp.Drag = 1.5f; Sp.Grav = 9.81f; Sp.GroundZ = Gz; Sp.Stretch = 0.006f;
				Sp.C0 = FxDarken(GSoil, 0.5f); Sp.C1 = FLinearColor(0.3f, 0.33f, 0.2f); Sp.FadeIn = 0.0f; Sp.FadePow = 0.5f;
				Emit(Sp, Centre, FVector::UpVector, Rh);
			}
		}
	}
	// muzzle light (flickers over two frames); lights the hands / gun at their visible position
	if (MuzzleLight)
	{
		LightPeak = 9000.0f * G.LightGain * Gain * Rng.FRandRange(0.8f, 1.2f);
		MuzzleLight->SetWorldLocation(Vis + Fwd * 8.0f * Scale);
		MuzzleLight->SetAttenuationRadius(G.LightRangeM * 125.0f);
		MuzzleLight->SetIntensity(LightPeak);
		MuzzleLight->SetVisibility(true);
		LightT = 0.0f;
		LightFrames = 0;
	}
	Render();
}

// ─── brass ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRFxSubsystem::EjectCase(const FBRGunDef& G, const FVector& Pos, const FQuat& Rot, const FVector& Vel, const FVector& Spin, float StartScale, bool bLive)
{
	if (G.CaseMesh.IsEmpty() || !EnsureHost())
	{
		return;
	}
	int32 M = BrassMeshPaths.IndexOfByKey(G.CaseMesh);
	if (M == INDEX_NONE)
	{
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *G.CaseMesh, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Mesh)
		{
			UE_LOG(LogBRFx, Warning, TEXT("case mesh %s missing"), *G.CaseMesh);
			BrassMeshPaths.Add(G.CaseMesh);
			BrassMeshes.Add(nullptr);
			BrassIsm.Add(nullptr);
			return;
		}
		UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Host, NAME_None);
		C->SetMobility(EComponentMobility::Movable);
		C->SetupAttachment(Host->GetRootComponent());
		C->SetStaticMesh(Mesh);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(true);
		C->bCastDynamicShadow = true;
		C->SetCanEverAffectNavigation(false);
		// W12 DEST (first-shot hitch): flying casings as Movable distance-field objects (every other FX ISM is excluded);
		// br.fx.BrassDistanceField 1 = old
		C->bAffectDistanceFieldLighting = CVarBrassDistanceField.GetValueOnGameThread() != 0;
		if (CVarBrassMatFix.GetValueOnGameThread() != 0)
		{
			UMaterialInterface* SafeBase = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Range/Materials/EngineCopies/M_Default_Project.M_Default_Project"), nullptr, LOAD_NoWarn | LOAD_Quiet);
			int32 NFixed = 0;
			for (int32 Si = 0; Si < C->GetNumMaterials(); ++Si)
			{
				UMaterialInterface* Mi = C->GetMaterial(Si);
				const UMaterial* Base = Mi ? Mi->GetMaterial() : nullptr;
				if (!Base || !SafeBase || Base == SafeBase->GetMaterial() || (Base->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes) && Base->GetUsageByFlag(MATUSAGE_Nanite)))
				{
					continue;
				}
				UMaterialInstanceDynamic* Dm = UMaterialInstanceDynamic::Create(SafeBase, C);
				if (UMaterialInstance* Inst = Cast<UMaterialInstance>(Mi))
				{
					Dm->CopyParameterOverrides(Inst);   // same parameter names: the copy is the same graph as the engine base
				}
				C->SetMaterial(Si, Dm);
				++NFixed;
			}
			if (NFixed > 0)
			{
				UE_LOG(LogBRFx, Log, TEXT("W12 SWEEP case mesh %s: %d material slot(s) drawn with the usage-safe base"), *Mesh->GetName(), NFixed);
			}
		}
		C->RegisterComponent();
		M = BrassMeshPaths.Add(G.CaseMesh);
		BrassMeshes.Add(Mesh);
		BrassIsm.Add(C);
	}
	if (!BrassIsm[M])
	{
		return;
	}
	while (Brass.Num() >= GMaxBrass)
	{
		Brass.RemoveAt(0);
	}
	FBrass B;
	B.P = Pos;
	B.V = Vel;
	B.Q = Rot;
	B.W = Spin;
	B.Scale0 = FMath::Clamp(StartScale, 0.2f, 1.0f);
	B.Mesh = M;
	B.Sound = G.BrassSound;
	Brass.Add(B);
}

void UBRFxSubsystem::UpdateBrass(float Dt)
{
	UWorld* W = GetWorld();
	if (!W || Brass.Num() == 0)
	{
		return;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrass), true);
	Q.bReturnFaceIndex = true;
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	if (Host)
	{
		Q.AddIgnoredActor(Host);
	}
	const int32 N = FMath::Max(1, FMath::CeilToInt(Dt * 120.0f));
	const float H = Dt / N;
	for (int32 I = Brass.Num() - 1; I >= 0; --I)
	{
		FBrass& B = Brass[I];
		B.Age += Dt;
		if (B.Age > 240.0f)
		{
			Brass.RemoveAt(I);
			continue;
		}
		if (B.bRest)
		{
			// W11 FLOAT: support re-check (each case every 0.25 s, staggered by its age)
			if (CVarBrassRecheck.GetValueOnGameThread() != 0 && FMath::FloorToInt32(B.Age * 4.0f) != FMath::FloorToInt32((B.Age - Dt) * 4.0f))
			{
				const float Rad = BrassMeshes.IsValidIndex(B.Mesh) && BrassMeshes[B.Mesh] ? BrassMeshes[B.Mesh]->GetBounds().BoxExtent.X : 0.5f;
				FHitResult Under;
				if (!W->LineTraceSingleByChannel(Under, B.P + FVector(0.0f, 0.0f, 0.5f), B.P - FVector(0.0f, 0.0f, Rad * 1.5f + 2.5f), ECC_Visibility, Q))
				{
					B.bRest = false;   // nothing under it any more: falls (and rolls / rests again) through the normal step below
					B.V = FVector::ZeroVector;
				}
			}
			if (B.bRest)
			{
				continue;
			}
		}
		bool bContact = false;
		FHitResult LastHit;
		for (int32 S = 0; S < N && !B.bRest; ++S)
		{
			B.V.Z -= 980.0f * H;
			B.V *= FMath::Exp(-0.35f * H);
			const FVector Next = B.P + B.V * H;
			FHitResult Hit;
			if (W->LineTraceSingleByChannel(Hit, B.P, Next + B.V.GetSafeNormal() * 0.4f, ECC_Visibility, Q))
			{
				const FVector Nn = Hit.ImpactNormal;
				const float Vn = FVector::DotProduct(B.V, Nn);
				if (Vn < 0.0f)
				{
					const FVector Vt = B.V - Nn * Vn;
					B.V = Vt * 0.62f - Nn * Vn * 0.32f;   // restitution ~0.3, sliding friction
					B.W = B.W * 0.55f + FVector(Rng.FRandRange(-400.0f, 400.0f), Rng.FRandRange(-600.0f, 600.0f), Rng.FRandRange(-400.0f, 400.0f)) * FMath::Min(1.0f, -Vn / 300.0f);
					if (-Vn > 70.0f && B.Sounds < 4 && B.Age - B.LastSound > 0.06f && BrassSoundsThisFrame < 3)
					{
						const float Vol = FMath::Clamp(-Vn / 350.0f, 0.15f, 1.0f);
						Play3D(B.Sound, Hit.ImpactPoint, Vol, FMath::FRandRange(0.94f, 1.08f), 0.0f, true);
						B.Sounds++;
						B.LastSound = B.Age;
						BrassSoundsThisFrame++;
					}
					else if (-Vn <= 70.0f && B.Rolls < 6 && B.Age - B.LastSound > 0.11f && BrassSoundsThisFrame < 3)
					{
						// round 3: rolling / skittering on the ground: quiet high ticks while the case still slides
						const float VtS = Vt.Size();
						if (VtS > 14.0f && VtS < 160.0f)
						{
							Play3D(B.Sound, Hit.ImpactPoint, FMath::Clamp(VtS / 900.0f, 0.03f, 0.12f), FMath::FRandRange(1.12f, 1.35f), 0.0f, true);
							B.Rolls++;
							B.LastSound = B.Age;
							BrassSoundsThisFrame++;
						}
					}
				}
				B.P = Hit.ImpactPoint + Nn * 0.5f;
				bContact = true;
				LastHit = Hit;
				if (B.V.SizeSquared() < 30.0f * 30.0f && Nn.Z > 0.5f)
				{
					// settle on its side, along its current heading
					B.bRest = true;
					const FVector Ax = B.Q.RotateVector(FVector::YAxisVector);
					FVector Ah = FVector(Ax.X, Ax.Y, 0.0f).GetSafeNormal();
					if (Ah.IsNearlyZero())
					{
						Ah = FVector::ForwardVector;
					}
					B.Q = FRotationMatrix::MakeFromYZ(Ah, Nn).ToQuat() * FQuat(FVector::YAxisVector, Rng.FRandRange(0.0f, 2.0f * PI));
					const float Rad = BrassMeshes.IsValidIndex(B.Mesh) && BrassMeshes[B.Mesh] ? BrassMeshes[B.Mesh]->GetBounds().BoxExtent.X : 0.5f;
					B.P = Hit.ImpactPoint + Nn * Rad;
				}
			}
			else
			{
				B.P = Next;
			}
			if (!B.bRest)
			{
				const float Wd = B.W.Size();
				if (Wd > 1.0f)
				{
					B.Q = (B.Q * FQuat(B.W / Wd, FMath::DegreesToRadians(Wd) * H)).GetNormalized();
				}
			}
		}
		if (B.P.Z < -100000.0f)
		{
			Brass.RemoveAt(I);
		}
	}
}

// ─── impacts ────────────────────────────────────────────────────────────────────────────────────────────────────────
EBRSurface UBRFxSubsystem::ClassifyHit(const FHitResult& Hit)
{
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!C)
	{
		return EBRSurface::Dirt;
	}
	if (Hit.GetActor() && Hit.GetActor()->IsA<ALandscapeProxy>())
	{
		return EBRSurface::Dirt;
	}
	FString N = C->GetName();
	if (Hit.GetActor())
	{
		N += TEXT(" ") + Hit.GetActor()->GetName();
	}
	if (const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C))
	{
		if (Sm->GetStaticMesh())
		{
			N += TEXT(" ") + Sm->GetStaticMesh()->GetName();
		}
	}
	UMaterialInterface* M = nullptr;
	if (Hit.FaceIndex >= 0)
	{
		int32 Sec = 0;
		M = C->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Sec);
	}
	if (!M)
	{
		M = C->GetMaterial(0);
	}
	if (M)
	{
		N += TEXT(" ") + M->GetName();
	}
	N = N.ToLower();
	auto Has = [&N](std::initializer_list<const TCHAR*> Keys)
	{
		for (const TCHAR* K : Keys)
		{
			if (N.Contains(K))
			{
				return true;
			}
		}
		return false;
	};
	if (Has({TEXT("paper"), TEXT("cardboard")})) return EBRSurface::Paper;
	if (Has({TEXT("wood"), TEXT("plank"), TEXT("timber"), TEXT("bench"), TEXT("pallet"), TEXT("crate"), TEXT("lumber"), TEXT("board")})) return EBRSurface::Wood;
	if (Has({TEXT("concrete"), TEXT("cement"), TEXT("slab"), TEXT("barrier"), TEXT("jersey"), TEXT("cinder"), TEXT("block")})) return EBRSurface::Concrete;
	if (Has({TEXT("steel"), TEXT("metal"), TEXT("iron"), TEXT("corrug"), TEXT("roof"), TEXT("gutter"), TEXT("conduit"), TEXT("pole"), TEXT("fence"), TEXT("chain"), TEXT("plate"), TEXT("container")})) return EBRSurface::Steel;
	if (Has({TEXT("gravel"), TEXT("rock"), TEXT("stone")})) return EBRSurface::Gravel;
	if (Has({TEXT("grass"), TEXT("veg"), TEXT("foliage")})) return EBRSurface::Grass;
	return EBRSurface::Dirt;
}

void UBRFxSubsystem::AddDecal(EBRSurface S, const FVector& Pos, const FVector& Normal, float SizeCm)
{
	UWorld* W = GetWorld();
	if (!W || bSuppressDecals)
	{
		return;
	}
	const TCHAR* Path = S == EBRSurface::Wood ? TEXT("/Game/BRWeapons/FX/MI_FX_DecalWood.MI_FX_DecalWood")
	                  : (S == EBRSurface::Concrete ? TEXT("/Game/BRWeapons/FX/MI_FX_DecalConcrete.MI_FX_DecalConcrete")
	                                               : TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal"));
	UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!M)
	{
		return;
	}
	const FRotator Rot = (FRotationMatrix::MakeFromX(-Normal).ToQuat() * FQuat(FVector::XAxisVector, Rng.FRandRange(0.0f, 2.0f * PI))).Rotator();
	UDecalComponent* D = UGameplayStatics::SpawnDecalAtLocation(W, M, FVector(4.0f, SizeCm * 0.5f, SizeCm * 0.5f), Pos, Rot, 0.0f);
	if (!D)
	{
		return;
	}
	if (S != EBRSurface::Wood && S != EBRSurface::Concrete)
	{
		if (UMaterialInstanceDynamic* Mid = D->CreateDynamicMaterialInstance())
		{
			const FLinearColor C = S == EBRSurface::Steel ? FLinearColor(0.09f, 0.09f, 0.095f) : FLinearColor(0.035f, 0.028f, 0.02f);
			Mid->SetVectorParameterValue(TEXT("Color"), C);
			Mid->SetScalarParameterValue(TEXT("Seed"), Rng.FRand());
			Mid->SetScalarParameterValue(TEXT("Core"), S == EBRSurface::Steel ? 0.3f : 0.18f);
			Mid->SetScalarParameterValue(TEXT("Opacity"), 0.9f);
		}
	}
	D->SetFadeScreenSize(0.0f);
	Decals.Add(D);
	while (Decals.Num() > GMaxDecals)
	{
		if (UDecalComponent* Old = Decals[0])
		{
			Old->DestroyComponent();
		}
		Decals.RemoveAt(0);
	}
}

void UBRFxSubsystem::Impact(EBRSurface Surface, const FVector& Pos, const FVector& NormalIn, const FVector& Dir, float DistM, float EnergyJ)
{
	if (!EnsureHost())
	{
		return;
	}
	const FVector N = NormalIn.IsNearlyZero() ? FVector::UpVector : NormalIn.GetSafeNormal();
	const float K = EnergyK(EnergyJ);
	const float S = FxVisScale(DistM);
	const FVector Wind = WindAt(Pos);
	FVector Rt = FVector::CrossProduct(N, FVector::UpVector).GetSafeNormal();
	if (Rt.IsNearlyZero())
	{
		Rt = FVector::RightVector;
	}
	switch (Surface)
	{
	case EBRSurface::Wood:
	{
		const FLinearColor Wood(0.78f, 0.66f, 0.5f);
		FEmit Sp;
		Sp.Kind = KChunk; Sp.Count = FMath::RoundToInt(24 + 16 * K); Sp.Life = 1.0f; Sp.Spread = 0.6f;
		Sp.SpeedMin = 2.0f; Sp.SpeedMax = 9.0f * FMath::Sqrt(K); Sp.SpeedPow = 1.5f; Sp.Size0 = Sp.Size1 = 0.01f * K; Sp.SizeRand = 0.6f;
		Sp.Drag = 1.5f; Sp.Grav = 9.81f; Sp.Stretch = 0.016f; Sp.GroundZ = Pos.Z - 200.0f; Sp.C0 = Wood; Sp.C1 = FxDarken(Wood, 0.15f);
		Sp.FadeIn = 0.0f; Sp.FadePow = 0.4f;
		Emit(Sp, Pos + N * 1.0f, N, Rt);
		FEmit Sm;
		Sm.Kind = KSmoke; Sm.Count = 10; Sm.Life = 1.8f; Sm.Spread = 0.45f; Sm.SpeedMin = 1.0f; Sm.SpeedMax = 5.0f * FMath::Sqrt(K);
		Sm.Size0 = 0.05f * S * K; Sm.Size1 = 0.32f * S * K; Sm.Spin = 0.4f; Sm.Drag = 7.0f; Sm.DragLate = 2.0f; Sm.Buoy = 0.03f; Sm.Wind = Wind;
		Sm.C0 = Sm.C1 = FLinearColor(0.84f, 0.76f, 0.64f); Sm.Alpha = 0.5f;
		Emit(Sm, Pos + N * 1.0f, N, Rt);
		AddDecal(Surface, Pos, N, 5.0f * FMath::Clamp(K, 0.6f, 1.6f) * 2.0f);
		break;
	}
	case EBRSurface::Concrete:
	{
		const FLinearColor Grey(0.72f, 0.71f, 0.68f);
		FEmit Sp;
		Sp.Kind = KChunk; Sp.Count = FMath::RoundToInt(22 + 14 * K); Sp.Life = 0.8f; Sp.Spread = 0.75f;
		Sp.SpeedMin = 3.0f; Sp.SpeedMax = 12.0f * FMath::Sqrt(K); Sp.Size0 = 0.01f * K; Sp.Size1 = 0.009f * K; Sp.SizeRand = 0.6f;
		Sp.Drag = 1.0f; Sp.Grav = 9.81f; Sp.Stretch = 0.008f; Sp.GroundZ = Pos.Z - 200.0f; Sp.C0 = Grey; Sp.C1 = FxDarken(Grey, 0.2f);
		Sp.FadeIn = 0.0f; Sp.FadePow = 0.4f;
		Emit(Sp, Pos + N, N, Rt);
		if (Rng.FRand() < 0.6f)
		{
			FEmit Sk;
			Sk.Kind = KSpark; Sk.Count = FMath::RoundToInt(4 + 4 * K); Sk.Life = 0.25f; Sk.LifeRand = 0.6f; Sk.Spread = 0.8f;
			Sk.SpeedMin = 6.0f; Sk.SpeedMax = 16.0f; Sk.Size0 = 0.003f; Sk.Size1 = 0.002f; Sk.Drag = 1.0f; Sk.Grav = 9.81f; Sk.Stretch = 0.01f;
			Sk.C0 = FLinearColor(1.0f, 0.85f, 0.55f) * 8.0f; Sk.C1 = FLinearColor(1.0f, 0.4f, 0.1f) * 6.0f; Sk.FadeIn = 0.0f; Sk.FadePow = 1.0f;
			Emit(Sk, Pos + N, N, Rt);
		}
		FEmit Sm;
		Sm.Kind = KSmoke; Sm.Count = 14; Sm.Life = 2.6f; Sm.Spread = 0.6f; Sm.SpeedMin = 1.0f; Sm.SpeedMax = 6.0f * FMath::Sqrt(K); Sm.SpeedPow = 1.4f;
		Sm.Size0 = 0.06f * S * K; Sm.Size1 = 0.55f * S * K; Sm.SizePow = 0.4f; Sm.Spin = 0.4f; Sm.Drag = 6.0f; Sm.DragLate = 1.4f; Sm.Buoy = 0.03f;
		Sm.GroundZ = Pos.Z - 200.0f; Sm.Wind = Wind; Sm.C0 = Sm.C1 = FLinearColor(0.8f, 0.79f, 0.76f); Sm.Alpha = 0.55f; Sm.FadePow = 1.3f; Sm.Frame0 = 0.1f;
		Emit(Sm, Pos + N, N, Rt);
		AddDecal(Surface, Pos, N, 7.0f * FMath::Clamp(K, 0.6f, 1.6f) * 2.0f);
		break;
	}
	case EBRSurface::Steel:
	{
		if (ImpactLight)
		{
			ImpactLight->SetWorldLocation(Pos + N * 40.0f);   // W2 VFX: 8 cm off the face = ~1.4 Mlux on the plate (white-out); 40 cm + 3000 cd = a flash
			ImpactLight->SetAttenuationRadius(400.0f * S);
			ImpactLight->SetIntensity(3000.0f);   // W2 VFX: 30000 cd at 8 cm blew the whole plate out to white for 60 ms
			ImpactLight->SetLightColor(FLinearColor(1.0f, 0.9f, 0.75f));
			ImpactLight->SetVisibility(true);
			ImpactLightT = 0.0f;
		}
		// round 3: sizes follow the pixel footprint at the plate (readable through the scope at 300-1000 m)
		const float Pk = PixScale(DistM * 100.0f, 3.5f);
		FEmit Sp;   // lead splash: a thin disc of fragments along the plate face
		Sp.Kind = KChunk; Sp.Count = 40; Sp.Life = 0.35f; Sp.LifeRand = 0.6f; Sp.DirMode = 2; Sp.Spread = 0.35f; Sp.ElevMin = 0.02f;
		Sp.SpeedMin = 25.0f; Sp.SpeedMax = 80.0f; Sp.Size0 = 0.006f * S * Pk; Sp.Size1 = 0.004f * S * Pk; Sp.Drag = 3.0f; Sp.Grav = 4.0f; Sp.Stretch = 0.02f;
		Sp.C0 = FLinearColor(0.85f, 0.85f, 0.86f); Sp.C1 = FLinearColor(0.6f, 0.6f, 0.62f); Sp.Alpha = 0.9f; Sp.FadeIn = 0.0f;
		Emit(Sp, Pos + N, N, Rt);
		FEmit Fl;   // lead vaporising on hard steel: a brief white-hot flash
		Fl.Kind = KSpark; Fl.Count = 3; Fl.Life = DistM > 150.0f ? 0.1f : 0.07f; Fl.LifeRand = 0.3f; Fl.Spread = 0.0f; Fl.SpeedMin = Fl.SpeedMax = 0.0f;
		Fl.Size0 = 0.1f * S * Pk; Fl.Size1 = 0.2f * S * Pk; Fl.SizePow = 0.5f; Fl.SizeRand = 0.3f; Fl.Drag = 0.0f;
		Fl.C0 = FLinearColor(1.0f, 0.95f, 0.85f) * 5.0f; Fl.C1 = FLinearColor(1.0f, 0.7f, 0.4f) * 5.0f; Fl.FadeIn = 0.0f; Fl.FadePow = 1.0f;
		Emit(Fl, Pos + N * 1.0f, N, Rt);
		FEmit Sm;
		const bool bVfxSteel = EnsureDebrisHost();
		Sm.Kind = bVfxSteel ? KPuff : KSmoke; Sm.Count = 12; Sm.Life = 3.2f; Sm.LifeRand = 0.5f; Sm.DirMode = 2; Sm.Spread = 0.5f; Sm.ElevMin = 0.1f;
		Sm.SpeedMin = 1.0f * S; Sm.SpeedMax = 6.0f * S; Sm.SpeedPow = 1.5f; Sm.Size0 = 0.06f * S; Sm.Size1 = 0.45f * S; Sm.SizePow = 0.35f;
		Sm.Spin = 0.5f; Sm.Drag = 6.0f; Sm.DragLate = 1.2f; Sm.Buoy = 0.05f; Sm.Wind = Wind;
		Sm.C0 = Sm.C1 = FLinearColor(0.78f, 0.76f, 0.72f); Sm.Alpha = 0.8f; Sm.FramePow = 0.5f;
		if (bVfxSteel)
		{
			// forward-lit lead / paint smoke: physically lit (albedo ~0.45), thinner, no white cotton ring
			// real hits on steel: a brief small grey puff of lead vapour / paint dust next to the splash (gone in ~1 s), not a
			// dust cloud (QA review live4 vs reference photos): few overlapping sprites, short life, low opacity, fast fade
			Sm.C0 = Sm.C1 = FLinearColor(0.42f, 0.41f, 0.40f); Sm.Alpha = 0.2f; Sm.Count = 7; Sm.Life = 0.9f; Sm.LifeRand = 0.4f;
			Sm.SpeedMax = 2.5f * S; Sm.SpeedMin = 0.5f * S; Sm.Drag = 8.0f; Sm.DragLate = 3.0f;
			Sm.Size0 = 0.05f * S; Sm.Size1 = 0.32f * S; Sm.Frame0 = 0.1f; Sm.FadeIn = 0.0f; Sm.FadePow = 1.7f; Sm.PosJitter = 0.02f;
		}
		Emit(Sm, Pos + N, N, Rt);
		{
			// hot dot: the lead splash glows for a moment where it hit (white -> orange -> dull red)
			FEmit Hd;
			Hd.Kind = KSpark; Hd.Count = 1; Hd.Life = 0.9f; Hd.LifeRand = 0.2f; Hd.Spread = 0.0f; Hd.SpeedMin = Hd.SpeedMax = 0.0f;
			Hd.Size0 = 0.03f * Pk; Hd.Size1 = 0.022f * Pk; Hd.SizePow = 1.0f; Hd.SizeRand = 0.1f; Hd.Drag = 0.0f;
			Hd.C0 = FLinearColor(1.0f, 0.85f, 0.6f) * 5.0f; Hd.C1 = FLinearColor(0.9f, 0.18f, 0.03f) * 1.2f; Hd.FadeIn = 0.0f; Hd.FadePow = 1.4f;
			Emit(Hd, Pos + N * 0.6f, N, Rt);
		}
		if (DistM >= 120.0f)
		{
			// far: fewer, longer-lived, pixel-sized sparks so the burst still reads in the scope
			FEmit Sk;
			Sk.Kind = KSpark; Sk.Count = 16; Sk.Life = 0.4f; Sk.LifeRand = 0.5f; Sk.DirMode = 2; Sk.Spread = 0.7f; Sk.ElevMin = 0.05f;
			Sk.SpeedMin = 3.0f; Sk.SpeedMax = 14.0f; Sk.Size0 = 0.008f * Pk; Sk.Size1 = 0.005f * Pk; Sk.Drag = 1.2f; Sk.Grav = 9.81f; Sk.Stretch = 0.03f;
			Sk.C0 = FLinearColor(1.0f, 0.88f, 0.6f) * 10.0f; Sk.C1 = FLinearColor(1.0f, 0.38f, 0.08f) * 6.0f; Sk.FadeIn = 0.0f; Sk.FadePow = 1.0f;
			Emit(Sk, Pos + N, N, Rt);
		}
		if (DistM < 120.0f)
		{
			FEmit Sk;
			Sk.Kind = KSpark; Sk.Count = 32; Sk.Life = 0.6f; Sk.LifeRand = 0.7f; Sk.DirMode = 2; Sk.Spread = 0.7f; Sk.ElevMin = 0.05f;
			Sk.SpeedMin = 4.0f; Sk.SpeedMax = 22.0f; Sk.Size0 = 0.006f * S; Sk.Size1 = 0.004f * S; Sk.Drag = 1.0f; Sk.Grav = 9.81f; Sk.Stretch = 0.016f;
			Sk.C0 = FLinearColor(1.0f, 0.88f, 0.6f) * 14.0f; Sk.C1 = FLinearColor(1.0f, 0.38f, 0.08f) * 10.0f; Sk.FadeIn = 0.0f; Sk.FadePow = 1.0f;
			Emit(Sk, Pos + N, N, Rt);
		}
		break;
	}
	case EBRSurface::Paper:
	{
		// paper on a frame: a puff of paper fibre / backstop dust behind the face
		FEmit Sm;
		Sm.Kind = KSmoke; Sm.Count = 5; Sm.Life = 1.2f; Sm.Spread = 0.4f; Sm.SpeedMin = 1.0f; Sm.SpeedMax = 4.0f;
		Sm.Size0 = 0.03f * S; Sm.Size1 = 0.22f * S; Sm.Drag = 6.0f; Sm.DragLate = 1.5f; Sm.Wind = Wind;
		Sm.C0 = Sm.C1 = FLinearColor(0.88f, 0.86f, 0.8f); Sm.Alpha = 0.35f;
		Emit(Sm, Pos + Dir * 3.0f, Dir, Rt);
		FEmit Sp;
		Sp.Kind = KChunk; Sp.Count = 8; Sp.Life = 0.7f; Sp.Spread = 0.5f; Sp.SpeedMin = 2.0f; Sp.SpeedMax = 6.0f; Sp.Size0 = Sp.Size1 = 0.006f;
		Sp.Drag = 3.0f; Sp.Grav = 4.0f; Sp.C0 = Sp.C1 = FLinearColor(0.9f, 0.9f, 0.86f); Sp.FadeIn = 0.0f;
		Emit(Sp, Pos + Dir * 1.0f, Dir, Rt);
		break;
	}
	default:
	{
		// dirt / gravel / grass: ejecta jet, dark spike, clods, ground-anchored dust column, drifting puff, decal
		const FLinearColor Base = Surface == EBRSurface::Gravel ? FMath::Lerp(GSoil, FLinearColor(0.7f, 0.69f, 0.66f), 0.5f)
		                        : (Surface == EBRSurface::Grass ? FLinearColor(0.55f, 0.52f, 0.4f) : GSoil);
		// forward-lit dust (W2 VFX) is lit like a surface: dry-soil dust albedo ~0.3, not the old volumetric-lit 0.6
		const FLinearColor DustC = EnsureDebrisHost() ? Base * 0.55f : FxLighten(Base, 0.18f);
		const FVector Ej = (N * 0.7f + FVector::UpVector).GetSafeNormal();
		const float Sk = FMath::Sqrt(K);
		const bool bVfx = EnsureDebrisHost();   // W2 VFX: forward-lit dust + mesh clods when the VFX content is there
		FEmit J;
		J.Kind = bVfx ? KPuff : KSmoke; J.Count = 7; J.Life = 0.55f + 0.2f * K; J.LifeRand = 0.35f; J.Spread = 0.22f;
		J.SpeedMin = 3.0f * Sk; J.SpeedMax = 13.0f * Sk; J.SpeedPow = 0.8f; J.Size0 = 0.06f * S * K; J.Size1 = 0.42f * S * K; J.SizePow = 0.45f;
		J.SizeRand = 0.35f; J.Spin = 0.4f; J.Drag = 7.0f; J.DragLate = 1.5f; J.Buoy = 0.02f; J.Grav = 0.6f; J.GroundZ = Pos.Z; J.PosJitter = 0.02f;
		J.Wind = Wind; J.C0 = J.C1 = DustC; J.Alpha = 0.6f; J.FadeIn = 0.01f; J.FadePow = 1.6f; J.Frame0 = 0.1f; J.FramePow = 0.6f;
		if (bVfx)
		{
			J.Size0 *= 2.0f; J.Size1 *= 1.15f; J.FadeIn = 0.0f; J.Frame0 = 0.0f; J.FramePow = 0.55f;
		}
		Emit(J, Pos + N * 2.0f, Ej, Rt);
		FEmit Sp;
		Sp.Kind = KChunk; Sp.Count = FMath::RoundToInt(30 * FMath::Clamp(K, 0.6f, 1.3f)); Sp.Life = 1.1f; Sp.Spread = 0.32f;
		Sp.SpeedMin = 3.0f * Sk; Sp.SpeedMax = 9.0f * Sk; Sp.Size0 = 0.02f * K; Sp.Size1 = 0.015f * K; Sp.SizeRand = 0.5f;
		Sp.Drag = 0.8f; Sp.Grav = 9.81f; Sp.GroundZ = Pos.Z; Sp.Stretch = 0.02f; Sp.C0 = FxDarken(Base, 0.6f); Sp.C1 = FxDarken(Base, 0.5f);
		Sp.FadeIn = 0.0f; Sp.FadePow = 0.3f;
		Emit(Sp, Pos + N * 2.0f, Ej, Rt);
		// clods: irregular tumbling lumps (a round sprite of this size reads as a black ball up close - FXTEST review)
		FEmit Cl = Sp;
		Cl.Count = FMath::RoundToInt(16 + 10 * K); Cl.Life = 1.3f; Cl.Spread = 0.7f; Cl.SpeedMin = 1.5f; Cl.SpeedMax = 5.0f * Sk;
		Cl.Size0 = 0.016f * K; Cl.Size1 = 0.015f * K; Cl.SizeRand = 0.6f; Cl.StickLen = 0.024f * K; Cl.StickSpin = 10.0f; Cl.Bounce = 0.15f;
		Cl.Drag = 0.3f; Cl.Stretch = 0.0f; Cl.C0 = FxDarken(Base, 0.55f); Cl.C1 = FxDarken(Base, 0.5f); Cl.ColorRand = 0.2f;
		if (bVfx)
		{
			// real lumps of soil / gravel that land, roll a little and stay (opaque, lit like the ground)
			FDebrisEmit D;
			D.Family = Surface == EBRSurface::Gravel ? DChip : DClod;
			D.Count = Cl.Count;
			D.SizeCm = 2.2f * K; D.SizeRand = 0.6f; D.SizePow = 1.6f;
			D.SpeedMin = Cl.SpeedMin; D.SpeedMax = Cl.SpeedMax; D.Spread = Cl.Spread;
			D.Restitution = 0.12f; D.Friction = 0.8f; D.Roughness = 1.0f; D.Specular = 0.3f; D.Density = 1600.0f;
			D.RestLife = 20.0f; D.FlightLife = 5.0f;
			D.Color = FxDarken(Base, 0.45f); D.ColorRand = 0.25f;
			D.Sound = FName(TEXT("dirt_thud"));
			const int32 Ctx = MakeCollisionContext(Pos, N, 120.0f, 160.0f, Pos.Z - 2.0f);
			EmitDebris(D, Pos + N * 2.0f, Ej, Ctx);
		}
		else
		{
			Emit(Cl, Pos + N * 2.0f, Ej, Rt);
		}
		FEmit Col;
		Col.Kind = bVfx ? KHaze : KDust; Col.Count = 2; Col.Life = 1.9f + 0.4f * K; Col.LifeRand = 0.25f; Col.Spread = 0.0f; Col.SpeedMin = 0.0f; Col.SpeedMax = 0.05f;
		Col.Size0 = 0.6f * S; Col.Size1 = 1.8f * S; Col.SizePow = 0.35f; Col.SizeRand = 0.2f; Col.Spin = 0.0f; Col.Drag = 1.5f; Col.Buoy = 0.02f;
		Col.PosJitter = 0.05f; Col.Wind = Wind; Col.C0 = Col.C1 = DustC; Col.Alpha = 0.85f; Col.FadeIn = 0.0f; Col.FadePow = 1.5f; Col.FramePow = 0.5f;
		if (bVfx)
		{
			// low drifting ground haze instead of the ground-anchored column card (read as a hard-edged "tombstone")
			Col.Count = 1; Col.Size0 = 0.3f * S; Col.Size1 = 0.6f * S; Col.Alpha = 0.12f; Col.FadeIn = 0.1f; Col.Frame0 = 0.0f; Col.FramePow = 1.0f;
			Col.Life = 0.9f + 0.3f * K; Col.PosJitter = 0.25f; Col.SpeedMax = 0.4f; Col.Spread = 1.2f;
		}
		Emit(Col, Pos + FVector(0, 0, (bVfx ? 25.0f : 40.0f) * S), FVector::UpVector, Rt);
		FEmit Pf;
		Pf.Kind = bVfx ? KPuff : KSmoke; Pf.Count = 6; Pf.Life = 0.8f + 0.3f * K; Pf.Spread = 0.5f; Pf.SpeedMin = 1.0f; Pf.SpeedMax = 4.5f * Sk; Pf.SpeedPow = 1.5f;
		Pf.Size0 = 0.1f * S; Pf.Size1 = 0.4f * S; Pf.SizePow = 0.4f; Pf.Spin = 0.3f; Pf.Drag = 4.0f; Pf.DragLate = 1.2f; Pf.Buoy = 0.04f;
		Pf.GroundZ = Pos.Z; Pf.PosJitter = 0.04f; Pf.Wind = Wind; Pf.C0 = Pf.C1 = DustC; Pf.Alpha = 0.3f; Pf.FadeIn = 0.03f; Pf.FadePow = 1.6f; Pf.Frame0 = 0.15f;
		Emit(Pf, Pos + N * 2.0f, Ej, Rt);
		AddDecal(Surface, Pos, N, (8.0f + 0.01f * DistM) * FMath::Clamp(K, 0.7f, 1.5f));
		break;
	}
	}
	Render();
}

// ─── audio ──────────────────────────────────────────────────────────────────────────────────────────────────────────
USoundAttenuation* UBRFxSubsystem::Attenuation(bool bNear)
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
		if (bNear)
		{
			S.AttenuationShapeExtents = FVector(60.0f, 0.0f, 0.0f);
			S.FalloffDistance = 3500.0f;
			S.dBAttenuationAtMax = -50.0f;
			S.LPFRadiusMin = 500.0f;
			S.LPFRadiusMax = 3000.0f;
			S.LPFFrequencyAtMin = 20000.0f;
			S.LPFFrequencyAtMax = 6000.0f;
		}
		else
		{
			// far field: ~6 dB per doubling feel over 1.5 km, air absorption eats the highs (Godot DownrangeMid / Far buses)
			S.AttenuationShapeExtents = FVector(400.0f, 0.0f, 0.0f);
			S.FalloffDistance = 150000.0f;
			S.dBAttenuationAtMax = -36.0f;
			S.LPFRadiusMin = 3000.0f;
			S.LPFRadiusMax = 80000.0f;
			S.LPFFrequencyAtMin = 18000.0f;
			S.LPFFrequencyAtMax = 1800.0f;
		}
		S.bEnableReverbSend = true;
	}
	return A;
}

namespace
{
	// Add a short pressure pulse under the recorded muzzle crack. The impact
	// voice has two shorter, noisy transients and is spatialized at contact.
	void BRPlayTransient(UWorld* World, float Gain, float Hz, const FVector* Point = nullptr, USoundAttenuation* Att = nullptr)
	{
		if (!World || !World->AllowAudioPlayback() || Gain < 0.001f) return;
		const bool bHit = Point != nullptr;
		constexpr int32 Rate = 24000;
		const int32 Count = bHit ? 3240 : 4560;
		const float Duration = float(Count) / Rate;
		TArray<int16> Samples;
		Samples.SetNumUninitialized(Count);
		FRandomStream Noise(FMath::Rand());
		float Phase = 0.f, Body = 0.f, Skin = 0.f;
		for (int32 I = 0; I < Count; ++I)
		{
			const float T = float(I) / Rate;
			const float N = Noise.FRandRange(-1.f, 1.f);
			Body += 0.062f * (N - Body);
			Skin += 0.51f * (N - Skin);
			const float Attack = FMath::Min(1.f, 1200.f * T);
			Phase += (2.f * PI / Rate) * Hz * (1.f + 1.18f * FMath::Exp(-82.f * T));
			const float Snap = FMath::Exp(-140.f * T);
			const float BodyEnv = FMath::Exp(-(bHit ? 38.f : 23.f) * T);
			const float Second = bHit ? FMath::Exp(-170.f * FMath::Abs(T - 0.023f)) : 0.f;
			const float V = (0.52f * FMath::Sin(Phase) + Body * 1.5f) * BodyEnv +
			                (Skin - Body) * (Snap + Second * 0.62f) + 0.25f * Second * Body;
			Samples[I] = static_cast<int16>(32767.f * FMath::Clamp(V * Attack, -1.f, 1.f));
		}
		USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(World);
		Wave->SetSampleRate(Rate);
		Wave->NumChannels = 1;
		Wave->Duration = Duration;
		Wave->bLooping = false;
		Wave->QueueAudio(reinterpret_cast<const uint8*>(Samples.GetData()), Count * sizeof(int16));
		UAudioComponent* Voice = bHit
		    ? UGameplayStatics::SpawnSoundAtLocation(World, Wave, *Point, FRotator::ZeroRotator, Gain, 1.f, 0.f, Att)
		    : UGameplayStatics::SpawnSound2D(World, Wave, Gain);
		// Procedural voices can keep asking for samples after the FIFO empties.
		if (Voice) Voice->FadeOut(Duration, 0.f);
	}
}

void UBRFxSubsystem::Play3D(const FString& Prefix, const FVector& Pos, float Volume, float Pitch, float DelayS, bool bNear)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	if (Prefix == TEXT("body_impact"))
	{
		UE_CLOG(CVarAudioLog.GetValueOnGameThread() > 0, LogBRFx, Display, TEXT("BRAUDIO 3D body impact vol %.2f delay %.3f"), Volume, DelayS);
		if (!W->AllowAudioPlayback()) return;
		auto Play = FTimerDelegate::CreateWeakLambda(this, [this, Pos, Volume, Pitch]()
		{
			BRPlayTransient(GetWorld(), Volume, 106.f * Pitch, &Pos, Attenuation(true));
		});
		if (DelayS > 0.001f)
		{
			FTimerHandle Handle;
			W->GetTimerManager().SetTimer(Handle, Play, DelayS, false);
		}
		else Play.ExecuteIfBound();
		return;
	}
	USoundBase* S = Prefix.StartsWith(TEXT("dest_")) ? LoadDestVariant(Prefix) : BRWeapon::LoadVariant(Prefix);
	if (!S)
	{
		return;
	}
	USoundAttenuation* A = Attenuation(bNear);
	if (CVarAudioLog.GetValueOnGameThread() > 0)
	{
		UE_LOG(LogBRFx, Display, TEXT("BRAUDIO t=%.3f 3D %s vol %.2f pitch %.2f delay %.3f dist %.1f m %s"), W->GetTimeSeconds(), *S->GetName(), Volume, Pitch, DelayS,
		       FVector::Dist(Pos, ListenerPos()) / 100.0f, bNear ? TEXT("near") : TEXT("far"));
	}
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

void UBRFxSubsystem::Gunshot(const FBRGunDef& G, const FVector& Eye, const FVector& Fwd)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	// round 3 mix: the ambience ducks under the report and the ears take a hit (muffled ambience, tinnitus after the
	// .50 brake blast or rapid fire / a pistol right next to the ear)
	{
		const float Loud = G.MuzzleDevice == "brake" ? 1.0f : (G.Caliber == TEXT("9x19") ? 0.5f : (G.Caliber == TEXT("308") ? 0.4f : 0.3f));
		DuckDepth = FMath::Max(DuckDepth * FMath::Exp(-DuckT / 1.2f), 0.5f + 0.4f * Loud);
		DuckT = 0.0f;
		Ears = FMath::Min(1.0f, Ears + Loud * 0.46f);
		if (Ears > 0.86f && W->GetTimeSeconds() - LastTinnitus > 10.0)
		{
			Tinnitus(Ears);
		}
	}
	if (CVarAudioLog.GetValueOnGameThread() > 0)
	{
		UE_LOG(LogBRFx, Display, TEXT("BRAUDIO t=%.3f 2D report shot_%s gain %.2f + tail | ambience duck %.2f, ears %.2f"), W->GetTimeSeconds(), *G.Caliber, 0.82f * G.ReportGain, DuckDepth, Ears);
	}
	// The heavier receivers have a lower resonance. Reserve mix headroom
	// for the action and impacts by reducing the diffuse tail and echoes.
	const float BodyHz = G.Id == "p17" ? 93.f : G.Id == "ar15" ? 78.f : G.Id == "m700" ? 65.f : 56.f;
	BRPlayTransient(W, 0.38f * G.ReportGain, BodyHz * Rng.FRandRange(0.97f, 1.03f));
	if (USoundBase* S = BRWeapon::LoadVariant(FString::Printf(TEXT("shot_%s"), *G.Caliber)))
	{
		UGameplayStatics::PlaySound2D(W, S, 0.82f * G.ReportGain, FMath::FRandRange(0.97f, 1.03f));
	}
	if (USoundBase* S = BRWeapon::LoadVariant(FString::Printf(TEXT("tail_%s"), *G.Caliber)))
	{
		UGameplayStatics::PlaySound2D(W, S, 0.31f, FMath::FRandRange(0.98f, 1.02f));
	}
	if (G.MuzzleDevice == "brake")
	{
		if (USoundBase* S = BRWeapon::LoadVariant(TEXT("brake_blast")))
		{
			UGameplayStatics::PlaySound2D(W, S, 0.7f, FMath::FRandRange(0.97f, 1.03f));
		}
	}
	// early reflections / echoes: trace a fan of rays around the shooter; each reflector re-radiates the report's tail
	// from where it stands, delayed by the out-and-back path (berms ~ 0.1-0.6 s, the far backstop / hills ~1-2 s)
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BREcho), true);
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	const FVector F2 = FVector(Fwd.X, Fwd.Y, 0.0f).GetSafeNormal();
	struct FRef { FVector P; float D; float Gain; };
	TArray<FRef> Refs;
	for (int32 I = 0; I < 14; ++I)
	{
		const float Yaw = I * (360.0f / 14.0f) + Rng.FRandRange(-6.0f, 6.0f);
		const float Pitch = I % 2 ? 2.0f : 6.0f;
		const FVector D = FRotator(Pitch, F2.Rotation().Yaw + Yaw, 0.0f).Vector();
		FHitResult Hit;
		if (W->LineTraceSingleByChannel(Hit, Eye, Eye + D * 60000.0f, ECC_Visibility, Q) && Hit.Distance > 900.0f)
		{
			// facing the shooter reflects more; soft earth berms absorb more than steel / concrete
			const float Facing = FMath::Clamp(-FVector::DotProduct(Hit.ImpactNormal, D), 0.15f, 1.0f);
			const EBRSurface Sf = ClassifyHit(Hit);
			const float Hard = (Sf == EBRSurface::Steel || Sf == EBRSurface::Concrete || Sf == EBRSurface::Wood) ? 1.0f : 0.55f;
			Refs.Add({Hit.ImpactPoint + Hit.ImpactNormal * 100.0f, Hit.Distance, Facing * Hard});
		}
	}
	Refs.Sort([](const FRef& A, const FRef& B) { return A.Gain * 1.0f / FMath::Sqrt(A.D) > B.Gain * 1.0f / FMath::Sqrt(B.D); });
	int32 Used = 0;
	TArray<float> Delays;
	for (const FRef& R : Refs)
	{
		const float Delay = 2.0f * R.D / 100.0f / 343.0f;
		bool bClose = false;
		for (float D : Delays)
		{
			bClose |= FMath::Abs(D - Delay) < 0.06f;
		}
		if (bClose)
		{
			continue;
		}
		Delays.Add(Delay);
		Play3D(FString::Printf(TEXT("tail_%s"), *G.Caliber), R.P, 0.78f * R.Gain * G.ReportGain, FMath::FRandRange(0.94f, 1.0f), Delay, false);
		if (++Used >= 3)
		{
			break;
		}
	}
}

void UBRFxSubsystem::SupersonicCrack(const FVector& Pos, float DelayS, float Volume)
{
	Play3D(TEXT("supersonic_crack"), Pos, Volume, FMath::FRandRange(0.96f, 1.04f), DelayS, false);
}

void UBRFxSubsystem::GetFlashComponents(TArray<UPrimitiveComponent*>& Out)
{
	if (!EnsureHost())
	{
		return;
	}
	for (int32 K : {KFlashSide, KFlashFront, KFlashStar, KBurst, KBrake, KTongue, KPowder})
	{
		if (Ism.IsValidIndex(K) && Ism[K])
		{
			Out.Add(Ism[K]);
		}
	}
}

void UBRFxSubsystem::Preload()
{
	EnsureHost();   // FX materials + ISMs created (and their shaders requested) before the first shot
	EnsureDebrisHost();   // W2 VFX: debris meshes / ISMs / dust variants (first impact cost 300 ms without it)
	// W12 DEST (first-shot / "first dig" hitch, STUTTER us1: one 180-266 ms frame, render thread PrepareDistanceFieldScene
	// 194 ms): the FIRST spent case of a session created its brass ISM with the usage-safe M_Default_Project material
	// (W12 SWEEP) -- in the editor build that (re)compiles the base material for the instanced vertex factory and
	// recreates the render state of every primitive on it: the level tree HISMs (bark = M_Default_Project), 344k
	// distance-field instances re-added in one frame (w12d_dig3: r.GlobalDistanceField.Debug.LogModifiedPrimitives).
	// Every gun's brass ISM is made now, at world start, with one case 950 m under the world for a few frames.
	// br.fx.BrassPrewarm 0 = old (made at the first shot).
	if (CVarBrassPrewarm.GetValueOnGameThread() != 0)
	{
		int32 NPre = 0;
		for (const FBRGunDef& G : BRWeapon::GunDefs())
		{
			if (!G.CaseMesh.IsEmpty() && !BrassMeshPaths.Contains(G.CaseMesh))
			{
				EjectCase(G, FVector(0.0, 0.0, -95000.0), FQuat::Identity, FVector::ZeroVector, FVector::ZeroVector, 1.0f, false);
				++NPre;
			}
		}
		UE_LOG(LogBRFx, Log, TEXT("W12 DEST brass prewarm: %d case ISM(s) made at world start"), NPre);
	}
	for (const TCHAR* P : {TEXT("/Game/BRDestruction/VFX/M_BRV_FogBlob.M_BRV_FogBlob"), TEXT("/Game/BRDestruction/VFX/MI_BRV_PuffVol.MI_BRV_PuffVol"),
	                       TEXT("/Game/BRDestruction/VFX/MI_BRV_HazeVol.MI_BRV_HazeVol"), TEXT("/Engine/BasicShapes/Sphere.Sphere")})
	{
		if (UObject* O = LoadObject<UObject>(nullptr, P, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Preloaded.AddUnique(O);
		}
	}
	// FXTEST: destruction decals + sound banks loaded now, not synchronously on the first hit of each material (15-50 ms)
	static const TCHAR* DestDecals[] = {TEXT("MI_BRD_DecalCrack"), TEXT("MI_BRD_DecalCrater"), TEXT("MI_BRD_DecalPowder"), TEXT("MI_BRD_DecalMetalHole"),
	                                TEXT("MI_BRD_DecalGlassCrack"), TEXT("MI_BRD_DecalStress")};
	for (const TCHAR* D : DestDecals)
	{
		if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/BRDestruction/FX/%s.%s"), D, D), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Preloaded.Add(M);
		}
	}
	for (const TCHAR* M : {TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal"), TEXT("/Game/BRWeapons/FX/MI_FX_DecalWood.MI_FX_DecalWood"),
	                       TEXT("/Game/BRWeapons/FX/MI_FX_DecalConcrete.MI_FX_DecalConcrete")})
	{
		if (UMaterialInterface* Mi = LoadObject<UMaterialInterface>(nullptr, M, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Preloaded.Add(Mi);
		}
	}
	static const TCHAR* Banks[] = {TEXT("dest_hit_wood"), TEXT("dest_hit_sheet"), TEXT("dest_hit_concrete"), TEXT("dest_hit_stone"), TEXT("dest_hit_glass"),
	                               TEXT("dest_hit_ceramic"), TEXT("dest_hit_plastic"), TEXT("dest_hit_rubber"), TEXT("dest_hit_sand"), TEXT("dest_hit_fabric"),
	                               TEXT("dest_hit_paper"), TEXT("dest_break_concrete"), TEXT("dest_break_wood"), TEXT("dest_break_metal"), TEXT("dest_break_glass"),
	                               TEXT("dest_break_ceramic"), TEXT("dest_break_plastic"), TEXT("dest_break_soft"), TEXT("dest_deb_stone"), TEXT("dest_deb_wood"),
	                               TEXT("dest_deb_metal"), TEXT("dest_deb_glass"), TEXT("dest_deb_ceramic"), TEXT("dest_deb_plastic"), TEXT("dest_deb_rubber"),
	                               TEXT("dest_deb_soft"), TEXT("dest_air_hiss"), TEXT("dest_sand_pour"), TEXT("dest_tinkle")};
	for (const TCHAR* B : Banks)
	{
		for (int32 I = 1; I <= 8; ++I)
		{
			const FString N = FString::Printf(TEXT("SW_%s_%d"), B, I);
			if (USoundBase* S = BRPerfLoad::LoadIfExists<USoundBase>(FString::Printf(TEXT("/Game/BRDestruction/Audio/%s.%s"), *N, *N)))   // W11 STUTTER
			{
				Preloaded.Add(S);
			}
			else
			{
				break;   // numbered 1..n
			}
		}
	}
}

void UBRFxSubsystem::StartAmbience()
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld() || Ambience.Num() > 0)
	{
		return;
	}
	const TPair<const TCHAR*, float> Loops[] = {{TEXT("amb_wind"), 0.32f}, {TEXT("amb_birds"), 0.22f}, {TEXT("amb_insects"), 0.08f}};
	for (const TPair<const TCHAR*, float>& L : Loops)
	{
		if (USoundBase* S = BRWeapon::LoadSound(L.Key))
		{
			if (UAudioComponent* A = UGameplayStatics::SpawnSound2D(W, S, L.Value, 1.0f, FMath::FRandRange(0.0f, 10.0f), nullptr, true, false))
			{
				Ambience.Add(A);
			}
		}
	}
	UE_LOG(LogBRFx, Log, TEXT("ambience: %d loops"), Ambience.Num());
}

// ─── round 3: trails, perceptual sizing, hearing ────────────────────────────────────────────────────────────────────
float UBRFxSubsystem::PixScale(float DistCm, float MaxK) const
{
	return FMath::Clamp(DistCm * ViewPixelRad / 0.8f, 1.0f, MaxK);
}

void UBRFxSubsystem::BulletTrail(const FVector& From, const FVector& To, float Mach, bool bHeavy)
{
	if (Mach < 1.0f || !EnsureHost())
	{
		return;
	}
	FVector D = To - From;
	const float Len = D.Size();
	if (Len < 1.0f)
	{
		return;
	}
	D /= Len;
	const FVector Cam = ListenerPos();
	// the "trace": refracting shock + wake, strongest while well supersonic; seen mostly through optics
	const float Sup = FMath::Clamp((Mach - 1.0f) / 1.0f, 0.2f, 1.0f);
	const float ViewK = FMath::Clamp(0.00025f / FMath::Max(ViewPixelRad, 1e-6f), 0.12f, 1.0f);
	const int32 N = FMath::Clamp(FMath::CeilToInt(Len / 900.0f), 1, 10);   // pieces <= 9 m (the WPO quads are capped at 30 m)
	for (int32 I = 0; I < N && Parts.Num() < GMaxParts; ++I)
	{
		const FVector B = From + D * (Len * (I + 1) / N);
		const FVector Mid = From + D * (Len * (I + 0.5f) / N);
		const float Dist = FVector::Dist(Mid, Cam);
		const float FromMuzzle = FVector::Dist(Mid, Cam);
		if (Dist < 1500.0f)
		{
			continue;   // the trace forms a little way downrange, never in the shooter's face
		}
		FPart P;
		P.Kind = KTrail;
		P.P = B;
		P.Axis = D;
		P.AxisLen = Len / N;
		P.Pivot = 1.0f;
		const float Wd = FMath::Max(bHeavy ? 0.6f : 0.3f, Dist * ViewPixelRad * (bHeavy ? 2.6f : 2.0f));
		P.Size0 = Wd;
		P.Size1 = Wd * 1.6f;
		P.SizePow = 1.0f;
		P.Life = bHeavy ? 0.8f : 0.45f;
		P.C0 = FLinearColor(0.9f, 0.92f, 0.95f);
		P.C1 = FLinearColor(0.75f, 0.77f, 0.8f);
		P.Alpha = (bHeavy ? 0.3f : 0.15f) * Sup * ViewK * FMath::SmoothStep(1500.0f, 6000.0f, FromMuzzle);
		P.FadeIn = 0.0f;
		P.FadePow = 1.8f;
		P.Wind = WindAt(Mid) * 0.6f;
		P.Drag = 1.5f;
		Parts.Add(P);
	}
}

void UBRFxSubsystem::UpdateEars(float Dt)
{
	DuckT += Dt;
	Ears = FMath::Max(0.0f, Ears - Dt * 0.11f);
	const float Duck = DuckDepth * (DuckT < 0.12f ? 1.0f : FMath::Exp(-(DuckT - 0.12f) / 1.3f));
	if (DuckT > 8.0f)
	{
		DuckDepth = 0.0f;
	}
	static const float Base[] = {0.32f, 0.22f, 0.08f};   // StartAmbience volumes (wind, birds, insects)
	const float Lpf = FMath::Lerp(20000.0f, 900.0f, FMath::Pow(Ears, 1.5f));
	for (int32 I = 0; I < Ambience.Num(); ++I)
	{
		if (UAudioComponent* A = Ambience[I])
		{
			A->SetVolumeMultiplier(Base[FMath::Min(I, 2)] * (1.0f - Duck));
			A->SetLowPassFilterEnabled(Ears > 0.02f);
			A->SetLowPassFilterFrequency(Lpf);
		}
	}
	if (TinnitusComp && !TinnitusComp->IsPlaying())
	{
		TinnitusComp = nullptr;
	}
}

void UBRFxSubsystem::Tinnitus(float Strength)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	LastTinnitus = W->GetTimeSeconds();
	// a procedural high ring: two close partials (slow beating), quick swell, ~1.5 s decay
	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
	constexpr int32 Rate = 48000;
	constexpr float Dur = 4.5f;
	Wave->SetSampleRate(Rate);
	Wave->NumChannels = 1;
	Wave->Duration = Dur;
	Wave->bLooping = false;
	Wave->SoundGroup = SOUNDGROUP_Default;
	const int32 Ns = static_cast<int32>(Rate * Dur);
	TArray<int16> Pcm;
	Pcm.SetNumUninitialized(Ns);
	const float F1 = Rng.FRandRange(6100.0f, 6900.0f), F2 = F1 * 1.0045f, F3 = F1 * 1.5f;
	for (int32 I = 0; I < Ns; ++I)
	{
		const float T = static_cast<float>(I) / Rate;
		const float Env = FMath::Min(1.0f, T / 0.15f) * FMath::Exp(-T / 1.5f);
		const float V = (FMath::Sin(2.0f * PI * F1 * T) + 0.6f * FMath::Sin(2.0f * PI * F2 * T) + 0.08f * FMath::Sin(2.0f * PI * F3 * T)) / 1.68f;
		Pcm[I] = static_cast<int16>(FMath::Clamp(V * Env * 0.3f, -1.0f, 1.0f) * 32767.0f);
	}
	Wave->QueueAudio(reinterpret_cast<const uint8*>(Pcm.GetData()), Pcm.Num() * sizeof(int16));
	if (TinnitusComp)
	{
		TinnitusComp->Stop();
	}
	TinnitusComp = UGameplayStatics::SpawnSound2D(W, Wave, FMath::Clamp(Strength, 0.3f, 1.0f) * 0.19f);
	UE_LOG(LogBRFx, Log, TEXT("tinnitus %.2f (%.0f Hz)"), Strength, F1);
}

// ─── destruction FX API (FXTEST) ─────────────────────────────────────────────────────────────────────────────────────
void UBRFxSubsystem::EmitFx(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& Right)
{
	if (E.Count > 0 && EnsureHost())
	{
		Emit(E, Origin, Dir, Right);
	}
}

void UBRFxSubsystem::AddStream(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& Right, float RatePerS, float DurS, float TauS)
{
	if (RatePerS <= 0.0f || DurS <= 0.0f || !EnsureHost())
	{
		return;
	}
	while (Streams.Num() >= 24)
	{
		Streams.RemoveAt(0);
	}
	FStream S;
	S.E = E;
	S.P = Origin;
	S.Dir = Dir;
	S.Right = Right;
	S.Rate = RatePerS;
	S.Dur = DurS;
	S.Tau = FMath::Max(TauS, 0.05f);
	Streams.Add(S);
}

void UBRFxSubsystem::UpdateStreams(float Dt)
{
	for (int32 I = Streams.Num() - 1; I >= 0; --I)
	{
		FStream& S = Streams[I];
		S.Age += Dt;
		if (S.Age >= S.Dur)
		{
			Streams.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		S.Acc += S.Rate * FMath::Exp(-S.Age / S.Tau) * Dt;
		const int32 N = FMath::FloorToInt(S.Acc);
		if (N > 0)
		{
			S.Acc -= N;
			FEmit E = S.E;
			E.Count = N;
			Emit(E, S.P, S.Dir, S.Right);
		}
	}
}

UDecalComponent* UBRFxSubsystem::SpawnDecal(UMaterialInterface* M, const FVector& Pos, const FVector& NormalIn, float SizeCm, float DepthCm, int32 SortOrder)
{
	UWorld* W = GetWorld();
	if (!W || !M || SizeCm <= 0.0f)
	{
		return nullptr;
	}
	const FVector N = NormalIn.IsNearlyZero() ? FVector::UpVector : NormalIn.GetSafeNormal();
	const FRotator Rot = (FRotationMatrix::MakeFromX(-N).ToQuat() * FQuat(FVector::XAxisVector, Rng.FRandRange(0.0f, 2.0f * PI))).Rotator();
	const FVector Size(FMath::Max(DepthCm, 0.5f), SizeCm * 0.5f, SizeCm * 0.5f);
	// CORE round 5 (QA F2: hit FX p99 4.1 ms on the game thread): once the pool is full the OLDEST decal is reused (moved,
	// resized, its material swapped -- or, when it already wears a MID of the same material, that MID cleared and kept)
	// instead of destroying it and spawning / registering a new component (+ a new MID) on every impact
	UDecalComponent* D = nullptr;
	if (Decals.Num() >= GMaxDecals)
	{
		while (Decals.Num() > 0 && !D)
		{
			UDecalComponent* Old = Decals[0];
			Decals.RemoveAt(0);
			if (Old && IsValid(Old) && Old->IsRegistered() && !Old->IsBeingDestroyed())
			{
				D = Old;
			}
		}
	}
	if (D)
	{
		UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(D->GetDecalMaterial());
		if (Mid && Mid->Parent == M)
		{
			Mid->ClearParameterValues();
		}
		else if (D->GetDecalMaterial() != M)
		{
			D->SetDecalMaterial(M);
		}
		D->DecalSize = Size;
		D->SortOrder = SortOrder;
		D->SetWorldLocationAndRotation(Pos, Rot);
		D->MarkRenderStateDirty();
	}
	else
	{
		D = UGameplayStatics::SpawnDecalAtLocation(W, M, Size, Pos, Rot, 0.0f);
		if (!D)
		{
			return nullptr;
		}
		D->SortOrder = SortOrder;
		D->SetFadeScreenSize(0.0f);
	}
	Decals.Add(D);
	while (Decals.Num() > GMaxDecals)
	{
		if (UDecalComponent* Old = Decals[0])
		{
			Old->DestroyComponent();
		}
		Decals.RemoveAt(0);
	}
	return D;
}

void UBRFxSubsystem::FlashImpactLight(const FVector& Pos, float RadiusCm, float Candelas, const FLinearColor& Color)
{
	if (!EnsureHost() || !ImpactLight)
	{
		return;
	}
	ImpactLight->SetWorldLocation(Pos);
	ImpactLight->SetAttenuationRadius(RadiusCm);
	ImpactLight->SetIntensity(Candelas);
	ImpactLight->SetLightColor(Color);
	ImpactLight->SetVisibility(true);
	ImpactLightT = 0.0f;
}

bool UBRFxSubsystem::AllowContactSound(const FVector& Pos, float MinGapS, float RadiusCm, int32 MaxPerSecond)
{
	const UWorld* W = GetWorld();
	if (!W)
	{
		return false;
	}
	const double Now = W->GetTimeSeconds();
	int32 Recent = 0;
	for (int32 I = Contacts.Num() - 1; I >= 0; --I)
	{
		const double Age = Now - Contacts[I].T;
		if (Age > 1.0 || Age < 0.0)
		{
			Contacts.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		++Recent;
		if (Age < MinGapS && FVector::DistSquared(Contacts[I].P, Pos) < RadiusCm * RadiusCm)
		{
			return false;
		}
	}
	if (Recent >= MaxPerSecond)
	{
		return false;
	}
	Contacts.Add({Pos, Now});
	return true;
}
