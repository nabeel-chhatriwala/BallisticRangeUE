// BRDamageSurface.cpp — W2 SURFACE (phase 2 of the research plan): every hit / cut carries material memory.
//
//  * Impact marks: per-material DBuffer decal sets (/Game/BRDestruction/Surface/T_BRS_<set>_{L,H,N}, 4 variants each)
//    on M_BRS_ImpactDecal: layer masks (fresh material / powder-primer-crush / core) coloured from the material data,
//    parallax occlusion with a frame built from screen derivatives (rotation-proof, world-space normal), a back-face /
//    grazing fade so a thin sheet's far side is not stamped. POM runs only on the nearest N marks (LOD tick). Deferred
//    decals cannot write pixel depth offset (UE 5.8 IsPropertyActive: no MP_PixelDepthOffset in MD_DeferredDecal); real
//    depth on converted objects comes from the geometry edit, PDO-free POM supplies the rest. Optional normal-only
//    "relief" decal (dish of a dented sheet). Glass is translucent (DBuffer decals do not apply): crack marks are small
//    translucent quads. Marks attach to the struck component (they ride on debris) and follow conversions.
//  * Damage memory (Frostbite-style): a per-component hit list (+ cut planes) in local space drives damage bands in the
//    "wrap" masters (copies of the project masters + band code): exposed under-layer / crushed band / dust stain around
//    holes, craters and break edges, edge normals, and masked see-through holes for perforations the geometry has not cut.
//    Applied by swapping the slots of converted (dynamic-mesh) components to MIDs of the wrap masters with every
//    parameter copied (no existing asset is modified).
//  * Interior: M_BRS_Interior, object-space triplanar fresh material (wood side grain + procedural end-grain rings along
//    the member's long axis, concrete aggregate, rock, bare steel, glass edge, foam / plastic, rubber, fibre), same bands.
// Everything tunable: Config/BRData/surface.json (hot reload). Game thread only.
#include "Destruction/BRDamageSurface.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/DecalComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "UObject/GCObject.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRSurf, Log, All);
static TAutoConsoleVariable<int32> CVarSurfEnable(TEXT("br.surf.Enable"), 1, TEXT("SURFACE impact marks / damage bands / interiors (0 = off: BRDestFx decals, flat interiors)."));
static TAutoConsoleVariable<int32> CVarSurfLog(TEXT("br.surf.Log"), 0, TEXT("Log every SURFACE mark (set, size, variant, cost)."));
// W11 FLOAT: a mark (crack quad on glass, bullet-hole decal) whose surface was hidden / destroyed and not handed to a
// replacement stays where the surface was: the glass crack quad is real geometry and hangs in mid-air. They go now.
static TAutoConsoleVariable<int32> CVarSurfDropOrphans(TEXT("br.surf.DropOrphans"), 1, TEXT("W11 FLOAT: 1 (default) = marks whose surface was hidden / destroyed (or whose instance is gone) are removed; 0 = old behaviour."));

namespace BRSurfImpl
{
using namespace UE::Geometry;

const TCHAR* GDir = TEXT("/Game/BRDestruction/Surface/");
constexpr int32 GMaxHits = 16;     // hit slots in the wrap / interior masters (BRS_H0..15)
constexpr int32 GMaxPlanes = 4;    // cut-plane slots (BRS_P0..3)

// ─── keep-alive for loaded assets / shared MIDs ─────────────────────────────────────────────────────────────────────
struct FKeep : public FGCObject
{
	TArray<TObjectPtr<UObject>> Objs;
	virtual void AddReferencedObjects(FReferenceCollector& Collector) override { Collector.AddReferencedObjects(Objs); }
	virtual FString GetReferencerName() const override { return TEXT("BRDamageSurface"); }
};
FKeep& Keep()
{
	static FKeep* K = new FKeep();   // never destroyed (module lifetime)
	return *K;
}

template <class T>
T* LoadCached(const FString& NameOrPath)
{
	static TMap<FString, TWeakObjectPtr<UObject>> Cache;
	if (NameOrPath.IsEmpty() || NameOrPath == TEXT("none"))
	{
		return nullptr;
	}
	if (const TWeakObjectPtr<UObject>* W = Cache.Find(NameOrPath))
	{
		if (W->IsValid())
		{
			return Cast<T>(W->Get());
		}
	}
	FString Path = NameOrPath.StartsWith(TEXT("/")) ? NameOrPath : FString(GDir) + NameOrPath;
	if (!Path.Contains(TEXT(".")))
	{
		Path += TEXT(".") + FPaths::GetBaseFilename(Path);
	}
	T* O = LoadObject<T>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	Cache.Add(NameOrPath, O);
	if (O)
	{
		Keep().Objs.AddUnique(O);
	}
	return O;
}

// ─── config: Config/BRData/surface.json ─────────────────────────────────────────────────────────────────────────────
struct FCfgFile
{
	TSharedPtr<FJsonObject> Root;
	FDateTime Stamp;
	double LastCheck = -1.0;
	int32 Version = 0;
};
FCfgFile GCfg;

const TSharedPtr<FJsonObject>& Cfg()
{
	const double Now = FPlatformTime::Seconds();
	if (!GCfg.Root.IsValid() || Now - GCfg.LastCheck > 1.0)
	{
		GCfg.LastCheck = Now;
		const FString Path = BRData::Root() / TEXT("surface.json");
		const FDateTime Ts = IFileManager::Get().GetTimeStamp(*Path);
		if (!GCfg.Root.IsValid() || Ts != GCfg.Stamp)
		{
			FString Err;
			TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(Path, &Err);
			if (J.IsValid())
			{
				GCfg.Root = J;
				++GCfg.Version;
				UE_LOG(LogBRSurf, Log, TEXT("BRSURF config loaded (%s), version %d"), *Path, GCfg.Version);
			}
			else
			{
				if (!GCfg.Root.IsValid())
				{
					GCfg.Root = MakeShared<FJsonObject>();
				}
				UE_LOG(LogBRSurf, Warning, TEXT("BRSURF config %s: %s (keeping the previous one)"), *Path, *Err);
			}
			GCfg.Stamp = Ts;
		}
	}
	return GCfg.Root;
}

double GNum(const TCHAR* P, double D) { return BRData::Num(Cfg(), P, D); }
FString GStr(const TCHAR* P, const FString& D) { return BRData::Str(Cfg(), P, D); }

/** Lookup chain for one material: surface.materials.<id>.<section>, surface.<section>.<archetype>, surface.<section>.default. */
struct FChain
{
	TArray<TSharedPtr<FJsonObject>> L;
	const FBRMaterialDef* M = nullptr;

	const TSharedPtr<FJsonObject>* Find(const FString& K) const
	{
		for (const TSharedPtr<FJsonObject>& O : L)
		{
			if (O.IsValid() && O->HasField(K))
			{
				return &O;
			}
		}
		return nullptr;
	}
	float Num(const TCHAR* K, double D) const
	{
		const TSharedPtr<FJsonObject>* O = Find(K);
		return static_cast<float>(O ? BRData::Num(*O, K, D) : D);
	}
	bool Bool(const TCHAR* K, bool D) const
	{
		const TSharedPtr<FJsonObject>* O = Find(K);
		return O ? BRData::Bool(*O, K, D) : D;
	}
	FString Str(const TCHAR* K, const FString& D = FString()) const
	{
		const TSharedPtr<FJsonObject>* O = Find(K);
		return O ? BRData::Str(*O, K, D) : D;
	}
	FVector Vec(const TCHAR* K, const FVector& D) const
	{
		const TSharedPtr<FJsonObject>* O = Find(K);
		return O ? BRData::Vec(*O, K, D) : D;
	}
	TArray<int32> Ints(const TCHAR* K, const TArray<int32>& D) const
	{
		const TSharedPtr<FJsonObject>* O = Find(K);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (!O || !(*O)->TryGetArrayField(K, A) || !A || A->Num() == 0)
		{
			return D;
		}
		TArray<int32> R;
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			R.Add(static_cast<int32>(V->AsNumber()));
		}
		return R;
	}
	/** Colour: [r,g,b] linear / "#rrggbb" / name, or "interior" (the material's interiorColor) / "look" (look.color);
	 *  multiplied by <key>K. */
	FLinearColor Col(const TCHAR* K, const FLinearColor& D) const
	{
		const float Mul = Num(*(FString(K) + TEXT("K")), 1.0);
		const TSharedPtr<FJsonObject>* O = Find(K);
		if (!O)
		{
			return D * Mul;
		}
		const FString S = BRData::Str(*O, K, FString());
		FLinearColor C = D;
		if (S == TEXT("interior") && M)
		{
			C = M->InteriorColor;
		}
		else if (S == TEXT("look") && M)
		{
			C = M->Json.IsValid() ? BRData::Color(M->Json, TEXT("look.color"), M->InteriorColor) : M->InteriorColor;
		}
		else
		{
			C = BRData::Color(*O, K, D);
		}
		C *= Mul;
		C.A = 1.0f;
		return C;
	}
};

FChain Chain(const TCHAR* Section, const FBRMaterialDef& M)
{
	FChain C;
	C.M = &M;
	const TSharedPtr<FJsonObject>& R = Cfg();
	if (TSharedPtr<FJsonObject> Mo = BRData::Obj(R, FString::Printf(TEXT("materials.%s.%s"), *M.Id.ToString(), Section)))
	{
		C.L.Add(Mo);
	}
	if (TSharedPtr<FJsonObject> Ao = BRData::Obj(R, FString::Printf(TEXT("%s.%s"), Section, BRData::ArchetypeName(M.Archetype))))
	{
		C.L.Add(Ao);
	}
	if (TSharedPtr<FJsonObject> Do = BRData::Obj(R, FString::Printf(TEXT("%s.default"), Section)))
	{
		C.L.Add(Do);
	}
	return C;
}

// ─── state ──────────────────────────────────────────────────────────────────────────────────────────────────────────
struct FMark
{
	TWeakObjectPtr<UDecalComponent> Decal;
	TWeakObjectPtr<UDecalComponent> Relief;
	TWeakObjectPtr<UStaticMeshComponent> Quad;
	TWeakObjectPtr<UMaterialInstanceDynamic> Mid;
	TWeakObjectPtr<UPrimitiveComponent> Surface;
	FVector Pos = FVector::ZeroVector;
	float SizeCm = 0.f;
	int32 PomSteps = -1;     // currently set on the MID (shared path: in DecalColor.a)
	bool bPomCapable = false;
	bool bShared = false;    // shared MID, per-decal data in DecalColor (RGB hit normal, A = variant + 4 x POM steps)
	FVector HitN = FVector::UpVector;
	int32 Variant = 0;
};

struct FHit
{
	FVector Local = FVector::ZeroVector;   // component space
	FVector LocalN = FVector::UpVector;    // component-space normal (planes: plane normal)
	float R = 0.f;                         // radius (planes: band half width), component units
	uint8 Kind = 0;                        // 0 hit, 1 exit, 2 uncut perforation (masked hole), 3 cut plane
};

struct FSurf
{
	TWeakObjectPtr<UPrimitiveComponent> Comp;
	FName MatId;
	EBRDestMat Arch = EBRDestMat::Soil;
	TArray<FHit> Hits;      // stable slots (index = BRS_H<i>), at most GMaxHits; a full list replaces its oldest slot
	TArray<FHit> Planes;    // stable slots (BRS_P<i>), at most GMaxPlanes
	TArray<uint32> HitAge;  // insertion serial per hit slot (oldest is replaced first)
	uint32 Serial = 0;
	uint32 Dirty = 0;       // bit i < 16: hit slot i, bit 16 + j: plane slot j, bit 31: counts -> only these are pushed
	TArray<TPair<int32, TWeakObjectPtr<UMaterialInterface>>> Orig;   // slots we swapped -> original material
	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> Wraps;          // per-slot MIDs carrying the band parameters
	bool bWrapped = false;
	bool bMasked = false;
};
constexpr uint32 GDirtyAll = 0xFFFFFFFFu;

struct FState
{
	TWeakObjectPtr<UWorld> World;
	TArray<FMark> Marks;     // oldest first
	TMap<FObjectKey, FSurf> Surfs;
	FTSTicker::FDelegateHandle Ticker;
	BRDamageSurface::FStats Stats;
	TMap<FName, TWeakObjectPtr<UMaterialInstanceDynamic>> SharedInterior;
	uint32 Serial = 0;
};
FState GS;

bool LodTick(float);

/** Game-thread cost of every SURFACE entry point: per-call slow log (budget.logSlowMs) + per-frame total (> logFrameMs
 *  logged), Insights scopes (BRSurf_*). */
struct FSurfTime
{
	const TCHAR* Name;
	double T0;
	const UPrimitiveComponent* C;
	static uint64& Frame() { static uint64 F = 0; return F; }
	static double& FrameMs() { static double M = 0.0; return M; }
	static int32& Swaps() { static int32 N = 0; return N; }
	static void Roll()
	{
		if (Frame() != GFrameCounter)
		{
			if (FrameMs() > GNum(TEXT("budget.logFrameMs"), 1.0))
			{
				UE_LOG(LogBRSurf, Log, TEXT("BRSURF frame %llu: %.2f ms game thread, %d material swaps"), Frame(), FrameMs(), Swaps());
			}
			Frame() = GFrameCounter;
			FrameMs() = 0.0;
			Swaps() = 0;
		}
	}
	FSurfTime(const TCHAR* InName, const UPrimitiveComponent* InC) : Name(InName), T0(FPlatformTime::Seconds()), C(InC) { Roll(); }
	~FSurfTime()
	{
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		FrameMs() += Ms;
		if (Ms > GNum(TEXT("budget.logSlowMs"), 0.5))
		{
			const UDynamicMeshComponent* D = Cast<UDynamicMeshComponent>(C);
			UE_LOG(LogBRSurf, Log, TEXT("BRSURF slow %s %.2f ms on %s (%d tris), swaps this frame %d"), Name, Ms, C ? *C->GetName() : TEXT("-"),
			       D && D->GetMesh() ? D->GetMesh()->TriangleCount() : -1, Swaps());
		}
	}
};
#define BRSURF_TIME(Name, Comp) TRACE_CPUPROFILER_EVENT_SCOPE(BRSurf_##Name); FSurfTime SurfTime_(TEXT(#Name), Comp)

/** Loads every mark / interior / wrap asset once a game world starts (no synchronous load on the first hit). */
void Preload()
{
	static bool bDone = false;
	if (bDone)
	{
		return;
	}
	bDone = true;
	const double T0 = FPlatformTime::Seconds();
	int32 N = 0;
	for (const TCHAR* S : {TEXT("Masonry"), TEXT("WoodIn"), TEXT("WoodOut"), TEXT("MetalIn"), TEXT("MetalOut"), TEXT("Lead"), TEXT("Glass"), TEXT("Plastic"),
	                       TEXT("Rubber"), TEXT("Fabric"), TEXT("Paper"), TEXT("Bark")})
	{
		for (const TCHAR* K : {TEXT("L"), TEXT("H"), TEXT("N")})
		{
			N += LoadCached<UTexture>(FString::Printf(TEXT("T_BRS_%s_%s"), S, K)) ? 1 : 0;
		}
	}
	for (const TCHAR* S : {TEXT("Wood"), TEXT("Concrete"), TEXT("Rock"), TEXT("Steel"), TEXT("Brick"), TEXT("Glass"), TEXT("Plastic"), TEXT("Rubber"), TEXT("Fibre"),
	                       TEXT("Sand")})
	{
		for (const TCHAR* K : {TEXT("D"), TEXT("N"), TEXT("R")})
		{
			N += LoadCached<UTexture>(FString::Printf(TEXT("T_BRSI_%s_%s"), S, K)) ? 1 : 0;
		}
	}
	for (const TCHAR* M : {TEXT("M_BRS_ImpactDecal"), TEXT("M_BRS_ImpactRelief"), TEXT("M_BRS_ImpactDecal2"), TEXT("M_BRS_ImpactRelief2"), TEXT("M_BRS_GlassMark"),
	                       TEXT("M_BRS_Interior")})
	{
		if (UMaterialInterface* Mi = LoadCached<UMaterialInterface>(M))
		{
			++N;
			// the mark materials must be ready before the first hit (an uncompiled decal renders as a fallback black box)
			if (GNum(TEXT("budget.ensureShaders"), 1.0) > 0.0)
			{
				Mi->EnsureIsComplete();
			}
		}
	}
	// wrap masters named in surface.json halo.wraps (+ their _Masked twins) and the glTF static-switch MICs (prefixes)
	if (const TSharedPtr<FJsonObject> W = BRData::Obj(Cfg(), TEXT("halo.wraps")))
	{
		TSet<FString> Done;
		TArray<FString> Prefixes;
		for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : W->Values)
		{
			FString Target;
			const FString Key(KV.Key);
			if (!KV.Value.IsValid() || !KV.Value->TryGetString(Target) || Done.Contains(Target))
			{
				continue;
			}
			Done.Add(Target);
			if (Key.StartsWith(TEXT("_mic")))
			{
				Prefixes.Add(Target);
				continue;
			}
			if (Key.StartsWith(TEXT("_")))
			{
				continue;
			}
			N += LoadCached<UMaterialInterface>(Target) ? 1 : 0;
			N += LoadCached<UMaterialInterface>(Target + TEXT("_Masked")) ? 1 : 0;
		}
		if (Prefixes.Num())
		{
			IAssetRegistry& Ar = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
			TArray<FAssetData> Assets;
			Ar.GetAssetsByPath(FName(FString(GDir).LeftChop(1)), Assets, false);
			for (const FAssetData& A : Assets)
			{
				const FString Nm = A.AssetName.ToString();
				for (const FString& Pre : Prefixes)
				{
					if (Nm.StartsWith(Pre))
					{
						N += LoadCached<UMaterialInterface>(Nm) ? 1 : 0;
						break;
					}
				}
			}
		}
	}
	N += LoadCached<UStaticMesh>(TEXT("/Engine/BasicShapes/Plane.Plane")) ? 1 : 0;
	UE_LOG(LogBRSurf, Log, TEXT("BRSURF preload: %d assets, %.1f ms"), N, (FPlatformTime::Seconds() - T0) * 1000.0);
}

struct FAutoPreload
{
	FAutoPreload()
	{
		FWorldDelegates::OnPostWorldInitialization.AddLambda([](UWorld* W, const UWorld::InitializationValues)
		{
			if (W && W->IsGameWorld())
			{
				Preload();
			}
		});
	}
};
FAutoPreload GAutoPreload;

void EnsureWorld(UWorld* W)
{
	if (GS.World.Get() != W)
	{
		GS.Marks.Reset();
		GS.Surfs.Reset();
		GS.World = W;
		GS.Stats = BRDamageSurface::FStats();
	}
	if (!GS.Ticker.IsValid())
	{
		GS.Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&LodTick), 0.0f);
	}
}

// ─── geometry helpers ───────────────────────────────────────────────────────────────────────────────────────────────
FVector AnyPerp(const FVector& N)
{
	const FVector A = FMath::Abs(N.Z) < 0.9 ? FVector::UpVector : FVector::ForwardVector;
	return FVector::CrossProduct(N, A).GetSafeNormal();
}

/** Local-space bounds of what was hit (static mesh asset bounds, dynamic mesh bounds) + the transform they live in. */
bool LocalBounds(UPrimitiveComponent* C, const FVector& NearWorld, FBox& OutBox, FTransform& OutXf)
{
	if (!C)
	{
		return false;
	}
	OutXf = C->GetComponentTransform();
	if (UDynamicMeshComponent* D = Cast<UDynamicMeshComponent>(C))
	{
		static TMap<FObjectKey, FBox> Cached;   // the long axis of a member does not change with damage
		if (const FBox* Cb = Cached.Find(FObjectKey(C)))
		{
			OutBox = *Cb;
			return OutBox.IsValid != 0;
		}
		if (Cached.Num() > 4096)
		{
			Cached.Reset();
		}
		if (const FDynamicMesh3* M = D->GetMesh())
		{
			const FAxisAlignedBox3d B = M->GetBounds();
			Cached.Add(FObjectKey(C), B.Volume() > 0.0 ? FBox(FVector(B.Min), FVector(B.Max)) : FBox(ForceInit));
			if (B.Volume() <= 0.0)
			{
				return false;
			}
			OutBox = FBox(FVector(B.Min), FVector(B.Max));
			return true;
		}
		return false;
	}
	if (UStaticMeshComponent* S = Cast<UStaticMeshComponent>(C))
	{
		if (!S->GetStaticMesh())
		{
			return false;
		}
		OutBox = S->GetStaticMesh()->GetBoundingBox();
		if (UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(S))
		{
			const TArray<int32> Near = I->GetInstancesOverlappingSphere(NearWorld, 5.0f, true);
			if (Near.Num() == 0 || !I->GetInstanceTransform(Near[0], OutXf, true))
			{
				return false;
			}
		}
		return true;
	}
	return false;
}

/** Long axis of the struck member, in world space, projected into the plane of N (wood grain); zero if unknown. */
FVector GrainAxis(UPrimitiveComponent* C, const FVector& P, const FVector& N)
{
	FBox B;
	FTransform Xf;
	if (!LocalBounds(C, P, B, Xf))
	{
		return FVector::ZeroVector;
	}
	const FVector E = B.GetExtent() * Xf.GetScale3D().GetAbs();
	FVector Best = FVector::ZeroVector;
	double BestE = -1.0;
	for (int32 A = 0; A < 3; ++A)
	{
		const FVector Ax = Xf.GetRotation().RotateVector(A == 0 ? FVector::XAxisVector : (A == 1 ? FVector::YAxisVector : FVector::ZAxisVector));
		const FVector Pr = Ax - N * FVector::DotProduct(Ax, N);
		if (Pr.SizeSquared() < 0.25)
		{
			continue;   // this axis points (mostly) along the normal: not the grain on this face
		}
		if (E[A] > BestE)
		{
			BestE = E[A];
			Best = Pr.GetSafeNormal();
		}
	}
	return Best;
}

/** Local grain axis of a component (longest local bounds axis), for the interior material. */
FVector LocalLongAxis(UPrimitiveComponent* C)
{
	FBox B;
	FTransform Xf;
	if (!C || !LocalBounds(C, C->GetComponentLocation(), B, Xf))
	{
		return FVector::UpVector;
	}
	const FVector E = B.GetExtent() * Xf.GetScale3D().GetAbs();
	return E.X >= E.Y && E.X >= E.Z ? FVector::XAxisVector : (E.Y >= E.Z ? FVector::YAxisVector : FVector::ZAxisVector);
}

// ─── marks ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void SetLayerParams(UMaterialInstanceDynamic* Mid, const FChain& C, const FString& Set, int32 Variant, float PomDepth, const FVector& HitN);

UDecalComponent* SpawnDecal(UWorld* W, UMaterialInterface* M, UPrimitiveComponent* Surface, const FVector& P, const FRotator& Rot, float SizeCm, float DepthCm,
                            int32 Sort, const FLinearColor* DecalColor = nullptr)
{
	if (!M)
	{
		return nullptr;
	}
	const FVector Ext(FMath::Max(DepthCm, 0.3f), SizeCm * 0.5f, SizeCm * 0.5f);
	UDecalComponent* D = nullptr;
	if (GNum(TEXT("perf.legacy"), 0.0) <= 0.0 && Surface && Surface->GetOwner() && Surface->IsRegistered())
	{
		// every property before the one registration (SetSortOrder / SetFadeScreenSize / SetDecalMaterial after it each
		// re-create the decal's render state)
		D = NewObject<UDecalComponent>(Surface->GetOwner(), NAME_None, RF_Transient);
		D->SetDecalMaterial(M);
		D->DecalSize = Ext;
		D->SortOrder = Sort;
		D->FadeScreenSize = static_cast<float>(GNum(TEXT("budget.fadeScreenSize"), 0.0006));
		if (DecalColor)
		{
			D->DecalColor = *DecalColor;
		}
		D->SetUsingAbsoluteScale(true);
		D->SetupAttachment(Surface);
		const FTransform Pw = Surface->GetComponentTransform();
		D->SetRelativeLocationAndRotation(Pw.InverseTransformPosition(P), (Pw.GetRotation().Inverse() * Rot.Quaternion()).Rotator());
		D->RegisterComponent();
		return D;
	}
	if (Surface && Surface->GetOwner() && Surface->IsRegistered())
	{
		D = UGameplayStatics::SpawnDecalAttached(M, Ext, Surface, NAME_None, P, Rot, EAttachLocation::KeepWorldPosition, 0.0f);
		if (D)
		{
			// a non-uniformly scaled parent (scaled basic shapes) must not shear the projection box
			D->SetAbsolute(false, false, true);
			D->SetWorldScale3D(FVector::OneVector);
			D->SetWorldLocationAndRotation(P, Rot);
		}
	}
	else
	{
		D = UGameplayStatics::SpawnDecalAtLocation(W, M, Ext, P, Rot, 0.0f);
	}
	if (!D)
	{
		return nullptr;
	}
	D->SetSortOrder(Sort);
	D->SetFadeScreenSize(static_cast<float>(GNum(TEXT("budget.fadeScreenSize"), 0.0006)));
	if (DecalColor)
	{
		D->SetDecalColor(*DecalColor);
	}
	return D;
}

/** Shared mark MID per (material, set, converted-or-not, relief): every per-decal value is in the decal's DecalColor. */
UMaterialInstanceDynamic* SharedMarkMid(UMaterialInterface* Base, const FBRMaterialDef& Mat, const FChain& C, const FString& Set, float PomDepth, bool bRelief,
                                        float Size, float Rs)
{
	static TMap<FString, TWeakObjectPtr<UMaterialInstanceDynamic>> Cache;
	static int32 Ver = -1;
	if (Ver != GCfg.Version)
	{
		Cache.Reset();
		Ver = GCfg.Version;
	}
	const FString Key = FString::Printf(TEXT("%s|%s|%s|%.4f|%d|%.3f"), *Mat.Id.ToString(), *Set, *Base->GetName(), PomDepth, bRelief ? 1 : 0, bRelief ? Size / Rs : 0.0f);
	if (TWeakObjectPtr<UMaterialInstanceDynamic>* W = Cache.Find(Key))
	{
		if (W->IsValid())
		{
			return W->Get();
		}
	}
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, GetTransientPackage());
	SetLayerParams(Mid, C, Set, 0, PomDepth, FVector::UpVector);
	if (bRelief)
	{
		Mid->SetScalarParameterValue(TEXT("ReliefK"), C.Num(TEXT("reliefStrength"), 1.0));
		Mid->SetScalarParameterValue(TEXT("ReliefScale"), Size / Rs);
	}
	Keep().Objs.Add(Mid);
	Cache.Add(Key, Mid);
	return Mid;
}

FLinearColor MarkColor(const FVector& N, int32 Variant, int32 PomSteps)
{
	return FLinearColor(N.X, N.Y, N.Z, static_cast<float>(Variant + 4 * FMath::Max(0, PomSteps)));
}

void SetLayerParams(UMaterialInstanceDynamic* Mid, const FChain& C, const FString& Set, int32 Variant, float PomDepth, const FVector& HitN)
{
	Mid->SetTextureParameterValue(TEXT("TexL"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRS_%s_L"), *Set)));
	Mid->SetTextureParameterValue(TEXT("TexH"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRS_%s_H"), *Set)));
	Mid->SetTextureParameterValue(TEXT("TexN"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRS_%s_N"), *Set)));
	Mid->SetScalarParameterValue(TEXT("Variant"), static_cast<float>(Variant));
	Mid->SetScalarParameterValue(TEXT("PomDepth"), PomDepth);
	Mid->SetScalarParameterValue(TEXT("PomSteps"), 0.0f);
	Mid->SetVectorParameterValue(TEXT("HitN"), FLinearColor(HitN.X, HitN.Y, HitN.Z, 0.0f));
	Mid->SetVectorParameterValue(TEXT("InnerColor"), C.Col(TEXT("inner"), FLinearColor(0.3f, 0.3f, 0.3f)));
	Mid->SetVectorParameterValue(TEXT("MidColor"), C.Col(TEXT("mid"), FLinearColor(0.5f, 0.5f, 0.48f)));
	Mid->SetVectorParameterValue(TEXT("CoreColor"), C.Col(TEXT("core"), FLinearColor(0.02f, 0.02f, 0.02f)));
	Mid->SetScalarParameterValue(TEXT("InnerRough"), C.Num(TEXT("innerRough"), 0.9));
	Mid->SetScalarParameterValue(TEXT("MidRough"), C.Num(TEXT("midRough"), 0.95));
	Mid->SetScalarParameterValue(TEXT("CoreRough"), C.Num(TEXT("coreRough"), 0.7));
	Mid->SetScalarParameterValue(TEXT("InnerMetal"), C.Num(TEXT("innerMetal"), 0.0));
	Mid->SetScalarParameterValue(TEXT("MidMetal"), C.Num(TEXT("midMetal"), 0.0));
	Mid->SetScalarParameterValue(TEXT("CoreMetal"), C.Num(TEXT("coreMetal"), 0.0));
	Mid->SetScalarParameterValue(TEXT("MidOnInner"), C.Num(TEXT("midOnInner"), 0.5));
	Mid->SetScalarParameterValue(TEXT("DetailK"), C.Num(TEXT("detailK"), 1.0));
	Mid->SetScalarParameterValue(TEXT("AOK"), C.Num(TEXT("aoK"), 1.0));
	Mid->SetScalarParameterValue(TEXT("RoughDetail"), C.Num(TEXT("roughDetail"), 0.4));
	Mid->SetScalarParameterValue(TEXT("CoreAlpha"), C.Num(TEXT("coreAlpha"), 1.0));
	Mid->SetScalarParameterValue(TEXT("MidAlpha"), C.Num(TEXT("midAlpha"), 1.0));
	Mid->SetScalarParameterValue(TEXT("Opacity"), C.Num(TEXT("opacity"), 1.0));
	Mid->SetScalarParameterValue(TEXT("NormalK"), C.Num(TEXT("normalK"), 1.0));
	Mid->SetScalarParameterValue(TEXT("FadeDot"), C.Num(TEXT("fadeDot"), 0.2));
}

void DestroyMark(FMark& M)
{
	if (UDecalComponent* D = M.Decal.Get())
	{
		D->DestroyComponent();
	}
	if (UDecalComponent* D = M.Relief.Get())
	{
		D->DestroyComponent();
	}
	if (UStaticMeshComponent* Q = M.Quad.Get())
	{
		Q->DestroyComponent();
	}
	M = FMark();
}

void EnforceBudget(UPrimitiveComponent* Surface)
{
	const int32 MaxMarks = FMath::Max(8, static_cast<int32>(GNum(TEXT("budget.maxMarks"), 320)));
	const int32 MaxPer = FMath::Max(4, static_cast<int32>(GNum(TEXT("budget.maxPerSurface"), 48)));
	int32 OnSurface = 0;
	for (const FMark& M : GS.Marks)
	{
		OnSurface += (Surface && M.Surface.Get() == Surface) ? 1 : 0;
	}
	for (int32 I = 0; I < GS.Marks.Num() && OnSurface > MaxPer; ++I)
	{
		if (GS.Marks[I].Surface.Get() == Surface)
		{
			DestroyMark(GS.Marks[I]);
			GS.Marks.RemoveAt(I--);
			--OnSurface;
		}
	}
	while (GS.Marks.Num() > MaxMarks)
	{
		DestroyMark(GS.Marks[0]);
		GS.Marks.RemoveAt(0);
	}
}

// ─── damage memory / wraps ──────────────────────────────────────────────────────────────────────────────────────────
bool IsMine(const UMaterialInterface* M)
{
	const UMaterial* B = M ? M->GetMaterial_Concurrent() : nullptr;
	return B && B->GetPathName().StartsWith(GDir);
}

/** Wrap master for an original material (surface.json halo.wraps: base material path -> wrap master path). */
UMaterialInterface* WrapFor(UMaterialInterface* Orig, bool bMasked)
{
	if (!Orig)
	{
		return nullptr;
	}
	const UMaterial* Base = Orig->GetMaterial();
	if (!Base)
	{
		return nullptr;
	}
	if (Orig->GetBlendMode() != BLEND_Opaque && Orig->GetBlendMode() != BLEND_Masked)
	{
		return nullptr;   // translucent glass etc.
	}
	const TSharedPtr<FJsonObject> W = BRData::Obj(Cfg(), TEXT("halo.wraps"));
	if (!W.IsValid())
	{
		return nullptr;
	}
	FString BasePath = Base->GetPathName();
	int32 Dot;
	if (BasePath.FindChar(TEXT('.'), Dot))
	{
		BasePath.LeftInline(Dot);
	}
	FString Target;
	if (!W->TryGetStringField(BasePath, Target))
	{
		return nullptr;
	}
	if (Orig->IsTwoSided())
	{
		return nullptr;   // the wrap masters are one-sided
	}
	const bool bM = bMasked || Orig->GetBlendMode() == BLEND_Masked;
	FString Switches;
	if (W->TryGetStringField(TEXT("_switches_") + Target, Switches))
	{
		// masters with static switches (glTF): a MID cannot set them -> the build made one MIC per switch combination
		// (<prefix><bits>, bits in the listed order); unknown combination = no wrap (marks only)
#if WITH_EDITORONLY_DATA
		TArray<FString> Names;
		Switches.ParseIntoArray(Names, TEXT(","));
		FString Bits;
		for (const FString& Nm : Names)
		{
			bool bV = false;
			FGuid G;
			Orig->GetStaticSwitchParameterValue(FHashedMaterialParameterInfo(FName(*Nm)), bV, G);
			Bits += bV ? TEXT("1") : TEXT("0");
		}
		FString Prefix;
		W->TryGetStringField(bM ? TEXT("_mic_masked_") + Target : TEXT("_mic_") + Target, Prefix);
		return Prefix.IsEmpty() ? nullptr : LoadCached<UMaterialInterface>(Prefix + Bits);
#else
		return nullptr;
#endif
	}
	return LoadCached<UMaterialInterface>(bM ? Target + TEXT("_Masked") : Target);
}

/** CORE (wave-3 F3: a .308 into a pink granite clutter rock left it pale white-grey): true when every texture the
 *  original material sets also exists on the wrap master -- otherwise the wrap would drop it (here BaseColorTex of the
 *  clutter MIs: flat BaseTint + normal / ARM detail = the pale rock) and the object must keep its own material. */
bool WrapKeepsTextures(UMaterialInterface* From, UMaterialInterface* Wrap)
{
	if (!From || !Wrap)
	{
		return false;
	}
	TArray<FMaterialParameterInfo> Want, Have;
	TArray<FGuid> Ids;
	From->GetAllTextureParameterInfo(Want, Ids);
	Wrap->GetAllTextureParameterInfo(Have, Ids);
	for (const FMaterialParameterInfo& I : Want)
	{
		UTexture* T = nullptr;
		if (From->GetTextureParameterValue(I, T) && T && !Have.ContainsByPredicate([&I](const FMaterialParameterInfo& H) { return H.Name == I.Name; }))
		{
			static TSet<FName> Logged;
			if (!Logged.Contains(I.Name))
			{
				Logged.Add(I.Name);
				UE_LOG(LogBRSurf, Log, TEXT("BRSURF no wrap for %s: wrap master %s has no texture parameter %s (object keeps its material, marks as decals)"),
				       *From->GetName(), *Wrap->GetName(), *I.Name.ToString());
			}
			return false;
		}
	}
	return true;
}

void CopyParams(UMaterialInterface* From, UMaterialInstanceDynamic* To)
{
	TArray<FMaterialParameterInfo> Infos;
	TArray<FGuid> Ids;
	From->GetAllScalarParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& I : Infos)
	{
		float V;
		if (From->GetScalarParameterValue(I, V))
		{
			To->SetScalarParameterValueByInfo(I, V);
		}
	}
	From->GetAllVectorParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& I : Infos)
	{
		FLinearColor V;
		if (From->GetVectorParameterValue(I, V))
		{
			To->SetVectorParameterValueByInfo(I, V);
		}
	}
	From->GetAllTextureParameterInfo(Infos, Ids);
	for (const FMaterialParameterInfo& I : Infos)
	{
		UTexture* V = nullptr;
		if (From->GetTextureParameterValue(I, V) && V)
		{
			To->SetTextureParameterValueByInfo(I, V);
		}
	}
}

void SetHaloLook(UMaterialInstanceDynamic* Mid, const FBRMaterialDef& Mat)
{
	const FChain C = Chain(TEXT("halo"), Mat);
	Mid->SetVectorParameterValue(TEXT("BRS_L1Color"), C.Col(TEXT("l1"), Mat.InteriorColor));
	Mid->SetVectorParameterValue(TEXT("BRS_L2Color"), C.Col(TEXT("l2"), Mat.InteriorColor * 1.4f));
	Mid->SetVectorParameterValue(TEXT("BRS_L3Color"), C.Col(TEXT("l3"), FLinearColor(0.5f, 0.5f, 0.48f)));
	Mid->SetScalarParameterValue(TEXT("BRS_L1Rough"), C.Num(TEXT("l1Rough"), 0.85));
	Mid->SetScalarParameterValue(TEXT("BRS_L1Metal"), C.Num(TEXT("l1Metal"), 0.0));
	Mid->SetScalarParameterValue(TEXT("BRS_L2Rough"), C.Num(TEXT("l2Rough"), 0.9));
	Mid->SetScalarParameterValue(TEXT("BRS_L2Metal"), C.Num(TEXT("l2Metal"), 0.0));
	Mid->SetScalarParameterValue(TEXT("BRS_L3K"), C.Num(TEXT("l3K"), 0.35));
	const FVector B = C.Vec(TEXT("bands"), FVector(1.35, 1.8, 3.0));
	Mid->SetVectorParameterValue(TEXT("BRS_Bands"), FLinearColor(B.X, B.Y, B.Z, C.Num(TEXT("noise"), 0.35)));
	Mid->SetScalarParameterValue(TEXT("BRS_Edge"), C.Num(TEXT("edge"), 0.6));
	Mid->SetScalarParameterValue(TEXT("BRS_NoiseScale"), C.Num(TEXT("noiseScale"), 0.35));
	Mid->SetScalarParameterValue(TEXT("BRS_PlaneBand"), C.Num(TEXT("cutBandCm"), 2.5));
}

void PushHits(FSurf& S)
{
	UPrimitiveComponent* C = S.Comp.Get();
	const uint32 Dirty = GNum(TEXT("perf.legacy"), 0.0) > 0.0 ? GDirtyAll : S.Dirty;
	if (!C || Dirty == 0)
	{
		return;
	}
	static FName HN[GMaxHits], PN[GMaxPlanes];
	if (HN[0].IsNone())
	{
		for (int32 I = 0; I < GMaxHits; ++I) HN[I] = FName(*FString::Printf(TEXT("BRS_H%d"), I));
		for (int32 I = 0; I < GMaxPlanes; ++I) PN[I] = FName(*FString::Printf(TEXT("BRS_P%d"), I));
	}
	for (const TWeakObjectPtr<UMaterialInstanceDynamic>& W : S.Wraps)
	{
		UMaterialInstanceDynamic* Mid = W.Get();
		if (!Mid)
		{
			continue;
		}
		for (int32 I = 0; I < GMaxHits; ++I)
		{
			if (!(Dirty & (1u << I)))
			{
				continue;
			}
			FLinearColor V(0, 0, 0, 0);
			if (S.Hits.IsValidIndex(I))
			{
				const FHit& H = S.Hits[I];
				// w > 0: damage radius; w < 0: uncut perforation (masked hole) of radius -w
				V = FLinearColor(H.Local.X, H.Local.Y, H.Local.Z, H.Kind == 2 && S.bMasked ? -H.R : H.R);
			}
			Mid->SetVectorParameterValue(HN[I], V);
		}
		for (int32 I = 0; I < GMaxPlanes; ++I)
		{
			if (!(Dirty & (1u << (16 + I))))
			{
				continue;
			}
			FLinearColor V(0, 0, 0, 0);
			if (S.Planes.IsValidIndex(I))
			{
				const FHit& H = S.Planes[I];
				V = FLinearColor(H.LocalN.X, H.LocalN.Y, H.LocalN.Z, FVector::DotProduct(H.LocalN, H.Local));
			}
			Mid->SetVectorParameterValue(PN[I], V);
		}
		if (Dirty & (1u << 31))
		{
			// the shader loops over the used slot range (empty slots have radius 0 and are skipped)
			Mid->SetScalarParameterValue(TEXT("BRS_NumHits"), static_cast<float>(S.Hits.Num()));
			Mid->SetScalarParameterValue(TEXT("BRS_NumPlanes"), static_cast<float>(FMath::Min(S.Planes.Num(), GMaxPlanes)));
		}
	}
	S.Dirty = 0;
}

void RestoreSlots(FSurf& S)
{
	UMeshComponent* Mc = Cast<UMeshComponent>(S.Comp.Get());
	if (Mc)
	{
		for (const TPair<int32, TWeakObjectPtr<UMaterialInterface>>& O : S.Orig)
		{
			if (O.Value.IsValid())
			{
				Mc->SetMaterial(O.Key, O.Value.Get());
			}
		}
	}
	S.Orig.Reset();
	S.Wraps.Reset();
	S.bWrapped = false;
	S.bMasked = false;
}

UMaterialInterface* MakeInteriorMid(const FBRMaterialDef& Mat, UObject* Outer, UPrimitiveComponent* GrainFrom);

/** Thin panels (thicknessCm <= halo.maskedMaxThicknessCm, or halo.masked) use the masked wrap from the start. */
bool WantMasked(const FBRMaterialDef& Mat)
{
	const FChain Hc = Chain(TEXT("halo"), Mat);
	const float MaxT = Hc.Num(TEXT("maskedMaxThicknessCm"), 3.0);
	return Hc.Bool(TEXT("masked"), Mat.ThicknessCm > 0.0f && Mat.ThicknessCm <= MaxT);
}

/** Swap the component's slots to per-component MIDs of the wrap masters (+ a per-component interior MID). */
void EnsureWrap(FSurf& S, const FBRMaterialDef& Mat, bool bMasked)
{
	UMeshComponent* Mc = Cast<UMeshComponent>(S.Comp.Get());
	const bool bLegacy = GNum(TEXT("perf.legacy"), 0.0) > 0.0;
	if (!Mc || (S.bWrapped && (S.bMasked || !bMasked || !bLegacy)))
	{
		return;   // wrapped once: never swap again (a swap rebuilds the dynamic mesh's render proxy)
	}
	if (S.bWrapped)
	{
		RestoreSlots(S);   // legacy: re-wrap with the masked masters
	}
	if (!bLegacy && !bMasked)
	{
		bMasked = WantMasked(Mat);   // thin panels: masked up front (see-through holes later without another swap)
	}
	S.bWrapped = true;
	S.bMasked = bMasked;
	S.Dirty = GDirtyAll;
	const bool bStatic = !Mc->IsA<UDynamicMeshComponent>();
	for (int32 I = 0; I < Mc->GetNumMaterials(); ++I)
	{
		UMaterialInterface* M = Mc->GetMaterial(I);
		if (!M)
		{
			continue;
		}
		UMaterialInstanceDynamic* W = nullptr;
		if (IsMine(M))
		{
			// our interior (shared per material): give this component its own (grain axis + bands)
			if (M->GetMaterial()->GetPathName().Contains(TEXT("M_BRS_Interior")) && !(Cast<UMaterialInstanceDynamic>(M) && M->GetOuter() == Mc))
			{
				W = Cast<UMaterialInstanceDynamic>(MakeInteriorMid(Mat, Mc, Mc));
				if (W)
				{
					Mc->SetMaterial(I, W);
					++FSurfTime::Swaps();
					S.Orig.Add(TPair<int32, TWeakObjectPtr<UMaterialInterface>>(I, M));
				}
			}
			else if (UMaterialInstanceDynamic* Already = Cast<UMaterialInstanceDynamic>(M))
			{
				W = Already;
			}
		}
		else if (UMaterialInterface* Wm = WrapFor(M, bMasked))
		{
			if (bStatic && !GNum(TEXT("halo.onStatic"), 1.0) && !(bMasked && GNum(TEXT("halo.perforateStatic"), 1.0) > 0.0))
			{
				continue;   // unconverted static mesh: only for see-through holes (perforateStatic)
			}
			if (!WrapKeepsTextures(M, Wm))
			{
				continue;
			}
			W = UMaterialInstanceDynamic::Create(Wm, Mc);
			CopyParams(M, W);
			SetHaloLook(W, Mat);
			Mc->SetMaterial(I, W);
			++FSurfTime::Swaps();
			S.Orig.Add(TPair<int32, TWeakObjectPtr<UMaterialInterface>>(I, M));
		}
		if (W)
		{
			S.Wraps.Add(W);
		}
	}
	GS.Stats.WrappedSlots += S.Wraps.Num();
}

FSurf* SurfOf(UPrimitiveComponent* C, const FBRMaterialDef* Mat, bool bCreate)
{
	if (!C)
	{
		return nullptr;
	}
	if (FSurf* S = GS.Surfs.Find(FObjectKey(C)))
	{
		if (S->Comp.Get() == C)
		{
			return S;
		}
		GS.Surfs.Remove(FObjectKey(C));
	}
	if (!bCreate)
	{
		return nullptr;
	}
	FSurf S;
	S.Comp = C;
	if (Mat)
	{
		S.MatId = Mat->Id;
		S.Arch = Mat->Archetype;
	}
	return &GS.Surfs.Add(FObjectKey(C), MoveTemp(S));
}

void AddHit(FSurf& S, FHit H, bool bPlane)
{
	if (bPlane)
	{
		int32 Slot = S.Planes.Num();
		if (Slot >= GMaxPlanes)
		{
			Slot = static_cast<int32>(S.Serial % GMaxPlanes);
			S.Planes[Slot] = H;
		}
		else
		{
			S.Planes.Add(H);
		}
		++S.Serial;
		S.Dirty |= (1u << (16 + Slot)) | (1u << 31);
		return;
	}
	// merge with an overlapping older hit (sustained fire on one spot grows one damage zone, keeps slots free)
	for (int32 I = 0; I < S.Hits.Num(); ++I)
	{
		FHit& O = S.Hits[I];
		if (O.R > 0.0f && O.Kind == H.Kind && FVector::Dist(O.Local, H.Local) < 0.5f * (O.R + H.R))
		{
			const float Rn = FMath::Max(O.R, H.R) + 0.25f * FMath::Min(O.R, H.R);
			O.Local = (O.Local * O.R + H.Local * H.R) / (O.R + H.R);
			O.R = Rn;
			S.Dirty |= 1u << I;
			return;
		}
	}
	int32 Slot = S.Hits.Num();
	if (Slot >= GMaxHits)
	{
		// replace the oldest plain hit (uncut perforations are see-through holes: kept longest)
		Slot = 0;
		uint32 Best = MAX_uint32;
		for (int32 Pass = 0; Pass < 2 && Best == MAX_uint32; ++Pass)
		{
			for (int32 I = 0; I < S.Hits.Num(); ++I)
			{
				if ((Pass == 1 || S.Hits[I].Kind != 2) && S.HitAge[I] < Best)
				{
					Best = S.HitAge[I];
					Slot = I;
				}
			}
		}
		S.Hits[Slot] = H;
		S.HitAge[Slot] = S.Serial++;
	}
	else
	{
		S.Hits.Add(H);
		S.HitAge.Add(S.Serial++);
		S.Dirty |= 1u << 31;
	}
	S.Dirty |= 1u << Slot;
}

bool HaloEnabled(const FBRMaterialDef& Mat, UPrimitiveComponent* C)
{
	if (!C || C->IsA<UInstancedStaticMeshComponent>())
	{
		return false;   // one instance of many: marks only until it is converted
	}
	const FChain Ch = Chain(TEXT("halo"), Mat);
	if (!Ch.Bool(TEXT("enabled"), true))
	{
		return false;
	}
	return C->IsA<UDynamicMeshComponent>() || GNum(TEXT("halo.onStatic"), 1.0) > 0.0;
}

void RecordHit(UPrimitiveComponent* C, const FBRMaterialDef& Mat, const FVector& P, const FVector& N, float RCm, uint8 Kind)
{
	if (!C || !Chain(TEXT("halo"), Mat).Bool(TEXT("enabled"), true))
	{
		return;
	}
	// always remembered (an unconverted static / instanced mesh hands its hits to the converted copy in
	// OnComponentReplaced); drawn only where the component can carry the bands
	FSurf* S = SurfOf(C, &Mat, true);
	const FTransform Xf = C->GetComponentTransform();
	const float Sc = FMath::Max(1e-3f, static_cast<float>(Xf.GetScale3D().GetAbsMax()));
	FHit H;
	H.Local = Xf.InverseTransformPosition(P);
	H.LocalN = Xf.InverseTransformVectorNoScale(N).GetSafeNormal();
	// CORE (wave-3 F3: a .308 into a 20 cm clutter rock turned the whole rock pale grey): the bands reach bands.z (2.6 for
	// stone) x this radius, i.e. ~15-20 cm around a rifle crater -- on a small object that is the whole visible face.
	// The halo radius is capped to halo.maxObjectFrac (default 0.10: the outer band then reaches ~0.26 of the bounding radius;
	// 0.15 still left a 10 cm pale ring on the 20 cm rock, C8_rock) of the object's bounding radius.
	const float ObjR = static_cast<float>(C->Bounds.SphereRadius);
	// (see-through perforation masks, Kind 2, keep the real hole size)
	const float MaxR = ObjR > 1.f && Kind != 2 ? ObjR * static_cast<float>(GNum(TEXT("halo.maxObjectFrac"), 0.10)) : RCm;
	H.R = FMath::Min(RCm, FMath::Max(0.5f, MaxR)) / Sc;
	H.Kind = Kind;
	AddHit(*S, H, Kind == 3);
	const bool bStaticHole = Kind == 2 && C->IsA<UStaticMeshComponent>() && !C->IsA<UInstancedStaticMeshComponent>() &&
	                         GNum(TEXT("halo.perforateStatic"), 1.0) > 0.0;
	if (HaloEnabled(Mat, C) || bStaticHole)
	{
		EnsureWrap(*S, Mat, S->bMasked || Kind == 2);
		PushHits(*S);
	}
}

// ─── interior ───────────────────────────────────────────────────────────────────────────────────────────────────────
UMaterialInterface* MakeInteriorMid(const FBRMaterialDef& Mat, UObject* Outer, UPrimitiveComponent* GrainFrom)
{
	const FChain C = Chain(TEXT("interior"), Mat);
	UMaterialInterface* Base = LoadCached<UMaterialInterface>(C.Str(TEXT("material"), TEXT("M_BRS_Interior")));
	if (!Base)
	{
		return nullptr;
	}
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Base, Outer ? Outer : GetTransientPackage());
	const FString Tex = C.Str(TEXT("tex"), TEXT("Concrete"));
	Mid->SetTextureParameterValue(TEXT("TexD"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRSI_%s_D"), *Tex)));
	Mid->SetTextureParameterValue(TEXT("TexN"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRSI_%s_N"), *Tex)));
	Mid->SetTextureParameterValue(TEXT("TexR"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRSI_%s_R"), *Tex)));
	Mid->SetVectorParameterValue(TEXT("Tint"), C.Col(TEXT("tint"), Mat.InteriorColor));
	Mid->SetScalarParameterValue(TEXT("Rough"), C.Num(TEXT("rough"), 0.85));
	Mid->SetScalarParameterValue(TEXT("Metal"), C.Num(TEXT("metal"), 0.0));
	Mid->SetScalarParameterValue(TEXT("TileCm"), C.Num(TEXT("tileCm"), 40.0));
	Mid->SetScalarParameterValue(TEXT("NormalK"), C.Num(TEXT("normalK"), 1.0));
	Mid->SetScalarParameterValue(TEXT("DetailK"), C.Num(TEXT("detailK"), 1.0));
	Mid->SetScalarParameterValue(TEXT("RingsPerCm"), C.Num(TEXT("ringsPerCm"), 0.0));
	Mid->SetScalarParameterValue(TEXT("Specular"), C.Num(TEXT("specular"), 0.5));
	const FVector G = GrainFrom ? LocalLongAxis(GrainFrom) : FVector::UpVector;
	Mid->SetVectorParameterValue(TEXT("GrainAxis"), FLinearColor(G.X, G.Y, G.Z, C.Bool(TEXT("grain"), false) ? 1.0f : 0.0f));
	SetHaloLook(Mid, Mat);
	return Mid;
}

// ─── POM LOD ────────────────────────────────────────────────────────────────────────────────────────────────────────
bool LodTick(float)
{
	static double Last = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (Now - Last < GNum(TEXT("budget.lodInterval"), 0.2))
	{
		return true;
	}
	Last = Now;
	UWorld* W = GS.World.Get();
	if (!W || GS.Marks.Num() == 0)
	{
		return true;
	}
	if (CVarSurfDropOrphans.GetValueOnGameThread() != 0)
	{
		// W11 FLOAT: orphaned marks (surface hidden / gone, or the instance it was on shrunk away) -- never world-space marks
		int32 Dropped = 0;
		for (int32 I = GS.Marks.Num() - 1; I >= 0; --I)
		{
			FMark& M = GS.Marks[I];
			if (M.Surface.IsExplicitlyNull())
			{
				continue;
			}
			UPrimitiveComponent* S = M.Surface.Get();
			bool bOrphan = !S || !S->IsRegistered() || S->IsBeingDestroyed() || !S->IsVisible() || S->bHiddenInGame;
			if (!bOrphan && M.Quad.IsValid() && S->IsA<UInstancedStaticMeshComponent>())
			{
				// a crack quad on an instanced pane: the pane instance must still be there (a removed one is shrunk to 1e-3)
				bOrphan = !S->OverlapComponent(M.Quad->GetComponentLocation(), FQuat::Identity, FCollisionShape::MakeSphere(3.f));
			}
			if (bOrphan)
			{
				DestroyMark(M);
				GS.Marks.RemoveAt(I);
				++Dropped;
			}
		}
		if (Dropped > 0)
		{
			UE_LOG(LogBRSurf, Log, TEXT("BRSURF %d marks dropped: their surface was hidden / destroyed (W11 FLOAT)"), Dropped);
		}
	}
	FVector Cam = FVector::ZeroVector;
	bool bCam = false;
	if (APlayerController* Pc = W->GetFirstPlayerController())
	{
		if (Pc->PlayerCameraManager)
		{
			Cam = Pc->PlayerCameraManager->GetCameraLocation();
			bCam = true;
		}
	}
	static FVector LastCam = FVector(1e30);
	static int32 LastNum = -1;
	static uint32 LastSerial = 0;
	if (GNum(TEXT("perf.legacy"), 0.0) <= 0.0 && bCam && GS.Marks.Num() == LastNum && GS.Serial == LastSerial && FVector::DistSquared(Cam, LastCam) < 25.0 * 25.0)
	{
		return true;   // idle: nothing to re-rank
	}
	BRSURF_TIME(LodTick, nullptr);
	LastCam = Cam;
	LastSerial = GS.Serial;
	GS.Marks.RemoveAll([](const FMark& M) { return !M.Decal.IsValid() && !M.Quad.IsValid(); });
	LastNum = GS.Marks.Num();
	if (!bCam)
	{
		return true;
	}
	const int32 Nearest = static_cast<int32>(GNum(TEXT("budget.pomNearest"), 32));
	const float MaxD = static_cast<float>(GNum(TEXT("budget.pomMaxDistCm"), 2500.0));
	const float Steps = static_cast<float>(GNum(TEXT("budget.pomSteps"), 20.0));
	TArray<TPair<float, int32>> Order;
	for (int32 I = 0; I < GS.Marks.Num(); ++I)
	{
		FMark& M = GS.Marks[I];
		if (!M.bPomCapable || !M.Decal.IsValid())
		{
			continue;
		}
		M.Pos = M.Decal->GetComponentLocation();
		// screen-size priority: a big crater at 20 m before a pin hole at 5 m
		const float D = FVector::Dist(Cam, M.Pos);
		Order.Add(TPair<float, int32>(D / FMath::Max(1.0f, M.SizeCm), I));
	}
	Order.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key < B.Key; });
	int32 Pom = 0;
	for (int32 K = 0; K < Order.Num(); ++K)
	{
		FMark& M = GS.Marks[Order[K].Value];
		const float D = FVector::Dist(Cam, M.Pos);
		int32 S = 0;
		if (K < Nearest && D < MaxD)
		{
			// fewer steps further away (the crater is a few pixels)
			S = FMath::Clamp(FMath::RoundToInt(Steps * FMath::Clamp(1.4f - D / MaxD, 0.35f, 1.0f)), 4, 64);
			++Pom;
		}
		if (S != M.PomSteps)
		{
			if (M.bShared)
			{
				if (UDecalComponent* Dd = M.Decal.Get())
				{
					Dd->SetDecalColor(MarkColor(M.HitN, M.Variant, S));
				}
			}
			else if (UMaterialInstanceDynamic* Mid = M.Mid.Get())
			{
				Mid->SetScalarParameterValue(TEXT("PomSteps"), static_cast<float>(S));
			}
			M.PomSteps = S;
		}
	}
	GS.Stats.PomMarks = Pom;
	return true;
}
} // namespace BRSurfImpl

// ═══ public API ═════════════════════════════════════════════════════════════════════════════════════════════════════
namespace BRDamageSurface
{
using namespace BRSurfImpl;

bool HandlesImpactMarks(const FBRMaterialDef& Mat)
{
	if (CVarSurfEnable.GetValueOnGameThread() == 0)
	{
		return false;
	}
	const FChain C = Chain(TEXT("marks"), Mat);
	return C.Bool(TEXT("enabled"), true) && LoadCached<UMaterialInterface>(GStr(TEXT("decal.material"), TEXT("M_BRS_ImpactDecal"))) != nullptr;
}

void AddImpactMark(UWorld* World, const FBRMaterialDef& Mat, const FBRDestHit& Hit, const FBRPenetration& Pen, bool bExit, float DistM, UPrimitiveComponent* Surface)
{
	BRSURF_TIME(AddImpactMark, Surface);
	if (!World || !World->IsGameWorld() || !HandlesImpactMarks(Mat))
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	EnsureWorld(World);
	const FChain C = Chain(TEXT("marks"), Mat);
	FVector Dir = Hit.Dir.GetSafeNormal();
	if (Dir.IsNearlyZero())
	{
		Dir = FVector::ForwardVector;
	}
	FVector N = Hit.Normal.GetSafeNormal();
	if (N.IsNearlyZero())
	{
		N = -Dir;
	}
	const float Dn = FVector::DotProduct(N, Dir);
	if ((!bExit && Dn > 0.0f) || (bExit && Dn < 0.0f))
	{
		N = -N;   // out of the struck face: towards the shooter at the entry, along the flight at the exit
	}
	const bool bBlast = Hit.MassKg <= 0.0f && Hit.DiameterM <= 0.0f;
	if (bBlast && !C.Bool(TEXT("blastMarks"), false))
	{
		return;   // blast loading of a whole face: no bullet mark
	}
	float R = bExit ? Pen.ExitRadiusCm : Pen.EntryRadiusCm;
	if (R < 0.05f)
	{
		R = FMath::Max(Hit.DiameterM * 50.0f * 1.1f, 0.3f);
	}
	FString Set = C.Str(bExit ? TEXT("exitSet") : TEXT("set"), FString());
	if (Set.IsEmpty())
	{
		Set = C.Str(TEXT("set"), TEXT("Masonry"));
	}
	float Size = 2.0f * R * C.Num(bExit ? TEXT("exitSizeK") : TEXT("sizeK"), 3.0);
	if (const float Es = C.Num(TEXT("energySizeCm"), 0.0); Es > 0.0f)
	{
		Size = FMath::Max(Size, Es * FMath::Pow(FMath::Max(Hit.EnergyJ, 1.0f) / 1000.0f, 1.0f / 3.0f));
	}
	// readable through a scope far away (marks are tiny at 300 m): grow a little with distance
	Size *= 1.0f + C.Num(TEXT("farK"), 0.0) * FMath::Clamp((DistM - 50.0f) / 450.0f, 0.0f, 1.0f);
	Size = FMath::Clamp(Size, C.Num(TEXT("minCm"), 2.0), C.Num(TEXT("maxCm"), 60.0));
	const TArray<int32> Vars = C.Ints(bExit ? TEXT("exitVariants") : TEXT("variants"), C.Ints(TEXT("variants"), {0, 1, 2, 3}));
	const int32 Variant = Vars[FMath::RandRange(0, Vars.Num() - 1)];
	// orientation: decal X = projection (into the surface), decal Z = texture U (grain / long axis for wood)
	FVector U = FVector::ZeroVector;
	if (C.Bool(TEXT("grain"), false))
	{
		U = GrainAxis(Surface, Hit.PointCm, N);
		if (!U.IsNearlyZero() && FMath::RandBool())
		{
			U = -U;
		}
	}
	if (U.IsNearlyZero())
	{
		U = AnyPerp(N).RotateAngleAxis(FMath::FRandRange(0.0f, 360.0f), N);
	}
	const FRotator Rot = FRotationMatrix::MakeFromXZ(-N, U).Rotator();
	const bool bConverted = Surface && Surface->IsA<UDynamicMeshComponent>();
	float PomDepth = C.Num(TEXT("pomDepth"), 0.12) * (bConverted ? C.Num(TEXT("convertedPomK"), 0.5) : 1.0f);
	const float ProjCm = FMath::Clamp(Size * C.Num(TEXT("projK"), 0.3), C.Num(TEXT("projMinCm"), 1.0), C.Num(TEXT("projMaxCm"), 12.0));
	FMark Mk;
	Mk.Surface = Surface;
	Mk.Pos = Hit.PointCm;
	Mk.SizeCm = Size;
	if (C.Bool(TEXT("glass"), false))
	{
		// translucent surface: DBuffer decals do not apply -> a translucent crack quad just in front of the pane
		UMaterialInterface* Gm = LoadCached<UMaterialInterface>(GStr(TEXT("decal.glass"), TEXT("M_BRS_GlassMark")));
		UStaticMesh* Plane = LoadCached<UStaticMesh>(TEXT("/Engine/BasicShapes/Plane.Plane"));
		AActor* Owner = Surface ? Surface->GetOwner() : nullptr;
		if (Gm && Plane && Owner)
		{
			UStaticMeshComponent* Q = NewObject<UStaticMeshComponent>(Owner, NAME_None, RF_Transient);
			Q->SetStaticMesh(Plane);
			Q->SetMobility(EComponentMobility::Movable);
			Q->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Q->SetCastShadow(false);
			Q->bReceivesDecals = false;
			Q->TranslucencySortPriority = 1;   // the crack overlay sorts after the translucent pane it sits on
			Q->SetupAttachment(Surface);
			Q->SetAbsolute(false, false, true);
			Q->RegisterComponent();
			Q->SetWorldLocationAndRotation(Hit.PointCm + N * C.Num(TEXT("glassOffsetCm"), 0.05), FRotationMatrix::MakeFromZX(N, U).Rotator());
			Q->SetWorldScale3D(FVector(Size / 100.0f));
			UMaterialInstanceDynamic* Mid = Q->CreateDynamicMaterialInstance(0, Gm);
			if (Mid)
			{
				Mid->SetTextureParameterValue(TEXT("TexL"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRS_%s_L"), *Set)));
				Mid->SetTextureParameterValue(TEXT("TexN"), LoadCached<UTexture>(FString::Printf(TEXT("T_BRS_%s_N"), *Set)));
				Mid->SetScalarParameterValue(TEXT("Variant"), static_cast<float>(Variant));
				Mid->SetVectorParameterValue(TEXT("CrackColor"), C.Col(TEXT("inner"), FLinearColor(0.8f, 0.85f, 0.85f)));
				Mid->SetVectorParameterValue(TEXT("CrushColor"), C.Col(TEXT("mid"), FLinearColor(0.75f, 0.78f, 0.78f)));
				Mid->SetScalarParameterValue(TEXT("CrackAlpha"), C.Num(TEXT("crackAlpha"), 0.75));
				Mid->SetScalarParameterValue(TEXT("CrushAlpha"), C.Num(TEXT("crushAlpha"), 0.85));
				Mid->SetScalarParameterValue(TEXT("Rough"), C.Num(TEXT("innerRough"), 0.15));
			}
			Mk.Quad = Q;
			Mk.Mid = Mid;
			++GS.Stats.GlassQuads;
		}
	}
	else
	{
		bool bShared = GNum(TEXT("decal.shared"), 1.0) > 0.0 && GNum(TEXT("perf.legacy"), 0.0) <= 0.0;
		UMaterialInterface* Dm = bShared ? LoadCached<UMaterialInterface>(GStr(TEXT("decal.material2"), TEXT("M_BRS_ImpactDecal2"))) : nullptr;
		if (!Dm)
		{
			bShared = false;   // v2 (DecalColor) master missing: per-decal MIDs on the v1 master
			Dm = LoadCached<UMaterialInterface>(GStr(TEXT("decal.material"), TEXT("M_BRS_ImpactDecal")));
		}
#if WITH_EDITOR
		if (Dm && Dm->IsCompiling())
		{
			return;   // shaders still compiling: a fallback decal would flash a black box (no mark rather than a wrong one)
		}
#endif
		if (!Dm)
		{
			return;
		}
		UMaterialInstanceDynamic* Mid = nullptr;
		UDecalComponent* D = nullptr;
		const FLinearColor Dc = MarkColor(N, Variant, 0);
		if (bShared)
		{
			Mid = SharedMarkMid(Dm, Mat, C, Set, PomDepth, false, Size, Size);
			D = SpawnDecal(World, Mid, Surface, Hit.PointCm, Rot, Size, ProjCm, 3, &Dc);
		}
		else
		{
			D = SpawnDecal(World, Dm, Surface, Hit.PointCm, Rot, Size, ProjCm, 3);
			Mid = D ? D->CreateDynamicMaterialInstance() : nullptr;
			if (Mid)
			{
				SetLayerParams(Mid, C, Set, Variant, PomDepth, N);
			}
		}
		if (!D)
		{
			return;
		}
		Mk.Decal = D;
		Mk.Mid = Mid;
		Mk.bShared = bShared;
		Mk.HitN = N;
		Mk.Variant = Variant;
		Mk.PomSteps = 0;
		Mk.bPomCapable = PomDepth > 0.0f;
		if (C.Bool(TEXT("relief"), false))
		{
			// normal-only relief around the mark (dished sheet, crushed ring): wider than the coloured mark
			UMaterialInterface* Rm = LoadCached<UMaterialInterface>(bShared ? GStr(TEXT("decal.relief2"), TEXT("M_BRS_ImpactRelief2"))
			                                                                : GStr(TEXT("decal.relief"), TEXT("M_BRS_ImpactRelief")));
			if (bShared && !Rm)
			{
				Rm = nullptr;   // no v2 relief: skip the relief rather than mixing paths
			}
			const float Rs = Size * C.Num(TEXT("reliefK"), 1.6);
			if (bShared && Rm)
			{
				if (UDecalComponent* Rd = SpawnDecal(World, SharedMarkMid(Rm, Mat, C, Set, 0.0f, true, Size, Rs), Surface, Hit.PointCm, Rot, Rs, ProjCm, 2, &Dc))
				{
					Mk.Relief = Rd;
					++GS.Stats.Reliefs;
				}
			}
			else if (UDecalComponent* Rd = SpawnDecal(World, Rm, Surface, Hit.PointCm, Rot, Rs, ProjCm, 2))
			{
				if (UMaterialInstanceDynamic* Rmid = Rd->CreateDynamicMaterialInstance())
				{
					SetLayerParams(Rmid, C, Set, Variant, 0.0f, N);
					Rmid->SetScalarParameterValue(TEXT("ReliefK"), C.Num(TEXT("reliefStrength"), 1.0));
					Rmid->SetScalarParameterValue(TEXT("ReliefScale"), Size / Rs);   // the relief samples the same texel footprint
				}
				Mk.Relief = Rd;
				++GS.Stats.Reliefs;
			}
		}
	}
	GS.Marks.Add(Mk);
	++GS.Serial;
	EnforceBudget(Surface);
	// damage memory for the bands on the surface itself (converted dynamic meshes / static meshes)
	if (Surface)
	{
		const FChain H = Chain(TEXT("halo"), Mat);
		RecordHit(Surface, Mat, Hit.PointCm, N, R * H.Num(TEXT("radiusK"), 1.0), bExit ? 1 : 0);
	}
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	GS.Stats.LastMarkMs = Ms;
	GS.Stats.MaxMarkMs = FMath::Max(GS.Stats.MaxMarkMs, Ms);
	if (CVarSurfLog.GetValueOnGameThread() > 0)
	{
		UE_LOG(LogBRSurf, Display, TEXT("BRSURF mark %s/%s %s set %s v%d size %.1f cm (hole r %.2f) pom %.3f %s on %s | %.3f ms, %d marks"), BRData::ArchetypeName(Mat.Archetype),
		       *Mat.Id.ToString(), bExit ? TEXT("exit") : TEXT("entry"), *Set, Variant, Size, R, PomDepth, bConverted ? TEXT("converted") : TEXT(""),
		       Surface ? *Surface->GetName() : TEXT("-"), Ms, GS.Marks.Num());
	}
}

UMaterialInterface* InteriorMaterial(const FBRMaterialDef& Mat, UObject* Outer)
{
	BRSURF_TIME(InteriorMaterial, Cast<UPrimitiveComponent>(Outer));
	if (CVarSurfEnable.GetValueOnGameThread() != 0)
	{
		const FChain C = Chain(TEXT("interior"), Mat);
		if (C.Bool(TEXT("enabled"), true))
		{
			UPrimitiveComponent* Pc = Cast<UPrimitiveComponent>(Outer);
			if (Pc && (C.Bool(TEXT("grain"), false) || GNum(TEXT("perf.legacy"), 0.0) <= 0.0))
			{
				// wood: per component (its own grain axis)
				if (UMaterialInterface* M = MakeInteriorMid(Mat, Pc, Pc))
				{
					return M;
				}
			}
			const int32 Ver = GCfg.Version;
			static int32 MidVer = -1;
			if (MidVer != Ver)
			{
				GS.SharedInterior.Reset();
				MidVer = Ver;
			}
			if (TWeakObjectPtr<UMaterialInstanceDynamic>* W = GS.SharedInterior.Find(Mat.Id))
			{
				if (W->IsValid())
				{
					return W->Get();
				}
			}
			if (UMaterialInterface* M = MakeInteriorMid(Mat, GetTransientPackage(), nullptr))
			{
				Keep().Objs.Add(M);
				GS.SharedInterior.Add(Mat.Id, Cast<UMaterialInstanceDynamic>(M));
				return M;
			}
		}
	}
	return UMaterial::GetDefaultMaterial(MD_Surface);
}

void PrepareMaterials(const FBRMaterialDef& Mat, TArray<UMaterialInterface*>& Mats, UPrimitiveComponent* NewComp)
{
	BRSURF_TIME(PrepareMaterials, NewComp);
	if (!NewComp || GNum(TEXT("perf.prepare"), 1.0) <= 0.0 || CVarSurfEnable.GetValueOnGameThread() == 0 || !Chain(TEXT("halo"), Mat).Bool(TEXT("enabled"), true))
	{
		return;
	}
	const bool bMasked = WantMasked(Mat);
	for (int32 I = 0; I < Mats.Num(); ++I)
	{
		UMaterialInterface* M = Mats[I];
		if (!M || IsMine(M))
		{
			continue;
		}
		if (UMaterialInterface* Wm = WrapFor(M, bMasked))
		{
			if (!WrapKeepsTextures(M, Wm))
			{
				continue;   // the wrap would lose one of its textures (look change): keep the object's own material
			}
			UMaterialInstanceDynamic* W = UMaterialInstanceDynamic::Create(Wm, NewComp);
			CopyParams(M, W);
			SetHaloLook(W, Mat);
			Mats[I] = W;
		}
	}
}

void OnComponentReplaced(UPrimitiveComponent* OldComp, UPrimitiveComponent* NewComp)
{
	BRSURF_TIME(OnComponentReplaced, NewComp);
	if (!NewComp)
	{
		return;
	}
	EnsureWorld(NewComp->GetWorld());
	if (OldComp == NewComp)
	{
		// re-meshed in place: the real cut landed -> uncut-perforation masks become plain damage; re-wrap if the slots
		// were reset by the owner
		if (FSurf* S = SurfOf(NewComp, nullptr, false))
		{
			for (int32 I = 0; I < S->Hits.Num(); ++I)
			{
				if (S->Hits[I].Kind == 2)
				{
					S->Hits[I].Kind = 0;
					S->Dirty |= 1u << I;
				}
			}
			UMeshComponent* Mc = Cast<UMeshComponent>(NewComp);
			bool bLost = false;
			for (const TPair<int32, TWeakObjectPtr<UMaterialInterface>>& O : S->Orig)
			{
				bLost |= Mc && O.Key < Mc->GetNumMaterials() && !IsMine(Mc->GetMaterial(O.Key));
			}
			if (bLost)
			{
				S->Orig.Reset();
				S->Wraps.Reset();
				S->bWrapped = false;
				EnsureWrap(*S, BRData::ResolveMaterial(S->MatId, S->Arch), false);
			}
			PushHits(*S);
		}
		return;
	}
	// marks follow the new component (converted copy may move / simulate) - only those on it (an instanced / merged
	// source holds many objects)
	const FBox NewBox = NewComp->Bounds.GetBox().ExpandBy(6.0);
	for (FMark& M : GS.Marks)
	{
		if (M.Surface.Get() == OldComp && OldComp && NewBox.IsInside(M.Pos))
		{
			M.Surface = NewComp;
			for (USceneComponent* Sc : {static_cast<USceneComponent*>(M.Decal.Get()), static_cast<USceneComponent*>(M.Relief.Get()), static_cast<USceneComponent*>(M.Quad.Get())})
			{
				if (Sc)
				{
					Sc->AttachToComponent(NewComp, FAttachmentTransformRules::KeepWorldTransform);
				}
			}
		}
	}
	// damage memory: re-express in the new component's space; a real cut arrived -> uncut-perforation masks become hits
	FSurf* Old = SurfOf(OldComp, nullptr, false);
	const bool bCut = NewComp->IsA<UDynamicMeshComponent>();
	FSurf Moved;
	bool bHad = false;
	if (Old)
	{
		bHad = true;
		Moved.MatId = Old->MatId;
		Moved.Arch = Old->Arch;
		const FTransform Xo = OldComp->GetComponentTransform();
		const FTransform Xn = NewComp->GetComponentTransform();
		const float So = static_cast<float>(Xo.GetScale3D().GetAbsMax()), Sn = FMath::Max(1e-3f, static_cast<float>(Xn.GetScale3D().GetAbsMax()));
		for (const TArray<FHit>* L : {&Old->Hits, &Old->Planes})
		{
			for (FHit H : *L)
			{
				const FVector Wp = Xo.TransformPosition(H.Local);
				if (L == &Old->Hits && !NewBox.IsInside(Wp))
				{
					continue;
				}
				const FVector Wn = Xo.TransformVectorNoScale(H.LocalN);
				H.Local = Xn.InverseTransformPosition(Wp);
				H.LocalN = Xn.InverseTransformVectorNoScale(Wn).GetSafeNormal();
				H.R = H.R * So / Sn;
				// CORE: hits recorded on an instanced mesh were capped by the whole component's bounds -- cap them by the
				// converted object's size now (see RecordHit, halo.maxObjectFrac)
				if (H.Kind != 2 && NewComp->Bounds.SphereRadius > 1.0)
				{
					H.R = FMath::Min(H.R, FMath::Max(0.5f, static_cast<float>(NewComp->Bounds.SphereRadius * GNum(TEXT("halo.maxObjectFrac"), 0.10))) / Sn);
				}
				if (bCut && H.Kind == 2)
				{
					H.Kind = 0;
				}
				(L == &Old->Hits ? Moved.Hits : Moved.Planes).Add(H);
			}
		}
		if (!OldComp->IsA<UInstancedStaticMeshComponent>())
		{
			RestoreSlots(*Old);
			GS.Surfs.Remove(FObjectKey(OldComp));
		}
	}
	const FBRMaterialDef* Def = nullptr;
	if (bHad)
	{
		Def = &BRData::ResolveMaterial(Moved.MatId, Moved.Arch);
	}
	else if (AActor* Ow = NewComp->GetOwner())
	{
		// no marks yet: still give a converted object per-component interiors / wraps (grain axis, future bands)
		for (const FName& T : Ow->Tags)
		{
			const FString S = T.ToString();
			if (S.StartsWith(TEXT("BRMat=")))
			{
				Def = BRData::FindMaterial(FName(*S.RightChop(6)));
			}
		}
	}
	if (!Def || !HaloEnabled(*Def, NewComp))
	{
		return;
	}
	FSurf* S = SurfOf(NewComp, Def, true);
	S->Hits = Moved.Hits;
	S->Planes = Moved.Planes;
	if (S->Hits.Num() > GMaxHits)
	{
		S->Hits.SetNum(GMaxHits);
	}
	if (S->Planes.Num() > GMaxPlanes)
	{
		S->Planes.SetNum(GMaxPlanes);
	}
	S->HitAge.SetNum(S->Hits.Num());
	for (int32 I = 0; I < S->HitAge.Num(); ++I)
	{
		S->HitAge[I] = S->Serial++;
	}
	S->Dirty = GDirtyAll;
	bool bMask = false;
	for (const FHit& H : S->Hits)
	{
		bMask |= H.Kind == 2;
	}
	EnsureWrap(*S, *Def, bMask);
	PushHits(*S);
}

void OnPieceDetached(UPrimitiveComponent* Parent, UPrimitiveComponent* Piece)
{
	BRSURF_TIME(OnPieceDetached, Piece);
	if (!Parent || !Piece)
	{
		return;
	}
	EnsureWorld(Piece->GetWorld());
	UDynamicMeshComponent* Dp = Cast<UDynamicMeshComponent>(Piece);
	const FDynamicMesh3* M = Dp ? Dp->GetMesh() : nullptr;
	const FTransform Xp = Piece->GetComponentTransform();
	const FBox Bw = Piece->Bounds.GetBox().ExpandBy(2.0);
	auto OnPiece = [&](const FVector& Wp, float Tol) -> bool
	{
		if (!Bw.IsInside(Wp))
		{
			return false;
		}
		if (!M)
		{
			return true;
		}
		const FVector3d L = FVector3d(Xp.InverseTransformPosition(Wp));
		double Best = TNumericLimits<double>::Max();
		// sampled: a big piece has tens of thousands of vertices (<= ~2k distance checks per query)
		const int32 Step = GNum(TEXT("perf.legacy"), 0.0) > 0.0 ? 1 : FMath::Max(1, M->MaxVertexID() / 2048);
		for (int32 V = 0; V < M->MaxVertexID(); V += Step)
		{
			if (M->IsVertex(V))
			{
				Best = FMath::Min(Best, DistanceSquared(M->GetVertex(V), L));
			}
		}
		return Best < static_cast<double>(Tol * Tol);
	};
	for (FMark& Mk : GS.Marks)
	{
		if (Mk.Surface.Get() != Parent)
		{
			continue;
		}
		USceneComponent* Main = Mk.Decal.IsValid() ? static_cast<USceneComponent*>(Mk.Decal.Get()) : static_cast<USceneComponent*>(Mk.Quad.Get());
		if (!Main)
		{
			continue;
		}
		if (OnPiece(Main->GetComponentLocation(), FMath::Max(2.0f, Mk.SizeCm * 0.35f)))
		{
			Mk.Surface = Piece;
			for (USceneComponent* Sc : {static_cast<USceneComponent*>(Mk.Decal.Get()), static_cast<USceneComponent*>(Mk.Relief.Get()), static_cast<USceneComponent*>(Mk.Quad.Get())})
			{
				if (Sc)
				{
					Sc->AttachToComponent(Piece, FAttachmentTransformRules::KeepWorldTransform);
				}
			}
		}
	}
	// damage memory: hits lying on the piece are copied into its own list (bands continue on the broken-off part)
	if (FSurf* S = SurfOf(Parent, nullptr, false))
	{
		const FBRMaterialDef& Def = BRData::ResolveMaterial(S->MatId, S->Arch);
		if (HaloEnabled(Def, Piece))
		{
			const FTransform Xo = Parent->GetComponentTransform();
			TArray<FHit> Copy;
			for (const FHit& H : S->Hits)
			{
				const FVector Wp = Xo.TransformPosition(H.Local);
				if (OnPiece(Wp, FMath::Max(2.0f, H.R * 2.0f)))
				{
					FHit Hn = H;
					Hn.Local = Xp.InverseTransformPosition(Wp);
					Hn.LocalN = Xp.InverseTransformVectorNoScale(Xo.TransformVectorNoScale(H.LocalN)).GetSafeNormal();
					Copy.Add(Hn);
				}
			}
			const bool bLegacy = GNum(TEXT("perf.legacy"), 0.0) > 0.0;
			if (Copy.Num() > 0 || bLegacy)
			{
				FSurf* P = SurfOf(Piece, &Def, true);
				for (const FHit& H : Copy)
				{
					AddHit(*P, H, false);
				}
				// wrapping a fresh piece = a second render-proxy build in its spawn frame: only when asked (halo.pieces)
				if (bLegacy || GNum(TEXT("halo.pieces"), 0.0) > 0.0)
				{
					EnsureWrap(*P, Def, false);
					PushHits(*P);
				}
			}
		}
	}
}

void AddCutEdge(UPrimitiveComponent* Comp, const FVector& PointCm, const FVector& PlaneNormal, float BandCm)
{
	BRSURF_TIME(AddCutEdge, Comp);
	if (!Comp || PlaneNormal.IsNearlyZero())
	{
		return;
	}
	EnsureWorld(Comp->GetWorld());
	FSurf* S = SurfOf(Comp, nullptr, false);
	const FBRMaterialDef* Def = S ? &BRData::ResolveMaterial(S->MatId, S->Arch) : nullptr;
	if (!Def)
	{
		if (AActor* Ow = Comp->GetOwner())
		{
			for (const FName& T : Ow->Tags)
			{
				const FString Ts = T.ToString();
				if (Ts.StartsWith(TEXT("BRMat=")))
				{
					Def = BRData::FindMaterial(FName(*Ts.RightChop(6)));
				}
			}
		}
	}
	if (!Def)
	{
		return;
	}
	if (!HaloEnabled(*Def, Comp))
	{
		return;
	}
	S = SurfOf(Comp, Def, true);
	const FTransform Xf = Comp->GetComponentTransform();
	FHit H;
	H.Local = Xf.InverseTransformPosition(PointCm);
	H.LocalN = Xf.InverseTransformVectorNoScale(PlaneNormal).GetSafeNormal();
	H.R = BandCm > 0.0f ? BandCm : Chain(TEXT("halo"), *Def).Num(TEXT("cutBandCm"), 2.5);
	H.Kind = 3;
	AddHit(*S, H, true);
	EnsureWrap(*S, *Def, S->bMasked);
	PushHits(*S);
}

void AddPerforation(UPrimitiveComponent* Comp, const FVector& PointCm, const FVector& Dir, float RadiusCm)
{
	BRSURF_TIME(AddPerforation, Comp);
	if (!Comp || !Comp->GetWorld() || !Comp->GetWorld()->IsGameWorld())
	{
		return;
	}
	EnsureWorld(Comp->GetWorld());
	FSurf* S = SurfOf(Comp, nullptr, false);
	const FBRMaterialDef* Def = S ? &BRData::ResolveMaterial(S->MatId, S->Arch) : nullptr;
	if (!Def)
	{
		if (const FBRMaterialDef* D = Comp->GetOwner() ? BRData::ClassifyByNames(Comp->GetOwner()->GetName().ToLower()) : nullptr)
		{
			Def = D;
		}
	}
	if (!Def)
	{
		return;
	}
	const FChain H = Chain(TEXT("halo"), *Def);
	if (!H.Bool(TEXT("perforations"), true))
	{
		return;
	}
	RecordHit(Comp, *Def, PointCm, -Dir.GetSafeNormal(), RadiusCm * H.Num(TEXT("holeK"), 1.0), 2);
}

void ClearAll(UWorld* World)
{
	for (FMark& M : GS.Marks)
	{
		DestroyMark(M);
	}
	GS.Marks.Reset();
	for (TPair<FObjectKey, FSurf>& P : GS.Surfs)
	{
		RestoreSlots(P.Value);
	}
	GS.Surfs.Reset();
	GS.Stats = FStats();
}

FStats GetStats()
{
	FStats S = GS.Stats;
	S.Marks = 0;
	S.Reliefs = 0;
	S.GlassQuads = 0;
	for (const FMark& M : GS.Marks)
	{
		S.Marks += M.Decal.IsValid() ? 1 : 0;
		S.Reliefs += M.Relief.IsValid() ? 1 : 0;
		S.GlassQuads += M.Quad.IsValid() ? 1 : 0;
	}
	S.Surfaces = GS.Surfs.Num();
	S.WrappedSlots = 0;
	for (const TPair<FObjectKey, FSurf>& P : GS.Surfs)
	{
		S.WrappedSlots += P.Value.Wraps.Num();
	}
	return S;
}
} // namespace BRDamageSurface

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
static FAutoConsoleCommandWithWorldAndArgs GBRSurfStats(TEXT("br.surf.Stats"), TEXT("SURFACE: live marks / POM marks / reliefs / glass quads / surfaces / wrapped slots + mark cost."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld*)
	{
		const BRDamageSurface::FStats S = BRDamageSurface::GetStats();
		UE_LOG(LogBRSurf, Display, TEXT("BRSURF stats: marks %d (pom %d), reliefs %d, glass quads %d, surfaces %d, wrapped slots %d, last mark %.3f ms, max %.3f ms"), S.Marks,
		       S.PomMarks, S.Reliefs, S.GlassQuads, S.Surfaces, S.WrappedSlots, S.LastMarkMs, S.MaxMarkMs);
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRSurfClear(TEXT("br.surf.Clear"), TEXT("SURFACE: remove every mark and restore wrapped materials."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { BRDamageSurface::ClearAll(W); }));

// br.surf.Mark <materialId> <x> <y> <z> <dirX> <dirY> <dirZ> [radiusCm] [exit] [energyJ]: traces along dir from the point
// (world cm) and puts a mark (and damage memory) on whatever it hits, without the shot pipeline.
static FAutoConsoleCommandWithWorldAndArgs GBRSurfMark(TEXT("br.surf.Mark"), TEXT("br.surf.Mark <materialId> x y z dx dy dz [radiusCm] [exit 0/1] [energyJ] - SURFACE test mark."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 7)
		{
			return;
		}
		const FBRMaterialDef* Def = BRData::FindMaterial(FName(*A[0]));
		if (!Def)
		{
			UE_LOG(LogBRSurf, Warning, TEXT("br.surf.Mark: unknown material %s"), *A[0]);
			return;
		}
		const FVector P(FCString::Atof(*A[1]), FCString::Atof(*A[2]), FCString::Atof(*A[3]));
		const FVector D = FVector(FCString::Atof(*A[4]), FCString::Atof(*A[5]), FCString::Atof(*A[6])).GetSafeNormal();
		const float R = A.Num() > 7 ? FCString::Atof(*A[7]) : 0.6f;
		const bool bExit = A.Num() > 8 && FCString::Atoi(*A[8]) != 0;
		const float E = A.Num() > 9 ? FCString::Atof(*A[9]) : 1700.0f;
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRSurfMark), true);
		if (!W->LineTraceSingleByChannel(H, P - D * 5.0f, P + D * 5000.0f, ECC_Visibility, Q))
		{
			UE_LOG(LogBRSurf, Warning, TEXT("br.surf.Mark: nothing hit"));
			return;
		}
		FBRDestHit Hit;
		Hit.PointCm = H.ImpactPoint;
		Hit.Normal = H.ImpactNormal;
		Hit.Dir = D;
		Hit.SpeedMs = 900.0f;
		Hit.MassKg = 0.004f;
		Hit.DiameterM = R * 2.0f / 100.0f;
		Hit.EnergyJ = E;
		Hit.MaterialId = Def->Id;
		FBRPenetration Pen;
		Pen.EntryRadiusCm = R;
		Pen.ExitRadiusCm = R * 1.6f;
		BRDamageSurface::AddImpactMark(W, *Def, Hit, Pen, bExit, H.Distance / 100.0f, H.GetComponent());
		UE_LOG(LogBRSurf, Display, TEXT("br.surf.Mark %s on %s at %s"), *A[0], *GetNameSafe(H.GetComponent()), *H.ImpactPoint.ToString());
	}));
