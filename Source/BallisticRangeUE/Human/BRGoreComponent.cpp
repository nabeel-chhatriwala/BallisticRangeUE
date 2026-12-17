// WAVE 4 GORE (report phase 6): see BRGoreComponent.h. Numbers: Config/BRData/Human/gore.json (sources / "(design)"
// labels there), materials: Config/BRData/Materials/gore.json (human_flesh / human_bone / human_brain).
#include "Human/BRGoreComponent.h"
#include "Human/BRGoreMH.h"

#include "AnimationRuntime.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRMeshOps.h"
#include "Components/DynamicMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "HAL/PlatformTime.h"
#include "Human/BRHumanTarget.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Perf/BRPerfGovernor.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Tasks/Task.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogBRGore, Log, All);

// W11 FLOAT: a severed part was frozen (kinematic, never simulated again) after 8 s of flight or by the simulating-part
// budget even when it was still in the air or lying on something that later went away (a ragdoll, a piece, a dug patch of
// ground). Now a part is frozen only while something holds it up; an unsupported one is handed to the destruction budget
// (a simulating CORE piece: falls, sleeps only on support, woken by FLOAT) and a frozen part is re-checked every 0.5 s.
static TAutoConsoleVariable<int32> CVarBRGoreFloatFix(TEXT("br.gore.FloatFix"), 1, TEXT("W11 FLOAT: 1 (default) = severed parts freeze only on support and fall again when it goes; 0 = old behaviour (A/B)."));

static bool BRGoreFloat_PartSupported(UWorld* W, const AActor* Part, const USkeletalMeshComponent* L, float TolCm = 3.f)
{
	if (!W || !L)
	{
		return true;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRGorePartSupport), false);
	Q.AddIgnoredActor(Part);
	int32 NBodies = 0;
	for (const FBodyInstance* Bi : L->Bodies)
	{
		if (!Bi || !Bi->IsValidBodyInstance())
		{
			continue;
		}
		++NBodies;
		const FBox B = Bi->GetBodyBounds();
		const FVector E = B.GetExtent();
		const double H = FMath::Clamp(E.Z * 0.5, 0.5, 4.0);
		const FVector Ext(FMath::Max(E.X * 0.9, 0.5), FMath::Max(E.Y * 0.9, 0.5), (H + TolCm) * 0.5);
		// anything that blocks traces or bodies (ground, props, pieces, a ragdoll: whatever its object type) under one body
		// holds the part (lying / draped)
		const FVector Cen(B.GetCenter().X, B.GetCenter().Y, B.Min.Z - TolCm + Ext.Z);
		if (W->OverlapBlockingTestByChannel(Cen, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeBox(Ext), Q) ||
		    W->OverlapBlockingTestByChannel(Cen, FQuat::Identity, ECC_PhysicsBody, FCollisionShape::MakeBox(Ext), Q))
		{
			return true;
		}
	}
	return NBodies == 0;
}

using UE::Geometry::FDynamicMesh3;   // (no using-directive: unity builds would leak it into the next files)

// ─── data (Config/BRData/Human/gore.json, cached per BRData::Version()) ─────────────────────────────────────────────
namespace BRGoreCfgNS
{
	struct FCfg
	{
		int32 Version = -1;
		int32 GoreLevel = 3;                 // Human/human.json goreLevel (LEAD)
		int32 LevelSever = 2, LevelHead = 3;
		// gate
		float RampLo = 0.85f, RampHi = 1.2f;
		TMap<FName, float> ThresholdJ;       // joint kind -> J deposited in the segment
		TMap<FString, float> SegmentScale;   // struck segment PROXIMAL to the cut (bone-name key) -> threshold x
		float HeadJ = 4500.f;
		bool bRequireDestroyedBone = true;
		float ImpliedCavityRatio = 2.0f;     // slender distal segment: temp cavity radius >= ratio x half the path -> cross-section destroyed
		TSet<FName> ImpliedSegments;         // segments (= their physics body bone) where that applies
		TMap<FName, TPair<FName, FName>> SeverPoints;   // WOUND's anatomy.json severPoints: segment -> sever bone near its proximal / distal end
		float HeadMassShare = 0.9f;
		// severed parts
		float ImpulseShare = 0.5f, MaxSpeedMs = 18.f, MaxSpinRadS = 20.f, IgnoreBodyS = 0.35f;
		float SettleCmS = 5.f, SettleAngRadS = 0.8f, SettleS = 0.5f, MaxFlightS = 8.f, RefreshS = 0.3f;
		int32 MaxSimulating = 24, MaxParts = 32, MinSimulating = 16, MinParts = 16;
		bool bCcd = true;
		bool bReplayHit = true;
		bool bReplayOnSettle = true;
		FName LimbMat = TEXT("human_flesh");
		float CapBloodAll = 0.25f, CapWetness = 0.85f;
		FString CapMaterialPath;   // W5 BLOODFX: optional procedural cap master (ragged tissue, blood coat, relief) fed with the stump MI's CapTex / CapNormalTex
		// head
		BRGore::FHeadParams Head;
		float HeadKineticFrac = 0.03f, HeadMaxSpeedMs = 22.f, HeadMinSpeedMs = 1.5f, HeadFwdBias = 0.6f, HeadSpinRadS = 18.f, BrainSpeedK = 0.6f;
		int32 HeadPiecesPerFrame = 4;
		int32 HeadMaxPieceTris = 1500;
		bool bHeadHair = true;
		FName BoneMat = TEXT("human_bone"), BrainMat = TEXT("human_brain");
		// materials (HUMANASSET masters; MIDs made at runtime)
		FString FleshPath = TEXT("/Game/BRHuman/Materials/M_BRH_Flesh.M_BRH_Flesh");
		FString BonePath = TEXT("/Game/BRHuman/Materials/M_BRH_Bone.M_BRH_Bone");
		FString OrganPath = TEXT("/Game/BRHuman/Materials/M_BRH_Organ.M_BRH_Organ");
		float InteriorDepthCm = 2.5f;        // cut faces of severed parts: muscle band of M_BRH_Flesh
		float ScalpSkinCm = 0.15f, ScalpFatCm = 0.45f;
		FLinearColor BrainColor = FLinearColor(0.50f, 0.30f, 0.28f);
		float SeverWarnMs = 2.0f;
		bool bLogAll = true;
	};

	void Load(FCfg& C)
	{
		C = FCfg();
		const TSharedPtr<FJsonObject> H = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("human.json"));
		C.GoreLevel = FMath::Clamp(static_cast<int32>(BRData::Num(H, TEXT("goreLevel"), 3.0)), 0, 3);
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("gore.json"));
		auto N = [&](const TCHAR* K, double D) { return BRData::Num(J, K, D); };
		C.LevelSever = static_cast<int32>(N(TEXT("levels.sever"), C.LevelSever));
		C.LevelHead = static_cast<int32>(N(TEXT("levels.head"), C.LevelHead));
		C.RampLo = static_cast<float>(N(TEXT("gate.rampLo"), C.RampLo));
		C.RampHi = FMath::Max(C.RampLo + 0.01f, static_cast<float>(N(TEXT("gate.rampHi"), C.RampHi)));
		C.bRequireDestroyedBone = BRData::Bool(J, TEXT("gate.requireDestroyedBone"), C.bRequireDestroyedBone);
		C.bLogAll = BRData::Bool(J, TEXT("gate.logAll"), C.bLogAll);
		C.ImpliedCavityRatio = static_cast<float>(N(TEXT("gate.impliedCavityRatio"), C.ImpliedCavityRatio));
		{
			TArray<FString> Segs = { TEXT("hand_l"), TEXT("hand_r"), TEXT("foot_l"), TEXT("foot_r"), TEXT("lowerarm_l"), TEXT("lowerarm_r"), TEXT("calf_l"), TEXT("calf_r") };
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (const TSharedPtr<FJsonObject> G = BRData::Obj(J, TEXT("gate")))
			{
				if (G->TryGetArrayField(TEXT("impliedSegments"), Arr))
				{
					Segs.Reset();
					for (const TSharedPtr<FJsonValue>& V : *Arr) { if (V.IsValid()) Segs.Add(V->AsString()); }
				}
			}
			for (const FString& S : Segs) { C.ImpliedSegments.Add(FName(*S)); }
		}
		if (const TSharedPtr<FJsonObject> Sp = BRData::Obj(BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("anatomy.json")), TEXT("severPoints")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& It : Sp->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
				if (It.Value.IsValid() && It.Value->TryGetArray(Pair) && Pair->Num() == 2)
				{
					C.SeverPoints.Add(FName(*FString(*It.Key)), TPair<FName, FName>(FName(*(*Pair)[0]->AsString()), FName(*(*Pair)[1]->AsString())));
				}
			}
		}
		C.HeadMassShare = static_cast<float>(N(TEXT("head.massShare"), C.HeadMassShare));
		// code defaults = gore.json values (see there for the derivation)
		const TPair<const TCHAR*, float> Def[] = { {TEXT("wrist"), 4500.f}, {TEXT("ankle"), 5500.f}, {TEXT("elbow"), 7000.f}, {TEXT("knee"), 7500.f},
		                                          {TEXT("shoulder"), 16000.f}, {TEXT("hip"), 24000.f}, {TEXT("neck"), 4500.f} };
		for (const TPair<const TCHAR*, float>& D : Def)
		{
			C.ThresholdJ.Add(FName(D.Key), static_cast<float>(N(*FString::Printf(TEXT("joints.%s.thresholdJ"), D.Key), D.Value)));
		}
		C.HeadJ = static_cast<float>(N(TEXT("head.thresholdJ"), C.ThresholdJ.FindRef(TEXT("neck"))));
		C.SegmentScale.Add(TEXT("thigh"), 2.0f);
		C.SegmentScale.Add(TEXT("upperarm"), 1.4f);
		if (const TSharedPtr<FJsonObject> Ss = BRData::Obj(J, TEXT("segmentScale")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& It : Ss->Values)
			{
				double V = 1.0;
				if (It.Value.IsValid() && It.Value->TryGetNumber(V))
				{
					C.SegmentScale.Add(FString(*It.Key), static_cast<float>(V));
				}
			}
		}
		C.ImpulseShare = static_cast<float>(N(TEXT("limb.impulseShare"), C.ImpulseShare));
		C.MaxSpeedMs = static_cast<float>(N(TEXT("limb.maxSpeedMs"), C.MaxSpeedMs));
		C.MaxSpinRadS = static_cast<float>(N(TEXT("limb.maxSpinRadS"), C.MaxSpinRadS));
		C.IgnoreBodyS = static_cast<float>(N(TEXT("limb.ignoreBodyS"), C.IgnoreBodyS));
		C.SettleCmS = static_cast<float>(N(TEXT("limb.settleCmS"), C.SettleCmS));
		C.SettleAngRadS = static_cast<float>(N(TEXT("limb.settleAngRadS"), C.SettleAngRadS));
		C.SettleS = static_cast<float>(N(TEXT("limb.settleS"), C.SettleS));
		C.MaxFlightS = static_cast<float>(N(TEXT("limb.maxFlightS"), C.MaxFlightS));
		C.RefreshS = static_cast<float>(N(TEXT("limb.refreshS"), C.RefreshS));
		C.MaxSimulating = static_cast<int32>(N(TEXT("limb.maxSimulating"), C.MaxSimulating));
		C.MaxParts = static_cast<int32>(N(TEXT("limb.maxParts"), C.MaxParts));
		C.MinSimulating = static_cast<int32>(N(TEXT("limb.minSimulating"), C.MinSimulating));
		C.MinParts = static_cast<int32>(N(TEXT("limb.minParts"), C.MinParts));
		C.bCcd = BRData::Bool(J, TEXT("limb.ccd"), C.bCcd);
		C.bReplayHit = BRData::Bool(J, TEXT("limb.replayHit"), C.bReplayHit);
		C.bReplayOnSettle = BRData::Bool(J, TEXT("limb.replayOnSettle"), C.bReplayOnSettle);
		C.LimbMat = FName(*BRData::Str(J, TEXT("limb.material"), C.LimbMat.ToString()));
		C.CapBloodAll = static_cast<float>(N(TEXT("cap.bloodAll"), C.CapBloodAll));
		C.CapWetness = static_cast<float>(N(TEXT("cap.wetness"), C.CapWetness));
		C.CapMaterialPath = BRData::Str(J, TEXT("cap.material"), C.CapMaterialPath);
		BRGore::FHeadParams& Hp = C.Head;
		Hp.Plates = static_cast<int32>(N(TEXT("head.plates"), Hp.Plates));
		Hp.ExitShare = N(TEXT("head.exitShare"), Hp.ExitShare);
		Hp.ExitRadiusCm = N(TEXT("head.exitRadiusCm"), Hp.ExitRadiusCm);
		Hp.SizeJitter = N(TEXT("head.sizeJitter"), Hp.SizeJitter);
		Hp.ScalpCm = N(TEXT("head.scalpCm"), Hp.ScalpCm);
		Hp.BoneCm = N(TEXT("head.boneCm"), Hp.BoneCm);
		Hp.MinPlateCm2 = N(TEXT("head.minPlateCm2"), Hp.MinPlateCm2);
		Hp.SmoothIters = static_cast<int32>(N(TEXT("head.smoothIters"), Hp.SmoothIters));
		Hp.BrainPieces = static_cast<int32>(N(TEXT("head.brainPieces"), Hp.BrainPieces));
		Hp.BrainKg = N(TEXT("head.brainKg"), Hp.BrainKg);
		Hp.BrainDensity = N(TEXT("head.brainDensity"), Hp.BrainDensity);
		Hp.BrainSquash = N(TEXT("head.brainSquash"), Hp.BrainSquash);
		Hp.BrainUpCm = N(TEXT("head.brainUpCm"), Hp.BrainUpCm);
		Hp.ScalpDensity = N(TEXT("head.scalpDensity"), Hp.ScalpDensity);
		Hp.BoneDensity = N(TEXT("head.boneDensity"), Hp.BoneDensity);
		C.HeadKineticFrac = static_cast<float>(N(TEXT("head.kineticFrac"), C.HeadKineticFrac));
		C.HeadMaxSpeedMs = static_cast<float>(N(TEXT("head.maxSpeedMs"), C.HeadMaxSpeedMs));
		C.HeadMinSpeedMs = static_cast<float>(N(TEXT("head.minSpeedMs"), C.HeadMinSpeedMs));
		C.HeadFwdBias = static_cast<float>(N(TEXT("head.forwardBias"), C.HeadFwdBias));
		C.HeadSpinRadS = static_cast<float>(N(TEXT("head.spinRadS"), C.HeadSpinRadS));
		C.BrainSpeedK = static_cast<float>(N(TEXT("head.brainSpeedK"), C.BrainSpeedK));
		C.HeadPiecesPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("head.piecesPerFrame"), C.HeadPiecesPerFrame)));
		C.HeadMaxPieceTris = static_cast<int32>(N(TEXT("head.maxPieceTris"), C.HeadMaxPieceTris));
		C.bHeadHair = BRData::Bool(J, TEXT("head.hair"), C.bHeadHair);
		C.BoneMat = FName(*BRData::Str(J, TEXT("head.boneMaterial"), C.BoneMat.ToString()));
		C.BrainMat = FName(*BRData::Str(J, TEXT("head.brainMaterial"), C.BrainMat.ToString()));
		C.FleshPath = BRData::Str(J, TEXT("materials.flesh"), C.FleshPath);
		C.BonePath = BRData::Str(J, TEXT("materials.bone"), C.BonePath);
		C.OrganPath = BRData::Str(J, TEXT("materials.organ"), C.OrganPath);
		C.InteriorDepthCm = static_cast<float>(N(TEXT("materials.interiorDepthCm"), C.InteriorDepthCm));
		C.ScalpSkinCm = static_cast<float>(N(TEXT("materials.scalpSkinCm"), C.ScalpSkinCm));
		C.ScalpFatCm = static_cast<float>(N(TEXT("materials.scalpFatCm"), C.ScalpFatCm));
		C.BrainColor = BRData::Color(J, TEXT("materials.brainColor"), C.BrainColor);
		C.SeverWarnMs = static_cast<float>(N(TEXT("budget.severWarnMs"), C.SeverWarnMs));
	}

	const FCfg& Get()
	{
		static FCfg Cfg;
		const int32 V = BRData::Version();
		if (Cfg.Version != V)
		{
			Load(Cfg);
			Cfg.Version = V;
		}
		return Cfg;
	}

	/** variants.json is 60+ KB: parsed once per BRData version. */
	TSharedPtr<FJsonObject> VariantJson(FName Variant)
	{
		static int32 Ver = -1;
		static TSharedPtr<FJsonObject> All;
		if (Ver != BRData::Version() || !All.IsValid())
		{
			All = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("variants.json"));
			Ver = BRData::Version();
		}
		return BRData::Obj(All, FString::Printf(TEXT("variants.%s"), *Variant.ToString()));
	}

	FName KindOf(FName Key)
	{
		FString S = Key.ToString();
		if (S.EndsWith(TEXT("_l")) || S.EndsWith(TEXT("_r")))
		{
			S.LeftChopInline(2);
		}
		return FName(*S);
	}
}

// ─── worker job ──────────────────────────────────────────────────────────────────────────────────────────────────────
struct UBRGoreComponent::FJob
{
	int32 Id = 0;
	int32 Kind = 0;                                    // 0 part mesh, 1 head pieces
	TArray<BRGore::FPoseInput> Inputs;
	BRGore::FPosedMeshOpts Opts;
	BRGore::FHeadParams HeadP;
	// results
	TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
	BRGore::FPosedStats PoseStats;
	TArray<BRGore::FHeadPiece> Pieces;
	BRGore::FHeadStats HeadStats;
	double WorkerMs = 0.0;
	std::atomic<bool> bDone{ false };
	// game-thread context
	TWeakObjectPtr<ABRGorePart> Part;
	double StartT = 0.0;
	FVector DirWorld = FVector::ForwardVector, HeadVel = FVector::ZeroVector, OriginWorld = FVector::ZeroVector;
	float EnergyJ = 0.f;
	FName Weapon;
	int32 WoundId = 0;
	// head: spawned progressively
	int32 NextPiece = 0;
	bool bHeadShown = false;
	FTransform Frame = FTransform::Identity;
	double SpawnT0 = 0.0;
	TArray<FVector> PieceVel, PieceSpin;
	TArray<TWeakObjectPtr<UMaterialInterface>> Mats;
	double KineticJ = 0.0;
	float HeadKg = 0.f;                                // the head body's (de Leva) mass: what the pieces may weigh in total
	// W9 MHGORE: the pieces come from the MetaHuman face (posed); its bust below the neck seam is trimmed on the worker
	bool bMH = false;
	bool bMHTrim = false;
	FVector3d MHTrimP = FVector3d::Zero(), MHTrimN = FVector3d::UnitZ();
	int32 MHTrimmedTris = 0;
};

namespace BRGoreImpl
{
	TArray<TWeakObjectPtr<UBRGoreComponent>>& Registry()
	{
		static TArray<TWeakObjectPtr<UBRGoreComponent>> R;
		return R;
	}
	TArray<float>& CostLog()
	{
		static TArray<float> C;
		return C;
	}
	TArray<float>& OwnCostLog()   // sever events without the other areas' OnSever handlers
	{
		static TArray<float> C;
		return C;
	}
	uint64 GBudgetFrame = 0;

	TMap<FObjectKey, BRGore::FSkinSourcePtr>& SkinCache()
	{
		static TMap<FObjectKey, BRGore::FSkinSourcePtr> C;
		return C;
	}

	/** Skin matrices of Src's bones from Leader's current component-space pose. */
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

	float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	FString PackageOf(const FString& ObjectPath)
	{
		int32 Dot = INDEX_NONE;
		return ObjectPath.FindChar(TEXT('.'), Dot) ? ObjectPath.Left(Dot) : ObjectPath;
	}
}

// ─── part actor ──────────────────────────────────────────────────────────────────────────────────────────────────────
ABRGorePart::ABRGorePart()
{
	PrimaryActorTick.bCanEverTick = false;
	SetCanBeDamaged(false);
	Limb = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Limb"));
	SetRootComponent(Limb);
	Limb->SetMobility(EComponentMobility::Movable);
	Limb->SetCollisionProfileName(TEXT("PhysicsActor"));
	Limb->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);    // bullets
	Limb->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Limb->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);         // debris does not trip the player
	Limb->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);  // not the stump it overlaps at the cut (restored)
	Limb->SetGenerateOverlapEvents(false);
	Limb->bCastDynamicShadow = true;
	Limb->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	Limb->bUpdateJointsFromAnimation = false;
	Limb->KinematicBonesUpdateType = EKinematicBonesUpdateToPhysics::SkipAllBones;
}

// ─── component ───────────────────────────────────────────────────────────────────────────────────────────────────────
UBRGoreComponent::UBRGoreComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;   // after the parts' physics blend (EndPhysics)
}

void UBRGoreComponent::GetAll(UWorld* World, TArray<UBRGoreComponent*>& Out)
{
	Out.Reset();
	for (const TWeakObjectPtr<UBRGoreComponent>& W : BRGoreImpl::Registry())
	{
		if (UBRGoreComponent* G = W.Get())
		{
			if (!World || G->GetWorld() == World)
			{
				Out.Add(G);
			}
		}
	}
}

const TArray<float>& UBRGoreComponent::SeverCostsMs()
{
	return BRGoreImpl::CostLog();
}

const TArray<float>& UBRGoreComponent::OwnSeverCostsMs()
{
	return BRGoreImpl::OwnCostLog();
}

void UBRGoreComponent::BeginPlay()
{
	Super::BeginPlay();
	Target = Cast<ABRHumanTarget>(GetOwner());
	ABRHumanTarget* T = Target.Get();
	if (!T)
	{
		return;
	}
	WoundHandle = T->OnWound.AddUObject(this, &UBRGoreComponent::HandleWound);
	if (UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
	{
		ReplacedHandle = D->OnFragmentReplaced.AddUObject(this, &UBRGoreComponent::OnFragmentReplaced);
	}
	Rng.Initialize(static_cast<int32>(GetTypeHash(T->GetName()) ^ static_cast<uint32>(FPlatformTime::Cycles())));
	BRGoreImpl::Registry().RemoveAll([](const TWeakObjectPtr<UBRGoreComponent>& W) { return !W.IsValid(); });
	BRGoreImpl::Registry().Add(this);
	Setup();
}

void UBRGoreComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (ABRHumanTarget* T = Target.Get())
	{
		T->OnWound.Remove(WoundHandle);
	}
	if (UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
	{
		D->OnFragmentReplaced.Remove(ReplacedHandle);
	}
	// key H / despawn: the severed parts of this target go with it (CORE resets the pieces it already owns)
	for (FPart& P : Parts)
	{
		DestroyPart(P);
	}
	Parts.Reset();
	Jobs.Reset();
	BRGoreImpl::Registry().RemoveAll([this](const TWeakObjectPtr<UBRGoreComponent>& W) { return !W.IsValid() || W.Get() == this; });
	Super::EndPlay(EndPlayReason);
}

void UBRGoreComponent::Setup()
{
	if (bSetup)
	{
		return;
	}
	bSetup = true;
	LoadJoints();
	// prewarm: async-load the caps / severed-limb meshes now (a sync load inside a hit would hitch)
	TWeakObjectPtr<UBRGoreComponent> Weak(this);
	{
		const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
		for (const FString& Path : { C.FleshPath, C.BonePath, C.OrganPath })
		{
			if (!FindObject<UMaterialInterface>(nullptr, *Path))
			{
				LoadPackageAsync(BRGoreImpl::PackageOf(Path));
			}
		}
	}
	for (const FString& Path : PrewarmPaths)
	{
		if (USkeletalMesh* M = FindObject<USkeletalMesh>(nullptr, *Path))
		{
			LoadedMeshes.AddUnique(M);
			if (!M->IsRooted())
			{
				M->AddToRoot();
			}
			continue;
		}
		LoadPackageAsync(BRGoreImpl::PackageOf(Path), FLoadPackageAsyncDelegate::CreateLambda([Weak, Path](const FName&, UPackage*, EAsyncLoadingResult::Type)
		{
			UBRGoreComponent* G = Weak.Get();
			USkeletalMesh* M = G ? FindObject<USkeletalMesh>(nullptr, *Path) : nullptr;
			if (M)
			{
				G->LoadedMeshes.AddUnique(M);   // keep it loaded
				if (!M->IsRooted())
				{
					M->AddToRoot();
				}
			}
		}));
	}
}

void UBRGoreComponent::LoadJoints()
{
	Joints.Reset();
	SectionProximal.Reset();
	PrewarmPaths.Reset();
	ABRHumanTarget* T = Target.Get();
	const TSharedPtr<FJsonObject> V = T ? BRGoreCfgNS::VariantJson(T->GetVariant()) : nullptr;
	const TSharedPtr<FJsonObject> Sev = BRData::Obj(V, TEXT("sever"));
	if (!Sev.IsValid())
	{
		UE_LOG(LogBRGore, Warning, TEXT("BRGORE %s: variant %s has no sever points (variants.json sever)"), T ? *T->GetName() : TEXT("?"), T ? *T->GetVariant().ToString() : TEXT("?"));
		return;
	}
	for (const TPair<FString, TSharedPtr<FJsonValue>>& It : Sev->Values)
	{
		const TSharedPtr<FJsonObject> O = It.Value.IsValid() ? It.Value->AsObject() : nullptr;
		if (!O.IsValid())
		{
			continue;
		}
		FJoint J;
		J.Key = FName(*FString(*It.Key));
		J.Kind = BRGoreCfgNS::KindOf(J.Key);
		J.Bone = FName(*BRData::Str(O, TEXT("bone")));
		J.Proximal = FName(*BRData::Str(O, TEXT("proximal")));
		J.Distal = FName(*BRData::Str(O, TEXT("distal")));
		J.StumpCapPath = BRData::Str(O, TEXT("stumpCap"));
		J.SevPath = BRData::Str(O, TEXT("severedLimb"));
		J.CapRadiusCm = static_cast<float>(BRData::Num(O, TEXT("capRadiusCm"), 0.0));
		if (J.Bone.IsNone() || J.Distal.IsNone())
		{
			continue;
		}
		SectionProximal.Add(J.Distal, J.Proximal);
		if (!J.StumpCapPath.IsEmpty()) PrewarmPaths.Add(J.StumpCapPath);
		if (!J.SevPath.IsEmpty()) PrewarmPaths.Add(J.SevPath);
		Joints.Add(MoveTemp(J));
	}
}

const UBRGoreComponent::FJoint* UBRGoreComponent::FindJointByBone(FName Bone) const
{
	return Joints.FindByPredicate([Bone](const FJoint& J) { return J.Bone == Bone; });
}

const UBRGoreComponent::FJoint* UBRGoreComponent::FindJoint(FName Key) const
{
	return Joints.FindByPredicate([Key](const FJoint& J) { return J.Key == Key; });
}

void UBRGoreComponent::DistalSections(FName Section, TArray<FName>& Out) const
{
	Out.Reset();
	Out.Add(Section);
	for (int32 I = 0; I < Out.Num(); ++I)
	{
		for (const TPair<FName, FName>& It : SectionProximal)
		{
			if (It.Value == Out[I] && !Out.Contains(It.Key))
			{
				Out.Add(It.Key);
			}
		}
	}
}

USkeletalMesh* UBRGoreComponent::LoadMesh(const FString& Path)
{
	if (Path.IsEmpty())
	{
		return nullptr;
	}
	USkeletalMesh* M = FindObject<USkeletalMesh>(nullptr, *Path);
	if (!M)
	{
		M = LoadObject<USkeletalMesh>(nullptr, *Path);
		UE_LOG(LogBRGore, Log, TEXT("BRGORE sync load %s (%s)"), *Path, M ? TEXT("ok") : TEXT("FAILED"));
	}
	if (M)
	{
		LoadedMeshes.AddUnique(M);
		if (!M->IsRooted())
		{
			M->AddToRoot();   // gore assets stay loaded across key H respawns (a GC in between made the next sever sync-load)
		}
	}
	return M;
}

BRGore::FSkinSourcePtr UBRGoreComponent::SkinSource(const USkeletalMesh* Mesh)
{
	if (!Mesh)
	{
		return nullptr;
	}
	if (const BRGore::FSkinSourcePtr* F = BRGoreImpl::SkinCache().Find(FObjectKey(Mesh)))
	{
		return *F;
	}
	TSharedPtr<BRGore::FSkinSource, ESPMode::ThreadSafe> S;
#if WITH_EDITORONLY_DATA
	const FSkeletalMeshModel* Model = const_cast<USkeletalMesh*>(Mesh)->GetImportedModel();
	if (Model && Model->LODModels.Num() > 0)
	{
		const double T0 = FPlatformTime::Seconds();
		const FSkeletalMeshLODModel& L = Model->LODModels[0];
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
		const FSkeletalMeshLODInfo* Info = Mesh->GetLODInfo(0);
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
				// the 4 largest influences, renormalised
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
		UE_LOG(LogBRGore, Log, TEXT("BRGORE skin source %s: %d verts, %d tris, %d slots, %d bones (%.2f ms)"), *Mesh->GetName(), S->Pos.Num(), S->NumTris(), S->SlotNames.Num(),
		       S->BoneNames.Num(), (FPlatformTime::Seconds() - T0) * 1000.0);
	}
#endif
	if (!S.IsValid())
	{
		UE_LOG(LogBRGore, Warning, TEXT("BRGORE %s: no LOD0 source data (cooked build?): severed parts are not destructible"), *Mesh->GetName());
	}
	BRGore::FSkinSourcePtr Out = S;
	BRGoreImpl::SkinCache().Add(FObjectKey(Mesh), Out);
	return Out;
}

UPhysicsAsset* UBRGoreComponent::PartPhysicsAsset(const FJoint& J)
{
	if (const TObjectPtr<UPhysicsAsset>* F = PartPAs.Find(J.Key))
	{
		return F->Get();
	}
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	UPhysicsAsset* Src = Body ? Body->GetPhysicsAsset() : nullptr;
	const USkinnedAsset* Mesh = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!Src || !Mesh)
	{
		return nullptr;
	}
	// shared by every target of the variant (the source asset + joint)
	static TMap<FString, TWeakObjectPtr<UPhysicsAsset>> Shared;
	const FString Key = Src->GetPathName() + TEXT("|") + J.Bone.ToString();
	if (UPhysicsAsset* S = Shared.FindRef(Key).Get())
	{
		PartPAs.Add(J.Key, S);
		return S;
	}
	const double T0 = FPlatformTime::Seconds();
	const FReferenceSkeleton& RS = Mesh->GetRefSkeleton();
	const int32 Cut = RS.FindBoneIndex(J.Bone);
	auto Below = [&](FName B)
	{
		int32 I = RS.FindBoneIndex(B);
		while (I != INDEX_NONE)
		{
			if (I == Cut) return true;
			I = RS.GetParentIndex(I);
		}
		return false;
	};
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	UPhysicsAsset* Pa = NewObject<UPhysicsAsset>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UPhysicsAsset::StaticClass(),
	                                             FName(*FString::Printf(TEXT("PA_BRGore_%s"), *J.Key.ToString()))), RF_Transient);
	TArray<int32> SrcIdx;
	for (int32 I = 0; I < Src->SkeletalBodySetups.Num(); ++I)
	{
		USkeletalBodySetup* B = Src->SkeletalBodySetups[I];
		if (B && Below(B->BoneName))
		{
			USkeletalBodySetup* D = DuplicateObject<USkeletalBodySetup>(B, Pa);
			D->PhysicsType = EPhysicsType::PhysType_Default;
			D->DefaultInstance.bUseCCD = C.bCcd;
			Pa->SkeletalBodySetups.Add(D);
			SrcIdx.Add(I);
		}
	}
	for (UPhysicsConstraintTemplate* Ct : Src->ConstraintSetup)
	{
		if (Ct && Below(Ct->DefaultInstance.GetChildBoneName()) && Below(Ct->DefaultInstance.GetParentBoneName()))
		{
			Pa->ConstraintSetup.Add(DuplicateObject<UPhysicsConstraintTemplate>(Ct, Pa));
		}
	}
	Pa->UpdateBodySetupIndexMap();
	Pa->UpdateBoundsBodiesArray();
	for (int32 A = 0; A < SrcIdx.Num(); ++A)
	{
		for (int32 B = A + 1; B < SrcIdx.Num(); ++B)
		{
			if (!Src->IsCollisionEnabled(SrcIdx[A], SrcIdx[B]))
			{
				Pa->DisableCollision(A, B);
			}
		}
	}
	for (USkeletalBodySetup* B : Pa->SkeletalBodySetups)
	{
		B->CreatePhysicsMeshes();
	}
	Pa->AddToRoot();   // shared by every target of the variant, for the session (a few KB)
	Shared.Add(Key, Pa);
	PartPAs.Add(J.Key, Pa);
	UE_LOG(LogBRGore, Log, TEXT("BRGORE part physics %s: %d bodies, %d constraints (%.2f ms)"), *J.Key.ToString(), Pa->SkeletalBodySetups.Num(), Pa->ConstraintSetup.Num(),
	       (FPlatformTime::Seconds() - T0) * 1000.0);
	return Pa;
}

UMaterialInterface* UBRGoreComponent::GoreMaterial(int32 Which)
{
	if (GoreMats.Num() < 4)
	{
		const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
		GoreMats.SetNum(4);
		auto Get = [](const FString& Path)
		{
			UMaterialInterface* M = FindObject<UMaterialInterface>(nullptr, *Path);   // async-loaded by Setup()
			return M ? M : LoadObject<UMaterialInterface>(nullptr, *Path);
		};
		UMaterialInterface* Flesh = Get(C.FleshPath);
		UMaterialInterface* Bone = Get(C.BonePath);
		UMaterialInterface* Organ = Get(C.OrganPath);
		if (Flesh)
		{
			// 0: cut faces of severed parts (muscle band; MATS' pulp ops write vertex colour R = fleshLayer)
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Flesh, GetTransientPackage());
			M->SetScalarParameterValue(TEXT("UseVertexColor"), 0.f);
			M->SetScalarParameterValue(TEXT("Depth"), C.InteriorDepthCm);
			GoreMats[0] = M;
			// 1: scalp band of the skull plates (vertex colour R = depth / MaxDepth: skin -> subcutis / galea)
			UMaterialInstanceDynamic* S = UMaterialInstanceDynamic::Create(Flesh, GetTransientPackage());
			S->SetScalarParameterValue(TEXT("UseVertexColor"), 1.f);
			S->SetScalarParameterValue(TEXT("Depth"), 0.f);
			S->SetScalarParameterValue(TEXT("MaxDepth"), static_cast<float>(C.Head.FleshMaxDepthCm));
			S->SetScalarParameterValue(TEXT("SkinCm"), C.ScalpSkinCm);
			S->SetScalarParameterValue(TEXT("FatCm"), C.ScalpFatCm);
			GoreMats[1] = S;
		}
		if (Bone)
		{
			// 2: calvarium (vertex colour G = diploe / marrow)
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Bone, GetTransientPackage());
			M->SetScalarParameterValue(TEXT("UseVertexColor"), 1.f);
			GoreMats[2] = M;
		}
		if (Organ)
		{
			UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Organ, GetTransientPackage());
			M->SetScalarParameterValue(TEXT("UseVertexColor"), 0.f);
			M->SetVectorParameterValue(TEXT("OrganColor"), C.BrainColor);
			GoreMats[3] = M;
		}
	}
	return GoreMats.IsValidIndex(Which) ? GoreMats[Which].Get() : nullptr;
}

UMaterialInstanceDynamic* UBRGoreComponent::CapMid(UMaterialInterface* Base)
{
	if (!Base)
	{
		return nullptr;
	}
	if (const TObjectPtr<UMaterialInstanceDynamic>* F = CapMids.Find(Base))
	{
		return F->Get();
	}
	const BRGoreCfgNS::FCfg& Cf = BRGoreCfgNS::Get();
	UMaterialInterface* Parent = Base;
	UTexture* CapTex = nullptr;
	UTexture* CapNTex = nullptr;
	if (!Cf.CapMaterialPath.IsEmpty())
	{
		// the cross-section textures stay HUMANASSET's (per variant and joint); the master is the procedural W5 one
		if (UMaterialInterface* Master = LoadObject<UMaterialInterface>(nullptr, *Cf.CapMaterialPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Base->GetTextureParameterValue(FHashedMaterialParameterInfo(FName(TEXT("CapTex"))), CapTex);
			Base->GetTextureParameterValue(FHashedMaterialParameterInfo(FName(TEXT("CapNormalTex"))), CapNTex);
			if (CapTex)
			{
				Parent = Master;
			}
		}
	}
	UE_LOG(LogTemp, Display, TEXT("BRGORE cap MID for %s: master %s, CapTex %s, CapNormalTex %s -> parent %s"), *Base->GetName(), Cf.CapMaterialPath.IsEmpty() ? TEXT("-") : *Cf.CapMaterialPath,
	       CapTex ? *CapTex->GetName() : TEXT("none"), CapNTex ? *CapNTex->GetName() : TEXT("none"), *Parent->GetName());
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage());
	if (Parent != Base)
	{
		Mid->SetTextureParameterValue(TEXT("CapTex"), CapTex);
		if (CapNTex)
		{
			Mid->SetTextureParameterValue(TEXT("CapNormalTex"), CapNTex);
		}
	}
	Mid->SetScalarParameterValue(TEXT("BloodAll"), Cf.CapBloodAll);
	Mid->SetScalarParameterValue(TEXT("Wetness"), Cf.CapWetness);
	CapMids.Add(Base, Mid);
	return Mid;
}

USkeletalMeshComponent* UBRGoreComponent::TakeStumpCap(const FJoint& J, bool bVisible)
{
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	USkeletalMeshComponent* Cap = nullptr;
	TObjectPtr<USkeletalMeshComponent> Pooled;
	if (CapPool.RemoveAndCopyValue(J.Key, Pooled) && IsValid(Pooled.Get()))
	{
		Cap = Pooled.Get();
		Cap->SetVisibility(bVisible);
	}
	else if (Body)
	{
		Cap = MakeFollower(T, Body, Body, LoadMesh(J.StumpCapPath), FName(*FString::Printf(TEXT("gorecap_%s"), *J.Key.ToString())), nullptr, bVisible, true);
	}
	if (Cap)
	{
		StumpCaps.Add(J.Key, Cap);
		CapComps.AddUnique(Cap);
	}
	return Cap;
}

USkeletalMeshComponent* UBRGoreComponent::MakeFollower(AActor* OwnerActor, USceneComponent* Parent, USkinnedMeshComponent* Leader, USkeletalMesh* Mesh, FName Name,
                                                       const USkeletalMeshComponent* CopyMatsFrom, bool bVisible, bool bCap)
{
	if (!OwnerActor || !Mesh)
	{
		return nullptr;
	}
	USkeletalMeshComponent* C = NewObject<USkeletalMeshComponent>(OwnerActor, MakeUniqueObjectName(OwnerActor, USkeletalMeshComponent::StaticClass(), Name), RF_Transient);
	C->SetSkeletalMeshAsset(Mesh);
	C->SetupAttachment(Parent);
	C->SetLeaderPoseComponent(Leader);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetGenerateOverlapEvents(false);
	C->bCastDynamicShadow = true;
	C->SetVisibility(bVisible);
	const TArray<FSkeletalMaterial>& Slots = Mesh->GetMaterials();
	for (int32 I = 0; I < Slots.Num(); ++I)
	{
		const FName Slot = Slots[I].MaterialSlotName;
		const int32 Src = CopyMatsFrom ? CopyMatsFrom->GetMaterialIndex(Slot) : INDEX_NONE;
		if (Src != INDEX_NONE)
		{
			C->SetMaterial(I, CopyMatsFrom->GetMaterial(Src));
		}
		else if (bCap || Slot.ToString().StartsWith(TEXT("cap")))
		{
			// fresh traumatic-amputation surface: wet and bloody (M_BRH_Cap BloodAll / Wetness)
			if (UMaterialInstanceDynamic* Mid = CapMid(Slots[I].MaterialInterface))
			{
				C->SetMaterial(I, Mid);
			}
		}
	}
	C->RegisterComponent();
	OwnerActor->AddInstanceComponent(C);
	return C;
}

// ─── wound -> gate ───────────────────────────────────────────────────────────────────────────────────────────────────
void UBRGoreComponent::HandleWound(const FBRWoundEvent& W)
{
	ABRHumanTarget* T = Target.Get();
	if (!T)
	{
		return;
	}
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	const FJoint* J = W.SeverJoint.IsNone() ? nullptr : FindJointByBone(W.SeverJoint);
	float SegE = W.SeverEnergyJ;
	FString Implied;
	if (!J && C.ImpliedCavityRatio > 0.f && !W.EntryBone.IsNone() && (!W.bExit || W.ExitBone == W.EntryBone))
	{
		// a whole hand / foot crossed by a temporary cavity several times its own thickness: the small bones (metacarpals,
		// tarsals) are blown apart even when the channel geometry passed between them (design; the energy is the event's,
		// all of it deposited in that segment)
		// nearest authored sever point of the struck segment (WOUND's anatomy.json severPoints) to the channel's middle
		const FJoint* Jd = nullptr;
		const TPair<FName, FName>* Sp = C.ImpliedSegments.Contains(W.EntryBone) ? C.SeverPoints.Find(W.EntryBone) : nullptr;
		if (Sp && T->GetBody())
		{
			const FVector Mid = W.bExit ? (W.EntryWorld + W.ExitWorld) * 0.5 : W.ExitWorld;
			const double D0 = FVector::Dist(Mid, T->GetBody()->GetBoneLocation(Sp->Key)), D1 = FVector::Dist(Mid, T->GetBody()->GetBoneLocation(Sp->Value));
			Jd = FindJointByBone(D0 <= D1 ? Sp->Key : Sp->Value);
		}
		if (Jd)
		{
			float PathCm = 0.f, MaxTemp = 0.f;
			for (const FBRWoundSegment& Sg : W.Channel)
			{
				PathCm = FMath::Max(PathCm, Sg.ExitCm);
				MaxTemp = FMath::Max(MaxTemp, Sg.TempRadiusCm);
			}
			if (PathCm > 0.5f && MaxTemp >= C.ImpliedCavityRatio * 0.5f * PathCm)
			{
				J = Jd;
				SegE = W.DepositedJ;
				Implied = FString::Printf(TEXT(" bone-destroyed=implied (temp cavity r %.1f cm vs half path %.1f cm)"), MaxTemp, 0.5f * PathCm);
			}
		}
	}
	if (!J)
	{
		if (C.bLogAll)
		{
			UE_LOG(LogBRGore, Log, TEXT("BRGORE gate %s #%d %s entry=%s bone-destroyed=no segE=%.0f J dep=%.0f J -> none"), *T->GetName(), W.Id, *W.Weapon.ToString(),
			       *W.EntryBone.ToString(), W.SeverEnergyJ, W.DepositedJ);
		}
		return;
	}
	const bool bHead = J->Kind == FName(TEXT("neck"));
	// the energy went into a bulkier segment PROXIMAL to the cut (lower thigh -> knee, upper arm -> elbow): its whole
	// cross-section has to be disrupted, so the threshold scales with that segment (gore.json segmentScale)
	float SegScale = 1.f;
	const USkeletalMeshComponent* Body = T->GetBody();
	if (!bHead && Body && !W.EntryBone.IsNone() && W.EntryBone != J->Bone && !Body->BoneIsChildOf(W.EntryBone, J->Bone))
	{
		const FString Eb = W.EntryBone.ToString();
		for (const TPair<FString, float>& It : C.SegmentScale)
		{
			if (Eb.Contains(It.Key))
			{
				SegScale = It.Value;
			}
		}
	}
	const float Th = (bHead ? C.HeadJ : C.ThresholdJ.FindRef(J->Kind)) * SegScale;
	const float X = Th > 0.f ? SegE / Th : 0.f;
	const float P = BRGoreImpl::Smooth01((X - C.RampLo) / (C.RampHi - C.RampLo));
	const float Roll = Rng.FRand();
	const int32 Need = bHead ? C.LevelHead : C.LevelSever;
	const bool bLevel = C.GoreLevel >= Need;
	const bool bGone = bHead ? (bHeadDone || bHeadPending) : (SeveredJoints.Contains(J->Key) || GoneSections.Contains(J->Distal));
	const bool bPass = Roll < P && bLevel && !bGone;
	UE_LOG(LogBRGore, Log, TEXT("BRGORE gate %s #%d %s entry=%s joint=%s bone=%s segE=%.0f J th=%.0f J (seg x%.1f) E/th %.2f P=%.2f roll=%.2f level=%d/%d%s%s -> %s"), *T->GetName(), W.Id,
	       *W.Weapon.ToString(), *W.EntryBone.ToString(), *J->Key.ToString(), *J->Bone.ToString(), SegE, Th, SegScale, X, P, Roll, C.GoreLevel, Need,
	       bGone ? TEXT(" (already gone)") : TEXT(""), *Implied, bPass ? (bHead ? TEXT("HEAD DESTROYED") : TEXT("SEVER")) : TEXT("none"));
	if (!bPass)
	{
		return;
	}
	FString Why;
	if (bHead)
	{
		StartHead(&W, W.DirWorld, SegE, &Why);
	}
	else
	{
		DoSever(*J, W.MomentumDepositedNs, W.bExit ? (W.EntryWorld + W.ExitWorld) * 0.5 : W.ExitWorld, &Why, &W);
	}
	if (!Why.IsEmpty())
	{
		UE_LOG(LogBRGore, Warning, TEXT("BRGORE %s %s: %s"), *T->GetName(), *J->Key.ToString(), *Why);
	}
}

bool UBRGoreComponent::ForceSever(FName JointKey, const FVector& MomentumNs, FString* OutWhy)
{
	const FJoint* J = FindJoint(JointKey);
	if (!J)
	{
		if (OutWhy) *OutWhy = FString::Printf(TEXT("no sever point '%s'"), *JointKey.ToString());
		return false;
	}
	if (J->Kind == FName(TEXT("neck")))
	{
		const ABRHumanTarget* T = Target.Get();
		return ForceHead(T ? T->GetActorForwardVector() : FVector::ForwardVector, BRGoreCfgNS::Get().HeadJ * 1.3f, OutWhy);
	}
	const USkeletalMeshComponent* Body = Target.IsValid() ? Target->GetBody() : nullptr;
	const FVector At = Body ? Body->GetBoneLocation(J->Bone) : FVector::ZeroVector;
	return DoSever(*J, MomentumNs, At, OutWhy);
}

bool UBRGoreComponent::ForceHead(const FVector& DirWorld, float EnergyJ, FString* OutWhy)
{
	return StartHead(nullptr, DirWorld, EnergyJ, OutWhy);
}

// ─── sever ───────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRGoreComponent::DoSever(const FJoint& J, const FVector& MomentumNs, const FVector& HitWorld, FString* OutWhy, const FBRWoundEvent* W)
{
	const double T0 = FPlatformTime::Seconds();
	ABRHumanTarget* T = Target.Get();
	UWorld* World = GetWorld();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	if (!T || !World || !Body)
	{
		return false;
	}
	if (SeveredJoints.Contains(J.Key) || GoneSections.Contains(J.Distal))
	{
		if (OutWhy) *OutWhy = TEXT("already severed");
		return false;
	}
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	USkeletalMesh* SevMesh = LoadMesh(J.SevPath);
	USkeletalMesh* CapMesh = LoadMesh(J.StumpCapPath);
	UPhysicsAsset* Pa = PartPhysicsAsset(J);
	USkeletalMeshComponent* DistalComp = T->FindSection(J.Distal);
	if (!SevMesh || !Pa || Pa->SkeletalBodySetups.Num() == 0)
	{
		if (OutWhy) *OutWhy = FString::Printf(TEXT("missing assets (sev %d, physics %d)"), SevMesh ? 1 : 0, Pa ? Pa->SkeletalBodySetups.Num() : -1);
		return false;
	}
	const double TAssets = FPlatformTime::Seconds();
	// the part: the cut section (as its _sev mesh) + every further distal section still on the body + the stump caps
	// already shown on those sections (an earlier, more distal sever)
	TArray<FName> Secs;
	DistalSections(J.Distal, Secs);
	Secs.RemoveAll([this](const FName& S) { return GoneSections.Contains(S); });
	TArray<FName> CarriedCaps;
	for (const FJoint& Jo : Joints)
	{
		if (SeveredJoints.Contains(Jo.Key) && Secs.Contains(Jo.Proximal) && StumpCaps.Contains(Jo.Key))
		{
			CarriedCaps.Add(Jo.Key);
		}
	}
	// the cut bodies' state NOW (before BODYPHYS terminates them on OnSever)
	struct FBodyState { FName Bone; FTransform Xf; FVector V, W; float Kg; };
	TArray<FBodyState> States;
	float PartKg = 0.f;
	for (const USkeletalBodySetup* Bs : Pa->SkeletalBodySetups)
	{
		FBodyState S;
		S.Bone = Bs->BoneName;
		const int32 Bi = Body->GetBoneIndex(S.Bone);
		S.Xf = Bi != INDEX_NONE ? Body->GetBoneTransform(Bi) : Body->GetComponentTransform();
		const FBodyInstance* BI = Body->GetBodyInstance(S.Bone);
		S.V = BI && BI->IsValidBodyInstance() ? BI->GetUnrealWorldVelocity() : FVector::ZeroVector;
		S.W = BI && BI->IsValidBodyInstance() ? BI->GetUnrealWorldAngularVelocityInRadians() : FVector::ZeroVector;
		S.Kg = BI && BI->IsValidBodyInstance() ? BI->GetBodyMass() : Bs->DefaultInstance.GetMassOverride();
		PartKg += S.Kg;
		States.Add(S);
	}
	PartKg = FMath::Max(PartKg, 0.05f);
	// a share of the bullet's deposited momentum (the rest went into the stump and the ejected tissue), capped
	FVector Dv = MomentumNs * (100.0 * C.ImpulseShare / PartKg);   // N s -> kg cm/s, / kg = cm/s
	const double MaxV = C.MaxSpeedMs * 100.0;
	if (Dv.Size() > MaxV)
	{
		Dv = Dv.GetSafeNormal() * MaxV;
	}
	// spin from the off-centre impulse (r x dp / I, I ~ m L^2 / 12 of the part)
	FVector Spin = FVector::ZeroVector;
	if (States.Num() > 0)
	{
		const FVector Cm = States[0].Xf.GetLocation();
		const FVector R = (HitWorld - Cm) / 100.0;                    // m
		const double L = FMath::Max(0.08, 0.3 * FMath::Sqrt(PartKg)); // m, rough part length
		const double I = PartKg * L * L / 12.0;
		Spin = FVector::CrossProduct(R, MomentumNs * C.ImpulseShare) / FMath::Max(1e-4, I);
		if (Spin.Size() > C.MaxSpinRadS)
		{
			Spin = Spin.GetSafeNormal() * C.MaxSpinRadS;
		}
	}
	// spawn the part (deferred: mesh / physics asset / materials before the components register)
	FActorSpawnParameters Sp;
	Sp.Owner = T;
	Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Sp.bDeferConstruction = true;
	Sp.ObjectFlags |= RF_Transient;
	const FTransform BodyXf = Body->GetComponentTransform();
	const double TPre = FPlatformTime::Seconds();
	ABRGorePart* A = World->SpawnActor<ABRGorePart>(ABRGorePart::StaticClass(), BodyXf, Sp);
	if (!A)
	{
		if (OutWhy) *OutWhy = TEXT("spawn failed");
		return false;
	}
	const double TActor = FPlatformTime::Seconds();
	A->Tags.Add(TEXT("BRGorePart"));
	A->Tags.Add(FName(*FString::Printf(TEXT("BRMat=%s"), *C.LimbMat.ToString())));
	USkeletalMeshComponent* L = A->Limb;
	L->SetSkeletalMeshAsset(SevMesh);
	L->SetPhysicsAsset(Pa);
	L->SetVisibility(false);   // revealed next tick, once its physics pose is blended in
	const TArray<FSkeletalMaterial>& Slots = SevMesh->GetMaterials();
	for (int32 I = 0; I < Slots.Num(); ++I)
	{
		const FName Slot = Slots[I].MaterialSlotName;
		const int32 Src = DistalComp ? DistalComp->GetMaterialIndex(Slot) : INDEX_NONE;
		if (Src != INDEX_NONE)
		{
			L->SetMaterial(I, DistalComp->GetMaterial(Src));   // the section's live materials (BLOOD's wound / blood masks)
		}
		else if (UMaterialInstanceDynamic* Mid = CapMid(Slots[I].MaterialInterface))
		{
			L->SetMaterial(I, Mid);   // the limb cap (shared wet / bloody MID)
		}
	}
	const double TSetup = FPlatformTime::Seconds();
	A->FinishSpawning(BodyXf);
	const double TSpawn = FPlatformTime::Seconds();
	// current pose + velocities on the part's bodies
	for (FBodyInstance* BI : L->Bodies)
	{
		if (!BI || !BI->BodySetup.IsValid())
		{
			continue;
		}
		const FName Bn = BI->BodySetup->BoneName;
		if (const FBodyState* S = States.FindByPredicate([Bn](const FBodyState& X) { return X.Bone == Bn; }))
		{
			BI->SetBodyTransform(S->Xf, ETeleportType::TeleportPhysics);
		}
	}
	const double TTele = FPlatformTime::Seconds();
	L->SetSimulatePhysics(true);
	const double TSim = FPlatformTime::Seconds();
	for (FBodyInstance* BI : L->Bodies)
	{
		if (!BI || !BI->BodySetup.IsValid())
		{
			continue;
		}
		const FName Bn = BI->BodySetup->BoneName;
		if (const FBodyState* S = States.FindByPredicate([Bn](const FBodyState& X) { return X.Bone == Bn; }))
		{
			BI->SetLinearVelocity(S->V + Dv, false);
			BI->SetAngularVelocityInRadians(S->W + Spin, false);
		}
	}
	// further distal sections + carried caps follow the part
	FPart P;
	P.Actor = A;
	P.Joint = J.Key;
	P.Bone = J.Bone;
	P.SpawnT = World->GetTimeSeconds();
	P.MassKg = PartKg;
	P.Bodies = Pa->SkeletalBodySetups.Num();
	P.SpawnFrame = GFrameCounter;
	if (DistalComp)
	{
		P.HideOnReveal.Add(DistalComp);
	}
	// the further distal sections / carried caps and the frozen idle pose are built in the reveal frame (RevealPart)
	for (int32 I = 1; I < Secs.Num(); ++I)
	{
		if (USkeletalMeshComponent* Sc = T->FindSection(Secs[I]))
		{
			P.PendingFollowers.Add(TPair<FName, TWeakObjectPtr<USkeletalMeshComponent>>(Secs[I], Sc));
			P.HideOnReveal.Add(Sc);
		}
	}
	for (const FName& Ck : CarriedCaps)
	{
		if (USkeletalMeshComponent* Bc = StumpCaps.FindRef(Ck).Get())
		{
			P.PendingFollowers.Add(TPair<FName, TWeakObjectPtr<USkeletalMeshComponent>>(FName(*FString::Printf(TEXT("cap_%s"), *Ck.ToString())), Bc));
			P.HideOnReveal.Add(Bc);
		}
		StumpCaps.Remove(Ck);
	}
	P.bAnimPending = true;
	// the stump cap on the body (pooled, hidden; shown with the part)
	if (USkeletalMeshComponent* Cap = TakeStumpCap(J, false))
	{
		P.RevealComps.Add(Cap);
	}
	(void)CapMesh;
	// the shot went through the part itself: replay it on the part once it is a fragment (FinishPartMesh)
	if (W && C.bReplayHit && !W->EntryBone.IsNone() && (W->EntryBone == J.Bone || Body->BoneIsChildOf(W->EntryBone, J.Bone)))
	{
		const int32 Bi = Body->GetBoneIndex(W->EntryBone);
		if (Bi != INDEX_NONE)
		{
			const FTransform Tm = Body->GetBoneTransform(Bi);
			P.bPendingHit = true;
			P.HitBone = W->EntryBone;
			P.HitLocal = Tm.InverseTransformPosition(W->EntryWorld);
			P.HitDirLocal = Tm.InverseTransformVectorNoScale(W->DirWorld);
			P.HitSpeedMs = W->ImpactSpeedMs;
			P.HitMassKg = W->BulletMassKg;
			P.HitDiamM = W->BulletDiameterM;
		}
	}
	SeveredJoints.Add(J.Key);
	for (const FName& S : Secs)
	{
		GoneSections.Add(S);
	}
	const double TParts = FPlatformTime::Seconds();
	// bones whose bodies get terminated (below) must keep their animated local pose under the stump: with a simulated
	// root body the engine's physics blend otherwise puts every kinematic / terminated body's bone at the component
	// origin (PhysAnim.cpp BlendPhysicsBones: bSimulatedRootBody branch), stretching the stump edge across the map
	Body->bLocalSpaceKinematics = true;
	// tell BODYPHYS / BLOOD (BODYPHYS removes the cut subtree's bodies from the body's simulation)
	T->OnSever.Broadcast(J.Bone, L);
	const double TNotify = FPlatformTime::Seconds();
	const FBodyInstance* Left = Body->GetBodyInstance(J.Bone);
	bool bFallback = false;
	if (Left && Left->IsValidBodyInstance())
	{
		Body->TermBodiesBelow(J.Bone);   // nobody took the bodies off: invisible limb bodies must not stop bullets
		bFallback = true;
	}
	const double T1 = FPlatformTime::Seconds();
	const float Ms = static_cast<float>((T1 - T0) * 1000.0);
	BRGoreImpl::CostLog().Add(Ms);
	if (BRGoreImpl::CostLog().Num() > 512)
	{
		BRGoreImpl::CostLog().RemoveAt(0, BRGoreImpl::CostLog().Num() - 512);
	}
	const float OwnMs = static_cast<float>(((TParts - T0) + (T1 - TNotify)) * 1000.0);   // GORE's own share (without the OnSever handlers)
	UE_LOG(LogBRGore, Log, TEXT("BRGORE sever %s %s (bone %s): part %s %.2f kg %d bodies, sections %d, caps carried %d, dv %.1f m/s spin %.1f rad/s%s | gt %.2f ms, GORE %.2f (assets %.2f, prep %.2f, actor %.2f, setup %.2f, finish %.2f, teleport %.2f, simulate %.2f, rest %.2f, fallback %.2f), OnSever handlers %.2f%s"),
	       *T->GetName(), *J.Key.ToString(), *J.Bone.ToString(), *A->GetName(), PartKg, P.Bodies, Secs.Num(), CarriedCaps.Num(), Dv.Size() / 100.0, Spin.Size(),
	       bFallback ? TEXT(" (bodies terminated by GORE)") : TEXT(""), Ms, OwnMs, (TAssets - T0) * 1000.0, (TPre - TAssets) * 1000.0, (TActor - TPre) * 1000.0,
	       (TSetup - TActor) * 1000.0, (TSpawn - TSetup) * 1000.0, (TTele - TSpawn) * 1000.0, (TSim - TTele) * 1000.0, (TParts - TSim) * 1000.0, (T1 - TNotify) * 1000.0,
	       (TNotify - TParts) * 1000.0, OwnMs > C.SeverWarnMs ? TEXT(" OVER BUDGET") : TEXT(""));
	BRGoreImpl::OwnCostLog().Add(OwnMs);
	Parts.Add(MoveTemp(P));
	return true;
}

void UBRGoreComponent::RevealPart(FPart& P)
{
	ABRGorePart* A = P.Actor.Get();
	if (!A)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	USkeletalMeshComponent* L = A->Limb;
	// second half of the sever: the frozen idle pose (bones without a body: fingers, toes, twist bones) and the further
	// distal sections / carried caps as followers of the part
	if (P.bAnimPending)
	{
		P.bAnimPending = false;
		const ABRHumanTarget* T = Target.Get();
		const USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
		if (UAnimSingleNodeInstance* Bs = Body ? const_cast<USkeletalMeshComponent*>(Body)->GetSingleNodeInstance() : nullptr)
		{
			if (UAnimationAsset* Anim = Bs->GetAnimationAsset())
			{
				L->PlayAnimation(Anim, false);
				if (UAnimSingleNodeInstance* Ls = L->GetSingleNodeInstance())
				{
					Ls->SetPosition(Bs->GetCurrentTime(), false);
					Ls->SetPlayRate(0.f);
				}
			}
		}
	}
	const double TA = FPlatformTime::Seconds();
	for (const TPair<FName, TWeakObjectPtr<USkeletalMeshComponent>>& Pf : P.PendingFollowers)
	{
		USkeletalMeshComponent* Src = Pf.Value.Get();
		const bool bCap = Pf.Key.ToString().StartsWith(TEXT("cap_"));
		if (USkeletalMeshComponent* F = Src ? MakeFollower(A, L, L, Src->GetSkeletalMeshAsset(), Pf.Key, Src, true, bCap) : nullptr)
		{
			A->Followers.Add(F);
		}
	}
	P.PendingFollowers.Reset();
	const double TF = FPlatformTime::Seconds();
	L->SetVisibility(true);
	for (USkeletalMeshComponent* F : A->Followers)
	{
		if (F) F->SetVisibility(true);
	}
	for (const TWeakObjectPtr<USkeletalMeshComponent>& H : P.HideOnReveal)
	{
		if (USkeletalMeshComponent* C = H.Get())
		{
			C->SetVisibility(false);
			if (C->GetOwner() == A)
			{
				continue;
			}
			// a carried cap leaves the body for good
			if (CapComps.Contains(C) && C->GetOwner() == GetOwner())
			{
				CapComps.Remove(C);
				C->DestroyComponent();
			}
		}
	}
	const double T1 = FPlatformTime::Seconds();
	for (const TWeakObjectPtr<USkeletalMeshComponent>& R : P.RevealComps)
	{
		if (USkeletalMeshComponent* C = R.Get())
		{
			C->SetVisibility(true);
		}
	}
	const double T2 = FPlatformTime::Seconds();
	P.State = 1;
	RequestPartMesh(P);
	const double T3 = FPlatformTime::Seconds();
	const float Ms = static_cast<float>((T3 - T0) * 1000.0);
	BRGoreImpl::CostLog().Add(Ms);
	UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s revealed (body sections hidden, stump cap shown): gt %.2f ms (pose %.2f, followers %d %.2f, part + hide %.2f, cap %.2f, mesh request %.2f)"),
	       *A->GetName(), *P.Joint.ToString(), Ms, (TA - T0) * 1000.0, A->Followers.Num(), (TF - TA) * 1000.0, (T1 - TF) * 1000.0, (T2 - T1) * 1000.0, (T3 - T2) * 1000.0);
	BRGoreImpl::OwnCostLog().Add(Ms);
}

void UBRGoreComponent::SettlePart(FPart& P, const TCHAR* Why)
{
	ABRGorePart* A = P.Actor.Get();
	if (!A || P.State == 2)
	{
		return;
	}
	USkeletalMeshComponent* L = A->Limb;
	if (P.State == 0)
	{
		RevealPart(P);
	}
	// sleep, then static: kinematic bodies frozen in the settled pose (still block bullets), no pose evaluation
	L->PutAllRigidBodiesToSleep();
	L->SetSimulatePhysics(false);
	L->bBlendPhysics = true;
	L->KinematicBonesUpdateType = EKinematicBonesUpdateToPhysics::SkipAllBones;
	L->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
	L->SetComponentTickEnabled(false);
	P.bCollideBodies = true;
	P.State = 2;
	const UWorld* W = GetWorld();
	UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s static (%s) after %.2f s at %s"), *A->GetName(), *P.Joint.ToString(), Why, W ? W->GetTimeSeconds() - P.SpawnT : 0.0,
	       *L->GetComponentLocation().ToCompactString());
	RequestPartMesh(P);   // the final pose for the destruction pipeline
}

void UBRGoreComponent::RequestPartMesh(FPart& P)
{
	ABRGorePart* A = P.Actor.Get();
	if (!A || P.bReplaced)
	{
		return;
	}
	P.bWantMesh = true;
	if (P.RegJob != 0)
	{
		return;   // after the job in flight
	}
	USkeletalMeshComponent* L = A->Limb;
	// sources missing from the cache: copy ONE per call (bounded game-thread cost), the rest on the next ticks
	{
		TArray<const USkeletalMesh*> Need = { L->GetSkeletalMeshAsset() };
		for (USkeletalMeshComponent* F : A->Followers)
		{
			if (F) Need.Add(F->GetSkeletalMeshAsset());
		}
		for (const USkeletalMesh* M : Need)
		{
			if (M && !BRGoreImpl::SkinCache().Contains(FObjectKey(M)))
			{
				SkinSource(M);
				return;
			}
		}
	}
	TSharedPtr<FJob, ESPMode::ThreadSafe> J = MakeShared<FJob, ESPMode::ThreadSafe>();
	J->Id = NextJobId++;
	J->Kind = 0;
	J->Part = A;
	J->StartT = FPlatformTime::Seconds();
	TArray<USkeletalMeshComponent*> Comps = { L };
	for (USkeletalMeshComponent* F : A->Followers)
	{
		if (F) Comps.Add(F);
	}
	int32 Base = 0;
	for (USkeletalMeshComponent* Cm : Comps)
	{
		const USkeletalMesh* M = Cm->GetSkeletalMeshAsset();
		BRGore::FSkinSourcePtr Src = SkinSource(M);
		if (!Src.IsValid())
		{
			return;   // no source data: not registrable (logged once per mesh)
		}
		BRGore::FPoseInput In;
		In.Src = Src;
		if (!BRGoreImpl::PoseMatrices(*Src, L, In.Skin))
		{
			return;
		}
		const int32 NSlots = M->GetMaterials().Num();
		for (int32 I = 0; I < NSlots; ++I)
		{
			In.SlotMap.Add(Base + I);
			J->Mats.Add(Cm->GetMaterial(I));
		}
		// slots referenced by triangles but missing in the material list (should not happen)
		for (const int32 S : Src->TriSlot)
		{
			while (In.SlotMap.Num() <= S)
			{
				In.SlotMap.Add(Base + In.SlotMap.Num());
				J->Mats.Add(nullptr);
			}
		}
		Base += In.SlotMap.Num();
		J->Inputs.Add(MoveTemp(In));
	}
	J->Mats.Add(GoreMaterial(0));   // interior (faces cut later)
	P.RegJob = J->Id;
	P.bWantMesh = false;
	Jobs.Add(J);
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [J]()
	{
		const double T0 = FPlatformTime::Seconds();
		TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> M = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
		BRGore::BuildPosedMesh(J->Inputs, *M, J->Opts, &J->PoseStats);
		J->Mesh = M;
		J->WorkerMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		J->bDone = true;
	});
}

void UBRGoreComponent::FinishPartMesh(FJob& J)
{
	FPart* P = Parts.FindByPredicate([&J](const FPart& X) { return X.RegJob == J.Id; });
	if (!P)
	{
		return;
	}
	P->RegJob = 0;
	ABRGorePart* A = P->Actor.Get();
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	if (!A || P->bReplaced || !D || !J.Mesh.IsValid() || J.Mesh->TriangleCount() == 0)
	{
		return;
	}
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	FBRFragmentDesc Desc;
	Desc.MatId = C.LimbMat;
	Desc.Arch = BRData::ResolveMaterial(C.LimbMat, EBRDestMat::Soft).Archetype;
	for (const TWeakObjectPtr<UMaterialInterface>& M : J.Mats)
	{
		Desc.Materials.Add(M.Get());
	}
	Desc.InteriorSlot = Desc.Materials.Num() - 1;
	Desc.MassKg = P->MassKg;
	Desc.bShell = false;
	Desc.Depth = 1;
	Desc.bFx = false;
	TSharedPtr<const FDynamicMesh3, ESPMode::ThreadSafe> Mesh = J.Mesh;
	D->RegisterFragment(A->Limb, Mesh, Desc);
	P->Mesh = J.Mesh;
	P->MeshMats = J.Mats;
	const bool bFirst = !P->bRegistered;
	P->bRegistered = true;
	P->LastRegT = GetWorld()->GetTimeSeconds();
	// the replayed shot is a full CORE promotion + hit of a 3-5k triangle piece (5-15 ms): by default it waits until the
	// part has settled, so it never lands in the frames right after the sever (gore.json limb.replayOnSettle)
	if (P->bPendingHit && (!C.bReplayOnSettle || P->State == 2))
	{
		ReplayHit(*P);
	}
	if (bFirst || P->State == 2)
	{
		UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s registered as %s fragment: %d tris, %d verts (welded %d, non-manifold %d, dropped %d%s), volume %.0f cm3, %.2f kg, worker %.2f ms, latency %.1f ms%s"),
		       *A->GetName(), *P->Joint.ToString(), *C.LimbMat.ToString(), J.PoseStats.Tris, J.PoseStats.Verts, J.PoseStats.Welded, J.PoseStats.NonManifold, J.PoseStats.Dropped,
		       J.PoseStats.bFlipped ? TEXT(", flipped") : TEXT(""), J.PoseStats.SignedVolumeCm3, P->MassKg, J.WorkerMs, (FPlatformTime::Seconds() - J.StartT) * 1000.0,
		       P->State == 2 ? TEXT(" (static pose)") : TEXT(""));
	}
}

void UBRGoreComponent::ReplayHit(FPart& P)
{
	P.bPendingHit = false;
	ABRGorePart* A = P.Actor.Get();
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	USkeletalMeshComponent* L = A ? A->Limb.Get() : nullptr;
	const int32 Bi = L ? L->GetBoneIndex(P.HitBone) : INDEX_NONE;
	if (!D || !L || Bi == INDEX_NONE || !D->IsFragment(L))
	{
		return;
	}
	const FTransform Tm = L->GetBoneTransform(Bi);
	const FVector E = Tm.TransformPosition(P.HitLocal);
	const FVector Dir = Tm.TransformVectorNoScale(P.HitDirLocal).GetSafeNormal(1e-4, FVector::ForwardVector);
	FHitResult H;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRGoreReplay), true);
	if (!L->LineTraceComponent(H, E - Dir * 25.0, E + Dir * 25.0, Q))
	{
		H = FHitResult(A, L, E, -Dir);
	}
	H.Component = L;
	H.HitObjectHandle = FActorInstanceHandle(A);
	FBRDestHit B;
	B.PointCm = FVector(H.ImpactPoint);
	B.Normal = FVector(H.ImpactNormal);
	B.Dir = Dir;
	B.SpeedMs = P.HitSpeedMs;
	B.MassKg = P.HitMassKg;
	B.DiameterM = P.HitDiamM;
	B.EnergyJ = 0.5f * P.HitMassKg * P.HitSpeedMs * P.HitSpeedMs;
	B.MaterialId = BRGoreCfgNS::Get().LimbMat;
	const double T0 = FPlatformTime::Seconds();
	const FBRHitResponse R = D->ApplyBulletHit(H, B, 10.f);
	UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s: the severing shot replayed on the part (%.0f m/s, %.0f J at %s): %s, gt %.2f ms"), *A->GetName(), *P.Joint.ToString(), B.SpeedMs,
	       B.EnergyJ, *B.PointCm.ToCompactString(), R.bPerforated ? *FString::Printf(TEXT("perforated -> %.0f m/s"), R.ExitSpeedMs) : TEXT("stopped"),
	       (FPlatformTime::Seconds() - T0) * 1000.0);
}

void UBRGoreComponent::HandOffPart(FPart& P, const TCHAR* Why)
{
	ABRGorePart* A = P.Actor.Get();
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	if (A && D && P.Mesh.IsValid() && !P.bReplaced)
	{
		// over the severed-part budget: the part becomes an ordinary destruction piece (CORE's unified piece budget and
		// eviction-to-dust take it from here: never silently vanishing)
		const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
		FBRFragmentDesc Desc;
		Desc.MatId = C.LimbMat;
		Desc.Arch = BRData::ResolveMaterial(C.LimbMat, EBRDestMat::Soft).Archetype;
		USkeletalMeshComponent* L = A->Limb;
		for (const TWeakObjectPtr<UMaterialInterface>& M : P.MeshMats) { Desc.Materials.Add(M.Get()); }   // the mesh's own slot order
		Desc.InteriorSlot = Desc.Materials.Num() - 1;
		Desc.MassKg = P.MassKg;
		Desc.bFx = false;
		const FTransform Xf = L->GetComponentTransform();
		const bool bSim = L->IsSimulatingPhysics();
		FDynamicMesh3 Copy = *P.Mesh;
		D->SpawnFragment(MoveTemp(Copy), FTransform(Xf.GetRotation(), Xf.GetLocation()), bSim ? L->GetPhysicsLinearVelocity() : FVector::ZeroVector,
		                 bSim ? L->GetPhysicsAngularVelocityInRadians() : FVector::ZeroVector, Desc, true);
		UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s handed to the destruction budget (%s)"), *A->GetName(), *P.Joint.ToString(), Why);
	}
	else if (A)
	{
		UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s removed without a mesh (%s)"), *A->GetName(), *P.Joint.ToString(), Why);
	}
	DestroyPart(P);
}

void UBRGoreComponent::DestroyPart(FPart& P)
{
	if (ABRGorePart* A = P.Actor.Get())
	{
		if (!A->IsActorBeingDestroyed())
		{
			A->Destroy();
		}
	}
	P.Actor.Reset();
}

void UBRGoreComponent::OnFragmentReplaced(UPrimitiveComponent* Old, UPrimitiveComponent* New)
{
	for (FPart& P : Parts)
	{
		ABRGorePart* A = P.Actor.Get();
		if (A && A->Limb == Old)
		{
			// a hit / blast promoted the part to a destruction piece (its mesh contains the followers too)
			P.bReplaced = true;
			for (USkeletalMeshComponent* F : A->Followers)
			{
				if (F) F->SetVisibility(false);
			}
			UE_LOG(LogBRGore, Log, TEXT("BRGORE part %s %s promoted to destruction piece %s"), *A->GetName(), *P.Joint.ToString(), New ? *New->GetName() : TEXT("(dust)"));
		}
	}
}

// ─── head ────────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRGoreComponent::StartHead(const FBRWoundEvent* W, const FVector& DirWorld, float EnergyJ, FString* OutWhy)
{
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	const FJoint* J = Joints.FindByPredicate([](const FJoint& X) { return X.Kind == FName(TEXT("neck")); });
	if (!Body || !J)
	{
		if (OutWhy) *OutWhy = TEXT("no body / neck sever point");
		return false;
	}
	if (bHeadDone || bHeadPending)
	{
		if (OutWhy) *OutWhy = TEXT("head already destroyed");
		return false;
	}
	const double T0 = FPlatformTime::Seconds();
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	USkeletalMeshComponent* Head = T->FindSection(J->Distal);
	// W9 MHGORE: a MetaHuman face replaces the head section: the pieces come from the POSED face
	USkeletalMeshComponent* MHFace = BRGoreMH::FaceMesh(T);
	if (MHFace)
	{
		Head = MHFace;
	}
	USkeletalMesh* HeadMesh = Head ? Head->GetSkeletalMeshAsset() : nullptr;
	// W9 MHGORE: the face's LOD0 is ~2x as dense as the old head: the pieces come from a lower LOD (same UV layout, its own
	// skin slot / material instance with the same blood masks) so plates cost the same to spawn as before
	BRGore::FSkinSourcePtr Src = MHFace ? BRGoreMH::SkinSourceLOD(HeadMesh, BRGoreMH::PickLOD(HeadMesh, static_cast<int32>(BRData::Num(BRGoreMH::Tuning(), TEXT("gore.headPiecesMinVerts"), 15000))))
	                                    : SkinSource(HeadMesh);
	if (!Src.IsValid())
	{
		if (OutWhy) *OutWhy = TEXT("no head source data");
		return false;
	}
	LoadMesh(J->StumpCapPath);
	TSharedPtr<FJob, ESPMode::ThreadSafe> Jb = MakeShared<FJob, ESPMode::ThreadSafe>();
	Jb->Id = NextJobId++;
	Jb->Kind = 1;
	Jb->StartT = T0;
	BRGore::FPoseInput In;
	In.Src = Src;
	if (MHFace)
	{
		BRGoreMH::PoseMatrices(*Src, MHFace, Body, In.Skin);   // W9 MHGORE: the face's own pose (RigLogic joints), body frame
	}
	else
	{
	BRGoreImpl::PoseMatrices(*Src, Body, In.Skin);
	}
	const int32 SkinSlot = MHFace ? BRGoreMH::SkinSlot(*Src) : Src->FindSlot(TEXT("skin"));
	for (int32 I = 0; I < Src->SlotNames.Num(); ++I)
	{
		In.SlotMap.Add(I == SkinSlot ? 0 : -1);
	}
	// hair cards (head.hair): a second input of the same mesh, appended to the scalp plates
	int32 HairSlot = (C.bHeadHair && !MHFace) ? Src->FindSlot(TEXT("hair")) : INDEX_NONE;
	BRGore::FPoseInput HairIn;
	if (HairSlot != INDEX_NONE)
	{
		HairIn.Src = Src;
		HairIn.Skin = In.Skin;
		for (int32 I = 0; I < Src->SlotNames.Num(); ++I)
		{
			HairIn.SlotMap.Add(I == HairSlot ? 0 : -1);
		}
	}
	USkeletalMeshComponent* OldHairComp = nullptr;
	if (MHFace && C.bHeadHair)
	{
		// W9 MHGORE: MetaHuman hair is grooms (hidden with the face); without a groom MHRIG keeps the OLD head's hair section
		// showing: then that hair goes with the scalp plates as before (posed from the body)
		USkeletalMeshComponent* Old = T->FindSection(J->Distal);
		BRGore::FSkinSourcePtr OldSrc = Old ? SkinSource(Old->GetSkeletalMeshAsset()) : nullptr;
		const int32 Oh = OldSrc.IsValid() ? OldSrc->FindSlot(TEXT("hair")) : INDEX_NONE;
		if (Oh != INDEX_NONE && Old->IsVisible() && Old->IsMaterialSectionShown(Oh, 0))
		{
			HairIn.Src = OldSrc;
			BRGoreImpl::PoseMatrices(*OldSrc, Body, HairIn.Skin);
			for (int32 I = 0; I < OldSrc->SlotNames.Num(); ++I)
			{
				HairIn.SlotMap.Add(I == Oh ? 0 : -1);
			}
			HairSlot = Oh;
			OldHairComp = Old;
		}
	}
	Jb->Inputs.Add(MoveTemp(In));
	if (HairSlot != INDEX_NONE)
	{
		Jb->Inputs.Add(MoveTemp(HairIn));
	}
	Jb->Opts.WeldCm = 0.02;
	// pieces materials: 0 skin (the head's live skin material: BLOOD's masks), 1 scalp band, 2 bone, 3 brain
	Jb->Mats.Add(SkinSlot != INDEX_NONE && Head ? Head->GetMaterial(SkinSlot) : nullptr);
	Jb->Mats.Add(GoreMaterial(1));
	Jb->Mats.Add(GoreMaterial(2));
	Jb->Mats.Add(GoreMaterial(3));
	Jb->Mats.Add(HairSlot != INDEX_NONE && (OldHairComp || Head) ? (OldHairComp ? OldHairComp : Head)->GetMaterial(HairSlot) : nullptr);   // 4 hair
	const FTransform Bx = Body->GetComponentTransform();
	Jb->Frame = FTransform(Bx.GetRotation(), Bx.GetLocation());
	BRGore::FHeadParams Hp = C.Head;
	Hp.Seed = static_cast<uint32>(Rng.RandHelper(1 << 30)) + 1u;
	const FVector In0 = W ? W->EntryWorld : Body->GetBoneLocation(TEXT("head")) - DirWorld * 10.0;
	const FVector Ex0 = W ? W->ExitWorld : Body->GetBoneLocation(TEXT("head")) + DirWorld * 10.0;
	Hp.Entry = FVector3d(Jb->Frame.InverseTransformPosition(In0));
	Hp.Exit = FVector3d(Jb->Frame.InverseTransformPosition(Ex0));
	{
		const int32 Hb = Body->GetBoneIndex(TEXT("head")), Nb = Body->GetBoneIndex(J->Bone);
		const TArray<FTransform>& CS = Body->GetComponentSpaceTransforms();
		if (CS.IsValidIndex(Hb) && CS.IsValidIndex(Nb))
		{
			Hp.Up = FVector3d((CS[Hb].GetLocation() - CS[Nb].GetLocation()).GetSafeNormal());
		}
	}
	Jb->HeadP = Hp;
	Jb->HeadP.MaxPieceTris = C.HeadMaxPieceTris;
	if (MHFace)
	{
		// W9 MHGORE: the face mesh may run below the neck seam (the engine archetype is a bust): only what is above the
		// neck sever plane (the joint, normal toward the head) becomes skull plates; the neck stays on the body
		Jb->bMH = true;
		Jb->Opts.Color = FVector4f(1.f, 1.f, 1.f, 1.f);   // MetaHuman skin may multiply by vertex colour: white, not BR's black
		const int32 Hb = Body->GetBoneIndex(TEXT("head")), Nb = Body->GetBoneIndex(J->Bone);
		const TArray<FTransform>& Cs = Body->GetComponentSpaceTransforms();
		if (Cs.IsValidIndex(Hb) && Cs.IsValidIndex(Nb))
		{
			Jb->bMHTrim = true;
			Jb->MHTrimP = FVector3d(Cs[Nb].GetLocation());
			Jb->MHTrimN = FVector3d((Cs[Hb].GetLocation() - Cs[Nb].GetLocation()).GetSafeNormal());
		}
	}
	Jb->DirWorld = DirWorld.GetSafeNormal();
	Jb->EnergyJ = EnergyJ;
	Jb->OriginWorld = (In0 + Ex0) * 0.5;
	Jb->Weapon = W ? W->Weapon : FName(TEXT("forced"));
	Jb->WoundId = W ? W->Id : 0;
	if (const FBodyInstance* Hb = Body->GetBodyInstance(TEXT("head")))
	{
		Jb->HeadVel = Hb->IsValidBodyInstance() ? Hb->GetUnrealWorldVelocity() : FVector::ZeroVector;
		Jb->HeadKg = Hb->IsValidBodyInstance() ? Hb->GetBodyMass() : 0.f;
	}
	bHeadPending = true;
	Jobs.Add(Jb);
	// the head leaves the body's simulation NOW (BODYPHYS terminates its bodies on OnSever): the bullet's momentum must not
	// yank the body by the neck while the pieces are built (they carry it instead); the head stays visible until then
	Body->bLocalSpaceKinematics = true;   // see DoSever
	T->OnSever.Broadcast(J->Bone, nullptr);
	if (const FBodyInstance* Left = Body->GetBodyInstance(TEXT("head")))
	{
		if (Left->IsValidBodyInstance())
		{
			Body->TermBodiesBelow(TEXT("head"));
		}
	}
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [Jb]()
	{
		const double Tw = FPlatformTime::Seconds();
		FDynamicMesh3 Skin, HairMesh;
		BRGore::BuildPosedMesh({ Jb->Inputs[0] }, Skin, Jb->Opts, &Jb->PoseStats);
		if (Jb->bMHTrim)
		{
			// W9 MHGORE: drop the face's triangles below the neck plane (bust / neck below the seam stay on the body)
			TArray<int32> Drop;
			for (const int32 Tid : Skin.TriangleIndicesItr())
			{
				const UE::Geometry::FIndex3i Tr = Skin.GetTriangle(Tid);
				const FVector3d Ctr = (Skin.GetVertex(Tr.A) + Skin.GetVertex(Tr.B) + Skin.GetVertex(Tr.C)) / 3.0;
				if ((Ctr - Jb->MHTrimP).Dot(Jb->MHTrimN) < 0.0)
				{
					Drop.Add(Tid);
				}
			}
			for (const int32 Tid : Drop)
			{
				Skin.RemoveTriangle(Tid, true, false);
			}
			Jb->MHTrimmedTris = Drop.Num();
			if (Drop.Num() > 0)
			{
				Skin.CompactInPlace();
			}
		}
		if (Jb->Inputs.Num() > 1)
		{
			BRGore::FPosedMeshOpts Ho = Jb->Opts;
			Ho.bWeld = false;
			BRGore::BuildPosedMesh({ Jb->Inputs[1] }, HairMesh, Ho, nullptr);
		}
		BRGore::BuildHeadPieces(Skin, Jb->HeadP, Jb->Pieces, &Jb->HeadStats, HairMesh.TriangleCount() > 0 ? &HairMesh : nullptr);
		Jb->WorkerMs = (FPlatformTime::Seconds() - Tw) * 1000.0;
		Jb->bDone = true;
	});
	UE_LOG(LogBRGore, Log, TEXT("BRGORE head %s: started (%s, %.0f J)%s, gt %.2f ms"), *T->GetName(), *Jb->Weapon.ToString(), EnergyJ,
	       MHFace ? *FString::Printf(TEXT(" from the MetaHuman face %s (skin slot %d, %d verts)"), *GetNameSafe(HeadMesh), SkinSlot, Src->Pos.Num()) : TEXT(""), (FPlatformTime::Seconds() - T0) * 1000.0);
	return true;
}

void UBRGoreComponent::FinishHead(FJob& Jb)
{
	ABRHumanTarget* T = Target.Get();
	USkeletalMeshComponent* Body = T ? T->GetBody() : nullptr;
	UWorld* World = GetWorld();
	UBRDestructionSubsystem* D = World ? World->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	const FJoint* J = Joints.FindByPredicate([](const FJoint& X) { return X.Kind == FName(TEXT("neck")); });
	if (!Body || !D || !J || (!Jb.bHeadShown && Jb.Pieces.Num() == 0))
	{
		UE_LOG(LogBRGore, Warning, TEXT("BRGORE head %s: no pieces built (posed %d tris) - head kept"), T ? *T->GetName() : TEXT("?"), Jb.PoseStats.Tris);
		Jb.NextPiece = Jb.Pieces.Num();
		bHeadPending = false;
		return;
	}
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	const double T0 = FPlatformTime::Seconds();
	const double Now = World->GetTimeSeconds();
	if (!Jb.bHeadShown)
	{
		// first batch: the head goes, the neck stump shows; velocities for every piece (energy share)
		Jb.bHeadShown = true;
		Jb.SpawnT0 = Now;
		if (USkeletalMeshComponent* Head = T->FindSection(J->Distal))
		{
			Head->SetVisibility(false);
		}
		if (Jb.bMH)
		{
			BRGoreMH::SetHidden(T, true);   // W9 MHGORE: the MetaHuman head (face + hair) goes when its pieces appear
		}
		GoneSections.Add(J->Distal);
		TakeStumpCap(*J, true);
		SeveredJoints.Add(J->Key);
		bHeadDone = true;
		bHeadPending = false;
		// mass budget: the pieces carry massShare of the head body's mass (the rest leaves as spray / pulp): the brain keeps
		// its anatomical mass, the plates (scalp + vault + face) share the remainder
		if (Jb.HeadKg > 0.f && Jb.HeadStats.PlateKg > 0.0)
		{
			const double PlateKg = FMath::Max(0.2, C.HeadMassShare * Jb.HeadKg - Jb.HeadStats.BrainKg);
			const double F = PlateKg / Jb.HeadStats.PlateKg;
			for (BRGore::FHeadPiece& Pc : Jb.Pieces)
			{
				if (!Pc.bBrain) Pc.MassKg *= F;
			}
			Jb.HeadStats.PlateKg = PlateKg;
		}
		double TotKg = 0.0;
		for (const BRGore::FHeadPiece& Pc : Jb.Pieces)
		{
			TotKg += Pc.MassKg;
		}
		TotKg = FMath::Max(TotKg, 0.1);
		// a few % of the deposited energy becomes fragment kinetic energy (MATS' pulp tiers use the same idea)
		const double Ek = C.HeadKineticFrac * Jb.EnergyJ;
		const double Vrms = FMath::Sqrt(2.0 * Ek / TotKg);   // m/s
		const FVector O = Jb.Frame.InverseTransformPosition(Jb.OriginWorld);
		const FVector Fwd = Jb.Frame.InverseTransformVector(Jb.DirWorld);
		Jb.KineticJ = 0.0;
		for (const BRGore::FHeadPiece& Pc : Jb.Pieces)
		{
			const FVector R = (FVector(Pc.Centre) - O).GetSafeNormal(1e-4, -Fwd);
			const FVector Dir = Jb.Frame.TransformVector((R + Fwd * C.HeadFwdBias).GetSafeNormal());
			double V = Vrms * Rng.FRandRange(0.6f, 1.4f) * (Pc.bBrain ? C.BrainSpeedK : 1.0);
			V = FMath::Clamp(V, double(C.HeadMinSpeedMs), double(C.HeadMaxSpeedMs));
			Jb.KineticJ += 0.5 * Pc.MassKg * V * V;
			Jb.PieceVel.Add(Jb.HeadVel + Dir * (V * 100.0));
			Jb.PieceSpin.Add(FMath::VRand() * Rng.FRandRange(0.3f, 1.f) * C.HeadSpinRadS);
		}
	}
	// spawn this frame's batch (bNow: no queue; later pieces advance ballistically by their delay)
	const double Dt = Now - Jb.SpawnT0;
	int32 N = 0;
	while (Jb.NextPiece < Jb.Pieces.Num() && N < C.HeadPiecesPerFrame)
	{
		const int32 I = Jb.NextPiece++;
		BRGore::FHeadPiece& Pc = Jb.Pieces[I];
		FBRFragmentDesc Desc;
		Desc.MatId = Pc.bBrain ? C.BrainMat : C.BoneMat;
		Desc.Arch = BRData::ResolveMaterial(Desc.MatId, Pc.bBrain ? EBRDestMat::Soft : EBRDestMat::Ceramic).Archetype;
		for (const TWeakObjectPtr<UMaterialInterface>& M : Jb.Mats) { Desc.Materials.Add(M.Get()); }
		Desc.InteriorSlot = Pc.bBrain ? 3 : 2;
		Desc.MassKg = static_cast<float>(FMath::Max(0.005, Pc.MassKg));
		Desc.bShell = false;
		Desc.Depth = 1;
		Desc.bFx = false;
		FTransform Xf = Jb.Frame;
		const FVector V = Jb.PieceVel[I];
		Xf.AddToTranslation(V * Dt + FVector(0, 0, -490.0) * Dt * Dt);
		if (UDynamicMeshComponent* Pcomp = D->SpawnFragment(MoveTemp(Pc.Mesh), Xf, V + FVector(0, 0, -980.0) * Dt, Jb.PieceSpin[I], Desc, true))
		{
			// the pieces' convex hulls overlap the neck / chest bodies they were cut from: no contact with physics bodies for a
			// moment (the depenetration would launch the body), restored in TickComponent
			Pcomp->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
			IgnoringPieces.Add(TPair<TWeakObjectPtr<UPrimitiveComponent>, double>(Pcomp, Now + C.IgnoreBodyS));
		}
		++N;
	}
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	UE_LOG(LogBRGore, Log, TEXT("BRGORE head %s batch: %d pieces (%d / %d), gt %.2f ms"), *T->GetName(), N, Jb.NextPiece, Jb.Pieces.Num(), Ms);
	if (Jb.NextPiece >= Jb.Pieces.Num())
	{
		UE_LOG(LogBRGore, Log, TEXT("BRGORE head %s DESTROYED (%s #%d, %.0f J): %d plates %.2f kg + %d brain pieces %.2f kg, %d tris (hair %d), posed %d tris; fragment KE %.0f J (%.1f %% of deposit), worker %.1f ms, last batch gt %.2f ms, total %.1f ms%s"),
		       *T->GetName(), *Jb.Weapon.ToString(), Jb.WoundId, Jb.EnergyJ, Jb.HeadStats.Plates, Jb.HeadStats.PlateKg, Jb.HeadStats.Brain, Jb.HeadStats.BrainKg, Jb.HeadStats.Tris,
		       Jb.HeadStats.HairTris, Jb.PoseStats.Tris, Jb.KineticJ, Jb.EnergyJ > 0.f ? 100.0 * Jb.KineticJ / Jb.EnergyJ : 0.0, Jb.WorkerMs, Ms, (FPlatformTime::Seconds() - Jb.StartT) * 1000.0,
		       Jb.bMH ? *FString::Printf(TEXT(" [MetaHuman face, %d bust tris trimmed below the neck plane]"), Jb.MHTrimmedTris) : TEXT(""));
	}
	BRGoreImpl::CostLog().Add(static_cast<float>(Ms));
}

// ─── tick ────────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRGoreComponent::PrewarmStep()
{
	// W9 MHGORE: the MetaHuman face (once it is active): its LOD0 skin source (cranial destruction, SLICE) and the clip /
	// hide materials of a cut, so the first event does not load them on the game thread
	if (!bMHPrewarmed)
	{
		if (USkeletalMeshComponent* F = BRGoreMH::FaceMesh(GetOwner()))
		{
			bMHPrewarmed = true;
			const double Tp = FPlatformTime::Seconds();
			SkinSource(F->GetSkeletalMeshAsset());
			BRGoreMH::SkinSourceLOD(F->GetSkeletalMeshAsset(), BRGoreMH::PickLOD(F->GetSkeletalMeshAsset(), static_cast<int32>(BRData::Num(BRGoreMH::Tuning(), TEXT("gore.headPiecesMinVerts"), 15000))));
			if (const USkinnedAsset* M = F->GetSkinnedAsset())
			{
				for (const FSkeletalMaterial& Sm : M->GetMaterials())
				{
					if (BRGoreMH::IsSkinSlotName(Sm.MaterialSlotName))
					{
						if (UMaterialInterface* Cm = BRGoreMH::ClipMaterial(F, Sm.MaterialSlotName))
						{
							MHKeep.AddUnique(Cm);
						}
					}
				}
			}
			if (UMaterialInterface* Hide = LoadObject<UMaterialInterface>(nullptr, TEXT("/MetaHumanCharacter/Materials/M_Hide.M_Hide")))
			{
				MHKeep.AddUnique(Hide);
			}
			UE_LOG(LogBRGore, Log, TEXT("BRGORE %s: MetaHuman face %s prewarmed (skin source + %d clip / hide materials), %.2f ms"), *GetOwner()->GetName(),
			       *GetNameSafe(F->GetSkinnedAsset()), MHKeep.Num(), (FPlatformTime::Seconds() - Tp) * 1000.0);
			return;
		}
	}
	// one skin source / part physics asset per tick (the first sever or head shot of a variant must not pay for it)
	ABRHumanTarget* T = Target.Get();
	if (!T || PrewarmIdx < 0)
	{
		return;
	}
	const int32 NJ = Joints.Num();
	if (PrewarmIdx == 0)
	{
		if (const FJoint* J = Joints.FindByPredicate([](const FJoint& X) { return X.Kind == FName(TEXT("neck")); }))
		{
			if (USkeletalMeshComponent* Head = T->FindSection(J->Distal))
			{
				SkinSource(Head->GetSkeletalMeshAsset());
			}
		}
		++PrewarmIdx;
		return;
	}
	const int32 K = PrewarmIdx - 1;
	if (K < NJ)
	{
		const FJoint& J = Joints[K];
		if (J.Kind != FName(TEXT("neck")))
		{
			PartPhysicsAsset(J);
		}
		++PrewarmIdx;
		return;
	}
	if (K >= 2 * NJ && K < 3 * NJ)
	{
		// stump caps, hidden (no render proxy) Leader Pose followers of the body: a sever only shows one
		const FJoint& J = Joints[K - 2 * NJ];
		USkeletalMeshComponent* Body = T->GetBody();
		USkeletalMesh* CapMesh = FindObject<USkeletalMesh>(nullptr, *J.StumpCapPath);
		if (!CapMesh)
		{
			return;   // still loading: retry next tick
		}
		if (Body && !CapPool.Contains(J.Key) && !SeveredJoints.Contains(J.Key))
		{
			if (USkeletalMeshComponent* Cap = MakeFollower(T, Body, Body, CapMesh, FName(*FString::Printf(TEXT("gorecap_%s"), *J.Key.ToString())), nullptr, false, true))
			{
				CapPool.Add(J.Key, Cap);
			}
		}
		++PrewarmIdx;
		return;
	}
	if (K < 2 * NJ)
	{
		const FJoint& J = Joints[K - NJ];
		if (J.Kind != FName(TEXT("neck")))
		{
			if (USkeletalMesh* M = FindObject<USkeletalMesh>(nullptr, *J.SevPath))
			{
				LoadedMeshes.AddUnique(M);
				SkinSource(M);
			}
			else
			{
				return;   // still loading: retry next tick
			}
		}
		++PrewarmIdx;
		return;
	}
	GoreMaterial(0);   // the gore MIDs (their masters were async-loaded by Setup)
	// first-use costs of a severed part (actor class, skeletal render proxy, physics bodies, single-node anim instance:
	// measured 3-12 ms on the first sever of a session) are paid once here, hidden, instead of inside a hit
	static TWeakObjectPtr<UWorld> GWarmedWorld;
	if (GWarmedWorld.Get() != GetWorld())
	{
		const FJoint* J = Joints.FindByPredicate([](const FJoint& X) { return X.Kind == FName(TEXT("wrist")); });
		USkeletalMesh* Sev = J ? FindObject<USkeletalMesh>(nullptr, *J->SevPath) : nullptr;
		UPhysicsAsset* Pa = J ? PartPhysicsAsset(*J) : nullptr;
		USkeletalMeshComponent* Body = T->GetBody();
		if (Sev && Pa && Body)
		{
			GWarmedWorld = GetWorld();
			const double T0 = FPlatformTime::Seconds();
			FActorSpawnParameters Sp;
			Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Sp.bDeferConstruction = true;
			Sp.ObjectFlags |= RF_Transient;
			const FTransform Xf(FVector(0, 0, -100000.0));
			if (ABRGorePart* A = GetWorld()->SpawnActor<ABRGorePart>(ABRGorePart::StaticClass(), Xf, Sp))
			{
				A->Limb->SetSkeletalMeshAsset(Sev);
				A->Limb->SetPhysicsAsset(Pa);
				A->Limb->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
				A->FinishSpawning(Xf);
				if (UAnimSingleNodeInstance* Bs = Body->GetSingleNodeInstance())
				{
					if (UAnimationAsset* Anim = Bs->GetAnimationAsset())
					{
						A->Limb->PlayAnimation(Anim, false);
					}
				}
				A->SetLifeSpan(0.5f);
			}
			UE_LOG(LogBRGore, Log, TEXT("BRGORE prewarm: hidden severed-part spawn %.2f ms (first-use costs out of the hit path)"), (FPlatformTime::Seconds() - T0) * 1000.0);
		}
	}
	PrewarmIdx = -1;
}

void UBRGoreComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UWorld* World = GetWorld();
	if (!World || !Target.IsValid())
	{
		return;
	}
	const double Now = World->GetTimeSeconds();
	// finished worker jobs
	for (int32 I = 0; I < Jobs.Num(); )
	{
		FJob& J = *Jobs[I];
		if (!J.bDone)
		{
			++I;
			continue;
		}
		if (J.Kind == 0)
		{
			FinishPartMesh(J);
			Jobs.RemoveAt(I);
			continue;
		}
		FinishHead(J);
		if (J.NextPiece >= J.Pieces.Num())
		{
			Jobs.RemoveAt(I);
			continue;
		}
		++I;
	}
	TickParts(Now, DeltaTime);
	for (int32 I = IgnoringPieces.Num() - 1; I >= 0; --I)
	{
		if (Now < IgnoringPieces[I].Value)
		{
			continue;
		}
		if (UPrimitiveComponent* Pc = IgnoringPieces[I].Key.Get())
		{
			Pc->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
		}
		IgnoringPieces.RemoveAtSwap(I);
	}
	if (BRGoreImpl::GBudgetFrame != GFrameCounter)
	{
		BRGoreImpl::GBudgetFrame = GFrameCounter;
		EnforceBudgets(World, Now);
	}
	if (PrewarmIdx >= 0)
	{
		PrewarmStep();
	}
	else if (!bMHPrewarmed && Now >= MHPrewarmNextT)
	{
		MHPrewarmNextT = Now + 0.5;   // W9 MHGORE: a MetaHuman face may activate after the old prewarm finished
		PrewarmStep();
	}
}

void UBRGoreComponent::TickParts(double Now, float Dt)
{
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	UBRDestructionSubsystem* D = GetWorld()->GetSubsystem<UBRDestructionSubsystem>();
	for (int32 I = Parts.Num() - 1; I >= 0; --I)
	{
		FPart& P = Parts[I];
		ABRGorePart* A = P.Actor.Get();
		if (!A || A->IsActorBeingDestroyed() || !IsValid(A->Limb) || A->Limb->IsBeingDestroyed())
		{
			if (A && P.bReplaced)
			{
				A->Destroy();
			}
			Parts.RemoveAt(I);
			continue;
		}
		if (P.bReplaced)
		{
			A->Destroy();
			Parts.RemoveAt(I);
			continue;
		}
		USkeletalMeshComponent* L = A->Limb;
		if (P.State == 0)
		{
			if (GFrameCounter > P.SpawnFrame)
			{
				RevealPart(P);
			}
			continue;
		}
		if (P.bWantMesh && P.RegJob == 0)
		{
			RequestPartMesh(P);
		}
		const double Age = Now - P.SpawnT;
		if (P.State == 1)
		{
			if (!P.bCollideBodies && Age >= C.IgnoreBodyS)
			{
				L->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
				P.bCollideBodies = true;
			}
			float MaxV = 0.f, MaxW = 0.f;
			for (const FBodyInstance* BI : L->Bodies)
			{
				if (BI && BI->IsValidBodyInstance())
				{
					MaxV = FMath::Max(MaxV, static_cast<float>(BI->GetUnrealWorldVelocity().Size()));
					MaxW = FMath::Max(MaxW, static_cast<float>(BI->GetUnrealWorldAngularVelocityInRadians().Size()));
				}
			}
			const bool bSlow = !L->IsAnyRigidBodyAwake() || (MaxV < C.SettleCmS && MaxW < C.SettleAngRadS);
			P.SettleClock = bSlow ? P.SettleClock + Dt : 0.0;
			const bool bFloatFix = CVarBRGoreFloatFix.GetValueOnGameThread() != 0;
			if (P.SettleClock >= C.SettleS && (!bFloatFix || BRGoreFloat_PartSupported(GetWorld(), A, L)))
			{
				SettlePart(P, TEXT("settled"));
			}
			else if (Age >= C.MaxFlightS)
			{
				// W11 FLOAT: frozen only on support; else it goes on as a simulating destruction piece (or keeps flying
				// until its posed mesh is there; 3x the max flight time is the hard stop)
				if (!bFloatFix || BRGoreFloat_PartSupported(GetWorld(), A, L) || Age >= C.MaxFlightS * 3.0)
				{
					SettlePart(P, TEXT("max flight time"));
				}
				else if (P.Mesh.IsValid() && P.RegJob == 0)
				{
					HandOffPart(P, TEXT("max flight time, nothing under it"));
					continue;
				}
				else if (P.RegJob == 0 && Now - P.LastRegT >= C.RefreshS)
				{
					RequestPartMesh(P);
				}
			}
			else if (P.Bodies > 1 && P.RegJob == 0 && Now - P.LastRegT >= C.RefreshS)
			{
				RequestPartMesh(P);   // jointed part: keep the latent fragment's pose current while it flops
			}
			continue;
		}
		// W11 FLOAT: a frozen part whose support went (a ragdoll moved, a piece broke, the ground was dug) falls again: as a
		// simulating destruction piece (each part every 0.5 s, staggered by its spawn time)
		if (CVarBRGoreFloatFix.GetValueOnGameThread() != 0 && P.RegJob == 0 && P.Mesh.IsValid() &&
		    FMath::FloorToInt64((Now - P.SpawnT) * 2.0) != FMath::FloorToInt64((Now - Dt - P.SpawnT) * 2.0) && !BRGoreFloat_PartSupported(GetWorld(), A, L))
		{
			HandOffPart(P, TEXT("support lost"));
			continue;
		}
		// static: re-register if the destruction subsystem dropped it (its reset)
		if (P.bRegistered && P.RegJob == 0 && D && !D->IsFragment(L) && Now - P.LastRegT > 1.0)
		{
			P.LastRegT = Now;
			RequestPartMesh(P);
		}
	}
}

void UBRGoreComponent::EnforceBudgets(UWorld* World, double Now)
{
	const BRGoreCfgNS::FCfg& C = BRGoreCfgNS::Get();
	const UBRPerfGovernor* Gov = UBRPerfGovernor::Get(World);
	const float Scale = Gov ? FMath::Clamp(Gov->GetBudgetScale(), 0.25f, 1.f) : 1.f;
	const int32 MaxSim = FMath::Max(C.MinSimulating, FMath::RoundToInt32(C.MaxSimulating * Scale));
	const int32 MaxAll = FMath::Max(C.MinParts, FMath::RoundToInt32(C.MaxParts * Scale));
	struct FRef { UBRGoreComponent* G; int32 I; double T; int32 State; };
	TArray<FRef> All;
	TArray<UBRGoreComponent*> Gs;
	GetAll(World, Gs);
	for (UBRGoreComponent* G : Gs)
	{
		for (int32 I = 0; I < G->Parts.Num(); ++I)
		{
			const FPart& P = G->Parts[I];
			if (P.Actor.IsValid() && !P.bReplaced)
			{
				All.Add({ G, I, P.SpawnT, P.State });
			}
		}
	}
	All.Sort([](const FRef& A, const FRef& B) { return A.T < B.T; });
	int32 Sim = 0;
	for (const FRef& R : All)
	{
		Sim += R.State < 2 ? 1 : 0;
	}
	for (const FRef& R : All)
	{
		if (Sim <= MaxSim)
		{
			break;
		}
		if (R.State < 2)
		{
			FPart& Pr = R.G->Parts[R.I];
			ABRGorePart* Pa = Pr.Actor.Get();
			if (CVarBRGoreFloatFix.GetValueOnGameThread() != 0 && Pa && !BRGoreFloat_PartSupported(World, Pa, Pa->Limb))
			{
				// W11 FLOAT: never frozen in the air: an unsupported part leaves the simulating-part budget as a destruction
				// piece (CORE's own budget / dust take it), or stays in flight until its mesh is ready
				if (Pr.Mesh.IsValid() && Pr.RegJob == 0)
				{
					R.G->HandOffPart(Pr, TEXT("simulating-part budget, in the air"));
					--Sim;
				}
				continue;
			}
			R.G->SettlePart(Pr, TEXT("simulating-part budget"));
			--Sim;
		}
	}
	int32 Live = All.Num();
	for (const FRef& R : All)
	{
		if (Live <= MaxAll)
		{
			break;
		}
		if (!R.G->Parts[R.I].Mesh.IsValid())
		{
			continue;   // not registered yet (just cut): never removed without becoming a destruction piece
		}
		R.G->HandOffPart(R.G->Parts[R.I], TEXT("severed-part budget"));
		--Live;
	}
}

// ─── queries ─────────────────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRGoreComponent::NumPartsAlive() const
{
	int32 N = 0;
	for (const FPart& P : Parts)
	{
		N += P.Actor.IsValid() && !P.bReplaced ? 1 : 0;
	}
	return N;
}

void UBRGoreComponent::GetPartCentres(TArray<FVector>& Out, TArray<FName>* OutJoints) const
{
	Out.Reset();
	if (OutJoints) OutJoints->Reset();
	for (const FPart& P : Parts)
	{
		const ABRGorePart* A = P.Actor.Get();
		if (A && !P.bReplaced && A->Limb)
		{
			Out.Add(A->Limb->Bounds.Origin);
			if (OutJoints) OutJoints->Add(P.Joint);
		}
	}
}

FString UBRGoreComponent::Describe() const
{
	const ABRHumanTarget* T = Target.Get();
	FString S = FString::Printf(TEXT("%s: %d sever points, severed [%s], head %s, parts %d, jobs %d, prewarm %s"), T ? *T->GetName() : TEXT("?"), Joints.Num(),
	                            *FString::JoinBy(SeveredJoints, TEXT(","), [](const FName& N) { return N.ToString(); }), bHeadDone ? TEXT("destroyed") : (bHeadPending ? TEXT("pending") : TEXT("intact")),
	                            NumPartsAlive(), Jobs.Num(), PrewarmIdx < 0 ? TEXT("done") : *FString::FromInt(PrewarmIdx));
	for (const FPart& P : Parts)
	{
		const ABRGorePart* A = P.Actor.Get();
		if (!A)
		{
			continue;
		}
		S += FString::Printf(TEXT("\n  part %s %s state %s %.2f kg registered %d at %s"), *A->GetName(), *P.Joint.ToString(), P.State == 0 ? TEXT("hidden") : (P.State == 1 ? TEXT("flying") : TEXT("static")),
		                     P.MassKg, P.bRegistered ? 1 : 0, A->Limb ? *A->Limb->Bounds.Origin.ToCompactString() : TEXT("-"));
	}
	return S;
}
