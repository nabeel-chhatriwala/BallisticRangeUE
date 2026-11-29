// BRLookDevLibrary.h -- RENDER2 offscreen look-dev stills (Python: unreal.BRLookDevLibrary.capture_view_ex).
// Same as URangeTerrainEditorLibrary::CaptureView but with a selectable render-target encoding:
//   Mode 0: 8-bit sRGB target (what CaptureView does)          Mode 1: 8-bit non-sRGB target, display gamma 2.2 (= game backbuffer)
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "BRLookDevLibrary.generated.h"

UCLASS()
class UBRLookDevLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "BR|LookDev")
	static bool CaptureViewEx(UWorld* World, FVector Location, FRotator Rotation, float FOVDegrees, int32 Width, int32 Height,
	                          int32 WarmupFrames, const FString& PngPath, int32 Mode);
};
