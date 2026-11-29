#include "Weapon/BRBody.h"

#include "AnimationRuntime.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "BonePose.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Data/BRGameData.h"
#include "Weapon/BRWeaponTypes.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBody, Log, All);

namespace
{
const TCHAR* GBodyMesh = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");
const TCHAR* GDirNames[8] = {TEXT("Fwd"), TEXT("Fwd_Right"), TEXT("Right"), TEXT("Bwd_Right"), TEXT("Bwd"), TEXT("Bwd_Left"), TEXT("Left"), TEXT("Fwd_Left")};

TAutoConsoleVariable<float> CVarBodySpine(TEXT("br.body.SpineShare"), -1.0f, TEXT("Share of the aim pitch taken by the spine (rest: neck + head); < 0 = body.json / default 0.5."));
TAutoConsoleVariable<int32> CVarBodyIk(TEXT("br.body.Ik"), 1, TEXT("Body hand IK onto the third-person gun (0 = animation hands)."));

float BodyCfg(const TCHAR* Key, float Def)
{
	const TSharedPtr<FJsonObject> B = BRWeapon::BodyConfig();
	return B.IsValid() ? static_cast<float>(BRData::Num(B, Key, Def)) : Def;
}
FVector CfgV(const TCHAR* Key, const FVector& Def)
{
	const TSharedPtr<FJsonObject> B = BRWeapon::BodyConfig();
	return B.IsValid() && B->HasField(Key) ? BRData::Vec(B, Key, Def) : Def;
}

FVector PerpN(const FVector& V, const FVector& Axis)
{
	return (V - Axis * FVector::DotProduct(V, Axis)).GetSafeNormal();
}

/** Two-bone IK: elbow / knee position for shoulder S, wrist W (clamped to the reach), lengths A, B, pole hint. */
FVector SolveMid(const FVector& S, FVector& W, float A, float B, const FVector& Pole)
{
	FVector V = W - S;
	float D = V.Size();
	const float MaxD = 0.995f * (A + B);
	if (D > MaxD)
	{
		W = S + V.GetSafeNormal() * MaxD;
		V = W - S;
		D = MaxD;
	}
	D = FMath::Max(D, FMath::Abs(A - B) + 0.5f);
	const FVector Dir = V.GetSafeNormal();
	const float CosA = FMath::Clamp((A * A + D * D - B * B) / (2.0f * A * D), -1.0f, 1.0f);
	FVector P = PerpN(Pole, Dir);
	if (P.IsNearlyZero())
	{
		P = PerpN(FVector(0, 0, -1), Dir);
	}
	return S + Dir * (A * CosA) + P * (A * FMath::Sqrt(FMath::Max(0.0f, 1.0f - CosA * CosA)));
}
}

// ─── proxy (animation worker thread) ────────────────────────────────────────────────────────────────────────────────
void FBRBodyAnimProxy::PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds)
{
	FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);
	if (const UBRBodyAnimInstance* Ai = Cast<UBRBodyAnimInstance>(InAnimInstance))
	{
		In = Ai->PoseIn;
	}
}

bool FBRBodyAnimProxy::CacheBodyBones(const FBoneContainer& Bc)
{
	if (bBonesOk && CachedSerial == Bc.GetSerialNumber() && CachedAsset == Bc.GetAsset())
	{
		return true;
	}
	CachedSerial = Bc.GetSerialNumber();
	CachedAsset = Bc.GetAsset();
	bBonesOk = false;
	auto Idx = [&Bc](const TCHAR* Name) -> int32
	{
		const int32 M = Bc.GetPoseBoneIndexForBoneName(FName(Name));
		if (M == INDEX_NONE)
		{
			return -1;
		}
		const FCompactPoseBoneIndex C = Bc.MakeCompactPoseIndex(FMeshPoseBoneIndex(M));
		return C.IsValid() ? C.GetInt() : -1;
	};
	const int32 N = Bc.GetCompactPoseNumBones();
	Parent.SetNum(N);
	TArray<FTransform> Ref;
	Ref.SetNum(N);
	for (int32 I = 0; I < N; ++I)
	{
		const FCompactPoseBoneIndex Ci(I);
		Parent[I] = I == 0 ? -1 : Bc.GetParentBoneIndex(Ci).GetInt();
		Ref[I] = Bc.GetRefPoseTransform(Ci);
		if (Parent[I] >= 0)
		{
			Ref[I] = Ref[I] * Ref[Parent[I]];
		}
	}
	Pelvis = Idx(TEXT("pelvis"));
	Head = Idx(TEXT("head"));
	Spine.Reset();
	for (const TCHAR* S : {TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"), TEXT("neck_01"), TEXT("neck_02"), TEXT("head")})
	{
		Spine.Add(Idx(S));
	}
	const TCHAR* Sfx[2] = {TEXT("r"), TEXT("l")};
	for (int32 Sd = 0; Sd < 2; ++Sd)
	{
		Arm[Sd][0] = Idx(*FString::Printf(TEXT("clavicle_%s"), Sfx[Sd]));
		Arm[Sd][1] = Idx(*FString::Printf(TEXT("upperarm_%s"), Sfx[Sd]));
		Arm[Sd][2] = Idx(*FString::Printf(TEXT("lowerarm_%s"), Sfx[Sd]));
		Arm[Sd][3] = Idx(*FString::Printf(TEXT("hand_%s"), Sfx[Sd]));
		Leg[Sd][0] = Idx(*FString::Printf(TEXT("thigh_%s"), Sfx[Sd]));
		Leg[Sd][1] = Idx(*FString::Printf(TEXT("calf_%s"), Sfx[Sd]));
		Leg[Sd][2] = Idx(*FString::Printf(TEXT("foot_%s"), Sfx[Sd]));
		// palm frame in the reference pose (X wrist -> middle knuckle, Z back of the hand), relative to the hand bone
		const int32 H = Arm[Sd][3];
		const int32 Mi = Idx(*FString::Printf(TEXT("middle_01_%s"), Sfx[Sd]));
		const int32 Ix = Idx(*FString::Printf(TEXT("index_01_%s"), Sfx[Sd]));
		const int32 Pk = Idx(*FString::Printf(TEXT("pinky_01_%s"), Sfx[Sd]));
		if (H >= 0 && Mi >= 0 && Ix >= 0 && Pk >= 0)
		{
			const FVector W = Ref[H].GetLocation(), M = Ref[Mi].GetLocation();
			const FVector F = (M - W).GetSafeNormal();
			const FVector T = (Ref[Ix].GetLocation() - Ref[Pk].GetLocation()).GetSafeNormal();   // toward the thumb side
			// UE axes: right hand back = T x F, left hand back = F x T
			const FVector Bk = PerpN(Sd == 0 ? FVector::CrossProduct(T, F) : FVector::CrossProduct(F, T), F);
			const FVector Pc = W + (M - W) * 0.55f - Bk * In.PalmDepthCm;
			const FTransform Palm(FRotationMatrix::MakeFromXZ(F, Bk).ToQuat(), Pc);
			PalmOff[Sd] = Palm.GetRelativeTransform(Ref[H]);
		}
		else
		{
			PalmOff[Sd] = FTransform::Identity;
		}
	}
	bBonesOk = Pelvis >= 0 && Head >= 0 && Arm[0][3] >= 0 && Arm[1][3] >= 0 && Leg[0][2] >= 0 && Leg[1][2] >= 0;
	if (bBonesOk)
	{
		// eye point (reference pose: component axes are the actor axes)
		const FVector Eye = Ref[Head].GetLocation() + In.FwdCs * In.EyeFwdCm + In.UpCs * In.EyeUpCm;
		EyeInHead = Ref[Head].InverseTransformPosition(Eye);
	}
	return bBonesOk;
}

bool FBRBodyAnimProxy::Evaluate(FPoseContext& Output)
{
	FCompactPose& Pose = Output.Pose;
	// 1. locomotion blend
	{
		FPoseContext Tmp(Output);
		bool bFirst = true;
		for (int32 S = 0; S < In.NumSamples; ++S)
		{
			const FBRBodyPoseIn::FSample& Sm = In.Samples[S];
			if (!Sm.Seq || Sm.Weight <= 0.0f)
			{
				continue;
			}
			FAnimationPoseData Pd(Tmp);
			Sm.Seq->GetAnimationPose(Pd, FAnimExtractContext(static_cast<double>(Sm.Time), false, FDeltaTimeRecord(), true));
			for (const FCompactPoseBoneIndex I : Pose.ForEachBoneIndex())
			{
				if (bFirst)
				{
					BlendTransform<ETransformBlendMode::Overwrite>(Tmp.Pose[I], Pose[I], Sm.Weight);
				}
				else
				{
					BlendTransform<ETransformBlendMode::Accumulate>(Tmp.Pose[I], Pose[I], Sm.Weight);
				}
			}
			bFirst = false;
		}
		if (bFirst)
		{
			Output.ResetToRefPose();
		}
		else
		{
			Pose.NormalizeRotations();
		}
	}
	if (!In.bProcedural || !CacheBodyBones(Pose.GetBoneContainer()))
	{
		return true;
	}
	const int32 N = Pose.GetNumBones();
	Local.SetNum(N);
	Cs.SetNum(N);
	for (int32 I = 0; I < N; ++I)
	{
		Local[I] = Pose[FCompactPoseBoneIndex(I)];
	}
	auto Recompute = [this, N](int32 From)
	{
		for (int32 I = FMath::Max(0, From); I < N; ++I)
		{
			Cs[I] = Parent[I] >= 0 ? Local[I] * Cs[Parent[I]] : Local[I];
		}
	};
	auto SetCsRot = [this, &Recompute](int32 B, const FQuat& Q)
	{
		const FQuat Pq = Parent[B] >= 0 ? Cs[Parent[B]].GetRotation() : FQuat::Identity;
		Local[B].SetRotation((Pq.Inverse() * Q).GetNormalized());
		Recompute(B);
	};
	Recompute(0);

	// feet planted where the animation put them
	FVector FootT[2];
	FQuat FootR[2];
	for (int32 Sd = 0; Sd < 2; ++Sd)
	{
		FootT[Sd] = Cs[Leg[Sd][2]].GetLocation();
		FootR[Sd] = Cs[Leg[Sd][2]].GetRotation();
	}
	// animation hands (blend source when the IK fades in / out)
	FTransform AnimHand[2] = {Cs[Arm[0][3]], Cs[Arm[1][3]]};

	// 2. aim pitch over the spine / neck / head
	{
		FVector Axis = In.RightCs.GetSafeNormal();
		if (FVector::DotProduct(FQuat(Axis, 0.1f).RotateVector(In.FwdCs), In.UpCs) < 0.0f)
		{
			Axis = -Axis;
		}
		const float Sp = FMath::Clamp(In.SpineShare, 0.0f, 1.0f);
		const float W[8] = {Sp * 0.14f, Sp * 0.18f, Sp * 0.22f, Sp * 0.23f, Sp * 0.23f, (1.0f - Sp) * 0.35f, (1.0f - Sp) * 0.25f, (1.0f - Sp) * 0.40f};
		for (int32 K = 0; K < Spine.Num() && K < 8; ++K)
		{
			const int32 B = Spine[K];
			if (B >= 0)
			{
				SetCsRot(B, FQuat(Axis, FMath::DegreesToRadians(In.AimPitchDeg * W[K])) * Cs[B].GetRotation());
			}
		}
	}

	// 3. eye on the camera: shift the pelvis (crouch drops it), legs re-solved onto the planted feet
	if (In.bMatchEye)
	{
		const FVector Eye = Cs[Head].TransformPosition(EyeInHead);
		const FVector D = In.EyeTargetCs - Eye;
		const float Dv = FMath::Clamp(static_cast<float>(FVector::DotProduct(D, In.UpCs)), -75.0f, 12.0f);
		FVector Dh = D - In.UpCs * FVector::DotProduct(D, In.UpCs);
		if (Dh.Size() > In.MaxShiftCm)
		{
			Dh = Dh.GetSafeNormal() * In.MaxShiftCm;
		}
		const FVector Shift = Dh + In.UpCs * Dv;
		const FQuat Pq = Parent[Pelvis] >= 0 ? Cs[Parent[Pelvis]].GetRotation() : FQuat::Identity;
		Local[Pelvis].AddToTranslation(Pq.UnrotateVector(Shift));
		Recompute(Pelvis);
		for (int32 Sd = 0; Sd < 2; ++Sd)
		{
			const int32 T = Leg[Sd][0], C = Leg[Sd][1], F = Leg[Sd][2];
			if (T < 0 || C < 0)
			{
				continue;
			}
			const FVector S = Cs[T].GetLocation();
			const float A = Local[C].GetTranslation().Size(), B = Local[F].GetTranslation().Size();
			FVector W = FootT[Sd];
			const FVector KneeHint = Cs[C].GetLocation() - (S + W) * 0.5f + In.FwdCs * 4.0f;
			const FVector K = SolveMid(S, W, A, B, KneeHint);
			SetCsRot(T, FQuat::FindBetweenNormals((Cs[C].GetLocation() - S).GetSafeNormal(), (K - S).GetSafeNormal()) * Cs[T].GetRotation());
			SetCsRot(C, FQuat::FindBetweenNormals((Cs[F].GetLocation() - Cs[C].GetLocation()).GetSafeNormal(), (W - K).GetSafeNormal()) * Cs[C].GetRotation());
			SetCsRot(F, FootR[Sd]);
		}
	}

	// 4. hands on the third-person gun
	for (int32 Sd = 0; Sd < 2; ++Sd)
	{
		const bool bValid = Sd == 0 ? In.bHandR : In.bHandL;
		const float Hb = FMath::Clamp(In.HandBlend, 0.0f, 1.0f);
		if (!bValid || Hb <= 0.0f)
		{
			continue;
		}
		const int32 Cl = Arm[Sd][0], U = Arm[Sd][1], L = Arm[Sd][2], H = Arm[Sd][3];
		if (U < 0 || L < 0)
		{
			continue;
		}
		const FTransform Palm = Sd == 0 ? In.PalmR : In.PalmL;
		FTransform Target = PalmOff[Sd].Inverse() * Palm;
		Target.SetScale3D(FVector::OneVector);
		if (Hb < 1.0f)
		{
			Target = FTransform(FQuat::Slerp(AnimHand[Sd].GetRotation(), Target.GetRotation(), Hb), FMath::Lerp(AnimHand[Sd].GetLocation(), Target.GetLocation(), Hb));
		}
		const float A = Local[L].GetTranslation().Size(), B = Local[H].GetTranslation().Size();
		// out of reach: the clavicle brings the shoulder up to 8 cm toward the hand first
		if (Cl >= 0)
		{
			const FVector S0 = Cs[U].GetLocation();
			const float Deficit = FVector::Dist(S0, Target.GetLocation()) - 0.98f * (A + B);
			if (Deficit > 0.0f)
			{
				const FVector Base = Cs[Cl].GetLocation();
				const FVector S1 = S0 + (Target.GetLocation() - S0).GetSafeNormal() * FMath::Min(Deficit, 8.0f);
				SetCsRot(Cl, FQuat::FindBetweenNormals((S0 - Base).GetSafeNormal(), (S1 - Base).GetSafeNormal()) * Cs[Cl].GetRotation());
			}
		}
		const FVector S = Cs[U].GetLocation();
		FVector W = Target.GetLocation();
		const FVector E = SolveMid(S, W, A, B, Sd == 0 ? In.PoleR : In.PoleL);
		SetCsRot(U, FQuat::FindBetweenNormals((Cs[L].GetLocation() - S).GetSafeNormal(), (E - S).GetSafeNormal()) * Cs[U].GetRotation());
		SetCsRot(L, FQuat::FindBetweenNormals((Cs[H].GetLocation() - Cs[L].GetLocation()).GetSafeNormal(), (W - E).GetSafeNormal()) * Cs[L].GetRotation());
		SetCsRot(H, Target.GetRotation());
	}

	for (int32 I = 0; I < N; ++I)
	{
		Pose[FCompactPoseBoneIndex(I)] = Local[I];
	}
	return true;
}

// ─── component (game thread) ────────────────────────────────────────────────────────────────────────────────────────
UBRBodyComponent::UBRBodyComponent()
{
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	CanCharacterStepUpOn = ECB_No;
	bReceivesDecals = false;
	CastShadow = true;
	bCastDynamicShadow = true;
	bAffectDistanceFieldLighting = false;
	bAffectDynamicIndirectLighting = false;
	bVisibleInRayTracing = false;
	// the engine's first-person world-space representation: owner-no-see, drawn into the first-person sun VSM clipmap
	FirstPersonPrimitiveType = EFirstPersonPrimitiveType::WorldSpaceRepresentation;
	VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;   // never "rendered" for its owner
	bEnableUpdateRateOptimizations = false;
	bPropagateCurvesToFollowers = false;
	SetTickGroup(TG_PrePhysics);
}

bool UBRBodyComponent::LoadSet(const FString& Name, FSet& Out)
{
	auto Load = [this](const FString& Rel) -> UAnimSequence*
	{
		const FString Base = FPaths::GetCleanFilename(Rel);
		const FString Path = FString::Printf(TEXT("/Game/Characters/Mannequins/Anims/%s.%s"), *Rel, *Base);
		UAnimSequence* S = LoadObject<UAnimSequence>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (S)
		{
			Keep.Add(S);
		}
		else
		{
			UE_LOG(LogBRBody, Warning, TEXT("body: missing animation %s"), *Path);
		}
		return S;
	};
	Out.Idle = Load(FString::Printf(TEXT("%s/MF_%s_Idle_ADS"), *Name, *Name));
	for (int32 D = 0; D < 8; ++D)
	{
		Out.Walk[D] = Load(FString::Printf(TEXT("%s/Walk/MF_%s_Walk_%s"), *Name, *Name, GDirNames[D]));
		Out.Jog[D] = Load(FString::Printf(TEXT("%s/Jog/MF_%s_Jog_%s"), *Name, *Name, GDirNames[D]));
	}
	return Out.IsValid();
}

bool UBRBodyComponent::InitBody(float EyeHeightCm, float CapsuleHalfHeightCm)
{
	USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, GBodyMesh, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Mesh)
	{
		UE_LOG(LogBRBody, Warning, TEXT("body: %s not found (copy the template mannequin to /Game/Characters)"), GBodyMesh);
		return false;
	}
	FSet Rifle, Pistol;
	if (!LoadSet(TEXT("Rifle"), Rifle))
	{
		return false;
	}
	Sets.Add("rifle", Rifle);
	if (LoadSet(TEXT("Pistol"), Pistol))
	{
		Sets.Add("pistol", Pistol);
	}
	SetAnimationMode(EAnimationMode::AnimationBlueprint);
	SetAnimInstanceClass(UBRBodyAnimInstance::StaticClass());
	SetSkinnedAssetAndUpdate(Mesh, true);
	// eye height of the reference pose (mesh faces +Y, Z up) -> uniform scale so the eye sits at the camera when standing
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	const int32 H = Ref.FindBoneIndex(TEXT("head"));
	if (H == INDEX_NONE)
	{
		return false;
	}
	const FTransform HeadRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, H);
	const float EyeFwd = BodyCfg(TEXT("eyeFwdCm"), 9.0f), EyeUp = BodyCfg(TEXT("eyeUpCm"), 9.0f);
	const FVector Eye = HeadRef.GetLocation() + FVector(0.0, EyeFwd, EyeUp);
	EyeInHeadRef = HeadRef.InverseTransformPosition(Eye);
	const float Scale = FMath::Clamp(EyeHeightCm / FMath::Max(100.0f, static_cast<float>(Eye.Z)), 0.8f, 1.2f);
	SetRelativeScale3D(FVector(Scale));
	SetRelativeLocationAndRotation(FVector(0.0, 0.0, -CapsuleHalfHeightCm), FRotator(0.0, -90.0, 0.0));
	if (AActor* Owner = GetOwner())
	{
		PrimaryComponentTick.AddPrerequisite(Owner, Owner->PrimaryActorTick);   // inputs are written in the owner's tick
	}
	bReady = GetAnimInstance() != nullptr && Cast<UBRBodyAnimInstance>(GetAnimInstance()) != nullptr;
	UE_LOG(LogBRBody, Log, TEXT("body: %s, %d bones, ref eye %s -> scale %.3f, sets %d, anim instance %s"), *Mesh->GetName(), Ref.GetNum(), *Eye.ToString(), Scale,
	       Sets.Num(), bReady ? TEXT("ok") : TEXT("MISSING"));
	return bReady;
}

void UBRBodyComponent::SetThirdPerson(bool bOn)
{
	if (bThird == bOn)
	{
		return;
	}
	bThird = bOn;
	if (!bOn)
	{
		GunCorrQ = FQuat::Identity;
	}
	// the engine forces bOwnerNoSee on the first-person world-space representation; as a normal primitive the owner sees it
	SetFirstPersonPrimitiveType(bOn ? EFirstPersonPrimitiveType::None : EFirstPersonPrimitiveType::WorldSpaceRepresentation);
	SetOwnerNoSee(!bOn);
}

FVector UBRBodyComponent::GetEyeWorld() const
{
	const int32 H = GetBoneIndex(TEXT("head"));
	if (H == INDEX_NONE)
	{
		return GetComponentLocation();
	}
	return GetBoneTransform(H).TransformPosition(EyeInHeadRef);
}

void UBRBodyComponent::UpdateBody(const FInputs& In)
{
	UBRBodyAnimInstance* Ai = Cast<UBRBodyAnimInstance>(GetAnimInstance());
	if (!bReady || !Ai)
	{
		return;
	}
	const float Dt = FMath::Max(0.0f, In.Dt);
	FBRBodyPoseIn P;
	const FTransform C2W = GetComponentTransform();
	const AActor* Owner = GetOwner();
	const FRotator Yaw(0.0f, Owner ? Owner->GetActorRotation().Yaw : 0.0f, 0.0f);
	const FVector FwdW = Yaw.Vector();
	const FVector RightW = FRotationMatrix(Yaw).GetUnitAxis(EAxis::Y);
	P.FwdCs = C2W.InverseTransformVectorNoScale(FwdW).GetSafeNormal();
	P.UpCs = C2W.InverseTransformVectorNoScale(FVector::UpVector).GetSafeNormal();
	P.RightCs = C2W.InverseTransformVectorNoScale(RightW).GetSafeNormal();

	// ── locomotion: idle / walk / jog x 8 directions, one stride phase ──
	const FName SetName = In.Gun ? In.Gun->Body.AnimSet : FName("rifle");
	const FSet* S = Sets.Find(SetName);
	if (!S)
	{
		S = Sets.Find("rifle");
	}
	const FVector Vl = Yaw.UnrotateVector(In.VelocityWorld) / 100.0;   // m/s, X fwd, Y right
	const float Speed = In.bOnFloor ? static_cast<float>(Vl.Size2D()) : 0.0f;
	SmoothSpeed = FMath::FInterpTo(SmoothSpeed, Speed, Dt, 10.0f);
	if (Speed > 0.15f)
	{
		const FVector2D D(Vl.X, Vl.Y);
		SmoothDir = FMath::Lerp(SmoothDir, D.GetSafeNormal(), FMath::Clamp(Dt * 8.0f, 0.0f, 1.0f)).GetSafeNormal();
	}
	const float WalkRef = BodyCfg(TEXT("walkSpeed"), 1.5f), JogRef = BodyCfg(TEXT("jogSpeed"), 3.4f);
	const float WalkNom = BodyCfg(TEXT("walkAnimSpeed"), 1.6f), JogNom = BodyCfg(TEXT("jogAnimSpeed"), 3.6f);
	float WIdle = 1.0f, WWalk = 0.0f, WJog = 0.0f;
	if (SmoothSpeed < WalkRef)
	{
		WWalk = FMath::Clamp(SmoothSpeed / WalkRef, 0.0f, 1.0f);
		WIdle = 1.0f - WWalk;
	}
	else
	{
		WJog = FMath::Clamp((SmoothSpeed - WalkRef) / FMath::Max(0.1f, JogRef - WalkRef), 0.0f, 1.0f);
		WWalk = 1.0f - WJog;
		WIdle = 0.0f;
	}
	float Ang = FMath::RadiansToDegrees(FMath::Atan2(SmoothDir.Y, SmoothDir.X));
	if (Ang < 0.0f)
	{
		Ang += 360.0f;
	}
	const int32 D0 = FMath::FloorToInt(Ang / 45.0f) % 8, D1 = (D0 + 1) % 8;
	const float Dt1 = FMath::Frac(Ang / 45.0f), Dt0 = 1.0f - Dt1;
	auto Len = [](const UAnimSequence* A) { return A ? FMath::Max(0.1f, static_cast<float>(A->GetPlayLength())) : 1.0f; };
	if (S && S->IsValid())
	{
		const float WalkLen = Len(S->Walk[D0]), JogLen = Len(S->Jog[D0]);
		const float Cycle = FMath::Lerp(WalkNom * WalkLen, JogNom * JogLen, WJog);
		Phase = FMath::Frac(Phase + Dt * SmoothSpeed / FMath::Max(0.1f, Cycle));
		IdleT = FMath::Fmod(IdleT + Dt, Len(S->Idle));
		auto Add = [&P](const UAnimSequence* A, float T, float W)
		{
			if (A && W > 0.001f && P.NumSamples < UE_ARRAY_COUNT(P.Samples))
			{
				P.Samples[P.NumSamples++] = {A, T, W};
			}
		};
		Add(S->Idle, IdleT, WIdle);
		Add(S->Walk[D0], Phase * Len(S->Walk[D0]), WWalk * Dt0);
		Add(S->Walk[D1], Phase * Len(S->Walk[D1]), WWalk * Dt1);
		Add(S->Jog[D0], Phase * Len(S->Jog[D0]), WJog * Dt0);
		Add(S->Jog[D1], Phase * Len(S->Jog[D1]), WJog * Dt1);
		float Sum = 0.0f;
		for (int32 I = 0; I < P.NumSamples; ++I)
		{
			Sum += P.Samples[I].Weight;
		}
		for (int32 I = 0; I < P.NumSamples && Sum > 0.0f; ++I)
		{
			P.Samples[I].Weight /= Sum;
		}
	}

	// ── procedural layer ──
	P.bProcedural = true;
	P.AimPitchDeg = In.AimPitchDeg;
	const float SpineCv = CVarBodySpine.GetValueOnGameThread();
	P.SpineShare = SpineCv >= 0.0f ? SpineCv : BodyCfg(TEXT("spineShare"), 0.5f);
	P.EyeFwdCm = BodyCfg(TEXT("eyeFwdCm"), 9.0f);
	P.EyeUpCm = BodyCfg(TEXT("eyeUpCm"), 9.0f);
	P.PalmDepthCm = BodyCfg(TEXT("palmDepthCm"), 2.6f);
	P.MaxShiftCm = bThird ? TpsMaxShiftCm : BodyCfg(TEXT("maxShiftCm"), 30.0f);
	P.bMatchEye = true;
	P.EyeTargetCs = C2W.InverseTransformPosition(In.CameraWorld.GetLocation());
	const bool bOv0 = bThird && bHandOv;
	const bool bIk = CVarBodyIk.GetValueOnGameThread() != 0 && In.Gun;
	HandBlend = FMath::FInterpConstantTo(HandBlend, ((bIk || bHandOv) && (In.bHandR || In.bHandL || bHandOv)) ? 1.0f : 0.0f, Dt, 4.0f);
	P.HandBlend = HandBlend;
	P.bHandR = In.bHandR || bOv0;
	P.bHandL = In.bHandL || bOv0;
	auto PalmCs = [&C2W](const FTransform& W)
	{
		FTransform T = W.GetRelativeTransform(C2W);
		T.SetScale3D(FVector::OneVector);
		return T;
	};
	FTransform PalmRW = In.PalmRWorld, PalmLW = In.PalmLWorld;
	const bool bOv = bThird && bHandOv;
	if (bOv)
	{
		PalmRW = HandOvR;
		PalmLW = HandOvL;
	}
	if (bThird && !bOv && !GunCorrQ.IsIdentity(1e-5f))
	{
		// W7 TPS: the gun was turned toward the crosshair point about the grip; the hands ride with it
		auto Rot = [this](FTransform& T)
		{
			T.SetLocation(GunCorrPivot + GunCorrQ.RotateVector(T.GetLocation() - GunCorrPivot));
			T.SetRotation((GunCorrQ * T.GetRotation()).GetNormalized());
		};
		Rot(PalmRW);
		Rot(PalmLW);
	}
	P.PalmR = PalmCs(PalmRW);
	P.PalmL = PalmCs(PalmLW);
	// elbow hints (actor axes: fwd, right, up): rifles = firing elbow out + down, support elbow under the gun; pistol =
	// isosceles (both elbows down, slightly out)
	const bool bPistol = SetName == FName("pistol");
	const FVector PoleRA = CfgV(bPistol ? TEXT("poleRPistol") : TEXT("poleR"), bPistol ? FVector(-0.2, 0.5, -1.0) : FVector(-0.3, 0.8, -0.6));
	const FVector PoleLA = CfgV(bPistol ? TEXT("poleLPistol") : TEXT("poleL"), bPistol ? FVector(-0.2, -0.5, -1.0) : FVector(-0.1, -0.35, -1.0));
	auto ActorDirToCs = [&](const FVector& A) { return (P.FwdCs * A.X + P.RightCs * A.Y + P.UpCs * A.Z).GetSafeNormal(); };
	P.PoleR = ActorDirToCs(PoleRA);
	P.PoleL = ActorDirToCs(PoleLA);
	Ai->PoseIn = P;
}
