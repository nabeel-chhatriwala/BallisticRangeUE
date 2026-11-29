// LAKE agent editor helpers (see BRLakeEditorLibrary.h).
#include "Water/BRLakeEditorLibrary.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Landscape.h"
#include "LandscapeProxy.h"
#include "LandscapeInfo.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Misc/FileHelper.h"
#if WITH_EDITOR
#include "LandscapeEdit.h"
#include "LandscapeEditLayer.h"
#include "LandscapeEditTypes.h"
#endif

namespace
{
ALandscape* FindLandscape(UWorld* World, const FString& Label)
{
	if (!World)
	{
		return nullptr;
	}
	ALandscape* Partial = nullptr;
	for (TActorIterator<ALandscape> It(World); It; ++It)
	{
#if WITH_EDITOR
		const FString Name = It->GetActorLabel();
#else
		const FString Name = It->GetName();
#endif
		if (Name == Label)
		{
			return *It;   // exact label wins ("Landscape_Range" vs "Landscape_RangeNear")
		}
		if (!Partial && Name.Contains(Label))
		{
			Partial = *It;
		}
	}
	return Partial;
}
}

FString UBRLakeEditorLibrary::ExportLandscapeHeights(UWorld* World, const FString& LabelSubstring, const FString& RawPath, bool bFinal)
{
#if WITH_EDITOR
	ALandscape* L = FindLandscape(World, LabelSubstring);
	ULandscapeInfo* Info = L ? L->GetLandscapeInfo() : nullptr;
	if (!Info)
	{
		return FString();
	}
	int32 MinX, MinY, MaxX, MaxY;
	if (!Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY))
	{
		return FString();
	}
	const int32 SX = MaxX - MinX + 1, SY = MaxY - MinY + 1;
	TArray<uint16> H;
	H.SetNumZeroed(SX * SY);
	FGuid LayerGuid;
	if (!bFinal)
	{
		if (const ULandscapeEditLayerBase* Layer = L->GetEditLayerConst(0))
		{
			LayerGuid = Layer->GetGuid();
		}
	}
	{
		FLandscapeEditDataInterface Edit(Info, LayerGuid);
		int32 X1 = MinX, Y1 = MinY, X2 = MaxX, Y2 = MaxY;
		Edit.GetHeightDataFast(X1, Y1, X2, Y2, H.GetData(), 0);
	}
	TArray<uint8> Bytes;
	Bytes.SetNumUninitialized(H.Num() * 2);
	FMemory::Memcpy(Bytes.GetData(), H.GetData(), Bytes.Num());
	if (!FFileHelper::SaveArrayToFile(Bytes, *RawPath))
	{
		return FString();
	}
	return FString::Printf(TEXT("%d %d %d %d"), SX, SY, MinX, MinY);
#else
	return FString();
#endif
}

bool UBRLakeEditorLibrary::SetLandscapeHeightsRegion(UWorld* World, const FString& LabelSubstring, const FString& RawPath, int32 X1, int32 Y1, int32 X2, int32 Y2)
{
#if WITH_EDITOR
	ALandscape* L = FindLandscape(World, LabelSubstring);
	ULandscapeInfo* Info = L ? L->GetLandscapeInfo() : nullptr;
	TArray<uint8> Raw;
	const int32 SX = X2 - X1 + 1, SY = Y2 - Y1 + 1;
	if (!Info || SX <= 0 || SY <= 0 || !FFileHelper::LoadFileToArray(Raw, *RawPath) || Raw.Num() != SX * SY * 2)
	{
		return false;
	}
	TArray<uint16> H;
	H.SetNumUninitialized(SX * SY);
	FMemory::Memcpy(H.GetData(), Raw.GetData(), Raw.Num());
	const ULandscapeEditLayerBase* Layer = L->GetEditLayerConst(0);
	const FGuid LayerGuid = Layer ? Layer->GetGuid() : FGuid();
	{
		FScopedSetLandscapeEditingLayer Scope(L, LayerGuid);
		FLandscapeEditDataInterface Edit(Info, LayerGuid);
		Edit.SetHeightData(X1, Y1, X2, Y2, H.GetData(), 0, true);
		Edit.Flush();
	}
	L->ForceUpdateLayersContent();
	FlushRenderingCommands();
	L->MarkPackageDirty();
	return true;
#else
	return false;
#endif
}

FString UBRLakeEditorLibrary::DescribeLandscape(UWorld* World, const FString& LabelSubstring)
{
	FString Out;
#if WITH_EDITOR
	ALandscape* L = FindLandscape(World, LabelSubstring);
	if (!L)
	{
		return TEXT("not found");
	}
	ULandscapeInfo* Info = L->GetLandscapeInfo();
	int32 MinX = 0, MinY = 0, MaxX = 0, MaxY = 0;
	if (Info)
	{
		Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY);
	}
	const FTransform T = L->GetActorTransform();
	Out = FString::Printf(TEXT("%s loc=%s scale=%s extent=(%d,%d)-(%d,%d) layers=%d nanite=%d"), *L->GetActorLabel(),
		*T.GetLocation().ToString(), *T.GetScale3D().ToString(), MinX, MinY, MaxX, MaxY, L->GetEditLayersConst().Num(), L->IsNaniteEnabled() ? 1 : 0);
	for (const ULandscapeEditLayerBase* Layer : L->GetEditLayersConst())
	{
		if (Layer)
		{
			Out += FString::Printf(TEXT(" | layer %s visible=%d"), *Layer->GetName().ToString(), Layer->IsVisible() ? 1 : 0);
		}
	}
#endif
	return Out;
}

int32 UBRLakeEditorLibrary::RemoveInstances(UInstancedStaticMeshComponent* Component, const TArray<int32>& Indices)
{
	if (!Component || Indices.Num() == 0)
	{
		return 0;
	}
	TArray<int32> Sorted = Indices;
	Sorted.Sort([](int32 A, int32 B) { return A > B; });
	Component->Modify();
	const bool bOk = Component->RemoveInstances(Sorted);
	return bOk ? Sorted.Num() : 0;
}
