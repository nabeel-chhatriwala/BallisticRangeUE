// Terminal ballistics for the destruction system (agent OPS). Penetrate() turns the bullet that reaches a surface
// (mass, diameter, speed from the ballistics solver) and the material thickness along the shot into: perforation yes/no,
// depth, residual speed, deposited energy and visible damage radii.
//
// DATA: every constant below is the CODE DEFAULT of a knob in Config/BRData/Materials/penetration.json (OPS file),
// keyed by material id ("pen.kLead", "pen.a", "dmg.petalLen", ...). base.json "strength" scales the archetype's
// reference material: steel K x sqrt(S), Poncelet a and b x S, concrete f'c x S. See FMaterialParams in BRMeshOps.h.
//
// MODELS (SI inside, cm / m/s at the interface)
// ─────────────────────────────────────────────
// Steel (SheetMetal reference = mild / 18-ga sheet steel, SteelPlate reference = through-hardened AR500): de Marre
//     V_bl = K * d^0.75 * T^0.7 / m^0.5          (d, T in dm, m in kg, V in m/s)
//   with K fitted to the reference points below, separately for deforming lead-core bullets (FMJ / HPBT / polymer-tip
//   match) and for M855 (62 gr with a steel penetrator, the only steel-cored bullet in the game: identified by its
//   5.7 mm / 4.0 g signature because FBRDestHit carries no construction field).
//     mild steel: K = 2700 lead core, 2200 steel core;   AR500: K = 4000 lead core, 3200 steel core
//     (base.json mild_steel = SteelPlate x strength 0.45 -> K x 0.67 = 2680 / 2150: the same mild-steel fit).
//   Residual speed: Lambert-Jonas  V_r = a * sqrt(V^2 - V_bl^2), a = 1 (petalling sheet) or m / (m + m_plug) (plugging).
// Concrete / Stone: modified NDRC formula (Kennedy 1976, "A review of procedures for the analysis and design of concrete
//   structures to resist missile impact effects", Nucl. Eng. Des. 37) for penetration depth x, perforation thickness e
//   and scabbing thickness, f'c = 30 MPa (concrete reference) / 100 MPa (rock reference). NDRC is fitted to hard
//   missiles; small-arms bullets also crater the front face, so x and e are scaled by 2.0 to match FM 3-06.11
//   (7.62 ball: 2 in of concrete; 5.56 stopped by a 2-in wall). Rear-face scabbing below 1.5 e.
// Wood, Glass, Ceramic, Plastic, Rubber, Soft (sand), Soil, Foliage: Poncelet resistance m dv/dx = -A (a + b v^2):
//     x = m / (2 b A) ln(1 + b V^2 / a),   v(T)^2 = (V^2 + a/b) exp(-2 b A T / m) - a/b
//   Sand / soil add the high-velocity break-up of small lead-core bullets as an effective area growth
//   A_eff = A (1 + c / sqrt(m_g) * max(0, V - 600) / 600), capped at 4 A (fitted to FM 3-06.11 Table 7-3, where 7.62
//   ball penetrates LESS sand at 25 m than at 200 m).
//     pine (Wood):    a = 2.26e7 Pa, b = 500 kg/m3      fitted to 9 mm (Box o' Truth) + 7.62 ball (FM 3-06.11 T7-3)
//     green wood:     a = 1.80e7 Pa, b = 560 kg/m3      (Foliage trunks / branches, wetter and softer)
//     glass:          a = 1.9e8 Pa,  b = 2500 kg/m3     9 mm stopped by ~25 mm of glass (UL 752 L1 needs ~30 mm laminate)
//     ceramic:        a = 1.5e8 Pa,  b = 2300 kg/m3     (earthenware / porcelain, not armour ceramic)
//     plastic:        a = 1.2e8 Pa,  b = 1000 kg/m3     (HDPE / PVC; polycarbonate is ~1.7x tougher)
//     rubber:         a = 6.0e7 Pa,  b = 1150 kg/m3     (tyre carcass)
//     Soft reference: a = 2.605e7, b = 139.5, c = 28.7  = sand / 2; base.json sandbag has strength 2.0 -> the sand fit
//                     a = 5.21e7, b = 279 (FM 3-06.11: 7.62 ball 5 in @25 m, 7 in @200 m, .50 ball 14 in @200 m)
//     soil:           a = 2.37e7, b = 127, c = 28.7     (sand / 2.2; FM 3-06.11: .50 ball 28 in packed earth vs 14 in sand)
//   Perforation thickness adds the rear break-out layer (glass / ceramic cone 2 d, wood splinter layer 1 cm, plastic 0.5 d).
//
// REFERENCE POINTS (RunPenetrationReferenceChecks, run by BR.MeshOps.Penetration; tolerances are generous because
// the sources give one shot / one range and our match bullets differ from military ball):
//   [FM]  FM 3-06.11 Combined Arms Operations in Urban Terrain (2002), ch. 7: Table 7-2 (5.56 vs structures, 25-100 m),
//         7-2c (barriers that stop 5.56 at < 50 m), Table 7-3 (7.62 ball: pine / sand / cinder block / concrete),
//         Table 7-5 (7.62 vs urban targets at 25 m), Table 7-6 (.50 ball at 35 m), 7-3b(3) (.50 vs sand / packed earth).
//   [BoT] The Box o' Truth #1 (pine boards 3/4 in): 9 mm stopped by the 9th board; "12 boards will not stop a .223".
//   [NIJ] NIJ 0101.06 Level III: 1/4 in AR500 plates stop 7.62 M80 at 847 m/s; Level III+ ratings exist because
//         M855 at 3100 fps defeats plain Level III steel.
//   [TGT] AR500 3/8 in rifle targets rated <= 3000 fps / 3500 ft-lb (Caldwell / Shoot Steel); 9 mm only paints them.
//   [BAR] Federal LE 9x19 barrier chart: service 9 mm FMJ / JHP do not defeat mild steel plate.
//   [CAR] FM 3-06.11 7-2c: a car body is penetrated by 5.56; any service bullet holes 0.8-1 mm body sheet.
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "Data/BRGameData.h"
#include "GunData.h"
#include "Misc/ScopeLock.h"

namespace BRMeshOpsPen
{
	struct FBullet
	{
		double M = 0.008;   // kg
		double D = 0.009;   // m
		double V = 0.0;     // m/s
		double E = 0.0;     // J
		bool bSteelCore = false;
	};

	static FBullet MakeBullet(const FBRDestHit& H)
	{
		FBullet B;
		B.M = H.MassKg > 1e-5f ? double(H.MassKg) : 0.008;
		B.D = H.DiameterM > 1e-4f ? double(H.DiameterM) : 0.009;
		B.V = H.SpeedMs > 0.f ? double(H.SpeedMs) : (H.EnergyJ > 0.f ? FMath::Sqrt(2.0 * H.EnergyJ / B.M) : 0.0);
		B.E = 0.5 * B.M * B.V * B.V;
		// M855 / SS109 signature (5.70 mm, 62 gr = 4.02 g): steel penetrator in front of the lead core.
		B.bSteelCore = (B.D > 0.0055 && B.D < 0.0059 && B.M > 0.0037 && B.M < 0.0043);
		return B;
	}

	static bool IsSteel(const BRMeshOps::FMaterialParams& P) { return P.Archetype == EBRDestMat::SteelPlate || P.Archetype == EBRDestMat::SheetMetal; }
	static bool IsConcrete(const BRMeshOps::FMaterialParams& P) { return P.Archetype == EBRDestMat::Concrete || P.Archetype == EBRDestMat::Stone; }

	// ── steel: de Marre ──
	static double SteelK(const BRMeshOps::FMaterialParams& P, const FBullet& B)
	{
		return (B.bSteelCore ? P.KCore : P.KLead) * FMath::Sqrt(FMath::Max(P.Strength, 0.01));
	}
	static double DeMarreLimitThicknessM(double K, const FBullet& B)
	{
		if (B.V <= 0.0 || K <= 0.0) return 0.0;
		const double Tdm = FMath::Pow(B.V * FMath::Sqrt(B.M) / (K * FMath::Pow(B.D * 10.0, 0.75)), 1.0 / 0.7);
		return Tdm * 0.1;
	}
	static double DeMarreLimitVelocity(double K, const FBullet& B, double Tm)
	{
		return K * FMath::Pow(B.D * 10.0, 0.75) * FMath::Pow(FMath::Max(Tm, 0.0) * 10.0, 0.7) / FMath::Sqrt(B.M);
	}

	// ── Poncelet media ──
	static double EffArea(const BRMeshOps::FMaterialParams& P, const FBullet& B)
	{
		const double A = UE_DOUBLE_PI * B.D * B.D * 0.25;
		if (P.PC <= 0.0) return A;
		const double Grow = 1.0 + P.PC / FMath::Sqrt(B.M * 1000.0) * FMath::Max(0.0, B.V - 600.0) / 600.0;
		return A * FMath::Min(Grow, 4.0);
	}
	static double Pa(const BRMeshOps::FMaterialParams& P) { return FMath::Max(1.0, P.PA * FMath::Max(P.Strength, 0.001)); }
	static double Pb(const BRMeshOps::FMaterialParams& P) { return FMath::Max(1e-3, P.PB * FMath::Max(P.Strength, 0.001)); }
	static double PonceletDepthM(const BRMeshOps::FMaterialParams& P, const FBullet& B)
	{
		const double A = EffArea(P, B), a = Pa(P), b = Pb(P);
		return B.M / (2.0 * b * A) * FMath::Loge(1.0 + b * B.V * B.V / a);
	}
	static double PonceletPerfThicknessM(const BRMeshOps::FMaterialParams& P, const FBullet& B)
	{
		return PonceletDepthM(P, B) + P.BreakoutD * B.D + P.BreakoutCm * 0.01;
	}
	static double PonceletResidual(const BRMeshOps::FMaterialParams& P, const FBullet& B, double Tm)
	{
		const double Teff = FMath::Max(0.0, Tm);   // the break-out layer still costs speed; it only lowers the perforation limit
		const double A = EffArea(P, B), a = Pa(P), b = Pb(P);
		const double AB = a / b;
		const double V2 = (B.V * B.V + AB) * FMath::Exp(-2.0 * b * A * Teff / B.M) - AB;
		return V2 > 0.0 ? FMath::Sqrt(V2) : 0.0;
	}

	// ── concrete / stone: modified NDRC (imperial units inside, as published) ──
	struct FNdrc { double X = 0, E = 0, Hs = 0; };   // metres
	static FNdrc Ndrc(const BRMeshOps::FMaterialParams& P, const FBullet& B)
	{
		const double FcPsi = FMath::Max(1.0, P.FcMPa * FMath::Max(P.Strength, 0.01)) * 145.0377;
		const double Mlb = B.M / 0.45359237, Din = B.D / 0.0254, Vfs = B.V / 0.3048;
		const double G = 3.8e-5 * P.NoseN * Mlb / (Din * FMath::Sqrt(FcPsi)) * FMath::Pow(Vfs / Din, 1.8);
		const double XD = G <= 1.0 ? 2.0 * FMath::Sqrt(G) : G + 1.0;
		const double ED = XD <= 1.35 ? 3.19 * XD - 0.718 * XD * XD : 1.32 + 1.24 * XD;
		FNdrc R;
		R.X = P.NdrcScale * XD * B.D;
		R.E = P.NdrcScale * ED * B.D;
		R.Hs = P.ScabFactor * R.E;
		return R;
	}

	/** Perforation (ballistic-limit) thickness in metres for a bullet state. */
	static double PerfThicknessM(const BRMeshOps::FMaterialParams& P, const FBullet& B)
	{
		if (IsSteel(P)) return DeMarreLimitThicknessM(SteelK(P, B), B);
		if (IsConcrete(P)) return Ndrc(P, B).E;
		return PonceletPerfThicknessM(P, B);
	}

	/** Ballistic limit velocity by bisection on the (monotonic) perforation thickness. */
	static double LimitVelocity(const BRMeshOps::FMaterialParams& P, const FBullet& B0, double Tm)
	{
		if (IsSteel(P)) return DeMarreLimitVelocity(SteelK(P, B0), B0, Tm);
		FBullet B = B0;
		double Lo = 0.0, Hi = 4000.0;
		for (int32 It = 0; It < 48; ++It)
		{
			B.V = 0.5 * (Lo + Hi);
			if (PerfThicknessM(P, B) >= Tm) Hi = B.V; else Lo = B.V;
		}
		return Hi;
	}
}

namespace BRMeshOps
{
	// ───────────────────────────── material parameters (code defaults + data) ─────────────────────────────

	FMaterialParams DefaultParams(EBRDestMat Mat)
	{
		FMaterialParams P;
		P.Archetype = Mat;
		switch (Mat)
		{
		case EBRDestMat::SteelPlate:
			P.DensityKgM3 = 7850; P.DefaultThicknessCm = 0.95; P.KLead = 4000; P.KCore = 3200;
			P.CraterIrregular = 0.12; break;
		case EBRDestMat::SheetMetal:
			P.DensityKgM3 = 7850; P.DefaultThicknessCm = 0.12; P.MaxShellCm = 1.5; P.KLead = 2700; P.KCore = 2200; break;
		case EBRDestMat::Wood:
			P.DensityKgM3 = 500; P.DefaultThicknessCm = 2.0; P.PA = 2.26e7; P.PB = 500; P.BreakoutCm = 1.0;
			P.CraterIrregular = 0.35; break;
		case EBRDestMat::Foliage:
			P.DensityKgM3 = 800; P.DefaultThicknessCm = 15.0; P.PA = 1.80e7; P.PB = 560; P.BreakoutCm = 1.0;
			P.SnapFraction = 0.65; P.CraterIrregular = 0.35; P.SplinterLen = 1.0; P.SplitJ = 4000; break;
		case EBRDestMat::Concrete:
			P.DensityKgM3 = 2300; P.DefaultThicknessCm = 20.0; P.FcMPa = 30; P.ResidualFactor = 0.8; break;
		case EBRDestMat::Stone:
			P.DensityKgM3 = 2650; P.DefaultThicknessCm = 30.0; P.FcMPa = 100; P.ResidualFactor = 0.8; P.ShatterEnergyJ = 8000;
			P.AggregateCm = 3.0; P.CellAmp = 0.45; P.CrackJ = 4000; P.ChunkReleaseJ = 9000; break;
		case EBRDestMat::Glass:
			P.DensityKgM3 = 2500; P.DefaultThicknessCm = 0.5; P.MaxShellCm = 4.0; P.PA = 1.9e8; P.PB = 2500; P.BreakoutD = 2.0;
			P.DishEnergyFrac = 0.0; P.DishMaxCm = 0.0; P.PetalLen = 0.0; P.Ragged = 0.3; P.Cracks = 7; P.CrackLen = 8.0; break;
		case EBRDestMat::Ceramic:
			P.DensityKgM3 = 2300; P.DefaultThicknessCm = 0.8; P.PA = 1.5e8; P.PB = 2300; P.BreakoutD = 2.0;
			P.DishEnergyFrac = 0.0; P.DishMaxCm = 0.0; P.PetalLen = 0.0; P.Ragged = 0.35; P.Cracks = 5; P.CrackLen = 5.0; break;
		case EBRDestMat::Plastic:
			P.DensityKgM3 = 950; P.DefaultThicknessCm = 0.4; P.MaxShellCm = 3.0; P.PA = 1.2e8; P.PB = 1000; P.BreakoutD = 0.5;
			P.PetalLen = 0.2; P.Ragged = 0.15; P.Cracks = 4; P.YieldMPa = 40; P.DishEnergyFrac = 0.0315; P.DishMaxCm = 1.2; break;
		case EBRDestMat::Rubber:
			P.DensityKgM3 = 1150; P.DefaultThicknessCm = 1.5; P.MaxShellCm = 5.0; P.PA = 6.0e7; P.PB = 1150;
			P.PetalLen = 0.0; P.Ragged = 0.15; P.DishEnergyFrac = 0.002; P.YieldMPa = 10; P.DishMaxCm = 0.3; break;
		case EBRDestMat::Soft:
			P.DensityKgM3 = 1600; P.DefaultThicknessCm = 0.3; P.PA = 2.605e7; P.PB = 139.5; P.PC = 28.7;
			P.PetalLen = 0.35; P.Ragged = 0.45; P.DishEnergyFrac = 0.01; P.YieldMPa = 5; P.DishMaxCm = 0.6; break;
		case EBRDestMat::Soil:
			P.DensityKgM3 = 1600; P.DefaultThicknessCm = 1000.0; P.PA = 5.21e7 / 2.2; P.PB = 279.0 / 2.2; P.PC = 28.7; break;
		}
		// wave 3 frag.* code defaults (CONTRACT "WAVE 3" / Materials/frag.json; values + sources there)
		switch (Mat)
		{
		case EBRDestMat::Glass:      P.FragDustCm = 0.6; P.FragPromoteCm = 1.5; P.FragCrushJPerKg = 500; P.FragBreakJPerKg = 100; break;
		case EBRDestMat::Ceramic:    P.FragDustCm = 0.8; P.FragPromoteCm = 2.0; P.FragCrushJPerKg = 1000; P.FragBreakJPerKg = 200; break;
		case EBRDestMat::Concrete:   P.FragDustCm = 1.5; P.FragPromoteCm = 3.0; P.FragCrushJPerKg = 1500; P.FragBreakJPerKg = 300; break;
		case EBRDestMat::Stone:      P.FragDustCm = 1.5; P.FragPromoteCm = 3.0; P.FragCrushJPerKg = 2500; P.FragBreakJPerKg = 500; break;
		case EBRDestMat::Wood: case EBRDestMat::Foliage: P.FragDustCm = 1.0; P.FragPromoteCm = 2.5; P.FragCrushJPerKg = 2500; P.FragBreakJPerKg = 800; break;
		case EBRDestMat::Soft:       P.FragDustCm = 2.0; P.FragPromoteCm = 4.0; P.FragCrushJPerKg = 500; break;
		case EBRDestMat::Soil:       P.FragDustCm = 1.5; P.FragPromoteCm = 3.0; P.FragCrushJPerKg = 20; break;
		case EBRDestMat::SteelPlate: P.FragDustCm = 0.5; P.FragPromoteCm = 2.0; P.FragCrushJPerKg = 1.0e6; P.bFragPulverize = false; break;
		case EBRDestMat::SheetMetal: P.FragDustCm = 0.5; P.FragPromoteCm = 2.5; P.FragCrushJPerKg = 1.0e6; P.bFragPulverize = false; break;
		case EBRDestMat::Rubber:     P.FragDustCm = 1.0; P.FragPromoteCm = 3.0; P.FragCrushJPerKg = 1.0e5; P.bFragPulverize = false; break;
		case EBRDestMat::Plastic:    P.FragDustCm = 0.8; P.FragPromoteCm = 2.0; P.FragCrushJPerKg = 4000; P.bFragPulverize = true; P.FragBreakJPerKg = 1500; break;
		}
		return P;
	}

	/** Reads every knob: material def first, then the archetype default material, then the code default. */
	static void ApplyKnobs(FMaterialParams& P, const FBRMaterialDef& Def, const FBRMaterialDef& Arch)
	{
		auto N = [&](const TCHAR* Key, double Default)
		{
			if (Def.Has(Key)) return Def.Num(Key, Default);
			if (&Arch != &Def && Arch.Has(Key)) return Arch.Num(Key, Default);
			return Default;
		};
		P.Id = Def.Id;
		P.Strength = FMath::Max(0.001, double(Def.Strength));
		P.DensityKgM3 = Def.DensityKgM3 > 0.f ? double(Def.DensityKgM3) : P.DensityKgM3;
		P.DefaultThicknessCm = Def.ThicknessCm > 0.f ? double(Def.ThicknessCm) : N(TEXT("pen.defaultThicknessCm"), P.DefaultThicknessCm);
		P.MaxShellCm = N(TEXT("pen.maxShellCm"), P.MaxShellCm);
		P.KLead = N(TEXT("pen.kLead"), P.KLead);
		P.KCore = N(TEXT("pen.kCore"), P.KCore);
		P.SteelCraterFrac = N(TEXT("pen.steelCraterFrac"), P.SteelCraterFrac);
		P.PA = N(TEXT("pen.a"), P.PA);
		P.PB = N(TEXT("pen.b"), P.PB);
		P.PC = N(TEXT("pen.breakup"), P.PC);
		P.BreakoutD = N(TEXT("pen.breakoutCalibres"), P.BreakoutD);
		P.BreakoutCm = N(TEXT("pen.breakoutCm"), P.BreakoutCm);
		P.FcMPa = N(TEXT("pen.fcMPa"), P.FcMPa);
		P.NdrcScale = N(TEXT("pen.ndrcScale"), P.NdrcScale);
		P.ScabFactor = N(TEXT("pen.scabFactor"), P.ScabFactor);
		P.NoseN = N(TEXT("pen.noseFactor"), P.NoseN);
		P.ResidualFactor = N(TEXT("pen.residualFactor"), P.ResidualFactor);
		P.EntryRadiusScale = N(TEXT("pen.entryRadiusScale"), P.EntryRadiusScale);
		P.ExitRadiusScale = N(TEXT("pen.exitRadiusScale"), P.ExitRadiusScale);
		P.DishEnergyFrac = N(TEXT("dmg.dishEnergyFrac"), P.DishEnergyFrac);
		P.YieldMPa = N(TEXT("dmg.yieldMPa"), P.YieldMPa);
		P.DishMaxCm = N(TEXT("dmg.dishMaxCm"), P.DishMaxCm);
		P.PetalLen = N(TEXT("dmg.petalLen"), P.PetalLen);
		P.Ragged = N(TEXT("dmg.ragged"), P.Ragged);
		P.Cracks = int32(N(TEXT("dmg.cracks"), P.Cracks));
		P.CrackLen = N(TEXT("dmg.crackLen"), P.CrackLen);
		P.CraterIrregular = N(TEXT("dmg.craterIrregular"), P.CraterIrregular);
		P.CraterPower = N(TEXT("dmg.craterPower"), P.CraterPower);
		P.ChunksPerCm3 = N(TEXT("dmg.chunksPerCm3"), P.ChunksPerCm3);
		P.ChunkSpeedLo = N(TEXT("dmg.chunkSpeedLo"), P.ChunkSpeedLo);
		P.ChunkSpeedHi = N(TEXT("dmg.chunkSpeedHi"), P.ChunkSpeedHi);
		P.ScabChunkSpeedLo = N(TEXT("dmg.scabChunkSpeedLo"), P.ScabChunkSpeedLo);
		P.ScabChunkSpeedHi = N(TEXT("dmg.scabChunkSpeedHi"), P.ScabChunkSpeedHi);
		P.ShatterEnergyJ = N(TEXT("dmg.shatterEnergyJ"), P.ShatterEnergyJ);
		P.ShatterRefVolCm3 = N(TEXT("dmg.shatterRefVolCm3"), P.ShatterRefVolCm3);
		P.ShatterMaxVolCm3 = N(TEXT("dmg.shatterMaxVolCm3"), P.ShatterMaxVolCm3);
		P.ShatterAccFrac = N(TEXT("dmg.shatterAccFrac"), P.ShatterAccFrac);
		P.FragmentEnergyFrac = N(TEXT("dmg.fragmentEnergyFrac"), P.FragmentEnergyFrac);
		P.ShardStayWeakJ = N(TEXT("dmg.shardStayWeakJ"), P.ShardStayWeakJ);
		P.PlasticShatterJ = N(TEXT("dmg.plasticShatterJ"), P.PlasticShatterJ);
		P.PlasticShatterSizeCm = N(TEXT("dmg.plasticShatterSizeCm"), P.PlasticShatterSizeCm);
		P.WedgesMin = int32(N(TEXT("dmg.wedgesMin"), P.WedgesMin));
		P.WedgesMax = FMath::Max(P.WedgesMin, int32(N(TEXT("dmg.wedgesMax"), P.WedgesMax)));
		P.SnapFraction = N(TEXT("dmg.snapFraction"), P.SnapFraction);
		P.ExitAniso = N(TEXT("dmg.exitAniso"), P.ExitAniso);
		P.SplinterLift = N(TEXT("dmg.splinterLift"), P.SplinterLift);
		P.BreakRough = N(TEXT("dmg.breakRough"), P.BreakRough);
		P.RemovedScale = N(TEXT("dmg.removedScale"), P.RemovedScale);
		// MATERIALS (wave 2)
		P.GlassNRef = N(TEXT("dmg.glassNRef"), P.GlassNRef);
		P.GlassVRefMs = N(TEXT("dmg.glassVRefMs"), P.GlassVRefMs);
		P.GlassHRefCm = N(TEXT("dmg.glassHRefCm"), P.GlassHRefCm);
		P.GlassVExp = N(TEXT("dmg.glassVExp"), P.GlassVExp);
		P.GlassHExp = N(TEXT("dmg.glassHExp"), P.GlassHExp);
		P.GlassNMin = int32(N(TEXT("dmg.glassNMin"), P.GlassNMin));
		P.GlassNMax = FMath::Max(P.GlassNMin, int32(N(TEXT("dmg.glassNMax"), P.GlassNMax)));
		P.GlassRingMax = int32(N(TEXT("dmg.glassRingMax"), P.GlassRingMax));
		P.GlassSupport = N(TEXT("dmg.glassSupport"), P.GlassSupport);
		P.GlassSupportCm = N(TEXT("dmg.glassSupportCm"), P.GlassSupportCm);
		P.GlassCoreCal = N(TEXT("dmg.glassCoreCal"), P.GlassCoreCal);
		P.GlassCrushCal = N(TEXT("dmg.glassCrushCal"), P.GlassCrushCal);
		P.GlassRing0Cal = N(TEXT("dmg.glassRing0Cal"), P.GlassRing0Cal);
		P.GlassRingGrowLo = N(TEXT("dmg.glassRingGrowLo"), P.GlassRingGrowLo);
		P.GlassRingGrowHi = FMath::Max(P.GlassRingGrowLo, N(TEXT("dmg.glassRingGrowHi"), P.GlassRingGrowHi));
		P.GlassFallJ = N(TEXT("dmg.glassFallJ"), P.GlassFallJ);
		P.GlassTiltDeg = N(TEXT("dmg.glassTiltDeg"), P.GlassTiltDeg);
		P.GlassGapCm = N(TEXT("dmg.glassGapCm"), P.GlassGapCm);
		P.GlassTempered = N(TEXT("dmg.glassTempered"), P.GlassTempered);
		P.GlassLaminated = N(TEXT("dmg.glassLaminated"), P.GlassLaminated);
		P.GlassDiceCm = N(TEXT("dmg.glassDiceCm"), P.GlassDiceCm);
		P.GlassClumpCm = N(TEXT("dmg.glassClumpCm"), P.GlassClumpCm);
		P.PlugTD = N(TEXT("dmg.plugTD"), P.PlugTD);
		P.PlugVRatio = N(TEXT("dmg.plugVRatio"), P.PlugVRatio);
		P.PetalBendDeg = N(TEXT("dmg.petalBendDeg"), P.PetalBendDeg);
		P.PetalHinge = N(TEXT("dmg.petalHinge"), P.PetalHinge);
		P.PetalWRef = N(TEXT("dmg.petalWRef"), P.PetalWRef);
		P.TearWiggle = N(TEXT("dmg.tearWiggle"), P.TearWiggle);
		P.PetalMin = int32(N(TEXT("dmg.petalMin"), P.PetalMin));
		P.PetalMax = FMath::Max(P.PetalMin, int32(N(TEXT("dmg.petalMax"), P.PetalMax)));
		P.SplinterLen = N(TEXT("dmg.splinterLen"), P.SplinterLen);
		P.SplitJ = N(TEXT("dmg.splitJ"), P.SplitJ);
		P.SplitEndFactor = N(TEXT("dmg.splitEndFactor"), P.SplitEndFactor);
		P.ExitSplinters = N(TEXT("dmg.exitSplinters"), P.ExitSplinters);
		P.AggregateCm = N(TEXT("dmg.aggregateCm"), P.AggregateCm);
		P.CellAmp = N(TEXT("dmg.cellAmp"), P.CellAmp);
		P.CrackJ = N(TEXT("dmg.crackJ"), P.CrackJ);
		P.ConcreteCrackLen = N(TEXT("dmg.concreteCrackLen"), P.ConcreteCrackLen);
		P.ChunkReleaseJ = N(TEXT("dmg.chunkReleaseJ"), P.ChunkReleaseJ);
		// MATS (wave 3): frag.* (Materials/frag.json), dmg.model, pulp.*, soil.* (penetration.json)
		auto B = [&](const TCHAR* Key, bool Default)
		{
			if (Def.Has(Key)) return BRData::Bool(Def.Json, Key, Default);
			if (&Arch != &Def && Arch.Has(Key)) return BRData::Bool(Arch.Json, Key, Default);
			return Default;
		};
		auto S = [&](const TCHAR* Key)
		{
			if (Def.Has(Key)) return Def.Str(Key);
			if (&Arch != &Def && Arch.Has(Key)) return Arch.Str(Key);
			return FString();
		};
		P.FragDustCm = FMath::Max(0.05, N(TEXT("frag.dustCm"), P.FragDustCm));
		P.FragPromoteCm = FMath::Max(P.FragDustCm, N(TEXT("frag.promoteCm"), P.FragPromoteCm));
		P.FragCrushJPerKg = FMath::Max(0.0, N(TEXT("frag.crushJPerKg"), P.FragCrushJPerKg));
		P.bFragPulverize = B(TEXT("frag.pulverize"), P.bFragPulverize);
		P.FragBreakJPerKg = FMath::Max(0.0, N(TEXT("frag.breakJPerKg"), P.FragBreakJPerKg));
		P.SoilChannelCm3PerJ = FMath::Max(0.0, N(TEXT("soil.channelCm3PerJ"), P.SoilChannelCm3PerJ));
		P.ThinExitBoost = FMath::Max(1.0, N(TEXT("pen.thinExitBoost"), P.ThinExitBoost));
		{
			const FString Model = S(TEXT("dmg.model")).ToLower();
			P.DmgModel = Model == TEXT("pulp") ? 1 : 0;
		}
		P.PulpNeckPistolCm = N(TEXT("pulp.neckPistolCm"), P.PulpNeckPistolCm);
		P.PulpNeckRifleCm = N(TEXT("pulp.neckRifleCm"), P.PulpNeckRifleCm);
		P.PulpNeckHeavyCm = N(TEXT("pulp.neckHeavyCm"), P.PulpNeckHeavyCm);
		P.PulpCdStable = N(TEXT("pulp.cdStable"), P.PulpCdStable);
		P.PulpCdYawPistol = N(TEXT("pulp.cdYawPistol"), P.PulpCdYawPistol);
		P.PulpCdYawRifle = N(TEXT("pulp.cdYawRifle"), P.PulpCdYawRifle);
		P.PulpCdFragment = N(TEXT("pulp.cdFragment"), P.PulpCdFragment);
		P.PulpFragmentMs = N(TEXT("pulp.fragmentMs"), P.PulpFragmentMs);
		P.PulpSplitJkg = FMath::Max(0.0, N(TEXT("pulp.splitJkg"), P.PulpSplitJkg));
		P.PulpBurstJkg = FMath::Max(P.PulpSplitJkg, N(TEXT("pulp.burstJkg"), P.PulpBurstJkg));
		P.PulpOblitJkg = FMath::Max(P.PulpBurstJkg, N(TEXT("pulp.oblitJkg"), P.PulpOblitJkg));
		P.PulpMinBurstMs = N(TEXT("pulp.minBurstMs"), P.PulpMinBurstMs);
		P.PulpCarry = N(TEXT("pulp.damageCarry"), P.PulpCarry);
		P.PulpWoundCal = N(TEXT("pulp.woundCalibres"), P.PulpWoundCal);
		P.PulpExitK = N(TEXT("pulp.exitRadiusK"), P.PulpExitK);
		P.PulpRough = N(TEXT("pulp.rough"), P.PulpRough);
		P.PulpSplitKe = N(TEXT("pulp.splitKineticFrac"), P.PulpSplitKe);
		P.PulpBurstKe = N(TEXT("pulp.burstKineticFrac"), P.PulpBurstKe);
		P.PulpOblitKe = N(TEXT("pulp.oblitKineticFrac"), P.PulpOblitKe);
		P.PulpBurstMin = int32(N(TEXT("pulp.burstChunksMin"), P.PulpBurstMin));
		P.PulpBurstMax = FMath::Max(P.PulpBurstMin, int32(N(TEXT("pulp.burstChunksMax"), P.PulpBurstMax)));
		P.PulpParticles = int32(N(TEXT("pulp.particles"), P.PulpParticles));
		P.PulpParticleCm = N(TEXT("pulp.particleCm"), P.PulpParticleCm);
		P.PulpFleshLr = N(TEXT("pulp.fleshLayer"), P.PulpFleshLr);
		P.PulpWet = N(TEXT("pulp.wet"), P.PulpWet);
		P.SoilCraterK = N(TEXT("soil.craterK"), P.SoilCraterK);
		P.SoilCraterExp = N(TEXT("soil.craterExp"), P.SoilCraterExp);
		P.SoilDepthRatio = N(TEXT("soil.depthRatio"), P.SoilDepthRatio);
		P.SoilReposeDeg = N(TEXT("soil.reposeDeg"), P.SoilReposeDeg);
		P.SoilRimFrac = N(TEXT("soil.rimFrac"), P.SoilRimFrac);
		P.SoilClumpFrac = N(TEXT("soil.clumpFrac"), P.SoilClumpFrac);
		P.SoilRimReach = N(TEXT("soil.rimReach"), P.SoilRimReach);
		P.SoilClumpCm = N(TEXT("soil.clumpCm"), P.SoilClumpCm);
		P.SoilEjectaMs = N(TEXT("soil.ejectaMs"), P.SoilEjectaMs);
		P.SoilMaxAniso = N(TEXT("soil.maxAniso"), P.SoilMaxAniso);
		P.SoilKeepCm = N(TEXT("soil.keepCm"), P.SoilKeepCm);
		P.SoilIrregular = N(TEXT("soil.irregular"), P.SoilIrregular);
		P.SoilMaxClumps = int32(N(TEXT("soil.maxClumps"), P.SoilMaxClumps));
	}

	FMaterialParams ResolveParams(EBRDestMat Mat, FName MaterialId)
	{
		static FCriticalSection Lock;
		static TMap<TPair<FName, uint8>, FMaterialParams> Cache;
		static int32 CacheVersion = -1;
		const int32 Ver = BRData::Version();
		const TPair<FName, uint8> Key(MaterialId, uint8(Mat));
		{
			FScopeLock L(&Lock);
			if (Ver != CacheVersion) { Cache.Reset(); CacheVersion = Ver; }
			if (const FMaterialParams* Found = Cache.Find(Key)) return *Found;
		}
		FMaterialParams P = DefaultParams(Mat);
		const FBRMaterialDef& Arch = BRData::DefaultFor(Mat);
		const FBRMaterialDef* Def = MaterialId.IsNone() ? nullptr : BRData::FindMaterial(MaterialId);
		if (!Def || Def->Archetype != Mat) Def = &Arch;
		if (Arch.Archetype == Mat) ApplyKnobs(P, *Def, Arch);
		P.Archetype = Mat;
		{
			FScopeLock L(&Lock);
			Cache.Add(Key, P);
		}
		return P;
	}

	// ───────────────────────────── thickness helpers ─────────────────────────────

	bool IsShellMaterial(EBRDestMat Mat)
	{
		return Mat == EBRDestMat::SheetMetal || Mat == EBRDestMat::Glass || Mat == EBRDestMat::Plastic || Mat == EBRDestMat::Rubber;
	}

	float DefaultThicknessCm(EBRDestMat Mat) { return float(ResolveParams(Mat, NAME_None).DefaultThicknessCm); }
	float MaxShellThicknessCm(EBRDestMat Mat) { return float(ResolveParams(Mat, NAME_None).MaxShellCm); }

	float EffectiveThicknessCm(const FMaterialParams& P, float ThicknessCm)
	{
		if (P.Archetype == EBRDestMat::Soil && !(P.DmgModel == 1 && ThicknessCm > 0.f)) return 1000.f;   // ground; a pulp clod is measured
		if (!(ThicknessCm > 0.f)) return float(P.DefaultThicknessCm);
		if (IsShellMaterial(P.Archetype) && ThicknessCm > P.MaxShellCm) return float(P.DefaultThicknessCm);
		return ThicknessCm;
	}

	float EffectiveThicknessCm(EBRDestMat Mat, float ThicknessCm) { return EffectiveThicknessCm(ResolveParams(Mat, NAME_None), ThicknessCm); }

	float BallisticLimitMs(EBRDestMat Mat, const FBRDestHit& Hit, float ThicknessCm)
	{
		const FMaterialParams P = ResolveParams(Mat, Hit.MaterialId);
		return float(BRMeshOpsPen::LimitVelocity(P, BRMeshOpsPen::MakeBullet(Hit), EffectiveThicknessCm(P, ThicknessCm) * 0.01));
	}

	// ───────────────────────────── Penetrate ─────────────────────────────

	FBRPenetration Penetrate(EBRDestMat Mat, const FBRDestHit& Hit, float ThicknessCm)
	{
		return Penetrate(ResolveParams(Mat, Hit.MaterialId), Hit, ThicknessCm);
	}

	FBRPenetration Penetrate(const FMaterialParams& M, const FBRDestHit& Hit, float ThicknessCm)
	{
		using namespace BRMeshOpsPen;
		FBRPenetration P;
		const FBullet B = MakeBullet(Hit);
		const double Ecm = B.D * 100.0;              // calibre in cm
		if (B.V <= 1.0)
		{
			P.DepositedJ = Hit.EnergyJ;
			P.EntryRadiusCm = float(0.3 * Ecm);
			return P;
		}
		if (M.DmgModel == 1)   // wave 3: organic / weak pieces: hydrodynamic deposit (BRMeshOpsPulp.cpp)
		{
			FBRPenetration Q = OpsImpl::PulpPenetrate(M, Hit, ThicknessCm > 0.f ? double(ThicknessCm) : M.DefaultThicknessCm);
			Q.EntryRadiusCm *= float(M.EntryRadiusScale);
			Q.ExitRadiusCm *= float(M.ExitRadiusScale);
			return Q;
		}
		const EBRDestMat Arch = M.Archetype;
		const double Tcm = EffectiveThicknessCm(M, ThicknessCm);
		const double Tm = Tcm * 0.01;
		const double PerfM = PerfThicknessM(M, B);
		P.bPerforates = (Arch != EBRDestMat::Soil) && (Tm < PerfM);

		double Vr = 0.0;
		if (P.bPerforates)
		{
			const double Vbl = LimitVelocity(M, B, Tm);
			if (IsSteel(M))
			{
				const double Lj = Arch == EBRDestMat::SteelPlate ? B.M / (B.M + M.DensityKgM3 * UE_DOUBLE_PI * 0.25 * B.D * B.D * Tm) : 1.0;  // plug
				Vr = Lj * FMath::Sqrt(FMath::Max(0.0, B.V * B.V - Vbl * Vbl));
			}
			else if (IsConcrete(M))
				Vr = M.ResidualFactor * FMath::Sqrt(FMath::Max(0.0, B.V * B.V - Vbl * Vbl));
			else
				Vr = FMath::Min(PonceletResidual(M, B, Tm), FMath::Sqrt(FMath::Max(0.0, B.V * B.V - Vbl * Vbl)));
			Vr = FMath::Clamp(Vr, 0.0, B.V);
			if (Vr < 5.0) { P.bPerforates = false; Vr = 0.0; }
		}
		P.ExitSpeedMs = float(Vr);
		P.DepositedJ = float(FMath::Max(0.0, B.E - 0.5 * B.M * Vr * Vr));

		// depth + radii
		switch (Arch)
		{
		case EBRDestMat::SteelPlate:
		{
			const double Crater = FMath::Min(M.SteelCraterFrac * PerfM * 100.0, Tcm * 0.6);
			P.DepthCm = float(P.bPerforates ? Tcm : Crater);
			P.EntryRadiusCm = float(P.bPerforates ? 0.55 * Ecm : 0.5 * Ecm * (1.0 + 1.5 * FMath::Min(1.0, Crater / Ecm)));
			P.ExitRadiusCm = float(P.bPerforates ? 0.75 * Ecm : 0.0);
			break;
		}
		case EBRDestMat::SheetMetal:
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(Tcm, 0.5 * PerfM * 100.0));
			P.EntryRadiusCm = float((P.bPerforates ? 0.55 : 0.6) * Ecm * (1.0 + 0.15 * FMath::Min(4.0, Tcm / 0.1)));
			P.ExitRadiusCm = float(P.bPerforates ? 0.7 * Ecm : 0.0);
			break;
		case EBRDestMat::Concrete:
		case EBRDestMat::Stone:
		{
			const FNdrc N = Ndrc(M, B);
			const double X = N.X * 100.0;
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(X, Tcm));
			P.EntryRadiusCm = float(1.6 * X + 0.6 * Ecm);
			const bool bScab = P.bPerforates || Tm < N.Hs;
			P.ExitRadiusCm = float(bScab ? 2.0 * P.EntryRadiusCm : 0.0);
			break;
		}
		case EBRDestMat::Wood:
		case EBRDestMat::Foliage:
		{
			const double X = PonceletDepthM(M, B) * 100.0;
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(X, Tcm));
			P.EntryRadiusCm = float(0.45 * Ecm);
			// exit: splintered break-out grows with the energy spent in the board (5.56 through a 2x4 ~ 2 cm, .50 ~ 5 cm)
			const double Dep = FMath::Max(0.0, double(P.DepositedJ));
			P.ExitRadiusCm = P.bPerforates ? float(FMath::Min(8.0, 0.5 * Ecm * (2.0 + 3.0 * FMath::Sqrt(Dep / 1000.0)))) : 0.f;
			// round 2 (QA: 5.56 through a 2x board left a clean round exit): a thin board has no confinement behind the
			// exit - the last fibres tear out over several cm along the grain; thick members keep the confined exit
			P.ExitRadiusCm *= float(FMath::Lerp(M.ThinExitBoost, 1.0, FMath::Clamp(Tcm / 15.0, 0.0, 1.0)));
			break;
		}
		case EBRDestMat::Glass:
		case EBRDestMat::Ceramic:
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(PonceletDepthM(M, B) * 100.0, Tcm));
			P.EntryRadiusCm = float(0.6 * Ecm);
			P.ExitRadiusCm = float(2.5 * Ecm);   // spall cone on the exit face
			break;
		case EBRDestMat::Plastic:
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(PonceletDepthM(M, B) * 100.0, Tcm));
			P.EntryRadiusCm = float(0.55 * Ecm);
			P.ExitRadiusCm = float(P.bPerforates ? 0.8 * Ecm : 0.0);
			break;
		case EBRDestMat::Rubber:
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(PonceletDepthM(M, B) * 100.0, Tcm));
			P.EntryRadiusCm = float(0.35 * Ecm);   // elastic closure
			P.ExitRadiusCm = float(P.bPerforates ? 0.35 * Ecm : 0.0);
			break;
		case EBRDestMat::Soft:
			P.DepthCm = float(P.bPerforates ? Tcm : FMath::Min(PonceletDepthM(M, B) * 100.0, Tcm));
			P.EntryRadiusCm = float(0.5 * Ecm);
			P.ExitRadiusCm = float(P.bPerforates ? 0.7 * Ecm : 0.0);
			break;
		case EBRDestMat::Soil:
		{
			const double X = PonceletDepthM(M, B) * 100.0;
			P.DepthCm = float(X);
			P.EntryRadiusCm = float(2.0 * Ecm + 0.15 * X);
			P.ExitRadiusCm = 0.f;
			break;
		}
		}
		P.EntryRadiusCm *= float(M.EntryRadiusScale);
		P.ExitRadiusCm *= float(M.ExitRadiusScale);
		return P;
	}

	// ───────────────────────────────── reference checks ─────────────────────────────────

	static FBRDestHit RefGunHit(const char* GunId, double SpeedMs = -1.0)
	{
		FBRDestHit H;
		const BR::Gun* G = BR::FindGun(GunId);
		check(G);
		const BR::Caliber& C = BR::CaliberOf(*G);
		H.MassKg = float(C.mass_kg);
		H.DiameterM = float(C.diameter_m);
		H.SpeedMs = float(SpeedMs > 0.0 ? SpeedMs : G->muzzle_velocity_ms);
		H.EnergyJ = 0.5f * H.MassKg * H.SpeedMs * H.SpeedMs;
		return H;
	}

	bool RunPenetrationReferenceChecks(TArray<FString>& Out)
	{
		using namespace BRMeshOpsPen;
		bool bAll = true;
		auto Check = [&](bool bOk, const FString& What, const FString& Got)
		{
			Out.Add(FString::Printf(TEXT("%s  %s  -> %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), *What, *Got));
			bAll &= bOk;
		};
		// materials by data id (shipped Config/BRData JSON); reference materials = the archetype references
		const FMaterialParams AR500 = ResolveParams(EBRDestMat::SteelPlate, FName("steel_ar500"));
		const FMaterialParams Mild = ResolveParams(EBRDestMat::SteelPlate, FName("mild_steel"));
		const FMaterialParams Sheet = ResolveParams(EBRDestMat::SheetMetal, FName("sheet_steel"));
		const FMaterialParams Alu = ResolveParams(EBRDestMat::SheetMetal, FName("aluminium"));
		const FMaterialParams Pine = ResolveParams(EBRDestMat::Wood, FName("pine"));
		const FMaterialParams Hard = ResolveParams(EBRDestMat::Wood, FName("hardwood"));
		const FMaterialParams Conc = ResolveParams(EBRDestMat::Concrete, FName("concrete"));
		const FMaterialParams Cinder = ResolveParams(EBRDestMat::Concrete, FName("cinder_block"));
		const FMaterialParams Sand = ResolveParams(EBRDestMat::Soft, FName("sandbag"));
		const FMaterialParams Fabric = ResolveParams(EBRDestMat::Soft, FName("fabric"));
		const FMaterialParams Soil = ResolveParams(EBRDestMat::Soil, FName("soil"));
		const FMaterialParams Glass = ResolveParams(EBRDestMat::Glass, FName("glass"));
		const FMaterialParams Hdpe = ResolveParams(EBRDestMat::Plastic, FName("hdpe"));
		const FMaterialParams Rub = ResolveParams(EBRDestMat::Rubber, FName("rubber"));
		Out.Add(FString::Printf(TEXT("INFO  data: ar500 S=%.2f K=%.0f/%.0f | mild S=%.2f | sheet K=%.0f | pine a=%.3g | concrete fc=%.0f S=%.2f | sandbag S=%.2f a=%.3g | BRData v%d"),
			AR500.Strength, AR500.KLead, AR500.KCore, Mild.Strength, Sheet.KLead, Pine.PA, Conc.FcMPa, Conc.Strength, Sand.Strength, Sand.PA, BRData::Version()));

		auto LimitMm = [](const FMaterialParams& M, const FBRDestHit& H) { return PerfThicknessM(M, MakeBullet(H)) * 1000.0; };
		auto Pf = [](const FMaterialParams& M, const FBRDestHit& H, float Tcm) { return Penetrate(M, H, Tcm); };

		const FBRDestHit P9 = RefGunHit("p17"), M855 = RefGunHit("ar15"), M855_50 = RefGunHit("ar15", 860.0), R308 = RefGunHit("m700"),
			R308_25 = RefGunHit("m700", 780.0), B50 = RefGunHit("m82"), B50_35 = RefGunHit("m82", 850.0);

		// ── mild steel / sheet ──
		{
			const double L = LimitMm(Sheet, P9);
			Check(L > 1.5 && L < 4.0, TEXT("[BAR] 9mm 124gr FMJ @360 limit in mild steel 1.5..4 mm (does not defeat mild steel plate)"), FString::Printf(TEXT("%.2f mm"), L));
			Check(Pf(Sheet, P9, 0.1f).bPerforates, TEXT("[CAR] 9mm perforates 1 mm body sheet"), TEXT(""));
			Check(!Pf(Mild, P9, 0.635f).bPerforates, TEXT("9mm stopped by 1/4 in mild steel plate"), TEXT(""));
			const FBRPenetration A = Pf(Mild, M855_50, 0.95f);
			Check(A.bPerforates, TEXT("[FM T7-2] M855 @860 (25-100 m) perforates 3/8 in mild steel door"), FString::Printf(TEXT("limit %.1f mm, exit %.0f m/s"), LimitMm(Mild, M855_50), A.ExitSpeedMs));
			const FBRPenetration B = Pf(Mild, R308_25, 0.95f);
			Check(B.bPerforates, TEXT("[FM T7-5] .308 @780 (25 m) perforates 3/8 in mild steel door"), FString::Printf(TEXT("limit %.1f mm, exit %.0f m/s"), LimitMm(Mild, R308_25), B.ExitSpeedMs));
			const FBRPenetration C = Pf(Mild, B50_35, 1.9f);
			Check(C.bPerforates, TEXT("[FM T7-6] .50 @850 (35 m) perforates 3/4 in mild steel (M33 ball: 1 in armor plate)"), FString::Printf(TEXT("limit %.1f mm"), LimitMm(Mild, B50_35)));
			const FBRPenetration D = Pf(Sheet, M855, 0.1f);
			Check(D.bPerforates && D.ExitSpeedMs > 0.9f * M855.SpeedMs, TEXT("[CAR] 5.56 through 1 mm sheet loses < 10% speed"), FString::Printf(TEXT("exit %.0f m/s"), D.ExitSpeedMs));
			Check(FMath::Abs(LimitMm(Mild, R308) / LimitMm(Sheet, R308) - 1.0) < 0.1, TEXT("data: mild_steel (SteelPlate x0.45) matches the sheet-steel fit within 10%"), FString::Printf(TEXT("%.1f vs %.1f mm"), LimitMm(Mild, R308), LimitMm(Sheet, R308)));
		}
		// ── AR500 ──
		{
			FBRDestHit M80 = RefGunHit("m700", 847.0);   // NIJ Level III test round: 7.62 M80 147 gr ball
			M80.MassKg = float(147 * BR::GRAIN);
			M80.EnergyJ = 0.5f * M80.MassKg * M80.SpeedMs * M80.SpeedMs;
			Check(!Pf(AR500, M80, 0.635f).bPerforates, TEXT("[NIJ III] 1/4 in AR500 stops 7.62 M80 ball @847 m/s"), FString::Printf(TEXT("limit %.1f mm (our 175 gr SMK @792: %.1f mm)"), LimitMm(AR500, M80), LimitMm(AR500, R308)));
			Check(Pf(AR500, M855, 0.635f).bPerforates, TEXT("[NIJ III+] M855 @905 defeats 1/4 in AR500"), FString::Printf(TEXT("limit %.1f mm"), LimitMm(AR500, M855)));
			Check(!Pf(AR500, M855, 0.95f).bPerforates, TEXT("[TGT] M855 @905 does not perforate 3/8 in AR500 (craters it)"), TEXT(""));
			const FBRPenetration C = Pf(AR500, P9, 0.95f);
			Check(!C.bPerforates && C.DepthCm < 0.1f, TEXT("[TGT] 9mm on 3/8 in AR500: crater < 1 mm"), FString::Printf(TEXT("%.2f mm"), C.DepthCm * 10.f));
			const FBRPenetration D = Pf(AR500, R308, 0.95f);
			Check(!D.bPerforates && D.DepthCm > 0.1f && D.DepthCm < 0.45f, TEXT("[TGT] .308 @792 on 3/8 in AR500: 1-4.5 mm crater, no hole"), FString::Printf(TEXT("%.2f mm"), D.DepthCm * 10.f));
			Check(Pf(AR500, B50, 0.95f).bPerforates, TEXT("[TGT] .50 BMG @860 (18 kJ) perforates 3/8 in AR500"), FString::Printf(TEXT("limit %.1f mm"), LimitMm(AR500, B50)));
		}
		// ── pine ──
		{
			const double X9 = Pf(Pine, P9, 200.f).DepthCm;
			Check(X9 > 12.0 && X9 < 22.0, TEXT("[BoT] 9mm in pine 12..22 cm (JHP stopped by 9th 3/4 in board)"), FString::Printf(TEXT("%.1f cm"), X9));
			const double X5 = Pf(Pine, M855, 200.f).DepthCm;
			Check(X5 > 23.0 && X5 < 60.0, TEXT("[BoT, FM T7-2] 5.56 in pine > 23 cm (12 boards), 16 in log needs 1-3 rounds"), FString::Printf(TEXT("%.1f cm"), X5));
			const double X3 = Pf(Pine, R308, 200.f).DepthCm;
			Check(X3 > 33.0 && X3 < 104.0, TEXT("[FM T7-3] .308 in pine between 13 in (25 m) and 41 in (200 m)"), FString::Printf(TEXT("%.1f cm"), X3));
			Check(Pf(Pine, B50_35, 40.6f).bPerforates, TEXT("[FM T7-6] .50 perforates a 16 in log wall with 1 round"), TEXT(""));
			const FBRPenetration Pl = Pf(Pine, P9, 1.9f);
			Check(Pl.bPerforates && Pl.ExitSpeedMs > 300.f, TEXT("[BoT] 9mm through one 3/4 in board keeps > 300 m/s"), FString::Printf(TEXT("%.0f m/s"), Pl.ExitSpeedMs));
		}
		// ── concrete ──
		{
			const double E3 = PerfThicknessM(Conc, MakeBullet(R308_25)) * 100.0;
			Check(E3 > 3.8 && E3 < 7.0, TEXT("[FM T7-3] .308 ball perforates ~2 in (5.1 cm) concrete"), FString::Printf(TEXT("%.1f cm"), E3));
			Check(!Pf(Conc, M855_50, 5.08f).bPerforates, TEXT("[FM 7-2c] 2 in concrete wall stops 5.56 at < 50 m"), FString::Printf(TEXT("e=%.1f cm"), PerfThicknessM(Conc, MakeBullet(M855_50)) * 100.0));
			Check(!Pf(Conc, B50_35, 25.4f).bPerforates, TEXT("[FM T7-6] one .50 round does not perforate 10 in concrete (needs ~50 for a loophole)"), TEXT(""));
			Check(Pf(Conc, B50_35, 5.f).bPerforates, TEXT(".50 perforates a 5 cm concrete slab"), TEXT(""));
			Check(!Pf(Conc, P9, 5.f).bPerforates, TEXT("9mm does not perforate 5 cm concrete"), FString::Printf(TEXT("crater %.1f cm"), Pf(Conc, P9, 5.f).DepthCm));
			const double C9 = Pf(Conc, P9, 50.f).DepthCm, C50 = Pf(Conc, B50, 50.f).DepthCm;
			Check(C50 > 3.0 * C9, TEXT(".50 craters concrete > 3x deeper than 9mm"), FString::Printf(TEXT("%.1f vs %.1f cm"), C50, C9));
			Check(Pf(Cinder, M855_50, 3.2f).bPerforates, TEXT("[FM 7-2b(3)] 5.56 goes through a cinder-block face shell (single cinder walls offer little protection)"), TEXT(""));
		}
		// ── sand / soil ──
		{
			const double S3 = Pf(Sand, R308_25, 200.f).DepthCm;
			Check(S3 > 10.0 && S3 < 25.0, TEXT("[FM T7-3] .308 in dry loose sand 5..7 in (12.7..17.8 cm)"), FString::Printf(TEXT("%.1f cm"), S3));
			const double S5 = Pf(Sand, RefGunHit("m82", 800.0), 200.f).DepthCm;
			Check(S5 > 28.0 && S5 < 45.0, TEXT("[FM 7-3b] .50 in sand 14 in (35.6 cm)"), FString::Printf(TEXT("%.1f cm"), S5));
			Check(!Pf(Sand, M855_50, 30.f).bPerforates, TEXT("[FM 7-2c] one well-packed sandbag (30 cm) stops 5.56 at < 50 m"), FString::Printf(TEXT("%.1f cm"), Pf(Sand, M855_50, 200.f).DepthCm));
			const double E5 = Pf(Soil, RefGunHit("m82", 800.0), 0.f).DepthCm;
			Check(E5 > 55.0 && E5 < 95.0, TEXT("[FM 7-3b] .50 in packed earth 28 in (71 cm)"), FString::Printf(TEXT("%.1f cm"), E5));
			// wave 3 (MATS): 5.56 single hits. FM 3-06.11 7-2: 5.56 yaws / breaks up early (shallowest < 25 m, deepest ~200 m);
			// one well-packed sandbag stops it < 50 m. FM 5-103 p. 3-12: 7.62 needs 12 in dry sand / 24 in loam for
			// protection (several hits). Single-hit estimates: sand 10-15 cm, packed earth ~2x sand (the .50 ratio, 7-3b(3)).
			const double Ss = Pf(Sand, M855, 200.f).DepthCm, Se = Pf(Soil, M855, 0.f).DepthCm, Se2 = Pf(Soil, RefGunHit("ar15", 650.0), 0.f).DepthCm;
			Check(Ss > 8.0 && Ss < 18.0, TEXT("[FM 7-2, BoT] 5.56 @905 in packed sand(bag) 8..18 cm"), FString::Printf(TEXT("%.1f cm"), Ss));
			Check(Se > 18.0 && Se < 36.0, TEXT("[FM 7-3b x2 rule, FM 5-103] 5.56 @905 in packed earth 18..36 cm"), FString::Printf(TEXT("%.1f cm"), Se));
			Check(Se2 > Se, TEXT("[FM 7-2] 5.56 penetrates soil deeper at 200-300 m (650 m/s) than at the muzzle (break-up)"), FString::Printf(TEXT("%.1f vs %.1f cm"), Se2, Se));
			const double S9 = Pf(Soil, P9, 0.f).DepthCm;
			Check(S9 > 8.0 && S9 < 32.0, TEXT("[BoT sand <= 15 cm, x2 earth] 9mm FMJ in packed earth 8..32 cm"), FString::Printf(TEXT("%.1f cm"), S9));
		}
		// ── glass / thin stuff ──
		{
			for (const char* Id : { "p17", "ar15", "m700", "m82" })
			{
				const FBRDestHit H = RefGunHit(Id);
				const FBRPenetration G = Pf(Glass, H, 0.6f);
				Check(G.bPerforates && G.ExitSpeedMs > 0.75f * H.SpeedMs, FString::Printf(TEXT("[FM 7-3c] %hs perforates 6 mm window glass, keeps > 75%% speed"), Id), FString::Printf(TEXT("%.0f -> %.0f m/s"), H.SpeedMs, G.ExitSpeedMs));
			}
			const double G9 = PerfThicknessM(Glass, MakeBullet(P9)) * 100.0;
			Check(G9 > 2.5 && G9 < 6.0, TEXT("[UL752 L1] 9mm needs ~3-6 cm of monolithic glass (L1 glass-clad laminate is ~3 cm)"), FString::Printf(TEXT("%.1f cm"), G9));
			const FBRPenetration Gw = Pf(Glass, P9, 0.6f);
			Check(Gw.ExitSpeedMs < 0.95f * P9.SpeedMs, TEXT("9mm loses > 5% speed in 6 mm glass"), FString::Printf(TEXT("%.0f m/s"), Gw.ExitSpeedMs));
			Check(Pf(Fabric, M855, 0.2f).bPerforates && Pf(Hdpe, P9, 0.5f).bPerforates && Pf(Rub, P9, 1.5f).bPerforates,
				TEXT("tarp / 5 mm plastic / tyre wall are perforated by every gun"), TEXT(""));
			Check(!Pf(Soil, B50, 0.f).bPerforates, TEXT("soil never perforates"), TEXT(""));
		}
		// ── data: strength scales the resistance ──
		{
			Check(Pf(Hard, R308, 200.f).DepthCm < 0.75f * Pf(Pine, R308, 200.f).DepthCm, TEXT("data: hardwood (strength 1.5) stops a .308 in < 75% of the pine depth"), FString::Printf(TEXT("%.1f vs %.1f cm"), Pf(Hard, R308, 200.f).DepthCm, Pf(Pine, R308, 200.f).DepthCm));
			Check(LimitMm(Mild, R308) > LimitMm(AR500, R308) * 1.3, TEXT("data: mild steel (0.45) is perforated much thicker than AR500"), TEXT(""));
			Check(LimitMm(Alu, P9) > LimitMm(Sheet, P9), TEXT("data: aluminium (0.45) is easier to perforate than sheet steel"), TEXT(""));
			Check(PerfThicknessM(Cinder, MakeBullet(R308)) > PerfThicknessM(Conc, MakeBullet(R308)), TEXT("data: cinder block (0.6) is perforated thicker than 30 MPa concrete"), TEXT(""));
			FMaterialParams Twice = Pine;
			Twice.Strength *= 2.0;
			const double R = Pf(Twice, R308, 300.f).DepthCm / FMath::Max(0.01f, Pf(Pine, R308, 300.f).DepthCm);
			Check(FMath::Abs(R - 0.5) < 0.01, TEXT("data: doubling strength halves the Poncelet depth"), FString::Printf(TEXT("ratio %.3f"), R));
		}
		// ── monotonicity: thicker -> less exit speed ──
		{
			bool bMono = true;
			for (const FMaterialParams* M : { &AR500, &Sheet, &Pine, &Conc, &Glass, &Sand })
			{
				float Prev = 1e9f;
				for (float T : { 0.1f, 0.3f, 1.f, 3.f, 10.f })
				{
					if (IsShellMaterial(M->Archetype) && T > M->MaxShellCm) continue;   // replaced by the gauge
					const FBRPenetration Q = Pf(*M, R308, T);
					if (Q.ExitSpeedMs > Prev + 0.01f) bMono = false;
					Prev = Q.ExitSpeedMs;
				}
			}
			Check(bMono, TEXT("exit speed decreases with thickness for every material"), TEXT(""));
		}
		return bAll;
	}
}
