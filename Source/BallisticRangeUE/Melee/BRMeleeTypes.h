// BRMeleeTypes.h — LEAD wave 7 (2026-11-28) contract between the melee weapon (W7 MELEE: Melee/**), object cutting
// (UBRDestructionSubsystem::ApplyBladeCut, implemented by MELEE in Destruction/BRDestructionSubsystem_Blade.cpp) and human
// cutting (W7 SLICE: Human/BRSlice*, UBRWoundComponent::ComputeBladeWound in Human/BRWoundBlade.cpp). ADD-only.
#pragma once

#include "CoreMinimal.h"

/** One blade contact, as the melee system measured it at the first frame of contact with a component. World space, cm. */
struct FBRBladeCut
{
	FName WeaponId;                          // "katana"
	TWeakObjectPtr<AActor> Instigator;
	FVector PointCm = FVector::ZeroVector;   // first contact point on the edge
	FVector EdgeStartCm = FVector::ZeroVector, EdgeEndCm = FVector::ZeroVector;   // edge segment overlapping the target
	FVector EdgeDir = FVector::ZeroVector;   // unit, along the edge (tsuba -> kissaki)
	FVector MotionDir = FVector::ZeroVector; // unit, velocity of the edge at the contact point
	FVector PlaneNormal = FVector::ZeroVector;   // unit, cut plane normal = normalize(EdgeDir x MotionDir)
	float SpeedMs = 0.0f;                    // edge speed at the contact point
	float EnergyJ = 0.0f;                    // kinetic energy the swing can still deliver at this point (blade + arms effective mass)
	float EffMassKg = 0.0f;                  // effective mass of blade + arms at the contact point
	float EdgeAlignment = 1.0f;              // 1 = blade plane exactly along the motion (clean cut / hasuji), 0 = flat slap
	float EdgeSharpness = 1.0f;              // 0..1 (edge radius / wear)
	float BladeThicknessMm = 7.0f;           // kasane near the contact
	float EdgeAngleDeg = 20.0f;              // included edge angle
	bool bThrust = false;                    // a stab along EdgeDir (PlaneNormal unused; depth along EdgeDir)
};

/** What the target did with the cut (drives the blade: follow-through, stuck, deflected, and the hit FX / sound). */
struct FBRBladeCutResult
{
	bool bCut = false;                       // material was separated along the plane (partially or fully)
	bool bSevered = false;                   // the cut went all the way through (two pieces)
	bool bStuck = false;                     // the blade stopped inside the material (bone, wood knot, ...)
	bool bDeflected = false;                 // glanced off (poor edge alignment / hard material)
	float DepthCm = 0.0f;                    // cut depth reached along MotionDir
	float EnergyUsedJ = 0.0f;                // energy absorbed by the target (blade continues with EnergyJ - EnergyUsedJ)
	FName StoppedBy;                         // material / tissue that stopped it ("bone_femur", "oak", ...)
};
