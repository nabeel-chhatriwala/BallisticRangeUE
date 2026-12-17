// W7 SLICE: worker-thread geometry of a through cut (no UObject): posed skin + clothing of the sections the sheet crosses,
// plane cut keeping the far side, cap fill, cap UVs, and the cap texture rasterised from WOUND's anatomy at that plane.
#pragma once
#include "CoreMinimal.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Human/BRGoreMesh.h"
#include "Human/BRWoundAnatomy.h"

namespace BRSliceGeom
{
	struct FJobIn
	{
		TArray<BRGore::FPoseInput> SkinIn, RestIn;   // slot maps already map to the global material ids (-1 = drop)
		FVector3d PlaneP = FVector3d::Zero();         // leader component frame
		FVector3d FarN = FVector3d::ZAxisVector;      // the removed / severed side is dot(x - P, FarN) > 0
		int32 CapSlot = 0;
		bool bPieceCapOut = true;   // W11 FLOAT: wind the piece's own cap to face out of the piece (br.slice.PieceCapOut)
		bool bStumpCapOut = true;   // W11 FLOAT: wind the stump cap to face out of the stump (br.slice.StumpCapOut)
		FBRAnatomyModel Anatomy;                      // copy of the WOUND anatomy in the pose of the cut
		FTransform LeaderToWorld;
		float TexelCm = 0.16f, SkinCm = 0.2f, FatCm = 1.0f;
		int32 MaxRes = 256;
		uint32 Seed = 1;
	};
	struct FJobOut
	{
		bool bOk = false;
		FString Why;
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Severed;      // far skin + cap + far clothing, leader frame
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> SurvivorCap;   // the cap again, facing +FarN, leader frame
		TArray<FColor> Pix, NormPix;   // colour, tangent-space normal (relief)
		int32 W = 0, H = 0;
		FVector3d CapMin = FVector3d::Zero(), CapMax = FVector3d::Zero();
		double VolCm3 = 0.0, WorkerMs = 0.0;
		int32 CapTris = 0, SeveredTris = 0;
	};
	void Run(const FJobIn& In, FJobOut& Out);

	/** Coiled small bowel (~2.8 cm tube, many loops in a pile of about 26 x 20 x 9 cm) or a haustrated large-bowel segment (~6 cm). Local frame,
	 *  cm, +Z up. UV: u along the tube / 4 cm, v around. */
	void BuildBowelMass(UE::Geometry::FDynamicMesh3& M, double LenCm, uint32 Seed, int32 MatId, bool bLarge);
	/** Gaping incision insert: elliptical dished patch (X along the incision, Z out of the skin), raised lips, UV = radial layers. */
	void BuildGape(UE::Geometry::FDynamicMesh3& M, double LenCm, double WidthCm, double DepthCm, int32 MatId);
	/** Textures: wet tan-pink bowel with fine vessels; radial incision layers (skin edge, fat, muscle, bowel / peritoneum). */
	void MakeBowelTexture(TArray<FColor>& Out, int32 W, int32 H, uint32 Seed, bool bLarge);
	void MakeGapeTexture(TArray<FColor>& Out, TArray<FColor>& Nrm, int32 N, uint32 Seed, bool bBowelInside);

	/** Wet, glossy intestine loop (sweep of a circle along a wavy path); leader-independent local frame, cm. */
	void BuildBowelLoop(UE::Geometry::FDynamicMesh3& M, double LenCm, double RadiusCm, uint32 Seed, int32 MatId);
}
