// W4 WOUND: analytic anatomy hit map (report phase 0/1: "a per-hit ray through ordered tissues"). The prims of
// Config/BRData/Human/anatomy.json (ellipsoids / capsules, optional cortical shells, bone-relative) are re-expressed against
// THIS body's reference skeleton (scaled by height); a world ray is carried into each bone's reference pose through the
// current bone transform, so the map follows any pose (idle, ragdoll). Deterministic, asset independent, ~250 prims.
#pragma once
#include "CoreMinimal.h"
#include "Human/BRWoundData.h"

class USkeletalMeshComponent;

struct FBRAnatInterval
{
	int32 Prim = INDEX_NONE;          // INDEX_NONE: hollow interior / synthetic layer
	FName Structure;
	FName Tissue;
	FName Segment;
	float T0 = 0.f, T1 = 0.f;         // cm along the ray
	int32 Priority = 0;
	bool bWall = false;
};

class BALLISTICRANGEUE_API FBRAnatomyModel
{
public:
	/** Scaled copy of the anatomy for this skeleton (HeightCm <= 0: reference height). */
	void Build(const FBRAnatomyDef& Def, const USkeletalMeshComponent* Body, float HeightCm, int32 DataVersion, FName Variant = NAME_None);
	/** World <- -> reference-pose transforms of the prims' bones for the current pose (call before queries). */
	void UpdatePose(const USkeletalMeshComponent* Body);
	/** Every prim interval along the world ray O + t Dir, t in [0, LenCm] (unsorted). */
	void Query(const FVector& O, const FVector& Dir, float LenCm, TArray<FBRAnatInterval>& Out) const;
	/** Distance from the ray segment to the prim's surface (negative = the axis passes inside) and the t of closest approach. */
	float Gap(int32 Prim, const FVector& O, const FVector& Dir, float LenCm, float& OutT) const;
	FVector PrimWorldCenter(int32 Prim) const;
	FVector ToRef(int32 Prim, const FVector& World) const;
	bool IsBuilt() const { return Version >= 0; }

	int32 Version = -1;
	float Scale = 1.f;
	int32 Skipped = 0;
	TArray<FBRAnatPrim> Prims;        // this skeleton's reference pose (cm)
	TArray<int32> PrimXf;
	TArray<int32> XfBoneIndex;
	TArray<FTransform> XfRef, XfWorld;
	TArray<int32> XfBodyBone;         // nearest ancestor bone (or itself) with a physics body: the pose follows what bullets hit
	TArray<FTransform> XfRelToBody;   // reference-pose transform of the bone relative to that body bone
	int32 PoseFromBodies = 0, PoseFromBones = 0;
	TMap<FName, int32> FirstPrim;
};
