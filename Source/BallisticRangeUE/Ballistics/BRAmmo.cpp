// BRAmmo.cpp — see BRAmmo.h. Published data per cartridge (sources in the comments; BC values are the manufacturers'
// published ones, drag model as published; a value that is an estimate says so).
#include "BRAmmo.h"

#include "BallisticsSubsystem.h"

namespace
{
constexpr double kGr = 6.479891e-5;   // kg per grain

FBRAmmoDef Make(const TCHAR* Id, const TCHAR* Cal, const TCHAR* Name, const TCHAR* Short, const TCHAR* Desc, double Grains, double MassKgOverride, double DiaM,
                double LenM, double Bc, EBallisticDragModel Drag, double MvRef, double RefBarrel, double Slope)
{
	FBRAmmoDef A;
	A.Id = Id;
	A.CaliberId = Cal;
	A.Name = Name;
	A.ShortName = Short;
	A.Description = Desc;
	A.MassKg = MassKgOverride > 0.0 ? MassKgOverride : Grains * kGr;
	A.DiameterM = DiaM;
	A.LengthM = LenM;
	A.BC = Bc;
	A.Drag = Drag;
	A.MvRefMs = MvRef;
	A.RefBarrelM = RefBarrel;
	A.MvSlopeMsPerM = Slope;
	return A;
}

const TArray<FBRAmmoDef>& Table()
{
	static const TArray<FBRAmmoDef> T = []
	{
		using E = EBallisticDragModel;
		TArray<FBRAmmoDef> V;
		// 9x19: reference barrel 114 mm (the P17's 4.5"). Velocity gain ~8-10 fps per inch of barrel (SAAMI / Federal
		// barrel-length tests, 9 mm Parabellum) = ~100 m/s per metre.
		// FMJ 124 gr: G1 0.150 (BR::kCalibers 9x19, Hornady / Speer 124 gr FMJ-RN ~0.15), MV = the gun table's 360 m/s.
		V.Add(Make(TEXT("9x19_fmj124"), TEXT("9x19"), TEXT("9x19 mm FMJ 124 gr"), TEXT("FMJ 124 gr"),
		           TEXT("Full metal jacket ball: deep, straight, tumbles late; the range standard."),
		           124, 0.008035, 0.00902, 0.0155, 0.150, E::G1, 360.0, 0.114, 100.0));
		// JHP 147 gr: G1 ~0.17 (Speer Gold Dot / Federal HST 147 gr published 0.16-0.18, estimate within that band), MV ~1000 fps
		// = 305 m/s from a 4" duty barrel (Federal HST 147 gr 9 mm: 980-1000 fps), Gaylord et al. 2013 impact 302 m/s.
		V.Add(Make(TEXT("9x19_jhp147"), TEXT("9x19"), TEXT("9x19 mm JHP 147 gr"), TEXT("JHP 147 gr"),
		           TEXT("Subsonic duty hollow point: slower, heavier, expands in tissue. Energy and drop differ from ball."),
		           147, 0.009525, 0.00902, 0.0165, 0.175, E::G1, 305.0, 0.114, 80.0));
		// 5.56 M855 62 gr: G7 0.151 (BR::kCalibers; Litz measured ~0.15 G7), MV 905 m/s at 16" (gun table) ~ M4/M16 3,000 fps
		// class; ~25-30 fps per inch of barrel = ~300 m/s per metre.
		V.Add(Make(TEXT("556_m855"), TEXT("556"), TEXT("5.56x45 mm M855 62 gr"), TEXT("M855 62 gr"),
		           TEXT("NATO green-tip, steel penetrator: flatter at range, fragments above ~800 m/s in tissue."),
		           62, 0.004018, 0.0057, 0.0230, 0.151, E::G7, 905.0, 0.406, 300.0));
		// 5.56 M193 55 gr FMJ-BT: G1 0.243 (Sierra / Hornady 55 gr FMJBT published G1 0.243), 3,240 fps from the 20" M16A1
		// test barrel (Hornady, Federal XM193) minus ~4" x 27 fps/in = ~3,130 fps = 950 m/s at 16".
		V.Add(Make(TEXT("556_m193"), TEXT("556"), TEXT("5.56x45 mm M193 55 gr"), TEXT("M193 55 gr"),
		           TEXT("Original M16 ball: lighter and faster than M855 but sheds speed sooner (G1 drag), yaws and breaks at the cannelure."),
		           55, 0.003564, 0.0057, 0.0190, 0.243, E::G1, 950.0, 0.406, 330.0));
		// .308 175 gr SMK HPBT: G7 0.243 (BR::kCalibers; Sierra published G1 0.505 / G7 ~0.26, Litz 0.243), MV 792 m/s at 24" (gun table).
		V.Add(Make(TEXT("308_smk175"), TEXT("308"), TEXT(".308 Win Sierra MatchKing 175 gr HPBT"), TEXT("SMK 175 gr"),
		           TEXT("Match hollow-point boat-tail: the long-range load, very low drag."),
		           175, 0.01134, 0.00782, 0.0315, 0.243, E::G7, 792.0, 0.610, 200.0));
		// .50 BMG A-MAX 750 gr: G1 1.050 (BR::kCalibers, Hornady), MV 860 m/s at 29" (gun table).
		V.Add(Make(TEXT("50bmg_amax750"), TEXT("50bmg"), TEXT(".50 BMG Hornady A-MAX 750 gr"), TEXT("A-MAX 750 gr"),
		           TEXT("Polymer-tip match bullet: the highest BC of the set, expands and fragments in tissue."),
		           750, 0.0486, 0.01295, 0.0617, 1.050, E::G1, 860.0, 0.737, 120.0));
		// .50 BMG M33 ball 647 gr: G1 ~0.62 (published M33 ball G1 0.62-0.67, Applied Ballistics / Hornady military ball; estimate),
		// ~2,850 fps (869 m/s) from the M82's 29" barrel (Barrett lists ~2,750-2,900 fps for M33 ball by barrel); a lighter, shorter
		// FMJ-BT than the A-MAX: faster at the muzzle, much more drag. Length 58 mm (TM 43-0001-27).
		V.Add(Make(TEXT("50bmg_m33"), TEXT("50bmg"), TEXT(".50 BMG M33 ball 647 gr"), TEXT("M33 ball 647 gr"),
		           TEXT("US military ball: heavy steel-cored FMJ-BT, cheap and rugged, much more drag than a match bullet."),
		           647, 0.0419, 0.01295, 0.0583, 0.62, E::G1, 869.0, 0.737, 120.0));
		return V;
	}();
	return T;
}
}

namespace BRAmmo
{
const TArray<FBRAmmoDef>& All() { return Table(); }

const FBRAmmoDef* Find(FName Id)
{
	if (Id.IsNone())
	{
		return nullptr;
	}
	return Table().FindByPredicate([Id](const FBRAmmoDef& A) { return A.Id == Id; });
}

FName DefaultFor(FName GunId)
{
	FBallisticGunInfo G;
	if (!UBallisticsSubsystem::FindGun(GunId, G))
	{
		return NAME_None;
	}
	const FString C = G.CaliberId.ToString();
	return C == TEXT("9x19") ? FName("9x19_fmj124") : C == TEXT("556") ? FName("556_m855") : C == TEXT("308") ? FName("308_smk175") : C == TEXT("50bmg") ? FName("50bmg_amax750") : NAME_None;
}

TArray<FName> ForGun(FName GunId)
{
	TArray<FName> Out;
	FBallisticGunInfo G;
	if (!UBallisticsSubsystem::FindGun(GunId, G))
	{
		return Out;
	}
	const FName Def = DefaultFor(GunId);
	if (!Def.IsNone())
	{
		Out.Add(Def);
	}
	for (const FBRAmmoDef& A : Table())
	{
		if (A.CaliberId == G.CaliberId && A.Id != Def)
		{
			Out.Add(A.Id);
		}
	}
	return Out;
}

bool MakeProjectile(FName GunId, FName AmmoId, double TemperatureC, FBallisticProjectile& Out)
{
	if (!UBallisticsSubsystem::MakeGunProjectile(GunId, TemperatureC, Out))
	{
		return false;
	}
	const FBRAmmoDef* A = Find(AmmoId);
	FBallisticGunInfo G;
	if (!A || AmmoId == DefaultFor(GunId) || !UBallisticsSubsystem::FindGun(GunId, G) || A->CaliberId != G.CaliberId)
	{
		return true;   // the gun's own load
	}
	const double TempDelta = Out.MuzzleVelocityMs - G.MuzzleVelocityMs;   // MakeGunProjectile's temperature correction
	Out.MassKg = A->MassKg;
	Out.DiameterM = A->DiameterM;
	Out.LengthM = A->LengthM;
	Out.BC = A->BC;
	Out.DragModel = A->Drag;
	Out.MuzzleVelocityMs = A->MvRefMs + A->MvSlopeMsPerM * (G.BarrelLengthM - A->RefBarrelM) + TempDelta;
	return true;
}

bool BulletDims(FName GunId, FName AmmoId, double& MassKg, double& DiameterM)
{
	FBallisticProjectile P;
	if (!MakeProjectile(GunId, AmmoId, 15.0, P))
	{
		return false;
	}
	MassKg = P.MassKg;
	DiameterM = P.DiameterM;
	return true;
}

double MuzzleVelocity(FName GunId, FName AmmoId)
{
	FBallisticProjectile P;
	return MakeProjectile(GunId, AmmoId, 15.0, P) ? P.MuzzleVelocityMs : 0.0;
}
}
