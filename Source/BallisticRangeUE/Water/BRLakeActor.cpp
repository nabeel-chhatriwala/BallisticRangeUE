// LAKE agent: lake render actor (see BRLakeActor.h).
#include "Water/BRLakeActor.h"

#include "Components/StaticMeshComponent.h"
#include "Components/DecalComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "Rendering/Texture2DResource.h"
#include "HAL/IConsoleManager.h"   // W12 STUTTER

// W12 STUTTER: memory growth (SWEEP, headless sweeps: 7 -> 16.5 GB, not freed by obj gc). UploadSim / UploadRipples allocate the
// pixel array + region with new and free them in the UpdateTextureRegions cleanup callback, but UTexture2D::UpdateTextureRegions
// only enqueues (and so only ever calls the cleanup) when the texture HAS a render resource; without one (-nullrhi, or a texture
// whose resource is not created yet) both allocations leaked: the 752 x 328 FFloat16 sim = 493 KB per frame = ~45 MB/s from the
// first splash on (LLM EngineMisc +5.5 GB in 2.5 min). Now nothing is allocated unless the upload can happen.
// br.water.UploadNeedsResource 0 = old behaviour.
static TAutoConsoleVariable<int32> CVarWaterUploadNeedsResource(TEXT("br.water.UploadNeedsResource"), 1,
	TEXT("W12 STUTTER: 1 = lake texture uploads are skipped (nothing allocated) while the texture has no render resource (else every upload leaked its pixel copy, ~45 MB/s headless); 0 = old."));

static bool BRLakeCanUpload(UTexture2D* T)
{
	if (!T)
	{
		return false;
	}
	if (CVarWaterUploadNeedsResource.GetValueOnGameThread() == 0)
	{
		return true;
	}
	return !T->IsCurrentlyVirtualTextured() && T->GetResource() && T->GetResource()->GetTexture2DResource();
}

DEFINE_LOG_CATEGORY_STATIC(LogBRLake, Log, All);

namespace
{
const TCHAR* GMatWater = TEXT("/Game/BRWater/Materials/M_BRW_Water.M_BRW_Water");
const TCHAR* GMatUnder = TEXT("/Game/BRWater/Materials/M_BRW_WaterUnder.M_BRW_WaterUnder");
const TCHAR* GMatDecal = TEXT("/Game/BRWater/Materials/M_BRW_ShoreDecal.M_BRW_ShoreDecal");
const TCHAR* GMatPP = TEXT("/Game/BRWater/Materials/M_BRW_Underwater.M_BRW_Underwater");

UMaterialInterface* LakeLoadMat(const TCHAR* P)
{
	return LoadObject<UMaterialInterface>(nullptr, P, nullptr, LOAD_NoWarn | LOAD_Quiet);
}
}

ABRLakeActor::ABRLakeActor()
{
	PrimaryActorTick.bCanEverTick = false;
	Tags.Add(TEXT("BRLake"));
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	SetRootComponent(Root);
	Surface = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Surface"));
	Surface->SetupAttachment(Root);
	Surface->SetMobility(EComponentMobility::Movable);
	Surface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Surface->SetCastShadow(false);
	Surface->bReceivesDecals = false;
	Surface->bAffectDistanceFieldLighting = false;
	Surface->bAffectDynamicIndirectLighting = false;
	Surface->bVisibleInRayTracing = false;
	Surface->SetCanEverAffectNavigation(false);
	Surface->ComponentTags.Add(TEXT("BRLake"));
	Underside = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Underside"));
	Underside->SetupAttachment(Root);
	Underside->SetMobility(EComponentMobility::Movable);
	Underside->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Underside->SetCastShadow(false);
	Underside->bReceivesDecals = false;
	Underside->bAffectDistanceFieldLighting = false;
	Underside->bAffectDynamicIndirectLighting = false;
	Underside->bVisibleInRayTracing = false;
	Underside->SetCanEverAffectNavigation(false);
	Underside->SetVisibility(false);
	ShoreDecal = CreateDefaultSubobject<UDecalComponent>(TEXT("ShoreDecal"));
	ShoreDecal->SetupAttachment(Root);
	ShoreDecal->SetMobility(EComponentMobility::Movable);
	UnderwaterPP = CreateDefaultSubobject<UPostProcessComponent>(TEXT("UnderwaterPP"));
	UnderwaterPP->SetupAttachment(Root);
	UnderwaterPP->bUnbound = true;
	UnderwaterPP->Priority = 50.0f;
	UnderwaterPP->BlendWeight = 0.0f;
	UnderwaterPP->bEnabled = false;
}

UTexture2D* ABRLakeActor::MakeTex(int32 W, int32 H, EPixelFormat Fmt, const TCHAR* Name, UObject* Outer)
{
	UTexture2D* T = UTexture2D::CreateTransient(W, H, Fmt, FName(Name));
	if (!T)
	{
		return nullptr;
	}
	T->SRGB = false;
	T->Filter = TF_Bilinear;
	T->AddressX = TA_Clamp;
	T->AddressY = TA_Clamp;
	T->CompressionSettings = TC_HDR;
	T->NeverStream = true;
	T->UpdateResource();
	return T;
}

UStaticMesh* ABRLakeActor::BuildGridMesh(const FBRLakeLayout& L, bool bFlip, UMaterialInterface* Mat)
{
	// one vertex per info-grid node that touches a wet-ish cell (ground < level + 30 cm at any corner)
	const int32 NX = L.NX, NY = L.NY;
	auto G = [&](int32 X, int32 Y) { return L.GroundCm[FMath::Clamp(Y, 0, NY - 1) * NX + FMath::Clamp(X, 0, NX - 1)]; };
	TArray<uint8> Cell;
	Cell.SetNumZeroed((NX - 1) * (NY - 1));
	int32 NCells = 0;
	for (int32 Y = 0; Y < NY - 1; ++Y)
	{
		for (int32 X = 0; X < NX - 1; ++X)
		{
			const float Mn = FMath::Min(FMath::Min(G(X, Y), G(X + 1, Y)), FMath::Min(G(X, Y + 1), G(X + 1, Y + 1)));
			if (Mn < L.LevelCm + 30.0f)
			{
				Cell[Y * (NX - 1) + X] = 1;
				++NCells;
			}
		}
	}
	if (NCells == 0)
	{
		return nullptr;
	}
	FMeshDescription MD;
	FStaticMeshAttributes Attr(MD);
	Attr.Register();
	TVertexAttributesRef<FVector3f> Pos = Attr.GetVertexPositions();
	TVertexInstanceAttributesRef<FVector3f> Nrm = Attr.GetVertexInstanceNormals();
	TVertexInstanceAttributesRef<FVector3f> Tan = Attr.GetVertexInstanceTangents();
	TVertexInstanceAttributesRef<float> BSign = Attr.GetVertexInstanceBinormalSigns();
	TVertexInstanceAttributesRef<FVector2f> UV = Attr.GetVertexInstanceUVs();
	const FPolygonGroupID PG = MD.CreatePolygonGroup();
	TArray<int32> VIndex;
	VIndex.Init(INDEX_NONE, NX * NY);
	TArray<FVertexInstanceID> VInst;
	MD.ReserveNewVertices(NCells + NX + NY);
	MD.ReserveNewVertexInstances(NCells + NX + NY);
	MD.ReserveNewTriangles(NCells * 2);
	auto GetV = [&](int32 X, int32 Y) -> FVertexInstanceID
	{
		int32& I = VIndex[Y * NX + X];
		if (I == INDEX_NONE)
		{
			const FVertexID V = MD.CreateVertex();
			const FVector3f P(L.OriginCm.X + X * L.CellCm, L.OriginCm.Y + Y * L.CellCm, L.LevelCm);
			Pos[V] = P;
			const FVertexInstanceID VI = MD.CreateVertexInstance(V);
			Nrm[VI] = bFlip ? FVector3f(0, 0, -1) : FVector3f(0, 0, 1);
			Tan[VI] = FVector3f(1, 0, 0);
			BSign[VI] = bFlip ? -1.0f : 1.0f;
			UV.Set(VI, 0, FVector2f(P.X / 100.0f, P.Y / 100.0f));
			I = VInst.Add(VI);
		}
		return VInst[I];
	};
	for (int32 Y = 0; Y < NY - 1; ++Y)
	{
		for (int32 X = 0; X < NX - 1; ++X)
		{
			if (!Cell[Y * (NX - 1) + X])
			{
				continue;
			}
			const FVertexInstanceID A = GetV(X, Y), B = GetV(X + 1, Y), C = GetV(X + 1, Y + 1), D = GetV(X, Y + 1);
			// UE is left-handed: (A, C, B) faces +Z for X right / Y up
			if (!bFlip)
			{
				MD.CreateTriangle(PG, {A, C, B});
				MD.CreateTriangle(PG, {A, D, C});
			}
			else
			{
				MD.CreateTriangle(PG, {A, B, C});
				MD.CreateTriangle(PG, {A, C, D});
			}
		}
	}
	UStaticMesh* SM = NewObject<UStaticMesh>(this, bFlip ? TEXT("SM_LakeUnderside") : TEXT("SM_LakeSurface"), RF_Transient);
	SM->GetStaticMaterials().Add(FStaticMaterial(Mat, TEXT("Water")));
	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bBuildSimpleCollision = false;
	Params.bFastBuild = true;
	Params.bAllowCpuAccess = false;
	TArray<const FMeshDescription*> Descs = {&MD};
	if (!SM->BuildFromMeshDescriptions(Descs, Params))
	{
		UE_LOG(LogBRLake, Warning, TEXT("lake mesh build failed"));
		return nullptr;
	}
	// sim waves / explosion columns displace the surface (WPO)
	SM->SetPositiveBoundsExtension(FVector(0, 0, 300));
	SM->SetNegativeBoundsExtension(FVector(0, 0, 300));
	SM->CalculateExtendedBounds();
	UE_LOG(LogBRLake, Display, TEXT("lake mesh %s: %d cells, %d verts"), *SM->GetName(), NCells, VInst.Num());
	return SM;
}

bool ABRLakeActor::Build(const FBRLakeLayout& L)
{
	UMaterialInterface* MW = LakeLoadMat(GMatWater);
	if (!MW)
	{
		UE_LOG(LogBRLake, Warning, TEXT("lake: %s missing"), GMatWater);
		return false;
	}
	WaterMID = UMaterialInstanceDynamic::Create(MW, this);
	SurfaceMesh = BuildGridMesh(L, false, WaterMID);
	if (!SurfaceMesh)
	{
		return false;
	}
	Surface->SetStaticMesh(SurfaceMesh);
	Surface->SetMaterial(0, WaterMID);
	WaterBounds = Surface->Bounds.GetBox();
	if (UMaterialInterface* MU = LakeLoadMat(GMatUnder))
	{
		UnderMID = UMaterialInstanceDynamic::Create(MU, this);
		UndersideMesh = BuildGridMesh(L, true, UnderMID);
		if (UndersideMesh)
		{
			Underside->SetStaticMesh(UndersideMesh);
			Underside->SetMaterial(0, UnderMID);
		}
	}
	// dynamic textures
	SimW = L.SimNX; SimH = L.SimNY;
	SimTex = MakeTex(SimW, SimH, PF_R16F, TEXT("T_BRW_Sim"), this);
	RipTex = MakeTex(32, 1, PF_A32B32G32R32F, TEXT("T_BRW_Rip"), this);
	RipTex->Filter = TF_Nearest;
	InfoTex = MakeTex(L.NX, L.NY, PF_R16F, TEXT("T_BRW_Info"), this);
	{
		TArray<FFloat16> Px;
		Px.SetNum(L.NX * L.NY);
		for (int32 I = 0; I < Px.Num(); ++I)
		{
			Px[I] = FFloat16((L.LevelCm - L.GroundCm[I]) / 100.0f);   // depth in metres (negative = dry, height above water)
		}
		if (BRLakeCanUpload(InfoTex))   // W12 STUTTER (see BRLakeCanUpload)
		{
		FUpdateTextureRegion2D* R = new FUpdateTextureRegion2D(0, 0, 0, 0, L.NX, L.NY);
		TArray<FFloat16>* Keep = new TArray<FFloat16>(MoveTemp(Px));
		InfoTex->UpdateTextureRegions(0, 1, R, L.NX * sizeof(FFloat16), sizeof(FFloat16), (uint8*)Keep->GetData(),
			[Keep](uint8*, const FUpdateTextureRegion2D* Reg) { delete Keep; delete Reg; });
		}
	}
	TArray<float> Zero;
	Zero.SetNumZeroed(SimW * SimH);
	UploadSim(Zero, FIntRect(0, 0, SimW, SimH));
	UploadRipples(TArray<FVector4f>());
	const FLinearColor SimRect(L.SimOriginCm.X, L.SimOriginCm.Y, L.SimNX * L.SimCellCm, L.SimNY * L.SimCellCm);
	// texel centres of the info grid sit on the grid nodes
	const FLinearColor InfoRect(L.OriginCm.X - 0.5f * L.CellCm, L.OriginCm.Y - 0.5f * L.CellCm, L.NX * L.CellCm, L.NY * L.CellCm);
	auto SetCommon = [&](UMaterialInstanceDynamic* M)
	{
		if (!M) { return; }
		M->SetTextureParameterValue(TEXT("SimTex"), SimTex);
		M->SetTextureParameterValue(TEXT("RipTex"), RipTex);
		M->SetTextureParameterValue(TEXT("InfoTex"), InfoTex);
		M->SetVectorParameterValue(TEXT("SimRect"), SimRect);
		M->SetVectorParameterValue(TEXT("InfoRect"), InfoRect);
		M->SetScalarParameterValue(TEXT("Level"), L.LevelCm);
	};
	SetCommon(WaterMID);
	SetCommon(UnderMID);
	// shore / lake-bed decal: projects down over the whole lake box
	if (UMaterialInterface* MD = LakeLoadMat(GMatDecal))
	{
		DecalMID = UMaterialInstanceDynamic::Create(MD, this);
		SetCommon(DecalMID);
		const FVector2D C = L.OriginCm + FVector2D((L.NX - 1) * L.CellCm, (L.NY - 1) * L.CellCm) * 0.5;
		const FVector2D H = FVector2D((L.NX - 1) * L.CellCm, (L.NY - 1) * L.CellCm) * 0.5;
		ShoreDecal->SetWorldLocationAndRotation(FVector(C.X, C.Y, L.LevelCm), FRotator(-90.0f, 0.0f, 0.0f));
		ShoreDecal->DecalSize = FVector(450.0f, H.Y, H.X);
		ShoreDecal->SetDecalMaterial(DecalMID);
		ShoreDecal->SetFadeScreenSize(0.0f);
		ShoreDecal->SortOrder = -10;
		ShoreDecal->MarkRenderStateDirty();
	}
	if (UMaterialInterface* MP = LakeLoadMat(GMatPP))
	{
		PPMID = UMaterialInstanceDynamic::Create(MP, this);
		SetCommon(PPMID);
		UnderwaterPP->Settings.WeightedBlendables.Array.Add(FWeightedBlendable(1.0f, PPMID));
	}
	return true;
}

void ABRLakeActor::UpdateMaterials(float SimTime, const FVector2D& WindDirTo, float WindSpeedMs, float Gust, int32 NumRipples, float CamDepthCm)
{
	const FLinearColor Wind(WindDirTo.X, WindDirTo.Y, WindSpeedMs, Gust);
	for (UMaterialInstanceDynamic* M : {WaterMID.Get(), UnderMID.Get(), DecalMID.Get(), PPMID.Get()})
	{
		if (M)
		{
			M->SetScalarParameterValue(TEXT("SimTime"), SimTime);
			M->SetScalarParameterValue(TEXT("NumRip"), (float)NumRipples);
			M->SetVectorParameterValue(TEXT("Wind"), Wind);
			M->SetScalarParameterValue(TEXT("CamDepth"), CamDepthCm);
		}
	}
	// underwater: the underside + fog post-process only while the camera is below the surface
	const bool bUnder = CamDepthCm > 0.0f;
	if ((LastCamDepth > 0.0f) != bUnder || LastCamDepth < -0.5f)
	{
		Underside->SetVisibility(bUnder && UndersideMesh != nullptr);
		UnderwaterPP->bEnabled = bUnder && PPMID != nullptr;
		UnderwaterPP->BlendWeight = bUnder ? 1.0f : 0.0f;
	}
	LastCamDepth = bUnder ? CamDepthCm : 0.0f;
}

void ABRLakeActor::ApplyParams(const TMap<FName, float>& Scalars, const TMap<FName, FLinearColor>& Vectors)
{
	for (UMaterialInstanceDynamic* M : {WaterMID.Get(), UnderMID.Get(), DecalMID.Get(), PPMID.Get()})
	{
		if (!M)
		{
			continue;
		}
		for (const TPair<FName, float>& P : Scalars)
		{
			M->SetScalarParameterValue(P.Key, P.Value);
		}
		for (const TPair<FName, FLinearColor>& P : Vectors)
		{
			M->SetVectorParameterValue(P.Key, P.Value);
		}
	}
}

void ABRLakeActor::UploadSim(const TArray<float>& HeightsM, const FIntRect& RectIn)
{
	if (!SimTex || HeightsM.Num() != SimW * SimH || !BRLakeCanUpload(SimTex))   // W12 STUTTER: no resource = no allocation
	{
		return;
	}
	FIntRect Rect = RectIn;
	Rect.Clip(FIntRect(0, 0, SimW, SimH));
	const int32 W = Rect.Width(), H = Rect.Height();
	if (W <= 0 || H <= 0)
	{
		return;
	}
	TArray<FFloat16>* Px = new TArray<FFloat16>();
	Px->SetNumUninitialized(W * H);
	for (int32 Y = 0; Y < H; ++Y)
	{
		const float* Src = &HeightsM[(Rect.Min.Y + Y) * SimW + Rect.Min.X];
		FFloat16* Dst = &(*Px)[Y * W];
		for (int32 X = 0; X < W; ++X)
		{
			Dst[X] = FFloat16(Src[X]);
		}
	}
	FUpdateTextureRegion2D* R = new FUpdateTextureRegion2D(Rect.Min.X, Rect.Min.Y, 0, 0, W, H);
	SimTex->UpdateTextureRegions(0, 1, R, W * sizeof(FFloat16), sizeof(FFloat16), (uint8*)Px->GetData(),
		[Px](uint8*, const FUpdateTextureRegion2D* Reg) { delete Px; delete Reg; });
}

void ABRLakeActor::UploadRipples(const TArray<FVector4f>& Ripples)
{
	if (!RipTex || !BRLakeCanUpload(RipTex))   // W12 STUTTER: no resource = no allocation
	{
		return;
	}
	TArray<FVector4f>* Px = new TArray<FVector4f>();
	Px->SetNumZeroed(32);
	for (int32 I = 0; I < FMath::Min(32, Ripples.Num()); ++I)
	{
		(*Px)[I] = Ripples[I];
	}
	FUpdateTextureRegion2D* R = new FUpdateTextureRegion2D(0, 0, 0, 0, 32, 1);
	RipTex->UpdateTextureRegions(0, 1, R, 32 * sizeof(FVector4f), sizeof(FVector4f), (uint8*)Px->GetData(),
		[Px](uint8*, const FUpdateTextureRegion2D* Reg) { delete Px; delete Reg; });
}

UInstancedStaticMeshComponent* ABRLakeActor::MakeFxIsm(const FName& Name, UMaterialInterface* Material, int32 SortPriority)
{
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (!Plane)
	{
		return nullptr;
	}
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this, Name);
	C->SetMobility(EComponentMobility::Movable);
	C->SetupAttachment(Root);
	C->SetStaticMesh(Plane);
	C->NumCustomDataFloats = 8;
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCastShadow(false);
	C->bReceivesDecals = false;
	C->SetGenerateOverlapEvents(false);
	C->bAffectDistanceFieldLighting = false;
	C->bAffectDynamicIndirectLighting = false;
	C->bVisibleInRayTracing = false;
	C->SetCanEverAffectNavigation(false);
	C->TranslucencySortPriority = SortPriority;
	if (Material)
	{
		C->SetMaterial(0, Material);
	}
	C->RegisterComponent();
	return C;
}

UHierarchicalInstancedStaticMeshComponent* ABRLakeActor::MakePlantHism(UStaticMesh* Mesh, UMaterialInterface* Material, float CullCm)
{
	if (!Mesh)
	{
		return nullptr;
	}
	UHierarchicalInstancedStaticMeshComponent* C = NewObject<UHierarchicalInstancedStaticMeshComponent>(this);
	C->SetMobility(EComponentMobility::Movable);
	C->SetupAttachment(Root);
	C->SetStaticMesh(Mesh);
	if (Material)
	{
		for (int32 I = 0; I < Mesh->GetStaticMaterials().Num(); ++I)
		{
			C->SetMaterial(I, Material);
		}
	}
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCastShadow(true);
	// swaying grass would invalidate the virtual shadow map cache every frame: keep its shadow cached (rigid)
	C->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;
	C->SetCanEverAffectNavigation(false);
	C->bAffectDistanceFieldLighting = false;
	C->InstanceEndCullDistance = (int32)CullCm;
	C->InstanceStartCullDistance = (int32)(CullCm * 0.8f);
	C->RegisterComponent();
	return C;
}
