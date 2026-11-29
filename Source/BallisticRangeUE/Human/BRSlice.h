// W7 SLICE: shared plain types of the human cutting system (Human/BRSlice*, Human/BRWoundBlade.cpp).
// Data: Config/BRData/Human/slice.json (hot reloaded through BRData::Version()).
#pragma once
#include "CoreMinimal.h"
#include "Human/BRHumanTypes.h"

class UBRWoundComponent;

namespace BRSlice
{
	/** slice.json, parsed once per BRData::Version(). */
	struct FCfg
	{
		int32 Version = -1;
		// cutting resistance of the sheet the blade makes, J per cm2 of cut surface (tissue id of tissues.json)
		TMap<FName, float> FractureJcm2;
		// wedge term: pressure (MPa = J/cm3) the displaced tissue pushes back with (x blade thickness at that depth)
		TMap<FName, float> WedgeMPa;
		float DefaultFractureJcm2 = 0.35f, DefaultWedgeMPa = 0.2f;
		float FrictionFactor = 1.15f;      // sliding friction on the flanks (multiplies the total)
		float StabFactor = 0.75f;          // a stab opens one slit (edge) while the spine only stretches
		float StabWidthCm = 2.9f;          // lateral extent of the thrust sheet (katana mihaba)
		float MinAlignment = 0.18f;        // below this the blade slaps flat: no cut
		float MaxDepthCm = 70.f;
		float RaySpacingCm = 1.0f;
		int32 MaxRays = 28;
		float OrganGapeCm = 0.15f;         // opened width of an incised organ wound (volume = area x this)
		float StabGapeCm = 0.35f;
		float ThroughMarginCm = 0.6f;      // depth margin that counts as 'all the way through'
		float LateralMarginCm = 1.2f;
		// visible cut
		int32 CapMaxRes = 256;
		float CapTexelCm = 0.16f;
		float SkinCm = 0.2f;
		FString CapMaterial = TEXT("/Game/BRHuman/Materials/M_BRH_Cap.M_BRH_Cap");
		FString FleshMaterial = TEXT("/Game/BRHuman/Materials/M_BRH_Flesh.M_BRH_Flesh");
		TMap<FString, FString> ClipMasters;   // master asset path -> clip master asset path
		bool bSurvivorCap = true;
		bool bGape = false;   // partial-cut incision insert (off: wound + blood + cloth mask only)
		bool bDumpCap = false;
		bool bBroadcastSever = true;
		bool bUseClipMasters = false;   // startup swap (BLOOD then falls back to its grey test materials): off; sections are swapped at the cut
		bool bLog = true;
	};
	BALLISTICRANGEUE_API const FCfg& Cfg();

	/** One structure the sheet crossed (aggregated per anatomy id). */
	struct FCutStruct
	{
		FName Id, Tissue;
		EBRTissue Class = EBRTissue::Muscle;
		uint8 Role = 0;                   // EBRAnatRole
		int32 Prim = INDEX_NONE;
		float AreaCm2 = 0.f;              // cut area inside the structure (sheet area)
		float FullAreaCm2 = 0.f;          // area the sheet would have inside it if cut all the way (to its far side)
		float Z0 = 1e9f, Z1 = 0.f;        // depth range along the axis
		float SpanCm = 0.f;               // lateral extent of the rays that crossed it
		float EnergyJ = 0.f;
		bool bThrough = false;            // cut all the way across it
		FVector PosW = FVector::ZeroVector;   // a point of the cut inside it (world)
	};

	/** What ComputeBladeWound found, for the visible cut (UBRSliceComponent). Game thread. */
	struct FBladeAnalysis
	{
		bool bValid = false;
		FVector PointW = FVector::ZeroVector;     // contact point (z = 0)
		FVector AxisW = FVector::ForwardVector;   // direction of the blade's travel (depth axis)
		FVector LatW = FVector::RightVector;      // along the sheet, perpendicular to the axis
		FVector NormalW = FVector::UpVector;      // sheet normal
		float L0 = 0.f, L1 = 0.f;                 // lateral extent of the sheet relative to PointW (cm)
		float DepthCm = 0.f;                      // depth reached
		float EntryL0 = 0.f, EntryL1 = 0.f;       // lateral extent of the body at the skin the blade met first (the incision length)
		float EntryZCm = 0.f;                     // depth of that skin along the travel from the contact plane
		float BodyDepthMinCm = 0.f, BodyDepthMaxCm = 0.f;   // body exit depth over the rays (min / max)
		bool bThrough = false;                    // the sheet separated the body (all rays through, lateral coverage complete)
		bool bStuck = false, bDeflected = false, bThrust = false;
		float EnergyAvailJ = 0.f, EnergyUsedJ = 0.f;
		float CutAreaCm2 = 0.f;
		FName StoppedBy;
		FName Bone;                               // hit body bone
		TArray<FCutStruct> Structs;
		FString Log;
	};

	/** The analysis of the last ComputeBladeWound on this component (game thread). */
	BALLISTICRANGEUE_API bool GetLastAnalysis(const UBRWoundComponent* W, FBladeAnalysis& Out);
	void SetLastAnalysis(const UBRWoundComponent* W, const FBladeAnalysis& A);
}
