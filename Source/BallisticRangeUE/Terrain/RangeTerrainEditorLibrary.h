// Range terrain port helpers (terrain agent). Editor-only functionality, called from Python
// (unreal.RangeTerrainEditorLibrary.*) by the build scripts in C:\Users\confido_employee\ue_scripts\terrain\.
// In non-editor builds every function is a no-op stub (bodies compiled out with WITH_EDITOR).
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "RangeTerrainEditorLibrary.generated.h"

class ALandscape;
class UMaterialInterface;
class UTexture2D;
class UTexture2DArray;

UCLASS()
class URangeTerrainEditorLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Spawns an ALandscape in World and imports a raw little-endian uint16 heightmap (Size x Size, row-major,
	 * index = Y * Size + X; X = landscape local X = column). Optional HoleRawPath: Size x Size uint8, 255 = visibility
	 * hole (needs HoleMaterial with a LandscapeVisibilityMask node). Returns the landscape or null.
	 */
	UFUNCTION(BlueprintCallable, Category = "RangeTerrain")
	static ALandscape* CreateLandscapeFromRaw(UWorld* World, const FString& HeightRawPath, int32 Size, int32 SectionsPerComponent,
		int32 QuadsPerSection, FVector Location, FVector Scale, UMaterialInterface* Material, UMaterialInterface* HoleMaterial,
		const FString& HoleRawPath, const FString& Label);

	/** Creates (or overwrites) a Texture2DArray asset at PackagePath (e.g. /Game/Range/Terrain/Textures/TA_Albedo) from equal-size slices. */
	UFUNCTION(BlueprintCallable, Category = "RangeTerrain")
	static UTexture2DArray* CreateTextureArray(const TArray<UTexture2D*>& Slices, const FString& PackagePath, bool bSRGB, bool bNormalMapLikeData);

	/** Blocks until all shader / texture / mesh / distance-field compilation has finished. */
	UFUNCTION(BlueprintCallable, Category = "RangeTerrain")
	static void FinishAllCompilation();

	/** Forces the landscape edit-layer merge (GPU) so the final heightmaps / collision are up to date. */
	UFUNCTION(BlueprintCallable, Category = "RangeTerrain")
	static bool ForceLandscapeUpdate(ALandscape* Landscape);

	/**
	 * Off-screen still: renders World from a transient SceneCapture2D (final tonemapped colour, post-process volumes
	 * applied, persistent view state so auto-exposure / Lumen / TAA history converge over WarmupFrames) and writes a PNG.
	 */
	UFUNCTION(BlueprintCallable, Category = "RangeTerrain")
	static bool CaptureView(UWorld* World, FVector Location, FRotator Rotation, float FOVDegrees, int32 Width, int32 Height,
		int32 WarmupFrames, const FString& PngPath);
};
