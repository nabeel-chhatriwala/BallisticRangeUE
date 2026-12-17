// BRFxSubsystemVfx.cpp — W2 VFX (phase 3): tier-1 mesh-particle debris + volumetric-fog haze for UBRFxSubsystem.
//
// Debris = real 3D chips / splinters / shards / flakes / clods / slivers (/Game/BRDestruction/VFX/Meshes/SM_BRV_*, made by
// ue_scripts/destruction_vfx/gen_meshes.py) drawn through one UInstancedStaticMeshComponent per mesh variant with the opaque
// (dither-masked) DefaultLit M_BRV_Debris: lit by the sun / sky / Lumen like every other surface, so they are dark in shade and
// right at every time of day (the old lit-translucent sprite chips read ~2x bright and glowed in shadow).
//
// Simulation (worker thread, UE::Tasks; the game thread joins it at the next Tick and pushes the result -> one frame behind):
//   gravity, physical quadratic drag from size / shape / density relative to the game wind, tumbling (angular velocity),
//   flutter for flakes, collision with the struck surface plane (no chip goes back through the wall) and with a height field
//   of async downward traces around the impact (ground, table tops, sandbag tops), restitution + friction per material,
//   settling: a slow piece eases onto its flattest face and stays (RestLife), then dithers out. Landing ticks (rate-limited).
// Instances: per-ISM slot pools (grow-only); only the dirty slot range is sent (delta updates, never MarkRenderStateDirty).
#include "Weapon/BRFxSubsystem.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Tasks/Task.h"
#include "WorldCollision.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogBRVfx, Log, All);

static TAutoConsoleVariable<int32> CVarVfxMaxDebris(TEXT("br.vfx.MaxDebris"), 4000, TEXT("Cap of live mesh-debris pieces (oldest settled pieces go first)."));
static TAutoConsoleVariable<int32> CVarVfxDebrisShadows(TEXT("br.vfx.DebrisShadows"), 1, TEXT("Mesh debris casts shadows (VSM)."));
static TAutoConsoleVariable<int32> CVarVfxDustLit(TEXT("br.vfx.DustLit"), 1,
	TEXT("Dust lighting: 1 = forward per-pixel lighting with per-pixel VSM sun shadows (M_BRV_Dust), 0 = classic volumetric translucency lighting (A/B)."));
static TAutoConsoleVariable<int32> CVarVfxFog(TEXT("br.vfx.Fog"), 0,
	TEXT("EXPERIMENTAL: lingering haze also injected into the volumetric fog (Volume-domain sphere). Off: in 5.8 the mesh voxelization fills the whole bounding box (hard-edged blocks)."));
static TAutoConsoleVariable<int32> CVarVfxThreaded(TEXT("br.vfx.Threaded"), 1, TEXT("Simulate mesh debris on a worker thread (0 = on the game thread)."));
// W11 FLOAT: the struck surface's plane (a table top, a crate lid) held chips up out to 120-150 cm, past the edge of the
// real surface: chips slid and rested on an invisible shelf in mid-air. An up-facing plane now holds a chip only where the
// height field shows that surface under it.
static TAutoConsoleVariable<int32> CVarVfxPlaneEdge(TEXT("br.vfx.PlaneEdge"), 1, TEXT("W11 FLOAT: 1 (default) = an up-facing impact plane holds debris only over the real surface; 0 = old (an invisible shelf past the edge)."));
// W11 FLOAT: a resting chip / clod / flake lies on a height field traced once when it was thrown (reused 8 s for nearby
// hits): a person standing there, a table top, a tree's branches, the ground before the crater. When that goes the chips
// hung in the air for their whole rest life (20-25 s: "a cloud of rocks in the sky"). Resting pieces are now re-checked
// against the world (round robin) and fall again onto what is really under them.
static TAutoConsoleVariable<int32> CVarVfxRestCheck(TEXT("br.vfx.RestCheck"), 1, TEXT("W11 FLOAT: 1 (default) = resting debris is re-checked against the world and falls when its floor is gone; 0 = old (rests on the height field it was thrown with)."));
static TAutoConsoleVariable<int32> CVarVfxRestCheckN(TEXT("br.vfx.RestCheckN"), 16, TEXT("W11 FLOAT: resting debris pieces re-checked per frame (line traces, ~2-4 us each; 1000 resting pieces = each one about once a second at 60 fps)."));
static int32 GBRVfxRestCursor = 0;
static int32 GBRVfxRestDropped = 0;   // W11 FLOAT: pieces that fell again (br.vfx.Stats / logs)
static TAutoConsoleVariable<float> CVarVfxRestLife(TEXT("br.vfx.RestLifeScale"), 1.0f, TEXT("Multiplier of how long settled debris stays."));

namespace BRVfxImpl
{
const TCHAR* GFamilyName[] = {TEXT("chip"), TEXT("splinter"), TEXT("shard"), TEXT("flake"), TEXT("clod"), TEXT("sliver")};
constexpr int32 GMaxVariants = 8;
constexpr int32 GGridN = 7;
constexpr int32 GMaxFog = 24;
constexpr float GGrav = 981.0f;

FORCEINLINE uint32 Hash(uint32 X)
{
	X ^= X >> 16; X *= 0x7feb352dU; X ^= X >> 15; X *= 0x846ca68bU; X ^= X >> 16;
	return X;
}
FORCEINLINE float Rand01(uint32& S) { S = Hash(S + 0x9e3779b9U); return (S & 0xffffff) / 16777216.0f; }
}
using namespace BRVfxImpl;

// ─── shared state ─────────────────────────────────────────────────────────────────────────────────────────────────────
struct UBRFxSubsystem::FCollCtx
{
	FVector P0 = FVector::ZeroVector, N = FVector::UpVector;
	float PlaneR = 0.0f;
	float X0 = 0.0f, Y0 = 0.0f, Cell = 1.0f;
	int32 Gn = 0;
	TArray<float> H;               // written by the async-trace callbacks (GT) before bReady
	int32 Done = 0;                // GT only
	std::atomic<bool> bReady{false};
	float Fallback = -1e9f;

	/** Top surface below P (cm): the nearest grid cell if it is not above the piece, else the fallback ground. */
	float FloorAt(const FVector& P, float Above) const
	{
		if (Gn > 0 && bReady.load(std::memory_order_acquire))
		{
			const int32 Ix = FMath::Clamp(FMath::RoundToInt((P.X - X0) / Cell), 0, Gn - 1);
			const int32 Iy = FMath::Clamp(FMath::RoundToInt((P.Y - Y0) / Cell), 0, Gn - 1);
			const float Hc = H[Iy * Gn + Ix];
			if (Hc > -1e8f && Hc <= P.Z + Above)
			{
				return Hc;
			}
		}
		return Fallback;
	}
};

struct UBRFxSubsystem::FDebris
{
	FVector P = FVector::ZeroVector, V = FVector::ZeroVector, W = FVector::ZeroVector;   // cm, cm/s, rad/s (world axis * rate)
	FQuat Q = FQuat::Identity, RestQ = FQuat::Identity;
	float Age = 0.0f, Life = 6.0f, RestLife = 20.0f, RestT = 0.0f;
	float Scale = 0.1f, HalfThin = 0.2f, HalfLong = 0.5f;
	float DragQ = 0.0f;            // quadratic drag 1/cm
	float Rest = 0.3f, Fric = 0.5f, Flutter = 0.0f, Phase = 0.0f;
	FVector FlatAxis = FVector::UpVector;   // mesh-local thinnest axis
	FLinearColor C = FLinearColor::Gray;
	float Rough = 0.8f, Metal = 0.0f, Spec = 0.5f, Heat = 0.0f, HeatDecay = 3.0f;
	TSharedPtr<FCollCtx, ESPMode::ThreadSafe> Ctx;
	FName Sound;
	uint32 Seed = 1;
	int32 Ism = 0, Slot = -1;
	float Fade = 1.0f;
	uint8 State = 0;               // 0 flying, 1 settling, 2 resting, 3 dead
	bool bPlaneSide = true;
	bool bDirty = true;
	double Born = 0.0;
};

struct UBRFxSubsystem::FDebrisState
{
	struct FPool { TArray<int32> Free; int32 Count = 0; };
	struct FOut { TArray<FTransform> Xf; TArray<float> Cd; int32 Lo = MAX_int32, Hi = -1; };
	struct FLand { FVector P; float Speed; float Size; FName Sound; };
	struct FCtxRec { TWeakPtr<FCollCtx, ESPMode::ThreadSafe> Ctx; FVector P; FVector N; float Half; double T; };

	TArray<FDebris> Items;         // worker-owned while bTask
	TArray<FDebris> Pending;       // GT
	TArray<FPool> Pools;           // GT
	TArray<FOut> Out;              // worker writes, GT reads after join
	TArray<FIntPoint> Freed;       // (ism, slot) worker -> GT
	TArray<FLand> Lands;           // worker -> GT
	TMap<int32, TSharedPtr<FCollCtx, ESPMode::ThreadSafe>> CtxById;   // GT handles (dropped after a while)
	TArray<FCtxRec> Recent;        // GT reuse list
	int32 NextCtx = 1;
	UE::Tasks::FTask Task;
	bool bTask = false;
	float WorkerMs = 0.0f;
	int32 Live = 0;
	uint32 Seed = 12345;

	void Join()
	{
		if (bTask)
		{
			Task.Wait();
			bTask = false;
		}
	}
};

// ─── host ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRFxSubsystem::EnsureDebrisHost()
{
	if (DebrisState.IsValid() && DebrisIsm.Num() > 0)
	{
		return true;
	}
	if (bDebrisHostFailed || !EnsureHost())
	{
		return false;
	}
	UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRDestruction/VFX/M_BRV_Debris.M_BRV_Debris"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Mat)
	{
		UE_LOG(LogBRVfx, Warning, TEXT("BRVFX: /Game/BRDestruction/VFX content missing (run ue_scripts/destruction_vfx/run_build.sh) - mesh debris off"));
		bDebrisHostFailed = true;
		return false;
	}
	if (!DebrisState.IsValid())
	{
		DebrisState = MakeShared<FDebrisState, ESPMode::ThreadSafe>();
	}
	DebrisMeshes.Reset();
	DebrisIsm.Reset();
	for (int32 F = 0; F < DNumFamilies; ++F)
	{
		FamilyMeshes[F].Reset();
		for (int32 V = 0; V < GMaxVariants; ++V)
		{
			const FString N = FString::Printf(TEXT("SM_BRV_%s_%d"), GFamilyName[F], V);
			UStaticMesh* M = LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Game/BRDestruction/VFX/Meshes/%s.%s"), *N, *N), nullptr, LOAD_NoWarn | LOAD_Quiet);
			if (!M)
			{
				break;
			}
			const FBox B = M->GetBoundingBox();
			const FVector E = B.GetSize();
			FDebrisMesh D;
			D.Ext = FMath::Max(E.GetMax(), 0.01f);
			D.HalfThin = E.GetMin() * 0.5f;
			D.HalfLong = D.Ext * 0.5f;
			D.FlatAxis = E.X <= E.Y && E.X <= E.Z ? FVector::XAxisVector : (E.Y <= E.Z ? FVector::YAxisVector : FVector::ZAxisVector);
			UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Host, FName(*FString::Printf(TEXT("FxDebris_%s"), *N)));
			C->SetMobility(EComponentMobility::Movable);
			C->SetupAttachment(Host->GetRootComponent());
			C->SetStaticMesh(M);
			C->NumCustomDataFloats = 8;
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetCastShadow(CVarVfxDebrisShadows.GetValueOnGameThread() != 0);
			C->bReceivesDecals = false;
			C->SetGenerateOverlapEvents(false);
			C->bAffectDistanceFieldLighting = false;
			C->bVisibleInRayTracing = false;
			C->SetCanEverAffectNavigation(false);
			C->SetMaterial(0, Mat);
			C->RegisterComponent();
			D.Ism = DebrisIsm.Add(C);
			FamilyMeshes[F].Add(DebrisMeshes.Add(D));
		}
	}
	if (DebrisIsm.Num() == 0)
	{
		bDebrisHostFailed = true;
		return false;
	}
	DebrisState->Pools.SetNum(DebrisIsm.Num());
	DebrisState->Out.SetNum(DebrisIsm.Num());
	// dust material variants for the A/B switch
	DustMats.Reset();
	for (const TCHAR* N : {TEXT("MI_BRV_Puff"), TEXT("MI_BRV_Haze"), TEXT("MI_BRV_PuffVol"), TEXT("MI_BRV_HazeVol")})
	{
		DustMats.Add(LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/BRDestruction/VFX/%s.%s"), N, N), nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	UE_LOG(LogBRVfx, Display, TEXT("BRVFX: debris host ready: %d meshes (chip %d splinter %d shard %d flake %d clod %d sliver %d)"), DebrisMeshes.Num(),
	       FamilyMeshes[DChip].Num(), FamilyMeshes[DSplinter].Num(), FamilyMeshes[DShard].Num(), FamilyMeshes[DFlake].Num(), FamilyMeshes[DClod].Num(),
	       FamilyMeshes[DSliver].Num());
	return true;
}

void UBRFxSubsystem::ApplyDustLighting()
{
	const int32 Want = CVarVfxDustLit.GetValueOnGameThread() != 0 ? 1 : 0;
	if (Want == DustLitApplied || DustMats.Num() < 4 || !Ism.IsValidIndex(KHaze))
	{
		return;
	}
	UMaterialInterface* Puff = DustMats[Want ? 0 : 2];
	UMaterialInterface* Haze = DustMats[Want ? 1 : 3];
	if (Puff && Ism[KPuff])
	{
		Ism[KPuff]->SetMaterial(0, Puff);
	}
	if (Haze && Ism[KHaze])
	{
		Ism[KHaze]->SetMaterial(0, Haze);
	}
	DustLitApplied = Want;
}

// ─── collision contexts ───────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRFxSubsystem::MakeCollisionContext(const FVector& P, const FVector& NIn, float PlaneRadiusCm, float GridHalfCm, float FallbackGroundZ)
{
	UWorld* W = GetWorld();
	if (!W || !EnsureDebrisHost())
	{
		return -1;
	}
	FDebrisState& S = *DebrisState;
	const double Now = W->GetTimeSeconds();
	const FVector N = NIn.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	// reuse a recent context of the same surface (rapid fire on one spot = one set of traces)
	for (int32 I = S.Recent.Num() - 1; I >= 0; --I)
	{
		FDebrisState::FCtxRec& R = S.Recent[I];
		if (Now - R.T > 8.0 || !R.Ctx.IsValid())
		{
			S.Recent.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		if (FVector::DistSquared(R.P, P) < 100.0f * 100.0f && FVector::DotProduct(R.N, N) > 0.9f && R.Half >= GridHalfCm * 0.75f)
		{
			if (TSharedPtr<FCollCtx, ESPMode::ThreadSafe> C = R.Ctx.Pin())
			{
				const int32 Id = S.NextCtx++;
				S.CtxById.Add(Id, C);
				return Id;
			}
		}
	}
	TSharedPtr<FCollCtx, ESPMode::ThreadSafe> C = MakeShared<FCollCtx, ESPMode::ThreadSafe>();
	C->P0 = P;
	C->N = N;
	C->PlaneR = PlaneRadiusCm;
	C->Fallback = FallbackGroundZ > -1e8f ? FallbackGroundZ : P.Z - 3000.0f;
	if (GridHalfCm > 1.0f)
	{
		C->Gn = GGridN;
		C->Cell = 2.0f * GridHalfCm / (GGridN - 1);
		C->X0 = P.X - GridHalfCm;
		C->Y0 = P.Y - GridHalfCm;
		C->H.Init(-1e9f, GGridN * GGridN);
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRVfxGrid), false);
		if (const APlayerController* Pc = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(Pc->GetPawn());
		}
		TWeakPtr<FCollCtx, ESPMode::ThreadSafe> Weak = C;
		const float Z0 = P.Z + 30.0f;
		for (int32 Iy = 0; Iy < GGridN; ++Iy)
		{
			for (int32 Ix = 0; Ix < GGridN; ++Ix)
			{
				const int32 Index = Iy * GGridN + Ix;
				const FVector A(C->X0 + Ix * C->Cell, C->Y0 + Iy * C->Cell, Z0);
				FTraceDelegate D;
				D.BindLambda([Weak, Index](const FTraceHandle&, FTraceDatum& Datum)
				{
					if (TSharedPtr<FCollCtx, ESPMode::ThreadSafe> Cx = Weak.Pin())
					{
						for (const FHitResult& H : Datum.OutHits)
						{
							if (H.bBlockingHit)
							{
								Cx->H[Index] = H.ImpactPoint.Z;
								break;
							}
						}
						if (++Cx->Done >= Cx->Gn * Cx->Gn)
						{
							Cx->bReady.store(true, std::memory_order_release);
						}
					}
				});
				W->AsyncLineTraceByChannel(EAsyncTraceType::Single, A, A - FVector(0.0, 0.0, 5000.0), ECC_Visibility, Q, FCollisionResponseParams::DefaultResponseParam, &D);
			}
		}
	}
	const int32 Id = S.NextCtx++;
	S.CtxById.Add(Id, C);
	S.Recent.Add({C, P, N, GridHalfCm, Now});
	return Id;
}

// ─── emission (game thread -> pending) ────────────────────────────────────────────────────────────────────────────────
void UBRFxSubsystem::EmitDebris(const FDebrisEmit& E, const FVector& Origin, const FVector& DirIn, int32 CtxId)
{
	if (E.Count <= 0 || !EnsureDebrisHost())
	{
		return;
	}
	FDebrisState& S = *DebrisState;
	const TArray<int32>& Meshes = FamilyMeshes[E.Family < DNumFamilies ? E.Family : DChip].Num() ? FamilyMeshes[E.Family < DNumFamilies ? E.Family : DChip] : FamilyMeshes[DChip];
	if (Meshes.Num() == 0)
	{
		return;
	}
	TSharedPtr<FCollCtx, ESPMode::ThreadSafe> Ctx;
	if (const TSharedPtr<FCollCtx, ESPMode::ThreadSafe>* C = S.CtxById.Find(CtxId))
	{
		Ctx = *C;
	}
	const FVector Z = DirIn.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	FVector X = FVector::CrossProduct(Z, FVector::UpVector).GetSafeNormal();
	if (X.IsNearlyZero())
	{
		X = FVector::CrossProduct(Z, FVector::ForwardVector).GetSafeNormal();
	}
	const FVector Y = FVector::CrossProduct(Z, X);
	const int32 Cap = FMath::Max(100, CVarVfxMaxDebris.GetValueOnGameThread());
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const float RestScale = FMath::Max(0.05f, CVarVfxRestLife.GetValueOnGameThread());
	for (int32 I = 0; I < E.Count && S.Pending.Num() < Cap; ++I)
	{
		const FDebrisMesh& M = DebrisMeshes[Meshes[Rng.RandRange(0, Meshes.Num() - 1)]];
		FDebris D;
		const float Sz = FMath::Max(0.05f, E.SizeCm * FMath::Lerp(1.0f - E.SizeRand, 1.0f + E.SizeRand, FMath::Pow(Rng.FRand(), FMath::Max(0.2f, E.SizePow))));
		D.Scale = Sz / M.Ext;
		D.HalfThin = M.HalfThin * D.Scale;
		D.HalfLong = M.HalfLong * D.Scale;
		D.FlatAxis = M.FlatAxis;
		D.Ism = M.Ism;
		// physical quadratic drag: a = 0.5 rho_air Cd A v^2 / m ~ 0.6 Cd / (rho * t) per metre, t = effective thickness
		const float ThickM = FMath::Max(0.0002f, D.HalfThin * 2.0f * 0.01f * (E.Flutter > 0.0f ? 1.0f : 1.6f));
		D.DragQ = 0.6f * (E.Flutter > 0.0f ? 1.6f : 1.0f) / (FMath::Max(50.0f, E.Density) * ThickM) * 0.01f * E.DragK;   // 1/cm
		// direction: cone about Dir
		const float Phi = Rng.FRandRange(0.0f, 2.0f * PI);
		const float Cz = FMath::Lerp(1.0f, FMath::Cos(E.Spread), Rng.FRand());
		const float Sr = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Cz * Cz));
		const FVector Dd = (Z * Cz + (X * FMath::Cos(Phi) + Y * FMath::Sin(Phi)) * Sr + E.Lift).GetSafeNormal();
		const float Sp = FMath::Lerp(E.SpeedMin, E.SpeedMax, FMath::Pow(Rng.FRand(), E.SpeedPow)) * 100.0f;
		D.P = Origin + FMath::VRand() * (E.PosJitterCm * Rng.FRand());
		D.V = Dd * Sp;
		D.Q = FQuat(FMath::VRand(), Rng.FRandRange(0.0f, 2.0f * PI));
		D.W = FMath::VRand() * Rng.FRandRange(E.SpinMin, E.SpinMax);
		D.Life = E.FlightLife * Rng.FRandRange(0.8f, 1.2f);
		D.RestLife = E.RestLife * RestScale * (1.0f + E.LifeRand * Rng.FRandRange(-1.0f, 1.0f));
		D.Rest = E.Restitution;
		D.Fric = E.Friction;
		D.Flutter = E.Flutter * 100.0f * Rng.FRandRange(0.6f, 1.4f);
		D.Phase = Rng.FRandRange(0.0f, 2.0f * PI);
		const float Cr = 1.0f + E.ColorRand * Rng.FRandRange(-1.0f, 1.0f);
		D.C = FLinearColor(E.Color.R * Cr, E.Color.G * Cr, E.Color.B * Cr);
		D.Rough = E.Roughness;
		D.Metal = E.Metallic;
		D.Spec = E.Specular;
		D.Heat = E.Heat;
		D.HeatDecay = E.HeatDecay;
		D.Ctx = Ctx;
		D.Sound = E.Sound;
		D.Seed = Rng.GetUnsignedInt() | 1u;
		D.bPlaneSide = !Ctx.IsValid() || FVector::DotProduct(D.P - Ctx->P0, Ctx->N) >= -0.5f;
		D.Born = Now;
		S.Pending.Add(MoveTemp(D));
	}
}

void UBRFxSubsystem::SpawnDebrisParticles(FName MaterialId, uint8 Archetype, const FVector& PosCm, const FVector& VelCms, float SizeCm, int32 Count)
{
	const EBRDestMat A = static_cast<EBRDestMat>(FMath::Min<uint8>(Archetype, static_cast<uint8>(EBRDestMat::Soil)));
	const FBRMaterialDef& M = BRData::ResolveMaterial(MaterialId, A);
	FDebrisEmit E;
	const FString Fam = BRData::Str(M.Json, TEXT("fx.debris.family"), TEXT(""));
	uint8 F = DChip;
	switch (A)
	{
	case EBRDestMat::Wood: case EBRDestMat::Foliage: F = DSplinter; break;
	case EBRDestMat::Glass: F = DShard; break;
	case EBRDestMat::Ceramic: F = DShard; break;
	case EBRDestMat::SheetMetal: case EBRDestMat::SteelPlate: F = DSliver; break;
	case EBRDestMat::Soil: F = DClod; break;
	case EBRDestMat::Soft: F = DFlake; break;
	default: break;
	}
	for (int32 I = 0; I < DNumFamilies; ++I)
	{
		if (Fam.Equals(GFamilyName[I], ESearchCase::IgnoreCase))
		{
			F = static_cast<uint8>(I);
		}
	}
	E.Family = F;
	E.Count = FMath::Clamp(Count, 1, 400);
	E.SizeCm = FMath::Clamp(SizeCm, 0.2f, 12.0f);
	E.SizeRand = 0.4f;
	const float Sp = VelCms.Size() / 100.0f;
	E.SpeedMin = Sp * 0.6f;
	E.SpeedMax = Sp * 1.2f + 0.5f;
	E.Spread = 0.5f;
	E.Restitution = static_cast<float>(BRData::Num(M.Json, TEXT("fx.debris.restitution"), 0.3));
	E.Friction = static_cast<float>(BRData::Num(M.Json, TEXT("fx.debris.friction"), 0.5));
	E.Density = M.Json.IsValid() ? static_cast<float>(BRData::Num(M.Json, TEXT("density"), 2000.0)) : 2000.0f;
	E.Color = BRData::Color(M.Json, TEXT("fx.debris.color"), M.InteriorColor);
	E.Roughness = static_cast<float>(BRData::Num(M.Json, TEXT("fx.debris.roughness"), 0.85));
	E.Metallic = static_cast<float>(BRData::Num(M.Json, TEXT("fx.debris.metallic"), 0.0));
	E.RestLife = static_cast<float>(BRData::Num(M.Json, TEXT("fx.debris.life"), 25.0));
	E.Sound = FName(*BRData::Str(M.Json, TEXT("sound.debris"), TEXT("")));
	const float G = GroundBelow(PosCm + FVector(0, 0, 10.0f), 3000.0f);
	const int32 Ctx = MakeCollisionContext(PosCm, FVector::UpVector, 0.0f, 250.0f, G);
	EmitDebris(E, PosCm, VelCms.IsNearlyZero() ? FVector::UpVector : VelCms.GetSafeNormal(), Ctx);
}

// ─── worker simulation ────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRVfxImpl
{
struct FSimIn
{
	float Dt = 0.016f;
	FVector Wind = FVector::ZeroVector;   // cm/s
	int32 Cap = 4000;
	TArray<int32> PoolCount;
};

/** One step of every piece + the render data of every pool slot. Runs on a worker (no UObject access). */
template <typename TState, typename TDebris>
void SimulateDebris(TState& S, const FSimIn& In)
{
	const double T0 = FPlatformTime::Seconds();
	const float Dt = In.Dt;
	const int32 NumIsm = In.PoolCount.Num();
	for (int32 K = 0; K < NumIsm; ++K)
	{
		auto& O = S.Out[K];
		const int32 Cnt = In.PoolCount[K];
		if (O.Xf.Num() < Cnt)
		{
			const int32 Old = O.Xf.Num();
			O.Xf.SetNum(Cnt);
			O.Cd.SetNumZeroed(Cnt * 8);
			for (int32 I = Old; I < Cnt; ++I)
			{
				O.Xf[I] = FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1e-3f));   // hidden until written
			}
		}
		O.Lo = MAX_int32;
		O.Hi = -1;
	}
	S.Freed.Reset();
	S.Lands.Reset();
	// over the cap: the oldest settled pieces go first
	int32 Live = S.Items.Num();
	if (Live > In.Cap)
	{
		TArray<int32> Order;
		Order.Reserve(Live);
		for (int32 I = 0; I < Live; ++I)
		{
			Order.Add(I);
		}
		Order.Sort([&S](int32 A, int32 B)
		{
			const TDebris& Da = S.Items[A];
			const TDebris& Db = S.Items[B];
			if ((Da.State == 2) != (Db.State == 2))
			{
				return Da.State == 2;
			}
			return Da.Born < Db.Born;
		});
		for (int32 I = 0; I < Live - In.Cap; ++I)
		{
			S.Items[Order[I]].State = 3;
		}
	}
	const FVector Up = FVector::UpVector;
	for (TDebris& D : S.Items)
	{
		if (D.State == 3)
		{
			continue;
		}
		D.Age += Dt;
		bool bMoved = D.bDirty;
		D.bDirty = false;
		if (D.State == 2)
		{
			// resting: only the fade at the end of its life changes anything
			if (D.Age >= D.Life)
			{
				D.State = 3;
				continue;
			}
			const float F = FMath::Clamp((D.Life - D.Age) / 1.2f, 0.0f, 1.0f);
			if (FMath::Abs(F - D.Fade) > 0.04f || (F == 0.0f && D.Fade != 0.0f))
			{
				D.Fade = F;
				bMoved = true;
			}
		}
		else if (D.State == 1)
		{
			// settling: ease onto the flattest face
			D.RestT += Dt;
			D.Q = FQuat::Slerp(D.Q, D.RestQ, 1.0f - FMath::Exp(-Dt * 18.0f));
			const FVector A = D.Q.RotateVector(D.FlatAxis);
			const float Z = D.Ctx.IsValid() ? D.Ctx->FloorAt(D.P, D.HalfLong + 5.0f) : D.P.Z - D.HalfThin;
			D.P.Z = FMath::Lerp(D.P.Z, Z + D.HalfThin * FMath::Max(0.3f, FMath::Abs(A.Z)), 1.0f - FMath::Exp(-Dt * 18.0f));
			if (D.RestT > 0.3f)
			{
				D.Q = D.RestQ;
				D.State = 2;
				D.Life = D.Age + D.RestLife;
			}
			bMoved = true;
		}
		else
		{
			if (D.Age >= D.Life)
			{
				D.State = 3;
				continue;
			}
			// flight: gravity, quadratic drag relative to the wind, flutter, tumble
			const FVector Rel = D.V - In.Wind;
			const float RelS = Rel.Size();
			D.V -= Rel * FMath::Min(1.0f, D.DragQ * RelS * Dt);
			D.V.Z -= GGrav * Dt;
			if (D.Flutter > 0.0f)
			{
				D.Phase += Dt * (6.0f + 4.0f * Rand01(D.Seed) * 0.1f);
				const FVector Sway(FMath::Cos(D.Phase * 0.7f + D.Seed * 1e-9f), FMath::Sin(D.Phase * 0.9f), 0.0f);
				D.V += Sway * (FMath::Sin(D.Phase) * D.Flutter * Dt);
			}
			D.P += D.V * Dt;
			const float Wm = D.W.Size();
			if (Wm > 1e-3f)
			{
				D.Q = (FQuat(D.W / Wm, Wm * Dt) * D.Q).GetNormalized();
			}
			bMoved = true;
			const auto* C = D.Ctx.Get();
			float Hit = 0.0f;
			// the struck surface (wall / plate / ground plane) near the impact
			bool bPlaneHere = true;
			if (C && C->PlaneR > 0.0f && D.bPlaneSide && C->N.Z > 0.7f && C->Gn > 0 && CVarVfxPlaneEdge.GetValueOnAnyThread() != 0 && C->bReady.load(std::memory_order_acquire))
			{
				// W11 FLOAT: the height-field cell under the chip must be the struck surface (within 4 cm of the plane there)
				const int32 Ix = FMath::Clamp(FMath::RoundToInt((D.P.X - C->X0) / C->Cell), 0, C->Gn - 1);
				const int32 Iy = FMath::Clamp(FMath::RoundToInt((D.P.Y - C->Y0) / C->Cell), 0, C->Gn - 1);
				const float Hc = C->H[Iy * C->Gn + Ix];
				const float Pz = C->P0.Z - ((D.P.X - C->P0.X) * C->N.X + (D.P.Y - C->P0.Y) * C->N.Y) / C->N.Z;
				const bool bInGrid = D.P.X >= C->X0 - 0.5f * C->Cell && D.P.Y >= C->Y0 - 0.5f * C->Cell && D.P.X <= C->X0 + (C->Gn - 0.5f) * C->Cell && D.P.Y <= C->Y0 + (C->Gn - 0.5f) * C->Cell;
				bPlaneHere = !bInGrid || (Hc > -1e8f && FMath::Abs(Hc - Pz) < 4.0f);
			}
			if (C && C->PlaneR > 0.0f && D.bPlaneSide && bPlaneHere)
			{
				const FVector Rp = D.P - C->P0;
				const float Dn = FVector::DotProduct(Rp, C->N);
				if (Dn < D.HalfThin && (Rp - C->N * Dn).SizeSquared() < C->PlaneR * C->PlaneR && Dn > -50.0f)
				{
					D.P += C->N * (D.HalfThin - Dn);
					const float Vn = FVector::DotProduct(D.V, C->N);
					if (Vn < 0.0f)
					{
						Hit = -Vn;
						const FVector Vt = D.V - C->N * Vn;
						D.V = Vt * (1.0f - D.Fric * 0.6f) - C->N * (Vn * D.Rest);
						D.W = D.W * 0.5f + FVector(Rand01(D.Seed) - 0.5f, Rand01(D.Seed) - 0.5f, Rand01(D.Seed) - 0.5f) * (Hit * 0.02f);
					}
				}
			}
			// top surfaces below (height field) / the ground under the impact
			const float Floor = C ? C->FloorAt(D.P, D.HalfLong + 5.0f) : -1e9f;
			if (D.P.Z - D.HalfThin < Floor + 0.5f)
			{
				D.P.Z = Floor + D.HalfThin;
				if (D.V.Z < 0.0f)
				{
					const float Vn = -D.V.Z;
					Hit = FMath::Max(Hit, Vn);
					D.V.Z = Vn * D.Rest * Rand01(D.Seed) * 1.4f;
					D.V.X *= 1.0f - D.Fric;
					D.V.Y *= 1.0f - D.Fric;
					D.W = D.W * 0.45f + FVector(Rand01(D.Seed) - 0.5f, Rand01(D.Seed) - 0.5f, Rand01(D.Seed) - 0.5f) * (Vn * 0.03f);
				}
				if (D.V.Size() < 35.0f || D.Flutter > 0.0f || D.Rest <= 0.01f)
				{
					// at rest: ease onto the flattest face (keeps its heading)
					const FVector A = D.Q.RotateVector(D.FlatAxis);
					const FVector Tgt = A.Z >= 0.0f ? Up : -Up;
					D.RestQ = (FQuat::FindBetweenNormals(A, Tgt) * D.Q).GetNormalized();
					D.State = 1;
					D.RestT = 0.0f;
					D.V = FVector::ZeroVector;
					D.W = FVector::ZeroVector;
				}
			}
			if (Hit > 250.0f && !D.Sound.IsNone() && D.HalfLong > 0.4f && S.Lands.Num() < 16)
			{
				S.Lands.Add({D.P, Hit / 100.0f, D.HalfLong * 2.0f, D.Sound});
			}
			// fading out at the end of a flight that never settled (fell off the height field)
			D.Fade = FMath::Clamp((D.Life - D.Age) / 0.5f, 0.0f, 1.0f);
		}
		if (bMoved && In.PoolCount.IsValidIndex(D.Ism) && D.Slot >= 0 && D.Slot < In.PoolCount[D.Ism])
		{
			auto& O = S.Out[D.Ism];
			O.Xf[D.Slot] = FTransform(D.Q, D.P, FVector(D.Scale));
			float* Cd = &O.Cd[D.Slot * 8];
			Cd[0] = D.C.R; Cd[1] = D.C.G; Cd[2] = D.C.B;
			Cd[3] = D.Rough; Cd[4] = D.Metal; Cd[5] = D.Fade; Cd[6] = D.Spec;
			Cd[7] = D.Heat > 0.0f ? D.Heat * FMath::Exp(-D.HeatDecay * D.Age) : 0.0f;
			O.Lo = FMath::Min(O.Lo, D.Slot);
			O.Hi = FMath::Max(O.Hi, D.Slot);
		}
	}
	// dead: hide the slot (tiny, faded) and hand it back
	for (int32 I = S.Items.Num() - 1; I >= 0; --I)
	{
		TDebris& D = S.Items[I];
		if (D.State != 3)
		{
			continue;
		}
		if (In.PoolCount.IsValidIndex(D.Ism) && D.Slot >= 0 && D.Slot < In.PoolCount[D.Ism])
		{
			auto& O = S.Out[D.Ism];
			O.Xf[D.Slot] = FTransform(FQuat::Identity, D.P, FVector(1e-3f));
			FMemory::Memzero(&O.Cd[D.Slot * 8], 8 * sizeof(float));
			O.Lo = FMath::Min(O.Lo, D.Slot);
			O.Hi = FMath::Max(O.Hi, D.Slot);
			S.Freed.Add(FIntPoint(D.Ism, D.Slot));
		}
		S.Items.RemoveAtSwap(I, EAllowShrinking::No);
	}
	S.Live = S.Items.Num();
	S.WorkerMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
}
}

// ─── game-thread side: join, push, merge, launch ──────────────────────────────────────────────────────────────────────
void UBRFxSubsystem::TickDebris(float Dt)
{
	if (!DebrisState.IsValid())
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	FDebrisState& S = *DebrisState;
	S.Join();
	ApplyDustLighting();
	// 1. push the worker's result (dirty slot ranges only)
	const bool bShadows = CVarVfxDebrisShadows.GetValueOnGameThread() != 0;
	for (int32 K = 0; K < DebrisIsm.Num() && K < S.Out.Num(); ++K)
	{
		UInstancedStaticMeshComponent* C = DebrisIsm[K];
		FDebrisState::FOut& O = S.Out[K];
		if (!C)
		{
			continue;
		}
		if (C->CastShadow != bShadows)
		{
			C->SetCastShadow(bShadows);
		}
		if (O.Hi < O.Lo)
		{
			continue;
		}
		const int32 Need = FMath::Min(O.Hi + 1, O.Xf.Num());
		const int32 Have = C->GetInstanceCount();
		if (Need > Have)
		{
			TArray<FTransform> Add;
			Add.Init(FTransform(FQuat::Identity, FVector::ZeroVector, FVector(1e-3)), Need - Have);
			C->AddInstances(Add, false, false, false);
		}
		const int32 Lo = O.Lo, Hi = FMath::Min(O.Hi, Need - 1);
		if (Hi >= Lo)
		{
			C->BatchUpdateInstancesTransforms(Lo, TArrayView<const FTransform>(O.Xf.GetData() + Lo, Hi - Lo + 1), false, false, true);
			C->SetCustomData(Lo, Hi, TConstArrayView<float>(O.Cd.GetData() + Lo * 8, (Hi - Lo + 1) * 8), false);
		}
		O.Lo = MAX_int32;
		O.Hi = -1;
	}
	// 2. landing ticks (grit patter / shard tinkle), rate-limited
	for (const FDebrisState::FLand& L : S.Lands)
	{
		if (AllowContactSound(L.P, 0.08f, FMath::Clamp(L.Size * 4.0f, 20.0f, 80.0f), 10))
		{
			const float DistM = FVector::Dist(ListenerPos(), L.P) / 100.0f;
			const float Vol = FMath::Clamp(L.Speed / 8.0f, 0.04f, 0.5f) * FMath::Clamp(L.Size / 3.0f, 0.2f, 1.0f);
			const float Pitch = FMath::Clamp(FMath::Pow(3.0f / FMath::Max(L.Size, 0.3f), 0.2f), 0.8f, 1.6f);
			Play3D(L.Sound.ToString(), L.P, Vol, Pitch, DistM / 343.0f, true);
		}
	}
	S.Lands.Reset();
	// 3. free the slots of dead pieces, merge the new ones (slot assignment)
	for (const FIntPoint& F : S.Freed)
	{
		if (S.Pools.IsValidIndex(F.X))
		{
			S.Pools[F.X].Free.Add(F.Y);
		}
	}
	S.Freed.Reset();
	for (FDebris& D : S.Pending)
	{
		FDebrisState::FPool& P = S.Pools[D.Ism];
		D.Slot = P.Free.Num() ? P.Free.Pop(EAllowShrinking::No) : P.Count++;
		D.bDirty = true;
		S.Items.Add(MoveTemp(D));
	}
	S.Pending.Reset();
	DebrisLive = S.Items.Num();
	VfxWorkerMs = S.WorkerMs;
	// drop context handles older than a few seconds (pieces keep their own references)
	if (S.CtxById.Num() > 64)
	{
		TArray<int32> Ids;
		S.CtxById.GetKeys(Ids);
		Ids.Sort();
		for (int32 I = 0; I < Ids.Num() - 32; ++I)
		{
			S.CtxById.Remove(Ids[I]);
		}
	}
	// W11 FLOAT: resting pieces whose floor went (see CVarVfxRestCheck): re-checked round robin while the worker is joined
	if (CVarVfxRestCheck.GetValueOnGameThread() != 0 && S.Items.Num() > 0)
	{
		if (UWorld* Wf = GetWorld())
		{
			FCollisionQueryParams Qf(SCENE_QUERY_STAT(BRVfxRestCheck), false);
			if (const APlayerController* Pc = Wf->GetFirstPlayerController())
			{
				Qf.AddIgnoredActor(Pc->GetPawn());
			}
			int32 Budget = FMath::Clamp(CVarVfxRestCheckN.GetValueOnGameThread(), 0, 512);
			const int32 Dropped0 = GBRVfxRestDropped;
			const int32 N = S.Items.Num();
			for (int32 K = 0; K < N && Budget > 0; ++K)
			{
				GBRVfxRestCursor = (GBRVfxRestCursor + 1) % N;
				FDebris& D = S.Items[GBRVfxRestCursor];
				if (D.State != 2 || D.Fade <= 0.05f)
				{
					continue;
				}
				--Budget;
				FHitResult H;
				const float Lift = FMath::Max(D.HalfLong, 1.0f) + 1.0f;
				const bool bHit = Wf->LineTraceSingleByChannel(H, D.P + FVector(0, 0, Lift), D.P - FVector(0, 0, 400.0f), ECC_Visibility, Qf);
				const float Floor = bHit ? static_cast<float>(H.ImpactPoint.Z) : -1e9f;
				if (Floor >= D.P.Z - D.HalfThin - 2.5f)
				{
					continue;   // still on something
				}
				// its floor went: fall onto what is under it now (the height-field cell learns the new floor)
				if (FCollCtx* Cx = D.Ctx.Get(); Cx && Cx->Gn > 0 && Cx->bReady.load(std::memory_order_acquire))
				{
					const int32 Ix = FMath::RoundToInt((D.P.X - Cx->X0) / Cx->Cell), Iy = FMath::RoundToInt((D.P.Y - Cx->Y0) / Cx->Cell);
					if (Ix >= 0 && Iy >= 0 && Ix < Cx->Gn && Iy < Cx->Gn)
					{
						Cx->H[Iy * Cx->Gn + Ix] = bHit ? Floor : -1e9f;
					}
					Cx->Fallback = FMath::Min(Cx->Fallback, Floor > -1e8f ? Floor : Cx->Fallback);
				}
				if (!bHit)
				{
					D.State = 3;   // nothing within 4 m: gone
					continue;
				}
				D.State = 0;
				D.V = FVector(0, 0, -10.0f);
				D.Life = FMath::Max(D.Life, D.Age + 2.0f);
				D.RestT = 0.0f;
				D.bDirty = true;
				++GBRVfxRestDropped;
			}
			static double LastLog = 0.0;
			static int32 Logged = 0;
			if (GBRVfxRestDropped != Logged && FPlatformTime::Seconds() - LastLog > 2.0)
			{
				UE_LOG(LogBRVfx, Log, TEXT("BRVFX %d resting debris pieces fell again (their floor is gone), %d so far (W11 FLOAT)"), GBRVfxRestDropped - Logged, GBRVfxRestDropped);
				Logged = GBRVfxRestDropped;
				LastLog = FPlatformTime::Seconds();
			}
			(void)Dropped0;
		}
	}
	// 4. launch the next step
	if (S.Items.Num() > 0)
	{
		FSimIn In;
		In.Dt = Dt;
		In.Wind = WindAt(ListenerPos());
		In.Cap = FMath::Max(100, CVarVfxMaxDebris.GetValueOnGameThread());
		In.PoolCount.SetNum(S.Pools.Num());
		for (int32 K = 0; K < S.Pools.Num(); ++K)
		{
			In.PoolCount[K] = S.Pools[K].Count;
		}
		if (CVarVfxThreaded.GetValueOnGameThread() != 0)
		{
			TSharedPtr<FDebrisState, ESPMode::ThreadSafe> Keep = DebrisState;
			S.Task = UE::Tasks::Launch(UE_SOURCE_LOCATION, [Keep, In = MoveTemp(In)]()
			{
				SimulateDebris<FDebrisState, FDebris>(*Keep, In);
			});
			S.bTask = true;
		}
		else
		{
			SimulateDebris<FDebrisState, FDebris>(S, In);
		}
	}
	VfxGtMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
}

void UBRFxSubsystem::ClearDebris()
{
	if (DebrisState.IsValid())
	{
		FDebrisState& S = *DebrisState;
		S.Join();
		S.Items.Reset();
		S.Pending.Reset();
		S.Freed.Reset();
		S.Lands.Reset();
		S.CtxById.Reset();
		S.Recent.Reset();
		for (int32 K = 0; K < S.Pools.Num(); ++K)
		{
			S.Pools[K] = FDebrisState::FPool();
			if (S.Out.IsValidIndex(K))
			{
				S.Out[K] = FDebrisState::FOut();
			}
		}
		for (UInstancedStaticMeshComponent* C : DebrisIsm)
		{
			if (C)
			{
				C->ClearInstances();
			}
		}
		DebrisLive = 0;
	}
	FogBlobs.Reset();
	for (UStaticMeshComponent* C : FogComps)
	{
		if (C)
		{
			C->SetVisibility(false);
		}
	}
}

void UBRFxSubsystem::GetVfxTimings(float& OutGtMs, float& OutWorkerMs, float& OutSpriteMs, int32& OutCtx) const
{
	OutGtMs = VfxGtMs;
	OutWorkerMs = VfxWorkerMs;
	OutSpriteMs = SpriteMs;
	OutCtx = DebrisState.IsValid() ? DebrisState->CtxById.Num() : 0;
}

// ─── volumetric-fog haze ──────────────────────────────────────────────────────────────────────────────────────────────
void UBRFxSubsystem::AddFogBlob(const FVector& P, float Radius0Cm, float Radius1Cm, float LifeS, float Density, const FLinearColor& Albedo)
{
	if (CVarVfxFog.GetValueOnGameThread() == 0 || !EnsureHost())
	{
		return;
	}
	static TWeakObjectPtr<UMaterialInterface> Mat;
	static TWeakObjectPtr<UStaticMesh> Sphere;
	if (!Mat.IsValid())
	{
		Mat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRDestruction/VFX/M_BRV_FogBlob.M_BRV_FogBlob"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (!Mat.IsValid() || !Sphere.IsValid())
	{
		return;
	}
	// merge into a nearby young blob (rapid fire on one spot thickens one cloud instead of stacking spheres)
	for (FFogBlob& B : FogBlobs)
	{
		if (B.Age < 2.0f && FVector::DistSquared(B.P, P) < FMath::Square(FMath::Max(B.R0, Radius0Cm)))
		{
			B.Density = FMath::Min(B.Density + Density * 0.6f, Density * 2.5f);
			B.Life = FMath::Max(B.Life, B.Age + LifeS * 0.8f);
			B.R1 = FMath::Max(B.R1, Radius1Cm);
			return;
		}
	}
	int32 Slot = -1;
	if (FogBlobs.Num() >= GMaxFog)
	{
		float Oldest = -1.0f;
		for (int32 I = 0; I < FogBlobs.Num(); ++I)
		{
			if (FogBlobs[I].Age > Oldest)
			{
				Oldest = FogBlobs[I].Age;
				Slot = I;
			}
		}
	}
	FFogBlob B;
	B.P = P;
	B.R0 = Radius0Cm;
	B.R1 = Radius1Cm;
	B.Life = LifeS;
	B.Density = Density;
	// component pool
	int32 Comp = -1;
	TArray<bool> Used;
	Used.Init(false, FogComps.Num());
	for (const FFogBlob& O : FogBlobs)
	{
		if (Used.IsValidIndex(O.Comp))
		{
			Used[O.Comp] = true;
		}
	}
	if (Slot >= 0)
	{
		Comp = FogBlobs[Slot].Comp;
	}
	else
	{
		for (int32 I = 0; I < Used.Num(); ++I)
		{
			if (!Used[I])
			{
				Comp = I;
				break;
			}
		}
	}
	if (Comp < 0)
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Host, FName(*FString::Printf(TEXT("FxFogBlob_%d"), FogComps.Num())));
		C->SetMobility(EComponentMobility::Movable);
		C->SetupAttachment(Host->GetRootComponent());
		C->SetStaticMesh(Sphere.Get());
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCastShadow(false);
		C->bReceivesDecals = false;
		C->SetGenerateOverlapEvents(false);
		C->bAffectDistanceFieldLighting = false;
		C->bVisibleInRayTracing = false;
		C->SetCanEverAffectNavigation(false);
		UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Mat.Get(), C);
		C->SetMaterial(0, Mid);
		C->RegisterComponent();
		Comp = FogComps.Add(C);
		FogMids.Add(Mid);
	}
	B.Comp = Comp;
	if (UMaterialInstanceDynamic* Mid = FogMids.IsValidIndex(Comp) ? FogMids[Comp].Get() : nullptr)
	{
		Mid->SetVectorParameterValue(TEXT("Albedo"), Albedo);
		Mid->SetScalarParameterValue(TEXT("Density"), 0.0f);
		Mid->SetScalarParameterValue(TEXT("Scale"), FMath::Max(20.0f, Radius1Cm * 0.35f));
	}
	if (Slot >= 0)
	{
		FogBlobs[Slot] = B;
	}
	else
	{
		FogBlobs.Add(B);
	}
}

void UBRFxSubsystem::TickFog(float Dt)
{
	for (int32 I = FogBlobs.Num() - 1; I >= 0; --I)
	{
		FFogBlob& B = FogBlobs[I];
		B.Age += Dt;
		UStaticMeshComponent* C = FogComps.IsValidIndex(B.Comp) ? FogComps[B.Comp].Get() : nullptr;
		if (B.Age >= B.Life || !C)
		{
			if (C)
			{
				C->SetVisibility(false);
			}
			FogBlobs.RemoveAtSwap(I, EAllowShrinking::No);
			continue;
		}
		const FVector Wind = WindAt(B.P);
		B.P += (Wind + FVector(0.0, 0.0, 4.0)) * Dt;   // drifts with the wind, rises a little (warm, fine powder)
		const float X = B.Age / B.Life;
		const float R = FMath::Lerp(B.R0, B.R1, 1.0f - FMath::Exp(-B.Age / FMath::Max(0.5f, B.Life * 0.25f)));
		const float Den = B.Density * FMath::Clamp(B.Age / 0.35f, 0.0f, 1.0f) * (1.0f - FMath::SmoothStep(0.45f, 1.0f, X)) * FMath::Square(B.R0 / FMath::Max(R, 1.0f)) * 3.0f;
		C->SetWorldLocationAndRotation(B.P, FQuat::Identity);
		C->SetWorldScale3D(FVector(R / 50.0f));
		if (!C->IsVisible())
		{
			C->SetVisibility(true);
		}
		if (UMaterialInstanceDynamic* Mid = FogMids.IsValidIndex(B.Comp) ? FogMids[B.Comp].Get() : nullptr)
		{
			Mid->SetScalarParameterValue(TEXT("Density"), Den);
		}
	}
}
