// LAKE agent: water autotest + console commands (see BRWaterTest.h).
#include "Water/BRWaterTest.h"

#include "Water/BRWaterSubsystem.h"
#include "Water/BRLakeActor.h"
#include "Ballistics/BallisticsSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/HUD.h"
#include "GameFramework/Character.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWaterTest, Log, All);

namespace
{
struct FBRWaterScene
{
	FString Name;
	FString ToD;
	FVector Eye, Target;
	float VFov;
	TArray<float> Shots;   // capture times after the action (s)
	int32 Action;          // see StartScene
};

TArray<FBRWaterScene> MakeScenes()
{
	const FVector Imp(15200.0, 2200.0, -45.0);
	TArray<FBRWaterScene> S;
	S.Add({TEXT("bench"), TEXT("19"), FVector(-120, 0, 165), FVector(16000, 900, -45), 55.0f, {3.0f}, 0});
	S.Add({TEXT("bench_scope"), TEXT("19"), FVector(-120, 0, 165), FVector(16000, 1500, -45), 7.0f, {2.0f}, 0});
	S.Add({TEXT("bench_noon"), TEXT("12.5"), FVector(-120, 0, 165), FVector(16000, 900, -45), 55.0f, {3.0f}, 0});
	S.Add({TEXT("shore"), TEXT("19"), FVector(10500, 3000, 175), FVector(20000, -500, -45), 60.0f, {2.0f}, 0});
	S.Add({TEXT("shore_noon"), TEXT("12.5"), FVector(10500, 3000, 175), FVector(20000, -500, -45), 60.0f, {2.0f}, 0});
	S.Add({TEXT("shore_low"), TEXT("19"), FVector(15000, 4700, 80), FVector(16000, 1500, -60), 60.0f, {2.0f}, 0});
	S.Add({TEXT("down"), TEXT("16"), FVector(11900, 2400, 160), FVector(12600, 2100, -150), 70.0f, {2.0f}, 0});
	S.Add({TEXT("peninsula"), TEXT("19"), FVector(20000, 2600, 170), FVector(13500, 1200, -45), 60.0f, {2.0f}, 0});
	// splashes: steep entries (~30 deg) and skips (~2.5 deg) per gun, side view
	const TCHAR* Guns[] = {TEXT("p17"), TEXT("ar15"), TEXT("m700"), TEXT("m82")};
	for (int32 G = 0; G < 4; ++G)
	{
		S.Add({FString::Printf(TEXT("steep_%s"), Guns[G]), TEXT("16"), FVector(14000, 4600, 200), Imp + FVector(0, 0, 60), 38.0f,
		       {0.04f, 0.15f, 0.35f, 0.8f, 2.0f}, 100 + G});
		S.Add({FString::Printf(TEXT("skip_%s"), Guns[G]), TEXT("16"), FVector(14800, 4700, 160), Imp + FVector(500, 0, 30), 42.0f,
		       {0.04f, 0.15f, 0.4f, 1.0f}, 200 + G});
	}
	S.Add({TEXT("boom"), TEXT("16"), FVector(12500, 5200, 450), FVector(16000, 1000, 250), 55.0f, {0.12f, 0.4f, 1.0f, 2.2f, 4.5f, 8.0f}, 300});
	S.Add({TEXT("floaters"), TEXT("16"), FVector(13800, 3700, 180), FVector(15000, 1900, -45), 45.0f, {0.6f, 1.6f, 3.5f, 7.0f, 12.0f}, 400});
	S.Add({TEXT("underwater"), TEXT("16"), FVector(16000, 1000, -170), FVector(17500, 900, -60), 75.0f, {1.5f}, 0});
	S.Add({TEXT("wade"), TEXT("16"), FVector(11000, 3000, 200), FVector(13000, 3000, -40), 60.0f, {2.0f, 5.0f, 9.0f, 13.0f}, 700});
	S.Add({TEXT("perf_on"), TEXT("19"), FVector(10500, 3000, 175), FVector(20000, -500, -45), 60.0f, {9.0f}, 600});
	S.Add({TEXT("perf_off"), TEXT("19"), FVector(10500, 3000, 175), FVector(20000, -500, -45), 60.0f, {9.0f}, 601});
	S.Add({TEXT("decal_debug"), TEXT("12.5"), FVector(12300, 2400, 250), FVector(11200, 2600, -60), 70.0f, {1.0f}, 500});
	S.Add({TEXT("bank"), TEXT("16"), FVector(14700, 5050, 140), FVector(14900, 4300, -50), 65.0f, {1.5f}, 0});
	return S;
}
}

bool UBRWaterTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return FParse::Param(FCommandLine::Get(), TEXT("BRWaterTest")) && Super::ShouldCreateSubsystem(Outer);
}

FString UBRWaterTestSubsystem::WaterShot(UWorld* World, FName Gun, const FVector& From, const FVector& To)
{
	UBRWaterSubsystem* W = World ? World->GetSubsystem<UBRWaterSubsystem>() : nullptr;
	if (!W)
	{
		return TEXT("no water subsystem");
	}
	FBallisticGunInfo GI;
	FBallisticCaliberInfo Cal;
	if (!UBallisticsSubsystem::FindGun(Gun, GI) || !UBallisticsSubsystem::FindCaliber(GI.CaliberId, Cal))
	{
		return FString::Printf(TEXT("unknown gun %s"), *Gun.ToString());
	}
	FBRDestHit B;
	B.Dir = (To - From).GetSafeNormal();
	B.SpeedMs = (float)GI.MuzzleVelocityMs * 0.93f;   // ~ at 50-150 m
	B.MassKg = (float)Cal.MassKg;
	B.DiameterM = (float)Cal.DiameterM;
	B.EnergyJ = 0.5f * B.MassKg * B.SpeedMs * B.SpeedMs;
	B.PointCm = From;
	const double T0 = FPlatformTime::Seconds();
	const FBRWaterResponse R = W->TestBulletSegment(From, To, B);
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	return FString::Printf(TEXT("water shot %s v=%.0f E=%.0f J: hit=%d ricochet=%d at %s newdir %s newspeed %.0f (%.3f ms)"), *Gun.ToString(), B.SpeedMs,
		B.EnergyJ, R.bHitWater ? 1 : 0, R.bRicochet ? 1 : 0, *R.PointCm.ToCompactString(), *R.NewDir.ToCompactString(), R.NewSpeedMs, Ms);
}

AActor* UBRWaterTestSubsystem::SpawnFloater(UWorld* World, const FVector& Pos, float SizeCm, float RelDensity, bool bSphere)
{
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, bSphere ? TEXT("/Engine/BasicShapes/Sphere.Sphere") : TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!World || !Mesh)
	{
		return nullptr;
	}
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* A = World->SpawnActor<AStaticMeshActor>(Pos, FRotator(Pos.X * 0.37, Pos.Y * 0.21, 15.0), P);
	if (!A)
	{
		return nullptr;
	}
	UStaticMeshComponent* C = A->GetStaticMeshComponent();
	C->SetMobility(EComponentMobility::Movable);
	C->SetStaticMesh(Mesh);
	C->SetWorldScale3D(FVector(SizeCm / 100.0f));
	// tinted by density: light woods brown .. steel grey
	if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		C->SetMaterial(0, M);
	}
	C->SetCollisionProfileName(TEXT("PhysicsActor"));
	C->SetSimulatePhysics(true);
	const float Vol = bSphere ? (4.0f / 3.0f) * PI * FMath::Pow(SizeCm / 200.0f, 3.0f) : FMath::Pow(SizeCm / 100.0f, 3.0f);
	C->SetMassOverrideInKg(NAME_None, Vol * RelDensity * 1000.0f, true);
	if (UBRWaterSubsystem* W = World->GetSubsystem<UBRWaterSubsystem>())
	{
		W->RegisterFloater(C, RelDensity);
	}
	return A;
}

void UBRWaterTestSubsystem::StartScene()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W->GetFirstPlayerController();
	const TArray<FBRWaterScene> All = MakeScenes();
	const FBRWaterScene* Sc = All.FindByPredicate([&](const FBRWaterScene& S) { return Scenes[Scene] == S.Name; });
	if (!Sc || !PC)
	{
		return;
	}
	UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>();
	for (AActor* A : Spawned)
	{
		if (A) { A->Destroy(); }
	}
	Spawned.Reset();
	if (Wa)
	{
		Wa->Reset();
		if (ABRLakeActor* Lk = Wa->GetLake())
		{
			Lk->SetActorHiddenInGame(false);   // perf_off hides it
		}
	}
	PC->ConsoleCommand(FString::Printf(TEXT("br.tod %s now"), *Sc->ToD));
	if (!Cam)
	{
		Cam = W->SpawnActor<ACameraActor>();
	}
	Cam->SetActorLocationAndRotation(Sc->Eye, (Sc->Target - Sc->Eye).Rotation());
	const float Aspect = 16.0f / 9.0f;
	Cam->GetCameraComponent()->SetFieldOfView(FMath::RadiansToDegrees(2.0f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(Sc->VFov) * 0.5f) * Aspect)));
	Cam->GetCameraComponent()->SetConstraintAspectRatio(false);
	PC->SetViewTarget(Cam);
	Shot = 0;
	T = 0.0f;
	bDrivePawn = false;
	SceneTickMs = 0.0; SceneTickMax = 0.0; SceneFrames = 0;
	UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER scene %s"), *Sc->Name);
}

void UBRWaterTestSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>();
	APlayerController* PC = W->GetFirstPlayerController();
	if (!Wa || !PC)
	{
		return;
	}
	if (!bStarted)
	{
		if (!Wa->IsLakeReady())
		{
			Wait += DeltaTime;
			if (Wait > 90.0f)
			{
				UE_LOG(LogBRWaterTest, Error, TEXT("BRWATER lake never became ready"));
				PC->ConsoleCommand(TEXT("quit"));
				bStarted = true;
			}
			return;
		}
		Wait += DeltaTime;
		if (Wait < 95.0f && Wait < 4.0f)
		{
			return;   // let streaming / Lumen settle a little
		}
		bStarted = true;
		FString Out;
		OutDir = FParse::Value(FCommandLine::Get(), TEXT("BRWaterOut="), Out) ? Out : FString(TEXT("C:/Users/confido_employee/ue_shots/lake/game"));
		OutDir.ReplaceInline(TEXT("\\"), TEXT("/"));
		if (!OutDir.EndsWith(TEXT("/"))) { OutDir += TEXT("/"); }
		FString List;
		if (FParse::Value(FCommandLine::Get(), TEXT("BRWaterScenes="), List, false))
		{
			List.ParseIntoArray(Scenes, TEXT(","));
		}
		else
		{
			for (const FBRWaterScene& S : MakeScenes()) { Scenes.Add(S.Name); }
		}
		Scene = 0;
		StartScene();
		return;
	}
	if (Scene < 0 || Scene >= Scenes.Num())
	{
		return;
	}
	const TArray<FBRWaterScene> All = MakeScenes();
	const FBRWaterScene* Sc = All.FindByPredicate([&](const FBRWaterScene& S) { return Scenes[Scene] == S.Name; });
	if (!Sc)
	{
		UE_LOG(LogBRWaterTest, Warning, TEXT("BRWATER unknown scene %s"), *Scenes[Scene]);
		++Scene;
		if (Scene < Scenes.Num()) { StartScene(); }
		else { PC->ConsoleCommand(TEXT("quit")); }
		return;
	}
	if (bDrivePawn)
	{
		if (APawn* Pw = PC->GetPawn())
		{
			Pw->AddMovementInput(FVector(1, 0, 0), 1.0f);
			PC->SetControlRotation(FRotator(-14.0f, 4.0f, 0.0f));
			if (PC->GetViewTarget() != Pw)
			{
				PC->SetViewTarget(Pw);
			}
		}
	}
	// the pawn / camera manager may grab the view back (possession, weapon code): keep ours, no HUD in the stills
	else if (Cam && PC->GetViewTarget() != Cam)
	{
		PC->SetViewTarget(Cam);
	}
	if (PC->MyHUD)
	{
		PC->MyHUD->bShowHUD = false;
	}
	// settle 2.5 s on the new view (exposure / Lumen), then the action, then the captures
	const float Settle = 2.5f;
	const float Prev = T;
	T += DeltaTime;
	SceneTickMs += Wa->LastTickMs; SceneTickMax = FMath::Max(SceneTickMax, (double)Wa->LastTickMs); ++SceneFrames;
	if (Prev < Settle && T >= Settle)
	{
		const int32 Act = Sc->Action;
		const FVector Imp(15200.0, 2200.0, -45.0);
		const TCHAR* Guns[] = {TEXT("p17"), TEXT("ar15"), TEXT("m700"), TEXT("m82")};
		if (Act >= 100 && Act < 200)
		{
			// steep (~30 deg) from the shore side
			const FVector From = Imp + FVector(-700, 1000, 750);
			UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER %s"), *WaterShot(W, Guns[Act - 100], From, Imp + (Imp - From) * 0.5f));
		}
		else if (Act >= 200 && Act < 300)
		{
			// grazing skip from the bench direction: ~2.4 deg
			const FVector From = Imp + FVector(-4000, 0, 170);
			UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER %s"), *WaterShot(W, Guns[Act - 200], From, Imp + (Imp - From) * 0.2f));
		}
		else if (Act == 300)
		{
			Wa->AddDisturbance(FVector(16000, 1000, -45), 300.0f, 14.0f);
		}
		else if (Act == 600 || Act == 601)
		{
			if (ABRLakeActor* Lk = Wa->GetLake())
			{
				Lk->SetActorHiddenInGame(Act == 601);
			}
			UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER perf window %s starts at frame %llu"), Act == 601 ? TEXT("lake HIDDEN") : TEXT("lake visible"), (unsigned long long)GFrameCounter);
		}
		else if (Act == 700)
		{
			if (ACharacter* Ch = Cast<ACharacter>(PC->GetPawn()))
			{
				Ch->TeleportTo(FVector(10700, 3000, 120), FRotator(0, 4, 0));
				bDrivePawn = true;
			}
		}
		else if (Act == 500)
		{
			// debug: the shore decal painted red
			Wa->SetConfigValue(TEXT("render.siltColor"), TEXT("0.8,0.0,0.0"));
			Wa->SetConfigValue(TEXT("render.wetDarken"), TEXT("1.0"));
		}
		else if (Act == 400)
		{
			const float Dens[] = {0.25f, 0.6f, 0.95f, 1.3f, 2.7f, 7.8f};
			for (int32 I = 0; I < 6; ++I)
			{
				Spawned.Add(SpawnFloater(W, FVector(14500 + I * 190, 1900 + (I % 2) * 120, 160 + I * 25), I == 2 ? 30.0f : 25.0f, Dens[I], I == 2));
			}
		}
	}
	if (Shot < Sc->Shots.Num() && T >= Settle + Sc->Shots[Shot])
	{
		const FString Name = FString::Printf(TEXT("%s%s_%d.png"), *OutDir, *Sc->Name, Shot);
		FScreenshotRequest::RequestScreenshot(Name, false, false);
		float Top = -1e9f;
		for (const FBRWaterFx::FPart& Pa : Wa->GetFx().Parts)
		{
			Top = FMath::Max(Top, (float)Pa.P.Z);
		}
		UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER screenshot %s (t=%.2f, particles %d (top %.0f cm above level), floaters %d, tick %.2f ms avg %.2f max, sim %.2f ms, fps %.1f)"),
			*Name, T - Settle, Wa->GetFx().Num(), Top - Wa->GetLevelCm(), Wa->GetFloaterCount(), SceneTickMs / FMath::Max(1, SceneFrames), SceneTickMax, Wa->LastSimMs,
			1.0f / FMath::Max(DeltaTime, 1e-4f));
		++Shot;
	}
	const float End = Settle + (Sc->Shots.Num() ? Sc->Shots.Last() : 0.0f) + 0.3f;
	if (T >= End)
	{
		++Scene;
		if (Scene >= Scenes.Num())
		{
			UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER done (%d tested, %d in water, %d ricochets)"), Wa->BulletsTested, Wa->BulletsInWater, Wa->Ricochets);
			PC->ConsoleCommand(TEXT("quit"));
			return;
		}
		StartScene();
	}
}

// ---------------------------------------------------------------------------------------------------- console
static FAutoConsoleCommandWithWorldAndArgs GBRWaterShotCmd(
	TEXT("br.water.shot"), TEXT("br.water.shot <gun> <fromX> <fromY> <fromZ> <toX> <toY> <toZ> : synthetic bullet at the lake (world cm)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 7) { return; }
		const FVector F(FCString::Atof(*A[1]), FCString::Atof(*A[2]), FCString::Atof(*A[3]));
		const FVector T(FCString::Atof(*A[4]), FCString::Atof(*A[5]), FCString::Atof(*A[6]));
		UE_LOG(LogBRWaterTest, Display, TEXT("%s"), *UBRWaterTestSubsystem::WaterShot(W, FName(*A[0]), F, T));
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRWaterBoomCmd(
	TEXT("br.water.boom"), TEXT("br.water.boom <x> <y> <z> <radiusCm> <strengthMs>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRWaterSubsystem* Wa = W ? W->GetSubsystem<UBRWaterSubsystem>() : nullptr;
		if (!Wa || A.Num() < 5) { return; }
		Wa->AddDisturbance(FVector(FCString::Atof(*A[0]), FCString::Atof(*A[1]), FCString::Atof(*A[2])), FCString::Atof(*A[3]), FCString::Atof(*A[4]));
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRWaterFloatCmd(
	TEXT("br.water.float"), TEXT("br.water.float <x> <y> <z> <sizeCm> <relDensity> [sphere]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 5) { return; }
		UBRWaterTestSubsystem::SpawnFloater(W, FVector(FCString::Atof(*A[0]), FCString::Atof(*A[1]), FCString::Atof(*A[2])), FCString::Atof(*A[3]),
			FCString::Atof(*A[4]), A.Num() > 5);
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRWaterStatsCmd(
	TEXT("br.water.stats"), TEXT("br.water.stats : lake state / costs"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRWaterSubsystem* Wa = W ? W->GetSubsystem<UBRWaterSubsystem>() : nullptr;
		if (!Wa) { return; }
		UE_LOG(LogBRWaterTest, Display, TEXT("BRWATER ready=%d tick %.2f ms sim %.2f ms floaters %d (%.2f ms) particles %d bullets %d/%d ricochets %d"),
			Wa->IsLakeReady() ? 1 : 0, Wa->LastTickMs, Wa->LastSimMs, Wa->GetFloaterCount(), Wa->LastFloatMs, Wa->GetFx().Num(), Wa->BulletsInWater,
			Wa->BulletsTested, Wa->Ricochets);
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRWaterSetCmd(
	TEXT("br.water.set"), TEXT("br.water.set <water.json path> <value> : runtime override (render.* apply at once)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRWaterSubsystem* Wa = W ? W->GetSubsystem<UBRWaterSubsystem>() : nullptr;
		if (!Wa || A.Num() < 2) { return; }
		Wa->SetConfigValue(A[0], A[1]);
	}));
