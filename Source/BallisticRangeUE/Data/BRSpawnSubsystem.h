// BRSpawnSubsystem — spawns data-defined objects, owns the hit / blast dispatch to behaviours, hot reload and the live
// command inbox (LEAD).
//
// Spawnable spec (Config/BRData/Spawnables/**.json):
// {
//   "id": "red_metal_sphere", "extends": "sphere",            // optional inheritance (deep merge)
//   "shape": {"type": "sphere", "radiusCm": 25}               // | {"type": "box", "sizeCm": [x, y, z]}
//            | {"type": "cylinder", "radiusCm": 28, "heightCm": 88} | {"type": "mesh", "path": "/Game/...", "scale": 1}
//            | {"type": "generator", "name": "watermelon", ...generator params},
//   "material": "sheet_steel",                                // BRData material: destruction, FX, mass, buoyancy
//   "look": {"color": "red", "roughness": 0.45, "metallic": 0, "material": "/Game/...", "params": {"Name": 1 | [r,g,b]}},
//   "physics": {"mode": "simulate" | "static", "massKg": 7, "linearDamping": 0.05, "angularDamping": 0.1},
//   "hollow": {"wallCm": 0.12},                               // shell: mass = area x wall x density
//   "behaviours": ["floats", {"type": "explosive", "tntKg": 0.45}],
//   "destructible": true,                                     // false: generic destruction ignores it
//   "floats": true,                                           // register with the lake (default for simulated bodies)
//   "tags": ["BRMelon"]
// }
// Spawned actors carry the tags "BRSpawned", "BRSpawn=<id>", "BRMat=<material id>" and the spec's tags.
//
// Console (` key in the game) and the live inbox (Saved/BRLive/inbox.txt: one console command per line, executed and
// deleted within 0.5 s, results appended to Saved/BRLive/outbox.txt; ~/tools/bin/br-live writes it from WSL):
//   br.Spawn <id> [dist=<m>] [at=x,y,z] [count=N] [spacing=<m>] [yaw=<deg>] [key=value ...]
//       keys: radius height size scale mesh gen color rough metal mass physics material wall behaviour, or any dotted
//       spec path (look.params.Roughness=0.3).   e.g.  br.Spawn sphere color=red material=sheet_steel radius=30
//   br.Despawn [last|all|layout|<id>]    br.Respawn (= key H for spawned objects)    br.Reload [respawn]    br.List
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/Interface.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "BRSpawnSubsystem.generated.h"

class FJsonObject;
class FJsonValue;
class UBRBehaviour;
struct FBRMaterialDef;

/** WAVE 4 (LEAD): an actor class spawnable through "shape": {"type": "class", "class": "/Script/BallisticRangeUE.X" | "X",
 *  ...}. The spawner creates it deferred, calls ConfigureFromSpec (merged spec, before BeginPlay), finishes spawning,
 *  snaps it to the ground (unless "snap": false) and adds tags / behaviours like any spawnable. */
UINTERFACE(MinimalAPI)
class UBRSpawnConfigurable : public UInterface
{
	GENERATED_BODY()
};
class IBRSpawnConfigurable
{
	GENERATED_BODY()
public:
	virtual void ConfigureFromSpec(FName SpawnId, const TSharedPtr<FJsonObject>& Spec) = 0;
};

UCLASS()
class BALLISTICRANGEUE_API UBRSpawnSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRSpawnSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	/** Spawns spawnable Id at Xf (location = where it stands / its centre if !bSnapGround). Overrides merge over the spec. */
	AActor* Spawn(FName Id, const FTransform& Xf, const TSharedPtr<FJsonObject>& Overrides = nullptr, bool bSnapGround = true, bool bLayout = false, FString* OutInfo = nullptr);
	/** Spawns in front of the player's view (DistM, stopped by what the view ray hits), on the ground. */
	AActor* SpawnInView(FName Id, float DistM, const TSharedPtr<FJsonObject>& Overrides, float SideOffsetM = 0.f, FString* OutInfo = nullptr);
	/** (Re)spawns Layout/*.json (despawns the previous layout objects first). Runs automatically once the levels are in. */
	void SpawnLayout();
	/** Key H: destroys + respawns every spawned object at its original transform, OnReset on level behaviours. */
	void ResetAll();
	/** "last" | "all" | "layout" | <spawnable id>. Returns the count removed. */
	int32 Despawn(const FString& What);
	/** Forgets A's spawn record (key H / br.Respawn will not bring it back) and destroys it unless !bDestroy. */
	bool DespawnActor(AActor* A, bool bDestroy = true);
	/** True once the streaming levels are loaded and the layout / attach rules ran. */
	bool IsWorldReady() const { return bReady; }

	/** Bullet hit: runs the hit actor's behaviours (priority order) until one handles it. */
	FBRHitResponse DispatchBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM);
	/** Blast: OnBlast on every behaviour-carrying actor within reach (called from UBRDestructionSubsystem::ApplyBlast). */
	void DispatchBlast(const FVector& PosCm, float TntKg);

	/** Material of an actor from its "BRMat=<id>" tag (spawned or attached), else nullptr. */
	static const FBRMaterialDef* MaterialOf(const AActor* Actor);
	static void GetBehaviours(const AActor* Actor, TArray<UBRBehaviour*>& Out);

	/** Console-style command handler shared by the console and the inbox. Returns false if not a br.* spawn command. */
	bool RunCommand(const FString& Cmd, const TArray<FString>& Args, FOutputDevice& Ar);

private:
	struct FRecord
	{
		FName Id;
		FTransform Xf;
		TSharedPtr<FJsonObject> Overrides;
		bool bSnap = true;
		bool bLayout = false;
		TWeakObjectPtr<AActor> Actor;
		bool bPendingRespawn = false;   // W11 STUTTER (ADD): a human waiting for its staggered respawn after ResetAll
		bool bPendingHuman = false;     // W12 STUTTER: that pending record is a human (decided before its actor went)
	};
	/** W11 STUTTER (ADD): respawns pending human records, about one per frame (Tick). */
	void PumpPendingRespawns();
	bool bAnyPendingRespawn = false;
	AActor* SpawnInternal(FName Id, const FTransform& Xf, const TSharedPtr<FJsonObject>& Overrides, bool bSnap, FString* OutInfo);
	AActor* SpawnClassActor(FName Id, const FTransform& Xf, const TSharedPtr<FJsonObject>& Spec, const FBRMaterialDef& Mat, bool bSnap, FString* OutInfo);
	void AddSpecTagsAndBehaviours(AActor* A, FName Id, const TSharedPtr<FJsonObject>& Spec, const FBRMaterialDef& Mat);
	void ApplyAttachRules();
	void PollInbox();
	TSharedPtr<FJsonObject> ParseOverrides(const TArray<FString>& Args, int32 First, TMap<FString, FString>& OutReserved) const;

	TArray<FRecord> Records;
	TArray<TWeakObjectPtr<AActor>> Attached;
	bool bReady = false;
	float Age = 0.f, PollT = 0.f, InboxT = 0.f;
	int32 SpawnSerial = 0;
};
