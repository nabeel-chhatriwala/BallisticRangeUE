// W7 SLICE: Config/BRData/Human/slice.json loader + the last-analysis side channel of ComputeBladeWound.
#include "Human/BRSlice.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace BRSlice
{
	namespace
	{
		FCfg GCfg;
		TMap<const UBRWoundComponent*, FBladeAnalysis> GLast;

		void ReadMap(const TSharedPtr<FJsonObject>& J, const TCHAR* Key, TMap<FName, float>& Out)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			if (!J.IsValid() || !J->TryGetObjectField(Key, O) || !O)
			{
				return;
			}
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : (*O)->Values)
			{
				if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid())
				{
					continue;
				}
				double V = 0.0;
				if (KV.Value->TryGetNumber(V))
				{
					Out.Add(FName(*KV.Key), static_cast<float>(V));
				}
			}
		}
	}

	const FCfg& Cfg()
	{
		const int32 V = BRData::Version();
		if (GCfg.Version == V)
		{
			return GCfg;
		}
		FCfg C;
		C.Version = V;
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("slice.json"));
		ReadMap(J, TEXT("fractureJcm2"), C.FractureJcm2);
		ReadMap(J, TEXT("wedgeMPa"), C.WedgeMPa);
		auto N = [&](const TCHAR* K, double D) { return static_cast<float>(BRData::Num(J, K, D)); };
		C.DefaultFractureJcm2 = N(TEXT("defaultFractureJcm2"), C.DefaultFractureJcm2);
		C.DefaultWedgeMPa = N(TEXT("defaultWedgeMPa"), C.DefaultWedgeMPa);
		C.FrictionFactor = N(TEXT("frictionFactor"), C.FrictionFactor);
		C.StabFactor = N(TEXT("stabFactor"), C.StabFactor);
		C.StabWidthCm = N(TEXT("stabWidthCm"), C.StabWidthCm);
		C.MinAlignment = N(TEXT("minAlignment"), C.MinAlignment);
		C.MaxDepthCm = N(TEXT("maxDepthCm"), C.MaxDepthCm);
		C.RaySpacingCm = N(TEXT("raySpacingCm"), C.RaySpacingCm);
		C.MaxRays = static_cast<int32>(N(TEXT("maxRays"), C.MaxRays));
		C.OrganGapeCm = N(TEXT("organGapeCm"), C.OrganGapeCm);
		C.StabGapeCm = N(TEXT("stabGapeCm"), C.StabGapeCm);
		C.ThroughMarginCm = N(TEXT("throughMarginCm"), C.ThroughMarginCm);
		C.LateralMarginCm = N(TEXT("lateralMarginCm"), C.LateralMarginCm);
		C.CapMaxRes = static_cast<int32>(N(TEXT("cap.maxRes"), C.CapMaxRes));
		C.CapTexelCm = N(TEXT("cap.texelCm"), C.CapTexelCm);
		C.SkinCm = N(TEXT("cap.skinCm"), C.SkinCm);
		C.CapMaterial = BRData::Str(J, TEXT("cap.material"), C.CapMaterial);
		C.FleshMaterial = BRData::Str(J, TEXT("cap.fleshMaterial"), C.FleshMaterial);
		C.bUseClipMasters = BRData::Bool(J, TEXT("clip.enabled"), false);
		C.bBroadcastSever = BRData::Bool(J, TEXT("sever.broadcast"), true);
		C.bDumpCap = BRData::Bool(J, TEXT("debug.dumpCap"), false);
		C.bGape = BRData::Bool(J, TEXT("gape.enabled"), false);
		C.bSurvivorCap = BRData::Bool(J, TEXT("cap.survivor"), true);
		C.bLog = BRData::Bool(J, TEXT("log"), C.bLog);
		const TSharedPtr<FJsonObject>* CM = nullptr;
		if (J.IsValid() && J->TryGetObjectField(TEXT("clipMasters"), CM) && CM)
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : (*CM)->Values)
			{
				FString S;
				if (!KV.Key.StartsWith(TEXT("_")) && KV.Value.IsValid() && KV.Value->TryGetString(S))
				{
					C.ClipMasters.Add(KV.Key, S);
				}
			}
		}
		GCfg = C;
		return GCfg;
	}

	bool GetLastAnalysis(const UBRWoundComponent* W, FBladeAnalysis& Out)
	{
		if (const FBladeAnalysis* A = GLast.Find(W))
		{
			Out = *A;
			return A->bValid;
		}
		return false;
	}

	void SetLastAnalysis(const UBRWoundComponent* W, const FBladeAnalysis& A)
	{
		GLast.FindOrAdd(W) = A;
	}
}
