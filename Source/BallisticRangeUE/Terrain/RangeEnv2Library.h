// ENV2 (environment detail round 2) editor helpers, called from Python (unreal.RangeEnv2Library.*) by the scripts in
// C:\Users\confido_employee\ue_scripts\env2\. Nanite landscape (for Nanite tessellation / displacement of the near field).
// Editor-only functionality (WITH_EDITOR); the functions are harmless no-ops in game builds.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RangeEnv2Library.generated.h"

class ALandscapeProxy;
class UMaterial;
class UMaterialExpression;

UCLASS()
class URangeEnv2Library : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Sets bEnableNanite (with the editor property-change path) on every landscape proxy whose label contains LabelSubstring
	 *  (empty = all). Returns the number of proxies changed. */
	UFUNCTION(BlueprintCallable, Category = "RangeEnv2")
	static int32 SetLandscapeNanite(UWorld* World, const FString& LabelSubstring, bool bEnable, float MaxEdgeLengthFactor = 16.0f);

	/** Builds (synchronously) the Nanite meshes of all Nanite-enabled landscape proxies. Returns the number of proxies that
	 *  have up-to-date Nanite meshes afterwards. */
	UFUNCTION(BlueprintCallable, Category = "RangeEnv2")
	static int32 BuildLandscapeNanite(UWorld* World, bool bForce);

	/** Editor only: overwrites the heights of the landscape whose label contains LabelSubstring (edit layer 0) with a raw
	 *  little-endian uint16 Size x Size file (same layout as the import data), then updates the layers content. */
	UFUNCTION(BlueprintCallable, Category = "RangeEnv2")
	static bool SetLandscapeHeightsFromRaw(UWorld* World, const FString& LabelSubstring, const FString& RawPath, int32 Size);

	/** Editor only: connects Expression (output 0) to the material's Displacement input (not exposed to Python as a
	 *  MaterialProperty), or disconnects it when Expression is null. */
	UFUNCTION(BlueprintCallable, Category = "RangeEnv2")
	static bool ConnectMaterialDisplacement(UMaterial* Material, UMaterialExpression* Expression);

	/** Debug: per landscape proxy, Nanite enabled / up to date / component count / material. */
	UFUNCTION(BlueprintCallable, Category = "RangeEnv2")
	static FString DescribeLandscapes(UWorld* World);
};
