// Sheet metal under bullets (MATERIALS, wave 2, phase 4). Worker-thread safe.
//
// Failure mode from the mechanics literature (DTIC ADA500483; Brunel, Corran / Backman & Goldsmith reviews):
//   blunt nose                          -> PLUG punched out (shear), clean hole, plug ejected, small exit burr
//   thick sheet (t/d > plugTD) at v >> V_bl -> plugging / adiabatic shear even for pointed noses
//   hemispherical (round-nose FMJ)      -> radial hole ENLARGEMENT: necking collar + short radial cracks
//   sharp ogive (spitzer rifle bullets) -> PETALS: dishing, then 4-7 radial tensile tears, petals bent to the exit
// Petal count grows from 4 (near the ballistic limit) toward 7 with v / V_bl; the tear length (hinge radius) grows with
// the plastic work absorbed by the plate (W* = W / (sigma_y t^2 2 pi r), deposited energy W = 1/2 m V_bl^2 for a
// Lambert-Jonas a = 1 petalling sheet); far above the limit the hole is punched before the petals can fold (shorter,
// less bent petals, bigger clean core). V_bl comes from the de Marre fit in BRMeshOpsPenetration.cpp via the deposited
// energy. Nose: FLocalHit::Nose, or the calibre table (bullet_style) when 0.
// Geometry: the hole core is removed, every tear is a real slit (mesh cut open along an edge path walked from the hole
// rim: Local::WalkEdgePath + SplitAlongPath), and every petal rotates about its hinge chord (between its two tear tips)
// with a circular curl, so neighbouring petals separate along the slits. Both skins of a two-sided sheet bend as one.
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "GunData.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	enum class EMtlMode : uint8 { Plug, Petal, Enlarge };

	/** 1 blunt, 2 hemispherical, 3 ogive, 4 wedge (FLocalHit::Nose; 0 = from the calibre table). */
	static uint8 MtlNose(const FLocalHit& Hit)
	{
		if (Hit.Nose != 0) return Hit.Nose;
		const double M = Hit.World.MassKg, D = Hit.World.DiameterM;
		if (M > 1e-5 && D > 1e-4)
			for (const BR::Caliber& Cb : BR::kCalibers)
			{
				if (FMath::Abs(M - Cb.mass_kg) > 0.03 * Cb.mass_kg || FMath::Abs(D - Cb.diameter_m) > 0.03 * Cb.diameter_m) continue;
				const FAnsiStringView Style(Cb.bullet_style ? Cb.bullet_style : "");
				if (Style == "fmj") return 2;   // 9x19 124 gr FMJ: round nose
				return 3;                       // spitzer / boat-tail rifle bullets (M855, HPBT match, A-MAX): ogive
			}
		return 1;                               // fragments, debris, unknown projectiles: blunt
	}

	/** Failure mode + sizes (deterministic part; the generator adds +-1 petal jitter). T, Cal in cm. */
	static FSheetMode MtlClassify(const FMaterialParams& Prm, const FLocalHit& Hit, double T, double Cal, double MassKg, double SpeedMs, const FBRPenetration& Pen)
	{
		FSheetMode Sm;
		Sm.Nose = MtlNose(Hit);
		if (!Pen.bPerforates) return Sm;
		const double Tm = FMath::Max(T, 0.02) * 0.01;
		const double Rh = FMath::Max(Pen.EntryRadiusCm > 0 ? double(Pen.EntryRadiusCm) : 0.55 * Cal, 0.15);
		const double W = FMath::Max(0.0, double(Pen.DepositedJ));
		const double Ys = FMath::Max(Prm.YieldMPa, 0.1) * 1e6;
		const double Vbl = FMath::Sqrt(2.0 * W / FMath::Max(MassKg, 1e-4));   // Lambert-Jonas a = 1: W = 1/2 m V_bl^2
		Sm.VRatio = SpeedMs / FMath::Max(Vbl, 1.0);
		const double TD = T / FMath::Max(Cal, 0.05);
		Sm.Mode = 2;
		if (Sm.Nose == 1 || (TD >= Prm.PlugTD && Sm.VRatio >= Prm.PlugVRatio)) Sm.Mode = 1;
		else if (Sm.Nose == 2 || Sm.Nose == 4) Sm.Mode = 3;
		const double WStar = W / (Ys * Tm * Tm * 2.0 * UE_DOUBLE_PI * Rh * 0.01);
		const double FW = FMath::Clamp(FMath::Pow(FMath::Max(WStar, 0.0) / FMath::Max(Prm.PetalWRef, 0.01), 0.33), 0.6, 2.0);
		Sm.HingeCm = FMath::Max(0.2, Prm.PetalHinge * Rh * FW * (Sm.Mode == 3 ? 1.15 : 1.0));
		double CoreFrac = FMath::Clamp(0.15 + 0.07 * (Sm.VRatio - 1.0), 0.15, 0.65);
		if (Sm.Mode == 3) CoreFrac = FMath::Max(CoreFrac, 0.5);
		Sm.CoreCm = Sm.Mode == 1 ? 0.52 * Cal : FMath::Max(CoreFrac * Sm.HingeCm, 0.12);
		const double Lg = FMath::Clamp(FMath::Log2(FMath::Max(Sm.VRatio, 1.0)) / 3.0, 0.0, 1.0);
		Sm.Petals = Sm.Mode == 1 ? 0 : FMath::Clamp(FMath::RoundToInt((Sm.Mode == 3 ? 5.0 : 4.0) + 1.5 * Lg), FMath::Max(3, Prm.PetalMin), FMath::Max(3, Prm.PetalMax));
		Sm.BendDeg = Sm.Mode == 1 ? 0.0 : Prm.PetalBendDeg * FMath::Clamp(1.15 - 0.06 * Sm.VRatio, 0.55, 1.0) * (Sm.Mode == 3 ? 0.5 : 1.0);
		return Sm;
	}

	void MetalSheetHit(FCtx& C)
	{
		if (!C.Pen.bPerforates) { ShellHit(C, EShell::Metal); return; }   // dent + dimple (ShellHit honours bSkipDish)
		const double Tm = FMath::Max(C.T, 0.02) * 0.01;
		double Rh = C.Pen.EntryRadiusCm > 0 ? C.Pen.EntryRadiusCm : 0.55 * C.Cal;
		Rh = FMath::Max(Rh, 0.15);
		const double W = FMath::Max(0.0, double(C.Pen.DepositedJ));
		const double Ys = FMath::Max(C.Prm.YieldMPa, 0.1) * 1e6;
		double Dish = C.Hit.bSkipDish ? 0.0 : FMath::Sqrt(2.0 * C.Prm.DishEnergyFrac * W / (UE_DOUBLE_PI * Ys * Tm)) * 100.0;
		Dish = FMath::Min(Dish, C.Prm.DishMaxCm);
		// ── failure mode + sizes (plastic work, v / V_bl, nose) ──
		const FSheetMode Sm = MtlClassify(C.Prm, C.Hit, C.T, C.Cal, C.MassKg, C.SpeedMs, C.Pen);
		const EMtlMode Mode = Sm.Mode == 1 ? EMtlMode::Plug : (Sm.Mode == 3 ? EMtlMode::Enlarge : EMtlMode::Petal);
		const double Rhinge = Sm.HingeCm;
		const double R0 = Sm.CoreCm;
		const int32 NPet = FMath::Clamp(Sm.Petals + C.Rng.RandRange(-1, 1), FMath::Max(3, C.Prm.PetalMin), FMath::Max(3, C.Prm.PetalMax));
		const double Phi = FMath::DegreesToRadians(Sm.BendDeg);
		const double Rd = FlatPatchRadius(C, FMath::Clamp(4.5 * Dish + 3.0 * Rh, 2.0, 30.0), FMath::Max(2.0, 2.2 * Rh));
		Dish = FMath::Min(Dish, 0.3 * Rd);
		const double Slab0 = FMath::Max(2.0 * C.T, 0.8);
		auto InSlab = [&](const FVector3d& V)
		{
			const FVector3d L = V - C.P;
			const double Z = L.Dot(C.N);
			const double Rho = (L - C.N * Z).Length();
			return FMath::Abs(Z) < Slab0 + 0.3 * Rho + Dish + (Mode == EMtlMode::Plug ? 0.0 : 0.2 * Rhinge);
		};
		const double Reach = Mode == EMtlMode::Plug ? R0 * 1.6 : Rhinge * 1.5;
		FCapsule Cap{ C.P - C.D * (2.0 * C.T + 1.0), C.P + C.D * (2.0 * C.T + Dish + Rhinge + 1.0), FMath::Max(Rd, Reach + 1.0) };
		TArray<int32> Tris;
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
		WeldBoundaryLocal(C.Mesh, Tris, 0.01);
		FRefine Rf;
		Rf.Region = Cap;
		Rf.AxisP = C.P; Rf.AxisD = C.D;
		Rf.H0 = (Mode == EMtlMode::Plug ? FMath::Max(R0 / 1.6, 0.1) : FMath::Max(Rhinge / 3.8, 0.07)) * C.Coarsen;
		Rf.FlatRadius = Mode == EMtlMode::Plug ? R0 * 0.8 : Rhinge * 1.35;
		Rf.Growth = 0.45;
		Rf.HMax = FMath::Max(Rd / 2.5, Rf.H0);
		Rf.MaxSplits = int32(600 / C.Coarsen);
		Rf.VertexFilter = InSlab;
		Rf.Scope = C.Sc();
		C.Mark(TEXT("m.weld"));
		Refine(C.Mesh, Rf);
		C.Mark(TEXT("m.refine"));
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());

		FFrame Fd;   // around the bullet axis (N = shot direction)
		Fd.Init(C.P, C.D, C.N.Cross(C.D).SquaredLength() > 1e-6 ? -C.N : FVector3d::UnitX());
		const double Ragged = FMath::Clamp(C.Prm.Ragged, 0.0, 0.8) * (Mode == EMtlMode::Plug ? 0.15 : 1.0);
		auto RagR = [&](double Th) { return R0 * FMath::Max(0.4, 1.0 + Ragged * C.Noise.Ang(Th, 2.2, 1.0)); };
		// original positions (the depth into the sheet of every vertex is measured before anything moves)
		TArray<int32> Verts;
		TriVerts(C.Mesh, Tris, Verts);
		TMap<int32, FVector3d> P0;
		for (int32 V : Verts) P0.Add(V, C.Mesh.GetVertex(V));

		// ── 1) the core comes out ──
		TArray<int32> Del;
		for (int32 T : Tris)
		{
			const FVector3d Cn = C.Mesh.GetTriCentroid(T);
			if (!InSlab(Cn)) continue;
			const FVector3d L = Fd.ToLocal(Cn);
			if (L.Z < -(2.0 * C.T + 0.6) || L.Z > 2.0 * C.T + 0.6) continue;
			if (L.Size2D() < RagR(FMath::Atan2(L.Y, L.X)) && TriRadius(C.Mesh, T) < 2.5 * R0 + 0.3) Del.Add(T);
		}
		if (Del.Num() == 0) { ShellHit(C, EShell::Metal); return; }
		TArray<int32> Around;
		TriVerts(C.Mesh, Del, Around);
		RemoveTris(C.Mesh, Del);
		// removed vertex ids are recycled by the slit copies (SplitVertex): forget their original positions
		for (auto It = P0.CreateIterator(); It; ++It) if (!C.Mesh.IsVertex(It.Key())) It.RemoveCurrent();
		C.bChanged = true;
		C.Mark(TEXT("m.core"));

		// ── 2) plug: clean shear hole (+ tube between the skins), exit burr, the plug flies ──
		if (Mode == EMtlMode::Plug)
		{
			FVector3d Q, NQ;
			if (C.T >= 0.2 && FindExit(C, 2.0 * C.T + 1.0, Q, NQ))
			{
				Tunnel(C, C.P, Q, R0, R0 * 1.04, C.Interior);
				FCrater Ex;   // burr: the plug drags the exit edge out
				Ex.Radius = R0 * 1.3; Ex.Depth = 0.0; Ex.LiftAmp = FMath::Min(0.3 * C.T, 0.4); Ex.Irregular = 0.15; Ex.Salt = 43; Ex.bSkin = false;
				CarveCrater(C, Q, NQ, Ex);
			}
			// slight dish around the hole
			TArray<int32> V2;
			TriVerts(C.Mesh, Tris, V2);
			for (int32 V : V2)
			{
				if (!C.Mesh.IsVertex(V)) continue;
				const FVector3d Pos = C.Mesh.GetVertex(V);
				if (!InSlab(Pos)) continue;
				const FVector3d Ln = Pos - C.P;
				const double Rn = (Ln - C.N * Ln.Dot(C.N)).Length();
				if (Rn < Rd && Dish > 0) { const double U = Rn / Rd; C.Mesh.SetVertex(V, Pos - C.N * (0.5 * Dish * (1 - U) * (1 - U) * (1 + 2 * U))); }
			}
			FFrame Fp; Fp.Init(C.P + C.D * (0.5 * C.T + 0.3), C.D, Fd.T1);
			FDynamicMesh3 Plug;
			MakeDisc(Plug, C.Mesh, Fp, R0 * 0.95, FMath::Max(C.T, 0.08), C.HitMat, C.Interior, C.Rng);
			C.AddPiece(MoveTemp(Plug), C.D * (FMath::Max(30.0, 0.8 * double(C.Pen.ExitSpeedMs)) * 100.0) + FVector3d(C.Rng.GetUnitVector()) * 150.0, 0.001);
			// bare steel ring where the paint sheared off
			TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
			TArray<int32> Ring;
			for (int32 T : Tris)
			{
				if (!C.Mesh.IsTriangle(T) || TriMaterial(C.Mesh, T) == C.Interior) continue;
				const FVector3d L = Fd.ToLocal(C.Mesh.GetTriCentroid(T));
				if (InSlab(C.Mesh.GetTriCentroid(T)) && L.Size2D() < R0 * (1.18 + 0.12 * C.Noise.Ang(FMath::Atan2(L.Y, L.X), 3.0, 4.0))) Ring.Add(T);
			}
			if (Ring.Num()) Reskin(C.Mesh, Ring, C.Interior, Fd, 50.0, false);
			RecomputeNormals(C.Mesh, Tris);
			RecordHit(C, float(W), float(R0));
			return;
		}

		// ── 3) tears: NPet radial slits from the rim, walked along mesh edges and cut open ──
		TArray<double> Ang;
		const double Th0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		for (int32 K = 0; K < NPet; ++K) Ang.Add(Th0 + 2.0 * UE_DOUBLE_PI * (K + C.Rng.FRandRange(-0.22f, 0.22f)) / NPet);
		TArray<double> TipR;
		for (int32 K = 0; K < NPet; ++K) TipR.Add(Rhinge * C.Rng.FRandRange(0.8f, 1.25f));
		TArray<FVector2d> Tip;
		for (int32 K = 0; K < NPet; ++K) Tip.Add(FVector2d(FMath::Cos(Ang[K]), FMath::Sin(Ang[K])) * TipR[K]);
		TArray<TArray<int32>> Loops;
		bool bClean = false;
		BoundaryLoopsNear(C.Mesh, Around, Loops, bClean);
		TSet<int32> TearVerts;
		bool bTipSet[16] = { false };
		for (TArray<int32>& Loop : Loops)
		{
			if (Loop.Num() < 3 || C.ElapsedMs() > 18.0) continue;
			FVector3d Lc = FVector3d::Zero();
			for (int32 V : Loop) Lc += C.Mesh.GetVertex(V);
			Lc /= Loop.Num();
			if (Fd.ToLocal(Lc).Size2D() > 1.5 * R0 + 0.5) continue;   // not this hole's rim
			// this skin's normal (faces of the loop)
			FVector3d Sn = FVector3d::Zero();
			for (int32 V : Loop) C.Mesh.EnumerateVertexTriangles(V, [&](int32 T) { double A; Sn += TriNormalArea(C.Mesh, T, A) * A; });
			Sn = Sn.GetSafeNormal();
			if (Sn.SquaredLength() < 0.5) Sn = C.N;
			for (int32 K = 0; K < NPet && K < 16; ++K)
			{
				int32 Start = -1;
				double BestD = 1e18;
				for (int32 V : Loop)
				{
					const FVector3d L = Fd.ToLocal(C.Mesh.GetVertex(V));
					double Dth = FMath::Atan2(L.Y, L.X) - Ang[K];
					while (Dth > UE_DOUBLE_PI) Dth -= 2 * UE_DOUBLE_PI;
					while (Dth < -UE_DOUBLE_PI) Dth += 2 * UE_DOUBLE_PI;
					if (FMath::Abs(Dth) < BestD && !TearVerts.Contains(V)) { BestD = FMath::Abs(Dth); Start = V; }
				}
				if (Start < 0) continue;
				const FVector3d Ls = Fd.ToLocal(C.Mesh.GetVertex(Start));
				const FVector3d Target = Fd.FromLocal(FVector3d(Tip[K].X, Tip[K].Y, Ls.Z));
				TArray<int32> Path;
				WalkEdgePath(C.Mesh, Start, Target, Sn, C.Noise, C.Prm.TearWiggle * Rhinge, 11.0 + K, 0.3 * Rf.H0, &TearVerts, Path);
				if (Path.Num() < 2) continue;
				SplitAlongPath(C.Mesh, Path, Sn, true, nullptr);
				for (int32 V : Path) TearVerts.Add(V);
				if (!bTipSet[K])
				{
					const FVector3d Le = Fd.ToLocal(C.Mesh.GetVertex(Path.Last()));
					Tip[K] = FVector2d(Le.X, Le.Y);
					bTipSet[K] = true;
				}
			}
		}
		C.Mark(TEXT("m.tears"));

		// ── 4) petals rotate about their hinge chords (curl toward the exit), plus the dish ──
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
		TArray<int32> V3;
		TriVerts(C.Mesh, Tris, V3);
		auto SectorOf = [&](double Th)
		{
			double D0 = Th - Ang[0];
			while (D0 < 0) D0 += 2 * UE_DOUBLE_PI;
			while (D0 >= 2 * UE_DOUBLE_PI) D0 -= 2 * UE_DOUBLE_PI;
			for (int32 K = 1; K < NPet; ++K) if (D0 < Ang[K] - Ang[0]) return K - 1;
			return NPet - 1;
		};
		// petals = the pieces of sheet the slits separate inside the tear radius (flood, not the nominal tear angles:
		// a wiggled slit would otherwise hand a strip of one petal to its neighbour and tear triangles across the slit)
		TMap<int32, int32> VSector;
		{
			double RMin = 1e18;
			for (const FVector2d& Tp : Tip) RMin = FMath::Min(RMin, Tp.Length());
			const double RFlood = 0.92 * RMin;
			TArray<int32> Inner;
			for (int32 T : Tris)
				if (C.Mesh.IsTriangle(T) && Fd.ToLocal(C.Mesh.GetTriCentroid(T)).Size2D() < RFlood && InSlab(C.Mesh.GetTriCentroid(T))) Inner.Add(T);
			TArray<TArray<int32>> Comps;
			Components(C.Mesh, &Inner, Comps);
			for (const TArray<int32>& Cp : Comps)
			{
				double Sx = 0, Sy = 0;
				for (int32 T : Cp) { const FVector3d L = Fd.ToLocal(C.Mesh.GetTriCentroid(T)); const double Th = FMath::Atan2(L.Y, L.X); Sx += FMath::Cos(Th); Sy += FMath::Sin(Th); }
				const int32 K = SectorOf(FMath::Atan2(Sy, Sx));
				for (int32 T : Cp) { const FIndex3i Tv = C.Mesh.GetTriangle(T); for (int32 Q = 0; Q < 3; ++Q) VSector.Add(Tv[Q], K); }
			}
		}
		TArray<TPair<int32, FVector3d>> Moves;
		for (int32 V : V3)
		{
			if (!C.Mesh.IsVertex(V)) continue;
			const FVector3d Pos = C.Mesh.GetVertex(V);
			if (!InSlab(Pos)) continue;
			// split copies have no P0 entry: they share the original's position
			const FVector3d* Orig = P0.Find(V);
			const FVector3d Po = Orig ? *Orig : Pos;
			const FVector3d Ln = Po - C.P;
			const double Rn = (Ln - C.N * Ln.Dot(C.N)).Length();
			FVector3d Disp = FVector3d::Zero();
			if (Rn < Rd && Dish > 0)
			{
				const double U = Rn / Rd;
				Disp -= C.N * (Dish * (1 - U) * (1 - U) * (1 + 2 * U));
			}
			const FVector3d L = Fd.ToLocal(Po);
			if (L.Size2D() < Rhinge * 1.6)
			{
				// which petal: its piece inside the tear radius, else (near the hinges) its angle
				const int32* Ks = VSector.Find(V);
				const int32 K = Ks ? *Ks : SectorOf(FMath::Atan2(L.Y, L.X));
				const FVector2d A = Tip[K], B = Tip[(K + 1) % NPet];
				FVector2d Mi(-(B - A).Y, (B - A).X);
				Mi = Mi.GetSafeNormal();
				if (Mi.Dot(-A) < 0) Mi = -Mi;   // inward (toward the hole centre)
				const double Hc = -A.Dot(Mi);    // chord's distance from the centre
				const double S = (FVector2d(L.X, L.Y) - A).Dot(Mi);
				if (S > 0 && Hc > 0.02)
				{
					const double Lp = Hc;
					const double PhiK = Phi * (1.0 + 0.18 * C.Noise.Ang(Ang[K], 1.0, 21.0));
					const double Ps = PhiK * FMath::Min(S / Lp, 1.3);
					const double Rc = Lp / FMath::Max(PhiK, 0.05);
					const double Sp = Rc * FMath::Sin(Ps), Z = Rc * (1.0 - FMath::Cos(Ps));
					const double Hd = FMath::Clamp(L.Z, -0.2, C.T + 0.2);   // depth into the sheet (both skins bend as one)
					const FVector3d M3 = Fd.T1 * Mi.X + Fd.T2 * Mi.Y;
					Disp += M3 * (Sp - S - Hd * FMath::Sin(Ps)) + C.D * (Z + Hd * FMath::Cos(Ps) - Hd);
					// torn edges flare a little and the petal twists (ragged)
					Disp += C.D * (0.08 * Lp * C.Noise.Value3(FVector3d(L.X, L.Y, 0) / FMath::Max(0.3 * Rhinge, 0.05) + FVector3d(3.3, 0, 0)) * FMath::Min(S / Lp, 1.0));
				}
			}
			if (!Disp.IsZero()) Moves.Add(TPair<int32, FVector3d>(V, Pos + Disp - (Pos - Po)));
		}
		for (const auto& Mv : Moves) C.Mesh.SetVertex(Mv.Key, Mv.Value);
		C.Mark(TEXT("m.bend"));
		RecomputeNormals(C.Mesh, Tris);
		// ── 5) bare metal: torn edges and the chipped ring at the petal roots ──
		{
			TArray<int32> Ring;
			for (int32 T : Tris)
			{
				if (!C.Mesh.IsTriangle(T) || TriMaterial(C.Mesh, T) == C.Interior) continue;
				const FIndex3i Tv = C.Mesh.GetTriangle(T);
				const FIndex3i Te = C.Mesh.GetTriEdges(T);
				const bool bEdge = C.Mesh.IsBoundaryEdge(Te.A) || C.Mesh.IsBoundaryEdge(Te.B) || C.Mesh.IsBoundaryEdge(Te.C);
				const FVector3d Cn = C.Mesh.GetTriCentroid(T);
				const FVector3d* Po = P0.Find(Tv.A);
				const FVector3d L = Fd.ToLocal(Po ? *Po : Cn);
				const double Th = FMath::Atan2(L.Y, L.X);
				const bool bRoot = L.Size2D() > Rhinge * 0.85 && L.Size2D() < Rhinge * (1.12 + 0.15 * C.Noise.Ang(Th, 3.0, 4.0));
				double Ar;
				const bool bEntryFace = TriNormalArea(C.Mesh, T, Ar).Dot(C.N) > 0.3;   // paint chips off the struck face
				// petals keep their paint (a petal is only a few triangles: an edge band would strip it all); the paint
				// chips off in a ring at the petal roots on the struck face
				(void)bEdge;   // petal tips touch the core rim: marking rim triangles would strip whole (few-triangle) petals
				if (bRoot && bEntryFace && InSlab(Cn)) Ring.Add(T);
			}
			if (Ring.Num()) Reskin(C.Mesh, Ring, C.Interior, Fd, 50.0, false);
		}
		C.bChanged = true;
		RecordHit(C, float(W), float(Rhinge));
	}
}

	using namespace OpsImpl;

	FSheetMode ClassifySheetHit(const FMaterialParams& Mat, const FLocalHit& Hit)
	{
		const double T = EffectiveThicknessCm(Mat, Hit.ThicknessCm);
		const FBRPenetration Pen = (Hit.Pen.EntryRadiusCm <= 0.f && Hit.Pen.DepositedJ <= 0.f && !Hit.Pen.bPerforates) ? Penetrate(Mat, Hit.World, Hit.ThicknessCm) : Hit.Pen;
		const double Cal = Hit.World.DiameterM > 1e-4f ? Hit.World.DiameterM * 100.0 : 0.9;
		const double M = Hit.World.MassKg > 1e-5f ? Hit.World.MassKg : 0.008;
		return MtlClassify(Mat, Hit, T, Cal, M, Hit.World.SpeedMs, Pen);
	}
}
