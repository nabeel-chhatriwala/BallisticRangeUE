// W9 MHGORE: BLOOD on a MetaHuman head (UBRMHFaceComponent, W9 MHRIG). Part of UBRBloodComponent (BRBloodComponent.h).
//
// The face is one more mask set ("mhskin"): its own UV0 atlas (the MetaHuman head UV), its own WoundMask / BloodMask
// render targets bound on MHRIG's skin dynamic instances (every LOD slot), and a bind-pose position map baked from the
// face's LOD0 skin IN THE BODY'S REFERENCE COMPONENT SPACE: MHRIG drives each face bone as FaceCS = FaceRef * Align *
// inv(BodyRef) * BodyCS, so a face vertex v (face reference pose) sits at Align(v) when the body is in its reference pose.
// Every existing reference-pose path of BLOOD (WorldToRefPose / RefPoseToWorld of the body's bones, capsule splats,
// rivulet walks, drip mirror, stump splats) therefore works on the face unchanged. The face's FACIAL_* joints map to their
// nearest body ancestor (head) for gravity / drips.
// Extra (this file): skin snapping and rivulets prefer the face where it is; runs that leave the bottom of the face's neck
// continue down the body; the hidden MakeHuman head section is no longer painted (no extra per-hit cost); the face gets
// BR_LastWoundT / BR_FaceBleed for the drying layer of MF_BRMH_FaceLayers.
// Inactive face (no entry, disabled, hidden): nothing here runs and BLOOD is exactly the old path.
#include "Human/BRBloodComponent.h"

#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRBloodMask.h"
#include "Human/BRBloodSubsystem.h"
#include "Human/BRGoreMH.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRMHFaceComponent.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBloodMH, Log, All);

namespace BRBloodMHImpl
{
	/** Face ref CS -> body ref CS from the head bone's current poses (exact for MHRIG's mapping of the shared chain). */
	bool AlignFromPose(const USkeletalMeshComponent* Face, const USkeletalMeshComponent* Body, FTransform& Out)
	{
		const USkinnedAsset* Fa = Face ? Face->GetSkinnedAsset() : nullptr;
		const USkinnedAsset* Ba = Body ? Body->GetSkinnedAsset() : nullptr;
		if (!Fa || !Ba || Face->GetComponentSpaceTransforms().Num() == 0 || Body->GetComponentSpaceTransforms().Num() == 0)
		{
			return false;
		}
		const int32 Fh = Face->GetBoneIndex(TEXT("head")), Bh = Body->GetBoneIndex(TEXT("head"));
		if (Fh == INDEX_NONE || Bh == INDEX_NONE)
		{
			return false;
		}
		const FTransform FaceRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(Fa->GetRefSkeleton(), Fh);
		const FTransform BodyRef = FAnimationRuntime::GetComponentSpaceTransformRefPose(Ba->GetRefSkeleton(), Bh);
		Out = FaceRef.Inverse() * Face->GetBoneTransform(Fh) * Body->GetBoneTransform(Bh).Inverse() * BodyRef;
		Out.NormalizeRotation();
		return true;
	}

	bool IsSkinSlot(const USkeletalMeshComponent* Face, int32 Slot, const TArray<TWeakObjectPtr<UMaterialInstanceDynamic>>& Mids)
	{
		const UMaterialInterface* M = Face ? Face->GetMaterial(Slot) : nullptr;
		for (const TWeakObjectPtr<UMaterialInstanceDynamic>& W : Mids)
		{
			if (W.IsValid() && W.Get() == M)
			{
				return true;
			}
		}
		return false;
	}
	ABRHumanTarget* PickTarget(UWorld* W, const FString& Sel);

	/** mh_skin.json "tuning" (MHGORE's tunables; the file is MHGORE's), re-read at most once a second. */
	TSharedPtr<FJsonObject> Tuning()
	{
		static TSharedPtr<FJsonObject> Cached;
		static double NextT = 0.0;
		const double Now = FPlatformTime::Seconds();
		if (!Cached.IsValid() || Now >= NextT)
		{
			NextT = Now + 1.0;
			FString Txt;
			TSharedPtr<FJsonObject> Root;
			if (FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectConfigDir() / TEXT("BRData/Human/mh_skin.json"))) &&
			    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) && Root.IsValid())
			{
				const TSharedPtr<FJsonObject>* Tu = nullptr;
				Cached = Root->TryGetObjectField(TEXT("tuning"), Tu) && Tu ? *Tu : MakeShared<FJsonObject>();
			}
			else if (!Cached.IsValid())
			{
				Cached = MakeShared<FJsonObject>();
			}
		}
		return Cached;
	}
	uint64 GLastBindFrame = 0;
}

void UBRBloodComponent::HookMH()
{
	AActor* Owner = GetOwner();
	UBRMHFaceComponent* F = Owner ? Owner->FindComponentByClass<UBRMHFaceComponent>() : nullptr;
	if (!F)
	{
		return;
	}
	MHComp = F;
	MHReadyHandle = F->OnReady.AddUObject(this, &UBRBloodComponent::HandleMHReady);
	if (F->IsActive())
	{
		HandleMHReady(F);
	}
}

void UBRBloodComponent::HandleMHReady(UBRMHFaceComponent* F)
{
	// the face's pose is evaluated a frame or two after it attaches: the alignment is read from poses in TickMH
	if (F && F->IsActive() && F->GetFaceMesh())
	{
		MHComp = F;
		MHWaitFrames = 2;
		UE_LOG(LogBRBloodMH, Log, TEXT("BRBLOOD MH %s: face ready (%s), binding after its first pose"), *GetOwner()->GetName(), *GetNameSafe(F->GetFaceMesh()->GetSkinnedAsset()));
	}
}

void UBRBloodComponent::BindMHFace(USkeletalMeshComponent* Face, const TArray<UMaterialInstanceDynamic*>& SkinMids, const FTransform& AlignCS)
{
	const double T0 = FPlatformTime::Seconds();
	ABRHumanTarget* T = Target();
	if (!Face || !Face->GetSkinnedAsset() || !T || !T->GetBody())
	{
		return;
	}
	if (!bSetsInit)
	{
		InitSets();
	}
	MHFace = Face;
	MHAlign = AlignCS;
	MHMids.Reset();
	for (UMaterialInstanceDynamic* M : SkinMids)
	{
		if (M)
		{
			MHMids.Add(M);
		}
	}
	MHSlots.Reset();
	for (int32 I = 0; I < Face->GetNumMaterials(); ++I)
	{
		if (BRBloodMHImpl::IsSkinSlot(Face, I, MHMids))
		{
			MHSlots.Add(I);
		}
	}
	if (Sets.IsValidIndex(MHSet))
	{
		Sets.RemoveAt(MHSet);   // re-bind (new face / align): the set is rebuilt (it is always the last one)
		MHSet = INDEX_NONE;
	}
	AddMHSet();
	MHBindMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
	UE_LOG(LogBRBloodMH, Log, TEXT("BRBLOOD MH %s: bound face %s, %d skin slots, %d MIDs, align T(%s) R(%s), set %d, %.2f ms"), *T->GetName(),
	       *GetNameSafe(Face->GetSkinnedAsset()), MHSlots.Num(), MHMids.Num(), *AlignCS.GetTranslation().ToCompactString(), *AlignCS.Rotator().ToCompactString(), MHSet, MHBindMs);
}

void UBRBloodComponent::RebindMHMids(const TArray<UMaterialInstanceDynamic*>& SkinMids)
{
	MHMids.Reset();
	for (UMaterialInstanceDynamic* M : SkinMids)
	{
		if (M)
		{
			MHMids.Add(M);
		}
	}
	if (!Sets.IsValidIndex(MHSet))
	{
		return;
	}
	FMaskSet& S = Sets[MHSet];
	S.Mids.Reset();
	for (const TWeakObjectPtr<UMaterialInstanceDynamic>& W : MHMids)
	{
		if (UMaterialInstanceDynamic* M = W.Get())
		{
			S.Mids.Add(M);
			Keep.AddUnique(M);
			if (S.bAllocated)
			{
				M->SetTextureParameterValue(TEXT("WoundMask"), S.Wound.Get());
				M->SetTextureParameterValue(TEXT("BloodMask"), S.Blood.Get());
				if (UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this))
				{
					M->SetScalarParameterValue(TEXT("BloodT0"), static_cast<float>(Sub->BloodTime()));
				}
			}
		}
	}
	bMHLastWoundDirty = true;
	MHLastBleed = -1.f;
}

void UBRBloodComponent::AddMHSet()
{
	ABRHumanTarget* T = Target();
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	USkeletalMeshComponent* Face = MHFace.Get();
	if (!T || !Sub || !Face || !T->GetBody() || MHSlots.Num() == 0)
	{
		return;
	}
	const int32 Existing = Sets.IndexOfByPredicate([](const FMaskSet& X) { return X.Atlas == FName(TEXT("mhskin")); });
	if (Existing != INDEX_NONE)
	{
		MHSet = Existing;
		return;
	}
	FMaskSet N;
	N.Atlas = TEXT("mhskin");
	N.bCloth = false;
	N.Res = static_cast<int32>(BRData::Num(BRBloodMHImpl::Tuning(), TEXT("blood.maskRes"), 1024));
	for (int32 Slot : MHSlots)
	{
		N.Slots.Add({Face, Slot});
	}
	for (const TWeakObjectPtr<UMaterialInstanceDynamic>& W : MHMids)
	{
		if (UMaterialInstanceDynamic* M = W.Get())
		{
			N.Mids.Add(M);
			Keep.AddUnique(M);
			M->SetScalarParameterValue(TEXT("Wetness"), 0.f);
			M->SetScalarParameterValue(TEXT("IsCloth"), 0.f);
		}
	}
	BRBlood::FBakeInput In;
	In.Mesh = Face->GetSkinnedAsset();
	In.Slots = MHSlots;
	In.bRefXform = true;
	In.RefXform = MHAlign;
	In.Lod = BRGoreMH::PickLOD(Cast<USkeletalMesh>(Face->GetSkinnedAsset()), static_cast<int32>(BRData::Num(BRBloodMHImpl::Tuning(), TEXT("blood.posMapMinVerts"), 15000)));
	const FReferenceSkeleton& BodyRef = T->GetBody()->GetSkinnedAsset()->GetRefSkeleton();
	for (int32 I = 0; I < BodyRef.GetNum(); ++I)
	{
		In.BodyBones.Add(BodyRef.GetBoneName(I));
	}
	// W11 BLOOD: the align comes from the face's first pose and differs by float noise between spawns of the same person
	// ("-0.00" vs "0.00" in the key): every respawn baked a new 1024^2 position map (CPU + GPU ~16 MB each, never freed) and
	// hitched on the texture name. Quantised (1 mm, 0.5 deg; -0 folded) the key is stable per variant and the bake is shared.
	auto Q = [](double V, double Step) { const double R = FMath::RoundToDouble(V / Step) * Step; return FMath::IsNearlyZero(R) ? 0.0 : R; };
	const FVector At0 = MHAlign.GetTranslation();
	const FRotator Ar0 = MHAlign.Rotator();
	const FVector At(Q(At0.X, 0.1), Q(At0.Y, 0.1), Q(At0.Z, 0.1));
	const FRotator Ar(Q(Ar0.Pitch, 0.5), Q(Ar0.Yaw, 0.5), Q(Ar0.Roll, 0.5));
	N.Key = FString::Printf(TEXT("mhskin|%s:%s|lod %d|body:%s|align %.2f,%.2f,%.2f %.1f,%.1f,%.1f"), *GetPathNameSafe(In.Mesh), *FString::JoinBy(MHSlots, TEXT(","), [](int32 X) { return FString::FromInt(X); }),
	                        In.Lod, *GetPathNameSafe(T->GetBody()->GetSkinnedAsset()), At.X, At.Y, At.Z, Ar.Pitch, Ar.Yaw, Ar.Roll);
	UTexture2D* Tex = nullptr;
	Sub->GetPosMap({In}, N.Key, N.Map, Tex, static_cast<int32>(BRData::Num(BRBloodMHImpl::Tuning(), TEXT("blood.posMapRes"), 1024)));
	N.PosTex = Tex;
	MHSet = Sets.Add(N);
	// the MakeHuman head section the face replaces (set 0 input): no longer painted / walked while the face shows
	MHSkipSet0.Reset();
	const USkeletalMeshComponent* Old = MHComp.IsValid() ? MHComp->GetReplacedHead() : T->FindSection(TEXT("head"));
	if (Old && Old->GetSkinnedAsset() && Sets.Num() > 0 && Sets[0].Map.IsValid())
	{
		const FString On = Old->GetSkinnedAsset()->GetName();
		for (const FString& Nm : Sets[0].Map->InputNames)
		{
			MHSkipSet0.Add(Nm == On);
		}
	}
	UE_LOG(LogBRBloodMH, Log, TEXT("BRBLOOD MH %s: face mask set %d (%d^2, %d slots, %d MIDs), posmap %s; old head %s skipped in set 0 (%d inputs)"), *T->GetName(), MHSet, N.Res,
	       N.Slots.Num(), N.Mids.Num(), N.Map.IsValid() ? TEXT("baking") : TEXT("NONE"), *GetNameSafe(Old ? Old->GetSkinnedAsset() : nullptr), MHSkipSet0.Num());
}

int32 UBRBloodComponent::MHSnapSet(int32 Si0, const FVector3f& Ref, float MaxCm) const
{
	if (!Sets.IsValidIndex(MHSet) || !Sets[MHSet].Map.IsValid() || !Sets[MHSet].Map->bReady.load())
	{
		return Si0;
	}
	if (MHComp.IsValid() && (!MHComp->IsActive() || MHComp->IsHeadHidden()))
	{
		return Si0;
	}
	float D = 0.f;
	return Sets[MHSet].Map->NearestVertex(Ref, MaxCm, &D) != INDEX_NONE ? MHSet : Si0;
}

int32 UBRBloodComponent::MHFlowSet(int32 Si0, FVector3f& InOutRef, float MaxCm) const
{
	// the physics-asset hit point sits a few cm off the face (the head body is a sphere / capsule): the opening goes onto
	// the face's surface, its run starts there
	if (MHSnapSet(Si0, InOutRef, MaxCm) != MHSet)
	{
		return Si0;
	}
	const BRBlood::FPosMap& M = *Sets[MHSet].Map;
	float D = 0.f;
	const int32 V = M.NearestVertex(InOutRef, MaxCm, &D);
	if (V == INDEX_NONE)
	{
		return Si0;
	}
	InOutRef = M.Verts[V];
	return MHSet;
}

const TArray<bool>* UBRBloodComponent::MHSkipInputs(int32 SetIdx) const
{
	if (SetIdx != 0 || MHSet == INDEX_NONE || MHSkipSet0.Num() == 0 || !MHFace.IsValid())
	{
		return nullptr;
	}
	if (MHComp.IsValid() && !MHComp->IsActive())
	{
		return nullptr;   // MetaHuman switched off (br.mh.Enable 0): the old head shows again
	}
	return &MHSkipSet0;
}

void UBRBloodComponent::MHWalkOn(FSite& S, TArray<FVector3f>& Path, float LenLeft)
{
	MHWalkBone = NAME_None;
	if (Path.Num() == 0 || LenLeft < 1.f || !Sets.IsValidIndex(0) || !Sets[0].Map.IsValid() || !Sets[0].Map->bReady.load())
	{
		return;
	}
	const BRBlood::FPosMap& M = *Sets[0].Map;
	UBRBloodSubsystem* Sub = UBRBloodSubsystem::Get(this);
	const float Step = static_cast<float>(Sub ? Sub->Num(TEXT("bleeding.venous.stepCm"), 1.0) : 1.0);
	const TArray<bool>* Gone = GoneFor(Sets[0]);
	static const TArray<bool> NoSkip;
	const TArray<bool>& Skip = MHSkipSet0.Num() > 0 ? MHSkipSet0 : NoSkip;
	// the face's neck ends at the collar seam: the run goes on where the body's skin is (a little below / around)
	FVector3f From = Path.Last();
	float D = 0.f;
	int32 V = M.NearestVertexSkip(From, 4.f, Skip, &D, Gone);
	if (V == INDEX_NONE)
	{
		return;
	}
	float Len = 0.f;
	int32 Stalls = 0;
	TMap<int32, FVector3f> GCache;
	Path.Add(M.Verts[V]);
	while (Len < LenLeft)
	{
		const FVector3f N = M.Normals[V].GetSafeNormal();
		const int32 Bi = M.VertBone.IsValidIndex(V) ? M.VertBone[V] : -1;
		const FVector3f* Gc = GCache.Find(Bi);
		const FVector3f Gr = Gc ? *Gc : GCache.Add(Bi, GravityRef(M.BoneNames.IsValidIndex(Bi) ? M.BoneNames[Bi] : S.Bone));
		if (FVector3f::DotProduct(N, Gr) > 0.6f)
		{
			break;
		}
		FVector3f Tan = Gr - N * FVector3f::DotProduct(Gr, N);
		if (Tan.Size() < 0.2f)
		{
			break;
		}
		Tan.Normalize();
		const int32 V2 = M.NearestVertexSkip(M.Verts[V] + Tan * Step, Step * 2.5f, Skip, &D, Gone);
		if (V2 == INDEX_NONE)
		{
			break;
		}
		const float Drop = FVector3f::DotProduct(M.Verts[V2] - M.Verts[V], Gr);
		if (V2 == V || Drop < 0.02f * Step)
		{
			if (++Stalls > 2)
			{
				break;
			}
			const int32 V3 = M.NearestVertexSkip(M.Verts[V] + Tan * (Step * 2.f), Step * 3.f, Skip, nullptr, Gone);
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
	const int32 Bb = M.VertBone.IsValidIndex(V) ? M.VertBone[V] : -1;
	MHWalkBone = M.BoneNames.IsValidIndex(Bb) ? M.BoneNames[Bb] : NAME_None;
}

void UBRBloodComponent::TickMH(float Dt)
{
	// per-hit cost bookkeeping (every human, MetaHuman or not): the previous frame's mask flush, each OnWound handler
	if (FlushMs > 0.f)
	{
		PerfFlushSum += FlushMs;
		++PerfFlushFrames;
	}
	if (LastWoundMs != PerfLastWound)
	{
		PerfLastWound = LastWoundMs;
		PerfWoundSum += LastWoundMs;
		++PerfWoundN;
	}
	ABRHumanTarget* T = Target();
	if (!T)
	{
		return;
	}
	UBRMHFaceComponent* F = MHComp.Get();
	if (!F && GetWorld() && GetWorld()->GetTimeSeconds() >= MHHookNextT)
	{
		// the face component may be created after BLOOD (human.json order): look again once a second
		MHHookNextT = GetWorld()->GetTimeSeconds() + 1.0;
		HookMH();
		F = MHComp.Get();
	}
	// late / pending binding: wait for the face's first evaluated pose, then read the alignment from it
	if (F && F->IsActive() && F->GetFaceMesh() && (!MHFace.IsValid() || MHFace.Get() != F->GetFaceMesh()))
	{
		if (MHWaitFrames > 0)
		{
			--MHWaitFrames;
			return;
		}
		// MHRIG's alignment (face ref CS -> body ref CS) is exact; the pose-derived one is the check / fallback
		FTransform A = F->GetAlignCS(), Ap;
		const bool bPose = BRBloodMHImpl::AlignFromPose(F->GetFaceMesh(), T->GetBody(), Ap);
		if (A.Equals(FTransform::Identity) && bPose)
		{
			A = Ap;
		}
		if (bPose)
		{
			UE_LOG(LogBRBloodMH, Log, TEXT("BRBLOOD MH %s: align MHRIG T(%s) vs pose T(%s) R(%s): diff %.2f cm"), *T->GetName(), *A.GetTranslation().ToCompactString(),
			       *Ap.GetTranslation().ToCompactString(), *Ap.Rotator().ToCompactString(), FVector::Dist(A.GetTranslation(), Ap.GetTranslation()));
		}
		TArray<UMaterialInstanceDynamic*> Mids;
		F->GetMaterials(EBRMHMat::Skin, Mids);
		if (Mids.Num() == 0)
		{
			MHWaitFrames = 10;
			return;
		}
		if (BRBloodMHImpl::GLastBindFrame == GFrameCounter)
		{
			return;   // another human bound its face this frame: one bind per frame (no spawn hitch when 6 faces appear together)
		}
		BRBloodMHImpl::GLastBindFrame = GFrameCounter;
		BindMHFace(F->GetFaceMesh(), Mids, A);
		return;
	}
	if (!Sets.IsValidIndex(MHSet))
	{
		return;
	}
	if (MHOrifices.Num() > 0 && GetWorld())
	{
		const double Now = GetWorld()->GetTimeSeconds();
		for (int32 I = MHOrifices.Num() - 1; I >= 0; --I)
		{
			if (Now >= MHOrifices[I].T)
			{
				const FMHOrifice O = MHOrifices[I];
				MHOrifices.RemoveAt(I);
				MHRunOrifice(O);
			}
		}
	}
	MHParamT += Dt;
	if (MHParamT < 0.25f)
	{
		return;
	}
	MHParamT = 0.f;
	// MHRIG may re-create its dynamic instances (LOD / A-B switch): the masks follow
	if (F && F->IsActive())
	{
		TArray<UMaterialInstanceDynamic*> Mids;
		F->GetMaterials(EBRMHMat::Skin, Mids);
		bool bSame = Mids.Num() == MHMids.Num();
		for (int32 I = 0; bSame && I < Mids.Num(); ++I)
		{
			bSame = MHMids[I].Get() == Mids[I];
		}
		if (!bSame && Mids.Num() > 0)
		{
			RebindMHMids(Mids);
		}
	}
	FMaskSet& S = Sets[MHSet];
	if (!S.bAllocated)
	{
		return;
	}
	float Q = 0.f;
	for (const FSite& Si : Sites)
	{
		if (Si.FlowSet == MHSet)
		{
			Q += static_cast<float>(Si.QMlMin);
		}
	}
	// an actively bleeding face keeps its wound blood wet (MF_BRMH_FaceLayers drying layer); 3 mL/min ~ a steady ooze
	const float Bleed = FMath::Clamp(Q / 3.f, 0.f, 1.f);
	const bool bBleed = FMath::Abs(Bleed - MHLastBleed) > 0.02f;
	for (UMaterialInstanceDynamic* M : S.Mids)
	{
		if (!M)
		{
			continue;
		}
		if (bMHLastWoundDirty && MHLastWoundT >= 0.0)
		{
			M->SetScalarParameterValue(TEXT("BR_LastWoundT"), static_cast<float>(MHLastWoundT));
		}
		if (bBleed)
		{
			M->SetScalarParameterValue(TEXT("BR_FaceBleed"), Bleed);
		}
	}
	bMHLastWoundDirty = false;
	if (bBleed)
	{
		MHLastBleed = Bleed;
	}
}

FString UBRBloodComponent::DescribeMH() const
{
	if (!Sets.IsValidIndex(MHSet))
	{
		return MHComp.IsValid() ? FString::Printf(TEXT(" | MH face: %s, not bound"), MHComp->IsActive() ? TEXT("active") : TEXT("inactive")) : FString();
	}
	const FMaskSet& S = Sets[MHSet];
	int32 Sites0 = 0;
	FString SiteInfo;
	for (const FSite& Si : Sites)
	{
		Sites0 += Si.FlowSet == MHSet ? 1 : 0;
		SiteInfo += FString::Printf(TEXT(" [site %s set %d path %d film %.2f/%.2f mL q %.1f]"), *Si.Bone.ToString(), Si.FlowSet, Si.Path.Num(), Si.FilmMl, Si.FilmCap, Si.QMlMin);
	}
	return FString::Printf(TEXT(" | MH face set %d: %s, %d slots / %d MIDs, posmap %s (%d tris, overlap %d tx, cover %d), rt %s, splats %d, texels %d, sites %d, hits %d, bleed %.2f, skip-old-head %d, bind %.2f ms"),
	                       MHSet, *GetNameSafe(MHFace.IsValid() ? MHFace->GetSkinnedAsset() : nullptr), S.Slots.Num(), S.Mids.Num(),
	                       S.Map.IsValid() ? (S.Map->bReady.load() ? TEXT("ready") : TEXT("baking")) : TEXT("none"), S.Map.IsValid() ? S.Map->Tris.Num() / 3 : 0,
	                       S.Map.IsValid() ? S.Map->OverlapTexels : 0, S.Map.IsValid() ? S.Map->Covered : 0, S.bAllocated ? TEXT("yes") : TEXT("no"), S.Splats, S.Texels, Sites0,
	                       MHHits, MHLastBleed, MHSkipSet0.Num(), MHBindMs) + SiteInfo;
}

// ─── tests ──────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRBloodMHImpl
{
	ABRHumanTarget* NthTarget(UWorld* W, int32 Idx)
	{
		int32 I = 0;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (I++ == Idx)
			{
				return *It;
			}
		}
		return nullptr;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GBloodMHInfo(TEXT("br.mhgore.BloodInfo"), TEXT("br.mhgore.BloodInfo [targetIndex]: BLOOD's MetaHuman face binding (mask set, position map, splats)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		ABRHumanTarget* T = W ? BRBloodMHImpl::NthTarget(W, Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0) : nullptr;
		if (W && Args.Num() > 0 && Args[0].StartsWith(TEXT("at:")))
		{
			T = BRBloodMHImpl::PickTarget(W, Args[0]);
		}
		UBRBloodComponent* B = T ? T->FindComponentByClass<UBRBloodComponent>() : nullptr;
		UE_LOG(LogBRBloodMH, Display, TEXT("BRMHGORE blood %s:%s"), T ? *T->GetName() : TEXT("?"), B ? *B->DescribeMH() : TEXT(" no blood component"));
	}));

namespace BRBloodMHImpl
{
	ABRHumanTarget* PickTarget(UWorld* W, const FString& Sel);
}

// br.mhgore.TestFace: a MetaHuman face on a BR human WITHOUT MHRIG's component (tests of BLOOD / GORE on the face while the
// real component is not live): the face mesh (default: the engine archetype) rigidly on the body's head bone, its reference
// head moved onto the body's (translation + yaw from the eye joints), mh_skin.json materials, the old head hidden, BLOOD bound.
// The component is tagged "BRMHTestFace" (GORE / SLICE find it when UBRMHFaceComponent is inactive).
static FAutoConsoleCommandWithWorldAndArgs GBloodMHTestFace(TEXT("br.mhgore.TestFace"),
	TEXT("br.mhgore.TestFace [targetIndex|all] [facePath] [up=cm] [fwd=cm]: tests only - a MetaHuman face rigid on a BR human's head bone (no MHRIG), BR face materials (mh_skin.json default), BLOOD bound."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		if (!W)
		{
			return;
		}
		FString FacePath = TEXT("/MetaHumanCharacter/Face/SKM_Face.SKM_Face");
		float UpCm = 0.f, FwdCm = 0.f;
		TArray<ABRHumanTarget*> Targets;
		for (const FString& A : Args)
		{
			if (A.StartsWith(TEXT("up=")))
			{
				UpCm = FCString::Atof(*A.Mid(3));
			}
			else if (A.StartsWith(TEXT("fwd=")))
			{
				FwdCm = FCString::Atof(*A.Mid(4));
			}
			else if (A.StartsWith(TEXT("/")))
			{
				FacePath = A.Contains(TEXT(".")) ? A : A + TEXT(".") + FPaths::GetBaseFilename(A);
			}
			else if (A == TEXT("all"))
			{
				for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
				{
					Targets.Add(*It);
				}
			}
			else if (ABRHumanTarget* T = BRBloodMHImpl::PickTarget(W, A))
			{
				Targets.Add(T);
			}
		}
		if (Targets.Num() == 0)
		{
			if (ABRHumanTarget* T = BRBloodMHImpl::NthTarget(W, 0))
			{
				Targets.Add(T);
			}
		}
		USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *FacePath);
		if (!Mesh)
		{
			UE_LOG(LogBRBloodMH, Display, TEXT("br.mhgore.TestFace: no face %s"), *FacePath);
			return;
		}
		// mh_skin.json: slot -> BR material instance (the entry whose "face" is this mesh, else "default")
		TMap<FName, FString> SlotMats;
		{
			FString Txt;
			TSharedPtr<FJsonObject> Root;
			if (FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectConfigDir() / TEXT("BRData/Human/mh_skin.json"))) &&
			    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) && Root.IsValid())
			{
				auto Take = [&](const TSharedPtr<FJsonObject>& E) {
					const TSharedPtr<FJsonObject>* Mo = nullptr;
					if (E.IsValid() && E->TryGetObjectField(TEXT("materials"), Mo) && Mo)
					{
						for (const auto& KV : (*Mo)->Values)
						{
							SlotMats.Add(FName(*FString(*KV.Key)), KV.Value->AsString());
						}
					}
				};
				const TSharedPtr<FJsonObject>* Vs = nullptr;
				if (Root->TryGetObjectField(TEXT("variants"), Vs) && Vs)
				{
					for (const auto& KV : (*Vs)->Values)
					{
						const TSharedPtr<FJsonObject> E = KV.Value->AsObject();
						FString Fp;
						if (E.IsValid() && E->TryGetStringField(TEXT("face"), Fp) && FacePath.StartsWith(Fp))
						{
							Take(E);
						}
					}
				}
				const TSharedPtr<FJsonObject>* D = nullptr;
				if (SlotMats.Num() == 0 && Root->TryGetObjectField(TEXT("default"), D) && D)
				{
					Take(*D);
				}
			}
		}
		for (ABRHumanTarget* T : Targets)
		{
			USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
			if (!Body || !Body->GetSkinnedAsset())
			{
				continue;
			}
			for (UActorComponent* C : T->GetComponents())
			{
				if (C && C->ComponentHasTag(TEXT("BRMHTestFace")))
				{
					C->DestroyComponent();
				}
			}
			const FReferenceSkeleton& Fr = Mesh->GetRefSkeleton();
			const FReferenceSkeleton& Br = Body->GetSkinnedAsset()->GetRefSkeleton();
			const int32 Fh = Fr.FindBoneIndex(TEXT("head")), Bh = Br.FindBoneIndex(TEXT("head"));
			if (Fh == INDEX_NONE || Bh == INDEX_NONE)
			{
				UE_LOG(LogBRBloodMH, Display, TEXT("br.mhgore.TestFace: no head bone"));
				continue;
			}
			const FTransform FaceHead = FAnimationRuntime::GetComponentSpaceTransformRefPose(Fr, Fh);
			const FTransform BodyHead = FAnimationRuntime::GetComponentSpaceTransformRefPose(Br, Bh);
			// face forward from its eye joints (MetaHuman: FACIAL_L_Eye / FACIAL_R_Eye); the BR body faces +Y in mesh space
			FVector Fwd = FVector(0, 1, 0);
			const int32 El = Fr.FindBoneIndex(TEXT("FACIAL_L_Eye")), Er = Fr.FindBoneIndex(TEXT("FACIAL_R_Eye"));
			if (El != INDEX_NONE && Er != INDEX_NONE)
			{
				const FVector Ec = (FAnimationRuntime::GetComponentSpaceTransformRefPose(Fr, El).GetLocation() + FAnimationRuntime::GetComponentSpaceTransformRefPose(Fr, Er).GetLocation()) * 0.5;
				Fwd = (Ec - FaceHead.GetLocation()) * FVector(1, 1, 0);
				Fwd.Normalize();
			}
			const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(Fwd.Y, Fwd.X)) - 90.f;   // rotate the face so it looks along +Y
			const FQuat Q = FQuat(FVector::UpVector, FMath::DegreesToRadians(-Yaw));
			FTransform Align(Q);
			Align.SetTranslation(BodyHead.GetLocation() - Q.RotateVector(FaceHead.GetLocation()) + FVector(0, FwdCm, UpCm));
			const FTransform Rel = Align * BodyHead.Inverse();   // face component relative to the body's head bone
			USkeletalMeshComponent* F = NewObject<USkeletalMeshComponent>(T, TEXT("MHTestFace"));
			F->ComponentTags.Add(TEXT("BRMHTestFace"));
			F->SetSkeletalMesh(Mesh);
			F->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			F->bReceivesDecals = false;
			F->SetupAttachment(Body, TEXT("head"));
			F->SetRelativeTransform(Rel);
			TArray<UMaterialInstanceDynamic*> Skin;
			for (int32 I = 0; I < F->GetNumMaterials(); ++I)
			{
				const FName Slot = Mesh->GetMaterials().IsValidIndex(I) ? Mesh->GetMaterials()[I].MaterialSlotName : NAME_None;
				const FString* P = SlotMats.Find(Slot);
				UMaterialInterface* Mi = P ? LoadObject<UMaterialInterface>(nullptr, *(P->Contains(TEXT(".")) ? *P : *P + TEXT(".") + FPaths::GetBaseFilename(*P))) : nullptr;
				if (!Mi)
				{
					continue;
				}
				UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Mi, F);
				F->SetMaterial(I, Mid);
				if (Slot.ToString().StartsWith(TEXT("head")))
				{
					Skin.Add(Mid);
				}
			}
			F->RegisterComponent();
			T->AddInstanceComponent(F);
			if (USkeletalMeshComponent* Old = T->FindSection(TEXT("head")))
			{
				Old->SetVisibility(false);
			}
			if (UBRBloodComponent* B = T->FindComponentByClass<UBRBloodComponent>())
			{
				FTransform A;
				if (!BRBloodMHImpl::AlignFromPose(F, Body, A))
				{
					A = Align;
				}
				B->BindMHFace(F, Skin, A);
			}
			UE_LOG(LogBRBloodMH, Display, TEXT("br.mhgore.TestFace %s: %s on head, %d BR slot materials (%d skin), face yaw %.1f, align T(%s)"), *T->GetName(), *Mesh->GetName(),
			       SlotMats.Num(), Skin.Num(), Yaw, *Align.GetTranslation().ToCompactString());
		}
	}));

namespace BRBloodMHImpl
{
	/** "at:x,y" (nearest human to that floor point) or an index. */
	ABRHumanTarget* PickTarget(UWorld* W, const FString& Sel)
	{
		if (Sel.StartsWith(TEXT("at:")))
		{
			TArray<FString> P;
			Sel.Mid(3).ParseIntoArray(P, TEXT(","));
			const FVector2D At(P.Num() > 0 ? FCString::Atof(*P[0]) : 0.0, P.Num() > 1 ? FCString::Atof(*P[1]) : 0.0);
			ABRHumanTarget* Best = nullptr;
			double Bd = 1e18;
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
			{
				const double D = FVector2D::DistSquared(FVector2D(It->GetActorLocation()), At);
				if (D < Bd)
				{
					Bd = D;
					Best = *It;
				}
			}
			return Best;
		}
		return NthTarget(W, FCString::Atoi(*Sel));
	}
}

// br.mhgore.Wound: a fabricated bullet wound (like br.blood.TestWound) shot from a chosen side of the target at a chosen
// point (bone + offset in the actor's right / forward / up frame), fake vitals (the body keeps standing for close-ups).
static FAutoConsoleCommandWithWorldAndArgs GBloodMHWound(TEXT("br.mhgore.Wound"),
	TEXT("br.mhgore.Wound <at:x,y|index> <bone> <p17|ar15|m700|m82> [entry|both] [arterial|venous|capillary|none] [from=front|left|right|back|above] [off=r,f,u cm] [dist=cm]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		if (!W || Args.Num() < 3)
		{
			return;
		}
		ABRHumanTarget* T = BRBloodMHImpl::PickTarget(W, Args[0]);
		USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
		if (!Body)
		{
			return;
		}
		const FName Bone(*Args[1]);
		const FString Cal = Args[2].ToLower();
		bool bBoth = true;
		FString BleedArg = TEXT("venous"), From = TEXT("front");
		FVector Off = FVector::ZeroVector;
		double Dist = 300.0;
		for (int32 I = 3; I < Args.Num(); ++I)
		{
			const FString A = Args[I].ToLower();
			if (A == TEXT("entry")) bBoth = false;
			else if (A == TEXT("both")) bBoth = true;
			else if (A == TEXT("arterial") || A == TEXT("venous") || A == TEXT("capillary") || A == TEXT("none")) BleedArg = A;
			else if (A.StartsWith(TEXT("from="))) From = A.Mid(5);
			else if (A.StartsWith(TEXT("dist="))) Dist = FCString::Atof(*A.Mid(5));
			else if (A.StartsWith(TEXT("off=")))
			{
				TArray<FString> P;
				A.Mid(4).ParseIntoArray(P, TEXT(","));
				Off = FVector(P.Num() > 0 ? FCString::Atof(*P[0]) : 0.0, P.Num() > 1 ? FCString::Atof(*P[1]) : 0.0, P.Num() > 2 ? FCString::Atof(*P[2]) : 0.0);
			}
		}
		struct FCal { const TCHAR* Id; float V, Mg, Dmm, Entry, Exit, VExit; };
		static const FCal Cals[] = {{TEXT("p17"), 360, 7.45f, 9.0f, 6.f, 12.f, 240}, {TEXT("ar15"), 900, 4.0f, 5.7f, 5.5f, 20.f, 620},
		                            {TEXT("m700"), 790, 9.7f, 7.8f, 7.f, 22.f, 560}, {TEXT("m82"), 850, 42.f, 12.9f, 13.f, 40.f, 700}};
		const FCal* Cc = &Cals[0];
		for (const FCal& X : Cals)
		{
			if (Cal == X.Id) Cc = &X;
		}
		// the BR body faces +Y in mesh space; the person's right from the clavicles
		const FVector Fw = Body->GetComponentTransform().TransformVectorNoScale(FVector(0, 1, 0)).GetSafeNormal();
		const int32 Cr = Body->GetBoneIndex(TEXT("clavicle_r")), Cl = Body->GetBoneIndex(TEXT("clavicle_l"));
		const FVector Rt = (Cr != INDEX_NONE && Cl != INDEX_NONE) ? (Body->GetBoneLocation(TEXT("clavicle_r")) - Body->GetBoneLocation(TEXT("clavicle_l"))).GetSafeNormal()
		                                                         : T->GetActorRightVector();
		const FVector Up = FVector::UpVector;
		const int32 Bi = Body->GetBoneIndex(Bone);
		const FVector Aim = (Bi != INDEX_NONE ? Body->GetBoneLocation(Bone) : T->GetActorLocation() + FVector(0, 0, 160)) + Rt * Off.X + Fw * Off.Y + Up * Off.Z;
		FVector Dir = -Fw;
		if (From == TEXT("left")) Dir = Rt;
		else if (From == TEXT("right")) Dir = -Rt;
		else if (From == TEXT("back")) Dir = Fw;
		else if (From == TEXT("above")) Dir = -Up;
		const FVector Eye = Aim - Dir * Dist;
		FHitResult H1, H2;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBloodMHWound), false);
		if (!Body->LineTraceComponent(H1, Eye, Aim + Dir * 200.0, Q))
		{
			UE_LOG(LogBRBloodMH, Display, TEXT("br.mhgore.Wound: miss"));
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
			B.HoleAreaMm2 = B.Kind == EBRBleedKind::Arterial ? 4.9f : (B.Kind == EBRBleedKind::Venous ? 12.f : 3.f);
			B.BaselineFlowMlMin = B.Kind == EBRBleedKind::Arterial ? 300.f : (B.Kind == EBRBleedKind::Venous ? 150.f : 15.f);
			B.Bone = Wd.EntryBone;
			B.bAtExit = false;
			Wd.Bleeds.Add(B);
		}
		if (UBRBloodComponent* Bc = T->FindComponentByClass<UBRBloodComponent>())
		{
			Bc->bFakeVitals = true;
		}
		UE_LOG(LogBRBloodMH, Display, TEXT("br.mhgore.Wound %s: %s %s from %s entry %s (%s) exit %d %s (%s), dep %.0f J"), *T->GetName(), Cc->Id, *Bone.ToString(), *From,
		       *Wd.EntryWorld.ToCompactString(), *Wd.EntryBone.ToString(), Wd.bExit ? 1 : 0, *Wd.ExitBone.ToString(), *Wd.ExitWorld.ToCompactString(), Wd.DepositedJ);
		T->PublishWound(Wd);
	}));

// br.mhgore.Param: set a scalar parameter on a MetaHuman face's materials (MHRIG's component when active, else the test face).
static FAutoConsoleCommandWithWorldAndArgs GBloodMHParam(TEXT("br.mhgore.Param"),
	TEXT("br.mhgore.Param <at:x,y|index|all> <skin|eyes|all> <Name> <Value>: scalar parameter on the MetaHuman face materials (tests)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		if (!W || Args.Num() < 4)
		{
			return;
		}
		TArray<ABRHumanTarget*> Ts;
		if (Args[0] == TEXT("all"))
		{
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It) Ts.Add(*It);
		}
		else if (ABRHumanTarget* T = BRBloodMHImpl::PickTarget(W, Args[0]))
		{
			Ts.Add(T);
		}
		const FString G = Args[1].ToLower();
		const FName Name(*Args[2]);
		const float V = FCString::Atof(*Args[3]);
		int32 N = 0;
		for (ABRHumanTarget* T : Ts)
		{
			UBRMHFaceComponent* F = T->FindComponentByClass<UBRMHFaceComponent>();
			if (F && F->IsActive())
			{
				const EBRMHMat Gm = G == TEXT("skin") ? EBRMHMat::Skin : (G == TEXT("eyes") ? EBRMHMat::Eyes : EBRMHMat::All);
				F->SetMaterialScalar(Gm, Name, V);
				++N;
				continue;
			}
			for (UActorComponent* C : T->GetComponents())
			{
				USkeletalMeshComponent* Fc = Cast<USkeletalMeshComponent>(C);
				if (!Fc || !Fc->ComponentHasTag(TEXT("BRMHTestFace")))
				{
					continue;
				}
				const USkinnedAsset* M = Fc->GetSkinnedAsset();
				for (int32 I = 0; I < Fc->GetNumMaterials(); ++I)
				{
					const FString Slot = M && M->GetMaterials().IsValidIndex(I) ? M->GetMaterials()[I].MaterialSlotName.ToString() : FString();
					const bool bSkin = Slot.StartsWith(TEXT("head")), bEye = Slot.StartsWith(TEXT("eye")) && !Slot.StartsWith(TEXT("eyelash")) && !Slot.StartsWith(TEXT("eyeshell")) && !Slot.StartsWith(TEXT("eyeEdge"));
					if ((G == TEXT("skin") && !bSkin) || (G == TEXT("eyes") && !bEye))
					{
						continue;
					}
					if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Fc->GetMaterial(I)))
					{
						Mid->SetScalarParameterValue(Name, V);
						++N;
					}
				}
			}
		}
		UE_LOG(LogBRBloodMH, Display, TEXT("br.mhgore.Param %s %s = %.3f on %d"), *Args[1], *Name.ToString(), V, N);
	}));

// br.mhgore.MatErrors: compile a material for the running shader platform and print its errors / sampler use (tests).
static FAutoConsoleCommandWithWorldAndArgs GBloodMHMatErrors(TEXT("br.mhgore.MatErrors"), TEXT("br.mhgore.MatErrors <material path>: shader compile errors of a material (waits for the compile)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		for (const FString& P : Args)
		{
			const FString Path = P.Contains(TEXT(".")) ? P : P + TEXT(".") + FPaths::GetBaseFilename(P);
			UMaterialInterface* Mi = LoadObject<UMaterialInterface>(nullptr, *Path);
			UMaterial* M = Mi ? Mi->GetMaterial() : nullptr;
			FMaterialResource* R = M ? M->GetMaterialResource(GMaxRHIShaderPlatform) : nullptr;
			if (!R)
			{
				UE_LOG(LogBRBloodMH, Display, TEXT("BRMHGORE materr %s: no material / resource"), *Path);
				continue;
			}
			R->FinishCompilation();
			const TArray<FString>& E = R->GetCompileErrors();
			uint32 Vs = 0, Ps = 0;
			R->GetEstimatedNumTextureSamples(Vs, Ps);
			UE_LOG(LogBRBloodMH, Display, TEXT("BRMHGORE materr %s (base %s): %d errors, valid game-thread shader map %d, samplers %d, est. pixel texture samples %u"), *Path, *M->GetName(), E.Num(),
			       R->HasValidGameThreadShaderMap() ? 1 : 0, R->GetSamplerUsage(), Ps);
			for (const FString& S : E)
			{
				UE_LOG(LogBRBloodMH, Display, TEXT("BRMHGORE materr   %s"), *S.Left(600));
			}
		}
	}));

FString UBRBloodComponent::DescribePerf() const
{
	int32 Spl = 0, Tx = 0;
	for (const FMaskSet& S : Sets)
	{
		Spl += S.Splats;
		Tx += S.Texels;
	}
	return FString::Printf(TEXT("%s head: OnWound last %.2f / max %.2f ms (%d hits, sum %.2f ms), mask flush last %.2f / max %.2f ms (sum %.2f ms over %d frames), splats %d (total %d), texels %d"),
	                       (Sets.IsValidIndex(MHSet) && (!MHComp.IsValid() || MHComp->IsActive())) ? TEXT("MetaHuman") : TEXT("old"), LastWoundMs, MaxWoundMs,
	                       PerfWoundN, PerfWoundSum, FlushMs, MaxFlushMs, PerfFlushSum, PerfFlushFrames, Spl, TotalSplats, Tx);
}

static FAutoConsoleCommandWithWorldAndArgs GBloodMHPerf(TEXT("br.mhgore.Perf"), TEXT("br.mhgore.Perf [at:x,y ...]: BLOOD per-hit costs of humans (all when no argument)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		if (!W)
		{
			return;
		}
		TArray<ABRHumanTarget*> Ts;
		for (const FString& A : Args)
		{
			if (ABRHumanTarget* T = BRBloodMHImpl::PickTarget(W, A)) Ts.AddUnique(T);
		}
		if (Args.Num() == 0)
		{
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It) Ts.Add(*It);
		}
		for (ABRHumanTarget* T : Ts)
		{
			if (const UBRBloodComponent* B = T->FindComponentByClass<UBRBloodComponent>())
			{
				UE_LOG(LogBRBloodMH, Display, TEXT("BRMHGORE perf %s at %s: %s"), *T->GetName(), *T->GetActorLocation().ToCompactString(), *B->DescribePerf());
			}
		}
	}));

// ─── blood from the nose / mouth ───────────────────────────────────────────────────────────────────────────────────
void UBRBloodComponent::MHQueueOrifices(const FBRWoundEvent& W)
{
	if (!GetWorld() || !BRData::Bool(BRBloodMHImpl::Tuning(), TEXT("orifices.enabled"), true))
	{
		return;
	}
	bool bLung = false, bHead = false;
	for (const FBRWoundSegment& Sg : W.Channel)
	{
		bLung |= Sg.Tissue == EBRTissue::Lung;
		bHead |= Sg.Tissue == EBRTissue::Brain;
	}
	bHead |= W.EntryBone == FName(TEXT("head")) || (W.bExit && W.ExitBone == FName(TEXT("head")));
	const double Now = GetWorld()->GetTimeSeconds();
	// MetaHuman head UV0 (shared topology): nostrils ~ (0.5 -/+ 0.025, 0.497), mouth corners ~ (0.5 -/+ 0.055, 0.594)
	// (design) a head wound with skull-base / facial fractures bleeds from the nose within seconds (epistaxis); a lung wound
	// brings blood up the airway (haemoptysis) - it shows at a mouth corner a few seconds later
	const TSharedPtr<FJsonObject> Tu = BRBloodMHImpl::Tuning();
	if (bHead && BRData::Bool(Tu, TEXT("orifices.nose"), true))
	{
		FMHOrifice O;
		O.T = Now + BRData::Num(Tu, TEXT("orifices.noseDelayS"), 1.2);
		O.UV = FVector2f(Rng.FRand() < 0.5f ? 0.475f : 0.525f, 0.497f);
		O.WoundId = W.Id;
		MHOrifices.Add(O);
	}
	if (bLung && BRData::Bool(Tu, TEXT("orifices.mouth"), true))
	{
		FMHOrifice O;
		O.T = Now + BRData::Num(Tu, TEXT("orifices.mouthDelayS"), 3.0);
		O.UV = FVector2f(Rng.FRand() < 0.5f ? 0.445f : 0.555f, 0.598f);
		O.WoundId = W.Id;
		O.bMouth = true;
		MHOrifices.Add(O);
	}
}

void UBRBloodComponent::MHRunOrifice(const FMHOrifice& O)
{
	ABRHumanTarget* T = Target();
	if (!T || !Sets.IsValidIndex(MHSet) || !Sets[MHSet].Map.IsValid() || !Sets[MHSet].Map->bReady.load())
	{
		return;
	}
	if (MHComp.IsValid() && (!MHComp->IsActive() || MHComp->IsHeadHidden()))
	{
		return;   // the head is gone (cranial destruction) or the MetaHuman head is off
	}
	const BRBlood::FPosMap& M = *Sets[MHSet].Map;
	int32 Best = INDEX_NONE;
	float Bd = TNumericLimits<float>::Max();
	for (int32 I = 0; I < M.UVs.Num(); ++I)
	{
		const float D = FVector2f::DistSquared(M.UVs[I], O.UV);
		if (D < Bd)
		{
			Bd = D;
			Best = I;
		}
	}
	if (Best == INDEX_NONE)
	{
		return;
	}
	// the run starts on the skin just below the orifice (a nostril's floor faces down: a walk would stop at once)
	int32 Start = Best;
	{
		const FVector2f Su = O.UV + FVector2f(O.UV.X < 0.5f ? 0.006f : -0.006f, O.bMouth ? 0.006f : 0.016f);
		float Sd = TNumericLimits<float>::Max();
		for (int32 I = 0; I < M.UVs.Num(); ++I)
		{
			const float D = FVector2f::DistSquared(M.UVs[I], Su);
			if (D < Sd)
			{
				Sd = D;
				Start = I;
			}
		}
	}
	// a run like a rivulet from the orifice (Walk on the face, on to the body below the neck): the masks only
	FSite S;
	S.Bone = TEXT("head");
	S.BoneIdx = T->GetBody() ? T->GetBody()->GetBoneIndex(S.Bone) : INDEX_NONE;
	S.RefPos = M.Verts[Start];
	S.FlowSet = MHSet;
	S.Cover = -1;
	S.WoundId = O.WoundId;
	S.BleedIndex = O.bMouth ? -21 : -20;
	Walk(S);
	// the orifice itself: a small film blob (a mouth corner pools more)
	FSplat Sp;
	Sp.A = M.Verts[Best];
	Sp.B = M.Verts[Start];
	Sp.R = O.bMouth ? 0.7f : 0.45f;
	Sp.Ring = Sp.R;
	Sp.Type = 2;
	Sp.Target = 1;
	Sp.Chan = FLinearColor(O.bMouth ? 0.6f : 0.45f, 0.f, 0.f, 0.f);
	Sp.Seed = static_cast<float>(Best % 97);
	Queue(MHSet, Sp);
	++MHOrificeRuns;
	UE_LOG(LogBRBloodMH, Log, TEXT("BRBLOOD MH %s: blood from the %s (wound #%d): run of %d points"), *T->GetName(), O.bMouth ? TEXT("mouth") : TEXT("nose"), O.WoundId, S.Path.Num());
}

// W9 MHGORE: BLOOD's seam test (RunSeamTest) on the face's mask set
FString UBRBloodComponent::RunMHSeamTest(int32 PaintSplats)
{
	// optional: paint N large film splats at random body surface points first (many cross UV seams)
	const int32 Si = MHSet;
	if (!Sets.IsValidIndex(Si))
	{
		return TEXT("MH seam test: no MetaHuman face bound");
	}
	if (PaintSplats > 0 && Sets[Si].Map.IsValid() && Sets[Si].Map->bReady.load())
	{
		const BRBlood::FPosMap& Mp = *Sets[Si].Map;
		for (int32 I = 0; I < PaintSplats; ++I)
		{
			const int32 V = Rng.RandRange(0, Mp.Verts.Num() - 1);
			FSplat Sp;
			Sp.A = Sp.B = Mp.Verts[V];
			Sp.R = Sp.Ring = 3.f;
			Sp.Type = 2;
			Sp.Target = 1;
			Sp.Chan = FLinearColor(0.6f, 0.f, 0.f, 0.f);
			Sets[Si].Pending.Add(Sp);
		}
		for (int32 K = 0; K < 4 && Sets[Si].Pending.Num() > 0; ++K)
		{
			FlushSplats();
		}
	}
	// For every texel pair that maps to (nearly) the same reference point but lies far apart in UV (a seam), the painted
	// masks must agree. Compares the WoundMask (R) and BloodMask (R) of the body set.
	if (!Sets[Si].bAllocated || !Sets[Si].Map.IsValid())
	{
		return TEXT("MH seam test: no painted face masks (shoot first)");
	}
	const FMaskSet& S = Sets[Si];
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

static FAutoConsoleCommandWithWorldAndArgs GBloodMHSeam(TEXT("br.mhgore.SeamTest"), TEXT("br.mhgore.SeamTest <at:x,y> [paintSplats]: BLOOD's seam test on the MetaHuman face masks (readback; rendered runs)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		ABRHumanTarget* T = (W && Args.Num() > 0) ? BRBloodMHImpl::PickTarget(W, Args[0]) : nullptr;
		UBRBloodComponent* B = T ? T->FindComponentByClass<UBRBloodComponent>() : nullptr;
		if (B)
		{
			UE_LOG(LogBRBloodMH, Display, TEXT("BRMHGORE seam %s: %s"), *T->GetName(), *B->RunMHSeamTest(Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0));
		}
	}));
