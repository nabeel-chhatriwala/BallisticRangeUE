#include "Boom/BRBoomSubsystem.h"

#include "BallisticsSubsystem.h"
#include "Boom/BRBoomBehaviours.h"
#include "Boom/BRBoomFx.h"
#include "Boom/BRBoomMesh.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRBehaviour.h"
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRDestructionSubsystem_Pipe.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/HUD.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Perf/BRPerfGovernor.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "UnrealClient.h"
#include "Water/BRWaterSubsystem.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRShotSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBoom, Log, All);

using namespace BRBoomMesh;

namespace
{
constexpr float GBoomSos = 343.0f;

float BoomSmooth(float A, float B, float X)
{
	const float T = FMath::Clamp((X - A) / (B - A), 0.0f, 1.0f);
	return T * T * (3.0f - 2.0f * T);
}

void SetupDebrisBody(UPrimitiveComponent* C, UPhysicalMaterial* Pm)
{
	C->SetCollisionObjectType(ECC_PhysicsBody);
	C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	C->SetCollisionResponseToAllChannels(ECR_Block);
	// WAVE 3: debris is hittable (bullets trace ECC_Visibility) and breaks again (RegisterFragment); the camera and the
	// player still go through it
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	C->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	C->SetGenerateOverlapEvents(false);
	C->SetCanEverAffectNavigation(false);
	C->SetNotifyRigidBodyCollision(false);
	if (Pm)
	{
		C->SetPhysMaterialOverride(Pm);
	}
}

const FName GMelonRind(TEXT("melon_rind"));
const FName GMelonFlesh(TEXT("melon_flesh"));
const FName GJarPlastic(TEXT("binary_target"));
const FName GPine(TEXT("boom_pine"));

const FBRMaterialDef& MatDef(FName Id, EBRDestMat Arch)
{
	return BRData::ResolveMaterial(Id, Arch);
}

// Config/BRData/boom.json, re-read when its timestamp changes (checked at most once a second)
struct FCfgCache
{
	TSharedPtr<FJsonObject> Obj;
	FDateTime Stamp;
	double Checked = -10.0;
};
TSharedPtr<FJsonObject> CfgRoot()
{
	static FCfgCache C;
	const double Now = FPlatformTime::Seconds();
	if (!C.Obj || Now - C.Checked > 1.0)
	{
		C.Checked = Now;
		const FString Path = BRData::Root() / TEXT("boom.json");
		const FDateTime T = IFileManager::Get().GetTimeStamp(*Path);
		if (!C.Obj || T != C.Stamp)
		{
			C.Stamp = T;
			C.Obj = BRData::LoadJsonFile(Path);
			if (!C.Obj)
			{
				C.Obj = MakeShared<FJsonObject>();
			}
		}
	}
	return C.Obj;
}
}

// ─── knobs ───────────────────────────────────────────────────────────────────────────────────────────────────────────
double UBRBoomSubsystem::Cfg(const FString& Path, double Default)
{
	return BRData::Num(CfgRoot(), Path, Default);
}

FLinearColor UBRBoomSubsystem::CfgColor(const FString& Path, const FLinearColor& Default)
{
	return BRData::Color(CfgRoot(), Path, Default);
}

double UBRBoomSubsystem::Knob(const TSharedPtr<FJsonObject>& Params, const FString& Section, const FString& Key, double Default)
{
	if (Params && BRData::Get(Params, Key).IsValid())
	{
		return BRData::Num(Params, Key, Default);
	}
	return Cfg(Section + TEXT(".") + Key, Default);
}

FLinearColor UBRBoomSubsystem::KnobColor(const TSharedPtr<FJsonObject>& Params, const FString& Section, const FString& Key, const FLinearColor& Default)
{
	if (Params && BRData::Get(Params, Key).IsValid())
	{
		return BRData::Color(Params, Key, Default);
	}
	return CfgColor(Section + TEXT(".") + Key, Default);
}

namespace
{
BRBoomMesh::FShellOpts ShellOptsOf(const TSharedPtr<FJsonObject>& Pm)
{
	const FString Sec = TEXT("fruit");
	BRBoomMesh::FShellOpts So;
	So.MaxAttach = static_cast<float>(UBRBoomSubsystem::Knob(Pm, Sec, TEXT("shellMaxAttach"), 0.6));
	So.TearCm = static_cast<float>(UBRBoomSubsystem::Knob(Pm, Sec, TEXT("shellTearCm"), 1.2));
	So.RaggedK = static_cast<float>(UBRBoomSubsystem::Knob(Pm, Sec, TEXT("shellRaggedK"), 0.12));
	So.CornerCut = static_cast<float>(UBRBoomSubsystem::Knob(Pm, Sec, TEXT("shellCornerCut"), 0.4));
	return So;
}
}

// ─── lifecycle ───────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRBoomSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UBRBoomSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Fx = NewObject<UBRBoomFx>(this);
	Fx->Init(GetWorld());
	FString Suite;
	bTest = FParse::Value(FCommandLine::Get(), TEXT("BRBoomTest="), Suite) || FParse::Param(FCommandLine::Get(), TEXT("BRBoomTest"));
	TestSuite = Suite.IsEmpty() ? TEXT("full") : Suite;
	if (!FParse::Value(FCommandLine::Get(), TEXT("BRBoomOut="), TestOut))
	{
		TestOut = TEXT("C:/Users/confido_employee/ue_shots/boom/boom_");
	}
}

void UBRBoomSubsystem::Deinitialize()
{
	if (UBRDestructionSubsystem* Ds = FragSource.Get())
	{
		Ds->OnFragmentReplaced.Remove(FragHandle);
	}
	FragHandle.Reset();
	for (FPiece& P : Pieces)
	{
		if (UPrimitiveComponent* B = P.Body.Get(); IsValid(B)) B->DestroyComponent();
		if (UPrimitiveComponent* V = P.Vis.Get(); IsValid(V)) V->DestroyComponent();
	}
	Pieces.Reset();
	SpawnQueue.Reset();
	TearJobs.Reset();
	Followers.Reset();
	Stubs.Reset();
	Pending.Reset();
	Super::Deinitialize();
}

UMaterialInterface* UBRBoomSubsystem::Mat(const TCHAR* Path)
{
	return LoadObject<UMaterialInterface>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
}

void UBRBoomSubsystem::EnsureAssets()
{
	if (bAssets)
	{
		return;
	}
	bAssets = true;
	UMaterialInterface* Fallback = Mat(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	// WAVE 3: the look-tunable melon material (dynamic instance, boom.json look.melon); the old one is the fallback
	if (UMaterialInterface* W3 = Mat(TEXT("/Game/BRBoom/Materials/M_BRBoom_MelonW3.M_BRBoom_MelonW3")))
	{
		MelonMid = UMaterialInstanceDynamic::Create(W3, this);
		MelonMat = MelonMid;
		ApplyMelonLook();
	}
	if (!MelonMat) MelonMat = Mat(TEXT("/Game/BRBoom/Materials/M_BRBoom_Melon.M_BRBoom_Melon"));
	JarMat = Mat(TEXT("/Game/BRBoom/Materials/MI_BRBoom_JarBody.MI_BRBoom_JarBody"));
	BucketMat = Mat(TEXT("/Game/BRBoom/Materials/MI_BRBoom_Bucket.MI_BRBoom_Bucket"));
	WoodMat = Mat(TEXT("/Game/BRBoom/Materials/M_BRBoom_Wood.M_BRBoom_Wood"));
	if (!WoodMat) WoodMat = Mat(TEXT("/Game/Range/Content/MI/MI_BR_TargetFrame_Wood.MI_BR_TargetFrame_Wood"));
	if (!MelonMat) { UE_LOG(LogBRBoom, Warning, TEXT("M_BRBoom_Melon missing (run ue_scripts/boom/import_boom.py)")); MelonMat = Fallback; }
	if (!JarMat) JarMat = Fallback;
	if (!BucketMat) BucketMat = JarMat;
	if (!WoodMat) WoodMat = Fallback;
	auto Pm = [this](float F, float R)
	{
		UPhysicalMaterial* P = NewObject<UPhysicalMaterial>(this);
		P->Friction = F;
		P->StaticFriction = F;
		P->Restitution = R;
		P->bOverrideFrictionCombineMode = true;
		P->FrictionCombineMode = EFrictionCombineMode::Max;
		P->bOverrideRestitutionCombineMode = true;
		P->RestitutionCombineMode = EFrictionCombineMode::Min;
		return P;
	};
	PmMelon = Pm(0.9f, 0.04f);
	PmPlastic = Pm(0.45f, 0.3f);
	PmWood = Pm(0.6f, 0.2f);
	// lib meshes: a shared static mesh for the visual + the same geometry as a dynamic mesh for RegisterFragment
	auto Keep = [](UE::Geometry::FDynamicMesh3&& G, TArray<FGeoRef>& Lib, TArray<float>& Vol)
	{
		Vol.Add(static_cast<float>(MeshVolumeCm3(G)));
		Lib.Add(FGeoRef(MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(G))));
	};
	for (int32 I = 0; I < 10; ++I)
	{
		UE::Geometry::FDynamicMesh3 G;
		if (UStaticMesh* M = BuildFleshChunk(this, MelonMat, 300 + I * 7, &G))
		{
			ChunkLib.Add(M);
			Keep(MoveTemp(G), ChunkGeoLib, ChunkVol);
		}
	}
	for (int32 I = 0; I < 8; ++I)
	{
		FVector H;
		UE::Geometry::FDynamicMesh3 G;
		if (UStaticMesh* M = BuildShard(this, I < 6 ? JarMat : BucketMat, 3.0f + I * 0.8f, 5.0f + I * 1.5f, 0.22f, 500 + I, H, &G))
		{
			ShardLib.Add(M);
			Keep(MoveTemp(G), ShardGeoLib, ShardVol);
		}
	}
	for (int32 I = 0; I < 6; ++I)
	{
		const FVector H(1.0f + 1.5f * (I % 3), 3.0f + 1.0f * (I % 2), 6.0f + 5.0f * I);
		UE::Geometry::FDynamicMesh3 G;
		if (UStaticMesh* M = BuildBoard(this, WoodMat, H, 700 + I, false, false, &G))
		{
			WoodLib.Add(M);
			Keep(MoveTemp(G), WoodGeoLib, WoodVol);
		}
	}
	{
		int32 Open = 0;
		for (const TArray<FGeoRef>* Lib : {&ChunkGeoLib, &ShardGeoLib, &WoodGeoLib})
		{
			for (const FGeoRef& G : *Lib) Open += (G.IsValid() && !G->IsClosed()) ? 1 : 0;
		}
		UE_LOG(LogBRBoom, Display, TEXT("BRBOOM debris libs: %d chunks, %d shards, %d boards as fragment meshes (%d not closed)"), ChunkGeoLib.Num(), ShardGeoLib.Num(), WoodGeoLib.Num(), Open);
	}
	// pieces the destruction subsystem promotes (first damaging hit / blast) or turns to dust
	if (!FragHandle.IsValid())
	{
		if (UBRDestructionSubsystem* Ds = GetWorld()->GetSubsystem<UBRDestructionSubsystem>())
		{
			FragHandle = Ds->OnFragmentReplaced.AddUObject(this, &UBRBoomSubsystem::OnFragmentReplaced);
			FragSource = Ds;
		}
	}
	if (!DebrisHost)
	{
		FActorSpawnParameters P;
		P.ObjectFlags = RF_Transient;
		DebrisHost = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
		if (DebrisHost)
		{
			USceneComponent* Root = NewObject<USceneComponent>(DebrisHost, TEXT("DebrisRoot"));
			Root->SetMobility(EComponentMobility::Movable);
			DebrisHost->SetRootComponent(Root);
			Root->RegisterComponent();
			DebrisHost->Tags.Add(TEXT("BRBoomDebris"));
			DebrisHost->Tags.Add(TEXT("BRNoDestruct"));
		}
	}
}

void UBRBoomSubsystem::ApplyMelonLook()
{
	if (!MelonMid)
	{
		return;
	}
	// defaults = the material's own defaults (ue_scripts/boom/melon_w3.py PARAMS_V); colours linear
	struct FV { const TCHAR* Name; FLinearColor Def; };
	const FV Vs[] = {
		{TEXT("SkinTint"), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f)},
		{TEXT("FleshTint"), FLinearColor(1.0f, 1.0f, 1.0f, 1.0f)},
		{TEXT("PithCol"), FLinearColor(0.66f, 0.70f, 0.48f, 1.0f)},
		{TEXT("Pith"), FLinearColor(0.875f, 0.905f, 0.25f, 0.0f)},   // z = pale transition strength
		{TEXT("Rgh"), FLinearColor(0.5f, 0.6f, 0.38f, 0.0f)},
		{TEXT("SssAmt"), FLinearColor(0.05f, 0.22f, 0.0f, 0.0f)},
		{TEXT("SssSkin"), FLinearColor(0.04f, 0.09f, 0.02f, 1.0f)},
		{TEXT("SssFlesh"), FLinearColor(0.55f, 0.035f, 0.035f, 1.0f)},
	};
	FLinearColor Vals[UE_ARRAY_COUNT(Vs)];
	uint32 H = 0;
	for (int32 I = 0; I < UE_ARRAY_COUNT(Vs); ++I)
	{
		Vals[I] = CfgColor(FString(TEXT("look.melon.")) + Vs[I].Name, Vs[I].Def);
		H = HashCombine(H, GetTypeHash(Vals[I]));
	}
	const float Spec = static_cast<float>(Cfg(TEXT("look.melon.Spec"), 0.3));
	H = HashCombine(H, GetTypeHash(Spec));
	if (H == MelonLookHash)
	{
		return;
	}
	MelonLookHash = H;
	for (int32 I = 0; I < UE_ARRAY_COUNT(Vs); ++I)
	{
		MelonMid->SetVectorParameterValue(FName(Vs[I].Name), Vals[I]);
	}
	MelonMid->SetScalarParameterValue(TEXT("Spec"), Spec);
}

void UBRBoomSubsystem::Schedule(float DelayS, TFunction<void()> Fn)
{
	if (UWorld* W = GetWorld())
	{
		Pending.Add(TPair<double, TFunction<void()>>(W->GetTimeSeconds() + FMath::Max(0.0f, DelayS), MoveTemp(Fn)));
	}
}

void UBRBoomSubsystem::Reset()
{
	for (FPiece& P : Pieces)
	{
		if (UPrimitiveComponent* B = P.Body.Get(); IsValid(B)) B->DestroyComponent();
		if (UPrimitiveComponent* V = P.Vis.Get(); IsValid(V)) V->DestroyComponent();
	}
	Pieces.Reset();
	SpawnQueue.Reset();
	TearJobs.Reset();    // running tears finish on their own (shared data); their fruit is respawned / gone
	Followers.Reset();   // promoted pieces belong to the destruction subsystem (its ResetAll removes them)
	for (const TWeakObjectPtr<AActor>& S : Stubs)
	{
		if (AActor* A = S.Get()) A->Destroy();
	}
	Stubs.Reset();
	Pending.Reset();
	if (Fx)
	{
		Fx->Clear();
	}
}

FBRHitResponse UBRBoomSubsystem::TryBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	// never claims a hit: targets are handled by their behaviours (UBRSpawnSubsystem::DispatchBulletHit) and BOOM's debris
	// pieces are registered fragments, broken by UBRDestructionSubsystem::ApplyBulletHit (which also draws their FX)
	return FBRHitResponse();
}

int32 UBRBoomSubsystem::PieceCap() const
{
	const UBRPerfGovernor* G = UBRPerfGovernor::Get(this);
	const float Sc = G ? FMath::Clamp(G->GetBudgetScale(), 0.1f, 1.0f) : 1.0f;
	return FMath::Max(16, FMath::RoundToInt(static_cast<float>(Cfg(TEXT("debris.maxPieces"), 600)) * Sc));
}

void UBRBoomSubsystem::TestView(const FVector& Eye, const FVector& At, float FovDeg)
{
	TestCamera(Eye, At, FovDeg);
}

FString UBRBoomSubsystem::Describe() const
{
	FString S = FString::Printf(TEXT("BRBOOM %d debris pieces (cap %d; registered %d, promoted %d, dust %d, evicted %d, fell through %d; %d followers, %d stubs), %s\n"), Pieces.Num(),
	                            PieceCap(), Registered, Promoted, Dusted, Evicted, Lost, Followers.Num(), Stubs.Num(), Fx ? *Fx->Stats() : TEXT(""));
	if (UWorld* W = GetWorld())
	{
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			if (It->ActorHasTag(TEXT("BRMelon")) || It->ActorHasTag(TEXT("BRExplosive")))
			{
				FString Id;
				for (const FName& T : It->Tags)
				{
					if (T.ToString().StartsWith(TEXT("BRSpawn="))) Id = T.ToString().Mid(8);
				}
				const UPrimitiveComponent* R = Cast<UPrimitiveComponent>(It->GetRootComponent());
				// line of sight from the bench eye (what blocks it, if anything)
				FVector O, Ext;
				It->GetActorBounds(true, O, Ext);
				FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBoomLos), true, *It);
				if (const APlayerController* Pc = W->GetFirstPlayerController()) Q.AddIgnoredActor(Pc->GetPawn());
				FHitResult H;
				const bool bBlocked = W->LineTraceSingleByChannel(H, BenchEye(), O, ECC_Visibility, Q);
				S += FString::Printf(TEXT("  %s %s at %s (%.1f m from the bench) mass %.2f kg, LOS %s\n"), *Id, *It->GetName(), *It->GetActorLocation().ToCompactString(),
				                     FVector::Dist(It->GetActorLocation(), BenchEye()) / 100.0, R && R->IsSimulatingPhysics() ? R->GetMass() : 0.0f,
				                     bBlocked ? *FString::Printf(TEXT("BLOCKED by %s at %.0f m"), H.GetActor() ? *H.GetActor()->GetName() : TEXT("?"), H.Distance / 100.0f) : TEXT("clear"));
			}
		}
	}
	return S;
}

// ─── blast physics ───────────────────────────────────────────────────────────────────────────────────────────────────
float UBRBoomSubsystem::OverpressureKPa(float RangeM, float TntKg)
{
	float P = 0.0f, I = 0.0f;
	BRBlast::Peak(TntKg, RangeM, P, I);
	return P;
}

float UBRBoomSubsystem::ImpulsePaS(float RangeM, float TntKg)
{
	float P = 0.0f, I = 0.0f;
	BRBlast::Peak(TntKg, RangeM, P, I);
	return I;
}

float UBRBoomSubsystem::ArrivalS(float RangeM, float TntKg)
{
	// integrate the shock speed U = c sqrt(1 + 6 Ps / 7 P0) out to RangeM
	float T = 0.0f;
	const int32 N = 24;
	for (int32 I = 0; I < N; ++I)
	{
		const float R = (I + 0.5f) / N * RangeM;
		const float Ps = OverpressureKPa(FMath::Max(R, 0.05f), TntKg);
		T += (RangeM / N) / (GBoomSos * FMath::Sqrt(1.0f + 6.0f * Ps / (7.0f * 101.325f)));
	}
	return T;
}

// ─── fruit ───────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBoomSubsystem::FleshChunk(const FVector& Pos, float Rc, const FVector& VelCmS, float RegisterDelayS)
{
	const FPieceSpawn S = MakeFleshChunk(Pos, Rc, VelCmS, RegisterDelayS);
	if (S.Mesh)
	{
		SpawnPiece(S);
	}
}

UBRBoomSubsystem::FPieceSpawn UBRBoomSubsystem::MakeFleshChunk(const FVector& Pos, float Rc, const FVector& VelCmS, float RegisterDelayS)
{
	EnsureAssets();
	if (ChunkLib.Num() == 0)
	{
		return FPieceSpawn();
	}
	const int32 Li = Rng.RandRange(0, ChunkLib.Num() - 1);
	FPieceSpawn S;
	S.Geo = ChunkGeo(Li, Rc);   // Rc snapped to the cached size bin: visual, body and fragment geometry agree
	S.Mesh = ChunkLib[Li];
	S.MeshScale = Rc;
	S.Material = MelonMat;
	S.MatId = GMelonFlesh;
	S.Xf = FTransform(FRotator(Rng.FRandRange(0, 360), Rng.FRandRange(0, 360), Rng.FRandRange(0, 360)), Pos);
	S.HalfCm = FVector(Rc);
	S.bSphere = true;
	const FBRMaterialDef& Def = MatDef(GMelonFlesh, EBRDestMat::Soft);
	const float Vol = ChunkVol.IsValidIndex(Li) && ChunkVol[Li] > 0.0f ? ChunkVol[Li] * Rc * Rc * Rc : 4.0f / 3.0f * PI * Rc * Rc * Rc;
	S.MassKg = Vol * Def.DensityKgM3 * 1e-6f;   // the chunk's own volume x flesh density
	S.VelCmS = VelCmS;
	S.AngVelDeg = FMath::VRand() * 700.0f;
	S.Kind = 0;
	S.RelDensity = Def.DensityKgM3 / 1000.0f;
	S.RegisterDelayS = RegisterDelayS;
	return S;
}

int32 UBRBoomSubsystem::VisTris(const FPieceSpawn& S)
{
	return (!S.Mesh && S.Geo.IsValid()) ? S.Geo->TriangleCount() : 0;
}

void UBRBoomSubsystem::SpawnPieceBudgeted(const FPieceSpawn& S)
{
	const int32 Budget = FMath::Max(1, static_cast<int32>(Cfg(TEXT("debris.spawnPerFrame"), 14)));
	// the dynamic-mesh visual costs ~1 ms per 1000 triangles on the game thread (proxy + tangents): a triangle budget too
	const int32 TriBudget = FMath::Max(500, static_cast<int32>(Cfg(TEXT("debris.spawnTrisPerFrame"), 4500)));
	const int32 Tris = VisTris(S);
	if (SpawnedThisFrame < Budget && SpawnQueue.Num() == 0 && (SpawnedTrisThisFrame == 0 || SpawnedTrisThisFrame + Tris <= TriBudget))
	{
		++SpawnedThisFrame;
		SpawnedTrisThisFrame += Tris;
		SpawnPiece(S);
		return;
	}
	SpawnQueue.Add(TPair<double, FPieceSpawn>(GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0, S));
}

FGeoRef UBRBoomSubsystem::ChunkGeo(int32 Lib, float& Rc)
{
	if (!ChunkGeoLib.IsValidIndex(Lib) || !ChunkGeoLib[Lib].IsValid())
	{
		return nullptr;
	}
	// geometric size bins (debris.chunkSizeStep, 10 %): at most a few dozen scaled copies per lib entry, shared by every
	// chunk of that size, instead of a mesh copy per chunk
	const float Step = FMath::Clamp(static_cast<float>(Cfg(TEXT("debris.chunkSizeStep"), 1.1)), 1.01f, 2.0f);
	const int32 Bin = FMath::Clamp(FMath::RoundToInt(FMath::Loge(FMath::Max(Rc, 0.05f)) / FMath::Loge(Step)), -100, 100);
	Rc = FMath::Pow(Step, static_cast<float>(Bin));
	const int32 Key = (Lib * 256 + Bin + 128) ^ (FMath::RoundToInt(Step * 1000.0f) << 16);
	if (const FGeoRef* F = ChunkGeoCache.Find(Key))
	{
		return *F;
	}
	TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> M = MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>(*ChunkGeoLib[Lib]);
	for (const int32 V : M->VertexIndicesItr())
	{
		M->SetVertex(V, M->GetVertex(V) * static_cast<double>(Rc));
	}
	const FGeoRef G(M);
	ChunkGeoCache.Add(Key, G);
	return G;
}

void UBRBoomSubsystem::MelonSpray(const FVector& Pos, const FVector& Dir, float K, int32 Tier, float GroundZ, const TSharedPtr<FJsonObject>& Pm)
{
	if (!Fx)
	{
		return;
	}
	const FString Sec = TEXT("fruit");
	const float Gz = GroundZ > -1e8f ? GroundZ : Pos.Z - 120.0f;
	const float Kk = FMath::Max(0.2f, K);
	const float Sq = FMath::Sqrt(Kk);
	const FVector Wind = Fx->WindAt(Pos) * 0.5f;
	const bool bAll = Tier >= 1;   // burst: all round, not just out of the exit
	const float Cnt = static_cast<float>(Knob(Pm, Sec, TEXT("sprayCount"), 1.0));
	auto Cone = [&](UBRBoomFx::FEmit& E)
	{
		Fx->Emit(E, Pos, Dir, FVector::ZeroVector);
		if (bAll)
		{
			UBRBoomFx::FEmit R = E;
			R.Count = E.Count / 2;
			R.DirMode = 2;
			R.Spread = 1.0f;
			R.ElevMin = -0.3f;
			Fx->Emit(R, Pos, Dir, FVector::ZeroVector);
		}
	};
	const FLinearColor Juice = KnobColor(Pm, Sec, TEXT("juiceColor"), FLinearColor(0.42f, 0.025f, 0.035f));
	const FLinearColor Flesh = KnobColor(Pm, Sec, TEXT("fleshColor"), FLinearColor(0.80f, 0.13f, 0.16f));
	const FLinearColor Rind = KnobColor(Pm, Sec, TEXT("rindColor"), FLinearColor(0.06f, 0.15f, 0.04f));
	const FLinearColor Pith = KnobColor(Pm, Sec, TEXT("pithColor"), FLinearColor(0.72f, 0.76f, 0.58f));
	const FLinearColor Seed = KnobColor(Pm, Sec, TEXT("seedColor"), FLinearColor(0.015f, 0.011f, 0.008f));
	const FLinearColor Mist = KnobColor(Pm, Sec, TEXT("mistColor"), FLinearColor(0.5f, 0.1f, 0.11f));
	// juice droplets (streaks), land as wet dots / splats
	UBRBoomFx::FEmit D;
	D.Kind = UBRBoomFx::KChunk; D.Count = FMath::Min(450, FMath::RoundToInt(55.0f * Kk * Cnt)); D.Life = 1.8f; D.LifeRand = 0.5f; D.Spread = bAll ? 1.1f : 0.5f;
	D.SpeedMin = 1.5f; D.SpeedMax = 6.0f + 5.0f * Sq; D.SpeedPow = 1.6f; D.Size0 = D.Size1 = 0.0045f; D.SizeRand = 0.5f; D.Drag = 0.7f; D.Grav = 9.81f;
	D.Stretch = 0.012f; D.GroundZ = Gz; D.Land = 1; D.C0 = Juice; D.C1 = Juice * 0.85f; D.ColorRand = 0.2f;
	D.Alpha = 1.0f; D.FadeIn = 0.0f; D.FadePow = 0.25f;
	Cone(D);
	// pulp bits (flesh), stick where they land
	UBRBoomFx::FEmit F = D;
	F.Count = FMath::Min(260, FMath::RoundToInt(22.0f * Kk * Cnt)); F.Size0 = F.Size1 = 0.012f; F.SizeRand = 0.6f; F.Stretch = 0.0f; F.Land = 2; F.Drag = 0.4f;
	F.SpeedMax = 4.0f + 4.0f * Sq; F.C0 = Flesh; F.C1 = Flesh * 0.88f; F.Life = 3.0f;
	Cone(F);
	// rind bits (green skin / white rind) and seeds
	UBRBoomFx::FEmit Rd = F;
	Rd.Count = FMath::Min(90, FMath::RoundToInt((bAll ? 10.0f : 3.0f) * Kk * Cnt)); Rd.Size0 = Rd.Size1 = 0.012f; Rd.C0 = Rd.C1 = Rind;
	Cone(Rd);
	Rd.Count = FMath::Min(60, FMath::RoundToInt((bAll ? 6.0f : 2.0f) * Kk * Cnt)); Rd.Size0 = Rd.Size1 = 0.009f; Rd.C0 = Rd.C1 = Pith;
	Cone(Rd);
	UBRBoomFx::FEmit Sd = F;
	Sd.Count = FMath::Min(140, FMath::RoundToInt(9.0f * Kk * Cnt)); Sd.Size0 = Sd.Size1 = 0.0055f; Sd.SizeRand = 0.2f; Sd.C0 = Sd.C1 = Seed;
	Sd.SpeedMax = 3.0f + 5.0f * Sq;
	Cone(Sd);
	// pulp / juice mist
	UBRBoomFx::FEmit Ms;
	Ms.Kind = UBRBoomFx::KSmoke; Ms.Count = FMath::Min(50, FMath::RoundToInt(5.0f * Kk * Cnt)); Ms.Life = static_cast<float>(Knob(Pm, Sec, TEXT("mistLifeS"), 0.45)) + 0.25f * Sq; Ms.LifeRand = 0.4f; Ms.Spread = bAll ? 1.3f : 0.5f;
	Ms.SpeedMin = 0.8f; Ms.SpeedMax = 2.5f + 3.5f * Sq; Ms.Size0 = 0.04f * Sq; Ms.Size1 = 0.14f + 0.17f * Sq; Ms.SizePow = 0.45f; Ms.Spin = 0.6f;
	Ms.Drag = 6.0f; Ms.DragLate = 1.8f; Ms.Grav = 0.35f; Ms.Wind = Wind; Ms.GroundZ = Gz;
	Ms.C0 = Mist; Ms.C1 = Mist * 0.9f + FLinearColor(0.03f, 0.06f, 0.05f); Ms.Alpha = static_cast<float>(Knob(Pm, Sec, TEXT("mistAlpha"), 0.25)) * (bAll ? 1.0f : 0.7f);
	Ms.FadeIn = 0.02f; Ms.FadePow = 1.4f; Ms.Frame0 = 0.1f;
	Cone(Ms);
}

bool UBRBoomSubsystem::TearFruit(AActor* Fruit, const FTransform& Xf, const BRBoomMesh::FMelonShape& Shape, const FVector3f& EntryL, int32 Seed, int32 Parts,
                                 TArray<BRBoomMesh::FPiece>& Out)
{
	UDynamicMeshComponent* Dm = Fruit ? Cast<UDynamicMeshComponent>(Fruit->GetRootComponent()) : nullptr;
	if (!Dm)
	{
		return false;
	}
	const FTransform Cx = Dm->GetComponentTransform();
	if (!Cx.GetScale3D().Equals(FVector::OneVector, 0.01))
	{
		return false;   // generator fruit are unscaled; keep the frame math simple
	}
	UE::Geometry::FDynamicMesh3 Src;
	Dm->ProcessMesh([&Src](const UE::Geometry::FDynamicMesh3& M) { Src = M; });
	if (Src.TriangleCount() < 4 || !Src.HasAttributes() || !Src.Attributes()->HasMaterialID())
	{
		return false;
	}
	const FVector3d Start(Cx.InverseTransformPosition(Xf.TransformPosition(FVector(EntryL))));
	const BRMeshOps::FMaterialParams Prm = BRMeshOps::ResolveParams(EBRDestMat::Soft, GMelonRind);
	TArray<UE::Geometry::FDynamicMesh3> Torn;
	// interior material id 1: the melon material again (MATS paints the torn faces with the flesh layer)
	if (!BRMeshOps::TearApart(Src, Prm, FMath::Clamp(Parts, 2, 5), 1, Seed, Torn, 0, &Start))
	{
		return false;
	}
	if (Knob(nullptr, TEXT("fruit"), TEXT("splitLayeredFaces"), 1.0) > 0.5)
	{
		const FTransform ToShape = Cx * Xf.Inverse();
		for (UE::Geometry::FDynamicMesh3& M : Torn) BRBoomMesh::PaintTornFaces(M, Shape, ToShape, 1, static_cast<float>(Prm.PulpWet));
	}
	PartsToPieces(Torn, Cx, Xf, Out);
	return Out.Num() >= 2;
}

void UBRBoomSubsystem::PartsToPieces(TArray<UE::Geometry::FDynamicMesh3>& Torn, const FTransform& Cx, const FTransform& Xf, TArray<BRBoomMesh::FPiece>& Out)
{
	const FQuat Rl = Xf.GetRotation().Inverse() * Cx.GetRotation();
	for (UE::Geometry::FDynamicMesh3& M : Torn)
	{
		// moved through a new heap mesh: the move re-parents the attribute set (TArray<FDynamicMesh3> relocations leave
		// attribute sets pointing at stale copies - MATS' board warning)
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> G = MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>(MoveTemp(M));
		if (G->TriangleCount() == 0)
		{
			continue;
		}
		const UE::Geometry::FAxisAlignedBox3d B = G->GetBounds();
		const FVector3d C = B.Center();
		for (const int32 V : G->VertexIndicesItr())
		{
			G->SetVertex(V, G->GetVertex(V) - C);
		}
		BRBoomMesh::FPiece P;
		P.Geo = G;
		P.CentreLocal = FVector3f(Xf.InverseTransformPosition(Cx.TransformPosition(FVector(C))));
		P.RotLocal = FQuat4f(Rl);
		P.HalfCm = FVector3f(FVector(B.Extents())).ComponentMax(FVector3f(0.5f, 0.5f, 0.5f));
		P.Dir = P.CentreLocal.GetSafeNormal();
		P.VolumeCm3 = static_cast<float>(MeshVolumeCm3(*G));
		P.MassKg = FMath::Max(0.01f, P.VolumeCm3 * 0.95f / 1000.0f);
		P.bClosed = G->IsClosed();
		P.AvgThickCm = 0.1f;   // rind-backed parts: melon_rind
		Out.Add(P);
	}
}

FVector UBRBoomSubsystem::FBurstCtx::PieceVel(const FVector3f& CL, float Jit) const
{
	const FVector3f Ab = ExitL - EntryL;
	const float T = FMath::Clamp(FVector3f::DotProduct(CL - EntryL, Ab) / FMath::Max(1e-3f, Ab.SizeSquared()), 0.0f, 1.0f);
	FVector3f Rad = CL - (EntryL + Ab * T);
	if (Rad.SizeSquared() < 1e-4f) Rad = FVector3f(FMath::VRand());
	const FVector RadW = Xf.TransformVectorNoScale(FVector(Rad.GetSafeNormal()));
	const float S = Vrms * FMath::FRandRange(1.0f - Jit, 1.0f + Jit);
	return RadW * S * 0.85f + DirW * S * (0.2f + 0.5f * T) + FVector(0, 0, S * 0.12f) + MelonVel;
}

void UBRBoomSubsystem::SpawnShells(const TArray<BRBoomMesh::FPiece>& Shells, const FBurstCtx& C, float ShellMass, const TSharedPtr<FJsonObject>& Pm, int32& OutRind,
                                   int32& OutClosed, bool bAllNow)
{
	// material per shell: a shell is rind + the flesh still attached to it. The rind is ~30-40x stronger than the flesh
	// (Sadrnia et al. 2008, J. Food Eng. 86(2):272-280); melon_rind when the rind is at least fruit.rindPieceFrac of the
	// wall (0 = every rind-backed shell). Mass = the closed piece's volume x that material's density, scaled to ShellMass.
	const float RindFracMin = static_cast<float>(Knob(Pm, TEXT("fruit"), TEXT("rindPieceFrac"), 0.5));
	const FBRMaterialDef& RindDef = MatDef(GMelonRind, EBRDestMat::Soft);
	const FBRMaterialDef& FleshDef = MatDef(GMelonFlesh, EBRDestMat::Soft);
	TArray<bool> bRind;
	float Raw = 0.0f;
	OutRind = OutClosed = 0;
	for (const BRBoomMesh::FPiece& P : Shells)
	{
		const bool bR = C.RindCm >= RindFracMin * FMath::Max(P.AvgThickCm, 0.1f);
		bRind.Add(bR);
		OutRind += bR ? 1 : 0;
		OutClosed += P.bClosed ? 1 : 0;
		Raw += P.MassKg * (bR ? RindDef : FleshDef).DensityKgM3 / 950.0f;
	}
	const float Scale = FMath::Min(1.0f, ShellMass / FMath::Max(0.01f, Raw));
	for (int32 K = 0; K < Shells.Num(); ++K)
	{
		const BRBoomMesh::FPiece& P = Shells[K];
		const FBRMaterialDef& Def = bRind[K] ? RindDef : FleshDef;
		FPieceSpawn Sp;
		Sp.Geo = P.Geo;   // the visual too (dynamic mesh): no static-mesh build per shell
		Sp.Material = MelonMat;
		Sp.MatId = bRind[K] ? GMelonRind : GMelonFlesh;
		Sp.Xf = FTransform(FQuat(P.RotLocal), FVector(P.CentreLocal)) * C.Xf;
		Sp.HalfCm = FVector(P.HalfCm);
		Sp.MassKg = FMath::Max(0.02f, P.MassKg * Def.DensityKgM3 / 950.0f * Scale);
		Sp.VelCmS = C.PieceVel(P.CentreLocal, 0.45f);
		Sp.AngVelDeg = FMath::VRand() * FMath::FRandRange(200.0f, 1200.0f) * (C.Tier == 1 ? 0.25f : 1.0f);
		Sp.Kind = 0;
		Sp.RelDensity = C.Tier >= 3 ? 0.9f : 0.93f;   // rind + seeds + air pockets: floats a little higher than flesh
		Sp.RegisterDelayS = C.RegisterDelayS;
		if (bAllNow)
		{
			// torn split: its few parts replace the fruit in the same frame (a queued part would leave a hole for a frame)
			++SpawnedThisFrame;
			SpawnedTrisThisFrame += VisTris(Sp);
			SpawnPiece(Sp);
		}
		else
		{
			SpawnPieceBudgeted(Sp);
		}
	}
}

void UBRBoomSubsystem::UpdateTearJobs()
{
	if (TearJobs.Num() == 0)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	for (int32 I = TearJobs.Num() - 1; I >= 0; --I)
	{
		const bool bDone = TearJobs[I].Task.IsCompleted();
		if (!bDone && Now - TearJobs[I].StartS < 0.5)
		{
			continue;
		}
		FTearJob J = MoveTemp(TearJobs[I]);
		TearJobs.RemoveAtSwap(I);
		AActor* Fruit = J.Fruit.Get();
		if (!Fruit)
		{
			continue;   // reset / gone meanwhile (the worker's data is shared, it finishes on its own)
		}
		const double T0 = FPlatformTime::Seconds();
		ResetSpawnAcc();
		TArray<BRBoomMesh::FPiece> Shells;
		if (bDone && J.Task.GetResult() && J.Parts.IsValid())
		{
			PartsToPieces(*J.Parts, J.Cx, J.Ctx.Xf, Shells);
		}
		const bool bTorn = Shells.Num() >= 2;
		if (!bTorn)
		{
			Shells.Reset();
			BuildShells(J.Shape, J.NShell, J.Attach, J.Ctx.RindCm, J.Ctx.ExitL.GetSafeNormal(), 0.0f, J.Shape.Seed * 3 + 1, Shells, ShellOptsOf(J.Pm));
		}
		int32 NRind = 0, NClosed = 0;
		SpawnShells(Shells, J.Ctx, J.ShellMass, J.Pm, NRind, NClosed, true);
		Fruit->SetActorHiddenInGame(true);
		Fruit->Destroy();
		UE_LOG(LogBRBoom, Display, TEXT("BRBOOM fruit %s split %s: %d parts (%d closed) after %.0f ms on a worker, %.2f ms game thread (%s), %d pieces live"), *Fruit->GetName(),
		       bTorn ? TEXT("torn") : TEXT("(tear failed: shells)"), Shells.Num(), NClosed, (Now - J.StartS) * 1000.0, (FPlatformTime::Seconds() - T0) * 1000.0, *SpawnAccString(), Pieces.Num());
	}
}

void UBRBoomSubsystem::BurstFruit(AActor* Fruit, const FTransform& Xf, const FMelonShape& Shape, int32 Tier, float DepositJ, const FVector& DirW, const FVector3f& EntryL,
                                  const FVector3f& ExitL, float MassKg, const FVector& MelonVel, const TSharedPtr<FJsonObject>& Pm, float RegisterDelayS)
{
	EnsureAssets();
	if (!Fruit || !Fx)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	ResetSpawnAcc();
	const FString Sec = TEXT("fruit");
	// shells: split = a few big chunks with most of the flesh; burst = ~11 rind shells; obliterated = ~26 small shells
	int32 NShell = static_cast<int32>(Knob(Pm, Sec, TEXT("splitShells"), 3));
	float Attach = static_cast<float>(Knob(Pm, Sec, TEXT("splitFleshAttach"), 0.8));
	float SpeedK = static_cast<float>(Knob(Pm, Sec, TEXT("splitKineticFrac"), 0.07));
	float ChunkFrac = 0.9f;
	int32 NChunk = static_cast<int32>(Knob(Pm, Sec, TEXT("splitChunks"), 3));
	if (Tier == 2)
	{
		NShell = static_cast<int32>(Knob(Pm, Sec, TEXT("burstShells"), 11)) + Rng.RandRange(-1, 2);
		Attach = static_cast<float>(Knob(Pm, Sec, TEXT("burstFleshAttach"), 0.26));
		SpeedK = static_cast<float>(Knob(Pm, Sec, TEXT("burstKineticFrac"), 0.13));
		ChunkFrac = 0.35f;
		NChunk = static_cast<int32>(Knob(Pm, Sec, TEXT("burstChunks"), 16));
	}
	if (Tier >= 3)
	{
		NShell = static_cast<int32>(Knob(Pm, Sec, TEXT("oblitShells"), 26)) + Rng.RandRange(-2, 2);
		Attach = static_cast<float>(Knob(Pm, Sec, TEXT("oblitFleshAttach"), 0.12));
		SpeedK = static_cast<float>(Knob(Pm, Sec, TEXT("oblitKineticFrac"), 0.2));
		ChunkFrac = 0.12f;
		NChunk = static_cast<int32>(Knob(Pm, Sec, TEXT("oblitChunks"), 26));
	}
	TArray<BRBoomMesh::FPiece> Shells;
	const float RindCm = Tier >= 3 ? 1.0f : 1.4f;
	// split (9 mm, 3rd hit / weak overpressure): the fruit itself tears into a few unequal ragged parts from the wound - on
	// a worker (TearApart takes a few ms): the fruit stays, frozen, until its parts replace it 1-2 frames later;
	// burst / obliterated: rind shells torn from the surface (ragged walls, the core goes to chunks and pulp)
	const bool bTearWanted = Tier == 1 && Knob(Pm, Sec, TEXT("splitTear"), 1.0) > 0.5;
	UDynamicMeshComponent* FruitDm = Cast<UDynamicMeshComponent>(Fruit->GetRootComponent());
	const bool bAsync = bTearWanted && FruitDm && FruitDm->GetComponentTransform().GetScale3D().Equals(FVector::OneVector, 0.01) &&
	                    Knob(Pm, Sec, TEXT("splitTearAsync"), 1.0) > 0.5;
	bool bTorn = false;
	if (bTearWanted && !bAsync)
	{
		bTorn = TearFruit(Fruit, Xf, Shape, EntryL, Shape.Seed * 7 + 11, static_cast<int32>(Knob(Pm, Sec, TEXT("splitParts"), 3.0)), Shells);
	}
	if (!bTorn && !bAsync)
	{
		BuildShells(Shape, NShell, Attach, RindCm, ExitL.GetSafeNormal(), Tier == 1 ? 0.0f : 0.6f, Shape.Seed * 3 + Tier, Shells, ShellOptsOf(Pm));
	}
	const double BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	// shell mass: the closed pieces' volume x density, capped (spray / chunks take the rest); a torn split keeps ~all of it
	float RawShell = 0.0f;
	{
		const FBRMaterialDef& RindDef = MatDef(GMelonRind, EBRDestMat::Soft);
		for (const BRBoomMesh::FPiece& P : Shells) RawShell += P.MassKg * RindDef.DensityKgM3 / 950.0f;   // BuildShells assumes 950 kg/m3
	}
	const float ShellMass = bAsync ? MassKg * 0.93f : FMath::Min(RawShell, MassKg * 0.95f);
	const float ChunkMass = (MassKg - ShellMass) * ChunkFrac;
	FBurstCtx Ctx;
	Ctx.Xf = Xf;
	Ctx.EntryL = EntryL;
	Ctx.ExitL = ExitL;
	Ctx.DirW = DirW;
	Ctx.MelonVel = MelonVel;
	Ctx.RegisterDelayS = RegisterDelayS;
	Ctx.RindCm = RindCm;
	Ctx.Tier = Tier;
	Ctx.Vrms = FMath::Sqrt(2.0f * SpeedK * DepositJ / FMath::Max(1.0f, ShellMass + ChunkMass)) * 100.0f;   // cm/s
	const float Vrms = Ctx.Vrms;
	const FVector Centre = Xf.GetLocation();
	int32 NRind = 0, NClosed = 0;
	if (bAsync)
	{
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Src = MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>();
		FruitDm->ProcessMesh([&Src](const UE::Geometry::FDynamicMesh3& M) { *Src = M; });
		FTearJob J;
		J.Fruit = Fruit;
		J.Ctx = Ctx;
		J.Cx = FruitDm->GetComponentTransform();
		J.ShellMass = ShellMass;
		J.Pm = Pm;
		J.Parts = MakeShared<TArray<UE::Geometry::FDynamicMesh3>, ESPMode::ThreadSafe>();
		J.StartS = GetWorld()->GetTimeSeconds();
		J.Shape = Shape;
		J.NShell = NShell;
		J.Attach = Attach;
		const FVector3d Start(J.Cx.InverseTransformPosition(Xf.TransformPosition(FVector(EntryL))));
		const BRMeshOps::FMaterialParams Prm = BRMeshOps::ResolveParams(EBRDestMat::Soft, GMelonRind);   // game thread: registry
		const int32 NParts = FMath::Clamp(static_cast<int32>(Knob(Pm, Sec, TEXT("splitParts"), 3.0)), 2, 5);
		const int32 Seed = Shape.Seed * 7 + 11;
		const bool bPaint = Knob(Pm, Sec, TEXT("splitLayeredFaces"), 1.0) > 0.5;
		const FTransform ToShape = J.Cx * Xf.Inverse();
		TSharedPtr<TArray<UE::Geometry::FDynamicMesh3>, ESPMode::ThreadSafe> Out = J.Parts;
		J.Task = UE::Tasks::Launch(UE_SOURCE_LOCATION, [Src, Prm, NParts, Seed, Start, Out, bPaint, ToShape, Shape]()
		{
			// worker: pure geometry (interior material id 1 = the melon material; MATS paints it flat flesh, then the torn faces
			// get the radial rind / flesh layering and smooth shading)
			if (!BRMeshOps::TearApart(*Src, Prm, NParts, 1, Seed, *Out, 0, &Start))
			{
				return false;
			}
			if (bPaint)
			{
				for (UE::Geometry::FDynamicMesh3& M : *Out) BRBoomMesh::PaintTornFaces(M, Shape, ToShape, 1, static_cast<float>(Prm.PulpWet));
			}
			return true;
		});
		TearJobs.Add(MoveTemp(J));
	}
	else
	{
		SpawnShells(Shells, Ctx, ShellMass, Pm, NRind, NClosed);
	}
	const double ShellsMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	// flesh chunks; a big burst spreads its game-thread work over 2-3 frames (debris.spawnPerFrame): pieces past the
	// frame's budget appear in the next frames, advanced along their flight
	for (int32 I = 0; I < NChunk && ChunkLib.Num() > 0; ++I)
	{
		const float Mi = ChunkMass / FMath::Max(1, NChunk) * FMath::FRandRange(0.4f, 1.6f);
		const float Rc = FMath::Clamp(FMath::Pow(Mi * 1000.0f * 3.0f / (4.0f * PI * 0.95f), 1.0f / 3.0f) * 0.75f, 1.0f, Tier == 1 ? 7.0f : 4.5f);
		const FVector3f Lp = FVector3f(FMath::VRand()) * FMath::FRandRange(0.0f, 0.6f) * FVector3f(Shape.A, Shape.B, Shape.C);
		const FPieceSpawn C = MakeFleshChunk(Xf.TransformPosition(FVector(Lp)), Rc, Ctx.PieceVel(Lp, 0.6f), RegisterDelayS);
		if (C.Mesh)
		{
			SpawnPieceBudgeted(C);
		}
	}
	const double ChunksMs = (FPlatformTime::Seconds() - T0) * 1000.0 - ShellsMs;
	// spray / mist / bits, juice on what it stood on and the ground around
	const float K = DepositJ / 160.0f;
	const float Gz = Fx->GroundZ(Centre, 500.0f);
	MelonSpray(Centre + DirW * 3.0f, DirW, K, Tier, Gz, Pm);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBoomSplat), true);
	Q.AddIgnoredActor(Fruit);
	if (DebrisHost)
	{
		Q.AddIgnoredActor(DebrisHost);   // the pieces just spawned block ECC_Visibility
	}
	FHitResult Under;
	if (GetWorld()->LineTraceSingleByChannel(Under, Centre, Centre - FVector(0, 0, 80.0f), ECC_Visibility, Q))
	{
		Fx->Decal(EBRBoomDecal::Juice, Under.ImpactPoint, Under.ImpactNormal, FMath::FRandRange(40.0f, 60.0f), 1.0f, nullptr, 12.0f);
	}
	for (int32 I = 0; I < 2 + Tier; ++I)
	{
		const FVector Off = (DirW * FMath::FRandRange(40.0f, 220.0f + 80.0f * Tier) + FVector(FMath::FRandRange(-1.0f, 1.0f), FMath::FRandRange(-1.0f, 1.0f), 0.0f) * 120.0f * Tier);
		FHitResult H;
		const FVector P = Centre + FVector(Off.X, Off.Y, 0.0f);
		if (GetWorld()->LineTraceSingleByChannel(H, P + FVector(0, 0, 150.0f), P - FVector(0, 0, 500.0f), ECC_Visibility, Q))
		{
			Fx->Decal(EBRBoomDecal::Juice, H.ImpactPoint, H.ImpactNormal, FMath::FRandRange(35.0f, 70.0f + 25.0f * Tier), FMath::FRandRange(0.6f, 0.95f));
		}
	}
	if (UPrimitiveComponent* R = Cast<UPrimitiveComponent>(Fruit->GetRootComponent()))
	{
		R->SetSimulatePhysics(false);   // W11 FLOAT: physics off before collision off ("Invalid Simulate Options")
	}
	Fruit->SetActorEnableCollision(false);
	if (!bAsync)
	{
		Fruit->SetActorHiddenInGame(true);
		Fruit->Destroy();
	}
	WatchUntil = GetWorld()->GetTimeSeconds() + 1.0;
	WatchMaxDt = 0.0f;
	WatchFrames = 0;
	WatchWhat = FString::Printf(TEXT("fruit tier %d"), Tier);
	UE_LOG(LogBRBoom, Display, TEXT("BRBOOM fruit %s tier %d%s: %d shells (%d closed, %d rind / %d flesh) %.2f kg + %d chunks %.2f kg, v_rms %.1f m/s, %.2f ms (shell geometry %.2f, shell bodies %.2f, chunks %.2f, fx %.2f ms; spawns: %s), %d pieces live, %d queued for the next frames"),
	       *Fruit->GetName(), Tier, bAsync ? TEXT(" (tearing on a worker)") : (bTorn ? TEXT(" (torn)") : TEXT("")), Shells.Num(), NClosed, NRind, Shells.Num() - NRind, ShellMass, NChunk, ChunkMass, Vrms / 100.0f,
	       (FPlatformTime::Seconds() - T0) * 1000.0, BuildMs, ShellsMs - BuildMs, ChunksMs, (FPlatformTime::Seconds() - T0) * 1000.0 - ShellsMs - ChunksMs, *SpawnAccString(), Pieces.Num(), SpawnQueue.Num());
}

// ─── charges / stands ────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBoomSubsystem::ChargeFragments(const FVector& Pos, float TntKg, float RadiusCm, bool bBucket, const FVector& Vel, const TSharedPtr<FJsonObject>& Pm)
{
	EnsureAssets();
	const FString Sec = TEXT("charge");
	const int32 NShard = static_cast<int32>(Knob(Pm, Sec, TEXT("shards"), bBucket ? 16 : 6 + 6.0 * TntKg));
	const float Vmin = static_cast<float>(Knob(Pm, Sec, TEXT("shardSpeedMin"), 25.0)) * 100.0f, Vmax = static_cast<float>(Knob(Pm, Sec, TEXT("shardSpeedMax"), 70.0)) * 100.0f;
	// container wall shards (HDPE, ~950 kg/m3): mass = shard volume x density
	const float Rho = static_cast<float>(Knob(Pm, Sec, TEXT("shardDensityKgM3"), 955.0));
	for (int32 I = 0; I < NShard && ShardLib.Num() > 0; ++I)
	{
		const int32 Li = bBucket ? Rng.RandRange(FMath::Min(4, ShardLib.Num() - 1), ShardLib.Num() - 1) : Rng.RandRange(0, FMath::Min(5, ShardLib.Num() - 1));
		UStaticMesh* Sm = ShardLib[Li];
		const FVector D = (FMath::VRand() + FVector(0, 0, 0.35f)).GetSafeNormal();
		FPieceSpawn S;
		S.Mesh = Sm;
		S.Geo = ShardGeoLib.IsValidIndex(Li) ? ShardGeoLib[Li] : nullptr;
		S.MatId = GJarPlastic;
		S.Xf = FTransform(FRotator(Rng.FRandRange(0, 360), Rng.FRandRange(0, 360), Rng.FRandRange(0, 360)), Pos + D * RadiusCm);
		// a 2 mm wall flying at 25-70 m/s tunnels through the landscape even with CCD: the collision box is at least
		// charge.shardMinHalfCm thick (bullets test the real mesh: UBRDestructionSubsystem::QueryBulletHit)
		S.HalfCm = Sm->GetBounds().BoxExtent.ComponentMax(FVector(static_cast<float>(Knob(Pm, Sec, TEXT("shardMinHalfCm"), 1.0))));
		S.MassKg = ShardVol.IsValidIndex(Li) && ShardVol[Li] > 0.0f ? FMath::Max(0.001f, ShardVol[Li] * Rho * 1e-6f) : (bBucket ? 0.03f : 0.006f);
		S.VelCmS = D * FMath::FRandRange(Vmin, Vmax) + Vel;
		S.AngVelDeg = FMath::VRand() * 2500.0f;
		S.Kind = 1;
		S.RelDensity = Rho / 1000.0f;
		// born in the detonation: registered as a fragment once the front passed, so the blast that made the shards does not
		// crush them on the spot (they fly as bodies meanwhile)
		S.RegisterDelayS = static_cast<float>(Knob(Pm, Sec, TEXT("registerDelayS"), 0.3));
		SpawnPiece(S);
	}
}

void UBRBoomSubsystem::ShatterStand(AActor* Stand, const FVector& BlastPos, float TntKg, const TSharedPtr<FJsonObject>& Pm)
{
	EnsureAssets();
	if (!Stand)
	{
		return;
	}
	FVector Origin, Ext;
	Stand->GetActorBounds(true, Origin, Ext);
	const FVector Base = Stand->GetActorLocation();
	const float H = Ext.Z * 2.0f;
	const float W13 = FMath::Pow(FMath::Max(TntKg, 0.01f), 1.0f / 3.0f);
	const int32 NWood = static_cast<int32>(Knob(Pm, TEXT("stand"), TEXT("fragments"), 6));
	const FBRMaterialDef& Pine = MatDef(GPine, EBRDestMat::Wood);
	for (int32 I = 0; I < NWood && WoodLib.Num() > 0; ++I)
	{
		const int32 Wi = Rng.RandRange(0, WoodLib.Num() - 1);
		UStaticMesh* Wm = WoodLib[Wi];
		const FVector Hx = Wm->GetBounds().BoxExtent.ComponentMax(FVector(0.5f));
		const FVector P = FVector(Origin.X, Origin.Y, Origin.Z + Ext.Z) + FVector(FMath::FRandRange(-Ext.X, Ext.X), FMath::FRandRange(-Ext.Y, Ext.Y), -FMath::FRandRange(0.0f, H * 0.5f)) * 0.8f;
		const FVector D = ((P - BlastPos).GetSafeNormal() + FMath::VRand() * 0.4f + FVector(0, 0, 0.3f)).GetSafeNormal();
		const float Vol = WoodVol.IsValidIndex(Wi) && WoodVol[Wi] > 0.0f ? WoodVol[Wi] : 8.0f * Hx.X * Hx.Y * Hx.Z;
		FPieceSpawn S;
		S.Mesh = Wm;
		S.Geo = WoodGeoLib.IsValidIndex(Wi) ? WoodGeoLib[Wi] : nullptr;
		S.Material = WoodMat;
		S.MatId = GPine;
		S.Xf = FTransform(FRotator(Rng.FRandRange(-40, 40), Rng.FRandRange(0, 360), Rng.FRandRange(-40, 40)), P);
		S.HalfCm = Hx;
		S.MassKg = FMath::Max(0.01f, Vol * Pine.DensityKgM3 * 1e-6f);
		S.VelCmS = D * FMath::FRandRange(600.0f, 2200.0f) * W13;
		S.AngVelDeg = FMath::VRand() * 900.0f;
		S.Kind = 2;
		S.RelDensity = Pine.DensityKgM3 / 1000.0f;
		S.RegisterDelayS = static_cast<float>(Knob(Pm, TEXT("stand"), TEXT("registerDelayS"), 0.3));   // the blast already broke them
		SpawnPiece(S);
	}
	// a splintered stub of the post stays in the ground: a static spawnable (boom_stub) with generic destruction, so it
	// can be shot apart like any other wood; forgotten by the spawn records (key H respawns the stand, Reset removes it)
	const float Stub = H * FMath::FRandRange(0.3f, 0.45f);
	const float Post = static_cast<float>(Knob(Pm, TEXT("stand"), TEXT("postCm"), 9.0));
	if (UBRSpawnSubsystem* Sp = GetWorld()->GetSubsystem<UBRSpawnSubsystem>())
	{
		TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
		BRData::Set(O, TEXT("shape.postCm"), MakeShared<FJsonValueNumber>(Post));
		BRData::Set(O, TEXT("shape.heightCm"), MakeShared<FJsonValueNumber>(Stub));
		const FTransform X(FRotator(FMath::FRandRange(-5.0f, 5.0f), Stand->GetActorRotation().Yaw, FMath::FRandRange(-5.0f, 5.0f)), Base);
		if (AActor* A = Sp->Spawn(FName(TEXT("boom_stub")), X, O, false))
		{
			Sp->DespawnActor(A, false);
			Stubs.Add(A);
		}
	}
	Stand->SetActorHiddenInGame(true);
	Stand->SetActorEnableCollision(false);
	Stand->Destroy();
}

// ─── explosions ──────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBoomSubsystem::Explode(const FVector& Pos, float TntKg)
{
	UWorld* W = GetWorld();
	if (!W || !Fx)
	{
		return;
	}
	EnsureAssets();
	const double T0 = FPlatformTime::Seconds();
	const FString E = TEXT("explosion");
	auto Kn = [&E](const TCHAR* K, double D) { return static_cast<float>(Cfg(E + TEXT(".") + K, D)); };
	auto Kc = [&E](const TCHAR* K, const FLinearColor& D) { return CfgColor(E + TEXT(".") + K, D); };
	const float S = FMath::Pow(FMath::Max(TntKg, 0.01f), 1.0f / 3.0f);   // cube-root scaling
	FVector Gn = FVector::UpVector;
	float Gz = Fx->GroundZ(Pos + FVector(0, 0, 20.0f), 600.0f, &Gn);
	if (Gz < -1e8f) Gz = Pos.Z - 100.0f;
	const FVector G(Pos.X, Pos.Y, Gz);
	const float H = FMath::Max(0.0f, Pos.Z - Gz);   // height of burst
	const FVector Wind = Fx->WindAt(Pos);
	const FVector Up = FVector::UpVector;
	using FE = UBRBoomFx::FEmit;
	// 1. flash: a short white-orange flash (1-3 frames) + light + burning aluminium flecks
	{
		FE F;
		F.Kind = UBRBoomFx::KBurst; F.Count = 4; F.Life = Kn(TEXT("flashLifeS"), 0.055); F.LifeRand = 0.3f; F.Spread = 1.4f; F.SpeedMin = 0.0f; F.SpeedMax = 6.0f * S;
		F.Size0 = Kn(TEXT("flashSize0"), 2.2) * S; F.Size1 = Kn(TEXT("flashSize1"), 4.0) * S; F.SizePow = 0.4f; F.SizeRand = 0.25f; F.Drag = 0.0f; F.PosJitter = 0.25f * S;
		F.C0 = Kc(TEXT("flashColor0"), FLinearColor(1.0f, 0.93f, 0.78f)) * Kn(TEXT("flashGain"), 7.0); F.C1 = Kc(TEXT("flashColor1"), FLinearColor(1.0f, 0.62f, 0.32f)) * Kn(TEXT("flashGain"), 7.0) * 0.43f;
		F.FadeIn = 0.0f; F.FadePow = 1.0f;
		Fx->Emit(F, Pos + Up * 25.0f * S, Up, FVector::ZeroVector);
		FE St = F;
		St.Kind = UBRBoomFx::KStar; St.Count = 1; St.Life = 0.035f; St.Size0 = 4.5f * S; St.Size1 = 5.5f * S; St.C0 = St.C1 = FLinearColor(1.0f, 0.95f, 0.85f) * Kn(TEXT("starGain"), 3.0);
		Fx->Emit(St, Pos + Up * 20.0f * S, Up, FVector::ZeroVector);
		Fx->Flash(Pos + Up * 80.0f * S, Kn(TEXT("lightCandela"), 1.0e5) * S * S, Kn(TEXT("lightRadiusCm"), 2000.0) * S, Kn(TEXT("lightS"), 0.05), FLinearColor(1.0f, 0.86f, 0.66f));
		FE Sk;
		Sk.Kind = UBRBoomFx::KSpark; Sk.Count = FMath::RoundToInt(Kn(TEXT("sparks"), 14) * S); Sk.Life = 0.22f; Sk.LifeRand = 0.6f; Sk.Spread = 1.3f; Sk.SpeedMin = 25.0f; Sk.SpeedMax = 90.0f;
		Sk.Size0 = 0.02f; Sk.Size1 = 0.012f; Sk.Drag = 3.0f; Sk.Grav = 9.81f; Sk.Stretch = 0.012f; Sk.GroundZ = Gz;
		Sk.C0 = FLinearColor(1.0f, 0.95f, 0.85f) * 9.0f; Sk.C1 = FLinearColor(1.0f, 0.55f, 0.25f) * 5.0f; Sk.FadeIn = 0.0f; Sk.FadePow = 1.0f;
		Fx->Emit(Sk, Pos, Up, FVector::ZeroVector);
	}
	// 2. the cloud: ammonium-nitrate / alumina smoke, white-grey, punches out in ~0.1 s then billows and drifts
	{
		FE C;
		C.Kind = UBRBoomFx::KSmokeBig; C.Count = FMath::RoundToInt(Kn(TEXT("cloudCount"), 90) * FMath::Sqrt(S)); C.Life = Kn(TEXT("cloudLifeS"), 8.5); C.LifeRand = 0.5f; C.Spread = 1.45f;
		C.SpeedMin = 10.0f * S; C.SpeedMax = Kn(TEXT("cloudSpeed"), 55.0) * S; C.SpeedPow = 0.8f; C.Size0 = Kn(TEXT("cloudSize0"), 0.45) * S; C.Size1 = Kn(TEXT("cloudSize1"), 2.1) * S;
		C.SizePow = 0.28f; C.SizeRand = 0.3f; C.Spin = 0.25f;
		C.Drag = Kn(TEXT("cloudDrag"), 16.0); C.DragLate = 0.25f; C.Buoy = Kn(TEXT("cloudBuoy"), 0.22); C.Wind = Wind * Kn(TEXT("cloudWindK"), 0.6); C.GroundZ = Gz; C.PosJitter = 0.25f * S;
		C.C0 = Kc(TEXT("cloudColor0"), FLinearColor(0.74f, 0.73f, 0.70f)); C.C1 = Kc(TEXT("cloudColor1"), FLinearColor(0.60f, 0.59f, 0.57f)); C.ColorRand = 0.12f;
		C.Alpha = Kn(TEXT("cloudAlpha"), 0.8); C.FadeIn = 0.004f; C.FadePow = Kn(TEXT("cloudFadePow"), 0.8); C.Frame0 = 0.04f; C.FramePow = 0.55f;
		Fx->Emit(C, Pos + Up * 10.0f, Up, FVector::ZeroVector);
		FE Core = C;
		Core.Count = FMath::RoundToInt(Kn(TEXT("coreCount"), 22) * FMath::Sqrt(S)); Core.Spread = 1.2f; Core.SpeedMin = 1.0f; Core.SpeedMax = 14.0f * S;
		Core.Size0 = 0.9f * S; Core.Size1 = Kn(TEXT("coreSize1"), 3.0) * S; Core.Life = Kn(TEXT("cloudLifeS"), 8.5) * 1.18f; Core.Alpha = 1.0f;
		Core.C0 = Kc(TEXT("coreColor0"), FLinearColor(0.66f, 0.65f, 0.62f)); Core.C1 = Kc(TEXT("coreColor1"), FLinearColor(0.54f, 0.53f, 0.51f));
		Fx->Emit(Core, Pos + Up * 30.0f * S, Up, FVector::ZeroVector);
		FE Sk;   // ground skirt: soil-tinted smoke rolling out along the ground
		Sk.Kind = UBRBoomFx::KSmokeBig; Sk.Count = FMath::RoundToInt(Kn(TEXT("skirtCount"), 34) * FMath::Sqrt(S)); Sk.DirMode = 2; Sk.Spread = 0.22f; Sk.ElevMin = 0.02f;
		Sk.Life = Kn(TEXT("skirtLifeS"), 6.5); Sk.LifeRand = 0.5f; Sk.SpeedMin = 12.0f * S; Sk.SpeedMax = Kn(TEXT("skirtSpeed"), 48.0) * S; Sk.Size0 = 0.5f * S; Sk.Size1 = Kn(TEXT("skirtSize1"), 2.4) * S;
		Sk.SizePow = 0.35f; Sk.Spin = 0.2f; Sk.Drag = 7.5f; Sk.DragLate = 0.7f; Sk.Buoy = 0.08f; Sk.Wind = Wind; Sk.GroundZ = Gz;
		Sk.C0 = Kc(TEXT("skirtColor0"), FLinearColor(0.70f, 0.64f, 0.54f)); Sk.C1 = Kc(TEXT("skirtColor1"), FLinearColor(0.64f, 0.59f, 0.51f)); Sk.ColorRand = 0.06f;
		Sk.Alpha = Kn(TEXT("skirtAlpha"), 0.78) * FMath::Clamp(1.4f - H / (300.0f * S), 0.3f, 1.0f); Sk.FadeIn = 0.01f; Sk.FadePow = 1.3f; Sk.Frame0 = 0.05f;
		Fx->Emit(Sk, G + Up * 35.0f, Up, FVector::ZeroVector);
		FE Sh;   // brief condensation / shock shell (humid air): a faint hemisphere racing out at ~Mach 1
		Sh.Kind = UBRBoomFx::KSmokeBig; Sh.Count = 36; Sh.Spread = 1.5f; Sh.Life = 0.06f; Sh.LifeRand = 0.2f; Sh.SpeedMin = 330.0f; Sh.SpeedMax = 360.0f; Sh.Drag = 0.0f;
		Sh.Size0 = 1.2f * S; Sh.Size1 = 2.6f * S; Sh.SizePow = 1.0f; Sh.C0 = Sh.C1 = FLinearColor(0.95f, 0.95f, 0.95f); Sh.Alpha = Kn(TEXT("shockShellAlpha"), 0.14); Sh.FadeIn = 0.1f; Sh.FadePow = 1.0f;
		Fx->Emit(Sh, Pos, Up, FVector::ZeroVector);
	}
	// 3. dust kicked up off the ground as the shock front sweeps outward (delayed by the front's arrival)
	{
		const float Rings[] = {3.5f, 6.0f, 9.5f, 14.0f, 20.0f};
		const FLinearColor Dc = Kc(TEXT("kickColor"), FLinearColor(0.68f, 0.62f, 0.52f));
		for (float Rm : Rings)
		{
			const float R = Rm * S;
			const float Ps = OverpressureKPa(R, TntKg);
			if (R > 35.0f || Ps < Kn(TEXT("kickMinKPa"), 3.0))
			{
				continue;
			}
			const int32 N = 4 + FMath::RoundToInt(R * 1.0f);
			const float Ph = Rng.FRandRange(0.0f, 2.0f * PI);
			const float Arr = ArrivalS(R, TntKg);
			for (int32 I = 0; I < N; ++I)
			{
				const float A = Ph + 2.0f * PI * I / N + Rng.FRandRange(-0.1f, 0.1f);
				const FVector Dh(FMath::Cos(A), FMath::Sin(A), 0.0f);
				const FVector P = G + Dh * (R * 100.0f * Rng.FRandRange(0.9f, 1.1f));
				const float Pz = Fx->GroundZ(P + FVector(0, 0, 300.0f), 800.0f);
				FE D;   // a low, soft puff of dust lifted by the passing front
				D.Kind = UBRBoomFx::KSmokeBig; D.Count = 1; D.Life = Kn(TEXT("kickLifeS"), 1.8); D.LifeRand = 0.5f; D.Spread = 0.25f; D.SpeedMin = 0.5f; D.SpeedMax = 2.5f;
				D.Size0 = 0.3f + 0.03f * R; D.Size1 = 1.2f + 0.08f * R; D.SizePow = 0.35f; D.SizeRand = 0.55f; D.Spin = 0.2f; D.Drag = 2.5f; D.Buoy = 0.06f; D.Wind = Wind; D.GroundZ = Pz > -1e8f ? Pz : Gz;
				D.C0 = D.C1 = Dc; D.ColorRand = 0.08f; D.Alpha = Kn(TEXT("kickAlpha"), 0.32) * FMath::Clamp(Ps / 25.0f, 0.2f, 1.0f); D.FadeIn = 0.08f; D.FadePow = 1.5f; D.Frame0 = 0.1f;
				D.Delay = Arr;
				Fx->Emit(D, FVector(P.X, P.Y, (Pz > -1e8f ? Pz : Gz) + 25.0f), Dh + FVector(0, 0, 0.4f), FVector::ZeroVector);
			}
		}
	}
	// 4. ejecta: soil clods, fine debris streaks, grass bits, white residue specks
	{
		FE Cl;
		Cl.Kind = UBRBoomFx::KChunk; Cl.Count = FMath::RoundToInt(Kn(TEXT("clods"), 90) * S); Cl.Life = 3.5f; Cl.LifeRand = 0.4f; Cl.Spread = 0.95f; Cl.SpeedMin = 5.0f;
		Cl.SpeedMax = 30.0f * FMath::Sqrt(S); Cl.SpeedPow = 1.4f; Cl.Size0 = Cl.Size1 = 0.016f; Cl.SizeRand = 0.8f; Cl.Drag = 0.35f; Cl.Grav = 9.81f; Cl.GroundZ = Gz; Cl.Land = 2; Cl.Stretch = 0.006f;
		Cl.C0 = Kc(TEXT("clodColor"), FLinearColor(0.34f, 0.27f, 0.19f)); Cl.C1 = Cl.C0 * 0.9f; Cl.ColorRand = 0.3f; Cl.Alpha = 0.85f; Cl.FadeIn = 0.0f; Cl.FadePow = 0.2f;
		Fx->Emit(Cl, G + Up * 15.0f, Gn, FVector::ZeroVector);
		FE Fd = Cl;
		Fd.Count = FMath::RoundToInt(Kn(TEXT("streaks"), 170) * S); Fd.SpeedMin = 12.0f; Fd.SpeedMax = 65.0f; Fd.Size0 = Fd.Size1 = 0.008f; Fd.Stretch = 0.01f; Fd.Life = 2.4f; Fd.Spread = 1.2f;
		Fd.C0 = FLinearColor(0.32f, 0.27f, 0.21f); Fd.C1 = FLinearColor(0.28f, 0.24f, 0.19f);
		Fx->Emit(Fd, Pos, Up, FVector::ZeroVector);
		FE Gr = Cl;
		Gr.Count = FMath::RoundToInt(Kn(TEXT("grassBits"), 50) * S); Gr.Size0 = Gr.Size1 = 0.014f; Gr.Drag = 2.5f; Gr.Grav = 3.5f; Gr.Life = 4.5f; Gr.SpeedMin = 4.0f; Gr.SpeedMax = 18.0f;
		Gr.C0 = FLinearColor(0.33f, 0.36f, 0.17f); Gr.C1 = FLinearColor(0.42f, 0.40f, 0.22f);
		Fx->Emit(Gr, G + Up * 10.0f, Up, FVector::ZeroVector);
		FE Wp = Cl;
		Wp.Count = FMath::RoundToInt(60 * S); Wp.Size0 = Wp.Size1 = 0.006f; Wp.SpeedMin = 8.0f; Wp.SpeedMax = 40.0f; Wp.Life = 2.0f; Wp.Drag = 1.2f; Wp.Spread = 1.4f;
		Wp.C0 = Wp.C1 = FLinearColor(0.85f, 0.85f, 0.83f);
		Fx->Emit(Wp, Pos, Up, FVector::ZeroVector);
	}
	// 5. scorch + thrown soil on the ground (if the charge was near it)
	if (H < 250.0f * S)
	{
		Fx->Decal(EBRBoomDecal::Scorch, G, Gn, Kn(TEXT("scorchCm"), 230.0) * S, FMath::Clamp(1.2f - H / (250.0f * S), 0.4f, 1.0f), nullptr, 80.0f);
		for (int32 I = 0; I < 3; ++I)
		{
			const FVector Off = FVector(FMath::FRandRange(-1.0f, 1.0f), FMath::FRandRange(-1.0f, 1.0f), 0.0f) * 120.0f * S;
			Fx->Decal(EBRBoomDecal::Soil, G + Off, Gn, FMath::FRandRange(250.0f, 420.0f) * S, 1.0f, nullptr, 100.0f);
		}
	}
	// 6. audio: boom delayed by the speed of sound, berm / tree-line echoes, debris raining down
	const FVector L = Fx->Listener();
	const float DistM = FVector::Dist(Pos, L) / 100.0f;
	const float Delay = DistM / GBoomSos;
	const float Pitch = FMath::Clamp(1.06f - 0.07f * FMath::Log2(FMath::Max(TntKg, 0.05f) / 0.2f), 0.78f, 1.1f);
	if (TntKg >= Kn(TEXT("bigBoomKg"), 2.0))
	{
		Fx->Play(TEXT("boom_big"), Pos, Kn(TEXT("boomVolume"), 3.4), Pitch * 1.05f, Delay, false);
	}
	else
	{
		const float Nw = 1.0f - BoomSmooth(60.0f, 220.0f, DistM), Fw = BoomSmooth(40.0f, 160.0f, DistM);
		if (Nw > 0.05f) Fx->Play(TEXT("boom_near"), Pos, Kn(TEXT("boomVolume"), 3.4) * 0.94f * Nw, Pitch, Delay, false);
		if (Fw > 0.05f) Fx->Play(TEXT("boom_far"), Pos, Kn(TEXT("boomVolume"), 3.4) * Fw, Pitch, Delay, false);
	}
	Fx->Play(TEXT("debris_rain"), G, 0.9f * FMath::Clamp(S, 0.6f, 1.4f), 1.0f, Delay + 0.35f, true);
	{
		struct FEcho { float Path; FVector P; };
		TArray<FEcho> Ech;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBoomEcho), true);
		for (int32 I = 0; I < 12; ++I)
		{
			const float A = 2.0f * PI * I / 12.0f;
			const FVector D = FVector(FMath::Cos(A), FMath::Sin(A), 0.12f).GetSafeNormal();
			FHitResult Eh;
			if (W->LineTraceSingleByObjectType(Eh, Pos + Up * 200.0f, Pos + Up * 200.0f + D * 60000.0f, FCollisionObjectQueryParams(ECC_WorldStatic), Q) && Eh.Distance > 3000.0f)
			{
				const float Path = (Eh.Distance + FVector::Dist(Eh.ImpactPoint, L)) / 100.0f;
				if (Path - DistM > 40.0f)
				{
					Ech.Add({Path, Eh.ImpactPoint});
				}
			}
		}
		Ech.Sort([](const FEcho& A, const FEcho& B) { return A.Path < B.Path; });
		for (int32 I = 0; I < FMath::Min(3, Ech.Num()); ++I)
		{
			const float G2 = FMath::Clamp(DistM / Ech[I].Path, 0.15f, 0.8f);
			Fx->Play(TEXT("boom_far"), Ech[I].P, Kn(TEXT("echoVolume"), 2.2) * G2, Pitch * 0.97f, Ech[I].Path / GBoomSos, false);
		}
	}
	// 7. the front reaches the player: thump / shake by the incident overpressure there
	{
		const float Ps = OverpressureKPa(DistM, TntKg);
		const float Sc = FMath::Clamp(Ps / Kn(TEXT("shakeKPa"), 2.5), 0.0f, 3.0f);
		if (DistM < 600.0f)
		{
			Fx->Shake(FMath::Max(Sc, 0.06f), ArrivalS(DistM, TntKg));
		}
		UE_LOG(LogBRBoom, Display, TEXT("BRBOOM explosion %.2f kg TNT at %s (%.0f m from the listener): sound %.2f s, front %.2f s, %.2f kPa there -> shake %.2f"), TntKg, *Pos.ToCompactString(),
		       DistM, Delay, ArrivalS(DistM, TntKg), Ps, Sc);
	}
	// 8. blast on the world: destruction (+ the behaviours' OnBlast via the spawn subsystem), the lake, our debris
	if (UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>())
	{
		Ds->ApplyBlast(Pos, TntKg);
	}
	if (UBRWaterSubsystem* Wt = W->GetSubsystem<UBRWaterSubsystem>())
	{
		float Zw = 0.0f;
		if (Wt->GetSurfaceHeight(Pos, Zw) && Pos.Z - Zw < 300.0f * S)
		{
			Wt->AddDisturbance(FVector(Pos.X, Pos.Y, Zw), Kn(TEXT("waterRadiusCm"), 450.0) * S, Kn(TEXT("waterStrength"), 7.0) * S);
		}
		else
		{
			for (int32 Ri = 1; Ri <= 3; ++Ri)
			{
				const float R = Ri * 250.0f * S;
				for (int32 I = 0; I < 8; ++I)
				{
					const FVector P = Pos + FVector(FMath::Cos(I * PI / 4.0f), FMath::Sin(I * PI / 4.0f), 0.0f) * R;
					if (Wt->GetSurfaceHeight(P, Zw) && Pos.Z - Zw < 400.0f * S)
					{
						const float Ps = OverpressureKPa(R / 100.0f, TntKg);
						Wt->AddDisturbance(FVector(P.X, P.Y, Zw), 300.0f * S, FMath::Clamp(Ps / 40.0f, 0.3f, 5.0f));
					}
				}
			}
		}
	}
	const double NowW = W->GetTimeSeconds();
	for (FPiece& P : Pieces)
	{
		UPrimitiveComponent* B = P.Body.Get();
		// pieces born in this very detonation (container shards, stand boards) already carry its push in their launch speed
		if (!B || !B->IsSimulatingPhysics() || NowW - P.Born < 0.05)
		{
			continue;
		}
		const FVector Bp = B->GetComponentLocation();
		const float R = FVector::Dist(Bp, Pos) / 100.0f;
		if (R < 20.0f * S && R > 0.3f)
		{
			const float A = FMath::Square(P.SizeCm / 100.0f) * 2.0f;
			const float Dv = FMath::Min(ImpulsePaS(R, TntKg) * A / FMath::Max(0.01f, B->GetMass()), 40.0f);
			B->AddImpulse(((Bp - Pos).GetSafeNormal() + FVector(0, 0, 0.3f)).GetSafeNormal() * Dv * B->GetMass() * 100.0f);
		}
	}
	UE_LOG(LogBRBoom, Display, TEXT("BRBOOM explosion response %.2f ms, %s"), (FPlatformTime::Seconds() - T0) * 1000.0, *Fx->Stats());
}

// ─── debris bodies ───────────────────────────────────────────────────────────────────────────────────────────────────
UPrimitiveComponent* UBRBoomSubsystem::SpawnPiece(const FPieceSpawn& S)
{
	EnsureAssets();
	UWorld* W = GetWorld();
	if (!W || !DebrisHost || (!S.Mesh && !S.Geo.IsValid()) || S.Xf.ContainsNaN() || S.VelCmS.ContainsNaN())
	{
		return nullptr;
	}
	// budget: pieces stay until it forces them out (smallest / oldest / farthest / out of view first, as a puff)
	const int32 Cap = PieceCap();
	while (Pieces.Num() >= Cap && Pieces.Num() > 0)
	{
		EvictPiece(PickEvictee(), true);
	}
	double Ts = FPlatformTime::Seconds();
	auto Lap = [&Ts, this](int32 K)
	{
		const double N = FPlatformTime::Seconds();
		SpawnAcc[K] += (N - Ts) * 1000.0;
		Ts = N;
	};
	UPrimitiveComponent* Body = nullptr;
	// FLOAT (wave 5): the body used to be a box / sphere around the piece (a melon rind shard or a curved shell resting on its
	// convex side hovered cm above the ground, and whatever lay on it hovered too). With the geometry at hand the body is the
	// piece's own convex hull (CORE's pieces do the same); boom.json debris.hullBody 0 = the old box / sphere (A/B).
	if (S.Geo.IsValid() && Cfg(TEXT("debris.hullBody"), 1.0) > 0.5)
	{
		static TMap<const void*, FKAggregateGeom> HullCache;
		const void* Key = S.Geo.Get();
		FKAggregateGeom* Agg = HullCache.Find(Key);
		if (!Agg)
		{
			TArray<FVector3d> Pts;
			Pts.Reserve(S.Geo->VertexCount());
			for (const int32 Vi : S.Geo->VertexIndicesItr())
			{
				Pts.Add(S.Geo->GetVertex(Vi));
			}
			FKAggregateGeom Built;
			BRDestPipe::MakeHull(Pts, 20, Built, S.Geo->GetBounds());
			if (Built.GetElementCount() > 0 && HullCache.Num() < 4096)
			{
				Agg = &HullCache.Add(Key, MoveTemp(Built));
			}
		}
		if (Agg)
		{
			UDynamicMeshComponent* Hb = NewObject<UDynamicMeshComponent>(DebrisHost, NAME_None, RF_Transient);
			Hb->SetMobility(EComponentMobility::Movable);
			Hb->bUseAsyncCooking = false;
			Hb->bDeferCollisionUpdates = true;
			Hb->bEnableComplexCollision = false;
			Hb->CollisionType = CTF_UseSimpleAsComplex;
			Hb->SetSimpleCollisionShapes(*Agg, false);
			Hb->bDeferCollisionUpdates = false;
			Hb->UpdateCollision(false);   // the few hull points cook synchronously, before the body exists (as CORE's pieces)
			Hb->SetCastShadow(false);
			Hb->bAffectDistanceFieldLighting = false;
			Hb->SetVisibility(false);   // collision only: the visual rides on it
			Body = Hb;
		}
	}
	if (!Body && S.bSphere)
	{
		USphereComponent* Sp = NewObject<USphereComponent>(DebrisHost);
		Sp->SetSphereRadius(FMath::Max(0.4f, static_cast<float>(S.HalfCm.X) * 0.85f));
		Body = Sp;
	}
	else if (!Body)
	{
		UBoxComponent* Bx = NewObject<UBoxComponent>(DebrisHost);
		Bx->SetBoxExtent(S.HalfCm.ComponentMax(FVector(0.25f)));
		Body = Bx;
	}
	SetupDebrisBody(Body, S.Kind == 0 ? PmMelon.Get() : (S.Kind == 1 ? PmPlastic.Get() : PmWood.Get()));
	// CCD must be on BEFORE the physics body exists (setting the flag afterwards never reached Chaos: small pieces at
	// 10-70 m/s tunnelled through the landscape). Every BOOM piece is small and fast.
	const bool bCcd = Cfg(TEXT("debris.ccd"), 1.0) > 0.5;
	Body->BodyInstance.bUseCCD = bCcd;
	Body->SetWorldTransform(FTransform(S.Xf.GetRotation(), S.Xf.GetLocation()));
	Body->RegisterComponent();
	Lap(0);
	UMaterialInterface* Mat = S.Material ? S.Material : (S.Mesh ? S.Mesh->GetMaterial(0) : nullptr);
	UPrimitiveComponent* Vis = nullptr;
	if (S.Mesh)
	{
		UStaticMeshComponent* Sm = NewObject<UStaticMeshComponent>(DebrisHost);
		Sm->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Sm->SetGenerateOverlapEvents(false);
		Sm->SetCanEverAffectNavigation(false);
		Sm->SetCastShadow(S.MassKg > 0.02f);
		Sm->SetMobility(EComponentMobility::Movable);
		Sm->SetStaticMesh(S.Mesh);
		Sm->SetupAttachment(Body);
		Sm->SetRelativeScale3D(FVector(S.MeshScale));
		Sm->RegisterComponent();
		Vis = Sm;
	}
	else
	{
		// the piece's own geometry as the visual (melon shells): no static-mesh build; cached static draw path
		UDynamicMeshComponent* D = NewObject<UDynamicMeshComponent>(DebrisHost, NAME_None, RF_Transient);
		D->SetMobility(EComponentMobility::Movable);
		D->bDeferCollisionUpdates = true;   // render only: never cook anything
		D->bEnableComplexCollision = false;
		D->CollisionType = CTF_UseSimpleAsComplex;
		D->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		D->SetGenerateOverlapEvents(false);
		D->SetCanEverAffectNavigation(false);
		UE::Geometry::FDynamicMesh3 Copy(*S.Geo);
		D->SetMesh(MoveTemp(Copy));
		D->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
		if (S.Kind == 0)
		{
			D->ConfigureMaterialSet({Mat, Mat});   // torn / cut faces carry material id 1 (melon flesh layer)
		}
		else
		{
			D->ConfigureMaterialSet({Mat});
		}
		D->SetCastShadow(S.MassKg > 0.02f);
		UBRDestructionSubsystem::SetupDrawPath(D, false);
		D->SetupAttachment(Body);
		D->RegisterComponent();
		Vis = D;
		SpawnTris += S.Geo->TriangleCount();
	}
	Lap(1);
	Body->SetSimulatePhysics(true);
	Body->SetMassOverrideInKg(NAME_None, FMath::Max(S.MassKg, 0.002f), true);
	Body->SetLinearDamping(S.Kind == 1 ? 1.2f : (S.Kind == 0 ? 0.15f : 0.1f));
	Body->SetAngularDamping(S.Kind == 0 ? 0.9f : 0.3f);
	Body->SetUseCCD(bCcd);
	Body->SetPhysicsLinearVelocity(S.VelCmS);
	Body->SetPhysicsAngularVelocityInDegrees(S.AngVelDeg);
	FPiece P;
	P.Body = Body;
	P.Vis = Vis;
	P.Born = W->GetTimeSeconds();
	P.BornZ = static_cast<float>(S.Xf.GetLocation().Z);
	P.LastV = S.VelCmS;
	P.SizeCm = static_cast<float>(S.HalfCm.GetMax()) * 2.0f;
	P.RelDensity = S.RelDensity;
	P.MassKg = S.MassKg;
	P.Kind = S.Kind;
	Pieces.Add(P);
	Lap(2);
	// hittable and breakable again: the destruction subsystem promotes it on its first damaging hit / blast
	if (S.Geo.IsValid())
	{
		if (UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>())
		{
			FBRFragmentDesc D;
			D.MatId = S.MatId;
			D.Arch = MatDef(S.MatId, S.Kind == 0 ? EBRDestMat::Soft : (S.Kind == 1 ? EBRDestMat::Plastic : EBRDestMat::Wood)).Archetype;
			D.Materials = {Mat};
			D.InteriorSlot = INDEX_NONE;   // cut faces: the material's interior (fresh pine / HDPE)
			if (S.Kind == 0 && Mat && Cfg(TEXT("fruit.cutFacesMelonMaterial"), 1.0) > 0.5)
			{
				// melon cut faces render with the melon material itself: MATS' pulp ops paint every face they cut in the
				// interior slot with the flesh layer (UV2 / colour), so it shows the real flesh texture (deep red, seeds, wet)
				// instead of the generic interior colour. Slot 0 cannot be used: pulp could not tell cut faces from skin.
				D.Materials = {Mat, Mat};
				D.InteriorSlot = 1;
			}
			D.MassKg = FMath::Max(S.MassKg, 0.002f);
			D.bShell = false;              // the meshes model their walls (rind + flesh, shard thickness) as closed solids
			D.Depth = 1;
			D.bFx = false;                 // the promoting hit / blast has its own FX
			if (S.RegisterDelayS > 0.0f)
			{
				TWeakObjectPtr<UPrimitiveComponent> WeakBody(Body);
				TWeakObjectPtr<UBRDestructionSubsystem> WeakDs(Ds);
				TWeakObjectPtr<UBRBoomSubsystem> Self(this);
				const FGeoRef Geo = S.Geo;
				Schedule(S.RegisterDelayS, [WeakBody, WeakDs, Self, Geo, D]()
				{
					UPrimitiveComponent* B = WeakBody.Get();
					UBRDestructionSubsystem* Dd = WeakDs.Get();
					if (B && Dd && Self.IsValid() && !B->IsBeingDestroyed())
					{
						Dd->RegisterFragment(B, Geo, D);
						++Self->Registered;
					}
				});
			}
			else
			{
				Ds->RegisterFragment(Body, S.Geo, D);
				++Registered;
			}
		}
	}
	Lap(3);
	return Body;
}

int32 UBRBoomSubsystem::PickEvictee() const
{
	// smallest / oldest / farthest / out of view first (boom.json debris.evict.*)
	const UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	FVector Cam = FVector::ZeroVector;
	if (const APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr)
	{
		if (Pc->PlayerCameraManager)
		{
			Cam = Pc->PlayerCameraManager->GetCameraLocation();
		}
	}
	const float SizeRef = static_cast<float>(Cfg(TEXT("debris.evict.sizeCm"), 25.0));
	const float AgeRef = static_cast<float>(Cfg(TEXT("debris.evict.ageS"), 180.0));
	const float DistRef = static_cast<float>(Cfg(TEXT("debris.evict.distCm"), 6000.0));
	const float ViewW = static_cast<float>(Cfg(TEXT("debris.evict.outOfView"), 1.0));
	int32 Best = 0;
	float BestS = -1e9f;
	for (int32 I = 0; I < Pieces.Num(); ++I)
	{
		const FPiece& P = Pieces[I];
		const UPrimitiveComponent* B = P.Body.Get();
		if (!B)
		{
			return I;
		}
		const UPrimitiveComponent* V = P.Vis.Get();
		const float Small = 1.0f - FMath::Clamp(P.SizeCm / FMath::Max(1.0f, SizeRef), 0.0f, 1.0f);
		const float Old = FMath::Clamp(static_cast<float>(Now - P.Born) / FMath::Max(1.0f, AgeRef), 0.0f, 1.0f);
		const float Far = FMath::Clamp(static_cast<float>(FVector::Dist(B->GetComponentLocation(), Cam)) / FMath::Max(1.0f, DistRef), 0.0f, 1.0f);
		const float Hidden = (V && !V->WasRecentlyRendered(0.5f)) ? 1.0f : 0.0f;
		const float Sc = Small + Old + Far + ViewW * Hidden;
		if (Sc > BestS)
		{
			BestS = Sc;
			Best = I;
		}
	}
	return Best;
}

void UBRBoomSubsystem::Puff(const FVector& Pos, uint8 Kind, float SizeCm)
{
	// what a piece turns into when it is dusted / evicted: juice + pulp, plastic crumbs or splinters, a little dust
	if (!Fx)
	{
		return;
	}
	const float Gz = Fx->GroundZ(Pos + FVector(0, 0, 30.0f), 300.0f);
	const int32 N = FMath::Clamp(FMath::RoundToInt(SizeCm * 0.6f), 2, 10);
	if (Kind == 0)
	{
		UBRBoomFx::FEmit D;
		D.Kind = UBRBoomFx::KChunk; D.Count = N * 2; D.Life = 1.4f; D.Spread = 1.2f; D.SpeedMin = 0.3f; D.SpeedMax = 1.5f; D.Size0 = D.Size1 = 0.006f; D.SizeRand = 0.5f;
		D.Drag = 0.6f; D.Grav = 9.81f; D.GroundZ = Gz; D.Land = 2; D.FadeIn = 0.0f; D.FadePow = 0.3f;
		D.C0 = D.C1 = CfgColor(TEXT("fruit.fleshColor"), FLinearColor(0.80f, 0.13f, 0.16f));
		Fx->Emit(D, Pos, FVector::UpVector, FVector::ZeroVector);
		D.Count = N; D.Land = 1; D.Size0 = D.Size1 = 0.004f; D.C0 = D.C1 = CfgColor(TEXT("fruit.juiceColor"), FLinearColor(0.42f, 0.025f, 0.035f));
		Fx->Emit(D, Pos, FVector::UpVector, FVector::ZeroVector);
		return;
	}
	if (UBRFxSubsystem* WFx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		WFx->SpawnDebrisParticles(Kind == 1 ? GJarPlastic : GPine, static_cast<uint8>(Kind == 1 ? EBRDestMat::Plastic : EBRDestMat::Wood), Pos, FVector(0, 0, 120.0f),
		                          FMath::Clamp(SizeCm * 0.25f, 0.4f, 3.0f), N);
	}
	UBRBoomFx::FEmit Du;
	Du.Kind = UBRBoomFx::KSmoke; Du.Count = 2; Du.Life = 1.2f; Du.Spread = 1.0f; Du.SpeedMin = 0.1f; Du.SpeedMax = 0.6f;
	Du.Size0 = 0.02f + 0.004f * SizeCm; Du.Size1 = 0.1f + 0.012f * SizeCm; Du.Drag = 3.0f; Du.Buoy = 0.05f; Du.GroundZ = Gz; Du.Alpha = 0.3f;
	Du.C0 = Du.C1 = Kind == 1 ? FLinearColor(0.75f, 0.75f, 0.73f) : FLinearColor(0.62f, 0.52f, 0.38f);
	Fx->Emit(Du, Pos, FVector::UpVector, FVector::ZeroVector);
}

void UBRBoomSubsystem::EvictPiece(int32 Index, bool bFx)
{
	if (!Pieces.IsValidIndex(Index))
	{
		return;
	}
	const FPiece P = Pieces[Index];
	Pieces.RemoveAtSwap(Index);
	UPrimitiveComponent* B = P.Body.Get();
	if (bFx && B)
	{
		Puff(B->GetComponentLocation(), P.Kind, P.SizeCm);
	}
	if (B)
	{
		if (UBRDestructionSubsystem* Ds = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			Ds->QueueWake(B->Bounds.GetBox(), 4.f);   // FLOAT: whatever rests on this piece must not hang where it was
		}
	}
	if (B) B->DestroyComponent();
	if (UPrimitiveComponent* V = P.Vis.Get()) V->DestroyComponent();
	++Evicted;
}

void UBRBoomSubsystem::OnFragmentReplaced(UPrimitiveComponent* Old, UPrimitiveComponent* New)
{
	if (!Old)
	{
		return;
	}
	UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	const int32 I = Pieces.IndexOfByPredicate([Old](const FPiece& P) { return P.Body.Get(true) == Old; });
	if (I == INDEX_NONE)
	{
		// one of ours promoted earlier and replaced again (hibernation / re-promotion): keep following it
		for (FFollower& F : Followers)
		{
			if (F.Comp.Get(true) == Old)
			{
				F.Comp = New;
			}
		}
		return;
	}
	const FPiece P = Pieces[I];
	Pieces.RemoveAtSwap(I);
	if (UPrimitiveComponent* V = P.Vis.Get())
	{
		V->DestroyComponent();   // the visual rode on the body; the promoted piece renders itself
	}
	const FVector Pos = New ? New->GetComponentLocation() : Old->GetComponentLocation();
	UE_LOG(LogBRBoom, Display, TEXT("BRBOOM fragment %s (kind %d, %.1f cm, %.3f kg) -> %s"), *Old->GetName(), P.Kind, P.SizeCm, P.MassKg,
	       New ? *FString::Printf(TEXT("promoted %s (%s)"), *New->GetName(), New->GetOwner() ? *New->GetOwner()->GetName() : TEXT("?")) : TEXT("dust"));
	if (New)
	{
		++Promoted;
		FFollower F;
		F.Comp = New;
		F.Until = Now + Cfg(TEXT("debris.followS"), 20.0);
		F.LeakUntil = P.Kind == 0 ? Now + Cfg(TEXT("fruit.pieceLeakS"), 6.0) : 0.0;
		F.LastV = New->IsSimulatingPhysics() ? New->GetPhysicsLinearVelocity() : FVector::ZeroVector;
		F.SizeCm = P.SizeCm;
		F.Kind = P.Kind;
		Followers.Add(F);
		if (P.Kind == 0 && Fx)
		{
			// juice: a cut melon piece sprays and then bleeds from the fresh wound (the impact FX come from destruction)
			const float K = FMath::Clamp(P.MassKg * static_cast<float>(Cfg(TEXT("fruit.pieceSprayPerKg"), 0.6)), 0.05f, 0.5f);
			MelonSpray(Pos, FVector::UpVector, K, 1, Fx->GroundZ(Pos + FVector(0, 0, 30.0f), 300.0f), nullptr);
		}
	}
	else
	{
		// pulverized / evicted by the destruction budget: juice / crumbs at its place, never a silent vanish (the body is
		// CORE's to remove)
		++Dusted;
		Puff(Pos, P.Kind, P.SizeCm);
	}
}

void UBRBoomSubsystem::UpdateFollowers(float Dt)
{
	UWorld* W = GetWorld();
	const double Now = W->GetTimeSeconds();
	for (int32 I = Followers.Num() - 1; I >= 0; --I)
	{
		FFollower& F = Followers[I];
		UPrimitiveComponent* C = F.Comp.Get();
		if (!C || Now > F.Until)
		{
			Followers.RemoveAtSwap(I);
			continue;
		}
		const FVector Pos = C->GetComponentLocation();
		// juice running out of a cut fruit piece
		if (F.Kind == 0 && Now < F.LeakUntil && Fx && FMath::FRand() < Dt * 12.0f)
		{
			UBRBoomFx::FEmit D;
			D.Kind = UBRBoomFx::KChunk; D.Count = 1; D.Life = 1.5f; D.Spread = 0.3f; D.SpeedMin = 0.05f; D.SpeedMax = 0.4f; D.Size0 = D.Size1 = 0.004f; D.SizeRand = 0.3f;
			D.Grav = 9.81f; D.Drag = 0.2f; D.Stretch = 0.02f; D.Land = 1; D.GroundZ = Fx->GroundZ(Pos + FVector(0, 0, 30.0f), 300.0f);
			D.C0 = D.C1 = CfgColor(TEXT("fruit.juiceColor"), FLinearColor(0.42f, 0.025f, 0.035f)) * 0.9f; D.FadeIn = 0.0f; D.FadePow = 0.2f;
			Fx->Emit(D, Pos - FVector(0, 0, F.SizeCm * 0.3f), FVector(0, 0, -1), FVector::ZeroVector);
		}
		if (!C->IsSimulatingPhysics())
		{
			continue;
		}
		// a wet splat where a fruit piece lands (the contact sound comes from the destruction subsystem)
		const FVector V = C->GetPhysicsLinearVelocity();
		if (F.Kind == 0 && F.LastV.Z < -250.0f && V.Z > F.LastV.Z + 220.0f && Fx && F.SizeCm > 4.0f && FMath::FRand() < 0.5f)
		{
			Fx->Decal(EBRBoomDecal::Juice, Pos, FVector::UpVector, FMath::Clamp(F.SizeCm * 2.5f, 10.0f, 40.0f), 0.8f);
		}
		F.LastV = V;
	}
}

void UBRBoomSubsystem::UpdatePieces(float Dt)
{
	LandClock += Dt;
	if (LandClock > 1.0f)
	{
		LandClock = 0.0f;
		LandSoundsThisSec = 0;
	}
	// budget shrank (governor at the Medium floor / knob edited): thin out a few per frame, as puffs
	{
		const int32 Cap = PieceCap();
		for (int32 K = 0; K < 4 && Pieces.Num() > Cap; ++K)
		{
			EvictPiece(PickEvictee(), true);
		}
	}
	UBRFxSubsystem* WFx = GetWorld()->GetSubsystem<UBRFxSubsystem>();
	for (int32 I = Pieces.Num() - 1; I >= 0; --I)
	{
		FPiece& P = Pieces[I];
		UPrimitiveComponent* B = P.Body.Get();
		if (!B || B->GetComponentLocation().Z < -100000.0f || B->GetComponentLocation().Z < P.BornZ - Cfg(TEXT("debris.fallThroughCm"), 2500.0))
		{
			Lost += B ? 1 : 0;
			// gone without a replacement notice, or tunnelled through the ground (far below where it was born, out of
			// sight): drop the visual with it
			if (B) B->DestroyComponent();
			if (UPrimitiveComponent* V = P.Vis.Get()) V->DestroyComponent();
			Pieces.RemoveAtSwap(I);
			continue;
		}
		if (!B->IsSimulatingPhysics())
		{
			continue;
		}
		const FVector V = B->GetPhysicsLinearVelocity();
		// impact: a sudden loss of downward speed -> wet splat (fruit) / knock
		if (P.LastV.Z < -250.0f && V.Z > P.LastV.Z + 220.0f && LandSoundsThisSec < 10 && Fx)
		{
			const FVector Pos = B->GetComponentLocation();
			const float Vol = FMath::Clamp(-P.LastV.Z / 900.0f, 0.15f, 1.0f) * FMath::Clamp(P.SizeCm / 10.0f, 0.3f, 1.2f);
			const float Delay = FVector::Dist(Pos, Fx->Listener()) / 100.0f / GBoomSos;
			if (P.Kind == 0)
			{
				Fx->Play(TEXT("splat_land"), Pos, Vol, FMath::FRandRange(0.9f, 1.15f), Delay, true);
				if (P.SizeCm > 4.0f && Rng.FRand() < 0.35f)
				{
					Fx->Decal(EBRBoomDecal::Juice, Pos, FVector::UpVector, FMath::Clamp(P.SizeCm * 2.5f, 10.0f, 40.0f), 0.8f);
				}
			}
			else if (WFx)
			{
				WFx->Play3D(TEXT("dirt_thud"), Pos, Vol * 0.5f, P.Kind == 1 ? 1.5f : 1.1f, Delay, true);
			}
			++LandSoundsThisSec;
		}
		P.LastV = V;
	}
}

void UBRBoomSubsystem::UpdateFloaters()
{
	UBRWaterSubsystem* Wt = GetWorld()->GetSubsystem<UBRWaterSubsystem>();
	if (!Wt)
	{
		return;
	}
	for (FPiece& P : Pieces)
	{
		UPrimitiveComponent* B = P.Body.Get();
		if (P.bFloater || !B)
		{
			continue;
		}
		float Zw = 0.0f;
		const FVector Pos = B->GetComponentLocation();
		if (Wt->GetSurfaceHeight(Pos, Zw) && Pos.Z < Zw + 60.0f)
		{
			Wt->RegisterFloater(B, P.RelDensity);
			P.bFloater = true;
		}
	}
}

// ─── tick ────────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBoomSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	++Frames;
	if (WatchUntil > 0.0)
	{
		// the frame that ran the burst shows up in the NEXT tick's DeltaTime: watch the second after it
		WatchMaxDt = FMath::Max(WatchMaxDt, DeltaTime);
		++WatchFrames;
		if (W->GetTimeSeconds() > WatchUntil)
		{
			UE_LOG(LogBRBoom, Display, TEXT("BRBOOM burst frames (%s): max frame %.1f ms over %d frames, %d pieces live"), *WatchWhat, WatchMaxDt * 1000.0f, WatchFrames, Pieces.Num());
			WatchUntil = 0.0;
		}
	}
	if (Frames % 60 == 0)
	{
		ApplyMelonLook();   // boom.json hot reload of look.melon
	}
	if (Frames == 30)
	{
		// materials, debris meshes, FX host, decal material, sounds: loaded before the first shot
		EnsureAssets();
		if (Fx) Fx->Preload();
	}
	const double Now = W->GetTimeSeconds();
	for (int32 I = 0; I < Pending.Num();)
	{
		if (Pending[I].Key <= Now)
		{
			TFunction<void()> Fn = MoveTemp(Pending[I].Value);
			Pending.RemoveAt(I);
			Fn();
		}
		else
		{
			++I;
		}
	}
	// budgeted spawns queued by earlier frames (bursts), advanced along their flight
	SpawnedThisFrame = 0;
	SpawnedTrisThisFrame = 0;
	if (SpawnQueue.Num() > 0)
	{
		const int32 Budget = FMath::Max(1, static_cast<int32>(Cfg(TEXT("debris.spawnPerFrame"), 14)));
		const int32 TriBudget = FMath::Max(500, static_cast<int32>(Cfg(TEXT("debris.spawnTrisPerFrame"), 4500)));
		int32 N = 0;
		while (SpawnQueue.Num() > 0 && N < Budget && (N == 0 || SpawnedTrisThisFrame + VisTris(SpawnQueue[0].Value) <= TriBudget))
		{
			FPieceSpawn S = SpawnQueue[0].Value;
			SpawnedTrisThisFrame += VisTris(S);
			const float Dt = FMath::Clamp(static_cast<float>(Now - SpawnQueue[0].Key), 0.0f, 0.25f);
			SpawnQueue.RemoveAt(0);
			// advance along the flight it would have had, but never through the ground / a wall (a piece placed under the
			// landscape falls forever)
			const FVector P0 = S.Xf.GetLocation();
			const FVector P1 = P0 + S.VelCmS * Dt + FVector(0, 0, -490.5f * Dt * Dt);
			FHitResult Gh;
			FCollisionQueryParams Gq(SCENE_QUERY_STAT(BRBoomQueue), false);
			if (!W->LineTraceSingleByObjectType(Gh, P0, P1 + (P1 - P0).GetSafeNormal() * static_cast<float>(S.HalfCm.GetMax()), FCollisionObjectQueryParams(ECC_WorldStatic), Gq))
			{
				S.Xf.SetLocation(P1);
				S.VelCmS += FVector(0, 0, -981.0f * Dt);
			}
			SpawnPiece(S);
			++N;
		}
		SpawnedThisFrame = N;
	}
	UpdateTearJobs();
	UpdatePieces(DeltaTime);
	UpdateFollowers(DeltaTime);
	FloaterClock += DeltaTime;
	if (FloaterClock > 0.25f)
	{
		FloaterClock = 0.0f;
		UpdateFloaters();
	}
	if (Fx)
	{
		Fx->Tick(DeltaTime);
	}
	if (bTest)
	{
		if (!bTestStarted)
		{
			const UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
			if (Sp && Sp->IsWorldReady() && Frames > 90)
			{
				bTestStarted = true;
				StartTest();
			}
		}
		else
		{
			UpdateTest();
		}
	}
}

// ─── tests ───────────────────────────────────────────────────────────────────────────────────────────────────────────
FVector UBRBoomSubsystem::BenchEye() const
{
	FVector P(-120.0f, 0.0f, 100.0f);
	if (UWorld* W = GetWorld())
	{
		for (TActorIterator<APlayerStart> It(W); It; ++It)
		{
			P = It->GetActorLocation();
			if (It->GetName().Contains(TEXT("Bench")) || It->PlayerStartTag == FName("Bench"))
			{
				break;
			}
		}
	}
	const float G = Fx ? Fx->GroundZ(P + FVector(0, 0, 200.0f), 3000.0f) : -1e9f;
	return FVector(P.X, P.Y, (G > -1e8f ? G : P.Z - 90.0f) + 162.0f);
}

AActor* UBRBoomSubsystem::FindTarget(const FString& SpawnId, const FVector& Near) const
{
	AActor* Best = nullptr;
	float Bd = 1e12f;
	const FName Tag(*FString::Printf(TEXT("BRSpawn=%s"), *SpawnId));
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (IsValid(*It) && It->ActorHasTag(Tag) && !It->IsHidden())
		{
			const float D = FVector::DistSquared2D(It->GetActorLocation(), Near);
			if (D < Bd)
			{
				Bd = D; Best = *It;
			}
		}
	}
	return Best;
}

void UBRBoomSubsystem::TestShot(FName GunId, const FVector& From, const FVector& Aim)
{
	UWorld* W = GetWorld();
	UBallisticsSubsystem* Bs = W && W->GetGameInstance() ? W->GetGameInstance()->GetSubsystem<UBallisticsSubsystem>() : nullptr;
	FBallisticGunInfo Gun;
	FBallisticCaliberInfo Cal;
	if (!Bs || !UBallisticsSubsystem::FindGun(GunId, Gun) || !UBallisticsSubsystem::FindCaliber(Gun.CaliberId, Cal))
	{
		UE_LOG(LogBRBoom, Warning, TEXT("BRBOOM test shot: unknown gun %s"), *GunId.ToString());
		return;
	}
	const FVector Dir = (Aim - From).GetSafeNormal();
	const float Dist = FVector::Dist(Aim, From) / 100.0f;
	FBallisticEnvironment Env;
	if (UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>())
	{
		Env = Sh->Env;
	}
	TArray<FBallisticDopeRow> Rows;
	float V = Gun.MuzzleVelocityMs, E = 0.5f * Cal.MassKg * V * V;
	if (Bs->GunDopeTable(GunId, Env, {FMath::Max(1.0, static_cast<double>(Dist))}, Rows) && Rows.Num() > 0)
	{
		V = Rows[0].VelocityMs;
		E = Rows[0].EnergyJ;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBoomTestShot), true);
	if (APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
	FVector Start = From;
	float Speed = V, Energy = E;
	for (int32 Seg = 0; Seg < 4; ++Seg)
	{
		FHitResult Hit;
		if (!W->LineTraceSingleByChannel(Hit, Start, Start + Dir * 100000.0f, ECC_Visibility, Q))
		{
			break;
		}
		FBRDestHit B;
		B.PointCm = Hit.ImpactPoint;
		B.Normal = Hit.ImpactNormal;
		B.Dir = Dir;
		B.SpeedMs = Speed;
		B.MassKg = Cal.MassKg;
		B.DiameterM = Cal.DiameterM;
		B.EnergyJ = Energy;
		const float D = FVector::Dist(Hit.ImpactPoint, From) / 100.0f;
		// the real shot pipeline's order: behaviours (targets) first, then generic destruction (BOOM's pieces are fragments)
		FBRHitResponse R = Sp ? Sp->DispatchBulletHit(Hit, B, D) : FBRHitResponse();
		bool bDest = false;
		if (!R.bHandled)
		{
			if (UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>())
			{
				R = Ds->ApplyBulletHit(Hit, B, D);
				bDest = true;
			}
		}
		UE_LOG(LogBRBoom, Display, TEXT("BRBOOM test shot %s -> %s/%s (%.1f m, %.0f m/s)%s: handled %d perforated %d exit %.0f m/s"), *GunId.ToString(), Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("?"),
		       Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("?"), D, Speed, bDest ? TEXT(" [destruction]") : TEXT(""), R.bHandled, R.bPerforated, R.ExitSpeedMs);
		if (!R.bHandled)
		{
			if (UBRFxSubsystem* WFx = W->GetSubsystem<UBRFxSubsystem>())
			{
				WFx->Impact(UBRFxSubsystem::ClassifyHit(Hit), Hit.ImpactPoint, Hit.ImpactNormal, Dir, D, Energy);
			}
		}
		if (!R.bPerforated)
		{
			break;
		}
		if (Hit.GetActor() == DebrisHost)
		{
			Q.AddIgnoredComponent(Hit.GetComponent());   // one piece, not every piece on the host
		}
		else
		{
			Q.AddIgnoredActor(Hit.GetActor());
		}
		Start = R.ExitPointCm;
		Speed = R.ExitSpeedMs;
		Energy = 0.5f * Cal.MassKg * Speed * Speed;
	}
}

void UBRBoomSubsystem::TestCamera(const FVector& Pos, const FVector& LookAt, float FovDeg)
{
	UWorld* W = GetWorld();
	if (!TestCam)
	{
		FActorSpawnParameters P;
		P.ObjectFlags = RF_Transient;
		TestCam = W->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform(Pos), P);
	}
	if (!TestCam)
	{
		return;
	}
	TestCam->SetActorLocationAndRotation(Pos, (LookAt - Pos).Rotation());
	TestCam->GetCameraComponent()->SetFieldOfView(FovDeg);
	TestCam->GetCameraComponent()->SetConstraintAspectRatio(false);
	if (APlayerController* Pc = W->GetFirstPlayerController())
	{
		Pc->SetViewTarget(TestCam);
		if (Pc->MyHUD)
		{
			Pc->MyHUD->bShowHUD = false;
		}
	}
}

void UBRBoomSubsystem::TestStill(const FString& Name)
{
	FScreenshotRequest::RequestScreenshot(TestOut + Name + TEXT(".png"), false, false);
	UE_LOG(LogBRBoom, Display, TEXT("BRBOOM still %s t=%.3f | %s"), *Name, GetWorld()->GetTimeSeconds(), Fx ? *Fx->Stats() : TEXT(""));
}

void UBRBoomSubsystem::StartTest()
{
	TestSteps.Reset();
	TestStep = 0;
	TestFrame = 0;
	int32 F = 30;
	auto At = [this](int32 Fr, TFunction<void()> Fn) { FStep S; S.Frame = Fr; S.Fn = MoveTemp(Fn); TestSteps.Add(MoveTemp(S)); };
	auto Still = [this, At](int32 Fr, const FString& N) { At(Fr, [this, N]() { TestStill(N); }); };
	const FVector Eye = BenchEye();
	At(1, [this]()
	{
		if (APlayerController* Pc = GetWorld()->GetFirstPlayerController())
		{
			Pc->ConsoleCommand(TEXT("DisableAllScreenMessages"));
			Pc->ConsoleCommand(TEXT("r.MotionBlurQuality 0"));
		}
		UE_LOG(LogBRBoom, Display, TEXT("%s"), *Describe());
	});
	// target lookup by spawnable id + the layout spot (Config/BRData/Layout/boom.json); aim point = centre of the bounds
	auto Pos = [this](const TCHAR* Id, float Xm, float Ym)
	{
		const AActor* A = FindTarget(Id, FVector(Xm * 100.0f, Ym * 100.0f, 0.0f));
		if (!A)
		{
			return FVector(Xm * 100.0f, Ym * 100.0f, 100.0f);
		}
		FVector O, Ext;
		A->GetActorBounds(true, O, Ext);
		return O;
	};
	const bool bMelons = TestSuite == TEXT("full") || TestSuite == TEXT("melon");
	const bool bBooms = TestSuite == TEXT("full") || TestSuite == TEXT("boom");
	At(F, [=, this]() { TestCamera(Eye, Eye + FVector(5000.0f, 900.0f, -150.0f), 70.0f); });
	Still(F += 40, TEXT("00_bench_overview"));
	At(F += 2, [=, this]() { TestCamera(Eye, Eye + FVector(15000.0f, 3000.0f, -150.0f), 18.0f); });
	Still(F += 40, TEXT("00_bench_zoom_100_150m"));
	// a melon shot by each gun, seen up close from the side: frames at 0, 33 ms, 100 ms, 300 ms, 1 s, 3 s
	struct FCase { float X, Y; const TCHAR* Gun; const TCHAR* Tag; };
	const FCase Cases[] = {{15.0f, 4.6f, TEXT("p17"), TEXT("m15_p17")}, {25.0f, 6.8f, TEXT("ar15"), TEXT("m25_ar15")}, {50.0f, 11.0f, TEXT("m700"), TEXT("m50_m700")}, {105.0f, 30.0f, TEXT("m82"), TEXT("m105_m82")}};
	if (bMelons)
	{
		for (const FCase& C : Cases)
		{
			const float X = C.X, Y = C.Y;
			const FString Tag = C.Tag;
			const FName Gun = C.Gun;
			At(F += 5, [=, this]()
			{
				const FVector P = Pos(TEXT("watermelon"), X, Y);
				const FVector Side = FVector::CrossProduct((P - Eye).GetSafeNormal2D(), FVector::UpVector);
				TestCamera(P - (P - Eye).GetSafeNormal2D() * 170.0f + Side * 190.0f + FVector(0, 0, 45.0f), P, 50.0f);
			});
			Still(F += 45, Tag + TEXT("_a_before"));
			At(F += 1, [=, this]() { TestShot(Gun, Eye - FVector(0, 0, 4.0f), Pos(TEXT("watermelon"), X, Y)); TestStill(Tag + TEXT("_b_0ms")); });
			Still(F += 2, Tag + TEXT("_c_33ms"));
			Still(F += 4, Tag + TEXT("_d_100ms"));
			Still(F += 12, Tag + TEXT("_e_300ms"));
			Still(F += 42, Tag + TEXT("_f_1s"));
			Still(F += 120, Tag + TEXT("_g_3s"));
			if (Gun == FName("p17"))
			{
				// the exit side up close: blowout, cracks, juice running
				At(F += 2, [=, this]()
				{
					const FVector P = Pos(TEXT("watermelon"), X, Y);
					const FVector Fw = (P - Eye).GetSafeNormal2D();
					const FVector Side = FVector::CrossProduct(Fw, FVector::UpVector);
					TestCamera(P + Fw * 75.0f - Side * 35.0f + FVector(0, 0, 18.0f), P, 45.0f);
				});
				Still(F += 20, Tag + TEXT("_g2_exitside"));
				At(F += 2, [=, this]()
				{
					const FVector P = Pos(TEXT("watermelon"), X, Y);
					const FVector Fw = (P - Eye).GetSafeNormal2D();
					const FVector Side = FVector::CrossProduct(Fw, FVector::UpVector);
					TestCamera(P - Fw * 75.0f + Side * 30.0f + FVector(0, 0, 12.0f), P, 45.0f);
				});
				Still(F += 20, Tag + TEXT("_g3_entryside"));
				At(F += 2, [=, this]()
				{
					const FVector P = Pos(TEXT("watermelon"), X, Y);
					const FVector Side = FVector::CrossProduct((P - Eye).GetSafeNormal2D(), FVector::UpVector);
					TestCamera(P - (P - Eye).GetSafeNormal2D() * 170.0f + Side * 190.0f + FVector(0, 0, 45.0f), P, 50.0f);
				});
				// two more pistol hits: accumulated damage
				At(F += 2, [=, this]() { TestShot(Gun, Eye - FVector(0, 0, 4.0f), Pos(TEXT("watermelon"), X, Y) + FVector(0, 4.0f, 3.0f)); });
				At(F += 60, [=, this]() { TestShot(Gun, Eye - FVector(0, 0, 4.0f), Pos(TEXT("watermelon"), X, Y) + FVector(0, -5.0f, -2.0f)); });
				Still(F += 8, Tag + TEXT("_h_3rd_100ms"));
				Still(F += 90, Tag + TEXT("_i_3rd_1.5s"));
			}
		}
		// from the bench through a narrow (scope-like) view: the 197 m melon
		At(F += 5, [=, this]() { TestCamera(Eye, Pos(TEXT("watermelon"), 197.0f, 28.5f), 2.5f); });
		Still(F += 40, TEXT("m197_scope_a_before"));
		At(F += 1, [=, this]() { TestShot(FName("m700"), Eye - FVector(0, 0, 4.0f), Pos(TEXT("watermelon"), 197.0f, 28.5f)); });
		Still(F += 9, TEXT("m197_scope_b_150ms"));
		Still(F += 30, TEXT("m197_scope_c_650ms"));
	}
	if (bBooms)
	{
		// 9 mm into the 0.5 lb jar at 100 m: no detonation
		At(F += 5, [=, this]()
		{
			const FVector P = Pos(TEXT("bet_0_5lb"), 100.0f, 24.5f);
			const FVector Side = FVector::CrossProduct((P - Eye).GetSafeNormal2D(), FVector::UpVector);
			TestCamera(P - (P - Eye).GetSafeNormal2D() * 90.0f + Side * 110.0f + FVector(0, 0, 25.0f), P, 45.0f);
		});
		Still(F += 45, TEXT("c100_p17_a_before"));
		At(F += 1, [=, this]() { TestShot(FName("p17"), Eye - FVector(0, 0, 4.0f), Pos(TEXT("bet_0_5lb"), 100.0f, 24.5f)); });
		Still(F += 6, TEXT("c100_p17_b_100ms"));
		Still(F += 60, TEXT("c100_p17_c_1s"));
		// the same jar with the 5.56: detonation from 18 m to the side; 0 / 50 / 150 / 500 ms, 2 s, 5 s
		At(F += 30, [=, this]()
		{
			const FVector P = Pos(TEXT("bet_0_5lb"), 100.0f, 24.5f);
			const FVector Side = FVector::CrossProduct((P - Eye).GetSafeNormal2D(), FVector::UpVector);
			TestCamera(P - (P - Eye).GetSafeNormal2D() * 900.0f + Side * 1500.0f + FVector(0, 0, 120.0f), P + FVector(0, 0, 150.0f), 55.0f);
		});
		Still(F += 40, TEXT("c100_ar15_a_before"));
		At(F += 1, [=, this]() { TestShot(FName("ar15"), Eye - FVector(0, 0, 4.0f), Pos(TEXT("bet_0_5lb"), 100.0f, 24.5f)); TestStill(TEXT("c100_ar15_b_0ms")); });
		Still(F += 3, TEXT("c100_ar15_c_50ms"));
		Still(F += 6, TEXT("c100_ar15_d_150ms"));
		Still(F += 21, TEXT("c100_ar15_e_500ms"));
		Still(F += 90, TEXT("c100_ar15_f_2s"));
		Still(F += 180, TEXT("c100_ar15_g_5s"));
		// 1 lb + melon on the shore at 150 m, from the bench (zoomed)
		At(F += 2, [=, this]() { TestCamera(Eye, Pos(TEXT("bet_1lb"), 150.0f, 51.6f) + FVector(0, 0, 150.0f), 9.0f); });
		Still(F += 40, TEXT("c150_bench_a_before"));
		At(F += 1, [=, this]() { TestShot(FName("m700"), Eye - FVector(0, 0, 4.0f), Pos(TEXT("bet_1lb"), 150.0f, 51.6f)); TestStill(TEXT("c150_bench_b_0ms")); });
		Still(F += 3, TEXT("c150_bench_c_50ms"));
		Still(F += 6, TEXT("c150_bench_d_150ms"));
		Still(F += 21, TEXT("c150_bench_e_500ms"));
		Still(F += 90, TEXT("c150_bench_f_2s"));
		Still(F += 180, TEXT("c150_bench_g_5s"));
		// the 3-jar cluster at 106 m: sympathetic detonation, from 25 m
		At(F += 2, [=, this]() { const FVector P = Pos(TEXT("bet_0_5lb"), 106.0f, 37.0f); TestCamera(P + FVector(-1800.0f, -1600.0f, 250.0f), P + FVector(0, 0, 120.0f), 55.0f); });
		Still(F += 40, TEXT("c106x3_a_before"));
		At(F += 1, [=, this]() { TestShot(FName("ar15"), Eye - FVector(0, 0, 4.0f), Pos(TEXT("bet_0_5lb"), 106.0f, 37.0f)); });
		Still(F += 2, TEXT("c106x3_b_33ms"));
		Still(F += 8, TEXT("c106x3_c_170ms"));
		Still(F += 60, TEXT("c106x3_d_1s"));
		// 10 lb pail at 310 m from the bench
		At(F += 2, [=, this]() { TestCamera(Eye, Pos(TEXT("bet_10lb_pail"), 310.0f, 46.0f) + FVector(0, 0, 200.0f), 14.0f); });
		Still(F += 40, TEXT("c310_bench_a_before"));
		At(F += 1, [=, this]() { TestShot(FName("m82"), Eye - FVector(0, 0, 4.0f), Pos(TEXT("bet_10lb_pail"), 310.0f, 46.0f)); TestStill(TEXT("c310_bench_b_0ms")); });
		Still(F += 3, TEXT("c310_bench_c_50ms"));
		Still(F += 6, TEXT("c310_bench_d_150ms"));
		Still(F += 21, TEXT("c310_bench_e_500ms"));
		Still(F += 90, TEXT("c310_bench_f_2s"));
		Still(F += 180, TEXT("c310_bench_g_5s"));
		At(F += 2, [=, this]() { TestCamera(Eye, Eye + FVector(10000.0f, 0.0f, 400.0f), 75.0f); });
		Still(F += 30, TEXT("c310_bench_h_7s_wide"));
	}
	At(F += 10, [this]()
	{
		UE_LOG(LogBRBoom, Display, TEXT("%s"), *Describe());
		UE_LOG(LogBRBoom, Display, TEXT("BRBOOM_TEST_DONE"));
		FGenericPlatformMisc::RequestExit(false);
	});
	UE_LOG(LogBRBoom, Display, TEXT("BRBOOM test '%s': %d steps over %d frames"), *TestSuite, TestSteps.Num(), F);
}

void UBRBoomSubsystem::UpdateTest()
{
	++TestFrame;
	while (TestStep < TestSteps.Num() && TestFrame >= TestSteps[TestStep].Frame)
	{
		TestSteps[TestStep].Fn();
		++TestStep;
	}
}

// ─── console ─────────────────────────────────────────────────────────────────────────────────────────────────────────
static FAutoConsoleCommandWithWorldAndArgs GBoomExplode(TEXT("br.boom.Explode"), TEXT("br.boom.Explode X Y Z [TntKg=0.4]: detonation at a world point (cm)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W || Args.Num() < 3) return;
		if (UBRBoomSubsystem* B = W->GetSubsystem<UBRBoomSubsystem>())
		{
			B->Explode(FVector(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), FCString::Atof(*Args[2])), Args.Num() > 3 ? FCString::Atof(*Args[3]) : 0.4f);
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBoomReset(TEXT("br.boom.Reset"), TEXT("Clears the BOOM debris / effects"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRBoomSubsystem* B = W ? W->GetSubsystem<UBRBoomSubsystem>() : nullptr) B->Reset();
	}));
static FAutoConsoleCommandWithWorldAndArgs GBoomList(TEXT("br.boom.List"), TEXT("Logs the BOOM targets"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRBoomSubsystem* B = W ? W->GetSubsystem<UBRBoomSubsystem>() : nullptr) UE_LOG(LogBRBoom, Display, TEXT("%s"), *B->Describe());
	}));
static FAutoConsoleCommandWithWorldAndArgs GBoomShoot(TEXT("br.boom.Shoot"), TEXT("br.boom.Shoot <gun> X Y Z: synthetic shot from the camera at a world point (real impact speed for the range)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		UBRBoomSubsystem* B = W ? W->GetSubsystem<UBRBoomSubsystem>() : nullptr;
		if (!B || Args.Num() < 4) return;
		APlayerController* Pc = W->GetFirstPlayerController();
		const FVector From = Pc && Pc->PlayerCameraManager ? Pc->PlayerCameraManager->GetCameraLocation() : FVector(-120, 0, 160);
		B->TestShot(FName(*Args[0]), From, FVector(FCString::Atof(*Args[1]), FCString::Atof(*Args[2]), FCString::Atof(*Args[3])));
	}));

// ─── WAVE 3 test helpers (live inbox / -ExecCmds): recursion of debris pieces ───────────────────────────────────────
namespace
{
float PieceRadius(UPrimitiveComponent* C);
/** Render material name of a piece (BOOM body: its attached visual's), for test filters (Wood / Jar / Bucket / Melon). */
FString PieceMaterialName(const UPrimitiveComponent* C)
{
	const UPrimitiveComponent* R = C;
	const AActor* Owner = C ? C->GetOwner() : nullptr;
	if (C && Owner && Owner->ActorHasTag(TEXT("BRBoomDebris")) && C->GetAttachChildren().Num() > 0)
	{
		R = Cast<UPrimitiveComponent>(C->GetAttachChildren()[0].Get());
	}
	const UMaterialInterface* M = R ? R->GetMaterial(0) : nullptr;
	return M ? M->GetName() : FString();
}
/** Loose debris near Pos (BOOM's bodies, the destruction subsystem's pieces): simulating, not a spawned target. */
void DebrisNear(UWorld* W, const FVector& Pos, float R, TArray<UPrimitiveComponent*>& Out, const FString& MatFilter = FString())
{
	TArray<FOverlapResult> Ov;
	FCollisionObjectQueryParams Oq;
	Oq.AddObjectTypesToQuery(ECC_PhysicsBody);
	Oq.AddObjectTypesToQuery(ECC_WorldDynamic);
	Oq.AddObjectTypesToQuery(ECC_Destructible);   // LEAD (CORE round 3): small debris channel
	W->OverlapMultiByObjectType(Ov, Pos, FQuat::Identity, Oq, FCollisionShape::MakeSphere(R), FCollisionQueryParams(SCENE_QUERY_STAT(BRBoomNear), false));
	for (const FOverlapResult& O : Ov)
	{
		UPrimitiveComponent* C = O.GetComponent();
		const AActor* A = C ? C->GetOwner() : nullptr;
		if (!C || !A || !C->IsSimulatingPhysics() || A->ActorHasTag(TEXT("BRSpawned")) || Cast<APawn>(A) || !C->IsCollisionEnabled() || (!C->IsVisible() && !A->ActorHasTag(TEXT("BRBoomDebris"))))
		{
			continue;
		}
		// pieces only: BOOM's bodies and the destruction subsystem's fragments (not loose props a blast knocked over)
		const UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>();
		if (!A->ActorHasTag(TEXT("BRBoomDebris")) && !(Ds && Ds->IsFragment(C)))
		{
			continue;
		}
		if (!MatFilter.IsEmpty() && !PieceMaterialName(C).Contains(MatFilter))
		{
			continue;
		}
		Out.AddUnique(C);
	}
	TMap<const UPrimitiveComponent*, float> Rad;
	for (UPrimitiveComponent* C : Out)
	{
		Rad.Add(C, PieceRadius(C));
	}
	Out.Sort([&Rad](const UPrimitiveComponent& A, const UPrimitiveComponent& B) { return Rad[&A] > Rad[&B]; });
}
FVector ArgVec(const TArray<FString>& A, int32 I) { return FVector(FCString::Atof(*A[I]), FCString::Atof(*A[I + 1]), FCString::Atof(*A[I + 2])); }
FVector GLastAim = FVector::ZeroVector;   // br.boom.ShootLargest: where the last shot went ("last": follow one piece's lineage)

/** World AABB of a dynamic-mesh piece's real geometry (its Bounds can be loose) and a point ON it near the top (bullets
 *  aimed at a curved shell's bounds centre fly through its hollow side). False for other components. */
bool PieceGeometry(UPrimitiveComponent* C, FBox& OutBox, FVector& OutTop, int32& OutTris)
{
	const UDynamicMeshComponent* Dm = Cast<UDynamicMeshComponent>(C);
	if (!Dm)
	{
		return false;
	}
	const FTransform X = Dm->GetComponentTransform();
	FBox Bb(ForceInit);
	FVector Best = C->Bounds.Origin;
	int32 Tris = 0;
	Dm->ProcessMesh([&](const UE::Geometry::FDynamicMesh3& M)
	{
		Tris = M.TriangleCount();
		for (const int32 V : M.VertexIndicesItr())
		{
			Bb += X.TransformPosition(M.GetVertex(V));
		}
		const FVector Ctr = Bb.IsValid ? Bb.GetCenter() : C->Bounds.Origin;
		double BestS = -1e30;
		for (const int32 T : M.TriangleIndicesItr())
		{
			// triangle centroids (on the surface): highest and most central first
			FVector3d A, B, Cc;
			M.GetTriVertices(T, A, B, Cc);
			const FVector P = X.TransformPosition((A + B + Cc) / 3.0);
			const double S = P.Z - 0.5 * FVector::Dist2D(P, Ctr);
			if (S > BestS)
			{
				BestS = S;
				Best = P;
			}
		}
	});
	OutBox = Bb;
	OutTop = Best;
	OutTris = Tris;
	return Bb.IsValid && Tris > 0;
}
float PieceRadius(UPrimitiveComponent* C)
{
	FBox B;
	FVector T;
	int32 N = 0;
	return PieceGeometry(C, B, T, N) ? static_cast<float>(B.GetExtent().Size()) : C->Bounds.SphereRadius;
}
}

static FAutoConsoleCommandWithWorldAndArgs GBoomNear(TEXT("br.boom.Near"), TEXT("br.boom.Near X Y Z [radiusCm=300]: logs the loose debris pieces there, largest first"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W || Args.Num() < 3) return;
		TArray<UPrimitiveComponent*> L;
		DebrisNear(W, ArgVec(Args, 0), Args.Num() > 3 ? FCString::Atof(*Args[3]) : 300.0f, L);
		FString S = FString::Printf(TEXT("BRBOOM near %s: %d pieces"), *ArgVec(Args, 0).ToCompactString(), L.Num());
		for (int32 I = 0; I < FMath::Min(12, L.Num()); ++I)
		{
			S += FString::Printf(TEXT(" | %s/%s r %.1f cm (bounds %.1f) %.3f kg"), L[I]->GetOwner() ? *L[I]->GetOwner()->GetName() : TEXT("?"), *L[I]->GetName(), PieceRadius(L[I]),
			                     L[I]->Bounds.SphereRadius, L[I]->GetMass());
		}
		UE_LOG(LogBRBoom, Display, TEXT("%s"), *S);
	}));
static FAutoConsoleCommandWithWorldAndArgs GBoomShootLargest(TEXT("br.boom.ShootLargest"),
	TEXT("br.boom.ShootLargest <gun> X Y Z [radiusCm=300] [fromCm=250]: fires <gun> (br.Fire, the real shot path) at the largest loose debris piece near X Y Z, from fromCm away / above"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (!W || Args.Num() < 2) return;
		// "<gun> last [radiusCm=60]": the largest piece near the previous aim point (a child of the piece just hit)
		const bool bLast = Args[1].Equals(TEXT("last"), ESearchCase::IgnoreCase);
		if (!bLast && Args.Num() < 4) return;
		const FVector Ctr = bLast ? GLastAim : ArgVec(Args, 1);
		const int32 Ri = bLast ? 2 : 4;
		// optional last arg mat=<substring of the render material> (Wood, Jar, Bucket, Melon)
		FString MatF;
		TArray<FString> A2 = Args;
		if (A2.Num() > 0 && A2.Last().StartsWith(TEXT("mat=")))
		{
			MatF = A2.Last().Mid(4);
			A2.Pop();
		}
		TArray<UPrimitiveComponent*> L;
		DebrisNear(W, Ctr, A2.Num() > Ri ? FCString::Atof(*A2[Ri]) : (bLast ? 60.0f : 300.0f), L, MatF);
		if (L.Num() == 0)
		{
			UE_LOG(LogBRBoom, Display, TEXT("BRBOOM shoot-largest: no pieces near %s"), *Ctr.ToCompactString());
			return;
		}
		UPrimitiveComponent* T = L[0];
		const float D = A2.Num() > Ri + 1 ? FCString::Atof(*A2[Ri + 1]) : 250.0f;
		FVector Aim = T->Bounds.Origin;
		FVector Fw = FVector(1, 0, 0);
		if (const APlayerController* Pc = W->GetFirstPlayerController())
		{
			if (Pc->PlayerCameraManager) Fw = (Aim - Pc->PlayerCameraManager->GetCameraLocation()).GetSafeNormal2D();
		}
		// a BOOM body (box / sphere around the piece) stops the ray anyway; a dynamic-mesh piece is shot at a point of its
		// real surface, steeply from above (through it into the ground)
		FBox Gb;
		FVector Top;
		int32 Tris = 0;
		const bool bGeo = PieceGeometry(T, Gb, Top, Tris);
		FVector From = Aim - Fw * D + FVector(0, 0, D * 0.6f);
		if (bGeo)
		{
			Aim = Top;
			From = Aim + (FVector(0, 0, 1) - Fw * 0.45f).GetSafeNormal() * D;
		}
		GLastAim = Aim;
		UE_LOG(LogBRBoom, Display, TEXT("BRBOOM shoot-largest %s -> %s/%s [%s] r %.1f cm (bounds %.1f, %d tris) %.3f kg at %s (%d pieces near)"), *Args[0],
		       T->GetOwner() ? *T->GetOwner()->GetName() : TEXT("?"), *T->GetName(), *PieceMaterialName(T), bGeo ? Gb.GetExtent().Size() : T->Bounds.SphereRadius, T->Bounds.SphereRadius, Tris,
		       T->GetMass(), *Aim.ToCompactString(), L.Num());
		GEngine->Exec(W, *FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *Args[0], From.X, From.Y, From.Z, Aim.X, Aim.Y, Aim.Z));
	}));
static FAutoConsoleCommandWithWorldAndArgs GBoomStats(TEXT("br.boom.Stats"), TEXT("Logs the BOOM piece counters"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (UBRBoomSubsystem* B = W ? W->GetSubsystem<UBRBoomSubsystem>() : nullptr)
		{
			FString S = B->Describe();
			int32 Nl = 0;
			S.FindChar(TEXT('\n'), Nl);
			UE_LOG(LogBRBoom, Display, TEXT("%s"), *S.Left(Nl > 0 ? Nl : S.Len()));
		}
	}));
static FAutoConsoleCommandWithWorldAndArgs GBoomCam(TEXT("br.boom.Cam"),
	TEXT("br.boom.Cam EyeX EyeY EyeZ AtX AtY AtZ [fov=50] | br.boom.Cam last [distCm=160] [fov=50] | br.boom.Cam off: test camera (view target), 'last' = around the last br.boom.ShootLargest aim, off = the player's view"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		UBRBoomSubsystem* B = W ? W->GetSubsystem<UBRBoomSubsystem>() : nullptr;
		if (!B || Args.Num() < 1) return;
		if (Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase))
		{
			if (APlayerController* Pc = W->GetFirstPlayerController())
			{
				Pc->SetViewTarget(Pc->GetPawn());   // back to the player's own view (br.Spawn dist= uses it)
			}
			return;
		}
		if (Args[0].Equals(TEXT("piece"), ESearchCase::IgnoreCase) && Args.Num() >= 4)
		{
			// "piece X Y Z [radiusCm=300] [distCm=80] [fov=45]": look at the largest loose piece near X Y Z without shooting it
			TArray<UPrimitiveComponent*> L;
			DebrisNear(W, ArgVec(Args, 1), Args.Num() > 4 ? FCString::Atof(*Args[4]) : 300.0f, L);
			if (L.Num() > 0)
			{
				FBox Gb;
				FVector Top;
				int32 Tris = 0;
				GLastAim = PieceGeometry(L[0], Gb, Top, Tris) ? Gb.GetCenter() : L[0]->Bounds.Origin;
				const float D = Args.Num() > 5 ? FCString::Atof(*Args[5]) : 80.0f;
				B->TestView(GLastAim + FVector(-0.75f * D, -0.55f * D, 0.45f * D), GLastAim, Args.Num() > 6 ? FCString::Atof(*Args[6]) : 45.0f);
				UE_LOG(LogBRBoom, Display, TEXT("BRBOOM cam piece %s/%s r %.1f cm"), L[0]->GetOwner() ? *L[0]->GetOwner()->GetName() : TEXT("?"), *L[0]->GetName(), PieceRadius(L[0]));
			}
			return;
		}
		if (Args[0].Equals(TEXT("last"), ESearchCase::IgnoreCase))
		{
			const float D = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 160.0f;
			B->TestView(GLastAim + FVector(-0.75f * D, -0.55f * D, 0.45f * D), GLastAim, Args.Num() > 2 ? FCString::Atof(*Args[2]) : 50.0f);
			return;
		}
		if (Args.Num() >= 6)
		{
			B->TestView(ArgVec(Args, 0), ArgVec(Args, 3), Args.Num() > 6 ? FCString::Atof(*Args[6]) : 50.0f);
		}
	}));
