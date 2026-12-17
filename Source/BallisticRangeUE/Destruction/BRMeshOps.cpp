// Per-material bullet damage on FDynamicMesh3 (wave 1 OPS, wave 2 MATERIALS). See BRMeshOps.h for the map of files.
//
// What each material does (all damage is local: work is bounded by the hit region, not the mesh size):
//  SheetMetal  BRMeshOpsMetal.cpp: plug / petal / hole-enlargement selected from the bullet nose (calibre table), t/d
//              and v / V_bl; 4-7 petals torn along mesh edges (real slits) and curled toward the exit; plastic dish.
//  SteelPlate  lead-splash crater / dimple (bare steel exposed); a perforation punches a clean plug hole with a bulged
//              exit lip and ejects the plug.
//  Wood        clean small entry, splintered exit elongated along the grain with grain-aligned slivers + flying
//              splinters, tunnel; the removed cross-section accumulates per member and the member snaps with a stepped,
//              grain-following splinter break (BRMeshOpsBreak.cpp MaterialCut); big / near-end hits split the board
//              lengthwise along the grain (anisotropy: weak across the fibres).
//  Concrete /  faceted spall cone with an aggregate-cell floor on the entry, bigger scab on the exit face, tunnel, spall
//  Stone       chunks, radial crack grooves on heavy hits, and a spall slab released when hits accumulate in one spot;
//              small blocks / bricks / rocks shatter when the energy (this + accumulated) exceeds their fracture energy.
//  Glass       BRMeshOpsGlass.cpp: impact-centred radial (count ~ sqrt(v), thickness) + concentric (edge-supported panes
//              only) pattern, pulverised core, shards stay in the frame or fall by energy; tempered panes dice,
//              laminated panes hold.  Bottles etc. shatter into BSP chunks.
//  Ceramic     shatters into BSP chunks (pots, insulators); very large ceramic parts crater instead.
//  Plastic     hole with ragged rim and radial cracks, shallow dish; small parts shatter on big hits.
//  Rubber      small self-closing hole, tiny dish.   Soft  fabric hole / tear (thin) or a sand-bag crater (thick).
//  Foliage     trunks / branches behave like (green) wood.
//  Soil        (wave 3) BRMeshOpsSoil.cpp: crater along the shot (D ~ E^1/4), ejecta rim, repose-angle slumping, depth
//              accumulates over hits, clumps thrown as "soil_clump" pieces.  dmg.model "pulp": BRMeshOpsPulp.cpp.
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMeshEditor.h"
#include "Selections/MeshConnectedComponents.h"
#include "Misc/FileHelper.h"
#include "HAL/PlatformTime.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	static const TCHAR* BRMeshOpsMatName(EBRDestMat M)
	{
		static const TCHAR* N[] = { TEXT("SteelPlate"), TEXT("SheetMetal"), TEXT("Wood"), TEXT("Concrete"), TEXT("Stone"), TEXT("Glass"), TEXT("Ceramic"), TEXT("Plastic"), TEXT("Rubber"), TEXT("Soft"), TEXT("Foliage"), TEXT("Soil") };
		return uint8(M) < UE_ARRAY_COUNT(N) ? N[uint8(M)] : TEXT("?");
	}

	double FCtx::ElapsedMs() const { return (FPlatformTime::Seconds() - StartS) * 1000.0; }

	void FCtx::AddPiece(FDynamicMesh3&& M, const FVector3d& VelCmS, double MinVolCm3, FName PieceMat)
	{
		if (M.TriangleCount() < 4) return;
		if (Volume(M) < MinVolCm3) return;
		Pieces.Add(MakeUnique<FDynamicMesh3>(MoveTemp(M)));
		Vels.Add(FVector(VelCmS));
		PieceMats.Add(PieceMat);
	}

	void RecordHit(FCtx& C, float Value, float Radius)
	{
		TArray<FHitRec>* Log = GetHitLog(C.Mesh, true);
		if (!Log) return;
		FHitRec R;
		R.P = FVector3f(C.P);
		R.D = FVector3f(C.D);
		R.Value = Value;
		R.Radius = Radius;
		R.Mat = uint8(C.Mat);
		Log->Add(R);
		if (Log->Num() > 512) Log->RemoveAt(0, Log->Num() - 512);
	}

	/** Bounding radius of a triangle around its centroid. */
	double TriRadius(const FDynamicMesh3& M, int32 T)
	{
		FVector3d A, B, D;
		M.GetTriVertices(T, A, B, D);
		const FVector3d Ctr = (A + B + D) / 3.0;
		return FMath::Sqrt(FMath::Max3(FVector3d::DistSquared(Ctr, A), FVector3d::DistSquared(Ctr, B), FVector3d::DistSquared(Ctr, D)));
	}

	/** Vertex normal (area weighted) from the geometry. */
	static FVector3d VertexNormal(const FDynamicMesh3& M, int32 V)
	{
		FVector3d N = FVector3d::Zero();
		M.EnumerateVertexTriangles(V, [&](int32 T) { double A; N += TriNormalArea(M, T, A) * A; });
		return N.GetSafeNormal();
	}

	// ───────────────────────────── crater (height-field carve along -OutN) ─────────────────────────────
	/** Area-weighted normal of the surface within Radius of P that faces like Hint (crater axis). */
	FVector3d AverageNormal(FCtx& C, const FVector3d& P, const FVector3d& Hint, double Radius)
	{
		TArray<int32> Tris;
		TrianglesInCapsule(C.Mesh, FCapsule{ P, P, Radius }, Tris, C.Sc());
		FVector3d Sum = FVector3d::Zero();
		for (int32 T : Tris)
		{
			double A;
			const FVector3d N = TriNormalArea(C.Mesh, T, A);
			if (N.Dot(Hint) > 0.2) Sum += N * A;
		}
		const FVector3d R = Sum.GetSafeNormal();
		return R.SquaredLength() > 0.5 && R.Dot(Hint) > 0.5 ? R : Hint;
	}

	void CarveCrater(FCtx& C, const FVector3d& Center, const FVector3d& OutNIn, FCrater& K)
	{
		if (K.Radius < 0.03 || (K.Depth < 0.003 && K.LiftAmp <= 0)) return;
		// carve along the mean surface normal around the hit (a later hit on a crater wall must not carve sideways)
		const FVector3d OutN = K.DepthFn ? OutNIn.GetSafeNormal() : AverageNormal(C, Center, OutNIn, K.Radius);
		FFrame F;
		F.Init(Center, OutN, K.MajorDir.SquaredLength() > 0.5 ? K.MajorDir : C.D);
		const double Major = K.Radius * FMath::Max(1.0, K.Aniso) * (1.0 + K.Irregular);
		const double Rmax = Major * (K.LiftAmp > 0 ? 1.4 : 1.1);
		FCapsule Cap{ Center + OutN * (FMath::Max(K.LiftAmp, 0.0) + 0.5), Center - OutN * (K.Depth + 0.5), Rmax };
		TArray<int32> Tris;
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
		WeldBoundaryLocal(C.Mesh, Tris, 0.01);
		C.Mark(TEXT("c.weld"));
		FRefine Rf;
		Rf.Region = Cap;
		Rf.AxisP = Center;
		Rf.AxisD = OutN;
		const double Minor = K.Radius / FMath::Max(1.0, FMath::Sqrt(K.Aniso));
		Rf.H0 = FMath::Max3(Minor / 3.0, Major / 7.0, 0.2) * C.Coarsen * FMath::Clamp(K.RefineScale, 0.3, 2.0);
		if (K.CellCm > 0) Rf.H0 = FMath::Max(0.25, FMath::Min(Rf.H0, K.CellCm / 2.2 * C.Coarsen));
		Rf.FlatRadius = K.DepthFn ? Major * 0.9 : Minor * 0.4;
		Rf.Growth = 0.5;
		Rf.HMax = FMath::Max(Major / 2.0, Rf.H0);
		Rf.MaxSplits = 700;   // bounded growth per crater (render + collision rebuild cost downstream)
		const double Dp = K.Depth;
		Rf.VertexFilter = [Center, OutN, Dp, Rmax](const FVector3d& M)
		{
			const double Z = (M - Center).Dot(OutN);
			return Z > -(Dp + 1.0) && Z < Rmax * 0.5 + 0.5;
		};
		Rf.Scope = C.Sc();
		Refine(C.Mesh, Rf);
		C.Mark(TEXT("c.refine"));
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
		K.Region = Tris;
		TArray<int32> Verts;
		TriVerts(C.Mesh, Tris, Verts);
		TMap<int32, double> Moved;   // vertex -> carve depth of this hit (lift not counted)
		for (int32 V : Verts)
		{
			const FVector3d Pos = C.Mesh.GetVertex(V);
			const FVector3d L = F.ToLocal(Pos);
			const double H = -L.Z;   // depth below the crater plane
			if (H < -Rmax * 0.3 || H > K.Depth * (K.CellCm > 0 ? 1.5 : 1.0) + 0.5) continue;
			const double X = L.X / FMath::Max(1.0, K.Aniso), Y = L.Y;
			const double Rho = FMath::Sqrt(X * X + Y * Y), Th = FMath::Atan2(Y, X);
			// aggregate cell (jittered grid in the crater plane): every cell is a planar facet with its own height / tilt
			double CellOff = 0.0, CellFacet = 0.0;
			if (K.CellCm > 0)
			{
				const double Cs = K.CellCm;
				const int32 Ix = FMath::FloorToInt(L.X / Cs), Iy = FMath::FloorToInt(L.Y / Cs);
				double Best = 1e18; int32 Bx = 0, By = 0; FVector2d Site(0, 0);
				for (int32 Dx = -1; Dx <= 1; ++Dx) for (int32 Dy = -1; Dy <= 1; ++Dy)
				{
					const int32 Cx = Ix + Dx, Cy = Iy + Dy;
					const FVector2d S((Cx + 0.15 + 0.7 * C.Noise.Hash01(Cx, Cy, 101)) * Cs, (Cy + 0.15 + 0.7 * C.Noise.Hash01(Cx, Cy, 102)) * Cs);
					const double D2 = FVector2d::DistSquared(S, FVector2d(L.X, L.Y));
					if (D2 < Best) { Best = D2; Bx = Cx; By = Cy; Site = S; }
				}
				const double O = C.Noise.Hash01(Bx, By, 103) * 2.0 - 1.0;
				const double Gx = C.Noise.Hash01(Bx, By, 104) * 2.0 - 1.0, Gy = C.Noise.Hash01(Bx, By, 105) * 2.0 - 1.0;
				CellOff = O;
				CellFacet = K.CellAmp * (O + 0.8 * (Gx * (L.X - Site.X) + Gy * (L.Y - Site.Y)) / Cs);
			}
			const double Rt = K.Radius * FMath::Max(0.35, 1.0 + K.Irregular * C.Noise.Ang(Th, 1.4, K.Salt) + 0.18 * CellOff * (K.CellCm > 0 ? 1.0 : 0.0));
			const double U = Rho / Rt;
			FVector3d NewPos = Pos;
			bool bMove = false;
			double Carved = 0;
			if (K.DepthFn)
			{
				const double Dd0 = K.DepthFn(L.X, L.Y);
				if (Dd0 > 0)
				{
					const double Dd = Dd0 * FMath::Max(0.25, 1.0 + CellFacet);
					if (H < Dd) { Carved = Dd - H; NewPos -= OutN * Carved; bMove = true; }
				}
			}
			else if (U < 1.0 && K.Depth > 0)
			{
				const double Prof = FMath::Pow(FMath::Max(0.0, 1.0 - FMath::Pow(U, K.Power)), 0.8);
				const double Nz = C.Noise.Fbm3(L / FMath::Max(K.Radius * 0.35, 0.05) + FVector3d(K.Salt, 0, 0), 2);
				double Dd = K.Depth * Prof * FMath::Max(0.2, 1.0 + 0.45 * K.Irregular * Nz);
				if (K.CellCm > 0) Dd *= FMath::Max(0.15, 1.0 + CellFacet * FMath::Min(1.0, 2.0 * Prof));
				if (H < Dd) { Carved = Dd - H; NewPos -= OutN * Carved; bMove = true; }
			}
			if (K.LiftAmp > 0 && H < 0.3 && U > 0.6 && U < (K.bGrainLift ? 1.9 : 1.6))
			{
				double Lift;
				if (K.bGrainLift)
				{
					// torn fibres: slivers parallel to the grain (major axis), longest at the two grain-wise ends
					const double Bump = FMath::Sin(FMath::Clamp((U - 0.6) / 1.3, 0.0, 1.0) * UE_DOUBLE_PI);
					const double AlongMajor = FMath::Pow(FMath::Abs(FMath::Cos(Th)), 0.6);
					const double W = FMath::Max(0.12, 0.09 * K.Radius);
					double Sp = 0.5 + 0.5 * C.Noise.Value3(FVector3d(L.Y / W, L.X / (7.0 * W), K.Salt + 7.0));
					Sp = FMath::Pow(FMath::Clamp(Sp, 0.0, 1.0), 3.0);
					Lift = K.LiftAmp * Bump * (0.15 + 0.85 * AlongMajor) * (0.1 + 2.0 * Sp);
				}
				else
				{
					// splinters / lip: lifted outward, strongest along the major axis, spiky in angle
					const double Bump = FMath::Sin(FMath::Clamp((U - 0.6) / 1.0, 0.0, 1.0) * UE_DOUBLE_PI);
					const double AlongMajor = FMath::Abs(FMath::Cos(Th));
					double Sp = 0.5 + 0.5 * C.Noise.Ang(Th, 4.0, K.Salt + 7.0);
					Sp = FMath::Pow(FMath::Clamp(Sp, 0.0, 1.0), 2.5);
					Lift = K.LiftAmp * Bump * (0.25 + 0.75 * AlongMajor) * (0.3 + 1.4 * Sp);
				}
				NewPos += OutN * Lift;
				bMove = true;
			}
			if (bMove) { C.Mesh.SetVertex(V, NewPos); Moved.Add(V, Carved); }
		}
		if (Moved.Num() == 0) return;
		C.bChanged = true;
		// floor = triangles whose vertices were carved by this hit (>= 2 corners clearly moved): exposed material.
		// Triangles already skinned by an earlier hit stay interior.
		const double MinCarve = FMath::Max(0.004, 0.12 * K.Depth);
		TArray<int32> Rest;
		for (int32 T : Tris)
		{
			if (!C.Mesh.IsTriangle(T)) continue;
			const FIndex3i V = C.Mesh.GetTriangle(T);
			int32 Cnt = 0;
			for (int32 Q = 0; Q < 3; ++Q) { const double* Cv = Moved.Find(V[Q]); if (Cv && *Cv > MinCarve) ++Cnt; }
			if (Cnt >= 2 && TriMaterial(C.Mesh, T) != C.Interior) K.Floor.Add(T);
			else if (Moved.Contains(V.A) || Moved.Contains(V.B) || Moved.Contains(V.C)) Rest.Add(T);   // only these changed shape
		}
		if (K.bSkin && K.Floor.Num()) Reskin(C.Mesh, K.Floor, C.Interior, F, 50.0, K.bFlatSkin);
		if (!K.bSkin) Rest.Append(K.Floor);
		RecomputeNormals(C.Mesh, Rest);
		K.VolumeCm3 = 0.5 * UE_DOUBLE_PI * K.Radius * K.Radius * FMath::Max(1.0, K.Aniso) * K.Depth;
		// edge proximity: strongly different normals inside the crater footprint
		for (int32 T : Tris)
		{
			double A;
			const FVector3d Nt = TriNormalArea(C.Mesh, T, A);
			if (A > 0 && Nt.Dot(OutN) < 0.3 && F.ToLocal(C.Mesh.GetTriCentroid(T)).Size2D() < K.Radius) { K.bEdge = true; break; }
		}
	}

	double FlatPatchRadius(FCtx& C, double Rd, double Rmin)
	{
		for (int32 It = 0; It < 5 && Rd > Rmin; ++It)
		{
			TArray<int32> T;
			TrianglesInCapsule(C.Mesh, FCapsule{ C.P, C.P, Rd }, T, C.Sc());
			double All = 0, Off = 0;
			for (int32 Tid : T)
			{
				double A;
				const double Dt = TriNormalArea(C.Mesh, Tid, A).Dot(C.N);
				if (Dt < -0.7) continue;   // the sheet's other skin
				All += A;
				if (Dt < 0.75) Off += A;
			}
			if (All <= 0 || Off < 0.2 * All) break;
			Rd *= 0.65;
		}
		return FMath::Max(Rd, Rmin);
	}

	// ───────────────────────────── tunnel between entry and exit ─────────────────────────────
	bool Tunnel(FCtx& C, const FVector3d& EntryP, const FVector3d& ExitP, double RIn, double ROut, int32 MatID)
	{
		const FVector3d Ax = ExitP - EntryP;
		const double Len = Ax.Length();
		if (Len < 0.02 || RIn < 0.03) return false;
		const FVector3d D = Ax / Len;
		for (int32 End = 0; End < 2; ++End)
		{
			const FVector3d Ctr = End == 0 ? EntryP : ExitP;
			const double R = End == 0 ? RIn : ROut;
			FRefine Rf;
			Rf.Region = FCapsule{ Ctr - D * (R + 0.6), Ctr + D * (R + 0.6), R * 1.8 + 0.2 };
			Rf.AxisP = EntryP; Rf.AxisD = D;
			Rf.H0 = FMath::Max(R / 2.0, 0.08); Rf.Growth = 0.6; Rf.HMax = FMath::Max(R * 1.5, Rf.H0);
			Rf.MaxSplits = 300;
			Rf.Scope = C.Sc();
		Refine(C.Mesh, Rf);
		}
		TArray<int32> Cand;
		TrianglesInCapsule(C.Mesh, FCapsule{ EntryP - D * (RIn + 1.0), ExitP + D * (ROut + 1.0), FMath::Max(RIn, ROut) * 1.6 + 0.1 }, Cand, C.Sc());
		TArray<int32> Del;
		FFrame F;
		F.Init(EntryP, D, C.N);
		for (int32 T : Cand)
		{
			const FVector3d L = F.ToLocal(C.Mesh.GetTriCentroid(T));
			const bool bEntry = L.Z < Len * 0.5;
			const double R = (bEntry ? RIn : ROut) * (1.0 + 0.18 * C.Noise.Ang(FMath::Atan2(L.Y, L.X), 1.7, bEntry ? 3.0 : 5.0));
			if (L.Size2D() < R && L.Z > -RIn - 1.0 && L.Z < Len + ROut + 1.0 && TriRadius(C.Mesh, T) < 3.0 * R + 0.3) Del.Add(T);
		}
		if (Del.Num() == 0) return false;
		TArray<int32> Around;
		TriVerts(C.Mesh, Del, Around);
		RemoveTris(C.Mesh, Del);
		C.bChanged = true;
		TArray<TArray<int32>> Loops;
		bool bClean = false;
		BoundaryLoopsNear(C.Mesh, Around, Loops, bClean);
		TArray<int32>* LIn = nullptr;
		TArray<int32>* LOut = nullptr;
		int32 NIn = 0, NOut = 0;
		for (TArray<int32>& L : Loops)
		{
			FVector3d Ctr = FVector3d::Zero();
			for (int32 V : L) Ctr += C.Mesh.GetVertex(V);
			Ctr /= FMath::Max(1, L.Num());
			const double Z = (Ctr - EntryP).Dot(D);
			if (Z < Len * 0.5) { LIn = &L; ++NIn; } else { LOut = &L; ++NOut; }
		}
		if (NIn != 1 || NOut != 1 || !LIn || !LOut) return false;
		return ZipLoops(C.Mesh, *LIn, *LOut, EntryP, D, MatID, nullptr, C.Sc());
	}

	/** Exit point of the bullet path through the solid: first exit-facing crossing after the entry. */
	bool FindExit(FCtx& C, double MaxLen, FVector3d& OutQ, FVector3d& OutN)
	{
		TArray<FRayHit> Hits;
		TArray<int32> Sub;
		if (C.bScoped) Sub = C.Scope.Array();
		RayAll(C.Mesh, C.P + C.D * 0.02, C.D, MaxLen, Hits, C.bScoped ? &Sub : nullptr);
		for (const FRayHit& H : Hits)
		{
			if (H.Facing > 0.05 && H.T > 0.03)
			{
				OutQ = C.P + C.D * (0.02 + H.T);
				OutN = H.N;
				return true;
			}
		}
		return false;
	}

	// ───────────────────────────── thin shells: sheet metal, plastic, rubber, fabric ─────────────────────────────

	void ShellHit(FCtx& C, EShell Kind)
	{
		const bool bPerf = C.Pen.bPerforates;
		const double Tm = FMath::Max(C.T, 0.02) * 0.01;
		double Rh = C.Pen.EntryRadiusCm > 0 ? C.Pen.EntryRadiusCm : 0.55 * C.Cal;
		if (Kind == EShell::Rubber) Rh = FMath::Min(Rh, 0.4 * C.Cal);
		Rh = FMath::Max(Rh, 0.15);
		const double W = FMath::Max(0.0, double(C.Pen.DepositedJ));
		// membrane plastic work of a conical dish: W_frac = pi/2 * sigma_y * t * depth^2
		double Dish = FMath::Sqrt(2.0 * C.Prm.DishEnergyFrac * W / (UE_DOUBLE_PI * FMath::Max(C.Prm.YieldMPa, 0.1) * 1e6 * Tm)) * 100.0;
		Dish = C.Hit.bSkipDish ? 0.0 : FMath::Min(Dish, C.Prm.DishMaxCm);   // PLASTIC's lattice made the dent
		const double Rd = FlatPatchRadius(C, FMath::Clamp(4.5 * Dish + 3.0 * Rh, 2.0, 30.0), FMath::Max(2.0, 2.5 * Rh));
		Dish = FMath::Min(Dish, 0.3 * Rd);   // a small patch (pole, drum rim) carries a proportionally small dent
		const double Slab0 = FMath::Max(2.0 * C.T, 0.8);
		auto InSlab = [&](const FVector3d& V)
		{
			const FVector3d L = V - C.P;
			const double Z = L.Dot(C.N);
			const double Rho = (L - C.N * Z).Length();
			return FMath::Abs(Z) < Slab0 + 0.3 * Rho + Dish;
		};
		// petals: material from inside the hole folds toward the exit
		const int32 NPet = 4 + C.Rng.RandRange(0, 2);
		const double Th0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		const double PetalLen = FMath::Max(0.0, C.Prm.PetalLen) * Rh;
		const double Ragged = FMath::Clamp(C.Prm.Ragged, 0.0, 0.8);

		FCapsule Cap{ C.P - C.D * (2.0 * C.T + 1.0), C.P + C.D * (2.0 * C.T + Dish + PetalLen + 1.0), Rd };
		TArray<int32> Tris;
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
		WeldBoundaryLocal(C.Mesh, Tris, 0.01);
		FRefine Rf;
		Rf.Region = Cap;
		Rf.AxisP = C.P; Rf.AxisD = C.D;
		Rf.H0 = FMath::Max(Rh / 1.4, 0.12) * C.Coarsen;
		Rf.FlatRadius = Rh * 0.6;
		Rf.Growth = 0.45;
		Rf.HMax = FMath::Max(Rd / 2.5, Rf.H0);
		Rf.MaxSplits = 900;
		Rf.VertexFilter = InSlab;
		Rf.Scope = C.Sc();
		C.Mark(TEXT("s.weld"));
		Refine(C.Mesh, Rf);
		C.Mark(TEXT("s.refine"));
		TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());

		FFrame Fd;   // around the bullet axis
		Fd.Init(C.P, C.D, C.N.Cross(C.D).SquaredLength() > 1e-6 ? -C.N : FVector3d::UnitX());
		auto RagR = [&](double Th) { return Rh * FMath::Max(0.4, 1.0 + Ragged * C.Noise.Ang(Th, 2.2, 1.0)); };

		if (bPerf)
		{
			TArray<int32> Del;
			for (int32 T : Tris)
			{
				const FVector3d Cn = C.Mesh.GetTriCentroid(T);
				if (!InSlab(Cn)) continue;
				const FVector3d L = Fd.ToLocal(Cn);
				if (L.Z < -(2.0 * C.T + 0.6) || L.Z > 2.0 * C.T + 0.6) continue;
				if (L.Size2D() < RagR(FMath::Atan2(L.Y, L.X)) && TriRadius(C.Mesh, T) < 2.5 * Rh + 0.3) Del.Add(T);
			}
			// plastic: radial cracks (narrow slits a triangle wide)
			if (C.Prm.Cracks > 0 && C.ElapsedMs() < 15.0)
			{
				const int32 NCr = FMath::Max(1, C.Prm.Cracks + C.Rng.RandRange(-1, 1));
				for (int32 K = 0; K < NCr; ++K)
				{
					const double Tc = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
					const double Lc = Rh * C.Prm.CrackLen * C.Rng.FRandRange(0.6f, 1.4f) * FMath::Clamp(W / 400.0, 0.6, 2.0);
					for (int32 T : Tris)
					{
						const FVector3d Cn = C.Mesh.GetTriCentroid(T);
						if (!InSlab(Cn)) continue;
						const FVector3d L = Fd.ToLocal(Cn);
						const double Rho = L.Size2D();
						if (Rho > Lc || Rho < Rh * 0.8) continue;
						double Dth = FMath::Atan2(L.Y, L.X) - Tc - 0.25 * C.Noise.Value3(FVector3d(Rho / Rh, K, 0.3));
						while (Dth > UE_DOUBLE_PI) Dth -= 2 * UE_DOUBLE_PI;
						while (Dth < -UE_DOUBLE_PI) Dth += 2 * UE_DOUBLE_PI;
						const double Hl = Rf.H0 + Rf.Growth * Rho;
						if (FMath::Abs(Dth) * Rho < 0.45 * Hl) Del.AddUnique(T);
					}
				}
			}
			TArray<int32> Around;
			TriVerts(C.Mesh, Del, Around);
			RemoveTris(C.Mesh, Del);
			// round the new rim onto the ragged outline (skip moves that would fold a triangle)
			for (int32 V : Around)
			{
				if (!C.Mesh.IsVertex(V) || !C.Mesh.IsBoundaryVertex(V)) continue;
				const FVector3d Pos = C.Mesh.GetVertex(V);
				const FVector3d L = Fd.ToLocal(Pos);
				const double Rho = L.Size2D();
				const double Th = FMath::Atan2(L.Y, L.X);
				const double Rt = RagR(Th);
				if (Rho >= Rt || Rho < 1e-6 || Rho < Rt * 0.3) continue;
				const FVector3d NewPos = Fd.FromLocal(FVector3d(L.X * Rt / Rho, L.Y * Rt / Rho, L.Z));
				TArray<TPair<int32, FVector3d>> Before;
				C.Mesh.EnumerateVertexTriangles(V, [&](int32 T) { double A; Before.Add({ T, TriNormalArea(C.Mesh, T, A) }); });
				C.Mesh.SetVertex(V, NewPos);
				bool bBad = false;
				for (const auto& B : Before) { double A; if (TriNormalArea(C.Mesh, B.Key, A).Dot(B.Value) < 0.2 || A < 1e-8) bBad = true; }
				if (bBad) C.Mesh.SetVertex(V, Pos);
			}
			TrianglesInCapsule(C.Mesh, Cap, Tris, C.Sc());
			C.bChanged = true;
		}

		// dish + petal fold + dimple
		TArray<int32> Verts;
		TriVerts(C.Mesh, Tris, Verts);
		const double DimpleR = 2.2 * Rh;
		const double Dimple = bPerf ? 0.0 : FMath::Min(Dish * 0.5 + C.Pen.DepthCm, 1.2 * Rh);
		for (int32 V : Verts)
		{
			const FVector3d Pos = C.Mesh.GetVertex(V);
			if (!InSlab(Pos)) continue;
			const FVector3d Ln = Pos - C.P;
			const double Rn = (Ln - C.N * Ln.Dot(C.N)).Length();
			FVector3d Disp = FVector3d::Zero();
			if (Rn < Rd && Dish > 0)
			{
				const double U = Rn / Rd;
				Disp -= C.N * (Dish * (1 - U) * (1 - U) * (1 + 2 * U));
			}
			if (Dimple > 0 && Rn < DimpleR)
			{
				const double U = Rn / DimpleR;
				Disp -= C.N * (Dimple * FMath::Square(1.0 - U * U));
			}
			if (bPerf && PetalLen > 0)
			{
				const FVector3d L = Fd.ToLocal(Pos);
				const double Rho = L.Size2D(), Th = FMath::Atan2(L.Y, L.X);
				const double Rt = RagR(Th);
				const double Fall = Rho <= Rt * 1.05 ? 1.0 : FMath::Square(FMath::Clamp(1.0 - (Rho - Rt) / (1.6 * Rh), 0.0, 1.0));
				if (Fall > 0)
				{
					const double Spike = FMath::Pow(0.5 + 0.5 * FMath::Cos(NPet * (Th - Th0)), 3.0);
					const double Pet = PetalLen * (0.3 + 0.7 * Spike + 0.2 * C.Noise.Ang(Th, 3.0, 9.0));
					// fold toward the exit and flare slightly outward
					const FVector3d Radial = (Fd.T1 * L.X + Fd.T2 * L.Y).GetSafeNormal();
					Disp += C.D * (Pet * Fall) + Radial * (0.25 * Pet * Fall * Fall);
				}
			}
			if (!Disp.IsZero()) C.Mesh.SetVertex(V, Pos + Disp);
		}
		RecomputeNormals(C.Mesh, Tris);
		// paint / coating knocked off around the hole and the torn petal edges: bare metal (stress-whitened plastic)
		if (bPerf && (Kind == EShell::Metal || Kind == EShell::Plastic))
		{
			TArray<int32> Ring;
			for (int32 T : Tris)
			{
				if (!C.Mesh.IsTriangle(T) || TriMaterial(C.Mesh, T) == C.Interior) continue;
				const FVector3d Cn = C.Mesh.GetTriCentroid(T);
				if (!InSlab(Cn)) continue;
				const FVector3d L = Fd.ToLocal(Cn);
				const double Th = FMath::Atan2(L.Y, L.X);
				const double Band = (Kind == EShell::Metal ? 0.3 : 0.2) * Rh * (1.0 + 0.6 * C.Noise.Ang(Th, 3.0, 4.0));
				if (L.Size2D() < RagR(Th) + FMath::Max(Band, 0.05)) Ring.Add(T);
			}
			if (Ring.Num()) Reskin(C.Mesh, Ring, C.Interior, Fd, 50.0, false);
		}
		C.bChanged = true;
		RecordHit(C, float(W), float(Rh));
	}

	// ───────────────────────────── parts, shattering ─────────────────────────────
	void PartBoundsInfo(const FDynamicMesh3& M, const TArray<int32>& Tris, FAxisAlignedBox3d& Bx)
	{
		Bx = FAxisAlignedBox3d::Empty();
		for (int32 T : Tris) { FVector3d A, B, D; M.GetTriVertices(T, A, B, D); Bx.Contain(A); Bx.Contain(B); Bx.Contain(D); }
	}

	/** Random BSP fracture of Part into ~Count pieces, finer near Focus. */
	void BspShatter(FCtx& C, FDynamicMesh3&& Part, const FVector3d& Focus, int32 Count, TArray<TUniquePtr<FDynamicMesh3>>& Out, double RoughAmp)
	{
		Out.Reset();
		Out.Add(MakeUnique<FDynamicMesh3>(MoveTemp(Part)));
		for (int32 Guard = 0; Guard < Count * 3 && Out.Num() < Count; ++Guard)
		{
			if (C.ElapsedMs() > 24.0) break;
			// largest piece, weighted toward the impact
			int32 Best = -1; double BestS = -1;
			for (int32 I = 0; I < Out.Num(); ++I)
			{
				const FAxisAlignedBox3d B = Bounds(*Out[I]);
				const double S = B.DiagonalLength() * (1.0 + 1.5 * FMath::Exp(-FVector3d::Distance(B.Center(), Focus) / FMath::Max(1.0, B.DiagonalLength())));
				if (S > BestS) { BestS = S; Best = I; }
			}
			if (Best < 0) break;
			const FAxisAlignedBox3d B = Bounds(*Out[Best]);
			const double Sz = B.DiagonalLength();
			if (Sz < 1.0) break;
			FVector3d Ctr;
			Volume(*Out[Best], &Ctr);
			FVector3d O = FMath::Lerp(Ctr, Focus, 0.35) + FVector3d(C.Rng.GetUnitVector()) * (0.12 * Sz);
			// granular materials: cut across the piece's longest axis near its middle -> blocky chunks instead of the
			// tetrahedral wedges random planes make
			FVector3d LongAx = FVector3d::UnitX();
			if (C.bChunkyShatter)
			{
				const FVector3d Ext = B.Max - B.Min;
				LongAx = Ext.X >= Ext.Y && Ext.X >= Ext.Z ? FVector3d::UnitX() : (Ext.Y >= Ext.Z ? FVector3d::UnitY() : FVector3d::UnitZ());
				O = Ctr + LongAx * (C.Rng.FRandRange(-0.18f, 0.18f) * Ext.Dot(LongAx)) + FVector3d(C.Rng.GetUnitVector()) * (0.05 * Sz);
			}
			bool bSplit = false;
			for (int32 Try = 0; Try < 3 && !bSplit; ++Try)
			{
				const FVector3d Nn = C.bChunkyShatter ? (LongAx + FVector3d(C.Rng.GetUnitVector()) * 0.35).GetSafeNormal() : FVector3d(C.Rng.GetUnitVector()).GetSafeNormal();
				FDynamicMesh3 A = *Out[Best];
				FDynamicMesh3 Bm = *Out[Best];
				TArray<int32> CapA, CapB;
				const bool bA = ClipKeepNegative(A, O, Nn, C.Interior, &CapA);
				const bool bB = ClipKeepNegative(Bm, O, -Nn, C.Interior, &CapB);
				if (!bA || !bB || A.TriangleCount() < 4 || Bm.TriangleCount() < 4) continue;
				if (RoughAmp > 0 && C.ElapsedMs() < 16.0)
				{
					FFrame F; F.Init(O, Nn, FVector3d::UnitX());
					const double Amp = FMath::Min(RoughAmp, 0.08 * Sz);
					RoughenCap(A, CapA, F, C.Noise, Amp, FMath::Max(0.25 * Sz, 0.5), 1.0, 1.0, 60);
					RoughenCap(Bm, CapB, F, C.Noise, Amp, FMath::Max(0.25 * Sz, 0.5), 1.0, 1.0, 60);
				}
				*Out[Best] = MoveTemp(A);
				Out.Add(MakeUnique<FDynamicMesh3>(MoveTemp(Bm)));
				bSplit = true;
			}
		}
	}

	/** Annealed-glass pattern: radial wedges from the impact cut by concentric chords. */
	static void RadialShatter(FCtx& C, const FDynamicMesh3& Pane, const FVector3d& Pc, const FVector3d& Np, TArray<TUniquePtr<FDynamicMesh3>>& Out, TArray<double>& OutRing, double Extent)
	{
		FFrame F;
		F.Init(Pc, Np, FVector3d::UnitZ());
		const int32 K = FMath::Clamp(C.Rng.RandRange(C.Prm.WedgesMin, C.Prm.WedgesMax), 3, 24);
		TArray<double> Ang;
		const double Th0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		for (int32 I = 0; I < K; ++I) Ang.Add(Th0 + 2 * UE_DOUBLE_PI * (I + C.Rng.FRandRange(-0.3f, 0.3f)) / K);
		TArray<double> Rings;
		double R = C.Rng.FRandRange(2.0f, 3.5f) * FMath::Clamp(C.Cal / 0.9, 0.7, 1.6);
		while (R < Extent * 1.2 && Rings.Num() < 6) { Rings.Add(R); R *= C.Rng.FRandRange(1.7f, 2.5f); }
		for (int32 I = 0; I < K; ++I)
		{
			if (C.ElapsedMs() > 26.0) break;
			const FVector3d U0 = F.T1 * FMath::Cos(Ang[I]) + F.T2 * FMath::Sin(Ang[I]);
			const FVector3d U1 = F.T1 * FMath::Cos(Ang[(I + 1) % K] + (I + 1 == K ? 2 * UE_DOUBLE_PI : 0)) + F.T2 * FMath::Sin(Ang[(I + 1) % K] + (I + 1 == K ? 2 * UE_DOUBLE_PI : 0));
			FDynamicMesh3 W = Pane;
			if (!ClipKeepNegative(W, Pc, -(Np.Cross(U0)), C.Interior)) continue;
			if (!ClipKeepNegative(W, Pc, Np.Cross(U1), C.Interior)) continue;
			const FVector3d Bis = (U0 + U1).GetSafeNormal();
			for (int32 J = 0; J < Rings.Num() && W.TriangleCount() > 0; ++J)
			{
				const double Rj = Rings[J] * C.Rng.FRandRange(0.85f, 1.15f);
				FDynamicMesh3 Piece = W;
				const bool bP = ClipKeepNegative(Piece, Pc + Bis * Rj, Bis, C.Interior);
				const bool bW = ClipKeepNegative(W, Pc + Bis * Rj, -Bis, C.Interior);
				if (bP) { Out.Add(MakeUnique<FDynamicMesh3>(MoveTemp(Piece))); OutRing.Add(J); }
				if (!bW) break;
			}
			if (W.TriangleCount() > 0) { Out.Add(MakeUnique<FDynamicMesh3>(MoveTemp(W))); OutRing.Add(Rings.Num()); }
		}
	}

	FVector3d PieceVelocity(FCtx& C, const FDynamicMesh3& M, double Forward, double Radial, double Random, FVector3d* OutCtr)
	{
		FVector3d Ctr;
		Volume(M, &Ctr);
		if (OutCtr) *OutCtr = Ctr;
		FVector3d Rad = Ctr - C.P;
		Rad -= C.D * Rad.Dot(C.D);
		Rad = Rad.GetSafeNormal();
		return C.D * Forward + Rad * Radial + FVector3d(C.Rng.GetUnitVector()) * Random;
	}

	/** Brittle part shatter (glass / ceramic / small concrete blocks / plastic parts). Returns true if handled. */
	bool ShatterPart(FCtx& C, const TArray<int32>& PartTris, bool bGlassPattern, int32 Count, double RoughAmp)
	{
		if (PartTris.Num() == 0 || PartTris.Num() > 20000) return false;
		FDynamicMesh3 Part;
		CopyTris(C.Mesh, PartTris, Part);
		FAxisAlignedBox3d Bx = Bounds(Part);
		const double Extent = Bx.DiagonalLength();
		TArray<TUniquePtr<FDynamicMesh3>> Shards;
		TArray<double> Ring;
		if (bGlassPattern)
		{
			double A;
			FVector3d Np = TriNormalArea(C.Mesh, C.HitTri, A);
			if (Np.SquaredLength() < 0.5) Np = -C.D;
			RadialShatter(C, Part, C.P, Np, Shards, Ring, Extent);
		}
		else
		{
			BspShatter(C, MoveTemp(Part), C.P, Count, Shards, RoughAmp);
		}
		if (Shards.Num() == 0) return false;
		RemoveTris(C.Mesh, PartTris);
		C.bChanged = true;
		const double Rho = C.Prm.DensityKgM3;
		double TotalKg = 0;
		for (const auto& S : Shards) TotalKg += Volume(*S) * 1e-6 * Rho;
		TotalKg = FMath::Max(TotalKg, 0.01);
		// fragment kinetic energy ~10 % of the deposited energy (brittle fracture), thrown away from the impact
		const double Vfrag = FMath::Clamp(FMath::Sqrt(2.0 * C.Prm.FragmentEnergyFrac * FMath::Max(50.0, double(C.Pen.DepositedJ)) / TotalKg), 1.0, 14.0) * 100.0;
		const bool bWeak = C.Pen.DepositedJ < C.Prm.ShardStayWeakJ;
		for (int32 I = 0; I < Shards.Num(); ++I)
		{
			FDynamicMesh3& S = *Shards[I];
			FVector3d Ctr;
			const FVector3d V0 = PieceVelocity(C, S, 0, 0, 0, &Ctr);
			const double Dist = FVector3d::Distance(Ctr, C.P);
			if (bGlassPattern)
			{
				// shards next to the frame stay stuck when the hit was weak
				const FAxisAlignedBox3d Sb = Bounds(S);
				const bool bTouchEdge = (Sb.Min.X <= Bx.Min.X + 0.3) || (Sb.Max.X >= Bx.Max.X - 0.3) || (Sb.Min.Y <= Bx.Min.Y + 0.3) || (Sb.Max.Y >= Bx.Max.Y - 0.3) || (Sb.Min.Z <= Bx.Min.Z + 0.3) || (Sb.Max.Z >= Bx.Max.Z - 0.3);
				if (bWeak && bTouchEdge && Dist > 0.45 * Extent * 0.5 && C.Rng.FRand() < 0.5)
				{
					AppendAll(C.Mesh, S);
					continue;
				}
				if (Ring.IsValidIndex(I) && Ring[I] == 0 && Volume(S) < 0.6) continue;   // crushed zone -> powder (FX)
				const double Fall = FMath::Exp(-Dist / 25.0);
				const FVector3d V = C.D * (Vfrag * (0.25 + 0.9 * Fall)) + (Ctr - C.P).GetSafeNormal() * (Vfrag * 0.35 * Fall) + FVector3d(C.Rng.GetUnitVector()) * 25.0;
				C.AddPiece(MoveTemp(S), V, 0.05);
			}
			else
			{
				const double Fall = FMath::Exp(-Dist / FMath::Max(Extent * 0.4, 5.0));
				const FVector3d Out = (Ctr - C.P).GetSafeNormal();
				const FVector3d V = Out * (Vfrag * (0.4 + 0.8 * Fall)) + C.D * (Vfrag * 0.5 * Fall) + FVector3d(C.Rng.GetUnitVector()) * (0.15 * Vfrag);
				C.AddPiece(MoveTemp(S), V, 0.1);
			}
		}
		return true;
	}

	// ───────────────────────────── chunks (spall / scab ejecta, plugs) ─────────────────────────────
	void EmitChunks(FCtx& C, const FVector3d& Ctr, const FVector3d& OutN, double Radius, int32 Count, double SpeedLo, double SpeedHi, double SizeFrac)
	{
		for (int32 I = 0; I < Count; ++I)
		{
			if (C.ElapsedMs() > 26.0) break;
			FFrame F;
			const double A = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI), R = Radius * FMath::Sqrt(C.Rng.FRand()) * 0.7;
			FVector3d Pos = Ctr;
			{
				FFrame Tmp; Tmp.Init(Ctr, OutN, C.D);
				Pos = Tmp.FromLocal(FVector3d(FMath::Cos(A) * R, FMath::Sin(A) * R, 0.0));
			}
			F.Init(Pos, OutN, FVector3d(C.Rng.GetUnitVector()));
			const double S = Radius * SizeFrac * C.Rng.FRandRange(0.5f, 1.0f);
			const FVector3d Half(S, S * C.Rng.FRandRange(0.5f, 0.9f), S * C.Rng.FRandRange(0.25f, 0.5f));
			FDynamicMesh3 Ch;
			MakeChunk(Ch, C.Mesh, F, Half, C.HitMat, C.Interior, C.Rng);
			const FVector3d Dir = (OutN * 1.0 + FVector3d(C.Rng.GetUnitVector()) * 0.55).GetSafeNormal();
			C.AddPiece(MoveTemp(Ch), Dir * (C.Rng.FRandRange(float(SpeedLo), float(SpeedHi)) * 100.0), 0.3);
		}
	}

	void EmitSplinters(FCtx& C, const FVector3d& Ctr, const FVector3d& OutN, const FVector3d& Grain, double Radius, int32 Count, double SpeedLo, double SpeedHi)
	{
		const FVector3d G = (Grain - OutN * Grain.Dot(OutN)).GetSafeNormal();
		for (int32 I = 0; I < Count; ++I)
		{
			if (C.ElapsedMs() > 24.0) break;
			FFrame Tmp; Tmp.Init(Ctr, OutN, G.SquaredLength() > 0.5 ? G : C.D);
			const double A = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI), R = Radius * FMath::Sqrt(C.Rng.FRand()) * 0.8;
			const FVector3d Pos = Tmp.FromLocal(FVector3d(FMath::Cos(A) * R * 1.6, FMath::Sin(A) * R * 0.6, 0.0));
			// sliver: long along the grain, thin across, very thin through; slightly twisted off the grain
			const FVector3d Tw = (Tmp.T1 + Tmp.T2 * C.Rng.FRandRange(-0.25f, 0.25f) + OutN * C.Rng.FRandRange(-0.2f, 0.35f)).GetSafeNormal();
			FFrame F; F.Init(Pos, OutN, Tw);
			const double Len = FMath::Clamp(Radius * C.Rng.FRandRange(0.6f, 1.6f), 0.6, 15.0);   // half length: up to 30 cm splinters
			const FVector3d Half(Len, FMath::Max(0.06, Len * C.Rng.FRandRange(0.05f, 0.12f)), FMath::Max(0.04, Len * C.Rng.FRandRange(0.025f, 0.06f)));
			FDynamicMesh3 Sp;
			MakeChunk(Sp, C.Mesh, F, Half, C.Interior, C.Interior, C.Rng);
			const FVector3d Dir = (OutN * 0.8 + C.D * 0.6 + FVector3d(C.Rng.GetUnitVector()) * 0.4).GetSafeNormal();
			C.AddPiece(MoveTemp(Sp), Dir * (C.Rng.FRandRange(float(SpeedLo), float(SpeedHi)) * 100.0), 0.005);
		}
	}

	// ───────────────────────────── wood / members ─────────────────────────────
	static FVector3d GrainDir(FCtx& C, const TArray<int32>& Tris)
	{
		double M[3][3] = { {0,0,0},{0,0,0},{0,0,0} };
		for (int32 T : Tris)
		{
			if (!C.Mesh.IsTriangle(T)) continue;
			const FIndex3i E = C.Mesh.GetTriEdges(T);
			for (int32 K = 0; K < 3; ++K)
			{
				FVector3d A, B;
				C.Mesh.GetEdgeV(E[K], A, B);
				FVector3d V = B - A;
				V -= C.N * V.Dot(C.N);
				const double L = V.Length();
				if (L < 1e-6) continue;
				V /= L;
				for (int32 I = 0; I < 3; ++I) for (int32 J = 0; J < 3; ++J) M[I][J] += L * V[I] * V[J];
			}
		}
		// principal direction of the 2x2 tensor in the tangent plane (closed form; a power iteration started on an
		// axis gets stuck when the cross terms cancel, e.g. a box plank whose diagonals slope both ways)
		FFrame F; F.Init(C.P, C.N, C.Hit.UpLocal);
		auto Q = [&](const FVector3d& U, const FVector3d& V)
		{
			double R = 0;
			for (int32 I = 0; I < 3; ++I) for (int32 J = 0; J < 3; ++J) R += U[I] * M[I][J] * V[J];
			return R;
		};
		const double A = Q(F.T1, F.T1), B = Q(F.T1, F.T2), Cc = Q(F.T2, F.T2);
		if (A + Cc < 1e-12) return F.T1;
		const double Phi = 0.5 * FMath::Atan2(2.0 * B, A - Cc);
		return (F.T1 * FMath::Cos(Phi) + F.T2 * FMath::Sin(Phi)).GetSafeNormal();
	}

	/** Cross-section of the member around P across the plane (P, G): width along W = G x N and depth along N. */
	static void CrossSection(FCtx& C, const TArray<int32>& CompTris, const FVector3d& G, double& OutWidth, double& OutDepth)
	{
		const FVector3d Wd = G.Cross(C.N).GetSafeNormal();
		double WMin = 1e18, WMax = -1e18, NMin = 1e18, NMax = -1e18;
		for (int32 T : CompTris)
		{
			if (!C.Mesh.IsTriangle(T)) continue;
			FVector3d V[3];
			C.Mesh.GetTriVertices(T, V[0], V[1], V[2]);
			double S[3];
			for (int32 K = 0; K < 3; ++K) S[K] = (V[K] - C.P).Dot(G);
			for (int32 K = 0; K < 3; ++K)
			{
				const int32 K2 = (K + 1) % 3;
				if ((S[K] < 0) == (S[K2] < 0)) continue;
				const double Tt = S[K] / (S[K] - S[K2]);
				const FVector3d X = V[K] + (V[K2] - V[K]) * Tt - C.P;
				if (X.Length() > 150.0) continue;
				WMin = FMath::Min(WMin, X.Dot(Wd)); WMax = FMath::Max(WMax, X.Dot(Wd));
				NMin = FMath::Min(NMin, X.Dot(C.N)); NMax = FMath::Max(NMax, X.Dot(C.N));
			}
		}
		OutWidth = WMax > WMin ? WMax - WMin : 0.0;
		OutDepth = NMax > NMin ? NMax - NMin : 0.0;
	}

	/** Breaks the member (connected component CompTris) near the plane (P, PlaneN) with the material's fracture surface
	 *  (wood: stepped splinters along the grain, BRMeshOpsBreak.cpp MaterialCut). The half that is supported (lowest
	 *  along Up, else the bigger one) stays in Mesh, the other becomes a piece; loose splinters fly. */
	static bool BreakMember(FCtx& C, const TArray<int32>& CompTris, const FVector3d& PlaneN, const FVector3d& WidthDir, double Size, const FVector3d& Kick)
	{
		if (CompTris.Num() == 0 || CompTris.Num() > 20000) return false;   // big structures do not snap as a whole
		FDynamicMesh3 Sub;
		CopyTris(C.Mesh, CompTris, Sub);
		C.Mark(TEXT("b.copy"));
		// cut a little off the hit point: the refined crater / tunnel vertices sit on the plane through P and make the
		// cut + cap triangulation degenerate and slow
		FBreakCut Cut;
		Cut.O = C.P + PlaneN * (0.37 + 0.21 * C.Rng.FRand());
		Cut.N = PlaneN;
		Cut.U = WidthDir;
		Cut.Style = BreakStyleFor(C.Mat);
		Cut.SizeCm = Size;
		Cut.BudgetMs = FMath::Max(6.0, 24.0 - C.ElapsedMs());
		Cut.Interior = C.Interior;
		Cut.Seed = uint32(C.Rng.GetCurrentSeed()) * 2246822519u + 3u;
		Cut.bSlivers = true;
		FDynamicMesh3 A, B;
		TArray<TUniquePtr<FDynamicMesh3>> Loose;
		TArray<FVector3d> LooseVel;
		if (!MaterialCut(Sub, C.Prm, Cut, A, B, Loose, LooseVel)) return false;
		C.Mark(TEXT("b.cut"));
		if (A.TriangleCount() < 4 || B.TriangleCount() < 4) return false;
		auto MinUp = [&](const FDynamicMesh3& M) { double Mn = 1e18; for (int32 V : M.VertexIndicesItr()) Mn = FMath::Min(Mn, M.GetVertex(V).Dot(C.Up)); return Mn; };
		const double UA = MinUp(A), UB = MinUp(B);
		bool bKeepA;
		if (FMath::Abs(UA - UB) > 1.0) bKeepA = UA < UB;
		else bKeepA = Volume(A) >= Volume(B);
		FDynamicMesh3& Keep = bKeepA ? A : B;
		FDynamicMesh3& Fall = bKeepA ? B : A;
		RemoveTris(C.Mesh, CompTris);
		C.Mark(TEXT("b.remove"));
		AppendAll(C.Mesh, Keep);
		C.Mark(TEXT("b.append"));
		const double Kg = FMath::Max(0.05, Volume(Fall) * 1e-6 * C.Prm.DensityKgM3);
		const double Imp = C.MassKg * FMath::Max(0.0, C.SpeedMs - C.Pen.ExitSpeedMs) * 0.6;   // N s into the piece
		const FVector3d V = C.D * FMath::Min(800.0, Imp / Kg * 100.0) + Kick;
		C.AddPiece(MoveTemp(Fall), V, 1.0);
		for (int32 I = 0; I < Loose.Num(); ++I)
			C.AddPiece(MoveTemp(*Loose[I]), (LooseVel.IsValidIndex(I) ? LooseVel[I] : FVector3d::Zero()) + C.D * 150.0, 0.01);
		C.bChanged = true;
		return true;
	}

	/** Lengthwise split along the grain (wood is weak across the fibres): the strip between the hole and the board's
	 *  edge, from the hole to the nearer end, splits off. CompTris = the member, G = grain, Wd = across the grain in the
	 *  face, Side = which edge (+-1), EndSign = which end (+-1 along G). */
	static bool SplitAlongGrain(FCtx& C, const TArray<int32>& CompTris, const FVector3d& G, const FVector3d& Wd, double Side, double EndSign, double Width)
	{
		if (CompTris.Num() == 0 || CompTris.Num() > 20000) return false;
		FDynamicMesh3 Sub;
		CopyTris(C.Mesh, CompTris, Sub);
		const FVector3d Ge = G * EndSign;
		const FVector3d Wn = Wd * Side;
		// 1) cross break at the hole (stepped splinters), 2) the end part splits along the grain through the hole
		FBreakCut Cut;
		Cut.O = C.P - Ge * 0.29;
		Cut.N = Ge;
		Cut.U = Wd;
		Cut.Style = EBreakStyle::Wood;
		Cut.SizeCm = Width;
		Cut.BudgetMs = FMath::Max(5.0, 20.0 - C.ElapsedMs());
		Cut.Interior = C.Interior;
		Cut.Seed = uint32(C.Rng.GetCurrentSeed()) * 374761393u + 9u;
		Cut.bSlivers = true;   // round 2: the fibrous cross break releases loose splinters
		FDynamicMesh3 Body, EndPart;
		TArray<TUniquePtr<FDynamicMesh3>> Loose;
		TArray<FVector3d> LooseVel;
		if (!MaterialCut(Sub, C.Prm, Cut, Body, EndPart, Loose, LooseVel)) return false;
		if (Body.TriangleCount() < 4 || EndPart.TriangleCount() < 4) return false;
		FDynamicMesh3 Stay = EndPart, Strip = MoveTemp(EndPart);
		TArray<int32> CapS, CapT;
		const FVector3d Os = C.P + Wn * (0.15 + 0.1 * C.Rng.FRand());
		if (!ClipKeepNegative(Stay, Os, Wn, C.Interior, &CapS)) return false;
		if (!ClipKeepNegative(Strip, Os, -Wn, C.Interior, &CapT)) return false;
		if (Strip.TriangleCount() < 4) return false;
		// torn fibres: stretched along the grain
		FFrame F; F.Init(Os, Wn, Ge);
		const double Amp = FMath::Clamp(0.08 * Width, 0.15, 1.5);
		RoughenCap(Stay, CapS, F, C.Noise, Amp, FMath::Max(0.25 * Width, 0.4), 0.8, 0.15, 80);
		RoughenCap(Strip, CapT, F, C.Noise, Amp, FMath::Max(0.25 * Width, 0.4), 0.8, 0.15, 80);
		RemoveTris(C.Mesh, CompTris);
		AppendAll(C.Mesh, Body);
		AppendAll(C.Mesh, Stay);
		const double Kg = FMath::Max(0.02, Volume(Strip) * 1e-6 * C.Prm.DensityKgM3);
		const double Imp = C.MassKg * FMath::Max(0.0, C.SpeedMs - C.Pen.ExitSpeedMs) * 0.3;
		const double StripLen = FMath::Abs((Bounds(Strip).Max - Bounds(Strip).Min).Dot(G));
		C.AddPiece(MoveTemp(Strip), Wn * FMath::Min(500.0, Imp / Kg * 100.0) + C.D * 120.0 + C.Up * 40.0, 0.5);
		// round 2 (QA: the split read as a saw cut): long splinters peel off the torn faces (5-30 cm)
		for (int32 I = 0; I < Loose.Num(); ++I)
			C.AddPiece(MoveTemp(*Loose[I]), (LooseVel.IsValidIndex(I) ? LooseVel[I] : FVector3d::Zero()) + C.D * 150.0, 0.01);
		EmitSplinters(C, Os + Ge * FMath::Min(0.3 * StripLen, 15.0), Wn, Ge, FMath::Clamp(0.15 * StripLen, 2.0, 15.0), C.Rng.RandRange(2, 4), 2.0, 9.0);
		C.bChanged = true;
		return true;
	}

	static void WoodHit(FCtx& C, bool bGreen)
	{
		// grain from the original (unrefined) local edges
		TArray<int32> Near;
		TrianglesInCapsule(C.Mesh, FCapsule{ C.P - C.D * 1.0, C.P + C.D * 1.0, FMath::Min(25.0, C.ScopeR) }, Near, C.Sc());
		const FVector3d G = GrainDir(C, Near);
		// member cross-section measured BEFORE this hit edits the surface (splinters / craters would inflate it)
		double W0 = 0, D0 = 0;
		const FVector3d Wd = G.Cross(C.N).GetSafeNormal();   // across the grain, in the struck face
		double GMin = 0, GMax = 0, WMin = 0, WMax = 0;       // member extent around P along the grain / across it
		bool bWhole = false;
		{
			TArray<int32> Pre;
			FloodPart(C.Mesh, C.HitTri, false, Pre, 60001, C.Sc());
			CrossSection(C, Pre, G, W0, D0);
			bWhole = Pre.Num() > 0 && Pre.Num() <= 60000 && !C.bScoped;
			if (bWhole)
			{
				GMin = WMin = 1e18; GMax = WMax = -1e18;
				TArray<int32> PV;
				TriVerts(C.Mesh, Pre, PV);
				for (int32 V : PV)
				{
					const FVector3d L = C.Mesh.GetVertex(V) - C.P;
					GMin = FMath::Min(GMin, L.Dot(G)); GMax = FMath::Max(GMax, L.Dot(G));
					if (FMath::Abs(L.Dot(G)) < 0.6 * FMath::Max(W0, 1.0)) { WMin = FMath::Min(WMin, L.Dot(Wd)); WMax = FMath::Max(WMax, L.Dot(Wd)); }
				}
				if (WMin > WMax) { WMin = -0.5 * W0; WMax = 0.5 * W0; }
			}
		}
		const double Re = FMath::Max(0.12, C.Pen.EntryRadiusCm > 0 ? double(C.Pen.EntryRadiusCm) : 0.45 * C.Cal);
		const double Rx = FMath::Max(Re * 2.0, double(C.Pen.ExitRadiusCm));

		// entry: small clean hole with crushed fibres around it
		FCrater In;
		In.Radius = Re * 2.0; In.Depth = FMath::Min(0.35, 0.08 * C.T + 0.1); In.Irregular = 0.2; In.Aniso = 1.6; In.MajorDir = G; In.Salt = 1;
		C.Mark(TEXT("w.grain+section"));
		CarveCrater(C, C.P, C.N, In);
		C.Mark(TEXT("w.entry"));

		FVector3d Q, NQ;
		const bool bExit = C.Pen.bPerforates && FindExit(C, C.T * 1.3 + 2.0, Q, NQ);
		C.Mark(TEXT("w.findexit"));
		double Removed = 0;
		if (bExit)
		{
			const double Span = FVector3d::Distance(C.P, Q);
			FCrater Ex;
			Ex.Radius = Rx * 0.7; Ex.Aniso = C.Prm.ExitAniso; Ex.MajorDir = G - NQ * G.Dot(NQ);
			Ex.Depth = FMath::Min(0.3 * Span, Rx * 0.45); Ex.Irregular = C.Prm.CraterIrregular; Ex.Power = 1.6;
			Ex.LiftAmp = FMath::Min(C.Prm.SplinterLift * Rx, 0.25 * Span + 0.3); Ex.Salt = 2;
			Ex.bGrainLift = true;   // torn fibres lift as slivers along the grain
			CarveCrater(C, Q, NQ, Ex);
			// splinters torn out of the exit fly with the bullet
			if (C.Prm.ExitSplinters > 0 && C.ElapsedMs() < 14.0)
			{
				const int32 NSp = FMath::Clamp(int32(C.Prm.ExitSplinters * (1.0 + FMath::Max(0.0, double(C.Pen.DepositedJ)) / 300.0)), 0, 7);
				EmitSplinters(C, Q, NQ, G, Rx, NSp, 3.0, 12.0);
			}
			const FVector3d InFloor = C.P + C.D * FMath::Min(In.Depth, Span * 0.3);
			const FVector3d OutFloor = Q - C.D * FMath::Min(Ex.Depth * 0.7, Span * 0.3);
			C.Mark(TEXT("w.exit"));
			// Closely grouped holes leave narrow strips of unsupported fibres in
			// thin boards. Break out the web on the third distinct impact. Use
			// the original bore for the hit log so the radius cannot snowball.
			double Bore = Re;
			if (!bGreen && Span <= 2.5 && C.Hit.World.DiameterM > 0.f)
			{
				const double Reach = FMath::Clamp(4.0 * C.Cal, 1.5, 5.0);
				const TArray<FHitRec>* Log = GetHitLog(C.Mesh);
				double First = Reach, Second = Reach;
				if (Log)
				{
					for (const FHitRec& H : *Log)
					{
						const FVector3d Delta = FVector3d(H.P) - C.P;
						if (H.Mat != uint8(C.Mat) || FMath::Abs(Delta.Dot(C.N)) > 0.5) continue;
						const double Gap = Delta.Length();
						if (Gap < Re || Gap >= Second) continue;
						Second = FMath::Max(First, Gap);
						First = FMath::Min(First, Gap);
					}
				}
				if (Second < Reach)
				{
					Bore = FMath::Max(Re, FMath::Min(Second + 0.5 * Re, 0.75 * Reach));
				}
			}
			Tunnel(C, InFloor, OutFloor, Bore, FMath::Max(Bore * 1.3, 0.3 * Rx), C.Interior);
			C.Mark(TEXT("w.tunnel"));
			// weakened cross-section (cm2): the bored hole, or the energy-driven splitting / splinter zone (empirical:
			// 9 mm ~6, 5.56 ~8, .50 ~21 cm2 through a 2x4 -> a 2x4 (34 cm2, snaps at 55 %) needs 4 / 3 / 1 hits)
			Removed = C.Prm.RemovedScale * FMath::Max(2.0 * Re * Span, 0.42 * FMath::Pow(FMath::Max(0.0, double(C.Pen.DepositedJ)), 0.52));
		}
		else
		{
			// stopped: a blind bullet hole (dark pit) - never an open hole into a closed solid
			FCrater Pit;
			Pit.Radius = Re; Pit.Depth = FMath::Min(double(C.Pen.DepthCm), FMath::Min(6.0, 0.45 * FMath::Max(C.T, 1.0))); Pit.Irregular = 0.1; Pit.Power = 4.0; Pit.Salt = 3;
			CarveCrater(C, C.P, C.N, Pit);
			Removed = C.Prm.RemovedScale * FMath::Max(2.0 * Re * Pit.Depth, 0.21 * FMath::Pow(FMath::Max(0.0, double(C.Pen.DepositedJ)), 0.52));
		}
		RecordHit(C, float(Removed), float(Rx));

		// accumulated damage across this member's section -> snap
		auto Accum = [&](double Width, double Depth)
		{
			const TArray<FHitRec>* Log = GetHitLog(C.Mesh);
			double Sum = 0;
			const double Band = 0.6 * FMath::Max(Width, Depth);
			if (Log)
			{
				for (const FHitRec& H : *Log)
				{
					if (H.Mat != uint8(C.Mat)) continue;
					const FVector3d Hp(H.P);
					if (FMath::Abs((Hp - C.P).Dot(G)) > Band) continue;
					if (((Hp - C.P) - G * (Hp - C.P).Dot(G)).Length() > Width + Depth) continue;
					Sum += H.Value;
				}
			}
			return Sum;
		};
		if (W0 < 0.5 || D0 < 0.3) return;
		// anisotropy: a hit that does not snap the member may still split it ALONG the grain (weak across the fibres):
		// easier near an end and near an edge, harder for bigger sections
		auto TrySplit = [&]() -> bool
		{
			if (!bExit || !bWhole || C.ElapsedMs() > 16.0) return false;
			const double Len = GMax - GMin;
			if (Len < 3.0 * W0) return false;
			const double EndDist = FMath::Min(GMax, -GMin);
			const double EdgeDist = FMath::Min(WMax, -WMin);
			const double FEnd = FMath::Lerp(C.Prm.SplitEndFactor, 1.0, FMath::Clamp(EndDist / (3.0 * W0), 0.0, 1.0));
			const double FEdge = FMath::Clamp(EdgeDist / (0.5 * FMath::Max(WMax - WMin, 0.5)), 0.3, 1.0);
			const double Thr = C.Prm.SplitJ * FMath::Max(C.Prm.Strength, 0.05) * FMath::Pow(FMath::Max(W0 * D0, 1.0) / 34.0, 0.75) * FEnd * FEdge;
			if (double(C.Pen.DepositedJ) < Thr) return false;
			TArray<int32> Comp;
			const int32 Ts = FindHitTriangle(C.Mesh, C.P, C.D, 5.0);
			if (Ts < 0) return false;
			FloodPart(C.Mesh, Ts, false, Comp, 20001);
			if (Comp.Num() == 0 || Comp.Num() > 20000) return false;
			return SplitAlongGrain(C, Comp, G, Wd, WMax < -WMin ? 1.0 : -1.0, GMax < -GMin ? 1.0 : -1.0, W0);
		};
		if (Accum(W0, D0) < C.Prm.SnapFraction * W0 * D0) { TrySplit(); return; }   // cheap: no flood unless the member may break
		TArray<int32> Comp;
		C.Mark(TEXT("w.accum"));
		FloodPart(C.Mesh, C.HitTri, false, Comp, 60001);
		if (!C.Mesh.IsTriangle(C.HitTri) || Comp.Num() == 0 || Comp.Num() > 60000)
		{
			const int32 T2 = FindHitTriangle(C.Mesh, C.P, C.D, 5.0);
			if (T2 < 0) return;
			FloodPart(C.Mesh, T2, false, Comp, 60001);
			if (Comp.Num() == 0 || Comp.Num() > 60000) return;
		}
		const double Width = W0, Depth = D0;
		const double Section = Width * Depth;
		const double Band = 0.6 * FMath::Max(Width, Depth);
		if (Accum(Width, Depth) < C.Prm.SnapFraction * Section) return;   // green wood (Foliage) defaults tougher
		const FVector3d Kick = C.Up * 60.0;
		if (BreakMember(C, Comp, G, Wd, FMath::Max(Width, Depth), Kick))
		{
			// the hits that caused the break are used up
			if (TArray<FHitRec>* L = GetHitLog(C.Mesh, false))
				L->RemoveAll([&](const FHitRec& H) { return FMath::Abs((FVector3d(H.P) - C.P).Dot(G)) <= Band; });
		}
	}

	// ───────────────────────────── concrete / stone ─────────────────────────────
	/** Radial crack grooves around a heavy impact: thin V-trenches along wiggly radial paths (refined locally). */
	static void ConcreteCracks(FCtx& C, const FVector3d& Center, const FVector3d& OutNIn, double R0, double E)
	{
		const double Thr = FMath::Max(C.Prm.CrackJ * FMath::Max(C.Prm.Strength, 0.05), 1.0);
		const int32 NCr = FMath::Clamp(int32(2.0 + E / Thr) + C.Rng.RandRange(-1, 1), 2, 6);
		const double Len = R0 * C.Prm.ConcreteCrackLen * FMath::Clamp(FMath::Sqrt(E / Thr), 0.7, 2.2);
		const double Wd = FMath::Clamp(0.05 * R0 + 0.08, 0.1, 0.35);
		const double Dp = FMath::Clamp(1.2 * Wd, 0.12, 0.6);
		const FVector3d OutN = AverageNormal(C, Center, OutNIn, R0);
		FFrame F; F.Init(Center, OutN, C.D);
		const int32 M = 3;
		struct FSeg { FVector3d A, B; double TA, TB; };
		TArray<FSeg> Segs;
		for (int32 K = 0; K < NCr; ++K)
		{
			double A = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
			const double Lk = Len * C.Rng.FRandRange(0.6f, 1.2f);
			FVector3d Prev = F.FromLocal(FVector3d(FMath::Cos(A), FMath::Sin(A), 0.0) * (0.85 * R0));
			for (int32 J = 1; J <= M; ++J)
			{
				A += C.Rng.FRandRange(-0.3f, 0.3f);
				const double Rj = 0.85 * R0 + Lk * J / M;
				const FVector3d Nx = F.FromLocal(FVector3d(FMath::Cos(A), FMath::Sin(A), 0.0) * Rj);
				Segs.Add({ Prev, Nx, double(J - 1) / M, double(J) / M });
				Prev = Nx;
			}
		}
		for (const FSeg& Sg : Segs)
		{
			if (C.ElapsedMs() > 12.0) break;   // budget: the grooves that are refined so far still get carved
			FRefine Rf;
			Rf.Region = FCapsule{ Sg.A, Sg.B, 2.0 * Wd + 0.2 };
			Rf.AxisP = Sg.A; Rf.AxisD = (Sg.B - Sg.A).GetSafeNormal();
			Rf.H0 = FMath::Max(1.2 * Wd, 0.2) * C.Coarsen; Rf.Growth = 0.6; Rf.HMax = FMath::Max(4.0 * Wd, Rf.H0); Rf.FlatRadius = Wd;
			Rf.MaxSplits = 36;
			const FVector3d Cn = Center; const FVector3d On = OutN;
			Rf.VertexFilter = [Cn, On](const FVector3d& Pm) { return FMath::Abs((Pm - Cn).Dot(On)) < 1.5; };
			Rf.Scope = C.Sc();
			Refine(C.Mesh, Rf);
		}
		TArray<int32> Tris;
		for (const FSeg& Sg : Segs) { TArray<int32> T; TrianglesInCapsule(C.Mesh, FCapsule{ Sg.A, Sg.B, 2.0 * Wd + 0.2 }, T, C.Sc()); for (int32 X : T) Tris.AddUnique(X); }
		TArray<int32> Verts;
		TriVerts(C.Mesh, Tris, Verts);
		TSet<int32> Moved;
		for (int32 V : Verts)
		{
			const FVector3d P = C.Mesh.GetVertex(V);
			const FVector3d L = F.ToLocal(P);
			if (FMath::Abs(L.Z) > 1.2 || L.Size2D() < 0.8 * R0) continue;
			double Best = 1e18, Tb = 0;
			for (const FSeg& Sg : Segs)
			{
				double T;
				const double D2 = PointSegDistSq(P, Sg.A, Sg.B, &T);
				if (D2 < Best) { Best = D2; Tb = FMath::Lerp(Sg.TA, Sg.TB, T); }
			}
			const double D = FMath::Sqrt(Best);
			if (D >= Wd) continue;
			const double Depth = Dp * FMath::Pow(1.0 - D / Wd, 1.5) * FMath::Sqrt(FMath::Max(0.0, 1.0 - Tb));
			if (Depth < 0.01) continue;
			C.Mesh.SetVertex(V, P - OutN * Depth);
			Moved.Add(V);
		}
		if (Moved.Num() == 0) return;
		TArray<int32> Groove, Rest;
		for (int32 T : Tris)
		{
			if (!C.Mesh.IsTriangle(T)) continue;
			const FIndex3i V = C.Mesh.GetTriangle(T);
			const int32 Cnt = int32(Moved.Contains(V.A)) + int32(Moved.Contains(V.B)) + int32(Moved.Contains(V.C));
			if (Cnt >= 2 && TriMaterial(C.Mesh, T) != C.Interior) Groove.Add(T); else if (Cnt) Rest.Add(T);
		}
		if (Groove.Num()) Reskin(C.Mesh, Groove, C.Interior, F, 50.0, true);
		RecomputeNormals(C.Mesh, Rest);
		C.bChanged = true;
	}

	/** Repeated hits in one spot: a spall slab (frustum bounded by tilted crack planes and a floor) breaks out of the
	 *  face. The slab = the local surface clipped by those planes (a closed chunk); the face gets the matching
	 *  faceted cavity (exact depth field from the same planes + aggregate facets). */
	static bool ConcreteChunkRelease(FCtx& C, double R0, bool bEdge)
	{
		TArray<FHitRec>* Log = GetHitLog(C.Mesh, false);
		if (!Log) return false;
		const double Rr = FMath::Clamp(2.0 * R0 + 4.0, 6.0, 25.0);
		double Sum = 0; int32 Cnt = 0;
		FVector3d Ctr = FVector3d::Zero();
		for (const FHitRec& H : *Log)
		{
			if (H.Mat != uint8(C.Mat) || H.Value <= 0) continue;
			const FVector3d Hp(H.P);
			if (FVector3d::Distance(Hp, C.P) > Rr) continue;
			Sum += H.Value; Ctr += Hp * H.Value; ++Cnt;
		}
		const double Thr = C.Prm.ChunkReleaseJ * FMath::Max(C.Prm.Strength, 0.05) * FMath::Pow(Rr / 10.0, 1.5) * (bEdge ? 0.5 : 1.0);
		if (Cnt < 2 || Sum < Thr || C.ElapsedMs() > 14.0) return false;
		Ctr /= Sum;
		const FVector3d OutN = AverageNormal(C, C.P, C.N, Rr * 0.5);
		const FVector3d Pc = Ctr + OutN * (C.P - Ctr).Dot(OutN);   // on the struck face
		double Dl = FMath::Clamp(0.35 * Rr, 2.0, 10.0) * FMath::Clamp(FMath::Pow(Sum / Thr, 0.3), 0.8, 1.5);
		const float Th = MeasureThicknessCm(C.Mesh, Pc - OutN * 0.05, -OutN, 400.f);
		if (Th > 0.f && Dl > 0.45 * Th) Dl = 0.45 * Th;
		if (Dl < 1.0) return false;
		FFrame F; F.Init(Pc, OutN, C.D);
		const int32 K = 6;
		const double Beta = FMath::DegreesToRadians(C.Rng.FRandRange(35.f, 55.f));
		TArray<FVector2d> Uk; TArray<double> Rk;
		const double A0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		for (int32 I = 0; I < K; ++I)
		{
			const double A = A0 + 2.0 * UE_DOUBLE_PI * (I + C.Rng.FRandRange(-0.25f, 0.25f)) / K;
			Uk.Add(FVector2d(FMath::Cos(A), FMath::Sin(A)));
			Rk.Add(Rr * C.Rng.FRandRange(0.7f, 1.1f));
		}
		// the slab: local surface copy clipped by the floor and the K side planes
		double RkMax = 0; for (double R : Rk) RkMax = FMath::Max(RkMax, R);
		TArray<int32> Wide, Loc;
		TrianglesInCapsule(C.Mesh, FCapsule{ Pc + OutN * 2.0, Pc - OutN * (Dl + 1.0), RkMax * 1.5 + 1.0 }, Wide, C.Sc());
		// only the frustum's footprint is clipped: triangles entirely outside the slab's cylinder are dropped first (the
		// side planes would remove them anyway) - keeps the 7 clips cheap on a crater-refined face
		for (int32 T : Wide)
		{
			FVector3d A, B, D3;
			C.Mesh.GetTriVertices(T, A, B, D3);
			const double Ra = F.ToLocal(A).Size2D(), Rb2 = F.ToLocal(B).Size2D(), Rc = F.ToLocal(D3).Size2D();
			if (FMath::Min3(Ra, Rb2, Rc) < RkMax * 1.45 + 0.2) Loc.Add(T);   // polygon corners reach ~1.4 x the apothem
		}
		if (Loc.Num() == 0 || Loc.Num() > 6000) return false;   // too dense right now: release on a later hit
		WeldBoundaryLocal(C.Mesh, Loc, 0.01);
		FDynamicMesh3 Slab;
		CopyTris(C.Mesh, Loc, Slab);
		if (!ClipKeepNegative(Slab, Pc - OutN * Dl, -OutN, C.Interior)) return false;
		for (int32 I = 0; I < K; ++I)
		{
			const FVector3d U3 = F.T1 * Uk[I].X + F.T2 * Uk[I].Y;
			const FVector3d Nk = (U3 - OutN / FMath::Tan(Beta)).GetSafeNormal();
			if (!ClipKeepNegative(Slab, Pc + U3 * Rk[I], Nk, C.Interior)) return false;
		}
		if (Slab.TriangleCount() < 8) return false;
		for (int32 E : Slab.BoundaryEdgeIndicesItr()) { (void)E; return false; }   // not closed: the copy did not hold the whole slab
		// the face: same planes as an exact depth field, plus aggregate facets
		const double TanB = FMath::Tan(Beta);
		FCrater Cv;
		Cv.Radius = RkMax * 1.05; Cv.Depth = Dl; Cv.Irregular = 0.0; Cv.MajorDir = F.T1; Cv.bFlatSkin = true; Cv.Salt = 17;
		Cv.CellCm = FMath::Max(C.Prm.AggregateCm * 1.3, 0.6); Cv.CellAmp = 0.15;
		Cv.DepthFn = [Uk, Rk, TanB, Dl](double X, double Y)
		{
			double D = Dl;
			for (int32 I = 0; I < Uk.Num(); ++I) D = FMath::Min(D, (Rk[I] - (X * Uk[I].X + Y * Uk[I].Y)) * TanB);
			return D;
		};
		CarveCrater(C, Pc, OutN, Cv);
		const FVector3d V = OutN * C.Rng.FRandRange(150.f, 400.f) + C.D * 80.0 + FVector3d(C.Rng.GetUnitVector()) * 40.0;
		C.AddPiece(MoveTemp(Slab), V, 1.0);
		for (FHitRec& H : *Log) if (H.Mat == uint8(C.Mat) && FVector3d::Distance(FVector3d(H.P), C.P) <= Rr) H.Value = 0.f;   // used up
		return true;
	}

	/** Grit: many tiny aggregate crumbs (below frag.dustCm: the pipeline draws them as crumb / dust FX) thrown out of a
	 *  breaking block - real CMU / concrete sheds grit and sand-size bits along every fracture. */
	static void ConcreteGrit(FCtx& C, double SizeCm, double E)
	{
		const int32 N = FMath::Clamp(int32(8 + SizeCm * 0.4 + E / 800.0), 8, 18);
		const double Hs = FMath::Clamp(0.3 * C.Prm.FragDustCm, 0.15, 0.6);
		for (int32 I = 0; I < N && C.ElapsedMs() < 24.0; ++I)
		{
			FFrame F; F.Init(C.P + FVector3d(C.Rng.GetUnitVector()) * (0.2 * SizeCm), FVector3d(C.Rng.GetUnitVector()), C.D);
			FDynamicMesh3 G;
			MakeChunk(G, C.Mesh.TriangleCount() > 0 ? C.Mesh : (C.Pieces.Num() ? *C.Pieces[0] : C.Mesh), F,
				FVector3d(Hs * C.Rng.FRandRange(0.6f, 1.3f), Hs * C.Rng.FRandRange(0.5f, 1.1f), Hs * C.Rng.FRandRange(0.4f, 0.9f)), C.Interior, C.Interior, C.Rng);
			if (G.TriangleCount() < 4) continue;
			C.AddPiece(MoveTemp(G), (C.N * 0.6 + FVector3d(C.Rng.GetUnitVector())).GetSafeNormal() * C.Rng.FRandRange(100.f, 450.f), 0.002);
		}
	}

	/** Round 2: a free PIECE that takes more energy per kg than frag.breakJPerKg breaks apart as a whole (QA: "a 5.56 into a
	 *  6 cm concrete chunk should break it apart, not chip it"). Brittle -> granular chunks / shards, plastic -> shatter,
	 *  wood -> split along the grain into sticks with peeled splinters. Ductile metals / rubber / pulp: never here. */
	static bool WholePieceBreak(FCtx& C)
	{
		const double Thr = C.Prm.FragBreakJPerKg;
		if (Thr <= 0.0 || C.Mesh.TriangleCount() > 20000) return false;
		const EBRDestMat M = C.Mat;
		const bool bBrittle = M == EBRDestMat::Concrete || M == EBRDestMat::Stone || M == EBRDestMat::Glass || M == EBRDestMat::Ceramic;
		const bool bWood = M == EBRDestMat::Wood || M == EBRDestMat::Foliage;
		if (!bBrittle && !bWood && M != EBRDestMat::Plastic) return false;
		const FAxisAlignedBox3d Bx = Bounds(C.Mesh);
		if (!C.Hit.bWholePiece && !(Bx.DiagonalLength() < 50.0)) return false;
		const double Vol = FMath::Abs(Volume(C.Mesh));
		const double Kg = FMath::Max(0.002, Vol * 1e-6 * C.Prm.DensityKgM3);
		const double E = FMath::Max(0.0, double(C.Pen.DepositedJ));
		const double Es = E / Kg;
		if (Es < Thr) return false;
		const double R = FMath::Log2(Es / Thr);
		TArray<int32> All;
		for (int32 T : C.Mesh.TriangleIndicesItr()) All.Add(T);
		const int32 First = C.Pieces.Num();
		if (bBrittle || M == EBRDestMat::Plastic)
		{
			const bool bGran = M == EBRDestMat::Concrete || M == EBRDestMat::Stone;
			const int32 Count = bGran ? FMath::Clamp(int32(3 + 3 * R), 3, 12) : (M == EBRDestMat::Plastic ? FMath::Clamp(int32(2 + 2 * R), 2, 8) : FMath::Clamp(int32(4 + 3 * R), 4, 14));
			const double Sz = FMath::Pow(FMath::Max(Vol, 1.0), 1.0 / 3.0);
			C.bChunkyShatter = bGran;
			const bool bOk = ShatterPart(C, All, false, Count, bGran ? FMath::Clamp(0.06 * Sz, 0.2, 2.0) : 0.0);
			C.bChunkyShatter = false;
			if (!bOk) return false;
			if (bGran) { GranulatePieces(C, First); ConcreteGrit(C, Sz, E); }
			return true;
		}
		// wood: the piece splits along its grain (planes containing the grain), 2-5 sticks
		const FVector3d G = GrainDir(C, All);
		FVector3d N0 = G.Cross(C.D).GetSafeNormal();
		if (N0.SquaredLength() < 0.5) N0 = G.Cross(C.N).GetSafeNormal();
		if (N0.SquaredLength() < 0.5) return false;
		const int32 Parts = FMath::Clamp(int32(2 + R), 2, 5);
		TArray<FDynamicMesh3> Sticks;
		Sticks.Add(C.Mesh);
		for (int32 K = 1; K < Parts && C.ElapsedMs() < 18.0; ++K)
		{
			// split the biggest stick through its own centre line, rotating the plane about the grain
			int32 Bi = 0; double Bv = -1;
			for (int32 I = 0; I < Sticks.Num(); ++I) { const double V = FMath::Abs(Volume(Sticks[I])); if (V > Bv) { Bv = V; Bi = I; } }
			FVector3d Ctr; Volume(Sticks[Bi], &Ctr);
			const double Ang = (K - 1) * 1.1 + C.Rng.FRandRange(-0.3f, 0.3f);
			const FVector3d Nk = (N0 * FMath::Cos(Ang) + G.Cross(N0) * FMath::Sin(Ang)).GetSafeNormal();
			const FVector3d Ok = K == 1 ? C.P : Ctr;
			FDynamicMesh3 A = Sticks[Bi], B = Sticks[Bi];
			TArray<int32> CapA, CapB;
			if (!ClipKeepNegative(A, Ok, Nk, C.Interior, &CapA) || !ClipKeepNegative(B, Ok, -Nk, C.Interior, &CapB)) continue;
			if (A.TriangleCount() < 4 || B.TriangleCount() < 4) continue;
			// torn fibres: a rough split face stretched along the grain (same field on both halves: they fit)
			FFrame F; F.Init(Ok, Nk, G);
			const double W = FMath::Max(0.5, FMath::Pow(FMath::Max(Bv, 1.0), 1.0 / 3.0));
			RoughenCap(A, CapA, F, C.Noise, FMath::Clamp(0.1 * W, 0.1, 1.2), FMath::Max(0.3 * W, 0.4), 0.8, 0.15, 80);
			RoughenCap(B, CapB, F, C.Noise, FMath::Clamp(0.1 * W, 0.1, 1.2), FMath::Max(0.3 * W, 0.4), 0.8, 0.15, 80);
			Sticks[Bi] = MoveTemp(A);
			Sticks.Add(MoveTemp(B));
		}
		if (Sticks.Num() < 2) return false;
		RemoveTris(C.Mesh, All);   // keeps the attribute layout (splinters below are built like the mesh)
		C.bScoped = false; C.Scope.Reset();
		const double Vs = FMath::Clamp(FMath::Sqrt(2.0 * C.Prm.FragmentEnergyFrac * E / Kg), 1.0, 12.0) * 100.0;
		for (FDynamicMesh3& S : Sticks)
		{
			if (S.HasAttributes() && S.Attributes()->HasAttachedAttribute(FName("BRHitLog"))) S.Attributes()->RemoveAttribute(FName("BRHitLog"));   // a new object
			FVector3d Ctr; Volume(S, &Ctr);
			FVector3d Out = Ctr - C.P; Out -= G * Out.Dot(G);
			const FVector3d V = Out.GetSafeNormal() * Vs + C.D * (0.5 * Vs) + FVector3d(C.Rng.GetUnitVector()) * (0.2 * Vs);
			C.AddPiece(MoveTemp(S), V, 0.02);
		}
		// long splinters peel off the split (5-30 cm on a board)
		const double Len = FMath::Abs((Bx.Max - Bx.Min).Dot(G));
		EmitSplinters(C, C.P, C.N, G, FMath::Clamp(0.2 * Len, 1.0, 15.0), FMath::Clamp(int32(2 + R), 2, 5), 3.0, 10.0);
		C.bChanged = true;
		(void)First;
		return true;
	}

	static void ConcreteHit(FCtx& C, bool bStone)
	{
		const double E = FMath::Max(0.0, double(C.Pen.DepositedJ));
		// small objects (blocks, bricks, small rocks) shatter once their fracture energy is reached
		{
			TArray<int32> Part;
			FloodPart(C.Mesh, C.HitTri, false, Part, 4001);
			if (Part.Num() > 0 && Part.Num() <= 4000 && OpenEdgeFraction(C.Mesh, Part) > 0.0)
			{
				// render-data soups: weld the part, then look again (an open face is not a small block)
				WeldBoundaryLocal(C.Mesh, Part, 0.01);
				const int32 Seed = FindHitTriangle(C.Mesh, C.P, C.D, 2.0);
				Part.Reset();
				if (Seed >= 0) FloodPart(C.Mesh, Seed, false, Part, 4001);
			}
			if (Part.Num() > 0 && Part.Num() <= 4000 && OpenEdgeFraction(C.Mesh, Part) < 0.02)
			{
				FDynamicMesh3 Tmp;
				CopyTris(C.Mesh, Part, Tmp);
				const double Vol = Volume(Tmp);
				if (Vol < C.Prm.ShatterMaxVolCm3)
				{
					double Acc = E;
					if (const TArray<FHitRec>* Log = GetHitLog(C.Mesh))
						for (const FHitRec& H : *Log) if (H.Mat == uint8(C.Mat)) Acc += C.Prm.ShatterAccFrac * H.Value;   // cracks from earlier hits
					const double Thr = C.Prm.ShatterEnergyJ * FMath::Max(C.Prm.Strength, 0.05) * FMath::Pow(Vol / C.Prm.ShatterRefVolCm3, 2.0 / 3.0);
					if (Acc >= Thr)
					{
						// crumble: more, rougher pieces for more energy, plus aggregate crumbs from the impact zone
						const int32 Count = FMath::Clamp(int32(5 + 5 * FMath::Sqrt(Acc / Thr)), 6, 14);
						const double Sz = FMath::Pow(FMath::Max(Vol, 1.0), 1.0 / 3.0);
						const int32 First = C.Pieces.Num();
						C.bChunkyShatter = true;   // round 2: blocky granular chunks, not BSP wedges
						const bool bShattered = ShatterPart(C, Part, false, Count, FMath::Clamp(0.07 * Sz, 0.6, 4.0));
						C.bChunkyShatter = false;
						if (bShattered)
						{
							GranulatePieces(C, First);
							ConcreteGrit(C, Sz, E);
							const int32 NCr = FMath::Clamp(int32(4 + E / 600.0), 4, 10);
							for (int32 I = 0; I < NCr && C.ElapsedMs() < 22.0; ++I)
							{
								FFrame F; F.Init(C.P + FVector3d(C.Rng.GetUnitVector()) * (0.15 * Sz), C.N, FVector3d(C.Rng.GetUnitVector()));
								const double S = FMath::Clamp(C.Prm.AggregateCm * C.Rng.FRandRange(0.6f, 1.6f), 0.4, 4.0);
								FDynamicMesh3 Cr;
								MakeChunk(Cr, C.Mesh, F, FVector3d(S, S * 0.8, S * 0.6), C.Interior, C.Interior, C.Rng);
								C.AddPiece(MoveTemp(Cr), (C.N * 0.5 + FVector3d(C.Rng.GetUnitVector())).GetSafeNormal() * C.Rng.FRandRange(150.f, 500.f), 0.05);
							}
							RecordHit(C, float(E), C.Pen.EntryRadiusCm);
							return;
						}
					}
				}
			}
		}
		const double Tknown = C.Hit.ThicknessCm > 0 ? double(C.Hit.ThicknessCm) : 1e6;
		FCrater In;
		In.Radius = FMath::Max(0.3, double(C.Pen.EntryRadiusCm));
		In.Depth = C.Pen.bPerforates ? FMath::Min(double(C.Pen.DepthCm), 0.3 * Tknown) : FMath::Min(double(C.Pen.DepthCm), 0.45 * Tknown);
		In.Depth = FMath::Max(In.Depth, 0.1);
		In.Irregular = C.Prm.CraterIrregular; In.Power = C.Prm.CraterPower; In.bFlatSkin = true; In.Salt = 11;
		In.CellCm = FMath::Max(C.Prm.AggregateCm * 1.3, 0.5); In.CellAmp = C.Prm.CellAmp;   // aggregate-cell facets
		C.Mark(TEXT("k.small"));
		CarveCrater(C, C.P, C.N, In);
		C.Mark(TEXT("k.entry"));
		// entry ejecta (rifle+)
		const int32 NIn = FMath::Clamp(int32(In.VolumeCm3 * C.Prm.ChunksPerCm3), 0, In.bEdge ? 5 : 3);
		EmitChunks(C, C.P, C.N, In.Radius, NIn, C.Prm.ChunkSpeedLo, C.Prm.ChunkSpeedHi, In.bEdge ? 0.45 : 0.3);
		C.Mark(TEXT("k.chunks"));

		FVector3d Q, NQ;
		const bool bScab = C.Pen.ExitRadiusCm > 0 && FindExit(C, FMath::Min(Tknown * 1.3 + 2.0, 400.0), Q, NQ);
		if (bScab)
		{
			const double Span = FVector3d::Distance(C.P, Q);
			FCrater Ex;
			Ex.Radius = C.Pen.ExitRadiusCm; Ex.Depth = FMath::Min(0.35 * Span, 0.5 * Ex.Radius);
			Ex.Irregular = C.Prm.CraterIrregular * 1.2; Ex.Power = C.Prm.CraterPower * 0.93; Ex.bFlatSkin = true; Ex.Salt = 12;
			Ex.CellCm = FMath::Max(C.Prm.AggregateCm * 1.6, 0.5); Ex.CellAmp = C.Prm.CellAmp * 1.2;
			CarveCrater(C, Q, NQ, Ex);
			const int32 NOut = FMath::Clamp(int32(Ex.VolumeCm3 * C.Prm.ChunksPerCm3 * 1.2), 1, 6);
			EmitChunks(C, Q, NQ, Ex.Radius, NOut, C.Prm.ScabChunkSpeedLo, C.Prm.ScabChunkSpeedHi, 0.35);
			if (C.Pen.bPerforates)
			{
				const FVector3d InFloor = C.P + C.D * FMath::Min(In.Depth * 0.8, Span * 0.3);
				const FVector3d OutFloor = Q - C.D * FMath::Min(Ex.Depth * 0.8, Span * 0.3);
				Tunnel(C, InFloor, OutFloor, FMath::Max(0.6 * C.Cal, 0.35), FMath::Max(0.9 * C.Cal, 0.5), C.Interior);
			}
		}
		RecordHit(C, float(E), float(In.Radius));
		C.Mark(TEXT("k.exit"));
		// heavy hits crack the face radially; repeated hits in one spot break a spall slab out
		if (E >= C.Prm.CrackJ * FMath::Max(C.Prm.Strength, 0.05) && In.Radius > 0.8) ConcreteCracks(C, C.P, C.N, In.Radius, E);
		C.Mark(TEXT("k.cracks"));
		ConcreteChunkRelease(C, In.Radius, In.bEdge);
		C.Mark(TEXT("k.slab"));
	}

	// ───────────────────────────── hardened steel plate ─────────────────────────────
	static void SteelHit(FCtx& C)
	{
		if (!C.Pen.bPerforates)
		{
			FCrater K;
			K.Radius = FMath::Max(0.2, double(C.Pen.EntryRadiusCm));
			K.Depth = FMath::Max(0.01, double(C.Pen.DepthCm));
			K.Irregular = C.Prm.CraterIrregular; K.Power = 2.0; K.Salt = 21;
			K.LiftAmp = FMath::Min(0.25 * K.Depth, 0.1);   // small displaced lip
			// hardened steel work-hardens: a hit into an existing crater deepens it far less than the first one did
			// (QA: 3 x 5.56 into one spot holed 3/8 in AR500; real targets crater but rarely hole)
			int32 Prior = 0;
			if (const TArray<FHitRec>* Log = GetHitLog(C.Mesh))
				for (const FHitRec& H : *Log) if (H.Mat == uint8(C.Mat) && FVector3d::Distance(FVector3d(H.P), C.P) < 1.2 * K.Radius + 0.3) ++Prior;
			K.Depth /= (1.0 + 1.5 * Prior);
			K.LiftAmp /= (1.0 + Prior);
			CarveCrater(C, C.P, C.N, K);
			RecordHit(C, C.Pen.DepositedJ, float(K.Radius));
			return;
		}
		FCrater In;
		In.Radius = 0.65 * C.Cal; In.Depth = FMath::Min(0.15 * C.T, 0.3); In.Irregular = 0.1; In.Salt = 22;
		CarveCrater(C, C.P, C.N, In);
		FVector3d Q, NQ;
		if (FindExit(C, C.T * 1.5 + 1.0, Q, NQ))
		{
			FCrater Ex;   // bulged exit lip around the plug hole
			Ex.Radius = 0.8 * C.Cal; Ex.Depth = 0.0; Ex.LiftAmp = FMath::Min(0.3 * C.T, 0.6); Ex.Irregular = 0.15; Ex.Salt = 23; Ex.bSkin = false;
			CarveCrater(C, Q, NQ, Ex);
			Tunnel(C, C.P + C.D * 0.05, Q - C.D * 0.02, 0.55 * C.Cal, 0.6 * C.Cal, C.Interior);
			// the punched plug
			FFrame F; F.Init(Q, C.D, C.N);
			FDynamicMesh3 Plug;
			MakeChunk(Plug, C.Mesh, F, FVector3d(0.5 * C.Cal, 0.5 * C.Cal, FMath::Max(0.3 * C.T, 0.2)), C.HitMat, C.Interior, C.Rng);
			C.AddPiece(MoveTemp(Plug), C.D * (FMath::Max(50.0, 0.8 * C.Pen.ExitSpeedMs) * 100.0), 0.01);
		}
		RecordHit(C, C.Pen.DepositedJ, float(0.55 * C.Cal));
	}

	// ───────────────────────────── brittle (glass / ceramic) ─────────────────────────────
	static void BrittleHit(FCtx& C, bool bGlass)
	{
		TArray<int32> Part;
		FloodPart(C.Mesh, C.HitTri, true, Part, 20001);
		FAxisAlignedBox3d Bx;
		PartBoundsInfo(C.Mesh, Part, Bx);
		const FVector3d Ext = Bx.Max - Bx.Min;
		const double MaxE = FMath::Max3(Ext.X, Ext.Y, Ext.Z), MinE = FMath::Min3(Ext.X, Ext.Y, Ext.Z);
		const bool bHuge = Part.Num() > 20000 || MaxE > 400.0;
		if (!bHuge)
		{
			if (bGlass && MinE < 0.15 * MaxE)
			{
				if (ShatterPart(C, Part, true, 0, 0.0)) { RecordHit(C, C.Pen.DepositedJ, C.Pen.EntryRadiusCm); return; }
			}
			else if (MaxE < 200.0)
			{
				const int32 Count = FMath::Clamp(int32(5 + C.Pen.DepositedJ / 250.0), 5, 16);
				if (ShatterPart(C, Part, false, Count, bGlass ? 0.0 : 0.15)) { RecordHit(C, C.Pen.DepositedJ, C.Pen.EntryRadiusCm); return; }
			}
		}
		// fallback (huge / failed): local hole with spall cone
		ShellHit(C, EShell::Plastic);
	}

	static void SoftHit(FCtx& C)
	{
		if (C.Hit.ThicknessCm > 3.0)   // sand bag / sack: a puckered crater with a dark hole
		{
			FCrater K;
			K.Radius = FMath::Max(1.2 * C.Cal, 0.8); K.Depth = FMath::Min(2.5, 0.3 * C.Hit.ThicknessCm); K.Irregular = 0.3; K.Power = 1.5; K.Salt = 31;
			CarveCrater(C, C.P, C.N, K);
			FCrater Pit;
			Pit.Radius = 0.5 * C.Cal; Pit.Depth = FMath::Min(double(C.Pen.DepthCm), 6.0); Pit.Power = 4.0; Pit.Irregular = 0.2; Pit.Salt = 32;
			CarveCrater(C, C.P - C.N * K.Depth * 0.8, C.N, Pit);
			RecordHit(C, C.Pen.DepositedJ, float(K.Radius));
			return;
		}
		ShellHit(C, EShell::Fabric);
	}

	static void PlasticHit(FCtx& C)
	{
		// small plastic parts (jugs, chairs, crates) break apart on big hits
		TArray<int32> Part;
		FloodPart(C.Mesh, C.HitTri, false, Part, 4001);
		if (Part.Num() > 0 && Part.Num() <= 4000 && OpenEdgeFraction(C.Mesh, Part) < 0.05)
		{
			FAxisAlignedBox3d Bx;
			PartBoundsInfo(C.Mesh, Part, Bx);
			double Acc = C.Pen.DepositedJ;
			if (const TArray<FHitRec>* Log = GetHitLog(C.Mesh)) for (const FHitRec& H : *Log) if (H.Mat == uint8(C.Mat)) Acc += 0.3 * H.Value;
			const double Thr = C.Prm.PlasticShatterJ * FMath::Max(C.Prm.Strength, 0.05);
			if (Bx.DiagonalLength() < C.Prm.PlasticShatterSizeCm && Acc > Thr)
			{
				if (ShatterPart(C, Part, false, FMath::Clamp(int32(3 + Acc / Thr), 3, 8), 0.0)) { RecordHit(C, C.Pen.DepositedJ, C.Pen.EntryRadiusCm); return; }
			}
		}
		ShellHit(C, EShell::Plastic);
	}
}

	// ───────────────────────────────── public API ─────────────────────────────────
	using namespace UE::Geometry;
	using namespace OpsImpl;

	FResult ApplyDamage(FDynamicMesh3& Mesh, EBRDestMat Mat, const FLocalHit& Hit, int32 InteriorMaterialID)
	{
		return ApplyDamage(Mesh, ResolveParams(Mat, Hit.World.MaterialId), Hit, InteriorMaterialID);
	}

	FResult ApplyDamage(FDynamicMesh3& Mesh, const FMaterialParams& Prm, const FLocalHit& Hit, int32 InteriorMaterialID)
	{
		FResult R;
		const EBRDestMat Mat = Prm.Archetype;
		if (Mesh.TriangleCount() == 0) return R;   // wave 3: Soil digs (BRMeshOpsSoil.cpp), no longer FX-only
		if (Hit.Point.ContainsNaN() || Hit.Dir.ContainsNaN() || Hit.Normal.ContainsNaN()) return R;
		FCtx C(Mesh, Prm, Hit, InteriorMaterialID);
		C.StartS = FPlatformTime::Seconds();
		Local::EnsureAttributes(Mesh);
		C.D = Hit.Dir.GetSafeNormal();
		C.N = Hit.Normal.GetSafeNormal();
		if (C.D.SquaredLength() < 0.5) C.D = C.N.SquaredLength() > 0.5 ? -C.N : FVector3d(1, 0, 0);
		if (C.N.SquaredLength() < 0.5) C.N = -C.D;
		if (C.N.Dot(C.D) > 0) C.N = -C.N;            // shell struck from behind: frame faces the shooter
		C.Up = Hit.UpLocal.GetSafeNormal();
		if (C.Up.SquaredLength() < 0.5) C.Up = FVector3d::UnitZ();
		C.Cal = Hit.World.DiameterM > 1e-4f ? Hit.World.DiameterM * 100.0 : 0.9;
		C.MassKg = Hit.World.MassKg > 1e-5f ? Hit.World.MassKg : 0.008;
		C.SpeedMs = Hit.World.SpeedMs;
		C.T = EffectiveThicknessCm(Prm, Hit.ThicknessCm);
		C.Pen = Hit.Pen;
		if (C.Pen.EntryRadiusCm <= 0.f && C.Pen.DepositedJ <= 0.f && !C.Pen.bPerforates) C.Pen = Penetrate(Prm, Hit.World, Hit.ThicknessCm);
		const uint32 Seed = uint32(Hit.Seed) ^ GetTypeHash(FIntVector(FMath::RoundToInt(Hit.Point.X * 10), FMath::RoundToInt(Hit.Point.Y * 10), FMath::RoundToInt(Hit.Point.Z * 10)));
		C.Rng.Initialize(int32(Seed & 0x7fffffff));
		C.Noise = FNoise(Seed);
		C.P = Hit.Point;
		C.HitTri = FindHitTriangle(Mesh, C.P, C.D, FMath::Max(3.0, 3.0 * C.Cal));
		if (C.HitTri < 0) C.HitTri = FindHitTriangle(Mesh, C.P, C.D, 15.0);
		if (C.HitTri < 0) return R;
		{
			FVector3d A, B, D, Closest;
			Mesh.GetTriVertices(C.HitTri, A, B, D);
			PointTriDistSq(C.P, A, B, D, &Closest);
			C.P = Closest;
		}
		C.HitMat = TriMaterial(Mesh, C.HitTri);
		C.Mark(TEXT("findtri"));
		if (Mesh.TriangleCount() > 3000)
		{
			// every operation of this hit happens inside this capsule: scan the mesh once, then work on the subset
			const double Span = FMath::Min(400.0, (Hit.ThicknessCm > 0 ? double(Hit.ThicknessCm) : C.T) + 5.0);
			// radius that covers every operation of this material (dish, craters incl. irregular / anisotropic outline,
			// splinter lift, chunks); generous margins, but small enough that a big wall is not rescanned per op
			const double Ecm = C.Cal;
			double Need = 10.0;
			switch (Mat)
			{
			case EBRDestMat::SheetMetal: case EBRDestMat::Plastic: case EBRDestMat::Rubber: case EBRDestMat::Soft:
				Need = 33.0; break;
			case EBRDestMat::Concrete: case EBRDestMat::Stone:
				Need = FMath::Max(C.Pen.EntryRadiusCm, C.Pen.ExitRadiusCm) * 1.8 + 4.0; break;
			case EBRDestMat::Wood: case EBRDestMat::Foliage:
				Need = FMath::Max(2.5 * Ecm, double(C.Pen.ExitRadiusCm) * 0.8 * C.Prm.ExitAniso * 1.35 * 1.4) + 6.0; break;
			case EBRDestMat::SteelPlate:
				Need = 4.0 * Ecm + 3.0; break;
			default:
				Need = 50.0; break;
			}
			C.ScopeR = FMath::Clamp(Need, 8.0, 50.0);
			TArray<int32> Near;
			TrianglesInCapsule(Mesh, FCapsule{ C.P - C.D * 5.0, C.P + C.D * Span, C.ScopeR }, Near);
			C.Scope.Append(Near);
			C.bScoped = true;
			// already refined by earlier hits: refine less (the mesh must not balloon under sustained fire)
			const double Density = Near.Num() / FMath::Max(1.0, UE_DOUBLE_PI * C.ScopeR * C.ScopeR);   // tris per cm2 of disc
			C.Coarsen = FMath::Clamp(FMath::Sqrt(Density / 6.0), 1.0, 2.5);
			C.Mark(TEXT("scope"));
		}

		// triangle budget: a mesh that already carries many triangles refines coarser (render / collision rebuild cost)
		C.Coarsen = FMath::Max(C.Coarsen, FMath::Clamp(FMath::Sqrt(double(Mesh.TriangleCount()) / 6000.0), 1.0, 3.0));
		if (Prm.DmgModel == 1) PulpHit(C);   // wave 3: organic / weak pieces (melon rind / flesh, soil clods)
		else if (WholePieceBreak(C)) {}      // round 2: a piece that takes more J/kg than frag.breakJPerKg breaks apart
		else switch (Mat)
		{
		case EBRDestMat::Soil:       SoilHit(C); break;
		case EBRDestMat::SheetMetal: MetalSheetHit(C); break;
		case EBRDestMat::Rubber:     ShellHit(C, EShell::Rubber); break;
		case EBRDestMat::Plastic:    PlasticHit(C); break;
		case EBRDestMat::Soft:       SoftHit(C); break;
		case EBRDestMat::SteelPlate: SteelHit(C); break;
		case EBRDestMat::Wood:       WoodHit(C, false); break;
		case EBRDestMat::Foliage:    WoodHit(C, true); break;
		case EBRDestMat::Concrete:   ConcreteHit(C, false); break;
		case EBRDestMat::Stone:      ConcreteHit(C, true); break;
		case EBRDestMat::Glass:      GlassHit(C); break;
		case EBRDestMat::Ceramic:    BrittleHit(C, false); break;
		default: break;
		}

		C.Mark(TEXT("end"));
		if (C.ElapsedMs() > 8.0)
		{
			FString Prof;
			double Prev = 0;
			for (const auto& M : C.Marks) { Prof += FString::Printf(TEXT(" %s=%.1f"), M.Key, M.Value - Prev); Prev = M.Value; }
			UE_LOG(LogTemp, Log, TEXT("BRMeshOps.Prof %s %.1f ms tris %d scoped %d (%d):%s"), BRMeshOpsMatName(Mat), C.ElapsedMs(), Mesh.TriangleCount(), C.bScoped ? 1 : 0, C.Scope.Num(), *Prof);
		}
		R.bChanged = C.bChanged;
		R.Pieces.SetNum(C.Pieces.Num());
		R.PieceVelocitiesCmS.SetNum(C.Pieces.Num());
		for (int32 I = 0; I < C.Pieces.Num(); ++I)
		{
			R.Pieces[I] = MoveTemp(*C.Pieces[I]);
			R.PieceVelocitiesCmS[I] = C.Vels[I];
		}
		if (C.PieceMats.ContainsByPredicate([](FName N) { return !N.IsNone(); })) R.PieceMaterialIds = C.PieceMats;
		R.bDestroyed = Mesh.TriangleCount() == 0;
		return R;
	}

	float MeasureThicknessCm(const FDynamicMesh3& Mesh, const FVector3d& Point, const FVector3d& Dir, float MaxCm)
	{
		const FVector3d D = Dir.GetSafeNormal();
		if (D.SquaredLength() < 0.5) return 0.f;
		TArray<Local::FRayHit> Hits;
		Local::RayAll(Mesh, Point + D * 0.02, D, MaxCm, Hits);
		for (const Local::FRayHit& H : Hits) if (H.Facing > 0.05 && H.T > 0.02) return float(H.T + 0.02);
		return 0.f;
	}

	int32 GetRecordedHitCount(const FDynamicMesh3& Mesh)
	{
		const TArray<Local::FHitRec>* L = Local::GetHitLog(Mesh);
		return L ? L->Num() : 0;
	}

	bool WriteObj(const FDynamicMesh3& Mesh, const FString& Path)
	{
		FString S;
		S.Reserve(Mesh.TriangleCount() * 80);
		S += TEXT("# BRMeshOps debug export (cm, mesh-local, Y mirrored -> right-handed with outward CCW faces for Blender etc.)\n");
		TMap<int32, int32> VMap;
		int32 Next = 1;
		for (int32 V : Mesh.VertexIndicesItr())
		{
			const FVector3d P = Mesh.GetVertex(V);
			S += FString::Printf(TEXT("v %.4f %.4f %.4f\n"), P.X, -P.Y, P.Z);
			VMap.Add(V, Next++);
		}
		const FDynamicMeshAttributeSet* A = Mesh.Attributes();
		const FDynamicMeshNormalOverlay* NO = A && A->NumNormalLayers() > 0 ? A->PrimaryNormals() : nullptr;
		TMap<int32, TArray<int32>> ByMat;
		for (int32 T : Mesh.TriangleIndicesItr()) ByMat.FindOrAdd(Local::TriMaterial(Mesh, T)).Add(T);
		int32 NIdx = 1;
		for (const auto& KV : ByMat)
		{
			S += FString::Printf(TEXT("g mat%d\nusemtl mat%d\n"), KV.Key, KV.Key);
			for (int32 T : KV.Value)
			{
				const FIndex3i V = Mesh.GetTriangle(T);
				if (NO && NO->IsSetTriangle(T))
				{
					const FIndex3i E = NO->GetTriangle(T);
					for (int32 K = 0; K < 3; ++K) { const FVector3f N = NO->GetElement(E[K]); S += FString::Printf(TEXT("vn %.4f %.4f %.4f\n"), N.X, -N.Y, N.Z); }
					S += FString::Printf(TEXT("f %d//%d %d//%d %d//%d\n"), VMap[V.A], NIdx, VMap[V.B], NIdx + 1, VMap[V.C], NIdx + 2);
					NIdx += 3;
				}
				else S += FString::Printf(TEXT("f %d %d %d\n"), VMap[V.A], VMap[V.B], VMap[V.C]);
			}
		}
		return FFileHelper::SaveStringToFile(S, *Path);
	}
}
