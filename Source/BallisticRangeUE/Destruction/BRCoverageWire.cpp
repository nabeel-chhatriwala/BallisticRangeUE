// COVERAGE: chain-link wire. The fence fabric is an alpha card (bullets pass by default). A bullet crossing it meets a wire
// with the probability given by the fabric's solidity at that incidence: for a square-ish mesh of wire-centre spacing p and
// wire diameter w the open fraction is ((p - w) / p)^2, i.e. solidity 1 - ((p - w) / p)^2. ASTM A392 / F668 chain-link:
// 2" mesh (50.8 mm between wires) in 9 ga (3.76 mm) wire -> p = 54.6 mm -> solidity 13.3 %; 11 ga (3.05 mm) -> 11.0 %
// (the 10-15 % the CLFMI wind-load guide uses for 2" fabric). Obliquity shortens the projected spacing along the tilt:
// open = (p - w) / p * (p cos(theta) - w) / (p cos(theta)).
// A struck wire is sheared (galvanised wire ~550 MPa tensile, ASTM A392 -> ~330 MPa shear; shear work ~ tau x A x w / 2,
// ~7 J for 9 ga) plus bending / bullet jacket damage: coverage.json wire.lossJ (20 J); the bullet is yawed / deflected a
// little (intermediate-target deflection of a few degrees for thin wires, Sellier & Kneubuehl "Wound Ballistics" 2016 ch. 5),
// more for slow, light bullets. The cut leaves a gap in the fabric (real geometry, BRCoverageCards.cpp); cuts that cluster
// unravel the knuckles around them into a hole.
#include "Destruction/BRCoverageImpl.h"

#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDamageSurface.h"
#include "Destruction/BRDestructionFx.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRFxSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCovWire, Log, All);

namespace BRCoverage
{
struct FWireState
{
	TArray<FVector> CutsLocal;     // component frame
	TArray<FVector> HolesLocal;    // unravelled holes already shown
};
}

namespace
{
double CovWNum(const TCHAR* Key, double Def)
{
	return BRCoverage::Num(*FString::Printf(TEXT("wire.%s"), Key), Def);
}

UMaterialInterface* CovFaceMaterial(const FHitResult& Hit)
{
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!C)
	{
		return nullptr;
	}
	UMaterialInterface* M = nullptr;
	if (Hit.FaceIndex >= 0)
	{
		int32 Sec = 0;
		M = C->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Sec);
	}
	if (!M && C->GetNumMaterials() == 1)
	{
		M = C->GetMaterial(0);
	}
	return M;
}

/** Fraction of the fabric a bullet axis meets (solidity at this incidence). */
double WireSolidity(double CosInc, double BulletDiaCm)
{
	const double Open = CovWNum(TEXT("meshCm"), 5.08);          // 2" between wires
	const double W = CovWNum(TEXT("wireCm"), 0.376);             // 9 ga
	const double Weff = W + CovWNum(TEXT("bulletWidthFactor"), 0.0) * BulletDiaCm;
	const double P = Open + W;
	const double Pc = P * FMath::Max(0.05, CosInc);
	const double OpenFrac = FMath::Max(0.0, (P - Weff) / P) * FMath::Max(0.0, (Pc - Weff) / Pc);
	return FMath::Clamp(1.0 - OpenFrac, 0.0, 1.0);
}
}

bool UBRCoverageSubsystem::IsWireHit(const FHitResult& Hit) const
{
	if (!BRCoverage::Bool(TEXT("wire.enabled"), true))
	{
		return false;
	}
	const UMaterialInterface* M = CovFaceMaterial(Hit);
	if (!M)
	{
		return false;
	}
	// the fabric is an alpha-tested card; the opaque posts / rails of the same kit share the keyword ("..chainlink_fence_posts")
	if (M->GetBlendMode() == BLEND_Opaque && BRCoverage::Bool(TEXT("wire.requireMasked"), true))
	{
		return false;
	}
	const FString N = M->GetName().ToLower();
	TArray<FString> Keys = {TEXT("chainlinkwire"), TEXT("chainlink"), TEXT("chain_link")};
	if (const TSharedPtr<FJsonObject> W = BRData::Obj(BRCoverage::Cfg(), TEXT("wire")))
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (W->TryGetArrayField(TEXT("materialKeywords"), A) && A)
		{
			Keys.Reset();
			for (const TSharedPtr<FJsonValue>& V : *A)
			{
				Keys.Add(V->AsString().ToLower());
			}
		}
	}
	for (const FString& K : Keys)
	{
		if (N.Contains(K))
		{
			return true;
		}
	}
	return false;
}

bool UBRCoverageSubsystem::InterceptPassThrough(const FHitResult& Hit, const FVector& Dir, float BulletDiameterM, int32 BulletN) const
{
	++WireChecks;
	WireFaces += IsWireHit(Hit) ? 1 : 0;
#if BRCOV_WIP
	if (!IsWireHit(Hit) || IsInCardHole(Hit.GetComponent(), FVector(Hit.ImpactPoint)))
#else
	if (!IsWireHit(Hit))
#endif
	{
		return false;   // not wire, or the wire there is already cut away
	}
	const double CosInc = FMath::Abs(FVector::DotProduct(Dir.GetSafeNormal(), FVector(Hit.ImpactNormal).GetSafeNormal()));
	const double Sol = WireSolidity(CosInc, BulletDiameterM * 100.0);
	// deterministic per bullet and crossing point (replays / benches reproduce)
	const FVector P = FVector(Hit.ImpactPoint);
	const uint64 Cell = (static_cast<uint64>(FMath::FloorToInt64(P.X * 2.0)) * 73856093ull) ^ (static_cast<uint64>(FMath::FloorToInt64(P.Y * 2.0)) * 19349663ull) ^
	                    (static_cast<uint64>(FMath::FloorToInt64(P.Z * 2.0)) * 83492791ull);
	const double Roll = BRCoverage::Hash01(static_cast<uint64>(BulletN) * 2654435761ull, Cell);
	WireIntercepts += Roll < Sol ? 1 : 0;
	return Roll < Sol;
}

bool UBRCoverageSubsystem::HandleWireHit(const FHitResult& Hit, const FBRDestHit& BIn, float DistM, bool bReplay, FBRHitResponse& Out)
{
	UPrimitiveComponent* C = Hit.GetComponent();
	UWorld* World = GetWorld();
	if (!C || !World)
	{
		return false;
	}
	const double H0 = FPlatformTime::Seconds();
	++WireHits;
	const FVector Dir = BIn.Dir.GetSafeNormal();
	const FVector P = FVector(Hit.ImpactPoint);
	const FVector N = FVector(Hit.ImpactNormal).GetSafeNormal();
	// energy taken by shearing the wire + its bending / the jacket (the fence fabric absorbs the rest)
	const double LossJ = FMath::Min(static_cast<double>(BIn.EnergyJ) * 0.5, CovWNum(TEXT("lossJ"), 20.0));
	const double E1 = FMath::Max(0.0, BIn.EnergyJ - LossJ);
	const float V1 = BIn.MassKg > 0.f ? static_cast<float>(FMath::Sqrt(2.0 * E1 / BIn.MassKg)) : BIn.SpeedMs;
	// deflection / yaw: a few degrees, more for light, slow bullets (energy scaling vs a 1 kJ reference)
	const double Sigma = FMath::DegreesToRadians(CovWNum(TEXT("deflectDeg"), 1.5) * FMath::Clamp(FMath::Sqrt(1000.0 / FMath::Max(50.0, static_cast<double>(BIn.EnergyJ))), 0.5, 3.0));
	const FVector Side = FVector::CrossProduct(Dir, FVector::UpVector).GetSafeNormal();
	const FVector Up = FVector::CrossProduct(Side, Dir).GetSafeNormal();
	const int32 Seed = WireHits * 31 + 7;
	const double Ga = (BRCoverage::Hash01(Seed, 3) + BRCoverage::Hash01(Seed, 4) + BRCoverage::Hash01(Seed, 5) - 1.5) * 2.0;
	const double Gb = (BRCoverage::Hash01(Seed, 6) + BRCoverage::Hash01(Seed, 7) + BRCoverage::Hash01(Seed, 8) - 1.5) * 2.0;
	const FVector D1 = (Dir + Side * FMath::Tan(Ga * Sigma) + Up * FMath::Tan(Gb * Sigma)).GetSafeNormal();
	Out.bHandled = true;
	Out.bPerforated = V1 > 25.f;
	Out.ExitPointCm = P + Dir * 0.6;
	Out.ExitDir = D1;
	Out.ExitSpeedMs = V1;
	if (bReplay)
	{
		return true;
	}
	// sparks + steel tick (data material: a wire of galvanised steel)
	const FName WireMat(*BRCoverage::Str(TEXT("wire.material"), TEXT("chainlink_wire")));
	const FBRMaterialDef& Def = BRData::ResolveMaterial(WireMat, EBRDestMat::SheetMetal);
	FBRDestHit B = BIn;
	B.MaterialId = Def.Id;
	B.PointCm = P;
	B.Normal = N;
	FBRPenetration Pen;
	Pen.bPerforates = true;
	Pen.DepositedJ = static_cast<float>(LossJ);
	Pen.ExitSpeedMs = V1;
	Pen.EntryRadiusCm = static_cast<float>(CovWNum(TEXT("markRadiusCm"), 0.4));
	Pen.ExitRadiusCm = Pen.EntryRadiusCm;
	Pen.DepthCm = static_cast<float>(CovWNum(TEXT("wireCm"), 0.376));
	BRDestFx::Impact(World, Def.Archetype, B, Pen, false, DistM);
	// the cut: a gap in the fabric (real geometry on the fence's damageable copy); cuts close to earlier ones tear into
	// them (the fabric unravels to the next knuckles) and a closed loop drops the patch out
	TSharedPtr<BRCoverage::FWireState>& St = Wires.FindOrAdd(FObjectKey(C));
	if (!St.IsValid())
	{
		St = MakeShared<BRCoverage::FWireState>();
	}
	St->CutsLocal.Add(C->GetComponentTransform().InverseTransformPosition(P));
	++WireCuts;
#if BRCOV_WIP
	if (UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(C))
	{
		if (BRCoverage::FCard* Cd = CardFor(Smc, 1, WireMat))
		{
			CardHole(*Cd, Hit, B, Pen, static_cast<float>(0.5 * CovWNum(TEXT("cutGapCm"), 2.0)), static_cast<float>(CovWNum(TEXT("sheetCm"), 0.3)),
			         static_cast<float>(CovWNum(TEXT("unravelLinkCm"), 6.0)), WireCuts * 29 + 3);
		}
	}
#else
	BRDamageSurface::AddPerforation(C, P, Dir, static_cast<float>(0.5 * CovWNum(TEXT("cutGapCm"), 2.0)));
#endif
	const double Ms = (FPlatformTime::Seconds() - H0) * 1000.0;
	HitMs.Add(static_cast<float>(Ms));
	UE_LOG(LogBRCovWire, Log, TEXT("BRCOV wire hit %s: %.0f -> %.0f m/s (%.0f J taken), deflected %.2f deg, cuts %d | %.2f ms"), C->GetOwner() ? *C->GetOwner()->GetName() : *C->GetName(),
	       BIn.SpeedMs, V1, LossJ, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Dir, D1), -1.0, 1.0))), St->CutsLocal.Num(), Ms);
	return true;
}
