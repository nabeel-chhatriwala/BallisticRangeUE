// WAVE 3 (MATS): the soft / organic "pulp" response, penetration.json "dmg.model": "pulp" (melon rind / flesh pieces,
// soil clods). A PIECE of such a material reacts by the energy the bullet deposits per kg of the piece, in tiers:
//   0  through-and-through: small ragged entry, torn exit blowout, wound channel (flesh interior faces);
//   1  split into 2-3 parts along the wound channel (cracks run from the temporary cavity; soft, rough break faces);
//   2  burst into 4-10 chunks + a spray of pulp particles;
//   3  pulp: mostly particles (tiny pieces below frag.dustCm -> the pipeline turns them into FX) + 1-2 small chunks.
//
// Energy deposit = Boom's hydrodynamic model for the whole fruit (Boom/BRBoomBehaviours.cpp UBRBurstFruitBehaviour::
// OnBulletHit, knobs boom.json fruit.*): the bullet travels nose-first over a "neck" (8 cm pistol / 12 cm rifle / 20 cm
// heavy) with Cd ~0.3, then yaws (Cd 0.45 pistol, 0.9 rifle) or, light fast bullets above 750 m/s, fragments (Cd 2);
// drag in a water-like medium: E_left = E exp(-2 k L), k = rho Cd A / 2m. Tier thresholds in J per kg of the piece are
// the fruit's (split 55 / burst 120 / obliterate 350 J/kg, below 450 m/s no hydrostatic burst), earlier hits carry 60 %
// (the rind is already cracked).
// Physical basis (sources in penetration.json _keys): watermelon flesh is ~91.5 % water (USDA FoodData Central "Watermelon,
// raw", FDC 167765) and very weak: flesh failure stress ~27-37 kPa vs rind ~1.1-1.2 MPa (Sadrnia et al. 2008, J. Food Eng.
// 86(2) 272-280) - the rind is ~30-40x stronger, so rind pieces get ~3x higher J/kg thresholds in penetration.json.
// Dry soil clods are weaker still (aggregate tensile strength 10-300 kPa, Dexter & Kroesbergen 1985, J. Agric. Eng. Res.
// 31:139): they burst / crumble at a few J/kg.
//
// Melon vertex layout (Boom/BRBoomMesh.cpp FBuilder::ToDynamicMesh + M_BRBoom_Melon): UV2 = (radial layer r/R: 1 skin,
// ~0.88-0.97 white rind, < 0.86 red flesh; wetness), colour = (layer, wet, cavity darkening, 1), UV1 = metric flesh UV
// (12 cm tile). Cut faces get the interior material id AND flesh-layer UV2 / colours / UV1, so they read as red wet flesh
// whichever material the interior slot carries.
//
// Pure geometry on FCtx (worker-thread safe).
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Destruction/BRMeshOpsImpl.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "HAL/PlatformTime.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using namespace UE::Geometry;
	using namespace BRMeshOps::Local;

	FBRPenetration PulpPenetrate(const FMaterialParams& M, const FBRDestHit& Hit, double PathCm)
	{
		FBRPenetration P;
		const double Mb = FMath::Max(double(Hit.MassKg), 0.0015);
		const double V = FMath::Max(double(Hit.SpeedMs), 1.0);
		const double E = 0.5 * Mb * V * V;
		const double D = Hit.DiameterM > 1e-4f ? double(Hit.DiameterM) : 0.008;
		const double A = UE_DOUBLE_PI * 0.25 * D * D;
		const double Rho = FMath::Max(100.0, M.DensityKgM3);
		const double Neck = 0.01 * (Mb > 0.02 ? M.PulpNeckHeavyCm : (V > 600.0 ? M.PulpNeckRifleCm : M.PulpNeckPistolCm));
		const double Cd2 = V > 600.0 ? ((V > M.PulpFragmentMs && Mb < 0.006) ? M.PulpCdFragment : M.PulpCdYawRifle) : M.PulpCdYawPistol;
		const double K1 = Rho * M.PulpCdStable * A / (2.0 * Mb), K2 = Rho * Cd2 * A / (2.0 * Mb);
		const double L = FMath::Max(0.0, PathCm) * 0.01;
		const double L1 = FMath::Min(L, Neck), L2 = FMath::Max(0.0, L - Neck);
		const double Keep = FMath::Exp(-2.0 * K1 * L1 - 2.0 * K2 * L2);
		const double Vout = V * FMath::Sqrt(Keep);
		P.bPerforates = Vout > 5.0;
		if (P.bPerforates)
		{
			P.ExitSpeedMs = float(Vout);
			P.DepositedJ = float(E * (1.0 - Keep));
			P.DepthCm = float(PathCm);
		}
		else
		{
			// stops inside: depth where the speed falls to 5 m/s
			const double Kstop = FMath::Square(5.0 / V);
			const double X1 = -FMath::Loge(FMath::Max(Kstop, 1e-12)) / (2.0 * K1);
			const double X = X1 <= Neck ? X1 : Neck + (-FMath::Loge(FMath::Max(Kstop, 1e-12)) - 2.0 * K1 * Neck) / (2.0 * K2);
			P.DepositedJ = float(E);
			P.DepthCm = float(FMath::Min(X * 100.0, PathCm));
		}
		P.EntryRadiusCm = float(FMath::Max(0.15, 0.5 * D * 100.0 * M.PulpWoundCal));
		// exit blowout (boom.json fruit.exitRadiusK: 1.2 + K sqrt(E/40) cm, 1.5..6)
		P.ExitRadiusCm = P.bPerforates ? float(FMath::Clamp(1.2 + M.PulpExitK * FMath::Sqrt(FMath::Max(0.0, double(P.DepositedJ)) / 40.0), 1.5, 6.0)) : 0.f;
		return P;
	}

	/** Melon layout (>= 3 UV layers): cut faces (material Interior) read as fresh wet flesh. */
	static void PulpPaintFlesh(FDynamicMesh3& M, int32 Interior, const FMaterialParams& Prm)
	{
		FDynamicMeshAttributeSet* A = M.Attributes();
		if (!A || A->NumUVLayers() < 3 || Interior == 0) return;   // interior slot 0 = the outer material: cannot tell cut faces apart
		FDynamicMeshUVOverlay* U1 = A->GetUVLayer(1);
		FDynamicMeshUVOverlay* U2 = A->GetUVLayer(2);
		FDynamicMeshColorOverlay* Col = A->HasPrimaryColors() ? A->PrimaryColors() : nullptr;
		const FVector2f Layer(float(Prm.PulpFleshLr), float(Prm.PulpWet));
		for (int32 T : M.TriangleIndicesItr())
		{
			if (TriMaterial(M, T) != Interior) continue;
			if (U2->IsSetTriangle(T))
			{
				const FIndex3i E = U2->GetTriangle(T);
				if (FVector2f::DistSquared(U2->GetElement(E.A), Layer) < 1e-6f && FVector2f::DistSquared(U2->GetElement(E.B), Layer) < 1e-6f) continue;   // already painted
			}
			double Area;
			const FVector3d N = TriNormalArea(M, T, Area);
			const FVector3d Ab(FMath::Abs(N.X), FMath::Abs(N.Y), FMath::Abs(N.Z));
			const FIndex3i V = M.GetTriangle(T);
			FIndex3i E1, E2, Ec;
			for (int32 K = 0; K < 3; ++K)
			{
				const FVector3d P = M.GetVertex(V[K]);
				// Boom FleshUV: planar on the dominant normal axis, 12 cm per tile
				const FVector2d Uv = (Ab.X >= Ab.Y && Ab.X >= Ab.Z) ? FVector2d(P.Y, P.Z) : (Ab.Y >= Ab.Z ? FVector2d(P.X, P.Z) : FVector2d(P.X, P.Y));
				E1[K] = U1->AppendElement(FVector2f(Uv / 12.0));
				E2[K] = U2->AppendElement(Layer);
				if (Col) Ec[K] = Col->AppendElement(FVector4f(Layer.X, Layer.Y, 0.f, 1.f));
			}
			U1->SetTriangle(T, E1);
			U2->SetTriangle(T, E2);
			if (Col) Col->SetTriangle(T, Ec);
		}
	}

	/** Soft rough cut of Src along a plane (both halves capped with the interior material, complementary rough faces).
	 *  Round 2: WarpAmp > 0 makes the crack itself jagged - the cut surface is the height field N.(p - O) = h(t1, t2)
	 *  (fbm, ~WarpAmp, over the plane's tangent coordinates) instead of the plane: both halves are sheared by -N h(t),
	 *  cut + capped + roughened on the plane, and sheared back. The shear along N keeps t, so it is exactly invertible
	 *  (no folds whatever h is), old vertices return to their places, and the two halves still match. On the rind the
	 *  crack runs as a jagged line, the flesh faces are torn, not sawn. */
	static bool PulpCut(const FDynamicMesh3& Src, const FVector3d& O, const FVector3d& N, int32 Interior, double Amp, uint32 Seed, FDynamicMesh3& OutNeg, FDynamicMesh3& OutPos, double WarpAmp = 0.0)
	{
		OutNeg = Src;
		OutPos = Src;
		FFrame Wf;
		Wf.Init(O, N, FMath::Abs(N.X) < 0.9 ? FVector3d::UnitX() : FVector3d::UnitY());
		const FNoise Wn(Seed * 2246822519u + 17u);
		const double WCell = FMath::Max(1.3 * WarpAmp, 1.0);   // short wavelength: a zig-zag crack, not a wave
		auto Hgt = [&](const FVector3d& P)
		{
			const FVector3d D = P - O;
			return WarpAmp * Wn.Fbm3(FVector3d(D.Dot(Wf.T1) / WCell, D.Dot(Wf.T2) / WCell, 0.37), 4);
		};
		auto Shear = [&](FDynamicMesh3& M, double Sgn)
		{
			for (int32 V : M.VertexIndicesItr()) { const FVector3d P = M.GetVertex(V); M.SetVertex(V, P - N * (Sgn * Hgt(P))); }
		};
		if (WarpAmp > 0) { Shear(OutNeg, 1.0); Shear(OutPos, 1.0); }
		TArray<int32> CapA, CapB;
		const bool bA = ClipKeepNegative(OutNeg, O, N, Interior, &CapA);
		const bool bB = ClipKeepNegative(OutPos, O, -N, Interior, &CapB);
		if (!bA || !bB || OutNeg.TriangleCount() < 4 || OutPos.TriangleCount() < 4) return false;
		// a closed piece must come out closed (the cap failed otherwise); an already open piece (Boom shells can have
		// pole slits / unwelded walls) is accepted as is, like BspShatter does
		bool bSrcClosed = true;
		for (int32 E : Src.EdgeIndicesItr()) if (Src.IsBoundaryEdge(E)) { bSrcClosed = false; break; }
		if (bSrcClosed && (OpenEdgesOnPlane(OutNeg, O, N, 2e-3) > 0 || OpenEdgesOnPlane(OutPos, O, N, 2e-3) > 0)) return false;
		if (Amp > 0)
		{
			FFrame F;
			F.Init(O, N, FVector3d::UnitX());
			const FNoise Noise(Seed);
			// soft torn flesh: rounded bumps (low spikiness), cell scale ~ 3-4 x the amplitude
			RoughenCap(OutNeg, CapA, F, Noise, Amp, FMath::Max(3.5 * Amp, 0.5), 0.5, 1.0, 160);
			RoughenCap(OutPos, CapB, F, Noise, Amp, FMath::Max(3.5 * Amp, 0.5), 0.5, 1.0, 160);
		}
		if (WarpAmp > 0)
		{
			// the torn faces (interior material near the plane, still flat-ish here) get their normals back after the shear
			const double Band = 1.6 * Amp + 1e-3;
			auto Unshear = [&](FDynamicMesh3& M)
			{
				TArray<int32> Torn;
				for (int32 T : M.TriangleIndicesItr())
				{
					if (TriMaterial(M, T) != Interior) continue;
					const FIndex3i V = M.GetTriangle(T);
					bool bNear = true;
					for (int32 K = 0; K < 3 && bNear; ++K) bNear = FMath::Abs((M.GetVertex(V[K]) - O).Dot(N)) <= Band;
					if (bNear) Torn.Add(T);
				}
				Shear(M, -1.0);
				TArray<int32> Vs, Ring;
				TriVerts(M, Torn, Vs);
				VertTris(M, Vs, Ring);
				RecomputeNormals(M, Ring);
			};
			Unshear(OutNeg);
			Unshear(OutPos);
		}
		return true;
	}

	static FVector3d PulpPerp(const FVector3d& D, double Angle)
	{
		FFrame F;
		F.Init(FVector3d::Zero(), D, FVector3d::UnitZ());
		return (F.T1 * FMath::Cos(Angle) + F.T2 * FMath::Sin(Angle)).GetSafeNormal();
	}

	struct FPulpInfo
	{
		double MassKg = 0.1, VolCm3 = 100, Edep = 0, Es = 0, PathCm = 0, MinExt = 1, MaxExt = 1;
		FVector3d Ctr = FVector3d::Zero(), ExitQ = FVector3d::Zero(), ExitN = FVector3d::Zero();
		bool bExit = false;
		FAxisAlignedBox3d Box;
	};

	/** Tier 0: through-and-through wound (or a blind wound channel when the bullet stays inside). */
	static void PulpWound(FCtx& C, const FPulpInfo& I)
	{
		const double Rin = FMath::Max(0.2, double(C.Pen.EntryRadiusCm > 0 ? C.Pen.EntryRadiusCm : 0.5 * C.Cal * C.Prm.PulpWoundCal));
		double Rout = C.Pen.ExitRadiusCm > 0 ? double(C.Pen.ExitRadiusCm) : FMath::Clamp(1.2 + C.Prm.PulpExitK * FMath::Sqrt(I.Edep / 40.0), 1.5, 6.0);
		Rout = FMath::Clamp(Rout, Rin * 1.2, FMath::Max(Rin * 1.2, 0.32 * I.MinExt));
		// entry: small ragged tear, slightly wider than the bullet
		FCrater In;
		In.Radius = Rin * 1.6; In.Depth = FMath::Min(0.5 * Rin, 0.15 * I.PathCm + 0.05); In.Irregular = 0.45; In.Power = 1.6; In.Salt = 41;
		CarveCrater(C, C.P, C.N, In);
		if (I.bExit && I.PathCm > 0.3)
		{
			// exit: torn blowout with lifted flaps (rind tears outward)
			FCrater Ex;
			Ex.Radius = Rout; Ex.Depth = FMath::Min(0.45 * Rout, 0.3 * I.PathCm); Ex.Irregular = 0.55; Ex.Power = 1.3;
			Ex.LiftAmp = FMath::Min(0.22 * Rout, 0.2 * I.PathCm + 0.1); Ex.Salt = 43;
			CarveCrater(C, I.ExitQ, I.ExitN, Ex);
			const FVector3d InFloor = C.P + C.D * FMath::Min(In.Depth, I.PathCm * 0.3);
			const FVector3d OutFloor = I.ExitQ - C.D * FMath::Min(Ex.Depth * 0.7, I.PathCm * 0.3);
			Tunnel(C, InFloor, OutFloor, Rin, FMath::Max(Rin * 1.4, 0.45 * Rout), C.Interior);
		}
		else
		{
			// blind wound: a deep narrow pit along the shot
			FCrater Pit;
			Pit.Radius = Rin * 1.2; Pit.Depth = FMath::Min(double(C.Pen.DepthCm), 0.8 * I.MaxExt); Pit.Power = 4.0; Pit.Irregular = 0.3; Pit.Salt = 44;
			CarveCrater(C, C.P - C.N * In.Depth * 0.8, C.N, Pit);
		}
	}

	/** Tier 1: 2-3 parts along the wound channel. false = could not cut (caller falls back to a wound). */
	/** Round 2 (BOOM / LEAD review: a promoted rind piece fell apart as a neat fan of ~12 equal pie wedges around the
	 *  impact - BSP cuts weighted toward one point). Real melon pieces TEAR into a few irregular chunks of different sizes:
	 *  the rind cracks along 1-3 jagged lines, the flesh crumbles. Each cut here goes through a random point of the biggest
	 *  remaining part (+-30 % of its extent off centre: unequal sizes), across its longest axis with a random tilt (no common
	 *  axis: no pie), and both faces get a ragged torn-flesh field (amplitude ~ PulpRough x 2 x the part's thickness).
	 *  Parts[0] = the part that stays the mesh. */
	static void PulpTear(FCtx& C, const FDynamicMesh3& Src, int32 Count, const FVector3d* FirstPoint, TArray<FDynamicMesh3>& Parts, TArray<FVector3d>* CutPts = nullptr)
	{
		// FDynamicMesh3's attribute set points back at its mesh and TArray relocates bitwise: reserve up front so the parts
		// never move while we cut them (callers that move them afterwards must reparent, see TearApart)
		Parts.Reset();
		Parts.Reserve(FMath::Max(Count, 1) + 1);
		Parts.Add(Src);
		TArray<double> Vols;
		Vols.Add(FMath::Abs(Volume(Src)));
		for (int32 K = 1; K < Count && C.ElapsedMs() < 20.0; ++K)
		{
			// which part cracks next: drawn by volume (not always the biggest), so the sizes come out unequal
			double Sum = 0;
			for (double V : Vols) Sum += V;
			double Pick = C.Rng.FRand() * Sum;
			int32 Bi = 0;
			for (int32 I = 0; I < Vols.Num(); ++I) { Pick -= Vols[I]; if (Pick <= 0) { Bi = I; break; } }
			const FAxisAlignedBox3d Bx = Bounds(Parts[Bi]);
			const FVector3d Ext = Bx.Max - Bx.Min;
			const double MinE = FMath::Max(0.3, FMath::Min3(Ext.X, Ext.Y, Ext.Z)), MaxE = Ext.GetMax();
			if (MaxE < 2.0 * C.Prm.FragDustCm) continue;   // a crumb already
			const FVector3d LongAx = Ext.X >= Ext.Y && Ext.X >= Ext.Z ? FVector3d::UnitX() : (Ext.Y >= Ext.Z ? FVector3d::UnitY() : FVector3d::UnitZ());
			const double Amp = FMath::Clamp(C.Prm.PulpRough * 2.0 * MinE, 0.25, 2.0);
			const double Warp = FMath::Clamp(0.15 * MaxE, 0.6, 4.0);
			bool bCut = false;
			for (int32 Try = 0; Try < 3 && !bCut; ++Try)
			{
				FVector3d O = Bx.Center() + FVector3d(C.Rng.FRandRange(-0.35f, 0.35f) * Ext.X, C.Rng.FRandRange(-0.35f, 0.35f) * Ext.Y, C.Rng.FRandRange(-0.35f, 0.35f) * Ext.Z);
				if (K == 1 && FirstPoint) O = FMath::Lerp(O, *FirstPoint, 0.5);   // the first crack starts at the wound
				const FVector3d N = (LongAx * (C.Rng.FRand() < 0.5f ? 1.0 : -1.0) + FVector3d(C.Rng.GetUnitVector()) * 0.75).GetSafeNormal();
				FDynamicMesh3 Neg, Pos;
				// the warp is the first thing to give up when a cut fails (odd shells)
				if (!PulpCut(Parts[Bi], O, N, C.Interior, Amp, uint32(C.Rng.GetCurrentSeed()) * 31u + uint32(K * 7 + Try), Neg, Pos, Try < 2 ? Warp : 0.0)) continue;
				Vols[Bi] = FMath::Abs(Volume(Neg));
				Vols.Add(FMath::Abs(Volume(Pos)));
				Parts[Bi] = MoveTemp(Neg);
				Parts.Add(MoveTemp(Pos));
				if (CutPts) CutPts->Add(O);
				bCut = true;
			}
		}
	}

	/** Round 2: flesh crumbs that fall out of a tear - small real pieces (half-size just above frag.dustCm, so they stay
	 *  physical debris, all faces flesh) at the crack origins. */
	static void PulpCrumbs(FCtx& C, const FDynamicMesh3& Like, const TArray<FVector3d>& At, const FVector3d& Ctr, int32 Count, double VelMs)
	{
		if (Count <= 0 || At.Num() == 0 || Like.TriangleCount() == 0) return;
		const double Hs = FMath::Max(1.5 * C.Prm.FragDustCm, 0.8);   // radius stays above dustCm (else it would become FX)
		for (int32 K = 0; K < Count; ++K)
		{
			const FVector3d Pos = At[K % At.Num()] + FVector3d(C.Rng.GetUnitVector()) * (0.6 * Hs);
			FFrame F;
			F.Init(Pos, FVector3d(C.Rng.GetUnitVector()), C.D);
			FDynamicMesh3 Bit;
			MakeChunk(Bit, Like, F, FVector3d(Hs * C.Rng.FRandRange(1.0f, 1.5f), Hs * C.Rng.FRandRange(0.75f, 1.1f), Hs * C.Rng.FRandRange(0.55f, 0.85f)), C.Interior, C.Interior, C.Rng);
			if (Bit.TriangleCount() < 4) continue;
			const FVector3d Out = (Pos - Ctr).GetSafeNormal();
			const FVector3d V = (Out * VelMs * C.Rng.FRandRange(0.4f, 1.0f) + C.D * VelMs * C.Rng.FRandRange(0.2f, 0.6f) + FVector3d(C.Rng.GetUnitVector()) * VelMs * 0.3) * 100.0;
			C.AddPiece(MoveTemp(Bit), V, 0.02);
		}
	}

	static bool PulpSplit(FCtx& C, const FPulpInfo& I, int32 Parts, double VelMs)
	{
		// round 2: 2-3 unequal, ragged parts (no common axis), plus a few flesh crumbs
		{
			const double MidW = FMath::Clamp(0.5 * (I.bExit ? I.PathCm : FMath::Min(double(C.Pen.DepthCm), I.MaxExt)), 0.2, I.MaxExt);
			const FVector3d Wound = C.P + C.D * MidW;
			TArray<FDynamicMesh3> Torn;
			TArray<FVector3d> CutPts;
			PulpTear(C, C.Mesh, Parts, &Wound, Torn, &CutPts);
			if (Torn.Num() >= 2)
			{
				FVector3d Ctr0; Volume(Torn[0], &Ctr0);
				C.Mesh = MoveTemp(Torn[0]);
				C.bChanged = true;
				C.bScoped = false;   // triangle ids changed
				C.Scope.Reset();
				for (int32 K = 1; K < Torn.Num(); ++K)
				{
					FVector3d Ctr; Volume(Torn[K], &Ctr);
					const FVector3d Sep = (Ctr - Ctr0).GetSafeNormal();
					const FVector3d V = (Sep * VelMs * C.Rng.FRandRange(0.6f, 1.0f) + C.D * VelMs * 0.35 + FVector3d(C.Rng.GetUnitVector()) * VelMs * 0.2) * 100.0;
					C.AddPiece(MoveTemp(Torn[K]), V, 0.05);
				}
				PulpCrumbs(C, C.Mesh, CutPts, I.Ctr, C.Rng.RandRange(1, 3), VelMs);   // C.Mesh = the kept part (attribute layout)
				return true;
			}
		}
		// fallback: the wave-3 split through the wound channel
		const double Mid = FMath::Clamp(0.5 * (I.bExit ? I.PathCm : FMath::Min(double(C.Pen.DepthCm), I.MaxExt)), 0.2, I.MaxExt);
		const FVector3d O = C.P + C.D * Mid;
		const double A0 = C.Rng.FRandRange(0.f, 2.f * UE_DOUBLE_PI);
		const FVector3d N1 = PulpPerp(C.D, A0);
		const double Amp = FMath::Clamp(C.Prm.PulpRough * I.MinExt, 0.1, 2.0);
		FDynamicMesh3 Neg, Pos;
		if (!PulpCut(C.Mesh, O, N1, C.Interior, Amp, uint32(C.Rng.GetCurrentSeed()) * 7u + 3u, Neg, Pos)) return false;
		TArray<TPair<FDynamicMesh3, FVector3d>> Out;   // pieces + their separation direction
		if (Parts >= 3)
		{
			// the bigger half cracks again on a plane through the channel at 60-120 deg to the first
			FDynamicMesh3& Big = FMath::Abs(Volume(Neg)) >= FMath::Abs(Volume(Pos)) ? Neg : Pos;
			const double Sgn = &Big == &Neg ? -1.0 : 1.0;
			const FVector3d N2 = PulpPerp(C.D, A0 + UE_DOUBLE_PI * C.Rng.FRandRange(0.33f, 0.67f));
			FDynamicMesh3 B1, B2;
			if (PulpCut(Big, O, N2, C.Interior, Amp, uint32(C.Rng.GetCurrentSeed()) * 13u + 5u, B1, B2))
			{
				Big = MoveTemp(B1);
				Out.Add(TPair<FDynamicMesh3, FVector3d>(MoveTemp(B2), (N1 * Sgn + N2).GetSafeNormal()));
			}
		}
		// the mesh keeps the -N1 side (SplitAtPlane convention); +N1 and the third part become pieces
		C.Mesh = MoveTemp(Neg);
		C.bChanged = true;
		C.bScoped = false;   // triangle ids changed
		C.Scope.Reset();
		Out.Add(TPair<FDynamicMesh3, FVector3d>(MoveTemp(Pos), N1));
		for (TPair<FDynamicMesh3, FVector3d>& P : Out)
		{
			const FVector3d V = (P.Value * VelMs * 0.8 + C.D * VelMs * 0.35 + FVector3d(C.Rng.GetUnitVector()) * VelMs * 0.15) * 100.0;
			C.AddPiece(MoveTemp(P.Key), V, 0.05);
		}
		return true;
	}

	/** Pulp spray: tiny chunks (half-size ~PulpParticleCm, below frag.dustCm) the pipeline turns into FX. */
	static void PulpParticles(FCtx& C, const FPulpInfo& I, int32 Count, double VelMs)
	{
		if (Count <= 0) return;
		const FDynamicMesh3& Like = C.Mesh.TriangleCount() > 0 ? C.Mesh : (C.Pieces.Num() > 0 ? *C.Pieces[0] : C.Mesh);
		const double Hs = FMath::Max(0.15, C.Prm.PulpParticleCm);
		for (int32 K = 0; K < Count; ++K)
		{
			// spread over the piece volume, biased along the wound channel
			const FVector3d R(C.Rng.FRandRange(-0.5f, 0.5f), C.Rng.FRandRange(-0.5f, 0.5f), C.Rng.FRandRange(-0.5f, 0.5f));
			const FVector3d Ext = I.Box.Max - I.Box.Min;
			const FVector3d Pos = FMath::Lerp(I.Box.Center() + FVector3d(R.X * Ext.X, R.Y * Ext.Y, R.Z * Ext.Z), C.P + C.D * (0.5 * I.PathCm), 0.35);
			FFrame F;
			F.Init(Pos, FVector3d(C.Rng.GetUnitVector()), C.D);
			FDynamicMesh3 Bit;
			MakeChunk(Bit, Like, F, FVector3d(Hs * C.Rng.FRandRange(0.6f, 1.2f), Hs * C.Rng.FRandRange(0.6f, 1.2f), Hs * C.Rng.FRandRange(0.4f, 0.9f)), C.Interior, C.Interior, C.Rng);
			if (Bit.TriangleCount() < 4) continue;
			const FVector3d Out = (Pos - C.P - C.D * (Pos - C.P).Dot(C.D)).GetSafeNormal();
			const FVector3d V = (C.D * VelMs * C.Rng.FRandRange(0.3f, 1.0f) + Out * VelMs * C.Rng.FRandRange(0.5f, 1.3f) + FVector3d(C.Rng.GetUnitVector()) * VelMs * 0.3) * 100.0;
			C.AddPiece(MoveTemp(Bit), V, 0.005);
		}
	}

	/** Tier 2 (bOblit false): burst into chunks. Tier 3 (bOblit true): pulp, mostly particles + 1-2 small chunks. */
	static bool PulpBurst(FCtx& C, const FPulpInfo& I, bool bOblit, double VelMs)
	{
		TArray<int32> All;
		for (int32 T : C.Mesh.TriangleIndicesItr()) All.Add(T);
		if (All.Num() == 0 || All.Num() > 20000) return false;
		const double Span = FMath::Max(C.Prm.PulpOblitJkg - C.Prm.PulpBurstJkg, 1.0);
		const int32 Count = bOblit ? 5 : FMath::Clamp(int32(C.Prm.PulpBurstMin + (I.Es - C.Prm.PulpBurstJkg) / Span * (C.Prm.PulpBurstMax - C.Prm.PulpBurstMin)),
			C.Prm.PulpBurstMin, C.Prm.PulpBurstMax);
		const int32 First = C.Pieces.Num();
		{
			// round 2: an irregular tear (few unequal chunks, ragged faces) instead of the BSP shatter that fanned out
			// radially around the impact
			TArray<FDynamicMesh3> Torn;
			TArray<FVector3d> CutPts;
			PulpTear(C, C.Mesh, bOblit ? 4 : FMath::Clamp(Count / 2 + 1, 3, 6), nullptr, Torn, &CutPts);
			if (Torn.Num() < 2) return false;
			RemoveTris(C.Mesh, All);
			C.bChanged = true;
			C.bScoped = false; C.Scope.Reset();
			for (FDynamicMesh3& T : Torn) C.AddPiece(MoveTemp(T), FVector3d::Zero(), 0.05);
			if (!bOblit) { const FDynamicMesh3& Like = *C.Pieces[First]; PulpCrumbs(C, Like, CutPts, I.Ctr, C.Rng.RandRange(2, 4), VelMs); }
		}
		// re-throw with the pulp kinetic energy (ShatterPart uses the brittle share): radial from the channel + along the shot
		for (int32 K = First; K < C.Pieces.Num(); ++K)
		{
			FVector3d Ctr;
			Volume(*C.Pieces[K], &Ctr);
			FVector3d Out = Ctr - C.P;
			Out -= C.D * Out.Dot(C.D);
			Out = Out.GetSafeNormal();
			if (Out.SquaredLength() < 0.5) Out = FVector3d(C.Rng.GetUnitVector());
			C.Vels[K] = FVector((Out * VelMs * C.Rng.FRandRange(0.6f, 1.3f) + C.D * VelMs * C.Rng.FRandRange(0.2f, 0.7f) + FVector3d(C.Rng.GetUnitVector()) * VelMs * 0.2) * 100.0);
		}
		if (bOblit)
		{
			// keep the two smallest chunks, the rest of the mass becomes particles
			TArray<int32> Order;
			for (int32 K = First; K < C.Pieces.Num(); ++K) Order.Add(K);
			Order.Sort([&](int32 A, int32 B) { return FMath::Abs(Volume(*C.Pieces[A])) < FMath::Abs(Volume(*C.Pieces[B])); });
			TSet<int32> Keep;
			for (int32 K = 0; K < FMath::Min(2, Order.Num()); ++K) Keep.Add(Order[K]);
			for (int32 K = C.Pieces.Num() - 1; K >= First; --K)
			{
				if (Keep.Contains(K)) continue;
				C.Pieces.RemoveAt(K);
				C.Vels.RemoveAt(K);
				C.PieceMats.RemoveAt(K);
			}
			const double Vp = FMath::Max(1.0, FMath::Abs(I.VolCm3));
			const int32 NP = FMath::Clamp(int32(Vp / 25.0), 8, FMath::Max(8, C.Prm.PulpParticles));
			PulpParticles(C, I, NP, VelMs * 1.2);
		}
		else
		{
			PulpParticles(C, I, FMath::Clamp(int32(FMath::Abs(I.VolCm3) / 120.0), 3, 8), VelMs);
		}
		return true;
	}

	void PulpHit(FCtx& C)
	{
		FPulpInfo I;
		I.Box = Bounds(C.Mesh);
		const FVector3d Ext = I.Box.Max - I.Box.Min;
		I.MinExt = FMath::Max(0.2, FMath::Min3(Ext.X, Ext.Y, Ext.Z));
		I.MaxExt = FMath::Max3(Ext.X, Ext.Y, Ext.Z);
		I.VolCm3 = FMath::Abs(Volume(C.Mesh, &I.Ctr));
		if (I.VolCm3 < 1e-3) I.VolCm3 = FMath::Max(0.01, Ext.X * Ext.Y * Ext.Z * 0.5);
		I.MassKg = FMath::Max(0.002, I.VolCm3 * 1e-6 * C.Prm.DensityKgM3);
		I.bExit = FindExit(C, I.Box.DiagonalLength() * 1.2 + 1.0, I.ExitQ, I.ExitN);
		I.PathCm = I.bExit ? FVector3d::Distance(C.P, I.ExitQ) : (C.Hit.ThicknessCm > 0 ? double(C.Hit.ThicknessCm) : 0.5 * I.MaxExt);
		// the pipeline's Penetrate (pulp branch) normally supplies the deposit; recompute from the real path if missing
		I.Edep = C.Pen.DepositedJ > 0.f ? double(C.Pen.DepositedJ) : double(PulpPenetrate(C.Prm, C.Hit.World, I.PathCm).DepositedJ);
		double Prior = 0;
		if (const TArray<FHitRec>* Log = GetHitLog(C.Mesh)) for (const FHitRec& H : *Log) Prior += FMath::Max(0.f, H.Value);
		I.Es = (I.Edep + C.Prm.PulpCarry * Prior) / I.MassKg;
		int32 Tier = I.Es < C.Prm.PulpSplitJkg ? 0 : (I.Es < C.Prm.PulpBurstJkg ? 1 : (I.Es < C.Prm.PulpOblitJkg ? 2 : 3));
		if (C.SpeedMs < C.Prm.PulpMinBurstMs) Tier = FMath::Min(Tier, 1);   // no hydrostatic burst from slow bullets
		C.Mark(TEXT("p.setup"));
		// fragment kinetic energy: a share of the deposit (boom.json split / burst / oblit kineticFrac)
		const double Ke = Tier <= 1 ? C.Prm.PulpSplitKe : (Tier == 2 ? C.Prm.PulpBurstKe : C.Prm.PulpOblitKe);
		const double VelMs = FMath::Clamp(FMath::Sqrt(2.0 * Ke * I.Edep / I.MassKg), 0.3, 20.0);
		bool bDone = false;
		if (Tier >= 2) bDone = PulpBurst(C, I, Tier >= 3, VelMs);
		if (!bDone && Tier >= 1)
		{
			const int32 Parts = (I.Es > 0.5 * (C.Prm.PulpSplitJkg + C.Prm.PulpBurstJkg) || Tier >= 2) ? 3 : 2;
			bDone = PulpSplit(C, I, Parts, VelMs);
			if (bDone) PulpParticles(C, I, C.Rng.RandRange(2, 4), VelMs);   // the flesh crumbles along the tear
			if (!bDone)
			{
				// the soft cut failed (odd topology): crack it into Parts chunks with the BSP shatter instead
				TArray<int32> All;
				for (int32 T : C.Mesh.TriangleIndicesItr()) All.Add(T);
				bDone = All.Num() <= 20000 && ShatterPart(C, All, false, Parts, FMath::Clamp(C.Prm.PulpRough * I.MinExt, 0.05, 0.5));
			}
		}
		if (!bDone) PulpWound(C, I);
		C.Mark(TEXT("p.op"));
		if (C.Mesh.TriangleCount() > 0) RecordHit(C, float(I.Edep), float(C.Pen.EntryRadiusCm));
		PulpPaintFlesh(C.Mesh, C.Interior, C.Prm);
		for (TUniquePtr<FDynamicMesh3>& P : C.Pieces) PulpPaintFlesh(*P, C.Interior, C.Prm);
		C.bChanged = true;
	}
}

	/** A mesh that TArray relocated bitwise: a move through a temporary reparents its attribute set (the move ops do). */
	static void FixParent(UE::Geometry::FDynamicMesh3& M)
	{
		UE::Geometry::FDynamicMesh3 T(MoveTemp(M));
		M = MoveTemp(T);
	}

	bool TearApart(const UE::Geometry::FDynamicMesh3& Mesh, const FMaterialParams& Prm, int32 Parts, int32 InteriorMat, int32 Seed,
		TArray<UE::Geometry::FDynamicMesh3>& Out, int32 Crumbs, const FVector3d* StartPoint)
	{
		using namespace UE::Geometry;
		using namespace OpsImpl;
		using namespace Local;
		Out.Reset();
		if (Mesh.TriangleCount() < 4 || Parts < 2) return false;
		FDynamicMesh3 Work;   // FCtx needs a mesh (empty, same attribute layout)
		InitLike(Work, Mesh);
		FLocalHit LH;
		FCtx C(Work, Prm, LH, InteriorMat);
		C.StartS = FPlatformTime::Seconds();
		C.Rng.Initialize(Seed);
		C.D = FVector3d(0, 0, -1);
		TArray<FVector3d> CutPts;
		PulpTear(C, Mesh, Parts, StartPoint, Out, &CutPts);
		if (Out.Num() < 2) { Out.Reset(); return false; }
		// biggest first
		int32 Bi = 0; double Bv = -1;
		for (int32 I = 0; I < Out.Num(); ++I) { const double V = FMath::Abs(Volume(Out[I])); if (V > Bv) { Bv = V; Bi = I; } }
		if (Bi != 0) Out.Swap(0, Bi);
		if (Crumbs > 0)
		{
			FVector3d Ctr;
			Volume(Mesh, &Ctr);
			FixParent(Out[0]);
			PulpCrumbs(C, Out[0], CutPts, Ctr, Crumbs, 0.0);
			for (TUniquePtr<FDynamicMesh3>& P : C.Pieces) Out.Add(MoveTemp(*P));
		}
		// Swap / Add relocated the meshes bitwise: point every attribute set back at its own mesh
		for (FDynamicMesh3& P : Out) FixParent(P);
		for (FDynamicMesh3& P : Out) PulpPaintFlesh(P, InteriorMat, Prm);
		return true;
	}
}
