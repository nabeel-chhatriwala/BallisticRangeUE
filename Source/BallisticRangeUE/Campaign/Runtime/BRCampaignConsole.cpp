// BRCampaignConsole.cpp — W13 CORE: br.campaign.* console commands (tests, MISSIONS authoring). Log lines: BRCAMPAIGN.
// (VOICE owns br.campaign.Say / SayStop / Lines.)
#include "Campaign/Runtime/BRCampaignRuntime.h"

#include "Campaign/BRCampaignSubsystem.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Game/Modes/BRModeSupport.h"
#include "HAL/IConsoleManager.h"
#include "Weapon/BRRangeTargets.h"
#include "Weapon/BRShotSubsystem.h"

int32 BRCampaignValidate(FBRCampaignRuntime& R, const FString& Which, FOutputDevice* Out);

namespace BRCampCon
{
FBRCampaignRuntime* Rt(UWorld* W) { return FBRCampaignRuntime::Of(W); }

void Kv(const TArray<FString>& A, int32 First, TMap<FName, FString>& Out)
{
	for (int32 I = First; I < A.Num(); ++I)
	{
		FString K, V;
		if (A[I].Split(TEXT("="), &K, &V)) { Out.Add(FName(*K), V); }
	}
}

bool ParseThreat(const FString& S, EBRThreatState& Out)
{
	static const TPair<const TCHAR*, EBRThreatState> Map[] = {
		{TEXT("unarmed"), EBRThreatState::Unarmed}, {TEXT("concealed"), EBRThreatState::Concealed}, {TEXT("lowready"), EBRThreatState::LowReady},
		{TEXT("telegraph"), EBRThreatState::Telegraph}, {TEXT("drawing"), EBRThreatState::Drawing}, {TEXT("aiming"), EBRThreatState::Aiming},
		{TEXT("firing"), EBRThreatState::Firing}, {TEXT("standingdown"), EBRThreatState::StandingDown}, {TEXT("surrendered"), EBRThreatState::Surrendered},
		{TEXT("disarmed"), EBRThreatState::Disarmed}, {TEXT("down"), EBRThreatState::Down}};
	for (const auto& P : Map)
	{
		if (S.Equals(P.Key, ESearchCase::IgnoreCase)) { Out = P.Value; return true; }
	}
	return false;
}

FBRCampaignMission* Mission(UWorld* W, FOutputDevice& Ar)
{
	FBRCampaignRuntime* R = Rt(W);
	if (!R || !R->Active)
	{
		FBRCampaignRuntime::Say(&Ar, TEXT("BRCAMPAIGN no mission is running"));
		return nullptr;
	}
	return R->Active;
}

using FCmd = TFunction<void(const TArray<FString>&, UWorld*, FOutputDevice&)>;
struct FReg
{
	FAutoConsoleCommandWithWorldArgsAndOutputDevice Cmd;
	FReg(const TCHAR* Name, const TCHAR* Help, FCmd Fn)
		: Cmd(Name, Help, FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([Fn](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Fn(A, W, Ar); }))
	{
	}
};

FReg GStart(TEXT("br.campaign.Start"), TEXT("br.campaign.Start <missionId> [diff=0|1|2] [phase=<id>] [seed=N]: starts a mission (ignores the lock)."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		FBRCampaignRuntime* R = Rt(W);
		if (!R || A.Num() < 1)
		{
			FBRCampaignRuntime::Say(&Ar, TEXT("usage: br.campaign.Start <missionId> [diff=0|1|2] [phase=<id>] [seed=N]"));
			return;
		}
		TMap<FName, FString> O;
		Kv(A, 1, O);
		if (const FString* D = O.Find(FName("diff")))
		{
			R->Save->SetNumberField(TEXT("difficulty"), FMath::Clamp(FCString::Atoi(**D), 0, 2));
			O.Remove(FName("diff"));
		}
		R->NextExtra = O;
		const bool bOk = R->Start(FName(*A[0]), true);
		FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN br.campaign.Start %s -> %s"), *A[0], bOk ? TEXT("ok") : TEXT("FAILED")));
	});

FReg GRetry(TEXT("br.campaign.Retry"), TEXT("br.campaign.Retry: the last mission again from the start."),
	[](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W)) { C->RetryMission(); FBRCampaignRuntime::Say(&Ar, TEXT("BRCAMPAIGN retry")); }
	});

FReg GAbort(TEXT("br.campaign.Abort"), TEXT("br.campaign.Abort: ends the mission without a debrief (back to Free Range)."),
	[](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W)) { C->AbortMission(); FBRCampaignRuntime::Say(&Ar, TEXT("BRCAMPAIGN aborted")); }
	});

FReg GPhase(TEXT("br.campaign.Phase"), TEXT("br.campaign.Phase <id>: jumps to a phase of the running mission."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (FBRCampaignMission* M = Mission(W, Ar); M && A.Num() > 0) { M->ForcePhase(A[0]); }
	});

FReg GFlag(TEXT("br.campaign.Flag"), TEXT("br.campaign.Flag [k=v ...]: sets campaign flags (buffered in a running mission, persisted otherwise); no args lists them."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		FBRCampaignRuntime* R = Rt(W);
		UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W);
		if (!R || !C) { return; }
		TMap<FName, FString> O;
		Kv(A, 0, O);
		for (const TPair<FName, FString>& KV : O)
		{
			C->SetFlag(KV.Key, KV.Value);
			FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN flag %s=%s"), *KV.Key.ToString(), *KV.Value));
		}
		if (O.Num() == 0 && R->Save.IsValid())
		{
			const TSharedPtr<FJsonObject>* F = nullptr;
			if (R->Save->TryGetObjectField(TEXT("flags"), F) && F)
			{
				for (const auto& KV : (*F)->Values) { FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN flag (saved) %s=%s"), *FString(*KV.Key), *KV.Value->AsString())); }
			}
		}
	});

FReg GState(TEXT("br.campaign.State"), TEXT("br.campaign.State: phase, objectives, timers, stats, flags, actors (role, threat state)."),
	[](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (FBRCampaignMission* M = Mission(W, Ar)) { M->DumpState(&Ar); }
	});

FReg GJudge(TEXT("br.campaign.Judge"), TEXT("br.campaign.Judge: the use-of-force ledger of the mission."),
	[](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (FBRCampaignMission* M = Mission(W, Ar)) { M->DumpLedger(&Ar); }
	});

FReg GWin(TEXT("br.campaign.Win"), TEXT("br.campaign.Win: ends the running mission with success (debrief, progress)."),
	[](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (FBRCampaignMission* M = Mission(W, Ar)) { M->ForceEnd(true, FString()); }
	});

FReg GFail(TEXT("br.campaign.Fail"), TEXT("br.campaign.Fail [reason]: ends the running mission as failed."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (FBRCampaignMission* M = Mission(W, Ar)) { M->ForceEnd(false, FString::Join(A, TEXT(" "))); }
	});

FReg GUnlock(TEXT("br.campaign.Unlock"), TEXT("br.campaign.Unlock all|<missionId>: unlocks chapters (all = every chapter and every codex file)."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		FBRCampaignRuntime* R = Rt(W);
		if (!R || A.Num() < 1) { return; }
		TArray<FName> Ids;
		if (A[0] == TEXT("all")) { Ids = R->ChapterIds(); R->UnlockCodex(TEXT("*")); }
		else { Ids.Add(FName(*A[0])); }
		for (const FName& Id : Ids)
		{
			if (TSharedPtr<FJsonObject> One = R->MissionSave(Id, true)) { One->SetBoolField(TEXT("unlocked"), true); }
		}
		R->Save->SetBoolField(TEXT("started"), true);
		R->WriteSave();
		FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN unlocked %d chapters"), Ids.Num()));
	});

FReg GReset(TEXT("br.campaign.Reset"), TEXT("br.campaign.Reset: wipes the campaign progress (= New campaign)."),
	[](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W)) { C->NewCampaign(); FBRCampaignRuntime::Say(&Ar, TEXT("BRCAMPAIGN progress reset")); }
	});

FReg GValidate(TEXT("br.campaign.Validate"), TEXT("br.campaign.Validate [missionId|all]: lints the mission JSON (BRCAMPAIGN VALIDATE <file> OK|ERR ...)."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (FBRCampaignRuntime* R = Rt(W)) { BRCampaignValidate(*R, A.Num() > 0 ? A[0] : FString(TEXT("all")), &Ar); }
	});

FReg GDiff(TEXT("br.campaign.Difficulty"), TEXT("br.campaign.Difficulty <0|1|2>: Recruit / Agent / Veteran for the next start."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W); C && A.Num() > 0)
		{
			C->SetDifficulty(static_cast<EBRDifficulty>(FMath::Clamp(FCString::Atoi(*A[0]), 0, 2)));
			FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN difficulty %d"), static_cast<int32>(C->GetDifficulty())));
		}
	});

FReg GTestThreat(TEXT("br.campaign.TestThreat"), TEXT("br.campaign.TestThreat <actor> <Concealed|Telegraph|Drawing|Aiming|Firing|StandingDown|Surrendered|Disarmed|Down>: test-only threat state override."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		EBRThreatState S;
		if (A.Num() < 2 || !ParseThreat(A[1], S)) { FBRCampaignRuntime::Say(&Ar, TEXT("usage: br.campaign.TestThreat <actor> <state>")); return; }
		if (FBRCampaignMission* M = Mission(W, Ar)) { M->SetTestThreat(FName(*A[0]), S); }
	});

FReg GFire(TEXT("br.campaign.Fire"), TEXT("br.campaign.Fire <gun> <actor|rangeTargetId> [dzCm=25|boneName] [dyCm=0] [nozero]: test helper, a real bullet from the player's eye at a mission actor (pelvis + dz), held over the drop beyond 30 m."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		FBRCampaignMission* M = Mission(W, Ar);
		FVector P;
		const bool bBone = A.Num() > 2 && !A[2].IsNumeric();   // a bone name ("head") instead of a height above the pelvis
		bool bOk = M && A.Num() >= 2 && (bBone ? M->AimBone(FName(*A[1]), FName(*A[2]), P) : M->AimPoint(FName(*A[1]), A.Num() > 2 ? FCString::Atof(*A[2]) : 25.0f, P));
		if (M && !bOk && A.Num() >= 2)
		{
			if (UBRTargetSubsystem* Ts = W->GetSubsystem<UBRTargetSubsystem>())   // a range target id ("steel-600")
			{
				if (Ts->GetTargets().Num() == 0) { Ts->BindTargets(); }
				for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
				{
					if (T.Id == A[1]) { P = T.CenterCm + FVector(0.0, 0.0, A.Num() > 2 ? FCString::Atof(*A[2]) : 0.0f); bOk = true; }
				}
			}
		}
		if (!bOk)
		{
			FBRCampaignRuntime::Say(&Ar, TEXT("br.campaign.Fire: no such live actor"));
			return;
		}
		const FVector E = BRModes::PlayerEye(W) - FVector(0, 0, 3.0);
		const FVector Side = FVector::CrossProduct(FVector::UpVector, (P - E).GetSafeNormal()).GetSafeNormal();
		P += Side * (A.Num() > 3 ? FCString::Atof(*A[3]) : 0.0f);
		// hold over the drop: the bore elevation that zeroes this gun at this distance from the eye (no sight offset)
		const double DistM = FVector::Dist(E, P) / 100.0;
		double HoldCm = 0.0;
		if (UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>(); Sh && DistM > 30.0 && !A.Contains(TEXT("nozero")))
		{
			HoldCm = FMath::Tan(Sh->ZeroAngle(FName(*A[0]), NAME_None, DistM, 0.0)) * DistM * 100.0;
			P.Z += HoldCm;
		}
		FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN fire %s at %s (%.0f %.0f %.0f), %.1f m, hold %.0f cm"), *A[0], *A[1], P.X, P.Y, P.Z, DistM, HoldCm));
		GEngine->Exec(W, *FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], E.X, E.Y, E.Z, P.X, P.Y, P.Z));
	});

FReg GScreens(TEXT("br.campaign.Screens"), TEXT("br.campaign.Screens [missionId]: logs the screen API (chapters, continue, briefing, codex, prologue, ending, last debrief)."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W);
		if (!C) { return; }
		auto Say = [&Ar](const FString& S) { FBRCampaignRuntime::Say(&Ar, S); };
		Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN title '%s' tagline '%s' progress %d continue %s difficulty %d"), *C->GetCampaignTitle().ToString(), *C->GetCampaignTagline().ToString(),
		                    C->HasProgress() ? 1 : 0, *C->GetContinueMission().ToString(), static_cast<int32>(C->GetDifficulty())));
		TArray<FBRCampaignChapterInfo> Ch;
		C->GetChapters(Ch);
		for (const FBRCampaignChapterInfo& I : Ch)
		{
			Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN chapter %d %s act %d '%s' '%s' '%s' '%s' unlocked %d completed %d best %s %d"), I.Index, *I.Id.ToString(), I.Act, *I.ActTitle.ToString(),
			                    *I.Title.ToString(), *I.Subtitle.ToString(), *I.Date.ToString(), I.bUnlocked ? 1 : 0, I.bCompleted ? 1 : 0, *I.BestGrade, I.BestScore));
		}
		const FName Bid = A.Num() > 0 ? FName(*A[0]) : C->GetContinueMission();
		FBRBriefingInfo B;
		if (C->GetBriefing(Bid, B))
		{
			Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN briefing %s '%s' | %s | %s | loadout '%s' locked %d | %d objectives %d lines %d intel %d facts"), *Bid.ToString(), *B.Title.ToString(),
			                    *B.Date.ToString(), *B.Location.ToString(), *B.LoadoutText.ToString(), B.bLoadoutLocked ? 1 : 0, B.Objectives.Num(), B.Lines.Num(), B.Intel.Num(), B.Facts.Num()));
			Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN briefing summary: %s"), *B.Summary.ToString().Replace(TEXT("\n"), TEXT(" / "))));
		}
		TArray<FBRCodexEntry> Cx;
		C->GetCodex(Cx);
		int32 Un = 0;
		FString Ids;
		for (const FBRCodexEntry& E : Cx) { Un += E.bUnlocked ? 1 : 0; Ids += FString::Printf(TEXT(" %s%s"), *E.Id.ToString(), E.bUnlocked ? TEXT("*") : TEXT("")); }
		Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN codex %d of %d unlocked:%s"), Un, Cx.Num(), *Ids));
		TArray<FName> Pl;
		FText Pt;
		C->GetPrologue(Pl, Pt);
		Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN prologue %d lines, %d chars"), Pl.Num(), Pt.ToString().Len()));
		FBREndingInfo En;
		if (C->GetEnding(En))
		{
			Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN ending %s '%s' fates %d evidence %d stats %d"), *En.Id.ToString(), *En.Title.ToString(), En.Fates.Num(), En.Evidence.Num(), En.Stats.Num()));
			for (const FBRHudLine& L : En.Evidence) { Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN ending evidence %s: %s"), *L.Label.ToString(), *L.Value.ToString())); }
			for (const FBRHudLine& L : En.Stats) { Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN ending stat %s: %s"), *L.Label.ToString(), *L.Value.ToString())); }
		}
		else
		{
			Say(TEXT("BRCAMPAIGN SCREEN ending none yet"));
		}
		const FBRDebriefInfo& D = C->GetLastDebrief();
		if (!D.MissionId.IsNone())
		{
			Say(FString::Printf(TEXT("BRCAMPAIGN SCREEN debrief %s success %d grade %s score %d newBest %d next %s complete %d rulings %d unlocked %d headline '%s'"), *D.MissionId.ToString(),
			                    D.bSuccess ? 1 : 0, *D.Grade, D.Score, D.bNewBest ? 1 : 0, *D.NextMission.ToString(), D.bCampaignComplete ? 1 : 0, D.Rulings.Num(), D.Unlocked.Num(),
			                    *D.NewsHeadline.ToString()));
		}
	});

FReg GEnding(TEXT("br.campaign.Ending"), TEXT("br.campaign.Ending [eval]: logs the stored ending; eval = evaluates campaign.json endings on the current progress and stores it."),
	[](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		FBRCampaignRuntime* R = Rt(W);
		if (!R) { return; }
		if (A.Num() > 0 && A[0] == TEXT("eval"))
		{
			const TSharedPtr<FJsonObject> E = R->EvalEnding();
			FString Id;
			if (E.IsValid()) { E->TryGetStringField(TEXT("id"), Id); }
			R->Save->SetStringField(TEXT("ending"), Id);
			R->WriteSave();
		}
		FBREndingInfo En;
		if (R->FillEnding(En))
		{
			FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN ending %s '%s'"), *En.Id.ToString(), *En.Title.ToString()));
			for (const FBRHudLine& L : En.Fates) { FBRCampaignRuntime::Say(&Ar, FString::Printf(TEXT("BRCAMPAIGN ending fate %s: %s"), *L.Label.ToString(), *L.Value.ToString())); }
		}
		else
		{
			FBRCampaignRuntime::Say(&Ar, TEXT("BRCAMPAIGN ending none"));
		}
	});
}
