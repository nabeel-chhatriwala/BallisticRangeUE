// WAVE 4: human target base (LEAD wrote it; BODYPHYS owns it now, ADD-only on the public API). See BRHumanTarget.h.
#include "Human/BRHumanTarget.h"

#include "AnimationRuntime.h"
#include "Human/BRBodyPhysConfig.h"
#include "Human/BRHumanCloth.h"   // W9 MHCLOTH (ADD): clothing.json material overrides at spawn
#include "Human/BRHumanAnim.h"
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRHuman, Log, All);

namespace
{
	TSharedPtr<FJsonObject> HumanFile(const TCHAR* Name)
	{
		return BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / Name);
	}
}

ABRHumanTarget::ABRHumanTarget()
{
	PrimaryActorTick.bCanEverTick = false;
	Body = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Body"));
	SetRootComponent(Body);
	Body->SetMobility(EComponentMobility::Movable);
	// bullets (ECC_Visibility) hit the physics-asset bodies, which follow the animation while kinematic
	Body->SetCollisionProfileName(TEXT("PhysicsActor"));
	Body->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Body->SetGenerateOverlapEvents(false);
	Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	Body->bCastDynamicShadow = true;
	// BODYPHYS: powered ragdoll. The simulated root body (pelvis) must not drag the component along, or the idle
	// animation targets would follow the physics and the standing support would vanish.
	Body->PhysicsTransformUpdateMode = EPhysicsTransformUpdateMode::ComponentTransformIsKinematic;
	Body->PrimaryComponentTick.TickGroup = TG_PrePhysics;   // the Physics Control tick follows it in the same group
	Body->bUpdateMeshWhenKinematic = true;
}

void ABRHumanTarget::ConfigureFromSpec(FName SpawnId, const TSharedPtr<FJsonObject>& InSpec)
{
	SpawnIdName = SpawnId;
	Spec = InSpec;
	Variant = FName(*BRData::Str(Spec, TEXT("shape.variant"), TEXT("m01")));
}

TSharedPtr<FJsonObject> ABRHumanTarget::GetVariantJson() const
{
	const TSharedPtr<FJsonObject> All = HumanFile(TEXT("variants.json"));
	return BRData::Obj(All, FString::Printf(TEXT("variants.%s"), *Variant.ToString()));
}

void ABRHumanTarget::BeginPlay()
{
	BuildFromVariant();
	CreateAreaComponents();
	Super::BeginPlay();
}

void ABRHumanTarget::BuildFromVariant()
{
	if (bBuilt)
	{
		return;
	}
	bBuilt = true;
	const TSharedPtr<FJsonObject> V = GetVariantJson();
	if (!V.IsValid())
	{
		UE_LOG(LogBRHuman, Warning, TEXT("BRHUMAN %s: variant '%s' not in Config/BRData/Human/variants.json"), *GetName(), *Variant.ToString());
		return;
	}
	BodyMassKg = static_cast<float>(BRData::Num(V, TEXT("massKg"), 75.0));
	bFemale = BRData::Bool(V, TEXT("female"), false);
	if (USkeletalMesh* M = LoadObject<USkeletalMesh>(nullptr, *BRData::Str(V, TEXT("body"))))
	{
		Body->SetSkeletalMesh(M);
		BRHumanCloth::ApplyToComponent(this, Variant, Body);   // W9 MHCLOTH (ADD): before BLOOD / SLICE make their MIDs
	}
	const FString PaPath = BRData::Str(V, TEXT("physicsAsset"));
	if (!PaPath.IsEmpty())
	{
		if (UPhysicsAsset* Pa = LoadObject<UPhysicsAsset>(nullptr, *PaPath))
		{
			Body->SetPhysicsAsset(Pa, true);
		}
	}
	// modular sections / clothing layers follow the body's pose
	const TArray<TSharedPtr<FJsonValue>>* Secs = nullptr;
	if (V->TryGetArrayField(TEXT("sections"), Secs))
	{
		for (const TSharedPtr<FJsonValue>& SV : *Secs)
		{
			const TSharedPtr<FJsonObject> S = SV.IsValid() ? SV->AsObject() : nullptr;
			USkeletalMesh* M = S.IsValid() ? LoadObject<USkeletalMesh>(nullptr, *BRData::Str(S, TEXT("mesh"))) : nullptr;
			if (!M)
			{
				continue;
			}
			const FName Name(*BRData::Str(S, TEXT("name"), M->GetName()));
			USkeletalMeshComponent* C = NewObject<USkeletalMeshComponent>(this, Name);
			C->SetSkeletalMesh(M);
			BRHumanCloth::ApplyToComponent(this, Variant, C);   // W9 MHCLOTH (ADD): before RegisterComponent / BLOOD / SLICE MIDs
			C->SetupAttachment(Body);
			C->SetLeaderPoseComponent(Body);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);   // the body's physics asset takes the hits
			C->bCastDynamicShadow = true;
			C->RegisterComponent();
			AddInstanceComponent(C);
			Sections.Add(C);
		}
	}
	ApplyIdleToAnim();
	Vitals.BloodVolume0Ml = Vitals.BloodVolumeMl = BodyMassKg * (bFemale ? 65.f : 70.f);
	UE_LOG(LogBRHuman, Log, TEXT("BRHUMAN %s: variant %s, %.0f kg, %d sections, blood %.0f mL"), *GetName(), *Variant.ToString(), BodyMassKg,
	       Sections.Num(), Vitals.BloodVolume0Ml);
}

void ABRHumanTarget::ApplyIdleToAnim()
{
	const TSharedPtr<FJsonObject> V = GetVariantJson();
	const FString AnimPath = V.IsValid() ? BRData::Str(V, TEXT("idleAnim")) : FString();
	// WAVE 5 MOTION: the animation-layer instance (idle + additive hit reactions + death pose, Human/BRHumanAnim) instead of a
	// single-node loop; reactions.json anim.enabled false falls back to the old single-node idle
	const FBRBodyPhysCfg& MotionCfg = BRBodyPhysCfg();
	const FString IdlePath = MotionCfg.IdleClip.IsEmpty() ? AnimPath : MotionCfg.IdleClip;
	UAnimSequence* Anim = IdlePath.IsEmpty() ? nullptr : LoadObject<UAnimSequence>(nullptr, *IdlePath);
	if (Anim && MotionCfg.bAnim)
	{
		if (Body->GetAnimationMode() != EAnimationMode::AnimationBlueprint || Body->GetAnimClass() != UBRHumanAnimInstance::StaticClass())
		{
			Body->SetAnimationMode(EAnimationMode::AnimationBlueprint);
			Body->SetAnimInstanceClass(UBRHumanAnimInstance::StaticClass());
		}
		if (!Body->GetAnimInstance())
		{
			Body->InitAnim(true);
		}
		if (UBRHumanAnimInstance* AI = Cast<UBRHumanAnimInstance>(Body->GetAnimInstance()))
		{
			// variety per body: random start offset into the loop, a small play-rate difference
			FRandomStream R(static_cast<int32>(GetTypeHash(GetFName())) ^ 0x2545F491);
			AI->SetIdle(Anim, R.FRandRange(0.f, Anim->GetPlayLength()), 1.f + R.FRandRange(-MotionCfg.IdleRateJitter, MotionCfg.IdleRateJitter));
		}
	}
	else if (Anim)
	{
		Body->PlayAnimation(Anim, true);
	}
}

void ABRHumanTarget::CreateAreaComponents()
{
	const TSharedPtr<FJsonObject> H = HumanFile(TEXT("human.json"));
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (!H.IsValid() || !H->TryGetArrayField(TEXT("components"), List))
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& E : *List)
	{
		const FString ClassName = E.IsValid() ? E->AsString() : FString();
		UClass* Cls = ClassName.IsEmpty() ? nullptr : FindFirstObject<UClass>(*ClassName, EFindFirstObjectOptions::NativeFirst);
		if (!Cls)
		{
			Cls = FindFirstObject<UClass>(*(TEXT("U") + ClassName), EFindFirstObjectOptions::NativeFirst);
		}
		if (!Cls || !Cls->IsChildOf(UActorComponent::StaticClass()))
		{
			UE_LOG(LogBRHuman, Verbose, TEXT("BRHUMAN component class '%s' not found (area not built yet?)"), *ClassName);
			continue;
		}
		UActorComponent* C = NewObject<UActorComponent>(this, Cls, MakeUniqueObjectName(this, Cls, Cls->GetFName()));
		if (USceneComponent* Sc = Cast<USceneComponent>(C))
		{
			Sc->SetupAttachment(Body);
		}
		C->RegisterComponent();
		AddInstanceComponent(C);
	}
}

USkeletalMeshComponent* ABRHumanTarget::FindSection(FName Name) const
{
	for (USkeletalMeshComponent* S : Sections)
	{
		if (S && S->GetFName() == Name)
		{
			return S;
		}
	}
	return nullptr;
}

FVector ABRHumanTarget::WorldToRefPose(FName Bone, const FVector& World) const
{
	const USkinnedAsset* Asset = Body ? Body->GetSkinnedAsset() : nullptr;
	const int32 Bi = Asset ? Body->GetBoneIndex(Bone) : INDEX_NONE;
	if (Bi == INDEX_NONE)
	{
		return Body ? Body->GetComponentTransform().InverseTransformPosition(World) : World;
	}
	const FVector Local = Body->GetBoneTransform(Bi).InverseTransformPosition(World);   // bone space now
	return FAnimationRuntime::GetComponentSpaceTransformRefPose(Asset->GetRefSkeleton(), Bi).TransformPosition(Local);
}

FVector ABRHumanTarget::RefPoseToWorld(FName Bone, const FVector& RefPose) const
{
	const USkinnedAsset* Asset = Body ? Body->GetSkinnedAsset() : nullptr;
	const int32 Bi = Asset ? Body->GetBoneIndex(Bone) : INDEX_NONE;
	if (Bi == INDEX_NONE)
	{
		return Body ? Body->GetComponentTransform().TransformPosition(RefPose) : RefPose;
	}
	const FVector Local = FAnimationRuntime::GetComponentSpaceTransformRefPose(Asset->GetRefSkeleton(), Bi).InverseTransformPosition(RefPose);
	return Body->GetBoneTransform(Bi).TransformPosition(Local);
}

FName ABRHumanTarget::NearestBone(const FVector& World) const
{
	if (!Body)
	{
		return NAME_None;
	}
	const FName B = Body->FindClosestBone(World, nullptr, 0.f, true);
	return B != NAME_None ? B : Body->FindClosestBone(World);
}

FName ABRHumanTarget::BodyBoneFor(FName Bone) const
{
	const UPhysicsAsset* Pa = Body ? Body->GetPhysicsAsset() : nullptr;
	const USkinnedAsset* Asset = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!Pa || !Asset)
	{
		return Bone;
	}
	const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
	int32 Bi = Bone.IsNone() ? INDEX_NONE : RS.FindBoneIndex(Bone);
	while (Bi != INDEX_NONE)
	{
		const FName N = RS.GetBoneName(Bi);
		if (Pa->FindBodyIndex(N) != INDEX_NONE)
		{
			return N;
		}
		Bi = RS.GetParentIndex(Bi);
	}
	for (const USkeletalBodySetup* Bs : Pa->SkeletalBodySetups)
	{
		if (Bs)
		{
			return Bs->BoneName;   // first body (root) as the fallback
		}
	}
	return Bone;
}

FVector ABRHumanTarget::GetBodyCenterOfMass(FVector* OutVelocity, float* OutMassKg) const
{
	double M = 0.0;
	FVector P = FVector::ZeroVector, V = FVector::ZeroVector;
	if (Body)
	{
		for (const FBodyInstance* Bi : Body->Bodies)
		{
			if (Bi && Bi->IsValidBodyInstance())
			{
				const float Mi = Bi->GetBodyMass();
				M += Mi;
				P += Bi->GetCOMPosition() * Mi;
				V += Bi->GetUnrealWorldVelocity() * Mi;
			}
		}
	}
	if (M <= 0.0)
	{
		if (OutVelocity) *OutVelocity = FVector::ZeroVector;
		if (OutMassKg) *OutMassKg = 0.f;
		return GetActorLocation();
	}
	if (OutVelocity) *OutVelocity = V / M;
	if (OutMassKg) *OutMassKg = static_cast<float>(M);
	return P / M;
}

FVector ABRHumanTarget::GetPelvisLocation() const
{
	const FName Root = BodyBoneFor(TEXT("pelvis"));
	const FBodyInstance* Bi = Body ? Body->GetBodyInstance(Root) : nullptr;
	return Bi ? Bi->GetUnrealWorldTransform().GetLocation() : GetActorLocation();
}

void ABRHumanTarget::PublishWound(const FBRWoundEvent& W)
{
	UE_LOG(LogBRHuman, Log, TEXT("BRHUMAN wound %s #%d %s %s->%s %.0f m/s exit %.0f dep %.0f J segs %d bleeds %d cns %d psych %d sever %s"),
	       *GetName(), W.Id, *W.Weapon.ToString(), *W.EntryBone.ToString(), W.bExit ? *W.ExitBone.ToString() : TEXT("-"), W.ImpactSpeedMs,
	       W.ExitSpeedMs, W.DepositedJ, W.Channel.Num(), W.Bleeds.Num(), W.bCNS ? 1 : 0, W.bPsychStop ? 1 : 0, *W.SeverJoint.ToString());
	OnWound.Broadcast(W);
}

void ABRHumanTarget::PublishIncap(FName Cause, bool bInstant)
{
	UE_LOG(LogBRHuman, Log, TEXT("BRHUMAN incap %s cause %s instant %d"), *GetName(), *Cause.ToString(), bInstant ? 1 : 0);
	OnIncap.Broadcast(Cause, bInstant);
}

void ABRHumanTarget::PublishDeath()
{
	UE_LOG(LogBRHuman, Log, TEXT("BRHUMAN death %s"), *GetName());
	OnDeath.Broadcast();
}
