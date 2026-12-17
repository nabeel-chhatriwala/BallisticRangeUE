#include "Weapon/BRViewmodelComponent.h"
#include "Perf/BRPerfLoad.h"   // W11 STUTTER: no FlushAsyncLoading for assets that do not exist

#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Modules/ModuleManager.h"
#include "Weapon/BRFxSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRViewmodel, Log, All);

namespace
{
constexpr float GDeg = PI / 180.0f;

float Soft(float X, float M) { return M * FMath::Tanh(X / M); }
float SmoothStep01(float X) { X = FMath::Clamp(X, 0.0f, 1.0f); return X * X * (3.0f - 2.0f * X); }
float Expo(float Dt, float Rate) { return 1.0f - FMath::Exp(-Dt * Rate); }
/** Ramp 0..1 over [A, B] (smooth). */
float Ramp(float T, float A, float B) { return SmoothStep01((T - A) / FMath::Max(1e-4f, B - A)); }
/** Spring-driven slam: accelerates into the stop (ease-in). */
float Slam(float T, float A, float B) { const float X = FMath::Clamp((T - A) / FMath::Max(1e-4f, B - A), 0.0f, 1.0f); return X * X; }

// hand anchors
enum EAnchor : int32 { AHome = 0, AGripR, ASupport, AMagL, APouch, AChargeL, ABoltKnob, AMagTap };

// W11 STUTTER: every gun switch called GetAssetsByPath here, which in the editor -game also walks every loaded object to
// find in-memory assets: 90-170 ms of each switch (Insights, wave 11 baseline: a repeated ar15 switch 391 ms). On-disk
// query (static mesh class only) + a per-directory cache of the found asset list. br.vm.MeshQueryCache 0 = the old query.
static TAutoConsoleVariable<int32> CVarVmMeshQueryCache(TEXT("br.vm.MeshQueryCache"), 1,
	TEXT("W11 STUTTER: 1 = viewmodel mesh folders are queried on disk once and cached (gun switch -100..170 ms); 0 = the old in-memory + disk query every switch."));

TArray<UStaticMesh*> MeshesIn(const FString& Dir)
{
	TArray<UStaticMesh*> Out;
	if (Dir.IsEmpty())
	{
		return Out;
	}
	FAssetRegistryModule& Arm = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	TArray<FAssetData> Assets;
	if (CVarVmMeshQueryCache.GetValueOnGameThread() != 0)
	{
		static TMap<FString, TArray<FAssetData>> GMeshDirCache;   // W11 STUTTER
		if (const TArray<FAssetData>* Hit = GMeshDirCache.Find(Dir))
		{
			Assets = *Hit;
		}
		else
		{
			FARFilter Filter;
			Filter.PackagePaths.Add(FName(*Dir));
			Filter.ClassPaths.Add(UStaticMesh::StaticClass()->GetClassPathName());
			Filter.bIncludeOnlyOnDiskAssets = true;
			Arm.Get().GetAssets(Filter, Assets);
			if (Assets.Num() == 0)
			{
				Arm.Get().ScanPathsSynchronous({Dir}, false);
				Arm.Get().GetAssets(Filter, Assets);
			}
			if (Assets.Num() > 0)
			{
				GMeshDirCache.Add(Dir, Assets);
			}
		}
	}
	else
	{
		Arm.Get().GetAssetsByPath(FName(*Dir), Assets, false);
	}
	if (Assets.Num() == 0)
	{
		Arm.Get().ScanPathsSynchronous({Dir}, false);
		Arm.Get().GetAssetsByPath(FName(*Dir), Assets, false);
	}
	for (const FAssetData& A : Assets)
	{
		if (A.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
		{
			if (UStaticMesh* M = Cast<UStaticMesh>(A.GetAsset()))
			{
				Out.Add(M);
			}
		}
	}
	return Out;
}

// HERO assets (round 3, hero-weapons agent): /Game/BRWeapons/Hero/<folder>/StaticMeshes replaces the gun / optic folder
// <...>/<folder>/StaticMeshes when it has meshes. br.vm.Hero 0 = old meshes (A/B), takes effect on the next gun switch.
TAutoConsoleVariable<int32> CVarRedDotFrame(TEXT("br.vm.RedDotFrame"), 0, TEXT("W6: 1 = draw the experimental reflex-frame boxes round the red dot (off: the gun's scope rings + the HUD dot)"));
TAutoConsoleVariable<int32> CVarKit(TEXT("br.vm.Kit"), 1, TEXT("1 = attachment dressing (FBRGunDef::KitDir: light, laser box, fore-grip...), 0 = bare gun (next gun switch)"));
TAutoConsoleVariable<int32> CVarHeroAssets(TEXT("br.vm.Hero"), 1, TEXT("1 = hero weapon meshes from /Game/BRWeapons/Hero (if present), 0 = legacy imports"));
TAutoConsoleVariable<int32> CVarBodyGunMeshes(TEXT("br.body.GunMeshes"), 1, TEXT("W2 BODY: third-person (shadow) gun meshes: 1 = legacy Nanite imports when present, 0 = the first-person hero meshes (next gun switch)"));

FString HeroDir(const FString& Dir)
{
	if (Dir.IsEmpty() || CVarHeroAssets.GetValueOnGameThread() == 0)
	{
		return Dir;
	}
	const FString Folder = FPaths::GetCleanFilename(FPaths::GetPath(Dir)).ToLower();   // .../ar15/StaticMeshes -> ar15
	const FString Hero = FString::Printf(TEXT("/Game/BRWeapons/Hero/%s/StaticMeshes"), *Folder);
	return MeshesIn(Hero).Num() > 0 ? Hero : Dir;
}

FTransform BlendPalm(const FTransform& A, const FTransform& B, float W)
{
	if (W <= 0.0f)
	{
		return A;
	}
	if (W >= 1.0f)
	{
		return B;
	}
	return FTransform(FQuat::Slerp(A.GetRotation(), B.GetRotation(), W).GetNormalized(), FMath::Lerp(A.GetLocation(), B.GetLocation(), W));
}
}

UBRViewmodelComponent::UBRViewmodelComponent()
{
	PrimaryComponentTick.bCanEverTick = false;   // driven by the owner (after its camera update)
}

void UBRViewmodelComponent::ClearGun()
{
	for (UStaticMeshComponent* P : Parts)
	{
		if (P)
		{
			P->DestroyComponent();
		}
	}
	Parts.Reset();
	MagParts.Reset();
	OcularPart = nullptr;
	for (UStaticMeshComponent* P : ShadowParts)
	{
		if (P)
		{
			P->DestroyComponent();
		}
	}
	ShadowParts.Reset();
	ShadowTwinOf.Reset();
	MagTwins.Reset();
	for (USceneComponent* R : Roots3P)
	{
		if (R)
		{
			R->DestroyComponent();
		}
	}
	Roots3P.Reset();
	Root3POf.Reset();
	if (GunRoot3P)
	{
		GunRoot3P->DestroyComponent();
		GunRoot3P = nullptr;
	}
	for (USceneComponent* R : ExtraRoots)
	{
		if (R)
		{
			R->DestroyComponent();
		}
	}
	ExtraRoots.Reset();
	for (TObjectPtr<USceneComponent>* R : {&BoltRotRoot, &SlideRoot, &MagRoot, &ChargeRoot, &GunRoot})
	{
		if (*R)
		{
			(*R)->DestroyComponent();
			*R = nullptr;
		}
	}
	Gun = nullptr;
}

USceneComponent* UBRViewmodelComponent::MakeRoot(USceneComponent* Parent, const FName& Name, const FTransform& Rel)
{
	UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	USceneComponent* R = NewObject<USceneComponent>(Outer, MakeUniqueObjectName(Outer, USceneComponent::StaticClass(), Name));
	R->SetupAttachment(Parent);
	R->SetRelativeTransform(Rel);
	R->RegisterComponent();
	// W2 BODY: mirror every part root under the third-person gun root (moving parts copy their first-person pose)
	if (USceneComponent* const* P3 = Root3POf.Find(Parent))
	{
		USceneComponent* M = NewObject<USceneComponent>(Outer, MakeUniqueObjectName(Outer, USceneComponent::StaticClass(), FName(*(Name.ToString() + TEXT("_3P")))));
		M->SetupAttachment(*P3);
		M->SetRelativeTransform(Rel);
		M->RegisterComponent();
		Roots3P.Add(M);
		Root3POf.Add(R, M);
	}
	return R;
}

UMaterialInterface* UBRViewmodelComponent::GunMaterial(UMaterialInterface* Source)
{
	if (!Source)
	{
		return nullptr;
	}
	const FString Key = Source->GetName();
	if (TObjectPtr<UMaterialInterface>* Found = MaterialCache.Find(Key))
	{
		return Found->Get() ? Found->Get() : Source;
	}
	const FString Path = FString::Printf(TEXT("/Game/BRWeapons/Materials/MI_Gun_%s.MI_Gun_%s"), *Key, *Key);
	UMaterialInterface* Mi = BRPerfLoad::LoadIfExists<UMaterialInterface>(Path);   // W11 STUTTER
	MaterialCache.Add(Key, Mi);
	return Mi ? Mi : Source;
}

UStaticMeshComponent* UBRViewmodelComponent::AddPart(UStaticMesh* Mesh, USceneComponent* Parent, const FVector& RelLoc, bool bFirstPersonPart, bool bTwin)
{
	UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UStaticMeshComponent* C = nullptr;
	if (bFirstPersonPart)
	{
		C = NewObject<UStaticMeshComponent>(Outer, MakeUniqueObjectName(Outer, UStaticMeshComponent::StaticClass(), FName(*FString::Printf(TEXT("VM_%s"), *Mesh->GetName()))));
		C->SetupAttachment(Parent);
		// glTF node transforms are baked as (x, z, y)*100: identity Godot placement = relative yaw +90
		C->SetRelativeLocationAndRotation(RelLoc, FRotator(0.0, 90.0, 0.0));
		C->SetStaticMesh(Mesh);
		C->SetMobility(EComponentMobility::Movable);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->SetCastShadow(false);
		C->bReceivesDecals = false;
		C->bAffectDistanceFieldLighting = false;
		C->bVisibleInRayTracing = false;
		C->FirstPersonPrimitiveType = bFirstPerson ? EFirstPersonPrimitiveType::FirstPerson : EFirstPersonPrimitiveType::None;
		C->LightingChannels.bChannel0 = true;
		C->LightingChannels.bChannel1 = true;   // round 3: the character's viewmodel fill / rim lights (channel 1 only)
		for (int32 I = 0; I < Mesh->GetStaticMaterials().Num(); ++I)
		{
			if (UMaterialInterface* M = GunMaterial(Mesh->GetMaterial(I)))
			{
				C->SetMaterial(I, M);
			}
		}
		C->SetHiddenInGame(bHiddenGun);
		C->RegisterComponent();
		Parts.Add(C);
	}
	if (bTwin && GetWorld() && GetWorld()->IsGameWorld())
	{
		// first-person primitives cannot cast shadows: a world-space twin (hidden from the owner's view) does it. W2 BODY:
		// the twins hang under the third-person gun root (carried by the full body), not under the first-person gun.
		USceneComponent* const* P3 = Root3POf.Find(Parent);
		UStaticMeshComponent* Tw = NewObject<UStaticMeshComponent>(Outer, MakeUniqueObjectName(Outer, UStaticMeshComponent::StaticClass(), FName(*FString::Printf(TEXT("VMS_%s"), *Mesh->GetName()))));
		Tw->SetupAttachment(P3 ? *P3 : Parent);
		Tw->SetRelativeLocationAndRotation(RelLoc, FRotator(0.0, 90.0, 0.0));
		Tw->SetStaticMesh(Mesh);
		Tw->SetMobility(EComponentMobility::Movable);
		Tw->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Tw->SetGenerateOverlapEvents(false);
		Tw->SetCastShadow(true);
		Tw->bCastDynamicShadow = true;
		Tw->bReceivesDecals = false;
		Tw->bAffectDistanceFieldLighting = false;
		Tw->bVisibleInRayTracing = false;
		Tw->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::WorldSpaceRepresentation;
		for (int32 I = 0; I < Mesh->GetStaticMaterials().Num(); ++I)
		{
			if (UMaterialInterface* M = GunMaterial(Mesh->GetMaterial(I)))
			{
				Tw->SetMaterial(I, M);
			}
		}
		Tw->SetHiddenInGame(bHidden3P);
		Tw->SetVisibility(!bHidden3P);
		Tw->RegisterComponent();
		ShadowParts.Add(Tw);
		if (C)
		{
			ShadowTwinOf.Add(C, Tw);
		}
		if (Gun && Gun->Mag.Meshes.Contains(Mesh->GetName()))
		{
			MagTwins.Add(Tw);
		}
		if (!C)
		{
			return Tw;
		}
	}
	return C;
}

void UBRViewmodelComponent::SetThirdPersonGun(const FTransform& RootWorld)
{
	if (!GunRoot3P)
	{
		return;
	}
	GunRoot3P->SetWorldTransform(RootWorld);
	for (const TPair<USceneComponent*, USceneComponent*>& Kv : Root3POf)
	{
		if (Kv.Key && Kv.Value && Kv.Key != GunRoot)
		{
			const FTransform& Rel = Kv.Key->GetRelativeTransform();
			if (!Rel.Equals(Kv.Value->GetRelativeTransform(), 1e-4))
			{
				Kv.Value->SetRelativeTransform(Rel);
			}
		}
	}
}

void UBRViewmodelComponent::SetThirdPersonHidden(bool bHidden)
{
	if (bHidden == bHidden3P)
	{
		return;
	}
	bHidden3P = bHidden;
	for (UStaticMeshComponent* Tw : ShadowParts)
	{
		if (Tw)
		{
			const bool bH = bHidden || (MagTwins.Contains(Tw) && MagState == EMag::Hidden);
			Tw->SetHiddenInGame(bH);
			Tw->SetVisibility(!bH);
		}
	}
}

bool UBRViewmodelComponent::SetGun(FName GunId)
{
	const FBRGunDef* Def = BRWeapon::FindGun(GunId);
	if (!Def)
	{
		return false;
	}
	ClearGun();
	ClearHomeCorrections();
	Gun = Def;
	MuzzleLocal = BRWeapon::GunMmToRoot(Def->MuzzleMm);
	FlashLocal = BRWeapon::GunMmToRoot(Def->FlashMm);
	EyeLocal = BRWeapon::GunMmToRoot(Def->EyeMm);
	GripLocal = BRWeapon::GunMmToRoot(Def->GripMm);

	GunRoot = MakeRoot(this, TEXT("GunRoot"), FTransform::Identity);
	if (GetWorld() && GetWorld()->IsGameWorld())
	{
		// W2 BODY: third-person gun root on the owner's root component (unscaled), placed every frame by the character
		UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
		GunRoot3P = NewObject<USceneComponent>(Outer, MakeUniqueObjectName(Outer, USceneComponent::StaticClass(), TEXT("GunRoot3P")));
		USceneComponent* P = GetOwner() && GetOwner()->GetRootComponent() ? GetOwner()->GetRootComponent() : static_cast<USceneComponent*>(this);
		GunRoot3P->SetupAttachment(P);
		GunRoot3P->RegisterComponent();
		GunRoot3P->SetWorldTransform(GunRoot->GetComponentTransform());
		Root3POf.Add(GunRoot, GunRoot3P);
	}
	SlideRoot = MakeRoot(GunRoot, TEXT("SlideRoot"), FTransform::Identity);
	BoltRotRoot = MakeRoot(SlideRoot, TEXT("BoltRotRoot"), FTransform::Identity);
	MagRoot = MakeRoot(GunRoot, TEXT("MagRoot"), FTransform::Identity);
	ChargeRoot = MakeRoot(GunRoot, TEXT("ChargeRoot"), FTransform::Identity);
	TArray<USceneComponent*> PoseRoots;
	for (const FBRPartGroup& G : Def->StaticPoses)
	{
		USceneComponent* R = MakeRoot(GunRoot, TEXT("PoseRoot"), FTransform(G.Rotation, BRWeapon::GunMmToRoot(G.PivotMm)));
		ExtraRoots.Add(R);
		PoseRoots.Add(R);
	}

	int32 N = 0;
	const FString GunDir = HeroDir(Def->MeshDir);
	const FString OpticDir = HeroDir(Def->ScopeDir);
	// W2 BODY: the third-person (shadow-only) gun uses the legacy Nanite imports when they exist (same names / pivots):
	// cheap in the first-person VSM clipmap; the first-person view keeps the non-Nanite hero meshes
	const bool bLegacyTwins = CVarBodyGunMeshes.GetValueOnGameThread() != 0 && GunDir != Def->MeshDir && MeshesIn(Def->MeshDir).Num() > 0;
	const bool bLegacyOpticTwins = CVarBodyGunMeshes.GetValueOnGameThread() != 0 && OpticDir != Def->ScopeDir && MeshesIn(Def->ScopeDir).Num() > 0;
	if (bLegacyTwins)
	{
		for (UStaticMesh* M : MeshesIn(Def->MeshDir))
		{
			const FString Name = M->GetName();
			if (Def->SkipMeshes.Contains(Name))
			{
				continue;
			}
			USceneComponent* Parent = GunRoot;
			FVector Rel = FVector::ZeroVector;
			if (Def->BoltRot.Meshes.Contains(Name)) { Parent = BoltRotRoot; }
			else if (Def->Slide.Meshes.Contains(Name)) { Parent = SlideRoot; }
			else if (Def->Mag.Meshes.Contains(Name)) { Parent = MagRoot; }
			else if (Def->Charge.Meshes.Contains(Name)) { Parent = ChargeRoot; }
			else
			{
				for (int32 I = 0; I < Def->StaticPoses.Num(); ++I)
				{
					if (Def->StaticPoses[I].Meshes.Contains(Name))
					{
						Parent = PoseRoots[I];
						Rel = -BRWeapon::GunMmToRoot(Def->StaticPoses[I].PivotMm);
						break;
					}
				}
			}
			AddPart(M, Parent, Rel, false, true);
		}
	}
	for (UStaticMesh* M : MeshesIn(GunDir))
	{
		const FString Name = M->GetName();
		if (Def->SkipMeshes.Contains(Name))
		{
			continue;
		}
		USceneComponent* Parent = GunRoot;
		FVector Rel = FVector::ZeroVector;
		bool bMag = false;
		if (Def->BoltRot.Meshes.Contains(Name))
		{
			Parent = BoltRotRoot;
		}
		else if (Def->Slide.Meshes.Contains(Name))
		{
			Parent = SlideRoot;
		}
		else if (Def->Mag.Meshes.Contains(Name))
		{
			Parent = MagRoot;
			bMag = true;
		}
		else if (Def->Charge.Meshes.Contains(Name))
		{
			Parent = ChargeRoot;
		}
		else
		{
			for (int32 I = 0; I < Def->StaticPoses.Num(); ++I)
			{
				if (Def->StaticPoses[I].Meshes.Contains(Name))
				{
					Parent = PoseRoots[I];
					Rel = -BRWeapon::GunMmToRoot(Def->StaticPoses[I].PivotMm);
					break;
				}
			}
		}
		UStaticMeshComponent* C = AddPart(M, Parent, Rel, true, !bLegacyTwins);
		if (bMag)
		{
			MagParts.Add(C);
		}
		++N;
	}
	if (!Def->ScopeDir.IsEmpty())
	{
		USceneComponent* ScopeRoot = MakeRoot(GunRoot, TEXT("ScopeRoot"), FTransform(BRWeapon::GunMmToRoot(Def->ScopeMountMm)));
		ExtraRoots.Add(ScopeRoot);
		for (UStaticMesh* M : MeshesIn(OpticDir))
		{
			if (!Def->ScopeSkip.Contains(M->GetName()))
			{
				UStaticMeshComponent* C = AddPart(M, ScopeRoot, FVector::ZeroVector, true, !bLegacyOpticTwins);
				if (M->GetName() == TEXT("ocular_lens"))
				{
					OcularPart = C;
				}
				++N;
			}
		}
		if (bLegacyOpticTwins)
		{
			for (UStaticMesh* M : MeshesIn(Def->ScopeDir))
			{
				if (!Def->ScopeSkip.Contains(M->GetName()))
				{
					AddPart(M, ScopeRoot, FVector::ZeroVector, false, true);
				}
			}
		}
	}
	// W6 ARMORY: red dot = an open reflex window (four thin bars round the sight line + a mount block), built from the engine's
	// cube; the dot itself is drawn by the HUD on the screen centre (collimated: it is always where the bore points)
	if (Def->Optic.Kind == EBROpticKind::RedDot && CVarRedDotFrame.GetValueOnGameThread() != 0)
	{
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Cube && BaseMat)
		{
			UMaterialInstanceDynamic* Mat = UMaterialInstanceDynamic::Create(BaseMat, this);
			Mat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.002f, 0.002f, 0.002f));
			UObject* Outer = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
			const float Ey = static_cast<float>(Def->EyeMm.Y), Ez = 150.0f;   // window centre height (the sight line) / plane (mm behind the breech)
			auto Box = [&](const FVector& CenterMm, const FVector& SizeMm)
			{
				UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Outer, MakeUniqueObjectName(Outer, UStaticMeshComponent::StaticClass(), TEXT("VM_reddot")));
				C->SetupAttachment(GunRoot);
				C->SetRelativeLocation(BRWeapon::GunMmToRoot(CenterMm));
				C->SetRelativeScale3D(FVector(SizeMm.Z, SizeMm.X, SizeMm.Y) * 0.001);   // cube = 100 cm; gun root X = -z, Y = x, Z = y (mm -> cm / 100)
				C->SetStaticMesh(Cube);
				C->SetMaterial(0, Mat);
				C->SetMobility(EComponentMobility::Movable);
				C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				C->SetGenerateOverlapEvents(false);
				C->SetCastShadow(false);
				C->bReceivesDecals = false;
				C->bAffectDistanceFieldLighting = false;
				C->bVisibleInRayTracing = false;
				C->FirstPersonPrimitiveType = bFirstPerson ? EFirstPersonPrimitiveType::FirstPerson : EFirstPersonPrimitiveType::None;
				C->LightingChannels.bChannel0 = true;
				C->LightingChannels.bChannel1 = true;
				C->SetHiddenInGame(bHiddenGun);
				C->RegisterComponent();
				Parts.Add(C);
				++N;
			};
			const float Hw = 15.0f, Hh = 15.0f, Th = 3.0f, D = 40.0f;   // window half width / height, bar thickness, tube depth (mm)
			Box(FVector(0, Ey + Hh + Th * 0.5f, Ez), FVector(2 * Hw + 2 * Th, Th, D));
			Box(FVector(0, Ey - Hh - Th * 0.5f, Ez), FVector(2 * Hw + 2 * Th, Th, D));
			Box(FVector(-(Hw + Th * 0.5f), Ey, Ez), FVector(Th, 2 * Hh, D));
			Box(FVector(Hw + Th * 0.5f, Ey, Ez), FVector(Th, 2 * Hh, D));
			const float BaseTop = Ey - Hh - Th, BaseBot = 27.0f;   // rail top about 27 mm over the bore axis
			Box(FVector(0, (BaseTop + BaseBot) * 0.5f, Ez + 6.0f), FVector(30.0f, BaseTop - BaseBot, 50.0f));
		}
	}
	// round 4 (HC-VIEWMODEL): attachment dressing, modelled in gun space -> rides the gun root like the receiver parts
	if (!Def->KitDir.IsEmpty() && CVarKit.GetValueOnGameThread() != 0)
	{
		for (UStaticMesh* M : MeshesIn(Def->KitDir))
		{
			AddPart(M, GunRoot, FVector::ZeroVector);
			++N;
		}
	}
	SlideT = BoltT = ReloadT = -1.0f;
	bReloadQueued = bReloadDone = bHoldOpen = false;
	bReloadEmpty = true;
	ActionEvents = 0;
	ActW = 0.0f;
	// Don't transfer a slide impulse, hand jolt or finger curl to the next gun.
	FireAge = 10.f;
	KtP = KtR = RcP = RcR = RcPV = RcRV = FVector::ZeroVector;
	StP = StR = StPV = StRV = FVector::ZeroVector;
	SlideBack = BoltLift = ChargeBack = MagOut = 0.0f;
	MagState = EMag::Seated;
	ReloadPos = ReloadRot = FVector::ZeroVector;
	LeftPath.Reset();
	RightPath.Reset();
	ApplyParts();
	UE_LOG(LogBRViewmodel, Log, TEXT("viewmodel %s: %d part meshes (%d mag) from %s %s"), *Def->Id.ToString(), N, MagParts.Num(), *GunDir, *OpticDir);
	return N > 0;
}

void UBRViewmodelComponent::SetGunHidden(bool bHidden)
{
	if (bHidden == bHiddenGun)
	{
		return;
	}
	bHiddenGun = bHidden;
	for (UStaticMeshComponent* P : Parts)
	{
		if (P)
		{
			const bool bMagHidden = MagParts.Contains(P) && MagState == EMag::Hidden;
			P->SetHiddenInGame(bHidden || bMagHidden);
			P->SetVisibility(!(bHidden || bMagHidden));
			// W2 BODY: the third-person twins stay (the body still holds the gun in the full-screen scope view)
		}
	}
}

void UBRViewmodelComponent::SetFirstPersonRendering(bool bOn)
{
	bFirstPerson = bOn;
	for (UStaticMeshComponent* P : Parts)
	{
		if (P)
		{
			P->FirstPersonPrimitiveType = bOn ? EFirstPersonPrimitiveType::FirstPerson : EFirstPersonPrimitiveType::None;
			P->MarkRenderStateDirty();
		}
	}
}

void UBRViewmodelComponent::SetRenderFovs(float WorldHFovDeg, float FirstPersonHFovDeg, float FirstPersonScale)
{
	WorldHFov = WorldHFovDeg;
	FpHFov = FirstPersonHFovDeg;
	FpScale = FirstPersonScale;
}

void UBRViewmodelComponent::SetAdsImmediate(float InAds)
{
	Ads = FMath::Clamp(InAds, 0.0f, 1.0f);
	AdsE = BRWeapon::Smootherstep(Ads);
	Lag = LagV = MvP = MvV = KtP = KtR = RcP = RcPV = RcR = RcRV = StP = StPV = StR = StRV = CamKick = CamKickV = FVector::ZeroVector;
	Land = LandV = FVector2D::ZeroVector;
	CRoll = CRollV = FovP = Shake = 0.0f;
}

float UBRViewmodelComponent::GetViewmodelVFov(float WorldVFov) const
{
	if (!Gun)
	{
		return WorldVFov;
	}
	return FMath::Clamp(FMath::Lerp(BRWeapon::GetFraming(*Gun).VmFovDeg, WorldVFov, AdsE), 20.0f, 120.0f);
}

float UBRViewmodelComponent::GetCamRollDeg() const
{
	float Sr = 0.0f;
	if (Shake > 0.002f)
	{
		const float Tt = FireAge * 35.0f;
		Sr = (FMath::Sin(Tt * 0.91f + 2.0f) + 0.4f * FMath::Sin(Tt * 2.3f)) * 0.35f * Shake;   // deg
	}
	return CRoll / GDeg + Sr + CamKick.Z;
}

FRotator UBRViewmodelComponent::GetShakeRot() const
{
	// camera-only kick spring (pitch up / yaw), layered on the aim recoil: the "punch" of the report
	float Sp = 0.0f, Sy = 0.0f;
	if (Shake > 0.002f)
	{
		const float Tt = FireAge * 40.0f;
		Sp = (FMath::Sin(Tt * 1.07f + 0.3f) + 0.5f * FMath::Sin(Tt * 2.9f)) * 0.13f * Shake;
		Sy = (FMath::Sin(Tt * 0.83f + 1.7f) + 0.5f * FMath::Sin(Tt * 2.3f + 0.4f)) * 0.09f * Shake;
	}
	return FRotator(CamKick.X + Sp, CamKick.Y + Sy, 0.0f);
}

FVector UBRViewmodelComponent::GetShakeOffsetCm() const
{
	if (Shake <= 0.002f)
	{
		return FVector::ZeroVector;
	}
	const float Tt = T * 47.0f;
	const FVector G(FMath::Sin(Tt * 1.13f) + 0.5f * FMath::Sin(Tt * 2.71f), FMath::Sin(Tt * 1.37f + 1.0f) + 0.5f * FMath::Sin(Tt * 3.1f), 0.0f);
	return BRWeapon::GodotCamToUE(G * 0.0014f * Shake);
}

FVector UBRViewmodelComponent::GetMuzzleWorld() const
{
	return GunRoot ? GunRoot->GetComponentTransform().TransformPosition(MuzzleLocal) : GetComponentLocation();
}

FVector UBRViewmodelComponent::GetMuzzleDirWorld() const
{
	return GunRoot ? GunRoot->GetComponentTransform().TransformVectorNoScale(FVector::ForwardVector) : GetForwardVector();
}

FTransform UBRViewmodelComponent::GetGunRootInCamera() const
{
	return GunRoot ? GunRoot->GetRelativeTransform() * GetRelativeTransform() : FTransform::Identity;
}

FVector UBRViewmodelComponent::GetEyeWorld() const
{
	return GunRoot ? GunRoot->GetComponentTransform().TransformPosition(EyeLocal) : GetComponentLocation();
}

bool UBRViewmodelComponent::GetOcular(FVector& OutCenter, float& OutRadiusCm) const
{
	if (!OcularPart || !OcularPart->GetStaticMesh())
	{
		return false;
	}
	const FBoxSphereBounds B = OcularPart->GetStaticMesh()->GetBounds();
	OutCenter = OcularPart->GetComponentTransform().TransformPosition(B.Origin);
	// a thin disc across the bore: its radius is the largest half extent
	OutRadiusCm = FMath::Max3(B.BoxExtent.X, B.BoxExtent.Y, B.BoxExtent.Z);
	return true;
}

FVector UBRViewmodelComponent::VisibleFromTrue(const FVector& P) const
{
	// first-person primitives are drawn with x/y scaled by tan(world/2)/tan(fp/2) and depth by FpScale
	const FTransform Cam = GetComponentTransform();
	FVector Pc = Cam.InverseTransformPosition(P);
	const float S = bFirstPerson ? FMath::Tan(FMath::DegreesToRadians(WorldHFov) * 0.5f) / FMath::Tan(FMath::DegreesToRadians(FpHFov) * 0.5f) : 1.0f;
	const float Sc = bFirstPerson ? FpScale : 1.0f;
	Pc = FVector(Pc.X, Pc.Y * S, Pc.Z * S) * Sc;
	return Cam.TransformPosition(Pc);
}

void UBRViewmodelComponent::Jolt(const FVector& Vel, const FVector& RotVel)
{
	const float K = 1.0f - 0.7f * AdsE;
	StPV += Vel * K;
	StRV += RotVel * K;
}

void UBRViewmodelComponent::Foley(const TCHAR* Name, float Vol)
{
	if (!bQuiet && Gun)
	{
		if (!BRWeapon::PlayFoley(this, Name, Gun->Id, Vol))
		{
			UE_LOG(LogBRViewmodel, Verbose, TEXT("no foley %s/%s"), *Gun->Id.ToString(), Name);
		}
	}
}

void UBRViewmodelComponent::Event(int32 Bit, float At, float Now, TFunctionRef<void()> Fn, bool bEvents)
{
	if (Now >= At && !(ActionEvents & (1ull << Bit)))
	{
		ActionEvents |= (1ull << Bit);
		if (bEvents)
		{
			Fn();
		}
	}
}

void UBRViewmodelComponent::EjectCase(bool bLive)
{
	if (!Gun || bQuiet || !GunRoot)
	{
		return;
	}
	UBRFxSubsystem* Fx = GetWorld() ? GetWorld()->GetSubsystem<UBRFxSubsystem>() : nullptr;
	if (!Fx)
	{
		return;
	}
	const FTransform Root = GunRoot->GetComponentTransform();
	const FVector Port = VisibleFromTrue(Root.TransformPosition(BRWeapon::GunMmToRoot(Gun->EjectPortMm)));
	FVector Dir = Root.TransformVectorNoScale(BRWeapon::GunAxis(Gun->EjectDir).GetSafeNormal());
	Dir = (Dir + FMath::VRand() * 0.12f).GetSafeNormal();
	const FVector Vel = Dir * Gun->EjectSpeed * 100.0f * FMath::FRandRange(0.85f, 1.15f) + OwnerVel;
	// case axis along the bore at the port (head toward the shooter), tumbling end over end
	const FQuat Rot = Root.GetRotation() * FRotator(0.0, 90.0, 0.0).Quaternion();
	const FVector Spin = FVector(FMath::FRandRange(-300.0f, 300.0f), FMath::FRandRange(900.0f, 1800.0f) * (FMath::RandBool() ? 1 : -1), FMath::FRandRange(-500.0f, 500.0f));
	Fx->EjectCase(*Gun, Port, Rot, Vel, Spin, bFirstPerson ? FpScale : 1.0f, bLive);
}

void UBRViewmodelComponent::MuzzleFx()
{
	if (!Gun || bQuiet || !GunRoot || bHiddenGun)
	{
		return;
	}
	UBRFxSubsystem* Fx = GetWorld() ? GetWorld()->GetSubsystem<UBRFxSubsystem>() : nullptr;
	if (!Fx)
	{
		return;
	}
	const FTransform Root = GunRoot->GetComponentTransform();
	const FVector Vis = VisibleFromTrue(Root.TransformPosition(FlashLocal));
	const FVector VisAhead = VisibleFromTrue(Root.TransformPosition(FlashLocal + FVector(10.0, 0.0, 0.0)));
	const FVector Fwd = (VisAhead - Vis).GetSafeNormal();
	const FVector Right = Root.TransformVectorNoScale(FVector::RightVector);
	const float Sc = bFirstPerson ? FpScale : 1.0f;
	Fx->Muzzle(*Gun, Vis, Fwd, Right, Sc, Root.TransformPosition(FlashLocal), true);
}

void UBRViewmodelComponent::Fire(float Strength)
{
	if (!Gun)
	{
		return;
	}
	const FBRKick& K = Gun->Kick;
	const float S = FMath::Clamp(Strength, 0.0f, 3.0f);
	const bool bRested = Rest > 0.5f;
	const float RiseM = (bRested ? 0.4f : 1.0f) * FMath::FRandRange(0.85f, 1.15f);
	float Back = K.Back * (bRested ? 0.8f : 1.0f);
	Back = FMath::Lerp(Back, FMath::Min(Back, 0.022f), AdsE);
	// A fast rearward impulse leads the rotation, then the spring catches
	// the muzzle. Keep the impulse along the stock while aimed.
	const float A = 1.13f * S;
	RcPV.Z += Back * 15.0f * S;
	RcRV.X += K.Rise * RiseM * 4.5f * S;
	// layered kick: rearward shove + muzzle rise (viewmodel springs), random roll / yaw, camera punch below
	KtP += FVector(FMath::FRandRange(-0.25f, 0.25f) * K.Up, K.Up * RiseM, Back) * A;
	KtR += FVector(K.Rise * RiseM, FMath::FRandRange(-1.0f, 1.0f) * K.Side, FMath::FRandRange(-0.3f, 1.0f) * K.Roll) * A;
	const float Ck = (bRested ? 0.5f : 1.0f) * (1.0f - 0.5f * AdsE);
	CRollV += K.CamRoll * GDeg * (FMath::FRand() < 0.65f ? 1.0f : -1.0f) * 22.0f * Ck * S;
	const bool bScoped = !Gun->ScopeDir.IsEmpty();
	FovP = FMath::Min(1.8f, FovP + 0.78f * K.FovPunch * S * (1.0f - AdsE * (bScoped ? 1.0f : 0.6f)));
	Shake = FMath::Max(Shake, (K.Shake + 0.25f) * S * (bRested ? 0.6f : 1.0f));
	// camera kick spring (deg/s impulses): pitch up, yaw wander, roll; a scoped / rested gun kicks the eye less
	const float Cam = (0.6f + K.Rise * 0.12f) * (bRested ? 0.5f : 1.0f) * (1.0f - 0.35f * AdsE);
	CamKickV += FVector(64.0f * Cam, FMath::FRandRange(-12.0f, 12.0f) * Cam, FMath::FRandRange(-16.0f, 16.0f) * Cam) * S;
	FireAge = 0.0f;
	// action
	if (Gun->bBoltAction)
	{
		BoltT = 0.0f;
		ActionEvents = 0;
	}
	else if (Gun->SlideTravelMm > 0.0f)
	{
		SlideT = 0.0f;
		EjectCase(false);
	}
	MuzzleFx();
}

float UBRViewmodelComponent::GetReloadLength() const
{
	if (!Gun) return 1.0f;
	if (bReloadEmpty) return Gun->ReloadS;
	// End after the magazine seats and the support hand has returned.
	return Gun->Id == "p17" ? 1.84f : Gun->Id == "m82" ? 2.22f : 2.0f;
}

void UBRViewmodelComponent::StartReload(float Rate, bool bEmpty)
{
	if (!Gun || IsReloading() || bReloadQueued) return;
	bReloadEmpty = bEmpty;
	// Keep data-driven durations. The tactical timeline omits chambering.
	ReloadRate = FMath::Clamp(Rate * GetReloadLength() / FMath::Max(0.1f, Gun->ReloadS), 0.5f, 2.5f);
	bReloadQueued = BoltT >= 0.0f || SlideT >= 0.0f;
	if (!bReloadQueued)
	{
		ReloadT = 0.0f;
		ActionEvents = 0;
	}
	UE_LOG(LogBRViewmodel, Log, TEXT("BRHANDLING %s reload %s queued=%d duration=%.2f"),
	       *Gun->Id.ToString(), bEmpty ? TEXT("empty") : TEXT("tactical"), bReloadQueued, GetReloadLength() / ReloadRate);
	bReloadDone = false;
}

bool UBRViewmodelComponent::ConsumeReloadDone()
{
	const bool b = bReloadDone;
	bReloadDone = false;
	return b;
}

void UBRViewmodelComponent::DebugReloadAt(float Tr)
{
	ActW = 1.0f;   // round 4: stills show the action push-out
	if (!Gun)
	{
		return;
	}
	const bool bQ = bQuiet;
	bQuiet = true;
	bReloadEmpty = true;
	ActionEvents = 0;
	MagState = EMag::Seated;
	for (float X = 0.0f; X <= Tr; X += 1.0f / 60.0f)
	{
		EvalReload(X, 1.0f / 60.0f, false);
	}
	ReloadT = Tr;
	EvalReload(Tr, 0.0f, false);
	ApplyParts();
	bQuiet = bQ;
}

void UBRViewmodelComponent::DebugCycleAt(float Tb)
{
	ActW = 1.0f;   // round 4: stills show the action push-out
	if (!Gun)
	{
		return;
	}
	ActionEvents = 0;
	if (Gun->bBoltAction)
	{
		BoltT = Tb;
		EvalBolt(Tb, false);
	}
	else
	{
		const float C = FMath::Max(0.02f, Gun->SlideCycleS);
		SlideBack = Tb < 0.4f * C ? Tb / (0.4f * C) : FMath::Max(0.0f, 1.0f - (Tb - 0.4f * C) / (0.6f * C));
	}
	ApplyParts();
}

// ─── action timelines ───────────────────────────────────────────────────────────────────────────────────────────────
void UBRViewmodelComponent::EvalBolt(float Tb, bool bEv)
{
	// m700 manual cycle with the RIGHT hand: off the grip to the knob, lift, pull (eject), push (chamber), turn down, back
	// to the grip. Timing (s): 0.05-0.2 reach, 0.2-0.3 lift, 0.3-0.45 back, 0.5-0.64 forward, 0.64-0.74 down, 0.76-0.95 grip.
	RightPath.Reset();
	const float S = Gun->BoltCycleS / 0.95f;
	auto Tm = [S](float X) { return X * S; };
	RightPath.Add({ABoltKnob, "bolt_grip", Ramp(Tb, Tm(0.03f), Tm(0.19f))});
	RightPath.Add({AGripR, NAME_None, Ramp(Tb, Tm(0.76f), Tm(0.95f))});
	BoltLift = Ramp(Tb, Tm(0.2f), Tm(0.3f)) * (1.0f - (bHoldOpen ? 0.f : Ramp(Tb, Tm(0.64f), Tm(0.74f))));
	SlideBack = Ramp(Tb, Tm(0.3f), Tm(0.45f)) * (1.0f - (bHoldOpen ? 0.f : Ramp(Tb, Tm(0.5f), Tm(0.64f))));
	Event(0, Tm(0.2f), Tb, [this]() { Foley(TEXT("bolt_lift")); Jolt(FVector(0.0f, 0.004f, 0.0f), FVector(-3.0f, 1.0f, 6.0f)); }, bEv);
	Event(1, Tm(0.3f), Tb, [this]() { Foley(TEXT("bolt_back")); Jolt(FVector(0.0f, 0.0f, 0.08f), FVector(-8.0f, 2.0f, 7.0f)); }, bEv);
	Event(2, Tm(0.43f), Tb, [this]() { EjectCase(false); }, bEv);
	Event(3, Tm(0.5f), Tb, [this]() { Foley(TEXT("bolt_forward")); }, bEv && !bHoldOpen);
	Event(4, Tm(0.64f), Tb, [this]() { Foley(TEXT("bolt_down")); Jolt(FVector(0.0f, -0.03f, -0.06f), FVector(-7.0f, 0.0f, -6.0f)); }, bEv && !bHoldOpen);
	ReloadPos = FVector(0.0f, -0.006f, 0.008f) * FMath::Sin(PI * FMath::Clamp(Tb / Gun->BoltCycleS, 0.0f, 1.0f)) * (1.0f - 0.7f * AdsE);
	ReloadRot = FVector(0.0f, 0.0f, 7.0f) * FMath::Sin(PI * FMath::Clamp(Tb / Gun->BoltCycleS, 0.0f, 1.0f)) * (1.0f - 0.5f * AdsE);
}

void UBRViewmodelComponent::EvalReload(float Tr, float Dt, bool bEv)
{
	LeftPath.Reset();
	RightPath.Reset();
	FVector P = FVector::ZeroVector, Rr = FVector::ZeroVector;
	auto Pose = [&](const FVector& Pos, const FVector& Rot, float W) { P = FMath::Lerp(P, Pos, W); Rr = FMath::Lerp(Rr, Rot, W); };
	auto L = [&](int32 A, FName Pz, float W) { LeftPath.Add({A, Pz, W}); };
	auto Rh = [&](int32 A, FName Pz, float W) { RightPath.Add({A, Pz, W}); };
	// shared magazine change, parameterised by gun timing (s): reach, release, out, drop, pouch, back, in, seated, tap
	struct FMagTimes { float Reach0, Reach1, Out0, Out1, Pouch0, Pouch1, Back0, Back1, In1, Tap; };
	auto MagChange = [&](const FMagTimes& M, bool bTap)
	{
		L(AMagL, "mag_strip", Ramp(Tr, M.Reach0, M.Reach1));
		L(APouch, "mag_hold", Ramp(Tr, M.Pouch0, M.Pouch1));
		L(AMagL, "mag_hold", Ramp(Tr, M.Back0, M.Back1));
		if (bTap)
		{
			L(AMagTap, "flat_palm", Ramp(Tr, M.In1 + 0.02f, M.Tap) * (1.0f - Ramp(Tr, M.Tap + 0.02f, M.Tap + 0.1f)));
		}
		// withdraw, fall away, the new one rides the hand back from the belt and is pushed home
		if (Tr < M.Out1 + 0.02f)
		{
			MagOut = Ramp(Tr, M.Out0, M.Out1);
		}
		else if (Tr < M.Back1)
		{
			MagOut = 1.0f;
		}
		else
		{
			MagOut = 1.0f - Ramp(Tr, M.Back1, M.In1) * 1.0f;
		}
		Event(0, M.Out0 - 0.06f, Tr, [this]() { Foley(TEXT("mag_release")); }, bEv);
		Event(1, M.Out0, Tr, [this]() { Foley(TEXT("mag_out")); Jolt(FVector(0.0f, 0.03f, 0.0f), FVector(-4.0f, 0.0f, 3.0f)); }, bEv);
		Event(2, M.Out1 + 0.02f, Tr, [this]()
		{
			MagState = EMag::Falling;
			// Sample the fully withdrawn position even if a slow frame skips it.
			MagFallPos = BRWeapon::GunAxis(Gun->MagInsDir).GetSafeNormal() * Gun->MagInsLenMm * 0.1f;
			MagFallVel = FVector(-30.0f, -60.0f, -120.0f);
			MagFallRot = FRotator::ZeroRotator;
		}, true);
		Event(3, M.Pouch1 - 0.02f, Tr, [this]() { MagState = EMag::InHand; }, true);
		Event(4, M.Back1, Tr, [this, bEv]() { MagState = EMag::Seated; if (bEv) Foley(TEXT("mag_in_start")); }, true);
		Event(5, M.In1, Tr, [this]() { Foley(TEXT("mag_in_seat")); Jolt(FVector(0.0f, 0.09f, 0.0f), FVector(10.0f, 0.0f, 2.0f)); }, bEv);
		if (bTap)
		{
			Event(6, M.Tap, Tr, [this]() { Foley(TEXT("mag_tap"), 0.8f); Jolt(FVector(0.0f, 0.05f, 0.0f), FVector(6.0f, 0.0f, 0.0f)); }, bEv);
		}
		Event(7, M.Out1 + 0.45f, Tr, [this]() { Foley(TEXT("mag_drop"), 0.35f); }, bEv);
	};
	const FName Id = Gun->Id;
	if (Id == "p17")
	{
		// pistol: brought to the centre line, butt toward the left hand, top rolled right; then square for the rack
		Pose(FVector(-0.18f, 0.04f, 0.05f), FVector(10.0f, 14.0f, -26.0f), Ramp(Tr, 0.0f, 0.28f));
		Pose(FVector(-0.16f, 0.04f, 0.05f), FVector(6.0f, 18.0f, 8.0f), Ramp(Tr, 1.4f, 1.6f));
		Pose(FVector::ZeroVector, FVector::ZeroVector, Ramp(Tr, 1.85f, 2.15f));
		MagChange({0.06f, 0.28f, 0.3f, 0.52f, 0.5f, 0.8f, 0.82f, 1.1f, 1.28f, 0.0f}, false);
		L(ASupport, NAME_None, Ramp(Tr, 1.36f, 1.73f));
		SlideBack = bReloadEmpty ? 1.f - Slam(Tr, 1.66f, 1.73f) : 0.f;
		Event(11, 1.66f, Tr, [this]() { Foley(TEXT("slide_release")); Jolt(FVector(0.0f, 0.0f, -0.05f), FVector(-6.0f, 0.0f, 0.0f)); }, bEv && bReloadEmpty);
	}
	else if (Id == "ar15")
	{
		// rifle: canted right with the muzzle low-left so the mag well faces the left hand; then square-ish for the handle
		Pose(FVector(-0.05f, 0.04f, 0.05f), FVector(-6.0f, 12.0f, -28.0f), Ramp(Tr, 0.0f, 0.3f));
		Pose(FVector(-0.03f, 0.03f, 0.04f), FVector(4.0f, 8.0f, -8.0f), Ramp(Tr, 1.45f, 1.7f));
		Pose(FVector::ZeroVector, FVector::ZeroVector, Ramp(Tr, 2.2f, 2.6f));
		MagChange({0.04f, 0.27f, 0.3f, 0.55f, 0.52f, 0.86f, 0.88f, 1.18f, 1.36f, 1.44f}, true);
		L(ASupport, NAME_None, Ramp(Tr, 1.56f, bReloadEmpty ? 2.17f : 1.95f));
		SlideBack = bReloadEmpty ? 1.f - Slam(Tr, 1.62f, 1.70f) : 0.f;
		Event(11, 1.62f, Tr, [this]() { Foley(TEXT("bolt_release")); Jolt(FVector(0.0f, 0.0f, -0.05f), FVector(-7.0f, 1.0f, 0.0f)); }, bEv && bReloadEmpty);
	}
	else if (Id == "m700")
	{
		Pose(FVector(-0.05f, 0.05f, 0.05f), FVector(-5.0f, 10.0f, -24.0f), Ramp(Tr, 0.0f, 0.3f));
		Pose(FVector(-0.02f, 0.03f, 0.03f), FVector(3.0f, -4.0f, 12.0f), Ramp(Tr, 1.42f, 1.62f));   // bolt side up
		Pose(FVector::ZeroVector, FVector::ZeroVector, Ramp(Tr, 2.95f, 3.3f));
		MagChange({0.05f, 0.3f, 0.32f, 0.52f, 0.5f, 0.85f, 0.88f, 1.14f, 1.3f, 1.38f}, true);
		L(ASupport, NAME_None, Ramp(Tr, 1.45f, 1.8f));
		if (bReloadEmpty)
		{
			// The last cycle already ejected the spent case. Close the open bolt once.
			Rh(ABoltKnob, "bolt_grip", Ramp(Tr, 1.53f, 1.93f));
			Rh(AGripR, NAME_None, Ramp(Tr, 2.62f, 2.98f));
			BoltLift = 1.0f - Ramp(Tr, 2.38f, 2.57f);
			SlideBack = 1.0f - Ramp(Tr, 2.04f, 2.36f);
			Event(12, 2.04f, Tr, [this]() { Foley(TEXT("bolt_forward")); }, bEv);
			Event(13, 2.38f, Tr, [this]() { Foley(TEXT("bolt_down")); Jolt(FVector(0,-0.03,-0.05), FVector(-6,0,-5)); }, bEv);
		}
	}
	else   // m82
	{
		Pose(FVector(-0.04f, 0.05f, 0.05f), FVector(-4.0f, 8.0f, -20.0f), Ramp(Tr, 0.0f, 0.35f));
		Pose(FVector(-0.02f, 0.03f, 0.03f), FVector(3.0f, -6.0f, 10.0f), Ramp(Tr, 1.65f, 1.95f));
		Pose(FVector::ZeroVector, FVector::ZeroVector, Ramp(Tr, 3.0f, 3.4f));
		MagChange({0.08f, 0.35f, 0.4f, 0.64f, 0.62f, 0.98f, 1.0f, 1.3f, 1.5f, 1.58f}, true);
		L(ASupport, NAME_None, Ramp(Tr, 1.62f, 2.0f));
		SlideBack = bReloadEmpty ? 1.f - Slam(Tr, 2.05f, 2.14f) : 0.f;
		Event(11, 2.05f, Tr, [this]() { Foley(TEXT("bolt_release")); Jolt(FVector(0,0,-0.07), FVector(-9,1,2)); }, bEv && bReloadEmpty);
	}
	if (!bReloadEmpty)
	{
		const float End = GetReloadLength();
		Pose(FVector::ZeroVector, FVector::ZeroVector, Ramp(Tr, End - 0.46f, End));
	}
	ReloadPos = P;
	ReloadRot = Rr;
	// falling mag: gravity in gun-root space (good enough for 0.4 s off the bottom of the screen)
	if (MagState == EMag::Falling && Dt > 0.0f)
	{
		MagFallVel += FVector(0.0f, 0.0f, -980.0f) * Dt;
		MagFallPos += MagFallVel * Dt;
		MagFallRot += FRotator(-90.0f, 0.0f, 40.0f) * Dt;
		if (MagFallPos.Z < -90.0f)
		{
			MagState = EMag::Hidden;
		}
	}
	else if (MagState == EMag::Falling && Dt <= 0.0f)
	{
		MagState = EMag::Hidden;   // debug stills: skip the fall
	}
}

FTransform UBRViewmodelComponent::PalmInRoot(int32 Anchor) const
{
	if (!Gun || !GunRoot)
	{
		return FTransform::Identity;
	}
	switch (Anchor)
	{
	case AGripR:
		return BRWeapon::AnchorFrame(Gun->GripR) * FTransform(HomeCorr[0]);
	case ASupport:
	{
		const FTransform Hip = HipSupportFrame();
		if (Gun->SupportAds.PosMm.IsNearlyZero())
		{
			return Hip;
		}
		return BlendPalm(Hip, BRWeapon::AnchorFrame(Gun->SupportAds) * FTransform(HomeCorr[2]), AdsE);
	}
	case AMagL:
	case AMagTap:
	{
		// the mag on its well axis at the current withdrawal (never the in-hand placement: that is derived from this)
		const FVector Ins = BRWeapon::GunAxis(Gun->MagInsDir).GetSafeNormal() * Gun->MagInsLenMm * 0.1f;
		FTransform A = BRWeapon::AnchorFrame(Gun->MagL) * FTransform(Ins * FMath::Clamp(MagOut, 0.0f, 1.0f));
		if (Anchor == AMagTap)
		{
			// flat palm 3.5 cm below the floorplate, fingers along the gun
			A = FTransform(FRotationMatrix::MakeFromXZ(FVector::ForwardVector, -BRWeapon::GunAxis(Gun->MagInsDir)).ToQuat(),
			               A.GetLocation() + BRWeapon::GunAxis(Gun->MagInsDir).GetSafeNormal() * 3.5f);
		}
		return A;
	}
	case AChargeL:
	{
		const FTransform A = BRWeapon::AnchorFrame(Gun->ChargeL);
		return Gun->Charge.Meshes.Num() > 0 ? A * ChargeRoot->GetRelativeTransform() : A * SlideRoot->GetRelativeTransform();
	}
	case ABoltKnob:
		return BRWeapon::AnchorFrame(Gun->BoltKnob) * BoltRotRoot->GetRelativeTransform() * SlideRoot->GetRelativeTransform();
	case APouch:
	{
		// belt / chest pouch: below the view on the left, fingers forward-up (expressed in camera space -> gun root)
		const FTransform Cam(FRotationMatrix::MakeFromXZ(FVector(0.7f, 0.1f, 0.7f), FVector(-0.2f, -0.9f, 0.3f)).ToQuat(), FVector(14.0f, -14.0f, -52.0f));
		return Cam.GetRelativeTransform(GetGunRootInCamera());
	}
	default:
		return FTransform::Identity;
	}
}

FTransform UBRViewmodelComponent::HipSupportFrame() const
{
	FTransform Hip = BRWeapon::AnchorFrame(Gun->SupportL);
	// round 4: CoD-style hip support (hand wrapped round the side of the fore-end, back of the hand toward the eye)
	const FBRFraming Fr = BRWeapon::GetFraming(*Gun);
	if (Fr.SupportRollDeg != 0.0f || Fr.SupportFwdCm != 0.0f || Fr.SupportUpCm != 0.0f)
	{
		Hip = Hip * FTransform(FQuat(FVector::ForwardVector, FMath::DegreesToRadians(Fr.SupportRollDeg)), FVector(Fr.SupportFwdCm, 0.0, Fr.SupportUpCm));
	}
	return Hip * FTransform(HomeCorr[1]);
}

void UBRViewmodelComponent::SetHomeCorrection(int32 Which, const FVector& OffsetCam)
{
	if (Which >= 0 && Which < 3)
	{
		HomeCorr[Which] = GetGunRootInCamera().InverseTransformVectorNoScale(OffsetCam);
	}
}

FTransform UBRViewmodelComponent::RootToCam(const FTransform& InRoot) const
{
	return InRoot * GetGunRootInCamera();
}

void UBRViewmodelComponent::GetHandTargets(FBRHandTarget& OutRight, FBRHandTarget& OutLeft) const
{
	OutRight = FBRHandTarget();
	OutLeft = FBRHandTarget();
	if (!Gun || !GunRoot)
	{
		return;
	}
	// home holds: right on the grip (index along the frame at the hip, on the trigger at ADS / when firing)
	const bool bOnTrigger = !IsReloading() && (AdsE > 0.5f || FireAge < 0.42f || bTriggerHeld);
	FTransform Rp = PalmInRoot(AGripR);
	FName RPose = bOnTrigger && BoltT < 0.0f ? Gun->TriggerPose : Gun->GripPose;
	for (const FHandStep& K : RightPath)
	{
		if (K.W <= 0.0f)
		{
			continue;
		}
		Rp = BlendPalm(Rp, PalmInRoot(K.Anchor), K.W);
		if (K.W > 0.5f)
		{
			RPose = K.Pose.IsNone() ? Gun->GripPose : K.Pose;
		}
	}
	FTransform Lp = PalmInRoot(ASupport);
	FName LPose = AdsE > 0.5f ? Gun->SupportPoseAds : Gun->SupportPose;
	for (const FHandStep& K : LeftPath)
	{
		if (K.W <= 0.0f)
		{
			continue;
		}
		const FTransform Next = PalmInRoot(K.Anchor);
		// trips to / from the pouch arc down and out so the hand does not cut through the gun
		FTransform B = BlendPalm(Lp, Next, K.W);
		if (K.W < 1.0f)
		{
			const float Arc = FMath::Sin(PI * K.W);
			B.AddToTranslation(FVector(-2.0f, -3.0f, -4.0f) * Arc);
		}
		Lp = B;
		if (K.W > 0.5f)
		{
			LPose = K.Pose.IsNone() ? (AdsE > 0.5f ? Gun->SupportPoseAds : Gun->SupportPose) : K.Pose;
		}
	}
	OutRight.bValid = true;
	OutRight.PalmCam = RootToCam(Rp);
	OutRight.Pose = RPose;
	OutRight.Trigger = RPose == Gun->TriggerPose ? FMath::Clamp(1.0f - FireAge / 0.12f, 0.0f, 1.0f) : 0.0f;
	OutLeft.bValid = true;
	OutLeft.PalmCam = RootToCam(Lp);
	OutLeft.Pose = LPose;
}

bool UBRViewmodelComponent::GetHomePalmCam(int32 Which, FTransform& Out) const
{
	if (!Gun || !GunRoot)
	{
		return false;
	}
	if (Which == 0)
	{
		Out = RootToCam(BRWeapon::AnchorFrame(Gun->GripR) * FTransform(HomeCorr[0]));
		return true;
	}
	if (Which == 1)
	{
		// W2 BODY: the hip support hold as drawn (framing roll / shift included); legacy A/B = the bare anchor
		Out = RootToCam(BRWeapon::LegacyGrip() ? BRWeapon::AnchorFrame(Gun->SupportL) : HipSupportFrame());
		return true;
	}
	if (Gun->SupportAds.PosMm.IsNearlyZero())
	{
		return false;
	}
	Out = RootToCam(BRWeapon::AnchorFrame(Gun->SupportAds) * FTransform(HomeCorr[2]));
	return true;
}

void UBRViewmodelComponent::GetPartComponents(TArray<UPrimitiveComponent*>& Out) const
{
	for (UStaticMeshComponent* P : Parts)
	{
		if (P && P->IsVisible())
		{
			Out.Add(P);
		}
	}
}

void UBRViewmodelComponent::ApplyParts()
{
	if (!Gun || !SlideRoot || !BoltRotRoot)
	{
		return;
	}
	SlideRoot->SetRelativeLocation(FVector(-Gun->SlideTravelMm * 0.1f * FMath::Clamp(SlideBack, 0.0f, 1.0f), 0.0, 0.0));
	BoltRotRoot->SetRelativeRotation(FRotator(0.0, 0.0, -90.0 * FMath::Clamp(BoltLift, 0.0f, 1.0f)));
	if (ChargeRoot)
	{
		ChargeRoot->SetRelativeLocation(FVector(-Gun->ChargeTravelMm * 0.1f * FMath::Clamp(ChargeBack, 0.0f, 1.0f), 0.0, 0.0));
	}
	if (MagRoot)
	{
		const FVector Ins = BRWeapon::GunAxis(Gun->MagInsDir).GetSafeNormal() * Gun->MagInsLenMm * 0.1f;
		bool bHide = false;
		switch (MagState)
		{
		case EMag::Seated:
			MagRoot->SetRelativeTransform(FTransform(Ins * FMath::Clamp(MagOut, 0.0f, 1.0f)));
			break;
		case EMag::InHand:
		{
			// the mag rides the left palm: Mag = MagL^-1 * Palm (gun-root space). GetGunRootInCamera() = GunRoot rel * this rel.
			FBRHandTarget Rt, Lt;
			GetHandTargets(Rt, Lt);
			const FTransform PalmRoot = Lt.PalmCam.GetRelativeTransform(GetGunRootInCamera());
			MagRoot->SetRelativeTransform(BRWeapon::AnchorFrame(Gun->MagL).Inverse() * PalmRoot);
			break;
		}
		case EMag::Falling:
			MagRoot->SetRelativeTransform(FTransform(MagFallRot, MagFallPos));
			break;
		case EMag::Hidden:
			bHide = true;
			break;
		}
		for (UStaticMeshComponent* P : MagParts)
		{
			if (P)
			{
				const bool bH = bHide || bHiddenGun;
				if (P->IsVisible() == bH)
				{
					P->SetVisibility(!bH);
					P->SetHiddenInGame(bH);
				}
			}
		}
		for (UStaticMeshComponent* Tw : MagTwins)
		{
			const bool bH = bHide || bHidden3P;
			if (Tw && Tw->IsVisible() == bH)
			{
				Tw->SetVisibility(!bH);
				Tw->SetHiddenInGame(bH);
			}
		}
	}
}

void UBRViewmodelComponent::UpdateActions(float Dt)
{
	if (!Gun || !SlideRoot || !BoltRotRoot)
	{
		return;
	}
	FireAge += Dt;
	if (ReloadT < 0.0f && BoltT < 0.0f)
	{
		SlideBack = bHoldOpen ? 1.f : 0.f;
		BoltLift = bHoldOpen && Gun->bBoltAction ? 1.f : 0.f;
		ChargeBack = MagOut = 0.f;
		LeftPath.Reset();
		RightPath.Reset();
		ReloadPos = ReloadRot = FVector::ZeroVector;
	}
	if (SlideT >= 0.0f)
	{
		SlideT += Dt;
		const float C = FMath::Max(0.02f, Gun->SlideCycleS);
		SlideBack = Ramp(SlideT, 0.f, 0.38f * C) * (bHoldOpen ? 1.f : 1.f - Ramp(SlideT, 0.42f * C, C));
		if (SlideT >= C)
		{
			SlideT = -1.0f;
			SlideBack = bHoldOpen ? 1.f : 0.f;
			if (!bHoldOpen)
			{
				Foley(Gun->Id == "p17" ? TEXT("slide_forward") : TEXT("bolt_release"), 0.23f);
				Jolt(FVector(0,0,-0.037), FVector(-3,0,0));
			}
		}
	}
	if (BoltT >= 0.0f)
	{
		BoltT += Dt;
		EvalBolt(BoltT, true);
		if (BoltT >= Gun->BoltCycleS)
		{
			BoltT = -1.0f;
			BoltLift = SlideBack = bHoldOpen ? 1.f : 0.f;
			RightPath.Reset();
			ReloadPos = ReloadRot = FVector::ZeroVector;
		}
	}
	if (bReloadQueued && BoltT < 0.f && SlideT < 0.f)
	{
		bReloadQueued = false;
		ReloadT = 0.f;
		ActionEvents = 0;
	}
	else if (ReloadT >= 0.0f)
	{
		ReloadT += Dt * ReloadRate;
		EvalReload(ReloadT, Dt * ReloadRate, true);
		if (ReloadT >= GetReloadLength())
		{
			ReloadT = -1.0f;
			bReloadDone = true;
			bHoldOpen = false;
			MagState = EMag::Seated;
			MagOut = 0.0f;
		}
	}
}

void UBRViewmodelComponent::UpdateMotion(const FInputs& In)
{
	const float Dt = In.Dt;
	const float LagM = Gun->Lag;
	Lw = FMath::Lerp(Lw, In.LookDelta / Dt, Expo(Dt, 40.0f));
	const FVector Wn = FVector(2 * PI * 2.1f, 2 * PI * 2.5f, 2 * PI * 1.6f) / FMath::Sqrt(LagM);
	const FVector Zeta(0.62f, 0.68f, 0.5f);
	const FVector G = FVector(0.16f, 0.13f, 0.11f) * LagM;
	// Godot drive = (lw.x, -lw.y, lw.x) with lw.x = mouse right, lw.y = mouse up
	const FVector Drive(Lw.X, -Lw.Y, Lw.X);
	const FVector Vel(In.MoveLocal.X, In.VelZ, -In.MoveLocal.Y);
	const FVector AccNow = (Vel - VelPrev) / Dt;
	VelPrev = Vel;
	Acc = FMath::Lerp(Acc, FVector(AccNow.X, 0.0f, AccNow.Z), Expo(Dt, 20.0f));
	const float Mw = 2 * PI * 1.5f / FMath::Sqrt(LagM);
	Strafe = FMath::Lerp(Strafe, FMath::Clamp(In.MoveLocal.X / 1.5f, -1.5f, 1.5f), Expo(Dt, 5.0f));
	Air = FMath::Lerp(Air, !In.bOnFloor ? FMath::Clamp(-In.VelZ * 0.006f, -0.03f, 0.03f) : 0.0f, Expo(Dt, 8.0f));
	if (In.bOnFloor && !bWasFloor)
	{
		const float Imp = FMath::Clamp(-VyPrev, 0.0f, 7.0f);
		LandV += FVector2D(-0.05f, -3.5f) * Imp * LagM;
	}
	bWasFloor = In.bOnFloor;
	VyPrev = In.VelZ;
	const FBRKick& K = Gun->Kick;
	const float Kw = 2 * PI * K.Snap;
	const float KDec = FMath::Exp(-Dt / FMath::Max(0.02f, K.Settle));
	const int32 N = FMath::Max(1, FMath::CeilToInt(Dt * 240.0f));
	const float H = Dt / N;
	const float Kd = FMath::Pow(KDec, 1.0f / N);
	for (int32 I = 0; I < N; ++I)
	{
		LagV += (-Wn * Wn * Lag - 2.0f * Zeta * Wn * (LagV - G * Drive)) * H;
		Lag += LagV * H;
		MvV += (-Mw * Mw * MvP - 2.0f * 0.7f * Mw * MvV - Acc * 0.22f) * H;
		MvP += MvV * H;
		LandV += (-140.0f * Land - 2.0f * 0.55f * 11.8f * LandV) * H;
		Land += LandV * H;
		KtP *= Kd;
		KtR *= Kd;
		RcPV += (Kw * Kw * (KtP - RcP) - 2.0f * 0.78f * Kw * RcPV) * H;
		RcP += RcPV * H;
		RcRV += (Kw * Kw * (KtR - RcR) - 2.0f * 0.62f * Kw * RcRV) * H;
		RcR += RcRV * H;
		CRollV += (-260.0f * CRoll - 2.0f * 0.45f * 16.1f * CRollV) * H;
		CRoll += CRollV * H;
		// camera kick: stiff, slightly under-damped (a quick pop and a short settle)
		CamKickV += (-420.0f * CamKick - 2.0f * 0.73f * 20.5f * CamKickV) * H;
		CamKick += CamKickV * H;
		StPV += (-90.0f * StP - 11.0f * StPV) * H;
		StP += StPV * H;
		StRV += (-90.0f * StR - 11.0f * StRV) * H;
		StR += StRV * H;
	}
	MvP = MvP.BoundToBox(FVector(-0.025f, -0.02f, -0.03f), FVector(0.025f, 0.02f, 0.03f));
	FovP *= FMath::Exp(-Dt / 0.12f);
	Shake *= FMath::Exp(-Dt / 0.095f);
}

void UBRViewmodelComponent::ProceduralOffsets(const FInputs& In, FVector& Pos, FVector& Rot, const FBRBodyStance* Body3P) const
{
	const float AdsK = 1.0f - 0.85f * AdsE;
	const float RestK = 1.0f - 0.7f * Rest;
	// breathing + micro sway (the aim sway itself is on the camera)
	const float BAmp = (In.bHoldBreath ? 0.15f : 1.0f) * AdsK * RestK;
	const float Bs = FMath::Sin(T * 2 * PI / 4.2f);
	Pos.Y += 0.0022f * Bs * BAmp;
	Pos.Z += 0.0010f * Bs * BAmp;
	Rot.X += 0.35f * Bs * BAmp;
	Rot.Y += (0.18f * FMath::Sin(T * 0.71f + 0.3f) + 0.08f * FMath::Sin(T * 1.63f)) * AdsK * RestK;
	Rot.Z += 0.25f * FMath::Sin(T * 0.53f + 1.1f) * AdsK * RestK;
	// walk bob: figure-8, footfall dip at each heel strike
	float A = BobA * Gun->Bob * (1.0f - 0.75f * AdsE) * (1.0f - Rest);
	if (A > 0.0005f)
	{
		const float S = FMath::Sin(Phase);
		const float As = FMath::Abs(S);
		const float Sk = 1.0f + Sprint * 1.2f;
		const float Dip = FMath::Pow(1.0f - As, 4.0f);
		Pos.X += 0.006f * S * A * Sk;
		Pos.Y += (0.0035f * As - 0.0075f * Dip) * A * Sk;
		Rot.Z += 1.3f * S * A * Sk;
		Rot.Y += 0.7f * S * A;
		Rot.X += (-0.8f * Dip + 0.3f * As) * A * Sk;
	}
	if (Sprint > 0.001f)
	{
		const float E = SmoothStep01(Sprint);
		const FBRFraming Fs = BRWeapon::GetFraming(*Gun);   // round 4: framing-table sprint pose (stays in view)
		Pos += (Body3P ? Body3P->SprintPos : Fs.SprintPos) * E;   // W2 BODY: the body carries the gun its own way
		Rot += (Body3P ? Body3P->SprintRot : Fs.SprintRot) * E;
		// sprint gait: the gun swings across the chest with the arms (bigger, slower roll + heave than the walk bob)
		const float S2 = FMath::Sin(Phase);
		Rot += FVector(2.5f * FMath::Abs(S2) - 1.2f, 3.5f * S2, 4.0f * S2) * E;
		Pos += FVector(0.012f * S2, 0.01f * FMath::Abs(S2), 0.0f) * E;
	}
	const float Ck = Crouch * (1.0f - AdsE);
	Pos += FVector(-0.005f, 0.008f, 0.01f) * Ck;
	Rot += FVector(0.0f, 0.0f, -2.0f) * Ck;
	// look inertia
	const float Ik = (1.0f - 0.88f * AdsE) * (1.0f - 0.7f * Rest);
	const FVector Lg(Soft(Lag.X, 6.0f * GDeg), Soft(Lag.Y, 4.5f * GDeg), Soft(Lag.Z, 5.0f * GDeg));
	Rot.Y += Lg.X / GDeg * Ik;
	Rot.X += Lg.Y / GDeg * Ik;
	Rot.Z += Lg.Z / GDeg * Ik;
	Pos.X += -Lg.X * 0.08f * Ik;
	Pos.Y += Lg.Y * 0.05f * Ik;
	// move inertia, strafe tilt, air / landing
	const float Mk = (1.0f - 0.8f * AdsE) * (1.0f - Rest);
	Pos += MvP * Mk;
	Rot.Z += -Strafe * 3.2f * Mk;
	Rot.Y += -Strafe * 0.8f * Mk;
	Pos.X += -Strafe * 0.004f * Mk;
	Pos.Y += (Air + Land.X) * (1.0f - 0.6f * AdsE);
	Rot.X += Land.Y * (1.0f - 0.6f * AdsE);
}

void UBRViewmodelComponent::UpdatePose(const FInputs& In)
{
	if (!Gun || !GunRoot || In.Dt <= 0.0f)
	{
		return;
	}
	const float Dt = FMath::Min(In.Dt, 0.1f);
	FInputs I2 = In;
	I2.Dt = Dt;
	T += Dt;
	bHoldOpen = In.bEmpty;
	if (In.bHandsBusy && (IsReloading() || bReloadQueued))
	{
		// Putting the gun away must not finish a hidden magazine change.
		ReloadT = -1.f;
		bReloadQueued = bReloadDone = false;
		MagState = EMag::Seated;
		ActionEvents = 0;
	}
	if (bTriggerHeld && !In.bTriggerHeld && FireAge < 0.65f && !In.bHandsBusy && !IsReloading() &&
	    (Gun->Id == "p17" || Gun->Id == "ar15"))
	{
		Foley(TEXT("trigger_reset"), 0.24f);
	}
	bTriggerHeld = In.bTriggerHeld && !In.bHandsBusy;
	OwnerVel = In.OwnerVelocityCmS;
	const float Speed = In.MoveLocal.Size();
	// ADS (no ADS while reloading or sprinting)
	float Want = In.bWantAds ? 1.0f : 0.0f;
	if (Sprint > 0.3f || ReloadT >= 0.0f)
	{
		Want = 0.0f;
	}
	Ads = FMath::FInterpConstantTo(Ads, Want, Dt, 1.0f / FMath::Max(0.05f, Gun->AdsTimeS));
	AdsE = BRWeapon::Smootherstep(Ads);
	const float SpT = (In.bSprint && Speed > 2.0f && ReloadT < 0.0f) ? 1.0f : 0.0f;
	Sprint = FMath::Lerp(Sprint, SpT, Expo(Dt, SpT > Sprint ? 7.0f : 5.0f));
	Crouch = FMath::Lerp(Crouch, In.bCrouch ? 1.0f : 0.0f, Expo(Dt, 6.0f));
	Rest = FMath::Lerp(Rest, (In.bRested && Ads > 0.5f) ? 1.0f : 0.0f, Expo(Dt, 5.0f));
	if (In.bOnFloor && Speed > 0.05f)
	{
		Phase += Dt * Speed / 0.74f * PI;
	}
	BobA = FMath::Lerp(BobA, In.bOnFloor ? FMath::Clamp(Speed / 1.6f, 0.0f, 2.2f) : 0.0f, Expo(Dt, 6.0f));
	// Evaluate hands, receiver and magazine on the same frame as the gun transform.
	UpdateActions(Dt);
	UpdateMotion(I2);

	// base frame: hip <-> ADS path of the eye anchor (Godot camera space)
	const float E = AdsE;
	const float Arc = FMath::Sin(PI * E);
	const FBRFraming Fr = BRWeapon::GetFraming(*Gun);   // round 4: CoD-style framing table + live br.vm.* offsets
	// round 4: reload / bolt cycle push the gun out a little (the close CoD framing put the working hand in the lens)
	ActW = FMath::Lerp(ActW, (ReloadT >= 0.0f || BoltT >= 0.0f) ? 1.0f : 0.0f, Expo(Dt, 5.0f));
	const FVector VPos = (Fr.HipPos + FVector(0.01f, -0.01f, -Fr.ActionPushM) * SmoothStep01(ActW)) * (1.0f - E) + FVector(-0.004f, -0.014f, 0.012f) * Arc;
	const FVector VRot = Fr.HipRot * (1.0f - E) + FVector(-1.0f, 0.0f, 4.0f) * Arc;
	const FTransform V(BRWeapon::GodotEulerToUE(VRot), BRWeapon::GodotCamToUE(VPos));
	const FTransform G0 = FTransform(-EyeLocal) * V;          // gun root in camera space (eye anchor on V)

	FVector Pos = ReloadPos, Rot = ReloadRot;
	ProceduralOffsets(I2, Pos, Rot);
	Pos += RcP + StP;
	Rot += RcR + StR;
	const FVector Pc = G0.TransformPosition(GripLocal);       // additive offsets pivot about the grip
	const FTransform D = FTransform(-Pc) * FTransform(BRWeapon::GodotEulerToUE(Rot)) * FTransform(BRWeapon::GodotCamToUE(Pos) + Pc);
	GunRoot->SetRelativeTransform(G0 * D);
	// W2 BODY: the body's gun (camera space): realistic shouldered low ready at the hip, eye anchor on the eye at ADS; the
	// same reload / bolt / recoil / gait offsets about its grip, the body's own sprint carry
	{
		const FBRBodyStance& B = Gun->Body;
		const FTransform V3(BRWeapon::GodotEulerToUE(B.HipRot * (1.0f - E)), BRWeapon::GodotCamToUE(B.HipPos * (1.0f - E)));
		const FTransform G3 = FTransform(-EyeLocal) * V3;
		FVector P3 = ReloadPos, R3 = ReloadRot;
		ProceduralOffsets(I2, P3, R3, &B);
		P3 += RcP + StP;
		R3 += RcR + StR;
		const FVector Pc3 = G3.TransformPosition(GripLocal);
		Gun3PCam = G3 * (FTransform(-Pc3) * FTransform(BRWeapon::GodotEulerToUE(R3)) * FTransform(BRWeapon::GodotCamToUE(P3) + Pc3));
	}
	ApplyParts();
}
