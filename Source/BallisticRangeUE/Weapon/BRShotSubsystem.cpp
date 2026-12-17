#include "Weapon/BRShotSubsystem.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"   // W12 STUTTER

#include "BallisticsSubsystem.h"
#include "BRAmmo.h"
#include "Components/DecalComponent.h"
#include "CollisionQueryParams.h"
#include "DrawDebugHelpers.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "TimerManager.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRImpactPuff.h"
#include "Weapon/BRRangeTargets.h"
#include "Weapon/BRWeaponTypes.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Boom/BRBoomSubsystem.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Components/DynamicMeshComponent.h"
#include "Destruction/BRCoverage.h"   // COVERAGE hooks T1 / T2 (wave 3)
#include "Water/BRWaterSubsystem.h"
#include "TerrainDig/BRTerrainDigSubsystem.h"
#include "Human/BRBloodSubsystem.h"
#include "Human/BRHumanTarget.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"   // W13 CORE

// W13 CORE (LEAD 2026-12-06 item 6): a spawned mission target (the campaign's course / spotter targets carry the actor tag
// "BRTargetLabel=<label>") that stopped or was perforated by the bullet is a HIT on the shot card, not "MISS - stopped by Cube".
static TAutoConsoleVariable<int32> CVarBRShotTaggedTargets(TEXT("br.shot.TaggedTargets"), 1,
	TEXT("W13 CORE: 1 = actors tagged BRTargetLabel=<label> count as target hits on the shot card; 0 = MISS as before."));

static bool BRShotTargetLabel(const AActor* A, FString& Out)
{
	if (!A)
	{
		return false;
	}
	for (const FName& T : A->Tags)
	{
		const FString S = T.ToString();
		if (S.StartsWith(TEXT("BRTargetLabel=")))
		{
			Out = S.Mid(14);
			return true;
		}
	}
	return false;
}
#include "HAL/IConsoleManager.h"
#include "UnrealClient.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRShot, Log, All);

namespace
{
	// LEAD wave 8: shot card wording for a bullet that hits a person ("right thigh", "chest", "head")
	FString BRHumanPart(FName Bone)
	{
		FString B = Bone.ToString().ToLower();
		FString Side;
		if (B.EndsWith(TEXT("_l")))
		{
			Side = TEXT("left ");
			B.LeftChopInline(2);
		}
		else if (B.EndsWith(TEXT("_r")))
		{
			Side = TEXT("right ");
			B.LeftChopInline(2);
		}
		static const TPair<const TCHAR*, const TCHAR*> Map[] = {
			{TEXT("head"), TEXT("head")}, {TEXT("neck"), TEXT("neck")}, {TEXT("spine_01"), TEXT("abdomen")}, {TEXT("spine_02"), TEXT("abdomen")},
			{TEXT("spine"), TEXT("chest")}, {TEXT("pelvis"), TEXT("pelvis")}, {TEXT("clavicle"), TEXT("shoulder")}, {TEXT("upperarm"), TEXT("upper arm")},
			{TEXT("lowerarm"), TEXT("forearm")}, {TEXT("hand"), TEXT("hand")}, {TEXT("thigh"), TEXT("thigh")}, {TEXT("calf"), TEXT("lower leg")},
			{TEXT("foot"), TEXT("foot")}, {TEXT("ball"), TEXT("foot")}};
		for (const TPair<const TCHAR*, const TCHAR*>& M : Map)
		{
			if (B.StartsWith(M.Key))
			{
				return Side + M.Value;
			}
		}
		return Bone.IsNone() ? FString(TEXT("body")) : Side + B;
	}
	bool BRIsHuman(const AActor* A)
	{
		return A && A->IsA<ABRHumanTarget>();
	}
}

FString FBRShotCard::ToString() const
{
	return FString::Printf(TEXT("#%d %s | %s | range %.1f m  TOF %.3f s  drop(bore) %.1f cm  LOS %+.2f / %+.2f mrad (up/right)  MV %.0f -> %.0f m/s (M%.2f)  %.0f J  sound +%.2f s  sim %.1f ms  ammo %s"),
	                       N, *Gun, *Result, RangeM, TofS, DropBoreM * 100.0f, VertMrad, HorizMrad, MvMs, ImpactVelMs, Mach, EnergyJ, SoundDelayS, SimMs, *AmmoId.ToString());
}

UBRShotSubsystem::UBRShotSubsystem()
{
	// game.gd env defaults (station pressure, the guns were zeroed in REF_ATM)
	Env.TemperatureC = 18.0;
	Env.PressureHpa = 995.5;
	Env.bPressureIsSeaLevel = false;
	Env.AltitudeM = 150.0;
	Env.HumidityPct = 55.0;
	Env.bUseLatitude = true;
	Env.LatitudeDeg = 45.0;
	Env.BearingDeg = 0.0;
}

UBallisticsSubsystem* UBRShotSubsystem::Ballistics() const
{
	if (const UWorld* W = GetWorld())
	{
		if (UGameInstance* GI = W->GetGameInstance())
		{
			if (UBallisticsSubsystem* B = GI->GetSubsystem<UBallisticsSubsystem>())
			{
				return B;
			}
		}
	}
	// editor worlds (tests) have no game instance: the subsystem's functions are reentrant and stateless
	return GetMutableDefault<UBallisticsSubsystem>();
}

FVector UBRShotSubsystem::MeanWind() const
{
	return Env.bWind ? UBallisticsSubsystem::MakeWindFromDirection(WindSpeedMs, WindFromDeg) : FVector::ZeroVector;
}

FVector UBRShotSubsystem::WindAt(const FVector& PosCm, double SimTimeS) const
{
	return BRWeapon::GustWind(MeanWind(), Env.bWind ? Gust : 0.0f, PosCm, SimTimeS);
}

double UBRShotSubsystem::ZeroAngle(FName GunId)
{
	if (const double* Z = ZeroCache.Find(GunId))
	{
		return *Z;
	}
	FBallisticEnvironment Ref;   // game.gd REF_ATM: 15 °C, 1013.25 hPa, 50 %, no wind / Coriolis / spin / jump
	Ref.TemperatureC = 15.0;
	Ref.PressureHpa = 1013.25;
	Ref.HumidityPct = 50.0;
	Ref.bUseLatitude = Env.bUseLatitude;
	Ref.LatitudeDeg = Env.LatitudeDeg;
	Ref.bWind = false;
	Ref.bCoriolis = false;
	Ref.bSpinDrift = false;
	Ref.bAeroJump = false;
	double Elev = 0.0;
	if (!Ballistics()->SolveGunZeroAngle(GunId, Ref, Elev))
	{
		Elev = 0.0;
	}
	ZeroCache.Add(GunId, Elev);
	UE_LOG(LogBRShot, Log, TEXT("zero %s: %.3f mrad"), *GunId.ToString(), Elev * 1000.0);
	return Elev;
}

double UBRShotSubsystem::ZeroAngle(FName GunId, FName AmmoId, double ZeroRangeM, double SightHeightM)
{
	const FString Key = FString::Printf(TEXT("%s|%s|%.1f|%.4f"), *GunId.ToString(), *AmmoId.ToString(), ZeroRangeM, SightHeightM);
	if (const double* Z = ZeroCache2.Find(Key))
	{
		return *Z;
	}
	FBallisticGunInfo Gi;
	FBallisticProjectile Proj;
	if (!UBallisticsSubsystem::FindGun(GunId, Gi) || !BRAmmo::MakeProjectile(GunId, AmmoId, 15.0, Proj))
	{
		return ZeroAngle(GunId);
	}
	FBallisticEnvironment Ref;   // game.gd REF_ATM: 15 C, 1013.25 hPa, 50 %, no wind / Coriolis / spin / jump
	Ref.TemperatureC = 15.0;
	Ref.PressureHpa = 1013.25;
	Ref.HumidityPct = 50.0;
	Ref.bUseLatitude = Env.bUseLatitude;
	Ref.LatitudeDeg = Env.LatitudeDeg;
	Ref.bWind = false;
	Ref.bCoriolis = false;
	Ref.bSpinDrift = false;
	Ref.bAeroJump = false;
	const double Elev = Ballistics()->SolveProjectileZeroAngle(Proj, Ref, ZeroRangeM > 0.0 ? ZeroRangeM : Gi.ZeroRangeM, SightHeightM >= 0.0 ? SightHeightM : Gi.SightHeightM);
	ZeroCache2.Add(Key, Elev);
	UE_LOG(LogBRShot, Log, TEXT("zero %s ammo %s at %.0f m sight %.1f cm: %.3f mrad (MV %.1f)"), *GunId.ToString(), *AmmoId.ToString(),
	       ZeroRangeM > 0.0 ? ZeroRangeM : Gi.ZeroRangeM, (SightHeightM >= 0.0 ? SightHeightM : Gi.SightHeightM) * 100.0, Elev * 1000.0, Proj.MuzzleVelocityMs);
	return Elev;
}

void UBRShotSubsystem::CollectIgnored()
{
	// Destruction round: vegetation is no longer ignored -- trunks / branches stop bullets, leaves / grass are skipped
	// per hit (UBRDestructionSubsystem::IsPassThrough). Kept as the hook for actors that must never stop bullets.
	Ignored.Reset();
	bIgnoredCollected = true;
}

bool UBRShotSubsystem::Simulate(const FBRShotRequest& Request, FBullet& Out)
{
	FBallisticProjectile Proj;
	if (!BRAmmo::MakeProjectile(Request.GunId, Request.AmmoId, Env.TemperatureC, Proj))
	{
		UE_LOG(LogBRShot, Error, TEXT("unknown gun %s"), *Request.GunId.ToString());
		return false;
	}
	Proj.MuzzleVelocityMs += Request.MvOffsetMs;
	FBallisticShotLimits Limits;
	Limits.MaxTimeS = 9.0;
	Limits.MaxDistanceM = 2700.0;
	Limits.bHasGround = true;
	Limits.GroundZCm = -5000.0;   // game.gd ground_y = -50 m: the world geometry stops the bullet first
	FBallisticEnvironment E = Env;
	E.WindCmS = MeanWind();
	const FVector Mean = E.WindCmS;
	const float G = Env.bWind ? Gust : 0.0f;
	const double T0 = SimTime;
	const double Start = FPlatformTime::Seconds();
	Out.Traj = Ballistics()->SimulateProjectileShotInWindField(Proj, Request.MuzzleCm, Request.Dir, E, Limits,
		[Mean, G, T0](const FVector& P, double Ts) { return BRWeapon::GustWind(Mean, G, P, T0 + Ts); });
	Out.SimMs = static_cast<float>((FPlatformTime::Seconds() - Start) * 1000.0);
	UE_LOG(LogBRShot, Log, TEXT("sim %s: muzzle %s dir %s mv %.1f -> %d samples, end %d at %.3f s, T0 %.2f, wind %s gust %.2f"),
	       *Request.GunId.ToString(), *Request.MuzzleCm.ToString(), *Request.Dir.ToString(), Proj.MuzzleVelocityMs, Out.Traj.PositionsCm.Num(),
	       static_cast<int32>(Out.Traj.EndReason), Out.Traj.ImpactTimeS, T0, *Mean.ToString(), G);
	Out.Req = Request;
	Out.Mv = static_cast<float>(Proj.MuzzleVelocityMs);
	Out.FireTime = T0;
	Out.Idx = 0;
	Out.T = 0.0;
	Out.N = ++ShotCount;
	return Out.Traj.PositionsCm.Num() >= 2;
}

int32 UBRShotSubsystem::Fire(const FBRShotRequest& Request)
{
	if (!bIgnoredCollected)
	{
		CollectIgnored();
	}
	FBullet B;
	if (!Simulate(Request, B))
	{
		return 0;
	}
	PlayCracks(B);
	Bullets.Add(MoveTemp(B));
	OnShotFired.Broadcast(Request);   // LEAD wave 6 gameplay contract
	return ShotCount;
}

FBRShotCard UBRShotSubsystem::FireImmediate(const FBRShotRequest& Request)
{
	CollectIgnored();
	FBullet B;
	if (!Simulate(Request, B))
	{
		return FBRShotCard();
	}
	B.T = 1e9;
	Step(B, true);
	return LastCard;
}

int32 UBRShotSubsystem::GetBulletsInFlight() const
{
	int32 N = 0;
	for (const FBullet& B : Bullets)
	{
		N += B.bDone ? 0 : 1;
	}
	return N;
}

FBRDestHit UBRShotSubsystem::BulletAt(const FBullet& B, int32 I, const FVector& P) const
{
	FBRDestHit H;
	const FBallisticShotResult& Tr = B.Traj;
	I = FMath::Clamp(I, 0, FMath::Max(0, Tr.VelocitiesCmS.Num() - 1));
	const FVector V = Tr.VelocitiesCmS.IsValidIndex(I) ? Tr.VelocitiesCmS[I] : B.Req.Dir * 100.0;
	FBallisticGunInfo GunInfo;
	FBallisticCaliberInfo Cal;
	UBallisticsSubsystem::FindGun(B.Req.GunId, GunInfo);
	UBallisticsSubsystem::FindCaliber(GunInfo.CaliberId, Cal);
	H.PointCm = P;
	H.Dir = V.GetSafeNormal();
	H.SpeedMs = static_cast<float>(V.Size() / 100.0);
	H.MassKg = static_cast<float>(Cal.MassKg);
	H.DiameterM = static_cast<float>(Cal.DiameterM);
	double AmmoMass = 0.0, AmmoDia = 0.0;
	if (BRAmmo::BulletDims(B.Req.GunId, B.Req.AmmoId, AmmoMass, AmmoDia))   // W6: the loaded cartridge's bullet
	{
		H.MassKg = static_cast<float>(AmmoMass);
		H.DiameterM = static_cast<float>(AmmoDia);
	}
	H.AmmoId = B.Req.AmmoId.IsNone() ? BRAmmo::DefaultFor(B.Req.GunId) : B.Req.AmmoId;
	H.EnergyJ = 0.5f * H.MassKg * H.SpeedMs * H.SpeedMs;
	return H;
}

bool UBRShotSubsystem::TraceSolid(UWorld* World, FVector From, const FVector& To, const FCollisionQueryParams& Params, const FBullet& B, FHitResult& Out) const
{
	const FVector D = (To - From).GetSafeNormal();
	const FVector A0 = From;
	auto Along = [&A0, &D](const FVector& X) { return FVector::DotProduct(X - A0, D); };
	// PIPE (wave 2): destroyed objects are cut on worker threads and their collision is cooked asynchronously, so a body
	// can be stale for a few frames and a hole can still be in flight. The destruction subsystem answers with the
	// object's CURRENT geometry (query snapshot minus pending holes): a stale surface is looked past, a fresh hole passes
	// the bullet, an object converted this frame (no body yet) still stops it.
	UBRDestructionSubsystem* Dest = World->GetSubsystem<UBRDestructionSubsystem>();
	FCollisionQueryParams P = Params;
	FHitResult Unc, Cand;
	const bool bUnc = Dest && Dest->TraceUncooked(A0, To, Unc);
	// COVERAGE hook T1 (wave 3): converted trees / felled pieces on their real bark, clutter >= 1 cm without physics bodies
	UBRCoverageSubsystem* Cov = UBRCoverageSubsystem::Get(World);
	FHitResult CovH;
	const bool bCov = Cov && Cov->TraceSegment(A0, To, CovH);
	bool bCand = false;
	for (int32 K = 0; K < 32; ++K)
	{
		const bool bHit = World->LineTraceSingleByChannel(Out, From, To, ECC_Visibility, P);
		double TBest = bHit ? Along(FVector(Out.ImpactPoint)) : TNumericLimits<double>::Max();
		const FHitResult* Pick = bHit ? &Out : nullptr;
		if (bUnc && Along(FVector(Unc.ImpactPoint)) < TBest && Along(FVector(Unc.ImpactPoint)) >= Along(From) - 0.5)
		{
			TBest = Along(FVector(Unc.ImpactPoint));
			Pick = &Unc;
		}
		if (bCov && Along(FVector(CovH.ImpactPoint)) < TBest && Along(FVector(CovH.ImpactPoint)) >= Along(From) - 0.5)
		{
			TBest = Along(FVector(CovH.ImpactPoint));
			Pick = &CovH;
		}
		if (bCand && Along(FVector(Cand.ImpactPoint)) < TBest)
		{
			TBest = Along(FVector(Cand.ImpactPoint));
			Pick = &Cand;
		}
		if (!Pick)
		{
			return false;
		}
		if (Pick != &Out)
		{
			Out = *Pick;   // already resolved on the object's real geometry
			return true;
		}
		bool bSkip = UBRDestructionSubsystem::IsPassThrough(Out);
		if (bSkip && Cov && Cov->InterceptPassThrough(Out, D, BulletAt(B, B.Idx, FVector(Out.ImpactPoint)).DiameterM, B.N))
		{
			bSkip = false;   // COVERAGE hook T2: the bullet strikes a wire of the chain-link fabric (probability = its solidity)
		}
		if (!bSkip && Cov && Cov->OwnsComponent(Out.GetComponent()))
		{
			P.AddIgnoredComponent(Out.GetComponent());   // COVERAGE hook T1: that geometry is traced by TraceSegment
			continue;
		}
		if (!bSkip && Out.GetActor() && Out.GetActor()->ActorHasTag(TEXT("BRLake")))
		{
			bSkip = true;   // the water surface is handled by UBRWaterSubsystem::TestBulletSegment
		}
		if (!bSkip && B.LastComp.IsValid() && Out.GetComponent() == B.LastComp.Get() && FVector::DistSquared(FVector(Out.ImpactPoint), B.LastExit) < 1.0)
		{
			bSkip = true;   // grazing the exit face we just left
		}
		if (!bSkip && Dest && Dest->IsTracked(Out))
		{
			UPrimitiveComponent* C = Out.GetComponent();
			if (Dest->IsOwnComponent(C))
			{
				FHitResult Q;
				if (Dest->QueryBulletHit(Out, From, To, Q))
				{
					if (Along(FVector(Q.ImpactPoint)) <= Along(FVector(Out.ImpactPoint)) + 1.0)
					{
						Out = Q;   // the body agrees with the geometry (or the geometry is in front of it)
						return true;
					}
					if (!bCand || Along(FVector(Q.ImpactPoint)) < Along(FVector(Cand.ImpactPoint)))
					{
						Cand = Q;   // real geometry further along: unless something else comes first
						bCand = true;
					}
				}
				P.AddIgnoredComponent(C);   // stale surface (hole / gone): trace on past it
				continue;
			}
			FVector Resume;
			if (Dest->PassesPendingCarve(Out, D, Resume))
			{
				// a fresh hole whose cut is still on a worker: the bullet passes through it
				From = Along(Resume) > Along(FVector(Out.ImpactPoint)) ? Resume : FVector(Out.ImpactPoint) + D * 0.5;
				if (FVector::DotProduct(To - From, D) <= 0.0)
				{
					break;
				}
				continue;
			}
		}
		if (!bSkip)
		{
			return true;
		}
		From = FVector(Out.ImpactPoint) + D * 0.5;
		if (FVector::DotProduct(To - From, D) <= 0.0)
		{
			if (bCand)
			{
				Out = Cand;
				return true;
			}
			return false;
		}
	}
	if (bCand)
	{
		Out = Cand;
		return true;
	}
	return false;
}

bool UBRShotSubsystem::Step(FBullet& B, bool bImmediate)
{
	UWorld* World = GetWorld();
	const TArray<double>& Ts = B.Traj.TimesS;
	const TArray<FVector>& Ps = B.Traj.PositionsCm;
	const int32 N = Ps.Num();
	if (!World || N < 2)
	{
		B.bDone = true;
		return true;
	}
	FCollisionQueryParams Params(SCENE_QUERY_STAT(BRBullet), true);
	Params.bReturnPhysicalMaterial = false;
	Params.bReturnFaceIndex = true;   // material of the struck face: leaves pass, destruction classification
	if (AActor* S = B.Req.Shooter.Get())
	{
		Params.AddIgnoredActor(S);
	}
	for (const TWeakObjectPtr<AActor>& A : Ignored)
	{
		if (AActor* Act = A.Get())
		{
			Params.AddIgnoredActor(Act);
		}
	}
	UBRWaterSubsystem* Water = bImmediate ? nullptr : World->GetSubsystem<UBRWaterSubsystem>();
	while (B.Idx < N - 1 && B.TOff + Ts[B.Idx + 1] <= B.T)
	{
		const FVector A = Ps[B.Idx];
		const FVector C = Ps[B.Idx + 1];
		FHitResult Hit;
		const bool bHit = TraceSolid(World, A, C, Params, B, Hit);
		if (Water)
		{
			const FVector To = bHit ? FVector(Hit.ImpactPoint) : C;
			const FBRWaterResponse Wr = Water->TestBulletSegment(A, To, BulletAt(B, B.Idx, A));
			if (Wr.bHitWater)
			{
				const double Seg = FMath::Max(1e-6, FVector::Dist(A, C));
				const double K = FMath::Clamp(FVector::Dist(A, Wr.PointCm) / Seg, 0.0, 1.0);
				const double TofLocal = FMath::Lerp(Ts[B.Idx], Ts[B.Idx + 1], K);
				const float SpeedIn = BulletAt(B, B.Idx, A).SpeedMs;
				if (Wr.bRicochet)
				{
					B.Through.Add(TEXT("water skip"));
					if (Continue(B, Wr.PointCm, Wr.NewDir, Wr.NewSpeedMs, SpeedIn, TofLocal, nullptr))
					{
						return Step(B, bImmediate);
					}
				}
				B.bWater = true;
				Finish(B, nullptr, bImmediate, true, &Wr.PointCm);
				return true;
			}
		}
		B.Idx++;
		if (bHit)
		{
			B.Idx = FMath::Max(0, B.Idx - 1);   // velocity / time of the segment start
			if (bImmediate)
			{
				Finish(B, &Hit, true);
				return true;
			}
			if (HandleImpact(B, Hit))
			{
				return Step(B, bImmediate);   // continues on the new trajectory (arrays above are stale now)
			}
			return true;
		}
	}
	if (B.Idx >= N - 1)
	{
		Finish(B, nullptr, bImmediate);
		return true;
	}
	return false;
}

bool UBRShotSubsystem::Continue(FBullet& B, const FVector& From, const FVector& Dir, float SpeedMs, float SpeedInMs, double TofLocal, UPrimitiveComponent* Comp)
{
	if (B.Continues >= 8 || SpeedMs < 40.0f || Dir.IsNearlyZero())
	{
		return false;
	}
	FBallisticProjectile Proj;
	if (!BRAmmo::MakeProjectile(B.Req.GunId, B.Req.AmmoId, Env.TemperatureC, Proj))
	{
		return false;
	}
	Proj.MuzzleVelocityMs = SpeedMs;
	// a bullet that lost much of its speed in the barrier is yawing / deformed: much more drag
	const float Ratio = SpeedInMs > 1.0f ? FMath::Clamp(SpeedMs / SpeedInMs, 0.0f, 1.0f) : 1.0f;
	Proj.BC *= FMath::Clamp(0.35f + 0.65f * Ratio * Ratio, 0.3f, 1.0f);
	FBallisticShotLimits Limits;
	Limits.MaxTimeS = FMath::Max(0.05, 9.0 - (B.TOff + TofLocal));
	Limits.MaxDistanceM = 2700.0;
	Limits.bHasGround = true;
	Limits.GroundZCm = -5000.0;
	FBallisticEnvironment E = Env;
	E.WindCmS = MeanWind();
	E.bAeroJump = false;   // no muzzle exit here
	const FVector Mean = E.WindCmS;
	const float G = Env.bWind ? Gust : 0.0f;
	const double T0 = B.FireTime + B.TOff + TofLocal;
	FBallisticShotResult Tr = Ballistics()->SimulateProjectileShotInWindField(Proj, From, Dir.GetSafeNormal(), E, Limits,
		[Mean, G, T0](const FVector& P, double Ts) { return BRWeapon::GustWind(Mean, G, P, T0 + Ts); });
	if (Tr.PositionsCm.Num() < 2)
	{
		return false;
	}
	B.TOff += TofLocal;
	B.Traj = MoveTemp(Tr);
	B.Idx = 0;
	B.Continues++;
	B.LastComp = Comp;
	B.LastExit = From;
	UE_LOG(LogBRShot, Log, TEXT("bullet #%d continues (%d) from %s dir %s at %.0f m/s (in %.0f m/s, BC x%.2f) TOF %.4f s"), B.N, B.Continues, *From.ToString(),
	       *Dir.ToString(), SpeedMs, SpeedInMs, FMath::Clamp(0.35f + 0.65f * Ratio * Ratio, 0.3f, 1.0f), B.TOff);
	return true;
}

void UBRShotSubsystem::RegisterTarget(FBullet& B, int32 TIdx, const FHitResult& Hit, const FVector& End, const FVector& Vel, float Energy, float DiameterM, float SoundDelay,
                                      float DistShooter)
{
	UWorld* World = GetWorld();
	UBRTargetSubsystem* Targets = World ? World->GetSubsystem<UBRTargetSubsystem>() : nullptr;
	if (!Targets)
	{
		return;
	}
	const FBRTargetHit TH = Targets->RegisterHit(TIdx, End, Vel, Energy, DiameterM);
	const UBRTargetSubsystem::FTarget& T = Targets->GetTargets()[TIdx];
	const float Uc = TH.U * 100.0f;
	const float Vc = TH.V * 100.0f;
	if (!B.bTargetHit)
	{
		B.bTargetHit = true;
		B.TargetId = T.Id;   // LEAD wave 6
		B.TargetU = Uc;
		B.TargetV = Vc;
		B.TargetResult = FString::Printf(TEXT("%sHIT %s (%.1f cm %s, %.1f cm %s)"), T.bSteel ? TEXT("DING! ") : TEXT(""), *T.Label(), FMath::Abs(Uc),
		                                 Uc >= 0 ? TEXT("R") : TEXT("L"), FMath::Abs(Vc), Vc >= 0 ? TEXT("up") : TEXT("down"));
	}
	const bool bSteel = T.bSteel;
	const FVector D = Vel.GetSafeNormal();
	if (UBRFxSubsystem* Fx = World->GetSubsystem<UBRFxSubsystem>())
	{
		if (bSteel)
		{
			Fx->Play3D(TEXT("steel_ring"), End, 2.2f, FMath::FRandRange(0.95f, 1.05f), FMath::Max(0.01f, SoundDelay), false);
		}
		else
		{
			Fx->Play3D(TEXT("dirt_thud"), End, 0.6f, 1.0f, FMath::Max(0.01f, SoundDelay), false);
		}
		Fx->Impact(bSteel ? EBRSurface::Steel : EBRSurface::Paper, End, Hit.ImpactNormal, D, DistShooter, Energy);
	}
	else if (!bSteel)
	{
		SpawnGroundImpact(End, Hit.ImpactNormal, DistShooter * 0.25f, D);
	}
}

bool UBRShotSubsystem::HandleImpact(FBullet& B, const FHitResult& Hit)
{
	UWorld* World = GetWorld();
	const FBallisticShotResult& Tr = B.Traj;
	const int32 NPts = Tr.PositionsCm.Num();
	const int32 I = FMath::Clamp(B.Idx, 0, NPts - 1);
	const FVector End = FVector(Hit.ImpactPoint);
	double TofLocal = Tr.TimesS[I];
	FVector Vel = Tr.VelocitiesCmS[I];
	if (I + 1 < NPts)
	{
		const double SegLen = FVector::Dist(Tr.PositionsCm[I], Tr.PositionsCm[I + 1]);
		const double K = SegLen > 1e-6 ? FMath::Clamp(FVector::Dist(Tr.PositionsCm[I], End) / SegLen, 0.0, 1.0) : 0.0;
		TofLocal = FMath::Lerp(Tr.TimesS[I], Tr.TimesS[I + 1], K);
		Vel = FMath::Lerp(Tr.VelocitiesCmS[I], Tr.VelocitiesCmS[I + 1], K);
	}
	FBRDestHit DH = BulletAt(B, I, End);
	DH.Dir = Vel.GetSafeNormal();
	DH.SpeedMs = static_cast<float>(Vel.Size() / 100.0);
	DH.EnergyJ = 0.5f * DH.MassKg * DH.SpeedMs * DH.SpeedMs;
	DH.Normal = FVector(Hit.ImpactNormal);
	const float DistShooter = FVector::Dist(End, B.Req.EyeCm) / 100.0f;
	const float Sos = Tr.SpeedOfSoundMs > 1.0 ? static_cast<float>(Tr.SpeedOfSoundMs) : 343.0f;
	const float SoundDelay = DistShooter / Sos;
	UBRDestructionSubsystem* Dest = World->GetSubsystem<UBRDestructionSubsystem>();
	auto Describe = [&](const FBRHitResponse& R) -> FString
	{
		const UPrimitiveComponent* C = Hit.GetComponent();
		const FString Name = Dest ? Dest->DescribeComponent(C) : (C ? C->GetName() : TEXT("?"));
		const float Thick = FMath::Max(0.0f, static_cast<float>(FVector::Dist(R.ExitPointCm, End)) - 0.15f);
		const FName Own = Dest ? Dest->PieceMaterial(C) : NAME_None;   // CORE: our pieces / replacements know their material
		const FName MatId = Own.IsNone() ? UBRDestructionSubsystem::HitMaterial(Hit).Id : Own;
		return FString::Printf(TEXT("%s (%s %.1f cm, %.0f->%.0f m/s)"), *Name, *MatId.ToString(), Thick, DH.SpeedMs, R.ExitSpeedMs);
	};

	// 0) CORE (wave 3): a piece of a broken object (ours, or a body another system registered as a fragment) is a
	//    destructible object of its own, whatever behaviours / tags its host actor has: straight to the destruction
	const bool bFragment = Dest && Dest->IsFragment(Hit.GetComponent());
	// 1) the hit actor's behaviours (melons, explosives, data-defined objects ... : UBRSpawnSubsystem)
	if (UBRSpawnSubsystem* Spawn = bFragment ? nullptr : World->GetSubsystem<UBRSpawnSubsystem>())
	{
		const FBRHitResponse R = Spawn->DispatchBulletHit(Hit, DH, DistShooter);
		if (R.bHandled)
		{
			const bool bHuman = BRIsHuman(Hit.GetActor());
			if (bHuman && DistShooter < 36.f)
			{
				// A grazing hit should sound lighter than a stopped round. The
				// projectile has already flown here, only sound travel remains.
				const float ExitJ = R.bPerforated ? 0.5f * DH.MassKg * FMath::Square(R.ExitSpeedMs) : 0.f;
				const float Weight = FMath::Sqrt(FMath::Clamp((DH.EnergyJ - ExitJ) / 950.f, 0.f, 1.f));
				if (UBRFxSubsystem* Fx = World->GetSubsystem<UBRFxSubsystem>())
				{
					Fx->Play3D(TEXT("body_impact"), End, 0.28f + Weight * 0.58f,
					           FMath::FRandRange(1.06f, 1.17f) - Weight * 0.27f, SoundDelay, true);
				}
			}
			if (bHuman && B.HumanHit.IsEmpty())
			{
				B.HumanHit = BRHumanPart(Hit.BoneName);
				B.HumanHitM = static_cast<float>(FVector::Dist(FVector(Hit.ImpactPoint), B.Req.MuzzleCm)) / 100.0f;
			}
			if (R.bPerforated)
			{
				B.ThroughActors.AddUnique(Hit.GetActor());
				B.Through.Add(bHuman ? FString::Printf(TEXT("person, %s (%.0f->%.0f m/s)"), *BRHumanPart(Hit.BoneName), DH.SpeedMs, R.ExitSpeedMs)
				                     : FString::Printf(TEXT("%s (%.0f->%.0f m/s)"), Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("target"), DH.SpeedMs, R.ExitSpeedMs));
				if (Continue(B, R.ExitPointCm, R.ExitDir, R.ExitSpeedMs, DH.SpeedMs, TofLocal, Hit.GetComponent()))
				{
					return true;
				}
			}
			Finish(B, &Hit, false, true);
			return false;
		}
	}
	// 2) range targets: swing / marks / scoring as before; the plate itself is never mesh-edited
	UBRTargetSubsystem* Targets = World->GetSubsystem<UBRTargetSubsystem>();
	const int32 TIdx = Targets && !bFragment ? Targets->FindTarget(Hit.GetComponent(), End) : INDEX_NONE;
	if (TIdx != INDEX_NONE)
	{
		RegisterTarget(B, TIdx, Hit, End, Vel, DH.EnergyJ, DH.DiameterM, SoundDelay, DistShooter);
		if (Dest)
		{
			Dest->SetCurrentShot(B.N);
			const FBRHitResponse R = Dest->ApplyBulletHit(Hit, DH, DistShooter);
			Dest->SetCurrentShot(0);
			if (R.bPerforated)
			{
				B.ThroughActors.AddUnique(Hit.GetActor());
				B.Through.Add(Describe(R));
				if (Continue(B, R.ExitPointCm, R.ExitDir, R.ExitSpeedMs, DH.SpeedMs, TofLocal, Hit.GetComponent()))
				{
					return true;
				}
			}
		}
		Finish(B, &Hit, false, true);
		return false;
	}
	// 3) everything else
	if (Dest)
	{
		Dest->SetCurrentShot(B.N);
		const FBRHitResponse R = Dest->ApplyBulletHit(Hit, DH, DistShooter);
		Dest->SetCurrentShot(0);
		if (R.bPerforated)
		{
			if (!R.bHandled)
			{
				if (UBRFxSubsystem* Fx = World->GetSubsystem<UBRFxSubsystem>())
				{
					Fx->Impact(UBRFxSubsystem::ClassifyHit(Hit), End, Hit.ImpactNormal, DH.Dir, DistShooter, DH.EnergyJ);
				}
			}
			B.ThroughActors.AddUnique(Hit.GetActor());
			B.Through.Add(Describe(R));
			if (Continue(B, R.ExitPointCm, R.ExitDir, R.ExitSpeedMs, DH.SpeedMs, TofLocal, Hit.GetComponent()))
			{
				return true;
			}
		}
		Finish(B, &Hit, false, R.bHandled);
		return false;
	}
	Finish(B, &Hit, false);
	return false;
}

void UBRShotSubsystem::Finish(FBullet& B, const FHitResult* Hit, bool bImmediate, bool bFxDone, const FVector* EndOverride)
{
	B.bDone = true;
	const FBallisticShotResult& Tr = B.Traj;
	const int32 NPts = Tr.PositionsCm.Num();
	const FVector End = EndOverride ? *EndOverride : (Hit ? FVector(Hit->ImpactPoint) : (NPts > 0 ? Tr.PositionsCm.Last() : FVector::ZeroVector));
	B.EndPos = End;
	const int32 I = FMath::Clamp(B.Idx, 0, NPts - 1);
	// time / velocity at the impact: interpolate inside the 1 ms segment
	double Tof = Tr.TimesS[I];
	FVector Vel = Tr.VelocitiesCmS[I];
	double MachV = Tr.Mach.IsValidIndex(I) ? Tr.Mach[I] : 0.0;
	if ((Hit || EndOverride) && I + 1 < NPts)
	{
		const double SegLen = FVector::Dist(Tr.PositionsCm[I], Tr.PositionsCm[I + 1]);
		const double K = SegLen > 1e-6 ? FMath::Clamp(FVector::Dist(Tr.PositionsCm[I], End) / SegLen, 0.0, 1.0) : 0.0;
		Tof = FMath::Lerp(Tr.TimesS[I], Tr.TimesS[I + 1], K);
		Vel = FMath::Lerp(Tr.VelocitiesCmS[I], Tr.VelocitiesCmS[I + 1], K);
	}
	Tof += B.TOff;
	const float Speed = static_cast<float>(Vel.Size() / 100.0);
	FBallisticGunInfo GunInfo;
	FBallisticCaliberInfo Cal;
	UBallisticsSubsystem::FindGun(B.Req.GunId, GunInfo);
	UBallisticsSubsystem::FindCaliber(GunInfo.CaliberId, Cal);
	double BulletMassKg = Cal.MassKg, BulletDiaM = Cal.DiameterM;
	BRAmmo::BulletDims(B.Req.GunId, B.Req.AmmoId, BulletMassKg, BulletDiaM);   // W6: the loaded cartridge
	const float Energy = 0.5f * static_cast<float>(BulletMassKg) * Speed * Speed;

	const FVector Rel = End - B.Req.EyeCm;
	const float HorizMrad = FMath::Atan2(FVector::DotProduct(Rel, B.Req.AimR), FVector::DotProduct(Rel, B.Req.AimF)) * 1000.0f;
	const float VertMrad = FMath::Atan2(FVector::DotProduct(Rel, B.Req.AimU), FVector::DotProduct(Rel, B.Req.AimF)) * 1000.0f;
	const FVector Ro = End - B.Req.MuzzleCm;
	const FVector D = B.Req.Dir.GetSafeNormal();
	const FVector Perp = Ro - D * FVector::DotProduct(Ro, D);
	const FVector UpPerp = (FVector::UpVector - D * D.Z).GetSafeNormal();
	const float DropBore = -FVector::DotProduct(Perp, UpPerp) / 100.0f;
	const float DistShooter = FVector::Dist(End, B.Req.EyeCm) / 100.0f;
	const float Sos = Tr.SpeedOfSoundMs > 1.0 ? static_cast<float>(Tr.SpeedOfSoundMs) : 343.0f;
	const float SoundDelay = DistShooter / Sos;   // stepped in real time: the flight time has already elapsed here

	FBRShotCard Card;
	Card.N = B.N;
	Card.Gun = B.Req.GunName;
	Card.ImpactCm = End;
	Card.RangeM = FVector::Dist(End, B.Req.MuzzleCm) / 100.0f;
	Card.TofS = static_cast<float>(Tof);
	Card.MvMs = B.Mv;
	Card.ImpactVelMs = Speed;
	Card.Mach = static_cast<float>(MachV);
	Card.EnergyJ = Energy;
	Card.DropBoreM = DropBore;
	Card.VertMrad = VertMrad;
	Card.HorizMrad = HorizMrad;
	Card.SoundDelayS = SoundDelay;
	Card.SimMs = B.SimMs;
	Card.StabilitySg = static_cast<float>(Tr.StabilitySg);
	Card.AmmoId = B.Req.AmmoId.IsNone() ? BRAmmo::DefaultFor(B.Req.GunId) : B.Req.AmmoId;

	UWorld* World = GetWorld();
	UBRTargetSubsystem* Targets = World ? World->GetSubsystem<UBRTargetSubsystem>() : nullptr;
	if (B.bTargetHit)
	{
		// registered on the way (real-time hit; maybe perforated a paper target before stopping here)
		Card.bHitTarget = true;
		Card.HitUCm = B.TargetU;
		Card.HitVCm = B.TargetV;
		Card.Result = B.TargetResult;
	}
	else
	{
		const int32 TIdx = (Hit && Targets && !bFxDone) ? Targets->FindTarget(Hit->GetComponent(), End) : INDEX_NONE;
		if (TIdx != INDEX_NONE)
		{
			if (bImmediate)
			{
				const UBRTargetSubsystem::FTarget& T = Targets->GetTargets()[TIdx];
				FVector R, U, F;
				T.Frame(R, U, F);
				const float Uc = FVector::DotProduct(End - T.CenterCm, R);
				const float Vc = FVector::DotProduct(End - T.CenterCm, U);
				Card.bHitTarget = true;
				Card.HitUCm = Uc;
				Card.HitVCm = Vc;
				Card.Result = FString::Printf(TEXT("%sHIT %s (%.1f cm %s, %.1f cm %s)"), T.bSteel ? TEXT("DING! ") : TEXT(""), *T.Label(), FMath::Abs(Uc),
				                              Uc >= 0 ? TEXT("R") : TEXT("L"), FMath::Abs(Vc), Vc >= 0 ? TEXT("up") : TEXT("down"));
			}
			else
			{
				RegisterTarget(B, TIdx, *Hit, End, Vel, Energy, static_cast<float>(BulletDiaM), SoundDelay, DistShooter);
				Card.bHitTarget = true;
				Card.HitUCm = B.TargetU;
				Card.HitVCm = B.TargetV;
				Card.Result = B.TargetResult;
			}
		}
		else
		{
			const FVector Normal = Hit ? FVector(Hit->ImpactNormal) : FVector::UpVector;
			// nearest target for the miss description (game.gd _nearest_target_to / _describe_miss)
			FString Near;
			if (Targets)
			{
				Targets->BindTargets();
				float Best = TNumericLimits<float>::Max();
				const UBRTargetSubsystem::FTarget* BestT = nullptr;
				for (const UBRTargetSubsystem::FTarget& T : Targets->GetTargets())
				{
					const float Dd = FVector::Dist(T.CenterCm, End) / 100.0f;
					if (Dd < Best)
					{
						Best = Dd;
						BestT = &T;
					}
				}
				if (BestT && Best < FMath::Max(15.0f, BestT->DistanceM() * 0.05f))
				{
					FVector R, U, F;
					BestT->Frame(R, U, F);
					const float Dx = FVector::DotProduct(End - BestT->CenterCm, R);
					const float Dz = FVector::DotProduct(End - BestT->CenterCm, U);
					Near = FString::Printf(TEXT(" (%.0f cm %s, %.0f cm %s of %s)"), FMath::Abs(Dx), Dx >= 0 ? TEXT("right") : TEXT("left"),
					                       FMath::Abs(Dz), Dz >= 0 ? TEXT("high") : TEXT("low"), *BestT->Label());
				}
			}
			const float Downrange = (End.X - B.Req.MuzzleCm.X) / 100.0f;
			// W13 CORE: a tagged mission target hit on the way (perforated paper) or where the bullet stopped (steel)
			FString TagLbl;
			const AActor* Tagged = nullptr;
			bool bTaggedStop = false;
			if (CVarBRShotTaggedTargets.GetValueOnGameThread() != 0 && B.HumanHit.IsEmpty())
			{
				for (const TWeakObjectPtr<AActor>& Ta : B.ThroughActors)
				{
					if (BRShotTargetLabel(Ta.Get(), TagLbl)) { Tagged = Ta.Get(); break; }
				}
				if (!Tagged && Hit && BRShotTargetLabel(Hit->GetActor(), TagLbl))
				{
					Tagged = Hit->GetActor();
					bTaggedStop = true;
				}
			}
			if (Tagged)
			{
				FVector C, Ext;
				Tagged->GetActorBounds(true, C, Ext);
				FVector Fw = C - B.Req.MuzzleCm;
				Fw.Z = 0.0;
				Fw = Fw.GetSafeNormal();
				const FVector Rt = FVector::CrossProduct(FVector::UpVector, Fw).GetSafeNormal();
				FVector P = End;
				if (!bTaggedStop)
				{
					// perforated: where the bore line crosses the target's plane, less the drop over that flight time
					const double Sd = FMath::Max(1.0, FVector::DotProduct(C - B.Req.MuzzleCm, Fw) / FMath::Max(0.05, FVector::DotProduct(B.Req.Dir, Fw)));
					P = B.Req.MuzzleCm + B.Req.Dir * Sd;
					P.Z -= 0.5 * 980.665 * FMath::Square(Sd / FMath::Max(5000.0, static_cast<double>(Card.MvMs) * 100.0));
				}
				const float Uc = static_cast<float>(FVector::DotProduct(P - C, Rt));
				const float Vc = static_cast<float>(P.Z - C.Z);
				const FBRMaterialDef* Md = UBRSpawnSubsystem::MaterialOf(Tagged);
				const FString MatId = Md ? Md->Id.ToString() : FString();
				const bool bSteel = MatId.Contains(TEXT("steel")) || MatId.Contains(TEXT("ar500"));
				Card.bHitTarget = true;
				Card.HitUCm = Uc;
				Card.HitVCm = Vc;
				Card.Result = FString::Printf(TEXT("%sHIT %s (%.1f cm %s, %.1f cm %s)"), bSteel ? TEXT("DING! ") : TEXT(""), *TagLbl, FMath::Abs(Uc), Uc >= 0 ? TEXT("R") : TEXT("L"),
				                              FMath::Abs(Vc), Vc >= 0 ? TEXT("up") : TEXT("down"));
			}
			else if (!B.HumanHit.IsEmpty())
			{
				// LEAD wave 8: a person is not a range target, but hitting one is not a miss
				Card.Result = FString::Printf(TEXT("HIT - person, %s at %d m"), *B.HumanHit, FMath::RoundToInt(B.HumanHitM));
			}
			else if (B.bWater)
			{
				Card.Result = FString::Printf(TEXT("MISS - into the lake at %d m%s"), FMath::RoundToInt(Downrange), *Near);
			}
			else
			{
				Card.Result = Hit ? FString::Printf(TEXT("MISS - impact at %d m%s"), FMath::RoundToInt(Downrange), *Near)
				                  : FString::Printf(TEXT("MISS - no impact within %.0f s / %.0f m"), Tof, Card.RangeM);
			}
			if (Hit && !bImmediate && !bFxDone && World)
			{
				if (UBRFxSubsystem* Fx = World->GetSubsystem<UBRFxSubsystem>())
				{
					const EBRSurface Sf = UBRFxSubsystem::ClassifyHit(*Hit);
					Fx->Impact(Sf, End, Normal, D, DistShooter, Energy);
					Fx->Play3D(Sf == EBRSurface::Steel ? TEXT("steel_ring") : TEXT("dirt_thud"), End, Sf == EBRSurface::Steel ? 0.8f : 1.2f,
					           FMath::FRandRange(0.95f, 1.05f), FMath::Max(0.01f, SoundDelay), false);
					UE_LOG(LogBRShot, Log, TEXT("impact surface %d on %s"), static_cast<int32>(Sf), Hit->GetActor() ? *Hit->GetActor()->GetName() : TEXT("-"));
				}
				else
				{
					SpawnGroundImpact(End, Normal, DistShooter, D);
				}
			}
		}
	}
	if (B.Through.Num() > 0)
	{
		Card.Result += FString::Printf(TEXT(" | through %d object%s: %s"), B.Through.Num(), B.Through.Num() > 1 ? TEXT("s") : TEXT(""), *FString::Join(B.Through, TEXT(", ")));
	}
	if (Hit && !B.bWater && !bImmediate)
	{
		const UBRDestructionSubsystem* Dest = World ? World->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		const FName Own = Dest ? Dest->PieceMaterial(Hit->GetComponent()) : NAME_None;
		Card.Result += FString::Printf(TEXT(" | stopped by %s (%s)"), Dest ? *Dest->DescribeComponent(Hit->GetComponent()) : TEXT("?"),
		                               *(Own.IsNone() ? UBRDestructionSubsystem::HitMaterial(*Hit).Id : Own).ToString());
	}
	LastCard = Card;
	UE_LOG(LogBRShot, Log, TEXT("%s"), *Card.ToString());
	if (OnShotFinished.IsBound())   // LEAD wave 6 gameplay contract
	{
		FBRShotOutcome O;
		O.Card = Card;
		O.GunId = B.Req.GunId;
		O.ImpactWorldTimeS = World ? World->GetTimeSeconds() : 0.0;
		O.FireWorldTimeS = O.ImpactWorldTimeS - (bImmediate ? 0.0 : static_cast<double>(Card.TofS));
		if (Hit && !B.bWater)
		{
			O.HitActor = Hit->GetActor();
			O.HitComponent = Hit->GetComponent();
			O.HitBone = Hit->BoneName;
		}
		O.RangeTargetId = B.bTargetHit ? B.TargetId : FString();
		O.Through = B.ThroughActors;
		O.AmmoId = Card.AmmoId;
		OnShotFinished.Broadcast(O);
	}
	if (bDrawTrajectory && World && !bImmediate)
	{
		const int32 Last = FMath::Min(I + 1, NPts - 1);
		for (int32 K = 0; K < Last; K += 4)
		{
			const int32 K2 = FMath::Min(K + 4, Last);
			DrawDebugLine(World, Tr.PositionsCm[K], K2 == Last ? End : Tr.PositionsCm[K2], FColor(255, 170, 40), false, 8.0f, 0, 1.5f);
		}
	}
}

void UBRShotSubsystem::SpawnGroundImpact(const FVector& PointCm, const FVector& Normal, float DistM, const FVector& Dir)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const FLinearColor Soil(0.46f, 0.39f, 0.30f);   // display-referred (M_BR_FX_Dust divides by the exposure)
	// decal (bullet mark / soil splash)
	if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal"), nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		const float R = 4.0f + 0.01f * DistM;
		UDecalComponent* Dc = UGameplayStatics::SpawnDecalAtLocation(World, M, FVector(6.0f, R, R), PointCm,
		                                                              FRotationMatrix::MakeFromX(-Normal).Rotator(), 90.0f);
		if (Dc)
		{
			if (UMaterialInstanceDynamic* Mid = Dc->CreateDynamicMaterialInstance())
			{
				Mid->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.035f, 0.028f, 0.02f));
				Mid->SetScalarParameterValue(TEXT("Seed"), FMath::FRand());
				Mid->SetScalarParameterValue(TEXT("Core"), 0.18f);
				Mid->SetScalarParameterValue(TEXT("Opacity"), 0.9f);
			}
			Dc->SetFadeScreenSize(0.0f);
			GroundMarks.Add(Dc);
			while (GroundMarks.Num() > 256)
			{
				if (UDecalComponent* Old = GroundMarks[0].Get())
				{
					Old->DestroyComponent();
				}
				GroundMarks.RemoveAt(0);
			}
		}
	}
	// dust puff, bigger far away so it reads through the scope (game.gd impact_dust scales with distance too)
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const FVector Up = (Normal - Dir * 0.3f).GetSafeNormal();
	if (ABRImpactPuff* Puff = World->SpawnActor<ABRImpactPuff>(PointCm + Up * 6.0f, FRotator::ZeroRotator, P))
	{
		const float Size = 35.0f * (1.0f + DistM / 120.0f);
		const FVector W = WindAt(PointCm, SimTime);
		Puff->Init(Size, W * 0.8f, Soil, 1.4f + FMath::Min(1.2f, DistM / 400.0f));
	}
}

void UBRShotSubsystem::ClearMarks()
{
	if (UWorld* W = GetWorld())
	{
		if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
		{
			Fx->ClearAll();
		}
	}
	for (TWeakObjectPtr<UDecalComponent>& M : GroundMarks)
	{
		if (UDecalComponent* D = M.Get())
		{
			D->DestroyComponent();
		}
	}
	GroundMarks.Reset();
	if (UWorld* World = GetWorld())
	{
		if (UBRTargetSubsystem* T = World->GetSubsystem<UBRTargetSubsystem>())
		{
			T->ResetTargets();
		}
	}
}

// W11 FLOAT: key H respawned (and snapped to the ground) the spawned objects BEFORE the melon pieces / stand stubs and the
// craters were removed: a respawned static target / stand / human snapped onto a melon piece that vanished a moment later
// (left hanging) or into a crater that was filled (left sunk). The respawn now comes after those resets.
static TAutoConsoleVariable<int32> CVarBRResetSpawnLast(TEXT("br.ResetSpawnLast"), 1, TEXT("W11 FLOAT: 1 (default) = key H respawns spawned objects after the BOOM / terrain / blood resets; 0 = old order."));

void UBRShotSubsystem::ResetRange()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_Range);   // W12 STUTTER: scopes for Insights attribution of the key-H frame (no behaviour change)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_Marks);
		ClearMarks();
	}
	if (UWorld* W = GetWorld())
	{
		if (UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_Destruction);
			D->ResetAll();
		}
		const bool bSpawnLast = CVarBRResetSpawnLast.GetValueOnGameThread() != 0;
		if (UBRSpawnSubsystem* Sp = bSpawnLast ? nullptr : W->GetSubsystem<UBRSpawnSubsystem>())
		{
			Sp->ResetAll();   // spawned objects respawn, level behaviours OnReset
		}
		if (UBRBoomSubsystem* Bm = W->GetSubsystem<UBRBoomSubsystem>())
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_Boom);
			Bm->Reset();
		}
		if (UBRWaterSubsystem* Wa = W->GetSubsystem<UBRWaterSubsystem>())
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_Water);
			Wa->Reset();
		}
		if (UBRTerrainDigSubsystem* Td = W->GetSubsystem<UBRTerrainDigSubsystem>())
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_TerrainDig);
			Td->ResetAll();   // TERRAIN (wave 3): patches go, landscape collision / hole mask restored
		}
		if (UBRBloodSubsystem* Bl = W->GetSubsystem<UBRBloodSubsystem>())
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(BRReset_Blood);
			Bl->ClearAll();   // W4 BLOOD (LEAD applied H1): stains, pools, world blood render targets, drops in flight
		}
		if (UBRSpawnSubsystem* Sp = bSpawnLast ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr)
		{
			Sp->ResetAll();   // W11 FLOAT: last, on the restored ground (spawned objects respawn, level behaviours OnReset)
		}
	}
}

void UBRShotSubsystem::Tick(float DeltaTime)
{
	SimTime += DeltaTime;
	// -BRScript=<file>: lines "<world seconds> <console command>" (scripted offscreen tests)
	static bool bScriptLoaded = false;
	if (!bScriptLoaded && GetWorld() && GetWorld()->IsGameWorld())
	{
		bScriptLoaded = true;
		FString Path;
		// W14 CORE: the session runner (UBRCampaignTravel, survives map travel, "@map" segments) runs -BRScript; this per-world
		// runner only with -BRScriptWorld (rollback)
		if (FParse::Param(FCommandLine::Get(), TEXT("BRScriptWorld")) && FParse::Value(FCommandLine::Get(), TEXT("BRScript="), Path))
		{
			TArray<FString> Lines;
			if (FFileHelper::LoadFileToStringArray(Lines, *Path))
			{
				for (const FString& L : Lines)
				{
					FString T, C;
					if (!L.TrimStartAndEnd().StartsWith(TEXT("#")) && L.TrimStartAndEnd().Split(TEXT(" "), &T, &C))
					{
						Schedule(FCString::Atod(*T), C.TrimStartAndEnd());
					}
				}
				UE_LOG(LogBRShot, Display, TEXT("BRScript %s: %d commands"), *Path, Scheduled.Num());
			}
			else
			{
				UE_LOG(LogBRShot, Warning, TEXT("BRScript %s: cannot read"), *Path);
			}
		}
	}
	// scripted console commands (br.At)
	if (Scheduled.Num() > 0)
	{
		UWorld* W = GetWorld();
		const double T = W ? W->GetTimeSeconds() : SimTime;
		for (int32 I = 0; I < Scheduled.Num(); ++I)
		{
			if (Scheduled[I].Key <= T)
			{
				const FString Cmd = Scheduled[I].Value;
				Scheduled.RemoveAt(I--);
				UE_LOG(LogBRShot, Display, TEXT("br.At %.2f s: %s"), T, *Cmd);
				APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
				if (Pc)
				{
					Pc->ConsoleCommand(Cmd, true);
				}
				else if (GEngine)
				{
					GEngine->Exec(W, *Cmd);
				}
			}
		}
	}
	UBRFxSubsystem* Fx = GetWorld() ? GetWorld()->GetSubsystem<UBRFxSubsystem>() : nullptr;
	for (FBullet& B : Bullets)
	{
		if (!B.bDone)
		{
			B.T += DeltaTime * TimeScale;
			const FVector Prev = B.bHasPrev ? B.PrevPos : B.Req.MuzzleCm;
			Step(B, false);
			// round 3: vapour trail over this frame's stretch (to the impact on the last frame)
			const TArray<FVector>& Ps = B.Traj.PositionsCm;
			const int32 I = FMath::Clamp(B.Idx, 0, Ps.Num() - 1);
			FVector Cur = B.EndPos;
			if (!B.bDone && Ps.Num() > 1)
			{
				const int32 J = FMath::Min(I + 1, Ps.Num() - 1);
				const double T0 = B.TOff + B.Traj.TimesS[I], T1 = B.TOff + B.Traj.TimesS[J];
				const double K = T1 > T0 ? FMath::Clamp((B.T - T0) / (T1 - T0), 0.0, 1.0) : 0.0;
				Cur = FMath::Lerp(Ps[I], Ps[J], K);
			}
			const float Mach = B.Traj.Mach.IsValidIndex(I) ? static_cast<float>(B.Traj.Mach[I]) : 0.0f;
			if (Fx && B.Req.GunId != FName("p17"))
			{
				Fx->BulletTrail(Prev, Cur, Mach, B.Req.GunId == FName("m82"));
			}
			B.PrevPos = Cur;
			B.bHasPrev = true;
		}
	}
	Bullets.RemoveAll([](const FBullet& B) { return B.bDone; });
}

// ─── round 3: supersonic crack from the real fly-by ─────────────────────────────────────────────────────────────────
float UBRShotSubsystem::ShockArrival(const FBullet& B, const FVector& L, float Sos, float MinDistCm, int32& OutIndex)
{
	// The Mach cone reaches L first from the trajectory point minimising t_i + |P_i - L| / c (Fermat), among the
	// samples where the bullet is still supersonic.
	const TArray<FVector>& Ps = B.Traj.PositionsCm;
	float Best = TNumericLimits<float>::Max();
	OutIndex = INDEX_NONE;
	for (int32 I = 0; I < Ps.Num(); I += 2)
	{
		if (!B.Traj.Mach.IsValidIndex(I) || B.Traj.Mach[I] < 1.02)
		{
			break;
		}
		if (FVector::DistSquared(Ps[I], B.Req.MuzzleCm) < MinDistCm * MinDistCm)
		{
			continue;
		}
		const float T = static_cast<float>(B.Traj.TimesS[I]) + FVector::Dist(Ps[I], L) / 100.0f / Sos;
		if (T < Best)
		{
			Best = T;
			OutIndex = I;
		}
	}
	return Best;
}

void UBRShotSubsystem::PlayCracks(const FBullet& B)
{
	UWorld* World = GetWorld();
	UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr;
	const TArray<FVector>& Ps = B.Traj.PositionsCm;
	if (!Fx || Ps.Num() < 4 || B.Req.GunId == FName("p17"))
	{
		return;
	}
	const float Sos = B.Traj.SpeedOfSoundMs > 1.0 ? static_cast<float>(B.Traj.SpeedOfSoundMs) : 343.0f;
	const FVector L = B.Req.EyeCm;
	// 1) direct: only if the listener is off the line of fire (the cone's first arrival is not the muzzle region)
	int32 Id = INDEX_NONE;
	const float Td = ShockArrival(B, L, Sos, 0.0f, Id);
	if (Id != INDEX_NONE && FVector::Dist(Ps[Id], B.Req.MuzzleCm) > 2500.0f)
	{
		const float Mach = static_cast<float>(B.Traj.Mach[Id]);
		Fx->SupersonicCrack(Ps[Id], Td, 0.9f * FMath::Clamp(Mach - 1.0f, 0.3f, 1.0f));
	}
	// 2) the cone reflected by the berms / frames beside the path: mirror the listener across the reflector
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRCrack), true);
	if (AActor* S = B.Req.Shooter.Get())
	{
		Q.AddIgnoredActor(S);
	}
	const FVector D = (Ps.Last() - Ps[0]).GetSafeNormal();
	const FVector Side = FVector::CrossProduct(D, FVector::UpVector).GetSafeNormal();
	int32 Played = 0;
	for (const float AtCm : {3500.0f, 7000.0f, 12000.0f})
	{
		int32 K = INDEX_NONE;
		for (int32 I = 0; I < Ps.Num(); ++I)
		{
			if (FVector::Dist(Ps[I], B.Req.MuzzleCm) >= AtCm)
			{
				K = I;
				break;
			}
		}
		if (K == INDEX_NONE || !B.Traj.Mach.IsValidIndex(K) || B.Traj.Mach[K] < 1.05)
		{
			continue;
		}
		for (const float Sg : {1.0f, -1.0f})
		{
			FHitResult Hit;
			const FVector From = Ps[K] + FVector(0.0, 0.0, 60.0);
			if (!World->LineTraceSingleByChannel(Hit, From, From + Side * Sg * 9000.0f, ECC_Visibility, Q))
			{
				continue;
			}
			const FVector N = Hit.ImpactNormal;
			const FVector Lm = L - 2.0 * FVector::DotProduct(L - Hit.ImpactPoint, N) * N;
			int32 Ir = INDEX_NONE;
			const float Tr = ShockArrival(B, Lm, Sos, 1500.0f, Ir);
			if (Ir == INDEX_NONE)
			{
				continue;
			}
			const float Mach = static_cast<float>(B.Traj.Mach[Ir]);
			const float Gain = 0.55f * FMath::Clamp(Mach - 1.0f, 0.3f, 1.0f) * FMath::Clamp(3000.0f / FMath::Max(Hit.Distance, 300.0f), 0.3f, 1.0f);
			Fx->SupersonicCrack(Hit.ImpactPoint + N * 50.0f, Tr, Gain);
			UE_LOG(LogBRShot, Verbose, TEXT("crack via reflector %s at %.0f m: %.3f s"), Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("-"), AtCm / 100.0f, Tr);
			if (++Played >= 2)
			{
				return;
			}
		}
	}
	if (Played == 0)
	{
		// open ground both sides: the cone still reaches the shooter scattered off the ground / frames downrange -- a
		// softer crack from ~45 m, timed by the real flight time to that point + the sound's way back
		for (int32 I = 0; I < Ps.Num(); ++I)
		{
			if (FVector::Dist(Ps[I], B.Req.MuzzleCm) >= 4500.0f)
			{
				if (B.Traj.Mach.IsValidIndex(I) && B.Traj.Mach[I] > 1.05)
				{
					const float Mach = static_cast<float>(B.Traj.Mach[I]);
					Fx->SupersonicCrack(Ps[I], static_cast<float>(B.Traj.TimesS[I]) + FVector::Dist(Ps[I], L) / 100.0f / Sos, 0.4f * FMath::Clamp(Mach - 1.0f, 0.3f, 1.0f));
				}
				break;
			}
		}
	}
}

// ─── console tools for scripted tests (SUBSTRATE) ──────────────────────────────────────────────────────────────────────
namespace
{
ABRWeaponCharacter* TestPawn(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	return Pc ? Cast<ABRWeaponCharacter>(Pc->GetPawn()) : nullptr;
}

// W6 ARMORY: test ammunition override for br.Fire (and everything that goes through it: br.FireAt, br.human.Shoot, br.ShootAt ...):
// "br.Ammo 556_m193" loads it into every following br.Fire of that calibre, "br.Ammo none" returns to the gun's default.
FName GTestAmmo = NAME_None;

void BrFire(const TArray<FString>& A, UWorld* W)
{
	UBRShotSubsystem* Shots = W ? W->GetSubsystem<UBRShotSubsystem>() : nullptr;
	if (!Shots || A.Num() < 7)
	{
		UE_LOG(LogBRShot, Warning, TEXT("usage: br.Fire <gun p17|ar15|m700|m82> <fromX> <fromY> <fromZ> <toX> <toY> <toZ> (world cm)"));
		return;
	}
	const FName Gun(*A[0]);
	FBallisticGunInfo Info;
	if (!UBallisticsSubsystem::FindGun(Gun, Info))
	{
		UE_LOG(LogBRShot, Warning, TEXT("br.Fire: unknown gun %s"), *A[0]);
		return;
	}
	const FVector From(FCString::Atod(*A[1]), FCString::Atod(*A[2]), FCString::Atod(*A[3]));
	const FVector To(FCString::Atod(*A[4]), FCString::Atod(*A[5]), FCString::Atod(*A[6]));
	FBRShotRequest R;
	R.GunId = Gun;
	R.GunName = Info.ShortName.IsEmpty() ? A[0] : Info.ShortName;
	R.AmmoId = GTestAmmo;
	for (int32 K = 7; K < A.Num(); ++K)   // optional "ammo=<id>"
	{
		if (A[K].StartsWith(TEXT("ammo=")))
		{
			R.AmmoId = FName(*A[K].Mid(5));
		}
	}
	if (const FBRAmmoDef* Ad = BRAmmo::Find(R.AmmoId); Ad && Ad->CaliberId != Info.CaliberId)
	{
		UE_LOG(LogBRShot, Warning, TEXT("br.Fire: ammo %s does not fit %s, using the default load"), *R.AmmoId.ToString(), *A[0]);
		R.AmmoId = NAME_None;
	}
	R.MuzzleCm = From;
	R.Dir = (To - From).GetSafeNormal();
	R.EyeCm = From;
	R.AimF = R.Dir;
	R.AimR = FVector::CrossProduct(FVector::UpVector, R.Dir).GetSafeNormal();
	if (R.AimR.IsNearlyZero())
	{
		R.AimR = FVector::RightVector;
	}
	R.AimU = FVector::CrossProduct(R.Dir, R.AimR).GetSafeNormal();
	if (APlayerController* Pc = W->GetFirstPlayerController())
	{
		R.Shooter = Pc->GetPawn();
	}
	const int32 N = Shots->Fire(R);
	UE_LOG(LogBRShot, Display, TEXT("br.Fire %s %s -> %s: shot #%d ammo %s"), *A[0], *From.ToString(), *To.ToString(), N, *(R.AmmoId.IsNone() ? BRAmmo::DefaultFor(Gun) : R.AmmoId).ToString());
}
}

static FAutoConsoleCommandWithWorldAndArgs GBrFireCmd(TEXT("br.Fire"),
	TEXT("br.Fire <gun> <fromX> <fromY> <fromZ> <toX> <toY> <toZ>: fires a real bullet (UBRShotSubsystem::Fire) with the bore aimed at the point (world cm)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&BrFire));

static FAutoConsoleCommandWithWorldAndArgs GBrAmmoCmd(TEXT("br.Ammo"), TEXT("br.Ammo <cartridge id|none>: ammunition for the following br.Fire shots (other guns of another calibre keep their default)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld*)
	{
		GTestAmmo = A.Num() > 0 && A[0] != TEXT("none") ? FName(*A[0]) : NAME_None;
		UE_LOG(LogBRShot, Display, TEXT("br.Ammo %s"), *GTestAmmo.ToString());
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrAtCmd(TEXT("br.At"), TEXT("br.At <seconds of world time> <console command...>: runs the command later (scripted -ExecCmds tests)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRShotSubsystem* Shots = W ? W->GetSubsystem<UBRShotSubsystem>() : nullptr;
		if (!Shots || A.Num() < 2)
		{
			return;
		}
		TArray<FString> Rest(A);
		Rest.RemoveAt(0);
		Shots->Schedule(FCString::Atod(*A[0]), FString::Join(Rest, TEXT(" ")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrShotCmd(TEXT("br.Shot"), TEXT("br.Shot <png path>: screenshot of the next frame (with UI)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() >= 1)
		{
			FScreenshotRequest::RequestScreenshot(A[0], true, false);
			UE_LOG(LogBRShot, Display, TEXT("br.Shot %s"), *A[0]);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrLookCmd(TEXT("br.LookAt"), TEXT("br.LookAt <eyeX> <eyeY> <eyeZ> <tgtX> <tgtY> <tgtZ>: puts the player's eye there (flying) looking at the target."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		ABRWeaponCharacter* P = TestPawn(W);
		if (P && A.Num() >= 6)
		{
			P->TestView(FVector(FCString::Atod(*A[0]), FCString::Atod(*A[1]), FCString::Atod(*A[2])), FVector(FCString::Atod(*A[3]), FCString::Atod(*A[4]), FCString::Atod(*A[5])));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrGunCmd(TEXT("br.Gun"), TEXT("br.Gun <id>: selects the player's gun (p17 ar15 m700 m82)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		ABRWeaponCharacter* P = TestPawn(W);
		if (P && A.Num() >= 1)
		{
			P->SelectGun(FName(*A[0]));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrResetCmd(TEXT("br.Reset"), TEXT("Key H: marks, destruction, explosive / melon targets, water."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRShotSubsystem* Shots = W ? W->GetSubsystem<UBRShotSubsystem>() : nullptr)
		{
			Shots->ResetRange();
		}
	}));

static FVector GLastShootEye = FVector::ZeroVector, GLastShootTarget = FVector::ZeroVector;

// br.CloseUp [dist m = 1.2] [side m = 0]: the eye moves to <dist> from the last br.ShootAt target along the shot line
// (optionally sideways), looking at it: for screenshots of the damage.
static FAutoConsoleCommandWithWorldAndArgs GBrCloseUpCmd(TEXT("br.CloseUp"), TEXT("br.CloseUp [dist m] [side m]: eye near the last br.ShootAt target"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		const float D = (A.Num() > 0 ? FCString::Atof(*A[0]) : 1.2f) * 100.f;
		const float Side = (A.Num() > 1 ? FCString::Atof(*A[1]) : 0.f) * 100.f;
		const FVector Back = (GLastShootEye - GLastShootTarget).GetSafeNormal();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Back).GetSafeNormal();
		if (ABRWeaponCharacter* P = TestPawn(W))
		{
			P->TestView(GLastShootTarget + Back * D + Right * Side + FVector(0, 0, 10.0), GLastShootTarget);
		}
	}));

// br.FireAgain <gun> [jitter cm = 4]: fires again along the last br.ShootAt line at a point jittered around its target
// (hits on an already converted object: the steady-state cost of damage).
static FAutoConsoleCommandWithWorldAndArgs GBrFireAgainCmd(TEXT("br.FireAgain"), TEXT("br.FireAgain <gun> [jitter cm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 1 || GLastShootEye.IsZero())
		{
			return;
		}
		const float J = A.Num() > 1 ? FCString::Atof(*A[1]) : 4.f;
		const FVector T = GLastShootTarget + FVector(0.0, FMath::FRandRange(-J, J), FMath::FRandRange(-J, J));
		TArray<FString> F = {A[0], FString::SanitizeFloat(GLastShootEye.X), FString::SanitizeFloat(GLastShootEye.Y), FString::SanitizeFloat(GLastShootEye.Z - 3.0),
		                     FString::SanitizeFloat(T.X), FString::SanitizeFloat(T.Y), FString::SanitizeFloat(T.Z)};
		BrFire(F, W);
	}));

// CORE (wave 3) br.BlastPiece <tnt kg> [dx dy dz cm]: UBRDestructionSubsystem::ApplyBlast next to the biggest live piece
// (blast on pieces / promotion / crush tests; no BOOM FX).
static FAutoConsoleCommandWithWorldAndArgs GBrBlastPieceCmd(TEXT("br.BlastPiece"), TEXT("br.BlastPiece <tnt kg> [dx dy dz cm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRDestructionSubsystem* Dest = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (!Dest || A.Num() < 1)
		{
			return;
		}
		TArray<UBRDestructionSubsystem::FPieceInfo> Ps;
		Dest->GetPieces(Ps, true);
		if (Ps.Num() == 0)
		{
			UE_LOG(LogBRShot, Warning, TEXT("BRTEST blastpiece: no pieces"));
			return;
		}
		Ps.Sort([](const UBRDestructionSubsystem::FPieceInfo& L, const UBRDestructionSubsystem::FPieceInfo& R) { return L.RadiusCm > R.RadiusCm; });
		const FVector Off(A.Num() > 1 ? FCString::Atod(*A[1]) : 0.0, A.Num() > 2 ? FCString::Atod(*A[2]) : 0.0, A.Num() > 3 ? FCString::Atod(*A[3]) : 30.0);
		FVector Base = Ps[0].Centre;
		if (A.Num() > 4 && A[4] == TEXT("median"))
		{
			// CORE round 3: the middle of the pile (per-axis median of the piece centres: thrown-away pieces do not move it)
			TArray<double> X, Y, Z;
			for (const UBRDestructionSubsystem::FPieceInfo& Pi : Ps)
			{
				X.Add(Pi.Centre.X);
				Y.Add(Pi.Centre.Y);
				Z.Add(Pi.Centre.Z);
			}
			X.Sort();
			Y.Sort();
			Z.Sort();
			Base = FVector(X[X.Num() / 2], Y[Y.Num() / 2], Z[Z.Num() / 2]);
		}
		const FVector P = Base + Off;
		UE_LOG(LogBRShot, Display, TEXT("BRTEST blastpiece %.2f kg at %s (%d pieces live)"), FCString::Atof(*A[0]), *P.ToString(), Ps.Num());
		Dest->ApplyBlast(P, FCString::Atof(*A[0]));
	}));

// CORE (wave 3) br.FireAt <gun> <spawn id> [dist m = 4] [elevation deg = 15] [dz cm = 0]: fires at the spawned object
// (br.Spawn, actor tag BRSpawn=<id>) closest to the origin, from the first approach direction with a clear line.
static FAutoConsoleCommandWithWorldAndArgs GBrFireAtCmd(TEXT("br.FireAt"), TEXT("br.FireAt <gun> <spawn id> [dist m] [elev deg] [dz cm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 2)
		{
			return;
		}
		const FName Tag(*FString::Printf(TEXT("BRSpawn=%s"), *A[1]));
		const float DistCm = (A.Num() > 2 ? FCString::Atof(*A[2]) : 4.f) * 100.f;
		const float El = FMath::DegreesToRadians(A.Num() > 3 ? FCString::Atof(*A[3]) : 15.f);
		const float Dz = A.Num() > 4 ? FCString::Atof(*A[4]) : 0.f;
		AActor* Best = nullptr;
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			if (It->ActorHasTag(Tag) && !It->IsActorBeingDestroyed() && (!Best || It->GetActorLocation().SizeSquared() < Best->GetActorLocation().SizeSquared()))
			{
				Best = *It;
			}
		}
		if (!Best)
		{
			UE_LOG(LogBRShot, Warning, TEXT("BRTEST fireat %s: no spawned %s"), *A[0], *A[1]);
			return;
		}
		FVector Origin, Ext;
		Best->GetActorBounds(true, Origin, Ext);
		const FVector Ctr = Origin + FVector(0, 0, Dz);
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFireAt), true);
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(Pc->GetPawn());
		}
		for (int32 Az = 0; Az < 8; ++Az)
		{
			const float Yaw = PI + Az * (PI / 4.f);
			const FVector D(FMath::Cos(El) * FMath::Cos(Yaw), FMath::Cos(El) * FMath::Sin(Yaw), FMath::Sin(El));
			const FVector Eye = Ctr + D * DistCm;
			FHitResult H;
			if (!W->LineTraceSingleByChannel(H, Eye, Ctr - D * 50.0, ECC_Visibility, Q) || H.GetActor() != Best)
			{
				continue;
			}
			if (ABRWeaponCharacter* Pw = TestPawn(W))
			{
				Pw->TestView(Eye, Ctr);
			}
			GLastShootEye = Eye;
			GLastShootTarget = Ctr;
			UE_LOG(LogBRShot, Display, TEXT("BRTEST fireat %s %s at %s from %s"), *A[0], *A[1], *Ctr.ToString(), *Eye.ToString());
			TArray<FString> F = {A[0], FString::SanitizeFloat(Eye.X), FString::SanitizeFloat(Eye.Y), FString::SanitizeFloat(Eye.Z),
			                     FString::SanitizeFloat(Ctr.X), FString::SanitizeFloat(Ctr.Y), FString::SanitizeFloat(Ctr.Z)};
			BrFire(F, W);
			return;
		}
		UE_LOG(LogBRShot, Warning, TEXT("BRTEST fireat %s %s: no clear line"), *A[0], *A[1]);
	}));

// CORE (wave 3) br.FirePiece <gun> [mode = deepest|biggest] [dist m = 2.5] [elevation deg = 35] [near x y z]: fires at a live
// piece of a broken object (UBRDestructionSubsystem::GetPieces). deepest = the biggest piece of the deepest generation
// (recursion tests: every shot goes one generation down); biggest = the biggest piece. Pieces below their promoteCm are
// skipped while bigger ones exist. "near": only pieces within 6 m of that point. Several approach directions are tried
// for a clear line; logs "BRTEST firepiece ...". br.CloseUp works on it afterwards.
static TWeakObjectPtr<UPrimitiveComponent> GLastFirePiece;   // CORE: "same" = the piece the last br.FirePiece fired at
static FAutoConsoleCommandWithWorldAndArgs GBrFirePieceCmd(TEXT("br.FirePiece"), TEXT("br.FirePiece <gun|auto> [deepest|biggest] [dist m] [elev deg] [near x y z]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRDestructionSubsystem* Dest = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (!Dest || A.Num() < 1)
		{
			return;
		}
		const bool bDeepest = A.Num() < 2 || A[1] != TEXT("biggest");
		const bool bCentre = A.Num() >= 2 && A[1] == TEXT("deepestc");   // aim near the piece's centre (sever it, not chip it)
		const float DistCm = (A.Num() > 2 ? FCString::Atof(*A[2]) : 2.5f) * 100.f;
		const float ElevDeg = A.Num() > 3 ? FCString::Atof(*A[3]) : 35.f;
		const bool bNear = A.Num() > 6;
		const FVector Near = bNear ? FVector(FCString::Atod(*A[4]), FCString::Atod(*A[5]), FCString::Atod(*A[6])) : FVector::ZeroVector;
		TArray<UBRDestructionSubsystem::FPieceInfo> Ps;
		Dest->GetPieces(Ps, true);
		// resting pieces only (a falling / flying piece is not a fair target), unless nothing rests
		if (Ps.ContainsByPredicate([](const UBRDestructionSubsystem::FPieceInfo& P) { return P.SpeedCmS < 60.f; }))
		{
			Ps.RemoveAll([](const UBRDestructionSubsystem::FPieceInfo& P) { return P.SpeedCmS >= 60.f; });
		}
		if (bNear)
		{
			Ps.RemoveAll([&Near](const UBRDestructionSubsystem::FPieceInfo& P) { return FVector::Dist(P.Centre, Near) > 600.0; });
		}
		// "same" (damage memory through hibernation): the piece fired at last time, if it still exists
		if (A.Num() >= 2 && A[1] == TEXT("same") && GLastFirePiece.IsValid())
		{
			const UPrimitiveComponent* Last = GLastFirePiece.Get();
			if (Ps.ContainsByPredicate([Last](const UBRDestructionSubsystem::FPieceInfo& P) { return P.Comp == Last; }))
			{
				Ps.RemoveAll([Last](const UBRDestructionSubsystem::FPieceInfo& P) { return P.Comp != Last; });
			}
		}
		const bool bAnyBig = Ps.ContainsByPredicate([](const UBRDestructionSubsystem::FPieceInfo& P) { return P.RadiusCm >= P.PromoteCm; });
		if (bAnyBig)
		{
			Ps.RemoveAll([](const UBRDestructionSubsystem::FPieceInfo& P) { return P.RadiusCm < P.PromoteCm; });
		}
		int32 MaxDepth = 0;
		for (const UBRDestructionSubsystem::FPieceInfo& P : Ps)
		{
			MaxDepth = FMath::Max(MaxDepth, P.Depth);
		}
		Ps.Sort([bDeepest, MaxDepth](const UBRDestructionSubsystem::FPieceInfo& L, const UBRDestructionSubsystem::FPieceInfo& R)
		{
			if (bDeepest && (L.Depth == MaxDepth) != (R.Depth == MaxDepth))
			{
				return L.Depth == MaxDepth;
			}
			return L.RadiusCm > R.RadiusCm;
		});
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFirePiece), true);
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(Pc->GetPawn());
		}
		const float El = FMath::DegreesToRadians(ElevDeg);
		for (int32 K = 0; K < Ps.Num() && K < 6; ++K)
		{
			const UBRDestructionSubsystem::FPieceInfo& P = Ps[K];
			for (int32 Az = 0; Az < 8; ++Az)
			{
				const float Yaw = PI + Az * (PI / 4.f);   // first from -X (the bench side)
				const FVector D(FMath::Cos(El) * FMath::Cos(Yaw), FMath::Cos(El) * FMath::Sin(Yaw), FMath::Sin(El));
				// aim at a random triangle of the piece that faces the shooter (its centre may be a hole by now)
				FVector Aim = P.Centre;
				if (bCentre)
				{
					// a few cm off the centre, perpendicular to the shot: a fresh line through the thickest section
					const FVector Side = FVector::CrossProduct(D, FVector::UpVector).GetSafeNormal();
					Aim += Side * FMath::FRandRange(-0.12f, 0.12f) * P.RadiusCm;
				}
				else if (const UDynamicMeshComponent* Dm = Cast<UDynamicMeshComponent>(P.Comp))
				{
					if (const UE::Geometry::FDynamicMesh3* M = Dm->GetMesh())
					{
						const FTransform Xf = Dm->GetComponentTransform();
						const int32 MaxT = M->MaxTriangleID();
						for (int32 Try = 0; Try < 64 && MaxT > 0; ++Try)
						{
							const int32 Tid = FMath::RandRange(0, MaxT - 1);
							if (!M->IsTriangle(Tid))
							{
								continue;
							}
							FVector3d V0, V1, V2;
							M->GetTriVertices(Tid, V0, V1, V2);
							const FVector Nw = Xf.TransformVectorNoScale(FVector((V1 - V0).Cross(V2 - V0))).GetSafeNormal();
							const FVector Cw = Xf.TransformPosition(FVector((V0 + V1 + V2) / 3.0));
							if (FMath::Abs(FVector::DotProduct(Nw, D)) > 0.35 && FVector::DotProduct(Cw - P.Centre, D) > -0.2 * P.RadiusCm)
							{
								Aim = Cw;   // a face on the shooter's side (either winding)
								break;
							}
						}
					}
				}
				const FVector Eye = Aim + D * DistCm;
				FHitResult H;
				if (!W->LineTraceSingleByChannel(H, Eye, Aim - D * 50.0, ECC_Visibility, Q) || H.GetComponent() != P.Comp)
				{
					continue;
				}
				if (ABRWeaponCharacter* Pw = TestPawn(W))
				{
					Pw->TestView(Eye, Aim);
				}
				GLastShootEye = Eye;
				GLastShootTarget = Aim;
				GLastFirePiece = P.Comp;
				// "auto": a calibre that breaks this piece without pulverising it (tests going down the generations)
				const FString Gun = A[0] != TEXT("auto") ? A[0]
				                  : (P.RadiusCm >= 25.f ? FString(TEXT("m82")) : P.RadiusCm >= 12.f ? FString(TEXT("m700")) : P.RadiusCm >= 6.f ? FString(TEXT("ar15")) : FString(TEXT("p17")));
				UE_LOG(LogBRShot, Display, TEXT("BRTEST firepiece %s %s: piece depth %d (max %d) mat %s r %.2f cm (promote %.1f) %.3f kg %s at %s from %s"), *Gun,
				       bDeepest ? TEXT("deepest") : TEXT("biggest"), P.Depth, MaxDepth, *P.MatId.ToString(), P.RadiusCm, P.PromoteCm, P.MassKg,
				       P.bRecord ? TEXT("record") : TEXT("debris"), *P.Centre.ToString(), *Eye.ToString());
				TArray<FString> F = {Gun, FString::SanitizeFloat(Eye.X), FString::SanitizeFloat(Eye.Y), FString::SanitizeFloat(Eye.Z),
				                     FString::SanitizeFloat(Aim.X), FString::SanitizeFloat(Aim.Y), FString::SanitizeFloat(Aim.Z)};
				BrFire(F, W);
				return;
			}
		}
		UE_LOG(LogBRShot, Warning, TEXT("BRTEST firepiece %s: no piece with a clear line (%d candidates)"), *A[0], Ps.Num());
	}));

// br.ShootAt <gun> <name substring> [distance m = 8] [index = 0] [dz cm = 0]: finds a level object by mesh / actor name,
// puts the player's eye <distance> in front of it with a clear line (several approach directions tried), looks at it
// and fires through the real path. Logs "BRTEST shootat ...". For material-by-material scripted tests.
static FAutoConsoleCommandWithWorldAndArgs GBrShootAtCmd(TEXT("br.ShootAt"), TEXT("br.ShootAt <gun> <name substring> [dist m] [index] [dz cm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 2)
		{
			return;
		}
		const FString Key = A[1].ToLower();
		const float DistCm = (A.Num() > 2 ? FCString::Atof(*A[2]) : 8.0f) * 100.0f;
		const int32 Want = A.Num() > 3 ? FCString::Atoi(*A[3]) : 0;
		const float Dz = A.Num() > 4 ? FCString::Atof(*A[4]) : 0.0f;
		struct FCand
		{
			UPrimitiveComponent* C;
			int32 Item;
			FBox Box;
			FString Name;
		};
		TArray<FCand> Cands;
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			FString AName = It->GetName();
#if WITH_EDITOR
			AName += TEXT(" ") + It->GetActorLabel();
#endif
			TInlineComponentArray<UStaticMeshComponent*> Comps(*It);
			for (UStaticMeshComponent* C : Comps)
			{
				if (!C || !C->GetStaticMesh() || !C->IsVisible() || C->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
				{
					continue;
				}
				const FString Name = C->GetStaticMesh()->GetName() + TEXT(" ") + AName;
				if (!Name.ToLower().Contains(Key))
				{
					continue;
				}
				if (UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(C))
				{
					for (int32 K = 0; K < I->GetInstanceCount(); ++K)
					{
						FTransform T;
						if (I->GetInstanceTransform(K, T, true) && T.GetScale3D().GetMin() > 0.01 && T.GetLocation().Size2D() < 40000.0)
						{
							Cands.Add({C, K, C->GetStaticMesh()->GetBoundingBox().TransformBy(T), Name});
						}
					}
				}
				else
				{
					Cands.Add({C, INDEX_NONE, C->Bounds.GetBox(), Name});
				}
			}
		}
		Cands.Sort([](const FCand& L, const FCand& R) { return L.Box.GetCenter().SizeSquared() < R.Box.GetCenter().SizeSquared(); });
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRShootAt), true);
		Q.bReturnFaceIndex = true;
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(Pc->GetPawn());
		}
		int32 Found = 0;
		for (const FCand& Cd : Cands)
		{
			const FVector Ctr = Cd.Box.GetCenter() + FVector(0, 0, Dz);
			const FVector ToBench = (FVector(0, 0, Ctr.Z) - Ctr).GetSafeNormal2D();
			const FVector Dirs[] = {ToBench, FVector(-1, 0, 0), FVector(0, 1, 0), FVector(0, -1, 0), FVector(1, 0, 0), (ToBench + FVector(0, 0.6, 0)).GetSafeNormal(),
			                        (ToBench + FVector(0, -0.6, 0)).GetSafeNormal()};
			for (const FVector& D : Dirs)
			{
				if (D.IsNearlyZero())
				{
					continue;
				}
				const FVector Eye = Ctr + D * DistCm + FVector(0, 0, 25.0);
				FHitResult H;
				bool bClear = false;
				FVector From = Eye;
				for (int32 K = 0; K < 16; ++K)
				{
					if (!W->LineTraceSingleByChannel(H, From, Ctr + (Ctr - Eye).GetSafeNormal() * 50.0, ECC_Visibility, Q))
					{
						break;
					}
					if (UBRDestructionSubsystem::IsPassThrough(H))
					{
						From = FVector(H.ImpactPoint) + (Ctr - Eye).GetSafeNormal() * 0.5;
						continue;
					}
					bClear = H.GetComponent() == Cd.C && (Cd.Item == INDEX_NONE || H.Item == Cd.Item);
					break;
				}
				if (!bClear)
				{
					continue;
				}
				if (Found++ < Want)
				{
					break;
				}
				if (ABRWeaponCharacter* P = TestPawn(W))
				{
					P->TestView(Eye, Ctr);
				}
				GLastShootEye = Eye;
				GLastShootTarget = Ctr;
				UE_LOG(LogBRShot, Display, TEXT("BRTEST shootat %s '%s'%s at %s from %s (%.0f m) mat %s"), *A[0], *Cd.Name,
				       Cd.Item != INDEX_NONE ? *FString::Printf(TEXT(" #%d"), Cd.Item) : TEXT(""), *Ctr.ToString(), *Eye.ToString(), DistCm / 100.0f,
				       *UBRDestructionSubsystem::HitMaterial(H).Id.ToString());
				if (A[0] != TEXT("none"))   // "none": only aim (before shots)
				{
					TArray<FString> F = {A[0], FString::SanitizeFloat(Eye.X), FString::SanitizeFloat(Eye.Y), FString::SanitizeFloat(Eye.Z - 3.0),
					                     FString::SanitizeFloat(Ctr.X), FString::SanitizeFloat(Ctr.Y), FString::SanitizeFloat(Ctr.Z)};
					BrFire(F, W);
				}
				return;
			}
		}
		UE_LOG(LogBRShot, Warning, TEXT("BRTEST shootat %s '%s': no clear candidate (%d matches)"), *A[0], *A[1], Cands.Num());
	}));
