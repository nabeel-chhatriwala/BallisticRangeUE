// BallisticsSubsystem.cpp — see BallisticsSubsystem.h. All Unreal ↔ solver conversion goes through BallisticsCoordinates.h.

#include "BallisticsSubsystem.h"

#include "BallisticsCoordinates.h"
#include "GunData.h" // Source/BallisticCore

#include <cmath>
#include <vector>

namespace
{
const BR::Gun* FindNativeGun(FName Id)
{
	for (const BR::Gun& G : BR::kGuns)
		if (Id == FName(G.id))
			return &G;
	return nullptr;
}

const BR::Caliber* FindNativeCaliber(FName Id)
{
	for (const BR::Caliber& C : BR::kCalibers)
		if (Id == FName(C.id))
			return &C;
	return nullptr;
}

FBallisticCaliberInfo ToInfo(const BR::Caliber& C)
{
	FBallisticCaliberInfo I;
	I.Id = FName(C.id);
	I.Name = UTF8_TO_TCHAR(C.name);
	I.BulletName = UTF8_TO_TCHAR(C.bullet_name);
	I.MassKg = C.mass_kg;
	I.DiameterM = C.diameter_m;
	I.LengthM = C.length_m;
	I.BC = C.bc;
	I.DragModel = BallisticsCoords::ToUE(C.drag_model);
	I.CaseLengthM = C.case_length_m;
	I.OverallLengthM = C.oal_m;
	I.RimDiameterM = C.rim_dia_m;
	I.BaseDiameterM = C.base_dia_m;
	I.NeckDiameterM = C.neck_dia_m;
	I.ShoulderDiameterM = C.shoulder_dia_m;
	I.BulletStyle = FName(C.bullet_style);
	I.PowderKg = C.powder_kg;
	return I;
}

FBallisticGunInfo ToInfo(const BR::Gun& G)
{
	FBallisticGunInfo I;
	I.Id = FName(G.id);
	I.Name = UTF8_TO_TCHAR(G.name);
	I.ShortName = UTF8_TO_TCHAR(G.short_name);
	I.CaliberId = FName(G.caliber);
	I.Mechanism = FName(G.mechanism);
	I.BarrelLengthM = G.barrel_length_m;
	I.TwistM = G.twist_m;
	I.bLeftHandTwist = G.twist_dir == -1;
	I.MagCapacity = G.mag_capacity;
	I.MassKg = G.mass_kg;
	I.SightHeightM = G.sight_height_m;
	I.ZeroRangeM = G.zero_range_m;
	I.bHasOptic = G.optic != nullptr;
	if (G.optic)
	{
		I.Optic.Name = UTF8_TO_TCHAR(G.optic->name);
		I.Optic.MinMagnification = G.optic->min_mag;
		I.Optic.MaxMagnification = G.optic->max_mag;
		I.Optic.ClickMRAD = G.optic->click_mrad;
		I.Optic.Reticle = UTF8_TO_TCHAR(G.optic->reticle);
		I.Optic.bFirstFocalPlane = G.optic->ffp;
		I.Optic.TrueFovDegAtMinMag = G.optic->true_fov_deg_at_min;
	}
	I.MuzzleVelocityMs = G.muzzle_velocity_ms;
	I.MvTempSensMsPerC = G.mv_temp_sens_ms_per_c;
	I.RateLimitS = G.rate_limit_s;
	I.Description = UTF8_TO_TCHAR(G.description);
	return I;
}

// Impact relative to the bore line, in the solver frame: range along the shot's horizontal heading, drop below and
// wind to the right of the bore line at that range (same sign conventions as BR::DopeRow).
void FillImpact(const BR::ShotParams& P, const BR::ShotResult& R, FBallisticShotResult& Out)
{
	if (R.size() == 0)
		return;
	const std::size_t Last = R.size() - 1;
	const BR::Vec3& End = R.pos[Last];
	const BR::Vec3& EndV = R.vel[Last];
	Out.ImpactPointCm = BallisticsCoords::ToUECm(End);
	Out.ImpactTimeS = R.t[Last];
	Out.ImpactVelocityCmS = BallisticsCoords::ToUECm(EndV);
	Out.ImpactSpeedMs = EndV.Length();
	Out.ImpactEnergyJ = R.energy[Last];
	Out.ImpactMach = R.mach[Last];

	const BR::Vec3 D = P.direction.Normalized();
	const BR::Vec3 H = BR::Vec3(D.x, 0.0, D.z).Normalized(); // horizontal heading
	const double CosEl = D.Dot(H);
	const BR::Vec3 Rel = End - R.origin;
	const double Range = Rel.Dot(H);
	Out.ImpactRangeM = Range;
	if (H.LengthSquared() == 0.0 || CosEl <= 0.0 || Range <= 0.0)
		return; // vertical shot or no downrange travel: dope undefined, left at 0
	const BR::Vec3 Off = Rel - D * (Range / CosEl);
	const BR::Vec3 Right(-H.z, 0.0, H.x);
	Out.DropM = -Off.y;
	Out.WindM = Off.Dot(Right);
	const double DropRad = std::atan2(Out.DropM, Range);
	const double WindRad = std::atan2(Out.WindM, Range);
	Out.DropMRAD = DropRad * 1000.0;
	Out.DropMOA = DropRad / BR::MOA;
	Out.WindMRAD = WindRad * 1000.0;
	Out.WindMOA = WindRad / BR::MOA;
}

FBallisticShotResult RunShot(const BR::ShotParams& P)
{
	const BR::ShotResult R = BR::SimulateShot(P);
	FBallisticShotResult Out;
	BallisticsCoords::ToUETrajectory(R, Out);
	FillImpact(P, R, Out);
	return Out;
}

// Zero/dope inputs: the projectile and environment (origin, direction and limits are not used by the solver here).
BR::ShotParams ZeroParams(const FBallisticProjectile& Projectile, const FBallisticEnvironment& Environment)
{
	return BallisticsCoords::MakeShotParams(Projectile, FVector::ZeroVector, FVector::ForwardVector, Environment,
	                                        FBallisticShotLimits());
}

TArray<FBallisticDopeRow> RunDope(const BR::ShotParams& P, const TArray<double>& RangesM, double ZeroRangeM, double SightHeightM)
{
	const std::vector<double> Ranges(RangesM.GetData(), RangesM.GetData() + RangesM.Num());
	const std::vector<BR::DopeRow> Rows = BR::DopeTable(P, ZeroRangeM, SightHeightM, Ranges);
	TArray<FBallisticDopeRow> Out;
	Out.Reserve(static_cast<int32>(Rows.size()));
	for (const BR::DopeRow& Row : Rows)
		Out.Add(BallisticsCoords::ToUE(Row));
	return Out;
}
} // namespace

void UBallisticsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	BR::WarmUp();
}

bool UBallisticsSubsystem::SimulateGunShot(FName GunId, FVector MuzzleCm, FVector Direction, const FBallisticEnvironment& Environment,
                                           const FBallisticShotLimits& Limits, FBallisticShotResult& Result)
{
	FBallisticProjectile Projectile;
	if (!MakeGunProjectile(GunId, Environment.TemperatureC, Projectile))
	{
		Result = FBallisticShotResult();
		return false;
	}
	Result = SimulateProjectileShot(Projectile, MuzzleCm, Direction, Environment, Limits);
	return true;
}

FBallisticShotResult UBallisticsSubsystem::SimulateProjectileShot(const FBallisticProjectile& Projectile, FVector MuzzleCm,
                                                                  FVector Direction, const FBallisticEnvironment& Environment,
                                                                  const FBallisticShotLimits& Limits)
{
	return RunShot(BallisticsCoords::MakeShotParams(Projectile, MuzzleCm, Direction, Environment, Limits));
}

FBallisticShotResult UBallisticsSubsystem::SimulateProjectileShotInWindField(const FBallisticProjectile& Projectile, FVector MuzzleCm,
                                                                             FVector Direction, const FBallisticEnvironment& Environment,
                                                                             const FBallisticShotLimits& Limits,
                                                                             const FBallisticWindField& WindField)
{
	BR::ShotParams P = BallisticsCoords::MakeShotParams(Projectile, MuzzleCm, Direction, Environment, Limits);
	P.wind_at = BallisticsCoords::ToSolverWind(WindField);
	return RunShot(P);
}

bool UBallisticsSubsystem::SampleAtRange(const FBallisticShotResult& Shot, double RangeM, FBallisticRangeSample& Sample)
{
	const std::optional<BR::RangeSample> S = BR::SampleAtRange(BallisticsCoords::ToSolverTrajectory(Shot), RangeM);
	Sample = S ? BallisticsCoords::ToUE(*S) : FBallisticRangeSample();
	return S.has_value();
}

bool UBallisticsSubsystem::SolveGunZeroAngle(FName GunId, const FBallisticEnvironment& Environment, double& ElevationRad,
                                             double ZeroRangeM, double SightHeightM)
{
	ElevationRad = 0.0;
	const BR::Gun* G = FindNativeGun(GunId);
	FBallisticProjectile Projectile;
	if (!G || !MakeGunProjectile(GunId, Environment.TemperatureC, Projectile))
		return false;
	ElevationRad = SolveProjectileZeroAngle(Projectile, Environment, ZeroRangeM > 0.0 ? ZeroRangeM : G->zero_range_m,
	                                        SightHeightM >= 0.0 ? SightHeightM : G->sight_height_m);
	return true;
}

double UBallisticsSubsystem::SolveProjectileZeroAngle(const FBallisticProjectile& Projectile, const FBallisticEnvironment& Environment,
                                                      double ZeroRangeM, double SightHeightM)
{
	return BR::SolveZeroAngle(ZeroParams(Projectile, Environment), ZeroRangeM, SightHeightM);
}

bool UBallisticsSubsystem::GunDopeTable(FName GunId, const FBallisticEnvironment& Environment, const TArray<double>& RangesM,
                                        TArray<FBallisticDopeRow>& Rows, double ZeroRangeM, double SightHeightM)
{
	Rows.Reset();
	const BR::Gun* G = FindNativeGun(GunId);
	FBallisticProjectile Projectile;
	if (!G || !MakeGunProjectile(GunId, Environment.TemperatureC, Projectile))
		return false;
	Rows = ProjectileDopeTable(Projectile, Environment, RangesM, ZeroRangeM > 0.0 ? ZeroRangeM : G->zero_range_m,
	                           SightHeightM >= 0.0 ? SightHeightM : G->sight_height_m);
	return true;
}

TArray<FBallisticDopeRow> UBallisticsSubsystem::ProjectileDopeTable(const FBallisticProjectile& Projectile,
                                                                    const FBallisticEnvironment& Environment,
                                                                    const TArray<double>& RangesM, double ZeroRangeM,
                                                                    double SightHeightM)
{
	return RunDope(ZeroParams(Projectile, Environment), RangesM, ZeroRangeM, SightHeightM);
}

TArray<FBallisticDopeRow> UBallisticsSubsystem::ProjectileDopeTableInWindField(const FBallisticProjectile& Projectile,
                                                                               const FBallisticEnvironment& Environment,
                                                                               const TArray<double>& RangesM, double ZeroRangeM,
                                                                               double SightHeightM, const FBallisticWindField& WindField)
{
	BR::ShotParams P = ZeroParams(Projectile, Environment);
	P.wind_at = BallisticsCoords::ToSolverWind(WindField);
	return RunDope(P, RangesM, ZeroRangeM, SightHeightM);
}

TArray<FName> UBallisticsSubsystem::GetGunIds()
{
	TArray<FName> Ids;
	for (const BR::Gun& G : BR::kGuns)
		Ids.Add(FName(G.id));
	return Ids;
}

TArray<FBallisticGunInfo> UBallisticsSubsystem::GetAllGuns()
{
	TArray<FBallisticGunInfo> Guns;
	for (const BR::Gun& G : BR::kGuns)
		Guns.Add(ToInfo(G));
	return Guns;
}

bool UBallisticsSubsystem::FindGun(FName GunId, FBallisticGunInfo& Gun)
{
	const BR::Gun* G = FindNativeGun(GunId);
	Gun = G ? ToInfo(*G) : FBallisticGunInfo();
	return G != nullptr;
}

TArray<FBallisticCaliberInfo> UBallisticsSubsystem::GetAllCalibers()
{
	TArray<FBallisticCaliberInfo> Calibers;
	for (const BR::Caliber& C : BR::kCalibers)
		Calibers.Add(ToInfo(C));
	return Calibers;
}

bool UBallisticsSubsystem::FindCaliber(FName CaliberId, FBallisticCaliberInfo& Caliber)
{
	const BR::Caliber* C = FindNativeCaliber(CaliberId);
	Caliber = C ? ToInfo(*C) : FBallisticCaliberInfo();
	return C != nullptr;
}

bool UBallisticsSubsystem::MakeGunProjectile(FName GunId, double TemperatureC, FBallisticProjectile& Projectile)
{
	const BR::Gun* G = FindNativeGun(GunId);
	Projectile = G ? BallisticsCoords::ToUEProjectile(BR::MakeShotParams(*G, TemperatureC - BR::STD_TEMP_C)) : FBallisticProjectile();
	return G != nullptr;
}

FVector UBallisticsSubsystem::MakeWindFromDirection(double SpeedMs, double FromDeg)
{
	return BallisticsCoords::WindFromDirection(SpeedMs, FromDeg);
}
