// WAVE 3 (MATS): soil crater / dig generator. Soil MESHES (berms B_0 / B_1, any static mesh classified soil) dig through
// ApplyDamage(Soil) -> SoilHit; TERRAIN's deformable heightfield patches can call the same pure core (PlanSoilCrater +
// DigHeightfield, declared in BRMeshOps.h).
//
// Physics (cohesionless dry sand / loam; numbers are penetration.json "soil.*" knobs):
//  - Crater size from the deposited energy: granular impact craters scale as D ~ E^(1/4) (Uehara, Ambroso, Ojha & Durian
//    2003, PRL 90:194301 "Low-speed impact craters in loose granular media"; Walsh et al. 2003, PRL 91:104301; de Vet &
//    de Bruyn 2007, PRE 76:041306). D = craterK x E^craterExp cm; craterK 1.4 gives 9 mm (500 J) ~6.6 cm, 5.56 (1.7 kJ)
//    ~9 cm, .308 (3.5 kJ) ~11 cm, .50 BMG (17 kJ) ~16 cm. Gravity-regime point-source scaling (Holsapple 1993, dry sand
//    K1 0.13 / mu 0.41) predicts litres for a rifle bullet: it over-predicts because a bullet buries its energy 10-70 cm
//    deep (BRMeshOpsPenetration.cpp, FM 3-06.11 7-3b) instead of releasing it at the surface, so the visible bowl is the
//    collapsed entry funnel, not an explosion crater.
//  - Bowl depth = depthRatio x D (shallow bowls: dry sand cannot hold walls steeper than its angle of repose, 30-35 deg,
//    Al-Hashemi & Al-Amoudi 2018, Powder Technol. 330:397). Oblique (grazing) shots stretch the crater along the shot
//    (aspect 1/sqrt(sin a), max soil.maxAniso) and slide it downrange.
//  - Ejecta: rimFrac of the excavated volume is laid down as a blanket of thickness ~ (r/R)^-3 out to rimReach x R
//    (McGetchin, Settle & Head 1973, EPSL 20:226), biased downrange for oblique shots; clumpFrac leaves as soil clumps
//    (pieces, material "soil_clump"), the rest is dust (FX).
//  - Slumping: every slope this dig made steeper than the angle of repose relaxes (mass-conserving "thermal erosion" on the
//    grid); steeper slopes that existed before the hit (compacted, cohesive berm faces) are kept.
//  - Depth accumulates: each hit carves relative to the CURRENT surface; meshes keep >= soil.keepCm of material under
//    the floor (measured along -up), heightfields take an optional MinHeights (bedrock / patch floor).
// Penetration depth itself is BRMeshOpsPenetration.cpp's Poncelet soil fit (FM 3-06.11: .50 ball 28 in packed earth;
// 5.56 single hit 18-36 cm checked in BR.MeshOps.Penetration).
//
// Pure geometry, worker-thread safe (no UObject / registry / logging).
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include <limits>

namespace BRMeshOps
{
	FSoilCraterPlan PlanSoilCrater(const FMaterialParams& S, const FBRDestHit& Hit, const FBRPenetration& Pen, const FVector3d& DirZUp, int32 Seed, const FVector3d& SurfaceNZUp)
	{
		FSoilCraterPlan P;
		const double Mb = Hit.MassKg > 1e-5f ? double(Hit.MassKg) : 0.008;
		const double Ekin = Hit.EnergyJ > 0.f ? double(Hit.EnergyJ) : 0.5 * Mb * FMath::Square(double(Hit.SpeedMs));
		const double E = FMath::Max(1.0, Pen.DepositedJ > 0.f ? double(Pen.DepositedJ) : Ekin);
		const double Strength = FMath::Max(0.05, S.Strength);
		const double D = S.SoilCraterK * FMath::Pow(E, S.SoilCraterExp) / FMath::Pow(Strength, 0.25);
		P.RadiusCm = FMath::Clamp(0.5 * D, 0.5, 60.0);
		const FVector3d Dir = DirZUp.GetSafeNormal();
		const FVector3d Ns = SurfaceNZUp.GetSafeNormal().SquaredLength() > 0.5 ? SurfaceNZUp.GetSafeNormal() : FVector3d::UnitZ();
		// incidence: sine of the angle between the shot and the surface plane
		const double SinA = FMath::Clamp(-Dir.Dot(Ns), 0.03, 1.0);
		P.Aniso = FMath::Clamp(1.0 / FMath::Sqrt(SinA), 1.0, FMath::Max(1.0, S.SoilMaxAniso));
		const FVector2d H(Dir.X, Dir.Y);
		P.MajorDir = H.SquaredLength() > 1e-6 ? H.GetSafeNormal() : FVector2d(1, 0);
		P.ForwardCm = 0.6 * P.RadiusCm * (P.Aniso - 1.0);
		P.Power = 2.0;
		// grazing shots plough a shallower furrow
		P.DepthCm = S.SoilDepthRatio * D * (0.45 + 0.55 * SinA);
		P.ReposeTan = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(S.SoilReposeDeg, 10.0, 80.0)));
		// a freshly cut wall may stand at most ~1.5x the repose slope before slumping (the bowl profile's rim slope is 2 D/R)
		P.DepthCm = FMath::Min(P.DepthCm, 0.75 * P.ReposeTan * P.RadiusCm);
		P.VolumeCm3 = UE_DOUBLE_PI * P.RadiusCm * P.RadiusCm * P.Aniso * P.DepthCm * P.Power / (P.Power + 2.0);
		P.RimFrac = FMath::Clamp(S.SoilRimFrac, 0.0, 1.0);
		P.ClumpFrac = FMath::Clamp(S.SoilClumpFrac, 0.0, 1.0 - P.RimFrac);
		// round 2: the bullet's track and temporary cavity (20-90 cm deep, BRMeshOpsPenetration.cpp) collapse in loose
		// soil: the surface subsides by that volume on top of the bowl (compaction - it is not ejecta, so the rim share
		// shrinks). soil.channelCm3PerJ is calibrated to QA's range observation: a sand backstop shows a 15-30 cm pocket
		// after a few hundred rifle rounds into one spot (our bowl-only model dug 6.5 cm for 200).
		const double Vch = FMath::Max(0.0, S.SoilChannelCm3PerJ) * E;
		if (Vch > 0.0 && P.VolumeCm3 > 1e-3)
		{
			const double Vt = P.VolumeCm3 + Vch;
			const double Shape = UE_DOUBLE_PI * P.Aniso * P.Power / (P.Power + 2.0);   // V = Shape x R^2 x D
			const double DCapK = 0.75 * P.ReposeTan;                                     // D <= DCapK x R
			const double Dn = Vt / (Shape * P.RadiusCm * P.RadiusCm);
			if (Dn <= DCapK * P.RadiusCm) P.DepthCm = Dn;
			else
			{
				P.RadiusCm = FMath::Clamp(FMath::Pow(Vt / (Shape * DCapK), 1.0 / 3.0), P.RadiusCm, 60.0);   // wider funnel at the repose slope
				P.DepthCm = DCapK * P.RadiusCm;
			}
			P.RimFrac *= P.VolumeCm3 / Vt;
			P.ClumpFrac *= P.VolumeCm3 / Vt;
			P.ForwardCm = 0.6 * P.RadiusCm * (P.Aniso - 1.0);
			P.VolumeCm3 = Vt;
		}
		P.RimReach = FMath::Clamp(S.SoilRimReach, 1.2, 5.0);
		P.ClumpCm = FMath::Clamp(S.SoilClumpCm * FMath::Pow(E / 1700.0, 1.0 / 6.0), 1.2, 8.0);
		P.EjectaMs = FMath::Clamp(S.SoilEjectaMs * FMath::Pow(E / 1700.0, 0.25), 0.8, 14.0);
		P.Irregular = FMath::Clamp(S.SoilIrregular, 0.0, 0.6);
		P.Seed = Seed;
		return P;
	}

	FSoilDigResult DigHeightfield(TArrayView<float> Heights, int32 Nx, int32 Ny, double Cell, const FVector2d& Imp, const FSoilCraterPlan& P, TArrayView<const float> MinHeights)
	{
		FSoilDigResult R;
		if (Nx <= 0 || Ny <= 0 || Heights.Num() < Nx * Ny || !(Cell > 0.0) || P.RadiusCm <= 0.0) return R;
		const bool bMin = MinHeights.Num() >= Nx * Ny;
		const FVector2d M = P.MajorDir.SquaredLength() > 1e-8 ? P.MajorDir.GetSafeNormal() : FVector2d(1, 0);
		const FVector2d Mp(-M.Y, M.X);
		const FVector2d Ctr = Imp + M * P.ForwardCm;
		const double Rin = P.InfluenceCm() + 2.0 * Cell;
		const int32 X0 = FMath::Clamp(FMath::FloorToInt((Ctr.X - Rin) / Cell), 0, Nx - 1), X1 = FMath::Clamp(FMath::CeilToInt((Ctr.X + Rin) / Cell), 0, Nx - 1);
		const int32 Y0 = FMath::Clamp(FMath::FloorToInt((Ctr.Y - Rin) / Cell), 0, Ny - 1), Y1 = FMath::Clamp(FMath::CeilToInt((Ctr.Y + Rin) / Cell), 0, Ny - 1);
		const int32 W = X1 - X0 + 1, Hh = Y1 - Y0 + 1;
		if (W <= 0 || Hh <= 0) return R;
		R.Touched = FIntRect(X0, Y0, X1 + 1, Y1 + 1);
		auto Idx = [Nx](int32 X, int32 Y) { return Y * Nx + X; };
		TArray<float> Before;
		Before.SetNumUninitialized(W * Hh);
		for (int32 Y = Y0; Y <= Y1; ++Y) for (int32 X = X0; X <= X1; ++X) Before[(Y - Y0) * W + (X - X0)] = Heights[Idx(X, Y)];
		auto Valid = [&](int32 X, int32 Y) { return FMath::IsFinite(Heights[Idx(X, Y)]); };
		// cells the carve / ejecta touched by this hit: their walls relax to the angle of repose
		TArray<uint8> Dist;
		Dist.SetNumZeroed(W * Hh);
		auto Li = [&](int32 X, int32 Y) { return (Y - Y0) * W + (X - X0); };
		const Local::FNoise Nz(uint32(P.Seed) * 2654435761u + 7u);
		const double A = FMath::Max(1.0, P.Aniso);
		// elliptical metric: u = distance / outline radius (1 = rim)
		auto PolarAt = [&](const FVector2d& Pt, double& OutTh)
		{
			const FVector2d D = Pt - Ctr;
			const double Ax = D.Dot(M) / A, By = D.Dot(Mp);
			OutTh = FMath::Atan2(By, Ax);
			return FMath::Sqrt(Ax * Ax + By * By);
		};
		auto Polar = [&](int32 X, int32 Y, double& OutTh) { return PolarAt(FVector2d(X * Cell, Y * Cell), OutTh); };
		const double CellA = Cell * Cell;
		// coarse grids (terrain tiles at 5-10 cm vs a 9 cm bullet crater): every cell takes the AVERAGE of the profile over
		// its area (Sub x Sub samples), so the dug volume does not depend on where the impact falls between cell centres
		const int32 Sub = FMath::Clamp(FMath::CeilToInt(2.5 * Cell / FMath::Max(P.RadiusCm, 0.1)), 1, 6);
		auto CellMean = [&](int32 X, int32 Y, const TFunctionRef<double(double U, double Th)>& F)
		{
			if (Sub == 1) { double Th; const double Rho = Polar(X, Y, Th); return F(Rho, Th); }
			double S = 0;
			for (int32 Sy = 0; Sy < Sub; ++Sy) for (int32 Sx = 0; Sx < Sub; ++Sx)
			{
				double Th;
				const double Rho = PolarAt(FVector2d((X + (Sx + 0.5) / Sub - 0.5) * Cell, (Y + (Sy + 0.5) / Sub - 0.5) * Cell), Th);
				S += F(Rho, Th);
			}
			return S / (Sub * Sub);
		};

		// 1) carve the bowl (relative to the current surface)
		double Removed = 0;
		for (int32 Y = Y0; Y <= Y1; ++Y)
			for (int32 X = X0; X <= X1; ++X)
			{
				if (!Valid(X, Y)) continue;
				const double Prof = CellMean(X, Y, [&](double Rho, double Th)
				{
					const double Rt = P.RadiusCm * FMath::Max(0.4, 1.0 + P.Irregular * Nz.Ang(Th, 1.3, 11.0));
					const double U = Rho / Rt;
					return U < 1.0 ? 1.0 - FMath::Pow(U, P.Power) : 0.0;
				});
				if (Prof <= 0.0) continue;
				const double Jit = 1.0 + 0.12 * Nz.Value3(FVector3d(X * Cell / P.RadiusCm * 2.0, Y * Cell / P.RadiusCm * 2.0, 5.0));
				const double Dd = P.DepthCm * Prof * Jit;
				float& Hc = Heights[Idx(X, Y)];
				double NewH = double(Hc) - Dd;
				if (bMin && FMath::IsFinite(MinHeights[Idx(X, Y)])) NewH = FMath::Max(NewH, double(MinHeights[Idx(X, Y)]));
				if (NewH < Hc)
				{
					Removed += (double(Hc) - NewH) * CellA;
					Hc = float(NewH);
					Dist[Li(X, Y)] = 1;
				}
			}
		R.RemovedCm3 = Removed;

		// 2) ejecta rim: t ~ u^-3 for 1 <= u <= RimReach (smooth onset just inside the rim), forward-biased for oblique shots
		const double Bias = FMath::Clamp((A - 1.0) / (A + 1.0) * 1.2, 0.0, 0.7);
		auto Shape = [&](double U, double Th)
		{
			if (U < 0.8 || U > P.RimReach) return 0.0;
			const double On = FMath::SmoothStep(0.8, 1.05, U);
			const double Off = 1.0 - FMath::SmoothStep(P.RimReach * 0.8, P.RimReach, U);
			return On * Off * FMath::Pow(FMath::Max(U, 1.0), -3.0) * (1.0 + Bias * FMath::Cos(Th)) * (1.0 + 0.3 * Nz.Ang(Th, 3.0, 23.0));
		};
		const double RimVol = P.RimFrac * Removed;
		if (RimVol > 0)
		{
			TArray<double> Sh;
			Sh.SetNumZeroed(W * Hh);
			double Sum = 0;
			for (int32 Y = Y0; Y <= Y1; ++Y) for (int32 X = X0; X <= X1; ++X)
			{
				if (!Valid(X, Y)) continue;
				const double V = CellMean(X, Y, [&](double Rho, double Th) { return FMath::Max(0.0, Shape(Rho / P.RadiusCm, Th)); });
				Sh[Li(X, Y)] = V;
				Sum += V * CellA;
			}
			if (Sum > 1e-9)
			{
				const double T0 = RimVol / Sum;
				for (int32 Y = Y0; Y <= Y1; ++Y) for (int32 X = X0; X <= X1; ++X)
				{
					if (!Valid(X, Y)) continue;
					const double T = T0 * Sh[Li(X, Y)];
					if (T > 0) { Heights[Idx(X, Y)] += float(T); if (T > 1e-3) Dist[Li(X, Y)] = 1; }
				}
				R.RimCm3 = RimVol;
			}
		}
		R.EjectedCm3 = FMath::Max(0.0, Removed - R.RimCm3);

		// 3) slump: relax slopes the dig made steeper than the angle of repose (Gauss-Seidel sweeps, 8-neighbourhood,
		//    mass conserving). A pair touching a cell the carve / ejecta changed may stand at the repose slope; other
		//    pairs keep max(repose, their slope before this hit) - an undercut cohesive face only slumps where undercut.
		static const int32 Dx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
		static const int32 Dy[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
		const double Len[8] = { Cell, Cell, Cell, Cell, Cell * UE_DOUBLE_SQRT_2, Cell * UE_DOUBLE_SQRT_2, Cell * UE_DOUBLE_SQRT_2, Cell * UE_DOUBLE_SQRT_2 };
		double Slumped = 0;
		for (int32 Sweep = 0; Sweep < 40; ++Sweep)
		{
			double MaxEx = 0;
			const bool bRev = (Sweep & 1) != 0;
			for (int32 Yi = 0; Yi < Hh; ++Yi)
				for (int32 Xi = 0; Xi < W; ++Xi)
				{
					const int32 X = X0 + (bRev ? W - 1 - Xi : Xi), Y = Y0 + (bRev ? Hh - 1 - Yi : Yi);
					if (!Valid(X, Y)) continue;
					float& Hi = Heights[Idx(X, Y)];
					const float Bi = Before[(Y - Y0) * W + (X - X0)];
					for (int32 K = 0; K < 8; ++K)
					{
						const int32 Xj = X + Dx[K], Yj = Y + Dy[K];
						if (Xj < X0 || Xj > X1 || Yj < Y0 || Yj > Y1 || !Valid(Xj, Yj)) continue;
						float& Hj = Heights[Idx(Xj, Yj)];
						const float Bj = Before[(Yj - Y0) * W + (Xj - X0)];
						const bool bDisturbed = Dist[Li(X, Y)] || Dist[Li(Xj, Yj)];
						const double Pre = (!bDisturbed && FMath::IsFinite(Bi) && FMath::IsFinite(Bj)) ? double(Bi - Bj) / Len[K] : 0.0;
						const double Allowed = FMath::Max(P.ReposeTan, Pre);
						const double Ex = double(Hi - Hj) - Allowed * Len[K];
						if (Ex <= 1e-4) continue;
						double Mv = Ex * 0.4;   // Gauss-Seidel share (0.2-0.4 converge to the same slopes; 0.4 in ~1/2 the sweeps of 0.2)
						if (bMin && FMath::IsFinite(MinHeights[Idx(X, Y)])) Mv = FMath::Min(Mv, FMath::Max(0.0, double(Hi) - double(MinHeights[Idx(X, Y)])));
						if (Mv <= 0) continue;
						Hi -= float(Mv);
						Hj += float(Mv);
						Slumped += Mv * CellA;
						MaxEx = FMath::Max(MaxEx, Ex);
					}
				}
			if (MaxEx < 0.02) break;
		}
		R.SlumpedCm3 = Slumped;

		for (int32 Y = Y0; Y <= Y1; ++Y) for (int32 X = X0; X <= X1; ++X)
		{
			const float B = Before[(Y - Y0) * W + (X - X0)], Hn = Heights[Idx(X, Y)];
			if (!FMath::IsFinite(B) || !FMath::IsFinite(Hn)) continue;
			if (FMath::Abs(Hn - B) > 1e-4f) ++R.CellsChanged;
			R.MaxDepthCm = FMath::Max(R.MaxDepthCm, double(B - Hn));
		}
		return R;
	}

namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	static float SoilBilinear(const TArray<float>& G, int32 N, double Gx, double Gy)
	{
		const int32 X = FMath::FloorToInt(Gx), Y = FMath::FloorToInt(Gy);
		const double Fx = Gx - X, Fy = Gy - Y;
		double S = 0, Wt = 0;
		for (int32 K = 0; K < 4; ++K)
		{
			const int32 Xi = X + (K & 1), Yi = Y + (K >> 1);
			if (Xi < 0 || Yi < 0 || Xi >= N || Yi >= N) continue;
			const float V = G[Yi * N + Xi];
			if (!FMath::IsFinite(V)) continue;
			const double Wk = ((K & 1) ? Fx : 1.0 - Fx) * ((K >> 1) ? Fy : 1.0 - Fy);
			S += V * Wk;
			Wt += Wk;
		}
		return Wt > 1e-6 ? float(S / Wt) : 0.f;
	}

	void SoilHit(FCtx& C)
	{
		// a small soil mesh is a clod / clump: it crumbles (pulp model) instead of cratering
		{
			const FAxisAlignedBox3d Bx = Bounds(C.Mesh);
			if (C.Mesh.TriangleCount() < 6000 && Bx.MaxDim() < 60.0) { PulpHit(C); return; }
		}
		const FVector3d Up = C.Up.GetSafeNormal().SquaredLength() > 0.5 ? C.Up.GetSafeNormal() : FVector3d::UnitZ();
		const FVector3d Ns = AverageNormal(C, C.P, C.N, 6.0);
		// gravity frame on (near) level ground; on berm faces / slopes steeper than ~30 deg the dig works along the face
		// normal: a vertical heightfield on a steep face would push the surface straight down and smear its texture into
		// vertical streaks (seen in game on Berm_0)
		const FVector3d Nf = Ns.Dot(Up) > 0.85 ? Up : Ns;
		FVector3d Hint = C.D - Nf * C.D.Dot(Nf);
		if (Hint.SquaredLength() < 1e-6) Hint = FVector3d::UnitX();
		FFrame F;
		F.Init(C.P, Nf, Hint.GetSafeNormal());
		const FVector3d DirL(C.D.Dot(F.T1), C.D.Dot(F.T2), C.D.Dot(F.N));
		const FVector3d SurfL(Ns.Dot(F.T1), Ns.Dot(F.T2), Ns.Dot(F.N));
		const FSoilCraterPlan Plan = PlanSoilCrater(C.Prm, C.Hit.World, C.Pen, DirL, C.Hit.Seed, SurfL);

		// grid around the impact (frame XY), cell ~ R/3
		const double Rin = FMath::Min(Plan.InfluenceCm() + 1.0, 48.0);
		int32 N = FMath::Clamp(FMath::CeilToInt(2.0 * Rin / FMath::Clamp(Plan.RadiusCm / 3.0 * C.Coarsen, 0.45, 3.0)) + 1, 9, 97);
		const double Cell = 2.0 * Rin / (N - 1);
		C.Mark(TEXT("s.plan"));

		// refine so the bowl and its rim can be represented
		FRefine Rf;
		Rf.Region = FCapsule{ C.P + Nf * (0.4 * Rin + 1.0), C.P - Nf * (Plan.DepthCm + 0.4 * Rin + 1.0), Rin };
		Rf.AxisP = C.P;
		Rf.AxisD = Nf;
		Rf.H0 = FMath::Max(Cell * 1.25, 0.3) * C.Coarsen;
		Rf.FlatRadius = Plan.RadiusCm * Plan.Aniso * 1.3;
		Rf.Growth = 0.35;
		Rf.HMax = FMath::Max(Rin / 2.5, Rf.H0);
		Rf.MaxSplits = 1200;
		Rf.Scope = C.Sc();
		{
			TArray<int32> Pre;
			TrianglesInCapsule(C.Mesh, Rf.Region, Pre, C.Sc());
			WeldBoundaryLocal(C.Mesh, Pre, 0.01);
		}
		Refine(C.Mesh, Rf);
		C.Mark(TEXT("s.refine"));

		TArray<int32> Region, Top;
		TrianglesInCapsule(C.Mesh, FCapsule{ Rf.Region.A, Rf.Region.B, Rin * 1.02 }, Region, C.Sc());
		for (int32 T : Region) { double Ar; if (TriNormalArea(C.Mesh, T, Ar).Dot(Nf) > 0.05 && Ar > 0) Top.Add(T); }
		if (Top.Num() == 0) return;

		// rasterise the upward-facing surface into the grid (highest surface wins)
		TArray<float> Hgt;
		Hgt.Init(std::numeric_limits<float>::quiet_NaN(), N * N);
		auto ToGrid = [&](const FVector3d& P) { const FVector3d L = F.ToLocal(P); return FVector3d((L.X + Rin) / Cell, (L.Y + Rin) / Cell, L.Z); };
		for (int32 T : Top)
		{
			FVector3d A, B, Cc;
			C.Mesh.GetTriVertices(T, A, B, Cc);
			const FVector3d Ga = ToGrid(A), Gb = ToGrid(B), Gc = ToGrid(Cc);
			const int32 Xa = FMath::Max(0, FMath::FloorToInt(FMath::Min3(Ga.X, Gb.X, Gc.X))), Xb = FMath::Min(N - 1, FMath::CeilToInt(FMath::Max3(Ga.X, Gb.X, Gc.X)));
			const int32 Ya = FMath::Max(0, FMath::FloorToInt(FMath::Min3(Ga.Y, Gb.Y, Gc.Y))), Yb = FMath::Min(N - 1, FMath::CeilToInt(FMath::Max3(Ga.Y, Gb.Y, Gc.Y)));
			const double Den = (Gb.Y - Gc.Y) * (Ga.X - Gc.X) + (Gc.X - Gb.X) * (Ga.Y - Gc.Y);
			if (FMath::Abs(Den) < 1e-12) continue;
			for (int32 Y = Ya; Y <= Yb; ++Y)
				for (int32 X = Xa; X <= Xb; ++X)
				{
					const double L1 = ((Gb.Y - Gc.Y) * (X - Gc.X) + (Gc.X - Gb.X) * (Y - Gc.Y)) / Den;
					const double L2 = ((Gc.Y - Ga.Y) * (X - Gc.X) + (Ga.X - Gc.X) * (Y - Gc.Y)) / Den;
					const double L3 = 1.0 - L1 - L2;
					if (L1 < -1e-6 || L2 < -1e-6 || L3 < -1e-6) continue;
					const float Z = float(L1 * Ga.Z + L2 * Gb.Z + L3 * Gc.Z);
					float& H = Hgt[Y * N + X];
					if (!FMath::IsFinite(H) || Z > H) H = Z;
				}
		}
		// floor: keep soil.keepCm of material under the dig (berm thickness along -up at the impact)
		const float Th = MeasureThicknessCm(C.Mesh, C.P - Nf * 0.05, -Nf, 3000.f);
		const double MaxDig = Th > 0.f ? FMath::Max(0.0, double(Th) - C.Prm.SoilKeepCm) : 150.0;
		TArray<float> MinH;
		MinH.SetNumUninitialized(N * N);
		for (int32 I = 0; I < N * N; ++I) MinH[I] = FMath::IsFinite(Hgt[I]) ? Hgt[I] - float(MaxDig) : Hgt[I];
		const TArray<float> Before = Hgt;
		C.Mark(TEXT("s.raster"));
		const FSoilDigResult Dr = DigHeightfield(Hgt, N, N, Cell, FVector2d(Rin, Rin), Plan, MinH);
		C.Mark(TEXT("s.dig"));
		if (Dr.CellsChanged == 0) return;
		TArray<float> Delta;
		Delta.SetNumUninitialized(N * N);
		for (int32 I = 0; I < N * N; ++I) Delta[I] = (FMath::IsFinite(Hgt[I]) && FMath::IsFinite(Before[I])) ? Hgt[I] - Before[I] : std::numeric_limits<float>::quiet_NaN();

		// displace the surface vertices by the interpolated height change
		TArray<int32> Verts;
		TriVerts(C.Mesh, Top, Verts);
		TMap<int32, float> Moved;
		for (int32 V : Verts)
		{
			const FVector3d Pv = C.Mesh.GetVertex(V);
			const FVector3d G = ToGrid(Pv);
			if (G.X < -0.5 || G.Y < -0.5 || G.X > N - 0.5 || G.Y > N - 0.5) continue;
			const float Dz = SoilBilinear(Delta, N, G.X, G.Y);
			if (FMath::Abs(Dz) < 0.01f) continue;   // sub-0.1 mm slump tails: not worth a normal / tangent rebuild
			// only the surface that was rasterised (not a lower terrace / the far side under it)
			if (FMath::Abs(G.Z - double(SoilBilinear(Before, N, G.X, G.Y))) > 0.75 * Cell + 2.0) continue;
			C.Mesh.SetVertex(V, Pv + Nf * double(Dz));
			Moved.Add(V, Dz);
		}
		if (Moved.Num() == 0) return;
		C.bChanged = true;
		C.Mark(TEXT("s.move"));
		// fresh soil (carved floor / new ejecta) gets the interior (dug-soil) material; other changed triangles re-shade
		TArray<int32> Floor, Rest;
		for (int32 T : Top)
		{
			if (!C.Mesh.IsTriangle(T)) continue;
			const FIndex3i V = C.Mesh.GetTriangle(T);
			int32 Fresh = 0, Any = 0;
			for (int32 K = 0; K < 3; ++K) if (const float* Dz = Moved.Find(V[K])) { ++Any; if (*Dz < -0.12f || *Dz > 0.08f) ++Fresh; }
			if (Fresh == 3 && TriMaterial(C.Mesh, T) != C.Interior) Floor.Add(T);
			else if (Any > 0) Rest.Add(T);
		}
		if (Floor.Num()) Reskin(C.Mesh, Floor, C.Interior, F, 50.0, false);
		if (Rest.Num()) RecomputeNormals(C.Mesh, Rest);
		C.Mark(TEXT("s.skin"));

		// soil clumps thrown out of the crater (pieces of material soil_clump; tiny ones are FX)
		const double ClumpVol = Plan.ClumpFrac * Dr.RemovedCm3;
		const double Each = 0.5 * FMath::Pow(Plan.ClumpCm, 3.0);
		const int32 NClumps = FMath::Clamp(FMath::RoundToInt(ClumpVol / FMath::Max(Each, 0.1)), 0, FMath::Max(0, C.Prm.SoilMaxClumps));
		const FVector3d Major = (F.T1 * Plan.MajorDir.X + F.T2 * Plan.MajorDir.Y).GetSafeNormal();
		static const FName SoilClump(TEXT("soil_clump"));
		for (int32 K = 0; K < NClumps; ++K)
		{
			const double Rr = Plan.RadiusCm * 0.6;
			const FVector3d Pos = C.P + Nf * (0.6 * Plan.ClumpCm + 0.3) + F.T1 * C.Rng.FRandRange(-Rr, Rr) + F.T2 * C.Rng.FRandRange(-Rr, Rr);
			FFrame Fc;
			Fc.Init(Pos, FVector3d(C.Rng.GetUnitVector()), Nf);
			const double Hs = 0.5 * Plan.ClumpCm;
			FDynamicMesh3 Clump;
			MakeChunk(Clump, C.Mesh, Fc, FVector3d(Hs * C.Rng.FRandRange(0.7f, 1.3f), Hs * C.Rng.FRandRange(0.6f, 1.1f), Hs * C.Rng.FRandRange(0.5f, 0.9f)), C.HitMat, C.Interior, C.Rng);
			if (Clump.TriangleCount() < 4) continue;
			const double V = Plan.EjectaMs * C.Rng.FRandRange(0.5f, 1.3f);
			const FVector3d Vel = (Nf * V * C.Rng.FRandRange(0.6f, 1.0f) + Major * V * C.Rng.FRandRange(0.1f, 0.6f) + FVector3d(C.Rng.GetUnitVector()) * V * 0.25) * 100.0;
			C.AddPiece(MoveTemp(Clump), Vel, 0.05, SoilClump);
		}
		C.Mark(TEXT("s.clumps"));
		RecordHit(C, C.Pen.DepositedJ, float(Plan.RadiusCm));
	}
}
}
