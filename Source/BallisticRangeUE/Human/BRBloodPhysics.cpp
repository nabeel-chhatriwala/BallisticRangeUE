// W4 BLOOD: pure blood physics (see BRBloodPhysics.h). Worker-thread safe except FConfig::Load (game thread).
#include "Human/BRBloodPhysics.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace BRBlood
{
// ─── config ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void FFluid::Finalize()
{
	// drag multiplier that makes the 4.6 mm reference drop fall at the measured 7.6 m/s instead of the rigid 11.7 m/s
	const float Re = RhoAir * LargeVtRef * LargeDRef / MuAir;
	const float Cd = DragCd(Re);
	LargeKRef = FMath::Max(1.f, 4.f * RhoBlood * Gravity * LargeDRef / (3.f * RhoAir * LargeVtRef * LargeVtRef * Cd));
}

const FSurface& FConfig::FindSurface(FName Name) const
{
	for (const FSurface& S : Surfaces)
	{
		if (S.Name == Name)
		{
			return S;
		}
	}
	static const FSurface Default;
	return Surfaces.Num() > 0 ? Surfaces[0] : Default;
}

namespace
{
float N(const TSharedPtr<FJsonObject>& O, const TCHAR* Path, float Def) { return static_cast<float>(BRData::Num(O, Path, Def)); }

void LoadPop(const TSharedPtr<FJsonObject>& Root, const TCHAR* Key, FPopulation& P)
{
	const TSharedPtr<FJsonObject> O = BRData::Obj(Root, FString(TEXT("spatter.")) + Key);
	P.Name = FName(Key);
	if (!O.IsValid())
	{
		return;
	}
	P.Count = FMath::RoundToInt(N(O, TEXT("count"), P.Count));
	P.StainDrops = FMath::RoundToInt(N(O, TEXT("stainDrops"), P.StainDrops));
	P.DMedMm = N(O, TEXT("dMedMm"), P.DMedMm);
	P.DSigma = N(O, TEXT("dSigma"), P.DSigma);
	P.DMinMm = N(O, TEXT("dMinMm"), P.DMinMm);
	P.DMaxMm = N(O, TEXT("dMaxMm"), P.DMaxMm);
	P.VPeak = N(O, TEXT("vPeakMs"), P.VPeak);
	P.VPeakSd = N(O, TEXT("vPeakSdMs"), P.VPeakSd);
	P.VPeakMaxK = N(O, TEXT("vPeakMaxK"), P.VPeakMaxK);
	P.VPow = N(O, TEXT("vPow"), P.VPow);
	P.VRefDMm = N(O, TEXT("vRefDMm"), P.VRefDMm);
	P.VSizeExp = N(O, TEXT("vSizeExp"), P.VSizeExp);
	P.VMin = N(O, TEXT("vMinMs"), P.VMin);
	P.ConeMinDeg = N(O, TEXT("coneMinDeg"), P.ConeMinDeg);
	P.ConeMaxDeg = N(O, TEXT("coneMaxDeg"), P.ConeMaxDeg);
	P.DelayMinS = N(O, TEXT("delayMinMs"), P.DelayMinS * 1000.f) * 0.001f;
	P.DelayMaxS = N(O, TEXT("delayMaxMs"), P.DelayMaxS * 1000.f) * 0.001f;
	P.bMist = BRData::Bool(O, TEXT("mist"), P.bMist);
}
}

void FConfig::Load(const TSharedPtr<FJsonObject>& Root)
{
	*this = FConfig();
	// population defaults (calibrated, see blood.json): back / tail / mist / forward / muzzle
	Back.Name = TEXT("back");
	Tail = Back;
	Tail.Name = TEXT("tail");
	Tail.Count = 60;
	Tail.StainDrops = 6;
	Tail.DMedMm = 0.5f;
	Tail.DSigma = 0.4f;
	Tail.DMinMm = 0.3f;
	Tail.DMaxMm = 1.2f;
	Tail.VPeak = 25.f;
	Tail.VPeakSd = 10.f;
	Tail.ConeMinDeg = 0.f;
	Tail.ConeMaxDeg = 12.f;
	Tail.DelayMinS = 0.0007f;
	Tail.DelayMaxS = 0.004f;
	Tail.VPow = 9.f;
	Mist = Back;
	Mist.Name = TEXT("mist");
	Mist.Count = 500;
	Mist.StainDrops = 0;
	Mist.DMedMm = 0.06f;
	Mist.DSigma = 0.35f;
	Mist.DMinMm = 0.02f;
	Mist.DMaxMm = 0.12f;
	Mist.VPow = 0.6f;
	Mist.VRefDMm = 10.f;
	Mist.VSizeExp = 0.f;
	Mist.VMin = 8.f;
	Mist.bMist = true;
	Forward = Back;
	Forward.Name = TEXT("forward");
	Forward.Count = 900;
	Forward.StainDrops = 48;
	Forward.DMedMm = 0.45f;
	Forward.DSigma = 0.6f;
	Forward.DMinMm = 0.1f;
	Forward.DMaxMm = 3.f;
	Forward.VPeak = 47.f;
	Forward.VPeakSd = 5.f;
	Forward.VPow = 3.f;
	Forward.VRefDMm = 0.35f;
	Forward.VSizeExp = 1.f;
	Forward.VMin = 1.f;
	Forward.ConeMinDeg = 0.f;
	Forward.ConeMaxDeg = 22.f;
	Muzzle = Mist;
	Muzzle.Name = TEXT("muzzle");
	Muzzle.Count = 200;
	Muzzle.VPeak = 120.f;
	Muzzle.VPeakSd = 60.f;
	Muzzle.VPeakMaxK = 2.75f;   // up to ~330 m/s (Schyma 2020)
	Muzzle.ConeMinDeg = 0.f;
	Muzzle.ConeMaxDeg = 25.f;

	if (Root.IsValid())
	{
		const TSharedPtr<FJsonObject> Fl = BRData::Obj(Root, TEXT("fluid"));
		if (Fl.IsValid())
		{
			Fluid.RhoBlood = N(Fl, TEXT("rhoBlood"), Fluid.RhoBlood);
			Fluid.MuBlood = N(Fl, TEXT("muBlood"), Fluid.MuBlood);
			Fluid.Sigma = N(Fl, TEXT("sigma"), Fluid.Sigma);
			Fluid.RhoAir = N(Fl, TEXT("rhoAir"), Fluid.RhoAir);
			Fluid.MuAir = N(Fl, TEXT("muAir"), Fluid.MuAir);
			Fluid.LargeD0 = N(Fl, TEXT("largeDrop.d0Mm"), Fluid.LargeD0 * 1000.f) * 0.001f;
			Fluid.LargeDRef = N(Fl, TEXT("largeDrop.refMm"), Fluid.LargeDRef * 1000.f) * 0.001f;
			Fluid.LargeVtRef = N(Fl, TEXT("largeDrop.refTerminalMs"), Fluid.LargeVtRef);
			Fluid.BreakupWeAir = N(Fl, TEXT("breakupWeAir"), Fluid.BreakupWeAir);
		}
		Cloud.DragK = N(Root, TEXT("cloud.dragK"), Cloud.DragK);
		Cloud.TimeS = N(Root, TEXT("cloud.timeS"), Cloud.TimeS);
		Cloud.RadiusM = N(Root, TEXT("cloud.radiusM"), Cloud.RadiusM);
		LoadPop(Root, TEXT("back"), Back);
		LoadPop(Root, TEXT("tail"), Tail);
		LoadPop(Root, TEXT("mist"), Mist);
		LoadPop(Root, TEXT("forward"), Forward);
		LoadPop(Root, TEXT("muzzle"), Muzzle);
		SpineK = N(Root, TEXT("stains.spineK"), SpineK);
		SpineMin = N(Root, TEXT("stains.spineMin"), SpineMin);
		SpineMax = N(Root, TEXT("stains.spineMax"), SpineMax);
		TailBelowDeg = N(Root, TEXT("stains.tailBelowDeg"), TailBelowDeg);
		Pool.SpreadTauS = N(Root, TEXT("pools.spreadTauMin"), Pool.SpreadTauS / 60.f) * 60.f;
		Pool.MaxThicknessK = N(Root, TEXT("pools.maxThicknessK"), Pool.MaxThicknessK);
		Pool.EvapMmPerH = N(Root, TEXT("pools.evapMmPerH"), Pool.EvapMmPerH);
		Pool.SolidsFraction = N(Root, TEXT("pools.solidsFraction"), Pool.SolidsFraction);
		Pool.ClotOnsetS = N(Root, TEXT("pools.clotOnsetMin"), Pool.ClotOnsetS / 60.f) * 60.f;
		Pool.SerumMinMl = N(Root, TEXT("pools.serumMinMl"), Pool.SerumMinMl);
		const TSharedPtr<FJsonObject> Ag = BRData::Obj(Root, TEXT("ageing"));
		if (Ag.IsValid())
		{
			Ageing.TempC = N(Ag, TEXT("tempC"), Ageing.TempC);
			Ageing.Kf37 = N(Ag, TEXT("kf37PerDay"), Ageing.Kf37);
			Ageing.KfM20 = N(Ag, TEXT("kfM20PerDay"), Ageing.KfM20);
			Ageing.Ks37 = N(Ag, TEXT("ks37PerDay"), Ageing.Ks37);
			Ageing.KsM20 = N(Ag, TEXT("ksM20PerDay"), Ageing.KsM20);
			Ageing.P37 = N(Ag, TEXT("p37"), Ageing.P37);
			Ageing.PM20 = N(Ag, TEXT("pM20"), Ageing.PM20);
			Ageing.Humidity = N(Ag, TEXT("humidity"), Ageing.Humidity);
		}
		const TSharedPtr<FJsonObject> Ar = BRData::Obj(Root, TEXT("bleeding.arterial"));
		if (Ar.IsValid())
		{
			Arterial.PulsePressure0 = N(Ar, TEXT("pulsePressureMmHg"), Arterial.PulsePressure0);
			Arterial.MAP0 = N(Ar, TEXT("map0MmHg"), Arterial.MAP0);
			Arterial.SystoleFrac = N(Ar, TEXT("systoleFrac"), Arterial.SystoleFrac);
			Arterial.VelocityCoeff = N(Ar, TEXT("velocityCoeff"), Arterial.VelocityCoeff);
			Arterial.JetDropK = N(Ar, TEXT("jetDropK"), Arterial.JetDropK);
			Arterial.DropMinMm = N(Ar, TEXT("dropMinMm"), Arterial.DropMinMm);
			Arterial.DropMaxMm = N(Ar, TEXT("dropMaxMm"), Arterial.DropMaxMm);
		}
		const TSharedPtr<FJsonObject> Ss = BRData::Obj(Root, TEXT("stains.surfaces"));
		if (Ss.IsValid())
		{
			for (const auto& KV : Ss->Values)
			{
				const TSharedPtr<FJsonObject> O = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
				if (!O.IsValid())
				{
					continue;
				}
				FSurface S;
				S.Name = FName(*KV.Key);
				S.bAbsorbent = BRData::Bool(O, TEXT("absorbent"), S.bAbsorbent);
				S.ContactAngleDeg = N(O, TEXT("contactAngleDeg"), S.ContactAngleDeg);
				S.SplashWe = N(O, TEXT("splashWe"), S.SplashWe);
				S.Roughness = N(O, TEXT("roughness"), S.Roughness);
				S.WickGain = N(O, TEXT("wickGain"), S.WickGain);
				S.WickTauS = N(O, TEXT("wickTauS"), S.WickTauS);
				S.AbsorbMlPerM2S = N(O, TEXT("absorbMlPerM2S"), S.AbsorbMlPerM2S);
				S.PoolHeightK = N(O, TEXT("poolHeightK"), S.PoolHeightK);
				Surfaces.Add(S);
			}
		}
	}
	if (Surfaces.Num() == 0)
	{
		FSurface S;
		S.Name = TEXT("concrete");
		Surfaces.Add(S);
	}
	Fluid.Finalize();
}

// ─── drops ──────────────────────────────────────────────────────────────────────────────────────────────────────────
float DragCd(float Re)
{
	Re = FMath::Max(Re, 1e-6f);
	if (Re < 0.1f)
	{
		return 24.f / Re;
	}
	const float R = FMath::Min(Re, 4000.f);
	return 0.28f + 6.f / FMath::Sqrt(R) + 21.f / R;
}

float LargeDropFactor(const FFluid& F, float DiamM)
{
	if (DiamM <= F.LargeD0 || F.LargeDRef <= F.LargeD0)
	{
		return 1.f;
	}
	const float T = FMath::Clamp(FMath::Loge(DiamM / F.LargeD0) / FMath::Loge(F.LargeDRef / F.LargeD0), 0.f, 1.5f);
	return FMath::Pow(F.LargeKRef, T);
}

float DragK(const FFluid& F, float DiamM, float SpeedMs)
{
	const float D = FMath::Max(DiamM, 1e-6f);
	const float Re = F.RhoAir * SpeedMs * D / F.MuAir;
	return 3.f * F.RhoAir * DragCd(Re) * LargeDropFactor(F, D) / (4.f * F.RhoBlood * D);
}

float TerminalVelocity(const FFluid& F, float DiamM)
{
	float Vt = 1.f;
	for (int32 I = 0; I < 60; ++I)
	{
		const float K = DragK(F, DiamM, Vt);   // g = k vt^2
		const float Next = FMath::Sqrt(F.Gravity / FMath::Max(K, 1e-9f));
		if (FMath::Abs(Next - Vt) < 1e-5f)
		{
			Vt = Next;
			break;
		}
		Vt = 0.5f * (Vt + Next);
	}
	return Vt;
}

float DropVolumeMl(float DiamM) { return static_cast<float>(UE_DOUBLE_PI / 6.0 * DiamM * DiamM * DiamM * 1e6); }
float DropDiamForVolume(float Ml) { return static_cast<float>(FMath::Pow(FMath::Max(Ml, 0.f) * 1e-6 * 6.0 / UE_DOUBLE_PI, 1.0 / 3.0)); }

int32 StepDrop(const FFluid& F, FDrop& D, float Dt, const FVector3f& WindMs, FDrop* OutSplit, bool* bOutSplit, int32 MaxSteps)
{
	if (bOutSplit)
	{
		*bOutSplit = false;
	}
	if (D.Delay > 0.f)
	{
		const float Use = FMath::Min(D.Delay, Dt);
		D.Delay -= Use;
		Dt -= Use;
		if (Dt <= 0.f)
		{
			return 0;
		}
	}
	const FVector3f G(0.f, 0.f, -F.Gravity);
	float Left = Dt;
	int32 Steps = 0;
	// W11 BLOOD: MaxSteps (W4: 48) bounds the work per drop per frame; with fewer steps the minimum step grows to Dt / MaxSteps
	// (semi-implicit: stable at any step, a little more damping for the finest drops in that frame)
	const float MinH = MaxSteps >= 48 ? 2.5e-4f : FMath::Max(2.5e-4f, Dt / static_cast<float>(FMath::Max(MaxSteps, 1)));   // 48 = W4 exactly
	while (Left > 1e-7f && Steps < FMath::Max(MaxSteps, 1))
	{
		const FVector3f Rel = D.V - WindMs;
		const float Sp = Rel.Size();
		float K = DragK(F, D.D, Sp);
		const bool bInCloud = D.Age < D.CloudT && FVector3f::DistSquared(D.P, D.Origin) < D.CloudR * D.CloudR;
		if (bInCloud)
		{
			K *= D.CloudK;
		}
		// adaptive: half the drag time scale 1 / (k |v|), clamped [0.25 ms, frame]
		const float H = FMath::Min(Left, FMath::Clamp(0.5f / FMath::Max(K * Sp, 1e-6f), MinH, FMath::Max(MinH, 1.f / 30.f)));
		// semi-implicit (backward Euler in v with the frozen |v_rel|): stable at any step, exact terminal velocity
		const float Den = 1.f + K * Sp * H;
		D.V = (D.V + G * H + WindMs * (K * Sp * H)) / Den;
		D.P += D.V * H;
		D.Age += H;
		Left -= H;
		++Steps;
		// aerodynamic breakup: a fast large drop splits (volume conserved: two drops of d / 2^(1/3))
		if (OutSplit && bOutSplit && !*bOutSplit && D.D > 0.2e-3f)
		{
			const float WeAir = F.RhoAir * Sp * Sp * D.D / F.Sigma;
			if (WeAir > F.BreakupWeAir)
			{
				D.D *= 0.7937f;
				D.VolumeMl *= 0.5f;
				*OutSplit = D;
				// the daughter leaves slightly off-axis (bag breakup ring)
				const FVector3f Dir = D.V.GetSafeNormal();
				const FVector3f Side = FVector3f::CrossProduct(Dir, FMath::Abs(Dir.Z) < 0.9f ? FVector3f(0, 0, 1) : FVector3f(1, 0, 0)).GetSafeNormal();
				OutSplit->V += Side * (0.08f * Sp);
				D.V -= Side * (0.08f * Sp);
				*bOutSplit = true;
			}
		}
	}
	return Steps;
}

FVector3f ConeDir(const FVector3f& Axis, float MinDeg, float MaxDeg, FRandomStream& Rng)
{
	const FVector3f A = Axis.GetSafeNormal();
	FVector3f U = FVector3f::CrossProduct(A, FVector3f(0, 0, 1));
	if (U.SizeSquared() < 1e-6f)
	{
		U = FVector3f::CrossProduct(A, FVector3f(0, 1, 0));
	}
	U.Normalize();
	const FVector3f W = FVector3f::CrossProduct(A, U);
	// uniform over the solid-angle band between the two cone angles
	const float C0 = FMath::Cos(FMath::DegreesToRadians(MinDeg)), C1 = FMath::Cos(FMath::DegreesToRadians(MaxDeg));
	const float C = FMath::Lerp(C0, C1, Rng.GetFraction());
	const float S = FMath::Sqrt(FMath::Max(0.f, 1.f - C * C));
	const float Ph = Rng.GetFraction() * 2.f * UE_PI;
	return A * C + (U * FMath::Cos(Ph) + W * FMath::Sin(Ph)) * S;
}

void SamplePopulation(const FPopulation& Pop, const FCloud& Cloud, FRandomStream& Rng, int32 Count, const FVector3f& OriginM, const FVector3f& Axis,
                      float SpeedScale, TArray<FDrop>& Out, uint8 PopIndex)
{
	Out.Reserve(Out.Num() + Count);
	for (int32 I = 0; I < Count; ++I)
	{
		FDrop D;
		// size: log-normal by count (report: mist 20-100 um, macro 0.3-1.5 mm, forward larger), clamped
		const float Z = FMath::Clamp(Rng.FRandRange(-1.f, 1.f) + Rng.FRandRange(-1.f, 1.f) + Rng.FRandRange(-1.f, 1.f), -3.f, 3.f) * 1.f;   // ~N(0,1)
		const float Dmm = FMath::Clamp(Pop.DMedMm * FMath::Exp(Pop.DSigma * Z), Pop.DMinMm, Pop.DMaxMm);
		D.D = Dmm * 1e-3f;
		// speed: the shot's peak (PIV 24 +- 8 / 47 +- 5 m/s) x U^p, capped for big drops (fast drops are the small ones)
		const float Zp = (Rng.FRandRange(-1.f, 1.f) + Rng.FRandRange(-1.f, 1.f) + Rng.FRandRange(-1.f, 1.f));
		const float Vpk = FMath::Clamp(Pop.VPeak + Pop.VPeakSd * Zp, 0.5f * Pop.VPeak, Pop.VPeakMaxK * Pop.VPeak) * SpeedScale;
		float V = FMath::Max(Pop.VMin, Vpk * FMath::Pow(Rng.GetFraction(), Pop.VPow));
		if (Pop.VSizeExp > 0.f && Dmm > Pop.VRefDMm)
		{
			V = FMath::Min(V, FMath::Max(Pop.VMin, Vpk * FMath::Pow(Pop.VRefDMm / Dmm, Pop.VSizeExp)));
		}
		D.V = ConeDir(Axis, Pop.ConeMinDeg, Pop.ConeMaxDeg, Rng) * V;
		D.P = D.Origin = OriginM;
		D.Delay = Pop.DelayMaxS > 0.f ? Rng.FRandRange(Pop.DelayMinS, Pop.DelayMaxS) : 0.f;
		D.CloudK = Cloud.DragK;
		D.CloudT = Cloud.TimeS;
		D.CloudR = Cloud.RadiusM;
		D.VolumeMl = DropVolumeMl(D.D);
		D.Pop = PopIndex;
		Out.Add(D);
	}
}

// ─── stains ─────────────────────────────────────────────────────────────────────────────────────────────────────────
float ImpactAngleDeg(const FVector3f& V, const FVector3f& N)
{
	const float Sp = V.Size();
	if (Sp < 1e-6f)
	{
		return 90.f;
	}
	return FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(FMath::Abs(FVector3f::DotProduct(V / Sp, N.GetSafeNormal())), 0.f, 1.f)));
}

FStain StainShape(const FConfig& C, const FSurface& S, float DiamM, const FVector3f& V, const FVector3f& N)
{
	FStain St;
	const FFluid& F = C.Fluid;
	const float Sp = FMath::Max(V.Size(), 0.05f);
	const FVector3f Nn = N.GetSafeNormal();
	St.ImpactAngleDeg = FMath::Max(ImpactAngleDeg(V, Nn), 2.f);
	// Comiskey 2016: gunshot stains use the impact speed magnitude (not the normal component) for We / Re
	St.We = F.RhoBlood * DiamM * Sp * Sp / F.Sigma;
	St.Re = F.RhoBlood * DiamM * Sp / F.MuBlood;
	const float Th = FMath::DegreesToRadians(S.ContactAngleDeg);
	St.Chi = FMath::Clamp(FMath::Sqrt((St.We + 12.f) / (3.f * (1.f - FMath::Cos(Th)) + 4.f * St.We / FMath::Sqrt(FMath::Max(St.Re, 1.f)))), 1.f, 8.f);
	St.VolumeMl = DropVolumeMl(DiamM);
	const FVector3f Tan = V - Nn * FVector3f::DotProduct(V, Nn);
	St.LongAxis = Tan.SizeSquared() > 1e-8f ? Tan.GetSafeNormal() : FVector3f::CrossProduct(Nn, FMath::Abs(Nn.Z) < 0.9f ? FVector3f(0, 0, 1) : FVector3f(1, 0, 0)).GetSafeNormal();
	const float Base = DiamM * St.Chi;   // width of the stain (BPA: width ~ spread drop diameter)
	const float SinA = FMath::Sin(FMath::DegreesToRadians(St.ImpactAngleDeg));
	if (S.bAbsorbent)
	{
		// fabrics / soil: final stain size independent of impact speed (PubMed 33307473; FSI 2023: plateau above 3.3 m/s);
		// a soft round-ish blob, mild elongation only, wicking growth gated by humidity (none at 30 % RH, strong at 70 %)
		const float Wick = FMath::Clamp((C.Ageing.Humidity - 0.3f) / 0.4f, 0.f, 1.f);
		const float Area0 = Base * Base;
		St.FinalScale = FMath::Sqrt(1.f + S.WickGain * Wick);
		St.WidthM = FMath::Sqrt(Area0) * 1.15f;
		St.LengthM = St.WidthM / FMath::Max(FMath::Lerp(1.f, SinA, 0.5f), 0.25f);
		St.bSoft = true;
	}
	else
	{
		St.WidthM = Base;
		St.LengthM = Base / FMath::Max(SinA, 0.1f);   // alpha = asin(W / L), unreliable below ~10 deg (Licopoli)
		const float Thr = S.SplashWe * FMath::Lerp(1.f, 0.55f, FMath::Clamp(S.Roughness, 0.f, 1.f));
		if (St.We > Thr)
		{
			// finger count estimate sqrt(We) / (4 sqrt 3) (Mehdizadeh, Chandra & Mostaghimi 2004), scaled and clamped
			St.Spines = FMath::Clamp(FMath::RoundToInt(C.SpineK * FMath::Sqrt(St.We) / 6.928f), static_cast<int32>(C.SpineMin), static_cast<int32>(C.SpineMax));
			St.Satellites = FMath::Clamp(FMath::RoundToInt((St.We / Thr - 1.f) * 3.f), 0, 12);
		}
		St.bTail = St.ImpactAngleDeg < C.TailBelowDeg;
	}
	const float AreaM2 = UE_PI * 0.25f * St.WidthM * St.LengthM * St.FinalScale * St.FinalScale;
	St.ThicknessM = AreaM2 > 0.f ? (St.VolumeMl * 1e-6f) / AreaM2 : 0.f;
	return St;
}

// ─── pools ──────────────────────────────────────────────────────────────────────────────────────────────────────────
float PuddleHeightM(const FFluid& F, float ContactAngleDeg)
{
	const float Lc = FMath::Sqrt(F.Sigma / (F.RhoBlood * F.Gravity));   // capillary length ~2.24 mm
	return 2.f * Lc * FMath::Sin(FMath::DegreesToRadians(ContactAngleDeg) * 0.5f);
}

float WetRadiusCm(const FPoolState& P, float FilmMm, float MaxFringeCm)
{
	const double Core = FMath::Sqrt(FMath::Max(P.AreaM2, 0.0) / UE_DOUBLE_PI) * 100.0;
	if (FilmMm <= 0.f || MaxFringeCm <= 0.f)
	{
		return static_cast<float>(Core);
	}
	// Use the footprint of all landings, including those already absorbed into the surface.
	const double AreaCm2 = P.AddedMl * 10.0 / FMath::Max(0.1f, FilmMm);
	const double Edge = FMath::Min(FMath::Sqrt(AreaCm2 / UE_DOUBLE_PI), static_cast<double>(MaxFringeCm));
	const double Growth = 1.0 - FMath::Exp(-P.AgeS / 1.25);
	return static_cast<float>(FMath::Lerp(Core, FMath::Max(Core, Edge), Growth));
}

void StepPool(const FConfig& C, const FSurface& S, FPoolState& P, double AddMl, double Dt)
{
	const FPoolModel& M = C.Pool;
	P.VolumeMl += AddMl;
	P.AddedMl += AddMl;
	P.AgeS += Dt;
	const double Heq = FMath::Max(1e-5, static_cast<double>(PuddleHeightM(C.Fluid, S.ContactAngleDeg)) * S.PoolHeightK);
	// soil / grass: infiltration over the wetted area (design rate; no published soil absorption of blood)
	if (S.AbsorbMlPerM2S > 0.f && P.VolumeMl > 0.0)
	{
		const double Abs = FMath::Min(P.VolumeMl, S.AbsorbMlPerM2S * FMath::Max(P.AreaM2, 1e-4) * Dt);
		P.VolumeMl -= Abs;
		P.AbsorbedMl += Abs;
	}
	// evaporation: Laan's constant flux while the area is pinned (water fraction only; solids stay)
	if (P.VolumeMl > 0.0)
	{
		const double Liquid = P.VolumeMl - (P.AddedMl - P.AbsorbedMl) * M.SolidsFraction;
		const double Ev = FMath::Clamp(M.EvapMmPerH * 1e-3 / 3600.0 * P.AreaM2 * 1e6 * Dt, 0.0, FMath::Max(0.0, Liquid));
		P.VolumeMl -= Ev;
		P.EvaporatedMl += Ev;
	}
	// spreading (Laan 2016): area grows toward V / h_eq over 15-30 min; never thicker than K x h_eq (impact spreading);
	// absorbed volume keeps the stain it made (the wetted area never shrinks before cracking at ~25 h)
	const double Vm3 = (P.VolumeMl + P.AbsorbedMl * 0.5) * 1e-6;
	const double Aeq = Vm3 / Heq;
	const double Amin = Vm3 / (Heq * FMath::Max(1.0f, M.MaxThicknessK));
	if (P.AreaM2 < Aeq)
	{
		P.AreaM2 += (Aeq - P.AreaM2) * (1.0 - FMath::Exp(-Dt / FMath::Max(1.0f, M.SpreadTauS)));
	}
	P.AreaM2 = FMath::Max(P.AreaM2, Amin);
}

float DryFraction(const FPoolModel& M, float ThicknessM, float AgeS)
{
	// time to dry ~ (1 - solids) x thickness / evaporation flux: microlitre dots in minutes, a 1.7 mm pool in ~8 h (Laan)
	const float Flux = FMath::Max(M.EvapMmPerH, 1e-3f) * 1e-3f / 3600.f;   // m/s of liquid height
	const float TDry = FMath::Max(1.f, (1.f - M.SolidsFraction) * ThicknessM / Flux);
	return FMath::Clamp(AgeS / TDry, 0.f, 1.f);
}

float HbO2Fraction(const FAgeing& A, float AgeS)
{
	const float T = FMath::Clamp((A.TempC + 20.f) / 57.f, -0.5f, 1.5f);   // -20 C .. 37 C
	const float Kf = FMath::Exp(FMath::Lerp(FMath::Loge(A.KfM20), FMath::Loge(A.Kf37), T)) / 86400.f;
	const float Ks = FMath::Exp(FMath::Lerp(FMath::Loge(A.KsM20), FMath::Loge(A.Ks37), T)) / 86400.f;
	const float P = FMath::Lerp(A.PM20, A.P37, T);
	const float Tt = FMath::Max(AgeS, 0.f);
	return P * FMath::Exp(-Kf * Tt) + (1.f - P) * FMath::Exp(-Ks * Tt);
}

// ─── arterial ───────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
// beat waveform: systolic peak + dicrotic wave (smooth, periodic); statistics sampled once
float BeatW(float Ph)
{
	const auto Bump = [](float X, float C, float W) { float D = X - C; D -= FMath::RoundToFloat(D); return FMath::Exp(-(D * D) / (W * W)); };
	return Bump(Ph, 0.15f, 0.09f) + 0.3f * Bump(Ph, 0.42f, 0.1f);
}
struct FBeatStats
{
	float Min = 1e9f, Max = -1e9f, Mean = 0.f;
	FBeatStats()
	{
		for (int32 I = 0; I < 256; ++I)
		{
			const float W = BeatW(I / 256.f);
			Min = FMath::Min(Min, W);
			Max = FMath::Max(Max, W);
			Mean += W / 256.f;
		}
	}
};
}

float ArterialPressure(const FArterial& A, float MAPmmHg, float Phase)
{
	static const FBeatStats St;
	// pulse pressure narrows as MAP falls (ATLS class II+: narrowing; class IV < 25 mmHg)
	const float Pp = A.PulsePressure0 * FMath::Clamp(MAPmmHg / FMath::Max(A.MAP0, 1.f), 0.25f, 1.3f);
	const float Ph = Phase - FMath::FloorToFloat(Phase);
	const float Wn = (BeatW(Ph) - St.Min) / FMath::Max(St.Max - St.Min, 1e-4f);   // 0 diastolic .. 1 systolic
	const float Mn = (St.Mean - St.Min) / FMath::Max(St.Max - St.Min, 1e-4f);
	return FMath::Max(0.f, MAPmmHg + Pp * (Wn - Mn));                                 // beat mean = MAP
}

float JetSpeed(const FArterial& A, const FFluid& F, float PmmHg)
{
	return A.VelocityCoeff * FMath::Sqrt(2.f * FMath::Max(PmmHg, 0.f) * 133.322f / F.RhoBlood);
}
}
