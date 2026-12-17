// TERRAIN (wave 3): real terrain deformation. See BRTerrainDigSubsystem.h (API, LEAD) and CONTRACT.md "WAVE 3".
//
// How it works:
//  - the landscapes are split into grid-aligned TILES (near 0.25 m landscape: 8 quads = 2 m at 5 cm; far 2 m landscape:
//    1 quad = 2 m at 10 cm). A soil hit / ground blast becomes a CRATER (BRTerrainCrater: impact / explosive cratering
//    scaling); the tiles under its footprint are created (base = the exact landscape collision triangles) and a worker
//    job digs every pending crater into them (region grid, bowl + ejecta rim + angle-of-repose slumping + bedrock) and
//    builds the tile meshes. The game thread swaps the meshes (UDynamicMeshComponent, static draw path), cooks their
//    collision asynchronously and, once a tile's collision has landed, punches the landscape collision under it (Chaos
//    heightfield swap, BRTerrainLand.cpp) and masks the landscape render there (one hole-mask texel per landscape quad in
//    a render target the masked landscape material samples; MPC_BRTerrain maps it to the world).
//  - bullets that strike a tile (or stale landscape collision over a fresh crater) are refined onto the current crater
//    floor; soil clumps are thrown as real fragments (UBRDestructionSubsystem::SpawnFragment, material soil_clump).
//  - budget: terrain.json budget.maxPatches tiles; the least significant (small, old, far) tile is evicted when full.
//  - ResetAll (key H): everything restored (landscape collision, mask, tiles, grass).
#include "TerrainDig/BRTerrainDigSubsystem.h"
#include "Data/BRMapProfile.h"   // W14 CORE
#include "TerrainDig/BRTerrainDigInternal.h"
#include "TerrainDig/BRTerrainCrater.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Level.h"
#include "UObject/UObjectIterator.h"
#include "UObject/Package.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineUtils.h"
#include "Engine/OverlapResult.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "Landscape.h"
#include "LandscapeProxy.h"
#include "LandscapeHeightfieldCollisionComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "PhysicsEngine/BodySetup.h"
#include "Tasks/Task.h"
#include "Data/BRGameData.h"
#include "Weapon/BRFxSubsystem.h"
#include "Perf/BRPerfGovernor.h"
#include "Dom/JsonObject.h"

DEFINE_LOG_CATEGORY(LogBRTerrain);

static TAutoConsoleVariable<int32> CVarTerrainEnable(TEXT("br.terrain.Enable"), 1, TEXT("Terrain digging (0 = soil hits are FX only)."));
static TAutoConsoleVariable<int32> CVarTerrainForce(TEXT("br.terrain.Force"), 0, TEXT("Dig even when the masked landscape content is missing (tests: craters are then hidden under the landscape)."));
static TAutoConsoleVariable<int32> CVarTerrainLog(TEXT("br.terrain.Log"), 1, TEXT("BRTERRAIN per-hit / per-job log lines."));

using namespace BRTerrain;

// ─── config ──────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRTerrain
{
const FCfg& DigCfg()
{
	static FCfg C;
	static int32 Ver = -2;
	if (Ver == BRData::Version())
	{
		return C;
	}
	Ver = BRData::Version();
	C = FCfg();
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("terrain.json"));
	if (!J.IsValid())
	{
		return C;
	}
	auto N = [&J](const TCHAR* P, double D) { return BRData::Num(J, P, D); };
	auto I = [&J](const TCHAR* P, int32 D) { return static_cast<int32>(BRData::Num(J, P, D)); };
	auto B = [&J](const TCHAR* P, bool D) { return BRData::Bool(J, P, D); };
	auto S = [&J](const TCHAR* P, const FString& D) { return BRData::Str(J, P, D); };
	C.bEnable = B(TEXT("enable"), C.bEnable);
	C.bRequireContent = B(TEXT("requireContent"), C.bRequireContent);
	C.bMatsCore = S(TEXT("craterModel"), TEXT("mats")) != TEXT("terrain");
	C.NaniteMode = S(TEXT("naniteLandscape"), C.NaniteMode);
	C.MaxPatches = I(TEXT("budget.maxPatches"), C.MaxPatches);
	C.NearTileQuads = FMath::Max(1, I(TEXT("tile.near.quads"), C.NearTileQuads));
	C.NearSub = FMath::Clamp(I(TEXT("tile.near.sub"), C.NearSub), 1, 64);
	C.FarTileQuads = FMath::Max(1, I(TEXT("tile.far.quads"), C.FarTileQuads));
	C.FarSub = FMath::Clamp(I(TEXT("tile.far.sub"), C.FarSub), 1, 64);
	C.SkirtCm = N(TEXT("tile.skirtCm"), C.SkirtCm);
	C.MinAngularMrad = N(TEXT("minAngularMrad"), C.MinAngularMrad);
	C.MaxCratersPerJob = FMath::Max(1, I(TEXT("job.maxCraters"), C.MaxCratersPerJob));
	C.SlumpIter = I(TEXT("job.slumpIter"), C.SlumpIter);
	C.MaxSwapsPerFrame = FMath::Max(1, I(TEXT("holes.maxSwapsPerFrame"), C.MaxSwapsPerFrame));
	C.bCollisionHoles = B(TEXT("holes.collision"), C.bCollisionHoles);
	C.bRenderHoles = B(TEXT("holes.render"), C.bRenderHoles);
	C.bGrassExclusion = B(TEXT("grassExclusion"), C.bGrassExclusion);
	C.BlastNearGroundCm = N(TEXT("blast.nearGroundCm"), C.BlastNearGroundCm);
	C.MinBlastKg = N(TEXT("blast.minTntKg"), C.MinBlastKg);
	C.PatchMaterial = S(TEXT("content.patchMaterial"), C.PatchMaterial);
	C.PatchMaterialFallback = S(TEXT("content.patchMaterialFallback"), C.PatchMaterialFallback);
	C.DigLandscapeMaterialKey = S(TEXT("content.landscapeMaterialKey"), C.DigLandscapeMaterialKey);
	C.MaskNear = S(TEXT("content.maskNear"), C.MaskNear);
	C.MaskFar = S(TEXT("content.maskFar"), C.MaskFar);
	C.Mpc = S(TEXT("content.mpc"), C.Mpc);
	C.bClumps = B(TEXT("clumps.enable"), C.bClumps);
	C.ClumpMat = FName(*S(TEXT("clumps.material"), C.ClumpMat.ToString()));
	C.ClumpBulletMinJ = N(TEXT("clumps.bulletMinJ"), C.ClumpBulletMinJ);
	C.ClumpBulletJPer = FMath::Max(100.0, N(TEXT("clumps.bulletJPerClump"), C.ClumpBulletJPer));
	C.ClumpMaxPerHit = I(TEXT("clumps.maxPerHit"), C.ClumpMaxPerHit);
	C.ClumpMaxPerBlast = I(TEXT("clumps.maxPerBlast"), C.ClumpMaxPerBlast);
	C.ClumpBulletRadiusMin = N(TEXT("clumps.bulletRadiusCm.0"), C.ClumpBulletRadiusMin);
	C.ClumpBulletRadiusMax = N(TEXT("clumps.bulletRadiusCm.1"), C.ClumpBulletRadiusMax);
	C.ClumpBlastRadiusFracMin = N(TEXT("clumps.blastRadiusFrac.0"), C.ClumpBlastRadiusFracMin);
	C.ClumpBlastRadiusFracMax = N(TEXT("clumps.blastRadiusFrac.1"), C.ClumpBlastRadiusFracMax);
	C.ClumpBlastRadiusMaxCm = N(TEXT("clumps.blastRadiusMaxCm"), C.ClumpBlastRadiusMaxCm);
	C.ClumpBulletSpeed = N(TEXT("clumps.bulletSpeedMs"), C.ClumpBulletSpeed);
	C.ClumpBlastSpeed = N(TEXT("clumps.blastSpeedMs"), C.ClumpBlastSpeed);
	C.ClumpShareOfThrown = N(TEXT("clumps.shareOfThrown"), C.ClumpShareOfThrown);
	BRTerrainCrater::FSoil& So = C.Soil;
	So.DensityKgM3 = N(TEXT("soil.densityKgM3"), So.DensityKgM3);
	So.StrengthPa = N(TEXT("soil.strengthPa"), So.StrengthPa);
	So.K1 = N(TEXT("soil.K1"), So.K1);
	So.Mu = N(TEXT("soil.mu"), So.Mu);
	So.BulletEff = N(TEXT("soil.bulletEff"), So.BulletEff);
	So.DepthToRadius = N(TEXT("soil.depthToRadius"), So.DepthToRadius);
	So.ObliqueCircularDeg = N(TEXT("soil.obliqueCircularDeg"), So.ObliqueCircularDeg);
	So.MaxElong = N(TEXT("soil.maxElong"), So.MaxElong);
	So.Bulking = N(TEXT("soil.bulking"), So.Bulking);
	So.RimFrac = N(TEXT("soil.rimFrac"), So.RimFrac);
	So.RimOuter = N(TEXT("soil.rimOuter"), So.RimOuter);
	So.ReposeDeg = N(TEXT("soil.reposeDeg"), So.ReposeDeg);
	So.BedrockCm = N(TEXT("soil.bedrockCm"), So.BedrockCm);
	So.MinVolumeCm3 = N(TEXT("soil.minVolumeCm3"), So.MinVolumeCm3);
	So.BlastDiamK = N(TEXT("blast.diamK"), So.BlastDiamK);
	So.BlastDepthToDiam = N(TEXT("blast.depthToDiam"), So.BlastDepthToDiam);
	So.BlastHobMaxScaled = N(TEXT("blast.hobMaxScaled"), So.BlastHobMaxScaled);
	So.BlastRimFrac = N(TEXT("blast.rimFrac"), So.BlastRimFrac);
	return C;
}
}

namespace BRTerrain
{
/** Bullet crater: MATS' shared soil core (BRMeshOps::PlanSoilCrater, same math as the berm meshes) unless terrain.json
 *  craterModel = "terrain" (BRTerrainCrater::ForBullet). Dg.Cr = footprint for the tiles. */
bool PlanBullet(const FCfg& Cf, const FVector& P, const FVector& Dir, const FVector& Nrm, const FBRDestHit& B, FDig& Dg)
{
	if (!Cf.bMatsCore)
	{
		Dg.bPlan = false;
		Dg.Cr = BRTerrainCrater::ForBullet(Cf.Soil, P, Dir, Nrm, B.MassKg, B.SpeedMs, B.DiameterM);
		return Dg.Cr.VolumeCm3 > 0.0;
	}
	const BRMeshOps::FMaterialParams Mp = BRMeshOps::ResolveParams(EBRDestMat::Soil, TEXT("soil"));
	FBRDestHit H = B;
	H.PointCm = P;
	H.Dir = Dir;
	H.Normal = Nrm;
	H.MaterialId = TEXT("soil");
	const FBRPenetration Pen = BRMeshOps::Penetrate(Mp, H, 1000.f);
	Dg.Plan = BRMeshOps::PlanSoilCrater(Mp, H, Pen, FVector3d(Dir), FMath::Rand(), FVector3d(Nrm));
	Dg.bPlan = true;
	Dg.Impact = FVector2d(P.X, P.Y);
	BRTerrainCrater::FCrater& C = Dg.Cr;
	C.Axis = Dg.Plan.MajorDir;
	C.Center = Dg.Impact + Dg.Plan.MajorDir * Dg.Plan.ForwardCm;
	C.RadiusCm = Dg.Plan.RadiusCm;
	C.Elong = Dg.Plan.Aniso;
	C.DepthCm = Dg.Plan.DepthCm;
	C.VolumeCm3 = Dg.Plan.VolumeCm3;
	C.RimOuter = Dg.Plan.RimReach + 0.4;
	C.RimCm = 0.0;
	C.ThrownCm3 = Dg.Plan.VolumeCm3 * Dg.Plan.ClumpFrac;
	return C.VolumeCm3 >= Cf.Soil.MinVolumeCm3 && C.RadiusCm > 0.0;
}
/** Blast crater (TERRAIN's explosive cratering) dug by the shared core too (same slumping / rim semantics). */
void PlanFromCrater(const FCfg& Cf, FDig& Dg)
{
	const BRTerrainCrater::FCrater& C = Dg.Cr;
	if (!Cf.bMatsCore || C.RadiusCm <= 0.0)
	{
		Dg.bPlan = false;
		return;
	}
	BRMeshOps::FSoilCraterPlan& P = Dg.Plan;
	P.RadiusCm = C.RadiusCm;
	P.DepthCm = C.DepthCm;
	P.Aniso = FMath::Max(1.0, C.Elong);
	P.MajorDir = C.Axis;
	P.ForwardCm = 0.0;
	P.VolumeCm3 = C.VolumeCm3;
	P.RimFrac = Cf.Soil.BlastRimFrac;
	P.ClumpFrac = FMath::Min(0.2, 1.0 - P.RimFrac);
	P.RimReach = C.RimOuter;
	P.ReposeTan = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(Cf.Soil.ReposeDeg, 10.0, 80.0)));
	P.Power = 2.0;
	P.Irregular = 0.15;
	P.Seed = FMath::Rand();
	Dg.Impact = C.Center;
	Dg.bPlan = true;
}
}

FBRTerrainState& UBRTerrainDigSubsystem::S()
{
	if (!St.IsValid())
	{
		St = MakeShared<FBRTerrainState>();
	}
	return *St;
}

namespace
{
double BrtMs(double T0) { return (FPlatformTime::Seconds() - T0) * 1000.0; }
void BrtPct(TArray<float> V, float& P50, float& P99, float& Mx)
{
	P50 = P99 = Mx = 0.f;
	if (V.Num() == 0)
	{
		return;
	}
	V.Sort();
	P50 = V[V.Num() / 2];
	P99 = V[FMath::Min(V.Num() - 1, (V.Num() * 99) / 100)];
	Mx = V.Last();
}
FVector BrtCameraPos(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	return Pc && Pc->PlayerCameraManager ? Pc->PlayerCameraManager->GetCameraLocation() : FVector::ZeroVector;
}
FIntVector BrtTileKey(int32 Land, const FIntPoint& K) { return FIntVector(Land, K.X, K.Y); }
}

UBRTerrainDigSubsystem* UBRTerrainDigSubsystem::Get(const UObject* WorldContext)
{
	UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRTerrainDigSubsystem>() : nullptr;
}

void UBRTerrainDigSubsystem::Deinitialize()
{
	if (St.IsValid() && St->Job.IsValid())
	{
		// the job only owns copies; wait briefly so no task outlives the module in odd teardown orders
		const double T0 = FPlatformTime::Seconds();
		while (!St->Job->bDone && FPlatformTime::Seconds() - T0 < 2.0)
		{
			FPlatformProcess::Sleep(0.001f);
		}
	}
	St.Reset();
	Super::Deinitialize();
}

// ─── landscapes + content ────────────────────────────────────────────────────────────────────────────────────────────
void UBRTerrainDigSubsystem::EnsureScanned()
{
	FBRTerrainState& Z = S();
	bool bStale = !Z.bScanned;
	for (const FLand& L : Z.Lands)
	{
		bStale |= !L.Proxy.IsValid();
	}
	if (!bStale || Z.Now - Z.ScanT < 2.0)
	{
		return;
	}
	Z.ScanT = Z.Now;
	if (Z.Tiles.Num() > 0)
	{
		return;   // never rescan under live tiles (indices); a vanished landscape just stops digging
	}
	const FCfg& C = DigCfg();
	ScanLandscapes(GetWorld(), Z.Lands);
	Z.bScanned = Z.Lands.Num() > 0;
	Z.HoleQuads.SetNum(Z.Lands.Num());
	Z.DirtyHfs.SetNum(Z.Lands.Num());
	Z.bContent = Z.bScanned;
	Z.ContentWhy = Z.bScanned ? TEXT("ok") : TEXT("no landscape");
	UMaterialParameterCollection* Mpc = LoadObject<UMaterialParameterCollection>(nullptr, *C.Mpc, nullptr, LOAD_NoWarn | LOAD_Quiet);
	UMaterialParameterCollectionInstance* MpcI = Mpc && GetWorld() ? GetWorld()->GetParameterCollectionInstance(Mpc) : nullptr;
	if (Mpc)
	{
		Keep.AddUnique(Mpc);
	}
	for (FLand& L : Z.Lands)
	{
		const bool bNear = L.Slot == 0;
		L.TileQuads = bNear ? C.NearTileQuads : C.FarTileQuads;
		L.Sub = bNear ? C.NearSub : C.FarSub;
		// tiles must cover whole collision cells
		L.TileQuads = FMath::Max(L.CollScale, (L.TileQuads / L.CollScale) * L.CollScale);
		ALandscapeProxy* P = L.Proxy.Get();
		UMaterialInterface* LM = P ? P->GetLandscapeMaterial() : nullptr;
		const bool bDigMat = LM && LM->GetName().Contains(C.DigLandscapeMaterialKey);
		UTextureRenderTarget2D* Rt = LoadObject<UTextureRenderTarget2D>(nullptr, bNear ? *C.MaskNear : *C.MaskFar, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (Rt)
		{
			Keep.AddUnique(Rt);
			L.Mask = Rt;
			L.MaskSize = FIntPoint(Rt->SizeX, Rt->SizeY);
			L.MaskCpu.SetNumZeroed(L.MaskSize.X * L.MaskSize.Y);
			if (bNear)
			{
				L.MaskOrigin = L.QuadMin;
			}
			else
			{
				// far: centred on the firing lanes (terrain.json mask.farCenterCm, default 1.1 km downrange)
				const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("terrain.json"));
				FVector Fc = BRData::Vec(J, TEXT("mask.farCenterCm"), FVector(110000.0, 0.0, 0.0));
				// W14 CORE: the map profile's terrain.farCenterM (metres) wins
				const FBRMapProfile& Prof = BRMap::Profile(GetWorld());
				if (Prof.bFarCenter)
				{
					Fc = FVector(Prof.FarCenterM.X * 100.0, Prof.FarCenterM.Y * 100.0, 0.0);
				}
				L.MaskOrigin = FIntPoint(FMath::FloorToInt((Fc.X - L.Origin.X) / L.QuadCm) - L.MaskSize.X / 2,
				                         FMath::FloorToInt((Fc.Y - L.Origin.Y) / L.QuadCm) - L.MaskSize.Y / 2);
			}
			if (MpcI)
			{
				const FString Pre = bNear ? TEXT("DigNear") : TEXT("DigFar");
				MpcI->SetVectorParameterValue(FName(*Pre), FLinearColor(static_cast<float>(L.Origin.X + L.MaskOrigin.X * L.QuadCm),
					static_cast<float>(L.Origin.Y + L.MaskOrigin.Y * L.QuadCm), static_cast<float>(L.QuadCm), 1.f));
				MpcI->SetVectorParameterValue(FName(*(Pre + TEXT("Size"))), FLinearColor(static_cast<float>(L.MaskSize.X), static_cast<float>(L.MaskSize.Y),
					1.f / L.MaskSize.X, 1.f / L.MaskSize.Y));
			}
			ClearMask(L);
		}
		if (!bDigMat || !Rt || !MpcI)
		{
			Z.bContent = false;
			Z.ContentWhy = FString::Printf(TEXT("%s: landscape material %s (dig material %s), mask %s, MPC %s"), *L.Label, LM ? *LM->GetName() : TEXT("none"),
			                               bDigMat ? TEXT("yes") : TEXT("NO"), Rt ? TEXT("ok") : TEXT("MISSING"), MpcI ? TEXT("ok") : TEXT("MISSING"));
		}
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN land %s slot %d: tiles of %d quads (%.0f cm) at %.1f cm, mask %dx%d origin quad (%d,%d), material %s"),
		       *L.Label, L.Slot, L.TileQuads, L.TileCm(), L.StepCm(), L.MaskSize.X, L.MaskSize.Y, L.MaskOrigin.X, L.MaskOrigin.Y, LM ? *LM->GetName() : TEXT("none"));
	}
	Z.PatchMat = nullptr;
	// W14 CORE: the map profile's terrain.patchMaterial (a campaign map's own soil / sett look), else terrain.json's
	const FString& ProfPatch = BRMap::Profile(GetWorld()).PatchMaterial;
	if (!ProfPatch.IsEmpty())
	{
		Z.PatchMat = LoadObject<UMaterialInterface>(nullptr, *ProfPatch, nullptr, LOAD_NoWarn | LOAD_Quiet);
		UE_CLOG(!Z.PatchMat, LogBRTerrain, Error, TEXT("BRTERRAIN map profile terrain.patchMaterial %s did not load (using terrain.json's)"), *ProfPatch);
	}
	if (!Z.PatchMat)
	{
		Z.PatchMat = LoadObject<UMaterialInterface>(nullptr, *C.PatchMaterial, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (!Z.PatchMat)
	{
		Z.PatchMat = LoadObject<UMaterialInterface>(nullptr, *C.PatchMaterialFallback, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (Z.PatchMat)
	{
		Keep.AddUnique(Z.PatchMat);
	}
	// Nanite landscapes ignore the masked material's opacity mask (measured on the near landscape in -game: holes appear only
	// with landscape.RenderNanite 0; GPU cost of the classic path at Medium 1080p: 10.7-11.5 vs 11.2-11.6 ms Nanite). Without
	// the mask a crater is hidden under the intact landscape, so the dig switches the near landscape to the classic renderer
	// (it loses only the ENV2 tessellation micro-relief, +-2-3 cm fading out 16-28 m from the camera; POM stays).
	if (Z.bContent && C.NaniteMode == TEXT("off"))
	{
		bool bAnyNanite = false;
		for (const FLand& L : Z.Lands)
		{
			bAnyNanite |= L.Proxy.IsValid() && L.Proxy->IsNaniteEnabled();
		}
		IConsoleVariable* Rn = IConsoleManager::Get().FindConsoleVariable(TEXT("landscape.RenderNanite"));
		if (bAnyNanite && Rn && Rn->GetInt() != 0)
		{
			Rn->Set(0, ECVF_SetByCode);
			UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN landscape.RenderNanite 0 (dig hole mask needs the classic landscape renderer; terrain.json naniteLandscape)"));
		}
	}
	UE_CLOG(Z.Lands.Num() > 0, LogBRTerrain, Display, TEXT("BRTERRAIN scan: %d landscapes, content %s (%s), patch material %s"), Z.Lands.Num(), Z.bContent ? TEXT("OK") : TEXT("MISSING"),
	       *Z.ContentWhy, Z.PatchMat ? *Z.PatchMat->GetName() : TEXT("none"));
}

bool UBRTerrainDigSubsystem::Enabled(FString* OutWhy)
{
	if (CVarTerrainEnable.GetValueOnGameThread() == 0 || !DigCfg().bEnable)
	{
		if (OutWhy) *OutWhy = TEXT("disabled");
		return false;
	}
	if (!BRMap::Profile(GetWorld()).bDig)
	{
		if (OutWhy) *OutWhy = TEXT("disabled by the map profile (terrain.dig false)");   // W14 CORE
		return false;
	}
	EnsureScanned();
	FBRTerrainState& Z = S();
	if (!Z.bScanned)
	{
		if (OutWhy) *OutWhy = TEXT("no landscape");
		return false;
	}
	if (!Z.bContent && DigCfg().bRequireContent && CVarTerrainForce.GetValueOnGameThread() == 0)
	{
		if (OutWhy) *OutWhy = Z.ContentWhy;
		return false;
	}
	return true;
}

AActor* UBRTerrainDigSubsystem::GetHost()
{
	if (!Host)
	{
		FActorSpawnParameters P;
		P.Name = MakeUniqueObjectName(GetWorld()->PersistentLevel, AActor::StaticClass(), TEXT("BRTerrainPatches"));
		P.ObjectFlags = RF_Transient;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Host = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
		USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("Root"));
		Root->SetMobility(EComponentMobility::Static);
		Host->SetRootComponent(Root);
		Root->RegisterComponent();
		Host->Tags.Add(TEXT("BRMat=soil"));        // classification: patches are soil
		Host->Tags.Add(TEXT("BRNoDestruct"));      // generic destruction / blasts leave them to us
		Host->Tags.Add(TEXT("BRTerrainPatch"));
	}
	return Host;
}

int32 UBRTerrainDigSubsystem::LandOf(const UPrimitiveComponent* C, const FVector& P) const
{
	const FBRTerrainState* Z = St.Get();
	if (!Z || !C)
	{
		return INDEX_NONE;
	}
	if (const FIntVector* K = Z->TileOfComp.Find(FObjectKey(C)))
	{
		return K->X;
	}
	if (const ULandscapeHeightfieldCollisionComponent* Hc = Cast<ULandscapeHeightfieldCollisionComponent>(C))
	{
		const AActor* O = Hc->GetOwner();
		for (int32 I = 0; I < Z->Lands.Num(); ++I)
		{
			if (Z->Lands[I].Proxy.Get() == O)
			{
				return I;
			}
		}
	}
	return INDEX_NONE;
}

bool UBRTerrainDigSubsystem::GroundHeight(const FVector2d& XY, double& OutZ) const
{
	const FBRTerrainState* Z = St.Get();
	if (!Z)
	{
		return false;
	}
	for (int32 Li = 0; Li < Z->Lands.Num(); ++Li)
	{
		const FLand& L = Z->Lands[Li];
		const double Tc = L.TileCm();
		const FIntPoint K(FMath::FloorToInt((XY.X - L.Origin.X) / Tc), FMath::FloorToInt((XY.Y - L.Origin.Y) / Tc));
		if (const TSharedPtr<FTile>* Tp = Z->Tiles.Find(BrtTileKey(Li, K)))
		{
			const FTile& T = **Tp;
			const double Fx = (XY.X - T.Origin.X) / T.Step, Fy = (XY.Y - T.Origin.Y) / T.Step;
			if (Fx >= 0.0 && Fy >= 0.0 && Fx <= T.N - 1 && Fy <= T.N - 1 && T.H.Num() == T.N * T.N)
			{
				const int32 X = FMath::Min(FMath::FloorToInt(Fx), T.N - 2), Y = FMath::Min(FMath::FloorToInt(Fy), T.N - 2);
				const double Tx = Fx - X, Ty = Fy - Y;
				const int32 I = Y * T.N + X;
				// same triangles as the tile mesh (diagonal vertex 0 -> 3)
				const double H0 = T.H[I], H1 = T.H[I + 1], H2 = T.H[I + T.N], H3 = T.H[I + T.N + 1];
				OutZ = Tx >= Ty ? H0 + Tx * (H1 - H0) + Ty * (H3 - H1) : H0 + Ty * (H2 - H0) + Tx * (H3 - H2);
				return true;
			}
		}
		if (LandHeight(L, XY, OutZ))
		{
			return true;
		}
	}
	return false;
}

int32 UBRTerrainDigSubsystem::NumPatches() const
{
	return St.IsValid() ? St->Tiles.Num() : 0;
}

bool UBRTerrainDigSubsystem::IsPatch(const UPrimitiveComponent* C) const
{
	return C && St.IsValid() && St->TileOfComp.Contains(FObjectKey(C));
}

// ─── hits / blasts ───────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRTerrainDigSubsystem::OnSoilHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM, FBRHitResponse& Out)
{
	const double T0 = FPlatformTime::Seconds();
	FString Why;
	UPrimitiveComponent* C = Hit.GetComponent();
	if (!C || !Enabled(&Why))
	{
		return false;
	}
	FBRTerrainState& Z = S();
	const FVector Dir = Bullet.Dir.GetSafeNormal();
	FVector P = FVector(Hit.ImpactPoint);
	const int32 Li = LandOf(C, P);
	if (Li == INDEX_NONE)
	{
		return false;   // soil MESHES (berms) stay in the destruction pipeline
	}
	const FCfg& Cf = DigCfg();
	// the current crater floor: collision can lag a fresh dig by a few frames (async cook) -> march the ray over our heights
	{
		double Gz = 0.0;
		const FVector A = P - Dir * 80.0;
		const FLand& L = Z.Lands[Li];
		const double Tc = L.TileCm();
		auto HasTile = [&](const FVector& X)
		{
			return Z.Tiles.Contains(BrtTileKey(Li, FIntPoint(FMath::FloorToInt((X.X - L.Origin.X) / Tc), FMath::FloorToInt((X.Y - L.Origin.Y) / Tc))));
		};
		if (HasTile(P) || HasTile(A) || HasTile(P + Dir * 200.0))
		{
			const double StepCm = FMath::Max(1.0, L.StepCm() * 0.5);
			double PrevD = -1.0;
			for (double Tm = 0.0; Tm <= 400.0; Tm += StepCm)
			{
				const FVector X = A + Dir * Tm;
				if (!GroundHeight(FVector2d(X.X, X.Y), Gz))
				{
					break;
				}
				const double D = X.Z - Gz;
				if (D <= 0.0)
				{
					if (PrevD > 0.0)
					{
						const double K = PrevD / (PrevD - D);   // linear between the last two samples
						P = A + Dir * (Tm - StepCm + StepCm * K);
					}
					break;
				}
				PrevD = D;
			}
		}
	}
	// surface normal from our heights
	FVector Nrm = FVector(Hit.ImpactNormal);
	{
		double H0 = 0, Hx = 0, Hy = 0;
		const double E = FMath::Max(2.0, Z.Lands[Li].StepCm());
		if (GroundHeight(FVector2d(P.X, P.Y), H0) && GroundHeight(FVector2d(P.X + E, P.Y), Hx) && GroundHeight(FVector2d(P.X, P.Y + E), Hy))
		{
			Nrm = FVector(-(Hx - H0) / E, -(Hy - H0) / E, 1.0).GetSafeNormal();
		}
	}
	FDig Dg;
	const bool bCr = PlanBullet(Cf, P, Dir, Nrm, Bullet, Dg);
	const BRTerrainCrater::FCrater& Cr = Dg.Cr;
	++Z.Hits;
	if (!bCr)
	{
		return false;
	}
	// sub-pixel even through a scope: not worth a patch
	const double Dist = FVector::Dist(BrtCameraPos(GetWorld()), P);
	if (Dist > 0.0 && Cr.RadiusCm / Dist * 1000.0 < Cf.MinAngularMrad)
	{
		++Z.Skipped;
		return false;
	}
	if (!DigCrater(Li, Dg))
	{
		return false;
	}
	// clods thrown by big rounds (share of the excavated volume: MATS plan ClumpFrac)
	if (Cf.bClumps && Bullet.EnergyJ > Cf.ClumpBulletMinJ && Cf.ClumpMaxPerHit > 0)
	{
		const double Rc = Dg.bPlan ? FMath::Clamp(Dg.Plan.ClumpCm * 0.5, Cf.ClumpBulletRadiusMin, Cf.ClumpBulletRadiusMax) : Cf.ClumpBulletRadiusMax;
		const double Vc = 4.0 / 3.0 * UE_DOUBLE_PI * Rc * Rc * Rc * 0.7;
		const int32 Nc = FMath::Min(Cf.ClumpMaxPerHit, FMath::Max(1, FMath::RoundToInt(Cr.ThrownCm3 / FMath::Max(1.0, Vc))));
		const FVector Refl = (Dir - 2.0 * FVector::DotProduct(Dir, Nrm) * Nrm).GetSafeNormal();
		SpawnClumps(P + Nrm * 3.0, Nrm, Refl, Nc, Cf.ClumpBulletRadiusMin, Rc, Dg.bPlan ? Dg.Plan.EjectaMs : Cf.ClumpBulletSpeed, Cr.ThrownCm3 * 1.5);
	}
	// the ground impact FX + sound the shot subsystem plays for an unhandled ground hit (UBRShotSubsystem::Finish)
	if (UBRFxSubsystem* Fx = GetWorld()->GetSubsystem<UBRFxSubsystem>())
	{
		Fx->Impact(EBRSurface::Dirt, P, Nrm, Dir, DistM, Bullet.EnergyJ);
		Fx->Play3D(TEXT("dirt_thud"), P, 1.2f, FMath::FRandRange(0.95f, 1.05f), FMath::Max(0.01f, DistM / 343.f), false);
	}
	Out.bHandled = true;
	Out.bPerforated = false;   // soil is semi-infinite for small arms
	const double HitMs = BrtMs(T0);
	Z.HitMs.Add(static_cast<float>(HitMs));
	if (CVarTerrainLog.GetValueOnGameThread())
	{
		UE_LOG(LogBRTerrain, Log, TEXT("BRTERRAIN hit %s %.0f J %.0f m/s at (%.0f %.0f %.0f): crater R %.1f cm x%.2f, depth %.1f cm, %.0f cm3, rim %.2f cm | patches %d, gt %.3f ms"),
		       *C->GetName(), Bullet.EnergyJ, Bullet.SpeedMs, P.X, P.Y, P.Z, Cr.RadiusCm, Cr.Elong, Cr.DepthCm, Cr.VolumeCm3, Cr.RimCm, Z.Tiles.Num(), HitMs);
	}
	return true;
}

void UBRTerrainDigSubsystem::OnBlast(const FVector& PosCm, float TntKg)
{
	FString Why;
	const FCfg& Cf = DigCfg();
	if (TntKg < Cf.MinBlastKg || !Enabled(&Why))
	{
		return;
	}
	FBRTerrainState& Z = S();
	double Gz = 0.0;
	if (!GroundHeight(FVector2d(PosCm.X, PosCm.Y), Gz))
	{
		return;
	}
	const double Hob = PosCm.Z - Gz;
	if (Hob > Cf.BlastNearGroundCm)
	{
		return;
	}
	int32 Li = INDEX_NONE;
	for (int32 I = 0; I < Z.Lands.Num() && Li == INDEX_NONE; ++I)
	{
		double Tz;
		if (LandHeight(Z.Lands[I], FVector2d(PosCm.X, PosCm.Y), Tz))
		{
			Li = I;
		}
	}
	if (Li == INDEX_NONE)
	{
		return;
	}
	FDig Dg;
	Dg.Cr = BRTerrainCrater::ForBlast(Cf.Soil, FVector(PosCm.X, PosCm.Y, Gz), TntKg, Hob);
	const BRTerrainCrater::FCrater& Cr = Dg.Cr;
	PlanFromCrater(Cf, Dg);
	++Z.Blasts;
	if (Cr.RadiusCm <= 0.0)
	{
		UE_LOG(LogBRTerrain, Log, TEXT("BRTERRAIN blast %.2f kg at %.0f cm above ground: no crater (scaled height %.2f m/kg^1/3)"), TntKg, Hob,
		       FMath::Max(0.0, Hob) / 100.0 / FMath::Pow(static_cast<double>(TntKg), 1.0 / 3.0));
		return;
	}
	if (!DigCrater(Li, Dg))
	{
		return;
	}
	const FVector At(PosCm.X, PosCm.Y, Gz + 5.0);
	if (Cf.bClumps && Cf.ClumpMaxPerBlast > 0)
	{
		const int32 Nc = FMath::Clamp(FMath::RoundToInt(10.0 * FMath::Pow(static_cast<double>(TntKg), 1.0 / 3.0)), 3, Cf.ClumpMaxPerBlast);
		SpawnClumps(At, FVector::UpVector, FVector::ZeroVector, Nc, FMath::Max(2.0, Cr.RadiusCm * Cf.ClumpBlastRadiusFracMin),
		            FMath::Min(Cf.ClumpBlastRadiusMaxCm, Cr.RadiusCm * Cf.ClumpBlastRadiusFracMax), Cf.ClumpBlastSpeed * FMath::Pow(static_cast<double>(TntKg), 0.1),
		            Cr.ThrownCm3 * Cf.ClumpShareOfThrown);
	}
	WakeBodies(FBox(At - FVector(Cr.FootprintCm() + 200.0), At + FVector(Cr.FootprintCm() + 200.0)));
	UE_LOG(LogBRTerrain, Log, TEXT("BRTERRAIN blast %.2f kg at (%.0f %.0f), %.0f cm above ground: crater D %.2f m, depth %.1f cm, %.1f L, rim %.1f cm | patches %d"),
	       TntKg, PosCm.X, PosCm.Y, Hob, Cr.RadiusCm / 50.0, Cr.DepthCm, Cr.VolumeCm3 / 1000.0, Cr.RimCm, Z.Tiles.Num());
}

// ─── tiles ───────────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRTerrainDigSubsystem::DigCrater(int32 Li, const FDig& Dg)
{
	const BRTerrainCrater::FCrater& Cr = Dg.Cr;
	FBRTerrainState& Z = S();
	if (!Z.Lands.IsValidIndex(Li))
	{
		return false;
	}
	FLand& L = Z.Lands[Li];
	const FCfg& Cf = DigCfg();
	const double T0 = FPlatformTime::Seconds();
	const double Foot = Cr.FootprintCm() + L.StepCm() * 2.0;
	const double Tc = L.TileCm();
	const FIntPoint K0(FMath::FloorToInt((Cr.Center.X - Foot - L.Origin.X) / Tc), FMath::FloorToInt((Cr.Center.Y - Foot - L.Origin.Y) / Tc));
	const FIntPoint K1(FMath::FloorToInt((Cr.Center.X + Foot - L.Origin.X) / Tc), FMath::FloorToInt((Cr.Center.Y + Foot - L.Origin.Y) / Tc));
	if ((K1.X - K0.X + 1) * (K1.Y - K0.Y + 1) > FMath::Max(4, Cf.MaxPatches / 2))
	{
		return false;   // a crater bigger than half the budget
	}
	// every tile under the footprint must exist (inside the landscape and the mask) or the crater is not dug
	TArray<FIntPoint> Need;
	for (int32 Ky = K0.Y; Ky <= K1.Y; ++Ky)
	{
		for (int32 Kx = K0.X; Kx <= K1.X; ++Kx)
		{
			const FIntPoint Q0(Kx * L.TileQuads, Ky * L.TileQuads), Q1 = Q0 + FIntPoint(L.TileQuads, L.TileQuads);
			if (Q0.X < L.QuadMin.X || Q0.Y < L.QuadMin.Y || Q1.X > L.QuadMax.X || Q1.Y > L.QuadMax.Y)
			{
				return false;
			}
			if (L.MaskSize.X > 0 && (Q0.X < L.MaskOrigin.X || Q0.Y < L.MaskOrigin.Y || Q1.X > L.MaskOrigin.X + L.MaskSize.X || Q1.Y > L.MaskOrigin.Y + L.MaskSize.Y))
			{
				return false;
			}
			if (!Z.Tiles.Contains(BrtTileKey(Li, FIntPoint(Kx, Ky))))
			{
				Need.Add(FIntPoint(Kx, Ky));
			}
		}
	}
	// budget: evict the least significant tiles outside this footprint
	// governor (QA): at the Medium floor budgets shrink; only NEW tiles are refused / evict, live craters stay
	const UBRPerfGovernor* Gov = UBRPerfGovernor::Get(this);
	const int32 Max = FMath::Max(8, FMath::RoundToInt(Cf.MaxPatches * (Gov ? FMath::Clamp(Gov->GetBudgetScale(), 0.25f, 1.f) : 1.f)));
	while (Z.Tiles.Num() + Need.Num() > Max)
	{
		const FVector Cam = BrtCameraPos(GetWorld());
		FIntVector Best;
		double BestS = TNumericLimits<double>::Max();
		for (const TPair<FIntVector, TSharedPtr<FTile>>& It : Z.Tiles)
		{
			const FTile& T = *It.Value;
			if (T.bInJob || (It.Key.X == Li && It.Key.Y >= K0.X && It.Key.Y <= K1.X && It.Key.Z >= K0.Y && It.Key.Z <= K1.Y))
			{
				continue;
			}
			const FVector Ct(T.CompPos);
			const double Dm = FMath::Max(1.0, FVector::Dist(Ct, Cam) / 100.0);
			const double Age = Z.Now - T.LastDigT;
			const double Sc = (T.DugCm3 + 10.0) / (Dm * Dm) * FMath::Exp(-Age / 120.0);   // small, far, old first
			if (Sc < BestS)
			{
				BestS = Sc;
				Best = It.Key;
			}
		}
		if (BestS == TNumericLimits<double>::Max())
		{
			return false;
		}
		EvictTile(Best);
	}
	for (const FIntPoint& K : Need)
	{
		TSharedPtr<FTile> T = MakeShared<FTile>();
		T->Land = Li;
		T->Key = K;
		T->Serial = ++Z.Serial;
		T->N = L.TileQuads * L.Sub + 1;
		T->Step = L.StepCm();
		T->Origin = FVector2d(L.Origin.X + K.X * Tc, L.Origin.Y + K.Y * Tc);
		TSharedPtr<TArray<float>, ESPMode::ThreadSafe> Base = MakeShared<TArray<float>, ESPMode::ThreadSafe>();
		Base->SetNumUninitialized(T->N * T->N);
		double Sum = 0.0;
		for (int32 Y = 0; Y < T->N; ++Y)
		{
			for (int32 X = 0; X < T->N; ++X)
			{
				double Hz = 0.0;
				LandHeight(L, T->Origin + FVector2d(X * T->Step, Y * T->Step), Hz);
				(*Base)[Y * T->N + X] = static_cast<float>(Hz);
				Sum += Hz;
			}
		}
		T->CompPos = FVector(T->Origin.X + Tc * 0.5, T->Origin.Y + Tc * 0.5, Sum / (T->N * T->N));
		T->H = *Base;
		T->Fresh.SetNumZeroed(T->N * T->N);
		T->Base = Base;
		T->LastDigT = Z.Now;
		Z.Tiles.Add(BrtTileKey(Li, K), T);
		++Z.Created;
	}
	for (int32 Ky = K0.Y; Ky <= K1.Y; ++Ky)
	{
		for (int32 Kx = K0.X; Kx <= K1.X; ++Kx)
		{
			if (TSharedPtr<FTile>* T = Z.Tiles.Find(BrtTileKey(Li, FIntPoint(Kx, Ky))))
			{
				(*T)->LastDigT = Z.Now;
			}
		}
	}
	Z.Pending.Add(TPair<int32, FDig>(Li, Dg));
	++Z.Craters;
	if (Need.Num() > 0)
	{
		Z.CreateMs.Add(static_cast<float>(BrtMs(T0)));
	}
	if (!Z.Job.IsValid())
	{
		LaunchJob();   // start the worker now (lands next frame)
	}
	return true;
}

void UBRTerrainDigSubsystem::LaunchJob()
{
	FBRTerrainState& Z = S();
	if (Z.Job.IsValid() || Z.Pending.Num() == 0)
	{
		return;
	}
	const FCfg& Cf = DigCfg();
	const int32 Li = Z.Pending[0].Key;
	FLand& L = Z.Lands[Li];
	TSharedPtr<FJob, ESPMode::ThreadSafe> J = MakeShared<FJob, ESPMode::ThreadSafe>();
	J->Land = Li;
	J->Step = L.StepCm();
	J->N = L.TileQuads * L.Sub + 1;
	J->SkirtCm = Cf.SkirtCm;
	J->SlumpIter = Cf.SlumpIter;
	J->Soil = Cf.Soil;
	J->Gen = Z.Gen;
	TSet<FIntVector> Keys;
	FIntRect RegionBox(INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN);
	const int32 MaxRegionTiles = FMath::Max(2, static_cast<int32>(1600.0 / L.TileCm()));   // ~16 m
	for (int32 I = 0; I < Z.Pending.Num() && J->Digs.Num() < Cf.MaxCratersPerJob; ++I)
	{
		if (Z.Pending[I].Key != Li)
		{
			continue;
		}
		const BRTerrainCrater::FCrater& Cr = Z.Pending[I].Value.Cr;
		const double Foot = Cr.FootprintCm() + L.StepCm() * 2.0;
		const double Tc = L.TileCm();
		bool bAll = true;
		TArray<FIntVector> Ks;
		for (int32 Ky = FMath::FloorToInt((Cr.Center.Y - Foot - L.Origin.Y) / Tc); Ky <= FMath::FloorToInt((Cr.Center.Y + Foot - L.Origin.Y) / Tc); ++Ky)
		{
			for (int32 Kx = FMath::FloorToInt((Cr.Center.X - Foot - L.Origin.X) / Tc); Kx <= FMath::FloorToInt((Cr.Center.X + Foot - L.Origin.X) / Tc); ++Kx)
			{
				const FIntVector K = BrtTileKey(Li, FIntPoint(Kx, Ky));
				bAll &= Z.Tiles.Contains(K);
				Ks.Add(K);
			}
		}
		// one job = one compact region (its grid spans the bounding box of its tiles): far-apart craters wait for the next job
		FIntRect Rb = RegionBox;
		for (const FIntVector& K : Ks)
		{
			Rb.Min = Rb.Min.ComponentMin(FIntPoint(K.Y, K.Z));
			Rb.Max = Rb.Max.ComponentMax(FIntPoint(K.Y + 1, K.Z + 1));
		}
		if (bAll && J->Digs.Num() > 0 && (Rb.Width() > MaxRegionTiles || Rb.Height() > MaxRegionTiles))
		{
			continue;
		}
		if (bAll)
		{
			RegionBox = Rb;
			Keys.Append(Ks);
			J->Digs.Add(Z.Pending[I].Value);
		}
		Z.Pending.RemoveAt(I--);   // tiles evicted meanwhile: the crater is dropped
	}
	for (const FIntVector& K : Keys)
	{
		FTile& T = *Z.Tiles[K];
		FJob::FT& O = J->Tiles.AddDefaulted_GetRef();
		O.Key = FIntPoint(K.Y, K.Z);
		O.Serial = T.Serial;
		O.Origin = T.Origin;
		O.CompPos = T.CompPos;
		O.Base = T.Base;
		O.H = T.H;
		O.Fresh = T.Fresh;
		O.bNeedMesh = !T.bHasMesh;
		T.bInJob = true;
	}
	if (J->Tiles.Num() == 0)
	{
		return;
	}
	Z.Job = J;
	++Z.Jobs;
	UE::Tasks::Launch(UE_SOURCE_LOCATION, [J]() { BRTerrain::RunJob(*J); }, UE::Tasks::ETaskPriority::BackgroundHigh);
}

void UBRTerrainDigSubsystem::ApplyJob()
{
	FBRTerrainState& Z = S();
	if (!Z.Job.IsValid() || !Z.Job->bDone)
	{
		return;
	}
	TSharedPtr<FJob, ESPMode::ThreadSafe> J = Z.Job;
	Z.Job.Reset();
	if (J->Gen != Z.Gen || !Z.Lands.IsValidIndex(J->Land))
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	FLand& L = Z.Lands[J->Land];
	AActor* H = GetHost();
	int32 NMesh = 0;
	for (FJob::FT& O : J->Tiles)
	{
		const FIntVector K = BrtTileKey(J->Land, O.Key);
		TSharedPtr<FTile>* Tp = Z.Tiles.Find(K);
		if (!Tp || (*Tp)->Serial != O.Serial)
		{
			continue;
		}
		FTile& T = **Tp;
		T.bInJob = false;
		T.H = MoveTemp(O.H);
		T.Fresh = MoveTemp(O.Fresh);
		if (!O.bChanged && !O.bNeedMesh)
		{
			continue;
		}
		++NMesh;
		// dug stats + dug box (grass exclusion)
		double Dug = 0.0, MaxD = 0.0;
		FBox2d Box(ForceInit);
		const TArray<float>& B = *T.Base;
		for (int32 I = 0; I < T.H.Num(); ++I)
		{
			const double D = B[I] - T.H[I];
			if (D > 0.0)
			{
				Dug += D * T.Step * T.Step;
				MaxD = FMath::Max(MaxD, D);
			}
			if (FMath::Abs(D) > 1.0)
			{
				Box += T.Origin + FVector2d((I % T.N) * T.Step, (I / T.N) * T.Step);
			}
		}
		T.DugCm3 = Dug;
		T.MaxDepthCm = MaxD;
		UDynamicMeshComponent* C = T.Comp.Get();
		if (!C)
		{
			C = NewObject<UDynamicMeshComponent>(H, NAME_None, RF_Transient);
			C->SetupAttachment(H->GetRootComponent());
			C->SetMobility(EComponentMobility::Movable);
			C->SetRelativeLocation(T.CompPos);
			C->bDeferCollisionUpdates = true;   // cooked by TickCollision (async, one in flight)
			C->bUseAsyncCooking = true;
			C->bEnableComplexCollision = true;
			C->CollisionType = CTF_UseComplexAsSimple;
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetCollisionObjectType(ECC_WorldStatic);
			C->SetCollisionResponseToAllChannels(ECR_Block);
			if (ALandscapeProxy* P = L.Proxy.Get())
			{
				if (P->CollisionComponents.Num() > 0 && P->CollisionComponents[0])
				{
					C->SetCollisionObjectType(P->CollisionComponents[0]->GetCollisionObjectType());
					C->SetCollisionResponseToChannels(P->CollisionComponents[0]->GetCollisionResponseToChannels());
				}
			}
			C->SetMesh(MoveTemp(O.Mesh));
			if (Z.PatchMat)
			{
				C->SetMaterial(0, Z.PatchMat);
			}
			C->CastShadow = true;
			C->bCastDynamicShadow = true;
			UBRDestructionSubsystem::SetupDrawPath(C, false);   // LEAD wave 3: before registration
			C->RegisterComponent();
			T.Comp = C;
			T.bHasMesh = true;
			Z.TileOfComp.Add(FObjectKey(C), K);
			const FIntPoint Q0(T.Key.X * L.TileQuads, T.Key.Y * L.TileQuads);
			if (DigCfg().bRenderHoles)
			{
				WriteMask(L, Q0, Q0 + FIntPoint(L.TileQuads, L.TileQuads), 255);
				T.bMasked = true;
			}
			T.bCollDirty = true;
		}
		else
		{
			C->SetMesh(MoveTemp(O.Mesh));
			T.bCollDirty = true;
		}
		++T.Version;
		if (DigCfg().bGrassExclusion && Box.bIsValid)
		{
			T.DugBox = T.DugBox.bIsValid ? T.DugBox + Box : Box;
			const FBox B3(FVector(T.DugBox.Min.X - 5.0, T.DugBox.Min.Y - 5.0, O.MinZ - 300.0), FVector(T.DugBox.Max.X + 5.0, T.DugBox.Max.Y + 5.0, O.MaxZ + 300.0));
			ALandscapeProxy::AddExclusionBox(FWeakObjectPtr(C), B3);   // replaces this tile's previous box
		}
		if (Box.bIsValid)
		{
			SettleInstances(Box.ExpandBy(T.Step));
		}
	}
	Z.RemovedCm3 += J->RemovedCm3;
	const double ApplyMs = BrtMs(T0);
	Z.ApplyMs.Add(static_cast<float>(ApplyMs));
	Z.WorkerMs.Add(static_cast<float>(J->WorkerMs));
	if (CVarTerrainLog.GetValueOnGameThread())
	{
		UE_LOG(LogBRTerrain, Log, TEXT("BRTERRAIN job %d: %d craters, %d tiles (%d meshes), removed %.0f cm3, deposited %.0f cm3, max depth %.1f cm | worker %.2f ms, apply %.2f ms"),
		       Z.Jobs, J->Digs.Num(), J->Tiles.Num(), NMesh, J->RemovedCm3, J->DepositedCm3, J->MaxDepthCm, J->WorkerMs, ApplyMs);
	}
}

void UBRTerrainDigSubsystem::TickCollision()
{
	FBRTerrainState& Z = S();
	int32 Cooks = 0;
	for (TPair<FIntVector, TSharedPtr<FTile>>& It : Z.Tiles)
	{
		FTile& T = *It.Value;
		UDynamicMeshComponent* C = T.Comp.Get();
		if (!C)
		{
			continue;
		}
		if (T.CookVersion >= 0)
		{
			const bool bLanded = C->GetBodySetup() != T.CookBefore.Get();
			if (!bLanded && Z.Now - T.CookT < 3.0)
			{
				continue;
			}
			T.CollVersion = T.CookVersion;
			T.CookVersion = -1;
			if (!T.bCollLanded)
			{
				T.bCollLanded = true;
				C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
				if (DigCfg().bCollisionHoles && Z.Lands.IsValidIndex(T.Land))
				{
					FLand& L = Z.Lands[T.Land];
					const FIntPoint Q0(T.Key.X * L.TileQuads, T.Key.Y * L.TileQuads), Q1 = Q0 + FIntPoint(L.TileQuads, L.TileQuads);
					for (int32 Y = Q0.Y; Y < Q1.Y; ++Y)
					{
						for (int32 X = Q0.X; X < Q1.X; ++X)
						{
							Z.HoleQuads[T.Land].Add(FIntPoint(X, Y));
						}
					}
					HfsForQuads(L, Q0, Q1, Z.DirtyHfs[T.Land]);
				}
			}
			const FVector Lo(T.Origin.X, T.Origin.Y, T.CompPos.Z - 300.0);
			WakeBodies(FBox(Lo, Lo + FVector(T.N * T.Step, T.N * T.Step, 600.0)));
			// FLOAT: the landscape collision HOLE lands later (TickHoles): pieces woken now settle on the old ground and
			// sleep there, hanging over the crater; they wake again when the swap is done
			Z.PostHoleWake.Add(FBox(Lo, Lo + FVector(T.N * T.Step, T.N * T.Step, 600.0)));
		}
		if (T.bCollDirty && T.CookVersion < 0 && Cooks < 4)
		{
			T.CookBefore = C->GetBodySetup();
			C->UpdateCollision(false);   // async cook (game world)
			T.CookVersion = T.Version;
			T.CookT = Z.Now;
			T.bCollDirty = false;
			++Cooks;
		}
	}
}

void UBRTerrainDigSubsystem::TickHoles()
{
	FBRTerrainState& Z = S();
	int32 Budget = DigCfg().MaxSwapsPerFrame;
	for (int32 Li = 0; Li < Z.Lands.Num() && Budget > 0; ++Li)
	{
		if (Z.DirtyHfs[Li].Num() == 0)
		{
			continue;
		}
		TSet<int32> Now;
		for (auto It = Z.DirtyHfs[Li].CreateIterator(); It && Now.Num() < Budget; ++It)
		{
			Now.Add(*It);
			It.RemoveCurrent();
		}
		int32 Sw = 0;
		const double M = ApplyHoles(Z.Lands[Li], Z.HoleQuads[Li], Now, Sw);
		Budget -= FMath::Max(1, Sw);
		Z.Swaps += Sw;
		if (Sw > 0)
		{
			Z.SwapMs.Add(static_cast<float>(M / Sw));
		}
	}
	if (Z.PostHoleWake.Num() > 0)
	{
		bool bPending = false;
		for (const TSet<int32>& Dh : Z.DirtyHfs)
		{
			bPending |= Dh.Num() > 0;
		}
		if (!bPending)
		{
			for (const FBox& B : Z.PostHoleWake)
			{
				WakeBodies(B);
			}
			Z.PostHoleWake.Reset();
		}
	}
}

void UBRTerrainDigSubsystem::EvictTile(const FIntVector& Key)
{
	FBRTerrainState& Z = S();
	TSharedPtr<FTile> T;
	if (!Z.Tiles.RemoveAndCopyValue(Key, T) || !T.IsValid())
	{
		return;
	}
	++Z.Evicted;
	if (Z.Lands.IsValidIndex(T->Land))
	{
		FLand& L = Z.Lands[T->Land];
		const FIntPoint Q0(T->Key.X * L.TileQuads, T->Key.Y * L.TileQuads), Q1 = Q0 + FIntPoint(L.TileQuads, L.TileQuads);
		if (T->bCollLanded)
		{
			for (int32 Y = Q0.Y; Y < Q1.Y; ++Y)
			{
				for (int32 X = Q0.X; X < Q1.X; ++X)
				{
					Z.HoleQuads[T->Land].Remove(FIntPoint(X, Y));
				}
			}
			// restore the landscape collision now (before the tile's own collision goes away)
			TSet<int32> Hfs;
			HfsForQuads(L, Q0, Q1, Hfs);
			int32 Sw = 0;
			ApplyHoles(L, Z.HoleQuads[T->Land], Hfs, Sw);
			Z.Swaps += Sw;
			Z.PostHoleWake.Add(FBox(FVector(T->Origin.X, T->Origin.Y, T->CompPos.Z - 300.0), FVector(T->Origin.X + T->N * T->Step, T->Origin.Y + T->N * T->Step, T->CompPos.Z + 600.0)));   // FLOAT: the ground is back under the crater
		}
		if (T->bMasked)
		{
			WriteMask(L, Q0, Q1, 0);
		}
	}
	if (UDynamicMeshComponent* C = T->Comp.Get())
	{
		ALandscapeProxy::RemoveExclusionBox(FWeakObjectPtr(C));
		Z.TileOfComp.Remove(FObjectKey(C));
		C->DestroyComponent();
	}
	// W11 FLOAT: the ground of this tile is the original landscape again: the small level instances that followed the dug
	// ground (raised on a rim / sunk / hidden in the crater) go back to their original transforms (they hung over or sank
	// into the restored ground until key H). Their records stay (a later dig moves them from the original again).
	{
		const FBox2d Tb(T->Origin, T->Origin + FVector2d((T->N - 1) * T->Step, (T->N - 1) * T->Step));
		TSet<UInstancedStaticMeshComponent*> Dirty;
		for (const FBRTerrainState::FMovedInst& M : Z.MovedInst)
		{
			UInstancedStaticMeshComponent* Ic = M.C.Get();
			if (Ic && Tb.IsInside(FVector2d(M.Orig.GetLocation().X, M.Orig.GetLocation().Y)))
			{
				Ic->UpdateInstanceTransform(M.Idx, M.Orig, true, false, true);
				Dirty.Add(Ic);
			}
		}
		for (UInstancedStaticMeshComponent* Ic : Dirty)
		{
			Ic->MarkRenderStateDirty();
		}
	}
}

void UBRTerrainDigSubsystem::WakeBodies(const FBox& Box)
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	if (UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>())
	{
		Ds->WakeRegion(Box, 4.f);   // FLOAT: also frozen pieces and baked crumbs (they never wake by themselves)
	}
	TArray<FOverlapResult> Ov;
	FCollisionObjectQueryParams Obj;
	Obj.AddObjectTypesToQuery(ECC_PhysicsBody);
	Obj.AddObjectTypesToQuery(ECC_WorldDynamic);
	Obj.AddObjectTypesToQuery(ECC_Destructible);   // LEAD (CORE round 3): small debris (< fragments.physics.smallDebrisCm) uses this channel
	W->OverlapMultiByObjectType(Ov, Box.GetCenter(), FQuat::Identity, Obj, FCollisionShape::MakeBox(Box.GetExtent()), FCollisionQueryParams(SCENE_QUERY_STAT(BRTerrainWake), false));
	for (const FOverlapResult& O : Ov)
	{
		UPrimitiveComponent* C = O.GetComponent();
		if (C && C->IsSimulatingPhysics())
		{
			C->WakeAllRigidBodies();
		}
	}
}

void UBRTerrainDigSubsystem::SpawnClumps(const FVector& At, const FVector& Up, const FVector& Kick, int32 Count, double RMin, double RMax, double SpeedMs, double MaxCm3)
{
	UBRDestructionSubsystem* D = GetWorld() ? GetWorld()->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
	FBRTerrainState& Z = S();
	if (!D || Count <= 0 || RMax <= 0.5)
	{
		return;
	}
	const FCfg& Cf = DigCfg();
	FBRFragmentDesc Desc;
	Desc.MatId = Cf.ClumpMat;
	Desc.Arch = EBRDestMat::Soil;
	if (Z.PatchMat)
	{
		Desc.Materials.Add(Z.PatchMat);
	}
	Desc.bFx = false;
	Desc.Depth = 1;
	const double Rho = BRData::ResolveMaterial(Cf.ClumpMat, EBRDestMat::Soil).DensityKgM3;
	double Vol = 0.0;
	const FVector U = Up.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	for (int32 I = 0; I < Count; ++I)
	{
		const double R = FMath::Max(0.8, FMath::Lerp(RMin, FMath::Max(RMin, RMax), FMath::Pow(FMath::FRand(), 2.0)));   // more small than big
		const double V = 4.0 / 3.0 * UE_DOUBLE_PI * R * R * R * 0.7;
		if (MaxCm3 > 0.0 && Vol + V > MaxCm3 && I > 0)
		{
			break;
		}
		Vol += V;
		UE::Geometry::FDynamicMesh3 M;
		BuildClumpMesh(R, FMath::Rand(), M);
		// ejection: up-and-out cone (blasts: radial), plus the bullet's bounce direction
		const FVector Side = FMath::VRand();
		FVector Dir = (U * 1.2 + (Side - U * FVector::DotProduct(Side, U)) * 0.8 + Kick * 0.6).GetSafeNormal();
		const double Sp = SpeedMs * 100.0 * FMath::FRandRange(0.6, 1.3) * FMath::Pow(2.0 / FMath::Max(1.0, R), 0.25);   // small clods fly faster
		Desc.MassKg = static_cast<float>(V * 1e-6 * Rho);
		const FTransform Xf(FRotator(FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f)).Quaternion(),
		                    At + U * (R + 2.0) + (Side - U * FVector::DotProduct(Side, U)) * R);
		D->SpawnFragment(MoveTemp(M), Xf, Dir * Sp, FMath::VRand() * FMath::FRandRange(2.f, 12.f), Desc, false);
		++Z.Clumps;
	}
}

// ─── level instances on dug ground ──────────────────────────────────────────────────────────────────────────────────
void UBRTerrainDigSubsystem::SettleInstances(const FBox2d& Box)
{
	FBRTerrainState& Z = S();
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	if (!Z.bIsmScanned)
	{
		// small decorative instances only (flowers, grass clumps, pebbles, litter of the Veg / Detail / Clutter levels):
		// trees, structures and destructible props are left to their own systems
		Z.bIsmScanned = true;
		for (TObjectIterator<UInstancedStaticMeshComponent> It; It; ++It)
		{
			UInstancedStaticMeshComponent* C = *It;
			if (!C || C->GetWorld() != W || !C->GetStaticMesh() || C->GetInstanceCount() == 0 || C->IsTemplate())
			{
				continue;
			}
			const FString Lvl = C->GetComponentLevel() ? C->GetComponentLevel()->GetOutermost()->GetName() : FString();
			// W14 CORE: the map profile's levels.clutter + levels.veg (Range_Main: Range_Veg / Range_Detail / Range_Clutter)
			const FBRMapProfile& Prof = BRMap::Profile(W);
			const bool bListed = Prof.bHasClutter || Prof.bHasVeg ? (BRMap::LevelIn(Lvl, Prof.ClutterLevels) || BRMap::LevelIn(Lvl, Prof.VegLevels))
			                                                      : (Lvl.Contains(TEXT("Range_Veg")) || Lvl.Contains(TEXT("Range_Detail")) || Lvl.Contains(TEXT("Range_Clutter")));
			if (!bListed)
			{
				continue;
			}
			if (C->GetStaticMesh()->GetBounds().SphereRadius > 120.0)
			{
				continue;
			}
			Z.Isms.Add(C);
		}
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN %d small level instance components follow the dug ground"), Z.Isms.Num());
	}
	const FBox B3(FVector(Box.Min.X, Box.Min.Y, -1e6), FVector(Box.Max.X, Box.Max.Y, 1e6));
	for (const TWeakObjectPtr<UInstancedStaticMeshComponent>& Wc : Z.Isms)
	{
		UInstancedStaticMeshComponent* C = Wc.Get();
		if (!C || !C->Bounds.GetBox().Intersect(B3))
		{
			continue;
		}
		const TArray<int32> Ids = C->GetInstancesOverlappingBox(B3, true);
		bool bAny = false;
		for (int32 Id : Ids)
		{
			const TPair<FObjectKey, int32> Key(FObjectKey(C), Id);
			FTransform Orig;
			if (const int32* Mi = Z.MovedIndex.Find(Key))
			{
				Orig = Z.MovedInst[*Mi].Orig;
			}
			else if (!C->GetInstanceTransform(Id, Orig, true))
			{
				continue;
			}
			const FVector P = Orig.GetLocation();
			if (!Box.IsInside(FVector2d(P.X, P.Y)))
			{
				continue;
			}
			double Gz = 0.0, Lz = 0.0;
			bool bL = false;
			for (const FLand& L : Z.Lands)
			{
				if (LandHeight(L, FVector2d(P.X, P.Y), Lz))
				{
					bL = true;
					break;
				}
			}
			if (!bL || !GroundHeight(FVector2d(P.X, P.Y), Gz))
			{
				continue;
			}
			const double Dz = Gz - Lz;
			if (FMath::Abs(Dz) < 0.5 && !Z.MovedIndex.Contains(Key))
			{
				continue;
			}
			if (!Z.MovedIndex.Contains(Key))
			{
				Z.MovedIndex.Add(Key, Z.MovedInst.Num());
				Z.MovedInst.Add({C, Id, Orig});
			}
			FTransform Nx = Orig;
			if (Dz < -12.0)
			{
				// the soil it stood in was thrown out: gone with the ejecta
				Nx.SetScale3D(FVector(1e-3));
				Nx.AddToTranslation(FVector(0, 0, Dz - 50.0));
				++Z.InstHidden;
			}
			else
			{
				Nx.AddToTranslation(FVector(0, 0, Dz));
				++Z.InstMoved;
			}
			C->UpdateInstanceTransform(Id, Nx, true, false, true);
			bAny = true;
		}
		if (bAny)
		{
			C->MarkRenderStateDirty();
		}
	}
}

void UBRTerrainDigSubsystem::RestoreInstances()
{
	FBRTerrainState& Z = S();
	TSet<UInstancedStaticMeshComponent*> Dirty;
	for (const FBRTerrainState::FMovedInst& M : Z.MovedInst)
	{
		if (UInstancedStaticMeshComponent* C = M.C.Get())
		{
			C->UpdateInstanceTransform(M.Idx, M.Orig, true, false, true);
			Dirty.Add(C);
		}
	}
	for (UInstancedStaticMeshComponent* C : Dirty)
	{
		C->MarkRenderStateDirty();
	}
	Z.MovedInst.Reset();
	Z.MovedIndex.Reset();
}

void UBRTerrainDigSubsystem::ResetAll()
{
	if (!St.IsValid())
	{
		return;
	}
	FBRTerrainState& Z = *St;
	++Z.Gen;   // results of a running job are dropped
	Z.Pending.Reset();
	for (int32 Li = 0; Li < Z.Lands.Num(); ++Li)
	{
		RestoreHoles(Z.Lands[Li]);
		ClearMask(Z.Lands[Li]);
		Z.HoleQuads[Li].Reset();
		Z.DirtyHfs[Li].Reset();
	}
	for (TPair<FIntVector, TSharedPtr<FTile>>& It : Z.Tiles)
	{
		if (UDynamicMeshComponent* C = It.Value->Comp.Get())
		{
			ALandscapeProxy::RemoveExclusionBox(FWeakObjectPtr(C));
			C->DestroyComponent();
		}
	}
	RestoreInstances();
	const int32 N = Z.Tiles.Num();
	Z.Tiles.Reset();
	Z.TileOfComp.Reset();
	if (N > 0)
	{
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN reset: %d patches removed, landscape collision + mask restored"), N);
	}
}

void UBRTerrainDigSubsystem::Tick(float DeltaTime)
{
	FBRTerrainState& Z = S();
	Z.Now += DeltaTime;
	if (!Z.bScanned && DigCfg().bEnable && Z.Now < 60.0)
	{
		EnsureScanned();   // at level load (sublevels arrive ~frame 60): content check + renderer switch before the first hit
	}
	ApplyJob();
	LaunchJob();
	TickCollision();
	TickHoles();
	TickTests(DeltaTime);
}

FString UBRTerrainDigSubsystem::StatsString() const
{
	const FBRTerrainState* Z = St.Get();
	if (!Z)
	{
		return TEXT("BRTERRAIN: idle (nothing dug)");
	}
	float A50, A99, AMx, W50, W99, WMx, H50, H99, HMx, S50, S99, SMx;
	BrtPct(Z->ApplyMs, A50, A99, AMx);
	BrtPct(Z->WorkerMs, W50, W99, WMx);
	BrtPct(Z->HitMs, H50, H99, HMx);
	BrtPct(Z->SwapMs, S50, S99, SMx);
	FString Out = FString::Printf(TEXT("BRTERRAIN stats: hits %d (skipped %d), blasts %d, craters %d, jobs %d, patches %d (created %d, evicted %d), clumps %d, removed %.1f L | "
	                                   "hit gt p50 %.3f p99 %.3f max %.3f ms | apply p50 %.2f p99 %.2f max %.2f ms | worker p50 %.2f p99 %.2f max %.2f ms | swap/comp p50 %.3f max %.3f ms (%d)"),
	                              Z->Hits, Z->Skipped, Z->Blasts, Z->Craters, Z->Jobs, Z->Tiles.Num(), Z->Created, Z->Evicted, Z->Clumps, Z->RemovedCm3 / 1000.0,
	                              H50, H99, HMx, A50, A99, AMx, W50, W99, WMx, S50, SMx, Z->Swaps);
	for (const FLand& L : Z->Lands)
	{
		Out += TEXT(" | ") + HfStats(L);
	}
	Out += FString::Printf(TEXT(" | level instances moved %d hidden %d (live %d)"), Z->InstMoved, Z->InstHidden, Z->MovedInst.Num());
	Out += FString::Printf(TEXT(" | content %s (%s)"), Z->bContent ? TEXT("ok") : TEXT("missing"), *Z->ContentWhy);
	return Out;
}
