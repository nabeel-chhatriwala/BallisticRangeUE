// ENV2 editor helpers (see RangeEnv2Library.h).
#include "RangeEnv2Library.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "LandscapeProxy.h"
#include "Landscape.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "LandscapeInfo.h"
#include "Misc/FileHelper.h"
#if WITH_EDITOR
#include "LandscapeSubsystem.h"
#include "LandscapeEditTypes.h"
#include "LandscapeEdit.h"
#include "LandscapeEditLayer.h"
#endif

int32 URangeEnv2Library::SetLandscapeNanite(UWorld* World, const FString& LabelSubstring, bool bEnable, float MaxEdgeLengthFactor)
{
	int32 N = 0;
#if WITH_EDITOR
	if (!World)
	{
		return 0;
	}
	// protected members: go through reflection
	FBoolProperty* Prop = FindFProperty<FBoolProperty>(ALandscapeProxy::StaticClass(), TEXT("bEnableNanite"));
	FFloatProperty* PropEdge = FindFProperty<FFloatProperty>(ALandscapeProxy::StaticClass(), TEXT("NaniteMaxEdgeLengthFactor"));
	if (!Prop)
	{
		return 0;
	}
	for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
	{
		ALandscapeProxy* P = *It;
		if (!LabelSubstring.IsEmpty() && !P->GetActorLabel().Contains(LabelSubstring))
		{
			continue;
		}
		P->Modify();
		P->PreEditChange(Prop);
		Prop->SetPropertyValue_InContainer(P, bEnable);
		FPropertyChangedEvent Ev(Prop, EPropertyChangeType::ValueSet);
		P->PostEditChangeProperty(Ev);
		if (PropEdge && MaxEdgeLengthFactor > 0.0f)
		{
			P->PreEditChange(PropEdge);
			PropEdge->SetPropertyValue_InContainer(P, MaxEdgeLengthFactor);
			FPropertyChangedEvent Ev2(PropEdge, EPropertyChangeType::ValueSet);
			P->PostEditChangeProperty(Ev2);
		}
		P->MarkPackageDirty();
		++N;
	}
#endif
	return N;
}

int32 URangeEnv2Library::BuildLandscapeNanite(UWorld* World, bool bForce)
{
	int32 N = 0;
#if WITH_EDITOR
	if (!World)
	{
		return 0;
	}
	if (ULandscapeSubsystem* LS = World->GetSubsystem<ULandscapeSubsystem>())
	{
		TArray<ALandscapeProxy*> Proxies;
		for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
		{
			if ((*It)->IsNaniteEnabled())
			{
				Proxies.Add(*It);
			}
		}
		if (Proxies.Num() > 0)
		{
			LS->BuildNanite(bForce ? UE::Landscape::EBuildFlags::ForceRebuild | UE::Landscape::EBuildFlags::WriteFinalLog
			                       : UE::Landscape::EBuildFlags::WriteFinalLog, Proxies);
		}
		for (ALandscapeProxy* P : Proxies)
		{
			if (P->IsNaniteMeshUpToDate())
			{
				++N;
			}
		}
	}
#endif
	return N;
}

bool URangeEnv2Library::SetLandscapeHeightsFromRaw(UWorld* World, const FString& LabelSubstring, const FString& RawPath, int32 Size)
{
#if WITH_EDITOR
	if (!World)
	{
		return false;
	}
	ALandscape* Landscape = nullptr;
	for (TActorIterator<ALandscape> It(World); It; ++It)
	{
		if (It->GetActorLabel().Contains(LabelSubstring))
		{
			Landscape = *It;
			break;
		}
	}
	ULandscapeInfo* Info = Landscape ? Landscape->GetLandscapeInfo() : nullptr;
	TArray<uint8> Raw;
	if (!Info || !FFileHelper::LoadFileToArray(Raw, *RawPath) || Raw.Num() != Size * Size * 2)
	{
		return false;
	}
	TArray<uint16> Heights;
	Heights.SetNumUninitialized(Size * Size);
	FMemory::Memcpy(Heights.GetData(), Raw.GetData(), Raw.Num());
	const ULandscapeEditLayerBase* Layer = Landscape->GetEditLayerConst(0);
	const FGuid LayerGuid = Layer ? Layer->GetGuid() : FGuid();
	{
		FScopedSetLandscapeEditingLayer Scope(Landscape, LayerGuid);
		FLandscapeEditDataInterface Edit(Info, LayerGuid);
		Edit.SetHeightData(0, 0, Size - 1, Size - 1, Heights.GetData(), 0, true);
		Edit.Flush();
	}
	Landscape->ForceUpdateLayersContent();
	FlushRenderingCommands();
	Landscape->MarkPackageDirty();
	return true;
#else
	return false;
#endif
}

bool URangeEnv2Library::ConnectMaterialDisplacement(UMaterial* Material, UMaterialExpression* Expression)
{
#if WITH_EDITOR
	if (!Material)
	{
		return false;
	}
	Material->Modify();
	FScalarMaterialInput& In = Material->GetEditorOnlyData()->Displacement;
	if (Expression)
	{
		In.Connect(0, Expression);
	}
	else
	{
		In.Expression = nullptr;
	}
	Material->PostEditChange();
	return true;
#else
	return false;
#endif
}

FString URangeEnv2Library::DescribeLandscapes(UWorld* World)
{
	FString Out;
	if (!World)
	{
		return Out;
	}
	for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
	{
		ALandscapeProxy* P = *It;
		UMaterialInterface* M = P->GetLandscapeMaterial();
		bool bUpToDate = false;
#if WITH_EDITOR
		bUpToDate = P->IsNaniteMeshUpToDate();
		Out += FString::Printf(TEXT("%s nanite=%d uptodate=%d naniteComps=%d comps=%d mat=%s | "), *P->GetActorLabel(), P->IsNaniteEnabled() ? 1 : 0,
			bUpToDate ? 1 : 0, P->HasNaniteComponents() ? 1 : 0, P->LandscapeComponents.Num(), M ? *M->GetName() : TEXT("none"));
#else
		Out += FString::Printf(TEXT("%s nanite=%d | "), *P->GetName(), P->IsNaniteEnabled() ? 1 : 0);
#endif
	}
	return Out;
}
