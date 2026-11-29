// BRLookDevLibrary.cpp -- see BRLookDevLibrary.h (RENDER2 agent). Editor-only (WITH_EDITOR).
#include "Lighting/BRLookDevLibrary.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyLightComponent.h"
#include "ContentStreaming.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SceneCapture2D.h"
#include "Engine/SkyLight.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "TextureResource.h"
#if WITH_EDITOR
#include "AssetCompilingManager.h"
#endif

bool UBRLookDevLibrary::CaptureViewEx(UWorld* World, FVector Location, FRotator Rotation, float FOVDegrees, int32 Width, int32 Height,
                                      int32 WarmupFrames, const FString& PngPath, int32 Mode)
{
#if WITH_EDITOR
	if (!World || Width <= 0 || Height <= 0) { return false; }
	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	ASceneCapture2D* Actor = World->SpawnActor<ASceneCapture2D>(Location, Rotation, Params);
	if (!Actor) { return false; }
	USceneCaptureComponent2D* Capture = Actor->GetCaptureComponent2D();
	UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
	if (Mode == 1)
	{
		Target->TargetGamma = 2.2f;                                 // tonemapper encodes once (display gamma 2.2) ...
		Target->InitCustomFormat(Width, Height, PF_B8G8R8A8, true);  // ... into a NON-sRGB texture, like a game backbuffer
	}
	else
	{
		Target->InitCustomFormat(Width, Height, PF_B8G8R8A8, false);
	}
	Target->UpdateResourceImmediate(true);
	Capture->TextureTarget = Target;
	Capture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->bAlwaysPersistRenderingState = true;
	Capture->FOVAngle = FOVDegrees;
	Capture->ShowFlags.SetMotionBlur(false);
	Capture->ShowFlags.SetEyeAdaptation(true);
	for (TActorIterator<APostProcessVolume> It(World); It; ++It)
	{
		if (It->bUnbound && It->bEnabled)
		{
			Capture->PostProcessSettings = It->Settings;
			Capture->PostProcessBlendWeight = 1.0f;
			break;
		}
	}
	TArray<USkyLightComponent*> RealTime;
	for (TActorIterator<ASkyLight> It(World); It; ++It)
	{
		USkyLightComponent* Sky = It->GetLightComponent();
		if (Sky && Sky->bRealTimeCapture) { Sky->bRealTimeCapture = false; Sky->MarkRenderStateDirty(); RealTime.Add(Sky); }
		if (Sky) { Sky->RecaptureSky(); }
	}
	FAssetCompilingManager::Get().FinishAllCompilation();
	World->SendAllEndOfFrameUpdates();
	USkyLightComponent::UpdateSkyCaptureContents(World);
	FlushRenderingCommands();
	for (int32 Frame = 0; Frame < FMath::Max(1, WarmupFrames); ++Frame)
	{
		World->Tick(LEVELTICK_ViewportsOnly, 1.0f / 30.0f);
		World->SendAllEndOfFrameUpdates();
		if (World->Scene) { World->Scene->IncrementFrameNumber(); }
		Capture->CaptureScene();
		FlushRenderingCommands();
		if (Frame == 0 || Frame % 16 == 0)
		{
			FAssetCompilingManager::Get().FinishAllCompilation();
			IStreamingManager::Get().StreamAllResources(5.0f);
		}
		GFrameCounter++;
		GFrameNumber++;
		ENQUEUE_RENDER_COMMAND(BRLookDevBumpFrame)([](FRHICommandListImmediate&) { GFrameNumberRenderThread++; });
	}
	FlushRenderingCommands();
	for (USkyLightComponent* Sky : RealTime) { Sky->bRealTimeCapture = true; Sky->MarkRenderStateDirty(); }
	TArray<FColor> Pixels;
	FTextureRenderTargetResource* Res = Target->GameThread_GetRenderTargetResource();
	const bool bRead = Res && Res->ReadPixels(Pixels);
	Actor->Destroy();
	if (!bRead || Pixels.Num() != Width * Height) { return false; }
	for (FColor& C : Pixels) { C.A = 255; }
	TArray64<uint8> Png;
	FImageUtils::PNGCompressImageArray(Width, Height, TArrayView64<const FColor>(Pixels.GetData(), Pixels.Num()), Png);
	return FFileHelper::SaveArrayToFile(Png, *PngPath);
#else
	return false;
#endif
}
