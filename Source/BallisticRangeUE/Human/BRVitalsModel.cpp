// W4 WOUND: physiology model (see BRVitalsModel.h). Tuned with ~/.cache/ue_destruction/wave4/wound/proto/phys.py;
// acceptance in br.human.WoundTest phys.
#include "Human/BRVitalsModel.h"

namespace BRVitalsModelLocal
{
	int32 CavIndex(EBRBleedTarget T, uint8 Side)
	{
		if (T == EBRBleedTarget::Thorax && Side == 2)
		{
			return 7;
		}
		return static_cast<int32>(T);
	}
}

float FBRPhysioState::BloodVolume0(const FBRPhysioDef& P, float HeightCm, float MassKg, bool bFemale)
{
	if (!P.bNadler || HeightCm <= 50.f)
	{
		return MassKg * (bFemale ? P.MlPerKgFemale : P.MlPerKgMale);
	}
	const float H = HeightCm / 100.f;
	const float L = bFemale ? 0.3561f * H * H * H + 0.03308f * MassKg + 0.1833f : 0.3669f * H * H * H + 0.03219f * MassKg + 0.6041f;
	return L * 1000.f;
}

void FBRPhysioState::Init(const FBRPhysioDef& P, float InV0, float InCo0, float O2ReserveS)
{
	*this = FBRPhysioState();
	V0 = V = FMath::Max(500.f, InV0);
	Co0 = FMath::Max(0.5f, InCo0);
	Map0 = MapSet = MAP = CppMmHg = P.Map0;
	Hr0 = HR = P.Hr0;
	CO = Co0;
	O2Reserve = FMath::Max(1.f, O2ReserveS);
}

void FBRPhysioState::AddLeak(const FBRPhysioDef& P, const FBRLeakSpec& S)
{
	FBRLeakState L;
	static_cast<FBRLeakSpec&>(L) = S;
	L.C = 1.f;
	Leaks.Add(L);
}

int32 FBRPhysioState::ShockClass() const
{
	const float L = LossFrac();
	if (L < 0.02f && ExtFlow + IntFlow < 1.f)
	{
		return 0;
	}
	return L < 0.15f ? 1 : (L < 0.30f ? 2 : (L < 0.40f ? 3 : 4));
}

float FBRPhysioState::CavityMl() const
{
	float S = 0.f;
	for (int32 I = 1; I < 8; ++I)
	{
		S += Cav[I];
	}
	return S;
}

float FBRPhysioState::LeakFlow(const FBRPhysioDef& P, const FBRLeakState& L, float Map, float COratio) const
{
	if (L.Pressure == EBRLeakPressure::Fixed)
	{
		return L.FixedMlMin * L.C;
	}
	// hydrostatic column: an opening below the heart sees + rho g h (78 mmHg per m)
	const float Hydro = P.bHydrostatic ? P.BloodRho * 9.81f * (-L.HeightCm / 100.f) / BRVitalsConst::PaPerMmHg : 0.f;
	float Site = 0.f;
	switch (L.Pressure)
	{
	case EBRLeakPressure::Arterial: Site = Map + Hydro; break;
	case EBRLeakPressure::Organ:
	case EBRLeakPressure::Ventricle: Site = L.PresFrac * Map + Hydro; break;
	case EBRLeakPressure::Venous: Site = P.Cvp0 * FMath::Clamp(V / V0, 0.f, 1.f) + P.VeinHydroFrac * Hydro; break;
	case EBRLeakPressure::Pulmonary: Site = P.PulmonaryMmHg * COratio; break;
	case EBRLeakPressure::Capillary: Site = P.CapillaryFrac * Map + 0.5f * Hydro; break;
	default: break;
	}
	float Ext = 0.f;
	if (L.Target != EBRBleedTarget::External)
	{
		const FBRCavityDef& Cd = P.CavityOf(L.Target);
		const float Vc = Cav[BRVitalsModelLocal::CavIndex(L.Target, L.Side)];
		Ext = Cd.MaxMmHg * FMath::Square(FMath::Min(1.5f, Vc / Cd.CapacityMl));
	}
	const float Dp = FMath::Max(0.f, Site - Ext) * BRVitalsConst::PaPerMmHg;
	const float Q = P.Cd * L.AreaMm2 * 1e-6f * L.C * FMath::Sqrt(2.f * Dp / P.BloodRho) * 6e7f;
	return FMath::Min(Q, L.CapMlMin * FMath::Max(0.05f, COratio));
}

void FBRPhysioState::Step(const FBRPhysioDef& P, float Dt)
{
	T += Dt;
	const float Loss = LossFrac();
	const float Fill = FMath::Pow(FMath::Clamp(1.f - Loss / P.UnstressedLoss, 0.f, 1.f), P.FillExp);
	const FBRCavityDef& Peri = P.CavityOf(EBRBleedTarget::Pericardium);
	const float PPeri = Peri.MaxMmHg * FMath::Square(Cav[static_cast<int32>(EBRBleedTarget::Pericardium)] / Peri.CapacityMl);
	const float Tamp = FMath::Clamp(1.f - PPeri / FMath::Max(1.f, P.TamponadeMmHg), 0.f, 1.f);
	HR = bArrest ? 0.f : Hr0 * HRm;
	CO = Fill * Tamp * Pump * (Co0 / Hr0) * HR;
	const float Svr = (Map0 / Co0) * SVRm;
	const float COr = CO / Co0;

	// MAP with the arterial-side leaks in parallel: MAP = SVR (CO - sum Q(MAP))
	float Lo = 0.f, Hi = FMath::Max(1.f, CO * Svr);
	for (int32 It = 0; It < 32; ++It)
	{
		const float Mid = 0.5f * (Lo + Hi);
		float Qa = 0.f;
		for (const FBRLeakState& L : Leaks)
		{
			if (L.Pressure == EBRLeakPressure::Arterial || L.Pressure == EBRLeakPressure::Organ || L.Pressure == EBRLeakPressure::Ventricle)
			{
				Qa += LeakFlow(P, L, Mid, COr);
			}
		}
		if (Svr * FMath::Max(0.f, CO - Qa / 1000.f) > Mid)
		{
			Lo = Mid;
		}
		else
		{
			Hi = Mid;
		}
	}
	MAP = CO > 1e-4f ? 0.5f * (Lo + Hi) : 0.f;
	const FBRCavityDef& Cr = P.CavityOf(EBRBleedTarget::Cranial);
	ICP = Cr.MaxMmHg * FMath::Square(FMath::Min(1.5f, Cav[static_cast<int32>(EBRBleedTarget::Cranial)] / Cr.CapacityMl));
	CppMmHg = MAP - ICP;

	// baroreflex (Pulse nervous methodology): sympathetic fraction, saturation, last-ditch band, setpoint reset
	if (!bArrest)
	{
		float S = 1.f / (1.f + FMath::Pow(FMath::Max(MAP, 1.f) / MapSet, P.Nu));
		S = FMath::Min(S, P.Sat);
		float HrT = 1.f + P.KHR * (S - 0.5f);
		float SvT = 1.f + P.KSVR * (S - 0.5f);
		if (MAP < P.LdHi)
		{
			LdT = FMath::Min(1.f, LdT + Dt / P.LdRampS);
		}
		LdFail = MAP < P.LdLo ? FMath::Min(1.f, LdFail + Dt / P.LdCollapseS) : FMath::Max(0.f, LdFail - Dt / P.LdCollapseS);
		const float HrMax = FMath::Lerp(P.HrMaxMult, P.LdHrMax, LdT);
		const float SvMax = FMath::Lerp(P.SvrMaxMult, P.LdSvrMax, LdT);
		const float Eff = 1.f - LdFail;
		HrT = FMath::Clamp(HrT, P.HrMinMult, HrMax) * Eff + (1.f - Eff) * 0.4f;
		SvT = FMath::Clamp(SvT, 0.7f, SvMax) * Eff + (1.f - Eff) * 0.5f;
		HRm += (HrT - HRm) * FMath::Min(1.f, Dt / P.TauHrS);
		SVRm += (SvT - SVRm) * FMath::Min(1.f, Dt / P.TauSvrS);
		if (FMath::Abs(MAP - MapSet) > 0.05f * MapSet)
		{
			ActiveS += Dt;
			if (P.ResetAfterS > 0.f && ActiveS >= P.ResetAfterS)
			{
				MapSet += P.ResetFrac * (MAP - MapSet);
				ActiveS = 0.f;
			}
		}
		else
		{
			ActiveS = 0.f;
		}
	}

	// leaks: flow, haemostasis, where the blood goes
	float Tot = 0.f;
	ExtFlow = IntFlow = 0.f;
	const float LowP = FMath::Max(0.f, 1.f - MAP / FMath::Max(1.f, Map0));
	for (FBRLeakState& L : Leaks)
	{
		const float Q = LeakFlow(P, L, MAP, COr);
		L.FlowMlMin = Q;
		if (L.TauS > 0.f)
		{
			const float K = (1.f + P.LowPressureGain * LowP) / L.TauS;
			L.C = L.CMin + (L.C - L.CMin) * FMath::Exp(-K * Dt);
		}
		if (L.Target == EBRBleedTarget::External)
		{
			L.ExtFlowMlMin = Q;
			ExtFlow += Q;
		}
		else
		{
			const FBRCavityDef& Cd = P.CavityOf(L.Target);
			const float Share = Cd.ExternalShare;
			L.ExtFlowMlMin = Q * Share;
			ExtFlow += Q * Share;
			IntFlow += Q * (1.f - Share);
			Cav[BRVitalsModelLocal::CavIndex(L.Target, L.Side)] += Q * (1.f - Share) * Dt / 60.f;
		}
		Tot += Q;
	}
	const float DV = FMath::Min(V, Tot * Dt / 60.f);
	V -= DV;
	LostExtMl += ExtFlow * Dt / 60.f;
	LostIntMl += IntFlow * Dt / 60.f;
	// breathing: a haemothorax over ~1 L degrades oxygenation (Pulse: 1 mL/s 'should lead to full collapse'; report)
	const FBRCavityDef& Th = P.CavityOf(EBRBleedTarget::Thorax);
	if (Th.BreathingDegradeMl > 0.f && FMath::Max(Cav[1], Cav[7]) > Th.BreathingDegradeMl)
	{
		bBreathing = true;
	}

	// cerebral hypoperfusion clock (O2 reserve: FBI 1989 10-15 s, Rossen 1943 6 s, Newgard 5 s)
	const float Rate = FMath::Clamp((P.CppHi - CppMmHg) / FMath::Max(1.f, P.CppHi - P.CppLo), 0.f, 1.f) * (bBreathing ? P.BreathingRateMult : 1.f);
	if (Rate > 0.f || bArrest)
	{
		Hyp += (bArrest ? 1.f : Rate) * Dt;
	}
	else
	{
		Hyp = FMath::Max(0.f, Hyp - P.RecoverRate * Dt);
	}
	if (!bUnconscious && Hyp >= O2Reserve)
	{
		bUnconscious = true;
		TUnconscious = T;
	}
	// cardiac arrest: > 50 % lost (ACE3) or MAP below the point of no return for a while (Pulse)
	if (!bArrest)
	{
		if (V / V0 < P.FatalVolumeFrac)
		{
			bArrest = true;
		}
		else if (MAP < P.ArrestMap && T > 1.f)
		{
			ArrestHold += Dt;
			bArrest = ArrestHold >= P.ArrestHoldS;
		}
		else
		{
			ArrestHold = 0.f;
		}
		if (bArrest)
		{
			TArrest = T;
		}
	}
}

float FBRPhysioState::PredictIncap(const FBRPhysioDef& P, float V0Ml, float Co0, float O2ReserveS, const FBRWoundOutcome& O, float WindowS, FName& OutCause,
                                   float Dt)
{
	if (O.bInstantDeath || O.bCnsInstant)
	{
		OutCause = TEXT("cns");
		return 0.f;
	}
	if (O.bStructuralIncap)
	{
		OutCause = TEXT("structural");
		return 0.f;
	}
	float Best = O.bPsych ? O.PsychDelayS : TNumericLimits<float>::Max();
	OutCause = O.bPsych ? FName(TEXT("psych")) : NAME_None;
	FBRPhysioState S;
	S.Init(P, V0Ml, Co0, O2ReserveS);
	for (const FBRLeakSpec& L : O.Leaks)
	{
		S.AddLeak(P, L);
	}
	S.Pump = O.PumpFactor;
	S.bBreathing = O.bBreathing;
	const float End = FMath::Min(WindowS, Best);
	while (S.T < End)
	{
		S.Step(P, Dt);
		if (S.bUnconscious)
		{
			if (S.T < Best)
			{
				Best = S.T;
				OutCause = O.bCirculatory ? FName(TEXT("circulatory")) : FName(TEXT("hypovolemia"));
			}
			break;
		}
	}
	return Best <= WindowS ? Best : -1.f;
}
