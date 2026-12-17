// SUBSTRATE: material of a bullet hit (data-driven, Config/BRData/Materials/classify.json). Order (CONTRACT, DATA-DRIVEN
// CORE): actor tag "BRMat=<id>" (spawned / attached objects) -> classify.json "overrides" on the struck face's material
// name -> BRData::ClassifyByNames(material name) -> overrides / ClassifyByNames on mesh + actor + component names ->
// landscape = soil -> archetype default (logged once as "BRDEST unclassified"). Generic material names
// (ignoreMaterialPrefixes) fall through to the object names. Keywords came from a survey of every primitive of
// Range_Main + sublevels (0 unclassified).
#include "Destruction/BRDestructionSubsystem.h"

#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "LandscapeHeightfieldCollisionComponent.h"
#include "LandscapeProxy.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRDestClass, Log, All);

namespace
{
UMaterialInterface* FaceMaterial(const FHitResult& Hit)
{
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!C)
	{
		return nullptr;
	}
	UMaterialInterface* M = nullptr;
	if (Hit.FaceIndex >= 0)
	{
		int32 Sec = 0;
		M = C->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Sec);
	}
	if (!M && C->GetNumMaterials() == 1)
	{
		M = C->GetMaterial(0);
	}
	return M;
}

FString ObjectNames(const FHitResult& Hit)
{
	FString N;
	if (const UPrimitiveComponent* C = Hit.GetComponent())
	{
		if (const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C))
		{
			if (Sm->GetStaticMesh())
			{
				N += Sm->GetStaticMesh()->GetName() + TEXT(" ");
			}
		}
		N += C->GetName() + TEXT(" ");
	}
	if (const AActor* A = Hit.GetActor())
	{
#if WITH_EDITOR
		N += A->GetActorLabel() + TEXT(" ");
#endif
		N += A->GetName();
	}
	return N.ToLower();
}

const FBRMaterialDef* MatchNames(const FString& Lower)
{
	if (Lower.IsEmpty())
	{
		return nullptr;
	}
	for (const BRDestCfg::FOverride& O : BRDestCfg::Get().Overrides)
	{
		if (Lower.Contains(O.Match))
		{
			if (const FBRMaterialDef* D = BRData::FindMaterial(O.Material))
			{
				return D;
			}
		}
	}
	return BRData::ClassifyByNames(Lower);
}
}

const TCHAR* UBRDestructionSubsystem::MatName(EBRDestMat M)
{
	switch (M)
	{
	case EBRDestMat::SteelPlate: return TEXT("steel plate");
	case EBRDestMat::SheetMetal: return TEXT("sheet metal");
	case EBRDestMat::Wood: return TEXT("wood");
	case EBRDestMat::Concrete: return TEXT("concrete");
	case EBRDestMat::Stone: return TEXT("stone");
	case EBRDestMat::Glass: return TEXT("glass");
	case EBRDestMat::Ceramic: return TEXT("ceramic");
	case EBRDestMat::Plastic: return TEXT("plastic");
	case EBRDestMat::Rubber: return TEXT("rubber");
	case EBRDestMat::Soft: return TEXT("soft");
	case EBRDestMat::Foliage: return TEXT("tree");
	case EBRDestMat::Soil: return TEXT("soil");
	}
	return TEXT("?");
}

float UBRDestructionSubsystem::SolidDensity(EBRDestMat M)
{
	return BRData::DefaultFor(M).DensityKgM3;
}

const FBRMaterialDef* UBRDestructionSubsystem::ClassifyNamesDef(const FString& MaterialName, const FString& ObjectName)
{
	FString Mat = MaterialName.ToLower();
	for (const FString& P : BRDestCfg::Get().IgnoreMatPrefixes)
	{
		if (Mat.StartsWith(P))
		{
			Mat.Reset();
			break;
		}
	}
	if (const FBRMaterialDef* D = MatchNames(Mat))
	{
		return D;
	}
	return MatchNames(ObjectName.ToLower());
}

EBRDestMat UBRDestructionSubsystem::ClassifyNames(const FString& MaterialName, const FString& ObjectName, bool& bKnown)
{
	const FBRMaterialDef* D = ClassifyNamesDef(MaterialName, ObjectName);
	bKnown = D != nullptr;
	return D ? D->Archetype : EBRDestMat::SheetMetal;
}

bool UBRDestructionSubsystem::IsPassThrough(const FHitResult& Hit)
{
	UMaterialInterface* M = FaceMaterial(Hit);
	if (!M)
	{
		return false;
	}
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	if (const UMaterial* Base = M->GetBaseMaterial())
	{
		const FString B = Base->GetName();
		for (const FString& P : Cfg.PassBaseMaterials)
		{
			if (B == P)
			{
				return true;   // every leaf / grass / flower card of this project derives from M_BR_Foliage / M_BR_Grass
			}
		}
	}
	return BRDestCfg::AnyOf(M->GetName().ToLower(), Cfg.PassKeywords);
}

const FBRMaterialDef& UBRDestructionSubsystem::HitMaterial(const FHitResult& Hit, bool* bOutKnown)
{
	if (bOutKnown)
	{
		*bOutKnown = true;
	}
	const UPrimitiveComponent* C = Hit.GetComponent();
	const AActor* A = Hit.GetActor();
	if (A)
	{
		if (const FBRMaterialDef* D = UBRSpawnSubsystem::MaterialOf(A))
		{
			return *D;
		}
	}
	if (!C || (A && A->IsA<ALandscapeProxy>()) || C->IsA<ULandscapeHeightfieldCollisionComponent>())
	{
		return BRData::DefaultFor(EBRDestMat::Soil);
	}
	// W12 DEST (SWEEP, user play.log 11:19): a debris piece / promoted fragment / converted object is a bare
	// DynamicMeshComponent on an unnamed actor: classified by names it became 'sheet metal (default)' (a katana-cut
	// sandbag piece got the steel blade FX + sound). The material this subsystem gave it wins.
	if (const UWorld* W = BRDestCfg::Get().bPieceHitMaterial ? C->GetWorld() : nullptr)   // destruction.json classify.pieceMaterials false = old
	{
		if (const UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>())
		{
			if (const FBRMaterialDef* D = Ds->KnownMaterialOf(C))
			{
				return *D;
			}
		}
		// a component that carries its material (coverage structure stubs: "BRMat=<id>" component tag)
		for (const FName& T : C->ComponentTags)
		{
			const FString Ts = T.ToString();
			if (Ts.StartsWith(TEXT("BRMat=")))
			{
				if (const FBRMaterialDef* D = BRData::FindMaterial(FName(*Ts.Mid(6))))
				{
					return *D;
				}
			}
		}
	}
	const UMaterialInterface* M = FaceMaterial(Hit);
	const FString MatN = M ? M->GetName() : FString();
	const FString Obj = ObjectNames(Hit);
	if (const FBRMaterialDef* D = ClassifyNamesDef(MatN, Obj))
	{
		return *D;
	}
	if (bOutKnown)
	{
		*bOutKnown = false;
	}
	static TSet<FString> Logged;
	const FString Key = MatN + TEXT("|") + Obj;
	if (!Logged.Contains(Key))
	{
		Logged.Add(Key);
		UE_LOG(LogBRDestClass, Warning, TEXT("BRDEST unclassified: material '%s' object '%s' -> sheet metal (default)"), *MatN, *Obj);
	}
	return BRData::DefaultFor(EBRDestMat::SheetMetal);
}

const FBRMaterialDef* UBRDestructionSubsystem::KnownMaterialOf(const UPrimitiveComponent* C) const
{
	// a debris piece, a record's replacement or a registered (latent) fragment: the material it was made of
	const FName Id = PieceMaterial(C);
	return Id.IsNone() ? nullptr : BRData::FindMaterial(Id);
}

EBRDestMat UBRDestructionSubsystem::Classify(const FHitResult& Hit)
{
	return HitMaterial(Hit).Archetype;
}
