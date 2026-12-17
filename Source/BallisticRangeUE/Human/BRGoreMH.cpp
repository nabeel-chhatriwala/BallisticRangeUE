// W9 MHGORE: the MetaHuman head for GORE / SLICE (see BRGoreMH.h).
#include "Human/BRGoreMH.h"

#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkinnedAsset.h"
#include "GameFramework/Actor.h"
#include "Human/BRGoreMesh.h"
#include "AnimationRuntime.h"
#include "Engine/SkeletalMesh.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "UObject/ObjectKey.h"
#include "Human/BRMHFaceComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Dom/JsonValue.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "Components/SceneComponent.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRGoreMH, Log, All);
// W11 FLOAT: pose the MetaHuman face for gore / slice from the full bone-space pose (see BRGoreMH::PoseMatrices); 0 = old
static TAutoConsoleVariable<int32> CVarBRMHGoreFullPose(TEXT("br.mhgore.FullPose"), 1, TEXT("W11 FLOAT: 1 (default) = a severed / burst MetaHuman head is skinned with the whole face pose rebuilt from the bone-space transforms (LOD0-only joints follow their parents); 0 = old (stale joints: crumpled face)."));

namespace BRGoreMHImpl
{
	USkeletalMeshComponent* TestFace(const AActor* Human)
	{
		if (!Human)
		{
			return nullptr;
		}
		for (UActorComponent* C : Human->GetComponents())
		{
			USkeletalMeshComponent* S = Cast<USkeletalMeshComponent>(C);
			if (S && S->ComponentHasTag(TEXT("BRMHTestFace")))
			{
				return S;
			}
		}
		return nullptr;
	}
}

USkeletalMeshComponent* BRGoreMH::FaceMesh(const AActor* Human, UBRMHFaceComponent** OutComp)
{
	if (OutComp)
	{
		*OutComp = nullptr;
	}
	if (!Human)
	{
		return nullptr;
	}
	if (UBRMHFaceComponent* F = Human->FindComponentByClass<UBRMHFaceComponent>())
	{
		if (F->IsActive() && !F->IsHeadHidden() && F->GetFaceMesh())
		{
			if (OutComp)
			{
				*OutComp = F;
			}
			return F->GetFaceMesh();
		}
	}
	USkeletalMeshComponent* T = BRGoreMHImpl::TestFace(Human);
	return T && T->IsVisible() && T->GetSkinnedAsset() ? T : nullptr;
}

bool BRGoreMH::IsFace(const AActor* Human, const USkeletalMeshComponent* C)
{
	return C && C == FaceMesh(Human);
}

bool BRGoreMH::PoseMatrices(const BRGore::FSkinSource& Src, const USkeletalMeshComponent* Face, const USkeletalMeshComponent* Body, TArray<FMatrix44f>& Out)
{
	Out.Reset();
	if (!Face || !Body)
	{
		return false;
	}
	const TArray<FTransform>& CS = Face->GetComponentSpaceTransforms();
	if (CS.Num() == 0)
	{
		return false;
	}
	// W11 FLOAT: the component-space transforms are only refreshed for the bones REQUIRED by the face's current LOD (MHRIG
	// drops the face to LOD1-3 beyond a few metres): the hundreds of LOD0-only face joints keep a stale component-space
	// transform (the spawn / reference place), so a head piece baked from LOD0 skin was torn between the posed head and
	// those stale joints: crumpled face skin, eyes bulging out. Rebuild the whole component-space pose from the local
	// (bone-space) transforms down the hierarchy: required bones come out identical, the others follow their parents.
	TArray<FTransform> Full;
	const USkinnedAsset* Asset = Face->GetSkinnedAsset();
	const TArray<FTransform> Local = const_cast<USkeletalMeshComponent*>(Face)->GetBoneSpaceTransforms();   // (non-const getter, returns a copy)
	const bool bFullPose = CVarBRMHGoreFullPose.GetValueOnGameThread() != 0;
	if (Asset && Local.Num() == CS.Num() && Asset->GetRefSkeleton().GetNum() == CS.Num())
	{
		const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
		Full.SetNum(CS.Num());
		int32 NStale = 0;
		double MaxDev = 0.0;
		for (int32 I = 0; I < Full.Num(); ++I)
		{
			const int32 P = RS.GetParentIndex(I);
			Full[I] = P >= 0 && P < I ? Local[I] * Full[P] : Local[I];
			const double Dev = FVector::Dist(Full[I].GetLocation(), CS[I].GetLocation());
			NStale += Dev > 0.5 ? 1 : 0;
			MaxDev = FMath::Max(MaxDev, Dev);
		}
		UE_LOG(LogBRGoreMH, Log, TEXT("BRMHGORE pose %s: %d of %d face joints had a stale component-space pose (max %.1f cm off), predicted LOD %d, %s"), *GetNameSafe(Asset), NStale, Full.Num(),
		       MaxDev, Face->GetPredictedLODLevel(), bFullPose ? TEXT("rebuilt from the bone-space pose") : TEXT("used as is (br.mhgore.FullPose 0)"));
	}
	const TArray<FTransform>& Use = bFullPose && Full.Num() == CS.Num() ? Full : CS;
	// face component -> body component (identity when MHRIG attaches the face at the body's origin)
	const FTransform F2B = Face->GetComponentTransform().GetRelativeTransform(Body->GetComponentTransform());
	Out.SetNum(Src.BoneNames.Num());
	for (int32 I = 0; I < Src.BoneNames.Num(); ++I)
	{
		const int32 Bi = Face->GetBoneIndex(Src.BoneNames[I]);
		const FTransform Pose = Use.IsValidIndex(Bi) ? Use[Bi] : Src.BoneRefCS[I];
		Out[I] = FMatrix44f((Src.BoneRefCS[I].Inverse() * Pose * F2B).ToMatrixWithScale());
	}
	return true;
}

bool BRGoreMH::IsSkinSlotName(FName Slot)
{
	const FString S = Slot.ToString().ToLower();
	return S.StartsWith(TEXT("head")) || S.Contains(TEXT("skin"));
}

int32 BRGoreMH::SkinSlot(const BRGore::FSkinSource& Src)
{
	TArray<int32> Count;
	Count.SetNumZeroed(Src.SlotNames.Num());
	for (const int32 S : Src.TriSlot)
	{
		if (Count.IsValidIndex(S))
		{
			++Count[S];
		}
	}
	int32 Best = INDEX_NONE;
	for (int32 I = 0; I < Src.SlotNames.Num(); ++I)
	{
		if (IsSkinSlotName(Src.SlotNames[I]) && Count[I] > 0 && (Best == INDEX_NONE || Count[I] > Count[Best]))
		{
			Best = I;
		}
	}
	return Best;
}

int32 BRGoreMH::PickLOD(const USkeletalMesh* Mesh, int32 MinVerts)
{
	int32 Best = 0;
#if WITH_EDITORONLY_DATA
	const FSkeletalMeshModel* M = Mesh ? const_cast<USkeletalMesh*>(Mesh)->GetImportedModel() : nullptr;
	for (int32 L = 0; M && L < M->LODModels.Num(); ++L)
	{
		if (static_cast<int32>(M->LODModels[L].NumVertices) >= MinVerts)
		{
			Best = L;
		}
	}
#endif
	return Best;
}

TSharedPtr<FJsonObject> BRGoreMH::Tuning()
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

TSharedPtr<const BRGore::FSkinSource, ESPMode::ThreadSafe> BRGoreMH::SkinSourceLOD(const USkeletalMesh* Mesh, int32 Lod)
{
	if (!Mesh)
	{
		return nullptr;
	}
	static TMap<TPair<FObjectKey, int32>, TSharedPtr<const BRGore::FSkinSource, ESPMode::ThreadSafe>> Cache;
	const TPair<FObjectKey, int32> Key(FObjectKey(Mesh), Lod);
	if (const TSharedPtr<const BRGore::FSkinSource, ESPMode::ThreadSafe>* F = Cache.Find(Key))
	{
		return *F;
	}
	TSharedPtr<BRGore::FSkinSource, ESPMode::ThreadSafe> S;
#if WITH_EDITORONLY_DATA
	const FSkeletalMeshModel* Model = const_cast<USkeletalMesh*>(Mesh)->GetImportedModel();
	if (Model && Model->LODModels.Num() > 0)
	{
		const int32 L0 = FMath::Clamp(Lod, 0, Model->LODModels.Num() - 1);
		const FSkeletalMeshLODModel& L = Model->LODModels[L0];
		const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
		S = MakeShared<BRGore::FSkinSource, ESPMode::ThreadSafe>();
		S->MeshName = Mesh->GetFName();
		for (const FSkeletalMaterial& Sm : Mesh->GetMaterials())
		{
			S->SlotNames.Add(Sm.MaterialSlotName);
		}
		TMap<int32, int32> Compact;
		auto BoneOf = [&](int32 RefIdx) -> int32
		{
			if (const int32* F = Compact.Find(RefIdx))
			{
				return *F;
			}
			const int32 C = S->BoneNames.Add(Ref.IsValidIndex(RefIdx) ? Ref.GetBoneName(RefIdx) : NAME_None);
			S->BoneRefCS.Add(Ref.IsValidIndex(RefIdx) ? FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, RefIdx) : FTransform::Identity);
			Compact.Add(RefIdx, C);
			return C;
		};
		const FSkeletalMeshLODInfo* Info = Mesh->GetLODInfo(L0);
		for (int32 Si = 0; Si < L.Sections.Num(); ++Si)
		{
			const FSkelMeshSection& Sec = L.Sections[Si];
			if (Sec.bDisabled)
			{
				continue;
			}
			int32 Mat = Sec.MaterialIndex;
			if (Info && Info->LODMaterialMap.IsValidIndex(Si) && Info->LODMaterialMap[Si] != INDEX_NONE)
			{
				Mat = Info->LODMaterialMap[Si];
			}
			const int32 Base = S->Pos.Num();
			for (const FSoftSkinVertex& V : Sec.SoftVertices)
			{
				S->Pos.Add(V.Position);
				S->Nrm.Add(FVector3f(V.TangentZ.X, V.TangentZ.Y, V.TangentZ.Z));
				S->UV0.Add(V.UVs[0]);
				S->UV1.Add(V.UVs[1]);
				int32 Bi[4] = { 0, 0, 0, 0 };
				float Wi[4] = { 0, 0, 0, 0 };
				for (int32 K = 0; K < MAX_TOTAL_INFLUENCES; ++K)
				{
					const float W = V.InfluenceWeights[K] / 65535.f;
					if (W <= 0.f || !Sec.BoneMap.IsValidIndex(V.InfluenceBones[K]))
					{
						continue;
					}
					int32 Slot = INDEX_NONE;
					for (int32 Q = 0; Q < 4; ++Q)
					{
						if (W > Wi[Q] && (Slot == INDEX_NONE || Wi[Q] < Wi[Slot]))
						{
							Slot = Q;
						}
					}
					if (Slot != INDEX_NONE)
					{
						Wi[Slot] = W;
						Bi[Slot] = BoneOf(Sec.BoneMap[V.InfluenceBones[K]]);
					}
				}
				const float Sum = Wi[0] + Wi[1] + Wi[2] + Wi[3];
				if (Sum <= 0.f)
				{
					Wi[0] = 1.f;
					Bi[0] = BoneOf(0);
				}
				else
				{
					for (float& W : Wi) { W /= Sum; }
				}
				S->Bones.Add(FIntVector4(Bi[0], Bi[1], Bi[2], Bi[3]));
				S->Weights.Add(FVector4f(Wi[0], Wi[1], Wi[2], Wi[3]));
			}
			const int32 NV = Sec.SoftVertices.Num();
			for (uint32 T = 0; T < Sec.NumTriangles; ++T)
			{
				for (int32 K = 0; K < 3; ++K)
				{
					const uint32 Ix = Sec.BaseIndex + T * 3 + K;
					const int32 G = L.IndexBuffer.IsValidIndex(Ix) ? static_cast<int32>(L.IndexBuffer[Ix]) - static_cast<int32>(Sec.BaseVertexIndex) : -1;
					S->Tris.Add(G >= 0 && G < NV ? Base + G : -1);
				}
				S->TriSlot.Add(Mat);
			}
		}
		UE_LOG(LogBRGoreMH, Log, TEXT("BRMHGORE skin source %s LOD%d: %d verts, %d tris, %d bones"), *Mesh->GetName(), L0, S->Pos.Num(), S->NumTris(), S->BoneNames.Num());
	}
#endif
	TSharedPtr<const BRGore::FSkinSource, ESPMode::ThreadSafe> Out = S;
	Cache.Add(Key, Out);
	return Out;
}

void BRGoreMH::SetHidden(const AActor* Human, bool bHidden)
{
	if (!Human)
	{
		return;
	}
	if (UBRMHFaceComponent* F = Human->FindComponentByClass<UBRMHFaceComponent>())
	{
		if (F->IsActive())
		{
			F->SetHeadHidden(bHidden);
		}
	}
	if (USkeletalMeshComponent* T = BRGoreMHImpl::TestFace(Human))
	{
		T->SetVisibility(!bHidden, true);
	}
}

UMaterialInterface* BRGoreMH::ClipMaterial(const USkeletalMeshComponent* Face, FName Slot)
{
	const USkinnedAsset* M = Face ? Face->GetSkinnedAsset() : nullptr;
	if (!M)
	{
		return nullptr;
	}
	FString Txt;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectConfigDir() / TEXT("BRData/Human/mh_skin.json"))) ||
	    !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) || !Root.IsValid())
	{
		return nullptr;
	}
	const FString FacePath = M->GetPathName();
	auto Pick = [&](const TSharedPtr<FJsonObject>& E) -> FString {
		const TSharedPtr<FJsonObject>* Clip = nullptr;
		FString P;
		if (E.IsValid() && E->TryGetObjectField(TEXT("clip"), Clip) && Clip)
		{
			(*Clip)->TryGetStringField(Slot.ToString(), P);
		}
		return P;
	};
	FString Path;
	const TSharedPtr<FJsonObject>* Vs = nullptr;
	if (Root->TryGetObjectField(TEXT("variants"), Vs) && Vs)
	{
		for (const auto& KV : (*Vs)->Values)
		{
			const TSharedPtr<FJsonObject> E = KV.Value->AsObject();
			FString Fp;
			if (E.IsValid() && E->TryGetStringField(TEXT("face"), Fp) && FacePath.StartsWith(Fp))
			{
				Path = Pick(E);
				if (!Path.IsEmpty())
				{
					break;
				}
			}
		}
	}
	const TSharedPtr<FJsonObject>* D = nullptr;
	if (Path.IsEmpty() && Root->TryGetObjectField(TEXT("default"), D) && D)
	{
		Path = Pick(*D);
	}
	if (Path.IsEmpty())
	{
		return nullptr;
	}
	return LoadObject<UMaterialInterface>(nullptr, *(Path.Contains(TEXT(".")) ? Path : Path + TEXT(".") + FPaths::GetBaseFilename(Path)));
}

int32 BRGoreMH::PrepareClip(USkeletalMeshComponent* Face, bool bHeadSevered, UObject* Outer)
{
	const USkinnedAsset* M = Face ? Face->GetSkinnedAsset() : nullptr;
	if (!M)
	{
		return 0;
	}
	const bool bHeadFar = bHeadSevered;
	UMaterialInterface* Hide = LoadObject<UMaterialInterface>(nullptr, TEXT("/MetaHumanCharacter/Materials/M_Hide.M_Hide"));
	static const FName SliceA(TEXT("SlicePlaneA"));
	int32 N = 0, NHidden = 0;
	for (int32 I = 0; I < Face->GetNumMaterials(); ++I)
	{
		const FName Slot = M->GetMaterials().IsValidIndex(I) ? M->GetMaterials()[I].MaterialSlotName : NAME_None;
		UMaterialInterface* Cur = Face->GetMaterial(I);
		if (!Cur)
		{
			continue;
		}
		if (IsSkinSlotName(Slot))
		{
			const UMaterial* Base = Cur->GetMaterial();
			if (Base && Base->GetName().EndsWith(TEXT("_Clip")))
			{
				continue;   // already a clip instance (second cut)
			}
			UMaterialInterface* Clip = ClipMaterial(Face, Slot);
			if (!Clip)
			{
				continue;
			}
			UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Clip, Outer ? Outer : Face);
			TArray<FMaterialParameterInfo> Info;
			TArray<FGuid> Ids;
			Cur->GetAllScalarParameterInfo(Info, Ids);
			for (const FMaterialParameterInfo& P : Info)
			{
				float V;
				if (Cur->GetScalarParameterValue(P, V)) { Mid->SetScalarParameterValue(P.Name, V); }
			}
			Info.Reset();
			Cur->GetAllVectorParameterInfo(Info, Ids);
			for (const FMaterialParameterInfo& P : Info)
			{
				FLinearColor V;
				if (P.Name != SliceA && Cur->GetVectorParameterValue(P, V)) { Mid->SetVectorParameterValue(P.Name, V); }
			}
			Info.Reset();
			Cur->GetAllTextureParameterInfo(Info, Ids);
			for (const FMaterialParameterInfo& P : Info)
			{
				UTexture* V = nullptr;
				if (Cur->GetTextureParameterValue(P, V) && V) { Mid->SetTextureParameterValue(P.Name, V); }
			}
			Face->SetMaterial(I, Mid);
			++N;
		}
		else if (bHeadFar && Hide && Cur != Hide)
		{
			Face->SetMaterial(I, Hide);   // eyes, teeth, lashes left with the severed head
			++NHidden;
		}
	}
	UE_LOG(LogBRGoreMH, Log, TEXT("BRMHGORE clip %s: %d skin slots -> clip instances, %d slots hidden (head on the severed side %d)"), *GetNameSafe(M), N, NHidden, bHeadFar ? 1 : 0);
	return N;
}

bool BRGoreMH::HeadRel(const USkeletalMeshComponent* Face, const USkeletalMeshComponent* Body, FTransform& Out)
{
	const USkinnedAsset* A = Face ? Face->GetSkinnedAsset() : nullptr;
	const int32 Hi = A ? Face->GetBoneIndex(TEXT("head")) : INDEX_NONE;
	if (!Body || Hi == INDEX_NONE || !Face->GetComponentSpaceTransforms().IsValidIndex(Hi))
	{
		return false;
	}
	const FTransform Ref = FAnimationRuntime::GetComponentSpaceTransformRefPose(A->GetRefSkeleton(), Hi);
	const FTransform F2B = Face->GetComponentTransform().GetRelativeTransform(Body->GetComponentTransform());
	Out = Ref.Inverse() * Face->GetComponentSpaceTransforms()[Hi] * F2B;
	return true;
}

FName BRGoreMH::HairSlotOf(const UPrimitiveComponent* HairComp)
{
	if (!HairComp)
	{
		return NAME_None;
	}
	// "MHGroom_<slot>[_N]" / "MHCards_<slot>[_N]" (BRMHFaceComponent names them so)
	FString N = HairComp->GetName();
	if (!N.RemoveFromStart(TEXT("MHGroom_")) && !N.RemoveFromStart(TEXT("MHCards_")))
	{
		return NAME_None;
	}
	static const TCHAR* const Slots[] = {TEXT("eyebrows"), TEXT("eyelashes"), TEXT("mustache"), TEXT("beard"), TEXT("fuzz"), TEXT("hair")};
	for (const TCHAR* S : Slots)
	{
		if (N.StartsWith(S))
		{
			return FName(S);
		}
	}
	return NAME_None;
}

namespace BRGoreMHPieceHair
{
	// W11 FLOAT: the severed head piece keeps the person's hair: each strand groom that leaves with the head is duplicated onto
	// the rigid piece WITHOUT its skin binding (a groom without binding renders its rest pose rigidly in its component frame =
	// the face's reference space, placed at HeadRel like the cards), simulation off, the body groom's materials (MHGEN's baked
	// hair colour, the face component's MIDs). Tagged BRRideOnPiece: it goes with the piece (dust, eviction, key H).
	static TAutoConsoleVariable<int32> CVarPieceGrooms(TEXT("br.mhgore.PieceGrooms"), 1, TEXT("W11 FLOAT: 1 (default) = a severed MetaHuman head piece takes the person's hair / brows / lashes / beard grooms with it (rigid); 0 = old (bald piece)."));

	static bool SetObjProp(UObject* O, const TCHAR* Name, UObject* V)
	{
		FObjectPropertyBase* P = O ? FindFProperty<FObjectPropertyBase>(O->GetClass(), Name) : nullptr;
		if (!P)
		{
			return false;
		}
		P->SetObjectPropertyValue_InContainer(O, V);
		return true;
	}

	static UObject* GetObjProp(const UObject* O, const TCHAR* Name)
	{
		const FObjectPropertyBase* P = O ? FindFProperty<FObjectPropertyBase>(O->GetClass(), Name) : nullptr;
		return P ? P->GetObjectPropertyValue_InContainer(O) : nullptr;
	}

	// SimulationSettings.bOverrideSettings = true, .bSimulationEnable = false (if this engine's groom component has them)
	static void SimulationOff(UObject* G)
	{
		FStructProperty* Sp = G ? FindFProperty<FStructProperty>(G->GetClass(), TEXT("SimulationSettings")) : nullptr;
		if (!Sp)
		{
			return;
		}
		void* Sv = Sp->ContainerPtrToValuePtr<void>(G);
		if (FBoolProperty* Ov = FindFProperty<FBoolProperty>(Sp->Struct, TEXT("bOverrideSettings")))
		{
			Ov->SetPropertyValue_InContainer(Sv, true);
		}
		if (FBoolProperty* En = FindFProperty<FBoolProperty>(Sp->Struct, TEXT("bSimulationEnable")))
		{
			En->SetPropertyValue_InContainer(Sv, false);
		}
	}

	static UPrimitiveComponent* DuplicateOntoPiece(UPrimitiveComponent* Src, AActor* PieceOwner, USceneComponent* Piece, const FTransform& HeadRel, const AActor* Human)
	{
		UObject* Groom = GetObjProp(Src, TEXT("GroomAsset"));
		if (!Groom || !PieceOwner || !Piece)
		{
			return nullptr;
		}
		UPrimitiveComponent* G = NewObject<UPrimitiveComponent>(PieceOwner, Src->GetClass(), MakeUniqueObjectName(PieceOwner, Src->GetClass(), *(TEXT("PieceGroom_") + Src->GetName())));
		SetObjProp(G, TEXT("GroomAsset"), Groom);   // no BindingAsset: rigid, rest pose
		SimulationOff(G);
		G->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		G->SetCastShadow(Src->CastShadow);
		G->SetMobility(EComponentMobility::Movable);
		G->ComponentTags.AddUnique(FName(TEXT("BRRideOnPiece")));
		if (Human)
		{
			G->ComponentTags.AddUnique(FName(*(TEXT("BRPieceOf_") + Human->GetName())));   // tests: whose head this is
		}
		G->LDMaxDrawDistance = 6000.f;   // like the body's hair (mh_face.json hair.maxM 60): not drawn beyond 60 m
		G->RegisterComponent();
		G->SetCachedMaxDrawDistance(6000.f);
		for (int32 I = 0; I < Src->GetNumMaterials(); ++I)
		{
			if (UMaterialInterface* Mi = Src->GetMaterial(I))
			{
				G->SetMaterial(I, Mi);
			}
		}
		G->SetWorldTransform(HeadRel);
		G->AttachToComponent(Piece, FAttachmentTransformRules::KeepWorldTransform);
		PieceOwner->AddInstanceComponent(G);
		G->SetVisibility(true, true);
		return G;
	}
}

int32 BRGoreMH::AttachHairCards(const AActor* Human, const USkeletalMeshComponent* Face, USceneComponent* Piece, const FTransform& HeadRel, const TArray<FName>* OnlySlots)
{
	const USkinnedAsset* M = Face ? Face->GetSkinnedAsset() : nullptr;
	AActor* PieceOwner = Piece ? Piece->GetOwner() : nullptr;
	if (!M || !PieceOwner)
	{
		return 0;
	}
	int32 NGrooms = 0;
	// the groom components stay with the face on the body: hide them (the hair leaves with the head); W11 FLOAT: only the
	// slots that left with the piece (a skull cut above the brows keeps brows / lashes / beard on the body), and each one is
	// duplicated onto the piece
	if (UBRMHFaceComponent* F = Human ? Human->FindComponentByClass<UBRMHFaceComponent>() : nullptr)
	{
		TArray<UPrimitiveComponent*> Hair;
		F->GetHairComponents(Hair);
		for (UPrimitiveComponent* H : Hair)
		{
			if (!H)
			{
				continue;
			}
			const FName Slot = HairSlotOf(H);
			if (OnlySlots && !Slot.IsNone() && !OnlySlots->Contains(Slot))
			{
				continue;   // stays on the body
			}
			H->SetVisibility(false, true);
			// W11 FLOAT: the face's hair-LOD switch (strands / cards / far) must not show it again over the stump
			H->ComponentTags.AddUnique(FName(TEXT("BRGoreHidden")));
			if (BRGoreMHPieceHair::CVarPieceGrooms.GetValueOnGameThread() != 0 && H->GetClass()->GetName().Contains(TEXT("Groom")) &&
			    BRGoreMHPieceHair::DuplicateOntoPiece(H, PieceOwner, Piece, HeadRel, Human))
			{
				++NGrooms;
			}
		}
	}
	FString Txt;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectConfigDir() / TEXT("BRData/Human/mh_faces.json"))) ||
	    !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) || !Root.IsValid())
	{
		return NGrooms;
	}
	const TSharedPtr<FJsonObject>* Vs = nullptr;
	if (!Root->TryGetObjectField(TEXT("variants"), Vs) || !Vs)
	{
		return NGrooms;
	}
	const FString FacePath = M->GetPathName();
	int32 N = 0;
	for (const auto& KV : (*Vs)->Values)
	{
		const TSharedPtr<FJsonObject> E = KV.Value->AsObject();
		FString Fp;
		if (!E.IsValid() || !E->TryGetStringField(TEXT("face"), Fp) || !FacePath.StartsWith(Fp))
		{
			continue;
		}
		const TArray<TSharedPtr<FJsonValue>>* Hair = nullptr;
		if (!E->TryGetArrayField(TEXT("hair"), Hair) || !Hair)
		{
			break;
		}
		for (const TSharedPtr<FJsonValue>& Hv : *Hair)
		{
			const TSharedPtr<FJsonObject> H = Hv->AsObject();
			FString Cards;
			if (!H.IsValid() || !H->TryGetStringField(TEXT("cards"), Cards) || Cards.IsEmpty())
			{
				continue;
			}
			FString CardSlot;
			if (OnlySlots && H->TryGetStringField(TEXT("slot"), CardSlot) && !OnlySlots->Contains(FName(*CardSlot)))
			{
				continue;   // W11 FLOAT: this slot stays on the body
			}
			UStaticMesh* Sm = LoadObject<UStaticMesh>(nullptr, *(Cards.Contains(TEXT(".")) ? Cards : Cards + TEXT(".") + FPaths::GetBaseFilename(Cards)));
			if (!Sm)
			{
				continue;
			}
			UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(PieceOwner);
			C->SetStaticMesh(Sm);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetMobility(EComponentMobility::Movable);
			C->bReceivesDecals = false;
			// HeadRel is the cards' WORLD transform at the cut (the destruction pipeline may re-centre the piece's mesh on its
			// centroid, so a transform relative to the piece's original origin would leave the hair floating)
			C->RegisterComponent();
			C->SetWorldTransform(HeadRel);
			C->AttachToComponent(Piece, FAttachmentTransformRules::KeepWorldTransform);
			C->ComponentTags.AddUnique(FName(TEXT("BRRideOnPiece")));   // W11 FLOAT: hidden / destroyed with the piece (dust, key H)
			PieceOwner->AddInstanceComponent(C);
			++N;
		}
		break;
	}
	UE_LOG(LogBRGoreMH, Log, TEXT("BRMHGORE severed head %s: %d groom(s) + %d hair card meshes on the piece, the body's copies hidden"), *GetNameSafe(M), NGrooms, N);
	return N + NGrooms;
}

int32 BRGoreMH::MoveHair(const AActor* Human, USceneComponent* NewParent)
{
	UBRMHFaceComponent* F = Human ? Human->FindComponentByClass<UBRMHFaceComponent>() : nullptr;
	if (!F || !F->IsActive() || !NewParent)
	{
		return 0;
	}
	TArray<UPrimitiveComponent*> Hair;
	F->GetHairComponents(Hair);
	int32 N = 0;
	for (UPrimitiveComponent* H : Hair)
	{
		if (H && H->IsVisible())
		{
			H->AttachToComponent(NewParent, FAttachmentTransformRules::KeepWorldTransform);
			++N;
		}
	}
	return N;
}

// ─── tests ──────────────────────────────────────────────────────────────────────────────────────────────────────────
#include "EngineUtils.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRGoreComponent.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRSliceComponent.h"

namespace BRGoreMHImpl
{
	ABRHumanTarget* PickAt(UWorld* W, const FString& Sel)
	{
		TArray<FString> P;
		Sel.Mid(Sel.StartsWith(TEXT("at:")) ? 3 : 0).ParseIntoArray(P, TEXT(","));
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
}

static FAutoConsoleCommandWithWorldAndArgs GGoreMHHead(TEXT("br.mhgore.Head"), TEXT("br.mhgore.Head <at:x,y> [j=J] [from=front|left|right|back]: force cranial destruction on the human nearest to x,y (tests)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		ABRHumanTarget* T = (W && Args.Num() > 0) ? BRGoreMHImpl::PickAt(W, Args[0]) : nullptr;
		UBRGoreComponent* G = T ? T->FindComponentByClass<UBRGoreComponent>() : nullptr;
		if (!G || !T->GetBody())
		{
			return;
		}
		float J = 6000.f;
		FString From = TEXT("front");
		for (const FString& A : Args)
		{
			if (A.StartsWith(TEXT("j="))) J = FCString::Atof(*A.Mid(2));
			if (A.StartsWith(TEXT("from="))) From = A.Mid(5);
		}
		const FVector Fw = T->GetBody()->GetComponentTransform().TransformVectorNoScale(FVector(0, 1, 0)).GetSafeNormal();
		FVector Dir = -Fw;
		if (From == TEXT("back")) Dir = Fw;
		else if (From == TEXT("left") || From == TEXT("right"))
		{
			const FVector R = FVector::CrossProduct(FVector::UpVector, Fw).GetSafeNormal();
			Dir = From == TEXT("left") ? R : -R;
		}
		FString Why;
		const bool bOk = G->ForceHead(Dir, J, &Why);
		UE_LOG(LogBRGoreMH, Display, TEXT("br.mhgore.Head %s: %s %s (MetaHuman face %s)"), *T->GetName(), bOk ? TEXT("OK") : TEXT("FAILED"), *Why, BRGoreMH::FaceMesh(T) ? TEXT("yes") : TEXT("no"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GGoreMHCut(TEXT("br.mhgore.Cut"), TEXT("br.mhgore.Cut <at:x,y> <br.slice.Cut arguments...>: br.slice.Cut on the human nearest to x,y (tests)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		ABRHumanTarget* T = (W && Args.Num() > 2) ? BRGoreMHImpl::PickAt(W, Args[0]) : nullptr;
		if (!T)
		{
			return;
		}
		TArray<UBRSliceComponent*> All;
		UBRSliceComponent::GetAll(W, All);
		const int32 Idx = All.IndexOfByPredicate([T](const UBRSliceComponent* S) { return S && S->GetTarget() == T; });
		if (Idx == INDEX_NONE)
		{
			return;
		}
		FString Cmd = TEXT("br.slice.Cut");
		for (int32 I = 1; I < Args.Num(); ++I)
		{
			Cmd += TEXT(" ") + Args[I];
		}
		Cmd += FString::Printf(TEXT(" target=%d"), Idx);
		UE_LOG(LogBRGoreMH, Display, TEXT("br.mhgore.Cut %s -> %s (MetaHuman face %s)"), *T->GetName(), *Cmd, BRGoreMH::FaceMesh(T) ? TEXT("yes") : TEXT("no"));
		GEngine->Exec(W, *Cmd);
	}));

// br.mhgore.Cam: a face close-up camera that rides on the body's head bone (it stays on the face through hit reactions,
// falls and ragdoll) - evidence shots of MetaHuman vs old heads.
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Kismet/GameplayStatics.h"
#include "UObject/UObjectIterator.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
namespace BRGoreMHImpl
{
	TWeakObjectPtr<ACameraActor> GFaceCam;
}
static FAutoConsoleCommandWithWorldAndArgs GGoreMHCam(TEXT("br.mhgore.Cam"),
	TEXT("br.mhgore.Cam <at:x,y> [dist=cm] [az=deg] [el=deg] [fov] [follow=0|1] [dz=cm]: camera on the face of the human nearest to x,y (az 0 = in front), riding on its head bone (follow=1)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		ABRHumanTarget* T = (W && Args.Num() > 0) ? BRGoreMHImpl::PickAt(W, Args[0]) : nullptr;
		USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
		if (!B || B->GetBoneIndex(TEXT("head")) == INDEX_NONE)
		{
			return;
		}
		float Dist = 60.f, Az = 0.f, El = 5.f, Fov = 30.f, Dz = -3.f;
		bool bFollow = true;
		for (const FString& A : Args)
		{
			FString K, V;
			if (!A.Split(TEXT("="), &K, &V)) continue;
			if (K == TEXT("dist")) Dist = FCString::Atof(*V);
			else if (K == TEXT("az")) Az = FCString::Atof(*V);
			else if (K == TEXT("el")) El = FCString::Atof(*V);
			else if (K == TEXT("fov")) Fov = FCString::Atof(*V);
			else if (K == TEXT("follow")) bFollow = FCString::Atoi(*V) != 0;
			else if (K == TEXT("dz")) Dz = FCString::Atof(*V);
		}
		FString What = TEXT("face");
		for (const FString& A : Args)
		{
			if (A.StartsWith(TEXT("what="))) What = A.Mid(5);
		}
		if (What == TEXT("stump") && B->GetBoneIndex(TEXT("neck_02")) != INDEX_NONE && B->GetBoneIndex(TEXT("spine_05")) != INDEX_NONE)
		{
			// look back along the neck at the cut face (like br.gore.Cam stump:neck), riding on the neck
			const FVector P = B->GetBoneLocation(TEXT("neck_02"));
			const FVector Ax = (P - B->GetBoneLocation(TEXT("spine_05"))).GetSafeNormal();
			const FVector Sd = FVector::CrossProduct(Ax, FVector::UpVector).GetSafeNormal(1e-3, FVector::RightVector);
			const FVector Eye = P + (Ax * 0.8 + Sd * 0.35 + FVector::UpVector * 0.35).GetSafeNormal() * Dist;
			if (!BRGoreMHImpl::GFaceCam.IsValid())
			{
				FActorSpawnParameters Sp;
				Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				BRGoreMHImpl::GFaceCam = W->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Sp);
			}
			if (ACameraActor* C = BRGoreMHImpl::GFaceCam.Get())
			{
				C->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
				C->SetActorLocationAndRotation(Eye, (P - Eye).Rotation());
				C->GetCameraComponent()->SetFieldOfView(Fov);
				if (APlayerController* PC = UGameplayStatics::GetPlayerController(W, 0))
				{
					PC->SetViewTargetWithBlend(C, 0.f);
				}
			}
			return;
		}
		const FTransform Hx = B->GetSocketTransform(TEXT("head"));
		// the face looks along the body's +Y (mesh space) in the reference pose: carry that direction with the head bone
		const FVector FwRef = B->GetComponentTransform().TransformVectorNoScale(FVector(0, 1, 0));
		const FVector Fw = (FwRef - FVector::UpVector * FVector::DotProduct(FwRef, FVector::UpVector)).GetSafeNormal();
		const FVector Rt = FVector::CrossProduct(FVector::UpVector, Fw).GetSafeNormal();
		const FVector P = Hx.GetLocation() + Fw * 7.0 + FVector::UpVector * Dz;
		const float Ar = FMath::DegreesToRadians(Az), Er = FMath::DegreesToRadians(El);
		const FVector Dir = (Fw * FMath::Cos(Ar) + Rt * FMath::Sin(Ar)) * FMath::Cos(Er) + FVector::UpVector * FMath::Sin(Er);
		const FVector Eye = P + Dir * Dist;
		if (!BRGoreMHImpl::GFaceCam.IsValid())
		{
			FActorSpawnParameters Sp;
			Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			BRGoreMHImpl::GFaceCam = W->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Sp);
		}
		ACameraActor* C = BRGoreMHImpl::GFaceCam.Get();
		if (!C)
		{
			return;
		}
		C->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
		C->SetActorLocationAndRotation(Eye, (P - Eye).Rotation());
		C->GetCameraComponent()->SetFieldOfView(Fov);
		C->GetCameraComponent()->bConstrainAspectRatio = false;
		if (bFollow)
		{
			C->AttachToComponent(B, FAttachmentTransformRules::KeepWorldTransform, TEXT("head"));
		}
		if (APlayerController* PC = UGameplayStatics::GetPlayerController(W, 0))
		{
			PC->SetViewTargetWithBlend(C, 0.f);
		}
		UE_LOG(LogBRGoreMH, Display, TEXT("br.mhgore.Cam %s: eye %s -> %s (follow %d)"), *T->GetName(), *Eye.ToCompactString(), *P.ToCompactString(), bFollow ? 1 : 0);
	}));

// W11 FLOAT test: br.mhgore.PieceHair [vis=0|1] [look=i] [dist=cm] [fov=deg]: the hair grooms riding on severed head pieces
// (count / visible), optionally hides / shows them (cost A/B) or puts the camera on the i-th scalp groom.
static FAutoConsoleCommandWithWorldAndArgs GGoreMHPieceHair(TEXT("br.mhgore.PieceHair"),
	TEXT("br.mhgore.PieceHair [vis=0|1] [look=i | at:x,y] [dist=cm] [fov=deg] [face=1] [az=deg]: severed-head hair grooms (count / visible), hide / show (A/B), camera on the i-th scalp groom's head piece or on the head piece of the human nearest x,y (face=1: from the face side)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W)
		{
			return;
		}
		int32 Vis = -1, Look = -1;
		float Dist = 70.f, Fov = 45.f, Az = 30.f;
		FString AtTag;
		FVector AtLoc = FVector::ZeroVector;
		ABRHumanTarget* AtHuman = nullptr;
		bool bStump = false;   // stump=1: the stump cap on that human's body, seen from outside (body centre -> cap)
		FVector LocalDir = FVector::ZeroVector;
		bool bInfo = false;   // info: per-material triangle counts of the head piece and how many face away from its centre
		bool bFaceCam = false;   // face=1: look at the face (piece local +Y = the body's forward at the cut), az = yaw offset
		for (const FString& A : Args)
		{
			if (A.StartsWith(TEXT("at:")) || A.StartsWith(TEXT("at=")))
			{
				// the scalp groom of the human nearest to x,y
				if (ABRHumanTarget* H = BRGoreMHImpl::PickAt(W, A.Mid(3)))
				{
					AtTag = TEXT("BRPieceOf_") + H->GetName();
					AtLoc = H->GetActorLocation();
					AtHuman = H;
				}
			}
			else if (A.StartsWith(TEXT("az="))) { Az = FCString::Atof(*A.Mid(3)); }
			else if (A.StartsWith(TEXT("face="))) { bFaceCam = FCString::Atoi(*A.Mid(5)) != 0; }
			else if (A == TEXT("info")) { bInfo = true; }
			else if (A == TEXT("stump=1")) { bStump = true; }
			else if (A.StartsWith(TEXT("dir=")))
			{
				// camera direction in the piece's local frame (= the body's component frame at the cut): 0,0,-1 = from under the neck
				TArray<FString> P3;
				A.Mid(4).ParseIntoArray(P3, TEXT(","));
				if (P3.Num() == 3) { LocalDir = FVector(FCString::Atof(*P3[0]), FCString::Atof(*P3[1]), FCString::Atof(*P3[2])); }
			}
			else if (A == TEXT("off"))
			{
				// back to the player's own view
				if (APlayerController* PC = UGameplayStatics::GetPlayerController(W, 0))
				{
					if (PC->GetPawn()) { PC->SetViewTargetWithBlend(PC->GetPawn(), 0.f); }
				}
				return;
			}
			else if (A.StartsWith(TEXT("vis="))) { Vis = FCString::Atoi(*A.Mid(4)); }
			else if (A.StartsWith(TEXT("look="))) { Look = FCString::Atoi(*A.Mid(5)); }
			else if (A.StartsWith(TEXT("dist="))) { Dist = FCString::Atof(*A.Mid(5)); }
			else if (A.StartsWith(TEXT("fov="))) { Fov = FCString::Atof(*A.Mid(4)); }
		}
		TArray<UPrimitiveComponent*> All, Scalp;
		for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
		{
			UPrimitiveComponent* C = *It;
			if (C && C->GetWorld() == W && C->IsRegistered() && !C->IsBeingDestroyed() && C->GetName().StartsWith(TEXT("PieceGroom_")))
			{
				All.Add(C);
				if (C->GetName().Contains(TEXT("MHGroom_hair")))
				{
					Scalp.Add(C);
				}
			}
		}
		Scalp.Sort([](const UPrimitiveComponent& A, const UPrimitiveComponent& B) { return A.GetName() < B.GetName(); });
		if (!AtTag.IsEmpty())
		{
			Look = Scalp.IndexOfByPredicate([&AtTag](const UPrimitiveComponent* C) { return C->ComponentHasTag(FName(*AtTag)); });
		}
		// a head piece without grooms (old BR head, br.mh.Enable 0): the head-sized dynamic-mesh piece nearest to that human
		const UPrimitiveComponent* Bare = nullptr;
		FVector StumpOut = FVector::ZeroVector;
		if (bStump && AtHuman)
		{
			TArray<UDynamicMeshComponent*> Dms;
			AtHuman->GetComponents<UDynamicMeshComponent>(Dms);
			for (UDynamicMeshComponent* Dm : Dms)
			{
				if (Dm->IsVisible() && Dm->GetMaterial(0) && Dm->GetMaterial(0)->GetName().Contains(TEXT("Cap")))
				{
					Bare = Dm;
				}
			}
			const USkeletalMeshComponent* Bd = AtHuman->GetBody();
			if (Bare && Bd)
			{
				const FVector In = Bd->GetBoneIndex(TEXT("spine_03")) != INDEX_NONE ? Bd->GetBoneLocation(TEXT("spine_03")) : Bd->Bounds.Origin;
				StumpOut = (Bare->Bounds.Origin - In).GetSafeNormal();
				int32 NOut = 0, NT = 0;
				Cast<UDynamicMeshComponent>(Bare)->ProcessMesh([&](const UE::Geometry::FDynamicMesh3& M)
				{
					const FTransform Xf = Bare->GetComponentTransform();
					for (int32 T : M.TriangleIndicesItr()) { ++NT; NOut += Xf.TransformVectorNoScale(FVector(M.GetTriNormal(T))).Dot(StumpOut) > 0.0 ? 1 : 0; }
				});
				UE_LOG(LogBRGoreMH, Display, TEXT("BRMHGORE stump cap %s of %s: %d of %d tris wound out of the body"), *Bare->GetName(), *AtHuman->GetName(), NOut, NT);
			}
			Look = INDEX_NONE;
		}
		else if (!AtTag.IsEmpty() && Look == INDEX_NONE)
		{
			double BestD = 250.0 * 250.0;
			for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
			{
				const UPrimitiveComponent* C = *It;
				if (C && C->GetWorld() == W && C->IsRegistered() && C->IsVisible() && C->GetClass()->GetName() == TEXT("DynamicMeshComponent") && !Cast<ABRHumanTarget>(C->GetOwner())
				    && C->Bounds.SphereRadius > 8.0 && C->Bounds.SphereRadius < 30.0)
				{
					const double D = FVector::DistSquaredXY(C->Bounds.Origin, AtLoc);
					if (D < BestD)
					{
						BestD = D;
						Bare = C;
					}
				}
			}
			UE_LOG(LogBRGoreMH, Warning, TEXT("BRMHGORE piece hair: no groomed head piece of %s, %s"), *AtTag, Bare ? *FString::Printf(TEXT("bare piece %s"), *Bare->GetName()) : TEXT("no bare piece either"));
		}
		int32 NVis = 0;
		for (UPrimitiveComponent* C : All)
		{
			if (Vis >= 0)
			{
				C->SetVisibility(Vis != 0, true);
			}
			NVis += C->IsVisible() ? 1 : 0;
			const USceneComponent* P = C->GetAttachParent();
			UPrimitiveComponent* Pq = const_cast<UPrimitiveComponent*>(Cast<UPrimitiveComponent>(P));
			UE_LOG(LogBRGoreMH, Display, TEXT("BRMHGORE piece hair %s on %s/%s visible %d at %s, piece awake %d v %.1f cm/s w %.1f deg/s"), *C->GetName(), P && P->GetOwner() ? *P->GetOwner()->GetName() : TEXT("-"),
			       P ? *P->GetName() : TEXT("(detached)"), C->IsVisible() ? 1 : 0, *C->Bounds.Origin.ToCompactString(), Pq && Pq->IsAnyRigidBodyAwake() ? 1 : 0,
			       Pq ? Pq->GetPhysicsLinearVelocity().Size() : 0.f, Pq ? Pq->GetPhysicsAngularVelocityInDegrees().Size() : 0.f);
		}
		UE_LOG(LogBRGoreMH, Display, TEXT("BRMHGORE piece hair: %d groom components on severed head pieces (%d scalp), %d visible"), All.Num(), Scalp.Num(), NVis);
		if (Scalp.IsValidIndex(Look) || Bare)
		{
			// the head piece itself (the groom's parent) is the target: its bounds, not the hair's
			const UPrimitiveComponent* Pp = Bare ? Bare : Cast<UPrimitiveComponent>(Scalp[Look]->GetAttachParent());
			const FVector Tgt = Pp ? Pp->Bounds.Origin : Scalp[Look]->Bounds.Origin;
			const float Ar = FMath::DegreesToRadians(Az);
			FVector Eye = Tgt + FVector(FMath::Cos(Ar) * Dist, FMath::Sin(Ar) * Dist, Dist * 0.45f);
			if (bFaceCam && Pp)
			{
				const FVector Fwd = Pp->GetComponentTransform().TransformVectorNoScale(FVector(0.0, 1.0, 0.0));
				FVector H(Fwd.X, Fwd.Y, 0.0);
				H = H.SizeSquared() > 0.01 ? H.GetSafeNormal() : FVector(FMath::Cos(Ar), FMath::Sin(Ar), 0.0);
				H = H.RotateAngleAxis(Az, FVector::UpVector);
				const FVector D = (H + FVector(0.0, 0.0, FMath::Clamp(Fwd.Z, 0.0, 1.0) + 0.45)).GetSafeNormal();
				Eye = Tgt + D * Dist;
			}
			if (bInfo)
			{
				if (const UDynamicMeshComponent* Dm = Cast<UDynamicMeshComponent>(Pp))
				{
					Dm->ProcessMesh([&](const UE::Geometry::FDynamicMesh3& M)
					{
						const UE::Geometry::FDynamicMeshMaterialAttribute* Mid = M.HasAttributes() ? M.Attributes()->GetMaterialID() : nullptr;
						const FVector3d Ctr = M.GetBounds().Center();
						TMap<int32, FIntVector3> Per;   // tris, outward, open edges
						for (int32 T : M.TriangleIndicesItr())
						{
							const int32 Mi = Mid ? Mid->GetValue(T) : 0;
							FIntVector3& E = Per.FindOrAdd(Mi);
							++E.X;
							const FVector3d Tn = M.GetTriNormal(T);
							E.Y += Tn.Dot(M.GetTriCentroid(T) - Ctr) > 0.0 ? 1 : 0;
							const UE::Geometry::FIndex3i Te = M.GetTriEdges(T);
							for (int32 K = 0; K < 3; ++K) { E.Z += M.IsBoundaryEdge(Te[K]) ? 1 : 0; }
						}
						for (const TPair<int32, FIntVector3>& KV : Per)
						{
							UE_LOG(LogBRGoreMH, Display, TEXT("BRMHGORE piece info %s mat %d %s: %d tris, %d facing out (geom normal vs centre), %d open edges"), *Pp->GetName(), KV.Key,
							       *GetNameSafe(Pp->GetMaterial(KV.Key)), KV.Value.X, KV.Value.Y, KV.Value.Z);
						}
					});
				}
			}
			if (!StumpOut.IsNearlyZero())
			{
				FVector D = StumpOut;
				D.Z = FMath::Max(D.Z, 0.2);
				Eye = Tgt + D.GetSafeNormal() * Dist;
			}
			if (!LocalDir.IsNearlyZero() && Pp)
			{
				FVector D = Pp->GetComponentTransform().TransformVectorNoScale(LocalDir.GetSafeNormal());
				D.Z = FMath::Max(D.Z, 0.2);   // never from under the ground
				Eye = Tgt + D.GetSafeNormal() * Dist;
			}
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(W, 0))
			{
				if (!BRGoreMHImpl::GFaceCam.IsValid())
				{
					FActorSpawnParameters Sp;
					Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
					BRGoreMHImpl::GFaceCam = W->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Sp);
				}
				if (ACameraActor* Cam = BRGoreMHImpl::GFaceCam.Get())
				{
					Cam->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
					Cam->SetActorLocationAndRotation(Eye, (Tgt - Eye).Rotation());
					Cam->GetCameraComponent()->SetFieldOfView(Fov);
					PC->SetViewTargetWithBlend(Cam, 0.f);
				}
			}
			UE_LOG(LogBRGoreMH, Display, TEXT("BRMHGORE piece hair look #%d %s at %s"), Look, Bare ? *Bare->GetName() : *Scalp[Look]->GetName(), *Tgt.ToCompactString());
		}
	}));
