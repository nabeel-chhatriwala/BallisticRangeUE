// Local geometry toolkit for BRMeshOps (agent OPS, private to BRMeshOps*.cpp). Everything works on a small region around
// a hit so a shot costs O(region) + one cheap linear pre-filter scan, independent of how big the mesh is.
#pragma once
#include "CoreMinimal.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "BoxTypes.h"
#include "Math/RandomStream.h"

namespace BRMeshOps
{
namespace Local
{
	using namespace UE::Geometry;   // self-contained: never rely on another file's using-directive (unity builds)
	using UE::Geometry::FDynamicMesh3;
	using UE::Geometry::FIndex3i;
	using UE::Geometry::FIndex2i;
	using UE::Geometry::FAxisAlignedBox3d;

	// ── noise (deterministic, hash-based value noise) ──
	struct FNoise
	{
		uint32 Seed = 1;
		explicit FNoise(uint32 InSeed = 1) : Seed(InSeed * 2654435761u + 12345u) {}
		double Value3(const FVector3d& P) const;                  // [-1, 1], smooth
		double Fbm3(const FVector3d& P, int32 Octaves = 3) const; // [-1, 1]-ish
		double Ang(double Theta, double Freq, double Salt = 0.0) const; // periodic in Theta, [-1, 1]
		double Hash01(int32 X, int32 Y = 0, int32 Z = 0) const;
	};

	// ── orthonormal frame ──
	struct FFrame
	{
		FVector3d O = FVector3d::Zero(), N = FVector3d::UnitZ(), T1 = FVector3d::UnitX(), T2 = FVector3d::UnitY();
		void Init(const FVector3d& Origin, const FVector3d& Normal, const FVector3d& Hint);
		FVector3d ToLocal(const FVector3d& P) const { const FVector3d L = P - O; return FVector3d(L.Dot(T1), L.Dot(T2), L.Dot(N)); }
		FVector3d FromLocal(const FVector3d& L) const { return O + T1 * L.X + T2 * L.Y + N * L.Z; }
	};

	// ── small geometry helpers ──
	double PointSegDistSq(const FVector3d& P, const FVector3d& A, const FVector3d& B, double* OutT = nullptr);
	double SegSegDistSq(const FVector3d& P1, const FVector3d& Q1, const FVector3d& P2, const FVector3d& Q2);
	double PointTriDistSq(const FVector3d& P, const FVector3d& A, const FVector3d& B, const FVector3d& C, FVector3d* OutClosest = nullptr);
	bool RayTri(const FVector3d& O, const FVector3d& D, const FVector3d& A, const FVector3d& B, const FVector3d& C, double& OutT);
	FVector3d TriNormalArea(const FDynamicMesh3& Mesh, int32 Tid, double& OutArea);

	struct FCapsule
	{
		FVector3d A, B; double R = 1.0;
		FAxisAlignedBox3d Bounds() const;
		bool TriIntersects(const FVector3d& V0, const FVector3d& V1, const FVector3d& V2) const;
		double AxisDist(const FVector3d& P) const { return FMath::Sqrt(PointSegDistSq(P, A, B)); }
	};

	// ── mesh preparation / queries ──
	void EnsureAttributes(FDynamicMesh3& Mesh);
	void InitLike(FDynamicMesh3& Out, const FDynamicMesh3& Like);
	int32 TriMaterial(const FDynamicMesh3& Mesh, int32 Tid);
	void SetTriMaterial(FDynamicMesh3& Mesh, int32 Tid, int32 Mat);
	/** Nearest triangle to P (within MaxDist), preferring triangles facing against Dir. -1 if none. */
	int32 FindHitTriangle(const FDynamicMesh3& Mesh, const FVector3d& P, const FVector3d& Dir, double MaxDist);
	/** All triangles intersecting the capsule (AABB pre-filter, exact segment-triangle distance). */
	void TrianglesInCapsule(const FDynamicMesh3& Mesh, const FCapsule& C, TArray<int32>& Out, const TSet<int32>* Scope = nullptr);
	/** Edge-connected triangles from Seed (optionally same material ID, optionally limited to MaxTris). */
	void FloodPart(const FDynamicMesh3& Mesh, int32 Seed, bool bSameMaterial, TArray<int32>& Out, int32 MaxTris = MAX_int32, const TSet<int32>* Within = nullptr);
	/** Fraction of the triangles' edges that are open (0 = closed solid). */
	double OpenEdgeFraction(const FDynamicMesh3& Mesh, const TArray<int32>& Tris);

	struct FRayHit { double T = 0; int32 Tid = -1; double Facing = 0; FVector3d N = FVector3d::UnitZ(); };
	/** All crossings of the segment O + D*[0, L] (sorted by T). Optional triangle subset. */
	void RayAll(const FDynamicMesh3& Mesh, const FVector3d& O, const FVector3d& D, double L, TArray<FRayHit>& Out, const TArray<int32>* Subset = nullptr);

	/** Merges coincident opposite boundary edges among Tris (render-data meshes are split at UV / normal seams). */
	int32 WeldBoundaryLocal(FDynamicMesh3& Mesh, const TArray<int32>& Tris, double Tol);

	struct FRefine
	{
		FCapsule Region;
		FVector3d AxisP, AxisD;          // edge target length grows with distance from this axis
		double H0 = 0.5, Growth = 0.2, HMax = 5.0;
		double FlatRadius = 0.0;    // target stays H0 out to this distance from the axis (crater / hole rims), then grows
		int32 MaxSplits = 3000;
		TFunction<bool(const FVector3d&)> VertexFilter;   // optional: only split edges whose midpoint passes
		TSet<int32>* Scope = nullptr;                     // optional candidate triangles (new triangles are added)
	};
	/** Graded longest-edge-first refinement inside Region. Returns number of splits. */
	int32 Refine(FDynamicMesh3& Mesh, const FRefine& P);

	/** Vertices of a triangle set. */
	void TriVerts(const FDynamicMesh3& Mesh, const TArray<int32>& Tris, TArray<int32>& OutVerts);
	/** Triangles touching a vertex set. */
	void VertTris(const FDynamicMesh3& Mesh, const TArray<int32>& Verts, TArray<int32>& OutTris);

	/** Recompute primary normals (+ tangents) of every overlay element used by Tris, from all triangles sharing them. */
	void RecomputeNormals(FDynamicMesh3& Mesh, const TArray<int32>& Tris);
	/** Make Tris an exposed interior surface: material MatID, own UV elements (planar projection in Frame, 1 UV = UVScale
	 *  cm), own normals (smooth inside the set, hard edge to the rest). */
	void Reskin(FDynamicMesh3& Mesh, const TArray<int32>& Tris, int32 MatID, const FFrame& Frame, double UVScale = 50.0, bool bFlat = false);

	/** Builder for brand-new triangles with every overlay set (UV = planar in Frame unless UVFn given). */
	struct FPatch
	{
		FDynamicMesh3& Mesh;
		int32 MatID = 0;
		FFrame Frame;
		double UVScale = 50.0;
		bool bFlat = false;
		TFunction<FVector2f(int32, const FVector3d&)> UVFn;
		TArray<int32> Tris;
		TMap<int32, int32> VtxElem[8];   // per overlay slot: 0..3 UV layers, 4 normal, 5 tangent, 6 bitangent, 7 color
		TSet<int32>* Scope = nullptr;    // new triangles are added to it
		explicit FPatch(FDynamicMesh3& InMesh) : Mesh(InMesh) {}
		int32 Add(int32 A, int32 B, int32 C);   // >= 0 tid, < 0 failure (non-manifold / duplicate)
		void Finish();
	};

	/** Boundary loops (directed as in their triangles) made of boundary edges touching Verts. bClean = simple loops. */
	void BoundaryLoopsNear(const FDynamicMesh3& Mesh, const TArray<int32>& Verts, TArray<TArray<int32>>& OutLoops, bool& bClean);
	/** Removes Tris; also removes isolated slivers left touching the hole (all-boundary triangles). Returns removed. */
	int32 RemoveTris(FDynamicMesh3& Mesh, const TArray<int32>& Tris);
	/** Zips two directed boundary loops around an axis with a tube (interior material). false = could not (no change). */
	bool ZipLoops(FDynamicMesh3& Mesh, const TArray<int32>& LoopA, const TArray<int32>& LoopB, const FVector3d& AxisP, const FVector3d& AxisD, int32 MatID, TArray<int32>* OutTris = nullptr, TSet<int32>* Scope = nullptr);

	/** Copies triangles into Out (attributes as Src). */
	void CopyTris(const FDynamicMesh3& Src, const TArray<int32>& Tris, FDynamicMesh3& Out);
	/** Appends all of Src into Dst. */
	void AppendAll(FDynamicMesh3& Dst, const FDynamicMesh3& Src);
	double Volume(const FDynamicMesh3& Mesh, FVector3d* OutCentroid = nullptr);   // signed volume (closed), else ~bbox-based
	FAxisAlignedBox3d Bounds(const FDynamicMesh3& Mesh);
	double Area(const FDynamicMesh3& Mesh);

	/** Keeps the negative side of the plane (Normal points to the removed side) and caps the cut with MatID. Returns
	 *  false if the result is empty. Cap triangles are returned in OutCap. */
	bool ClipKeepNegative(FDynamicMesh3& M, const FVector3d& O, const FVector3d& N, int32 CapMat, TArray<int32>* OutCap = nullptr);
	/** Displace cap triangles along N by a spiky noise height field that tapers to 0 at the cap rim (complementary on the
	 *  two halves when called with the same Noise / Frame and the same sign convention). */
	void RoughenCap(FDynamicMesh3& M, const TArray<int32>& CapTris, const FFrame& Frame, const FNoise& Noise, double Amp, double Scale, double Spiky, double Elong, int32 MaxSplits = 300);

	/** Convex rock-like chunk with the attribute layout of Like (outer faces keep OuterMat, the rest InnerMat). */
	void MakeChunk(FDynamicMesh3& Out, const FDynamicMesh3& Like, const FFrame& Frame, const FVector3d& HalfSize, int32 OuterMat, int32 InnerMat, FRandomStream& Rng);

	// ── wave 2 (MATERIALS) ──
	/** AppendAll that also returns the new triangle ids in Dst. */
	void AppendAllMapped(FDynamicMesh3& Dst, const FDynamicMesh3& Src, TArray<int32>* OutNewTris);
	/** Boundary edges whose two vertices lie on the plane (within Tol): a cap that failed to close. */
	int32 OpenEdgesOnPlane(const FDynamicMesh3& M, const FVector3d& O, const FVector3d& N, double Tol = 2e-3);
	/** Greedy walk along mesh edges from Start toward Target, keeping near the straight line (lateral wiggle target of
	 *  Wiggle cm from Noise / NoiseSalt), never entering boundary vertices or Forbidden ones, never wrapping onto another
	 *  skin. Stops within StopDist of Target (along the line) or when stuck. The path starts with Start. */
	void WalkEdgePath(const FDynamicMesh3& M, int32 Start, const FVector3d& Target, const FVector3d& SurfN, const FNoise& Noise,
	                  double Wiggle, double NoiseSalt, double StopDist, const TSet<int32>* Forbidden, TArray<int32>& OutPath);
	/** Cuts the mesh open along a vertex chain (consecutive vertices share an edge). Every chain vertex except the last
	 *  (the tear tip) is split - the first one only if bSplitFirst (it lies on a boundary: a slit from a hole rim) -
	 *  so the triangles left of the chain (side SideN x direction) get their own copy. Returns the number of splits;
	 *  OutNewVerts gets original -> new (left) vertex. Overlays follow (FDynamicMesh3::SplitVertex). */
	int32 SplitAlongPath(FDynamicMesh3& M, const TArray<int32>& Path, const FVector3d& SideN, bool bSplitFirst, TMap<int32, int32>* OutNewVerts = nullptr);
	/** Convex disc (plug) of radius R and thickness Th around Frame (axis = Frame.N), attribute layout of Like. */
	void MakeDisc(FDynamicMesh3& Out, const FDynamicMesh3& Like, const FFrame& Frame, double R, double Th, int32 FaceMat, int32 SideMat, FRandomStream& Rng);
	/** Edge-connected components of a triangle set (or the whole mesh when Tris is null). */
	void Components(const FDynamicMesh3& M, const TArray<int32>* Tris, TArray<TArray<int32>>& Out);

	/** Hit log stored on the mesh (attached attribute "BRHitLog"). */
	struct FHitRec
	{
		FVector3f P = FVector3f::ZeroVector;
		FVector3f D = FVector3f::ZeroVector;
		float Value = 0.f;   // material-specific accumulator (removed cross-section cm2, deposited J, ...)
		float Radius = 0.f;
		uint8 Mat = 0;
	};
	TArray<FHitRec>* GetHitLog(FDynamicMesh3& Mesh, bool bCreate);
	const TArray<FHitRec>* GetHitLog(const FDynamicMesh3& Mesh);
}
}
