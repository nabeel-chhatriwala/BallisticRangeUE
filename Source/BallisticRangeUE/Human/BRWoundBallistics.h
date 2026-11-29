// W4 WOUND: per-segment tissue integrator (report phase 1). dE/dx = -(1/2 rho Cd A v^2 + R A) per tissue (Gaylord, Blair &
// Courtney 2013), with the bullet switching state at the neck (yaw), at the fragmentation velocity window and at a bone
// strike (energy loss, secondary bone fragments, deflection request). Outputs per channel piece the deposited energy,
// permanent (crush / torn / fragment-zone) and temporary cavity radii, plus a dense profile for off-axis checks.
// Pure (no UObject): deterministic from the seed; usable from tests and workers.
#pragma once
#include "CoreMinimal.h"
#include "Math/RandomStream.h"
#include "Human/BRWoundData.h"

/** One interval of the channel (in channel order; S in cm from the skin entry, clothing negative). */
struct FBRChannelPiece
{
	int32 Prim = INDEX_NONE;          // anatomy prim index (INDEX_NONE = layer / fill)
	FName Structure;
	FName Segment;                    // body segment (sever-energy accounting)
	const FBRTissueDef* Tissue = nullptr;
	float S0 = 0.f, S1 = 0.f;
	bool bWall = false;               // cortical wall of a shell
};

struct FBRPieceResult
{
	float DepositedJ = 0.f;
	float PermR = 0.f, TempR = 0.f;   // max in the piece, cm
	float DamagedVolCm3 = 0.f;        // integral of pi r_perm^2 ds
	float SpeedIn = 0.f, MaxForceN = 0.f;
	bool bReached = false;
};

struct FBRProfileSample
{
	float S = 0.f, ForceN = 0.f, SpeedMs = 0.f, YawDeg = 0.f;
	float CrushR = 0.f;               // crush + fragment / bone-fragment zones (cm)
	float TempR = 0.f;                // temporary cavity radius (cm)
};

class BALLISTICRANGEUE_API FBRBulletSim
{
public:
	void Init(const FBRCartridgeDef& Cart, const FBRBoneParams& Bone, float SpeedMs, float MassKg, int32 ClothLayers, uint32 Seed,
	          float E15Cm = 15.f);
	/** Integrates Pieces[First..] starting at S = FromS. Fills PieceOut (indexed like Pieces). Returns the index of the
	 *  piece where the bullet stopped / requested a deflection, or Pieces.Num() if it went through all of them. */
	int32 Run(const TArray<FBRChannelPiece>& Pieces, int32 First, float FromS, TArray<FBRPieceResult>& PieceOut);
	/** Clears a deflection request (the caller rebuilt the channel from DeflectS). */
	void AckDeflect() { bDeflectPending = false; }
	/** Radius of tissue torn by the temporary cavity for a tissue with this fail strain. */
	static float TearRadius(float TempR, float FailStrain);
	/** Profile lookup (nearest sample at or before S). */
	const FBRProfileSample* SampleAt(float S) const;

	// state
	const FBRCartridgeDef* C = nullptr;
	FBRBoneParams BoneP;
	FRandomStream Rng;
	float V = 0.f, E = 0.f, M = 0.f, D = 0.f, Len = 0.f, Yaw = 0.f, SoftS = 0.f, Neck = 0.f, V0 = 0.f, M0 = 0.f, E0 = 0.f;
	float FragRoll = 0.f;
	bool bFragRolled = false, bFragmented = false, bYawed = false, bBoneStrike = false, bStopped = false;
	float FragE = 0.f, FragLeft = 0.f, FragZone = 0.f, FragZoneLen = 0.f, FragS0 = 0.f, FragExitJ = 0.f;
	float BoneFragR = 0.f, BoneFragEnd = -1.f;
	float BoneEnergyJ = 0.f;          // energy deposited in the current bone run
	float StopS = 0.f, LastS = 0.f;
	bool bDeflectPending = false;
	float DeflectS = 0.f, DeflectDeg = 0.f, DeflectRollDeg = 0.f;
	int32 Deflections = 0;
	// stats
	float E15J = 0.f, E15Cm = 15.f, PeakForceN = 0.f, PeakForceS = 0.f, MaxTempR = 0.f, MaxTempS = 0.f, MaxPermR = 0.f;
	float EntryDiamMm = 0.f;
	TArray<FBRProfileSample> Profile;

private:
	void Area(float& OutA, float& OutCd) const;
	void Step(const FBRTissueDef& T, bool bBone, float H, float S, FBRPieceResult& R);
	int32 CurBonePrim = INDEX_NONE;
};
