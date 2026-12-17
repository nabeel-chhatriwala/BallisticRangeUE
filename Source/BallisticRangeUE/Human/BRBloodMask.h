// W4 BLOOD: bind-pose (reference pose) position maps for seam-free UV-space wound / blood masks (report "Bind-pose
// position maps make seam-free wound masks"). Owned by BLOOD.
//
// A position map stores, per UV0 texel of a skinned mesh, the reference-pose component-space position of the surface
// point that maps there. It is continuous across UV seams, so a capsule splat evaluated per texel against it paints both
// sides of a seam identically; the map is dilated into the UV gutters so bilinear sampling of the masks at island edges
// never mixes in unpainted texels. Baked at runtime from the mesh's editor LOD model (the game runs uncooked) on a worker
// thread, once per mesh, shared by every target that uses that mesh. Also keeps a vertex / triangle grid in reference
// pose for sub-rectangle queries (which UV rects a splat touches) and the gravity walk of rivulets (nearest surface point).
#pragma once
#include "CoreMinimal.h"
#include <atomic>

class USkinnedAsset;
class UTexture2D;

namespace BRBlood
{
struct BALLISTICRANGEUE_API FPosMap : public TSharedFromThis<FPosMap, ESPMode::ThreadSafe>
{
	FName MeshName;
	int32 Res = 1024;
	// texels: 16-bit unorm xyz normalised to Bounds, w = 65535 covered / 32768 dilated gutter / 0 empty
	TArray<uint16> Texels;            // Res * Res * 4 (RGBA16)
	FBox3f Bounds = FBox3f(ForceInit);
	FVector3f BoundsMin = FVector3f::ZeroVector, BoundsSize = FVector3f::OneVector;
	// mesh in reference pose (cm, component space)
	TArray<FVector3f> Verts, Normals;
	TArray<FVector2f> UVs;
	TArray<int32> Tris;               // 3 per triangle
	TArray<int32> VertBone;           // dominant bone per vertex: index into BoneNames
	TArray<FName> BoneNames;
	// grid (CSR)
	float Cell = 3.f;
	FIntVector Dim = FIntVector(1, 1, 1);
	TArray<int32> TriStart, TriList, VertStart, VertList;
	TArray<FBox2f> TriUVBox;          // texel units
	TArray<FBox3f> TriBox;
	// coarse surface samples (CoarseRes^2) for CPU-side mirrors of the masks: drips are spawned from the mirror of the
	// painted blood film (TLOU2: "reads the blood buffer and spawns drips")
	int32 CoarseRes = 128;
	TArray<FVector3f> CoarsePos, CoarseNrm;
	TArray<int32> CoarseBone;         // index into BoneNames, -1 = empty texel
	// stats
	int32 Covered = 0, Gutter = 0, OverlapTexels = 0;
	float BakeMs = 0.f;
	float AreaCm2 = 0.f;
	std::atomic<bool> bReady{false};
	bool bGridReady = false;          // worker-internal: grid built (NearestVertex usable during Build)
	FString InputInfo;                // per input mesh: sections / verts / tris / UV range (diagnostics)
	TArray<int32> TriInput;           // input (mesh) index per triangle
	TArray<FString> InputNames;
	TArray<int32> OverlapByInput;     // overlap texels attributed to each input (both writers)
	bool bFailed = false;

	/** Worker: rasterise UV0 triangles -> positions, dilate, build the grid. */
	void Build(int32 InRes, int32 DilateTexels);
	/** UV rects (texels, inclusive min / exclusive max) of the triangles within R of segment A-B, merged per area,
	 *  padded by Pad texels. Returns the number of rects (0 = the splat touches nothing of this mesh). */
	int32 QueryRects(const FVector3f& A, const FVector3f& B, float R, int32 Pad, TArray<FIntRect>& Out, int32 MaxRects = 8) const;
	/** Nearest mesh vertex within MaxDist (cm) of P, INDEX_NONE if none. SkipBone (indexed like BoneNames, optional):
	 *  vertices whose dominant bone is flagged are ignored (a limb GORE severed). */
	int32 NearestVertex(const FVector3f& P, float MaxDist, float* OutDist = nullptr, const TArray<bool>* SkipBone = nullptr) const;
	/** Decodes a texel to a reference position (cm); returns false for empty texels. */
	bool TexelPos(int32 X, int32 Y, FVector3f& Out, bool* bGutter = nullptr) const;
	FIntVector CellOf(const FVector3f& P) const;
	int32 CellIndex(const FIntVector& C) const { return (C.Z * Dim.Y + C.Y) * Dim.X + C.X; }

	// ─── W9 MHGORE (ADD): a MetaHuman face hides the MakeHuman head section of the body's skin atlas ──────────────────
	TArray<int32> VertInput;          // input (mesh) index per vertex (filled at bake, like TriInput)
	/** QueryRects without the triangles of the inputs flagged in SkipInput (indexed like InputNames). */
	int32 QueryRectsSkip(const FVector3f& A, const FVector3f& B, float R, int32 Pad, TArray<FIntRect>& Out, const TArray<bool>& SkipInput, int32 MaxRects = 8) const;
	/** NearestVertex without the vertices of the inputs flagged in SkipInput. */
	int32 NearestVertexSkip(const FVector3f& P, float MaxDist, const TArray<bool>& SkipInput, float* OutDist = nullptr, const TArray<bool>* SkipBone = nullptr) const;

	// ─── W11 BLOOD (perf): per-triangle visit stamps for QueryRects (game thread only; replaces a TSet per query: a .50 cranial
	// burst / stump splat touched ~100k grid entries -> 8-17 ms per query in the T1 log) ───────────────────────────────────
	mutable TArray<uint32> TriStamp;
	mutable uint32 TriStampGen = 0;
	/** True the first time triangle T is seen in the current query (BeginTriVisit starts a query). */
	void BeginTriVisit() const;
	bool FirstTriVisit(int32 T) const { if (TriStamp[T] == TriStampGen) { return false; } TriStamp[T] = TriStampGen; return true; }
};

/** One mesh of an atlas: the material slots whose triangles share the atlas' UV0 space (empty = every slot). */
struct FBakeInput
{
	const USkinnedAsset* Mesh = nullptr;
	TArray<int32> Slots;
	// W9 MHGORE (ADD): a mesh on ANOTHER skeleton (the MetaHuman face). Its reference-pose positions / normals are taken
	// into the target body's reference component space by RefXform (MHRIG's AlignCS: v_body = AlignCS(v_faceRef)), and each
	// vertex's dominant bone is renamed to its nearest ancestor that BodyBones contains (FACIAL_* joints -> head), so every
	// reference-pose helper of the body (WorldToRefPose / RefPoseToWorld / GravityRef) applies unchanged.
	bool bRefXform = false;
	FTransform RefXform = FTransform::Identity;
	TSet<FName> BodyBones;
	/** W9 MHGORE (ADD): the LOD whose geometry is baked (0 = the old path). A MetaHuman face's LOD1 has the same UV0 layout at
	 *  ~half the vertex density: cheaper skin snaps / nearest-vertex walks per hit, the surface within ~1-2 mm. */
	int32 Lod = 0;
};
/** Game thread: copies the LOD0 geometry of the given meshes / slots (editor LOD model; uncooked game) into one map (one
 *  UV0 atlas shared by several modular sections, e.g. HUMANASSET's skin atlas over torso + head + 12 limb sections) and
 *  starts the worker bake. All meshes must share the reference pose (same skeleton). Null when no mesh data. */
BALLISTICRANGEUE_API TSharedPtr<FPosMap, ESPMode::ThreadSafe> StartPosMapBake(const TArray<FBakeInput>& Inputs, FName Name, int32 Res, int32 DilateTexels);
/** Game thread: GPU texture of a ready map (PF_R16G16B16A16_UNORM, point-sampled in the splat material). */
BALLISTICRANGEUE_API UTexture2D* CreatePosMapTexture(const FPosMap& Map, UObject* Outer);
}
