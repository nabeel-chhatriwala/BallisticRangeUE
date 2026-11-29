#include "Weapon/BRWeaponTestLibrary.h"

#include "BallisticsSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Weapon/BRArmsComponent.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRRangeTargets.h"
#include "Weapon/BRShotSubsystem.h"
#include "Weapon/BRViewmodelComponent.h"
#include "Weapon/BRWeaponTypes.h"

namespace
{
UWorld* WorldOf(UObject* Ctx)
{
	return GEngine ? GEngine->GetWorldFromContextObject(Ctx, EGetWorldErrorMode::LogAndReturnNull) : nullptr;
}
}

FVector UBRWeaponTestLibrary::AdsMuzzle(FName GunId, FVector CamLoc, FRotator CamRot)
{
	const FBRGunDef* G = BRWeapon::FindGun(GunId);
	if (!G)
	{
		return CamLoc;
	}
	const FVector Local = BRWeapon::GunMmToRoot(G->MuzzleMm) - BRWeapon::GunMmToRoot(G->EyeMm);
	return FTransform(CamRot, CamLoc).TransformPosition(Local);
}

float UBRWeaponTestLibrary::DopeMrad(UObject* WorldContextObject, FName GunId, float RangeM)
{
	UWorld* World = WorldOf(WorldContextObject);
	UBRShotSubsystem* Shots = World ? World->GetSubsystem<UBRShotSubsystem>() : nullptr;
	if (!Shots)
	{
		return 0.0f;
	}
	FBallisticEnvironment E = Shots->Env;
	E.bWind = false;
	TArray<FBallisticDopeRow> Rows;
	if (!GetMutableDefault<UBallisticsSubsystem>()->GunDopeTable(GunId, E, {static_cast<double>(RangeM)}, Rows) || Rows.Num() == 0)
	{
		return 0.0f;
	}
	return static_cast<float>(Rows[0].DropMRAD);
}

FRotator UBRWeaponTestLibrary::AimAt(FVector EyeCm, FVector TargetCm)
{
	return (TargetCm - EyeCm).Rotation();
}

FString UBRWeaponTestLibrary::TestShot(UObject* WorldContextObject, FName GunId, FVector EyeCm, FRotator Aim, bool bNoWind, float ElevMrad)
{
	UWorld* World = WorldOf(WorldContextObject);
	UBRShotSubsystem* Shots = World ? World->GetSubsystem<UBRShotSubsystem>() : nullptr;
	if (!Shots || !BRWeapon::FindGun(GunId))
	{
		return FString();
	}
	const bool bWind = Shots->Env.bWind;
	if (bNoWind)
	{
		Shots->Env.bWind = false;
	}
	const FRotationMatrix M(Aim);
	const FVector F = M.GetUnitAxis(EAxis::X), R = M.GetUnitAxis(EAxis::Y), U = M.GetUnitAxis(EAxis::Z);
	const double Elev = Shots->ZeroAngle(GunId) + ElevMrad / 1000.0;
	FBRShotRequest Req;
	Req.GunId = GunId;
	Req.GunName = GunId.ToString();
	Req.MuzzleCm = AdsMuzzle(GunId, EyeCm, Aim);
	Req.Dir = (F + U * FMath::Tan(Elev)).GetSafeNormal();
	Req.EyeCm = EyeCm;
	Req.AimF = F;
	Req.AimR = R;
	Req.AimU = U;
	const FBRShotCard Card = Shots->FireImmediate(Req);
	Shots->Env.bWind = bWind;
	return FString::Printf(TEXT("%s | zero %.3f mrad | muzzle %s | impact %s"), *Card.ToString(), Shots->ZeroAngle(GunId) * 1000.0,
	                       *Req.MuzzleCm.ToString(), *Card.ImpactCm.ToString());
}

AActor* UBRWeaponTestLibrary::SpawnViewmodelPreview(UObject* WorldContextObject, FName GunId, FVector CamLoc, FRotator CamRot, float Ads, float FireAgeS, bool bArms)
{
	return SpawnViewmodelPreviewEx(WorldContextObject, GunId, CamLoc, CamRot, Ads, FireAgeS, bArms, -1.0f, -1.0f, false);
}

AActor* UBRWeaponTestLibrary::SpawnViewmodelPreviewEx(UObject* WorldContextObject, FName GunId, FVector CamLoc, FRotator CamRot, float Ads, float FireAgeS, bool bArms,
                                                     float ReloadT, float CycleT, bool bMuzzleFx)
{
	UWorld* World = WorldOf(WorldContextObject);
	if (!World)
	{
		return nullptr;
	}
	FActorSpawnParameters P;
	P.ObjectFlags = RF_Transient;
	AActor* A = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform(CamRot, CamLoc), P);
	if (!A)
	{
		return nullptr;
	}
	USceneComponent* Root = NewObject<USceneComponent>(A, TEXT("CameraRoot"));
	A->SetRootComponent(Root);
	Root->SetMobility(EComponentMobility::Movable);
	Root->RegisterComponent();
	A->SetActorTransform(FTransform(CamRot, CamLoc));
	UBRViewmodelComponent* Vm = NewObject<UBRViewmodelComponent>(A, TEXT("Viewmodel"));
	Vm->SetupAttachment(Root);
	Vm->RegisterComponent();
	Vm->SetFirstPersonRendering(false);
	if (!Vm->SetGun(GunId))
	{
		A->Destroy();
		return nullptr;
	}
	Vm->SetAdsImmediate(Ads);
	Vm->bQuiet = !bMuzzleFx;
	UBRViewmodelComponent::FInputs In;
	In.Dt = 1.0f / 60.0f;
	In.bWantAds = Ads > 0.5f;
	Vm->UpdatePose(In);
	UBRFxSubsystem* Fx = World->GetSubsystem<UBRFxSubsystem>();
	if (FireAgeS >= 0.0f)
	{
		if (Fx && bMuzzleFx)
		{
			Fx->DebugHoldFlash = FireAgeS + 1.0f;   // keep the flash layers on screen for the still
		}
		Vm->Fire(1.0f);
		for (float T = 0.0f; T < FireAgeS; T += In.Dt)
		{
			Vm->UpdatePose(In);
		}
		if (Fx && bMuzzleFx)
		{
			Fx->StepForTest(FireAgeS);
			Fx->DebugHoldFlash = 0.0f;
		}
	}
	if (ReloadT >= 0.0f)
	{
		Vm->DebugReloadAt(ReloadT);
		In.Dt = 1e-3f;
		Vm->UpdatePose(In);
	}
	if (CycleT >= 0.0f)
	{
		Vm->DebugCycleAt(CycleT);
		In.Dt = 1e-3f;
		Vm->UpdatePose(In);
	}
	if (bArms)
	{
		UBRArmsComponent* Arms = NewObject<UBRArmsComponent>(A, TEXT("Arms"));
		Arms->SetupAttachment(Root);
		Arms->RegisterComponent();
		Arms->SetFirstPersonRendering(false);
		if (Arms->InitArms() && Vm->GetGun())
		{
			FBRHandTarget Rt, Lt;
			Vm->GetHandTargets(Rt, Lt);
			Arms->Solve(*Vm->GetGun(), Rt, Lt, Vm->GetAds(), 0.0f);
			FString D = FString::Printf(TEXT("palmR target cam %s | "), *Rt.PalmCam.GetLocation().ToString());
			for (const TCHAR* B : {TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"), TEXT("index_01_r"), TEXT("index_03_r"), TEXT("thumb_03_r"), TEXT("hand_l"), TEXT("middle_03_l")})
			{
				D += FString::Printf(TEXT("%s %s | "), B, *Arms->GetBoneLocationByName(FName(B), EBoneSpaces::ComponentSpace).ToString());
			}
			UE_LOG(LogTemp, Display, TEXT("BRWARMS %s"), *D);
		}
	}
	return A;
}

FString UBRWeaponTestLibrary::TestImpact(UObject* WorldContextObject, int32 Surface, FVector Pos, FVector Normal, FVector Dir, float DistM, float EnergyJ, float StepS)
{
	UWorld* World = WorldOf(WorldContextObject);
	UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr;
	if (!Fx)
	{
		return TEXT("no fx");
	}
	Fx->Impact(static_cast<EBRSurface>(FMath::Clamp(Surface, 0, 6)), Pos, Normal, Dir, DistM, EnergyJ);
	Fx->StepForTest(StepS);
	return FString::Printf(TEXT("particles %d"), Fx->GetParticleCount());
}

FString UBRWeaponTestLibrary::TestBrass(UObject* WorldContextObject, FName GunId, FVector Pos, FVector Vel, int32 Count, float StepS)
{
	UWorld* World = WorldOf(WorldContextObject);
	UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr;
	const FBRGunDef* G = BRWeapon::FindGun(GunId);
	if (!Fx || !G)
	{
		return TEXT("no fx / gun");
	}
	for (int32 I = 0; I < Count; ++I)
	{
		Fx->EjectCase(*G, Pos + FVector(0, I * 3.0, 0), FQuat::Identity, Vel + FMath::VRand() * 40.0f, FVector(200.0f, 1200.0f, 300.0f), 1.0f, false);
	}
	Fx->StepForTest(StepS);
	return FString::Printf(TEXT("brass %d"), Fx->GetBrassCount());
}

void UBRWeaponTestLibrary::FxClear(UObject* WorldContextObject)
{
	UWorld* World = WorldOf(WorldContextObject);
	if (UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr)
	{
		Fx->ClearAll();
	}
}

FString UBRWeaponTestLibrary::DescribeTargets(UObject* WorldContextObject)
{
	UWorld* World = WorldOf(WorldContextObject);
	UBRTargetSubsystem* T = World ? World->GetSubsystem<UBRTargetSubsystem>() : nullptr;
	return T ? T->DescribeTargets() : FString(TEXT("no target subsystem"));
}

FString UBRWeaponTestLibrary::PokeTarget(UObject* WorldContextObject, int32 Index, float EnergyJ, float DiameterM, float Seconds)
{
	UWorld* World = WorldOf(WorldContextObject);
	UBRTargetSubsystem* T = World ? World->GetSubsystem<UBRTargetSubsystem>() : nullptr;
	if (!T || T->BindTargets() == 0 || !T->GetTargets().IsValidIndex(Index))
	{
		return TEXT("no target");
	}
	const UBRTargetSubsystem::FTarget& Tg = T->GetTargets()[Index];
	const FVector Dir = -Tg.Normal;
	const FBRTargetHit H = T->RegisterHit(Index, Tg.CenterCm, Dir, EnergyJ, DiameterM);
	float MaxAng = 0.0f;
	for (float S = 0.0f; S < Seconds; S += 1.0f / 60.0f)
	{
		T->Tick(1.0f / 60.0f);
		MaxAng = FMath::Max(MaxAng, FMath::Abs(static_cast<float>(T->GetTargets()[Index].Swing.X)));
	}
	const UBRTargetSubsystem::FTarget& Tg2 = T->GetTargets()[Index];
	return FString::Printf(TEXT("%s hit u=%.3f v=%.3f | max swing %.1f deg | now swing x=%.2f deg y=%.2f deg | plate %s"), *H.Label, H.U, H.V,
	                       FMath::RadiansToDegrees(MaxAng), FMath::RadiansToDegrees(Tg2.Swing.X), FMath::RadiansToDegrees(Tg2.Swing.Z),
	                       Tg2.Plate.IsValid() ? *Tg2.Plate->GetComponentLocation().ToString() : TEXT("-"));
}
