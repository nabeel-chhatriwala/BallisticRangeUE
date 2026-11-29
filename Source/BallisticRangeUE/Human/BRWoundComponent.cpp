// W4 WOUND: the per-hit wound pipeline (see BRWoundComponent.h).
//   1. hull: contiguous physics-body interval along the shot line (entry .. exit skin)
//   2. anatomy: ordered tissue pieces from the analytic map (+ clothing, skin, subcutaneous fat, muscle fill)
//   3. integrator: dE/dx per piece with neck / yaw / fragmentation / bone strike; a bone deflection rebuilds the channel
//   4. outcomes: channel segments, vessels / organs / cord / brain / bones (on the axis AND inside the cavity radii off it),
//      bleeds (pressure-driven leaks), CNS / structural / psychological rolls, GORE gate inputs
//   5. publish: ABRHumanTarget::PublishWound -> UBRVitalsComponent::ApplyOutcome (incap / death)
#include "Human/BRWoundComponent.h"

#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRVitalsComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWound, Log, All);

namespace BRWoundReg
{
	BR_REGISTER_BEHAVIOUR("human", UBRHumanBehaviour)
}

namespace BRWoundCompLocal
{
	int32 CordOrder(FName Level)
	{
		const FString S = Level.ToString();
		if (S.Len() < 2)
		{
			return 99;
		}
		const int32 N = FCString::Atoi(*S.Mid(1));
		switch (S[0])
		{
		case TEXT('C'): return N;
		case TEXT('T'): return 7 + N;
		case TEXT('L'): return 19 + N;
		default: return 99;
		}
	}
	int32 CordRegionOf(FName Level)
	{
		const int32 O = CordOrder(Level);
		return O <= 3 ? 1 : (O <= 7 ? 2 : (O < 99 ? 3 : 0));
	}
}

// ─── behaviour ───────────────────────────────────────────────────────────────────────────────────────────────────────
UBRHumanBehaviour::UBRHumanBehaviour()
{
	Priority = 100;
}

UBRWoundComponent* UBRHumanBehaviour::Wound()
{
	AActor* A = GetOwner();
	if (!A)
	{
		return nullptr;
	}
	UBRWoundComponent* W = A->FindComponentByClass<UBRWoundComponent>();
	if (!W && Cast<ABRHumanTarget>(A))
	{
		W = NewObject<UBRWoundComponent>(A, TEXT("BRWoundComponent_auto"));
		W->RegisterComponent();
		A->AddInstanceComponent(W);
	}
	return W;
}

FBRHitResponse UBRHumanBehaviour::OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	UBRWoundComponent* W = Wound();
	return W ? W->HandleBullet(Hit, Bullet, DistM) : FBRHitResponse();
}

void UBRHumanBehaviour::OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS)
{
	if (UBRWoundComponent* W = Wound())
	{
		W->HandleBlast(PosCm, TntKg, OverpressureKPa, ImpulsePaS);
	}
}

// ─── component ───────────────────────────────────────────────────────────────────────────────────────────────────────
UBRWoundComponent::UBRWoundComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

ABRHumanTarget* UBRWoundComponent::GetTarget() const
{
	return Cast<ABRHumanTarget>(GetOwner());
}

UBRVitalsComponent* UBRWoundComponent::GetVitals() const
{
	AActor* A = GetOwner();
	if (!A)
	{
		return nullptr;
	}
	UBRVitalsComponent* V = A->FindComponentByClass<UBRVitalsComponent>();
	if (!V)
	{
		V = NewObject<UBRVitalsComponent>(A, TEXT("BRVitalsComponent_auto"));
		V->RegisterComponent();
		A->AddInstanceComponent(V);
	}
	return V;
}

void UBRWoundComponent::BeginPlay()
{
	Super::BeginPlay();
	ABRHumanTarget* T = GetTarget();
	const FBRPhysioDef& P = BRWoundData::Get().Phys;
	HeightCm = T && T->IsFemale() ? 165.f : 178.f;
	if (T)
	{
		if (const TSharedPtr<FJsonObject> V = T->GetVariantJson())
		{
			HeightCm = static_cast<float>(BRData::Num(V, TEXT("heightCm"), HeightCm));
			if (const TSharedPtr<FJsonObject> Sv = BRData::Obj(V, TEXT("sever")))
			{
				for (const auto& KV : Sv->Values)
				{
					const TSharedPtr<FJsonObject> O = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
					if (O.IsValid())
					{
						SeverRadiusCm.Add(FName(*BRData::Str(O, TEXT("bone"))), static_cast<float>(BRData::Num(O, TEXT("capRadiusCm"), 5.0)));
					}
				}
			}
		}
	}
	const float Mass = T ? T->GetBodyMassKg() : 75.f;
	Bmi = Mass / FMath::Square(FMath::Max(1.f, HeightCm / 100.f));
	TargetSeed = GetTypeHash(GetOwner() ? GetOwner()->GetName() : FString()) ^ static_cast<uint32>(FPlatformTime::Cycles());
	Resolve = FMath::FRandRange(P.ResolveLo, P.ResolveHi);
	EnsureAnatomy();
	if (T)
	{
		T->OnSever.AddUObject(this, &UBRWoundComponent::HandleSever);
	}
}

void UBRWoundComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (ABRHumanTarget* T = GetTarget())
	{
		T->OnSever.RemoveAll(this);
	}
	Super::EndPlay(Reason);
}

void UBRWoundComponent::HandleSever(FName Joint, USkeletalMeshComponent* Part)
{
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	const USkinnedAsset* Asset = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!Asset || Joint.IsNone())
	{
		return;
	}
	EnsureAnatomy();
	if (!bHullFitted)
	{
		FitToHull();
	}
	const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
	const int32 Ji = RS.FindBoneIndex(Joint);
	const int32 Pi = Ji != INDEX_NONE ? RS.GetParentIndex(Ji) : INDEX_NONE;
	if (Pi == INDEX_NONE)
	{
		return;
	}
	const FBRWoundDataSet& D = BRWoundData::Get();
	const FBRPhysioDef& P = D.Phys;
	// the cut in reference pose: a plane through the joint, normal along the parent segment (pointing distally); radius
	// = HUMANASSET's stump cap radius for that sever point (variants.json sever.<joint>.capRadiusCm)
	const FTransform RefJ = FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Ji);
	const FTransform RefP = FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Pi);
	const FVector Cut = RefJ.GetLocation();
	const FVector N = (Cut - RefP.GetLocation()).GetSafeNormal();
	const double T0 = FPlatformTime::Seconds();
	// the cap radius is the skin edge: every limb vessel lies inside; +15 % absorbs the analytic map's vessel placement
	const float* Rc = SeverRadiusCm.Find(Joint);
	const float RadiusCm = (Rc ? *Rc : 5.f) * 1.15f;
	// a vessel must reach the cut: it may start at most DistalTol below it (vessels beginning below the cut belong to the
	// severed part: no double count of a parent artery), and may end up to ProximalTol above it (the map ends the limb
	// vessels a little short of the wrist / ankle; in the body they continue across the joint into the hand / foot)
	const float DistalTolCm = 2.f, ProximalTolCm = 4.f;
	// vessels a wound already transected keep their own leak
	TSet<FName> Done;
	for (const FBRWoundEvent& W : History)
	{
		for (const FBRBleed& B : W.Bleeds)
		{
			if (B.bTransected)
			{
				Done.Add(B.Vessel);
			}
		}
	}
	struct FCand
	{
		int32 Prim = INDEX_NONE;
		float Lateral = 1e9f;
	};
	TMap<FName, FCand> Best;
	for (int32 I = 0; I < Anatomy.Prims.Num(); ++I)
	{
		const FBRAnatPrim& Pr = Anatomy.Prims[I];
		if (Pr.Role != EBRAnatRole::Vessel || Pr.Shape != EBRPrimShape::Capsule || Pr.Target != EBRBleedTarget::External || Done.Contains(Pr.Id))
		{
			continue;
		}
		const float S0 = static_cast<float>(FVector::DotProduct(Pr.A - Cut, N));
		const float S1 = static_cast<float>(FVector::DotProduct(Pr.B - Cut, N));
		if (FMath::Min(S0, S1) > DistalTolCm || FMath::Max(S0, S1) < -ProximalTolCm)
		{
			continue;   // does not reach the cut plane (vessels starting just below the cut belong to the severed part)
		}
		const float U = FMath::Abs(S1 - S0) > 1e-3f ? FMath::Clamp(-S0 / (S1 - S0), 0.f, 1.f) : 0.f;
		const FVector AtPlane = Pr.A + (Pr.B - Pr.A) * U;
		const float Lat = static_cast<float>(FVector::Dist(AtPlane, Cut));
		if (Lat > RadiusCm)
		{
			continue;
		}
		FCand& C = Best.FindOrAdd(Pr.Id);
		if (Lat < C.Lateral)
		{
			C.Prim = I;
			C.Lateral = Lat;
		}
	}
	if (Best.Num() == 0)
	{
		UE_LOG(LogBRWound, Log, TEXT("BRWOUND sever %s %s: no untransected external vessel crosses the cut (r %.1f cm, %.3f ms)"), *T->GetName(), *Joint.ToString(), RadiusCm,
		       (FPlatformTime::Seconds() - T0) * 1000.0);
		return;
	}
	const FName Bone = RS.GetBoneName(Pi);
	const FVector Local = RefJ.GetRelativeTransform(RefP).GetLocation();   // the cut centre in the parent bone
	FBRWoundOutcome O;
	FString Log;
	for (const TPair<FName, FCand>& KV : Best)
	{
		const FBRAnatPrim& Pr = Anatomy.Prims[KV.Value.Prim];
		FBRLeakSpec L;
		L.BleedIndex = O.Leaks.Num();
		L.Vessel = Pr.Id;
		L.Kind = Pr.bArtery ? EBRBleedKind::Arterial : EBRBleedKind::Venous;
		L.Target = EBRBleedTarget::External;
		L.Pressure = Pr.bArtery ? EBRLeakPressure::Arterial : EBRLeakPressure::Venous;
		L.AreaMm2 = PI * Pr.Radius * Pr.Radius * 100.f * P.TransectedBackBleed;   // same numbers as a bullet transection
		// arteries: open transection (downstream resistance bypassed, x CapTransectedExternal); a proximal vein stump has no
		// distal inflow left and valves against retrograde flow: StumpVeinCapFrac of its baseline (design)
		L.CapMlMin = Pr.FlowMlMin * (Pr.bArtery ? P.CapTransectedExternal : P.StumpVeinCapFrac);
		const FBRHemoClass& H = P.HemoOf(Pr.Hemo);
		L.TauS = H.TransectedTauS;
		L.CMin = H.CMin;
		L.bTransected = true;
		L.Bone = Bone;
		L.BoneLocalPos = Local;
		O.Leaks.Add(L);
		Log += FString::Printf(TEXT(" %s(r %.2f cm, %.0f mm2, cap %.0f mL/min, tau %.0f s, %.1f cm from the cut centre)"), *Pr.Id.ToString(), Pr.Radius, L.AreaMm2,
		                       L.CapMlMin, L.TauS, KV.Value.Lateral);
	}
	const int32 Id = T->NextWoundId++;
	if (UBRVitalsComponent* Vc = GetVitals())
	{
		Vc->ApplyOutcome(O, Id);
	}
	UE_LOG(LogBRWound, Log, TEXT("BRWOUND sever %s %s (stump at %s %s, cut r %.1f cm): %d transected stump vessel(s) as wound %d in %.3f ms:%s"), *T->GetName(),
	       *Joint.ToString(), *Bone.ToString(), *Local.ToString(), RadiusCm, O.Leaks.Num(), Id, (FPlatformTime::Seconds() - T0) * 1000.0, *Log);
}

void UBRWoundComponent::EnsureAnatomy()
{
	const FBRWoundDataSet& D = BRWoundData::Get();
	if (Anatomy.Version == D.Version && Anatomy.IsBuilt())
	{
		return;
	}
	ABRHumanTarget* T = GetTarget();
	Anatomy.Build(D.Anatomy, T ? T->GetBody() : nullptr, HeightCm, D.Version, T ? T->GetVariant() : NAME_None);
	bHullFitted = false;
	UE_LOG(LogBRWound, Log, TEXT("BRWOUND anatomy %s: %d prims (%d skipped: bone missing), scale %.3f (height %.1f cm, BMI %.1f)"), T ? *T->GetName() : TEXT("?"),
	       Anatomy.Prims.Num(), Anatomy.Skipped, Anatomy.Scale, HeightCm, Bmi);
}

void UBRWoundComponent::FitToHull()
{
	bHullFitted = true;
	FitLog.Reset();
	const FBRAnatomyDef& Def = BRWoundData::Get().Anatomy;
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Def.bColumnFit || !Body || !Anatomy.IsBuilt())
	{
		return;
	}
	Anatomy.UpdatePose(Body);
	// closest physics-body surface along a reference-space segment (through a prim's bone frame)
	auto Surface = [&](int32 Pi, const FVector& FromRef, const FVector& ToRef, float& OutY) -> bool
	{
		const int32 X = Anatomy.PrimXf[Pi];
		const FVector Wf = Anatomy.XfWorld[X].TransformPosition(Anatomy.XfRef[X].InverseTransformPosition(FromRef));
		const FVector Wt = Anatomy.XfWorld[X].TransformPosition(Anatomy.XfRef[X].InverseTransformPosition(ToRef));
		double Best = TNumericLimits<double>::Max();
		FVector BestP = FVector::ZeroVector;
		for (const FBodyInstance* BI : Body->Bodies)
		{
			FHitResult H;
			if (BI && BI->IsValidBodyInstance() && BI->LineTrace(H, Wf, Wt, false) && !H.bStartPenetrating)
			{
				const double Dd = FVector::Dist(Wf, FVector(H.ImpactPoint));
				if (Dd < Best)
				{
					Best = Dd;
					BestP = FVector(H.ImpactPoint);
				}
			}
		}
		if (Best == TNumericLimits<double>::Max())
		{
			return false;
		}
		OutY = static_cast<float>(Anatomy.XfRef[X].TransformPosition(Anatomy.XfWorld[X].InverseTransformPosition(BestP)).Y);
		return true;
	};
	struct FLv
	{
		float Z = 0.f, DY = 0.f;
		FName Level;
	};
	TArray<FLv> Lv;
	for (int32 I = 0; I < Anatomy.Prims.Num(); ++I)
	{
		const FBRAnatPrim& P = Anatomy.Prims[I];
		if (!P.bColumn || P.BoneClass != FName(TEXT("vertebra")) || P.CordLevel.IsNone() || P.Id.ToString().StartsWith(TEXT("arch_")))
		{
			continue;
		}
		const TCHAR Region = P.CordLevel.ToString()[0];
		const float Depth = Region == TEXT('C') ? Def.ColumnDepthC : (Region == TEXT('T') ? Def.ColumnDepthT : Def.ColumnDepthL);
		float BackY = 0.f;
		if (!Surface(I, P.C - FVector(0, 60, 0), P.C + FVector(0, 25, 0), BackY))
		{
			continue;
		}
		FLv& L = Lv.AddDefaulted_GetRef();
		L.Z = static_cast<float>(P.C.Z);
		L.DY = FMath::Clamp(BackY + Depth - static_cast<float>(P.C.Y), -Def.ColumnMaxShiftCm, Def.ColumnMaxShiftCm);
		L.Level = P.CordLevel;
	}
	if (Lv.Num() == 0)
	{
		return;
	}
	Lv.Sort([](const FLv& A, const FLv& B) { return A.Z < B.Z; });
	auto DYAt = [&Lv](double Z) -> float
	{
		if (Z <= Lv[0].Z)
		{
			return Lv[0].DY;
		}
		for (int32 K = 0; K + 1 < Lv.Num(); ++K)
		{
			if (Z <= Lv[K + 1].Z)
			{
				const float U = static_cast<float>((Z - Lv[K].Z) / FMath::Max(0.01f, Lv[K + 1].Z - Lv[K].Z));
				return FMath::Lerp(Lv[K].DY, Lv[K + 1].DY, U);
			}
		}
		return Lv.Last().DY;
	};
	TMap<FName, float> ByLevel;
	for (const FLv& L : Lv)
	{
		ByLevel.Add(L.Level, L.DY);
		FitLog += FString::Printf(TEXT(" %s%+.1f"), *L.Level.ToString(), L.DY);
	}
	int32 Moved = 0;
	for (int32 I = 0; I < Anatomy.Prims.Num(); ++I)
	{
		FBRAnatPrim& P = Anatomy.Prims[I];
		float DY = 0.f;
		const FVector Ctr = P.Shape == EBRPrimShape::Ellipsoid ? P.C : (P.A + P.B) * 0.5;
		if (P.bColumn)
		{
			const float* L = P.CordLevel.IsNone() ? nullptr : ByLevel.Find(P.CordLevel);
			DY = L ? *L : DYAt(Ctr.Z);
		}
		else if (P.bColumnFollow)
		{
			DY = DYAt(Ctr.Z);
		}
		else if (P.FrontFitCm > 0.f)
		{
			float FrontY = 0.f;
			if (Surface(I, Ctr + FVector(0, 60, 0), Ctr - FVector(0, 25, 0), FrontY))
			{
				DY = FMath::Clamp(FrontY - P.FrontFitCm - static_cast<float>(Ctr.Y), -Def.ColumnMaxShiftCm, Def.ColumnMaxShiftCm);
				FitLog += FString::Printf(TEXT(" %s%+.1f"), *P.Id.ToString(), DY);
			}
		}
		if (FMath::Abs(DY) < 1e-3f)
		{
			continue;
		}
		const FVector S(0, DY, 0);
		P.C += S;
		P.A += S;
		P.B += S;
		for (FVector4& Pl : P.Clips)
		{
			Pl.W -= Pl.Y * DY;
		}
		++Moved;
	}
	UE_LOG(LogBRWound, Log, TEXT("BRWOUND hull fit %s: %d prims moved; column dY (cm, + = anterior):%s"), T ? *T->GetName() : TEXT("?"), Moved, *FitLog);
}

const FBRAnatomyModel& UBRWoundComponent::GetAnatomy()
{
	EnsureAnatomy();
	if (!bHullFitted)
	{
		FitToHull();
	}
	if (ABRHumanTarget* T = GetTarget())
	{
		Anatomy.UpdatePose(T->GetBody());
	}
	return Anatomy;
}

FName UBRWoundComponent::SegmentOf(FName Bone) const
{
	const FBRAnatomyDef& A = BRWoundData::Get().Anatomy;
	const ABRHumanTarget* T = GetTarget();
	const USkinnedAsset* Asset = T && T->GetBody() ? T->GetBody()->GetSkinnedAsset() : nullptr;
	if (!Asset)
	{
		const FName* S = A.BoneSegments.Find(Bone);
		return S ? *S : FName(TEXT("torso"));
	}
	const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
	int32 Bi = RS.FindBoneIndex(Bone);
	while (Bi != INDEX_NONE)
	{
		if (const FName* S = A.BoneSegments.Find(RS.GetBoneName(Bi)))
		{
			return *S;
		}
		Bi = RS.GetParentIndex(Bi);
	}
	return TEXT("torso");
}

float UBRWoundComponent::HullExit(const FVector& P, const FVector& Dir, float MaxCm, FName& OutBone, FVector& OutN) const
{
	OutBone = NAME_None;
	OutN = Dir;
	const ABRHumanTarget* T = GetTarget();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body)
	{
		return 0.f;
	}
	struct FIv
	{
		float A = 0.f, B = 0.f;
		FName Bone;
		FVector N = FVector::ZeroVector;
	};
	TArray<FIv, TInlineAllocator<32>> Ivs;
	const FVector Far = P + Dir * MaxCm;
	const FVector Back = P - Dir * 2.0;
	for (const FBodyInstance* BI : Body->Bodies)
	{
		if (!BI || !BI->IsValidBodyInstance())
		{
			continue;
		}
		FHitResult Hr;
		if (!BI->LineTrace(Hr, Far, Back, false))
		{
			continue;
		}
		const float B = static_cast<float>(FVector::DotProduct(FVector(Hr.ImpactPoint) - P, Dir));
		if (B <= 0.05f)
		{
			continue;
		}
		float A = 0.f;
		FHitResult Hf;
		if (BI->LineTrace(Hf, Back, Far, false) && !Hf.bStartPenetrating)
		{
			A = static_cast<float>(FVector::DotProduct(FVector(Hf.ImpactPoint) - P, Dir));
		}
		FIv& I = Ivs.AddDefaulted_GetRef();
		I.A = FMath::Min(A, B);
		I.B = B;
		I.N = FVector(Hr.ImpactNormal);
		I.Bone = BI->BodySetup.IsValid() ? BI->BodySetup->BoneName : NAME_None;
	}
	Ivs.Sort([](const FIv& X, const FIv& Y) { return X.A < Y.A; });
	float End = 0.f;
	bool bStarted = false;
	for (const FIv& I : Ivs)
	{
		if (!bStarted)
		{
			if (I.A <= 1.5f)
			{
				bStarted = true;
				End = I.B;
				OutN = I.N;
				OutBone = I.Bone;
			}
			continue;
		}
		if (I.A > End + 1.5f)
		{
			break;   // air gap (arm -> torso): the shot loop continues the bullet and it hits the next part as a new wound
		}
		if (I.B > End)
		{
			End = I.B;
			OutN = I.N;
			OutBone = I.Bone;
		}
	}
	return End;
}

void UBRWoundComponent::BuildLeg(const FVector& O, const FVector& Dir, float S0, float Len, bool bEntryLayers, bool bExitLayers, FName SegIn, FName SegOut,
                                 float FatIn, float FatOut, TArray<FBRChannelPiece>& Out) const
{
	const FBRWoundDataSet& D = BRWoundData::Get();
	TArray<FBRAnatInterval> Iv;
	Anatomy.Query(O, Dir, Len, Iv);
	const float Skin = FMath::Min(D.Anatomy.SkinCm, Len * 0.5f);
	auto Layer = [&Iv](float A, float B, const TCHAR* Tis, FName Id, int32 Pri, FName Seg)
	{
		if (B - A > 1e-3f)
		{
			FBRAnatInterval& L = Iv.AddDefaulted_GetRef();
			L.T0 = A;
			L.T1 = B;
			L.Tissue = Tis;
			L.Structure = Id;
			L.Priority = Pri;
			L.Segment = Seg;
		}
	};
	if (bEntryLayers)
	{
		Layer(0.f, Skin, TEXT("skin"), TEXT("skin"), 1000, SegIn);
		Layer(Skin, FMath::Min(Skin + FatIn, Len * 0.5f), TEXT("fat"), TEXT("fat"), 15, SegIn);
	}
	if (bExitLayers)
	{
		Layer(Len - Skin, Len, TEXT("skin"), TEXT("skin"), 1000, SegOut);
		Layer(FMath::Max(Len * 0.5f, Len - Skin - FatOut), Len - Skin, TEXT("fat"), TEXT("fat"), 15, SegOut);
	}
	TArray<float, TInlineAllocator<96>> Cuts;
	Cuts.Add(0.f);
	Cuts.Add(Len);
	for (const FBRAnatInterval& I : Iv)
	{
		Cuts.Add(FMath::Clamp(I.T0, 0.f, Len));
		Cuts.Add(FMath::Clamp(I.T1, 0.f, Len));
	}
	Cuts.Sort();
	for (int32 K = 0; K + 1 < Cuts.Num(); ++K)
	{
		const float A = Cuts[K], B = Cuts[K + 1];
		if (B - A < 1e-3f)
		{
			continue;
		}
		const float M = 0.5f * (A + B);
		const FBRAnatInterval* Best = nullptr;
		for (const FBRAnatInterval& I : Iv)
		{
			if (I.T0 <= M && M < I.T1 && (!Best || I.Priority > Best->Priority))
			{
				Best = &I;
			}
		}
		FBRChannelPiece Pc;
		Pc.S0 = S0 + A;
		Pc.S1 = S0 + B;
		if (Best)
		{
			Pc.Prim = Best->Prim;
			Pc.Structure = Best->Structure;
			Pc.Segment = Best->Segment;
			Pc.Tissue = &D.Tissue(Best->Tissue);
			Pc.bWall = Best->bWall;
		}
		else
		{
			Pc.Segment = M < Len * 0.5f ? SegIn : SegOut;
			Pc.Structure = FName(*(TEXT("muscle_") + Pc.Segment.ToString()));
			Pc.Tissue = &D.Tissue(D.Anatomy.DefaultFill);
		}
		if (Out.Num() > 0)
		{
			FBRChannelPiece& L = Out.Last();
			if (L.Structure == Pc.Structure && L.Tissue == Pc.Tissue && L.Prim == Pc.Prim && FMath::Abs(L.S1 - Pc.S0) < 1e-3f)
			{
				L.S1 = Pc.S1;
				continue;
			}
		}
		Out.Add(Pc);
	}
}

FBRCartridgeDef UBRWoundComponent::CartridgeFor(float MassKg, float DiameterM, float SpeedMs)
{
	const FBRWoundDataSet& D = BRWoundData::Get();
	if (const FBRCartridgeDef* C = D.MatchCartridge(MassKg, DiameterM))
	{
		return *C;
	}
	// unknown load: a generic FMJ of that mass / calibre (handgun or rifle behaviour by speed)
	FBRCartridgeDef G;
	G.Id = TEXT("generic_fmj");
	G.Gun = TEXT("unknown");
	G.MassKg = MassKg;
	G.DiameterM = FMath::Max(0.002f, DiameterM);
	G.LengthM = G.DiameterM * (SpeedMs > 600.f ? 3.8f : 1.7f);
	G.bHandgun = SpeedMs <= 600.f;
	G.CdNose = SpeedMs > 600.f ? 0.22f : 0.31f;
	G.CdSide = SpeedMs > 600.f ? 0.55f : 0.35f;
	G.CdBase = SpeedMs > 600.f ? 0.45f : 0.33f;
	G.NeckCm = SpeedMs > 600.f ? 12.f : 8.5f;
	G.YawRateDegCm = SpeedMs > 600.f ? 15.f : 8.5f;
	G.TcMaxCal = G.bHandgun ? 10.f : 30.f;
	return G;
}

FBRHitResponse UBRWoundComponent::HandleBullet(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	FBRHitResponse Resp;
	Resp.bHandled = true;
	ABRHumanTarget* T = GetTarget();
	if (!T || !T->GetBody())
	{
		return Resp;
	}
	const double T0 = FPlatformTime::Seconds();
	// W6 ARMORY (the one edit in WOUND's files): when the shot names its cartridge (FBRShotRequest::AmmoId -> FBRDestHit::AmmoId, the
	// loadout's ammo choice), use that cartridges.json entry instead of matching by mass / diameter. Test-flagged loads (556_m193,
	// 9x19_jhp147 ...) are never found by the mass match, so without this the choice would not reach the wound model.
	FBRCartridgeDef Cart = CartridgeFor(Bullet.MassKg, Bullet.DiameterM, Bullet.SpeedMs);
	if (!Bullet.AmmoId.IsNone())
	{
		if (const FBRCartridgeDef* Named = BRWoundData::Get().Cartridges.Find(Bullet.AmmoId))
		{
			Cart = *Named;
		}
	}
	const FName Bone = Hit.BoneName.IsNone() ? T->NearestBone(FVector(Hit.ImpactPoint)) : Hit.BoneName;
	FBRWoundResult R;
	const uint32 Seed = TargetSeed ^ (static_cast<uint32>(T->NextWoundId) * 2654435761u);
	if (!ComputeWound(FVector(Hit.ImpactPoint), FVector(Hit.ImpactNormal), Bone, Bullet.Dir, Bullet.SpeedMs, Bullet.MassKg, Cart, Cart.Gun.IsNone() ? Cart.Caliber : Cart.Gun, Seed, R))
	{
		return Resp;
	}
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	R.Summary += FString::Printf(TEXT(" | wound pipeline %.3f ms, dist %.1f m"), Ms, DistM);
	Apply(R);
	return R.Resp;
}

bool UBRWoundComponent::ComputeWound(const FVector& EntryW, const FVector& EntryN, FName EntryBone, const FVector& DirIn, float SpeedMs, float MassKg,
                                     const FBRCartridgeDef& Cart, FName Weapon, uint32 RollSeed, FBRWoundResult& Out)
{
	Out = FBRWoundResult();
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body || !Body->GetSkinnedAsset() || SpeedMs <= 1.f)
	{
		return false;
	}
	const FBRWoundDataSet& D = BRWoundData::Get();
	const FBRPhysioDef& P = D.Phys;
	EnsureAnatomy();
	if (!bHullFitted)
	{
		FitToHull();
	}
	Anatomy.UpdatePose(Body);
	FRandomStream Rng(static_cast<int32>(RollSeed & 0x7fffffff));
	const FVector Dir = DirIn.GetSafeNormal();
	struct FLeg
	{
		FVector O, Dir;
		float S0 = 0.f, Len = 0.f;
	};
	TArray<FLeg, TInlineAllocator<4>> Legs;

	// 1-2: hull + anatomy pieces (clothing, skin, fat, structures, muscle fill, exit layers)
	FName ExitBone;
	FVector ExitN;
	const float Len = FMath::Max(0.6f, HullExit(EntryW, Dir, 150.f, ExitBone, ExitN));
	const FName SegIn = SegmentOf(EntryBone);
	FName SegOut = SegmentOf(ExitBone.IsNone() ? EntryBone : ExitBone);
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
	auto Cloth = [&D, &AreaOf](FName Seg) { return D.Anatomy.Clothing.Find(AreaOf(Seg)); };
	auto AddClothOut = [&D](const TArray<FBRClothLayer>* Cl, float S, TArray<FBRChannelPiece>& Pc)
	{
		if (!Cl)
		{
			return;
		}
		for (int32 I = Cl->Num() - 1; I >= 0; --I)   // innermost garment first on the way out
		{
			FBRChannelPiece C;
			C.Structure = (*Cl)[I].Id;
			C.Segment = TEXT("clothing");
			C.Tissue = &D.Tissue((*Cl)[I].Fabric);
			C.S0 = S;
			C.S1 = S + (*Cl)[I].Cm;
			S = C.S1;
			Pc.Add(C);
		}
	};
	TArray<FBRChannelPiece> Pc;
	const TArray<FBRClothLayer>* ClIn = Cloth(SegIn);
	{
		float Sum = 0.f;
		if (ClIn)
		{
			for (const FBRClothLayer& L : *ClIn)
			{
				Sum += L.Cm;
			}
			float S = -Sum;
			for (const FBRClothLayer& L : *ClIn)   // outermost garment first
			{
				FBRChannelPiece C;
				C.Structure = L.Id;
				C.Segment = TEXT("clothing");
				C.Tissue = &D.Tissue(L.Fabric);
				C.S0 = S;
				C.S1 = S + L.Cm;
				S = C.S1;
				Pc.Add(C);
			}
		}
	}
	Legs.Add({EntryW, Dir, 0.f, Len});
	BuildLeg(EntryW, Dir, 0.f, Len, true, true, SegIn, SegOut, FatOf(SegIn), FatOf(SegOut), Pc);
	AddClothOut(Cloth(SegOut), Len, Pc);

	// 3: integrate (bone deflections rebuild the rest of the channel along the new line)
	FBRBulletSim Sim;
	Sim.Init(Cart, D.Bone, SpeedMs, MassKg, ClIn ? ClIn->Num() : 0, RollSeed ^ 0x9e3779b9u, P.E15Cm);
	TArray<FBRPieceResult> PR;
	int32 Idx = Sim.Run(Pc, 0, Pc.Num() ? Pc[0].S0 : 0.f, PR);
	while (Sim.bDeflectPending && !Sim.bStopped)
	{
		const FLeg L = Legs.Last();
		const FVector At = L.O + L.Dir * (Sim.DeflectS - L.S0);
		FVector U, V;
		L.Dir.FindBestAxisVectors(U, V);
		const float Roll = FMath::DegreesToRadians(Sim.DeflectRollDeg);
		const FVector Axis = U * FMath::Cos(Roll) + V * FMath::Sin(Roll);
		const FVector ND = L.Dir.RotateAngleAxis(Sim.DeflectDeg, Axis).GetSafeNormal();
		FName EB;
		FVector EN;
		const float L2 = FMath::Max(0.3f, HullExit(At, ND, 150.f, EB, EN));
		if (!EB.IsNone())
		{
			ExitBone = EB;
		}
		ExitN = EN;
		SegOut = SegmentOf(ExitBone.IsNone() ? EntryBone : ExitBone);
		Pc.SetNum(Idx);
		PR.SetNum(Idx);
		Legs.Add({At, ND, Sim.DeflectS, L2});
		BuildLeg(At, ND, Sim.DeflectS, L2, false, true, Pc.Num() ? Pc.Last().Segment : SegIn, SegOut, 0.f, FatOf(SegOut), Pc);
		AddClothOut(Cloth(SegOut), Sim.DeflectS + L2, Pc);
		const float From = Sim.DeflectS;
		Sim.AckDeflect();
		Idx = Sim.Run(Pc, Idx, From, PR);
	}
	const bool bStopped = Sim.bStopped;
	const FLeg& Last = Legs.Last();
	const float SkinEnd = Last.S0 + Last.Len;
	const float SEnd = bStopped ? Sim.StopS : SkinEnd;
	const bool bExit = !bStopped && Sim.LastS >= SkinEnd - 1e-3f;
	auto PointAt = [&Legs](float S)
	{
		const FLeg* L = &Legs[0];
		for (const FLeg& G : Legs)
		{
			if (S >= G.S0)
			{
				L = &G;
			}
		}
		return L->O + L->Dir * (S - L->S0);
	};
	const FVector ExitW = bExit ? Last.O + Last.Dir * Last.Len : PointAt(FMath::Clamp(SEnd, 0.f, SkinEnd));

	// 4: the event
	FBRWoundEvent& W = Out.W;
	W.Weapon = Weapon.IsNone() ? FName(TEXT("unknown")) : Weapon;
	W.Cartridge = Cart.Id;
	W.EntryWorld = EntryW;
	W.EntryNormal = EntryN.IsNearlyZero() ? -Dir : EntryN.GetSafeNormal();
	W.DirWorld = Dir;
	W.EntryBone = EntryBone;
	W.bExit = bExit;
	W.ExitWorld = ExitW;
	W.ExitNormal = bExit ? ExitN.GetSafeNormal() : -Dir;
	W.ExitBone = bExit && !ExitBone.IsNone() ? ExitBone : T->NearestBone(ExitW);
	W.EntryRefPose = T->WorldToRefPose(W.EntryBone, EntryW);
	W.ExitRefPose = T->WorldToRefPose(W.ExitBone, ExitW);
	W.ImpactSpeedMs = SpeedMs;
	W.ExitSpeedMs = bExit ? Sim.V : 0.f;
	W.BulletMassKg = MassKg;
	W.BulletDiameterM = Cart.DiameterM;
	const float FragOutJ = bExit ? Sim.FragE : 0.f;
	const float FragMass = FMath::Max(0.f, Sim.M0 - Sim.M);
	W.DepositedJ = Sim.E0 - (bExit ? Sim.E + FragOutJ : 0.f);
	W.MomentumDepositedNs = Dir * (MassKg * SpeedMs) - (bExit ? Last.Dir * (Sim.M * Sim.V + FMath::Sqrt(2.f * FragOutJ * FragMass)) : FVector::ZeroVector);
	W.bYawed = Sim.bYawed;
	W.bFragmented = Sim.bFragmented;
	W.bBoneStrike = Sim.bBoneStrike;
	W.EntryWoundMm = FMath::Max(Sim.EntryDiamMm, Cart.DiameterM * 600.f);

	struct FAgg
	{
		int32 Prim = INDEX_NONE, BestPrim = INDEX_NONE;
		float E = 0.f, Vol = 0.f, PermR = 0.f, TempR = 0.f, S0 = 1e9f, SpeedIn = 0.f;
		float MinGap = 1e9f, Delta = 0.f, GapS = 0.f;
		bool bOnAxis = false;
	};
	TMap<FName, FAgg> Agg;
	TMap<FName, float> SegE;
	float ExitR = 0.f, OozeMl = 0.f;
	for (int32 I = 0; I < Pc.Num() && I < PR.Num(); ++I)
	{
		const FBRPieceResult& R = PR[I];
		if (!R.bReached)
		{
			continue;
		}
		const FBRChannelPiece& C = Pc[I];
		const float S1 = bStopped ? FMath::Min(C.S1, SEnd) : C.S1;
		if (W.Channel.Num() > 0 && W.Channel.Last().Structure == C.Structure)
		{
			FBRWoundSegment& G = W.Channel.Last();
			G.ExitCm = S1;
			G.PermRadiusCm = FMath::Max(G.PermRadiusCm, R.PermR);
			G.TempRadiusCm = FMath::Max(G.TempRadiusCm, R.TempR);
			G.DepositedJ += R.DepositedJ;
		}
		else
		{
			FBRWoundSegment& G = W.Channel.AddDefaulted_GetRef();
			G.Structure = C.Structure;
			G.Tissue = C.Tissue ? C.Tissue->Class : EBRTissue::Muscle;
			G.EntryCm = C.S0;
			G.ExitCm = S1;
			G.PermRadiusCm = R.PermR;
			G.TempRadiusCm = R.TempR;
			G.DepositedJ = R.DepositedJ;
		}
		FAgg& A = Agg.FindOrAdd(C.Structure);
		A.E += R.DepositedJ;
		A.Vol += R.DamagedVolCm3;
		A.PermR = FMath::Max(A.PermR, R.PermR);
		A.TempR = FMath::Max(A.TempR, R.TempR);
		if (C.S0 < A.S0)
		{
			A.S0 = C.S0;
			A.SpeedIn = R.SpeedIn;
		}
		if (C.Prim != INDEX_NONE)
		{
			A.bOnAxis = true;
			if (A.Prim == INDEX_NONE)
			{
				A.Prim = C.Prim;
			}
		}
		SegE.FindOrAdd(C.Segment) += R.DepositedJ;
		if (bExit && C.S1 >= SkinEnd - 3.f && C.S0 <= SkinEnd)
		{
			ExitR = FMath::Max(ExitR, R.PermR);
		}
		if (C.Tissue && C.Tissue->Class != EBRTissue::Clothing)
		{
			OozeMl += C.Tissue->OozeMlMinCm2 * 2.f * PI * FMath::Max(0.2f, R.PermR) * FMath::Max(0.f, S1 - C.S0);
		}
	}
	W.ExitWoundMm = bExit ? FMath::Max(W.EntryWoundMm, 20.f * ExitR) : 0.f;

	// off-axis: vessels, cord, brain and inelastic organs inside the permanent / torn radius at their closest approach
	for (int32 Pi = 0; Pi < Anatomy.Prims.Num(); ++Pi)
	{
		const FBRAnatPrim& Pr = Anatomy.Prims[Pi];
		const FBRTissueDef& Tis = D.Tissue(Pr.Tissue);
		const bool bCheck = Pr.Role == EBRAnatRole::Vessel || Pr.Role == EBRAnatRole::Cord || Pr.Role == EBRAnatRole::Brain ||
		                    (Pr.Role == EBRAnatRole::Organ && !Pr.Organ.IsNone() && Tis.FailStrain <= 3.f);
		if (!bCheck)
		{
			continue;
		}
		for (const FLeg& L : Legs)
		{
			float Tt = 0.f;
			const float G = Anatomy.Gap(Pi, L.O, L.Dir, L.Len, Tt);
			const float S = L.S0 + Tt;
			if (S > SEnd + 0.5f || G > 30.f)
			{
				continue;
			}
			const FBRProfileSample* Sm = Sim.SampleAt(S);
			if (!Sm)
			{
				continue;
			}
			const float Rd = FMath::Max(Sm->CrushR, FBRBulletSim::TearRadius(Sm->TempR, Tis.FailStrain));
			if (G < Rd)
			{
				FAgg& A = Agg.FindOrAdd(Pr.Id);
				if (G < A.MinGap)
				{
					A.MinGap = G;
					A.GapS = S;
					A.BestPrim = Pi;
				}
				A.Delta = FMath::Max(A.Delta, Rd - G);
				if (A.Prim == INDEX_NONE)
				{
					A.Prim = Pi;
				}
			}
		}
	}

	// 5: outcomes
	FBRWoundOutcome& O = Out.Outcome;
	USkeletalMeshComponent* B = Body;
	auto Opening = [&](float S, FBRBleed& Bl)
	{
		const bool bAtExit = bExit && S > SkinEnd * 0.5f;
		Bl.bAtExit = bAtExit;
		Bl.Bone = bAtExit ? W.ExitBone : W.EntryBone;
		const int32 Bi = B->GetBoneIndex(Bl.Bone);
		const FVector Wp = bAtExit ? ExitW : EntryW;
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
	auto MarkDestroyed = [&W](FName Id, float S, float R, float E, EBRTissue Cls)
	{
		for (FBRWoundSegment& G : W.Channel)
		{
			if (G.Structure == Id)
			{
				G.bDestroyed = true;
				return;
			}
		}
		FBRWoundSegment& G = W.Channel.AddDefaulted_GetRef();   // off-axis damage: zero-length segment at the closest approach
		G.Structure = Id;
		G.Tissue = Cls;
		G.EntryCm = G.ExitCm = S;
		G.PermRadiusCm = R;
		G.DepositedJ = E;
		G.bDestroyed = true;
	};
	auto AddOffAxis = [&W](FName Id, float S, float R, EBRTissue Cls)
	{
		for (const FBRWoundSegment& G : W.Channel)
		{
			if (G.Structure == Id)
			{
				return;
			}
		}
		FBRWoundSegment& G = W.Channel.AddDefaulted_GetRef();
		G.Structure = Id;
		G.Tissue = Cls;
		G.EntryCm = G.ExitCm = S;
		G.PermRadiusCm = R;
	};

	float BrainVol = 0.f, BrainTot = 0.f, BestBoneE = 0.f, BestSeverE = 0.f;
	bool bStem = false, bSkull = false, bBrain = false;
	FName Cord;
	FString Hits;
	for (const TPair<FName, FAgg>& KV : Agg)
	{
		const FAgg& A = KV.Value;
		if (A.Prim == INDEX_NONE)
		{
			continue;
		}
		const int32 Pi = A.BestPrim != INDEX_NONE ? A.BestPrim : A.Prim;
		const FBRAnatPrim& Pr = Anatomy.Prims[Pi];
		const FBRTissueDef& Tis = D.Tissue(Pr.Tissue);
		const float S = A.bOnAxis ? A.S0 : A.GapS;
		switch (Pr.Role)
		{
		case EBRAnatRole::Vessel:
		{
			if (A.BestPrim == INDEX_NONE)
			{
				break;
			}
			const float Rv = Pr.Radius;
			const float Dd = A.MinGap + Rv;                 // channel axis -> vessel centre line
			const float Rdmg = A.MinGap + A.Delta;          // damage radius at that point
			const bool bTrans = Dd + Rv <= Rdmg + 0.05f;
			const float Pen = FMath::Clamp((Rdmg - (Dd - Rv)) / (2.f * Rv), 0.f, 1.f);
			FBRBleed Bl;
			Bl.Vessel = Pr.Id;
			Bl.Kind = Pr.bArtery ? EBRBleedKind::Arterial : EBRBleedKind::Venous;
			Bl.Target = Pr.Target;
			Bl.HoleAreaMm2 = PI * Rv * Rv * (bTrans ? 1.f : Pen) * 100.f;
			Bl.bTransected = bTrans;
			Bl.BaselineFlowMlMin = Pr.FlowMlMin;
			Opening(S, Bl);
			FBRLeakSpec L;
			L.Pressure = Pr.bPulmonary ? EBRLeakPressure::Pulmonary : (Pr.bArtery ? EBRLeakPressure::Arterial : EBRLeakPressure::Venous);
			L.AreaMm2 = Bl.HoleAreaMm2 * (bTrans ? P.TransectedBackBleed : 1.f);
			L.CapMlMin = Pr.FlowMlMin * (Pr.Target == EBRBleedTarget::External ? (bTrans && Pr.bArtery ? P.CapTransectedExternal : P.CapPartial) : P.CapInternal);
			const FBRHemoClass& H = P.HemoOf(Pr.Hemo);
			L.TauS = bTrans ? H.TransectedTauS : H.PartialTauS;
			L.CMin = H.CMin;
			L.Side = SideOf(Pi);
			if (Bl.HoleAreaMm2 > 0.05f)
			{
				AddBleed(Bl, L);
				if (bTrans)
				{
					MarkDestroyed(Pr.Id, S, Rdmg, A.E, Tis.Class);
				}
				else
				{
					AddOffAxis(Pr.Id, S, Rdmg, Tis.Class);
				}
				if (Pr.FlowMlMin >= 1500.f && Bl.HoleAreaMm2 >= 20.f)
				{
					O.bCirculatory = true;   // great vessel: FBI 1989 'heart, aorta, great vessels' tier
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
			MarkDestroyed(Pr.Id, S, A.PermR, A.E, Tis.Class);
			break;
		}
		case EBRAnatRole::Brain:
		{
			const float Adj = A.bOnAxis ? 0.f : PI * A.Delta * A.Delta * FMath::Min(2.f * A.Delta, 6.f);
			const float Vol = A.Vol + Adj;
			if (Pr.Cns == 3)
			{
				bStem = true;
			}
			else
			{
				BrainVol += Vol;
			}
			bBrain = true;
			MarkDestroyed(Pr.Id, S, FMath::Max(A.PermR, A.Delta), A.E, Tis.Class);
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
				Opening(S, Bl);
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
			const float Adj = A.bOnAxis ? 0.f : PI * A.Delta * A.Delta * FMath::Min(2.f * A.Delta, 6.f);
			const float Vol = A.Vol + Adj;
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
			L.Side = SideOf(Pi);
			bool bDestroyed = OrgVol && *OrgVol > 0.f && Vol >= 0.3f * *OrgVol;
			if (OL.bWallHole)
			{
				// heart: a perforating channel destroys the pump (FBI 1989: 10-15 s of O2 left); tangential -> tamponade
				L.Pressure = EBRLeakPressure::Ventricle;
				if (A.bOnAxis && A.PermR >= 0.3f)
				{
					bDestroyed = true;
					O.PumpFactor = FMath::Min(O.PumpFactor, P.PumpDestroyed);
					O.bCirculatory = true;
					Bl.HoleAreaMm2 = 2.f * PI * A.PermR * A.PermR * 100.f;
					Bl.Target = EBRBleedTarget::Thorax;
				}
				else
				{
					O.PumpFactor = FMath::Min(O.PumpFactor, 0.7f);
					Bl.HoleAreaMm2 = PI * FMath::Square(FMath::Max(A.Delta, A.PermR)) * 100.f;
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
				Opening(S, Bl);
				L.AreaMm2 = Bl.HoleAreaMm2;
				AddBleed(Bl, L);
				Hits += FString::Printf(TEXT(" %s(%.0fcm3 %.1fmm2%s)"), *Pr.Id.ToString(), Vol, Bl.HoleAreaMm2, bDestroyed ? TEXT(" DESTROYED") : TEXT(""));
			}
			if (bDestroyed)
			{
				MarkDestroyed(Pr.Id, S, A.PermR, A.E, Tis.Class);
			}
			else if (!A.bOnAxis)
			{
				AddOffAxis(Pr.Id, S, A.Delta, Tis.Class);
			}
			break;
		}
		case EBRAnatRole::Bone:
		{
			if (!A.bOnAxis || A.E <= 0.f)
			{
				break;
			}
			if (Pr.BoneClass == FName(TEXT("skull")))
			{
				bSkull = true;
			}
			const bool bFracture = A.SpeedIn >= D.Bone.FractureMs && A.E >= D.Bone.FractureJ;
			const float Pd = 1.f - FMath::Exp(-A.E / FMath::Max(1.f, Pr.StructJ));
			const bool bLost = bFracture && Rng.FRand() < Pd;
			Hits += FString::Printf(TEXT(" %s(%.0fJ%s)"), *Pr.Id.ToString(), A.E, bLost ? TEXT(" COMMINUTED") : (bFracture ? TEXT(" fractured") : TEXT("")));
			if (!bLost)
			{
				break;
			}
			MarkDestroyed(Pr.Id, S, A.PermR, A.E, Tis.Class);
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
			if (Pr.Structural > 0 && A.E > BestBoneE)
			{
				BestBoneE = A.E;
				W.bStructural = true;
				W.StructuralBone = Pr.Id;
				O.StructuralBone = Pr.Id;
			}
			// GORE gate inputs: nearest authored sever point of a destroyed bone + the segment's deposited energy
			if (const TPair<FName, FName>* Sp = D.Anatomy.SeverPoints.Find(Pr.Segment))
			{
				const float SegJ = SegE.FindRef(Pr.Segment);
				if (SegJ > BestSeverE)
				{
					const FVector Strike = PointAt(A.S0);
					const int32 B0 = B->GetBoneIndex(Sp->Key), B1 = B->GetBoneIndex(Sp->Value);
					const double D0 = B0 != INDEX_NONE ? FVector::Dist(Strike, B->GetBoneTransform(B0).GetLocation()) : 1e9;
					const double D1 = B1 != INDEX_NONE ? FVector::Dist(Strike, B->GetBoneTransform(B1).GetLocation()) : 1e9;
					W.SeverJoint = D0 <= D1 ? Sp->Key : Sp->Value;
					W.SeverEnergyJ = SegJ;
					BestSeverE = SegJ;
				}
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

	// wound-tract ooze (skin, muscle, bone edges): capillary leaks at the entry / exit openings
	if (OozeMl > 0.2f)
	{
		const float Dp = P.CapillaryFrac * P.Map0 * BRVitalsConst::PaPerMmHg;
		const float PerMm2 = P.Cd * 1e-6f * FMath::Sqrt(2.f * Dp / P.BloodRho) * 6e7f;   // mL/min per mm2
		const int32 N = bExit ? 2 : 1;
		for (int32 K = 0; K < N; ++K)
		{
			FBRBleed Bl;
			Bl.Vessel = K == 0 ? FName(TEXT("tract_entry")) : FName(TEXT("tract_exit"));
			Bl.Kind = EBRBleedKind::Capillary;
			Bl.Target = EBRBleedTarget::External;
			Bl.HoleAreaMm2 = OozeMl / N / FMath::Max(1e-3f, PerMm2);
			Bl.BaselineFlowMlMin = 3.f * OozeMl / N;
			Opening(K == 0 ? 0.f : SkinEnd, Bl);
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

	// CNS tiers (FBI 1989: only brain / upper cord are immediate; report tier table)
	O.CordLevel = Cord;
	O.CordRegion = BRWoundCompLocal::CordRegionOf(Cord);
	W.CordLevel = Cord;
	W.bCNS = bBrain || bStem || (!Cord.IsNone() && BRWoundCompLocal::CordOrder(Cord) <= 4);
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
	else if (bSkull && !bStem && Rng.FRand() < P.ConcussionP)
	{
		O.bCnsInstant = O.bUnconscious = true;
		O.WakeAfterS = Rng.FRandRange(P.ConcussionWakeLoS, P.ConcussionWakeHiS);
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

	// psychological stop (FBI 1989), BRL E15 form for its probability
	O.E15J = Sim.E15J;
	O.PsychP = FMath::Clamp(P.PsychK * Resolve * (1.f - FMath::Exp(-P.PsychA * FMath::Pow(FMath::Max(0.f, Sim.E15J), P.PsychN))), 0.f, 1.f);
	O.bPsych = Rng.FRand() < O.PsychP;
	O.PsychDelayS = Rng.FRandRange(P.PsychDelayLoS, P.PsychDelayHiS);
	W.bPsychStop = O.bPsych;

	// response: the bullet continues through (the shot loop needs >= 40 m/s)
	Out.Resp.bHandled = true;
	Out.Resp.bPerforated = bExit && Sim.V >= 40.f;
	Out.Resp.ExitDir = Last.Dir;
	Out.Resp.ExitSpeedMs = bExit ? Sim.V : 0.f;
	Out.Resp.ExitPointCm = ExitW + Last.Dir * 0.5;
	Out.ChannelCm = FMath::Min(SEnd, SkinEnd);
	Out.bValid = true;
	Out.Summary = FString::Printf(TEXT("%s %s %s %.0f m/s -> %s %.0f m/s, %.1f cm, dep %.0f J (E15 %.0f), yaw %d frag %d bone %d defl %d, bleeds %d (%.0f mL/min ooze), cns %d cord %s struct %s psychP %.2f%s%s |%s"),
	                              *W.Weapon.ToString(), *Cart.Id.ToString(), *EntryBone.ToString(), SpeedMs, bExit ? *W.ExitBone.ToString() : TEXT("(stopped)"), W.ExitSpeedMs,
	                              Out.ChannelCm, W.DepositedJ, Sim.E15J, W.bYawed ? 1 : 0, W.bFragmented ? 1 : 0, W.bBoneStrike ? 1 : 0, Sim.Deflections, W.Bleeds.Num(), OozeMl,
	                              W.bCNS ? 1 : 0, *Cord.ToString(), *W.StructuralBone.ToString(), O.PsychP, O.bPsych ? TEXT(" PSYCH") : TEXT(""),
	                              O.bInstantDeath ? TEXT(" INSTANT-DEATH") : (O.bCnsInstant ? TEXT(" CNS-INSTANT") : TEXT("")), *Hits);
	return true;
}

void UBRWoundComponent::Apply(FBRWoundResult& R)
{
	ABRHumanTarget* T = GetTarget();
	if (!T || !R.bValid)
	{
		return;
	}
	R.W.Id = T->NextWoundId++;
	R.W.Time = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	for (FBRLeakSpec& L : R.Outcome.Leaks)
	{
		L.WoundId = R.W.Id;
	}
	FString Ch;
	for (const FBRWoundSegment& G : R.W.Channel)
	{
		Ch += FString::Printf(TEXT(" %s[%.1f-%.1f r%.2f/%.1f %.0fJ%s]"), *G.Structure.ToString(), G.EntryCm, G.ExitCm, G.PermRadiusCm, G.TempRadiusCm, G.DepositedJ,
		                      G.bDestroyed ? TEXT(" X") : TEXT(""));
	}
	UE_LOG(LogBRWound, Log, TEXT("BRWOUND %s #%d %s"), *T->GetName(), R.W.Id, *R.Summary);
	UE_LOG(LogBRWound, Log, TEXT("BRWOUND %s #%d channel:%s"), *T->GetName(), R.W.Id, *Ch);
	for (int32 I = 0; I < R.W.Bleeds.Num(); ++I)
	{
		const FBRBleed& B = R.W.Bleeds[I];
		UE_LOG(LogBRWound, Log, TEXT("BRWOUND %s #%d bleed %s %s -> %s %.1f mm2%s base %.0f mL/min at %s%s"), *T->GetName(), R.W.Id, *B.Vessel.ToString(),
		       BRWoundData::KindName(B.Kind), BRWoundData::TargetName(B.Target), B.HoleAreaMm2, B.bTransected ? TEXT(" transected") : TEXT(""), B.BaselineFlowMlMin,
		       *B.Bone.ToString(), B.bAtExit ? TEXT(" (exit)") : TEXT(" (entry)"));
	}
	// history first: GORE severs from inside OnWound, and HandleSever must see this hit's transected vessels
	History.Add(R.W);
	if (History.Num() > 64)
	{
		History.RemoveAt(0);
	}
	T->PublishWound(R.W);
	if (UBRVitalsComponent* V = GetVitals())
	{
		V->ApplyOutcome(R.Outcome, R.W.Id);
	}
	LastSummary = R.Summary;
}

void UBRWoundComponent::HandleBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS)
{
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body || OverpressureKPa < 5.f)   // below the eardrum threshold (34.5 kPa) and a negligible push
	{
		return;
	}
	const FBRWoundDataSet& D = BRWoundData::Get();
	const FBRPhysioDef& P = D.Phys;
	FRandomStream Rng(static_cast<int32>((TargetSeed ^ (static_cast<uint32>(T->NextWoundId) * 40503u)) & 0x7fffffff));
	const FVector Center = Body->GetBoneIndex(TEXT("spine_03")) != INDEX_NONE ? Body->GetBoneLocation(TEXT("spine_03")) : Body->GetComponentLocation() + FVector(0, 0, 110);
	const FVector Dir = (Center - PosCm).GetSafeNormal();
	const float RangeM = static_cast<float>(FVector::Dist(Center, PosCm) / 100.0);
	// positive-phase duration (triangular pulse): t+ = 2 I / P; short pulses need higher peaks (dog data: ~200 psi at 2 ms vs ~80 psi at
	// 12 ms -> exponent ~0.5): effective long-duration-equivalent pressure
	const float DurMs = OverpressureKPa > 0.f ? 2.f * ImpulsePaS / (OverpressureKPa * 1000.f) * 1000.f : 0.f;
	const float Scale = FMath::Max(1.f, FMath::Pow(P.RefDurationMs / FMath::Max(0.05f, DurMs), P.DurationExp));
	const float Peff = OverpressureKPa / Scale;
	FBRWoundResult R;
	FBRWoundEvent& W = R.W;
	W.Weapon = TEXT("blast");
	W.Cartridge = TEXT("blast");
	W.EntryWorld = W.ExitWorld = Center - Dir * 12.0;
	W.EntryNormal = -Dir;
	W.DirWorld = Dir;
	W.EntryBone = W.ExitBone = TEXT("spine_03");
	W.EntryRefPose = W.ExitRefPose = T->WorldToRefPose(W.EntryBone, W.EntryWorld);
	W.MomentumDepositedNs = Dir * (ImpulsePaS * P.PresentedAreaM2);
	FBRWoundOutcome& O = R.Outcome;
	FString Note;
	// eardrum (National Academies 2014: 34.5 kPa slight chance, 103 kPa 50 %)
	const float PEar = FMath::Clamp(FMath::Loge(FMath::Max(1.f, OverpressureKPa) / P.EardrumThrKPa) / FMath::Loge(P.Eardrum50KPa / P.EardrumThrKPa) * 0.5f, 0.f, 1.f);
	if (Rng.FRand() < PEar)
	{
		Note += TEXT(" eardrum ruptured");
	}
	// primary blast lung (207-276 kPa slight lung damage, 552 kPa 50 % severe): bilateral pulmonary haemorrhage
	if (Peff >= P.LungThrKPa)
	{
		const float Sev = FMath::Clamp(FMath::Loge(Peff / P.LungThrKPa) / FMath::Loge(P.Lung50KPa / P.LungThrKPa), 0.f, 2.f);
		const float Q = FMath::Min(P.LungBleedMax, P.LungBleedAt50 * Sev * Sev);
		const float PerMm2 = P.Cd * 1e-6f * FMath::Sqrt(2.f * P.PulmonaryMmHg * BRVitalsConst::PaPerMmHg / P.BloodRho) * 6e7f;
		for (uint8 Side = 1; Side <= 2; ++Side)
		{
			FBRBleed Bl;
			Bl.Vessel = Side == 1 ? FName(TEXT("lung_l")) : FName(TEXT("lung_r"));
			Bl.Kind = EBRBleedKind::Organ;
			Bl.Target = EBRBleedTarget::Thorax;
			Bl.HoleAreaMm2 = 0.5f * Q / FMath::Max(1e-3f, PerMm2);
			Bl.BaselineFlowMlMin = 2800.f;
			Bl.Bone = W.EntryBone;
			FBRLeakSpec L;
			L.BleedIndex = W.Bleeds.Num();
			L.Vessel = Bl.Vessel;
			L.Kind = Bl.Kind;
			L.Target = Bl.Target;
			L.Side = Side;
			L.Pressure = EBRLeakPressure::Pulmonary;
			L.AreaMm2 = Bl.HoleAreaMm2;
			L.CapMlMin = 0.5f * P.LungBleedMax;
			const FBRHemoClass& H = P.HemoOf(TEXT("lung"));
			L.TauS = H.PartialTauS * 2.f;
			L.CMin = H.CMin;
			W.Bleeds.Add(Bl);
			O.Leaks.Add(L);
		}
		O.bBreathing = true;
		Note += FString::Printf(TEXT(" blast lung severity %.2f (%.0f mL/min)"), Sev, Q);
		const float PLethal = FMath::Clamp(0.5f + 0.5f * FMath::Loge(Peff / P.Lethal50KPa) / FMath::Loge(2.f), 0.f, 1.f);
		if (Rng.FRand() < PLethal)
		{
			O.bCnsInstant = O.bUnconscious = true;
			O.DeathDelayS = Rng.FRandRange(30.f, 300.f);
			Note += TEXT(" LETHAL");
		}
	}
	O.PsychP = P.BlastPsychP * FMath::Clamp(Peff / P.LungThrKPa, 0.f, 1.f);
	O.bPsych = Rng.FRand() < O.PsychP;
	O.PsychDelayS = Rng.FRandRange(P.PsychDelayLoS, P.PsychDelayHiS);
	W.bPsychStop = O.bPsych;
	R.bValid = true;
	R.Summary = FString::Printf(TEXT("blast %.2f kg TNT at %.1f m: %.0f kPa, %.0f Pa s, t+ %.2f ms -> effective %.0f kPa%s psychP %.2f"), TntKg, RangeM, OverpressureKPa,
	                            ImpulsePaS, DurMs, Peff, *Note, O.PsychP);
	Apply(R);

	// fragments (secondary blast injury): Poisson hits on the presented area, each through the integrator
	const FBRCartridgeDef* Frag = D.Cartridges.Find(P.FragmentCartridge);
	if (!Frag || RangeM <= 0.1f)
	{
		return;
	}
	const float Lambda = P.FragmentsPerKg * TntKg * P.PresentedAreaM2 / (4.f * PI * RangeM * RangeM);
	int32 N = 0;
	for (float Acc = -FMath::Loge(FMath::Max(1e-6f, Rng.FRand())); Acc < Lambda && N < P.MaxFragmentHits; Acc -= FMath::Loge(FMath::Max(1e-6f, Rng.FRand())))
	{
		++N;
	}
	const float V = P.FragmentSpeedMs * FMath::Exp(-RangeM / P.FragmentDecayM);
	FVector U, Vv;
	Dir.FindBestAxisVectors(U, Vv);
	for (int32 K = 0; K < N; ++K)
	{
		const FVector Aim = Center + U * Rng.FRandRange(-22.f, 22.f) + FVector(0, 0, Rng.FRandRange(-90.f, 60.f));
		const FVector From = PosCm + FVector(0, 0, 20);
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRWoundFrag), false);
		if (!Body->LineTraceComponent(H, From, From + (Aim - From).GetSafeNormal() * (FVector::Dist(From, Aim) + 80.0), Q))
		{
			continue;
		}
		FBRWoundResult F;
		const FVector FDir = (Aim - From).GetSafeNormal();
		if (ComputeWound(FVector(H.ImpactPoint), FVector(H.ImpactNormal), H.BoneName.IsNone() ? T->NearestBone(FVector(H.ImpactPoint)) : H.BoneName, FDir, V,
		                 Frag->MassKg, *Frag, TEXT("fragment"), Rng.RandHelper(0x7ffffff0), F))
		{
			Apply(F);
		}
	}
}
