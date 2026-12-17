// BRModeSupport.h — W6 MODES: helpers shared by every range mode (ground / station / player placement, no-blocked-line
// placement of objects, procedural beep, scores file). Plain C++; no UObjects of its own.
#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Game/BRGameTypes.h"

class UWorld;
class AActor;
class ABRHumanTarget;

namespace BRModes
{
inline FText T(const FString& S) { return FText::FromString(S); }
inline FText T(const TCHAR* S) { return FText::FromString(FString(S)); }
FString FmtS(double Seconds);                       // "12.48 s"
FString FmtM(double Metres);                        // "7 m" / "1.2 km"
FBRHudLine Line(const FString& Label, const FString& Value, const FLinearColor& C = FLinearColor::White, bool bBig = false);

// ─── data ───────────────────────────────────────────────────────────────────────────────────────────────────────────
/** Config/BRData/Modes/<File> (cached by modification time). Null if missing / invalid. */
TSharedPtr<FJsonObject> LoadModeJson(const FString& File);

// ─── world ──────────────────────────────────────────────────────────────────────────────────────────────────────────
/** The bench: the PlayerStart named / tagged "Bench" (the shooting position every range coordinate is measured from). */
FVector Station(UWorld* W);
/** Ground height under (X, Y) (cm), found by a visibility trace from above; Fallback if nothing is hit. */
float GroundZ(UWorld* W, double X, double Y, float Fallback = 0.0f);
/** Moves the player to Xy (feet on the ground) and looks along YawDeg (0 = down-range, +X) / PitchDeg. */
void MovePlayer(UWorld* W, const FVector2D& Xy, float YawDeg, float PitchDeg = 0.0f);
FVector PlayerEye(UWorld* W);
/** Short procedural tone (square-ish beep / sine ping) through USoundWaveProcedural. No-op without an audio device. */
void PlayTone(UWorld* W, float Hz, float DurS, float Volume = 0.6f, bool bSquare = true);

// ─── line-of-fire-safe placement ────────────────────────────────────────────────────────────────────────────────────
/** A footprint seen from the station: no object may hide another from it. */
struct FOccluder
{
	FVector2D P = FVector2D::ZeroVector;
	float R = 30.0f;               // cm, half width
};
/** Range targets (all 16), plus the layout objects (melons, tables, BET) when bLayout, plus extra live humans. */
void CollectOccluders(UWorld* W, bool bLayout, TArray<FOccluder>& Out);
/** True if A and B overlap in the bearing seen from S (either would hide the other) or their footprints touch. */
bool Blocks(const FVector2D& S, const FOccluder& A, const FOccluder& B, float Margin = 1.15f);
bool Free(const FVector2D& S, const FOccluder& C, const TArray<FOccluder>& Existing);

struct FFormationItem
{
	float DistM = 10.0f;           // along the bearing from the station
	float LateralM = 0.0f;         // sideways (right +)
	float RadiusCm = 30.0f;
};
/** World XY of an item in a formation at Bearing (deg, 0 = +X, + = towards +Y). */
FVector2D FormationPoint(const FVector2D& S, float BearingDeg, const FFormationItem& It);
/** Scans bearings (starting at PreferDeg, alternating +/-, step StepDeg, within +/-MaxDeg) for the first formation in which
 *  every item is Free() against Existing and against the earlier items. false: none found (Out = PreferDeg). */
bool FindFormation(const FVector2D& S, const TArray<FFormationItem>& Items, const TArray<FOccluder>& Existing, float PreferDeg, float& OutBearing,
                   float StepDeg = 1.0f, float MaxDeg = 70.0f);

// ─── spawning ───────────────────────────────────────────────────────────────────────────────────────────────────────
/** UBRSpawnSubsystem::Spawn (non-layout record); the actor is tagged "BRModeProp". */
AActor* SpawnObj(UWorld* W, FName Id, const FVector& PosCm, float YawDeg, bool bSnap, const FRotator* FullRot = nullptr, const TSharedPtr<FJsonObject>& Over = nullptr);
void Despawn(UWorld* W, TArray<TWeakObjectPtr<AActor>>& List);
/** W12 SWEEP: a just-spawned person (not a mode prop) standing on a mode person's spot is removed (key-H / mode-start respawns of
 *  script-spawned people otherwise land on the mode person's head). Called by UBRModeSubsystem::Tick; throttled. */
void ResolveHumanStacks(UWorld* W);
/** "human_m01".. ids for a variant option ("mixed" | "male" | "female" | a spawnable id) cycling by Index. */
FName HumanSpawnId(const FString& VariantOpt, int32 Index);

// ─── humans ────────────────────────────────────────────────────────────────────────────────────────────────────────
struct FHumanSpot
{
	FVector2D Pos;
	float YawDeg = 0.0f;
	float DistM = 0.0f;
	FName SpawnId;
};
/** Human setup options: count 0..12, band, variants, arrangement (+ seed). Opts: key -> value (missing = defaults). */
void PlanHumans(UWorld* W, const TMap<FName, FString>& Opts, bool bAvoidLayout, TArray<FHumanSpot>& Out);
TArray<FBRModeOption> HumanOptionList();
ABRHumanTarget* SpawnHuman(UWorld* W, const FHumanSpot& Spot, TArray<TWeakObjectPtr<AActor>>& Track);

// ─── scores (Saved/BRData/scores.json) ──────────────────────────────────────────────────────────────────────────────
struct FScoreEntry
{
	double Best = 0.0;
	int32 Runs = 0;
	bool bHasBest = false;
};
/** Records Value under Key. bHigher: bigger is better (hit factor, points); else smaller (time). Returns true on a new best;
 *  Prev is the previous best (valid if bHadPrev). Persists immediately. */
bool RecordScore(const FString& Key, double Value, bool bHigher, double& Prev, bool& bHadPrev);
bool GetBest(const FString& Key, double& Best);
}
