// Material-aware breaks (MATERIALS, wave 2): SplitAtPlane (stress failure / snapped member / blast split), TearAt
// (ductile sheet tear for PLASTIC's lattice / petal growth) and MaterialCut, the cellular fracture-surface engine that
// wood snaps (BRMeshOps.cpp WoodHit) also use.
//
// MaterialCut: the break region is a slab |z| < Zmax around the plane (z along N). The slab is cut into convex cells
// (strips along U, split along V; jittered, slightly tilted planes) and every cell gets its OWN break plane (offset +
// tilt). Both halves use the same planes, so they mate exactly. Per material:
//   Wood       cells elongated along the grain (N = grain), heavy-tailed offsets (long splinters), steep tilts (pointed
//              splinter tips), 1-2 slivers released as loose splinters  -> stepped, splintered break instead of a plane
//              (DMM "splinters", AnisoMPM: fibres fail in tension at different places along the grain).
//   Aggregate  concrete / stone / brick: aggregate-sized chunky cells with slanted walls, small offsets, random tilts,
//              fine fbm roughness on every face -> faceted, crumbly fracture surface; crumbs released.
//   Ductile    metal: thin sheets -> sawtooth tear line across the sheet (strips with alternating offsets / shear lips),
//              thick members -> shallow cup-cone.
//   Brittle    glass / ceramic: a few smooth conchoidal facets.   RoughPlane: plane + fbm roughness.
// Every clip is a plane clip with a capped section (Local::ClipKeepNegative); a closed input stays closed (the cells'
// internal faces coincide pairwise inside the solid). A failed cap falls back to the rough plane. Slow cuts keep coarser strips.
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMeshEditor.h"
#include "HAL/PlatformTime.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	EBreakStyle BreakStyleFor(EBRDestMat Mat)
	{
		switch (Mat)
		{
		case EBRDestMat::Wood: case EBRDestMat::Foliage: return EBreakStyle::Wood;
		case EBRDestMat::Concrete: case EBRDestMat::Stone: return EBreakStyle::Aggregate;
		case EBRDestMat::SteelPlate: case EBRDestMat::SheetMetal: return EBreakStyle::Ductile;
		case EBRDestMat::Glass: case EBRDestMat::Ceramic: return EBreakStyle::Brittle;
		default: return EBreakStyle::RoughPlane;
		}
	}

	static bool BrkHasOpenNear(const FDynamicMesh3& M, const FVector3d& O, const FVector3d& N, double Zmax)
	{
		for (int32 E : M.BoundaryEdgeIndicesItr())
		{
			const FIndex2i V = M.GetEdgeV(E);
			if (FMath::Abs((M.GetVertex(V.A) - O).Dot(N)) < Zmax + 1.0) return true;
		}
		return false;
	}

	/** Splits In by the plane: OutNeg keeps the -Nn side, OutPos the +Nn side (one copy). */
	static void BrkSplit(FDynamicMesh3&& In, const FVector3d& O, const FVector3d& Nn, int32 CapMat, int32& Failed, bool bCheck,
	                     FDynamicMesh3& OutNeg, FDynamicMesh3& OutPos, TArray<int32>* CapNeg = nullptr, TArray<int32>* CapPos = nullptr)
	{
		OutPos = In;
		OutNeg = MoveTemp(In);
		if (!ClipKeepNegative(OutNeg, O, Nn, CapMat, CapNeg)) OutNeg = FDynamicMesh3();
		else if (bCheck && OpenEdgesOnPlane(OutNeg, O, Nn) > 0) ++Failed;
		if (!ClipKeepNegative(OutPos, O, -Nn, CapMat, CapPos)) OutPos = FDynamicMesh3();
		else if (bCheck && OpenEdgesOnPlane(OutPos, O, -Nn) > 0) ++Failed;
	}

	/** Cross-section of Src by the plane: 2D extents in (U, V) and the principal in-plane axis. false = no crossing. */
	static bool BrkSection(const FDynamicMesh3& Src, const FVector3d& O, const FVector3d& N, FVector3d& InOutU, double& UMin, double& UMax, double& VMin, double& VMax, FVector3d& OutCtr)
	{
		TArray<FVector3d> Pts;
		for (int32 E : Src.EdgeIndicesItr())
		{
			FVector3d A, B;
			Src.GetEdgeV(E, A, B);
			const double Sa = (A - O).Dot(N), Sb = (B - O).Dot(N);
			if ((Sa < 0) == (Sb < 0)) continue;
			const double T = Sa / (Sa - Sb);
			Pts.Add(A + (B - A) * T);
		}
		if (Pts.Num() < 3) return false;
		FVector3d Ctr = FVector3d::Zero();
		for (const FVector3d& P : Pts) Ctr += P;
		Ctr /= Pts.Num();
		OutCtr = Ctr;
		FVector3d U = InOutU - N * InOutU.Dot(N);
		if (U.SquaredLength() < 1e-6)
		{
			// principal axis of the section points (closed form in an arbitrary in-plane frame)
			FFrame F; F.Init(Ctr, N, FVector3d::UnitX());
			double Sxx = 0, Sxy = 0, Syy = 0;
			for (const FVector3d& P : Pts) { const FVector3d L = F.ToLocal(P); Sxx += L.X * L.X; Sxy += L.X * L.Y; Syy += L.Y * L.Y; }
			const double Phi = 0.5 * FMath::Atan2(2.0 * Sxy, Sxx - Syy);
			U = F.T1 * FMath::Cos(Phi) + F.T2 * FMath::Sin(Phi);
		}
		U = U.GetSafeNormal();
		InOutU = U;
		const FVector3d V = N.Cross(U);
		UMin = VMin = 1e18; UMax = VMax = -1e18;
		for (const FVector3d& P : Pts)
		{
			const double Pu = (P - O).Dot(U), Pv = (P - O).Dot(V);
			UMin = FMath::Min(UMin, Pu); UMax = FMath::Max(UMax, Pu);
			VMin = FMath::Min(VMin, Pv); VMax = FMath::Max(VMax, Pv);
		}
		return true;
	}

	static void BrkRoughPlane(const FDynamicMesh3& Src, const FBreakCut& Cut, double Amp, double Scale, double Spiky, double Elong, FDynamicMesh3& OutNeg, FDynamicMesh3& OutPos)
	{
		OutNeg = Src; OutPos = Src;
		TArray<int32> CapA, CapB;
		ClipKeepNegative(OutNeg, Cut.O, Cut.N, Cut.Interior, &CapA);
		ClipKeepNegative(OutPos, Cut.O, -Cut.N, Cut.Interior, &CapB);
		if (Amp > 0)
		{
			FFrame F; F.Init(Cut.O, Cut.N, Cut.U.SquaredLength() > 0.5 ? Cut.U : FVector3d::UnitX());
			const FNoise Noise(Cut.Seed);
			RoughenCap(OutNeg, CapA, F, Noise, Amp, Scale, Spiky, Elong, 120);
			RoughenCap(OutPos, CapB, F, Noise, Amp, Scale, Spiky, Elong, 120);
		}
	}

	bool MaterialCut(const FDynamicMesh3& Src, const FMaterialParams& Prm, const FBreakCut& Cut, FDynamicMesh3& OutNeg, FDynamicMesh3& OutPos,
	                 TArray<TUniquePtr<FDynamicMesh3>>& OutLoose, TArray<FVector3d>& OutLooseVel)
	{
		const double T0 = FPlatformTime::Seconds();
		auto Ms = [T0]() { return (FPlatformTime::Seconds() - T0) * 1000.0; };
		const FVector3d N = Cut.N.GetSafeNormal();
		if (N.SquaredLength() < 0.5 || Src.TriangleCount() == 0) return false;
		FVector3d U = Cut.U;
		double UMin, UMax, VMin, VMax;
		FVector3d SecCtr;
		if (!BrkSection(Src, Cut.O, N, U, UMin, UMax, VMin, VMax, SecCtr)) return false;
		const FVector3d V = N.Cross(U);
		const double Su = FMath::Max(UMax - UMin, 0.05), Sv = FMath::Max(VMax - VMin, 0.05);
		const double Small = FMath::Min(Su, Sv), Big = FMath::Max(Su, Sv);
		FBreakCut C2 = Cut; C2.N = N; C2.U = U;
		FRandomStream Rng(int32(Cut.Seed & 0x7fffffff));
		const FNoise Noise(Cut.Seed);

		// ── per-material cell layout ──
		int32 Ku = 1, Kv = 1;
		double OffAmp = 0, OffPow = 1.0, TiltMin = 0, TiltMax = 0, Slant = 0, WallYaw = 0, RoughAmp = 0, RoughScale = 1.0, RoughSpiky = 1.0;
		bool bAlternate = false, bSlivers = false, bCrumbs = false;
		switch (Cut.Style)
		{
		case EBreakStyle::Wood:
		{
			// round 2 (QA: a .50 through a 30 cm plank broke on a near-straight line with one step - a saw cut): narrower
			// fibre bundles (~1/3 of the thickness, up to 10 across) and a flatter offset distribution, so the break is a
			// ragged comb of 5-30 cm splinters along the grain, as in real cross-grain failures of softwood boards
			// (a LOCAL cut inside a merged structure (Cut.MaxZ) keeps the coarser wave-2 layout: its cells must weld back)
			const bool bLocalWood = Cut.MaxZ > 0.5;
			const double Cell = FMath::Clamp((bLocalWood ? 0.45 : 0.3) * Small, 0.5, bLocalWood ? 6.0 : 4.0);
			Ku = FMath::Clamp(FMath::RoundToInt(Su / Cell), 2, bLocalWood ? 5 : 10);
			Kv = FMath::Clamp(FMath::RoundToInt(Sv / Cell), 1, 4);
			OffAmp = FMath::Clamp(Prm.SplinterLen * Big, 1.0, 30.0);   // longest splinters ~ 1-1.5 x the member size
			OffPow = bLocalWood ? 1.8 : 1.25;                           // many medium splinters, a few long ones
			TiltMin = 25.0; TiltMax = 62.0;                             // oblique, pointed splinter tips
			Slant = 0.04; WallYaw = 8.0;                                // cell walls run along the fibres
			RoughAmp = FMath::Clamp(0.1 * Small, 0.15, 1.5);           // pulled-out fibre tufts on every break face
			RoughScale = FMath::Max(0.12 * Small, 0.25); RoughSpiky = 1.7;
			bSlivers = Cut.bSlivers;
			break;
		}
		case EBreakStyle::Aggregate:
		{
			const double Cell = FMath::Clamp(FMath::Max(Prm.AggregateCm * 2.5, 0.28 * Small), 2.0, 25.0);
			Ku = FMath::Clamp(FMath::RoundToInt(Su / Cell), 2, 5);
			Kv = FMath::Clamp(FMath::RoundToInt(Sv / Cell), 1, 4);
			OffAmp = FMath::Clamp(0.35 * Cell, 0.4, 6.0);
			TiltMin = 8.0; TiltMax = 38.0;
			Slant = 0.35; WallYaw = 25.0;                                // chunky, slanted cell walls
			RoughAmp = FMath::Clamp(0.5 * Prm.AggregateCm, 0.2, 2.0); RoughScale = FMath::Max(Prm.AggregateCm, 0.6);
			bCrumbs = Cut.bSlivers;
			break;
		}
		case EBreakStyle::Ductile:
		{
			if (Small < 1.2)   // thin sheet: ragged sawtooth tear line across the sheet
			{
				Ku = FMath::Clamp(FMath::RoundToInt(Big / FMath::Max(1.2, 3.0 * Small)), 3, 8);
				Kv = 1;
				OffAmp = FMath::Clamp(0.06 * Big, 0.25, 2.0);
				TiltMin = 25.0; TiltMax = 50.0;
				bAlternate = true;
				Slant = 0.0; WallYaw = 20.0;
			}
			else               // thick member: shallow cup-cone with shear lips
			{
				Ku = 2; Kv = 2;
				OffAmp = FMath::Clamp(0.12 * Small, 0.15, 1.5);
				TiltMin = 10.0; TiltMax = 28.0;
				Slant = 0.1; WallYaw = 15.0;
				RoughAmp = FMath::Clamp(0.03 * Small, 0.05, 0.4); RoughScale = FMath::Max(0.3 * Small, 0.5);
			}
			break;
		}
		case EBreakStyle::Brittle:
			Ku = 2; Kv = Sv > 0.25 * Su ? 2 : 1;
			OffAmp = FMath::Clamp(0.15 * Small, 0.1, 3.0);
			TiltMin = 12.0; TiltMax = 35.0;
			Slant = 0.2; WallYaw = 30.0;
			break;
		default:
			break;
		}
		// cost: every cell is ~4 plane clips of the slab; keep the cell count small, smaller on dense members
		const int32 Nt = Src.TriangleCount();
		int32 MaxCells = Nt > 4000 ? 4 : (Nt > 1500 ? 6 : 9);
		if (Cut.Style == EBreakStyle::Wood)
		{
			// A round trunk has many more section edges than a rectangular board.
			// Keep the long splinters, but limit the number of repeated clips on
			// trunks and on timber with already dense crater geometry.
			MaxCells = Cut.MaxZ > 0.5 || Prm.Archetype == EBRDestMat::Foliage ? 8 : 20;
			if (Nt > 600)
			{
				MaxCells = FMath::Min(MaxCells, Nt > 1200 ? 4 : 8);
			}
		}
		while (Ku * Kv > MaxCells) { if (Ku >= Kv && Ku > 1) --Ku; else if (Kv > 1) --Kv; else break; }
		if (Cut.Style == EBreakStyle::RoughPlane || Ku * Kv <= 1 || Src.TriangleCount() > 30000)
		{
			BrkRoughPlane(Src, C2, FMath::Clamp(0.06 * Small, 0.05, 2.0), FMath::Max(0.3 * Small, 0.4), 1.0, 1.0, OutNeg, OutPos);
			return OutNeg.TriangleCount() > 0 || OutPos.TriangleCount() > 0;
		}

		// ── cell parameters (generated before the slab so Zmax covers every tilted cell plane) ──
		const double Cu = Su / Ku, Cv = Sv / Kv;
		struct FCellPrm { double Z; FVector3d K; bool bSliver; double SliverLen; };
		TArray<FCellPrm> Cells;
		double Zmax = 0.3;
		int32 NSliver = 0;
		const double CellR = 0.75 * FMath::Sqrt(Cu * Cu + Cv * Cv) * 1.3;
		for (int32 I = 0; I < Ku; ++I)
			for (int32 J = 0; J < Kv; ++J)
			{
				FCellPrm Cp;
				double R = Rng.FRandRange(-1.f, 1.f);
				if (bAlternate) R = ((I + J) % 2 ? 1.0 : -1.0) * Rng.FRandRange(0.35f, 1.0f);
				Cp.Z = OffAmp * FMath::Sign(R) * FMath::Pow(FMath::Abs(R), OffPow);
				const double Tilt = FMath::DegreesToRadians(Rng.FRandRange(float(TiltMin), float(TiltMax)));
				double Az = Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
				if (bAlternate) Az = ((I % 2) ? 0.0 : UE_DOUBLE_PI) + Rng.FRandRange(-0.4f, 0.4f);   // shear lips alternate
				Cp.K = (N + (U * FMath::Cos(Az) + V * FMath::Sin(Az)) * FMath::Tan(Tilt)).GetSafeNormal();
				Cp.bSliver = false;
				Cp.SliverLen = 0;
				const bool bWoodCut = Cut.Style == EBreakStyle::Wood && Cut.MaxZ <= 0.5;
				if (bSlivers && NSliver < (bWoodCut ? 4 : 2) && FMath::Abs(R) > (bWoodCut ? 0.3 : 0.45) && Rng.FRand() < (bWoodCut ? 0.45 : 0.35))
				{
					Cp.bSliver = true;
					Cp.SliverLen = FMath::Clamp(OffAmp * Rng.FRandRange(0.35f, bWoodCut ? 0.85f : 0.7f), 0.8, bWoodCut ? 25.0 : 12.0);
					++NSliver;
				}
				const double Reach = FMath::Abs(Cp.Z) + CellR * FMath::Tan(Tilt) + Cp.SliverLen;
				Zmax = FMath::Max(Zmax, Reach + 0.3);
				Cells.Add(Cp);
			}

		if (Cut.MaxZ > 0.5 && Zmax > Cut.MaxZ)
		{
			// a local region (SplitAtPlane on a merged structure): keep every cell plane inside the region
			const double F = FMath::Clamp((Cut.MaxZ - 0.3) / Zmax, 0.05, 1.0);
			for (FCellPrm& Cp : Cells)
			{
				Cp.Z *= F; Cp.SliverLen *= F;
				const FVector3d Lat = Cp.K - N * Cp.K.Dot(N);
				Cp.K = (N * Cp.K.Dot(N) + Lat * F).GetSafeNormal();
			}
			Zmax = Cut.MaxZ;
		}
		const bool bClosedSrc = !BrkHasOpenNear(Src, Cut.O, N, Zmax);
		int32 Failed = 0;
		// ── slab ──
		FDynamicMesh3 FarNeg, FarPos, Mid, Rest;
		BrkSplit(FDynamicMesh3(Src), Cut.O - N * Zmax, N, Cut.Interior, Failed, bClosedSrc, FarNeg, Rest);
		BrkSplit(MoveTemp(Rest), Cut.O + N * Zmax, N, Cut.Interior, Failed, bClosedSrc, Mid, FarPos);
		const bool bFarNeg = FarNeg.TriangleCount() > 0, bFarPos = FarPos.TriangleCount() > 0;
		const bool bMid = Mid.TriangleCount() > 0;
		if (!bMid || Failed > 0)
		{
			BrkRoughPlane(Src, C2, FMath::Clamp(0.06 * Small, 0.05, 2.0), FMath::Max(0.3 * Small, 0.4), 1.0, 1.0, OutNeg, OutPos);
			return true;
		}

		// ── strips along U, cells along V ──
		auto WallN = [&](const FVector3d& A, const FVector3d& B) { return (A * 1.0 + B * FMath::Tan(FMath::DegreesToRadians(Rng.FRandRange(-float(WallYaw), float(WallYaw)))) + N * Rng.FRandRange(-float(Slant), float(Slant))).GetSafeNormal(); };
		TArray<FDynamicMesh3> Strips;
		Strips.Reserve(Ku);
		{
			FDynamicMesh3 Rem = MoveTemp(Mid);
			for (int32 I = 1; I < Ku && Rem.TriangleCount() > 0; ++I)
			{
				const double Uc = UMin + Cu * (I + Rng.FRandRange(-0.3f, 0.3f));
				const FVector3d Pc = Cut.O + U * Uc + V * (0.5 * (VMin + VMax));
				const FVector3d Wn = WallN(U, V);
				FDynamicMesh3 Left, Right;
				BrkSplit(MoveTemp(Rem), Pc, Wn, Cut.Interior, Failed, bClosedSrc, Left, Right);
				Strips.Add(MoveTemp(Left));
				Rem = MoveTemp(Right);
			}
			Strips.Add(MoveTemp(Rem));
			while (Strips.Num() < Ku) Strips.AddDefaulted();
		}
		TArray<FDynamicMesh3> CellMeshes;
		CellMeshes.SetNum(Ku * Kv);
		for (int32 I = 0; I < Ku; ++I)
		{
			// Never abandon the remaining strips when the budget runs low.
			// Each still needs a matching face on both halves. An untilted
			// plane stays inside the slab across the full width of the strip.
			if (Kv > 1 && Ms() >= Cut.BudgetMs * 0.5)
			{
				CellMeshes[I * Kv] = MoveTemp(Strips[I]);
				Cells[I * Kv].K = N;
				continue;
			}
			FDynamicMesh3 Rem = MoveTemp(Strips[I]);
			for (int32 J = 1; J < Kv && Rem.TriangleCount() > 0; ++J)
			{
				const double Vc = VMin + Cv * (J + Rng.FRandRange(-0.35f, 0.35f));
				const FVector3d Pc = Cut.O + V * Vc + U * (UMin + Cu * (I + 0.5));
				const FVector3d Wn = WallN(V, U);
				FDynamicMesh3 Lo, Hi;
				BrkSplit(MoveTemp(Rem), Pc, Wn, Cut.Interior, Failed, bClosedSrc, Lo, Hi);
				CellMeshes[I * Kv + J - 1] = MoveTemp(Lo);
				Rem = MoveTemp(Hi);
			}
			CellMeshes[I * Kv + Kv - 1] = MoveTemp(Rem);
		}
		if (Failed > 0)   // (over budget: keep going without slivers / roughness - a full redo would cost more)
		{
			BrkRoughPlane(Src, C2, FMath::Clamp(0.06 * Small, 0.05, 2.0), FMath::Max(0.3 * Small, 0.4), 1.0, 1.0, OutNeg, OutPos);
			return true;
		}

		// ── every cell breaks on its own plane ──
		InitLike(OutNeg, Src);
		InitLike(OutPos, Src);
		if (bFarNeg) AppendAll(OutNeg, FarNeg);
		if (bFarPos) AppendAll(OutPos, FarPos);
		FFrame RF; RF.Init(Cut.O, N, U);
		for (int32 Ci = 0; Ci < CellMeshes.Num(); ++Ci)
		{
			if (CellMeshes[Ci].TriangleCount() == 0) continue;
			const FCellPrm& Cp = Cells[Ci];
			// pivot the tilted plane about the cell's own centre so it stays inside the slab
			const FAxisAlignedBox3d Cb = Bounds(CellMeshes[Ci]);
			FVector3d Pc = Cb.Center();
			Pc = Pc - N * (Pc - Cut.O).Dot(N) + N * Cp.Z;
			FDynamicMesh3 A, B;
			TArray<int32> CapA, CapB;
			BrkSplit(MoveTemp(CellMeshes[Ci]), Pc, Cp.K, Cut.Interior, Failed, bClosedSrc, A, B, &CapA, &CapB);
			if (Cp.bSliver && B.TriangleCount() > 0 && Ms() < Cut.BudgetMs * 0.5)
			{
				// a loose splinter: the part between two parallel break planes peels off
				const FVector3d Pc2 = Pc + N * Cp.SliverLen;
				FDynamicMesh3 Sl, Up;
				TArray<int32> CapU;
				BrkSplit(MoveTemp(B), Pc2, Cp.K, Cut.Interior, Failed, bClosedSrc, Sl, Up, nullptr, &CapU);
				B = MoveTemp(Up);
				CapB = CapU;
				if (Sl.TriangleCount() >= 4)
				{
					FVector3d Ctr;
					Volume(Sl, &Ctr);
					const FVector3d Out = ((Ctr - Cut.O) - N * (Ctr - Cut.O).Dot(N)).GetSafeNormal();
					OutLooseVel.Add(Out * Rng.FRandRange(60.f, 220.f) + N * Rng.FRandRange(-80.f, 80.f) + FVector3d(Rng.GetUnitVector()) * 40.0);
					OutLoose.Add(MakeUnique<FDynamicMesh3>(MoveTemp(Sl)));
				}
			}
			if (RoughAmp > 0 && Ms() < Cut.BudgetMs * 0.5)
			{
				RoughenCap(A, CapA, RF, Noise, RoughAmp, RoughScale, RoughSpiky, 1.0, 40);
				RoughenCap(B, CapB, RF, Noise, RoughAmp, RoughScale, RoughSpiky, 1.0, 40);
			}
			const bool bA = A.TriangleCount() > 0;
			if (bA) AppendAll(OutNeg, A);
			if (B.TriangleCount() > 0) AppendAll(OutPos, B);
		}
		if (Failed > 0)
		{
			OutLoose.Reset(); OutLooseVel.Reset();
			BrkRoughPlane(Src, C2, FMath::Clamp(0.06 * Small, 0.05, 2.0), FMath::Max(0.3 * Small, 0.4), 1.0, 1.0, OutNeg, OutPos);
			return true;
		}
		// crumbs along the break (concrete): small chunks with the interior material on every face
		if (bCrumbs)
		{
			const int32 Nc = FMath::Clamp(int32(Big / 12.0) + 1, 1, 4);
			for (int32 I = 0; I < Nc; ++I)
			{
				const FVector3d P = Cut.O + U * Rng.FRandRange(float(UMin), float(UMax)) + V * Rng.FRandRange(float(VMin), float(VMax));
				FFrame F; F.Init(P, N, FVector3d(Rng.GetUnitVector()));
				const double S = FMath::Clamp(Prm.AggregateCm * Rng.FRandRange(0.8f, 2.0f), 0.5, 5.0);
				FDynamicMesh3 Ch;
				MakeChunk(Ch, Src, F, FVector3d(S, S * 0.8, S * 0.6), Cut.Interior, Cut.Interior, Rng);
				if (Ch.TriangleCount() < 4) continue;
				OutLooseVel.Add(FVector3d(Rng.GetUnitVector()) * Rng.FRandRange(50.f, 200.f));
				OutLoose.Add(MakeUnique<FDynamicMesh3>(MoveTemp(Ch)));
			}
		}
		return true;
	}

	// ───────────────────────────── SplitAtPlane helpers ─────────────────────────────
	/** Triangles of Tris crossing the plane, grouped into cross-section islands (connected through crossing edges). */
	static void BrkIslands(const FDynamicMesh3& M, const TArray<int32>& Tris, const FVector3d& O, const FVector3d& N, TArray<TArray<int32>>& Out)
	{
		TSet<int32> Crossing;
		for (int32 T : Tris)
		{
			FVector3d A, B, C;
			M.GetTriVertices(T, A, B, C);
			const double Sa = (A - O).Dot(N), Sb = (B - O).Dot(N), Sc = (C - O).Dot(N);
			const bool bNeg = Sa < 0 || Sb < 0 || Sc < 0, bPos = Sa >= 0 || Sb >= 0 || Sc >= 0;
			if (bNeg && bPos) Crossing.Add(T);
		}
		TArray<int32> Arr = Crossing.Array();
		Components(M, &Arr, Out);
	}
}

	// ───────────────────────────────── public API ─────────────────────────────────
	using namespace UE::Geometry;
	using namespace OpsImpl;

	FResult SplitAtPlane(FDynamicMesh3& Mesh, const FMaterialParams& Mat, const FVector3d& PlanePoint, const FVector3d& PlaneNormal, int32 InteriorMaterialID, int32 Seed)
	{
		FResult R;
		const double T0 = FPlatformTime::Seconds();
		const FVector3d N = PlaneNormal.GetSafeNormal();
		if (N.SquaredLength() < 0.5 || PlanePoint.ContainsNaN() || Mesh.TriangleCount() == 0 || Mat.Archetype == EBRDestMat::Soil) return R;
		Local::EnsureAttributes(Mesh);
		// nudge the plane off vertices that lie exactly on it (refined craters, box corners)
		FVector3d O = PlanePoint;
		{
			int32 OnPlane = 0;
			for (int32 V : Mesh.VertexIndicesItr()) if (FMath::Abs((Mesh.GetVertex(V) - O).Dot(N)) < 1e-3 && ++OnPlane > 2) break;
			if (OnPlane > 2) O += N * 0.0137;
		}
		// 1) seed: the plane-crossing triangle nearest PlanePoint
		int32 SeedTri = -1;
		double Best = 1e18;
		for (int32 T : Mesh.TriangleIndicesItr())
		{
			FVector3d A, B, C;
			Mesh.GetTriVertices(T, A, B, C);
			const double Sa = (A - O).Dot(N), Sb = (B - O).Dot(N), Sc = (C - O).Dot(N);
			if (!((Sa < 0 || Sb < 0 || Sc < 0) && (Sa >= 0 || Sb >= 0 || Sc >= 0))) continue;
			const double D2 = Local::PointTriDistSq(O, A, B, C);
			if (D2 < Best) { Best = D2; SeedTri = T; }
		}
		if (SeedTri < 0) return R;
		// 2) the member: weld render-data seams around the section, then flood
		{
			FAxisAlignedBox3d Bx = FAxisAlignedBox3d::Empty();
			TArray<int32> Cross;
			for (int32 T : Mesh.TriangleIndicesItr())
			{
				FVector3d A, B, C;
				Mesh.GetTriVertices(T, A, B, C);
				const double Sa = (A - O).Dot(N), Sb = (B - O).Dot(N), Sc = (C - O).Dot(N);
				if ((Sa < 0 || Sb < 0 || Sc < 0) && (Sa >= 0 || Sb >= 0 || Sc >= 0)) { Cross.Add(T); Bx.Contain(A); Bx.Contain(B); Bx.Contain(C); }
			}
			if (Mesh.TriangleCount() < 200000)
			{
				TArray<int32> Near;
				const FAxisAlignedBox3d Ex(Bx.Min - FVector3d(20.0), Bx.Max + FVector3d(20.0));
				for (int32 T : Mesh.TriangleIndicesItr())
				{
					const FVector3d C = Mesh.GetTriCentroid(T);
					if (Ex.Contains(C)) Near.Add(T);
				}
				if (Local::OpenEdgeFraction(Mesh, Near) > 0.0) Local::WeldBoundaryLocal(Mesh, Near, 0.01);
			}
		}
		if (!Mesh.IsTriangle(SeedTri)) return R;
		TArray<int32> Member;
		Local::FloodPart(Mesh, SeedTri, false, Member, 200001);
		if (Member.Num() == 0 || Member.Num() > 200000) return R;
		// 3) cross-section islands of the member; the one holding / nearest PlanePoint is the bond that broke
		TArray<TArray<int32>> Islands;
		BrkIslands(Mesh, Member, O, N, Islands);
		if (Islands.Num() == 0) return R;
		FFrame PF; PF.Init(O, N, FVector3d::UnitX());
		struct FIsl { FAxisAlignedBox3d B2; FVector3d Ctr; double Rad; };
		TArray<FIsl> Info;
		for (const TArray<int32>& I : Islands)
		{
			FIsl Is; Is.B2 = FAxisAlignedBox3d::Empty();
			FVector3d S = FVector3d::Zero();
			int32 Cnt = 0;
			for (int32 T : I)
			{
				FVector3d V3[3];
				Mesh.GetTriVertices(T, V3[0], V3[1], V3[2]);
				for (int32 K = 0; K < 3; ++K) { const FVector3d L = PF.ToLocal(V3[K]); Is.B2.Contain(FVector3d(L.X, L.Y, 0)); S += V3[K]; ++Cnt; }
			}
			Is.Ctr = S / FMath::Max(1, Cnt);
			Is.Rad = 0.5 * FVector3d(Is.B2.Max - Is.B2.Min).Length();
			Info.Add(Is);
		}
		// merge nested / overlapping islands (hollow sections, soup fragments of one section)
		TArray<int32> Group;
		Group.SetNum(Islands.Num());
		for (int32 I = 0; I < Islands.Num(); ++I) Group[I] = I;
		for (int32 I = 0; I < Islands.Num(); ++I)
			for (int32 J = I + 1; J < Islands.Num(); ++J)
			{
				FAxisAlignedBox3d A = Info[I].B2, B = Info[J].B2;
				A.Expand(0.5); B.Expand(0.5);
				if (A.Intersects(B)) { const int32 G = Group[J]; for (int32 K = 0; K < Islands.Num(); ++K) if (Group[K] == G) Group[K] = Group[I]; }
			}
		const FVector3d Pl = PF.ToLocal(PlanePoint);
		int32 Sel = -1;
		double SelD = 1e18;
		for (int32 I = 0; I < Islands.Num(); ++I)
		{
			const double D = Info[I].B2.DistanceSquared(FVector3d(Pl.X, Pl.Y, 0));
			if (D < SelD) { SelD = D; Sel = I; }
		}
		const int32 SelGroup = Group[Sel];
		TArray<int32> SelTris;
		FAxisAlignedBox3d SelB2 = FAxisAlignedBox3d::Empty();
		bool bOthers = false;
		for (int32 I = 0; I < Islands.Num(); ++I)
		{
			if (Group[I] == SelGroup) { SelTris.Append(Islands[I]); SelB2.Contain(Info[I].B2); }
			else bOthers = true;
		}
		const FVector3d SelCtrL = SelB2.Center();
		const FVector3d SelCtr = PF.FromLocal(FVector3d(SelCtrL.X, SelCtrL.Y, 0));
		const double SelRad = 0.5 * FVector3d(SelB2.Max - SelB2.Min).Length();
		// 4) region to cut: the whole member, or (other islands present) the part of it in a ball around the section
		const FBreakCut Proto = [&] { FBreakCut B; B.Style = BreakStyleFor(Mat.Archetype); return B; }();
		const double ZReach = FMath::Clamp(Mat.SplinterLen * 2.0 * SelRad, 1.0, 40.0) + 4.0;   // slab reach of the cellular cut
		TArray<int32> Region;
		bool bLocal = false;
		if (bOthers)
		{
			double Rb = FMath::Sqrt(SelRad * SelRad + ZReach * ZReach) * 1.25 + 2.0;
			// must not reach another island
			double MinOther = 1e18;
			for (int32 I = 0; I < Islands.Num(); ++I)
				if (Group[I] != SelGroup) MinOther = FMath::Min(MinOther, FMath::Sqrt(Info[I].B2.DistanceSquared(SelCtrL)));
			if (MinOther < 1e17) Rb = FMath::Min(Rb, FMath::Max(SelRad + 0.5, MinOther * 0.9 + SelRad));
			TSet<int32> InBall;
			const double Rb2 = Rb * Rb;
			for (int32 T : Member)
			{
				FVector3d A, B, C;
				Mesh.GetTriVertices(T, A, B, C);
				if (FVector3d::DistSquared(A, SelCtr) < Rb2 && FVector3d::DistSquared(B, SelCtr) < Rb2 && FVector3d::DistSquared(C, SelCtr) < Rb2) InBall.Add(T);
			}
			// connected to the selected section inside the ball
			TArray<int32> Seeds;
			for (int32 T : SelTris) if (InBall.Contains(T)) Seeds.Add(T);
			if (Seeds.Num() == SelTris.Num())
			{
				TSet<int32> Seen(Seeds);
				Region = Seeds;
				for (int32 Q = 0; Q < Region.Num(); ++Q)
				{
					const FIndex3i Nb = Mesh.GetTriNeighbourTris(Region[Q]);
					for (int32 K = 0; K < 3; ++K) if (Nb[K] >= 0 && InBall.Contains(Nb[K]) && !Seen.Contains(Nb[K])) { Seen.Add(Nb[K]); Region.Add(Nb[K]); }
				}
				bLocal = Region.Num() < Member.Num();
				// the ball must not contain another island's crossing triangles
				for (int32 I = 0; I < Islands.Num() && bLocal; ++I)
					if (Group[I] != SelGroup) for (int32 T : Islands[I]) if (Seen.Contains(T)) { bLocal = false; break; }
			}
			if (!bLocal) Region.Reset();
		}
		if (Region.Num() == 0) Region = Member;

		// 5) the material cut of the region
		FDynamicMesh3 Sub;
		Local::CopyTris(Mesh, Region, Sub);
		FBreakCut Cut = Proto;
		Cut.O = O; Cut.N = N;
		Cut.Interior = InteriorMaterialID;
		Cut.Seed = uint32(Seed) * 2654435761u + 17u;
		Cut.SizeCm = 2.0 * SelRad;
		Cut.BudgetMs = 22.0;
		Cut.bSlivers = true;
		Cut.MaxZ = bLocal ? ZReach : 0.0;
		FDynamicMesh3 Neg, Pos;
		TArray<TUniquePtr<FDynamicMesh3>> Loose;
		TArray<FVector3d> LooseVel;
		if (!MaterialCut(Sub, Mat, Cut, Neg, Pos, Loose, LooseVel)) return R;
		if (Pos.TriangleCount() == 0 && Neg.TriangleCount() == 0) return R;
		// Mesh overlays point back at their owning mesh. Reallocating a TArray
		// of populated meshes can leave those pointers at the old addresses.
		R.Pieces.Reserve(1 + Loose.Num());

		// 6) put it back. Whole member cut: the +N half is one falling body. Local cut (merged structure): weld the
		//    region's rim to the rest of the member; the +N side falls only if nothing connects it to the -N side.
		//    (The halves are built from closed cells touching face to face: one half = one rigid body, never split it
		//    by edge connectivity.)
		// the rest of the member along the region's rim (welded back after the cut)
		TArray<int32> RestRim;
		if (bLocal)
		{
			const TSet<int32> RegionSet(Region);
			for (int32 T : Region)
			{
				const FIndex3i Nb = Mesh.GetTriNeighbourTris(T);
				for (int32 K = 0; K < 3; ++K) if (Nb[K] >= 0 && !RegionSet.Contains(Nb[K])) RestRim.AddUnique(Nb[K]);
			}
		}
		Local::RemoveTris(Mesh, Region);
		TArray<int32> NegTris;
		Local::AppendAllMapped(Mesh, Neg, &NegTris);
		R.bChanged = true;
		if (!bLocal)
		{
			if (Pos.TriangleCount() >= 4)
			{
				R.Pieces.Add(MoveTemp(Pos));
				R.PieceVelocitiesCmS.Add(FVector(N * 15.0));
			}
		}
		else
		{
			TArray<int32> PosTris;
			Local::AppendAllMapped(Mesh, Pos, &PosTris);
			TArray<int32> Rim = NegTris;
			Rim.Append(PosTris);
			for (int32 T : RestRim) if (Mesh.IsTriangle(T)) Rim.Add(T);
			Local::WeldBoundaryLocal(Mesh, Rim, 1e-3);
			TSet<int32> NegSet;
			for (int32 T : NegTris) if (Mesh.IsTriangle(T)) NegSet.Add(T);
			TSet<int32> Reach;
			bool bAttached = false;
			for (int32 T0p : PosTris)
			{
				if (!Mesh.IsTriangle(T0p) || Reach.Contains(T0p)) continue;
				TArray<int32> Comp;
				Local::FloodPart(Mesh, T0p, false, Comp, 400001);
				for (int32 T : Comp) { Reach.Add(T); if (NegSet.Contains(T)) bAttached = true; }
				if (bAttached || Comp.Num() > 400000) { bAttached = true; break; }
			}
			if (!bAttached && Reach.Num() > 0)
			{
				TArray<int32> All = Reach.Array();
				FDynamicMesh3 Piece;
				Local::CopyTris(Mesh, All, Piece);
				Local::RemoveTris(Mesh, All);
				if (Piece.TriangleCount() >= 4)
				{
					R.Pieces.Add(MoveTemp(Piece));
					R.PieceVelocitiesCmS.Add(FVector(N * 15.0));
				}
			}
		}
		for (int32 I = 0; I < Loose.Num(); ++I)
		{
			if (Loose[I]->TriangleCount() < 4) continue;
			R.Pieces.Add(MoveTemp(*Loose[I]));
			R.PieceVelocitiesCmS.Add(FVector(LooseVel.IsValidIndex(I) ? LooseVel[I] : FVector3d::Zero()));
		}
		R.bDestroyed = Mesh.TriangleCount() == 0;
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		if (Ms > 12.0)
			UE_LOG(LogTemp, Log, TEXT("BRMeshOps.Split %d %.1f ms member %d region %d local %d pieces %d"), int32(Mat.Archetype), Ms, Member.Num(), Region.Num(), bLocal ? 1 : 0, R.Pieces.Num());
		return R;
	}

	FResult TearAt(FDynamicMesh3& Mesh, const FMaterialParams& Mat, const FVector3d& Pos, const FVector3d& Dir, double LenCm, int32 InteriorMaterialID, int32 Seed)
	{
		FResult R;
		if (Mesh.TriangleCount() == 0 || Pos.ContainsNaN() || Dir.ContainsNaN() || !(LenCm > 0.05)) return R;
		LenCm = FMath::Min(LenCm, 120.0);
		Local::EnsureAttributes(Mesh);
		const int32 Seed0 = Local::FindHitTriangle(Mesh, Pos, FVector3d::Zero(), 6.0);
		if (Seed0 < 0) return R;
		double Area0;
		FVector3d Ns = Local::TriNormalArea(Mesh, Seed0, Area0);
		{
			// mean normal around the tear start (the sheet may be dented)
			TArray<int32> Near;
			Local::TrianglesInCapsule(Mesh, Local::FCapsule{ Pos, Pos, FMath::Max(1.0, 0.3 * LenCm) }, Near);
			FVector3d S = FVector3d::Zero();
			for (int32 T : Near) { double A; const FVector3d Nt = Local::TriNormalArea(Mesh, T, A); if (Nt.Dot(Ns) > 0.3) S += Nt * A; }
			if (S.SquaredLength() > 1e-12) Ns = S.GetSafeNormal();
		}
		FVector3d Dt = Dir - Ns * Dir.Dot(Ns);
		if (Dt.SquaredLength() < 1e-8) { Local::FFrame F; F.Init(Pos, Ns, FVector3d::UnitX()); Dt = F.T1; }
		Dt = Dt.GetSafeNormal();
		// sheets only: a thick solid does not tear
		// sheets only. Shell materials (sheet metal, plastic, rubber) are one skin by convention: a closed hollow body
		// (drum, can) measures wall to wall, so only other archetypes are gated by their measured thickness.
		const bool bShell = IsShellMaterial(Mat.Archetype);
		const float Thick = MeasureThicknessCm(Mesh, Pos + Ns * 0.01, -Ns, 80.f);
		if (!bShell && Thick > 2.5f) return R;
		if (!bShell && Thick <= 0.f)
		{
			// no back face: an open single-skin sheet tears, a closed solid (no exit within reach) does not
			TArray<int32> Near;
			Local::TrianglesInCapsule(Mesh, Local::FCapsule{ Pos, Pos, FMath::Max(2.0, 0.5 * LenCm) }, Near);
			if (Local::OpenEdgeFraction(Mesh, Near) <= 0.0) return R;
		}
		const FVector3d End = Pos + Dt * LenCm;
		const double Slab = FMath::Max(2.0 * double(bShell ? FMath::Min(Thick, float(Mat.MaxShellCm)) : Thick), 0.6) + 0.5;
		Local::FNoise Noise(uint32(Seed) * 747796405u + 1u);
		// refine along the tear (fine near the line, graded away)
		const double H = FMath::Clamp(LenCm / 14.0, 0.12, 1.2);
		{
			TArray<int32> Tris;
			const Local::FCapsule Cap{ Pos - Dt * H, End + Dt * H, FMath::Max(3.0 * H, 0.25 * LenCm) };
			Local::TrianglesInCapsule(Mesh, Cap, Tris);
			Local::WeldBoundaryLocal(Mesh, Tris, 0.01);
			Local::FRefine Rf;
			Rf.Region = Cap;
			Rf.AxisP = Pos; Rf.AxisD = Dt;   // distance from the tear line
			Rf.H0 = H; Rf.Growth = 0.5; Rf.HMax = FMath::Max(4.0 * H, H);
			Rf.FlatRadius = 1.5 * H;
			Rf.MaxSplits = 900;
			Rf.VertexFilter = [Pos, Ns, Slab](const FVector3d& M) { return FMath::Abs((M - Pos).Dot(Ns)) < Slab; };
			Local::Refine(Mesh, Rf);
		}
		// skins: vertices near the start on each surface facing +-Ns within the slab
		TArray<int32> Cand;
		Local::TrianglesInCapsule(Mesh, Local::FCapsule{ Pos, Pos, FMath::Max(2.0 * H, 0.4) + Slab }, Cand);
		TArray<int32> Starts;
		{
			TArray<int32> Verts;
			Local::TriVerts(Mesh, Cand, Verts);
			// nearest vertex to Pos per skin (skins separated by the sign of the vertex normal along Ns)
			int32 BestP = -1, BestN = -1;
			double DP = 1e18, DN = 1e18;
			const bool bFromHole = [&] { for (int32 V : Verts) if (Mesh.IsBoundaryVertex(V) && FVector3d::Distance(Mesh.GetVertex(V), Pos) < 1.5 * H + 0.3) return true; return false; }();
			for (int32 V : Verts)
			{
				const FVector3d P = Mesh.GetVertex(V);
				if (FMath::Abs((P - Pos).Dot(Ns)) > Slab) continue;
				if (bFromHole != Mesh.IsBoundaryVertex(V)) continue;
				FVector3d Vn = FVector3d::Zero();
				Mesh.EnumerateVertexTriangles(V, [&](int32 T) { double A; Vn += Local::TriNormalArea(Mesh, T, A) * A; });
				const double D = FVector3d::DistSquared(P, Pos);
				if (Vn.Dot(Ns) >= 0) { if (D < DP) { DP = D; BestP = V; } }
				else { if (D < DN) { DN = D; BestN = V; } }
			}
			if (BestP >= 0) Starts.Add(BestP);
			if (BestN >= 0 && DN < FMath::Square(Slab + 2.0 * H)) Starts.Add(BestN);
		}
		if (Starts.Num() == 0) return R;
		// push direction: which way the dent around the tear went (lips curl that way)
		double PushSign = 1.0;
		{
			TArray<int32> Ring;
			Local::TrianglesInCapsule(Mesh, Local::FCapsule{ Pos, Pos, 2.5 * LenCm + 2.0 }, Ring);
			FVector3d Far = FVector3d::Zero(); double Wf = 0;
			for (int32 T : Ring)
			{
				const FVector3d C = Mesh.GetTriCentroid(T);
				if (FVector3d::Distance(C, Pos) < 1.2 * LenCm) continue;
				double A; const FVector3d Nt = Local::TriNormalArea(Mesh, T, A);
				if (Nt.Dot(Ns) < 0.5) continue;
				Far += C * A; Wf += A;
			}
			if (Wf > 0) PushSign = ((Pos - Far / Wf).Dot(Ns) < 0) ? -1.0 : 1.0;   // start sunk below the far ring -> pushed along -Ns
			else PushSign = -1.0;
		}
		// size of the sheet part before the tear (a tear that closes a loop detaches whatever got separated)
		TArray<int32> Before;
		Local::FloodPart(Mesh, Seed0, false, Before, 40001);
		int32 Splits = 0;
		TSet<int32> Lips;
		const FVector3d W = Ns.Cross(Dt).GetSafeNormal();
		for (int32 Si = 0; Si < Starts.Num(); ++Si)
		{
			const int32 S0 = Starts[Si];
			const bool bOpen = Mesh.IsBoundaryVertex(S0);
			const FVector3d Sn = Si == 0 ? Ns : -Ns;
			TArray<int32> Path;
			Local::WalkEdgePath(Mesh, S0, Mesh.GetVertex(S0) + Dt * LenCm, Sn, Noise, FMath::Clamp(0.08 * LenCm, 0.05, 1.5), 3.1, 0.5 * H, nullptr, Path);
			if (Path.Num() < 2) continue;
			TMap<int32, int32> NewV;
			Splits += Local::SplitAlongPath(Mesh, Path, Sn, bOpen, &NewV);
			for (int32 V : Path) Lips.Add(V);
			for (const auto& KV : NewV) Lips.Add(KV.Value);
		}
		if (Splits == 0) return R;
		R.bChanged = true;
		// open the slit: lips move apart in-plane (gap) and curl along the push direction; a slit from a hole opens most
		// at the hole, a closed crack most in its middle
		TArray<int32> Region;
		Local::TrianglesInCapsule(Mesh, Local::FCapsule{ Pos, End, FMath::Max(3.0 * H, 0.3 * LenCm) }, Region);
		TArray<int32> RVerts;
		Local::TriVerts(Mesh, Region, RVerts);
		const double Gap = FMath::Clamp(0.07 * LenCm, 0.04, 1.6) * FMath::Clamp(1.0 + 0.0 * Mat.Strength, 0.5, 2.0);
		const double Wfall = FMath::Max(2.5 * H, 0.22 * LenCm);
		bool bOpenTear = false;
		for (int32 S0 : Starts) if (Lips.Contains(S0) && Mesh.IsVertex(S0) && Mesh.IsBoundaryVertex(S0)) bOpenTear = true;
		TArray<TPair<int32, FVector3d>> Moves;
		for (int32 V : RVerts)
		{
			const FVector3d P = Mesh.GetVertex(V);
			if (FMath::Abs((P - Pos).Dot(Ns)) > Slab + 1.0) continue;
			const double S = (P - Pos).Dot(Dt);
			if (S < -H || S > LenCm + H) continue;
			// side of the slit from the vertex's own triangles (split copies sit on one side each)
			FVector3d Cs = FVector3d::Zero(); int32 Nt = 0;
			Mesh.EnumerateVertexTriangles(V, [&](int32 T) { Cs += Mesh.GetTriCentroid(T); ++Nt; });
			if (Nt == 0) continue;
			Cs /= Nt;
			const double Lat = (P - Pos).Dot(W);
			const double Side = FMath::Sign((Cs - Pos).Dot(W) + 1e-9);
			const double Dist = FMath::Abs(Lat);
			if (Dist > Wfall) continue;
			const double U = FMath::Clamp(S / LenCm, 0.0, 1.0);
			const double Prof = bOpenTear ? FMath::Pow(1.0 - U, 0.8) : FMath::Sin(UE_DOUBLE_PI * U);
			const double Fall = FMath::Square(1.0 - Dist / Wfall);
			const double G = 0.5 * Gap * Prof * Fall;
			Moves.Add(TPair<int32, FVector3d>(V, W * (Side * G) + Ns * (PushSign * 0.6 * G)));
		}
		for (const auto& Mv : Moves) Mesh.SetVertex(Mv.Key, Mesh.GetVertex(Mv.Key) + Mv.Value);
		// fresh metal along the torn edges
		TArray<int32> Band;
		for (int32 T : Region)
		{
			if (!Mesh.IsTriangle(T)) continue;
			const FIndex3i Tv = Mesh.GetTriangle(T);
			if (Lips.Contains(Tv.A) || Lips.Contains(Tv.B) || Lips.Contains(Tv.C)) Band.Add(T);
		}
		Local::FFrame F; F.Init(Pos, Ns, Dt);
		if (Band.Num()) Local::Reskin(Mesh, Band, InteriorMaterialID, F, 50.0, false);
		Local::RecomputeNormals(Mesh, Region);
		// a tear that closed a loop detaches a piece: the part around the tear now falls apart into >= 2 components
		// (only when the sheet part was small enough to flood completely before the tear)
		if (Before.Num() > 0 && Before.Num() <= 40000)
		{
			TSet<int32> Done;
			TArray<TArray<int32>> Comps;
			for (int32 T0p : Band)
			{
				if (!Mesh.IsTriangle(T0p) || Done.Contains(T0p)) continue;
				TArray<int32>& Comp = Comps.AddDefaulted_GetRef();
				Local::FloodPart(Mesh, T0p, false, Comp, 80001);
				for (int32 T : Comp) Done.Add(T);
			}
			if (Comps.Num() >= 2)
			{
				int32 Largest = 0;
				for (int32 I = 1; I < Comps.Num(); ++I) if (Comps[I].Num() > Comps[Largest].Num()) Largest = I;
				for (int32 I = 0; I < Comps.Num(); ++I)
				{
					if (I == Largest) continue;
					FDynamicMesh3 Piece;
					Local::CopyTris(Mesh, Comps[I], Piece);
					Local::RemoveTris(Mesh, Comps[I]);
					if (Piece.TriangleCount() < 4) continue;
					R.Pieces.Add(MoveTemp(Piece));
					R.PieceVelocitiesCmS.Add(FVector(Ns * (PushSign * 80.0)));
				}
			}
		}
		R.bDestroyed = Mesh.TriangleCount() == 0;
		return R;
	}
}
