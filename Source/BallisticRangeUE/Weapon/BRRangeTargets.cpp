#include "Weapon/BRRangeTargets.h"

#include "Components/DecalComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Components/DynamicMeshComponent.h"
#include "Destruction/BRMeshOps.h"
#include "Data/BRGameData.h"
#include "Data/BRMapProfile.h"   // W14 CORE: the map profile's "targets"

DEFINE_LOG_CATEGORY_STATIC(LogBRTargets, Log, All);

namespace
{
struct FTargetRow
{
	const TCHAR* Id;
	bool bSteel;
	FVector Center;
	double W, H;
	FVector Normal;
};

// ue_scripts/range/dump/targets.json (Godot RangeWorld targets) -> UE: centre (cm), plate size (m), face normal
const FTargetRow GTargetRows[] = {
	{TEXT("steel-7"), true, FVector(700.00, -298.46, 135.00), 0.4500, 0.7515, FVector(-0.93969, 0.34202, 0.0)},
	{TEXT("steel-15"), true, FVector(1500.00, -449.27, 130.00), 0.3000, 0.3000, FVector(-0.96363, 0.26724, 0.0)},
	{TEXT("steel-25"), true, FVector(2500.00, -580.84, 135.00), 0.4500, 0.7515, FVector(-0.97630, 0.21644, 0.0)},
	{TEXT("paper-25"), false, FVector(2500.00, -368.22, 140.00), 0.6000, 0.6000, FVector(-0.99027, 0.13917, 0.0)},
	{TEXT("steel-100"), true, FVector(10000.00, -530.37, 102.50), 0.3000, 0.3000, FVector(-0.99863, 0.05234, 0.0)},
	{TEXT("paper-100"), false, FVector(10000.00, -176.65, 150.00), 1.0000, 1.0000, FVector(-0.99985, 0.01745, 0.0)},
	{TEXT("steel-200"), true, FVector(20000.00, 1160.11, 102.50), 0.3000, 0.3000, FVector(-0.99834, -0.05756, 0.0)},
	{TEXT("steel-300"), true, FVector(30000.00, 2794.15, 112.55), 0.3000, 0.5010, FVector(-0.99572, -0.09237, 0.0)},
	{TEXT("steel-400"), true, FVector(40000.00, 1611.39, 110.00), 0.4000, 0.4000, FVector(-0.99919, -0.04013, 0.0)},
	{TEXT("steel-500"), true, FVector(50000.00, 3768.54, 117.50), 0.5000, 0.5000, FVector(-0.99719, -0.07498, 0.0)},
	{TEXT("steel-600"), true, FVector(60000.00, 6637.31, 145.10), 0.6000, 1.0020, FVector(-0.99396, -0.10973, 0.0)},
	{TEXT("steel-800"), true, FVector(80000.00, 3918.52, 140.00), 0.8000, 0.8000, FVector(-0.99881, -0.04885, 0.0)},
	{TEXT("steel-1000"), true, FVector(100000.00, 8407.31, 155.00), 1.0000, 1.0000, FVector(-0.99649, -0.08368, 0.0)},
	{TEXT("steel-1200"), true, FVector(120000.00, 3774.92, 170.00), 1.2000, 1.2000, FVector(-0.99951, -0.03141, 0.0)},
	{TEXT("steel-1500"), true, FVector(150000.00, 9970.96, 192.50), 1.5000, 1.5000, FVector(-0.99780, -0.06627, 0.0)},
	{TEXT("steel-2000"), true, FVector(200000.00, 20327.45, 230.00), 2.0000, 2.0000, FVector(-0.99488, -0.10106, 0.0)},
};

constexpr float GSteelRho = 7850.0f;
constexpr float GTargetGrav = 9.80665f;
constexpr int32 GMaxMarks = 384;
const TCHAR* GDecalPath = TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal");

/** Godot rotation Ry(Yaw) * Rx(Pitch) (right-handed, target frame) as a world rotation via the frame (R, U, F). */
FQuat FrameRotation(const FVector& R, const FVector& U, const FVector& F, float AngleX, float AngleY)
{
	const float Cx = FMath::Cos(AngleX), Sx = FMath::Sin(AngleX), Cy = FMath::Cos(AngleY), Sy = FMath::Sin(AngleY);
	auto RotG = [&](const FVector& G) -> FVector
	{
		// Rx then Ry (column vectors, RH): x right, y up, z toward the shooter
		const FVector A(G.X, Cx * G.Y - Sx * G.Z, Sx * G.Y + Cx * G.Z);
		return FVector(Cy * A.X + Sy * A.Z, A.Y, -Sy * A.X + Cy * A.Z);
	};
	auto Map = [&](const FVector& V) -> FVector
	{
		const FVector G = RotG(FVector(FVector::DotProduct(V, R), FVector::DotProduct(V, U), FVector::DotProduct(V, F)));
		return R * G.X + U * G.Y + F * G.Z;
	};
	const FVector AX = Map(FVector::XAxisVector), AY = Map(FVector::YAxisVector), AZ = Map(FVector::ZAxisVector);
	FMatrix M = FMatrix::Identity;
	M.SetAxes(&AX, &AY, &AZ);
	return FQuat(M).GetNormalized();
}
}

FString UBRTargetSubsystem::FTarget::Label() const
{
	const int32 D = FMath::RoundToInt(DistanceM());
	if (!bSteel)
	{
		return FString::Printf(TEXT("%d m paper %dx%d cm"), D, FMath::RoundToInt(W * 100), FMath::RoundToInt(H * 100));
	}
	return W >= 1.0f ? FString::Printf(TEXT("%d m steel %.1f m"), D, W) : FString::Printf(TEXT("%d m steel %d cm"), D, FMath::RoundToInt(W * 100));
}

void UBRTargetSubsystem::FTarget::Frame(FVector& R, FVector& U, FVector& F) const
{
	F = Normal.GetSafeNormal2D();
	U = FVector::UpVector;
	R = FVector(F.Y, -F.X, 0.0);   // the shooter looks along −F; his right
}

void UBRTargetSubsystem::EnsureTable()
{
	if (Targets.Num() > 0)
	{
		return;
	}
	// W14 CORE: the map profile decides: "range" = Range_Main's table below (today), "none" = no range targets on this map,
	// {"id": [x, y, z] m} = named target points (no plate is bound: positions for missions, "target" / TargetPoint).
	const FBRMapProfile& Prof = BRMap::Profile(GetWorld());
	if (Prof.Targets == FBRMapProfile::ETargets::None)
	{
		static TWeakObjectPtr<UWorld> GLogged;
		if (GLogged.Get() != GetWorld())
		{
			GLogged = GetWorld();
			UE_LOG(LogBRTargets, Log, TEXT("W14 CORE map %s: no range targets (profile targets none)"), *Prof.ShortName);
		}
		return;
	}
	if (Prof.Targets == FBRMapProfile::ETargets::Inline)
	{
		for (const TPair<FString, FVector>& KV : Prof.InlineTargetsM)
		{
			FTarget T;
			T.Id = KV.Key;
			T.bSteel = true;
			T.CenterCm = KV.Value * 100.0;
			T.W = T.H = 0.5f;
			T.Normal = FVector(-1.0, 0.0, 0.0);
			Targets.Add(T);
		}
		bBound = true;   // points only: BindTargets never searches plates for them
		UE_LOG(LogBRTargets, Log, TEXT("W14 CORE map %s: %d inline target points (profile)"), *Prof.ShortName, Targets.Num());
		return;
	}
	for (const FTargetRow& Row : GTargetRows)
	{
		FTarget T;
		T.Id = Row.Id;
		T.bSteel = Row.bSteel;
		T.CenterCm = Row.Center;
		T.W = static_cast<float>(Row.W);
		T.H = static_cast<float>(Row.H);
		T.Normal = Row.Normal.GetSafeNormal();
		T.ThickCm = T.bSteel ? (T.DistanceM() >= 1000.0f ? 1.27f : 0.95f) : 0.3f;
		if (T.bSteel)
		{
			// range_target.gd _build_steel: chain-hung plate, pendulum about the bar + twist about the chains
			const bool bGong = FMath::IsNearlyEqual(T.W, T.H, 0.01f);
			const float Thick = T.DistanceM() >= 1000.0f ? 0.0127f : 0.0095f;
			const float Area = bGong ? PI * T.W * T.W * 0.25f : T.W * T.H * 0.86f;
			const float KH = bGong ? T.W * T.W / 16.0f : T.H * T.H / 12.0f;
			const float KW = bGong ? T.W * T.W / 16.0f : T.W * T.W / 12.0f;
			const float Ax = (bGong ? 0.3f : 0.12f) * T.W;
			const float ChainLen = 0.1f + 0.18f * T.H;
			T.Lp = T.H * 0.5f + ChainLen;
			const float Mass = Area * Thick * GSteelRho;
			T.Ix = Mass * (T.Lp * T.Lp + KH);
			T.Iy = Mass * KW;
			const float ChainSep = 2.0f * Ax * 1.1f;
			T.Kx = Mass * GTargetGrav * T.Lp;
			T.Ky = Mass * GTargetGrav * ChainSep * ChainSep / (4.0f * ChainLen);
			T.Wx = FMath::Sqrt(T.Kx / T.Ix);
			T.Wy = FMath::Sqrt(T.Ky / T.Iy);
			// pivot (bar axis): near plates (<= 30 m) hang tipped 0.2 rad face-down on angled hooks
			const float Tilt = T.DistanceM() <= 30.0f ? 0.2f : 0.0f;
			FVector R, U, F;
			T.Frame(R, U, F);
			T.PivotCm = T.CenterCm + (U * FMath::Cos(Tilt) + F * FMath::Sin(Tilt)) * T.Lp * 100.0f;
		}
		Targets.Add(T);
	}
}

int32 UBRTargetSubsystem::BindTargets()
{
	EnsureTable();
	UWorld* World = GetWorld();
	if (!World)
	{
		return 0;
	}
	bool bAllValid = bBound;
	for (const FTarget& T : Targets)
	{
		bAllValid &= T.Plate.IsValid();
	}
	if (bAllValid)
	{
		return Targets.Num();
	}
	if (BRMap::Profile(World).Targets != FBRMapProfile::ETargets::Range)
	{
		return Targets.Num();   // W14 CORE: "none" / inline target points: no proc_Targets plates to bind on this map
	}
	TArray<UStaticMeshComponent*> Candidates;
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		UStaticMeshComponent* C = It->GetStaticMeshComponent();
		if (C && C->GetStaticMesh() && C->GetStaticMesh()->GetPathName().Contains(TEXT("/proc_Targets/")))
		{
			Candidates.Add(C);
		}
	}
	int32 N = 0;
	for (FTarget& T : Targets)
	{
		if (T.Plate.IsValid())
		{
			++N;
			continue;
		}
		UStaticMeshComponent* Best = nullptr;
		double BestVol = TNumericLimits<double>::Max();
		for (UStaticMeshComponent* C : Candidates)
		{
			const FBox B = C->Bounds.GetBox().ExpandBy(3.0);
			if (B.IsInsideOrOn(T.CenterCm))
			{
				const double Vol = C->Bounds.GetBox().GetVolume();
				if (Vol < BestVol)
				{
					BestVol = Vol;
					Best = C;
				}
			}
		}
		if (Best)
		{
			if (T.bSteel && Best->Mobility != EComponentMobility::Movable)
			{
				Best->SetMobility(EComponentMobility::Movable);
			}
			T.Plate = Best;
			T.PlateRest = Best->GetComponentTransform();
			++N;
		}
		else
		{
			UE_LOG(LogBRTargets, Warning, TEXT("target %s: no proc_Targets plate actor around (%s)"), *T.Id, *T.CenterCm.ToString());
		}
	}
	bBound = true;
	UE_LOG(LogBRTargets, Log, TEXT("bound %d / %d range targets (%d candidate meshes)"), N, Targets.Num(), Candidates.Num());
	return N;
}

bool UBRTargetSubsystem::IsTargetComponent(const UPrimitiveComponent* Component) const
{
	return TargetOfComponent(Component) != INDEX_NONE;
}

int32 UBRTargetSubsystem::TargetOfComponent(const UPrimitiveComponent* Component) const
{
	if (!Component)
	{
		return INDEX_NONE;
	}
	for (int32 I = 0; I < Targets.Num(); ++I)
	{
		const UStaticMeshComponent* P = Targets[I].Plate.Get();
		if (!P)
		{
			continue;
		}
		if (P == Component)
		{
			return I;
		}
		// COVERAGE (wave 3): the destruction pipeline converts a damaged plate into a dynamic-mesh copy on the plate's actor
		if (Component->IsA<UDynamicMeshComponent>() && P->GetOwner() && Component->GetOwner() == P->GetOwner())
		{
			return I;
		}
	}
	return INDEX_NONE;
}

int32 UBRTargetSubsystem::FindTarget(const UPrimitiveComponent* Component, const FVector& PointCm)
{
	BindTargets();
	if (const int32 I = TargetOfComponent(Component); I != INDEX_NONE)
	{
		return I;
	}
	// Fallback (plate without its own collision, or a hit on the face's edge geometry): analytic face test
	for (int32 I = 0; I < Targets.Num(); ++I)
	{
		const FTarget& T = Targets[I];
		FVector R, U, F;
		T.Frame(R, U, F);
		const FVector D = PointCm - T.CenterCm;
		if (FMath::Abs(FVector::DotProduct(D, F)) < 6.0 && FMath::Abs(FVector::DotProduct(D, R)) <= T.W * 50.0 &&
		    FMath::Abs(FVector::DotProduct(D, U)) <= T.H * 50.0 && Component && Component->GetOwner() &&
		    Cast<AStaticMeshActor>(Component->GetOwner()) && Cast<UStaticMeshComponent>(Component) &&
		    Cast<UStaticMeshComponent>(Component)->GetStaticMesh() &&
		    Cast<UStaticMeshComponent>(Component)->GetStaticMesh()->GetPathName().Contains(TEXT("/proc_Targets/")))
		{
			return I;
		}
	}
	return INDEX_NONE;
}

FBRTargetHit UBRTargetSubsystem::RegisterHit(int32 Index, const FVector& PointCm, const FVector& Dir, float EnergyJ, float DiameterM)
{
	FBRTargetHit Out;
	if (!Targets.IsValidIndex(Index))
	{
		return Out;
	}
	FTarget& T = Targets[Index];
	FVector R, U, F;
	T.Frame(R, U, F);
	// face coordinates in the plate's current (swinging) frame
	const FQuat Q = FrameRotation(R, U, F, T.Swing.X, T.Swing.Z);
	const FVector Rest = T.bSteel ? T.PivotCm + Q.UnrotateVector(PointCm - T.PivotCm) : PointCm;
	const FVector D = Rest - T.CenterCm;
	Out.TargetIndex = Index;
	Out.Id = T.Id;
	Out.Label = T.Label();
	Out.bSteel = T.bSteel;
	Out.U = FVector::DotProduct(D, R) / 100.0f;
	Out.V = FVector::DotProduct(D, U) / 100.0f;
	Out.DistanceM = T.DistanceM();
	T.Hits++;

	UStaticMeshComponent* Plate = T.Plate.Get();
	UMaterialInterface* DecalMat = LoadObject<UMaterialInterface>(nullptr, GDecalPath);
	float MarkR = 0.0f;
	FLinearColor MarkColor;
	float Core = 0.35f;
	if (T.bSteel)
	{
		// angular impulse from the transferred momentum: a bullet the plate stops splashes back (bullet m·v x1.6 for the
		// spatter rebound); one that perforates (the penetration model, e.g. .50 BMG through 3/8" AR500) only leaves
		// m (v_in - v_out) in the plate (COVERAGE wave 3)
		const float SpeedMs = Dir.Size() > 100.0 ? static_cast<float>(Dir.Size() / 100.0) : 0.0f;
		const float Mb = SpeedMs > 1.0f ? 2.0f * FMath::Max(0.0f, EnergyJ) / (SpeedMs * SpeedMs) : 21000.0f * FMath::Pow(DiameterM, 3.0f);
		float P = 1.6f * FMath::Sqrt(2.0f * Mb * FMath::Max(0.0f, EnergyJ));
		if (SpeedMs > 1.0f)
		{
			FBRDestHit H;
			H.PointCm = PointCm;
			H.Dir = Dir.GetSafeNormal();
			H.Normal = F;
			H.SpeedMs = SpeedMs;
			H.MassKg = Mb;
			H.DiameterM = DiameterM;
			H.EnergyJ = EnergyJ;
			H.MaterialId = FName(TEXT("steel_ar500"));
			const FBRPenetration Pen = BRMeshOps::Penetrate(EBRDestMat::SteelPlate, H, T.ThickCm);
			if (Pen.bPerforates && Pen.ExitSpeedMs > 25.0f)
			{
				P = Mb * FMath::Max(0.0f, SpeedMs - Pen.ExitSpeedMs);
			}
		}
		const float Dz = FVector::DotProduct(Dir.GetSafeNormal(), F);    // < 0: the bullet travels away from the shooter
		const float Ry = -T.Lp + Out.V;
		T.Swing.Y += (Ry * P * Dz) / T.Ix;
		T.Swing.W += (-Out.U * P * Dz) / T.Iy;
		const float MaxW = FMath::Sqrt(2.0f * T.Kx * (1.0f - FMath::Cos(1.3f)) / T.Ix);
		T.Swing.Y = FMath::Clamp(T.Swing.Y, -MaxW, MaxW);
		MarkR = 0.012f + DiameterM * 3.2f + FMath::Sqrt(FMath::Max(0.0f, EnergyJ)) * 0.0006f;
		MarkColor = FLinearColor(0.42f, 0.42f, 0.40f);   // lead splash on the painted face
		Core = 0.25f;
	}
	else
	{
		MarkR = FMath::Max(DiameterM, 0.002f) * 0.5f * 2.2f;
		MarkColor = FLinearColor(0.01f, 0.01f, 0.01f);
		Core = 0.55f;
	}
	if (DecalMat && Plate)
	{
		const FRotator Rot = FRotationMatrix::MakeFromX(-F).Rotator();
		UDecalComponent* Dc = UGameplayStatics::SpawnDecalAttached(DecalMat, FVector(4.0f, MarkR * 100.0f, MarkR * 100.0f), Plate, NAME_None,
		                                                           PointCm, Rot, EAttachLocation::KeepWorldPosition, 0.0f);
		if (Dc)
		{
			UMaterialInstanceDynamic* Mid = Dc->CreateDynamicMaterialInstance();
			if (Mid)
			{
				Mid->SetVectorParameterValue(TEXT("Color"), MarkColor);
				Mid->SetScalarParameterValue(TEXT("Seed"), FMath::FRand());
				Mid->SetScalarParameterValue(TEXT("Core"), Core);
				Mid->SetScalarParameterValue(TEXT("Opacity"), 0.95f);
			}
			Dc->SetFadeScreenSize(0.0f);
			Marks.Add(Dc);
			while (Marks.Num() > GMaxMarks)
			{
				if (UDecalComponent* Old = Marks[0].Get())
				{
					Old->DestroyComponent();
				}
				Marks.RemoveAt(0);
			}
		}
	}
	return Out;
}

void UBRTargetSubsystem::AddMark(USceneComponent* Attach, const FVector& PointCm, const FVector& FaceNormal, float DiameterM, bool bSteel)
{
	UMaterialInterface* DecalMat = LoadObject<UMaterialInterface>(nullptr, GDecalPath);
	if (!DecalMat || !Attach)
	{
		return;
	}
	const float MarkR = bSteel ? 0.012f + DiameterM * 3.2f : FMath::Max(DiameterM, 0.002f) * 0.5f * 2.2f;
	const FRotator Rot = FRotationMatrix::MakeFromX(-FaceNormal).Rotator();
	UDecalComponent* Dc = UGameplayStatics::SpawnDecalAttached(DecalMat, FVector(4.0f, MarkR * 100.0f, MarkR * 100.0f), Attach, NAME_None, PointCm, Rot,
	                                                           EAttachLocation::KeepWorldPosition, 0.0f);
	if (!Dc)
	{
		return;
	}
	if (UMaterialInstanceDynamic* Mid = Dc->CreateDynamicMaterialInstance())
	{
		Mid->SetVectorParameterValue(TEXT("Color"), bSteel ? FLinearColor(0.42f, 0.42f, 0.40f) : FLinearColor(0.01f, 0.01f, 0.01f));
		Mid->SetScalarParameterValue(TEXT("Seed"), FMath::FRand());
		Mid->SetScalarParameterValue(TEXT("Core"), bSteel ? 0.25f : 0.55f);
		Mid->SetScalarParameterValue(TEXT("Opacity"), 0.95f);
	}
	Dc->SetFadeScreenSize(0.0f);
	Marks.Add(Dc);
	while (Marks.Num() > GMaxMarks)
	{
		if (UDecalComponent* Old = Marks[0].Get())
		{
			Old->DestroyComponent();
		}
		Marks.RemoveAt(0);
	}
}

void UBRTargetSubsystem::ResetTargets()
{
	for (TWeakObjectPtr<UDecalComponent>& M : Marks)
	{
		if (UDecalComponent* D = M.Get())
		{
			D->DestroyComponent();
		}
	}
	Marks.Reset();
	for (FTarget& T : Targets)
	{
		T.Swing = FVector4(0, 0, 0, 0);
		T.Hits = 0;
		ApplySwing(T);
	}
}

void UBRTargetSubsystem::ApplySwing(FTarget& T)
{
	UStaticMeshComponent* Plate = T.Plate.Get();
	if (!Plate || !T.bSteel)
	{
		return;
	}
	FVector R, U, F;
	T.Frame(R, U, F);
	const FQuat Q = FrameRotation(R, U, F, T.Swing.X, T.Swing.Z);
	const FVector Loc = T.PivotCm + Q.RotateVector(T.PlateRest.GetLocation() - T.PivotCm);
	Plate->SetWorldLocationAndRotation(Loc, Q * T.PlateRest.GetRotation());
	MoveReplacements(T, Plate->GetComponentTransform());
}

void UBRTargetSubsystem::MoveReplacements(const FTarget& T, const FTransform& PlateXf) const
{
	// COVERAGE (wave 3): a plate converted by the destruction pipeline is a dynamic-mesh copy (scale baked into its
	// vertices, frame = the plate's location + rotation) on the plate's actor: it swings with the hidden original
	const UStaticMeshComponent* Plate = T.Plate.Get();
	AActor* Owner = Plate ? Plate->GetOwner() : nullptr;
	if (!Owner)
	{
		return;
	}
	TInlineComponentArray<UDynamicMeshComponent*> Dyn(Owner);
	for (UDynamicMeshComponent* C : Dyn)
	{
		if (C && C->IsRegistered() && !C->IsSimulatingPhysics())
		{
			C->SetWorldLocationAndRotation(PlateXf.GetLocation(), PlateXf.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
}

void UBRTargetSubsystem::Tick(float DeltaTime)
{
	if (DeltaTime <= 0.0f)
	{
		return;
	}
	for (FTarget& T : Targets)
	{
		if (!T.bSteel || !T.Plate.IsValid())
		{
			continue;
		}
		FVector4& S = T.Swing;
		if (FMath::IsNearlyZero(S.X) && FMath::IsNearlyZero(S.Y) && FMath::IsNearlyZero(S.Z) && FMath::IsNearlyZero(S.W))
		{
			continue;
		}
		const int32 NSub = FMath::Clamp(FMath::CeilToInt(DeltaTime / 0.004f), 1, 20);
		const float H = DeltaTime / NSub;
		for (int32 I = 0; I < NSub; ++I)
		{
			const float Aa = (-T.Kx * FMath::Sin(S.X)) / T.Ix - 2.0f * 0.045f * T.Wx * S.Y;
			S.Y += Aa * H;
			S.X += S.Y * H;
			const float Ay = (-T.Ky * FMath::Sin(S.Z)) / T.Iy - 2.0f * 0.08f * T.Wy * S.W;
			S.W += Ay * H;
			S.Z += S.W * H;
			if (FMath::Abs(S.X) > 1.35f)
			{
				S.X = FMath::Sign(S.X) * 1.35f;
				S.Y *= -0.3f;
			}
		}
		if (FMath::Abs(S.X) < 1e-5f && FMath::Abs(S.Y) < 1e-5f && FMath::Abs(S.Z) < 1e-5f && FMath::Abs(S.W) < 1e-5f)
		{
			S = FVector4(0, 0, 0, 0);
		}
		ApplySwing(T);
	}
}

FString UBRTargetSubsystem::DescribeTargets()
{
	BindTargets();
	FString Out;
	for (const FTarget& T : Targets)
	{
		const UStaticMeshComponent* P = T.Plate.Get();
		Out += FString::Printf(TEXT("%s | %s | plate=%s mesh=%s pivot=%s Wx=%.2f rad/s\n"), *T.Id, *T.Label(),
		                       P && P->GetOwner() ? *P->GetOwner()->GetName() : TEXT("NONE"),
		                       P && P->GetStaticMesh() ? *P->GetStaticMesh()->GetName() : TEXT("-"), *T.PivotCm.ToString(), T.Wx);
	}
	return Out;
}
