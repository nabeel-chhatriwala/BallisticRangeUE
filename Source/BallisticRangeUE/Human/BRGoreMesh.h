// WAVE 4 GORE (report phase 6): pure geometry for dismemberment and cranial destruction. Worker-thread safe: no UObject,
// no registry, no logging. The game thread copies the skeletal meshes it needs ONCE per asset into FSkinSource
// (UBRGoreComponent::SkinSource), then posing / welding / skull fracture run on a worker.
//
//   BuildPosedMesh    linear-blend skins one or more sources (a severed part = its _sev mesh + the follower sections /
//                     caps it carries) in the CURRENT pose into one FDynamicMesh3 in the leader's component frame, in the
//                     destruction pipeline's fragment layout (normals, UV0 skin-mask atlas / UV1 texture UV / UV2 pulp
//                     layer, primary colours, material ids), welded so the skin shell is closed for volume / cuts.
//   BuildHeadPieces   catastrophic cranial destruction ("burst fracture", Kroenlein-type high-energy head wound): the posed
//                     head skin is split into scalp + calvarium plates (Voronoi on the surface, smaller near the exit),
//                     each plate a closed solid: skin outside, a scalp band (skin -> fat, M_BRH_Flesh with vertex colour R
//                     = depth), the bone band (outer table / diploe / inner table: M_BRH_Bone vertex colour G = marrow) on
//                     the fracture walls, the inner table inside; plus brain pieces (soft, convoluted blobs). Thicknesses
//                     and counts come from Config/BRData/Human/gore.json.
#pragma once

#include "CoreMinimal.h"
#include "DynamicMesh/DynamicMesh3.h"

namespace BRGore
{
	/** CPU copy of one skeletal mesh's LOD0 in its reference pose (game thread, once per asset). */
	struct FSkinSource
	{
		FName MeshName;
		TArray<FVector3f> Pos, Nrm;
		TArray<FVector2f> UV0, UV1;
		TArray<FIntVector4> Bones;     // per vertex: up to 4 influences, indices into BoneNames
		TArray<FVector4f> Weights;     // normalised
		TArray<int32> Tris;            // 3 per triangle (index into Pos)
		TArray<int32> TriSlot;         // material slot per triangle
		TArray<FName> SlotNames;       // material slot names of the mesh
		TArray<FName> BoneNames;       // influence bones (compact)
		TArray<FTransform> BoneRefCS;  // reference-pose component-space transform of each influence bone (this mesh's skeleton)
		int32 NumTris() const { return TriSlot.Num(); }
		int32 FindSlot(FName Slot) const { return SlotNames.IndexOfByKey(Slot); }
	};
	using FSkinSourcePtr = TSharedPtr<const FSkinSource, ESPMode::ThreadSafe>;

	/** One source of a posed build. Skin[i] = RefCS(BoneNames[i])^-1 * Pose(BoneNames[i]) in the leader's component space
	 *  (rows: UE row-vector convention, p' = p * M). SlotMap: source slot -> output material id (-1 = drop the triangles). */
	struct FPoseInput
	{
		FSkinSourcePtr Src;
		TArray<FMatrix44f> Skin;
		TArray<int32> SlotMap;
	};

	struct FPosedMeshOpts
	{
		double WeldCm = 0.02;          // vertices of different sources closer than this become one (sections share their seams)
		bool bWeld = true;
		FVector2f UV2 = FVector2f(1.f, 0.f);          // pulp layer of the original surface (cut faces get pulp.fleshLayer)
		FVector4f Color = FVector4f(0.f, 0.f, 0.f, 1.f);
	};

	struct FPosedStats
	{
		int32 Verts = 0, Tris = 0, Welded = 0, NonManifold = 0, Dropped = 0;
		double SignedVolumeCm3 = 0.0, AreaCm2 = 0.0;
		bool bFlipped = false;
	};

	/** Skins In into Out (cleared) in the leader's component frame. Returns false when nothing was built. */
	bool BuildPosedMesh(const TArray<FPoseInput>& In, UE::Geometry::FDynamicMesh3& Out, const FPosedMeshOpts& O, FPosedStats* Stats = nullptr);

	/** Material ids of the head pieces (the caller's material list). */
	struct FHeadParams
	{
		int32 Plates = 12;             // scalp + calvarium plates
		double ExitShare = 0.5;        // share of the plate seeds placed near the exit (the burst side is broken finest)
		double ExitRadiusCm = 7.0;
		double SizeJitter = 0.35;      // weighted-Voronoi jitter (unequal fragment sizes)
		double ScalpCm = 0.6;          // scalp (skin + subcutis + galea), 3-8 mm
		double BoneCm = 0.65;          // calvarium (outer table + diploe + inner table), adult mean ~6-7 mm
		double MinPlateCm2 = 6.0;      // smaller patches merge into their neighbour
		int32 SmoothIters = 2;         // inner-surface smoothing (ears / nose do not self-intersect)
		int32 BrainPieces = 5;
		double BrainKg = 1.1;          // brain mass thrown as pieces (adult brain ~1.3-1.4 kg; the rest pulps to spray)
		double BrainDensity = 1040.0;  // kg/m3
		double BrainSquash = 0.85;     // blob shape (z / x)
		double ScalpDensity = 1100.0, BoneDensity = 1750.0;
		double FleshMaxDepthCm = 6.0;  // M_BRH_Flesh MaxDepth (vertex colour R = depth / MaxDepth)
		int32 MatSkin = 0, MatScalp = 1, MatBone = 2, MatBrain = 3, MatHair = 4;
		int32 MaxPieceTris = 0;        // plates above this are simplified (BRMeshOps::Decimate) before the hair is added
		uint32 Seed = 1;
		FVector3d Exit = FVector3d::Zero();   // exit (or the deepest point) of the channel, head mesh frame
		FVector3d Entry = FVector3d::Zero();
		FVector3d Up = FVector3d::ZAxisVector; // the head's up axis now (head mesh frame)
		double BrainUpCm = 2.0;                // cranial cavity centre above the skin-surface centroid (face / neck pull it down)
	};

	struct FHeadPiece
	{
		UE::Geometry::FDynamicMesh3 Mesh;   // in the head mesh's frame (the body component frame)
		FVector3d Centre = FVector3d::Zero();
		double VolCm3 = 0.0, MassKg = 0.0, AreaCm2 = 0.0;
		bool bBrain = false;
	};

	struct FHeadStats
	{
		int32 Plates = 0, Brain = 0, Tris = 0, HairTris = 0;
		double PlateKg = 0.0, BrainKg = 0.0;
		FVector3d CraniumCentre = FVector3d::Zero();
	};

	/** Skull plates + brain pieces from the posed, welded head skin (only skin triangles). */
	/** Hair (optional): the posed hair cards; each card triangle goes with the plate of the nearest scalp triangle (open,
	 *  two-sided geometry appended to that plate with material MatHair), so scalp fragments keep their hair. */
	bool BuildHeadPieces(const UE::Geometry::FDynamicMesh3& HeadSkin, const FHeadParams& P, TArray<FHeadPiece>& Out, FHeadStats* Stats = nullptr,
	                     const UE::Geometry::FDynamicMesh3* Hair = nullptr);

	/** Signed volume / area of a mesh (cm3 / cm2). */
	FVector2d VolumeArea(const UE::Geometry::FDynamicMesh3& M);
}
