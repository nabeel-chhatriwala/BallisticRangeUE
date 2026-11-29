// BallisticsCoordinatesTest.cpp — unit tests for BallisticsCoordinates.h (the Unreal ↔ solver mapping) plus a few
// end-to-end sign checks through UBallisticsSubsystem.
// Run: UnrealEditor-Cmd.exe <uproject> -ExecCmds="Automation RunTests BallisticRange.Ballistics; Quit" -unattended -nullrhi -stdout

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "BallisticsCoordinates.h"
#include "BallisticsSubsystem.h"
#include "Engine/GameInstance.h"
#include "UObject/StrongObjectPtr.h"

#include <cmath>
#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBallisticsCoordinatesTest, "BallisticRange.Ballistics.Coordinates",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
bool Near(const BR::Vec3& A, const BR::Vec3& B, double Tol = 1e-12) { return (A - B).Length() <= Tol; }
bool Near(const FVector& A, const FVector& B, double Tol = 1e-9) { return (A - B).Size() <= Tol; }
FString CoordTestStr(const BR::Vec3& V) { return FString::Printf(TEXT("(%.6g, %.6g, %.6g)"), V.x, V.y, V.z); }
} // namespace

bool FBallisticsCoordinatesTest::RunTest(const FString& Parameters)
{
	using namespace BallisticsCoords;
	int32 Pass = 0, Fail = 0;
	auto Check = [&](const FString& Name, bool bOk, const FString& Detail = FString())
	{
		(bOk ? Pass : Fail)++;
		const FString Line = FString::Printf(TEXT("%s  %s%s"), bOk ? TEXT(" ok ") : TEXT("FAIL"), *Name,
		                                     Detail.IsEmpty() ? TEXT("") : *(TEXT("  - ") + Detail));
		if (bOk)
			AddInfo(Line);
		else
			AddError(Line);
	};

	// ─── Axis mapping ─────────────────────────────────────────────────────────────────────────────────────────────
	Check(TEXT("UE forward (+X) = solver downrange (-Z)"), AxesToSolver(FVector::ForwardVector) == BR::Vec3(0, 0, -1),
	      CoordTestStr(AxesToSolver(FVector::ForwardVector)));
	Check(TEXT("UE right (+Y) = solver right (+X)"), AxesToSolver(FVector::RightVector) == BR::Vec3(1, 0, 0),
	      CoordTestStr(AxesToSolver(FVector::RightVector)));
	Check(TEXT("UE up (+Z) = solver up (+Y)"), AxesToSolver(FVector::UpVector) == BR::Vec3(0, 1, 0),
	      CoordTestStr(AxesToSolver(FVector::UpVector)));
	Check(TEXT("solver axes -> UE axes"),
	      AxesToUE({0, 0, -1}) == FVector::ForwardVector && AxesToUE({1, 0, 0}) == FVector::RightVector
	          && AxesToUE({0, 1, 0}) == FVector::UpVector);
	{
		// The solver is right-handed: forward × up = right. The mapped UE basis must satisfy it in solver space,
		// i.e. the mapping is a proper rotation between the two frames once handedness is accounted for.
		const BR::Vec3 F = AxesToSolver(FVector::ForwardVector), U = AxesToSolver(FVector::UpVector),
		               R = AxesToSolver(FVector::RightVector);
		Check(TEXT("handedness: solver forward x up = right for mapped UE basis"), F.Cross(U) == R, CoordTestStr(F.Cross(U)));
	}

	// ─── Scale ────────────────────────────────────────────────────────────────────────────────────────────────────
	Check(TEXT("100 cm downrange = 1 m along -Z"), ToSolverM(FVector(100, 0, 0)) == BR::Vec3(0, 0, -1));
	Check(TEXT("README mapping UE = 100*(-z, x, y)"), ToUECm({1.5, 2.25, -3.0}) == FVector(300.0, 150.0, 225.0));
	Check(TEXT("height: Z cm <-> y m"), HeightToSolverM(-5000.0) == -50.0 && HeightToUECm(-1000.0) == -100000.0);
	{
		double Worst = 0.0;
		FRandomStream Rng(1234);
		for (int32 I = 0; I < 1000; ++I)
		{
			const FVector V(Rng.FRandRange(-3e5, 3e5), Rng.FRandRange(-3e5, 3e5), Rng.FRandRange(-3e5, 3e5));
			Worst = FMath::Max(Worst, (ToUECm(ToSolverM(V)) - V).GetAbsMax() / FMath::Max(1.0, V.GetAbsMax()));
			if (AxesToUE(AxesToSolver(V)) != V)
				Worst = 1.0;
		}
		Check(TEXT("round trip UE -> solver -> UE (1000 random vectors, rel <= 1e-15)"), Worst <= 1e-15,
		      FString::Printf(TEXT("worst rel %.3e"), Worst));
	}
	{
		const FVector Muzzle(12345.0, -50.0, 160.0);
		const FVector P(Muzzle.X + 100000.0, 300.0, -20.0);
		const BR::Vec3 O = ToSolverM(Muzzle), S = ToSolverM(P);
		Check(TEXT("RangeM = solver origin.z - z = +X distance"), FMath::IsNearlyEqual(RangeM(P, Muzzle), 1000.0, 1e-9)
		      && FMath::IsNearlyEqual(O.z - S.z, 1000.0, 1e-9));
	}

	// ─── Wind ─────────────────────────────────────────────────────────────────────────────────────────────────────
	Check(TEXT("wind from 0 deg = headwind (-X), solver wind.z > 0"),
	      Near(WindFromDirection(10, 0), FVector(-1000, 0, 0)) && ToSolverM(WindFromDirection(10, 0)).z > 0);
	Check(TEXT("wind from 90 deg (right) blows toward -Y, solver wind.x < 0"),
	      Near(WindFromDirection(10, 90), FVector(0, -1000, 0)) && ToSolverM(WindFromDirection(10, 90)).x < 0);
	Check(TEXT("wind from 270 deg (left) blows toward +Y, solver wind.x > 0 (README: from the left)"),
	      Near(WindFromDirection(10, 270), FVector(0, 1000, 0)) && ToSolverM(WindFromDirection(10, 270)).x > 0);
	{
		FVector SeenPos;
		const BR::WindFn Fn = ToSolverWind([&SeenPos](const FVector& PosCm, double) { SeenPos = PosCm; return FVector(500, -200, 100); });
		const BR::Vec3 W = Fn(BR::Vec3(1.0, 2.0, -300.0), 0.5);
		Check(TEXT("wind field: solver pos -> UE cm, UE cm/s -> solver m/s"),
		      Near(SeenPos, FVector(30000, 100, 200)) && Near(W, BR::Vec3(-2, 1, -5)), CoordTestStr(W));
		Check(TEXT("empty wind field -> no WindFn"), !ToSolverWind(nullptr));
	}

	// ─── Environment / parameters ─────────────────────────────────────────────────────────────────────────────────
	Check(TEXT("station pressure at 0 m = sea level"), StationPressureHpa(1013.25, 0.0) == 1013.25);
	Check(TEXT("station pressure at 1000 m = 898.75 hPa (ISA table 898.76, +-0.05)"),
	      FMath::Abs(StationPressureHpa(1013.25, 1000.0) - 898.76) < 0.05,
	      FString::Printf(TEXT("%.3f"), StationPressureHpa(1013.25, 1000.0)));
	{
		FBallisticProjectile Proj;
		Proj.MuzzleVelocityMs = 792;
		Proj.BC = 0.243;
		Proj.DragModel = EBallisticDragModel::G7;
		Proj.bLeftHandTwist = true;
		FBallisticEnvironment Env;
		Env.WindCmS = FVector(0, 400, 0);
		Env.bUseLatitude = true;
		Env.LatitudeDeg = -33;
		Env.BearingDeg = 270;
		Env.bCoriolis = false;
		Env.PressureHpa = 1000;
		Env.bPressureIsSeaLevel = true;
		Env.AltitudeM = 1000;
		FBallisticShotLimits Lim;
		Lim.GroundZCm = -250;
		Lim.MaxDistanceM = 1200;
		const BR::ShotParams P = MakeShotParams(Proj, FVector(500, 0, 150), FVector(10, 0, 1), Env, Lim);
		Check(TEXT("MakeShotParams: origin/direction mapped"), Near(P.origin, {0, 1.5, -5}) && P.direction == BR::Vec3(0, 1, -10));
		Check(TEXT("MakeShotParams: projectile fields"), P.muzzle_velocity_ms == 792 && P.bc == 0.243
		      && P.drag_model == BR::DragModel::G7 && P.twist_dir == -1);
		Check(TEXT("MakeShotParams: wind from the left -> solver wind.x = +4 m/s"), Near(P.wind, {4, 0, 0}));
		Check(TEXT("MakeShotParams: latitude/bearing/effects/gravity"), P.latitude_deg == -33.0 && P.bearing_deg == 270
		      && !P.enable.coriolis && P.enable.drag && !P.gravity.has_value());
		Check(TEXT("MakeShotParams: sea-level pressure reduced to station pressure"),
		      FMath::IsNearlyEqual(P.pressure_hpa, StationPressureHpa(1000, 1000), 1e-12));
		Check(TEXT("MakeShotParams: ground plane Z -250 cm -> y -2.5 m; limits"), P.ground_y == -2.5 && P.max_distance == 1200);
		Lim.bHasGround = false;
		Env.bUseLatitude = false;
		Env.bOverrideGravity = true;
		Env.GravityMs2 = 1.62;
		const BR::ShotParams Q = MakeShotParams(Proj, FVector::ZeroVector, FVector::ForwardVector, Env, Lim);
		Check(TEXT("MakeShotParams: no ground -> -inf; no latitude -> unset; gravity override"),
		      Q.ground_y == -std::numeric_limits<double>::infinity() && !Q.latitude_deg && Q.gravity == 1.62);
		const FBallisticProjectile Back = ToUEProjectile(P);
		Check(TEXT("projectile round trip"), Back.MuzzleVelocityMs == 792 && Back.BC == 0.243
		      && Back.DragModel == EBallisticDragModel::G7 && Back.bLeftHandTwist);
	}

	// ─── End to end through the subsystem: signs in world space ───────────────────────────────────────────────────
	{
		TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>(GetTransientPackage()));
		UBallisticsSubsystem* Sub = NewObject<UBallisticsSubsystem>(GI.Get());
		FBallisticEnvironment Env;
		Env.WindCmS = UBallisticsSubsystem::MakeWindFromDirection(5.0, 270.0); // from the left
		Env.bSpinDrift = false;
		Env.bAeroJump = false;
		FBallisticShotLimits Lim;
		Lim.MaxDistanceM = 500;
		Lim.bHasGround = false;
		const FVector Muzzle(1000, 2000, 150);
		FBallisticShotResult R;
		const bool bOk = Sub->SimulateGunShot(TEXT("m700"), Muzzle, FVector::ForwardVector, Env, Lim, R);
		Check(TEXT("SimulateGunShot m700 along +X"), bOk && R.PositionsCm.Num() > 100 && R.EndReason == EBallisticEndReason::MaxDistance);
		if (bOk && R.PositionsCm.Num() > 0)
		{
			const FVector End = R.ImpactPointCm;
			Check(TEXT("trajectory starts at the muzzle"), Near(R.PositionsCm[0], Muzzle, 1e-9) && Near(R.MuzzleCm, Muzzle, 1e-9));
			Check(TEXT("ends 500 m downrange (+X)"), FMath::IsNearlyEqual(End.X - Muzzle.X, 50000.0, 1e-4),
			      FString::Printf(TEXT("dX %.6f cm"), End.X - Muzzle.X));
			Check(TEXT("gravity pulls -Z"), End.Z < Muzzle.Z - 100.0, FString::Printf(TEXT("dZ %.1f cm"), End.Z - Muzzle.Z));
			Check(TEXT("wind from the left drifts toward +Y"), End.Y > Muzzle.Y + 5.0, FString::Printf(TEXT("dY %.1f cm"), End.Y - Muzzle.Y));
			Check(TEXT("dope at impact: drop > 0 (below bore), wind > 0 (right)"), R.DropM > 0 && R.WindM > 0
			      && FMath::IsNearlyEqual(R.DropM, (Muzzle.Z - End.Z) / 100.0, 1e-9) && FMath::IsNearlyEqual(R.WindM, (End.Y - Muzzle.Y) / 100.0, 1e-9),
			      FString::Printf(TEXT("drop %.3f m %.2f MOA %.3f MRAD, wind %.3f m %.2f MOA"), R.DropM, R.DropMOA, R.DropMRAD, R.WindM, R.WindMOA));
			Check(TEXT("dope MOA/MRAD consistent"), FMath::IsNearlyEqual(R.DropMRAD, FMath::Atan2(R.DropM, R.ImpactRangeM) * 1000.0, 1e-9)
			      && FMath::IsNearlyEqual(R.DropMOA, R.DropMRAD / 1000.0 / BR::MOA, 1e-9));
			Check(TEXT("impact velocity/energy = last sample"), R.ImpactVelocityCmS == R.VelocitiesCmS.Last()
			      && R.ImpactEnergyJ == R.EnergyJ.Last() && FMath::IsNearlyEqual(R.ImpactSpeedMs, R.ImpactVelocityCmS.Size() / 100.0, 1e-9)
			      && R.ImpactVelocityCmS.X > 0);
			FBallisticRangeSample S;
			Check(TEXT("SampleAtRange(250 m) is 250 m downrange"), UBallisticsSubsystem::SampleAtRange(R, 250.0, S)
			      && FMath::IsNearlyEqual(S.PositionCm.X - Muzzle.X, 25000.0, 1e-6));
			Check(TEXT("SampleAtRange beyond the trajectory -> false"), !UBallisticsSubsystem::SampleAtRange(R, 600.0, S));

			// Yawed shot: the bore-line dope must not depend on the heading (no wind, no Coriolis).
			FBallisticEnvironment Calm = Env;
			Calm.WindCmS = FVector::ZeroVector;
			Lim.MaxDistanceM = 2600;
			Lim.MaxTimeS = 0.5;
			FBallisticShotResult A, B;
			Sub->SimulateGunShot(TEXT("m700"), Muzzle, FVector(1, 0, 0.01), Calm, Lim, A);
			Sub->SimulateGunShot(TEXT("m700"), Muzzle, FVector(1, 1, 0.01 * FMath::Sqrt(2.0)), Calm, Lim, B);
			Check(TEXT("bore-line dope independent of heading (+X vs 45 deg yaw)"),
			      FMath::IsNearlyEqual(A.DropM, B.DropM, 1e-6) && FMath::IsNearlyEqual(A.ImpactRangeM, B.ImpactRangeM, 1e-6)
			      && FMath::Abs(B.WindM) < 1e-6,
			      FString::Printf(TEXT("drop %.6f vs %.6f m, range %.4f vs %.4f m"), A.DropM, B.DropM, A.ImpactRangeM, B.ImpactRangeM));
		}

		// Data tables
		TArray<FBallisticGunInfo> Guns = UBallisticsSubsystem::GetAllGuns();
		FBallisticGunInfo M82;
		FBallisticCaliberInfo Cal;
		Check(TEXT("gun table: 4 guns, 4 calibers, every gun's caliber exists"),
		      Guns.Num() == 4 && UBallisticsSubsystem::GetAllCalibers().Num() == 4 && UBallisticsSubsystem::GetGunIds().Num() == 4
		          && Guns.FilterByPredicate([](const FBallisticGunInfo& G) { FBallisticCaliberInfo C; return UBallisticsSubsystem::FindCaliber(G.CaliberId, C); }).Num() == 4);
		Check(TEXT("FindGun m82 / FindCaliber 50bmg"), UBallisticsSubsystem::FindGun(TEXT("m82"), M82) && M82.bHasOptic
		      && M82.MuzzleVelocityMs == 860.0 && UBallisticsSubsystem::FindCaliber(M82.CaliberId, Cal) && Cal.BC == 1.05
		      && Cal.DragModel == EBallisticDragModel::G1 && !UBallisticsSubsystem::FindGun(TEXT("nope"), M82));
		FBallisticProjectile Hot;
		Check(TEXT("MakeGunProjectile: MV temperature sensitivity (m700 at 35 C = 792 + 0.2*20)"),
		      UBallisticsSubsystem::MakeGunProjectile(TEXT("m700"), 35.0, Hot) && FMath::IsNearlyEqual(Hot.MuzzleVelocityMs, 796.0, 1e-12));
		double Theta = 0.0;
		TArray<FBallisticDopeRow> Rows;
		FBallisticEnvironment Std;
		const bool bZero = Sub->SolveGunZeroAngle(TEXT("m700"), Std, Theta); // (argument evaluation order: call first)
		Check(TEXT("SolveGunZeroAngle m700 (100 m) = 1.2697 mrad (standalone test)"), bZero
		      && FMath::Abs(Theta * 1000.0 - 1.2697) < 0.0001, FString::Printf(TEXT("%.4f mrad"), Theta * 1000.0));
		const bool bDope = Sub->GunDopeTable(TEXT("m700"), Std, {100.0, 500.0, 1000.0}, Rows);
		Check(TEXT("GunDopeTable m700: zero at 100 m, drop grows"), bDope
		      && Rows.Num() == 3 && FMath::Abs(Rows[0].DropM) < 1e-3 && Rows[1].DropMRAD > 0 && Rows[2].DropMRAD > Rows[1].DropMRAD,
		      Rows.Num() == 3 ? FString::Printf(TEXT("500 m %.2f MRAD, 1000 m %.2f MRAD"), Rows[1].DropMRAD, Rows[2].DropMRAD) : FString());
	}

	AddInfo(FString::Printf(TEXT("BallisticsCoordinates: %d passed, %d failed"), Pass, Fail));
	UE_LOG(LogTemp, Display, TEXT("BallisticsCoordinates: %d passed, %d failed"), Pass, Fail);
	return Fail == 0;
}

#endif // WITH_DEV_AUTOMATION_TESTS
