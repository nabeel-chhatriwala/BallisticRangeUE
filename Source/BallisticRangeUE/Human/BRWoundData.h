// W4 WOUND: the research-derived tables (Config/BRData/Human/{tissues, anatomy, cartridges, physiology}.json), parsed
// once per BRData::Version() (hot reload). Plain structs: safe to copy to workers. Sources are cited in the JSON.
#pragma once
#include "CoreMinimal.h"
#include "Human/BRHumanTypes.h"

struct FBRTissueDef
{
	FName Id;
	EBRTissue Class = EBRTissue::Muscle;
	float Rho = 1060.f;          // kg/m3, drag term
	float R = 2.0e6f;            // Pa, strength (Poncelet) term
	float FailStrain = 5.f;      // temporary-cavity tearing strain
	float Ec = 0.8f;             // J/cm3 deposited per cm3 of temporary cavity
	float OozeMlMinCm2 = 0.f;    // capillary bleeding per cm2 of channel wall
	bool bSoft = true;           // counts toward the neck distance
	bool bBone = false;
};

struct FBRBoneParams
{
	float FractureMs = 65.f, FractureJ = 1.1f;
	float SecFragCmPerSqrtJ = 0.12f, SecFragMaxCm = 4.5f, SecFragLenCm = 8.f;
	float DeflectDeg = 4.f, DeflectRefMs = 300.f, DeflectMaxDeg = 25.f;
	bool bYawOnStrike = true;
};

struct FBRCartridgeDef
{
	FName Id, Caliber, Gun;
	float MassKg = 0.008f, DiameterM = 0.009f, LengthM = 0.015f;
	float CdNose = 0.3f, CdSide = 0.35f, CdBase = 0.33f;
	float NeckCm = 10.f, YawRateDegCm = 10.f, YawMaxDeg = 180.f, TcMaxCal = 10.f, ClothNeckCm = 1.3f;
	bool bHandgun = false, bTest = false;
	bool bExpand = false;
	float ExpRatio = 1.f, ExpLenCm = 3.f, ExpCd = 0.4f, ExpVMin = 200.f;
	bool bFrag = false;
	float FragVLo = 0.f, FragVHi = 0.f, FragYawDeg = 70.f, FragRetained = 0.6f, FragDepthCm = 6.f, FragZoneCm = 3.f;
	// gelatin acceptance anchor (tests only; 0 = none)
	float AnchorV = 0.f, AnchorPeakN = 0.f, AnchorE15 = 0.f, AnchorDepthLo = 0.f, AnchorDepthHi = 0.f;
	float AnchorMaxCavLo = 0.f, AnchorMaxCavHi = 0.f, AnchorPermLoMm = 0.f, AnchorPermHiMm = 0.f;
};

enum class EBRPrimShape : uint8 { Ellipsoid, Capsule };
enum class EBRAnatRole : uint8 { Organ, Bone, Vessel, Cord, Brain, Region };

/** One analytic primitive of the anatomy map (reference-pose component space of the REFERENCE skeleton, cm). */
struct FBRAnatPrim
{
	FName Id, Bone, Segment;
	EBRPrimShape Shape = EBRPrimShape::Ellipsoid;
	EBRAnatRole Role = EBRAnatRole::Organ;
	FVector C = FVector::ZeroVector, Semi = FVector(1.f);    // ellipsoid
	FVector A = FVector::ZeroVector, B = FVector::ZeroVector; // capsule
	float Radius = 1.f;
	FName Tissue, WallTissue, HollowInner;
	float WallCm = 0.f;
	int32 HollowPriority = 2;         // priority of the hollow interior (spinal canal must beat the rib shell)
	TArray<FVector4> Clips;           // keep only where n . p + w >= 0 for every plane (reference pose; open costal margin, inlet)
	FQuat Rot = FQuat::Identity;      // ellipsoid axes orientation (set when mapped onto a skeleton whose limb points elsewhere)
	int32 Priority = 0;
	float Coverage = 1.f, CoveragePitchCm = 2.8f;
	// vessels
	bool bArtery = false;
	float FlowMlMin = 0.f;
	FName Hemo;
	EBRBleedTarget Target = EBRBleedTarget::External;
	bool bPulmonary = false;
	// organs / bones / CNS
	FName Organ, BoneClass, CordLevel;
	float VolumeCm3 = 0.f;
	uint8 Structural = 0;        // 1 legs, 2 left arm, 3 right arm
	float StructJ = 1e9f;
	uint8 Cns = 0;               // 1 cord, 2 brain, 3 brain stem
	bool bColumn = false;        // vertebra / arch / cord / sacrum: fitted to this body's back surface (columnFit)
	bool bColumnFollow = false;  // paravertebral (descending aorta, IVC, kidneys ...): moves with the fitted column
	float FrontFitCm = 0.f;      // > 0: centre fitted this deep under the front surface (sternum)
};

struct FBRClothLayer
{
	FName Id, Fabric;
	float Cm = 0.1f;
};

struct FBRAnatomyDef
{
	float RefHeightCm = 180.f, RefMassKg = 80.f, SkinCm = 0.2f, FatRefBmi = 24.7f;
	TMap<FName, float> FatCm;                  // area -> cm
	TMap<FName, FVector> RefBones;             // reference-skeleton bone positions the prims are expressed against
	TMap<FName, FName> BoneSegments;           // bone -> body segment
	TMap<FName, FName> SegmentAreas;           // segment -> area (fat / clothing)
	TMap<FName, TPair<FName, FName>> SeverPoints;
	TMap<FName, TArray<FBRClothLayer>> Clothing;   // area -> default garments
	TMap<FName, FName> BoneChildren;           // bone -> child joint defining the segment direction (limb-alignment rotation)
	TMap<FName, FName> LengthScaled;           // bones whose prims scale by their own segment length (limbs) instead of height
	struct FVariantAdjust
	{
		FVector TorsoCm = FVector::ZeroVector, HeadCm = FVector::ZeroVector;   // added in reference-pose space (+Y anterior)
		float HeadScale = 1.f;                                                  // extra scale of head-bone structures (skull size)
	};
	TMap<FName, FName> SegmentMapBone;         // segment -> bone its structures are placed against (torso: one rigid frame)
	bool bColumnFit = true;                    // fit the vertebral column to each body's physics hull (depth under the back skin)
	float ColumnDepthC = 4.5f, ColumnDepthT = 6.f, ColumnDepthL = 7.5f, ColumnMaxShiftCm = 8.f;
	TMap<FName, FVariantAdjust> VariantAdjust;  // variant id (or "default") -> calibration from br.human.Probe
	TArray<FBRAnatPrim> Prims;
	FName DefaultFill = TEXT("muscle");
	TMap<FName, float> StructureVolume;        // id -> cm3 (from the prims, or volumeCm3)
};

struct FBRHemoClass
{
	float PartialTauS = 0.f, TransectedTauS = 0.f, CMin = 1.f;   // tau 0 = no spontaneous haemostasis
};
struct FBROrganLeak
{
	float OrificeMm2PerCm3 = 0.05f, PresFrac = 0.4f, CapFrac = 1.f;
	bool bPulmonary = false, bWallHole = false;
};
struct FBRCavityDef
{
	float CapacityMl = 1000.f, MaxMmHg = 30.f, ExternalShare = 0.f, BreathingDegradeMl = 0.f;
};

struct FBRPhysioDef
{
	bool bNadler = true;
	float MlPerKgMale = 70.f, MlPerKgFemale = 65.f, Co0Male = 5.6f, Co0Female = 4.9f, Map0 = 95.f, Hr0 = 72.f, Cvp0 = 5.f;
	float UnstressedLoss = 0.52f, FillExp = 1.25f, PumpDestroyed = 0.08f, TamponadeMmHg = 15.f;
	float Nu = 4.f, Sat = 0.78f, KHR = 9.f, KSVR = 4.f, HrMaxMult = 1.72f, SvrMaxMult = 1.15f, HrMinMult = 0.6f, TauHrS = 3.f, TauSvrS = 12.f;
	float LdHi = 45.f, LdLo = 40.f, LdHrMax = 2.15f, LdSvrMax = 1.9f, LdRampS = 20.f, LdCollapseS = 8.f, ResetAfterS = 420.f, ResetFrac = 0.35f;
	float Cd = 0.3f, BloodRho = 1060.f, PulmonaryMmHg = 15.f, CapillaryFrac = 0.25f, VeinHydroFrac = 0.5f;
	bool bHydrostatic = true;
	float CapPartial = 1.f, CapTransectedExternal = 3.f, CapInternal = 1.f, TransectedBackBleed = 1.5f, StumpVeinCapFrac = 0.25f;
	TMap<FName, FBROrganLeak> Organs;
	float LowPressureGain = 1.5f;
	TMap<FName, FBRHemoClass> Hemo;
	TMap<uint8, FBRCavityDef> Cavities;        // EBRBleedTarget -> def
	float CppHi = 50.f, CppLo = 20.f, RecoverRate = 0.5f, O2ReserveLoS = 5.f, O2ReserveHiS = 15.f, ImpairedMap = 65.f, WakeMap = 65.f,
	      WakeAfterS = 30.f, BreathingRateMult = 1.5f;
	float FatalVolumeFrac = 0.5f, ArrestMap = 20.f, ArrestHoldS = 10.f, MassiveBrainFrac = 0.2f, PenetratingBrainMortality = 0.87f,
	      BrainDeathLoS = 120.f, BrainDeathHiS = 900.f,
	      CnsArrestLoS = 60.f, CnsArrestHiS = 240.f, ConcussionWakeLoS = 20.f, ConcussionWakeHiS = 120.f;
	float CerebrumPLo = 0.8f, CerebrumPHi = 0.95f, CerebrumFullFrac = 0.05f, ConcussionP = 0.2f, PsychA = 0.00434f, PsychN = 0.83f,
	      PsychK = 1.f, PsychDelayLoS = 0.2f, PsychDelayHiS = 1.5f, ResolveLo = 1.f, ResolveHi = 1.f, EvalWindowS = 30.f, E15Cm = 15.f;
	// blast
	float EardrumThrKPa = 34.5f, Eardrum50KPa = 103.f, LungThrKPa = 241.f, Lung50KPa = 552.f, Lethal50KPa = 552.f, RefDurationMs = 12.f,
	      DurationExp = 0.5f, LungBleedAt50 = 120.f, LungBleedMax = 600.f, BlastPsychP = 0.6f, PresentedAreaM2 = 0.7f, FragmentsPerKg = 400.f,
	      FragmentSpeedMs = 1200.f, FragmentDecayM = 12.f;
	int32 MaxFragmentHits = 12;
	FName FragmentCartridge = TEXT("frag_jar");

	const FBRHemoClass& HemoOf(FName Id) const;
	const FBRCavityDef& CavityOf(EBRBleedTarget T) const;
};

struct BALLISTICRANGEUE_API FBRWoundDataSet
{
	int32 Version = -1;
	TMap<FName, FBRTissueDef> Tissues;
	FBRBoneParams Bone;
	TMap<FName, FBRCartridgeDef> Cartridges;
	float MatchDiamTolM = 0.0004f, MatchMassTolFrac = 0.12f;
	FBRAnatomyDef Anatomy;
	FBRPhysioDef Phys;
	FString Errors;

	/** Tissue by id (muscle if unknown). */
	const FBRTissueDef& Tissue(FName Id) const;
	/** The game cartridge whose diameter / mass match the bullet (test loads excluded); null if none. */
	const FBRCartridgeDef* MatchCartridge(float MassKg, float DiameterM) const;
};

namespace BRWoundData
{
	/** Current tables (reparsed when BRData::Version() changed). Game thread. */
	BALLISTICRANGEUE_API const FBRWoundDataSet& Get();
	BALLISTICRANGEUE_API EBRTissue ParseTissueClass(const FString& S);
	BALLISTICRANGEUE_API EBRBleedTarget ParseTarget(const FString& S);
	BALLISTICRANGEUE_API const TCHAR* TargetName(EBRBleedTarget T);
	BALLISTICRANGEUE_API const TCHAR* KindName(EBRBleedKind K);
}
