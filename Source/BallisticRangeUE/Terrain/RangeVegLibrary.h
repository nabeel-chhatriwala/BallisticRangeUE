// VEG2 (ground + vegetation agent) editor/runtime helpers, called from Python (unreal.RangeVegLibrary.*) by the scripts in
// C:\Users\confido_employee\ue_scripts\veg2\. Offscreen SceneCapture stills have no streaming views, so landscape grass
// (LandscapeGrassType instances) is never generated for them; RegenerateGrassAround builds it synchronously for given cameras.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RangeVegLibrary.generated.h"

UCLASS()
class URangeVegLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Regenerates landscape grass synchronously around Cameras (world cm). Returns the number of grass instances afterwards. */
	UFUNCTION(BlueprintCallable, Category = "RangeVeg")
	static int32 RegenerateGrassAround(UWorld* World, const TArray<FVector>& Cameras, bool bFlush);

	/** Editor only: synchronously builds the landscape grass (density) maps of all components (no-op in non-editor builds). */
	UFUNCTION(BlueprintCallable, Category = "RangeVeg")
	static void BuildGrassMaps(UWorld* World);

	/** Debug: per landscape proxy, grass components (mesh, instance count, world z range of a sample). */
	UFUNCTION(BlueprintCallable, Category = "RangeVeg")
	static FString DescribeGrass(UWorld* World);

	/** Number of landscape grass instances currently built (all landscape proxies). */
	UFUNCTION(BlueprintCallable, Category = "RangeVeg")
	static int32 CountGrassInstances(UWorld* World);
};
