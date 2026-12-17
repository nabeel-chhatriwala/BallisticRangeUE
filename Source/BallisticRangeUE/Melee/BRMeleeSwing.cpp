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
#include "Components/SkinnedMeshComponent.h"   // W12 SWEEP
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"   // W12 SWEEP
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
// W12 SWEEP: rollback + test switches of the swing pivot (UBRMeleeComponent::SwingPivotCm)
static TAutoConsoleVariable<int32> CVarMeleeSwingPivot(TEXT("br.melee.SwingPivot"), 1,
	TEXT("W12 SWEEP: 1 (default) = a wind-up / cut swings the arms about katana.json swingPivotCm (shoulder height) instead of the eye-high stance pivot (the sleeve covered the lens mid-cut); 0 = old."));
static TAutoConsoleVariable<float> CVarMeleeSwingPivotZ(TEXT("br.melee.SwingPivotZ"), -999.f, TEXT("W12 SWEEP test: overrides swingPivotCm Z (cm, camera space); -999 = the data value."));
static TAutoConsoleVariable<float> CVarMeleeSwingReachAdd(TEXT("br.melee.SwingReachAdd"), -999.f, TEXT("W12 SWEEP test: overrides katana.json swingReachAddCm (cm added to a cut's end hand reach); -999 = the data value, 0 = old."));
static TAutoConsoleVariable<float> CVarMeleeSwingReachLead(TEXT("br.melee.SwingReachLead"), -999.f, TEXT("W12 SWEEP test: overrides katana.json swingReachLead (1 = old: the arms extend with the arc, reaching full extension only at its end)."));
static TAutoConsoleVariable<int32> CVarMeleeCutAim(TEXT("br.melee.CutAim"), 1, TEXT("W12 SWEEP: 1 (default) = the cut plane crosses the aim line at the distance of what is under the crosshair (<= 2 m); 0 = old (always 90 cm: thin targets at 1.2 m were passed 6-7 cm to the side)."));
static TAutoConsoleVariable<int32> CVarMeleeStuckAutoFree(TEXT("br.melee.StuckAutoFree"), 1, TEXT("W12 SWEEP: 1 (default) = a stuck blade comes free when its target is gone (key H, despawn) or moves stuckFreeCm away (a body falling off it); 0 = old (stuck until S / RMB / pulling back)."));
static TAutoConsoleVariable<float> CVarMeleeCutBlendRate(TEXT("br.melee.CutBlendRate"), -999.f, TEXT("W12 SWEEP test: overrides katana.json cutBlendRate (1/s; 7 = old: half the guard's 40 deg blade yaw was still on at the strike, the edge passed 7-13 cm beside the aim point)."));
static TAutoConsoleVariable<float> CVarMeleeSwingPivotX(TEXT("br.melee.SwingPivotX"), -999.f, TEXT("W12 SWEEP test: overrides swingPivotCm X (cm forward); -999 = the data value."));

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
	FPose Q = StancePoseCant();
	Q.Side = -StanceBladeYaw;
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
	FVector Pc = PivotCm;
	if (CVarMeleeSwingPivot.GetValueOnGameThread() != 0 && SwingPivotBlend > 0.f)
	{
		FVector Sw = SwingPivotCm;
		const float Zo = CVarMeleeSwingPivotZ.GetValueOnGameThread(), Xo = CVarMeleeSwingPivotX.GetValueOnGameThread();
		Sw.Z = Zo > -998.f ? Zo : Sw.Z;
		Sw.X = Xo > -998.f ? Xo : Sw.X;
		Pc = FMath::Lerp(PivotCm, Sw, SwingPivotBlend);   // W12 SWEEP: shoulder-high pivot while winding / cutting
	}
	PivotW = (C ? C->GetComponentLocation() : FVector::ZeroVector) + Rot.RotateVector(Pc + FVector(0.f, StancePivotY, 0.f));
	const FQuat View = Rot.Quaternion();
	const FQuat Guard = FRotator(0.f, -StanceYaw, 0.f).Quaternion();
	const FQuat Strike = bCutYawSolved ? CutFrame : FRotator(0.f, -FMath::RadiansToDegrees(FMath::Atan2(StancePivotY, 90.f)), 0.f).Quaternion();
	const FQuat Basis = View * FQuat::Slerp(Strike * FRotator(PitchOfs, YawOfs, 0.f).Quaternion(), Guard, StanceBlend);
	F = Basis.GetAxisX();
	R = Basis.GetAxisY();
	U = Basis.GetAxisZ();
	// Shift the shoulders forward through the first half of a long cut.
	// The shift changes the visible pose and the collision sweep together.
	const float Ext = Phase == EBRMeleePhase::Cutting ? MinJerk(SwingT / (Plan.Dur * 0.48f)) :
	                  (Phase == EBRMeleePhase::Recover ? 1.f - MinJerk(PhaseT / 0.25f) : 0.f);
	PivotW += View.GetAxisX() * (StepInCm * Ext);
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
	case EBRCutKind::Tsuki:   P.Psi = 0.f;            P.Beta0 = 0.f; P.Beta1 = 0.f; P.Wrist0 = -0.6f; P.Wrist1 = -0.6f; P.Rh0 = 23.f; P.Rh1 = 72.f; P.Dir = -1.f; P.Dur = FMath::Lerp(0.30f, 0.15f, Power * Fatigue); break;
	}
	if (K != EBRCutKind::Tsuki)
	{
		// W12 SWEEP: the arms extend into a cut (elbows straighten: hands ~60 cm from the shoulder at the strike). With the end reach
		// at 53 cm the edge reached only ~1.1-1.15 m from the eye, so a mat or a person at a normal cutting distance was missed.
		const float Ov = CVarMeleeSwingReachAdd.GetValueOnGameThread();
		P.Rh1 += Ov > -998.f ? Ov : SwingReachAddCm;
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

	}
	else
	{
		Plan_FromMouse(P, false);   // held: the aimed directional cut
	}
	bScripted = false;
	YawOfs = PitchOfs = RollOfs = 0.f;
	StartSwing(P);
}

void UBRMeleeComponent::UpdateCutDist()
{
	// W12 SWEEP: the cut plane is yawed so it crosses the aim line where the target is: with the fixed 90 cm a bamboo culm at
	// 1.2 m (and any thin target) was passed 6-7 cm to the side by every diagonal cut
	CutDistCm = 90.f;
	const UCameraComponent* C = Cam();
	UWorld* W = GetWorld();
	if (!C || !W)
	{
		return;
	}
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(MeleeCutAim), true, GetOwner());
	const FVector From = C->GetComponentLocation();
	if (W->LineTraceSingleByChannel(Hit, From, From + C->GetForwardVector() * 200.f, ECC_Visibility, Q))
	{
		CutDistCm = FMath::Clamp(static_cast<float>(Hit.Distance) + 4.f, 60.f, 160.f);
	}
}

void UBRMeleeComponent::SolveCutYaw()
{
	// A yaw-only solution misses horizontal cuts entirely because the shoulder is
	// below the eye. Align the centre ray of the arc in both axes, even when
	// looking down at a low target. Keep the stance camera independent of this.
	FVector Shoulder = PivotCm;
	if (CVarMeleeSwingPivot.GetValueOnGameThread() != 0)
	{
		Shoulder = SwingPivotCm;
		const float Z = CVarMeleeSwingPivotZ.GetValueOnGameThread(), X = CVarMeleeSwingPivotX.GetValueOnGameThread();
		if (Z > -998.f) { Shoulder.Z = Z; }
		if (X > -998.f) { Shoulder.X = X; }
	}
	Shoulder.Y += StancePivotY;
	const FVector ToAim = FVector(CutDistCm, 0, 0) - Shoulder;
	const float FullReach = Plan.Rh1 + static_cast<float>((EdgeLocal.Last() - GripRightCm).Size());
	StepInCm = FMath::Clamp(static_cast<float>(ToAim.Size()) - FullReach + 6.f, 0.f, 25.f) * (0.75f + 0.25f * Plan.Power);
	CutFrame = FQuat::FindBetweenNormals(FVector::ForwardVector, (ToAim - FVector(StepInCm, 0, 0)).GetSafeNormal());
	CutYawDeg = -CutFrame.Rotator().Yaw;
	bCutYawSolved = true;
}

void UBRMeleeComponent::StartSwing(const FSwingPlan& P)
{
	// Re-measure after aiming or walking during a hold. Bring the actual wrist
	// and hand to the start of the arc instead of snapping there on button-up.
	UpdateCutDist();
	PendingSlashS = 0.f;
	Wind = CurPose();
	const float Arc = FMath::Max(FMath::Abs(Wind.Beta - P.Beta0), FMath::Abs(Wind.Psi - P.Psi));
	PrepS = bScripted ? 0.f : FMath::Clamp(Arc * 0.0015f, 0.045f, 0.125f);
	RecoilT = StepInCm = 0.f;
	bCutYawSolved = false;
	Plan = P;
	AimMissCm = 1e9f;
	if (CVarMeleeCutAim.GetValueOnGameThread() != 0) { SolveCutYaw(); }   // W12 SWEEP
	Phase = EBRMeleePhase::Cutting;
	PhaseT = 0.f;
	SwingT = -PrepS;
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
	if (PendingSlashS > 0.f && (Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Recover))
	{
		PendingSlashS = 0.f;
		BeginWind();
		if (!bLmb) { ReleaseCut(); }
	}
	else if (!bLmb)
	{
		PendingSlashS = FMath::Max(0.f, PendingSlashS - Dt);
	}
	const FTransform View = Cam()->GetComponentTransform();
	if (Phase == EBRMeleePhase::Stuck && CVarMeleeStuckAutoFree.GetValueOnGameThread() != 0)
	{
		// W12 SWEEP: the blade stayed "stuck" in the air when its target went away (key H, despawn) and in a person who had collapsed
		// off it (the katana hung at the top of the view until S / RMB / a pull back)
		UPrimitiveComponent* Sc = StuckIn.Get();
		bool bFree = !Sc || !Sc->IsRegistered();
		if (!bFree)
		{
			const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Sc);
			const FVector Now = (Sk && !StuckBone.IsNone() && Sk->GetBoneIndex(StuckBone) != INDEX_NONE) ? Sk->GetBoneLocation(StuckBone) : Sc->GetComponentLocation();
			const FVector Drift = Now - StuckRef;
			bFree = Drift.Size() > StuckFreeCm || FVector::Dist(View.GetLocation(), StuckEye) > StuckFreeCm;
			if (!bFree)
			{
				// An embedded blade belongs to the struck surface, not the camera.
				SwordXf = StuckXf;
				SwordXf.AddToTranslation(Drift);
				Katana->SetWorldTransform(SwordXf);
				SolveArms(Dt);
				return;
			}
		}
		if (bFree)
		{
			FreeBlade();
		}
	}
	{
		const bool bStanceLike = Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Drawing || Phase == EBRMeleePhase::Sheathing || Phase == EBRMeleePhase::Recover || Phase == EBRMeleePhase::Guard;
		// W12 SWEEP: a cut leaves the guard faster (cutBlendRate): at 7/s half of the guard's 40 deg blade yaw and its plane yaw were
		// still applied at the strike, so the edge passed 7-13 cm beside the aim point (a thin bamboo was missed by one diagonal)
		// (per substep below: a per-frame step jumped the blade within the frame's first substep = a false 50 m/s tip speed)
		const float Ov = CVarMeleeCutBlendRate.GetValueOnGameThread();
		StanceRate = Phase == EBRMeleePhase::Cutting ? FMath::Max(1.f, Ov > -998.f ? Ov : CutBlendRate) : 7.f;
		StanceTarget = bStanceLike ? 1.f : 0.f;
	}
	const bool bCutting = Phase == EBRMeleePhase::Cutting;
	const int32 N = FMath::Clamp(FMath::CeilToInt(Dt * (bCutting ? 480.f : 120.f)), 1, 32);
	if (!bHavePrev) { PrevView = View; }
	const float H = Dt / N;
	FVector F, R, U, Pv;
	for (int32 I = 0; I < N; ++I)
	{
		StanceBlend += (StanceTarget - StanceBlend) * (1.f - FMath::Exp(-StanceRate * H));   // W12 SWEEP: per substep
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
		{
			// W12 SWEEP: the arm pivot slides to shoulder height for the wind-up / cut and back for the guard (smooth: the hands move
			// with it, a jump would read as a pop and as edge speed)
			const bool bSwingPv = Phase == EBRMeleePhase::Winding || Phase == EBRMeleePhase::Cutting || Phase == EBRMeleePhase::Stuck ||
			                      (Phase == EBRMeleePhase::Recover && PhaseT < 0.15f);
			SwingPivotBlend += ((bSwingPv ? 1.f : 0.f) - SwingPivotBlend) * (1.f - FMath::Exp(-SwingPivotRate * H));
		}
		if (bPath && SwingT < 0.f)
		{
			SwingT = FMath::Min(0.f, SwingT + H);
			const float UPrep = MinJerk(1.f + SwingT / PrepS);
			Beta.X = Beta.Target = Rad(FMath::Lerp(Wind.Beta, Plan.Beta0, UPrep));
			Alpha.X = Alpha.Target = Rad(FMath::Lerp(Wind.Alpha, Plan.Beta0 + Plan.Wrist0, UPrep));
			Beta.V = Alpha.V = Beta.TargetV = Alpha.TargetV = 0.f;
			Rh.X = FMath::Lerp(Wind.Rh, Plan.Rh0, UPrep);
			Psi.X = Rad(FMath::Lerp(Wind.Psi, Plan.Psi, UPrep));
			Roll.X = Rad(Wind.Roll + FMath::FindDeltaAngleDegrees(Wind.Roll, Plan.Dir > 0.f ? 180.f : 0.f) * UPrep);
		}
		else if (bPath)
		{
			if (bScripted && SwingT == 0.f)
			{
				Beta.X = Rad(Plan.Beta0); Alpha.X = Rad(Plan.Beta0 + Plan.Wrist0);
				Beta.V = Alpha.V = 0.f;
				StanceBlend = 0.f;
				SwingPivotBlend = 1.f;
			}
			const float Tau = SwingT / FMath::Max(0.05f, Plan.Dur);
			const float S = MinJerk(Tau), Sv = MinJerkD(Tau) / Plan.Dur * SwingScale;
			const float W = MinJerk(Tau * 1.2f), Wv = MinJerkD(Tau * 1.2f) * 1.2f / Plan.Dur * SwingScale;
			Beta.Target = Rad(FMath::Lerp(Plan.Beta0, Plan.Beta1, S));
			Beta.TargetV = Rad(Plan.Beta1 - Plan.Beta0) * Sv;
			Alpha.Target = Beta.Target + Rad(FMath::Lerp(Plan.Wrist0, Plan.Wrist1, W));
			Alpha.TargetV = Beta.TargetV + Rad(Plan.Wrist1 - Plan.Wrist0) * Wv;
			{
				// W12 SWEEP: the arms are extended by the strike (mid-arc), not only at the end of the follow-through
				const float Lo = CVarMeleeSwingReachLead.GetValueOnGameThread();
				const float Lead = Plan.Kind == EBRCutKind::Tsuki ? 1.f : FMath::Max(1.f, Lo > -998.f ? Lo : SwingReachLead);
				Rh.X = FMath::Lerp(Plan.Rh0, Plan.Rh1, Lead > 1.001f ? MinJerk(Tau * Lead) : S);
			}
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
			RecoilT = FMath::Max(0.f, RecoilT - H);
			if (RecoilT > 0.f) { T.Rh -= 12.f * FMath::Sin(PI * RecoilT / 0.12f); }
			Rh.X += (T.Rh - Rh.X) * K;
			const float PsiT = Phase == EBRMeleePhase::Winding || Phase == EBRMeleePhase::Guard || Phase == EBRMeleePhase::Sheathing ? Rad(T.Psi) : 0.f;
			Psi.X += (PsiT - Psi.X) * K;
			const float RollT = Phase == EBRMeleePhase::Winding ? (Plan.Dir > 0.f ? PI : 0.f) : Rad(T.Roll);
			Roll.X += FMath::FindDeltaAngleRadians(Roll.X, RollT) * (1.f - FMath::Exp(-9.f * H));
			Roll.X = FMath::UnwindRadians(Roll.X);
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
		if (bCutting && N > 1)
		{
			// Distribute walking and looking over the same substeps as the edge.
			// Otherwise an entire frame of camera travel lands in a single trace.
			FTransform SubView;
			SubView.Blend(PrevView, View, static_cast<float>(I + 1) / N);
			SwordXf = SwordXf.GetRelativeTransform(View) * SubView;
		}
		if (!bHavePrev) { PrevSwordXf = SwordXf; }
		if (bCutting && SwingT >= 0.f)
		{
			SweepContacts(H);
			if (Phase == EBRMeleePhase::Cutting && Cam())
			{
				// W12 SWEEP diagnostics: how close the edge line passes to the aim point (logged at the end of the swing)
				const FVector AimT = Cam()->GetComponentLocation() + Cam()->GetForwardVector() * CutDistCm;
				const FVector A0 = SwordXf.TransformPosition(FVector(4.f, 0.f, 0.f)), A1 = SwordXf.TransformPosition(FVector(70.f, 0.f, 0.f));
				const FVector Cp = FMath::ClosestPointOnSegment(AimT, A0, A1);
				const float D = static_cast<float>(FVector::Dist(Cp, AimT));
				if (D < AimMissCm) { AimMissCm = D; AimMissAlongCm = static_cast<float>(FVector::Dist(Cp, A0)); }
			}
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
			UE_LOG(LogBRMeleeSwing, Log, TEXT("BRMELEE swing %d done: peak tip %.1f m/s, stamina %.2f | psi %.0f cut dist %.0f cm yaw %.1f (%s) edge-to-aim %.1f cm at %.0f cm along"), static_cast<int32>(Plan.Kind), PeakTipSpeed, Stamina,
			       Plan.Psi, CutDistCm, CutYawDeg, bCutYawSolved ? TEXT("solved") : TEXT("atan"), AimMissCm, AimMissAlongCm);
		}
		if (Phase != EBRMeleePhase::Cutting && bCutting) { break; }
	}
	PrevView = View;
	Katana->SetWorldTransform(SwordXf);
	if (Saya) { Saya->SetWorldTransform(SayaXf); }
	SolveArms(Dt);
	TickMsAvg = FMath::Lerp(TickMsAvg, (FPlatformTime::Seconds() - T0) * 1000.0, 0.05);
}

// ───────────────────────────── contacts ─────────────────────────────
static const int32 GEdgeStep = 3;
// W12 SWEEP: edge points traced per substep (every Nth of the ~36 edge samples). Every 3rd = ~5.5 cm apart: a bamboo culm (~5 cm)
// could pass between two traced points and the cut never registered. Rollback: br.melee.EdgeStep 3.
static TAutoConsoleVariable<int32> CVarMeleeEdgeStep(TEXT("br.melee.EdgeStep"), 1, TEXT("W12 SWEEP: trace every Nth blade edge sample per substep (1 = all, ~1.9 cm apart; 3 = old, ~5.5 cm: thin targets slipped between)."));

void UBRMeleeComponent::SweepContacts(float H)
{
	UWorld* W = GetWorld();
	if (!W) { return; }
	const int32 NE = EdgeLocal.Num();
	TArray<int32, TInlineAllocator<48>> Idx;
	const int32 EdgeStep = FMath::Clamp(CVarMeleeEdgeStep.GetValueOnGameThread(), 1, 6);   // W12 SWEEP (was GEdgeStep)
	if (NE < 2) { return; }
	for (int32 I = 0; I < NE; I += EdgeStep) { Idx.Add(I); }
	if (Idx.Last() != NE - 1) { Idx.Add(NE - 1); }
	TArray<FVector, TInlineAllocator<48>> Cur;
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
		if (Plan.Kind == EBRCutKind::Tsuki && K != Cur.Num() - 1) { continue; }
		if (FVector::DistSquared(Cur[K], PrevEdgeWorld[K]) < 0.0001f) { continue; }
		FHitResult Hit;
		if (W->LineTraceSingleByChannel(Hit, PrevEdgeWorld[K], Cur[K], ECC_Visibility, Q) && Hit.GetComponent())
		{
			if (Hit.bStartPenetrating) { continue; }   // the edge began inside it (wall at the shoulder): not a contact
			if (Phase == EBRMeleePhase::Cutting && SwingT / FMath::Max(0.05f, Plan.Dur) < 0.12f) { continue; }   // still behind the arc start
			if (HitThisSwing.Contains(Hit.GetComponent())) { continue; }
			if (Hit.GetActor() && HitActors.Contains(Hit.GetActor())) { continue; }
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
	Cut.EdgeStartCm = SwordXf.TransformPosition(FVector(FMath::Max(EdgeLocal[0].X, Pl.X - 12.0), 0, EdgeLocal[FMath::Clamp(EdgeIdx, 0, EdgeLocal.Num() - 1)].Z));
	Cut.EdgeEndCm = SwordXf.TransformPosition(FVector(FMath::Min(EdgeLocal.Last().X, Pl.X + 12.0), 0, EdgeLocal[FMath::Clamp(EdgeIdx, 0, EdgeLocal.Num() - 1)].Z));
	Cut.PlaneNormal = bThrust ? Ay : FVector::CrossProduct(Cut.EdgeDir, Cut.MotionDir).GetSafeNormal();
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
	if (A && (bPerson || A->ActorHasTag(TEXT("BRSpawned")))) { HitActors.Add(A); }
	++CutsDone;
	LastCutLog = FString::Printf(TEXT("%s: %.1f m/s %.0f J align %.2f -> cut %d severed %d stuck %d deflected %d depth %.1f cm used %.0f J by %s"), *Who, Cut.SpeedMs, Cut.EnergyJ,
	                             Cut.EdgeAlignment, Res.bCut, Res.bSevered, Res.bStuck, Res.bDeflected, Res.DepthCm, Res.EnergyUsedJ, *Res.StoppedBy.ToString());
	UE_LOG(LogBRMeleeSwing, Log, TEXT("BRMELEE contact %s"), *LastCutLog);
	// FX: blade-specific only (never the bullet impact FX: no bullet holes, no bullet sounds)
	{
		const FBRMaterialDef& Mfx = UBRDestructionSubsystem::HitMaterial(Hit);
		BladeFx(W, Mfx.Archetype, Mfx.Id, Cut.PointCm, FVector(Hit.ImpactNormal), Cut.MotionDir, Res, bPerson, Cut.EnergyJ);
		// W12 SWEEP: a person read "hdpe STUCK" (the spawn material id of the human actors)
		HudLast = FString::Printf(TEXT("%s  %s  %.0f J"), bPerson ? TEXT("person") : *Mfx.Id.ToString(), Res.bSevered ? TEXT("SEVERED") : (Res.bStuck ? TEXT("STUCK") : (Res.bDeflected && !Res.bCut ? TEXT("GLANCED") : (Res.bCut ? TEXT("CUT") : TEXT("-")))), Res.EnergyUsedJ);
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
		RecoilT = 0.12f;
		const float Bounce = FMath::Clamp(0.12f + Cut.SpeedMs * 0.009f, 0.12f, 0.36f);
		Beta.V *= -Bounce; Alpha.V *= -Bounce;
		Phase = EBRMeleePhase::Recover; PhaseT = 0.f; bHavePrev = false;
	}
	else if (Res.bStuck && !Res.bSevered)
	{
		StuckXf = SwordXf;
		StuckEye = Cam()->GetComponentLocation();
		PendingSlashS = 0.f;
		Phase = EBRMeleePhase::Stuck; PhaseT = 0.f; StuckIn = C; StuckPoint = Cut.PointCm; PullAccum = 0.f;
		{
			// W12 SWEEP: where what holds the blade is now (its bone for a body), for the auto-free when it moves away
			const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(C);
			StuckBone = Sk && Sk->GetBoneIndex(Hit.BoneName) != INDEX_NONE ? Hit.BoneName : NAME_None;
			StuckRef = !StuckBone.IsNone() ? Sk->GetBoneLocation(StuckBone) : C->GetComponentLocation();
		}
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
