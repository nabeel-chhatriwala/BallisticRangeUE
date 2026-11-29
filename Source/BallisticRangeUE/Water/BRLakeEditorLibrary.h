// LAKE agent: editor-only helpers called from Python (unreal.BRLakeEditorLibrary.*) by the scripts in
// C:\Users\confido_employee\ue_scripts\lake\ (terrain basin carve, instance removal). Harmless no-ops in game builds.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "BRLakeEditorLibrary.generated.h"

UCLASS()
class UBRLakeEditorLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Writes the landscape (label contains LabelSubstring) heights as raw little-endian uint16, row-major, full extent.
	 *  bFinal: merged result of all edit layers (else edit layer 0). Returns "sizeX sizeY minX minY" or "" on failure. */
	UFUNCTION(BlueprintCallable, Category = "BRLake")
	static FString ExportLandscapeHeights(UWorld* World, const FString& LabelSubstring, const FString& RawPath, bool bFinal);

	/** Overwrites the heights of the rectangle [X1..X2] x [Y1..Y2] (landscape vertex coordinates, inclusive) of edit
	 *  layer 0 from a raw uint16 file holding exactly that rectangle (row-major, Y rows). Updates the layers content. */
	UFUNCTION(BlueprintCallable, Category = "BRLake")
	static bool SetLandscapeHeightsRegion(UWorld* World, const FString& LabelSubstring, const FString& RawPath, int32 X1, int32 Y1, int32 X2, int32 Y2);

	/** Describes edit layers / transform of the landscape (debug). */
	UFUNCTION(BlueprintCallable, Category = "BRLake")
	static FString DescribeLandscape(UWorld* World, const FString& LabelSubstring);

	/** Removes the instances (indices) from an instanced static mesh component (sorted descending internally). */
	UFUNCTION(BlueprintCallable, Category = "BRLake")
	static int32 RemoveInstances(class UInstancedStaticMeshComponent* Component, const TArray<int32>& Indices);
};
