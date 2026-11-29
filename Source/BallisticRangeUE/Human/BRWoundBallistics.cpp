// W4 WOUND: tissue integrator (see BRWoundBallistics.h). Calibration: br.human.WoundTest gel (cartridges.json anchors).
#include "Human/BRWoundBallistics.h"

namespace BRWoundBallisticsLocal
{
	float Smooth01(float E0, float E1, float X)
	{
		if (E1 <= E0)
		{
			return X >= E1 ? 1.f : 0.f;
		}
		const float T = FMath::Clamp((X - E0) / (E1 - E0), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}
	constexpr float StepCm = 0.2f;
}

void FBRBulletSim::Init(const FBRCartridgeDef& Cart, const FBRBoneParams& Bone, float SpeedMs, float MassKg, int32 ClothLayers, uint32 Seed,
                        float InE15Cm)
{
	*this = FBRBulletSim();
	C = &Cart;
	BoneP = Bone;
	Rng.Initialize(static_cast<int32>(Seed & 0x7fffffff));
	V = V0 = FMath::Max(0.f, SpeedMs);
	M = M0 = MassKg > 0.f ? MassKg : Cart.MassKg;
	D = Cart.DiameterM;
	Len = Cart.LengthM;
	E = E0 = 0.5f * M * V * V;
	Neck = Cart.NeckCm >= 900.f ? 1e6f : FMath::Max(Cart.NeckCm * 0.3f, Cart.NeckCm - ClothLayers * Cart.ClothNeckCm);
	FragRoll = Rng.FRand();
	E15Cm = InE15Cm;
	Profile.Reserve(256);
}

float FBRBulletSim::TearRadius(float TempR, float FailStrain)
{
	const float Eps = FMath::Max(0.01f, FailStrain);
	return TempR / FMath::Sqrt(FMath::Square(1.f + Eps) - 1.f);
}

const FBRProfileSample* FBRBulletSim::SampleAt(float S) const
{
	if (Profile.Num() == 0)
	{
		return nullptr;
	}
	int32 Lo = 0, Hi = Profile.Num() - 1;
	if (S <= Profile[0].S)
	{
		return &Profile[0];
	}
	if (S >= Profile[Hi].S)
	{
		return &Profile[Hi];
	}
	while (Hi - Lo > 1)
	{
		const int32 Mid = (Lo + Hi) / 2;
		(Profile[Mid].S <= S ? Lo : Hi) = Mid;
	}
	return (S - Profile[Lo].S) <= (Profile[Hi].S - S) ? &Profile[Lo] : &Profile[Hi];
}

void FBRBulletSim::Area(float& OutA, float& OutCd) const
{
	const float Th = FMath::DegreesToRadians(Yaw);
	const float LEff = Len * (bFragmented ? C->FragRetained : 1.f);
	const float ANose = PI * D * D * 0.25f;
	const float ASide = LEff * D;
	OutA = ANose * FMath::Abs(FMath::Cos(Th)) + ASide * FMath::Abs(FMath::Sin(Th));
	float Cd0 = C->CdNose;
	if (Yaw > 90.f)
	{
		Cd0 = C->CdBase;
	}
	else if (C->bExpand && D > C->DiameterM * 1.001f)
	{
		const float Ex = FMath::Clamp((D - C->DiameterM) / FMath::Max(1e-6f, C->DiameterM * (C->ExpRatio - 1.f)), 0.f, 1.f);
		Cd0 = FMath::Lerp(C->CdNose, C->ExpCd, Ex);
	}
	const float S2 = FMath::Square(FMath::Sin(Th));
	OutCd = Cd0 + (C->CdSide - Cd0) * S2;
}

void FBRBulletSim::Step(const FBRTissueDef& T, bool bBone, float H, float S, FBRPieceResult& R)
{
	const float Hcm = H * 100.f;
	if (T.bSoft && S >= 0.f)
	{
		SoftS += Hcm;
	}
	if (SoftS > Neck && Yaw < C->YawMaxDeg && C->YawRateDegCm > 0.f)
	{
		Yaw = FMath::Min(C->YawMaxDeg, Yaw + C->YawRateDegCm * Hcm);
	}
	bYawed |= Yaw > 45.f && Yaw < 170.f;
	if (C->bExpand && V > C->ExpVMin && D < C->DiameterM * C->ExpRatio && S >= 0.f)
	{
		D = FMath::Min(C->DiameterM * C->ExpRatio, D + C->DiameterM * (C->ExpRatio - 1.f) * Hcm / C->ExpLenCm);
	}
	if (C->bFrag && !bFragRolled && (Yaw >= C->FragYawDeg || (C->bExpand && D >= C->DiameterM * C->ExpRatio * 0.999f && Yaw >= C->FragYawDeg * 0.5f)))
	{
		bFragRolled = true;
		if (FragRoll < BRWoundBallisticsLocal::Smooth01(C->FragVLo, C->FragVHi, V0))
		{
			bFragmented = true;
			FragE = E * (1.f - C->FragRetained);
			E *= C->FragRetained;
			M *= C->FragRetained;
			FragLeft = C->FragDepthCm;
			FragZoneLen = C->FragDepthCm;
			FragS0 = S;
		}
	}
	float A = 0.f, Cd = 0.f;
	Area(A, Cd);
	if (EntryDiamMm <= 0.f && S >= 0.f)
	{
		EntryDiamMm = FMath::Sqrt(4.f * A / PI) * 1000.f;
	}
	const float Q = 0.5f * T.Rho * Cd * V * V;
	const float F = (Q + T.R) * A;
	const float DE = FMath::Min(F * H, E);
	float FDE = 0.f;
	if (FragLeft > 0.f)
	{
		const float K = FMath::Min(1.f, Hcm / FragLeft);
		FDE = FragE * K;
		FragE -= FDE;
		FragLeft -= Hcm;
		if (FragLeft <= 0.f)
		{
			FDE += FragE;
			FragE = 0.f;
		}
	}
	E -= DE;
	V = M > 0.f ? FMath::Sqrt(FMath::Max(0.f, 2.f * E / M)) : 0.f;
	const float Tot = DE + FDE;
	R.DepositedJ += Tot;
	if (bBone)
	{
		BoneEnergyJ += Tot;
	}
	const float Ftot = Tot / FMath::Max(1e-6f, H);
	R.MaxForceN = FMath::Max(R.MaxForceN, Ftot);
	if (S >= 0.f)
	{
		if (Ftot > PeakForceN)
		{
			PeakForceN = Ftot;
			PeakForceS = S;
		}
		if (S < E15Cm)
		{
			E15J += Tot;
		}
	}
	// cavities: temporary cavity volume ~ deposited energy (r_tc = sqrt(dE/dx / (pi ec))), handgun cavities <= 10 calibres
	float TempR = FMath::Sqrt((Ftot / 100.f) / (PI * T.Ec));
	TempR = FMath::Min(TempR, C->TcMaxCal * C->DiameterM * 50.f);
	const float CrushR = FMath::Sqrt(A / PI) * 100.f;
	float ZoneR = 0.f;
	if (bFragmented && C->FragZoneCm > 0.f && S >= FragS0)
	{
		const float U = (S - FragS0) / FMath::Max(0.1f, FragZoneLen);
		ZoneR = C->FragZoneCm * (U < 0.5f ? U * 2.f : (U < 1.f ? 1.f : FMath::Max(0.f, 1.f - (U - 1.f) * 2.f)));
	}
	if (!bBone && S < BoneFragEnd && BoneFragR > 0.f)
	{
		const float U = 1.f - (BoneFragEnd - S) / FMath::Max(0.1f, BoneP.SecFragLenCm);
		ZoneR = FMath::Max(ZoneR, BoneFragR * (1.f - FMath::Clamp(U, 0.f, 1.f)));
	}
	const float Crush = FMath::Max(CrushR, ZoneR);
	const float Perm = bBone ? CrushR : FMath::Max(Crush, TearRadius(TempR, T.FailStrain));
	R.PermR = FMath::Max(R.PermR, Perm);
	R.TempR = FMath::Max(R.TempR, TempR);
	R.DamagedVolCm3 += PI * Perm * Perm * Hcm;
	if (S >= 0.f)
	{
		MaxPermR = FMath::Max(MaxPermR, Perm);
		if (TempR > MaxTempR)
		{
			MaxTempR = TempR;
			MaxTempS = S;
		}
	}
	FBRProfileSample& P = Profile.AddDefaulted_GetRef();
	P.S = S;
	P.ForceN = Ftot;
	P.SpeedMs = V;
	P.YawDeg = Yaw;
	P.CrushR = Crush;
	P.TempR = TempR;
	if (V < 5.f || E <= 0.f)
	{
		bStopped = true;
		E = 0.f;
		V = 0.f;
	}
}

int32 FBRBulletSim::Run(const TArray<FBRChannelPiece>& Pieces, int32 First, float FromS, TArray<FBRPieceResult>& PieceOut)
{
	if (PieceOut.Num() < Pieces.Num())
	{
		PieceOut.SetNum(Pieces.Num());
	}
	for (int32 I = FMath::Max(0, First); I < Pieces.Num(); ++I)
	{
		const FBRChannelPiece& Pc = Pieces[I];
		const float S0 = FMath::Max(Pc.S0, FromS);
		const float L = Pc.S1 - S0;
		if (L <= 1e-4f || !Pc.Tissue)
		{
			continue;
		}
		FBRPieceResult& R = PieceOut[I];
		const bool bBone = Pc.Tissue->bBone;
		if (!R.bReached)
		{
			R.bReached = true;
			R.SpeedIn = V;
		}
		if (bBone && CurBonePrim != Pc.Prim)
		{
			// bone strike: energy loss through the integral; a destabilised non-expanding bullet starts to yaw; bone strike
			// can break a frangible bullet at a lower speed (design)
			bBoneStrike = true;
			CurBonePrim = Pc.Prim;
			BoneEnergyJ = 0.f;
			if (BoneP.bYawOnStrike && !C->bExpand)
			{
				Neck = FMath::Min(Neck, SoftS);
			}
			if (C->bFrag && !bFragRolled && FragRoll < BRWoundBallisticsLocal::Smooth01(C->FragVLo * 0.85f, C->FragVHi * 0.85f, V))
			{
				bFragRolled = true;
				bFragmented = true;
				FragE = E * (1.f - C->FragRetained);
				E *= C->FragRetained;
				M *= C->FragRetained;
				FragLeft = C->FragDepthCm;
				FragZoneLen = C->FragDepthCm;
				FragS0 = S0;
			}
		}
		const int32 N = FMath::Max(1, FMath::CeilToInt(L / BRWoundBallisticsLocal::StepCm));
		const float Hcm = L / N;
		for (int32 K = 0; K < N; ++K)
		{
			const float S = S0 + (K + 0.5f) * Hcm;
			Step(*Pc.Tissue, bBone, Hcm / 100.f, S, R);
			LastS = S0 + (K + 1) * Hcm;
			if (bStopped)
			{
				StopS = LastS;
				return I;
			}
		}
		const bool bNextBone = Pieces.IsValidIndex(I + 1) && Pieces[I + 1].Tissue && Pieces[I + 1].Tissue->bBone && Pieces[I + 1].Prim == Pc.Prim;
		if (bBone && !bNextBone)
		{
			// leaving the bone: secondary bone fragments (Utah WebPath; JMVH) + a deflection request
			BoneFragR = FMath::Min(BoneP.SecFragMaxCm, BoneP.SecFragCmPerSqrtJ * FMath::Sqrt(FMath::Max(0.f, BoneEnergyJ)));
			BoneFragEnd = Pc.S1 + BoneP.SecFragLenCm;
			CurBonePrim = INDEX_NONE;
			const float Sigma = BoneP.DeflectDeg * BoneP.DeflectRefMs / FMath::Max(50.f, V);
			const float U1 = FMath::Max(1e-6f, Rng.FRand());
			const float U2 = Rng.FRand();
			const float Gauss = FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * PI * U2);
			const float Ang = FMath::Min(BoneP.DeflectMaxDeg, FMath::Abs(Sigma * Gauss));
			if (Ang > 1.5f && Deflections < 2 && Pieces.IsValidIndex(I + 1))
			{
				bDeflectPending = true;
				DeflectS = Pc.S1;
				DeflectDeg = Ang;
				DeflectRollDeg = Rng.FRandRange(0.f, 360.f);
				++Deflections;
				return I + 1;
			}
		}
	}
	return Pieces.Num();
}
