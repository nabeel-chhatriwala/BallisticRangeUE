// W11 MOTION: test tools for "glitchy movements" (no gameplay effect; console only).
//
//   br.human.MotionProbe start [file=<csv>] [near=x,y[,r]]   record every frame (post actor tick): per human the actor
//                                                             transform, body mode, brain state, physics blend and the
//                                                             world position of 23 key bones; plus every gore part's bones
//   br.human.MotionProbe mark <label>                        a segment marker row (scenario boundaries)
//   br.human.MotionProbe stop                                flush + close (analysis: wave11/motion/tools/probe.py)
//   br.human.ShootBone <gun> <near=x,y | name> <bone> [from=x,y,z] [off=x,y,z] [dist=m]
//                                                             a real shot (br.Fire) from the player's eye (or from=)
//                                                             at a bone of a chosen human (off = world offset cm)
#include "Human/BRBodyPhysComponent.h"
#include "Human/BRHumanAnim.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanTarget.h"

#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Serialization/Archive.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRMotionProbe, Log, All);

namespace BRHumanAnimProbeLocal
{
	const TCHAR* const GBones[] = {
		TEXT("pelvis"), TEXT("spine_01"), TEXT("spine_03"), TEXT("spine_05"), TEXT("neck_01"), TEXT("neck_02"), TEXT("head"),
		TEXT("clavicle_l"), TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"), TEXT("clavicle_r"), TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"),
		TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"), TEXT("ball_l"), TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r"), TEXT("ball_r") };
	constexpr int32 GNumBones = UE_ARRAY_COUNT(GBones);

	struct FProbe
	{
		FArchive* Ar = nullptr;
		FString Path;
		FDelegateHandle H;
		TWeakObjectPtr<UWorld> World;
		FVector2D Near = FVector2D::ZeroVector;
		double NearR = -1.0;
		int64 Frames = 0;
		FString PendingMark;
	};
	FProbe GP;

	void Line(const FString& S)
	{
		if (GP.Ar)
		{
			FTCHARToUTF8 U(*(S + TEXT("\n")));
			GP.Ar->Serialize(const_cast<ANSICHAR*>(U.Get()), U.Length());
		}
	}

	FString Kv(const TArray<FString>& A, const TCHAR* Key, const FString& Def = FString())
	{
		const FString P = FString(Key) + TEXT("=");
		for (const FString& S : A)
		{
			if (S.StartsWith(P, ESearchCase::IgnoreCase)) return S.Mid(P.Len());
		}
		return Def;
	}

	bool Vec(const FString& S, FVector& Out, int32 Need = 3)
	{
		TArray<FString> P;
		S.Replace(TEXT(":"), TEXT(",")).Replace(TEXT("|"), TEXT(",")).ParseIntoArray(P, TEXT(","));
		if (P.Num() < Need) return false;
		Out = FVector(FCString::Atod(*P[0]), FCString::Atod(*P[1]), P.Num() > 2 ? FCString::Atod(*P[2]) : 0.0);
		return true;
	}

	void Sample(UWorld* W, ELevelTick, float Dt)
	{
		if (!GP.Ar || W != GP.World.Get())
		{
			return;
		}
		const double T = W->GetTimeSeconds();
		++GP.Frames;
		if (!GP.PendingMark.IsEmpty())
		{
			Line(FString::Printf(TEXT("M,%.4f,%s"), T, *GP.PendingMark));
			GP.PendingMark.Reset();
		}
		Line(FString::Printf(TEXT("F,%.4f,%.5f"), T, Dt));
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			ABRHumanTarget* H = *It;
			USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
			if (!IsValid(H) || !B || !B->GetSkinnedAsset())
			{
				continue;
			}
			const FVector L = H->GetActorLocation();
			if (GP.NearR > 0.0 && FVector2D::Distance(FVector2D(L.X, L.Y), GP.Near) > GP.NearR)
			{
				continue;
			}
			const UBRBodyPhysComponent* Bp = H->FindComponentByClass<UBRBodyPhysComponent>();
			const UBRHumanBrainComponent* Br = H->FindComponentByClass<UBRHumanBrainComponent>();
			const FBodyInstance* PBI = B->GetBodyInstance(TEXT("pelvis"));
			FString S = FString::Printf(TEXT("H,%.4f,%s,%s,%.2f,%.2f,%.2f,%.2f,%s,%s,%d,%.2f,%.3f"), T, *H->GetName(), *H->GetVariant().ToString(), L.X, L.Y, L.Z,
			                            H->GetActorRotation().Yaw, Bp ? BRBodyModeName(Bp->GetMode()) : TEXT("-"),
			                            Br ? UBRHumanBrainComponent::StateName(Br->GetState()) : TEXT("-"), (PBI && PBI->IsInstanceSimulatingPhysics()) ? 1 : 0,
			                            PBI ? PBI->PhysicsBlendWeight : -1.f, Br ? Br->GetSpeed() : 0.f);
			for (int32 i = 0; i < GNumBones; ++i)
			{
				const int32 Bi = B->GetBoneIndex(GBones[i]);
				const FVector P = Bi != INDEX_NONE ? B->GetBoneTransform(Bi).GetLocation() : FVector::ZeroVector;
				S += FString::Printf(TEXT(",%.2f,%.2f,%.2f"), P.X, P.Y, P.Z);
			}
			if (const UBRHumanAnimInstance* Ai = Cast<UBRHumanAnimInstance>(B->GetAnimInstance()))
			{
				S += TEXT(",") + Ai->DebugState();
			}
			Line(S);
		}
		// simulating dynamic-mesh pieces (katana pieces, head plates: CORE fragments) within 3 m of a probed human
		{
			TArray<FVector, TInlineAllocator<16>> Hs;
			for (TActorIterator<ABRHumanTarget> It2(W); It2; ++It2)
			{
				if (IsValid(*It2)) Hs.Add(It2->GetActorLocation());
			}
			for (TActorIterator<AActor> It(W); It; ++It)
			{
				TInlineComponentArray<UPrimitiveComponent*> Prims(*It);
				for (UPrimitiveComponent* Pc : Prims)
				{
					if (!Pc || !Pc->IsSimulatingPhysics() || !Pc->GetClass()->GetName().Contains(TEXT("DynamicMesh"))) continue;
					const FVector L = Pc->GetComponentLocation();
					bool bNear = false;
					for (const FVector& H : Hs) bNear |= FVector::Dist2D(H, L) < 300.0;
					if (!bNear) continue;
					const FVector V = Pc->GetPhysicsLinearVelocity();
					const FBodyInstance* Bi = Pc->GetBodyInstance();
					Line(FString::Printf(TEXT("Q,%.4f,%s,%.2f,%.2f,%.2f,%.1f,%.1f,%.1f,%d,%d"), T, *Pc->GetName(), L.X, L.Y, L.Z, V.X, V.Y, V.Z,
					                     Pc->GetCollisionResponseToChannel(ECC_PhysicsBody) == ECR_Block ? 1 : 0, (Bi && Bi->IsInstanceAwake()) ? 1 : 0));
				}
			}
		}
		// gore parts (severed limbs / heads): every bone of their skeletal meshes (stretch, spin, distance to the body)
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			AActor* A = *It;
			if (!IsValid(A) || !A->GetClass()->GetName().Contains(TEXT("GorePart")))
			{
				continue;
			}
			TInlineComponentArray<USkeletalMeshComponent*> Sk(A);
			for (USkeletalMeshComponent* C : Sk)
			{
				if (!C || !C->GetSkinnedAsset() || C->GetNumBones() == 0)
				{
					continue;
				}
				FString S = FString::Printf(TEXT("P,%.4f,%s,%s,%d,%d"), T, *A->GetName(), *C->GetName(), C->IsSimulatingPhysics() ? 1 : 0, FMath::Min(C->GetNumBones(), 12));
				for (int32 Bi = 0; Bi < FMath::Min(C->GetNumBones(), 12); ++Bi)
				{
					const FVector P = C->GetBoneTransform(Bi).GetLocation();
					S += FString::Printf(TEXT(",%s,%.2f,%.2f,%.2f"), *C->GetBoneName(Bi).ToString(), P.X, P.Y, P.Z);
				}
				Line(S);
			}
		}
	}

	void Stop()
	{
		if (GP.H.IsValid())
		{
			FWorldDelegates::OnWorldPostActorTick.Remove(GP.H);
			GP.H.Reset();
		}
		if (GP.Ar)
		{
			GP.Ar->Close();
			delete GP.Ar;
			GP.Ar = nullptr;
			UE_LOG(LogBRMotionProbe, Log, TEXT("BRMOTIONPROBE stop: %lld frames -> %s"), GP.Frames, *GP.Path);
		}
	}

	void CmdProbe(const TArray<FString>& A, UWorld* W)
	{
		const FString Sub = A.Num() > 0 ? A[0].ToLower() : FString(TEXT("start"));
		if (Sub == TEXT("stop"))
		{
			Stop();
			return;
		}
		if (Sub == TEXT("mark"))
		{
			GP.PendingMark = A.Num() > 1 ? A[1] : FString(TEXT("mark"));
			UE_LOG(LogBRMotionProbe, Log, TEXT("BRMOTIONPROBE mark %s"), *GP.PendingMark);
			return;
		}
		Stop();
		if (!W)
		{
			return;
		}
		GP = FProbe();
		GP.World = W;
		GP.Path = Kv(A, TEXT("file"), FPaths::ProjectSavedDir() / TEXT("BRMotionProbe.csv"));
		FVector Nr;
		if (Vec(Kv(A, TEXT("near")), Nr, 2))
		{
			GP.Near = FVector2D(Nr.X, Nr.Y);
			GP.NearR = Nr.Z > 0.0 ? Nr.Z : 400.0;
		}
		GP.Ar = IFileManager::Get().CreateFileWriter(*GP.Path);
		if (!GP.Ar)
		{
			UE_LOG(LogBRMotionProbe, Warning, TEXT("BRMOTIONPROBE cannot write %s"), *GP.Path);
			return;
		}
		FString Hdr = TEXT("#H,t,name,variant,ax,ay,az,yaw,mode,state,sim,blend,speed");
		for (int32 i = 0; i < GNumBones; ++i) Hdr += FString::Printf(TEXT(",%s"), GBones[i]);
		Line(Hdr);
		GP.H = FWorldDelegates::OnWorldPostActorTick.AddStatic(&Sample);
		UE_LOG(LogBRMotionProbe, Log, TEXT("BRMOTIONPROBE start -> %s (near %s r %.0f)"), *GP.Path, *GP.Near.ToString(), GP.NearR);
	}

	ABRHumanTarget* Pick(UWorld* W, const FString& Sel)
	{
		FVector Nr;
		const bool bNear = Sel.StartsWith(TEXT("near="), ESearchCase::IgnoreCase) && Vec(Sel.Mid(5), Nr, 2);
		ABRHumanTarget* Best = nullptr;
		double BestD = 1e12;
		const bool bVar = Sel.StartsWith(TEXT("v="), ESearchCase::IgnoreCase);
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (!IsValid(*It) || !It->GetBody()) continue;
			if (bVar)
			{
				if (It->GetVariant().ToString().Equals(Sel.Mid(2), ESearchCase::IgnoreCase)) return *It;
				continue;
			}
			if (!bNear)
			{
				if (It->GetName() == Sel) return *It;
				continue;
			}
			const double D = FVector::Dist2D(It->GetActorLocation(), Nr);
			if (D < BestD) { BestD = D; Best = *It; }
		}
		return Best;
	}

	void CmdShootBone(const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 3)
		{
			UE_LOG(LogBRMotionProbe, Warning, TEXT("usage: br.human.ShootBone <gun> <near=x,y | name> <bone> [from=x,y,z] [off=x,y,z] [dist=m]"));
			return;
		}
		ABRHumanTarget* H = Pick(W, A[1]);
		USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
		const int32 Bi = B ? B->GetBoneIndex(FName(*A[2])) : INDEX_NONE;
		if (Bi == INDEX_NONE)
		{
			UE_LOG(LogBRMotionProbe, Warning, TEXT("br.human.ShootBone: no human / bone for %s %s"), *A[1], *A[2]);
			return;
		}
		FVector Tgt = B->GetBoneTransform(Bi).GetLocation();
		FVector Off;
		if (Vec(Kv(A, TEXT("off")), Off)) Tgt += Off;
		FVector From;
		if (!Vec(Kv(A, TEXT("from")), From))
		{
			FRotator R;
			APlayerController* Pc = W->GetFirstPlayerController();
			if (Pc) Pc->GetPlayerViewPoint(From, R);
			const FString Ds = Kv(A, TEXT("dist"));
			if (!Pc || !Ds.IsEmpty())
			{
				const double Dm = Ds.IsEmpty() ? 10.0 : FCString::Atod(*Ds);
				const FVector Dir = (Pc ? (Tgt - From) : FVector(-1, 0, 0)).GetSafeNormal2D();
				From = Tgt - Dir * Dm * 100.0;
				From.Z = Tgt.Z;
			}
		}
		const FVector Far = From + (Tgt - From).GetSafeNormal() * ((Tgt - From).Size() + 300.0);
		const FString Cmd = FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], From.X, From.Y, From.Z, Far.X, Far.Y, Far.Z);
		UE_LOG(LogBRMotionProbe, Log, TEXT("BRMOTIONPROBE shoot %s %s (%s): %s"), *H->GetName(), *A[2], *H->GetVariant().ToString(), *Cmd);
		GEngine->Exec(W, *Cmd);
	}

	void CmdViewPlayer(const TArray<FString>&, UWorld* W)
	{
		APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
		if (Pc && Pc->GetPawn())
		{
			Pc->SetViewTargetWithBlend(Pc->GetPawn(), 0.f);
		}
	}

	FAutoConsoleCommandWithWorldAndArgs GViewPlayerCmd(TEXT("br.human.ViewPlayer"), TEXT("br.human.ViewPlayer: view through the player's eyes again (after br.human.Cam)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdViewPlayer));
	FAutoConsoleCommandWithWorldAndArgs GProbeCmd(TEXT("br.human.MotionProbe"), TEXT("br.human.MotionProbe start [file=] [near=x,y,r] | mark <label> | stop"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdProbe));
	FAutoConsoleCommandWithWorldAndArgs GShootBoneCmd(TEXT("br.human.ShootBone"), TEXT("br.human.ShootBone <gun> <near=x,y|name> <bone> [from=x,y,z] [off=x,y,z] [dist=m]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdShootBone));
}
