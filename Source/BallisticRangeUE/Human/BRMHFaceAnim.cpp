// BRMHFaceAnim.cpp — W9 MHRIG (owner). See BRMHFaceAnim.h.
#include "Human/BRMHFaceAnim.h"

#include "AnimationRuntime.h"
#include "Animation/AnimCurveTypes.h"
#include "Animation/AnimCurveUtils.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"

int32 UBRMHFaceAnimInstance::SetSource(USkeletalMeshComponent* InBody, const FTransform& AlignCS)
{
	Source = InBody;
	FaceToBody.Reset();
	PreOffset.Reset();
	MappedCount = 0;
	const USkeletalMeshComponent* Face = GetSkelMeshComponent();
	const USkinnedAsset* FA = Face ? Face->GetSkinnedAsset() : nullptr;
	const USkinnedAsset* BA = InBody ? InBody->GetSkinnedAsset() : nullptr;
	FaceAsset = FA;
	SourceAsset = BA;
	if (!FA || !BA)
	{
		return 0;
	}
	const FReferenceSkeleton& FR = FA->GetRefSkeleton();
	const FReferenceSkeleton& BR = BA->GetRefSkeleton();
	const int32 N = FR.GetNum();
	FaceToBody.Init(INDEX_NONE, N);
	PreOffset.Init(FTransform::Identity, N);
	for (int32 i = 0; i < N; ++i)
	{
		const int32 Bi = BR.FindBoneIndex(FR.GetBoneName(i));
		if (Bi == INDEX_NONE)
		{
			continue;
		}
		const FTransform FaceRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(FR, i);
		const FTransform BodyRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(BR, Bi);
		// FaceCS = FaceRef * Align * inv(BodyRef) * BodyCS  (UE order: left transform applied first)
		PreOffset[i] = FaceRef * AlignCS * BodyRef.Inverse();
		FaceToBody[i] = Bi;
		++MappedCount;
	}
	return MappedCount;
}

void UBRMHFaceAnimInstance::SetCurves(const TArray<FName>& Names, const TArray<float>& Values)
{
	CurveNames = Names;
	CurveValues = Values;
	CurveValues.SetNumZeroed(CurveNames.Num());
}

void UBRMHFaceAnimInstance::ClearCurves()
{
	CurveNames.Reset();
	CurveValues.Reset();
}

void UBRMHFaceAnimInstance::GatherForProxy(FBRMHFaceAnimProxy& P) const
{
	P.bHasPose = false;
	const USkeletalMeshComponent* Body = Source.Get();
	const USkeletalMeshComponent* Face = GetSkelMeshComponent();
	if (Body && Face && Body->IsRegistered() && Body->GetSkinnedAsset() == SourceAsset.Get() && Face->GetSkinnedAsset() == FaceAsset.Get() &&
	    FaceToBody.Num() > 0)
	{
		const TArray<FTransform>& CS = Body->GetComponentSpaceTransforms();
		// the body has not evaluated yet (zeroed transforms right after spawn): keep the reference pose this frame
		if (CS.Num() == 0 || !CS[0].IsRotationNormalized())
		{
			P.Curves.Empty();
			return;
		}
		const int32 N = FaceToBody.Num();
		P.FaceCS.SetNumUninitialized(N, EAllowShrinking::No);
		P.Mapped.SetNumZeroed(N, EAllowShrinking::No);
		for (int32 i = 0; i < N; ++i)
		{
			const int32 Bi = FaceToBody[i];
			if (Bi != INDEX_NONE && CS.IsValidIndex(Bi) && CS[Bi].IsRotationNormalized())
			{
				P.FaceCS[i] = PreOffset[i] * CS[Bi];
				P.Mapped[i] = 1;
			}
			else
			{
				P.Mapped[i] = 0;
			}
		}
		P.bHasPose = true;
	}
	const int32 Nc = FMath::Min(CurveNames.Num(), CurveValues.Num());
	P.Curves.Empty();
	if (Nc > 0)
	{
		UE::Anim::FCurveUtils::BuildUnsorted(P.Curves, Nc, [this](int32 i) { return CurveNames[i]; }, [this](int32 i) { return CurveValues[i]; });
	}
}

FAnimInstanceProxy* UBRMHFaceAnimInstance::CreateAnimInstanceProxy()
{
	return new FBRMHFaceAnimProxy(this);
}

void UBRMHFaceAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete static_cast<FBRMHFaceAnimProxy*>(InProxy);
}

void FBRMHFaceAnimProxy::PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds)
{
	FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);
	if (const UBRMHFaceAnimInstance* I = Cast<UBRMHFaceAnimInstance>(InAnimInstance))
	{
		I->GatherForProxy(*this);
	}
}

bool FBRMHFaceAnimProxy::Evaluate(FPoseContext& Output)
{
	Output.ResetToRefPose();
	FCompactPose& Pose = Output.Pose;
	if (bHasPose)
	{
		const FBoneContainer& Req = Pose.GetBoneContainer();
		// component-space pose of the required bones (parents come before children in the compact pose)
		TArray<FTransform, TInlineAllocator<256>> CS;
		CS.SetNumUninitialized(Pose.GetNumBones());
		for (const FCompactPoseBoneIndex B : Pose.ForEachBoneIndex())
		{
			const int32 Mi = Req.MakeMeshPoseIndex(B).GetInt();
			const FCompactPoseBoneIndex Parent = Req.GetParentBoneIndex(B);
			const FTransform ParentCS = Parent != INDEX_NONE ? CS[Parent.GetInt()] : FTransform::Identity;
			if (Mapped.IsValidIndex(Mi) && Mapped[Mi])
			{
				CS[B.GetInt()] = FaceCS[Mi];
				Pose[B] = Parent != INDEX_NONE ? FaceCS[Mi].GetRelativeTransform(ParentCS) : FaceCS[Mi];
				Pose[B].NormalizeRotation();
			}
			else
			{
				CS[B.GetInt()] = Pose[B] * ParentCS;   // reference local (RigLogic drives the FACIAL_* joints afterwards)
			}
		}
	}
	if (Curves.Num() > 0)
	{
		Output.Curve.CopyFrom(Curves);
	}
	return true;
}
