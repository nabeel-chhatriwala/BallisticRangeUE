// BRStress — bond / stress graph for runtime collapse (WAVE 2). LEAD owns this header (STRESS may ADD declarations);
// STRESS owns BRStress*.cpp. Pure C++ over plain data: Build / OnDamage / AddImpulse / Step are WORKER-THREAD SAFE
// per graph (one thread at a time per graph). ResolveParams is game thread (data registry). PIPE integrates the calls.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"
#include "DynamicMesh/DynamicMesh3.h"

namespace BRMeshOps { struct FMaterialParams; }   // W2 STRESS (ADD): ApplyFailure

// W2 STRESS (ADD): the real BRStress.cpp (ApplyFailure / NeedsStep / ModeName / DeformMesh ...) is linked: PIPE uses it.
#ifdef BRSTRESS_V2
#undef BRSTRESS_V2
#endif
#define BRSTRESS_V2 1

namespace BRStress
{
	/** Material strengths for bonds (Config/BRData/stress.json + Materials, resolved on the game thread). */
	struct FParams
	{
		FName MaterialId;
		EBRDestMat Archetype = EBRDestMat::Wood;
		double DensityKgM3 = 500.0;
		double TensileMPa = 40.0, CompressiveMPa = 30.0, ShearMPa = 6.0;   // effective member strengths
		double GrainAniso = 1.0;          // >1: much weaker across the grain (wood)
		double SagFraction = 0.6;         // fraction of capacity where a bond starts to sag before it breaks
		TMap<FName, double> Extra;        // further knobs from stress.json
	};
	BALLISTICRANGEUE_API FParams ResolveParams(EBRDestMat Archetype, FName MaterialId);

	// ─── W2 STRESS additions (ADD) ──────────────────────────────────────────────────────────────────────────────────
	/** How an anchor point holds the object. Auto: resting, unless the object is a slender post standing on a small
	 *  footprint (then it is set in the ground) or resting contacts cannot hold the intact object as authored. */
	enum class EAnchor : uint8 { Auto = 0, Rest = 1 /* compression + friction only: lifts off, tips over */, Fixed = 2 /* bolted / embedded */ };
	/** Another mesh of the SAME structure (shed roof + its posts, gun_table_top + frame, marker board_face + post):
	 *  one graph spans them, joints between them are ordinary contact bonds. */
	struct FPartInput
	{
		const UE::Geometry::FDynamicMesh3* Mesh = nullptr;   // its own component-local cm (scale baked in)
		FTransform ToMain;               // its local frame -> the main mesh's local frame (FBuildInput::Mesh)
		FParams Params;
		double MassKg = 0.0;             // 0 = voxel volume x density
		double ShellWallCm = 0.0;        // > 0: hollow object modelled closed (drum, crate): a wall of this thickness carries
		int32 SourceId = 1;              // echoed in FFailure::SourceId / OtherSources (0 = the main mesh)
	};
	// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────

	struct FBuildInput
	{
		const UE::Geometry::FDynamicMesh3* Mesh = nullptr;   // component-local cm (scale baked in)
		FTransform ToWorld;
		FParams Params;
		TArray<FVector> AnchorPointsLocal;   // where the object rests on / is fixed to the static world (caller traces)
		FVector GravityLocal = FVector(0, 0, -980.0);
		double MassKg = 1.0;
		// ─── W2 STRESS additions (ADD; defaults keep older callers valid) ───
		TArray<uint8> AnchorModes;           // EAnchor per AnchorPointsLocal entry; empty / missing = Auto
		double ShellWallCm = 0.0;            // main mesh is hollow (drum, crate): wall thickness that carries load
		bool bAutoAnchors = true;            // no AnchorPointsLocal: the lowest material (along gravity) rests on the ground
		TArray<FPartInput> Parts;            // further meshes of the same structure (their frames: FPartInput::ToMain)
	};
	struct FGraph;   // opaque
	BALLISTICRANGEUE_API TSharedPtr<FGraph, ESPMode::ThreadSafe> Build(const FBuildInput& In);
	/** Material removed by a hit (hole / crater / tunnel): weakens the bonds whose cross-section it cuts. */
	BALLISTICRANGEUE_API void OnDamage(FGraph& G, const FVector& LocalPos, const FVector& LocalDir, double RadiusCm, double DepthCm);
	/** External load: bullet momentum, blast impulse, debris landing on it (N*s, local). */
	BALLISTICRANGEUE_API void AddImpulse(FGraph& G, const FVector& LocalPos, const FVector& ImpulseNs);
	/** The geometry changed outside the graph (a cut removed a part): re-derive members / bonds lazily. */
	BALLISTICRANGEUE_API void OnMeshChanged(FGraph& G, const UE::Geometry::FDynamicMesh3& Mesh);

	struct FFailure
	{
		FVector PlanePointLocal = FVector::ZeroVector;
		FVector PlaneNormalLocal = FVector::UpVector;
		double Overstress = 0.0;          // load / capacity (> 1 = broken)
		bool bSagOnly = false;            // yielding, not broken: bend about the hinge
		FVector HingeAxisLocal = FVector::RightVector;
		double SagAngleDeg = 0.0;
		// ─── W2 STRESS additions (ADD) ───
		// Plane* / Hinge* are in the local frame of mesh SourceId (0 = FBuildInput::Mesh, else FPartInput::SourceId).
		int32 SourceId = 0;
		double CutRadiusCm = 0.0;         // the failing member section lies within this radius of PlanePointLocal: cut only there
		bool bDetached = false;           // break: the +N side lost every support and falls (free body)
		bool bJoint = false;              // the failing bond is a contact between two separate mesh parts (nails / resting joint)
		bool bRelease = false;            // no cut: the island (SourceId + OtherSources) lost stable support / tips over -> simulate it
		double DetachedMassKg = 0.0;      // mass that falls (detached / released island)
		FVector HingePointLocal = FVector::ZeroVector;   // sag: rotation point (compression edge of the section)
		uint8 Mode = 0;                   // EMode: what failed
		int32 BondId = INDEX_NONE;
		int32 Island = INDEX_NONE;        // node island that falls / tips (ApplyFailure moves its triangles)
		TArray<int32> OtherSources;       // further meshes (SourceIds) that are part of the falling island: ApplyFailure each
	};
	/** Solve with a fixed iteration budget; appends bonds that broke / started to sag since the last step. */
	BALLISTICRANGEUE_API void Step(FGraph& G, double Dt, int32 Iterations, TArray<FFailure>& Out);
	BALLISTICRANGEUE_API FString Describe(const FGraph& G);

	// ─── W2 STRESS additions (ADD) ──────────────────────────────────────────────────────────────────────────────────
	enum class EMode : uint8 { None = 0, Tension, Compression, Shear, Severed, Unsupported, Topple };
	BALLISTICRANGEUE_API const TCHAR* ModeName(uint8 Mode);

	/** Result of applying one failure to one mesh (worker-thread safe). */
	struct FApplyResult
	{
		bool bMeshChanged = false;                       // Mesh was cut / lost triangles: update render + collision
		bool bSimulateWhole = false;                     // everything left in Mesh belongs to the falling island: simulate the
		                                                 // existing component instead (no geometry change)
		TArray<UE::Geometry::FDynamicMesh3> Falling;     // free bodies to spawn as debris (same local frame as Mesh)
		TArray<double> FallingMassKg;
	};
	/** Turns a failure from Step into geometry for mesh SourceId (call it for F.SourceId and every F.OtherSources):
	 *  break -> member-local BRMeshOps::SplitAtPlane at the failing section (fallback: local edge split), then every
	 *  triangle of the falling island (the +N member part AND whatever it carries, e.g. the sign on a post) moves into
	 *  Falling; a break whose two sides both stay supported is kept in Mesh (a crack seam). Release -> the island's
	 *  triangles (or bSimulateWhole). Sag -> DeformMesh. Keeps the graph consistent: do NOT call OnMeshChanged after it. */
	BALLISTICRANGEUE_API FApplyResult ApplyFailure(FGraph& G, const FFailure& F, int32 SourceId, UE::Geometry::FDynamicMesh3& Mesh,
	                                               const BRMeshOps::FMaterialParams& Mat, int32 InteriorMaterialID, int32 Seed);
	/** Applies the plastic sag (hinge rotations) accumulated by Step to the vertices of mesh SourceId: delta since the last
	 *  call, so call it after every Step that reported a bSagOnly failure. Returns true if vertices moved. */
	BALLISTICRANGEUE_API bool DeformMesh(FGraph& G, int32 SourceId, UE::Geometry::FDynamicMesh3& Mesh);
	/** Same as OnMeshChanged for a part mesh of the assembly. */
	BALLISTICRANGEUE_API void OnPartMeshChanged(FGraph& G, int32 SourceId, const UE::Geometry::FDynamicMesh3& Mesh);
	/** Pending work (new damage / impulses / overstress left over / rebuild): enqueue a Step only when true. */
	BALLISTICRANGEUE_API bool NeedsStep(const FGraph& G);
	/** The static world under / around the object changed (support destroyed, object moved): local cm. */
	BALLISTICRANGEUE_API int32 RemoveAnchors(FGraph& G, const FVector& LocalPos, double RadiusCm);
	BALLISTICRANGEUE_API bool AddAnchor(FGraph& G, const FVector& LocalPos, EAnchor Mode = EAnchor::Auto);
	/** SourceId's local frame -> graph (main mesh) local frame. */
	BALLISTICRANGEUE_API FTransform SourceToMain(const FGraph& G, int32 SourceId);
	struct FStats
	{
		int32 Nodes = 0, Bonds = 0, Joints = 0, Anchors = 0, FixedAnchors = 0, Voxels = 0, Broken = 0, Sagging = 0, FreeNodes = 0;
		double VoxelCm = 0, SegmentCm = 0, MassKg = 0, BuildMs = 0, LastStepMs = 0, MaxStepMs = 0, FactorMs = 0, MaxUtil = 0;
		double MinSectionFrac = 1;   // weakest intact member section (remaining area / initial)
		int32 Steps = 0, Factorizations = 0;
		bool bValid = false, bReleased = false;
	};
	BALLISTICRANGEUE_API FStats GetStats(const FGraph& G);
	/** Debug draw data: one segment per bond (node A -> interface -> node B, local cm) + utilisation (broken = -1). */
	BALLISTICRANGEUE_API void DebugBonds(const FGraph& G, TArray<FVector>& OutA, TArray<FVector>& OutB, TArray<float>& OutUtil);
	/** World transform the graph was built with (FBuildInput::ToWorld); the caller may update it (simulating object). */
	BALLISTICRANGEUE_API void SetToWorld(FGraph& G, const FTransform& ToWorld);
	BALLISTICRANGEUE_API FTransform GetToWorld(const FGraph& G);
	/** Debug / console (br.stress.List, br.stress.Draw): every graph that is still referenced by someone. */
	BALLISTICRANGEUE_API void GetLiveGraphs(TArray<TSharedPtr<FGraph, ESPMode::ThreadSafe>>& Out);
}
