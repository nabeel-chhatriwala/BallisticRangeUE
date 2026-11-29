// COVERAGE private: data shared by BRCoverage*.cpp (not for other areas). Worker-thread code here touches no UObject.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRCoverage.h"
#include "Destruction/BRMeshOps.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAABBTree3.h"
#include "PhysicsEngine/AggregateGeom.h"
#include <atomic>

// Features still being verified in COVERAGE's shadow are compiled only there (the shadow build sets 1); the real tree keeps
// the verified set linkable for everyone else's builds.
#ifndef BRCOV_WIP
#define BRCOV_WIP 1   // CORE (LEAD's go): COVERAGE hooks P1/P2/P3/B1 applied together with this flip
#endif

class UMaterialInterface;
class UInstancedStaticMeshComponent;

namespace BRCoverage
{
	/** Component tag the content script (and -BRCovTreeBodiesOffAtLoad) puts on the band-0 tree ISMs it switches off. */
	extern const FName TreeBodiesTag;
	// ─── mesh helpers (BRCoverageMesh.cpp) ──────────────────────────────────────────────────────────────────────────────
	/** Render LOD (first LOD with <= MaxTris; Nanite: its fallback) -> welded FDynamicMesh3 with UV0/1, normals, tangents,
	 *  MaterialID (= section material index). Game thread or worker (the CPU render arrays are immutable while loaded). */
	bool MeshFromStaticMesh(const UStaticMesh* Mesh, int32 MaxTris, UE::Geometry::FDynamicMesh3& Out, int32* OutLod = nullptr);
	/** Convex hull (<= MaxPts points, farthest-point reduction) as a convex element. Returns its volume (cm3), 0 = failed. */
	double HullOf(const TArray<FVector3d>& Pts, int32 MaxPts, FKConvexElem& Out);
	/** Leaf / needle / grass card material (bullets pass): coverage.json trees.cardBaseMaterials / cardKeywords. */
	bool IsCardMaterial(const UMaterialInterface* M);
	/** Deterministic hash -> [0, 1). */
	double Hash01(uint64 A, uint64 B = 0);
	/** Triangle normal with the (B-A)x(C-A) orientation used by BRMeshOps (outward for UE's winding). */
	FVector3d TriNormalOut(const UE::Geometry::FDynamicMesh3& M, int32 Tid);

	// ─── trees (BRCoverageTrees.cpp) ────────────────────────────────────────────────────────────────────────────────────
	enum class EPart : uint8 { Trunk, Root, Branch, Cards };

	struct FPart
	{
		EPart Kind = EPart::Branch;
		int32 Parent = INDEX_NONE;
		TArray<int32> Children;
		FVector3d Base = FVector3d::Zero(), Tip = FVector3d::Zero();   // model frame (unscaled cm)
		FVector3d Axis = FVector3d::UnitZ();
		double Length = 0.0, RadiusBase = 0.0, RadiusTip = 0.0;
		double WoodCm3 = 0.0;          // wood volume (tube estimate; trunk: profile integral)
		double CardAreaCm2 = 0.0;      // Cards part: one-sided card area
		double AttachZ = 0.0;          // height where its top-level ancestor meets the trunk (falls with a trunk cut below it)
		int32 NumTris = 0;
		FVector3d Centroid = FVector3d::Zero();
	};

	struct FTreeModel
	{
		FString Name;
		UE::Geometry::FDynamicMesh3 Mesh;     // model frame = the static mesh's local frame (unscaled cm), attributes + MaterialID
		TArray<int32> PartOfTri;              // by triangle id
		TArray<FPart> Parts;
		TArray<TArray<int32>> PartVerts;      // model vertex ids per bark part (local member frames at hits)
		TArray<uint8> CardMat;                // per MaterialID: 1 = card (bullets pass)
		int32 Trunk = INDEX_NONE;
		// trunk column profile (bins of BinCm from z = 0)
		double BinCm = 10.0, TopZ = 0.0, Height = 0.0;
		TArray<FVector2d> BinCenter;
		TArray<double> BinRadius;
		double WoodCm3 = 0.0, CardAreaCm2 = 0.0;
		int32 NumBark = 0, NumCardTris = 0;
		TUniquePtr<UE::Geometry::FDynamicMeshAABBTree3> Tree;   // over Mesh (bark filter at query time)
		bool bOk = false;
		bool bLocalOnly = false;              // Nanite mesh without a usable MeshDescription -> FX / sections only
		FString Error;
		FString SourceNote;                   // where the model geometry came from (Nanite: MeshDescription + decimation costs)
		TArray<TArray<double>> StemD;         // per StemStepCm of model height: diameters of the bark loops cut there (stems)
		double StemStepCm = 10.0;
		double WoodFloorK = 1.0;              // falling pieces' floored part volumes x this = the model's own wood total
		std::atomic<bool> bDone{false};
		std::atomic<bool> bAbort{false};      // LEAD 2026-11-29: set at Deinitialize -> queued builds never touch the (dying) mesh
		double BuildMs = 0.0;
		// conversion geometry (memory pass 2): what a converted tree / its pieces carry and render -- the bark decimated and a
		// share of the card elements (grown about their centres). Same parts as Mesh (ConvPartOfTri); empty = Mesh itself.
		UE::Geometry::FDynamicMesh3 ConvMesh;
		TArray<int32> ConvPartOfTri;
		double ConvCardAreaCm2 = 0.0;
		FString ConvNote;
		const UE::Geometry::FDynamicMesh3& GeomMesh() const { return ConvMesh.TriangleCount() > 0 ? ConvMesh : Mesh; }
		const TArray<int32>& GeomPartOfTri() const { return ConvMesh.TriangleCount() > 0 ? ConvPartOfTri : PartOfTri; }
		double GeomCardAreaCm2() const { return ConvMesh.TriangleCount() > 0 ? ConvCardAreaCm2 : CardAreaCm2; }

		bool IsCardTri(int32 Tid) const;
		/** Trunk radius / centre at model height z (unscaled). */
		double TrunkRadiusAt(double Z) const;
		FVector2d TrunkCenterAt(double Z) const;
	};
	/** The member around a point (model frame, unscaled): principal axis of the part's vertices within SearchR (oriented
	 *  base -> tip), their centre on that axis and the median distance to it. false = too few vertices. */
	bool LocalMemberAt(const FTreeModel& M, int32 Part, const FVector3d& PModel, double SearchR, FVector3d& OutCenter, FVector3d& OutAxis, double& OutRadius,
	                   double* OutFracBeyond = nullptr, FVector3d* OutCentroidBeyond = nullptr);
	/** Worker: parts / hierarchy / profile / AABB tree from Model->Mesh + Model->CardMat (+ TrunkMat flags per MaterialID). */
	void BuildTreeModel(FTreeModel& Model, const TArray<uint8>& TrunkMat);
	/** Worker, after BuildTreeModel: stem diameters per height (bark loops of a horizontal cut) + WoodFloorK. */
	void BuildStemTable(FTreeModel& Model);
	/** Worker, after BuildTreeModel: ConvMesh / ConvPartOfTri when the model is bigger than BarkTris + CardTris (bark
	 *  decimated to BarkTris, card elements kept with probability CardTris / cards and grown up to MaxLeafScale). */
	void BuildConvMesh(FTreeModel& Model, int32 BarkTris, int32 CardTris, double MaxLeafScale, double DecimateBudgetMs, double KeepRadiusCm);
	/** A branch part's wood for a falling piece: its divergence volume, at least its frustum (open bark under-reports). */
	double PartWoodFloored(const FPart& P);

	/** Cross-section of a member at one station: wood cells of a N x N raster over its disk. */
	struct FSection
	{
		static constexpr int32 N = 28;
		int32 Part = INDEX_NONE;
		int32 Station = 0;
		FVector3d Center = FVector3d::Zero();   // tree frame (scaled cm)
		FVector3d Axis = FVector3d::UnitZ(), U = FVector3d::UnitX(), V = FVector3d::UnitY();
		double Radius = 1.0;
		uint8 Cells[N * N];
		int32 Cells0 = 0;                       // intact count
		/** Removes the cells within R(t) of the bullet path A->B (tree frame) whose hole radius grows from Ra to Rb. */
		int32 Carve(const FVector3d& A, const FVector3d& B, double Ra, double Rb, double SlabHalfCm);
		/** Remaining area fraction, centroid (tree frame), bending stiffness about the axis perpendicular to Dir (in plane). */
		double AreaFrac() const;
		FVector3d Centroid() const;
		/** Section modulus (cm3) for bending that loads the fibres along InPlaneDir (unit, in the section plane), and the
		 *  compression edge (tree frame) on the +InPlaneDir side. */
		double Modulus(const FVector3d& InPlaneDir, FVector3d* OutEdge = nullptr) const;
		double AreaCm2() const;
		void Init(int32 InPart, int32 InStation, const FVector3d& C, const FVector3d& Ax, double R);
	};

	/** Immutable geometry of a converted tree / piece for bullet queries (tree frame, scaled). */
	struct FTreeSnap
	{
		UE::Geometry::FDynamicMesh3 Mesh;     // positions + triangles only
		TArray<int32> PartOfTri;
		TUniquePtr<UE::Geometry::FDynamicMeshAABBTree3> Tree;
		FBox Bounds = FBox(ForceInit);
	};

	struct FTreeWork
	{
		enum EKind : uint8 { Damage, Split } Kind = Damage;
		int32 Part = INDEX_NONE;
		BRMeshOps::FLocalHit LH;                // Damage (tree frame)
		FVector3d PlanePoint = FVector3d::Zero(), PlaneNormal = FVector3d::UnitZ();   // Split (normal toward the part that falls)
		bool bFell = false;                     // trunk severed: everything attached above falls (hinge)
		FVector HingePoint = FVector::ZeroVector, HingeAxis = FVector::RightVector;
		FVector KickCmS = FVector::ZeroVector;  // initial velocity of the separated part (tree frame)
		int32 Seed = 1;
	};

	/** A separated part of a tree (worker output) that becomes a rigid body. */
	struct FTreePieceOut
	{
		UE::Geometry::FDynamicMesh3 Base;       // tree frame (the parent's frame at the split)
		TArray<int32> BasePart;                 // part per Base triangle
		TArray<uint8> Alive;                    // per model part
		TMap<int32, TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>> Edited;
		UE::Geometry::FDynamicMesh3 Render;
		TSharedPtr<FTreeSnap, ESPMode::ThreadSafe> Snap;
		FKAggregateGeom Agg;
		double MassKg = 1.0, WoodKg = 0.0, FoliageKg = 0.0;
		FVector3d CoM = FVector3d::Zero();
		double Radius = 0.0;
		int32 RootPart = INDEX_NONE;
		bool bFell = false, bSmall = false;
		FVector HingePoint = FVector::ZeroVector, HingeAxis = FVector::RightVector;
		FVector KickCmS = FVector::ZeroVector;
		int32 ItemIdx = 0;
	};

	struct FTree
	{
		// identity: a level tree (HISM instance + its LOD-band siblings) or a free piece (simulating component)
		TWeakObjectPtr<UInstancedStaticMeshComponent> Ism;
		int32 Instance = INDEX_NONE;
		TArray<TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, int32>> Siblings;   // incl. Ism itself
		TArray<FTransform> SiblingRel;          // original instance transforms (component space)
		FTransform InstanceWorld;               // with scale (level tree)
		FVector Scale = FVector::OneVector;
		double WoodScale = 1.0;                 // calibrates the model's wood volume to the allometric biomass of its DBH
		TSharedPtr<const FTreeModel, ESPMode::ThreadSafe> Model;
		TArray<TWeakObjectPtr<UMaterialInterface>> Materials;   // slots (+ interior appended)
		int32 InteriorId = 0;
		bool bFree = false;
		bool bConverted = false;
		bool bDead = false;                     // removed (handed over / budget)
		double Born = 0.0;
		FName MatId;
		// geometry state (owned by the game thread unless a job holds it)
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Base;   // unedited alive triangles, tree frame (scaled)
		TArray<int32> BasePart;
		TArray<uint8> Alive;                    // per model part
		TMap<int32, TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>> Edited;   // part -> its own geometry
		TSharedPtr<const FTreeSnap, ESPMode::ThreadSafe> Snap;   // latest applied geometry (null: use the model)
		TMap<uint64, FSection> Sections;
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		TWeakObjectPtr<UPhysicsConstraintComponent> Hinge;
		FQuat HingeStartRot = FQuat::Identity;
		double HingeT = 0.0;
		TArray<FTreeWork> Queue;
		TSharedPtr<FTreeJob, ESPMode::ThreadSafe> Job;
		int32 Version = 0;
		double MassKg = 0.0;
		int32 RootPart = INDEX_NONE;            // free piece: the member it was cut from
		int32 Hits = 0;
		FString Name;
		// memory pass 2: lazy conversion + converted-tree budget
		TArray<FTreeWork> Deferred;             // craters of a tree still on its instance (applied if it converts later)
		double LastTouch = 0.0;                 // last hit / job / spawn (LRU)
		int64 Bytes = 0;                        // estimated memory of its converted geometry (budget)
		int32 ParentIdx = INDEX_NONE;           // free piece: the level tree it came from
		bool bTrunkCut = false;                 // level tree whose trunk was severed (its top lies as a piece): never reverted
		bool bForceConvert = false;             // br.cov.ForceConvert: convert without damage (memory tests)

		/** Tree frame -> world now (component when converted / free, else the instance without scale). */
		FTransform Frame() const;
	};

	struct FTreeJob
	{
		uint32 Gen = 0;
		int32 InVersion = 0;
		TSharedPtr<const FTreeModel, ESPMode::ThreadSafe> Model;
		FVector Scale = FVector::OneVector;
		bool bBuildBase = false;                // first job of a level tree: Base = scaled model copy
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Base;
		TArray<int32> BasePart;
		TArray<uint8> Alive;
		TMap<int32, TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>> Edited;
		TArray<FTreeWork> Items;
		BRMeshOps::FMaterialParams Params;
		int32 InteriorId = 0;
		double DensityKgM3 = 850.0, FoliageRatio = 0.06;
		double SmallPieceCm = 40.0;
		int32 HullMaxPts = 24, MaxHulls = 16;
		double RefineEdgeCm = 0.0, RefineRadiusCm = 15.0;   // split long edges near a crater's path before it is cut
		// out
		UE::Geometry::FDynamicMesh3 Render;
		bool bRender = false;
		TSharedPtr<FTreeSnap, ESPMode::ThreadSafe> Snap;
		FKAggregateGeom Agg;                    // standing tree / piece: trunk segment hulls (+ limbs)
		TArray<TSharedPtr<FTreePieceOut, ESPMode::ThreadSafe>> Pieces;
		TArray<FVector> ChipsLocal;             // small debris (VFX particles), tree frame
		TArray<FVector> BreakPointsLocal;       // where something snapped (FX)
		double MassKg = 0.0;
		double WorkerMs = 0.0;
		std::atomic<bool> bDone{false};
	};
	void RunTreeJob(FTreeJob& J);
}
