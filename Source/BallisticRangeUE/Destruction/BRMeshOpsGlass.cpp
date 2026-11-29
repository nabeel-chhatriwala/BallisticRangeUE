// Physics-calibrated glass (MATERIALS, wave 2, phase 4). Worker-thread safe (FMaterialParams only).
//
// Annealed panes (window / plate glass):
//  * radial cracks start at the impact; their number follows Vandenberghe, Vermorel & Villermaux (PRL 110, 174302,
//    2013): N ~ sqrt(dimensionless impact velocity) - 3 cracks at 15 m/s to 11 at 120 m/s in 1 mm plates, fewer in
//    thicker plates. N = NRef (v / VRef)^0.5 (HRef / h)^0.5, clamped to [3, 12] because bullets are far outside the
//    tested range (shape, do not extrapolate): 6 mm pane -> ~6 for 9 mm, ~9-10 for rifles.
//  * concentric cracks only when the pane is held at its edges (NIST / ASTM C1256: "especially if the pane is firmly held
//    on all sides"), at irregular spacing (RealFlow: uneven rings read as real); a loose pane gets radials only.
//  * a pulverised core around the impact (removed: the FX powder / glints), radius ~ GlassCoreCal calibres.
//  * which shards leave: the bullet's energy knocks out a zone around the core; shards held by a supported edge stay,
//    interior shards bounded by cracks fall with a probability that grows with the energy; shards that stay are
//    separated by a hairline gap and tilted a degree or two toward the exit (a cracked pane catches light shard by shard).
// Tempered (dmg.glassTempered = 1): any break dices the whole pane: it falls out in clumps plus a shower of ~1 cm cubes.
// Laminated (dmg.glassLaminated = 1): the interlayer holds every shard; only the core leaves.
// Non-pane glass (bottles, jars): BSP shatter.  Huge glass parts: local hole with cracks.
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Algo/Reverse.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	struct FGlsPane
	{
		FFrame F;                       // O = impact, N = pane normal (toward the shooter), T1 / T2 in-plane
		double UMin = 0, UMax = 0, VMin = 0, VMax = 0;   // pane extent in F (in-plane)
		bool bSide[4] = { false, false, false, false }; // supported: -U, +U, -V, +V
		bool bSupported = false;
		double Extent = 0;
	};

	static FVector3d GlsRadial(const FVector3d& Ctr, const FVector3d& P, const FVector3d& N)
	{
		FVector3d R = Ctr - P;
		R -= N * R.Dot(N);
		return R.GetSafeNormal();
	}

	static FVector3d GlsRotate(const FVector3d& V, const FVector3d& Axis, double Ang)
	{
		const double C = FMath::Cos(Ang), S = FMath::Sin(Ang);
		return V * C + Axis.Cross(V) * S + Axis * (Axis.Dot(V) * (1.0 - C));
	}

	/** Which pane edges are held: frame geometry (another material / another part) right at an edge. */
	static void GlsSupport(FCtx& C, const TArray<int32>& Part, FGlsPane& Pn)
	{
		const double Mode = C.Prm.GlassSupport;
		if (Mode >= 0.5) { for (bool& B : Pn.bSide) B = true; Pn.bSupported = true; return; }
		if (Mode > -0.5) { Pn.bSupported = false; return; }
		TSet<int32> PartSet(Part);
		const double Tol = 4.0, H = FMath::Max(C.T, 0.3) + 3.0;
		int32 Hits = 0;
		for (int32 T : C.Mesh.TriangleIndicesItr())
		{
			if (PartSet.Contains(T)) continue;
			const FVector3d L = Pn.F.ToLocal(C.Mesh.GetTriCentroid(T));
			if (FMath::Abs(L.Z) > H) continue;
			if (L.X < Pn.UMin - Tol || L.X > Pn.UMax + Tol || L.Y < Pn.VMin - Tol || L.Y > Pn.VMax + Tol) continue;
			const double D[4] = { L.X - Pn.UMin, Pn.UMax - L.X, L.Y - Pn.VMin, Pn.VMax - L.Y };
			int32 Best = 0;
			for (int32 K = 1; K < 4; ++K) if (FMath::Abs(D[K]) < FMath::Abs(D[Best])) Best = K;
			if (FMath::Abs(D[Best]) < Tol) { Pn.bSide[Best] = true; ++Hits; }
		}
		if (Hits == 0 && Pn.Extent > C.Prm.GlassSupportCm) for (bool& B : Pn.bSide) B = true;   // a big pane is a window: held
		Pn.bSupported = Pn.bSide[0] || Pn.bSide[1] || Pn.bSide[2] || Pn.bSide[3];
	}

	static void GlsSplit(FDynamicMesh3&& M, const FVector3d& O, const FVector3d& Nn, int32 Mat, FDynamicMesh3& Neg, FDynamicMesh3& Pos)
	{
		Pos = M;
		Neg = MoveTemp(M);
		if (!ClipKeepNegative(Neg, O, Nn, Mat)) Neg = FDynamicMesh3();
		if (!ClipKeepNegative(Pos, O, -Nn, Mat)) Pos = FDynamicMesh3();
	}

	/** Impact-centred crack pattern. Rings[0] = pulverised core, Rings[1] = crushed zone, further = concentric cracks.
	 *  NRad primary radials run to the pane edge; inside the crushed zone every wedge splits into 3 (dense web of fine
	 *  cracks), in the next band into 2, further out cracks branch at random; concentric cracks are arcs (two chords per
	 *  wedge, so shards get bent, irregular edges and varied sizes). OutRing = band index (0 core .. Rings.Num() outside). */
	static void GlsPattern(FCtx& C, const FDynamicMesh3& Pane, const FGlsPane& Pn, int32 NRad, const TArray<double>& Rings,
	                       TArray<TUniquePtr<FDynamicMesh3>>& Out, TArray<int32>& OutRing)
	{
		const FVector3d Pc = Pn.F.O, Np = Pn.F.N;
		auto Dir2 = [&](double A) { return Pn.F.T1 * FMath::Cos(A) + Pn.F.T2 * FMath::Sin(A); };
		TArray<double> Ang;
		const double Th0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		for (int32 I = 0; I < NRad; ++I) Ang.Add(Th0 + 2 * UE_DOUBLE_PI * (I + C.Rng.FRandRange(-0.32f, 0.32f)) / NRad);
		const double T0 = C.ElapsedMs();
		auto Emit = [&](FDynamicMesh3&& M, int32 Rg) { if (M.TriangleCount() > 0) { Out.Add(MakeUnique<FDynamicMesh3>(MoveTemp(M))); OutRing.Add(Rg); } };
		for (int32 I = 0; I < NRad; ++I)
		{
			// over budget: the rest of the pane is still cut into plain wedges (never lose glass, never stall)
			const bool bCheap = C.ElapsedMs() - T0 > 14.0;
			if (Out.Num() > 0 && C.ElapsedMs() - T0 > 24.0) break;
			const double A0 = Ang[I], A1 = I + 1 < NRad ? Ang[I + 1] : Ang[0] + 2 * UE_DOUBLE_PI;
			FDynamicMesh3 W = Pane;
			if (!ClipKeepNegative(W, Pc, -(Np.Cross(Dir2(A0))), C.Interior)) continue;
			if (!ClipKeepNegative(W, Pc, Np.Cross(Dir2(A1)), C.Interior)) continue;
			TArray<FDynamicMesh3> Outer;
			Outer.Add(MoveTemp(W));
			double RPrev = 0.0;
			for (int32 J = 0; J < Rings.Num() && Outer.Num() > 0; ++J)
			{
				const double R = Rings[J] * C.Rng.FRandRange(0.88f, 1.12f);
				const bool bArc = J >= 1 && (A1 - A0) > 0.3 && !bCheap;
				TArray<FDynamicMesh3> NextOuter, Band;
				for (FDynamicMesh3& M : Outer)
				{
					if (M.TriangleCount() == 0) continue;
					if (!bArc)
					{
						const double Am = 0.5 * (A0 + A1);
						FDynamicMesh3 In, Ou;
						GlsSplit(MoveTemp(M), Pc + Dir2(Am) * (R * FMath::Cos(0.5 * (A1 - A0))), Dir2(Am), C.Interior, In, Ou);
						if (In.TriangleCount()) Band.Add(MoveTemp(In));
						if (Ou.TriangleCount()) NextOuter.Add(MoveTemp(Ou));
					}
					else
					{
						// the concentric crack as an arc: two chords that meet at a jittered mid angle
						const double Am = FMath::Lerp(A0, A1, double(C.Rng.FRandRange(0.35f, 0.65f)));
						const double B1 = 0.5 * (A0 + Am), B2 = 0.5 * (Am + A1);
						FDynamicMesh3 In1, Out1, In2, Out2;
						GlsSplit(MoveTemp(M), Pc + Dir2(B1) * (R * FMath::Cos(0.5 * (Am - A0))), Dir2(B1), C.Interior, In1, Out1);
						GlsSplit(MoveTemp(In1), Pc + Dir2(B2) * (R * FMath::Cos(0.5 * (A1 - Am))), Dir2(B2), C.Interior, In2, Out2);
						if (In2.TriangleCount()) Band.Add(MoveTemp(In2));
						if (Out1.TriangleCount()) NextOuter.Add(MoveTemp(Out1));
						if (Out2.TriangleCount()) NextOuter.Add(MoveTemp(Out2));
					}
				}
				// denser web near the impact: sub-radials (not exactly through the impact point) and branching cracks
				const int32 S = bCheap || J == 0 ? 1 : (J == 1 ? 3 : (J == 2 ? 2 : 1));
				for (FDynamicMesh3& B : Band)
				{
					TArray<FDynamicMesh3> Parts;
					Parts.Add(MoveTemp(B));
					for (int32 K = 1; K < S; ++K)
					{
						const double Ak = A0 + (A1 - A0) * (K + C.Rng.FRandRange(-0.22f, 0.22f)) / S;
						const FVector3d Off = Pc + Dir2(Ak + UE_DOUBLE_PI * 0.5) * (C.Rng.FRandRange(-0.3f, 0.3f) * FMath::Max(RPrev, 0.5));
						FDynamicMesh3 L, Rr;
						GlsSplit(MoveTemp(Parts.Last()), Off, Np.Cross(Dir2(Ak)), C.Interior, L, Rr);
						Parts.Pop();
						if (L.TriangleCount()) Parts.Add(MoveTemp(L));
						if (Rr.TriangleCount()) Parts.Add(MoveTemp(Rr));
					}
					if (J >= 2 && !bCheap && Parts.Num() > 0 && C.Rng.FRand() < 0.45)
					{
						// a branch: a crack leaving the inner arc at a random angle
						const double Ab = FMath::Lerp(A0, A1, double(C.Rng.FRandRange(0.2f, 0.8f)));
						const FVector3d Pb = Pc + Dir2(Ab) * FMath::Lerp(RPrev, R, double(C.Rng.FRandRange(0.1f, 0.5f)));
						const FVector3d Nb = Np.Cross(Dir2(Ab + C.Rng.FRandRange(-0.9f, 0.9f)));
						FDynamicMesh3 L, Rr;
						GlsSplit(MoveTemp(Parts.Last()), Pb, Nb, C.Interior, L, Rr);
						Parts.Pop();
						if (L.TriangleCount()) Parts.Add(MoveTemp(L));
						if (Rr.TriangleCount()) Parts.Add(MoveTemp(Rr));
					}
					for (FDynamicMesh3& Pt : Parts) Emit(MoveTemp(Pt), J);
				}
				Outer = MoveTemp(NextOuter);
				RPrev = R;
			}
			for (FDynamicMesh3& M : Outer) Emit(MoveTemp(M), Rings.Num());
		}
	}

	/** Repeated hits loosen the cracked pane: shards near the impact that earlier hits left in place fall with a
	 *  probability that grows with the number of hits and the energy (held edge shards rarely). */
	static void GlsShake(FCtx& C, const FGlsPane& Pn, int32 Prior, double FallScale)
	{
		if (Prior <= 0 || C.ElapsedMs() > 22.0) return;
		const int32 Mat = C.HitMat;
		const double Rs = (12.0 + 10.0 * FMath::Min(Prior, 4)) * (0.6 + 0.4 * FMath::Sqrt(FallScale));
		FAxisAlignedBox3d GB = FAxisAlignedBox3d::Empty();   // the whole pane (all glass of this material) in the hit frame
		TArray<int32> Near;
		for (int32 T : C.Mesh.TriangleIndicesItr())
		{
			if (TriMaterial(C.Mesh, T) != Mat) continue;
			const FVector3d L = Pn.F.ToLocal(C.Mesh.GetTriCentroid(T));
			if (FMath::Abs(L.Z) > 5.0) continue;
			GB.Contain(FVector3d(L.X, L.Y, 0));
			if (L.Size2D() < Rs) Near.Add(T);
		}
		if (Near.Num() == 0) return;
		const bool bHeldPane = C.Prm.GlassSupport > -0.5 ? C.Prm.GlassSupport > 0.5 : FMath::Max(GB.Width(), GB.Height()) > C.Prm.GlassSupportCm;
		TSet<int32> Seen;
		int32 NShards = 0;
		for (int32 T0 : Near)
		{
			if (Seen.Contains(T0) || !C.Mesh.IsTriangle(T0) || ++NShards > 80) continue;
			TArray<int32> Shard;
			FloodPart(C.Mesh, T0, false, Shard, 2001);   // a whole shard: glass faces + crack faces
			for (int32 T : Shard) Seen.Add(T);
			if (Shard.Num() == 0 || Shard.Num() > 2000) continue;
			bool bOnlyGlass = true;   // never a frame / an uncracked pane still joined to other geometry
			for (int32 T : Shard) { const int32 M = TriMaterial(C.Mesh, T); if (M != Mat && M != C.Interior) { bOnlyGlass = false; break; } }
			if (!bOnlyGlass) continue;
			FAxisAlignedBox3d Sb = FAxisAlignedBox3d::Empty();
			FVector3d Ctr = FVector3d::Zero();
			for (int32 T : Shard) { const FVector3d L = Pn.F.ToLocal(C.Mesh.GetTriCentroid(T)); Sb.Contain(FVector3d(L.X, L.Y, 0)); Ctr += C.Mesh.GetTriCentroid(T); }
			Ctr /= Shard.Num();
			const double E = 0.5;
			const bool bHeld = bHeldPane && (Sb.Min.X <= GB.Min.X + E || Sb.Max.X >= GB.Max.X - E || Sb.Min.Y <= GB.Min.Y + E || Sb.Max.Y >= GB.Max.Y - E);
			const double Dist = Pn.F.ToLocal(Ctr).Size2D();
			const double P = FMath::Clamp(0.18 * Prior * (0.5 + FMath::Sqrt(FallScale)) * Rs / (Dist + 0.3 * Rs), 0.0, 0.85) * (bHeld ? 0.2 : 1.0);
			if (C.Rng.FRand() >= P) continue;
			FDynamicMesh3 Piece;
			CopyTris(C.Mesh, Shard, Piece);
			RemoveTris(C.Mesh, Shard);
			C.bChanged = true;
			C.AddPiece(MoveTemp(Piece), -Pn.F.N * C.Rng.FRandRange(30.f, 160.f) + FVector3d(C.Rng.GetUnitVector()) * 30.0, 0.01);
		}
	}

	// ───────────────────────── fast path: a flat slab pane, all cracks perpendicular to it (2D) ─────────────────────────
	// Every crack plane of the pattern contains the pane normal, so each shard is a prism over a convex polygon: the
	// pattern is plain 2D polygon clipping and the shards are built directly (no 3D plane cuts / hole fills).
	struct FGls2Piece { TArray<FVector2d> P; int32 Ring = 0; };

	static void Gls2Clip(const TArray<FVector2d>& In, const FVector2d& N, double D, TArray<FVector2d>& Out)   // keep N.p <= D
	{
		Out.Reset();
		const int32 Num = In.Num();
		for (int32 I = 0; I < Num; ++I)
		{
			const FVector2d& A = In[I];
			const FVector2d& B = In[(I + 1) % Num];
			const double Da = N.Dot(A) - D, Db = N.Dot(B) - D;
			if (Da <= 0) Out.Add(A);
			if ((Da < 0 && Db > 0) || (Da > 0 && Db < 0)) Out.Add(A + (B - A) * (Da / (Da - Db)));
		}
		// merge near-duplicate points
		for (int32 I = Out.Num() - 1; I >= 0 && Out.Num() > 0; --I)
			if (FVector2d::DistSquared(Out[I], Out[(I + 1) % Out.Num()]) < 1e-8) Out.RemoveAt(I);
	}

	static double Gls2Area(const TArray<FVector2d>& P)
	{
		double A = 0;
		for (int32 I = 0; I < P.Num(); ++I) { const FVector2d& U = P[I]; const FVector2d& V = P[(I + 1) % P.Num()]; A += U.X * V.Y - V.X * U.Y; }
		return 0.5 * A;
	}

	static void Gls2Split(TArray<FVector2d>&& In, const FVector2d& N, double D, TArray<FVector2d>& Neg, TArray<FVector2d>& Pos)
	{
		Gls2Clip(In, N, D, Neg);
		Gls2Clip(In, -N, -D, Pos);
		if (Neg.Num() < 3 || FMath::Abs(Gls2Area(Neg)) < 1e-4) Neg.Reset();
		if (Pos.Num() < 3 || FMath::Abs(Gls2Area(Pos)) < 1e-4) Pos.Reset();
	}

	/** The same pattern as GlsPattern (radials, arcs, sub-radials, branches) on 2D polygons. */
	static void Gls2Pattern(FCtx& C, const TArray<FVector2d>& Outline, int32 NRad, const TArray<double>& Rings, TArray<FGls2Piece>& Out)
	{
		auto Dir = [](double A) { return FVector2d(FMath::Cos(A), FMath::Sin(A)); };
		auto Perp = [](double A) { return FVector2d(-FMath::Sin(A), FMath::Cos(A)); };
		TArray<double> Ang;
		const double Th0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		for (int32 I = 0; I < NRad; ++I) Ang.Add(Th0 + 2 * UE_DOUBLE_PI * (I + C.Rng.FRandRange(-0.32f, 0.32f)) / NRad);
		auto Emit = [&](TArray<FVector2d>&& P, int32 Rg) { if (P.Num() >= 3) { FGls2Piece& G = Out.AddDefaulted_GetRef(); G.P = MoveTemp(P); G.Ring = Rg; } };
		for (int32 I = 0; I < NRad; ++I)
		{
			const double A0 = Ang[I], A1 = I + 1 < NRad ? Ang[I + 1] : Ang[0] + 2 * UE_DOUBLE_PI;
			TArray<FVector2d> W, Tmp;
			Gls2Clip(Outline, -Perp(A0), 0.0, Tmp);            // left of radial A0
			Gls2Clip(Tmp, Perp(A1), 0.0, W);                  // right of radial A1
			if (W.Num() < 3) continue;
			TArray<TArray<FVector2d>> Outer;
			Outer.Add(MoveTemp(W));
			double RPrev = 0.0;
			for (int32 J = 0; J < Rings.Num() && Outer.Num() > 0; ++J)
			{
				const double R = Rings[J] * C.Rng.FRandRange(0.88f, 1.12f);
				const bool bArc = J >= 1 && (A1 - A0) > 0.3 && Outer.Num() == 1;   // arcs while the remainder is one piece
				TArray<TArray<FVector2d>> NextOuter, Band;
				for (TArray<FVector2d>& M : Outer)
				{
					if (!bArc)
					{
						const double Am = 0.5 * (A0 + A1);
						TArray<FVector2d> In, Ou;
						Gls2Split(MoveTemp(M), Dir(Am), R * FMath::Cos(0.5 * (A1 - A0)), In, Ou);
						if (In.Num()) Band.Add(MoveTemp(In));
						if (Ou.Num()) NextOuter.Add(MoveTemp(Ou));
					}
					else
					{
						const double Am = FMath::Lerp(A0, A1, double(C.Rng.FRandRange(0.35f, 0.65f)));
						const double B1 = 0.5 * (A0 + Am), B2 = 0.5 * (Am + A1);
						TArray<FVector2d> In1, Out1, In2, Out2;
						Gls2Split(MoveTemp(M), Dir(B1), R * FMath::Cos(0.5 * (Am - A0)), In1, Out1);
						Gls2Split(MoveTemp(In1), Dir(B2), R * FMath::Cos(0.5 * (A1 - Am)), In2, Out2);
						if (In2.Num()) Band.Add(MoveTemp(In2));
						if (Out1.Num()) NextOuter.Add(MoveTemp(Out1));
						if (Out2.Num()) NextOuter.Add(MoveTemp(Out2));
					}
				}
				const int32 S = J == 0 ? 1 : (J == 1 ? 3 : (J == 2 ? 2 : 1));
				for (TArray<FVector2d>& B : Band)
				{
					TArray<TArray<FVector2d>> Parts;
					Parts.Add(MoveTemp(B));
					for (int32 K = 1; K < S && Parts.Num() > 0; ++K)
					{
						const double Ak = A0 + (A1 - A0) * (K + C.Rng.FRandRange(-0.22f, 0.22f)) / S;
						const FVector2d Off = Perp(Ak) * (C.Rng.FRandRange(-0.3f, 0.3f) * FMath::Max(RPrev, 0.5));
						TArray<FVector2d> L, Rr;
						Gls2Split(Parts.Pop(), Perp(Ak), Perp(Ak).Dot(Off), L, Rr);
						if (L.Num()) Parts.Add(MoveTemp(L));
						if (Rr.Num()) Parts.Add(MoveTemp(Rr));
					}
					// branches: more and more irregular toward the outside
					const int32 NBr = J >= 2 ? (C.Rng.FRand() < 0.55 ? 1 : 0) + (C.Rng.FRand() < 0.25 ? 1 : 0) : 0;
					for (int32 Bi = 0; Bi < NBr && Parts.Num() > 0; ++Bi)
					{
						const int32 Pi = C.Rng.RandRange(0, Parts.Num() - 1);
						const double Ab = FMath::Lerp(A0, A1, double(C.Rng.FRandRange(0.2f, 0.8f)));
						const FVector2d Pb = Dir(Ab) * FMath::Lerp(RPrev, R, double(C.Rng.FRandRange(0.1f, 0.6f)));
						const FVector2d Nb = Perp(Ab + C.Rng.FRandRange(-0.9f, 0.9f));
						TArray<FVector2d> Src = MoveTemp(Parts[Pi]);
						Parts.RemoveAtSwap(Pi);
						TArray<FVector2d> L, Rr;
						Gls2Split(MoveTemp(Src), Nb, Nb.Dot(Pb), L, Rr);
						if (L.Num()) Parts.Add(MoveTemp(L));
						if (Rr.Num()) Parts.Add(MoveTemp(Rr));
					}
					for (TArray<FVector2d>& Pt : Parts) Emit(MoveTemp(Pt), J);
				}
				Outer = MoveTemp(NextOuter);
				RPrev = R;
			}
			for (TArray<FVector2d>& M : Outer) Emit(MoveTemp(M), Rings.Num());
		}
	}

	/** One prism shard into Dst: Top / Bot = 3D positions per polygon vertex (CCW about +FrameN), outer faces FaceMat,
	 *  crack faces SideMat, sides on the pane outline keep FaceMat. */
	static void Gls2Prism(FDynamicMesh3& Dst, const FFrame& Frame, const TArray<FVector3d>& Top, const TArray<FVector3d>& Bot, const TArray<bool>& bOutlineEdge, int32 FaceMat, int32 SideMat)
	{
		const int32 Num = Top.Num();
		if (Num < 3) return;
		TArray<int32> Vt, Vb;
		for (int32 I = 0; I < Num; ++I) { Vt.Add(Dst.AppendVertex(Top[I])); Vb.Add(Dst.AppendVertex(Bot[I])); }
		FPatch Pa(Dst);
		Pa.Frame = Frame;
		Pa.bFlat = true;
		auto Tri = [&](int32 A, int32 B, int32 Cc, const FVector3d& Want)
		{
			const FVector3d Na = (Dst.GetVertex(Cc) - Dst.GetVertex(A)).Cross(Dst.GetVertex(B) - Dst.GetVertex(A));   // UE outward
			if (Na.Dot(Want) >= 0) Pa.Add(A, B, Cc); else Pa.Add(A, Cc, B);
		};
		FVector3d Ct = FVector3d::Zero();
		for (const FVector3d& P : Top) Ct += P;
		Ct /= Num;
		Pa.MatID = FaceMat;
		for (int32 I = 1; I + 1 < Num; ++I) { Tri(Vt[0], Vt[I], Vt[I + 1], Frame.N); Tri(Vb[0], Vb[I], Vb[I + 1], -Frame.N); }
		for (int32 I = 0; I < Num; ++I)
		{
			const int32 J = (I + 1) % Num;
			FVector3d Out = (Top[I] + Top[J]) * 0.5 - Ct;
			Out -= Frame.N * Out.Dot(Frame.N);
			Pa.MatID = bOutlineEdge[I] ? FaceMat : SideMat;
			Tri(Vt[I], Vt[J], Vb[J], Out);
			Tri(Vt[I], Vb[J], Vb[I], Out);
		}
		Pa.Finish();
	}

	/** Fast pane path. false = not a flat convex slab (the 3D path handles it). */
	static bool Gls2Pane(FCtx& C, const TArray<int32>& Part, const FGlsPane& Pn, int32 NRad, const TArray<double>& Rings, double Rc, double Rcr, double FallScale, int32 Prior, double Ek)
	{
		// a flat slab: front faces (+N) on one plane, back faces (-N) on another, the rest perpendicular
		double Zf = -1e18, Zf0 = 1e18, Zb = 1e18, Zb0 = -1e18, AFront = 0;
		for (int32 T : Part)
		{
			double A;
			const FVector3d Nt = TriNormalArea(C.Mesh, T, A);
			const double Dn = Nt.Dot(Pn.F.N);
			FVector3d V3[3];
			C.Mesh.GetTriVertices(T, V3[0], V3[1], V3[2]);
			if (Dn > 0.995) { AFront += A; for (const FVector3d& V : V3) { const double Z = Pn.F.ToLocal(V).Z; Zf = FMath::Max(Zf, Z); Zf0 = FMath::Min(Zf0, Z); } }
			else if (Dn < -0.995) { for (const FVector3d& V : V3) { const double Z = Pn.F.ToLocal(V).Z; Zb = FMath::Min(Zb, Z); Zb0 = FMath::Max(Zb0, Z); } }
			else if (FMath::Abs(Dn) > 0.02) return false;
		}
		if (AFront <= 0 || Zb > 1e17 || Zf - Zf0 > 0.02 || Zb0 - Zb > 0.02 || Zf - Zb < 0.01) return false;
		// convex outline = hull of the pane's vertices in the plane (must match the front area)
		TArray<int32> Verts;
		TriVerts(C.Mesh, Part, Verts);
		TArray<FVector2d> Pts;
		for (int32 V : Verts) { const FVector3d L = Pn.F.ToLocal(C.Mesh.GetVertex(V)); Pts.Add(FVector2d(L.X, L.Y)); }
		Pts.Sort([](const FVector2d& A, const FVector2d& B) { return A.X < B.X || (A.X == B.X && A.Y < B.Y); });
		TArray<FVector2d> Hull;
		auto Cross = [](const FVector2d& O, const FVector2d& A, const FVector2d& B) { return (A.X - O.X) * (B.Y - O.Y) - (A.Y - O.Y) * (B.X - O.X); };
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const int32 Start = Hull.Num();
			for (int32 K = 0; K < Pts.Num(); ++K)
			{
				const FVector2d& P = Pass == 0 ? Pts[K] : Pts[Pts.Num() - 1 - K];
				while (Hull.Num() >= Start + 2 && Cross(Hull[Hull.Num() - 2], Hull.Last(), P) <= 1e-9) Hull.Pop();
				Hull.Add(P);
			}
			Hull.Pop();
		}
		if (Hull.Num() < 3 || FMath::Abs(Gls2Area(Hull) - AFront) > 0.02 * AFront) return false;
		if (Gls2Area(Hull) < 0) Algo::Reverse(Hull);
		TArray<FGls2Piece> Pieces;
		Gls2Pattern(C, Hull, NRad, Rings, Pieces);
		C.Mark(TEXT("g.pattern2d"));
		if (Pieces.Num() == 0) return false;
		RemoveTris(C.Mesh, Part);
		C.bChanged = true;
		const bool bLaminated = C.Prm.GlassLaminated > 0.5;
		const bool bPerf = C.Pen.bPerforates;
		const double PCrush = FMath::Clamp(0.15 + 0.5 * FMath::Sqrt(FallScale), 0.0, 0.95);
		const double Rk = Rcr + C.Cal * 3.0 * FMath::Sqrt(FMath::Max(FallScale - 0.3, 0.0)) + (Prior > 0 ? Rcr * Prior : 0.0);
		const double H = Zf - Zb;
		const double RCone = 2.2 * Rcr;
		const FVector3d In = -Pn.F.N;
		const int32 FaceMat = C.HitMat;
		double TotalKg = 0;
		for (const FGls2Piece& G : Pieces) TotalKg += FMath::Abs(Gls2Area(G.P)) * H * 1e-6 * C.Prm.DensityKgM3;
		TotalKg = FMath::Max(TotalKg, 0.01);
		const double Vfrag = FMath::Clamp(FMath::Sqrt(2.0 * C.Prm.FragmentEnergyFrac * FMath::Max(50.0, Ek * 0.1) / TotalKg), 1.0, 14.0) * 100.0;
		FDynamicMesh3 Stay;
		InitLike(Stay, C.Mesh);
		for (FGls2Piece& G : Pieces)
		{
			const int32 Num = G.P.Num();
			FVector2d Cg(0, 0);
			FVector2d Mn(1e18, 1e18), Mx(-1e18, -1e18);
			for (const FVector2d& P : G.P) { Cg += P; Mn = FVector2d(FMath::Min(Mn.X, P.X), FMath::Min(Mn.Y, P.Y)); Mx = FVector2d(FMath::Max(Mx.X, P.X), FMath::Max(Mx.Y, P.Y)); }
			Cg /= Num;
			const double Dist = Cg.Length();
			const double E = 0.3;
			const bool bHeld = (Pn.bSide[0] && Mn.X <= Pn.UMin + E) || (Pn.bSide[1] && Mx.X >= Pn.UMax - E) || (Pn.bSide[2] && Mn.Y <= Pn.VMin + E) || (Pn.bSide[3] && Mx.Y >= Pn.VMax - E);
			bool bStay;
			if (G.Ring == 0) bStay = !bPerf;
			else if (bLaminated || !bPerf) bStay = true;
			else if (!Pn.bSupported) bStay = false;
			else if (G.Ring == 1) bStay = C.Rng.FRand() > PCrush;
			else if (Dist < Rk) bStay = false;
			else if (bHeld) bStay = C.Rng.FRand() > 0.05 * FallScale;
			else bStay = C.Rng.FRand() > FMath::Clamp(0.15 * FallScale * Rk / FMath::Max(Dist, 1.0), 0.0, 0.6);
			if (G.Ring == 0 && bPerf) continue;
			// outline edges keep the glass face material
			TArray<bool> bOut;
			for (int32 I = 0; I < Num; ++I)
			{
				const FVector2d& A = G.P[I]; const FVector2d& B = G.P[(I + 1) % Num];
				bool bOn = false;
				for (int32 K = 0; K < Hull.Num() && !bOn; ++K)
				{
					const FVector2d& H0 = Hull[K]; const FVector2d& H1 = Hull[(K + 1) % Hull.Num()];
					const FVector2d D = (H1 - H0).GetSafeNormal();
					const FVector2d Nn(-D.Y, D.X);
					bOn = FMath::Abs((A - H0).Dot(Nn)) < 1e-3 && FMath::Abs((B - H0).Dot(Nn)) < 1e-3;
				}
				bOut.Add(bOn);
			}
			TArray<FVector3d> Top, Bot;
			for (const FVector2d& P : G.P) { Top.Add(Pn.F.FromLocal(FVector3d(P.X, P.Y, Zf))); Bot.Add(Pn.F.FromLocal(FVector3d(P.X, P.Y, Zb))); }
			if (bStay)
			{
				// visible cracks: hairline gap (wider near the hole), tilt toward the exit about the shard's outer edge,
				// a tiny offset; conchoidal spall cone on the exit face around the hole
				const double Size = FMath::Max((Mx - Mn).Length(), 0.3);
				const double Gap = C.Prm.GlassGapCm * (1.0 + 2.0 * FMath::Exp(-Dist / (2.0 * Rcr)));
				const double Shrink = FMath::Clamp(Gap / Size, 0.0, 0.12);
				const FVector3d Ctr = Pn.F.FromLocal(FVector3d(Cg.X, Cg.Y, 0.5 * (Zf + Zb)));
				const FVector2d Rad2 = Dist > 1e-6 ? Cg / Dist : FVector2d(1, 0);
				const FVector3d Rad = Pn.F.T1 * Rad2.X + Pn.F.T2 * Rad2.Y;
				double Far = -1e18; FVector3d Pivot = Ctr;
				for (int32 I = 0; I < Num; ++I) { const double Pr = G.P[I].Dot(Rad2); if (Pr > Far) { Far = Pr; Pivot = Top[I]; } }
				const FVector3d Axis = In.Cross(Rad).GetSafeNormal();
				const double Ang = FMath::DegreesToRadians(C.Prm.GlassTiltDeg * C.Rng.FRandRange(0.3f, 1.0f) * FMath::Clamp(2.0 * Rcr / FMath::Max(Dist, 0.5), 0.15, 1.5) * (bLaminated ? 0.5 : 1.0));
				const FVector3d Lift = Pn.F.N * (C.Rng.FRandRange(-0.4f, 0.4f) * Gap);
				auto Xf = [&](FVector3d P, bool bBack, const FVector2d& Q)
				{
					if (bBack && bPerf && Q.Length() < RCone) P += Pn.F.N * (0.55 * H * FMath::Pow(1.0 - Q.Length() / RCone, 1.2));
					P = Ctr + (P - Ctr) * (1.0 - Shrink) + Lift;
					if (Axis.SquaredLength() > 0.5 && Ang > 0) P = Pivot + GlsRotate(P - Pivot, Axis, Ang);
					return P;
				};
				for (int32 I = 0; I < Num; ++I) { Top[I] = Xf(Top[I], false, G.P[I]); Bot[I] = Xf(Bot[I], true, G.P[I]); }
				Gls2Prism(Stay, Pn.F, Top, Bot, bOut, FaceMat, C.Interior);
			}
			else
			{
				FDynamicMesh3 Piece;
				InitLike(Piece, C.Mesh);
				Gls2Prism(Piece, Pn.F, Top, Bot, bOut, FaceMat, C.Interior);
				const FVector3d Ctr = Pn.F.FromLocal(FVector3d(Cg.X, Cg.Y, 0.5 * (Zf + Zb)));
				const double Fall = FMath::Exp(-Dist / FMath::Max(Rk, 5.0));
				const FVector3d Vel = In * (Vfrag * (0.15 + 0.9 * Fall)) + GlsRadial(Ctr, C.P, Pn.F.N) * (Vfrag * 0.3 * Fall) + FVector3d(C.Rng.GetUnitVector()) * 20.0;
				C.AddPiece(MoveTemp(Piece), Vel, 0.002);
			}
		}
		if (Stay.TriangleCount() > 0) AppendAll(C.Mesh, Stay);
		C.Mark(TEXT("g.fate2d"));
		return true;
	}

	/** Tempered pane: the whole sheet dices; it leaves as clumps plus a shower of small cubes. */
	static bool GlsTempered(FCtx& C, const TArray<int32>& Part, const FGlsPane& Pn, double Ek)
	{
		FDynamicMesh3 Pane;
		CopyTris(C.Mesh, Part, Pane);
		const double Su = Pn.UMax - Pn.UMin, Sv = Pn.VMax - Pn.VMin;
		const double Cl = FMath::Max(C.Prm.GlassClumpCm, 3.0);
		const int32 Ku = FMath::Clamp(FMath::RoundToInt(Su / Cl), 1, 8), Kv = FMath::Clamp(FMath::RoundToInt(Sv / Cl), 1, 8);
		TArray<FDynamicMesh3> Strips;
		{
			FDynamicMesh3 Rem = MoveTemp(Pane);
			for (int32 I = 1; I < Ku && Rem.TriangleCount() > 0 && C.ElapsedMs() < 18.0; ++I)
			{
				const double Uc = Pn.UMin + Su * (I + C.Rng.FRandRange(-0.3f, 0.3f)) / Ku;
				const FVector3d Wn = (Pn.F.T1 + Pn.F.T2 * C.Rng.FRandRange(-0.25f, 0.25f)).GetSafeNormal();
				const FVector3d P = Pn.F.FromLocal(FVector3d(Uc, 0, 0));
				FDynamicMesh3 L = Rem, Rr = Rem;
				if (ClipKeepNegative(L, P, Wn, C.Interior)) Strips.Add(MoveTemp(L));
				if (!ClipKeepNegative(Rr, P, -Wn, C.Interior)) { Rem = FDynamicMesh3(); break; }
				Rem = MoveTemp(Rr);
			}
			if (Rem.TriangleCount() > 0) Strips.Add(MoveTemp(Rem));
		}
		TArray<FDynamicMesh3> Clumps;
		for (FDynamicMesh3& S : Strips)
		{
			FDynamicMesh3 Rem = MoveTemp(S);
			for (int32 J = 1; J < Kv && Rem.TriangleCount() > 0 && C.ElapsedMs() < 20.0; ++J)
			{
				const double Vc = Pn.VMin + Sv * (J + C.Rng.FRandRange(-0.3f, 0.3f)) / Kv;
				const FVector3d Wn = (Pn.F.T2 + Pn.F.T1 * C.Rng.FRandRange(-0.25f, 0.25f)).GetSafeNormal();
				const FVector3d P = Pn.F.FromLocal(FVector3d(0, Vc, 0));
				FDynamicMesh3 L = Rem, Rr = Rem;
				if (ClipKeepNegative(L, P, Wn, C.Interior)) Clumps.Add(MoveTemp(L));
				if (!ClipKeepNegative(Rr, P, -Wn, C.Interior)) { Rem = FDynamicMesh3(); break; }
				Rem = MoveTemp(Rr);
			}
			if (Rem.TriangleCount() > 0) Clumps.Add(MoveTemp(Rem));
		}
		if (Clumps.Num() == 0) return false;
		RemoveTris(C.Mesh, Part);
		C.bChanged = true;
		const FVector3d In = -Pn.F.N;   // into the pane (exit side)
		for (FDynamicMesh3& Cm : Clumps)
		{
			FVector3d Ctr;
			Volume(Cm, &Ctr);
			const double Dist = FVector3d::Distance(Ctr, C.P);
			const double Near = FMath::Exp(-Dist / 20.0);
			const FVector3d V = In * (FMath::Clamp(Ek / 400.0, 0.3, 5.0) * 100.0 * Near + 20.0) + FVector3d(C.Rng.GetUnitVector()) * 30.0;
			C.AddPiece(MoveTemp(Cm), V, 0.05);
		}
		// the dice shower around the impact (more cubes for more energy; the rest is FX)
		const int32 NDice = FMath::Clamp(FMath::RoundToInt(Ek / 120.0), 8, 36);
		const double Dc = FMath::Max(C.Prm.GlassDiceCm, 0.3);
		for (int32 I = 0; I < NDice && C.ElapsedMs() < 24.0; ++I)
		{
			const double A = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI), R = 8.0 * FMath::Sqrt(C.Rng.FRand());
			FFrame F;
			F.Init(Pn.F.FromLocal(FVector3d(FMath::Cos(A) * R, FMath::Sin(A) * R, 0.0)), Pn.F.N, FVector3d(C.Rng.GetUnitVector()));
			const double S = 0.5 * Dc * C.Rng.FRandRange(0.7f, 1.3f);
			FDynamicMesh3 Cube;
			MakeChunk(Cube, C.Mesh, F, FVector3d(S, S * C.Rng.FRandRange(0.7f, 1.0f), FMath::Max(0.5 * C.T, 0.15)), C.HitMat, C.Interior, C.Rng);
			const FVector3d V = In * C.Rng.FRandRange(250.f, 700.f) + FVector3d(C.Rng.GetUnitVector()) * 150.0;
			C.AddPiece(MoveTemp(Cube), V, 0.002);
		}
		return true;
	}

	void GlassHit(FCtx& C)
	{
		TArray<int32> Part;
		FloodPart(C.Mesh, C.HitTri, true, Part, 20001);
		if (Part.Num() > 0 && Part.Num() <= 20000 && OpenEdgeFraction(C.Mesh, Part) > 0.0)
		{
			// a shard of an already cracked pane: its glass faces + its crack faces (interior material) form one closed piece
			TArray<int32> Comp;
			FloodPart(C.Mesh, C.HitTri, false, Comp, 20001);
			bool bShard = Comp.Num() > 0 && Comp.Num() <= 20000;
			for (int32 T : Comp) { const int32 M = TriMaterial(C.Mesh, T); if (M != C.HitMat && M != C.Interior) { bShard = false; break; } }
			if (bShard && OpenEdgeFraction(C.Mesh, Comp) <= 0.0) Part = MoveTemp(Comp);
		}
		if (Part.Num() > 0 && Part.Num() <= 20000 && OpenEdgeFraction(C.Mesh, Part) > 0.0)
		{
			// render-data soup (front / back / edges not welded): weld, then look again
			WeldBoundaryLocal(C.Mesh, Part, 0.01);
			const int32 Seed = FindHitTriangle(C.Mesh, C.P, C.D, 2.0);
			Part.Reset();
			if (Seed >= 0) { C.HitTri = Seed; FloodPart(C.Mesh, Seed, true, Part, 20001); }
		}
		FAxisAlignedBox3d Bx;
		PartBoundsInfo(C.Mesh, Part, Bx);
		const FVector3d Ext = Bx.Max - Bx.Min;
		const double MaxE = FMath::Max3(Ext.X, Ext.Y, Ext.Z);
		const bool bHuge = Part.Num() == 0 || Part.Num() > 20000 || MaxE > 400.0;
		const double Ek = FMath::Max(double(C.Hit.World.EnergyJ), 0.5 * C.MassKg * C.SpeedMs * C.SpeedMs);
		if (bHuge) { ShellHit(C, EShell::Plastic); return; }

		// pane normal: area-weighted normal of the faces that look like the struck face
		FVector3d Np = FVector3d::Zero();
		{
			double A0;
			const FVector3d Nh = TriNormalArea(C.Mesh, C.HitTri, A0);
			for (int32 T : Part) { double A; const FVector3d Nt = TriNormalArea(C.Mesh, T, A); if (Nt.Dot(Nh) > 0.9) Np += Nt * A; }
			Np = Np.GetSafeNormal();
			if (Np.SquaredLength() < 0.5) Np = -C.D;
			if (Np.Dot(C.D) > 0) Np = -Np;   // toward the shooter
		}
		FGlsPane Pn;
		Pn.F.Init(C.P, Np, FMath::Abs(Np.Z) < 0.9 ? FVector3d::UnitZ() : FVector3d::UnitX());
		{
			TArray<int32> Verts;
			TriVerts(C.Mesh, Part, Verts);
			Pn.UMin = Pn.VMin = 1e18; Pn.UMax = Pn.VMax = -1e18;
			double ZMin = 1e18, ZMax = -1e18;
			for (int32 V : Verts)
			{
				const FVector3d L = Pn.F.ToLocal(C.Mesh.GetVertex(V));
				Pn.UMin = FMath::Min(Pn.UMin, L.X); Pn.UMax = FMath::Max(Pn.UMax, L.X);
				Pn.VMin = FMath::Min(Pn.VMin, L.Y); Pn.VMax = FMath::Max(Pn.VMax, L.Y);
				ZMin = FMath::Min(ZMin, L.Z); ZMax = FMath::Max(ZMax, L.Z);
			}
			Pn.Extent = FMath::Max(Pn.UMax - Pn.UMin, Pn.VMax - Pn.VMin);
			// a pane: thin along its normal compared with its extent
			if (!(ZMax - ZMin < 0.15 * Pn.Extent))
			{
				// bottles, jars, blocks: BSP shatter
				if (MaxE < 200.0)
				{
					const int32 Count = FMath::Clamp(int32(5 + C.Pen.DepositedJ / 250.0), 5, 16);
					if (ShatterPart(C, Part, false, Count, 0.0)) { RecordHit(C, C.Pen.DepositedJ, C.Pen.EntryRadiusCm); return; }
				}
				ShellHit(C, EShell::Plastic);
				return;
			}
		}
		GlsSupport(C, Part, Pn);
		C.Mark(TEXT("g.pane"));

		if (C.Prm.GlassTempered > 0.5)
		{
			if (GlsTempered(C, Part, Pn, Ek)) { RecordHit(C, float(Ek), float(C.Cal)); return; }
		}

		// radial count from the impact velocity and pane thickness (clamped: bullets are far above the tested range)
		const double NrF = GlassRadialCrackCount(C.Prm, C.SpeedMs, C.T);
		const int32 NRad = FMath::Clamp(FMath::RoundToInt(NrF) + C.Rng.RandRange(-1, 1), FMath::Max(3, C.Prm.GlassNMin), FMath::Max(3, C.Prm.GlassNMax));
		// rings: [0] pulverised core (~1 calibre: the hole), [1] crushed zone (dense web of small chips, the exit-side
		// spall cone); further concentric cracks only for a pane held at its edges, at uneven spacing
		TArray<double> Rings;
		const double Rc = FMath::Max(0.2, C.Prm.GlassCoreCal * C.Cal * C.Rng.FRandRange(0.85f, 1.2f));
		const double Rcr = FMath::Max(Rc * 1.8, C.Prm.GlassCrushCal * C.Cal * C.Rng.FRandRange(0.85f, 1.2f));
		Rings.Add(Rc);
		Rings.Add(Rcr);
		const double FallScale = FMath::Clamp(Ek / FMath::Max(C.Prm.GlassFallJ, 1.0), 0.0, 3.0);
		if (Pn.bSupported)
		{
			double R = FMath::Max(Rcr * 1.7, C.Prm.GlassRing0Cal * C.Cal * C.Rng.FRandRange(0.8f, 1.3f) * (0.8 + 0.4 * FMath::Sqrt(FallScale)));
			// cost: wedges x bands stay ~<= 60 pieces before sub-splits
			const int32 RingCap = FMath::Min(FMath::Max(0, C.Prm.GlassRingMax), FMath::Max(1, 60 / FMath::Max(NRad, 1) - 3));
			while (R < Pn.Extent * 0.75 && Rings.Num() < 2 + RingCap)
			{
				Rings.Add(R);
				R *= C.Rng.FRandRange(float(C.Prm.GlassRingGrowLo), float(C.Prm.GlassRingGrowHi));
			}
		}
		// earlier hits on this pane (repeated hits loosen it)
		int32 Prior = 0;
		if (const TArray<FHitRec>* Log = GetHitLog(C.Mesh))
			for (const FHitRec& H : *Log) if (H.Mat == uint8(C.Mat) && FVector3d::Distance(FVector3d(H.P), C.P) < 60.0) ++Prior;
		if (Gls2Pane(C, Part, Pn, NRad, Rings, Rc, Rcr, FallScale, Prior, Ek))
		{
			GlsShake(C, Pn, Prior, FallScale);
			RecordHit(C, float(Ek), float(Rc));
			return;
		}
		FDynamicMesh3 Pane;
		CopyTris(C.Mesh, Part, Pane);
		TArray<TUniquePtr<FDynamicMesh3>> Shards;
		TArray<int32> Ring;
		GlsPattern(C, Pane, Pn, NRad, Rings, Shards, Ring);
		C.Mark(TEXT("g.pattern"));
		if (Shards.Num() == 0) { ShellHit(C, EShell::Plastic); return; }
		RemoveTris(C.Mesh, Part);
		C.bChanged = true;

		const bool bLaminated = C.Prm.GlassLaminated > 0.5;
		const bool bPerf = C.Pen.bPerforates;
		// a small hole: the core leaves, the crushed zone partly (more for more energy); only high energy knocks out more
		const double PCrush = FMath::Clamp(0.15 + 0.5 * FMath::Sqrt(FallScale), 0.0, 0.95);
		const double Rk = Rcr + C.Cal * 3.0 * FMath::Sqrt(FMath::Max(FallScale - 0.3, 0.0)) + (Prior > 0 ? Rcr * Prior : 0.0);
		const double H = FMath::Max(C.T, 0.05);
		const double RCone = 2.2 * Rcr;   // exit-face spall cone
		double TotalKg = 0;
		for (const auto& S : Shards) TotalKg += Volume(*S) * 1e-6 * C.Prm.DensityKgM3;
		TotalKg = FMath::Max(TotalKg, 0.01);
		const double Vfrag = FMath::Clamp(FMath::Sqrt(2.0 * C.Prm.FragmentEnergyFrac * FMath::Max(50.0, Ek * 0.1) / TotalKg), 1.0, 14.0) * 100.0;
		const FVector3d In = -Pn.F.N;
		for (int32 I = 0; I < Shards.Num(); ++I)
		{
			FDynamicMesh3& S = *Shards[I];
			FVector3d Ctr;
			Volume(S, &Ctr);
			const FVector3d Lc = Pn.F.ToLocal(Ctr);
			const double Dist = Lc.Size2D();
			const int32 Rg = Ring.IsValidIndex(I) ? Ring[I] : 0;
			// edge contact: the shard reaches a supported pane edge
			const FAxisAlignedBox3d Sb = Bounds(S);
			bool bHeld = false;
			{
				double U0 = 1e18, U1 = -1e18, V0 = 1e18, V1 = -1e18;
				for (int32 Vv : S.VertexIndicesItr()) { const FVector3d L = Pn.F.ToLocal(S.GetVertex(Vv)); U0 = FMath::Min(U0, L.X); U1 = FMath::Max(U1, L.X); V0 = FMath::Min(V0, L.Y); V1 = FMath::Max(V1, L.Y); }
				const double E = 0.3;
				bHeld = (Pn.bSide[0] && U0 <= Pn.UMin + E) || (Pn.bSide[1] && U1 >= Pn.UMax - E) || (Pn.bSide[2] && V0 <= Pn.VMin + E) || (Pn.bSide[3] && V1 >= Pn.VMax - E);
			}
			bool bStay;
			if (Rg == 0) bStay = !bPerf;                                   // the core is powder (FX) when the bullet went through
			else if (bLaminated || !bPerf) bStay = true;                     // the interlayer / an unbroken back holds them
			else if (!Pn.bSupported) bStay = false;                          // a loose pane comes apart
			else if (Rg == 1) bStay = C.Rng.FRand() > PCrush;                // crushed chips around the hole
			else if (Dist < Rk) bStay = false;                               // knocked out (high energy / repeated hits)
			else if (bHeld) bStay = C.Rng.FRand() > 0.05 * FallScale;        // held by the frame
			else bStay = C.Rng.FRand() > FMath::Clamp(0.15 * FallScale * Rk / FMath::Max(Dist, 1.0), 0.0, 0.6);
			if (Rg == 0 && bPerf) continue;
			if (bStay)
			{
				// visible cracks: a hairline gap (wider near the hole), a per-shard tilt toward the exit about the shard's
				// outer edge and a tiny offset, so every shard catches the light differently; exit-face spall cone
				const double Size = FMath::Max(Sb.DiagonalLength(), 0.3);
				const double Gap = C.Prm.GlassGapCm * (1.0 + 2.0 * FMath::Exp(-Dist / (2.0 * Rcr)));
				const double Shrink = FMath::Clamp(Gap / Size, 0.0, 0.12);
				FVector3d Rad = Ctr - C.P; Rad -= Pn.F.N * Rad.Dot(Pn.F.N);
				Rad = Rad.SquaredLength() > 1e-8 ? Rad.GetSafeNormal() : Pn.F.T1;
				double Far = -1e18; FVector3d Pivot = Ctr;
				for (int32 Vv : S.VertexIndicesItr()) { const double Pr = (S.GetVertex(Vv) - C.P).Dot(Rad); if (Pr > Far) { Far = Pr; Pivot = S.GetVertex(Vv); } }
				const FVector3d Axis = In.Cross(Rad).GetSafeNormal();
				const double Ang = FMath::DegreesToRadians(C.Prm.GlassTiltDeg * C.Rng.FRandRange(0.3f, 1.0f) * FMath::Clamp(2.0 * Rcr / FMath::Max(Dist, 0.5), 0.15, 1.5) * (bLaminated ? 0.5 : 1.0));
				const FVector3d Lift = Pn.F.N * (C.Rng.FRandRange(-0.4f, 0.4f) * Gap);
				for (int32 Vv : S.VertexIndicesItr())
				{
					FVector3d P = S.GetVertex(Vv);
					const FVector3d L = Pn.F.ToLocal(P);
					if (L.Z < -0.5 * H && L.Size2D() < RCone && bPerf)
						P += Pn.F.N * (0.55 * H * FMath::Pow(1.0 - L.Size2D() / RCone, 1.2));   // conchoidal spall on the exit face
					P = Ctr + (P - Ctr) * (1.0 - Shrink) + Lift;
					if (Axis.SquaredLength() > 0.5 && Ang > 0) P = Pivot + GlsRotate(P - Pivot, Axis, Ang);
					S.SetVertex(Vv, P);
				}
				AppendAll(C.Mesh, S);
			}
			else
			{
				const double Fall = FMath::Exp(-Dist / FMath::Max(Rk, 5.0));
				const FVector3d Vel = In * (Vfrag * (0.15 + 0.9 * Fall)) + GlsRadial(Ctr, C.P, Pn.F.N) * (Vfrag * 0.3 * Fall) + FVector3d(C.Rng.GetUnitVector()) * 20.0;
				C.AddPiece(MoveTemp(S), Vel, 0.002);
			}
		}
		GlsShake(C, Pn, Prior, FallScale);
		C.Mark(TEXT("g.fate"));
		RecordHit(C, float(Ek), float(Rc));
	}
}

	double GlassRadialCrackCount(const FMaterialParams& Mat, double SpeedMs, double ThicknessCm)
	{
		const double H = FMath::Max(ThicknessCm, 0.02);
		const double V = FMath::Max(SpeedMs, 0.1);
		const double N = Mat.GlassNRef * FMath::Pow(V / FMath::Max(Mat.GlassVRefMs, 0.1), Mat.GlassVExp) * FMath::Pow(FMath::Max(Mat.GlassHRefCm, 0.001) / H, Mat.GlassHExp);
		return FMath::Clamp(N, double(FMath::Max(3, Mat.GlassNMin)), double(FMath::Max(3, Mat.GlassNMax)));
	}
}
