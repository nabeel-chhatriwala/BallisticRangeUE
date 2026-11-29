// WAVE 4 GORE: console commands for tests / screenshots (the acceptance runs drive them through the live inbox:
// ~/.cache/ue_destruction/wave4/gore/suite.sh).
//   br.gore.Status                         every human target's gore state + its severed parts
//   br.gore.Sever <joint> [target=i] [ns=N] force a sever at an authored joint (wrist_l, knee_r ...), gate bypassed
//   br.gore.Head [target=i] [j=J]          force cranial destruction
//   br.gore.ShootPart [i] [gun] [dist=m]   real shot (br.Fire) at the i-th live severed part (from above-front)
//   br.gore.Cam <what> [dist] [az] [el] [fov]   camera on part:i | stump:<joint>[@target] | head[@target] | target[@i] | x,y,z
//   br.gore.Costs                          sever / head event game-thread costs (p50 / p99 / max)
#include "CoreMinimal.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRGoreComponent.h"
#include "Human/BRHumanTarget.h"
#include "Kismet/GameplayStatics.h"
#include "Destruction/BRDestructionSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRGoreTest, Log, All);

namespace BRGoreTest
{
	void Say(FOutputDevice& Ar, const FString& S)
	{
		UE_LOG(LogBRGoreTest, Display, TEXT("%s"), *S);
		Ar.Log(S);
	}

	FString Arg(const TArray<FString>& A, const TCHAR* Key, const FString& Def)
	{
		const FString K = FString(Key) + TEXT("=");
		for (const FString& S : A)
		{
			if (S.StartsWith(K))
			{
				return S.Mid(K.Len());
			}
		}
		return Def;
	}

	TArray<UBRGoreComponent*> Gores(UWorld* W)
	{
		TArray<UBRGoreComponent*> G;
		UBRGoreComponent::GetAll(W, G);
		G.Sort([](const UBRGoreComponent& A, const UBRGoreComponent& B) { return A.GetOwner()->GetName() < B.GetOwner()->GetName(); });
		return G;
	}

	UBRGoreComponent* Pick(UWorld* W, const TArray<FString>& A)
	{
		TArray<UBRGoreComponent*> G = Gores(W);
		const int32 I = FCString::Atoi(*Arg(A, TEXT("target"), TEXT("0")));
		return G.IsValidIndex(I) ? G[I] : nullptr;
	}

	void Status(const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		TArray<UBRGoreComponent*> G = Gores(W);
		Say(Ar, FString::Printf(TEXT("BRGORE status: %d human targets with gore"), G.Num()));
		for (int32 I = 0; I < G.Num(); ++I)
		{
			Say(Ar, FString::Printf(TEXT("BRGORE [%d] %s"), I, *G[I]->Describe()));
		}
	}

	void Sever(const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRGoreComponent* G = A.Num() > 0 ? Pick(W, A) : nullptr;
		if (!G)
		{
			Say(Ar, TEXT("usage: br.gore.Sever <joint> [target=i] [ns=N]  (needs a human target)"));
			return;
		}
		const float Ns = FCString::Atof(*Arg(A, TEXT("ns"), TEXT("6")));
		const FVector Dir = G->GetOwner()->GetActorRightVector();
		FString Why;
		const bool bOk = G->ForceSever(FName(*A[0]), Dir * Ns, &Why);
		Say(Ar, FString::Printf(TEXT("BRGORE force sever %s on %s: %s %s"), *A[0], *G->GetOwner()->GetName(), bOk ? TEXT("OK") : TEXT("FAILED"), *Why));
	}

	void Head(const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRGoreComponent* G = Pick(W, A);
		if (!G)
		{
			Say(Ar, TEXT("no human target"));
			return;
		}
		const float J = FCString::Atof(*Arg(A, TEXT("j"), TEXT("6000")));
		FString Why;
		const bool bOk = G->ForceHead(-G->GetOwner()->GetActorForwardVector(), J, &Why);
		Say(Ar, FString::Printf(TEXT("BRGORE force head on %s: %s %s"), *G->GetOwner()->GetName(), bOk ? TEXT("OK") : TEXT("FAILED"), *Why));
	}

	bool PartCentre(UWorld* W, int32 Index, FVector& Out, FName* OutJoint = nullptr)
	{
		int32 K = 0;
		for (UBRGoreComponent* G : Gores(W))
		{
			TArray<FVector> C;
			TArray<FName> J;
			G->GetPartCentres(C, &J);
			for (int32 I = 0; I < C.Num(); ++I, ++K)
			{
				if (K == Index)
				{
					Out = C[I];
					if (OutJoint) *OutJoint = J[I];
					return true;
				}
			}
		}
		return false;
	}

	/** The i-th biggest live destruction piece of a GORE material (human_flesh / human_bone / human_brain). */
	bool PieceCentre(UWorld* W, int32 Index, FVector& Out, FName* OutMat = nullptr, float* OutR = nullptr)
	{
		UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (!D)
		{
			return false;
		}
		TArray<UBRDestructionSubsystem::FPieceInfo> All;
		D->GetPieces(All, false);
		All.RemoveAll([](const UBRDestructionSubsystem::FPieceInfo& P) { return !P.MatId.ToString().StartsWith(TEXT("human_")); });
		All.Sort([](const UBRDestructionSubsystem::FPieceInfo& A, const UBRDestructionSubsystem::FPieceInfo& B) { return A.RadiusCm > B.RadiusCm; });
		if (!All.IsValidIndex(Index))
		{
			return false;
		}
		Out = All[Index].Centre;
		if (OutMat) *OutMat = All[Index].MatId;
		if (OutR) *OutR = All[Index].RadiusCm;
		return true;
	}

	void ShootPart(const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		const int32 I = A.Num() > 0 && !A[0].Contains(TEXT("=")) ? FCString::Atoi(*A[0]) : 0;
		const FString Gun = A.Num() > 1 && !A[1].Contains(TEXT("=")) ? A[1] : TEXT("m700");
		const float Dist = FCString::Atof(*Arg(A, TEXT("dist"), TEXT("4"))) * 100.f;
		FVector C;
		FName J;
		if (!PartCentre(W, I, C, &J) && !PieceCentre(W, I, C, &J))
		{
			Say(Ar, FString::Printf(TEXT("BRGORE shootpart: no live part / human piece %d"), I));
			return;
		}
		// from the shooter side (-X, downrange is +X) and above: the bullet ends in the ground behind the part
		const FVector From = C + FVector(-0.8f, 0.15f, 0.6f).GetSafeNormal() * Dist;
		const FString Cmd = FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *Gun, From.X, From.Y, From.Z, C.X, C.Y, C.Z);
		Say(Ar, FString::Printf(TEXT("BRGORE shootpart %d (%s) at %s: %s"), I, *J.ToString(), *C.ToCompactString(), *Cmd));
		if (GEngine)
		{
			GEngine->Exec(W, *Cmd, Ar);
		}
	}

	TWeakObjectPtr<ACameraActor> GCam;

	void Cam(const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (!W || A.Num() < 1)
		{
			Say(Ar, TEXT("usage: br.gore.Cam <part:i | stump:<joint>[@t] | head[@t] | target[@t] | x,y,z> [dist=cm] [az=deg] [el=deg] [fov]"));
			return;
		}
		const float Dist = A.Num() > 1 ? FCString::Atof(*A[1]) : 120.f;
		const float Az = A.Num() > 2 ? FCString::Atof(*A[2]) : 200.f;
		const float El = A.Num() > 3 ? FCString::Atof(*A[3]) : 15.f;
		const float Fov = A.Num() > 4 ? FCString::Atof(*A[4]) : 40.f;
		FString What = A[0], At;
		int32 Ti = 0;
		if (What.Split(TEXT("@"), &What, &At))
		{
			Ti = FCString::Atoi(*At);
		}
		TArray<UBRGoreComponent*> G = Gores(W);
		const ABRHumanTarget* T = G.IsValidIndex(Ti) ? G[Ti]->GetTarget() : nullptr;
		FVector P = FVector::ZeroVector, StumpAxis = FVector::ZeroVector;
		bool bOk = false;
		if (What.StartsWith(TEXT("part:")))
		{
			// a live severed part, else (promoted / split by a hit) the biggest human_* destruction pieces
			bOk = PartCentre(W, FCString::Atoi(*What.Mid(5)), P) || PieceCentre(W, FCString::Atoi(*What.Mid(5)), P);
		}
		else if (What.StartsWith(TEXT("piece:")))
		{
			bOk = PieceCentre(W, FCString::Atoi(*What.Mid(6)), P);
		}
		else if (What.StartsWith(TEXT("stump:")) && T)
		{
			// the joint of the sever bone (its origin) = the cut plane
			const FName Joint(*What.Mid(6));
			static const TMap<FString, FString> Bone = { {TEXT("wrist"), TEXT("hand")}, {TEXT("elbow"), TEXT("lowerarm")}, {TEXT("shoulder"), TEXT("upperarm")},
			                                             {TEXT("ankle"), TEXT("foot")}, {TEXT("knee"), TEXT("calf")}, {TEXT("hip"), TEXT("thigh")} };
			FString J = Joint.ToString(), Side;
			if (J == TEXT("neck"))
			{
				P = T->GetBody()->GetBoneLocation(TEXT("neck_02"));
				StumpAxis = (P - T->GetBody()->GetBoneLocation(TEXT("spine_05"))).GetSafeNormal();
				bOk = true;
			}
			else if (J.Split(TEXT("_"), &J, &Side) && Bone.Contains(J))
			{
				const FName Bn(*(Bone[J] + TEXT("_") + Side));
				P = T->GetBody()->GetBoneLocation(Bn);
				const FName Parent = T->GetBody()->GetParentBone(Bn);
				// the parent of the twist-split bones is the segment's main bone: walk up to a real joint
				FName Up = Parent;
				for (int32 K = 0; K < 3 && Up.ToString().Contains(TEXT("twist")); ++K) { Up = T->GetBody()->GetParentBone(Up); }
				StumpAxis = (P - T->GetBody()->GetBoneLocation(Up)).GetSafeNormal();
				bOk = true;
			}
		}
		else if (What == TEXT("head") && T)
		{
			P = T->GetBody()->GetBoneLocation(TEXT("head"));
			bOk = true;
		}
		else if (What == TEXT("target") && T)
		{
			P = T->GetPelvisLocation();
			bOk = true;
		}
		else
		{
			TArray<FString> X;
			What.ParseIntoArray(X, TEXT(","));
			if (X.Num() == 3)
			{
				P = FVector(FCString::Atof(*X[0]), FCString::Atof(*X[1]), FCString::Atof(*X[2]));
				bOk = true;
			}
		}
		if (!bOk)
		{
			Say(Ar, FString::Printf(TEXT("BRGORE cam: cannot resolve '%s'"), *A[0]));
			return;
		}
		// azimuth relative to the target's facing (0 = in front of it) when a target is involved, else world
		const float Yaw0 = T && !What.StartsWith(TEXT("part:")) && !What.StartsWith(TEXT("piece:")) ? static_cast<float>(T->GetActorRotation().Yaw) : 0.f;
		const float Ar0 = FMath::DegreesToRadians(Az + Yaw0), Er = FMath::DegreesToRadians(El);
		FVector Eye = P + FVector(FMath::Cos(Er) * FMath::Cos(Ar0), FMath::Cos(Er) * FMath::Sin(Ar0), FMath::Sin(Er)) * Dist;
		if (!StumpAxis.IsNearlyZero())
		{
			// look back along the limb at the cut face (slightly from the side / above)
			const FVector Side = FVector::CrossProduct(StumpAxis, FVector::UpVector).GetSafeNormal(1e-3, FVector::RightVector);
			Eye = P + (StumpAxis * 0.8 + Side * 0.35 * FMath::Cos(Ar0) + FVector::UpVector * 0.35).GetSafeNormal() * Dist;
		}
		if (!GCam.IsValid())
		{
			FActorSpawnParameters Sp;
			Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			GCam = W->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Sp);
		}
		ACameraActor* C = GCam.Get();
		C->SetActorLocationAndRotation(Eye, (P - Eye).Rotation());
		C->GetCameraComponent()->SetFieldOfView(Fov);
		C->GetCameraComponent()->bConstrainAspectRatio = false;
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(W, 0))
		{
			PC->SetViewTargetWithBlend(C, 0.f);
		}
		Say(Ar, FString::Printf(TEXT("BRGORE cam %s at %s looking at %s"), *A[0], *Eye.ToCompactString(), *P.ToCompactString()));
	}

	void Costs(const TArray<FString>&, UWorld*, FOutputDevice& Ar)
	{
		TArray<float> C = UBRGoreComponent::SeverCostsMs();
		if (C.Num() == 0)
		{
			Say(Ar, TEXT("BRGORE costs: no events yet"));
			return;
		}
		C.Sort();
		auto Pct = [](const TArray<float>& V, float Q) { return V[FMath::Clamp(FMath::CeilToInt32(Q * V.Num()) - 1, 0, V.Num() - 1)]; };
		Say(Ar, FString::Printf(TEXT("BRGORE costs: %d events gt ms p50 %.2f p90 %.2f p99 %.2f max %.2f (incl. the OnSever handlers)"), C.Num(), Pct(C, 0.5f), Pct(C, 0.9f),
		                        Pct(C, 0.99f), C.Last()));
		TArray<float> O = UBRGoreComponent::OwnSeverCostsMs();
		if (O.Num() > 0)
		{
			O.Sort();
			Say(Ar, FString::Printf(TEXT("BRGORE own costs (sever + reveal frames, without other areas' handlers): %d gt ms p50 %.2f p90 %.2f p99 %.2f max %.2f"), O.Num(),
			                        Pct(O, 0.5f), Pct(O, 0.9f), Pct(O, 0.99f), O.Last()));
		}
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GStatus(TEXT("br.gore.Status"), TEXT("br.gore.Status: gore state of every human target"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Status));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GSever(TEXT("br.gore.Sever"), TEXT("br.gore.Sever <joint> [target=i] [ns=N]: force a sever (gate bypassed)"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Sever));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GHead(TEXT("br.gore.Head"), TEXT("br.gore.Head [target=i] [j=J]: force cranial destruction"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Head));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GShootPart(TEXT("br.gore.ShootPart"), TEXT("br.gore.ShootPart [i] [gun] [dist=m]: real shot at a severed part"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&ShootPart));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GCamCmd(TEXT("br.gore.Cam"), TEXT("br.gore.Cam <part:i|stump:joint[@t]|head[@t]|target[@t]|x,y,z> [dist] [az] [el] [fov]"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Cam));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GCosts(TEXT("br.gore.Costs"), TEXT("br.gore.Costs: sever / head event game-thread costs"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Costs));
}

// ─── automation: BR.Gore.Mesh (pure geometry: posed build + skull plates on a synthetic head) ────────────────────────
#include "Misc/AutomationTest.h"

namespace BRGoreTest
{
	/** Lat-long sphere skin source (seam vertices duplicated like a real UV-split mesh), one bone, slot "skin". */
	TSharedPtr<BRGore::FSkinSource, ESPMode::ThreadSafe> SphereSource(double R, int32 NPhi, int32 NTh, bool bFlip)
	{
		TSharedPtr<BRGore::FSkinSource, ESPMode::ThreadSafe> S = MakeShared<BRGore::FSkinSource, ESPMode::ThreadSafe>();
		S->SlotNames = { TEXT("skin") };
		S->BoneNames = { TEXT("head") };
		S->BoneRefCS = { FTransform::Identity };
		auto Add = [&](const FVector3d& D, const FVector2f& Uv)
		{
			S->Pos.Add(FVector3f(D * R));
			S->Nrm.Add(FVector3f(D));
			S->UV0.Add(Uv);
			S->UV1.Add(Uv);
			S->Bones.Add(FIntVector4(0, 0, 0, 0));
			S->Weights.Add(FVector4f(1, 0, 0, 0));
			return S->Pos.Num() - 1;
		};
		TArray<int32> G;
		for (int32 I = 0; I < NPhi; ++I)
		{
			const double Phi = UE_DOUBLE_PI * I / (NPhi - 1);
			for (int32 J = 0; J <= NTh; ++J)   // J == NTh duplicates J == 0 (UV seam)
			{
				const double Th = 2.0 * UE_DOUBLE_PI * J / NTh;
				G.Add(Add(FVector3d(FMath::Sin(Phi) * FMath::Cos(Th), FMath::Sin(Phi) * FMath::Sin(Th), FMath::Cos(Phi)), FVector2f(float(J) / NTh, float(I) / (NPhi - 1))));
			}
		}
		auto Tri = [&](int32 A, int32 B, int32 C)
		{
			if (bFlip) Swap(B, C);
			S->Tris.Append({ A, B, C });
			S->TriSlot.Add(0);
		};
		const int32 W = NTh + 1;
		for (int32 I = 0; I < NPhi - 1; ++I)
		{
			for (int32 J = 0; J < NTh; ++J)
			{
				const int32 A = G[I * W + J], B = G[I * W + J + 1], C = G[(I + 1) * W + J], D = G[(I + 1) * W + J + 1];
				// one winding (Flip swaps it): BuildPosedMesh must orient both outward from the vertex normals
				if (I > 0) Tri(A, C, B);
				if (I < NPhi - 2) Tri(B, C, D);
			}
		}
		return S;
	}

	int32 BoundaryEdges(const UE::Geometry::FDynamicMesh3& M)
	{
		int32 N = 0;
		for (const int32 E : M.EdgeIndicesItr())
		{
			N += M.IsBoundaryEdge(E) ? 1 : 0;
		}
		return N;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRGoreMeshTest, "BR.Gore.Mesh", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRGoreMeshTest::RunTest(const FString&)
{
	using namespace UE::Geometry;
	const double R = 9.0;
	for (int32 Flip = 0; Flip < 2; ++Flip)
	{
		BRGore::FPoseInput In;
		In.Src = BRGoreTest::SphereSource(R, 24, 40, Flip == 1);
		In.Skin = { FMatrix44f::Identity };
		In.SlotMap = { 0 };
		FDynamicMesh3 M;
		BRGore::FPosedStats St;
		const double T0 = FPlatformTime::Seconds();
		BRGore::BuildPosedMesh({ In }, M, BRGore::FPosedMeshOpts(), &St);
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		const double V = 4.0 / 3.0 * UE_DOUBLE_PI * R * R * R;
		UE_LOG(LogBRGoreTest, Display, TEXT("BR.Gore.Mesh posed (flip %d): %d tris, %d verts, welded %d, boundary %d, volume %.0f / %.0f cm3, flipped %d, %.2f ms"), Flip, St.Tris, St.Verts,
		       St.Welded, BRGoreTest::BoundaryEdges(M), St.SignedVolumeCm3, V, St.bFlipped ? 1 : 0, Ms);
		TestTrue(TEXT("posed sphere is closed after the weld"), BRGoreTest::BoundaryEdges(M) == 0);
		TestTrue(TEXT("posed sphere volume positive and ~4/3 pi r^3"), St.SignedVolumeCm3 > 0.9 * V && St.SignedVolumeCm3 < 1.05 * V);
		if (Flip == 1)
		{
			continue;
		}
		BRGore::FHeadParams P;
		P.Exit = FVector3d(0, R, 0);
		P.Entry = FVector3d(0, -R, 0);
		P.Seed = 7;
		TArray<BRGore::FHeadPiece> Pieces;
		BRGore::FHeadStats Hs;
		const double T1 = FPlatformTime::Seconds();
		BRGore::BuildHeadPieces(M, P, Pieces, &Hs);
		const double Ms2 = (FPlatformTime::Seconds() - T1) * 1000.0;
		int32 Open = 0, Neg = 0;
		double Area = 0.0;
		for (const BRGore::FHeadPiece& Pc : Pieces)
		{
			Open += BRGoreTest::BoundaryEdges(Pc.Mesh) > 0 ? 1 : 0;
			Neg += BRGore::VolumeArea(Pc.Mesh).X <= 0.0 ? 1 : 0;
			Area += Pc.bBrain ? 0.0 : Pc.AreaCm2;
		}
		const double SphereA = 4.0 * UE_DOUBLE_PI * R * R;
		UE_LOG(LogBRGoreTest, Display, TEXT("BR.Gore.Mesh head: %d plates (%.3f kg, area %.0f / %.0f cm2) + %d brain (%.3f kg), open %d, non-positive %d, %d tris, %.2f ms"), Hs.Plates, Hs.PlateKg,
		       Area, SphereA, Hs.Brain, Hs.BrainKg, Open, Neg, Hs.Tris, Ms2);
		TestTrue(TEXT("6..16 plates"), Hs.Plates >= 6 && Hs.Plates <= 16);
		TestTrue(TEXT("every piece closed"), Open == 0);
		TestTrue(TEXT("every piece positive volume"), Neg == 0);
		TestTrue(TEXT("plates cover the surface"), FMath::Abs(Area - SphereA) < 0.05 * SphereA);
		TestTrue(TEXT("brain pieces / mass"), Hs.Brain == P.BrainPieces && FMath::IsNearlyEqual(Hs.BrainKg, P.BrainKg, 1e-3));
		const double PlateKg = SphereA * (P.ScalpCm * P.ScalpDensity + P.BoneCm * P.BoneDensity) * 1e-6;
		TestTrue(TEXT("plate mass = area x (scalp + bone)"), FMath::IsNearlyEqual(Hs.PlateKg, PlateKg, 0.05 * PlateKg));
	}
	return true;
}
