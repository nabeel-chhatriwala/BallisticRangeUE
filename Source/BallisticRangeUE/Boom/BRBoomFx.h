// BOOM effects (agent BOOM): a CPU particle system rendered through instanced quads (same per-instance custom-data layout
// and /Game/BRWeapons/FX materials as UBRFxSubsystem), decals, flash lights, 3D audio from /Game/BRBoom/Audio with the
// speed-of-sound delay, and the blast camera shake.
#pragma once
#include "CoreMinimal.h"
#include "Camera/CameraShakeBase.h"
#include "BRBoomFx.generated.h"

class UInstancedStaticMeshComponent;
class UPointLightComponent;
class UDecalComponent;
class USoundAttenuation;
class USoundBase;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class USceneComponent;

/** Blast thump / shake when the front reaches the player (amplitude ~1 degree at Scale 1, decays in Dur). */
UCLASS()
class UBRBoomShakePattern : public UCameraShakePattern
{
	GENERATED_BODY()
public:
	float Dur = 0.9f;
private:
	float T = 0.0f;
	float Seed = 0.0f;
	virtual void GetShakePatternInfoImpl(FCameraShakeInfo& OutInfo) const override;
	virtual void StartShakePatternImpl(const FCameraShakePatternStartParams& Params) override;
	virtual void UpdateShakePatternImpl(const FCameraShakePatternUpdateParams& Params, FCameraShakePatternUpdateResult& OutResult) override;
	virtual bool IsFinishedImpl() const override { return T >= Dur; }
};

UCLASS()
class UBRBoomShake : public UCameraShakeBase
{
	GENERATED_BODY()
public:
	UBRBoomShake(const FObjectInitializer& ObjectInitializer);
};

UENUM()
enum class EBRBoomDecal : uint8
{
	Juice,
	Scorch,
	Crack,
	Powder,
	Soil,
	Hole,
};

UCLASS()
class UBRBoomFx : public UObject
{
	GENERATED_BODY()
public:
	enum EKind : uint8 { KBurst, KStar, KSpark, KSmoke, KSmokeBig, KDust, KChunk, KNum };

	struct FEmit
	{
		uint8 Kind = KSmoke;
		int32 Count = 1;
		float Life = 1.0f, LifeRand = 0.4f;
		int32 DirMode = 0;          // 0 cone about Dir, 2 radial in the plane perpendicular to Dir (ElevMin..+Spread above it)
		float Spread = 0.3f, ElevMin = 0.0f;
		float SpeedMin = 1.0f, SpeedMax = 5.0f, SpeedPow = 1.0f;   // m/s
		float Size0 = 0.05f, Size1 = 0.5f, SizePow = 0.5f, SizeRand = 0.3f;   // m
		float Spin = 0.5f;
		float Drag = 4.0f, DragLate = -1.0f, Buoy = 0.0f, Grav = 0.0f;
		float PosJitter = 0.0f;     // m (sphere)
		float Stretch = 0.0f;       // s: streak length = speed * stretch
		float GroundZ = -1e9f;      // cm
		FLinearColor C0 = FLinearColor::White, C1 = FLinearColor::White;
		float ColorRand = 0.0f;
		float Alpha = 1.0f, FadeIn = 0.02f, FadePow = 1.5f, Frame0 = 0.0f, FramePow = 0.7f;
		FVector Wind = FVector::ZeroVector;   // cm/s
		float Delay = 0.0f;         // s before the particle appears
		uint8 Land = 0;             // 1 = juice drop (may leave a juice decal where it lands), 2 = stick (stays on the ground, fades)
	};

	void Init(UWorld* InWorld);
	virtual void BeginDestroy() override;
	void Tick(float Dt);
	void Clear();
	void Emit(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& Right = FVector::ZeroVector);
	UDecalComponent* Decal(EBRBoomDecal Kind, const FVector& Pos, const FVector& Normal, float SizeCm, float Opacity = 1.0f, USceneComponent* AttachTo = nullptr, float DepthCm = 0.0f);
	void Flash(const FVector& Pos, float Candela, float RadiusCm, float Dur, const FLinearColor& Color);
	/** /Game/BRBoom/Audio/SW_<Prefix>_<n> (random variant). Delay in s. */
	void Play(const FString& Prefix, const FVector& Pos, float Volume, float Pitch, float DelayS, bool bNear);
	void Shake(float Scale, float DelayS);
	FVector Listener() const;
	/** Loads the FX materials / decal material / sounds now (no first-use hitch). */
	void Preload();
	FVector WindAt(const FVector& P) const;
	float GroundZ(const FVector& P, float MaxDropCm, FVector* OutNormal = nullptr, AActor** OutActor = nullptr) const;

	int32 NumParticles() const { return Parts.Num(); }
	int32 NumDecals() const { return Decals.Num(); }
	/** Last per-kind instance counts (debug). */
	FString Stats() const;

private:
	struct FPart
	{
		FVector P = FVector::ZeroVector, V = FVector::ZeroVector;
		float Age = 0.0f, Life = 1.0f, Delay = 0.0f;
		float Size0 = 1.0f, Size1 = 1.0f, SizePow = 0.5f;
		float Rot = 0.0f, RotV = 0.0f;
		float Drag = 0.0f, DragLate = -1.0f, Buoy = 0.0f, Grav = 0.0f;
		FVector Wind = FVector::ZeroVector;
		FLinearColor C0 = FLinearColor::White, C1 = FLinearColor::White;
		float Alpha = 1.0f, FadeIn = 0.02f, FadePow = 1.5f;
		float Frame0 = 0.0f, FramePow = 0.7f;
		float Stretch = 0.0f;
		float GroundZ = -1e9f;
		uint8 Kind = KSmoke;
		uint8 Land = 0;
		bool bLanded = false;
	};
	bool EnsureHost();
	void Render();
	void OnPostActorTick(UWorld* InWorld, ELevelTick TickType, float Dt);
	FDelegateHandle PostTickHandle;
	bool bDirty = false;
	USoundAttenuation* Attenuation(bool bNear);

	TWeakObjectPtr<UWorld> World;
	UPROPERTY(Transient) TObjectPtr<AActor> Host;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Ism;
	UPROPERTY(Transient) TArray<TObjectPtr<UPointLightComponent>> Lights;
	UPROPERTY(Transient) TArray<TObjectPtr<UDecalComponent>> Decals;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> DecalBase;
	UPROPERTY(Transient) TObjectPtr<USoundAttenuation> AttFar;
	UPROPERTY(Transient) TObjectPtr<USoundAttenuation> AttNear;
	UPROPERTY(Transient) TMap<FString, TObjectPtr<USoundBase>> SoundCache;
	TArray<FPart> Parts;
	TArray<float> LightT, LightDur, LightPeak;
	FRandomStream Rng = FRandomStream(4242);
	bool bHostFailed = false;
	int32 JuiceDecalsThisSec = 0;
	float JuiceDecalClock = 0.0f;
	int32 LastCounts[KNum] = {};
	TMap<FString, int32> LastVariant;
};
