// W2 STRESS: console inspection of live stress graphs (game thread).
//   br.stress.List      logs every live graph (Describe + world position)
//   br.stress.Draw 1    draws every live graph's bonds each frame: green = unloaded .. yellow .. red = at capacity,
//                       black = broken.
#include "Destruction/BRStress.h"
#include "HAL/IConsoleManager.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "DrawDebugHelpers.h"
#include "Containers/Ticker.h"
#include "Misc/DelayedAutoRegister.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRStressDebug, Log, All);

namespace BRStressDebug
{
static TAutoConsoleVariable<int32> CVarDraw(TEXT("br.stress.Draw"), 0, TEXT("1: draw the bond graphs of converted objects (green .. red = utilisation, black = broken)"));

static UWorld* GameWorld()
{
	if (!GEngine) return nullptr;
	for (const FWorldContext& C : GEngine->GetWorldContexts())
		if ((C.WorldType == EWorldType::Game || C.WorldType == EWorldType::PIE) && C.World()) return C.World();
	return nullptr;
}

static bool Tick(float)
{
	if (CVarDraw.GetValueOnGameThread() == 0) return true;
	UWorld* W = GameWorld();
	if (!W) return true;
	TArray<TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe>> Gs;
	BRStress::GetLiveGraphs(Gs);
	for (const TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe>& G : Gs)
	{
		TArray<FVector> A, B;
		TArray<float> U;
		BRStress::DebugBonds(*G, A, B, U);
		const FTransform X = BRStress::GetToWorld(*G);
		for (int32 i = 0; i < A.Num(); ++i)
		{
			const float u = U[i];
			FColor C = u < 0 ? FColor::Black : u >= 1 ? FColor::Red : FLinearColor::LerpUsingHSV(FLinearColor::Green, FLinearColor::Red, FMath::Clamp(u, 0.f, 1.f)).ToFColor(true);
			DrawDebugLine(W, X.TransformPosition(A[i]), X.TransformPosition(B[i]), C, false, -1.f, SDPG_Foreground, u < 0 ? 0.6f : 1.4f);
		}
	}
	return true;
}

static FAutoConsoleCommand CmdList(TEXT("br.stress.List"), TEXT("Logs every live stress graph"), FConsoleCommandDelegate::CreateLambda([]()
{
	TArray<TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe>> Gs;
	BRStress::GetLiveGraphs(Gs);
	UE_LOG(LogBRStressDebug, Log, TEXT("BRSTRESS list: %d live graphs"), Gs.Num());
	for (const TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe>& G : Gs)
		UE_LOG(LogBRStressDebug, Log, TEXT("BRSTRESS graph at %s: %s"), *BRStress::GetToWorld(*G).GetLocation().ToString(), *BRStress::Describe(*G));
}));

static FDelayedAutoRegisterHelper GRegister(EDelayedRegisterRunPhase::EndOfEngineInit, []()
{
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Tick), 0.0f);
});
}
