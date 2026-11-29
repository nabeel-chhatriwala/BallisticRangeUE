// BRMeleeSwing.cpp -- W7 MELEE: swing dynamics, edge sweep, contact -> FBRBladeCut dispatch.
//
// Biomechanics (sources):
//  * Reaching / cutting paths are minimum-jerk (Flash & Hogan 1985, J Neurosci 5:1688); the joints are torque-limited servos
//    (arm: shoulder pivot angle beta; wrist: blade angle alpha), so peak speed emerges from torque / inertia, not a canned clip.
//  * Typical edge-tip speeds of trained sword cuts are ~20-30 m/s (iaido / kendo cuts and shinai tip speeds measured with
//    motion capture are 15-25 m/s; katana test-cut tip speed ~25 m/s is the figure used for energy: mass 1.2 kg, I ~ 0.05 kg m2
//    about the COM, arms ~ 3 kg effective). Logged per cut (br.melee.Status / BRMELEE lines).
#include "Melee/BRMeleeComponent.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Human/BRWoundComponent.h"
#include "Weapon/BRArmsComponent.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Materials/MaterialInstanceDynamic.h"
#if __has_include("Human/BRSliceComponent.h")
#include "Human/BRSliceComponent.h"
#define BR_HAVE_SLICE 1
#else
#define BR_HAVE_SLICE 0
#endif

DEFINE_LOG_CATEGORY_STATIC(LogBRMeleeSwing, Log, All);

namespace
{
	inline float MinJerk(float T) { T = FMath::Clamp(T, 0.f, 1.f); return T * T * T * (10.f - 15.f * T + 6.f * T * T); }
	inline float MinJerkD(float T) { T = FMath::Clamp(T, 0.f, 1.f); return 30.f * T * T * (1.f - 2.f * T + T * T); }
	inline float Rad(float D) { return FMath::DegreesToRadians(D); }
}

static float GMeleeKp = 200.f, GMeleeKd = 26.f;   // servo gains set by the caller per phase

void UBRMeleeComponent::StepDof(FDof& D, float AccMax, float H)
{
	float A = GMeleeKp * (D.Target - D.X) + GMeleeKd * (D.TargetV - D.V);
	A = FMath::Clamp(A, -AccMax, AccMax);
	D.V += A * H;
	D.X += D.V * H;
}
UBRMeleeComponent::FPose UBRMeleeComponent::StancePose() const
{
	FPose P;
	P.Beta = StanceBeta; P.Alpha = StanceAlpha; P.Psi = 0.f; P.Rh = StanceRh;
	return P;
}

UBRMeleeComponent::FPose UBRMeleeComponent::StancePoseCant() const
{
	FPose P = StancePose();
	P.Roll = StanceRoll;   // the blade is canted about its axis so the flat (hamon) faces the eye
	return P;
}

void UBRMeleeComponent::ComputeDraw(float U, FTransform& OutSword, FTransform& OutSaya) const
{
	// camera space. The saya sits on the left hip, koiguchi forward, kojiri behind and up; the blade lies inside it.
	const FVector K(8.f, -22.f, -64.f);
	const FVector Back = FVector(-0.966f, 0.f, 0.259f), Up = FVector(0.259f, 0.f, 0.966f);
	const FQuat RotRest = FRotationMatrix::MakeFromXZ(Back, Up).ToQuat();
	const auto Sm = [](float T) { T = FMath::Clamp(T, 0.f, 1.f); return T * T * (3.f - 2.f * T); };
	const float U1 = Sm(U / 0.5f), U2 = Sm((U - 0.45f) / 0.55f);
	const FVector Pull = -Back * 30.f * U1;                // the sword leaves forward along its own axis
	const FTransform SwordRest(RotRest, K + Pull);
	FVector F, R, Uv, Pv;
	AimFrame(F, R, Uv, Pv);
	const FPose Q = StancePoseCant();
	const FTransform StanceCam = ComputeSword(Q, F, R, Uv, Pv).GetRelativeTransform(Cam()->GetComponentTransform());
	OutSword = FTransform(FQuat::Slerp(SwordRest.GetRotation(), StanceCam.GetRotation(), U2), FMath::Lerp(SwordRest.GetLocation(), StanceCam.GetLocation(), U2));
	OutSaya = FTransform(RotRest, K + Back * (42.f * U1 * (1.f - U2)));
}

UBRMeleeComponent::FPose UBRMeleeComponent::GuardPose() const
{
	FPose P;
	P.Beta = 8.f; P.Alpha = 55.f; P.Psi = -28.f; P.Rh = 44.f;
	return P;
}

UBRMeleeComponent::FPose UBRMeleeComponent::CurPose() const
{
	FPose P;
	P.Beta = FMath::RadiansToDegrees(Beta.X); P.Alpha = FMath::RadiansToDegrees(Alpha.X); P.Psi = FMath::RadiansToDegrees(Psi.X);
	P.Rh = Rh.X; P.Roll = FMath::RadiansToDegrees(Roll.X);
	P.Side = -StanceBladeYaw * StanceBlend;   // blade yawed toward the upper left in the guard
	return P;
}

void UBRMeleeComponent::AimFrame(FVector& F, FVector& R, FVector& U, FVector& PivotW) const
{
	const UCameraComponent* C = Cam();
	FRotator Rot = C ? C->GetComponentRotation() : FRotator::ZeroRotator;
	Rot.Roll = 0.f;
	PivotW = (C ? C->GetComponentLocation() : FVector::ZeroVector) + Rot.RotateVector(PivotCm + FVector(0.f, StancePivotY, 0.f));
	const float CutYaw = FMath::RadiansToDegrees(FMath::Atan2(StancePivotY, 90.f));   // the cut plane crosses the aim line ~90 cm out
	Rot.Yaw += YawOfs - FMath::Lerp(CutYaw, StanceYaw, StanceBlend);
	Rot.Pitch += PitchOfs;
	const FRotationMatrix M(Rot);
	F = M.GetScaledAxis(EAxis::X);
	R = M.GetScaledAxis(EAxis::Y);
	U = M.GetScaledAxis(EAxis::Z);
}

FTransform UBRMeleeComponent::ComputeSword(const FPose& Q, const FVector& F, const FVector& R, const FVector& U, const FVector& PivotW) const
{
	const float PsiR = Rad(Q.Psi), B = Rad(Q.Beta), A = Rad(Q.Alpha), Rl = Rad(Q.Roll);
	const FVector P2 = FMath::Cos(PsiR) * U + FMath::Sin(PsiR) * R;
	const FVector Hand = PivotW + (FMath::Cos(B) * F + FMath::Sin(B) * P2) * Q.Rh;
	const FVector X = FMath::Cos(A) * F + FMath::Sin(A) * P2;
	const FVector N = -FMath::Sin(A) * F + FMath::Cos(A) * P2;
	// spine direction = +N (blade moving toward -N, i.e. the angle decreasing) at roll 0; roll 180 deg flips it
	const FVector Z = (N * FMath::Cos(Rl) + FVector::CrossProduct(X, N) * FMath::Sin(Rl)).GetSafeNormal();
	FVector Xo = X, Zo = Z;
	if (FMath::Abs(Q.Side) > 0.01f)
	{
		const FQuat Yq(U, Rad(Q.Side));
		Xo = Yq.RotateVector(X); Zo = Yq.RotateVector(Z);
	}
	const FQuat Rot = FRotationMatrix::MakeFromXZ(Xo, Zo).ToQuat();
	return FTransform(Rot, Hand - Rot.RotateVector(GripRightCm));
}

void UBRMeleeComponent::MakePlan(EBRCutKind K, float Side, float Power, FSwingPlan& P) const
{
	P = FSwingPlan();
	P.Kind = K;
	P.Power = Power;
	const float Fatigue = 0.7f + 0.3f * Stamina;
	P.Dur = FMath::Lerp(0.44f, 0.18f, Power * Fatigue);
	switch (K)
	{
	case EBRCutKind::Shomen:  P.Psi = 0.f;            P.Beta0 = 50.f; P.Beta1 = -35.f; P.Wrist0 = 18.f;  P.Wrist1 = 12.f;  P.Rh0 = 40.f; P.Rh1 = 53.f; P.Dir = -1.f; break;
	case EBRCutKind::Kesa:    P.Psi = 40.f * Side;    P.Beta0 = 45.f; P.Beta1 = -30.f; P.Wrist0 = 18.f;  P.Wrist1 = 10.f;  P.Rh0 = 40.f; P.Rh1 = 53.f; P.Dir = -1.f; break;
	case EBRCutKind::Yoko:    P.Psi = 90.f * Side;    P.Beta0 = 45.f; P.Beta1 = -40.f; P.Wrist0 = 18.f;  P.Wrist1 = 8.f;   P.Rh0 = 42.f; P.Rh1 = 54.f; P.Dir = -1.f; break;
	case EBRCutKind::KiriAge: P.Psi = -35.f * Side;   P.Beta0 = -45.f; P.Beta1 = 60.f; P.Wrist0 = -18.f; P.Wrist1 = -10.f; P.Rh0 = 40.f; P.Rh1 = 52.f; P.Dir = 1.f; break;
	case EBRCutKind::Tsuki:   P.Psi = 0.f;            P.Beta0 = -6.f; P.Beta1 = -6.f;  P.Wrist0 = 16.f;  P.Wrist1 = 14.f;  P.Rh0 = 28.f; P.Rh1 = 88.f; P.Dir = -1.f; P.Dur = FMath::Lerp(0.30f, 0.15f, Power * Fatigue); break;
	}
}

void UBRMeleeComponent::Plan_FromMouse(FSwingPlan& P, bool bTsuki) const
{
	const float Pw = FMath::Clamp(HoldT / 0.7f, 0.25f, 1.f);
	if (bTsuki) { MakePlan(EBRCutKind::Tsuki, 1.f, Pw, P); return; }
	const float M = static_cast<float>(Mouse.Size());
	if (M < 12.f) { MakePlan(EBRCutKind::Shomen, 1.f, Pw, P); return; }
	const float A = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(Mouse.Y), static_cast<float>(Mouse.X)));
	if (A >= 65.f && A <= 115.f) { MakePlan(EBRCutKind::Shomen, 1.f, Pw, P); }
	else if (A >= 20.f && A < 65.f) { MakePlan(EBRCutKind::Kesa, 1.f, Pw, P); }
	else if (A > 115.f && A <= 160.f) { MakePlan(EBRCutKind::Kesa, -1.f, Pw, P); }
	else if (FMath::Abs(A) < 20.f) { MakePlan(EBRCutKind::Yoko, 1.f, Pw, P); }
	else if (FMath::Abs(A) > 160.f) { MakePlan(EBRCutKind::Yoko, -1.f, Pw, P); }
	else { MakePlan(EBRCutKind::KiriAge, (A > -70.f && A < -20.f) ? 1.f : ((A < -110.f && A > -160.f) ? -1.f : 0.f), Pw, P); }
}

bool UBRMeleeComponent::ScriptedSwing(EBRCutKind Kind, float Power, float YawDeg, float PitchDeg, int32 Side, float RollDeg)
{
	if (!bEquipped || (Phase != EBRMeleePhase::Ready && Phase != EBRMeleePhase::Recover && Phase != EBRMeleePhase::Guard))
	{
		return false;
	}
	YawOfs = YawDeg;
	PitchOfs = PitchDeg;
	RollOfs = RollDeg;
	bScripted = true;
	FSwingPlan P;
	MakePlan(Kind, static_cast<float>(Side), FMath::Clamp(Power, 0.05f, 1.f), P);
	// jump to the wind-up pose (a scripted swing has no human wind-up)
	Plan = P;
	Beta.X = Rad(P.Beta0); Alpha.X = Rad(P.Beta0 + P.Wrist0); Beta.V = Alpha.V = 0.f;
	Rh.X = P.Rh0; Psi.X = Rad(P.Psi); Roll.X = (P.Dir > 0.f ? PI : 0.f) + Rad(RollOfs);
	HitThisSwing.Reset();
	StartSwing(P);
	return true;
}

void UBRMeleeComponent::ReleaseCut()
{
	FSwingPlan P;
	if (HoldT < 0.28f)
	{
		// CLICK = slash. Direction from the mouse motion of the last ~0.15 s; none: alternate the diagonals (kesa / gyaku-kesa)
		const double Now2 = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		FVector2D M2 = FVector2D::ZeroVector;
		for (const FLookSample& S : LookHist) { if (Now2 - S.T <= 0.15) { M2 += S.D; } }
		const float Pw = 1.0f;
		if (M2.Size() < 6.f)
		{
			MakePlan(EBRCutKind::Kesa, ClickSide, Pw, P);
			ClickSide = -ClickSide;
		}
		else
		{
			// the cut goes the way the mouse moved: down = shomen, sideways = yoko toward that side, up = rising cut
			const float A = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(M2.Y), static_cast<float>(M2.X)));
			if (A <= -65.f && A >= -115.f) { MakePlan(EBRCutKind::Shomen, 1.f, Pw, P); }
			else if (A > -65.f && A < -20.f) { MakePlan(EBRCutKind::Kesa, -1.f, Pw, P); }
			else if (A <= -115.f && A > -160.f) { MakePlan(EBRCutKind::Kesa, 1.f, Pw, P); }
			else if (FMath::Abs(A) <= 20.f) { MakePlan(EBRCutKind::Yoko, -1.f, Pw, P); }
			else if (FMath::Abs(A) >= 160.f) { MakePlan(EBRCutKind::Yoko, 1.f, Pw, P); }
			else if (A > 20.f && A < 65.f) { MakePlan(EBRCutKind::KiriAge, -1.f, Pw, P); }
			else if (A >= 65.f && A <= 115.f) { MakePlan(EBRCutKind::KiriAge, 0.f, Pw, P); }
			else { MakePlan(EBRCutKind::KiriAge, 1.f, Pw, P); }
		}
		// a click has no wind-up time: bring the joints most of the way to the start of the arc
		Beta.X = FMath::Lerp(Beta.X, Rad(P.Beta0), 0.7f); Alpha.X = FMath::Lerp(Alpha.X, Rad(P.Beta0 + P.Wrist0), 0.7f);
		Beta.V = Alpha.V = 0.f;
		Psi.X = FMath::Lerp(Psi.X, Rad(P.Psi), 0.7f); Rh.X = FMath::Lerp(Rh.X, P.Rh0, 0.7f);
	}
	else
	{
		Plan_FromMouse(P, false);   // held: the aimed directional cut
	}
	bScripted = false;
	YawOfs = PitchOfs = RollOfs = 0.f;
	StartSwing(P);
}

void UBRMeleeComponent::StartSwing(const FSwingPlan& P)
{
	if (P.Kind == EBRCutKind::Tsuki)
	{
		// the joints go most of the way to the start of the thrust first (no violent snap from the guard into the path)
		Beta.X = FMath::Lerp(Beta.X, Rad(P.Beta0), 0.8f); Alpha.X = FMath::Lerp(Alpha.X, Rad(P.Beta0 + P.Wrist0), 0.8f);
		Beta.V = Alpha.V = 0.f; Rh.X = FMath::Lerp(Rh.X, P.Rh0, 0.8f);
	}
	Plan = P;
	Phase = EBRMeleePhase::Cutting;
	PhaseT = 0.f;
	SwingT = 0.f;
	SwingScale = 1.f;
	SwingEnergyUsed = 0.f;
	PeakTipSpeed = 0.f;
	bHavePrev = false;
	bWhooshed = false;
	HitThisSwing.Reset();
	HitActors.Reset();
	Stamina = FMath::Max(0.f, Stamina - StaminaCostCut * (0.5f + P.Power) * (P.Kind == EBRCutKind::Tsuki ? 0.6f : 1.f));
}

void UBRMeleeComponent::StepPhase(float Dt)
{
	PhaseT += Dt;
	switch (Phase)
	{
	case EBRMeleePhase::Drawing: if (PhaseT > 0.8f) { Phase = EBRMeleePhase::Ready; PhaseT = 0.f; } break;
	case EBRMeleePhase::Sheathing: if (PhaseT > 0.7f) { SetEquipped(false); } break;
	case EBRMeleePhase::Winding: HoldT += Dt; Stamina = FMath::Max(0.f, Stamina - StaminaDrainWind * Dt); break;
	case EBRMeleePhase::Recover: if (PhaseT > 0.45f) { Phase = bRmb ? EBRMeleePhase::Guard : EBRMeleePhase::Ready; PhaseT = 0.f; } break;
	default: break;
	}
	if (Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Drawing)
	{
		Stamina = FMath::Min(1.f, Stamina + StaminaRegen * Dt);
	}
	else if (Phase == EBRMeleePhase::Recover || Phase == EBRMeleePhase::Guard)
	{
		Stamina = FMath::Min(1.f, Stamina + 0.5f * StaminaRegen * Dt);
	}
}

void UBRMeleeComponent::TickComponent(float Dt, ELevelTick Type, FActorComponentTickFunction* Fn)
{
	Super::TickComponent(Dt, Type, Fn);
	if (!bEquipped || Dt <= 0.f || !Katana || !Cam())
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	LoadConfig();
	Dt = FMath::Min(Dt, 0.1f);
	StepPhase(Dt);
	if (!bEquipped) { return; }
	{
		const bool bStanceLike = Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Drawing || Phase == EBRMeleePhase::Sheathing || Phase == EBRMeleePhase::Recover || Phase == EBRMeleePhase::Guard;
		StanceBlend += ((bStanceLike ? 1.f : 0.f) - StanceBlend) * (1.f - FMath::Exp(-7.f * Dt));
	}
	const bool bCutting = Phase == EBRMeleePhase::Cutting;
	const int32 N = bCutting ? FMath::Clamp(FMath::CeilToInt(Dt * 720.f), 1, 24) : 1;
	const float H = Dt / N;
	FVector F, R, U, Pv;
	for (int32 I = 0; I < N; ++I)
	{
		// targets
		FPose T;
		float Kp = 200.f, Kd = 26.f;
		bool bPath = false;
		switch (Phase)
		{
		case EBRMeleePhase::Winding:
		{
			FSwingPlan P;
			Plan_FromMouse(P, false);
			Plan = P;
			T.Beta = P.Beta0; T.Alpha = P.Beta0 + P.Wrist0; T.Psi = P.Psi; T.Rh = P.Rh0;
			Kp = 260.f; Kd = 32.f;
			break;
		}
		case EBRMeleePhase::Guard: T = GuardPose(); Kp = 420.f; Kd = 42.f; break;
		case EBRMeleePhase::Sheathing: T.Beta = -80.f; T.Alpha = -50.f; T.Psi = -20.f; T.Rh = 28.f; break;
		case EBRMeleePhase::Cutting: bPath = true; Kp = 3000.f; Kd = 110.f; break;
		case EBRMeleePhase::Stuck: Kp = 4000.f; Kd = 200.f; T = CurPose(); break;
		default: T = StancePoseCant(); break;
		}
		PrevSwordXf = SwordXf;
		if (bPath)
		{
			const float Tau = SwingT / FMath::Max(0.05f, Plan.Dur);
			const float S = MinJerk(Tau), Sv = MinJerkD(Tau) / Plan.Dur * SwingScale;
			const float W = MinJerk(Tau * 1.2f), Wv = MinJerkD(Tau * 1.2f) * 1.2f / Plan.Dur * SwingScale;
			Beta.Target = Rad(FMath::Lerp(Plan.Beta0, Plan.Beta1, S));
			Beta.TargetV = Rad(Plan.Beta1 - Plan.Beta0) * Sv;
			Alpha.Target = Beta.Target + Rad(FMath::Lerp(Plan.Wrist0, Plan.Wrist1, W));
			Alpha.TargetV = Beta.TargetV + Rad(Plan.Wrist1 - Plan.Wrist0) * Wv;
			Rh.X = FMath::Lerp(Plan.Rh0, Plan.Rh1, S);
			Psi.X = Rad(Plan.Psi);
			Roll.X = (Plan.Dir > 0.f ? PI : 0.f) + Rad(RollOfs);
			SwingT += H * SwingScale;
			if (!bWhooshed && SwingT / FMath::Max(0.05f, Plan.Dur) > 0.3f)
			{
				bWhooshed = true;
				const float Sp = FMath::Max(LastTipSpeed, 8.f + 16.f * Plan.Power);
				PlaySfx(Sp > 21.f ? FName("whoosh_fast") : (Sp > 14.f ? FName("whoosh_mid") : FName("whoosh_slow")), SwordXf.TransformPosition(FVector(45, 0, 0)), FMath::Clamp(0.35f + Sp / 30.f, 0.3f, 1.f), FMath::Clamp(0.85f + Sp / 100.f, 0.8f, 1.15f));
			}
		}
		else
		{
			Beta.Target = Rad(T.Beta); Alpha.Target = Rad(T.Alpha);
			Beta.TargetV = Alpha.TargetV = 0.f;
			const float K = 1.f - FMath::Exp(-14.f * H);
			Rh.X += (T.Rh - Rh.X) * K;
			const float PsiT = Phase == EBRMeleePhase::Winding || Phase == EBRMeleePhase::Guard || Phase == EBRMeleePhase::Sheathing ? Rad(T.Psi) : 0.f;
			Psi.X += (PsiT - Psi.X) * K;
			const float RollT = Phase == EBRMeleePhase::Winding ? (Plan.Dir > 0.f ? PI : 0.f) : Rad(T.Roll);
			Roll.X += (RollT - Roll.X) * (1.f - FMath::Exp(-9.f * H));
		}
		GMeleeKp = Kp; GMeleeKd = Kd;
		StepDof(Beta, ArmTorqueAcc, H);
		StepDof(Alpha, WristTorqueAcc, H);
		AimFrame(F, R, U, Pv);
		SwordXf = ComputeSword(CurPose(), F, R, U, Pv);
		if (Phase == EBRMeleePhase::Drawing || Phase == EBRMeleePhase::Sheathing)
		{
			const float Dd = Phase == EBRMeleePhase::Drawing ? 0.8f : 0.7f;
			const float Uu = Phase == EBRMeleePhase::Drawing ? PhaseT / Dd : 1.f - PhaseT / Dd;
			// DOFs rest at the stance, the transform is the draw path
			Beta.X = Rad(StancePose().Beta); Alpha.X = Rad(StancePose().Alpha); Rh.X = StancePose().Rh; Psi.X = 0.f; Roll.X = Rad(StancePoseCant().Roll);
			Beta.V = Alpha.V = 0.f;
			FTransform Sc, Yc;
			ComputeDraw(FMath::Clamp(Uu, 0.f, 1.f), Sc, Yc);
			const FTransform CamXf = Cam()->GetComponentTransform();
			SwordXf = Sc * CamXf;
			SayaXf = Yc * CamXf;
		}
		else if (Cam())
		{
			FTransform Sc, Yc;
			ComputeDraw(0.f, Sc, Yc);
			SayaXf = Yc * Cam()->GetComponentTransform();
		}
		if (!bHavePrev) { PrevSwordXf = SwordXf; }
		if (bCutting || (Phase == EBRMeleePhase::Recover && PhaseT < 0.12f))
		{
			SweepContacts(H);
		}
		else
		{
			bHavePrev = false;
		}
		if (Phase == EBRMeleePhase::Cutting && SwingT >= Plan.Dur)
		{
			Phase = EBRMeleePhase::Recover;
			PhaseT = 0.f;
			bHavePrev = false;
			UE_LOG(LogBRMeleeSwing, Log, TEXT("BRMELEE swing %d done: peak tip %.1f m/s, stamina %.2f"), static_cast<int32>(Plan.Kind), PeakTipSpeed, Stamina);
		}
		if (Phase != EBRMeleePhase::Cutting && bCutting) { break; }
	}
	Katana->SetWorldTransform(SwordXf);
	if (Saya) { Saya->SetWorldTransform(SayaXf); }
	SolveArms(Dt);
	TickMsAvg = FMath::Lerp(TickMsAvg, (FPlatformTime::Seconds() - T0) * 1000.0, 0.05);
}

// ───────────────────────────── contacts ─────────────────────────────
static const int32 GEdgeStep = 3;

void UBRMeleeComponent::SweepContacts(float H)
{
	UWorld* W = GetWorld();
	if (!W) { return; }
	const int32 NE = EdgeLocal.Num();
	TArray<int32, TInlineAllocator<16>> Idx;
	for (int32 I = 0; I < NE; I += GEdgeStep) { Idx.Add(I); }
	if (Idx.Last() != NE - 1) { Idx.Add(NE - 1); }
	TArray<FVector, TInlineAllocator<16>> Cur;
	for (int32 I : Idx) { Cur.Add(SwordXf.TransformPosition(EdgeLocal[I])); }
	if (!bHavePrev || PrevEdgeWorld.Num() != Cur.Num())
	{
		PrevEdgeWorld.Reset();
		PrevEdgeWorld.Append(Cur);
		bHavePrev = true;
		return;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MeleeEdge), true, GetOwner());
	Q.bReturnPhysicalMaterial = false;
	float TipV = 0.f;
	for (int32 K = 0; K < Cur.Num(); ++K) { TipV = FMath::Max(TipV, static_cast<float>(FVector::Dist(Cur[K], PrevEdgeWorld[K]) / H)); }
	LastTipSpeed = TipV / 100.f;
	PeakTipSpeed = FMath::Max(PeakTipSpeed, LastTipSpeed);
	FHitResult Best;
	int32 BestK = INDEX_NONE;
	for (int32 K = 0; K < Cur.Num(); ++K)
	{
		if (FVector::DistSquared(Cur[K], PrevEdgeWorld[K]) < 0.04f) { continue; }
		FHitResult Hit;
		if (W->LineTraceSingleByChannel(Hit, PrevEdgeWorld[K], Cur[K], ECC_Visibility, Q) && Hit.GetComponent())
		{
			if (Hit.bStartPenetrating) { continue; }   // the edge began inside it (wall at the shoulder): not a contact
			if (Phase == EBRMeleePhase::Cutting && SwingT / FMath::Max(0.05f, Plan.Dur) < 0.12f) { continue; }   // still behind the arc start
			if (HitThisSwing.Contains(Hit.GetComponent())) { continue; }
			if (Hit.GetActor() && Hit.GetActor()->ActorHasTag(TEXT("BRSpawned")) && HitActors.Contains(Hit.GetActor())) { continue; }
			if (BestK == INDEX_NONE || Hit.Time < Best.Time) { Best = Hit; BestK = K; }
		}
	}
	if (BestK != INDEX_NONE)
	{
		OnContact(Best, PrevEdgeWorld[BestK], Cur[BestK], H, Idx[BestK]);
	}
	PrevEdgeWorld.Reset();
	PrevEdgeWorld.Append(Cur);
}

float UBRMeleeComponent::DeliverableEnergy(const FVector& ContactVel, const FVector& ContactPt, float& OutEffMass) const
{
	const FVector ComNow = SwordXf.TransformPosition(FVector(ComCm, 0, 0)), ComPrev = PrevSwordXf.TransformPosition(FVector(ComCm, 0, 0));
	const FVector HandNow = SwordXf.TransformPosition(GripRightCm), HandPrev = PrevSwordXf.TransformPosition(GripRightCm);
	const float Dt = FMath::Max(1e-4f, LastSubstepH);
	const float Vcom = static_cast<float>((ComNow - ComPrev).Size() / Dt) / 100.f;
	const float Vh = static_cast<float>((HandNow - HandPrev).Size() / Dt) / 100.f;
	const float Om = FMath::Abs(Alpha.V);
	const float Ke = 0.5f * IcomKgM2 * Om * Om + 0.5f * MassKg * Vcom * Vcom + 0.5f * ArmMassKg * Vh * Vh;
	const float Vc = static_cast<float>(ContactVel.Size()) / 100.f;
	const float F = FMath::Clamp(FMath::Square(Vc / FMath::Max(1.f, LastTipSpeed)), 0.15f, 1.f);
	const float E = Ke * F;
	OutEffMass = Vc > 0.5f ? 2.f * E / (Vc * Vc) : MassKg;
	return E;
}

// Blade contact particles through the shared particle host (UBRFxSubsystem::EmitFx): sparks on steel / stone, chips on wood,
// straw fibres on tatami, juice on melon, splinters on bamboo. No sounds, no decals (those are the bullet FX).
static void BladeFx(UWorld* W, EBRDestMat Mat, FName MatId, const FVector& P, const FVector& N, const FVector& Dir, const FBRBladeCutResult& Res, bool bPerson, float EnergyJ)
{
	UBRFxSubsystem* F = W ? W->GetSubsystem<UBRFxSubsystem>() : nullptr;
	if (!F || bPerson) { return; }   // people: SLICE shows the wound and the blood
	const FVector Rt = FVector::CrossProduct(Dir, N).GetSafeNormal().IsNearlyZero() ? FVector::RightVector : FVector::CrossProduct(Dir, N).GetSafeNormal();
	const float Ek = FMath::Clamp(EnergyJ / 100.f, 0.3f, 1.8f);
	const FString Id = MatId.ToString().ToLower();
	auto Burst = [&](UBRFxSubsystem::EKind K, int32 Count, float V0, float V1, float Spread, float Size, const FLinearColor& C0, const FLinearColor& C1, float Life, float Grav, float Stretch, float StickLen, const FVector& Dr)
	{
		UBRFxSubsystem::FEmit E;
		E.Kind = K;
		E.Count = Count;
		E.Life = Life; E.LifeRand = 0.5f;
		E.Spread = Spread;
		E.SpeedMin = V0; E.SpeedMax = V1; E.SpeedPow = 1.5f;
		E.Size0 = Size; E.Size1 = Size * 0.8f; E.SizeRand = 0.6f;
		E.Drag = 0.8f; E.Grav = Grav; E.Stretch = Stretch; E.StickLen = StickLen; E.Bounce = 0.15f;
		E.C0 = C0; E.C1 = C1; E.ColorRand = 0.15f; E.FadeIn = 0.0f; E.FadePow = 0.5f;
		F->EmitFx(E, P + N * 0.8f, Dr, Rt);
	};
	const FVector Out = (N + Dir * 0.35f).GetSafeNormal();
	if (Res.bDeflected && !Res.bCut)
	{
		if (Mat == EBRDestMat::SteelPlate || Mat == EBRDestMat::SheetMetal || Mat == EBRDestMat::Stone || Mat == EBRDestMat::Concrete)
		{
			Burst(UBRFxSubsystem::KSpark, FMath::RoundToInt(10 + 14 * Ek), 3.f, 9.f, 0.7f, 0.004f, FLinearColor(1.0f, 0.86f, 0.58f) * 10.f, FLinearColor(1.0f, 0.38f, 0.08f) * 6.f, 0.35f, 9.81f, 0.012f, 0.f, Out);
			F->FlashImpactLight(P + N * 3.f, 60.f, 400.f, FLinearColor(1.f, 0.7f, 0.4f));
			if (Mat == EBRDestMat::Stone || Mat == EBRDestMat::Concrete)
			{
				Burst(UBRFxSubsystem::KPuff, 2, 0.4f, 1.2f, 0.8f, 0.05f, FLinearColor(0.6f, 0.6f, 0.58f), FLinearColor(0.6f, 0.6f, 0.58f), 0.9f, 0.f, 0.f, 0.f, N);
			}
		}
		else if (Mat == EBRDestMat::Wood)
		{
			Burst(UBRFxSubsystem::KChunk, 4, 0.8f, 2.5f, 0.6f, 0.006f, FLinearColor(0.72f, 0.55f, 0.32f), FLinearColor(0.6f, 0.45f, 0.26f), 0.9f, 9.81f, 0.005f, 0.f, Out);
		}
		F->FlushFx();
		return;
	}
	if (Mat == EBRDestMat::Wood && !Id.Contains(TEXT("bamboo")))
	{
		Burst(UBRFxSubsystem::KChunk, FMath::RoundToInt(6 + 8 * Ek), 1.f, 4.f, 0.6f, 0.007f, FLinearColor(0.75f, 0.58f, 0.34f), FLinearColor(0.62f, 0.47f, 0.27f), 1.0f, 9.81f, 0.006f, 0.03f, Out);
		Burst(UBRFxSubsystem::KPuff, 1, 0.3f, 1.f, 0.7f, 0.04f, FLinearColor(0.7f, 0.6f, 0.45f), FLinearColor(0.7f, 0.6f, 0.45f), 0.7f, 0.f, 0.f, 0.f, N);
	}
	else if (Id.Contains(TEXT("bamboo")))
	{
		Burst(UBRFxSubsystem::KChunk, FMath::RoundToInt(8 + 8 * Ek), 1.5f, 5.f, 0.7f, 0.005f, FLinearColor(0.8f, 0.76f, 0.45f), FLinearColor(0.35f, 0.5f, 0.2f), 1.1f, 9.81f, 0.006f, 0.05f, Out);
	}
	else if (Id.Contains(TEXT("melon")))
	{
		Burst(UBRFxSubsystem::KChunk, FMath::RoundToInt(16 + 16 * Ek), 1.f, 5.f, 0.9f, 0.005f, FLinearColor(0.55f, 0.03f, 0.04f), FLinearColor(0.4f, 0.02f, 0.03f), 1.0f, 9.81f, 0.01f, 0.f, Out);
		Burst(UBRFxSubsystem::KChunk, 4, 0.5f, 2.f, 0.8f, 0.01f, FLinearColor(0.35f, 0.5f, 0.2f), FLinearColor(0.2f, 0.35f, 0.12f), 0.9f, 9.81f, 0.f, 0.f, Out);
	}
	else if (Mat == EBRDestMat::Soft || Mat == EBRDestMat::Foliage)
	{
		Burst(UBRFxSubsystem::KChunk, FMath::RoundToInt(10 + 12 * Ek), 0.8f, 3.5f, 0.9f, 0.003f, FLinearColor(0.78f, 0.68f, 0.34f), FLinearColor(0.6f, 0.52f, 0.25f), 1.2f, 6.f, 0.01f, 0.025f, Out);
		Burst(UBRFxSubsystem::KPuff, 1, 0.3f, 0.9f, 0.8f, 0.04f, FLinearColor(0.75f, 0.68f, 0.45f), FLinearColor(0.75f, 0.68f, 0.45f), 0.8f, 0.f, 0.f, 0.f, N);
	}
	F->FlushFx();
}

void UBRMeleeComponent::OnContact(const FHitResult& Hit, const FVector& PrevPt, const FVector& CurPt, float H, int32 EdgeIdx)
{
	UWorld* W = GetWorld();
	UPrimitiveComponent* C = Hit.GetComponent();
	AActor* A = Hit.GetActor();
	if (!W || !C) { return; }
	LastSubstepH = H;
	const FVector Vel = (CurPt - PrevPt) / H;   // cm/s
	if (Vel.Size() < 80.f) { return; }
	if (Vel.Size() < 400.f && Plan.Kind != EBRCutKind::Tsuki && SwingT / FMath::Max(0.05f, Plan.Dur) < 0.5f) { return; }   // brushing something while the blade is still gathering speed
	FBRBladeCut Cut;
	Cut.WeaponId = "katana";
	Cut.Instigator = GetOwner();
	Cut.PointCm = FVector(Hit.ImpactPoint);
	const FVector Ax = SwordXf.GetUnitAxis(EAxis::X), Ay = SwordXf.GetUnitAxis(EAxis::Y), Az = SwordXf.GetUnitAxis(EAxis::Z);
	const bool bThrust = Plan.Kind == EBRCutKind::Tsuki;
	Cut.bThrust = bThrust;
	Cut.EdgeDir = Ax;
	Cut.MotionDir = Vel.GetSafeNormal();
	Cut.SpeedMs = static_cast<float>(Vel.Size()) / 100.f;
	// edge segment: +-12 cm along the blade around the contact
	const FVector Pl = SwordXf.InverseTransformPosition(Cut.PointCm);
	Cut.EdgeStartCm = SwordXf.TransformPosition(FVector(FMath::Max(0.f, Pl.X - 12.f), 0, EdgeLocal[FMath::Clamp(EdgeIdx, 0, EdgeLocal.Num() - 1)].Z));
	Cut.EdgeEndCm = SwordXf.TransformPosition(FVector(Pl.X + 12.f, 0, EdgeLocal[FMath::Clamp(EdgeIdx, 0, EdgeLocal.Num() - 1)].Z));
	Cut.PlaneNormal = FVector::CrossProduct(Cut.EdgeDir, Cut.MotionDir).GetSafeNormal();
	// alignment: component of the motion across the blade that points at the edge (-Z), over the whole across-blade part
	const float My = FVector::DotProduct(Cut.MotionDir, Ay), Mz = FVector::DotProduct(Cut.MotionDir, Az);
	const float Perp = FMath::Sqrt(My * My + Mz * Mz);
	Cut.EdgeAlignment = bThrust ? FMath::Clamp(FVector::DotProduct(Cut.MotionDir, Ax), 0.f, 1.f) : (Perp > 0.05f ? FMath::Clamp(-Mz / Perp, 0.f, 1.f) : 0.f);
	float EffMass = MassKg;
	Cut.EnergyJ = DeliverableEnergy(Vel, Cut.PointCm, EffMass) * FMath::Lerp(1.f, 0.5f, 1.f - FMath::Clamp(Stamina, 0.f, 1.f));
	Cut.EffMassKg = EffMass;
	Cut.EdgeSharpness = EdgeSharpness;
	Cut.BladeThicknessMm = KasaneMm;
	Cut.EdgeAngleDeg = EdgeAngleDeg;
	LastEnergyJ = Cut.EnergyJ;

	FBRBladeCutResult Res;
	bool bHandled = false;
	bool bPerson = false;
	FString Who = A ? A->GetName() : C->GetName();
	// 1) humans
#if BR_HAVE_SLICE
	if (A)
	{
		if (UBRSliceComponent* Sl = A->FindComponentByClass<UBRSliceComponent>())
		{
			bHandled = Sl->ApplyBladeCut(Cut, Hit.BoneName, Res);
			bPerson = bHandled;
			Who += TEXT(" (slice ") + Hit.BoneName.ToString() + TEXT(")");
		}
	}
#endif
	if (!bHandled && A)
	{
		if (UBRWoundComponent* Wc = A->FindComponentByClass<UBRWoundComponent>())
		{
			FBRWoundResult Wr;
			if (Wc->ComputeBladeWound(Cut, Hit.BoneName, Wr))
			{
				Wc->Apply(Wr);
				Res.bCut = true;
				Res.EnergyUsedJ = FMath::Min(Cut.EnergyJ, 60.f);
				Res.DepthCm = 3.f;
				bHandled = true;
				bPerson = true;
				Who += TEXT(" (wound ") + Hit.BoneName.ToString() + TEXT(")");
			}
		}
	}
	// 2) destructible objects
	if (!bHandled)
	{
		if (UBRDestructionSubsystem* Dest = W->GetSubsystem<UBRDestructionSubsystem>())
		{
			bHandled = Dest->ApplyBladeCut(C, Cut, Res);
		}
	}
	// 3) deflect
	if (!bHandled)
	{
		Res = FBRBladeCutResult();
		Res.bDeflected = true;
		Res.EnergyUsedJ = Cut.EnergyJ * 0.25f;
		Res.StoppedBy = "hard";
	}
	HitThisSwing.Add(C);
	if (A && A->ActorHasTag(TEXT("BRSpawned"))) { HitActors.Add(A); }
	++CutsDone;
	LastCutLog = FString::Printf(TEXT("%s: %.1f m/s %.0f J align %.2f -> cut %d severed %d stuck %d deflected %d depth %.1f cm used %.0f J by %s"), *Who, Cut.SpeedMs, Cut.EnergyJ,
	                             Cut.EdgeAlignment, Res.bCut, Res.bSevered, Res.bStuck, Res.bDeflected, Res.DepthCm, Res.EnergyUsedJ, *Res.StoppedBy.ToString());
	UE_LOG(LogBRMeleeSwing, Log, TEXT("BRMELEE contact %s"), *LastCutLog);
	// FX: blade-specific only (never the bullet impact FX: no bullet holes, no bullet sounds)
	{
		const FBRMaterialDef& Mfx = UBRDestructionSubsystem::HitMaterial(Hit);
		BladeFx(W, Mfx.Archetype, Mfx.Id, Cut.PointCm, FVector(Hit.ImpactNormal), Cut.MotionDir, Res, bPerson, Cut.EnergyJ);
		HudLast = FString::Printf(TEXT("%s  %s  %.0f J"), *Mfx.Id.ToString(), Res.bSevered ? TEXT("SEVERED") : (Res.bStuck ? TEXT("STUCK") : (Res.bDeflected && !Res.bCut ? TEXT("GLANCED") : (Res.bCut ? TEXT("CUT") : TEXT("-")))), Res.EnergyUsedJ);
	}
	// blood on the blade (people), sounds by material
	{
		const FBRMaterialDef& Mdd = UBRDestructionSubsystem::HitMaterial(Hit);
		const FString Mid = Mdd.Id.ToString().ToLower();
		FName Key = NAME_None;
		float Vol = FMath::Clamp(0.4f + Res.EnergyUsedJ / 120.f, 0.4f, 1.f);
		if (bPerson)
		{
			const FString By = Res.StoppedBy.ToString().ToLower();
			Key = (By.Contains(TEXT("bone")) || By.Contains(TEXT("rib")) || By.Contains(TEXT("spine")) || By.Contains(TEXT("skull"))) ? FName("cut_bone") : FName("cut_flesh");
			if (Res.bCut)
			{
				BloodAmount = FMath::Min(1.f, BloodAmount + 0.25f + 0.04f * Res.DepthCm);
				if (BladeMid) { BladeMid->SetScalarParameterValue(TEXT("BloodAmount"), BloodAmount); }
			}
		}
		else if (Res.bDeflected && !Res.bCut)
		{
			Key = (Mdd.Archetype == EBRDestMat::SteelPlate || Mdd.Archetype == EBRDestMat::SheetMetal) ? FName("clang_steel") : FName("clang_hard");
		}
		else if (Mid.Contains(TEXT("melon"))) { Key = "cut_melon"; }
		else if (Mid.Contains(TEXT("tatami")) || Mid.Contains(TEXT("straw")) || Mdd.Archetype == EBRDestMat::Soft || Mdd.Archetype == EBRDestMat::Foliage) { Key = "cut_tatami"; }
		else if (Mid.Contains(TEXT("bamboo"))) { Key = "cut_bamboo"; }
		else if (Mdd.Archetype == EBRDestMat::Wood) { Key = Res.bStuck ? FName("stuck_wood") : FName("cut_wood_thud"); }
		if (!Key.IsNone()) { PlaySfx(Key, Cut.PointCm, Vol, FMath::RandRange(0.95f, 1.05f)); }
		if (Res.bStuck && !Res.bSevered && !bPerson && Key != FName("stuck_wood")) { PlaySfx("stuck_wood", Cut.PointCm, 0.7f); }
	}
	// reaction of the swing
	const float Left = FMath::Max(0.f, Cut.EnergyJ - Res.EnergyUsedJ);
	if (Res.bDeflected && !Res.bCut)
	{
		Beta.V *= -0.25f; Alpha.V *= -0.25f;
		Phase = EBRMeleePhase::Recover; PhaseT = 0.f; bHavePrev = false;
	}
	else if (Res.bStuck && !Res.bSevered)
	{
		Phase = EBRMeleePhase::Stuck; PhaseT = 0.f; StuckIn = C; StuckPoint = Cut.PointCm; PullAccum = 0.f;
		Beta.V = Alpha.V = 0.f;
	}
	else
	{
		SwingScale *= FMath::Sqrt(FMath::Clamp(Left / FMath::Max(1.f, Cut.EnergyJ), 0.06f, 1.f));
		SwingEnergyUsed += Res.EnergyUsedJ;
		Beta.V *= FMath::Sqrt(FMath::Clamp(Left / FMath::Max(1.f, Cut.EnergyJ), 0.06f, 1.f));
		Alpha.V *= FMath::Sqrt(FMath::Clamp(Left / FMath::Max(1.f, Cut.EnergyJ), 0.06f, 1.f));
	}
}
