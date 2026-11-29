// Range terrain port helpers (terrain agent) -- see RangeTerrainEditorLibrary.h
#include "Terrain/RangeTerrainEditorLibrary.h"

#if WITH_EDITOR
#include "Landscape.h"
#include "LandscapeProxy.h"
#include "LandscapeInfo.h"
#include "LandscapeLayerInfoObject.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "Engine/Texture2DArray.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/SceneCapture2D.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Materials/MaterialInterface.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetCompilingManager.h"
#include "ShaderCompiler.h"
#include "DistanceFieldAtlas.h"
#include "ContentStreaming.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "Components/SkyLightComponent.h"
#include "Engine/SkyLight.h"
#include "EngineUtils.h"
#include "Engine/PostProcessVolume.h"
#endif

#include UE_INLINE_GENERATED_CPP_BY_NAME(RangeTerrainEditorLibrary)

DEFINE_LOG_CATEGORY_STATIC(LogRangeTerrain, Log, All);

ALandscape* URangeTerrainEditorLibrary::CreateLandscapeFromRaw(UWorld* World, const FString& HeightRawPath, int32 Size, int32 SectionsPerComponent,
	int32 QuadsPerSection, FVector Location, FVector Scale, UMaterialInterface* Material, UMaterialInterface* HoleMaterial,
	const FString& HoleRawPath, const FString& Label)
{
#if WITH_EDITOR
	if (!World)
	{
		UE_LOG(LogRangeTerrain, Error, TEXT("CreateLandscapeFromRaw: no world"));
		return nullptr;
	}
	const int32 QuadsPerComponent = SectionsPerComponent * QuadsPerSection;
	if (QuadsPerComponent <= 0 || (Size - 1) % QuadsPerComponent != 0)
	{
		UE_LOG(LogRangeTerrain, Error, TEXT("CreateLandscapeFromRaw: size %d is not N * %d + 1"), Size, QuadsPerComponent);
		return nullptr;
	}
	TArray<uint8> Raw;
	if (!FFileHelper::LoadFileToArray(Raw, *HeightRawPath) || Raw.Num() != Size * Size * 2)
	{
		UE_LOG(LogRangeTerrain, Error, TEXT("CreateLandscapeFromRaw: cannot read %s (%d bytes, expected %d)"), *HeightRawPath, Raw.Num(), Size * Size * 2);
		return nullptr;
	}
	TArray<uint16> Heights;
	Heights.SetNumUninitialized(Size * Size);
	FMemory::Memcpy(Heights.GetData(), Raw.GetData(), Raw.Num());   // little-endian host

	TArray<FLandscapeImportLayerInfo> LayerInfos;
	if (!HoleRawPath.IsEmpty())
	{
		TArray<uint8> Holes;
		if (!FFileHelper::LoadFileToArray(Holes, *HoleRawPath) || Holes.Num() != Size * Size)
		{
			UE_LOG(LogRangeTerrain, Error, TEXT("CreateLandscapeFromRaw: cannot read hole mask %s"), *HoleRawPath);
			return nullptr;
		}
		check(ALandscapeProxy::VisibilityLayer);
		FLandscapeImportLayerInfo Vis(ALandscapeProxy::VisibilityLayer->GetLayerName());
		Vis.LayerInfo = ALandscapeProxy::VisibilityLayer;
		Vis.LayerData = MoveTemp(Holes);
		LayerInfos.Add(MoveTemp(Vis));
	}

	FActorSpawnParameters Params;
	Params.Name = MakeUniqueObjectName(World->PersistentLevel, ALandscape::StaticClass(), FName(*Label));
	ALandscape* Landscape = World->SpawnActor<ALandscape>(Location, FRotator::ZeroRotator, Params);
	if (!Landscape)
	{
		return nullptr;
	}
	Landscape->SetActorRelativeScale3D(Scale);
	Landscape->LandscapeMaterial = Material;
	Landscape->LandscapeHoleMaterial = HoleMaterial;
	Landscape->StaticLightingLOD = FMath::DivideAndRoundUp(FMath::CeilLogTwo((Size * Size) / (2048 * 2048) + 1), (uint32)2);

	TMap<FGuid, TArray<uint16>> HeightDataPerLayers;
	HeightDataPerLayers.Add(FGuid(), MoveTemp(Heights));
	TMap<FGuid, TArray<FLandscapeImportLayerInfo>> MaterialLayerDataPerLayers;
	MaterialLayerDataPerLayers.Add(FGuid(), MoveTemp(LayerInfos));

	const double T0 = FPlatformTime::Seconds();
	Landscape->Import(FGuid::NewGuid(), 0, 0, Size - 1, Size - 1, SectionsPerComponent, QuadsPerSection, HeightDataPerLayers, TEXT(""),
		MaterialLayerDataPerLayers, ELandscapeImportAlphamapType::Additive, TArrayView<const FLandscapeLayer>());
	Landscape->SetActorLabel(Label);
	if (ULandscapeInfo* Info = Landscape->GetLandscapeInfo())
	{
		Info->UpdateLayerInfoMap(Landscape);
	}
	UE_LOG(LogRangeTerrain, Display, TEXT("CreateLandscapeFromRaw: %s %dx%d, %d components, import %.1f s"), *Label, Size, Size,
		Landscape->LandscapeComponents.Num(), FPlatformTime::Seconds() - T0);
	return Landscape;
#else
	return nullptr;
#endif
}

UTexture2DArray* URangeTerrainEditorLibrary::CreateTextureArray(const TArray<UTexture2D*>& Slices, const FString& PackagePath, bool bSRGB, bool bNormalMapLikeData)
{
#if WITH_EDITOR
	if (Slices.Num() == 0)
	{
		return nullptr;
	}
	UPackage* Package = CreatePackage(*PackagePath);
	Package->FullyLoad();
	const FString AssetName = FPackageName::GetLongPackageAssetName(PackagePath);
	UTexture2DArray* Array = FindObject<UTexture2DArray>(Package, *AssetName);
	const bool bNew = Array == nullptr;
	if (bNew)
	{
		Array = NewObject<UTexture2DArray>(Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
	}
	Array->PreEditChange(nullptr);
	Array->SourceTextures.Reset();
	for (UTexture2D* Slice : Slices)
	{
		Array->SourceTextures.Add(Slice);
	}
	if (!Array->UpdateSourceFromSourceTextures(bNew))
	{
		UE_LOG(LogRangeTerrain, Error, TEXT("CreateTextureArray: incompatible slices for %s"), *PackagePath);
		return nullptr;
	}
	Array->SRGB = bSRGB;
	Array->CompressionSettings = TC_BC7;
	Array->LODGroup = TEXTUREGROUP_World;
	Array->AddressX = TA_Wrap;
	Array->AddressY = TA_Wrap;
	Array->PostEditChange();
	if (bNew)
	{
		FAssetRegistryModule::AssetCreated(Array);
	}
	Package->MarkPackageDirty();
	return Array;
#else
	return nullptr;
#endif
}

void URangeTerrainEditorLibrary::FinishAllCompilation()
{
#if WITH_EDITOR
	FAssetCompilingManager::Get().FinishAllCompilation();
	if (GShaderCompilingManager)
	{
		GShaderCompilingManager->FinishAllCompilation();
	}
	if (GDistanceFieldAsyncQueue)
	{
		GDistanceFieldAsyncQueue->BlockUntilAllBuildsComplete();
	}
	FAssetCompilingManager::Get().ProcessAsyncTasks(false);
#endif
}

bool URangeTerrainEditorLibrary::ForceLandscapeUpdate(ALandscape* Landscape)
{
#if WITH_EDITOR
	if (!Landscape)
	{
		return false;
	}
	Landscape->ForceUpdateLayersContent();
	FlushRenderingCommands();
	return Landscape->IsUpToDate();
#else
	return false;
#endif
}

bool URangeTerrainEditorLibrary::CaptureView(UWorld* World, FVector Location, FRotator Rotation, float FOVDegrees, int32 Width, int32 Height,
	int32 WarmupFrames, const FString& PngPath)
{
#if WITH_EDITOR
	if (!World || Width <= 0 || Height <= 0)
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	ASceneCapture2D* Actor = World->SpawnActor<ASceneCapture2D>(Location, Rotation, Params);
	if (!Actor)
	{
		return false;
	}
	USceneCaptureComponent2D* Capture = Actor->GetCaptureComponent2D();
	UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
	Target->InitCustomFormat(Width, Height, PF_B8G8R8A8, false);   // sRGB target: the LDR scene-capture output is linear
	Target->UpdateResourceImmediate(true);
	Capture->TextureTarget = Target;
	Capture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->bAlwaysPersistRenderingState = true;
	Capture->FOVAngle = FOVDegrees;
	Capture->ShowFlags.SetMotionBlur(false);
	Capture->ShowFlags.SetEyeAdaptation(true);   // scene captures default to a fixed exposure
	// Scene captures ignore post-process volumes and default Lumen off (SceneCaptureRendering.cpp): apply the level's
	// unbound volume(s) through the component settings so the still matches what a game camera sees.
	for (TActorIterator<APostProcessVolume> It(World); It; ++It)
	{
		if (It->bUnbound && It->bEnabled)
		{
			Capture->PostProcessSettings = It->Settings;
			Capture->PostProcessBlendWeight = 1.0f;
			UE_LOG(LogRangeTerrain, Display, TEXT("CaptureView: using post-process settings of %s"), *It->GetActorLabel());
			break;
		}
	}

	// Real-time sky capture is never updated from scene-capture views (FScene::AllocateAndCaptureFrameSkyEnvMap skips them),
	// so for offscreen stills the sky light is captured once the classic way (cubemap of the scene: atmosphere, clouds,
	// terrain) and restored afterwards. In the game / editor viewport the real-time capture is used.
	TArray<USkyLightComponent*> RealTimeSkyLights;
	for (TActorIterator<ASkyLight> It(World); It; ++It)
	{
		USkyLightComponent* Sky = It->GetLightComponent();
		if (Sky && Sky->bRealTimeCapture)
		{
			Sky->bRealTimeCapture = false;
			Sky->MarkRenderStateDirty();
			RealTimeSkyLights.Add(Sky);
		}
		if (Sky)
		{
			Sky->RecaptureSky();
		}
	}
	FinishAllCompilation();
	World->SendAllEndOfFrameUpdates();
	USkyLightComponent::UpdateSkyCaptureContents(World);
	FlushRenderingCommands();

	const double T0 = FPlatformTime::Seconds();
	for (int32 Frame = 0; Frame < FMath::Max(1, WarmupFrames); ++Frame)
	{
		// advance world time (eye adaptation, Lumen / VSM / TSR history and cloud animation all integrate over it)
		World->Tick(LEVELTICK_ViewportsOnly, 1.0f / 30.0f);
		World->SendAllEndOfFrameUpdates();
		if (World->Scene)
		{
			World->Scene->IncrementFrameNumber();
		}
		Capture->CaptureScene();
		FlushRenderingCommands();
		if (Frame == 0 || Frame % 16 == 0)
		{
			FinishAllCompilation();
			IStreamingManager::Get().StreamAllResources(5.0f);
		}
		GFrameCounter++;
		GFrameNumber++;
		ENQUEUE_RENDER_COMMAND(RangeTerrainBumpFrame)([](FRHICommandListImmediate&) { GFrameNumberRenderThread++; });
	}
	FlushRenderingCommands();
	for (USkyLightComponent* Sky : RealTimeSkyLights)
	{
		Sky->bRealTimeCapture = true;
		Sky->MarkRenderStateDirty();
	}

	TArray<FColor> Pixels;
	FTextureRenderTargetResource* Resource = Target->GameThread_GetRenderTargetResource();
	const bool bRead = Resource && Resource->ReadPixels(Pixels);
	Actor->Destroy();
	if (!bRead || Pixels.Num() != Width * Height)
	{
		UE_LOG(LogRangeTerrain, Error, TEXT("CaptureView: readback failed"));
		return false;
	}
	for (FColor& C : Pixels)
	{
		C.A = 255;
	}
	TArray64<uint8> Png;
	FImageUtils::PNGCompressImageArray(Width, Height, TArrayView64<const FColor>(Pixels.GetData(), Pixels.Num()), Png);
	const bool bSaved = FFileHelper::SaveArrayToFile(Png, *PngPath);
	UE_LOG(LogRangeTerrain, Display, TEXT("CaptureView: %s %dx%d, %d frames, %.1f s"), *PngPath, Width, Height, WarmupFrames, FPlatformTime::Seconds() - T0);
	return bSaved;
#else
	return false;
#endif
}
