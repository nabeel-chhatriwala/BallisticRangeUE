// Shared destruction types (LEAD-owned; agents do not edit - ask the lead). See CONTRACT.md.
#pragma once
#include "CoreMinimal.h"

class UMaterialInterface;

enum class EBRDestMat : uint8
{
	SteelPlate,   // thick hard steel (targets, plates, I-beams): craters / splash, no holes below AP-class energy
	SheetMetal,   // containers, roofing, drums, jerrycans, vehicles: dents + punched holes with petals
	Wood,         // splintered entry / bigger exit, splits along the grain, members snap
	Concrete,     // spall crater, cracks, chunks break off with repeated hits; also brick / cinder block
	Stone,        // rocks, boulders: chips, large hits split
	Glass,        // shatters into shards
	Ceramic,      // brittle, shatters (insulators, pots, lamps)
	Plastic,      // hole + local cracking, light objects fly
	Rubber,       // tyres: small self-closing hole, little deformation
	Soft,         // sandbags, tarp, fabric, sacks, paper, cardboard: hole / tear
	Foliage,      // trunks / branches (wood), leaves pass through
	Soil,         // terrain, berms: dug (WAVE 3: landscape -> TERRAIN deformable patches; soil meshes such as berms -> the
	              // normal pipeline with MATS' crater/dig generator). Was "crater FX only, never a mesh edit" before wave 3.
};

struct FBRDestHit
{
	FVector PointCm = FVector::ZeroVector;      // world
	FVector Normal = FVector::UpVector;         // world surface normal at entry
	FVector Dir = FVector::ForwardVector;       // unit bullet direction
	float SpeedMs = 0.f;
	float MassKg = 0.f;
	float DiameterM = 0.f;
	float EnergyJ = 0.f;                        // kinetic energy at this surface
	/** Data-driven material (Config/BRData/Materials/*.json). None = the archetype default; resolve with
	 *  BRData::ResolveMaterial(MaterialId, Archetype) (Data/BRGameData.h). Read tunables from it, not from code constants. */
	FName MaterialId;
	/** W6 ARMORY (ADD-only): cartridge id fired (Config/BRData/Human/cartridges.json: "556_m193" ...). None = unknown, the
	 *  consumer falls back to matching by MassKg / DiameterM. Copied along with the struct. */
	FName AmmoId;
};

/** Result of the terminal-ballistics model for one surface. */
struct FBRPenetration
{
	bool bPerforates = false;
	float DepthCm = 0.f;             // penetration depth into this material (<= thickness if perforating)
	float DepositedJ = 0.f;          // energy left in the object
	float ExitSpeedMs = 0.f;         // 0 if stopped
	float EntryRadiusCm = 0.f;       // visible damage radius at entry
	float ExitRadiusCm = 0.f;        // at exit (wood / concrete are larger)
};
