// W4 WOUND: UBRWoundComponent (anatomy hit map + tissue integrator + wound channel / bleeds / incapacitation rolls, report
// phases 1 + 2) and the "human" behaviour that receives bullet hits (UBRSpawnSubsystem::DispatchBulletHit) and blasts.
// Field semantics of what it publishes: ~/.cache/ue_destruction/wave4/wound/SEMANTICS.md.
// Data: Config/BRData/Human/{tissues, anatomy, cartridges, physiology}.json (hot reloaded).
#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Data/BRBehaviour.h"
#include "Human/BRHumanTypes.h"
#include "Human/BRVitalsModel.h"
#include "Human/BRWoundAnatomy.h"
#include "Human/BRWoundBallistics.h"
#include "BRWoundComponent.generated.h"

class ABRHumanTarget;
class UBRVitalsComponent;

/** One computed wound (a dry run for tests / Monte Carlo, or published by Apply). */
struct FBRWoundResult
{
	FBRWoundEvent W;
	FBRHitResponse Resp;
	FBRWoundOutcome Outcome;
	float BrainFrac = 0.f;
	float ChannelCm = 0.f;
	FString Summary;
	bool bValid = false;
};

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRWoundComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRWoundComponent();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	/** GORE severed the limb below Joint (the sever bone = variants.json sever.<joint>.bone): the vessels crossing the cut
	 *  that no wound already transected become transected external leaks at the stump (BLOOD hook H2). */
	void HandleSever(FName Joint, USkeletalMeshComponent* Part);

	/** A bullet struck the body (from the "human" behaviour). Always handled. */
	FBRHitResponse HandleBullet(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM);
	/** A blast front reached the body (primary blast + fragments). */
	void HandleBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS);

	/** The whole wound pipeline WITHOUT publishing (tests, Monte Carlo). EntryW / EntryN on the physics body surface. */
	bool ComputeWound(const FVector& EntryW, const FVector& EntryN, FName EntryBone, const FVector& DirW, float SpeedMs, float MassKg,
	                  const FBRCartridgeDef& Cart, FName Weapon, uint32 RollSeed, FBRWoundResult& Out);
	/** Publishes a computed wound (OnWound -> vitals / incap / death). */
	void Apply(FBRWoundResult& R);
	/** LEAD wave 7 contract (W7 SLICE implements it in Human/BRWoundBlade.cpp): a blade cut / stab -> the structures the
	 *  edge crossed (incised wound: skin, fat, muscle, vessels, nerves, bone notch / cut, organs), bleeds and incap inputs.
	 *  HitBone = the body the edge first touched. Not published: call Apply(Out) to publish. */
	bool ComputeBladeWound(const struct FBRBladeCut& Cut, FName HitBone, FBRWoundResult& Out);

	/** Cartridge for a bullet (cartridges.json match, or a generic FMJ built from its mass / diameter). */
	static FBRCartridgeDef CartridgeFor(float MassKg, float DiameterM, float SpeedMs);

	const FBRAnatomyModel& GetAnatomy();
	ABRHumanTarget* GetTarget() const;
	UBRVitalsComponent* GetVitals() const;
	float GetHeightCm() const { return HeightCm; }
	FName SegmentOf(FName Bone) const;
	/** Hull of the physics bodies along a ray from P (on / inside the body): exit distance (cm) of the contiguous body
	 *  interval, its outward normal and bone. */
	float HullExit(const FVector& P, const FVector& Dir, float MaxCm, FName& OutBone, FVector& OutN) const;

	TArray<FBRWoundEvent> History;
	FString LastSummary;
	uint32 TargetSeed = 1;
	float Resolve = 1.f;

private:
	void EnsureAnatomy();
	/** Fits the vertebral column (and paravertebral structures) to this body's back surface and the sternum to its front:
	 *  rigs place their spine bones at different depths, the anatomy must sit at anatomical depth under THIS skin. */
	void FitToHull();
	bool bHullFitted = false;
	TMap<FName, float> SeverRadiusCm;   // sever bone -> stump cap radius (variants.json sever.<joint>.capRadiusCm), read once
	FString FitLog;
	void BuildLeg(const FVector& O, const FVector& Dir, float S0, float Len, bool bEntryLayers, bool bExitLayers, FName SegIn, FName SegOut,
	              float FatIn, float FatOut, TArray<FBRChannelPiece>& Out) const;
	FBRAnatomyModel Anatomy;
	float HeightCm = 178.f, Bmi = 23.f;
};

UCLASS()
class BALLISTICRANGEUE_API UBRHumanBehaviour : public UBRBehaviour
{
	GENERATED_BODY()
public:
	UBRHumanBehaviour();
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) override;
	virtual void OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS) override;
private:
	UBRWoundComponent* Wound();
};
