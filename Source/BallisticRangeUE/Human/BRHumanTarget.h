// WAVE 4: a human target (realistic generated body; fictional). LEAD wrote this base; BODYPHYS owns BRHumanTarget.{h,cpp}
// afterwards and may ADD members (keep this public API; board note for changes).
//
// Spawned through the data-driven core (Config/BRData/Spawnables/human/*.json):
//   {"id": "human_m01", "shape": {"type": "class", "class": "BRHumanTarget", "variant": "m01"},
//    "behaviours": ["human"], "destructible": false, "tags": ["BRHuman"], "material": "human_tissue"}
// The variant (Config/BRData/Human/variants.json, filled by HUMANASSET) names the skeletal meshes (body + modular
// sections / clothing, Leader Pose), physics asset, anim, masses. Each area's logic lives in its own component, created
// from Config/BRData/Human/human.json "components" (class names, e.g. ["BRWoundComponent", "BRVitalsComponent",
// "BRBodyPhysComponent", "BRBloodComponent", "BRGoreComponent"]) so the areas never include each other's headers: they
// talk through this actor (vitals, delegates, bind-pose helpers). Bullet hits arrive through the "human" behaviour
// (WOUND) via UBRSpawnSubsystem::DispatchBulletHit; key H respawns spawned actors (fresh target).
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Data/BRSpawnSubsystem.h"
#include "Human/BRHumanTypes.h"
#include "BRHumanTarget.generated.h"

class USkeletalMeshComponent;
class USkeletalMesh;
class FJsonObject;

UCLASS()
class BALLISTICRANGEUE_API ABRHumanTarget : public AActor, public IBRSpawnConfigurable
{
	GENERATED_BODY()
public:
	ABRHumanTarget();

	// IBRSpawnConfigurable
	virtual void ConfigureFromSpec(FName SpawnId, const TSharedPtr<FJsonObject>& Spec) override;
	virtual void BeginPlay() override;

	/** The skin body (leader pose); every other section follows it. */
	USkeletalMeshComponent* GetBody() const { return Body; }
	/** Modular sections / clothing layers (Leader Pose followers), by name from variants.json. */
	const TArray<TObjectPtr<USkeletalMeshComponent>>& GetSections() const { return Sections; }
	/** W12 STUTTER: creates + registers one modular section (variants.json "sections" entry); used by BuildFromVariant and the staggered build. */
	bool AddSectionFromJson(const TSharedPtr<FJsonObject>& S);
	USkeletalMeshComponent* FindSection(FName Name) const;
	FName GetVariant() const { return Variant; }
	const TSharedPtr<FJsonObject>& GetSpec() const { return Spec; }
	/** Variant entry of Config/BRData/Human/variants.json (null if missing). */
	TSharedPtr<FJsonObject> GetVariantJson() const;
	float GetBodyMassKg() const { return BodyMassKg; }
	bool IsFemale() const { return bFemale; }

	/** World point on Bone now -> the same material point in reference (bind) pose component space (mask splats). */
	FVector WorldToRefPose(FName Bone, const FVector& World) const;
	FVector RefPoseToWorld(FName Bone, const FVector& RefPose) const;
	/** Nearest simulated / skinned bone to a world point (physics-asset body bones first). */
	FName NearestBone(const FVector& World) const;

	// BODYPHYS additions (WAVE 4): the body is an always-on powered ragdoll (UBRBodyPhysComponent). The actor / Body
	// component stays where it was spawned (PhysicsTransformUpdateMode = ComponentTransformIsKinematic: the idle
	// animation targets are relative to it); the simulated pelvis is what moves, so use these for "where is the body".
	/** Nearest ancestor bone (inclusive) that owns a physics-asset body (pelvis if none). */
	FName BodyBoneFor(FName Bone) const;
	/** Mass-weighted centre of mass of the physics bodies (world cm); optional velocity (cm/s) and total mass (kg). */
	FVector GetBodyCenterOfMass(FVector* OutVelocity = nullptr, float* OutMassKg = nullptr) const;
	/** World location of the pelvis body (the body's root; the actor location is the spawn point). */
	FVector GetPelvisLocation() const;

	// shared state: WOUND's physiology writes Vitals every tick; everyone reads it
	FBRVitals Vitals;
	int32 NextWoundId = 1;
	FBROnHumanWound OnWound;
	FBROnHumanIncap OnIncap;
	FBROnHumanDeath OnDeath;
	FBROnHumanSever OnSever;

	/** Broadcast helpers (WOUND / GORE call these; they also log a BRHUMAN line). */
	void PublishWound(const FBRWoundEvent& W);
	void PublishIncap(FName Cause, bool bInstant);
	void PublishDeath();

	/** W8 BEHAVIOR: (re)applies the idle loop to the body's UBRHumanAnimInstance (variant idle, per-body start offset / rate).
	 *  Called at build time and again if the anim instance was re-created. */
	void ApplyIdleToAnim();

protected:
	void BuildFromVariant();
	void CreateAreaComponents();

	UPROPERTY(VisibleAnywhere) TObjectPtr<USkeletalMeshComponent> Body;
	UPROPERTY(Transient) TArray<TObjectPtr<USkeletalMeshComponent>> Sections;
	FName SpawnIdName;
	FName Variant;
	TSharedPtr<FJsonObject> Spec;
	float BodyMassKg = 75.f;
	bool bFemale = false;
	bool bBuilt = false;
};
