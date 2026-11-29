// BRMHFaceAnim.h — W9 MHRIG (owner). Native anim instance of the MetaHuman face skeletal mesh on a BR human.
//
// Replaces the MetaHuman face AnimBP's "Copy Pose From Mesh" + "ARKit / Live Link" layer with a custom proxy:
//   - PreUpdate (game thread): reads the BR body's final component-space pose (anim + BEHAVIOR head / neck turns +
//     ragdoll blend) and maps the shared chain by bone name (root, pelvis, spine_01..05, neck_01, neck_02, head).
//     The face bone gets the body bone's DELTA from its reference pose applied to the face bone's own reference pose
//     (FaceCS = FaceRefCS * Align * inv(BodyRefCS) * BodyCS), so differing bone axes / proportions between the
//     MakeHuman-built BR skeleton and the MetaHuman face skeleton never twist the face;
//   - Evaluate (worker): reference pose for every other bone (FACIAL_* joints: RigLogic sets them in the mesh's
//     post-process AnimBP, ABP_Face_PostProcess) + the rig control curves (CTRL_expressions_*) that
//     UBRMHFaceComponent computes (ARKit mapping + direct controls). The post-process AnimBP (RigLogic) runs on top
//     and outputs the joints, the blend-shape curves and the animated-map (wrinkle / blood-flow) material curves.
#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimCurveTypes.h"
#include "BRMHFaceAnim.generated.h"

class USkeletalMeshComponent;

/** Worker-thread side of UBRMHFaceAnimInstance (copies of the game-thread data, taken in PreUpdate). */
struct FBRMHFaceAnimProxy : public FAnimInstanceProxy
{
	FBRMHFaceAnimProxy() = default;
	explicit FBRMHFaceAnimProxy(UAnimInstance* InInstance) : FAnimInstanceProxy(InInstance) {}

	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override;
	virtual bool Evaluate(FPoseContext& Output) override;

	/** Per face mesh bone: component-space target (valid where Mapped[i] != 0). */
	TArray<FTransform> FaceCS;
	TArray<uint8> Mapped;
	/** Control curves, built on the game thread in PreUpdate (CopyPoseFromMesh does the same with its source curves). */
	FBlendedHeapCurve Curves;   // heap: an FBlendedCurve (anim stack allocator) must not outlive its FMemMark
	bool bHasPose = false;
};

UCLASS(Transient, NotBlueprintable)
class BALLISTICRANGEUE_API UBRMHFaceAnimInstance : public UAnimInstance
{
	GENERATED_BODY()
public:
	/** Source = the BR body (leader pose component). AlignCS = extra offset in the body's reference component space
	 *  (translation only in practice: moves the face's reference head onto the body's). Returns the mapped bone count. */
	int32 SetSource(USkeletalMeshComponent* InBody, const FTransform& AlignCS);
	/** Curves written into the pose every evaluation until changed (names are fixed per call; values may change). */
	void SetCurves(const TArray<FName>& Names, const TArray<float>& Values);
	void ClearCurves();
	/** Body bones mapped onto the face skeleton (by name). */
	int32 GetMappedCount() const { return MappedCount; }
	USkeletalMeshComponent* GetSourceBody() const { return Source.Get(); }
	/** Game-thread copies (for the proxy). */
	void GatherForProxy(FBRMHFaceAnimProxy& P) const;

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
	virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;

	TWeakObjectPtr<USkeletalMeshComponent> Source;
	TWeakObjectPtr<const USkinnedAsset> SourceAsset;
	TWeakObjectPtr<const USkinnedAsset> FaceAsset;
	/** Per face mesh bone: body mesh bone index or INDEX_NONE. */
	TArray<int32> FaceToBody;
	/** Per face mesh bone: FaceRefCS * Align * inv(BodyRefCS). */
	TArray<FTransform> PreOffset;
	int32 MappedCount = 0;
	TArray<FName> CurveNames;
	TArray<float> CurveValues;
};
