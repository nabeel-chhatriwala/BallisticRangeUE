// W12 STUTTER: a screenshot without the long game-thread freeze, for the in-game ask (~/tools/bin/br-game --shot).
// Measured (wave 12, Insights): "HighResShot 1280x720" = a 1161 ms frame (it renders a second view family at another size),
// a plain "shot" = 506 ms (FPngImageWrapper::Compress 396 ms on the game thread + the GPU read-back 85 ms).
// br.perf.Shot [path.png] [maxWidth]: the engine's own screenshot request (no UI), but the pixels arrive through the
// viewport's OnScreenshotCaptured delegate and are scaled + PNG-encoded + written on a worker thread (tmp file, then a
// rename, so a reader never sees a half-written PNG). Only the read-back stays on the frame.
// Verified w12_p1: the first br.perf.Shot of a session was still a 489 ms frame: any screenshot request makes
// FSceneView::ConfigureBufferVisualizationSettings call EnsureIsComplete() on the 17 buffer-visualization overview
// materials (r.BufferVisualizationOverviewTargets, only used to dump G-buffers with r.BufferVisualizationDumpFrames 1):
// 17 blocking shader-map completions = 431 ms. The request now clears that list for its frame (restored on capture).
#include "CoreMinimal.h"
#include "Async/Async.h"
#include "Engine/GameViewportClient.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "ImageUtils.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRShotAsync, Log, All);

static TAutoConsoleVariable<int32> CVarShotSkipBufferVis(TEXT("br.perf.ShotSkipBufferVis"), 1,
	TEXT("W12 STUTTER: 1 = br.perf.Shot clears r.BufferVisualizationOverviewTargets for its frame (no 0.43 s compile of the 17 G-buffer debug materials on the first screenshot of a session); 0 = engine default."));

namespace BRPerfShotImpl
{
FDelegateHandle GHandle;
FString GPath;
int32 GMaxW = 0;
double GReqT = 0.0;
FString GSavedVisTargets;
bool GVisCleared = false;

void RestoreVisTargets()
{
	if (GVisCleared)
	{
		GVisCleared = false;
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("r.BufferVisualizationOverviewTargets")))
		{
			V->Set(*GSavedVisTargets, ECVF_SetByCode);
		}
	}
}

void OnCaptured(int32 W, int32 H, const TArray<FColor>& Bitmap)
{
	UGameViewportClient::OnScreenshotCaptured().Remove(GHandle);
	GHandle.Reset();
	RestoreVisTargets();
	const FString Path = GPath;
	const int32 MaxW = GMaxW;
	const double ReqT = GReqT;
	GPath.Reset();
	if (W <= 0 || H <= 0 || Bitmap.Num() != W * H)
	{
		UE_LOG(LogBRShotAsync, Warning, TEXT("BRSHOT capture failed (%dx%d, %d px)"), W, H, Bitmap.Num());
		return;
	}
	const double CapT = FPlatformTime::Seconds();
	TArray<FColor> Pixels = Bitmap;   // the delegate's array is the engine's: copy, then everything else off the game thread
	Async(EAsyncExecution::ThreadPool, [Pixels = MoveTemp(Pixels), W, H, MaxW, Path, ReqT, CapT]() mutable
	{
		const double T0 = FPlatformTime::Seconds();
		int32 OutW = W, OutH = H;
		TArray<FColor> Scaled;
		const TArray<FColor>* Src = &Pixels;
		if (MaxW > 0 && W > MaxW)
		{
			OutW = MaxW;
			OutH = FMath::Max(1, FMath::RoundToInt(static_cast<float>(H) * MaxW / W));
			Scaled.SetNumUninitialized(OutW * OutH);
			FImageUtils::ImageResize(W, H, Pixels, OutW, OutH, Scaled, false, true);
			Src = &Scaled;
		}
		TArray64<uint8> Png;
		FImageUtils::PNGCompressImageArray(OutW, OutH, TArrayView64<const FColor>(Src->GetData(), Src->Num()), Png);
		const FString Tmp = Path + TEXT(".tmp");
		const bool bOk = Png.Num() > 0 && FFileHelper::SaveArrayToFile(Png, *Tmp) && IFileManager::Get().Move(*Path, *Tmp, true, true);
		UE_LOG(LogBRShotAsync, Display, TEXT("BRSHOT %s %s (%dx%d) | read-back after %.0f ms, worker %.0f ms"), bOk ? TEXT("saved") : TEXT("FAILED"), *Path, OutW,
		       OutH, (CapT - ReqT) * 1000.0, (FPlatformTime::Seconds() - T0) * 1000.0);
	});
}
}

static FAutoConsoleCommand GBrPerfShotCmd(TEXT("br.perf.Shot"),
	TEXT("W12 STUTTER: br.perf.Shot [path.png] [maxWidth] - screenshot of the player's view (no UI), PNG encoded + written on a worker thread (no freeze). Default path Saved/Screenshots/<platform>/BRShot_<time>.png."),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
	{
		using namespace BRPerfShotImpl;
		if (GHandle.IsValid())
		{
			if (FPlatformTime::Seconds() - GReqT < 5.0)
			{
				UE_LOG(LogBRShotAsync, Warning, TEXT("BRSHOT busy (%s pending)"), *GPath);
				return;
			}
			// no frame was drawn for the last request (minimised window?): drop it, never stay busy for good
			UE_LOG(LogBRShotAsync, Warning, TEXT("BRSHOT request for %s timed out (no capture in 5 s): dropped"), *GPath);
			UGameViewportClient::OnScreenshotCaptured().Remove(GHandle);
			GHandle.Reset();
			RestoreVisTargets();
		}
		FString Path = Args.Num() > 0 && !Args[0].IsNumeric() ? Args[0] : FString();
		const FString WArg = Args.Num() > 1 ? Args[1] : (Args.Num() == 1 && Args[0].IsNumeric() ? Args[0] : FString());
		if (Path.IsEmpty())
		{
			Path = FPaths::ScreenShotDir() / FString::Printf(TEXT("BRShot_%s.png"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S_%s")));
		}
		Path = FPaths::ConvertRelativePathToFull(Path);
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
		FModuleManager::Get().LoadModule(TEXT("ImageWrapper"));   // the worker may only use an already-loaded module
		GPath = Path;
		GMaxW = WArg.IsEmpty() ? 0 : FMath::Max(0, FCString::Atoi(*WArg));
		GReqT = FPlatformTime::Seconds();
		GHandle = UGameViewportClient::OnScreenshotCaptured().AddStatic(&BRPerfShotImpl::OnCaptured);
		if (CVarShotSkipBufferVis.GetValueOnGameThread() != 0 && !GVisCleared)
		{
			if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("r.BufferVisualizationOverviewTargets")))
			{
				GSavedVisTargets = V->GetString();
				V->Set(TEXT(""), ECVF_SetByCode);
				GVisCleared = true;
			}
		}
		FScreenshotRequest::RequestScreenshot(Path, false, false);
		UE_LOG(LogBRShotAsync, Display, TEXT("BRSHOT requested %s (max width %d)"), *Path, GMaxW);
	}));
