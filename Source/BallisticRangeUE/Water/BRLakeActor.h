// LAKE agent: the range lake's render actor (tag "BRLake"), spawned at runtime by UBRWaterSubsystem once the terrain has
// streamed in. Holds the water surface (runtime-built grid UStaticMesh, Single Layer Water material M_BRW_Water), the
// underside seen from below (M_BRW_WaterUnder), the shore / lake-bed decal (M_BRW_ShoreDecal), the underwater
// post-process and the dynamic textures the materials read: wave-sim height (R16F), ripple list (32 x 1 RGBA32F) and
// the lake info map (depth, R16F).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "BRLakeActor.generated.h"

class UStaticMeshComponent;
class UStaticMesh;
class UDecalComponent;
class UTexture2D;
class UMaterialInstanceDynamic;
class UPostProcessComponent;
class UInstancedStaticMeshComponent;

/** Static description of the lake handed to the actor by the subsystem. */
struct FBRLakeLayout
{
	float LevelCm = -45.0f;
	FVector2D OriginCm = FVector2D::ZeroVector;   // grid origin (min corner) of the info grid
	float CellCm = 50.0f;                         // info grid cell
	int32 NX = 0, NY = 0;
	TArray<float> GroundCm;                       // NX * NY ground heights (world Z, cm), row-major (Y rows)
	// wave sim grid
	FVector2D SimOriginCm = FVector2D::ZeroVector;
	float SimCellCm = 25.0f;
	int32 SimNX = 0, SimNY = 0;
};

UCLASS(NotPlaceable)
class BALLISTICRANGEUE_API ABRLakeActor : public AActor
{
	GENERATED_BODY()

public:
	ABRLakeActor();

	/** Builds the surface mesh, textures, decal and materials from the layout. Returns false if the materials are missing. */
	bool Build(const FBRLakeLayout& Layout);

	/** Per frame: time / wind / underwater state to the materials. */
	void UpdateMaterials(float SimTime, const FVector2D& WindDirTo, float WindSpeedMs, float Gust, int32 NumRipples, float CamDepthCm);

	/** Tunables (water.json render.*) to every lake material. */
	void ApplyParams(const TMap<FName, float>& Scalars, const TMap<FName, FLinearColor>& Vectors);

	/** Upload the wave sim heights (metres, SimNX * SimNY). */
	void UploadSim(const TArray<float>& HeightsM, const FIntRect& Rect);
	/** Upload the ripple list: per ripple (x cm, y cm, start time s, strength). */
	void UploadRipples(const TArray<FVector4f>& Ripples);

	UMaterialInstanceDynamic* GetWaterMID() const { return WaterMID; }
	FBox GetWaterBounds() const { return WaterBounds; }

	/** Shore plants (sedge / rush clumps along the waterline): one HISM per mesh. */
	class UHierarchicalInstancedStaticMeshComponent* MakePlantHism(class UStaticMesh* Mesh, UMaterialInterface* Material, float CullCm);

	/** FX instanced meshes (created by UBRWaterSubsystem's FX on demand). */
	UInstancedStaticMeshComponent* MakeFxIsm(const FName& Name, class UMaterialInterface* Material, int32 SortPriority);

	UPROPERTY(VisibleAnywhere, Category = "Lake") TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere, Category = "Lake") TObjectPtr<UStaticMeshComponent> Surface;
	UPROPERTY(VisibleAnywhere, Category = "Lake") TObjectPtr<UStaticMeshComponent> Underside;
	UPROPERTY(VisibleAnywhere, Category = "Lake") TObjectPtr<UDecalComponent> ShoreDecal;
	UPROPERTY(VisibleAnywhere, Category = "Lake") TObjectPtr<UPostProcessComponent> UnderwaterPP;

private:
	UStaticMesh* BuildGridMesh(const FBRLakeLayout& L, bool bFlip, UMaterialInterface* Mat);
	static UTexture2D* MakeTex(int32 W, int32 H, EPixelFormat Fmt, const TCHAR* Name, UObject* Outer);

	UPROPERTY(Transient) TObjectPtr<UStaticMesh> SurfaceMesh;
	UPROPERTY(Transient) TObjectPtr<UStaticMesh> UndersideMesh;
	UPROPERTY(Transient) TObjectPtr<UTexture2D> SimTex;
	UPROPERTY(Transient) TObjectPtr<UTexture2D> RipTex;
	UPROPERTY(Transient) TObjectPtr<UTexture2D> InfoTex;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> WaterMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> UnderMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> DecalMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> PPMID;
	FBox WaterBounds = FBox(ForceInit);
	int32 SimW = 0, SimH = 0;
	float LastCamDepth = -1.0f;
};
