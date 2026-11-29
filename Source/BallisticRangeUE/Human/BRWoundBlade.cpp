// BRWoundBlade.cpp — W7 SLICE: the incised / stab wound of a blade through WOUND's anatomy (replaces LEAD's stub).
//
// Model (all numbers in Config/BRData/Human/slice.json with their sources, "(design)" where the literature has no number):
//  * The blade makes a SHEET: the edge segment (lateral extent) x the depth it reaches along its travel (slash: the motion
//    direction; thrust: the blade axis). The sheet is sampled by parallel rays along the travel direction; each ray is built
//    exactly like a bullet channel (skin, fat, anatomy primitives, muscle fill) through UBRWoundComponent::BuildLeg.
//  * Energy budget: cutting the sheet costs  sum_rays w * int (R_fracture(tissue) + P_wedge(tissue) * t(D - z)) dz,
//    divided by the edge efficiency (alignment^1.5 x sharpness). R_fracture is the cutting toughness of the tissue in J per
//    cm2 of cut surface (1 kJ/m2 = 0.1 J/cm2), t = the blade's thickness wedge (2 z tan(edge angle / 2), capped by the
//    spine thickness). Depth D is where the cumulative cost equals the energy the swing can still deliver: bone (cortical
//    ~15 J/cm2: crushing notch, sigma_c x notch width) therefore stops a weak cut in the femur / spine / skull / ribs by
//    itself, and a strong one goes through (no per-bone hard-coded rule).
//  * Everything the sheet crossed becomes the same records a bullet leaves: channel segments, bleeds (vessels transected or
//    partially cut, organ incisions, capillary ooze of the cut surface), cord / brain / structural flags; UBRWoundComponent::
//    Apply() hands them to the vitals (leak model, incapacitation clocks).
// Sources: Shergold & Fleck 2005 (Proc R Soc A 461: deep penetration / cutting of skin, friction vs fracture shares);
// Comley & Fleck 2010 (J Biomech 43: toughness of adipose tissue ~ 1-3 kJ/m2); Purslow 1991 / Pereira 1990 (muscle and skin
// cutting toughness 1-4 kJ/m2, skin higher in tearing); Knight 1975 (Forensic Sci 6: energy to stab through skin / cartilage /
// rib, a few J); O'Callaghan 1999 (J Biomech: knife stab forces through skin / ribs); Nyman 2006; Yang 2006 (cortical bone
// cutting, wedge crush); Dempster / Yamada bone strength; the katana: ~ 1 kg effective mass x 20-30 m/s tip speeds (Sugimoto).
#include "Human/BRWoundComponent.h"

#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRSlice.h"
#include "Human/BRVitalsComponent.h"
#include "Melee/BRMeleeTypes.h"
#include "ReferenceSkeleton.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRSliceWound, Log, All);

namespace BRWoundCompLocal
{
	int32 CordOrder(FName Level);
	int32 CordRegionOf(FName Level);
}

bool UBRWoundComponent::ComputeBladeWound(const FBRBladeCut& Cut, FName HitBone, FBRWoundResult& Out)
{
	Out = FBRWoundResult();
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body || !Body->GetSkinnedAsset() || Cut.EnergyJ <= 0.f)
	{
		return false;
	}
	const double TStart = FPlatformTime::Seconds();
	const FBRWoundDataSet& D = BRWoundData::Get();
	const FBRPhysioDef& P = D.Phys;
	const BRSlice::FCfg& C = BRSlice::Cfg();
	EnsureAnatomy();
	if (!bHullFitted)
	{
		FitToHull();
	}
	Anatomy.UpdatePose(Body);

	// ── geometry of the sheet ──
	const bool bThrust = Cut.bThrust;
	FVector Axis = (bThrust ? Cut.EdgeDir : Cut.MotionDir).GetSafeNormal();
	if (Axis.IsNearlyZero())
	{
		return false;
	}
	FVector Lat;
	float L0 = 0.f, L1 = 0.f;
	if (bThrust)
	{
		Lat = FVector::CrossProduct(Axis, FVector::UpVector);
		if (Lat.SizeSquared() < 0.05)
		{
			Lat = FVector::CrossProduct(Axis, FVector::RightVector);
		}
		Lat = Lat.GetSafeNormal();
		L0 = -0.5f * C.StabWidthCm;
		L1 = 0.5f * C.StabWidthCm;
	}
	else
	{
		Lat = Cut.EdgeDir - Axis * FVector::DotProduct(Cut.EdgeDir, Axis);
		Lat = Lat.GetSafeNormal();
		if (Lat.IsNearlyZero())
		{
			return false;
		}
		L0 = static_cast<float>(FVector::DotProduct(Cut.EdgeStartCm - Cut.PointCm, Lat));
		L1 = static_cast<float>(FVector::DotProduct(Cut.EdgeEndCm - Cut.PointCm, Lat));
		if (L0 > L1)
		{
			Swap(L0, L1);
		}
		L0 = FMath::Min(L0, -0.5f);
		L1 = FMath::Max(L1, 0.5f);
	}
	const FVector Normal = FVector::CrossProduct(Lat, Axis).GetSafeNormal();
	const FName BodyBone = T->BodyBoneFor(HitBone);
	const FName SegIn = SegmentOf(BodyBone);
	auto AreaOf = [&D](FName Seg)
	{
		const FName* A = D.Anatomy.SegmentAreas.Find(Seg);
		return A ? *A : FName(TEXT("torso"));
	};
	auto FatOf = [&](FName Seg)
	{
		const float* F = D.Anatomy.FatCm.Find(AreaOf(Seg));
		return (F ? *F : 1.f) * FMath::Clamp(Bmi / FMath::Max(1.f, D.Anatomy.FatRefBmi), 0.5f, 2.5f);
	};

	// ── rays ──
	struct FRay
	{
		float S = 0.f, W = 0.f;
		float Z0 = 0.f, Z1 = 0.f;            // body entry / exit depth (from the contact plane)
		FVector O = FVector::ZeroVector;     // ray origin (world)
		float Off = 0.f;
		TArray<FBRChannelPiece> Pc;
	};
	const float Span = L1 - L0;
	const int32 NRay = FMath::Clamp(FMath::CeilToInt(Span / FMath::Max(0.3f, C.RaySpacingCm)), 1, FMath::Max(1, C.MaxRays));
	const float Wd = Span / NRay;
	TArray<FRay> Rays;
	Rays.Reserve(NRay);
	auto Probe = [&](float S, float Off, float& OutLen, FName& OutBone) -> bool
	{
		FVector N;
		const FVector Q = Cut.PointCm + Lat * S + Axis * Off;
		OutLen = HullExit(Q, Axis, 150.f, OutBone, N);
		return OutLen > 0.05f;
	};
	float OffHint = -100.f;
	for (int32 I = 0; I < NRay; ++I)
	{
		FRay R;
		R.S = L0 + (I + 0.5f) * Wd;
		R.W = Wd;
		float Len = 0.f, Off = 0.f;
		FName ExB;
		bool bFound = false;
		const float Start = OffHint > -99.f ? OffHint - 1.5f : -6.f;
		for (Off = Start; Off <= 8.f; Off += 1.5f)
		{
			if (Probe(R.S, Off, Len, ExB))
			{
				bFound = true;
				break;
			}
		}
		if (!bFound && OffHint > -99.f && Start > -6.f)
		{
			for (Off = -6.f; Off < Start; Off += 1.5f)
			{
				if (Probe(R.S, Off, Len, ExB))
				{
					bFound = true;
					break;
				}
			}
		}
		if (!bFound)
		{
			continue;
		}
		float L2 = 0.f;
		FName B2;
		if (Probe(R.S, Off - 0.75f, L2, B2))
		{
			Off -= 0.75f;
			Len = L2;
			ExB = B2;
		}
		OffHint = Off;
		R.Off = Off;
		R.Z0 = Off;
		R.Z1 = Off + Len;
		R.O = Cut.PointCm + Lat * R.S + Axis * Off;
		const FName SegOut = SegmentOf(ExB.IsNone() ? BodyBone : ExB);
		BuildLeg(R.O, Axis, Off, Len, true, true, SegIn, SegOut, FatOf(SegIn), FatOf(SegOut), R.Pc);
		Rays.Add(MoveTemp(R));
	}
	if (Rays.Num() == 0)
	{
		UE_LOG(LogBRSliceWound, Log, TEXT("BRSLICE wound %s: the sheet touches no body (point %s axis %s)"), *T->GetName(), *Cut.PointCm.ToString(), *Axis.ToString());
		return false;
	}
	// lateral completeness: no body just outside the sheet's lateral ends
	bool bLateralComplete = true;
	for (int32 K = 0; K < 2; ++K)
	{
		const float S = K == 0 ? L0 - C.LateralMarginCm : L1 + C.LateralMarginCm;
		float Len = 0.f;
		FName B2;
		const float Ref = Rays[K == 0 ? 0 : Rays.Num() - 1].Off;
		for (float Off = Ref - 1.5f; Off <= Ref + 3.f; Off += 1.5f)
		{
			if (Probe(S, Off, Len, B2) && Len > 1.0f)
			{
				bLateralComplete = false;
				break;
			}
		}
	}

	// ── energy budget ──
	const float Align = FMath::Clamp(Cut.EdgeAlignment, 0.f, 1.f);
	const float Sharp = FMath::Clamp(Cut.EdgeSharpness, 0.f, 1.f);
	const float Eff = FMath::Max(0.05f, FMath::Pow(FMath::Max(Align, 0.05f), 1.5f) * FMath::Lerp(0.45f, 1.f, Sharp));
	const float Mult = C.FrictionFactor / Eff * (bThrust ? C.StabFactor : 1.f);
	const float EAvail = Cut.EnergyJ;
	const float KasaneCm = FMath::Max(0.1f, Cut.BladeThicknessMm * 0.1f);
	const float TanHalf = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(Cut.EdgeAngleDeg, 5.f, 60.f) * 0.5f));
	auto Wedge = [&](float Dz) { return FMath::Min(KasaneCm, 2.f * FMath::Max(0.f, Dz) * TanHalf); };
	const float Dz = 0.25f;
	const int32 NStep = FMath::Clamp(FMath::CeilToInt(C.MaxDepthCm / Dz), 8, 600);
	struct FStepRay
	{
		TArray<float> F, Pw;       // fracture J/cm2, wedge MPa at the step (0 outside the body)
		TArray<int32> Pi;          // piece index (INDEX_NONE outside)
	};
	TArray<FStepRay> SR;
	SR.SetNum(Rays.Num());
	float MaxExit = 0.f, MinExit = 1e9f;
	for (int32 I = 0; I < Rays.Num(); ++I)
	{
		FStepRay& Q = SR[I];
		Q.F.Init(0.f, NStep);
		Q.Pw.Init(0.f, NStep);
		Q.Pi.Init(INDEX_NONE, NStep);
		MaxExit = FMath::Max(MaxExit, Rays[I].Z1);
		MinExit = FMath::Min(MinExit, Rays[I].Z1);
		const TArray<FBRChannelPiece>& Pc = Rays[I].Pc;
		int32 Pj = 0;
		for (int32 K = 0; K < NStep; ++K)
		{
			const float Z = (K + 0.5f) * Dz;
			if (Z > Rays[I].Z1 || Z < Rays[I].Z0 - 0.5f)
			{
				continue;
			}
			while (Pj + 1 < Pc.Num() && Pc[Pj].S1 <= Z)
			{
				++Pj;
			}
			if (!Pc.IsValidIndex(Pj) || Pc[Pj].S0 > Z + 1e-3f || !Pc[Pj].Tissue)
			{
				continue;
			}
			const FName Tid = Pc[Pj].Tissue->Id;
			const float* Fr = C.FractureJcm2.Find(Tid);
			const float* Wm = C.WedgeMPa.Find(Tid);
			Q.F[K] = Fr ? *Fr : C.DefaultFractureJcm2;
			Q.Pw[K] = Wm ? *Wm : C.DefaultWedgeMPa;
			Q.Pi[K] = Pj;
		}
	}
	int32 KEnd = NStep;
	float Cum = 0.f, CumPrev = 0.f;
	float DepthCm = 0.f;
	bool bStuck = false;
	TArray<float> CumAt;
	CumAt.Init(0.f, NStep + 1);
	const bool bAligned = Align >= C.MinAlignment;
	const int32 KMaxBody = FMath::Min(NStep, FMath::CeilToInt(MaxExit / Dz));
	if (bAligned)
	{
		for (int32 K = 0; K < KMaxBody; ++K)
		{
			float Inc = 0.f;
			const float Dk = (K + 1) * Dz;   // the edge advanced to here
			for (int32 I = 0; I < Rays.Num(); ++I)
			{
				const FStepRay& Q = SR[I];
				Inc += Rays[I].W * Q.F[K] * Dz;
				// wedge: every tissue element already cut opens a little further as the blade thickens behind the edge
				for (int32 J = FMath::Max(0, K - 12); J <= K; ++J)
				{
					if (Q.Pw[J] <= 0.f)
					{
						continue;
					}
					const float Zj = (J + 0.5f) * Dz;
					Inc += Rays[I].W * Q.Pw[J] * Dz * (Wedge(Dk - Zj) - Wedge(Dk - Dz - Zj));
				}
			}
			CumPrev = Cum;
			Cum += Inc * Mult;
			CumAt[K + 1] = Cum;
			if (Cum >= EAvail)
			{
				const float Fr = Inc * Mult > 1e-6f ? (EAvail - CumPrev) / (Inc * Mult) : 1.f;
				DepthCm = (K + FMath::Clamp(Fr, 0.f, 1.f)) * Dz;
				KEnd = K;
				bStuck = true;
				break;
			}
		}
	}
	if (!bStuck)
	{
		DepthCm = bAligned ? MaxExit : 0.f;
		KEnd = KMaxBody;
	}
	const float EUsed = bAligned ? FMath::Min(EAvail, bStuck ? EAvail : Cum) : 0.f;
	const bool bDeflected = !bAligned;
	const bool bThroughDepth = !bStuck && bAligned;

	// ── structures the sheet crossed ──
	BRSlice::FBladeAnalysis An;
	An.bValid = true;
	An.PointW = Cut.PointCm;
	An.AxisW = Axis;
	An.LatW = Lat;
	An.NormalW = Normal;
	An.L0 = L0;
	An.L1 = L1;
	An.DepthCm = DepthCm;
	{
		float Lo = 1e9f, Hi = -1e9f, Zc = 0.f, Best = 1e9f;
		for (const FRay& R : Rays)
		{
			Lo = FMath::Min(Lo, R.S - 0.5f * R.W);
			Hi = FMath::Max(Hi, R.S + 0.5f * R.W);
			if (FMath::Abs(R.S) < Best) { Best = FMath::Abs(R.S); Zc = R.Z0; }
		}
		An.EntryL0 = Lo;
		An.EntryL1 = Hi;
		An.EntryZCm = Zc;
	}
	An.BodyDepthMinCm = MinExit;
	An.BodyDepthMaxCm = MaxExit;
	An.bThrust = bThrust;
	An.bStuck = bStuck;
	An.bDeflected = bDeflected;
	An.EnergyAvailJ = EAvail;
	An.EnergyUsedJ = EUsed;
	An.Bone = BodyBone;
	TMap<FName, int32> Idx;
	float OozeMl = 0.f, CutAreaTotal = 0.f;
	TArray<float> StructSpanMin, StructSpanMax;
	for (int32 I = 0; I < Rays.Num(); ++I)
	{
		const FRay& R = Rays[I];
		for (int32 Pj = 0; Pj < R.Pc.Num(); ++Pj)
		{
			const FBRChannelPiece& Pc = R.Pc[Pj];
			if (!Pc.Tissue || Pc.S0 >= DepthCm || Pc.S1 <= 0.f)
			{
				continue;
			}
			const float A0 = FMath::Max(Pc.S0, 0.f), A1 = FMath::Min(Pc.S1, DepthCm);
			const float Len = FMath::Max(0.f, A1 - A0);
			const float Area = Len * R.W;
			CutAreaTotal += Area;
			if (Pc.Tissue->OozeMlMinCm2 > 0.f)
			{
				OozeMl += Pc.Tissue->OozeMlMinCm2 * Area;
			}
			const bool bStructure = Pc.Prim != INDEX_NONE;
			if (!bStructure)
			{
				continue;
			}
			const FName Key = Pc.Structure;
			int32* Ex = Idx.Find(Key);
			if (!Ex)
			{
				BRSlice::FCutStruct S;
				S.Id = Key;
				S.Tissue = Pc.Tissue->Id;
				S.Class = Pc.Tissue->Class;
				S.Prim = Pc.Prim;
				S.Role = static_cast<uint8>(Anatomy.Prims[Pc.Prim].Role);
				Ex = &Idx.Add(Key, An.Structs.Add(S));
			}
			BRSlice::FCutStruct& S = An.Structs[*Ex];
			S.AreaCm2 += Area;
			S.FullAreaCm2 += (Pc.S1 - FMath::Max(Pc.S0, 0.f)) * R.W;
			S.Z0 = FMath::Min(S.Z0, FMath::Max(Pc.S0, 0.f));
			S.Z1 = FMath::Max(S.Z1, Pc.S1);
			S.SpanCm += R.W;
			const float* Fr = C.FractureJcm2.Find(Pc.Tissue->Id);
			S.EnergyJ += R.W * Len * (Fr ? *Fr : C.DefaultFractureJcm2) * Mult;
			if (Len > 0.f && (S.PosW.IsNearlyZero() || Area > 0.f))
			{
				S.PosW = R.O + Axis * (0.5f * (A0 + A1));
			}
		}
	}
	for (BRSlice::FCutStruct& S : An.Structs)
	{
		S.bThrough = DepthCm >= S.Z1 - 0.05f;
	}
	An.CutAreaCm2 = CutAreaTotal;
	// who stopped it: the structure with the highest resistance at the depth reached (in the most resistant ray)
	if (bStuck)
	{
		float Best = -1.f;
		const int32 Kc = FMath::Clamp(FMath::FloorToInt(DepthCm / Dz), 0, NStep - 1);
		for (int32 I = 0; I < Rays.Num(); ++I)
		{
			const int32 Pj = SR[I].Pi[Kc];
			if (Pj != INDEX_NONE && SR[I].F[Kc] > Best)
			{
				Best = SR[I].F[Kc];
				An.StoppedBy = Rays[I].Pc[Pj].Structure;
			}
		}
	}
	An.bThrough = bThroughDepth && bLateralComplete;

	// ── the wound record ──
	FBRWoundEvent& W = Out.W;
	W.Weapon = Cut.WeaponId.IsNone() ? FName(TEXT("blade")) : Cut.WeaponId;
	W.Cartridge = TEXT("blade");
	W.EntryWorld = Cut.PointCm;
	W.EntryNormal = -Axis;
	W.DirWorld = Axis;
	W.EntryBone = BodyBone;
	W.EntryRefPose = T->WorldToRefPose(BodyBone, Cut.PointCm);
	W.ImpactSpeedMs = Cut.SpeedMs;
	W.BulletMassKg = Cut.EffMassKg;
	W.BulletDiameterM = KasaneCm * 0.01f;
	W.DepositedJ = EUsed;
	const float VOut = FMath::Sqrt(FMath::Max(0.f, 2.f * (EAvail - EUsed) / FMath::Max(0.05f, Cut.EffMassKg)));
	W.ExitSpeedMs = An.bThrough ? VOut : 0.f;
	W.MomentumDepositedNs = Axis * (Cut.EffMassKg * FMath::Max(0.f, Cut.SpeedMs - (An.bThrough ? VOut : 0.f)));
	W.EntryWoundMm = bThrust ? 29.f : 18.f;   // BLOOD draws the entry as a hole of this size: a slit-sized mark, not the 50 cm sheet
	W.bExit = false;   // a blade leaves no exit spray (BLOOD would throw a 47 m/s forward spatter streak along the cut direction)
	if (false)
	{
		W.ExitWorld = Cut.PointCm + Axis * MaxExit;
		W.ExitNormal = Axis;
		W.ExitBone = BodyBone;
		W.ExitRefPose = T->WorldToRefPose(BodyBone, W.ExitWorld);
		W.ExitWoundMm = W.EntryWoundMm;
	}

	FBRWoundOutcome& O = Out.Outcome;
	USkeletalMeshComponent* B = Body;
	auto Opening = [&](const FVector& Wp, FName Bone, FBRBleed& Bl, bool bAtExit)
	{
		Bl.bAtExit = bAtExit;
		const FName Bn = B->GetBoneIndex(Bone) != INDEX_NONE ? Bone : BodyBone;
		Bl.Bone = Bn;
		const int32 Bi = B->GetBoneIndex(Bn);
		Bl.BoneLocalPos = Bi != INDEX_NONE ? B->GetBoneTransform(Bi).InverseTransformPosition(Wp) : B->GetComponentTransform().InverseTransformPosition(Wp);
	};
	auto SideOf = [this](int32 Prim) -> uint8
	{
		return Prim != INDEX_NONE && Anatomy.Prims[Prim].C.X + (Anatomy.Prims[Prim].A.X + Anatomy.Prims[Prim].B.X) * 0.5 > 0.0 ? 1 : 2;
	};
	auto AddBleed = [&](const FBRBleed& Bl, FBRLeakSpec L)
	{
		L.BleedIndex = W.Bleeds.Num();
		L.Vessel = Bl.Vessel;
		L.Kind = Bl.Kind;
		L.Target = Bl.Target;
		L.Bone = Bl.Bone;
		L.BoneLocalPos = Bl.BoneLocalPos;
		L.bAtExit = Bl.bAtExit;
		L.bTransected = Bl.bTransected;
		W.Bleeds.Add(Bl);
		O.Leaks.Add(L);
	};
	const float Gape = bThrust ? C.StabGapeCm : C.OrganGapeCm;
	float BrainVol = 0.f, BrainTot = 0.f, BestBoneE = 0.f;
	bool bBrain = false, bStem = false;
	FName Cord;
	FString Hits;
	for (const BRSlice::FCutStruct& S : An.Structs)
	{
		const FBRAnatPrim& Pr = Anatomy.Prims[S.Prim];
		const FBRTissueDef& Tis = D.Tissue(Pr.Tissue);
		FBRWoundSegment& G = W.Channel.AddDefaulted_GetRef();
		G.Structure = S.Id;
		G.Tissue = Tis.Class;
		G.EntryCm = S.Z0;
		G.ExitCm = FMath::Min(S.Z1, DepthCm);
		G.PermRadiusCm = 0.5f * KasaneCm;
		G.TempRadiusCm = 0.5f * KasaneCm;
		G.DepositedJ = S.EnergyJ;
		G.bDestroyed = S.bThrough && Pr.Role != EBRAnatRole::Organ;
		const FVector Wp = S.PosW;
		switch (Pr.Role)
		{
		case EBRAnatRole::Vessel:
		{
			const float Rv = Pr.Radius;
			const bool bLengthwise = S.SpanCm > 3.2f * Rv + Wd;
			const bool bTrans = S.bThrough && !bLengthwise;
			const float Pen = FMath::Clamp((DepthCm - S.Z0) / FMath::Max(0.05f, S.Z1 - S.Z0), 0.f, 1.f);
			FBRBleed Bl;
			Bl.Vessel = Pr.Id;
			Bl.Kind = Pr.bArtery ? EBRBleedKind::Arterial : EBRBleedKind::Venous;
			Bl.Target = Pr.Target;
			Bl.HoleAreaMm2 = bLengthwise ? FMath::Min(S.SpanCm, 4.f) * 0.1f * 100.f * Pen : PI * Rv * Rv * (bTrans ? 1.f : Pen) * 100.f;
			Bl.bTransected = bTrans;
			Bl.BaselineFlowMlMin = Pr.FlowMlMin;
			Opening(Wp, Pr.Bone, Bl, false);
			FBRLeakSpec L;
			L.Pressure = Pr.bPulmonary ? EBRLeakPressure::Pulmonary : (Pr.bArtery ? EBRLeakPressure::Arterial : EBRLeakPressure::Venous);
			L.AreaMm2 = Bl.HoleAreaMm2 * (bTrans ? P.TransectedBackBleed : 1.f);
			L.CapMlMin = Pr.FlowMlMin * (Pr.Target == EBRBleedTarget::External ? (bTrans && Pr.bArtery ? P.CapTransectedExternal : P.CapPartial) : P.CapInternal);
			const FBRHemoClass& H = P.HemoOf(Pr.Hemo);
			L.TauS = bTrans ? H.TransectedTauS : H.PartialTauS;
			L.CMin = H.CMin;
			L.Side = SideOf(S.Prim);
			if (Bl.HoleAreaMm2 > 0.05f)
			{
				AddBleed(Bl, L);
				if (Pr.FlowMlMin >= 1500.f && Bl.HoleAreaMm2 >= 20.f)
				{
					O.bCirculatory = true;
				}
				Hits += FString::Printf(TEXT(" %s(%s %.0fmm2)"), *Pr.Id.ToString(), bTrans ? TEXT("TRANSECTED") : TEXT("partial"), Bl.HoleAreaMm2);
			}
			break;
		}
		case EBRAnatRole::Cord:
		{
			if (Cord.IsNone() || BRWoundCompLocal::CordOrder(Pr.CordLevel) < BRWoundCompLocal::CordOrder(Cord))
			{
				Cord = Pr.CordLevel;
			}
			G.bDestroyed = true;
			Hits += FString::Printf(TEXT(" cord_%s"), *Pr.CordLevel.ToString());
			break;
		}
		case EBRAnatRole::Brain:
		{
			const float Vol = S.AreaCm2 * FMath::Max(Gape, 0.3f);
			if (Pr.Cns == 3)
			{
				bStem = true;
			}
			else
			{
				BrainVol += Vol;
			}
			bBrain = true;
			G.bDestroyed = true;
			const FBROrganLeak* OL = P.Organs.Find(TEXT("brain"));
			const float Area = (OL ? OL->OrificeMm2PerCm3 : 0.01f) * Vol;
			if (Area > 0.02f)
			{
				FBRBleed Bl;
				Bl.Vessel = Pr.Id;
				Bl.Kind = EBRBleedKind::Organ;
				Bl.Target = EBRBleedTarget::Cranial;
				Bl.HoleAreaMm2 = Area;
				Bl.BaselineFlowMlMin = Pr.FlowMlMin;
				Opening(Wp, Pr.Bone, Bl, false);
				FBRLeakSpec L;
				L.Pressure = EBRLeakPressure::Organ;
				L.PresFrac = OL ? OL->PresFrac : 0.5f;
				L.AreaMm2 = Area;
				L.CapMlMin = FMath::Max(10.f, Pr.FlowMlMin * (OL ? OL->CapFrac : 0.3f));
				const FBRHemoClass& H = P.HemoOf(Pr.Hemo);
				L.TauS = H.PartialTauS;
				L.CMin = H.CMin;
				AddBleed(Bl, L);
			}
			Hits += FString::Printf(TEXT(" %s(%.1fcm3)"), *Pr.Id.ToString(), Vol);
			break;
		}
		case EBRAnatRole::Organ:
		{
			if (Pr.Organ.IsNone())
			{
				break;
			}
			const FBROrganLeak* OLp = P.Organs.Find(Pr.Organ);
			const FBROrganLeak OL = OLp ? *OLp : FBROrganLeak();
			const float Vol = S.AreaCm2 * Gape;
			const float* OrgVol = D.Anatomy.StructureVolume.Find(Pr.Id);
			FBRBleed Bl;
			Bl.Vessel = Pr.Id;
			Bl.Kind = EBRBleedKind::Organ;
			Bl.Target = Pr.Target;
			Bl.BaselineFlowMlMin = Pr.FlowMlMin;
			FBRLeakSpec L;
			L.Pressure = OL.bPulmonary ? EBRLeakPressure::Pulmonary : EBRLeakPressure::Organ;
			L.PresFrac = OL.PresFrac;
			L.CapMlMin = Pr.FlowMlMin * OL.CapFrac;
			const FBRHemoClass& H = P.HemoOf(Pr.Hemo);
			L.TauS = H.PartialTauS;
			L.CMin = H.CMin;
			L.Side = SideOf(S.Prim);
			if (OL.bPulmonary)
			{
				O.bBreathing = true;   // an opened lung (pneumothorax) degrades gas exchange under hypoperfusion
			}
			if (OL.bWallHole)
			{
				// heart: the edge must get through the ~1 cm wall into a chamber to destroy the pump; a nick stays pericardial
				L.Pressure = EBRLeakPressure::Ventricle;
				const float WallCm = 1.0f;
				if (DepthCm - S.Z0 >= WallCm && S.SpanCm >= 0.5f)
				{
					Bl.HoleAreaMm2 = S.SpanCm * Gape * 100.f * (S.bThrough ? 3.f : 1.f);
					Bl.Target = EBRBleedTarget::Thorax;
					if (S.bThrough)
					{
						O.PumpFactor = FMath::Min(O.PumpFactor, P.PumpDestroyed);
						O.bCirculatory = true;
					}
					else
					{
						O.PumpFactor = FMath::Min(O.PumpFactor, 0.45f);
					}
				}
				else
				{
					O.PumpFactor = FMath::Min(O.PumpFactor, 0.8f);
					Bl.HoleAreaMm2 = S.SpanCm * Gape * 100.f * 0.5f;
					Bl.Target = EBRBleedTarget::Pericardium;
				}
				L.Side = 1;
			}
			else
			{
				Bl.HoleAreaMm2 = OL.OrificeMm2PerCm3 * Vol;
			}
			if (Bl.HoleAreaMm2 > 0.05f)
			{
				Opening(Wp, Pr.Bone, Bl, false);
				L.AreaMm2 = Bl.HoleAreaMm2;
				AddBleed(Bl, L);
				Hits += FString::Printf(TEXT(" %s(%.1fcm2 cut, %.1fmm2%s)"), *Pr.Id.ToString(), S.AreaCm2, Bl.HoleAreaMm2, S.bThrough ? TEXT(" through") : TEXT(""));
			}
			if (OrgVol && *OrgVol > 0.f && S.AreaCm2 * KasaneCm >= 0.3f * *OrgVol)
			{
				G.bDestroyed = true;
			}
			break;
		}
		case EBRAnatRole::Bone:
		{
			Hits += FString::Printf(TEXT(" %s(%.0fJ%s%s)"), *Pr.Id.ToString(), S.EnergyJ, S.bThrough ? TEXT(" CUT THROUGH") : TEXT(" notched"), (bStuck && An.StoppedBy == S.Id) ? TEXT(" STOPPED") : TEXT(""));
			if (!S.bThrough)
			{
				break;
			}
			G.bDestroyed = true;
			if (Pr.Structural == 1)
			{
				O.bStandLost = true;
			}
			else if (Pr.Structural == 2)
			{
				O.bArmL = true;
			}
			else if (Pr.Structural == 3)
			{
				O.bArmR = true;
			}
			if (Pr.Structural > 0 && S.EnergyJ > BestBoneE)
			{
				BestBoneE = S.EnergyJ;
				W.bStructural = true;
				W.StructuralBone = Pr.Id;
				O.StructuralBone = Pr.Id;
			}
			break;
		}
		default:
			break;
		}
	}
	for (const FBRAnatPrim& Pr : Anatomy.Prims)
	{
		if (Pr.Role == EBRAnatRole::Brain && Pr.Cns == 2)
		{
			BrainTot += Pr.VolumeCm3 > 0.f ? Pr.VolumeCm3 : 0.f;
		}
	}
	Out.BrainFrac = BrainTot > 0.f ? BrainVol / BrainTot : 0.f;

	// capillary ooze of the cut surfaces (entry side; a through cut also opens the far side)
	if (OozeMl > 0.2f)
	{
		const float Dp = P.CapillaryFrac * P.Map0 * BRVitalsConst::PaPerMmHg;
		const float PerMm2 = P.Cd * 1e-6f * FMath::Sqrt(2.f * Dp / P.BloodRho) * 6e7f;
		const int32 N = An.bThrough ? 2 : 1;
		for (int32 K = 0; K < N; ++K)
		{
			FBRBleed Bl;
			Bl.Vessel = K == 0 ? FName(TEXT("cut_surface")) : FName(TEXT("cut_surface_far"));
			Bl.Kind = EBRBleedKind::Capillary;
			Bl.Target = EBRBleedTarget::External;
			Bl.HoleAreaMm2 = OozeMl / N / FMath::Max(1e-3f, PerMm2);
			Bl.BaselineFlowMlMin = 3.f * OozeMl / N;
			Opening(K == 0 ? Cut.PointCm : W.ExitWorld, BodyBone, Bl, K == 1);
			FBRLeakSpec L;
			L.Pressure = EBRLeakPressure::Capillary;
			L.AreaMm2 = Bl.HoleAreaMm2;
			L.CapMlMin = Bl.BaselineFlowMlMin;
			const FBRHemoClass& H = P.HemoOf(TEXT("capillary"));
			L.TauS = H.PartialTauS;
			L.CMin = H.CMin;
			AddBleed(Bl, L);
		}
	}

	// CNS tiers (same rules as a bullet: brain / brain stem / upper cord instant; lower cord = loss of the legs)
	O.CordLevel = Cord;
	O.CordRegion = BRWoundCompLocal::CordRegionOf(Cord);
	W.CordLevel = Cord;
	W.bCNS = bBrain || bStem || (!Cord.IsNone() && BRWoundCompLocal::CordOrder(Cord) <= 4);
	FRandomStream Rng(static_cast<int32>(GetTypeHash(Cut.PointCm) ^ T->NextWoundId * 7919));
	if (bStem || O.CordRegion == 1)
	{
		O.bCnsInstant = O.bUnconscious = true;
		O.DeathDelayS = Rng.FRandRange(P.CnsArrestLoS, P.CnsArrestHiS);
	}
	if (Out.BrainFrac >= P.MassiveBrainFrac)
	{
		O.bInstantDeath = O.bCnsInstant = O.bUnconscious = true;
	}
	else if (BrainVol > 0.05f)
	{
		const float Pi = FMath::Lerp(P.CerebrumPLo, P.CerebrumPHi, FMath::Clamp(Out.BrainFrac / P.CerebrumFullFrac, 0.f, 1.f));
		if (Rng.FRand() < Pi)
		{
			O.bCnsInstant = O.bUnconscious = true;
		}
		if (Rng.FRand() < P.PenetratingBrainMortality)
		{
			const float Dl = Rng.FRandRange(P.BrainDeathLoS, P.BrainDeathHiS);
			O.DeathDelayS = O.DeathDelayS >= 0.f ? FMath::Min(O.DeathDelayS, Dl) : Dl;
		}
	}
	if (O.CordRegion == 2)
	{
		O.bCnsInstant = true;
		O.bStandLost = O.bArmL = O.bArmR = true;
	}
	else if (O.CordRegion == 3)
	{
		O.bCnsInstant = true;
		O.bStandLost = true;
	}
	O.bStructuralIncap = O.bStandLost && !O.bCnsInstant;
	if (O.bStandLost && !W.bStructural && O.CordRegion == 0)
	{
		W.bStructural = true;
	}
	// psychological stop (FBI 1989; the energy the cut absorbed stands in for the BRL E15 number)
	O.E15J = EUsed;
	O.PsychP = FMath::Clamp(P.PsychK * Resolve * (1.f - FMath::Exp(-P.PsychA * FMath::Pow(FMath::Max(0.f, EUsed), P.PsychN))), 0.f, 1.f);
	O.bPsych = Rng.FRand() < O.PsychP;
	O.PsychDelayS = Rng.FRandRange(P.PsychDelayLoS, P.PsychDelayHiS);
	W.bPsychStop = O.bPsych;

	Out.Resp.bHandled = true;
	Out.Resp.bPerforated = false;
	Out.ChannelCm = DepthCm;
	Out.bValid = bDeflected ? false : true;
	const double Ms = (FPlatformTime::Seconds() - TStart) * 1000.0;
	Out.Summary = FString::Printf(TEXT("%s %s %.1f m/s %.0f J (eff %.2f) -> depth %.1f cm of body %.1f-%.1f, sheet %.1f x %.1f cm, used %.0f J%s%s%s, %d structures, bleeds %d (%.0f mL/min ooze), cns %d cord %s struct %s psychP %.2f%s |%s [%d rays, %.2f ms]"),
	                              *W.Weapon.ToString(), bThrust ? TEXT("THRUST") : TEXT("slash"), Cut.SpeedMs, EAvail, Eff, DepthCm, MinExit, MaxExit, Span, DepthCm, EUsed,
	                              An.bThrough ? TEXT(" THROUGH") : TEXT(""), bStuck ? *FString::Printf(TEXT(" STUCK in %s"), *An.StoppedBy.ToString()) : TEXT(""),
	                              bDeflected ? TEXT(" DEFLECTED(flat)") : TEXT(""), An.Structs.Num(), W.Bleeds.Num(), OozeMl, W.bCNS ? 1 : 0, *Cord.ToString(),
	                              *W.StructuralBone.ToString(), O.PsychP, O.bPsych ? TEXT(" PSYCH") : TEXT(""), *Hits, Rays.Num(), Ms);
	An.Log = Out.Summary;
	BRSlice::SetLastAnalysis(this, An);
	if (C.bLog)
	{
		UE_LOG(LogBRSliceWound, Log, TEXT("BRSLICE wound %s: %s"), *T->GetName(), *Out.Summary);
	}
	return !bDeflected;
}
