// BRDestructionTest.cpp — see BRDestructionTest.h (agent FXTEST).
#include "Destruction/BRDestructionTest.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "Boom/BRBoomSubsystem.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/HUD.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "LandscapeProxy.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "UnrealClient.h"
#include "UObject/UObjectIterator.h"
#include "Water/BRWaterSubsystem.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRShotSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRDestTest, Log, All);

namespace BRDestTestImpl
{
const TCHAR* MatStr(EBRDestMat M)
{
	static const TCHAR* Names[] = {TEXT("SteelPlate"), TEXT("SheetMetal"), TEXT("Wood"), TEXT("Concrete"), TEXT("Stone"), TEXT("Glass"), TEXT("Ceramic"),
	                               TEXT("Plastic"), TEXT("Rubber"), TEXT("Soft"), TEXT("Foliage"), TEXT("Soil")};
	const int32 I = static_cast<int32>(M);
	return I >= 0 && I < UE_ARRAY_COUNT(Names) ? Names[I] : TEXT("?");
}

FString Js(const FString& S)
{
	return S.Replace(TEXT("\\"), TEXT("/")).Replace(TEXT("\""), TEXT("'"));
}

FString Jv(const FVector& V)
{
	return FString::Printf(TEXT("[%.1f, %.1f, %.1f]"), V.X, V.Y, V.Z);
}

// representative bullets for the direct FX suite (mass kg, speed m/s, diameter m)
struct FGunBullet { const TCHAR* Id; float Mass, Speed, Dia; };
const FGunBullet GBullets[] = {{TEXT("p17"), 0.0080f, 360.0f, 0.0090f}, {TEXT("ar15"), 0.0040f, 900.0f, 0.0057f},
                               {TEXT("m700"), 0.0110f, 790.0f, 0.0078f}, {TEXT("m82"), 0.0420f, 860.0f, 0.0129f}};
}
using namespace BRDestTestImpl;

// ─── lifecycle ──────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRDestructionTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return Super::ShouldCreateSubsystem(Outer) && FParse::Param(FCommandLine::Get(), TEXT("BRDestTest"));
}

bool UBRDestructionTestSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

FString UBRDestructionTestSubsystem::Out(const FString& Name) const
{
	return OutDir / Name;
}

void UBRDestructionTestSubsystem::At(float Wait, TFunction<void()> Fn, const FString& Label)
{
	FStep S;
	S.Wait = Wait;
	S.Fn = MoveTemp(Fn);
	S.Label = Label;
	Steps.Add(MoveTemp(S));
}

void UBRDestructionTestSubsystem::AtWhen(float Wait, TFunction<bool()> Cond, TFunction<void()> Fn, const FString& Label)
{
	FStep S;
	S.Wait = Wait;
	S.Cond = MoveTemp(Cond);
	S.Fn = MoveTemp(Fn);
	S.Label = Label;
	Steps.Add(MoveTemp(S));
}

bool UBRDestructionTestSubsystem::WorldReady() const
{
	const UWorld* W = GetWorld();
	if (!W || !W->GetFirstPlayerController() || !W->GetFirstPlayerController()->GetPawn())
	{
		return false;
	}
	for (const ULevelStreaming* L : W->GetStreamingLevels())
	{
		if (L && L->ShouldBeLoaded() && !L->IsLevelVisible())
		{
			return false;
		}
	}
	if (const UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>())
	{
		if (!Sp->IsWorldReady() && W->GetTimeSeconds() < 40.0)
		{
			return false;   // layout objects (melons, explosives, data-defined props) not spawned yet
		}
	}
	// W14 CORE: a map without sublevels is ready as soon as the loop above passes (was: wait 20 s)
	return W->GetStreamingLevels().Num() > 0 || !BRMap::Profile(W).IsLegacy() || W->GetTimeSeconds() > 20.0;
}

void UBRDestructionTestSubsystem::Deinitialize()
{
	if (BenchEndFrameHandle.IsValid())
	{
		FCoreDelegates::OnEndFrame.Remove(BenchEndFrameHandle);
		BenchEndFrameHandle.Reset();
		FWorldDelegates::OnWorldTickStart.Remove(BenchTickStartHandle);
		FWorldDelegates::OnWorldTickEnd.Remove(BenchTickEndHandle);
	}
	Super::Deinitialize();
}

void UBRDestructionTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	// bench: the harness's own CPU time per frame is recorded (and subtracted from the game-thread time by the report)
	struct FHarnessTime
	{
		double& Acc;
		double T0;
		~FHarnessTime() { Acc += (FPlatformTime::Seconds() - T0) * 1000.0; }
	} HarnessTime{BenchHarnessAcc, FPlatformTime::Seconds()};
	UWorld* W = GetWorld();
	if (!W || bQuit)
	{
		return;
	}
	const double NowWall = FPlatformTime::Seconds();
	if (StartWall == 0.0)
	{
		StartWall = NowWall;
		UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST armed in %s"), *W->GetMapName());
	}
	// frame timing (wall clock between our ticks; frames that rendered a screenshot are excluded from the hitch stats)
	const float Dw = LastWall > 0.0 ? static_cast<float>((NowWall - LastWall) * 1000.0) : 0.0f;
	const bool bScreenFrame = bShotThisFrame;
	bShotThisFrame = false;
	LastWall = NowWall;
	if (Dw > 0.0f && !bScreenFrame)
	{
		FrameMs.Add(Dw);
		if (FrameMs.Num() > 240)
		{
			FrameMs.RemoveAt(0, 60);
		}
		for (FShotLog& S : Shots)
		{
			if (S.bMeasuring)
			{
				S.MaxFrameMs = FMath::Max(S.MaxFrameMs, Dw);
			}
		}
	}
	if (NowWall - StartWall > TimeoutS && !bQuit)
	{
		UE_LOG(LogBRDestTest, Error, TEXT("BRDESTTEST timeout after %.0f s at step %d / %d"), NowWall - StartWall, StepIdx, Steps.Num());
		Notes.Add(FString::Printf(TEXT("timeout at step %d / %d"), StepIdx, Steps.Num()));
		WriteSummary(true);
		bQuit = true;
		FGenericPlatformMisc::RequestExit(false);
		return;
	}
	const double Now = W->GetTimeSeconds();
	if (!bBegun)
	{
		if (!WorldReady() || Now < 6.0)
		{
			return;
		}
		if (ReadyT < 0.0)
		{
			ReadyT = Now;
			UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST world ready at t=%.1f (%d streaming levels)"), Now, W->GetStreamingLevels().Num());
		}
		if (Now - ReadyT < 4.0)
		{
			return;   // targets spawned at BeginPlay by the other subsystems, physics settles
		}
		// the lake is spawned at runtime once the terrain is in: wait for it (max 60 s) when the water suite runs
		FString Su;
		FParse::Value(FCommandLine::Get(), TEXT("BRDestSuite="), Su, false);
		if ((Su.Contains(TEXT("water")) || Su.Contains(TEXT("all"))) && Now - ReadyT < 60.0)
		{
			bool bLake = false;
			for (TActorIterator<AActor> It(W); It && !bLake; ++It)
			{
				bLake = It->ActorHasTag(TEXT("BRLake"));
			}
			if (!bLake)
			{
				return;
			}
		}
		bBegun = true;
		Begin();
		StepT0 = Now;
		return;
	}
	// shots in flight: finish their logs when the bullet is done
	if (UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>())
	{
		for (FShotLog& S : Shots)
		{
			if (!S.bDone && S.ShotN > 0 && Sh->GetLastCard().N == S.ShotN)
			{
				FinishShot(S);
			}
			if (S.bMeasuring && Now - S.FireT > 0.9)
			{
				S.bMeasuring = false;
				UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>();
				S.DamagedAfter = D ? D->GetDamagedCount() : 0;
				S.DebrisAfter = D ? D->GetDebrisCount() : 0;
				const UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>();
				S.PartsAfter = Fx ? Fx->GetParticleCount() : 0;
				S.HitchMs = FMath::Max(0.0f, S.MaxFrameMs - S.BaseFrameMs);
				UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST hit %s | %s gun %s | %s | miss %.1f cm E %.0f J v %.0f m/s | frame max %.1f ms base %.1f ms hitch %.1f ms | damaged %d->%d debris %d->%d parts %d"),
				       S.Target >= 0 && Targets.IsValidIndex(S.Target) ? *Targets[S.Target].Name : TEXT("-"), *S.Label, *S.Gun, *S.Result, S.MissCm, S.EnergyJ, S.SpeedMs,
				       S.MaxFrameMs, S.BaseFrameMs, S.HitchMs, S.DamagedBefore, S.DamagedAfter, S.DebrisBefore, S.DebrisAfter, S.PartsAfter);
			}
		}
	}
	// step machine
	while (StepIdx < Steps.Num())
	{
		FStep& St = Steps[StepIdx];
		const double Since = Now - StepT0;
		if (Since < St.Wait)
		{
			break;
		}
		if (St.Cond && !St.Cond())
		{
			if (Since < St.Wait + 12.0)
			{
				break;
			}
			UE_LOG(LogBRDestTest, Warning, TEXT("BRDESTTEST step %d '%s' condition timed out"), StepIdx, *St.Label);
		}
		StepT0 = Now;
		++StepIdx;
		if (St.Fn)
		{
			TFunction<void()> Fn = St.Fn;   // the step may append steps (reallocation)
			Fn();
		}
		break;   // one step per frame: a screenshot shows the frame of the tick that requested it
	}
}

// ─── setup ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::Begin()
{
	UWorld* W = GetWorld();
	APlayerController* Pc = W->GetFirstPlayerController();
	FString Dir;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRDestOut="), Dir))
	{
		OutDir = Dir;
	}
	else
	{
		OutDir = FString::Printf(TEXT("C:/Users/confido_employee/ue_shots/destruction/run_%s"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
	}
	IFileManager::Get().MakeDirectory(*OutDir, true);
	FParse::Value(FCommandLine::Get(), TEXT("BRDestSuite="), Suite, false);
	FParse::Value(FCommandLine::Get(), TEXT("BRDestPerMat="), PerMat);
	FParse::Value(FCommandLine::Get(), TEXT("BRDestMaxDist="), MaxDistM);
	FParse::Value(FCommandLine::Get(), TEXT("BRDestTimeout="), TimeoutS);
	FParse::Value(FCommandLine::Get(), TEXT("ResX="), ResX);
	FString GunList = TEXT("p17,ar15,m700,m82");
	FParse::Value(FCommandLine::Get(), TEXT("BRDestGuns="), GunList, false);
	GunList.ParseIntoArray(Guns, TEXT(","));
	Suite = Suite.ToLower();
	APawn* Pawn = Pc ? Pc->GetPawn() : nullptr;
	if (Pawn)
	{
		BenchEye = Pawn->GetActorLocation() + FVector(0.0, 0.0, 60.0);
	}
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST begin suite=%s out=%s perMat=%d maxDist=%.0f m guns=%s bench eye %s"), *Suite, *OutDir, PerMat, MaxDistM, *GunList,
	       *BenchEye.ToString());
	// view: review camera instead of the player, no HUD / messages / motion blur, fixed light
	FActorSpawnParameters P;
	P.ObjectFlags = RF_Transient;
	Cam = W->SpawnActor<ACameraActor>(BenchEye, FRotator::ZeroRotator, P);
	if (Cam)
	{
		Cam->GetCameraComponent()->SetConstraintAspectRatio(false);
	}
	if (Pc)
	{
		Pc->ConsoleCommand(TEXT("r.MotionBlurQuality 0"));
		Pc->ConsoleCommand(TEXT("DisableAllScreenMessages"));
		FString ToD = TEXT("12.5");
		FParse::Value(FCommandLine::Get(), TEXT("BRDestToD="), ToD);
		if (ToD != TEXT("none"))
		{
			Pc->ConsoleCommand(FString::Printf(TEXT("br.tod %s now"), *ToD));
		}
		FString Extra;
		if (FParse::Value(FCommandLine::Get(), TEXT("BRDestCmd="), Extra, false))
		{
			TArray<FString> Cmds;
			Extra.ReplaceInline(TEXT("+"), TEXT(" "));   // -BRDestCmd=br.destfx.Log+1;r.Foo+2 (no spaces / quotes / pipes needed in a .bat)
			Extra.ReplaceInline(TEXT(";"), TEXT("|"));
			Extra.ParseIntoArray(Cmds, TEXT("|"));
			for (const FString& C : Cmds)
			{
				Pc->ConsoleCommand(C);
			}
		}
		if (AHUD* H = Pc->GetHUD())
		{
			H->bShowHUD = false;
		}
		if (Cam)
		{
			Pc->SetViewTarget(Cam);
		}
	}
	if (Pawn)
	{
		Pawn->SetActorHiddenInGame(true);
		Pawn->SetActorTickEnabled(false);   // the character drives Fx->ViewPixelRad from its own view; the harness sets it
	}
	if (UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>())
	{
		Sh->bDispersion = false;
	}
	// plan
	TArray<FString> SuiteList;
	Suite.ParseIntoArray(SuiteList, TEXT(","));   // several: -BRDestSuite=fx,spawn
	const bool bAll = SuiteList.Contains(TEXT("all"));
	auto In = [&SuiteList](const TCHAR* S) { return SuiteList.Contains(S); };
	const double T0 = FPlatformTime::Seconds();
	if (bAll || In(TEXT("dest")) || In(TEXT("fx")))
	{
		ScanDest();
	}
	const int32 NDest = Targets.Num();
	if (In(TEXT("fx")))
	{
		for (int32 I = 0; I < NDest; ++I)
		{
			if (Targets[I].Suite != TEXT("far"))
			{
				PlanFx(I);
			}
		}
	}
	if (bAll || In(TEXT("dest")))
	{
		for (int32 I = 0; I < NDest; ++I)
		{
			if (Targets[I].Suite != TEXT("far"))
			{
				PlanDest(I);
			}
		}
		PlanFar();
	}
	if (bAll || In(TEXT("boom")))
	{
		PlanBoom();
	}
	if (bAll || In(TEXT("water")))
	{
		PlanWater();
	}
	if (bAll || In(TEXT("spawn")))
	{
		PlanSpawn();
	}
	if (In(TEXT("bench")))
	{
		PlanBench();   // QA: BRDestructionTestBench.cpp (not part of "all": it resets the range between its cases)
	}
	PlanEnd();
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST planned %d targets, %d steps (scan %.0f ms)"), Targets.Num(), Steps.Num(), (FPlatformTime::Seconds() - T0) * 1000.0);
	WriteSummary(false);
}

bool UBRDestructionTestSubsystem::TraceTo(const FVector& From, const FVector& To, FHitResult& Hit) const
{
	const UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRDestTest), true);
	Q.bReturnFaceIndex = true;
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	for (const TObjectPtr<AActor>& A : Spawned)
	{
		Q.AddIgnoredActor(A);
	}
	return W->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Q);
}

bool UBRDestructionTestSubsystem::IsTargetHit(const FTarget& T, const FHitResult& Hit) const
{
	if (T.Comp.IsValid() && Hit.GetComponent() == T.Comp.Get() && (T.Item == INDEX_NONE || Hit.Item == T.Item))
	{
		return true;
	}
	if (!T.Comp.IsValid() && T.Actor.IsValid() && Hit.GetActor() == T.Actor.Get())
	{
		return true;
	}
	// the destruction replaced the original (instance / static mesh) by a dynamic mesh: follow it inside the original bounds
	const UPrimitiveComponent* C = Hit.GetComponent();
	return C && T.Box.IsValid && C->GetClass()->GetName().Contains(TEXT("DynamicMesh")) && T.Box.ExpandBy(10.0).IsInside(Hit.ImpactPoint);
}

EBRDestMat UBRDestructionTestSubsystem::Heuristic(const FString& NameIn) const
{
	const FString N = NameIn.ToLower();
	auto Has = [&N](std::initializer_list<const TCHAR*> Keys)
	{
		for (const TCHAR* K : Keys)
		{
			if (N.Contains(K))
			{
				return true;
			}
		}
		return false;
	};
	if (Has({TEXT("glass"), TEXT("window"), TEXT("bulb"), TEXT("fluorescent"), TEXT("bottle")})) return EBRDestMat::Glass;
	if (Has({TEXT("ceramic"), TEXT("plate_stack"), TEXT("pot"), TEXT("insulator"), TEXT("brick")})) return EBRDestMat::Ceramic;
	if (Has({TEXT("sandbag"), TEXT("cardboard"), TEXT("paper"), TEXT("trashbag"), TEXT("cement_bag"), TEXT("tarp"), TEXT("sack")})) return EBRDestMat::Soft;
	if (Has({TEXT("tyre"), TEXT("tire"), TEXT("rubber")})) return EBRDestMat::Rubber;
	if (Has({TEXT("plastic"), TEXT("monobloc"), TEXT("broom"), TEXT("ear_muff")})) return EBRDestMat::Plastic;
	if (Has({TEXT("concrete"), TEXT("jersey"), TEXT("barrier"), TEXT("cinder"), TEXT("slab")})) return EBRDestMat::Concrete;
	if (Has({TEXT("rock"), TEXT("boulder"), TEXT("stone"), TEXT("cliff")})) return EBRDestMat::Stone;
	if (Has({TEXT("tree"), TEXT("trunk"), TEXT("branch"), TEXT("broad_"), TEXT("fir_"), TEXT("pine"), TEXT("oak")})) return EBRDestMat::Foliage;
	if (Has({TEXT("target"), TEXT("plate"), TEXT("gong"), TEXT("i_beam"), TEXT("ibeam")})) return EBRDestMat::SteelPlate;
	if (Has({TEXT("barrel"), TEXT("drum"), TEXT("jerrycan"), TEXT("container"), TEXT("tin"), TEXT("toolbox"), TEXT("shelves"), TEXT("ammo"), TEXT("box"),
	         TEXT("sign"), TEXT("lamp"), TEXT("roof"), TEXT("corrug"), TEXT("metal"), TEXT("steel"), TEXT("pole"), TEXT("fence")})) return EBRDestMat::SheetMetal;
	if (Has({TEXT("pallet"), TEXT("wood"), TEXT("sleeper"), TEXT("lath"), TEXT("timber"), TEXT("plank"), TEXT("stool"), TEXT("bench"), TEXT("table"),
	         TEXT("board"), TEXT("crate"), TEXT("ladder")})) return EBRDestMat::Wood;
	return EBRDestMat::Soil;
}

void UBRDestructionTestSubsystem::ScanDest()
{
	UWorld* W = GetWorld();
	struct FCand
	{
		UPrimitiveComponent* C;
		int32 Item;
		FBox Box;
		FString Name;
		FString Mesh;
		float DistM;
		FVector Pivot;   // component / instance origin (trunk base of a tree)
	};
	TArray<FCand> Cands;
	int32 NComp = 0;
	FString Pick;
	FParse::Value(FCommandLine::Get(), TEXT("BRDestPick="), Pick, false);
	TArray<FString> Picks;
	Pick.ToLower().ParseIntoArray(Picks, TEXT(","));
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		UStaticMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->GetStaticMesh() || !C->IsVisible())
		{
			continue;
		}
		if (C->GetCollisionEnabled() == ECollisionEnabled::NoCollision || C->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block)
		{
			continue;
		}
		AActor* A = C->GetOwner();
		if (!A || A == Cam || A->ActorHasTag(TEXT("BRMelon")) || A->ActorHasTag(TEXT("BRExplosive")) || A->ActorHasTag(TEXT("BRLake")) || A->IsA<ALandscapeProxy>())
		{
			continue;
		}
		++NComp;
		const FString Mesh = C->GetStaticMesh()->GetName();
		const FString Name = FString::Printf(TEXT("%s.%s(%s)"), *A->GetName(), *C->GetName(), *Mesh);
		auto Consider = [&](const FBox& Box, int32 Item, const FVector& Pivot)
		{
			const FVector Ext = Box.GetExtent();
			const float MaxE = Ext.GetMax();
			const float MaxXY = FMath::Max(Ext.X, Ext.Y);
			const bool bTall = Ext.Z > 300.0f;
			if (MaxE < 4.0f || (MaxXY > 450.0f && !bTall) || MaxXY > 1200.0f || Ext.Z > 2000.0f)
			{
				return;
			}
			const float D = FVector::Dist2D(Box.GetCenter(), BenchEye) / 100.0f;
			if (D > MaxDistM || D < 2.0f)
			{
				return;
			}
			Cands.Add({C, Item, Box, Item == INDEX_NONE ? Name : FString::Printf(TEXT("%s#%d"), *Name, Item), Mesh, D, Pivot});
		};
		if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C))
		{
			const int32 Ni = Ism->GetInstanceCount();
			const FBox Mb = C->GetStaticMesh()->GetBoundingBox();
			// sample instances (HISMs hold thousands): nearest to the bench preferred by the scoring below
			const int32 Stride = FMath::Max(1, Ni / 48);
			for (int32 I = 0; I < Ni; I += Stride)
			{
				FTransform Xf;
				if (Ism->GetInstanceTransform(I, Xf, true))
				{
					Consider(Mb.TransformBy(Xf), I, Xf.GetLocation());
				}
			}
		}
		else
		{
			Consider(C->Bounds.GetBox(), INDEX_NONE, C->GetComponentLocation());
		}
	}
	Cands.Sort([](const FCand& A, const FCand& B) { return A.DistM < B.DistM; });
	if (Cands.Num() > 4000)
	{
		Cands.SetNum(4000);
	}
	// classify each candidate on a trace from the bench side (the material the substrate will use)
	struct FClassified
	{
		int32 Cand;
		EBRDestMat Mat;
		FHitResult Hit;
	};
	TArray<FClassified> Cl;
	int32 NSoil = 0, NHit = 0;
	for (int32 I = 0; I < Cands.Num(); ++I)
	{
		const FCand& C = Cands[I];
		FVector Ctr = C.Box.GetCenter();
		if (C.Box.GetExtent().Z > 150.0f)
		{
			Ctr.Z = C.Box.Min.Z + 120.0f;   // tall: trunk / post at chest height
			if (C.Box.GetExtent().Z > 300.0f && C.Box.IsInsideXY(C.Pivot))
			{
				Ctr.X = C.Pivot.X;              // trees: the trunk stands at the instance origin, not under the canopy centre
				Ctr.Y = C.Pivot.Y;
			}
		}
		const float R = FMath::Min(C.Box.GetExtent().Size(), 400.0);
		FVector D2 = Ctr - BenchEye;
		D2.Z = 0.0;
		D2 = D2.GetSafeNormal();
		if (D2.IsNearlyZero())
		{
			D2 = FVector::ForwardVector;
		}
		const FVector Dirs[] = {D2, -D2, FVector::CrossProduct(D2, FVector::UpVector), -FVector::CrossProduct(D2, FVector::UpVector), FVector(0, 0, -1)};
		for (const FVector& Dd : Dirs)
		{
			FHitResult H;
			FTarget Tmp;
			Tmp.Comp = C.C;
			Tmp.Item = C.Item;
			if (TraceTo(Ctr - Dd * (R + 200.0f), Ctr + Dd * R, H) && IsTargetHit(Tmp, H))
			{
				const EBRDestMat M = UBRDestructionSubsystem::Classify(H);
				Cl.Add({I, M, H});
				NSoil += M == EBRDestMat::Soil ? 1 : 0;
				++NHit;
				break;
			}
		}
	}
	bClassifyStub = NHit > 20 && NSoil == NHit;
	if (bClassifyStub)
	{
		Notes.Add(TEXT("UBRDestructionSubsystem::Classify returned Soil for every object (stub?): name heuristic used to pick targets"));
		for (FClassified& C : Cl)
		{
			C.Mat = Heuristic(Cands[C.Cand].Name);
		}
	}
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST scan: %d components, %d candidates, %d visible, classify stub %d"), NComp, Cands.Num(), NHit, bClassifyStub ? 1 : 0);
	// one FAR object for the scope view: 60-250 m from the bench, in the bench's line of sight, a material with visible ejecta
	{
		int32 BestFar = -1;
		float BestScore = -1e9f;
		for (int32 I = 0; I < Cl.Num(); ++I)
		{
			const FCand& Cd = Cands[Cl[I].Cand];
			const EBRDestMat M = Cl[I].Mat;
			if (Cd.DistM < 60.0f || Cd.DistM > 250.0f || !(M == EBRDestMat::Concrete || M == EBRDestMat::Soft || M == EBRDestMat::Wood || M == EBRDestMat::Stone))
			{
				continue;
			}
			const float E = Cd.Box.GetExtent().GetMax();
			if (E < 25.0f || E > 300.0f)
			{
				continue;
			}
			FHitResult H;
			FTarget Tmp;
			Tmp.Comp = Cd.C;
			Tmp.Item = Cd.Item;
			if (!TraceTo(BenchEye, Cd.Box.GetCenter(), H) || !IsTargetHit(Tmp, H))
			{
				continue;
			}
			const float Sc = -FMath::Abs(Cd.DistM - 120.0f) / 50.0f + (M == EBRDestMat::Concrete ? 1.0f : 0.0f);
			if (Sc > BestScore)
			{
				BestScore = Sc;
				BestFar = I;
			}
		}
		if (BestFar >= 0)
		{
			const FCand& Cd = Cands[Cl[BestFar].Cand];
			FTarget T;
			T.Comp = Cd.C;
			T.Actor = Cd.C->GetOwner();
			T.Item = Cd.Item;
			T.Name = Cd.Name;
			T.Suite = TEXT("far");
			T.Mat = Cl[BestFar].Mat;
			T.Box = Cd.Box;
			T.Center = T.Focus = Cd.Box.GetCenter();
			T.Radius = FMath::Min(Cd.Box.GetExtent().Size(), 300.0f);
			T.BenchDistM = Cd.DistM;
			T.CamPos = BenchEye;
			T.CamRot = (T.Center - BenchEye).Rotation();
			T.Muzzle = BenchEye + FVector(0, 0, -15.0f);
			T.Aim = T.Center;
			Targets.Add(T);
			UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST far target: %s %s at %.0f m"), MatStr(T.Mat), *T.Name, T.BenchDistM);
		}
	}
	// counts per material
	{
		TMap<int32, int32> Count;
		for (const FClassified& C : Cl)
		{
			Count.FindOrAdd(static_cast<int32>(C.Mat))++;
		}
		FString S;
		for (const TPair<int32, int32>& P : Count)
		{
			S += FString::Printf(TEXT("%s=%d "), MatStr(static_cast<EBRDestMat>(P.Key)), P.Value);
		}
		UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST materials: %s"), *S);
		Notes.Add(TEXT("materials: ") + S);
	}
	// pick: per material the best few (forced picks first), varied meshes, a good size, close to the bench, apart from each other
	TArray<int32> Order;
	for (int32 I = 0; I < Cl.Num(); ++I)
	{
		Order.Add(I);
	}
	auto Score = [&](const FClassified& C)
	{
		const FCand& Cd = Cands[C.Cand];
		const float E = Cd.Box.GetExtent().GetMax();
		float S = -Cd.DistM / 60.0f;
		S -= E < 15.0f ? (15.0f - E) / 10.0f : (E > 150.0f ? (E - 150.0f) / 150.0f : 0.0f);
		for (const FString& P : Picks)
		{
			if (Cd.Name.ToLower().Contains(P))
			{
				S += 100.0f;
			}
		}
		return S;
	};
	Order.Sort([&](int32 A, int32 B) { return Score(Cl[A]) > Score(Cl[B]); });
	TMap<int32, int32> Taken;
	TSet<FString> Meshes;
	TSet<FString> PicksUsed;
	for (int32 Oi : Order)
	{
		const FClassified& C = Cl[Oi];
		const FCand& Cd = Cands[C.Cand];
		int32& N = Taken.FindOrAdd(static_cast<int32>(C.Mat));
		const int32 Cap = C.Mat == EBRDestMat::Soil ? 1 : PerMat;
		FString PickKey;
		for (const FString& Pk : Picks)
		{
			if (PickKey.IsEmpty() && !PicksUsed.Contains(Pk) && Cd.Name.ToLower().Contains(Pk))
			{
				PickKey = Pk;
			}
		}
		const bool bForced = !PickKey.IsEmpty();
		if (N >= Cap && !bForced)
		{
			continue;
		}
		if (Meshes.Contains(Cd.Mesh) && !bForced)
		{
			continue;
		}
		bool bNear = false;
		for (const FTarget& T : Targets)
		{
			bNear |= FVector::Dist(T.Center, Cd.Box.GetCenter()) < 150.0f;
		}
		if (bNear && !bForced)
		{
			continue;
		}
		FTarget T;
		T.Comp = Cd.C;
		T.Actor = Cd.C->GetOwner();
		T.Item = Cd.Item;
		T.Name = Cd.Name;
		T.Suite = TEXT("dest");
		T.Mat = C.Mat;
		T.Box = Cd.Box;
		T.Center = Cd.Box.GetCenter();
		T.Focus = T.Center;
		T.Radius = FMath::Min(Cd.Box.GetExtent().Size(), 300.0f);
		if (Cd.Box.GetExtent().Z > 150.0f)
		{
			T.Focus.Z = Cd.Box.Min.Z + 120.0f;
			if (Cd.Box.GetExtent().Z > 300.0f && Cd.Box.IsInsideXY(Cd.Pivot))
			{
				T.Focus.X = Cd.Pivot.X;
				T.Focus.Y = Cd.Pivot.Y;
			}
			T.Radius = FMath::Min(T.Radius, FMath::Max(Cd.Box.GetExtent().X, Cd.Box.GetExtent().Y) + 60.0f);
			T.Radius = FMath::Clamp(T.Radius, 40.0f, 150.0f);
		}
		T.BenchDistM = Cd.DistM;
		if (!FindView(T, 55.0f, 0.55f))
		{
			continue;
		}
		Targets.Add(T);
		Meshes.Add(Cd.Mesh);
		if (bForced)
		{
			PicksUsed.Add(PickKey);
		}
		++N;
		UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST target %d: %s %s at %.0f m, r %.0f cm, cam %s"), Targets.Num() - 1, MatStr(T.Mat), *T.Name, T.BenchDistM, T.Radius,
		       *T.CamPos.ToString());
	}
}

void UBRDestructionTestSubsystem::ScanTagged(FName Tag, const FString& InSuite, int32 Max)
{
	UWorld* W = GetWorld();
	TArray<AActor*> Found;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		if (It->ActorHasTag(Tag))
		{
			Found.Add(*It);
		}
	}
	Found.Sort([this](const AActor& A, const AActor& B) { return FVector::Dist(A.GetActorLocation(), BenchEye) < FVector::Dist(B.GetActorLocation(), BenchEye); });
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST %d actors tagged %s"), Found.Num(), *Tag.ToString());
	Notes.Add(FString::Printf(TEXT("%d actors tagged %s"), Found.Num(), *Tag.ToString()));
	int32 N = 0;
	for (AActor* A : Found)
	{
		if (N >= Max)
		{
			break;
		}
		FTarget T;
		T.Actor = A;
		T.Name = A->GetName();
		T.Suite = InSuite;
		FVector O, E;
		A->GetActorBounds(true, O, E, false);
		T.Box = FBox(O - E, O + E);
		T.Center = O;
		T.Focus = O;
		T.Radius = FMath::Clamp(static_cast<float>(E.Size()), 10.0f, 300.0f);
		T.BenchDistM = FVector::Dist2D(O, BenchEye) / 100.0f;
		const bool bBoom = Tag == FName(TEXT("BRExplosive"));
		if (!FindView(T, bBoom ? 70.0f : 50.0f, bBoom ? 0.12f : 0.45f))
		{
			UE_LOG(LogBRDestTest, Warning, TEXT("BRDESTTEST no clear view of %s"), *T.Name);
			continue;
		}
		Targets.Add(T);
		++N;
	}
}

bool UBRDestructionTestSubsystem::FindView(FTarget& T, float HFov, float Fill) const
{
	// distance so the object spans ~Fill of the frame width; try the bench side first, then around
	const float Half = FMath::DegreesToRadians(HFov * 0.5f);
	const float D = FMath::Clamp(T.Radius / (FMath::Tan(Half) * Fill), 160.0f, 3000.0f);
	if (T.Focus.IsZero())
	{
		T.Focus = T.Center;
	}
	FVector D2 = T.Focus - BenchEye;
	D2.Z = 0.0;
	D2 = D2.GetSafeNormal();
	if (D2.IsNearlyZero())
	{
		D2 = FVector::ForwardVector;
	}
	const float Yaws[] = {0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f};
	const float Pitches[] = {-14.0f, -28.0f, -5.0f};
	const UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRDestTestView), true);
	for (float Pitch : Pitches)
	{
		for (float Yaw : Yaws)
		{
			const FVector Vd = FRotator(Pitch, D2.Rotation().Yaw + Yaw, 0.0f).Vector();
			const FVector P = T.Focus - Vd * D;
			// not inside anything, not under the ground, sees the object first
			if (W->OverlapBlockingTestByChannel(P, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(20.0f), Q))
			{
				continue;
			}
			FHitResult Up;
			if (TraceTo(P, P + FVector(0, 0, 20000.0f), Up) && Up.GetActor() && Up.GetActor()->IsA<ALandscapeProxy>())
			{
				continue;
			}
			FHitResult H;
			if (!TraceTo(P, T.Focus + Vd * T.Radius, H) || !IsTargetHit(T, H))
			{
				continue;
			}
			T.CamPos = P;
			T.CamRot = Vd.Rotation();
			T.Fov = HFov;
			T.Aim = H.ImpactPoint;
			T.AimN = H.ImpactNormal;
			// the shooter stands 40-70 degrees off the camera axis, ~6 m away: the plume / ejecta are seen in profile
			T.Muzzle = P + FVector(0, 0, -10.0f);
			const float Sides[] = {45.0f, -45.0f, 65.0f, -65.0f, 30.0f, -30.0f};
			for (float Sd : Sides)
			{
				const FVector Sv = FRotator(-8.0f, Vd.Rotation().Yaw + Sd, 0.0f).Vector();
				const FVector M = H.ImpactPoint - Sv * FMath::Max(600.0f, D);
				FHitResult Hs;
				if (TraceTo(M, H.ImpactPoint + Sv * 5.0f, Hs) && IsTargetHit(T, Hs) && FVector::Dist(Hs.ImpactPoint, H.ImpactPoint) < FMath::Max(25.0f, T.Radius * 0.5f) &&
				    !W->OverlapBlockingTestByChannel(M, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeSphere(10.0f), Q))
				{
					T.Muzzle = M;
					break;
				}
			}
			return true;
		}
	}
	return false;
}

// ─── camera / shots ─────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::SetCamera(const FVector& Pos, const FRotator& Rot, float HFov)
{
	if (!Cam)
	{
		return;
	}
	Cam->SetActorLocationAndRotation(Pos, Rot);
	Cam->GetCameraComponent()->SetFieldOfView(HFov);
	CamHFov = HFov;
	if (UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		Fx->ViewPixelRad = FMath::DegreesToRadians(HFov) / FMath::Max(ResX, 320);
	}
	if (APlayerController* Pc = GetWorld()->GetFirstPlayerController())
	{
		if (Pc->GetViewTarget() != Cam)
		{
			Pc->SetViewTarget(Cam);
		}
	}
}

void UBRDestructionTestSubsystem::Screenshot(const FString& Name, int32 Target)
{
	const FString File = Out(Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(File, false, false);
	bShotThisFrame = true;
	bBenchShotFrame = true;
	Stills.Add(FString::Printf(TEXT("{\"file\": \"%s\", \"target\": %d, \"t\": %.3f}"), *Js(Name + TEXT(".png")), Target, GetWorld()->GetTimeSeconds()));
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST screenshot %s"), *File);
}

FVector UBRDestructionTestSubsystem::AimOnTarget(const FTarget& T, int32 K) const
{
	// spread the shots over the visible face (different holes), each re-traced onto the surface
	static const FVector2D Off[] = {{0.0, 0.0}, {0.28, 0.12}, {-0.26, -0.1}, {0.06, -0.28}, {-0.12, 0.25}, {0.3, -0.22}};
	const FVector2D O = Off[K % UE_ARRAY_COUNT(Off)];
	const FVector F = T.CamRot.Vector();
	const FVector R = FVector::CrossProduct(FVector::UpVector, F).GetSafeNormal();
	const FVector U = FVector::CrossProduct(F, R);
	const float Rr = FMath::Min(T.Radius, 120.0f) * 0.8f;
	const FVector Goal = T.Aim + R * (O.X * Rr) + U * (O.Y * Rr);
	FHitResult H;
	if (TraceTo(T.CamPos, T.CamPos + (Goal - T.CamPos) * 1.5f, H) && IsTargetHit(T, H))
	{
		return H.ImpactPoint;
	}
	return T.Aim;
}

bool UBRDestructionTestSubsystem::ShotPoint(const FTarget& T, const FVector& Goal, FVector& OutP, FVector& OutN) const
{
	FHitResult H;
	const FVector D = (Goal - T.Muzzle).GetSafeNormal();
	if (TraceTo(T.Muzzle, Goal + D * 30.0f, H) && IsTargetHit(T, H))
	{
		OutP = H.ImpactPoint;
		OutN = H.ImpactNormal;
		return true;
	}
	OutP = Goal;
	OutN = -D;
	return false;
}

int32 UBRDestructionTestSubsystem::FireAt(int32 Ti, const FString& Gun, const FVector& Muzzle, const FVector& Point, const FString& Label)
{
	UWorld* W = GetWorld();
	UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>();
	if (!Sh)
	{
		return -1;
	}
	FShotLog S;
	S.Target = Ti;
	S.Label = Label;
	S.Gun = Gun;
	S.From = Muzzle;
	S.To = Point;
	FBRShotRequest R;
	R.GunId = FName(*Gun);
	R.GunName = Gun;
	R.MuzzleCm = Muzzle;
	R.Dir = (Point - Muzzle).GetSafeNormal();
	R.EyeCm = Muzzle;
	R.AimF = R.Dir;
	R.AimR = FVector::CrossProduct(FVector::UpVector, R.Dir).GetSafeNormal();
	if (R.AimR.IsNearlyZero())
	{
		R.AimR = FVector::RightVector;
	}
	R.AimU = FVector::CrossProduct(R.Dir, R.AimR);
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		R.Shooter = Pc->GetPawn();
	}
	UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>();
	S.DamagedBefore = D ? D->GetDamagedCount() : 0;
	S.DebrisBefore = D ? D->GetDebrisCount() : 0;
	// baseline frame time: median of the recent frames
	TArray<float> Fm = FrameMs;
	Fm.Sort();
	S.BaseFrameMs = Fm.Num() > 0 ? Fm[Fm.Num() / 2] : 0.0f;
	S.FireT = W->GetTimeSeconds();
	S.ShotN = Sh->Fire(R);
	S.bMeasuring = true;
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST fire #%d %s %s from %s at %s (%.1f m)"), S.ShotN, *Gun, *Label, *Muzzle.ToString(), *Point.ToString(),
	       FVector::Dist(Muzzle, Point) / 100.0f);
	return Shots.Add(S);
}

void UBRDestructionTestSubsystem::FinishShot(FShotLog& S)
{
	S.bDone = true;
	UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>();
	if (!Sh)
	{
		return;
	}
	const FBRShotCard& C = Sh->GetLastCard();
	if (C.N != S.ShotN)
	{
		return;
	}
	S.Result = C.Result;
	S.Impact = C.ImpactCm;
	S.EnergyJ = C.EnergyJ;
	S.SpeedMs = C.ImpactVelMs;
	S.TofS = C.TofS;
	S.MissCm = FVector::Dist(C.ImpactCm, S.To);
}

// ─── suites ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::PlanDest(int32 Ti)
{
	const FTarget& T = Targets[Ti];
	const FString Base = FString::Printf(TEXT("d%02d_%s"), Ti, MatStr(T.Mat));
	auto InFlight = [this]() { const UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>(); return !Sh || Sh->GetBulletsInFlight() == 0; };
	At(0.2f, [this, Ti]() { const FTarget& T = Targets[Ti]; SetCamera(T.CamPos, T.CamRot, T.Fov); }, Base + TEXT(" camera"));
	At(2.6f, [this, Ti, Base]() { Screenshot(Base + TEXT("_0before"), Ti); });
	int32 K = 0;
	for (const FString& Gun : Guns)
	{
		const int32 Kk = K++;
		At(0.3f, [this, Ti, Gun, Kk]()
		{
			const FTarget& T = Targets[Ti];
			FVector P, Nn;
			ShotPoint(T, AimOnTarget(T, Kk), P, Nn);
			FireAt(Ti, Gun, T.Muzzle, P, FString::Printf(TEXT("shot%d"), Kk + 1));
		});
		AtWhen(0.0f, InFlight, []() {}, TEXT("bullet lands"));
		At(0.06f, [this, Ti, Base, Gun, Kk]() { Screenshot(FString::Printf(TEXT("%s_%d%s_during"), *Base, Kk + 1, *Gun), Ti); });
		At(1.3f, [this, Ti, Base, Gun, Kk]() { Screenshot(FString::Printf(TEXT("%s_%d%s_after"), *Base, Kk + 1, *Gun), Ti); });
	}
	// accumulation: a 5-round 5.56 string into the same spot
	if (T.Mat != EBRDestMat::Soil && T.Mat != EBRDestMat::Glass)
	{
		for (int32 B = 0; B < 5; ++B)
		{
			At(B == 0 ? 0.3f : 0.12f, [this, Ti, B]()
			{
				const FTarget& T = Targets[Ti];
				FVector P, Nn;
				ShotPoint(T, AimOnTarget(T, 4), P, Nn);
				FireAt(Ti, TEXT("ar15"), T.Muzzle, P, FString::Printf(TEXT("burst%d"), B + 1));
			});
		}
		At(0.1f, [this, Ti, Base]() { Screenshot(Base + TEXT("_5burst_during"), Ti); });
	}
	At(4.0f, [this, Ti, Base]() { Screenshot(Base + TEXT("_9late"), Ti); });
	At(0.05f, [this, Ti]() { WriteSummary(false); });
}

void UBRDestructionTestSubsystem::PlanFx(int32 Ti)
{
	// the FX functions alone, on the real surfaces: entry + exit for each gun, then a break and debris contacts
	const FTarget& T0 = Targets[Ti];
	const FString Base = FString::Printf(TEXT("f%02d_%s"), Ti, MatStr(T0.Mat));
	At(0.2f, [this, Ti]() { const FTarget& T = Targets[Ti]; SetCamera(T.CamPos, T.CamRot, T.Fov); });
	At(2.6f, [this, Ti, Base]() { Screenshot(Base + TEXT("_0before"), Ti); });
	for (int32 G = 0; G < UE_ARRAY_COUNT(GBullets); ++G)
	{
		At(0.2f, [this, Ti, G]()
		{
			const FTarget& T = Targets[Ti];
			const FGunBullet& B = GBullets[G];
			FVector P, Nn;
			ShotPoint(T, AimOnTarget(T, G), P, Nn);
			const FVector Dir = (P - T.Muzzle).GetSafeNormal();
			FBRDestHit Hit;
			Hit.PointCm = P;
			Hit.Normal = Nn;
			Hit.Dir = Dir;
			Hit.SpeedMs = B.Speed;
			Hit.MassKg = B.Mass;
			Hit.DiameterM = B.Dia;
			Hit.EnergyJ = 0.5f * B.Mass * B.Speed * B.Speed;
			FBRPenetration Pen;
			const bool bThin = T.Mat != EBRDestMat::Concrete && T.Mat != EBRDestMat::Stone && T.Mat != EBRDestMat::SteelPlate && T.Mat != EBRDestMat::Soil;
			Pen.bPerforates = bThin;
			Pen.DepositedJ = bThin ? Hit.EnergyJ * 0.25f : Hit.EnergyJ;
			Pen.EntryRadiusCm = B.Dia * 100.0f * (T.Mat == EBRDestMat::Concrete || T.Mat == EBRDestMat::Stone ? 2.5f : 0.6f) * FMath::Pow(Hit.EnergyJ / 1500.0f, 0.33f);
			Pen.ExitRadiusCm = Pen.EntryRadiusCm * 2.2f;
			const float Dist = FVector::Dist(T.Muzzle, P) / 100.0f;
			BRDestFx::Impact(GetWorld(), T.Mat, Hit, Pen, false, Dist);
			if (bThin)
			{
				// exit face: trace back from beyond the object
				FHitResult Ex;
				const FVector Far = P + Dir * (T.Radius * 2.0f + 50.0f);
				if (TraceTo(Far, P, Ex) && IsTargetHit(T, Ex))
				{
					FBRDestHit X = Hit;
					X.PointCm = Ex.ImpactPoint;
					X.Normal = Ex.ImpactNormal;
					X.EnergyJ *= 0.6f;
					X.SpeedMs *= 0.77f;
					BRDestFx::Impact(GetWorld(), T.Mat, X, Pen, true, Dist);
				}
			}
			UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST fx impact %s %s E %.0f J"), MatStr(T.Mat), B.Id, Hit.EnergyJ);
		});
		At(0.07f, [this, Ti, Base, G]() { Screenshot(FString::Printf(TEXT("%s_%d%s_during"), *Base, G + 1, GBullets[G].Id), Ti); });
		At(1.2f, [this, Ti, Base, G]() { Screenshot(FString::Printf(TEXT("%s_%d%s_after"), *Base, G + 1, GBullets[G].Id), Ti); });
	}
	At(0.3f, [this, Ti]()
	{
		const FTarget& T = Targets[Ti];
		BRDestFx::Break(GetWorld(), T.Mat, T.Center, T.Radius);
		for (int32 I = 0; I < 6; ++I)
		{
			BRDestFx::DebrisContact(GetWorld(), T.Mat, T.Center + FMath::VRand() * T.Radius * 0.5f, 3.0f + I, 10.0f + 5.0f * I);
		}
	});
	At(0.1f, [this, Ti, Base]() { Screenshot(Base + TEXT("_6break_during"), Ti); });
	At(1.5f, [this, Ti, Base]() { Screenshot(Base + TEXT("_7break_after"), Ti); });
	At(4.0f, [this, Ti, Base]() { Screenshot(Base + TEXT("_9late"), Ti); });
}

void UBRDestructionTestSubsystem::PlanFar()
{
	// scope-like view from the bench of the farthest suitable target (readability of chips / dust at range)
	int32 Best = -1;
	for (int32 I = 0; I < Targets.Num(); ++I)
	{
		const FTarget& T = Targets[I];
		if ((T.Suite != TEXT("dest") && T.Suite != TEXT("far")) || T.BenchDistM < 40.0f)
		{
			continue;
		}
		if (T.Suite == TEXT("far"))
		{
			Best = I;   // the dedicated far pick wins
			break;
		}
		FHitResult H;
		if (!TraceTo(BenchEye, T.Center, H) || !IsTargetHit(T, H))
		{
			continue;
		}
		if (Best < 0 || T.BenchDistM > Targets[Best].BenchDistM)
		{
			Best = I;
		}
	}
	if (Best < 0)
	{
		Notes.Add(TEXT("far view: no target >= 40 m visible from the bench"));
		return;
	}
	const FString Base = FString::Printf(TEXT("z%02d_far_%s"), Best, MatStr(Targets[Best].Mat));
	At(0.2f, [this, Best]()
	{
		const FTarget& T = Targets[Best];
		const float Dist = FVector::Dist(BenchEye, T.Center);
		const float HFov = FMath::Clamp(FMath::RadiansToDegrees(2.0f * FMath::Atan(T.Radius * 4.0f / Dist)), 1.0f, 30.0f);
		SetCamera(BenchEye, (T.Center - BenchEye).Rotation(), HFov);
	});
	At(2.6f, [this, Best, Base]() { Screenshot(Base + TEXT("_0before"), Best); });
	for (const TCHAR* Gun : {TEXT("m700"), TEXT("m82")})
	{
		const FString G(Gun);
		At(0.2f, [this, Best, G]()
		{
			FHitResult H;
			const FTarget& T = Targets[Best];
			const FVector P = TraceTo(BenchEye, T.Center + (T.Center - BenchEye).GetSafeNormal() * 50.0f, H) ? FVector(H.ImpactPoint) : T.Center;
			FireAt(Best, G, BenchEye + FVector(0, 0, -15.0f), P, TEXT("far"));
		});
		AtWhen(0.0f, [this]() { const UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>(); return !Sh || Sh->GetBulletsInFlight() == 0; }, []() {});
		At(0.06f, [this, Best, Base, G]() { Screenshot(FString::Printf(TEXT("%s_%s_during"), *Base, *G), Best); });
		At(1.2f, [this, Best, Base, G]() { Screenshot(FString::Printf(TEXT("%s_%s_after"), *Base, *G), Best); });
	}
}

void UBRDestructionTestSubsystem::PlanBoom()
{
	const int32 First = Targets.Num();
	ScanTagged(TEXT("BRExplosive"), TEXT("boom"), 2);
	const int32 NEx = Targets.Num();
	ScanTagged(TEXT("BRMelon"), TEXT("melon"), 3);
	auto InFlight = [this]() { const UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>(); return !Sh || Sh->GetBulletsInFlight() == 0; };
	for (int32 Ti = First; Ti < Targets.Num(); ++Ti)
	{
		const bool bEx = Ti < NEx;
		const FString Base = FString::Printf(TEXT("%s%02d"), bEx ? TEXT("b") : TEXT("m"), Ti);
		At(0.2f, [this, Ti]() { const FTarget& T = Targets[Ti]; SetCamera(T.CamPos, T.CamRot, T.Fov); });
		At(2.6f, [this, Ti, Base]() { Screenshot(Base + TEXT("_0before"), Ti); });
		// explosives: a 9 mm first (must not detonate a binary target), then a .308; melons: one gun each
		TArray<FString> G;
		if (bEx)
		{
			G = {TEXT("p17"), TEXT("m700")};
		}
		else
		{
			static const TCHAR* MG[] = {TEXT("p17"), TEXT("ar15"), TEXT("m82")};
			G = {MG[(Ti - NEx) % 3]};
		}
		for (int32 K = 0; K < G.Num(); ++K)
		{
			const FString Gun = G[K];
			At(0.3f, [this, Ti, Gun, K, bEx]()
			{
				const FTarget& T = Targets[Ti];
				// shoot from the bench side, a few metres from the target (realistic energy, clear line)
				FVector D = (T.Center - BenchEye);
				D.Z = 0.0;
				D = D.GetSafeNormal();
				const FVector M = T.Center - D * (bEx ? 1500.0f : 600.0f) + FVector(0, 0, 40.0f);
				FHitResult H;
				const FVector P = TraceTo(M, T.Center + (T.Center - M).GetSafeNormal() * 100.0f, H) && IsTargetHit(T, H) ? FVector(H.ImpactPoint) : T.Center;
				FireAt(Ti, Gun, M, P, FString::Printf(TEXT("shot%d"), K + 1));
			});
			AtWhen(0.0f, InFlight, []() {});
			const float Ts[] = {0.02f, 0.08f, 0.25f, 0.8f, 2.5f};
			const int32 NT = bEx ? 5 : 4;
			for (int32 J = 0; J < NT; ++J)
			{
				const float Prev = J == 0 ? 0.0f : Ts[J - 1];
				At(Ts[J] - Prev, [this, Ti, Base, Gun, K, J, Ts]() { Screenshot(FString::Printf(TEXT("%s_%d%s_t%03d"), *Base, K + 1, *Gun, FMath::RoundToInt(Ts[J] * 100.0f)), Ti); });
			}
		}
		At(0.05f, [this]() { WriteSummary(false); });
	}
	// a free blast next to a structure: UBRBoomSubsystem::Explode -> ApplyBlast (destruction) + water + FX
	int32 Near = -1;
	for (int32 I = 0; I < First; ++I)
	{
		if (Targets[I].Mat == EBRDestMat::Concrete || Targets[I].Mat == EBRDestMat::Wood || Targets[I].Mat == EBRDestMat::Soft)
		{
			Near = I;
			break;
		}
	}
	if (Near >= 0)
	{
		At(0.2f, [this, Near]()
		{
			// 15-25 m from the charge, 2-4 m up, clear line of sight to it (try around the circle, bench side first)
			const FTarget& T = Targets[Near];
			FVector D2 = T.Center - BenchEye;
			D2.Z = 0.0;
			D2 = D2.GetSafeNormal();
			FVector Best = T.Center - D2 * 2000.0f + FVector(0, 0, 300.0f);
			bool bFound = false;
			for (float Dist : {2000.0f, 1500.0f, 2500.0f})
			{
				for (float Yaw : {0.0f, 40.0f, -40.0f, 80.0f, -80.0f, 130.0f, -130.0f, 180.0f})
				{
					const FVector P = T.Center - FRotator(0.0f, D2.Rotation().Yaw + Yaw, 0.0f).Vector() * Dist + FVector(0, 0, 250.0f);
					FHitResult H;
					if (!TraceTo(P, T.Center + FVector(0, 0, 50.0f), H) || H.Distance > Dist * 0.95f || IsTargetHit(T, H))
					{
						FHitResult Up;
						if (!(TraceTo(P, P + FVector(0, 0, 20000.0f), Up) && Up.GetActor() && Up.GetActor()->IsA<ALandscapeProxy>()))
						{
							Best = P;
							bFound = true;
							break;
						}
					}
				}
				if (bFound)
				{
					break;
				}
			}
			SetCamera(Best, (T.Center + FVector(0, 0, 80.0f) - Best).Rotation(), 65.0f);
		});
		At(2.6f, [this, Near]() { Screenshot(TEXT("x00_blast_0before"), Near); });
		At(0.2f, [this, Near]()
		{
			const FTarget& T = Targets[Near];
			FHitResult G;
			FVector P = T.Center + (T.CamPos - T.Center).GetSafeNormal2D() * 250.0f;
			if (TraceTo(P + FVector(0, 0, 60.0f), P - FVector(0, 0, 2000.0f), G))   // from the object's height: not onto a roof above
			{
				P = G.ImpactPoint + FVector(0, 0, 10.0f);
			}
			if (UBRBoomSubsystem* B = GetWorld()->GetSubsystem<UBRBoomSubsystem>())
			{
				UBRDestructionSubsystem* D = GetWorld()->GetSubsystem<UBRDestructionSubsystem>();
				const double T0 = FPlatformTime::Seconds();
				const int32 Db = D ? D->GetDebrisCount() : 0;
				B->Explode(P, 0.5f);
				UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST explode 0.5 kg at %s: %.1f ms, debris %d -> %d"), *P.ToString(), (FPlatformTime::Seconds() - T0) * 1000.0, Db,
				       D ? D->GetDebrisCount() : 0);
				Notes.Add(FString::Printf(TEXT("Explode(0.5 kg) next to %s took %.1f ms"), *T.Name, (FPlatformTime::Seconds() - T0) * 1000.0));
			}
		});
		At(0.03f, [this, Near]() { Screenshot(TEXT("x00_blast_t003"), Near); });
		At(0.12f, [this, Near]() { Screenshot(TEXT("x00_blast_t015"), Near); });
		At(0.5f, [this, Near]() { Screenshot(TEXT("x00_blast_t065"), Near); });
		At(2.0f, [this, Near]() { Screenshot(TEXT("x00_blast_t265"), Near); });
		At(5.0f, [this, Near]() { Screenshot(TEXT("x00_blast_t765"), Near); });
	}
}

void UBRDestructionTestSubsystem::PlanWater()
{
	UWorld* W = GetWorld();
	AActor* Lake = nullptr;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		if (It->ActorHasTag(TEXT("BRLake")))
		{
			Lake = *It;
			break;
		}
	}
	UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>();
	if (!Lake || !Wa)
	{
		Notes.Add(TEXT("water: no actor tagged BRLake"));
		UE_LOG(LogBRDestTest, Warning, TEXT("BRDESTTEST water: no actor tagged BRLake"));
		return;
	}
	FVector O, E;
	Lake->GetActorBounds(false, O, E, false);
	float Zs = O.Z + E.Z;
	Wa->GetSurfaceHeight(O, Zs);
	FVector D2 = O - BenchEye;
	D2.Z = 0.0;
	D2 = D2.GetSafeNormal();
	const FVector Rt = FVector::CrossProduct(FVector::UpVector, D2);
	// the near shore: walk from the centre towards the bench until there is no water
	FVector Shore = O;
	for (float S = 0.0f; S < E.Size2D() * 1.5f; S += 100.0f)
	{
		float Z;
		const FVector P = O - D2 * S;
		if (!Wa->GetSurfaceHeight(P, Z))
		{
			Shore = P;
			break;
		}
	}
	FHitResult G;
	FVector CamP = Shore - D2 * 300.0f;
	if (TraceTo(CamP + FVector(0, 0, 5000.0f), CamP - FVector(0, 0, 5000.0f), G))
	{
		CamP.Z = FMath::Max(G.ImpactPoint.Z + 170.0f, Zs + 150.0f);
	}
	else
	{
		CamP.Z = Zs + 200.0f;
	}
	const FVector T1(Shore.X + D2.X * 900.0f, Shore.Y + D2.Y * 900.0f, Zs);
	const FVector T2(Shore.X + D2.X * 3500.0f, Shore.Y + D2.Y * 3500.0f, Zs);
	FTarget T;
	T.Actor = Lake;
	T.Name = Lake->GetName();
	T.Suite = TEXT("water");
	T.Center = T1;
	T.CamPos = CamP;
	T.CamRot = (T1 + FVector(0, 0, 60.0f) - CamP).Rotation();
	T.Fov = 60.0f;
	const int32 Ti = Targets.Add(T);
	Notes.Add(FString::Printf(TEXT("lake %s centre %s ext %s surface z %.0f, camera %s"), *Lake->GetName(), *O.ToString(), *E.ToString(), Zs, *CamP.ToString()));
	auto InFlight = [this]() { const UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>(); return !Sh || Sh->GetBulletsInFlight() == 0; };
	At(0.2f, [this, Ti]() { const FTarget& T = Targets[Ti]; SetCamera(T.CamPos, T.CamRot, T.Fov); });
	At(2.6f, [this, Ti]() { Screenshot(TEXT("w00_0before"), Ti); });
	struct FWShot { const TCHAR* Gun; const TCHAR* Name; int32 Mode; };
	const FWShot WS[] = {{TEXT("p17"), TEXT("steep"), 0}, {TEXT("m82"), TEXT("steep"), 0}, {TEXT("ar15"), TEXT("medium"), 1}, {TEXT("ar15"), TEXT("grazing"), 2},
	                     {TEXT("m700"), TEXT("grazing"), 2}};
	int32 K = 0;
	for (const FWShot& S : WS)
	{
		const int32 Kk = K++;
		const FString Gun(S.Gun), Nm(S.Name);
		const int32 Mode = S.Mode;
		At(0.3f, [this, Ti, Gun, Nm, Mode, T1, T2, D2, Rt, Kk]()
		{
			const FTarget& T = Targets[Ti];
			FVector P, M;
			const FVector Side = Rt * ((Kk % 2) ? 120.0f : -120.0f);
			if (Mode == 0)
			{
				P = T1 + Side;
				M = P - FRotator(-60.0f, D2.Rotation().Yaw, 0.0f).Vector() * 600.0f;
			}
			else if (Mode == 1)
			{
				P = T1 + Side + D2 * 300.0f;
				M = T.CamPos + Rt * 40.0f;
			}
			else
			{
				P = T2 + Side;
				M = FVector(T.CamPos.X, T.CamPos.Y, P.Z + 120.0f) + Rt * 40.0f;
			}
			const float Angle = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp((M.Z - P.Z) / FVector::Dist(M, P), -1.0f, 1.0f)));
			FireAt(Ti, Gun, M, P, FString::Printf(TEXT("%s %.1f deg"), *Nm, Angle));
		});
		AtWhen(0.0f, InFlight, []() {});
		const float Ts[] = {0.03f, 0.15f, 0.5f, 2.0f};
		for (int32 J = 0; J < 4; ++J)
		{
			const float Prev = J == 0 ? 0.0f : Ts[J - 1];
			At(Ts[J] - Prev, [this, Ti, Gun, Nm, Kk, J, Ts]() { Screenshot(FString::Printf(TEXT("w00_%d%s_%s_t%03d"), Kk + 1, *Gun, *Nm, FMath::RoundToInt(Ts[J] * 100.0f)), Ti); });
		}
	}
	// debris falling in: a wooden plank (floats, rel. density 0.6) and a steel block (sinks, 7.8)
	At(0.3f, [this, Ti, T1, Rt]()
	{
		UWorld* W = GetWorld();
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>();
		if (!Cube || !Wa)
		{
			return;
		}
		struct FDrop { FVector Scale; float Rel; FVector Off; };
		const FDrop Drops[] = {{FVector(1.2, 0.2, 0.05), 0.6f, Rt * -80.0f}, {FVector(0.15, 0.15, 0.15), 7.8f, Rt * 80.0f}};
		for (const FDrop& Dr : Drops)
		{
			FActorSpawnParameters P;
			P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AStaticMeshActor* A = W->SpawnActor<AStaticMeshActor>(T1 + Dr.Off + FVector(0, 0, 250.0f), FRotator(10.0f, 30.0f, 5.0f), P);
			if (!A)
			{
				continue;
			}
			UStaticMeshComponent* C = A->GetStaticMeshComponent();
			C->SetMobility(EComponentMobility::Movable);
			C->SetStaticMesh(Cube);
			A->SetActorScale3D(Dr.Scale);
			C->SetCollisionProfileName(TEXT("PhysicsActor"));
			C->SetSimulatePhysics(true);
			const float Vol = Dr.Scale.X * Dr.Scale.Y * Dr.Scale.Z;   // m^3 (cube = 1 m)
			C->SetMassOverrideInKg(NAME_None, Vol * 1000.0f * Dr.Rel, true);
			Wa->RegisterFloater(C, Dr.Rel);
			Spawned.Add(A);
		}
		UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST water: dropped %d bodies"), Spawned.Num());
	});
	const float Td[] = {0.65f, 1.2f, 4.0f, 9.0f};
	for (int32 J = 0; J < 4; ++J)
	{
		const float Prev = J == 0 ? 0.0f : Td[J - 1];
		At(Td[J] - Prev, [this, Ti, J, Td, Zs]()
		{
			Screenshot(FString::Printf(TEXT("w00_9drop_t%03d"), FMath::RoundToInt(Td[J] * 100.0f)), Ti);
			for (const TObjectPtr<AActor>& A : Spawned)
			{
				if (A)
				{
					const FString S = FString::Printf(TEXT("drop t=%.2f %s z-surface %.1f cm vz %.1f"), Td[J], *A->GetActorScale3D().ToString(), A->GetActorLocation().Z - Zs,
					                                  A->GetVelocity().Z);
					UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST %s"), *S);
					Notes.Add(S);
				}
			}
		});
	}
}

bool UBRDestructionTestSubsystem::FindSpawnSpot(FVector& Out) const
{
	// open, level ground in front of the bench: nothing within 2.5 m, no water
	const UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRDestTestSpot), false);
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	UBRWaterSubsystem* Wa = const_cast<UWorld*>(W)->GetSubsystem<UBRWaterSubsystem>();
	const float Ds[] = {12.0f, 15.0f, 18.0f, 22.0f, 26.0f, 30.0f, 9.0f};
	const float Ls[] = {0.0f, 5.0f, -5.0f, 10.0f, -10.0f, 15.0f, -15.0f};
	for (float D : Ds)
	{
		for (float Lt : Ls)
		{
			const FVector P = BenchEye + FVector(D * 100.0f, Lt * 100.0f, 0.0f);
			FHitResult G;
			if (!TraceTo(P + FVector(0, 0, 3000.0f), P - FVector(0, 0, 5000.0f), G) || G.ImpactNormal.Z < 0.96f)
			{
				continue;
			}
			float Zw;
			if (Wa && Wa->GetSurfaceHeight(G.ImpactPoint, Zw))
			{
				continue;
			}
			const FVector C = G.ImpactPoint + FVector(0, 0, 175.0f);
			if (W->OverlapBlockingTestByChannel(C, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeBox(FVector(250.0f, 250.0f, 150.0f)), Q))
			{
				continue;
			}
			Out = G.ImpactPoint;
			return true;
		}
	}
	return false;
}

void UBRDestructionTestSubsystem::SpawnFor(int32 Ti, FName Id, const FVector& Spot)
{
	UWorld* W = GetWorld();
	UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
	FTarget& T = Targets[Ti];
	if (!Sp)
	{
		return;
	}
	if (AActor* Old = T.Actor.Get())
	{
		Old->Destroy();
	}
	// clean slate: debris / fragments / decals / particles of the previous object (and of explosions) must not pile up at the
	// spot and contaminate the next object's stills (contract APIs: destruction reset, boom reset, FX clear)
	if (UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
	{
		D->ResetAll();
	}
	if (UBRBoomSubsystem* B = W->GetSubsystem<UBRBoomSubsystem>())
	{
		B->Reset();
	}
	if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
	{
		Fx->ClearAll();
	}
	FVector ToBench = BenchEye - Spot;
	ToBench.Z = 0.0;
	FString Info;
	const double T0 = FPlatformTime::Seconds();
	AActor* A = Sp->Spawn(Id, FTransform(FRotator(0.0f, ToBench.Rotation().Yaw + 20.0f, 0.0f), Spot), nullptr, true, false, &Info);
	const double SpawnMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	T.Actor = A;
	T.Comp = nullptr;
	if (!A)
	{
		UE_LOG(LogBRDestTest, Error, TEXT("BRDESTTEST spawn %s FAILED: %s"), *Id.ToString(), *Info);
		Notes.Add(FString::Printf(TEXT("spawn %s FAILED: %s"), *Id.ToString(), *Js(Info)));
		return;
	}
	Spawned.Remove(A);
	FVector O, E;
	A->GetActorBounds(true, O, E, false);
	T.Box = FBox(O - E, O + E);
	T.Center = O;
	T.Focus = O;
	T.Radius = FMath::Clamp(static_cast<float>(E.Size()), 10.0f, 300.0f);
	T.BenchDistM = FVector::Dist2D(O, BenchEye) / 100.0f;
	if (const FBRMaterialDef* M = UBRSpawnSubsystem::MaterialOf(A))
	{
		T.Mat = M->Archetype;
		T.Name = FString::Printf(TEXT("%s [%s]"), *Id.ToString(), *M->Id.ToString());
	}
	if (!FindView(T, 50.0f, 0.45f))
	{
		// fallback: from the bench side, a little above
		const FVector D2 = (-ToBench).GetSafeNormal();
		T.CamPos = O - D2 * FMath::Max(250.0f, T.Radius * 4.0f) + FVector(0, 0, 60.0f);
		T.CamRot = (O - T.CamPos).Rotation();
		T.Fov = 50.0f;
		T.Muzzle = T.CamPos + FVector(0, 0, -10.0f);
		Notes.Add(FString::Printf(TEXT("spawn %s: no clear view (fallback camera)"), *Id.ToString()));
	}
	SetCamera(T.CamPos, T.CamRot, T.Fov);
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST spawn %s: %s | %.1f ms | bounds %s ext %s | %s"), *Id.ToString(), *A->GetName(), SpawnMs, *O.ToString(), *E.ToString(), *Info);
}

void UBRDestructionTestSubsystem::PlanSpawn()
{
	TArray<FName> Ids = BRData::SpawnableIds();
	FString Only;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRDestSpawn="), Only, false))
	{
		TArray<FString> Keys;
		Only.ToLower().ParseIntoArray(Keys, TEXT(","));
		Ids.RemoveAll([&Keys](FName Id)
		{
			for (const FString& K : Keys)
			{
				if (Id.ToString().ToLower().Contains(K))
				{
					return false;
				}
			}
			return true;
		});
	}
	FVector Spot;
	if (!FindSpawnSpot(Spot))
	{
		Notes.Add(TEXT("spawn: no clear test spot in front of the bench"));
		UE_LOG(LogBRDestTest, Error, TEXT("BRDESTTEST spawn: no clear test spot"));
		return;
	}
	Notes.Add(FString::Printf(TEXT("spawn: %d spawnables at %s"), Ids.Num(), *Spot.ToString()));
	UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST spawn suite: %d spawnables at %s"), Ids.Num(), *Spot.ToString());
	auto InFlight = [this]() { const UBRShotSubsystem* Sh = GetWorld()->GetSubsystem<UBRShotSubsystem>(); return !Sh || Sh->GetBulletsInFlight() == 0; };
	for (const FName Id : Ids)
	{
		FTarget T;
		T.Name = Id.ToString();
		T.Suite = TEXT("spawn");
		T.Center = T.Focus = Spot;
		const int32 Ti = Targets.Add(T);
		const FString Base = FString::Printf(TEXT("s%02d_%s"), Ti, *Id.ToString());
		for (int32 G = 0; G < Guns.Num(); ++G)
		{
			const FString Gun = Guns[G];
			At(0.2f, [this, Ti, Id, Spot]() { SpawnFor(Ti, Id, Spot); }, Base + TEXT(" spawn"));
			if (G == 0)
			{
				At(2.4f, [this, Ti, Base]() { Screenshot(Base + TEXT("_0before"), Ti); });
			}
			else
			{
				At(1.2f, []() {});   // settle (physics, camera)
			}
			At(0.1f, [this, Ti, Gun, G]()
			{
				const FTarget& T = Targets[Ti];
				AActor* A = T.Actor.Get();
				if (!A)
				{
					return;
				}
				// the aim point FindView verified from both the camera and the shooter (the bounds centre may be behind a
				// swinging plate or another object in the shooter's line)
				FVector P, Nn;
				ShotPoint(T, T.Aim, P, Nn);
				FireAt(Ti, Gun, T.Muzzle, P, FString::Printf(TEXT("%s"), *Gun));
			});
			AtWhen(0.0f, InFlight, []() {});
			At(0.06f, [this, Ti, Base, Gun, G]() { Screenshot(FString::Printf(TEXT("%s_%d%s_during"), *Base, G + 1, *Gun), Ti); });
			At(1.3f, [this, Ti, Base, Gun, G]() { Screenshot(FString::Printf(TEXT("%s_%d%s_after"), *Base, G + 1, *Gun), Ti); });
			At(0.05f, [this, Ti]()
			{
				// remove it in its own frame: the next spawn's view / line-of-sight tests must not see the old body
				if (AActor* A = Targets[Ti].Actor.Get())
				{
					A->Destroy();
				}
			});
		}
		At(0.05f, [this]() { WriteSummary(false); });
	}
}

void UBRDestructionTestSubsystem::PlanEnd()
{
	At(1.0f, [this]()
	{
		WriteSummary(true);
		if (bBench)
		{
			BenchWrite(true);
		}
		UE_LOG(LogBRDestTest, Display, TEXT("BRDESTTEST done: %d targets, %d shots, %d stills -> %s"), Targets.Num(), Shots.Num(), Stills.Num(), *OutDir);
		bQuit = true;
		FGenericPlatformMisc::RequestExit(false);
	});
}

void UBRDestructionTestSubsystem::WriteSummary(bool bFinal)
{
	FString J = TEXT("{\n");
	J += FString::Printf(TEXT(" \"suite\": \"%s\", \"final\": %s, \"classify_stub\": %s, \"wall_s\": %.1f,\n"), *Suite, bFinal ? TEXT("true") : TEXT("false"),
	                     bClassifyStub ? TEXT("true") : TEXT("false"), FPlatformTime::Seconds() - StartWall);
	J += TEXT(" \"notes\": [");
	for (int32 I = 0; I < Notes.Num(); ++I)
	{
		J += FString::Printf(TEXT("%s\"%s\""), I ? TEXT(", ") : TEXT(""), *Js(Notes[I]));
	}
	J += TEXT("],\n \"targets\": [\n");
	for (int32 I = 0; I < Targets.Num(); ++I)
	{
		const FTarget& T = Targets[I];
		J += FString::Printf(TEXT("  {\"i\": %d, \"suite\": \"%s\", \"name\": \"%s\", \"mat\": \"%s\", \"center\": %s, \"radius_cm\": %.0f, \"bench_m\": %.1f, \"cam\": %s, \"fov\": %.1f}%s\n"),
		                     I, *T.Suite, *Js(T.Name), MatStr(T.Mat), *Jv(T.Center), T.Radius, T.BenchDistM, *Jv(T.CamPos), T.Fov, I + 1 < Targets.Num() ? TEXT(",") : TEXT(""));
	}
	J += TEXT(" ],\n \"shots\": [\n");
	for (int32 I = 0; I < Shots.Num(); ++I)
	{
		const FShotLog& S = Shots[I];
		J += FString::Printf(TEXT("  {\"target\": %d, \"label\": \"%s\", \"gun\": \"%s\", \"n\": %d, \"t\": %.3f, \"result\": \"%s\", \"impact\": %s, \"miss_cm\": %.1f, \"energy_j\": %.0f, \"speed_ms\": %.0f, \"tof_s\": %.4f, \"frame_max_ms\": %.1f, \"frame_base_ms\": %.1f, \"hitch_ms\": %.1f, \"damaged\": [%d, %d], \"debris\": [%d, %d], \"particles\": %d}%s\n"),
		                     S.Target, *Js(S.Label), *S.Gun, S.ShotN, S.FireT, *Js(S.Result), *Jv(S.Impact), S.MissCm, S.EnergyJ, S.SpeedMs, S.TofS, S.MaxFrameMs, S.BaseFrameMs,
		                     S.HitchMs, S.DamagedBefore, S.DamagedAfter, S.DebrisBefore, S.DebrisAfter, S.PartsAfter, I + 1 < Shots.Num() ? TEXT(",") : TEXT(""));
	}
	J += TEXT(" ],\n \"stills\": [\n");
	for (int32 I = 0; I < Stills.Num(); ++I)
	{
		J += TEXT("  ") + Stills[I] + (I + 1 < Stills.Num() ? TEXT(",\n") : TEXT("\n"));
	}
	J += TEXT(" ]\n}\n");
	FFileHelper::SaveStringToFile(J, *Out(TEXT("summary.json")));
}
