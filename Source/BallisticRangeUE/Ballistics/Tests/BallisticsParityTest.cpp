// BallisticsParityTest.cpp — re-runs the JS reference (Source/BallisticCore/tests/ballistics_ref.json) through
// UBallisticsSubsystem, i.e. through the Unreal-space API and BallisticsCoordinates.h, with the tolerances of the
// standalone test (Source/BallisticCore/tests/BallisticsTest.cpp, ported from tests/ballistics_test.gd).
//
// The reference is in the solver frame (SI, Y up, downrange −Z). Inputs are mapped to Unreal space with
// BallisticsCoords, sent through the subsystem, and its Unreal-space outputs mapped back for comparison, so every
// conversion is exercised in both directions. It also measures how far the subsystem path drifts from calling
// BR::SimulateShot directly on the same parameters (only the cm↔m rounding should differ).
//
// Run: UnrealEditor-Cmd.exe <uproject> -ExecCmds="Automation RunTests BallisticRange.Ballistics; Quit" -unattended -nullrhi -stdout
// Reference file override: environment variable BR_REF_JSON.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "BallisticsCoordinates.h"
#include "BallisticsSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformMisc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/StrongObjectPtr.h"

#include <algorithm>
#include <cmath>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBallisticsParityTest, "BallisticRange.Ballistics.Parity",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

namespace
{
using FJsonArr = TArray<TSharedPtr<FJsonValue>>;
using namespace BallisticsCoords;

BR::Vec3 V3(const FJsonArr& A) { return BR::Vec3(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber()); }
BR::Vec3 V3(const TSharedPtr<FJsonValue>& V) { return V3(V->AsArray()); }
double Num(const FJsonArr& A, int32 I) { return A[I]->AsNumber(); }

// Wind fields mirrored from tests/ballistics_ref.mjs (WIND_AT), in the solver frame.
BR::Vec3 WindGust(const BR::Vec3& P, double T)
{
	const double R = -P.z;
	return {4.0 + 2.0 * std::sin(R * 0.004) + std::sin(T * 1.7), 0.5 * std::sin(R * 0.01 + 1.0), -1.5 + 0.001 * R};
}
BR::Vec3 WindShear(const BR::Vec3& P, double /*T*/) { return {1.5 + 0.6 * (P.y + 2.0), 0.0, 0.5}; }

// A reference parameter set, as Unreal-space subsystem inputs.
struct FUEInputs
{
	FBallisticProjectile Projectile;
	FBallisticEnvironment Environment;
	FBallisticShotLimits Limits;
	FVector MuzzleCm = FVector::ZeroVector;
	FVector Direction = FVector::ForwardVector;
	FBallisticWindField WindField; // unset unless the reference uses wind_at
	FString Error;
};

FUEInputs ToUEInputs(const FJsonObject& Q)
{
	FUEInputs In;
	BR::ShotParams Defaults; // only for defaults of keys the reference omits
	In.MuzzleCm = ToUECm(Defaults.origin);
	In.Direction = AxesToUE(Defaults.direction);
	for (const auto& [Key, Value] : Q.Values)
	{
		if (Key == TEXT("origin")) In.MuzzleCm = ToUECm(V3(Value));
		else if (Key == TEXT("direction")) In.Direction = AxesToUE(V3(Value));
		else if (Key == TEXT("wind")) In.Environment.WindCmS = ToUECm(V3(Value));
		else if (Key == TEXT("wind_at"))
		{
			BR::Vec3 (*Fn)(const BR::Vec3&, double) = Value->AsString() == TEXT("gust") ? WindGust
			                                         : Value->AsString() == TEXT("shear") ? WindShear : nullptr;
			if (!Fn)
				In.Error += TEXT(" wind_at:") + Value->AsString();
			else // the field a game would supply: Unreal position in, Unreal wind out
				In.WindField = [Fn](const FVector& PosCm, double T) { return ToUECm(Fn(ToSolverM(PosCm), T)); };
		}
		else if (Key == TEXT("muzzle_velocity_ms")) In.Projectile.MuzzleVelocityMs = Value->AsNumber();
		else if (Key == TEXT("bc")) In.Projectile.BC = Value->AsNumber();
		else if (Key == TEXT("drag_model"))
		{
			BR::DragModel M{};
			if (!BR::ParseDragModel(TCHAR_TO_UTF8(*Value->AsString()), M))
				In.Error += TEXT(" drag_model");
			In.Projectile.DragModel = ToUE(M);
		}
		else if (Key == TEXT("mass_kg")) In.Projectile.MassKg = Value->AsNumber();
		else if (Key == TEXT("diameter_m")) In.Projectile.DiameterM = Value->AsNumber();
		else if (Key == TEXT("length_m")) In.Projectile.LengthM = Value->AsNumber();
		else if (Key == TEXT("twist_m")) In.Projectile.TwistM = Value->AsNumber();
		else if (Key == TEXT("twist_dir")) In.Projectile.bLeftHandTwist = static_cast<int>(Value->AsNumber()) == -1;
		else if (Key == TEXT("temp_c")) In.Environment.TemperatureC = Value->AsNumber();
		else if (Key == TEXT("pressure_hpa")) In.Environment.PressureHpa = Value->AsNumber();
		else if (Key == TEXT("humidity")) In.Environment.HumidityPct = Value->AsNumber();
		else if (Key == TEXT("latitude_deg")) { In.Environment.bUseLatitude = true; In.Environment.LatitudeDeg = Value->AsNumber(); }
		else if (Key == TEXT("bearing_deg")) In.Environment.BearingDeg = Value->AsNumber();
		else if (Key == TEXT("gravity")) { In.Environment.bOverrideGravity = true; In.Environment.GravityMs2 = Value->AsNumber(); }
		else if (Key == TEXT("max_time")) In.Limits.MaxTimeS = Value->AsNumber();
		else if (Key == TEXT("max_distance")) In.Limits.MaxDistanceM = Value->AsNumber();
		else if (Key == TEXT("ground_y")) In.Limits.GroundZCm = HeightToUECm(Value->AsNumber());
		else if (Key == TEXT("enable"))
		{
			for (const auto& [EK, EV] : Value->AsObject()->Values)
			{
				const bool B = EV->AsBool();
				if (EK == TEXT("drag")) In.Environment.bDrag = B;
				else if (EK == TEXT("wind")) In.Environment.bWind = B;
				else if (EK == TEXT("coriolis")) In.Environment.bCoriolis = B;
				else if (EK == TEXT("spin_drift")) In.Environment.bSpinDrift = B;
				else if (EK == TEXT("aero_jump")) In.Environment.bAeroJump = B;
				else In.Error += FString(TEXT(" enable.")) + *EK;
			}
		}
		else In.Error += FString(TEXT(" ")) + *Key; // unknown keys are an error, so nothing is silently lost
	}
	return In;
}

// The same reference parameters straight into the solver (no Unreal types), for the drift measurement.
BR::ShotParams ToNativeParams(const FUEInputs& In, const FJsonObject& Q)
{
	BR::ShotParams P = MakeShotParams(In.Projectile, In.MuzzleCm, In.Direction, In.Environment, In.Limits);
	// Overwrite every vector/height with the unconverted reference value, so the only difference left is the
	// Unreal round trip of the subsystem path.
	if (Q.HasField(TEXT("origin"))) P.origin = V3(Q.GetArrayField(TEXT("origin")));
	if (Q.HasField(TEXT("direction"))) P.direction = V3(Q.GetArrayField(TEXT("direction")));
	if (Q.HasField(TEXT("wind"))) P.wind = V3(Q.GetArrayField(TEXT("wind")));
	if (Q.HasField(TEXT("ground_y"))) P.ground_y = Q.GetNumberField(TEXT("ground_y"));
	if (Q.HasField(TEXT("wind_at"))) P.wind_at = Q.GetStringField(TEXT("wind_at")) == TEXT("gust") ? BR::WindFn(WindGust) : BR::WindFn(WindShear);
	return P;
}

double TolPos(double R, double Defl) { return R <= 1000.0 ? 0.001 : std::max(0.001, 0.005 * Defl); }

const TCHAR* JsReason(EBallisticEndReason R)
{
	switch (R)
	{
	case EBallisticEndReason::Ground: return TEXT("ground");
	case EBallisticEndReason::MaxDistance: return TEXT("maxDistance");
	default: return TEXT("maxTime");
	}
}
} // namespace

bool FBallisticsParityTest::RunTest(const FString& Parameters)
{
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
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
	};

	FString RefPath = FPlatformMisc::GetEnvironmentVariable(TEXT("BR_REF_JSON"));
	if (RefPath.IsEmpty())
		RefPath = FPaths::Combine(FPaths::ProjectDir(), TEXT("Source/BallisticCore/tests/ballistics_ref.json"));
	FString Text;
	TSharedPtr<FJsonObject> Ref;
	if (!FFileHelper::LoadFileToString(Text, *RefPath) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Ref) || !Ref)
	{
		AddError(FString::Printf(TEXT("cannot read reference %s"), *RefPath));
		return false;
	}
	AddInfo(FString::Printf(TEXT("reference %s (generated %s)"), *RefPath, *Ref->GetStringField(TEXT("generated"))));

	TStrongObjectPtr<UGameInstance> GI(NewObject<UGameInstance>(GetTransientPackage()));
	UBallisticsSubsystem* Sub = NewObject<UBallisticsSubsystem>(GI.Get());

	// ─── GunData vs the gun parameters stored in the reference ────────────────────────────────────────────────────
	{
		bool bOk = UBallisticsSubsystem::GetAllGuns().Num() == 4 && UBallisticsSubsystem::GetAllCalibers().Num() == 4;
		FString Why;
		int32 N = 0;
		for (const TSharedPtr<FJsonValue>& ZV : Ref->GetArrayField(TEXT("zeros")))
		{
			const FJsonObject& Z = *ZV->AsObject();
			FString Id = Z.GetStringField(TEXT("id")), GunId;
			Id.Split(TEXT("/"), &GunId, nullptr);
			const FUEInputs Q = ToUEInputs(*Z.GetObjectField(TEXT("params")));
			FBallisticProjectile P;
			FBallisticGunInfo G;
			const bool bSame = UBallisticsSubsystem::MakeGunProjectile(FName(*GunId), 15.0, P) && UBallisticsSubsystem::FindGun(FName(*GunId), G)
			                && P.MuzzleVelocityMs == Q.Projectile.MuzzleVelocityMs && P.BC == Q.Projectile.BC
			                && P.DragModel == Q.Projectile.DragModel && FMath::Abs(P.MassKg - Q.Projectile.MassKg) <= 1e-15 * Q.Projectile.MassKg
			                && P.DiameterM == Q.Projectile.DiameterM && P.LengthM == Q.Projectile.LengthM && P.TwistM == Q.Projectile.TwistM
			                && P.bLeftHandTwist == Q.Projectile.bLeftHandTwist && G.SightHeightM == Z.GetNumberField(TEXT("sight_height_m"));
			if (!bSame) { bOk = false; Why += TEXT(" ") + Id; }
			++N;
		}
		Check(FString::Printf(TEXT("GunData via subsystem: ballistic fields equal the reference in %d zero cases"), N), bOk, Why);
	}

	// ─── Trajectories ─────────────────────────────────────────────────────────────────────────────────────────────
	{
		const FJsonArr& Shots = Ref->GetArrayField(TEXT("shots"));
		double GNear = 0, GFarPct = 0, GT = 0, GV = 0, GCor = 0, GSd = 0, GJump = 0, GMach = 0, GDrift = 0, GEnd = 0;
		int32 NBad = 0, NSamples = 0;
		FString BadIds;
		for (const TSharedPtr<FJsonValue>& SV : Shots)
		{
			const FJsonObject& S = *SV->AsObject();
			const FString Id = S.GetStringField(TEXT("id"));
			const FJsonObject& Params = *S.GetObjectField(TEXT("params"));
			const FJsonObject& R = *S.GetObjectField(TEXT("ref"));
			const FUEInputs In = ToUEInputs(Params);
			bool bOk = In.Error.IsEmpty();
			FString Why = In.Error;

			const FBallisticShotResult Tr = In.WindField
				? Sub->SimulateProjectileShotInWindField(In.Projectile, In.MuzzleCm, In.Direction, In.Environment, In.Limits, In.WindField)
				: Sub->SimulateProjectileShot(In.Projectile, In.MuzzleCm, In.Direction, In.Environment, In.Limits);
			if (Tr.PositionsCm.Num() == 0)
			{
				Check(TEXT("shot ") + Id, false, TEXT("empty trajectory"));
				++NBad;
				continue;
			}

			// subsystem path vs the bare solver on the unconverted parameters
			{
				const BR::ShotResult Native = BR::SimulateShot(ToNativeParams(In, Params));
				if (static_cast<int32>(Native.size()) != Tr.PositionsCm.Num())
				{
					bOk = false;
					Why += FString::Printf(TEXT(" native_npts(%d vs %d)"), static_cast<int32>(Native.size()), Tr.PositionsCm.Num());
				}
				else
					for (int32 I = 0; I < Tr.PositionsCm.Num(); ++I)
						GDrift = std::max({GDrift, (ToSolverM(Tr.PositionsCm[I]) - Native.pos[I]).Length(),
						                   (ToSolverM(Tr.VelocitiesCmS[I]) - Native.vel[I]).Length()});
			}

			const BR::Vec3 Origin = ToSolverM(In.MuzzleCm);
			const BR::Vec3 D0 = AxesToSolver(In.Direction).Normalized();
			double NearE = 0, FarMm = 0, FarPct = 0, FarR = 0, DtMax = 0, DvMax = 0;
			for (const TSharedPtr<FJsonValue>& SmpV : R.GetArrayField(TEXT("samples")))
			{
				if (SmpV->IsNull())
					continue;
				const FJsonArr& Smp = SmpV->AsArray();
				const double Rng = Num(Smp, 0);
				FBallisticRangeSample Q;
				if (!UBallisticsSubsystem::SampleAtRange(Tr, Rng, Q))
				{
					bOk = false;
					Why += FString::Printf(TEXT(" missing@%d"), int32(Rng));
					continue;
				}
				++NSamples;
				const BR::Vec3 QPos = ToSolverM(Q.PositionCm), QVel = ToSolverM(Q.VelocityCmS);
				const double E = std::max(std::abs(QPos.x - Num(Smp, 2)), std::abs(QPos.y - Num(Smp, 3)));
				const double Lk = Rng / -D0.z;
				const double Defl = std::hypot(Num(Smp, 2) - (Origin.x + D0.x * Lk), Num(Smp, 3) - (Origin.y + D0.y * Lk));
				if (E > TolPos(Rng, Defl)) { bOk = false; Why += FString::Printf(TEXT(" pos@%d"), int32(Rng)); }
				const double Et = std::abs(Q.TimeS - Num(Smp, 1));
				const double Ev = (QVel - BR::Vec3(Num(Smp, 5), Num(Smp, 6), Num(Smp, 7))).Length();
				const double TolT = Rng <= 1000.0 ? 2e-5 : std::max(2e-5, 5e-4 * Num(Smp, 1));
				const double TolV = Rng <= 1000.0 ? 0.01 : std::max(0.01, 5e-4 * Num(Smp, 8));
				if (Et > TolT) { bOk = false; Why += FString::Printf(TEXT(" tof@%d"), int32(Rng)); }
				if (Ev > TolV) { bOk = false; Why += FString::Printf(TEXT(" v@%d"), int32(Rng)); }
				if (std::abs(Q.SpeedMs - Num(Smp, 8)) > TolV) { bOk = false; Why += FString::Printf(TEXT(" speed@%d"), int32(Rng)); }
				const double Em = std::abs(Q.Mach - Num(Smp, 9));
				if (Em > 1e-4) { bOk = false; Why += FString::Printf(TEXT(" mach@%d"), int32(Rng)); }
				GMach = std::max(GMach, Em);
				DtMax = std::max(DtMax, Et);
				DvMax = std::max(DvMax, Ev);
				if (Rng <= 1000.0)
					NearE = std::max(NearE, E);
				if (Rng >= FarR)
				{
					FarR = Rng;
					FarMm = E * 1000.0;
					FarPct = 100.0 * E / std::max(Defl, 1e-9);
				}
			}

			// end point / reason / components
			const FJsonArr& EndRef = R.GetArrayField(TEXT("end_cmp"));
			const BR::Vec3 EndP = ToSolverM(Tr.ImpactPointCm);
			if (R.GetStringField(TEXT("end_reason")) != JsReason(Tr.EndReason))
			{
				bOk = false;
				Why += FString::Printf(TEXT(" reason(%s vs %s)"), JsReason(Tr.EndReason), *R.GetStringField(TEXT("end_reason")));
			}
			const double REnd = Origin.z - EndP.z;
			const double EEnd = (EndP - BR::Vec3(Num(EndRef, 1), Num(EndRef, 2), Num(EndRef, 3))).Length();
			GEnd = std::max(GEnd, EEnd);
			if (EEnd > TolPos(REnd, std::abs(REnd * 0.05)) + 2e-4) { bOk = false; Why += FString::Printf(TEXT(" endpos(%.3f mm)"), EEnd * 1000.0); }
			if (std::abs(Tr.ImpactTimeS - Num(EndRef, 0)) > std::max(2e-5, 5e-4 * Num(EndRef, 0))) { bOk = false; Why += TEXT(" tof_end"); }
			if (std::abs(Tr.PositionsCm.Num() - static_cast<int32>(R.GetNumberField(TEXT("n_points")))) > 1) { bOk = false; Why += TEXT(" npts"); }
			const double RefSg = R.GetNumberField(TEXT("sg"));
			if (std::abs(Tr.StabilitySg - RefSg) > 1e-12 * RefSg) { bOk = false; Why += TEXT(" sg"); }
			if (Tr.bStable != R.GetBoolField(TEXT("stable"))) { bOk = false; Why += TEXT(" stable"); }
			const FJsonObject& Rc = *R.GetObjectField(TEXT("components"));
			const BR::Vec3 CorRef = V3(Rc.GetArrayField(TEXT("coriolis_m")));
			const double ECor = (ToSolverM(Tr.CoriolisCm) - CorRef).Length();
			// JS's max_time end point is 0.5 ms later than ours: scale its Litz offset (∝ t^1.83) to our end time
			const BR::Vec3 SdRef = V3(Rc.GetArrayField(TEXT("spin_drift_m"))) * std::pow(Tr.ImpactTimeS / R.GetNumberField(TEXT("tof_s")), 1.83);
			const double ESd = (ToSolverM(Tr.SpinDriftCm) - SdRef).Length();
			if (ECor > std::max(5e-5, 0.01 * CorRef.Length())) { bOk = false; Why += TEXT(" coriolis"); }
			if (ESd > 1e-4) { bOk = false; Why += TEXT(" spin"); }
			const FJsonArr& Aj = Rc.GetArrayField(TEXT("aero_jump_rad"));
			const double Rh = Num(Aj, 0), Rv = Num(Aj, 1);
			if (std::abs(Tr.AeroJumpHorizontalRad - Rh) > 1e-12 * std::abs(Rh) + 1e-15
			    || std::abs(Tr.AeroJumpVerticalRad - Rv) > 1e-12 * std::abs(Rv) + 1e-15)
			{
				bOk = false;
				Why += TEXT(" jump");
			}
			GJump = std::max({GJump, std::abs(Tr.AeroJumpHorizontalRad - Rh) / std::max(std::abs(Rh), 1e-300),
			                  std::abs(Tr.AeroJumpVerticalRad - Rv) / std::max(std::abs(Rv), 1e-300)});
			GNear = std::max(GNear, NearE);
			GFarPct = std::max(GFarPct, FarPct);
			GT = std::max(GT, DtMax);
			GV = std::max(GV, DvMax);
			GCor = std::max(GCor, ECor);
			GSd = std::max(GSd, ESd);
			if (!bOk)
			{
				++NBad;
				BadIds += TEXT(" ") + Id;
			}
			UE_LOG(LogTemp, Log, TEXT("%-34s %6d %-12s | near %8.4f mm  far %8.4f mm (%.5f %% @%d m) | dTOF %7.3f us  dv %7.3f mm/s | dcor %.4f mm  dsd %.4f mm | %s%s"),
			       *Id.Left(34), Tr.PositionsCm.Num(), JsReason(Tr.EndReason), NearE * 1000.0, FarMm, FarPct, int32(FarR), DtMax * 1e6,
			       DvMax * 1000.0, ECor * 1000.0, ESd * 1000.0, bOk ? TEXT("ok") : TEXT("FAIL"), *Why);
		}
		Check(FString::Printf(TEXT("trajectory parity via subsystem: %d shots, %d range samples"), Shots.Num(), NSamples), NBad == 0,
		      FString::Printf(TEXT("%d failing%s; worst <=1000 m %.4f mm, worst far %.5f %% of deflection, dTOF %.2f us, dv %.2f mm/s, "
		                           "dcoriolis %.4f mm, dspin %.4f mm, dMach %.2e, jump rel %.2e, end point %.4f mm"),
		                      NBad, *BadIds, GNear * 1000.0, GFarPct, GT * 1e6, GV * 1000.0, GCor * 1000.0, GSd * 1000.0, GMach, GJump, GEnd * 1000.0));
		Check(TEXT("subsystem path = bare solver (Unreal cm round trip only, <= 1 um and 1 um/s)"), GDrift <= 1e-6,
		      FString::Printf(TEXT("max |dpos|,|dvel| = %.3e m"), GDrift));
	}

	// ─── Zero angles ──────────────────────────────────────────────────────────────────────────────────────────────
	{
		const FJsonArr& Zeros = Ref->GetArrayField(TEXT("zeros"));
		double Worst = 0;
		FString WorstId, Why;
		int32 Bad = 0;
		for (const TSharedPtr<FJsonValue>& ZV : Zeros)
		{
			const FJsonObject& Z = *ZV->AsObject();
			const FUEInputs In = ToUEInputs(*Z.GetObjectField(TEXT("params")));
			const double Th = Sub->SolveProjectileZeroAngle(In.Projectile, In.Environment, Z.GetNumberField(TEXT("zero_range_m")),
			                                                Z.GetNumberField(TEXT("sight_height_m")));
			const double E = std::abs(Th - Z.GetNumberField(TEXT("theta")));
			if (E > Worst) { Worst = E; WorstId = Z.GetStringField(TEXT("id")); }
			if (E > 1e-6 || !In.Error.IsEmpty()) { ++Bad; Why += TEXT(" ") + Z.GetStringField(TEXT("id")) + In.Error; }
		}
		Check(FString::Printf(TEXT("zero angles via subsystem: %d cases within 1 urad"), Zeros.Num()), Bad == 0,
		      FString::Printf(TEXT("max |dtheta| = %.4f urad (%s)%s"), Worst * 1e6, *WorstId, *Why));
	}

	// ─── Dope tables ──────────────────────────────────────────────────────────────────────────────────────────────
	{
		const FJsonArr& Dopes = Ref->GetArrayField(TEXT("dopes"));
		int32 Bad = 0, NRows = 0;
		double WNear = 0, WFar = 0, WAng = 0;
		FString Why;
		for (const TSharedPtr<FJsonValue>& DV : Dopes)
		{
			const FJsonObject& D = *DV->AsObject();
			const FUEInputs In = ToUEInputs(*D.GetObjectField(TEXT("params")));
			TArray<double> Ranges;
			for (const TSharedPtr<FJsonValue>& RV : D.GetArrayField(TEXT("ranges")))
				Ranges.Add(RV->AsNumber());
			const double Zr = D.GetNumberField(TEXT("zero_range_m")), Sh = D.GetNumberField(TEXT("sight_height_m"));
			const TArray<FBallisticDopeRow> Rows = In.WindField
				? Sub->ProjectileDopeTableInWindField(In.Projectile, In.Environment, Ranges, Zr, Sh, In.WindField)
				: Sub->ProjectileDopeTable(In.Projectile, In.Environment, Ranges, Zr, Sh);
			const FJsonArr& RefRows = D.GetArrayField(TEXT("rows"));
			bool bOk = Rows.Num() == RefRows.Num() && In.Error.IsEmpty();
			for (int32 I = 0; I < Rows.Num() && bOk; ++I)
			{
				const FBallisticDopeRow& G = Rows[I];
				const FJsonObject& J = *RefRows[I]->AsObject();
				const double Rng = J.GetNumberField(TEXT("range_m"));
				++NRows;
				if (G.RangeM != Rng)
					bOk = false;
				const TSharedPtr<FJsonValue> JDrop = J.Values.FindRef(TEXT("drop_m"));
				if (!JDrop || JDrop->IsNull())
				{
					if (!std::isnan(G.DropM))
						bOk = false;
					continue;
				}
				const double Jd = J.GetNumberField(TEXT("drop_m")), Jw = J.GetNumberField(TEXT("wind_m"));
				const double Ed = std::abs(G.DropM - Jd), Ew = std::abs(G.WindM - Jw);
				const double TolD = Rng <= 1000.0 ? 0.001 : std::max(0.001, 0.005 * std::abs(Jd));
				const double TolW = Rng <= 1000.0 ? 0.001 : std::max(0.001, 0.005 * std::max(std::abs(Jw), std::abs(Jd) * 0.05));
				if (Ed > TolD || Ew > TolW)
					bOk = false;
				const double Jt = J.GetNumberField(TEXT("tof_s")), Jv = J.GetNumberField(TEXT("velocity_ms"));
				if (std::abs(G.TimeOfFlightS - Jt) > (Rng <= 1000.0 ? 2e-5 : 5e-4 * Jt))
					bOk = false;
				if (std::abs(G.VelocityMs - Jv) > (Rng <= 1000.0 ? 0.01 : 5e-4 * Jv))
					bOk = false;
				// MOA/MRAD: the solver's angular dope, 0.001 MRAD / 0.0034 MOA ≈ 1 mm at 1000 m
				const double EAng = std::max({std::abs(G.DropMRAD - J.GetNumberField(TEXT("drop_mrad"))),
				                              std::abs(G.WindMRAD - J.GetNumberField(TEXT("wind_mrad"))),
				                              std::abs(G.DropMOA - J.GetNumberField(TEXT("drop_moa"))) * BR::MOA * 1000.0,
				                              std::abs(G.WindMOA - J.GetNumberField(TEXT("wind_moa"))) * BR::MOA * 1000.0});
				if (EAng > std::max(1e-3, 0.005 * std::abs(J.GetNumberField(TEXT("drop_mrad")))))
					bOk = false;
				WAng = std::max(WAng, EAng);
				if (Rng <= 1000.0)
					WNear = std::max({WNear, Ed, Ew});
				else
					WFar = std::max(WFar, Ed / std::abs(Jd));
			}
			if (!bOk)
			{
				++Bad;
				Why += TEXT(" ") + D.GetStringField(TEXT("id")) + In.Error;
			}
		}
		Check(FString::Printf(TEXT("dope tables via subsystem: %d tables, %d rows (m, MRAD, MOA, TOF, velocity)"), Dopes.Num(), NRows), Bad == 0,
		      FString::Printf(TEXT("worst <=1000 m %.4f mm, worst far drop %.5f %%, worst angle %.2e MRAD%s"), WNear * 1000.0, WFar * 100.0, WAng, *Why));
	}

	AddInfo(FString::Printf(TEXT("BallisticsParity: %d passed, %d failed"), Pass, Fail));
	UE_LOG(LogTemp, Display, TEXT("BallisticsParity: %d passed, %d failed"), Pass, Fail);
	return Fail == 0;
}

#endif // WITH_DEV_AUTOMATION_TESTS
