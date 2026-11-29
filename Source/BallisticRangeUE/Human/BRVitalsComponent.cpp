// W4 WOUND: physiology component (see BRVitalsComponent.h).
#include "Human/BRVitalsComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Human/BRHumanTarget.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRVitals, Log, All);

UBRVitalsComponent::UBRVitalsComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

ABRHumanTarget* UBRVitalsComponent::Target() const
{
	return Cast<ABRHumanTarget>(GetOwner());
}

void UBRVitalsComponent::BeginPlay()
{
	Super::BeginPlay();
	InitPhysiology();
}

void UBRVitalsComponent::InitPhysiology()
{
	const FBRWoundDataSet& D = BRWoundData::Get();
	const FBRPhysioDef& P = D.Phys;
	ABRHumanTarget* T = Target();
	const float Mass = T ? T->GetBodyMassKg() : 75.f;
	const bool bFemale = T ? T->IsFemale() : false;
	HeightCm = bFemale ? 165.f : 178.f;
	if (T)
	{
		if (const TSharedPtr<FJsonObject> V = T->GetVariantJson())
		{
			HeightCm = static_cast<float>(BRData::Num(V, TEXT("heightCm"), HeightCm));
		}
	}
	const float V0 = FBRPhysioState::BloodVolume0(P, HeightCm, Mass, bFemale);
	// Pulse standard patients: CO 5.6 / 4.9 L/min for 5,518 / 4,197 mL (the circulation turns over about once a minute)
	const float Co0 = (bFemale ? P.Co0Female : P.Co0Male) * V0 / (bFemale ? 4197.f : 5518.f);
	const float O2 = FMath::FRandRange(P.O2ReserveLoS, P.O2ReserveHiS);
	Phys.Init(P, V0, Co0, O2);
	bInit = true;
	bIncap = bDead = bCnsDown = bPsychDown = bStructuralDown = bCircFlag = bStandLost = bArmL = bArmR = false;
	CordLevel = NAME_None;
	CordRegion = 0;
	WakeAt = DeathAt = -1.0;
	Pending.Reset();
	History.Reset();
	if (T)
	{
		T->Vitals = FBRVitals();
		T->Vitals.BloodVolume0Ml = T->Vitals.BloodVolumeMl = V0;
		T->Vitals.CardiacOutputLMin = Co0;
		T->Vitals.MAPmmHg = P.Map0;
		T->Vitals.HeartRate = P.Hr0;
	}
	UE_LOG(LogBRVitals, Log, TEXT("BRHUMAN vitals %s: %.0f kg %.0f cm %s, blood %.0f mL (%s), CO %.2f L/min, O2 reserve %.1f s"),
	       T ? *T->GetName() : TEXT("?"), Mass, HeightCm, bFemale ? TEXT("F") : TEXT("M"), V0, P.bNadler ? TEXT("Nadler 1962") : TEXT("mL/kg"), Co0, O2);
}

void UBRVitalsComponent::UpdateLeakHeights()
{
	ABRHumanTarget* T = Target();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body || Phys.Leaks.Num() == 0)
	{
		return;
	}
	// heart level ~ between spine_04 and spine_05 (T7-T8)
	int32 Hb = Body->GetBoneIndex(TEXT("spine_04"));
	if (Hb == INDEX_NONE)
	{
		Hb = 0;
	}
	const double HeartZ = Body->GetBoneTransform(Hb).GetLocation().Z + 6.0;
	for (FBRLeakState& L : Phys.Leaks)
	{
		const int32 Bi = L.Bone.IsNone() ? INDEX_NONE : Body->GetBoneIndex(L.Bone);
		if (Bi != INDEX_NONE)
		{
			L.HeightCm = static_cast<float>(Body->GetBoneTransform(Bi).TransformPosition(L.BoneLocalPos).Z - HeartZ);
		}
	}
}

void UBRVitalsComponent::ApplyOutcome(const FBRWoundOutcome& O, int32 WoundId)
{
	if (!bInit)
	{
		InitPhysiology();
	}
	const FBRPhysioDef& P = BRWoundData::Get().Phys;
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	for (const FBRLeakSpec& L : O.Leaks)
	{
		FBRLeakSpec S = L;
		S.WoundId = WoundId;
		Phys.AddLeak(P, S);
	}
	Phys.Pump = FMath::Min(Phys.Pump, O.PumpFactor);
	bCircFlag |= O.bCirculatory;
	Phys.bBreathing |= O.bBreathing;
	bStandLost |= O.bStandLost;
	bArmL |= O.bArmL;
	bArmR |= O.bArmR;
	if (O.CordRegion > 0 && (CordRegion == 0 || O.CordRegion < CordRegion))
	{
		CordRegion = O.CordRegion;
		CordLevel = O.CordLevel;
	}
	if (O.bUnconscious)
	{
		bCnsDown = true;
		WakeAt = O.WakeAfterS > 0.f && !bDead ? Now + O.WakeAfterS : -1.0;
	}
	if (O.bInstantDeath)
	{
		Incapacitate(TEXT("cns"), true);
		Kill(TEXT("cns"));
	}
	else
	{
		if (O.bCnsInstant)
		{
			Incapacitate(TEXT("cns"), true);
		}
		if (O.bStructuralIncap)
		{
			Incapacitate(TEXT("structural"), true);
		}
		if (O.DeathDelayS >= 0.f)
		{
			const double At = Now + O.DeathDelayS;
			if (DeathAt < 0.0 || At < DeathAt)
			{
				DeathAt = At;
				DeathCause = O.bCnsInstant ? FName(TEXT("cns")) : FName(TEXT("wound"));
			}
		}
		if (O.bPsych)
		{
			Pending.Add({Now + O.PsychDelayS, TEXT("psych")});
		}
	}
	Publish();
}

void UBRVitalsComponent::Incapacitate(FName Cause, bool bInstant)
{
	if (bIncap)
	{
		return;
	}
	bIncap = true;
	bPsychDown = Cause == FName(TEXT("psych"));
	bStructuralDown = Cause == FName(TEXT("structural"));
	ABRHumanTarget* T = Target();
	if (T)
	{
		T->Vitals.TIncap = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		T->Vitals.IncapCause = Cause;
		Publish();
		T->PublishIncap(Cause, bInstant);
	}
}

void UBRVitalsComponent::Kill(FName Cause)
{
	if (bDead)
	{
		return;
	}
	if (!bIncap)
	{
		Incapacitate(Cause, true);
	}
	bDead = true;
	Phys.bArrest = true;
	if (Phys.TArrest < 0.f)
	{
		Phys.TArrest = Phys.T;
	}
	ABRHumanTarget* T = Target();
	if (T)
	{
		T->Vitals.TDeath = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		Publish();
		UE_LOG(LogBRVitals, Log, TEXT("BRHUMAN death cause %s %s"), *Cause.ToString(), *Describe(false));
		T->PublishDeath();
	}
}

void UBRVitalsComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!bInit)
	{
		InitPhysiology();
	}
	const FBRPhysioDef& P = BRWoundData::Get().Phys;
	UpdateLeakHeights();
	float Left = FMath::Min(DeltaTime, 0.25f);
	while (Left > 1e-5f)
	{
		const float Dt = FMath::Min(Left, 1.f / 30.f);
		Phys.Step(P, Dt);
		Left -= Dt;
	}
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	for (int32 I = Pending.Num() - 1; I >= 0; --I)
	{
		if (Now >= Pending[I].At)
		{
			const FName C = Pending[I].Cause;
			Pending.RemoveAt(I);
			Incapacitate(C, false);
		}
	}
	if (Phys.bUnconscious && !bIncap)
	{
		Incapacitate(bCircFlag ? FName(TEXT("circulatory")) : FName(TEXT("hypovolemia")), false);
	}
	if (WakeAt > 0.0 && Now >= WakeAt && !bDead && Phys.MAP > P.WakeMap && !Phys.bUnconscious)
	{
		bCnsDown = false;   // concussion: consciousness returns; the target stays incapacitated (down)
		WakeAt = -1.0;
	}
	if (!bDead && Phys.bArrest)
	{
		Kill(TEXT("arrest"));
	}
	if (!bDead && DeathAt > 0.0 && Now >= DeathAt)
	{
		Kill(DeathCause);
	}
	Publish();
	HistT += DeltaTime;
	if (HistT >= 1.f)
	{
		HistT = 0.f;
		History.Add(FVector4f(static_cast<float>(Now), Phys.V, Phys.MAP, Phys.ExtFlow));
		if (History.Num() > 1800)
		{
			History.RemoveAt(0, History.Num() - 1800);
		}
	}
}

void UBRVitalsComponent::Publish()
{
	ABRHumanTarget* T = Target();
	if (!T)
	{
		return;
	}
	const FBRPhysioDef& P = BRWoundData::Get().Phys;
	FBRVitals& V = T->Vitals;
	V.BloodVolumeMl = Phys.V;
	V.BloodVolume0Ml = Phys.V0;
	V.MAPmmHg = Phys.MAP;
	V.HeartRate = Phys.HR;
	V.CardiacOutputLMin = Phys.CO;
	V.ExternalBleedMlMin = Phys.ExtFlow;
	V.InternalBleedMlMin = Phys.IntFlow;
	// live leaks for BLOOD (one entry per opening share): an internal leak whose cavity drains partly out through the wound
	// (cavities.*.externalShare) gives an external entry (that share) + an internal one (the rest), so the external
	// FlowMlMin sum is exactly ExternalBleedMlMin (both come from the same FBRLeakState values of this step)
	V.Leaks.Reset();
	for (const FBRLeakState& L : Phys.Leaks)
	{
		const float Ext = L.ExtFlowMlMin;
		const float Int = FMath::Max(0.f, L.FlowMlMin - Ext);
		for (int32 K = 0; K < 2; ++K)
		{
			const float Q = K == 0 ? Ext : Int;
			if (Q <= 0.f || (K == 1 && L.Target == EBRBleedTarget::External))
			{
				continue;
			}
			FBRLeakFlow& F = V.Leaks.AddDefaulted_GetRef();
			F.WoundId = L.WoundId;
			F.BleedIndex = L.BleedIndex;
			F.Kind = L.Kind;
			F.bExternal = K == 0;
			F.FlowMlMin = Q;
			F.Bone = L.Bone;
			F.BoneLocalPos = L.BoneLocalPos;
		}
	}
	V.ShockClass = Phys.ShockClass();
	const bool bUncon = bDead || Phys.bUnconscious || bCnsDown;
	const float Sev = FMath::Max(FMath::Clamp((P.ImpairedMap - Phys.MAP) / 25.f, 0.f, 1.f), FMath::Clamp(Phys.Hyp / FMath::Max(1.f, Phys.O2Reserve), 0.f, 1.f));
	const bool bImpaired = V.ShockClass >= 3 || Phys.MAP < P.ImpairedMap || Phys.Hyp > 0.3f * Phys.O2Reserve;
	V.State = bDead ? EBRConsciousness::Dead : (bUncon ? EBRConsciousness::Unconscious : (bImpaired ? EBRConsciousness::Impaired : EBRConsciousness::Alert));
	const bool bCordLegs = CordRegion >= 2;
	const bool bCordArms = CordRegion == 2 || CordRegion == 1;
	V.bCanStand = !bDead && !bUncon && !bIncap && !bStandLost && !bCordLegs;
	V.bCanUseArmL = !bDead && !bUncon && !bArmL && !bCordArms;
	V.bCanUseArmR = !bDead && !bUncon && !bArmR && !bCordArms;
	V.Tone = bUncon ? 0.f : (bPsychDown ? 0.85f : (bImpaired ? 1.f - 0.3f * Sev : 1.f));
}

FString UBRVitalsComponent::Describe(bool bLeaks) const
{
	const ABRHumanTarget* T = Target();
	FString S = FString::Printf(TEXT("%s t=%.1f V %.0f/%.0f mL (loss %.1f %%, ext %.0f int %.0f mL) MAP %.1f HR %.0f CO %.2f CPP %.0f ext %.1f int %.1f mL/min class %d hyp %.1f/%.1f s %s%s%s cav[thL %.0f thR %.0f ab %.0f pel %.0f peri %.0f cran %.0f tis %.0f]"),
	                            T ? *T->GetName() : TEXT("?"), Phys.T, Phys.V, Phys.V0, Phys.LossFrac() * 100.f, Phys.LostExtMl, Phys.LostIntMl, Phys.MAP, Phys.HR, Phys.CO,
	                            Phys.CppMmHg, Phys.ExtFlow, Phys.IntFlow, Phys.ShockClass(), Phys.Hyp, Phys.O2Reserve, bDead ? TEXT("DEAD ") : TEXT(""),
	                            Phys.bUnconscious || bCnsDown ? TEXT("UNCONSCIOUS ") : TEXT(""), bIncap ? *FString::Printf(TEXT("incap %s"), T ? *T->Vitals.IncapCause.ToString() : TEXT("")) : TEXT(""),
	                            Phys.Cav[1], Phys.Cav[7], Phys.Cav[2], Phys.Cav[3], Phys.Cav[5], Phys.Cav[4], Phys.Cav[6]);
	if (T)
	{
		S += FString::Printf(TEXT(" stand %d armL %d armR %d tone %.2f cord %s"), T->Vitals.bCanStand ? 1 : 0, T->Vitals.bCanUseArmL ? 1 : 0, T->Vitals.bCanUseArmR ? 1 : 0,
		                     T->Vitals.Tone, *CordLevel.ToString());
	}
	if (bLeaks)
	{
		for (const FBRLeakState& L : Phys.Leaks)
		{
			S += FString::Printf(TEXT("\n   leak w%d %-24s %-9s -> %-11s area %6.1f mm2 open %.2f flow %7.1f mL/min (ext %.1f) h %.0f cm"), L.WoundId, *L.Vessel.ToString(),
			                     BRWoundData::KindName(L.Kind), BRWoundData::TargetName(L.Target), L.AreaMm2, L.C, L.FlowMlMin, L.ExtFlowMlMin, L.HeightCm);
		}
	}
	return S;
}
