// Runtime-generated meshes for the BOOM targets (agent BOOM): watermelons (whole / dented / burst into rind shells and flesh
// chunks), binary-target jars / bucket, plastic shards, wooden stand parts. Built as transient UStaticMeshes from a
// FMeshDescription (fast build path, works in -game and non-editor builds) and / or as FDynamicMesh3 (WAVE 3: every piece
// carries its geometry so the destruction subsystem can break it again, UBRDestructionSubsystem::RegisterFragment).
#pragma once
#include "CoreMinimal.h"
#include "DynamicMesh/DynamicMesh3.h"

class UStaticMesh;
class UMaterialInterface;

namespace BRBoomMesh
{
	/** Immutable, shareable piece geometry (cm, piece / body frame, unscaled). Safe to read on any thread. */
	using FGeoRef = TSharedPtr<const UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>;
	/** Enclosed volume (cm3) of a (mostly) closed mesh; 0 for an empty mesh. */
	double MeshVolumeCm3(const UE::Geometry::FDynamicMesh3& Mesh);

	/** Triangle soup with per-vertex attributes, any number of material sections. Orientation is fixed per triangle from
	 *  the vertex normals (callers never care about winding). Tangents are derived from UV0. */
	struct FBuilder
	{
		struct FVert
		{
			FVector3f P, N;
			FVector2f UV0, UV1;
			FLinearColor C;
		};
		TArray<FVert> V;
		TArray<TArray<int32>> Sections;

		explicit FBuilder(int32 NumSections = 1) { Sections.SetNum(NumSections); }
		int32 Add(const FVector3f& P, const FVector3f& N, const FVector2f& UV0, const FVector2f& UV1, const FLinearColor& C);
		void Tri(int32 S, int32 A, int32 B, int32 C);
		void Quad(int32 S, int32 A, int32 B, int32 C, int32 D) { Tri(S, A, B, C); Tri(S, A, C, D); }
		int32 NumTris() const;
		FBox3f Bounds() const;
		/** Moves every vertex by -Origin and rotates into the frame (X, Y, Z axes given in the current space). */
		void Reframe(const FVector3f& Origin, const FVector3f& X, const FVector3f& Y, const FVector3f& Z);
		/** BoxHalfCm > 0: adds a simple box collision (centred at BoxCentre) usable for queries / physics. */
		UStaticMesh* Build(UObject* Outer, const TArray<UMaterialInterface*>& Mats, const FVector& BoxHalfCm = FVector::ZeroVector,
		                   const FVector& BoxCentre = FVector::ZeroVector, bool bCpuAccess = false) const;
		/** UV0 / UV1 / UV2 (= colour R, G at full precision), colours, normals, MaterialID = section. bWeld: shared vertices by position. */
		void ToDynamicMesh(UE::Geometry::FDynamicMesh3& Out, bool bWeld) const;
	};
	/** Box (long axis Z, UV0 in metres along it) appended to Section. */
	void AddBox(FBuilder& B, int32 Section, const FVector3f& Centre, const FVector3f& HalfCm, int32 Seed);

	// ─── watermelon ──────────────────────────────────────────────────────────────────────────────────────────────────
	struct FMelonShape
	{
		float A = 14.0f, B = 11.0f, C = 11.0f;   // semi-axes, cm (A = long axis = local X)
		int32 Seed = 1;
	};

	/** A bullet hole / exit blowout / crack zone on the rind (accumulates over hits). */
	struct FDent
	{
		FVector3f Dir = FVector3f(1, 0, 0);     // unit direction from the centre (melon-local)
		float RadCm = 1.0f;                     // opening radius on the surface
		float DepthCm = 3.0f;                   // cavity depth at the centre
		float Flap = 0.0f;                      // rind flaps pushed outward around the rim (cm)
		float Wet = 0.0f;                       // juice wetness around / below
		float Dark = 0.6f;                      // cavity darkening
		FVector3f DownLocal = FVector3f(0, 0, -1); // juice runs this way
		int32 Seed = 0;
	};

	float MelonRadius(const FMelonShape& S, const FVector3f& UnitDir);
	/** Ray (melon-local, cm) against the ellipsoid: entry / exit distances along the ray. False = miss. */
	bool RayMelon(const FMelonShape& S, const FVector3f& O, const FVector3f& D, float& T0, float& T1);
	float MelonVolumeCm3(const FMelonShape& S);
	/** Torn melon parts (BRMeshOps::TearApart output, worker-safe): the cut faces (material InteriorMat, painted as uniform flesh
	 *  by MATS) get the real radial layering - UV2.x / colour R = r / R_surface (green skin line, white rind band, red flesh) -,
	 *  smooth shading across each torn face (no crease fan toward the crack origin; the rim stays hard) and material id 0 (so
	 *  later pulp cuts only repaint their own new faces). ToShape: mesh space -> fruit-centre (shape) space. */
	void PaintTornFaces(UE::Geometry::FDynamicMesh3& M, const FMelonShape& S, const FTransform& ToShape, int32 InteriorMat, float Wet);

	UStaticMesh* BuildMelon(UObject* Outer, UMaterialInterface* Mat, const FMelonShape& S, const TArray<FDent>& Dents, int32 NTheta = 48, int32 NPhi = 64);
	void MelonBuilder(FBuilder& B, const FMelonShape& S, const TArray<FDent>& Dents, int32 NTheta, int32 NPhi, const FVector3f& Offset);
	/** Height of the melon's centre above its resting point (generator pivot = the bottom). */
	float MelonCentreZ(const FMelonShape& S);
	/** Adds bullet holes / blowouts to an existing (generated, possibly already damaged) melon mesh in place. */
	void ApplyDents(UE::Geometry::FDynamicMesh3& Mesh, const FVector3f& Centre, const TArray<FDent>& Dents);

	struct FPiece
	{
		FGeoRef Geo;                                     // geometry in the piece frame (closed: outer rind, inner flesh, walls)
		FVector3f CentreLocal = FVector3f::ZeroVector;   // melon-local box centre
		FQuat4f RotLocal = FQuat4f::Identity;            // melon-local box frame
		FVector3f HalfCm = FVector3f(1, 1, 1);
		FVector3f Dir = FVector3f(1, 0, 0);              // outward direction (melon-local)
		float MassKg = 0.1f;                             // VolumeCm3 x 0.95 g/cm3 (callers rescale with the material density)
		float VolumeCm3 = 0.0f;
		bool bClosed = false;                            // watertight (no boundary edges): mesh ops can cut / cap it
		float AvgThickCm = 0.0f;                         // mean wall (rind + attached flesh) thickness
	};
	/** How shell pieces tear (round 3: no "fan of pie wedges"). */
	struct FShellOpts
	{
		float MaxAttach = 0.6f;    // attached flesh <= MaxAttach x radius: the core goes to chunks / pulp (walls that reach the
		                           // centre made a cone of flat facets converging on it)
		float TearCm = 1.2f;       // ragged torn walls: displaced by a smooth 3D noise shared by both pieces of a wall
		float RaggedK = 0.12f;     // bumpiness of the torn inner flesh surface (x the attached flesh depth)
		float CornerCut = 0.4f;    // grid staircase corners on the rim cut toward the odd cell (in cells; 0 = off)
	};
	/** Rind shells (with FleshAttach01 * radius of flesh still attached) covering the whole melon: a noisy Voronoi partition
	 *  of the surface into NumShells regions (seeds biased toward BiasDir by BiasK). Pure geometry (no UObject): the regions
	 *  are built in parallel on the task graph; callable from any thread. */
	void BuildShells(const FMelonShape& S, int32 NumShells, float FleshAttach01, float RindCm, const FVector3f& BiasDir, float BiasK, int32 Seed,
	                 TArray<FPiece>& Out, const FShellOpts& Opts = FShellOpts());
	/** Lumpy flesh chunk of radius 1 cm (scale the component). OutGeo: the same chunk as a welded, closed dynamic mesh. */
	UStaticMesh* BuildFleshChunk(UObject* Outer, UMaterialInterface* Mat, int32 Seed, UE::Geometry::FDynamicMesh3* OutGeo = nullptr);

	// ─── binary target containers ────────────────────────────────────────────────────────────────────────────────────
	/** HDPE jar (bBucket: tapered pail with rim + lid). Origin at the bottom centre. Section 0 body, 1 lid. */
	UStaticMesh* BuildJar(UObject* Outer, UMaterialInterface* Body, UMaterialInterface* Lid, float RadiusCm, float HeightCm, bool bBucket);
	void JarBuilder(FBuilder& B, float RadiusCm, float HeightCm, bool bBucket);
	/** Curved plastic shard (fragment of a container wall, closed: both faces + the torn rim). OutGeo: as a dynamic mesh. */
	UStaticMesh* BuildShard(UObject* Outer, UMaterialInterface* Mat, float SizeCm, float CurveRadiusCm, float ThickCm, int32 Seed, FVector& OutHalf,
	                        UE::Geometry::FDynamicMesh3* OutGeo = nullptr);

	// ─── wood ─────────────────────────────────────────────────────────────────────────────────────────────────────────
	/** Board / post (box), UV0 in metres along its long axis (grain); optional splintered top end. Collision box included. */
	UStaticMesh* BuildBoard(UObject* Outer, UMaterialInterface* Mat, const FVector& HalfCm, int32 Seed, bool bSplinterTop, bool bCollision,
	                        UE::Geometry::FDynamicMesh3* OutGeo = nullptr);
	/** Splintered post stub (Post cm square, H cm high from z = 0, jagged top up to SplinterCm), closed. */
	void StubBuilder(FBuilder& B, float PostCm, float HeightCm, float SplinterCm, int32 Seed);
	/** Target stand: a post (Post cm square, H cm high, from z = 0) with a plank shelf (Top cm, TopT thick) on it. */
	void StandBuilder(FBuilder& B, float H, const FVector2f& Top, float TopT, float Post, int32 Seed, TArray<TArray<FVector>>* Hulls);
}
