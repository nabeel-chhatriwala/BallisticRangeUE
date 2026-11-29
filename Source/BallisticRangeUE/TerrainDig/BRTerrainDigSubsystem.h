// WAVE 3 real terrain deformation (declared by LEAD; agent TERRAIN owns TerrainDig/** and may ADD members, keeping this
// public API). See Destruction/CONTRACT.md "WAVE 3".
//
// The landscapes (Landscape_RangeNear 0.25 m Nanite, Landscape_Range 2 m) cannot be edited at runtime in -game (Nanite
// keeps drawing the old mesh, landscape collision updates are editor-only). Instead, where the ground is hit, a
// deformable PATCH (UDynamicMeshComponent heightfield tile, ~4 x 4 m at ~5 cm, matching the landscape surface) takes over:
// craters are dug into it on a worker (accumulating depth, rim lift, a bedrock limit), soil clumps are thrown as real
// fragments (UBRDestructionSubsystem::SpawnFragment, material soil_clump), the landscape's collision gets holes under the
// patch (Chaos heightfield swap) and its rendering is masked there (hole-mask render target in the landscape material).
// Soil MESHES (berms B_0 / B_1) are not handled here: they dig through the normal destruction pipeline (MATS generator).
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Destruction/BRDestructionTypes.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "BRTerrainDigSubsystem.generated.h"

namespace BRTerrain { struct FDig; }   // TERRAIN: TerrainDig/BRTerrainDigInternal.h

UCLASS()
class BALLISTICRANGEUE_API UBRTerrainDigSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRTerrainDigSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	static UBRTerrainDigSubsystem* Get(const UObject* WorldContext);

	/** A bullet struck the ground (a landscape, or one of our patches). Called by UBRDestructionSubsystem::HandleHit for
	 *  Soil hits that are not soil meshes. Returns true if handled (FX done, Out filled: soil stops or slows the bullet). */
	bool OnSoilHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, FBRHitResponse& Out);
	/** Blast crater (called from UBRDestructionSubsystem::ApplyBlast for blasts near the ground). */
	void OnBlast(const FVector& PosCm, float TntKg);
	/** Is C one of our patches (bullet traces / classification treat it as soil ground)? */
	bool IsPatch(const UPrimitiveComponent* C) const;
	/** Key H: removes every patch, restores landscape collision and the hole mask. */
	void ResetAll();

	// ─── TERRAIN additions (agent TERRAIN; implementation in TerrainDig/*.cpp) ───────────────────────────────────────
	virtual void Deinitialize() override;
	/** Ground height (world cm) at XY: our patches first, else the landscape collision. */
	bool GroundHeight(const FVector2d& XY, double& OutZ) const;
	/** Console / tests (br.terrain.*). */
	FString StatsString() const;
	void ConsoleCmd(const FString& Cmd, const TArray<FString>& Args);
	int32 NumPatches() const;

private:
	TSharedPtr<struct FBRTerrainState> St;   // non-UObject state (BRTerrainDigSubsystem.cpp)
	UPROPERTY(Transient) TObjectPtr<AActor> Host;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Keep;   // patch material, masks, MPC, test bodies
	struct FBRTerrainState& S();
	bool Enabled(FString* OutWhy = nullptr);
	void EnsureScanned();
	AActor* GetHost();
	bool DigCrater(int32 Land, const BRTerrain::FDig& D);
	void LaunchJob();
	void ApplyJob();
	void TickCollision();
	void TickHoles();
	void EvictTile(const FIntVector& Key);
	void WakeBodies(const FBox& Box);
	void SpawnClumps(const FVector& At, const FVector& Up, const FVector& Kick, int32 Count, double RMinCm, double RMaxCm, double SpeedMs, double MaxCm3);
	void TickTests(float Dt);
	int32 LandOf(const UPrimitiveComponent* C, const FVector& P) const;
	void SettleInstances(const FBox2d& Box);
	void RestoreInstances();
};
