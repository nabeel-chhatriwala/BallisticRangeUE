// COVERAGE: scripted test helpers (console; used by offscreen -BRScript runs). They aim at geometry the coverage models
// know (trunk station, k-th biggest branch, target plate, fence) and fire through the real shot path (br.Fire).
#include "Destruction/BRCoverageImpl.h"
#if BRCOV_WIP

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRRangeTargets.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCovTest, Log, All);

namespace
{
/** Nearest tree instance (with collision: the LOD0 band) to (X, Y); a converted tree (hidden instance) by its record. */
bool CovNearestTree(UWorld* W, UBRCoverageSubsystem* S, const FVector2D& XY, UInstancedStaticMeshComponent*& OutI, int32& OutK, FTransform& OutXf)
{
	double Best = TNumericLimits<double>::Max();
	OutI = nullptr;
	TSharedPtr<const BRCoverage::FTreeModel, ESPMode::ThreadSafe> Rm;
	if (S->TreeNear(XY, OutXf, Rm))
	{
		Best = FVector2D::Distance(FVector2D(OutXf.GetLocation()), XY);
	}
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (UInstancedStaticMeshComponent* I : Isms)
		{
			if (!I || !S->IsTreeBand0(I))
			{
				continue;
			}
			for (int32 K = 0; K < I->GetInstanceCount(); ++K)
			{
				FTransform Xf;
				I->GetInstanceTransform(K, Xf, true);
				const double D = FVector2D::Distance(FVector2D(Xf.GetLocation()), XY);
				if (D < Best && Xf.GetScale3D().X > 0.01)
				{
					Best = D;
					OutI = I;
					OutK = K;
					OutXf = Xf;
				}
			}
		}
	}
	if (!OutI && Rm.IsValid())
	{
		// the record's tree is the nearest: hand back any tree component for the model lookup (same mesh)
		for (TActorIterator<AActor> It(W); It && !OutI; ++It)
		{
			TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
			for (UInstancedStaticMeshComponent* I : Isms)
			{
				if (I && I->GetStaticMesh() && I->GetStaticMesh()->GetName() == Rm->Name && S->IsTreeBand0(I))
				{
					OutI = I;
					OutK = 0;
					break;
				}
			}
		}
	}
	return OutI != nullptr;
}

FVector GCovClutterAt = FVector::ZeroVector;
/** br.cov.TreeAt remembers a tree position: "@ @" in the x / y slots of the tree commands uses it. */
FVector2D GCovTreeXY(0, 0);
FVector2D CovXY(const FString& X, const FString& Y)
{
	return X == TEXT("@") ? GCovTreeXY : FVector2D(FCString::Atod(*X), FCString::Atod(*Y));
}

void CovExec(UWorld* W, const FString& Cmd)
{
	UE_LOG(LogBRCovTest, Log, TEXT("BRCOVTEST exec %s"), *Cmd);
	if (GEngine)
	{
		GEngine->Exec(W, *Cmd);
	}
}
}

// br.cov.FireTree <gun> <x> <y> <trunk|branch> <heightCm | branch rank> [lateralCm] [distM] [yawDeg]
// trunk: aims at the trunk centre at that height (+ lateral offset across the line of fire); branch: the k-th biggest
// branch's midpoint. The shooter stands distM away (horizontal), at yawDeg around the tree (0 = from -X, i.e. the bench side).
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireTree(TEXT("br.cov.FireTree"), TEXT("br.cov.FireTree <gun> <x> <y> <trunk|branch> <heightCm|rank> [lateralCm] [distM] [yawDeg]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 5)
		{
			return;
		}
		UInstancedStaticMeshComponent* I = nullptr;
		int32 K = 0;
		FTransform Xf;
		if (!CovNearestTree(W, S, CovXY(A[1], A[2]), I, K, Xf))
		{
			UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST no tree near %s %s"), *A[1], *A[2]);
			return;
		}
		TSharedPtr<const BRCoverage::FTreeModel, ESPMode::ThreadSafe> M = S->TreeModel(I->GetStaticMesh(), I, true);
		if (!M.IsValid())
		{
			UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST tree model not ready"));
			return;
		}
		const double Lat = A.Num() > 5 ? FCString::Atod(*A[5]) : 0.0;
		const double Dist = (A.Num() > 6 ? FCString::Atod(*A[6]) : 12.0) * 100.0;
		const double Yaw = FMath::DegreesToRadians(A.Num() > 7 ? FCString::Atod(*A[7]) : 0.0);
		FVector Target;
		if (A[3] == TEXT("trunk"))
		{
			const double Z = FCString::Atod(*A[4]);
			const FVector Sc = Xf.GetScale3D();
			const FVector2d C = M->TrunkCenterAt(Z / FMath::Max(0.1, Sc.Z));
			Target = Xf.TransformPosition(FVector(C.X, C.Y, Z / FMath::Max(0.1, Sc.Z)));
		}
		else
		{
			// "branch <rank>": the rank-th biggest branch by wood volume; "branchd <diameter cm>[.k]": the k-th branch whose
			// diameter at the aim point is nearest that diameter (aim: the member's local centre 35 % along it, on the wood)
			const bool bDia = A[3] == TEXT("branchd");
			const double Sc = Xf.GetScale3D().X;
			TArray<TPair<double, int32>> Br;
			TArray<FVector3d> AimAt;
			TArray<double> AimR;
			for (int32 P = 1; P < M->Parts.Num(); ++P)
			{
				const BRCoverage::FPart& Pp = M->Parts[P];
				if (Pp.Kind != BRCoverage::EPart::Branch || Pp.Length * Sc < 50.0)
				{
					continue;
				}
				const FVector3d P35 = Pp.Base + (Pp.Tip - Pp.Base) * 0.35;
				FVector3d C = P35, Ax;
				double R = Pp.RadiusBase;
				if (!BRCoverage::LocalMemberAt(*M, P, P35, 25.0 / FMath::Max(0.1, Sc), C, Ax, R))
				{
					continue;   // no wood around that point to aim at
				}
				const double Key = bDia ? FMath::Abs(2.0 * R * Sc - FCString::Atod(*A[4])) : -Pp.WoodCm3;
				Br.Add(TPair<double, int32>(Key, P));
				AimAt.Add(C);
				AimR.Add(R * Sc);
			}
			if (Br.Num() == 0)
			{
				return;
			}
			TArray<int32> Order;
			for (int32 Q = 0; Q < Br.Num(); ++Q)
			{
				Order.Add(Q);
			}
			Order.Sort([&Br](int32 La, int32 Ra) { return Br[La].Key < Br[Ra].Key; });
			const int32 Pick = bDia ? (A.Num() > 8 ? FCString::Atoi(*A[8]) : 0) : FCString::Atoi(*A[4]);
			const int32 Oi = Order[FMath::Clamp(Pick, 0, Order.Num() - 1)];
			const BRCoverage::FPart& P = M->Parts[Br[Oi].Value];
			Target = Xf.TransformPosition(FVector(AimAt[Oi]));
			UE_LOG(LogBRCovTest, Log, TEXT("BRCOVTEST branch %s %s = part %d (diameter %.1f cm at the aim point, %.0f cm long)"), *A[3], *A[4], Br[Oi].Value, 2.0 * AimR[Oi],
			       P.Length * Sc);
		}
		const FVector Toward(-FMath::Cos(Yaw), -FMath::Sin(Yaw), 0.0);   // shooter side
		const FVector Side(-Toward.Y, Toward.X, 0.0);
		Target += Side * Lat;
		const FVector From = Target + Toward * Dist + FVector(0, 0, 10.0);
		CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], From.X, From.Y, From.Z, Target.X, Target.Y, Target.Z));
	}));

// br.cov.LookTree <x> <y> <distM> <heightCm> [yawDeg] [lookHeightCm]: the camera at distM from the tree, looking at it
static FAutoConsoleCommandWithWorldAndArgs GBrCovLookTree(TEXT("br.cov.LookTree"), TEXT("br.cov.LookTree <x> <y> <distM> <eyeHeightCm> [yawDeg] [lookHeightCm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 4)
		{
			return;
		}
		UInstancedStaticMeshComponent* I = nullptr;
		int32 K = 0;
		FTransform Xf;
		if (!CovNearestTree(W, S, CovXY(A[0], A[1]), I, K, Xf))
		{
			return;
		}
		const double Yaw = FMath::DegreesToRadians(A.Num() > 4 ? FCString::Atod(*A[4]) : 0.0);
		const FVector Toward(-FMath::Cos(Yaw), -FMath::Sin(Yaw), 0.0);
		const FVector Base = Xf.GetLocation();
		const FVector Eye = Base + Toward * FCString::Atod(*A[2]) * 100.0 + FVector(0, 0, FCString::Atod(*A[3]));
		const FVector At = Base + FVector(0, 0, A.Num() > 5 ? FCString::Atod(*A[5]) : 400.0);
		CovExec(W, FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, At.X, At.Y, At.Z));
	}));

// br.cov.TreeAt <meshFilter> [k] [nearX nearY]: the k-th nearest instance (to nearX/nearY, default the range origin) of a
// tree mesh whose name contains meshFilter; remembered for "@ @" in the tree commands
static FAutoConsoleCommandWithWorldAndArgs GBrCovTreeAt(TEXT("br.cov.TreeAt"), TEXT("br.cov.TreeAt <meshFilter> [k] [nearX nearY]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 1)
		{
			return;
		}
		const FVector2D Near = A.Num() > 3 ? FVector2D(FCString::Atod(*A[2]), FCString::Atod(*A[3])) : FVector2D(0, 0);
		TArray<TPair<double, FVector2D>> Found;
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
			for (UInstancedStaticMeshComponent* I : Isms)
			{
				if (!I || !I->GetStaticMesh() || !S->IsTreeBand0(I) ||
				    !I->GetStaticMesh()->GetName().Contains(A[0]))
				{
					continue;
				}
				for (int32 K = 0; K < I->GetInstanceCount(); ++K)
				{
					FTransform Xf;
					I->GetInstanceTransform(K, Xf, true);
					if (Xf.GetScale3D().X > 0.01)
					{
						Found.Add(TPair<double, FVector2D>(FVector2D::Distance(FVector2D(Xf.GetLocation()), Near), FVector2D(Xf.GetLocation())));
					}
				}
			}
		}
		Found.Sort([](const TPair<double, FVector2D>& L, const TPair<double, FVector2D>& R) { return L.Key < R.Key; });
		if (Found.Num() == 0)
		{
			UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST no tree %s"), *A[0]);
			return;
		}
		const int32 K = FMath::Clamp(A.Num() > 1 ? FCString::Atoi(*A[1]) : 0, 0, Found.Num() - 1);
		GCovTreeXY = Found[K].Value;
		UE_LOG(LogBRCovTest, Log, TEXT("BRCOVTEST tree %s #%d of %d at (%.0f, %.0f)"), *A[0], K, Found.Num(), GCovTreeXY.X, GCovTreeXY.Y);
	}));

// br.cov.FireTarget <gun> <targetId> [uCm] [vCm] [distM] [yawDeg]: shoots the face of a range target (steel-25 ...) from
// distM in front of it (u right / v up from the face centre, as the shooter sees it)
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireTarget(TEXT("br.cov.FireTarget"), TEXT("br.cov.FireTarget <gun> <targetId> [uCm] [vCm] [distM] [yawDeg] [look 0|1]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRTargetSubsystem* T = W ? W->GetSubsystem<UBRTargetSubsystem>() : nullptr;
		if (!T || A.Num() < 2)
		{
			return;
		}
		T->BindTargets();
		for (const UBRTargetSubsystem::FTarget& Tg : T->GetTargets())
		{
			if (Tg.Id != A[1])
			{
				continue;
			}
			FVector R, U, F;
			Tg.Frame(R, U, F);
			const double Uc = A.Num() > 2 ? FCString::Atod(*A[2]) : 0.0, Vc = A.Num() > 3 ? FCString::Atod(*A[3]) : 0.0;
			const double Dist = (A.Num() > 4 ? FCString::Atod(*A[4]) : 25.0) * 100.0;
			const double Yaw = FMath::DegreesToRadians(A.Num() > 5 ? FCString::Atod(*A[5]) : 0.0);
			// the plate face where it hangs now (swinging plates: aim at the live component's centre plane)
			FVector C = Tg.CenterCm;
			if (const UStaticMeshComponent* P = Tg.Plate.Get())
			{
				C = P->Bounds.Origin;
			}
			const FVector Target = C + R * Uc + U * Vc;
			const FVector Back = (F * FMath::Cos(Yaw) + R * FMath::Sin(Yaw)).GetSafeNormal();
			const FVector From = Target + Back * Dist;
			if (A.Num() > 6 && FCString::Atoi(*A[6]) != 0)
			{
				CovExec(W, FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), From.X, From.Y, From.Z, Target.X, Target.Y, Target.Z));
			}
			CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], From.X, From.Y, From.Z, Target.X, Target.Y, Target.Z));
			return;
		}
		UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST no target %s"), *A[1]);
	}));

// br.cov.LookTarget <targetId> <distM> [yawDeg] [upCm]
static FAutoConsoleCommandWithWorldAndArgs GBrCovLookTarget(TEXT("br.cov.LookTarget"), TEXT("br.cov.LookTarget <targetId> <distM> [yawDeg] [upCm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRTargetSubsystem* T = W ? W->GetSubsystem<UBRTargetSubsystem>() : nullptr;
		if (!T || A.Num() < 2)
		{
			return;
		}
		T->BindTargets();
		for (const UBRTargetSubsystem::FTarget& Tg : T->GetTargets())
		{
			if (Tg.Id != A[0])
			{
				continue;
			}
			FVector R, U, F;
			Tg.Frame(R, U, F);
			const double Yaw = FMath::DegreesToRadians(A.Num() > 2 ? FCString::Atod(*A[2]) : 0.0);
			const FVector Back = (F * FMath::Cos(Yaw) + R * FMath::Sin(Yaw)).GetSafeNormal();
			const FVector Eye = Tg.CenterCm + Back * FCString::Atod(*A[1]) * 100.0 + FVector(0, 0, A.Num() > 3 ? FCString::Atod(*A[3]) : 0.0);
			CovExec(W, FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, Tg.CenterCm.X, Tg.CenterCm.Y, Tg.CenterCm.Z));
			return;
		}
	}));

// br.cov.FireClutter <gun> <meshFilter> <nearX> <nearY> [distM] [look 0|1]: shoots the nearest small clutter item (brass, pebble)
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireClutter(TEXT("br.cov.FireClutter"), TEXT("br.cov.FireClutter <gun> <meshFilter> <nearX> <nearY> [distM] [look 0|1]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 4)
		{
			return;
		}
		FVector C;
		float R = 1.f;
		if (!S->FindClutterItem(A[1], FVector(FCString::Atod(*A[2]), FCString::Atod(*A[3]), 0.0), C, R))
		{
			UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST no clutter item '%s'"), *A[1]);
			return;
		}
		const double Dist = (A.Num() > 4 ? FCString::Atod(*A[4]) : 4.0) * 100.0;
		const FVector From = C + FVector(-0.8, 0.2, 0.55).GetSafeNormal() * Dist;
		UE_LOG(LogBRCovTest, Log, TEXT("BRCOVTEST clutter '%s' at %s r %.1f cm"), *A[1], *C.ToString(), R);
		GCovClutterAt = C;
		if (A.Num() > 5 && FCString::Atoi(*A[5]) != 0)
		{
			const FVector Eye = C + FVector(-0.6, -0.7, 0.45).GetSafeNormal() * 120.0;
			CovExec(W, FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, C.X, C.Y, C.Z));
		}
		CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], From.X, From.Y, From.Z, C.X, C.Y, C.Z));
	}));

// br.cov.FireGroundAt <gun> <n> [spreadCm]: n rounds into the ground where the last br.cov.FireClutter item lay (TERRAIN digs
// there: the key-H test for instances moved by several systems)
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireGroundAt(TEXT("br.cov.FireGroundAt"), TEXT("br.cov.FireGroundAt <gun> <n> [spreadCm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 2)
		{
			return;
		}
		const int32 N = FMath::Clamp(FCString::Atoi(*A[1]), 1, 64);
		const double Sp = A.Num() > 2 ? FCString::Atod(*A[2]) : 15.0;
		for (int32 K = 0; K < N; ++K)
		{
			const double Ang = K * 2.399963, R = Sp * FMath::Sqrt((K + 0.5) / N);
			const FVector T = GCovClutterAt + FVector(R * FMath::Cos(Ang), R * FMath::Sin(Ang), -2.0);
			const FVector F = T + FVector(-0.6, 0.1, 0.8).GetSafeNormal() * 500.0;
			CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], F.X, F.Y, F.Z, T.X, T.Y, T.Z));
		}
	}));

// br.cov.LookMember <structureId> <memberFilter> <distM> [yawDeg] [eyeHeightCm]: the camera at distM from the member's centre
static FAutoConsoleCommandWithWorldAndArgs GBrCovLookMember(TEXT("br.cov.LookMember"), TEXT("br.cov.LookMember <structureId> <memberFilter> <distM> [yawDeg] [eyeHeightCm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		FBox B;
		if (!S || A.Num() < 3 || !S->FindMember(A[0], A[1], B))
		{
			return;
		}
		const double Yaw = FMath::DegreesToRadians(A.Num() > 3 ? FCString::Atod(*A[3]) : 0.0);
		const FVector C = B.GetCenter();
		const FVector Eye = C + FVector(-FMath::Cos(Yaw), -FMath::Sin(Yaw), 0.0) * FCString::Atod(*A[2]) * 100.0 + FVector(0, 0, A.Num() > 4 ? FCString::Atod(*A[4]) : 100.0);
		CovExec(W, FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, C.X, C.Y, C.Z));
	}));

// br.cov.FireMember <gun> <structureId> <memberFilter> <heightFrac 0..1> [lateralCm] [distM] [yawDeg]
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireMember(TEXT("br.cov.FireMember"), TEXT("br.cov.FireMember <gun> <structureId> <memberFilter> <heightFrac> [lateralCm] [distM] [yawDeg]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || A.Num() < 4)
		{
			return;
		}
		FBox B;
		if (!S->FindMember(A[1], A[2], B))
		{
			UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST no member %s/%s"), *A[1], *A[2]);
			return;
		}
		const double Hf = FCString::Atod(*A[3]);
		const double Lat = A.Num() > 4 ? FCString::Atod(*A[4]) : 0.0;
		const double Dist = (A.Num() > 5 ? FCString::Atod(*A[5]) : 10.0) * 100.0;
		const double Yaw = FMath::DegreesToRadians(A.Num() > 6 ? FCString::Atod(*A[6]) : 0.0);
		const FVector Toward(-FMath::Cos(Yaw), -FMath::Sin(Yaw), 0.0);
		const FVector Side(-Toward.Y, Toward.X, 0.0);
		const FVector Target = FVector(B.GetCenter().X, B.GetCenter().Y, FMath::Lerp(B.Min.Z, B.Max.Z, Hf)) + Side * Lat;
		const FVector From = Target + Toward * Dist;
		CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], From.X, From.Y, From.Z, Target.X, Target.Y, Target.Z));
	}));

// br.cov.FireAt <gun> <x> <y> <z> <fromDx> <fromDy> <fromDz>: shoots the point from point + (dx, dy, dz)
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireAt(TEXT("br.cov.FireAt"), TEXT("br.cov.FireAt <gun> <x> <y> <z> <fromDx> <fromDy> <fromDz>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 7)
		{
			return;
		}
		const FVector T(FCString::Atod(*A[1]), FCString::Atod(*A[2]), FCString::Atod(*A[3]));
		const FVector F = T + FVector(FCString::Atod(*A[4]), FCString::Atod(*A[5]), FCString::Atod(*A[6]));
		CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], F.X, F.Y, F.Z, T.X, T.Y, T.Z));
	}));

// br.cov.FireWire <gun> <nearX> <nearY> <count> [spreadCm] [distM] [heightCm]: bursts through the nearest chain-link fabric
// (a component with a wire card material): count shots spread over a disc of spreadCm on it, from distM in front
static FAutoConsoleCommandWithWorldAndArgs GBrCovFireWire(TEXT("br.cov.FireWire"), TEXT("br.cov.FireWire <gun> <nearX> <nearY> <count> [spreadCm] [distM] [heightCm] [look 0|1]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 4)
		{
			return;
		}
		const FVector2D Near(FCString::Atod(*A[1]), FCString::Atod(*A[2]));
		UStaticMeshComponent* Best = nullptr;
		double BestD = TNumericLimits<double>::Max();
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			TInlineComponentArray<UStaticMeshComponent*> Smcs(*It);
			for (UStaticMeshComponent* C : Smcs)
			{
				if (!C || C->IsA<UInstancedStaticMeshComponent>())
				{
					continue;
				}
				bool bWire = false;
				for (int32 K = 0; K < C->GetNumMaterials(); ++K)
				{
					const UMaterialInterface* Mi = C->GetMaterial(K);
					bWire |= Mi && Mi->GetBlendMode() != BLEND_Opaque && (Mi->GetName().ToLower().Contains(TEXT("chainlink")) || Mi->GetName().ToLower().Contains(TEXT("chain_link")));
				}
				// a fabric panel: long and thin in plan, not a post / gate frame
				const FVector Be = C->Bounds.BoxExtent;
				bWire &= FMath::Max(Be.X, Be.Y) > 40.0 && FMath::Min(Be.X, Be.Y) < 0.15 * FMath::Max(Be.X, Be.Y);
				const double D = FVector2D::Distance(FVector2D(C->Bounds.Origin), Near);
				if (bWire && D < BestD)
				{
					BestD = D;
					Best = C;
				}
			}
		}
		if (!Best)
		{
			UE_LOG(LogBRCovTest, Warning, TEXT("BRCOVTEST no chain-link near %s %s"), *A[1], *A[2]);
			return;
		}
		const FBox B = Best->Bounds.GetBox();
		const FVector E = B.GetExtent();
		// the fabric's normal: its thinnest horizontal extent
		const FVector N = E.X < E.Y ? FVector(1, 0, 0) : FVector(0, 1, 0);
		const FVector T = FVector(B.GetCenter().X, B.GetCenter().Y, B.Min.Z + (A.Num() > 6 ? FCString::Atod(*A[6]) : 120.0));
		const FVector Side = FVector::CrossProduct(N, FVector::UpVector);
		const int32 Count = FMath::Clamp(FCString::Atoi(*A[3]), 1, 64);
		const double Spread = A.Num() > 4 ? FCString::Atod(*A[4]) : 10.0;
		const double Dist = (A.Num() > 5 ? FCString::Atod(*A[5]) : 8.0) * 100.0;
		UE_LOG(LogBRCovTest, Log, TEXT("BRCOVTEST chain-link %s (%s): %d shots around %s"), Best->GetOwner() ? *Best->GetOwner()->GetName() : TEXT("?"), *Best->GetName(), Count, *T.ToString());
		if (A.Num() > 7 && FCString::Atoi(*A[7]) != 0)
		{
			const FVector Eye = T - N * 250.0 + Side * 60.0 + FVector(0, 0, 20.0);
			CovExec(W, FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, T.X, T.Y, T.Z));
		}
		for (int32 K = 0; K < Count; ++K)
		{
			const double Ang = K * 2.399963, R = Spread * FMath::Sqrt((K + 0.5) / Count);
			const FVector P = T + Side * (R * FMath::Cos(Ang)) + FVector(0, 0, R * FMath::Sin(Ang));
			const FVector F = P - N * Dist;
			CovExec(W, FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[0], F.X, F.Y, F.Z, P.X, P.Y, P.Z));
		}
	}));

#endif   // BRCOV_WIP
