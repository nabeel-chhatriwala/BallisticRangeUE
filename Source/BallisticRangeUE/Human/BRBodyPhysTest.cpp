// WAVE 4 BODYPHYS tests + console (until WOUND's events exist, hits are fabricated FBRWoundEvents).
//
//   br.human.TestHit <bone> <calibre|gun> [target=all|nearest|<index>|<name>] [dir=x,y,z] [frac=1] [cns=1] [cord=T8]
//                    [struct=femur_l] [psych=1] [incap=cns|circulatory|psych|structural] [incapDelay=s] [publish=1]
//       calibres: reactions.json test.calibres (9mm, 556, 762, 308, 50bmg) or a gun id (p17, ar15, m700, m82)
//   br.human.TestVitals [target=...] [tone=0..1] [stand=0|1] [state=alert|impaired|unconscious|dead] [armL=0|1]
//                    [armR=0|1] [cause=x] | clear
//   br.human.PhysInfo                  one line per human target (mode, mass, COM, vitals)
//   br.human.Substep -1|0|1            global substepping: data (reactions.json solver.*) / force off / force on
//   br.human.SpawnTest [count=1] [variant=<v>] [spacing=m] [at=x,y,z] [yaw=deg]   fresh targets (spawnable
//                    "bodyphys_test" through the spawner when it exists, else direct)
//   br.human.PhysSuite [cases=a,b,..] [out=<dir>] [stills=1] [fixed=60] [variant=<v>] [at=x,y,z] [quit=1]
//       automated acceptance run: fresh target per case, fabricated hit, telemetry -> BRBODYPHYS_TEST lines + json
//   br.human.PerfTest [counts=0,1,5,10] [holdS=6] [out=<dir>] [quit=1]   frame / physics cost per target count
#include "Human/BRBodyPhysComponent.h"
#include "Human/BRBodyPhysConfig.h"
#include "Human/BRBodyPhysTestBehaviour.h"
#include "Human/BRHumanTarget.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Containers/Ticker.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "TimerManager.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBodyPhysTest, Log, All);

namespace BRBodyPhysTest
{
	TMap<FString, FString> Kv(const TArray<FString>& Args, int32 First)
	{
		TMap<FString, FString> M;
		for (int32 i = First; i < Args.Num(); ++i)
		{
			FString K, V;
			if (Args[i].Split(TEXT("="), &K, &V))
			{
				M.Add(K.ToLower(), V);
			}
			else
			{
				M.Add(Args[i].ToLower(), TEXT("1"));
			}
		}
		return M;
	}

	bool ParseVec(const FString& S, FVector& Out)
	{
		TArray<FString> P;
		S.Replace(TEXT(":"), TEXT(",")).Replace(TEXT("|"), TEXT(",")).ParseIntoArray(P, TEXT(","));   // ':' / '|' survive -ExecCmds
		if (P.Num() != 3)
		{
			return false;
		}
		Out = FVector(FCString::Atod(*P[0]), FCString::Atod(*P[1]), FCString::Atod(*P[2]));
		return true;
	}

	TArray<ABRHumanTarget*> AllTargets(UWorld* W)
	{
		TArray<ABRHumanTarget*> R;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (IsValid(*It))
			{
				R.Add(*It);
			}
		}
		return R;
	}

	UBRBodyPhysComponent* Comp(ABRHumanTarget* T) { return T ? T->FindComponentByClass<UBRBodyPhysComponent>() : nullptr; }

	TArray<ABRHumanTarget*> Pick(UWorld* W, const FString& Sel)
	{
		TArray<ABRHumanTarget*> All = AllTargets(W);
		if (Sel.IsEmpty() || Sel == TEXT("all"))
		{
			return All;
		}
		if (Sel == TEXT("nearest"))
		{
			APlayerController* Pc = W->GetFirstPlayerController();
			FVector Eye = FVector::ZeroVector;
			FRotator Rot;
			if (Pc) Pc->GetPlayerViewPoint(Eye, Rot);
			ABRHumanTarget* Best = nullptr;
			double Bd = TNumericLimits<double>::Max();
			for (ABRHumanTarget* T : All)
			{
				const double D = FVector::DistSquared(T->GetActorLocation(), Eye);
				if (D < Bd) { Bd = D; Best = T; }
			}
			return Best ? TArray<ABRHumanTarget*>{Best} : TArray<ABRHumanTarget*>();
		}
		if (Sel.IsNumeric())
		{
			const int32 I = FCString::Atoi(*Sel);
			return All.IsValidIndex(I) ? TArray<ABRHumanTarget*>{All[I]} : TArray<ABRHumanTarget*>();
		}
		TArray<ABRHumanTarget*> R;
		for (ABRHumanTarget* T : All) if (T->GetName().Contains(Sel)) R.Add(T);
		return R;
	}

	bool Calibre(const FString& Id, float& MassKg, float& SpeedMs, FName& Gun)
	{
		const FBRBodyPhysCfg& Cf = BRBodyPhysCfg();
		FName Cal(*Id.ToLower());
		Gun = NAME_None;
		if (const FName* G = Cf.GunCalibre.Find(Cal))
		{
			Gun = Cal;
			Cal = *G;
		}
		const FVector2D* C = Cf.TestCalibres.Find(Cal);
		if (!C)
		{
			return false;
		}
		MassKg = static_cast<float>(C->X);
		SpeedMs = static_cast<float>(C->Y);
		if (Gun.IsNone())
		{
			for (const auto& KV : Cf.GunCalibre) if (KV.Value == Cal) { Gun = KV.Key; break; }
		}
		return true;
	}

	/** Fabricated wound: entry on the bone's body surface facing the shooter (or along dir). */
	FBRWoundEvent MakeHit(ABRHumanTarget* T, FName Bone, float MassKg, float SpeedMs, FName Gun, const FVector& DirIn, float Frac)
	{
		FBRWoundEvent W;
		USkeletalMeshComponent* B = T->GetBody();
		W.Id = T->NextWoundId++;
		W.Time = T->GetWorld()->GetTimeSeconds();
		W.Weapon = Gun;
		const FName Bb = T->BodyBoneFor(Bone);
		FVector Dir = DirIn.GetSafeNormal();
		FVector BodyC = B->GetBoneLocation(Bb);
		if (const FBodyInstance* BI = B->GetBodyInstance(Bb))
		{
			BodyC = BI->GetCOMPosition();
		}
		// surface point: trace the body along the shot direction
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBodyPhysTestHit), true);
		W.EntryWorld = BodyC;
		W.EntryNormal = -Dir;
		if (B->LineTraceComponent(H, BodyC - Dir * 100.f, BodyC + Dir * 10.f, Q) && H.BoneName == Bb)
		{
			W.EntryWorld = H.ImpactPoint;
			W.EntryNormal = H.ImpactNormal;
		}
		W.DirWorld = Dir;
		W.EntryBone = Bb;
		W.EntryRefPose = T->WorldToRefPose(Bb, W.EntryWorld);
		W.ImpactSpeedMs = SpeedMs;
		W.BulletMassKg = MassKg;
		W.ExitSpeedMs = SpeedMs * (1.f - FMath::Clamp(Frac, 0.f, 1.f));
		W.bExit = Frac < 0.999f;
		W.MomentumDepositedNs = Dir * MassKg * SpeedMs * FMath::Clamp(Frac, 0.f, 1.f);
		W.DepositedJ = 0.5f * MassKg * (SpeedMs * SpeedMs - W.ExitSpeedMs * W.ExitSpeedMs);
		return W;
	}

	FVector ShotDir(UWorld* W, ABRHumanTarget* T, FName Bone, const TMap<FString, FString>& A)
	{
		FVector D;
		if (A.Contains(TEXT("dir")) && ParseVec(A[TEXT("dir")], D))
		{
			return D.GetSafeNormal();
		}
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			FVector Eye;
			FRotator Rot;
			Pc->GetPlayerViewPoint(Eye, Rot);
			const FVector To = T->GetBody()->GetBoneLocation(T->BodyBoneFor(Bone)) - Eye;
			if (To.SizeSquared() > 100.0)
			{
				return To.GetSafeNormal();
			}
		}
		return FVector(1, 0, 0);   // the range fires downrange along +X
	}

	FBRVitals VitalsFromArgs(const FBRVitals& Base, const TMap<FString, FString>& A)
	{
		FBRVitals V = Base;
		if (const FString* S = A.Find(TEXT("tone"))) V.Tone = FCString::Atof(**S);
		if (const FString* S = A.Find(TEXT("stand"))) V.bCanStand = FCString::Atoi(**S) != 0;
		if (const FString* S = A.Find(TEXT("arml"))) V.bCanUseArmL = FCString::Atoi(**S) != 0;
		if (const FString* S = A.Find(TEXT("armr"))) V.bCanUseArmR = FCString::Atoi(**S) != 0;
		if (const FString* S = A.Find(TEXT("cause"))) V.IncapCause = FName(**S);
		if (const FString* S = A.Find(TEXT("state")))
		{
			const FString L = S->ToLower();
			V.State = L == TEXT("dead") ? EBRConsciousness::Dead : L == TEXT("unconscious") ? EBRConsciousness::Unconscious
			        : L == TEXT("impaired") ? EBRConsciousness::Impaired : EBRConsciousness::Alert;
		}
		return V;
	}

	/** Applies a hit (+ optional incap) to one target. Returns a description. */
	FString ApplyHit(ABRHumanTarget* T, FName Bone, const FString& Cal, const TMap<FString, FString>& A)
	{
		UWorld* W = T->GetWorld();
		UBRBodyPhysComponent* Bp = Comp(T);
		float Mass = 0.f, Speed = 0.f;
		FName Gun;
		if (!Calibre(Cal, Mass, Speed, Gun))
		{
			return FString::Printf(TEXT("unknown calibre %s"), *Cal);
		}
		const float Frac = A.Contains(TEXT("frac")) ? FCString::Atof(*A[TEXT("frac")]) : 1.f;
		FBRWoundEvent Wd = MakeHit(T, Bone, Mass, Speed, Gun, ShotDir(W, T, Bone, A), Frac);
		Wd.bCNS = A.Contains(TEXT("cns")) && A[TEXT("cns")] != TEXT("0");
		if (const FString* S = A.Find(TEXT("cord"))) Wd.CordLevel = FName(**S);
		if (const FString* S = A.Find(TEXT("struct"))) { Wd.bStructural = true; Wd.StructuralBone = FName(**S); }
		Wd.bPsychStop = A.Contains(TEXT("psych")) && A[TEXT("psych")] != TEXT("0");
		const bool bPublish = A.Contains(TEXT("publish")) && A[TEXT("publish")] != TEXT("0");
		if (bPublish)
		{
			T->PublishWound(Wd);
		}
		else if (Bp)
		{
			Bp->HandleWound(Wd);
		}
		const FString Incap = A.FindRef(TEXT("incap")).ToLower();
		if (!Incap.IsEmpty() && Bp)
		{
			const float Delay = A.Contains(TEXT("incapdelay")) ? FCString::Atof(*A[TEXT("incapdelay")]) : 0.f;
			const bool bInstant = Incap == TEXT("cns");
			TWeakObjectPtr<UBRBodyPhysComponent> Wb = Bp;
			TWeakObjectPtr<ABRHumanTarget> Wt = T;
			auto Fire = [Wb, Wt, Incap, bInstant, bPublish]()
			{
				if (bPublish && Wt.IsValid()) Wt->PublishIncap(FName(*Incap), bInstant);
				else if (Wb.IsValid()) Wb->HandleIncap(FName(*Incap), bInstant);
			};
			if (Delay <= 0.f)
			{
				Fire();
			}
			else
			{
				FTimerHandle H;
				W->GetTimerManager().SetTimer(H, FTimerDelegate::CreateLambda(Fire), Delay, false);
			}
		}
		return FString::Printf(TEXT("%s: hit %s with %s (%.2f g @ %.0f m/s = %.2f N*s x %.2f)%s%s%s%s"), *T->GetName(), *Wd.EntryBone.ToString(), *Cal,
		                       Mass * 1000.f, Speed, Mass * Speed, Frac, Wd.bCNS ? TEXT(" cns") : TEXT(""), Wd.bStructural ? TEXT(" structural") : TEXT(""),
		                       Wd.bPsychStop ? TEXT(" psych") : TEXT(""), Incap.IsEmpty() ? TEXT("") : *(TEXT(" incap ") + Incap));
	}

	ABRHumanTarget* SpawnOne(UWorld* W, const FVector& At, float Yaw, const FString& Variant, FName SpawnId = TEXT("bodyphys_test"))
	{
		const FTransform Xf(FRotator(0.f, Yaw, 0.f), At);
		UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
		if (Sp && BRData::FindSpawnable(SpawnId))
		{
			TSharedPtr<FJsonObject> Ov;
			if (!Variant.IsEmpty())
			{
				Ov = MakeShared<FJsonObject>();
				TSharedPtr<FJsonObject> Sh = MakeShared<FJsonObject>();
				Sh->SetStringField(TEXT("variant"), Variant);
				Ov->SetObjectField(TEXT("shape"), Sh);
			}
			return Cast<ABRHumanTarget>(Sp->Spawn(SpawnId, Xf, Ov, true));
		}
		ABRHumanTarget* T = W->SpawnActorDeferred<ABRHumanTarget>(ABRHumanTarget::StaticClass(), Xf, nullptr, nullptr,
		                                                            ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!T)
		{
			return nullptr;
		}
		TSharedPtr<FJsonObject> Spec = MakeShared<FJsonObject>();
		TSharedPtr<FJsonObject> Sh = MakeShared<FJsonObject>();
		Sh->SetStringField(TEXT("type"), TEXT("class"));
		Sh->SetStringField(TEXT("variant"), Variant.IsEmpty() ? TEXT("m01") : Variant);
		Spec->SetObjectField(TEXT("shape"), Sh);
		T->ConfigureFromSpec(TEXT("bodyphys_direct"), Spec);
		T->FinishSpawning(Xf);
		// stand it on the ground like the spawner does
		FVector Origin, Extent;
		T->GetActorBounds(true, Origin, Extent);
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBodyPhysSnap), true, T);
		const FVector L = T->GetActorLocation();
		if (W->LineTraceSingleByChannel(H, L + FVector(0, 0, 150), L - FVector(0, 0, 5000), ECC_Visibility, Q))
		{
			T->SetActorLocation(L + FVector(0, 0, H.ImpactPoint.Z - (Origin.Z - Extent.Z) + 0.5));
		}
		T->Tags.AddUnique(TEXT("BRBodyPhysTest"));
		return T;
	}

	void Despawn(UWorld* W, ABRHumanTarget* T)
	{
		if (!IsValid(T))
		{
			return;
		}
		if (UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>())
		{
			if (Sp->DespawnActor(T, true))
			{
				return;
			}
		}
		T->Destroy();
	}

	/** Placement of the test row: <at> or 12 m in front of the player, row along the view direction. */
	void TestFrame(UWorld* W, const TMap<FString, FString>& A, FVector& Origin, FVector& Fwd, FVector& Right)
	{
		Fwd = FVector(1, 0, 0);
		Origin = FVector(1200, 0, 0);
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			FVector Eye;
			FRotator Rot;
			Pc->GetPlayerViewPoint(Eye, Rot);
			Fwd = FRotator(0.f, Rot.Yaw, 0.f).Vector();
			Origin = Eye + Fwd * 1200.f;
		}
		FVector At = FVector::ZeroVector;
		if (A.Contains(TEXT("at")) && ParseVec(A[TEXT("at")], At))
		{
			Origin = At;
		}
		Right = FVector::CrossProduct(FVector::UpVector, Fwd).GetSafeNormal();
	}

	// ---------------------------------------------------------------------------------------------------------------
	// automated suite

	struct FCase
	{
		FString Id;
		FName Bone;
		FString Cal;
		TMap<FString, FString> Args;      // TestHit keys
		float VitalsAt = -1.f;            // s after the hit: cannot stand, tone falls (WOUND's clock, shortened for the test)
		float UnconsciousAt = -1.f, DeadAt = -1.f;
		float RecordS = 6.f;
		bool bExpectStartle = true, bExpectCollapse = false, bExpectStanding = true;
		bool bStills = false;
		int32 ExpectSide = 0;             // -1 / +1: the body must end on its left / right side (stump / broken leg)
		FName SeverJoint;                 // GORE stand-in: OnSever(Joint) right after the hit
		FString Structure, Gun;           // real mode: br.human.Shoot <Structure> <Gun> (WOUND's real events)
	};

	struct FRun
	{
		FCase Case;
		TWeakObjectPtr<ABRHumanTarget> T;
		FVector Slot = FVector::ZeroVector;
		double HitAt = 0.0;
		FString Result;
		bool bPass = true;
	};

	struct FSuite : public TSharedFromThis<FSuite>
	{
		TWeakObjectPtr<UWorld> World;
		FString OutDir;
		FString Variant;
		bool bStills = true, bQuit = false;
		int32 Fixed = 60;
		TArray<FCase> Cases;
		TArray<FRun> Runs;
		int32 Next = 0;
		int32 Batch = 4;
		bool bReal = false;               // WOUND's real events (spawnable human_test + br.human.Shoot), one target per batch
		double PhaseT = 0.0;
		int32 Phase = 0;   // 0 spawn batch, 1 settle, 2 hit, 3 record, 4 evaluate, 5 keyH, 6 done
		FVector Origin, Fwd, Right;
		TMap<FString, FString> FrameArgs;
		bool bFramed = false;
		FTSTicker::FDelegateHandle Handle;
		TWeakObjectPtr<ACameraActor> Cam;
		TArray<FString> Json;
		int32 Pass = 0, Fail = 0;
		// stills: frame sequence of one case
		int32 SeqRun = INDEX_NONE;
		double SeqT0 = -1.0;
		int32 SeqN = 0;
		TArray<TWeakObjectPtr<ABRHumanTarget>> KeyHOld;
		FVector KeyHSlot;
		FString KeyHResult;
		bool bKeyH = true;

		double Now() const { return World.IsValid() ? World->GetTimeSeconds() : 0.0; }

		void Shot(const FString& Name, bool bUi = false)
		{
			const FString File = OutDir / (Name + TEXT(".png"));
			FScreenshotRequest::RequestScreenshot(File, bUi, false);
			UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST still %s t=%.3f"), *File, Now());
		}

		void LookAt(const FVector& P, const FVector& FromDir, float Dist)
		{
			UWorld* W = World.Get();
			if (!W)
			{
				return;
			}
			if (!Cam.IsValid())
			{
				FActorSpawnParameters Sp;
				Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				Cam = W->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, Sp);
				if (Cam.IsValid())
				{
					UCameraComponent* Cc = Cam->GetCameraComponent();
					Cc->SetFieldOfView(50.f);
					Cc->bConstrainAspectRatio = false;
					Cc->PostProcessSettings.bOverride_MotionBlurAmount = true;   // camera cuts must not smear the stills
					Cc->PostProcessSettings.MotionBlurAmount = 0.f;
				}
			}
			if (!Cam.IsValid())
			{
				return;
			}
			// first unoccluded viewpoint (side, other side, shooter side, diagonals); posts / stands block some
			const FVector Rt = FromDir.GetSafeNormal2D();
			const FVector Fw = FVector::CrossProduct(FVector::UpVector, Rt) * -1.f;
			const FVector Cands[] = { Rt, -Rt, -Fw, (Rt - Fw).GetSafeNormal(), (-Rt - Fw).GetSafeNormal(), (Rt + Fw).GetSafeNormal() };
			FVector Eye = P + Rt * Dist + FVector(0, 0, 20);
			FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBodyPhysCam), true);
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It) Q.AddIgnoredActor(*It);
			for (const FVector& Cd : Cands)
			{
				const FVector E = P + Cd * Dist + FVector(0, 0, 20);
				FHitResult H;
				if (!W->LineTraceSingleByChannel(H, E, P, ECC_Visibility, Q) && !W->LineTraceSingleByChannel(H, E, P + FVector(0, 0, 60), ECC_Visibility, Q))
				{
					Eye = E;
					break;
				}
			}
			Cam->SetActorLocationAndRotation(Eye, (P - Eye).Rotation());
			if (APlayerController* Pc = W->GetFirstPlayerController())
			{
				if (Pc->GetViewTarget() != Cam.Get())
				{
					Pc->SetViewTarget(Cam.Get());
				}
			}
		}

		void Start()
		{
			UWorld* W = World.Get();
			IFileManager::Get().MakeDirectory(*OutDir, true);
			if (Fixed > 0)
			{
				// deterministic game time (screenshots / slow frames do not change the physics)
				FApp::SetUseFixedTimeStep(true);
				FApp::SetFixedDeltaTime(1.0 / Fixed);
			}
			UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST begin %d cases out %s fixed %d variant %s substep %s"), Cases.Num(), *OutDir, Fixed,
			       *Variant, BRBodyPhysCfg().bGlobalSubstep ? *FString::Printf(TEXT("%.0f Hz"), BRBodyPhysCfg().SubstepHz) : TEXT("off"));
			TWeakPtr<FSuite> Weak = AsShared();
			Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float Dt)
			{
				TSharedPtr<FSuite> S = Weak.Pin();
				return S.IsValid() && S->Tick();
			}));
			PhaseT = Now();
			Phase = 0;
		}

		void SpawnBatch()
		{
			UWorld* W = World.Get();
			Runs.Reset();
			bool bHasStills = false;
			for (int32 k = 0; k < Batch && Next < Cases.Num(); ++k, ++Next)
			{
				// one stills case per batch (one camera): the next one starts a new batch
				if (Cases[Next].bStills && bStills)
				{
					if (bHasStills) break;
					bHasStills = true;
				}
				FRun R;
				R.Case = Cases[Next];
				R.Slot = Origin + Fwd * (400.f * k) - Right * 0.f;
				// targets face the shooter (mesh forward = +Y: yaw so that it points back along -Fwd)
				const float Yaw = static_cast<float>((-Fwd).Rotation().Yaw - 90.0);
				R.T = SpawnOne(W, R.Slot, Yaw, Variant, bReal ? FName(TEXT("human_test")) : FName(TEXT("bodyphys_test")));
				Runs.Add(R);
			}
		}

		bool AllReady() const
		{
			for (const FRun& R : Runs)
			{
				UBRBodyPhysComponent* Bp = Comp(R.T.Get());
				if (!Bp || !Bp->IsReady()) return false;
			}
			return true;
		}

		void Hit(FRun& R)
		{
			ABRHumanTarget* T = R.T.Get();
			UBRBodyPhysComponent* Bp = Comp(T);
			if (!T || !Bp)
			{
				R.bPass = false;
				R.Result = TEXT("no target");
				return;
			}
			TMap<FString, FString> A = R.Case.Args;
			if (!A.Contains(TEXT("dir"))) A.Add(TEXT("dir"), FString::Printf(TEXT("%f,%f,%f"), Fwd.X, Fwd.Y, Fwd.Z));
			R.HitAt = Now();
			if (bReal)
			{
				// WOUND's real pipeline: br.Fire -> shot loop -> behaviour 'human' -> OnWound / OnIncap / OnDeath + live vitals
				const FString Cmd = FString::Printf(TEXT("br.human.Shoot %s %s front dist=7"), *R.Case.Structure, *R.Case.Gun);
				UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST case %s (real): %s"), *R.Case.Id, *Cmd);
				if (GEngine) GEngine->Exec(World.Get(), *Cmd);
				return;
			}
			const FString D = ApplyHit(T, R.Case.Bone, R.Case.Cal, A);
			UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST case %s: %s"), *R.Case.Id, *D);
			if (!R.Case.SeverJoint.IsNone())
			{
				// GORE stand-in: hide the limb (render) and broadcast the sever like GORE will
				T->GetBody()->HideBoneByName(R.Case.SeverJoint, EPhysBodyOp::PBO_None);
				T->OnSever.Broadcast(R.Case.SeverJoint, nullptr);
			}
			// test vitals (the physiology clock is WOUND's; here it is scripted)
			TWeakObjectPtr<UBRBodyPhysComponent> Wb = Bp;
			UWorld* W = World.Get();
			auto At = [W](float S, TFunction<void()> Fn)
			{
				if (S < 0.f) return;
				FTimerHandle H;
				W->GetTimerManager().SetTimer(H, FTimerDelegate::CreateLambda(MoveTemp(Fn)), FMath::Max(0.001f, S), false);
			};
			FBRVitals V0 = T->Vitals;
			Bp->SetVitalsOverride(V0);   // (real mode returned above: WOUND's live vitals drive it)
			if (R.Case.VitalsAt >= 0.f)
			{
				At(R.Case.VitalsAt, [Wb]() { if (Wb.IsValid() && Wb->GetVitalsOverride()) { FBRVitals* V = Wb->GetVitalsOverride(); V->bCanStand = false; V->Tone = 0.5f; V->State = EBRConsciousness::Impaired; V->IncapCause = TEXT("circulatory"); } });
			}
			if (R.Case.UnconsciousAt >= 0.f)
			{
				At(R.Case.UnconsciousAt, [Wb]() { if (Wb.IsValid() && Wb->GetVitalsOverride()) { FBRVitals* V = Wb->GetVitalsOverride(); V->Tone = 0.f; V->State = EBRConsciousness::Unconscious; } });
			}
			if (R.Case.DeadAt >= 0.f)
			{
				At(R.Case.DeadAt, [Wb]() { if (Wb.IsValid() && Wb->GetVitalsOverride()) { FBRVitals* V = Wb->GetVitalsOverride(); V->State = EBRConsciousness::Dead; Wb->HandleDeath(); } });
			}
		}

		void Evaluate(FRun& R)
		{
			ABRHumanTarget* T = R.T.Get();
			UBRBodyPhysComponent* Bp = Comp(T);
			if (!Bp)
			{
				R.bPass = false;
				return;
			}
			const FBRBodyPhysProbe& P = Bp->Probe;
			const double H = P.HitT;
			// baseline (0.3 s before the hit)
			FVector3f V0 = FVector3f::ZeroVector, C0 = FVector3f::ZeroVector, Fl0 = FVector3f::ZeroVector, Fr0 = FVector3f::ZeroVector;
			FVector3f Bl0 = FVector3f::ZeroVector, Br0 = FVector3f::ZeroVector;
			float E0 = 0.f, Z0 = 0.f;
			int32 N0 = 0;
			for (const FBRBodyPhysProbe::FSample& S : P.S)
			{
				if (S.T < H && S.T >= H - 0.3)
				{
					V0 += S.ComVel; C0 += S.Com; E0 += S.ShoulderElev; Z0 += S.Com.Z; Fl0 += S.FootL; Fr0 += S.FootR; Bl0 += S.BallL; Br0 += S.BallR; ++N0;
				}
			}
			if (N0 == 0)
			{
				R.bPass = false;
				R.Result = TEXT("no baseline samples");
				return;
			}
			V0 /= N0; C0 /= N0; E0 /= N0; Z0 /= N0; Fl0 /= N0; Fr0 /= N0; Bl0 /= N0; Br0 /= N0;
			const FVector3f Dir = FVector3f(P.HitDir.GetSafeNormal2D());
			// whole-body dv: the COM velocity jump across the hit frame (last sample before -> first sample after); the
			// idle sway (+-0.01-0.02 m/s over 0.3 s) would otherwise dominate the small through-and-through impulses
			float Dv = 0.f, DvAlong = 0.f;
			{
				const FBRBodyPhysProbe::FSample* Before = nullptr;
				const FBRBodyPhysProbe::FSample* After = nullptr;
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T <= H) Before = &S;
					else if (!After) After = &S;
				}
				// the impulse shows one or two frames after the hit frame: the largest jump over the first 50 ms
				// relative to the hit-frame velocity (sway changes little in 3 frames)
				if (Before && After)
				{
					for (const FBRBodyPhysProbe::FSample& S : P.S)
					{
						if (S.T <= H || S.T > H + 0.05) continue;
						const FVector3f D = (S.ComVel - Before->ComVel) / 100.f;
						const float Al = FVector3f::DotProduct(D, Dir);
						if (Al > DvAlong) { DvAlong = Al; Dv = D.Size(); }
					}
				}
			}
			const float DvExpect = P.MassKg > 0.f ? P.HitNs / P.MassKg : 0.f;
			// knock-back: along-shot COM speed in the first 0.25 s, horizontal COM displacement in 1.5 s, foot slide
			float PeakAlong = 0.f, MaxDisp1 = 0.f, FootSlide = 0.f;
			for (const FBRBodyPhysProbe::FSample& S : P.S)
			{
				if (S.T <= H) continue;
				if (S.T <= H + 0.25) PeakAlong = FMath::Max(PeakAlong, FVector3f::DotProduct((S.ComVel - V0), Dir) / 100.f);
				if (S.T <= H + 1.5)
				{
					MaxDisp1 = FMath::Max(MaxDisp1, FVector2f(S.Com.X - C0.X, S.Com.Y - C0.Y).Size());
					if (S.Mode == static_cast<uint8>(EBRBodyMode::Standing))
					{
						// sliding moves the ankle AND the toe joint; rocking on the toes / heel moves only one of them
						auto Slip = [](const FVector3f& A, const FVector3f& A0, const FVector3f& Bb, const FVector3f& B0)
						{
							return FMath::Min(FVector2f(A.X - A0.X, A.Y - A0.Y).Size(), FVector2f(Bb.X - B0.X, Bb.Y - B0.Y).Size());
						};
						FootSlide = FMath::Max(FootSlide, FMath::Max(Slip(S.FootL, Fl0, S.BallL, Bl0), Slip(S.FootR, Fr0, S.BallR, Br0)));
					}
				}
			}
			// startle: commanded onset (= EMG onset) and the kinematic onset (shoulders rise >= 4 mm vs the chest)
			const float StartleCmdMs = P.StartleT > 0.0 ? static_cast<float>((P.StartleT - H) * 1000.0) : -1.f;
			// the impulse jolts the trunk at t = 0: the kinematic onset is the first rise of the shoulders 4 mm above the
			// largest elevation of the first 60 ms (before any reflex can act)
			float StartleKinMs = -1.f, ShoulderPeak = 0.f, Transient = 0.f;
			for (const FBRBodyPhysProbe::FSample& S : P.S)
			{
				if (S.T > H && S.T <= H + 0.06) Transient = FMath::Max(Transient, S.ShoulderElev - E0);
			}
			for (const FBRBodyPhysProbe::FSample& S : P.S)
			{
				if (S.T <= H + 0.06 || S.T > H + 0.6) continue;
				const float E = S.ShoulderElev - E0;
				ShoulderPeak = FMath::Max(ShoulderPeak, E);
				if (StartleKinMs < 0.f && E > Transient + 0.4f) StartleKinMs = static_cast<float>((S.T - H) * 1000.0);
			}
			// skeletons without clavicle bodies (HUMANASSET m01) shrug little: the head-down component of the flinch
			// (neck flexion > 1.5 deg above the first-60 ms transient) gives the kinematic onset there
			{
				float Nk0 = 0.f, NkTr = -1000.f;
				int32 Nkn = 0;
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T < H && S.T >= H - 0.3) { Nk0 += S.NeckFlexDeg; ++Nkn; }
				}
				Nk0 = Nkn ? Nk0 / Nkn : 0.f;
				for (const FBRBodyPhysProbe::FSample& S : P.S) if (S.T > H && S.T <= H + 0.06) NkTr = FMath::Max(NkTr, S.NeckFlexDeg - Nk0);
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T <= H + 0.06 || S.T > H + 0.6) continue;
					if (S.NeckFlexDeg - Nk0 > FMath::Max(0.f, NkTr) + 1.5f)
					{
						const float Ms = static_cast<float>((S.T - H) * 1000.0);
						StartleKinMs = StartleKinMs < 0.f ? Ms : FMath::Min(StartleKinMs, Ms);
						break;
					}
				}
			}
			// collapse: COM height drop, t90 from the collapse onset, first torso ground contact
			const FBRBodyPhysProbe::FSample& Last = P.S.Last();
			float ZEnd = 0.f;
			int32 NE = 0;
			for (int32 i = P.S.Num() - 1; i >= 0 && P.S[i].T >= Last.T - 0.3f; --i) { ZEnd += P.S[i].Com.Z; ++NE; }
			ZEnd /= FMath::Max(1, NE);
			float ZC = Z0;   // COM height at the collapse onset
			const double Tc = P.CollapseT;
			if (Tc > 0.0)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S) { if (S.T <= Tc) ZC = S.Com.Z; }
			}
			// the fall ends ~2 s after the onset; a slow settling creep afterwards (a kneeling trunk sliding down) must not
			// stretch the fall time: the drop reference is the COM height at onset + 2 s
			float ZFall = ZEnd;
			if (Tc > 0.0)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S) { if (S.T >= Tc + 2.0) { ZFall = S.Com.Z; break; } }
			}
			const float Drop = ZC - ZFall;
			float T10 = -1.f, T90 = -1.f;
			if (Tc > 0.0 && Drop > 20.f)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T < Tc) continue;
					if (T10 < 0.f && S.Com.Z <= ZC - 0.1f * Drop) T10 = static_cast<float>(S.T - Tc);
					if (T90 < 0.f && S.Com.Z <= ZC - 0.9f * Drop) { T90 = static_cast<float>(S.T - Tc); break; }
				}
			}
			const float TGround = (Tc > 0.0 && P.GroundT > 0.0) ? static_cast<float>(P.GroundT - Tc) : -1.f;
			// end of the fall = impact: the COM has dropped >= 60 % of the fall and stopped descending (> -30 cm/s);
			// Force Science times the fall to the ground, the slow settling afterwards is not part of it
			// fall_s: the COM has completed 80 % of the fall (the body is on the ground, the last settling excluded);
			// knees_s: first stop of the descent after >= 40 % (the knees / seat land first)
			float TFall = -1.f, TKnees = -1.f;
			if (Tc > 0.0 && Drop > 20.f)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T < Tc) continue;
					if (TKnees < 0.f && ZC - S.Com.Z >= 0.4f * Drop && S.ComVel.Z > -30.f) TKnees = static_cast<float>(S.T - Tc);
					if (TFall < 0.f && ZC - S.Com.Z >= 0.8f * Drop) TFall = static_cast<float>(S.T - Tc);
				}
			}
			const FVector BodyRight = FVector::CrossProduct(FVector::UpVector, -Fwd).GetSafeNormal();
			const float FinalLateral = static_cast<float>(FVector2D::DotProduct(FVector2D(Last.Com.X - C0.X, Last.Com.Y - C0.Y), FVector2D(BodyRight.X, BodyRight.Y)));
			// geometric ground contact of the trunk: pelvis body within 18 cm / head within 15 cm of the ground (ground = the
			// toe joints at baseline - 3 cm); independent of Chaos hit-event filtering
			const float GroundZ = FMath::Min(Bl0.Z, Br0.Z) - 3.f;
			float TGroundGeo = -1.f;
			if (Tc > 0.0)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T >= Tc && (S.PelvisZ - GroundZ < 18.f || S.HeadZ - GroundZ < 15.f)) { TGroundGeo = static_cast<float>(S.T - Tc); break; }
				}
			}
			const FVector2f Final2(Last.Com.X - C0.X, Last.Com.Y - C0.Y);
			const float FinalAlong = FVector2f::DotProduct(Final2, FVector2f(Dir.X, Dir.Y));
			// lying: no sliding once down (horizontal COM speed 0.5 s after reaching the ground)
			float SlideDown = 0.f;
			if (T90 > 0.f)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T > Tc + T90 + 1.0) SlideDown = FMath::Max(SlideDown, FVector2f(S.ComVel.X, S.ComVel.Y).Size() / 100.f);
				}
			}
			const float SettleS = (P.SettleT > 0.0 && Tc > 0.0) ? static_cast<float>(P.SettleT - Tc) : -1.f;
			const EBRBodyMode EndMode = Bp->GetMode();
			// W8: a heavy fall accelerates (peak downward COM speed; free fall of the COM from ~1 m reaches ~4.4 m/s, a crumple
			// ~2.5-3.5 m/s) and does not bounce (upward COM speed after the landing)
			float VzPeak = 0.f, Bounce = 0.f;
			if (Tc > 0.0)
			{
				for (const FBRBodyPhysProbe::FSample& S : P.S)
				{
					if (S.T >= Tc && S.T <= Tc + 2.0) VzPeak = FMath::Max(VzPeak, -S.ComVel.Z / 100.f);
					if (TFall > 0.f && S.T > Tc + TFall + 0.1 && S.T < Tc + TFall + 1.5) Bounce = FMath::Max(Bounce, S.ComVel.Z / 100.f);
				}
			}

			// acceptance (report anchors): dv <= table (whole body, 80 kg) and = p/M; startle 70-120 ms; none on CNS;
			// collapse 0.67-1.0 s, never < 0.5 s; no knock-back; no sliding
			TArray<FString> Fails;
			// along the shot: a falling (CNS) body also gains vertical speed from gravity inside the window
			// upper bound for every hit (never more than the bullet carried); the lower bound (impulse units check) only for
			// trunk / head hits: a limb hit near the ground hands part of the momentum to the ground within the window
			const bool bTrunkHit = R.Case.Bone.ToString().StartsWith(TEXT("spine")) || R.Case.Bone == TEXT("head") || R.Case.Bone == TEXT("pelvis");
			if (DvExpect > 0.f && (DvAlong > DvExpect * 1.25f + 0.01f || (bTrunkHit && R.Case.bExpectStanding && DvAlong < DvExpect * 0.5f))) Fails.Add(FString::Printf(TEXT("dv along %.3f vs p/M %.3f"), DvAlong, DvExpect));
			if (R.Case.bExpectStartle && (StartleCmdMs < 70.f || StartleCmdMs > 120.f)) Fails.Add(FString::Printf(TEXT("startle %.0f ms"), StartleCmdMs));
			if (!R.Case.bExpectStartle && StartleCmdMs >= 0.f) Fails.Add(TEXT("startle on a CNS hit"));
			if (R.Case.bExpectCollapse)
			{
				if (TFall < 0.f) Fails.Add(TEXT("no collapse"));
				else if (TFall < 0.5f) Fails.Add(FString::Printf(TEXT("fall %.2f s < 0.5"), TFall));
				else if (TFall < 0.67f || TFall > 1.0f) Fails.Add(FString::Printf(TEXT("fall %.2f s outside 0.67-1.0"), TFall));
				if (R.Case.ExpectSide != 0 && FinalLateral * R.Case.ExpectSide < 10.f) Fails.Add(FString::Printf(TEXT("ends %.0f cm to the %s (expected the %s side)"), FMath::Abs(FinalLateral), FinalLateral < 0.f ? TEXT("left") : TEXT("right"), R.Case.ExpectSide < 0 ? TEXT("left") : TEXT("right")));
				if (FMath::Abs(FinalAlong) > 80.f) Fails.Add(FString::Printf(TEXT("ends %.0f cm along the shot"), FinalAlong));
				if (SlideDown > 0.25f) Fails.Add(FString::Printf(TEXT("slides %.2f m/s on the ground"), SlideDown));
			}
			if (R.Case.bExpectStanding)
			{
				if (Drop > 15.f) Fails.Add(FString::Printf(TEXT("fell %.0f cm"), Drop));
				if (PeakAlong > DvExpect * 1.3f + 0.05f) Fails.Add(FString::Printf(TEXT("knock-back %.2f m/s"), PeakAlong));
				if (FootSlide > 3.f) Fails.Add(FString::Printf(TEXT("feet slide %.1f cm"), FootSlide));
			}
			R.bPass = Fails.Num() == 0;
			R.Result = FString::Printf(
				TEXT("case=%s pass=%d mass=%.1f p=%.2fNs dv=%.4f dv_expect=%.4f dv_along=%.4f peak_along=%.3f disp1_cm=%.1f foot_slide_cm=%.1f startle_cmd_ms=%.0f startle_kin_ms=%.0f shoulder_peak_cm=%.2f protect_ms=%.0f collapse_t10=%.2f collapse_t90=%.2f knees_s=%.2f fall_s=%.2f lateral_cm=%.0f ground_s=%.2f ground_geo_s=%.2f ground_bone=%s drop_cm=%.0f final_along_cm=%.0f slide_down=%.2f settle_s=%.2f vz_peak=%.2f bounce=%.2f end_mode=%s%s"),
				*R.Case.Id, R.bPass ? 1 : 0, P.MassKg, P.HitNs, Dv, DvExpect, DvAlong, PeakAlong, MaxDisp1, FootSlide, StartleCmdMs, StartleKinMs, ShoulderPeak,
				P.ProtectT > 0.0 ? (P.ProtectT - H) * 1000.0 : -1.0, T10, T90, TKnees, TFall, FinalLateral, TGround, TGroundGeo, *P.GroundBone.ToString(), Drop, FinalAlong, SlideDown, SettleS, VzPeak, Bounce,
				BRBodyModeName(EndMode), Fails.Num() ? *(TEXT(" FAIL: ") + FString::Join(Fails, TEXT("; "))) : TEXT(""));
			UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST %s"), *R.Result);
			Json.Add(FString::Printf(TEXT("{\"case\": \"%s\", \"pass\": %s, \"mass\": %.2f, \"p\": %.3f, \"dv\": %.4f, \"dv_expect\": %.4f, \"peak_along\": %.4f, \"disp1_cm\": %.2f, \"foot_slide_cm\": %.2f, \"startle_cmd_ms\": %.1f, \"startle_kin_ms\": %.1f, \"collapse_t90\": %.3f, \"collapse_t10\": %.3f, \"fall_s\": %.3f, \"lateral_cm\": %.1f, \"ground_s\": %.3f, \"ground_geo_s\": %.3f, \"drop_cm\": %.1f, \"final_along_cm\": %.1f, \"slide_down\": %.3f, \"settle_s\": %.2f, \"end_mode\": \"%s\"}"),
				*R.Case.Id, R.bPass ? TEXT("true") : TEXT("false"), P.MassKg, P.HitNs, Dv, DvExpect, PeakAlong, MaxDisp1, FootSlide, StartleCmdMs, StartleKinMs, T90, T10,
				TFall, FinalLateral, TGround, TGroundGeo, Drop, FinalAlong, SlideDown, SettleS, BRBodyModeName(EndMode)));
			// telemetry CSV for plots / review
			FString Csv = TEXT("t,com_x,com_y,com_z,vx,vy,vz,pelvis_z,head_z,shoulder_elev,neck_deg,mode\n");
			for (const FBRBodyPhysProbe::FSample& S : P.S)
			{
				Csv += FString::Printf(TEXT("%.4f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.2f,%d\n"), S.T - H, S.Com.X, S.Com.Y, S.Com.Z, S.ComVel.X, S.ComVel.Y, S.ComVel.Z,
				                       S.PelvisZ, S.HeadZ, S.ShoulderElev, S.NeckFlexDeg, S.Mode);
			}
			FFileHelper::SaveStringToFile(Csv, *(OutDir / (R.Case.Id + TEXT(".csv"))));
			(R.bPass ? Pass : Fail)++;
		}

		bool Tick()
		{
			UWorld* W = World.Get();
			if (!W)
			{
				return false;
			}
			const double T = Now();
			const double Dt = T - PhaseT;
			if (!bFramed)
			{
				// the streamed sublevels (ground) arrive ~frame 60: wait for the spawner's world-ready + 1 s
				UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
				if ((Sp && !Sp->IsWorldReady()) || Dt < 1.0)
				{
					if (Sp && !Sp->IsWorldReady()) PhaseT = T;
					return true;
				}
				TestFrame(W, FrameArgs, Origin, Fwd, Right);
				bFramed = true;
				UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST frame origin %s forward %s"), *Origin.ToCompactString(), *Fwd.ToCompactString());
			}
			switch (Phase)
			{
			case 0:   // spawn a batch
				if (Next >= Cases.Num())
				{
					Phase = bKeyH ? 5 : 6;
					PhaseT = T;
					break;
				}
				SpawnBatch();
				Phase = 1;
				PhaseT = T;
				break;
			case 1:   // wait for setup + 1.5 s of idle (the powered ragdoll settles into the idle animation)
				if (Dt > 1.5 && AllReady())
				{
					for (FRun& R : Runs) if (UBRBodyPhysComponent* Bp = Comp(R.T.Get())) { Bp->Probe.Reset(); Bp->Probe.bOn = true; }
					Phase = 2;
					PhaseT = T;
					// stills of the first stills case: before
					for (int32 i = 0; i < Runs.Num(); ++i)
					{
						if (Runs[i].Case.bStills && bStills && Runs[i].T.IsValid())
						{
							SeqRun = i;
							LookAt(Runs[i].T->GetPelvisLocation(), Right, 420.f);
							break;
						}
					}
				}
				else if (Dt > 20.0)
				{
					UE_LOG(LogBRBodyPhysTest, Warning, TEXT("BRBODYPHYS_TEST batch not ready after 20 s (variant '%s' missing?)"), *Variant);
					for (FRun& R : Runs) { R.bPass = false; R.Result = TEXT("not ready"); ++Fail; Despawn(W, R.T.Get()); }
					Phase = 0;
					PhaseT = T;
				}
				break;
			case 2:   // baseline 0.5 s, then the hits
				if (SeqRun != INDEX_NONE && SeqN == 0 && Dt > 0.3)
				{
					Shot(FString::Printf(TEXT("%s_0_before"), *Runs[SeqRun].Case.Id));
					SeqN = 1;
				}
				if (Dt > 0.5)
				{
					for (FRun& R : Runs) Hit(R);
					Phase = 3;
					PhaseT = T;
					SeqT0 = T;
				}
				break;
			case 3:   // record
			{
				float Rec = 0.f;
				for (const FRun& R : Runs) Rec = FMath::Max(Rec, R.Case.RecordS);
				if (SeqRun != INDEX_NONE && Runs.IsValidIndex(SeqRun))
				{
					// frame sequence: every 1/15 s for the first 1.2 s, then stills at 2 s and at the end
					const FRun& R = Runs[SeqRun];
					UBRBodyPhysComponent* Bp = Comp(R.T.Get());
					const double Base = (Bp && Bp->Probe.CollapseT > 0.0) ? Bp->Probe.CollapseT : SeqT0;
					const double St = T - Base;
					if (St >= 0.0 && St <= 1.2 && SeqN < 40 && St >= (SeqN - 1) / 15.0)
					{
						Shot(FString::Printf(TEXT("%s_seq_%02d_%04dms"), *R.Case.Id, SeqN, static_cast<int32>(St * 1000.0)));
						++SeqN;
					}
					if (SeqN < 100 && St > 2.0 && SeqN < 60)
					{
						Shot(FString::Printf(TEXT("%s_2s"), *R.Case.Id));
						SeqN = 60;
					}
					if (SeqN < 100 && Dt > Rec - 0.3)
					{
						if (R.T.IsValid()) LookAt(R.T->GetPelvisLocation(), Right, 420.f);
						Shot(FString::Printf(TEXT("%s_end"), *R.Case.Id));
						SeqN = 100;
					}
				}
				if (Dt > Rec)
				{
					for (FRun& R : Runs) Evaluate(R);
					for (FRun& R : Runs) Despawn(W, R.T.Get());
					Runs.Reset();
					SeqRun = INDEX_NONE;
					SeqN = 0;
					Phase = 0;
					PhaseT = T;
				}
				break;
			}
			case 5:   // key H: spawned targets respawn as fresh ones
			{
				UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
				if (!Sp || !BRData::FindSpawnable(TEXT("bodyphys_test")))
				{
					KeyHResult = TEXT("keyh=skipped (no spawnable bodyphys_test)");
					Phase = 6;
					break;
				}
				if (KeyHOld.Num() == 0 && Dt < 0.1)
				{
					ABRHumanTarget* A = SpawnOne(W, Origin, static_cast<float>((-Fwd).Rotation().Yaw - 90.0), Variant);
					KeyHOld.Add(A);
					PhaseT = T;
					break;
				}
				if (KeyHOld.Num() == 1 && KeyHOld[0].IsValid() && Dt > 2.0 && Dt < 2.1)
				{
					// wound + kill it, then key H after it has fallen
					TMap<FString, FString> A;
					A.Add(TEXT("dir"), FString::Printf(TEXT("%f,%f,%f"), Fwd.X, Fwd.Y, Fwd.Z));
					A.Add(TEXT("cns"), TEXT("1"));
					A.Add(TEXT("incap"), TEXT("cns"));
					ApplyHit(KeyHOld[0].Get(), TEXT("head"), TEXT("762"), A);
				}
				if (KeyHOld.Num() == 1 && Dt > 5.0)
				{
					UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST key H (UBRSpawnSubsystem::ResetAll)"));
					Sp->ResetAll();
					KeyHOld.Add(nullptr);   // marker
					PhaseT = T;
					break;
				}
				if (KeyHOld.Num() == 2 && Dt > 2.5)
				{
					const bool bOldGone = !KeyHOld[0].IsValid();
					ABRHumanTarget* Fresh = nullptr;
					float Best = 1e9f;
					for (ABRHumanTarget* A : AllTargets(W))
					{
						const float D = static_cast<float>(FVector::Dist2D(A->GetActorLocation(), Origin));
						if (D < Best) { Best = D; Fresh = A; }
					}
					UBRBodyPhysComponent* Bp = Comp(Fresh);
					const float PelvisUp = Fresh ? static_cast<float>(Fresh->GetPelvisLocation().Z - Fresh->GetActorLocation().Z) : -1.f;
					const bool bOk = bOldGone && Bp && (Bp->GetMode() == EBRBodyMode::Standing || Bp->GetMode() == EBRBodyMode::Animated) && PelvisUp > 70.f && Best < 100.f;   // W8: a fresh body is animation-driven
					KeyHResult = FString::Printf(TEXT("keyh pass=%d old_destroyed=%d fresh=%s mode=%s pelvis_above_feet_cm=%.0f dist_cm=%.0f"), bOk ? 1 : 0, bOldGone ? 1 : 0,
					                             Fresh ? *Fresh->GetName() : TEXT("none"), Bp ? BRBodyModeName(Bp->GetMode()) : TEXT("-"), PelvisUp, Best);
					UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST %s"), *KeyHResult);
					(bOk ? Pass : Fail)++;
					if (Fresh) Despawn(W, Fresh);
					Phase = 6;
				}
				break;
			}
			default:
			{
				FString J = FString::Printf(TEXT("{\"pass\": %d, \"fail\": %d, \"substep_hz\": %.0f, \"fixed_fps\": %d, \"keyh\": \"%s\", \"cases\": [\n  %s\n]}\n"), Pass, Fail,
				                            BRBodyPhysCfg().bGlobalSubstep ? BRBodyPhysCfg().SubstepHz : 0.f, Fixed, *KeyHResult, *FString::Join(Json, TEXT(",\n  ")));
				FFileHelper::SaveStringToFile(J, *(OutDir / TEXT("bodyphys_suite.json")));
				UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_TEST done pass %d fail %d -> %s"), Pass, Fail, *(OutDir / TEXT("bodyphys_suite.json")));
				if (Fixed > 0) FApp::SetUseFixedTimeStep(false);
				if (Cam.IsValid()) Cam->Destroy();
				if (bQuit && GEngine) GEngine->Exec(W, TEXT("quit"));
				return false;
			}
			}
			return true;
		}
	};

	TSharedPtr<FSuite> GSuite;

	/** WOUND's real events: br.human.Shoot <structure> <gun> front (one target per batch; vitals are WOUND's). */
	TArray<FCase> RealCases()
	{
		TArray<FCase> L;
		auto Add = [&L](const TCHAR* Id, const TCHAR* Structure, const TCHAR* Gun, float RecordS) -> FCase&
		{
			FCase C;
			C.Id = Id;
			C.Structure = Structure;
			C.Gun = Gun;
			C.RecordS = RecordS;
			C.bExpectStanding = false;   // WOUND's psychological-stop roll may drop any target
			return L.Add_GetRef(C);
		};
		Add(TEXT("real_lung_p17"), TEXT("lung_r"), TEXT("p17"), 5.f);
		Add(TEXT("real_lung_ar15"), TEXT("lung_r"), TEXT("ar15"), 5.f);
		Add(TEXT("real_lung_m700"), TEXT("lung_r"), TEXT("m700"), 5.f);
		Add(TEXT("real_lung_m82"), TEXT("lung_r"), TEXT("m82"), 5.f);
		{ FCase& C = Add(TEXT("real_brainstem"), TEXT("brainstem"), TEXT("p17"), 6.f); C.bExpectStartle = false; C.bExpectCollapse = true; C.bStills = true; }
		{ FCase& C = Add(TEXT("real_heart"), TEXT("heart"), TEXT("p17"), 24.f); C.bExpectCollapse = true; C.bStills = true; }
		{ FCase& C = Add(TEXT("real_femur"), TEXT("femur_l"), TEXT("m700"), 7.f); C.bExpectCollapse = true; C.ExpectSide = -1; C.bStills = true; }
		{ FCase& C = Add(TEXT("real_cord"), TEXT("cord_T8"), TEXT("ar15"), 7.f); C.bExpectCollapse = true; }
		return L;
	}

	TArray<FCase> DefaultCases()
	{
		TArray<FCase> L;
		auto Add = [&L](const TCHAR* Id, const TCHAR* Bone, const TCHAR* Cal) -> FCase&
		{
			FCase C;
			C.Id = Id;
			C.Bone = Bone;
			C.Cal = Cal;
			return L.Add_GetRef(C);
		};
		// whole-body momentum (full deposit = the report's upper bound), standing, conscious
		Add(TEXT("dv_9mm"), TEXT("spine_03"), TEXT("9mm"));
		Add(TEXT("dv_556"), TEXT("spine_03"), TEXT("556"));
		Add(TEXT("dv_762"), TEXT("spine_03"), TEXT("762"));
		{ FCase& C = Add(TEXT("dv_50bmg"), TEXT("spine_03"), TEXT("50bmg")); C.bStills = true; }
		Add(TEXT("arm_762"), TEXT("lowerarm_r"), TEXT("762"));
		// CNS: flaccid in the same frame, no startle
		{ FCase& C = Add(TEXT("cns_head"), TEXT("head"), TEXT("9mm")); C.Args.Add(TEXT("cns"), TEXT("1")); C.Args.Add(TEXT("incap"), TEXT("cns"));
		  C.bExpectStartle = false; C.bExpectCollapse = true; C.bExpectStanding = false; C.bStills = true; }
		// circulatory: heart hit, the target keeps acting, then cannot stand (scripted at +2 s), unconscious, dead
		{ FCase& C = Add(TEXT("circ_heart"), TEXT("spine_03"), TEXT("9mm")); C.VitalsAt = 2.f; C.UnconsciousAt = 2.6f; C.DeadAt = 5.f; C.RecordS = 9.f;
		  C.bExpectCollapse = true; C.bExpectStanding = false; C.bStills = true; }
		// structural: femur -> the leg buckles
		{ FCase& C = Add(TEXT("struct_femur"), TEXT("thigh_l"), TEXT("762")); C.Args.Add(TEXT("struct"), TEXT("femur_l"));
		  C.bExpectCollapse = true; C.bExpectStanding = false; C.bStills = true; C.ExpectSide = -1; }
		// lower cord: legs go, upper body active
		{ FCase& C = Add(TEXT("cord_t8"), TEXT("spine_02"), TEXT("556")); C.Args.Add(TEXT("cord"), TEXT("T8")); C.bExpectCollapse = true; C.bExpectStanding = false; C.bStills = true; }
		// psychological stop: controlled drop
		{ FCase& C = Add(TEXT("psych_drop"), TEXT("spine_02"), TEXT("9mm")); C.Args.Add(TEXT("psych"), TEXT("1")); C.Args.Add(TEXT("incap"), TEXT("psych"));
		  C.Args.Add(TEXT("incapdelay"), TEXT("0.6")); C.bExpectStanding = false; C.RecordS = 7.f; C.bStills = true; }
		// unconscious collapse straight from standing (hypovolemic syncope)
		{ FCase& C = Add(TEXT("syncope"), TEXT("thigh_r"), TEXT("9mm")); C.UnconsciousAt = 1.f; C.RecordS = 7.f; C.bExpectCollapse = true; C.bExpectStanding = false; }
		// GORE stand-ins (OnSever right after a .50 BMG hit): leg -> fall onto the stump side; arm -> no protective use;
		// head -> flaccid in the same frame
		{ FCase& C = Add(TEXT("sever_leg"), TEXT("calf_r"), TEXT("50bmg")); C.SeverJoint = TEXT("calf_r"); C.bExpectCollapse = true;
		  C.bExpectStanding = false; C.ExpectSide = 1; C.bStills = true; }
		{ FCase& C = Add(TEXT("sever_arm"), TEXT("lowerarm_l"), TEXT("50bmg")); C.SeverJoint = TEXT("lowerarm_l"); C.bExpectStanding = false; }
		{ FCase& C = Add(TEXT("sever_head"), TEXT("head"), TEXT("50bmg")); C.SeverJoint = TEXT("neck_02"); C.Args.Add(TEXT("cns"), TEXT("1"));
		  C.bExpectStartle = false; C.bExpectCollapse = true; C.bExpectStanding = false; }
		return L;
	}

	// ---------------------------------------------------------------------------------------------------------------
	// perf

	struct FPerf : public TSharedFromThis<FPerf>
	{
		TWeakObjectPtr<UWorld> World;
		TArray<int32> Counts;
		TArray<bool> Dead;          // "10d": the targets are killed (CNS) and left to settle / sleep before measuring
		int32 Ci = 0;
		float HoldS = 6.f;
		FString OutDir, Variant;
		bool bQuit = false;
		int32 Phase = 0;
		double PhaseT = 0.0, LastWall = 0.0;
		TArray<TWeakObjectPtr<ABRHumanTarget>> Ts;
		TArray<float> FrameMs;
		FTSTicker::FDelegateHandle Handle;
		FVector Origin, Fwd, Right;
		TArray<FString> Lines;
		bool bShotUi = true;
		TMap<FString, FString> FrameArgs;
		bool bFramed = false;

		bool Tick()
		{
			UWorld* W = World.Get();
			if (!W)
			{
				return false;
			}
			const double T = W->GetTimeSeconds();
			const double Wall = FPlatformTime::Seconds();
			if (!bFramed)
			{
				UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
				if ((Sp && !Sp->IsWorldReady()) || T - PhaseT < 1.0)
				{
					if (Sp && !Sp->IsWorldReady()) PhaseT = T;
					return true;
				}
				TestFrame(W, FrameArgs, Origin, Fwd, Right);
				bFramed = true;
			}
			switch (Phase)
			{
			case 0:
			{
				if (Ci >= Counts.Num())
				{
					FFileHelper::SaveStringToFile(FString::Join(Lines, TEXT("\n")) + TEXT("\n"), *(OutDir / TEXT("bodyphys_perf.txt")));
					UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_PERF done -> %s"), *(OutDir / TEXT("bodyphys_perf.txt")));
					if (bQuit && GEngine) GEngine->Exec(W, TEXT("quit"));
					return false;
				}
				const int32 N = Counts[Ci];
				const int32 Cols = FMath::Max(1, FMath::CeilToInt(FMath::Sqrt(static_cast<float>(N))));
				for (int32 i = 0; i < N; ++i)
				{
					const FVector At = Origin + Fwd * (300.f * (i / Cols)) + Right * (300.f * (i % Cols));
					Ts.Add(SpawnOne(W, At, static_cast<float>((-Fwd).Rotation().Yaw - 90.0), Variant));
				}
				Phase = 1;
				PhaseT = T;
				break;
			}
			case 1:   // warm up 3 s (dead: hit at 1 s, settle until 7 s), then measure
				if (Dead[Ci] && T - PhaseT > 1.0 && T - PhaseT < 1.05)
				{
					TMap<FString, FString> A;
					A.Add(TEXT("dir"), FString::Printf(TEXT("%f,%f,%f"), Fwd.X, Fwd.Y, Fwd.Z));
					A.Add(TEXT("cns"), TEXT("1"));
					A.Add(TEXT("incap"), TEXT("cns"));
					for (const TWeakObjectPtr<ABRHumanTarget>& Tg : Ts) if (Tg.IsValid()) ApplyHit(Tg.Get(), TEXT("head"), TEXT("9mm"), A);
				}
				if (T - PhaseT > (Dead[Ci] ? 7.0 : 3.0))
				{
					FrameMs.Reset();
					Phase = 2;
					PhaseT = T;
					LastWall = Wall;
					if (GEngine) GEngine->Exec(W, TEXT("stat chaos"));
				}
				break;
			case 2:
			{
				FrameMs.Add(static_cast<float>((Wall - LastWall) * 1000.0));
				LastWall = Wall;
				if (bShotUi && T - PhaseT > HoldS * 0.5 && T - PhaseT < HoldS * 0.5 + 0.05)
				{
					FScreenshotRequest::RequestScreenshot(OutDir / FString::Printf(TEXT("perf_%02d%s_statchaos.png"), Counts[Ci], Dead[Ci] ? TEXT("d") : TEXT("")), true, false);
				}
				if (T - PhaseT > HoldS)
				{
					if (GEngine) GEngine->Exec(W, TEXT("stat chaos"));   // toggle off
					FrameMs.Sort();
					float Sum = 0.f;
					for (float F : FrameMs) Sum += F;
					const int32 N = FrameMs.Num();
					int32 Bodies = 0, Awake = 0;
					for (const TWeakObjectPtr<ABRHumanTarget>& A : Ts)
					{
						if (A.IsValid() && A->GetBody()) { Bodies += A->GetBody()->Bodies.Num(); }
					}
					Awake = UBRBodyPhysComponent::NumAwake();
					const UPhysicsSettings* PS = UPhysicsSettings::Get();
					const FString L = FString::Printf(TEXT("targets=%d%s bodies=%d awake=%d substep=%d hz=%.0f frames=%d frame_ms_avg=%.2f p50=%.2f p90=%.2f p99=%.2f max=%.2f"),
					                                  Counts[Ci], Dead[Ci] ? TEXT("(dead,settled)") : TEXT(""), Bodies, Awake, PS->bSubstepping ? 1 : 0, PS->MaxSubstepDeltaTime > 0.f ? 1.f / PS->MaxSubstepDeltaTime : 0.f, N,
					                                  N ? Sum / N : 0.f, N ? FrameMs[N / 2] : 0.f, N ? FrameMs[(N * 9) / 10] : 0.f, N ? FrameMs[FMath::Min(N - 1, (N * 99) / 100)] : 0.f,
					                                  N ? FrameMs.Last() : 0.f);
					Lines.Add(L);
					UE_LOG(LogBRBodyPhysTest, Log, TEXT("BRBODYPHYS_PERF %s"), *L);
					for (const TWeakObjectPtr<ABRHumanTarget>& A : Ts) Despawn(W, A.Get());
					Ts.Reset();
					++Ci;
					Phase = 3;
					PhaseT = T;
				}
				break;
			}
			case 3:
				if (T - PhaseT > 1.0) { Phase = 0; }
				break;
			default:
				return false;
			}
			return true;
		}
	};
	TSharedPtr<FPerf> GPerf;
}

using namespace BRBodyPhysTest;

static void CmdTestHit(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W || Args.Num() < 2)
	{
		Ar.Log(TEXT("usage: br.human.TestHit <bone> <calibre|gun> [target=all|nearest|N] [dir=x,y,z] [frac=1] [cns=1] [cord=T8] [struct=femur_l] [psych=1] [incap=cns|circulatory|psych|structural] [incapDelay=s] [publish=1]"));
		return;
	}
	const TMap<FString, FString> A = Kv(Args, 2);
	const TArray<ABRHumanTarget*> Ts = Pick(W, A.FindRef(TEXT("target")).IsEmpty() ? TEXT("nearest") : A.FindRef(TEXT("target")));
	if (Ts.Num() == 0)
	{
		Ar.Log(TEXT("no human target"));
		return;
	}
	for (ABRHumanTarget* T : Ts)
	{
		Ar.Log(ApplyHit(T, FName(*Args[0]), Args[1], A));
	}
}

static void CmdTestSever(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W || Args.Num() < 1)
	{
		Ar.Log(TEXT("usage: br.human.TestSever <joint bone> [target=..]  (GORE stand-in: hides the limb, broadcasts OnSever)"));
		return;
	}
	const TMap<FString, FString> A = Kv(Args, 1);
	for (ABRHumanTarget* T : Pick(W, A.FindRef(TEXT("target")).IsEmpty() ? TEXT("nearest") : A.FindRef(TEXT("target"))))
	{
		T->GetBody()->HideBoneByName(FName(*Args[0]), EPhysBodyOp::PBO_None);
		T->OnSever.Broadcast(FName(*Args[0]), nullptr);
		Ar.Log(FString::Printf(TEXT("%s: sever %s"), *T->GetName(), *Args[0]));
	}
}

static void CmdTestVitals(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W)
	{
		return;
	}
	const TMap<FString, FString> A = Kv(Args, 0);
	for (ABRHumanTarget* T : Pick(W, A.FindRef(TEXT("target"))))
	{
		UBRBodyPhysComponent* Bp = Comp(T);
		if (!Bp) continue;
		if (A.Contains(TEXT("clear")))
		{
			Bp->ClearVitalsOverride();
			Ar.Log(FString::Printf(TEXT("%s: vitals override cleared"), *T->GetName()));
			continue;
		}
		const FBRVitals V = VitalsFromArgs(Bp->GetVitalsOverride() ? *Bp->GetVitalsOverride() : T->Vitals, A);
		Bp->SetVitalsOverride(V);
		if (V.State == EBRConsciousness::Dead) Bp->HandleDeath();
		Ar.Log(FString::Printf(TEXT("%s: vitals tone %.2f stand %d state %d"), *T->GetName(), V.Tone, V.bCanStand ? 1 : 0, static_cast<int32>(V.State)));
	}
}

static void CmdPhysInfo(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W) return;
	for (ABRHumanTarget* T : AllTargets(W))
	{
		UBRBodyPhysComponent* Bp = Comp(T);
		Ar.Log(Bp ? Bp->Describe() : FString::Printf(TEXT("%s: no BRBodyPhysComponent"), *T->GetName()));
	}
	const UPhysicsSettings* PS = UPhysicsSettings::Get();
	Ar.Log(FString::Printf(TEXT("substepping %d max dt %.4f max substeps %d awake %d"), PS->bSubstepping ? 1 : 0, PS->MaxSubstepDeltaTime, PS->MaxSubsteps,
	                       UBRBodyPhysComponent::NumAwake()));
}

static void CmdSubstep(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	const int32 M = Args.Num() ? FCString::Atoi(*Args[0]) : -1;
	UBRBodyPhysComponent::SetSubstepOverride(M);
	const UPhysicsSettings* PS = UPhysicsSettings::Get();
	Ar.Log(FString::Printf(TEXT("substep override %d -> substepping %d (%.0f Hz x %d)"), M, PS->bSubstepping ? 1 : 0,
	                       PS->MaxSubstepDeltaTime > 0.f ? 1.f / PS->MaxSubstepDeltaTime : 0.f, PS->MaxSubsteps));
}

static void CmdSpawnTest(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W) return;
	const TMap<FString, FString> A = Kv(Args, 0);
	FVector O, F, R;
	TestFrame(W, A, O, F, R);
	const int32 N = A.Contains(TEXT("count")) ? FMath::Clamp(FCString::Atoi(*A[TEXT("count")]), 1, 64) : 1;
	const float Sp = A.Contains(TEXT("spacing")) ? FCString::Atof(*A[TEXT("spacing")]) * 100.f : 250.f;
	const float Yaw = A.Contains(TEXT("yaw")) ? FCString::Atof(*A[TEXT("yaw")]) : static_cast<float>((-F).Rotation().Yaw - 90.0);
	for (int32 i = 0; i < N; ++i)
	{
		ABRHumanTarget* T = SpawnOne(W, O + R * (Sp * (i - (N - 1) * 0.5f)), Yaw, A.FindRef(TEXT("variant")));
		Ar.Log(T ? FString::Printf(TEXT("spawned %s at %s"), *T->GetName(), *T->GetActorLocation().ToCompactString()) : TEXT("spawn failed"));
	}
}

static void CmdSuite(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W) return;
	const TMap<FString, FString> A = Kv(Args, 0);
	GSuite = MakeShared<FSuite>();
	FSuite& S = *GSuite;
	S.World = W;
	S.OutDir = A.Contains(TEXT("out")) ? A[TEXT("out")] : FPaths::ProjectSavedDir() / TEXT("BodyPhysTest");
	S.Variant = A.FindRef(TEXT("variant"));
	S.bStills = !A.Contains(TEXT("stills")) || A[TEXT("stills")] != TEXT("0");
	S.bQuit = A.Contains(TEXT("quit")) && A[TEXT("quit")] != TEXT("0");
	S.bKeyH = !A.Contains(TEXT("keyh")) || A[TEXT("keyh")] != TEXT("0");
	S.Fixed = A.Contains(TEXT("fixed")) ? FCString::Atoi(*A[TEXT("fixed")]) : 60;
	S.Batch = A.Contains(TEXT("batch")) ? FMath::Max(1, FCString::Atoi(*A[TEXT("batch")])) : 4;
	S.bReal = A.Contains(TEXT("real")) && A[TEXT("real")] != TEXT("0");
	if (S.bReal)
	{
		S.Batch = 1;     // br.human.Shoot aims at the first human target
		S.bKeyH = false;
	}
	S.FrameArgs = A;
	S.Cases = S.bReal ? RealCases() : DefaultCases();
	if (A.Contains(TEXT("cases")))
	{
		TArray<FString> Want;
		A[TEXT("cases")].Replace(TEXT("+"), TEXT(",")).ParseIntoArray(Want, TEXT(","));   // '+' survives -ExecCmds
		S.Cases = S.Cases.FilterByPredicate([&Want](const FCase& C) { return Want.Contains(C.Id); });
	}
	S.Start();
	Ar.Log(FString::Printf(TEXT("BodyPhys suite started: %d cases -> %s"), S.Cases.Num(), *S.OutDir));
}

static void CmdPerf(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar)
{
	if (!W) return;
	const TMap<FString, FString> A = Kv(Args, 0);
	GPerf = MakeShared<FPerf>();
	FPerf& P = *GPerf;
	P.World = W;
	P.OutDir = A.Contains(TEXT("out")) ? A[TEXT("out")] : FPaths::ProjectSavedDir() / TEXT("BodyPhysTest");
	IFileManager::Get().MakeDirectory(*P.OutDir, true);
	P.Variant = A.FindRef(TEXT("variant"));
	P.bQuit = A.Contains(TEXT("quit")) && A[TEXT("quit")] != TEXT("0");
	P.bShotUi = !A.Contains(TEXT("stills")) || A[TEXT("stills")] != TEXT("0");
	P.HoldS = A.Contains(TEXT("holds")) ? FCString::Atof(*A[TEXT("holds")]) : 6.f;
	TArray<FString> Cs;
	(A.Contains(TEXT("counts")) ? A[TEXT("counts")] : FString(TEXT("0,1,5,10"))).Replace(TEXT("+"), TEXT(",")).ParseIntoArray(Cs, TEXT(","));
	for (const FString& C : Cs)
	{
		P.Counts.Add(FCString::Atoi(*C));
		P.Dead.Add(C.EndsWith(TEXT("d")));
	}
	P.FrameArgs = A;
	P.PhaseT = W->GetTimeSeconds();
	TWeakPtr<FPerf> Weak = GPerf;
	P.Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float) { TSharedPtr<FPerf> S = Weak.Pin(); return S.IsValid() && S->Tick(); }));
	Ar.Log(TEXT("BodyPhys perf test started"));
}

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpTestHit(TEXT("br.human.TestHit"),
	TEXT("br.human.TestHit <bone> <calibre|gun> [target=..] [dir=x,y,z] [frac=1] [cns=1] [cord=T8] [struct=femur_l] [psych=1] [incap=..] [incapDelay=s] [publish=1]"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdTestHit));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpVitals(TEXT("br.human.TestVitals"),
	TEXT("br.human.TestVitals [target=..] [tone=] [stand=] [state=alert|impaired|unconscious|dead] [armL=] [armR=] [cause=] | clear"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdTestVitals));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpSever(TEXT("br.human.TestSever"), TEXT("br.human.TestSever <joint> [target=..]: GORE stand-in (OnSever)"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdTestSever));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpInfo(TEXT("br.human.PhysInfo"), TEXT("br.human.PhysInfo: body physics state of every human target"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdPhysInfo));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpSub(TEXT("br.human.Substep"), TEXT("br.human.Substep -1 (data) | 0 (off) | 1 (on)"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdSubstep));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpSpawn(TEXT("br.human.SpawnTest"), TEXT("br.human.SpawnTest [count=1] [variant=] [spacing=m] [at=x,y,z] [yaw=]"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdSpawnTest));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpSuite(TEXT("br.human.PhysSuite"), TEXT("br.human.PhysSuite [cases=a,b] [out=dir] [stills=1] [fixed=60] [variant=] [at=x,y,z] [batch=4] [keyh=1] [quit=1]"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdSuite));
static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBpPerf(TEXT("br.human.PerfTest"), TEXT("br.human.PerfTest [counts=0,1,5,10] [holdS=6] [out=dir] [variant=] [quit=1]"),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&CmdPerf));

// ---------------------------------------------------------------------------------------------------------------------
// test behaviour "bodyphys_testhit" (real shot path -> minimal wound event; WOUND's "human" behaviour replaces it)

BR_REGISTER_BEHAVIOUR("bodyphys_testhit", UBRBodyPhysTestHitBehaviour)

void UBRBodyPhysTestHitBehaviour::Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec)
{
	DepositFraction = FMath::Clamp(static_cast<float>(BRData::Num(Params, TEXT("depositFraction"), 1.0)), 0.f, 1.f);
}

FBRHitResponse UBRBodyPhysTestHitBehaviour::OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	FBRHitResponse R;
	ABRHumanTarget* T = Cast<ABRHumanTarget>(GetOwner());
	UBRBodyPhysComponent* Bp = Comp(T);
	if (!T || !Bp)
	{
		return R;
	}
	FBRWoundEvent W;
	W.Id = T->NextWoundId++;
	W.Time = GetWorld()->GetTimeSeconds();
	W.EntryWorld = Bullet.PointCm;
	W.EntryNormal = Bullet.Normal;
	W.DirWorld = Bullet.Dir;
	W.EntryBone = T->BodyBoneFor(Hit.BoneName.IsNone() ? T->NearestBone(Bullet.PointCm) : Hit.BoneName);
	W.EntryRefPose = T->WorldToRefPose(W.EntryBone, W.EntryWorld);
	W.ImpactSpeedMs = Bullet.SpeedMs;
	W.BulletMassKg = Bullet.MassKg;
	W.BulletDiameterM = Bullet.DiameterM;
	W.ExitSpeedMs = Bullet.SpeedMs * (1.f - DepositFraction);
	W.bExit = DepositFraction < 0.999f;
	W.MomentumDepositedNs = Bullet.Dir * Bullet.MassKg * Bullet.SpeedMs * DepositFraction;
	W.DepositedJ = 0.5f * Bullet.MassKg * (Bullet.SpeedMs * Bullet.SpeedMs - W.ExitSpeedMs * W.ExitSpeedMs);
	Bp->HandleWound(W);
	R.bHandled = true;
	R.bPerforated = false;   // the test behaviour stops the bullet (WOUND computes exits)
	return R;
}
