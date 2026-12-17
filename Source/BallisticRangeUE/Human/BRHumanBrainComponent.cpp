// BRHumanBrainComponent.cpp — W8 BEHAVIOR: perception, threat-response state machine, affect, look target, voice, pose
// intent and the kinematic mover of a human target. See the header and Config/BRData/Human/behavior.json (every tunable,
// with its source).
//
// Threat-response model (sources; numbers that the literature lacks are labelled (design) in behavior.json):
//  - Defense cascade: arousal -> (attentive) freezing -> flight / fight -> tonic immobility, with freezing as "flight or fight
//    on hold" (Kozlowska, Walker, McLean & Carrive 2015, "Fear and the Defense Cascade", Harv Rev Psychiatry 23(4):263-287,
//    PMC4495877); human freezing = attentive immobility with heart-rate deceleration, a preparation for action
//    (Roelofs 2017, "Freeze for action", Phil Trans R Soc B 372:20160206; Hagenaars, Oitzl & Roelofs 2014, Neurosci
//    Biobehav Rev 47:165-176). Bracha 2004 ("Freeze, flight, fight, fright, faint", CNS Spectr 9(9):679-685) orders the
//    acute stress responses the same way.
//  - Which response: human threat-scenario choices parallel rodent defence (Blanchard, Hynd, Minke, Minemoto & Blanchard 2001,
//    Neurosci Biobehav Rev 25(7-8):761-770): flight when escape is possible and the threat is not yet close, hiding when
//    there is a place, defensive behaviour / compliance when the threat is close and escape is blocked; replicated across
//    cultures (Shuhama et al. 2008; PLOS ONE 2015). So the flee weight grows with the distance to the threat and the
//    surrender weight with closeness (personality.escapeNearM / escapeFarM).
//  - Surrender: hands up, palms out is the near-universal compliance display; most victims of armed confrontation do not
//    resist (NCVS analysis: Tark & Kleck 2004, Criminology 42(4):861-910), so surrender is the most likely response to a
//    gun pointed at you (personality.surrender 0.62, design).
//  - Weapon focus: victims fixate the weapon (Loftus, Loftus & Messo 1987, Law Hum Behav 11:55-62): the look target
//    alternates between the gun and the player's face.
//  - Tonic immobility / cowering: a last-resort immobility under inescapable threat (Marx, Forsyth, Gallup, Fuse & Lexington
//    2008, Clin Psychol Sci Pract 15(1):74-90); near misses and gunfire at close range raise the cower weight.
//  - Startle: acoustic startle to a sudden loud sound (> ~85-100 dB) with blink 20-40 ms and neck / shoulder flexion within
//    ~120 ms, habituating with repetition (report: "Bullets nudge a torso" section; Davis 1970 for habituation).
//  - Gunshot loudness: 150-170 dB peak SPL at 1 m for unsuppressed firearms (e.g. Lobarinas et al. 2016, Int J Audiol 55
//    Suppl 1:S59-S71, AR-15 ~165 dB), spherical spreading -20 log10(d); arrival delayed by d / 343 m/s.
//  - Knife threat: the 21-foot (6.4 m) Tueller distance (Tueller 1983, "How close is too close?", SWAT Magazine).
//  - Stress-induced analgesia: fear lowers felt pain right after an injury (Butler & Finn 2009, Prog Neurobiol 88(3):184-202);
//    many shooting victims report not feeling the hit at first (Artwohl & Christensen 1997, "Deadly Force Encounters").
//  - Gait: comfortable walking 1.27-1.46 m/s for adults 20-59 (Bohannon 1997, Age Ageing 26:15-19); backward walking is
//    slower and shorter-stepped (~0.5-0.8 m/s); a frightened run 3-4 m/s.
#include "Human/BRHumanBrainComponent.h"

#include "Human/BRHumanBrainConfig.h"
#include "Human/BRBodyPhysComponent.h"
#include "Human/BRHumanAnim.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRVoiceComponent.h"
#include "Weapon/BRShotSubsystem.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Melee/BRMeleeComponent.h"
#include "Game/BRModeSubsystem.h"
#include "Water/BRWaterSubsystem.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Engine/EngineTypes.h"
#include "Engine/HitResult.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/IConsoleManager.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Misc/App.h"
#include "RenderTimer.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBrain, Log, All);

namespace BRHumanBrainLocal
{
	TArray<TWeakObjectPtr<UBRHumanBrainComponent>> GBrains;
	TMap<FName, double> GGroupSaid;   // category -> world time a human last started it (group limiter: no chorus)
	TAutoConsoleVariable<int32> CVarBrain(TEXT("br.human.Brain"), 1, TEXT("W8 BEHAVIOR: 0 = brains inert (humans stand idle), 1 = on"));
	TAutoConsoleVariable<int32> CVarIgnorePlayer(TEXT("br.human.IgnorePlayer"), 0, TEXT("W8 BEHAVIOR: 1 = humans do not perceive the player (aim / presence); gunshots still count"));
	TAutoConsoleVariable<int32> CVarTickOrder(TEXT("br.human.BrainTickOrder"), 1, TEXT("W8 BEHAVIOR: 1 = the body mesh ticks after the brain (same-frame intent); 0 = no tick prerequisite"));
	TAutoConsoleVariable<int32> CVarBrainLog(TEXT("br.human.BrainLog"), 1, TEXT("W8 BEHAVIOR: log state changes / voice lines (BRBRAIN lines)"));
	TAutoConsoleVariable<float> CVarPerfLog(TEXT("br.human.BrainPerfS"), 0.f, TEXT("W8 BEHAVIOR: > 0 logs the brains' game-thread cost + the anim evaluation cost every N seconds (BRBRAIN perf)"));
	uint64 GTickCycles = 0;
	int32 GTicks = 0;
	double GPerfT0 = -1.0;
	uint64 GPerfFrame = 0;
	int32 GPerfFrames = 0;
	double GPerfFrameMs = 0.0, GPerfGameMs = 0.0, GPerfWorstMs = 0.0;

	float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
	float ExpK(float Dt, float Tau) { return Tau <= 1e-4f ? 1.f : 1.f - FMath::Exp(-Dt / Tau); }
	/** Closest distance (cm) between a ray (origin O, unit dir D) and a segment AB; OutT = distance along the ray. */
	float RaySegDist(const FVector& O, const FVector& D, const FVector& A, const FVector& B, float& OutT)
	{
		const FVector U = B - A;
		const FVector W0 = O - A;
		const double a = 1.0, b = FVector::DotProduct(D, U), c = FVector::DotProduct(U, U), d = FVector::DotProduct(D, W0), e = FVector::DotProduct(U, W0);
		const double Den = a * c - b * b;
		double s = 0.0, t = 0.0;
		if (Den > 1e-6)
		{
			t = FMath::Clamp((a * e - b * d) / Den, 0.0, 1.0);
		}
		s = FMath::Max(0.0, FVector::DotProduct(A + U * t - O, D));
		OutT = static_cast<float>(s);
		return static_cast<float>(FVector::Dist(O + D * s, A + U * t));
	}
	float SegPointDist(const FVector& A, const FVector& B, const FVector& P)
	{
		return static_cast<float>(FMath::PointDistToSegment(P, A, B));
	}
	float Hash01(uint32 H) { return static_cast<float>(H & 0xFFFFFF) / static_cast<float>(0xFFFFFF); }
	float YawOf(const FVector& V) { return FMath::RadiansToDegrees(FMath::Atan2(V.Y, V.X)); }
	FVector YawDir(float Deg) { return FVector(FMath::Cos(FMath::DegreesToRadians(Deg)), FMath::Sin(FMath::DegreesToRadians(Deg)), 0.0); }
}

UBRHumanBrainComponent::UBRHumanBrainComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;   // before the body mesh (it waits for us): the anim sees this frame's intent
}

const TCHAR* UBRHumanBrainComponent::StateName(EBRHumanState S)
{
	switch (S)
	{
	case EBRHumanState::Calm: return TEXT("calm");
	case EBRHumanState::Alert: return TEXT("alert");
	case EBRHumanState::Afraid: return TEXT("afraid");
	case EBRHumanState::Surrender: return TEXT("surrender");
	case EBRHumanState::Pleading: return TEXT("pleading");
	case EBRHumanState::Fleeing: return TEXT("fleeing");
	case EBRHumanState::Cowering: return TEXT("cowering");
	case EBRHumanState::Hurt: return TEXT("hurt");
	case EBRHumanState::Incapacitated: return TEXT("incapacitated");
	case EBRHumanState::Unconscious: return TEXT("unconscious");
	case EBRHumanState::Dead: return TEXT("dead");
	}
	return TEXT("?");
}

void UBRHumanBrainComponent::AllBrains(const UWorld* W, TArray<UBRHumanBrainComponent*>& Out)
{
	using namespace BRHumanBrainLocal;
	Out.Reset();
	GBrains.RemoveAll([](const TWeakObjectPtr<UBRHumanBrainComponent>& B) { return !B.IsValid(); });
	for (const TWeakObjectPtr<UBRHumanBrainComponent>& B : GBrains)
	{
		if (B.IsValid() && B->GetWorld() == W)
		{
			Out.Add(B.Get());
		}
	}
}

void UBRHumanBrainComponent::BeginPlay()
{
	Super::BeginPlay();
	ABRHumanTarget* T = Cast<ABRHumanTarget>(GetOwner());
	Target = T;
	if (!T)
	{
		SetComponentTickEnabled(false);
		return;
	}
	BRHumanBrainLocal::GBrains.Add(this);
	WoundH = T->OnWound.AddUObject(this, &UBRHumanBrainComponent::HandleWound);
	if (UWorld* W = GetWorld())
	{
		if (UBRShotSubsystem* S = W->GetSubsystem<UBRShotSubsystem>())
		{
			Shots = S;
			ShotFiredH = S->OnShotFired.AddUObject(this, &UBRHumanBrainComponent::HandleShotFired);
			ShotFinishedH = S->OnShotFinished.AddUObject(this, &UBRHumanBrainComponent::HandleShotFinished);
		}
	}
	// the mesh evaluates after us in the same tick group: it sees this frame's locomotion + pose intent
	if (USkeletalMeshComponent* B = T->GetBody())
	{
		if (BRHumanBrainLocal::CVarTickOrder.GetValueOnGameThread() != 0)
		{
			B->AddTickPrerequisiteComponent(this);
		}
	}
}

void UBRHumanBrainComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (ABRHumanTarget* T = Target.Get())
	{
		T->OnWound.Remove(WoundH);
	}
	if (UBRShotSubsystem* S = Shots.Get())
	{
		S->OnShotFired.Remove(ShotFiredH);
		S->OnShotFinished.Remove(ShotFinishedH);
	}
	BRHumanBrainLocal::GBrains.RemoveAll([this](const TWeakObjectPtr<UBRHumanBrainComponent>& B) { return !B.IsValid() || B.Get() == this; });
	Super::EndPlay(EndPlayReason);
}

// ─── setup ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::TrySetup()
{
	using namespace BRHumanBrainLocal;
	ABRHumanTarget* T = Target.Get();
	if (!T)
	{
		return;
	}
	if (!BodyPhys.IsValid())
	{
		BodyPhys = T->FindComponentByClass<UBRBodyPhysComponent>();
	}
	UBRBodyPhysComponent* Bp = BodyPhys.Get();
	if (!Bp || !Bp->IsReady())
	{
		return;   // waits for the spawner's ground snap + BODYPHYS setup
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	Voice = T->FindComponentByClass<UBRVoiceComponent>();
	USkeletalMeshComponent* B = T->GetBody();
	Anim = B ? Cast<UBRHumanAnimInstance>(B->GetAnimInstance()) : nullptr;
	Home = T->GetActorLocation();
	const FVector Fcs = Bp->GetForwardCS();
	FwdYawOffset = YawOf(Fcs);
	YawDeg = T->GetActorRotation().Yaw + FwdYawOffset;
	if (Cf.bSpawnYawIsFacing && !BRMotionFrozen() && FMath::Abs(FwdYawOffset) > 1.f)
	{
		// the layouts give the direction the person faces (e.g. "face the bench"); the UE5-mannequin mesh faces +Y, so the
		// actor turns by the mesh's own forward offset once (tests with br.human.MotionFreeze keep the raw spawn yaw)
		const float Facing = T->GetActorRotation().Yaw;
		T->SetActorRotation(FRotator(0.f, Facing - FwdYawOffset, 0.f));
		YawDeg = Facing;
	}
	HomeYaw = YawDeg;
	WantYaw = YawDeg;
	// ground under the spawn point: the actor origin is at the feet; keep that offset while walking
	{
		float Gz = 0.f;
		FootOffsetZ = Walkable(Home, Home, Gz) ? static_cast<float>(Home.Z - Gz) : 0.f;
	}
	// personality: stable per placement (key H respawns the same person), different between people; spec overrides
	const uint32 Seed = HashCombine(GetTypeHash(T->GetVariant()), HashCombine(GetTypeHash(FMath::RoundToInt(Home.X / 10.0)), GetTypeHash(FMath::RoundToInt(Home.Y / 10.0))));
	Rng.Initialize(static_cast<int32>(Seed ^ 0x6c8e9cf5u));
	FRandomStream P(static_cast<int32>(Seed * 2654435761u));
	Compliance = P.FRand();
	Flight = P.FRand();
	Timidity = P.FRand();
	Vocal = P.FRand();
	Fearful = P.FRandRange(0.8f, 1.25f);
	Fidget = P.FRand();
	if (const TSharedPtr<FJsonObject> Pj = BRData::Obj(T->GetSpec(), TEXT("personality")))
	{
		Compliance = static_cast<float>(BRData::Num(Pj, TEXT("compliance"), Compliance));
		Flight = static_cast<float>(BRData::Num(Pj, TEXT("flight"), Flight));
		Timidity = static_cast<float>(BRData::Num(Pj, TEXT("timidity"), Timidity));
		Vocal = static_cast<float>(BRData::Num(Pj, TEXT("vocal"), Vocal));
		Fearful = static_cast<float>(BRData::Num(Pj, TEXT("fearfulness"), Fearful));
		Fidget = static_cast<float>(BRData::Num(Pj, TEXT("fidget"), Fidget));
	}
	PersonSeed = Seed;
	SetupAnimInstance(Seed);
	const double Now = GetWorld()->GetTimeSeconds();
	NextPercept = Now + Hash01(Seed >> 3) / FMath::Max(1.f, Cf.PerceptHz);   // staggered perception ticks
	NextGesture = Now + Rand(1.f, Cf.GestureMaxS);
	NextShift = Now + Rand(0.5f, Cf.ShiftMaxS);
	NextLook = Now + Rand(0.2f, Cf.LookMaxS);
	NextWander = Now + Rand(Cf.WanderMinS, Cf.WanderMaxS);
	CalmSince = Now;
	StateT0 = Now;
	bReady = true;
	UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN %s ready: variant %s home %s facing %.0f deg, personality compliance %.2f flight %.2f timidity %.2f vocal %.2f fear x%.2f, voice %s anim %s"),
	       *T->GetName(), *T->GetVariant().ToString(), *Home.ToCompactString(), YawDeg, Compliance, Flight, Timidity, Vocal, Fearful,
	       Voice.IsValid() ? TEXT("yes") : TEXT("no"), Anim.IsValid() ? TEXT("yes") : TEXT("no"));
}

void UBRHumanBrainComponent::SetupAnimInstance(uint32 Seed)
{
	using namespace BRHumanBrainLocal;
	const FBRBrainCfg& Cf = BRBrainCfg();
	const UBRBodyPhysComponent* Bp = BodyPhys.Get();
	const FVector Fcs = Bp ? Bp->GetForwardCS() : FVector(0.0, 1.0, 0.0);
	if (UBRHumanAnimInstance* A = Anim.Get())
	{
		auto LoadClips = [](const TArray<FString>& Paths, TArray<UAnimSequence*>& Out)
		{
			Out.Reset();
			for (const FString& Path : Paths)
			{
				FString Full = Path;
				if (!Full.Contains(TEXT(".")))
				{
					Full += TEXT(".") + FPackageName::GetShortName(Path);
				}
				UAnimSequence* S = LoadObject<UAnimSequence>(nullptr, *Full);
				if (!S)
				{
					UE_LOG(LogBRBrain, Warning, TEXT("BRBRAIN locomotion clip not found: %s"), *Path);
				}
				Out.Add(S);
			}
		};
		TArray<UAnimSequence*> W8, J8;
		LoadClips(Cf.Walk, W8);
		LoadClips(Cf.Jog, J8);
		if (W8.Num() >= 8 && !W8.Contains(nullptr))
		{
			A->SetLocoClips(W8, J8.Num() >= 8 && !J8.Contains(nullptr) ? J8 : TArray<UAnimSequence*>(), Cf.WalkClipMs, Cf.JogClipMs, Cf.WalkMaxMs, Cf.JogFullMs);
		}
		A->SetPersonal(Hash01(Seed));
		A->SetForwardCS(Fcs);
	}
}

// ─── helpers ────────────────────────────────────────────────────────────────────────────────────────────────────────
FVector UBRHumanBrainComponent::HeadPos() const
{
	const ABRHumanTarget* T = Target.Get();
	const USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
	if (B && B->GetBoneIndex(TEXT("head")) != INDEX_NONE)
	{
		return B->GetBoneLocation(TEXT("head"));
	}
	return T ? T->GetActorLocation() + FVector(0, 0, 165) : FVector::ZeroVector;
}

FVector UBRHumanBrainComponent::ChestPos() const
{
	const ABRHumanTarget* T = Target.Get();
	const USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
	if (B && B->GetBoneIndex(TEXT("spine_04")) != INDEX_NONE)
	{
		return B->GetBoneLocation(TEXT("spine_04"));
	}
	return T ? T->GetActorLocation() + FVector(0, 0, 130) : FVector::ZeroVector;
}

float UBRHumanBrainComponent::FacingYaw() const { return YawDeg; }
FVector UBRHumanBrainComponent::FacingDir() const { return BRHumanBrainLocal::YawDir(YawDeg); }

bool UBRHumanBrainComponent::SeesPoint(const FVector& P, float HalfFovDeg) const
{
	// eyes + head turn: the field of view is centred on the facing direction with the head's look offset folded in
	const FVector D = (P - HeadPos()).GetSafeNormal2D();
	const float Cos = static_cast<float>(FVector::DotProduct(D, FacingDir()));
	return Cos >= FMath::Cos(FMath::DegreesToRadians(HalfFovDeg));
}

bool UBRHumanBrainComponent::MoveAllowed() const
{
	const UWorld* W = GetWorld();
	const ABRHumanTarget* T = Target.Get();
	if (!W || !T)
	{
		return false;
	}
	if (BRData::Str(T->GetSpec(), TEXT("behavior")).ToLower() == TEXT("static"))
	{
		return false;
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	if (const UBRModeSubsystem* M = W->GetSubsystem<UBRModeSubsystem>())
	{
		if (const bool* B = Cf.ModeMove.Find(M->GetActiveMode()))
		{
			return *B;
		}
	}
	return true;
}

FVector UBRHumanBrainComponent::ClampToArea(const FVector& P) const
{
	const FBRBrainCfg& Cf = BRBrainCfg();
	FVector Q = P;
	Q.X = FMath::Clamp(Q.X, Cf.BoundsMin.X, Cf.BoundsMax.X);
	Q.Y = FMath::Clamp(Q.Y, Cf.BoundsMin.Y, Cf.BoundsMax.Y);
	FVector D = Q - Home;
	D.Z = 0.0;
	const double Max = Cf.MaxFromHomeM * 100.0;
	if (D.Size() > Max)
	{
		Q = Home + D.GetSafeNormal() * Max;
		Q.Z = P.Z;
	}
	return Q;
}

bool UBRHumanBrainComponent::Walkable(const FVector& From, const FVector& To, float& OutZ) const
{
	const UWorld* W = GetWorld();
	const FBRBrainCfg& Cf = BRBrainCfg();
	if (!W)
	{
		return false;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrainGround), false, GetOwner());
	FCollisionObjectQueryParams Obj(ECC_WorldStatic);
	FHitResult H;
	const FVector Feet(To.X, To.Y, From.Z - FootOffsetZ);
	const FVector S = Feet + FVector(0, 0, Cf.MaxStepCm);
	const FVector E = Feet - FVector(0, 0, Cf.MaxDropCm);
	if (!W->LineTraceSingleByObjectType(H, S, E, Obj, Q))
	{
		return false;   // no ground (edge, hole)
	}
	if (H.ImpactNormal.Z < 0.82)
	{
		return false;   // steeper than ~35 deg (berm face): not walkable
	}
	if (const UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>())
	{
		if (Wa->IsLakeReady() && Wa->GetDepthCm(H.ImpactPoint) > Cf.LakeDepthCm)
		{
			return false;   // the lake
		}
	}
	OutZ = static_cast<float>(H.ImpactPoint.Z);
	return true;
}

bool UBRHumanBrainComponent::ScriptWalkable(const FVector& From, const FVector& To, float& OutZ) const
{
	// W13 HOSTILE: scripted moves (mission people) step over / onto low props instead of freezing in front of them. The
	// plain test rejects any ground hit steeper than ~35 deg, which on the full map includes the bevelled edges of the
	// detail / clutter meshes at foot level (m2: Varga stopped dead at a 15 cm edge, Hollis on a mat edge at his spawn):
	// the capsule probes (bottom maxStepCm up) never see such props, so the steering kept pointing into them. Here the
	// height change decides: the next step and the ground 35 cm beyond must both be within maxStepCm of the feet (no
	// edge / hole, no lake). A berm face rises more than that over 35 cm and stays blocked.
	if (Walkable(From, To, OutZ))
	{
		return true;
	}
	const UWorld* W = GetWorld();
	const FBRBrainCfg& Cf = BRBrainCfg();
	const FVector Dir = (To - From).GetSafeNormal2D();
	if (!W || Dir.IsNearlyZero())
	{
		return false;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrainGroundStep), false, GetOwner());
	const FCollisionObjectQueryParams Obj(ECC_WorldStatic);
	const UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>();
	const float FeetZ = static_cast<float>(From.Z) - FootOffsetZ;
	auto GroundNear = [&](const FVector& P, float& Z) -> bool
	{
		FHitResult H;
		const FVector Feet(P.X, P.Y, FeetZ);
		if (!W->LineTraceSingleByObjectType(H, Feet + FVector(0, 0, Cf.MaxStepCm), Feet - FVector(0, 0, Cf.MaxDropCm), Obj, Q))
		{
			return false;
		}
		if (Wa && Wa->IsLakeReady() && Wa->GetDepthCm(H.ImpactPoint) > Cf.LakeDepthCm)
		{
			return false;
		}
		Z = static_cast<float>(H.ImpactPoint.Z);
		return FMath::Abs(Z - FeetZ) <= Cf.MaxStepCm;
	};
	float Z0 = 0.f, Z1 = 0.f;
	if (GroundNear(To, Z0) && GroundNear(To + Dir * 35.0, Z1))
	{
		OutZ = Z0;
		return true;
	}
	return false;
}

FVector UBRHumanBrainComponent::Steer(const FVector& Want, float Speed) const
{
	const UWorld* W = GetWorld();
	const ABRHumanTarget* T = Target.Get();
	const FBRBrainCfg& Cf = BRBrainCfg();
	if (!W || !T || Want.IsNearlyZero())
	{
		return Want;
	}
	const FVector Loc = T->GetActorLocation();
	const FVector Base = Loc + FVector(0, 0, Cf.MaxStepCm + Cf.HalfHeightCm - FootOffsetZ);
	float Look = FMath::Max(60.f, Speed * 100.f * Cf.LookaheadS + Cf.RadiusCm);
	if (bScriptMove && ScriptGoalDistCm > 0.f)
	{
		// W13 HOSTILE: a scripted goal next to a wall / stand: an obstacle BEYOND the goal does not block the last metre
		// (the m5 carrier stopped 1 m short of its goal, "boxed in", with its probes reaching 2.4 m past it)
		Look = FMath::Min(Look, FMath::Max(40.f, ScriptGoalDistCm + 10.f));
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrainSteer), false, GetOwner());
	// W13 HOSTILE: what the person carries is not an obstacle (a live charge / prop actor attached to the body blocked every
	// probe direction: the m5 carrier never moved). Ordinary humans carry nothing: no change for them.
	if (GetDriver())
	{
		TArray<AActor*> Carried;
		GetOwner()->GetAttachedActors(Carried, true, true);
		Q.AddIgnoredActors(Carried);
	}
	FCollisionObjectQueryParams Obj;
	Obj.AddObjectTypesToQuery(ECC_WorldStatic);
	Obj.AddObjectTypesToQuery(ECC_WorldDynamic);
	Obj.AddObjectTypesToQuery(ECC_Pawn);
	Obj.AddObjectTypesToQuery(ECC_PhysicsBody);
	const FCollisionShape Cap = FCollisionShape::MakeCapsule(Cf.RadiusCm, Cf.HalfHeightCm);
	// other people: keep a personal distance (separation)
	FVector Sep = FVector::ZeroVector;
	TArray<UBRHumanBrainComponent*> All;
	AllBrains(W, All);
	for (const UBRHumanBrainComponent* O : All)
	{
		if (O == this || !O->GetOwner()) continue;
		FVector D = Loc - O->GetOwner()->GetActorLocation();
		D.Z = 0.0;
		const double Dist = D.Size();
		if (Dist > 1.0 && Dist < Cf.AvoidHumansCm)
		{
			Sep += D / Dist * (1.0 - Dist / Cf.AvoidHumansCm);
		}
	}
	const FVector W0 = (Want.GetSafeNormal2D() + Sep * 0.8).GetSafeNormal2D();
	static const float Angles[] = { 0.f, 25.f, -25.f, 50.f, -50.f, 80.f, -80.f, 115.f, -115.f, 150.f, -150.f };
	// W13 HOSTILE: a scripted move round a wide obstacle (a target stand + sandbags on the m5 pack run) dithered left / right
	// in front of it (the first free angle alternates sides) until it gave up: it now keeps the side it last stepped to
	// until the straight line is free again (no change for ordinary humans: bScriptMove is only set by a driver)
	static const float AnglesSide[] = { 0.f, 25.f, 50.f, 80.f, 115.f, -25.f, -50.f, -80.f, -115.f, 150.f, -150.f };
	const bool bKeepSide = bScriptMove && ScriptSteerSide != 0;
	FVector StepOverDir = FVector::ZeroVector;   // W13 HOSTILE: first free heading that needs a step over a low prop
	int8 StepOverSide = 0;
	const float SideSign = bKeepSide ? static_cast<float>(ScriptSteerSide) : (Flight > 0.5f ? 1.f : -1.f);   // each person prefers a side (no symmetric dithering)
	for (const float A : (bKeepSide ? AnglesSide : Angles))
	{
		const FVector D = W0.RotateAngleAxis(A * SideSign, FVector::UpVector);
		FHitResult H;
		const bool bBlocked = W->SweepSingleByObjectType(H, Base, Base + D * Look, FQuat::Identity, Obj, Cap, Q);
		if (bBlocked && H.GetActor() && H.GetActor() == UGameplayStatics::GetPlayerPawn(W, 0) && A == 0.f && Goal == EGoal::Back)
		{
			continue;
		}
		if (!bBlocked)
		{
			// and solid ground ahead (no ledges, no water)
			float Gz = 0.f;
			if (bScriptMove)
			{
				// W13 HOSTILE: a scripted move also checks the ground right in front (35 cm: the capsule does not see props
				// lower than maxStepCm): plainly walkable first, a low prop it can step over only when nothing better is free
				if (ScriptWalkable(Loc, Loc + D * FMath::Min(Look, 120.f), Gz))
				{
					float Gn = 0.f;
					if (Walkable(Loc, Loc + D * 35.f, Gn))
					{
						ScriptSteerSide = A == 0.f ? 0 : static_cast<int8>(FMath::Sign(A * SideSign));
						return D;
					}
					if (ScriptWalkable(Loc, Loc + D * 35.f, Gn) && StepOverDir.IsNearlyZero())
					{
						StepOverDir = D;
						StepOverSide = A == 0.f ? 0 : static_cast<int8>(FMath::Sign(A * SideSign));
					}
				}
				continue;
			}
			if (Walkable(Loc, Loc + D * FMath::Min(Look, 120.f), Gz))
			{
				return D;
			}
		}
	}
	if (!StepOverDir.IsNearlyZero())
	{
		ScriptSteerSide = StepOverSide;   // W13 HOSTILE: only a step over a low prop is free
		return StepOverDir;
	}
	return FVector::ZeroVector;   // boxed in: stop
}

// ─── events from the world ──────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::Startle(double Now, float Amp, bool bDuck)
{
	ShockS = FMath::Max(ShockS, FMath::Clamp(Amp, 0.f, 1.f));
	if (bDuck)
	{
		DuckUntil = Now + 0.25 + 0.5 * Amp;   // duck / flinch reflex (shoulders up, head down, knees flex)
		DuckAmp = FMath::Max(DuckAmp, Amp);
	}
}

void UBRHumanBrainComponent::Event(double Now, const FVector& From, float FearLevel)
{
	const float Prev = EventFear;
	EventFear = FMath::Max(EventFear, FMath::Clamp(FearLevel, 0.f, 1.f));
	if (EventFear > Prev + 0.02f || ThreatLoc.IsNearlyZero())
	{
		ThreatLoc = From;
	}
	LastEventT = Now;
}

void UBRHumanBrainComponent::HandleShotFired(const FBRShotRequest& R)
{
	using namespace BRHumanBrainLocal;
	const UWorld* W = GetWorld();
	if (!W || !bReady)
	{
		return;
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	const double Now = W->GetTimeSeconds();
	FShotRec Rec;
	Rec.FireT = Now;
	Rec.Muzzle = R.MuzzleCm;
	Rec.Dir = R.Dir.GetSafeNormal();
	Rec.Gun = R.GunId;
	RecentShots.Add(Rec);
	if (RecentShots.Num() > 16) RecentShots.RemoveAt(0);
	const FVector Me = HeadPos();
	const float Dm = FMath::Max(1.f, static_cast<float>(FVector::Dist(Me, R.MuzzleCm)) / 100.f);
	const float* Db0 = Cf.ShotDb.Find(R.GunId);
	FHeard H;
	{
		// W13 HOSTILE: a trusting listener (VIP / agent) and a friendly shooter (the player, an agent): startle only
		const IBRBrainDriver* Dr = GetDriver();
		const AActor* Sh = R.Shooter.Get();
		const bool bPlayerShot = !Sh || Sh == UGameplayStatics::GetPlayerPawn(W, 0);
		H.bFriendly = Dr && Dr->BrainTrustsPlayer() && (bPlayerShot || bHearFriendly);
	}
	H.From = R.MuzzleCm;
	H.Db = (Db0 ? *Db0 : Cf.ShotDbDefault) - 20.f * FMath::LogX(10.f, Dm);   // spherical spreading
	H.At = Now + Dm / FMath::Max(1.f, Cf.SoundMs);
	const float Cos = static_cast<float>(FVector::DotProduct(Rec.Dir, (Me - R.MuzzleCm).GetSafeNormal()));
	H.DirFactor = FMath::Lerp(Cf.AwayShotMul, 1.f, FMath::Clamp(Cos, 0.f, 1.f));
	Pending.Add(H);
	// near miss: the bullet's line passes within nearMissM of the head / chest (the path is straight to within a few cm over
	// tens of metres); the crack arrives when the bullet passes (~350-900 m/s), unless something stops it first
	float Along = 0.f;
	const float Miss = FMath::Min(RaySegDist(R.MuzzleCm, Rec.Dir, ChestPos(), Me, Along), 1e9f) / 100.f;
	if (Along > 100.f && Miss < Cf.NearMissM && Miss > 0.25f && Rec.Dir.Size() > 0.5)   // < 25 cm is a hit: WOUND handles it
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrainNearMiss), false, GetOwner());
		if (R.Shooter.IsValid()) Q.AddIgnoredActor(R.Shooter.Get());
		if (APawn* Pl = UGameplayStatics::GetPlayerPawn(GetWorld(), 0)) Q.AddIgnoredActor(Pl);   // the muzzle is inside the shooter
		FHitResult Hb;
		const FVector Pass = R.MuzzleCm + Rec.Dir * Along;
		const bool bBlocked = GetWorld()->LineTraceSingleByChannel(Hb, R.MuzzleCm + Rec.Dir * 60.0, Pass, ECC_Visibility, Q) && Hb.GetActor() != GetOwner();
		if (!bBlocked)
		{
			FHeard Nm;
			Nm.From = R.MuzzleCm;
			Nm.Db = -1.f;   // marks a near miss (handled in ProcessSounds)
			Nm.DirFactor = 1.f - Miss / FMath::Max(0.1f, Cf.NearMissM);
			Nm.At = Now + Along / 100.f / 600.f;
			Nm.bFriendly = H.bFriendly;
			Pending.Add(Nm);
		}
	}
}

void UBRHumanBrainComponent::HandleShotFinished(const FBRShotOutcome& O)
{
	const UWorld* W = GetWorld();
	ABRHumanTarget* T = Target.Get();
	if (!W || !T || !bReady)
	{
		return;
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	const double Now = W->GetTimeSeconds();
	// the bullet's path: muzzle of the matching shot -> impact (straight line; drop is negligible inside the near-miss scale)
	const FShotRec* Best = nullptr;
	for (const FShotRec& S : RecentShots)
	{
		if (!Best || FMath::Abs(S.FireT - O.FireWorldTimeS) < FMath::Abs(Best->FireT - O.FireWorldTimeS)) Best = &S;
	}
	if (!Best)
	{
		return;
	}
	if (O.HitActor.Get() == T)
	{
		return;   // hit me: HandleWound reacts
	}
	for (const TWeakObjectPtr<AActor>& A : O.Through)
	{
		if (A.Get() == T) return;
	}
	// the bullet passing by is handled at the trigger pull (HandleShotFired); here: it struck the ground / an object close by
	if (O.Card.ImpactCm.IsNearlyZero())
	{
		return;
	}
	const float Near = static_cast<float>(FVector::Dist(O.Card.ImpactCm, T->GetActorLocation())) * 1.3f / 100.f;
	if (const IBRBrainDriver* Dr = GetDriver(); Dr && Dr->BrainTrustsPlayer())
	{
		if (Near < Cf.NearMissM) Startle(Now, 0.6f, true);   // W13 HOSTILE: the detail's round struck close by: a flinch, no fear
		return;
	}
	if (Near < Cf.NearMissM)
	{
		// supersonic crack / impact right next to them: a big startle + duck and a strong fear event
		const float K = 1.f - Near / FMath::Max(0.1f, Cf.NearMissM);
		Startle(Now, 0.7f + 0.3f * K, true);
		Event(Now, Best->Muzzle, Cf.NearMissFear * (0.7f + 0.3f * K));
		bShotsContext = true;
		if (BRHumanBrainLocal::CVarBrainLog.GetValueOnGameThread())
		{
			UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN %s impact near the feet %.2f m (%s)"), *T->GetName(), Near / 1.3f, *O.GunId.ToString());
		}
	}
}

void UBRHumanBrainComponent::HandleWound(const FBRWoundEvent& W)
{
	using namespace BRHumanBrainLocal;
	ABRHumanTarget* T = Target.Get();
	UWorld* World = GetWorld();
	if (!T || !World)
	{
		return;
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	const double Now = World->GetTimeSeconds();
	// the wound: where (bone-local point + normal, for the hand), how bad (pain)
	FWoundRec R;
	R.Bone = W.EntryBone.IsNone() ? T->NearestBone(W.EntryWorld) : W.EntryBone;
	R.T = Now;
	if (USkeletalMeshComponent* B = T->GetBody())
	{
		const int32 Bi = B->GetBoneIndex(R.Bone);
		if (Bi != INDEX_NONE)
		{
			const FTransform Bt = B->GetBoneTransform(Bi);
			R.Local = Bt.InverseTransformPosition(W.EntryWorld);
			R.Normal = Bt.InverseTransformVectorNoScale(W.EntryNormal.IsNearlyZero() ? -W.DirWorld : W.EntryNormal).GetSafeNormal();
		}
	}
	const FString Bn = R.Bone.ToString().ToLower();
	R.Side = Bn.EndsWith(TEXT("_l")) || Bn.Contains(TEXT("_l_")) ? -1 : (Bn.EndsWith(TEXT("_r")) || Bn.Contains(TEXT("_r_")) ? 1 : 0);
	R.bArm = Bn.StartsWith(TEXT("upperarm")) || Bn.StartsWith(TEXT("lowerarm")) || Bn.StartsWith(TEXT("hand")) || Bn.StartsWith(TEXT("clavicle"));
	R.bLeg = Bn.StartsWith(TEXT("thigh")) || Bn.StartsWith(TEXT("calf")) || Bn.StartsWith(TEXT("foot"));
	R.Severity = FMath::Clamp(Cf.PainMin + W.DepositedJ * Cf.PainPerJ + (W.bStructural ? Cf.PainStructural : 0.f), 0.f, 1.f);
	Wounds.Add(R);
	if (R.bArm && R.Side != 0 && W.bStructural)
	{
		bArmOut[R.Side < 0 ? 0 : 1] = true;
	}
	if (R.bLeg && R.Side != 0)
	{
		LegHurtSide = R.Side;
		LegHurt = FMath::Max(LegHurt, FMath::Clamp(0.5f + R.Severity, 0.f, 1.f));
	}
	// pain (stress-induced analgesia applied at output), fear (being shot is the strongest threat there is), startle
	PainTarget = 1.f - (1.f - PainTarget) * (1.f - R.Severity);
	if (PainStartT < Now) PainStartT = Now + Cf.PainDelayS;
	Startle(Now, 1.f, false);
	FVector From = W.EntryWorld - W.DirWorld.GetSafeNormal() * 1000.0;
	if (RecentShots.Num() > 0) From = RecentShots.Last().Muzzle;
	Event(Now, From, Cf.HurtFear);
	bShotsContext = true;
	// tell the people around (they saw / heard it)
	if (!bWoundedNotified || Now - Wounds[0].T > 3.0)
	{
		bWoundedNotified = true;
		TArray<UBRHumanBrainComponent*> All;
		AllBrains(World, All);
		const FVector Me = HeadPos();
		for (UBRHumanBrainComponent* O : All)
		{
			if (O != this) O->NotifyWitness(Me, Cf.WitnessFear, false);
		}
	}
	if (CVarBrainLog.GetValueOnGameThread())
	{
		UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN %s wounded at %s (sev %.2f, arm %d leg %d side %d) state %s"), *T->GetName(), *R.Bone.ToString(), R.Severity, R.bArm ? 1 : 0,
		       R.bLeg ? 1 : 0, R.Side, StateName(State));
	}
}

void UBRHumanBrainComponent::NotifyWitness(const FVector& Where, float FearLevel, bool bFall)
{
	using namespace BRHumanBrainLocal;
	const UWorld* W = GetWorld();
	if (!W || !bReady || State == EBRHumanState::Dead || State == EBRHumanState::Unconscious)
	{
		return;
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	const FVector Me = HeadPos();
	const float D = static_cast<float>(FVector::Dist(Me, Where)) / 100.f;
	if (D > Cf.WitnessRangeM)
	{
		return;
	}
	// close by they hear the scream / the fall even without seeing it; further away they must see it
	bool bSeen = D < Cf.WitnessCloseM;
	if (!bSeen && SeesPoint(Where, Cf.FovDeg))
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrainWitness), false, GetOwner());
		FHitResult H;
		bSeen = !W->LineTraceSingleByChannel(H, Me, Where, ECC_Visibility, Q) || FVector::Dist(H.ImpactPoint, Where) < 60.0;
	}
	if (!bSeen)
	{
		return;
	}
	const double Now = W->GetTimeSeconds();
	const float K = 1.f - 0.6f * FMath::Clamp(D / Cf.WitnessRangeM, 0.f, 1.f);
	// the threat is the shooter, if one fired recently; else the place it happened
	FVector From = Where;
	if (RecentShots.Num() > 0 && Now - RecentShots.Last().FireT < 3.0) From = RecentShots.Last().Muzzle;
	Event(Now, From, FearLevel * K);
	if (FearLevel >= 0.5f)
	{
		Startle(Now, bFall ? 0.4f : 0.7f, !bFall);
		bShotsContext = true;
	}
}

// ─── perception ─────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::Perceive(double Now, float Dt)
{
	using namespace BRHumanBrainLocal;
	const FBRBrainCfg& Cf = BRBrainCfg();
	UWorld* W = GetWorld();
	AimThreat = PresenceThreat = KatanaThreatV = 0.f;
	bSeesPlayer = false;
	bAimSeen = false;
	APawn* Pl = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
	if (!Pl || CVarIgnorePlayer.GetValueOnGameThread() != 0)
	{
		AimTime = 0.f;
		bAimedAt = false;
		return;
	}
	// the player's eyes + aim: the pawn's own camera and control rotation (not the view target: test cameras do not count)
	FVector Eye;
	FRotator ViewRot;
	Pl->GetActorEyesViewPoint(Eye, ViewRot);
	const ABRWeaponCharacter* Wc = Cast<ABRWeaponCharacter>(Pl);
	if (Wc && Wc->Camera)
	{
		Eye = Wc->Camera->GetComponentLocation();
	}
	ViewRot = Pl->GetViewRotation();
	const FVector AimDir = ViewRot.Vector();
	PlayerEye = Eye;
	PlayerGun = Eye + AimDir * 45.0 - FVector(0, 0, 12.0);
	const UBRMeleeComponent* Melee = Pl->FindComponentByClass<UBRMeleeComponent>();
	bKatana = Melee && Melee->IsEquipped();
	bAds = Wc && Wc->GetAds() > 0.5f;
	const FVector Me = HeadPos();
	const FVector Chest = ChestPos();
	PlayerDistPrev = PlayerDist;
	PlayerDist = static_cast<float>(FVector::Dist2D(Me, Eye)) / 100.f;
	ClosingMs = PlayerDistPrev < 1e8f ? FMath::Lerp(ClosingMs, (PlayerDistPrev - PlayerDist) / FMath::Max(0.02f, Dt), 0.5f) : 0.f;
	// can they see the player? field of view of the facing (eyes + head turn) and a clear line of sight
	const bool bInFov = SeesPoint(Eye, Cf.FovDeg);
	if (Now >= NextLos)
	{
		NextLos = Now + Cf.LosIntervalS;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBrainLos), false, GetOwner());
		Q.AddIgnoredActor(Pl);
		FHitResult H;
		bLos = !W->LineTraceSingleByChannel(H, Me + FacingDir() * 12.0, Eye, ECC_Visibility, Q);
	}
	bSeesPlayer = bInFov && bLos;
	if (!bSeesPlayer)
	{
		// they do not know the gun is on them (their back is turned / it is hidden)
		AimTime = FMath::Max(0.f, AimTime - 2.f * Dt);
		bAimedAt = AimTime > Cf.AimDwellS;
		return;
	}
	// armed person nearby / approaching
	if (PlayerDist < Cf.PresenceRangeM)
	{
		PresenceThreat = Cf.PresenceThreat * (1.f - 0.5f * PlayerDist / Cf.PresenceRangeM);
	}
	if (PlayerDist < Cf.ApproachRangeM && ClosingMs > Cf.ApproachSpeedMs)
	{
		PresenceThreat = FMath::Max(PresenceThreat, Cf.ApproachThreat * (1.f - 0.5f * PlayerDist / Cf.ApproachRangeM));
	}
	if (PlayerDist < Cf.CloseM)
	{
		PresenceThreat = FMath::Max(PresenceThreat, Cf.CloseThreat);
	}
	if (bKatana)
	{
		// a drawn blade inside the Tueller distance
		if (PlayerDist < Cf.KatanaRangeM)
		{
			const float K = Smooth01((Cf.KatanaRangeM - PlayerDist) / FMath::Max(0.1f, Cf.KatanaRangeM - Cf.KatanaCloseM));
			KatanaThreatV = FMath::Lerp(Cf.KatanaThreat, Cf.KatanaCloseThreat, K);
		}
		AimTime = 0.f;
		bAimedAt = false;
		return;
	}
	// the gun on the body: closest distance of the aim ray to the pelvis -> head segment, within body radius + a few degrees
	const ABRHumanTarget* T = Target.Get();
	const FVector Pelvis = T ? T->GetPelvisLocation() : Chest - FVector(0, 0, 40);
	float Along = 0.f;
	const float Miss = RaySegDist(Eye, AimDir, Pelvis, Me + FVector(0, 0, 10), Along);
	const float Allow = Cf.AimBodyRadiusCm + Along * FMath::Tan(FMath::DegreesToRadians(Cf.AimConeDeg));
	const bool bOn = Along > 50.f && Miss < Allow && Along / 100.f < Cf.AimMaxRangeM;
	// noticing a gun pointed at you needs the shooter near the centre of the visual field
	bAimSeen = bOn && SeesPoint(Eye, Cf.GunFovDeg);
	AimTime = bAimSeen ? AimTime + Dt : FMath::Max(0.f, AimTime - 1.5f * Dt);
	const bool bWas = bAimedAt;
	bAimedAt = AimTime > Cf.AimDwellS;
	if (bAimedAt)
	{
		if (!bWas) AimOnsetT = Now;
		LastAimT = Now;
		const float Near = FMath::Clamp((PlayerDist - Cf.AimNearM) / FMath::Max(1.f, Cf.AimMaxRangeM - Cf.AimNearM), 0.f, 1.f);
		AimThreat = FMath::Lerp(1.f, Cf.AimFarThreat, FMath::Sqrt(Near)) * (bAds ? Cf.AimAdsMul : Cf.AimHipMul);
		ThreatLoc = Eye;
	}
	if (const IBRBrainDriver* Dr = GetDriver(); Dr && Dr->BrainTrustsPlayer())
	{
		// W13 HOSTILE: the protectee / an agent does not fear its own detail's guns (bAimedAt stays: mission conditions)
		AimThreat = PresenceThreat = KatanaThreatV = 0.f;
	}
	if (PresenceThreat > 0.f || KatanaThreatV > 0.f || AimThreat > 0.f)
	{
		ThreatLoc = Eye;
	}
}

void UBRHumanBrainComponent::ProcessSounds(double Now)
{
	const FBRBrainCfg& Cf = BRBrainCfg();
	for (int32 i = Pending.Num() - 1; i >= 0; --i)
	{
		const FHeard H = Pending[i];
		if (H.At > Now)
		{
			continue;
		}
		Pending.RemoveAt(i);
		if (H.bFriendly)
		{
			// W13 HOSTILE: the detail's own shots: an involuntary startle / duck, no fear, no threat location
			const float Loud = H.Db < 0.f ? 0.8f : FMath::Clamp((H.Db - Cf.StartleDb) / 40.f, 0.f, 1.f);
			if (Loud > 0.f)
			{
				Startle(Now, Loud * (1.f - Habit), Loud * (1.f - Habit) > 0.25f);
				Habit = FMath::Min(0.85f, Habit + Cf.HabitPerShot);
			}
			continue;
		}
		if (H.Db < 0.f)
		{
			// a near miss (supersonic crack / the whiz right past the head): big startle + duck, strong fear
			const float K = FMath::Clamp(H.DirFactor, 0.f, 1.f);
			Startle(Now, 0.7f + 0.3f * K, true);
			Event(Now, H.From, Cf.NearMissFear * (0.7f + 0.3f * K));
			bShotsContext = true;
			if (BRHumanBrainLocal::CVarBrainLog.GetValueOnGameThread())
			{
				UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN %s near miss (bullet passed %.2f m away)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
				       (1.f - K) * Cf.NearMissM);
			}
			continue;
		}
		// startle habituates with repeated reports; fear does not (it sensitises)
		if (H.Db > Cf.StartleDb)
		{
			const float Loud = FMath::Clamp((H.Db - Cf.StartleDb) / 40.f, 0.f, 1.f);
			Startle(Now, Loud * (1.f - Habit), Loud * (1.f - Habit) > 0.25f);
			Habit = FMath::Min(0.85f, Habit + Cf.HabitPerShot);
		}
		const float F = FMath::Clamp((H.Db - Cf.FearDb0) / FMath::Max(1.f, Cf.FearDb1 - Cf.FearDb0), 0.f, 1.f) * Cf.ShotFearMax * H.DirFactor;
		if (F > 0.01f)
		{
			Event(Now, H.From, F);
			bShotsContext = true;
		}
	}
}

// ─── affect ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::UpdateAffect(double Now, float Dt, const FBRVitals& V)
{
	using namespace BRHumanBrainLocal;
	const FBRBrainCfg& Cf = BRBrainCfg();
	EventFear *= FMath::Exp(-Dt / FMath::Max(0.5f, Cf.EventDecayS * (1.f + Sens)));
	Habit *= FMath::Exp(-Dt / FMath::Max(0.5f, Cf.HabitTauS));
	const float Threat = FMath::Max3(AimThreat, KatanaThreatV, PresenceThreat);
	const float Target01 = FMath::Clamp(FMath::Max(Threat * Fearful, EventFear * Fearful), 0.f, 1.f);
	// fear rises fast and decays slowly; a second scare in the same episode rises faster and lingers (sensitisation)
	const float Tau = Target01 > FearS ? Cf.FearRiseS * (1.f - 0.5f * Sens) : Cf.FearDecayS * (1.f + Sens);
	FearS += (Target01 - FearS) * ExpK(Dt, Tau);
	if (FearS > Cf.AfraidFear) Sens = FMath::Min(1.f, Sens + Dt * Cf.Sensitize * 0.2f);
	else if (FearS < Cf.CalmFear) Sens = FMath::Max(0.f, Sens - Dt * 0.01f);
	ShockS *= FMath::Exp(-Dt / FMath::Max(0.05f, Cf.ShockDecayS));
	// pain: ramps in after a short delay, slowly fades; felt pain is damped by fear (stress-induced analgesia)
	if (PainStartT > 0.0 && Now >= PainStartT)
	{
		PainS += (PainTarget - PainS) * ExpK(Dt, Cf.PainRiseS);
	}
	PainTarget *= FMath::Exp(-Dt / FMath::Max(1.f, Cf.PainDecayS));
	float Cons = 1.f;
	switch (V.State)
	{
	case EBRConsciousness::Alert: Cons = 1.f; break;
	case EBRConsciousness::Impaired: Cons = FMath::Lerp(0.45f, 0.85f, FMath::Clamp(V.Tone, 0.f, 1.f)); break;
	case EBRConsciousness::Unconscious: Cons = 0.08f; break;
	case EBRConsciousness::Dead: Cons = 0.f; break;
	}
	if (const UBRBodyPhysComponent* Bp = BodyPhys.Get())
	{
		if (Bp->GetMode() == EBRBodyMode::Flaccid) Cons = FMath::Min(Cons, 0.05f);
	}
	Affect.Consciousness = Cons;
	Affect.Fear = FMath::Clamp(FearS, 0.f, 1.f) * FMath::Min(1.f, Cons * 1.2f);
	Affect.Shock = FMath::Clamp(ShockS, 0.f, 1.f) * Cons;
	Affect.Pain = FMath::Clamp(PainS * (1.f - Cf.Analgesia * 0.6f * FearS), 0.f, 1.f) * Cons;
	// exertion: running + the circulation working (heart rate, shock class) + pain
	const float Run = FMath::Clamp(GetSpeed() / FMath::Max(0.5f, Cf.FleeMs), 0.f, 1.f);
	const float Circ = FMath::Clamp((V.HeartRate - 75.f) / 70.f, 0.f, 1.f) * 0.6f + 0.15f * static_cast<float>(V.ShockClass);
	Affect.Exertion = FMath::Clamp(FMath::Max3(Run, Circ, 0.35f * Affect.Pain + 0.25f * Affect.Fear), 0.f, 1.f) * Cons;
	// a little defiance in low-compliance people while threatened (not acted on: it only colours the face)
	Affect.Anger = FMath::Clamp((1.f - Compliance - 0.5f) * 2.f, 0.f, 1.f) * FMath::Clamp(FearS * 1.5f, 0.f, 1.f) * 0.4f * Cons;
	if (const IBRBrainDriver* Dr = GetDriver())
	{
		Dr->BrainAffect(Affect);   // W13 HOSTILE
	}
}

// ─── vitals gate (WOUND / VITALS / BODYPHYS keep priority) ──────────────────────────────────────────────────────────
bool UBRHumanBrainComponent::UpdateGate(double Now, const FBRVitals& V)
{
	const UBRBodyPhysComponent* Bp = BodyPhys.Get();
	const EBRBodyMode M = Bp ? Bp->GetMode() : EBRBodyMode::Animated;
	if (V.State == EBRConsciousness::Dead)
	{
		SetState(EBRHumanState::Dead, Now, TEXT("vitals: dead"));
		return true;
	}
	if (V.State == EBRConsciousness::Unconscious || M == EBRBodyMode::Flaccid)
	{
		SetState(EBRHumanState::Unconscious, Now, TEXT("vitals: unconscious"));
		return true;
	}
	const bool bDown = M == EBRBodyMode::GiveWay || M == EBRBodyMode::Collapse || M == EBRBodyMode::Kneel || M == EBRBodyMode::Down || M == EBRBodyMode::Settled;
	if (bDown && !bFellNotified)
	{
		// the others see this person go down
		bFellNotified = true;
		TArray<UBRHumanBrainComponent*> All;
		AllBrains(GetWorld(), All);
		for (UBRHumanBrainComponent* O : All)
		{
			if (O != this) O->NotifyWitness(HeadPos(), BRBrainCfg().WitnessFallFear, true);
		}
	}
	if (bDown)
	{
		SetState(EBRHumanState::Incapacitated, Now, TEXT("down (conscious)"));
		return true;
	}
	return false;
}

// ─── the state machine ──────────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::SetState(EBRHumanState S, double Now, const TCHAR* Why)
{
	if (S == State)
	{
		return;
	}
	const EBRHumanState Old = State;
	State = S;
	StateT0 = Now;
	LowFearT = -1.0;
	if (BRHumanBrainLocal::CVarBrainLog.GetValueOnGameThread())
	{
		UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN %s state %s -> %s (%s) fear %.2f aim %d dist %.1f m t=%.2f"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
		       StateName(Old), StateName(S), Why, FearS, bAimedAt ? 1 : 0, PlayerDist, Now);
	}
	OnStateChanged.Broadcast(Old, S);
	// emotional contagion (Hatfield, Cacioppo & Rapson 1993): people close by catch a sudden panic / surrender (design:
	// a mild fear event within 10 m, no startle)
	const bool bPanic = S == EBRHumanState::Afraid || S == EBRHumanState::Fleeing || S == EBRHumanState::Cowering;
	if (bPanic && (Old == EBRHumanState::Calm || Old == EBRHumanState::Alert || Old == EBRHumanState::Hurt))
	{
		TArray<UBRHumanBrainComponent*> All;
		AllBrains(GetWorld(), All);
		const FVector Me = HeadPos();
		for (UBRHumanBrainComponent* O : All)
		{
			if (O != this && FVector::Dist(O->HeadPos(), Me) < 1000.0)
			{
				O->NotifyWitness(Me, 0.3f, true);
			}
		}
	}
}

EBRHumanState UBRHumanBrainComponent::Decide(double Now, bool bShots)
{
	const FBRBrainCfg& Cf = BRBrainCfg();
	// distance to the threat decides how escapable it is (Blanchard 2001: flight when escape is possible, compliance /
	// defence when the threat is close and inescapable)
	const float Dist = ThreatLoc.IsNearlyZero() ? 20.f : static_cast<float>(FVector::Dist2D(ThreatLoc, HeadPos())) / 100.f;
	const float Escape = FMath::Clamp((Dist - Cf.EscapeNearM) / FMath::Max(1.f, Cf.EscapeFarM - Cf.EscapeNearM), 0.12f, 1.2f);
	const bool bLegs = LegHurt < 0.5f && MoveAllowed();
	float WS, WF, WC;
	if (bAimedAt || AimThreat > 0.05f || (!bShots && KatanaThreatV <= 0.f))
	{
		WS = Cf.PSurrender * (0.4f + 1.2f * Compliance) * (Dist < Cf.EscapeNearM ? 1.3f : 1.f);
		WF = Cf.PFlee * (0.4f + 1.2f * Flight) * Escape / (1.f + 0.6f * Episode);
		WC = Cf.PCower * (0.4f + 1.2f * Timidity);
	}
	else
	{
		// gunfire / a person shot / a blade: no gun on me -> run or hide; a near shooter still gets surrender
		WS = (Dist < Cf.EscapeNearM * 2.f && bSeesPlayer) ? Cf.PSurrender * 0.6f * (0.4f + 1.2f * Compliance) : 0.f;
		WF = Cf.PShotsFlee * (0.4f + 1.2f * Flight) * Escape;
		WC = Cf.PShotsCower * (0.4f + 1.2f * Timidity) * (DuckUntil > Now - 1.0 ? 1.4f : 1.f);
	}
	if (!bLegs)
	{
		WF = 0.f;   // a hurt leg / a forensic stand: no running
	}
	if (LegHurt >= 0.5f)
	{
		WC *= 1.5f;
	}
	const float Sum = FMath::Max(1e-3f, WS + WF + WC);
	const float R = Rng.FRand() * Sum;
	++Episode;
	return R < WS ? EBRHumanState::Surrender : (R < WS + WF ? EBRHumanState::Fleeing : EBRHumanState::Cowering);
}

void UBRHumanBrainComponent::UpdateStates(double Now, float Dt)
{
	const FBRBrainCfg& Cf = BRBrainCfg();
	const float Fear = FearS;
	const bool bWounded = Wounds.Num() > 0;
	if (ForcedUntil > Now)
	{
		SetState(Forced, Now, TEXT("forced (test)"));
		if (Forced == EBRHumanState::Fleeing && Goal != EGoal::Flee)
		{
			const FVector Away = (HeadPos() - (ThreatLoc.IsNearlyZero() ? PlayerEye : ThreatLoc)).GetSafeNormal2D();
			GoalPos = ClampToArea(GetOwner()->GetActorLocation() + Away * Rand(Cf.FleeDistMinM, Cf.FleeDistMaxM) * 100.0);
			Goal = EGoal::Flee;
			FleeEnd = ForcedUntil;
		}
		return;
	}
	// W13 HOSTILE: an armed mission person (driver): no fear response; the driver decides compliance / attack
	if (const IBRBrainDriver* Dr = GetDriver())
	{
		if (Dr->BrainNoFear())
		{
			const EBRHumanState WantS = bWounded ? EBRHumanState::Hurt : (Fear >= Cf.AlertFear ? EBRHumanState::Alert : EBRHumanState::Calm);
			if (State != WantS)
			{
				SetState(WantS, Now, TEXT("armed (driver)"));
			}
			if (Goal == EGoal::Flee || Goal == EGoal::Back)
			{
				Goal = EGoal::None;
			}
			return;
		}
	}
	// a big new scare while already responding: re-evaluate (a near miss during surrender -> cower / run)
	const bool bJump = ShockS > 0.65f && EventFear > Cf.AfraidFear && Now - LastEventT < 0.2;
	auto EnterAfraid = [&](const TCHAR* Why)
	{
		SetState(EBRHumanState::Afraid, Now, Why);
		// the attentive freeze: longer in people who freeze (timid), shorter when shots keep coming
		FreezeEnd = Now + FMath::Lerp(Cf.FreezeMinS, Cf.FreezeMaxS, 0.3f * Rng.FRand() + 0.7f * Timidity) * (bShotsContext ? 0.6f : 1.f);
		Goal = EGoal::None;
		ShockS = FMath::Max(ShockS, 0.6f);
		if (bAimedAt || KatanaThreatV > 0.f) Speak(TEXT("alarm"), Now);
	};
	switch (State)
	{
	case EBRHumanState::Calm:
	case EBRHumanState::Hurt:
		if (Fear >= Cf.AfraidFear)
		{
			EnterAfraid(bAimedAt ? TEXT("gun pointed at me") : (bKatana ? TEXT("blade close") : TEXT("gunfire / a person shot")));
		}
		else if (Fear >= Cf.AlertFear && State == EBRHumanState::Calm)
		{
			SetState(EBRHumanState::Alert, Now, TEXT("noticed a threat"));
			AlertT = Now;
			if (bShotsContext && ShockS > 0.3f) Speak(TEXT("alarm"), Now);
		}
		else if (State == EBRHumanState::Hurt && !bWounded)
		{
			SetState(EBRHumanState::Calm, Now, TEXT("no wound"));
		}
		break;
	case EBRHumanState::Alert:
		if (Fear >= Cf.AfraidFear)
		{
			EnterAfraid(bAimedAt ? TEXT("gun pointed at me") : TEXT("threat escalated"));
		}
		else if (Fear < Cf.CalmFear && Now - FMath::Max(StateT0, LastEventT) > Cf.AlertHoldS && !bAimedAt)
		{
			SetState(bWounded ? EBRHumanState::Hurt : EBRHumanState::Calm, Now, TEXT("calmed down"));
			CalmSince = Now;
		}
		break;
	case EBRHumanState::Afraid:
		if (Fear < Cf.AlertFear && Now > FreezeEnd)
		{
			SetState(EBRHumanState::Alert, Now, TEXT("threat faded during the freeze"));
		}
		else if (Now >= FreezeEnd)
		{
			const EBRHumanState D = Decide(Now, bShotsContext && !bAimedAt);
			SetState(D, Now, bAimedAt ? TEXT("decided (aimed at)") : TEXT("decided (gunfire)"));
			if (D == EBRHumanState::Surrender)
			{
				Speak(TEXT("surrender"), Now);
				NextPleadT = Now + Rand(Cf.PleadAfterMinS, Cf.PleadAfterMaxS) * (1.5f - Vocal);
				BackLeftCm = PlayerDist < Cf.BackWhenCloserM ? Rand(Cf.BackStepMinM, Cf.BackStepMaxM) * 100.f * (1.f - 0.5f * Compliance) : 0.f;
			}
			else if (D == EBRHumanState::Fleeing)
			{
				Speak(TEXT("panic"), Now);
				FVector Away = (HeadPos() - (ThreatLoc.IsNearlyZero() ? PlayerEye : ThreatLoc)).GetSafeNormal2D();
				if (Away.IsNearlyZero()) Away = -FacingDir();
				Away = Away.RotateAngleAxis(Rand(-35.f, 35.f), FVector::UpVector);
				GoalPos = ClampToArea(GetOwner()->GetActorLocation() + Away * Rand(Cf.FleeDistMinM, Cf.FleeDistMaxM) * 100.0);
				Goal = EGoal::Flee;
				FleeEnd = Now + Rand(Cf.FleeMinS, Cf.FleeMaxS);
			}
			else
			{
				Speak(bAimedAt ? TEXT("plead") : TEXT("whimper"), Now);
				Goal = EGoal::None;
			}
		}
		break;
	case EBRHumanState::Surrender:
	case EBRHumanState::Pleading:
	{
		if (bJump && !bAimedAt)
		{
			EnterAfraid(TEXT("new scare while surrendering"));
			break;
		}
		const bool bThreatNow = bAimedAt || Now - LastAimT < 1.5 || KatanaThreatV > 0.f || PresenceThreat > Cf.PresenceThreat;
		if (bAimedAt && Now - AimOnsetT < 0.15 && Now - StateT0 > 2.0)
		{
			Speak(TEXT("surrender"), Now);   // aimed at again after a pause
		}
		if (State == EBRHumanState::Surrender && bThreatNow && Now >= NextPleadT && Vocal > 0.2f)
		{
			SetState(EBRHumanState::Pleading, Now, TEXT("begging"));
			PleadEndT = Now + Rand(Cf.PleadMinS, Cf.PleadMaxS) * (0.6f + Vocal);
			Speak(TEXT("plead"), Now);
			NextVoiceT = Now + Rand(2.5f, 5.f);
		}
		else if (State == EBRHumanState::Pleading)
		{
			if (Now >= NextVoiceT && bThreatNow)
			{
				Speak(TEXT("plead"), Now);
				NextVoiceT = Now + Rand(3.f, 6.f);
			}
			if (Now >= PleadEndT || !bThreatNow)
			{
				SetState(EBRHumanState::Surrender, Now, TEXT("quiet, hands up"));
				NextPleadT = Now + Rand(Cf.QuietMinS, Cf.QuietMaxS);
			}
		}
		// de-escalation: aim lowered / turned away -> fear decays slowly; hands come down only after it stays low
		if (Fear < Cf.SurrenderExitFear && !bAimedAt)
		{
			if (LowFearT < 0.0) LowFearT = Now;
			if (Now - LowFearT > Cf.ExitHoldS)
			{
				SetState(EBRHumanState::Alert, Now, TEXT("de-escalated"));
				AlertT = Now;
			}
		}
		else
		{
			LowFearT = -1.0;
		}
		break;
	}
	case EBRHumanState::Fleeing:
	{
		const FVector Loc = GetOwner()->GetActorLocation();
		const bool bArrived = FVector::Dist2D(Loc, GoalPos) < 150.0 || Goal != EGoal::Flee;
		if (bAimedAt && PlayerDist < 10.f && Now - StateT0 > Cf.RefreezeAimS)
		{
			EnterAfraid(TEXT("aimed at while running"));
		}
		else if (bArrived || Now > FleeEnd)
		{
			Goal = EGoal::None;
			if (Fear > Cf.AfraidFear) SetState(EBRHumanState::Cowering, Now, TEXT("ran, hiding"));
			else SetState(EBRHumanState::Alert, Now, TEXT("ran, stopped"));
		}
		else if (ShockS > 0.5f && Now - LastEventT < 0.1)
		{
			Speak(TEXT("panic"), Now);
		}
		break;
	}
	case EBRHumanState::Cowering:
		if (bAimedAt && Now >= NextVoiceT)
		{
			Speak(TEXT("plead"), Now);
			NextVoiceT = Now + Rand(4.f, 7.f);
		}
		else if (Now >= NextVoiceT && Fear > Cf.AfraidFear)
		{
			Speak(TEXT("whimper"), Now);
			NextVoiceT = Now + Rand(4.f, 8.f);
		}
		if (Fear < Cf.CowerExitFear && !bAimedAt)
		{
			if (LowFearT < 0.0) LowFearT = Now;
			if (Now - LowFearT > Cf.ExitHoldS)
			{
				SetState(EBRHumanState::Alert, Now, TEXT("stands up again"));
				AlertT = Now;
			}
		}
		else
		{
			LowFearT = -1.0;
		}
		break;
	case EBRHumanState::Incapacitated:
	case EBRHumanState::Unconscious:
	case EBRHumanState::Dead:
		// left by the gate only when the body stands again (it cannot today: a fallen person stays down)
		SetState(bWounded ? EBRHumanState::Hurt : EBRHumanState::Alert, Now, TEXT("back on the feet"));
		break;
	}
	// wounded, conscious and not in a fear response: hurt (holds the wound, limps, calls for help when nobody threatens)
	if ((State == EBRHumanState::Calm || State == EBRHumanState::Alert) && bWounded && Fear < Cf.AfraidFear)
	{
		SetState(EBRHumanState::Hurt, Now, TEXT("wounded"));
	}
	if (State == EBRHumanState::Hurt && Fear < Cf.AlertFear && Now >= NextVoiceT)
	{
		Speak(TEXT("call_help"), Now);
		NextVoiceT = Now + Rand(8.f, 16.f);
	}
	if (State == EBRHumanState::Calm || State == EBRHumanState::Alert)
	{
		bShotsContext = bShotsContext && Now - LastEventT < 20.0;
	}
}

// ─── look target ────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::UpdateLook(double Now)
{
	const FBRBrainCfg& Cf = BRBrainCfg();
	const FVector Me = HeadPos();
	const bool bThreat = !ThreatLoc.IsNearlyZero();
	// W13 HOSTILE: the driver's look target (an armed person watches its target / glances around)
	if (const IBRBrainDriver* Dr = GetDriver())
	{
		FVector DL = FVector::ZeroVector;
		if (State != EBRHumanState::Dead && State != EBRHumanState::Unconscious && Dr->BrainLook(DL))
		{
			LookTarget = DL;
			return;
		}
	}
	switch (State)
	{
	case EBRHumanState::Dead:
	case EBRHumanState::Unconscious:
		LookTarget = FVector::ZeroVector;
		return;
	case EBRHumanState::Afraid:
	case EBRHumanState::Surrender:
	case EBRHumanState::Pleading:
	case EBRHumanState::Cowering:
	case EBRHumanState::Alert:
	case EBRHumanState::Incapacitated:
		if (bThreat)
		{
			// weapon focus: the eyes go between the gun and the face
			if (bAimedAt && Now >= NextGlanceT)
			{
				GlanceEnd = Now + (Rng.FRand() < Cf.WeaponFocusP ? Rand(0.4f, 1.2f) : 0.0);
				NextGlanceT = Now + Rand(0.8f, 2.5f);
			}
			const bool bPlayerThreat = FVector::Dist(ThreatLoc, PlayerEye) < 300.0;
			LookTarget = (bPlayerThreat && Now < GlanceEnd) ? PlayerGun : (bPlayerThreat ? PlayerEye : ThreatLoc);
			return;
		}
		break;
	case EBRHumanState::Fleeing:
		if (Now >= NextGlanceT)
		{
			GlanceEnd = Now + Rand(0.4f, 0.8f);   // a look back over the shoulder
			NextGlanceT = Now + Rand(1.8f, 3.5f);
		}
		LookTarget = (Now < GlanceEnd && bThreat) ? ThreatLoc : Me + Vel.GetSafeNormal2D() * 800.0 + FVector(0, 0, -20);
		return;
	case EBRHumanState::Hurt:
		if (Wounds.Num() > 0 && FMath::Fmod(Now + Fidget * 5.0, 6.0) < 1.5)
		{
			const FWoundRec& W = Wounds.Last();
			const USkeletalMeshComponent* B = Target.IsValid() ? Target->GetBody() : nullptr;
			const int32 Bi = B ? B->GetBoneIndex(W.Bone) : INDEX_NONE;
			if (Bi != INDEX_NONE)
			{
				LookTarget = B->GetBoneTransform(Bi).TransformPosition(W.Local);   // looks down at the wound
				return;
			}
		}
		break;
	default:
		break;
	}
	// ambient: around, the horizon, the ground nearby, other people, now and then the person with the gun
	if (Now >= NextLook || AmbientLook.IsNearlyZero())
	{
		NextLook = Now + Rand(Cf.LookMinS, Cf.LookMaxS);
		const float R = Rng.FRand();
		if (R < Cf.LookPlayerP && !PlayerEye.IsNearlyZero() && PlayerDist < 60.f)
		{
			AmbientLook = PlayerEye;
		}
		else if (R < Cf.LookPlayerP + 0.15f)
		{
			AmbientLook = Me + FacingDir().RotateAngleAxis(Rand(-40.f, 40.f), FVector::UpVector) * 250.0 - FVector(0, 0, 150);   // the ground
		}
		else
		{
			AmbientLook = Me + FacingDir().RotateAngleAxis(Rand(-75.f, 75.f), FVector::UpVector) * Rand(600.f, 3000.f) + FVector(0, 0, Rand(-80.f, 60.f));
		}
	}
	LookTarget = AmbientLook;
}

// ─── voice ──────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRHumanBrainComponent::Speak(FName Category, double Now)
{
	using namespace BRHumanBrainLocal;
	const FBRBrainCfg& Cf = BRBrainCfg();
	UBRVoiceComponent* V = Voice.Get();
	if (!V)
	{
		Voice = Target.IsValid() ? Target->FindComponentByClass<UBRVoiceComponent>() : nullptr;   // VOICE's component may arrive later
		V = Voice.Get();
	}
	if (!V || Affect.Consciousness < 0.3f)
	{
		return false;
	}
	if (const double* Tr = LastTry.Find(Category))
	{
		if (Now - *Tr < 0.5) return false;   // VOICE said no a moment ago: do not ask every frame
	}
	LastTry.Add(Category, Now);
	const float Cd = Cf.VoiceCooldown.Contains(Category) ? Cf.VoiceCooldown[Category] : 5.f;
	if (const double* L = LastSaid.Find(Category))
	{
		if (Now - *L < Cd) return false;
	}
	if (Now - LastAnySaid < Cf.VoiceMinGapS)
	{
		return false;
	}
	if (const double* G = GGroupSaid.Find(Category))
	{
		if (Now >= *G && Now - *G < Cf.VoiceGroupGapS) return false;   // no chorus: one person starts a category at a time
	}
	const float Prio = Cf.VoicePriority.Contains(Category) ? Cf.VoicePriority[Category] : 0.5f;
	const bool bOk = V->Say(Category, Prio);
	if (bOk)
	{
		LastSaid.Add(Category, Now);
		LastAnySaid = Now;
		GGroupSaid.Add(Category, Now);
	}
	if (CVarBrainLog.GetValueOnGameThread())
	{
		UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN %s voice %s %s (state %s)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *Category.ToString(),
		       bOk ? TEXT("said") : TEXT("suppressed by voice"), StateName(State));
	}
	return bOk;
}

// ─── movement (kinematic mover; only while BODYPHYS is animation-driven) ────────────────────────────────────────────
void UBRHumanBrainComponent::UpdateMovement(double Now, float Dt)
{
	using namespace BRHumanBrainLocal;
	const FBRBrainCfg& Cf = BRBrainCfg();
	ABRHumanTarget* T = Target.Get();
	UBRBodyPhysComponent* Bp = BodyPhys.Get();
	UBRHumanAnimInstance* A = Anim.Get();
	const bool bCan = T && Bp && Bp->CanLocomote() && !BRMotionFrozen();
	if (!bCan)
	{
		if (const IBRBrainDriver* DgDr = GetDriver())
		{
			FVector DgG;
			float DgS = 0.f;
			if (DgDr->BrainMoveGoal(DgG, DgS))
			{
				++SDiag.Frames;   // W13 HOSTILE: diagnostics of a scripted move that does not advance
				++SDiag.NoLoco;
			}
		}
		Vel = FVector::ZeroVector;
		YawRate = 0.f;
		YawVel = 0.f;   // W12 MOTION
		if (A) A->SetLocomotion(0.f, 0.f, 0.f);
		if (Bp) Bp->SetAnimatedVelocity(FVector::ZeroVector);
		if (T && Bp && !Bp->IsAnimated())
		{
			YawDeg = T->GetActorRotation().Yaw + FwdYawOffset;   // the physics body does not turn the actor
		}
		return;
	}
	const bool bMove = MoveAllowed();
	const FVector Loc = T->GetActorLocation();
	const FVector ThreatDir = ThreatLoc.IsNearlyZero() ? FacingDir() : (ThreatLoc - Loc).GetSafeNormal2D();
	// what the state wants: a goal + a speed + where to face
	float Speed = 0.f;
	FVector Want = FVector::ZeroVector;
	bWantYaw = false;
	const float HurtMul = LegHurt > 0.f ? FMath::Lerp(1.f, Cf.LimpMs / FMath::Max(0.1f, Cf.WalkMs), FMath::Clamp(LegHurt, 0.f, 1.f)) : 1.f;
	switch (State)
	{
	case EBRHumanState::Calm:
	{
		// idle wander near the home spot / walk back home after a scare (W13 HOSTILE: not for mission people the driver places)
		const IBRBrainDriver* IdleDr = GetDriver();
		const bool bIdleMoves = !IdleDr || IdleDr->BrainIdleMoves();
		if (bMove && Goal == EGoal::None && bIdleMoves)
		{
			const float FromHome = static_cast<float>(FVector::Dist2D(Loc, Home)) / 100.f;
			if (FromHome > Cf.HomeTolM * 2.f && Now - CalmSince > Cf.HomeReturnS * 0.3f)
			{
				GoalPos = Home;
				Goal = EGoal::Point;
			}
			else if (Cf.bWander && Now >= NextWander)
			{
				NextWander = Now + Rand(Cf.WanderMinS, Cf.WanderMaxS);
				const FVector Off = YawDir(Rand(0.f, 360.f)) * Rand(0.4f, 1.f) * Cf.WanderRadiusM * 100.0;
				GoalPos = ClampToArea(Home + Off);
				Goal = EGoal::Point;
			}
		}
		// standing idle near home: drift back to the way they stood (after a scare turned them toward it)
		if (bIdleMoves && Goal == EGoal::None && Now - CalmSince > 4.0 && FVector::Dist2D(Loc, Home) < Cf.HomeTolM * 200.f &&
		    FMath::Abs(FMath::FindDeltaAngleDegrees(YawDeg, HomeYaw)) > 20.f)
		{
			WantYaw = HomeYaw;
			bWantYaw = true;
		}
		if (Goal == EGoal::Point)
		{
			const FVector D = GoalPos - Loc;
			const double Dist = D.Size2D();
			if (Dist < 25.0)
			{
				Goal = EGoal::None;
				// back home: face the way they stood
				if (FVector::Dist2D(GoalPos, Home) < 30.0) { WantYaw = HomeYaw; bWantYaw = true; }
				else { WantYaw = YawDeg + Rand(-60.f, 60.f); bWantYaw = true; }
			}
			else
			{
				Want = D.GetSafeNormal2D();
				Speed = Cf.WalkMs * HurtMul * FMath::Clamp(static_cast<float>(Dist) / 80.f, 0.35f, 1.f);
			}
		}
		break;
	}
	case EBRHumanState::Hurt:
	{
		// stagger away from where the shot came from (a few metres), then stand holding the wound
		if (bMove && Goal == EGoal::None && !ThreatLoc.IsNearlyZero() && FVector::Dist2D(Loc, ThreatLoc) < 1500.0 && Now - StateT0 < 1.0)
		{
			GoalPos = ClampToArea(Loc - ThreatDir * Cf.HurtAwayM * 100.0);
			Goal = EGoal::Away;
		}
		if (Goal == EGoal::Away)
		{
			const FVector D = GoalPos - Loc;
			if (D.Size2D() < 40.0) Goal = EGoal::None;
			else { Want = D.GetSafeNormal2D(); Speed = Cf.HurtMs * HurtMul; }
		}
		break;
	}
	case EBRHumanState::Alert:
	case EBRHumanState::Afraid:
	case EBRHumanState::Cowering:
		Goal = EGoal::None;
		if (!ThreatLoc.IsNearlyZero() && State != EBRHumanState::Cowering)
		{
			WantYaw = YawOf(ThreatDir);   // turn toward the threat (to see it)
			bWantYaw = true;
		}
		break;
	case EBRHumanState::Surrender:
	case EBRHumanState::Pleading:
		// face the gun; step back a few paces if it is close
		WantYaw = YawOf(ThreatDir);
		bWantYaw = true;
		if (bMove && BackLeftCm > 1.f && FMath::Abs(FMath::FindDeltaAngleDegrees(YawDeg, WantYaw)) < 35.f)
		{
			Want = -ThreatDir;
			Speed = Cf.BackMs * HurtMul;
			Goal = EGoal::Back;
		}
		else if (Goal == EGoal::Back)
		{
			Goal = EGoal::None;
		}
		break;
	case EBRHumanState::Fleeing:
		if (bMove && Goal == EGoal::Flee)
		{
			const FVector D = GoalPos - Loc;
			Want = D.GetSafeNormal2D();
			// a wounded body runs slower (pain, blood loss); a hurt leg limps
			Speed = (LegHurt > 0.4f ? Cf.HurtMs : FMath::Lerp(Cf.FleeMs, Cf.HurtMs * 1.6f, FMath::Clamp(Affect.Pain, 0.f, 1.f))) * HurtMul;
		}
		break;
	default:
		break;
	}
	// W13 HOSTILE: scripted movement / facing from the driver (mission people only; the vitals gate still wins)
	bScriptMove = false;
	if (IBRBrainDriver* Dr = GetDriver())
	{
		const bool bDownish = State == EBRHumanState::Dead || State == EBRHumanState::Unconscious || State == EBRHumanState::Incapacitated;
		FVector SGoal = FVector::ZeroVector;
		float SSpeed = 0.f;
		if (!bDownish && Dr->BrainMoveGoal(SGoal, SSpeed) && SSpeed > 0.f)
		{
			const FVector D = SGoal - Loc;
			if (D.Size2D() < 30.0)
			{
				ScriptBlockedT = -1.0;
				Dr->BrainMoveDone(true);
			}
			else
			{
				Want = D.GetSafeNormal2D();
				ScriptGoalDistCm = static_cast<float>(D.Size2D());
				Speed = SSpeed * HurtMul * FMath::Clamp(static_cast<float>(D.Size2D()) / 60.f, 0.35f, 1.f);
				Goal = EGoal::None;
				bScriptMove = true;
				if (SteerDir.IsNearlyZero() && Now >= NextProbe) NextProbe = Now;   // probe right away
			}
		}
		float FYaw = 0.f;
		if (!bScriptMove && Dr->BrainFaceYaw(FYaw))
		{
			WantYaw = FYaw;
			bWantYaw = true;
		}
	}
	if (Speed > 0.f && !Want.IsNearlyZero() && Now >= NextProbe)
	{
		NextProbe = Now + Cf.ProbeS;
		SteerDir = Steer(Want, Speed);
		if (bScriptMove)
		{
			// W13 HOSTILE: a scripted goal boxed in for 3 s is given up (the driver hears it)
			if (SteerDir.IsNearlyZero())
			{
				if (ScriptBlockedT < 0.0) ScriptBlockedT = Now;
				else if (Now - ScriptBlockedT > 3.0)
				{
					ScriptBlockedT = -1.0;
					if (IBRBrainDriver* Dr = GetDriver()) Dr->BrainMoveDone(false);
				}
			}
			else
			{
				ScriptBlockedT = -1.0;
			}
		}
		if (SteerDir.IsNearlyZero() && Goal != EGoal::None && State != EBRHumanState::Fleeing)
		{
			Goal = EGoal::None;   // blocked: give up this goal (fleeing keeps trying other directions)
		}
	}
	const FVector Desired = (Speed > 0.f && !Want.IsNearlyZero()) ? SteerDir * Speed * 100.f : FVector::ZeroVector;
	const bool bBack = Goal == EGoal::Back;
	// turn: forward walking turns toward the motion; backing away / standing faces the threat
	float FaceTo = YawDeg;
	if (!Desired.IsNearlyZero() && !bBack)
	{
		FaceTo = YawOf(Desired);
	}
	else if (bWantYaw)
	{
		FaceTo = WantYaw;
	}
	const float DYaw = FMath::FindDeltaAngleDegrees(YawDeg, FaceTo);
	const float Rate = (Desired.IsNearlyZero() ? Cf.FaceDegS : Cf.TurnDegS) * (State == EBRHumanState::Fleeing ? 1.5f : 1.f);
	float Step = FMath::Clamp(DYaw, -Rate * Dt, Rate * Dt);
	// W12 MOTION: the turn ran at full rate from the first frame and stopped dead (yaw acceleration 4000-13000 deg/s^2 in
	// the probe: in-place turns read as a figure on a turntable). The turn rate now ramps with a limited angular
	// acceleration and brakes so it arrives without overshoot (bell-shaped like a person's turn); the peak rates are
	// unchanged. behavior.json move.faceAccDegS2 (standing) / move.turnAccDegS2 (walking / running), 0 = old.
	{
		const float AccD = (Desired.IsNearlyZero() ? Cf.FaceAccDegS2 : Cf.TurnAccDegS2) * (State == EBRHumanState::Fleeing ? 1.5f : 1.f);
		if (AccD > 0.f && Dt > 0.f)
		{
			const float Brake = FMath::Sqrt(2.f * AccD * FMath::Abs(DYaw));
			const float WantVel = FMath::Sign(DYaw) * FMath::Min(Rate, Brake);
			YawVel += FMath::Clamp(WantVel - YawVel, -AccD * Dt, AccD * Dt);
			Step = YawVel * Dt;
			if (FMath::Abs(Step) >= FMath::Abs(DYaw))
			{
				Step = DYaw;              // arrives this frame: no overshoot, the rate state follows the real step
				YawVel = DYaw / Dt;
			}
		}
		else
		{
			YawVel = Dt > 0.f ? Step / Dt : 0.f;
		}
	}
	// people do not walk sideways at speed: hold the speed down until the body points where it goes
	const float Align = bBack ? 1.f : FMath::Clamp(1.f - (FMath::Abs(DYaw) - 30.f) / 90.f, 0.15f, 1.f);
	if (bScriptMove)
	{
		++SDiag.Frames;   // W13 HOSTILE: diagnostics of a scripted move that does not advance
		if (Desired.IsNearlyZero()) ++SDiag.NoProbeDir;
		if (Align < 0.5f) ++SDiag.Slow;
		SDiag.LastSteer = SteerDir;
		SDiag.LastSpeed = Speed;
		SDiag.LastAlign = Align;
	}
	const float Acc = (State == EBRHumanState::Fleeing ? Cf.RunAccel : Cf.Accel) * 100.f;
	const FVector Tgt = Desired * Align;
	const FVector Dv = Tgt - Vel;
	const float MaxDv = (Tgt.SizeSquared() >= Vel.SizeSquared() ? Acc : Cf.Decel * 100.f) * Dt;
	Vel += Dv.GetClampedToMaxSize(MaxDv);
	Vel.Z = 0.0;
	YawDeg = FMath::UnwindDegrees(YawDeg + Step);
	YawRate = Dt > 0.f ? Step / Dt : 0.f;
	if (BackLeftCm > 0.f && bBack)
	{
		BackLeftCm -= static_cast<float>(Vel.Size2D()) * Dt;
	}
	// integrate on the ground; stop at ledges, water and the range bounds
	FVector NewLoc = Loc + Vel * Dt;
	if (!Vel.IsNearlyZero(0.5))
	{
		float Gz = 0.f;
		const FVector Clamped = bScriptMove ? NewLoc : ClampToArea(NewLoc);   // W13 HOSTILE: scripted moves ignore the home radius / bounds
		if (FVector::Dist2D(Clamped, NewLoc) > 1.0 || !(bScriptMove ? ScriptWalkable(Loc, NewLoc, Gz) : Walkable(Loc, NewLoc, Gz)))
		{
			if (bScriptMove)
			{
				// W13 HOSTILE: diagnostics: what the ground probe under the next step finds
				if (FVector::Dist2D(Clamped, NewLoc) > 1.0) ++SDiag.Clamped;
				else ++SDiag.GroundFail;
				if (Now - SDiag.LastGroundLogT > 1.0)
				{
					SDiag.LastGroundLogT = Now;
					FHitResult GH;
					FCollisionQueryParams GQ(SCENE_QUERY_STAT(BRBrainGroundDiag), false, GetOwner());
					const FVector Feet(NewLoc.X, NewLoc.Y, Loc.Z - FootOffsetZ);
					const bool bHit = GetWorld() && GetWorld()->LineTraceSingleByObjectType(GH, Feet + FVector(0, 0, Cf.MaxStepCm), Feet - FVector(0, 0, Cf.MaxDropCm),
					                                                                          FCollisionObjectQueryParams(ECC_WorldStatic), GQ);
					const UStaticMeshComponent* GSm = Cast<UStaticMeshComponent>(GH.GetComponent());
					SDiag.LastGround = bHit ? FString::Printf(TEXT("hit %s (%s) n.z %.2f at z %.1f (feet z %.1f, actor z %.1f, foot offset %.1f)"),
					                                          GH.GetActor() ? *GH.GetActor()->GetName() : TEXT("?"),
					                                          GSm && GSm->GetStaticMesh() ? *GSm->GetStaticMesh()->GetName() : TEXT("-"),
					                                          GH.ImpactNormal.Z, GH.ImpactPoint.Z, Feet.Z, Loc.Z, FootOffsetZ)
					                        : FString::Printf(TEXT("no ground from +%.0f to -%.0f cm round feet z %.1f (actor z %.1f, foot offset %.1f)"),
					                                          Cf.MaxStepCm, Cf.MaxDropCm, Feet.Z, Loc.Z, FootOffsetZ);
				}
			}
			Vel = FVector::ZeroVector;
			NewLoc = Loc;
			if (Goal != EGoal::Flee) Goal = EGoal::None;
		}
		else
		{
			const float Zt = Gz + FootOffsetZ;
			NewLoc.Z = FMath::Abs(Zt - Loc.Z) > 25.f ? Zt : FMath::FInterpTo(static_cast<float>(Loc.Z), Zt, Dt, 12.f);
		}
	}
	const FRotator NewRot(0.f, YawDeg - FwdYawOffset, 0.f);
	if (!NewLoc.Equals(Loc, 0.01) || !NewRot.Equals(T->GetActorRotation(), 0.01f))
	{
		// (only when it changed: every move re-places the 24 kinematic bodies)
		T->SetActorLocationAndRotation(NewLoc, NewRot, false, nullptr, ETeleportType::None);
	}
	// the anim: ground speed, direction relative to the facing, yaw rate (in-place turn steps)
	const FVector Fw = YawDir(YawDeg);
	const FVector Rw(-Fw.Y, Fw.X, 0.0);
	const float SpeedMs = static_cast<float>(Vel.Size2D()) / 100.f;
	const float DirDeg = SpeedMs > 0.02f ? FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Vel, Rw), FVector::DotProduct(Vel, Fw))) : 0.f;
	if (A) A->SetLocomotion(SpeedMs, DirDeg, YawRate);
	Bp->SetAnimatedVelocity(Vel);
}

// ─── pose intent for the anim instance ──────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::UpdatePose(double Now, float Dt)
{
	const FBRBrainCfg& Cf = BRBrainCfg();
	UBRHumanAnimInstance* A = Anim.Get();
	ABRHumanTarget* T = Target.Get();
	if (!A || !T)
	{
		return;
	}
	FBRPoseIntent P;
	const float Fear = Affect.Fear;
	const bool bConscious = Affect.Consciousness > 0.3f;
	P.Tremble = FMath::Clamp((Fear - 0.3f) / 0.6f, 0.f, 1.f) * (0.5f + 0.5f * Timidity) * (bConscious ? 1.f : 0.f);
	P.Breath = FMath::Clamp(FMath::Max(Affect.Exertion, Fear * 0.8f), 0.f, 1.f);
	P.ThreatWorld = ThreatLoc;
	P.LookWorld = LookTarget;
	P.Look = LookTarget.IsNearlyZero() ? 0.f : (bConscious ? 1.f : 0.f);
	switch (State)
	{
	case EBRHumanState::Afraid:
		P.Freeze = Now < FreezeEnd ? 1.f : 0.5f;
		P.Hunch = 0.5f + 0.3f * Fear;
		P.Surrender = bAimedAt ? 0.25f * Compliance : 0.f;   // hands start coming up
		break;
	case EBRHumanState::Surrender:
		P.Surrender = 1.f;
		// higher when the gun is close / aimed down the sights; drifting lower while nobody aims (arms tire, threat fades)
		P.HandsHigh = FMath::Clamp(AimThreat * 0.6f + (PlayerDist < 4.f ? 0.35f : 0.f) + (bAds ? 0.15f : 0.f), 0.f, 1.f) * (bAimedAt || Now - LastAimT < 2.0 ? 1.f : 0.3f);
		P.Hunch = 0.25f + 0.25f * Fear;
		break;
	case EBRHumanState::Pleading:
		P.Plead = 1.f;
		P.Surrender = 0.25f;
		P.Talk = (Voice.IsValid() && Voice->IsSpeaking()) ? 1.f : 0.4f;
		P.Hunch = 0.4f;
		break;
	case EBRHumanState::Cowering:
		P.Cower = 1.f;
		P.LookAway = 0.5f;
		break;
	case EBRHumanState::Fleeing:
		P.Hunch = 0.3f;
		break;
	case EBRHumanState::Alert:
		P.Hunch = 0.15f * Fear / FMath::Max(0.01f, Cf.AfraidFear);
		break;
	case EBRHumanState::Incapacitated:
		// down but awake: hands up / begging if the gun is on them, else protect the head or hold the wound
		P.Plead = bAimedAt ? 0.8f : 0.f;
		P.Protect = (bAimedAt && Timidity > 0.6f) ? 0.6f : 0.f;
		break;
	default:
		break;
	}
	// the duck / flinch reflex after a sudden report or a near miss
	if (DuckUntil > Now && bConscious)
	{
		const float K = FMath::Clamp(static_cast<float>(DuckUntil - Now) / 0.4f, 0.f, 1.f) * DuckAmp;
		P.Crouch = FMath::Max(P.Crouch, 0.3f * K);
		P.Hunch = FMath::Max(P.Hunch, K);
		P.Protect = FMath::Max(P.Protect, 0.45f * K * Timidity);
	}
	else
	{
		DuckAmp = 0.f;
	}
	// wounds: a hand pressed on the latest wound it can reach, an unusable arm hangs, a hurt leg limps
	const FBRVitals& V = T->Vitals;
	const bool bArmL = !bArmOut[0] && V.bCanUseArmL, bArmR = !bArmOut[1] && V.bCanUseArmR;
	P.ArmLimp[0] = bArmL ? 0.f : 1.f;
	P.ArmLimp[1] = bArmR ? 0.f : 1.f;
	if (Wounds.Num() > 0 && bConscious)
	{
		const FWoundRec& W = Wounds.Last();
		// the hand on the other side for an arm wound, the same side for the trunk (both for the midline)
		int32 Hand = W.bArm ? (W.Side < 0 ? 1 : 0) : (W.Side < 0 ? 0 : 1);
		if ((Hand == 0 && !bArmL) || (Hand == 1 && !bArmR)) Hand = 1 - Hand;
		const bool bFree = State != EBRHumanState::Surrender || W.bArm;   // surrendering: hands up wins over the trunk wound
		const float Hold = FMath::Clamp(Affect.Pain * 1.6f + 0.3f, 0.f, 1.f) * (bFree ? 1.f : 0.f) * (State == EBRHumanState::Cowering ? 0.f : 1.f);
		if (((Hand == 0 && bArmL) || (Hand == 1 && bArmR)) && !W.bLeg)
		{
			P.HoldBone[Hand] = W.Bone;
			P.HoldLocal[Hand] = W.Local;
			P.HoldNormal[Hand] = W.Normal;
			P.Hold[Hand] = Hold;
		}
		if (LegHurt > 0.f && LegHurtSide != 0)
		{
			P.Limp = FMath::Clamp(LegHurt, 0.f, 1.f);
			P.LimpSide = LegHurtSide;
		}
		P.Hunch = FMath::Max(P.Hunch, 0.5f * Affect.Pain);
	}
	// idle life: gestures and weight shifts in calm moments (none in sync: per-person timers)
	// W11 MOTION: a gesture may only START after the person has stood still (and not turned) for a moment: at the end of a
	// flee / cower the speed passes through 0 while the body spins round, a gesture started there and was cancelled
	// 0.1 s later, the hands flicking across the cower pose (W11 probe: 9-34 cm hand pops in the integration runs).
	// behavior.json idle.gestureStillS (0 = old)
	const bool bStillNow = GetSpeed() < 0.1f && FMath::Abs(YawRate) < 30.f;
	if (!bStillNow) StillSince = -1.0;
	else if (StillSince < 0.0) StillSince = Now;
	const bool bGestureOk = BRW11Motion(true) ? (StillSince >= 0.0 && Now - StillSince >= Cf.GestureStillS) : true;
	if (State == EBRHumanState::Calm && GetSpeed() < 0.1f && bConscious)
	{
		if (Gesture < 0 && Now >= NextGesture && bGestureOk)
		{
			Gesture = Rng.RandRange(0, 3);
			GestureSide = Rng.FRand() < 0.6f ? 1 : -1;
			if (Gesture == 3) GestureSide = -1;   // the watch is on the left wrist
			GestureEnd = Now + Rand(Cf.GestureHoldMinS, Cf.GestureHoldMaxS);
		}
		if (Gesture >= 0 && Now >= GestureEnd)
		{
			Gesture = -1;
			NextGesture = Now + Rand(Cf.GestureMinS, Cf.GestureMaxS) * (1.5f - Fidget);
		}
		if (Now >= NextShift)
		{
			NextShift = Now + Rand(Cf.ShiftMinS, Cf.ShiftMaxS);
			ShiftTarget = Rng.FRand() < 0.25f ? 0.f : (Rng.FRand() < 0.5f ? -1.f : 1.f) * Rand(0.5f, 1.f);
		}
		if (Gesture >= 0)
		{
			P.Gesture[Gesture] = 1.f;
			P.GestureSide = GestureSide;
			if (Gesture == 3)
			{
				// looks at the watch
				const USkeletalMeshComponent* B = T->GetBody();
				if (B && B->GetBoneIndex(TEXT("hand_l")) != INDEX_NONE) P.LookWorld = B->GetBoneLocation(TEXT("hand_l"));
			}
		}
		P.WeightShift = ShiftTarget;
	}
	else
	{
		Gesture = -1;
		P.WeightShift = 0.f;
	}
	if (const IBRBrainDriver* Dr = GetDriver())
	{
		Dr->BrainPose(P);   // W13 HOSTILE: held item / weapon / stance channels
	}
	A->SetIntent(P, Cf.PoseRaiseS, Cf.PoseLowerS);
}

// ─── tick ───────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHumanBrainComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	using namespace BRHumanBrainLocal;
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const uint64 C0 = FPlatformTime::Cycles64();
	ON_SCOPE_EXIT
	{
		GTickCycles += FPlatformTime::Cycles64() - C0;
		++GTicks;
		const float Every = CVarPerfLog.GetValueOnGameThread();
		const UWorld* Wp = GetWorld();
		if (Every > 0.f && Wp)
		{
			if (GPerfFrame != GFrameCounter)
			{
				GPerfFrame = GFrameCounter;
				++GPerfFrames;
				const double Fm = FApp::GetDeltaTime() * 1000.0;
				GPerfFrameMs += Fm;
				GPerfWorstMs = FMath::Max(GPerfWorstMs, Fm);
				GPerfGameMs += FPlatformTime::ToMilliseconds(GGameThreadTime);
			}
			const double Tn = Wp->GetRealTimeSeconds();
			if (GPerfT0 < 0.0) GPerfT0 = Tn;
			if (Tn - GPerfT0 >= Every && GPerfFrames > 0)
			{
				double EvalMs = 0.0;
				int32 EvalN = 0;
				BRHumanAnimEvalStats(EvalMs, EvalN);
				TArray<UBRHumanBrainComponent*> All;
				AllBrains(Wp, All);
				int32 NMove = 0;
				for (const UBRHumanBrainComponent* B : All) NMove += B->GetSpeed() > 0.2f ? 1 : 0;
				UE_LOG(LogBRBrain, Log, TEXT("BRBRAIN perf: %d brains (%d moving), %d frames: frame %.1f ms avg (worst %.1f), game thread %.1f ms | brain tick %.3f ms/frame (%.1f us each), anim evaluate %.3f ms/frame (%.1f us each, worker threads)"),
				       All.Num(), NMove, GPerfFrames, GPerfFrameMs / GPerfFrames, GPerfWorstMs, GPerfGameMs / GPerfFrames, FPlatformTime::ToMilliseconds64(GTickCycles) / GPerfFrames,
				       GTicks ? FPlatformTime::ToMilliseconds64(GTickCycles) * 1000.0 / GTicks : 0.0, EvalMs / GPerfFrames, EvalN ? EvalMs * 1000.0 / EvalN : 0.0);
				GPerfFrameMs = GPerfGameMs = GPerfWorstMs = 0.0;
				GTickCycles = 0;
				GTicks = 0;
				GPerfFrames = 0;
				GPerfT0 = Tn;
			}
		}
	};
	UWorld* W = GetWorld();
	ABRHumanTarget* T = Target.Get();
	if (!W || !T || TickType != LEVELTICK_All)
	{
		return;
	}
	if (!bReady)
	{
		TrySetup();
		if (!bReady)
		{
			return;
		}
	}
	const FBRBrainCfg& Cf = BRBrainCfg();
	const double Now = W->GetTimeSeconds();
	const float Dt = FMath::Min(DeltaTime, 0.1f);
	// tests (br.human.MotionFreeze, WOUND grid) / switched off: an inert, calm person in the idle pose
	if (!Cf.bEnabled || CVarBrain.GetValueOnGameThread() == 0 || BRMotionFrozen())
	{
		if (!bMotionWasFrozen)
		{
			bMotionWasFrozen = true;
			if (UBRHumanAnimInstance* A = Anim.Get())
			{
				A->SetLocomotion(0.f, 0.f, 0.f);
				A->SetIntent(FBRPoseIntent(), 0.02f, 0.02f);
			}
		}
		Vel = FVector::ZeroVector;
		LookTarget = FVector::ZeroVector;
		return;
	}
	bMotionWasFrozen = false;
	if (T->GetBody() && T->GetBody()->GetAnimInstance() != Anim.Get())
	{
		// the mesh re-created its anim instance (another system re-initialised the anim): set it up again
		UE_LOG(LogBRBrain, Warning, TEXT("BRBRAIN %s anim instance changed (%s -> %s): re-applying locomotion clips"), *T->GetName(),
		       Anim.IsValid() ? *Anim->GetName() : TEXT("none"), T->GetBody()->GetAnimInstance() ? *T->GetBody()->GetAnimInstance()->GetName() : TEXT("none"));
		Anim = Cast<UBRHumanAnimInstance>(T->GetBody()->GetAnimInstance());
		T->ApplyIdleToAnim();
		SetupAnimInstance(PersonSeed);
	}
	const FBRVitals& V = T->Vitals;
	if (Now >= NextPercept)
	{
		const float Pdt = 1.f / FMath::Max(1.f, Cf.PerceptHz);
		NextPercept = Now + Pdt;
		Perceive(Now, Pdt);
	}
	ProcessSounds(Now);
	UpdateAffect(Now, Dt, V);
	if (!UpdateGate(Now, V))
	{
		UpdateStates(Now, Dt);
	}
	else
	{
		Goal = EGoal::None;
	}
	UpdateLook(Now);
	UpdateMovement(Now, Dt);
	UpdatePose(Now, Dt);
}

void UBRHumanBrainComponent::ForceState(EBRHumanState S, float HoldS)
{
	const UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	Forced = S;
	ForcedUntil = W->GetTimeSeconds() + HoldS;
	if (S == EBRHumanState::Surrender || S == EBRHumanState::Pleading)
	{
		NextPleadT = W->GetTimeSeconds() + 1e6;   // hold the forced pose
	}
}

FString UBRHumanBrainComponent::Describe() const
{
	const UBRBodyPhysComponent* Bp = BodyPhys.Get();
	return FString::Printf(TEXT("%s state %s fear %.2f shock %.2f pain %.2f exert %.2f cons %.2f | aim %d (%.2fs, threat %.2f, ads %d) sees %d dist %.1f m presence %.2f katana %.2f event %.2f | speed %.2f m/s yaw %.0f goal %d | body %s | personality c%.2f f%.2f t%.2f v%.2f"),
	                       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), StateName(State), Affect.Fear, Affect.Shock, Affect.Pain, Affect.Exertion,
	                       Affect.Consciousness, bAimedAt ? 1 : 0, AimTime, AimThreat, bAds ? 1 : 0, bSeesPlayer ? 1 : 0, PlayerDist, PresenceThreat, KatanaThreatV,
	                       EventFear, GetSpeed(), YawDeg, static_cast<int32>(Goal), Bp ? BRBodyModeName(Bp->GetMode()) : TEXT("-"), Compliance, Flight, Timidity, Vocal);
}

// ─── W13 HOSTILE (ADD): external driver, home, external gunshots ────────────────────────────────────────────────────
void UBRHumanBrainComponent::SetDriver(UObject* DriverObj, IBRBrainDriver* InDriver)
{
	Driver = DriverObj ? InDriver : nullptr;
	DriverObject = Driver ? DriverObj : nullptr;
	bScriptMove = false;
	ScriptBlockedT = -1.0;
}

void UBRHumanBrainComponent::SetHome(const FVector& Loc, float FacingYawDeg)
{
	Home = Loc;
	HomeYaw = FacingYawDeg;
	if (const UWorld* W = GetWorld())
	{
		CalmSince = W->GetTimeSeconds();
	}
}

FString UBRHumanBrainComponent::DescribeScriptMove() const
{
	const UBRBodyPhysComponent* Bp = BodyPhys.Get();
	const FString Out = FString::Printf(TEXT("brain %s, %d frames: cannot locomote %d (loco %d, motion frozen %d), no steering dir %d, ground not walkable %d, clamped %d, slowed by turning %d | last steer %s speed %.2f align %.2f | ground: %s"),
	                                    StateName(State), SDiag.Frames, SDiag.NoLoco, Bp && Bp->CanLocomote() ? 1 : 0, BRMotionFrozen() ? 1 : 0, SDiag.NoProbeDir,
	                                    SDiag.GroundFail, SDiag.Clamped, SDiag.Slow, *SDiag.LastSteer.ToCompactString(), SDiag.LastSpeed, SDiag.LastAlign,
	                                    SDiag.LastGround.IsEmpty() ? TEXT("-") : *SDiag.LastGround);
	SDiag = FScriptDiag();
	return Out;
}

void UBRHumanBrainComponent::HearShot(const FVector& MuzzleCm, const FVector& Dir, FName GunId, AActor* Shooter, bool bFriendlyShooter)
{
	if (Shooter && Shooter == GetOwner())
	{
		return;   // its own shot
	}
	FBRShotRequest R;
	R.GunId = GunId;
	R.MuzzleCm = MuzzleCm;
	R.Dir = Dir.GetSafeNormal();
	R.Shooter = Shooter;
	bHearFriendly = bFriendlyShooter;
	HandleShotFired(R);
	bHearFriendly = false;
}
