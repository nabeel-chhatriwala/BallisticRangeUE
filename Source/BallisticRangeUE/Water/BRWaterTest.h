// LAKE agent: offscreen water autotest (-BRWaterTest [-BRWaterOut=<dir>] [-BRWaterScenes=a,b,..]) + console commands
//   br.water.shot <gun> <fromX> <fromY> <fromZ> <toX> <toY> <toZ>   (world cm; runs UBRWaterSubsystem::TestBulletSegment)
//   br.water.boom <x> <y> <z> <radiusCm> <strengthMs>
//   br.water.float <x> <y> <z> <sizeCm> <relDensity> [sphere]
//   br.water.stats
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRWaterTest.generated.h"

class ACameraActor;

UCLASS()
class BALLISTICRANGEUE_API UBRWaterTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRWaterTestSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }

	/** Fires a synthetic bullet of the gun's standard load from From to To (cm) at the water. Returns a log line. */
	static FString WaterShot(UWorld* World, FName Gun, const FVector& From, const FVector& To);
	/** Spawns a simulated cube / sphere floater. */
	static AActor* SpawnFloater(UWorld* World, const FVector& Pos, float SizeCm, float RelDensity, bool bSphere);

private:
	void StartScene();
	UPROPERTY(Transient) TObjectPtr<ACameraActor> Cam;
	UPROPERTY(Transient) TArray<TObjectPtr<AActor>> Spawned;
	TArray<FString> Scenes;
	FString OutDir;
	int32 Scene = -1;
	int32 Shot = 0;
	float T = 0.0f, Wait = 0.0f;
	bool bStarted = false;
	double SceneTickMs = 0.0, SceneTickMax = 0.0;
	int32 SceneFrames = 0;
	bool bDrivePawn = false;   // "wade" scene: walk the player into the lake
};
