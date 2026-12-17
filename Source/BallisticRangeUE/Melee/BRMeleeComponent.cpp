// BRMeleeComponent.cpp -- W7 MELEE: katana handling, input, stance, draw / sheathe, arms IK, console commands.
// The swing dynamics and the contact sweep are in BRMeleeSwing.cpp.
#include "Melee/BRMeleeComponent.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "EngineUtils.h"
#include "Containers/Ticker.h"
#include "Components/PrimitiveComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Kismet/GameplayStatics.h"
#include "UI/BRGameFlowSubsystem.h"
#include "Sound/SoundBase.h"
#include "Weapon/BRArmsComponent.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Weapon/BRWeaponTypes.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRMelee, Log, All);

namespace
{
	FVector JVec(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, const FVector& Def)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (O.IsValid() && O->TryGetArrayField(Key, A) && A->Num() >= 3)
		{
			return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
		}
		return Def;
	}
}

UBRMeleeComponent::UBRMeleeComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

ABRWeaponCharacter* UBRMeleeComponent::Chr() const { return Cast<ABRWeaponCharacter>(GetOwner()); }
UCameraComponent* UBRMeleeComponent::Cam() const { ABRWeaponCharacter* C = Chr(); return C ? C->Camera.Get() : nullptr; }

void UBRMeleeComponent::LoadConfig()
{
	const double Now = FPlatformTime::Seconds();
	if (bCfgLoaded && Now - CfgLoadedAt < 2.0)
	{
		return;
	}
	CfgLoadedAt = Now;
	const TSharedPtr<FJsonObject> K = BRData::LoadJsonFile(BRData::Root() / TEXT("Melee/katana.json"));
	if (K.IsValid())
	{
		MassKg = BRData::Num(K, TEXT("massKg"), MassKg);
		ArmMassKg = BRData::Num(K, TEXT("armEffectiveMassKg"), ArmMassKg);
		EdgeSharpness = BRData::Num(K, TEXT("edgeSharpness"), EdgeSharpness);
		EdgeAngleDeg = BRData::Num(K, TEXT("edgeAngleDeg"), EdgeAngleDeg);
		ArmTorqueAcc = BRData::Num(K, TEXT("armMaxAccRadS2"), ArmTorqueAcc);
		WristTorqueAcc = BRData::Num(K, TEXT("wristMaxAccRadS2"), WristTorqueAcc);
		StaminaDrainWind = BRData::Num(K, TEXT("stamina.windDrainPerS"), StaminaDrainWind);
		StaminaCostCut = BRData::Num(K, TEXT("stamina.cutCost"), StaminaCostCut);
		StaminaRegen = BRData::Num(K, TEXT("stamina.regenPerS"), StaminaRegen);
		if (!bStanceLocked)
		{
			PivotCm = JVec(K, TEXT("pivotCm"), PivotCm);
			bSwingPivotData = K->HasField(TEXT("swingPivotCm"));   // W12 SWEEP
			SwingPivotCm = JVec(K, TEXT("swingPivotCm"), PivotCm);
			SwingPivotRate = BRData::Num(K, TEXT("swingPivotRate"), SwingPivotRate);
			SwingReachAddCm = BRData::Num(K, TEXT("swingReachAddCm"), 0.0);
			SwingReachLead = FMath::Max(1.0, BRData::Num(K, TEXT("swingReachLead"), 1.0));
			StuckFreeCm = BRData::Num(K, TEXT("stuckFreeCm"), StuckFreeCm);
			CutBlendRate = BRData::Num(K, TEXT("cutBlendRate"), 7.0);
			StanceRoll = BRData::Num(K, TEXT("stance.rollDeg"), StanceRoll);
			StanceBladeYaw = BRData::Num(K, TEXT("stance.bladeYawDeg"), StanceBladeYaw);
			StanceAlpha = BRData::Num(K, TEXT("stance.alphaDeg"), StanceAlpha);
			StancePivotY = BRData::Num(K, TEXT("stance.handsRightCm"), StancePivotY);
			StanceYaw = BRData::Num(K, TEXT("stance.yawDeg"), StanceYaw);
			StanceBeta = BRData::Num(K, TEXT("stance.betaDeg"), StanceBeta);
			StanceRh = BRData::Num(K, TEXT("stance.reachCm"), StanceRh);
		}
		TsukaRadiusCm = BRData::Num(K, TEXT("tsukaRadiusCm"), TsukaRadiusCm);
		HandBackR = JVec(K, TEXT("handRightBack"), HandBackR).GetSafeNormal();
		HandFingR = JVec(K, TEXT("handRightFingers"), HandFingR).GetSafeNormal();
		HandBackL = JVec(K, TEXT("handLeftBack"), HandBackL).GetSafeNormal();
		HandFingL = JVec(K, TEXT("handLeftFingers"), HandFingL).GetSafeNormal();
	}
	// geometry from the Blender asset (katana_geometry.json), else an analytic blade (70 cm, sori 1.6, 3.2 -> 2.2 cm)
	const TSharedPtr<FJsonObject> G = BRData::LoadJsonFile(BRData::Root() / TEXT("Melee/katana_geometry.json"));
	EdgeLocal.Reset();
	bool bGeo = false;
	if (G.IsValid())
	{
		const TArray<TSharedPtr<FJsonValue>>* E = nullptr;
		if (G->TryGetArrayField(TEXT("edge"), E) && E->Num() >= 4)
		{
			for (const TSharedPtr<FJsonValue>& V : *E)
			{
				const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
				if (V->TryGetArray(P) && P->Num() >= 3)
				{
					EdgeLocal.Add(FVector((*P)[0]->AsNumber(), (*P)[1]->AsNumber(), (*P)[2]->AsNumber()));
				}
			}
			bGeo = EdgeLocal.Num() >= 4;
		}
		GripRightCm = JVec(G, TEXT("gripRightCm"), GripRightCm);
		GripLeftCm = JVec(G, TEXT("gripLeftCm"), GripLeftCm);
		MassKg = BRData::Num(G, TEXT("totalMassKg"), MassKg);
		ComCm = BRData::Num(G, TEXT("comCm"), ComCm);
		IcomKgM2 = BRData::Num(G, TEXT("inertiaAboutComKgM2"), IcomKgM2);
		KasaneMm = BRData::Num(G, TEXT("kasaneBaseMm"), KasaneMm);
	}
	if (!bGeo)
	{
		EdgeLocal.Reset();
		const float L = 70.f;
		for (int32 I = 0; I < 36; ++I)
		{
			const float U = I / 35.f;
			const float W = FMath::Lerp(3.2f, 2.2f, U);
			EdgeLocal.Add(FVector(U * L, 0.f, -0.5f * W * 0.6f - 4.f * 1.6f * U * (1.f - U) + 1.6f * U * U));
		}
	}
	{
		const TSharedPtr<FJsonObject> Sj = BRData::LoadJsonFile(BRData::Root() / TEXT("Melee/sounds.json"));
		const TSharedPtr<FJsonObject>* Map = nullptr;
		if (Sj.IsValid() && Sj->TryGetObjectField(TEXT("sounds"), Map))
		{
			SoundPaths.Reset();
			for (const auto& Kv : (*Map)->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
				if (Kv.Value.IsValid() && Kv.Value->TryGetArray(Arr))
				{
					TArray<FString>& L = SoundPaths.FindOrAdd(FName(*FString(*Kv.Key)));
					for (const TSharedPtr<FJsonValue>& V : *Arr) { L.Add(V->AsString()); }
				}
			}
		}
	}
	bCfgLoaded = true;
}

void UBRMeleeComponent::PlaySfx(FName Key, const FVector& Loc, float Vol, float Pitch)
{
	const TArray<FString>* L = SoundPaths.Find(Key);
	UWorld* W = GetWorld();
	if (!L || L->Num() == 0 || !W) { return; }
	const FString& P = (*L)[FMath::RandRange(0, L->Num() - 1)];
	TObjectPtr<USoundBase>* Found = SoundCache.Find(P);
	USoundBase* S = Found ? Found->Get() : nullptr;
	if (!S)
	{
		S = LoadObject<USoundBase>(nullptr, *P, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (S) { SoundCache.Add(P, S); }
	}
	if (S) { UGameplayStatics::PlaySoundAtLocation(W, S, Loc, Vol, Pitch); }
}

void UBRMeleeComponent::BeginPlay()
{
	Super::BeginPlay();
	LoadConfig();
	if (AActor* O = GetOwner())
	{
		AddTickPrerequisiteActor(O);
	}
	SetComponentTickEnabled(true);
}

bool UBRMeleeComponent::EnsureVisuals()
{
	UCameraComponent* C = Cam();
	AActor* O = GetOwner();
	if (!C || !O)
	{
		return false;
	}
	if (!Katana)
	{
		Katana = NewObject<UStaticMeshComponent>(O, TEXT("MeleeKatana"));
		Katana->SetupAttachment(C);
		Katana->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Katana->SetGenerateOverlapEvents(false);
		Katana->CastShadow = true;
		Katana->bCastDynamicShadow = true;
		Katana->bReceivesDecals = false;
		Katana->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::None;   // world-space: what you see is where the edge is
		UStaticMesh* M = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Melee/Katana/SM_Katana.SM_Katana"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!M)
		{
			M = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
			Katana->SetRelativeScale3D(FVector(0.7f, 0.007f, 0.03f));   // placeholder blade until the asset exists
			UE_LOG(LogBRMelee, Warning, TEXT("SM_Katana missing: placeholder blade"));
		}
		Katana->SetStaticMesh(M);
		Katana->RegisterComponent();
		Katana->SetVisibility(false);
		BladeMid = Katana->CreateDynamicMaterialInstance(0);
	}
	if (!Saya)
	{
		Saya = NewObject<UStaticMeshComponent>(O, TEXT("MeleeSaya"));
		Saya->SetupAttachment(C);
		Saya->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Saya->SetGenerateOverlapEvents(false);
		Saya->CastShadow = true;
		Saya->bReceivesDecals = false;
		Saya->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::None;
		if (UStaticMesh* Sm = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Melee/Katana/SM_Katana_Saya.SM_Katana_Saya"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Saya->SetStaticMesh(Sm);
		}
		Saya->RegisterComponent();
		Saya->SetVisibility(false);
	}
	if (!Arms)
	{
		Arms = NewObject<UBRArmsComponent>(O, TEXT("MeleeArms"));
		Arms->bWorldShadowTwin = false;
		Arms->SetupAttachment(C);
		Arms->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::None;
		Arms->RegisterComponent();
		if (!Arms->InitArms())
		{
			UE_LOG(LogBRMelee, Warning, TEXT("melee arms mesh missing"));
		}
		Arms->SetVisibility(false);
	}
	return true;
}

void UBRMeleeComponent::SetEquipped(bool bOn)
{
	if (bOn == bEquipped && (!bOn || Phase != EBRMeleePhase::Sheathing))
	{
		return;
	}
	if (bOn)
	{
		StartDraw();
	}
	else
	{
		bEquipped = false;
		Phase = EBRMeleePhase::Holstered;
		bLmb = bRmb = false;
		PendingSlashS = 0.f;
		StuckIn.Reset();
		LookHist.Reset();
		if (Katana) { Katana->SetVisibility(false); }
		if (Saya) { Saya->SetVisibility(false); }
		if (Arms) { Arms->SetVisibility(false); }
		BloodAmount = 0.f;
		if (BladeMid) { BladeMid->SetScalarParameterValue(TEXT("BloodAmount"), 0.f); }
	}
}

void UBRMeleeComponent::StartDraw()
{
	if (!EnsureVisuals())
	{
		return;
	}
	LoadConfig();
	bEquipped = true;
	Phase = EBRMeleePhase::Drawing;
	PhaseT = 0.f;
	StanceBlend = StanceTarget = 1.f;
	SwingPivotBlend = StepInCm = RecoilT = 0.f;
	PendingSlashS = 0.f;
	YawOfs = PitchOfs = RollOfs = 0.f;
	bCutYawSolved = false;
	// start low at the left hip, the servo brings it up to chudan
	const FPose S = StancePose();
	Beta = FDof(); Alpha = FDof(); Rh = FDof(); Psi = FDof(); Roll = FDof();
	Beta.X = FMath::DegreesToRadians(-80.f); Alpha.X = FMath::DegreesToRadians(-50.f);
	Rh.X = 28.f; Psi.X = FMath::DegreesToRadians(-20.f);
	Plan = FSwingPlan();
	Plan.Dir = -1.f;
	bHavePrev = false;
	Katana->SetVisibility(true);
	Arms->SetVisibility(true);
	if (Saya) { Saya->SetVisibility(true); }
	BloodAmount = 0.f;
	if (BladeMid) { BladeMid->SetScalarParameterValue(TEXT("BloodAmount"), 0.f); }
	if (UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this))
	{
		Flow->Toast(FText::FromString(TEXT("KATANA   LMB slash   hold LMB + move = aimed cut   F thrust   RMB guard   5 sheathe")), 6.0f);
	}
	if (Cam()) { PlaySfx("saya_draw", Cam()->GetComponentTransform().TransformPosition(FVector(8, -22, -64)), 0.9f); }
	UE_LOG(LogBRMelee, Log, TEXT("katana drawn (stance beta %.0f alpha %.0f)"), S.Beta, S.Alpha);
}

void UBRMeleeComponent::StartSheathe()
{
	if (Cam()) { PlaySfx("saya_sheathe", Cam()->GetComponentTransform().TransformPosition(FVector(8, -22, -64)), 0.9f); }
	PendingSlashS = 0.f;
	Phase = EBRMeleePhase::Sheathing;
	PhaseT = 0.f;
	bLmb = bRmb = false;
}

bool UBRMeleeComponent::HandleKey(const FKey& Key, bool bPressed)
{
	if (!bPressed)
	{
		return false;
	}
	if (Key == EKeys::Five)
	{
		if (bEquipped && Phase != EBRMeleePhase::Sheathing) { StartSheathe(); }
		else if (!bEquipped) { StartDraw(); }
		return true;
	}
	// LEAD 2026-11-28: F5 belongs to third person (UBRThirdPersonComponent, lower priority); swallowing it here meant third
	// person could never be toggled in play (and the engine's F5 debug view mode switched to shader complexity instead).
	if (bEquipped && (Key == EKeys::One || Key == EKeys::Two || Key == EKeys::Three || Key == EKeys::Four))
	{
		SetEquipped(false);   // back to the guns
		return false;
	}
	if (bEquipped && Key == EKeys::F)
	{
		if (Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Recover || Phase == EBRMeleePhase::Guard)
		{
			FSwingPlan P;
			bScripted = false;
			YawOfs = PitchOfs = RollOfs = 0.f;
			PendingSlashS = 0.f;
			MakePlan(EBRCutKind::Tsuki, 1.f, 0.9f, P);
			HitThisSwing.Reset();
			StartSwing(P);
		}
		return true;
	}
	if (bEquipped && Phase == EBRMeleePhase::Stuck && Key == EKeys::S)
	{
		FreeBlade();
	}
	return false;
}

bool UBRMeleeComponent::HandlePrimary(bool bPressed)
{
	if (!bEquipped)
	{
		return false;
	}
	bLmb = bPressed;
	if (bPressed)
	{
		if (Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Recover || Phase == EBRMeleePhase::Guard)
		{
			BeginWind();
		}
		else if (Phase == EBRMeleePhase::Drawing || Phase == EBRMeleePhase::Cutting)
		{
			PendingSlashS = 0.18f;
		}
		else if (Phase == EBRMeleePhase::Stuck)
		{
			FreeBlade();
		}
	}
	else if (Phase == EBRMeleePhase::Winding)
	{
		ReleaseCut();
	}
	return true;
}

bool UBRMeleeComponent::HandleSecondary(bool bPressed)
{
	if (!bEquipped)
	{
		return false;
	}
	bRmb = bPressed;
	if (bPressed)
	{
		PendingSlashS = 0.f;
		if (Phase == EBRMeleePhase::Winding) { Phase = EBRMeleePhase::Guard; PhaseT = 0.f; return true; }
		if (Phase == EBRMeleePhase::Stuck) { FreeBlade(); }
		else if (Phase == EBRMeleePhase::Ready || Phase == EBRMeleePhase::Recover) { Phase = EBRMeleePhase::Guard; PhaseT = 0.f; }
	}
	else if (Phase == EBRMeleePhase::Guard)
	{
		Phase = EBRMeleePhase::Recover;
		PhaseT = 0.f;
	}
	return true;
}

bool UBRMeleeComponent::HandleLook(FVector2D& Delta)
{
	if (!bEquipped)
	{
		return false;
	}
	if (!Delta.IsNearlyZero())
	{
		const double Now2 = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		LookHist.Add({Now2, Delta});
		while (LookHist.Num() > 0 && Now2 - LookHist[0].T > 0.5) { LookHist.RemoveAt(0); }
	}
	if (Phase == EBRMeleePhase::Winding)
	{
		Mouse += Delta;
		const float M = Mouse.Size();
		if (M > 400.f) { Mouse *= 400.f / M; }
		if (HoldT > 0.22f)   // a click keeps its camera; only a real hold freezes the view to aim the cut
		{
			Delta = FVector2D::ZeroVector;
			return true;
		}
		return false;
	}
	if (Phase == EBRMeleePhase::Stuck)
	{
		PullAccum += FMath::Max(0.f, -static_cast<float>(Delta.Y));
		if (PullAccum > 60.f) { FreeBlade(); }
		Delta = FVector2D::ZeroVector;
		return true;
	}
	if (Phase == EBRMeleePhase::Cutting)
	{
		Delta *= 0.15f;   // a committed cut: the head barely turns
	}
	return false;
}

float UBRMeleeComponent::GetMoveScale() const
{
	if (!bEquipped) { return 1.f; }
	switch (Phase)
	{
	case EBRMeleePhase::Winding: return 0.55f;
	case EBRMeleePhase::Cutting: return 0.35f;
	case EBRMeleePhase::Stuck: return 0.2f;
	case EBRMeleePhase::Recover: return 0.7f;
	case EBRMeleePhase::Guard: return 0.6f;
	default: return 0.9f;
	}
}

void UBRMeleeComponent::BeginWind()
{
	UpdateCutDist();   // W12 SWEEP
	Phase = EBRMeleePhase::Winding;
	PhaseT = 0.f;
	HoldT = 0.f;
	Mouse = FVector2D::ZeroVector;
	HitThisSwing.Reset();
}

void UBRMeleeComponent::FreeBlade()
{
	if (Phase != EBRMeleePhase::Stuck) { return; }
	UE_LOG(LogBRMelee, Log, TEXT("blade freed (pulled back %.0f)"), PullAccum);
	if (Katana) { PlaySfx("pull_free", Katana->GetComponentLocation(), 0.8f); }
	StuckIn.Reset();
	RecoilT = 0.12f;
	PullAccum = 0.f;
	Phase = EBRMeleePhase::Recover;
	PhaseT = 0.f;
}

void UBRMeleeComponent::GetGripWorld(FTransform& R, FTransform& L) const
{
	auto Palm = [this](const FVector& Grip, const FVector& Back, const FVector& Fing)
	{
		const FVector Pos = Grip + Back * TsukaRadiusCm;
		return FTransform(FRotationMatrix::MakeFromXZ(Fing, Back).ToQuat(), Pos) * SwordXf;
	};
	R = Palm(GripRightCm, HandBackR, HandFingR);
	L = Palm(GripLeftCm, HandBackL, HandFingL);
}

void UBRMeleeComponent::SolveArms(float Dt)
{
	UCameraComponent* C = Cam();
	if (!Arms || !C)
	{
		return;
	}
	static FBRGunDef G = []
	{
		FBRGunDef D;
		D.Id = "katana";
		D.ShoulderR = FVector(0.17, -0.22, 0.12);
		D.ShoulderL = FVector(-0.17, -0.22, 0.12);
		D.PoleR = FVector(0.5, -1.0, 0.1);
		D.PoleL = FVector(-0.5, -1.0, 0.1);
		return D;
	}();
	FTransform PR, PL;
	GetGripWorld(PR, PL);
	FBRHandTarget Rt, Lt;
	Rt.bValid = Lt.bValid = true;
	Rt.Pose = Lt.Pose = FName("grip");
	Rt.PalmCam = PR.GetRelativeTransform(C->GetComponentTransform());
	Lt.PalmCam = PL.GetRelativeTransform(C->GetComponentTransform());
	Arms->Solve(G, Rt, Lt, 0.f, Dt);
}

FString UBRMeleeComponent::StatusString() const
{
	static const TCHAR* Names[] = { TEXT("Holstered"), TEXT("Drawing"), TEXT("Ready"), TEXT("Winding"), TEXT("Cutting"), TEXT("Recover"), TEXT("Stuck"), TEXT("Guard"), TEXT("Sheathing") };
	const UCameraComponent* Cm = Cam();
	const FVector CL = Cm ? Cm->GetComponentLocation() : FVector::ZeroVector;
	const FRotator CR = Cm ? Cm->GetComponentRotation() : FRotator::ZeroRotator;
	return FString::Printf(TEXT("cam %s rot %s sword %s | katana %s phase %s stamina %.2f tip peak %.1f m/s last energy %.0f J cuts %d tick %.3f ms | %s"), *CL.ToString(), *CR.ToString(), *SwordXf.GetLocation().ToString(), bEquipped ? TEXT("EQUIPPED") : TEXT("holstered"),
	                       Names[static_cast<int32>(Phase)], Stamina, PeakTipSpeed, LastEnergyJ, CutsDone, TickMsAvg, *LastCutLog);
}

// ───────────────────────────── console ─────────────────────────────
namespace
{
	UBRMeleeComponent* FindMelee()
	{
		if (!GEngine) { return nullptr; }
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			UWorld* W = Ctx.World();
			if (!W || !W->IsGameWorld()) { continue; }
			if (APlayerController* Pc = W->GetFirstPlayerController())
			{
				if (APawn* P = Pc->GetPawn())
				{
					if (UBRMeleeComponent* M = P->FindComponentByClass<UBRMeleeComponent>()) { return M; }
				}
			}
		}
		return nullptr;
	}
	FAutoConsoleCommand CmdEquip(TEXT("br.melee.Equip"), TEXT("Draw (or sheathe) the katana."), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
	{
		if (UBRMeleeComponent* M = FindMelee())
		{
			const bool bOn = A.Num() > 0 ? FCString::Atoi(*A[0]) != 0 : !M->IsEquipped();
			M->SetEquipped(bOn);
		}
		else { UE_LOG(LogBRMelee, Warning, TEXT("br.melee.Equip: no BRMeleeComponent on the player (body.json extensions)")); }
	}));
	FAutoConsoleCommand CmdSwing(TEXT("br.melee.Swing"), TEXT("br.melee.Swing <kesa|yoko|kiriage|shomen|tsuki> [power=0..1] [yaw=deg] [pitch=deg] [side=1|-1]"), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
	{
		UBRMeleeComponent* M = FindMelee();
		if (!M || A.Num() < 1) { UE_LOG(LogBRMelee, Warning, TEXT("br.melee.Swing: no melee component / no direction")); return; }
		EBRCutKind K = EBRCutKind::Shomen;
		const FString D = A[0].ToLower();
		if (D.StartsWith(TEXT("kes"))) { K = EBRCutKind::Kesa; }
		else if (D.StartsWith(TEXT("yok"))) { K = EBRCutKind::Yoko; }
		else if (D.StartsWith(TEXT("kiri"))) { K = EBRCutKind::KiriAge; }
		else if (D.StartsWith(TEXT("tsu"))) { K = EBRCutKind::Tsuki; }
		float Power = 1.f, Yaw = 0.f, Pitch = 0.f, Roll = 0.f;
		int32 Side = 1;
		for (int32 I = 1; I < A.Num(); ++I)
		{
			FString Key, Val;
			if (!A[I].Split(TEXT("="), &Key, &Val)) { Val = A[I]; Key = I == 1 ? TEXT("power") : I == 2 ? TEXT("yaw") : TEXT("pitch"); }
			if (Key == TEXT("power")) { Power = FCString::Atof(*Val); }
			else if (Key == TEXT("yaw")) { Yaw = FCString::Atof(*Val); }
			else if (Key == TEXT("pitch")) { Pitch = FCString::Atof(*Val); }
			else if (Key == TEXT("roll")) { Roll = FCString::Atof(*Val); }
			else if (Key == TEXT("side")) { Side = FCString::Atoi(*Val) < 0 ? -1 : 1; }
		}
		if (!M->IsEquipped()) { M->SetEquipped(true); }
		if (!M->ScriptedSwing(K, Power, Yaw, Pitch, Side, Roll)) { UE_LOG(LogBRMelee, Warning, TEXT("br.melee.Swing: busy (phase %d), try again"), static_cast<int32>(M->GetPhase())); }
	}));
	FAutoConsoleCommandWithWorldAndArgs CmdProbe(TEXT("br.melee.Probe"), TEXT("Logs the bounds of every BRTameshi actor (placement debugging)."), FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			if (It->ActorHasTag(TEXT("BRTameshi")))
			{
				const FBox B = It->GetComponentsBoundingBox(true);
				UE_LOG(LogBRMelee, Display, TEXT("BRMELEE probe %s loc %s bounds %s .. %s"), *It->GetName(), *It->GetActorLocation().ToCompactString(), *B.Min.ToCompactString(), *B.Max.ToCompactString());
			}
		}
	}));
	// br.input.Key <Key> [hold_s=0.05] [dx=0] [dy=0] [lead_s=0]: REAL input through the player controller (the player's own path:
	// PlayerInput -> the character's key / axis bindings). The mouse counts dx / dy (dy > 0 = up) are spread evenly over the lead
	// time before the press (a mouse flick then a click) or, when lead is 0, over the hold time (held button + moving mouse).
	FAutoConsoleCommandWithWorldAndArgs CmdInputKey(TEXT("br.input.Key"), TEXT("br.input.Key <Key> [hold_s] [dx dy] [lead_s]: simulated real key / mouse input"), FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 1) { return; }
		APlayerController* Pc = W->GetFirstPlayerController();
		const FKey K(*A[0]);
		if (!Pc || !K.IsValid()) { UE_LOG(LogBRMelee, Warning, TEXT("br.input.Key: no player controller or bad key '%s'"), A.Num() ? *A[0] : TEXT("")); return; }
		struct FJob { TWeakObjectPtr<APlayerController> Pc; FKey Key; float Hold, Dx, Dy, Lead, T = 0.f; bool bPressed = false; };
		TSharedRef<FJob> J = MakeShared<FJob>();
		J->Pc = Pc; J->Key = K;
		J->Hold = A.Num() > 1 ? FCString::Atof(*A[1]) : 0.05f;
		J->Dx = A.Num() > 2 ? FCString::Atof(*A[2]) : 0.f;
		J->Dy = A.Num() > 3 ? FCString::Atof(*A[3]) : 0.f;
		J->Lead = A.Num() > 4 ? FCString::Atof(*A[4]) : 0.f;
		UE_LOG(LogBRMelee, Display, TEXT("BRINPUT %s hold %.2f dx %.0f dy %.0f lead %.2f"), *A[0], J->Hold, J->Dx, J->Dy, J->Lead);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([J](float Dt)
		{
			APlayerController* P = J->Pc.Get();
			if (!P) { return false; }
			const bool bMouseMove = FMath::Abs(J->Dx) + FMath::Abs(J->Dy) > 0.f;
			const float Span = J->Lead > 0.f ? J->Lead : J->Hold;
			const bool bMovePhase = bMouseMove && ((J->Lead > 0.f && !J->bPressed) || (J->Lead <= 0.f && J->bPressed));
			if (bMovePhase && Span > 0.f)
			{
				const float F = FMath::Min(Dt, Span) / Span;   // counts this frame; the character divides the axis by 0.07
				P->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseX, IE_Axis, J->Dx * F * 0.07f));
				P->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::MouseY, IE_Axis, J->Dy * F * 0.07f));
			}
			J->T += Dt;
			if (!J->bPressed && J->T >= J->Lead)
			{
				J->bPressed = true;
				J->T = 0.f;
				P->InputKey(FInputKeyEventArgs::CreateSimulated(J->Key, IE_Pressed, 1.f));
				return true;
			}
			if (J->bPressed && J->T >= J->Hold)
			{
				P->InputKey(FInputKeyEventArgs::CreateSimulated(J->Key, IE_Released, 0.f));
				return false;
			}
			return true;
		}));
	}));
	FAutoConsoleCommand CmdStance(TEXT("br.melee.Stance"), TEXT("br.melee.Stance <rollDeg> <bladeYawDeg> <alphaDeg> <handsRightCm> <pivotZ> <yawDeg> <betaDeg> <reachCm>"), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
	{
		if (UBRMeleeComponent* M = FindMelee(); M && A.Num() >= 8)
		{
			M->SetStance(FCString::Atof(*A[0]), FCString::Atof(*A[1]), FCString::Atof(*A[2]), FCString::Atof(*A[3]), FCString::Atof(*A[4]), FCString::Atof(*A[5]), FCString::Atof(*A[6]), FCString::Atof(*A[7]));
		}
	}));
	FAutoConsoleCommand CmdStatus(TEXT("br.melee.Status"), TEXT("Katana state, stamina, last cut."), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>&)
	{
		if (UBRMeleeComponent* M = FindMelee()) { UE_LOG(LogBRMelee, Display, TEXT("BRMELEE %s"), *M->StatusString()); }
		else { UE_LOG(LogBRMelee, Display, TEXT("BRMELEE no melee component")); }
	}));
}
