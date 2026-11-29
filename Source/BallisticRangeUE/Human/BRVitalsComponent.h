// W4 WOUND: UBRVitalsComponent - the physiology of one human target (report phase 2). Ticks FBRPhysioState (TG_PrePhysics),
// publishes ABRHumanTarget::Vitals every tick (semantics: ~/.cache/ue_destruction/wave4/wound/SEMANTICS.md), runs the
// delayed incapacitation clocks (O2 reserve / hypovolemia from the model, scheduled psychological stops) and death.
// Created from Config/BRData/Human/human.json "components".
#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRVitalsModel.h"
#include "BRVitalsComponent.generated.h"

class ABRHumanTarget;

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRVitalsComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRVitalsComponent();
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** WOUND: everything one wound does (leaks, pump damage, flags, instant / scheduled clocks). */
	void ApplyOutcome(const FBRWoundOutcome& O, int32 WoundId);
	/** Live leaks (external first is not guaranteed): flow per leak, for BLOOD until FBRVitals carries them. */
	const TArray<FBRLeakState>& GetLeaks() const { return Phys.Leaks; }
	const FBRPhysioState& GetPhys() const { return Phys; }
	bool IsIncapacitated() const { return bIncap; }
	bool IsDead() const { return bDead; }
	/** br.human.Vitals text. */
	FString Describe(bool bLeaks) const;
	/** (Re)initialise from the target's height / mass / sex (spawn, tests). */
	void InitPhysiology();

	/** Samples every second for br.human.Vitals history (t, V, MAP, HR, ext mL/min). */
	TArray<FVector4f> History;

private:
	ABRHumanTarget* Target() const;
	void Incapacitate(FName Cause, bool bInstant);
	void Kill(FName Cause);
	void Publish();
	void UpdateLeakHeights();

	FBRPhysioState Phys;
	bool bInit = false, bIncap = false, bDead = false;
	bool bCnsDown = false, bPsychDown = false, bStructuralDown = false, bCircFlag = false;
	bool bStandLost = false, bArmL = false, bArmR = false;
	FName CordLevel;
	int32 CordRegion = 0;
	double WakeAt = -1.0, DeathAt = -1.0;
	FName DeathCause;
	struct FPending { double At = 0.0; FName Cause; };
	TArray<FPending> Pending;
	float HistT = 0.f;
	float HeightCm = 178.f;
};
