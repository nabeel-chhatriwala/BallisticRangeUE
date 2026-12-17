// BRHostileConsole.cpp — W13 HOSTILE console (tests, scouting, debugging; Free Range or a mission):
//   br.hostile.Spawn <spawnId> [role=hostile] [weapon=pistol] [prop=] [carry=] [behaviour=] [trigger=] [delay=a,b] [telegraph=a,b]
//                    [standdown=p] [stance=stand|kneel|prone] [target=player|<i>] [difficulty=0..2] [dist=8] [bearing=0] [at=x,y,z] [yaw=deg]
//   br.hostile.Threat <i|all>   br.hostile.Surrender <i|all>   br.hostile.Hold <i|all> 0|1   br.hostile.List
//   br.hostile.Cmd drop|hands|down        (as the player, from the player's position; = the verbal command key)
//   br.hostile.Move <i> x y [speedMs]     br.hostile.Held <i> <item|none>   br.hostile.Target <i> player|<j>
//   br.hostile.Pose <i> <pose|none> [item] (contact sheets: waist blade aim low side slung kneel prone kneel_aim prone_aim
//                    phone_up phone_ear camera radio hold surrender kneel_hands)
//   br.hostile.At <i> <worldTime>         (GetThreatStateAt)   br.hostile.Despawn [i|all]
//   br.hostile.HitTest <weapon> <distM> [difficulty] [n] [cover 0|1] (fire-model hit rate against the player body; cover=1 traces the world)
//   br.hostile.Perf                       (game-thread ms per armed person)
//   br.player.God 0|1   br.player.Combat 0|1   br.player.Info   br.player.Hit <weapon>   br.player.Cmd drop|hands|down
#include "Human/BRHostileTypes.h"

#include "Human/BRHumanTarget.h"
#include "Human/BRHumanBrainComponent.h"
#include "Campaign/BRPlayerAgentComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/Engine.h"
#include "GameFramework/PlayerController.h"
#include "Components/SkeletalMeshComponent.h"

namespace BRHostileConsoleLocal
{
	TArray<TWeakObjectPtr<ABRHumanTarget>> GSpawned;

	TMap<FString, FString> Kv(const TArray<FString>& Args, int32 First)
	{
		TMap<FString, FString> M;
		for (int32 i = First; i < Args.Num(); ++i)
		{
			FString K, V;
			if (Args[i].Split(TEXT("="), &K, &V)) M.Add(K.ToLower(), V);
		}
		return M;
	}

	void Pick(UWorld* W, const FString& Sel, TArray<UBRHostileComponent*>& Out)
	{
		TArray<UBRHostileComponent*> All;
		BRHostileReg::All(W, All);
		Out.Reset();
		if (Sel.IsEmpty() || Sel == TEXT("all"))
		{
			Out = All;
			return;
		}
		if (Sel.IsNumeric())
		{
			const int32 I = FCString::Atoi(*Sel);
			if (All.IsValidIndex(I)) Out.Add(All[I]);
			return;
		}
		for (UBRHostileComponent* C : All)
		{
			if (C->GetOwner() && C->GetOwner()->GetName().Contains(Sel)) Out.Add(C);
		}
	}

	EBRCampaignRole RoleOf(const FString& S)
	{
		const FString L = S.ToLower();
		if (L == TEXT("civilian")) return EBRCampaignRole::Civilian;
		if (L == TEXT("vip")) return EBRCampaignRole::Vip;
		if (L == TEXT("agent")) return EBRCampaignRole::Agent;
		if (L == TEXT("suspect")) return EBRCampaignRole::Suspect;
		if (L == TEXT("none")) return EBRCampaignRole::None;
		return EBRCampaignRole::Hostile;
	}

	TSharedPtr<FJsonValue> RangeVal(const FString& V)
	{
		FString A, B;
		if (V.Split(TEXT(","), &A, &B))
		{
			TArray<TSharedPtr<FJsonValue>> Arr = { MakeShared<FJsonValueNumber>(FCString::Atod(*A)), MakeShared<FJsonValueNumber>(FCString::Atod(*B)) };
			return MakeShared<FJsonValueArray>(Arr);
		}
		return MakeShared<FJsonValueNumber>(FCString::Atod(*V));
	}

	void Spawn(const TArray<FString>& Args, UWorld* W)
	{
		if (Args.Num() < 1 || !W)
		{
			UE_LOG(LogBRHostile, Display, TEXT("usage: br.hostile.Spawn <spawnId> role=hostile weapon=pistol dist=8 [bearing=0] [behaviour=attack] ..."));
			return;
		}
		UBRSpawnSubsystem* S = W->GetSubsystem<UBRSpawnSubsystem>();
		APawn* P = UGameplayStatics::GetPlayerPawn(W, 0);
		if (!S || !P)
		{
			return;
		}
		const TMap<FString, FString> M = Kv(Args, 1);
		FVector Eye;
		FRotator Rot;
		P->GetActorEyesViewPoint(Eye, Rot);
		FVector At;
		if (const FString* A = M.Find(TEXT("at")))
		{
			TArray<FString> Xs;
			A->ParseIntoArray(Xs, TEXT(","));
			At = FVector(Xs.Num() > 0 ? FCString::Atod(*Xs[0]) : 0.0, Xs.Num() > 1 ? FCString::Atod(*Xs[1]) : 0.0, Xs.Num() > 2 ? FCString::Atod(*Xs[2]) : P->GetActorLocation().Z);
		}
		else
		{
			const float Dist = M.Contains(TEXT("dist")) ? FCString::Atof(*M[TEXT("dist")]) : 8.f;
			const float Brg = M.Contains(TEXT("bearing")) ? FCString::Atof(*M[TEXT("bearing")]) : 0.f;
			At = P->GetActorLocation() + FRotator(0.0, Rot.Yaw + Brg, 0.0).Vector() * Dist * 100.0;
		}
		const float Yaw = M.Contains(TEXT("yaw")) ? FCString::Atof(*M[TEXT("yaw")]) : FMath::RadiansToDegrees(FMath::Atan2(P->GetActorLocation().Y - At.Y, P->GetActorLocation().X - At.X));
		FString Info;
		AActor* A = S->Spawn(FName(*Args[0]), FTransform(FRotator(0.f, Yaw, 0.f), At), nullptr, true, false, &Info);
		ABRHumanTarget* H = Cast<ABRHumanTarget>(A);
		if (!H)
		{
			UE_LOG(LogBRHostile, Warning, TEXT("br.hostile.Spawn: %s is not a human (%s)"), *Args[0], *Info);
			if (A) A->Destroy();
			return;
		}
		TSharedPtr<FJsonObject> Spec = MakeShared<FJsonObject>();
		for (const TCHAR* K : { TEXT("weapon"), TEXT("prop"), TEXT("carry"), TEXT("target"), TEXT("behaviour"), TEXT("trigger"), TEXT("stance") })
		{
			if (const FString* V = M.Find(K)) Spec->SetStringField(K, *V);
		}
		for (const TCHAR* K : { TEXT("standdown"), TEXT("accuracy"), TEXT("speed") })
		{
			if (const FString* V = M.Find(K)) Spec->SetNumberField(K, FCString::Atod(**V));
		}
		for (const TCHAR* K : { TEXT("delay"), TEXT("telegraph") })
		{
			if (const FString* V = M.Find(K)) Spec->SetField(K, RangeVal(*V));
		}
		const EBRCampaignRole Role = RoleOf(M.Contains(TEXT("role")) ? M[TEXT("role")] : TEXT("hostile"));
		const int32 Diff = M.Contains(TEXT("difficulty")) ? FCString::Atoi(*M[TEXT("difficulty")]) : 1;
		UBRHostileComponent* C = UBRHostileComponent::Arm(H, Spec, Role, Diff);
		GSpawned.Add(H);
		if (const FString* La = M.Find(TEXT("lookat")))
		{
			// tests: "lookAt" a person by br.hostile index (missions name a mission actor in the arm spec instead)
			TArray<UBRHostileComponent*> J;
			Pick(W, *La, J);
			if (J.Num() > 0 && C && J[0] != C) FBRHostileImpl::SetLookAt(C, J[0]->GetOwner());
		}
		TArray<UBRHostileComponent*> All;
		BRHostileReg::All(W, All);
		UE_LOG(LogBRHostile, Display, TEXT("br.hostile.Spawn #%d %s at %s yaw %.0f: %s"), All.IndexOfByKey(C), *H->GetName(), *At.ToCompactString(), Yaw, C ? *C->Describe() : TEXT("?"));
	}

	void Each(const TArray<FString>& Args, UWorld* W, TFunctionRef<void(UBRHostileComponent*)> Fn)
	{
		TArray<UBRHostileComponent*> Sel;
		Pick(W, Args.Num() > 0 ? Args[0] : FString(TEXT("all")), Sel);
		for (UBRHostileComponent* C : Sel) Fn(C);
	}

	FAutoConsoleCommandWithWorldAndArgs CSpawn(TEXT("br.hostile.Spawn"), TEXT("W13 HOSTILE: spawn an armed / prop-holding person (see Human/BRHostileConsole.cpp)"),
	                                         FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { Spawn(A, W); }));
	FAutoConsoleCommandWithWorldAndArgs CThreat(TEXT("br.hostile.Threat"), TEXT("W13 HOSTILE: StartThreat on <i|all>"),
	                                          FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { Each(A, W, [](UBRHostileComponent* C) { C->StartThreat(); }); }));
	FAutoConsoleCommandWithWorldAndArgs CSurr(TEXT("br.hostile.Surrender"), TEXT("W13 HOSTILE: scripted Surrender on <i|all>"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { Each(A, W, [](UBRHostileComponent* C) { C->Surrender(); }); }));
	FAutoConsoleCommandWithWorldAndArgs CHold(TEXT("br.hostile.Hold"), TEXT("W13 HOSTILE: Hold <i|all> 0|1"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                        {
		                                        const bool bOn = A.Num() < 2 || FCString::Atoi(*A[1]) != 0;
		                                        Each(A, W, [bOn](UBRHostileComponent* C) { C->Hold(bOn); });
	                                        }));
	FAutoConsoleCommandWithWorldAndArgs CList(TEXT("br.hostile.List"), TEXT("W13 HOSTILE: list mission people (index, state, held, timeline)"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	                                        {
		                                        TArray<UBRHostileComponent*> All;
		                                        BRHostileReg::All(W, All);
		                                        UE_LOG(LogBRHostile, Display, TEXT("BRHOSTILE list: %d people"), All.Num());
		                                        for (int32 i = 0; i < All.Num(); ++i) UE_LOG(LogBRHostile, Display, TEXT("BRHOSTILE #%d %s"), i, *All[i]->Describe());
	                                        }));
	FAutoConsoleCommandWithWorldAndArgs CCmd(TEXT("br.hostile.Cmd"), TEXT("W13 HOSTILE: verbal command drop|hands|down from the player's position (BroadcastCommand, no voice line)"),
	                                       FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                       {
		                                       APawn* P = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
		                                       if (!P) return;
		                                       UBRHostileComponent::BroadcastCommand(W, P->GetActorLocation(), FName(A.Num() > 0 ? *A[0] : TEXT("drop")), BRHostileCfg().CommandRadiusM);
	                                       }));
	FAutoConsoleCommandWithWorldAndArgs CMove(TEXT("br.hostile.Move"), TEXT("W13 HOSTILE: MoveTo <i> x y [speedMs] (world cm)"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                        {
		                                        if (A.Num() < 3) return;
		                                        const FVector To(FCString::Atod(*A[1]), FCString::Atod(*A[2]), 0.0);
		                                        const float Sp = A.Num() > 3 ? FCString::Atof(*A[3]) : 1.4f;
		                                        Each(A, W, [&](UBRHostileComponent* C) { C->MoveTo(To, Sp); });
	                                        }));
	FAutoConsoleCommandWithWorldAndArgs CHeld(TEXT("br.hostile.Held"), TEXT("W13 HOSTILE: SetHeld <i> <item|none>"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                        {
		                                        if (A.Num() < 2) return;
		                                        const FName It(*A[1]);
		                                        Each(A, W, [&](UBRHostileComponent* C) { C->SetHeld(It); });
	                                        }));
	FAutoConsoleCommandWithWorldAndArgs CTarget(TEXT("br.hostile.Target"), TEXT("W13 HOSTILE: SetTarget <i> player|<j>"),
	                                          FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                          {
		                                          if (A.Num() < 2) return;
		                                          AActor* T = nullptr;
		                                          if (A[1] != TEXT("player"))
		                                          {
			                                          TArray<UBRHostileComponent*> J;
			                                          Pick(W, A[1], J);
			                                          T = J.Num() > 0 ? J[0]->GetOwner() : nullptr;
		                                          }
		                                          else
		                                          {
			                                          T = UGameplayStatics::GetPlayerPawn(W, 0);
		                                          }
		                                          Each(A, W, [T](UBRHostileComponent* C) { C->SetTarget(T); });
	                                          }));
	FAutoConsoleCommandWithWorldAndArgs CPose(TEXT("br.hostile.Pose"), TEXT("W13 HOSTILE (tests): Pose <i> <pose|none> [item] - a fixed pose with the item in the hand; holds the state machine"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                        {
		                                        if (A.Num() < 2) return;
		                                        const FName Pz = A[1] == TEXT("none") ? NAME_None : FName(*A[1]);
		                                        const FName It = A.Num() > 2 ? FName(*A[2]) : NAME_None;
		                                        TArray<UBRHostileComponent*> Sel;
		                                        Pick(W, A[0], Sel);
		                                        for (UBRHostileComponent* C : Sel)
		                                        {
			                                        C->Hold(!Pz.IsNone());
			                                        if (!It.IsNone()) C->SetHeld(It);
			                                        FBRHostileImpl::SetDebugPose(C, Pz);
		                                        }
	                                        }));
	FAutoConsoleCommandWithWorldAndArgs CAt(TEXT("br.hostile.At"), TEXT("W13 HOSTILE: At <i> <worldTime> -> GetThreatStateAt"),
	                                      FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                      {
		                                      if (A.Num() < 2) return;
		                                      const double T = FCString::Atod(*A[1]);
		                                      Each(A, W, [T](UBRHostileComponent* C)
		                                      {
			                                      UE_LOG(LogBRHostile, Display, TEXT("BRHOSTILE at %s t=%.3f: %s (now %s, threat %d)"), *GetNameSafe(C->GetOwner()), T,
			                                             BRHostileReg::StateName(C->GetThreatStateAt(T)), BRHostileReg::StateName(C->GetThreatState()), C->WasThreatAt(T) ? 1 : 0);
		                                      });
	                                      }));
	FAutoConsoleCommandWithWorldAndArgs CDespawn(TEXT("br.hostile.Despawn"), TEXT("W13 HOSTILE: despawn people spawned by br.hostile.Spawn ([i|all])"),
	                                           FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                           {
		                                           TArray<UBRHostileComponent*> Sel;
		                                           Pick(W, A.Num() > 0 ? A[0] : FString(TEXT("all")), Sel);
		                                           UBRSpawnSubsystem* S = W ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
		                                           for (UBRHostileComponent* C : Sel)
		                                           {
			                                           AActor* O = C->GetOwner();
			                                           if (O && S) S->DespawnActor(O, true);
		                                           }
	                                           }));
	FAutoConsoleCommandWithWorldAndArgs CHitTest(TEXT("br.hostile.HitTest"), TEXT("W13 HOSTILE: HitTest <weapon> <distM> [difficulty] [n] - fire-model hit rate against the player's body"),
	                                           FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                           {
		                                           const FName Wp(A.Num() > 0 ? *A[0] : TEXT("pistol"));
		                                           const float D = A.Num() > 1 ? FCString::Atof(*A[1]) : 7.f;
		                                           const int32 Df = A.Num() > 2 ? FCString::Atoi(*A[2]) : 1;
		                                           const int32 N = A.Num() > 3 ? FCString::Atoi(*A[3]) : 2000;
		                                           const bool bCover = A.Num() > 4 && FCString::Atoi(*A[4]) != 0;
		                                           const float R = BRHostileFire::SimulateHitRate(W, Wp, Df, D, bCover, N);
		                                           UE_LOG(LogBRHostile, Display, TEXT("BRHOSTILE HITTEST weapon %s dist %.0f m difficulty %d n %d cover %d: hit rate %.3f"), *Wp.ToString(), D, Df, N, bCover ? 1 : 0, R);
	                                           }));
	FAutoConsoleCommandWithWorldAndArgs CPerf(TEXT("br.hostile.Perf"), TEXT("W13 HOSTILE: game-thread cost of the hostile components since the last call"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	                                        {
		                                        TArray<UBRHostileComponent*> All;
		                                        BRHostileReg::All(W, All);
		                                        const double Ms = FBRHostileImpl::GTickMs;
		                                        const int32 N = FBRHostileImpl::GTicks;
		                                        UE_LOG(LogBRHostile, Display, TEXT("BRHOSTILE PERF %d people, %d ticks: %.4f ms per person-tick (total %.2f ms)"), All.Num(), N, N ? Ms / N : 0.0, Ms);
		                                        FBRHostileImpl::GTickMs = 0.0;
		                                        FBRHostileImpl::GTicks = 0;
	                                        }));

	// ── views of a person (tests / contact sheets) ──
	FVector LookPoint(UBRHostileComponent* C)
	{
		const ABRHumanTarget* H = Cast<ABRHumanTarget>(C ? C->GetOwner() : nullptr);
		const USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
		if (B && B->GetBoneIndex(TEXT("spine_04")) != INDEX_NONE)
		{
			// the middle of the body as posed (a prone person: the chest near the ground)
			return (B->GetBoneLocation(TEXT("spine_04")) + B->GetBoneLocation(TEXT("pelvis"))) * 0.5;
		}
		return H ? H->GetActorLocation() + FVector(0, 0, 100) : FVector::ZeroVector;
	}
	FAutoConsoleCommandWithWorldAndArgs CCam(TEXT("br.hostile.Cam"), TEXT("W13 HOSTILE (tests): Cam <i> <distM> [azimuthDeg from the player's side] [heightAboveLookCm] [fov] - camera on person i"),
	                                       FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                       {
		                                       TArray<UBRHostileComponent*> Sel;
		                                       Pick(W, A.Num() > 0 ? A[0] : FString(TEXT("0")), Sel);
		                                       APawn* P = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
		                                       if (Sel.Num() == 0 || !P || !GEngine) return;
		                                       const FVector L = LookPoint(Sel[0]);
		                                       const float D = A.Num() > 1 ? FCString::Atof(*A[1]) * 100.f : 400.f;
		                                       const float Az = A.Num() > 2 ? FCString::Atof(*A[2]) : 0.f;
		                                       const float Hgt = A.Num() > 3 ? FCString::Atof(*A[3]) : 40.f;
		                                       const float Fov = A.Num() > 4 ? FCString::Atof(*A[4]) : 40.f;
		                                       const FVector ToPl = (P->GetActorLocation() - L).GetSafeNormal2D().RotateAngleAxis(Az, FVector::UpVector);
		                                       const FVector Eye = L + ToPl * D + FVector(0, 0, Hgt);
		                                       const FRotator R = (L - Eye).Rotation();
		                                       GEngine->Exec(W, *FString::Printf(TEXT("br.human.Cam %.1f %.1f %.1f %.2f %.2f %.1f"), Eye.X, Eye.Y, Eye.Z, R.Pitch, R.Yaw, Fov));
	                                       }));
	FAutoConsoleCommandWithWorldAndArgs CLook(TEXT("br.hostile.LookAt"), TEXT("W13 HOSTILE (tests): LookAt <i> - the player's eye turns to person i (br.LookAt from where the eye is)"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                        {
		                                        TArray<UBRHostileComponent*> Sel;
		                                        Pick(W, A.Num() > 0 ? A[0] : FString(TEXT("0")), Sel);
		                                        APawn* P = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
		                                        if (Sel.Num() == 0 || !P || !GEngine) return;
		                                        // back to the player's own camera (a br.human.Cam / br.hostile.Cam view would also feed the scope capture)
		                                        if (APlayerController* Pc = Cast<APlayerController>(P->GetController()))
		                                        {
			                                        Pc->SetViewTargetWithBlend(P, 0.f);
		                                        }
		                                        FVector Eye;
		                                        FRotator R;
		                                        P->GetActorEyesViewPoint(Eye, R);
		                                        const FVector L = LookPoint(Sel[0]);
		                                        GEngine->Exec(W, *FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, L.X, L.Y, L.Z));
		                                        UE_LOG(LogBRHostile, Display, TEXT("BRHOSTILE look at %s: %.1f m"), *GetNameSafe(Sel[0]->GetOwner()), FVector::Dist(Eye, L) / 100.0);
	                                        }));

	// ── the player agent ──
	FAutoConsoleCommandWithWorldAndArgs CCombat(TEXT("br.player.Combat"), TEXT("W13 HOSTILE: br.player.Combat 0|1 - damage to the player on / off (CORE sets it per mission)"),
	                                          FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                          {
		                                          if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(W))
		                                          {
			                                          Pa->SetCombatEnabled(A.Num() == 0 || FCString::Atoi(*A[0]) != 0);
			                                          Pa->ResetVitals();
			                                          UE_LOG(LogBRHostile, Display, TEXT("BRPLAYER combat %d health %.0f/%.0f"), Pa->IsCombatEnabled() ? 1 : 0, Pa->GetHealth(), Pa->GetMaxHealth());
		                                          }
	                                          }));
	FAutoConsoleCommandWithWorldAndArgs CInfo(TEXT("br.player.Info"), TEXT("W13 HOSTILE: the player agent's vitals"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	                                        {
		                                        if (const UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(W))
		                                        {
			                                        UE_LOG(LogBRHostile, Display, TEXT("BRPLAYER health %.1f/%.1f down %d combat %d god %d last hit %.2f s ago from %s suppression %.2f last cmd %s"), Pa->GetHealth(),
			                                               Pa->GetMaxHealth(), Pa->IsDown() ? 1 : 0, Pa->IsCombatEnabled() ? 1 : 0, BRPlayerAgent::IsGod() ? 1 : 0, Pa->GetLastHitAge(),
			                                               *Pa->GetLastHitFrom().ToCompactString(), Pa->GetSuppression01(), *Pa->GetLastCommand().ToString());
		                                        }
		                                        else
		                                        {
			                                        UE_LOG(LogBRHostile, Display, TEXT("BRPLAYER no agent component on the pawn (body.json extensions)"));
		                                        }
	                                        }));
	FAutoConsoleCommandWithWorldAndArgs CHit(TEXT("br.player.Hit"), TEXT("W13 HOSTILE (tests): br.player.Hit <weapon> [zone] - one hostile hit on the player from 10 m ahead"),
	                                       FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                       {
		                                       UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(W);
		                                       APawn* P = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
		                                       if (!Pa || !P) return;
		                                       const FVector From = P->GetActorLocation() + P->GetActorForwardVector() * 1000.0;
		                                       if (A.Num() > 1) BRPlayerAgent::SetNextImpact(P->GetActorLocation(), FName(*A[1]));
		                                       Pa->ApplyHit(From, 1.0f, FName(A.Num() > 0 ? *A[0] : TEXT("pistol")));
		                                       UE_LOG(LogBRHostile, Display, TEXT("BRPLAYER after hit: health %.1f down %d"), Pa->GetHealth(), Pa->IsDown() ? 1 : 0);
	                                       }));
	FAutoConsoleCommandWithWorldAndArgs CPCmd(TEXT("br.player.Cmd"), TEXT("W13 HOSTILE: the player's verbal command (voice line + broadcast) drop|hands|down"),
	                                        FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	                                        {
		                                        if (UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(W))
		                                        {
			                                        Pa->IssueCommand(FName(A.Num() > 0 ? *A[0] : TEXT("drop")));
		                                        }
	                                        }));
}
