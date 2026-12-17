// BRHostileComponent.cpp — W13 HOSTILE: the role component of every campaign mission person (Human/BRHostileComponent.h,
// LEAD's contract). Armed people (hostile / suspect / agent) run the threat state machine with a timeline that CORE's
// judgment reads at every player trigger pull; civilians / the VIP carry props and answer verbal commands.
//
// State machine (times from Config/BRData/Campaign/hostile.json by weapon, carry and difficulty; research: training.md 4 / 6.3 / 6.4):
//   Concealed | LowReady --(auto trigger after "delay" / StartThreat)--> Telegraph (pre-attack cues: hand to the waistband,
//   blading, target glancing, unslinging, settling) --> Drawing (the weapon coming out / up; a threat) --> Aiming --> first shot
//   --> Firing (shots at intervals while the target is up).
//   Concealed | LowReady --(verbal command / aimed at: the spec's "standdown" roll)--> StandingDown (lowered, dropped: a
//   physics prop) --> Surrendered (hands up; kneels on "down"). Down from the vitals / body mode at any time; Disarmed when the
//   strong arm is hit out of use (the weapon falls).
// Timeline: every transition is stamped with UWorld::GetTimeSeconds() of the frame it becomes visible; GetThreatStateAt(T)
// returns the state of the last transition at or before T (the arm time's state before that).
// Everything is gated on having this component: ordinary Free Range humans never get one (br.hostile.Enable 0 = inert).
#include "Human/BRHostileComponent.h"

#include "Human/BRHostileTypes.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanAnim.h"
#include "Human/BRBodyPhysComponent.h"
#include "Human/BRVoiceComponent.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/BRPlayerAgentComponent.h"
#include "Data/BRGameData.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"

DEFINE_LOG_CATEGORY(LogBRHostile);

double FBRHostileImpl::GTickMs = 0.0;
int32 FBRHostileImpl::GTicks = 0;

namespace BRHostileLocal
{
	TArray<TWeakObjectPtr<UBRHostileComponent>> GAll;
	TAutoConsoleVariable<int32> CVarEnable(TEXT("br.hostile.Enable"), 1, TEXT("W13 HOSTILE: 0 = mission people are inert (no threat timeline steps, no firing, no poses); rollback switch"));
	TAutoConsoleVariable<int32> CVarLog(TEXT("br.hostile.Log"), 1, TEXT("W13 HOSTILE: 1 = BRHOSTILE state / command / shot log lines"));
	TAutoConsoleVariable<int32> CVarSeed(TEXT("br.hostile.Seed"), 0, TEXT("W13 HOSTILE: != 0 = fixed random seed per person (tests); 0 = random per mission attempt"));

	const TCHAR* StateName(EBRThreatState S)
	{
		switch (S)
		{
		case EBRThreatState::Unarmed: return TEXT("Unarmed");
		case EBRThreatState::Concealed: return TEXT("Concealed");
		case EBRThreatState::LowReady: return TEXT("LowReady");
		case EBRThreatState::Telegraph: return TEXT("Telegraph");
		case EBRThreatState::Drawing: return TEXT("Drawing");
		case EBRThreatState::Aiming: return TEXT("Aiming");
		case EBRThreatState::Firing: return TEXT("Firing");
		case EBRThreatState::StandingDown: return TEXT("StandingDown");
		case EBRThreatState::Surrendered: return TEXT("Surrendered");
		case EBRThreatState::Disarmed: return TEXT("Disarmed");
		case EBRThreatState::Down: return TEXT("Down");
		}
		return TEXT("?");
	}
	const TCHAR* RoleName(EBRCampaignRole R)
	{
		switch (R)
		{
		case EBRCampaignRole::None: return TEXT("none");
		case EBRCampaignRole::Civilian: return TEXT("civilian");
		case EBRCampaignRole::Vip: return TEXT("vip");
		case EBRCampaignRole::Agent: return TEXT("agent");
		case EBRCampaignRole::Suspect: return TEXT("suspect");
		case EBRCampaignRole::Hostile: return TEXT("hostile");
		}
		return TEXT("?");
	}
	float Pick(const FVector2D& R, FRandomStream& Rng)
	{
		return Rng.FRandRange(static_cast<float>(FMath::Min(R.X, R.Y)), static_cast<float>(FMath::Max(R.X, R.Y)));
	}
	FVector2D Range(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, const FVector2D& Def)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(O, Key);
		if (!V.IsValid())
		{
			return Def;
		}
		if (V->Type == EJson::Number)
		{
			return FVector2D(V->AsNumber(), V->AsNumber());
		}
		if (V->Type == EJson::Array && V->AsArray().Num() >= 2)
		{
			return FVector2D(V->AsArray()[0]->AsNumber(), V->AsArray()[1]->AsNumber());
		}
		return Def;
	}
	FVector YawDir(float Deg)
	{
		return FVector(FMath::Cos(FMath::DegreesToRadians(Deg)), FMath::Sin(FMath::DegreesToRadians(Deg)), 0.0);
	}
	bool Logging() { return CVarLog.GetValueOnGameThread() != 0; }
}

void BRHostileReg::All(const UWorld* W, TArray<UBRHostileComponent*>& Out)
{
	Out.Reset();
	BRHostileLocal::GAll.RemoveAll([](const TWeakObjectPtr<UBRHostileComponent>& C) { return !C.IsValid(); });
	for (const TWeakObjectPtr<UBRHostileComponent>& C : BRHostileLocal::GAll)
	{
		if (C.IsValid() && (!W || C->GetWorld() == W)) Out.Add(C.Get());
	}
}
const TCHAR* BRHostileReg::StateName(EBRThreatState S) { return BRHostileLocal::StateName(S); }

void FBRHostileImpl::SetLookAt(UBRHostileComponent* C, AActor* A)
{
	if (C && C->Impl)
	{
		C->Impl->LookAtActor = A;
		C->Impl->LookAtName = A ? FName(*A->GetName()) : NAME_None;
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s looks at %s"), *GetNameSafe(C->GetOwner()), *GetNameSafe(A));
	}
}

void FBRHostileImpl::SetDebugPose(UBRHostileComponent* C, FName Pose)
{
	if (C && C->Impl)
	{
		C->Impl->DebugPose = Pose;
		C->Impl->UpdateMount();
	}
}

// ─── basic API ──────────────────────────────────────────────────────────────────────────────────────────────────────
UBRHostileComponent::UBRHostileComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;   // before the brain (it waits for us): this frame's pose / moves
}

UBRHostileComponent* UBRHostileComponent::Find(const AActor* A) { return A ? A->FindComponentByClass<UBRHostileComponent>() : nullptr; }

bool UBRHostileComponent::IsNeutralized() const
{
	return ThreatState == EBRThreatState::Down || ThreatState == EBRThreatState::Surrendered || ThreatState == EBRThreatState::Disarmed;
}

EBRThreatState UBRHostileComponent::GetThreatStateAt(double WorldTimeS) const
{
	if (Timeline.Num() == 0)
	{
		return ThreatState;
	}
	if (WorldTimeS < Timeline[0].T)
	{
		return Timeline[0].S;
	}
	// last key with T <= WorldTimeS (keys are in time order)
	int32 Lo = 0, Hi = Timeline.Num() - 1;
	while (Lo < Hi)
	{
		const int32 Mid = (Lo + Hi + 1) / 2;
		if (Timeline[Mid].T <= WorldTimeS) Lo = Mid;
		else Hi = Mid - 1;
	}
	return Timeline[Lo].S;
}

void UBRHostileComponent::SetThreatState(EBRThreatState S, const TCHAR* Why)
{
	if (S == ThreatState && Timeline.Num() > 0)
	{
		return;
	}
	const UWorld* W = GetWorld();
	const double T = W ? W->GetTimeSeconds() : 0.0;
	const EBRThreatState Old = ThreatState;
	ThreatState = S;
	if (Timeline.Num() > 0 && Timeline.Last().T >= T)
	{
		Timeline.Last().S = S;   // two changes in one frame: the last one is what the frame shows
	}
	else
	{
		Timeline.Add({ T, S });
	}
	if (S == EBRThreatState::Drawing && ThreatStartT < 0.0)
	{
		ThreatStartT = T;
	}
	if (S == EBRThreatState::Drawing && GetOwner())
	{
		// the nearest bystander who sees the gun come out shouts it (VOICE "panic_gun"; harmless without lines)
		UBRHostileComponent* Best = nullptr;
		double BestD = 1200.0 * 1200.0;
		for (const TWeakObjectPtr<UBRHostileComponent>& Cp : BRHostileLocal::GAll)
		{
			UBRHostileComponent* C = Cp.Get();
			if (!C || C == this || C->GetWorld() != GetWorld() || !C->GetOwner() || C->GetRole() != EBRCampaignRole::Civilian || C->IsDown()) continue;
			const double D2 = FVector::DistSquared(C->GetOwner()->GetActorLocation(), GetOwner()->GetActorLocation());
			if (D2 < BestD) { BestD = D2; Best = C; }
		}
		if (Best && Best->Impl)
		{
			Best->Impl->Say(TEXT("panic_gun"), 0.65f);
		}
	}
	if (Impl)
	{
		Impl->StateT0 = T;
	}
	if (BRHostileLocal::Logging())
	{
		const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(this);
		const FName Nm = Cs ? Cs->GetActorName(GetOwner()) : NAME_None;
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s (%s) %s -> %s t=%.3f (%s)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), Nm.IsNone() ? TEXT("-") : *Nm.ToString(),
		       BRHostileLocal::StateName(Old), BRHostileLocal::StateName(S), T, Why);
	}
}

// ─── Arm ────────────────────────────────────────────────────────────────────────────────────────────────────────────
UBRHostileComponent* UBRHostileComponent::Arm(ABRHumanTarget* H, const TSharedPtr<FJsonObject>& Spec, EBRCampaignRole InRole, int32 Difficulty)
{
	using namespace BRHostileLocal;
	if (!H)
	{
		return nullptr;
	}
	UBRHostileComponent* C = H->FindComponentByClass<UBRHostileComponent>();
	if (!C)
	{
		C = NewObject<UBRHostileComponent>(H, TEXT("BRHostile"));
		C->RegisterComponent();
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	if (!C->Impl)
	{
		C->Impl = MakeShared<FBRHostileImpl>();
	}
	FBRHostileImpl& I = *C->Impl;
	if (I.ItemRoot.IsValid())
	{
		I.DestroyItem();
	}
	if (I.WoundH.IsValid())
	{
		H->OnWound.Remove(I.WoundH);
	}
	I = FBRHostileImpl();
	I.Owner = C;
	I.Human = H;
	I.Brain = H->FindComponentByClass<UBRHumanBrainComponent>();
	I.Difficulty = FMath::Clamp(Difficulty, 0, 2);
	C->Role = InRole;
	C->ShotsFired = 0;
	C->ThreatStartT = -1.0;
	C->Timeline.Reset();
	const int32 Seed = CVarSeed.GetValueOnGameThread() != 0 ? CVarSeed.GetValueOnGameThread() ^ static_cast<int32>(GetTypeHash(H->GetName()))
	                                                        : static_cast<int32>(GetTypeHash(H->GetName()) ^ static_cast<uint32>(FPlatformTime::Cycles()));
	I.Rng.Initialize(Seed);

	// role defaults, then the spec (SCHEMA.md "arm")
	switch (InRole)
	{
	case EBRCampaignRole::Hostile: I.Behaviour = TEXT("attack"); I.Weapon = TEXT("pistol"); break;
	case EBRCampaignRole::Suspect: I.Behaviour = TEXT("standdown"); I.Weapon = TEXT("pistol"); I.Carry = TEXT("holstered"); I.StanddownP = 0.6f; I.bManual = true; break;
	case EBRCampaignRole::Agent: I.Behaviour = TEXT("passive"); I.Weapon = TEXT("pistol"); I.Carry = TEXT("holstered"); I.bManual = true; break;
	default: I.Behaviour = TEXT("passive"); I.bManual = true; break;
	}
	if (Spec.IsValid())
	{
		auto S = [&Spec](const TCHAR* K, FName Def) { const FString V = BRData::Str(Spec, K); return V.IsEmpty() ? Def : FName(*V.ToLower()); };
		I.Weapon = S(TEXT("weapon"), I.Weapon);
		if (I.Weapon == TEXT("none")) I.Weapon = NAME_None;
		I.Prop = S(TEXT("prop"), I.Prop);
		if (I.Prop == TEXT("none")) I.Prop = NAME_None;
		I.Carry = S(TEXT("carry"), I.Carry);
		I.TargetName = S(TEXT("target"), I.TargetName);
		I.Behaviour = S(TEXT("behaviour"), S(TEXT("behavior"), I.Behaviour));
		const FString Trig = BRData::Str(Spec, TEXT("trigger")).ToLower();
		if (!Trig.IsEmpty()) I.bManual = Trig == TEXT("manual");
		else if (InRole == EBRCampaignRole::Hostile) I.bManual = false;
		I.Delay = Range(Spec, TEXT("delay"), I.Delay);
		I.Telegraph = Range(Spec, TEXT("telegraph"), I.Telegraph);
		I.StanddownP = static_cast<float>(BRData::Num(Spec, TEXT("standdown"), I.StanddownP));
		I.StanddownAimP = static_cast<float>(BRData::Num(Spec, TEXT("standdownAim"), BRData::Num(Spec, TEXT("aimStanddown"), -1.0)));
		// an unarmed person whose prop is "concealed" keeps it in the pocket until {"threat"} (the classic reach: MISSIONS-A m2)
		I.bPropHidden = I.Weapon.IsNone() && !I.Prop.IsNone() && BRData::Str(Spec, TEXT("carry")).ToLower() == TEXT("concealed");
		I.Stance = S(TEXT("stance"), I.Stance);
		I.AccuracyMul = FMath::Max(0.05f, static_cast<float>(BRData::Num(Spec, TEXT("accuracy"), 1.0)));
		I.SpeedMul = FMath::Max(0.1f, static_cast<float>(BRData::Num(Spec, TEXT("speed"), 1.0)));
		const FString La = BRData::Str(Spec, TEXT("lookAt"));
		I.LookAtName = La.IsEmpty() ? NAME_None : FName(*La.ToLower());
	}
	if (InRole == EBRCampaignRole::Civilian || InRole == EBRCampaignRole::Vip || InRole == EBRCampaignRole::None)
	{
		if (!I.Weapon.IsNone())
		{
			UE_LOG(LogBRHostile, Warning, TEXT("BRHOSTILE %s: role %s carries no weapon (spec weapon '%s' ignored)"), *H->GetName(), RoleName(InRole), *I.Weapon.ToString());
		}
		I.Weapon = NAME_None;
	}
	if (!I.Weapon.IsNone() && !Cf.Weapon(I.Weapon))
	{
		UE_LOG(LogBRHostile, Warning, TEXT("BRHOSTILE %s: unknown weapon '%s' (pistol | rifle | sniper): unarmed"), *H->GetName(), *I.Weapon.ToString());
		I.Weapon = NAME_None;
	}
	if (I.Prop == TEXT("charge"))
	{
		// a demolition charge carrier (m5): an armed role whose "weapon" is the charge; presenting = carrying it at a run
		I.Weapon = TEXT("charge");
		I.Prop = NAME_None;
		if (I.Carry == TEXT("concealed") || I.Carry == TEXT("holstered")) I.Carry = TEXT("low_ready");
	}
	if (I.Weapon == TEXT("sniper") || I.Weapon == TEXT("rifle"))
	{
		if (I.Carry == TEXT("concealed")) I.Carry = TEXT("slung");   // a long gun cannot hide in a waistband
	}
	C->Held = I.IsArmed() ? I.Weapon : I.Prop;
	EBRThreatState S0 = EBRThreatState::Unarmed;
	if (I.IsArmed())
	{
		if (I.Carry == TEXT("aimed")) S0 = EBRThreatState::Aiming;
		else if (I.Carry == TEXT("low_ready") || I.Carry == TEXT("slung")) S0 = EBRThreatState::LowReady;
		else S0 = EBRThreatState::Concealed;
	}
	C->ThreatState = S0;
	const double Now = C->GetWorld() ? C->GetWorld()->GetTimeSeconds() : 0.0;
	C->Timeline.Add({ Now, S0 });
	I.StateT0 = Now;
	if (S0 == EBRThreatState::Aiming)
	{
		C->ThreatStartT = Now;
	}
	// the auto trigger (attackers; suspects escalate unless talked down first)
	if (I.IsArmed() && !I.bManual && I.Behaviour != TEXT("passive"))
	{
		I.AutoT = Now + Pick(I.Delay, I.Rng);
	}
	I.NextSecurityT = Now + Pick(Cf.SecurityCheckS, I.Rng) * 0.5f;
	I.NextGlanceT = Now + Pick(Cf.GlanceS, I.Rng);
	I.NextAimRollT = Now + Cf.AimedEveryS;
	if (UBRHumanBrainComponent* B = I.Brain.Get())
	{
		B->SetDriver(C, C->Impl.Get());
		B->AddTickPrerequisiteComponent(C);
	}
	if (USkeletalMeshComponent* Body = H->GetBody())
	{
		Body->AddTickPrerequisiteComponent(C);
	}
	{
		TWeakObjectPtr<UBRHostileComponent> Wc(C);
		I.WoundH = H->OnWound.AddLambda([Wc](const FBRWoundEvent& Wv)
		{
			if (UBRHostileComponent* Cc = Wc.Get())
			{
				if (Cc->Impl) Cc->Impl->OnWound(Wv);
			}
		});
	}
	GAll.AddUnique(C);
	C->SetComponentTickEnabled(true);
	UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE armed %s role %s weapon %s prop %s carry %s behaviour %s trigger %s delay %.1f-%.1f telegraph %.1f-%.1f standdown %.2f stance %s target %s difficulty %d -> %s"),
	       *H->GetName(), RoleName(InRole), I.Weapon.IsNone() ? TEXT("-") : *I.Weapon.ToString(), I.Prop.IsNone() ? TEXT("-") : *I.Prop.ToString(), *I.Carry.ToString(),
	       *I.Behaviour.ToString(), I.bManual ? TEXT("manual") : TEXT("auto"), I.Delay.X, I.Delay.Y, I.Telegraph.X, I.Telegraph.Y, I.StanddownP, *I.Stance.ToString(),
	       *I.TargetName.ToString(), I.Difficulty, StateName(S0));
	return C;
}

void UBRHostileComponent::BeginPlay()
{
	Super::BeginPlay();
	BRHostileLocal::GAll.AddUnique(this);
}

void UBRHostileComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	BRHostileLocal::GAll.RemoveAll([this](const TWeakObjectPtr<UBRHostileComponent>& C) { return !C.IsValid() || C.Get() == this; });
	if (Impl)
	{
		if (UBRHumanBrainComponent* B = Impl->Brain.Get())
		{
			B->SetDriver(nullptr, nullptr);
		}
		if (ABRHumanTarget* Hh = Impl->Human.Get())
		{
			Hh->OnWound.Remove(Impl->WoundH);
		}
		// dropped props leave with their person (mission despawn / end)
		for (const TWeakObjectPtr<AActor>& D : Impl->Dropped)
		{
			if (AActor* A = D.Get())
			{
				A->Destroy();
			}
		}
		Impl->Dropped.Reset();
		if (AActor* Ch = Impl->ChargeActor.Get())
		{
			Ch->Destroy();
		}
	}
	Super::EndPlay(EndPlayReason);
}

void UBRHostileComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!Impl || TickType != LEVELTICK_All || BRHostileLocal::CVarEnable.GetValueOnGameThread() == 0 || !BRHostileCfg().bEnabled)
	{
		return;
	}
	const uint64 C0 = FPlatformTime::Cycles64();
	Impl->Tick(FMath::Min(DeltaTime, 0.1f));
	FBRHostileImpl::GTickMs += FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64() - C0);
	++FBRHostileImpl::GTicks;
}

// ─── script control ─────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHostileComponent::StartThreat()
{
	if (Impl && !Impl->IsArmed())
	{
		// an unarmed person: the reach (hand into the jacket ~1.5-2 s, then the phone / wallet comes out). A cue, never a
		// threat state: stays Unarmed
		FBRHostileImpl& I = *Impl;
		if (!I.Prop.IsNone() && (I.bPropHidden || Held.IsNone()))
		{
			I.bPropHidden = false;
			Held = I.Prop;
			I.ReachUntil = I.Now() + I.Rng.FRandRange(1.5f, 2.0f);
			I.ReachItem = I.Prop;
			if (BRHostileLocal::Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s reaches into the jacket for the %s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *I.Prop.ToString());
		}
		return;
	}
	if (!Impl)
	{
		return;
	}
	FBRHostileImpl& I = *Impl;
	const double T = I.Now();
	switch (ThreatState)
	{
	case EBRThreatState::Concealed:
	case EBRThreatState::LowReady:
		I.bThreatStarted = true;
		I.AutoT = -1.0;
		I.NextT = T + I.TelegraphTime();
		SetThreatState(EBRThreatState::Telegraph, TEXT("StartThreat"));
		I.Say(TEXT("hostile_shout"), 0.7f);
		break;
	case EBRThreatState::Aiming:
		if (I.NextT < 0.0)
		{
			I.NextT = T + I.AimTime();   // an "aimed" person waiting for its cue
		}
		break;
	default:
		break;
	}
}

void UBRHostileComponent::SetTarget(AActor* NewTarget)
{
	if (Impl)
	{
		Impl->TargetActor = NewTarget;
		Impl->bTargetResolved = NewTarget != nullptr;
		if (!NewTarget)
		{
			Impl->TargetName = TEXT("player");
		}
	}
}

void UBRHostileComponent::Hold(bool bHold)
{
	if (!Impl || Impl->bHeld == bHold)
	{
		return;
	}
	FBRHostileImpl& I = *Impl;
	const double T = I.Now();
	if (bHold)
	{
		I.bHeld = true;
		I.HoldT0 = T;
	}
	else
	{
		// resume: every pending timed step moves by the time spent held
		const double Dt = T - I.HoldT0;
		for (double* X : { &I.NextT, &I.AutoT, &I.FireNextT, &I.DropT, &I.HesitateUntil })
		{
			if (*X >= 0.0) *X += Dt;
		}
		I.bHeld = false;
	}
	if (BRHostileLocal::Logging())
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s %s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), bHold ? TEXT("held") : TEXT("released"));
	}
}

void UBRHostileComponent::Surrender()
{
	if (!Impl)
	{
		return;
	}
	if (!Impl->IsArmed() || ThreatState == EBRThreatState::Unarmed)
	{
		if (UBRHumanBrainComponent* B = Impl->Brain.Get())
		{
			B->ForceState(EBRHumanState::Surrender, 1.0e6f);
		}
		return;
	}
	Impl->BeginStanddown(TEXT("scripted surrender"));
}

void UBRHostileComponent::MoveTo(const FVector& WorldCm, float SpeedMs)
{
	if (!Impl)
	{
		return;
	}
	const float NewSpeed = SpeedMs > 0.f ? SpeedMs : 1.4f;
	if (Impl->bMoving && FVector::Dist2D(Impl->MoveGoal, WorldCm) < 30.0 && FMath::IsNearlyEqual(Impl->MoveSpeedMs, NewSpeed, 0.05f))
	{
		// W13 HOSTILE: the same move issued again (MISSIONS-A re-issues the retreat in the same frame): it simply continues
		// (the stall / timeout clocks keep running: a repeat can not hide a stuck move)
		if (BRHostileLocal::Logging())
		{
			UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s move to %s again: continues (%.1f m left)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
			       *WorldCm.ToCompactString(), GetOwner() ? FVector::Dist2D(GetOwner()->GetActorLocation(), WorldCm) / 100.0 : 0.0);
		}
		return;
	}
	if (const UBRHumanBrainComponent* DB = Impl->Brain.Get())
	{
		DB->DescribeScriptMove();   // (resets the per-move diagnostics)
	}
	Impl->bMoving = true;
	Impl->MoveGoal = WorldCm;
	Impl->MoveSpeedMs = NewSpeed;
	Impl->MoveStartT = Impl->Now();
	Impl->MoveProgressT = Impl->MoveStartT;
	Impl->MoveLastT = Impl->MoveStartT;
	Impl->MoveActiveS = 0.0;
	Impl->MoveBestDist = -1.f;
	Impl->MoveStartDist = GetOwner() ? static_cast<float>(FVector::Dist2D(GetOwner()->GetActorLocation(), WorldCm)) : 0.f;
	if (BRHostileLocal::Logging())
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s move to %s at %.1f m/s (%.1f m)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *WorldCm.ToCompactString(),
		       Impl->MoveSpeedMs, GetOwner() ? FVector::Dist2D(GetOwner()->GetActorLocation(), WorldCm) / 100.0 : 0.0);
	}
}

bool UBRHostileComponent::IsMoving() const
{
	return Impl && Impl->bMoving;
}

void UBRHostileComponent::SetHeld(FName What)
{
	if (!Impl)
	{
		Held = What;
		return;
	}
	FBRHostileImpl& I = *Impl;
	const FName Item = (What == TEXT("none") || What.IsNone()) ? NAME_None : What;
	if (Item == Held)
	{
		if (I.bPropHidden && !Item.IsNone())
		{
			// hold_prop on a prop still in the pocket: it comes out (a short reach)
			I.bPropHidden = false;
			I.ReachUntil = I.Now() + 0.85;
			I.ReachItem = Item;
		}
		return;
	}
	if (!Item.IsNone() && BRHeld::IsWeapon(Item))
	{
		I.Weapon = Item;
	}
	else
	{
		// a civilian reaching into a jacket / pocket first (a red herring that reads like a draw: training.md 6.4)
		if (!Item.IsNone() && Held.IsNone() && !I.IsArmed())
		{
			I.ReachUntil = I.Now() + 0.85;
			I.ReachItem = Item;
		}
		I.Prop = Item;
		if (I.IsArmed() && Item.IsNone())
		{
			I.Weapon = NAME_None;
		}
	}
	Held = I.IsArmed() ? I.Weapon : I.Prop;
	I.DestroyItem();
	if (BRHostileLocal::Logging())
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s holds %s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), Held.IsNone() ? TEXT("nothing") : *Held.ToString());
	}
}

// ─── verbal commands ────────────────────────────────────────────────────────────────────────────────────────────────
void UBRHostileComponent::HearCommand(const FVector& FromWorld, FName Command)
{
	using namespace BRHostileLocal;
	if (!Impl || ThreatState == EBRThreatState::Down)
	{
		return;
	}
	FBRHostileImpl& I = *Impl;
	const FBRHostileCfg& Cf = BRHostileCfg();
	const double T = I.Now();
	I.LastCmdT = T;
	I.LastCmd = Command;
	const FString Who = GetOwner() ? GetOwner()->GetName() : TEXT("?");
	UBRHumanBrainComponent* B = I.Brain.Get();
	// civilians get down / show their hands; the VIP and friendly agents carry on
	if (!I.IsArmed())
	{
		if (Role == EBRCampaignRole::Civilian || Role == EBRCampaignRole::None)
		{
			if (B)
			{
				const bool bDown = Command == TEXT("down");
				B->ForceState(bDown ? EBRHumanState::Cowering : EBRHumanState::Surrender, I.Rng.FRandRange(7.f, 11.f));
			}
			if (Command == TEXT("drop") && !Held.IsNone() && I.Rng.FRand() < 0.6f)
			{
				I.DropItem(TEXT("command: drop"));
			}
			I.Say(I.Rng.FRand() < 0.5f ? TEXT("comply") : TEXT("panic_gun"), 0.55f);
			if (Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s civilian hears '%s': %s"), *Who, *Command.ToString(), Command == TEXT("down") ? TEXT("gets down") : TEXT("shows hands"));
		}
		return;
	}
	if (Role == EBRCampaignRole::Agent)
	{
		return;
	}
	switch (ThreatState)
	{
	case EBRThreatState::Surrendered:
	case EBRThreatState::StandingDown:
	case EBRThreatState::Disarmed:
		if (Command == TEXT("down"))
		{
			I.bKneelOnSurrender = true;
		}
		I.Say(TEXT("comply"), 0.5f);
		if (Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s (%s) hears '%s': complies%s"), *Who, StateName(ThreatState), *Command.ToString(), I.bKneelOnSurrender ? TEXT(", kneels") : TEXT(""));
		return;
	case EBRThreatState::Drawing:
	case EBRThreatState::Aiming:
		if (I.Behaviour != TEXT("brandish"))
		{
			if (Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s ignores '%s' (%s)"), *Who, *Command.ToString(), StateName(ThreatState));
			return;
		}
		// a brandisher can still be talked down (it never meant to shoot)
		[[fallthrough]];
	case EBRThreatState::Concealed:
	case EBRThreatState::LowReady:
	case EBRThreatState::Telegraph:
	{
		const bool bAttacker = I.Behaviour == TEXT("attack");
		if (ThreatState == EBRThreatState::Telegraph && bAttacker)
		{
			if (Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s ignores '%s' (attacker, telegraph)"), *Who, *Command.ToString());
			return;
		}
		// a suspect stops (a scripted run ends), turns to the voice and hesitates before deciding
		if (!bAttacker)
		{
			I.bMoving = false;
			I.HesitateUntil = T + Pick(Cf.HesitateS, I.Rng);
			if (I.AutoT >= 0.0) I.AutoT = FMath::Max(I.AutoT, I.HesitateUntil);
			I.GlanceAt = FromWorld;
		}
		I.RollStanddown(I.StanddownP * Cf.CommandFactor, *FString::Printf(TEXT("command '%s'"), *Command.ToString()));
		if (ThreatState != EBRThreatState::StandingDown && !bAttacker)
		{
			I.Say(TEXT("standoff"), 0.6f);
		}
		if (Command == TEXT("down"))
		{
			I.bKneelOnSurrender = true;
		}
		return;
	}
	default:
		if (Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s ignores '%s' (%s)"), *Who, *Command.ToString(), StateName(ThreatState));
		return;
	}
}

void UBRHostileComponent::BroadcastCommand(UWorld* W, const FVector& FromWorld, FName Command, float RadiusM)
{
	using namespace BRHostileLocal;
	if (!W)
	{
		return;
	}
	const double R = FMath::Max(1.f, RadiusM) * 100.0;
	int32 N = 0;
	TArray<TWeakObjectPtr<UBRHostileComponent>> All = GAll;
	for (const TWeakObjectPtr<UBRHostileComponent>& Cp : All)
	{
		UBRHostileComponent* C = Cp.Get();
		if (!C || C->GetWorld() != W || !C->GetOwner())
		{
			continue;
		}
		if (FVector::Dist(C->GetOwner()->GetActorLocation(), FromWorld) <= R)
		{
			C->HearCommand(FromWorld, Command);
			++N;
		}
	}
	if (Logging())
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE command '%s' from %s within %.0f m: %d people hear it"), *Command.ToString(), *FromWorld.ToCompactString(), RadiusM, N);
	}
}

FString UBRHostileComponent::Describe() const
{
	using namespace BRHostileLocal;
	const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(this);
	const FName Nm = Cs ? Cs->GetActorName(GetOwner()) : NAME_None;
	FString S = FString::Printf(TEXT("%s (%s) role %s state %s held %s shots %d threat@%.2f"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
	                            Nm.IsNone() ? TEXT("-") : *Nm.ToString(), RoleName(Role), StateName(ThreatState), Held.IsNone() ? TEXT("-") : *Held.ToString(), ShotsFired, ThreatStartT);
	if (Impl)
	{
		const FBRHostileImpl& I = *Impl;
		const double T = I.Now();
		AActor* Tg = I.TargetActor.Get();
		S += FString::Printf(TEXT(" | %s carry %s behaviour %s %s next %+.2f auto %+.2f%s%s mount %d target %s"), I.IsArmed() ? TEXT("armed") : TEXT("unarmed"), *I.Carry.ToString(),
		                     *I.Behaviour.ToString(), I.bManual ? TEXT("manual") : TEXT("auto"), I.NextT >= 0.0 ? I.NextT - T : 0.0, I.AutoT >= 0.0 ? I.AutoT - T : 0.0,
		                     I.bHeld ? TEXT(" HELD") : TEXT(""), I.bMoving ? TEXT(" MOVING") : TEXT(""), static_cast<int32>(I.Mount), Tg ? *Tg->GetName() : *I.TargetName.ToString());
	}
	S += FString::Printf(TEXT(" | timeline %d keys:"), Timeline.Num());
	for (int32 i = FMath::Max(0, Timeline.Num() - 6); i < Timeline.Num(); ++i)
	{
		S += FString::Printf(TEXT(" %.2f %s"), Timeline[i].T, StateName(Timeline[i].S));
	}
	return S;
}

// ─── the per-person state machine (FBRHostileImpl) ──────────────────────────────────────────────────────────────────
double FBRHostileImpl::Now() const
{
	const UWorld* W = Owner ? Owner->GetWorld() : nullptr;
	return W ? W->GetTimeSeconds() : 0.0;
}

void FBRHostileImpl::Say(FName Category, float Prio) const
{
	if (const ABRHumanTarget* H = Human.Get())
	{
		if (UBRVoiceComponent* V = H->FindComponentByClass<UBRVoiceComponent>())
		{
			V->Say(Category, Prio);   // harmless when VOICE has no lines for the category
		}
	}
}

AActor* FBRHostileImpl::ResolveTarget()
{
	if (AActor* A = TargetActor.Get())
	{
		return A;
	}
	UWorld* W = Owner ? Owner->GetWorld() : nullptr;
	if (!W)
	{
		return nullptr;
	}
	if (TargetName.IsNone() || TargetName == TEXT("player"))
	{
		APawn* P = UGameplayStatics::GetPlayerPawn(W, 0);
		TargetActor = P;
		return P;
	}
	if (const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(Owner))
	{
		if (AActor* A = Cs->FindActor(TargetName))
		{
			TargetActor = A;
			return A;
		}
	}
	if (TargetName == TEXT("vip"))
	{
		for (const TWeakObjectPtr<UBRHostileComponent>& Cp : BRHostileLocal::GAll)
		{
			if (Cp.IsValid() && Cp->GetWorld() == W && Cp->GetRole() == EBRCampaignRole::Vip)
			{
				TargetActor = Cp->GetOwner();
				return Cp->GetOwner();
			}
		}
	}
	return nullptr;
}

FVector FBRHostileImpl::TargetAimPoint(AActor* T) const
{
	if (!T)
	{
		return FVector::ZeroVector;
	}
	if (const ABRHumanTarget* H = Cast<ABRHumanTarget>(T))
	{
		const USkeletalMeshComponent* B = H->GetBody();
		if (B && B->GetBoneIndex(TEXT("spine_04")) != INDEX_NONE)
		{
			return B->GetBoneLocation(TEXT("spine_04"));
		}
		return H->GetPelvisLocation() + FVector(0, 0, 35);
	}
	if (const APawn* P = Cast<APawn>(T))
	{
		FVector Eye;
		FRotator R;
		P->GetActorEyesViewPoint(Eye, R);
		return Eye - FVector(0, 0, 30);   // upper chest
	}
	return T->GetActorLocation();
}

FVector FBRHostileImpl::EyePos() const
{
	const ABRHumanTarget* H = Human.Get();
	const USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
	if (B && B->GetBoneIndex(TEXT("head")) != INDEX_NONE)
	{
		return B->GetBoneLocation(TEXT("head")) + FVector(0, 0, 8);
	}
	return H ? H->GetActorLocation() + FVector(0, 0, 160) : FVector::ZeroVector;
}

const FBRHostileCfg::FCarryTiming* FBRHostileImpl::CarryTiming() const
{
	const FBRHostileCfg::FWeapon* Wp = BRHostileCfg().Weapon(Weapon);
	if (!Wp)
	{
		return nullptr;
	}
	if (const FBRHostileCfg::FCarryTiming* C = Wp->Carry.Find(Carry))
	{
		return C;
	}
	return Wp->Carry.Find(TEXT("concealed"));
}

float FBRHostileImpl::DrawTime() const
{
	const FBRHostileCfg::FCarryTiming* C = CarryTiming();
	if (!C)
	{
		return 0.5f;
	}
	return (C->Draw[Difficulty] + C->Unsling[Difficulty]) / SpeedMul;
}

float FBRHostileImpl::AimTime() const
{
	const FBRHostileCfg::FCarryTiming* C = CarryTiming();
	return (C ? C->Aim[Difficulty] : 0.3f) / SpeedMul;
}

FVector2D FBRHostileImpl::FireInterval() const
{
	const FBRHostileCfg::FWeapon* Wp = BRHostileCfg().Weapon(Weapon);
	const FVector2D I = Wp ? Wp->Interval[Difficulty] : FVector2D(0.8, 1.2);
	return I / SpeedMul;
}

float FBRHostileImpl::TelegraphTime()
{
	const FBRHostileCfg& Cf = BRHostileCfg();
	const FVector2D R = Telegraph.X >= 0.0 ? Telegraph : Cf.TelegraphDefault;
	return BRHostileLocal::Pick(R, Rng) * Cf.TelegraphScale[Difficulty];
}

bool FBRHostileImpl::BrainNoFear() const
{
	const EBRCampaignRole R = Owner ? Owner->GetRole() : EBRCampaignRole::None;
	if (R == EBRCampaignRole::Vip && bMoving && BRHostileCfg().bDetailTrustsAgent)
	{
		return true;   // the protectee's scripted move (an evacuation) wins over cowering / surrendering
	}
	return IsArmed() || R == EBRCampaignRole::Agent || R == EBRCampaignRole::Suspect || R == EBRCampaignRole::Hostile;
}

bool FBRHostileImpl::BrainTrustsPlayer() const
{
	const EBRCampaignRole R = Owner ? Owner->GetRole() : EBRCampaignRole::None;
	return (R == EBRCampaignRole::Vip || R == EBRCampaignRole::Agent) && BRHostileCfg().bDetailTrustsAgent;
}

bool FBRHostileImpl::BrainMoveGoal(FVector& OutGoal, float& OutSpeedMs) const
{
	if (!bMoving || bHeld || !Owner || Owner->IsNeutralized() || Stance == TEXT("prone"))
	{
		return false;
	}
	if (Owner->GetThreatState() == EBRThreatState::StandingDown)
	{
		return false;
	}
	OutGoal = MoveGoal;   // (moving while aiming / firing is allowed: the mission decides; the shot gets the shooter-speed penalty)
	OutSpeedMs = MoveSpeedMs;
	return true;
}

void FBRHostileImpl::BrainMoveDone(bool bArrived)
{
	bMoving = false;
	if (UBRHumanBrainComponent* B = Brain.Get())
	{
		if (const ABRHumanTarget* H = Human.Get())
		{
			B->SetHome(H->GetActorLocation(), B->GetFacingYaw());
		}
	}
	if (BRHostileLocal::Logging())
	{
		if (bArrived)
		{
			UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s move arrived after %.1f s"), Human.IsValid() ? *Human->GetName() : TEXT("?"), Now() - MoveStartT);
		}
		else
		{
			UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE move blocked %s (steering boxed in, gave up) after %.1f s at %s, goal %s"), Human.IsValid() ? *Human->GetName() : TEXT("?"),
			       Now() - MoveStartT, Human.IsValid() ? *Human->GetActorLocation().ToCompactString() : TEXT("?"), *MoveGoal.ToCompactString());
		}
	}
}

bool FBRHostileImpl::BrainFaceYaw(float& OutYawDeg) const
{
	if (!Owner || !Human.IsValid() || Stance == TEXT("prone"))
	{
		return false;   // a prone body does not turn in place (stepping feet): it keeps its spawn facing ("face" in the mission)
	}
	const EBRThreatState S = Owner->GetThreatState();
	FVector At = FVector::ZeroVector;
	const double T = Now();
	if (HesitateUntil > T && !GlanceAt.IsNearlyZero())
	{
		At = GlanceAt;   // turned to the voice
	}
	else if (IsArmed() && (S == EBRThreatState::Telegraph || S == EBRThreatState::Drawing || S == EBRThreatState::Aiming || S == EBRThreatState::Firing))
	{
		At = TargetAimPoint(TargetActor.Get());
	}
	else if (S == EBRThreatState::Surrendered || S == EBRThreatState::StandingDown)
	{
		if (const APawn* P = UGameplayStatics::GetPlayerPawn(Human.Get(), 0)) At = P->GetActorLocation();
	}
	else if (LookAtActor.IsValid() && !IsArmed() && Brain.IsValid() && (Brain->GetState() == EBRHumanState::Calm || Brain->GetState() == EBRHumanState::Alert))
	{
		// "lookAt": the crowd turns to face the speaker (only past 25 deg: small head turns do the rest)
		const FVector D0 = LookAtActor->GetActorLocation() - Human->GetActorLocation();
		const float Want = FMath::RadiansToDegrees(FMath::Atan2(D0.Y, D0.X));
		if (FMath::Abs(FMath::FindDeltaAngleDegrees(Brain->GetFacingYaw(), Want)) > 25.f)
		{
			At = LookAtActor->GetActorLocation();
		}
	}
	if (At.IsNearlyZero())
	{
		return false;
	}
	const FVector D = At - Human->GetActorLocation();
	if (D.Size2D() < 30.0)
	{
		return false;
	}
	OutYawDeg = FMath::RadiansToDegrees(FMath::Atan2(D.Y, D.X));
	return true;
}

bool FBRHostileImpl::BrainLook(FVector& OutWorld) const
{
	if (!Owner || !Human.IsValid())
	{
		return false;
	}
	const double T = Now();
	const EBRThreatState S = Owner->GetThreatState();
	if (GlanceEndT > T && !GlanceAt.IsNearlyZero())
	{
		OutWorld = GlanceAt;
		return true;
	}
	if (HesitateUntil > T && !GlanceAt.IsNearlyZero())
	{
		OutWorld = GlanceAt;
		return true;
	}
	if (IsArmed() && (S == EBRThreatState::Drawing || S == EBRThreatState::Aiming || S == EBRThreatState::Firing || (S == EBRThreatState::Telegraph && GlanceEndT > T)))
	{
		const FVector P = TargetAimPoint(TargetActor.Get());
		if (!P.IsNearlyZero())
		{
			OutWorld = P + FVector(0, 0, 20);
			return true;
		}
	}
	if (!IsArmed() && !Prop.IsNone() && (Prop == TEXT("camera_long") || Prop == TEXT("phone")))
	{
		const FVector P = TargetAimPoint(TargetActor.Get());
		if (!P.IsNearlyZero() && TargetActor.IsValid() && !Cast<APawn>(TargetActor.Get()))
		{
			OutWorld = P + FVector(0, 0, 20);   // the photographer watches what they film
			return true;
		}
	}
	// "lookAt": a crowd watching the speaker, with a glance around every 7-11 s (not while afraid / surrendering: the brain's
	// own threat look wins then)
	if (LookAtActor.IsValid() && Brain.IsValid())
	{
		const EBRHumanState Hs = Brain->GetState();
		if (Hs == EBRHumanState::Calm || Hs == EBRHumanState::Alert || Hs == EBRHumanState::Hurt)
		{
			const float Ph = FMath::Fmod(static_cast<float>(T) + 5.3f * static_cast<float>(GetTypeHash(Human->GetName()) % 97u), 9.f + static_cast<float>(GetTypeHash(Human->GetName()) % 3u));
			if (Ph > 1.6f)
			{
				OutWorld = LookAtPoint();
				return !OutWorld.IsNearlyZero();
			}
		}
	}
	return false;
}

FVector FBRHostileImpl::LookAtPoint() const
{
	const AActor* A = LookAtActor.Get();
	if (const ABRHumanTarget* H = Cast<ABRHumanTarget>(A))
	{
		const USkeletalMeshComponent* B = H->GetBody();
		if (B && B->GetBoneIndex(TEXT("head")) != INDEX_NONE)
		{
			return B->GetBoneLocation(TEXT("head")) + FVector(0, 0, 6);
		}
	}
	return A ? A->GetActorLocation() + FVector(0, 0, 150) : FVector::ZeroVector;
}

void FBRHostileImpl::GiveUpMove(const TCHAR* Why)
{
	bMoving = false;
	if (UBRHumanBrainComponent* B = Brain.Get())
	{
		if (const ABRHumanTarget* H = Human.Get())
		{
			B->SetHome(H->GetActorLocation(), B->GetFacingYaw());
		}
	}
	const UBRHumanBrainComponent* DB = Brain.Get();
	UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE move blocked %s (%s) after %.1f s at %s, goal %s (%.1f m left) | %s"), Human.IsValid() ? *Human->GetName() : TEXT("?"), Why,
	       Now() - MoveStartT, Human.IsValid() ? *Human->GetActorLocation().ToCompactString() : TEXT("?"), *MoveGoal.ToCompactString(),
	       Human.IsValid() ? FVector::Dist2D(Human->GetActorLocation(), MoveGoal) / 100.0 : 0.0, DB ? *DB->DescribeScriptMove() : TEXT("no brain"));
}

void FBRHostileImpl::BrainAffect(FBRHumanAffect& A) const
{
	if (!Owner || !IsArmed())
	{
		return;
	}
	const EBRThreatState S = Owner->GetThreatState();
	if (S == EBRThreatState::Surrendered || S == EBRThreatState::StandingDown || S == EBRThreatState::Disarmed)
	{
		A.Fear = FMath::Max(A.Fear, 0.55f);
		return;
	}
	if (Behaviour == TEXT("attack"))
	{
		// focused, not afraid: hard face, heavy breathing at the moment of the attack
		A.Fear *= 0.25f;
		const bool bAct = S == EBRThreatState::Telegraph || S == EBRThreatState::Drawing || S == EBRThreatState::Aiming || S == EBRThreatState::Firing;
		A.Anger = FMath::Max(A.Anger, bAct ? 0.55f : 0.15f);
		A.Exertion = FMath::Max(A.Exertion, bAct ? 0.5f : 0.15f);
	}
	else
	{
		// a suspect: nervous (aimed at -> scared, cornered)
		A.Fear = FMath::Max(A.Fear, bNervous ? 0.5f : 0.2f);
		A.Exertion = FMath::Max(A.Exertion, bNervous ? 0.4f : 0.1f);
	}
}

void FBRHostileImpl::BrainPose(FBRPoseIntent& P) const
{
	if (!Owner || BRHostileLocal::CVarEnable.GetValueOnGameThread() == 0 || !BRHostileCfg().bEnabled)
	{
		return;
	}
	const double T = Now();
	const EBRThreatState S = Owner->GetThreatState();
	const FName Item = Owner->GetHeld();
	const uint8 Kind = (Mount == BRHeld::EMount::Hand) ? BRHeld::KindOf(Item) : BRHeld::None;
	P.HeldKind = Kind;
	if (!DebugPose.IsNone())
	{
		// br.hostile.Pose (contact sheets): one named pose, nothing else
		for (float& G : P.Gesture) G = 0.f;
		P.WeightShift = 0.f;
		const FString Dp = DebugPose.ToString();
		P.AimWorld = !DebugAim.IsNearlyZero() ? DebugAim : TargetAimPoint(TargetActor.Get());
		P.HeldTauS = 0.1f;
		if (Dp == TEXT("waist")) P.Waist = 1.f;
		else if (Dp == TEXT("blade")) { P.Blade = 1.f; P.Waist = 1.f; }
		else if (Dp == TEXT("aim")) P.GunAim = 1.f;
		else if (Dp == TEXT("low")) P.GunLow = 1.f;
		else if (Dp == TEXT("side")) P.GunSide = 1.f;
		else if (Dp == TEXT("slung")) P.GunSlung = 1.f;
		else if (Dp == TEXT("kneel_aim")) { P.Kneel = 1.f; P.GunAim = 1.f; }
		else if (Dp == TEXT("prone_aim")) { P.Prone = 1.f; P.GunAim = 1.f; }
		else if (Dp == TEXT("kneel")) P.Kneel = 1.f;
		else if (Dp == TEXT("prone")) P.Prone = 1.f;
		else if (Dp == TEXT("phone_up")) P.PhoneUp = 1.f;
		else if (Dp == TEXT("phone_ear")) P.PhoneEar = 1.f;
		else if (Dp == TEXT("camera")) P.CameraEye = 1.f;
		else if (Dp == TEXT("radio")) P.RadioMouth = 1.f;
		else if (Dp == TEXT("hold")) P.ItemHold = 1.f;
		else if (Dp == TEXT("surrender")) { P.Surrender = 1.f; P.HeldKind = 0; }
		else if (Dp == TEXT("kneel_hands")) { P.Surrender = 1.f; P.Kneel = 1.f; P.HeldKind = 0; }
		return;
	}
	const bool bProne = Stance == TEXT("prone"), bKneel = Stance == TEXT("kneel");
	const bool bDown = S == EBRThreatState::Down;
	if (!bDown)
	{
		P.Prone = bProne ? 1.f : 0.f;
		P.Kneel = bKneel ? 1.f : 0.f;
	}
	if ((S == EBRThreatState::Surrendered || S == EBRThreatState::Disarmed) && bKneelOnSurrender && !bProne)
	{
		P.Kneel = 1.f;
	}
	const FVector Aim = TargetAimPoint(TargetActor.Get());
	if (IsArmed())
	{
		// no idle gestures / weight shifts with a weapon to handle
		for (float& G : P.Gesture) G = 0.f;
		P.WeightShift = 0.f;
		const bool bLong = Weapon == TEXT("rifle") || Weapon == TEXT("sniper");
		const float DrawS = FMath::Max(0.05f, DrawTime());
		if (Weapon == TEXT("charge"))
		{
			P.HeldKind = Item.IsNone() ? 0 : BRHeld::Charge;
			P.ItemHold = Item.IsNone() ? 0.f : 1.f;
			P.Blade = S == EBRThreatState::Telegraph ? 0.4f : 0.f;
			return;
		}
		P.HeldTauS = FMath::Clamp(DrawS * 0.3f, 0.04f, 0.2f);
		const float Since = static_cast<float>(T - StateT0);
		switch (S)
		{
		case EBRThreatState::Concealed:
			if (SecurityEndT > T) P.Waist = 0.8f;                         // security check: the hand touches the gun
			if (bNervous) P.Waist = FMath::Max(P.Waist, 0.75f + 0.2f * FMath::Sin(static_cast<float>(T) * 4.f));   // grabs at it, nervous (training.md 6.4: a cue, not a threat)
			break;
		case EBRThreatState::LowReady:
			if (Carry == TEXT("slung")) P.GunSlung = 1.f;
			else if (bProne) { P.GunAim = 1.f; P.AimWorld = EyePos() + BRHostileLocal::YawDir(Brain.IsValid() ? Brain->GetFacingYaw() : 0.f) * 3000.0 - FVector(0, 0, 150); }
			else P.GunSide = 1.f;
			break;
		case EBRThreatState::Telegraph:
			P.Blade = bProne ? 0.f : 1.f;
			if (Carry == TEXT("concealed") || Carry == TEXT("holstered")) P.Waist = 1.f;
			else if (Carry == TEXT("slung")) P.GunSide = 1.f;                 // the rifle comes off the sling into the hands
			else if (bProne) { P.GunAim = 1.f; P.Settle = 1.f; P.AimWorld = Aim + FVector(0, 0, -200) * FMath::Clamp(1.f - Since / 2.f, 0.f, 1.f); }
			else P.GunSide = 1.f;
			break;
		case EBRThreatState::Drawing:
			// from the waistband: the hand stays on the gun for the first ~35 % of the draw, then the gun comes up on the target
			if ((Carry == TEXT("concealed") || Carry == TEXT("holstered")) && Since < 0.35f * DrawS) P.Waist = 1.f;
			else P.GunAim = 1.f;
			P.Blade = bProne ? 0.f : 0.35f;
			P.AimWorld = Aim;
			break;
		case EBRThreatState::Aiming:
		case EBRThreatState::Firing:
			P.GunAim = 1.f;
			P.Blade = bProne ? 0.f : 0.3f;
			P.AimWorld = Aim;
			if (Behaviour == TEXT("brandish") && !Aim.IsNearlyZero() && Human.IsValid())
			{
				// waving it around: the muzzle sweeps across the crowd and up, never settling on anyone
				const FVector To = Aim - Human->GetActorLocation();
				const FVector Side = FVector::CrossProduct(FVector::UpVector, To.GetSafeNormal2D());
				const float Ph = static_cast<float>(T) * 2.3f;
				P.AimWorld = Aim + Side * (To.Size2D() * 0.45 * FMath::Sin(Ph)) + FVector(0, 0, To.Size2D() * 0.18 * (1.f + FMath::Sin(Ph * 1.7f)));
				P.GunAim = 0.75f;
				P.GunSide = 0.25f;
			}
			break;
		case EBRThreatState::StandingDown:
			if (Mount == BRHeld::EMount::Hand)
			{
				P.GunSide = bLong ? 0.f : 1.f;
				P.GunLow = bLong ? 1.f : 0.f;
			}
			P.HeldTauS = 0.35f;
			break;
		default:
			break;
		}
		if (P.AimWorld.IsNearlyZero() && !Aim.IsNearlyZero()) P.AimWorld = Aim;
		if (FlinchUntil > T && P.GunAim > 0.f)
		{
			// hit: the gun comes off the target for the flinch
			P.GunLow = FMath::Max(P.GunLow, 0.65f * P.GunAim);
			P.GunAim *= 0.35f;
			P.HeldTauS = 0.06f;
		}
		return;
	}
	// civilians / the VIP: what they hold, while calm (a scared person drops the act: hands up / cover win)
	if (Kind == BRHeld::None)
	{
		if (ReachUntil > T)
		{
			P.Reach = 1.f;   // the hand goes into the jacket
		}
		return;
	}
	const UBRHumanBrainComponent* B = Brain.Get();
	const EBRHumanState Hs = B ? B->GetState() : EBRHumanState::Calm;
	const bool bCalm = Hs == EBRHumanState::Calm || Hs == EBRHumanState::Alert || Hs == EBRHumanState::Hurt;
	const float K = bCalm ? 1.f : 0.f;
	P.AimWorld = Aim.IsNearlyZero() ? FVector::ZeroVector : Aim + FVector(0, 0, 15);
	switch (Kind)
	{
	case BRHeld::Phone: P.PhoneUp = K; break;
	case BRHeld::Camera: P.CameraEye = K; break;
	case BRHeld::Radio:
	{
		// talks into it now and then
		const float Ph = FMath::Fmod(static_cast<float>(T) + 3.7f * static_cast<float>(GetTypeHash(Human.IsValid() ? Human->GetName() : FString()) % 7u), 11.f);
		P.RadioMouth = K * (Ph < 3.f ? 1.f : 0.f);
		P.ItemHold = K * (Ph < 3.f ? 0.f : 1.f);
		break;
	}
	default: P.ItemHold = K; break;
	}
	if (P.PhoneUp + P.CameraEye > 0.f)
	{
		for (float& G : P.Gesture) G = 0.f;
	}
}

void FBRHostileImpl::RollStanddown(float Prob, const TCHAR* Why)
{
	if (!Owner)
	{
		return;
	}
	const float R = Rng.FRand();
	const bool bOk = Prob > 0.f && R < Prob;
	if (BRHostileLocal::Logging())
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s standdown roll (%s): p %.2f r %.2f -> %s"), Human.IsValid() ? *Human->GetName() : TEXT("?"), Why, Prob, R, bOk ? TEXT("COMPLIES") : TEXT("no"));
	}
	if (bOk)
	{
		BeginStanddown(Why);
		// a suspect talked down drops it and kneels (STORY m2); a scripted surrender (Morrow) keeps standing until "down"
		if (Owner->GetRole() == EBRCampaignRole::Suspect && FCString::Strstr(Why, TEXT("command")))
		{
			bKneelOnSurrender = true;
		}
	}
}

void FBRHostileImpl::BeginStanddown(const TCHAR* Why)
{
	if (!Owner)
	{
		return;
	}
	const EBRThreatState S = Owner->GetThreatState();
	if (S == EBRThreatState::Down || S == EBRThreatState::Surrendered || S == EBRThreatState::StandingDown)
	{
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	const double T = Now();
	const float Dur = BRHostileLocal::Pick(Cf.StanddownS, Rng);
	NextT = T + Dur;
	DropT = T + Dur * Cf.DropAtFrac;
	AutoT = -1.0;
	FireNextT = -1.0;
	bMoving = false;
	Owner->SetThreatState(S == EBRThreatState::Disarmed ? EBRThreatState::Surrendered : EBRThreatState::StandingDown, Why);
	Say(TEXT("comply"), 0.8f);
}

void FBRHostileImpl::UpdateCues(double T)
{
	const FBRHostileCfg& Cf = BRHostileCfg();
	const EBRThreatState S = Owner->GetThreatState();
	UBRHumanBrainComponent* B = Brain.Get();
	const bool bAimedAt = B && B->IsAimedAt();
	bNervous = Behaviour != TEXT("attack") && bAimedAt && (S == EBRThreatState::Concealed || S == EBRThreatState::LowReady);
	if (Behaviour == TEXT("attack") && S == EBRThreatState::Concealed && T >= NextSecurityT)
	{
		// training.md 6.4 cue 1: the hand / elbow touches the waistband every 5-10 s
		SecurityEndT = T + Rng.FRandRange(0.5f, 0.9f);
		NextSecurityT = T + BRHostileLocal::Pick(Cf.SecurityCheckS, Rng);
	}
	// target glancing (cue 5): the head snaps to the target and away; 3+ glances in 10 s during the telegraph
	const bool bGlancer = (Behaviour == TEXT("attack") && (S == EBRThreatState::Concealed || S == EBRThreatState::LowReady)) || bNervous || S == EBRThreatState::Telegraph;
	if (bGlancer && T >= NextGlanceT)
	{
		const bool bTel = S == EBRThreatState::Telegraph;
		AActor* Tg = ResolveTarget();
		const bool bAtTarget = bTel || Rng.FRand() < 0.6f;
		if (bAtTarget && Tg)
		{
			GlanceAt = TargetAimPoint(Tg) + FVector(0, 0, 20);
		}
		else if (const APawn* P = UGameplayStatics::GetPlayerPawn(Owner, 0))
		{
			FVector Eye;
			FRotator R;
			P->GetActorEyesViewPoint(Eye, R);
			GlanceAt = Eye;   // the agent's gun / face
		}
		GlanceEndT = T + (bTel ? Rng.FRandRange(0.35f, 0.6f) : Rng.FRandRange(0.4f, 0.9f));
		NextGlanceT = T + (bTel ? Rng.FRandRange(0.7f, 1.2f) : BRHostileLocal::Pick(Cf.GlanceS, Rng) * (bNervous ? 0.5f : 1.f));
	}
}

void FBRHostileImpl::Tick(float Dt)
{
	using namespace BRHostileLocal;
	ABRHumanTarget* H = Human.Get();
	if (!Owner || !H)
	{
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	const double T = Now();
	if (!Brain.IsValid())
	{
		Brain = H->FindComponentByClass<UBRHumanBrainComponent>();
		if (UBRHumanBrainComponent* B = Brain.Get())
		{
			B->SetDriver(Owner, this);
		}
	}
	UpdatePending(T);
	EnsureItem();
	EBRThreatState S = Owner->GetThreatState();
	// down: the vitals / the body (WOUND / BODYPHYS keep priority over everything)
	if (S != EBRThreatState::Down)
	{
		const FBRVitals& V = H->Vitals;
		const UBRBodyPhysComponent* Bp = H->FindComponentByClass<UBRBodyPhysComponent>();
		const EBRBodyMode M = Bp ? Bp->GetMode() : EBRBodyMode::Animated;
		const bool bBodyDown = M == EBRBodyMode::Collapse || M == EBRBodyMode::Flaccid || M == EBRBodyMode::Down || M == EBRBodyMode::Settled ||
		                       M == EBRBodyMode::Kneel || M == EBRBodyMode::GiveWay;
		if (V.State == EBRConsciousness::Dead || V.State == EBRConsciousness::Unconscious || bBodyDown)
		{
			if (Mount == BRHeld::EMount::Hand && IsArmed())
			{
				DropItem(TEXT("down"));
			}
			Owner->SetThreatState(EBRThreatState::Down, V.State == EBRConsciousness::Dead ? TEXT("dead") : (V.State == EBRConsciousness::Unconscious ? TEXT("unconscious") : TEXT("down (body)")));
			bMoving = false;
			return;
		}
		// the strong arm hit out of use: the weapon falls (no surrender)
		if (IsArmed() && !V.bCanUseArmR && Mount == BRHeld::EMount::Hand && S != EBRThreatState::StandingDown && S != EBRThreatState::Surrendered)
		{
			DropItem(TEXT("strong arm out of use"));
			Owner->SetThreatState(EBRThreatState::Disarmed, TEXT("weapon arm hit"));
			NextT = T + 1.2;
			return;
		}
	}
	else
	{
		return;
	}
	// "lookAt": the speaker this person watches (resolved once it exists)
	if (!LookAtName.IsNone() && !LookAtActor.IsValid() && T >= NextLookResolveT)
	{
		NextLookResolveT = T + 1.0;
		if (const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(Owner))
		{
			LookAtActor = Cs->FindActor(LookAtName);
			if (LookAtActor.IsValid() && Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s looks at %s (%s)"), *H->GetName(), *LookAtActor->GetName(), *LookAtName.ToString());
		}
	}
	// scripted move stall detector: no 30 cm of progress for moveStallS while the move may run, or longer than
	// max(moveTimeoutMinS, moveTimeoutK x distance / speed) of active moving -> give up (IsMoving false)
	if (bMoving)
	{
		FVector G;
		float Spd = 0.f;
		const UBRBodyPhysComponent* Bp = H->FindComponentByClass<UBRBodyPhysComponent>();
		const bool bActive = BrainMoveGoal(G, Spd) && (!Bp || Bp->CanLocomote()) && !bHeld;
		const float D = static_cast<float>(FVector::Dist2D(H->GetActorLocation(), MoveGoal));
		if (!bActive)
		{
			MoveProgressT = T;   // paused (held, standing down, knocked over...): the clock does not run
		}
		else
		{
			MoveActiveS += FMath::Max(0.0, T - MoveLastT);
			if (MoveBestDist < 0.f || D < MoveBestDist - 30.f)
			{
				MoveBestDist = D;
				MoveProgressT = T;
			}
			const float Limit = FMath::Max(Cf.MoveTimeoutMinS, Cf.MoveTimeoutK * MoveStartDist / 100.f / FMath::Max(0.3f, MoveSpeedMs));
			if (T - MoveProgressT > Cf.MoveStallS)
			{
				GiveUpMove(*FString::Printf(TEXT("no progress for %.1f s"), T - MoveProgressT));
			}
			else if (MoveActiveS > Limit)
			{
				GiveUpMove(*FString::Printf(TEXT("timeout %.1f s"), Limit));
			}
		}
		MoveLastT = T;
	}
	if (!IsArmed() && !Prop.IsNone() && !TargetActor.IsValid() && TargetName != TEXT("player") && T >= NextGlanceT)
	{
		NextGlanceT = T + 1.0;   // a photographer / filming civilian: what it points the lens at ("target": "vip")
		ResolveTarget();
	}
	if (bHeld || !IsArmed())
	{
		UpdateMount();
		return;
	}
	UpdateCues(T);
	S = Owner->GetThreatState();
	UBRHumanBrainComponent* B = Brain.Get();
	switch (S)
	{
	case EBRThreatState::Concealed:
	case EBRThreatState::LowReady:
	{
		// being aimed at: a suspect may give up (per aimedEveryS); an attacker does not care
		const float AimP = StanddownAimP >= 0.f ? StanddownAimP : StanddownP * Cf.AimedFactor;
		if (B && B->IsAimedAt() && AimP > 0.f && Behaviour != TEXT("attack") && T >= NextAimRollT)
		{
			NextAimRollT = T + Cf.AimedEveryS;
			RollStanddown(AimP, TEXT("aimed at"));
			if (Owner->GetThreatState() == EBRThreatState::StandingDown) break;
		}
		if (Behaviour == TEXT("flee") && !bMoving && B && (B->IsAimedAt() || B->GetAffect().Fear > 0.5f) && Owner->GetOwner())
		{
			// run away from the agent (scripted move, ~30 m)
			if (const APawn* P = UGameplayStatics::GetPlayerPawn(Owner, 0))
			{
				const FVector Away = (H->GetActorLocation() - P->GetActorLocation()).GetSafeNormal2D();
				MoveGoal = H->GetActorLocation() + Away * 3000.0;
				MoveSpeedMs = 3.5f;
				bMoving = true;
				MoveStartT = T;
			}
		}
		if (AutoT >= 0.0 && T >= AutoT && T >= HesitateUntil)
		{
			AutoT = -1.0;
			if (Carry == TEXT("aimed"))
			{
				NextT = T + AimTime();
			}
			else
			{
				bThreatStarted = true;
				NextT = T + TelegraphTime();
				Owner->SetThreatState(EBRThreatState::Telegraph, TEXT("auto trigger"));
				Say(TEXT("hostile_shout"), 0.7f);
			}
		}
		break;
	}
	case EBRThreatState::Telegraph:
		if (NextT >= 0.0 && T >= NextT)
		{
			ResolveTarget();
			NextT = T + DrawTime();
			Owner->SetThreatState(EBRThreatState::Drawing, TEXT("telegraph done"));
		}
		break;
	case EBRThreatState::Drawing:
		if (T >= NextT)
		{
			NextT = T + AimTime();
			Owner->SetThreatState(EBRThreatState::Aiming, TEXT("weapon on target"));
		}
		break;
	case EBRThreatState::Aiming:
		if (NextT < 0.0 && AutoT >= 0.0 && T >= AutoT)
		{
			AutoT = -1.0;
			NextT = T + AimTime();   // "aimed" carry with an auto trigger
		}
		if (Weapon == TEXT("charge") || Behaviour == TEXT("brandish"))
		{
			break;   // presenting (carrying the charge / waving the gun around): never fires
		}
		if (NextT >= 0.0 && T >= NextT)
		{
			ResolveTarget();
			FireShot();
			const FVector2D Iv = FireInterval();
			FireNextT = T + Rng.FRandRange(static_cast<float>(Iv.X), static_cast<float>(Iv.Y));
			Owner->SetThreatState(EBRThreatState::Firing, TEXT("first shot"));
		}
		break;
	case EBRThreatState::Firing:
		if (T >= FireNextT)
		{
			AActor* Tg = ResolveTarget();
			const UBRHostileComponent* Th = UBRHostileComponent::Find(Tg);
			const UBRPlayerAgentComponent* Pa = Cast<APawn>(Tg) ? Tg->FindComponentByClass<UBRPlayerAgentComponent>() : nullptr;
			const bool bTargetDown = (Th && Th->IsDown()) || (Pa && Pa->IsDown());
			if (bTargetDown && Pa)
			{
				FireNextT = T + 1.0;   // the agent is down: no more rounds into a downed body (holds the aim)
			}
			else if (bTargetDown)
			{
				// the protectee / an agent went down: the next target is the agent who threatens them (the player)
				TargetActor = UGameplayStatics::GetPlayerPawn(Owner, 0);
				TargetName = TEXT("player");
				FireNextT = T + 0.8;
				if (Logging()) UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s target down: switches to the player"), *H->GetName());
			}
			else
			{
				FireShot();
				const FVector2D Iv = FireInterval();
				FireNextT = T + Rng.FRandRange(static_cast<float>(Iv.X), static_cast<float>(Iv.Y));
			}
		}
		break;
	case EBRThreatState::StandingDown:
		if (DropT >= 0.0 && T >= DropT)
		{
			DropT = -1.0;
			DropItem(TEXT("stand down"));
			if (B) B->ForceState(EBRHumanState::Surrender, 1.0e6f);   // the empty hands come up right away
		}
		if (T >= NextT)
		{
			if (Mount == BRHeld::EMount::Hand || Mount == BRHeld::EMount::Waist || Mount == BRHeld::EMount::Sling)
			{
				DropItem(TEXT("stand down (late)"));
			}
			Owner->SetThreatState(EBRThreatState::Surrendered, TEXT("weapon dropped, hands up"));
			if (B) B->ForceState(EBRHumanState::Surrender, 1.0e6f);
		}
		break;
	case EBRThreatState::Disarmed:
		if (NextT >= 0.0 && T >= NextT)
		{
			NextT = -1.0;
			if (B) B->ForceState(EBRHumanState::Surrender, 1.0e6f);   // empty hands up (the state stays Disarmed)
		}
		break;
	default:
		break;
	}
	UpdateMount();
}

void FBRHostileImpl::UpdateMount()
{
	using namespace BRHeld;
	const EBRThreatState S = Owner->GetThreatState();
	EMount Want = EMount::Hidden;
	const FName Item = Owner->GetHeld();
	if (Item.IsNone())
	{
		Want = EMount::Hidden;
	}
	else if (!IsArmed())
	{
		Want = (ReachUntil > Now() || bPropHidden) ? EMount::Hidden : EMount::Hand;
	}
	else
	{
		const bool bWaist = Carry == TEXT("concealed") || Carry == TEXT("holstered");
		const float Since = static_cast<float>(Now() - StateT0);
		switch (S)
		{
		case EBRThreatState::Concealed:
		case EBRThreatState::Telegraph:
			Want = Carry == TEXT("holstered") ? EMount::Waist : (Carry == TEXT("slung") ? (S == EBRThreatState::Telegraph ? EMount::Hand : EMount::Sling) : (bWaist ? EMount::Hidden : EMount::Hand));
			break;
		case EBRThreatState::LowReady:
			Want = Carry == TEXT("slung") ? EMount::Sling : EMount::Hand;
			break;
		case EBRThreatState::Drawing:
			Want = (bWaist && Since < 0.35f * FMath::Max(0.05f, DrawTime())) ? (Carry == TEXT("holstered") ? EMount::Waist : EMount::Hidden) : EMount::Hand;
			break;
		case EBRThreatState::Aiming:
		case EBRThreatState::Firing:
		case EBRThreatState::StandingDown:
			Want = EMount::Hand;
			break;
		default:
			Want = EMount::Hidden;
			break;
		}
	}
	if (!DebugPose.IsNone() && !Item.IsNone())
	{
		Want = DebugPose == TEXT("slung") ? EMount::Sling : ((DebugPose == TEXT("surrender") || DebugPose == TEXT("kneel_hands")) ? EMount::Hidden : EMount::Hand);
	}
	if (Want != Mount)
	{
		Mount = Want;
		DestroyItem();   // EnsureItem rebuilds / re-attaches it for the new mount next tick
		EnsureItem();
	}
}

// ─── hit flinch (MISSIONS-A m2 feedback): a round striking an attacker in the act delays the act ────────────────────
// A gunshot wound rarely stops a determined attacker at once (incapacitation follows the vitals: WOUND), but the impact
// startles and staggers: the hands come off target and the shot is delayed (hostile.json hitFlinchS + hitFlinchPerKJ;
// the brain's startle + the hit-reaction clip show it), and the next shot is less accurate (accuracy.hurtPenalty).
void FBRHostileImpl::OnWound(const FBRWoundEvent& Wv)
{
	if (!Owner || !IsArmed())
	{
		return;
	}
	const EBRThreatState S = Owner->GetThreatState();
	if (S != EBRThreatState::Telegraph && S != EBRThreatState::Drawing && S != EBRThreatState::Aiming && S != EBRThreatState::Firing)
	{
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	const double T = Now();
	const float D = BRHostileLocal::Pick(Cf.HitFlinchS, Rng) + Cf.HitFlinchPerKJ * Wv.DepositedJ / 1000.f;
	FlinchUntil = FMath::Max(FlinchUntil, T + D);
	if (NextT >= 0.0) NextT = FMath::Max(NextT, T) + D;
	if (FireNextT >= 0.0) FireNextT = FMath::Max(FireNextT, T) + D;
	if (BRHostileLocal::Logging())
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s hit while %s (%.0f J): flinch %.2f s (next step / shot delayed)"), Human.IsValid() ? *Human->GetName() : TEXT("?"),
		       BRHostileLocal::StateName(S), Wv.DepositedJ, D);
	}
}
