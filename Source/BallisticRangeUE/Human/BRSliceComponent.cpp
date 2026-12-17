// W7 SLICE: see BRSliceComponent.h.
#include "Human/BRSliceComponent.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRGoreMH.h"
#include "Human/BRMHFaceComponent.h"

#include "AnimationRuntime.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Engine/Texture.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformTime.h"
#include "Human/BRGoreComponent.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRBodyPhysComponent.h"   // W11 MOTION: DetachSubtree on a katana sever
#include "Human/BRBodyPhysConfig.h"
#include "Human/BRHumanAnim.h"
#include "Human/BRSliceGeom.h"
#include "Human/BRVitalsComponent.h"
#include "Human/BRWoundComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Melee/BRMeleeTypes.h"
#include "ReferenceSkeleton.h"
#include "Engine/Texture.h"
#include "Misc/PackageName.h"
#include "Tasks/Task.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogBRSlice, Log, All);
static TAutoConsoleVariable<int32> CVarBRSlicePartHead(TEXT("br.slice.PartHead"), 1, TEXT("W11 FLOAT: 1 (default) = a MetaHuman skull / face cut that keeps the head bone also takes the far-side eyes and the scalp hair; 0 = old behaviour (they hang in the air)."));
static TAutoConsoleVariable<int32> CVarBRSliceCutFrame(TEXT("br.slice.CutFrame"), 1, TEXT("W11 FLOAT: 1 (default) = the stump cap and the clip planes use the bone's frame at the cut; 0 = old (the frame a few frames later: cap off the stump)."));
static TAutoConsoleVariable<int32> CVarBRSlicePieceCapOut(TEXT("br.slice.PieceCapOut"), 1, TEXT("W11 FLOAT: 1 (default) = a katana-severed piece's own cut cap faces out of the piece (it was wound inward and back-face culled: hollow severed heads, open limb sleeves); 0 = old."));
static TAutoConsoleVariable<int32> CVarBRSliceStumpCapOut(TEXT("br.slice.StumpCapOut"), 1, TEXT("W11 FLOAT: 1 (default) = the katana stump cap faces out of the stump (it was wound inward and back-face culled: open neck / limb on the body); 0 = old."));
static TAutoConsoleVariable<int32> CVarBRSlicePieceNow(TEXT("br.slice.PieceNow"), 1, TEXT("W11 FLOAT: 1 (default) = a katana-severed piece spawns where its root bone is now (not where the limb was at the cut); 0 = old behaviour."));

using UE::Geometry::FDynamicMesh3;

struct UBRSliceComponent::FJob
{
	int32 Id = 0;
	double StartT = 0.0;
	std::atomic<bool> bDone{ false };
	BRSliceGeom::FJobIn In;
	BRSliceGeom::FJobOut Out;
	TArray<TWeakObjectPtr<UMaterialInterface>> Mats;
	int32 CapSlot = 0, FlesSlot = 0;
	int32 Stage = 0;
	float MassKg = 0.f;
	bool bPiece = false;
	TWeakObjectPtr<UMaterialInstanceDynamic> CapMid;
	FTransform LeaderXf;
	FVector FarN = FVector::UpVector, PointW = FVector::ZeroVector, AxisW = FVector::ForwardVector, MomentumNs = FVector::ZeroVector;
	FName CapBone;
	TArray<TWeakObjectPtr<USkeletalMeshComponent>> Straddlers, FarWhole;
	TArray<FName> SeverRoots;
	BRSlice::FBladeAnalysis An;
	FTransform CapBoneXf0 = FTransform::Identity;   // W9 MHGORE: the cap bone at the cut (the body falls before the clip is set)
	bool bCapBoneXf0 = false;
	FTransform MHHeadRel = FTransform::Identity;    // W9 MHGORE: the MetaHuman head bone ref -> pose at the cut (hair cards)
	bool bMHHeadRel = false;
	FName PieceBone;                                 // W11 FLOAT: the first severed root bone and its pose at the cut: the piece
	FTransform PieceBoneXf0 = FTransform::Identity;  // spawns where that bone is NOW (the body moved / fell during the worker)
	bool bMHBrowsFar = false;                        // W11 FLOAT: the brows (just above the eyes) on the far side
	bool bMHEyesFar = false, bMHScalpFar = false;    // W11 FLOAT: a cut through the head above the head bone (the head stays on
	                                                 // the body): the eyes / the scalp on the far side leave with the piece
};

namespace BRSliceLocal
{
	bool PoseMatrices(const BRGore::FSkinSource& Src, const USkinnedMeshComponent* Leader, TArray<FMatrix44f>& Out)
	{
		Out.Reset();
		if (!Leader)
		{
			return false;
		}
		const TArray<FTransform>& CS = Leader->GetComponentSpaceTransforms();
		if (CS.Num() == 0)
		{
			return false;
		}
		Out.SetNum(Src.BoneNames.Num());
		for (int32 I = 0; I < Src.BoneNames.Num(); ++I)
		{
			const int32 Bi = Leader->GetBoneIndex(Src.BoneNames[I]);
			const FTransform Pose = CS.IsValidIndex(Bi) ? CS[Bi] : Src.BoneRefCS[I];
			Out[I] = FMatrix44f((Src.BoneRefCS[I].Inverse() * Pose).ToMatrixWithScale());
		}
		return true;
	}
	bool IsDescendant(const USkeletalMeshComponent* B, FName Bone, FName Anc)
	{
		for (FName P = B->GetParentBone(Bone); !P.IsNone(); P = B->GetParentBone(P))
		{
			if (P == Anc)
			{
				return true;
			}
		}
		return false;
	}
	int32 Depth(const USkeletalMeshComponent* B, FName Bone)
	{
		int32 D = 0;
		for (FName P = B->GetParentBone(Bone); !P.IsNone(); P = B->GetParentBone(P))
		{
			++D;
		}
		return D;
	}
	/** MID of Master carrying every parameter value of Src (scalar / vector / texture). */
	UMaterialInstanceDynamic* CloneParams(UMaterialInterface* Src, UMaterialInterface* Master, UObject* Outer)
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Master, Outer);
		TArray<FMaterialParameterInfo> Info;
		TArray<FGuid> Ids;
		Src->GetAllScalarParameterInfo(Info, Ids);
		for (const FMaterialParameterInfo& P : Info)
		{
			float V;
			if (Src->GetScalarParameterValue(P, V)) { M->SetScalarParameterValue(P.Name, V); }
		}
		Info.Reset();
		Src->GetAllVectorParameterInfo(Info, Ids);
		for (const FMaterialParameterInfo& P : Info)
		{
			FLinearColor V;
			if (Src->GetVectorParameterValue(P, V)) { M->SetVectorParameterValue(P.Name, V); }
		}
		Info.Reset();
		Src->GetAllTextureParameterInfo(Info, Ids);
		for (const FMaterialParameterInfo& P : Info)
		{
			UTexture* V = nullptr;
			if (Src->GetTextureParameterValue(P, V) && V) { M->SetTextureParameterValue(P.Name, V); }
		}
		return M;
	}
	FName RootBoneOf(const ABRHumanTarget* T, const USkeletalMeshComponent* C)
	{
		if (BRGoreMH::IsFace(T, C))
		{
			// W9 MHGORE: the MetaHuman face hangs from the neck: its proximal end (neck_01) decides which side of a cut
			// through it is severed (a neck / head cut severs the head, never the body)
			return FName(TEXT("neck_01"));
		}
		return C == T->GetBody() ? FName(TEXT("pelvis")) : C->GetFName();
	}
}

UBRSliceComponent::UBRSliceComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

void UBRSliceComponent::GetComps(TArray<USkeletalMeshComponent*>& Out) const
{
	const ABRHumanTarget* T = GetTarget();
	if (!T)
	{
		return;
	}
	if (T->GetBody())
	{
		Out.Add(T->GetBody());
	}
	for (USkeletalMeshComponent* S : T->GetSections())
	{
		if (S)
		{
			Out.Add(S);
		}
	}
}

void UBRSliceComponent::BeginPlay()
{
	Super::BeginPlay();
	ReparentMaterials();
	TArray<USkeletalMeshComponent*> Cs;
	GetComps(Cs);
	for (USkeletalMeshComponent* C : Cs)
	{
		if (const USkeletalMesh* M = C->GetSkeletalMeshAsset())
		{
			PrewarmList.AddUnique(M);
		}
	}
}

void UBRSliceComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	for (UDynamicMeshComponent* C : CapComps)
	{
		if (C)
		{
			C->DestroyComponent();
		}
	}
	CapComps.Reset();
	Super::EndPlay(Reason);
}

void UBRSliceComponent::ReparentMaterials()
{
	const BRSlice::FCfg& Cfg = BRSlice::Cfg();
	if (!Cfg.bUseClipMasters || bReparented)
	{
		return;
	}
	bReparented = true;
	// -game cannot re-parent an asset instance: swap every slot to a MID of the clip master with the old material's parameters copied
	// (this runs before BLOOD makes its own MIDs from the slot materials)
	TMap<FString, UMaterialInterface*> Loaded;
	TArray<FString> Unmatched;
	TArray<USkeletalMeshComponent*> Cs;
	GetComps(Cs);
	int32 N = 0;
	for (USkeletalMeshComponent* C : Cs)
	{
		for (int32 I = 0; I < C->GetNumMaterials(); ++I)
		{
			UMaterialInterface* Src = C->GetMaterial(I);
			UMaterial* Root = Src ? Src->GetMaterial() : nullptr;
			if (!Root || Cast<UMaterialInstanceDynamic>(Src))
			{
				continue;
			}
			const FString* Clip = Cfg.ClipMasters.Find(Root->GetOutermost()->GetName());
			if (!Clip)
			{
				Unmatched.AddUnique(Root->GetOutermost()->GetName());
				continue;
			}
			UMaterialInterface** Ld = Loaded.Find(*Clip);
			if (!Ld)
			{
				Ld = &Loaded.Add(*Clip, LoadObject<UMaterialInterface>(nullptr, *(*Clip + TEXT(".") + FPackageName::GetShortName(*Clip))));
			}
			if (!*Ld)
			{
				continue;
			}
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(*Ld, this);
			TArray<FMaterialParameterInfo> Info;
			TArray<FGuid> Ids;
			Src->GetAllScalarParameterInfo(Info, Ids);
			for (const FMaterialParameterInfo& P : Info)
			{
				float V;
				if (Src->GetScalarParameterValue(P, V)) { M->SetScalarParameterValue(P.Name, V); }
			}
			Info.Reset();
			Src->GetAllVectorParameterInfo(Info, Ids);
			for (const FMaterialParameterInfo& P : Info)
			{
				FLinearColor V;
				if (Src->GetVectorParameterValue(P, V)) { M->SetVectorParameterValue(P.Name, V); }
			}
			Info.Reset();
			Src->GetAllTextureParameterInfo(Info, Ids);
			for (const FMaterialParameterInfo& P : Info)
			{
				UTexture* V = nullptr;
				if (Src->GetTextureParameterValue(P, V) && V) { M->SetTextureParameterValue(P.Name, V); }
			}
			C->SetMaterial(I, M);
			Keep.Add(M);
			++N;
		}
	}
	UE_LOG(LogBRSlice, Log, TEXT("BRSLICE %s: %d slots swapped to clip-master instances; roots without a clip master: %s"), *GetOwner()->GetName(), N, *FString::Join(Unmatched, TEXT(", ")));
}

void UBRSliceComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	// one CPU skin source per frame (cached per asset; a cut must not pay for it)
	if (PrewarmList.IsValidIndex(PrewarmIdx))
	{
		UBRGoreComponent::SkinSource(PrewarmList[PrewarmIdx++]);
	}
	else if (PrewarmMat < 3)
	{
		// materials a cut needs: loaded once, a few frames after spawn (a synchronous load inside the cut cost 10+ ms)
		static const TCHAR* Paths[3] = { TEXT("/Game/BRHuman/Slice/M_BRS_Wet.M_BRS_Wet"), TEXT("/Game/BRHuman/Materials/M_BRH_Cap.M_BRH_Cap"), TEXT("/Game/BRHuman/Materials/M_BRH_Flesh.M_BRH_Flesh") };
		if (UObject* O = LoadObject<UObject>(nullptr, Paths[PrewarmMat])) { Keep.AddUnique(O); }
		++PrewarmMat;
	}
	for (int32 I = Jobs.Num() - 1; I >= 0; --I)
	{
		if (Jobs[I]->bDone.load())
		{
			if (Jobs[I]->Stage == 0) { LastVisualFinishMs = 0.f; }
			FinishVisual(*Jobs[I]);
			if (Jobs[I]->Stage >= 5)
			{
				Jobs.RemoveAt(I);
			}
		}
	}
	if (Clips.Num() > 0)
	{
		UpdateClips();
	}
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	if (Now < DbgUntil && Now >= DbgNext)
	{
		DbgNext = Now + 0.5;
		if (UPrimitiveComponent* P = DbgPiece.Get())
		{
			UE_LOG(LogBRSlice, Log, TEXT("BRSLICE dbg piece %s at %s extent %s"), *P->GetName(), *P->Bounds.Origin.ToString(), *P->Bounds.BoxExtent.ToString());
		}
		for (UDynamicMeshComponent* Cc : CapComps)
		{
			if (Cc)
			{
				UE_LOG(LogBRSlice, Log, TEXT("BRSLICE dbg cap at %s extent %s rel %s"), *Cc->Bounds.Origin.ToString(), *Cc->Bounds.BoxExtent.ToString(), *Cc->GetRelativeLocation().ToString());
			}
		}
	}
	for (int32 I = Ignoring.Num() - 1; I >= 0; --I)
	{
		UPrimitiveComponent* P = Ignoring[I].Key.Get();
		if (!P)
		{
			Ignoring.RemoveAt(I);
		}
		else if (Now >= Ignoring[I].Value)
		{
			P->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
			Ignoring.RemoveAt(I);
		}
	}
}

ABRHumanTarget* UBRSliceComponent::GetTarget() const
{
	return Cast<ABRHumanTarget>(GetOwner());
}

bool UBRSliceComponent::GetDebugPoint(int32 Which, FVector& Out) const
{
	if (Which == 0)
	{
		if (const UPrimitiveComponent* P = DbgPiece.Get()) { Out = P->Bounds.Origin; return true; }
	}
	else if (CapComps.Num() > 0 && CapComps.Last())
	{
		Out = CapComps.Last()->Bounds.Origin;
		return true;
	}
	return false;
}

FString UBRSliceComponent::Describe() const
{
	return FString::Printf(TEXT("cuts %d, clips %d, caps/inserts %d (alive), jobs %d, last cost %.2f ms (visual start %.2f finish %.2f worker %.1f)"), Cuts, Clips.Num(), CapComps.Num(), Jobs.Num(), LastCostMs,
	                       LastVisualStartMs, LastVisualFinishMs, LastWorkerMs);
}

void UBRSliceComponent::GetAll(UWorld* World, TArray<UBRSliceComponent*>& Out)
{
	for (TActorIterator<ABRHumanTarget> It(World); It; ++It)
	{
		if (UBRSliceComponent* S = It->FindComponentByClass<UBRSliceComponent>())
		{
			Out.Add(S);
		}
	}
}

void UBRSliceComponent::ApplyClip(const FClip& C)
{
	USkeletalMeshComponent* Comp = C.Comp.Get();
	const ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
	if (!Comp || !B)
	{
		return;
	}
	const int32 Bi = B->GetBoneIndex(C.Bone);
	if (Bi == INDEX_NONE)
	{
		return;
	}
	const FTransform Xf = B->GetBoneTransform(Bi);
	const FVector P = Xf.TransformPosition(C.PBone);
	const FVector N = Xf.TransformVectorNoScale(C.NBone).GetSafeNormal();
	const FLinearColor V(N.X, N.Y, N.Z, static_cast<float>(-FVector::DotProduct(P, N)));
	static const FName Names[3] = { TEXT("SlicePlaneA"), TEXT("SlicePlaneB"), TEXT("SlicePlaneC") };
	for (int32 I = 0; I < Comp->GetNumMaterials(); ++I)
	{
		if (UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(Comp->GetMaterial(I)))
		{
			M->SetVectorParameterValue(Names[FMath::Clamp(C.Slot, 0, 2)], V);
		}
	}
}

void UBRSliceComponent::UpdateClips()
{
	for (const FClip& C : Clips)
	{
		ApplyClip(C);
	}
}

bool UBRSliceComponent::ApplyBladeCut(const FBRBladeCut& Cut, FName HitBone, FBRBladeCutResult& Out)
{
	Out = FBRBladeCutResult();
	ABRHumanTarget* T = GetTarget();
	UBRWoundComponent* W = T ? T->FindComponentByClass<UBRWoundComponent>() : nullptr;
	if (!T || !W)
	{
		return false;
	}
	const double T0 = FPlatformTime::Seconds();
	FBRWoundResult R;
	const bool bOk = W->ComputeBladeWound(Cut, HitBone, R);
	BRSlice::FBladeAnalysis An;
	BRSlice::GetLastAnalysis(W, An);
	if (!bOk)
	{
		Out.bDeflected = An.bValid ? An.bDeflected : true;
		return false;
	}
	W->Apply(R);
	Out.bCut = An.DepthCm > 0.05f;
	Out.bSevered = An.bThrough;
	Out.bStuck = An.bStuck;
	Out.DepthCm = An.DepthCm;
	Out.EnergyUsedJ = An.EnergyUsedJ;
	Out.StoppedBy = An.StoppedBy;
	++Cuts;
	const double T1 = FPlatformTime::Seconds();
	if (!An.bThrust && An.DepthCm > 0.5f)
	{
		if (!StartVisual(Cut, An, R))
		{
			ShowGape(An);
		}
	}
	LastVisualStartMs = static_cast<float>((FPlatformTime::Seconds() - T1) * 1000.0);
	LastCostMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
	FString Vit;
	if (const UBRVitalsComponent* V = T->FindComponentByClass<UBRVitalsComponent>())
	{
		Vit = V->Describe(false);
	}
	UE_LOG(LogBRSlice, Log, TEXT("BRSLICE cut %s #%d bone %s: cut %d severed %d stuck %d depth %.1f cm used %.0f J by %s | gt %.2f ms (visual start %.2f) | vitals: %s"), *T->GetName(), Cuts,
	       *HitBone.ToString(), Out.bCut, Out.bSevered, Out.bStuck, Out.DepthCm, Out.EnergyUsedJ, *Out.StoppedBy.ToString(), LastCostMs, LastVisualStartMs, *Vit);
	return true;
}

bool UBRSliceComponent::StartVisual(const FBRBladeCut& Cut, const BRSlice::FBladeAnalysis& An, const FBRWoundResult& R)
{
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
	if (!B)
	{
		return false;
	}
	const BRSlice::FCfg& Cfg = BRSlice::Cfg();
	TArray<USkeletalMeshComponent*> Cs;
	GetComps(Cs);
	UBRMHFaceComponent* MHComp = nullptr;
	USkeletalMeshComponent* MHFace = BRGoreMH::FaceMesh(T, &MHComp);   // W9 MHGORE: the MetaHuman face is one more section
	if (MHFace)
	{
		Cs.AddUnique(MHFace);
		if (USkeletalMeshComponent* Old = MHComp ? MHComp->GetReplacedHead() : nullptr)
		{
			Cs.Remove(Old);   // the MakeHuman head under the face (hidden by render flags, still "visible") is not cut
		}
	}
	const FVector P0 = An.PointW, N = An.NormalW, Axis = An.AxisW, Lat = An.LatW;
	struct FSec
	{
		USkeletalMeshComponent* C = nullptr;
		FName Root;
		FVector RootPos = FVector::ZeroVector;
		bool bStraddle = false, bCuttable = false;
		double Smin = 0, Smax = 0, Zmin = 0, Zmax = 0;
	};
	TArray<FSec> Secs;
	for (USkeletalMeshComponent* C : Cs)
	{
		if (!C->IsVisible() || !C->GetSkeletalMeshAsset() || Hidden.Contains(C))
		{
			continue;
		}
		FSec S;
		S.C = C;
		S.Root = BRSliceLocal::RootBoneOf(T, C);
		S.RootPos = B->GetBoneIndex(S.Root) != INDEX_NONE ? B->GetBoneLocation(S.Root) : C->Bounds.Origin;
		// real extent of the section: the CPU-skinned vertices of its mesh (a follower's component bounds are the whole body's)
		S.Smin = S.Zmin = 1e9;
		S.Smax = S.Zmax = -1e9;
		double Lmin = 1e9, Lmax = -1e9, SlabLmin = 1e9, SlabLmax = -1e9, SlabZmax = -1e9;
		int32 SlabN = 0;
		BRGore::FSkinSourcePtr Src = UBRGoreComponent::SkinSource(C->GetSkeletalMeshAsset());
		TArray<FMatrix44f> Sk;
		const FTransform BXf = B->GetComponentTransform();
		if (Src.IsValid() && (C == MHFace ? BRGoreMH::PoseMatrices(*Src, C, B, Sk) : BRSliceLocal::PoseMatrices(*Src, B, Sk)))
		{
			const FVector3f Nl(BXf.InverseTransformVectorNoScale(N)), Al(BXf.InverseTransformVectorNoScale(Axis)), Ll(BXf.InverseTransformVectorNoScale(Lat));
			const FVector3f Pl(BXf.InverseTransformPosition(P0));
			for (int32 V = 0; V < Src->Pos.Num(); V += 2)
			{
				FVector3f Q(0.f);
				for (int32 K = 0; K < 4; ++K)
				{
					const float Wt = Src->Weights[V][K];
					if (Wt > 0.f && Sk.IsValidIndex(Src->Bones[V][K]))
					{
						Q += Sk[Src->Bones[V][K]].TransformPosition(Src->Pos[V]) * Wt;
					}
				}
				const FVector3f D = Q - Pl;
				const double Sv = FVector3f::DotProduct(D, Nl), Zv = FVector3f::DotProduct(D, Al), Lv = FVector3f::DotProduct(D, Ll);
				S.Smin = FMath::Min(S.Smin, Sv); S.Smax = FMath::Max(S.Smax, Sv);
				S.Zmin = FMath::Min(S.Zmin, Zv); S.Zmax = FMath::Max(S.Zmax, Zv);
				Lmin = FMath::Min(Lmin, Lv); Lmax = FMath::Max(Lmax, Lv);
				if (FMath::Abs(Sv) < 2.5)   // the vertices around the plane approximate the cross-section the cut has to cover
				{
					++SlabN;
					SlabLmin = FMath::Min(SlabLmin, Lv); SlabLmax = FMath::Max(SlabLmax, Lv); SlabZmax = FMath::Max(SlabZmax, Zv);
				}
			}
		}
		S.bStraddle = S.Smin < -0.3 && S.Smax > 0.3;
		// the sheet must cover the section completely: its whole width along the edge and all of its depth along the travel
		// W11 FLOAT: the MetaHuman face, now posed correctly (BRGoreMH::PoseMatrices), measures its neck slab with the jaw / ear
		// flare in it: 1-3 cm deeper than the anatomical neck the blade went THROUGH; with the old stale pose it collapsed and
		// passed by accident. A through cut of the face section gets the extra margin.
		static IConsoleVariable* FullPoseVar = IConsoleManager::Get().FindConsoleVariable(TEXT("br.mhgore.FullPose"));   // rollback with it
		const double DepthTol = (C == MHFace && An.bThrough && (!FullPoseVar || FullPoseVar->GetInt() != 0)) ? 6.0 : 2.0;
		S.bCuttable = S.bStraddle && SlabN >= 3 && SlabZmax <= An.DepthCm + DepthTol && SlabLmin >= An.L0 - 1.5 && SlabLmax <= An.L1 + 1.5;
		Secs.Add(S);
	}
	// primary: the cuttable section with the shallowest root bone
	const FSec* Primary = nullptr;
	for (const FSec& S : Secs)
	{
		if (S.bCuttable && (!Primary || BRSliceLocal::Depth(B, S.Root) < BRSliceLocal::Depth(B, Primary->Root)))
		{
			Primary = &S;
		}
	}
	if (!Primary)
	{
		for (const FSec& S : Secs)
		{
			UE_LOG(LogBRSlice, Log, TEXT("BRSLICE   section %s: plane [%.1f %.1f] depth [%.1f %.1f] straddle %d"), *S.C->GetName(), S.Smin, S.Smax, S.Zmin, S.Zmax, S.bStraddle);
		}
		UE_LOG(LogBRSlice, Log, TEXT("BRSLICE visual %s: no section is crossed completely by the sheet (depth %.1f)"), *T->GetName(), An.DepthCm);
		return false;
	}
	double Sroot = FVector::DotProduct(Primary->RootPos - P0, N);
	if (FMath::Abs(Sroot) < 0.5)
	{
		Sroot = FVector::DotProduct(Primary->C->Bounds.Origin - P0, N);
	}
	const FVector FarN = Sroot > 0.0 ? -N : N;
	TSharedPtr<FJob, ESPMode::ThreadSafe> J = MakeShared<FJob, ESPMode::ThreadSafe>();
	J->Id = Cuts;
	J->StartT = FPlatformTime::Seconds();
	J->An = An;
	J->FarN = FarN;
	J->PointW = P0;
	J->AxisW = Axis;
	J->MomentumNs = R.W.MomentumDepositedNs;
	J->LeaderXf = B->GetComponentTransform();
	TArray<USkeletalMeshComponent*> Included;
	for (const FSec& S : Secs)
	{
		if (S.bCuttable)
		{
			J->Straddlers.Add(S.C);
			Included.Add(S.C);
		}
		else if (!S.bStraddle && FVector::DotProduct(S.RootPos - P0, FarN) > 0.0)
		{
			for (const FSec& A : Secs)
			{
				if (A.bCuttable && A.Root != S.Root && BRSliceLocal::IsDescendant(B, S.Root, A.Root))
				{
					J->FarWhole.Add(S.C);
					Included.Add(S.C);
					break;
				}
			}
		}
	}
	// material table + pose inputs
	TArray<UMaterialInterface*> Mats;
	for (USkeletalMeshComponent* C : Included)
	{
		const USkeletalMesh* M = C->GetSkeletalMeshAsset();
		BRGore::FSkinSourcePtr Src = UBRGoreComponent::SkinSource(M);
		if (!Src.IsValid())
		{
			UE_LOG(LogBRSlice, Warning, TEXT("BRSLICE visual: no skin source for %s"), *GetNameSafe(M));
			return false;
		}
		BRGore::FPoseInput Sk, Rs;
		Sk.Src = Rs.Src = Src;
		if (!(C == MHFace ? BRGoreMH::PoseMatrices(*Src, C, B, Sk.Skin) : BRSliceLocal::PoseMatrices(*Src, B, Sk.Skin)))
		{
			return false;
		}
		Rs.Skin = Sk.Skin;
		const int32 Base = Mats.Num();
		const int32 NSlots = FMath::Max(M->GetMaterials().Num(), 0);
		int32 MaxSlot = NSlots - 1;
		for (const int32 Sl : Src->TriSlot)
		{
			MaxSlot = FMath::Max(MaxSlot, Sl);
		}
		for (int32 I = 0; I <= MaxSlot; ++I)
		{
			Mats.Add(C->GetMaterial(I));
			const FString Nm = Src->SlotNames.IsValidIndex(I) ? Src->SlotNames[I].ToString().ToLower() : FString();
			const bool bSkin = Nm.Contains(TEXT("skin")) || (C == MHFace && BRGoreMH::IsSkinSlotName(Src->SlotNames.IsValidIndex(I) ? Src->SlotNames[I] : NAME_None));
			Sk.SlotMap.Add(bSkin ? Base + I : -1);
			Rs.SlotMap.Add(bSkin ? -1 : Base + I);
		}
		J->In.SkinIn.Add(MoveTemp(Sk));
		J->In.RestIn.Add(MoveTemp(Rs));
	}
	UMaterialInterface* CapBase = LoadObject<UMaterialInterface>(nullptr, *Cfg.CapMaterial);
	UMaterialInterface* Flesh = LoadObject<UMaterialInterface>(nullptr, *Cfg.FleshMaterial);
	UMaterialInstanceDynamic* CapMid = CapBase ? UMaterialInstanceDynamic::Create(CapBase, this) : nullptr;
	if (CapMid)
	{
		CapMid->SetScalarParameterValue(TEXT("Wetness"), 0.95f);
		CapMid->SetScalarParameterValue(TEXT("BloodAll"), 0.12f);
		Keep.Add(CapMid);
	}
	J->CapSlot = Mats.Num();
	Mats.Add(CapMid);
	J->FlesSlot = Mats.Num();
	Mats.Add(Flesh);
	for (UMaterialInterface* M : Mats)
	{
		J->Mats.Add(M);
	}
	J->CapMid = CapMid;
	const FTransform Xf = B->GetComponentTransform();
	J->In.PlaneP = FVector3d(Xf.InverseTransformPosition(P0));
	J->In.FarN = FVector3d(Xf.InverseTransformVectorNoScale(FarN)).GetSafeNormal();
	J->In.CapSlot = J->CapSlot;
	J->In.bPieceCapOut = CVarBRSlicePieceCapOut.GetValueOnGameThread() != 0;   // W11 FLOAT
	J->In.bStumpCapOut = CVarBRSliceStumpCapOut.GetValueOnGameThread() != 0;   // W11 FLOAT
	J->In.LeaderToWorld = Xf;
	J->In.TexelCm = Cfg.CapTexelCm;
	J->In.SkinCm = Cfg.SkinCm;
	J->In.MaxRes = Cfg.CapMaxRes;
	J->In.Seed = static_cast<uint32>(Cuts * 7919 + 13);
	if (UBRWoundComponent* Wc = T->FindComponentByClass<UBRWoundComponent>())
	{
		J->In.Anatomy = Wc->GetAnatomy();
		const FBRAnatomyDef& Ad = BRWoundData::Get().Anatomy;
		const FName* Area = Ad.SegmentAreas.Find(Wc->SegmentOf(T->BodyBoneFor(T->NearestBone(P0))));
		const float* Fat = Area ? Ad.FatCm.Find(*Area) : nullptr;
		J->In.FatCm = FMath::Max(0.2f, Fat ? *Fat : 1.0f);
	}
	J->CapBone = T->BodyBoneFor(T->NearestBone(P0));
	if (MHFace)
	{
		J->bMHHeadRel = BRGoreMH::HeadRel(MHFace, B, J->MHHeadRel);   // W9 MHGORE
		// W11 FLOAT: which head features are on the far side of the blade (eyes: both eye joints; scalp: the crown, 12 cm
		// beyond the head joint along neck -> head). Used when the cut keeps the head bone on the body (skull / face cuts).
		const int32 El = MHFace->GetBoneIndex(TEXT("FACIAL_L_Eye")), Er = MHFace->GetBoneIndex(TEXT("FACIAL_R_Eye"));
		if (El != INDEX_NONE && Er != INDEX_NONE)
		{
			const FVector Em = 0.5 * (MHFace->GetBoneLocation(MHFace->GetBoneName(El)) + MHFace->GetBoneLocation(MHFace->GetBoneName(Er)));
			J->bMHEyesFar = FVector::DotProduct(Em - P0, FarN) > -0.5;
		}
		if (B->GetBoneIndex(TEXT("head")) != INDEX_NONE && B->GetBoneIndex(TEXT("neck_02")) != INDEX_NONE)
		{
			const FVector Hd = B->GetBoneLocation(TEXT("head")), Nk = B->GetBoneLocation(TEXT("neck_02"));
			const FVector Up = (Hd - Nk).GetSafeNormal();
			const FVector Crown = Hd + Up * 12.0;
			J->bMHScalpFar = FVector::DotProduct(Crown - P0, FarN) > 0.0;
			if (El != INDEX_NONE && Er != INDEX_NONE)
			{
				const FVector Brow = 0.5 * (MHFace->GetBoneLocation(MHFace->GetBoneName(El)) + MHFace->GetBoneLocation(MHFace->GetBoneName(Er))) + Up * 2.5;
				J->bMHBrowsFar = FVector::DotProduct(Brow - P0, FarN) > 0.0;
			}
		}
	}
	if (B->GetBoneIndex(J->CapBone) != INDEX_NONE)
	{
		J->CapBoneXf0 = B->GetBoneTransform(B->GetBoneIndex(J->CapBone));   // W9 MHGORE
		J->bCapBoneXf0 = true;
	}
	// bones that leave the body: far bones under a straddler root whose parent stays near
	for (int32 Bi = 1; Bi < B->GetNumBones(); ++Bi)
	{
		const FName Bn = B->GetBoneName(Bi);
		const FName Par = B->GetParentBone(Bn);
		if (Par.IsNone() || !B->GetBodyInstance(Bn))
		{
			continue;
		}
		if (FVector::DotProduct(B->GetBoneLocation(Bn) - P0, FarN) <= 0.0 || FVector::DotProduct(B->GetBoneLocation(Par) - P0, FarN) > 0.0)
		{
			continue;
		}
		for (const TWeakObjectPtr<USkeletalMeshComponent>& Sw : J->Straddlers)
		{
			const USkeletalMeshComponent* S = Sw.Get();
			if (!S)
			{
				continue;
			}
			const FName Root = BRSliceLocal::RootBoneOf(T, S);
			if (Bn == Root || BRSliceLocal::IsDescendant(B, Bn, Root))
			{
				J->SeverRoots.AddUnique(Bn);
				break;
			}
		}
	}
	if (J->SeverRoots.Num() > 0 && B->GetBoneIndex(J->SeverRoots[0]) != INDEX_NONE)
	{
		J->PieceBone = J->SeverRoots[0];   // W11 FLOAT
		J->PieceBoneXf0 = B->GetBoneTransform(B->GetBoneIndex(J->PieceBone));
	}
	Jobs.Add(J);
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [J]()
	{
		BRSliceGeom::Run(J->In, J->Out);
		J->bDone.store(true);
	});
	return true;
}

void UBRSliceComponent::FinishVisual(FJob& J)
{
	const int32 Stage = J.Stage++;   // the finishing work is spread over five frames (a 27 ms frame was a visible hitch)
	const double T0 = FPlatformTime::Seconds();
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	const BRSliceGeom::FJobOut& O = J.Out;
	if (!B || !D)
	{
		return;
	}
	LastWorkerMs = static_cast<float>(O.WorkerMs);
	if (!O.bOk)
	{
		J.Stage = 99;
		UE_LOG(LogBRSlice, Warning, TEXT("BRSLICE visual %s: worker failed: %s"), *T->GetName(), *O.Why);
		return;
	}
	if (Stage == 0)
	{
	// cap texture
	UTexture2D* Tex = UTexture2D::CreateTransient(O.W, O.H, PF_B8G8R8A8);
	if (Tex && Tex->GetPlatformData() && Tex->GetPlatformData()->Mips.Num() > 0)
	{
		FTexture2DMipMap& Mip = Tex->GetPlatformData()->Mips[0];
		void* Data = Mip.BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Data, O.Pix.GetData(), sizeof(FColor) * O.Pix.Num());
		Mip.BulkData.Unlock();
		Tex->NeverStream = true;
		Tex->MipGenSettings = TMGS_NoMipmaps;
		Tex->SRGB = true;
		Tex->Filter = TF_Bilinear;
		Tex->AddressX = Tex->AddressY = TA_Clamp;
		Tex->UpdateResource();
		Keep.Add(Tex);
		if (BRSlice::Cfg().bDumpCap)
		{
			TArray64<uint8> Png;
			FImageUtils::PNGCompressImageArray(O.W, O.H, TArrayView64<const FColor>(O.Pix.GetData(), O.Pix.Num()), Png);
			const FString Path = FPaths::ProjectSavedDir() / TEXT("BRSlice") / FString::Printf(TEXT("cap_%d_%dx%d.png"), Cuts, O.W, O.H);
			FFileHelper::SaveArrayToFile(Png, *Path);
			if (O.NormPix.Num() == O.Pix.Num())
			{
				TArray64<uint8> Pn;
				FImageUtils::PNGCompressImageArray(O.W, O.H, TArrayView64<const FColor>(O.NormPix.GetData(), O.NormPix.Num()), Pn);
				FFileHelper::SaveArrayToFile(Pn, *(FPaths::ProjectSavedDir() / TEXT("BRSlice") / FString::Printf(TEXT("capN_%d.png"), Cuts)));
			}
			UE_LOG(LogBRSlice, Log, TEXT("BRSLICE cap texture dumped to %s"), *Path);
		}
		if (UMaterialInstanceDynamic* M = J.CapMid.Get())
		{
			M->SetTextureParameterValue(TEXT("CapTex"), Tex);
		}
		if (O.NormPix.Num() == O.Pix.Num())
		{
			UTexture2D* Nt = UTexture2D::CreateTransient(O.W, O.H, PF_B8G8R8A8);
			if (Nt && Nt->GetPlatformData() && Nt->GetPlatformData()->Mips.Num() > 0)
			{
				FTexture2DMipMap& Mn = Nt->GetPlatformData()->Mips[0];
				void* Dn = Mn.BulkData.Lock(LOCK_READ_WRITE);
				FMemory::Memcpy(Dn, O.NormPix.GetData(), sizeof(FColor) * O.NormPix.Num());
				Mn.BulkData.Unlock();
				Nt->NeverStream = true;
				Nt->MipGenSettings = TMGS_NoMipmaps;
				Nt->SRGB = false;
				Nt->CompressionSettings = TC_Normalmap;
				Nt->Filter = TF_Bilinear;
				Nt->AddressX = Nt->AddressY = TA_Clamp;
				Nt->UpdateResource();
				Keep.Add(Nt);
				if (UMaterialInstanceDynamic* M = J.CapMid.Get())
				{
					M->SetTextureParameterValue(TEXT("CapNormalTex"), Nt);
				}
			}
		}
	}
	}
	if (Stage == 1)
	{
	{
		const UE::Geometry::FAxisAlignedBox3d Bs = O.Severed->GetBounds(), Bc = O.SurvivorCap.IsValid() ? O.SurvivorCap->GetBounds() : UE::Geometry::FAxisAlignedBox3d::Empty();
		UE_LOG(LogBRSlice, Log, TEXT("BRSLICE   piece bounds min %s max %s | cap bounds min %s max %s | leader origin %s"), *Bs.Min.ToString(), *Bs.Max.ToString(), *Bc.Min.ToString(), *Bc.Max.ToString(), *J.LeaderXf.GetLocation().ToString());
	}
	// the severed piece
	double VolCm3 = O.VolCm3;
	if (VolCm3 < 50.0)   // open / inverted shell (hand + forearm weld): estimate from the bounds
	{
		const UE::Geometry::FAxisAlignedBox3d Bb = O.Severed->GetBounds();
		VolCm3 = FMath::Max(50.0, Bb.Volume() * 0.35);
	}
	const float MassKg = static_cast<float>(FMath::Clamp(VolCm3 * 1.01e-3, 0.05, 80.0));
	J.MassKg = MassKg;
	FBRFragmentDesc Desc;
	Desc.MatId = TEXT("human_flesh");
	Desc.Arch = BRData::ResolveMaterial(Desc.MatId, EBRDestMat::Soft).Archetype;
	for (const TWeakObjectPtr<UMaterialInterface>& M : J.Mats)
	{
		Desc.Materials.Add(M.Get());
	}
	Desc.InteriorSlot = J.FlesSlot;
	Desc.MassKg = MassKg;
	Desc.bFx = false;
	FVector Vel = FVector::ZeroVector;
	T->GetBodyCenterOfMass(&Vel, nullptr);
	Vel += J.MomentumNs / FMath::Max(1.f, MassKg) * 100.f * 0.35f;
	FDynamicMesh3 Copy = *O.Severed;
	FTransform Xf(J.LeaderXf.GetRotation(), J.LeaderXf.GetLocation());
	if (CVarBRSlicePieceNow.GetValueOnGameThread() != 0 && !J.PieceBone.IsNone() && B && B->GetBoneIndex(J.PieceBone) != INDEX_NONE)
	{
		// W11 FLOAT: the piece's mesh is posed at the cut; the body kept moving (falling) for the frames the worker took:
		// move it rigidly with its root bone (cut pose -> now) instead of popping it in the air where the limb was
		FTransform Delta = J.PieceBoneXf0.Inverse() * B->GetBoneTransform(B->GetBoneIndex(J.PieceBone));
		Delta.SetScale3D(FVector::OneVector);
		Xf = Xf * Delta;
		Xf.SetScale3D(FVector::OneVector);
	}
	UDynamicMeshComponent* Piece = D->SpawnFragment(MoveTemp(Copy), Xf, Vel, FVector::ZeroVector, Desc, true);
	DbgPiece = Piece;
	J.bPiece = Piece != nullptr;
	DbgCapCenter = J.LeaderXf.TransformPosition(FVector(0.5 * (O.CapMin + O.CapMax)));
	DbgFarN = J.FarN;
	DbgUntil = GetWorld()->GetTimeSeconds() + 3.0;
	DbgNext = 0.0;
	if (Piece)
	{
		Piece->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
		Ignoring.Add(TPair<TWeakObjectPtr<UPrimitiveComponent>, double>(Piece, GetWorld()->GetTimeSeconds() + 0.45));
		// W9 MHGORE: a severed MetaHuman head takes its hair (grooms / cards) with it
		USkeletalMeshComponent* MHFace = BRGoreMH::FaceMesh(T);
		bool bHeadGone = false;
		for (const FName& Rt : J.SeverRoots)
		{
			bHeadGone |= Rt == FName(TEXT("head")) || BRSliceLocal::IsDescendant(B, TEXT("head"), Rt);
		}
		const bool bPartHead = CVarBRSlicePartHead.GetValueOnGameThread() != 0 && !bHeadGone && J.bMHScalpFar;   // W11 FLOAT
		if (MHFace && J.Straddlers.Contains(MHFace) && (bHeadGone || bPartHead))
		{
			// W11 FLOAT: a skull cut takes the scalp hair (and the brows / lashes when they are on the far side); a decapitation
			// takes everything (hair, brows, lashes, beard, mustache)
			TArray<FName> Slots = {FName(TEXT("hair")), FName(TEXT("fuzz"))};
			if (J.bMHBrowsFar || J.bMHEyesFar)
			{
				Slots.Add(FName(TEXT("eyebrows")));
			}
			if (J.bMHEyesFar)
			{
				Slots.Add(FName(TEXT("eyelashes")));
			}
			const int32 Nh = J.bMHHeadRel ? BRGoreMH::AttachHairCards(T, MHFace, Piece, J.MHHeadRel * Xf, bHeadGone ? nullptr : &Slots) : 0;   // cards' world transform at the cut
			UE_LOG(LogBRSlice, Log, TEXT("BRSLICE   MetaHuman head %s: %d hair grooms / card meshes follow the piece"), bHeadGone ? TEXT("severed") : TEXT("skull cut (scalp on the piece, W11 FLOAT)"), Nh);
		}
	}
	}
	if (Stage == 2)
	{
	// the cap on the stump: a rigid dynamic mesh on the nearest simulated bone
	const int32 Bi = B->GetBoneIndex(J.CapBone);
	if (BRSlice::Cfg().bSurvivorCap && O.SurvivorCap.IsValid() && Bi != INDEX_NONE && B->GetComponentSpaceTransforms().IsValidIndex(Bi))
	{
		FDynamicMesh3 Cap = *O.SurvivorCap;
		FTransform BoneCS = B->GetComponentSpaceTransforms()[Bi];
		if (J.bCapBoneXf0 && CVarBRSliceCutFrame.GetValueOnGameThread() != 0)
		{
			// W11 FLOAT: the cap's vertices are in the body's component space AT THE CUT; the body kept moving (falling) for the
			// frames the worker took, so the bone's frame NOW put the cap tens of cm off the stump (floating beside the neck /
			// buried in the ground): use the bone's frame at the cut
			BoneCS = J.CapBoneXf0 * J.LeaderXf.Inverse();
		}
		BoneCS.SetScale3D(FVector::OneVector);   // the socket attach ignores scale: the local coordinates must not carry it
		for (int32 V : Cap.VertexIndicesItr())
		{
			Cap.SetVertex(V, FVector3d(BoneCS.InverseTransformPosition(FVector(Cap.GetVertex(V)))));
		}
		UDynamicMeshComponent* C = NewObject<UDynamicMeshComponent>(GetOwner(), NAME_None, RF_Transient);
		UBRDestructionSubsystem::SetupDrawPath(C, false);
		C->SetMesh(MoveTemp(Cap));
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(true);
		C->SetMaterial(0, J.CapMid.Get());
		C->SetupAttachment(B, J.CapBone);
		C->RegisterComponent();
		C->AttachToComponent(B, FAttachmentTransformRules::SnapToTargetNotIncludingScale, J.CapBone);
		CapComps.Add(C);
	}
	}
	if (Stage == 3)
	{
	// the survivor: clip the straddlers, hide the whole sections that left with the piece
	static const FName ClipName(TEXT("SlicePlaneA"));
	for (const TWeakObjectPtr<USkeletalMeshComponent>& Sw : J.Straddlers)
	{
		USkeletalMeshComponent* S = Sw.Get();
		if (!S)
		{
			continue;
		}
		bool bHasParam = false;
		const BRSlice::FCfg& Cfg2 = BRSlice::Cfg();
		if (BRGoreMH::IsFace(T, S) || S->ComponentHasTag(TEXT("BRMHTestFace")))
		{
			// W9 MHGORE: MetaHuman skin -> its clip instances (SlicePlaneA/B/C). The head went with the piece when the cut
			// released the head bone (or an ancestor of it) from the body (decided at the cut, the body may be falling now)
			bool bHeadGone = false;
			for (const FName& Rt : J.SeverRoots)
			{
				bHeadGone |= Rt == FName(TEXT("head")) || BRSliceLocal::IsDescendant(B, TEXT("head"), Rt);
			}
			// W11 FLOAT: a skull / face cut that keeps the head bone: the eyes (and lashes, teeth) on the far side went with the
			// piece too -- else they hang in the air over the clipped face
			BRGoreMH::PrepareClip(S, bHeadGone || (CVarBRSlicePartHead.GetValueOnGameThread() != 0 && J.bMHEyesFar), this);
			UBRMHFaceComponent* Mc = T->FindComponentByClass<UBRMHFaceComponent>();
			USkeletalMeshComponent* Old = Mc ? Mc->GetReplacedHead() : nullptr;
			if (Old && bHeadGone)
			{
				Old->SetVisibility(false, true);   // what MHRIG kept of the old head (its hair without a groom) left with the head
			}
		}
		for (int32 I = 0; I < S->GetNumMaterials(); ++I)
		{
			UMaterialInterface* M = S->GetMaterial(I);
			if (!M)
			{
				continue;
			}
			FLinearColor Dummy;
			if (!M->GetVectorParameterValue(FHashedMaterialParameterInfo(ClipName), Dummy))
			{
				// BLOOD put a material without clip planes on this slot (its test skin / cloth): clone its live parameters onto the clip master
				const UMaterial* Root = M->GetMaterial();
				const bool bCloth = Root && Root->GetName().Contains(TEXT("Cloth"));
				const bool bSkin = Root && Root->GetName().Contains(TEXT("Skin"));
				if (bCloth || bSkin)
				{
					const FString* Path = nullptr;
					for (const TPair<FString, FString>& KV : Cfg2.ClipMasters)
					{
						if (KV.Key.Contains(bCloth ? TEXT("Cloth") : TEXT("Skin"))) { Path = &KV.Value; }
					}
					UMaterialInterface* Master = Path ? LoadObject<UMaterialInterface>(nullptr, *(*Path + TEXT(".") + FPackageName::GetShortName(*Path))) : nullptr;
					if (Master)
					{
						UMaterialInstanceDynamic* Nm = BRSliceLocal::CloneParams(M, Master, this);
						S->SetMaterial(I, Nm);
						Keep.Add(Nm);
						M = Nm;
					}
				}
			}
			if (M && M->GetVectorParameterValue(FHashedMaterialParameterInfo(ClipName), Dummy))
			{
				bHasParam = true;
			}
			if (M && !Cast<UMaterialInstanceDynamic>(M))
			{
				S->CreateDynamicMaterialInstance(I, M);
			}
		}
		FClip C;
		C.Comp = S;
		C.Bone = J.CapBone;
		const int32 Cb = B->GetBoneIndex(C.Bone);
		if (Cb == INDEX_NONE)
		{
			continue;
		}
		// W11 FLOAT: every clip plane in the cap bone's frame AT THE CUT (the MetaHuman face already did): the current frame put
		// the plane off by the body's motion since the cut and left a strip of the severed limb on the invisible bones
		const FTransform BX = J.bCapBoneXf0 && CVarBRSliceCutFrame.GetValueOnGameThread() != 0 ? J.CapBoneXf0 : B->GetBoneTransform(Cb);
		C.PBone = BX.InverseTransformPosition(J.PointW);
		C.NBone = BX.InverseTransformVectorNoScale(-J.FarN);
		if (J.bCapBoneXf0 && (BRGoreMH::IsFace(T, S) || S->ComponentHasTag(TEXT("BRMHTestFace"))))
		{
			// W9 MHGORE: the cut plane in the cap bone's frame AT THE CUT (by now the body has fallen for ~0.4 s: the current
			// bone frame would put the plane tens of cm off and leave the whole head on the stump)
			C.PBone = J.CapBoneXf0.InverseTransformPosition(J.PointW);
			C.NBone = J.CapBoneXf0.InverseTransformVectorNoScale(-J.FarN);
		}
		int32 Used = 0;
		for (const FClip& E : Clips)
		{
			if (E.Comp == S)
			{
				++Used;
			}
		}
		C.Slot = FMath::Min(Used, 2);
		Clips.Add(C);
		ApplyClip(C);
		if (!bHasParam)
		{
			for (int32 I = 0; I < S->GetNumMaterials(); ++I)
			{
				UMaterialInterface* M = S->GetMaterial(I);
				UE_LOG(LogBRSlice, Log, TEXT("BRSLICE   %s slot %d: %s (%s) root %s"), *S->GetName(), I, *GetNameSafe(M), M ? *M->GetClass()->GetName() : TEXT("-"), M && M->GetMaterial() ? *M->GetMaterial()->GetName() : TEXT("-"));
			}
			UE_LOG(LogBRSlice, Warning, TEXT("BRSLICE visual %s: section %s has no SlicePlaneA parameter (clip masters not applied): the stump keeps the severed half visible"), *T->GetName(), *S->GetName());
		}
	}
	for (const TWeakObjectPtr<USkeletalMeshComponent>& Fw : J.FarWhole)
	{
		if (USkeletalMeshComponent* S = Fw.Get())
		{
			S->SetVisibility(false, true);
			Hidden.AddUnique(S);
		}
	}
	}
	if (Stage == 4)
	{
	for (const FName& Root : J.SeverRoots)
	{
		if (BRSlice::Cfg().bBroadcastSever)
		{
			T->OnSever.Broadcast(Root, nullptr);
		}
		else
		{
			UE_LOG(LogBRSlice, Log, TEXT("BRSLICE sever broadcast for %s skipped (slice.json sever.broadcast = false)"), *Root.ToString());
			// W11 MOTION: the cut-off limb / head used to stay in the ragdoll (simulated, colliding, invisible): the body could
			// stand or lie propped on it. Its bodies now leave the simulation; its bones stay attached with the animated pose
			// (no "rod"). Rollback: reactions.json sever.sliceDetach false (or br.human.W11Motion 0).
			if (UBRBodyPhysComponent* Bp = T->FindComponentByClass<UBRBodyPhysComponent>())
			{
				if (BRW11Motion(BRBodyPhysCfg().bSliceDetach))
				{
					const bool bOk = Bp->HandleSliceSever(Root);
					UE_LOG(LogBRSlice, Log, TEXT("BRSLICE %s: ragdoll bodies of %s detached (%s)"), *T->GetName(), *Root.ToString(), bOk ? TEXT("ok") : TEXT("none / not set up"));
				}
			}
		}
	}
	// intestines / organs spill from an opened abdomen
	for (const BRSlice::FCutStruct& S : J.An.Structs)
	{
		if (S.Tissue == TEXT("bowel") && S.AreaCm2 > 4.f)
		{
			SpawnBowel(J.An, -J.AxisW);
			break;
		}
	}
	}
	{
		const float StageMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
		LastVisualFinishMs = FMath::Max(LastVisualFinishMs, StageMs);
		UE_LOG(LogBRSlice, Log, TEXT("BRSLICE finish stage %d: %.2f ms game thread"), Stage, StageMs);
	}
	if (Stage == 4)
	{
	UE_LOG(LogBRSlice, Log, TEXT("BRSLICE visual %s: piece %.2f kg (%d tris, vol %.0f cm3), cap %d tris %dx%d, %d straddlers clipped, %d sections hidden, %d sever roots, worker %.1f ms, latency %.0f ms, finish gt %.2f ms%s"),
	       *T->GetName(), J.MassKg, O.SeveredTris, O.VolCm3, O.CapTris, O.W, O.H, J.Straddlers.Num(), J.FarWhole.Num(), J.SeverRoots.Num(), O.WorkerMs,
	       (FPlatformTime::Seconds() - J.StartT) * 1000.0, LastVisualFinishMs, J.bPiece ? TEXT("") : TEXT(" (fragment queued)"));
	}
}

UMaterialInstanceDynamic* UBRSliceComponent::MakeWetMid(UTexture* Tex, float Roughness)
{
	UMaterialInterface* Wet = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRHuman/Slice/M_BRS_Wet.M_BRS_Wet"));
	if (!Wet)
	{
		Wet = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRHuman/Materials/M_BRH_Organ.M_BRH_Organ"));
	}
	UMaterialInstanceDynamic* M = Wet ? UMaterialInstanceDynamic::Create(Wet, this) : nullptr;
	if (M)
	{
		M->SetTextureParameterValue(TEXT("BaseTex"), Tex);
		M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
		M->SetVectorParameterValue(TEXT("OrganColor"), FLinearColor(0.62f, 0.30f, 0.26f));
		Keep.Add(M);
	}
	return M;
}

static UTexture2D* SliceMakeTex(const TArray<FColor>& Pix, int32 W, int32 H, bool bSRGB)
{
	UTexture2D* T = UTexture2D::CreateTransient(W, H, PF_B8G8R8A8);
	if (!T || !T->GetPlatformData() || T->GetPlatformData()->Mips.Num() == 0)
	{
		return nullptr;
	}
	FTexture2DMipMap& Mip = T->GetPlatformData()->Mips[0];
	void* D = Mip.BulkData.Lock(LOCK_READ_WRITE);
	FMemory::Memcpy(D, Pix.GetData(), sizeof(FColor) * Pix.Num());
	Mip.BulkData.Unlock();
	T->NeverStream = true;
	T->MipGenSettings = TMGS_NoMipmaps;
	T->SRGB = bSRGB;
	T->Filter = TF_Bilinear;
	T->AddressX = T->AddressY = TA_Wrap;
	T->UpdateResource();
	return T;
}

void UBRSliceComponent::SpawnBowel(const BRSlice::FBladeAnalysis& An, const FVector& OutDir)
{
	// the bowel falls out of a severed abdomen: a coiled small-bowel mass and a haustrated large-bowel segment, as ordinary
	// destructible pieces that come to rest on the ground under gravity
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	if (!D)
	{
		return;
	}
	FVector At = An.PointW;
	for (const BRSlice::FCutStruct& S : An.Structs)
	{
		if (S.Tissue == TEXT("bowel")) { At = S.PosW; }
	}
	FRandomStream Rs(Cuts * 31 + 5);
	for (int32 K = 0; K < 2; ++K)
	{
		const bool bLarge = K == 1;
		TArray<FColor> Pix;
		BRSliceGeom::MakeBowelTexture(Pix, 256, 128, Cuts * 7 + K, bLarge);
		UTexture2D* Tex = SliceMakeTex(Pix, 256, 128, true);
		UMaterialInstanceDynamic* Mid = MakeWetMid(Tex, bLarge ? 0.22f : 0.14f);
		if (Tex) { Keep.Add(Tex); }
		FDynamicMesh3 M;
		BRSliceGeom::BuildBowelMass(M, bLarge ? 55.0 : 260.0, Cuts * 13 + K, 0, bLarge);
		FBRFragmentDesc Desc;
		Desc.MatId = TEXT("human_flesh");
		Desc.Arch = BRData::ResolveMaterial(Desc.MatId, EBRDestMat::Soft).Archetype;
		Desc.Materials.Add(Mid);
		Desc.InteriorSlot = 0;
		Desc.MassKg = bLarge ? 0.7f : 1.1f;
		Desc.bFx = false;
		const FVector Pos = At + OutDir * (6.f + 14.f * K) + FVector(Rs.FRandRange(-3.f, 3.f), Rs.FRandRange(-3.f, 3.f), -4.f + 6.f * K);
		D->SpawnFragment(MoveTemp(M), FTransform(FRotator(0.f, Rs.FRandRange(0.f, 360.f), 0.f), Pos), OutDir * Rs.FRandRange(25.f, 60.f) + FVector(0, 0, 30.f), FVector::ZeroVector, Desc, true);
	}
	UE_LOG(LogBRSlice, Log, TEXT("BRSLICE visual: abdomen opened, bowel mass (small, ~2.6 m) + large-bowel segment spilled at %s"), *At.ToString());
}

void UBRSliceComponent::ShowGape(const BRSlice::FBladeAnalysis& An)
{
	ABRHumanTarget* T = GetTarget();
	USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
	if (!B || An.bThrust || An.DepthCm < 1.0f || !BRSlice::Cfg().bGape)
	{
		return;
	}
	FName Bone = An.Bone;
	if (B->GetBoneIndex(Bone) == INDEX_NONE) { Bone = T->BodyBoneFor(T->NearestBone(An.PointW)); }
	const int32 Bi = B->GetBoneIndex(Bone);
	if (Bi == INDEX_NONE)
	{
		return;
	}
	bool bBowel = false;
	for (const BRSlice::FCutStruct& S : An.Structs)
	{
		if (S.Tissue == TEXT("bowel") && S.AreaCm2 > 3.f && An.DepthCm - S.Z0 > 0.5f) { bBowel = true; }
	}
	const FVector Out = -An.AxisW;
	const FVector Origin = An.PointW + An.AxisW * An.EntryZCm + Out * 3.0f;   // the physics hull sits inside the clothing: lift the insert onto the visible surface
	const FVector X = An.LatW.GetSafeNormal();
	const FVector Y = FVector::CrossProduct(Out, X).GetSafeNormal();
	const FTransform World(FMatrix(X, Y, Out, Origin));
	FTransform BoneXf = B->GetBoneTransform(Bi);
	BoneXf.SetScale3D(FVector::OneVector);
	const FTransform Rel = World * BoneXf.Inverse();
	const double Len = FMath::Clamp(static_cast<double>(An.EntryL1 - An.EntryL0), 5.0, 17.0);
	const double Gape = FMath::Clamp(0.5 + 0.22 * An.DepthCm, 0.9, 3.6);
	const double Dish = FMath::Min<double>(An.DepthCm * 0.5, 4.5);
	TArray<FColor> Pix, Nrm;
	BRSliceGeom::MakeGapeTexture(Pix, Nrm, 128, Cuts * 5 + 3, bBowel);
	UTexture2D* Tex = SliceMakeTex(Pix, 128, 128, true);
	if (Tex) { Keep.Add(Tex); }
	UMaterialInstanceDynamic* Mid = MakeWetMid(Tex, 0.2f);
	FDynamicMesh3 Mesh;
	BRSliceGeom::BuildGape(Mesh, Len, Gape, Dish, 0);
	UDynamicMeshComponent* G = NewObject<UDynamicMeshComponent>(GetOwner(), NAME_None, RF_Transient);
	UBRDestructionSubsystem::SetupDrawPath(G, false);
	G->SetMesh(MoveTemp(Mesh));
	G->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	G->SetCastShadow(true);
	G->SetMaterial(0, Mid);
	G->SetupAttachment(B, Bone);
	G->RegisterComponent();
	G->AttachToComponent(B, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Bone);
	G->SetRelativeTransform(Rel);
	CapComps.Add(G);
	if (bBowel)
	{
		// the bowel comes out of the incision and hangs down over the belly, still attached (rigid on the trunk bone)
		TArray<FColor> Bp;
		BRSliceGeom::MakeBowelTexture(Bp, 256, 128, Cuts * 11, false);
		UTexture2D* Bt = SliceMakeTex(Bp, 256, 128, true);
		if (Bt) { Keep.Add(Bt); }
		UMaterialInstanceDynamic* Bm = MakeWetMid(Bt, 0.14f);
		FDynamicMesh3 Coil;
		BRSliceGeom::BuildBowelMass(Coil, 200.0, Cuts * 3 + 1, 0, false);
		UDynamicMeshComponent* Cc = NewObject<UDynamicMeshComponent>(GetOwner(), NAME_None, RF_Transient);
		UBRDestructionSubsystem::SetupDrawPath(Cc, false);
		Cc->SetMesh(MoveTemp(Coil));
		Cc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Cc->SetCastShadow(true);
		Cc->SetMaterial(0, Bm);
		Cc->SetupAttachment(B, Bone);
		Cc->RegisterComponent();
		Cc->AttachToComponent(B, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Bone);
		// pile on the skin just below the incision (gravity: world down), flat side against the belly
		FTransform CoilWorld = World;
		CoilWorld.AddToTranslation(Out * 2.0f + FVector(0, 0, -7.f));
		Cc->SetRelativeTransform(CoilWorld * BoneXf.Inverse());
		CapComps.Add(Cc);
	}
	UE_LOG(LogBRSlice, Log, TEXT("BRSLICE visual %s: gaping incision %.1f x %.1f cm, dish %.1f cm on %s%s"), *T->GetName(), Len, Gape, Dish, *Bone.ToString(), bBowel ? TEXT(", bowel protruding") : TEXT(""));
}

// ─── console ─────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRSliceTest
{
	void Cut(const TArray<FString>& A, UWorld* World, FOutputDevice& Ar)
	{
		if (A.Num() < 2 || !World)
		{
			Ar.Log(TEXT("usage: br.slice.Cut <bone[@0..1]|x,y,z> <kesa|yoko|vertical|thrust> [speed=m/s] [energy=J] [target=i] [align=] [sharp=]"));
			return;
		}
		float Speed = 25.f, Energy = 400.f, Align = 1.f, Sharp = 1.f, Span = 25.f;
		int32 Index = 0;
		for (int32 I = 2; I < A.Num(); ++I)
		{
			FString K, V;
			if (!A[I].Split(TEXT("="), &K, &V))
			{
				continue;
			}
			if (K == TEXT("speed")) Speed = FCString::Atof(*V);
			else if (K == TEXT("energy")) Energy = FCString::Atof(*V);
			else if (K == TEXT("target")) Index = FCString::Atoi(*V);
			else if (K == TEXT("align")) Align = FCString::Atof(*V);
			else if (K == TEXT("sharp")) Sharp = FCString::Atof(*V);
			else if (K == TEXT("span")) Span = FCString::Atof(*V);
		}
		TArray<UBRSliceComponent*> All;
		UBRSliceComponent::GetAll(World, All);
		if (!All.IsValidIndex(Index))
		{
			Ar.Log(TEXT("no human with a slice component"));
			return;
		}
		UBRSliceComponent* S = All[Index];
		ABRHumanTarget* T = S->GetTarget();
		USkeletalMeshComponent* B = T->GetBody();
		UBRWoundComponent* W = T->FindComponentByClass<UBRWoundComponent>();
		FVector Target = FVector::ZeroVector;
		FName Bone = NAME_None;
		TArray<FString> P;
		A[0].ParseIntoArray(P, TEXT(","));
		if (P.Num() == 3)
		{
			Target = FVector(FCString::Atof(*P[0]), FCString::Atof(*P[1]), FCString::Atof(*P[2]));
			Bone = T->NearestBone(Target);
		}
		else if (A[0].StartsWith(TEXT("anat:")) && W)
		{
			const FName Id(*A[0].Mid(5));
			const FBRAnatomyModel& An = W->GetAnatomy();
			bool bF = false;
			for (int32 I = 0; I < An.Prims.Num() && !bF; ++I)
			{
				if (An.Prims[I].Id == Id)
				{
					Target = An.PrimWorldCenter(I);
					Bone = T->NearestBone(Target);
					bF = true;
				}
			}
			if (!bF)
			{
				Ar.Logf(TEXT("unknown anatomy id %s"), *A[0]);
				return;
			}
		}
		else
		{
			FString BoneS = A[0], FracS;
			float Frac = 0.f;
			if (A[0].Split(TEXT("@"), &BoneS, &FracS))
			{
				Frac = FCString::Atof(*FracS);
			}
			Bone = FName(*BoneS);
			const int32 Bi = B->GetBoneIndex(Bone);
			if (Bi == INDEX_NONE)
			{
				Ar.Logf(TEXT("unknown bone %s"), *BoneS);
				return;
			}
			Target = B->GetBoneLocation(Bone);
			if (Frac < 0.f)
			{
				const FName Par = B->GetParentBone(Bone);
				if (!Par.IsNone())
				{
					Target = FMath::Lerp(Target, B->GetBoneLocation(Par), -Frac);
				}
			}
			else if (Frac > 0.f)
			{
				for (int32 C = 0; C < B->GetNumBones(); ++C)
				{
					if (B->GetParentBone(B->GetBoneName(C)) == Bone)
					{
						Target = FMath::Lerp(Target, B->GetBoneLocation(B->GetBoneName(C)), Frac);
						break;
					}
				}
			}
		}
		// the body's real front: along the left foot (heel -> ball), not the actor axis
		FVector Fwd = T->GetActorForwardVector().GetSafeNormal2D();
		if (B->GetBoneIndex(TEXT("ball_l")) != INDEX_NONE && B->GetBoneIndex(TEXT("foot_l")) != INDEX_NONE)
		{
			const FVector D = B->GetBoneLocation(TEXT("ball_l")) - B->GetBoneLocation(TEXT("foot_l"));
			if (D.Size2D() > 1.f)
			{
				Fwd = D.GetSafeNormal2D();
			}
		}
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Fwd).GetSafeNormal();
		const FString Dir = A[1].ToLower();
		FBRBladeCut C;
		C.WeaponId = TEXT("katana");
		C.Instigator = nullptr;
		C.EdgeDir = -Fwd;
		if (Dir == TEXT("limb"))
		{
			// transverse cut: the plane is perpendicular to the bone (first child direction), the edge comes from the front
			FVector Ax = FVector::ForwardVector;
			const FName Bn = B->GetBoneIndex(Bone) != INDEX_NONE ? Bone : NAME_None;
			bool bDone = false;
			for (int32 Ci = 0; Ci < B->GetNumBones() && !bDone; ++Ci)
			{
				if (B->GetParentBone(B->GetBoneName(Ci)) == Bn)
				{
					Ax = (B->GetBoneLocation(B->GetBoneName(Ci)) - B->GetBoneLocation(Bn)).GetSafeNormal();
					bDone = true;
				}
			}
			FVector E = (-Fwd - Ax * FVector::DotProduct(-Fwd, Ax)).GetSafeNormal();
			if (E.IsNearlyZero())
			{
				E = Right;
			}
			C.EdgeDir = E;
			C.MotionDir = FVector::CrossProduct(Ax, E).GetSafeNormal();
		}
		else if (Dir == TEXT("front"))
		{
			// a horizontal cut into the front of the body (belly incision): edge across the width, travelling backwards
			C.EdgeDir = Right;
			C.MotionDir = -Fwd;
		}
		else if (Dir == TEXT("yoko"))
		{
			C.MotionDir = Right;
		}
		else if (Dir == TEXT("vertical"))
		{
			C.MotionDir = -FVector::UpVector;
		}
		else if (Dir == TEXT("kesa"))
		{
			C.MotionDir = (Right * 0.7f - FVector::UpVector * 0.7f).GetSafeNormal();
		}
		else
		{
			C.bThrust = true;
			C.MotionDir = -Fwd;
		}
		const FVector Axis = C.bThrust ? C.EdgeDir : C.MotionDir;
		// contact: from the target walk back against the travel direction until the hull ends (the skin the blade meets first)
		FVector Contact = Target;
		for (int32 K = 0; K < 160 && W; ++K)
		{
			const FVector Q = Target - Axis * (K * 0.5f);
			FName Bn;
			FVector N;
			if (W->HullExit(Q, Axis, 150.f, Bn, N) <= 0.05f)
			{
				Contact = Q + Axis * 0.5f;
				break;
			}
		}
		C.PointCm = Contact;
		C.EdgeStartCm = Contact - C.EdgeDir * Span;
		C.EdgeEndCm = Contact + C.EdgeDir * Span;
		C.PlaneNormal = FVector::CrossProduct(C.EdgeDir, C.MotionDir).GetSafeNormal();
		C.SpeedMs = Speed;
		C.EnergyJ = Energy;
		C.EffMassKg = 2.f * Energy / FMath::Max(1.f, Speed * Speed);
		C.EdgeAlignment = Align;
		C.EdgeSharpness = Sharp;
		FBRBladeCutResult R;
		const bool bOk = S->ApplyBladeCut(C, Bone, R);
		Ar.Logf(TEXT("br.slice.Cut %s on %s: %s cut %d severed %d stuck %d deflected %d depth %.1f used %.0f J stopped by %s"), *A[1], *Bone.ToString(), bOk ? TEXT("OK") : TEXT("no wound"),
		        R.bCut, R.bSevered, R.bStuck, R.bDeflected, R.DepthCm, R.EnergyUsedJ, *R.StoppedBy.ToString());
	}
	void Look(const TArray<FString>& A, UWorld* World, FOutputDevice& Ar)
	{
		// br.slice.Look <bone[@f]|anat:id> [dist=150] [side=front|left|right|back|top] [target=i] [up=0]
		TArray<UBRSliceComponent*> All;
		UBRSliceComponent::GetAll(World, All);
		float Dist = 150.f, Up = 0.f;
		int32 Index = 0;
		FString Side = TEXT("front");
		for (int32 I = 1; I < A.Num(); ++I)
		{
			FString K, V;
			if (!A[I].Split(TEXT("="), &K, &V)) { continue; }
			if (K == TEXT("dist")) Dist = FCString::Atof(*V);
			else if (K == TEXT("side")) Side = V;
			else if (K == TEXT("target")) Index = FCString::Atoi(*V);
			else if (K == TEXT("up")) Up = FCString::Atof(*V);
		}
		if (A.Num() < 1 || !All.IsValidIndex(Index)) { return; }
		ABRHumanTarget* T = All[Index]->GetTarget();
		USkeletalMeshComponent* B = T->GetBody();
		UBRWoundComponent* W = T->FindComponentByClass<UBRWoundComponent>();
		FVector Tg = FVector::ZeroVector;
		if (A[0] == TEXT("piece") || A[0] == TEXT("cap"))
		{
			if (!All[Index]->GetDebugPoint(A[0] == TEXT("piece") ? 0 : 1, Tg)) { Ar.Log(TEXT("no piece yet")); return; }
		}
		else if (A[0].StartsWith(TEXT("anat:")) && W)
		{
			const FBRAnatomyModel& An = W->GetAnatomy();
			for (int32 I = 0; I < An.Prims.Num(); ++I)
			{
				if (An.Prims[I].Id == FName(*A[0].Mid(5))) { Tg = An.PrimWorldCenter(I); break; }
			}
		}
		else
		{
			FString BoneS = A[0], FracS;
			float Frac = 0.f;
			if (A[0].Split(TEXT("@"), &BoneS, &FracS)) { Frac = FCString::Atof(*FracS); }
			Tg = B->GetBoneLocation(FName(*BoneS));
			if (Frac > 0.f)
			{
				for (int32 C = 0; C < B->GetNumBones(); ++C)
				{
					if (B->GetParentBone(B->GetBoneName(C)) == FName(*BoneS)) { Tg = FMath::Lerp(Tg, B->GetBoneLocation(B->GetBoneName(C)), Frac); break; }
				}
			}
		}
		FVector Fwd = T->GetActorForwardVector().GetSafeNormal2D();
		if (B->GetBoneIndex(TEXT("ball_l")) != INDEX_NONE)
		{
			const FVector D = B->GetBoneLocation(TEXT("ball_l")) - B->GetBoneLocation(TEXT("foot_l"));
			if (D.Size2D() > 1.f) { Fwd = D.GetSafeNormal2D(); }
		}
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Fwd).GetSafeNormal();
		FVector Dir = Fwd;
		if (Side == TEXT("left")) Dir = -Right;
		else if (Side == TEXT("right")) Dir = Right;
		else if (Side == TEXT("back")) Dir = -Fwd;
		FVector Eye = Tg + Dir * Dist + FVector(0, 0, Up);
		if (Side == TEXT("top")) { Eye = Tg + FVector(0, 0, Dist) + Fwd * 20.f; }
		if (Side == TEXT("stump") || Side == TEXT("piececap"))
		{
			// along the last cut's normal: the stump cap faces +FarN (seen from +FarN), the severed piece's cap faces -FarN
			FVector Cc, Fn;
			All[Index]->GetDebugCap(Cc, Fn);
			Tg = Cc;
			Eye = Cc + Fn * (Side == TEXT("stump") ? Dist : -Dist);
		}
		GEngine->Exec(World, *FString::Printf(TEXT("br.LookAt %f %f %f %f %f %f"), Eye.X, Eye.Y, Eye.Z, Tg.X, Tg.Y, Tg.Z));
		Ar.Logf(TEXT("br.slice.Look eye %s target %s front %s"), *Eye.ToString(), *Tg.ToString(), *Fwd.ToString());
	}
	void Status(const TArray<FString>&, UWorld* World, FOutputDevice& Ar)
	{
		TArray<UBRSliceComponent*> All;
		UBRSliceComponent::GetAll(World, All);
		Ar.Logf(TEXT("br.slice.Status: %d humans with slice components"), All.Num());
		for (UBRSliceComponent* S : All)
		{
			Ar.Logf(TEXT("  %s: %s"), *S->GetOwner()->GetName(), *S->Describe());
		}
	}
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GStatus(TEXT("br.slice.Status"), TEXT("br.slice.Status: cuts / clips / jobs per human"), FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Status));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GLook(TEXT("br.slice.Look"), TEXT("br.slice.Look <bone[@f]|anat:id> [dist=] [side=front|left|right|back|top] [target=i] [up=]"),
	                                                    FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Look));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GCut(TEXT("br.slice.Cut"), TEXT("br.slice.Cut <bone[@f]|x,y,z> <kesa|yoko|vertical|thrust> [speed=] [energy=] [target=i]"),
	                                                    FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateStatic(&Cut));
}
