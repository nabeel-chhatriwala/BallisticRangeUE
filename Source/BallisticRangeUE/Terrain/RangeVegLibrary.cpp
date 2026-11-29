// VEG2 helpers (see RangeVegLibrary.h).
#include "Terrain/RangeVegLibrary.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "LandscapeProxy.h"
#include "LandscapeSubsystem.h"
#if WITH_EDITOR
#include "LandscapeEditTypes.h"
#endif

int32 URangeVegLibrary::RegenerateGrassAround(UWorld* World, const TArray<FVector>& Cameras, bool bFlush)
{
	if (!World)
	{
		return -1;
	}
	if (ULandscapeSubsystem* Landscapes = World->GetSubsystem<ULandscapeSubsystem>())
	{
		TArray<FVector> Cams = Cameras;
		Landscapes->RegenerateGrass(bFlush, /*bInForceSync*/ true, TOptional<TArrayView<FVector>>(MakeArrayView(Cams)));
	}
	return CountGrassInstances(World);
}

void URangeVegLibrary::BuildGrassMaps(UWorld* World)
{
#if WITH_EDITOR
	if (World)
	{
		if (ULandscapeSubsystem* Landscapes = World->GetSubsystem<ULandscapeSubsystem>())
		{
			Landscapes->BuildGrassMaps(UE::Landscape::EBuildFlags::WriteFinalLog);
		}
	}
#endif
}

int32 URangeVegLibrary::CountGrassInstances(UWorld* World)
{
	int32 Num = 0;
	if (!World)
	{
		return 0;
	}
	for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
	{
		for (const UHierarchicalInstancedStaticMeshComponent* Comp : It->FoliageComponents)
		{
			Num += Comp ? Comp->GetInstanceCount() : 0;
		}
	}
	return Num;
}

FString URangeVegLibrary::DescribeGrass(UWorld* World)
{
	FString Out;
	if (!World)
	{
		return Out;
	}
	for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
	{
		TMap<FString, FVector4> PerMesh;   // count, zmin, zmax, zsum
		for (const UHierarchicalInstancedStaticMeshComponent* Comp : It->FoliageComponents)
		{
			if (!Comp || !Comp->GetStaticMesh())
			{
				continue;
			}
			const FBox B = Comp->Bounds.GetBox();
			if (B.IsValid && B.GetExtent().Z > 1.0)
			{
				Out += FString::Printf(TEXT("{%s %s inst=%d box z %.0f..%.0f xy %.0f,%.0f..%.0f,%.0f} "), *It->GetActorLabel(), *Comp->GetStaticMesh()->GetName(),
					Comp->NumBuiltInstances, B.Min.Z, B.Max.Z, B.Min.X, B.Min.Y, B.Max.X, B.Max.Y);
			}
			FVector4& A = PerMesh.FindOrAdd(Comp->GetStaticMesh()->GetName(), FVector4(0, 1e9, -1e9, 0));
			const int32 N = Comp->GetInstanceCount();
			for (int32 I = 0; I < N; I += FMath::Max(1, N / 64))
			{
				FTransform T;
				Comp->GetInstanceTransform(I, T, true);
				const double Z = T.GetLocation().Z;
				A.Y = FMath::Min(A.Y, Z); A.Z = FMath::Max(A.Z, Z); A.W += Z;
			}
			A.X += N;
		}
		Out += FString::Printf(TEXT("[%s comps=%d] "), *It->GetActorLabel(), It->FoliageComponents.Num());
		for (const TPair<FString, FVector4>& P : PerMesh)
		{
			Out += FString::Printf(TEXT("%s n=%d z=%.0f..%.0f; "), *P.Key, int32(P.Value.X), P.Value.Y, P.Value.Z);
		}
	}
	return Out;
}
