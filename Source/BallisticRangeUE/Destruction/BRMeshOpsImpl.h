// Private implementation header of BRMeshOps (MATERIALS, wave 2). Shared by BRMeshOps.cpp (dispatch + crater / tunnel /
// shatter helpers, wood / concrete / steel / soft), BRMeshOpsGlass.cpp (physics-calibrated glass), BRMeshOpsMetal.cpp
// (sheet-metal plug / petal / enlarge selector) and BRMeshOpsBreak.cpp (SplitAtPlane / TearAt / cellular break cuts).
// Everything here is pure geometry on FDynamicMesh3 + FMaterialParams: WORKER-THREAD SAFE (no UObject / registry).
// Unity builds: functions shared across files are declared here (non-static); file-local helpers carry a file prefix.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "Math/RandomStream.h"

namespace BRMeshOps
{
namespace OpsImpl
{
	using UE::Geometry::FDynamicMesh3;
	using UE::Geometry::FAxisAlignedBox3d;

	struct FCtx
	{
		FDynamicMesh3& Mesh;
		EBRDestMat Mat;
		FMaterialParams Prm;
		const FLocalHit& Hit;
		int32 Interior;
		FVector3d P, D, N, Up;
		double Cal = 0.9;          // calibre, cm
		double T = 1.0;            // effective thickness, cm
		double MassKg = 0.008;
		double SpeedMs = 0;
		FBRPenetration Pen;
		FRandomStream Rng;
		Local::FNoise Noise;
		int32 HitTri = -1;
		int32 HitMat = 0;
		double StartS = 0;
		TArray<TUniquePtr<FDynamicMesh3>> Pieces;
		TArray<FVector> Vels;
		TArray<FName> PieceMats;     // MATS wave 3: per piece data material (None = parent's)
		bool bChunkyShatter = false; // MATS round 2: BspShatter cuts across each piece's longest axis (blocky chunks, no wedges)
		bool bChanged = false;
		TSet<int32> Scope;           // candidate triangles near the hit (big meshes); empty = whole mesh
		bool bScoped = false;
		double ScopeR = 50.0;
		double Coarsen = 1.0;        // > 1 in already dense (previously damaged) regions: stops triangle growth
		TSet<int32>* Sc() { return bScoped ? &Scope : nullptr; }

		FCtx(FDynamicMesh3& InMesh, const FMaterialParams& InPrm, const FLocalHit& InHit, int32 InInterior)
			: Mesh(InMesh), Mat(InPrm.Archetype), Prm(InPrm), Hit(InHit), Interior(InInterior), Noise(1) {}

		double ElapsedMs() const;
		/** Profiling marks (logged by ApplyDamage when a hit is slow). */
		TArray<TPair<const TCHAR*, double>, TInlineAllocator<24>> Marks;
		void Mark(const TCHAR* Name) { Marks.Add(TPair<const TCHAR*, double>(Name, ElapsedMs())); }
		void AddPiece(FDynamicMesh3&& M, const FVector3d& VelCmS, double MinVolCm3 = 0.4, FName PieceMat = NAME_None);
	};

	// ── crater (height-field carve along -OutN) ──
	struct FCrater
	{
		double Radius = 1, Depth = 0.2;
		double Irregular = 0.25;   // outline / depth noise
		double Aniso = 1.0;        // major / minor axis ratio (major along MajorDir)
		FVector3d MajorDir = FVector3d::Zero();
		double Power = 2.4;        // profile exponent (higher = flatter floor, steeper wall)
		double LiftAmp = 0.0;      // rim lift outward (wood splinters / steel lip)
		bool bSkin = true;
		bool bFlatSkin = false;
		double Salt = 0;
		// wave 2
		double CellCm = 0.0;       // > 0: aggregate-cell facets on the floor (concrete / stone), cell size in cm
		double CellAmp = 0.35;     // facet height / tilt amplitude (x local depth)
		bool bGrainLift = false;   // lift as slivers parallel to MajorDir (wood exit) instead of a radial star
		/** Optional exact depth field (frame-local XY -> carve depth >= 0); replaces the radial profile. */
		TFunction<double(double X, double Y)> DepthFn;
		double RefineScale = 1.0;  // < 1: finer refinement (sharper facets)
		// out
		TArray<int32> Region, Floor;
		double VolumeCm3 = 0;
		bool bEdge = false;
	};

	void RecordHit(FCtx& C, float Value, float Radius);
	double TriRadius(const FDynamicMesh3& M, int32 T);
	FVector3d AverageNormal(FCtx& C, const FVector3d& P, const FVector3d& Hint, double Radius);
	void CarveCrater(FCtx& C, const FVector3d& Center, const FVector3d& OutNIn, FCrater& K);
	/** Shrinks a dish / damage radius until the surface within it still faces like the hit normal (a 3 cm pole or a
	 *  drum edge cannot carry a 30 cm dish; the back skin of a sheet is ignored). Bounds the refined area. */
	double FlatPatchRadius(FCtx& C, double Rd, double Rmin);
	bool Tunnel(FCtx& C, const FVector3d& EntryP, const FVector3d& ExitP, double RIn, double ROut, int32 MatID);
	bool FindExit(FCtx& C, double MaxLen, FVector3d& OutQ, FVector3d& OutN);
	void PartBoundsInfo(const FDynamicMesh3& M, const TArray<int32>& Tris, FAxisAlignedBox3d& Bx);
	void BspShatter(FCtx& C, FDynamicMesh3&& Part, const FVector3d& Focus, int32 Count, TArray<TUniquePtr<FDynamicMesh3>>& Out, double RoughAmp);
	bool ShatterPart(FCtx& C, const TArray<int32>& PartTris, bool bGlassPattern, int32 Count, double RoughAmp);
	FVector3d PieceVelocity(FCtx& C, const FDynamicMesh3& M, double Forward, double Radial, double Random, FVector3d* OutCtr = nullptr);
	void EmitChunks(FCtx& C, const FVector3d& Ctr, const FVector3d& OutN, double Radius, int32 Count, double SpeedLo, double SpeedHi, double SizeFrac);
	/** Thin wood slivers thrown out of an exit (elongated along Grain). */
	void EmitSplinters(FCtx& C, const FVector3d& Ctr, const FVector3d& OutN, const FVector3d& Grain, double Radius, int32 Count, double SpeedLo, double SpeedHi);

	// ── shell materials (plastic / rubber / fabric keep the wave-1 generator) ──
	enum class EShell : uint8 { Metal, Plastic, Rubber, Fabric };
	void ShellHit(FCtx& C, EShell Kind);

	// ── wave 2 material generators ──
	void GlassHit(FCtx& C);                 // BRMeshOpsGlass.cpp
	void MetalSheetHit(FCtx& C);            // BRMeshOpsMetal.cpp
	// ── wave 3 (MATS) ──
	void PulpHit(FCtx& C);                  // BRMeshOpsPulp.cpp: dmg.model "pulp" (melon pieces, soil clods)
	/** Round 2: brittle pieces C.Pieces[First..] become granular chunks (fracture faces refined, rounded, aggregate-bumped). */
	void GranulatePieces(FCtx& C, int32 First);
	void SoilHit(FCtx& C);                  // BRMeshOpsSoil.cpp: crater / dig in soil meshes (berms)
	/** Hydrodynamic terminal ballistics of a water-like medium over PathCm (Boom burst_fruit drag model). */
	FBRPenetration PulpPenetrate(const FMaterialParams& M, const FBRDestHit& Hit, double PathCm);

	// ── material-aware break cut (BRMeshOpsBreak.cpp) ──
	enum class EBreakStyle : uint8 { RoughPlane, Wood, Aggregate, Ductile, Brittle };
	EBreakStyle BreakStyleFor(EBRDestMat Mat);

	struct FBreakCut
	{
		FVector3d O = FVector3d::Zero();        // plane point
		FVector3d N = FVector3d::UnitZ();       // plane normal (-N side = Neg)
		FVector3d U = FVector3d::Zero();        // in-plane reference axis for the cells (wood: member width; 0 = auto)
		EBreakStyle Style = EBreakStyle::RoughPlane;
		double SizeCm = 10.0;                   // characteristic cross-section size (cell / amplitude scale)
		double BudgetMs = 20.0;
		int32 Interior = 1;
		uint32 Seed = 1;
		bool bSlivers = true;                   // wood: release splinter slivers, concrete: crumbs
		double MaxZ = 0.0;                      // > 0: every cell plane stays within |z| < MaxZ (local regions)
	};
	/** Cuts Src (closed-ish region) into Neg (-N) and Pos (+N) with a material-specific fracture surface built from
	 *  convex cells (complementary on both halves). Slivers (loose splinters / crumbs) go to OutLoose. Falls back to a
	 *  roughened plane when a cell cut fails or the budget runs out. false = the plane does not split Src. */
	bool MaterialCut(const FDynamicMesh3& Src, const FMaterialParams& Prm, const FBreakCut& Cut, FDynamicMesh3& OutNeg, FDynamicMesh3& OutPos,
	                 TArray<TUniquePtr<FDynamicMesh3>>& OutLoose, TArray<FVector3d>& OutLooseVel);
}
}
