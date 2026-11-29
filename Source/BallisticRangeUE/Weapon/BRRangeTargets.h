// BRRangeTargets.h — the 16 range targets of Range_Structures as gameplay objects (weapons agent).
// Port of range/range_target.gd: steel plates hang on chains and swing (damped pendulum about the bar + twist about
// the chains) from the bullet's transferred momentum; paper targets collect holes.
//
// The plates are the procedural "P_Targets_*" StaticMeshActors built by ue_scripts/range/build_structures.py (meshes
// in /Game/Range/Content/Dump/proc_Targets). They are bound at runtime by geometry: the smallest proc_Targets mesh
// actor whose bounds contain a target centre (table below = ue_scripts/range/dump/targets.json). Steel plates are
// switched to Movable on first bind so they can swing.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRRangeTargets.generated.h"

class UPrimitiveComponent;
class UStaticMeshComponent;
class USceneComponent;

USTRUCT(BlueprintType)
struct FBRTargetHit
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Targets") int32 TargetIndex = INDEX_NONE;
	UPROPERTY(BlueprintReadOnly, Category = "Targets") FString Id;
	UPROPERTY(BlueprintReadOnly, Category = "Targets") FString Label;
	UPROPERTY(BlueprintReadOnly, Category = "Targets") bool bSteel = false;
	/** Hit position on the face, m from the centre: U right (seen from the shooter), V up. */
	UPROPERTY(BlueprintReadOnly, Category = "Targets") float U = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Targets") float V = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Targets") float DistanceM = 0.0f;
};

UCLASS()
class BALLISTICRANGEUE_API UBRTargetSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	struct FTarget
	{
		FString Id;
		bool bSteel = true;
		FVector CenterCm = FVector::ZeroVector;   // face centre at rest
		float W = 0.3f, H = 0.3f;                 // m
		FVector Normal = FVector(-1, 0, 0);       // horizontal face normal, toward the shooter
		// runtime
		TWeakObjectPtr<UStaticMeshComponent> Plate;
		FTransform PlateRest;
		FVector PivotCm = FVector::ZeroVector;
		float Lp = 0.5f, Ix = 1, Iy = 1, Kx = 1, Ky = 1, Wx = 1, Wy = 1;
		FVector4 Swing = FVector4(0, 0, 0, 0);   // angle_x, omega_x, angle_y, omega_y (rad, rad/s)
		float ThickCm = 0.95f;                   // AR500 3/8" (1/2" >= 1000 m), paper on card 0.3 (COVERAGE: momentum)
		int32 Hits = 0;
		float DistanceM() const { return CenterCm.X / 100.0f; }
		FString Label() const;
		/** Godot target frame in UE world: R (plate +X, shooter's right), U (up), F (= Normal, plate +Z). */
		void Frame(FVector& R, FVector& U, FVector& F) const;
	};

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRTargetSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }

	/** Finds the plate actors (idempotent; re-binds if the level was reloaded). Returns the number bound. */
	UFUNCTION(BlueprintCallable, Category = "Targets")
	int32 BindTargets();

	/** Target struck by a trace hit on Component at PointCm (or INDEX_NONE). Component may be the plate's damageable
	 *  replacement (UDynamicMeshComponent the destruction pipeline put on the plate's actor) - COVERAGE wave 3. */
	int32 FindTarget(const UPrimitiveComponent* Component, const FVector& PointCm);
	/** COVERAGE (wave 3): the plate component of a target, or its damageable replacement on the plate's actor. */
	bool IsTargetComponent(const UPrimitiveComponent* Component) const;
	/** COVERAGE (wave 3): index of the target whose plate (or replacement) is Component, else INDEX_NONE (no geometry test). */
	int32 TargetOfComponent(const UPrimitiveComponent* Component) const;

	/**
	 * Visual / physical response (range_target.gd register_hit): steel swings from the transferred momentum and gets a
	 * lead splash decal, paper gets a hole. Returns the hit description (face u/v, label).
	 */
	FBRTargetHit RegisterHit(int32 Index, const FVector& PointCm, const FVector& Dir, float EnergyJ, float DiameterM);

	/** W6 MODES: a bullet mark (lead splash / hole) on any component, cleared with the other marks by ResetTargets (key H).
	 *  FaceNormal points out of the face towards the shooter; DiameterM = the bullet's calibre. */
	void AddMark(USceneComponent* Attach, const FVector& PointCm, const FVector& FaceNormal, float DiameterM, bool bSteel);

	/** Stops all swings and removes the marks (key H). */
	UFUNCTION(BlueprintCallable, Category = "Targets")
	void ResetTargets();

	/** For tests / UI: one line per target with its bound plate actor. */
	UFUNCTION(BlueprintCallable, Category = "Targets")
	FString DescribeTargets();

	const TArray<FTarget>& GetTargets() const { return Targets; }

private:
	void EnsureTable();
	void ApplySwing(FTarget& T);
	/** Damageable replacements of the plate (dynamic-mesh components on the plate's actor) follow its swing. */
	void MoveReplacements(const FTarget& T, const FTransform& PlateXf) const;

	TArray<FTarget> Targets;
	TArray<TWeakObjectPtr<class UDecalComponent>> Marks;
	bool bBound = false;
};
