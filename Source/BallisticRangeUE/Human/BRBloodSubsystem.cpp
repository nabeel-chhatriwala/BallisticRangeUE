// W4 BLOOD: world blood subsystem (see BRBloodSubsystem.h). Game thread except the ParallelFor drop step (pure data).
#include "Human/BRBloodSubsystem.h"

#include "Async/ParallelFor.h"
#include "Camera/PlayerCameraManager.h"
#include "CanvasTypes.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/Canvas.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRBloodComponent.h"
#include "Human/BRBloodMask.h"
#include "Human/BRHumanTarget.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialParameterCollection.h"
#include "Perf/BRPerfGovernor.h"
#include "Data/BRSpawnSubsystem.h"
#include "MaterialShared.h"
#include "ShaderCompiler.h"
#include "Weapon/BRFxSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBlood, Log, All);

static TAutoConsoleVariable<int32> CVarBloodEnable(TEXT("br.blood.Enable"), 1, TEXT("BLOOD: world blood (spatter / stains / pools) on/off."));
static TAutoConsoleVariable<float> CVarBloodTimeScale(TEXT("br.blood.TimeScale"), 1.f, TEXT("BLOOD: pool spreading / drying / ageing clock multiplier (tests; 1 = real time)."));
static TAutoConsoleVariable<int32> CVarBloodLog(TEXT("br.blood.Log"), 0, TEXT("BLOOD: log spatter bursts / pools."));

// (no file-scope using-directive: unity builds would leak it into other files; BRBlood:: is spelled out)

namespace
{
constexpr float BRBCmPerM = 100.f;
FVector3f BRBToM(const FVector& Cm) { return FVector3f(Cm * 0.01); }
FVector BRBToCm(const FVector3f& M) { return FVector(M) * 100.0; }
}

// ─── basics ─────────────────────────────────────────────────────────────────────────────────────────────────────────
UBRBloodSubsystem* UBRBloodSubsystem::Get(const UObject* WorldContext)
{
	UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRBloodSubsystem>() : nullptr;
}

FString UBRBloodSubsystem::ConnectPixelDepthOffset(UMaterial* Material, UMaterialExpression* Expression, const FString& OutputName)
{
#if WITH_EDITORONLY_DATA
	if (!Material || !Expression || !Material->GetEditorOnlyData())
	{
		return TEXT("ERROR: null material / expression");
	}
	const TArray<FExpressionOutput>& Outs = Expression->GetOutputs();
	int32 Index = INDEX_NONE;
	for (int32 I = 0; I < Outs.Num(); ++I)
	{
		if (Outs[I].OutputName.ToString() == OutputName)
		{
			Index = I;
		}
	}
	if (Index == INDEX_NONE)
	{
		return FString::Printf(TEXT("ERROR: %s has no output '%s' (%d outputs)"), *Expression->GetName(), *OutputName, Outs.Num());
	}
	Material->Modify();
	Material->GetEditorOnlyData()->PixelDepthOffset.Connect(Index, Expression);
	Material->PostEditChange();
	return FString::Printf(TEXT("PixelDepthOffset <- %s.%s (output %d)"), *Expression->GetName(), *OutputName, Index);
#else
	return TEXT("ERROR: editor only");
#endif
}

void UBRBloodSubsystem::Deinitialize()
{
	Live.Reset();
	Stains.Reset();
	Zones.Reset();
	Pools.Reset();
	Maps.Reset();
	Super::Deinitialize();
}

void UBRBloodSubsystem::LoadCfgIfChanged()
{
	const double Now = FPlatformTime::Seconds();
	if (Json.IsValid() && Now - LastCheck < 1.0)
	{
		return;
	}
	LastCheck = Now;
	const FString Path = BRData::Root() / TEXT("Human") / TEXT("blood.json");
	const FDateTime Ts = IFileManager::Get().GetTimeStamp(*Path);
	if (Json.IsValid() && Ts == Stamp)
	{
		return;
	}
	Stamp = Ts;
	FString Err;
	TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(Path, &Err);
	if (!J.IsValid())
	{
		if (!Json.IsValid())
		{
			Json = MakeShared<FJsonObject>();
			Config.Load(Json);
		}
		UE_LOG(LogBRBlood, Warning, TEXT("BRBLOOD config %s: %s (keeping the previous one)"), *Path, *Err);
		return;
	}
	Json = J;
	const int32 V = Config.Version + 1;
	Config.Load(Json);
	Config.Version = V;
	MatCache.Reset();
	UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD config loaded (%s), version %d, %d surfaces"), *Path, V, Config.Surfaces.Num());
}

const BRBlood::FConfig& UBRBloodSubsystem::Cfg()
{
	LoadCfgIfChanged();
	return Config;
}

TSharedPtr<FJsonObject> UBRBloodSubsystem::Raw()
{
	LoadCfgIfChanged();
	return Json;
}

double UBRBloodSubsystem::Num(const TCHAR* Path, double Def)
{
	LoadCfgIfChanged();
	return BRData::Num(Json, Path, Def);
}

float UBRBloodSubsystem::GetBudgetScale() const
{
	const UBRPerfGovernor* G = UBRPerfGovernor::Get(this);
	return G ? FMath::Clamp(G->GetBudgetScale(), 0.1f, 1.f) : 1.f;
}

double UBRBloodSubsystem::BloodTime() const
{
	const UWorld* W = GetWorld();
	return (W ? W->GetTimeSeconds() : 0.0) * 1.0 + AgeOffsetS;
}

UMaterialInterface* UBRBloodSubsystem::LoadMat(const TCHAR* Key)
{
	const FString Path = BRData::Str(Raw(), FString(TEXT("render.")) + Key, FString());
	if (Path.IsEmpty())
	{
		return nullptr;
	}
	if (const TWeakObjectPtr<UMaterialInterface>* W = MatCache.Find(Path))
	{
		if (W->IsValid())
		{
			return W->Get();
		}
	}
	FString Full = Path;
	if (!Full.Contains(TEXT(".")))
	{
		Full += TEXT(".") + FPaths::GetBaseFilename(Full);
	}
	UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *Full, nullptr, LOAD_NoWarn | LOAD_Quiet);
	MatCache.Add(Path, M);
	if (M)
	{
		Keep.AddUnique(M);
	}
	return M;
}

int32 UBRBloodSubsystem::NewLedger()
{
	return Ledgers.Add(FBRBloodLedger());
}

bool UBRBloodSubsystem::EnsureHost()
{
	if (Host && IsValid(Host))
	{
		return true;
	}
	if (bHostFailed || !GetWorld())
	{
		return false;
	}
	FActorSpawnParameters P;
	P.ObjectFlags = RF_Transient;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Host = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
	if (!Host)
	{
		bHostFailed = true;
		return false;
	}
#if WITH_EDITOR
	Host->SetActorLabel(TEXT("BRBloodHost"));
#endif
	USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("BloodRoot"));
	Root->SetMobility(EComponentMobility::Movable);
	Host->SetRootComponent(Root);
	Root->RegisterComponent();
	// in-flight drops: instanced translucent drops (mesh 1 cm across, scaled per drop)
	const FString MeshPath = BRData::Str(Raw(), TEXT("render.dropMesh"), TEXT("/Game/BRHuman/Blood/SM_BRB_Drop.SM_BRB_Drop"));
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *MeshPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	float MeshScale = 1.f;
	if (!Mesh)
	{
		Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		MeshScale = 0.01f;   // 100 cm sphere -> 1 cm
	}
	DropIsm = NewObject<UInstancedStaticMeshComponent>(Host, TEXT("BloodDrops"));
	DropIsm->SetMobility(EComponentMobility::Movable);
	DropIsm->SetupAttachment(Root);
	DropIsm->SetStaticMesh(Mesh);
	DropIsm->NumCustomDataFloats = 2;
	DropIsm->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	DropIsm->SetCastShadow(false);
	DropIsm->bReceivesDecals = false;
	DropIsm->SetGenerateOverlapEvents(false);
	DropIsm->bAffectDistanceFieldLighting = false;
	DropIsm->bVisibleInRayTracing = false;
	DropIsm->SetCanEverAffectNavigation(false);
	DropIsm->TranslucencySortPriority = 3;
	if (UMaterialInterface* M = LoadMat(TEXT("dropMaterial")))
	{
		DropIsm->SetMaterial(0, M);
	}
	DropIsm->ComponentTags.Add(FName(*FString::Printf(TEXT("BRBMeshScale=%g"), MeshScale)));
	DropIsm->RegisterComponent();
	Keep.AddUnique(Mesh);
	// shader clock
	const FString MpcPath = BRData::Str(Raw(), TEXT("render.mpc"), TEXT("/Game/BRHuman/Blood/MPC_BRB"));
	Mpc = LoadObject<UMaterialParameterCollection>(nullptr, *(MpcPath + TEXT(".") + FPaths::GetBaseFilename(MpcPath)), nullptr, LOAD_NoWarn | LOAD_Quiet);
	return true;
}

UDecalComponent* UBRBloodSubsystem::MakeDecal(UMaterialInterface* M, int32 Sort)
{
	if (!EnsureHost())
	{
		return nullptr;
	}
	UDecalComponent* D = NewObject<UDecalComponent>(Host);
	D->SetupAttachment(Host->GetRootComponent());
	D->SetMobility(EComponentMobility::Movable);
	D->SetDecalMaterial(M);
	D->SortOrder = Sort;
	D->FadeScreenSize = 0.0001f;
	D->bDestroyOwnerAfterFade = false;
	D->RegisterComponent();
	return D;
}

void UBRBloodSubsystem::WarmUp()
{
	if (bWarm)
	{
		return;
	}
	bWarm = true;
	// the game runs uncooked: a material whose shaders are not in the DDC compiles on first use (the first splat stalled
	// 2.7 s). Finish every blood material's compilation now, at the first target's spawn, instead of at the first hit.
	const double T0 = FPlatformTime::Seconds();
	const EShaderPlatform Sp = GMaxRHIShaderPlatform;
	int32 N = 0;
	for (const TCHAR* K : {TEXT("dropMaterial"), TEXT("stainMaterial"), TEXT("poolMaterial"), TEXT("zoneMaterial"), TEXT("dotMaterial"), TEXT("splatMaterial"), TEXT("testSkin"),
	                       TEXT("testCloth"), TEXT("plugMaterial")})
	{
		if (UMaterialInterface* M = LoadMat(K))
		{
			if (UMaterial* Base = M->GetMaterial())
			{
				if (FMaterialResource* R = Base->GetMaterialResource(Sp))
				{
					R->FinishCompilation();
					++N;
					uint32 Vs = 0, Ps = 0;
					R->GetEstimatedNumTextureSamples(Vs, Ps);
					const TArray<FString>& Errs = R->GetCompileErrors();
					UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD material %s: %s, estimated texture samples PS %u VS %u (custom-node samples not counted by the estimate; shader compile errors appear as 'Failed to compile Material')"),
					       *Base->GetName(), Errs.Num() ? *FString::Printf(TEXT("%d translation errors: %s"), Errs.Num(), *Errs[0]) : TEXT("translated"), Ps, Vs);
				}
			}
		}
	}
	// W5 BLOODFX: a decal whose shader is still compiling draws as an opaque dark box (a 4 m black rectangle at the first hit on a
	// fresh DDC); wait for every pending shader job here, once, at the first target's spawn
#if WITH_EDITOR
	if (GShaderCompilingManager)
	{
		GShaderCompilingManager->FinishAllCompilation();
	}
#endif
	EnsureHost();
	// canvas materials compile their tile permutation on the first draw (the first zone flush stalled 466 ms): draw each
	// once into a tiny target now; preload the wound plug meshes (the first hit loaded them synchronously)
	if (UTextureRenderTarget2D* Rt = UKismetRenderingLibrary::CreateRenderTarget2D(this, 8, 8, RTF_RGBA16f, FLinearColor(0, 0, 0, 0), false))
	{
		for (const TCHAR* K : {TEXT("dotMaterial"), TEXT("splatMaterial")})
		{
			if (UMaterialInterface* M = LoadMat(K))
			{
				UCanvas* Canvas = nullptr;
				FVector2D Size;
				FDrawToRenderTargetContext Ctx;
				UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, Rt, Canvas, Size, Ctx);
				if (Canvas)
				{
					// both canvas paths the game uses: tiles (mask splats) and triangle lists (world-RT dots)
					Canvas->K2_DrawMaterial(M, FVector2D::ZeroVector, FVector2D(1.0, 1.0), FVector2D::ZeroVector, FVector2D::UnitVector);
					FCanvasUVTri Tri;
					Tri.V0_Pos = FVector2D(0, 0);
					Tri.V1_Pos = FVector2D(1, 0);
					Tri.V2_Pos = FVector2D(0, 1);
					Canvas->K2_DrawMaterialTriangle(M, {Tri});
				}
				UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Ctx);
			}
		}
	}
	for (const TCHAR* K : {TEXT("plugs.entryMesh"), TEXT("plugs.exitMesh")})
	{
		const FString P = BRData::Str(Raw(), K);
		if (UObject* O = P.IsEmpty() ? nullptr : LoadObject<UStaticMesh>(nullptr, *(P + TEXT(".") + FPaths::GetBaseFilename(P)), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			Keep.AddUnique(O);
		}
	}
	LoadMat(TEXT("plugMaterial"));
	UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD warm-up: %d materials ready in %.0f ms"), N, (FPlatformTime::Seconds() - T0) * 1000.0);
}

// ─── surfaces ───────────────────────────────────────────────────────────────────────────────────────────────────────
FName UBRBloodSubsystem::SurfaceOf(const FHitResult& Hit) const
{
	// the BRData material of spawned / attached actors first (BRMat=<id> tag), then classify.json keywords, then the FX
	// subsystem's name heuristics (landscape = dirt)
	const FBRMaterialDef* Md = UBRSpawnSubsystem::MaterialOf(Hit.GetActor());
	if (!Md && Hit.GetActor() && Hit.GetComponent())
	{
		Md = BRData::ClassifyByNames((Hit.GetActor()->GetName() + TEXT(" ") + Hit.GetComponent()->GetName()).ToLower());
	}
	if (Md)
	{
		const FString K = BRData::Str(Json, FString(TEXT("stains.materialSurface.")) + Md->Id.ToString(), FString());
		if (!K.IsEmpty())
		{
			return FName(*K);
		}
	}
	const EBRSurface S = UBRFxSubsystem::ClassifyHit(Hit);
	static const TCHAR* Names[] = {TEXT("Dirt"), TEXT("Grass"), TEXT("Gravel"), TEXT("Wood"), TEXT("Concrete"), TEXT("Steel"), TEXT("Paper")};
	const int32 I = FMath::Clamp(static_cast<int32>(S), 0, 6);
	const FString Def[] = {TEXT("soil"), TEXT("grass"), TEXT("gravel"), TEXT("wood"), TEXT("concrete"), TEXT("metal"), TEXT("paper")};
	return FName(*BRData::Str(Json, FString(TEXT("stains.fxSurface.")) + Names[I], Def[I]));
}

uint8 UBRBloodSubsystem::SurfIndex(FName S) const
{
	for (int32 I = 0; I < Config.Surfaces.Num(); ++I)
	{
		if (Config.Surfaces[I].Name == S)
		{
			return static_cast<uint8>(I);
		}
	}
	return 0;
}

// ─── collision contexts (height grids for the visual drops) ─────────────────────────────────────────────────────────
bool UBRBloodSubsystem::FCtx::Covers(const FVector& P, float Margin) const
{
	const float Ext = Step * (N - 1);
	return P.X >= Min.X + Margin && P.Y >= Min.Y + Margin && P.X <= Min.X + Ext - Margin && P.Y <= Min.Y + Ext - Margin;
}

bool UBRBloodSubsystem::FCtx::Ground(const FVector2D& P, float& OutZ, FVector3f& OutN, uint8& OutSurf) const
{
	const float Fx = (P.X - Min.X) / Step, Fy = (P.Y - Min.Y) / Step;
	if (Fx < 0.f || Fy < 0.f || Fx > N - 1 || Fy > N - 1)
	{
		return false;
	}
	const int32 X0 = FMath::Min(FMath::FloorToInt(Fx), N - 2), Y0 = FMath::Min(FMath::FloorToInt(Fy), N - 2);
	const float Ax = Fx - X0, Ay = Fy - Y0;
	const int32 I00 = Y0 * N + X0, I10 = I00 + 1, I01 = I00 + N, I11 = I01 + 1;
	const float Zs[4] = {Z[I00], Z[I10], Z[I01], Z[I11]};
	for (float Zz : Zs)
	{
		if (Zz < -1e8f)
		{
			return false;
		}
	}
	OutZ = FMath::Lerp(FMath::Lerp(Zs[0], Zs[1], Ax), FMath::Lerp(Zs[2], Zs[3], Ax), Ay);
	const int32 Nearest = (Ay < 0.5f ? (Ax < 0.5f ? I00 : I10) : (Ax < 0.5f ? I01 : I11));
	OutN = Nrm[Nearest];
	OutSurf = Surf[Nearest];
	return true;
}

int32 UBRBloodSubsystem::MakeCtx(const FVector& OriginCm, float HalfCm)
{
	UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	for (int32 I = 0; I < Ctxs.Num(); ++I)
	{
		if (Now - Ctxs[I].T < 60.0 && Ctxs[I].Step * (Ctxs[I].N - 1) >= HalfCm * 1.6f && Ctxs[I].Covers(OriginCm, HalfCm * 0.8f))
		{
			return I;
		}
	}
	FCtx C;
	C.N = FMath::Clamp(static_cast<int32>(Num(TEXT("spatter.groundGridN"), 7)), 3, 15);
	C.Step = 2.f * HalfCm / (C.N - 1);
	C.Min = FVector2D(OriginCm.X - HalfCm, OriginCm.Y - HalfCm);
	C.T = Now;
	C.Z.Init(-1e9f, C.N * C.N);
	C.Nrm.Init(FVector3f::UpVector, C.N * C.N);
	C.Surf.Init(0, C.N * C.N);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBloodGround), false);
	Q.bReturnPhysicalMaterial = true;
	for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
	{
		Q.AddIgnoredActor(*It);
	}
	if (APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr)
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	for (int32 Y = 0; Y < C.N; ++Y)
	{
		for (int32 X = 0; X < C.N; ++X)
		{
			const FVector A(C.Min.X + X * C.Step, C.Min.Y + Y * C.Step, OriginCm.Z + 80.0);
			FHitResult H;
			if (W && W->LineTraceSingleByChannel(H, A, A - FVector(0, 0, 600.0), ECC_Visibility, Q))
			{
				const int32 I = Y * C.N + X;
				C.Z[I] = static_cast<float>(H.ImpactPoint.Z);
				C.Nrm[I] = FVector3f(H.ImpactNormal);
				C.Surf[I] = SurfIndex(SurfaceOf(H));
			}
		}
	}
	if (Ctxs.Num() >= 16)
	{
		Ctxs.RemoveAt(0);
		for (FLive& L : Live)
		{
			L.Ctx = L.Ctx > 0 ? L.Ctx - 1 : -1;
		}
	}
	return Ctxs.Add(C);
}

// ─── emitters ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBloodSubsystem::EmitSpatter(const FSpatterReq& R)
{
	if (!CVarBloodEnable.GetValueOnGameThread() || !EnsureHost())
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	const BRBlood::FConfig& C = Cfg();
	const float Budget = GetBudgetScale();
	const int32 VisualMax = FMath::RoundToInt(Num(TEXT("spatter.visualMax"), 2000) * Budget);
	const int32 LiveMax = FMath::RoundToInt(Num(TEXT("spatter.liveVisualMax"), 6000) * Budget);
	const int32 StainLiveMax = static_cast<int32>(Num(TEXT("spatter.liveStainMax"), 400));
	const int32 StainHitMax = static_cast<int32>(Num(TEXT("spatter.stainPerHitMax"), 64));   // "tens of CPU-collided drops per hit" (report budget)
	const BRBlood::FPopulation* Pops[3] = {nullptr, nullptr, nullptr};
	uint8 PopIds[3] = {0, 0, 0};
	if (R.Kind == SpBack)
	{
		Pops[0] = &C.Back; Pops[1] = &C.Tail; Pops[2] = &C.Mist;
		PopIds[0] = 0; PopIds[1] = 1; PopIds[2] = 2;
	}
	else if (R.Kind == SpForward)
	{
		Pops[0] = &C.Forward; Pops[2] = &C.Mist;
		PopIds[0] = 3; PopIds[2] = 2;
	}
	else
	{
		Pops[0] = &C.Muzzle;
		PopIds[0] = 4;
	}
	const FVector3f O = BRBToM(R.OriginCm);
	const FVector3f Ax = FVector3f(R.Axis.GetSafeNormal());
	const FVector3f Base = FVector3f(R.BaseVelCms * 0.01);
	const float Reach = R.Kind == SpForward ? 450.f : 160.f;
	const int32 Ctx = MakeCtx(R.OriginCm, Reach);
	TArray<BRBlood::FDrop> Tmp;
	int32 NVis = 0, NStain = 0;
	double Vol = 0.0;
	for (int32 K = 0; K < 3; ++K)
	{
		const BRBlood::FPopulation* P = Pops[K];
		if (!P)
		{
			continue;
		}
		const float Kc = R.CountScale * (K == 2 && R.Kind == SpForward ? 0.6f : 1.f);
		int32 Nv = FMath::Min(FMath::RoundToInt(P->Count * Kc * Budget), FMath::Max(0, VisualMax - NVis));
		Nv = FMath::Min(Nv, FMath::Max(0, LiveMax - Live.Num()));
		const int32 Ns = FMath::Min(FMath::RoundToInt(P->StainDrops * R.CountScale * FMath::Sqrt(Budget)),
		                            FMath::Max(0, FMath::Min(StainLiveMax - Stats.LiveStainDrops, StainHitMax) - NStain));
		Tmp.Reset();
		BRBlood::SamplePopulation(*P, C.Cloud, Rng, Nv + Ns, O, Ax, R.SpeedScale, Tmp, PopIds[K]);
		for (int32 I = 0; I < Tmp.Num(); ++I)
		{
			FLive L;
			L.D = Tmp[I];
			L.D.V += Base;
			L.PrevCm = R.OriginCm;
			L.Kind = I < Nv ? 0 : 1;
			L.Ctx = Ctx;
			L.Ledger = R.Ledger;
			L.Ignore = R.Ignore;
			L.Bright = P->bMist ? 0.f : Rng.FRandRange(0.7f, 1.15f);
			Vol += L.D.VolumeMl;
			Live.Add(L);
		}
		NVis += Nv;
		NStain += Ns;
	}
	// W5 BLOODFX: tissue flecks (rifle exits: Karger / forensic descriptions of forward spatter with bone and tissue fragments): 1.5-8 mm
	// pink-grey chunks, slower than the drops, inside the forward cone; they land as small pale-pink fleck decals
	if (R.Kind == SpForward && R.TissueScale > 0.f)
	{
		BRBlood::FPopulation Tp = C.Forward;
		Tp.Count = 0; Tp.StainDrops = 0; Tp.bMist = false;
		Tp.DMedMm = 3.0f; Tp.DSigma = 0.45f; Tp.DMinMm = 1.5f; Tp.DMaxMm = 8.f;
		Tp.VPeak = 30.f; Tp.VPeakSd = 8.f; Tp.VPow = 1.2f; Tp.VRefDMm = 3.f; Tp.VSizeExp = 0.3f; Tp.VMin = 3.f;
		Tp.ConeMinDeg = 0.f; Tp.ConeMaxDeg = 28.f;
		const int32 Nt = FMath::Clamp(FMath::RoundToInt(static_cast<float>(Num(TEXT("spatter.tissue.count"), 14.0)) * R.TissueScale * Budget), 0, 60);
		Tmp.Reset();
		BRBlood::SamplePopulation(Tp, C.Cloud, Rng, Nt, O, Ax, R.SpeedScale, Tmp, 7);
		for (int32 I = 0; I < Tmp.Num(); ++I)
		{
			FLive L;
			L.D = Tmp[I];
			L.D.V += Base;
			L.PrevCm = R.OriginCm;
			L.Kind = 1;
			L.Ctx = Ctx;
			L.Ledger = -1;
			L.Ignore = R.Ignore;
			L.Bright = 4.f;   // tissue marker for M_BRB_DropV2 (> 2.5)
			Live.Add(L);
		}
	}
	if (FBRBloodLedger* Lg = Ledger(R.Ledger))
	{
		Lg->SpatterMl += Vol;
	}
	// the visible "pink mist" of the finest drops: a short-lived red puff through the FX subsystem's lit flipbooks
	if (UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		UBRFxSubsystem::FEmit E;
		E.Kind = UBRFxSubsystem::KPuff;
		E.Count = FMath::Clamp(FMath::RoundToInt(Num(TEXT("spatter.mistPuff.count"), 5) * FMath::Sqrt(R.CountScale)), 1, 16);
		E.Life = static_cast<float>(Num(TEXT("spatter.mistPuff.lifeS"), 0.7));
		E.LifeRand = 0.4f;
		E.Spread = R.Kind == SpForward ? 0.35f : 0.75f;
		E.SpeedMin = 0.5f;
		E.SpeedMax = static_cast<float>(Num(TEXT("spatter.mistPuff.speedMs"), 3.0)) * (R.Kind == SpForward ? 1.6f : 1.f);
		E.Size0 = 0.02f;
		E.Size1 = static_cast<float>(Num(TEXT("spatter.mistPuff.sizeM"), 0.18)) * (R.Kind == SpForward ? 1.4f : 1.f) * FMath::Sqrt(R.CountScale);
		E.Drag = 7.f;
		E.Grav = 0.15f;
		E.C0 = FLinearColor(0.34f, 0.020f, 0.015f);   // W5: brighter (a lit pink-red haze, not dark smoke)
		E.C1 = FLinearColor(0.22f, 0.025f, 0.018f);
		E.Alpha = static_cast<float>(Num(TEXT("spatter.mistPuff.alpha"), 0.3)) * FMath::Clamp(R.CountScale, 0.4f, 1.5f);
		E.FadePow = 1.2f;
		const FVector Right = FVector::CrossProduct(R.Axis, FVector::UpVector).GetSafeNormal();
		Fx->EmitFx(E, R.OriginCm, R.Axis, Right.IsNearlyZero() ? FVector::RightVector : Right);
	}
	Stats.LastSpatterMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
	Stats.LastSpatterVisual = NVis;
	Stats.LastSpatterStain = NStain;
	if (CVarBloodLog.GetValueOnGameThread())
	{
		UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD spatter %s at %s: %d visual + %d stain drops, %.3f mL, %.2f ms"), R.Kind == SpBack ? TEXT("back") : (R.Kind == SpForward ? TEXT("forward") : TEXT("muzzle")),
		       *R.OriginCm.ToCompactString(), NVis, NStain, Vol, Stats.LastSpatterMs);
	}
}

void UBRBloodSubsystem::EmitBleedDrop(const FVector& PosCm, const FVector& VelCms, float DiamM, float VolumeMl, AActor* Ignore, int32 InLedger, uint8 Kind)
{
	if (!EnsureHost())
	{
		return;
	}
	FLive L;
	L.D.P = L.D.Origin = BRBToM(PosCm);
	L.D.V = FVector3f(VelCms * 0.01);
	L.D.D = FMath::Max(DiamM, 1e-4f);
	L.D.VolumeMl = VolumeMl;
	L.D.CloudK = 1.f;
	L.D.Pop = 5;
	L.PrevCm = PosCm;
	L.Kind = Kind;
	L.Ledger = InLedger;
	L.Ignore = Ignore;
	L.Bright = 1.f;
	if (FBRBloodLedger* Lg = Ledger(InLedger))
	{
		Lg->InFlightMl += VolumeMl;
		++Lg->Parcels;
	}
	Live.Add(L);
}

void UBRBloodSubsystem::EmitVisualDrop(const FVector& PosCm, const FVector& VelCms, float DiamM, AActor* Ignore)
{
	if (!EnsureHost() || Live.Num() >= FMath::RoundToInt(Num(TEXT("spatter.liveVisualMax"), 6000) * GetBudgetScale()))
	{
		return;
	}
	FLive L;
	L.D.P = L.D.Origin = BRBToM(PosCm);
	L.D.V = FVector3f(VelCms * 0.01);
	L.D.D = FMath::Max(DiamM, 1e-4f);
	L.D.VolumeMl = 0.f;
	L.D.Pop = 6;
	L.PrevCm = PosCm;
	L.Kind = 0;
	L.Ctx = MakeCtx(PosCm, 160.f);
	L.Ignore = Ignore;
	L.Bright = 1.f;
	Live.Add(L);
}

// ─── simulation ─────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBloodSubsystem::SimDrops(float Dt)
{
	if (Live.Num() == 0)
	{
		Stats.LiveDrops = Stats.LiveStainDrops = 0;
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	const BRBlood::FFluid Fl = Config.Fluid;
	UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>();
	const FVector3f Wind = Fx ? FVector3f(Fx->GetWind(Live[0].PrevCm) * 0.01) : FVector3f::ZeroVector;
	TArray<FLive> Splits;
	Splits.SetNum(Live.Num());
	TArray<uint8> HasSplit;
	HasSplit.SetNumZeroed(Live.Num());
	const TArray<FCtx>& Cx = Ctxs;
	const float MistSettleS = static_cast<float>(Num(TEXT("spatter.mistSettleS"), 3.0));
	// worker step: pure data (drag / gravity / breakup / height-grid landing of the visual drops)
	ParallelFor(TEXT("BRBloodDrops"), Live.Num(), 256, [&](int32 I) {
		FLive& L = Live[I];
		if (L.bDead)
		{
			return;
		}
		L.PrevCm = BRBToCm(L.D.P);
		BRBlood::FDrop Sp;
		bool bSp = false;
		BRBlood::StepDrop(Fl, L.D, Dt, Wind, L.Kind == 0 ? &Sp : nullptr, L.Kind == 0 ? &bSp : nullptr);
		if (bSp)
		{
			Splits[I] = L;
			Splits[I].D = Sp;
			HasSplit[I] = 1;
		}
		if (L.Kind == 0)
		{
			const FVector P = BRBToCm(L.D.P);
			float Gz;
			FVector3f Gn;
			uint8 Gs;
			if (Cx.IsValidIndex(L.Ctx) && Cx[L.Ctx].Ground(FVector2D(P.X, P.Y), Gz, Gn, Gs))
			{
				if (P.Z <= Gz)
				{
					L.bLanded = true;
					L.HitCm = FVector(P.X, P.Y, Gz + 0.1);
					L.HitN = FVector(Gn);
					L.Ctx = Gs;   // reuse: surface index of the landing
				}
			}
			else if (L.D.P.Z < L.D.Origin.Z - 3.f || L.D.Age > 8.f)
			{
				L.bDead = true;
			}
			// fine mist (< ~50 um) settles for minutes at a few mm/s: after MistSettleS it is deposited straight below
			if (!L.bLanded && !L.bDead && L.Bright <= 0.f && L.D.Age > MistSettleS && Cx.IsValidIndex(L.Ctx) && Cx[L.Ctx].Ground(FVector2D(P.X, P.Y), Gz, Gn, Gs))
			{
				L.bLanded = true;
				L.HitCm = FVector(P.X, P.Y, Gz + 0.1);
				L.HitN = FVector(Gn);
				L.Ctx = Gs;
			}
		}
		if (L.D.Age > 12.f || L.D.P.Z < L.D.Origin.Z - 60.f)
		{
			L.bDead = true;
		}
	});
	for (int32 I = 0; I < HasSplit.Num(); ++I)
	{
		if (HasSplit[I])
		{
			Live.Add(Splits[I]);
		}
	}
	Stats.SimMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
	// game thread: real traces for stain drops / bleed parcels / drips; landings
	const double T1 = FPlatformTime::Seconds();
	UWorld* W = GetWorld();
	int32 Traces = 0;
	for (int32 I = 0; I < Live.Num(); ++I)
	{
		FLive& L = Live[I];
		if (L.bDead)
		{
			continue;
		}
		if (L.Kind == 0)
		{
			if (L.bLanded)
			{
				const uint8 Si = static_cast<uint8>(FMath::Clamp(L.Ctx, 0, 255));
				Land(L, nullptr, Si, L.HitCm, L.HitN);
				L.bDead = true;
			}
			continue;
		}
		if (L.D.Delay > 0.f)
		{
			continue;
		}
		const FVector B = BRBToCm(L.D.P);
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBloodDrop), false);
		Q.bReturnPhysicalMaterial = true;
		if (L.Ignore.IsValid())
		{
			Q.AddIgnoredActor(L.Ignore.Get());
		}
		FHitResult H;
		++Traces;
		if (W && W->LineTraceSingleByChannel(H, L.PrevCm, B, ECC_Visibility, Q))
		{
			Land(L, &H, SurfIndex(SurfaceOf(H)), H.ImpactPoint, H.ImpactNormal);
			L.bDead = true;
		}
		else if (L.bDead || L.D.Age > 11.f)
		{
			if (FBRBloodLedger* Lg = Ledger(L.Ledger))
			{
				Lg->InFlightMl -= L.D.VolumeMl;
				Lg->LostMl += L.D.VolumeMl;
			}
			L.bDead = true;
		}
	}
	Live.RemoveAllSwap([](const FLive& L) { return L.bDead; }, EAllowShrinking::No);
	Stats.TraceMs = static_cast<float>((FPlatformTime::Seconds() - T1) * 1000.0);
	Stats.LiveDrops = Live.Num();
	Stats.LiveStainDrops = 0;
	for (const FLive& L : Live)
	{
		Stats.LiveStainDrops += L.Kind != 0 ? 1 : 0;
	}
}

void UBRBloodSubsystem::Land(FLive& L, const FHitResult* Hit, uint8 SurfIdx, const FVector& PosCm, const FVector& N)
{
	const BRBlood::FConfig& C = Config;
	const BRBlood::FSurface& S = C.Surfaces.IsValidIndex(SurfIdx) ? C.Surfaces[SurfIdx] : C.FindSurface(NAME_None);
	FBRBloodLedger* Lg = Ledger(L.Ledger);
	if (L.Kind >= 2 && Lg)
	{
		Lg->InFlightMl -= L.D.VolumeMl;
	}
	// a drop that lands on a human target paints that target (spatter / spurts on bodies and clothing)
	if (Hit)
	{
		if (ABRHumanTarget* Ht = Cast<ABRHumanTarget>(Hit->GetActor()))
		{
			if (UBRBloodComponent* Bc = Ht->FindComponentByClass<UBRBloodComponent>())
			{
				Bc->AddSurfaceBlood(Hit->ImpactPoint, Hit->BoneName, FMath::Max(L.D.VolumeMl, BRBlood::DropVolumeMl(L.D.D)));
			}
			if (L.Kind >= 2 && Lg)
			{
				Lg->OnBodyMl += L.D.VolumeMl;
			}
			Stats.LandBody += L.Kind == 1 ? 1 : 0;
			return;
		}
	}
	if (L.Kind == 1)
	{
		(N.Z > 0.5f ? Stats.LandFloor : Stats.LandWall) += 1;
		Stats.LandTissue += L.D.Pop == 7 ? 1 : 0;
	}
	const BRBlood::FStain St = BRBlood::StainShape(C, S, L.D.D, L.D.V, FVector3f(N));
	if (RecordLandings)
	{
		RecordLandings->Add({PosCm, BRBToCm(L.D.Origin), L.D.Pop, L.D.D, St.WidthM * 1000.f, L.Kind != 0});
	}
	const float PoolMin = static_cast<float>(Num(TEXT("pools.minPoolMl"), 0.5));
	if (L.Kind >= 2)
	{
		// bleeding volume: drips / spurt parcels on a floor-like surface feed pools; small ones / walls make stains
		if (N.Z > 0.55 && (L.Kind == 3 || L.D.VolumeMl >= PoolMin * 0.2f))
		{
			AddPoolVolume(PosCm, N, L.D.VolumeMl, S.Name, L.Ledger);
			// the impact itself still leaves a splash stain around the pool edge (drip crown)
			AddStain(PosCm, N, St, S, L.Kind);
			return;
		}
		if (Lg)
		{
			Lg->StainMl += L.D.VolumeMl;
		}
		AddStain(PosCm, N, St, S, L.Kind);
		return;
	}
	if (L.Kind == 1)
	{
		AddStain(PosCm, N, St, S, L.Kind, L.D.Pop == 7);
		return;
	}
	// visual drop on the height grid: a dot in the world blood render target
	AddDot(PosCm, St.WidthM * St.FinalScale, St.ThicknessM, L.D.Pop == 2 ? 0.7f : 1.f);
}

void UBRBloodSubsystem::AddStain(const FVector& PosCm, const FVector& N, const BRBlood::FStain& St, const BRBlood::FSurface& S, uint8 Kind, bool bTissue)
{
	// W5: on walls (no height-grid dots there) even small stains are real decals; only floors resolve micro stains into the world RT
	const float MinMm = static_cast<float>(Num(TEXT("stains.minDecalMm"), 2.0)) * (N.Z > 0.5 ? 1.f : static_cast<float>(Num(TEXT("stains.wallMinDecalK"), 0.9)));
	float LenMm = St.LengthM * 1000.f * St.FinalScale, WidMm = St.WidthM * 1000.f * St.FinalScale;
	float WallAlpha = 1.f;
	if (N.Z <= 0.5f && Kind < 2)
	{
		// W5: visibility exaggeration on walls, the same idea as the in-flight visualSizeK: fine stains (< 1 mm) are drawn up to x2.2 so a
		// forward-spatter field reads at 2 m (1 px = 1.5 mm); big stains (> 3 mm) keep their physical size
		const float Ex = FMath::Lerp(static_cast<float>(Num(TEXT("stains.wallSizeK"), 3.5)), 1.f, FMath::Clamp((WidMm - 1.f) / 3.f, 0.f, 1.f));
		LenMm *= Ex;
		WidMm *= Ex;
		WallAlpha = FMath::Clamp(WidMm / 1.8f, 0.65f, 1.f);
		LenMm = FMath::Max(LenMm, 1.8f);
		WidMm = FMath::Max(WidMm, 1.8f);   // walls have no world-RT dots: every spatter stain is a (tiny) decal
	}
	if (N.Z > 0.5f && WidMm < MinMm && Kind < 2)
	{
		AddDot(PosCm, St.WidthM * St.FinalScale, St.ThicknessM, 1.f);
		return;
	}
	UMaterialInterface* M = LoadMat(TEXT("stainMaterial"));
	if (!M)
	{
		AddDot(PosCm, St.WidthM * St.FinalScale, St.ThicknessM, 1.f);
		return;
	}
	const double Now = BloodTime();
	// merge into a fresh stain under it (spurt trains / repeated drips pool up rather than stacking decals)
	const float MergeCm = static_cast<float>(Num(TEXT("stains.mergeCm"), 1.5));
	for (FStainDecal& Sd : Stains)
	{
		if (Kind < 2 || bTissue)
		{
			break;   // W5: spatter (kind 1) never merges: 500 drops of a forward spray must stay 500 stains (only spurt trains / drips pool up)
		}
		if (!Sd.bFree && Sd.FadeStart < 0.0 && Now - Sd.T < 8.0 && FVector::DistSquared(Sd.Pos, PosCm) < FMath::Square(MergeCm + Sd.WidCm * 0.3f) &&
		    FVector::DotProduct(Sd.N, N) > 0.8)
		{
			Sd.VolumeMl += St.VolumeMl;
			const float Grow = FMath::Sqrt(FMath::Max(1.f, Sd.VolumeMl / FMath::Max(Sd.VolumeMl - St.VolumeMl, 1e-6f)));
			Sd.LenCm = FMath::Min(Sd.LenCm * Grow, 40.f);
			Sd.WidCm = FMath::Min(Sd.WidCm * Grow, 40.f);
			if (Sd.Decal)
			{
				Sd.Decal->DecalSize = FVector(2.0, Sd.LenCm * 0.5 / 0.62, Sd.WidCm * 0.5 / 0.62);
				Sd.Decal->MarkRenderStateDirty();
			}
			return;
		}
	}
	const int32 PoolN = FMath::Clamp(static_cast<int32>(Num(TEXT("stains.decalPool"), 400) * FMath::Lerp(0.5f, 1.f, GetBudgetScale())), 50, 2000);
	if (Stains.Num() < PoolN)
	{
		FStainDecal Sd;
		Sd.Decal = MakeDecal(M, 2);
		Stains.Add(Sd);
	}
	// slot: a free one, else the oldest (it was fading)
	int32 Slot = INDEX_NONE;
	for (int32 K = 0; K < Stains.Num(); ++K)
	{
		const int32 I = (StainCursor + K) % Stains.Num();
		if (Stains[I].bFree)
		{
			Slot = I;
			break;
		}
	}
	if (Slot == INDEX_NONE)
	{
		double Oldest = 1e30;
		for (int32 I = 0; I < Stains.Num(); ++I)
		{
			if (Stains[I].T < Oldest)
			{
				Oldest = Stains[I].T;
				Slot = I;
			}
		}
	}
	if (Slot == INDEX_NONE || !Stains[Slot].Decal)
	{
		return;
	}
	StainCursor = (Slot + 1) % FMath::Max(1, Stains.Num());
	FStainDecal& Sd = Stains[Slot];
	Sd.bFree = false;
	Sd.T = Now;
	Sd.FadeStart = -1.0;
	Sd.Pos = PosCm;
	Sd.N = N;
	Sd.VolumeMl = St.VolumeMl;
	Sd.Thick = St.ThicknessM;
	Sd.LenCm = FMath::Max(LenMm, MinMm) * 0.1f;
	Sd.WidCm = FMath::Max(WidMm, MinMm) * 0.1f;
	// atlas cell (T_BRB_Stains 4 x 4): 0-3 round, 4-7 spines (count), 8-9 tail, 10-11 scalloped, 12-13 soft, 14 gush, 15 drip crown
	int32 Cell;
	const int32 V = Rng.RandRange(0, 1);
	if (Kind == 3)
	{
		Cell = 15;
	}
	else if (St.bSoft)
	{
		Cell = 12 + V;
	}
	else if (St.bTail)
	{
		Cell = 8 + V;
	}
	else if (St.Spines > 0)
	{
		Cell = St.Spines <= 6 ? 4 : (St.Spines <= 10 ? 5 : (St.Spines <= 16 ? 6 : 7));
	}
	else if (S.Roughness > 0.6f)
	{
		Cell = 10 + V;
	}
	else
	{
		Cell = Rng.RandRange(0, 3);
	}
	if (Kind == 2 && Sd.WidCm > 1.5f)
	{
		Cell = 14;
	}
	Sd.Cell = static_cast<float>(Cell) + (bTissue ? 32.f : 0.f);   // >= 32: tissue fleck (M_BRB_StainV2 colours it pink-grey)
	// decal frame: X into the surface, Y along the long axis (the tail end), the atlas core ellipse fills ~62 % of a cell
	const FVector Long = FVector(St.LongAxis);
	const FRotator Rot = FRotationMatrix::MakeFromXY(-N, Long.IsNearlyZero() ? FVector::CrossProduct(N, FVector::RightVector) : Long).Rotator();
	Sd.Decal->DecalSize = FVector(2.0, Sd.LenCm * 0.5 / 0.62, Sd.WidCm * 0.5 / 0.62);
	Sd.Decal->SetWorldLocationAndRotation(PosCm, Rot);
	// DecalColor: R atlas cell + 16 x soft flag, G deposit time (shader clock), B thickness (um), A opacity
	Sd.Decal->SetDecalColor(FLinearColor(Sd.Cell + (St.bSoft ? 16.f : 0.f), static_cast<float>(Now), FMath::Clamp(St.ThicknessM * 1e6f, 1.f, 3000.f), N.Z > 0.5 ? 1.f : WallAlpha));   // W5: wall stains below the minimum size are drawn at the minimum, fainter
	Sd.Decal->SetVisibility(true);
	// keep a headroom of fading decals: start fading the oldest when the pool is nearly full (report: pool with fade)
	int32 Used = 0;
	for (const FStainDecal& X : Stains)
	{
		Used += X.bFree ? 0 : 1;
	}
	if (Stains.Num() >= PoolN && Used > PoolN - 16)
	{
		double Oldest = 1e30;
		int32 Oi = INDEX_NONE;
		for (int32 I = 0; I < Stains.Num(); ++I)
		{
			if (!Stains[I].bFree && Stains[I].FadeStart < 0.0 && Stains[I].T < Oldest)
			{
				Oldest = Stains[I].T;
				Oi = I;
			}
		}
		if (Oi != INDEX_NONE)
		{
			Stains[Oi].FadeStart = Now;
		}
	}
}

// ─── world blood render targets ─────────────────────────────────────────────────────────────────────────────────────
int32 UBRBloodSubsystem::FindOrMakeZone(const FVector& PosCm, bool bMake)
{
	for (int32 I = 0; I < Zones.Num(); ++I)
	{
		const FZone& Z = Zones[I];
		if (PosCm.X >= Z.Min.X && PosCm.Y >= Z.Min.Y && PosCm.X < Z.Min.X + Z.Size && PosCm.Y < Z.Min.Y + Z.Size && FMath::Abs(PosCm.Z - Z.Z) < 250.0)
		{
			return I;
		}
	}
	const int32 MaxZones = static_cast<int32>(Num(TEXT("stains.worldRT.maxZones"), 8));
	UMaterialInterface* M = LoadMat(TEXT("zoneMaterial"));
	if (!bMake || Zones.Num() >= MaxZones || !M || !EnsureHost())
	{
		return INDEX_NONE;
	}
	FZone Z;
	Z.Size = static_cast<float>(Num(TEXT("stains.worldRT.zoneSizeM"), 4.0)) * BRBCmPerM;
	const int32 Res = FMath::Clamp(static_cast<int32>(Num(TEXT("stains.worldRT.resolution"), 1024)), 128, 4096);
	Z.Min = FVector2D(FMath::GridSnap(PosCm.X, 50.0) - Z.Size * 0.5, FMath::GridSnap(PosCm.Y, 50.0) - Z.Size * 0.5);
	Z.Z = static_cast<float>(PosCm.Z);
	Z.RT = UKismetRenderingLibrary::CreateRenderTarget2D(this, Res, Res, RTF_RGBA16f, FLinearColor(0, 0, 0, 0), false);
	if (!Z.RT)
	{
		return INDEX_NONE;
	}
	Z.RT->AddressX = TA_Clamp;
	Z.RT->AddressY = TA_Clamp;
	Z.Mid = UMaterialInstanceDynamic::Create(M, Host);
	Z.Mid->SetTextureParameterValue(TEXT("ZoneRT"), Z.RT);
	Z.Mid->SetVectorParameterValue(TEXT("ZoneMin"), FLinearColor(static_cast<float>(Z.Min.X), static_cast<float>(Z.Min.Y), Z.Size, 0.f));
	Z.Decal = MakeDecal(Z.Mid, 0);
	if (Z.Decal)
	{
		const float H = static_cast<float>(Num(TEXT("stains.worldRT.heightM"), 3.0)) * BRBCmPerM;
		Z.Decal->DecalSize = FVector(H * 0.5f, Z.Size * 0.5f, Z.Size * 0.5f);
		Z.Decal->SetWorldLocationAndRotation(FVector(Z.Min.X + Z.Size * 0.5, Z.Min.Y + Z.Size * 0.5, Z.Z), FRotator(-90.f, 0.f, 0.f));
	}
	Keep.Add(Z.RT);
	Keep.Add(Z.Mid);
	return Zones.Add(Z);
}

void UBRBloodSubsystem::AddDot(const FVector& PosCm, float StainDiamM, float ThickM, float Alpha)
{
	const int32 Zi = FindOrMakeZone(PosCm, true);
	if (Zi == INDEX_NONE)
	{
		return;
	}
	FZone& Z = Zones[Zi];
	FDot D;
	D.UV = FVector2D((PosCm.X - Z.Min.X) / Z.Size, (PosCm.Y - Z.Min.Y) / Z.Size);
	D.RadiusUV = FMath::Max(StainDiamM * BRBCmPerM * 0.5f / Z.Size, 0.5f / 1024.f);
	D.Thick = ThickM;
	D.Alpha = Alpha;
	if (Z.Pending.Num() < 20000)
	{
		Z.Pending.Add(D);
	}
}

void UBRBloodSubsystem::FlushZones()
{
	Stats.ZoneDotsLastFrame = 0;
	UMaterialInterface* DotM = nullptr;
	for (FZone& Z : Zones)
	{
		if (Z.Pending.Num() == 0 || !Z.RT)
		{
			continue;
		}
		if (!DotM)
		{
			DotM = LoadMat(TEXT("dotMaterial"));
			if (!DotM)
			{
				Z.Pending.Reset();
				continue;
			}
		}
		UCanvas* Canvas = nullptr;
		FVector2D Size;
		FDrawToRenderTargetContext Ctx;
		UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(this, Z.RT, Canvas, Size, Ctx);
		if (Canvas)
		{
			// the dot material writes (coverage, BloodTime, thickness) from the MPC clock; per-dot thickness / alpha in the
			// vertex colour (8-bit, sRGB-encoded by the canvas: pre-decoded here)
			TArray<FCanvasUVTri> Tris;
			Tris.Reserve(Z.Pending.Num() * 2);
			for (const FDot& D : Z.Pending)
			{
				const FVector2D C = D.UV * Size;
				const float R = FMath::Max(static_cast<float>(D.RadiusUV * Size.X), 0.75f);
				const float Th = FMath::Clamp(D.Thick * 1e5f / 30.f, 0.f, 1.f);   // 0..300 um -> 0..1
				const FLinearColor Col = FLinearColor::FromSRGBColor(FColor(static_cast<uint8>(Th * 255.f), 0, 0, static_cast<uint8>(FMath::Clamp(D.Alpha, 0.f, 1.f) * 255.f)));
				const FVector2D P00 = C + FVector2D(-R, -R), P10 = C + FVector2D(R, -R), P01 = C + FVector2D(-R, R), P11 = C + FVector2D(R, R);
				FCanvasUVTri A;
				A.V0_Pos = P00; A.V1_Pos = P10; A.V2_Pos = P11;
				A.V0_UV = FVector2D(0, 0); A.V1_UV = FVector2D(1, 0); A.V2_UV = FVector2D(1, 1);
				A.V0_Color = A.V1_Color = A.V2_Color = Col;
				FCanvasUVTri B;
				B.V0_Pos = P00; B.V1_Pos = P11; B.V2_Pos = P01;
				B.V0_UV = FVector2D(0, 0); B.V1_UV = FVector2D(1, 1); B.V2_UV = FVector2D(0, 1);
				B.V0_Color = B.V1_Color = B.V2_Color = Col;
				Tris.Add(A);
				Tris.Add(B);
			}
			Canvas->K2_DrawMaterialTriangle(DotM, Tris);
		}
		UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(this, Ctx);
		Stats.ZoneDotsLastFrame += Z.Pending.Num();
		Z.Pending.Reset();
	}
}

// ─── pools ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBloodSubsystem::AddPoolVolume(const FVector& PosCm, const FVector& Normal, float Ml, FName Surface, int32 InLedger)
{
	if (Ml <= 0.f)
	{
		return;
	}
	if (FBRBloodLedger* Lg = Ledger(InLedger))
	{
		Lg->PoolMl += Ml;
	}
	const float MergeCm = static_cast<float>(Num(TEXT("pools.mergeCm"), 12.0));
	int32 Best = INDEX_NONE;
	double BestD = 1e30;
	for (int32 I = 0; I < Pools.Num(); ++I)
	{
		const FPool& P = Pools[I];
		const double R = FMath::Sqrt(P.S.AreaM2 / UE_DOUBLE_PI) * BRBCmPerM;
		const double D = FVector::Dist2D(P.Pos, PosCm);
		if (D < R + MergeCm && FMath::Abs(P.Pos.Z - PosCm.Z) < 25.0 && D < BestD)
		{
			BestD = D;
			Best = I;
		}
	}
	const int32 MaxPools = static_cast<int32>(Num(TEXT("pools.maxPools"), 48));
	if (Best == INDEX_NONE && Pools.Num() >= MaxPools)
	{
		for (int32 I = 0; I < Pools.Num(); ++I)
		{
			const double D = FVector::Dist(Pools[I].Pos, PosCm);
			if (D < BestD)
			{
				BestD = D;
				Best = I;
			}
		}
	}
	if (Best == INDEX_NONE)
	{
		FPool P;
		P.Pos = PosCm;
		P.N = Normal.GetSafeNormal();
		P.Surf = Surface;
		P.T0 = BloodTime();
		P.Ledger = InLedger;
		P.Decal = MakeDecal(LoadMat(TEXT("poolMaterial")), 1);
		if (P.Decal)
		{
			// W5 BLOODFX: on a slope the puddle runs downhill (decal Y = the downhill direction, stretched in TickPools)
			const FVector Down = (FVector::DownVector - P.N * FVector::DotProduct(FVector::DownVector, P.N));
			P.DownhillSlope = Down.IsNearlyZero(0.02) ? 0.f : static_cast<float>(Down.Size() / FMath::Max(P.N.Z, 0.2));
			P.Decal->SetWorldLocationAndRotation(PosCm, FRotationMatrix::MakeFromXY(-P.N, Down.IsNearlyZero(0.02) ? FVector::CrossProduct(P.N, FVector::RightVector) : Down.GetSafeNormal()).Rotator());
			P.Decal->DecalSize = FVector(4.0, 1.0, 1.0);
		}
		Best = Pools.Add(P);
	}
	FPool& P = Pools[Best];
	// the pool's centre drifts toward where the volume arrives (volume-weighted)
	const double W = Ml / FMath::Max(P.S.AddedMl + P.PendingMl + Ml, 1e-6);
	P.Pos = FMath::Lerp(P.Pos, PosCm, W);
	P.PendingMl += Ml;
}

void UBRBloodSubsystem::TickPools(float Dt)
{
	const BRBlood::FConfig& C = Config;
	const float Ts = FMath::Max(0.f, CVarBloodTimeScale.GetValueOnGameThread());
	PoolTickT += Dt;
	const bool bVisual = PoolTickT > 0.2f;
	if (bVisual)
	{
		PoolTickT = 0.f;
	}
	Stats.Pools = Pools.Num();
	Stats.PoolMl = 0.0;
	Stats.PoolAreaM2 = 0.0;
	const double Now = BloodTime();
	for (FPool& P : Pools)
	{
		const BRBlood::FSurface& S = C.FindSurface(P.Surf);
		BRBlood::StepPool(C, S, P.S, P.PendingMl, Dt * Ts);
		P.PendingMl = 0.0;
		Stats.PoolMl += P.S.VolumeMl;
		Stats.PoolAreaM2 += P.S.AreaM2;
		if (bVisual && P.Decal)
		{
			const float R = static_cast<float>(FMath::Sqrt(P.S.AreaM2 / UE_DOUBLE_PI) * BRBCmPerM);
			if (FMath::Abs(R - P.LastRadius) > FMath::Max(0.05f, P.LastRadius * 0.01f))
			{
				P.LastRadius = R;
				// the puddle shader (W5) draws an irregular, lobed outline of mean radius ~0.68 of the unit disc: box = 1.47 R, stretched
				// downhill on a slope (area kept: Y x s^0.5, Z / s^0.5; capillary pools on a 10 deg slope run ~1.3 : 1)
				const float St = 1.f + FMath::Min(2.2f * P.DownhillSlope, 0.7f);
				P.Decal->DecalSize = FVector(4.0, R * 1.47f * FMath::Sqrt(St), R * 1.47f / FMath::Sqrt(St));
				P.Decal->MarkRenderStateDirty();
			}
			const double Thick = P.S.AreaM2 > 0.0 ? (P.S.VolumeMl * 1e-6) / P.S.AreaM2 : 0.0;
			const float Dry = BRBlood::DryFraction(C.Pool, static_cast<float>(FMath::Max(Thick, 1e-5)), static_cast<float>(P.S.AgeS));
			const float Abs = static_cast<float>(P.S.AbsorbedMl / FMath::Max(P.S.AddedMl, 1e-6));
			const bool bSerum = P.S.AddedMl > C.Pool.SerumMinMl && P.S.AgeS > C.Pool.ClotOnsetS;
			// DecalColor: R deposit time (shader clock; HbO2 age), G dry fraction, B absorbed fraction, A serum fringe
			P.Decal->SetDecalColor(FLinearColor(static_cast<float>(P.T0), Dry, Abs, bSerum ? 1.f : 0.f));
		}
	}
	// stain fades
	const float FadeS = static_cast<float>(Num(TEXT("stains.fadeS"), 2.5));
	for (FStainDecal& Sd : Stains)
	{
		if (!Sd.bFree && Sd.FadeStart >= 0.0 && Sd.Decal)
		{
			const float A = 1.f - static_cast<float>((Now - Sd.FadeStart) / FMath::Max(0.1f, FadeS));
			if (A <= 0.f)
			{
				Sd.bFree = true;
				Sd.Decal->SetVisibility(false);
			}
			else
			{
				Sd.Decal->SetDecalColor(FLinearColor(Sd.Cell, static_cast<float>(Sd.T), FMath::Clamp(Sd.Thick * 1e6f, 1.f, 3000.f), A));
			}
		}
	}
	Stats.Decals = 0;
	for (const FStainDecal& Sd : Stains)
	{
		Stats.Decals += Sd.bFree ? 0 : 1;
	}
	Stats.Zones = Zones.Num();
}

void UBRBloodSubsystem::AdvancePools(double Seconds)
{
	const double Step = 1.0;
	for (FPool& P : Pools)
	{
		const BRBlood::FSurface& S = Config.FindSurface(P.Surf);
		for (double T = 0.0; T < Seconds; T += Step)
		{
			BRBlood::StepPool(Config, S, P.S, 0.0, FMath::Min(Step, Seconds - T));
		}
		P.LastRadius = -1.f;
	}
	PoolTickT = 1.f;
}

FString UBRBloodSubsystem::DescribePools() const
{
	FString S;
	for (int32 I = 0; I < Pools.Num(); ++I)
	{
		const FPool& P = Pools[I];
		S += FString::Printf(TEXT("pool %d %s: added %.1f mL, liquid %.1f, absorbed %.1f, evap %.2f, area %.0f cm2 (r %.1f cm), age %.0f s\n"), I, *P.Surf.ToString(),
		                     P.S.AddedMl, P.S.VolumeMl, P.S.AbsorbedMl, P.S.EvaporatedMl, P.S.AreaM2 * 1e4, FMath::Sqrt(P.S.AreaM2 / UE_DOUBLE_PI) * 100.0, P.S.AgeS);
	}
	return S;
}

// ─── rendering of the drops in flight ───────────────────────────────────────────────────────────────────────────────
void UBRBloodSubsystem::RenderDrops()
{
	if (!DropIsm)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	FVector Cam = FVector::ZeroVector;
	float PixRad = 0.0015f;
	if (APlayerController* Pc = GetWorld()->GetFirstPlayerController())
	{
		if (Pc->PlayerCameraManager)
		{
			Cam = Pc->PlayerCameraManager->GetCameraLocation();
		}
	}
	if (const UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		PixRad = FMath::Max(Fx->ViewPixelRad, 1e-5f);
	}
	const float SizeK = static_cast<float>(Num(TEXT("spatter.visualSizeK"), 2.5));
	const float Shutter = static_cast<float>(Num(TEXT("spatter.streakShutterS"), 1.0 / 240.0));
	const float MinPix = static_cast<float>(Num(TEXT("spatter.minPixels"), 1.8));
	const float AlphaFloor = static_cast<float>(Num(TEXT("spatter.alphaFloor"), 0.22));
	const float MaxStreakCm = static_cast<float>(Num(TEXT("spatter.maxStreakCm"), 40.0));
	float MeshScale = 1.f;
	for (const FName& T : DropIsm->ComponentTags)
	{
		const FString Ts = T.ToString();
		if (Ts.StartsWith(TEXT("BRBMeshScale=")))
		{
			MeshScale = FCString::Atof(*Ts.Mid(13));
		}
	}
	TArray<FTransform> Xf;
	TArray<float> Cd;
	Xf.Reserve(Live.Num());
	Cd.Reserve(Live.Num() * 2);
	for (const FLive& L : Live)
	{
		if (L.bDead || L.Bright <= 0.f || L.D.Delay > 0.f)
		{
			continue;
		}
		const FVector P = BRBToCm(L.D.P);
		const float Dist = static_cast<float>(FVector::Dist(P, Cam));
		// W5 BLOODFX: the visual size boost (sub-pixel mist / micro drops stay visible) fades out for real drops: a 4.6 mm drip is drawn
		// 4.6 mm, not 11 mm (they looked like dark marbles close up). 0.5 mm and below: full K, 2 mm and above: K = 1.
		const float DMm = L.D.D * 1000.f;
		const float KEff = FMath::Lerp(SizeK, 1.f, FMath::Clamp((DMm - 0.5f) / 1.5f, 0.f, 1.f));
		const float Phys = L.D.D * BRBCmPerM * KEff;                  // cm
		const float MinW = Dist * PixRad * MinPix;
		const float Wd = FMath::Max(Phys, MinW);
		const float Sp = L.D.V.Size() * BRBCmPerM;
		const float Len = FMath::Min(FMath::Max(Wd, Sp * Shutter), FMath::Max(MaxStreakCm, Wd));
		// W5 BLOODFX: coverage-preserving alpha (a sub-pixel drop is a fainter pixel) but never below AlphaFloor, and streaks are
		// capped: 2000 drops at 20-45 m/s were ~1 px wide, 20 cm long, alpha 0.03 = invisible; real high-speed spray reads as a
		// cloud of short bright-red streaks
		const float Alpha = FMath::Clamp((Phys / Wd) * (Phys / Wd) * (Wd / Len) * 1.6f, AlphaFloor, 1.f);
		const FVector Dir = Sp > 1.f ? FVector(L.D.V / L.D.V.Size()) : FVector::UpVector;
		Xf.Add(FTransform(FRotationMatrix::MakeFromX(Dir).ToQuat(), P - Dir * (Len * 0.5f), FVector(Len, Wd, Wd) * MeshScale));
		Cd.Add(Alpha);
		Cd.Add(L.Bright);
	}
	const int32 N = Xf.Num();
	int32 Have = DropIsm->GetInstanceCount();
	if (N > Have)
	{
		TArray<FTransform> Add;
		Add.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1e-4)), FMath::Max(N - Have, 64));
		DropIsm->AddInstances(Add, false, false, false);
		Have = DropIsm->GetInstanceCount();
	}
	const int32 Upd = FMath::Min(FMath::Max(N, IsmUsed), Have);
	for (int32 I = N; I < Upd; ++I)
	{
		Xf.Add(FTransform(FQuat::Identity, FVector(0, 0, -1e5), FVector(1e-4)));
		Cd.Add(0.f);
		Cd.Add(0.f);
	}
	if (Upd > 0)
	{
		// incremental instance updates only (as the FX subsystem does): MarkRenderStateDirty every frame would rebuild the
		// whole ISM scene proxy per frame
		DropIsm->BatchUpdateInstancesTransforms(0, TArrayView<const FTransform>(Xf.GetData(), Upd), true, false, true);
		DropIsm->SetCustomData(0, Upd - 1, TConstArrayView<float>(Cd.GetData(), Upd * 2), false);
	}
	IsmUsed = N;
	if (N == 0 && Have > 1024)
	{
		DropIsm->ClearInstances();
		IsmUsed = 0;
	}
	Stats.RenderMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
}

// ─── tick ───────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRBloodSubsystem::Tick(float DeltaTime)
{
	if (!GetWorld() || !GetWorld()->IsGameWorld())
	{
		return;
	}
	LoadCfgIfChanged();
	const double TickT0 = FPlatformTime::Seconds();
	Stats.FrameMs = Stats.FrameMs <= 0.f ? DeltaTime * 1000.f : FMath::Lerp(Stats.FrameMs, DeltaTime * 1000.f, 0.05f);
	Stats.FrameMaxMs = FMath::Max(Stats.FrameMaxMs, DeltaTime * 1000.f);
	const float Dt = FMath::Clamp(DeltaTime, 0.f, 0.05f);
	if (Mpc)
	{
		UKismetMaterialLibrary::SetScalarParameterValue(this, Mpc, TEXT("BloodTime"), static_cast<float>(BloodTime()));
		UKismetMaterialLibrary::SetScalarParameterValue(this, Mpc, TEXT("Humidity"), Config.Ageing.Humidity);
		UKismetMaterialLibrary::SetScalarParameterValue(this, Mpc, TEXT("TempC"), Config.Ageing.TempC);
	}
	const double Ta = FPlatformTime::Seconds();
	SimDrops(Dt);
	const double Tb = FPlatformTime::Seconds();
	FlushZones();
	const double Tc = FPlatformTime::Seconds();
	TickPools(DeltaTime);
	const double Td = FPlatformTime::Seconds();
	if (Live.Num() > 0 || IsmUsed > 0)
	{
		RenderDrops();
	}
	const double Te = FPlatformTime::Seconds();
	Stats.TickMs = static_cast<float>((Te - TickT0) * 1000.0);
	Stats.TickMaxMs = FMath::Max(Stats.TickMaxMs, Stats.TickMs);
	if (Stats.TickMs > 8.f)
	{
		UE_LOG(LogBRBlood, Warning, TEXT("BRBLOOD slow tick %.1f ms: sim+traces %.1f, zones %.1f (%d dots), pools / decals %.1f, drop render %.1f (%d drops), other %.1f"), Stats.TickMs,
		       (Tb - Ta) * 1000.0, (Tc - Tb) * 1000.0, Stats.ZoneDotsLastFrame, (Td - Tc) * 1000.0, (Te - Td) * 1000.0, Live.Num(), (Ta - TickT0) * 1000.0);
	}
	// pos-map textures for finished bakes
	for (auto& KV : Maps)
	{
		if (!KV.Value.Tex && KV.Value.Map.IsValid() && KV.Value.Map->bReady.load())
		{
			const double Tt = FPlatformTime::Seconds();
			KV.Value.Tex = BRBlood::CreatePosMapTexture(*KV.Value.Map, this);
			UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD posmap texture created in %.1f ms"), (FPlatformTime::Seconds() - Tt) * 1000.0);
			if (KV.Value.Tex)
			{
				Keep.Add(KV.Value.Tex);
				const BRBlood::FPosMap& M = *KV.Value.Map;
				UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD posmap %s: %d^2, %d tris, %d covered + %d gutter texels (%.1f %%), UV overlap %d texels (%.2f %% of covered), %.0f cm2, bake %.1f ms"),
				       *M.MeshName.ToString(), M.Res, M.Tris.Num() / 3, M.Covered, M.Gutter, 100.f * M.Covered / (M.Res * M.Res), M.OverlapTexels,
				       100.f * M.OverlapTexels / FMath::Max(1, M.Covered), M.AreaCm2, M.BakeMs);
				UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD posmap inputs: %s"), *M.InputInfo.Left(3000));
				FString Ov;
				for (int32 I = 0; I < M.OverlapByInput.Num() && I < M.InputNames.Num(); ++I)
				{
					Ov += FString::Printf(TEXT("%s %d, "), *M.InputNames[I], M.OverlapByInput[I]);
				}
				UE_LOG(LogBRBlood, Log, TEXT("BRBLOOD posmap overlap texels by mesh: %s"), *Ov);
			}
		}
	}
}

bool UBRBloodSubsystem::GetPosMap(const TArray<BRBlood::FBakeInput>& Inputs, const FString& Key, TSharedPtr<BRBlood::FPosMap, ESPMode::ThreadSafe>& OutMap, UTexture2D*& OutTex, int32 Res)
{
	OutTex = nullptr;
	FMapEntry* E = Maps.Find(Key);
	if (!E && Inputs.Num() == 0)
	{
		return false;   // lookup only (the bake was never started for this key)
	}
	if (!E)
	{
		FMapEntry N;
		N.Map = BRBlood::StartPosMapBake(Inputs, FName(*Key.Left(120)), Res, static_cast<int32>(Num(TEXT("masks.dilateTexels"), 6)));
		E = &Maps.Add(Key, N);
		if (!N.Map.IsValid())
		{
			UE_LOG(LogBRBlood, Warning, TEXT("BRBLOOD posmap %s: no mesh data (cooked build?) - masks disabled for it"), *Key);
		}
	}
	OutMap = E->Map;
	OutTex = E->Tex;
	return E->Map.IsValid() && E->Map->bReady.load() && E->Tex;
}

void UBRBloodSubsystem::ClearAll()
{
	for (FLive& L : Live)
	{
		if (FBRBloodLedger* Lg = Ledger(L.Ledger))
		{
			Lg->InFlightMl -= L.Kind >= 2 ? L.D.VolumeMl : 0.f;
		}
	}
	Live.Reset();
	Stats.LiveDrops = Stats.LiveStainDrops = 0;   // SimDrops (which counts them) does not run without live drops
	for (FStainDecal& Sd : Stains)
	{
		Sd.bFree = true;
		if (Sd.Decal)
		{
			Sd.Decal->SetVisibility(false);
		}
	}
	for (FZone& Z : Zones)
	{
		if (Z.Decal)
		{
			Z.Decal->DestroyComponent();
		}
		Keep.Remove(Z.RT);
		Keep.Remove(Z.Mid);
	}
	Zones.Reset();
	for (FPool& P : Pools)
	{
		if (P.Decal)
		{
			P.Decal->DestroyComponent();
		}
	}
	Pools.Reset();
	Ctxs.Reset();
	AgeOffsetS = 0.0;
	if (DropIsm)
	{
		DropIsm->ClearInstances();
	}
	IsmUsed = 0;
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
static FAutoConsoleCommandWithWorldAndArgs GBloodStats(TEXT("br.blood.Stats"), TEXT("br.blood.Stats: live drops, decals, pools, zones, ledgers, timings."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UBRBloodSubsystem* B = UBRBloodSubsystem::Get(W);
		if (!B)
		{
			return;
		}
		const UBRBloodSubsystem::FStats S = B->GetStats();
		UE_LOG(LogBRBlood, Display, TEXT("BRBLOOD stats: drops %d (stain %d), decals %d, pools %d (%.1f mL liquid, %.0f cm2), zones %d, last spatter %d+%d drops %.2f ms, sim %.2f ms, traces %.2f ms, render %.2f ms, budget %.2f | blood tick %.2f ms (max %.2f since last stats), frame %.1f ms (max %.1f) = %.0f FPS"),
		       S.LiveDrops, S.LiveStainDrops, S.Decals, S.Pools, S.PoolMl, S.PoolAreaM2 * 1e4, S.Zones, S.LastSpatterVisual, S.LastSpatterStain, S.LastSpatterMs, S.SimMs,
		       S.TraceMs, S.RenderMs, B->GetBudgetScale(), S.TickMs, S.TickMaxMs, S.FrameMs, S.FrameMaxMs, S.FrameMs > 0.f ? 1000.f / S.FrameMs : 0.f);
		UE_LOG(LogBRBlood, Display, TEXT("BRBLOOD spatter landings (traced stain drops): wall %d, floor %d, body %d, tissue flecks %d"), S.LandWall, S.LandFloor, S.LandBody, S.LandTissue);
		B->ResetPeaks();
		const FString P = B->DescribePools();
		TArray<FString> Lines;
		P.ParseIntoArrayLines(Lines);
		for (const FString& L : Lines)
		{
			UE_LOG(LogBRBlood, Display, TEXT("BRBLOOD %s"), *L);
		}
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (UBRBloodComponent* C = It->FindComponentByClass<UBRBloodComponent>())
			{
				UE_LOG(LogBRBlood, Display, TEXT("BRBLOOD %s"), *C->Describe());
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBloodClear(TEXT("br.blood.Clear"), TEXT("br.blood.Clear: removes all world blood (drops, stains, pools, zones)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		if (UBRBloodSubsystem* B = UBRBloodSubsystem::Get(W))
		{
			B->ClearAll();
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBloodAge(TEXT("br.blood.Age"), TEXT("br.blood.Age <minutes>: advances the blood clock (pools spread, dry, HbO2 ages) by N minutes."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
		UBRBloodSubsystem* B = UBRBloodSubsystem::Get(W);
		if (!B || Args.Num() < 1)
		{
			return;
		}
		const double S = FCString::Atod(*Args[0]) * 60.0;
		B->AgeOffsetS += S;
		// pools integrate the skipped time in 1 s steps (spreading / absorption / evaporation)
		B->AdvancePools(S);
		UE_LOG(LogBRBlood, Display, TEXT("BRBLOOD clock +%.0f s (offset %.0f s)"), S, B->AgeOffsetS);
	}));

// W5 BLOODFX: br.blood.SurfaceMap x0 y0 x1 y1 [step cm]: logs the stain surface class under a grid (find gravel / grass / soil for tests)
static FAutoConsoleCommandWithWorldAndArgs GBloodSurfaceMap(TEXT("br.blood.SurfaceMap"), TEXT("br.blood.SurfaceMap <x0> <y0> <x1> <y1> [step cm = 200]: stain surface classes (g grass, v gravel, s soil, c concrete, w wood, m metal, ? other)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) {
		UBRBloodSubsystem* Sub = W ? W->GetSubsystem<UBRBloodSubsystem>() : nullptr;
		if (!Sub || A.Num() < 4)
		{
			return;
		}
		const float X0 = FCString::Atof(*A[0]), Y0 = FCString::Atof(*A[1]), X1 = FCString::Atof(*A[2]), Y1 = FCString::Atof(*A[3]);
		const float Step = FMath::Max(50.f, A.Num() > 4 ? FCString::Atof(*A[4]) : 200.f);
		for (float Y = Y0; Y <= Y1; Y += Step)
		{
			FString Row;
			for (float X = X0; X <= X1; X += Step)
			{
				FHitResult H;
				FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBloodSurfMap), false);
				Q.bReturnPhysicalMaterial = true;
				TCHAR Ch = TEXT('.');
				if (W->LineTraceSingleByChannel(H, FVector(X, Y, 3000), FVector(X, Y, -500), ECC_Visibility, Q))
				{
					const FString N = Sub->SurfaceNameOf(H).ToString();
					Ch = N == TEXT("grass") ? TEXT('g') : N == TEXT("gravel") ? TEXT('v') : N == TEXT("soil") ? TEXT('s') : N == TEXT("concrete") ? TEXT('c') : N == TEXT("wood") ? TEXT('w') : N == TEXT("metal") ? TEXT('m') : TEXT('?');
				}
				Row.AppendChar(Ch);
			}
			UE_LOG(LogBRBlood, Display, TEXT("BRBLOOD surfmap y=%.0f: %s"), Y, *Row);
		}
	}));
