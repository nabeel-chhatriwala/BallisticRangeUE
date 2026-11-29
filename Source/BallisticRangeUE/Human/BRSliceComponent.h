// W7 SLICE: UBRSliceComponent - cutting a human at an arbitrary blade sheet (wound physiology via UBRWoundComponent::
// ComputeBladeWound, visible cut, severed piece, innards). Created from Config/BRData/Human/human.json "components".
// Data: Config/BRData/Human/slice.json. Test: br.slice.Cut <bone[@0..1]|x,y,z> <kesa|yoko|vertical|thrust> [speed=] [energy=] [target=].
#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Human/BRGoreMesh.h"
#include "Human/BRSlice.h"
#include "BRSliceComponent.generated.h"

class USkeletalMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UDynamicMeshComponent;
class UPrimitiveComponent;
class USkeletalMesh;
struct FBRWoundResult;

struct FBRBladeCut;
struct FBRBladeCutResult;
class ABRHumanTarget;

UCLASS(ClassGroup = (BRHuman), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRSliceComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRSliceComponent();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Game thread. HitBone = the bone the edge first touched. Fills Out; publishes the wound (vitals, bleeds, incapacitation). */
	bool ApplyBladeCut(const FBRBladeCut& Cut, FName HitBone, FBRBladeCutResult& Out);

	ABRHumanTarget* GetTarget() const;
	int32 NumCuts() const { return Cuts; }
	FString Describe() const;
	static void GetAll(UWorld* World, TArray<UBRSliceComponent*>& Out);

	/** Last cut's visual timings (tests). */
	float LastVisualStartMs = 0.f, LastVisualFinishMs = 0.f, LastWorkerMs = 0.f;
	/** Tests: world centre of the last severed piece (Which 0) or the last cap (1). */
	bool GetDebugPoint(int32 Which, FVector& Out) const;
	void GetDebugCap(FVector& Center, FVector& FarN) const { Center = DbgCapCenter; FarN = DbgFarN; }
	int32 NumClips() const { return Clips.Num(); }
	int32 NumCapComps() const { return CapComps.Num(); }

private:
	struct FJob;
	struct FClip
	{
		TWeakObjectPtr<USkeletalMeshComponent> Comp;
		FName Bone;
		FVector PBone = FVector::ZeroVector, NBone = FVector::UpVector;   // plane in bone space; kept side = dot(x - P, N) >= 0
		int32 Slot = 0;
	};
	void GetComps(TArray<USkeletalMeshComponent*>& Out) const;
	void ReparentMaterials();
	bool StartVisual(const FBRBladeCut& Cut, const BRSlice::FBladeAnalysis& An, const FBRWoundResult& R);
	void FinishVisual(FJob& J);
	void SpawnBowel(const BRSlice::FBladeAnalysis& An, const FVector& OutDir);
	/** A cut that did not go all the way through: gaping incision insert on the skin (+ bowel coil when the bowel was opened). */
	void ShowGape(const BRSlice::FBladeAnalysis& An);
	UMaterialInstanceDynamic* MakeWetMid(UTexture* Tex, float Roughness);
	void UpdateClips();
	void ApplyClip(const FClip& C);

	int32 Cuts = 0;
	float LastCostMs = 0.f;
	TArray<FClip> Clips;
	TArray<TSharedPtr<FJob, ESPMode::ThreadSafe>> Jobs;
	TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, double>> Ignoring;
	TArray<TWeakObjectPtr<USkeletalMeshComponent>> Hidden;
	TArray<const USkeletalMesh*> PrewarmList;
	int32 PrewarmIdx = 0, PrewarmMat = 0;
	bool bReparented = false;
	TWeakObjectPtr<UPrimitiveComponent> DbgPiece;
	FVector DbgCapCenter = FVector::ZeroVector, DbgFarN = FVector::UpVector;
	double DbgUntil = 0.0, DbgNext = 0.0;
	UPROPERTY(Transient) TArray<TObjectPtr<UDynamicMeshComponent>> CapComps;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Keep;
};
