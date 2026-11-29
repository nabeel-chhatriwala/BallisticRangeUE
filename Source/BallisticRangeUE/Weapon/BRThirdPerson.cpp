#include "Weapon/BRThirdPerson.h"

#include "Camera/CameraComponent.h"
#include "CanvasItem.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/Canvas.h"
#include "Debug/DebugDrawService.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "GameFramework/SpringArmComponent.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "UI/BRGameFlowSubsystem.h"
#include "RenderCore.h"
#include "Misc/App.h"
#include "HAL/PlatformTime.h"
#include "Melee/BRMeleeComponent.h"
#include "Weapon/BRBody.h"
#include "Weapon/BRShotSubsystem.h"
#include "Weapon/BRViewmodelComponent.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Weapon/BRWeaponTypes.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRTps, Log, All);

namespace
{
FString CfgPath() { return BRData::Root() / TEXT("thirdperson.json"); }

UBRThirdPersonComponent* FindTps(UWorld* W)
{
	if (!W)
	{
		return nullptr;
	}
	for (TActorIterator<ABRWeaponCharacter> It(W); It; ++It)
	{
		if (UBRThirdPersonComponent* T = It->FindComponentByClass<UBRThirdPersonComponent>())
		{
			return T;
		}
	}
	return nullptr;
}

FAutoConsoleCommandWithWorldAndArgs GCmdToggle(TEXT("br.tps.Toggle"), TEXT("Third person on / off: br.tps.Toggle [0|1] (no argument = flip)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		UBRThirdPersonComponent* T = FindTps(W);
		if (!T)
		{
			UE_LOG(LogBRTps, Warning, TEXT("br.tps.Toggle: no BRThirdPersonComponent (body.json extensions)"));
			return;
		}
		if (Args.Num() > 0) { T->SetThirdPerson(FCString::Atoi(*Args[0]) != 0); } else { T->Toggle(); }
		UE_LOG(LogBRTps, Display, TEXT("%s"), *T->Status());
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdShoulder(TEXT("br.tps.Shoulder"), TEXT("Swap the camera shoulder (br.tps.Shoulder [l|r])."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		UBRThirdPersonComponent* T = FindTps(W);
		if (!T) { return; }
		T->SwapShoulder();
		UE_LOG(LogBRTps, Display, TEXT("%s"), *T->Status());
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdStatus(TEXT("br.tps.Status"), TEXT("Third-person state: on / owns camera / shoulder / camera distance / aim point."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		UBRThirdPersonComponent* T = FindTps(W);
		UE_LOG(LogBRTps, Display, TEXT("%s"), T ? *T->Status() : TEXT("TPS: no component"));
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdShoot(TEXT("br.tps.Shoot"), TEXT("Pull the player's trigger n times (the real Fire(), so the third-person shot override is used): br.tps.Shoot [n]."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W) { return; }
		for (TActorIterator<ABRWeaponCharacter> It(W); It; ++It)
		{
			It->DebugSetRounds(99);
			It->Fire();
			break;
		}
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdFootMeter(TEXT("br.tps.FootMeter"), TEXT("Measure the stance-foot slide of the body over n seconds (world speed of the lower foot while it is on the ground): br.tps.FootMeter [seconds]."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRThirdPersonComponent* T = FindTps(W))
		{
			T->StartFootMeter(Args.Num() > 0 ? FCString::Atof(*Args[0]) : 4.0f);
		}
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdKey(TEXT("br.tps.Key"), TEXT("Test: hold / release a key on the player controller: br.tps.Key <W|A|S|D|LeftShift|C|SpaceBar...> <1|0>."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W || Args.Num() < 2) { return; }
		for (TActorIterator<ABRWeaponCharacter> It(W); It; ++It)
		{
			if (APlayerController* Pc = Cast<APlayerController>(It->GetController()))
			{
				const bool bDown = FCString::Atoi(*Args[1]) != 0;
				Pc->InputKey(FInputKeyParams(FKey(*Args[0]), bDown ? IE_Pressed : IE_Released, bDown ? 1.0 : 0.0, false));
			}
			break;
		}
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdProbe(TEXT("br.tps.Probe"), TEXT("Test: distance to the nearest ECC_Camera blocker in 16 horizontal directions around the player (150 cm up, 40 m)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W) { return; }
		for (TActorIterator<ABRWeaponCharacter> It(W); It; ++It)
		{
			const FVector O = It->GetActorLocation() + FVector(0, 0, 60);
			FString Line = FString::Printf(TEXT("TPS_PROBE from %s:"), *O.ToString());
			for (int32 I = 0; I < 16; ++I)
			{
				const FVector D = FRotator(0, I * 22.5f, 0).Vector();
				FHitResult H;
				FCollisionQueryParams Q(SCENE_QUERY_STAT(BRTpsProbe), false, *It);
				const bool bHit = W->LineTraceSingleByChannel(H, O, O + D * 4000.0f, ECC_Camera, Q);
				Line += FString::Printf(TEXT(" yaw%.0f=%s"), I * 22.5f, bHit ? *FString::Printf(TEXT("%.0f(%s)"), H.Distance, *GetNameSafe(H.GetActor())) : TEXT("-"));
			}
			UE_LOG(LogBRTps, Display, TEXT("%s"), *Line);
			break;
		}
	}));
FAutoConsoleCommandWithWorldAndArgs GCmdPerf(TEXT("br.tps.Perf"), TEXT("Average frame / game-thread / render-thread ms over n seconds, logged as TPS_PERF with the current mode: br.tps.Perf [seconds]."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRThirdPersonComponent* T = FindTps(W))
		{
			T->StartPerf(Args.Num() > 0 ? FCString::Atof(*Args[0]) : 5.0f);
		}
	}));
TAutoConsoleVariable<int32> CVarTpsDraw(TEXT("br.tps.Crosshair"), 1, TEXT("Third-person ADS crosshair: 0 off, 1 on."));
}

UBRThirdPersonComponent::UBRThirdPersonComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
	bAutoActivate = true;
}

ABRWeaponCharacter* UBRThirdPersonComponent::Char() const
{
	return Cast<ABRWeaponCharacter>(GetOwner());
}

void UBRThirdPersonComponent::LoadCfg()
{
	const FString Path = CfgPath();
	CfgStamp = IFileManager::Get().GetTimeStamp(*Path);
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(Path);
	if (!J.IsValid())
	{
		return;
	}
	auto N = [&J](const TCHAR* K, float D) { return static_cast<float>(BRData::Num(J, K, D)); };
	FCfg C;
	C.HipVFov = N(TEXT("hip.vfov"), C.HipVFov);
	C.AdsVFov = N(TEXT("ads.vfov"), C.AdsVFov);
	C.HipArm = N(TEXT("hip.armCm"), C.HipArm);
	C.AdsArm = N(TEXT("ads.armCm"), C.AdsArm);
	C.HipShoulder = N(TEXT("hip.shoulderCm"), C.HipShoulder);
	C.AdsShoulder = N(TEXT("ads.shoulderCm"), C.AdsShoulder);
	C.HipUp = N(TEXT("hip.upCm"), C.HipUp);
	C.AdsUp = N(TEXT("ads.upCm"), C.AdsUp);
	C.LagSpeed = N(TEXT("lagSpeed"), C.LagSpeed);
	C.Probe = N(TEXT("probeCm"), C.Probe);
	C.HideHeadCm = N(TEXT("hideHeadWithinCm"), C.HideHeadCm);
	C.HandoffIn = N(TEXT("scopeHandoffAds"), C.HandoffIn);
	C.HandoffOut = N(TEXT("scopeReturnAds"), C.HandoffOut);
	C.MaxGunCorrDeg = N(TEXT("gun.maxCorrectionDeg"), C.MaxGunCorrDeg);
	C.GunCorrRate = N(TEXT("gun.correctionRate"), C.GunCorrRate);
	C.MinTargetCm = N(TEXT("aim.minTargetCm"), C.MinTargetCm);
	C.FarCm = N(TEXT("aim.farCm"), C.FarCm);
	C.SwapRate = N(TEXT("shoulderSwapRate"), C.SwapRate);
	C.bRightDefault = BRData::Str(J, TEXT("defaultShoulder"), TEXT("right")) != TEXT("left");
	C.bCrosshairAds = BRData::Bool(J, TEXT("crosshair.ads"), C.bCrosshairAds);
	C.bCrosshairDot = BRData::Bool(J, TEXT("crosshair.dot"), C.bCrosshairDot);
	C.CrosshairAlpha = N(TEXT("crosshair.alpha"), C.CrosshairAlpha);
	C.ToggleKey = BRData::Str(J, TEXT("toggleKey"), C.ToggleKey);
	C.ShoulderKey = BRData::Str(J, TEXT("shoulderKey"), C.ShoulderKey);
	const bool bFirst = !Arm;
	Cfg = C;
	if (BodyC)
	{
		BodyC->TpsMaxShiftCm = N(TEXT("body.maxShiftCm"), 8.0f);
	}
	if (bFirst)
	{
		bRight = Cfg.bRightDefault;
		Side = bRight ? 1.0f : -1.0f;
	}
}

void UBRThirdPersonComponent::EnsureComponents()
{
	AActor* O = GetOwner();
	if (!O || Arm)
	{
		return;
	}
	Arm = NewObject<USpringArmComponent>(O, TEXT("TpsArm"));
	Arm->SetupAttachment(O->GetRootComponent());
	Arm->bDoCollisionTest = true;
	Arm->ProbeSize = Cfg.Probe;
	Arm->ProbeChannel = ECC_Camera;
	Arm->bUsePawnControlRotation = false;
	Arm->bInheritPitch = Arm->bInheritYaw = Arm->bInheritRoll = false;
	Arm->SetUsingAbsoluteRotation(true);
	Arm->bEnableCameraLag = true;
	Arm->CameraLagSpeed = Cfg.LagSpeed;
	Arm->CameraLagMaxDistance = 60.0f;
	Arm->bEnableCameraRotationLag = false;
	Arm->TargetArmLength = Cfg.HipArm;
	Arm->RegisterComponent();
	Cam = NewObject<UCameraComponent>(O, TEXT("TpsCamera"));
	Cam->SetupAttachment(Arm, USpringArmComponent::SocketName);
	Cam->bUsePawnControlRotation = false;
	Cam->bOverrideAspectRatioAxisConstraint = true;
	Cam->SetAspectRatioAxisConstraint(EAspectRatioAxisConstraint::AspectRatio_MaintainYFOV);
	Cam->SetFieldOfView(BRWeapon::VFovToHFov(Cfg.HipVFov));
	Cam->bAutoActivate = false;
	Cam->RegisterComponent();
	Cam->SetActive(false);
}

void UBRThirdPersonComponent::BeginPlay()
{
	Super::BeginPlay();
	AActor* O = GetOwner();
	BodyC = O ? O->FindComponentByClass<UBRBodyComponent>() : nullptr;
	LoadCfg();
	EnsureComponents();
	if (BodyC)
	{
		LoadCfg();   // body knobs
	}
	if (O)
	{
		AddTickPrerequisiteActor(O);   // after the character: the eye / gun / aim of this frame are written
	}
	DrawHandle = UDebugDrawService::Register(TEXT("Game"), FDebugDrawDelegate::CreateUObject(this, &UBRThirdPersonComponent::DrawCrosshair));
	if (UWorld* W = GetWorld())
	{
		if (UBRShotSubsystem* S = W->GetSubsystem<UBRShotSubsystem>())
		{
			ShotHandle = S->OnShotFinished.AddUObject(this, &UBRThirdPersonComponent::OnShotFinished);
		}
	}
	UE_LOG(LogBRTps, Log, TEXT("TPS ready: body %s, F5 toggles, %s swaps the shoulder"), BodyC ? TEXT("yes") : TEXT("NO"), *Cfg.ShoulderKey);
}

void UBRThirdPersonComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (DrawHandle.IsValid())
	{
		UDebugDrawService::Unregister(DrawHandle);
		DrawHandle.Reset();
	}
	if (ShotHandle.IsValid())
	{
		if (UWorld* W = GetWorld())
		{
			if (UBRShotSubsystem* S = W->GetSubsystem<UBRShotSubsystem>())
			{
				S->OnShotFinished.Remove(ShotHandle);
			}
		}
		ShotHandle.Reset();
	}
	if (bRenderThird)
	{
		ApplyRenderMode(false);
	}
	Super::EndPlay(Reason);
}

bool UBRThirdPersonComponent::HandleKey(const FKey& Key, bool bPressed)
{
	if (Key == FKey(*Cfg.ToggleKey))
	{
		if (bPressed)
		{
			Toggle();
			UE_LOG(LogBRTps, Display, TEXT("%s"), *Status());
		}
		return true;
	}
	return false;
}

void UBRThirdPersonComponent::SetThirdPerson(bool bOn)
{
	if (bTps == bOn)
	{
		return;
	}
	bTps = bOn;
	bHandoff = false;
	if (Arm)
	{
		// no camera swim on the first frames: snap the lag to the new pivot
		Arm->bEnableCameraLag = false;
	}
}

void UBRThirdPersonComponent::SwapShoulder()
{
	bRight = !bRight;
}

bool UBRThirdPersonComponent::OwnsCamera() const
{
	if (!bTps)
	{
		return false;
	}
	const ABRWeaponCharacter* C = Char();
	if (C && C->IsMagOptic())
	{
		const float A = C->GetAds();
		if (!bHandoff && A > Cfg.HandoffIn)
		{
			bHandoff = true;
		}
		else if (bHandoff && A < Cfg.HandoffOut)
		{
			bHandoff = false;
		}
	}
	else
	{
		bHandoff = false;
	}
	return !bHandoff;
}

FString UBRThirdPersonComponent::Status() const
{
	const bool bOwn = bTps && !bHandoff;
	FString Tw = FString::Printf(TEXT("twins %d"), Twins.Num());
	int32 Nn = 0;
	for (const UPrimitiveComponent* P : Twins)
	{
		if (P && P->GetName().StartsWith(TEXT("VMS_ar15_mesh")) || (P && Nn++ < 0))
		{
			Tw += FString::Printf(TEXT(" [%s vis%d hid%d fp%d ons%d main%d oos%d rec%d scale %.2f at %s]"), *P->GetName(), P->IsVisible(), P->bHiddenInGame, static_cast<int32>(P->FirstPersonPrimitiveType), P->bOwnerNoSee, P->bRenderInMainPass, P->bOnlyOwnerSee, P->WasRecentlyRendered(0.3f), P->GetComponentScale().X, *P->GetComponentLocation().ToString());
		}
	}
	UE_LOG(LogBRTps, Display, TEXT("TPS: actor %s, %s"), GetOwner() ? *GetOwner()->GetActorLocation().ToString() : TEXT("-"), *Tw);
	return FString::Printf(TEXT("TPS: %s, camera %s%s, shoulder %s (side %.2f), cam dist %.0f cm, fov %.1f, aim point %s (%.1f m), render %s, head hidden %d, gun corr %.1f deg"),
	                       bTps ? TEXT("ON") : TEXT("off"), bOwn ? TEXT("tps") : TEXT("first person"), bHandoff ? TEXT(" (scope handoff)") : TEXT(""),
	                       bRight ? TEXT("right") : TEXT("left"), Side, CamDist, Cam ? Cam->FieldOfView : 0.0f, *AimPoint.ToString(), AimDist / 100.0f,
	                       bRenderThird ? TEXT("world body") : TEXT("fp rep"), bHeadHidden ? 1 : 0, FMath::RadiansToDegrees(GunCorr.GetAngle()));
}

void UBRThirdPersonComponent::ApplyRenderMode(bool bThird)
{
	bRenderThird = bThird;
	if (BodyC)
	{
		BodyC->SetThirdPerson(bThird);
		if (!bThird && bHeadHidden)
		{
			BodyC->UnHideBoneByName(TEXT("head"));
			bHeadHidden = false;
		}
	}
	TwinCount = -1;   // rescan the gun twins now
	if (!bThird && bMeleeShown)
	{
		bMeleeShown = false;
		if (ABRWeaponCharacter* C = Char())
		{
			TArray<UPrimitiveComponent*> Pc;
			C->GetComponents<UPrimitiveComponent>(Pc);
			for (UPrimitiveComponent* P : Pc)
			{
				if (P && P->GetName().StartsWith(TEXT("VMS_"))) { P->SetVisibility(true); }
				if (P && P->GetName() == TEXT("MeleeArms")) { P->SetHiddenInGame(false); }
			}
		}
		if (BodyC) { BodyC->SetHandOverride(false, FTransform::Identity, FTransform::Identity); }
	}
	if (!bThird)
	{
		for (UPrimitiveComponent* P : Twins)
		{
			if (P)
			{
				P->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::WorldSpaceRepresentation);
			}
		}
		Twins.Reset();
	}
}

void UBRThirdPersonComponent::BindShoulderKey()
{
	AActor* O = GetOwner();
	if (!O || !O->InputComponent)
	{
		return;
	}
	O->InputComponent->BindKey(FKey(*Cfg.ShoulderKey), IE_Pressed, this, &UBRThirdPersonComponent::OnShoulderKey);
	bKeyBound = true;
}

void UBRThirdPersonComponent::OnShoulderKey()
{
	if (const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this); Flow && Flow->IsMenuOpen())
	{
		return;
	}
	if (bTps)
	{
		SwapShoulder();
		UE_LOG(LogBRTps, Display, TEXT("%s"), *Status());
	}
}

bool UBRThirdPersonComponent::TraceAim(FVector& OutTarget, float& OutDist) const
{
	const ABRWeaponCharacter* C = Char();
	if (!C || !Cam || !GetWorld())
	{
		return false;
	}
	const FVector Cl = Cam->GetComponentLocation(), Cf = Cam->GetForwardVector();
	const FVector Pivot = Arm ? Arm->GetComponentLocation() : C->GetActorLocation();
	// start at the camera ray's closest point to the player: things between the camera and the player (a wall at the
	// camera's back, the shoulder, the body itself) never become the aim point
	const float T0 = FMath::Max(0.0f, static_cast<float>(FVector::DotProduct(Pivot - Cl, Cf)));
	const FVector Start = Cl + Cf * T0, End = Cl + Cf * Cfg.FarCm;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRTpsAim), true, C);
	FHitResult Hit;
	FVector Target = End;
	if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Q))
	{
		Target = Hit.ImpactPoint;
	}
	OutTarget = Target;
	OutDist = static_cast<float>(FVector::Dist(Cl, Target));
	return true;
}

bool UBRThirdPersonComponent::GetShotOverride(FVector& OutMuzzleCm, FVector& OutTargetCm) const
{
	if (!OwnsCamera() || !Cam || LastMuzzle.IsNearlyZero())
	{
		return false;
	}
	FVector T;
	float D;
	if (!TraceAim(T, D))
	{
		return false;
	}
	// too close to the bore (a wall in the face, an aim point behind the muzzle): converge far along the camera ray instead
	const FVector Cf = Cam->GetForwardVector();
	const FVector ToT = T - LastMuzzle;
	if (ToT.Size() < Cfg.MinTargetCm || FVector::DotProduct(ToT, Cf) < 0.5f * Cfg.MinTargetCm)
	{
		T = Cam->GetComponentLocation() + Cf * Cfg.FarCm;
	}
	OutMuzzleCm = LastMuzzle;
	OutTargetCm = T;
	UBRThirdPersonComponent* Mut = const_cast<UBRThirdPersonComponent*>(this);
	Mut->LastTarget = T;
	Mut->LastShotMuzzle = LastMuzzle;
	Mut->LastShotAds = Char() ? Char()->GetAds() : 0.0f;
	return true;
}

void UBRThirdPersonComponent::OnShotFinished(const FBRShotOutcome& Out)
{
	if (!bTps || !bLogOffsets || LastTarget.IsNearlyZero())
	{
		return;
	}
	// Equivalent miss at the aim point's range: the angle between (impact - muzzle) and (aim point - muzzle), times the
	// muzzle-to-aim distance, split along the camera's right / up. The bullet may stop beyond the aim point (it passes
	// paper and steel), so this is angular, not the 3D distance between the two points. Includes gravity drop beyond the
	// zero range of the shot (the aim point's range) and, at the hip, the gun's hip spread (ARMORY: 12 mrad sigma).
	const FBRShotCard& C = Out.Card;
	const FVector Cf = Cam ? Cam->GetForwardVector() : FVector::ForwardVector;
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Cf).GetSafeNormal();
	const FVector Up = FVector::CrossProduct(Cf, Right);
	const FVector Dt = (LastTarget - LastShotMuzzle), Di = (C.ImpactCm - LastShotMuzzle);
	const float R = static_cast<float>(Dt.Size());
	const FVector Dn = Dt.GetSafeNormal(), Dd = Di.GetSafeNormal();
	const FVector E = (Dd - Dn * FVector::DotProduct(Dd, Dn)) * R / FMath::Max(0.2f, static_cast<float>(FVector::DotProduct(Dd, Dn)));
	UE_LOG(LogBRTps, Display, TEXT("TPS_OFFSET gun %s ads %.2f aim range %.1f m: miss at that range %.1f cm (right %.1f, up %.1f); impact %.1f m from the muzzle hit=%d"),
	       *Out.GunId.ToString(), LastShotAds, R / 100.0, E.Size(), FVector::DotProduct(E, Right), FVector::DotProduct(E, Up), C.RangeM, C.bHitTarget ? 1 : 0);
}

void UBRThirdPersonComponent::UpdateCamera(float Dt)
{
	ABRWeaponCharacter* C = Char();
	if (!C || !Arm || !Cam || !C->Camera)
	{
		return;
	}
	const float Ads = C->GetAds();
	const float A = FMath::SmoothStep(0.0f, 0.6f, Ads);
	const bool bOptic = C->IsMagOptic();
	const float Kk = bOptic ? FMath::SmoothStep(0.6f, Cfg.HandoffIn, Ads) : 0.0f;   // pull to the eye as the scope view takes over
	const float Len = FMath::Lerp(Cfg.HipArm, Cfg.AdsArm, A) * (1.0f - Kk);
	const float Sh = FMath::Lerp(Cfg.HipShoulder, Cfg.AdsShoulder, A) * (1.0f - Kk);
	const float Up = FMath::Lerp(Cfg.HipUp, Cfg.AdsUp, A) * (1.0f - Kk);
	Side = FMath::FInterpTo(Side, bRight ? 1.0f : -1.0f, Dt, Cfg.SwapRate);
	Arm->TargetArmLength = Len;
	Arm->SocketOffset = FVector(0.0f, Sh * Side, Up);
	Arm->ProbeSize = Cfg.Probe;
	Arm->CameraLagSpeed = Cfg.LagSpeed;
	Arm->SetRelativeLocation(FVector(0.0f, 0.0f, C->Camera->GetRelativeLocation().Z));
	Arm->SetWorldRotation(C->GetAimForward().Rotation());
	if (!Arm->bEnableCameraLag)
	{
		Arm->bEnableCameraLag = true;   // after a toggle snap
	}
	float VFov = FMath::Lerp(Cfg.HipVFov, Cfg.AdsVFov, A);
	VFov = FMath::Lerp(VFov, C->GetCurrentVFov(), Kk);
	Cam->SetFieldOfView(BRWeapon::VFovToHFov(VFov));
	// camera inside the head (a wall right behind the player): hide the head so the lens is not inside it
	CamDist = static_cast<float>(FVector::Dist(Cam->GetComponentLocation(), Arm->GetComponentLocation()));
	if (BodyC)
	{
		const bool bWant = CamDist < (bHeadHidden ? Cfg.HideHeadCm + 6.0f : Cfg.HideHeadCm);
		if (bWant != bHeadHidden)
		{
			bHeadHidden = bWant;
			if (bWant) { BodyC->HideBoneByName(TEXT("head"), PBO_None); } else { BodyC->UnHideBoneByName(TEXT("head")); }
		}
	}
	FVector T;
	float D;
	if (TraceAim(T, D))
	{
		AimPoint = T;
		AimDist = D;
	}
}

void UBRThirdPersonComponent::UpdateGun(float Dt)
{
	ABRWeaponCharacter* C = Char();
	UBRViewmodelComponent* Vm = C ? C->Viewmodel.Get() : nullptr;
	if (!C || !Vm || !Vm->GetGun() || !C->Camera)
	{
		return;
	}
	// two-handed melee (the katana): the body holds it, the gun twins and the first-person arms are out of the picture
	{
		UBRMeleeComponent* Me = C->FindComponentByClass<UBRMeleeComponent>();
		const bool bMelee = Me && Me->IsEquipped();
		if (bMelee != bMeleeShown)
		{
			bMeleeShown = bMelee;
			TArray<UStaticMeshComponent*> Sm;
			C->GetComponents<UStaticMeshComponent>(Sm);
			for (UStaticMeshComponent* S : Sm)
			{
				if (S && S->GetName().StartsWith(TEXT("VMS_")))
				{
					S->SetVisibility(!bMelee);
				}
			}
			TArray<UPrimitiveComponent*> Pc;
			C->GetComponents<UPrimitiveComponent>(Pc);
			for (UPrimitiveComponent* P : Pc)
			{
				if (P && P->GetName() == TEXT("MeleeArms"))
				{
					P->SetHiddenInGame(bMelee);
				}
			}
		}
		if (bMelee)
		{
			FTransform R, L;
			Me->GetGripWorld(R, L);
			if (BodyC)
			{
				BodyC->SetHandOverride(true, R, L);
				BodyC->SetGunCorrection(FQuat::Identity, FVector::ZeroVector);
			}
			GunCorr = FQuat::Identity;
			LastMuzzle = FVector::ZeroVector;
			return;
		}
		if (BodyC)
		{
			BodyC->SetHandOverride(false, FTransform::Identity, FTransform::Identity);
		}
	}
	const FTransform CamW = C->Camera->GetComponentTransform();
	const FTransform GunW = Vm->GetGun3PInCamera() * CamW;
	const FTransform RootCam = Vm->GetGunRootInCamera();
	const FVector MuzzleLocal = RootCam.InverseTransformPosition(CamW.InverseTransformPosition(Vm->GetMuzzleWorld()));
	const FVector M0 = GunW.TransformPosition(MuzzleLocal);
	const FVector D0 = GunW.TransformVectorNoScale(FVector::ForwardVector).GetSafeNormal();
	FBRHandTarget Rt, Lt;
	Vm->GetHandTargets(Rt, Lt);
	const FVector Pivot = Rt.bValid ? (Vm->PalmInGunRoot(Rt.PalmCam) * GunW).GetLocation() : GunW.GetLocation();
	// aim the drawn gun at the point the crosshair covers (far along the ray when it is too close)
	FVector T = AimPoint;
	if ((T - M0).Size() < Cfg.MinTargetCm || FVector::DotProduct(T - M0, Cam->GetForwardVector()) < 0.5f * Cfg.MinTargetCm)
	{
		T = Cam->GetComponentLocation() + Cam->GetForwardVector() * Cfg.FarCm;
	}
	FQuat Q = FQuat::FindBetweenNormals(D0, (T - M0).GetSafeNormal());
	const float MaxRad = FMath::DegreesToRadians(Cfg.MaxGunCorrDeg);
	if (Q.GetAngle() > MaxRad)
	{
		FVector Ax;
		float An;
		Q.ToAxisAndAngle(Ax, An);
		Q = FQuat(Ax, MaxRad);
	}
	GunCorr = FQuat::Slerp(GunCorr, Q, 1.0f - FMath::Exp(-Cfg.GunCorrRate * Dt)).GetNormalized();
	FTransform Gc = GunW;
	Gc.SetLocation(Pivot + GunCorr.RotateVector(GunW.GetLocation() - Pivot));
	Gc.SetRotation((GunCorr * GunW.GetRotation()).GetNormalized());
	Vm->SetThirdPersonGun(Gc);
	LastMuzzle = Pivot + GunCorr.RotateVector(M0 - Pivot);
	if (BodyC)
	{
		BodyC->SetGunCorrection(GunCorr, Pivot);
	}
}

void UBRThirdPersonComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* ThisFn)
{
	Super::TickComponent(Dt, TickType, ThisFn);
	ABRWeaponCharacter* C = Char();
	if (!C)
	{
		return;
	}
	if (!bKeyBound && C->InputComponent)
	{
		BindShoulderKey();
	}
	CfgPoll += Dt;
	if (CfgPoll > 0.5f)
	{
		CfgPoll = 0.0f;
		if (IFileManager::Get().GetTimeStamp(*CfgPath()) != CfgStamp)
		{
			LoadCfg();
		}
	}
	const bool bOwn = OwnsCamera();
	if (Cam && Cam->IsActive() != bOwn)
	{
		Cam->SetActive(bOwn);
	}
	if (bOwn != bRenderThird)
	{
		ApplyRenderMode(bOwn);
	}
	if (bRenderThird)
	{
		// the gun twins are rebuilt on a gun / optic change: keep them world meshes the owner sees
		TwinScan -= Dt;
		if (TwinScan <= 0.0f)
		{
			TwinScan = 0.25f;
			TArray<UStaticMeshComponent*> Sm;
			C->GetComponents<UStaticMeshComponent>(Sm);
			for (UStaticMeshComponent* S : Sm)
			{
				if (S && S->GetName().StartsWith(TEXT("VMS_")) && S->FirstPersonPrimitiveType != EFirstPersonPrimitiveType::None)
				{
					S->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::None);
					S->SetOwnerNoSee(false);
					Twins.AddUnique(S);
				}
			}
		}
	}
	Alpha = FMath::FInterpTo(Alpha, bOwn ? 1.0f : 0.0f, Dt, 12.0f);
	if (bOwn)
	{
		UpdateCamera(Dt);
		UpdateGun(Dt);
	}
	else
	{
		GunCorr = FQuat::Identity;
		LastMuzzle = FVector::ZeroVector;
		if (BodyC)
		{
			BodyC->SetGunCorrection(FQuat::Identity, FVector::ZeroVector);
		}
	}
	if (FootMeterT >= 0.0f)
	{
		UpdateFootMeter(Dt);
	}
	if (PerfT >= 0.0f)
	{
		PerfT -= Dt;
		PerfN++;
		PerfFrame += Dt * 1000.0;
		const double Gt = FPlatformTime::ToMilliseconds(GGameThreadTime), Rt = FPlatformTime::ToMilliseconds(GRenderThreadTime);
		PerfGt += Gt;
		PerfRt += Rt;
		PerfMaxFrame = FMath::Max(PerfMaxFrame, Dt * 1000.0);
		if (PerfT < 0.0f)
		{
			PerfT = -1.0f;
			UE_LOG(LogBRTps, Display, TEXT("TPS_PERF mode %s: %d frames, frame avg %.2f ms (max %.1f), game thread avg %.2f ms, render thread avg %.2f ms"),
			       OwnsCamera() ? TEXT("THIRD") : TEXT("FIRST"), PerfN, PerfFrame / PerfN, PerfMaxFrame, PerfGt / PerfN, PerfRt / PerfN);
		}
	}
}

void UBRThirdPersonComponent::StartPerf(float Seconds)
{
	PerfT = FMath::Max(1.0f, Seconds);
	PerfN = 0;
	PerfFrame = PerfGt = PerfRt = PerfMaxFrame = 0.0;
}

void UBRThirdPersonComponent::StartFootMeter(float Seconds)
{
	FootMeterT = FMath::Max(0.5f, Seconds);
	FootSpeeds.Reset();
	bFootPrev = false;
	FootRestH = 1000.0f;
	FootVelAcc = 0.0f;
}

void UBRThirdPersonComponent::UpdateFootMeter(float Dt)
{
	if (!BodyC || Dt <= 0.0f)
	{
		return;
	}
	FVector F[2];
	F[0] = BodyC->GetBoneLocation(TEXT("foot_l"), EBoneSpaces::WorldSpace);
	F[1] = BodyC->GetBoneLocation(TEXT("foot_r"), EBoneSpaces::WorldSpace);
	const float Floor = static_cast<float>(GetOwner()->GetActorLocation().Z) - 90.0f;
	const float Vel = static_cast<float>(GetOwner()->GetVelocity().Size2D());
	FootRestH = FMath::Min(FootRestH, FMath::Min(static_cast<float>(F[0].Z), static_cast<float>(F[1].Z)) - Floor);   // lowest foot bone height seen in the window
	if (bFootPrev && Vel > 20.0f)
	{
		// the slower foot is the one on the ground: its world speed is the slide (0 = planted)
		const float S0 = static_cast<float>((F[0] - FootPrev[0]).Size2D() / Dt), S1 = static_cast<float>((F[1] - FootPrev[1]).Size2D() / Dt);
		FootSpeeds.Add(FMath::Min(S0, S1));
		FootVelAcc += Vel;
	}
	FootPrev[0] = F[0];
	FootPrev[1] = F[1];
	bFootPrev = true;
	FootMeterT -= Dt;
	if (FootMeterT < 0.0f)
	{
		FootMeterT = -1.0f;
		FootSpeeds.Sort();
		const int32 N = FootSpeeds.Num();
		const float Med = N ? FootSpeeds[N / 2] : 0.0f, P90 = N ? FootSpeeds[FMath::Min(N - 1, N * 9 / 10)] : 0.0f;
		double Sum = 0;
		for (float V : FootSpeeds) { Sum += V; }
		UE_LOG(LogBRTps, Display, TEXT("TPS_FOOTMETER rest height %.1f; body speed %.0f cm/s, stance samples %d: foot ground speed mean %.1f median %.1f p90 %.1f cm/s (0 = planted)"),
		       FootRestH, N ? FootVelAcc / N : 0.0f, N, N ? Sum / N : 0.0, Med, P90);
		FootVelAcc = 0.0f;
	}
}

void UBRThirdPersonComponent::DrawCrosshair(UCanvas* Canvas, APlayerController* PC)
{
	const ABRWeaponCharacter* C = Char();
	if (!Canvas || !C || !OwnsCamera() || !Cfg.bCrosshairAds || CVarTpsDraw.GetValueOnGameThread() == 0)
	{
		return;
	}
	if (PC && PC != Cast<APlayerController>(C->GetController()))
	{
		return;
	}
	static IConsoleVariable* Hud = IConsoleManager::Get().FindConsoleVariable(TEXT("br.hud.Crosshair"));
	if (Hud && Hud->GetInt() == 0)
	{
		return;
	}
	// the weapon HUD draws the hip crosshair and fades it out over the first 30 % of the aim: this one takes over for the
	// ADS (iron / red dot) so the aim point stays visible from behind the shoulder
	const float Ads = C->GetAds();
	const float HudA = 1.0f - FMath::SmoothStep(0.04f, 0.3f, Ads);
	const float A = (1.0f - HudA) * Cfg.CrosshairAlpha;
	if (A <= 0.01f && !Cfg.bCrosshairDot)
	{
		return;
	}
	const float Sc = Canvas->SizeY / 1080.0f;
	const float Cx = Canvas->SizeX * 0.5f, Cy = Canvas->SizeY * 0.5f;
	auto Rect = [Canvas](const FLinearColor& Col, float X, float Y, float W, float H)
	{
		FCanvasTileItem T(FVector2D(X, Y), FVector2D(W, H), Col);
		T.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(T);
	};
	const float D = FMath::Max(2.0f, 3.0f * Sc);
	const float Dot = FMath::Max(A, Cfg.bCrosshairDot ? Cfg.CrosshairAlpha : 0.0f);
	Rect(FLinearColor(0, 0, 0, 0.45f * Dot), Cx - D * 0.5f - 1.0f, Cy - D * 0.5f - 1.0f, D + 2.0f, D + 2.0f);
	Rect(FLinearColor(0.95f, 0.96f, 0.94f, Dot), Cx - D * 0.5f, Cy - D * 0.5f, D, D);
	if (A > 0.01f)
	{
		const float Gap = 8.0f * Sc, Len = 6.0f * Sc, Th = FMath::Max(1.5f, 2.0f * Sc);
		const FLinearColor Tc(0.95f, 0.96f, 0.94f, 0.7f * A);
		Rect(Tc, Cx + Gap, Cy - Th * 0.5f, Len, Th);
		Rect(Tc, Cx - Gap - Len, Cy - Th * 0.5f, Len, Th);
		Rect(Tc, Cx - Th * 0.5f, Cy + Gap, Th, Len);
		Rect(Tc, Cx - Th * 0.5f, Cy - Gap - Len, Th, Len);
	}
}
