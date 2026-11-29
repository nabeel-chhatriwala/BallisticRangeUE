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

DEFINE_LOG_CATEGORY_STATIC(LogBRGoreMH, Log, All);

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
	// face component -> body component (identity when MHRIG attaches the face at the body's origin)
	const FTransform F2B = Face->GetComponentTransform().GetRelativeTransform(Body->GetComponentTransform());
	Out.SetNum(Src.BoneNames.Num());
	for (int32 I = 0; I < Src.BoneNames.Num(); ++I)
	{
		const int32 Bi = Face->GetBoneIndex(Src.BoneNames[I]);
		const FTransform Pose = CS.IsValidIndex(Bi) ? CS[Bi] : Src.BoneRefCS[I];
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

int32 BRGoreMH::AttachHairCards(const AActor* Human, const USkeletalMeshComponent* Face, USceneComponent* Piece, const FTransform& HeadRel)
{
	const USkinnedAsset* M = Face ? Face->GetSkinnedAsset() : nullptr;
	AActor* PieceOwner = Piece ? Piece->GetOwner() : nullptr;
	if (!M || !PieceOwner)
	{
		return 0;
	}
	// the groom components stay with the face on the body: hide them (the hair leaves with the head)
	if (UBRMHFaceComponent* F = Human ? Human->FindComponentByClass<UBRMHFaceComponent>() : nullptr)
	{
		TArray<UPrimitiveComponent*> Hair;
		F->GetHairComponents(Hair);
		for (UPrimitiveComponent* H : Hair)
		{
			if (H)
			{
				H->SetVisibility(false, true);
			}
		}
	}
	FString Txt;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Txt, *(FPaths::ProjectConfigDir() / TEXT("BRData/Human/mh_faces.json"))) ||
	    !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Txt), Root) || !Root.IsValid())
	{
		return 0;
	}
	const TSharedPtr<FJsonObject>* Vs = nullptr;
	if (!Root->TryGetObjectField(TEXT("variants"), Vs) || !Vs)
	{
		return 0;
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
			PieceOwner->AddInstanceComponent(C);
			++N;
		}
		break;
	}
	UE_LOG(LogBRGoreMH, Log, TEXT("BRMHGORE severed head %s: %d hair card meshes on the piece, grooms hidden"), *GetNameSafe(M), N);
	return N;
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
