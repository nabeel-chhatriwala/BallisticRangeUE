// WAVE 4 BODYPHYS: powered ragdoll + hit reactions. See BRBodyPhysComponent.h and Config/BRData/Human/reactions.json.
//
// Physics Control facts this file relies on (read from the UE 5.8 plugin source, PhysicsControlHelpers.h /
// PhysicsControlComponentImpl.cpp): in acceleration drive mode a control's "strength" is a natural frequency in Hz
// (stiffness = (2 pi f)^2, damping = extra + 2 zeta (2 pi f)); a parent-space control's explicit target orientation is
// composed in the child's ANIMATED local frame (target = explicit * skeletal), a world-space control's explicit
// position is in the animated bone frame; ApplyControl wakes both bodies every tick while any strength / damping is
// non-zero (so a settled body needs its controls disabled to sleep).
#include "Human/BRBodyPhysComponent.h"

#include "Human/BRBodyPhysConfig.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRHumanAnim.h"
#include "Animation/AnimSequence.h"
#include "Misc/PackageName.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "PhysicsControlComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "Engine/HitResult.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "Physics/Experimental/PhysInterface_Chaos.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBodyPhys, Log, All);

// W11 MOTION (integration fix, test switch): sleep entry of a settling body. -1 = data (settle.keepDampingUntilAsleep,
// settle.wakeHoldS, both under br.human.W11Motion); 0 = old (controls off at once); bit 1 = keep the passive damping
// until every body is asleep; bit 2 = put bodies found awake right after the sleep back to sleep (>= 0.3 s)
static TAutoConsoleVariable<int32> CVarBRSettleFix(TEXT("br.human.SettleFix"), -1,
	TEXT("W11 MOTION sleep entry: -1 data, 0 old, 1 keep passive damping until asleep, 2 re-sleep awake bodies, 3 both"));
static int32 BRSettleFix() { return CVarBRSettleFix.GetValueOnGameThread(); }

namespace
{
	float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
	/** 0 -> 1 over [T0, T0 + Ramp] */
	float RampUp(double Now, double T0, float Ramp)
	{
		if (T0 < 0.0 || Now < T0) return 0.f;
		return Ramp <= 1e-4f ? 1.f : Smooth01(static_cast<float>((Now - T0) / Ramp));
	}

	// global substepping while any human body is awake (reactions.json solver.*); restored when the last one sleeps
	int32 GAwake = 0;
	int32 GSubWant = 0;   // W12 MOTION: awake bodies that need the substeps (not lying passive in Down unless solver.substepDown)
	int32 GSubOverride = -1;
	bool GSubApplied = false;
	bool GOrigSub = false;
	float GOrigSubDt = 1.f / 60.f;
	int32 GOrigSubN = 6;

	void ApplySubstepping()
	{
		const FBRBodyPhysCfg& Cf = BRBodyPhysCfg();
		UPhysicsSettings* PS = UPhysicsSettings::Get();
		if (!PS)
		{
			return;
		}
		const bool bWant = GSubWant > 0 && (GSubOverride == 1 || (GSubOverride == -1 && Cf.bGlobalSubstep));
		if (bWant)
		{
			if (!GSubApplied)
			{
				GOrigSub = PS->bSubstepping;
				GOrigSubDt = PS->MaxSubstepDeltaTime;
				GOrigSubN = PS->MaxSubsteps;
				GSubApplied = true;
				UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS substepping ON: %.0f Hz x %d max (was %d, %.4f s, %d)"), Cf.SubstepHz, Cf.MaxSubsteps,
				       GOrigSub ? 1 : 0, GOrigSubDt, GOrigSubN);
			}
			PS->bSubstepping = true;
			PS->MaxSubstepDeltaTime = 1.f / Cf.SubstepHz;
			PS->MaxSubsteps = Cf.MaxSubsteps;
		}
		else if (GSubApplied)
		{
			PS->bSubstepping = GOrigSub;
			PS->MaxSubstepDeltaTime = GOrigSubDt;
			PS->MaxSubsteps = GOrigSubN;
			GSubApplied = false;
			UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS substepping restored (%d)"), GOrigSub ? 1 : 0);
		}
	}

	FString LowerName(FName N) { return N.ToString().ToLower(); }

	// WAVE 8: A/B switch for the animated (kinematic) healthy body: -1 data (reactions.json anim.kinematic.enabled), 0 off, 1 on
	TAutoConsoleVariable<int32> CVarBpKinematic(TEXT("br.human.Kinematic"), -1,
		TEXT("-1: reactions.json anim.kinematic.enabled; 0: always-on powered ragdoll (wave 4-5 behaviour); 1: healthy humans are animation-driven, physics on hits"));
	bool BodyPhysKinematicWanted()
	{
		const int32 V = CVarBpKinematic.GetValueOnGameThread();
		return V < 0 ? BRBodyPhysCfg().bKinematicIdle : V != 0;
	}
}

const TCHAR* BRBodyModeName(EBRBodyMode M)
{
	switch (M)
	{
	case EBRBodyMode::Off: return TEXT("off");
	case EBRBodyMode::Standing: return TEXT("standing");
	case EBRBodyMode::GiveWay: return TEXT("giveway");
	case EBRBodyMode::Collapse: return TEXT("collapse");
	case EBRBodyMode::Flaccid: return TEXT("flaccid");
	case EBRBodyMode::Kneel: return TEXT("kneel");
	case EBRBodyMode::Down: return TEXT("down");
	case EBRBodyMode::Settled: return TEXT("settled");
	case EBRBodyMode::Animated: return TEXT("animated");
	}
	return TEXT("?");
}

int32 UBRBodyPhysComponent::NumAwake() { return GAwake; }

void UBRBodyPhysComponent::SetSubstepOverride(int32 InMode)
{
	GSubOverride = FMath::Clamp(InMode, -1, 1);
	ApplySubstepping();
}

UBRBodyPhysComponent::UBRBodyPhysComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	// same group as the body mesh + a prerequisite on it (Physics Control "missing bone data" pitfall, UE forum 2025)
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

const FBRBodyPhysCfg& UBRBodyPhysComponent::C() const { return BRBodyPhysCfg(); }

FBRVitals UBRBodyPhysComponent::CurVitals() const
{
	if (bVitalsOverride)
	{
		return VitalsOverride;
	}
	const ABRHumanTarget* T = Target.Get();
	return T ? T->Vitals : FBRVitals();
}

void UBRBodyPhysComponent::BeginPlay()
{
	Super::BeginPlay();
	ABRHumanTarget* T = Cast<ABRHumanTarget>(GetOwner());
	Target = T;
	Rng.Initialize(static_cast<int32>(GetTypeHash(GetOwner() ? GetOwner()->GetFName() : NAME_None)) ^ 0x5bd1e995);
	if (!T)
	{
		SetComponentTickEnabled(false);
		return;
	}
	Body = T->GetBody();
	if (USkeletalMeshComponent* B = Body.Get())
	{
		AddTickPrerequisiteComponent(B);
	}
	// WOUND (SEMANTICS.md): UBRVitalsComponent rewrites Vitals every tick in TG_PrePhysics: read them after it
	TInlineComponentArray<UActorComponent*> Comps(T);
	for (UActorComponent* Ac : Comps)
	{
		if (Ac && Ac != this && Ac->GetClass()->GetName() == TEXT("BRVitalsComponent"))
		{
			AddTickPrerequisiteComponent(Ac);
		}
	}
	T->OnWound.AddUObject(this, &UBRBodyPhysComponent::HandleWound);
	T->OnIncap.AddUObject(this, &UBRBodyPhysComponent::HandleIncap);
	T->OnDeath.AddUObject(this, &UBRBodyPhysComponent::HandleDeath);
	T->OnSever.AddUObject(this, &UBRBodyPhysComponent::HandleSever);
}

void UBRBodyPhysComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (ABRHumanTarget* T = Target.Get())
	{
		T->OnWound.RemoveAll(this);
		T->OnIncap.RemoveAll(this);
		T->OnDeath.RemoveAll(this);
		T->OnSever.RemoveAll(this);
	}
	ReleaseAwake();
	Super::EndPlay(EndPlayReason);
}

void UBRBodyPhysComponent::AcquireAwake()
{
	if (!bAwake)
	{
		bAwake = true;
		++GAwake;
		UpdateSubWant();
	}
}

void UBRBodyPhysComponent::ReleaseAwake()
{
	if (bAwake)
	{
		bAwake = false;
		GAwake = FMath::Max(0, GAwake - 1);
		UpdateSubWant();
	}
}

// W12 MOTION: physics substepping (60 Hz x 2, global: every physics object in the scene steps twice per 45-fps frame) was
// on while ANY human body was awake: 43 % of the user soak, physics wait 3.0-3.8 ms of the 17-18 ms game-thread p90 (W12
// STUTTER). An unconscious body lying passive in Down (joint damping only, no drives to keep stable, until it settles) does
// not need it: falling / powered / standing / conscious bodies keep it on. reactions.json solver.substepDown true = old.
void UBRBodyPhysComponent::UpdateSubWant()
{
	const bool bWant = bAwake && (Mode != EBRBodyMode::Down || C().bSubstepDown || Conscious(CurVitals()));
	if (bWant != bSubWant)
	{
		bSubWant = bWant;
		GSubWant = FMath::Max(0, GSubWant + (bWant ? 1 : -1));
	}
	ApplySubstepping();
}

FVector UBRBodyPhysComponent::CompAxis(int32 Which) const
{
	const USkeletalMeshComponent* B = Body.Get();
	const FQuat Q = B ? B->GetComponentQuat() : FQuat::Identity;
	const FBRBodyPhysCfg& Cf = C();
	const FVector U = Cf.Up;
	const FVector F = FwdCS;
	if (Which == 0) return Q.RotateVector(F);
	if (Which == 1) return Q.RotateVector(U);
	return Q.RotateVector(FVector::CrossProduct(U, F));   // body right (= hand_l -> hand_r for the UE5 mannequin)
}

FName UBRBodyPhysComponent::BodyBoneFor(FName Bone) const
{
	const USkeletalMeshComponent* B = Body.Get();
	const UPhysicsAsset* PA = B ? B->GetPhysicsAsset() : nullptr;
	if (!B || !PA || !B->GetSkinnedAsset() || Bone.IsNone())
	{
		return PelvisBone;
	}
	const FReferenceSkeleton& RS = B->GetSkinnedAsset()->GetRefSkeleton();
	int32 Bi = RS.FindBoneIndex(Bone);
	while (Bi != INDEX_NONE)
	{
		const FName N = RS.GetBoneName(Bi);
		if (PA->FindBodyIndex(N) != INDEX_NONE)
		{
			return N;
		}
		Bi = RS.GetParentIndex(Bi);
	}
	return PelvisBone;
}

FVector UBRBodyPhysComponent::GetCom(FVector* OutVel, float* OutMassKg) const
{
	const USkeletalMeshComponent* B = Body.Get();
	double M = 0.0;
	FVector P = FVector::ZeroVector, V = FVector::ZeroVector;
	if (B)
	{
		for (const FName& Bone : BodyBones)
		{
			if (const FBodyInstance* BI = B->GetBodyInstance(Bone))
			{
				const float Mi = BI->GetBodyMass();
				M += Mi;
				P += BI->GetCOMPosition() * Mi;
				V += BI->GetUnrealWorldVelocity() * Mi;
			}
		}
	}
	if (M > 0.0)
	{
		P /= M;
		V /= M;
	}
	if (OutVel) *OutVel = V;
	if (OutMassKg) *OutMassKg = static_cast<float>(M);
	return P;
}

// ---------------------------------------------------------------------------------------------------------------------
// setup

void UBRBodyPhysComponent::TrySetup()
{
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* B = Body.Get();
	UWorld* W = GetWorld();
	if (!T || !B || !W || !B->GetSkinnedAsset() || !B->GetPhysicsAsset() || B->Bodies.Num() == 0)
	{
		return;
	}
	const double Now = W->GetTimeSeconds();
	const FVector L = T->GetActorLocation();
	// the spawner snaps the actor to the ground after BeginPlay: wait for a stable placement
	if (SpawnT < 0.0 || !L.Equals(SpawnLoc, 0.1))
	{
		SpawnT = Now;
		SpawnLoc = L;
		return;
	}
	if (Now - SpawnT < 0.1)
	{
		return;
	}
	BuildControls();
	if (Ctls.Num() == 0)
	{
		UE_LOG(LogBRBodyPhys, Warning, TEXT("BRBODYPHYS %s: no physics-asset bodies, staying kinematic"), *T->GetName());
		SetComponentTickEnabled(false);
		return;
	}
	EnterMode(EBRBodyMode::Standing, Now, TEXT("setup"));
	AcquireAwake();
	SetupAnim();
	// WAVE 8: a healthy person is animation-driven (kinematic bodies follow the pose, bullets still hit them); the powered
	// ragdoll takes over on the first hit / collapse (EnsurePhysics) and hands back after a non-incapacitating hit
	if (BodyPhysKinematicWanted())
	{
		EnterAnimated(Now, TEXT("setup: healthy, animation-driven"));
	}
}

void UBRBodyPhysComponent::ApplyMasses()
{
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* B = Body.Get();
	const FBRBodyPhysCfg& Cf = C();
	if (!Cf.bDeLeva || !T || !B)
	{
		return;
	}
	const float Total = T->GetBodyMassKg();
	// HUMANASSET's variants are built with de Leva masses in their physics asset: keep the asset's masses (the
	// variants.json bodyMassesKg table is only applied when mass.useVariantTable is set; it disagreed with the asset
	// for m01: pelvis 0.37 vs 4.48 kg)
	const TSharedPtr<FJsonObject> VMass = BRData::Obj(T->GetVariantJson(), TEXT("bodyMassesKg"));
	if (VMass.IsValid() && !Cf.bUseVariantMassTable)
	{
		FString Info;
		double Sum = 0.0;
		for (const FName& Bone : BodyBones)
		{
			if (const FBodyInstance* BI = B->GetBodyInstance(Bone))
			{
				Info += FString::Printf(TEXT(" %s=%.2f"), *Bone.ToString(), BI->GetBodyMass());
				Sum += BI->GetBodyMass();
			}
		}
		UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s masses: physics asset (authored, %.1f kg):%s"), *T->GetName(), Sum, *Info);
		return;
	}
	if (VMass.IsValid())
	{
		FString Info;
		int32 N = 0;
		for (const FName& Bone : BodyBones)
		{
			double Kg = 0.0;
			if (VMass->TryGetNumberField(Bone.ToString(), Kg) && Kg > 0.0)
			{
				if (FBodyInstance* BI = B->GetBodyInstance(Bone))
				{
					BI->SetMassOverride(static_cast<float>(Kg), true);
					BI->UpdateMassProperties();
					Info += FString::Printf(TEXT(" %s=%.2f"), *Bone.ToString(), Kg);
					++N;
				}
			}
		}
		if (N > 0)
		{
			UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s masses from variants.json bodyMassesKg (%d of %d bodies):%s"), *T->GetName(), N, BodyBones.Num(), *Info);
			return;
		}
	}
	const TMap<FName, float>& Frac = T->IsFemale() ? Cf.SegFemale : Cf.SegMale;
	// segment (+ side) of every body, then split each segment's mass over its bodies by volume
	struct FSeg { float Vol = 0.f; TArray<int32> Bodies; };
	TMap<FString, FSeg> Segs;
	TArray<FString> KeyOf;
	TArray<float> VolOf;
	KeyOf.SetNum(BodyBones.Num());
	VolOf.SetNum(BodyBones.Num());
	for (int32 i = 0; i < BodyBones.Num(); ++i)
	{
		const FString Ln = LowerName(BodyBones[i]);
		FName Seg;
		for (const TPair<FString, FName>& P : Cf.SegmentOf)
		{
			if (Ln.StartsWith(P.Key.ToLower()))
			{
				Seg = P.Value;
				break;
			}
		}
		const FBodyInstance* BI = B->GetBodyInstance(BodyBones[i]);
		const UBodySetup* BS = BI ? BI->GetBodySetup() : nullptr;
		VolOf[i] = BS ? FMath::Max(1.f, BS->AggGeom.GetScaledVolume(FVector::OneVector)) : 1.f;
		if (Seg.IsNone() || !Frac.Contains(Seg))
		{
			continue;
		}
		// limb rows of the table are per side; trunk / head rows are one segment shared by both sides (clavicles)
		const bool bSided = Cf.SidedSegments.Contains(Seg);
		const TCHAR* Sd = !bSided ? TEXT("C") : (Ln.EndsWith(TEXT("_l")) ? TEXT("L") : (Ln.EndsWith(TEXT("_r")) ? TEXT("R") : TEXT("C")));
		KeyOf[i] = Seg.ToString() + TEXT("|") + Sd;
		FSeg& S = Segs.FindOrAdd(KeyOf[i]);
		S.Vol += VolOf[i];
		S.Bodies.Add(i);
	}
	double Assigned = 0.0;
	TArray<float> MassOf;
	MassOf.Init(0.f, BodyBones.Num());
	for (const TPair<FString, FSeg>& KV : Segs)
	{
		FString SegName, Side;
		KV.Key.Split(TEXT("|"), &SegName, &Side);
		const float F = Frac.FindRef(FName(*SegName));
		for (const int32 i : KV.Value.Bodies)
		{
			MassOf[i] = Total * F * VolOf[i] / FMath::Max(1.f, KV.Value.Vol);
			Assigned += MassOf[i];
		}
	}
	// segments the asset lacks (or bodies outside the table): renormalise so the bodies carry exactly the variant mass
	double Unassigned = 0.0;
	for (int32 i = 0; i < BodyBones.Num(); ++i)
	{
		if (MassOf[i] <= 0.f)
		{
			MassOf[i] = 0.5f;   // tiny helper bodies (twist / ball) without a table row
			Unassigned += MassOf[i];
		}
	}
	const double Scale = Assigned > 0.0 ? (Total - Unassigned) / Assigned : 1.0;
	FString Info;
	for (int32 i = 0; i < BodyBones.Num(); ++i)
	{
		if (!KeyOf[i].IsEmpty())
		{
			MassOf[i] = static_cast<float>(MassOf[i] * Scale);
		}
		if (FBodyInstance* BI = B->GetBodyInstance(BodyBones[i]))
		{
			BI->SetMassOverride(MassOf[i], true);
			BI->UpdateMassProperties();
		}
		Info += FString::Printf(TEXT(" %s=%.2f"), *BodyBones[i].ToString(), MassOf[i]);
	}
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s masses (de Leva 1996, %s %.0f kg, scale %.3f):%s"), *T->GetName(),
	       T->IsFemale() ? TEXT("female") : TEXT("male"), Total, Scale, *Info);
}

void UBRBodyPhysComponent::ApplySolverSettings()
{
	USkeletalMeshComponent* B = Body.Get();
	const FBRBodyPhysCfg& Cf = C();
	if (!B)
	{
		return;
	}
	for (const FName& Bone : BodyBones)
	{
		if (FBodyInstance* BI = B->GetBodyInstance(Bone))
		{
			if (Cf.PosIters > 0) BI->SetPositionSolverIterationCount(static_cast<uint8>(FMath::Clamp(Cf.PosIters, 1, 64)));
			if (Cf.VelIters > 0) BI->SetVelocitySolverIterationCount(static_cast<uint8>(FMath::Clamp(Cf.VelIters, 1, 64)));
			if (Cf.ProjIters > 0) BI->SetProjectionSolverIterationCount(static_cast<uint8>(FMath::Clamp(Cf.ProjIters, 1, 64)));
		}
	}
}

void UBRBodyPhysComponent::BuildControls()
{
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* B = Body.Get();
	const FBRBodyPhysCfg& Cf = C();
	UPhysicsAsset* PA = B->GetPhysicsAsset();
	const FReferenceSkeleton& RS = B->GetSkinnedAsset()->GetRefSkeleton();

	BodyBones.Reset();
	BodyParent.Reset();
	for (const USkeletalBodySetup* BS : PA->SkeletalBodySetups)
	{
		if (BS && B->GetBodyInstance(BS->BoneName))
		{
			BodyBones.Add(BS->BoneName);
		}
	}
	for (const FName& Bone : BodyBones)
	{
		int32 P = RS.GetParentIndex(RS.FindBoneIndex(Bone));
		while (P != INDEX_NONE)
		{
			const FName PN = RS.GetBoneName(P);
			if (PA->FindBodyIndex(PN) != INDEX_NONE)
			{
				BodyParent.Add(Bone, PN);
				break;
			}
			P = RS.GetParentIndex(P);
		}
	}
	auto Pick = [this, &RS](FName Want, FName Fallback) { return RS.FindBoneIndex(Want) != INDEX_NONE ? BodyBoneFor(Want) : Fallback; };
	PelvisBone = BodyBones.Num() ? BodyBones[0] : NAME_None;
	for (const FName& Bone : BodyBones)
	{
		if (!BodyParent.Contains(Bone)) { PelvisBone = Bone; break; }   // the root body
	}
	PelvisBone = Pick(Cf.PelvisBone, PelvisBone);
	ChestBone = Pick(Cf.ChestBone, PelvisBone);
	HeadBone = Pick(Cf.HeadBone, ChestBone);
	HandBone[0] = Pick(Cf.HandL, NAME_None);
	HandBone[1] = Pick(Cf.HandR, NAME_None);
	FootBone[0] = Pick(Cf.FootL, NAME_None);
	FootBone[1] = Pick(Cf.FootR, NAME_None);
	ShoulderBone[0] = Pick(Cf.ShoulderL, ChestBone);
	ShoulderBone[1] = Pick(Cf.ShoulderR, ChestBone);

	ApplyMasses();
	ApplySolverSettings();
	// WAVE 8: the asset's own body damping (restored while standing) + a no-bounce, high-friction body material
	AssetDamping.SetNum(BodyBones.Num());
	{
		FString DampInfo;
		for (int32 i = 0; i < BodyBones.Num(); ++i)
		{
			const FBodyInstance* BI = B->GetBodyInstance(BodyBones[i]);
			AssetDamping[i] = BI ? FVector2f(BI->LinearDamping, BI->AngularDamping) : FVector2f(0.01f, 0.f);
			if (i < 3) DampInfo += FString::Printf(TEXT(" %s=%.3f/%.3f"), *BodyBones[i].ToString(), AssetDamping[i].X, AssetDamping[i].Y);
		}
		UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s asset body damping (lin/ang):%s ..."), T ? *T->GetName() : TEXT("?"), *DampInfo);
	}
	ApplyContactMaterial();
	// anatomical frame: right = up x forward must point from hand_l to hand_r (idle pose), else forward is flipped
	FwdCS = Cf.Forward;
	if (!HandBone[0].IsNone() && !HandBone[1].IsNone())
	{
		const FVector D = B->GetComponentTransform().InverseTransformVectorNoScale(B->GetBoneLocation(HandBone[1]) - B->GetBoneLocation(HandBone[0]));
		if (FVector::DotProduct(D, FVector::CrossProduct(Cf.Up, Cf.Forward)) < 0.0)
		{
			FwdCS = -Cf.Forward;
			UE_LOG(LogBRBodyPhys, Warning, TEXT("BRBODYPHYS %s: skeleton.forward %s is mirrored for this mesh (hand_r on the left): using %s"),
			       T ? *T->GetName() : TEXT("?"), *Cf.Forward.ToCompactString(), *FwdCS.ToCompactString());
		}
	}

	// every body simulated, the component itself stays where the spawner put it (ComponentTransformIsKinematic in
	// ABRHumanTarget): the animation targets are relative to it, so the pelvis support really supports
	B->SetAllBodiesBelowSimulatePhysics(PelvisBone, true, true);
	B->SetAllBodiesPhysicsBlendWeight(1.f);
	B->bUpdateMeshWhenKinematic = true;
	B->WakeAllRigidBodies();

	if (!PC)
	{
		PC = NewObject<UPhysicsControlComponent>(GetOwner(), TEXT("BRBodyPhysControl"));
		PC->SetupAttachment(B);
		PC->bWarnAboutInvalidNames = false;
		PC->bShowDebugVisualization = false;
		PC->RegisterComponent();
		PC->SetComponentTickEnabled(false);   // ticked manually from TickComponent (read targets -> layer -> apply)
	}

	Ctls.Reset();
	CtlOfBone.Reset();
	auto TypeOf = [&Cf](FName Bone)
	{
		const FString Ln = LowerName(Bone);
		for (const FString& P : Cf.TypePrefixes)
		{
			if (Ln.StartsWith(P))
			{
				return FName(*P);
			}
		}
		return FName(TEXT("other"));
	};
	auto GroupOf = [&Cf, &RS](FName Bone)
	{
		int32 Bi = RS.FindBoneIndex(Bone);
		while (Bi != INDEX_NONE)
		{
			const FName N = RS.GetBoneName(Bi);
			for (const TPair<FName, uint8>& G : Cf.GroupRoots)
			{
				if (G.Key == N)
				{
					return static_cast<EBRBodyGroup>(G.Value);
				}
			}
			Bi = RS.GetParentIndex(Bi);
		}
		return EBRBodyGroup::Spine;
	};
	auto SideOf = [](FName Bone) -> int8
	{
		const FString Ln = LowerName(Bone);
		return Ln.EndsWith(TEXT("_l")) ? -1 : (Ln.EndsWith(TEXT("_r")) ? 1 : 0);
	};

	// Chaos acceleration-mode drives scale by 1 / ConstraintHardIM = the two bodies' OWN inertia (Chaos
	// PBDJointCachedSolverGaussSeidel.cpp), not the load of the chain they carry: a hip drive would hold a 6 kg pelvis,
	// not the 40 kg trunk above it. Each control's Hz is therefore the natural frequency of the LOADED joint:
	// strength = Hz x sqrt(I_load / I_eff) (legs carry half of the body above them, every other joint its distal chain).
	struct FBd { float M = 0.f; FVector C = FVector::ZeroVector; float I = 1.f; };
	TMap<FName, FBd> Bd;
	float MTot = 0.f;
	for (const FName& Bone : BodyBones)
	{
		if (const FBodyInstance* BI = B->GetBodyInstance(Bone))
		{
			FBd D;
			D.M = BI->GetBodyMass();
			D.C = BI->GetCOMPosition();
			const FVector It = BI->GetBodyInertiaTensor();
			D.I = FMath::Max(1.f, static_cast<float>((It.X + It.Y + It.Z) / 3.0));
			Bd.Add(Bone, D);
			MTot += D.M;
		}
	}
	auto IsBelow = [this](FName X, FName Root)
	{
		for (int32 Guard = 0; !X.IsNone() && Guard < 64; ++Guard)
		{
			if (X == Root) return true;
			const FName* P = BodyParent.Find(X);
			X = P ? *P : NAME_None;
		}
		return false;
	};
	auto InertiaAbout = [&Bd](const FVector& Pivot, TFunctionRef<bool(FName)> In)
	{
		double S = 0.0;
		for (const TPair<FName, FBd>& KV : Bd)
		{
			if (In(KV.Key)) S += KV.Value.I + KV.Value.M * (KV.Value.C - Pivot).SizeSquared();
		}
		return S;
	};
	auto Ib = [&Bd](FName X) { const FBd* D = Bd.Find(X); return D ? D->I : 1.f; };
	auto Mb = [&Bd](FName X) { const FBd* D = Bd.Find(X); return D ? D->M : 1.f; };
	FString ScaleInfo;

	FPhysicsControlData PD;
	PD.LinearStrength = 0.f;
	PD.AngularDampingRatio = Cf.Zeta;
	PD.AngularExtraDamping = Cf.PassiveDamp;
	PD.AngularTargetVelocityMultiplier = Cf.VelMul;
	PD.LinearTargetVelocityMultiplier = Cf.VelMul;
	PD.bUseSkeletalAnimation = true;
	PD.bDisableCollision = true;
	PD.bUseAccelerationDriveMode = true;

	for (const FName& Bone : BodyBones)
	{
		const FName* Parent = BodyParent.Find(Bone);
		if (!Parent)
		{
			continue;
		}
		FCtl Ct;
		Ct.Bone = Bone;
		Ct.ParentBone = *Parent;
		Ct.Type = TypeOf(Bone);
		Ct.Group = GroupOf(Bone);
		Ct.Side = SideOf(Bone);
		Ct.Kind = 0;
		switch (Ct.Group)
		{
		case EBRBodyGroup::Spine: Ct.BaseAngHz = Cf.HzSpine; break;
		case EBRBodyGroup::Head: Ct.BaseAngHz = Cf.HzHead; break;
		case EBRBodyGroup::ArmL: case EBRBodyGroup::ArmR: Ct.BaseAngHz = Cf.HzArm; break;
		case EBRBodyGroup::LegL: case EBRBodyGroup::LegR: Ct.BaseAngHz = Cf.HzLeg; break;
		default: Ct.BaseAngHz = Cf.HzOther; break;
		}
		if (const float* TypeHz = Cf.TypeHz.Find(Ct.Type))
		{
			Ct.BaseAngHz = *TypeHz;
		}
		{
			const FVector Pivot = B->GetBoneLocation(Bone);
			const bool bLeg = Ct.Group == EBRBodyGroup::LegL || Ct.Group == EBRBodyGroup::LegR;
			const double ILoad = bLeg ? 0.5 * InertiaAbout(Pivot, [&](FName X) { return !IsBelow(X, Bone); })
			                          : InertiaAbout(Pivot, [&](FName X) { return IsBelow(X, Bone); });
			const double IEff = 1.0 / (1.0 / Ib(Bone) + 1.0 / Ib(Ct.ParentBone));
			Ct.LoadScale = static_cast<float>(FMath::Clamp(FMath::Sqrt(ILoad / IEff), 1.0, static_cast<double>(Cf.MaxLoadScale)));
			ScaleInfo += FString::Printf(TEXT(" %s=%.1f"), *Bone.ToString(), Ct.LoadScale);
		}
		Ct.Name = FName(*FString::Printf(TEXT("ps_%s"), *Bone.ToString()));
		PD.AngularStrength = Ct.BaseAngHz * Ct.LoadScale;
		{
			// passive joint damping (N*m*s/rad, design): acceleration-mode extra damping is per unit of the joint's own
			// effective inertia, so d = c / I_eff (I_eff kg*cm^2 -> kg*m^2)
			const double IEffM2 = FMath::Max(1e-5, (1.0 / (1.0 / Ib(Bone) + 1.0 / Ib(Ct.ParentBone))) * 1e-4);
			const float TypeMul = Cf.PassiveTypeMul.Contains(Ct.Type) ? Cf.PassiveTypeMul[Ct.Type] : 1.f;
			PD.AngularExtraDamping = static_cast<float>(FMath::Min(4000.0, Cf.PassiveDamp * TypeMul / IEffM2));
		}
		if (!PC->GetControlExists(Ct.Name))
		{
			PC->CreateNamedControl(Ct.Name, B, Ct.ParentBone, B, Bone, PD, FPhysicsControlTarget(), TEXT("BRParent"));
		}
		Ct.WrPeriod = Rng.FRandRange(Cf.WritheMinS, Cf.WritheMaxS);
		Ct.WrPhase = Rng.FRandRange(0.f, 2.f * PI);
		CtlOfBone.Add(Bone, Ctls.Num());
		Ctls.Add(Ct);
	}
	// chain counts (pose terms of chain types are split over the chain on that side); non-chain types act at the
	// chain head only (a split thigh / twist body below the hip gets no extra hip flexion)
	for (FCtl& Ct : Ctls)
	{
		const int32* Pi = CtlOfBone.Find(Ct.ParentBone);
		Ct.bChainHead = !Pi || Ctls[*Pi].Type != Ct.Type;
		int32 N = 0;
		for (const FCtl& O : Ctls)
		{
			N += (O.Type == Ct.Type && O.Side == Ct.Side) ? 1 : 0;
		}
		Ct.ChainCount = FMath::Max(1, N);
	}
	// world-space support on the pelvis (linear + angular) and the chest (angular): the standing balance the real
	// body gets from its feet + reflexes; it goes to zero when the target cannot stand
	{
		FPhysicsControlData SD;
		SD.LinearStrength = Cf.SupLinHz;
		SD.LinearDampingRatio = Cf.SupZeta;
		SD.AngularStrength = Cf.SupAngHz;
		SD.AngularDampingRatio = Cf.SupZeta;
		SD.AngularTargetVelocityMultiplier = Cf.VelMul;
		SD.LinearTargetVelocityMultiplier = Cf.VelMul;
		SD.bUseSkeletalAnimation = true;
		SD.bUseAccelerationDriveMode = true;
		FCtl Ct;
		Ct.Bone = PelvisBone;
		Ct.Type = TEXT("support");
		Ct.Kind = 1;
		// linear: the whole body's mass hangs on it; angular: the whole body's inertia about the pelvis
		const float LinScale = FMath::Clamp(FMath::Sqrt(MTot / FMath::Max(0.1f, Mb(PelvisBone))), 1.f, Cf.MaxLoadScale);
		const float AngScale = FMath::Clamp(static_cast<float>(FMath::Sqrt(InertiaAbout(Bd.FindRef(PelvisBone).C, [](FName) { return true; }) / Ib(PelvisBone))), 1.f, Cf.MaxLoadScale);
		SD.LinearStrength = Cf.SupLinHz * LinScale;
		SD.AngularStrength = Cf.SupAngHz * AngScale;
		Ct.BaseAngHz = Cf.SupAngHz * AngScale;
		Ct.BaseLinHz = Cf.SupLinHz * LinScale;
		ScaleInfo += FString::Printf(TEXT(" support=%.1f/%.1f"), LinScale, AngScale);
		Ct.Name = TEXT("ws_pelvis");
		if (!PC->GetControlExists(Ct.Name))
		{
			PC->CreateNamedControl(Ct.Name, nullptr, NAME_None, B, PelvisBone, SD, FPhysicsControlTarget(), TEXT("BRWorld"));
		}
		SupportCtl = Ctls.Add(Ct);
		if (ChestBone != PelvisBone)
		{
			const FName Chest = ChestBone;
			const float ChScale = FMath::Clamp(static_cast<float>(FMath::Sqrt(InertiaAbout(B->GetBoneLocation(ChestBone), [&](FName X) { return IsBelow(X, Chest); }) / Ib(ChestBone))), 1.f, Cf.MaxLoadScale);
			SD.LinearStrength = 0.f;
			SD.AngularStrength = Cf.ChestAngHz * ChScale;
			Ct.Bone = ChestBone;
			Ct.Kind = 2;
			Ct.BaseAngHz = Cf.ChestAngHz * ChScale;
			ScaleInfo += FString::Printf(TEXT(" chest=%.1f"), ChScale);
			Ct.BaseLinHz = 0.f;
			Ct.Name = TEXT("ws_chest");
			if (!PC->GetControlExists(Ct.Name))
			{
				PC->CreateNamedControl(Ct.Name, nullptr, NAME_None, B, ChestBone, SD, FPhysicsControlTarget(), TEXT("BRWorld"));
			}
			ChestCtl = Ctls.Add(Ct);
		}
	}
	// reach controls (protective response): world-space linear pull of a hand toward the wound, off until used
	for (int32 s = 0; s < 2; ++s)
	{
		ReachCtl[s] = INDEX_NONE;
		if (HandBone[s].IsNone())
		{
			continue;
		}
		float ArmMass = 0.f;
		for (const FCtl& O : Ctls)
		{
			if (O.Kind == 0 && O.Group == (s == 0 ? EBRBodyGroup::ArmL : EBRBodyGroup::ArmR)) ArmMass += Mb(O.Bone);
		}
		const float ReachScale = FMath::Clamp(FMath::Sqrt(FMath::Max(ArmMass, Mb(HandBone[s])) / FMath::Max(0.05f, Mb(HandBone[s]))), 1.f, Cf.MaxLoadScale);
		FPhysicsControlData RD;
		RD.LinearStrength = Cf.ReachHz * ReachScale;
		RD.LinearDampingRatio = Cf.ReachZeta;
		RD.AngularStrength = 0.f;
		RD.bUseSkeletalAnimation = false;
		RD.bUseAccelerationDriveMode = true;
		RD.LinearTargetVelocityMultiplier = 0.f;
		RD.bEnabled = false;   // UpdateReach enables it with a real target
		FCtl Ct;
		Ct.Bone = HandBone[s];
		Ct.Type = TEXT("reach");
		Ct.Kind = 3;
		Ct.Side = s == 0 ? -1 : 1;
		Ct.BaseLinHz = Cf.ReachHz * ReachScale;
		Ct.Name = s == 0 ? FName(TEXT("reach_l")) : FName(TEXT("reach_r"));
		if (!PC->GetControlExists(Ct.Name))
		{
			PC->CreateNamedControl(Ct.Name, nullptr, NAME_None, B, HandBone[s], RD, FPhysicsControlTarget(), TEXT("BRReach"));
		}
		ReachCtl[s] = Ctls.Add(Ct);
	}
	// drive targets outside the asset's joint limits make the motor fight the limit (unstable with tight limits, e.g.
	// m01 spine twist 3 deg): clamp the targets to the limits on this component's live constraints (no asset edit)
	if (Cf.LimitResponse >= 0)
	{
		for (FConstraintInstance* CI : B->Constraints)
		{
			if (CI)
			{
				CI->ProfileInstance.AngularDrive.LimitViolationResponse = static_cast<EAngularDriveLimitViolationResponse>(Cf.LimitResponse);
			}
		}
	}
	// overlapping bodies the asset leaves colliding (non-adjacent capsules) explode the solver: an inert zero-strength
	// control with bDisableCollision filters each such pair on this component only
	int32 NNoCol = 0;
	FString NoColInfo;
	if (Cf.AutoNoCollideShrink >= 0.f)
	{
		for (int32 i = 0; i < BodyBones.Num(); ++i)
		{
			for (int32 j = i + 1; j < BodyBones.Num(); ++j)
			{
				const FName A = BodyBones[i], Bb = BodyBones[j];
				const FName* Pa = BodyParent.Find(A);
				const FName* Pb = BodyParent.Find(Bb);
				if ((Pa && *Pa == Bb) || (Pb && *Pb == A))
				{
					continue;   // parent / child: the joint and the control already disable it
				}
				const int32 Ia = PA->FindBodyIndex(A), Ibb = PA->FindBodyIndex(Bb);
				if (Ia == INDEX_NONE || Ibb == INDEX_NONE || !PA->IsCollisionEnabled(Ia, Ibb))
				{
					continue;
				}
				const FBodyInstance* BA = B->GetBodyInstance(A);
				const FBodyInstance* BB = B->GetBodyInstance(Bb);
				if (!BA || !BB)
				{
					continue;
				}
				FBox XA = BA->GetBodyBounds(), XB = BB->GetBodyBounds();
				XA = XA.ExpandBy(-XA.GetExtent() * Cf.AutoNoCollideShrink);
				XB = XB.ExpandBy(-XB.GetExtent() * Cf.AutoNoCollideShrink);
				if (XA.Intersect(XB))
				{
					FPhysicsControlData ND;
					ND.LinearStrength = ND.AngularStrength = 0.f;
					ND.bUseSkeletalAnimation = false;
					ND.bDisableCollision = true;
					const FName Nm(*FString::Printf(TEXT("nc_%s_%s"), *A.ToString(), *Bb.ToString()));
					if (!PC->GetControlExists(Nm))
					{
						PC->CreateNamedControl(Nm, B, A, B, Bb, ND, FPhysicsControlTarget(), TEXT("BRNoCollide"));
					}
					NoColCtls.Emplace(Nm, TPair<FName, FName>(A, Bb));
					NoColInfo += FString::Printf(TEXT(" %s/%s"), *A.ToString(), *Bb.ToString());
					++NNoCol;
				}
			}
		}
	}
	float MassKg = 0.f;
	GetCom(nullptr, &MassKg);
	CachedMassKg = MassKg;
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s: limit response %d on %d constraints, %d overlapping pairs un-collided:%s"), T ? *T->GetName() : TEXT("?"),
	       Cf.LimitResponse, B->Constraints.Num(), NNoCol, *NoColInfo);
	FString List;
	for (const FCtl& Ct : Ctls)
	{
		if (Ct.Kind == 0)
		{
			List += FString::Printf(TEXT(" %s<%s:%s/g%d/s%d/%.1fHz"), *Ct.Bone.ToString(), *Ct.ParentBone.ToString(), *Ct.Type.ToString(),
			                        static_cast<int32>(Ct.Group), Ct.Side, Ct.BaseAngHz);
		}
	}
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s setup: %d bodies, %d controls, mass %.1f kg, pelvis %s chest %s head %s hands %s/%s; joints:%s; load scales:%s"),
	       T ? *T->GetName() : TEXT("?"), BodyBones.Num(), Ctls.Num(), MassKg, *PelvisBone.ToString(), *ChestBone.ToString(), *HeadBone.ToString(),
	       *HandBone[0].ToString(), *HandBone[1].ToString(), *List, *ScaleInfo);
	// sanity of the anatomical frame: the right hand must be on the body-right side (else forward is flipped)
	if (!HandBone[0].IsNone() && !HandBone[1].IsNone())
	{
		const FVector D = B->GetBoneLocation(HandBone[1]) - B->GetBoneLocation(HandBone[0]);
		const float Dot = FVector::DotProduct(D.GetSafeNormal(), CompAxis(2));
		UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS frame check: hand_l->hand_r . right = %.2f (expect > 0.5)"), Dot);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// events

void UBRBodyPhysComponent::EnterMode(EBRBodyMode M, double Now, const TCHAR* Why)
{
	// A grounded hit can wake the solver but must never turn the pelvis
	// support back on, replay the standing fall or restart its fade.
	if (M == Mode || ((Mode == EBRBodyMode::Down || Mode == EBRBodyMode::Settled) &&
	    (M == EBRBodyMode::Flaccid || M == EBRBodyMode::Collapse)))
	{
		return;
	}
	const EBRBodyMode Old = Mode;
	Mode = M;
	ModeT0 = Now;
	SettleTimer = 0.f;
	const FBRBodyPhysCfg& Cf = C();
	if (M == EBRBodyMode::Collapse)
	{
		ColLegS = Rng.FRandRange(Cf.ColLegMin, Cf.ColLegMax);
		ColSpineS = Rng.FRandRange(Cf.ColSpineMin, Cf.ColSpineMax);
	}
	if (M == EBRBodyMode::Collapse || M == EBRBodyMode::Flaccid || M == EBRBodyMode::GiveWay || M == EBRBodyMode::Kneel)
	{
		if (Probe.CollapseT < 0.0 && Old != EBRBodyMode::Off)
		{
			Probe.CollapseT = Now;
		}
		SetGroundNotify(Cf.bGroundNotify);
	}
	if (M == EBRBodyMode::Collapse || M == EBRBodyMode::Flaccid)
	{
		StartFall(Now, M == EBRBodyMode::Collapse && Conscious(CurVitals()), Why);
	}
	if (M == EBRBodyMode::Down && Anim.IsValid() && Anim->HasDeath())
	{
		Anim->SetDeathWeight(C().DeathWeightDown, 1.5f);
	}
	// WAVE 8: heavy falls = little body damping while falling (gravity does the work, no slow-motion), high damping on the
	// ground (no post-fall creep / slide)
	if (M == EBRBodyMode::Collapse || M == EBRBodyMode::Flaccid || M == EBRBodyMode::GiveWay || M == EBRBodyMode::Kneel)
	{
		if (DampState != 1) { SetBodyDamping(Cf.FallLinDamp, Cf.FallAngDamp); DampState = 1; }
	}
	else if (M == EBRBodyMode::Down || M == EBRBodyMode::Settled)
	{
		if (DampState != 2) { SetBodyDamping(Cf.DownLinDamp, Cf.DownAngDamp); DampState = 2; }
	}
	else if (DampState != 0)
	{
		SetBodyDamping(Cf.StandLinDamp, Cf.StandAngDamp);
		DampState = 0;
	}
	if (M == EBRBodyMode::Kneel)
	{
		KneelLieT0 = Now + Cf.KneelS + Cf.KneelHoldS;
	}
	if (M == EBRBodyMode::Flaccid || M == EBRBodyMode::Settled)
	{
		ReactAt = -1.0;
		Startle.T0 = -1.0;
		ProtectT0 = -1.0;
		Reach[0].bOn = Reach[1].bOn = false;
	}
	UpdateSubWant();   // W12 MOTION
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s mode %s -> %s (%s) t=%.3f"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), BRBodyModeName(Old),
	       BRBodyModeName(M), Why, Now);
}

void UBRBodyPhysComponent::HandleWound(const FBRWoundEvent& W)
{
	UWorld* World = GetWorld();
	USkeletalMeshComponent* B = Body.Get();
	ABRHumanTarget* T = Target.Get();
	if (!World || !B || !T)
	{
		return;
	}
	const FBRBodyPhysCfg& Cf = C();
	const double Now = World->GetTimeSeconds();
	++WoundsSeen;
	// WAVE 8: an animated (healthy) body becomes the powered ragdoll in this frame, before the impulse; a hit during the
	// physics -> animation blend cancels the blend
	const bool bJustSwitched = EnsurePhysics(TEXT("hit"));
	LastHitT = Now;
	if (Mode == EBRBodyMode::Off)
	{
		// not simulating yet (first ~0.1 s after the spawn): no impulse on kinematic bodies; flags still apply below
		UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s wound #%d before setup"), *T->GetName(), W.Id);
	}
	if (Mode == EBRBodyMode::Settled)
	{
		Wake(Now);
	}
	const FBRVitals V = CurVitals();
	const bool bConscious = Conscious(V);
	const FName HitBone = BodyBoneFor(!W.EntryBone.IsNone() ? W.EntryBone : T->NearestBone(W.EntryWorld));

	// 1) momentum: the deposited momentum (in - out), never more than the bullet carried (report: "no knock-back could
	//    ever exceed the recoil felt by the shooter"); UE impulse = kg*cm/s = N*s x 100
	FVector P = W.MomentumDepositedNs;
	if (P.IsNearlyZero() && W.BulletMassKg > 0.f)
	{
		P = W.DirWorld.GetSafeNormal() * W.BulletMassKg * FMath::Max(0.f, W.ImpactSpeedMs - (W.bExit ? W.ExitSpeedMs : 0.f));
	}
	float Pm = static_cast<float>(P.Size());
	if (Cf.bClampToBullet && W.BulletMassKg > 0.f && W.ImpactSpeedMs > 0.f)
	{
		Pm = FMath::Min(Pm, W.BulletMassKg * W.ImpactSpeedMs);
	}
	Pm = FMath::Min(Pm, Cf.ImpulseMaxNs) * Cf.ImpulseGain;
	const FVector Dir = P.IsNearlyZero() ? W.DirWorld.GetSafeNormal() : P.GetSafeNormal();
	if (Mode != EBRBodyMode::Off && Pm > 0.f)
	{
		if (bJustSwitched || !PendingImpacts.IsEmpty())
		{
			// the bodies became dynamic in this frame: an impulse on a body the solver still treats as kinematic is lost
			// (measured: dv 0.000 for 9 mm / 5.56), so it goes in at the next tick (16 ms later, inside the startle latency)
			PendingImpacts.Add(FPendingImpact{ Dir * Pm * 100.f, W.EntryWorld, HitBone });
		}
		else
		{
			B->AddImpulseAtLocation(Dir * Pm * 100.f, W.EntryWorld, HitBone);
		}
	}
	Probe.HitT = Now;
	Probe.HitDir = Dir;
	Probe.HitNs = Pm;
	Probe.MassKg = CachedMassKg;

	// 2) local tone drop on the hit body and its parent(s): x U(0.2, 0.4), smoothstep back over U(150, 300) ms
	{
		FName Bn = HitBone;
		for (int32 Lvl = 0; Lvl <= Cf.DropParents && !Bn.IsNone(); ++Lvl)
		{
			if (const int32* Ci = CtlOfBone.Find(Bn))
			{
				FCtl& Ct = Ctls[*Ci];
				Ct.DropT0 = Now;
				Ct.DropDepth = Rng.FRandRange(Cf.DropMin, Cf.DropMax);
				Ct.DropRecS = Rng.FRandRange(Cf.DropRecMin, Cf.DropRecMax);
			}
			const FName* Pn = BodyParent.Find(Bn);
			Bn = Pn ? *Pn : NAME_None;
		}
	}

	// 3) wound flags: CNS, cord level, structural, psychological stop
	LastHitDir = Dir;
	if (W.bCNS)
	{
		bCNS = bCNS || (V.IncapCause == TEXT("cns"));
		bWoundCNS = true;
	}
	// WAVE 5: WOUND publishes cause "cns" for a cord hit at any level (the person is incapacitated at once), but only brain /
	// brain stem / C1-C3 (W.bCNS) take consciousness with it: a thoracic / lumbar (or C4+) cord hit is a conscious body whose
	// legs failed (report: "legs fail instantly while the upper body keeps tone and the person stays conscious")
	if (!W.CordLevel.IsNone() && !W.bCNS && !bWoundCNS)
	{
		bCordOnly = true;
	}
	auto Lock = [this, Now](EBRBodyGroup G, float Tone)
	{
		const int32 g = static_cast<int32>(G);
		if (Tone < GroupLock[g])
		{
			GroupLock[g] = Tone;
			GroupLockT0[g] = Now;
		}
	};
	bool bGiveWay = false;
	if (!W.CordLevel.IsNone())
	{
		const FString Lv = W.CordLevel.ToString().ToUpper();
		const int32 Num = Lv.Len() > 1 ? FCString::Atoi(*Lv.Mid(1)) : 0;
		const TCHAR Seg = Lv.Len() ? Lv[0] : TEXT('?');
		if (Seg == TEXT('C') && Num <= 3)
		{
			bCNS = true;   // C1-C3: FBI 1989 "upper spinal cord" -> immediate
		}
		else if (Seg == TEXT('C'))
		{
			Lock(EBRBodyGroup::LegL, 0.f); Lock(EBRBodyGroup::LegR, 0.f);
			Lock(EBRBodyGroup::ArmL, Num >= 7 ? 0.25f : 0.05f); Lock(EBRBodyGroup::ArmR, Num >= 7 ? 0.25f : 0.05f);
			Lock(EBRBodyGroup::Spine, 0.1f);
			bArmUnusable[0] = bArmUnusable[1] = true;
			bGiveWay = true;
		}
		else
		{
			Lock(EBRBodyGroup::LegL, 0.f); Lock(EBRBodyGroup::LegR, 0.f);
			if (Seg == TEXT('T')) Lock(EBRBodyGroup::Spine, Num <= 6 ? 0.35f : 0.6f);
			bGiveWay = true;
		}
	}
	if (W.bStructural)
	{
		const FString Sb = (W.StructuralBone.IsNone() ? HitBone : W.StructuralBone).ToString().ToLower();
		int8 Side = Sb.EndsWith(TEXT("_l")) || Sb.Contains(TEXT("_l_")) ? -1 : (Sb.EndsWith(TEXT("_r")) || Sb.Contains(TEXT("_r_")) ? 1 : 0);
		if (Side == 0)
		{
			const FString Hb = HitBone.ToString().ToLower();
			Side = Hb.EndsWith(TEXT("_l")) ? -1 : (Hb.EndsWith(TEXT("_r")) ? 1 : 0);
		}
		FString Kind;
		for (const TPair<FString, FString>& M : Cf.StructMap)
		{
			if (Sb.Contains(M.Key))
			{
				Kind = M.Value;
				break;
			}
		}
		if (Kind == TEXT("leg"))
		{
			if (Side <= 0) Lock(EBRBodyGroup::LegL, Cf.StructTone);
			if (Side >= 0) Lock(EBRBodyGroup::LegR, Cf.StructTone);
			GiveWaySide = Side;
			bGiveWay = true;
		}
		else if (Kind == TEXT("legs") || Kind == TEXT("spine"))
		{
			Lock(EBRBodyGroup::LegL, Cf.StructTone); Lock(EBRBodyGroup::LegR, Cf.StructTone);
			if (Kind == TEXT("spine")) Lock(EBRBodyGroup::Spine, 0.4f);
			bGiveWay = true;
		}
		else if (Kind == TEXT("arm"))
		{
			if (Side <= 0) { Lock(EBRBodyGroup::ArmL, Cf.StructTone); bArmUnusable[0] = true; }
			if (Side >= 0) { Lock(EBRBodyGroup::ArmR, Cf.StructTone); bArmUnusable[1] = true; }
		}
	}
	if (bCNS)
	{
		EnterMode(EBRBodyMode::Flaccid, Now, TEXT("cns wound"));
	}
	else if (bGiveWay && (Mode == EBRBodyMode::Standing || Mode == EBRBodyMode::Kneel))
	{
		EnterMode(EBRBodyMode::GiveWay, Now, TEXT("structural / cord"));
	}

	// 4) startle: brainstem reflex, bilateral and stereotyped wherever the bullet lands; none for CNS hits
	const bool bReactive = bConscious && !bCNS && !W.bCNS && Mode != EBRBodyMode::Flaccid && Mode != EBRBodyMode::Settled;
	if (bReactive)
	{
		const double Onset = Now + Rng.FRandRange(Cf.StartleOnMin, Cf.StartleOnMax);
		const bool bRecent = Startle.T0 > 0.0 && Now - Startle.T0 < 1.0;
		// Preserve an ongoing flinch across bursts. Resetting the onset
		// for each hit kept postponing the reaction until shooting stopped.
		if (Startle.T0 < 0.0 || Now >= Startle.T0 + Startle.Dur)
		{
			Startle.T0 = Onset;
			Startle.Dur = Rng.FRandRange(Cf.StartleDurMin, Cf.StartleDurMax);
			Startle.Amp = bRecent ? 0.7f : 1.f;
		}
		Probe.StartleT = Startle.T0;
		Probe.StartleEndT = Startle.T0 + Startle.Dur;
		if (!BRMotionFrozen() && Mode != EBRBodyMode::Down)
		{
			// Project the contact and travel into the character's anatomical
			// frame. The moment distinguishes a square hit from a glancing one.
			const FVector Fw = CompAxis(0), Rt = CompAxis(2);
			const FVector Offset = W.EntryWorld - B->GetBoneLocation(PelvisBone);
			const int32* Index = CtlOfBone.Find(HitBone);
			FWithdrawal& A = Withdrawal[NextWithdrawal];
			NextWithdrawal = (NextWithdrawal + 1) % UE_ARRAY_COUNT(Withdrawal);
			A.Onset = FMath::Max(Now, FMath::Min(Startle.T0, Onset));
			A.Group = Index ? Ctls[*Index].Group : EBRBodyGroup::Spine;
			A.Forward = static_cast<float>(Dir.Dot(Fw));
			A.Right = static_cast<float>(Dir.Dot(Rt));
			A.Side = FMath::Clamp(static_cast<float>(Offset.Dot(Rt) / 15.0), -1.f, 1.f);
			A.Twist = FMath::Clamp(static_cast<float>((Offset.Dot(Fw) * A.Right - Offset.Dot(Rt) * A.Forward) / 20.0), -1.f, 1.f);
			const float Strength = FMath::Sqrt(FMath::Clamp(W.DepositedJ / FMath::Max(1.f, Cf.ReactAmpFullJ), 0.f, 1.f));
			A.Gain = FMath::Lerp(0.32f, 1.f, Strength) * (bRecent ? 0.72f : 1.f);
			UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s withdrawal %s group %d forward %.2f right %.2f twist %.2f gain %.2f"),
			       *T->GetName(), *HitBone.ToString(), static_cast<int32>(A.Group), A.Forward, A.Right, A.Twist, A.Gain);
		}
	}
	else
	{
		Probe.StartleT = -1.0;
	}

	// One clip per reflex. Additional contacts still drive individual joints.
	if (bReactive && Mode != EBRBodyMode::Down && Startle.T0 > Now && ReactAt < 0.0)
	{
		ScheduleReact(W, true);
	}

	// 5) protective response from ~200 ms while conscious: hand(s) to the wound, hunch toward it
	if (bReactive)
	{
		if (ProtectT0 < 0.0 || Now - ProtectT0 > C().ProtHoldS)
		{
			ProtectT0 = Now + Rng.FRandRange(Cf.ProtOnMin, Cf.ProtOnMax);
		}
		ProtectAmp = 1.f;
		Probe.ProtectT = ProtectT0;
		const int32 Bi = B->GetBoneIndex(HitBone);
		const FTransform BoneTM = Bi != INDEX_NONE ? B->GetBoneTransform(Bi) : B->GetComponentTransform();
		const FVector Rt = CompAxis(2);
		const float Lat = static_cast<float>(FVector::DotProduct(W.EntryWorld - B->GetBoneLocation(PelvisBone), Rt));
		const int32* Ci = CtlOfBone.Find(HitBone);
		const EBRBodyGroup G = Ci ? Ctls[*Ci].Group : EBRBodyGroup::Spine;
		float Wt[2] = { 0.f, 0.f };
		if (G == EBRBodyGroup::ArmL) Wt[1] = 1.f;
		else if (G == EBRBodyGroup::ArmR) Wt[0] = 1.f;
		else if (FMath::Abs(Lat) < 6.f && G == EBRBodyGroup::Spine) { Wt[0] = 0.7f; Wt[1] = 1.f; }   // midline torso: both hands
		else Wt[Lat < 0.f ? 0 : 1] = 1.f;
		for (int32 s = 0; s < 2; ++s)
		{
			const bool bUsable = !bArmUnusable[s] && (s == 0 ? V.bCanUseArmL : V.bCanUseArmR);
			if (Wt[s] <= 0.f || !bUsable || ReachCtl[s] == INDEX_NONE)
			{
				continue;
			}
			FReach& R = Reach[s];
			R.bOn = true;
			R.T0 = ProtectT0;
			R.WoundBone = HitBone;
			R.LocalPos = BoneTM.InverseTransformPosition(W.EntryWorld);
			R.LocalNormal = BoneTM.InverseTransformVectorNoScale(W.EntryNormal.IsNearlyZero() ? -Dir : W.EntryNormal);
			R.Weight = Wt[s];
		}
	}

	// 6) psychological stop (FBI 1989: "probably the most important" factor for torso hits): WOUND fires
	//    OnIncap("psych") 0.2-1.5 s later -> HandleIncap -> controlled kneel (nothing to do here)

	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s hit #%d %s bone %s p=%.2f N*s (dv %.3f m/s over %.1f kg) cns %d cord %s struct %d (%s) psych %d startle %s mode %s"),
	       *T->GetName(), W.Id, *W.Weapon.ToString(), *HitBone.ToString(), Pm, CachedMassKg > 0.f ? Pm / CachedMassKg : 0.f, CachedMassKg,
	       W.bCNS ? 1 : 0, *W.CordLevel.ToString(), W.bStructural ? 1 : 0, *W.StructuralBone.ToString(), W.bPsychStop ? 1 : 0,
	       bReactive ? *FString::Printf(TEXT("+%.0f ms"), FMath::Max(0.0, Startle.T0 - Now) * 1000.0) : TEXT("none"), BRBodyModeName(Mode));
}

void UBRBodyPhysComponent::HandleIncap(FName Cause, bool bInstant)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const double Now = World->GetTimeSeconds();
	EnsurePhysics(TEXT("incap"));
	bIncap = true;
	IncapCause = Cause;
	if (Mode == EBRBodyMode::Settled)
	{
		return;
	}
	const FString Cs = Cause.ToString().ToLower();
	if (bCordOnly && !bWoundCNS && (Cs == TEXT("cns") || (bInstant && Cs.Contains(TEXT("cns")))))
	{
		// spinal cord below C3: conscious, legs (and below the lesion) paralysed; HandleWound already put the body in give-way
		if (Mode == EBRBodyMode::Standing)
		{
			EnterMode(EBRBodyMode::GiveWay, Now, TEXT("incap cord (conscious)"));
		}
		SetProgram(TEXT("cord"));
		return;
	}
	if (Cs == TEXT("cns") || (bInstant && Cs.Contains(TEXT("cns"))))
	{
		bCNS = true;
		EnterMode(EBRBodyMode::Flaccid, Now, TEXT("incap cns"));
		return;
	}
	if (Mode == EBRBodyMode::Off || Mode == EBRBodyMode::Flaccid || Mode == EBRBodyMode::Down)
	{
		return;
	}
	if (Cs == TEXT("psych"))
	{
		if (Mode == EBRBodyMode::Standing)
		{
			EnterMode(EBRBodyMode::Kneel, Now, TEXT("incap psych"));
		}
		return;
	}
	if (Cs == TEXT("structural"))
	{
		if (Mode == EBRBodyMode::Standing)
		{
			bool bAny = false;
			for (int32 g = (int32)EBRBodyGroup::LegL; g <= (int32)EBRBodyGroup::LegR; ++g) bAny |= GroupLock[g] < 1.f;
			if (!bAny)
			{
				for (int32 g = (int32)EBRBodyGroup::LegL; g <= (int32)EBRBodyGroup::LegR; ++g) { GroupLock[g] = C().StructTone; GroupLockT0[g] = Now; }
			}
			EnterMode(EBRBodyMode::GiveWay, Now, TEXT("incap structural"));
		}
		return;
	}
	if (C().bCollapseOnIncap && Mode != EBRBodyMode::Collapse)
	{
		EnterMode(EBRBodyMode::Collapse, Now, *FString::Printf(TEXT("incap %s"), *Cs));
	}
}

void UBRBodyPhysComponent::HandleDeath()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	bDead = true;
	const double Now = World->GetTimeSeconds();
	EnsurePhysics(TEXT("death"));
	if (Mode == EBRBodyMode::Standing || Mode == EBRBodyMode::Kneel || Mode == EBRBodyMode::GiveWay)
	{
		EnterMode(EBRBodyMode::Collapse, Now, TEXT("death"));
	}
}

void UBRBodyPhysComponent::CollectSubtree(FName Joint, TArray<FName>& Cut, TArray<FName>& Tops) const
{
	Cut.Reset();
	Tops.Reset();
	const USkeletalMeshComponent* B = Body.Get();
	if (!B || !B->GetSkinnedAsset())
	{
		return;
	}
	// the cut subtree: every body whose bone is Joint or a SKELETON descendant of it (Joint "neck_02" has no body:
	// only the head goes, the neck capsule stays on the stump - GORE 23:45)
	const FReferenceSkeleton& RS = B->GetSkinnedAsset()->GetRefSkeleton();
	const int32 Ji = RS.FindBoneIndex(Joint);
	auto SkelBelow = [&RS, Ji](FName X)
	{
		for (int32 i = RS.FindBoneIndex(X), Guard = 0; i != INDEX_NONE && Guard < 256; i = RS.GetParentIndex(i), ++Guard)
		{
			if (i == Ji) return true;
		}
		return false;
	};
	for (const FName& Bn : BodyBones)
	{
		if (Ji != INDEX_NONE && SkelBelow(Bn)) Cut.Add(Bn);
	}
	// tops of the cut (their parent body stays)
	for (const FName& Bn : Cut)
	{
		const FName* P = BodyParent.Find(Bn);
		if (!P || !Cut.Contains(*P)) Tops.Add(Bn);
	}
}

void UBRBodyPhysComponent::RemoveControlsOf(const TArray<FName>& Cut)
{
	// every control that touches the cut goes BEFORE the bodies leave (no dangling constraints)
	for (const FName& Bn : Cut) SeveredBones.Add(Bn);
	for (FCtl& Ct : Ctls)
	{
		if (!Ct.bSevered && (SeveredBones.Contains(Ct.Bone) || SeveredBones.Contains(Ct.ParentBone)))
		{
			PC->DestroyControl(Ct.Name, true, false);
			Ct.bSevered = true;
		}
	}
	for (int32 i = NoColCtls.Num() - 1; i >= 0; --i)
	{
		if (SeveredBones.Contains(NoColCtls[i].Value.Key) || SeveredBones.Contains(NoColCtls[i].Value.Value))
		{
			PC->DestroyControl(NoColCtls[i].Key, true, false);
			NoColCtls.RemoveAt(i);
		}
	}
	for (int32 s = 0; s < 2; ++s)
	{
		if (ReachCtl[s] != INDEX_NONE && Ctls[ReachCtl[s]].bSevered) ReachCtl[s] = INDEX_NONE;
		if (Reach[s].bOn && SeveredBones.Contains(Reach[s].WoundBone)) Reach[s].bOn = false;
		if (SeveredBones.Contains(HandBone[s])) { HandBone[s] = NAME_None; bArmUnusable[s] = true; }
		if (SeveredBones.Contains(FootBone[s])) FootBone[s] = NAME_None;
		if (SeveredBones.Contains(ShoulderBone[s])) ShoulderBone[s] = ChestBone;
	}
	if (SeveredBones.Contains(HeadBone)) HeadBone = ChestBone;
	if (SeveredBones.Contains(ChestBone)) ChestCtl = INDEX_NONE;
}

bool UBRBodyPhysComponent::DetachSubtree(FName RootBone)
{
	UWorld* World = GetWorld();
	USkeletalMeshComponent* B = Body.Get();
	if (!World || !B || !PC || Mode == EBRBodyMode::Off)
	{
		return false;
	}
	TArray<FName> Cut, Tops;
	CollectSubtree(RootBone, Cut, Tops);
	if (Cut.Num() == 0 || Tops.Num() == 0 || Cut.Contains(PelvisBone))
	{
		return false;
	}
	const double Now = World->GetTimeSeconds();
	EnsurePhysics(TEXT("detach"));
	if (Mode == EBRBodyMode::Settled)
	{
		Wake(Now);
	}
	RemoveControlsOf(Cut);
	// the bodies leave the simulation WITHOUT being terminated: a terminated body's bone is placed at its (invalid) body
	// transform = the component origin by USkeletalMeshComponent::PerformBlendPhysicsBones (the SLICE "rod"); a valid
	// kinematic body with blend weight 0 and bUpdateMeshWhenKinematic keeps its bone on the parent with the animated
	// local transform. Its joint to the remaining body is terminated, its collision is off, so it carries no mass / contacts.
	for (const FName& Bn : Cut)
	{
		if (FConstraintInstance* CI = B->FindConstraintInstance(Bn))
		{
			CI->TermConstraint();
		}
		if (FBodyInstance* BI = B->GetBodyInstance(Bn))
		{
			BI->SetInstanceSimulatePhysics(false);
			BI->PhysicsBlendWeight = 0.f;
			// W11 MOTION: NOT FBodyInstance::SetCollisionEnabled: a physics on/off change there calls
			// UPrimitiveComponent::RecreateInstanceBody = RecreatePhysicsState() of the WHOLE skeletal mesh (every body back
			// to kinematic + blend 0, the controls' bodies rebuilt): the falling body snapped back to the standing animation
			// and stayed there like a statue (W11 probe: f03h leg cut, pelvis 64 -> 86 cm in one frame). Per-shape collision
			// off only updates the filter data.
			if (const UBodySetup* Bs = BI->GetBodySetup())
			{
				const int32 Ns = Bs->AggGeom.GetElementCount();
				for (int32 Si = 0; Si < Ns; ++Si)
				{
					BI->SetShapeCollisionEnabled(Si, ECollisionEnabled::NoCollision, false);
				}
				BI->UpdatePhysicsFilterData();
			}
		}
	}
	BodyBones.RemoveAll([this](const FName& X) { return SeveredBones.Contains(X); });
	for (const FName& Bn : Cut) { BodyParent.Remove(Bn); CtlOfBone.Remove(Bn); }
	float MassKg = 0.f;
	GetCom(nullptr, &MassKg);
	CachedMassKg = MassKg;
	GuardSnapshot.Reset();
	GuardSnapT = -1.0;
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s detach subtree %s (%d bodies, bones stay attached): remaining mass %.1f kg, mode %s"),
	       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *RootBone.ToString(), Cut.Num(), CachedMassKg, BRBodyModeName(Mode));
	return true;
}

void UBRBodyPhysComponent::HandleSever(FName Joint, USkeletalMeshComponent* Part)
{
	SeverImpl(Joint, Part, false);
}

bool UBRBodyPhysComponent::HandleSliceSever(FName Joint)
{
	return SeverImpl(Joint, nullptr, true);
}

bool UBRBodyPhysComponent::SeverImpl(FName Joint, USkeletalMeshComponent* Part, bool bForceDetach)
{
	UWorld* World = GetWorld();
	USkeletalMeshComponent* B = Body.Get();
	if (!World || !B || !PC || Mode == EBRBodyMode::Off)
	{
		return false;
	}
	const FBRBodyPhysCfg& Cf = C();
	const double Now = World->GetTimeSeconds();
	TArray<FName> Cut, Tops;
	CollectSubtree(Joint, Cut, Tops);
	if (Cut.Num() == 0 || Tops.Num() == 0 || Cut.Contains(PelvisBone))
	{
		return false;
	}
	const FName Root = Tops[0];
	const int32* Ri = CtlOfBone.Find(Root);
	const EBRBodyGroup G = Ri ? Ctls[*Ri].Group : EBRBodyGroup::Spine;
	EnsurePhysics(TEXT("sever"));
	if (Mode == EBRBodyMode::Settled)
	{
		Wake(Now);
	}
	if (bForceDetach || Cf.SeverMode == TEXT("detach"))
	{
		DetachSubtree(Joint);
	}
	else
	{
		RemoveControlsOf(Cut);
		// the severed part leaves this body's simulation (GORE owns the visible part / Part): mass, COM, contacts and
		// the joint chain of the remaining body are then exactly the remaining bodies'
		if (Cf.bSeverTermBodies)
		{
			for (const FName& Top : Tops)
			{
				B->TermBodiesBelow(Top);
			}
		}
		BodyBones.RemoveAll([this](const FName& X) { return SeveredBones.Contains(X); });
		for (const FName& Bn : Cut) { BodyParent.Remove(Bn); CtlOfBone.Remove(Bn); }
		float MassKg = 0.f;
		GetCom(nullptr, &MassKg);
		CachedMassKg = MassKg;
		GuardSnapshot.Reset();
		GuardSnapT = -1.0;
	}
	// reaction
	const TCHAR* What = TEXT("limb");
	if (G == EBRBodyGroup::Head)
	{
		What = TEXT("head");
		bCNS = true;   // head destroyed / off: flaccid in the same frame
		EnterMode(EBRBodyMode::Flaccid, Now, TEXT("sever head"));
	}
	else if (G == EBRBodyGroup::LegL || G == EBRBodyGroup::LegR)
	{
		What = TEXT("leg");
		const int32 g = static_cast<int32>(G);
		GroupLock[g] = 0.f;
		GroupLockT0[g] = Now - 1.0;   // immediate: nothing left to stand on
		GiveWaySide = G == EBRBodyGroup::LegL ? -1 : 1;
		if (Mode == EBRBodyMode::Standing || Mode == EBRBodyMode::Kneel)
		{
			EnterMode(EBRBodyMode::GiveWay, Now, TEXT("sever leg"));
		}
	}
	else if (G == EBRBodyGroup::ArmL || G == EBRBodyGroup::ArmR)
	{
		What = TEXT("arm");
		bArmUnusable[G == EBRBodyGroup::ArmL ? 0 : 1] = true;
	}
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s sever %s at %s (%d bodies off, %s, part %s): remaining mass %.1f kg, mode %s"),
	       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), What, *Joint.ToString(), Cut.Num(), bForceDetach ? TEXT("slice detach") : *Cf.SeverMode, Part ? *Part->GetName() : TEXT("none"), CachedMassKg,
	       BRBodyModeName(Mode));
	return true;
}

void UBRBodyPhysComponent::OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (OtherActor == GetOwner() || Probe.CollapseT < 0.0 || Probe.GroundT >= 0.0)
	{
		return;
	}
	const int32* Ci = CtlOfBone.Find(Hit.MyBoneName);
	const bool bTorso = Hit.MyBoneName == PelvisBone || (Ci && (Ctls[*Ci].Group == EBRBodyGroup::Spine || Ctls[*Ci].Group == EBRBodyGroup::Head ||
	                                                            Ctls[*Ci].Type == TEXT("clavicle") || Ctls[*Ci].Type == TEXT("upperarm")));
	if (bTorso && GetWorld())
	{
		Probe.GroundT = GetWorld()->GetTimeSeconds();
		Probe.GroundBone = Hit.MyBoneName;
	}
}

void UBRBodyPhysComponent::SetGroundNotify(bool bOn)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B || bOn == bGroundNotify)
	{
		return;
	}
	bGroundNotify = bOn;
	// "Simulation Generates Hit Events" (UE forum: Physics Control hit events only fire with it): torso / head bodies only,
	// only while falling (resting contacts would report every frame)
	for (const FName& Bone : BodyBones)
	{
		const int32* Ci = CtlOfBone.Find(Bone);
		const bool bTorso = Bone == PelvisBone || (Ci && (Ctls[*Ci].Group == EBRBodyGroup::Spine || Ctls[*Ci].Group == EBRBodyGroup::Head ||
		                                                  Ctls[*Ci].Type == TEXT("clavicle") || Ctls[*Ci].Type == TEXT("upperarm")));
		if (FBodyInstance* BI = bTorso ? B->GetBodyInstance(Bone) : nullptr)
		{
			BI->SetInstanceNotifyRBCollision(bOn);
		}
	}
	// per-instance notify flags are not enough: the component must be registered with the Chaos scene's collision
	// event dispatch (normally done at physics-state creation only when the component-level flag is set)
	FPhysScene_Chaos* Scene = GetWorld() ? GetWorld()->GetPhysicsScene() : nullptr;
	if (bOn)
	{
		if (Scene) Scene->RegisterForCollisionEvents(B);
		B->OnComponentHit.AddUniqueDynamic(this, &UBRBodyPhysComponent::OnBodyHit);
	}
	else
	{
		if (Scene) Scene->UnRegisterForCollisionEvents(B);
		B->OnComponentHit.RemoveDynamic(this, &UBRBodyPhysComponent::OnBodyHit);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// tick

void UBRBodyPhysComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (TickType != LEVELTICK_All)
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (Mode == EBRBodyMode::Off)
	{
		TrySetup();
		return;
	}
	const double Now = World->GetTimeSeconds();
	if (CfgVersion != C().Version)
	{
		CfgVersion = C().Version;
		ApplySubstepping();
	}
	if (Mode == EBRBodyMode::Animated)
	{
		UpdateAnimated(Now, DeltaTime, CurVitals());
		RecordProbe(Now);
		return;
	}
	if (Mode == EBRBodyMode::Settled)
	{
		SettledWatch(Now);   // W11 MOTION: controls off once asleep, after-sleep log
		// re-sleep a settled body that contacts / limits keep waking (no controls act on it any more)
		if (Now - SleepCheckT > 0.5)
		{
			SleepCheckT = Now;
			USkeletalMeshComponent* B = Body.Get();
			int32 NAwake = 0;
			for (const FName& Bone : BodyBones)
			{
				const FBodyInstance* BI = B ? B->GetBodyInstance(Bone) : nullptr;
				NAwake += (BI && BI->IsInstanceAwake()) ? 1 : 0;
			}
			FVector Vel;
			GetCom(&Vel);
			// W11 MOTION: a settled body that woke up (support moved / removed, a pushed piece) is put back to sleep only after
			// ResleepChecks slow checks in a row and with every body slow: the old single COM check re-froze a body in the
			// instant it started to fall (COM speed ~0) = floating / frozen mid-motion (settle.resleepChecks 1 = old behaviour)
			const FBRBodyPhysCfg& Cf = C();
			const bool bFix = BRW11Motion(Cf.ResleepChecks > 1);
			const bool bSlow = NAwake > 0 && Vel.Size() < Cf.SettleSpeedCmS * 2.f && (!bFix || MaxBodySpeed() < Cf.ResleepMaxCmS);
			SlowAwakeChecks = bSlow ? SlowAwakeChecks + 1 : 0;
			if (bSlow && SlowAwakeChecks >= (bFix ? FMath::Max(2, Cf.ResleepChecks) : 1) && B)
			{
				B->PutAllRigidBodiesToSleep();
				++ReSleeps;
				SlowAwakeChecks = 0;
			}
		}
		RecordProbe(Now);
		return;   // controls off, bodies asleep; HandleWound wakes us
	}
	if (!PC || !Body.IsValid())
	{
		return;
	}
	for (const FPendingImpact& Contact : PendingImpacts)
	{
		if (!SeveredBones.Contains(Contact.Bone) && Body->IsSimulatingPhysics(Contact.Bone))
		{
			Body->AddImpulseAtLocation(Contact.Impulse, Contact.Point, Contact.Bone);
		}
	}
	PendingImpacts.Reset();
	const FBRVitals V = CurVitals();
	{
		// Vitals.Tone is a target (WOUND: "BODYPHYS ramps it inside the measured fall window"): falls with tau 0.25 s,
		// recovers with tau 1 s; the collapse profiles do their own timing on top of it
		const float Tau = V.Tone < ToneS ? 0.25f : 1.f;
		ToneS += (FMath::Clamp(V.Tone, 0.f, 1.f) - ToneS) * (1.f - FMath::Exp(-DeltaTime / Tau));
	}
	if (ReactAt >= 0.0 && Now >= ReactAt)
	{
		ReactAt = -1.0;
		if (Anim.IsValid() && ReactClip.IsValid() && Conscious(V) && Mode != EBRBodyMode::Down)
		{
			Anim->PlayReact(ReactClip.Get(), ReactAmp, ReactRate);
		}
	}
	PC->UpdateTargetCaches(DeltaTime);
	UpdateMode(Now, V);
	ApplyAll(Now, DeltaTime, V);
	PC->UpdateControls(DeltaTime);
	UpdateSettle(Now, DeltaTime, V);
	GuardDivergence(Now);
	// WAVE 8: landed (pelvis near the ground during a fall): the ground damping at once, not 1.2 s after the onset (no
	// rebound / slide after the impact)
	if (DampState == 1 && Mode != EBRBodyMode::Kneel)
	{
		const FBodyInstance* PB = Body->GetBodyInstance(PelvisBone);
		if (PB && PB->GetUnrealWorldTransform().GetLocation().Z - SpawnLoc.Z < C().LandHeightCm)
		{
			SetBodyDamping(C().DownLinDamp, C().DownAngDamp);
			DampState = 2;
		}
	}
	// WAVE 8: physics -> animation hand-back (blend weight 1 -> 0, then kinematic)
	if (ReturnT0 >= 0.0 && Mode == EBRBodyMode::Standing)
	{
		const float Wb = 1.f - static_cast<float>((Now - ReturnT0) / FMath::Max(0.02f, C().ReturnBlendS));
		if (Wb <= 0.f)
		{
			EnterAnimated(Now, TEXT("recovered: back to animation"));
		}
		else if (USkeletalMeshComponent* Bm = Body.Get())
		{
			Bm->SetAllBodiesPhysicsBlendWeight(Smooth01(Wb));
		}
	}
	else if (ReturnT0 >= 0.0)
	{
		ReturnT0 = -1.0;   // the mode changed during the blend (fall): full physics
		if (USkeletalMeshComponent* Bm = Body.Get()) Bm->SetAllBodiesPhysicsBlendWeight(1.f);
	}
	RecordProbe(Now);
}

void UBRBodyPhysComponent::GuardDivergence(double Now)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B || Mode == EBRBodyMode::Settled)
	{
		return;
	}
	FVector Vel;
	const FVector Com = GetCom(&Vel);
	const double Dist = FVector::Dist(Com, SpawnLoc);
	// W11 MOTION: the guard is for solver explosions only (NaN / absurd speed / absurd distance): the old 15 m / 25 m/s
	// limits snapped a body thrown by a blast or a .50 BMG back to an old pose and, after 3 trips, froze it mid-air
	const FBRBodyPhysCfg& Gc = C();
	const bool bGuardFix = BRW11Motion(true);
	const double MaxV = bGuardFix ? FMath::Max(1500.0, static_cast<double>(Gc.GuardMaxSpeedCmS)) : 2500.0;
	const double MaxD = bGuardFix ? FMath::Max(1500.0, static_cast<double>(Gc.GuardMaxDistCm)) : 1500.0;
	const bool bSane = Vel.Size() < 1500.0 && Dist < MaxD && !Com.ContainsNaN();
	if (bSane)
	{
		if (GuardSnapT < 0.0 || Now - GuardSnapT > 0.2)
		{
			GuardSnapshot.SetNum(BodyBones.Num());
			for (int32 i = 0; i < BodyBones.Num(); ++i)
			{
				const FBodyInstance* BI = B->GetBodyInstance(BodyBones[i]);
				GuardSnapshot[i] = BI ? BI->GetUnrealWorldTransform() : FTransform::Identity;
			}
			GuardSnapT = Now;
		}
		return;
	}
	if (Vel.Size() < MaxV && Dist < MaxD && !Com.ContainsNaN())
	{
		return;   // fast but not diverged (falls, .50 BMG limbs, blasts): neither snapshot nor restore
	}
	UE_LOG(LogBRBodyPhys, Warning, TEXT("BRBODYPHYS %s diverged: com %s v %.0f cm/s dist %.0f cm mode %s -> restore snapshot of t=%.2f"),
	       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *Com.ToCompactString(), Vel.Size(), Dist, BRBodyModeName(Mode), GuardSnapT);
	if (GuardSnapshot.Num() == BodyBones.Num())
	{
		for (int32 i = 0; i < BodyBones.Num(); ++i)
		{
			if (FBodyInstance* BI = B->GetBodyInstance(BodyBones[i]))
			{
				BI->SetBodyTransform(GuardSnapshot[i], ETeleportType::ResetPhysics);
				BI->SetLinearVelocity(FVector::ZeroVector, false);
				BI->SetAngularVelocityInRadians(FVector::ZeroVector, false);
			}
		}
	}
	GuardRestores.Add(Now);
	GuardRestores.RemoveAll([Now](double T) { return Now - T > 2.0; });
	if (GuardRestores.Num() >= 3)
	{
		if (Gc.bGuardSleepOnRepeat || !bGuardFix)
		{
			UE_LOG(LogBRBodyPhys, Warning, TEXT("BRBODYPHYS %s: 3 divergences in 2 s -> frozen (check the physics asset)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
			Sleep(Now);
		}
		else
		{
			// W11 MOTION: never freeze where it is (possibly mid-air): a passive, heavily damped ragdoll from the restored pose
			UE_LOG(LogBRBodyPhys, Warning, TEXT("BRBODYPHYS %s: 3 divergences in 2 s -> passive ragdoll from the last good pose (check the physics asset)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
			GuardRestores.Reset();
			bCNS = true;
			SetBodyDamping(C().DownLinDamp, C().DownAngDamp);
			if (Mode != EBRBodyMode::Flaccid && Mode != EBRBodyMode::Down) EnterMode(EBRBodyMode::Flaccid, Now, TEXT("divergence"));
		}
	}
}

void UBRBodyPhysComponent::UpdateMode(double Now, const FBRVitals& V)
{
	const FBRBodyPhysCfg& Cf = C();
	if (V.State == EBRConsciousness::Dead)
	{
		bDead = true;
	}
	if (V.IncapCause == TEXT("cns") && V.TIncap >= 0.0 && !(bCordOnly && !bWoundCNS) )
	{
		bCNS = true;
	}
	if (Mode == EBRBodyMode::Kneel && Now < ModeT0)
	{
		return;   // scheduled (protective latency)
	}
	const bool bConscious = Conscious(V);
	if (bCNS && Mode != EBRBodyMode::Flaccid && Mode != EBRBodyMode::Down)
	{
		EnterMode(EBRBodyMode::Flaccid, Now, TEXT("vitals cns"));
		return;
	}
	switch (Mode)
	{
	case EBRBodyMode::Standing:
		if (!bConscious)
		{
			EnterMode(EBRBodyMode::Collapse, Now, bDead ? TEXT("dead") : TEXT("unconscious"));
		}
		else if (!V.bCanStand && V.IncapCause == TEXT("psych"))
		{
			EnterMode(EBRBodyMode::Kneel, Now, TEXT("vitals psych"));
		}
		else if (V.State == EBRConsciousness::Impaired && V.bCanStand && !bCordOnly && Cf.WeakeningTone > 0.f)
		{
			// hemorrhagic weakening (report: heart / great vessels -> 5-15 s of voluntary action, then a faint): the conscious,
			// failing body goes down on purpose (kneels, then lies down) instead of standing until its legs switch off
			SetProgram(TEXT("hemorrhagic"));
			EnterMode(EBRBodyMode::Kneel, Now, TEXT("weakening (impaired, voluntary kneel)"));
		}
		else if (!V.bCanStand || V.Tone < Cf.StandTone)
		{
			EnterMode(EBRBodyMode::Collapse, Now, TEXT("cannot stand"));
		}
		else if (ReturnT0 < 0.0 && WantReturn(Now, V))
		{
			ReturnT0 = Now;   // TickComponent blends back to the animation
			UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s returning to animation (%.2f s after the last hit)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
			       LastHitT >= 0.0 ? Now - LastHitT : -1.0);
		}
		break;
	case EBRBodyMode::GiveWay:
	case EBRBodyMode::Kneel:
		if (!bConscious)
		{
			EnterMode(EBRBodyMode::Collapse, Now, TEXT("unconscious"));
		}
		else if (Mode == EBRBodyMode::Kneel)
		{
			// WAVE 8: a psychological stop kneels and STAYS kneeling (conscious, holding the wound) instead of lying down like a
			// ragdoll; it lies down early when the vitals weaken (hemorrhagic kneel, shock)
			if (KneelLieT0 < 0.0) KneelLieT0 = ModeT0 + Cf.KneelS + Cf.KneelHoldS;
			const double Earliest = ModeT0 + Cf.KneelS;
			if ((ToneS < Cf.KneelLieTone || V.State != EBRConsciousness::Alert) && KneelLieT0 > FMath::Max(Now, Earliest))
			{
				KneelLieT0 = FMath::Max(Now, Earliest);
			}
			if (Now > KneelLieT0 + Cf.KneelLieS)
			{
				EnterMode(EBRBodyMode::Down, Now, TEXT("on the ground"));
			}
		}
		else if (Now - ModeT0 > Cf.DownEnterS)
		{
			EnterMode(EBRBodyMode::Down, Now, TEXT("on the ground"));
		}
		break;
	case EBRBodyMode::Collapse:
	case EBRBodyMode::Flaccid:
		if (Now - ModeT0 > Cf.DownEnterS)
		{
			EnterMode(EBRBodyMode::Down, Now, TEXT("on the ground"));
		}
		break;
	default:
		break;
	}
}

void UBRBodyPhysComponent::ComputeTones(double Now, const FBRVitals& V, float G[(int32)EBRBodyGroup::Num], float& S, float& Passive) const
{
	const FBRBodyPhysCfg& Cf = C();
	const int32 NG = static_cast<int32>(EBRBodyGroup::Num);
	const float t = static_cast<float>(Now - ModeT0);
	const bool bConscious = Conscious(V);
	// vitals weakness (WOUND's Tone, ramped in ToneS): sqrt keeps an impaired body upright until it is low; the fall
	// profiles (collapse / kneel) set their own timing and ignore it
	const bool bProfile = Mode == EBRBodyMode::Collapse || Mode == EBRBodyMode::Kneel || Mode == EBRBodyMode::Flaccid;
	const float Wk = bProfile ? 1.f : FMath::Lerp(1.f, FMath::Sqrt(FMath::Clamp(ToneS, 0.f, 1.f)), Cf.VitalsToneWeight);
	for (int32 g = 0; g < NG; ++g) G[g] = Wk;
	S = 1.f;
	Passive = Cf.PassiveDamp;
	const int32 LL = (int32)EBRBodyGroup::LegL, LR = (int32)EBRBodyGroup::LegR, SP = (int32)EBRBodyGroup::Spine, HD = (int32)EBRBodyGroup::Head;
	const int32 AL = (int32)EBRBodyGroup::ArmL, AR = (int32)EBRBodyGroup::ArmR;
	switch (Mode)
	{
	case EBRBodyMode::Standing:
		break;
	case EBRBodyMode::GiveWay:
	{
		S = 1.f - Smooth01(t / FMath::Max(0.01f, Cf.StructSupportRampS));
		// the intact leg cannot hold the body alone after a sudden loss: it yields to otherLegTone (design)
		const float Other = FMath::Lerp(1.f, Cf.StructOtherLegTone, Smooth01(t / FMath::Max(0.01f, Cf.StructOtherLegRampS)));
		if (GroupLock[LL] >= 1.f) G[LL] *= Other;
		if (GroupLock[LR] >= 1.f) G[LR] *= Other;
		// the trunk yields too (conscious but falling): a rigid trunk on folding legs topples backward like a plank
		G[SP] *= FMath::Lerp(1.f, Cf.StructSpineTone, Smooth01(t / FMath::Max(0.01f, Cf.StructOtherLegRampS)));
		// the arms stay active and brace for the ground (report: "fall and catch themselves with their arms")
		if (bConscious)
		{
			const float Cat = Smooth01((t - 0.1f) / 0.25f);
			if (!bArmUnusable[0]) G[AL] *= FMath::Lerp(1.f, Cf.ArmCatchTone, Cat);
			if (!bArmUnusable[1]) G[AR] *= FMath::Lerp(1.f, Cf.ArmCatchTone, Cat);
		}
		break;
	}
	case EBRBodyMode::Collapse:
	{
		// report: knee + hip extensors 1 -> 0 over 150-250 ms, spine 1 -> 0.1 over 300-500 ms, then neck and arms
		const float Leg = 1.f - Smooth01(t / ColLegS);
		G[LL] *= Leg;
		G[LR] *= Leg;
		S = 1.f - Smooth01(t / FMath::Max(0.01f, Cf.ColSupportRampS));
		float Sp = FMath::Lerp(1.f, Cf.ColSpineTone, Smooth01(t / ColSpineS));
		const float Up = Smooth01((t - Cf.ColUpperDelayS) / FMath::Max(0.01f, Cf.ColUpperRampS));
		const float UpTo = bConscious ? Cf.DownConsciousTone : 0.f;
		if (!bConscious)
		{
			Sp *= 1.f - Smooth01((t - ColSpineS) / 0.3f);
		}
		G[SP] *= Sp;
		G[HD] *= FMath::Lerp(1.f, UpTo, Up);
		G[AL] *= FMath::Lerp(1.f, UpTo, Up);
		G[AR] *= FMath::Lerp(1.f, UpTo, Up);
		break;
	}
	case EBRBodyMode::Flaccid:
	{
		// WAVE 5: brain / brain-stem / upper-cord loss of tone is the only near-ragdoll case, but it is a fast fade (FlaccidFadeS), not a
		// one-frame zero: the last muscle and connective-tissue stiffness (residual) decays over residualDecayS, with passive damping
		const float Fd = Smooth01(t / FMath::Max(0.02f, Cf.FlaccidFadeS));
		const float Dc = 1.f - Smooth01((t - Cf.FlaccidFadeS) / FMath::Max(0.05f, Cf.FlaccidResidualHoldS));
		const float F = FMath::Lerp(1.f, Cf.FlaccidResidual, Fd) * (t > Cf.FlaccidFadeS ? Dc : 1.f);
		for (int32 g = 0; g < NG; ++g) G[g] = F;
		S = FMath::Min(F, 1.f - Fd);
		Passive = Cf.CnsPassiveDamp;
		break;
	}
	case EBRBodyMode::Kneel:
	{
		// controlled, voluntary-looking drop: strengths stay high (Jason 2010: indistinguishable from a tactical move)
		const float Lie = KneelLieT0 >= 0.0 ? Smooth01(static_cast<float>(Now - KneelLieT0) / FMath::Max(0.01f, Cf.KneelLieS))
		                                    : Smooth01((t - Cf.KneelS - Cf.KneelHoldS) / FMath::Max(0.01f, Cf.KneelLieS));
		S = 1.f - Lie;
		for (int32 g = 0; g < NG; ++g) G[g] *= FMath::Lerp(1.f, (g == LL || g == LR) ? Cf.DownLegTone : Cf.DownConsciousTone, Lie);
		break;
	}
	case EBRBodyMode::Down:
		S = 0.f;
		if (bConscious)
		{
			for (int32 g = 0; g < NG; ++g) G[g] *= (g == LL || g == LR) ? Cf.DownLegTone : Cf.DownConsciousTone;
		}
		else
		{
			for (int32 g = 0; g < NG; ++g) G[g] = 0.f;
			if (bCNS) Passive = Cf.CnsPassiveDamp;
		}
		break;
	default:
		for (int32 g = 0; g < NG; ++g) G[g] = 0.f;
		S = 0.f;
		break;
	}
	if (bDead && Mode != EBRBodyMode::Collapse && Mode != EBRBodyMode::Flaccid)
	{
		for (int32 g = 0; g < NG; ++g) G[g] = 0.f;
		S = 0.f;
	}
	// startle co-contraction (design): tone x up to startle.toneBoost during the flinch
	if (Startle.T0 > 0.0 && Now >= Startle.T0 && Now <= Startle.T0 + Startle.Dur && Mode != EBRBodyMode::Flaccid)
	{
		const float u = static_cast<float>((Now - Startle.T0) / Startle.Dur);
		const float e = Smooth01(u / FMath::Max(0.05f, Cf.StartleRise)) * (1.f - Smooth01((u - 0.55f) / 0.45f));
		for (int32 g = 0; g < NG; ++g) G[g] *= 1.f + (Cf.StartleTone - 1.f) * e * Startle.Amp;
	}
	// structural / cord locks: the limb goes to its lock tone over structural.rampS (TLOU2 leg stun, report table)
	for (int32 g = 0; g < NG; ++g)
	{
		if (GroupLock[g] < 1.f)
		{
			G[g] *= FMath::Lerp(1.f, GroupLock[g], RampUp(Now, GroupLockT0[g], Cf.StructRampS));
		}
	}
}

FQuat UBRBodyPhysComponent::PoseOffset(const FCtl& Ct, double Now, const FBRVitals& V) const
{
	const FBRBodyPhysCfg& Cf = C();
	// envelopes
	float Es = 0.f, Eh = 0.f, Ek = 0.f, Ew = 0.f, Est = 0.f, Ebk = 0.f;
	// relaxed stance (knees soft): the gravity line passes behind the knee, so a body that loses tone buckles at the
	// knees instead of toppling like a locked column; kept through the fall (it fades with the strengths)
	// (kept in a give-way too: removing it at the give-way onset makes the leg targets jump and pushes the body ~0.25 m/s)
	if (Mode == EBRBodyMode::Standing || Mode == EBRBodyMode::GiveWay || Mode == EBRBodyMode::Collapse || Mode == EBRBodyMode::Flaccid)
	{
		// WAVE 8: after the animation hands over, the soft-knee stance ramps in (a sudden 18 deg knee target made the feet slide)
		Est = PhysT0 >= 0.0 ? RampUp(Now, PhysT0, Cf.StanceRampS) : 1.f;
	}
	// collapse: the knees buckle first (report: legs first, knees buckle) while the leg strengths ramp down
	if (Mode == EBRBodyMode::Collapse)
	{
		Ebk = Smooth01(static_cast<float>(Now - ModeT0) / FMath::Max(0.02f, ColLegS));
	}
	// give-way: the trunk leans toward the leg that went (the body drops onto that side, report: structural leg hit)
	float Egw = 0.f;
	if (Mode == EBRBodyMode::GiveWay)
	{
		Egw = Smooth01(static_cast<float>(Now - ModeT0) / FMath::Max(0.02f, Cf.StructSupportRampS));
	}
	if (Startle.T0 > 0.0 && Now >= Startle.T0 && Now <= Startle.T0 + Startle.Dur)
	{
		const float u = static_cast<float>((Now - Startle.T0) / Startle.Dur);
		Es = Smooth01(u / FMath::Max(0.05f, Cf.StartleRise)) * (1.f - Smooth01((u - 0.55f) / 0.45f)) * Startle.Amp;
	}
	// the protective posture is kept through a fall (releasing it at the collapse onset would straighten the body up)
	// (not in a give-way: a hunch over a buckling leg pitches the body forward onto its face instead of dropping it
	// onto the injured side)
	const bool bUpright = Mode == EBRBodyMode::Standing || Mode == EBRBodyMode::Collapse;
	if (ProtectT0 > 0.0 && Now >= ProtectT0 && bUpright)
	{
		const float In = RampUp(Now, ProtectT0, Cf.ProtRampS);
		const float Relax = RampUp(Now, ProtectT0 + Cf.ProtRampS + Cf.ProtHoldS, 1.f);
		Eh = In * FMath::Lerp(1.f, Cf.ProtRelaxTo, Relax) * ProtectAmp;
	}
	if (Mode == EBRBodyMode::Kneel && Now >= ModeT0)
	{
		const float t = static_cast<float>(Now - ModeT0);
		// the kneel pose is held until the body is down: fading it during the lie-down phase while the legs still had
		// tone stood the body back up and toppled it (round-2 real heart run: 1 m, 1.8 m/s)
		Ek = Smooth01(t / FMath::Max(0.05f, Cf.KneelS));
	}
	if (Mode == EBRBodyMode::Down && Conscious(V) && Ct.Group != EBRBodyGroup::Spine)
	{
		Ew = FMath::Clamp(ToneS, 0.f, 1.f);
	}
	// WAVE 5: idle life (breathing, postural sway, head drift) while standing and not reacting; catch pose (arms brace
	// for the ground) in a conscious give-way; curl (conscious on the ground, around the wound)
	float Elf = 0.f, Ecat = 0.f, Ecurl = 0.f;
	if (Mode == EBRBodyMode::Standing)
	{
		// WAVE 8: with the animated healthy body the anim instance breathes / sways (it is the motors' target here too)
		Elf = (BRMotionFrozen() || BodyPhysKinematicWanted()) ? 0.f : FMath::Clamp(1.f - Es - Eh, 0.f, 1.f);
	}
	if (Mode == EBRBodyMode::GiveWay && Conscious(V) && !bArmUnusable[Ct.Side > 0 ? 1 : 0])
	{
		Ecat = Smooth01(static_cast<float>(Now - ModeT0 - 0.1) / 0.3f);
	}
	if (Mode == EBRBodyMode::Down && Conscious(V) && GroupLock[(int32)Ct.Group] > 0.5f)
	{
		Ecurl = RampUp(Now, ModeT0 + Cf.CurlDelayS, Cf.CurlRampS) * FMath::Clamp(ToneS, 0.f, 1.f);
	}
	const bool bWithdraw = Conscious(V) && Mode != EBRBodyMode::Down && LastHitT >= 0.0 && Now - LastHitT < 0.7;
	if (!bWithdraw && Es <= 0.f && Eh <= 0.f && Ek <= 0.f && Ew <= 0.f && Est <= 0.f && Ebk <= 0.f && Egw <= 0.f && Elf <= 0.f && Ecat <= 0.f && Ecurl <= 0.f)
	{
		return FQuat::Identity;
	}
	const FVector F = FwdCS, U = Cf.Up, Rt = FVector::CrossProduct(Cf.Up, FwdCS);
	const float Side = static_cast<float>(Ct.Side);
	const bool bChain = Cf.ChainTypes.Contains(Ct.Type);
	if (!bChain && !Ct.bChainHead)
	{
		return FQuat::Identity;
	}
	const float FlexSign = Cf.FlexSign.FindRef(Ct.Type);
	FQuat Q = FQuat::Identity;
	auto Apply = [&](const TArray<FBRPoseTerm>& Terms, float E, float LateralSide)
	{
		if (E <= 0.f)
		{
			return;
		}
		for (const FBRPoseTerm& P : Terms)
		{
			if (P.Type != Ct.Type)
			{
				continue;
			}
			float Deg = P.Deg * E / (bChain ? static_cast<float>(Ct.ChainCount) : 1.f);
			FVector Axis = Rt;
			switch (P.Motion)
			{
			case 0: Axis = Rt; Deg *= FlexSign; break;            // flexion (sagittal)
			case 1: Axis = F; Deg *= Side; break;                 // elevation (clavicle up)
			case 2: Axis = U; Deg *= -Side; break;                // protraction (shoulder forward)
			case 3: Axis = F; Deg *= -Side; break;                // adduction (toward the midline)
			case 4: Axis = F; Deg *= -LateralSide; break;         // lateral bend toward LateralSide
			case 5: Axis = U; Deg *= LateralSide; break;          // axial twist toward LateralSide
			default: break;
			}
			if (Deg != 0.f)
			{
				Q = FQuat(Axis, FMath::DegreesToRadians(Deg)) * Q;
			}
		}
	};
	Apply(Cf.StancePose, Est, 0.f);
	Apply(Cf.BucklePose, Ebk, 0.f);
	Apply(Cf.GiveWayPose, Egw, static_cast<float>(GiveWaySide));
	Apply(Cf.StartlePose, Es, 0.f);
	if (bWithdraw)
	{
		// Delayed proximal response, followed by the head and the protective
		// curl. These are angular motor targets, so contact and joint limits
		// still govern motion and the original projectile impulse is unchanged.
		FVector Angles = FVector::ZeroVector; // flex, lateral bend, axial twist
		for (const FWithdrawal& A : Withdrawal)
		{
			const bool bHead = Ct.Group == EBRBodyGroup::Head;
			const float t = static_cast<float>(Now - A.Onset) - (bHead && A.Group != Ct.Group ? 0.04f : 0.f);
			if (A.Onset < 0.0 || t <= 0.f || t >= 0.48f) continue;
			const float Snap = A.Gain * Smooth01(t / 0.085f) * (1.f - Smooth01((t - 0.085f) / 0.24f));
			const float Guard = A.Gain * Smooth01((t - 0.10f) / 0.14f) * (1.f - Smooth01((t - 0.24f) / 0.24f));
			const bool bLeg = A.Group == EBRBodyGroup::LegL || A.Group == EBRBodyGroup::LegR;
			if (Ct.Type == TEXT("spine"))
			{
				const float Impact = bLeg ? 0.45f : 1.f;
				Angles += FVector(9.f * A.Forward * Snap + 6.f * Guard, 9.f * A.Right * Snap + 4.f * A.Side * Guard, 13.f * A.Twist * Snap) * Impact;
			}
			else if (bHead && Ct.Type == TEXT("neck"))
			{
				Angles += FVector(5.f * A.Forward * Snap + 4.f * Guard, 6.f * A.Right * Snap, 7.f * A.Twist * Snap);
			}
			else if (A.Group == Ct.Group && GroupLock[static_cast<int32>(Ct.Group)] > 0.5f)
			{
				if (Ct.Type == TEXT("upperarm")) Angles += FVector(11.f * A.Forward * Snap + 10.f * Guard, 8.f * A.Right * Snap, 0.f);
				if (Ct.Type == TEXT("lowerarm")) Angles.X += 19.f * Snap + 12.f * Guard;
				if (Ct.Type == TEXT("thigh")) Angles.X += 8.f * Snap;
				if (Ct.Type == TEXT("calf")) Angles.X += 14.f * Snap;
				if (Ct.Type == TEXT("foot")) Angles.X += 6.f * Snap;
			}
		}
		if (!Angles.IsNearlyZero())
		{
			Angles = Angles.GetClampedToMaxSize(24.0) * (UE_DOUBLE_PI / 180.0 / (bChain ? Ct.ChainCount : 1));
			Q = FQuat(U, Angles.Z) * FQuat(F, -Angles.Y) * FQuat(Rt, FlexSign * Angles.X) * Q;
		}
	}
	float WoundSide = 0.f;
	for (int32 s = 0; s < 2; ++s) if (Reach[s].bOn) WoundSide += (s == 0 ? -1.f : 1.f) * Reach[s].Weight;
	Apply(Cf.HunchPose, Eh, FMath::Sign(WoundSide));
	Apply(Cf.KneelPose, Ek, 0.f);
	if (Ecat > 0.f && (Ct.Group == EBRBodyGroup::ArmL || Ct.Group == EBRBodyGroup::ArmR))
	{
		Apply(Cf.CatchPose, Ecat, 0.f);
	}
	if (Ecurl > 0.f)
	{
		float WS = 0.f;
		for (int32 s2 = 0; s2 < 2; ++s2) if (Reach[s2].bOn) WS += (s2 == 0 ? -1.f : 1.f) * Reach[s2].Weight;
		Apply(Cf.CurlPose, Ecurl, FMath::Sign(WS));
	}
	if (Elf > 0.f)
	{
		// per-body phases / rates; weakness (Tone < 1) makes the sway larger (a bleeding, tiring body stands less steadily)
		const float Wk = 1.f + 1.5f * (1.f - FMath::Clamp(ToneS, 0.f, 1.f));
		const float Tn = static_cast<float>(Now);
		const float Br = FMath::Sin(2.f * PI * BreathHz * Tn + BreathPh);
		const float Sw = FMath::Sin(2.f * PI * Tn / SwayPeriod + SwayPh);
		const float Sw2 = FMath::Sin(2.f * PI * Tn / (SwayPeriod * 1.7f) + SwayPh * 0.6f + 1.f);
		const float N = bChain ? static_cast<float>(Ct.ChainCount) : 1.f;
		const float R = PI / 180.f;
		if (Ct.Type == TEXT("spine"))
		{
			Q = FQuat(Rt, R * FlexSign * Cf.BreathDeg * Br / N * Elf) * FQuat(F, R * Cf.SwayDeg * Wk * Sw / N * Elf) * FQuat(U, R * 0.6f * Cf.SwayDeg * Wk * Sw2 / N * Elf) * Q;
		}
		else if (Ct.Type == TEXT("neck") || Ct.Type == TEXT("head"))
		{
			const float D1 = FMath::Sin(2.f * PI * Tn / (SwayPeriod * 0.8f) + DriftPh[0]);
			const float D2 = FMath::Sin(2.f * PI * Tn / (SwayPeriod * 1.3f) + DriftPh[1]);
			Q = FQuat(U, R * Cf.HeadDriftDeg * Wk * D2 / N * Elf) * FQuat(Rt, R * FlexSign * 0.5f * Cf.HeadDriftDeg * Wk * D1 / N * Elf) * Q;
		}
		else if (Ct.Type == TEXT("upperarm"))
		{
			Q = FQuat(F, R * -Side * 0.8f * Br * Elf) * Q;   // the shoulder girdle rides the breath
		}
		else if (Ct.Type == TEXT("clavicle"))
		{
			Q = FQuat(F, R * Side * 0.7f * Br * Elf) * Q;
		}
	}
	if (Ew > 0.f && Cf.WritheDeg > 0.f)
	{
		// lying wounded but conscious: weak, slow movements (design)
		const float Ph = static_cast<float>(Now) * 2.f * PI / FMath::Max(0.5f, Ct.WrPeriod) + Ct.WrPhase;
		const float A = FMath::DegreesToRadians(Cf.WritheDeg * Ew);
		Q = FQuat(Rt, A * FMath::Sin(Ph)) * FQuat(F, 0.5f * A * FMath::Sin(1.7f * Ph + 1.3f)) * Q;
	}
	return Q;   // component space
}

FVector UBRBodyPhysComponent::PelvisDropOffset(double Now) const
{
	if (Mode != EBRBodyMode::Kneel || Now < ModeT0)
	{
		return FVector::ZeroVector;
	}
	const FBRBodyPhysCfg& Cf = C();
	const float t = static_cast<float>(Now - ModeT0);
	return -CompAxis(1) * Cf.KneelDropCm * Smooth01(t / FMath::Max(0.05f, Cf.KneelS));
}

void UBRBodyPhysComponent::UpdateReach(double Now, const FBRVitals& V, float ArmTone[2])
{
	ArmTone[0] = ArmTone[1] = 1.f;
	const FBRBodyPhysCfg& Cf = C();
	USkeletalMeshComponent* B = Body.Get();
	const bool bConscious = Conscious(V);
	for (int32 s = 0; s < 2; ++s)
	{
		if (ReachCtl[s] == INDEX_NONE)
		{
			continue;
		}
		FCtl& Ct = Ctls[ReachCtl[s]];
		FReach& R = Reach[s];
		float Tone = 0.f;
		FVector Goal = FVector::ZeroVector;
		// the reach is a control between the WOUND body (parent) and the hand (child): the pull is internal (the hand
		// and the wounded segment move toward each other), so it can neither push the feet nor drag a lying body
		if (R.bOn && !R.WoundBone.IsNone() && Ct.ParentBone != R.WoundBone && !SeveredBones.Contains(R.WoundBone))
		{
			PC->DestroyControl(Ct.Name, true, false);
			FPhysicsControlData RD;
			RD.LinearStrength = Ct.BaseLinHz;
			RD.LinearDampingRatio = Cf.ReachZeta;
			RD.AngularStrength = 0.f;
			RD.bUseSkeletalAnimation = false;
			RD.bUseAccelerationDriveMode = true;
			RD.LinearTargetVelocityMultiplier = 0.f;
			RD.bDisableCollision = false;   // the hand rests on the body
			RD.bEnabled = false;
			FPhysicsControlTarget Tg;
			Tg.TargetPosition = R.LocalPos + R.LocalNormal.GetSafeNormal() * Cf.ReachOffsetCm;   // in the wound body's frame
			PC->CreateNamedControl(Ct.Name, B, R.WoundBone, B, Ct.Bone, RD, Tg, TEXT("BRReach"));
			Ct.ParentBone = R.WoundBone;
			Ct.AppLin = -1.f;
		}
		const bool bUsable = !bArmUnusable[s] && (s == 0 ? V.bCanUseArmL : V.bCanUseArmR);
		if (R.bOn && bConscious && bUsable && !bCNS && Now >= R.T0 && Mode != EBRBodyMode::Flaccid)
		{
			const int32 Bi = B->GetBoneIndex(R.WoundBone);
			const FTransform TM = Bi != INDEX_NONE ? B->GetBoneTransform(Bi) : B->GetComponentTransform();
			Goal = TM.TransformPosition(R.LocalPos) + TM.TransformVectorNoScale(R.LocalNormal).GetSafeNormal() * Cf.ReachOffsetCm;
			const FVector Sh = B->GetBoneLocation(ShoulderBone[s]);
			if (FVector::Dist(Goal, Sh) <= Cf.ReachMaxCm)
			{
				const float In = RampUp(Now, R.T0, Cf.ProtRampS);
				const float Relax = RampUp(Now, R.T0 + Cf.ProtRampS + Cf.ProtHoldS, 1.f);
				Tone = In * FMath::Lerp(1.f, Cf.ProtRelaxTo, Relax) * R.Weight;
				// falling or down: the arms are free to catch the fall (report: structural leg hit, arms stay active);
				// a hand pulling toward a low wound would pitch the body onto its face
				if (Mode == EBRBodyMode::Down || Mode == EBRBodyMode::Collapse || Mode == EBRBodyMode::Kneel || Mode == EBRBodyMode::GiveWay)
				{
					Tone *= Cf.ReachDownMul;
				}
				ArmTone[s] = FMath::Lerp(1.f, Cf.ReachArmTone, Tone);
			}
		}
		const float Lin = Ct.BaseLinHz * Tone;
		if (FMath::Abs(Lin - Ct.AppLin) > 0.01f)
		{
			FPhysicsControlMultiplier M;
			M.LinearStrengthMultiplier = FVector(Tone);
			M.AngularStrengthMultiplier = 0.f;
			PC->SetControlMultiplier(Ct.Name, M, Tone > 0.f, true, false);
			if (Tone <= 0.f)
			{
				PC->SetControlEnabled(Ct.Name, false, true, false);
			}
			Ct.AppLin = Lin;
		}
	}
}

void UBRBodyPhysComponent::ApplyAll(double Now, float Dt, const FBRVitals& V)
{
	USkeletalMeshComponent* B = Body.Get();
	const FBRBodyPhysCfg& Cf = C();
	float G[(int32)EBRBodyGroup::Num];
	float S = 1.f, Passive = Cf.PassiveDamp;
	ComputeTones(Now, V, G, S, Passive);
	float ArmTone[2];
	UpdateReach(Now, V, ArmTone);
	const FQuat CompQ = B->GetComponentQuat();
	const float PassiveMul = Cf.PassiveDamp > 0.f ? Passive / Cf.PassiveDamp : 0.f;
	FQuat ChestCum = FQuat::Identity;   // spine offsets below the chest (the chest world support follows the hunch)
	// pass 1: anatomical pose offsets (component space) of every joint
	TArray<FQuat, TInlineAllocator<32>> Offs;
	Offs.SetNum(Ctls.Num());
	for (int32 i = 0; i < Ctls.Num(); ++i)
	{
		Offs[i] = Ctls[i].Kind == 0 ? PoseOffset(Ctls[i], Now, V) : FQuat::Identity;
	}
	// a flexed leg with a planted foot moves the hip: d = (thigh + shank) - (Rt thigh + Rt Rc shank) per leg, averaged.
	// The pelvis support target follows it, else the support holds the hip and the feet slide instead.
	FVector LegShift = FVector::ZeroVector;
	if (Mode == EBRBodyMode::Standing || Mode == EBRBodyMode::GiveWay)
	{
		int32 NLeg = 0;
		for (int32 s = 0; s < 2; ++s)
		{
			const int32 Want = s == 0 ? -1 : 1;
			int32 Ti = INDEX_NONE, Ci = INDEX_NONE;
			for (int32 i = 0; i < Ctls.Num(); ++i)
			{
				if (Ctls[i].Kind != 0 || Ctls[i].Side != Want || Ctls[i].bSevered) continue;
				if (Ti == INDEX_NONE && Ctls[i].Type == TEXT("thigh") && Ctls[i].bChainHead) Ti = i;
				if (Ci == INDEX_NONE && Ctls[i].Type == TEXT("calf") && Ctls[i].bChainHead) Ci = i;
			}
			if (Ti == INDEX_NONE || Ci == INDEX_NONE || FootBone[s].IsNone()) continue;
			const FVector Hp = PC->GetCachedBoneTransform(B, Ctls[Ti].Bone).GetLocation();
			const FVector Kp = PC->GetCachedBoneTransform(B, Ctls[Ci].Bone).GetLocation();
			const FVector Ap = PC->GetCachedBoneTransform(B, FootBone[s]).GetLocation();
			const FQuat Rt = CompQ * Offs[Ti] * CompQ.Inverse();
			const FQuat Rc = CompQ * Offs[Ci] * CompQ.Inverse();
			const FVector Th = Kp - Hp, Sh = Ap - Kp;
			LegShift += (Th + Sh) - (Rt.RotateVector(Th) + (Rt * Rc).RotateVector(Sh));
			++NLeg;
		}
		LegShift = NLeg ? LegShift / NLeg : FVector::ZeroVector;
	}
	for (int32 Idx = 0; Idx < Ctls.Num(); ++Idx)
	{
		FCtl& Ct = Ctls[Idx];
		if (Ct.bSevered)
		{
			continue;
		}
		if (Ct.Kind == 3)
		{
			continue;   // reach: UpdateReach
		}
		float Ang = 0.f, Lin = 0.f;
		if (Ct.Kind == 0)
		{
			float Drop = 1.f;
			if (Ct.DropT0 >= 0.0)
			{
				const float u = static_cast<float>((Now - Ct.DropT0) / FMath::Max(0.01f, Ct.DropRecS));
				Drop = u >= 1.f ? 1.f : FMath::Lerp(Ct.DropDepth, 1.f, Smooth01(u));
				if (u >= 1.f) Ct.DropT0 = -1.0;
			}
			float Arm = 1.f;
			if (Ct.Group == EBRBodyGroup::ArmL) Arm = ArmTone[0];
			if (Ct.Group == EBRBodyGroup::ArmR) Arm = ArmTone[1];
			Ang = Ct.BaseAngHz * G[(int32)Ct.Group] * Drop * Arm;   // multiplier = Ang / BaseAngHz (load scale is in the data)
		}
		else
		{
			Ang = Ct.BaseAngHz * S;
			Lin = Ct.BaseLinHz * S;
		}
		const float Damp = Ct.Kind == 0 ? PassiveMul : 0.f;
		// W11 MOTION: Physics Control damping drives the joint toward the ANIMATION's joint velocity (target velocity
		// multiplier 1). On a lying body without tone the passive damping therefore pumped the idle loop's sway / breathing
		// and the death clip's motion into the ragdoll: corpses kept twitching at 5-15 cm/s for 30+ s and never slept
		// (W11 probe). Passive tissue damping is joint friction: on the ground, once a joint has (almost) no tone, its
		// damping no longer follows the animation (multiplier 0; reactions.json motors.passiveVelocityFollow false = old).
		if (Ct.Kind == 0)
		{
			const bool bLying = Mode == EBRBodyMode::Down || Mode == EBRBodyMode::Settled || DampState == 2;
			const float ToneFrac = Ct.BaseAngHz > 0.f ? Ang / Ct.BaseAngHz : 0.f;
			const float VelMul = (bLying && ToneFrac < 0.2f && BRW11Motion(!Cf.bPassiveVelocityFollow)) ? 0.f : Cf.VelMul;
			if (FMath::Abs(VelMul - Ct.AppVelMul) > 0.01f)
			{
				PC->SetControlUseSkeletalAnimation(Ct.Name, true, VelMul, VelMul, true, false);
				Ct.AppVelMul = VelMul;
			}
		}
		if (FMath::Abs(Ang - Ct.AppAng) > 0.02f || FMath::Abs(Lin - Ct.AppLin) > 0.02f || FMath::Abs(Damp - Ct.AppDamp) > 0.01f)
		{
			FPhysicsControlMultiplier M;
			M.AngularStrengthMultiplier = Ct.BaseAngHz > 0.f ? Ang / Ct.BaseAngHz : 0.f;
			M.LinearStrengthMultiplier = FVector(Ct.BaseLinHz > 0.f ? Lin / Ct.BaseLinHz : 0.f);
			M.AngularExtraDampingMultiplier = Damp;
			M.LinearExtraDampingMultiplier = FVector(Damp);
			PC->SetControlMultiplier(Ct.Name, M, true, true, false);
			Ct.AppAng = Ang;
			Ct.AppLin = Lin;
			Ct.AppDamp = Damp;
		}
		// targets: anatomical offsets (component space) -> the child's animated local frame
		FQuat Rq = FQuat::Identity;
		FVector Pos = FVector::ZeroVector;
		if (Ct.Kind == 0)
		{
			Rq = Offs[Idx];
		}
		else if (Ct.Kind == 2)
		{
			Rq = ChestCum;
		}
		const bool bHasOffset = !Rq.Equals(FQuat::Identity, 1e-5f);
		FQuat Local = FQuat::Identity;
		if (bHasOffset || Ct.Kind == 1)
		{
			const FTransform AnimTM = PC->GetCachedBoneTransform(B, Ct.Bone);
			const FQuat Aw = AnimTM.GetRotation();
			if (bHasOffset)
			{
				const FQuat Rw = CompQ * Rq * CompQ.Inverse();
				Local = Aw.Inverse() * Rw * Aw;
			}
			if (Ct.Kind == 1)
			{
				const FVector Drop = PelvisDropOffset(Now) + LegShift;
				Pos = Drop.IsNearlyZero(0.05) ? FVector::ZeroVector : Aw.UnrotateVector(Drop);
			}
		}
		if (Ct.Kind == 0 && bHasOffset)
		{
			// accumulate the offsets of the spine chain up to the chest
			int32 Guard = 0;
			for (FName Bn = ChestBone; !Bn.IsNone() && Guard++ < 16;)
			{
				if (Bn == Ct.Bone)
				{
					ChestCum = Rq * ChestCum;
					break;
				}
				const FName* Pn = BodyParent.Find(Bn);
				Bn = Pn ? *Pn : NAME_None;
			}
		}
		const bool bWant = bHasOffset || !Pos.IsNearlyZero();
		if (bWant || Ct.bAppTarget)
		{
			if (!bWant)
			{
				Local = FQuat::Identity;
				Pos = FVector::ZeroVector;
			}
			if (!Local.Equals(Ct.AppQ, 1e-5f) || !Pos.Equals(Ct.AppPos, 0.01f) || bWant != Ct.bAppTarget)
			{
				FPhysicsControlTarget Tg;
				Tg.TargetOrientation = Local.Rotator();
				Tg.TargetPosition = Pos;
				PC->SetControlTarget(Ct.Name, Tg, true, true, false);
				Ct.AppQ = Local;
				Ct.AppPos = Pos;
			}
			Ct.bAppTarget = bWant;
		}
	}
}

void UBRBodyPhysComponent::UpdateSettle(double Now, float Dt, const FBRVitals& V)
{
	const FBRBodyPhysCfg& Cf = C();
	USkeletalMeshComponent* B = Body.Get();
	if (!Cf.bSleep || !B)
	{
		return;
	}
	const bool bPassive = !Conscious(V);
	const bool bFallen = Mode == EBRBodyMode::Down || Mode == EBRBodyMode::Flaccid || Mode == EBRBodyMode::Collapse;
	if (!bPassive || !bFallen || Now - ModeT0 < (Mode == EBRBodyMode::Down ? 0.0 : Cf.SettleMinS))
	{
		SettleTimer = 0.f;
		CalmTimer = 0.f;
		return;
	}
	const FBodyInstance* BI = B->GetBodyInstance(PelvisBone);
	const float Sp = BI ? static_cast<float>(BI->GetUnrealWorldVelocity().Size()) : 0.f;
	SettleTimer = Sp < Cf.SettleSpeedCmS ? SettleTimer + Dt : 0.f;
	if (BRW11Motion(Cf.bSettleAllBodies))
	{
		// W11 MOTION: the pelvis alone was the test: an arm / leg still swinging (a body draped over an edge, a limb that
		// fell last) froze in mid-motion, while a body whose pelvis jolted now and then (contacts / a slumped, propped
		// pose) never slept and twitched for minutes (W11 probe: f02 slumped 40 s, head 12 cm kicks). Now: (1) the pelvis
		// slow for holdS AND every body slow -> sleep; (2) every body's NET motion over windowS below netCm (netLongCm
		// once the body has been down longS) while none is fast -> sleep: jitter that goes nowhere stops, a limb that
		// really swings / slides is never frozen mid-motion.
		if (SettleTimer >= Cf.SettleHoldS && AllBodiesStill(Now, Dt))
		{
			Sleep(Now);
			return;
		}
		// W11 MOTION (integration fix): a slumped / propped corpse (often after a katana neck cut: sitting, upper body
		// propped on the arms) rocks in place: shoulders, arms and neck at 25-80 cm/s, the pelvis jolting too, so neither
		// the pelvis test nor the net-motion window passed for 7-14 s (LEAD integration run: m04h, p90 7.5 cm/s, settled
		// after 13 s). Its centre of mass goes nowhere: once the body has been down settle.calmAfterS, a COM slower than
		// calmComCmS for calmHoldS with no body faster than calmMaxCmS (nothing falls or swings) puts it to sleep.
		// calmAfterS 0 = off.
		if (Cf.SettleCalmAfterS > 0.f && Mode == EBRBodyMode::Down)
		{
			FVector ComV;
			GetCom(&ComV);
			CalmTimer = ComV.Size() < Cf.SettleCalmComCmS ? CalmTimer + Dt : 0.f;
			if (Now - ModeT0 >= Cf.SettleCalmAfterS && CalmTimer >= Cf.SettleCalmHoldS && MaxBodySpeed() < Cf.SettleCalmMaxCmS)
			{
				Sleep(Now);
				return;
			}
		}
		if (StillRefT < 0.0 || StillRef.Num() != BodyBones.Num())
		{
			StillRef.SetNum(BodyBones.Num());
			for (int32 i = 0; i < BodyBones.Num(); ++i)
			{
				const FBodyInstance* Bi = B->GetBodyInstance(BodyBones[i]);
				StillRef[i] = Bi ? Bi->GetUnrealWorldTransform().GetLocation() : FVector::ZeroVector;
			}
			StillRefT = Now;
			return;
		}
		if (Now - StillRefT >= Cf.SettleWindowS)
		{
			double MaxNet = 0.0;
			for (int32 i = 0; i < BodyBones.Num(); ++i)
			{
				const FBodyInstance* Bi = B->GetBodyInstance(BodyBones[i]);
				if (Bi) MaxNet = FMath::Max(MaxNet, FVector::Dist(Bi->GetUnrealWorldTransform().GetLocation(), StillRef[i]));
			}
			const float Lim = Now - ModeT0 > Cf.SettleLongS ? Cf.SettleNetLongCm : Cf.SettleNetCm;
			StillRefT = -1.0;
			if (MaxNet < Lim && MaxBodySpeed() < Cf.SettleJitterMaxCmS)
			{
				Sleep(Now);
			}
		}
		return;
	}
	if (SettleTimer >= Cf.SettleHoldS)
	{
		Sleep(Now);
	}
}

float UBRBodyPhysComponent::MaxBodySpeed(float* OutAngRadS) const
{
	const USkeletalMeshComponent* B = Body.Get();
	float MaxV = 0.f, MaxW = 0.f;
	if (B)
	{
		for (const FName& Bone : BodyBones)
		{
			const FBodyInstance* BI = B->GetBodyInstance(Bone);
			if (!BI || !BI->IsValidBodyInstance() || !BI->IsInstanceSimulatingPhysics())
			{
				continue;
			}
			MaxV = FMath::Max(MaxV, static_cast<float>(BI->GetUnrealWorldVelocity().Size()));
			MaxW = FMath::Max(MaxW, static_cast<float>(BI->GetUnrealWorldAngularVelocityInRadians().Size()));
		}
	}
	if (OutAngRadS) *OutAngRadS = MaxW;
	return MaxV;
}

bool UBRBodyPhysComponent::AllBodiesStill(double Now, float Dt)
{
	const FBRBodyPhysCfg& Cf = C();
	float W = 0.f;
	const float V = MaxBodySpeed(&W);
	return V < Cf.SettleLimbSpeedCmS && W < Cf.SettleLimbAngRadS;
}

void UBRBodyPhysComponent::SetSleepMultiplier(float Mul)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B)
	{
		return;
	}
	for (const FName& Bone : BodyBones)
	{
		FBodyInstance* BI = B->GetBodyInstance(Bone);
		if (!BI || !BI->IsValidBodyInstance())
		{
			continue;
		}
		const float M = Mul > 0.f ? Mul : BI->GetSleepThresholdMultiplier();
		FPhysicsCommand::ExecuteWrite(BI->ActorHandle, [M](const FPhysicsActorHandle& Hd)
		{
			FPhysicsInterface::SetSleepThresholdMultiplier_AssumesLocked(Hd, M);
		});
	}
}

void UBRBodyPhysComponent::Sleep(double Now)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B || !PC)
	{
		return;
	}
	// W11 MOTION (integration fix): the bodies do not stop at PutAllRigidBodiesToSleep: they stay awake until Chaos' own
	// sleep counter runs out (~0.35 s), and with the controls off they had no joint damping in that time: a propped neck /
	// arm that the passive damping held dropped 12-45 deg right after 'settled' (LEAD: m04h neck 17 -> 62 deg, head
	// 33 -> 65 cm/s at down -> settled). The controls (passive damping only on a passive body) now stay on until every
	// body is asleep (SettledWatch); settle.keepDampingUntilAsleep false = old.
	const int32 Fix = BRSettleFix();
	SleepT0 = Now;
	SleepTicks = SleepAwakeTicks = SleepReSleeps = 0;
	SleepFirstAsleep = -1;
	bCtlOffPending = (Fix < 0 ? (BRW11Motion(true) && C().bSettleKeepDamping) : (Fix & 1) != 0);
	if (!bCtlOffPending)
	{
		ControlsOff();
	}
	// a body lying across uneven ground / at its joint limits micro-jitters forever under the default thresholds
	// (round 2: 216 of 240 settled m01 bodies kept syncing): settled bodies get a higher sleep threshold
	SetSleepMultiplier(C().SettleSleepMul);
	B->PutAllRigidBodiesToSleep();
	SleepCheckT = Now;
	B->bPauseAnims = true;
	SetGroundNotify(false);
	ReleaseAwake();
	if (Probe.SettleT < 0.0)
	{
		Probe.SettleT = Now;
	}
	EnterMode(EBRBodyMode::Settled, Now, TEXT("settled"));
}

void UBRBodyPhysComponent::ControlsOff()
{
	if (!PC)
	{
		return;
	}
	for (FCtl& Ct : Ctls)
	{
		if (Ct.bSevered) continue;
		PC->SetControlEnabled(Ct.Name, false, true, false);
		Ct.AppAng = Ct.AppLin = Ct.AppDamp = -1.f;
	}
	PC->UpdateControls(0.f);   // zero the drives now so nothing re-wakes the bodies
	bCtlOffPending = false;
}

// W11 MOTION (integration fix): the first ticks after Sleep(): the controls (passive damping) go off once every body is
// asleep (or after settle.keepDampingMaxS); with settle.wakeHoldS > 0 a body found awake in that time is put back to sleep.
// One log line per sleep says what happened (awake ticks, first all-asleep tick, re-sleeps).
void UBRBodyPhysComponent::SettledWatch(double Now)
{
	USkeletalMeshComponent* B = Body.Get();
	if (SleepT0 < 0.0 || !B)
	{
		return;
	}
	const FBRBodyPhysCfg& Cf = C();
	int32 NAwake = 0;
	for (const FName& Bone : BodyBones)
	{
		const FBodyInstance* BI = B->GetBodyInstance(Bone);
		NAwake += (BI && BI->IsInstanceAwake()) ? 1 : 0;
	}
	++SleepTicks;
	SleepAwakeTicks += NAwake > 0 ? 1 : 0;
	if (NAwake == 0 && SleepFirstAsleep < 0)
	{
		SleepFirstAsleep = SleepTicks;
	}
	const int32 Fix = BRSettleFix();
	const float HoldS = Fix < 0 ? (BRW11Motion(true) ? Cf.SettleWakeHoldS : 0.f) : ((Fix & 2) ? FMath::Max(0.3f, Cf.SettleWakeHoldS) : 0.f);
	if (NAwake > 0 && Now - SleepT0 < HoldS)
	{
		for (const FName& Bone : BodyBones)
		{
			if (FBodyInstance* BI = B->GetBodyInstance(Bone); BI && BI->IsInstanceAwake())
			{
				BI->SetLinearVelocity(FVector::ZeroVector, false, false);
				BI->SetAngularVelocityInRadians(FVector::ZeroVector, false, false);
			}
		}
		B->PutAllRigidBodiesToSleep();
		++SleepReSleeps;
	}
	if (bCtlOffPending && (NAwake == 0 || Now - SleepT0 >= Cf.SettleKeepDampingMaxS))
	{
		ControlsOff();
	}
	if (!bCtlOffPending && Now - SleepT0 >= FMath::Max(1.0f, HoldS))
	{
		UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s after sleep: awake in %d of %d ticks, all asleep from tick %d, re-sleeps %d, fix %d"),
		       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), SleepAwakeTicks, SleepTicks, SleepFirstAsleep, SleepReSleeps, Fix);
		SleepT0 = -1.0;
	}
}

void UBRBodyPhysComponent::Wake(double Now)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B || !PC)
	{
		return;
	}
	SleepT0 = -1.0;
	bCtlOffPending = false;
	B->bPauseAnims = false;
	SetSleepMultiplier(-1.f);   // back to the asset's thresholds
	for (FCtl& Ct : Ctls)
	{
		if (Ct.bSevered) continue;
		if (Ct.Kind != 3)
		{
			PC->SetControlEnabled(Ct.Name, true, true, false);
		}
		Ct.AppAng = Ct.AppLin = Ct.AppDamp = -1.f;
	}
	B->WakeAllRigidBodies();
	AcquireAwake();
	EnterMode(EBRBodyMode::Down, Now, TEXT("woken by a hit"));
}

void UBRBodyPhysComponent::RecordProbe(double Now)
{
	if (!Probe.bOn || Probe.S.Num() >= 20000)
	{
		return;
	}
	USkeletalMeshComponent* B = Body.Get();
	if (!B)
	{
		return;
	}
	FBRBodyPhysProbe::FSample Sm;
	Sm.T = static_cast<float>(Now);
	FVector Vel;
	Sm.Com = FVector3f(GetCom(&Vel));
	Sm.ComVel = FVector3f(Vel);
	const FVector Up = CompAxis(1);
	auto BodyZ = [B](FName Bone) { const FBodyInstance* BI = Bone.IsNone() ? nullptr : B->GetBodyInstance(Bone); return BI ? static_cast<float>(BI->GetCOMPosition().Z) : 0.f; };
	Sm.PelvisZ = BodyZ(PelvisBone);
	Sm.HeadZ = BodyZ(HeadBone);
	const FVector Chest = B->GetBoneLocation(ChestBone);
	Sm.ShoulderElev = 0.5f * static_cast<float>(FVector::DotProduct(B->GetBoneLocation(ShoulderBone[0]) - Chest, Up) +
	                                             FVector::DotProduct(B->GetBoneLocation(ShoulderBone[1]) - Chest, Up));
	Sm.NeckFlexDeg = 0.f;
	if (!HeadBone.IsNone() && ChestBone != HeadBone)
	{
		const FVector D = (B->GetBoneLocation(HeadBone) - Chest).GetSafeNormal();
		Sm.NeckFlexDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(static_cast<float>(FVector::DotProduct(D, Up)), -1.f, 1.f)));
	}
	if (!FootBone[0].IsNone()) Sm.FootL = FVector3f(B->GetBoneLocation(FootBone[0]));
	if (!FootBone[1].IsNone()) Sm.FootR = FVector3f(B->GetBoneLocation(FootBone[1]));
	// toe joints: a foot that rocks moves the ankle point without sliding; sliding moves both
	static const FName BallL(TEXT("ball_l")), BallR(TEXT("ball_r"));
	Sm.BallL = B->GetBoneIndex(BallL) != INDEX_NONE ? FVector3f(B->GetBoneLocation(BallL)) : Sm.FootL;
	Sm.BallR = B->GetBoneIndex(BallR) != INDEX_NONE ? FVector3f(B->GetBoneLocation(BallR)) : Sm.FootR;
	Sm.Mode = static_cast<uint8>(Mode);
	Probe.S.Add(Sm);
}

FString UBRBodyPhysComponent::Describe() const
{
	FVector Vel;
	float M = 0.f;
	const FVector Com = GetCom(&Vel, &M);
	const FBRVitals V = CurVitals();
	FString Extra;
	if (const USkeletalMeshComponent* B = Body.Get())
	{
		// W8 debug: what the mesh shows (anim vs bodies)
		const FBodyInstance* HB = B->GetBodyInstance(TEXT("hand_r"));
		const FBodyInstance* PB = B->GetBodyInstance(PelvisBone);
		const int32 Hi = B->GetBoneIndex(TEXT("hand_r"));
		const FVector HandMesh = Hi != INDEX_NONE ? B->GetComponentTransform().InverseTransformPosition(B->GetBoneLocation(TEXT("hand_r"))) : FVector::ZeroVector;
		const FVector HandBody = HB ? B->GetComponentTransform().InverseTransformPosition(HB->GetUnrealWorldTransform().GetLocation()) : FVector::ZeroVector;
		Extra = FString::Printf(TEXT(" | blendPhys %d updKin %d pelvis sim %d w %.2f hand sim %d w %.2f | hand mesh %s body %s | anim %s pause %d tick %d"),
		                        B->bBlendPhysics ? 1 : 0, B->bUpdateMeshWhenKinematic ? 1 : 0, PB && PB->IsInstanceSimulatingPhysics() ? 1 : 0,
		                        PB ? PB->PhysicsBlendWeight : -1.f, HB && HB->IsInstanceSimulatingPhysics() ? 1 : 0, HB ? HB->PhysicsBlendWeight : -1.f,
		                        *HandMesh.ToCompactString(), *HandBody.ToCompactString(), B->GetAnimInstance() ? *B->GetAnimInstance()->GetName() : TEXT("none"),
		                        B->bPauseAnims ? 1 : 0, B->IsComponentTickEnabled() ? 1 : 0);
	}
	return FString::Printf(TEXT("%s mode %s bodies %d controls %d mass %.1f com %s v %.1f cm/s tone %.2f stand %d state %d cns %d dead %d awake %d (global awake %d) substep %d%s"),
	                       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), BRBodyModeName(Mode), BodyBones.Num(), Ctls.Num(), M, *Com.ToCompactString(),
	                       Vel.Size(), V.Tone, V.bCanStand ? 1 : 0, static_cast<int32>(V.State), bCNS ? 1 : 0, bDead ? 1 : 0, bAwake ? 1 : 0, GAwake,
	                       GSubApplied ? 1 : 0, *Extra);
}


// ─── WAVE 5 MOTION ──────────────────────────────────────────────────────────────────────────────────────────────────

UAnimSequence* UBRBodyPhysComponent::Clip(const FString& Path)
{
	if (Path.IsEmpty())
	{
		return nullptr;
	}
	if (TObjectPtr<UAnimSequence>* F = ClipCache.Find(Path))
	{
		return F->Get();
	}
	FString P = Path;
	if (!P.Contains(TEXT(".")))
	{
		P += TEXT(".") + FPackageName::GetShortName(Path);
	}
	UAnimSequence* A = LoadObject<UAnimSequence>(nullptr, *P);
	if (!A)
	{
		UE_LOG(LogBRBodyPhys, Warning, TEXT("BRBODYPHYS anim clip not found: %s"), *Path);
	}
	ClipCache.Add(Path, A);
	return A;
}

UAnimSequence* UBRBodyPhysComponent::PickClip(const TArray<FString>& Paths)
{
	if (Paths.Num() == 0)
	{
		return nullptr;
	}
	return Clip(Paths[Rng.RandRange(0, Paths.Num() - 1)]);
}

void UBRBodyPhysComponent::SetupAnim()
{
	const FBRBodyPhysCfg& Cf = C();
	USkeletalMeshComponent* B = Body.Get();
	Anim = B ? Cast<UBRHumanAnimInstance>(B->GetAnimInstance()) : nullptr;
	bAnimReady = Anim.IsValid();
	BreathHz = Rng.FRandRange(Cf.BreathHzMin, FMath::Max(Cf.BreathHzMin, Cf.BreathHzMax));
	BreathPh = Rng.FRandRange(0.f, 2.f * PI);
	SwayPeriod = Rng.FRandRange(Cf.SwayPeriodMinS, FMath::Max(Cf.SwayPeriodMinS, Cf.SwayPeriodMaxS));
	SwayPh = Rng.FRandRange(0.f, 2.f * PI);
	for (float& D : DriftPh) D = Rng.FRandRange(0.f, 2.f * PI);
	if (bAnimReady)
	{
		// preload every clip (a synchronous load on the first hit would hitch)
		for (const TArray<FString>* L : { &Cf.ReactFrontLgt, &Cf.ReactFrontMed, &Cf.ReactFrontHvy, &Cf.ReactBackMed, &Cf.DeathFront, &Cf.DeathBack, &Cf.DeathLeft, &Cf.DeathRight })
		{
			for (const FString& P : *L) Clip(P);
		}
	}
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s anim layers %s (%d clips), breath %.2f Hz sway %.1f s"), Target.IsValid() ? *Target->GetName() : TEXT("?"),
	       bAnimReady ? TEXT("ON") : TEXT("off"), ClipCache.Num(), BreathHz, SwayPeriod);
}

void UBRBodyPhysComponent::SetProgram(FName P)
{
	if (P != Program)
	{
		UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s motor program %s -> %s"), Target.IsValid() ? *Target->GetName() : TEXT("?"), *Program.ToString(), *P.ToString());
		Program = P;
	}
}

void UBRBodyPhysComponent::ScheduleReact(const FBRWoundEvent& W, bool bReactive)
{
	if (!bAnimReady || !bReactive || BRMotionFrozen())   // frozen: deterministic test poses (br.human.MotionFreeze), pure physics reaction
	{
		return;
	}
	const FBRBodyPhysCfg& Cf = C();
	const FVector Fw = CompAxis(0);
	const float Fr = static_cast<float>(-FVector::DotProduct(LastHitDir, Fw));   // > 0: the bullet came from the front
	const float J = FMath::Max(W.DepositedJ, 0.5f * W.BulletMassKg * W.ImpactSpeedMs * W.ImpactSpeedMs * 0.3f);
	const TArray<FString>* L = &Cf.ReactFrontLgt;
	if (Fr < -0.35f && Cf.ReactBackMed.Num() > 0)
	{
		L = &Cf.ReactBackMed;
	}
	else if (J >= Cf.ReactHvyJ && Cf.ReactFrontHvy.Num() > 0)
	{
		L = &Cf.ReactFrontHvy;
	}
	else if (J >= Cf.ReactMedJ && Cf.ReactFrontMed.Num() > 0)
	{
		L = &Cf.ReactFrontMed;
	}
	UAnimSequence* A = PickClip(*L);
	if (!A)
	{
		return;
	}
	ReactClip = A;
	ReactAmp = FMath::Lerp(Cf.ReactAmpMin, Cf.ReactAmpMax, FMath::Clamp(J / FMath::Max(1.f, Cf.ReactAmpFullJ), 0.f, 1.f));
	// The available clips are body-wide, front/back reactions. Let the
	// joint layer carry more of a side hit or an extremity hit.
	const EBRBodyGroup G = Withdrawal[(NextWithdrawal + UE_ARRAY_COUNT(Withdrawal) - 1) % UE_ARRAY_COUNT(Withdrawal)].Group;
	ReactAmp *= (G == EBRBodyGroup::Spine ? 0.93f : 0.60f) * FMath::Lerp(0.45f, 1.f, FMath::Abs(Fr));
	ReactRate = Rng.FRandRange(Cf.ReactRateMin, Cf.ReactRateMax);
	ReactAt = Startle.T0 > 0.0 ? Startle.T0 : (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0);
	SetProgram(J >= Cf.ReactHvyJ ? TEXT("stagger") : TEXT("flinch"));
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s hit-react %s amp %.2f rate %.2f (dep %.0f J, front %.2f)"), Target.IsValid() ? *Target->GetName() : TEXT("?"), *A->GetName(),
	       ReactAmp, ReactRate, J, Fr);
}

void UBRBodyPhysComponent::StartFall(double Now, bool bConsciousFall, const TCHAR* Why)
{
	if (!bAnimReady || !Anim.IsValid())
	{
		return;
	}
	const FBRBodyPhysCfg& Cf = C();
	// which way the body goes: the bullet carries it (front hit -> back / side, back hit -> forward); a give-way side wins
	const FVector Fw = CompAxis(0), Rt = CompAxis(2);
	const float Fr = static_cast<float>(-FVector::DotProduct(LastHitDir, Fw));
	const float Sd = static_cast<float>(FVector::DotProduct(LastHitDir, Rt));   // > 0: bullet travels toward the body's right (hit from the left)
	const TArray<FString>* L = &Cf.DeathFront;
	if (GiveWaySide != 0)
	{
		L = GiveWaySide < 0 ? &Cf.DeathLeft : &Cf.DeathRight;
	}
	else if (FMath::Abs(Sd) > FMath::Abs(Fr) * 1.5f && FMath::Abs(Sd) > 0.5f)
	{
		L = Sd > 0.f ? &Cf.DeathLeft : &Cf.DeathRight;
	}
	else if (Fr < -0.3f)
	{
		L = &Cf.DeathBack;
	}
	UAnimSequence* A = PickClip(*L);
	if (!A)
	{
		return;
	}
	const float Wt = Mode == EBRBodyMode::Flaccid ? Cf.DeathWeightFlaccid : Cf.DeathWeightFall;
	Anim->SetDeath(A, Wt, Cf.DeathBlendInS, Cf.DeathRate, 0.f);
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s fall target %s weight %.2f (%s, %s)"), Target.IsValid() ? *Target->GetName() : TEXT("?"), *A->GetName(), Wt,
	       bConsciousFall ? TEXT("conscious") : TEXT("unconscious"), Why);
	if (Mode == EBRBodyMode::Flaccid)
	{
		SetProgram(TEXT("cns"));
	}
	else if (Program == FName(TEXT("idle")) || Program == FName(TEXT("flinch")) || Program == FName(TEXT("stagger")))
	{
		SetProgram(bConsciousFall ? FName(TEXT("faint")) : FName(TEXT("collapse")));
	}
}


// ─── WAVE 8 BEHAVIOR: animated healthy body, physics on hits ─────────────────────────────────────────────────────────
// Why kinematic-while-healthy (the user: "they ragdoll easily"; the brief: walking, fleeing, surrendering): an always-on
// powered ragdoll can stand, but it cannot walk without sliding feet or a world-space "hand of god" pulling the pelvis
// along; the industry recipe (GTA IV / RDR2 Euphoria, TLOU2 hit reactions, UE GASP powered ragdoll) is authored motion
// while the character is in control and physics from the moment it is hit. So: the brain moves the actor and the anim
// instance plays speed-matched locomotion while the bodies are KINEMATIC (they follow the pose, bullets still hit them);
// EnsurePhysics switches the same bodies to the powered ragdoll in the frame of the hit (before the impulse), carrying the
// walking / running velocity; after a non-incapacitating hit the body hands back to the animation (WantReturn).

void UBRBodyPhysComponent::EnterAnimated(double Now, const TCHAR* Why)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B || !PC)
	{
		return;
	}
	for (FCtl& Ct : Ctls)
	{
		if (Ct.bSevered)
		{
			continue;
		}
		if (Ct.Kind != 3 && Ct.bAppTarget)
		{
			PC->SetControlTarget(Ct.Name, FPhysicsControlTarget(), true, true, false);
		}
		PC->SetControlEnabled(Ct.Name, false, true, false);
		Ct.AppAng = Ct.AppLin = Ct.AppDamp = -1.f;
		Ct.bAppTarget = false;
		Ct.AppQ = FQuat::Identity;
		Ct.AppPos = FVector::ZeroVector;
		Ct.DropT0 = -1.0;
	}
	PC->UpdateControls(0.f);
	B->SetAllBodiesBelowSimulatePhysics(PelvisBone, false, true);
	B->SetAllBodiesPhysicsBlendWeight(0.f);   // the mesh shows the animation; the kinematic bodies follow it for collision
	B->bPauseAnims = false;
	SetGroundNotify(false);
	Reach[0].bOn = Reach[1].bOn = false;
	Startle.T0 = -1.0;
	ProtectT0 = -1.0;
	ReturnT0 = -1.0;
	ReleaseAwake();
	EnterMode(EBRBodyMode::Animated, Now, Why);
}

bool UBRBodyPhysComponent::EnsurePhysics(const TCHAR* Why)
{
	UWorld* W = GetWorld();
	USkeletalMeshComponent* B = Body.Get();
	if (!W || !B || !PC)
	{
		return false;
	}
	if (ReturnT0 >= 0.0)
	{
		ReturnT0 = -1.0;   // hit during the hand-back blend: full physics again
		B->SetAllBodiesPhysicsBlendWeight(1.f);
	}
	if (Mode != EBRBodyMode::Animated)
	{
		return false;
	}
	const double Now = W->GetTimeSeconds();
	for (FCtl& Ct : Ctls)
	{
		if (Ct.bSevered || Ct.Kind == 3)
		{
			continue;
		}
		PC->SetControlEnabled(Ct.Name, true, true, false);
		Ct.AppAng = Ct.AppLin = Ct.AppDamp = -1.f;
	}
	B->SetAllBodiesBelowSimulatePhysics(PelvisBone, true, true);
	B->SetAllBodiesPhysicsBlendWeight(1.f);
	const FVector V = AnimVel * C().HandoffVelMul;
	if (!V.IsNearlyZero(1.f))
	{
		B->SetAllPhysicsLinearVelocity(V, false);   // a walking / running body keeps its momentum
	}
	B->WakeAllRigidBodies();
	AcquireAwake();
	SpawnLoc = GetOwner() ? GetOwner()->GetActorLocation() : SpawnLoc;   // divergence guard reference
	PhysT0 = Now;
	GuardSnapshot.Reset();
	GuardSnapT = -1.0;
	SettleTimer = 0.f;
	EnterMode(EBRBodyMode::Standing, Now, Why);
	UE_LOG(LogBRBodyPhys, Log, TEXT("BRBODYPHYS %s physics ON (%s), handoff velocity %.0f cm/s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), Why, V.Size());
	return true;
}

void UBRBodyPhysComponent::UpdateAnimated(double Now, float Dt, const FBRVitals& V)
{
	const FBRBodyPhysCfg& Cf = C();
	if (PC)
	{
		PC->UpdateTargetCaches(Dt);   // keep the target cache fresh: no target-velocity spike in the frame physics takes over
	}
	{
		const float Tau = V.Tone < ToneS ? 0.25f : 1.f;
		ToneS += (FMath::Clamp(V.Tone, 0.f, 1.f) - ToneS) * (1.f - FMath::Exp(-Dt / Tau));
	}
	if (V.State == EBRConsciousness::Dead)
	{
		bDead = true;
	}
	if (V.IncapCause == TEXT("cns") && V.TIncap >= 0.0 && !(bCordOnly && !bWoundCNS))
	{
		bCNS = true;
	}
	// anything the vitals say the body cannot do on its own legs needs the physics body (UpdateMode takes it from there)
	const bool bNeed = !Conscious(V) || !V.bCanStand || V.Tone < Cf.StandTone || V.State == EBRConsciousness::Impaired || bCNS;
	if (bNeed)
	{
		EnsurePhysics(TEXT("vitals"));
	}
}

bool UBRBodyPhysComponent::WantReturn(double Now, const FBRVitals& V) const
{
	const FBRBodyPhysCfg& Cf = C();
	if (!BodyPhysKinematicWanted() || Mode != EBRBodyMode::Standing || ReturnT0 >= 0.0)
	{
		return false;
	}
	if (!Conscious(V) || !V.bCanStand || V.State != EBRConsciousness::Alert || V.Tone < Cf.WeakeningTone || bIncap || bCordOnly)
	{
		return false;
	}
	if (GroupLock[(int32)EBRBodyGroup::LegL] < 1.f || GroupLock[(int32)EBRBodyGroup::LegR] < 1.f || GroupLock[(int32)EBRBodyGroup::Spine] < 1.f)
	{
		return false;
	}
	if (LastHitT >= 0.0 && Now - LastHitT < Cf.ReturnAfterS)
	{
		return false;
	}
	if ((Startle.T0 > 0.0 && Now < Startle.T0 + Startle.Dur) || ReactAt >= 0.0)
	{
		return false;
	}
	USkeletalMeshComponent* B = Body.Get();
	if (!B || !PC)
	{
		return false;
	}
	FVector Vel;
	GetCom(&Vel);
	if (Vel.Size() > Cf.ReturnMaxComSpeedCmS)
	{
		return false;
	}
	const FBodyInstance* BI = B->GetBodyInstance(PelvisBone);
	if (!BI)
	{
		return false;
	}
	const FVector AnimPelvis = PC->GetCachedBoneTransform(B, PelvisBone).GetLocation();
	return FVector::Dist(BI->GetUnrealWorldTransform().GetLocation(), AnimPelvis) < Cf.ReturnMaxOffsetCm;
}

void UBRBodyPhysComponent::SetBodyDamping(float Lin, float Ang)
{
	USkeletalMeshComponent* B = Body.Get();
	if (!B)
	{
		return;
	}
	for (int32 i = 0; i < BodyBones.Num(); ++i)
	{
		FBodyInstance* BI = B->GetBodyInstance(BodyBones[i]);
		if (!BI || !BI->IsValidBodyInstance())
		{
			continue;
		}
		const FVector2f A = AssetDamping.IsValidIndex(i) ? AssetDamping[i] : FVector2f(0.01f, 0.f);
		BI->LinearDamping = Lin >= 0.f ? Lin : A.X;
		BI->AngularDamping = Ang >= 0.f ? Ang : A.Y;
		BI->UpdateDampingProperties();
	}
}

void UBRBodyPhysComponent::ApplyContactMaterial()
{
	USkeletalMeshComponent* B = Body.Get();
	const FBRBodyPhysCfg& Cf = C();
	if (!B || !Cf.bContactMaterial)
	{
		return;
	}
	// a clothed body on soil / concrete: no bounce (restitution 0, combine Min) and high friction (combine Max); measured
	// clothing-on-ground friction coefficients are ~0.5-1.0 (design value in the upper half: a falling body stops where it
	// lands). The surface type of the asset's material is kept (FX / sounds that key off it).
	if (!ContactMat)
	{
		ContactMat = NewObject<UPhysicalMaterial>(this, TEXT("BRBodyContactMat"));
		const UPhysicalMaterial* Orig = nullptr;
		if (const FBodyInstance* BI = B->GetBodyInstance(PelvisBone))
		{
			Orig = BI->GetSimplePhysicalMaterial();
		}
		if (Orig)
		{
			ContactMat->SurfaceType = Orig->SurfaceType;
			ContactMat->Density = Orig->Density;
		}
	}
	ContactMat->Friction = Cf.ContactFriction;
	ContactMat->StaticFriction = Cf.ContactStaticFriction;
	ContactMat->Restitution = Cf.ContactRestitution;
	ContactMat->bOverrideFrictionCombineMode = true;
	ContactMat->FrictionCombineMode = EFrictionCombineMode::Max;
	ContactMat->bOverrideRestitutionCombineMode = true;
	ContactMat->RestitutionCombineMode = EFrictionCombineMode::Min;
	B->SetPhysMaterialOverride(ContactMat);
	if (Cf.MaxDepenetrationCmS > 0.f)
	{
		for (const FName& Bone : BodyBones)
		{
			if (FBodyInstance* BI = B->GetBodyInstance(Bone))
			{
				BI->SetMaxDepenetrationVelocity(Cf.MaxDepenetrationCmS);
			}
		}
	}
}
