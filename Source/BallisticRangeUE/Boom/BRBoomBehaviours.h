// BOOM behaviours (agent BOOM). Data-driven: spawnables in Config/BRData/Spawnables/boom/*.json list them, e.g.
//   "behaviours": [{"type": "burst_fruit", "splitJkg": 55}]      watermelons (any juicy fruit: tune the params)
//   "behaviours": [{"type": "explosive", "tntKg": 0.41}]          binary exploding targets (rifle-only initiation)
//   "behaviours": [{"type": "contact_shatter"}]                   wooden stands blown apart by a charge on / next to them
// Every number has a code default; per-spawnable params override the shared knobs in Config/BRData/boom.json.
#pragma once
#include "CoreMinimal.h"
#include "Boom/BRBoomMesh.h"
#include "Data/BRBehaviour.h"
#include "BRBoomBehaviours.generated.h"

class UBRBoomSubsystem;

/** Water-filled fruit (watermelon): terminal ballistics through the fruit decide holes / split / hydrostatic burst /
 *  obliteration by deposited energy per kg; damage accumulates; overpressure bursts it. Owner = generator "watermelon". */
UCLASS()
class BALLISTICRANGEUE_API UBRBurstFruitBehaviour : public UBRBehaviour
{
	GENERATED_BODY()
public:
	UBRBurstFruitBehaviour();
	virtual void Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec) override;
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) override;
	virtual void OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	bool IsGone() const { return bGone; }
	int32 GetHits() const { return Hits; }

private:
	double K(const TCHAR* Key, double Def) const;
	bool EnsureShape();
	FTransform CentreXf() const;
	UBRBoomSubsystem* Boom() const;

	TSharedPtr<FJsonObject> P;
	BRBoomMesh::FMelonShape Shape;
	FVector3f CentreL = FVector3f::ZeroVector;
	bool bShape = false;
	bool bGone = false;
	float DamageJ = 0.0f;
	int32 Hits = 0;
	double LeakUntil = 0.0;
	FVector LeakL = FVector::ZeroVector;
	FVector LeakDirL = FVector::ZeroVector;
};

/** Binary exploding target: detonates only on a high-velocity rifle impact (impact speed ramp minImpactMs..sureImpactMs,
 *  bullet >= minBulletG); slower hits punch holes and spill powder. Sympathetic detonation when a blast's scaled distance
 *  Z = R / W^(1/3) < sympatheticZ. Owner = generator "bet_jar". */
UCLASS()
class BALLISTICRANGEUE_API UBRExplosiveBehaviour : public UBRBehaviour
{
	GENERATED_BODY()
public:
	UBRExplosiveBehaviour();
	virtual void Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec) override;
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) override;
	virtual void OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	void Detonate();
	bool IsGone() const { return bGone; }
	float GetTntKg() const { return TntKg; }
	FVector Centre() const;

private:
	double K(const TCHAR* Key, double Def) const;
	UBRBoomSubsystem* Boom() const;
	TSharedPtr<FJsonObject> P;
	float TntKg = 0.41f;
	float RadiusCm = 4.6f, HeightCm = 11.5f;
	bool bBucket = false;
	bool bGone = false;
	bool bPending = false;
	int32 Holes = 0;
	float PowderLeft = 1.0f;
	double LeakUntil = 0.0;
	FVector LeakL = FVector::ZeroVector;
};

/** Wooden stand / light prop that a charge sitting on it (or within contactCm x W^(1/3)) blows apart: the top is thrown
 *  as board fragments, a splintered stub stays. Farther blasts are left to the generic destruction. */
UCLASS()
class BALLISTICRANGEUE_API UBRContactShatterBehaviour : public UBRBehaviour
{
	GENERATED_BODY()
public:
	virtual void Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec) override;
	virtual void OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS) override;

private:
	TSharedPtr<FJsonObject> P;
	bool bDone = false;
};
