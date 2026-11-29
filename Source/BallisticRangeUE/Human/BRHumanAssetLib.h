// HUMANASSET (wave 4): editor-time builders for the generated human assets (/Game/BRHuman/**) + an in-game test harness.
// Owned by HUMANASSET (see ~/.cache/ue_destruction/wave4/humanasset/ASSETS.md). WOUND / BLOOD / BODYPHYS: read, do not edit;
// ask on the board.
//
// Editor (called from ue_scripts/human/import_humans.py through Python, WITH_EDITOR only):
//   ConfigureSkeleton   - bone translation retargeting (root/ik: Animation, pelvis: AnimationScaled, rest: Skeleton) and
//                         SK_Mannequin as a compatible skeleton (its animations / montages play on the BRHuman meshes).
//   BuildPhysicsAsset   - bodies / masses / constraints from the JSON spec the Blender build writes (manifest "physics").
//   DumpPhysicsAsset    - JSON of an existing physics asset (read-only; reference).
// Runtime test console (any -game run):
//   br.human.Spawn <id|all> [x y z] [yaw] [anim=idle|none|<path>]   br.human.Ragdoll <all|index> [1|0] [impulse=x,y,z]
//   br.human.Cam <x y z pitch yaw> [fov]   br.human.Trace <fx fy fz tx ty tz>   br.human.Report   br.human.Clear
#pragma once
#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Data/BRBehaviour.h"
#include "BRHumanAssetLib.generated.h"

class UPhysicsAsset;
class UMaterial;
class UMaterialExpression;
class USkeletalMesh;
class USkeleton;

UCLASS()
class BALLISTICRANGEUE_API UBRHumanAssetLib : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
public:
	/** Retargeting modes + compatible skeleton. Returns a short report. */
	UFUNCTION(BlueprintCallable, Category = "BRHuman")
	static FString ConfigureSkeleton(USkeleton* Skeleton, USkeleton* CompatibleSource, USkeletalMesh* RefPoseMesh = nullptr);

	/** Rebuilds PA from SpecJson (bodies: shapes in bone space cm, massKg; constraints: frames + limits deg; noCollide pairs)
	 *  and assigns it to Mesh. Returns a report ("ERROR ..." on failure). */
	UFUNCTION(BlueprintCallable, Category = "BRHuman")
	static FString BuildPhysicsAsset(UPhysicsAsset* PA, USkeletalMesh* Mesh, const FString& SpecJson);

	UFUNCTION(BlueprintCallable, Category = "BRHuman")
	static FString DumpPhysicsAsset(UPhysicsAsset* PA);

	/** Wires Expr's output OutputName into the material's Pixel Depth Offset input (not reachable from 5.8 Python). */
	UFUNCTION(BlueprintCallable, Category = "BRHuman")
	static FString ConnectPixelDepthOffset(UMaterial* Material, UMaterialExpression* Expr, const FString& OutputName);
};

/** Test-only behaviour on actors spawned by br.human.Spawn: logs the bone a bullet hit and stops generic destruction. */
UCLASS()
class BALLISTICRANGEUE_API UBRHumanHitLog : public UBRBehaviour
{
	GENERATED_BODY()
public:
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) override;
};
