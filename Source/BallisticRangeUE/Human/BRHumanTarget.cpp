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
#include "HAL/IConsoleManager.h"   // W11 STUTTER
#include "TimerManager.h"   // W12 STUTTER

// W11 STUTTER: the 13 Leader-Pose sections take the body's bounds instead of computing their own every frame (Insights,
// wave 11 baseline: "Calc SkelMesh Bounds" 359 calls / 1.4 ms per frame with 7 humans). 0 = each section its own (old).
static TAutoConsoleVariable<int32> CVarHumanLeaderBounds(TEXT("br.human.LeaderBounds"), 1,
	TEXT("W11 STUTTER: 1 = human sections use the body's (leader's) bounds (cheaper, read at spawn); 0 = each section computes its own."));

// W12 STUTTER (2nd pass): set by the staggered BeginPlay around BuildFromVariant: the 13 modular sections (~31 ms of the
// first half) are collected here instead of registered, and the build step registers them over the next frames.
static bool GBRHumanDeferSections = false;
static TArray<TSharedPtr<FJsonObject>> GBRHumanDeferredSections;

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

// W12 STUTTER: a staggered key-H respawn (UBRSpawnSubsystem::PumpPendingRespawns sets the flag) builds the body + 13 sections
// in the spawn frame and the area components (wound, vitals, body physics, brain, slice, blood, gore, MetaHuman face, face,
// voice) in the NEXT frame, hidden until complete: one human was a 45-60 ms frame (Insights: MH face register 14.6, wound
// 6.8, vitals 4.0, sections ~31). br.human.SplitSpawn 0 = everything in one frame (old).
bool GBRHumanSplitSpawn = false;
static TAutoConsoleVariable<int32> CVarHumanSplitSpawn(TEXT("br.human.SplitSpawn"), 1,
	TEXT("W12 STUTTER: 1 = staggered respawns build a human over two frames (body + sections, then the area components; hidden until done); 0 = one frame."));

// W12 STUTTER (2nd pass): the area components came all in the frame after the body: 23-40 ms (windowed user-style sessions:
// key-H frames 50-80 ms). They are now created a few per frame under br.human.SplitStepMs (8 ms, at least one per frame),
// in the same order, the actor hidden until the last one; GBRHumanBuildsInFlight tells the respawn pump to wait for it
// (Data/BRSpawnSubsystem.cpp), so two humans never build in the same frame. br.human.SplitStepMs 0 = all in one frame (W12 1st pass).
int32 GBRHumanBuildsInFlight = 0;
uint64 GBRHumanBuildLastStepFrame = 0;   // (a build whose timer never fires must not hold the pump: it only waits 60 frames past this)
static TAutoConsoleVariable<float> CVarHumanSplitStepMs(TEXT("br.human.SplitStepMs"), 8.f,
	TEXT("W12 STUTTER: per-frame time budget (ms) for a staggered human's modular sections, then its area components (at least one per frame; hidden until done). 0 = sections with the body, components all in the next frame."));

struct FBRHumanBuildStep
{
	TWeakObjectPtr<ABRHumanTarget> Self;
	TArray<TSharedPtr<FJsonObject>> SectionJsons;   // first the deferred sections ...
	int32 NextSection = 0;
	TArray<UClass*> Classes;                       // ... then the area components
	int32 Next = 0;
	double BudgetS = 0.008;
};

// one frame of a staggered human's component build (re-arms itself for the next frame until the list is done)
static void BRHumanBuildStep(TSharedRef<FBRHumanBuildStep> St)
{
	ABRHumanTarget* T = St->Self.Get();
	if (!T || !IsValid(T) || !T->GetWorld())
	{
		GBRHumanBuildsInFlight = FMath::Max(0, GBRHumanBuildsInFlight - 1);   // destroyed while building
		return;
	}
	GBRHumanBuildLastStepFrame = GFrameCounter;
	const double T0 = FPlatformTime::Seconds();
	int32 N = 0;
	while (St->NextSection < St->SectionJsons.Num() && (N == 0 || FPlatformTime::Seconds() - T0 < St->BudgetS))
	{
		T->AddSectionFromJson(St->SectionJsons[St->NextSection++]);
		++N;
	}
	while (St->NextSection >= St->SectionJsons.Num() && St->Next < St->Classes.Num() && (N == 0 || FPlatformTime::Seconds() - T0 < St->BudgetS))
	{
		UClass* Cls = St->Classes[St->Next++];
		UActorComponent* C = NewObject<UActorComponent>(T, Cls, MakeUniqueObjectName(T, Cls, Cls->GetFName()));
		if (USceneComponent* Sc = Cast<USceneComponent>(C))
		{
			Sc->SetupAttachment(T->GetBody());
		}
		C->RegisterComponent();   // the actor has begun play: the component's BeginPlay runs here (as in the 1-frame split)
		T->AddInstanceComponent(C);
		++N;
	}
	if (St->NextSection < St->SectionJsons.Num() || St->Next < St->Classes.Num())
	{
		T->GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateLambda([St]() { BRHumanBuildStep(St); }));
		return;
	}
	T->SetActorHiddenInGame(false);
	GBRHumanBuildsInFlight = FMath::Max(0, GBRHumanBuildsInFlight - 1);
}

void ABRHumanTarget::BeginPlay()
{
	if (GBRHumanSplitSpawn && CVarHumanSplitSpawn.GetValueOnGameThread() != 0 && GetWorld())
	{
		GBRHumanSplitSpawn = false;
		const float StepMs = CVarHumanSplitStepMs.GetValueOnGameThread();
		GBRHumanDeferredSections.Reset();
		GBRHumanDeferSections = StepMs > 0.f;   // W12 STUTTER: the sections come in the build steps
		BuildFromVariant();
		GBRHumanDeferSections = false;
		TArray<TSharedPtr<FJsonObject>> SectionJsons = MoveTemp(GBRHumanDeferredSections);
		GBRHumanDeferredSections.Reset();
		SetActorHiddenInGame(true);
		Super::BeginPlay();
		TWeakObjectPtr<ABRHumanTarget> Self(this);
		if (StepMs <= 0.f)
		{
			GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateLambda([Self]()
			{
				if (ABRHumanTarget* T = Self.Get())
				{
					T->CreateAreaComponents();   // registered after BeginPlay: each component's BeginPlay runs in RegisterComponent
					T->SetActorHiddenInGame(false);
				}
			}));
			return;
		}
		// the component class list, resolved once (same lookup as CreateAreaComponents)
		TArray<UClass*> Classes;
		const TSharedPtr<FJsonObject> H = HumanFile(TEXT("human.json"));
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (H.IsValid() && H->TryGetArrayField(TEXT("components"), List))
		{
			for (const TSharedPtr<FJsonValue>& E : *List)
			{
				const FString ClassName = E.IsValid() ? E->AsString() : FString();
				UClass* Cls = ClassName.IsEmpty() ? nullptr : FindFirstObject<UClass>(*ClassName, EFindFirstObjectOptions::NativeFirst);
				if (!Cls)
				{
					Cls = FindFirstObject<UClass>(*(TEXT("U") + ClassName), EFindFirstObjectOptions::NativeFirst);
				}
				if (Cls && Cls->IsChildOf(UActorComponent::StaticClass()))
				{
					Classes.Add(Cls);
				}
			}
		}
		++GBRHumanBuildsInFlight;
		GBRHumanBuildLastStepFrame = GFrameCounter;
		TSharedRef<FBRHumanBuildStep> St = MakeShared<FBRHumanBuildStep>();
		St->Self = Self;
		St->SectionJsons = MoveTemp(SectionJsons);
		St->Classes = MoveTemp(Classes);
		St->BudgetS = StepMs / 1000.0;
		GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateLambda([St]() { BRHumanBuildStep(St); }));
		return;
	}
	GBRHumanSplitSpawn = false;
	BuildFromVariant();
	CreateAreaComponents();
	Super::BeginPlay();
}

bool ABRHumanTarget::AddSectionFromJson(const TSharedPtr<FJsonObject>& S)
{
	USkeletalMesh* M = S.IsValid() ? LoadObject<USkeletalMesh>(nullptr, *BRData::Str(S, TEXT("mesh"))) : nullptr;
	if (!M)
	{
		return false;
	}
	const FName Name(*BRData::Str(S, TEXT("name"), M->GetName()));
	USkeletalMeshComponent* C = NewObject<USkeletalMeshComponent>(this, Name);
	C->SetSkeletalMesh(M);
	BRHumanCloth::ApplyToComponent(this, Variant, C);   // W9 MHCLOTH (ADD): before RegisterComponent / BLOOD / SLICE MIDs
	C->SetupAttachment(Body);
	C->SetLeaderPoseComponent(Body);
	C->bUseBoundsFromLeaderPoseComponent = CVarHumanLeaderBounds.GetValueOnGameThread() != 0;   // W11 STUTTER
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);   // the body's physics asset takes the hits
	C->bCastDynamicShadow = true;
	C->RegisterComponent();
	AddInstanceComponent(C);
	Sections.Add(C);
	return true;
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
			if (GBRHumanDeferSections)
			{
				GBRHumanDeferredSections.Add(S);   // W12 STUTTER: the staggered build registers them in the next frames
				continue;
			}
			AddSectionFromJson(S);
		}
	}
	ApplyIdleToAnim();
	Vitals.BloodVolume0Ml = Vitals.BloodVolumeMl = BodyMassKg * (bFemale ? 65.f : 70.f);
	UE_LOG(LogBRHuman, Log, TEXT("BRHUMAN %s: variant %s, %.0f kg, %d sections%s, blood %.0f mL"), *GetName(), *Variant.ToString(), BodyMassKg,
	       Sections.Num() + (GBRHumanDeferSections ? GBRHumanDeferredSections.Num() : 0),   // W12 STUTTER: staggered ones count too
	       GBRHumanDeferSections ? TEXT(" (staggered)") : TEXT(""), Vitals.BloodVolume0Ml);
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
