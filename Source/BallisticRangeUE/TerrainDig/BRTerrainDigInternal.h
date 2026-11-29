// TERRAIN (wave 3) private state of UBRTerrainDigSubsystem (shared by the TerrainDig/*.cpp files; not for other areas).
#pragma once
#include "CoreMinimal.h"
#include "UObject/WeakObjectPtrTemplates.h"
#include "UObject/ObjectKey.h"
#include "TerrainDig/BRTerrainCrater.h"
#include "Destruction/BRMeshOps.h"
#include "DynamicMesh/DynamicMesh3.h"
#include <atomic>

class ALandscapeProxy;
class ULandscapeHeightfieldCollisionComponent;
class UTextureRenderTarget2D;
class UDynamicMeshComponent;
class UBodySetup;
class UStaticMeshComponent;
class UMaterialInterface;
class UInstancedStaticMeshComponent;

DECLARE_LOG_CATEGORY_EXTERN(LogBRTerrain, Log, All);

namespace BRTerrain
{
	/** Tunables (Config/BRData/terrain.json), cached per BRData::Version(). */
	struct FCfg
	{
		bool bEnable = true;
		bool bRequireContent = true;
		bool bMatsCore = true;
		FString NaniteMode = TEXT("off");     // "off": landscape.RenderNanite 0 once the dig content is present (Nanite landscapes do not apply the hole mask); "keep"           // dig with MATS' shared soil core (BRMeshOps::PlanSoilCrater / DigHeightfield); false = BRTerrainCrater     // dig only when the landscape material is the masked dig material (else holes would be invisible)
		int32 MaxPatches = 64;
		int32 NearTileQuads = 8, NearSub = 5;     // near landscape (0.25 m quads): 2 m tiles at 5 cm
		int32 FarTileQuads = 1, FarSub = 20;      // far landscape (2 m quads): 2 m tiles at 10 cm
		double SkirtCm = 25.0;
		double MinAngularMrad = 0.08;             // smaller (or farther) craters are not dug (sub-pixel even in a scope)
		int32 MaxCratersPerJob = 24;
		int32 SlumpIter = 24;
		int32 MaxSwapsPerFrame = 2;
		bool bCollisionHoles = true;
		bool bRenderHoles = true;
		bool bGrassExclusion = true;
		double BlastNearGroundCm = 400.0;         // blasts higher than this above the ground are ignored outright
		double MinBlastKg = 0.02;
		FString PatchMaterial = TEXT("/Game/BRTerrain/M_BRTerrain_Patch.M_BRTerrain_Patch");
		FString PatchMaterialFallback = TEXT("/Game/Range/Materials/M_RangeLandscape.M_RangeLandscape");
		FString DigLandscapeMaterialKey = TEXT("M_BRTerrain_Landscape");   // landscape material name must contain this
		FString MaskNear = TEXT("/Game/BRTerrain/RT_BRTerrain_MaskNear.RT_BRTerrain_MaskNear");
		FString MaskFar = TEXT("/Game/BRTerrain/RT_BRTerrain_MaskFar.RT_BRTerrain_MaskFar");
		FString Mpc = TEXT("/Game/BRTerrain/MPC_BRTerrain.MPC_BRTerrain");
		// clumps (soil_clump fragments)
		bool bClumps = true;
		FName ClumpMat = TEXT("soil_clump");
		double ClumpBulletMinJ = 2500.0, ClumpBulletJPer = 3000.0;
		int32 ClumpMaxPerHit = 3, ClumpMaxPerBlast = 24;
		double ClumpBulletRadiusMin = 1.2, ClumpBulletRadiusMax = 3.0;   // cm
		double ClumpBlastRadiusFracMin = 0.08, ClumpBlastRadiusFracMax = 0.3;   // x crater radius
		double ClumpBlastRadiusMaxCm = 18.0;
		double ClumpBulletSpeed = 5.0, ClumpBlastSpeed = 14.0;   // m/s (typical)
		double ClumpShareOfThrown = 0.35;        // max fraction of the thrown volume that becomes clumps (rest = dust)
		BRTerrainCrater::FSoil Soil;
	};
	const FCfg& DigCfg();

	/** Chaos heightfield of one landscape collision component (+ our hole swap). Opaque: defined in BRTerrainLand.cpp. */
	struct FHf;

	struct FLand
	{
		TWeakObjectPtr<ALandscapeProxy> Proxy;
		FString Label;
		int32 Slot = 0;                 // 0 near (fine), 1 far
		FVector Origin = FVector::ZeroVector;   // world position of landscape vertex (0,0) (cm)
		double QuadCm = 100.0;
		FIntPoint QuadMin = FIntPoint(0, 0), QuadMax = FIntPoint(0, 0);   // quads covered by collision (exclusive max)
		int32 CollScale = 1;            // render quads per collision cell
		int32 TileQuads = 8, Sub = 5;   // tile = TileQuads render quads at Sub vertices per quad
		TArray<TSharedPtr<FHf>> Hfs;    // collision components
		TMap<FIntPoint, int32> HfByBase;   // section base (quads) -> Hfs index
		int32 CompQuads = 127;
		// render hole mask (one texel per render quad)
		TWeakObjectPtr<UTextureRenderTarget2D> Mask;
		FIntPoint MaskOrigin = FIntPoint(0, 0);   // landscape quad of texel (0,0)
		FIntPoint MaskSize = FIntPoint(0, 0);
		TArray<uint8> MaskCpu;
		double StepCm() const { return QuadCm / FMath::Max(1, Sub); }
		double TileCm() const { return QuadCm * TileQuads; }
	};

	struct FTile
	{
		int32 Land = 0;
		FIntPoint Key = FIntPoint(0, 0);         // tile coords (tiles of TileQuads quads)
		int32 Serial = 0;
		int32 N = 41;                            // vertices per side
		double Step = 5.0;
		FVector2d Origin = FVector2d::ZeroVector;   // world XY of vertex (0,0)
		FVector CompPos = FVector::ZeroVector;   // component location (tile centre, mean base height)
		TSharedPtr<const TArray<float>, ESPMode::ThreadSafe> Base;
		TArray<float> H;                         // applied heights (game thread copy)
		TArray<float> Fresh;
		bool bInJob = false;
		bool bHasMesh = false;
		TWeakObjectPtr<UDynamicMeshComponent> Comp;
		int32 Version = 0;                       // applied jobs
		int32 CookVersion = -1, CollVersion = -1;
		double CookT = 0.0;
		TWeakObjectPtr<UBodySetup> CookBefore;
		bool bCollDirty = false;
		bool bCollLanded = false;                // first cook landed: collision on, landscape holed here
		bool bMasked = false;
		double DugCm3 = 0.0, MaxDepthCm = 0.0;
		double LastDigT = 0.0;
		FBox2d DugBox = FBox2d(ForceInit);
		TWeakObjectPtr<UObject> GrassOwner;
	};

	/** One crater to dig: Cr = footprint (tiles) and TERRAIN's own model; bPlan = dig with MATS' shared soil core
	 *  (BRMeshOps::PlanSoilCrater / DigHeightfield, the same math the berm meshes use). */
	struct FDig
	{
		BRTerrainCrater::FCrater Cr;
		bool bPlan = false;
		BRMeshOps::FSoilCraterPlan Plan;
		FVector2d Impact = FVector2d::ZeroVector;   // world XY of the impact (plan mode)
	};

	/** Worker job: craters applied to a set of tiles of one landscape (+ meshes of the changed tiles). */
	struct FJob
	{
		int32 Land = 0;
		double Step = 5.0;
		int32 N = 41;
		double SkirtCm = 25.0;
		int32 SlumpIter = 24;
		BRTerrainCrater::FSoil Soil;
		TArray<FDig> Digs;
		struct FT
		{
			FIntPoint Key;
			int32 Serial = 0;
			FVector2d Origin;
			FVector CompPos;
			TSharedPtr<const TArray<float>, ESPMode::ThreadSafe> Base;
			TArray<float> H, Fresh;
			bool bChanged = false;
			bool bNeedMesh = false;
			UE::Geometry::FDynamicMesh3 Mesh;
			double MinZ = 0.0, MaxZ = 0.0;
		};
		TArray<FT> Tiles;
		double RemovedCm3 = 0.0, DepositedCm3 = 0.0, MaxDepthCm = 0.0;
		double WorkerMs = 0.0;
		uint32 Gen = 0;
		std::atomic<bool> bDone{false};
	};
	/** Bullet crater plan (MATS core or BRTerrainCrater, terrain.json craterModel); Dg.Cr = footprint. Game thread. */
	bool PlanBullet(const FCfg& Cf, const FVector& P, const FVector& Dir, const FVector& Nrm, const FBRDestHit& B, FDig& Dg);
	/** Blast crater Dg.Cr -> plan for the shared core. */
	void PlanFromCrater(const FCfg& Cf, FDig& Dg);
	/** Worker side: region grid over the job's tiles, Dig + Slump, write back, meshes of changed tiles. */
	void RunJob(FJob& J);
	/** Tile mesh (component frame = CompPos), skirt on every edge; vertex colour R = fresh soil. */
	void BuildTileMesh(const TArray<float>& H, const TArray<float>& Fresh, int32 N, double Step, const FVector2d& Origin, const FVector& CompPos,
	                   double SkirtCm, UE::Geometry::FDynamicMesh3& Out);
	/** Lumpy clod mesh (radius ~R cm, centred). */
	void BuildClumpMesh(double RadiusCm, int32 Seed, UE::Geometry::FDynamicMesh3& Out);

	// ─── landscapes (BRTerrainLand.cpp) ───────────────────────────────────────────────────────────────────────────────
	/** Finds the landscapes of the world (near = finest). Returns the number found. */
	int32 ScanLandscapes(UWorld* World, TArray<FLand>& Out);
	/** Landscape collision height (world cm) at XY from the Chaos heightfield (exact triangles); false outside. */
	bool LandHeight(const FLand& L, const FVector2d& XY, double& OutZ);
	/** Collision cells of quads [Q0, Q1) (render quads) per component: applies the holes = union of HoleQuads (render
	 *  quads, landscape coords) to every component touching Dirty. Returns ms spent. */
	double ApplyHoles(FLand& L, const TSet<FIntPoint>& HoleQuads, const TSet<int32>& DirtyHfs, int32& OutSwaps);
	/** Hf indices of components overlapping quads [Q0, Q1). */
	void HfsForQuads(const FLand& L, const FIntPoint& Q0, const FIntPoint& Q1, TSet<int32>& Out);
	/** Restores every swapped heightfield of L. */
	void RestoreHoles(FLand& L);
	/** Counters for stats. */
	FString HfStats(const FLand& L);
	/** Writes value V (0 / 255) to the mask texels of quads [Q0, Q1) and uploads the rect. */
	void WriteMask(FLand& L, const FIntPoint& Q0, const FIntPoint& Q1, uint8 V);
	void ClearMask(FLand& L);
	/** S1 test: raw hole of quads [Q0,Q1) without a patch (HoleTest). */
	double TestHole(FLand& L, const FIntPoint& Q0, const FIntPoint& Q1, bool bOn);
}

// ─── subsystem state ───────────────────────────────────────────────────────────────────────────────────────────────────────────
struct FBRTerrainState
{
	TArray<BRTerrain::FLand> Lands;
	bool bScanned = false;
	double ScanT = -100.0;
	bool bContent = false;
	FString ContentWhy = TEXT("not scanned");
	UMaterialInterface* PatchMat = nullptr;   // kept alive by UBRTerrainDigSubsystem::Keep
	TMap<FIntVector, TSharedPtr<BRTerrain::FTile>> Tiles;   // (land, kx, ky)
	TMap<FObjectKey, FIntVector> TileOfComp;
	TArray<TPair<int32, BRTerrain::FDig>> Pending;
	TSharedPtr<BRTerrain::FJob, ESPMode::ThreadSafe> Job;
	TArray<TSet<FIntPoint>> HoleQuads;           // per land: render quads covered by tiles whose collision landed
	TArray<TSet<int32>> DirtyHfs;                // per land
	TArray<FBox> PostHoleWake;                   // FLOAT: boxes to wake again once every pending collision hole swap has landed
	uint32 Gen = 1;
	int32 Serial = 0;
	double Now = 0.0;
	// stats
	int32 Hits = 0, Blasts = 0, Craters = 0, Jobs = 0, Created = 0, Evicted = 0, Clumps = 0, Swaps = 0, Skipped = 0;
	double RemovedCm3 = 0.0;
	TArray<float> HitMs, ApplyMs, WorkerMs, SwapMs, CreateMs;
	// small level instances (flowers, pebbles, clutter) moved with the dug ground; restored on reset
	struct FMovedInst
	{
		TWeakObjectPtr<UInstancedStaticMeshComponent> C;
		int32 Idx = INDEX_NONE;
		FTransform Orig;
	};
	TArray<FMovedInst> MovedInst;
	TMap<TPair<FObjectKey, int32>, int32> MovedIndex;
	TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>> Isms;
	bool bIsmScanned = false;
	int32 InstMoved = 0, InstHidden = 0;
	// S1 hole test
	struct FHoleTest
	{
		bool bActive = false;
		int32 Land = 0;
		FIntPoint Q0, Q1;
		double T0 = 0.0;
		FVector Center;
		double GroundZ = 0.0;
		TArray<TWeakObjectPtr<UStaticMeshComponent>> Bodies;
		int32 Phase = 0;
	} Test;
};


