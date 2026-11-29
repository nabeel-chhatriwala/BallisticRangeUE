// WAVE 4 human targets: shared records (LEAD-owned; areas ADD fields only with a board note). See CONTRACT.md "WAVE 4"
// and the research report /home/confido_employee/reports/Realistic gunshot wound simulation.md (sections and the
// seven-phase plan). One FBRWoundEvent connects every system: WOUND fills it per bullet, BLOOD / BODYPHYS / GORE / the
// physiology consume it; FBRVitals is published every tick by WOUND's physiology.
#pragma once
#include "CoreMinimal.h"

class USkeletalMeshComponent;

/** Tissue classes of the anatomy map (Config/BRData/Human/tissues.json holds their ballistic / bleeding numbers). */
enum class EBRTissue : uint8
{
	Skin, Fat, Muscle, CorticalBone, CancellousBone, Lung, Heart, Liver, Spleen, Kidney, Bowel, Stomach, Brain, BrainStem,
	SpinalCord, Artery, Vein, Cartilage, Clothing, Other
};

/** One anatomical structure the wound channel crossed (in channel order). */
struct FBRWoundSegment
{
	FName Structure;                  // anatomy.json id ("heart", "aorta", "femur_l", "liver", "jacket" ...)
	EBRTissue Tissue = EBRTissue::Muscle;
	float EntryCm = 0.f;              // distance along the channel from the skin entry
	float ExitCm = 0.f;
	float PermRadiusCm = 0.f;         // permanent cavity (crush) radius in this segment
	float TempRadiusCm = 0.f;         // temporary cavity radius (damages inelastic tissue only)
	float DepositedJ = 0.f;
	bool bDestroyed = false;          // functionally destroyed (comminuted bone, transected vessel, macerated organ)
};

enum class EBRBleedKind : uint8 { Capillary, Venous, Arterial, Organ };
enum class EBRBleedTarget : uint8 { External, Thorax, Abdomen, Pelvis, Cranial, Pericardium, Tissue };

/** One leak the wound opened (pressure-driven: flow = f(MAP, orifice), capped at the vessel's baseline flow). */
struct FBRBleed
{
	FName Vessel;                     // anatomy id ("femoral_artery_l", "liver_parenchyma", "muscle_thigh_l" ...)
	EBRBleedKind Kind = EBRBleedKind::Venous;
	EBRBleedTarget Target = EBRBleedTarget::External;
	float HoleAreaMm2 = 0.f;          // leak orifice
	bool bTransected = false;         // complete transection (retraction / spasm) vs partial (keeps bleeding)
	float BaselineFlowMlMin = 0.f;    // the vessel's normal flow: caps the leak
	FName Bone;                       // bone the opening moves with (emitters, masks)
	FVector BoneLocalPos = FVector::ZeroVector;   // external opening, bone-local (cm)
	bool bAtExit = false;             // opening at the exit wound (else entry)
};

/** Everything one bullet did to one human. */
struct FBRWoundEvent
{
	int32 Id = 0;                     // per target, increasing
	double Time = 0.0;                // world seconds
	FName Weapon;                     // gun id (p17, ar15, m700, m82 ...)
	FName Cartridge;                  // cartridges.json id
	// entry / exit (world, at the moment of the hit) and the same points in reference (bind) pose component space, for
	// seam-free UV-space mask splats through the bind-pose position maps
	FVector EntryWorld = FVector::ZeroVector, EntryNormal = FVector::UpVector;
	FVector ExitWorld = FVector::ZeroVector, ExitNormal = FVector::UpVector;
	FVector DirWorld = FVector::ForwardVector;
	FName EntryBone, ExitBone;
	FVector EntryRefPose = FVector::ZeroVector, ExitRefPose = FVector::ZeroVector;
	bool bExit = false;
	// bullet
	float ImpactSpeedMs = 0.f, ExitSpeedMs = 0.f, BulletMassKg = 0.f, BulletDiameterM = 0.f;
	FVector MomentumDepositedNs = FVector::ZeroVector;   // world, N*s (momentum in - momentum out)
	float DepositedJ = 0.f;
	bool bYawed = false, bFragmented = false, bBoneStrike = false;
	float EntryWoundMm = 0.f, ExitWoundMm = 0.f;         // visible wound diameters (skin)
	// channel / bleeds
	TArray<FBRWoundSegment> Channel;
	TArray<FBRBleed> Bleeds;
	// flags for the clocks / reactions
	bool bCNS = false;                // brain / brain stem / upper cord: instant incapacitation candidate
	FName CordLevel;                  // "C1".."L5" if the cord was hit
	bool bStructural = false;         // load-bearing bone lost (femur, tibia, pelvis, spine): the limb gives way
	FName StructuralBone;
	bool bPsychStop = false;          // the psychological-stop roll succeeded (FBI 1989: "probably the most important" torso factor)
	// gore gate inputs (energy deposited per segment / bone destruction), for GORE
	FName SeverJoint;                 // authored sever point the integrator says is destroyed (NAME_None = none)
	float SeverEnergyJ = 0.f;
};

enum class EBRConsciousness : uint8 { Alert, Impaired, Unconscious, Dead };

/** One live leak (WOUND's physiology, every tick): BLOOD places its arterial / venous emitters per opening from these. */
struct FBRLeakFlow
{
	int32 WoundId = 0;                // FBRWoundEvent::Id
	int32 BleedIndex = 0;             // index into that event's Bleeds
	EBRBleedKind Kind = EBRBleedKind::Venous;
	bool bExternal = true;            // false: into a cavity (not rendered as outflow)
	float FlowMlMin = 0.f;            // current flow (pressure-driven)
	FName Bone;                       // opening moves with this bone
	FVector BoneLocalPos = FVector::ZeroVector;
};

/** Published every tick by WOUND's physiology (pressure-driven leak model, ATLS classes, baroreflex). */
struct FBRVitals
{
	float BloodVolumeMl = 5000.f;     // V
	float BloodVolume0Ml = 5000.f;    // V at spawn (70 / 65 mL/kg, or Nadler)
	float MAPmmHg = 93.f;             // mean arterial pressure
	float HeartRate = 72.f;
	float CardiacOutputLMin = 5.6f;
	float ExternalBleedMlMin = 0.f;   // to the outside (BLOOD spawns / pools exactly this)
	float InternalBleedMlMin = 0.f;
	int32 ShockClass = 0;             // ATLS 0 (none) .. 4
	EBRConsciousness State = EBRConsciousness::Alert;
	double TIncap = -1.0;             // world time of incapacitation (-1 = not yet)
	double TDeath = -1.0;
	FName IncapCause;                 // "cns", "circulatory", "hypovolemia", "psych", "structural" ...
	bool bCanStand = true;            // false: legs give way (structural / unconscious)
	bool bCanUseArmL = true, bCanUseArmR = true;
	float Tone = 1.f;                 // 0..1 muscle tone for BODYPHYS (1 alert, falls with consciousness)
	/** Live leaks (WAVE 4 ADD, WOUND request 19:40): the sum of the external FlowMlMin equals ExternalBleedMlMin. */
	TArray<FBRLeakFlow> Leaks;
};

DECLARE_MULTICAST_DELEGATE_OneParam(FBROnHumanWound, const FBRWoundEvent& /*Wound*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FBROnHumanIncap, FName /*Cause*/, bool /*bInstant*/);
DECLARE_MULTICAST_DELEGATE(FBROnHumanDeath);
/** GORE: a limb came off at Joint; Part is the severed piece (null if it went straight to the destruction pipeline). */
DECLARE_MULTICAST_DELEGATE_TwoParams(FBROnHumanSever, FName /*Joint*/, USkeletalMeshComponent* /*Part*/);
