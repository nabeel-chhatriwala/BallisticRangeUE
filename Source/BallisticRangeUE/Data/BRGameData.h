// BRGameData — the data-driven core (LEAD). Everything tunable or "content-like" lives in JSON under
// Config/BRData/ and is hot-reloaded while the game runs (file change -> reload within ~1 s, or `br.Reload`):
//
//   Materials/*.json   {"materials": {"<id>": {...}}}  merged per id across files (each agent owns one file:
//                      base.json LEAD, classify.json SUBSTRATE, penetration.json OPS, fx.json FXTEST).
//                      Typed fields: archetype, density (kg/m3), strength, thicknessCm, interiorColor, fxSet,
//                      soundSet, keywords[], classifyPriority, look{color, roughness, metallic, material}.
//   Spawnables/**.json one spec per file ({"id": ...}) or {"spawnables": [...]}; "extends": "<id>" inherits (deep merge).
//                      See Data/BRSpawnSubsystem.h for the spec format.
//   Layout/*.json      {"place": [{"id", "pos": [x,y,z] cm world, "yaw", "snap": "ground", "overrides": {...}}]}
//   Attach/*.json      {"attach": [{"match": ["jerrycan", ...], "material": "<id>", "behaviours": [...]}]} — gives
//                      behaviours / a material to EXISTING level actors whose actor / mesh names contain a keyword.
//   (areas may add their own files, e.g. water.json — read them with BRData::LoadJsonFile + BRData::FileChanged)
//
// Lifetime: pointers / references returned here stay valid until the next reload (game thread). Copy what you keep.
#pragma once

#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"

class FJsonObject;
class FJsonValue;

BALLISTICRANGEUE_API DECLARE_LOG_CATEGORY_EXTERN(LogBRData, Log, All);

struct BALLISTICRANGEUE_API FBRMaterialDef
{
	FName Id;
	EBRDestMat Archetype = EBRDestMat::Soil;   // how it breaks + default FX family
	float DensityKgM3 = 1000.f;
	float Strength = 1.f;                     // resistance multiplier vs the archetype's reference material
	float ThicknessCm = 0.f;                  // default gauge / thickness when it cannot be measured (0 = unknown)
	FLinearColor InteriorColor = FLinearColor(0.3f, 0.3f, 0.3f);
	FName FxSet;                              // None = archetype default
	FName SoundSet;
	TArray<FString> Keywords;                 // lower-case; classification of level objects by name
	int32 ClassifyPriority = 0;               // higher wins when several materials match
	TSharedPtr<FJsonObject> Json;             // merged object: every field from every file (agent-specific knobs)

	double Num(const FString& Path, double Default) const;
	FString Str(const FString& Path, const FString& Default = FString()) const;
	bool Has(const FString& Path) const;
};

struct BALLISTICRANGEUE_API FBRSpawnDef
{
	FName Id;
	TSharedPtr<FJsonObject> Json;   // resolved spec ("extends" applied)
	FString SourceFile;
};

namespace BRData
{
	struct FPlacement
	{
		FName Id;
		FVector PosCm = FVector::ZeroVector;
		float YawDeg = 0.f;
		bool bSnapGround = true;
		TSharedPtr<FJsonObject> Overrides;
		FString SourceFile;
	};
	struct FAttachRule
	{
		TArray<FString> Match;          // lower-case keywords
		FName Material;
		TArray<TSharedPtr<FJsonValue>> Behaviours;
	};
	enum EChanged : uint32 { ChNone = 0, ChMaterials = 1, ChSpawnables = 2, ChLayout = 4, ChAttach = 8, ChOther = 16 };

	BALLISTICRANGEUE_API FString Root();                 // <Project>/Config/BRData
	BALLISTICRANGEUE_API void EnsureLoaded();
	/** Reloads everything; returns EChanged flags of the folders whose files changed since the last load. */
	BALLISTICRANGEUE_API uint32 Reload();
	/** Cheap mtime scan (call ~1 Hz); returns EChanged flags (0 = nothing changed). Does not reload. */
	BALLISTICRANGEUE_API uint32 PollChanges();
	BALLISTICRANGEUE_API int32 Version();

	BALLISTICRANGEUE_API const FBRMaterialDef* FindMaterial(FName Id);
	/** Id if known, else the default material of Archetype (never null). */
	BALLISTICRANGEUE_API const FBRMaterialDef& ResolveMaterial(FName Id, EBRDestMat Archetype);
	BALLISTICRANGEUE_API const FBRMaterialDef& DefaultFor(EBRDestMat Archetype);
	/** Best keyword match for lower-case names (actor / mesh / material names joined), or nullptr. */
	BALLISTICRANGEUE_API const FBRMaterialDef* ClassifyByNames(const FString& LowerNames);
	BALLISTICRANGEUE_API TArray<FName> MaterialIds();

	BALLISTICRANGEUE_API const FBRSpawnDef* FindSpawnable(FName Id);
	BALLISTICRANGEUE_API TArray<FName> SpawnableIds();
	BALLISTICRANGEUE_API const TArray<FPlacement>& Layout();
	BALLISTICRANGEUE_API const TArray<FAttachRule>& AttachRules();

	BALLISTICRANGEUE_API bool ParseArchetype(const FString& S, EBRDestMat& Out);
	BALLISTICRANGEUE_API const TCHAR* ArchetypeName(EBRDestMat A);

	// ─── JSON helpers (dotted paths: "shape.radiusCm") ──────────────────────────────────────────────────────────────
	BALLISTICRANGEUE_API TSharedPtr<FJsonObject> LoadJsonFile(const FString& Path, FString* OutError = nullptr);
	BALLISTICRANGEUE_API TSharedPtr<FJsonObject> Merge(const TSharedPtr<FJsonObject>& Base, const TSharedPtr<FJsonObject>& Over);
	BALLISTICRANGEUE_API TSharedPtr<FJsonValue> Get(const TSharedPtr<FJsonObject>& O, const FString& Path);
	BALLISTICRANGEUE_API double Num(const TSharedPtr<FJsonObject>& O, const FString& Path, double Default);
	BALLISTICRANGEUE_API FString Str(const TSharedPtr<FJsonObject>& O, const FString& Path, const FString& Default = FString());
	BALLISTICRANGEUE_API bool Bool(const TSharedPtr<FJsonObject>& O, const FString& Path, bool Default);
	BALLISTICRANGEUE_API FVector Vec(const TSharedPtr<FJsonObject>& O, const FString& Path, const FVector& Default);
	/** [r,g,b(,a)] linear, "#rrggbb" sRGB, or a colour name (red, olive, ...). */
	BALLISTICRANGEUE_API FLinearColor Color(const TSharedPtr<FJsonObject>& O, const FString& Path, const FLinearColor& Default);
	BALLISTICRANGEUE_API bool ParseColor(const FString& S, FLinearColor& Out);
	BALLISTICRANGEUE_API TSharedPtr<FJsonObject> Obj(const TSharedPtr<FJsonObject>& O, const FString& Path);
	/** Sets a value at a dotted path, creating objects on the way. */
	BALLISTICRANGEUE_API void Set(const TSharedPtr<FJsonObject>& O, const FString& Path, const TSharedPtr<FJsonValue>& V);
	/** "12.5" -> number, "1,2,3" -> array, "true"/"false" -> bool, else string. */
	BALLISTICRANGEUE_API TSharedPtr<FJsonValue> ParseLoose(const FString& S);
}
