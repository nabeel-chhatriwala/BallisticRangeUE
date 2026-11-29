// BRTestLab.h -- TOOLS: "-BRLab" light test world for fast functional tests (T1 tier, see
// ~/.cache/ue_destruction/TESTING.md).
//
// With -BRLab on the command line, the game world's always-loaded sublevels listed in Config/BRData/testlab.json
// "dropLevels" (default: Range_Veg, Range_Detail, Range_Clutter = trees, scatter, clutter decals) are removed from the
// world BEFORE UEngine::LoadMap flushes level streaming, so they are never loaded. The landscape (Range_Terrain), the
// range itself (Range_Structures, Range_W3Hero), every subsystem, the player start and the data-driven layout stay, so
// destruction / humans / gore / blood / terrain digs behave as in Range_Main at the same world coordinates.
//   -BRLabKeep=Range_Veg,Range_Clutter   keep some of the default drops (e.g. COVERAGE tree tests)
//   -BRLabDrop=Range_Structures          drop more sublevels
// testlab.json "cvars" are applied at world init (e.g. grass.Enable 0). Log lines: "BRLAB ...".
// Without -BRLab this subsystem is never created (zero cost).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRTestLab.generated.h"

BALLISTICRANGEUE_API DECLARE_LOG_CATEGORY_EXTERN(LogBRTestLab, Log, All);

UCLASS()
class BALLISTICRANGEUE_API UBRTestLabSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** True when the process was started with -BRLab. */
	static bool IsLabMode();

	/** Short names of the sublevels this world dropped (br.lab.Info). */
	const TArray<FString>& GetDropped() const { return Dropped; }

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void PostInitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override
	{
		return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
	}

private:
	TArray<FString> Dropped;
	double InitSeconds = 0.0;
};
