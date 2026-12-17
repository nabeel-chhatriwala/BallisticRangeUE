// W4 BLOOD: per-target blood component (see BRBloodComponent.h).
#include "Human/BRBloodComponent.h"

#include "AnimationRuntime.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/Canvas.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRBloodMask.h"
#include "Human/BRBloodPhysics.h"
#include "Human/BRBloodSubsystem.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRMHFaceComponent.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Misc/App.h"
#include "Misc/ScopeExit.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "TextureResource.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBloodC, Log, All);

// (no file-scope using-directive: unity builds would leak it into other files; BRBlood:: is spelled out)

namespace
{
const TCHAR* GBRBClothWords[] = {TEXT("shirt"), TEXT("jacket"), TEXT("pant"), TEXT("trouser"), TEXT("jean"), TEXT("vest"), TEXT("coat"), TEXT("hood"),
                              TEXT("cloth"), TEXT("shoe"), TEXT("boot"), TEXT("glove"), TEXT("cap"), TEXT("hat"), TEXT("top"), TEXT("short"),
                              TEXT("sock"), TEXT("dress"), TEXT("skirt"), TEXT("tee"), TEXT("polo"), TEXT("fleece"), TEXT("belt")};

FName BRBRegionOf(FName Bone)
{
	const FString B = Bone.ToString().ToLower();
	if (B.Contains(TEXT("head")))
	{
		return TEXT("head");
	}
	if (B.Contains(TEXT("neck")))
	{
		return TEXT("neck");
	}
	if (B.Contains(TEXT("spine")) || B.Contains(TEXT("clavicle")) || B.Contains(TEXT("chest")))
	{
		return TEXT("torso");
	}
	if (B.Contains(TEXT("pelvis")) || B.Contains(TEXT("hip")))
	{
		return TEXT("pelvis");
	}
	return TEXT("limb");
}
}

UBRBloodComponent::UBRBloodComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

ABRHumanTarget* UBRBloodComponent::Target() const
{
	return Cast<ABRHumanTarget>(GetOwner());
}

void UBRBloodComponent::BeginPlay()
{
	Super::BeginPlay();
	ABRHumanTarget* T = Target();
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!T || !Sub)
	{
		return;
	}
	LedgerId = Sub->NewLedger();
	Sub->WarmUp();
	WoundHandle = T->OnWound.AddUObject(this, &UBRBloodComponent::HandleWound);
	SeverHandle = T->OnSever.AddUObject(this, &UBRBloodComponent::HandleSever);
	if (UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
	{
		FragHandle = D->OnFragmentReplaced.AddUObject(this, &UBRBloodComponent::HandleFragmentReplaced);
	}
	InitSets();
	HookMH();   // W9 MHGORE: MetaHuman face (OnReady / late)
}

void UBRBloodComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (ABRHumanTarget* T = Target())
	{
		T->OnWound.Remove(WoundHandle);
		T->OnSever.Remove(SeverHandle);
	}
	if (UBRMHFaceComponent* Mf = MHComp.Get())
	{
		Mf->OnReady.Remove(MHReadyHandle);   // W9 MHGORE
	}
	if (UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
	{
		D->OnFragmentReplaced.Remove(FragHandle);
	}
	for (UStaticMeshComponent* P : Plugs)
	{
		if (P)
		{
			P->DestroyComponent();
		}
	}
	Plugs.Reset();
	// plugs on this target's severed parts / CORE pieces (owned by the part or the destruction host): they go with the
	// target (key H, despawn), like GORE's parts
	for (const TPair<TWeakObjectPtr<UStaticMeshComponent>, TWeakObjectPtr<UPrimitiveComponent>>& Pp : PartPlugs)
	{
		if (UStaticMeshComponent* P = Pp.Key.Get())
		{
			P->DestroyComponent();
		}
	}
	PartPlugs.Reset();
	Drains.Reset();
	Super::EndPlay(Reason);
}

void UBRBloodComponent::InitSets()
{
	ABRHumanTarget* T = Target();
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!T || !Sub || !T->GetBody() || !T->GetBody()->GetSkinnedAsset())
	{
		return;
	}
	bSetsInit = true;
	Sets.Reset();
	const TSharedPtr<FJsonObject> J = Sub->Raw();
	const int32 BodyRes = static_cast<int32>(BRData::Num(J, TEXT("masks.bodyRes"), 1024));
	const int32 ClothRes = static_cast<int32>(BRData::Num(J, TEXT("masks.clothRes"), 512));
	const int32 PosRes = static_cast<int32>(BRData::Num(J, TEXT("masks.posMapRes"), 1024));
	const bool bFallback = BRData::Bool(J, TEXT("masks.testSkinFallback"), true);
	const TSharedPtr<FJsonObject> ByMat = BRData::Obj(J, TEXT("masks.atlasByMaterial"));
	// which UV0 atlas a material slot paints into: blood.json masks.atlasByMaterial (base material name keyword -> atlas),
	// then the material's own name (skin / cloth), "none" = no masks (eyes, hair cards, stump caps)
	auto Classify = [&](UMaterialInterface* M, bool bLeader) -> FName {
		if (!M)
		{
			return NAME_None;
		}
		const UMaterial* Base = M->GetMaterial();
		const FString Bn = Base ? Base->GetName() : M->GetName();
		if (ByMat.IsValid())
		{
			for (const auto& KV : ByMat->Values)
			{
				const FString Key(*KV.Key);
				if (!Key.StartsWith(TEXT("_")) && Bn.Contains(Key) && KV.Value.IsValid())
				{
					const FString A = KV.Value->AsString();
					return A == TEXT("none") ? NAME_None : FName(*A);
				}
			}
		}
		UTexture* Dummy = nullptr;
		if (M->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("WoundMask")), Dummy))
		{
			const FString L = Bn.ToLower();
			return L.Contains(TEXT("cloth")) ? FName(TEXT("cloth")) : (L.Contains(TEXT("skin")) ? FName(TEXT("skin")) : NAME_None);
		}
		return bFallback && bLeader ? FName(TEXT("skin")) : NAME_None;   // template mannequin: test skin
	};
	TArray<USkeletalMeshComponent*> Comps;
	Comps.Add(T->GetBody());
	for (USkeletalMeshComponent* S : T->GetSections())
	{
		if (S && S->GetSkinnedAsset())
		{
			Comps.Add(S);
		}
	}
	for (USkeletalMeshComponent* C : Comps)
	{
		C->bReceivesDecals = false;   // world blood decals must not project onto bodies (the masks paint them)
		for (int32 I = 0; I < C->GetNumMaterials(); ++I)
		{
			const FName A = Classify(C->GetMaterial(I), C == T->GetBody());
			if (A == NAME_None)
			{
				continue;
			}
			int32 Si = Sets.IndexOfByPredicate([&](const FMaskSet& X) { return X.Atlas == A; });
			if (Si == INDEX_NONE)
			{
				FMaskSet N;
				N.Atlas = A;
				N.bCloth = A == TEXT("cloth");
				N.Res = N.bCloth ? ClothRes : BodyRes;
				Si = Sets.Add(N);
			}
			Sets[Si].Slots.Add({C, I});
		}
	}
	// skin first (set 0 = the body surface for rivulets / wounds)
	Sets.StableSort([](const FMaskSet& L, const FMaskSet& R) { return !L.bCloth && R.bCloth; });
	// position maps per atlas (worker bakes, shared per variant), started now so they are ready by the first hit
	for (FMaskSet& S : Sets)
	{
		TArray<BRBlood::FBakeInput> In;
		S.Key = S.Atlas.ToString();
		for (const FSlotRef& R : S.Slots)
		{
			const USkinnedAsset* Mesh = R.Comp.IsValid() ? R.Comp->GetSkinnedAsset() : nullptr;
			BRBlood::FBakeInput* E = In.FindByPredicate([&](const BRBlood::FBakeInput& X) { return X.Mesh == Mesh; });
			if (!E)
			{
				E = &In.AddDefaulted_GetRef();
				E->Mesh = Mesh;
			}
			E->Slots.Add(R.Slot);
		}
		for (const BRBlood::FBakeInput& E : In)
		{
			S.Key += FString::Printf(TEXT("|%s:%s"), *GetPathNameSafe(E.Mesh), *FString::JoinBy(E.Slots, TEXT(","), [](int32 X) { return FString::FromInt(X); }));
		}
		UTexture2D* Tex = nullptr;
		Sub->GetPosMap(In, S.Key, S.Map, Tex, PosRes);
		S.PosTex = Tex;
		UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD %s: atlas %s = %d material slots on %d meshes"), *T->GetName(), *S.Atlas.ToString(), S.Slots.Num(), In.Num());
	}
	PrepareMids();
	if (MHFace.IsValid())
	{
		MHSet = INDEX_NONE;   // W9 MHGORE: Sets was rebuilt: the face set again
		AddMHSet();
	}
}

void UBRBloodComponent::PrepareMids()
{
	// swap the atlas slots to MIDs now (spawn), so the first hit only binds its render targets: SetMaterial on 14-25
	// section slots at the hit rebuilt their render state (one 140 ms hitch in the end-to-end test)
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!Sub)
	{
		return;
	}
	UMaterialInterface* TestSkin = Sub->LoadMat(TEXT("testSkin"));
	UMaterialInterface* TestCloth = Sub->LoadMat(TEXT("testCloth"));
	const bool bForce = BRData::Bool(Sub->Raw(), TEXT("masks.forceTestMaterials"), false);
	for (FMaskSet& S : Sets)
	{
		if (S.Mids.Num() > 0)
		{
			continue;
		}
		for (const FSlotRef& R : S.Slots)
		{
			USkeletalMeshComponent* C = R.Comp.Get();
			UMaterialInterface* M = C ? C->GetMaterial(R.Slot) : nullptr;
			if (!M)
			{
				continue;
			}
			UTexture* Dummy = nullptr;
			const bool bHas = !bForce && M->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("WoundMask")), Dummy);
			UMaterialInterface* Parent = bHas ? M : (S.bCloth && TestCloth ? TestCloth : TestSkin);
			if (!Parent)
			{
				continue;
			}
			UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Parent, this);
			Mid->SetScalarParameterValue(TEXT("Wetness"), 0.f);
			Mid->SetScalarParameterValue(TEXT("IsCloth"), S.bCloth ? 1.f : 0.f);
			C->SetMaterial(R.Slot, Mid);
			S.Mids.Add(Mid);
			Keep.AddUnique(Mid);
		}
	}
}

bool UBRBloodComponent::MasksReady() const
{
	for (const FMaskSet& S : Sets)
	{
		if (!S.Map.IsValid() || !S.Map->bReady.load())
		{
			return false;
		}
	}
	return Sets.Num() > 0;
}

bool UBRBloodComponent::EnsureMasks(FMaskSet& S)
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!Sub || S.Slots.Num() == 0)
	{
		return false;
	}
	if (!S.PosTex)
	{
		if (!S.Map.IsValid() || !S.Map->bReady.load())
		{
			return false;
		}
		UTexture2D* Tex = nullptr;
		Sub->GetPosMap(TArray<BRBlood::FBakeInput>(), S.Key, S.Map, Tex, 0);
		S.PosTex = Tex;
		if (!S.PosTex)
		{
			return false;
		}
	}
	if (S.bAllocated)
	{
		return true;
	}
	// first hit on this atlas: 2 x RGBA8 masks (report budget: 2 x 1024^2 ~ 8 MB per damaged character)
	const double AllocT0 = FPlatformTime::Seconds();   // W11 BLOOD: first-hit cost breakdown (the b0 run logged 16-108 ms first flushes)
	ON_SCOPE_EXIT
	{
		if (S.bAllocated)
		{
			UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD W11 %s: atlas %s masks allocated + bound in %.2f ms"), *GetOwner()->GetName(), *S.Atlas.ToString(), (FPlatformTime::Seconds() - AllocT0) * 1000.0);
		}
	};
	// cleared to A = 1: AlphaComposite (the only canvas blend that adds RGB and writes A) stores A as transmittance, so
	// the burn / stipple channel is 1 - A (A' = A (1 - stipple))
	S.Wound = UKismetRenderingLibrary::CreateRenderTarget2D(this, S.Res, S.Res, RTF_RGBA8, FLinearColor(0, 0, 0, 1), false);
	// W11 BLOOD: the BloodMask's alpha is never written by the splats (blood-mask splats have Op = 0): its clear value tags
	// the shading style for MF_BRB_ClothLayers. masks.clothStyleA < 0.75 = the W11 soak (soft-edged, darker toward the
	// wound, light plasma-pink fringe); 1 = the W5 look (uniform dark soak, dark wicking front). Data rollback, per mask.
	const float StyleA = S.bCloth ? FMath::Clamp(static_cast<float>(Sub->Num(TEXT("masks.clothStyleA"), 1.0)), 0.f, 1.f) : 1.f;
	S.Blood = UKismetRenderingLibrary::CreateRenderTarget2D(this, S.Res, S.Res, RTF_RGBA8, FLinearColor(0, 0, 0, StyleA), false);
	if (!S.Wound || !S.Blood)
	{
		return false;
	}
	Keep.Add(S.Wound);
	Keep.Add(S.Blood);
	S.bAllocated = true;
	if (S.Mids.Num() > 0)
	{
		// MIDs were swapped in at spawn (PrepareMids): only bind the new targets (no render-state rebuild at the hit)
		for (UMaterialInstanceDynamic* Mid : S.Mids)
		{
			if (Mid)
			{
				Mid->SetTextureParameterValue(TEXT("WoundMask"), S.Wound);
				Mid->SetTextureParameterValue(TEXT("BloodMask"), S.Blood);
				Mid->SetScalarParameterValue(TEXT("BloodT0"), static_cast<float>(Sub->BloodTime()));
			}
		}
		return true;
	}
	UMaterialInterface* TestSkin = Sub->LoadMat(TEXT("testSkin"));
	UMaterialInterface* TestCloth = Sub->LoadMat(TEXT("testCloth"));
	// tests: masks.forceTestMaterials draws every atlas slot with BLOOD's own test skin / cloth (MF_BRB_*Layers)
	const bool bForce = BRData::Bool(Sub->Raw(), TEXT("masks.forceTestMaterials"), false);
	for (const FSlotRef& R : S.Slots)
	{
		USkeletalMeshComponent* C = R.Comp.Get();
		UMaterialInterface* M = C ? C->GetMaterial(R.Slot) : nullptr;
		if (!M)
		{
			continue;
		}
		UTexture* Dummy = nullptr;
		const bool bHas = !bForce && M->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("WoundMask")), Dummy);
		UMaterialInterface* Parent = bHas ? M : (S.bCloth && TestCloth ? TestCloth : TestSkin);
		if (!Parent)
		{
			continue;
		}
		UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(M);
		if (!Mid || !bHas)
		{
			Mid = UMaterialInstanceDynamic::Create(Parent, this);
		}
		Mid->SetTextureParameterValue(TEXT("WoundMask"), S.Wound);
		Mid->SetTextureParameterValue(TEXT("BloodMask"), S.Blood);
		Mid->SetScalarParameterValue(TEXT("Wetness"), 0.f);
		Mid->SetScalarParameterValue(TEXT("BloodT0"), static_cast<float>(Sub->BloodTime()));
		Mid->SetScalarParameterValue(TEXT("IsCloth"), S.bCloth ? 1.f : 0.f);
		C->SetMaterial(R.Slot, Mid);
		S.Mids.AddUnique(Mid);
		Keep.AddUnique(Mid);
	}
	UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD %s: atlas %s masks %d^2 x2, %d slots, %d MIDs"), *GetOwner()->GetName(), *S.Atlas.ToString(), S.Res, S.Slots.Num(), S.Mids.Num());
	{
		TSet<UMaterial*> Bases;
		for (UMaterialInstanceDynamic* Mi : S.Mids)
		{
			if (UMaterial* B = Mi ? Mi->GetMaterial() : nullptr)
			{
				Bases.Add(B);
			}
		}
		for (UMaterial* B : Bases)
		{
			if (FMaterialResource* R = B->GetMaterialResource(GMaxRHIShaderPlatform))
			{
				uint32 Vs = 0, Ps = 0;
				R->GetEstimatedNumTextureSamples(Vs, Ps);
				UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD sample count %s: %u pixel texture samples from texture-sample nodes (compiled estimate) + custom-node sample sites of MF_BRB_SkinLayers 6 / MF_BRB_ClothLayers 0 (not in the estimate); samplers %d"),
				       *B->GetName(), Ps, R->GetSamplerUsage());
			}
		}
	}
	return true;
}

// ─── reference-pose helpers (per mask set: each mesh's own reference skeleton) ──────────────────────────────────────
FVector3f UBRBloodComponent::ToRef(int32 /*SetIdx*/, FName Bone, const FVector& World) const
{
	// every section shares the skeleton's reference pose (HUMANASSET: one skeleton for all sections): the leader's helper
	const ABRHumanTarget* T = Target();
	return T ? FVector3f(T->WorldToRefPose(Bone, World)) : FVector3f(World);
}

FVector UBRBloodComponent::FromRef(int32 /*SetIdx*/, FName Bone, const FVector3f& Ref) const
{
	const ABRHumanTarget* T = Target();
	return T ? T->RefPoseToWorld(Bone, FVector(Ref)) : FVector(Ref);
}

FVector3f UBRBloodComponent::GravityRef(FName Bone) const
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* C = T ? T->GetBody() : nullptr;
	const USkinnedAsset* A = C ? C->GetSkinnedAsset() : nullptr;
	const int32 Bi = A ? C->GetBoneIndex(Bone) : INDEX_NONE;
	if (Bi == INDEX_NONE)
	{
		return FVector3f(0, 0, -1);
	}
	const FQuat Rw = C->GetBoneTransform(Bi).GetRotation();
	const FQuat Rr = FAnimationRuntime::GetComponentSpaceTransformRefPose(A->GetRefSkeleton(), Bi).GetRotation();
	return FVector3f(Rr.RotateVector(Rw.UnrotateVector(FVector(0, 0, -1)))).GetSafeNormal();
}

int32 UBRBloodComponent::CoveringCloth(const FVector3f& Ref, float MaxCm) const
{
	for (int32 I = 1; I < Sets.Num(); ++I)
	{
		const FMaskSet& S = Sets[I];
		if (S.bCloth && S.Map.IsValid() && S.Map->bReady.load())
		{
			float D = 0.f;
			if (S.Map->NearestVertex(Ref, MaxCm, &D) != INDEX_NONE)
			{
				return I;
			}
		}
	}
	return -1;
}

FVector UBRBloodComponent::SnapToSkin(FName Bone, const FVector& World, const FVector& DirWorld, bool bExit) const
{
	const int32 Si0 = Sets.IndexOfByPredicate([](const FMaskSet& X) { return !X.bCloth; });
	// W9 MHGORE: a point on the MetaHuman face snaps to the face's surface (it differs from the hidden MakeHuman head by cm)
	const int32 Si = (MHSet != INDEX_NONE && Si0 != INDEX_NONE) ? MHSnapSet(Si0, ToRef(0, Bone, World), 6.f) : Si0;
	if (Si == INDEX_NONE || !Sets[Si].Map.IsValid() || !Sets[Si].Map->bReady.load())
	{
		return World;
	}
	const BRBlood::FPosMap& M = *Sets[Si].Map;
	const FVector3f R = ToRef(Si, Bone, World);
	const FVector3f D = (ToRef(Si, Bone, World + DirWorld * 10.0) - R).GetSafeNormal();
	// signed distance to the nearest vertex's tangent plane along the line; the skin is where it changes sign
	// (outside -> inside for an entry, inside -> outside for an exit) - nearest crossing to the hit point wins
	auto Signed = [&](float T, bool& bOk) -> float {
		const FVector3f P = R + D * T;
		const int32 V = M.NearestVertex(P, 4.f);
		bOk = V != INDEX_NONE;
		return bOk ? FVector3f::DotProduct(P - M.Verts[V], M.Normals[V].GetSafeNormal()) : 0.f;
	};
	float BestT = 0.f, BestAbs = TNumericLimits<float>::Max();
	bool bPrev = false;
	float SPrev = Signed(-5.f, bPrev);
	for (float T = -4.75f; T <= 5.01f; T += 0.25f)
	{
		bool bOk = false;
		const float S = Signed(T, bOk);
		const bool bCross = bOk && bPrev && (bExit ? (SPrev < 0.f && S >= 0.f) : (SPrev > 0.f && S <= 0.f));
		if (bCross)
		{
			const float Den = SPrev - S;
			const float Tc = (T - 0.25f) + (FMath::Abs(Den) > 1e-5f ? 0.25f * SPrev / Den : 0.125f);
			if (FMath::Abs(Tc) < BestAbs)
			{
				BestAbs = FMath::Abs(Tc);
				BestT = Tc;
			}
		}
		SPrev = S;
		bPrev = bOk;
	}
	return BestAbs < 10.f ? FromRef(Si, Bone, R + D * BestT) : World;
}

FVector UBRBloodComponent::SiteWorld(const FSite& S, FVector* OutN) const
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body || S.BoneIdx == INDEX_NONE)
	{
		return GetOwner() ? GetOwner()->GetActorLocation() : FVector::ZeroVector;
	}
	const FTransform X = Body->GetBoneTransform(S.BoneIdx);
	if (OutN)
	{
		*OutN = X.TransformVectorNoScale(S.BoneLocalN).GetSafeNormal();
	}
	return X.TransformPosition(S.BoneLocal);
}

// ─── wounds ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBloodComponent::HandleWound(const FBRWoundEvent& W)
{
	ABRHumanTarget* T = Target();
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!T || !Sub)
	{
		return;
	}
	const double HitT0 = FPlatformTime::Seconds();
	ON_SCOPE_EXIT
	{
		LastWoundMs = static_cast<float>((FPlatformTime::Seconds() - HitT0) * 1000.0);
		MaxWoundMs = FMath::Max(MaxWoundMs, LastWoundMs);
	};
	if (!bSetsInit)
	{
		InitSets();
	}
	if (FirstBloodT < 0.0)
	{
		FirstBloodT = Sub->BloodTime();
	}
	const TSharedPtr<FJsonObject> J = Sub->Raw();
	// shooter distance (stippling / muzzle mist): the player's view when it fired
	float MuzzleCm = 1e6f;
	if (APlayerController* Pc = GetWorld()->GetFirstPlayerController())
	{
		if (Pc->PlayerCameraManager)
		{
			MuzzleCm = static_cast<float>(FVector::Dist(Pc->PlayerCameraManager->GetCameraLocation(), W.EntryWorld)) - 60.f;
		}
	}
	// ─── spatter ────────────────────────────────────────────────────────────────────────────────────────────────────
	const FVector3f EntryRef = ToRef(0, W.EntryBone, W.EntryWorld);
	const bool bClothed = CoveringCloth(EntryRef, 3.f) >= 0;
	const float RefE = static_cast<float>(BRData::Num(J, TEXT("spatter.scale.refEnergyJ"), 400.0));
	const float Ee = static_cast<float>(BRData::Num(J, TEXT("spatter.scale.energyExp"), 0.5));
	const float EnergyK = FMath::Clamp(FMath::Pow(FMath::Max(W.DepositedJ, 1.f) / RefE, Ee), static_cast<float>(BRData::Num(J, TEXT("spatter.scale.min"), 0.35)),
	                                   static_cast<float>(BRData::Num(J, TEXT("spatter.scale.max"), 2.5)));
	const float RegionK = static_cast<float>(BRData::Num(J, FString(TEXT("spatter.scale.region.")) + BRBRegionOf(W.EntryBone).ToString(), 0.6));
	const float ClothK = bClothed ? static_cast<float>(BRData::Num(J, TEXT("spatter.scale.clothed"), 0.55)) : 1.f;
	// W11 BLOOD: cranial burst (a rifle through the skull: the "explosive" high-velocity head wound, DiMaio & DiMaio, Forensic
	// Pathology, gunshot wounds of the head): far more blood, brain / bone flecks and a large mist cloud than the clamped energy
	// scale gave (LEAD int1_C f_m03: "fragments fly, the mist and spatter are weak"). spatter.cranial.minJ = 0 disables it.
	const float CranialMinJ = static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.minJ"), 0.0));
	const bool bCranial = CranialMinJ > 0.f && BRBRegionOf(W.EntryBone) == FName(TEXT("head")) && W.DepositedJ >= CranialMinJ;
	const float CrK = bCranial ? FMath::Clamp(FMath::Sqrt(W.DepositedJ / CranialMinJ), 1.f, 2.f) : 1.f;
	USkeletalMeshComponent* Body = T->GetBody();
	const FVector BodyVel = Body ? Body->GetPhysicsLinearVelocity(W.EntryBone) : FVector::ZeroVector;
	const double TSnap0 = FPlatformTime::Seconds();   // W11 BLOOD: OnWound cost breakdown (b0: 4-8 ms handlers)
	const FVector EntrySkin = SnapToSkin(W.EntryBone, W.EntryWorld, W.DirWorld, false);
	const FVector ExitSkin = W.bExit ? SnapToSkin(W.ExitBone, W.ExitWorld, W.DirWorld, true) : W.ExitWorld;
	const double TSnap1 = FPlatformTime::Seconds();
	if (MHSet != INDEX_NONE)
	{
		// W9 MHGORE: the wounds on the MetaHuman face must sit on the bullet's path (distance of the snapped skin points from it)
		const FVector Dn = W.DirWorld.GetSafeNormal();
		auto Off = [&](const FVector& P) { const FVector D = P - W.EntryWorld; return (D - Dn * FVector::DotProduct(D, Dn)).Size(); };
		UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD MH %s #%d: entry %s -> skin %s (%.2f cm off the path, moved %.2f cm), exit %s -> skin %s (%.2f cm off the path, moved %.2f cm)"),
		       *T->GetName(), W.Id, *W.EntryBone.ToString(), *EntrySkin.ToCompactString(), Off(EntrySkin), FVector::Dist(EntrySkin, W.EntryWorld),
		       W.bExit ? *W.ExitBone.ToString() : TEXT("-"), *ExitSkin.ToCompactString(), W.bExit ? Off(ExitSkin) : 0.0, W.bExit ? FVector::Dist(ExitSkin, W.ExitWorld) : 0.0);
	}
	// W11 BLOOD: a blade (katana) cut is not a ballistic impact: no back-spatter cone / mist toward the attacker and no bullet-channel
	// plug (b1n: a dark round plug disc sat on the hair after a katana head cut). The cut opens and bleeds; only a few drops fly
	// out of it. spatter.blade.countK (0 = none) / plugs.blade (0 = no plug); W4 behaviour: countK 1, plugs.blade 1.
	const bool bBlade = W.Cartridge == FName(TEXT("blade"));
	const float BladeK = bBlade ? static_cast<float>(BRData::Num(J, TEXT("spatter.blade.countK"), 1.0)) : 1.f;
	if (BladeK > 0.f)
	{
		UBRBloodSubsystem::FSpatterReq R;
		R.OriginCm = EntrySkin + W.EntryNormal * 0.5;
		R.Axis = -W.DirWorld;   // out of the wound (a blade's "push" axis points into the body)
		R.Kind = UBRBloodSubsystem::SpBack;
		R.CountScale = EnergyK * RegionK * ClothK * BladeK * (bCranial ? static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.backK"), 1.0)) : 1.f);
		R.PuffK = bCranial ? static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.puffK"), 1.0)) * CrK : 1.f;
		R.VisualK = bCranial ? static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.visualK"), 1.0)) : 1.f;
		R.BaseVelCms = BodyVel;
		R.Ignore = T;
		R.Ledger = LedgerId;
		Sub->EmitSpatter(R);
	}
	if (W.bExit)
	{
		const FVector3f ExitRef = ToRef(0, W.ExitBone, W.ExitWorld);
		const float ExitClothK = CoveringCloth(ExitRef, 3.f) >= 0 ? static_cast<float>(BRData::Num(J, TEXT("spatter.scale.clothed"), 0.55)) : 1.f;
		const float VRef = static_cast<float>(BRData::Num(J, TEXT("spatter.scale.exitSpeedRefMs"), 300.0));
		UBRBloodSubsystem::FSpatterReq R;
		R.OriginCm = ExitSkin + W.ExitNormal * 0.5;
		R.Axis = W.DirWorld;
		R.Kind = UBRBloodSubsystem::SpForward;
		R.CountScale = EnergyK * FMath::Clamp(RegionK * 1.4f, 0.5f, 1.2f) * ExitClothK * FMath::Clamp(FMath::Sqrt(FMath::Max(W.ExitSpeedMs, 50.f) / VRef), 0.6f, 1.6f);
		R.SpeedScale = FMath::Clamp(0.85f + 0.15f * W.ExitSpeedMs / VRef, 0.8f, 1.3f);
		// A fragmented projectile can leave slowly after depositing substantial energy.
		// Its exit can still carry tissue even when it missed the old speed threshold.
		const float Disruption = W.bFragmented || W.bBoneStrike ? FMath::Clamp((W.DepositedJ - 650.f) / 1800.f, 0.f, 1.f) : 0.f;
		R.TissueScale = bBlade ? 0.f : FMath::Max(Disruption, FMath::Clamp((W.ExitSpeedMs - 350.f) / 250.f, 0.f, 1.5f)) * FMath::Clamp(W.DepositedJ / 800.f, 0.3f, 2.f);
		if (bCranial)
		{
			R.CountScale *= static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.forwardK"), 1.0));
			R.TissueScale = FMath::Max(R.TissueScale, 1.f) * static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.tissueK"), 1.0));
			R.PuffK = static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.puffK"), 1.0)) * CrK;
			R.VisualK = static_cast<float>(BRData::Num(J, TEXT("spatter.cranial.visualK"), 1.0));
		}
		R.BaseVelCms = BodyVel;
		R.Ignore = T;
		R.Ledger = LedgerId;
		Sub->EmitSpatter(R);
	}
	const float MaxMuzzle = static_cast<float>(BRData::Num(J, TEXT("spatter.muzzle.maxMuzzleCm"), 40.0));
	if (MuzzleCm < MaxMuzzle && !(bBlade && BladeK < 1.f))
	{
		UBRBloodSubsystem::FSpatterReq R;
		R.OriginCm = W.EntryWorld + W.EntryNormal * 0.5;
		R.Axis = -W.DirWorld;
		R.Kind = UBRBloodSubsystem::SpMuzzle;
		R.CountScale = FMath::Clamp(1.f - MuzzleCm / MaxMuzzle, 0.1f, 1.f);
		R.Ignore = T;
		R.Ledger = LedgerId;
		Sub->EmitSpatter(R);
	}
	// ─── masks, plugs, bleeds ───────────────────────────────────────────────────────────────────────────────────────
	const double TSpat1 = FPlatformTime::Seconds();
	QueueWoundSplats(W, MuzzleCm < static_cast<float>(BRData::Num(J, TEXT("masks.stippleMaxCm"), 60.0)), MuzzleCm);
	const double TSplat1 = FPlatformTime::Seconds();
	if (BRData::Bool(J, TEXT("plugs.enabled"), true) && !(bBlade && BRData::Num(J, TEXT("plugs.blade"), 1.0) < 0.5))
	{
		const float EntryMm = W.EntryWoundMm > 0.f ? W.EntryWoundMm : 6.f;
		SpawnPlug(EntrySkin, W.DirWorld, W.EntryBone, EntryMm * 0.05f, false);
		if (W.bExit)
		{
			const float ExitMm = W.ExitWoundMm > 0.f ? W.ExitWoundMm : (W.ImpactSpeedMs > 600.f ? 20.f : 12.f);
			SpawnPlug(ExitSkin, W.DirWorld, W.ExitBone, ExitMm * 0.05f, true);
		}
	}
	const double TPlug1 = FPlatformTime::Seconds();
	AddSites(W);
	{
		const double TEnd = FPlatformTime::Seconds();
		if ((TEnd - HitT0) * 1000.0 > 3.0)
		{
			UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD W11 %s #%d OnWound %.2f ms: setup %.2f, skin snaps %.2f, spatter %.2f, splats %.2f, plugs %.2f, sites %.2f"), *T->GetName(), W.Id,
			       (TEnd - HitT0) * 1000.0, (TSnap0 - HitT0) * 1000.0, (TSnap1 - TSnap0) * 1000.0, (TSpat1 - TSnap1) * 1000.0, (TSplat1 - TSpat1) * 1000.0, (TPlug1 - TSplat1) * 1000.0, (TEnd - TPlug1) * 1000.0);
		}
	}
	if (MHSet != INDEX_NONE)
	{
		MHLastWoundT = Sub->BloodTime();   // W9 MHGORE: the face's blood at this wound is fresh (drying clock)
		bMHLastWoundDirty = true;
		++MHHits;
		MHQueueOrifices(W);
	}
}

void UBRBloodComponent::QueueWoundSplats(const FBRWoundEvent& W, bool bClose, float MuzzleCm)
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	const TSharedPtr<FJsonObject> J = Sub ? Sub->Raw() : nullptr;
	const float EntryMm = W.EntryWoundMm > 0.f ? W.EntryWoundMm
	                                            : FMath::Lerp(static_cast<float>(BRData::Num(J, TEXT("masks.entry.holeMmMin"), 5.0)),
	                                                          static_cast<float>(BRData::Num(J, TEXT("masks.entry.holeMmMax"), 8.0)),
	                                                          FMath::Clamp(W.BulletDiameterM * 1000.f / 13.f, 0.f, 1.f));
	const float ExitMm = W.ExitWoundMm > 0.f ? W.ExitWoundMm
	                                          : static_cast<float>(BRData::Num(J, W.ImpactSpeedMs > 600.f ? TEXT("masks.exit.holeMmRifle") : TEXT("masks.exit.holeMmPistol"), 16.0));
	const float AbrK = static_cast<float>(BRData::Num(J, TEXT("masks.entry.abrasionK"), 1.6));
	const float BruiseK = static_cast<float>(BRData::Num(J, TEXT("masks.entry.bruiseK"), 3.5));
	const float BloodK = static_cast<float>(BRData::Num(J, TEXT("masks.entry.bloodK"), 4.0));
	const float ClothK = static_cast<float>(BRData::Num(J, TEXT("masks.clothHoleK"), 1.2));
	const float Ragged = static_cast<float>(BRData::Num(J, TEXT("masks.exit.raggedK"), 0.35));
	const float ExBruise = static_cast<float>(BRData::Num(J, TEXT("masks.exit.bruiseK"), 2.5));
	const float ExBlood = static_cast<float>(BRData::Num(J, TEXT("masks.exit.bloodK"), 5.0));
	const float Seed = Rng.FRandRange(0.f, 100.f);
	for (int32 Si = 0; Si < Sets.Num(); ++Si)
	{
		const bool bCloth = Sets[Si].bCloth;
		// entry: a capsule along the bullet path drills every layer it crosses near the entry (clothing then skin)
		const FVector3f E = ToRef(Si, W.EntryBone, W.EntryWorld);
		FVector3f Dir = ToRef(Si, W.EntryBone, W.EntryWorld + W.DirWorld * 10.0) - E;
		Dir = Dir.GetSafeNormal();
		const float PathCm = W.bExit ? static_cast<float>(FVector::Dist(W.EntryWorld, W.ExitWorld)) : 6.f;
		FSplat S;
		S.A = E - Dir * 6.f;
		S.B = E + Dir * FMath::Clamp(PathCm * 0.5f, 1.5f, 4.f);
		S.R = EntryMm * 0.05f * (bCloth ? ClothK : 1.f);
		S.Ring = S.R * (bCloth ? 1.6f : BruiseK);
		S.Type = 0;
		S.Target = 0;
		S.Chan = bCloth ? FLinearColor(1.f, 0.8f, 0.f, 0.f) : FLinearColor(1.f, 1.f, 1.f, 0.f);
		S.Seed = Seed;
		S.Ragged = bCloth ? 0.25f : 0.05f;
		S.Chan.A = AbrK;   // the splat reads the abrasion ratio from Chan.A for entries (A output = 0)
		Queue(Si, S);
		// fresh blood around the wound (blood mask: film on skin, soak on cloth)
		FSplat Bf;
		Bf.A = S.A;
		Bf.B = S.B;
		Bf.R = EntryMm * 0.05f * BloodK * (bCloth ? 1.3f : 1.f);
		Bf.Ring = Bf.R;
		Bf.Type = bCloth ? 3 : 2;
		Bf.Target = 1;
		Bf.Chan = FLinearColor(bCloth ? 0.7f : 0.55f, 0.f, 0.f, 0.f);
		Bf.Seed = Seed + 7.f;
		Queue(Si, Bf);
		if (bClose && !bCloth)
		{
			FSplat St;
			St.A = E - Dir * 3.f;
			St.B = E;
			St.R = FMath::Clamp(MuzzleCm, 2.f, 60.f) * 0.12f + 0.8f;   // stipple pattern grows with muzzle distance (design)
			St.Ring = St.R;
			St.Type = 4;
			St.Target = 0;
			St.Chan = FLinearColor(0.f, 0.f, 0.f, 1.f);
			St.Seed = Seed + 13.f;
			Queue(Si, St);
		}
		if (W.bExit)
		{
			const FVector3f X = ToRef(Si, W.ExitBone, W.ExitWorld);
			FVector3f Dx = (ToRef(Si, W.ExitBone, W.ExitWorld + W.DirWorld * 10.0) - X).GetSafeNormal();
			FSplat Xs;
			Xs.A = X - Dx * FMath::Clamp(PathCm * 0.5f, 1.5f, 4.f);
			Xs.B = X + Dx * 6.f;
			Xs.R = ExitMm * 0.05f * (bCloth ? ClothK : 1.f);
			Xs.Ring = Xs.R * (bCloth ? 1.5f : ExBruise);
			Xs.Type = 1;
			Xs.Target = 0;
			Xs.Chan = bCloth ? FLinearColor(1.f, 0.9f, 0.f, 0.f) : FLinearColor(1.f, 0.6f, 1.f, 0.f);
			Xs.Seed = Seed + 31.f;
			Xs.Ragged = Ragged;
			Queue(Si, Xs);
			FSplat Xb = Xs;
			Xb.R = ExitMm * 0.05f * ExBlood * 0.6f;
			Xb.Ring = Xb.R;
			Xb.Type = bCloth ? 3 : 2;
			Xb.Target = 1;
			Xb.Chan = FLinearColor(bCloth ? 0.85f : 0.7f, 0.f, 0.f, 0.f);
			Queue(Si, Xb);
		}
	}
}

void UBRBloodComponent::Queue(int32 SetIdx, const FSplat& S)
{
	if (SetIdx == MHSet && MHSet != INDEX_NONE && MHComp.IsValid() && !MHComp->IsActive())
	{
		return;   // W9 MHGORE: the MetaHuman head is switched off (old head back): nothing to paint on it
	}
	if (Sets.IsValidIndex(SetIdx) && Sets[SetIdx].Pending.Num() < 256)
	{
		Sets[SetIdx].Pending.Add(S);
		// W11 BLOOD (perf): spatter dots landing on a person (type 5) are not mirrored: the CPU mirror (16k coarse samples per set,
		// scanned per splat) only feeds the drip spawner, and a burst landed 40-70 dots per frame on bodies (5-9 ms "landings")
		if ((S.Target == 1 && S.Type != 5) || (S.Target == 0 && S.Chan.B > 0.f))
		{
			MirrorSplat(Sets[SetIdx], S);
		}
	}
}

void UBRBloodComponent::MirrorSplat(FMaskSet& Set, const FSplat& Sp)
{
	// the same capsule falloff the splat material uses, evaluated on the coarse surface samples (film / soak / fresh blood)
	if (!Set.Map.IsValid() || !Set.Map->bReady.load() || Set.Map->CoarseBone.Num() == 0)
	{
		return;
	}
	const BRBlood::FPosMap& M = *Set.Map;
	if (Set.Wet.Num() != M.CoarseRes * M.CoarseRes)
	{
		Set.Wet.SetNumZeroed(M.CoarseRes * M.CoarseRes);
	}
	const float Amount = Sp.Target == 1 ? (Sp.Chan.R + Sp.Chan.G) : Sp.Chan.B * 0.8f;
	const float R = FMath::Max(Sp.R, Sp.Type == 0 ? Sp.R * 4.f : Sp.R);
	FBox3f Bx(ForceInit);
	Bx += Sp.A;
	Bx += Sp.B;
	Bx = Bx.ExpandBy(R);
	const FVector3f Ab = Sp.B - Sp.A;
	const float L2 = FMath::Max(Ab.SizeSquared(), 1e-6f);
	for (int32 I = 0; I < M.CoarseBone.Num(); ++I)
	{
		if (M.CoarseBone[I] < 0 || !Bx.IsInsideOrOn(M.CoarsePos[I]))
		{
			continue;
		}
		const float T = FMath::Clamp(FVector3f::DotProduct(M.CoarsePos[I] - Sp.A, Ab) / L2, 0.f, 1.f);
		const float D = FVector3f::Dist(M.CoarsePos[I], Sp.A + Ab * T);
		if (D < R)
		{
			Set.Wet[I] = FMath::Min(2.f, Set.Wet[I] + Amount * (1.f - D / R));
		}
	}
}

bool UBRBloodComponent::LowestWetPoint(const FSite& S, FVector3f& OutRef, FName& OutBone, float& OutZ) const
{
	// drips read from the mask: the lowest (world Z, now) wet surface sample near this bleed that faces downward or sits
	// at a hem / edge; follows the pose (a body lying down drips from its new low side)
	if (!Sets.IsValidIndex(S.FlowSet))
	{
		return false;
	}
	const FMaskSet& Set = Sets[S.FlowSet];
	if (!Set.Map.IsValid() || Set.Wet.Num() != Set.Map->CoarseRes * Set.Map->CoarseRes)
	{
		return false;
	}
	const BRBlood::FPosMap& M = *Set.Map;
	const ABRHumanTarget* T = Target();
	if (!T)
	{
		return false;
	}
	bool bAny = false;
	OutZ = TNumericLimits<float>::Max();
	TMap<int32, FTransform> Xf;   // bone -> ref-to-world, once per bone
	const USkeletalMeshComponent* Body = T->GetBody();
	const USkinnedAsset* A = Body ? Body->GetSkinnedAsset() : nullptr;
	const TArray<bool>* Gone = GoneFor(Set);   // a severed limb's (hidden) bones are not where its skin is any more
	for (int32 I = 0; I < Set.Wet.Num(); ++I)
	{
		if (Set.Wet[I] < 0.25f || M.CoarseBone[I] < 0 || FVector3f::DistSquared(M.CoarsePos[I], S.RefPos) > 45.f * 45.f)
		{
			continue;
		}
		if (Gone && Gone->IsValidIndex(M.CoarseBone[I]) && (*Gone)[M.CoarseBone[I]])
		{
			continue;
		}
		const int32 Bn = M.CoarseBone[I];
		FTransform* X = Xf.Find(Bn);
		if (!X)
		{
			const int32 Bi = (A && M.BoneNames.IsValidIndex(Bn)) ? Body->GetBoneIndex(M.BoneNames[Bn]) : INDEX_NONE;
			FTransform R2W = FTransform::Identity;
			if (Bi != INDEX_NONE)
			{
				R2W = FAnimationRuntime::GetComponentSpaceTransformRefPose(A->GetRefSkeleton(), Bi).Inverse() * Body->GetBoneTransform(Bi);
			}
			X = &Xf.Add(Bn, R2W);
		}
		const FVector W = X->TransformPosition(FVector(M.CoarsePos[I]));
		if (W.Z < OutZ)
		{
			OutZ = static_cast<float>(W.Z);
			OutRef = M.CoarsePos[I];
			OutBone = M.BoneNames.IsValidIndex(Bn) ? M.BoneNames[Bn] : S.Bone;
			bAny = true;
		}
	}
	return bAny;
}

void UBRBloodComponent::QueueAll(const FSplat& S, bool bSkinOnly, bool bClothOnly)
{
	for (int32 I = 0; I < Sets.Num(); ++I)
	{
		if ((bSkinOnly && Sets[I].bCloth) || (bClothOnly && !Sets[I].bCloth))
		{
			continue;
		}
		Queue(I, S);
	}
}

void UBRBloodComponent::FlushSplats()
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!Sub)
	{
		return;
	}
	bool bAny = false;
	for (const FMaskSet& S : Sets)
	{
		bAny |= S.Pending.Num() > 0;
	}
	if (!bAny)
	{
		return;
	}
	if (!FApp::CanEverRender())
	{
		// W11 BLOOD: no RHI (-nullrhi tests): there is no canvas, the splats stayed pending and were re-queried every frame
		for (FMaskSet& S : Sets)
		{
			S.Pending.Reset();
		}
		return;
	}
	UMaterialInterface* SplatM = Sub->LoadMat(TEXT("splatMaterial"));
	if (!SplatM)
	{
		for (FMaskSet& S : Sets)
		{
			S.Pending.Reset();
		}
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	const int32 MaxPerFrame = static_cast<int32>(Sub->Num(TEXT("masks.maxSplatsPerFrame"), 24));
	const int32 Pad = static_cast<int32>(Sub->Num(TEXT("masks.dilateTexels"), 6)) + 2;
	int32 MidIdx = 0;
	double Texels = 0.0;
	double QueryMs = 0.0;   // W11: QueryRects share of the flush
	const double FlushBudgetMs = Sub->Num(TEXT("masks.flushBudgetMs"), 0.0);   // W11: 0 = no budget (W4)
	// the MID pool: one per splat in a frame (parameters reach the render thread in order, so reuse across frames is safe)
	auto GetMid = [&]() -> UMaterialInstanceDynamic* {
		static const FName Tag(TEXT("BRBSplatMid"));
		int32 Seen = 0;
		for (UObject* O : Keep)
		{
			UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(O);
			if (M && M->Parent == SplatM && M->GetFName().ToString().Contains(TEXT("BRBSplat")))
			{
				if (Seen++ == MidIdx)
				{
					++MidIdx;
					return M;
				}
			}
		}
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(SplatM, this, MakeUniqueObjectName(this, UMaterialInstanceDynamic::StaticClass(), TEXT("BRBSplatMid")));
		Keep.Add(M);
		++MidIdx;
		return M;
	};
	// W11 BLOOD: the per-frame query budget (masks.flushBudgetMs) is spent round-robin over the sets: a fixed order starved
	// the last set (the MetaHuman face) while the body / cloth sets kept getting soak / run splats - no face wounds in b5n / b6n
	++FlushRound;
	for (int32 SetK = 0; SetK < Sets.Num(); ++SetK)
	{
		FMaskSet& S = Sets[(SetK + FlushRound) % Sets.Num()];
		if (S.Pending.Num() == 0)
		{
			continue;
		}
		if (!EnsureMasks(S))
		{
			// position map still baking: keep the splats (a few frames), drop if it never comes
			if (S.Map.IsValid() && !S.Map->bReady.load())
			{
				continue;
			}
			S.Pending.Reset();
			continue;
		}
		const BRBlood::FPosMap& Map = *S.Map;
		for (int32 Tg = 0; Tg < 2; ++Tg)
		{
			UTextureRenderTarget2D* RT = Tg == 0 ? S.Wound.Get() : S.Blood.Get();
			TArray<int32> Order;
			for (int32 I = 0; I < S.Pending.Num(); ++I)
			{
				if (S.Pending[I].Target == Tg)
				{
					Order.Add(I);
				}
			}
			if (Order.Num() == 0 || !RT)
			{
				continue;
			}
			// stipple (alpha) first: AlphaComposite attenuates what is under a non-zero alpha
			Order.StableSort([&](int32 L, int32 R) { return (S.Pending[L].Type == 4) > (S.Pending[R].Type == 4); });
			UCanvas* Canvas = nullptr;
			FVector2D Size;
			FDrawToRenderTargetContext Ctx;
			bool bBegun = false;
			TArray<FIntRect> Rects;
			for (int32 Oi : Order)
			{
				if (MidIdx >= MaxPerFrame || (FlushBudgetMs > 0.0 && QueryMs > FlushBudgetMs))
				{
					break;   // W11: the rest next frame (a .50 exit / soak step queued 9-16 splats = 8-11 ms of rect queries in one frame)
				}
				FSplat& Sp = S.Pending[Oi];
				const float Reach = FMath::Max(Sp.R * (1.f + Sp.Ragged * 1.5f), Sp.Ring) * 1.05f + 0.3f;
				const TArray<bool>* MhSkip = MHSkipInputs(static_cast<int32>(&S - Sets.GetData()));   // W9 MHGORE: not the hidden head
				const double Tq0 = FPlatformTime::Seconds();
				const int32 NRects = MhSkip ? Map.QueryRectsSkip(Sp.A, Sp.B, Reach, Pad, Rects, *MhSkip) : Map.QueryRects(Sp.A, Sp.B, Reach, Pad, Rects);
				QueryMs += (FPlatformTime::Seconds() - Tq0) * 1000.0;
				if (NRects == 0)
				{
					Sp.Type = 255;   // touches nothing of this mesh: done
					continue;
				}
				if (!bBegun)
				{
					UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, RT, Canvas, Size, Ctx);
					bBegun = true;
				}
				if (!Canvas)
				{
					break;
				}
				UMaterialInstanceDynamic* Mid = GetMid();
				Mid->SetTextureParameterValue(TEXT("PosMap"), S.PosTex);
				Mid->SetVectorParameterValue(TEXT("PosMin"), FLinearColor(Map.BoundsMin.X, Map.BoundsMin.Y, Map.BoundsMin.Z, static_cast<float>(Map.Res)));
				Mid->SetVectorParameterValue(TEXT("PosSize"), FLinearColor(Map.BoundsSize.X, Map.BoundsSize.Y, Map.BoundsSize.Z, 0.f));
				Mid->SetVectorParameterValue(TEXT("CapA"), FLinearColor(Sp.A.X, Sp.A.Y, Sp.A.Z, Sp.R));
				Mid->SetVectorParameterValue(TEXT("CapB"), FLinearColor(Sp.B.X, Sp.B.Y, Sp.B.Z, Sp.Ring));
				Mid->SetVectorParameterValue(TEXT("Chan"), Sp.Chan);
				Mid->SetVectorParameterValue(TEXT("Shape"), FLinearColor(static_cast<float>(Sp.Type), Sp.Seed, Sp.Ragged, S.bCloth ? 1.f : 0.f));
				const float Rs = static_cast<float>(S.Res) / static_cast<float>(Map.Res);   // mask texels per posmap texel
				for (const FIntRect& Rc : Rects)
				{
					const FVector2D P0 = FVector2D(Rc.Min) * Rs, Sz = FVector2D(Rc.Size()) * Rs;
					Canvas->K2_DrawMaterial(Mid, P0, Sz, FVector2D(Rc.Min) / Map.Res, FVector2D(Rc.Size()) / Map.Res);
					Texels += Sz.X * Sz.Y;
				}
				Sp.Type = 255;
				++S.Splats;
				++TotalSplats;
			}
			if (bBegun)
			{
				UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Ctx);
			}
		}
		S.Pending.RemoveAll([](const FSplat& Sp) { return Sp.Type == 255; });
		S.Texels += static_cast<int32>(Texels);
	}
	LastTexelsDrawn = Texels;
	FlushMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
	MaxFlushMs = FMath::Max(MaxFlushMs, FlushMs);
	if (FlushMs > 8.f)
	{
		UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD W11 %s: slow mask flush %.2f ms (rect queries %.2f ms, %d splat MIDs, %.0f texels)"), *GetOwner()->GetName(), FlushMs, QueryMs, MidIdx, Texels);
	}
}

void UBRBloodComponent::SpawnPlug(const FVector& Pos, const FVector& Axis, FName Bone, float RadiusCm, bool bExit)
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	ABRHumanTarget* T = Target();
	if (!Sub || !T || !T->GetBody())
	{
		return;
	}
	const TSharedPtr<FJsonObject> J = Sub->Raw();
	const int32 MaxPlugs = static_cast<int32>(BRData::Num(J, TEXT("plugs.max"), 24));
	if (Plugs.Num() >= MaxPlugs)
	{
		return;
	}
	const FString Path = BRData::Str(J, bExit ? TEXT("plugs.exitMesh") : TEXT("plugs.entryMesh"));
	UStaticMesh* M = Path.IsEmpty() ? nullptr : LoadObject<UStaticMesh>(nullptr, *(Path + TEXT(".") + FPaths::GetBaseFilename(Path)), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!M)
	{
		return;
	}
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(T);
	C->SetStaticMesh(M);
	if (UMaterialInterface* Mat = Sub->LoadMat(TEXT("plugMaterial")))
	{
		C->SetMaterial(0, Mat);
	}
	else
	{
		const FString Mp = BRData::Str(J, TEXT("plugs.material"));
		if (UMaterialInterface* Mm = Mp.IsEmpty() ? nullptr : LoadObject<UMaterialInterface>(nullptr, *(Mp + TEXT(".") + FPaths::GetBaseFilename(Mp)), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			C->SetMaterial(0, Mm);
		}
	}
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCastShadow(false);
	C->bReceivesDecals = false;
	C->SetMobility(EComponentMobility::Movable);
	// mesh local +Z = outward; entry funnels into the body along the shot, exit craters evert along it
	const FVector Out = bExit ? Axis.GetSafeNormal() : -Axis.GetSafeNormal();
	const float Depth = static_cast<float>(BRData::Num(J, TEXT("plugs.depthCm"), 2.5));
	C->SetWorldTransform(FTransform(FRotationMatrix::MakeFromZ(Out).ToQuat(), Pos, FVector(RadiusCm, RadiusCm, Depth / 2.5f)));
	C->RegisterComponent();
	C->AttachToComponent(T->GetBody(), FAttachmentTransformRules::KeepWorldTransform, Bone);
	T->AddInstanceComponent(C);
	Plugs.Add(C);
	const FName Sj = SeveredJointOf(Bone);
	if (Sj != NAME_None)
	{
		// GORE handled this event first: the bone is already on a severed part (the plug goes with it, or nowhere)
		const TWeakObjectPtr<USkeletalMeshComponent>* Pp = SeveredParts.Find(Sj);
		if (Pp && Pp->IsValid())
		{
			MovePlugToPart(C, Pp->Get(), Bone);
		}
		Plugs.Remove(C);
		C->DestroyComponent();
	}
}

bool UBRBloodComponent::MovePlugToPart(UStaticMeshComponent* Plug, USkeletalMeshComponent* Part, FName Bone)
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	AActor* Owner = Part ? Part->GetOwner() : nullptr;
	if (!Plug || !Body || !Owner || !IsValid(Part) || Part->IsBeingDestroyed())
	{
		return false;
	}
	// the same bone on the part's mesh, else its nearest ancestor inside the severed subtree that the part has
	FName B = Bone;
	while (B != NAME_None && Part->GetBoneIndex(B) == INDEX_NONE)
	{
		B = Body->GetParentBone(B);
		if (B != NAME_None && !IsGoneBone(B))
		{
			B = NAME_None;   // left the severed subtree
		}
	}
	if (B == NAME_None)
	{
		return false;
	}
	// the plug's transform relative to the bone (the part's bones start in the body's pose at the cut: GORE teleports
	// the part's bodies to the body's bone transforms), re-expressed on an ancestor if the part lacks the bone
	FTransform Rel = Plug->GetRelativeTransform();
	if (B != Bone)
	{
		Rel = Rel * Body->GetSocketTransform(Bone).GetRelativeTransform(Body->GetSocketTransform(B));
	}
	// owned by the part's actor: it goes wherever the part goes (sleep, CORE budget hand-off, key H) and dies with it
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Owner);
	C->SetStaticMesh(Plug->GetStaticMesh());
	for (int32 M = 0; M < Plug->GetNumMaterials(); ++M)
	{
		C->SetMaterial(M, Plug->GetMaterial(M));
	}
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCastShadow(false);
	C->bReceivesDecals = false;
	C->SetMobility(EComponentMobility::Movable);
	C->SetVisibility(Part->IsVisible());   // GORE reveals the part a tick later; TickComponent mirrors its visibility
	C->SetRelativeTransform(Rel);
	C->SetupAttachment(Part, B);
	C->RegisterComponent();
	Owner->AddInstanceComponent(C);
	PartPlugs.Emplace(C, Part);
	return true;
}

void UBRBloodComponent::AddSites(const FBRWoundEvent& W)
{
	ABRHumanTarget* T = Target();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!Body)
	{
		return;
	}
	int32 EntrySite = INDEX_NONE, ExitSite = INDEX_NONE;
	auto MakeSite = [&](FName Bone, const FVector& LocalPos, bool bAtExit, EBRBleedKind Kind, float AreaMm2, float Baseline, bool bTrans, int32 BleedIdx) {
		FSite S;
		S.WoundId = W.Id;
		S.BleedIndex = BleedIdx;
		S.Bone = Bone != NAME_None ? Bone : (bAtExit ? W.ExitBone : W.EntryBone);
		S.BoneIdx = Body->GetBoneIndex(S.Bone);
		if (S.BoneIdx == INDEX_NONE)
		{
			S.Bone = T->NearestBone(bAtExit ? W.ExitWorld : W.EntryWorld);
			S.BoneIdx = Body->GetBoneIndex(S.Bone);
		}
		if (S.BoneIdx == INDEX_NONE)
		{
			return;
		}
		const FTransform X = Body->GetBoneTransform(S.BoneIdx);
		const FVector WPos = bAtExit ? W.ExitWorld : W.EntryWorld;
		S.BoneLocal = LocalPos.IsNearlyZero() ? X.InverseTransformPosition(WPos) : LocalPos;
		S.BoneLocalN = X.InverseTransformVectorNoScale(bAtExit ? W.ExitNormal : W.EntryNormal).GetSafeNormal();
		S.Kind = Kind;
		S.AreaMm2 = FMath::Max(AreaMm2, 0.5f);
		S.BaselineMlMin = Baseline;
		S.bTransected = bTrans;
		S.Phase = Rng.GetFraction();
		S.RefPos = ToRef(0, S.Bone, X.TransformPosition(S.BoneLocal));
		S.Cover = CoveringCloth(S.RefPos, 3.f);
		S.FlowSet = S.Cover >= 0 ? S.Cover : 0;
		if (S.Cover < 0 && MHSet != INDEX_NONE)
		{
			S.FlowSet = MHFlowSet(S.FlowSet, S.RefPos, 5.f);   // W9 MHGORE: an opening on the MetaHuman face runs down the face
		}
		RehomeIfSevered(S);   // GORE may have handled this event first
		int32& Opening = bAtExit ? ExitSite : EntrySite;
		const int32 Idx = Sites.Add(MoveTemp(S));
		if (Opening == INDEX_NONE || Sites[Idx].AreaMm2 > Sites[Opening].AreaMm2)
		{
			Opening = Idx;
		}
	};
	int32 Ext = 0;
	for (int32 Bi = 0; Bi < W.Bleeds.Num(); ++Bi)
	{
		const FBRBleed& B = W.Bleeds[Bi];
		if (B.Target == EBRBleedTarget::External)
		{
			MakeSite(B.Bone, B.BoneLocalPos, B.bAtExit, B.Kind, B.HoleAreaMm2, B.BaselineFlowMlMin, B.bTransected, Bi);
			++Ext;
		}
	}
	if (Ext == 0)
	{
		// every skin wound oozes a little (capillary); weight only matters if Vitals reports external flow without a site
		MakeSite(W.EntryBone, FVector::ZeroVector, false, EBRBleedKind::Capillary, 2.f, 10.f, false, -1);
		if (W.bExit)
		{
			MakeSite(W.ExitBone, FVector::ZeroVector, true, EBRBleedKind::Capillary, 6.f, 20.f, false, -2);
		}
	}

	// The spray has a fine airborne fraction and a heavier wash left at the opening.
	// Release the latter once per hit, even if circulation stops during the fall.
	// Multiple vessels opening at one wound share the same finite amount.
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	FBRBloodLedger* Lg = Sub ? Sub->Ledger(LedgerId) : nullptr;
	if (!Lg || W.Bleeds.IsEmpty() || W.DepositedJ <= 0.f || (EntrySite == INDEX_NONE && ExitSite == INDEX_NONE))
	{
		return;
	}
	const double Limit = Sub->Num(TEXT("bleeding.runoff.maxPerTargetMl"), 360.0);
	double Available = Limit - Lg->RunoffMl;
	for (const FSite& S : Sites)
	{
		Available -= S.RunoffMl;
	}
	const bool bBlade = W.Cartridge == FName(TEXT("blade"));
	const float Energy = FMath::Clamp((W.DepositedJ - 35.f) / 1800.f, 0.f, 1.f);
	const float OpeningK = FMath::Clamp(FMath::Max(W.EntryWoundMm, W.ExitWoundMm) / 20.f, 0.45f, 1.25f);
	const double Amount = FMath::Clamp(Sub->Num(TEXT("bleeding.runoff.perHitMl"), 95.0) *
		FMath::Sqrt(Energy) * OpeningK * (bBlade ? 0.65 : 1.0), 0.0, FMath::Max(0.0, Available));
	if (Amount > 0.0)
	{
		const double AtExit = ExitSite == INDEX_NONE ? 0.0 : (EntrySite == INDEX_NONE ? Amount : Amount * 0.68);
		if (EntrySite != INDEX_NONE) Sites[EntrySite].RunoffMl = Amount - AtExit;
		if (ExitSite != INDEX_NONE) Sites[ExitSite].RunoffMl = AtExit;
		UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD runoff %s #%d %.1f mL at entry, %.1f at exit"),
		       *T->GetName(), W.Id, Amount - AtExit, AtExit);
	}
}

void UBRBloodComponent::RehomeIfSevered(FSite& S) const
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	const USkinnedAsset* A = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!A || SeveredJoints.Num() == 0 || S.BoneIdx == INDEX_NONE)
	{
		return;
	}
	const FReferenceSkeleton& Ref = A->GetRefSkeleton();
	for (const FName J : SeveredJoints)
	{
		const int32 Ji = Ref.FindBoneIndex(J);
		if (Ji == INDEX_NONE)
		{
			continue;
		}
		bool bBelow = false;
		for (int32 B = S.BoneIdx; B != INDEX_NONE; B = Ref.GetParentIndex(B))
		{
			if (B == Ji)
			{
				bBelow = true;
				break;
			}
		}
		const int32 Pi = Ref.GetParentIndex(Ji);
		if (!bBelow || Pi == INDEX_NONE)
		{
			continue;
		}
		// the stump: the joint's origin in its parent bone, bleeding outward along the limb axis, never under clothing
		const FVector JointInParent = Ref.GetRefBonePose()[Ji].GetTranslation();
		S.Bone = Ref.GetBoneName(Pi);
		S.BoneIdx = Body->GetBoneIndex(S.Bone);
		S.BoneLocal = JointInParent;
		S.BoneLocalN = JointInParent.GetSafeNormal();
		S.Cover = -1;
		S.FlowSet = 0;
		S.Path.Reset();
		S.bDripFromMask = false;
		S.bStump = true;
		S.NextWalk = 0.0;
		if (S.BoneIdx != INDEX_NONE)
		{
			S.RefPos = FVector3f(FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, Pi).TransformPosition(JointInParent));
		}
	}
}

bool UBRBloodComponent::IsGoneBone(FName Bone) const
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	return Body && !Bone.IsNone() && IsGoneBone(Body->GetBoneIndex(Bone));
}

FName UBRBloodComponent::SeveredJointOf(FName Bone) const
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	const USkinnedAsset* A = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!A || SeveredJoints.Num() == 0 || Bone.IsNone())
	{
		return NAME_None;
	}
	const FReferenceSkeleton& Ref = A->GetRefSkeleton();
	for (int32 B = Ref.FindBoneIndex(Bone); B != INDEX_NONE; B = Ref.GetParentIndex(B))
	{
		const FName N = Ref.GetBoneName(B);
		if (SeveredJoints.Contains(N))
		{
			return N;
		}
	}
	return NAME_None;
}

const TArray<bool>* UBRBloodComponent::GoneFor(const FMaskSet& S) const
{
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (SeverGen == 0 || !Body || !S.Map.IsValid() || !S.Map->bReady.load())
	{
		return nullptr;
	}
	const BRBlood::FPosMap& M = *S.Map;
	if (S.GoneGen != SeverGen || S.Gone.Num() != M.BoneNames.Num())
	{
		S.Gone.SetNumZeroed(M.BoneNames.Num());
		for (int32 I = 0; I < M.BoneNames.Num(); ++I)
		{
			S.Gone[I] = M.BoneNames[I] != NAME_None && IsGoneBone(Body->GetBoneIndex(M.BoneNames[I]));
		}
		S.GoneGen = SeverGen;
	}
	return &S.Gone;
}

float UBRBloodComponent::QueueStumpSplats(FName Joint)
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	const TSharedPtr<FJsonObject> J = Sub ? Sub->Raw() : nullptr;
	const ABRHumanTarget* T = Target();
	const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	const USkinnedAsset* A = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!A || !BRData::Bool(J, TEXT("masks.stump.enabled"), true))
	{
		return -1.f;
	}
	const FReferenceSkeleton& Ref = A->GetRefSkeleton();
	const int32 Ji = Ref.FindBoneIndex(Joint);
	const int32 Pi = Ji != INDEX_NONE ? Ref.GetParentIndex(Ji) : INDEX_NONE;
	if (Pi == INDEX_NONE)
	{
		return -1.f;
	}
	// reference pose: the cut sits at the joint (GORE cuts at the joint's sever point); U points back into the body
	const FVector3f Jp(FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, Ji).GetLocation());
	const FVector3f Pp(FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, Pi).GetLocation());
	const FVector3f U = (Pp - Jp).GetSafeNormal();
	const float SearchCm = static_cast<float>(BRData::Num(J, TEXT("masks.stump.searchCm"), 15.0));
	const float ClothGap = static_cast<float>(BRData::Num(J, TEXT("masks.stump.clothMaxGapCm"), 3.0));
	const float EdgeK = static_cast<float>(BRData::Num(J, TEXT("masks.stump.edgeK"), 1.02));
	const float Rag = static_cast<float>(BRData::Num(J, TEXT("masks.stump.raggedK"), 0.25));
	const float BruiseK = static_cast<float>(BRData::Num(J, TEXT("masks.stump.bruiseK"), 2.0));
	const float Depth = static_cast<float>(BRData::Num(J, TEXT("masks.stump.depth"), 0.8));
	const float FilmK = static_cast<float>(BRData::Num(J, TEXT("masks.stump.filmK"), 1.45));
	const float FilmLen = static_cast<float>(BRData::Num(J, TEXT("masks.stump.filmLenK"), 1.2));
	const float Film = static_cast<float>(BRData::Num(J, TEXT("masks.stump.film"), 0.6));
	const float Soak = static_cast<float>(BRData::Num(J, TEXT("masks.stump.soak"), 0.8));
	const float Seed = Rng.FRandRange(0.f, 100.f);
	float SkinR = -1.f;
	FString Log;
	for (int32 Si = 0; Si < Sets.Num(); ++Si)
	{
		const FMaskSet& S = Sets[Si];
		if (!S.Map.IsValid() || !S.Map->bReady.load())
		{
			continue;
		}
		// local limb radius of this layer at the cut: nearest surface vertex of the part that stays on the body
		float Rl = SearchCm;
		if (S.Map->NearestVertex(Jp, SearchCm, &Rl, GoneFor(S)) == INDEX_NONE || Rl < 0.5f)
		{
			continue;
		}
		if (!S.bCloth)
		{
			SkinR = SkinR < 0.f ? Rl : FMath::Min(SkinR, Rl);
		}
		else if (SkinR > 0.f && Rl > SkinR * 1.5f + ClothGap)
		{
			continue;   // this garment does not reach the cut (a short sleeve above a wrist sever)
		}
		// torn edge: stellate lacerations around the limb axis (the exit splat's star pattern), contusion collar, fresh
		// blood; on clothing a ragged hole
		FSplat E;
		E.A = Jp - U * 0.3f;
		E.B = Jp + U * 0.3f;
		E.R = Rl * EdgeK;
		E.Ring = Rl * BruiseK;
		E.Type = 1;
		E.Target = 0;
		E.Chan = S.bCloth ? FLinearColor(1.f, 0.9f, 0.f, 0.f) : FLinearColor(Depth, 0.7f, 1.f, 0.f);
		E.Seed = Seed;
		E.Ragged = Rag;
		Queue(Si, E);
		// wet blood over the stump end, running back along the limb (film on skin, soak on cloth)
		FSplat F;
		F.A = Jp - U * (Rl * 0.3f);
		F.B = Jp + U * (Rl * FilmLen);
		F.R = Rl * FilmK;
		F.Ring = F.R;
		F.Type = S.bCloth ? 3 : 2;
		F.Target = 1;
		F.Chan = FLinearColor(S.bCloth ? Soak : Film, 0.f, 0.f, 0.f);
		F.Seed = Seed + 5.f;
		Queue(Si, F);
		Log += FString::Printf(TEXT(" %s r %.1f cm"), *S.Atlas.ToString(), Rl);
	}
	UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD stump %s %s: edge / film splats on%s"), *GetNameSafe(GetOwner()), *Joint.ToString(), Log.IsEmpty() ? TEXT(" (no layer near the cut)") : *Log);
	return SkinR;
}

void UBRBloodComponent::HandleSever(FName Joint, USkeletalMeshComponent* Part)
{
	ABRHumanTarget* T = Target();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	const USkinnedAsset* A = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!A || Joint.IsNone())
	{
		return;
	}
	if (!bSetsInit)
	{
		InitSets();
	}
	const double T0 = FPlatformTime::Seconds();
	SeveredJoints.AddUnique(Joint);
	SeveredParts.Add(Joint, Part);
	++SeverGen;
	// every bone of the cut subtree (the reference skeleton lists parents before children)
	const FReferenceSkeleton& Ref = A->GetRefSkeleton();
	const int32 Ji = Ref.FindBoneIndex(Joint);
	GoneBody.SetNumZeroed(Ref.GetNum());
	for (int32 B = 0; B < Ref.GetNum() && Ji != INDEX_NONE; ++B)
	{
		const int32 P = Ref.GetParentIndex(B);
		GoneBody[B] = GoneBody[B] || B == Ji || (P != INDEX_NONE && GoneBody[P]);
	}
	int32 Rehomed = 0;
	for (FSite& S : Sites)
	{
		Rehomed += IsGoneBone(S.BoneIdx) ? 1 : 0;
		RehomeIfSevered(S);
	}
	// wound plugs: distal to the cut -> onto the part (same bone), or removed (no part: head); proximal ones stay
	int32 Moved = 0, Removed = 0, Kept = 0;
	for (int32 I = Plugs.Num() - 1; I >= 0; --I)
	{
		UStaticMeshComponent* P = Plugs[I];
		if (!IsValid(P))
		{
			Plugs.RemoveAt(I);
			continue;
		}
		const FName B = P->GetAttachSocketName();
		if (!IsGoneBone(B))
		{
			++Kept;
			continue;
		}
		if (Part && MovePlugToPart(P, Part, B))
		{
			++Moved;
		}
		else
		{
			++Removed;
		}
		P->DestroyComponent();
		Plugs.RemoveAt(I);
	}
	const float RimCm = QueueStumpSplats(Joint);
	// the part drains what its vessels hold (gravity, no pressure); the stump keeps WOUND's per-opening flows
	FString DrainLog = TEXT("none");
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	const TSharedPtr<FJsonObject> Jc = Sub ? Sub->Raw() : nullptr;
	if (Part && Ji != INDEX_NONE && BRData::Bool(Jc, TEXT("bleeding.partDrain.enabled"), true))
	{
		FDrain D;
		D.Part = Part;
		D.Joint = Joint;
		D.StumpJoint = Joint;
		for (const FBodyInstance* BI : Part->Bodies)
		{
			D.Kg += (BI && BI->IsValidBodyInstance()) ? BI->GetBodyMass() : 0.f;
		}
		if (D.Kg <= 0.f)
		{
			D.Kg = static_cast<float>(BRData::Num(Jc, TEXT("bleeding.partDrain.fallbackKg"), 1.0));
		}
		// the cut face looks back toward the parent joint: the parent's origin in the joint bone's (reference) frame
		D.CutPosLocal = FVector::ZeroVector;   // the joint bone's origin = the cut
		D.CutNLocal = Ref.GetRefBonePose()[Ji].InverseTransformPosition(FVector::ZeroVector).GetSafeNormal();
		if (D.CutNLocal.IsNearlyZero())
		{
			D.CutNLocal = FVector(-1, 0, 0);
		}
		D.RimCm = RimCm > 0.f ? RimCm : 3.f;
		D.V0Ml = D.LeftMl = D.Kg * BRData::Num(Jc, TEXT("bleeding.partDrain.mlPerKg"), 20.0);
		Drains.Add(D);
		DrainLog = FString::Printf(TEXT("%.2f kg -> %.1f mL (tau %.0f s), rim %.1f cm"), D.Kg, D.V0Ml, BRData::Num(Jc, TEXT("bleeding.partDrain.tauS"), 45.0), D.RimCm);
	}
	UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD sever %s %s (part %s): openings re-homed to the stump %d, plugs moved to the part %d / removed %d / kept %d, part drain %s, gt %.2f ms"),
	       *GetNameSafe(GetOwner()), *Joint.ToString(), Part ? *GetNameSafe(Part->GetOwner()) : TEXT("none"), Rehomed, Moved, Removed, Kept, *DrainLog,
	       (FPlatformTime::Seconds() - T0) * 1000.0);
}

// ─── bleeding ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBloodComponent::Walk(FSite& S)
{
	if (!Sets.IsValidIndex(S.FlowSet))
	{
		return;
	}
	const FMaskSet& Set = Sets[S.FlowSet];
	if (!Set.Map.IsValid() || !Set.Map->bReady.load())
	{
		return;
	}
	const BRBlood::FPosMap& M = *Set.Map;
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	const float Step = static_cast<float>(Sub ? Sub->Num(TEXT("bleeding.venous.stepCm"), 1.0) : 1.0);
	const float MaxLen = static_cast<float>(Sub ? Sub->Num(TEXT("bleeding.venous.maxPathCm"), 60.0) : 60.0);
	const TArray<bool>* Gone = GoneFor(Set);   // rivulets never run onto a severed limb (it is on GORE's part now)
	// W11 BLOOD: re-walk only when the pose turned gravity (at the opening's bone) by more than walkTurnDeg: the 0.5 s re-walks
	// of a standing, swaying body picked neighbouring vertex lines and re-painted the run each time (thick, zig-zag tracks)
	const float TurnDeg = static_cast<float>(Sub ? Sub->Num(TEXT("bleeding.venous.walkTurnDeg"), 0.0) : 0.0);
	const FVector3f G0 = GravityRef(S.Bone);
	if (TurnDeg > 0.f && S.Path.Num() > 0 && !S.WalkG.IsNearlyZero() && FVector3f::DotProduct(G0, S.WalkG) > FMath::Cos(FMath::DegreesToRadians(TurnDeg)))
	{
		return;
	}
	S.WalkG = G0;
	int32 V = M.NearestVertex(S.RefPos, S.bStump ? static_cast<float>(Sub ? Sub->Num(TEXT("masks.stump.searchCm"), 15.0) : 15.0) : 6.f, nullptr, Gone);
	if (V == INDEX_NONE)
	{
		return;
	}
	TArray<FVector3f> Path;
	Path.Add(M.Verts[V]);
	TMap<int32, FVector3f> GCache;
	auto G = [&](int32 Bi) -> FVector3f {
		if (const FVector3f* F = GCache.Find(Bi))
		{
			return *F;
		}
		return GCache.Add(Bi, GravityRef(M.BoneNames.IsValidIndex(Bi) ? M.BoneNames[Bi] : S.Bone));
	};
	float Len = 0.f;
	int32 Stalls = 0;
	bool bLeftMesh = false;   // W9 MHGORE: the face ends (neck): the run continues on the body
	while (Len < MaxLen)
	{
		const FVector3f N = M.Normals[V].GetSafeNormal();
		const FVector3f Gr = G(M.VertBone[V]);
		// a surface that faces down: the blood leaves here as drops
		if (FVector3f::DotProduct(N, Gr) > 0.6f)
		{
			break;
		}
		FVector3f Tan = Gr - N * FVector3f::DotProduct(Gr, N);
		if (Tan.Size() < 0.2f)
		{
			break;   // flat top: blood stays (film)
		}
		Tan.Normalize();
		const FVector3f Q = M.Verts[V] + Tan * Step;
		float D = 0.f;
		const int32 V2 = M.NearestVertex(Q, Step * 2.5f, &D, Gone);
		if (V2 == INDEX_NONE)
		{
			bLeftMesh = true;
			break;   // left the mesh (edge / hem): drip
		}
		const float Drop = FVector3f::DotProduct(M.Verts[V2] - M.Verts[V], Gr);
		if (V2 == V || Drop < 0.02f * Step)
		{
			if (++Stalls > 2)
			{
				break;   // local minimum
			}
			// nudge: step further along the tangent
			const int32 V3 = M.NearestVertex(M.Verts[V] + Tan * (Step * 2.f), Step * 3.f, nullptr, Gone);
			if (V3 == INDEX_NONE || V3 == V)
			{
				break;
			}
			V = V3;
		}
		else
		{
			V = V2;
			Stalls = 0;
		}
		Len += Step;
		Path.Add(M.Verts[V]);
	}
	const int32 NMain = Path.Num();
	if (bLeftMesh && MHSet != INDEX_NONE && S.FlowSet == MHSet)
	{
		MHWalkOn(S, Path, MaxLen - Len);   // W9 MHGORE: from the bottom of the MetaHuman neck down the body (set 0)
	}
	// W11 BLOOD: smooth the vertex-hopping path (moving average over +-smoothPts): runs on skin are smooth meandering curves,
	// not the zig-zag of the nearest-vertex walk (offset from the surface < 1.5 mm for a 15 cm limb radius)
	const int32 SmoothN = static_cast<int32>(Sub ? Sub->Num(TEXT("bleeding.venous.smoothPts"), 0.0) : 0.0);
	if (SmoothN > 0 && Path.Num() > 2)
	{
		TArray<FVector3f> Sm = Path;
		for (int32 I = 1; I < Path.Num() - 1; ++I)
		{
			const int32 A0 = FMath::Max(0, I - SmoothN), A1 = FMath::Min(Path.Num() - 1, I + SmoothN);
			FVector3f Acc = FVector3f::ZeroVector;
			for (int32 K = A0; K <= A1; ++K)
			{
				Acc += Path[K];
			}
			Sm[I] = Acc / static_cast<float>(A1 - A0 + 1);
		}
		Path = MoveTemp(Sm);
	}
	// rivulet splats for the new path (blood mask R: wet film), only where it differs from the drawn one
	const float W = static_cast<float>(Sub ? Sub->Num(TEXT("masks.rivuletWidthCm"), 0.5) : 0.5);
	bool bSame = S.Path.Num() == Path.Num() && Path.Num() > 0 && FVector3f::DistSquared(S.Path.Last(), Path.Last()) < 1.f;
	// W11 BLOOD: growing runs (bleeding.venous.growCmS > 0) are painted by PaintRun as the front advances; on clothing no thin
	// rivulet at all (bleeding.clothing.rivulet 0): the blood wicks into the weave (soak), a broad run only while it overflows
	const bool bGrow = (Sub ? Sub->Num(TEXT("bleeding.venous.growCmS"), 0.0) : 0.0) > 0.0;
	const bool bClothNoRiv = Set.bCloth && (Sub ? Sub->Num(TEXT("bleeding.clothing.rivulet"), 1.0) : 1.0) < 0.5;
	if (!bSame && ((bGrow && !Set.bCloth) || bClothNoRiv))
	{
		// shared prefix with the drawn run: the run keeps what it already covers, a new direction starts from where it departs
		float Shared = 0.f;
		for (int32 I = 1; I < Path.Num() && I < S.Path.Num(); ++I)
		{
			if (FVector3f::DistSquared(Path[I], S.Path[I]) > 0.6f * 0.6f)
			{
				break;
			}
			Shared += FVector3f::Dist(Path[I - 1], Path[I]);
		}
		S.RunDrawnCm = FMath::Min(S.RunDrawnCm, Shared);
		S.RunLenCm = FMath::Min(S.RunLenCm, FMath::Max(Shared, S.RunDrawnCm));
		bSame = true;   // painted progressively (PaintRun)
	}
	if (!bSame)
	{
		for (int32 I = 1; I < Path.Num(); ++I)
		{
			FSplat Sp;
			Sp.A = Path[I - 1];
			Sp.B = Path[I];
			Sp.R = W * 0.5f * FMath::Lerp(1.3f, 0.8f, static_cast<float>(I) / Path.Num());
			Sp.Ring = Sp.R;
			Sp.Type = Set.bCloth ? 3 : 2;
			Sp.Target = 1;
			Sp.Chan = FLinearColor(0.35f, 0.f, 0.f, 0.f);
			Sp.Seed = static_cast<float>(I);
			Queue(I < NMain ? S.FlowSet : 0, Sp);   // W9 MHGORE: the continuation (I >= NMain) runs on the body
		}
	}
	S.Path = Path;
	S.PathMain = NMain;
	S.DripRef = Path.Last();
	S.DripBone = (M.VertBone.IsValidIndex(V) && M.BoneNames.IsValidIndex(M.VertBone[V]) && M.BoneNames[M.VertBone[V]] != NAME_None) ? M.BoneNames[M.VertBone[V]] : S.Bone;
	if (Path.Num() > NMain && MHWalkBone != NAME_None)
	{
		S.DripBone = MHWalkBone;   // W9 MHGORE: the run ended on the body
	}
	float L = 0.f;
	for (int32 I = 1; I < Path.Num(); ++I)
	{
		L += FVector3f::Dist(Path[I - 1], Path[I]);
	}
	const float FilmPerCm2 = static_cast<float>(Sub ? Sub->Num(TEXT("bleeding.venous.filmMlPerCm2"), 0.008) : 0.008);
	S.FilmCap = FMath::Min(static_cast<double>(L * W * FilmPerCm2 + 0.2f), Sub ? Sub->Num(TEXT("bleeding.venous.skinFilmMaxMl"), 12.0) : 12.0);
}

void UBRBloodComponent::PaintRun(FSite& S, bool bCloth)
{
	// W11 BLOOD: the run front advances along the walked path (TickBleeding grows RunLenCm); paint whole segments from the
	// painted length to the front, each once
	if (S.Path.Num() < 2 || S.RunLenCm < S.RunDrawnCm + 0.5f)
	{
		return;
	}
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!Sub)
	{
		return;
	}
	const float W = bCloth ? static_cast<float>(Sub->Num(TEXT("bleeding.clothing.runWidthCm"), 3.0)) * FMath::Clamp(FMath::Sqrt(S.ClothRunMlS / 0.4f), 0.6f, 1.6f)
	                       : static_cast<float>(Sub->Num(TEXT("masks.rivuletWidthCm"), 0.5));
	const float Amt = bCloth ? static_cast<float>(Sub->Num(TEXT("bleeding.clothing.runAmount"), 0.12)) : 0.35f;
	const int32 N = S.Path.Num();
	// W11 BLOOD (LEAD review): on fabric the overflow streak is several wandering fingers of different widths, saturation and
	// length (gravity streaks through the weave) instead of one smooth capsule chain (the "pill"); bleeding.clothing.runFingers
	const int32 Fingers = bCloth ? FMath::Clamp(static_cast<int32>(Sub->Num(TEXT("bleeding.clothing.runFingers"), 1.0)), 1, 5) : 1;
	float PathLen = 0.f;
	for (int32 I = 1; I < N; ++I)
	{
		PathLen += FVector3f::Dist(S.Path[I - 1], S.Path[I]);
	}
	struct FFinger { float Base, Amp, Phase, End, Wk, Ak, Seed; };
	TArray<FFinger, TInlineAllocator<5>> Fs;
	{
		FRandomStream Fr(S.WoundId * 7919 + S.BleedIndex * 131 + 17);
		for (int32 F = 0; F < Fingers; ++F)
		{
			FFinger Fi;
			Fi.Base = Fingers > 1 ? W * ((F + 0.5f) / Fingers - 0.5f) * 0.9f : 0.f;
			Fi.Amp = Fingers > 1 ? W * Fr.FRandRange(0.08f, 0.3f) : 0.f;
			Fi.Phase = Fr.FRandRange(0.f, 6.28f);
			Fi.End = Fingers > 1 ? Fr.FRandRange(0.45f, 1.f) : 1.f;
			Fi.Wk = Fingers > 1 ? Fr.FRandRange(0.8f, 1.6f) / Fingers : 1.f;
			Fi.Ak = Fingers > 1 ? Fr.FRandRange(0.7f, 1.f) : 1.f;
			Fi.Seed = Fr.FRandRange(0.f, 1000.f);
			Fs.Add(Fi);
		}
	}
	const BRBlood::FPosMap* Fm = (Fingers > 1 && Sets.IsValidIndex(S.FlowSet) && Sets[S.FlowSet].Map.IsValid() && Sets[S.FlowSet].Map->bReady.load()) ? Sets[S.FlowSet].Map.Get() : nullptr;
	float Cum = 0.f, Drawn = S.RunDrawnCm;
	for (int32 I = 1; I < N; ++I)
	{
		const float C0 = Cum;
		Cum += FVector3f::Dist(S.Path[I - 1], S.Path[I]);
		if (C0 < S.RunDrawnCm - 0.01f)
		{
			continue;   // painted
		}
		if (C0 >= S.RunLenCm)
		{
			break;
		}
		if (Fingers <= 1 || !Fm)
		{
			FSplat Sp;
			Sp.A = S.Path[I - 1];
			Sp.B = S.Path[I];
			Sp.R = W * 0.5f * FMath::Lerp(1.3f, 0.8f, static_cast<float>(I) / N);
			Sp.Ring = Sp.R;
			Sp.Type = bCloth ? 3 : 2;
			Sp.Target = 1;
			Sp.Chan = FLinearColor(Amt, 0.f, 0.f, 0.f);
			Sp.Seed = static_cast<float>(I);
			Queue(I < S.PathMain ? S.FlowSet : 0, Sp);   // W9 MHGORE: the face -> body continuation runs on the body
		}
		else
		{
			const FVector3f Seg = (S.Path[I] - S.Path[I - 1]).GetSafeNormal();
			const int32 Vn = Fm->NearestVertex(S.Path[I], 3.f);
			const FVector3f Nrm = Vn != INDEX_NONE ? Fm->Normals[Vn].GetSafeNormal() : FVector3f(0, 0, 1);
			FVector3f Lat = FVector3f::CrossProduct(Seg, Nrm);
			Lat = Lat.SizeSquared() > 1e-4f ? Lat.GetSafeNormal() : FVector3f::ZeroVector;
			for (const FFinger& Fi : Fs)
			{
				if (C0 > Fi.End * PathLen)
				{
					continue;   // this finger stopped higher up
				}
				auto Off = [&](float C) { return Lat * (Fi.Base + Fi.Amp * FMath::Sin(C * 0.35f + Fi.Phase)); };
				FSplat Sp;
				Sp.A = S.Path[I - 1] + Off(C0);
				Sp.B = S.Path[I] + Off(Cum);
				Sp.R = FMath::Max(0.45f, W * 0.5f * Fi.Wk * FMath::Lerp(1.2f, 0.7f, C0 / FMath::Max(Fi.End * PathLen, 1.f)));
				Sp.Ring = Sp.R;
				Sp.Type = 3;
				Sp.Target = 1;
				Sp.Chan = FLinearColor(Amt * Fi.Ak, 0.f, 0.f, 0.f);
				Sp.Seed = Fi.Seed;   // one edge-noise field per finger: per-segment seeds made a string of beads (b7n)
				Queue(I < S.PathMain ? S.FlowSet : 0, Sp);
			}
		}
		Drawn = Cum;
	}
	S.RunDrawnCm = Drawn;
}

void UBRBloodComponent::TickFakeVitals(float Dt)
{
	ABRHumanTarget* T = Target();
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!T || !Sub)
	{
		return;
	}
	FBRVitals& V = T->Vitals;
	const float Rho = Sub->Cfg().Fluid.RhoBlood;
	float Q = 0.f;
	for (FSite& S : Sites)
	{
		const float Pmm = S.Kind == EBRBleedKind::Arterial ? V.MAPmmHg : (S.Kind == EBRBleedKind::Venous ? 10.f : (S.Kind == EBRBleedKind::Organ ? 20.f : 6.f));
		// report "Leaks": Q0 ~ 0.3 A sqrt(2 MAP / rho), clamped by the vessel's baseline flow (sheep carotid calibration)
		const float Qs = 0.3f * S.AreaMm2 * 1e-6f * FMath::Sqrt(2.f * Pmm * 133.322f / Rho) * 6e7f;
		Q += FMath::Min(Qs, FMath::Max(S.BaselineMlMin, 5.f));
	}
	V.ExternalBleedMlMin = Q;
	V.BloodVolumeMl = FMath::Max(0.f, V.BloodVolumeMl - Q / 60.f * Dt);
	const float Loss = 1.f - V.BloodVolumeMl / FMath::Max(V.BloodVolume0Ml, 1.f);
	// Pulse: MAP held to ~20 % loss, then roughly linear (test stand-in, WOUND owns the real model)
	V.MAPmmHg = Loss < 0.2f ? 93.f : FMath::Max(25.f, 93.f - (Loss - 0.2f) / 0.25f * 53.f);
	V.HeartRate = FMath::Clamp(72.f + FMath::Max(0.f, Loss - 0.1f) * 260.f, 60.f, 150.f);
	V.ShockClass = Loss < 0.15f ? 1 : (Loss < 0.3f ? 2 : (Loss < 0.4f ? 3 : 4));
}

void UBRBloodComponent::TickBleeding(float Dt)
{
	ABRHumanTarget* T = Target();
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!T || !Sub || (Sites.Num() == 0 && T->Vitals.Leaks.Num() == 0))
	{
		return;
	}
	const BRBlood::FConfig& C = Sub->Cfg();
	const TSharedPtr<FJsonObject> J = Sub->Raw();
	const FBRVitals& V = T->Vitals;
	const float Q = FMath::Max(0.f, V.ExternalBleedMlMin);
	if (Q < static_cast<float>(BRData::Num(J, TEXT("bleeding.minFlowMlMin"), 0.05)) &&
	    !Sites.ContainsByPredicate([](const FSite& S) { return S.RunoffMl > 0.0; }))
	{
		return;
	}
	FBRBloodLedger* Lg = Sub->Ledger(LedgerId);
	const double DV = Q / 60.0 * Dt;
	if (Lg)
	{
		Lg->EmittedMl += DV;
	}
	// per-opening flows: WOUND's FBRVitals::Leaks (external entries sum exactly to ExternalBleedMlMin); without them
	// (test vitals / older WOUND) split the total over the open external bleeds by hole area x kind weight
	for (FSite& S : Sites)
	{
		S.QMlMin = 0.0;
	}
	bool bLeaks = false;
	for (const FBRLeakFlow& Lk : V.Leaks)
	{
		if (!Lk.bExternal || Lk.FlowMlMin <= 0.f)
		{
			continue;
		}
		bLeaks = true;
		int32 Si = Sites.IndexOfByPredicate([&](const FSite& X) { return X.WoundId == Lk.WoundId && X.BleedIndex == Lk.BleedIndex; });
		if (Si == INDEX_NONE)
		{
			// an internal bleed draining partly out through the wound: a new opening at the leak's bone-local point
			USkeletalMeshComponent* B = T->GetBody();
			FSite N;
			N.WoundId = Lk.WoundId;
			N.BleedIndex = Lk.BleedIndex;
			N.Kind = Lk.Kind;
			N.Bone = Lk.Bone;
			N.BoneIdx = B ? B->GetBoneIndex(Lk.Bone) : INDEX_NONE;
			N.BoneLocal = Lk.BoneLocalPos;
			N.BoneLocalN = Lk.BoneLocalPos.GetSafeNormal();
			N.Phase = Rng.GetFraction();
			if (N.BoneIdx == INDEX_NONE)
			{
				continue;
			}
			N.RefPos = ToRef(0, N.Bone, B->GetBoneTransform(N.BoneIdx).TransformPosition(N.BoneLocal));
			N.Cover = CoveringCloth(N.RefPos, 3.f);
			N.FlowSet = N.Cover >= 0 ? N.Cover : 0;
			if (N.Cover < 0 && MHSet != INDEX_NONE)
			{
				N.FlowSet = MHFlowSet(N.FlowSet, N.RefPos, 5.f);   // W9 MHGORE
			}
			RehomeIfSevered(N);
			Si = Sites.Add(N);
		}
		Sites[Si].QMlMin += Lk.FlowMlMin;
	}
	float Sum = 0.f;
	for (FSite& S : Sites)
	{
		static const TCHAR* Kinds[] = {TEXT("Capillary"), TEXT("Venous"), TEXT("Arterial"), TEXT("Organ")};
		const float Kw = static_cast<float>(BRData::Num(J, FString(TEXT("bleeding.kindWeight.")) + Kinds[FMath::Clamp(static_cast<int32>(S.Kind), 0, 3)], 0.5));
		S.Weight = bLeaks ? static_cast<float>(S.QMlMin) : S.AreaMm2 * Kw;
		Sum += S.Weight;
	}
	if (!bLeaks)
	{
		for (FSite& S : Sites)
		{
			S.QMlMin = Sum > 0.f ? Q * S.Weight / Sum : Q / FMath::Max(1, Sites.Num());
		}
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const float HR = FMath::Max(V.HeartRate, 20.f);
	const float MAP = FMath::Max(V.MAPmmHg, 1.f);
	const float DropMl = static_cast<float>(BRData::Num(J, TEXT("bleeding.drip.dropMl"), 0.05));
	const float DropD = BRBlood::DropDiamForVolume(DropMl);
	const float StreamMlS = static_cast<float>(BRData::Num(J, TEXT("bleeding.drip.streamMlS"), 3.0));
	const double Tau = FMath::Max(0.2, BRData::Num(J, TEXT("bleeding.runoff.tauS"), 3.5));
	const double StreamHz = FMath::Clamp(BRData::Num(J, TEXT("bleeding.drip.streamHz"), 18.0), 5.0, 60.0);
	const float CapPerCm2 = static_cast<float>(BRData::Num(J, TEXT("bleeding.clothing.capacityMlPerCm2"), 0.035));
	const float WickTau = static_cast<float>(BRData::Num(J, TEXT("bleeding.clothing.wickTauS"), 60.0));
	USkeletalMeshComponent* Body = T->GetBody();
	for (FSite& S : Sites)
	{
		const double Dv = S.QMlMin / 60.0 * Dt;
		if (Dv <= 0.0 && S.RunoffMl <= 0.0)
		{
			continue;
		}
		FVector N;
		const FVector P = SiteWorld(S, &N);
		const FVector BodyVel = Body ? Body->GetPhysicsLinearVelocity(S.Bone) : FVector::ZeroVector;
		if (Now >= S.NextWalk)
		{
			S.NextWalk = Now + 0.5;
			Walk(S);
			// drips read from the mask mirror: the lowest wet point near the bleed (if below the rivulet's end)
			FVector3f Lr;
			FName Lb;
			float Lz = 0.f;
			if (LowestWetPoint(S, Lr, Lb, Lz))
			{
				const float WalkZ = S.Path.Num() > 0 ? static_cast<float>(FromRef(S.FlowSet, S.DripBone, S.DripRef).Z) : TNumericLimits<float>::Max();
				if (Lz < WalkZ - 1.f)
				{
					S.DripRef = Lr;
					S.DripBone = Lb;
					S.bDripFromMask = true;
				}
			}
		}
		double OnBody = Dv;   // what runs onto skin / clothing this frame
		if (S.Kind == EBRBleedKind::Arterial && Dv > 0.0)
		{
			// pulsatile jet: flow ~ sqrt(P(t)), exit speed Cv sqrt(2 P / rho) (Bernoulli; report: 5.5 m/s at 120 mmHg before losses)
			S.Phase += HR / 60.f * Dt;
			S.Phase -= FMath::FloorToFloat(S.Phase);
			const float Pi = BRBlood::ArterialPressure(C.Arterial, MAP, S.Phase);
			float MeanSqrt = 0.f;
			for (int32 K = 0; K < 16; ++K)
			{
				MeanSqrt += FMath::Sqrt(BRBlood::ArterialPressure(C.Arterial, MAP, K / 16.f)) / 16.f;
			}
			const float Fk = FMath::Sqrt(Pi) / FMath::Max(MeanSqrt, 1e-3f);
			const double Dvi = Dv * Fk;
			float Vj = BRBlood::JetSpeed(C.Arterial, C.Fluid, Pi);
			double Soak = 0.0;
			if (S.Cover >= 0)
			{
				Vj *= static_cast<float>(BRData::Num(J, TEXT("bleeding.arterial.clothedSpeedK"), 0.35));
				Soak = Dvi * BRData::Num(J, TEXT("bleeding.arterial.clothedSoakShare"), 0.6);
			}
			if (Vj > 0.8f)
			{
				S.JetAcc += Dvi - Soak;
				OnBody = Soak;
				if (Lg)
				{
					Lg->OnBodyMl += Dvi - Soak;   // waiting at the wound until the next parcel leaves
				}
				const float Dj = FMath::Sqrt(4.f * S.AreaMm2 * 1e-6f / UE_PI);
				const float Dd = FMath::Clamp(C.Arterial.JetDropK * Dj, C.Arterial.DropMinMm * 1e-3f, C.Arterial.DropMaxMm * 1e-3f);
				const float PerBeat = static_cast<float>(BRData::Num(J, TEXT("bleeding.arterial.parcelsPerBeat"), 6.0));
				const double Vp = FMath::Max(0.01, (S.QMlMin / 60.0) * (60.0 / HR) / PerBeat);
				int32 Emitted = 0;
				while (S.JetAcc >= Vp && Emitted < 8)
				{
					S.JetAcc -= Vp;
					if (Lg)
					{
						Lg->OnBodyMl -= Vp;
					}
					const FVector Jit = FMath::VRand() * 0.06;
					const FVector Vel = (N + Jit).GetSafeNormal() * (Vj * Rng.FRandRange(0.9f, 1.05f) * 100.f) + BodyVel;
					Sub->EmitBleedDrop(P + N * 0.3, Vel, Dd * 1.6f, static_cast<float>(Vp), T, LedgerId, 2);
					++Emitted;
				}
				// visual stream drops (no volume), denser in systole
				S.VisAcc += BRData::Num(J, TEXT("bleeding.arterial.visualPerBeat"), 40.0) * HR / 60.0 * Dt * Fk * Fk;
				int32 Nv = 0;
				while (S.VisAcc >= 1.0 && Nv < 24)
				{
					S.VisAcc -= 1.0;
					const FVector Jit = FMath::VRand() * 0.1;
					Sub->EmitVisualDrop(P + N * 0.3, (N + Jit).GetSafeNormal() * (Vj * Rng.FRandRange(0.75f, 1.05f) * 100.f) + BodyVel, Dd * Rng.FRandRange(0.4f, 1.f), T);
					++Nv;
				}
			}
		}
		if (S.RunoffMl > 0.0)
		{
			// Drain faster from a downward-facing opening. A surface facing up
			// retains some of the liquid until the body rolls over.
			const double Rate = FMath::Clamp(1.0 - 0.55 * N.Z, 0.45, 1.55);
			const double Runoff = S.RunoffMl < 0.03 ? S.RunoffMl : S.RunoffMl * (1.0 - FMath::Exp(-Dt * Rate / Tau));
			S.RunoffMl -= Runoff;
			OnBody += Runoff;
			if (Lg) Lg->RunoffMl += Runoff;
		}
		if (OnBody <= 0.0)
		{
			continue;
		}
		if (Lg)
		{
			Lg->OnBodyMl += OnBody;
		}
		// on the body: clothing soaks (wicking, capacity), skin keeps a thin film along the rivulet, the rest drips
		double ToDrip = 0.0;
		if (S.Cover >= 0 && Sets.IsValidIndex(S.Cover))
		{
			const FMaskSet& Cs = Sets[S.Cover];
			const double CapMl = CapPerCm2 * (Cs.Map.IsValid() ? Cs.Map->AreaCm2 : 3000.f) * 0.35;   // soak until ~35 % of the garment is wet
			// fabric takes blood up only as fast as it wicks (local saturation): a slow ooze soaks in, an arterial / femoral
			// flow runs through and drips (end-to-end test: f01's jeans held 250 mL while only 12 mL reached the floor)
			const double Rate = BRData::Num(J, TEXT("bleeding.clothing.absorbMlS"), 1.5) * FMath::Clamp(1.0 - S.ClothMl / FMath::Max(CapMl, 1.0), 0.0, 1.0);
			const double Absorb = FMath::Min(OnBody, Rate * Dt);
			S.ClothMl += Absorb;
			ToDrip = OnBody - Absorb;
			const float Target = FMath::Sqrt(static_cast<float>(S.ClothMl) / (CapPerCm2 * UE_PI));
			S.SoakVisCm += (Target - S.SoakVisCm) * (1.f - FMath::Exp(-Dt / FMath::Max(WickTau, 1.f)));
			// W11 BLOOD: soak profile. "flat" (W5): every 0.7 cm of growth one capsule of 0.25 (a hard-edged disc of uniform
			// amount). "log": every soakStepCm one capsule whose amount is soakK x growth / radius, so a point at distance d from
			// the wound collects ~soakK ln(R / d): saturated core, soft fringe that fades to nothing at the wet front (blood in
			// cotton: the core holds the most, the advancing front carries little; soakDownK elongates it downward (drainage)
			const bool bLog = Sub->Num(TEXT("bleeding.clothing.soakLog"), 0.0) > 0.5;
			const float StepCm = bLog ? static_cast<float>(Sub->Num(TEXT("bleeding.clothing.soakStepCm"), 0.5)) : 0.7f;
			if (S.SoakVisCm > S.SoakDrawnCm + StepCm)
			{
				const float Grow = S.SoakVisCm - S.SoakDrawnCm;
				S.SoakDrawnCm = S.SoakVisCm;
				FSplat Sp;
				const FVector3f Cref = ToRef(S.Cover, S.Bone, P);
				const FVector3f Gr = GravityRef(S.Bone);
				Sp.A = Cref;
				Sp.B = Cref + Gr * (S.SoakVisCm * (bLog ? static_cast<float>(Sub->Num(TEXT("bleeding.clothing.soakDownK"), 0.6)) : 0.6f));   // fabric drains downward: elongated soak
				Sp.R = S.SoakVisCm;
				Sp.Ring = Sp.R;
				Sp.Type = 3;
				Sp.Target = 1;
				Sp.Chan = FLinearColor(bLog ? FMath::Clamp(static_cast<float>(Sub->Num(TEXT("bleeding.clothing.soakK"), 0.45)) * Grow / FMath::Max(S.SoakVisCm, 0.5f), 0.02f, 0.3f) : 0.25f, 0.f, 0.f, 0.f);
				Sp.Seed = static_cast<float>(S.AreaMm2);
				// W11 BLOOD (LEAD review: "a smooth, uniformly dense, perfectly rounded pill"): soakIrregular breaks the nested
				// capsules up. Every growth step gets its own noise seed (the splat's 3D edge noise no longer lines up ring
				// after ring), a lobe offset sideways (wicking along the weave), a random drainage length, and now and then a
				// narrow gravity finger below the front plus a wetter, darker blot near the hole (uneven saturation).
				const float Irr = static_cast<float>(Sub->Num(TEXT("bleeding.clothing.soakIrregular"), 0.0));
				FVector3f Side = FVector3f::ZeroVector;
				if (Irr > 0.f)
				{
					Side = FVector3f::CrossProduct(Gr, FVector3f(0, 0, 1));
					if (Side.SizeSquared() < 0.01f)
					{
						Side = FVector3f::CrossProduct(Gr, FVector3f(1, 0, 0));
					}
					Side.Normalize();
					const float R0 = S.SoakVisCm;
					const FVector3f Lobe = Side * (Rng.FRandRange(-0.35f, 0.35f) * R0 * Irr);
					Sp.A = Cref + Lobe * 0.5f;
					Sp.B = Cref + Lobe + Gr * (R0 * Rng.FRandRange(0.5f, 1.25f) * (bLog ? static_cast<float>(Sub->Num(TEXT("bleeding.clothing.soakDownK"), 0.6)) : 0.6f));
					Sp.R = R0 * Rng.FRandRange(1.f - 0.25f * Irr, 1.f + 0.1f * Irr);
					Sp.Ring = Sp.R;
					Sp.Seed = Rng.FRandRange(0.f, 1000.f);
				}
				Queue(S.Cover, Sp);
				if (Irr > 0.f)
				{
					if (Rng.FRand() < 0.6f * Irr)
					{
						// a gravity finger: starts inside the lower front, runs down 0.3-0.9 R, 12-25 % of R wide
						FSplat Fg = Sp;
						const float R0 = S.SoakVisCm;
						Fg.A = Cref + Gr * (R0 * Rng.FRandRange(0.5f, 0.9f)) + Side * (Rng.FRandRange(-0.6f, 0.6f) * R0);
						Fg.B = Fg.A + Gr * (R0 * Rng.FRandRange(0.3f, 0.9f)) + Side * (Rng.FRandRange(-0.12f, 0.12f) * R0);
						Fg.R = FMath::Max(0.3f, R0 * Rng.FRandRange(0.12f, 0.25f));
						Fg.Ring = Fg.R;
						Fg.Chan = FLinearColor(Sp.Chan.R * Rng.FRandRange(0.8f, 1.6f), 0.f, 0.f, 0.f);
						Fg.Seed = Rng.FRandRange(0.f, 1000.f);
						Queue(S.Cover, Fg);
					}
					// wetter, uneven core near the hole
					FSplat Core = Sp;
					Core.A = Cref + Side * (Rng.FRandRange(-0.15f, 0.15f) * S.SoakVisCm);
					Core.B = Core.A + Gr * (S.SoakVisCm * Rng.FRandRange(0.1f, 0.45f));
					Core.R = S.SoakVisCm * Rng.FRandRange(0.25f, 0.45f);
					Core.Ring = Core.R;
					Core.Chan = FLinearColor(Sp.Chan.R * 0.6f * Irr, 0.f, 0.f, 0.f);
					Core.Seed = Rng.FRandRange(0.f, 1000.f);
					Queue(S.Cover, Core);
				}
				FSplat Under = Sp;   // the skin under it gets wet too
				Under.R *= 0.6f;
				Under.Type = 2;
				Under.Chan = FLinearColor(bLog ? FMath::Min(0.2f, Sp.Chan.R) : 0.2f, 0.f, 0.f, 0.f);
				Queue(0, Under);
			}
			// W11 BLOOD: what the fabric cannot take up runs down its outside (a broad wet streak, bleeding.clothing.run*)
			const float RunNow = static_cast<float>(ToDrip / FMath::Max(Dt, 1e-3f));
			S.ClothRunMlS += (RunNow - S.ClothRunMlS) * (1.f - FMath::Exp(-Dt / 1.f));
			if (Sub->Num(TEXT("bleeding.clothing.rivulet"), 1.0) < 0.5 && S.ClothRunMlS > static_cast<float>(Sub->Num(TEXT("bleeding.clothing.runMinMlS"), 0.15)))
			{
				const float FrontCmS = FMath::Clamp(static_cast<float>(Sub->Num(TEXT("bleeding.venous.growCmS"), 4.0)) * FMath::Sqrt(S.ClothRunMlS / 0.1f), 1.f, 12.f);
				S.RunLenCm += FrontCmS * Dt;
				PaintRun(S, true);
			}
		}
		else
		{
			const double Room = FMath::Max(0.0, S.FilmCap - S.FilmMl);
			const double ToFilm = FMath::Min(Room, OnBody);
			S.FilmMl += ToFilm;
			ToDrip = OnBody - ToFilm;
			// W11 BLOOD: the run front advances down the walked path at a finite speed (viscous film on skin, faster with more
			// flow: growCmS at 6 mL/min, x sqrt(flow)), not the whole 60 cm path in one frame
			const float GrowCmS = static_cast<float>(Sub->Num(TEXT("bleeding.venous.growCmS"), 0.0));
			if (GrowCmS > 0.f)
			{
				const float Qs = static_cast<float>(S.QMlMin / 60.0);
				S.RunLenCm += FMath::Clamp(GrowCmS * FMath::Sqrt(FMath::Max(Qs, 1e-4f) / 0.1f), 0.5f, GrowCmS * 3.f) * Dt;
				PaintRun(S, false);
			}
		}
		S.DripAcc += ToDrip;
		// drips from the low point (passive drops ~0.05 mL; a stream above ~3 mL/s pours as bigger parcels)
		const FVector Dp = (S.Path.Num() > 0 || S.bDripFromMask) ? FromRef(S.FlowSet, S.DripBone, S.DripRef) : P;
		const double FlowMlS = ToDrip / FMath::Max(Dt, 1e-3f);
		// Batch a continuous stream into traced parcels, keeping its volume
		// independent of frame rate. Slow passive drips remain individual.
		const bool bStream = FlowMlS > StreamMlS || S.DripAcc >= DropMl * 3.0;
		if (S.DripAcc >= DropMl && (Now >= S.NextDrip || !bStream))
		{
			const double Parcel = bStream ? S.DripAcc : static_cast<double>(DropMl);
			S.DripAcc -= Parcel;
			S.NextDrip = Now + 1.0 / StreamHz;
			if (Lg) Lg->OnBodyMl -= Parcel;
			const FVector Velocity = BodyVel.GetClampedToMaxSize(450.0) + FVector(0, 0, bStream ? -45.0 : -10.0);
			Sub->EmitBleedDrop(Dp + FVector(Rng.GetUnitVector()) * 0.2, Velocity, DropD, static_cast<float>(Parcel), T, LedgerId, 3);
		}
	}
}

void UBRBloodComponent::TickDrains(float Dt)
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!Sub || Drains.Num() == 0 || Dt <= 0.f)
	{
		return;
	}
	const TSharedPtr<FJsonObject> J = Sub->Raw();
	const double Tau = FMath::Max(1.0, BRData::Num(J, TEXT("bleeding.partDrain.tauS"), 45.0));
	const double MinMl = BRData::Num(J, TEXT("bleeding.partDrain.stopMl"), 0.2);
	const float DropMl = static_cast<float>(BRData::Num(J, TEXT("bleeding.drip.dropMl"), 0.05));
	const float DropD = BRBlood::DropDiamForVolume(DropMl);
	FBRBloodLedger* Lg = Sub->Ledger(LedgerId);
	for (int32 I = Drains.Num() - 1; I >= 0; --I)
	{
		FDrain& D = Drains[I];
		UPrimitiveComponent* Part = D.Part.Get();
		FVector C, N;
		// gone (CORE budget eviction / dust, key H) or empty: the drain stops; hidden (between reveal / promotion): waits
		if (!Part || Part->IsBeingDestroyed() || D.LeftMl < MinMl || !DrainCut(D, C, N))
		{
			Drains.RemoveAt(I);
			continue;
		}
		if (!Part->IsVisible())
		{
			D.LastQMlMin = 0.f;
			continue;
		}
		// exponential outflow (gravity, clotting): Q = V / tau
		const double Out = D.LeftMl * (1.0 - FMath::Exp(-Dt / Tau));
		D.LeftMl -= Out;
		D.Acc += Out;
		D.EmittedMl += Out;
		D.LastQMlMin = static_cast<float>(Out / Dt * 60.0);
		// drips from the lowest point of the cut rim (the cut face's centre if it faces down)
		const FVector Down = FVector(0, 0, -1) - N * FVector::DotProduct(FVector(0, 0, -1), N);
		const FVector P = C + (Down.Size() > 0.2 ? Down.GetSafeNormal() * (D.RimCm * 0.85) : FVector::ZeroVector) + N * 0.3;
		D.LastEmit = P;
		const FVector V = (Part->IsSimulatingPhysics() ? Part->GetPhysicsLinearVelocity(D.Joint) : FVector::ZeroVector) + FVector(0, 0, -10);
		int32 Nd = 0;
		while (D.Acc >= DropMl && Nd < 8)
		{
			D.Acc -= DropMl;
			if (Lg)
			{
				Lg->PartDrainMl += DropMl;   // counted as it leaves (in flight from here on)
			}
			Sub->EmitBleedDrop(P + FMath::VRand() * 0.2, V, DropD, DropMl, Part->GetOwner(), LedgerId, 3);
			++Nd;
		}
	}
}

bool UBRBloodComponent::DrainCut(const FDrain& D, FVector& OutP, FVector& OutN) const
{
	const UPrimitiveComponent* Part = D.Part.Get();
	if (!Part)
	{
		return false;
	}
	FTransform X = Part->GetComponentTransform();
	if (!D.Joint.IsNone())
	{
		const USkeletalMeshComponent* Sk = Cast<USkeletalMeshComponent>(Part);
		if (!Sk || Sk->GetBoneIndex(D.Joint) == INDEX_NONE)
		{
			return false;
		}
		X = Sk->GetSocketTransform(D.Joint);
	}
	OutP = X.TransformPosition(D.CutPosLocal);
	OutN = X.TransformVectorNoScale(D.CutNLocal).GetSafeNormal();
	return true;
}

void UBRBloodComponent::HandleFragmentReplaced(UPrimitiveComponent* Old, UPrimitiveComponent* New)
{
	if (!Old || (PartPlugs.Num() == 0 && Drains.Num() == 0))
	{
		return;
	}
	const bool bNew = New && IsValid(New) && !New->IsBeingDestroyed() && New->GetOwner();
	int32 Moved = 0, Removed = 0, DrainsMoved = 0;
	for (int32 I = PartPlugs.Num() - 1; I >= 0; --I)
	{
		if (PartPlugs[I].Value.Get() != Old)
		{
			continue;
		}
		UStaticMeshComponent* Pc = PartPlugs[I].Key.Get();
		PartPlugs.RemoveAt(I);
		if (!Pc)
		{
			continue;
		}
		if (bNew)
		{
			// rigid piece: keep the plug where it is on the surface, owned by the piece's actor (dies with the piece)
			const FTransform Wx = Pc->GetComponentTransform();
			UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(New->GetOwner());
			C->SetStaticMesh(Pc->GetStaticMesh());
			for (int32 M = 0; M < Pc->GetNumMaterials(); ++M)
			{
				C->SetMaterial(M, Pc->GetMaterial(M));
			}
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetCastShadow(false);
			C->bReceivesDecals = false;
			C->SetMobility(EComponentMobility::Movable);
			C->SetRelativeTransform(Wx.GetRelativeTransform(New->GetComponentTransform()));
			C->SetupAttachment(New);
			C->RegisterComponent();
			New->GetOwner()->AddInstanceComponent(C);
			PartPlugs.Emplace(C, New);
			++Moved;
		}
		else
		{
			++Removed;
		}
		Pc->DestroyComponent();
	}
	for (int32 I = Drains.Num() - 1; I >= 0; --I)
	{
		FDrain& D = Drains[I];
		if (D.Part.Get() != Old)
		{
			continue;
		}
		FVector P, N;
		if (!bNew || !DrainCut(D, P, N))
		{
			Drains.RemoveAt(I);
			continue;
		}
		const FTransform Nx = New->GetComponentTransform();
		D.Part = New;
		D.Joint = NAME_None;
		D.CutPosLocal = Nx.InverseTransformPosition(P);
		D.CutNLocal = Nx.InverseTransformVectorNoScale(N).GetSafeNormal();
		++DrainsMoved;
	}
	if (Moved + Removed + DrainsMoved > 0)
	{
		UE_LOG(LogBRBloodC, Log, TEXT("BRBLOOD %s: part %s replaced by %s: plugs moved %d / removed %d, drains moved %d"), *GetNameSafe(GetOwner()),
		       *GetNameSafe(Old->GetOwner()), New ? *New->GetName() : TEXT("dust"), Moved, Removed, DrainsMoved);
	}
}

void UBRBloodComponent::AddSurfaceBlood(const FVector& WorldPos, FName Bone, float Ml, const FVector& VelCms, const FVector& NormalWorld)
{
	ABRHumanTarget* T = Target();
	if (!T || Sets.Num() == 0)
	{
		return;
	}
	FName B = Bone != NAME_None ? Bone : T->NearestBone(WorldPos);
	const FName Sj = SeveredJointOf(B);
	if (Sj != NAME_None && T->GetBody())
	{
		B = T->GetBody()->GetParentBone(Sj);   // the nearest bone was on the cut limb (hidden under the stump): the stump
	}
	// W11 BLOOD: a drop that hits a body at a glancing angle leaves an elongated stain like on any surface (BPA: width / length =
	// sin(impact angle)): the dot becomes a capsule along the drop's tangential travel (stains.bodyEllipse 0 = W4 round dots)
	FVector Half = FVector::ZeroVector;
	const float R0 = FMath::Clamp(FMath::Sqrt(Ml / 0.01f) * 0.35f, 0.15f, 3.f);
	if (!VelCms.IsNearlyZero() && !NormalWorld.IsNearlyZero())
	{
		UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
		if (Sub && Sub->Num(TEXT("stains.bodyEllipse"), 0.0) > 0.5)
		{
			const FVector Nn = NormalWorld.GetSafeNormal();
			const FVector Vt = VelCms - Nn * FVector::DotProduct(VelCms, Nn);
			const float SinA = FMath::Clamp(static_cast<float>(FMath::Abs(FVector::DotProduct(VelCms.GetSafeNormal(), Nn))), 0.2f, 1.f);
			if (Vt.SizeSquared() > 1.0 && SinA < 0.97f)
			{
				Half = Vt.GetSafeNormal() * (R0 * (1.f / SinA - 1.f));   // capsule length 2 R / sin(a)
			}
		}
	}
	for (int32 I = 0; I < Sets.Num(); ++I)
	{
		FSplat Sp;
		Sp.A = Sp.B = ToRef(I, B, WorldPos);
		if (!Half.IsNearlyZero())
		{
			Sp.B = ToRef(I, B, WorldPos + Half);   // the tail end downstream (the leading edge stays at the impact point)
		}
		Sp.R = R0;
		Sp.Ring = Sp.R;
		Sp.Type = 5;
		Sp.Target = 1;
		Sp.Chan = FLinearColor(0.f, 1.f, 0.f, 0.f);
		Sp.Seed = static_cast<float>(WorldPos.X);
		Queue(I, Sp);
	}
}

void UBRBloodComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	// plugs on GORE's parts: shown with the part (revealed a tick after the cut, hidden when promoted to a CORE piece)
	for (int32 I = PartPlugs.Num() - 1; I >= 0; --I)
	{
		UStaticMeshComponent* Pc = PartPlugs[I].Key.Get();
		const UPrimitiveComponent* Part = PartPlugs[I].Value.Get();
		if (!Pc || !Part || Part->IsBeingDestroyed())
		{
			if (Pc && !Pc->IsBeingDestroyed())
			{
				Pc->DestroyComponent();
			}
			PartPlugs.RemoveAt(I);
			continue;
		}
		const bool bVis = Part->IsVisible() && !Part->bHiddenInGame;
		if (Pc->IsVisible() != bVis)
		{
			Pc->SetVisibility(bVis);
		}
	}
	if (!bSetsInit)
	{
		InitSets();
	}
	if (UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this))
	{
		for (FMaskSet& S : Sets)
		{
			if (!S.PosTex && S.Map.IsValid() && S.Map->bReady.load())
			{
				UTexture2D* Tex = nullptr;   // pick up the texture once the bake is done (render targets only on the first hit)
				Sub->GetPosMap(TArray<BRBlood::FBakeInput>(), S.Key, S.Map, Tex, 0);
				S.PosTex = Tex;
			}
		}
	}
	if (bFakeVitals)
	{
		TickFakeVitals(DeltaTime);
	}
	TickBleeding(FMath::Min(DeltaTime, 0.05f));
	TickDrains(FMath::Min(DeltaTime, 0.05f));
	TickMH(DeltaTime);   // W9 MHGORE: late face binding, face parameters
	FlushSplats();
	MidT += DeltaTime;
	if (MidT > 0.5f)
	{
		MidT = 0.f;
		double Wet = 0.0;
		for (const FSite& S : Sites)
		{
			Wet += S.FilmMl + S.ClothMl;
		}
		for (FMaskSet& S : Sets)
		{
			for (UMaterialInstanceDynamic* M : S.Mids)
			{
				if (M)
				{
					M->SetScalarParameterValue(TEXT("Wetness"), static_cast<float>(FMath::Clamp(Wet / 20.0, 0.0, 1.0)));
				}
			}
		}
	}
}

FString UBRBloodComponent::Describe() const
{
	const UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	FBRBloodLedger L;
	if (Sub)
	{
		if (const FBRBloodLedger* P = const_cast<UBRBloodSubsystem*>(Sub)->Ledger(LedgerId))
		{
			L = *P;
		}
	}
	const ABRHumanTarget* T = Target();
	const double Acc = L.OnBodyMl + L.InFlightMl + L.StainMl + L.PoolMl + L.LostMl - L.PartDrainMl - L.RunoffMl;
	FString S = FString::Printf(TEXT("%s: Q %.1f mL/min (HR %.0f MAP %.0f), sites %d, ledger emitted %.2f (+ part drain %.2f) = body %.2f + air %.2f + stains %.2f + pools %.2f + lost %.2f (err %.3f) spatter %.3f mL; masks %d sets, splats %d, last flush %.3f ms (max %.3f), %.0f texels; OnWound handler %.2f ms (max %.2f)"),
	                            T ? *T->GetName() : TEXT("?"), T ? T->Vitals.ExternalBleedMlMin : 0.f, T ? T->Vitals.HeartRate : 0.f, T ? T->Vitals.MAPmmHg : 0.f, Sites.Num(),
	                            L.EmittedMl, L.PartDrainMl, L.OnBodyMl, L.InFlightMl, L.StainMl, L.PoolMl, L.LostMl, L.EmittedMl - Acc, L.SpatterMl, Sets.Num(), TotalSplats, FlushMs, MaxFlushMs,
	                            LastTexelsDrawn, LastWoundMs, MaxWoundMs);
	{
		// wound plugs: on the body (bone, world position) and on GORE's severed parts
		S += FString::Printf(TEXT(" | impact runoff %.2f mL | plugs on body %d:"), L.RunoffMl, Plugs.Num());
		for (const UStaticMeshComponent* P : Plugs)
		{
			if (P)
			{
				S += FString::Printf(TEXT(" %s(%s)"), *P->GetAttachSocketName().ToString(), *P->GetComponentLocation().ToCompactString());
			}
		}
		S += FString::Printf(TEXT(", on parts %d:"), PartPlugs.Num());
		for (const TPair<TWeakObjectPtr<UStaticMeshComponent>, TWeakObjectPtr<UPrimitiveComponent>>& Pp : PartPlugs)
		{
			if (const UStaticMeshComponent* P = Pp.Key.Get())
			{
				const UPrimitiveComponent* Part = Pp.Value.Get();
				// distance to the attach point (bone on a skeletal part) and to the part / piece's bounds (on its surface: ~0)
				const float Off = Part ? static_cast<float>(FVector::Dist(P->GetComponentLocation(), Part->GetSocketLocation(P->GetAttachSocketName()))) : -1.f;
				const float OutOfBounds = Part ? static_cast<float>(FMath::Sqrt(Part->Bounds.GetBox().ComputeSquaredDistanceToPoint(P->GetComponentLocation()))) : -1.f;
				S += FString::Printf(TEXT(" %s/%s(%s, %.1f cm from the attach point, %.1f cm outside its bounds, %s)"), Part ? *Part->GetName() : TEXT("?"),
				                     *P->GetAttachSocketName().ToString(), *P->GetComponentLocation().ToCompactString(), Off, OutOfBounds, P->IsVisible() ? TEXT("visible") : TEXT("hidden"));
			}
		}
		if (SeveredJoints.Num() > 0)
		{
			S += TEXT(" | severed:");
			for (const FName& Jn : SeveredJoints)
			{
				S += TEXT(" ") + Jn.ToString();
			}
			// stump openings: emitter vs the stump joint (the parent bone's child socket = the cut) on the moving body
			const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
			for (const FSite& X : Sites)
			{
				if (!X.bStump || !Body)
				{
					continue;
				}
				FVector N;
				const FVector P = SiteWorld(X, &N);
				FName Cut = NAME_None;
				for (const FName& Jn : SeveredJoints)
				{
					if (Body->GetParentBone(Jn) == X.Bone)
					{
						Cut = Jn;
					}
				}
				const float Off = Cut != NAME_None ? static_cast<float>(FVector::Dist(P, Body->GetSocketLocation(Cut))) : -1.f;
				static const TCHAR* Kinds[] = {TEXT("capillary"), TEXT("venous"), TEXT("arterial"), TEXT("organ")};
				S += FString::Printf(TEXT(" [stump w%d b%d %s on %s %.1f mL/min at %s, %.1f cm from the cut]"), X.WoundId, X.BleedIndex,
				                     Kinds[FMath::Clamp(static_cast<int32>(X.Kind), 0, 3)], *X.Bone.ToString(), X.QMlMin, *P.ToCompactString(), Off);
			}
			for (const FDrain& D : Drains)
			{
				const UPrimitiveComponent* Part = D.Part.Get();
				FVector Cut = FVector::ZeroVector, Cn;
				const bool bCut = DrainCut(D, Cut, Cn);
				S += FString::Printf(TEXT(" [part drain on %s: %.2f kg, %.2f of %.1f mL out, now %.2f mL/min, emitter %s %.1f cm from the part's cut %s, cut %.0f cm from the stump]"),
				                     Part ? *Part->GetName() : TEXT("?"), D.Kg, D.EmittedMl, D.V0Ml, D.LastQMlMin, *D.LastEmit.ToCompactString(),
				                     bCut ? static_cast<float>(FVector::Dist(D.LastEmit, Cut)) : -1.f, *Cut.ToCompactString(),
				                     (bCut && Body) ? static_cast<float>(FVector::Dist(Cut, Body->GetSocketLocation(D.StumpJoint))) : -1.f);
			}
		}
	}
	// per-opening outflow vs WOUND's per-leak flows (external entries sum to ExternalBleedMlMin)
	if (T)
	{
		double LeakSum = 0.0, SiteSum = 0.0;
		for (const FBRLeakFlow& Lk : T->Vitals.Leaks)
		{
			LeakSum += Lk.bExternal ? Lk.FlowMlMin : 0.f;
		}
		S += FString::Printf(TEXT(" | openings:"));
		for (const FSite& X : Sites)
		{
			SiteSum += X.QMlMin;
			if (X.QMlMin > 0.0)
			{
				const FVector W = SiteWorld(X);
				S += FString::Printf(TEXT(" [w%d b%d %s %s %.1f mL/min @ %s]"), X.WoundId, X.BleedIndex, *X.Bone.ToString(),
				                     X.Kind == EBRBleedKind::Arterial ? TEXT("art") : (X.Kind == EBRBleedKind::Venous ? TEXT("ven") : (X.Kind == EBRBleedKind::Organ ? TEXT("org") : TEXT("cap"))),
				                     X.QMlMin, *W.ToCompactString());
			}
		}
		S += FString::Printf(TEXT(" sum %.2f vs leaks %.2f vs ExternalBleedMlMin %.2f (%d leaks)"), SiteSum, LeakSum, T->Vitals.ExternalBleedMlMin, T->Vitals.Leaks.Num());
	}
	for (const FMaskSet& M : Sets)
	{
		if (M.Map.IsValid())
		{
			S += FString::Printf(TEXT(" | atlas %s (%d slots): posmap %s, %d tris, overlap %d tx, rt %s"), *M.Atlas.ToString(), M.Slots.Num(),
			                     M.Map->bReady.load() ? TEXT("ready") : TEXT("baking"), M.Map->Tris.Num() / 3, M.Map->OverlapTexels, M.bAllocated ? TEXT("yes") : TEXT("no"));
		}
	}
	S += DescribeMH();   // W9 MHGORE
	return S;
}

// ─── tests ──────────────────────────────────────────────────────────────────────────────────────────────────────────
FString UBRBloodComponent::RunSeamTest(int32 PaintSplats)
{
	// optional: paint N large film splats at random body surface points first (many cross UV seams)
	if (PaintSplats > 0 && Sets.Num() > 0 && Sets[0].Map.IsValid() && Sets[0].Map->bReady.load())
	{
		const BRBlood::FPosMap& Mp = *Sets[0].Map;
		for (int32 I = 0; I < PaintSplats; ++I)
		{
			const int32 V = Rng.RandRange(0, Mp.Verts.Num() - 1);
			FSplat Sp;
			Sp.A = Sp.B = Mp.Verts[V];
			Sp.R = Sp.Ring = 6.f;
			Sp.Type = 2;
			Sp.Target = 1;
			Sp.Chan = FLinearColor(0.6f, 0.f, 0.f, 0.f);
			Sets[0].Pending.Add(Sp);
		}
		for (int32 K = 0; K < 4 && Sets[0].Pending.Num() > 0; ++K)
		{
			FlushSplats();
		}
	}
	// For every texel pair that maps to (nearly) the same reference point but lies far apart in UV (a seam), the painted
	// masks must agree. Compares the WoundMask (R) and BloodMask (R) of the body set.
	if (Sets.Num() == 0 || !Sets[0].bAllocated || !Sets[0].Map.IsValid())
	{
		return TEXT("seam test: no painted body masks (shoot first)");
	}
	const FMaskSet& S = Sets[0];
	const BRBlood::FPosMap& M = *S.Map;
	TArray<FColor> Wd, Bd;
	UKismetRenderingLibrary::ReadRenderTarget(this, S.Wound, Wd, false);
	UKismetRenderingLibrary::ReadRenderTarget(this, S.Blood, Bd, false);
	if (Wd.Num() != S.Res * S.Res)
	{
		return TEXT("seam test: readback failed");
	}
	const float K = static_cast<float>(S.Res) / M.Res;
	// hash covered texels with a painted value by reference position (0.25 cm cells)
	TMap<FIntVector, TArray<int32>> Hash;
	for (int32 Y = 0; Y < M.Res; ++Y)
	{
		for (int32 X = 0; X < M.Res; ++X)
		{
			FVector3f P;
			bool bG = false;
			if (!M.TexelPos(X, Y, P, &bG) || bG)
			{
				continue;
			}
			const int32 Mi = FMath::Clamp(FMath::FloorToInt((Y + 0.5f) * K), 0, S.Res - 1) * S.Res + FMath::Clamp(FMath::FloorToInt((X + 0.5f) * K), 0, S.Res - 1);
			if (Wd[Mi].R == 0 && Bd[Mi].R == 0)
			{
				continue;
			}
			Hash.FindOrAdd(FIntVector(FMath::FloorToInt(P.X / 0.25f), FMath::FloorToInt(P.Y / 0.25f), FMath::FloorToInt(P.Z / 0.25f))).Add(Y * M.Res + X);
		}
	}
	// seam pairs (> 12 texels apart in UV) vs a control group of same-island neighbours (<= 3 texels apart) at a similar
	// 3D distance: a seam-free mask differs across seams no more than it does inside an island (the splat falloff itself)
	int32 Pairs = 0, Bad = 0, CtlPairs = 0;
	double SumDiff = 0.0, SumDist = 0.0, CtlDiff = 0.0, CtlDist = 0.0;
	int32 MaxDiff = 0;
	auto MaskIdx = [&](int32 X, int32 Y) { return FMath::Clamp(FMath::FloorToInt((Y + 0.5f) * K), 0, S.Res - 1) * S.Res + FMath::Clamp(FMath::FloorToInt((X + 0.5f) * K), 0, S.Res - 1); };
	for (const auto& KV : Hash)
	{
		const TArray<int32>& L = KV.Value;
		TArray<int32> Other;
		for (const FIntVector& Dn : {FIntVector(0, 0, 0), FIntVector(1, 0, 0), FIntVector(0, 1, 0), FIntVector(0, 0, 1)})
		{
			if (Dn == FIntVector(0, 0, 0))
			{
				Other = L;
			}
			else if (const TArray<int32>* O = Hash.Find(KV.Key + Dn))
			{
				Other = *O;
			}
			else
			{
				continue;
			}
			for (int32 I = 0; I < L.Num(); ++I)
			{
				for (int32 J2 = (Dn == FIntVector(0, 0, 0) ? I + 1 : 0); J2 < Other.Num(); ++J2)
				{
					const int32 Ax = L[I] % M.Res, Ay = L[I] / M.Res, Bx = Other[J2] % M.Res, By = Other[J2] / M.Res;
					const int32 Uvd = FMath::Abs(Ax - Bx) + FMath::Abs(Ay - By);
					if (Uvd > 3 && Uvd <= 12)
					{
						continue;
					}
					FVector3f Pa, Pb;
					M.TexelPos(Ax, Ay, Pa);
					M.TexelPos(Bx, By, Pb);
					const float Dmm = FVector3f::Dist(Pa, Pb) * 10.f;
					if (Dmm > 2.5f)
					{
						continue;
					}
					const int32 Ma = MaskIdx(Ax, Ay), Mb = MaskIdx(Bx, By);
					const int32 D = FMath::Max(FMath::Abs(Wd[Ma].R - Wd[Mb].R), FMath::Abs(Bd[Ma].R - Bd[Mb].R));
					if (Uvd > 12)
					{
						++Pairs;
						SumDiff += D;
						SumDist += Dmm;
						MaxDiff = FMath::Max(MaxDiff, D);
						Bad += D > 40 ? 1 : 0;
					}
					else
					{
						++CtlPairs;
						CtlDiff += D;
						CtlDist += Dmm;
					}
				}
			}
		}
	}
	const double SeamPerMm = Pairs ? SumDiff / FMath::Max(SumDist, 1e-3) : 0.0, CtlPerMm = CtlPairs ? CtlDiff / FMath::Max(CtlDist, 1e-3) : 0.0;
	int32 NzR = 0, NzG = 0, NzB = 0, NzA = 0, NzBlood = 0;
	for (int32 I = 0; I < Wd.Num(); ++I)
	{
		NzR += Wd[I].R > 0; NzG += Wd[I].G > 0; NzB += Wd[I].B > 0; NzA += Wd[I].A < 255; NzBlood += Bd[I].R > 0 || Bd[I].G > 0;
	}
	return FString::Printf(TEXT("painted texels: wound R %d G %d B %d stipple(1-A) %d, blood %d | seam test: %d across-seam pairs (> 12 texels apart in UV, <= 2.5 mm apart in the reference pose): mean |diff| %.1f / 255 = %.1f per mm (max %d, > 40: %.2f %%); same-island control pairs %d: %.1f / 255 = %.1f per mm -> seam / control ratio %.2f (1 = seam-free); gutter %d texels"),
	                       NzR, NzG, NzB, NzA, NzBlood, Pairs, Pairs ? SumDiff / Pairs : 0.0, SeamPerMm, MaxDiff, Pairs ? 100.0 * Bad / Pairs : 0.0, CtlPairs,
	                       CtlPairs ? CtlDiff / CtlPairs : 0.0, CtlPerMm, CtlPerMm > 0.0 ? SeamPerMm / CtlPerMm : 0.0, M.Gutter);
}

FString UBRBloodComponent::RunSplatBench(int32 N)
{
	ABRHumanTarget* T = Target();
	if (!T || Sets.Num() == 0 || !Sets[0].Map.IsValid() || !Sets[0].Map->bReady.load())
	{
		return TEXT("splat bench: body position map not ready");
	}
	const BRBlood::FPosMap& M = *Sets[0].Map;
	double Ms = 0.0, Tx = 0.0;
	int32 Done = 0;
	for (int32 I = 0; I < N; ++I)
	{
		const int32 V = Rng.RandRange(0, M.Verts.Num() - 1);
		FSplat Sp;
		Sp.A = M.Verts[V] + M.Normals[V] * 2.f;
		Sp.B = M.Verts[V] - M.Normals[V] * 3.f;
		Sp.R = 0.35f;
		Sp.Ring = 1.2f;
		Sp.Type = 0;
		Sp.Chan = FLinearColor(1, 1, 1, 1.6f);
		Queue(0, Sp);
		const double T0 = FPlatformTime::Seconds();
		FlushSplats();
		Ms += (FPlatformTime::Seconds() - T0) * 1000.0;
		Tx += LastTexelsDrawn;
		++Done;
	}
	return FString::Printf(TEXT("splat bench: %d splats, game thread %.3f ms per splat (incl. rect query + canvas submit), %.0f texels drawn per splat (%.2f %% of the %d^2 mask)"), Done,
	                       Done ? Ms / Done : 0.0, Done ? Tx / Done : 0.0, Done ? 100.0 * Tx / Done / (Sets[0].Res * Sets[0].Res) : 0.0, Sets[0].Res);
}

FString UBRBloodComponent::RunCanvasTest()
{
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	if (!Sub || Sets.Num() == 0 || !Sets[0].PosTex || !Sets[0].Map.IsValid())
	{
		return TEXT("canvas test: no position map");
	}
	UMaterialInterface* SplatM = Sub->LoadMat(TEXT("splatMaterial"));
	if (!SplatM)
	{
		return TEXT("canvas test: no splat material");
	}
	const BRBlood::FPosMap& M = *Sets[0].Map;
	const int32 Res = 256;
	FString Out;
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		UTextureRenderTarget2D* RT = UKismetRenderingLibrary::CreateRenderTarget2D(this, Res, Res, RTF_RGBA8, FLinearColor(0, 0, 0, 1), false);
		UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(SplatM, this);
		Mid->SetTextureParameterValue(TEXT("PosMap"), Sets[0].PosTex);
		Mid->SetVectorParameterValue(TEXT("PosMin"), FLinearColor(M.BoundsMin.X, M.BoundsMin.Y, M.BoundsMin.Z, static_cast<float>(M.Res)));
		Mid->SetVectorParameterValue(TEXT("PosSize"), FLinearColor(M.BoundsSize.X, M.BoundsSize.Y, M.BoundsSize.Z, 0.f));
		const FVector3f C = M.BoundsMin + M.BoundsSize * 0.5f;
		Mid->SetVectorParameterValue(TEXT("CapA"), FLinearColor(C.X, C.Y, C.Z, 500.f));
		Mid->SetVectorParameterValue(TEXT("CapB"), FLinearColor(C.X, C.Y, C.Z, 500.f));
		Mid->SetVectorParameterValue(TEXT("Chan"), FLinearColor(0.5f, 0.25f, 0.75f, 0.f));
		Mid->SetVectorParameterValue(TEXT("Shape"), FLinearColor(Mode == 0 ? 9.f : 2.f, 0.f, 0.f, 0.f));
		UCanvas* Canvas = nullptr;
		FVector2D Size;
		FDrawToRenderTargetContext Ctx;
		UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, RT, Canvas, Size, Ctx);
		if (Canvas)
		{
			Canvas->K2_DrawMaterial(Mid, FVector2D::ZeroVector, Size, FVector2D::ZeroVector, FVector2D::UnitVector);
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Ctx);
		TArray<FColor> Px;
		UKismetRenderingLibrary::ReadRenderTarget(this, RT, Px, false);
		int32 Nr = 0, Ng = 0, Nb = 0, Na = 0;
		double Sr = 0, Sg = 0, Sb = 0, Sa = 0;
		for (const FColor& X : Px)
		{
			Nr += X.R > 0; Ng += X.G > 0; Nb += X.B > 0; Na += X.A < 255;
			Sr += X.R; Sg += X.G; Sb += X.B; Sa += X.A;
		}
		const double N = FMath::Max(1, Px.Num());
		Out += FString::Printf(TEXT("[%s: texels R>0 %d G>0 %d B>0 %d A<255 %d of %d, mean RGBA %.1f %.1f %.1f %.1f] "), Mode == 0 ? TEXT("posmap debug (R = coverage)") : TEXT("film 0.5/0.25/0.75 everywhere"),
		                       Nr, Ng, Nb, Na, Px.Num(), Sr / N, Sg / N, Sb / N, Sa / N);
	}
	return TEXT("canvas test: ") + Out;
}

// br.blood.TestWound <bone> <calibre> [entry|both] [arterial|venous|capillary|none] [targetIndex]
static FAutoConsoleCommandWithWorldAndArgs GBloodTestWound(TEXT("br.blood.TestWound"),
	TEXT("br.blood.TestWound <bone> <p17|ar15|m700|m82> [entry|both] [arterial|venous|capillary|none] [targetIndex]: fabricates a wound on a human target (shot from the view) and publishes it through OnWound; no WOUND vitals -> test leak model."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		if (!W || Args.Num() < 2)
		{
			UE_LOG(LogBRBloodC, Display, TEXT("usage: br.blood.TestWound <bone> <calibre> [entry|both] [arterial|venous|capillary|none] [targetIndex]"));
			return;
		}
		const FName Bone(*Args[0]);
		const FString Cal = Args[1].ToLower();
		const bool bBoth = Args.Num() < 3 || Args[2].ToLower() != TEXT("entry");
		const FString BleedArg = Args.Num() >= 4 ? Args[3].ToLower() : TEXT("venous");
		const int32 Idx = Args.Num() >= 5 ? FCString::Atoi(*Args[4]) : 0;
		ABRHumanTarget* T = nullptr;
		int32 I = 0;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (I++ == Idx)
			{
				T = *It;
				break;
			}
		}
		if (!T || !T->GetBody())
		{
			UE_LOG(LogBRBloodC, Display, TEXT("br.blood.TestWound: no human target %d"), Idx);
			return;
		}
		USkeletalMeshComponent* Body = T->GetBody();
		// calibre table (test only; WOUND's cartridges.json is the real source): speed m/s, mass g, diameter mm, entry / exit mm, exit speed
		struct FCal { const TCHAR* Id; float V, Mg, Dmm, Entry, Exit, VExit; };
		static const FCal Cals[] = {{TEXT("p17"), 360, 7.45f, 9.0f, 6.f, 12.f, 240}, {TEXT("ar15"), 900, 4.0f, 5.7f, 5.5f, 20.f, 620},
		                            {TEXT("m700"), 790, 9.7f, 7.8f, 7.f, 22.f, 560}, {TEXT("m82"), 850, 42.f, 12.9f, 13.f, 40.f, 700}};
		const FCal* Cc = &Cals[0];
		for (const FCal& X : Cals)
		{
			if (Cal == X.Id || (Cal == TEXT("9mm") && FString(X.Id) == TEXT("p17")) || (Cal == TEXT("556") && FString(X.Id) == TEXT("ar15")) ||
			    (Cal == TEXT("308") && FString(X.Id) == TEXT("m700")) || (Cal == TEXT("50") && FString(X.Id) == TEXT("m82")))
			{
				Cc = &X;
			}
		}
		FVector Eye = T->GetActorLocation() + T->GetActorForwardVector() * 500.0 + FVector(0, 0, 150);
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			if (Pc->PlayerCameraManager)
			{
				Eye = Pc->PlayerCameraManager->GetCameraLocation();
			}
		}
		const int32 Bi = Body->GetBoneIndex(Bone);
		const FVector Aim = Bi != INDEX_NONE ? Body->GetBoneLocation(Bone) : T->GetActorLocation() + FVector(0, 0, 120);
		const FVector Dir = (Aim - Eye).GetSafeNormal();
		FHitResult H1, H2;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBloodTestWound), false);
		if (!Body->LineTraceComponent(H1, Eye, Aim + Dir * 200.0, Q))
		{
			UE_LOG(LogBRBloodC, Display, TEXT("br.blood.TestWound: the shot from %s misses the body (physics asset?)"), *Eye.ToCompactString());
			return;
		}
		const bool bExitHit = Body->LineTraceComponent(H2, H1.ImpactPoint + Dir * 200.0, H1.ImpactPoint, Q);
		FBRWoundEvent Wd;
		Wd.Id = T->NextWoundId++;
		Wd.Time = W->GetTimeSeconds();
		Wd.Weapon = FName(Cc->Id);
		Wd.EntryWorld = H1.ImpactPoint;
		Wd.EntryNormal = H1.ImpactNormal;
		Wd.DirWorld = Dir;
		Wd.EntryBone = H1.BoneName != NAME_None ? H1.BoneName : Bone;
		Wd.EntryRefPose = T->WorldToRefPose(Wd.EntryBone, Wd.EntryWorld);
		Wd.bExit = bBoth && bExitHit;
		if (Wd.bExit)
		{
			Wd.ExitWorld = H2.ImpactPoint;
			Wd.ExitNormal = H2.ImpactNormal;
			Wd.ExitBone = H2.BoneName != NAME_None ? H2.BoneName : Wd.EntryBone;
			Wd.ExitRefPose = T->WorldToRefPose(Wd.ExitBone, Wd.ExitWorld);
		}
		Wd.ImpactSpeedMs = Cc->V;
		Wd.ExitSpeedMs = Wd.bExit ? Cc->VExit : 0.f;
		Wd.BulletMassKg = Cc->Mg * 1e-3f;
		Wd.BulletDiameterM = Cc->Dmm * 1e-3f;
		Wd.DepositedJ = 0.5f * Wd.BulletMassKg * (Wd.ImpactSpeedMs * Wd.ImpactSpeedMs - Wd.ExitSpeedMs * Wd.ExitSpeedMs);
		Wd.EntryWoundMm = Cc->Entry;
		Wd.ExitWoundMm = Wd.bExit ? Cc->Exit : 0.f;
		if (BleedArg != TEXT("none"))
		{
			FBRBleed B;
			B.Kind = BleedArg == TEXT("arterial") ? EBRBleedKind::Arterial : (BleedArg == TEXT("capillary") ? EBRBleedKind::Capillary : EBRBleedKind::Venous);
			B.Vessel = FName(*(TEXT("test_") + BleedArg));
			B.Target = EBRBleedTarget::External;
			// arterial: 2.5 mm side hole (sheep carotid calibration) ~ 4.9 mm2; venous: larger, low pressure
			B.HoleAreaMm2 = B.Kind == EBRBleedKind::Arterial ? 4.9f : (B.Kind == EBRBleedKind::Venous ? 12.f : 3.f);
			B.BaselineFlowMlMin = B.Kind == EBRBleedKind::Arterial ? 300.f : (B.Kind == EBRBleedKind::Venous ? 150.f : 15.f);
			B.Bone = Wd.bExit ? Wd.ExitBone : Wd.EntryBone;
			B.bAtExit = Wd.bExit;
			Wd.Bleeds.Add(B);
		}
		UBRBloodComponent* Bc = T->FindComponentByClass<UBRBloodComponent>();
		bool bHasVitals = false;
		for (UActorComponent* C : T->GetComponents())
		{
			bHasVitals |= C && C->GetClass()->GetName() == TEXT("BRVitalsComponent");
		}
		(void)bHasVitals;
		if (Bc)
		{
			Bc->bFakeVitals = true;   // W5: test wounds bleed through the fake leak model even on targets with real vitals (static close-ups of a bleeding wound)
		}
		UE_LOG(LogBRBloodC, Display, TEXT("br.blood.TestWound %s: %s %s entry %s (%s) exit %d %s, dep %.0f J, bleed %s, fake vitals %d"), *T->GetName(), Cc->Id, *Bone.ToString(),
		       *Wd.EntryWorld.ToCompactString(), *Wd.EntryBone.ToString(), Wd.bExit ? 1 : 0, *Wd.ExitBone.ToString(), Wd.DepositedJ, *BleedArg, Bc && Bc->bFakeVitals ? 1 : 0);
		T->PublishWound(Wd);
	}));

static FAutoConsoleCommandWithWorldAndArgs GBloodSeam(TEXT("br.blood.SeamTest"), TEXT("br.blood.SeamTest [targetIndex] [paintSplats]: mask continuity across UV seams (readback); paintSplats > 0 first paints that many 6 cm film splats at random surface points."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		const int32 Idx = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0;
		int32 I = 0;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (I++ == Idx)
			{
				if (UBRBloodComponent* C = It->FindComponentByClass<UBRBloodComponent>())
				{
					UE_LOG(LogBRBloodC, Display, TEXT("BRBLOOD %s"), *C->RunSeamTest(Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0));
				}
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBloodCanvasTest(TEXT("br.blood.CanvasTest"), TEXT("br.blood.CanvasTest [targetIndex]: splat material / canvas blend sanity check (readback)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		const int32 Idx = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0;
		int32 I = 0;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (I++ == Idx)
			{
				if (UBRBloodComponent* C = It->FindComponentByClass<UBRBloodComponent>())
				{
					UE_LOG(LogBRBloodC, Display, TEXT("BRBLOOD %s"), *C->RunCanvasTest());
				}
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBloodSplatBench(TEXT("br.blood.SplatBench"), TEXT("br.blood.SplatBench [n] [targetIndex]: capsule splat cost on the body masks."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		const int32 N = Args.Num() > 0 ? FMath::Max(1, FCString::Atoi(*Args[0])) : 50;
		const int32 Idx = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0;
		int32 I = 0;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (I++ == Idx)
			{
				if (UBRBloodComponent* C = It->FindComponentByClass<UBRBloodComponent>())
				{
					UE_LOG(LogBRBloodC, Display, TEXT("BRBLOOD %s"), *C->RunSplatBench(N));
				}
			}
		}
	}));
