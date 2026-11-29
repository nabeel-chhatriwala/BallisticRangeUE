// BRMHFacePerf.cpp — W9 MHRIG (owner). br.mh.Perf: frame-time sampler for the MetaHuman face A/B measurements
// (game thread, render thread, RHI thread, GPU, frame) + process memory and the face components' own game-thread cost.
#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "DynamicRHI.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "Human/BRMHFaceComponent.h"
#include "RenderTimer.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRMHPerf, Log, All);

namespace BRMHFacePerfImpl
{
	struct FSampler
	{
		FTSTicker::FDelegateHandle Handle;
		FString Label;
		double EndAt = 0.0;
		double LastWall = 0.0;
		TArray<float> Frame, Gt, Rt, Rhi, Gpu;
		int64 Updates0 = 0;
		double Seconds0 = 0.0;
		uint64 Commit0 = 0;
	};
	static FSampler GSampler;

	static void Pct(TArray<float>& A, float& OutAvg, float& OutP50, float& OutP95)
	{
		OutAvg = OutP50 = OutP95 = 0.f;
		if (A.Num() == 0)
		{
			return;
		}
		double Sum = 0.0;
		for (const float V : A)
		{
			Sum += V;
		}
		OutAvg = static_cast<float>(Sum / A.Num());
		A.Sort();
		OutP50 = A[A.Num() / 2];
		OutP95 = A[FMath::Min(A.Num() - 1, static_cast<int32>(A.Num() * 0.95f))];
	}

	static bool Tick(float)
	{
		FSampler& S = GSampler;
		const double Now = FPlatformTime::Seconds();
		if (S.LastWall > 0.0)
		{
			S.Frame.Add(static_cast<float>((Now - S.LastWall) * 1000.0));
			S.Gt.Add(static_cast<float>(FPlatformTime::ToMilliseconds(GGameThreadTime)));
			S.Rt.Add(static_cast<float>(FPlatformTime::ToMilliseconds(GRenderThreadTime)));
			S.Rhi.Add(static_cast<float>(FPlatformTime::ToMilliseconds(GRHIThreadTime)));
			S.Gpu.Add(static_cast<float>(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0))));
		}
		S.LastWall = Now;
		if (Now < S.EndAt)
		{
			return true;
		}
		float FA, F50, F95, GA, G50, G95, RA, R50, R95, HA, H50, H95, PA, P50, P95;
		const int32 N = S.Frame.Num();
		Pct(S.Frame, FA, F50, F95);
		Pct(S.Gt, GA, G50, G95);
		Pct(S.Rt, RA, R50, R95);
		Pct(S.Rhi, HA, H50, H95);
		Pct(S.Gpu, PA, P50, P95);
		int64 U = 0;
		double Sec = 0.0;
		int32 Active = 0;
		UBRMHFaceComponent::GetCostStats(U, Sec, Active);
		const FPlatformMemoryStats M = FPlatformMemory::GetStats();
		const double SpanS = FMath::Max(1e-3, (F50 > 0.f ? N * FA * 1e-3 : 1.0));
		UE_LOG(LogBRMHPerf, Display,
		       TEXT("BRMHPERF %s: frames %d fps %.1f | frame avg %.2f p50 %.2f p95 %.2f | game %.2f/%.2f/%.2f | render %.2f/%.2f/%.2f | rhi %.2f/%.2f/%.2f | "
		            "gpu %.2f/%.2f/%.2f ms (avg/p50/p95) | mh faces active %d, GT %.3f ms/s (%.1f us/update) | commit %.2f GB (%+.2f)"),
		       *S.Label, N, FA > 0.f ? 1000.f / FA : 0.f, FA, F50, F95, GA, G50, G95, RA, R50, R95, HA, H50, H95, PA, P50, P95, Active,
		       (Sec - S.Seconds0) * 1e3 / SpanS, (U - S.Updates0) > 0 ? (Sec - S.Seconds0) * 1e6 / (U - S.Updates0) : 0.0,
		       M.UsedVirtual / 1073741824.0, (static_cast<double>(M.UsedVirtual) - static_cast<double>(S.Commit0)) / 1073741824.0);
		S.Handle.Reset();
		return false;
	}

	static FAutoConsoleCommand GCmdPerf(TEXT("br.mh.Perf"), TEXT("br.mh.Perf <seconds> [label]: sample game / render / RHI / GPU / frame ms, log avg p50 p95"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			FSampler& S = GSampler;
			if (S.Handle.IsValid())
			{
				FTSTicker::GetCoreTicker().RemoveTicker(S.Handle);
			}
			S = FSampler();
			const float Secs = Args.Num() > 0 ? FMath::Max(1.f, static_cast<float>(FCString::Atof(*Args[0]))) : 10.f;
			S.Label = Args.Num() > 1 ? Args[1] : FString(TEXT("perf"));
			S.EndAt = FPlatformTime::Seconds() + Secs;
			int32 Active = 0;
			UBRMHFaceComponent::GetCostStats(S.Updates0, S.Seconds0, Active);
			S.Commit0 = FPlatformMemory::GetStats().UsedVirtual;
			S.Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Tick));
			UE_LOG(LogBRMHPerf, Display, TEXT("BRMHPERF %s: sampling %.0f s (faces active %d)"), *S.Label, Secs, Active);
		}));
}
