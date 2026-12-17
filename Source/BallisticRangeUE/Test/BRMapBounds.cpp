// Compare derived render and distance field bounds to the imported mesh in an editor game.
#include "Test/BRTestLab.h"

#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/StaticMeshComponent.h"
#include "DistanceFieldAtlas.h"
#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Modules/ModuleManager.h"
#include "Rendering/NaniteResources.h"
#include "StaticMeshResources.h"
#include "UObject/UObjectIterator.h"

namespace BRMapBounds
{
void Check(const TArray<FString>& Args, UWorld* World)
{
	if (!World) { return; }
	TMap<const UStaticMesh*, int32> Uses;
	int32 Components = 0, BadTransforms = 0, Pending = 0, Fields = 0, Invalid = 0, Affected = 0;
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		if (!It->IsRegistered() || It->GetWorld() != World || !It->GetStaticMesh()) { continue; }
		++Components;
		++Uses.FindOrAdd(It->GetStaticMesh());
		if (!It->GetComponentTransform().IsValid() || It->Bounds.ContainsNaN())
		{
			if (++BadTransforms <= 5)
			{
				UE_LOG(LogBRTestLab, Warning, TEXT("BRBOUNDS invalid component %s (%s)"), *It->GetPathName(), *It->GetStaticMesh()->GetName());
			}
		}
	}
	if (Args.Num() && Args[0].Equals(TEXT("Kit"), ESearchCase::IgnoreCase))
	{
		TArray<FAssetData> Assets;
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		Registry.GetAssetsByPath(TEXT("/Game/BRMaps/Kit"), Assets, true);
		for (const FAssetData& Asset : Assets)
		{
			if (Asset.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
			{
				if (const auto* Mesh = Cast<UStaticMesh>(Asset.GetAsset())) { Uses.FindOrAdd(Mesh); }
			}
		}
	}
	for (const auto& Pair : Uses)
	{
		const UStaticMesh* Mesh = Pair.Key;
		if (Mesh->IsCompiling()) { ++Pending; continue; }
		const FStaticMeshRenderData* Data = Mesh->GetRenderData();
		if (!Data || Data->LODResources.IsEmpty()) { continue; }
		const FStaticMeshLODResources& LOD = Data->LODResources[0];
		const FDistanceFieldVolumeData* DF = LOD.DistanceFieldData;
		if (DF && DF->bAsyncBuilding) { ++Pending; continue; }
		const bool bHasField = DF && DF->IsValid();
		if (bHasField) { ++Fields; }
		// A corrupt cache entry can be finite in double precision but overflow the renderer's
		// floats. Allow for padding and distance field voxels relative to the imported bounds.
		const FBoxSphereBounds Asset = Mesh->GetBounds();
		const double Limit = FMath::Max(100.0, 4.0 * Asset.SphereRadius);
		const double Minimum = Asset.BoxExtent.GetAbsMax() * 0.1;
		const double RenderExtent = Data->Bounds.BoxExtent.GetAbsMax();
		const float FieldExtent = bHasField ? DF->LocalSpaceMeshBounds.GetExtent().GetAbsMax() : 0.f;
		const bool bAsset = Asset.ContainsNaN();
		const bool bRender = Data->Bounds.ContainsNaN() || (Data->Bounds.Origin - Asset.Origin).GetAbsMax() > Limit ||
			RenderExtent < Minimum || RenderExtent > Limit || Data->Bounds.SphereRadius > Limit;
		const bool bBadField = bHasField && (DF->LocalSpaceMeshBounds.ContainsNaN() || !DF->LocalSpaceMeshBounds.IsValid ||
			DF->LocalSpaceMeshBounds.GetExtent().GetMax() <= 0.f ||
			(FVector(DF->LocalSpaceMeshBounds.GetCenter()) - Asset.Origin).GetAbsMax() > Limit ||
			FieldExtent < Minimum || FieldExtent > Limit);
		const bool bSource = LOD.SourceMeshBounds.ContainsNaN();
		// The fast build path skips the Nanite builder. A cached full build can mask
		// this mismatch until the next clean import or derived data rebuild.
		const bool bBadKitBuild = Mesh->GetNaniteSettings().bEnabled && (Mesh->bDoFastBuild || !Data->HasValidNaniteData()) &&
			Mesh->GetPathName().StartsWith(TEXT("/Game/BRMaps/Kit/"));
		if (bAsset || bRender || bSource || bBadField || bBadKitBuild)
		{
			++Invalid;
			Affected += Pair.Value;
			UE_LOG(LogBRTestLab, Warning, TEXT("BRBOUNDS %s uses=%d invalid asset=%d render=%d lod=%d field=%d fast=%d nanite=%d radius=%.4g renderExtent=%.4g fieldExtent=%.4g naniteExtent=%.4g"),
				*Mesh->GetPathName(), Pair.Value, bAsset, bRender, bSource, bBadField, Mesh->bDoFastBuild ? 1 : 0, Data->HasValidNaniteData(), Asset.SphereRadius,
				RenderExtent, FieldExtent, Data->NaniteResourcesPtr.IsValid() ? Data->NaniteResourcesPtr->MeshBounds.BoxExtent.GetAbsMax() : 0.f);
		}
	}
	UE_LOG(LogBRTestLab, Display, TEXT("BRBOUNDS components=%d meshes=%d pending=%d fields=%d invalid=%d affected=%d invalidComponents=%d"),
		Components, Uses.Num(), Pending, Fields, Invalid, Affected, BadTransforms);
}

static FAutoConsoleCommandWithWorldAndArgs CheckCommand(TEXT("br.map.CheckBounds"),
	TEXT("br.map.CheckBounds [Kit] reports invalid mesh bounds in this world. Kit also loads unused building modules."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Check));
}
#endif
