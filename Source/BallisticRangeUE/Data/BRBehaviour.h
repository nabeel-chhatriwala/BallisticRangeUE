// BRBehaviour — plug-in behaviours for objects (LEAD). A behaviour is a small actor component registered by a type
// name; spawnable specs list them ("behaviours": ["floats", {"type": "explosive", "tntKg": 0.45}]) and Attach/*.json
// gives them to existing level actors. New object kinds should be DATA (a spawnable JSON using existing behaviours);
// a genuinely new behaviour is ONE subclass + BR_REGISTER_BEHAVIOUR("name", UClass) in its .cpp — no other code changes.
//
// Generators make procedural meshes for spawnables with "shape": {"type": "generator", "name": "...", ...}
// (watermelon, jar, ...): BR_REGISTER_GENERATOR("name", Fn).
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "BRBehaviour.generated.h"

class FJsonObject;
class FJsonValue;
class UMaterialInterface;

UCLASS(Abstract)
class BALLISTICRANGEUE_API UBRBehaviour : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRBehaviour();

	/** Params: this behaviour's JSON object (or empty). Spec: the owner's resolved spawnable spec (null for level actors). */
	virtual void Configure(const TSharedPtr<FJsonObject>& Params, const TSharedPtr<FJsonObject>& Spec) {}
	/** A bullet hit the owner. Return bHandled to stop the generic destruction of this hit (FX are then yours). */
	virtual FBRHitResponse OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM) { return FBRHitResponse(); }
	/** A blast front reached the owner (peak incident overpressure kPa, positive-phase impulse Pa*s). */
	virtual void OnBlast(const FVector& PosCm, float TntKg, float OverpressureKPa, float ImpulsePaS) {}
	/** Key H on a LEVEL actor (spawned actors are destroyed + respawned instead). */
	virtual void OnReset() {}

	/** Higher runs first. */
	UPROPERTY(VisibleAnywhere, Category = "BR") int32 Priority = 0;
	UPROPERTY(VisibleAnywhere, Category = "BR") FName Type;
};

namespace BRBehaviours
{
	using FClassFn = UClass* (*)();
	BALLISTICRANGEUE_API void Register(const TCHAR* Type, FClassFn Fn);
	BALLISTICRANGEUE_API UClass* Find(const FString& Type);
	BALLISTICRANGEUE_API TArray<FString> Types();
	/** Creates, configures and registers a behaviour from a JSON value ("name" or {"type": "name", ...}). */
	BALLISTICRANGEUE_API UBRBehaviour* AddTo(AActor* Owner, const TSharedPtr<FJsonValue>& Def, const TSharedPtr<FJsonObject>& Spec);
	struct FAutoRegister
	{
		FAutoRegister(const TCHAR* Type, FClassFn Fn) { Register(Type, Fn); }
	};
}
// __COUNTER__ (not __LINE__): unique within a unity blob too (TOOLS 2026-11-28)
#define BR_REGISTER_BEHAVIOUR(TypeName, Class) \
	static BRBehaviours::FAutoRegister UE_JOIN(GBRBehaviourReg_, __COUNTER__)(TEXT(TypeName), []() -> UClass* { return Class::StaticClass(); });

struct FBRGenerated
{
	UE::Geometry::FDynamicMesh3 Mesh;          // cm, actor-local, pivot = where the actor stands; MaterialID attribute -> Materials
	TArray<UMaterialInterface*> Materials;     // used immediately by the caller (create MIDs with the World as outer)
	TArray<TArray<FVector>> ConvexHulls;       // optional collision hulls (cm, local); empty = one hull of all vertices
	float VolumeCm3 = 0.f;                     // optional (mass = volume x density when the spec gives no massKg)
};

namespace BRGenerators
{
	using FFn = TFunction<bool(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 Seed, FBRGenerated& Out)>;
	BALLISTICRANGEUE_API void Register(const TCHAR* Name, FFn Fn);
	BALLISTICRANGEUE_API const FFn* Find(const FString& Name);
	BALLISTICRANGEUE_API TArray<FString> Names();
	struct FAutoRegister
	{
		FAutoRegister(const TCHAR* Name, FFn Fn) { Register(Name, MoveTemp(Fn)); }
	};
}
#define BR_REGISTER_GENERATOR(Name, Fn) \
	static BRGenerators::FAutoRegister UE_JOIN(GBRGeneratorReg_, __COUNTER__)(TEXT(Name), Fn);

namespace BRBlast
{
	/** Surface-burst blast at DistM from TntKg: peak incident overpressure (kPa) and positive-phase impulse (Pa*s).
	 *  Implemented in Boom/BRBlast.cpp (BOOM owns it; initial version = Kinney-Graham with 1.8x surface reflection). */
	BALLISTICRANGEUE_API void Peak(float TntKg, float DistM, float& OutOverpressureKPa, float& OutImpulsePaS);
	/** Distance (m) at which the overpressure falls to KPa. */
	BALLISTICRANGEUE_API float RadiusForOverpressure(float TntKg, float KPa);
}
