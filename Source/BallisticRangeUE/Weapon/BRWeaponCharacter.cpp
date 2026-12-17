#include "Weapon/BRWeaponCharacter.h"

#include "BallisticsSubsystem.h"
#include "BRAmmo.h"
#include "Game/BRLoadoutSubsystem.h"
#include "Game/BRModeSubsystem.h"
#include "UI/BRGameFlowSubsystem.h"
#include "Weapon/BRCharacterExtension.h"
#include "Data/BRGameData.h"
#include "UObject/UObjectIterator.h"
#include "Weapon/BRGunData.h"
#include "Camera/CameraComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "PhysicsEngine/BodySetup.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"
#include "Weapon/BRArmsComponent.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRShotSubsystem.h"
#include "Weapon/BRViewmodelComponent.h"
#include "Weapon/BRWeaponTypes.h"
#include "Components/PointLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "HAL/IConsoleManager.h"
#include "LODSyncInterface.h"   // W12 SWEEP: scope groom LOD
#include "UObject/UObjectHash.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Camera/PlayerCameraManager.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialParameterCollection.h"
#include "Lighting/BRPostFx.h"
#include "Weapon/BRBody.h"
#include "Camera/CameraActor.h"
#include "DrawDebugHelpers.h"
#include "GameFramework/HUD.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWeapon, Log, All);

// round 3 tuning knobs (console: br.vm.* / br.dof.* / br.feel.*); round 4 (HC-VIEWMODEL) defaults Fill 0.6 / Rim 1.2 /
// Ambient 0.45: darker matte-black gun with crisper rim highlights (CoD MW2019 crop match, ue_scripts/viewmodel3)
static TAutoConsoleVariable<float> CVarVmFill(TEXT("br.vm.Fill"), 0.6f, TEXT("Viewmodel fill light gain (x the sky illuminance estimate)."));
static TAutoConsoleVariable<float> CVarVmRim(TEXT("br.vm.Rim"), 1.2f, TEXT("Viewmodel rim light gain."));
static TAutoConsoleVariable<float> CVarVmAmbient(TEXT("br.vm.Ambient"), 0.45f, TEXT("Viewmodel exposure-relative ambient floor gain (MPC_BR_Viewmodel)."));
static TAutoConsoleVariable<float> CVarVmEnv(TEXT("br.vm.Env"), 1.0f, TEXT("Viewmodel fallback sky reflection gain on metals (MPC_BR_Viewmodel)."));
static TAutoConsoleVariable<float> CVarDofScale(TEXT("br.dof.Scale"), 1.0f, TEXT("ADS depth of field strength (0 = off)."));
// W12 SWEEP: scope capture cost (STUTTER: scoped play = +6 ms GPU, the second scene render of the 1024^2 lens capture).
static TAutoConsoleVariable<int32> CVarScopeOpt(TEXT("br.scope.Opt"), 1, TEXT("W12 SWEEP: 1 (default) = scope capture optimisations (br.scope.OptRes / OptHair / OptLumen); 0 = old capture (1024^2, every groom promoted to strands)."));
static TAutoConsoleVariable<int32> CVarScopeOptRes(TEXT("br.scope.OptRes"), 1, TEXT("W12 SWEEP: the lens capture is sized to the lens's on-screen diameter (x br.scope.RtScale, 256..ScopeRTSize) instead of a fixed ScopeRTSize^2."));
static TAutoConsoleVariable<float> CVarScopeRtScale(TEXT("br.scope.RtScale"), 1.0f, TEXT("W12 SWEEP: capture texels per on-screen lens pixel (1 = 1:1)."));
static TAutoConsoleVariable<int32> CVarScopeOptHair(TEXT("br.scope.OptHair"), 1, TEXT("W12 SWEEP: grooms outside the scope's field of view keep the LOD the eye's view gave them (the 2-deg capture made every groom in the world switch to strands: ~5 ms profiled); grooms in the scope view keep their automatic LOD."));
static TAutoConsoleVariable<float> CVarFeel(TEXT("br.feel.Scale"), 1.0f, TEXT("Camera feel (head bob, landing, handheld) gain."));
// W2 BODY
static TAutoConsoleVariable<int32> CVarBody(TEXT("br.body.Enable"), 1, TEXT("Full-body shadow caster (1) or the round-2 arms + gun shadow twins (0); read at BeginPlay."));
static TAutoConsoleVariable<FString> CVarBodyCam(TEXT("br.body.Cam"), TEXT(""), TEXT("Debug view: \"<target> <dist cm> <yaw> <pitch> [hfov]\", target = grip | support | gun | eye | body | feet | gun3p; yaw / pitch (deg) of the viewing direction relative to the aim (body / feet: the actor). Empty = player view."));
static TAutoConsoleVariable<int32> CVarBodyDebug(TEXT("br.body.Debug"), 1, TEXT("Debug view content: 1 = first-person arms + gun at their true place, 2 = body + its gun, 3 = both."));
static TAutoConsoleVariable<int32> CVarBodyHide(TEXT("br.body.Hide"), 0, TEXT("A/B: 1 = the full body (and its gun) casts no shadow."));
static TAutoConsoleVariable<int32> CVarBodyMarks(TEXT("br.body.Marks"), 0, TEXT("Debug: camera (red) and body eye (green) markers."));

namespace
{
constexpr float GCapsuleHalf = 90.0f;
/** BaseInput.ini AxisConfig MouseX/MouseY Sensitivity: the axis value is mouse counts x 0.07. */
constexpr float GMouseAxisScale = 0.07f;
constexpr float GLookRadPerCount = 0.0022f;   // game.gd look: 0.0022 rad per count at sensitivity 1
}

ABRWeaponCharacter::ABRWeaponCharacter()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	GunOrder = {FName("p17"), FName("m700"), FName("ar15"), FName("m82")};

	GetCapsuleComponent()->InitCapsuleSize(34.0f, GCapsuleHalf);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("FirstPersonCamera"));
	Camera->SetupAttachment(GetCapsuleComponent());
	Camera->SetRelativeLocation(FVector(0.0f, 0.0f, EyeHeightCm - GCapsuleHalf));
	Camera->bUsePawnControlRotation = false;   // aim + sway + recoil are applied explicitly every tick
	Camera->bOverrideAspectRatioAxisConstraint = true;
	Camera->SetAspectRatioAxisConstraint(EAspectRatioAxisConstraint::AspectRatio_MaintainYFOV);   // Godot FOVs are vertical
	Camera->SetFieldOfView(BRWeapon::VFovToHFov(WorldVFov));
	Camera->bEnableFirstPersonFieldOfView = true;
	Camera->bEnableFirstPersonScale = true;
	Camera->FirstPersonFieldOfView = BRWeapon::VFovToHFov(50.0f);
	Camera->FirstPersonScale = FirstPersonScale;

	Viewmodel = CreateDefaultSubobject<UBRViewmodelComponent>(TEXT("Viewmodel"));
	Viewmodel->SetupAttachment(Camera);
	Arms = CreateDefaultSubobject<UBRArmsComponent>(TEXT("Arms"));
	Arms->SetupAttachment(Camera);
	ScopeCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("ScopeCapture"));
	ScopeCapture->SetupAttachment(Camera);
	ScopeCapture->bCaptureEveryFrame = false;
	ScopeCapture->bCaptureOnMovement = false;

	// viewmodel light rig: lighting channel 1 only (the gun + arms are on channels 0 and 1, the world on 0)
	auto MakeVmLight = [this](const TCHAR* Name, const FVector& Rel, float SourceRadius) -> UPointLightComponent*
	{
		UPointLightComponent* Lc = CreateDefaultSubobject<UPointLightComponent>(Name);
		Lc->SetupAttachment(Camera);
		Lc->SetRelativeLocation(Rel);
		Lc->SetIntensityUnits(ELightUnits::Candelas);
		Lc->SetIntensity(0.0f);
		Lc->SetAttenuationRadius(260.0f);
		Lc->SetSourceRadius(SourceRadius);
		Lc->SetSoftSourceRadius(SourceRadius);
		Lc->SetCastShadows(false);
		Lc->SetLightingChannels(false, true, false);
		Lc->SetAffectTranslucentLighting(false);
		Lc->SetVolumetricScatteringIntensity(0.0f);
		Lc->SetIndirectLightingIntensity(0.0f);
		Lc->bAffectsWorld = true;
		return Lc;
	};
	VmFill = MakeVmLight(TEXT("VmFillLight"), FVector(-4.0f, -26.0f, 24.0f), 18.0f);
	VmRim = MakeVmLight(TEXT("VmRimLight"), FVector(110.0f, 45.0f, 38.0f), 25.0f);

	bUseControllerRotationYaw = true;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;
	UCharacterMovementComponent* Cm = GetCharacterMovement();
	Cm->MaxWalkSpeed = 150.0f;
	Cm->MaxWalkSpeedCrouched = 90.0f;
	Cm->MaxAcceleration = 900.0f;           // game.gd: 9 m/s² to speed up, 12 m/s² to stop
	Cm->BrakingDecelerationWalking = 1200.0f;
	Cm->GroundFriction = 6.0f;
	Cm->JumpZVelocity = 330.0f;
	Cm->AirControl = 0.3f;
	Cm->bOrientRotationToMovement = false;
}

void ABRWeaponCharacter::IgnoreHullTraps()
{
	int32 N = 0;
	for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
	{
		UStaticMeshComponent* C = It->GetStaticMeshComponent();
		if (!C || !C->IsCollisionEnabled() || !C->GetStaticMesh())
		{
			continue;
		}
		const UBodySetup* Bs = C->GetStaticMesh()->GetBodySetup();
		if (!Bs || Bs->CollisionTraceFlag == CTF_UseComplexAsSimple || Bs->AggGeom.ConvexElems.Num() == 0)
		{
			continue;
		}
		const FVector Ext = C->Bounds.GetBox().GetExtent();
		if (Ext.Z > 40.0 && FMath::Max(Ext.X, Ext.Y) > 350.0)
		{
			GetCapsuleComponent()->IgnoreActorWhenMoving(*It, true);
			++N;
			UE_LOG(LogBRWeapon, Log, TEXT("movement ignores convex-hull trap %s (%s, extent %s)"), *It->GetName(), *C->GetStaticMesh()->GetName(), *Ext.ToString());
		}
	}
	UE_LOG(LogBRWeapon, Log, TEXT("movement ignores %d large convex-hull meshes"), N);
}

void ABRWeaponCharacter::WaitForFloor(float Dt)
{
	WaitFloorT += Dt;
	UCharacterMovementComponent* Cm = GetCharacterMovement();
	if (bWaitFloor)
	{
		FHitResult Hit;
		FCollisionQueryParams P(SCENE_QUERY_STAT(BRFloor), true, this);
		const FVector From = BenchSpot + FVector(0, 0, 50.0);
		if (GetWorld()->LineTraceSingleByChannel(Hit, From, BenchSpot - FVector(0, 0, 2000.0), ECC_Visibility, P) || WaitFloorT > 30.0f)
		{
			if (Hit.bBlockingHit)
			{
				SetActorLocation(FVector(BenchSpot.X, BenchSpot.Y, Hit.ImpactPoint.Z + GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.0));
			}
			Cm->SetMovementMode(MOVE_Walking);
			bWaitFloor = false;
			UE_LOG(LogBRWeapon, Log, TEXT("floor found after %.2f s at Z=%.1f (%s)"), WaitFloorT, Hit.ImpactPoint.Z, Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("none"));
		}
		return;
	}
	if (GetActorLocation().Z < BenchSpot.Z - 3000.0)
	{
		// fell through the world (missing floor collision): back to the bench
		SetActorLocation(BenchSpot);
		GetCharacterMovement()->Velocity = FVector::ZeroVector;
		Cm->SetMovementMode(MOVE_None);
		bWaitFloor = true;
		WaitFloorT = 0.0f;
		Msg(TEXT("Fell out of the world - back to the bench"));
	}
}

void ABRWeaponCharacter::BeginPlay()
{
	Super::BeginPlay();
	if (UWorld* W = GetWorld())
	{
		W->FlushLevelStreaming(EFlushLevelStreamingType::Full);   // terrain + structures before we can stand anywhere
	}
	GetCharacterMovement()->SetMovementMode(MOVE_None);
	bWaitFloor = true;
	IgnoreHullTraps();
	BenchSpot = GetActorLocation();
	for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
	{
		if (FVector::Dist2D(It->GetActorLocation(), GetActorLocation()) < 300.0)
		{
			BenchSpot = It->GetActorLocation();
		}
	}
	// W2 BODY: the full body casts the player's shadow (head, torso, legs, arms, third-person gun); the first-person arms
	// then cast none (no double shadow), the gun twins become the body's third-person gun
	if (CVarBody.GetValueOnGameThread() != 0)
	{
		Body = NewObject<UBRBodyComponent>(this, TEXT("Body"));
		Body->SetupAttachment(GetCapsuleComponent());
		Body->RegisterComponent();
		if (!Body->InitBody(EyeHeightCm, GCapsuleHalf))
		{
			Body->DestroyComponent();
			Body = nullptr;
		}
	}
	if (Arms)
	{
		Arms->bWorldShadowTwin = Body == nullptr;
	}
	if (Arms && !Arms->InitArms())
	{
		bShowArms = false;
	}
	// W6 ARMORY: the saved loadout (slots, optics, ammo, zeros) and the player's settings, before the first gun is built
	CreateExtensions();
	BaseSensitivity = Sensitivity;
	if (UBRLoadoutSubsystem* Lo = UBRLoadoutSubsystem::Get(this))
	{
		ApplyLoadout(Lo->GetLoadout());
	}
	if (UBRSettingsSubsystem* St = UBRSettingsSubsystem::Get(this))
	{
		SettingsHandle = St->OnSettingsChanged.AddUObject(this, &ABRWeaponCharacter::ApplySettings);
	}
	ApplySettings();
	for (int32 I = 0; I < GunOrder.Num(); ++I)
	{
		if (SelectGun(GunOrder[I]))
		{
			GunIndex = I;
			break;
		}
	}
	Msg(TEXT("F1  controls & shot data"));
	bAutotest = FParse::Param(FCommandLine::Get(), TEXT("BRWeaponAutotest"));
	bAutotest2 = FParse::Param(FCommandLine::Get(), TEXT("BRWeaponAutotest2"));
	bAutotest3 = FParse::Param(FCommandLine::Get(), TEXT("BRWeaponAutotest3"));
	bAutotest |= bAutotest2 || bAutotest3;
	VmMpc = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/BRWeapons/Materials/MPC_BR_Viewmodel.MPC_BR_Viewmodel"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!VmMpc)
	{
		UE_LOG(LogBRWeapon, Warning, TEXT("MPC_BR_Viewmodel missing: viewmodel ambient floor off (run ue_scripts/weapons3 content)"));
	}
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		// first-person self shadows (screen-space HZB traces: the gun shadows the hands and itself; needs no static
		// lighting, which this project disables). Runtime scalability cvar, Config/DefaultEngine.ini untouched.
		PC->ConsoleCommand(TEXT("r.FirstPerson.SelfShadow 1"));
		PC->ConsoleCommand(TEXT("r.FirstPerson.SelfShadow.LightTypes 2"));
	}
	// scope render target: tonemapped LDR (the HUD composites it after the main tonemapper). The capture adapts its own
	// exposure (persistent view state) to the magnified scene, so the MAIN view never has to: no more
	// "r.EyeAdaptation.CachedLightingPreExposure" warning from a 2-degree view of a sunlit field.
	if (ScopeCapture)
	{
		ScopeRT = NewObject<UTextureRenderTarget2D>(this, TEXT("ScopeRT"));
		ScopeRT->InitCustomFormat(ScopeRTSize, ScopeRTSize, PF_B8G8R8A8, false);
		ScopeRT->UpdateResourceImmediate(true);
		ScopeCapture->TextureTarget = ScopeRT;
		ScopeCapture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
		ScopeCapture->bAlwaysPersistRenderingState = true;
		ScopeCapture->ShowFlags.SetMotionBlur(false);
		ScopeCapture->ShowFlags.SetEyeAdaptation(true);
		ScopeCapture->HiddenActors.Add(this);   // never the player's own gun / arms
		for (TActorIterator<APostProcessVolume> It(GetWorld()); It; ++It)
		{
			if (It->bUnbound && It->bEnabled)
			{
				ScopeCapture->PostProcessSettings = It->Settings;   // same grading / exposure limits as the eye
				ScopeCapture->PostProcessBlendWeight = 1.0f;
				if (It->Settings.bOverride_VignetteIntensity)
				{
					BaseVignette = It->Settings.VignetteIntensity;
				}
				break;
			}
		}
		ScopeCapture->PostProcessSettings.bOverride_MotionBlurAmount = true;
		ScopeCapture->PostProcessSettings.MotionBlurAmount = 0.0f;
		ScopeCapture->PostProcessSettings.bOverride_VignetteIntensity = true;
		ScopeCapture->PostProcessSettings.VignetteIntensity = 0.0f;   // the lens material does the optical vignette
		ScopeCapture->PostProcessSettings.bOverride_AutoExposureSpeedUp = true;
		ScopeCapture->PostProcessSettings.AutoExposureSpeedUp = 6.0f;
		ScopeCapture->PostProcessSettings.bOverride_AutoExposureSpeedDown = true;
		ScopeCapture->PostProcessSettings.AutoExposureSpeedDown = 3.0f;
		// round 3: a crisp optic. No film grain / screen-space fringe / DOF / motion blur in the capture (the lens material
		// adds its own edge-only chromatic aberration), a touch of tonemapper sharpening, slightly more contrast.
		FPostProcessSettings& Ps = ScopeCapture->PostProcessSettings;
		Ps.bOverride_FilmGrainIntensity = true;
		Ps.FilmGrainIntensity = 0.0f;
		Ps.bOverride_SceneFringeIntensity = true;
		Ps.SceneFringeIntensity = 0.0f;
		Ps.bOverride_Sharpen = true;
		Ps.Sharpen = 0.8f;
		Ps.bOverride_DepthOfFieldFstop = false;
		ScopeCapture->ShowFlags.SetDepthOfField(false);
		ScopeCapture->ShowFlags.SetGrain(false);
		ScopeCapture->ShowFlags.SetSceneColorFringe(false);
		ScopeCapture->ShowFlags.SetVignette(false);
	}
	if (UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		Fx->StartAmbience();
		Fx->Preload();
		if (ScopeCapture)
		{
			TArray<UPrimitiveComponent*> Flash;
			Fx->GetFlashComponents(Flash);
			for (UPrimitiveComponent* C : Flash)
			{
				ScopeCapture->HideComponent(C);
			}
		}
	}
}

void ABRWeaponCharacter::CreateExtensions()
{
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("body.json"));
	const TArray<TSharedPtr<FJsonValue>>* Names = nullptr;
	if (!J.IsValid() || !J->TryGetArrayField(TEXT("extensions"), Names))
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& V : *Names)
	{
		const FString N = V->AsString();
		UClass* C = nullptr;
		for (TObjectIterator<UClass> It; It; ++It)
		{
			if (It->IsChildOf(UBRCharacterExtension::StaticClass()) && !It->HasAnyClassFlags(CLASS_Abstract) && (It->GetName() == N || It->GetName() == TEXT("U") + N))
			{
				C = *It;
				break;
			}
		}
		if (!C)
		{
			UE_LOG(LogBRWeapon, Log, TEXT("extension %s: no such class (skipped)"), *N);
			continue;
		}
		UBRCharacterExtension* E = NewObject<UBRCharacterExtension>(this, C, FName(*N));
		E->RegisterComponent();
		Extensions.Add(E);
		UE_LOG(LogBRWeapon, Log, TEXT("extension %s created"), *N);
	}
	Extensions.Sort([](const UBRCharacterExtension& A, const UBRCharacterExtension& B) { return A.GetExtPriority() > B.GetExtPriority(); });
}

bool ABRWeaponCharacter::OfferKey(const FKey& Key, bool bPressed)
{
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->HandleKey(Key, bPressed))
		{
			return true;
		}
	}
	return false;
}

bool ABRWeaponCharacter::ExtOwnsHands() const
{
	for (const UBRCharacterExtension* E : Extensions)
	{
		if (E && E->OwnsHands()) { return true; }
	}
	return false;
}

bool ABRWeaponCharacter::ExtOwnsCamera() const
{
	for (const UBRCharacterExtension* E : Extensions)
	{
		if (E && E->OwnsCamera()) { return true; }
	}
	return false;
}

float ABRWeaponCharacter::ExtMoveScale() const
{
	float S = 1.0f;
	for (const UBRCharacterExtension* E : Extensions)
	{
		if (E) { S = FMath::Min(S, E->GetMoveScale()); }
	}
	return S;
}

void ABRWeaponCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
	if (SettingsHandle.IsValid())
	{
		if (UBRSettingsSubsystem* St = UBRSettingsSubsystem::Get(this))
		{
			St->OnSettingsChanged.Remove(SettingsHandle);
		}
		SettingsHandle.Reset();
	}
	Super::EndPlay(Reason);
}

void ABRWeaponCharacter::ApplySettings()
{
	const UBRSettingsSubsystem* St = UBRSettingsSubsystem::Get(this);
	if (!St)
	{
		return;
	}
	const FBRSettings& S = St->GetSettings();
	Sensitivity = BaseSensitivity * S.MouseSensitivity;
	AdsSensitivity = S.AdsSensitivity;
	bInvertY = S.bInvertY;
	// FovDeg is the horizontal hip FOV the menu shows. The shipped look (90) is the game's 70 deg vertical hip view, so the
	// setting scales that: tan(vfov / 2) = tan(35 deg) x tan(FovDeg / 2) / tan(45 deg).
	const float Fov = FMath::Clamp(S.FovDeg, 50.0f, 120.0f);
	WorldVFov = FMath::RadiansToDegrees(2.0f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(35.0f)) * FMath::Tan(FMath::DegreesToRadians(Fov * 0.5f))));
}

UBRShotSubsystem* ABRWeaponCharacter::GetShots() const
{
	return GetWorld() ? GetWorld()->GetSubsystem<UBRShotSubsystem>() : nullptr;
}

void ABRWeaponCharacter::SetupPlayerInputComponent(UInputComponent* PIC)
{
	Super::SetupPlayerInputComponent(PIC);
	if (!PIC)
	{
		return;
	}
	PIC->BindAxisKey(EKeys::MouseX, this, &ABRWeaponCharacter::OnMouseX);
	PIC->BindAxisKey(EKeys::MouseY, this, &ABRWeaponCharacter::OnMouseY);
	PIC->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ABRWeaponCharacter::OnFirePressed);
	PIC->BindKey(EKeys::LeftMouseButton, IE_Released, this, &ABRWeaponCharacter::OnFireReleased);
	PIC->BindKey(EKeys::RightMouseButton, IE_Pressed, this, &ABRWeaponCharacter::OnAdsPressed);
	PIC->BindKey(EKeys::RightMouseButton, IE_Released, this, &ABRWeaponCharacter::OnAdsReleased);
	const FKey Keys[] = {EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::R, EKeys::Up, EKeys::Down, EKeys::Left,
	                     EKeys::Right, EKeys::Z, EKeys::Equals, EKeys::Add, EKeys::Hyphen, EKeys::Subtract, EKeys::H, EKeys::T,
	                     EKeys::MouseScrollUp, EKeys::MouseScrollDown, EKeys::SpaceBar, EKeys::G, EKeys::N, EKeys::PageUp, EKeys::PageDown, EKeys::J, EKeys::V, EKeys::I, EKeys::F1};
	for (const FKey& K : Keys)
	{
		PIC->BindKey(K, IE_Pressed, this, &ABRWeaponCharacter::OnKeyPressed);
		PIC->BindKey(K, IE_Released, this, &ABRWeaponCharacter::OnKeyReleased);
	}
	// keys the extensions use that the character itself does not (5, F5 reserved): offered to them only
	for (const FKey& K : {EKeys::Five, EKeys::F5, EKeys::F, EKeys::Q, EKeys::E, EKeys::X, EKeys::Tab})
	{
		PIC->BindKey(K, IE_Pressed, this, &ABRWeaponCharacter::OnKeyPressed);
		PIC->BindKey(K, IE_Released, this, &ABRWeaponCharacter::OnKeyReleased);
	}
}

// ─── state helpers ──────────────────────────────────────────────────────────────────────────────────────────────────
const FBRGunDef* ABRWeaponCharacter::GetGun() const { return Viewmodel ? Viewmodel->GetGun() : nullptr; }
FName ABRWeaponCharacter::GetGunId() const { return Viewmodel ? Viewmodel->GetGunId() : NAME_None; }

ABRWeaponCharacter::FGunState& ABRWeaponCharacter::State()
{
	FGunState& S = GunStates.FindOrAdd(GetGunId());
	if (S.Rounds < 0)
	{
		S.Rounds = GetCapacityTotal();   // a full magazine and one in the chamber
	}
	if (S.Mag <= 0.0f)
	{
		const FBROpticDef& O = GetOptic();
		if (O.Kind == EBROpticKind::Scope)
		{
			S.Mag = FMath::Clamp(O.MagStart, O.MagMin, O.MagMax);
		}
	}
	return S;
}

const ABRWeaponCharacter::FGunState* ABRWeaponCharacter::StateConst() const { return GunStates.Find(GetGunId()); }

int32 ABRWeaponCharacter::GetRounds() const
{
	const FGunState* S = StateConst();
	return S ? S->Rounds : GetCapacityTotal();
}

int32 ABRWeaponCharacter::GetMagCapacity() const
{
	FBallisticGunInfo Info;
	return UBallisticsSubsystem::FindGun(GetGunId(), Info) ? Info.MagCapacity : 0;
}

bool ABRWeaponCharacter::HasOptic() const { return IsMagOptic(); }

const FBROpticDef& ABRWeaponCharacter::GetOptic() const
{
	static const FBROpticDef Iron;
	const FBRGunDef* G = GetGun();
	return G ? G->Optic : Iron;
}

bool ABRWeaponCharacter::IsMagOptic() const { return GetOptic().Kind == EBROpticKind::Scope; }
bool ABRWeaponCharacter::IsRedDot() const { return GetOptic().Kind == EBROpticKind::RedDot; }

FName ABRWeaponCharacter::GetAmmoId() const
{
	const FGunState* S = StateConst();
	return S && !S->Ammo.IsNone() ? S->Ammo : BRAmmo::DefaultFor(GetGunId());
}

int32 ABRWeaponCharacter::GetZeroM() const
{
	const FGunState* S = StateConst();
	if (S && S->ZeroM > 0)
	{
		return S->ZeroM;
	}
	const FBRGunData* D = BRGunData::Find(GetGunId());
	FBallisticGunInfo Info;
	return D && D->DefaultZeroM > 0 ? D->DefaultZeroM : (UBallisticsSubsystem::FindGun(GetGunId(), Info) ? static_cast<int32>(Info.ZeroRangeM) : 100);
}

float ABRWeaponCharacter::GetSightHeightM() const
{
	const float H = GetOptic().SightHeightM;
	FBallisticGunInfo Info;
	return H >= 0.0f ? H : (UBallisticsSubsystem::FindGun(GetGunId(), Info) ? static_cast<float>(Info.SightHeightM) : 0.05f);
}

float ABRWeaponCharacter::GetRecoilKickMrad(bool bRested) const
{
	const FBRGunDef* G = GetGun();
	if (!G)
	{
		return 0.0f;
	}
	// Aim kick from the free-recoil velocity (bullet + powder-gas momentum / gun mass), x the gun's muzzle-rise factor (a pistol's
	// bore sits high above the hand), brake removes half of its fraction. 12.5 mrad per m/s is calibrated to the AR-15 / M855
	// (1.75 m/s -> the tuned 22 mrad), which puts the P17 at ~90, the M700 ~23 and the brake-fitted M82 ~40 as in the Godot game.
	const FBRGunData* D = BRGunData::Find(G->Id);
	const float Vrec = BRGunData::RecoilVelocityMs(G->Id, GetAmmoId());
	return 12.5f * Vrec * (D ? D->RecoilMech : 1.0f) * (1.0f - G->Brake * 0.5f) * (bRested ? 0.6f : 1.0f);
}

float ABRWeaponCharacter::GetScopeMag() const
{
	const FGunState* S = StateConst();
	return S ? S->Mag : 0.0f;
}

float ABRWeaponCharacter::GetTrueFovDeg() const
{
	const FBROpticDef& O = GetOptic();
	if (O.Kind != EBROpticKind::Scope || O.TrueFovDegAtMin <= 0.0f)
	{
		return CurrentVFov;
	}
	const float Mag = FMath::Max(1.0f, GetScopeMag());
	return O.TrueFovDegAtMin * O.MagMin / Mag;   // game.gd _true_fov
}

float ABRWeaponCharacter::GetTurretElevMrad() const { const FGunState* S = StateConst(); return S ? S->ElevMrad : 0.0f; }
float ABRWeaponCharacter::GetTurretWindMrad() const { const FGunState* S = StateConst(); return S ? S->WindMrad : 0.0f; }
float ABRWeaponCharacter::GetAds() const { return Viewmodel ? Viewmodel->GetAds() : 0.0f; }

bool ABRWeaponCharacter::IsRested() const
{
	// game.gd rested(): rifles within 1.1 m of the bench shooting position
	const FBRGunDef* G = GetGun();
	return G && G->Id != "p17" && FVector::Dist2D(GetActorLocation(), BenchSpot) < 110.0;
}

bool ABRWeaponCharacter::IsKeyDown(const FKey& K) const
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	return PC && PC->IsInputKeyDown(K);
}

void ABRWeaponCharacter::Msg(const FString& Text)
{
	Message = Text;
	MessageAge = 0.0f;
}

void ABRWeaponCharacter::FlowMsg(const FString& Text)
{
	if (UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this))
	{
		Flow->Toast(FText::FromString(Text), 2.5f);
		return;
	}
	Msg(Text);
}

FRotator ABRWeaponCharacter::AimRotation(bool bWithFx) const
{
	// Godot: cam.rotation = (pitch + sway.y + recoil.pitch, yaw + sway.x + recoil.yaw, roll); Godot yaw + = left
	const float P = AimPitch + FMath::RadiansToDegrees(Sway.Y + RecoilPitch);
	const float Y = AimYaw - FMath::RadiansToDegrees(Sway.X + RecoilYaw);
	const float R = (bWithFx && Viewmodel) ? -Viewmodel->GetCamRollDeg() : 0.0f;   // Godot roll + = CCW
	if (bWithFx && Viewmodel)
	{
		const FRotator K = Viewmodel->GetShakeRot();   // camera-only kick spring + shake (never the aim)
		return FRotator(P + K.Pitch, Y + K.Yaw, R);
	}
	return FRotator(P, Y, R);
}

FVector ABRWeaponCharacter::GetAimForward() const
{
	return AimRotation(false).Vector();
}

// ─── W6 ARMORY: loadout ─────────────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponCharacter::RebuildCarriedGun()
{
	if (!Viewmodel || GetGunId().IsNone())
	{
		return;
	}
	const FName Id = GetGunId();
	const bool bWasAds = bAdsHeld;
	bAdsHeld = false;
	FGunState& Gs = GunStates.FindOrAdd(Id);
	BRWeapon::ApplyOptic(Id, BRGunData::OpticOrDefault(Id, Gs.Optic));
	if (!Viewmodel->SetGun(Id))
	{
		return;
	}
	Gs.Mag = 0.0f;   // re-clamped to the new optic's range by State()
	if (Arms && GetGun())
	{
		Arms->ComputeClosure(*GetGun(), Viewmodel);
	}
	State();
	bAdsHeld = bWasAds;
}

void ABRWeaponCharacter::ApplyLoadout(const FBRLoadout& L)
{
	TArray<FName> Order;
	bool bCarriedChanged = false;
	for (const FBRLoadoutSlot& Sl : L.Slots)
	{
		if (!BRGunData::Find(Sl.Gun))
		{
			continue;
		}
		Order.Add(Sl.Gun);
		FGunState& Gs = GunStates.FindOrAdd(Sl.Gun);
		const bool bChanged = Gs.Ammo != Sl.Ammo || Gs.Optic != Sl.Optic || Gs.ZeroM != Sl.ZeroM;
		if (bChanged && Gs.Rounds >= 0 && (Gs.Ammo != Sl.Ammo || Gs.Optic != Sl.Optic))
		{
			Gs.Rounds = -1;   // different ammunition / sights: a fresh magazine
		}
		if (Gs.Optic != Sl.Optic)
		{
			Gs.Mag = 0.0f;
			Gs.ElevMrad = Gs.WindMrad = 0.0f;   // the new optic's turrets start at zero
			bCarriedChanged |= Sl.Gun == GetGunId();
		}
		Gs.Ammo = Sl.Ammo;
		Gs.Optic = Sl.Optic;
		Gs.ZeroM = Sl.ZeroM;
	}
	if (Order.Num() > 0)
	{
		GunOrder = Order;
	}
	if (Viewmodel && !GetGunId().IsNone())
	{
		if (!GunOrder.Contains(GetGunId()))
		{
			for (const FName G : GunOrder)
			{
				if (SelectGun(G))
				{
					break;
				}
			}
		}
		else if (bCarriedChanged)
		{
			RebuildCarriedGun();
		}
		GunIndex = GunOrder.IndexOfByKey(GetGunId());
		if (!GetGunId().IsNone())
		{
			State();
		}
	}
	UE_LOG(LogBRWeapon, Log, TEXT("loadout applied: %s"), *DescribeLoadout());
}

FString ABRWeaponCharacter::DescribeLoadout() const
{
	FString Out = FString::Printf(TEXT("carrying %s ["), *GetGunId().ToString());
	for (const FName G : GunOrder)
	{
		const FGunState* S = GunStates.Find(G);
		FBallisticProjectile Pr;
		const FName Ammo = S && !S->Ammo.IsNone() ? S->Ammo : BRAmmo::DefaultFor(G);
		BRAmmo::MakeProjectile(G, Ammo, 15.0, Pr);
		Out += FString::Printf(TEXT("%s: optic %s ammo %s (MV %.0f m/s, %.2f g) zero %d | "), *G.ToString(), *BRGunData::OpticOrDefault(G, S ? S->Optic : NAME_None).Id.ToString(),
		                       *Ammo.ToString(), Pr.MuzzleVelocityMs, Pr.MassKg * 1000.0, S && S->ZeroM > 0 ? S->ZeroM : (BRGunData::Find(G) ? BRGunData::Find(G)->DefaultZeroM : 0));
	}
	return Out + TEXT("]");
}

// ─── input ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponCharacter::OnMouseX(float V) { MouseAccum.X += V; }
void ABRWeaponCharacter::OnMouseY(float V) { MouseAccum.Y += V; }
void ABRWeaponCharacter::OnKeyReleased(FKey Key)
{
	OfferKey(Key, false);
}

void ABRWeaponCharacter::OnFireReleased()
{
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->HandlePrimary(false)) { return; }
	}
}

void ABRWeaponCharacter::OnFirePressed()
{
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->HandlePrimary(true)) { return; }
	}
	if (ExtOwnsHands()) { return; }
	if (const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this); Flow && Flow->IsMenuOpen())
	{
		return;
	}
	Fire();
}
void ABRWeaponCharacter::OnAdsPressed()
{
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->HandleSecondary(true)) { return; }
	}
	if (ExtOwnsHands()) { return; }
	const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this);
	bAdsHeld = !(Flow && Flow->IsMenuOpen());
}
void ABRWeaponCharacter::OnAdsReleased()
{
	bAdsHeld = false;
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->HandleSecondary(false)) { return; }
	}
}

void ABRWeaponCharacter::OnKeyPressed(FKey Key)
{
	// W6: no gameplay keys under a menu; the mode subsystem (drills, results, ...) gets the key first (contract)
	if (const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this); Flow && Flow->IsMenuOpen())
	{
		return;
	}
	if (OfferKey(Key, true))
	{
		return;
	}
	if (UBRModeSubsystem* Modes = UBRModeSubsystem::Get(this); Modes && Modes->HandleKey(Key))
	{
		return;
	}
	if (Key == EKeys::One) { SelectGun(GunOrder.IsValidIndex(0) ? GunOrder[0] : NAME_None); }
	else if (Key == EKeys::Two) { SelectGun(GunOrder.IsValidIndex(1) ? GunOrder[1] : NAME_None); }
	else if (Key == EKeys::Three) { SelectGun(GunOrder.IsValidIndex(2) ? GunOrder[2] : NAME_None); }
	else if (Key == EKeys::Four) { SelectGun(GunOrder.IsValidIndex(3) ? GunOrder[3] : NAME_None); }
	else if (Key == EKeys::R) { Reload(); }
	else if (Key == EKeys::Up) { Turret(0.1f, 0.0f); }
	else if (Key == EKeys::Down) { Turret(-0.1f, 0.0f); }
	else if (Key == EKeys::Right) { Turret(0.0f, 0.1f); }
	else if (Key == EKeys::Left) { Turret(0.0f, -0.1f); }
	else if (Key == EKeys::Z)
	{
		FGunState& S = State();
		S.ElevMrad = S.WindMrad = 0.0f;
		Msg(TEXT("Turrets returned to zero"));
	}
	else if (Key == EKeys::Equals || Key == EKeys::Add || Key == EKeys::PageUp) { Zoom(1.0f); }
	else if (Key == EKeys::Hyphen || Key == EKeys::Subtract || Key == EKeys::PageDown) { Zoom(-1.0f); }
	else if (Key == EKeys::MouseScrollUp || Key == EKeys::MouseScrollDown)
	{
		const float Dir = Key == EKeys::MouseScrollUp ? 1.0f : -1.0f;
		if (HasOptic() && GetAds() > 0.5f)
		{
			Zoom(Dir);   // game.gd: the wheel zooms the scope while aiming
		}
		else
		{
			SwitchGun(Key == EKeys::MouseScrollUp ? -1 : 1);
		}
	}
	else if (Key == EKeys::H)
	{
		if (UBRShotSubsystem* S = GetShots()) { S->ResetRange(); }   // marks + destruction + explosive / melon targets + water
		FlowMsg(TEXT("Range reset: targets pasted, damage repaired"));
	}
	else if (Key == EKeys::T)
	{
		if (UBRShotSubsystem* S = GetShots())
		{
			S->bDrawTrajectory = !S->bDrawTrajectory;
			FlowMsg(FString::Printf(TEXT("Trajectory trace %s"), S->bDrawTrajectory ? TEXT("ON") : TEXT("OFF")));
		}
	}
	else if (Key == EKeys::G)
	{
		if (UBRShotSubsystem* S = GetShots())
		{
			S->Env.bWind = !S->Env.bWind;
			FlowMsg(FString::Printf(TEXT("Wind %s"), S->Env.bWind ? TEXT("ON (4 m/s from 3 o'clock, gusting)") : TEXT("OFF")));
		}
	}
	else if (Key == EKeys::N)
	{
		if (UBRShotSubsystem* S = GetShots())
		{
			S->bDispersion = !S->bDispersion;
			bAimSway = S->bDispersion;
			FlowMsg(FString::Printf(TEXT("Dispersion + sway %s"), S->bDispersion ? TEXT("ON") : TEXT("OFF")));
		}
	}
	else if (Key == EKeys::V)
	{
		bScopeLensMode = !bScopeLensMode;
		Msg(bScopeLensMode ? TEXT("Scope: through the lens") : TEXT("Scope: full-screen view"));
	}
	else if (Key == EKeys::I)
	{
		bReticleIllum = !bReticleIllum;
		BRWeapon::PlayFoley(this, TEXT("parallax_ring"), NAME_None, 0.4f);
		Msg(bReticleIllum ? TEXT("Reticle illumination ON") : TEXT("Reticle illumination OFF"));
	}
	else if (Key == EKeys::F1)
	{
		bDebugHud = !bDebugHud;
	}
	else if (Key == EKeys::J)
	{
		bShowArms = !bShowArms;
		Msg(FString::Printf(TEXT("Arms %s"), bShowArms ? TEXT("ON") : TEXT("OFF")));
	}
	else if (Key == EKeys::SpaceBar)
	{
		if (GetAds() < 0.5f)
		{
			Jump();
		}
	}
}

bool ABRWeaponCharacter::SelectGun(FName GunId)
{
	if (GunId.IsNone() || !Viewmodel || Unavailable.Contains(GunId))
	{
		return false;
	}
	if (GetGunId() == GunId)
	{
		return true;
	}
	// W6: fit the loadout's optic (state of the gun, else its default) before the meshes are built
	{
		FGunState& Gs = GunStates.FindOrAdd(GunId);
		BRWeapon::ApplyOptic(GunId, BRGunData::OpticOrDefault(GunId, Gs.Optic));
	}
	// switching guns cancels a reload in progress (the magazine is not refilled)
	if (!Viewmodel->SetGun(GunId))
	{
		Unavailable.Add(GunId);
		Msg(FString::Printf(TEXT("%s: meshes not found"), *GunId.ToString()));
		return false;
	}
	GunIndex = GunOrder.IndexOfByKey(GunId);
	GunAge = 0.0f;
	if (Arms && GetGun())
	{
		Arms->ComputeClosure(*GetGun(), Viewmodel);   // round 3: fingers wrap the grip / fore-end of this gun
	}
	State();
	if (!BRWeapon::PlayFoley(this, TEXT("gun_pickup"), GunId, 0.7f))
	{
		BRWeapon::PlaySound2D(this, TEXT("slide_back_1"), 0.35f, 1.3f);
	}
	return true;
}

void ABRWeaponCharacter::SwitchGun(int32 Dir)
{
	if (GunOrder.Num() == 0)
	{
		return;
	}
	for (int32 K = 1; K <= GunOrder.Num(); ++K)
	{
		const int32 I = ((GunIndex + Dir * K) % GunOrder.Num() + GunOrder.Num()) % GunOrder.Num();
		if (SelectGun(GunOrder[I]))
		{
			return;
		}
	}
}

void ABRWeaponCharacter::Zoom(float Dir)
{
	if (ExtOwnsHands()) { return; }
	const FBROpticDef& O = GetOptic();
	if (O.Kind != EBROpticKind::Scope || O.MagMax <= O.MagMin)
	{
		return;
	}
	FGunState& S = State();
	S.Mag = FMath::Clamp(S.Mag * (Dir > 0 ? 1.12f : 1.0f / 1.12f), O.MagMin, O.MagMax);
	BRWeapon::PlayFoley(this, TEXT("zoom_ring"), NAME_None, 0.35f);
}

void ABRWeaponCharacter::Turret(float DElev, float DWind)
{
	if (!HasOptic())
	{
		Msg(IsRedDot() ? TEXT("Red dot: hold over instead (no turrets)") : TEXT("Iron sights: hold over instead"));
		return;
	}
	FGunState& S = State();
	S.ElevMrad = FMath::RoundToFloat((S.ElevMrad + DElev) * 10.0f) / 10.0f;
	S.WindMrad = FMath::RoundToFloat((S.WindMrad + DWind) * 10.0f) / 10.0f;
	BRWeapon::PlayFoley(this, TEXT("turret_click"), NAME_None, 0.6f);
}

void ABRWeaponCharacter::Reload()
{
	if (ExtOwnsHands()) { return; }
	const FBRGunDef* G = GetGun();
	if (!G || !Viewmodel || Viewmodel->IsReloading())
	{
		return;
	}
	FGunState& S = State();
	if (S.Rounds >= GetCapacityTotal())
	{
		Msg(TEXT("Magazine is full"));
		return;
	}
	// W6: a tactical reload (round still chambered: swap the magazine, keep the +1) is quicker than an empty one (bolt / slide
	// locked back: new magazine, then the action is released or racked)
	S.bReloadEmpty = S.Rounds <= 0;
	const FBRGunData* D = BRGunData::Find(G->Id);
	Viewmodel->StartReload(S.bReloadEmpty ? 1.0f : (D ? D->TacticalReloadRate : 1.3f), S.bReloadEmpty);
	Msg(Viewmodel->IsCycling() ? TEXT("Reload queued") : S.bReloadEmpty ? TEXT("Reload (empty)") : TEXT("Tactical reload"));
}

// W13 CORE (LEAD 21:12): hip fire met the centred hip crosshair nowhere. The bullet left the viewmodel's HIP muzzle (below / right of
// the eye) parallel to the line of sight with the ADS sight-height zero, so it landed the muzzle's offset away from the crosshair
// (real input, jitter off: p17 11 cm low / 4 cm right at 8.7 m, ar15 7 cm low / 9 cm left). At the hip (ADS < 0.9) the bore now converges on the point under the
// crosshair (the aim ray's first hit, else 300 m), zeroed at that distance from the muzzle (sight height 0), exactly as W7 TPS's shot
// override does in third person; the hip jitter (12 mrad sigma) and dispersion are unchanged; ADS is unchanged.
// br.weapon.HipConverge 0 = the old parallel hip shot.
static TAutoConsoleVariable<int32> CVarBRHipConverge(TEXT("br.weapon.HipConverge"), 1,
	TEXT("W13 CORE: 1 = hip shots converge on the point under the crosshair (zeroed at that distance); 0 = parallel to the sight line from the hip muzzle (old)."));

static TAutoConsoleVariable<float> CVarBRHipJitterScale(TEXT("br.weapon.HipJitterScale"), 1.0f,
	TEXT("W13 CORE (tests): scale of the hip-fire jitter (12 mrad sigma). 1 = normal; 0 = none (measures the systematic hip point of impact)."));

void ABRWeaponCharacter::Fire()
{
	if (ExtOwnsHands()) { return; }
	const FBRGunDef* G = GetGun();
	UBRShotSubsystem* Shots = GetShots();
	if (!G || !Shots || !Viewmodel || Viewmodel->IsReloading() || Viewmodel->IsCycling())
	{
		return;
	}
	if (bSprinting || SprintE > 0.35f)
	{
		// gun lowered in the sprint: the trigger press ends the sprint first (sprint-out), no shot this time
		bSprintBlock = true;
		return;
	}
	FBallisticGunInfo Info;
	UBallisticsSubsystem::FindGun(G->Id, Info);
	FGunState& S = State();
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - S.LastShot < Info.RateLimitS)
	{
		return;
	}
	if (S.Rounds <= 0)
	{
		if (!BRWeapon::PlayFoley(this, TEXT("dry_fire"), G->Id, 0.8f))
		{
			BRWeapon::PlaySound2D(this, TEXT("dry_fire_1"), 0.8f);
		}
		Msg(TEXT("Click - empty (R to reload)"));
		S.LastShot = Now;
		return;
	}
	S.Rounds--;
	S.LastShot = Now;
	LastFireAge = 0.0f;

	// game.gd fire(): aim basis without the presentation layers; zero + turrets + hip / dispersion jitter
	// W7 TPS: an extension (third person) may start the shot at the body's muzzle and converge it on the point under the crosshair
	FVector OvMuzzle = FVector::ZeroVector, OvTarget = FVector::ZeroVector;
	bool bOverride = false;
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->GetShotOverride(OvMuzzle, OvTarget)) { bOverride = true; break; }
	}
	bool bHipConverge = false;   // W13 CORE
	if (!bOverride && CVarBRHipConverge.GetValueOnGameThread() != 0 && Viewmodel->GetAds() < 0.9f && Camera)
	{
		const FVector Eye = Camera->GetComponentLocation();
		const FVector Af = FRotationMatrix(AimRotation(false)).GetUnitAxis(EAxis::X);
		FVector T = Eye + Af * 30000.0;
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRHipAim), true, this);
		if (GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye + Af * 200000.0, ECC_Visibility, Q))
		{
			T = Hit.ImpactPoint;
		}
		const FVector Muz = Viewmodel->GetMuzzleWorld();
		const FVector ToT = T - Muz;
		if (ToT.Size() < 150.0 || FVector::DotProduct(ToT, Af) < 75.0)
		{
			T = Eye + Af * 30000.0;   // a wall in the face / an aim point behind the muzzle: converge far along the aim ray
		}
		OvMuzzle = Muz;
		OvTarget = T;
		bOverride = true;
		bHipConverge = true;
	}
	FMatrix Aim = FRotationMatrix(AimRotation(false));
	if (bOverride)
	{
		const FVector Fo = (OvTarget - OvMuzzle).GetSafeNormal();
		Aim = FRotationMatrix::MakeFromXZ(Fo, FVector::UpVector);
	}
	const FVector F = Aim.GetUnitAxis(EAxis::X), R = Aim.GetUnitAxis(EAxis::Y), U = Aim.GetUnitAxis(EAxis::Z);
	const FName Ammo = GetAmmoId();
	// override: the bore starts ON the line to the target (sight height 0), zeroed at the target's distance
	double Elev = bOverride ? Shots->ZeroAngle(G->Id, Ammo, FMath::Clamp(FMath::RoundToInt(FVector::Dist(OvMuzzle, OvTarget) / 100.0), 1, 2000), 0.0)
	                        : Shots->ZeroAngle(G->Id, Ammo, GetZeroM(), GetSightHeightM());
	double Wnd = 0.0;
	if (IsMagOptic())
	{
		Elev += S.ElevMrad / 1000.0;
		Wnd += S.WindMrad / 1000.0;
	}
	if (Viewmodel->GetAds() < 0.9f)
	{
		const double Js = FMath::Max(0.0f, CVarBRHipJitterScale.GetValueOnGameThread());   // W13 CORE (tests; 1 = unchanged)
		Elev += BRWeapon::Gauss() * 0.012 * Js;
		Wnd += BRWeapon::Gauss() * 0.012 * Js;
	}
	float MvOff = 0.0f;
	if (Shots->bDispersion)
	{
		const double Sd = G->Moa * 0.2909 / 1000.0 / 2.8;
		Elev += BRWeapon::Gauss() * Sd;
		Wnd += BRWeapon::Gauss() * Sd;
		MvOff = BRWeapon::Gauss() * G->MvSdMs;
	}
	FBRShotRequest Req;
	Req.GunId = G->Id;
	Req.GunName = Info.ShortName.IsEmpty() ? G->Id.ToString() : Info.ShortName;
	Req.MuzzleCm = bOverride ? OvMuzzle : Viewmodel->GetMuzzleWorld();
	Req.Dir = (F + U * FMath::Tan(Elev) + R * FMath::Tan(Wnd)).GetSafeNormal();
	Req.EyeCm = (bOverride && !bHipConverge) ? OvMuzzle : Camera->GetComponentLocation();   // W13 CORE: hip shots keep the eye (shot card LOS)
	Req.AimF = F;
	Req.AimR = R;
	Req.AimU = U;
	if (bHipConverge)
	{
		// W13 CORE: the shot card's LOS offsets stay relative to the line of sight (the eye's aim), not the converged bore
		const FMatrix EyeAim = FRotationMatrix(AimRotation(false));
		Req.AimF = EyeAim.GetUnitAxis(EAxis::X);
		Req.AimR = EyeAim.GetUnitAxis(EAxis::Y);
		Req.AimU = EyeAim.GetUnitAxis(EAxis::Z);
	}
	Req.MvOffsetMs = MvOff;
	Req.Shooter = this;
	Req.AmmoId = Ammo;
	Shots->Fire(Req);

	if (UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		Fx->Gunshot(*G, Camera->GetComponentLocation(), F);   // report + tail + brake blast + traced echoes
	}
	const bool bRested = IsRested();
	const float Kick = GetRecoilKickMrad(bRested);   // W6: real impulse / gun weight / ammunition instead of a per-gun constant
	RecoilVp += Kick * FMath::FRandRange(0.8f, 1.2f) * 0.014f;
	RecoilVy += FMath::FRandRange(-0.5f, 0.5f) * Kick * 0.0056f;
	{
		// the viewmodel's visual kick follows the same impulse relative to the gun's stock load
		const float Vs = BRGunData::RecoilVelocityMs(G->Id, Ammo), V0 = BRGunData::RecoilVelocityMs(G->Id, BRAmmo::DefaultFor(G->Id));
		Viewmodel->Fire(V0 > 0.01f ? FMath::Clamp(Vs / V0, 0.6f, 1.5f) : 1.0f);
	}
	if (S.Rounds == 0)
	{
		Msg(TEXT("Empty, action locked back - R to reload"));
	}
}

// ─── per-frame ──────────────────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponCharacter::UpdateMovement(float Dt)
{
	const FRotator YawRot(0.0f, AimYaw, 0.0f);
	const FVector Fwd = YawRot.Vector();
	const FVector Right = FRotationMatrix(YawRot).GetUnitAxis(EAxis::Y);
	FVector Mv = FVector::ZeroVector;
	if (IsKeyDown(EKeys::W)) Mv += Fwd;
	if (IsKeyDown(EKeys::S)) Mv -= Fwd;
	if (IsKeyDown(EKeys::D)) Mv += Right;
	if (IsKeyDown(EKeys::A)) Mv -= Right;
	const float Ads = GetAds();
	bCrouching = IsKeyDown(EKeys::LeftControl) || IsKeyDown(EKeys::C) || bAutoCrouch;
	const bool bShift = IsKeyDown(EKeys::LeftShift);
	// sprint: Shift + forward, cancelled by aiming (RMB wins), crouching or a reload in progress
	if (!bShift || !IsKeyDown(EKeys::W))
	{
		bSprintBlock = false;   // a fire press during the sprint holds it off until Shift / W is released
	}
	bSprinting = ((bShift && IsKeyDown(EKeys::W)) || bAutoSprint) && !bAdsHeld && !bSprintBlock && Ads < 0.1f && !bCrouching && !(Viewmodel && Viewmodel->IsReloading());
	const float Sp = bSprinting ? 340.0f : (bCrouching ? 90.0f : 150.0f);
	GetCharacterMovement()->MaxWalkSpeed = Sp * (Ads > 0.5f ? 0.4f : 1.0f);
	if (bAutoWalk)
	{
		Mv = Fwd;
	}
	if (!Mv.IsNearlyZero())
	{
		AddMovementInput(Mv.GetSafeNormal(), ExtMoveScale());
	}
	EyeDrop = FMath::FInterpTo(EyeDrop, bCrouching ? CrouchDropCm : 0.0f, Dt, 8.0f);
	// footsteps (Godot Sfx.footstep): one per stride, sample set by the surface under the feet
	const float Hs = GetVelocity().Size2D();
	if (GetCharacterMovement()->IsMovingOnGround() && Hs > 40.0f)
	{
		StepDist += Hs * Dt;
		const float Stride = bSprinting ? 95.0f : 72.0f;
		// head-bob phase rides the stride: heel strikes (footstep sounds) at multiples of PI
		BobPhase = StepBase + PI * FMath::Clamp(StepDist / Stride, 0.0f, 1.0f);
		if (StepDist > Stride)
		{
			StepDist = 0.0f;
			StepBase += PI;
			BobPhase = StepBase;
			FHitResult Hit;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(BRStep), true, this);
			Q.bReturnFaceIndex = true;
			const FVector Feet = GetActorLocation() - FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
			FString Surf = TEXT("dirt");
			if (GetWorld()->LineTraceSingleByChannel(Hit, Feet + FVector(0, 0, 20), Feet - FVector(0, 0, 40), ECC_Visibility, Q))
			{
				switch (UBRFxSubsystem::ClassifyHit(Hit))
				{
				case EBRSurface::Wood: Surf = TEXT("wood"); break;
				case EBRSurface::Concrete: case EBRSurface::Steel: Surf = TEXT("concrete"); break;
				case EBRSurface::Gravel: Surf = TEXT("gravel"); break;
				case EBRSurface::Grass: Surf = TEXT("grass"); break;
				default: break;
				}
			}
			const float Vol = FMath::Clamp(Hs / 340.0f, 0.25f, 0.8f) * (bCrouching ? 0.5f : 1.0f);
			BRWeapon::PlayFoley(this, FString::Printf(TEXT("step_%s"), *Surf), NAME_None, Vol);
			if (bSprinting && FMath::FRand() < 0.4f)
			{
				BRWeapon::PlayFoley(this, TEXT("gear_rattle"), NAME_None, 0.25f);
			}
		}
	}
	else
	{
		StepDist = FMath::Min(StepDist, 50.0f);
	}
}

void ABRWeaponCharacter::UpdateAim(float Dt)
{
	if (!bAimInit && GetController())
	{
		const FRotator C = GetController()->GetControlRotation();
		AimYaw = C.Yaw;
		AimPitch = FRotator::NormalizeAxis(C.Pitch);
		bAimInit = true;
	}
	// mouse look, scaled by the zoom (game.gd _unhandled_input)
	FVector2D Counts = MouseAccum / GMouseAxisScale;   // UE MouseY > 0 = mouse moved up
	MouseAccum = FVector2D::ZeroVector;
	for (UBRCharacterExtension* E : Extensions)
	{
		if (E && E->HandleLook(Counts))
		{
			Counts = FVector2D::ZeroVector;
			break;
		}
	}
	float K = GLookRadPerCount * Sensitivity * (CurrentVFov / WorldVFov);
	if (bScopeView || (bScopeLens && GetAds() > 0.9f))
	{
		K = GLookRadPerCount * Sensitivity * (GetTrueFovDeg() / WorldVFov) * 1.6f;
	}
	if (GetAds() > 0.5f)
	{
		K *= AdsSensitivity;
	}
	const float DYaw = Counts.X * K;
	const float DPitch = Counts.Y * K * (bInvertY ? -1.0f : 1.0f);
	AimYaw = FRotator::NormalizeAxis(AimYaw + FMath::RadiansToDegrees(DYaw));
	AimPitch = FMath::Clamp(AimPitch + FMath::RadiansToDegrees(DPitch), -83.0f, 83.0f);
	LookDeltaRad = FVector2D(DYaw, DPitch);
	if (AController* C = GetController())
	{
		C->SetControlRotation(FRotator(AimPitch, AimYaw, 0.0f));
	}

	// breathing / sway (game.gd _update_view)
	const FBRGunDef* G = GetGun();
	const float Ads = GetAds();
	const bool bRested = IsRested() && Ads > 0.5f;
	const bool bShift = IsKeyDown(EKeys::LeftShift);
	bHoldingBreath = bShift && Ads > 0.5f && BreathRecover <= 0.0f;
	if (bHoldingBreath)
	{
		BreathT += Dt;
		if (BreathT > 8.0f)
		{
			BreathRecover = 3.0f;
			BreathT = 0.0f;
			Msg(TEXT("Out of breath"));
		}
	}
	else
	{
		BreathT = FMath::Max(0.0f, BreathT - Dt * 2.0f);
		BreathRecover = FMath::Max(0.0f, BreathRecover - Dt);
	}
	float Amp = 0.0f;
	if (G && bAimSway)
	{
		const float RestedMrad = G->Id == "p17" ? G->SwayMrad : (G->Id == "m700" ? 0.18f : (G->Id == "m82" ? 0.3f : 0.35f));
		Amp = (bRested ? RestedMrad : G->SwayMrad) / 1000.0f;
	}
	if (Ads < 0.5f)
	{
		Amp *= 1.5f;
	}
	float BreathAmp = 1.0f, Tremor = 1.0f;
	if (bHoldingBreath)
	{
		BreathAmp = 0.05f;
		Tremor = BreathT < 4.0f ? 0.35f : 0.35f + (BreathT - 4.0f) * 0.4f;
	}
	if (BreathRecover > 0.0f)
	{
		Tremor = 1.8f;
	}
	const float Tt = SimT;
	Sway.X = Amp * Tremor * (0.55f * FMath::Sin(Tt * 0.63f) + 0.3f * FMath::Sin(Tt * 1.37f + 1.0f) + 0.15f * FMath::Sin(Tt * 3.1f + 2.0f));
	Sway.Y = Amp * (BreathAmp * 0.8f * FMath::Sin(Tt * 2.0f * PI / 4.2f) + Tremor * 0.3f * FMath::Sin(Tt * 1.13f + 0.4f) + Tremor * 0.12f * FMath::Sin(Tt * 3.7f));
	// aim recoil springs (substepped for stability)
	const int32 N = FMath::Max(1, FMath::CeilToInt(Dt * 240.0f));
	const float H = Dt / N;
	for (int32 I = 0; I < N; ++I)
	{
		RecoilVp += (-60.0f * RecoilPitch - 12.0f * RecoilVp) * H;
		RecoilPitch += RecoilVp * H;
		RecoilVy += (-60.0f * RecoilYaw - 12.0f * RecoilVy) * H;
		RecoilYaw += RecoilVy * H;
	}
}

void ABRWeaponCharacter::UpdateView(float Dt)
{
	const FBRGunDef* G = GetGun();
	// W7 extensions: owned hands hide the gun / arms and end any aim; an owned camera leaves ours inactive
	const bool bExtHands = ExtOwnsHands(), bExtCam = ExtOwnsCamera();
	if (bExtHands)
	{
		bAdsHeld = false;
	}
	if (Camera && Camera->IsActive() == bExtCam)
	{
		Camera->SetActive(!bExtCam);
	}
	// camera: eye height (crouch), presentation roll + shake on top of the aim
	Camera->SetRelativeLocation(FVector(0.0f, 0.0f, EyeHeightCm - GCapsuleHalf - EyeDrop));
	Camera->SetWorldRotation(AimRotation(true));
	if (Viewmodel)
	{
		Camera->AddRelativeLocation(Viewmodel->GetShakeOffsetCm());
	}
	// round 3 camera feel (head bob, landing dip, handheld drift): camera-local, never the aim
	Camera->AddLocalOffset(FeelPos);
	Camera->AddLocalRotation(FeelRot);

	// viewmodel rig
	if (Viewmodel && G)
	{
		UBRViewmodelComponent::FInputs In;
		In.Dt = Dt;
		In.bHandsBusy = bExtHands;
		In.bEmpty = GetRounds() <= 0;
		In.bWantAds = bAdsHeld;
		In.bSprint = bSprinting;
		In.bCrouch = bCrouching;
		In.bRested = IsRested();
		In.bOnFloor = GetCharacterMovement()->IsMovingOnGround();
		const FVector V = GetVelocity() / 100.0;
		const FRotator YawRot(0.0f, AimYaw, 0.0f);
		const FVector Lv = YawRot.UnrotateVector(V);
		In.MoveLocal = FVector2D(Lv.Y, Lv.X);
		In.VelZ = V.Z;
		In.LookDelta = LookDeltaRad;
		In.bHoldBreath = bHoldingBreath;
		In.bTriggerHeld = IsKeyDown(EKeys::LeftMouseButton);
		In.OwnerVelocityCmS = GetVelocity();
		const bool bWasAds = Viewmodel->GetAds() > 0.5f;
		Viewmodel->UpdatePose(In);
		if (!bWasAds && Viewmodel->GetAds() > 0.5f)
		{
			BRWeapon::PlayFoley(this, G->Id == "p17" ? TEXT("hand_grip") : TEXT("shoulder"), G->Id, 0.5f);   // stock into the shoulder
		}
		if (Viewmodel->ConsumeReloadDone())
		{
			FGunState& Rs = State();
			Rs.Rounds = Rs.bReloadEmpty ? GetMagCapacity() : GetCapacityTotal();   // empty: the released action chambers one from the new magazine
			Msg(FString::Printf(TEXT("Reloaded: %d + %d"), GetMagRounds(), IsChambered() ? 1 : 0));
			UE_LOG(LogBRWeapon, Log, TEXT("BRHANDLING %s ready mag=%d chamber=%d"), *G->Id.ToString(), GetMagRounds(), IsChambered());
		}
	}

	// FOV: ADS zoom rides the rig's eased ADS (+ recoil FOV punch); the scope is a full-screen magnified view
	const float Ads = GetAds();
	const bool bOptic = IsMagOptic();
	const float AdsFov = bOptic ? AdsVFovScope : AdsVFovIron;
	float VFov = FMath::Lerp(WorldVFov, AdsFov, Ads) + (Viewmodel ? Viewmodel->GetFovPunchDeg() : 0.0f);
	bScopeView = bOptic && Ads > 0.92f && !bScopeLensMode && !bExtCam && !bExtHands;
	bScopeLens = bOptic && bScopeLensMode && Ads > 0.3f && !bExtCam && !bExtHands;
	if (bScopeView)
	{
		const float TrueFov = GetTrueFovDeg();
		VFov = FMath::RadiansToDegrees(2.0f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(TrueFov) * 0.5f) / ScopeCircleFrac));
	}
	VFov *= FeelFovMul;   // breath-hold tunnel / out-of-breath pulse
	CurrentVFov = VFov;
	const float HFov = BRWeapon::VFovToHFov(VFov);
	Camera->SetFieldOfView(HFov);
	if (Viewmodel)
	{
		Viewmodel->SetGunHidden(bScopeView || bExtHands || bExtCam);
		if (Arms)
		{
			const bool bArmsVisible = bShowArms && !bScopeView && G && !bExtHands && !bExtCam;
			Arms->SetVisibility(bArmsVisible);
			if (bArmsVisible)
			{
				FBRHandTarget Rt, Lt;
				Viewmodel->GetHandTargets(Rt, Lt);
				Arms->Solve(*G, Rt, Lt, Ads, Dt);
			}
		}
		const float FpH = BRWeapon::VFovToHFov(Viewmodel->GetViewmodelVFov(bScopeView ? AdsFov : VFov));
		Camera->FirstPersonFieldOfView = FpH;
		Camera->FirstPersonScale = FirstPersonScale;
		Viewmodel->SetRenderFovs(HFov, FpH, FirstPersonScale);
	}
	UpdateScopeLens(VFov);
	// round 3: angular pixel size of the view that matters (scope image when scoped): FX size themselves to stay readable
	if (UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		int32 Vx = 1600, Vy = 900;
		if (const APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			PC->GetViewportSize(Vx, Vy);
		}
		Vy = FMath::Max(Vy, 120);
		float Pr = FMath::DegreesToRadians(CurrentVFov) / Vy;
		if (bScopeLens && GetAds() > 0.8f)
		{
			Pr = FMath::DegreesToRadians(GetTrueFovDeg()) / FMath::Max(64.0f, FMath::Min(static_cast<float>(ScopeRTSize), 2.0f * LensRadiusPx));
		}
		else if (bScopeView)
		{
			Pr = FMath::DegreesToRadians(GetTrueFovDeg()) / (Vy * ScopeCircleFrac);
		}
		Fx->ViewPixelRad = Pr;
	}
}

namespace BRScopeOptNS
{
	// W12 SWEEP: groom LOD while scoped. UE picks a groom's LOD per rendered view family from its largest screen size over that
	// family's views, with no frustum test; the 2-deg scope capture makes every human's hair "huge", so every groom in the world
	// switched to strands (interpolation + voxelisation + shadow visibility) in the capture, and back to cards in the eye's view,
	// every frame. Grooms outside the scope's view are forced to the LOD the eye's view picks (same formula as GroomManager's
	// GetHairInstanceLODIndex over the asset's LOD screen sizes); grooms in the scope's view keep the automatic LOD (strands up close).
	struct FGroomLods
	{
		TArray<TArray<float>> Sizes;   // per group: LOD screen sizes
		TArray<TArray<uint8>> Types;   // per group: EGroomGeometryType per LOD (0 strands, 1 cards, 2 meshes)
	};
	struct FGroom
	{
		TWeakObjectPtr<UPrimitiveComponent> C;
		TSharedPtr<const FGroomLods> Lods;   // shared: map values move when the map grows
		int32 Prev = -1;   // forced LOD the face component set (-1 = automatic)
		int32 Set = -2;    // what we forced (-2 = untouched)
	};
	static TArray<FGroom> GGrooms;
	static TMap<TWeakObjectPtr<UObject>, TSharedPtr<FGroomLods>> GAssetLods;
	static bool GActive = false;
	static double GScanAt = -1.0;
	static TWeakObjectPtr<UWorld> GWorld;

	static UClass* GroomClass()
	{
		static TWeakObjectPtr<UClass> Cls;
		if (!Cls.IsValid())
		{
			Cls = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomComponent"));
		}
		return Cls.Get();
	}

	// reflection (the module does not link HairStrandsCore): GroomAsset->HairGroupsLOD[g].LODs[i].{ScreenSize, GeometryType}
	static TSharedPtr<const FGroomLods> AssetLods(UPrimitiveComponent* P)
	{
		FObjectPropertyBase* AP = FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("GroomAsset"));
		UObject* A = AP ? AP->GetObjectPropertyValue_InContainer(P) : nullptr;
		if (!A)
		{
			return nullptr;
		}
		if (const TSharedPtr<FGroomLods>* F = GAssetLods.Find(A))
		{
			return (*F)->Sizes.Num() ? *F : nullptr;
		}
		TSharedPtr<FGroomLods> OutP = MakeShared<FGroomLods>();
		GAssetLods.Add(A, OutP);
		FGroomLods& Out = *OutP;
		FArrayProperty* GP = FindFProperty<FArrayProperty>(A->GetClass(), TEXT("HairGroupsLOD"));
		FStructProperty* GS = GP ? CastField<FStructProperty>(GP->Inner) : nullptr;
		FArrayProperty* LP = GS ? FindFProperty<FArrayProperty>(GS->Struct, TEXT("LODs")) : nullptr;
		FStructProperty* LS = LP ? CastField<FStructProperty>(LP->Inner) : nullptr;
		FFloatProperty* SP = LS ? FindFProperty<FFloatProperty>(LS->Struct, TEXT("ScreenSize")) : nullptr;
		FProperty* TP = LS ? FindFProperty<FProperty>(LS->Struct, TEXT("GeometryType")) : nullptr;
		if (!SP)
		{
			UE_LOG(LogBRWeapon, Warning, TEXT("W12 SWEEP scope groom LOD: no HairGroupsLOD/ScreenSize on %s (scope keeps automatic groom LODs)"), *A->GetName());
			return nullptr;
		}
		FScriptArrayHelper GH(GP, GP->ContainerPtrToValuePtr<void>(A));
		FString Desc;
		for (int32 g = 0; g < GH.Num(); ++g)
		{
			const void* G = GH.GetRawPtr(g);
			FScriptArrayHelper LH(LP, LP->ContainerPtrToValuePtr<void>(G));
			TArray<float>& Sz = Out.Sizes.AddDefaulted_GetRef();
			TArray<uint8>& Ty = Out.Types.AddDefaulted_GetRef();
			for (int32 i = 0; i < LH.Num(); ++i)
			{
				const void* L = LH.GetRawPtr(i);
				Sz.Add(SP->GetPropertyValue_InContainer(L));
				uint8 T = 0;
				if (const FEnumProperty* EP = CastField<FEnumProperty>(TP))
				{
					T = static_cast<uint8>(EP->GetUnderlyingProperty()->GetSignedIntPropertyValue(EP->ContainerPtrToValuePtr<void>(L)));
				}
				else if (const FByteProperty* BP = CastField<FByteProperty>(TP))
				{
					T = BP->GetPropertyValue_InContainer(L);
				}
				Ty.Add(T);
				Desc += FString::Printf(TEXT(" g%d.L%d=%.3f/%s"), g, i, Sz.Last(), T == 0 ? TEXT("S") : (T == 1 ? TEXT("C") : TEXT("M")));
			}
		}
		UE_LOG(LogBRWeapon, Log, TEXT("W12 SWEEP scope groom LODs %s:%s"), *A->GetName(), *Desc);
		return Out.Sizes.Num() ? OutP : nullptr;
	}

	// GroomManager.cpp GetHairInstanceLODIndex (5.8), no LOD bias
	static float LodIndex(const TArray<float>& S, float Size)
	{
		const int32 N = S.Num();
		float Out = 0.f;
		if (N > 1 && Size < S[0])
		{
			for (int32 i = 1; i < N; ++i)
			{
				if (Size >= S[i])
				{
					const float D = FMath::Abs(S[i - 1] - S[i]);
					const float T = D > 0.f ? FMath::Clamp(FMath::Abs(Size - S[i]) / D, 0.f, 1.f) : 0.f;
					Out = (i - 1) + (1.f - T);
					break;
				}
				if (i == N - 1)
				{
					Out = static_cast<float>(i);
				}
			}
		}
		return Out;
	}

	void Restore()
	{
		for (FGroom& G : GGrooms)
		{
			UPrimitiveComponent* P = G.C.Get();
			ILODSyncInterface* L = P ? Cast<ILODSyncInterface>(P) : nullptr;
			if (L && G.Set != -2 && L->GetForceRenderedLOD() == G.Set)
			{
				L->SetForceRenderedLOD(G.Prev);
			}
		}
		GGrooms.Reset();
		GActive = false;
	}

	void Scan(UWorld* W)
	{
		UClass* Cls = GroomClass();
		if (!Cls)
		{
			return;
		}
		TArray<UObject*> Objs;
		GetObjectsOfClass(Cls, Objs, true, RF_ClassDefaultObject, EInternalObjectFlags::Garbage);
		int32 Added = 0;
		for (UObject* O : Objs)
		{
			UPrimitiveComponent* P = Cast<UPrimitiveComponent>(O);
			if (!P || P->GetWorld() != W || !P->IsRegistered() || GGrooms.ContainsByPredicate([P](const FGroom& G) { return G.C.Get() == P; }))
			{
				continue;
			}
			ILODSyncInterface* L = Cast<ILODSyncInterface>(P);
			if (!L)
			{
				continue;
			}
			FGroom G;
			G.C = P;
			G.Lods = AssetLods(P);
			G.Prev = L->GetForceRenderedLOD();
			GGrooms.Add(G);
			++Added;
		}
		UE_LOG(LogBRWeapon, Verbose, TEXT("W12 SWEEP scope grooms: +%d (%d tracked)"), Added, GGrooms.Num());
	}

	void Update(UWorld* W, const FVector& Eye, const FVector& Fwd, float CapHalfFovDeg, float EyeScreenMultiple)
	{
		const double Now = W->GetTimeSeconds();
		if (!GActive || GWorld.Get() != W)
		{
			GGrooms.Reset();
			Scan(W);
			GActive = true;
			GWorld = W;
			GScanAt = Now;
		}
		else if (Now - GScanAt > 1.0 || Now < GScanAt)
		{
			Scan(W);   // humans spawned while scoped
			GScanAt = Now;
		}
		// the square capture's corner (x1.42) plus a margin of a full field of view: a groom is back on its automatic LOD (strands up
		// close) well before it pans into the lens
		const double Half = FMath::DegreesToRadians(FMath::Min(60.0, CapHalfFovDeg * 2.42 + 0.5));
		int32 NIn = 0, NForced = 0;
		for (FGroom& G : GGrooms)
		{
			UPrimitiveComponent* P = G.C.Get();
			ILODSyncInterface* L = P ? Cast<ILODSyncInterface>(P) : nullptr;
			if (!L)
			{
				continue;
			}
			const int32 Cur = L->GetForceRenderedLOD();
			if (G.Set == -2 ? Cur != G.Prev : Cur != G.Set)
			{
				G.Prev = Cur;   // the face component changed it (strands / cards / hidden by distance): follow it
				G.Set = -2;
			}
			const FBoxSphereBounds& B = P->Bounds;
			const FVector D = B.Origin - Eye;
			const double Dist = D.Size();
			const double Ang = FMath::Atan2(static_cast<double>(B.SphereRadius), FMath::Max(1.0, Dist));
			const bool bIn = Dist < B.SphereRadius + 50.0 || FMath::Acos(FMath::Clamp(FVector::DotProduct(D / Dist, Fwd), -1.0, 1.0)) < Half + Ang;
			int32 Want = G.Prev;
			if (!bIn && G.Prev < 0 && G.Lods)
			{
				// the eye's LOD: finest over the groups (floor: never coarser than what the eye's view picks)
				const float Size = FMath::Clamp(2.f * EyeScreenMultiple * B.SphereRadius / static_cast<float>(FMath::Max(1.0, Dist)), 0.f, 1.f);
				int32 Lod = MAX_int32;
				bool bStrands = false;
				for (int32 g = 0; g < G.Lods->Sizes.Num(); ++g)
				{
					const TArray<float>& S = G.Lods->Sizes[g];
					if (S.Num() == 0)
					{
						continue;
					}
					const int32 Li = FMath::Clamp(FMath::FloorToInt(LodIndex(S, Size)), 0, S.Num() - 1);
					bStrands |= G.Lods->Types[g].IsValidIndex(Li) && G.Lods->Types[g][Li] == 0;
					Lod = FMath::Min(Lod, Li);
				}
				// strands in the eye's view too: leave it automatic (forcing an integer LOD would change the eye's curve count)
				Want = (Lod == MAX_int32 || bStrands) ? -1 : Lod;
			}
			NIn += bIn ? 1 : 0;
			if (Want != (G.Set == -2 ? G.Prev : G.Set))
			{
				L->SetForceRenderedLOD(Want);
				G.Set = Want;
				UE_LOG(LogBRWeapon, Verbose, TEXT("W12 SWEEP scope groom %s.%s: %s scope view -> LOD %d"), P->GetOwner() ? *P->GetOwner()->GetName() : TEXT("-"),
				       *P->GetName(), bIn ? TEXT("in") : TEXT("out of"), Want);
			}
			NForced += (G.Set != -2 && G.Set != G.Prev) ? 1 : 0;
		}
		UE_LOG(LogBRWeapon, VeryVerbose, TEXT("W12 SWEEP scope grooms: %d tracked, %d in view, %d forced"), GGrooms.Num(), NIn, NForced);
	}
}

void ABRWeaponCharacter::UpdateScopeLens(float VFov)
{
	if (!ScopeCapture)
	{
		return;
	}
	const bool bOn = bScopeLens && ScopeRT;
	if (bScopeLensMode != bLensModeWas)
	{
		LensWarm = 2;   // V toggled: the previous frame's FOV would put the lens anywhere for one frame
		bLensModeWas = bScopeLensMode;
	}
	LensWarm = bOn ? FMath::Max(0, LensWarm - 1) : FMath::Max(LensWarm, 1);
	ScopeCapture->bCaptureEveryFrame = bOn;
	const bool bOpt = CVarScopeOpt.GetValueOnGameThread() != 0;
	if ((!bOn || !bOpt || CVarScopeOptHair.GetValueOnGameThread() == 0) && BRScopeOptNS::GActive && IsLocallyControlled())
	{
		BRScopeOptNS::Restore();   // W12 SWEEP: grooms back to the face component's own LOD choice
	}
	if ((!bOpt || CVarScopeOptRes.GetValueOnGameThread() == 0) && ScopeRT && ScopeRT->SizeX != ScopeRTSize)
	{
		ScopeRT->ResizeTarget(ScopeRTSize, ScopeRTSize);   // W12 SWEEP rollback: the old fixed size
	}
	if (!bOn)
	{
		return;
	}
	// RENDER2 scope grade on the level's current PPV (follows the time of day), then the optic's own exposure response
	UBRPostFx::ApplyScopeLook(ScopeCapture);
	{
		FPostProcessSettings& Ps = ScopeCapture->PostProcessSettings;
		Ps.bOverride_AutoExposureSpeedUp = true;
		Ps.AutoExposureSpeedUp = 6.0f;
		Ps.bOverride_AutoExposureSpeedDown = true;
		Ps.AutoExposureSpeedDown = 3.0f;
		Ps.bOverride_Sharpen = true;
		Ps.Sharpen = 0.8f;
	}
	// the capture looks where the eye (and the reticle) looks; its field of view is the scope's true field of view
	ScopeCapture->SetWorldLocationAndRotation(Camera->GetComponentLocation(), Camera->GetComponentRotation());
	ScopeCapture->FOVAngle = GetTrueFovDeg();
	// project the ocular (seen through the first-person FOV / depth scale) to the screen
	APlayerController* PC = Cast<APlayerController>(GetController());
	FVector Oc;
	float R;
	if (!PC || !Viewmodel->GetOcular(Oc, R))
	{
		bScopeLens = false;
		return;
	}
	const FVector Vis = Viewmodel->VisibleFromTrue(Oc);
	const FVector Up = Camera->GetUpVector();
	FVector2D C2, E2;
	if (!PC->ProjectWorldLocationToScreen(Vis, C2, true) || !PC->ProjectWorldLocationToScreen(Viewmodel->VisibleFromTrue(Oc + Up * R), E2, true))
	{
		return;
	}
	LensCenterPx = C2;
	LensRadiusPx = FMath::Max(8.0f, static_cast<float>(FVector2D::Distance(C2, E2)));
	// eye offset from the optical axis (exit-pupil / eyebox shadow), in lens radii, screen axes (x right, y down)
	const FVector Axis = Viewmodel->GetMuzzleDirWorld();
	const FVector D = Camera->GetComponentLocation() - Oc;
	const FVector Perp = D - Axis * FVector::DotProduct(D, Axis);
	constexpr float EyeboxCm = 1.3f;   // round 3: a little more forgiving (recoil blackout reads, but briefly)
	LensEyeOffset = FVector2D(FVector::DotProduct(Perp, Camera->GetRightVector()), -FVector::DotProduct(Perp, Up)) / EyeboxCm;
	if (bOpt)
	{
		if (CVarScopeOptHair.GetValueOnGameThread() != 0 && IsLocallyControlled())
		{
			// the eye's projection: horizontal FOV, aspect kept on X (P[1][1] = P[0][0] * W / H); ComputeBoundsScreenSize's multiple
			float EyeFov = Camera->FieldOfView;
			if (const APlayerController* Pc = Cast<APlayerController>(GetController()))
			{
				if (Pc->PlayerCameraManager)
				{
					EyeFov = Pc->PlayerCameraManager->GetFOVAngle();
				}
			}
			FVector2D Vp(16.0, 9.0);
			if (GEngine && GEngine->GameViewport)
			{
				GEngine->GameViewport->GetViewportSize(Vp);
			}
			const float Aspect = Vp.Y > 1.0 ? static_cast<float>(Vp.X / Vp.Y) : 16.f / 9.f;
			const float Mult = 0.5f / FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(EyeFov, 5.f, 170.f)) * 0.5f) * FMath::Max(1.f, Aspect);
			BRScopeOptNS::Update(GetWorld(), Camera->GetComponentLocation(), Camera->GetForwardVector(), 0.5f * GetTrueFovDeg(), Mult);
		}
		// W12 SWEEP: the capture is drawn into the lens (radius LensRadiusPx; the true FOV spans the lens diameter): a fixed 1024^2
		// rendered up to ~3x the pixels the lens can show at 1600x900. Size it to the lens's on-screen diameter (32 px steps) once the
		// eye is at the ocular (ADS done): grow at once (never upscaled), shrink only when > 12 % too big (a settled lens never
		// resizes again); the lens material's Texel follows ScopeRT->SizeX.
		if (CVarScopeOptRes.GetValueOnGameThread() != 0 && ScopeRT && GetAds() > 0.98f)
		{
			const float Want = 2.f * LensRadiusPx * FMath::Clamp(CVarScopeRtScale.GetValueOnGameThread(), 0.5f, 2.f);
			const int32 Size = FMath::Clamp(FMath::DivideAndRoundUp(FMath::CeilToInt(Want), 32) * 32, 256, ScopeRTSize);
			const int32 Cur = ScopeRT->SizeX;
			if (Size > Cur || Size < Cur * 0.88f)
			{
				ScopeRT->ResizeTarget(Size, Size);
				UE_LOG(LogBRWeapon, Log, TEXT("W12 SWEEP scope capture %d -> %d px (lens %.0f px across)"), Cur, Size, 2.f * LensRadiusPx);
			}
		}
	}
}

void ABRWeaponCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	SimT += Dt;
	MessageAge += Dt;
	if (!IsLocallyControlled())
	{
		return;
	}
	WaitForFloor(Dt);
	GunAge += Dt;
	LastFireAge += Dt;
	if (bAutotest)
	{
		RunAutotest(Dt);
	}
	if (BRWeapon::PollDataOverrides() && Arms && GetGun())
	{
		Arms->ComputeClosure(*GetGun(), Viewmodel);   // W2 BODY: body.json changed (hand anchors / finger presets)
	}
	UpdateMovement(Dt);
	UpdateAim(Dt);
	UpdateCameraFeel(Dt);
	UpdateView(Dt);
	UpdateBody(Dt);
	UpdateDebugCam();
	UpdateViewmodelLight(Dt);
	UpdateDof(Dt);
}

// ─── W2 BODY: full-body shadow caster ───────────────────────────────────────────────────────────────────────────────
void ABRWeaponCharacter::UpdateBody(float Dt)
{
	if (!Viewmodel || !Viewmodel->GetGun())
	{
		return;
	}
	const FTransform CamW = Camera->GetComponentTransform();
	if (!Body)
	{
		// no body: the twins shadow the first-person gun where it is drawn (round-2 behaviour)
		Viewmodel->SetThirdPersonGun(Viewmodel->GetGunRootInCamera() * CamW);
		return;
	}
	const FTransform GunW = Viewmodel->GetGun3PInCamera() * CamW;
	Viewmodel->SetThirdPersonGun(GunW);
	if (!bDebugCamOn)
	{
		const bool bHide = CVarBodyHide.GetValueOnGameThread() != 0;
		if (Body->IsVisible() == bHide)
		{
			Body->SetVisibility(!bHide);
		}
		Viewmodel->SetThirdPersonHidden(bHide);
	}
	FBRHandTarget Rt, Lt;
	Viewmodel->GetHandTargets(Rt, Lt);
	UBRBodyComponent::FInputs In;
	In.Dt = Dt;
	In.Gun = Viewmodel->GetGun();
	In.CameraWorld = CamW;
	In.VelocityWorld = GetVelocity();
	In.bOnFloor = GetCharacterMovement()->IsMovingOnGround() || GetCharacterMovement()->MovementMode == MOVE_None;
	In.bSprint = bSprinting;
	In.bCrouch = bCrouching;
	In.Ads = GetAds();
	In.AimPitchDeg = AimPitch;
	In.bHandR = Rt.bValid;
	In.bHandL = Lt.bValid;
	In.PalmRWorld = Viewmodel->PalmInGunRoot(Rt.PalmCam) * GunW;
	In.PalmLWorld = Viewmodel->PalmInGunRoot(Lt.PalmCam) * GunW;
	Body->UpdateBody(In);
}

void ABRWeaponCharacter::SetDebugCam(const FString& Spec, int32 Mode)
{
	if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("br.body.Cam")))
	{
		V->Set(*Spec, ECVF_SetByCode);
	}
	if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("br.body.Debug")))
	{
		V->Set(Mode, ECVF_SetByCode);
	}
}

void ABRWeaponCharacter::Freeze(bool bOn)
{
	if (AWorldSettings* Ws = GetWorld()->GetWorldSettings())
	{
		Ws->SetTimeDilation(bOn ? 0.0001f : 1.0f);
	}
}

void ABRWeaponCharacter::UpdateDebugCam()
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC || !Viewmodel)
	{
		return;
	}
	const FString Spec = CVarBodyCam.GetValueOnGameThread();
	const int32 Mode = FMath::Clamp(CVarBodyDebug.GetValueOnGameThread(), 1, 3);
	if (CVarBodyMarks.GetValueOnGameThread() != 0)
	{
		DrawDebugSphere(GetWorld(), Camera->GetComponentLocation(), 1.5f, 8, FColor::Red, false, -1.0f, SDPG_Foreground);
		if (Body)
		{
			DrawDebugSphere(GetWorld(), Body->GetEyeWorld(), 1.5f, 8, FColor::Green, false, -1.0f, SDPG_Foreground);
		}
	}
	if (Spec.IsEmpty())
	{
		if (bDebugCamOn)
		{
			bDebugCamOn = false;
			PC->SetViewTarget(this);
			Viewmodel->SetFirstPersonRendering(true);
			Viewmodel->SetThirdPersonHidden(false);
			if (Arms)
			{
				Arms->SetFirstPersonRendering(true);
			}
			if (Body)
			{
				Body->SetVisibility(true);
			}
			if (PC->GetHUD())
			{
				PC->GetHUD()->bShowHUD = true;
			}
		}
		return;
	}
	TArray<FString> Tok;
	Spec.ParseIntoArrayWS(Tok);
	const FString Target = Tok.Num() > 0 ? Tok[0] : TEXT("grip");
	const float Dist = Tok.Num() > 1 ? FCString::Atof(*Tok[1]) : 50.0f;
	const float Yaw = Tok.Num() > 2 ? FCString::Atof(*Tok[2]) : 90.0f;
	const float Pitch = Tok.Num() > 3 ? FCString::Atof(*Tok[3]) : 10.0f;
	const float Fov = Tok.Num() > 4 ? FCString::Atof(*Tok[4]) : 40.0f;
	const FTransform CamW = Camera->GetComponentTransform();
	FBRHandTarget Rt, Lt;
	Viewmodel->GetHandTargets(Rt, Lt);
	FVector P = CamW.GetLocation();
	FRotator Ref = CamW.Rotator();
	if (Target == TEXT("grip")) { P = (Rt.PalmCam * CamW).GetLocation(); }
	else if (Target == TEXT("support")) { P = (Lt.PalmCam * CamW).GetLocation(); }
	else if (Target == TEXT("gun")) { P = ((Rt.PalmCam * CamW).GetLocation() + (Lt.PalmCam * CamW).GetLocation()) * 0.5; }
	else if (Target == TEXT("gun3p")) { P = (Viewmodel->GetGun3PInCamera() * CamW).GetLocation(); Ref = FRotator(0.0, GetActorRotation().Yaw, 0.0); }
	else if (Target == TEXT("body")) { P = GetActorLocation() + FVector(0, 0, 15); Ref = FRotator(0.0, GetActorRotation().Yaw, 0.0); }
	else if (Target == TEXT("feet")) { P = GetActorLocation() - FVector(0, 0, GCapsuleHalf - 5.0); Ref = FRotator(0.0, GetActorRotation().Yaw, 0.0); }
	const FVector Look = Ref.RotateVector(FRotator(-Pitch, Yaw, 0.0f).Vector());
	if (!DebugCam)
	{
		FActorSpawnParameters Sp;
		Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		DebugCam = GetWorld()->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, Sp);
	}
	if (!DebugCam)
	{
		return;
	}
	DebugCam->SetActorLocationAndRotation(P - Look * Dist, Look.Rotation());
	DebugCam->GetCameraComponent()->SetFieldOfView(Fov);
	DebugCam->GetCameraComponent()->SetConstraintAspectRatio(false);
	if (PC->GetViewTarget() != DebugCam)
	{
		PC->SetViewTarget(DebugCam);
	}
	if (!bDebugCamOn)
	{
		bDebugCamOn = true;
		Viewmodel->SetFirstPersonRendering(false);
		if (Arms)
		{
			Arms->SetFirstPersonRendering(false);
		}
	}
	if (PC->GetHUD())
	{
		PC->GetHUD()->bShowHUD = false;
	}
	// what the debug view shows (applied after UpdateView, which re-sets the gameplay visibility every frame)
	Viewmodel->SetGunHidden(Mode == 2);
	if (Arms)
	{
		Arms->SetVisibility(Mode != 2 && bShowArms);
	}
	Viewmodel->SetThirdPersonHidden(Mode == 1);
	if (Body)
	{
		Body->SetVisibility(Mode != 1);
	}
}

void ABRWeaponCharacter::AimAtWorld(const FVector& TargetCm)
{
	const FRotator R = (TargetCm - Camera->GetComponentLocation()).Rotation();
	AimYaw = R.Yaw;
	AimPitch = R.Pitch;
	bAimInit = true;
	if (AController* C = GetController())
	{
		C->SetControlRotation(FRotator(AimPitch, AimYaw, 0.0f));
	}
}

void ABRWeaponCharacter::TestView(const FVector& EyeCm, const FVector& TargetCm)
{
	bWaitFloor = false;
	UCharacterMovementComponent* Cm = GetCharacterMovement();
	Cm->SetMovementMode(MOVE_Flying);
	Cm->Velocity = FVector::ZeroVector;
	const FVector EyeOffset = Camera ? Camera->GetComponentLocation() - GetActorLocation() : FVector(0.0, 0.0, EyeHeightCm - GCapsuleHalf);
	SetActorLocation(EyeCm - EyeOffset, false, nullptr, ETeleportType::TeleportPhysics);
	AimAtWorld(TargetCm);
	UE_LOG(LogBRWeapon, Display, TEXT("BRTEST view eye %s -> %s"), *EyeCm.ToString(), *TargetCm.ToString());
}

void ABRWeaponCharacter::Shot(const FString& Name)
{
	const FString Dir = FString(TEXT("C:/Users/confido_employee/ue_shots/weapons/"));
	FScreenshotRequest::RequestScreenshot(Dir + TEXT("game_") + Name + TEXT(".png"), true, false);
	UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO screenshot %s | gun %s ads %.2f scope %d vfov %.2f | last card: %s"), *Name, *GetGunId().ToString(),
	       GetAds(), bScopeView ? 1 : 0, CurrentVFov, GetShots() ? *GetShots()->GetLastCard().ToString() : TEXT("-"));
}

void ABRWeaponCharacter::Shot2(const FString& Name)
{
	const FString Dir = FString(TEXT("C:/Users/confido_employee/ue_shots/weapons2/"));
	FScreenshotRequest::RequestScreenshot(Dir + TEXT("g2_") + Name + TEXT(".png"), true, false);
	UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>();
	UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO2 screenshot %s | gun %s ads %.2f reload %.2f | particles %d brass %d | last card: %s"), *Name, *GetGunId().ToString(),
	       GetAds(), Viewmodel ? Viewmodel->GetReloadTime() : -1.0f, Fx ? Fx->GetParticleCount() : -1, Fx ? Fx->GetBrassCount() : -1,
	       GetShots() ? *GetShots()->GetLastCard().ToString() : TEXT("-"));
}

void ABRWeaponCharacter::RunAutotest2(float Dt)
{
	// round-2 scripted session: bolt work, reload choreography, muzzle FX, brass, impacts (stills -> ue_shots/weapons2)
	if (AutoT == 0.0f)
	{
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			PC->ConsoleCommand(TEXT("r.MotionBlurQuality 0"));
		}
	}
	AutoT += Dt;
	struct FStep { float T; int32 Id; };
	static const FStep Steps[] = {
		{3.0f, 0}, {3.6f, 1}, {3.62f, 2}, {3.9f, 3}, {4.05f, 4}, {4.3f, 5},                 // m700 hip fire, flash, bolt
		{5.2f, 6}, {5.65f, 7}, {6.25f, 8}, {6.55f, 9}, {7.2f, 10}, {7.6f, 11},              // m700 reload stages
		{9.2f, 12}, {9.5f, 13}, {9.52f, 14}, {9.75f, 15}, {9.9f, 16}, {10.3f, 17},          // ar15 ADS fire, brass
		{11.0f, 18}, {11.5f, 19}, {12.3f, 20}, {12.9f, 21},                                // ar15 reload
		{14.0f, 22}, {14.4f, 23}, {14.42f, 24}, {15.0f, 25}, {15.4f, 26}, {16.6f, 27},      // p17 fire + reload (rack)
		{18.0f, 28}, {18.6f, 29}, {18.62f, 30}, {18.9f, 31}, {19.8f, 32}, {20.4f, 33}, {22.3f, 34},   // m82 brake blast + reload
		{24.5f, 35}, {24.8f, 36}, {25.3f, 37}, {26.0f, 38}, {26.6f, 45},                 // impacts + brass on the bench
		{27.0f, 40}, {28.6f, 41}, {29.0f, 42}, {29.75f, 43}, {30.6f, 44}, {31.2f, 46}, {31.9f, 39}};   // m700 through the lens
	const FVector Steel7(700.0, -298.46, 135.0), Steel200(20000.0, 1160.11, 102.5), Steel300(30000.0, 2794.15, 112.55), Steel1000(100000.0, 8407.31, 155.0);
	while (AutoStep < UE_ARRAY_COUNT(Steps) && AutoT >= Steps[AutoStep].T)
	{
		switch (Steps[AutoStep].Id)
		{
		case 0: SelectGun("m700"); AimAtWorld(Steel300); bAdsHeld = false; break;
		case 1: AimAtWorld(Steel300); Fire(); Shot2(TEXT("01_m700_flash")); break;
		case 2: break;
		case 3: Shot2(TEXT("02_m700_bolt_lift")); break;
		case 4: Shot2(TEXT("03_m700_bolt_back")); break;
		case 5: Shot2(TEXT("04_m700_bolt_forward")); break;
		case 6: State().Rounds = 1; Reload(); break;
		case 7: Shot2(TEXT("05_m700_reload_magout")); break;
		case 8: Shot2(TEXT("06_m700_reload_newmag")); break;
		case 9: Shot2(TEXT("07_m700_reload_insert")); break;
		case 10: Shot2(TEXT("08_m700_reload_bolt")); break;
		case 11: Shot2(TEXT("09_m700_reload_boltdown")); break;
		case 12: SelectGun("ar15"); AimAtWorld(Steel200); bAdsHeld = true; break;
		case 13: AimAtWorld(Steel200); Fire(); Shot2(TEXT("10_ar15_ads_flash")); break;
		case 14: break;
		case 15: Shot2(TEXT("11_ar15_brass")); bAdsHeld = false; break;
		case 16: AimAtWorld(Steel200); Fire(); break;
		case 17: Shot2(TEXT("12_ar15_hip_after")); break;
		case 18: State().Rounds = 3; Reload(); break;
		case 19: Shot2(TEXT("13_ar15_reload_magout")); break;
		case 20: Shot2(TEXT("14_ar15_reload_insert")); break;
		case 21: Shot2(TEXT("15_ar15_reload_charge")); break;
		case 22: SelectGun("p17"); AimAtWorld(Steel7); break;
		case 23: AimAtWorld(Steel7); Fire(); Shot2(TEXT("16_p17_flash")); break;
		case 24: break;
		case 25: State().Rounds = 2; Reload(); break;
		case 26: Shot2(TEXT("17_p17_reload_magout")); break;
		case 27: Shot2(TEXT("18_p17_reload_rack")); break;
		case 28: SelectGun("m82"); AimAtWorld(Steel1000); break;
		case 29: AimAtWorld(Steel1000); Fire(); Shot2(TEXT("19_m82_flash")); break;
		case 30: break;
		case 31: Shot2(TEXT("20_m82_blast_smoke")); break;
		case 32: State().Rounds = 2; Reload(); break;
		case 33: Shot2(TEXT("21_m82_reload_magout")); break;
		case 34: Shot2(TEXT("22_m82_reload_charge")); break;
		case 35: SelectGun("ar15"); AimAtWorld(Camera->GetComponentLocation() + FVector(1500.0, -300.0, -150.0)); break;
		case 36: AimAtWorld(Camera->GetComponentLocation() + FVector(1500.0, -300.0, -150.0)); Fire(); break;
		case 37: Shot2(TEXT("23_dirt_impact")); break;
		case 38: AimAtWorld(Camera->GetComponentLocation() + FVector(120.0, 60.0, -120.0)); break;
		case 45: Shot2(TEXT("24_brass_on_bench")); break;
		case 40:
		{
			SelectGun("m700");
			bAdsHeld = true;
			FBallisticEnvironment E = GetShots()->Env;
			E.bWind = false;
			TArray<FBallisticDopeRow> Rows;
			const double Rg = (Steel300 - Camera->GetComponentLocation()).Size2D() / 100.0;
			if (GetGameInstance()->GetSubsystem<UBallisticsSubsystem>()->GunDopeTable("m700", E, {Rg}, Rows) && Rows.Num() > 0)
			{
				State().ElevMrad = FMath::RoundToFloat(static_cast<float>(Rows[0].DropMRAD) * 10.0f) / 10.0f;
			}
			GetShots()->Env.bWind = false;
			State().Mag = 14.0f;
			AimAtWorld(Steel300);
			break;
		}
		case 41: AimAtWorld(Steel300); Shot2(TEXT("25_m700_scope_lens")); break;
		case 42: AimAtWorld(Steel300); Fire(); Shot2(TEXT("26_m700_scope_fire")); break;
		case 43: Shot2(TEXT("27_m700_scope_bolt")); break;
		case 44: Shot2(TEXT("28_m700_scope_impact")); break;
		case 46: bReticleIllum = true; State().Mag = 5.0f; Shot2(TEXT("29_m700_scope_5x_illum")); break;
		case 39: Shot2(TEXT("30_end")); UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO done")); FGenericPlatformMisc::RequestExit(false); break;
		default: break;
		}
		++AutoStep;
	}
}

void ABRWeaponCharacter::RunAutotest(float Dt)
{
	if (bAutotest3)
	{
		RunAutotest3(Dt);
		return;
	}
	if (bAutotest2)
	{
		RunAutotest2(Dt);
		return;
	}
	if (AutoT == 0.0f)
	{
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			PC->ConsoleCommand(TEXT("r.MotionBlurQuality 0"));   // stills after snap aims
		}
	}
	AutoT += Dt;
	// steps fire once each when their time is reached
	struct FStep { float T; int32 Id; };
	static const FStep Steps[] = {{3.0f, 0}, {3.5f, 1}, {4.3f, 2}, {4.33f, 3}, {5.0f, 4}, {6.5f, 5}, {7.3f, 6}, {8.2f, 7}, {9.2f, 8},
	                              {10.2f, 9}, {10.9f, 10}, {11.6f, 11}, {12.6f, 12}, {13.2f, 13}, {14.5f, 14}, {15.5f, 15}};
	const FVector Steel7(700.0, -298.46, 135.0), Steel300(30000.0, 2794.15, 112.55), Paper25(2500.0, -368.22, 140.0);
	while (AutoStep < UE_ARRAY_COUNT(Steps) && AutoT >= Steps[AutoStep].T)
	{
		switch (Steps[AutoStep].Id)
		{
		case 0: SelectGun("p17"); AimAtWorld(Steel7); Shot(TEXT("01_p17_hip")); break;
		case 1: bAdsHeld = true; break;
		case 2: AimAtWorld(Steel7); Shot(TEXT("02_p17_ads")); Fire(); break;
		case 3: Shot(TEXT("03_p17_fire")); break;
		case 4: AimAtWorld(Paper25); Fire(); break;
		case 5: Shot(TEXT("04_p17_after")); bAdsHeld = false; SelectGun("m700"); break;
		case 6: AimAtWorld(Steel300); Shot(TEXT("05_m700_hip")); bAdsHeld = true; break;
		case 7:
		{
			// dial the solver's dope for the range, as a shooter would
			FBallisticEnvironment E = GetShots()->Env;
			E.bWind = false;
			TArray<FBallisticDopeRow> Rows;
			const double R = (Steel300 - Camera->GetComponentLocation()).Size2D() / 100.0;
			if (GetGameInstance()->GetSubsystem<UBallisticsSubsystem>()->GunDopeTable("m700", E, {R}, Rows) && Rows.Num() > 0)
			{
				State().ElevMrad = FMath::RoundToFloat(static_cast<float>(Rows[0].DropMRAD) * 10.0f) / 10.0f;
			}
			GetShots()->Env.bWind = false;
			State().Mag = 18.0f;
			AimAtWorld(Steel300);
			Shot(TEXT("06_m700_scope"));
			break;
		}
		case 8: AimAtWorld(Steel300); Fire(); break;
		case 9: Shot(TEXT("07_m700_impact")); break;
		case 10: Shot(TEXT("08_m700_bolt")); bAdsHeld = false; break;
		case 11: SelectGun("ar15"); AimAtWorld(FVector(20000.0, 1160.11, 102.5)); Shot(TEXT("09_ar15_hip")); break;
		case 12: SelectGun("m82"); AimAtWorld(FVector(100000.0, 8407.31, 155.0)); Shot(TEXT("10_m82_hip")); Fire(); break;
		case 13: Reload(); break;
		case 14: Shot(TEXT("11_m82_reload")); break;
		case 15: UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO done")); FGenericPlatformMisc::RequestExit(false); break;
		default: break;
		}
		++AutoStep;
	}
}

// ─── round 3: camera feel ───────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponCharacter::UpdateCameraFeel(float Dt)
{
	const float K = bCameraFeel ? FMath::Max(0.0f, CVarFeel.GetValueOnGameThread()) : 0.0f;
	const float Ads = GetAds();
	const UCharacterMovementComponent* Cm = GetCharacterMovement();
	const bool bGround = Cm->IsMovingOnGround();
	const float Hs = GetVelocity().Size2D();
	const float Tt = SimT;
	// stride amplitude: 1 at a walk (1.5 m/s), ~2.3 at a sprint
	BobAmp = FMath::FInterpTo(BobAmp, bGround ? FMath::Clamp(Hs / 150.0f, 0.0f, 2.3f) : 0.0f, Dt, 6.0f);
	SprintE = FMath::FInterpTo(SprintE, bSprinting ? 1.0f : 0.0f, Dt, 5.0f);
	const float A = BobAmp * K * (1.0f - 0.85f * Ads);
	const float S = FMath::Sin(BobPhase), As = FMath::Abs(S);
	const float Dip = FMath::Pow(1.0f - As, 6.0f);   // heel strike
	FVector P = FVector::ZeroVector;
	FRotator R = FRotator::ZeroRotator;
	// head highest mid-stride, lowest at the heel strike; sways over the stance leg once per gait cycle (2 steps)
	P.Z += A * ((1.1f * As - 0.7f) - 0.45f * Dip) * (1.0f + 0.4f * SprintE);
	P.Y += A * 0.5f * S;
	R.Roll += A * 0.38f * S * (1.0f + 0.6f * SprintE);
	R.Pitch += -A * (0.3f * Dip - 0.1f * As);
	R.Yaw += A * 0.15f * S;
	R.Pitch += -1.3f * SprintE * K;   // leaning into the run
	// landing dip: a damped spring kicked by the fall speed
	if (!bGround)
	{
		FallVz = FMath::Min(FallVz, static_cast<float>(GetVelocity().Z));
	}
	else
	{
		if (!bWasOnFloor && !bWaitFloor)
		{
			const float Vz = FMath::Clamp(-FallVz / 100.0f, 0.0f, 9.0f);   // m/s
			LandV -= Vz * 12.0f * K;
			if (Vz > 1.5f)
			{
				BRWeapon::PlayFoley(this, TEXT("step_dirt"), NAME_None, FMath::Clamp(Vz / 5.0f, 0.3f, 1.0f));
				BRWeapon::PlayFoley(this, TEXT("gear_rattle"), NAME_None, FMath::Clamp(Vz / 8.0f, 0.15f, 0.5f));
			}
		}
		FallVz = 0.0f;
	}
	bWasOnFloor = bGround;
	const int32 N = FMath::Max(1, FMath::CeilToInt(Dt * 240.0f));
	const float H = Dt / N;
	for (int32 I = 0; I < N; ++I)
	{
		LandV += (-140.0f * LandZ - 2.0f * 0.5f * 11.8f * LandV) * H;
		LandZ += LandV * H;
	}
	P.Z += LandZ;
	R.Pitch += LandZ * 0.45f;
	// handheld: slow drift of the head at the hip (the aim sway itself lives on the aim), idle breathing
	const float Hh = K * (1.0f - Ads) * (IsRested() ? 0.4f : 1.0f);
	R.Pitch += 0.05f * Hh * (FMath::Sin(Tt * 0.71f) + 0.6f * FMath::Sin(Tt * 1.93f + 1.0f));
	R.Yaw += 0.05f * Hh * (FMath::Sin(Tt * 0.53f + 2.0f) + 0.5f * FMath::Sin(Tt * 1.37f));
	P.Z += 0.18f * Hh * FMath::Sin(Tt * 2.0f * PI / 4.2f);
	P.Y += 0.08f * Hh * FMath::Sin(Tt * 0.37f + 0.5f);
	FeelPos = P;
	FeelRot = R;
	// breath hold: the view tightens a little (tunnel), out of breath: a heartbeat pulse; sprint: a slightly wider view
	HoldE = FMath::FInterpTo(HoldE, bHoldingBreath ? 1.0f : 0.0f, Dt, bHoldingBreath ? 3.0f : 2.5f);
	float Fm = 1.0f - 0.045f * HoldE * Ads + 0.04f * SprintE * K;
	if (BreathRecover > 0.0f)
	{
		const float Beat = FMath::Pow(FMath::Max(0.0f, FMath::Sin(Tt * 2.0f * PI * 1.6f)), 8.0f);
		Fm *= 1.0f + 0.006f * Beat * Ads;
	}
	FeelFovMul = Fm;
	// hip crosshair spread: movement, airborne, just fired
	const float Fire = LastFireAge < 0.35f ? 1.0f - LastFireAge / 0.35f : 0.0f;
	const float Target = FMath::Clamp(Hs / 340.0f + (bGround ? 0.0f : 0.6f) + Fire * 0.8f, 0.0f, 1.0f);
	HipSpread = FMath::FInterpTo(HipSpread, Target, Dt, Target > HipSpread ? 14.0f : 4.0f);
}

// ─── round 3: viewmodel light rig ───────────────────────────────────────────────────────────────────────────────────
bool ABRWeaponCharacter::GetSun(FVector& OutDir, FLinearColor& OutColorLux, float& OutVisible) const
{
	OutDir = SunDirC;
	OutColorLux = SunColC;
	OutVisible = SunVis;
	return SunActor.IsValid();
}

void ABRWeaponCharacter::UpdateViewmodelLight(float Dt)
{
	UWorld* W = GetWorld();
	if (!W || !Camera)
	{
		return;
	}
	SunFind -= Dt;
	if (!SunActor.IsValid() && SunFind <= 0.0f)
	{
		SunFind = 2.0f;
		float Best = -1.0f;
		for (TActorIterator<ADirectionalLight> It(W); It; ++It)
		{
			const UDirectionalLightComponent* Dl = Cast<UDirectionalLightComponent>(It->GetLightComponent());
			if (!Dl || !Dl->IsVisible())
			{
				continue;
			}
			const float Score = Dl->Intensity * (Dl->IsUsedAsAtmosphereSunLight() ? 10.0f : 1.0f);
			if (Score > Best)
			{
				Best = Score;
				SunActor = *It;
			}
		}
	}
	FVector SunDir = FVector(0.0, 0.0, 1.0);
	FLinearColor SunTint = FLinearColor::Black;
	float Lux = 0.0f;
	if (const ADirectionalLight* Sa = SunActor.Get())
	{
		if (const ULightComponent* Lc = Sa->GetLightComponent())
		{
			SunDir = -Lc->GetDirection();
			Lux = Lc->IsVisible() ? Lc->Intensity : 0.0f;
			SunTint = Lc->GetLightColor();
			if (Lc->bUseTemperature)
			{
				SunTint *= FLinearColor::MakeFromColorTemperature(Lc->Temperature);
			}
		}
	}
	const float SinE = static_cast<float>(SunDir.Z);
	// atmosphere: the low sun reddens and fades; the sky dims after sunset
	const float Above = FMath::SmoothStep(-0.03f, 0.06f, SinE);
	SunTint *= FMath::Lerp(FLinearColor(1.0f, 0.62f, 0.36f), FLinearColor::White, FMath::SmoothStep(0.0f, 0.4f, SinE));
	const float Ls = FMath::Max(1e-3f, SunTint.GetLuminance());
	const FLinearColor SunN = SunTint / Ls;
	const float DayK = 0.12f + 0.88f * FMath::SmoothStep(-0.12f, 0.12f, SinE);
	const float SkyLux = FMath::Max(2.0f, Lux * (0.1f + 0.05f * FMath::Max(0.0f, SinE)) * DayK);
	const FLinearColor SkyN = FMath::Lerp(FLinearColor(0.95f, 0.86f, 0.9f), FLinearColor(0.62f, 0.75f, 1.12f), FMath::SmoothStep(0.0f, 0.5f, SinE));
	SunDirC = SunDir;
	SunColC = SunN * Lux * Above;

	// shade at the gun: sun visibility + sky openness (roof), traced a few times a second
	SunTraceT -= Dt;
	const FVector Eye = Camera->GetComponentLocation();
	const FVector GunP = Eye + Camera->GetForwardVector() * 35.0f - Camera->GetUpVector() * 12.0f;
	if (SunTraceT <= 0.0f)
	{
		SunTraceT = 0.1f;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRVmShade), true, this);
		FHitResult Hit;
		SunVisTarget = (SinE > -0.02f && !W->LineTraceSingleByChannel(Hit, GunP, GunP + SunDir * 60000.0, ECC_Visibility, Q)) ? 1.0f : 0.0f;
		int32 Open = 0;
		const FVector Dirs[5] = {FVector(0, 0, 1), FVector(0.5, 0, 0.87), FVector(-0.5, 0, 0.87), FVector(0, 0.5, 0.87), FVector(0, -0.5, 0.87)};
		for (const FVector& D : Dirs)
		{
			Open += W->LineTraceSingleByChannel(Hit, Eye, Eye + D * 4000.0, ECC_Visibility, Q) ? 0 : 1;
		}
		SkyOpenTarget = Open / 5.0f;
	}
	SunVis = FMath::FInterpTo(SunVis, SunVisTarget, Dt, 4.0f);
	SkyOpen = FMath::FInterpTo(SkyOpen, SkyOpenTarget, Dt, 3.0f);
	const float Shade = FMath::Clamp(1.0f - 0.55f * SunVis * Above - 0.45f * SkyOpen, 0.0f, 1.0f);   // 1 = deep shade (under the roof)

	// fill: soft, from the eye's upper left (a little sky, a little warm ground bounce); rim: from in front of the gun on the
	// sun side, so the silhouette reads against the bright range in a backlit shot
	const FVector Lcam = Camera->GetComponentTransform().InverseTransformVectorNoScale(SunDir);
	const float Side = Lcam.Y >= 0.0 ? 1.0f : -1.0f;
	const float AdsDim = 1.0f - (HasOptic() ? 0.75f : 0.35f) * GetAds();   // at ADS the eyepiece / rear sight sits right in front of the fill
	const float FillE = CVarVmFill.GetValueOnGameThread() * SkyLux * FMath::Lerp(0.12f, 0.45f, Shade) * AdsDim;
	const float RimE = CVarVmRim.GetValueOnGameThread() * SkyLux * FMath::Lerp(0.15f, 0.7f, Shade);
	if (VmFill)
	{
		VmFill->SetLightColor(FMath::Lerp(SkyN, FLinearColor(1.0f, 0.88f, 0.74f), 0.35f));
		VmFill->SetIntensity(FillE * 0.36f);   // E * d^2, d ~ 0.6 m to the visible gun
	}
	if (VmRim)
	{
		VmRim->SetRelativeLocation(FVector(110.0f, 45.0f * Side, 38.0f));
		VmRim->SetLightColor(FMath::Lerp(SkyN, SunN, 0.6f * Above));
		VmRim->SetIntensity(RimE * 1.0f);       // d ~ 1 m
	}
	if (VmMpc)
	{
		UKismetMaterialLibrary::SetScalarParameterValue(W, VmMpc, TEXT("Ambient"), CVarVmAmbient.GetValueOnGameThread() * FMath::Lerp(0.18f, 0.42f, Shade) * DayK);
		UKismetMaterialLibrary::SetScalarParameterValue(W, VmMpc, TEXT("Env"), CVarVmEnv.GetValueOnGameThread() * FMath::Lerp(0.25f, 0.55f, Shade) * DayK);
		UKismetMaterialLibrary::SetVectorParameterValue(W, VmMpc, TEXT("SkyColor"), SkyN);
		UKismetMaterialLibrary::SetVectorParameterValue(W, VmMpc, TEXT("SunColor"), SunN * (SunVis * Above));
		UKismetMaterialLibrary::SetVectorParameterValue(W, VmMpc, TEXT("SunDir"), FLinearColor(SunDir.X, SunDir.Y, SunDir.Z, 0.0f));
	}
}

// ─── round 3: ADS depth of field ────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponCharacter::UpdateDof(float Dt)
{
	if (!Camera)
	{
		return;
	}
	FPostProcessSettings& P = Camera->PostProcessSettings;
	Camera->PostProcessBlendWeight = 1.0f;
	const float Ads = GetAds();
	// focus where the eye looks (smoothed in log distance: a quick focus pull, no snapping on a passing post)
	{
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFocus), true, this);
		const FVector From = Camera->GetComponentLocation();
		float Target = 300000.0f;
		if (GetWorld()->LineTraceSingleByChannel(Hit, From + Camera->GetForwardVector() * 30.0f, From + Camera->GetForwardVector() * 300000.0f, ECC_Visibility, Q))
		{
			Target = FMath::Max(100.0f, Hit.Distance + 30.0f);
		}
		const float A = FMath::Loge(FMath::Max(FocusCm, 50.0f)), B = FMath::Loge(Target);
		FocusCm = FMath::Exp(FMath::Lerp(A, B, 1.0f - FMath::Exp(-Dt * 6.0f)));
	}
	const float Wt = bAdsDof && !bScopeView ? FMath::SmoothStep(0.2f, 0.9f, Ads) * FMath::Max(0.0f, CVarDofScale.GetValueOnGameThread()) : 0.0f;
	// RENDER2's physical ADS DOF helper (UBRPostFx): iron sights soften the gun a little, a scope body more
	if (Wt > 0.01f)
	{
		UBRPostFx::SetADSFocus(Camera, FocusCm, FMath::Clamp(Wt * (HasOptic() ? 0.9f : 0.45f), 0.0f, 1.0f));
	}
	else
	{
		UBRPostFx::ClearADSFocus(Camera);
	}
	// breath hold: a slightly darker frame edge
	const float Vg = HoldE * Ads;
	P.bOverride_VignetteIntensity = Vg > 0.01f;
	P.VignetteIntensity = BaseVignette + 0.45f * Vg;
}

// ─── round 3: scripted offscreen session (-BRWeaponAutotest3) ──────────────────────────────────────────────────────
void ABRWeaponCharacter::SetSunForTest(float PitchDeg, float YawDeg)
{
	if (!SunActor.IsValid())
	{
		SunFind = 0.0f;
		UpdateViewmodelLight(0.0f);
	}
	if (ADirectionalLight* Sa = SunActor.Get())
	{
		if (USceneComponent* Rc = Sa->GetRootComponent())
		{
			Rc->SetMobility(EComponentMobility::Movable);
		}
		Sa->SetActorRotation(FRotator(PitchDeg, YawDeg, 0.0f));
		UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO3 sun -> pitch %.1f yaw %.1f"), PitchDeg, YawDeg);
	}
}

void ABRWeaponCharacter::Shot3(const FString& Name)
{
	FString Dir = FString(TEXT("C:/Users/confido_employee/ue_shots/weapons3/"));
	FString Prefix = TEXT("g3_");
	FString OutDir;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRAuto3Out="), OutDir))   // round 4: e.g. -BRAuto3Out=C:/.../hc_viewmodel/g_tag_
	{
		Dir = FPaths::GetPath(OutDir) + TEXT("/");
		Prefix = FPaths::GetCleanFilename(OutDir);
	}
	FScreenshotRequest::RequestScreenshot(Dir + Prefix + Name + TEXT(".png"), true, false);
	UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO3 screenshot %s | gun %s ads %.2f vfov %.1f | sunvis %.2f skyopen %.2f fill %.0f cd rim %.0f cd | focus %.1f m | feel pos %s rot %s | card: %s"),
	       *Name, *GetGunId().ToString(), GetAds(), CurrentVFov, SunVis, SkyOpen, VmFill ? VmFill->Intensity : -1.0f, VmRim ? VmRim->Intensity : -1.0f,
	       FocusCm / 100.0f, *FeelPos.ToString(), *FeelRot.ToString(), GetShots() ? *GetShots()->GetLastCard().ToString() : TEXT("-"));
}

void ABRWeaponCharacter::PollTuneJob()
{
	const FString Dir = TEXT("C:/Users/confido_employee/ue_shots/w2_body/tune/");
	const FString CmdFile = Dir + TEXT("cmd.txt");
	const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*CmdFile);
	if (Stamp == FDateTime::MinValue() || Stamp == TuneStamp)
	{
		return;
	}
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *CmdFile) || Text.IsEmpty())
	{
		return;   // being written (sharing violation / truncated): retry next tick
	}
	TuneStamp = Stamp;
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines);
	BRWeapon::PollDataOverrides();
	float T = AutoT + 0.1f;
	FString Tag = TEXT("t");
	auto At = [this](float Tm, TFunction<void()> Fn) { Auto3.Add(TPair<float, TFunction<void()>>(Tm, MoveTemp(Fn))); };
	At(T, [this]() { Freeze(false); SetDebugCam(TEXT(""), 1); });
	T += 0.1f;
	for (const FString& Raw : Lines)
	{
		FString L = Raw.TrimStartAndEnd();
		FString Key, Rest;
		if (!L.Split(TEXT(" "), &Key, &Rest))
		{
			Key = L;
		}
		Rest.TrimStartAndEndInline();
		if (Key == TEXT("tag")) { Tag = Rest; }
		else if (Key == TEXT("quit")) { At(T, []() { FGenericPlatformMisc::RequestExit(false); }); }
		else if (Key == TEXT("gun"))
		{
			const FName Id(*Rest);
			At(T, [this, Id]() { if (GetGunId() == Id) { SelectGun(Id == FName("p17") ? FName("ar15") : FName("p17")); } SelectGun(Id); State().Rounds = GetMagCapacity(); });
			T += 1.2f;
		}
		else if (Key == TEXT("ads")) { const bool b = Rest == TEXT("1"); At(T, [this, b]() { bAdsHeld = b; }); T += 1.0f; }
		else if (Key == TEXT("cmd")) { At(T, [this, Rest]() { if (APlayerController* PC = Cast<APlayerController>(GetController())) { PC->ConsoleCommand(Rest); } }); T += 0.2f; }
		else if (Key == TEXT("closure")) { At(T, [this]() { if (Arms && GetGun()) { Arms->ComputeClosure(*GetGun(), Viewmodel); } }); T += 0.2f; }
		else if (Key == TEXT("aim"))
		{
			TArray<FString> V;
			Rest.ParseIntoArrayWS(V);
			if (V.Num() >= 3)
			{
				const FVector P(FCString::Atof(*V[0]), FCString::Atof(*V[1]), FCString::Atof(*V[2]));
				At(T, [this, P]() { AimAtWorld(P); });
				T += 0.5f;
			}
		}
		else if (Key == TEXT("reload")) { const float S = FCString::Atof(*Rest); At(T, [this]() { State().Rounds = 1; Reload(); }); T += S; }
		else if (Key == TEXT("bolt")) { const float S = FCString::Atof(*Rest); At(T, [this]() { Fire(); }); T += S; }
		else if (Key == TEXT("wait")) { T += FCString::Atof(*Rest); }
		else if (Key == TEXT("freeze")) { const bool b = Rest == TEXT("1"); At(T, [this, b]() { Freeze(b); }); T += 0.15f; }
		else if (Key == TEXT("view"))
		{
			// view <name> <mode> <spec...>   (spec "" = player view)
			FString Name, R2, ModeS, Spec;
			Rest.Split(TEXT(" "), &Name, &R2);
			if (!R2.Split(TEXT(" "), &ModeS, &Spec))
			{
				ModeS = R2;
			}
			const int32 Mode = FMath::Max(1, FCString::Atoi(*ModeS));
			const FString ShotName = Tag + TEXT("_") + Name;   // run with -BRAuto3Out=C:/Users/confido_employee/ue_shots/w2_body/tune/
			At(T, [this, Spec, Mode]() { SetDebugCam(Spec, Mode); });
			At(T + 0.9f, [this, ShotName]() { Shot3(ShotName); });
			T += 1.1f;
		}
	}
	const FString DoneTag = Tag;
	At(T + 0.3f, [this, Dir, DoneTag]() { Freeze(false); SetDebugCam(TEXT(""), 1); FFileHelper::SaveStringToFile(FString::Printf(TEXT("done %s %.1f\n"), *DoneTag, AutoT), *(Dir + TEXT("done.txt"))); });
	UE_LOG(LogBRWeapon, Display, TEXT("BRTUNE job %s: %d lines"), *Tag, Lines.Num());
}

void ABRWeaponCharacter::RunAutotest3(float Dt)
{
	const FVector Steel7(700.0, -298.46, 135.0), Steel200(20000.0, 1160.11, 102.5), Steel300(30000.0, 2794.15, 112.55), Steel1000(100000.0, 8407.31, 155.0);
	if (Auto3.Num() == 0)
	{
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			PC->ConsoleCommand(TEXT("r.MotionBlurQuality 0"));
			PC->ConsoleCommand(TEXT("DisableAllScreenMessages"));
		}
		// extra console commands for a session: -BRAuto3Cmd="br.vm.Fill 2|br.vm.Ambient 0.5"
		FString Extra;
		if (FParse::Value(FCommandLine::Get(), TEXT("BRAuto3Cmd="), Extra, false))
		{
			TArray<FString> Cmds;
			Extra.ParseIntoArray(Cmds, TEXT("|"));
			for (const FString& C : Cmds)
			{
				if (APlayerController* PC = Cast<APlayerController>(GetController()))
				{
					PC->ConsoleCommand(C);
				}
			}
		}
		auto Dial = [this](FName Gun, const FVector& Tgt)
		{
			FBallisticEnvironment E = GetShots()->Env;
			E.bWind = false;
			TArray<FBallisticDopeRow> Rows;
			const double Rg = (Tgt - Camera->GetComponentLocation()).Size2D() / 100.0;
			if (GetGameInstance()->GetSubsystem<UBallisticsSubsystem>()->GunDopeTable(Gun, E, {Rg}, Rows) && Rows.Num() > 0)
			{
				State().ElevMrad = FMath::RoundToFloat(static_cast<float>(Rows[0].DropMRAD) * 10.0f) / 10.0f;
			}
			GetShots()->Env.bWind = false;
		};
		auto At = [this](float T, TFunction<void()> Fn) { Auto3.Add(TPair<float, TFunction<void()>>(T, MoveTemp(Fn))); };
		auto Cmd = [this](const TCHAR* C) { if (APlayerController* PC = Cast<APlayerController>(GetController())) { PC->ConsoleCommand(C); } };
		FString Suite = TEXT("full");
		FParse::Value(FCommandLine::Get(), TEXT("BRAuto3Suite="), Suite);
		const FVector Open = BenchSpot + FVector(900.0, 700.0, 60.0);
		// NOTE: a screenshot shows the frame rendered at the end of the tick that requested it -> never change state in the
		// same step as a shot (S = screenshot step, At = action step).
		auto S = [this, At](float T, const TCHAR* Name) { const FString N(Name); At(T, [this, N]() { Shot3(N); }); };
		auto Aim = [this](const FVector& P) { AimAtWorld(P); };
		if (Suite == TEXT("vm"))
		{
			// round 4 (HC-VIEWMODEL): viewmodel look + animation integrity set (dawn = darkest, practical lamps on; golden)
			const FVector Back = BenchSpot + FVector(-1500.0, 400.0, -120.0), BackR = BenchSpot + FVector(-1200.0, -900.0, -100.0);
			At(4.0f, [=, this]() { Cmd(TEXT("br.tod 6.9 now")); SelectGun("ar15"); Aim(Steel200); bAdsHeld = false; });
			S(5.4f, TEXT("v01_ar15_dawn_down"));
			At(5.6f, [=, this]() { Aim(Back); });
			S(6.6f, TEXT("v02_ar15_dawn_back"));
			At(6.8f, [=, this]() { Aim(BackR); });
			S(7.8f, TEXT("v03_ar15_dawn_backr"));
			At(8.0f, [=, this]() { Cmd(TEXT("br.tod 19 now")); Aim(Steel200); });
			S(9.4f, TEXT("v04_ar15_golden"));
			At(9.6f, [=, this]() { SelectGun("m700"); Aim(Steel300); });
			S(10.8f, TEXT("v05_m700_golden"));
			At(11.0f, [=, this]() { SelectGun("m82"); Aim(Steel1000); });
			S(12.4f, TEXT("v06_m82_golden"));
			At(12.6f, [=, this]() { SelectGun("p17"); Aim(Steel7); });
			S(13.8f, TEXT("v07_p17_golden"));
			At(14.0f, [=, this]() { SelectGun("ar15"); Aim(Steel200); bAdsHeld = true; State().Mag = 1.0f; });
			S(15.4f, TEXT("v08_ar15_ads"));
			At(15.6f, [=, this]() { bAdsHeld = false; });
			At(16.4f, [=, this]() { State().Rounds = 1; Reload(); });
			S(17.1f, TEXT("v09_ar15_reload_a"));
			S(17.8f, TEXT("v10_ar15_reload_b"));
			S(18.5f, TEXT("v11_ar15_reload_c"));
			At(19.4f, [=, this]() { SelectGun("m700"); Aim(Steel300); });
			At(20.6f, [=, this]() { Fire(); });
			S(21.0f, TEXT("v12_m700_bolt_a"));
			S(21.3f, TEXT("v13_m700_bolt_b"));
			At(22.4f, [=, this]() { SelectGun("p17"); Aim(Steel7); });
			At(23.4f, [=, this]() { State().Rounds = 1; Reload(); });
			S(24.1f, TEXT("v14_p17_reload_a"));
			S(24.8f, TEXT("v15_p17_reload_b"));
			At(26.0f, [=, this]() { SelectGun("ar15"); SetActorLocation(Open); GetCharacterMovement()->Velocity = FVector::ZeroVector; });
			At(27.0f, [=, this]() { Aim(Camera->GetComponentLocation() + FVector(10000.0, 0.0, 0.0)); bAutoWalk = true; bAutoSprint = true; });
			S(28.2f, TEXT("v16_sprint_a"));
			S(28.45f, TEXT("v17_sprint_b"));
			At(28.6f, [=, this]() { bAutoWalk = false; bAutoSprint = false; });
			S(29.4f, TEXT("v18_ar15_after_sprint"));
			At(29.6f, [=, this]() { SelectGun("m82"); });
			S(29.75f, TEXT("v19_switch"));
			S(31.0f, TEXT("v20_m82_open"));
			At(31.2f, [=, this]() { UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO done")); FGenericPlatformMisc::RequestExit(false); });
			return;
		}
		if (Suite == TEXT("tune"))
		{
			// W2 BODY: file-driven still session for fast grip tuning. A job file (ue_shots/w2_body/tune/cmd.txt, one command
			// per line: tag <t> | gun <id> | ads 0|1 | reload <s> | bolt <s> | sprint 0|1 | cmd <console> | aim <x y z> |
			// view <name> <mode> <cam spec...> | quit) is executed whenever it changes; body.json edits apply on the fly
			// (PollDataOverrides); "done <tag>" goes to tune/done.txt.
			bAutoRealTime = true;
			At(4.0f, [=, this]() { Cmd(TEXT("br.tod 19 now")); bAutoTune = true; });
			return;
		}
		if (Suite == TEXT("body"))
		{
			// W2 BODY: grip stills per gun (player view + outside close-ups of the true hand / gun geometry, frozen) and the
			// full-body shadow (golden hour / noon in the open, golden hour under the shed roof; player view + third-person view)
			bAutoRealTime = true;
			FString Part = TEXT("all");
			FParse::Value(FCommandLine::Get(), TEXT("BRBodyPart="), Part);
			FString OnlyGun;
			FParse::Value(FCommandLine::Get(), TEXT("BRBodyGun="), OnlyGun);
			float T = 4.0f;
			auto View = [&T, At, this](const FString& Name, const FString& Spec, int32 Mode)
			{
				At(T, [this, Spec, Mode]() { SetDebugCam(Spec, Mode); });
				At(T + 0.8f, [this, Name]() { Shot3(Name); });
				T += 1.0f;
			};
			auto Fp = [&T, At, this](const FString& Name)
			{
				At(T, [this]() { SetDebugCam(TEXT(""), 1); });
				At(T + 0.6f, [this, Name]() { Shot3(Name); });
				T += 0.8f;
			};
			auto Frz = [&T, At, this](bool bOn) { At(T, [this, bOn]() { Freeze(bOn); }); T += 0.15f; };
			At(T, [=, this]() { Cmd(TEXT("br.tod 19 now")); Cmd(TEXT("r.MotionBlurQuality 0")); if (Arms && GetGun()) { Arms->ComputeClosure(*GetGun(), Viewmodel); } });
			if (Part != TEXT("shadow"))
			{
				struct FG { const TCHAR* Id; FVector Tgt; };
				const FG Guns[] = {{TEXT("p17"), Steel7}, {TEXT("ar15"), Steel200}, {TEXT("m700"), Steel300}, {TEXT("m82"), Steel1000}};
				for (const FG& G : Guns)
				{
					const FName Id(G.Id);
					const FString Gs(G.Id);
					if (!OnlyGun.IsEmpty() && !OnlyGun.Contains(Gs))
					{
						continue;
					}
					const FVector Tg = G.Tgt;
					const FBRGunDef* Def = BRWeapon::FindGun(Id);
					const float Rs = Def ? Def->ReloadS : 2.5f;
					At(T, [=, this]() { Freeze(false); SetDebugCam(TEXT(""), 1); bAdsHeld = false; SelectGun(Id); Aim(Tg); });
					T += 1.6f;
					At(T, [=, this]() { Aim(Tg); });
					T += 0.4f;
					Fp(Gs + TEXT("_hip_fp"));
					Frz(true);
					View(Gs + TEXT("_hip_r"), TEXT("grip 40 -90 5 40"), 1);
					View(Gs + TEXT("_hip_l"), TEXT("grip 40 90 5 40"), 1);
					View(Gs + TEXT("_hip_front"), TEXT("gun 70 180 8 45"), 1);
					View(Gs + TEXT("_hip_sup"), TEXT("support 40 100 -35 40"), 1);
					View(Gs + TEXT("_hip_top"), TEXT("gun 60 -40 55 45"), 1);
					Frz(false);
					At(T, [=, this]() { SetDebugCam(TEXT(""), 1); bAdsHeld = true; });
					T += 1.3f;
					Fp(Gs + TEXT("_ads_fp"));
					Frz(true);
					View(Gs + TEXT("_ads_r"), TEXT("grip 40 -90 5 40"), 1);
					View(Gs + TEXT("_ads_l"), TEXT("grip 40 90 5 40"), 1);
					View(Gs + TEXT("_ads_sup"), TEXT("support 40 100 -35 40"), 1);
					Frz(false);
					At(T, [=, this]() { SetDebugCam(TEXT(""), 1); bAdsHeld = false; State().Rounds = 1; });
					T += 0.8f;
					At(T, [=, this]() { Reload(); });
					T += 0.42f * Rs;
					Frz(true);
					Fp(Gs + TEXT("_reload1_fp"));
					View(Gs + TEXT("_reload1_r"), TEXT("gun 70 -70 15 50"), 1);
					View(Gs + TEXT("_reload1_l"), TEXT("gun 70 75 15 50"), 1);
					Frz(false);
					T += 0.33f * Rs;
					Frz(true);
					Fp(Gs + TEXT("_reload2_fp"));
					View(Gs + TEXT("_reload2_r"), TEXT("gun 70 -70 15 50"), 1);
					Frz(false);
					T += 0.4f * Rs;
					if (Def && Def->bBoltAction)
					{
						At(T, [=, this]() { SetDebugCam(TEXT(""), 1); Aim(Tg); Fire(); });
						T += 0.38f * Def->BoltCycleS;
						Frz(true);
						Fp(Gs + TEXT("_bolt_fp"));
						View(Gs + TEXT("_bolt_r"), TEXT("gun 70 -70 20 50"), 1);
						Frz(false);
						T += 1.0f;
					}
					// sprint in the open
					At(T, [=, this]() { SetDebugCam(TEXT(""), 1); SetActorLocation(Open); GetCharacterMovement()->Velocity = FVector::ZeroVector; });
					T += 0.8f;
					At(T, [=, this]() { Aim(Camera->GetComponentLocation() + FVector(10000.0, 0.0, 0.0)); bAutoWalk = true; bAutoSprint = true; });
					T += 1.6f;
					Frz(true);
					Fp(Gs + TEXT("_sprint_fp"));
					View(Gs + TEXT("_sprint_r"), TEXT("gun 70 -90 10 50"), 1);
					Frz(false);
					At(T, [=, this]() { bAutoWalk = false; bAutoSprint = false; SetActorLocation(BenchSpot); GetCharacterMovement()->Velocity = FVector::ZeroVector; });
					T += 1.0f;
				}
			}
			if (Part != TEXT("grip"))
			{
				// full-body shadow: player view toward the shadow (sun behind) + third-person view (body + shadow)
				auto AimShadow = [this](float DownDeg, float YawOfs)
				{
					FVector D = -SunDirC;
					D.Z = 0.0;
					D = D.GetSafeNormal();
					const FRotator R(-DownDeg, D.Rotation().Yaw + YawOfs, 0.0f);
					AimAtWorld(Camera->GetComponentLocation() + R.Vector() * 1000.0f);
				};
				const FString Tp = TEXT("body 480 -55 22 62");
				auto Pair = [&](const FString& Name, float Down)
				{
					At(T, [=, this]() { AimShadow(Down, 0.0f); });
					T += 0.2f;
					Frz(true);
					Fp(TEXT("sh_") + Name + TEXT("_fp"));
					View(TEXT("sh_") + Name + TEXT("_3p"), Tp, 2);
					Frz(false);
					At(T, [this]() { SetDebugCam(TEXT(""), 1); });
					T += 0.2f;
				};
				const FVector Lawn = BenchSpot + FVector(1500.0, 250.0, 60.0);   // open lawn between the lanes (the yard is in tree shadow at golden hour)
				At(T, [=, this]() { Freeze(false); SetDebugCam(TEXT(""), 1); bAdsHeld = false; SelectGun("ar15"); SetActorLocation(Lawn); GetCharacterMovement()->Velocity = FVector::ZeroVector; Cmd(TEXT("br.tod 19 now")); });
				T += 2.5f;
				At(T, [=, this]() { AimShadow(32.0f, 0.0f); });
				T += 1.0f;
				Pair(TEXT("golden_idle"), 32.0f);
				At(T, [=, this]() { Cmd(TEXT("br.body.Hide 1")); });
				T += 0.6f;
				Frz(true);
				Fp(TEXT("sh_golden_idle_NOBODY_fp"));
				Frz(false);
				At(T, [=, this]() { Cmd(TEXT("br.body.Hide 0")); });
				T += 0.4f;
				At(T, [=, this]() { bAdsHeld = true; });
				T += 1.0f;
				Pair(TEXT("golden_ads"), 32.0f);
				At(T, [=, this]() { bAdsHeld = false; bAutoCrouch = true; });
				T += 1.2f;
				Pair(TEXT("golden_crouch"), 32.0f);
				At(T, [=, this]() { bAutoCrouch = false; State().Rounds = 1; Reload(); });
				T += 1.0f;
				Pair(TEXT("golden_reload"), 32.0f);
				T += 2.0f;
				At(T, [=, this]() { AimShadow(25.0f, 0.0f); bAutoWalk = true; });
				T += 1.2f;
				Pair(TEXT("golden_walk"), 25.0f);
				At(T, [=, this]() { bAutoSprint = true; });
				T += 1.4f;
				Pair(TEXT("golden_sprint"), 25.0f);
				At(T, [=, this]() { bAutoWalk = false; bAutoSprint = false; GetCharacterMovement()->Velocity = FVector::ZeroVector; });
				T += 1.2f;
				Pair(TEXT("golden_side"), 30.0f);
				At(T, [=, this]() { AimShadow(30.0f, 70.0f); });
				T += 0.8f;
				Fp(TEXT("sh_golden_side70_fp"));
				At(T, [=, this]() { SelectGun("p17"); });
				T += 1.2f;
				Pair(TEXT("golden_p17"), 32.0f);
				At(T, [=, this]() { SelectGun("m82"); });
				T += 1.2f;
				Pair(TEXT("golden_m82"), 32.0f);
				At(T, [=, this]() { SelectGun("ar15"); Cmd(TEXT("br.tod 12.5 now")); });
				T += 2.0f;
				Pair(TEXT("noon_idle"), 62.0f);
				View(TEXT("sh_noon_top_3p"), TEXT("body 380 -40 50 62"), 2);
				// under the shed roof at the bench (golden hour: low sun under the roof edge)
				At(T, [=, this]() { SetDebugCam(TEXT(""), 1); Cmd(TEXT("br.tod 19 now")); SetActorLocation(BenchSpot); GetCharacterMovement()->Velocity = FVector::ZeroVector; });
				T += 2.5f;
				At(T, [=, this]() { AimAtWorld(Camera->GetComponentLocation() + GetActorForwardVector() * 70.0f - FVector(0, 0, 80.0)); });
				T += 1.0f;
				Fp(TEXT("sh_shed_bench_fp"));
				for (const float Yo : {-90.0f, 90.0f, 180.0f})
				{
					At(T, [=, this]() { const FRotator R(-25.0f, GetActorRotation().Yaw + Yo, 0.0f); AimAtWorld(Camera->GetComponentLocation() + R.Vector() * 500.0f); });
					T += 1.0f;
					Fp(FString::Printf(TEXT("sh_shed_yaw%d_fp"), static_cast<int32>(Yo)));
				}
				At(T, [=, this]() { AimAtWorld(Steel7); });
				T += 0.8f;
				Frz(true);
				View(TEXT("sh_shed_3p_front"), TEXT("body 330 180 18 65"), 2);
				View(TEXT("sh_shed_3p_side"), TEXT("body 380 -100 25 65"), 2);
				Frz(false);
				At(T, [=, this]() { SetDebugCam(TEXT(""), 1); Cmd(TEXT("br.tod 12.5 now")); });
				T += 2.0f;
				At(T, [=, this]() { AimAtWorld(Camera->GetComponentLocation() + GetActorForwardVector() * 70.0f - FVector(0, 0, 80.0)); });
				T += 0.8f;
				Fp(TEXT("sh_shed_noon_bench_fp"));
				// eye / camera alignment check (markers) + body alone
				At(T, [=, this]() { Cmd(TEXT("br.tod 19 now")); Cmd(TEXT("br.body.Marks 1")); SetActorLocation(Open); GetCharacterMovement()->Velocity = FVector::ZeroVector; AimAtWorld(Steel200); });
				T += 2.0f;
				Frz(true);
				View(TEXT("sh_eye_side"), TEXT("eye 60 -90 0 50"), 3);
				View(TEXT("sh_eye_front"), TEXT("eye 70 180 5 50"), 3);
				View(TEXT("sh_body_side_ads"), TEXT("body 300 -90 5 60"), 2);
				Frz(false);
			}
			At(T + 0.5f, [this]() { Freeze(false); SetDebugCam(TEXT(""), 1); UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO done")); FGenericPlatformMisc::RequestExit(false); });
			return;
		}
		if (Suite == TEXT("scope"))
		{
			At(4.0f, [=, this]() { SelectGun("m700"); bAdsHeld = true; Dial("m700", Steel300); State().Mag = 14.0f; Aim(Steel300); });
			At(5.9f, [=, this]() { Aim(Steel300); });
			S(6.0f, TEXT("s01_lens"));
			At(6.2f, [=, this]() { Cmd(TEXT("br.scope.Decode 1")); });
			S(6.6f, TEXT("s02_lens_decode1"));
			At(6.8f, [=, this]() { Cmd(TEXT("br.scope.Decode 0")); bScopeLensMode = false; });
			S(8.2f, TEXT("s03_fullscreen_ref"));
			At(8.4f, [=, this]() { bScopeLensMode = true; SelectGun("ar15"); Aim(Steel200); State().Mag = 1.0f; bReticleIllum = true; });
			S(10.0f, TEXT("s04_lpvo1x_illum"));
			At(10.2f, [=, this]() { State().Mag = 4.0f; });
			S(11.0f, TEXT("s05_lpvo4x_illum"));
			At(11.2f, [=, this]() { State().Mag = 8.0f; bReticleIllum = false; });
			S(12.0f, TEXT("s06_lpvo8x"));
			At(12.2f, [=, this]() { SelectGun("m700"); State().Mag = 25.0f; Aim(Steel300); bReticleIllum = true; });
			S(13.8f, TEXT("s07_m700_25x_illum"));
			At(14.0f, [=, this]() { UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO done")); FGenericPlatformMisc::RequestExit(false); });
			return;
		}
		// golden hour (the shipped time of day), under the shed roof at the bench
		At(4.0f, [=, this]() { Cmd(TEXT("br.tod 19 now")); SelectGun("m700"); Aim(Steel300); bAdsHeld = false; });
		S(5.4f, TEXT("01_m700_hip_golden"));
		At(5.6f, [=, this]() { SelectGun("ar15"); Aim(Steel200); });
		S(6.6f, TEXT("02_ar15_hip_golden"));
		At(6.8f, [=, this]() { SelectGun("p17"); Aim(Steel7); bAdsHeld = true; });
		S(7.9f, TEXT("03_p17_ads_golden"));
		At(8.0f, [=, this]() { Aim(Steel7); Fire(); Shot3(TEXT("04_p17_fire")); });
		S(8.8f, TEXT("05_p17_after_hud"));
		At(8.9f, [=, this]() { bAdsHeld = false; });
		At(9.0f, [=, this]() { SelectGun("ar15"); Aim(Steel200); bAdsHeld = true; State().Mag = 1.0f; });
		S(10.2f, TEXT("06_ar15_lpvo_1x"));
		At(10.3f, [=, this]() { State().Mag = 8.0f; });
		S(11.2f, TEXT("07_ar15_lpvo_8x"));
		At(11.3f, [=, this]() { Aim(Steel200); Fire(); Shot3(TEXT("08_ar15_lpvo_fire")); });
		S(11.42f, TEXT("09_ar15_tracer"));
		S(11.8f, TEXT("10_ar15_impact200"));
		At(12.0f, [=, this]() { SelectGun("m700"); bAdsHeld = true; Dial("m700", Steel300); State().Mag = 14.0f; Aim(Steel300); });
		At(13.5f, [=, this]() { Aim(Steel300); });
		S(13.6f, TEXT("11_m700_scope14"));
		At(13.7f, [=, this]() { Aim(Steel300); Fire(); Shot3(TEXT("12_m700_scope_fire")); });
		S(13.9f, TEXT("13_m700_scope_trail"));
		S(14.18f, TEXT("14_m700_scope_impact"));
		S(14.7f, TEXT("15_m700_scope_impact_late"));
		At(15.6f, [=, this]() { SelectGun("m82"); bAdsHeld = true; Dial("m82", Steel1000); State().Mag = 25.0f; Aim(Steel1000); });
		At(17.3f, [=, this]() { Aim(Steel1000); });
		S(17.4f, TEXT("16_m82_scope25"));
		At(17.5f, [=, this]() { Aim(Steel1000); Fire(); Shot3(TEXT("17_m82_fire")); });
		S(18.1f, TEXT("18_m82_trail"));
		S(18.85f, TEXT("19_m82_trail_late"));
		S(19.4f, TEXT("20_m82_impact1000"));
		At(19.9f, [=, this]() { bDebugHud = true; });
		S(20.0f, TEXT("21_debug_hud"));
		At(20.2f, [=, this]() { bDebugHud = false; bAdsHeld = false; });
		// noon at the bench
		At(20.4f, [=, this]() { Cmd(TEXT("br.tod 12.5 now")); SelectGun("m700"); Aim(Steel300); });
		S(22.6f, TEXT("24_m700_hip_noon"));
		At(22.8f, [=, this]() { SelectGun("ar15"); Aim(Steel200); });
		S(23.6f, TEXT("25_ar15_hip_noon"));
		At(23.7f, [=, this]() { bAdsHeld = true; State().Mag = 1.0f; });
		S(24.7f, TEXT("26_ar15_ads_noon"));
		// out in the open (no roof), golden hour again; the scope facing the sun
		At(24.8f, [=, this]() { bAdsHeld = false; Cmd(TEXT("br.tod 19 now")); SetActorLocation(Open); GetCharacterMovement()->Velocity = FVector::ZeroVector; });
		At(26.4f, [=, this]() { Aim(Steel200); });
		S(26.6f, TEXT("27_ar15_hip_open_golden"));
		At(26.8f, [=, this]() { SelectGun("m700"); Aim(Steel300); });
		S(27.6f, TEXT("28_m700_hip_open_golden"));
		At(27.8f, [=, this]() { Aim(Camera->GetComponentLocation() + FVector(-1000.0, -2500.0, -150.0)); });
		S(28.8f, TEXT("29_m700_hip_open_sunbehind"));
		At(29.0f, [=, this]() { bAdsHeld = true; State().Mag = 5.0f; Aim(Camera->GetComponentLocation() + SunDirC * 10000.0f); });
		At(30.3f, [=, this]() { Aim(Camera->GetComponentLocation() + SunDirC * 10000.0f); });
		S(30.4f, TEXT("22_scope_sun"));
		At(30.5f, [=, this]() { Aim(Camera->GetComponentLocation() + FRotator(-2.0f, 3.5f, 0.0f).RotateVector(SunDirC) * 10000.0f); });
		S(31.5f, TEXT("23_scope_sun_near"));
		// sunset / dawn / overcast in the open
		At(31.7f, [=, this]() { bAdsHeld = false; Cmd(TEXT("br.tod 19.5 now")); Aim(Steel300); });
		S(33.4f, TEXT("30_m700_hip_sunset"));
		At(33.5f, [=, this]() { Cmd(TEXT("br.tod 6.9 now")); Aim(Steel300); });
		S(35.0f, TEXT("34_m700_hip_dawn"));
		At(35.1f, [=, this]() { Cmd(TEXT("br.tod overcast now")); Aim(Steel300); });
		S(36.6f, TEXT("35_m700_hip_overcast"));
		At(36.7f, [=, this]() { Cmd(TEXT("br.tod 19 now")); });
		// walking (head bob)
		At(36.8f, [=, this]() { SelectGun("ar15"); Aim(Camera->GetComponentLocation() + FVector(10000.0, 0.0, 0.0)); bAutoWalk = true; });
		S(38.0f, TEXT("31_walk_a"));
		S(38.25f, TEXT("32_walk_b"));
		At(38.4f, [=, this]() { bAutoWalk = false; });
		S(39.6f, TEXT("33_end"));
		At(39.8f, [=, this]() { UE_LOG(LogBRWeapon, Display, TEXT("BRAUTO done")); FGenericPlatformMisc::RequestExit(false); });
	}
	AutoT += bAutoRealTime ? FMath::Min(static_cast<float>(FApp::GetDeltaTime()), 0.1f) : Dt;
	if (bAutoTune && AutoStep >= Auto3.Num())
	{
		PollTuneJob();
	}
	while (AutoStep < Auto3.Num() && AutoT >= Auto3[AutoStep].Key)
	{
		Auto3[AutoStep].Value();
		++AutoStep;
	}
}

// ─── W6 ARMORY: console for scripted tests ──────────────────────────────────────────────────────────────────────────────
// br.player.Fire [n]: the player's own trigger pull (zero, turrets, ammunition, dispersion as in play). br.player.Disp 0|1: dispersion
// + sway off / on (a repeatable aim for zero tests). br.player.Reload / br.player.Ads 0|1 for scripted handling checks.
static ABRWeaponCharacter* BrPlayerPawn(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	return Pc ? Cast<ABRWeaponCharacter>(Pc->GetPawn()) : nullptr;
}

static FAutoConsoleCommandWithWorldAndArgs GBrPlayerFire(TEXT("br.player.Fire"), TEXT("br.player.Fire [n]: the player's gun fires n times (rate-limited like the trigger)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (ABRWeaponCharacter* P = BrPlayerPawn(W))
		{
			P->Fire();
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrPlayerDisp(TEXT("br.player.Disp"), TEXT("br.player.Disp 0|1: dispersion + sway off / on"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		ABRWeaponCharacter* P = BrPlayerPawn(W);
		UBRShotSubsystem* S = W ? W->GetSubsystem<UBRShotSubsystem>() : nullptr;
		if (P && S && A.Num() > 0)
		{
			S->bDispersion = FCString::Atoi(*A[0]) != 0;
			P->bAimSway = S->bDispersion;
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrPlayerReload(TEXT("br.player.Reload"), TEXT("br.player.Reload [empty]: reload (with 'empty' the gun is emptied first = the long reload)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (ABRWeaponCharacter* P = BrPlayerPawn(W))
		{
			P->DebugSetRounds(A.Num() > 0 && A[0] == TEXT("empty") ? 0 : 3);
			P->Reload();
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrPlayerAds(TEXT("br.player.Ads"), TEXT("br.player.Ads 0|1: hold the aim-down-sights button (no mouse needed)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (ABRWeaponCharacter* P = BrPlayerPawn(W))
		{
			P->DebugSetAds(A.Num() > 0 && FCString::Atoi(*A[0]) != 0);
		}
	}));
