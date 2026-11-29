// LAKE agent: water FX (CPU particles drawn by instanced camera-facing quads, like UBRFxSubsystem) + water audio.
//   spray sheets / plume (lit translucent atlas), droplets (velocity streaks), mist (lit flipbook puffs), surface foam
//   (flat quads on the water), underwater bubbles + silt clouds (masked/dithered so the water absorbs them correctly).
// Owned by UBRWaterSubsystem; the instanced components live on the ABRLakeActor (GC-safe).
#pragma once

#include "CoreMinimal.h"

class UBRWaterSubsystem;
class ABRLakeActor;
class UInstancedStaticMeshComponent;
class USoundAttenuation;
class USoundBase;

class FBRWaterFx
{
public:
	enum EKind : uint8 { KSpray, KDrop, KMist, KFoam, KBubble, KMud, KNum };

	struct FPart
	{
		FVector P = FVector::ZeroVector, V = FVector::ZeroVector;   // cm, cm/s
		float Age = 0.0f, Life = 1.0f;
		float Size0 = 10.0f, Size1 = 10.0f, SizePow = 0.5f;        // cm
		float Rot = 0.0f, RotV = 0.0f;
		float Drag = 0.5f;                                          // 1/s
		float Grav = 1.0f;                                          // x gravity
		float Buoy = 0.0f;                                          // cm/s^2 up (bubbles, mist)
		FLinearColor C = FLinearColor::White;
		float Alpha = 1.0f, FadeIn = 0.05f, FadePow = 1.5f;
		float Cell = 0.0f;                                          // atlas cell / flipbook start
		float Stretch = 0.0f;                                       // s: streak length = speed * stretch
		float LandRipple = 0.0f;                                    // > 0: dies on the water surface, ripple strength
		uint8 Kind = KSpray;
		bool bUnder = false;                                        // underwater particle: dies at the surface / bottom
	};

	void Init(UBRWaterSubsystem* InOwner, ABRLakeActor* InLake);
	void Tick(float Dt);
	void Clear() { Parts.Reset(); }
	int32 Num() const { return Parts.Num(); }

	/** Bullet entering / skipping off the water. AngleDeg = incidence below horizontal. */
	void BulletSplash(const FVector& Pos, const FVector& Dir, float SpeedMs, float EnergyJ, float DiamM, float AngleDeg, bool bRicochet, float WaterDepthCm);
	/** Cavitation / bubble trail of a bullet under water from A to B (cm); bBottom: it hit the lake bed at B. */
	void UnderwaterTrail(const FVector& A, const FVector& B, float EnergyJ, bool bBottom);
	/** Explosion / heavy disturbance column. */
	void Column(const FVector& Pos, float RadiusCm, float StrengthMs);
	/** Object splashing into the water. */
	void ObjectSplash(const FVector& Pos, const FVector& VelCm, float MassKg, float SizeCm);
	/** Wading: small splash around a leg. */
	void Wade(const FVector& Pos, const FVector& VelCm);

	/** 3D one-shot with distance attenuation, delayed by the sound travel time from Pos to the listener. */
	void Play(const TCHAR* Prefix, const FVector& Pos, float Volume, float Pitch = 1.0f, bool bDelay = true);

	TArray<FPart> Parts;
	double LastStatMs = 0.0;

private:
	FPart& Add(EKind K);
	float PixScale(const FVector& P, float MaxK) const;
	void Render();
	USoundBase* LoadVariant(const TCHAR* Prefix);
	FVector Listener() const;

	UBRWaterSubsystem* Owner = nullptr;
	TWeakObjectPtr<ABRLakeActor> Lake;
	TWeakObjectPtr<UInstancedStaticMeshComponent> Ism[KNum];
	TMap<FString, TArray<USoundBase*>> SoundCache;   // kept alive by UBRWaterSubsystem::KeepAlive
	FRandomStream Rng = FRandomStream(4711);
	int32 RipplesFromDropsThisFrame = 0;
};
