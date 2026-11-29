// BRFaceMHFace.cpp — W9 MHEXPR (2026-11-29): the MetaHuman path of UBRFaceComponent (members declared in BRFaceComponent.h,
// W9 MHEXPR block). Gathers the same inputs as the morph path (brain affect / state / look target, vitals, VOICE line +
// clock, test overrides), runs BRFaceMH::FDriver (rig-control space, mh_expr.json) and writes its output into
// UBRMHFaceComponent (W9 MHRIG): SetControl for the CTRL_expressions_* curves, SetMaterialScalar for skin / eyes.
#include "Human/BRFaceComponent.h"

#include "Human/BRFaceMH.h"
#include "Human/BRMHFaceComponent.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRHumanTypes.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRVoiceComponent.h"
#include "Human/BRVitalsComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFaceMHC, Log, All);

namespace BRFaceMHFaceImpl
{
	// the ARKit-52 inputs of UBRMHFaceComponent::SetARKit (zeroed once when this path takes the face over)
	static const TCHAR* GArKit[] = {
		TEXT("browDownLeft"), TEXT("browDownRight"), TEXT("browInnerUp"), TEXT("browOuterUpLeft"), TEXT("browOuterUpRight"), TEXT("cheekPuff"),
		TEXT("cheekSquintLeft"), TEXT("cheekSquintRight"), TEXT("eyeBlinkLeft"), TEXT("eyeBlinkRight"), TEXT("eyeLookDownLeft"),
		TEXT("eyeLookDownRight"), TEXT("eyeLookInLeft"), TEXT("eyeLookInRight"), TEXT("eyeLookOutLeft"), TEXT("eyeLookOutRight"),
		TEXT("eyeLookUpLeft"), TEXT("eyeLookUpRight"), TEXT("eyeSquintLeft"), TEXT("eyeSquintRight"), TEXT("eyeWideLeft"), TEXT("eyeWideRight"),
		TEXT("jawForward"), TEXT("jawLeft"), TEXT("jawOpen"), TEXT("jawRight"), TEXT("mouthClose"), TEXT("mouthDimpleLeft"),
		TEXT("mouthDimpleRight"), TEXT("mouthFrownLeft"), TEXT("mouthFrownRight"), TEXT("mouthFunnel"), TEXT("mouthLeft"),
		TEXT("mouthLowerDownLeft"), TEXT("mouthLowerDownRight"), TEXT("mouthPressLeft"), TEXT("mouthPressRight"), TEXT("mouthPucker"),
		TEXT("mouthRight"), TEXT("mouthRollLower"), TEXT("mouthRollUpper"), TEXT("mouthShrugLower"), TEXT("mouthShrugUpper"),
		TEXT("mouthSmileLeft"), TEXT("mouthSmileRight"), TEXT("mouthStretchLeft"), TEXT("mouthStretchRight"), TEXT("mouthUpperUpLeft"),
		TEXT("mouthUpperUpRight"), TEXT("noseSneerLeft"), TEXT("noseSneerRight"), TEXT("tongueOut")};

	/** Driver output -> MHRIG's component. */
	class FMHSink : public BRFaceMH::ISink
	{
	public:
		explicit FMHSink(UBRMHFaceComponent* InM) : M(InM) {}
		virtual void SetControl(int32 Index, FName Curve, float Value) override
		{
			M->SetControl(Curve, Value);
		}
		virtual void SetScalar(BRFaceMH::EGroup Group, FName Param, float Value) override
		{
			M->SetMaterialScalar(static_cast<EBRMHMat>(static_cast<uint8>(Group)), Param, Value);
		}
		UBRMHFaceComponent* M;
	};

	static float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}
}

USkeletalMeshComponent* UBRFaceComponent::GetActiveFaceMesh() const
{
	if (bMHDrive)
	{
		if (const UBRMHFaceComponent* M = MHFace.Get())
		{
			if (USkeletalMeshComponent* F = M->GetFaceMesh())
			{
				return F;
			}
		}
	}
	return FaceMesh.Get();
}

float UBRFaceComponent::GetMHControl(FName Control) const
{
	const int32 I = BRFaceMH::ControlIndex(Control.ToString());
	return MHDriver.IsValid() && I != INDEX_NONE ? MHDriver->GetControl(I) : 0.f;
}

void UBRFaceComponent::SetMHControlOverride(FName Control, float Value)
{
	if (Value <= -2.f)
	{
		MHControlOverrides.Reset();
		return;
	}
	const int32 I = BRFaceMH::ControlIndex(Control.ToString());
	if (I == INDEX_NONE)
	{
		UE_LOG(LogBRFaceMHC, Warning, TEXT("BRFACEMH: unknown control %s"), *Control.ToString());
		return;
	}
	if (Value < 0.f)
	{
		MHControlOverrides.Remove(I);
	}
	else
	{
		MHControlOverrides.Add(I, FMath::Clamp(Value, 0.f, 1.f));
	}
}

void UBRFaceComponent::SetMHSkinOverride(FName State, float Value)
{
	if (Value <= -2.f)
	{
		MHSkinOverrides.Reset();
	}
	else if (Value < 0.f)
	{
		MHSkinOverrides.Remove(State);
	}
	else
	{
		MHSkinOverrides.Add(State, Value);
	}
}

FString UBRFaceComponent::DescribeMH() const
{
	if (!MHDriver.IsValid())
	{
		return FString::Printf(TEXT("mh: not driving (mhface %s)"), MHFace.IsValid() ? (MHFace->IsActive() ? TEXT("active") : TEXT("inactive")) : TEXT("none"));
	}
	const BRFaceMH::FState& S = MHDriver->GetState();
	// read back from the face's material instances: does the material carry the parameter (MHGORE's / the MetaHuman eye's)?
	FString Mat;
	if (const UBRMHFaceComponent* M = MHFace.Get())
	{
		auto ReadBack = [M](EBRMHMat G, const TCHAR* P) -> FString
		{
			TArray<UMaterialInstanceDynamic*> Mids;
			M->GetMaterials(G, Mids);
			float V = 0.f;
			FHashedMaterialParameterInfo Info{FName(P)};
			return Mids.Num() > 0 && Mids[0] && Mids[0]->GetScalarParameterValue(Info, V) ? FString::Printf(TEXT("%.2f"), V) : FString(TEXT("n/a"));
		};
		Mat = FString::Printf(TEXT(" | mat BR_Pallor=%s BR_Flush=%s BR_TearL=%s BR_EyeRed=%s PupilDilation=%s"), *ReadBack(EBRMHMat::Skin, TEXT("BR_Pallor")),
		                      *ReadBack(EBRMHMat::Skin, TEXT("BR_Flush")), *ReadBack(EBRMHMat::Skin, TEXT("BR_TearL")), *ReadBack(EBRMHMat::Eyes, TEXT("BR_EyeRed")),
		                      *ReadBack(EBRMHMat::Eyes, TEXT("Pupil Dilation")));
	}
	return Mat + FString::Printf(TEXT(" mh: top=%s chan:%s | pallor %.2f cyan %.2f flush %.2f sweat %.2f tears %.2f/%.2f eyeRed %.2f pupil %.2fmm | cry %.2f distress %.2f breath %.0f/min talk %d | blinks %d sacc %d swallows %d sobs %d micro %d writes %d | ctl:%s"),
	                       *S.TopChannel.ToString(), *MHDriver->DescribeChannels(), S.Pallor, S.Cyanosis, S.Flush, S.Sweat, S.TearL, S.TearR, S.EyeRed, S.PupilMm,
	                       S.Crying, S.Distress, S.BreathRate, S.bTalking ? 1 : 0, S.Blinks, S.Saccades, S.Swallows, S.Sobs, S.Micro, S.LastWrites,
	                       *MHDriver->TopControls(10));
}

void UBRFaceComponent::TraceMH(float Seconds)
{
	MHTraceUntil = (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0) + FMath::Max(0.f, Seconds);
}

void UBRFaceComponent::RefreshMHEyeRefs()
{
	ABRHumanTarget* H = Human.Get();
	UBRMHFaceComponent* M = MHFace.Get();
	USkeletalMeshComponent* MF = M ? M->GetFaceMesh() : nullptr;
	if (!H || !MF)
	{
		return;
	}
	static const FName EL(TEXT("FACIAL_L_Eye")), ER(TEXT("FACIAL_R_Eye"));
	if (MF->GetBoneIndex(EL) == INDEX_NONE || MF->GetBoneIndex(ER) == INDEX_NONE)
	{
		return;
	}
	const FVector L = H->WorldToRefPose(TEXT("head"), MF->GetSocketLocation(EL));
	const FVector R = H->WorldToRefPose(TEXT("head"), MF->GetSocketLocation(ER));
	// sanity: two eyes 4.5-8 cm apart, near the old eye centres (the MetaHuman face is fitted to the same head)
	const double Sep = FVector::Dist(L, R);
	const FVector Mid0 = 0.5 * (EyeRefL + EyeRefR);
	if (Sep > 4.5 && Sep < 8.0 && (EyeRefL.IsNearlyZero() || FVector::Dist(0.5 * (L + R), Mid0) < 8.0))
	{
		EyeRefL = L;
		EyeRefR = R;
	}
	UE_LOG(LogBRFaceMHC, Log, TEXT("BRFACEMH %s: eye refs from the MetaHuman joints L %s R %s (sep %.2f cm) -> using L %s R %s"), *H->GetName(),
	       *L.ToCompactString(), *R.ToCompactString(), Sep, *EyeRefL.ToCompactString(), *EyeRefR.ToCompactString());
}

bool UBRFaceComponent::CheckMH()
{
	using namespace BRFaceMHFaceImpl;
	if (!bMHSearched)
	{
		if (ABRHumanTarget* H = Human.Get())
		{
			MHFace = H->FindComponentByClass<UBRMHFaceComponent>();
		}
		bMHSearched = true;
	}
	UBRMHFaceComponent* M = MHFace.Get();
	const bool bNow = M && M->IsActive() && M->GetFaceMesh() && BRFaceMH::IsEnabled();
	if (bNow && !bMHDrive)
	{
		ABRHumanTarget* H = Human.Get();
		if (!MHDriver.IsValid())
		{
			MHDriver = MakeShared<BRFaceMH::FDriver>();
		}
		MHDriver->Init(static_cast<uint32>(GetTypeHash(GetOwner() ? GetOwner()->GetName() : GetName())) ^ 0x3C6EF372u);
		for (const TCHAR* U : GArKit)
		{
			M->SetARKit(FName(U), 0.f);   // MHRIG's temporary ARKit bridge may have left values
		}
		USkeletalMeshComponent* MF = M->GetFaceMesh();
		MF->PrimaryComponentTick.AddPrerequisite(this, PrimaryComponentTick);   // controls before the face evaluates
		if (H)
		{
			MHVitals = H->FindComponentByClass<UBRVitalsComponent>();
		}
		bMHDrive = true;
		RefreshMHEyeRefs();
		MHEyeRefAt = (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0) + 1.0;   // once more when the face has a real pose
		LastUpdate = -1.0;
		const TArray<FString>& Warn = BRFaceMH::ConfigWarnings();
		UE_LOG(LogBRFaceMHC, Log, TEXT("BRFACEMH %s: driving the MetaHuman face %s directly (%d rig controls, mh_expr.json warnings %d)"),
		       H ? *H->GetName() : TEXT("?"), MF->GetSkeletalMeshAsset() ? *MF->GetSkeletalMeshAsset()->GetName() : TEXT("?"), BRFaceMH::NumControls(), Warn.Num());
	}
	else if (!bNow && bMHDrive)
	{
		if (M && MHDriver.IsValid())
		{
			FMHSink Sink(M);
			MHDriver->ReleaseAll(Sink);
		}
		bMHDrive = false;
		LastUpdate = -1.0;
		UE_LOG(LogBRFaceMHC, Log, TEXT("BRFACEMH %s: MetaHuman face inactive -> morph path"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
	}
	return bMHDrive;
}

void UBRFaceComponent::UpdateFaceMH(float Dt, float DistM)
{
	using namespace BRFaceMHFaceImpl;
	UBRMHFaceComponent* M = MHFace.Get();
	ABRHumanTarget* H = Human.Get();
	if (!M || !H || !MHDriver.IsValid())
	{
		return;
	}
	UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	if (MHEyeRefAt > 0.0 && Now >= MHEyeRefAt)
	{
		MHEyeRefAt = -1.0;
		RefreshMHEyeRefs();
	}
	float FbWoundPain = 0.85f, FbPainDecayS = 25.f, FbShockOnHit = 1.f, FbShockDecayS = 0.6f;
	BRFaceMH::GetFallback(FbWoundPain, FbPainDecayS, FbShockOnHit, FbShockDecayS);

	// ── inputs (as the morph path): brain affect / state / look target, vitals fallback, overrides ──
	BRFaceMH::FInputs In;
	In.Now = Now;
	In.DistM = DistM;
	FBRHumanAffect A;
	EBRHumanState State = EBRHumanState::Calm;
	FVector LookWorld = FVector::ZeroVector;
	bool bBrainLive = false;
	if (const UBRHumanBrainComponent* B = Brain.Get())
	{
		A = B->GetAffect();
		State = B->GetState();
		LookWorld = B->GetLookTarget();
		bBrainLive = !LookWorld.IsNearlyZero() || State != EBRHumanState::Calm || A.Fear > 0.f || A.Pain > 0.f || A.Shock > 0.f || A.Exertion > 0.f;
	}
	FallbackPain *= FMath::Exp(-Dt / FMath::Max(0.1f, FbPainDecayS));
	FallbackShock *= FMath::Exp(-Dt / FMath::Max(0.05f, FbShockDecayS));
	if (!bBrainLive)
	{
		A.Pain = FMath::Max(A.Pain, FallbackPain);
		A.Shock = FMath::Max(A.Shock, FallbackShock);
		A.Fear = FMath::Max(A.Fear, FallbackPain * 0.5f);
	}
	float VitalsConsc = 1.f;
	switch (H->Vitals.State)
	{
	case EBRConsciousness::Impaired: VitalsConsc = 0.6f; break;
	case EBRConsciousness::Unconscious: VitalsConsc = 0.08f; break;
	case EBRConsciousness::Dead: VitalsConsc = 0.f; break;
	default: break;
	}
	const bool bDead = bDeadLatched || H->Vitals.State == EBRConsciousness::Dead || State == EBRHumanState::Dead;
	const bool bUnconscious = !bDead && (H->Vitals.State == EBRConsciousness::Unconscious || State == EBRHumanState::Unconscious);
	if (bDead && !bDeadLatched)
	{
		HandleDeath();
	}
	float Consc = FMath::Min(A.Consciousness, VitalsConsc);
	if (bAffectOverride)
	{
		const float U = Smooth01(static_cast<float>((Now - OverrideSince) / OverrideBlendS));
		A.Fear = FMath::Lerp(A.Fear, OverrideAffect.Fear, U);
		A.Pain = FMath::Lerp(A.Pain, OverrideAffect.Pain, U);
		A.Anger = FMath::Lerp(A.Anger, OverrideAffect.Anger, U);
		A.Shock = FMath::Lerp(A.Shock, OverrideAffect.Shock, U);
		A.Exertion = FMath::Lerp(A.Exertion, OverrideAffect.Exertion, U);
		Consc = FMath::Lerp(Consc, OverrideAffect.Consciousness, U);
	}
	In.Affect = A;
	In.State = State;
	In.Consciousness = Consc;
	In.bDead = bDead && !bAffectOverride;
	In.bUnconscious = bUnconscious && !bAffectOverride;
	In.bCnsDeath = bCnsDeath;
	In.bAffectOverride = bAffectOverride;
	In.ExprOverride = ExprOverride;
	In.ExprOverrideK = ExprOverrideK;
	In.OverrideBlendS = OverrideBlendS;
	// vitals
	In.BloodLossFrac = FMath::Clamp(1.f - H->Vitals.BloodVolumeMl / FMath::Max(1.f, H->Vitals.BloodVolume0Ml), 0.f, 1.f);
	In.ShockClass = H->Vitals.ShockClass;
	In.HeartRate = H->Vitals.HeartRate;
	if (const UBRVitalsComponent* V = MHVitals.Get())
	{
		const FBRPhysioState& P = V->GetPhys();
		In.HypoxiaFrac = P.Hyp / FMath::Max(1.f, P.O2Reserve);
		In.bBreathingCompromised = P.bBreathing;
		In.bArrest = P.bArrest;
	}
	In.DeathTime = bDeadLatched ? DeathAt : -1.0;
	In.LastWoundAt = LastWoundAt;
	In.LastWoundSeverity = LastWoundSeverity;

	// gaze target -> per-eye directions in the head frame (same math as the morph path; eye centres from the MH joints)
	const bool bAwake = !In.bDead && !In.bUnconscious;
	if (bAwake)
	{
		const FVector LW = bLookOverride ? LookOverride : LookWorld;
		if (!LW.IsNearlyZero())
		{
			auto EyeAngles = [](const FVector& D) -> FVector2D
			{
				const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(D.X), static_cast<float>(FMath::Max(1.0, D.Y))));
				const float Pitch = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(D.Z), static_cast<float>(FMath::Sqrt(D.X * D.X + D.Y * D.Y))));
				return FVector2D(Yaw, Pitch);
			};
			static const FName HeadBone(TEXT("head"));
			const FVector P = H->WorldToRefPose(HeadBone, LW);
			In.bLookTarget = true;
			In.DesL = EyeAngles(P - EyeRefL);
			In.DesR = EyeAngles(P - EyeRefR);
			In.TargetDistCm = static_cast<float>(FVector::Dist(P, 0.5 * (EyeRefL + EyeRefR)));
		}
	}

	// voice line + VOICE's audio clock
	bTalking = false;
	if (bLineActive)
	{
		float Tl = static_cast<float>(Now - LineStart);
		if (const UBRVoiceComponent* V = Voice.Get())
		{
			if (V->IsSpeaking() && V->GetCurrentLine().LineId == CurLine.LineId && !CurLine.LineId.IsNone())
			{
				const float Pt = V->GetPlaybackTime();
				if (Pt >= 0.f)
				{
					Tl = Pt;
				}
			}
		}
		if (Tl > CurLine.DurationS + 0.2f || In.bDead || (!bAwake && CurLine.bVerbal))
		{
			bLineActive = false;
		}
		else
		{
			In.Line = &CurLine;
			In.LineT = Tl;
			In.bLineActive = true;
			bTalking = CurLine.bVerbal && CurLine.Visemes.Num() > 0;
		}
	}
	In.ControlOverrides = &MHControlOverrides;
	In.SkinOverrides = &MHSkinOverrides;

	FMHSink Sink(M);
	MHDriver->Update(In, Dt, Sink);
	const BRFaceMH::FState& S = MHDriver->GetState();
	if (Now <= MHTraceUntil)
	{
		auto G = [this](const TCHAR* N) { return MHDriver->GetControl(BRFaceMH::ControlIndex(N)); };
		int32 Vis = -1;
		if (In.Line)
		{
			for (const FBRViseme& K : In.Line->Visemes)
			{
				if (K.TimeS <= In.LineT) { Vis = K.Viseme; }
			}
		}
		UE_LOG(LogBRFaceMHC, Log, TEXT("BRFACEMH TRACE %s t=%.3f line=%s lt=%.3f vis=%d jaw=%.3f close=%.3f purse=%.3f funnel=%.3f stretch=%.3f lowerDn=%.3f upperUp=%.3f ldBite=%.3f tongueTip=%.3f browIn=%.3f blink=%.3f chin=%.3f cry=%.2f"),
		       *H->GetName(), Now, In.Line ? *In.Line->LineId.ToString() : TEXT("-"), In.LineT, Vis, G(TEXT("jawOpen")), G(TEXT("mouthLipsTogetherUL")),
		       G(TEXT("mouthLipsPurseUL")), G(TEXT("mouthFunnelUL")), G(TEXT("mouthStretchL")), G(TEXT("mouthLowerLipDepressL")), G(TEXT("mouthUpperLipRaiseL")),
		       G(TEXT("mouthLowerLipBiteL")), G(TEXT("tongueTipUp")), G(TEXT("browRaiseInL")), G(TEXT("eyeBlinkL")), G(TEXT("jawChinRaiseDL")), S.Crying);
	}
	GazeCur = S.Gaze;
	GazeOverflowDeg = S.GazeOverflowDeg;
}
