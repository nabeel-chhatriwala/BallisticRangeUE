// W2 STRESS owns this file. Bond / stress graph for runtime collapse (interface: BRStress.h). Own solver: no NVIDIA
// Blast code is used (its licence was never verified); the method is the textbook rigid-body-spring network.
//
// UNITS. Geometry is in the graph frame = the MAIN mesh's local frame, cm (scale baked in). Mechanics are SI inside:
//   kg, N, m, Pa. Config/BRData/stress.json: strengths in MPa (= N/mm2), moduli in GPa, lengths in cm, angles in deg;
//   densities come from Materials/base.json (kg/m3). Impulses N*s, gravity cm/s2 (FBuildInput::GravityLocal).
//
// MODEL
//  1. Members / virtual segments. Every mesh (main + FPartInput assembly parts) is split into connected parts (welded by
//     position: legs, planks, rails, posts, nails). Parts are voxelized in the graph frame (signed-crossing scan along
//     x, y and z with a 2-of-3 vote: robust to open meshes / missing caps); parts thinner than ~1.25 voxels are shells
//     (surface voxels x their thickness / gauge). Voxels are grouped into coarse cells (segment size chosen from the
//     node budget, 10..60 cm); each connected cluster of one part inside one cell is a NODE (mass = volume x density),
//     so a 2.7 m post becomes ~10-25 segments that can break mid-span. Tiny clusters merge into their neighbour.
//  2. Bonds. Voxel faces shared by two nodes are the interface samples of their BOND (kept: 2D points + area). The
//     section (area, centroid, principal second moments, torsion constant, extreme fibres) is recomputed from the
//     samples that are still alive: a bullet hole / crater (OnDamage) removes the samples within its radius of the
//     bullet path projected along the member, so eccentric holes create real bending eccentricity and damage inside a
//     segment accumulates. Bonds between different parts are JOINTS (nailed / resting contacts: weak in tension and
//     shear, full bearing in compression); 1-voxel gaps between parts are bridged.
//  3. Statics. Rigid-body-spring network (Kawai): 6 dof per node, interface springs k = E A/h (axial), 5/6 G A/h (shear),
//     E I/h (bending, per principal axis), G J/h (torsion), h = node distance along the bond normal. Anchors are stiff
//     penalty springs at the caller's contact points: Fixed (bolted / set in the ground: + rotational spring) or Rest
//     (unilateral: an anchor in tension lifts off -> active set; a resting island whose centre of mass falls outside
//     its support polygon (minus a tilt margin) TIPS OVER -> bRelease). Direct sparse LDLt (reverse Cuthill-McKee order,
//     skyline storage) refactored only when the topology / stiffness changed; a Step without change = back-solves.
//  4. Impulses (bullets, blasts, debris). The response to an impulse pattern J is the static response to J used as a
//     force pattern, scaled by omega where omega^2 = (J.u)/(u'Mu) is the Rayleigh quotient of that deflected shape (the
//     single-mode peak response of an elastic structure to an impulse: F_eq = J * omega). Peak stress = static +- dynamic.
//  5. Failure. Normal stress N/A + M1 z/I1 - M2 y/I2 at the extreme fibres (tension / compression), shear 1.5 V/A +
//     T r/J. Wood is anisotropic (Hankinson's formula between along- and across-grain strength, grain = member axis), so
//     tension across the grain splits planks lengthwise. The worst bond with utilisation >= 1 breaks, the graph is
//     re-solved within the iteration budget (progressive collapse over steps). Utilisation in [sagFraction, 1) under the
//     static load = a plastic HINGE: the bond softens (load redistributes) and an imposed rotation about the compression
//     edge produces the sag displacement field (DeformMesh); brittle materials instead lose strength on transient
//     overloads. The intact structure as authored always stands (overstressed bonds get their capacity raised,
//     unstable resting supports become fixed, floating parts are glued / pinned).
#include "Destruction/BRStress.h"
#include "Destruction/BRMeshOps.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicMeshEditor.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Operations/MeshPlaneCut.h"
#include "HAL/PlatformTime.h"
#include "HAL/FileManager.h"
#include "HAL/CriticalSection.h"
#include "Misc/ScopeLock.h"
#include "Algo/Sort.h"
#include "Algo/Reverse.h"
#include "Containers/StaticArray.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRStress, Log, All);

namespace BRStress
{
using namespace UE::Geometry;
using FV = FVector3d;

namespace StressImpl
{
// ═══════════════════════════════════════ configuration ═════════════════════════════════════════════════════════════
static void CodeDefaults(EBRDestMat A, TMap<FName, double>& K)
{
	auto S = [&K](const TCHAR* N, double V) { K.Add(FName(N), V); };
	// global knobs (read from the main mesh's params at Build)
	S(TEXT("voxelMinCm"), 0.75); S(TEXT("voxelMaxCm"), 12.0); S(TEXT("voxPerThin"), 2.5); S(TEXT("maxVoxels"), 25000);
	S(TEXT("maxSubgridCells"), 3000000); S(TEXT("maxShellSamples"), 300000); S(TEXT("segmentMinCm"), 10.0);
	S(TEXT("segmentMaxCm"), 60.0); S(TEXT("targetNodes"), 90); S(TEXT("smallNodeFrac"), 0.3); S(TEXT("tinyPartCm"), 2.5);
	S(TEXT("shellBelowCm"), 0.9); S(TEXT("anchorTolCm"), 3.0); S(TEXT("fixedAspect"), 2.5); S(TEXT("toppleTiltDeg"), 4.0);
	S(TEXT("stabilityMarginCm"), 1.0); S(TEXT("anchorStiffness"), 20.0); S(TEXT("authoredSafety"), 2.0);
	S(TEXT("impulseScale"), 0.5); S(TEXT("impulseDecayCm"), 20.0); S(TEXT("omegaMaxRad"), 3000.0); S(TEXT("sagStiffness"), 0.08); S(TEXT("sagReportDeg"), 2.0);
	S(TEXT("attachGapCm"), 6.0); S(TEXT("postMinCm"), 120.0); S(TEXT("nodesPerPart"), 12); S(TEXT("maxNodes"), 240);
	S(TEXT("maxTotalCells"), 8e6); S(TEXT("skipCompactAspect"), 2.2); S(TEXT("stepBudgetMs"), 6.0); S(TEXT("maxAnchors"), 96); S(TEXT("minSagDeg"), 0.75);
	// material (effective member strengths, MPa; moduli GPa)
	double Ft = 40, Fc = 30, Fv = 6, Ftp = 2, Fcp = 5, E = 10, Ea = 20, Gm = 0.65, Sag = 0.7, SagMax = 7, Duct = 0;
	double JT = 0.12, JV = 0.3, JC = 1.0, JK = 0.35, Hole = 1.25, Crack = 0.03, Over = 0.3, Gauge = 1.0;
	switch (A)
	{
	case EBRDestMat::Wood: break;
	case EBRDestMat::Foliage: Ft = 30; Fc = 20; Fv = 5; Ftp = 1.5; Fcp = 3.5; E = 8; Gm = 0.5; Sag = 0.65; SagMax = 9; break;
	case EBRDestMat::Concrete: Ft = 2.5; Fc = 30; Fv = 4; Ftp = Ft; Fcp = Fc; E = 30; Ea = 1; Gm = 12.5; Sag = 0.85; SagMax = 2;
		JT = 0.3; JV = 0.5; JK = 0.6; Hole = 1.4; Crack = 0.04; Over = 0.35; Gauge = 5; break;
	case EBRDestMat::Stone: Ft = 7; Fc = 100; Fv = 10; Ftp = Ft; Fcp = Fc; E = 50; Ea = 1; Gm = 20; Sag = 0.9; SagMax = 1;
		JT = 0.1; JV = 0.4; JK = 0.6; Hole = 1.3; Crack = 0.03; Over = 0.35; Gauge = 5; break;
	case EBRDestMat::SteelPlate: Ft = 400; Fc = 400; Fv = 230; Ftp = Ft; Fcp = Fc; E = 200; Ea = 1; Gm = 77; Sag = 0.62; SagMax = 25;
		Duct = 1; JT = 0.25; JV = 0.35; JK = 0.6; Hole = 1.0; Crack = 0.0; Over = 0.1; Gauge = 1.0; break;
	case EBRDestMat::SheetMetal: Ft = 340; Fc = 340; Fv = 200; Ftp = Ft; Fcp = Fc; E = 200; Ea = 1; Gm = 77; Sag = 0.62; SagMax = 20;
		Duct = 1; JT = 0.2; JV = 0.3; JK = 0.5; Hole = 1.0; Crack = 0.0; Over = 0.1; Gauge = 0.12; break;
	case EBRDestMat::Glass: Ft = 40; Fc = 500; Fv = 30; Ftp = Ft; Fcp = Fc; E = 70; Ea = 1; Gm = 28; Sag = 0.98; SagMax = 0.5;
		JT = 0.2; JV = 0.3; JK = 0.5; Hole = 1.5; Crack = 0.15; Over = 0.6; Gauge = 0.4; break;
	case EBRDestMat::Ceramic: Ft = 30; Fc = 300; Fv = 25; Ftp = Ft; Fcp = Fc; E = 60; Ea = 1; Gm = 25; Sag = 0.97; SagMax = 0.5;
		JT = 0.2; JV = 0.3; JK = 0.5; Hole = 1.5; Crack = 0.12; Over = 0.6; Gauge = 0.8; break;
	case EBRDestMat::Plastic: Ft = 25; Fc = 25; Fv = 15; Ftp = Ft; Fcp = Fc; E = 1.0; Ea = 1; Gm = 0.35; Sag = 0.5; SagMax = 25;
		Duct = 1; JT = 0.2; JV = 0.3; JK = 0.5; Hole = 1.1; Crack = 0.01; Over = 0.1; Gauge = 0.3; break;
	case EBRDestMat::Rubber: Ft = 15; Fc = 15; Fv = 8; Ftp = Ft; Fcp = Fc; E = 0.01; Ea = 1; Gm = 0.003; Sag = 0.5; SagMax = 30;
		Duct = 1; Hole = 1.0; Crack = 0.0; Over = 0.05; Gauge = 1.2; break;
	case EBRDestMat::Soft: Ft = 3; Fc = 1.5; Fv = 0.8; Ftp = Ft; Fcp = Fc; E = 0.05; Ea = 1; Gm = 0.02; Sag = 0.6; SagMax = 15;
		Duct = 1; JT = 0.05; JV = 0.3; Hole = 1.2; Crack = 0.02; Gauge = 0.5; break;
	case EBRDestMat::Soil: Ft = 0.02; Fc = 0.3; Fv = 0.05; Ftp = Ft; Fcp = Fc; E = 0.05; Ea = 1; Gm = 0.02; Sag = 0.8; SagMax = 3;
		Hole = 1.5; Gauge = 5; break;
	}
	S(TEXT("tensileMPa"), Ft); S(TEXT("compressiveMPa"), Fc); S(TEXT("shearMPa"), Fv); S(TEXT("tensilePerpMPa"), Ftp);
	S(TEXT("compressivePerpMPa"), Fcp); S(TEXT("youngGPa"), E); S(TEXT("youngAniso"), Ea); S(TEXT("shearModGPa"), Gm);
	S(TEXT("sagFraction"), Sag); S(TEXT("sagMaxDeg"), SagMax); S(TEXT("ductile"), Duct); S(TEXT("jointTension"), JT);
	S(TEXT("jointShear"), JV); S(TEXT("jointCompression"), JC); S(TEXT("jointStiffness"), JK); S(TEXT("holeScale"), Hole);
	S(TEXT("crackKnockdown"), Crack); S(TEXT("overloadDamage"), Over); S(TEXT("gaugeCm"), Gauge); S(TEXT("anchorMode"), 0);
	S(TEXT("jointFriction"), 0.5); S(TEXT("jointMaxAreaCm2"), 150.0);
	S(TEXT("severFrac"), (A == EBRDestMat::Wood || A == EBRDestMat::Foliage) ? 0.15 : (A == EBRDestMat::Concrete || A == EBRDestMat::Stone) ? 0.12 : (A == EBRDestMat::SteelPlate || A == EBRDestMat::SheetMetal) ? 0.02 : 0.05); S(TEXT("holeEntryFrac"), (A == EBRDestMat::Wood || A == EBRDestMat::Foliage) ? 0.35 : (A == EBRDestMat::Concrete || A == EBRDestMat::Stone) ? 0.6 : 1.0);
	S(TEXT("useBaseStrength"), 1);
}

static void ApplyJson(const TSharedPtr<FJsonObject>& O, TMap<FName, double>& K)
{
	if (!O.IsValid()) return;
	for (const TPair<FString, TSharedPtr<FJsonValue>>& P : O->Values)
	{
		if (!P.Value.IsValid() || P.Key.StartsWith(TEXT("_"))) continue;
		if (P.Value->Type == EJson::Number) K.Add(FName(*P.Key), P.Value->AsNumber());
		else if (P.Value->Type == EJson::Boolean) K.Add(FName(*P.Key), P.Value->AsBool() ? 1.0 : 0.0);
		else if (P.Value->Type == EJson::String && P.Key == TEXT("anchorMode"))
		{
			const FString V = P.Value->AsString().ToLower();
			K.Add(FName(*P.Key), V == TEXT("fixed") ? 2.0 : V == TEXT("rest") ? 1.0 : 0.0);
		}
	}
}

struct FCfgCache
{
	int32 Version = -1;
	FDateTime Stamp;
	double NextCheck = 0;
	TSharedPtr<FJsonObject> Root;
};
static FCfgCache GCfg;   // game thread only (ResolveParams)

static const TSharedPtr<FJsonObject>& Cfg()
{
	const FString Path = BRData::Root() / TEXT("stress.json");
	const int32 V = BRData::Version();
	const double Now = FPlatformTime::Seconds();
	bool bReload = !GCfg.Root.IsValid() || GCfg.Version != V;
	if (!bReload && Now > GCfg.NextCheck)
	{
		GCfg.NextCheck = Now + 1.0;
		bReload = IFileManager::Get().GetTimeStamp(*Path) != GCfg.Stamp;
	}
	if (bReload)
	{
		FString Err;
		GCfg.Root = BRData::LoadJsonFile(Path, &Err);
		if (!GCfg.Root.IsValid())
		{
			UE_LOG(LogBRStress, Warning, TEXT("BRStress: %s not loaded (%s): code defaults"), *Path, *Err);
			GCfg.Root = MakeShared<FJsonObject>();
		}
		GCfg.Version = V;
		GCfg.Stamp = IFileManager::Get().GetTimeStamp(*Path);
		GCfg.NextCheck = Now + 1.0;
	}
	return GCfg.Root;
}

static double KV(const TMap<FName, double>& K, const TCHAR* N, double D)
{
	const double* V = K.Find(FName(N));
	return V ? *V : D;
}

// ═══════════════════════════════════════ small math ════════════════════════════════════════════════════════════════
struct FM3
{
	double M[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
	static FM3 Skew(const FV& R)
	{
		FM3 S;
		S.M[0][1] = -R.Z; S.M[0][2] = R.Y; S.M[1][0] = R.Z; S.M[1][2] = -R.X; S.M[2][0] = -R.Y; S.M[2][1] = R.X;
		return S;
	}
	/** k0 a a' + k1 b b' + k2 c c' */
	static FM3 Frame(const FV& A, double K0, const FV& B, double K1, const FV& C, double K2)
	{
		FM3 D;
		const double* a = &A.X; const double* b = &B.X; const double* c = &C.X;
		for (int32 i = 0; i < 3; ++i)
			for (int32 j = 0; j < 3; ++j) D.M[i][j] = K0 * a[i] * a[j] + K1 * b[i] * b[j] + K2 * c[i] * c[j];
		return D;
	}
	FM3 operator*(const FM3& O) const
	{
		FM3 R;
		for (int32 i = 0; i < 3; ++i)
			for (int32 j = 0; j < 3; ++j) R.M[i][j] = M[i][0] * O.M[0][j] + M[i][1] * O.M[1][j] + M[i][2] * O.M[2][j];
		return R;
	}
	FM3 operator-() const { FM3 R; for (int32 i = 0; i < 9; ++i) (&R.M[0][0])[i] = -(&M[0][0])[i]; return R; }
	FV operator*(const FV& V) const
	{
		return FV(M[0][0] * V.X + M[0][1] * V.Y + M[0][2] * V.Z, M[1][0] * V.X + M[1][1] * V.Y + M[1][2] * V.Z,
		          M[2][0] * V.X + M[2][1] * V.Y + M[2][2] * V.Z);
	}
};

/** Jacobi eigen decomposition of a symmetric 3x3 (eigenvalues descending, columns of V = vectors). */
static void Eigen3(const double In[3][3], double Ev[3], FV Vec[3])
{
	double A[3][3], V[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
	FMemory::Memcpy(A, In, sizeof(A));
	for (int32 Sweep = 0; Sweep < 24; ++Sweep)
	{
		const double Off = FMath::Abs(A[0][1]) + FMath::Abs(A[0][2]) + FMath::Abs(A[1][2]);
		if (Off < 1e-14 * (FMath::Abs(A[0][0]) + FMath::Abs(A[1][1]) + FMath::Abs(A[2][2]) + 1e-30)) break;
		for (int32 p = 0; p < 2; ++p)
			for (int32 q = p + 1; q < 3; ++q)
			{
				if (FMath::Abs(A[p][q]) < 1e-30) continue;
				const double Th = (A[q][q] - A[p][p]) / (2 * A[p][q]);
				const double T = (Th >= 0 ? 1.0 : -1.0) / (FMath::Abs(Th) + FMath::Sqrt(Th * Th + 1));
				const double C = 1 / FMath::Sqrt(T * T + 1), S = T * C;
				for (int32 k = 0; k < 3; ++k)
				{
					const double Akp = A[k][p], Akq = A[k][q];
					A[k][p] = C * Akp - S * Akq; A[k][q] = S * Akp + C * Akq;
				}
				for (int32 k = 0; k < 3; ++k)
				{
					const double Apk = A[p][k], Aqk = A[q][k];
					A[p][k] = C * Apk - S * Aqk; A[q][k] = S * Apk + C * Aqk;
				}
				for (int32 k = 0; k < 3; ++k)
				{
					const double Vkp = V[k][p], Vkq = V[k][q];
					V[k][p] = C * Vkp - S * Vkq; V[k][q] = S * Vkp + C * Vkq;
				}
			}
	}
	int32 Idx[3] = {0, 1, 2};
	Algo::Sort(Idx, [&A](int32 a, int32 b) { return A[a][a] > A[b][b]; });
	for (int32 i = 0; i < 3; ++i)
	{
		Ev[i] = A[Idx[i]][Idx[i]];
		Vec[i] = FV(V[0][Idx[i]], V[1][Idx[i]], V[2][Idx[i]]).GetSafeNormal();
	}
}

static double Hankinson(double Par, double Perp, double CosT)
{
	const double C2 = CosT * CosT, S2 = 1 - C2;
	const double Den = Par * S2 + Perp * C2;
	return Den > 1e-30 ? Par * Perp / Den : Par;
}

static FV AnyPerp(const FV& N)
{
	const FV A = FMath::Abs(N.X) < 0.6 ? FV(1, 0, 0) : FV(0, 1, 0);
	return FV::CrossProduct(N, A).GetSafeNormal();
}

struct FUF
{
	TArray<int32> P;
	void Init(int32 N) { P.SetNumUninitialized(N); for (int32 i = 0; i < N; ++i) P[i] = i; }
	int32 Find(int32 X) { while (P[X] != X) { P[X] = P[P[X]]; X = P[X]; } return X; }
	void Union(int32 A, int32 B) { A = Find(A); B = Find(B); if (A != B) P[B] = A; }
};

// ═══════════════════════════════════════ graph data ════════════════════════════════════════════════════════════════
struct FMatK   // per source, SI
{
	double Rho = 500, Ft = 40e6, Ftp = 2e6, Fc = 30e6, Fcp = 5e6, Fv = 6e6, E = 10e9, Ep = 0.5e9, Gm = 0.65e9;
	double SagFrac = 0.7, SagMax = 7, JT = 0.12, JV = 0.3, JC = 1, JK = 0.35, HoleScale = 1.25, Crack = 0.03, Over = 0.3;
	double GaugeCm = 1, Mu = 0.5, HoleEntry = 1.0, Sever = 0.05, JointArea = 150;
	bool bDuctile = false, bAniso = false;
	uint8 AnchorMode = 0;
};
struct FSrc
{
	int32 Id = 0;
	FTransform ToMain = FTransform::Identity;
	double MassKg = 0, ShellWallCm = 0;
	TArray<FV> Pos;                 // graph frame cm
	TArray<FIntVector> Tri;
	int32 Mat = 0;
};
struct FPart
{
	int32 Src = 0;
	TArray<int32> Tris;
	FV Min = FV(1e30), Max = FV(-1e30), C = FV::ZeroVector, Ax[3] = {FV(1, 0, 0), FV(0, 1, 0), FV(0, 0, 1)};
	double Ext[3] = {0, 0, 0};
	double Area = 0, Vol = 0, VolObb = 0;
	bool bTiny = false, bShell = false;
	double ShellT = 0;
	int32 Sides = 1;
	double VoxScale = 1;
	int32 NumVox = 0;
};
struct FVox
{
	int32 X = 0, Y = 0, Z = 0, Part = 0, Node = -1;
	float Vol = 0;          // material volume cm3
	float ShellT = 0;       // > 0: shell voxel (sheet of this thickness)
	FVector3f Nrm = FVector3f::ZeroVector;   // shells: area-weighted |normal| components (normalized at the end)
};
struct FSample { float Y = 0, Z = 0, W = 0; };
struct FBond
{
	int32 A = 0, B = 0;
	FV C0 = FV::ZeroVector, N = FV(0, 0, 1), T1 = FV(1, 0, 0), T2 = FV(0, 1, 0);
	TArray<FSample> S;
	double A0 = 0;
	FV C = FV::ZeroVector, P1 = FV(1, 0, 0), P2 = FV(0, 1, 0);
	double Area = 0, I1 = 0, I2 = 0, J = 0, Rmax = 0, RmaxAll = 0;
	TArray<FVector2D> Ext;
	double Hs = 1;
	bool bJoint = false, bGlue = false;
	uint8 State = 0;       // 0 intact, 1 sagging, 2 broken
	int32 MatA = 0, MatB = 0;
	FV Grain = FV::ZeroVector;
	double Knock = 1, Boost = 1;
	double SagDeg = 0, SagReported = 0;
	FV HingeAxis = FV(0, 1, 0), HingePt = FV::ZeroVector;
	FV ImposedRot = FV::ZeroVector;   // sag: imposed relative rotation (rad, graph frame)
	double Util = 0, UtilS = 0;
	uint8 Mode = 0;
	double Ftp = 0, Fcp = 0, Fvp = 0;   // strengths (Pa)
	double Kn = 0, Ks = 0, Kb1 = 0, Kb2 = 0, Kt = 0;
	double Mu = 0.5;       // joint friction
	double SeverFrac = 1e-3;   // remaining section fraction below which the member is shattered through
	double JointArea = 150;    // joints: fasteners act over at most this contact area (cm2)
	int32 PlusNode = -1;   // broken: node on the +N side of the cut
	bool bSevered = false;
};
struct FNode
{
	FV P = FV::ZeroVector, Lo = FV(1e30), Hi = FV(-1e30), Grain = FV::ZeroVector;
	double Mass = 0, Inertia = 0;
	int32 Part = 0, Src = 0, NumVox = 0, Island = 0;
	uint8 State = 0;        // 0 active, 1 free (fell / released)
	int32 FreeTag = INDEX_NONE;
	FV SagU = FV::ZeroVector, SagR = FV::ZeroVector;           // plastic field target (cm, rad)
	FV AppliedU = FV::ZeroVector, AppliedR = FV::ZeroVector;   // already written into the mesh
};
struct FAnchorSpec { FV P = FV::ZeroVector; uint8 Mode = 0; bool bVirtual = false; };
struct FAnchor { int32 Node = 0; FV P = FV::ZeroVector; uint8 Mode = 1; bool bActive = true; double Fn = 0; int32 Spec = -1; };
struct FDamageRec { FV Pos = FV::ZeroVector, Dir = FV(1, 0, 0); double R = 0, D = 0; };
struct FImpulse { int32 Node = 0; FV P = FV::ZeroVector, J = FV::ZeroVector; };
struct FGlue { FV PA = FV::ZeroVector, PB = FV::ZeroVector; };
} // namespace StressImpl

struct FGraph
{
	FCriticalSection Lock;
	bool bValid = false;
	FString Why;
	FTransform ToWorld;
	FV Gdir = FV(0, 0, -1);
	FV GAcc = FV(0, 0, -9.8);            // m/s2
	TMap<FName, double> Knobs;           // global knobs (main params)
	TArray<StressImpl::FSrc> Srcs;
	TArray<StressImpl::FMatK> Mats;
	TArray<StressImpl::FPart> Parts;
	double H = 1;
	FV O = FV::ZeroVector;
	FIntVector Dim = FIntVector(1);
	TMap<int64, int32> VoxMap;
	TArray<StressImpl::FVox> Vox;
	double Cseg = 10;
	TArray<StressImpl::FNode> Nodes;
	TArray<StressImpl::FBond> Bonds;
	TArray<TArray<int32>> NodeBonds;
	TArray<StressImpl::FAnchorSpec> AnchorSpecs;
	TArray<StressImpl::FAnchor> Anchors;
	TArray<StressImpl::FGlue> Glue;
	TArray<StressImpl::FDamageRec> Damage;
	TArray<StressImpl::FImpulse> Impulses;
	bool bInitial = true, bRebuild = false, bTopoDirty = true, bDirtyK = true, bDirtyLoad = true, bPendingEval = true;
	bool bOverLeft = false, bSagDirty = false, bReleased = false;
	int32 NextFreeTag = 1;
	TSet<uint64> Released;               // signatures of released islands (duplicate guard across rebuilds)
	bool bSkipped = false;               // compact single block: no structure to solve
	// solver
	TArray<int32> NodeOrder;             // node -> order (dof = 6 * order) or -1
	int32 NDof = 0;
	TArray<int32> First;
	TArray<int64> RowPtr;
	TArray<double> L, Dg, Ug, Uj, Up;
	TArray<int32> Singular;              // dofs with zero pivots in the last factorization
	double Omega = 0;
	bool bHaveImpulse = false;
	// stats
	double BuildMs = 0, LastStepMs = 0, MaxStepMs = 0, FactorMs = 0;
	int32 Steps = 0, Factorizations = 0;
};

namespace StressImpl
{
static double Knob(const FGraph& G, const TCHAR* N, double D) { return KV(G.Knobs, N, D); }

static FMatK MakeMat(const FParams& P)
{
	FMatK M;
	const TMap<FName, double>& K = P.Extra;
	M.Rho = FMath::Max(1.0, P.DensityKgM3);
	M.Ft = FMath::Max(1e-3, P.TensileMPa) * 1e6;
	M.Fc = FMath::Max(1e-3, P.CompressiveMPa) * 1e6;
	M.Fv = FMath::Max(1e-3, P.ShearMPa) * 1e6;
	const double Aniso = FMath::Max(1.0, P.GrainAniso);
	M.Ftp = KV(K, TEXT("tensilePerpMPa"), P.TensileMPa / Aniso) * 1e6;
	M.Fcp = KV(K, TEXT("compressivePerpMPa"), P.CompressiveMPa / FMath::Sqrt(Aniso)) * 1e6;
	M.E = FMath::Max(1e-4, KV(K, TEXT("youngGPa"), 10)) * 1e9;
	M.Ep = M.E / FMath::Max(1.0, KV(K, TEXT("youngAniso"), 1));
	M.Gm = FMath::Max(1e-5, KV(K, TEXT("shearModGPa"), M.E / 2.6e9)) * 1e9;
	M.bAniso = P.GrainAniso > 1.01 || M.Ftp < 0.99 * M.Ft;
	M.SagFrac = FMath::Clamp(P.SagFraction, 0.05, 1.0);
	M.SagMax = KV(K, TEXT("sagMaxDeg"), 7);
	M.bDuctile = KV(K, TEXT("ductile"), 0) > 0.5;
	M.JT = KV(K, TEXT("jointTension"), 0.12); M.JV = KV(K, TEXT("jointShear"), 0.3);
	M.JC = KV(K, TEXT("jointCompression"), 1.0); M.JK = KV(K, TEXT("jointStiffness"), 0.35);
	M.HoleScale = KV(K, TEXT("holeScale"), 1.25); M.Crack = KV(K, TEXT("crackKnockdown"), 0.03);
	M.Over = KV(K, TEXT("overloadDamage"), 0.3); M.GaugeCm = KV(K, TEXT("gaugeCm"), 1.0);
	M.Mu = KV(K, TEXT("jointFriction"), 0.5); M.Sever = KV(K, TEXT("severFrac"), 0.05);
	M.JointArea = FMath::Max(1.0, KV(K, TEXT("jointMaxAreaCm2"), 150.0)); M.HoleEntry = FMath::Clamp(KV(K, TEXT("holeEntryFrac"), 1.0), 0.05, 1.0);
	M.AnchorMode = (uint8)FMath::Clamp((int32)KV(K, TEXT("anchorMode"), 0), 0, 2);
	return M;
}

static inline int64 Key(const FGraph& G, int32 X, int32 Y, int32 Z) { return X + (int64)G.Dim.X * (Y + (int64)G.Dim.Y * Z); }
static inline FV VoxCenter(const FGraph& G, const FVox& V) { return G.O + FV(V.X + 0.5, V.Y + 0.5, V.Z + 0.5) * G.H; }
static inline int32 FindVox(const FGraph& G, int32 X, int32 Y, int32 Z)
{
	if (X < 0 || Y < 0 || Z < 0 || X >= G.Dim.X || Y >= G.Dim.Y || Z >= G.Dim.Z) return -1;
	const int32* I = G.VoxMap.Find(Key(G, X, Y, Z));
	return I ? *I : -1;
}

static void CopySource(FSrc& S, const FDynamicMesh3& M, const FTransform& ToMain)
{
	S.Pos.Reset(); S.Tri.Reset();
	TArray<int32> Remap;
	Remap.Init(-1, M.MaxVertexID());
	for (int32 V : M.VertexIndicesItr()) Remap[V] = S.Pos.Add(ToMain.TransformPosition(M.GetVertex(V)));
	for (int32 T : M.TriangleIndicesItr())
	{
		const FIndex3i I = M.GetTriangle(T);
		S.Tri.Add(FIntVector(Remap[I.A], Remap[I.B], Remap[I.C]));
	}
}

// ─── parts ──────────────────────────────────────────────────────────────────────────────────────────────────────
static void MakeParts(FGraph& G)
{
	G.Parts.Reset();
	for (int32 Si = 0; Si < G.Srcs.Num(); ++Si)
	{
		const FSrc& S = G.Srcs[Si];
		if (S.Tri.Num() == 0) continue;
		TMap<FIntVector, int32> Weld;
		TArray<int32> Canon;
		Canon.SetNumUninitialized(S.Pos.Num());
		int32 NC = 0;
		for (int32 i = 0; i < S.Pos.Num(); ++i)
		{
			const FIntVector Q(FMath::RoundToInt(S.Pos[i].X * 50.0), FMath::RoundToInt(S.Pos[i].Y * 50.0), FMath::RoundToInt(S.Pos[i].Z * 50.0));
			int32& C = Weld.FindOrAdd(Q, -1);
			if (C < 0) C = NC++;
			Canon[i] = C;
		}
		FUF U;
		U.Init(NC);
		for (const FIntVector& T : S.Tri) { U.Union(Canon[T.X], Canon[T.Y]); U.Union(Canon[T.X], Canon[T.Z]); }
		TMap<int32, int32> RootPart;
		for (int32 t = 0; t < S.Tri.Num(); ++t)
		{
			const int32 R = U.Find(Canon[S.Tri[t].X]);
			int32* Pi = RootPart.Find(R);
			if (!Pi) { Pi = &RootPart.Add(R, G.Parts.AddDefaulted()); G.Parts[*Pi].Src = Si; }
			G.Parts[*Pi].Tris.Add(t);
		}
	}
	const double Tiny = Knob(G, TEXT("tinyPartCm"), 2.5);
	for (FPart& P : G.Parts)
	{
		const FSrc& S = G.Srcs[P.Src];
		double Cov[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
		FV Cen = FV::ZeroVector;
		double Aw = 0;
		for (int32 t : P.Tris)
		{
			const FV& A = S.Pos[S.Tri[t].X]; const FV& B = S.Pos[S.Tri[t].Y]; const FV& C = S.Pos[S.Tri[t].Z];
			const double Ar = 0.5 * FV::CrossProduct(B - A, C - A).Length();
			P.Area += Ar;
			Cen += (A + B + C) * (Ar / 3.0);
			Aw += Ar;
			for (const FV* X : {&A, &B, &C}) { P.Min = P.Min.ComponentMin(*X); P.Max = P.Max.ComponentMax(*X); }
		}
		Cen = Aw > 1e-12 ? Cen / Aw : (P.Min + P.Max) * 0.5;
		P.C = Cen;
		double SV = 0;
		for (int32 t : P.Tris)
		{
			const FV A = S.Pos[S.Tri[t].X] - Cen, B = S.Pos[S.Tri[t].Y] - Cen, C = S.Pos[S.Tri[t].Z] - Cen;
			SV += FV::DotProduct(A, FV::CrossProduct(B, C)) / 6.0;
			const double Ar = 0.5 * FV::CrossProduct(B - A, C - A).Length();
			// area-weighted second moment of the triangle (vertices + centroid approximation)
			const FV M = (A + B + C) / 3.0;
			const FV* Pts[4] = {&A, &B, &C, &M};
			const double Wt[4] = {Ar / 12.0, Ar / 12.0, Ar / 12.0, Ar * 0.75};
			for (int32 k = 0; k < 4; ++k)
				for (int32 i = 0; i < 3; ++i)
					for (int32 j = 0; j < 3; ++j) Cov[i][j] += Wt[k] * (&Pts[k]->X)[i] * (&Pts[k]->X)[j];
		}
		P.Vol = FMath::Abs(SV);
		double Ev[3];
		Eigen3(Cov, Ev, P.Ax);
		for (int32 a = 0; a < 3; ++a)
		{
			double Lo = 1e30, Hi = -1e30;
			for (int32 t : P.Tris)
				for (int32 k = 0; k < 3; ++k)
				{
					const double D = FV::DotProduct(S.Pos[S.Tri[t][k]] - Cen, P.Ax[a]);
					Lo = FMath::Min(Lo, D); Hi = FMath::Max(Hi, D);
				}
			P.Ext[a] = FMath::Max(0.0, Hi - Lo);
		}
		// sort axes by extent (descending)
		for (int32 i = 0; i < 2; ++i)
			for (int32 j = 0; j < 2 - i; ++j)
				if (P.Ext[j] < P.Ext[j + 1]) { Swap(P.Ext[j], P.Ext[j + 1]); Swap(P.Ax[j], P.Ax[j + 1]); }
		P.VolObb = P.Ext[0] * P.Ext[1] * P.Ext[2];
		P.bTiny = P.Ext[0] < Tiny;
	}
}

// ─── voxelization ────────────────────────────────────────────────────────────────────────────────────────────────
struct FCross { int32 Col; float T; int8 S; };

static int32 AddVoxel(FGraph& G, int32 X, int32 Y, int32 Z, int32 Part, bool bShell)
{
	const int64 K = Key(G, X, Y, Z);
	if (int32* I = G.VoxMap.Find(K))
	{
		FVox& V = G.Vox[*I];
		if (V.Part == Part) return *I;
		const bool bOldShell = V.ShellT > 0;
		if (bShell && !bOldShell) return -1;          // solid wins over shell
		if (!bShell && !bOldShell && G.Parts[V.Part].Vol >= G.Parts[Part].Vol) return -1;   // bigger carrier keeps it
		if (bShell && bOldShell && G.Parts[V.Part].Area >= G.Parts[Part].Area) return -1;
		V = FVox();
		V.X = X; V.Y = Y; V.Z = Z; V.Part = Part;
		return *I;
	}
	FVox V;
	V.X = X; V.Y = Y; V.Z = Z; V.Part = Part;
	const int32 I = G.Vox.Add(V);
	G.VoxMap.Add(K, I);
	return I;
}

static void ScanSolidPart(FGraph& G, int32 Pi)
{
	FPart& P = G.Parts[Pi];
	const FSrc& S = G.Srcs[P.Src];
	const double H = G.H;
	FIntVector Lo, Hi;
	for (int32 a = 0; a < 3; ++a)
	{
		Lo[a] = FMath::Max(0, FMath::FloorToInt((P.Min[a] - G.O[a]) / H) - 1);
		Hi[a] = FMath::Min(G.Dim[a] - 1, FMath::FloorToInt((P.Max[a] - G.O[a]) / H) + 1);
	}
	const FIntVector N(Hi.X - Lo.X + 1, Hi.Y - Lo.Y + 1, Hi.Z - Lo.Z + 1);
	TArray<uint8> Votes;
	Votes.SetNumZeroed(N.X * N.Y * N.Z);
	static const double Jit[3][2] = {{0.0371, 0.0613}, {0.0529, 0.0291}, {0.0447, 0.0683}};
	TArray<FCross> X;
	for (int32 a = 0; a < 3; ++a)
	{
		const int32 u = (a + 1) % 3, v = (a + 2) % 3;
		const double Ju = Jit[a][0], Jv = Jit[a][1];
		X.Reset();
		for (int32 t : P.Tris)
		{
			const FV& P0 = S.Pos[S.Tri[t].X]; const FV& P1 = S.Pos[S.Tri[t].Y]; const FV& P2 = S.Pos[S.Tri[t].Z];
			const double D = (P1[u] - P0[u]) * (P2[v] - P0[v]) - (P2[u] - P0[u]) * (P1[v] - P0[v]);
			if (FMath::Abs(D) < 1e-12) continue;
			const double Umin = FMath::Min3(P0[u], P1[u], P2[u]), Umax = FMath::Max3(P0[u], P1[u], P2[u]);
			const double Vmin = FMath::Min3(P0[v], P1[v], P2[v]), Vmax = FMath::Max3(P0[v], P1[v], P2[v]);
			const int32 Iu0 = FMath::Max(Lo[u], FMath::CeilToInt((Umin - G.O[u]) / H - 0.5 - Ju));
			const int32 Iu1 = FMath::Min(Hi[u], FMath::FloorToInt((Umax - G.O[u]) / H - 0.5 - Ju));
			const int32 Iv0 = FMath::Max(Lo[v], FMath::CeilToInt((Vmin - G.O[v]) / H - 0.5 - Jv));
			const int32 Iv1 = FMath::Min(Hi[v], FMath::FloorToInt((Vmax - G.O[v]) / H - 0.5 - Jv));
			const int8 Sg = D < 0 ? 1 : -1;
			for (int32 iv = Iv0; iv <= Iv1; ++iv)
			{
				const double Qv = G.O[v] + (iv + 0.5 + Jv) * H;
				for (int32 iu = Iu0; iu <= Iu1; ++iu)
				{
					const double Qu = G.O[u] + (iu + 0.5 + Ju) * H;
					const double W0 = (P1[u] - Qu) * (P2[v] - Qv) - (P2[u] - Qu) * (P1[v] - Qv);
					const double W1 = (P2[u] - Qu) * (P0[v] - Qv) - (P0[u] - Qu) * (P2[v] - Qv);
					const double W2 = (P0[u] - Qu) * (P1[v] - Qv) - (P1[u] - Qu) * (P0[v] - Qv);
					if (D > 0 ? (W0 < 0 || W1 < 0 || W2 < 0) : (W0 > 0 || W1 > 0 || W2 > 0)) continue;
					const double T = (W0 * P0[a] + W1 * P1[a] + W2 * P2[a]) / D;
					X.Add({(iu - Lo[u]) + (iv - Lo[v]) * N[u], (float)T, Sg});
				}
			}
		}
		Algo::Sort(X, [](const FCross& A, const FCross& B) { return A.Col != B.Col ? A.Col < B.Col : A.T < B.T; });
		for (int32 i = 0; i < X.Num();)
		{
			int32 j = i;
			while (j < X.Num() && X[j].Col == X[i].Col) ++j;
			int32 Wind = 0;
			const int32 Lu = X[i].Col % N[u], Lv = X[i].Col / N[u];
			for (int32 k = i; k < j - 1; ++k)
			{
				Wind += X[k].S;
				if (Wind == 0) continue;
				const int32 A0 = FMath::Max(Lo[a], FMath::CeilToInt((X[k].T - G.O[a]) / H - 0.5));
				const int32 A1 = FMath::Min(Hi[a], FMath::FloorToInt((X[k + 1].T - G.O[a]) / H - 0.5));
				for (int32 ia = A0; ia <= A1; ++ia)
				{
					int32 C[3];
					C[a] = ia - Lo[a]; C[u] = Lu; C[v] = Lv;
					Votes[C[0] + N.X * (C[1] + N.Y * C[2])] |= (uint8)(1 << a);
				}
			}
			i = j;
		}
	}
	int32 Count = 0;
	for (int32 z = 0; z < N.Z; ++z)
		for (int32 y = 0; y < N.Y; ++y)
			for (int32 x = 0; x < N.X; ++x)
			{
				const uint8 B = Votes[x + N.X * (y + N.Y * z)];
				if (((B & 1) + ((B >> 1) & 1) + ((B >> 2) & 1)) >= 2) ++Count;
			}
	if (Count == 0) { P.bShell = true; P.ShellT = FMath::Max(P.Ext[2], 0.2); P.Sides = P.Ext[2] > 0.05 ? 2 : 1; return; }
	const double VoxV = Count * H * H * H;
	P.VoxScale = (P.Vol > 0.25 * VoxV && P.Vol < 4 * VoxV) ? FMath::Clamp(P.Vol / VoxV, 0.5, 2.0) : 1.0;
	for (int32 z = 0; z < N.Z; ++z)
		for (int32 y = 0; y < N.Y; ++y)
			for (int32 x = 0; x < N.X; ++x)
			{
				const uint8 B = Votes[x + N.X * (y + N.Y * z)];
				if (((B & 1) + ((B >> 1) & 1) + ((B >> 2) & 1)) < 2) continue;
				const int32 I = AddVoxel(G, x + Lo.X, y + Lo.Y, z + Lo.Z, Pi, false);
				if (I >= 0) { G.Vox[I].Vol = (float)(H * H * H * P.VoxScale); ++P.NumVox; }
			}
}

static void ScanShellPart(FGraph& G, int32 Pi, double Spacing)
{
	FPart& P = G.Parts[Pi];
	const FSrc& S = G.Srcs[P.Src];
	TMap<int32, double> AreaAt;
	for (int32 t : P.Tris)
	{
		const FV& A = S.Pos[S.Tri[t].X]; const FV& B = S.Pos[S.Tri[t].Y]; const FV& C = S.Pos[S.Tri[t].Z];
		const FV Cr = FV::CrossProduct(B - A, C - A);
		const double Ar = 0.5 * Cr.Length();
		if (Ar < 1e-10) continue;
		const FVector3f An = FVector3f(FMath::Abs(Cr.X), FMath::Abs(Cr.Y), FMath::Abs(Cr.Z)) / (float)(2 * Ar);
		const double Le = FMath::Max3((B - A).Length(), (C - B).Length(), (A - C).Length());
		const int32 M = FMath::Clamp(FMath::CeilToInt(Le / Spacing), 1, 2000);
		const FV E1 = (B - A) / M, E2 = (C - A) / M;
		const double SubA = Ar / (double(M) * M);
		auto Put = [&](const FV& X)
		{
			const int32 ix = FMath::FloorToInt((X.X - G.O.X) / G.H), iy = FMath::FloorToInt((X.Y - G.O.Y) / G.H), iz = FMath::FloorToInt((X.Z - G.O.Z) / G.H);
			if (ix < 0 || iy < 0 || iz < 0 || ix >= G.Dim.X || iy >= G.Dim.Y || iz >= G.Dim.Z) return;
			const int32 I = AddVoxel(G, ix, iy, iz, Pi, true);
			if (I < 0) return;
			FVox& V = G.Vox[I];
			V.ShellT = (float)P.ShellT;
			V.Nrm += An * (float)SubA;
			AreaAt.FindOrAdd(I) += SubA;
		};
		for (int32 i = 0; i < M; ++i)
			for (int32 j = 0; j < M - i; ++j)
			{
				Put(A + E1 * (i + 1.0 / 3.0) + E2 * (j + 1.0 / 3.0));
				if (i + j < M - 1) Put(A + E1 * (i + 2.0 / 3.0) + E2 * (j + 2.0 / 3.0));
			}
	}
	for (const TPair<int32, double>& Pa : AreaAt)
	{
		FVox& V = G.Vox[Pa.Key];
		if (V.Part != Pi || V.ShellT <= 0) continue;
		V.Vol = (float)(Pa.Value * P.ShellT / P.Sides);
		V.Nrm = V.Nrm.GetSafeNormal();
		++P.NumVox;
	}
}

// ─── nodes ───────────────────────────────────────────────────────────────────────────────────────────────────────
static const FIntVector GFwd[13] = {
	FIntVector(1, 0, 0), FIntVector(0, 1, 0), FIntVector(0, 0, 1),
	FIntVector(1, 1, 0), FIntVector(1, -1, 0), FIntVector(1, 0, 1), FIntVector(1, 0, -1), FIntVector(0, 1, 1), FIntVector(0, 1, -1),
	FIntVector(1, 1, 1), FIntVector(1, 1, -1), FIntVector(1, -1, 1), FIntVector(1, -1, -1)};

static void MakeNodes(FGraph& G)
{
	const double H = G.H;
	int32 Structural = 0;
	for (const FPart& P : G.Parts) Structural += !P.bTiny && P.NumVox > 0;
	const int32 Target = FMath::Clamp(FMath::Max((int32)Knob(G, TEXT("targetNodes"), 90), (int32)Knob(G, TEXT("nodesPerPart"), 12) * Structural), 4,
	                                  FMath::Max(8, (int32)Knob(G, TEXT("maxNodes"), 240)));
	const int32 NP = FMath::Max(1, G.Parts.Num());
	// W12 DEST: per-part cell alignment. The coarse cells that cluster voxels into nodes were one grid for the whole graph:
	// a member thinner than a cell (a 5 cm table leg in 14 cm cells) was split lengthwise into two parallel half-columns
	// whenever a cell boundary fell inside it. One bullet hole then severed a half-column bond -> a BREAK failure whose
	// plane cut the WHOLE leg (ApplyFailure -> SplitAtPlane) while the model still carried it on the other half
	// (BR.Stress.Table: "leg breaks at the first 9 mm"). Each part now shifts its cells per axis (0..K-1 voxels) to the
	// offset whose cell boundaries cross the fewest same-part voxel faces; ties keep offset 0 (= the old grid).
	// Knob alignCells (stress.json defaults; 0 = the old single grid).
	const bool bAlignCells = Knob(G, TEXT("alignCells"), 1.0) > 0.0;
	TArray<uint8> FaceNb;   // bit a: the +axis-a neighbour voxel exists and belongs to the same part
	if (bAlignCells)
	{
		FaceNb.SetNumZeroed(G.Vox.Num());
		for (int32 i = 0; i < G.Vox.Num(); ++i)
		{
			const FVox& V = G.Vox[i];
			for (int32 a = 0; a < 3; ++a)
			{
				const int32 j = FindVox(G, V.X + (a == 0), V.Y + (a == 1), V.Z + (a == 2));
				if (j >= 0 && G.Vox[j].Part == V.Part) FaceNb[i] |= uint8(1u << a);
			}
		}
	}
	TArray<FIntVector> Off;
	auto Align = [&](int32 K)
	{
		Off.Init(FIntVector::ZeroValue, NP);
		if (!bAlignCells || K <= 1) return;
		TArray<int32> Hist;
		Hist.SetNumZeroed(NP * 3 * K);
		for (int32 i = 0; i < G.Vox.Num(); ++i)
		{
			const FVox& V = G.Vox[i];
			for (int32 a = 0; a < 3; ++a)
				if (FaceNb[i] & (1u << a))
				{
					// the face between V and its +a neighbour lies on a cell boundary when (c + 1 + offset) % K == 0
					const int32 C1 = (a == 0 ? V.X : a == 1 ? V.Y : V.Z) + 1;
					++Hist[(V.Part * 3 + a) * K + C1 % K];
				}
		}
		for (int32 p = 0; p < NP; ++p)
			for (int32 a = 0; a < 3; ++a)
			{
				const int32* Hp = &Hist[(p * 3 + a) * K];
				int32 BestR = 0;
				for (int32 r = 1; r < K; ++r) if (Hp[r] < Hp[BestR]) BestR = r;
				Off[p][a] = (K - BestR) % K;   // boundaries at c = r (mod K): (r + offset) % K == 0
			}
	};
	auto Count = [&](int32 K)
	{
		Align(K);
		TSet<int64> Set;
		Set.Reserve(G.Vox.Num() / 8 + 16);
		const int64 CX = (G.Dim.X + K) / K + 1, CY = (G.Dim.Y + K) / K + 1;
		for (const FVox& V : G.Vox)
		{
			const FIntVector& O = Off[V.Part];
			Set.Add((((V.X + O.X) / K) + CX * (((V.Y + O.Y) / K) + CY * (int64)((V.Z + O.Z) / K))) * NP + V.Part);
		}
		return Set.Num();
	};
	double C = FMath::Max(Knob(G, TEXT("segmentMinCm"), 10), 2 * H);
	const double Cmax = FMath::Max(C, Knob(G, TEXT("segmentMaxCm"), 60));
	const int32 Hard = FMath::Max(Target, (int32)Knob(G, TEXT("maxNodes"), 240));
	int32 K = FMath::Max(1, FMath::RoundToInt(C / H));
	int32 Cnt = Count(K);
	// segments grow up to segmentMaxCm to meet the node budget; beyond that only as far as the hard cap requires
	while (Cnt > Target && (K * H < Cmax || Cnt > Hard) && K < 4096) { K = FMath::Max(K + 1, FMath::RoundToInt(K * 1.2)); Cnt = Count(K); }
	G.Cseg = K * H;
	Align(K);   // W12 DEST: the final K's per-part offsets (Count left the last tried K's)
	// clusters: same part, same coarse cell, connected
	FUF U;
	U.Init(G.Vox.Num());
	for (int32 i = 0; i < G.Vox.Num(); ++i)
	{
		const FVox& V = G.Vox[i];
		const FIntVector& Ov = Off[V.Part];
		const int32 NOff = V.ShellT > 0 ? 13 : 3;
		for (int32 o = 0; o < NOff; ++o)
		{
			const FIntVector Q(V.X + GFwd[o].X, V.Y + GFwd[o].Y, V.Z + GFwd[o].Z);
			if (Q.Y < 0 || Q.Z < 0) continue;
			if ((Q.X + Ov.X) / K != (V.X + Ov.X) / K || (Q.Y + Ov.Y) / K != (V.Y + Ov.Y) / K || (Q.Z + Ov.Z) / K != (V.Z + Ov.Z) / K) continue;
			const int32 j = FindVox(G, Q.X, Q.Y, Q.Z);
			if (j >= 0 && G.Vox[j].Part == V.Part) U.Union(i, j);
		}
	}
	TMap<int32, int32> RootNode;
	int32 NN = 0;
	for (int32 i = 0; i < G.Vox.Num(); ++i)
	{
		int32& N = RootNode.FindOrAdd(U.Find(i), -1);
		if (N < 0) N = NN++;
		G.Vox[i].Node = N;
	}
	// merge small nodes into their best same-part neighbour
	TArray<double> Mass;
	Mass.SetNumZeroed(NN);
	TArray<int32> NodePart;
	NodePart.SetNumZeroed(NN);
	for (const FVox& V : G.Vox) { Mass[V.Node] += V.Vol; NodePart[V.Node] = V.Part; }
	TMap<uint64, int32> Adj;
	for (const FVox& V : G.Vox)
	{
		const int32 NOff = V.ShellT > 0 ? 13 : 3;
		for (int32 o = 0; o < NOff; ++o)
		{
			const int32 j = FindVox(G, V.X + GFwd[o].X, V.Y + GFwd[o].Y, V.Z + GFwd[o].Z);
			if (j < 0 || G.Vox[j].Node == V.Node || G.Vox[j].Part != V.Part) continue;
			const uint32 A = (uint32)FMath::Min(V.Node, G.Vox[j].Node), B = (uint32)FMath::Max(V.Node, G.Vox[j].Node);
			++Adj.FindOrAdd(((uint64)A << 32) | B);
		}
	}
	TArray<TArray<TPair<int32, int32>>> Nb;
	Nb.SetNum(NN);
	for (const TPair<uint64, int32>& P : Adj)
	{
		const int32 A = (int32)(P.Key >> 32), B = (int32)(P.Key & 0xffffffffu);
		Nb[A].Add({B, P.Value}); Nb[B].Add({A, P.Value});
	}
	TMap<int32, TArray<double>> PartMasses;
	for (int32 n = 0; n < NN; ++n) PartMasses.FindOrAdd(NodePart[n]).Add(Mass[n]);
	TMap<int32, double> Median;
	for (TPair<int32, TArray<double>>& P : PartMasses) { P.Value.Sort(); Median.Add(P.Key, P.Value[P.Value.Num() / 2]); }
	const double Frac = Knob(G, TEXT("smallNodeFrac"), 0.3);
	TArray<int32> Ord;
	for (int32 n = 0; n < NN; ++n) Ord.Add(n);
	Ord.Sort([&Mass](int32 a, int32 b) { return Mass[a] < Mass[b]; });
	FUF M;
	M.Init(NN);
	TArray<double> MM = Mass;
	for (int32 n : Ord)
	{
		const int32 R = M.Find(n);
		if (R != n || MM[R] >= Frac * Median[NodePart[n]]) continue;
		int32 Best = -1, BestC = 0;
		for (const TPair<int32, int32>& E : Nb[n])
		{
			const int32 Rn = M.Find(E.Key);
			if (Rn != R && E.Value > BestC) { BestC = E.Value; Best = Rn; }
		}
		if (Best >= 0) { M.P[R] = Best; MM[Best] += MM[R]; }
	}
	TMap<int32, int32> Compact;
	int32 NF = 0;
	for (FVox& V : G.Vox)
	{
		int32& Id = Compact.FindOrAdd(M.Find(V.Node), -1);
		if (Id < 0) Id = NF++;
		V.Node = Id;
	}
	G.Nodes.SetNum(NF);
	TArray<FV> Acc1;
	Acc1.SetNumZeroed(NF);
	TArray<TStaticArray<double, 6>> Q2;
	Q2.SetNumZeroed(NF);
	for (const FVox& V : G.Vox)
	{
		FNode& N = G.Nodes[V.Node];
		const FV X = VoxCenter(G, V);
		const double m = V.Vol;
		N.Mass += m;
		Acc1[V.Node] += X * m;
		N.Part = V.Part;
		N.Src = G.Parts[V.Part].Src;
		++N.NumVox;
		N.Lo = N.Lo.ComponentMin(X - FV(0.5 * H)); N.Hi = N.Hi.ComponentMax(X + FV(0.5 * H));
		TStaticArray<double, 6>& q = Q2[V.Node];
		q[0] += m * X.X * X.X; q[1] += m * X.Y * X.Y; q[2] += m * X.Z * X.Z; q[3] += m * X.X * X.Y; q[4] += m * X.X * X.Z; q[5] += m * X.Y * X.Z;
	}
	for (int32 n = 0; n < NF; ++n)
	{
		FNode& N = G.Nodes[n];
		const double m = FMath::Max(N.Mass, 1e-9);
		N.P = Acc1[n] / m;
		const TStaticArray<double, 6>& q = Q2[n];
		double Cv[3][3];
		Cv[0][0] = q[0] / m - N.P.X * N.P.X + H * H / 12; Cv[1][1] = q[1] / m - N.P.Y * N.P.Y + H * H / 12; Cv[2][2] = q[2] / m - N.P.Z * N.P.Z + H * H / 12;
		Cv[0][1] = Cv[1][0] = q[3] / m - N.P.X * N.P.Y; Cv[0][2] = Cv[2][0] = q[4] / m - N.P.X * N.P.Z; Cv[1][2] = Cv[2][1] = q[5] / m - N.P.Y * N.P.Z;
		double Ev[3];
		FV Vec[3];
		Eigen3(Cv, Ev, Vec);
		const FPart& Pa = G.Parts[N.Part];
		const FMatK& Mt = G.Mats[G.Srcs[N.Src].Mat];
		const double Rho = Mt.Rho * 1e-6;   // kg per cm3
		// inertia (kg m2), scalar: mean of the principal moments
		N.Inertia = N.Mass * Rho * ((Ev[0] + Ev[1] + Ev[2]) * 2.0 / 3.0) * 1e-4;
		N.Mass *= Rho;   // material cm3 -> kg
		if (Mt.bAniso)
		{
			if (Ev[0] > 2.0 * Ev[1]) N.Grain = Vec[0];
			else if (Pa.Ext[0] > 1.5 * Pa.Ext[1]) N.Grain = Pa.Ax[0];
			else N.Grain = FV::ZeroVector;
		}
	}
	// source masses
	for (int32 Si = 0; Si < G.Srcs.Num(); ++Si)
	{
		if (G.Srcs[Si].MassKg <= 0) continue;
		double Sum = 0;
		for (const FNode& N : G.Nodes) if (N.Src == Si) Sum += N.Mass;
		if (Sum <= 0) continue;
		// W3 COVERAGE: a caller's member mass (wall x skin of a hollow section voxelised coarsely) may differ from the voxel
		// estimate by far more than x4: trust it within knobs massScaleMin / massScaleMax
		const double Sc = FMath::Clamp(G.Srcs[Si].MassKg / Sum, Knob(G, TEXT("massScaleMin"), 0.02), Knob(G, TEXT("massScaleMax"), 50.0));
		for (FNode& N : G.Nodes) if (N.Src == Si) { N.Mass *= Sc; N.Inertia *= Sc; }
	}
}

// ─── bonds ───────────────────────────────────────────────────────────────────────────────────────────────────────
struct FRawSample { FVector3f P; FVector3f N; float W; };
struct FBondAcc { TArray<FRawSample> S; bool bJoint = false; };

static void UpdateSection(FBond& B)
{
	double A = 0, Cy = 0, Cz = 0, Self = 0;
	for (const FSample& S : B.S) if (S.W > 0) { A += S.W; Cy += S.W * S.Y; Cz += S.W * S.Z; Self += S.W * S.W / 12.0; }
	B.Area = A;
	B.Ext.Reset();
	if (A <= B.SeverFrac * FMath::Max(B.A0, 1e-6) || A < 1e-5) { B.Area = 0; B.bSevered = true; return; }
	Cy /= A; Cz /= A;
	double Syy = 0, Szz = 0, Syz = 0;
	for (const FSample& S : B.S)
		if (S.W > 0) { const double y = S.Y - Cy, z = S.Z - Cz; Syy += S.W * y * y; Szz += S.W * z * z; Syz += S.W * y * z; }
	// principal axes of the 2x2 covariance
	const double Phi = 0.5 * FMath::Atan2(2 * Syz, Syy - Szz);
	const FVector2D E1(FMath::Cos(Phi), FMath::Sin(Phi)), E2(-E1.Y, E1.X);
	double L1 = 0, L2 = 0;   // sum W y'^2, sum W z'^2
	for (const FSample& S : B.S)
		if (S.W > 0)
		{
			const FVector2D d(S.Y - Cy, S.Z - Cz);
			const double y = FVector2D::DotProduct(d, E1), z = FVector2D::DotProduct(d, E2);
			L1 += S.W * y * y; L2 += S.W * z * z;
		}
	B.C = B.C0 + B.T1 * Cy + B.T2 * Cz;
	B.P1 = (B.T1 * E1.X + B.T2 * E1.Y).GetSafeNormal();
	B.P2 = FV::CrossProduct(B.N, B.P1).GetSafeNormal();
	B.I1 = L2 + Self;        // about P1: integral of z'^2
	B.I2 = L1 + Self;        // about P2: integral of y'^2
	const double Ip = B.I1 + B.I2;
	B.J = FMath::Min(Ip, A * A * A * A / (4 * PI * PI * FMath::Max(Ip, 1e-12)));
	B.Rmax = 0;
	TArray<FVector2D> Pts;
	Pts.Reserve(B.S.Num());
	for (const FSample& S : B.S)
		if (S.W > 0)
		{
			const FVector2D d(S.Y - Cy, S.Z - Cz);
			const FVector2D q(FVector2D::DotProduct(d, E1), FVector2D::DotProduct(d, E2));
			Pts.Add(q);
			B.Rmax = FMath::Max(B.Rmax, q.Size() + 0.5 * FMath::Sqrt(S.W));
		}
	const double Half = 0.5 * FMath::Sqrt(B.A0 / FMath::Max(1, B.S.Num()));
	for (int32 k = 0; k < 16; ++k)
	{
		const FVector2D D(FMath::Cos(k * PI / 8), FMath::Sin(k * PI / 8));
		double Best = -1e30;
		FVector2D BP(0, 0);
		for (const FVector2D& q : Pts) { const double s = FVector2D::DotProduct(q, D); if (s > Best) { Best = s; BP = q; } }
		const FVector2D X = BP + D * Half;
		bool bDup = false;
		for (const FVector2D& E : B.Ext) bDup |= FVector2D::DistSquared(E, X) < 1e-6;
		if (!bDup) B.Ext.Add(X);
	}
}

static void UpdateMechanics(FGraph& G, FBond& B)
{
	const FMatK& Ma = G.Mats[B.MatA];
	const FMatK& Mb = G.Mats[B.MatB];
	const FMatK& M = (Ma.Ft <= Mb.Ft) ? Ma : Mb;
	const double CosT = B.Grain.IsNearlyZero() ? 1.0 : FMath::Abs(FV::DotProduct(B.N, B.Grain));
	double Ft = Hankinson(M.Ft, M.Ftp, CosT), Fc = Hankinson(M.Fc, M.Fcp, CosT), Fv = M.Fv;
	double E = Hankinson(M.E, M.Ep, CosT), Gm = M.Gm;
	double Kf = 1;
	if (B.bJoint)
	{
		Ft *= FMath::Min(Ma.JT, Mb.JT); Fv *= FMath::Min(Ma.JV, Mb.JV); Fc *= FMath::Min(Ma.JC, Mb.JC);
		Kf = FMath::Min(Ma.JK, Mb.JK);
		E = FMath::Min(Hankinson(Ma.E, Ma.Ep, CosT), Hankinson(Mb.E, Mb.Ep, CosT));
		Gm = FMath::Min(Ma.Gm, Mb.Gm);
	}
	const double F = B.Knock * B.Boost;
	B.Ftp = Ft * F; B.Fcp = Fc * F; B.Fvp = Fv * F;
	B.Mu = FMath::Min(Ma.Mu, Mb.Mu);
	B.JointArea = FMath::Min(Ma.JointArea, Mb.JointArea);
	const double A = FMath::Max(B.Area, 1e-6) * 1e-4, h = FMath::Max(B.Hs, 0.1) * 1e-2;
	B.Kn = Kf * E * A / h;
	B.Ks = Kf * (5.0 / 6.0) * Gm * A / h;
	const double Sag = B.State == 1 ? Knob(G, TEXT("sagStiffness"), 0.08) : 1.0;
	B.Kb1 = Kf * Sag * E * FMath::Max(B.I1, 1e-9) * 1e-8 / h;
	B.Kb2 = Kf * Sag * E * FMath::Max(B.I2, 1e-9) * 1e-8 / h;
	B.Kt = Kf * Sag * Gm * FMath::Max(B.J, 1e-9) * 1e-8 / h;
}

static void FinishBond(FGraph& G, FBond& B, const FBondAcc& Acc)
{
	const FNode& NA = G.Nodes[B.A];
	const FNode& NB = G.Nodes[B.B];
	FV Sum = FV::ZeroVector;
	double Wsum = 0;
	for (const FRawSample& S : Acc.S) { Sum += FV(S.N) * S.W; Wsum += S.W; }
	B.N = Sum.Length() > 0.3 * Wsum ? Sum.GetSafeNormal() : (NB.P - NA.P).GetSafeNormal();
	if (B.N.IsNearlyZero()) B.N = FV(0, 0, 1);
	B.T1 = AnyPerp(B.N);
	B.T2 = FV::CrossProduct(B.N, B.T1);
	FV C = FV::ZeroVector;
	double Wp = 0;
	for (const FRawSample& S : Acc.S) { const double w = S.W * FMath::Max(0.0, FV::DotProduct(FV(S.N), B.N)); C += FV(S.P) * w; Wp += w; }
	if (Wp < 1e-9) { for (const FRawSample& S : Acc.S) { C += FV(S.P) * S.W; } Wp = Wsum; }
	B.C0 = C / FMath::Max(Wp, 1e-12);
	B.S.Reset();
	B.RmaxAll = 0;
	for (const FRawSample& S : Acc.S)
	{
		double w = S.W * FMath::Max(0.0, FV::DotProduct(FV(S.N), B.N));
		if (Wp < 1e-9) w = S.W;
		if (w <= 0) continue;
		const FV d = FV(S.P) - B.C0;
		FSample Q;
		Q.Y = (float)FV::DotProduct(d, B.T1); Q.Z = (float)FV::DotProduct(d, B.T2); Q.W = (float)w;
		B.S.Add(Q);
		B.RmaxAll = FMath::Max(B.RmaxAll, FMath::Sqrt(Q.Y * Q.Y + Q.Z * Q.Z) + 0.5 * FMath::Sqrt(w));
	}
	B.A0 = 0;
	for (const FSample& S : B.S) B.A0 += S.W;
	B.bJoint = Acc.bJoint;
	B.MatA = G.Srcs[NA.Src].Mat;
	B.MatB = G.Srcs[NB.Src].Mat;
	B.SeverFrac = FMath::Clamp(FMath::Max(G.Mats[B.MatA].Sever, G.Mats[B.MatB].Sever), 1e-3, 0.5);
	B.Hs = FMath::Max(FMath::Abs(FV::DotProduct(NB.P - NA.P, B.N)), G.H);
	if (!NA.Grain.IsNearlyZero() && !NB.Grain.IsNearlyZero() && NA.Part == NB.Part)
		B.Grain = (FV::DotProduct(NA.Grain, NB.Grain) >= 0 ? NA.Grain + NB.Grain : NA.Grain - NB.Grain).GetSafeNormal();
	else if (!NA.Grain.IsNearlyZero() && NA.Part == NB.Part) B.Grain = NA.Grain;
	else if (B.bJoint)
		B.Grain = FV::ZeroVector;   // joint strengths are taken as given
	else B.Grain = NB.Grain;
	UpdateSection(B);
	UpdateMechanics(G, B);
}

static void MakeBonds(FGraph& G)
{
	const double H = G.H;
	TMap<uint64, int32> PairIdx;
	TArray<FBondAcc> Acc;
	TArray<FIntPoint> Pairs;
	auto AddS = [&](int32 Na, int32 Nb, const FV& P, const FV& Nrm, double W, bool bJoint)
	{
		const int32 A = FMath::Min(Na, Nb), B = FMath::Max(Na, Nb);
		const uint64 K = ((uint64)(uint32)A << 32) | (uint32)B;
		int32* I = PairIdx.Find(K);
		if (!I) { I = &PairIdx.Add(K, Acc.AddDefaulted()); Pairs.Add(FIntPoint(A, B)); }
		FBondAcc& Ac = Acc[*I];
		Ac.S.Add({FVector3f(P), FVector3f(Na == A ? Nrm : -Nrm), (float)W});
		Ac.bJoint |= bJoint;
	};
	for (const FVox& V : G.Vox)
	{
		const bool bShellV = V.ShellT > 0;
		const FV Cv = VoxCenter(G, V);
		for (int32 o = 0; o < 13; ++o)
		{
			const FIntVector& D = GFwd[o];
			const int32 j = FindVox(G, V.X + D.X, V.Y + D.Y, V.Z + D.Z);
			const bool bFace = o < 3;
			if (j < 0)
			{
				// 1-voxel gap between two solid parts (joint contact that the voxel centres missed)
				if (!bFace || bShellV) continue;
				const int32 k = FindVox(G, V.X + 2 * D.X, V.Y + 2 * D.Y, V.Z + 2 * D.Z);
				if (k < 0 || G.Vox[k].Part == V.Part || G.Vox[k].ShellT > 0 || G.Vox[k].Node == V.Node) continue;
				AddS(V.Node, G.Vox[k].Node, Cv + FV(D) * H, FV(D), H * H, true);
				continue;
			}
			const FVox& U = G.Vox[j];
			if (U.Node == V.Node) continue;
			const bool bShellU = U.ShellT > 0;
			if (!bFace && !(bShellV && bShellU)) continue;
			const FV E = FV(D).GetSafeNormal();
			double W;
			if (!bShellV && !bShellU) W = H * H * FMath::Clamp(FMath::Min(V.Vol, U.Vol) / (H * H * H), 0.25, 1.5);
			else
			{
				double T = 1e30, Sv = 1;
				for (const FVox* X : {&V, &U})
					if (X->ShellT > 0)
					{
						T = FMath::Min(T, (double)X->ShellT);
						const double c = FMath::Abs(X->Nrm.X * E.X) + FMath::Abs(X->Nrm.Y * E.Y) + FMath::Abs(X->Nrm.Z * E.Z);
						Sv = FMath::Min(Sv, FMath::Sqrt(FMath::Max(0.05, 1 - c * c)));
					}
				W = H * FMath::Min(T, H) * Sv / FV(D).Length();
			}
			AddS(V.Node, U.Node, (Cv + VoxCenter(G, U)) * 0.5, E, W, V.Part != U.Part);
		}
	}
	G.Bonds.Reset();
	G.Bonds.Reserve(Pairs.Num());
	for (int32 i = 0; i < Pairs.Num(); ++i)
	{
		FBond B;
		B.A = Pairs[i].X; B.B = Pairs[i].Y;
		FinishBond(G, B, Acc[i]);
		if (B.Area > 0 && !B.bSevered) G.Bonds.Add(MoveTemp(B));
	}
}

static void RebuildNodeBonds(FGraph& G)
{
	G.NodeBonds.Reset();
	G.NodeBonds.SetNum(G.Nodes.Num());
	for (int32 b = 0; b < G.Bonds.Num(); ++b) { G.NodeBonds[G.Bonds[b].A].Add(b); G.NodeBonds[G.Bonds[b].B].Add(b); }
}

/** Nearest voxel (within R cells) -> node. */
static int32 NodeAt(const FGraph& G, const FV& X, int32 R = 2, double* OutDist = nullptr)
{
	const int32 ix = FMath::FloorToInt((X.X - G.O.X) / G.H), iy = FMath::FloorToInt((X.Y - G.O.Y) / G.H), iz = FMath::FloorToInt((X.Z - G.O.Z) / G.H);
	int32 Best = -1;
	double BestD = 1e30;
	const int32 I0 = FindVox(G, ix, iy, iz);
	if (I0 >= 0) { if (OutDist) *OutDist = 0; return G.Vox[I0].Node; }
	for (int32 r = 1; r <= R && Best < 0; ++r)
		for (int32 dz = -r; dz <= r; ++dz)
			for (int32 dy = -r; dy <= r; ++dy)
				for (int32 dx = -r; dx <= r; ++dx)
				{
					if (FMath::Max3(FMath::Abs(dx), FMath::Abs(dy), FMath::Abs(dz)) != r) continue;
					const int32 I = FindVox(G, ix + dx, iy + dy, iz + dz);
					if (I < 0) continue;
					const double D = FV::DistSquared(VoxCenter(G, G.Vox[I]), X);
					if (D < BestD) { BestD = D; Best = G.Vox[I].Node; }
				}
	if (OutDist) *OutDist = Best >= 0 ? FMath::Sqrt(BestD) : 1e30;
	return Best;
}

// ─── islands / anchors ───────────────────────────────────────────────────────────────────────────────────────────
/** Islands of ACTIVE nodes over intact (non-broken) bonds. Returns island count; anchored flag per island. */
static int32 ComputeIslands(FGraph& G, TArray<uint8>& Anchored, int32 SkipBond = -1)
{
	FUF U;
	U.Init(G.Nodes.Num());
	for (int32 b = 0; b < G.Bonds.Num(); ++b)
	{
		const FBond& B = G.Bonds[b];
		if (B.State == 2 || b == SkipBond || G.Nodes[B.A].State != 0 || G.Nodes[B.B].State != 0) continue;
		U.Union(B.A, B.B);
	}
	TMap<int32, int32> Id;
	int32 NI = 0;
	for (int32 n = 0; n < G.Nodes.Num(); ++n)
	{
		if (G.Nodes[n].State != 0) { G.Nodes[n].Island = -1; continue; }
		int32& I = Id.FindOrAdd(U.Find(n), -1);
		if (I < 0) I = NI++;
		G.Nodes[n].Island = I;
	}
	Anchored.Init(0, NI);
	for (const FAnchor& A : G.Anchors)
		if (G.Nodes[A.Node].State == 0) Anchored[G.Nodes[A.Node].Island] = 1;
	return NI;
}

static void MapAnchors(FGraph& G)
{
	G.Anchors.Reset();
	const double Tol = FMath::Max(2 * G.H, Knob(G, TEXT("anchorTolCm"), 3));
	const int32 R = FMath::Max(1, FMath::CeilToInt(Tol / G.H));
	for (int32 s = 0; s < G.AnchorSpecs.Num(); ++s)
	{
		const FAnchorSpec& Sp = G.AnchorSpecs[s];
		double D = 0;
		const int32 N = NodeAt(G, Sp.P, R, &D);
		if (N < 0 || D > Tol + G.H) continue;
		FAnchor A;
		A.Node = N; A.P = Sp.P; A.Mode = Sp.Mode == 0 ? 1 : Sp.Mode; A.Spec = s;
		G.Anchors.Add(A);
	}
}

/** No anchor points from the caller: the lowest material rests on the ground (up to 4 extreme points per node). */
static void AutoAnchors(FGraph& G)
{
	const FV Up = -G.Gdir;
	double Hmin = 1e30;
	for (const FVox& V : G.Vox) Hmin = FMath::Min(Hmin, FV::DotProduct(VoxCenter(G, V), Up));
	const double Tol = FMath::Max(G.H, 1.5);
	const FV E1 = AnyPerp(Up), E2 = FV::CrossProduct(Up, E1);
	TMap<int32, TStaticArray<FV, 4>> Ext;
	TMap<int32, TStaticArray<double, 4>> Best;
	for (const FVox& V : G.Vox)
	{
		const FV X = VoxCenter(G, V);
		if (FV::DotProduct(X, Up) > Hmin + Tol) continue;
		const FV Bot = X - Up * (0.5 * G.H);
		TStaticArray<double, 4>* B = Best.Find(V.Node);
		if (!B)
		{
			B = &Best.Add(V.Node);
			for (int32 k = 0; k < 4; ++k) (*B)[k] = -1e30;
			Ext.Add(V.Node);
		}
		const double Pr[4] = {FV::DotProduct(Bot, E1), -FV::DotProduct(Bot, E1), FV::DotProduct(Bot, E2), -FV::DotProduct(Bot, E2)};
		for (int32 k = 0; k < 4; ++k)
			if (Pr[k] > (*B)[k]) { (*B)[k] = Pr[k]; Ext[V.Node][k] = Bot; }
	}
	for (const TPair<int32, TStaticArray<FV, 4>>& E : Ext)
		for (int32 k = 0; k < 4; ++k)
		{
			bool bDup = false;
			for (int32 j = 0; j < k; ++j) bDup |= FV::DistSquared(E.Value[j], E.Value[k]) < 0.01;
			if (bDup) continue;
			FAnchorSpec S;
			S.P = E.Value[k]; S.Mode = 0;
			G.AnchorSpecs.Add(S);
		}
}

/** Auto anchors -> Rest or Fixed (slender object on a small footprint = set in the ground / bolted). */
static void ResolveAnchorModes(FGraph& G)
{
	const FV Up = -G.Gdir;
	const FV E1 = AnyPerp(Up), E2 = FV::CrossProduct(Up, E1);
	double Hlo = 1e30, Hhi = -1e30;
	for (const FVox& V : G.Vox) { const double h = FV::DotProduct(VoxCenter(G, V), Up); Hlo = FMath::Min(Hlo, h); Hhi = FMath::Max(Hhi, h); }
	double A1 = 1e30, B1 = -1e30, A2 = 1e30, B2 = -1e30;
	for (const FAnchor& A : G.Anchors)
	{
		const double a = FV::DotProduct(A.P, E1), b = FV::DotProduct(A.P, E2);
		A1 = FMath::Min(A1, a); B1 = FMath::Max(B1, a); A2 = FMath::Min(A2, b); B2 = FMath::Max(B2, b);
	}
	const double Foot = FMath::Max(FMath::Max(B1 - A1, B2 - A2), G.H);
	const double Aspect = Knob(G, TEXT("fixedAspect"), 2.5);
	const bool bSlender = (Hhi - Hlo + G.H) > Aspect * Foot;
	const double PostMin = Knob(G, TEXT("postMinCm"), 120.0);
	for (FAnchor& A : G.Anchors)
	{
		const FAnchorSpec& S = G.AnchorSpecs[A.Spec];
		const uint8 MatMode = G.Mats[G.Srcs[G.Nodes[A.Node].Src].Mat].AnchorMode;
		// a tall vertical slender member standing on the ground is a post set in it (shed / fence / sign posts)
		const FPart& P = G.Parts[G.Nodes[A.Node].Part];
		const bool bPost = P.Ext[0] >= PostMin && P.Ext[0] > Aspect * FMath::Max(P.Ext[1], 0.1) && FMath::Abs(FV::DotProduct(P.Ax[0], Up)) > 0.9;
		if (S.Mode != 0) A.Mode = S.Mode;
		else if (MatMode != 0) A.Mode = MatMode;
		else A.Mode = (bSlender || bPost) ? 2 : 1;
		A.bActive = true;
	}
}

// ═══════════════════════════════════════ solver ════════════════════════════════════════════════════════════════════
static void BlockPair(const FM3& Dt, const FV& P, const FV& Q, double Out[6][6])
{
	// B_P' Dt B_Q with B = [I, -[r]x]:  [[Dt, -Dt Qx], [Px Dt, -Px Dt Qx]]
	const FM3 Px = FM3::Skew(P), Qx = FM3::Skew(Q);
	const FM3 DQ = Dt * Qx, PD = Px * Dt, PDQ = Px * DQ;
	for (int32 i = 0; i < 3; ++i)
		for (int32 j = 0; j < 3; ++j)
		{
			Out[i][j] = Dt.M[i][j];
			Out[i][j + 3] = -DQ.M[i][j];
			Out[i + 3][j] = PD.M[i][j];
			Out[i + 3][j + 3] = -PDQ.M[i][j];
		}
}

static inline void AddK(FGraph& G, int32 R, int32 C, double V)
{
	if (C > R) Swap(R, C);
	G.L[G.RowPtr[R] + (C - G.First[R])] += V;
}

static void AddBlock(FGraph& G, int32 Ni, int32 Nj, const double K[6][6], double Sign)
{
	const int32 Oi = G.NodeOrder[Ni], Oj = G.NodeOrder[Nj];
	for (int32 a = 0; a < 6; ++a)
		for (int32 b = 0; b < 6; ++b)
		{
			const int32 R = 6 * Oi + a, C = 6 * Oj + b;
			if (Ni == Nj && C > R) continue;
			if (Ni != Nj && C > R) continue;     // the transposed block adds it
			AddK(G, R, C, Sign * K[a][b]);
		}
}

static void BondMatrices(const FGraph& G, const FBond& B, FM3& Dt, FM3& Dr, FV& RA, FV& RB)
{
	Dt = FM3::Frame(B.N, B.Kn, B.P1, B.Ks, B.P2, B.Ks);
	Dr = FM3::Frame(B.N, B.Kt, B.P1, B.Kb1, B.P2, B.Kb2);
	RA = (B.C - G.Nodes[B.A].P) * 0.01;
	RB = (B.C - G.Nodes[B.B].P) * 0.01;
}

static bool BondLive(const FGraph& G, const FBond& B)
{
	return B.State != 2 && G.Nodes[B.A].State == 0 && G.Nodes[B.B].State == 0 && G.NodeOrder[B.A] >= 0 && G.NodeOrder[B.B] >= 0;
}

static double AnchorK(const FGraph& G, int32 Node, bool bRot)
{
	double K = 0;
	for (int32 b : G.NodeBonds[Node])
	{
		const FBond& B = G.Bonds[b];
		if (B.State == 2) continue;
		K = FMath::Max(K, bRot ? FMath::Max(B.Kb1, B.Kb2) : B.Kn);
	}
	if (K <= 0)
	{
		const FNode& N = G.Nodes[Node];
		const FV Ext = (N.Hi - N.Lo) * 0.01;
		const double A = FMath::Max(1e-6, FMath::Max3(Ext.X * Ext.Y, Ext.Y * Ext.Z, Ext.X * Ext.Z));
		const double E = G.Mats[G.Srcs[N.Src].Mat].E;
		K = bRot ? E * A * A / 12.0 / FMath::Max(0.01, Ext.GetMax()) : E * A / FMath::Max(0.01, Ext.GetMax());
	}
	return K * Knob(G, TEXT("anchorStiffness"), 20);
}

/** Orders, assembles and factors K. false = singular dofs found (G.Singular). */
static bool Factor(FGraph& G)
{
	const double T0 = FPlatformTime::Seconds();
	const int32 NN = G.Nodes.Num();
	// node adjacency among active anchored nodes (free nodes excluded)
	G.NodeOrder.Init(-1, NN);
	TArray<int32> Deg;
	Deg.Init(0, NN);
	TArray<uint8> Use;
	Use.Init(0, NN);
	TArray<uint8> Anch;
	const int32 NI = ComputeIslands(G, Anch);
	for (int32 n = 0; n < NN; ++n) Use[n] = G.Nodes[n].State == 0 && G.Nodes[n].Island >= 0 && Anch[G.Nodes[n].Island];
	for (const FBond& B : G.Bonds)
		if (B.State != 2 && Use[B.A] && Use[B.B]) { ++Deg[B.A]; ++Deg[B.B]; }
	// reverse Cuthill-McKee
	TArray<int32> Order;
	TArray<uint8> Vis;
	Vis.Init(0, NN);
	TArray<int32> Q;
	for (;;)
	{
		int32 S = -1;
		for (int32 n = 0; n < NN; ++n) if (Use[n] && !Vis[n] && (S < 0 || Deg[n] < Deg[S])) S = n;
		if (S < 0) break;
		Q.Reset();
		Q.Add(S);
		Vis[S] = 1;
		for (int32 h = 0; h < Q.Num(); ++h)
		{
			const int32 n = Q[h];
			Order.Add(n);
			TArray<int32, TInlineAllocator<16>> Nb;
			for (int32 b : G.NodeBonds[n])
			{
				const FBond& B = G.Bonds[b];
				if (B.State == 2) continue;
				const int32 m = B.A == n ? B.B : B.A;
				if (Use[m] && !Vis[m]) { Vis[m] = 1; Nb.Add(m); }
			}
			Nb.Sort([&Deg](int32 a, int32 b) { return Deg[a] < Deg[b]; });
			Q.Append(Nb);
		}
	}
	Algo::Reverse(Order);
	for (int32 i = 0; i < Order.Num(); ++i) G.NodeOrder[Order[i]] = i;
	G.NDof = 6 * Order.Num();
	const int32 ND = G.NDof;
	G.First.SetNumUninitialized(ND);
	for (int32 i = 0; i < Order.Num(); ++i)
	{
		const int32 n = Order[i];
		int32 Mn = i;
		for (int32 b : G.NodeBonds[n])
		{
			const FBond& B = G.Bonds[b];
			if (B.State == 2) continue;
			const int32 m = B.A == n ? B.B : B.A;
			if (G.NodeOrder[m] >= 0) Mn = FMath::Min(Mn, G.NodeOrder[m]);
		}
		for (int32 d = 0; d < 6; ++d) G.First[6 * i + d] = 6 * Mn;
	}
	G.RowPtr.SetNumUninitialized(ND + 1);
	G.RowPtr[0] = 0;
	for (int32 r = 0; r < ND; ++r) G.RowPtr[r + 1] = G.RowPtr[r] + (r - G.First[r] + 1);
	G.L.Reset();
	G.L.SetNumZeroed(G.RowPtr[ND]);
	// assemble
	for (const FBond& B : G.Bonds)
	{
		if (!BondLive(G, B)) continue;
		FM3 Dt, Dr;
		FV RA, RB;
		BondMatrices(G, B, Dt, Dr, RA, RB);
		double Kaa[6][6], Kbb[6][6], Kab[6][6];
		BlockPair(Dt, RA, RA, Kaa); BlockPair(Dt, RB, RB, Kbb); BlockPair(Dt, RA, RB, Kab);
		for (int32 i = 0; i < 3; ++i)
			for (int32 j = 0; j < 3; ++j) { Kaa[i + 3][j + 3] += Dr.M[i][j]; Kbb[i + 3][j + 3] += Dr.M[i][j]; Kab[i + 3][j + 3] += Dr.M[i][j]; }
		AddBlock(G, B.A, B.A, Kaa, 1); AddBlock(G, B.B, B.B, Kbb, 1);
		// off-diagonal: K_AB = -Kab at (A rows, B cols); K_BA = K_AB'
		const int32 Oa = G.NodeOrder[B.A], Ob = G.NodeOrder[B.B];
		for (int32 a = 0; a < 6; ++a)
			for (int32 b = 0; b < 6; ++b)
			{
				if (Oa > Ob) AddK(G, 6 * Oa + a, 6 * Ob + b, -Kab[a][b]);
				else AddK(G, 6 * Ob + b, 6 * Oa + a, -Kab[a][b]);
			}
	}
	for (const FAnchor& A : G.Anchors)
	{
		if (G.NodeOrder[A.Node] < 0 || (A.Mode == 1 && !A.bActive)) continue;
		const double Ka = AnchorK(G, A.Node, false);
		const FM3 Dt = FM3::Frame(FV(1, 0, 0), Ka, FV(0, 1, 0), Ka, FV(0, 0, 1), Ka);
		double K[6][6];
		const FV R = (A.P - G.Nodes[A.Node].P) * 0.01;
		BlockPair(Dt, R, R, K);
		if (A.Mode == 2)
		{
			const double Kr = AnchorK(G, A.Node, true);
			for (int32 i = 0; i < 3; ++i) K[i + 3][i + 3] += Kr;
		}
		AddBlock(G, A.Node, A.Node, K, 1);
	}
	// LDLt (skyline, row oriented)
	G.Dg.SetNumUninitialized(ND);
	G.Singular.Reset();
	TArray<double> Orig;
	Orig.SetNumUninitialized(ND);
	for (int32 i = 0; i < ND; ++i) Orig[i] = G.L[G.RowPtr[i] + (i - G.First[i])];
	for (int32 i = 0; i < ND; ++i)
	{
		const int32 Fi = G.First[i];
		double* Ri = &G.L[G.RowPtr[i]] - Fi;        // Ri[j] = row i, column j
		for (int32 j = Fi; j < i; ++j)
		{
			const int32 Fj = G.First[j];
			const double* Rj = &G.L[G.RowPtr[j]] - Fj;
			const int32 K0 = FMath::Max(Fi, Fj);
			double S = Ri[j];
			for (int32 k = K0; k < j; ++k) S -= Ri[k] * Rj[k];
			Ri[j] = S;       // t_ij = L_ij D_j
		}
		double D = Ri[i];
		for (int32 j = Fi; j < i; ++j)
		{
			const double T = Ri[j];
			const double Lij = T / G.Dg[j];
			Ri[j] = Lij;
			D -= T * Lij;
		}
		if (!(D > 1e-10 * FMath::Abs(Orig[i])) || !FMath::IsFinite(D))
		{
			G.Singular.Add(i);
			D = FMath::Max(FMath::Abs(Orig[i]), 1.0);   // pin it and go on
		}
		G.Dg[i] = D;
		Ri[i] = 1.0;
	}
	(void)NI;
	G.FactorMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	++G.Factorizations;
	return G.Singular.Num() == 0;
}

static void SolveLDL(const FGraph& G, TArray<double>& X)
{
	const int32 ND = G.NDof;
	for (int32 i = 0; i < ND; ++i)
	{
		const int32 Fi = G.First[i];
		const double* Ri = &G.L[G.RowPtr[i]] - Fi;
		double S = X[i];
		for (int32 k = Fi; k < i; ++k) S -= Ri[k] * X[k];
		X[i] = S;
	}
	for (int32 i = 0; i < ND; ++i) X[i] /= G.Dg[i];
	for (int32 i = ND - 1; i >= 0; --i)
	{
		const int32 Fi = G.First[i];
		const double* Ri = &G.L[G.RowPtr[i]] - Fi;
		const double Xi = X[i];
		for (int32 k = Fi; k < i; ++k) X[k] -= Ri[k] * Xi;
	}
}

static inline FV DofU(const FGraph& G, const TArray<double>& U, int32 N)
{
	const int32 O = G.NodeOrder[N];
	return O < 0 || U.Num() < 6 * O + 6 ? FV::ZeroVector : FV(U[6 * O], U[6 * O + 1], U[6 * O + 2]);
}
static inline FV DofR(const FGraph& G, const TArray<double>& U, int32 N)
{
	const int32 O = G.NodeOrder[N];
	return O < 0 || U.Num() < 6 * O + 6 ? FV::ZeroVector : FV(U[6 * O + 3], U[6 * O + 4], U[6 * O + 5]);
}

static void SolveGravity(FGraph& G)
{
	G.Ug.Init(0.0, G.NDof);
	for (int32 n = 0; n < G.Nodes.Num(); ++n)
	{
		const int32 O = G.NodeOrder[n];
		if (O < 0) continue;
		const FV F = G.GAcc * G.Nodes[n].Mass;
		G.Ug[6 * O] = F.X; G.Ug[6 * O + 1] = F.Y; G.Ug[6 * O + 2] = F.Z;
	}
	SolveLDL(G, G.Ug);
}

static void BondForces(const FGraph& G, const FBond& B, const TArray<double>& U, FV& F, FV& M)
{
	if (U.Num() != G.NDof) { F = M = FV::ZeroVector; return; }
	FM3 Dt, Dr;
	FV RA, RB;
	BondMatrices(G, B, Dt, Dr, RA, RB);
	const FV UA = DofU(G, U, B.A), TA = DofR(G, U, B.A), UB = DofU(G, U, B.B), TB = DofR(G, U, B.B);
	const FV Dlt = (UB + FV::CrossProduct(TB, RB)) - (UA + FV::CrossProduct(TA, RA));
	F = Dt * Dlt;
	M = Dr * (TB - TA);
}

/** Utilisation of a section under (F, M): max of tension, compression, shear ratios. */
static double Utilisation(const FBond& B, const FV& F, const FV& M, uint8& Mode)
{
	if (B.bSevered || B.Area <= 0) { Mode = (uint8)EMode::Severed; return 1e9; }
	const double A = B.Area * 1e-4;
	const double Nf = FV::DotProduct(F, B.N);
	const double M1 = FV::DotProduct(M, B.P1), M2 = FV::DotProduct(M, B.P2), Tq = FV::DotProduct(M, B.N);
	const double I1 = FMath::Max(B.I1, 1e-9) * 1e-8, I2 = FMath::Max(B.I2, 1e-9) * 1e-8;
	double Smax = -1e30, Smin = 1e30;
	for (const FVector2D& E : B.Ext)
	{
		const double y = E.X * 0.01, z = E.Y * 0.01;
		const double S = Nf / A + M1 * z / I1 - M2 * y / I2;
		Smax = FMath::Max(Smax, S); Smin = FMath::Min(Smin, S);
	}
	if (B.Ext.Num() == 0) Smax = Smin = Nf / A;
	const double V = (F - B.N * Nf).Length();
	const double Tau = 1.5 * V / A + FMath::Abs(Tq) * B.Rmax * 0.01 / (FMath::Max(B.J, 1e-9) * 1e-8);
	if (B.bJoint)
	{
		// contact between separate parts (resting / nailed): no-tension bearing + fastener capacity + friction.
		// A joint opens partially without failing while the resultant stays inside the contact; it fails when it is
		// pulled apart, levered over (moment > compression x lever + fastener moment), sheared off or crushed.
		const FV Mb = B.P1 * M1 + B.P2 * M2;
		const double Mm = Mb.Length();
		const double Nc = FMath::Max(0.0, -Nf);
		double Lever = 0, Imm = 1e-12;
		if (Mm > 1e-12)
		{
			const FV Ax = Mb / Mm, Across = FV::CrossProduct(B.N, Ax);
			for (const FVector2D& E : B.Ext)
				Lever = FMath::Max(Lever, FMath::Abs(FV::DotProduct(B.P1 * E.X + B.P2 * E.Y, Across)) * 0.01);
			const double c1 = FV::DotProduct(Ax, B.P1), c2 = FV::DotProduct(Ax, B.P2);
			Imm = (c1 * c1 * I1 + c2 * c2 * I2);
		}
		const double Sm = Lever > 0 ? Imm / Lever : 1e-9;
		// fasteners (nails / screws) do not scale with the overlap: a board screwed flat onto a post holds with a few
		// screws, not with its whole 10 x 120 cm contact -> tension / fastener moment / fastener shear use at most JointArea
		const double Ff = FMath::Min(1.0, B.JointArea / FMath::Max(B.Area, 1e-6));
		const double Mcap = Nc * 0.85 * Lever + B.Ftp * Sm * Ff;
		const double Ub = Mm / FMath::Max(Mcap, 1e-9);
		const double Ut = Nf > 0 ? Nf / (B.Ftp * A * Ff) + Ub : 0.0;
		const double Uv = (1.5 * V) / (B.Fvp * A * Ff + 1.5 * B.Mu * Nc) + FMath::Abs(Tq) * B.Rmax * 0.01 / (FMath::Max(B.J, 1e-9) * 1e-8) / (B.Fvp * Ff);
		const double Uc = (Nc / A + (Lever > 0 ? Mm / Sm : 0.0)) / B.Fcp;
		double U = FMath::Max(Ut, Ub);
		Mode = (uint8)EMode::Tension;
		if (Uc > U) { U = Uc; Mode = (uint8)EMode::Compression; }
		if (Uv > U) { U = Uv; Mode = (uint8)EMode::Shear; }
		return U;
	}
	const double Ut = FMath::Max(0.0, Smax) / B.Ftp, Uc = FMath::Max(0.0, -Smin) / B.Fcp, Uv = Tau / B.Fvp;
	double U = Ut;
	Mode = (uint8)EMode::Tension;
	if (Uc > U) { U = Uc; Mode = (uint8)EMode::Compression; }
	if (Uv > U) { U = Uv; Mode = (uint8)EMode::Shear; }
	return U;
}

/** Compression extreme of the section under M (graph frame point). */
static FV CompressionEdge(const FBond& B, const FV& F, const FV& M)
{
	const double A = FMath::Max(B.Area, 1e-6) * 1e-4;
	const double Nf = FV::DotProduct(F, B.N);
	const double M1 = FV::DotProduct(M, B.P1), M2 = FV::DotProduct(M, B.P2);
	const double I1 = FMath::Max(B.I1, 1e-9) * 1e-8, I2 = FMath::Max(B.I2, 1e-9) * 1e-8;
	double Smin = 1e30;
	FVector2D Best(0, 0);
	for (const FVector2D& E : B.Ext)
	{
		const double S = Nf / A + M1 * E.Y * 0.01 / I1 - M2 * E.X * 0.01 / I2;
		if (S < Smin) { Smin = S; Best = E; }
	}
	return B.C + B.P1 * Best.X + B.P2 * Best.Y;
}
} // namespace StressImpl

namespace StressImpl
{
// ═══════════════════════════════════════ build pipeline ════════════════════════════════════════════════════════════
static void ChooseVoxelSize(FGraph& G)
{
	const double ShellBelow = Knob(G, TEXT("shellBelowCm"), 0.9);
	double TMin = 1e30, VSolid = 0, AShell = 0;
	FV Lo(1e30), Hi(-1e30);
	for (FPart& P : G.Parts)
	{
		if (P.bTiny) continue;
		Lo = Lo.ComponentMin(P.Min); Hi = Hi.ComponentMax(P.Max);
		const FSrc& S = G.Srcs[P.Src];
		const FMatK& M = G.Mats[S.Mat];
		P.bShell = false;
		if (S.ShellWallCm > 0) { P.bShell = true; P.ShellT = S.ShellWallCm; P.Sides = 1; }
		else if (P.Ext[2] < ShellBelow)
		{
			P.bShell = true;
			const double ClosedV = P.Area * 0.5 * P.Ext[2];
			const bool bClosed = P.Ext[2] > 0.05 && P.Vol > 0.5 * ClosedV && P.Vol < 2.0 * ClosedV;
			P.ShellT = bClosed ? P.Ext[2] : FMath::Max(0.05, M.GaugeCm);
			P.Sides = bClosed ? 2 : 1;
		}
		if (P.bShell) { AShell += P.Area / P.Sides; continue; }
		TMin = FMath::Min(TMin, P.Ext[2]);
		VSolid += (P.Vol > 0.2 * P.VolObb && P.Vol < 1.2 * P.VolObb) ? P.Vol : 0.6 * P.VolObb;
	}
	const double Hmin = Knob(G, TEXT("voxelMinCm"), 0.75), Hmax = Knob(G, TEXT("voxelMaxCm"), 12);
	const double MaxVox = FMath::Max(1000.0, Knob(G, TEXT("maxVoxels"), 60000));
	const double MaxSub = FMath::Max(1e5, Knob(G, TEXT("maxSubgridCells"), 3e6));
	double H = TMin < 1e29 ? TMin / FMath::Max(1.0, Knob(G, TEXT("voxPerThin"), 2.0)) : FMath::Sqrt(FMath::Max(AShell, 1.0) / MaxVox);
	H = FMath::Clamp(H, Hmin, Hmax);
	for (int32 Guard = 0; Guard < 60 && (VSolid / (H * H * H) + AShell / (H * H)) > MaxVox; ++Guard) H *= 1.12;
	for (const FPart& P : G.Parts)
	{
		if (P.bTiny || P.bShell) continue;
		const FV E = P.Max - P.Min + FV(2 * H);
		for (int32 Guard = 0; Guard < 60 && (E.X / H) * (E.Y / H) * (E.Z / H) > MaxSub; ++Guard) H *= 1.12;
	}
	// all solid parts together (scan cost ~ cells): many big parts must not add up to seconds
	const double MaxTotal = FMath::Max(1e6, Knob(G, TEXT("maxTotalCells"), 8e6));
	for (int32 Guard = 0; Guard < 60; ++Guard)
	{
		double Cells = 0;
		for (const FPart& P : G.Parts)
		{
			if (P.bTiny || P.bShell) continue;
			const FV E = P.Max - P.Min + FV(2 * H);
			Cells += (E.X / H) * (E.Y / H) * (E.Z / H);
		}
		if (Cells <= MaxTotal) break;
		H *= 1.12;
	}
	G.H = H;
	for (FPart& P : G.Parts)
		if (!P.bTiny && !P.bShell && P.Ext[2] < 1.25 * H) { P.bShell = true; P.ShellT = FMath::Max(P.Ext[2], 0.05); P.Sides = 2; }
	if (Lo.X > Hi.X) { Lo = Hi = FV::ZeroVector; }
	G.O = Lo - FV(2 * H);
	const FV Ext = Hi - Lo;
	G.Dim = FIntVector(FMath::CeilToInt(Ext.X / H) + 5, FMath::CeilToInt(Ext.Y / H) + 5, FMath::CeilToInt(Ext.Z / H) + 5);
}

static void ApplyHole(FGraph& G, const FDamageRec& D);

static int32 AddGlueBond(FGraph& G, int32 Na, int32 Nb, const FV& PA, const FV& PB)
{
	if (Na == Nb) return -1;
	FBondAcc Acc;
	Acc.bJoint = true;
	const FV N = (PB - PA).GetSafeNormal().IsNearlyZero() ? (G.Nodes[Nb].P - G.Nodes[Na].P).GetSafeNormal() : (PB - PA).GetSafeNormal();
	const int32 A = FMath::Min(Na, Nb), B = FMath::Max(Na, Nb);
	const FV NN = Na == A ? N : -N;
	const FV Mid = (PA + PB) * 0.5;
	const FV T1 = AnyPerp(NN), T2 = FV::CrossProduct(NN, T1);
	const double h = G.H;
	for (int32 i = -1; i <= 1; i += 2)
		for (int32 j = -1; j <= 1; j += 2)
			Acc.S.Add({FVector3f(Mid + T1 * (0.5 * h * i) + T2 * (0.5 * h * j)), FVector3f(NN), (float)(h * h)});
	FBond Bd;
	Bd.A = A; Bd.B = B;
	FinishBond(G, Bd, Acc);
	Bd.bGlue = true;
	const int32 Idx = G.Bonds.Add(Bd);
	G.NodeBonds[A].Add(Idx); G.NodeBonds[B].Add(Idx);
	return Idx;
}

static bool BuildTopology(FGraph& G)
{
	G.Parts.Reset(); G.Vox.Reset(); G.VoxMap.Reset(); G.Nodes.Reset(); G.Bonds.Reset(); G.NodeBonds.Reset();
	G.Anchors.Reset(); G.Impulses.Reset();
	G.bValid = false;
	MakeParts(G);
	int32 Use = 0;
	const FPart* Only = nullptr;
	for (const FPart& P : G.Parts) if (!P.bTiny) { ++Use; Only = &P; }
	if (Use == 0) { G.Why = TEXT("no usable mesh part"); return false; }
	const double Compact = Knob(G, TEXT("skipCompactAspect"), 2.2);
	if (Use == 1 && G.Srcs.Num() == 1 && Compact > 0 && Only->Ext[0] < Compact * FMath::Max(Only->Ext[2], 0.1) && Only->Vol > 0.3 * Only->VolObb)
	{
		// one compact solid (boulder, block, barrier): no members, nothing can be carried or shot away
		G.Why = TEXT("compact solid block: no structure");
		G.bSkipped = true;
		return false;
	}
	ChooseVoxelSize(G);
	for (int32 i = 0; i < G.Parts.Num(); ++i)
		if (!G.Parts[i].bTiny && !G.Parts[i].bShell) ScanSolidPart(G, i);
	double ShellArea = 0;
	for (const FPart& P : G.Parts) if (!P.bTiny && P.bShell) ShellArea += P.Area;
	double Spacing = 0.6 * G.H;
	const double MaxS = FMath::Max(1e4, Knob(G, TEXT("maxShellSamples"), 3e5));
	if (ShellArea / (Spacing * Spacing) > MaxS) Spacing = FMath::Sqrt(ShellArea / MaxS);
	for (int32 i = 0; i < G.Parts.Num(); ++i)
		if (!G.Parts[i].bTiny && G.Parts[i].bShell) ScanShellPart(G, i, Spacing);
	// drop empty voxels
	{
		TArray<FVox> Keep;
		Keep.Reserve(G.Vox.Num());
		for (const FVox& V : G.Vox) if (V.Vol > 0) Keep.Add(V);
		G.Vox = MoveTemp(Keep);
		G.VoxMap.Reset();
		G.VoxMap.Reserve(G.Vox.Num());
		for (int32 i = 0; i < G.Vox.Num(); ++i) G.VoxMap.Add(Key(G, G.Vox[i].X, G.Vox[i].Y, G.Vox[i].Z), i);
	}
	if (G.Vox.Num() == 0) { G.Why = TEXT("voxelization empty"); return false; }
	MakeNodes(G);
	MakeBonds(G);
	RebuildNodeBonds(G);
	if (G.AnchorSpecs.Num() == 0 && G.bInitial) AutoAnchors(G);
	MapAnchors(G);
	if (G.bInitial)
	{
		// the object also rests wherever its lowest material sits on the caller's ground level: a trace grid under the
		// bounding box mostly misses the material (between the legs) or finds only one point (a floor slab)
		const FV Up = -G.Gdir;
		double Hmin = 1e30, Alo = 1e30;
		for (const FVox& V : G.Vox) Hmin = FMath::Min(Hmin, FV::DotProduct(VoxCenter(G, V), Up) - 0.5 * G.H);
		for (const FAnchor& A : G.Anchors) Alo = FMath::Min(Alo, FV::DotProduct(A.P, Up));
		const double Tol = Knob(G, TEXT("anchorTolCm"), 3.0) + 2 * G.H;
		bool bExplicit = false;   // the caller stated how its anchors hold (wall mount, bolts): it knows the supports
		for (const FAnchorSpec& Sp : G.AnchorSpecs) bExplicit |= Sp.Mode != 0 && !Sp.bVirtual;
		if (!bExplicit && (G.Anchors.Num() == 0 || FMath::Abs(Hmin - Alo) <= Tol))
		{
			const int32 Before = G.AnchorSpecs.Num();
			AutoAnchors(G);
			if (G.AnchorSpecs.Num() > Before) MapAnchors(G);
		}
	}
	ResolveAnchorModes(G);
	for (const FAnchor& A : G.Anchors) G.AnchorSpecs[A.Spec].Mode = A.Mode;   // keep the resolved mode (rebuilds)
	for (const FGlue& Gl : G.Glue)
	{
		const int32 Na = NodeAt(G, Gl.PA, 2), Nb = NodeAt(G, Gl.PB, 2);
		if (Na >= 0 && Nb >= 0 && Na != Nb) AddGlueBond(G, Na, Nb, Gl.PA, Gl.PB);
	}
	for (const FDamageRec& D : G.Damage) ApplyHole(G, D);
	for (FNode& N : G.Nodes) { N.AppliedU = N.AppliedR = N.SagU = N.SagR = FV::ZeroVector; }
	G.bTopoDirty = G.bDirtyK = G.bDirtyLoad = G.bPendingEval = true;
	G.bValid = true;
	return true;
}

static double IslandMass(const FGraph& G, int32 Island)
{
	double M = 0;
	for (const FNode& N : G.Nodes) if (N.State == 0 && N.Island == Island) M += N.Mass;
	return M;
}

/** Resting island stable? (CoM inside the support polygon of its active resting anchors, minus a tilt margin). */
static bool IslandStable(const FGraph& G, int32 Island, FV* OutTipAxis = nullptr)
{
	const FV Up = -G.Gdir;
	const FV E1 = AnyPerp(Up), E2 = FV::CrossProduct(Up, E1);
	TArray<FVector2D> Pts;
	double Hlo = 1e30;
	for (const FAnchor& A : G.Anchors)
	{
		if (G.Nodes[A.Node].State != 0 || G.Nodes[A.Node].Island != Island) continue;
		if (A.Mode == 2) return true;
		if (!A.bActive) continue;
		Pts.Add(FVector2D(FV::DotProduct(A.P, E1), FV::DotProduct(A.P, E2)));
		Hlo = FMath::Min(Hlo, FV::DotProduct(A.P, Up));
	}
	if (Pts.Num() == 0) return false;
	FV Com = FV::ZeroVector;
	double M = 0;
	for (const FNode& N : G.Nodes) if (N.State == 0 && N.Island == Island) { Com += N.P * N.Mass; M += N.Mass; }
	if (M <= 0) return true;
	Com /= M;
	const FVector2D C(FV::DotProduct(Com, E1), FV::DotProduct(Com, E2));
	const double Hc = FMath::Max(0.0, FV::DotProduct(Com, Up) - Hlo);
	const double Need = FMath::Max(Knob(G, TEXT("stabilityMarginCm"), 1.0), Hc * FMath::Tan(FMath::DegreesToRadians(Knob(G, TEXT("toppleTiltDeg"), 4.0))));
	// convex hull (monotone chain)
	Pts.Sort([](const FVector2D& A, const FVector2D& B) { return A.X != B.X ? A.X < B.X : A.Y < B.Y; });
	TArray<FVector2D> Hull;
	auto Cross = [](const FVector2D& O, const FVector2D& A, const FVector2D& B) { return (A.X - O.X) * (B.Y - O.Y) - (A.Y - O.Y) * (B.X - O.X); };
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const int32 Start = Hull.Num();
		for (int32 k = 0; k < Pts.Num(); ++k)
		{
			const FVector2D& P = Pass == 0 ? Pts[k] : Pts[Pts.Num() - 1 - k];
			while (Hull.Num() >= Start + 2 && Cross(Hull[Hull.Num() - 2], Hull.Last(), P) <= 1e-9) Hull.Pop();
			Hull.Add(P);
		}
		Hull.Pop();
	}
	double Margin;
	FVector2D TipDir(1, 0);
	if (Hull.Num() < 3)
	{
		// point / segment support: negative distance
		double Best = 1e30;
		for (int32 i = 0; i < FMath::Max(1, Hull.Num()); ++i)
		{
			const FVector2D A = Hull.Num() ? Hull[i] : Pts[0], B = Hull.Num() ? Hull[(i + 1) % Hull.Num()] : Pts[0];
			const FVector2D AB = B - A;
			const double t = AB.SizeSquared() > 1e-12 ? FMath::Clamp(FVector2D::DotProduct(C - A, AB) / AB.SizeSquared(), 0.0, 1.0) : 0.0;
			const double D = (C - (A + AB * t)).Size();
			if (D < Best) { Best = D; TipDir = AB.SizeSquared() > 1e-12 ? AB.GetSafeNormal() : FVector2D(1, 0); }
		}
		Margin = -Best;
	}
	else
	{
		Margin = 1e30;
		for (int32 i = 0; i < Hull.Num(); ++i)
		{
			const FVector2D A = Hull[i], B = Hull[(i + 1) % Hull.Num()];
			const FVector2D AB = (B - A).GetSafeNormal();
			const double D = AB.X * (C.Y - A.Y) - AB.Y * (C.X - A.X);   // > 0 inside (CCW hull)
			if (D < Margin) { Margin = D; TipDir = AB; }
		}
	}
	if (OutTipAxis) *OutTipAxis = (E1 * TipDir.X + E2 * TipDir.Y).GetSafeNormal();
	return Margin >= Need;
}

static void SetPlane(const FGraph& G, FFailure& F, int32 Si, const FV& P, const FV& N)
{
	const FTransform& X = G.Srcs[Si].ToMain;
	F.SourceId = G.Srcs[Si].Id;
	F.PlanePointLocal = X.InverseTransformPosition(P);
	F.PlaneNormalLocal = X.InverseTransformVectorNoScale(N).GetSafeNormal();
}

/** Marks the island's nodes free (fell / released); fills mass + sources. */
static double MarkFree(FGraph& G, int32 Island, int32 Tag, int32& OutMainSrc, TArray<int32>& OutOther)
{
	TMap<int32, double> SrcMass;
	double M = 0;
	for (FNode& N : G.Nodes)
		if (N.State == 0 && N.Island == Island) { N.State = 1; N.FreeTag = Tag; M += N.Mass; SrcMass.FindOrAdd(N.Src) += N.Mass; }
	OutMainSrc = 0;
	double Best = -1;
	for (const TPair<int32, double>& P : SrcMass) if (P.Value > Best) { Best = P.Value; OutMainSrc = P.Key; }
	OutOther.Reset();
	for (const TPair<int32, double>& P : SrcMass) if (P.Key != OutMainSrc) OutOther.Add(G.Srcs[P.Key].Id);
	G.bTopoDirty = G.bDirtyK = true;
	return M;
}

static bool PinIfSeen(FGraph& G, int32 Island)
{
	FV Com = FV::ZeroVector;
	double M = 0;
	int32 Heavy = -1;
	for (int32 n = 0; n < G.Nodes.Num(); ++n)
	{
		const FNode& N = G.Nodes[n];
		if (N.State != 0 || N.Island != Island) continue;
		Com += N.P * N.Mass; M += N.Mass;
		if (Heavy < 0 || N.Mass > G.Nodes[Heavy].Mass) Heavy = n;
	}
	if (M <= 0 || Heavy < 0) return false;
	Com /= M;
	const uint64 Sig = ((uint64)(uint16)FMath::RoundToInt(Com.X / 3.0) << 48) ^ ((uint64)(uint16)FMath::RoundToInt(Com.Y / 3.0) << 32) ^
	                   ((uint64)(uint16)FMath::RoundToInt(Com.Z / 3.0) << 16) ^ (uint64)(uint16)FMath::RoundToInt(M * 20.0);
	if (!G.Released.Contains(Sig))
	{
		G.Released.Add(Sig);
		return false;
	}
	// the same island was released before and is still in the mesh: keep it where it is (pinned)
	FAnchorSpec S;
	S.P = G.Nodes[Heavy].P; S.Mode = 2; S.bVirtual = true;
	G.AnchorSpecs.Add(S);
	FAnchor A;
	A.Node = Heavy; A.P = S.P; A.Mode = 2; A.Spec = G.AnchorSpecs.Num() - 1;
	G.Anchors.Add(A);
	G.bTopoDirty = G.bDirtyK = true;
	return true;
}

static void ReleaseIsland(FGraph& G, int32 Island, TArray<FFailure>& Out, EMode Mode)
{
	if (PinIfSeen(G, Island)) return;
	FV Tip = FV(1, 0, 0);
	if (Mode == EMode::Topple) IslandStable(G, Island, &Tip);
	FV Com = FV::ZeroVector;
	double M0 = 0;
	for (const FNode& N : G.Nodes) if (N.State == 0 && N.Island == Island) { Com += N.P * N.Mass; M0 += N.Mass; }
	if (M0 > 0) Com /= M0;
	FFailure F;
	F.bRelease = true;
	F.Mode = (uint8)Mode;
	F.Island = G.NextFreeTag++;
	int32 Si = 0;
	F.DetachedMassKg = MarkFree(G, Island, F.Island, Si, F.OtherSources);
	SetPlane(G, F, Si, Com, -G.Gdir);
	F.HingeAxisLocal = G.Srcs[Si].ToMain.InverseTransformVectorNoScale(Tip);
	F.HingePointLocal = F.PlanePointLocal;
	F.Overstress = 1.0;
	G.bReleased = true;
	Out.Add(F);
}

static void BreakBond(FGraph& G, int32 b, TArray<FFailure>& Out)
{
	FBond& B = G.Bonds[b];
	B.State = 2;
	TArray<uint8> Anch;
	ComputeIslands(G, Anch);
	const int32 Ia = G.Nodes[B.A].Island, Ib = G.Nodes[B.B].Island;
	FFailure F;
	F.Overstress = B.Util;
	F.Mode = B.Mode;
	F.BondId = b;
	F.bJoint = B.bJoint;
	FV N = B.N;
	int32 Plus = B.B;
	if (Ia >= 0 && Ib >= 0 && Ia != Ib)
	{
		const bool bFa = !Anch[Ia], bFb = !Anch[Ib];
		if (bFb || (!bFa && IslandMass(G, Ib) <= IslandMass(G, Ia))) Plus = B.B;
		else { Plus = B.A; N = -N; }
		const int32 PIsl = G.Nodes[Plus].Island;
		if (!Anch[PIsl])
		{
			F.bDetached = true;
			F.Island = G.NextFreeTag++;
			int32 Main = 0;
			F.DetachedMassKg = MarkFree(G, PIsl, F.Island, Main, F.OtherSources);
			// the cut is in the failing member's mesh; other meshes of the island follow whole
			const int32 SrcPlus = G.Nodes[Plus].Src;
			F.OtherSources.Remove(G.Srcs[SrcPlus].Id);
			if (Main != SrcPlus) F.OtherSources.AddUnique(G.Srcs[Main].Id);
		}
	}
	B.PlusNode = Plus;
	F.CutRadiusCm = B.RmaxAll + G.H;
	SetPlane(G, F, G.Nodes[Plus].Src, B.Area > 0 ? B.C : B.C0, N);
	F.HingePointLocal = F.PlanePointLocal;
	Out.Add(F);
	G.bTopoDirty = G.bDirtyK = true;
}

static bool UpdateRestAnchors(FGraph& G)
{
	const FV Up = -G.Gdir;
	bool bChanged = false;
	double W = 0;
	for (const FNode& N : G.Nodes) if (N.State == 0) W += N.Mass * 9.8;
	const double Tol = FMath::Max(1e-3, 1e-5 * W);
	for (FAnchor& A : G.Anchors)
	{
		if (A.Mode != 1 || G.NodeOrder[A.Node] < 0) continue;
		const FV R = (A.P - G.Nodes[A.Node].P) * 0.01;
		const FV D = DofU(G, G.Ug, A.Node) + FV::CrossProduct(DofR(G, G.Ug, A.Node), R);
		const double Dn = FV::DotProduct(D, Up);
		if (A.bActive)
		{
			A.Fn = -AnchorK(G, A.Node, false) * Dn;
			if (A.Fn < -Tol) { A.bActive = false; bChanged = true; }
		}
		else if (Dn < -1e-7) { A.bActive = true; bChanged = true; }
	}
	return bChanged;
}

/** Glue / pin parts that float in the authored state, fix resting supports that cannot hold it, boost overstressed bonds. */
static void InitialChecks(FGraph& G)
{
	for (int32 Pass = 0; Pass < 8; ++Pass)
	{
		TArray<uint8> Anch;
		const int32 NI = ComputeIslands(G, Anch);
		int32 Free = -1;
		for (int32 i = 0; i < NI && Free < 0; ++i) if (!Anch[i]) Free = i;
		if (Free < 0) break;
		// nearest node of another island
		const double Gap = Knob(G, TEXT("attachGapCm"), 6.0);
		int32 BA = -1, BB = -1;
		double BestD = 1e30;
		for (int32 a = 0; a < G.Nodes.Num(); ++a)
		{
			if (G.Nodes[a].Island != Free) continue;
			for (int32 c = 0; c < G.Nodes.Num(); ++c)
			{
				if (G.Nodes[c].Island == Free || G.Nodes[c].Island < 0) continue;
				const FV D = (G.Nodes[a].Lo - G.Nodes[c].Hi).ComponentMax(G.Nodes[c].Lo - G.Nodes[a].Hi).ComponentMax(FV::ZeroVector);
				const double d = D.Length() - (Anch[G.Nodes[c].Island] ? 0.5 : 0.0);
				if (d < BestD) { BestD = d; BA = a; BB = c; }
			}
		}
		if (BA >= 0 && BestD <= Gap)
		{
			FV PA = G.Nodes[BA].P, PB = G.Nodes[BB].P;
			// closest voxel pair between the two nodes
			double Bd = 1e30;
			TArray<FV> XA, XB;
			for (const FVox& V : G.Vox)
			{
				if (V.Node == BA) XA.Add(VoxCenter(G, V));
				else if (V.Node == BB) XB.Add(VoxCenter(G, V));
			}
			const int32 StepA = FMath::Max(1, XA.Num() / 400), StepB = FMath::Max(1, XB.Num() / 400);
			for (int32 i = 0; i < XA.Num(); i += StepA)
				for (int32 j = 0; j < XB.Num(); j += StepB)
				{
					const double d = FV::DistSquared(XA[i], XB[j]);
					if (d < Bd) { Bd = d; PA = XA[i]; PB = XB[j]; }
				}
			G.Glue.Add({PA, PB});
			AddGlueBond(G, BA, BB, PA, PB);
		}
		else
		{
			int32 Heavy = -1;
			for (int32 a = 0; a < G.Nodes.Num(); ++a)
				if (G.Nodes[a].Island == Free && (Heavy < 0 || G.Nodes[a].Mass > G.Nodes[Heavy].Mass)) Heavy = a;
			FAnchorSpec S;
			S.P = G.Nodes[Heavy].P; S.Mode = 2; S.bVirtual = true;
			G.AnchorSpecs.Add(S);
			FAnchor A;
			A.Node = Heavy; A.P = S.P; A.Mode = 2; A.Spec = G.AnchorSpecs.Num() - 1;
			G.Anchors.Add(A);
		}
	}
	// unstable resting islands as authored -> they are attached: Fixed
	{
		TArray<uint8> Anch;
		const int32 NI = ComputeIslands(G, Anch);
		for (int32 i = 0; i < NI; ++i)
			if (Anch[i] && !IslandStable(G, i))
				for (FAnchor& A : G.Anchors)
					if (G.Nodes[A.Node].Island == i) { A.Mode = 2; G.AnchorSpecs[A.Spec].Mode = 2; }
	}
	// factor + active set; a mechanism as authored -> Fixed
	for (int32 Guard = 0; Guard < 10; ++Guard)
	{
		if (!Factor(G))
		{
			TArray<uint8> Anch;
			ComputeIslands(G, Anch);
			TSet<int32> Isl;
			TArray<int32> OrderNode;
			OrderNode.Init(-1, G.NDof / 6);
			for (int32 n = 0; n < G.Nodes.Num(); ++n) if (G.NodeOrder[n] >= 0) OrderNode[G.NodeOrder[n]] = n;
			for (int32 d : G.Singular) if (OrderNode[d / 6] >= 0) Isl.Add(G.Nodes[OrderNode[d / 6]].Island);
			bool bAny = false;
			for (FAnchor& A : G.Anchors)
				if (Isl.Contains(G.Nodes[A.Node].Island) && A.Mode != 2) { A.Mode = 2; A.bActive = true; G.AnchorSpecs[A.Spec].Mode = 2; bAny = true; }
			if (!bAny) break;   // singular without resting anchors: leave the pinned dofs
			continue;
		}
		SolveGravity(G);
		if (!UpdateRestAnchors(G)) break;
		TArray<uint8> Anch;
		const int32 NI = ComputeIslands(G, Anch);
		for (int32 i = 0; i < NI; ++i)
			if (Anch[i] && !IslandStable(G, i))
				for (FAnchor& A : G.Anchors)
					if (G.Nodes[A.Node].Island == i) { A.Mode = 2; A.bActive = true; G.AnchorSpecs[A.Spec].Mode = 2; }
	}
	// authored structure stands: boost bonds overstressed by self-weight
	const double Safety = FMath::Max(1.0, Knob(G, TEXT("authoredSafety"), 2.0));
	for (FBond& B : G.Bonds)
	{
		if (!BondLive(G, B)) continue;
		FV F, M;
		BondForces(G, B, G.Ug, F, M);
		uint8 Mode = 0;
		const double U = Utilisation(B, F, M, Mode);
		const FMatK& Mt = G.Mats[B.MatA];
		const double Allow = FMath::Min(1.0 / Safety, 0.9 * Mt.SagFrac);
		if (U > Allow && U < 1e8) { B.Boost = U / Allow; UpdateMechanics(G, B); }
		B.UtilS = B.Util = U / B.Boost;
	}
	G.bInitial = false;
	G.bTopoDirty = false;
	G.bDirtyK = false;
	G.bDirtyLoad = false;
}

static bool EnsureSolved(FGraph& G, TArray<FFailure>& Out)
{
	for (int32 Guard = 0; Guard < 16; ++Guard)
	{
		if (G.bTopoDirty)
		{
			TArray<uint8> Anch;
			const int32 NI = ComputeIslands(G, Anch);
			bool bRel = false;
			for (int32 i = 0; i < NI; ++i)
				if (!Anch[i]) { ReleaseIsland(G, i, Out, EMode::Unsupported); bRel = true; }
				else if (!IslandStable(G, i)) { ReleaseIsland(G, i, Out, EMode::Topple); bRel = true; }
			G.bTopoDirty = false;
			G.bDirtyK = true;
			if (bRel) { G.bTopoDirty = true; continue; }
		}
		if (G.bDirtyK)
		{
			if (!Factor(G))
			{
				TArray<int32> OrderNode;
				OrderNode.Init(-1, G.NDof / 6);
				for (int32 n = 0; n < G.Nodes.Num(); ++n) if (G.NodeOrder[n] >= 0) OrderNode[G.NodeOrder[n]] = n;
				TSet<int32> Isl;
				for (int32 d : G.Singular) if (OrderNode[d / 6] >= 0) Isl.Add(G.Nodes[OrderNode[d / 6]].Island);
				for (int32 i : Isl) ReleaseIsland(G, i, Out, EMode::Topple);
				G.bTopoDirty = true;
				continue;
			}
			G.bDirtyK = false;
			G.bDirtyLoad = true;
		}
		if (G.bDirtyLoad)
		{
			SolveGravity(G);
			G.bDirtyLoad = false;
			if (UpdateRestAnchors(G)) { G.bDirtyK = true; G.bTopoDirty = true; continue; }
		}
		break;
	}
	return G.NDof > 0;
}

static void ComputeImpulse(FGraph& G)
{
	G.bHaveImpulse = false;
	G.Omega = 0;
	if (G.Impulses.Num() == 0 || G.NDof == 0) return;
	TArray<double> F;
	F.Init(0.0, G.NDof);
	bool bAny = false;
	for (const FImpulse& I : G.Impulses)
	{
		const int32 O = G.NodeOrder.IsValidIndex(I.Node) ? G.NodeOrder[I.Node] : -1;
		if (O < 0 || G.Nodes[I.Node].State != 0) continue;
		const FV R = (I.P - G.Nodes[I.Node].P) * 0.01;
		const FV Mo = FV::CrossProduct(R, I.J);
		F[6 * O] += I.J.X; F[6 * O + 1] += I.J.Y; F[6 * O + 2] += I.J.Z;
		F[6 * O + 3] += Mo.X; F[6 * O + 4] += Mo.Y; F[6 * O + 5] += Mo.Z;
		bAny = true;
	}
	if (!bAny) return;
	G.Uj = F;
	SolveLDL(G, G.Uj);
	double Num = 0, Den = 0;
	for (int32 i = 0; i < G.NDof; ++i) Num += F[i] * G.Uj[i];
	for (int32 n = 0; n < G.Nodes.Num(); ++n)
	{
		if (G.NodeOrder[n] < 0) continue;
		Den += G.Nodes[n].Mass * DofU(G, G.Uj, n).SizeSquared() + G.Nodes[n].Inertia * DofR(G, G.Uj, n).SizeSquared();
	}
	if (Num <= 0 || Den <= 0) return;
	G.Omega = FMath::Min(FMath::Sqrt(Num / Den), Knob(G, TEXT("omegaMaxRad"), 3000.0)) * Knob(G, TEXT("impulseScale"), 0.5);
	G.bHaveImpulse = G.Omega > 0;
}

static void PlasticField(FGraph& G)
{
	TArray<double> F;
	F.Init(0.0, G.NDof);
	bool bAny = false;
	for (const FBond& B : G.Bonds)
	{
		if (B.State != 1 || !BondLive(G, B) || B.ImposedRot.IsNearlyZero()) continue;
		FM3 Dt, Dr;
		FV RA, RB;
		BondMatrices(G, B, Dt, Dr, RA, RB);
		const FV Dp = FV::CrossProduct(B.ImposedRot, (B.C - B.HingePt) * 0.01);
		const FV F0 = Dt * Dp, M0 = Dr * B.ImposedRot;
		const int32 Oa = G.NodeOrder[B.A], Ob = G.NodeOrder[B.B];
		const FV Ma = FV::CrossProduct(RA, F0) + M0, Mb = FV::CrossProduct(RB, F0) + M0;
		for (int32 k = 0; k < 3; ++k)
		{
			F[6 * Ob + k] += F0[k]; F[6 * Ob + 3 + k] += Mb[k];
			F[6 * Oa + k] -= F0[k]; F[6 * Oa + 3 + k] -= Ma[k];
		}
		bAny = true;
	}
	if (bAny) SolveLDL(G, F);
	G.Up = F;
	for (int32 n = 0; n < G.Nodes.Num(); ++n)
	{
		FNode& N = G.Nodes[n];
		if (N.State != 0) continue;
		N.SagU = bAny ? DofU(G, G.Up, n) * 100.0 : FV::ZeroVector;
		N.SagR = bAny ? DofR(G, G.Up, n) : FV::ZeroVector;
	}
}

/** Starts / grows a plastic hinge on bond b (static utilisation U in [sagFraction, 1)). */
static void Sag(FGraph& G, int32 b, double U, const FV& Fs, const FV& Ms, TArray<FFailure>& Out)
{
	FBond& B = G.Bonds[b];
	const FMatK& Mt = G.Mats[B.MatA];
	const double s = Mt.SagFrac;
	const double Deg = FMath::Max(Knob(G, TEXT("minSagDeg"), 0.75), Mt.SagMax * FMath::Clamp((U - s) / FMath::Max(1e-3, 1 - s), 0.0, 1.0));
	const bool bNew = B.State == 0;
	if (!bNew && Deg < B.SagReported + Knob(G, TEXT("sagReportDeg"), 2.0)) return;
	// rotation direction: the static elastic relative rotation (bending part)
	FV Dth = DofR(G, G.Ug, B.B) - DofR(G, G.Ug, B.A);
	Dth -= B.N * FV::DotProduct(Dth, B.N);
	if (Dth.IsNearlyZero(1e-14))
	{
		FV Mb = Ms - B.N * FV::DotProduct(Ms, B.N);
		Dth = Mb.IsNearlyZero(1e-12) ? B.P1 : Mb;
	}
	const FV Ax = Dth.GetSafeNormal();
	// a hinge acts on the member's WHOLE cross-section: the coplanar parallel bonds of the same part (the section can be
	// split into several node columns / layers) rotate together about the common compression edge
	TArray<int32> Group;
	Group.Add(b);
	const int32 PartA = G.Nodes[B.A].Part, PartB = G.Nodes[B.B].Part;
	for (int32 o = 0; o < G.Bonds.Num(); ++o)
	{
		const FBond& O = G.Bonds[o];
		if (o == b || O.State == 2 || O.bJoint != B.bJoint || !BondLive(G, O)) continue;
		if (G.Nodes[O.A].Part != PartA && G.Nodes[O.A].Part != PartB) continue;
		if (FMath::Abs(FV::DotProduct(O.N, B.N)) < 0.95 || FMath::Abs(FV::DotProduct(O.C0 - B.C0, B.N)) > 0.75 * G.H + 0.25 * B.Hs) continue;
		const FV InPlane = (O.C0 - B.C0) - B.N * FV::DotProduct(O.C0 - B.C0, B.N);
		if (InPlane.Size() > B.RmaxAll + O.RmaxAll + 2 * G.H) continue;
		Group.Add(o);
	}
	const FV Dc = FV::CrossProduct(Ax, B.N).GetSafeNormal();   // compression side of a rotation Ax (B relative to A)
	FV Cg = FV::ZeroVector;
	double Ag = 0;
	for (int32 g : Group) { const FBond& O = G.Bonds[g]; Cg += O.C * O.Area; Ag += O.Area; }
	Cg = Ag > 0 ? Cg / Ag : B.C;
	double Ext = 0;
	for (int32 g : Group)
	{
		const FBond& O = G.Bonds[g];
		for (const FVector2D& E : O.Ext) Ext = FMath::Max(Ext, FV::DotProduct(O.C + O.P1 * E.X + O.P2 * E.Y - Cg, Dc));
	}
	const FV Hinge = Cg + Dc * Ext;
	for (int32 g : Group)
	{
		FBond& O = G.Bonds[g];
		// orientation: a bond whose normal is reversed has its A / B sides swapped: its relative rotation flips
		const double Flip = FV::DotProduct(O.N, B.N) >= 0 ? 1.0 : -1.0;
		O.State = 1;
		O.SagDeg = Deg;
		O.SagReported = Deg;
		O.HingeAxis = Ax * Flip;
		O.HingePt = Hinge;
		O.ImposedRot = Ax * (Flip * FMath::DegreesToRadians(Deg));
		UpdateMechanics(G, O);
	}
	B.HingePt = Hinge;
	// which side hangs: the one that would be free without this bond, else the lighter one
	TArray<uint8> Anch;
	ComputeIslands(G, Anch, b);
	const int32 Ia = G.Nodes[B.A].Island, Ib = G.Nodes[B.B].Island;
	int32 Hang = B.B;
	if (Ia != Ib && Ia >= 0 && Ib >= 0)
	{
		if (!Anch[Ia] && Anch[Ib]) Hang = B.A;
		else if (Anch[Ia] == Anch[Ib] && IslandMass(G, Ia) < IslandMass(G, Ib)) Hang = B.A;
	}
	ComputeIslands(G, Anch);
	FFailure F;
	F.bSagOnly = true;
	F.Overstress = U;
	F.Mode = (uint8)(U >= 0 ? B.Mode : 0);
	F.BondId = b;
	F.bJoint = B.bJoint;
	F.SagAngleDeg = Deg;
	F.CutRadiusCm = B.RmaxAll + G.H;
	const int32 Si = G.Nodes[Hang].Src;
	SetPlane(G, F, Si, B.C, Hang == B.B ? B.N : -B.N);
	const FTransform& X = G.Srcs[Si].ToMain;
	F.HingeAxisLocal = X.InverseTransformVectorNoScale(Ax).GetSafeNormal();
	F.HingePointLocal = X.InverseTransformPosition(B.HingePt);
	Out.Add(F);
	G.bDirtyK = true;
	G.bSagDirty = true;
}

static void ApplyHole(FGraph& G, const FDamageRec& D)
{
	const FV Dir = D.Dir.GetSafeNormal();
	if (Dir.IsNearlyZero()) return;
	for (FBond& B : G.Bonds)
	{
		if (B.State == 2) continue;
		const FMatK& Ma = G.Mats[B.MatA];
		const FMatK& Mb = G.Mats[B.MatB];
		const double R = FMath::Max(0.2, D.R * FMath::Max(Ma.HoleScale, Mb.HoleScale));
		const FV S0 = D.Pos - Dir * (0.5 * R), S1 = D.Pos + Dir * FMath::Max(D.D, R);
		const double Slab = 0.5 * B.Hs + R;
		const double D0 = FV::DotProduct(S0 - B.C0, B.N), D1 = FV::DotProduct(S1 - B.C0, B.N);
		double Lo = 0, Hi = 1;
		if (FMath::Abs(D1 - D0) < 1e-9) { if (FMath::Abs(D0) > Slab) continue; }
		else
		{
			const double Ta = (-Slab - D0) / (D1 - D0), Tb = (Slab - D0) / (D1 - D0);
			Lo = FMath::Max(0.0, FMath::Min(Ta, Tb)); Hi = FMath::Min(1.0, FMath::Max(Ta, Tb));
			if (Lo > Hi) continue;
		}
		const FV E0 = S0 + (S1 - S0) * Lo, E1 = S0 + (S1 - S0) * Hi;
		const FVector2D A(FV::DotProduct(E0 - B.C0, B.T1), FV::DotProduct(E0 - B.C0, B.T2));
		const FVector2D Bp(FV::DotProduct(E1 - B.C0, B.T1), FV::DotProduct(E1 - B.C0, B.T2));
		const FVector2D AB = Bp - A;
		const double L2 = AB.SizeSquared();
		const double Fe = FMath::Min(Ma.HoleEntry, Mb.HoleEntry);
		const double SegLen = FMath::Max((S1 - S0).Length(), 1e-6);
		double RAt = R;
		auto Dist = [&](const FVector2D& Q)
		{
			const double t = L2 > 1e-12 ? FMath::Clamp(FVector2D::DotProduct(Q - A, AB) / L2, 0.0, 1.0) : 0.0;
			// distance along the bullet path from the entry (0.5 R before the surface) -> local hole radius
			const double Along = FMath::Clamp((Lo + (Hi - Lo) * t) * SegLen - 0.5 * R, 0.0, FMath::Max(D.D, 1e-6));
			RAt = R * (Fe + (1.0 - Fe) * FMath::Clamp(Along / FMath::Max(D.D, 1e-6), 0.0, 1.0));
			return (Q - (A + AB * t)).Size();
		};
		if (Dist(FVector2D(0, 0)) > B.RmaxAll + R) continue;
		bool bChanged = false;
		for (FSample& S : B.S)
		{
			if (S.W <= 0) continue;
			const double Side = FMath::Sqrt(S.W);
			const double d = Dist(FVector2D(S.Y, S.Z));
			const double f = FMath::Clamp((RAt + 0.5 * Side - d) / Side, 0.0, 1.0);
			if (f <= 0) continue;
			S.W = f >= 0.999 ? 0.f : (float)(S.W * (1 - f));
			bChanged = true;
		}
		if (!bChanged) continue;
		UpdateSection(B);
		B.Knock *= (1 - FMath::Max(Ma.Crack, Mb.Crack));
		UpdateMechanics(G, B);
		G.bDirtyK = true;
	}
	G.bPendingEval = true;
}

static void DoStep(FGraph& G, double Dt, int32 Iterations, TArray<FFailure>& Out)
{
	const int32 Budget = FMath::Clamp(Iterations, 1, 64);
	bool bImp = G.Impulses.Num() > 0;
	G.bOverLeft = false;
	const double T0 = FPlatformTime::Seconds();
	const double BudgetS = Knob(G, TEXT("stepBudgetMs"), 6.0) * 1e-3;
	for (int32 It = 0; It < Budget; ++It)
	{
		if (It > 0 && FPlatformTime::Seconds() - T0 > BudgetS) { G.bOverLeft = true; break; }   // continue next step
		if (!EnsureSolved(G, Out)) break;
		if (bImp && It == 0) ComputeImpulse(G);
		const bool bDyn = bImp && It == 0 && G.bHaveImpulse;
		int32 Worst = -1;
		double WorstU = 1.0;
		for (int32 b = 0; b < G.Bonds.Num(); ++b)
		{
			FBond& B = G.Bonds[b];
			if (!BondLive(G, B)) continue;
			FV Fs, Ms;
			BondForces(G, B, G.Ug, Fs, Ms);
			uint8 Mode = 0;
			const double Us = Utilisation(B, Fs, Ms, Mode);
			double U = Us;
			uint8 ModeU = Mode;
			if (bDyn)
			{
				FV Fd, Md;
				BondForces(G, B, G.Uj, Fd, Md);
				// a sub-millisecond impulse is absorbed near the impact (local crushing, damping, high modes): its
				// equivalent load fades with the distance from the nearest impact point
				double Dmin = 1e30;
				for (const FImpulse& I : G.Impulses) Dmin = FMath::Min(Dmin, FV::Dist(I.P, B.Area > 0 ? B.C : B.C0));
				const double Fade = FMath::Exp(-Dmin / FMath::Max(1.0, Knob(G, TEXT("impulseDecayCm"), 20.0)));
				Fd *= G.Omega * Fade; Md *= G.Omega * Fade;
				uint8 M1 = 0, M2 = 0;
				const double U1 = Utilisation(B, Fs + Fd, Ms + Md, M1), U2 = Utilisation(B, Fs - Fd, Ms - Md, M2);
				if (U1 > U) { U = U1; ModeU = M1; }
				if (U2 > U) { U = U2; ModeU = M2; }
			}
			B.UtilS = Us;
			B.Util = U;
			B.Mode = ModeU;
			if (U >= WorstU) { WorstU = U; Worst = b; }
		}
		if (Worst >= 0)
		{
			BreakBond(G, Worst, Out);
			if (It == Budget - 1) G.bOverLeft = true;   // re-evaluate next step
			continue;
		}
		// no break: hinges (static) and transient overload damage
		for (int32 b = 0; b < G.Bonds.Num(); ++b)
		{
			FBond& B = G.Bonds[b];
			if (!BondLive(G, B)) continue;
			const FMatK& Mt = G.Mats[B.MatA];
			if (B.UtilS >= Mt.SagFrac || (Mt.bDuctile && B.Util >= Mt.SagFrac))
			{
				FV Fs, Ms;
				BondForces(G, B, G.Ug, Fs, Ms);
				Sag(G, b, FMath::Max(B.UtilS, Mt.bDuctile ? B.Util : 0.0), Fs, Ms, Out);
			}
			else if (bDyn && B.Util >= Mt.SagFrac && Mt.Over > 0)
			{
				B.Knock *= (1 - Mt.Over * FMath::Clamp((B.Util - Mt.SagFrac) / FMath::Max(1e-3, 1 - Mt.SagFrac), 0.0, 1.0));
				UpdateMechanics(G, B);
			}
		}
		if (G.bSagDirty)
		{
			if (EnsureSolved(G, Out)) PlasticField(G);
			G.bSagDirty = false;
		}
		break;
	}
	G.Impulses.Reset();
	G.bHaveImpulse = false;
	G.bPendingEval = false;
	(void)Dt;
}

// ─── mesh side ───────────────────────────────────────────────────────────────────────────────────────────────────
static int32 FindSrc(const FGraph& G, int32 SourceId)
{
	for (int32 i = 0; i < G.Srcs.Num(); ++i) if (G.Srcs[i].Id == SourceId) return i;
	return -1;
}

static int32 NearestNode(const FGraph& G, const FV& X, int32 Src)
{
	int32 N = NodeAt(G, X, 2);
	if (N >= 0 && (Src < 0 || G.Nodes[N].Src == Src)) return N;
	double Best = 1e30;
	N = -1;
	for (int32 n = 0; n < G.Nodes.Num(); ++n)
	{
		if (Src >= 0 && G.Nodes[n].Src != Src) continue;
		const FNode& Nd = G.Nodes[n];
		const double D = (X.ComponentMax(Nd.Lo).ComponentMin(Nd.Hi) - X).SizeSquared();
		if (D < Best) { Best = D; N = n; }
	}
	return N;
}

/** Node of a surface point, with broken-bond cut planes deciding which side a point near a cut belongs to. */
static int32 ClassifyPoint(const FGraph& G, const FV& X, const FV& Nrm, int32 Src)
{
	const int32 N0 = NearestNode(G, X, Src);
	if (N0 < 0) return -1;
	const double Tol = 0.25 * G.H;
	for (int32 b : G.NodeBonds[N0])
	{
		const FBond& B = G.Bonds[b];
		if (B.State != 2) continue;
		const double d = FV::DotProduct(X - (B.Area > 0 ? B.C : B.C0), B.N);
		const FV InPlane = X - B.C0 - B.N * FV::DotProduct(X - B.C0, B.N);
		if (InPlane.Size() > B.RmaxAll + 2 * G.H) continue;
		const bool bIsA = B.A == N0;
		bool bOther;
		if (FMath::Abs(d) > Tol) bOther = bIsA ? d > 0 : d < 0;
		else bOther = bIsA ? FV::DotProduct(Nrm, B.N) < 0 : FV::DotProduct(Nrm, B.N) > 0;   // cap faces
		if (bOther) return bIsA ? B.B : B.A;
	}
	return N0;
}

static double DeformLocked(FGraph& G, int32 Si, FDynamicMesh3& Mesh)
{
	bool bAny = false;
	for (const FNode& N : G.Nodes)
		if (N.Src == Si && (!(N.SagU - N.AppliedU).IsNearlyZero(1e-5) || !(N.SagR - N.AppliedR).IsNearlyZero(1e-7))) { bAny = true; break; }
	if (!bAny) return 0;
	const FTransform& X = G.Srcs[Si].ToMain;
	const double Sig2 = 2.0 * FMath::Square(0.5 * G.Cseg);
	double MaxD = 0;
	TMap<int32, FV> VertRot;
	for (int32 v : Mesh.VertexIndicesItr())
	{
		const FV Xg = X.TransformPosition(Mesh.GetVertex(v));
		const int32 N0 = NearestNode(G, Xg, Si);
		if (N0 < 0) continue;
		FV Disp = FV::ZeroVector, Rot = FV::ZeroVector;
		double Ws = 0;
		auto Add = [&](int32 n)
		{
			const FNode& N = G.Nodes[n];
			const double w = FMath::Exp(-FV::DistSquared(Xg, N.P) / Sig2) + (n == N0 ? 1e-3 : 0.0);
			const FV dU = N.SagU - N.AppliedU, dR = N.SagR - N.AppliedR;
			Disp += (dU + FV::CrossProduct(dR, Xg - N.P)) * w;
			Rot += dR * w;
			Ws += w;
		};
		Add(N0);
		for (int32 b : G.NodeBonds[N0])
		{
			const FBond& B = G.Bonds[b];
			if (B.State == 2) continue;
			Add(B.A == N0 ? B.B : B.A);
		}
		if (Ws <= 0) continue;
		Disp /= Ws; Rot /= Ws;
		if (Disp.SizeSquared() < 1e-10) continue;
		Mesh.SetVertex(v, X.InverseTransformPosition(Xg + Disp));
		VertRot.Add(v, X.InverseTransformVectorNoScale(Rot));
		MaxD = FMath::Max(MaxD, Disp.Size());
	}
	if (Mesh.HasAttributes() && Mesh.Attributes()->PrimaryNormals())
	{
		FDynamicMeshNormalOverlay* No = Mesh.Attributes()->PrimaryNormals();
		for (int32 e : No->ElementIndicesItr())
		{
			const FV* R = VertRot.Find(No->GetParentVertex(e));
			if (!R) continue;
			const FV Nn = FV(No->GetElement(e));
			No->SetElement(e, FVector3f((Nn + FV::CrossProduct(*R, Nn)).GetSafeNormal()));
		}
	}
	for (FNode& N : G.Nodes) if (N.Src == Si) { N.AppliedU = N.SagU; N.AppliedR = N.SagR; }
	return MaxD;
}

static void RemoveTris(FDynamicMesh3& M, const TArray<int32>& Tris)
{
	for (int32 t : Tris) if (M.IsTriangle(t)) M.RemoveTriangle(t, true, false);
}
} // namespace StressImpl

namespace StressImpl { static void RegisterLive(const TSharedPtr<FGraph, ESPMode::ThreadSafe>& G); }
using namespace StressImpl;

// ═══════════════════════════════════════ public API ════════════════════════════════════════════════════════════════
FParams ResolveParams(EBRDestMat Archetype, FName MaterialId)
{
	FParams P;
	P.Archetype = Archetype;
	P.MaterialId = MaterialId;
	TMap<FName, double> K;
	CodeDefaults(Archetype, K);
	const TSharedPtr<FJsonObject>& J = Cfg();
	ApplyJson(BRData::Obj(J, TEXT("defaults")), K);
	ApplyJson(BRData::Obj(J, FString(TEXT("archetypes.")) + BRData::ArchetypeName(Archetype)), K);
	const FBRMaterialDef& Def = BRData::ResolveMaterial(MaterialId, Archetype);
	const FName Id = MaterialId.IsNone() ? Def.Id : MaterialId;
	if (!Id.IsNone()) ApplyJson(BRData::Obj(J, FString(TEXT("materials.")) + Id.ToString()), K);
	P.DensityKgM3 = Def.DensityKgM3 > 0 ? Def.DensityKgM3 : P.DensityKgM3;
	if (Def.ThicknessCm > 0 && !K.Contains(FName(TEXT("gaugeCmFixed")))) K.Add(FName(TEXT("gaugeCm")), Def.ThicknessCm);
	const double S = KV(K, TEXT("useBaseStrength"), 1) > 0.5 ? FMath::Max(0.01f, Def.Strength) : 1.0;
	for (const TCHAR* N : {TEXT("tensileMPa"), TEXT("compressiveMPa"), TEXT("shearMPa"), TEXT("tensilePerpMPa"), TEXT("compressivePerpMPa")})
		if (double* V = K.Find(FName(N))) *V *= S;
	P.TensileMPa = KV(K, TEXT("tensileMPa"), 40);
	P.CompressiveMPa = KV(K, TEXT("compressiveMPa"), 30);
	P.ShearMPa = KV(K, TEXT("shearMPa"), 6);
	P.GrainAniso = FMath::Max(1.0, P.TensileMPa / FMath::Max(1e-3, KV(K, TEXT("tensilePerpMPa"), P.TensileMPa)));
	P.SagFraction = KV(K, TEXT("sagFraction"), 0.7);
	P.Extra = MoveTemp(K);
	return P;
}

TSharedPtr<FGraph, ESPMode::ThreadSafe> Build(const FBuildInput& In)
{
	const double T0 = FPlatformTime::Seconds();
	TSharedPtr<FGraph, ESPMode::ThreadSafe> G = MakeShared<FGraph, ESPMode::ThreadSafe>();
	G->ToWorld = In.ToWorld;
	G->Gdir = In.GravityLocal.IsNearlyZero() ? FV(0, 0, -1) : In.GravityLocal.GetSafeNormal();
	G->GAcc = In.GravityLocal * 0.01;
	CodeDefaults(In.Params.Archetype, G->Knobs);
	for (const TPair<FName, double>& P : In.Params.Extra) G->Knobs.Add(P.Key, P.Value);
	auto AddSrc = [&G](const FDynamicMesh3* M, const FTransform& X, const FParams& P, double Mass, double Wall, int32 Id)
	{
		if (!M) return;
		FSrc& S = G->Srcs.AddDefaulted_GetRef();
		S.Id = Id; S.ToMain = X; S.MassKg = Mass; S.ShellWallCm = Wall;
		FParams Q = P;
		TMap<FName, double> K;
		CodeDefaults(P.Archetype, K);
		for (const TPair<FName, double>& E : P.Extra) K.Add(E.Key, E.Value);
		Q.Extra = MoveTemp(K);
		S.Mat = G->Mats.Add(MakeMat(Q));
		CopySource(S, *M, X);
	};
	AddSrc(In.Mesh, FTransform::Identity, In.Params, In.MassKg, In.ShellWallCm, 0);
	for (const FPartInput& P : In.Parts) AddSrc(P.Mesh, P.ToMain, P.Params, P.MassKg, P.ShellWallCm, P.SourceId);
	for (int32 i = 0; i < In.AnchorPointsLocal.Num(); ++i)
	{
		FAnchorSpec S;
		S.P = In.AnchorPointsLocal[i];
		S.Mode = In.AnchorModes.IsValidIndex(i) ? (uint8)FMath::Min<uint8>(In.AnchorModes[i], 2) : 0;
		G->AnchorSpecs.Add(S);
	}
	const int32 MaxA = (int32)Knob(*G, TEXT("maxAnchors"), 96);
	if (G->AnchorSpecs.Num() > MaxA)
	{
		TArray<FAnchorSpec> Keep;
		const int32 Step = FMath::CeilToInt(G->AnchorSpecs.Num() / (double)MaxA);
		for (int32 i = 0; i < G->AnchorSpecs.Num(); i += Step) Keep.Add(G->AnchorSpecs[i]);
		G->AnchorSpecs = MoveTemp(Keep);
	}
	G->bInitial = In.bAutoAnchors || G->AnchorSpecs.Num() > 0;   // false: no auto anchors (an object without any is pinned)
	if (G->Srcs.Num() && BuildTopology(*G))
	{
		G->bInitial = true;
		InitialChecks(*G);
	}
	G->BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	RegisterLive(G);
	return G;
}

void OnDamage(FGraph& G, const FVector& LocalPos, const FVector& LocalDir, double RadiusCm, double DepthCm)
{
	FScopeLock L(&G.Lock);
	if (!G.bValid || RadiusCm <= 0) return;
	FDamageRec D;
	D.Pos = LocalPos; D.Dir = LocalDir; D.R = RadiusCm; D.D = FMath::Max(0.0, DepthCm);
	G.Damage.Add(D);
	ApplyHole(G, D);
}

void AddImpulse(FGraph& G, const FVector& LocalPos, const FVector& ImpulseNs)
{
	FScopeLock L(&G.Lock);
	if (!G.bValid || ImpulseNs.IsNearlyZero()) return;
	const int32 N = NearestNode(G, LocalPos, -1);
	if (N < 0 || G.Nodes[N].State != 0) return;
	FImpulse I;
	I.Node = N; I.P = LocalPos; I.J = ImpulseNs;
	G.Impulses.Add(I);
	G.bPendingEval = true;
}

void OnMeshChanged(FGraph& G, const FDynamicMesh3& Mesh) { OnPartMeshChanged(G, 0, Mesh); }

void OnPartMeshChanged(FGraph& G, int32 SourceId, const FDynamicMesh3& Mesh)
{
	FScopeLock L(&G.Lock);
	const int32 Si = FindSrc(G, SourceId);
	if (Si < 0) return;
	CopySource(G.Srcs[Si], Mesh, G.Srcs[Si].ToMain);
	G.bRebuild = true;
}

void Step(FGraph& G, double Dt, int32 Iterations, TArray<FFailure>& Out)
{
	FScopeLock L(&G.Lock);
	const double T0 = FPlatformTime::Seconds();
	if (G.bRebuild)
	{
		G.bRebuild = false;
		G.bInitial = false;
		// keep the free state of meshes that are gone: a rebuild sees only what is left
		BuildTopology(G);
	}
	if (G.bValid) DoStep(G, Dt, Iterations, Out);
	G.LastStepMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	G.MaxStepMs = FMath::Max(G.MaxStepMs, G.LastStepMs);
	++G.Steps;
}

bool NeedsStep(const FGraph& G)
{
	FScopeLock L(&const_cast<FGraph&>(G).Lock);
	return G.bValid && (G.bRebuild || G.bPendingEval || G.bOverLeft || G.bTopoDirty || G.Impulses.Num() > 0);
}

int32 RemoveAnchors(FGraph& G, const FVector& LocalPos, double RadiusCm)
{
	FScopeLock L(&G.Lock);
	const int32 N0 = G.AnchorSpecs.Num();
	G.AnchorSpecs.RemoveAll([&](const FAnchorSpec& S) { return FV::Dist(S.P, LocalPos) <= RadiusCm; });
	const int32 Removed = N0 - G.AnchorSpecs.Num();
	if (Removed > 0)
	{
		MapAnchors(G);
		G.bTopoDirty = G.bDirtyK = G.bPendingEval = true;
	}
	return Removed;
}

bool AddAnchor(FGraph& G, const FVector& LocalPos, EAnchor Mode)
{
	FScopeLock L(&G.Lock);
	FAnchorSpec S;
	S.P = LocalPos;
	S.Mode = Mode == EAnchor::Fixed ? 2 : 1;
	G.AnchorSpecs.Add(S);
	MapAnchors(G);
	G.bTopoDirty = G.bDirtyK = G.bPendingEval = true;
	return G.Anchors.Num() > 0 && G.Anchors.Last().Spec == G.AnchorSpecs.Num() - 1;
}

FTransform SourceToMain(const FGraph& G, int32 SourceId)
{
	const int32 Si = FindSrc(G, SourceId);
	return Si >= 0 ? G.Srcs[Si].ToMain : FTransform::Identity;
}

void SetToWorld(FGraph& G, const FTransform& ToWorld)
{
	FScopeLock L(&G.Lock);
	G.ToWorld = ToWorld;
}

FTransform GetToWorld(const FGraph& G)
{
	FScopeLock L(&const_cast<FGraph&>(G).Lock);
	return G.ToWorld;
}

namespace StressImpl
{
static FCriticalSection GLiveLock;
static TArray<TWeakPtr<FGraph, ESPMode::ThreadSafe>> GLive;
static void RegisterLive(const TSharedPtr<FGraph, ESPMode::ThreadSafe>& G)
{
	FScopeLock L(&GLiveLock);
	GLive.RemoveAll([](const TWeakPtr<FGraph, ESPMode::ThreadSafe>& W) { return !W.IsValid(); });
	GLive.Add(G);
}
}

void GetLiveGraphs(TArray<TSharedPtr<FGraph, ESPMode::ThreadSafe>>& Out)
{
	FScopeLock L(&GLiveLock);
	for (const TWeakPtr<FGraph, ESPMode::ThreadSafe>& W : GLive)
		if (TSharedPtr<FGraph, ESPMode::ThreadSafe> P = W.Pin()) Out.Add(P);
}

bool DeformMesh(FGraph& G, int32 SourceId, FDynamicMesh3& Mesh)
{
	FScopeLock L(&G.Lock);
	const int32 Si = FindSrc(G, SourceId);
	return Si >= 0 && DeformLocked(G, Si, Mesh) > 0;
}

FApplyResult ApplyFailure(FGraph& G, const FFailure& F, int32 SourceId, FDynamicMesh3& Mesh, const BRMeshOps::FMaterialParams& Mat,
                          int32 InteriorMaterialID, int32 Seed)
{
	FScopeLock L(&G.Lock);
	FApplyResult R;
	const int32 Si = FindSrc(G, SourceId);
	if (Si < 0 || !G.bValid) return R;
	if (F.bSagOnly)
	{
		R.bMeshChanged = DeformLocked(G, Si, Mesh) > 0;
		return R;
	}
	const FTransform& X = G.Srcs[Si].ToMain;
	const FBond* FB = G.Bonds.IsValidIndex(F.BondId) && !F.bRelease ? &G.Bonds[F.BondId] : nullptr;
	TSet<int32> PlusTris;
	bool bMeshOpsCut = false;
	if (FB && SourceId == F.SourceId && !F.bJoint)
	{
		BRMeshOps::FResult Cut = BRMeshOps::SplitAtPlane(Mesh, Mat, FVector3d(F.PlanePointLocal), FVector3d(F.PlaneNormalLocal), InteriorMaterialID, Seed);
		if (Cut.bChanged || Cut.Pieces.Num() > 0)
		{
			bMeshOpsCut = true;
			// Pieces[0] = the +N half (classified below with the island it belongs to); further pieces are loose
			// splinters / crumbs of the break (MATERIALS): they always fall as their own small bodies
			for (int32 k = 0; k < Cut.Pieces.Num(); ++k)
			{
				const FDynamicMesh3& P = Cut.Pieces[k];
				if (k > 0)
				{
					double V = 0;
					for (int32 t : P.TriangleIndicesItr())
					{
						FV A, B, C;
						P.GetTriVertices(t, A, B, C);
						V += FV::DotProduct(A, FV::CrossProduct(B, C)) / 6.0;
					}
					R.Falling.Add(P);
					R.FallingMassKg.Add(FMath::Abs(V) * 1e-6 * Mat.DensityKgM3);
					continue;
				}
				FDynamicMeshEditor Ed(&Mesh);
				FMeshIndexMappings Map;
				Ed.AppendMesh(&P, Map);
				for (int32 t : P.TriangleIndicesItr()) PlusTris.Add(Map.GetNewTriangle(t));
			}
		}
		else
		{
			// fallback: split the edges of the failing member's triangles along the plane (no caps)
			const FV P = FV(F.PlanePointLocal), N = FV(F.PlaneNormalLocal).GetSafeNormal();
			const double Rad = F.CutRadiusCm + G.H;
			TSet<int32> Sel;
			for (int32 t : Mesh.TriangleIndicesItr())
			{
				FV A, B, C;
				Mesh.GetTriVertices(t, A, B, C);
				const double da = FV::DotProduct(A - P, N), db = FV::DotProduct(B - P, N), dc = FV::DotProduct(C - P, N);
				if (FMath::Min3(da, db, dc) > 0 || FMath::Max3(da, db, dc) < 0) continue;
				const FV M = (A + B + C) / 3.0;
				const FV InP = M - P - N * FV::DotProduct(M - P, N);
				if (InP.Size() <= Rad + FMath::Max3((A - M).Size(), (B - M).Size(), (C - M).Size())) Sel.Add(t);
			}
			if (Sel.Num())
			{
				FMeshPlaneCut PlaneCut(&Mesh, P, N);
				PlaneCut.SplitEdgesOnly(false, &Sel);
			}
		}
		R.bMeshChanged = true;
	}
	const int32 Tag = F.Island;
	if (Tag == INDEX_NONE) return R;
	TArray<int32> Fall;
	int32 Total = 0;
	for (int32 t : Mesh.TriangleIndicesItr())
	{
		++Total;
		FV A, B, C;
		Mesh.GetTriVertices(t, A, B, C);
		const FV Cg = X.TransformPosition((A + B + C) / 3.0);
		const FV Ng = X.TransformVectorNoScale(FV::CrossProduct(B - A, C - A).GetSafeNormal());
		int32 N = ClassifyPoint(G, Cg, Ng, Si);
		if (FB && N >= 0 && (N == FB->A || N == FB->B) && bMeshOpsCut)
		{
			const int32 Minus = FB->PlusNode == FB->A ? FB->B : FB->A;
			if (PlusTris.Contains(t)) N = FB->PlusNode;
			else if (N == FB->PlusNode && FMath::Abs(FV::DotProduct(Cg - FB->C0, FB->N)) < G.Cseg) N = Minus;
		}
		if (N >= 0 && G.Nodes[N].FreeTag == Tag) Fall.Add(t);
	}
	if (Fall.Num() == 0) return R;
	double M = 0;
	for (const FNode& N : G.Nodes) if (N.FreeTag == Tag && N.Src == Si) M += N.Mass;
	if (Fall.Num() == Total) { R.bSimulateWhole = true; return R; }
	FDynamicMesh3 Piece = Mesh;
	{
		TSet<int32> FallSet(Fall);
		TArray<int32> Keep;
		for (int32 t : Piece.TriangleIndicesItr()) if (!FallSet.Contains(t)) Keep.Add(t);
		RemoveTris(Piece, Keep);
	}
	RemoveTris(Mesh, Fall);
	Piece.CompactInPlace();
	R.Falling.Add(MoveTemp(Piece));
	R.FallingMassKg.Add(M);
	R.bMeshChanged = true;
	return R;
}

const TCHAR* ModeName(uint8 Mode)
{
	switch ((EMode)Mode)
	{
	case EMode::Tension: return TEXT("tension");
	case EMode::Compression: return TEXT("compression");
	case EMode::Shear: return TEXT("shear");
	case EMode::Severed: return TEXT("severed");
	case EMode::Unsupported: return TEXT("unsupported");
	case EMode::Topple: return TEXT("topple");
	default: return TEXT("none");
	}
}

FStats GetStats(const FGraph& G)
{
	FScopeLock L(&const_cast<FGraph&>(G).Lock);
	FStats S;
	S.bValid = G.bValid;
	S.Nodes = G.Nodes.Num();
	S.Bonds = G.Bonds.Num();
	S.Voxels = G.Vox.Num();
	S.VoxelCm = G.H;
	S.SegmentCm = G.Cseg;
	S.BuildMs = G.BuildMs; S.LastStepMs = G.LastStepMs; S.MaxStepMs = G.MaxStepMs; S.FactorMs = G.FactorMs;
	S.Steps = G.Steps; S.Factorizations = G.Factorizations;
	S.bReleased = G.bReleased;
	for (const FBond& B : G.Bonds)
	{
		if (B.State != 2 && !B.bJoint && B.A0 > 0 && G.Nodes[B.A].State == 0) S.MinSectionFrac = FMath::Min(S.MinSectionFrac, B.Area / B.A0);
		S.Joints += B.bJoint;
		S.Broken += B.State == 2;
		S.Sagging += B.State == 1;
		if (B.State != 2) S.MaxUtil = FMath::Max(S.MaxUtil, B.Util < 1e8 ? B.Util : 0.0);
	}
	for (const FAnchor& A : G.Anchors) { ++S.Anchors; S.FixedAnchors += A.Mode == 2; }
	for (const FNode& N : G.Nodes) { S.MassKg += N.Mass; S.FreeNodes += N.State != 0; }
	return S;
}

void DebugBonds(const FGraph& G, TArray<FVector>& OutA, TArray<FVector>& OutB, TArray<float>& OutUtil)
{
	FScopeLock L(&const_cast<FGraph&>(G).Lock);
	for (const FBond& B : G.Bonds)
	{
		const FV C = B.Area > 0 ? B.C : B.C0;
		const float U = B.State == 2 ? -1.f : (float)FMath::Min(B.Util, 10.0);
		OutA.Add(G.Nodes[B.A].P); OutB.Add(C); OutUtil.Add(U);
		OutA.Add(C); OutB.Add(G.Nodes[B.B].P); OutUtil.Add(U);
	}
}

FString Describe(const FGraph& G)
{
	const FStats S = GetStats(G);
	if (!S.bValid) return FString::Printf(TEXT("stress: invalid (%s)"), *G.Why);
	FScopeLock L(&const_cast<FGraph&>(G).Lock);
	int32 Worst = -1;
	for (int32 b = 0; b < G.Bonds.Num(); ++b)
		if (G.Bonds[b].State != 2 && G.Bonds[b].Util < 1e8 && (Worst < 0 || G.Bonds[b].Util > G.Bonds[Worst].Util)) Worst = b;
	FString W;
	if (Worst >= 0)
	{
		const FBond& B = G.Bonds[Worst];
		W = FString::Printf(TEXT(" worst bond %d (%s%s, %.0f%% section) u=%.3f %s at (%.1f %.1f %.1f)"), Worst, B.bJoint ? TEXT("joint") : TEXT("member"),
		                    B.State == 1 ? TEXT(", sagging") : TEXT(""), 100.0 * B.Area / FMath::Max(B.A0, 1e-9), B.Util, ModeName(B.Mode), B.C.X, B.C.Y, B.C.Z);
	}
	return FString::Printf(TEXT("stress: %d nodes, %d bonds (%d joints, %d broken, %d sagging), %d anchors (%d fixed), %d voxels @%.2f cm, segment %.1f cm, %.2f kg, free nodes %d, weakest section %.0f%%; build %.2f ms, step %.3f ms (max %.3f, factor %.3f, %d steps, %d factorizations)%s"),
	                       S.Nodes, S.Bonds, S.Joints, S.Broken, S.Sagging, S.Anchors, S.FixedAnchors, S.Voxels, S.VoxelCm, S.SegmentCm, S.MassKg,
	                       S.FreeNodes, 100.0 * S.MinSectionFrac, S.BuildMs, S.LastStepMs, S.MaxStepMs, S.FactorMs, S.Steps, S.Factorizations, *W);
}
} // namespace BRStress
