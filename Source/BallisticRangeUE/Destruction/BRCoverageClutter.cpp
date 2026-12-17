// COVERAGE: clutter >= 1 cm (spent brass, pebbles, chips, small scatter) that CORE leaves without collision (below
// destruction.json prepare.minExtentCm / minExtentVegCm). Instead of thousands of physics bodies, a spatial hash of the
// instances (oriented boxes) answers bullet segments (TraceSegment); measured against physics query collision by
// br.cov.ClutterBench. A hit kicks the item (UBRDestructionSubsystem::SpawnFragment with the momentum the bullet left in it)
// or, for brittle stone hit hard enough (frag.crushJPerKg of energy per kg at rifle speed), pulverises it (dust + chips).
#include "Destruction/BRCoverageImpl.h"
#include "Data/BRMapProfile.h"   // W14 CORE
#include "Destruction/BRDestructionSubsystem.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDestructionFx.h"
#include "Dom/JsonObject.h"
#include "DynamicMesh/MeshTransforms.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRFxSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCovClutter, Log, All);

// W11 FLOAT: small level clutter (stones, rocks, plants, ground-cover planes, litter of Range_Clutter / Range_Detail) was
// placed against an older ground: some of it hangs 3-65 cm above today's terrain (rocks over the berm, cover planes over
// the firing line). At level start each such instance with nothing under its footprint is lowered onto what is under it.
static TAutoConsoleVariable<int32> CVarBRCovClutterSnap(TEXT("br.cov.ClutterSnap"), 0, TEXT("W11 FLOAT: 1 = level clutter placed above the ground is lowered onto it at level start; 0 (default: the flagged instances could not be confirmed floating in renders) = as placed."));
static TAutoConsoleVariable<float> CVarBRCovClutterSnapVegR(TEXT("br.cov.ClutterSnapVegM"), 250.f, TEXT("W11 FLOAT: Range_Veg instances within this many metres of the origin are snapped too (ground cover, small plants)."));
static TAutoConsoleVariable<float> CVarBRCovClutterSnapMax(TEXT("br.cov.ClutterSnapMaxCm"), 120.f, TEXT("W11 FLOAT: largest gap (cm) the clutter snap closes (bigger gaps are left alone: hung on purpose)."));

namespace BRCoverage
{
struct FClutterItem
{
	int32 Comp = INDEX_NONE;
	int32 Instance = INDEX_NONE;
	FTransform Xf;          // instance world, with scale
	FBox Local;             // mesh bounds (unscaled local)
	FTransform Rel0;        // pristine instance transform (component space) at level load: what key H puts back
	FVector Center = FVector::ZeroVector;
	float Radius = 1.f;
};
struct FClutterIndex
{
	TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>> Comps;
	TArray<FClutterItem> Items;
	TMap<FIntVector, TArray<int32>> Grid;
	TMap<TPair<FObjectKey, int32>, int32> ByInstance;
	TSet<int32> Removed;
	TArray<TPair<int32, FTransform>> Restore;   // item -> original instance transform (component space)
	TArray<int32> Reassert;                     // items put back by the last reset: re-applied for a few frames
	int32 ReassertFrames = 0;
	// every level-clutter instanced component's pristine instance transforms (component space) at level load: after a
	// key H every reset in the chain has run, so the frame after it any instance still hidden / moved (by whoever) is put
	// back -- the level clutter has no other legitimate state after a reset
	TArray<TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, TArray<FTransform>>> Pristine;
	TMap<FObjectKey, TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>> MeshCache;
	double CellCm = 100.0;
	double BuildMs = 0.0;
};
}

namespace
{
double CovCNum(const TCHAR* Key, double Def)
{
	return BRCoverage::Num(*FString::Printf(TEXT("clutter.%s"), Key), Def);
}

FIntVector CovCell(const FVector& P, double C)
{
	return FIntVector(FMath::FloorToInt32(P.X / C), FMath::FloorToInt32(P.Y / C), FMath::FloorToInt32(P.Z / C));
}

/** Segment vs the item's oriented box: entry parameter t in [0, 1] and the face normal (world). */
bool CovSegBox(const BRCoverage::FClutterItem& It, const FVector& A, const FVector& B, double& OutT, FVector& OutN)
{
	const FVector La = It.Xf.InverseTransformPosition(A), Lb = It.Xf.InverseTransformPosition(B);
	const FVector D = Lb - La;
	double T0 = 0.0, T1 = 1.0;
	int32 Axis = -1;
	double Sign = 1.0;
	for (int32 K = 0; K < 3; ++K)
	{
		const double Lo = It.Local.Min[K], Hi = It.Local.Max[K];
		if (FMath::Abs(D[K]) < 1e-9)
		{
			if (La[K] < Lo || La[K] > Hi)
			{
				return false;
			}
			continue;
		}
		double Ta = (Lo - La[K]) / D[K], Tb = (Hi - La[K]) / D[K];
		double S = -1.0;
		if (Ta > Tb)
		{
			Swap(Ta, Tb);
			S = 1.0;
		}
		if (Ta > T0)
		{
			T0 = Ta;
			Axis = K;
			Sign = S;
		}
		T1 = FMath::Min(T1, Tb);
		if (T0 > T1)
		{
			return false;
		}
	}
	if (Axis < 0)
	{
		return false;   // starts inside
	}
	FVector Nl = FVector::ZeroVector;
	Nl[Axis] = Sign;
	OutN = It.Xf.TransformVectorNoScale(Nl).GetSafeNormal();
	OutT = T0;
	return true;
}

struct FCovItemSpec
{
	double MassKg = 0.0;
	double WallCm = 0.0;
	int32 Pulverize = -1;   // -1 = material default
};
FCovItemSpec CovItemSpec(const FString& LowerNames)
{
	FCovItemSpec S;
	// spent cases: SAAMI / CIP drawings + typical weights (5.56 NATO case ~6.2 g, 7.62 NATO ~11.5 g, 9x19 ~3.9 g), wall ~0.3 mm
	static const struct { const TCHAR* K; double Kg; } Def[] = {{TEXT("case556"), 0.0062}, {TEXT("case308"), 0.0115}, {TEXT("case9mm"), 0.0039}};
	for (const auto& D : Def)
	{
		if (LowerNames.Contains(D.K))
		{
			S.MassKg = D.Kg;
			S.WallCm = 0.03;
			S.Pulverize = 0;
		}
	}
	if (const TSharedPtr<FJsonObject> C = BRData::Obj(BRCoverage::Cfg(), TEXT("clutter")))
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (C->TryGetArrayField(TEXT("items"), A) && A)
		{
			for (const TSharedPtr<FJsonValue>& V : *A)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (V.IsValid() && V->TryGetObject(O) && O && LowerNames.Contains(BRData::Str(*O, TEXT("match")).ToLower()) && !BRData::Str(*O, TEXT("match")).IsEmpty())
				{
					S.MassKg = BRData::Num(*O, TEXT("massKg"), S.MassKg);
					S.WallCm = BRData::Num(*O, TEXT("wallCm"), S.WallCm);
					if ((*O)->HasField(TEXT("pulverize")))
					{
						S.Pulverize = BRData::Bool(*O, TEXT("pulverize"), false) ? 1 : 0;
					}
					break;
				}
			}
		}
	}
	return S;
}
}

void UBRCoverageSubsystem::BuildClutterIndex()
{
	UWorld* W = GetWorld();
	if (!W || !BRCoverage::Bool(TEXT("clutter.enabled"), true))
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	Clutter = MakeShared<BRCoverage::FClutterIndex>();
	BRCoverage::FClutterIndex& Ix = *Clutter;
	Ix.CellCm = CovCNum(TEXT("cellCm"), 100.0);
	// CORE's prepare thresholds: above them the instances already have query collision (generic pipeline)
	double CoreMin = 5.0, CoreMinVeg = 12.0;
	if (const TSharedPtr<FJsonObject> Dj = BRData::LoadJsonFile(BRData::Root() / TEXT("destruction.json")))
	{
		CoreMin = BRData::Num(Dj, TEXT("prepare.minExtentCm"), CoreMin);
		CoreMinVeg = BRData::Num(Dj, TEXT("prepare.minExtentVegCm"), CoreMinVeg);
	}
	const double MinExt = CovCNum(TEXT("minExtentCm"), 0.5);   // half extent: items >= 1 cm
	// W14 CORE: the map profile's levels.clutter / levels.veg (absent: Range_Main's three levels, today)
	const FBRMapProfile& Prof = BRMap::Profile(W);
	TArray<FString> Levels = {TEXT("Range_Clutter"), TEXT("Range_Detail"), TEXT("Range_Veg")};
	TArray<FString> VegLevels = {TEXT("Range_Veg")};
	if (Prof.bHasClutter || Prof.bHasVeg)
	{
		Levels = Prof.ClutterLevels;
		for (const FString& V : Prof.VegLevels) { Levels.AddUnique(V); }
		VegLevels = Prof.VegLevels;
	}
	auto IsVegLevel = [&VegLevels](const FString& Lvl) { return BRMap::LevelIn(Lvl, VegLevels); };
	if (CVarBRCovClutterSnap.GetValueOnGameThread() != 0)
	{
		// W11 FLOAT: before the pristine transforms / the index are captured (key H keeps the snapped placement)
		if (UBRDestructionSubsystem* Ds = W->GetSubsystem<UBRDestructionSubsystem>())
		{
			Ds->PrepareWorld();   // the bigger clutter's query collision first: it can hold smaller things
		}
		const double Ts = FPlatformTime::Seconds();
		const double MaxGap = FMath::Max(2.0, static_cast<double>(CVarBRCovClutterSnapMax.GetValueOnGameThread()));
		int32 NChecked = 0, NMoved = 0;
		double SumGap = 0.0, MaxSeen = 0.0;
		TMap<FString, int32> MovedByMesh;
		FCollisionObjectQueryParams Obj(FCollisionObjectQueryParams::AllObjects);
		FCollisionQueryParams Qs(SCENE_QUERY_STAT(BRCovClutterSnap), true);
		// highest blocking thing under (X, Y) between Top and Bottom - MaxGap, other than instance K of I (-1e9: none)
		auto GroundAt = [&](UInstancedStaticMeshComponent* I, int32 K, double X, double Y, double Top, double Bottom) -> double
		{
			TArray<FHitResult> Hs;
			W->LineTraceMultiByObjectType(Hs, FVector(X, Y, Top), FVector(X, Y, Bottom - MaxGap - 5.0), Obj, Qs);
			for (const FHitResult& H : Hs)
			{
				const UPrimitiveComponent* Hc = H.GetComponent();
				if (!Hc || (Hc == I && H.Item == K) || Hc->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
				{
					continue;
				}
				if (Hc->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block && Hc->GetCollisionResponseToChannel(ECC_PhysicsBody) != ECR_Block)
				{
					continue;
				}
				return H.ImpactPoint.Z;
			}
			return -1e9;
		};
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			const ULevel* L = It->GetLevel();
			const FString Lvl = L ? L->GetOutermost()->GetName() : FString();
			const bool bVegLvl = IsVegLevel(Lvl);   // W14 CORE (was Range_Veg / Range_Clutter / Range_Detail)
			if (!(BRMap::LevelIn(Lvl, Levels) || bVegLvl))
			{
				continue;
			}
			TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
			for (UInstancedStaticMeshComponent* I : Isms)
			{
				UStaticMesh* M = I ? I->GetStaticMesh() : nullptr;
				if (!M || I->GetInstanceCount() == 0 || IsTreeComponent(I) || M->GetBounds().SphereRadius > 150.0)
				{
					continue;
				}
				const FBoxSphereBounds Mb = M->GetBounds();
				bool bAny = false;
				for (int32 K = 0; K < I->GetInstanceCount(); ++K)
				{
					FTransform Xf;
					if (!I->GetInstanceTransform(K, Xf, true) || Xf.GetScale3D().GetMin() < 0.02)
					{
						continue;
					}
					if (bVegLvl && FVector2D(Xf.GetLocation()).SizeSquared() > FMath::Square(CVarBRCovClutterSnapVegR.GetValueOnGameThread() * 100.0))
					{
						continue;   // vegetation: only around the range the player walks (cost)
					}
					++NChecked;
					const FBox Ib = Mb.TransformBy(Xf).GetBox();
					const FVector C = Ib.GetCenter(), E = Ib.GetExtent();
					double G = GroundAt(I, K, C.X, C.Y, Ib.Max.Z + 5.0, Ib.Min.Z);
					if (G < -1e8 || Ib.Min.Z - G <= 1.5)
					{
						continue;   // on its support (or nothing within reach: hung / off the ground on purpose)
					}
					// footprint: the highest support under it (it rests on that: a slope, a neighbour)
					static const FVector2D Pts[4] = {{-0.6, -0.6}, {0.6, -0.6}, {-0.6, 0.6}, {0.6, 0.6}};
					for (const FVector2D& P : Pts)
					{
						G = FMath::Max(G, GroundAt(I, K, C.X + P.X * E.X, C.Y + P.Y * E.Y, Ib.Max.Z + 5.0, Ib.Min.Z));
					}
					const double Gap = Ib.Min.Z - G;
					if (Gap <= 1.5 || Gap > MaxGap)
					{
						continue;
					}
					Xf.AddToTranslation(FVector(0.0, 0.0, -(Gap - 0.3)));
					I->UpdateInstanceTransform(K, Xf, true, false, true);
					bAny = true;
					++NMoved;
					MovedByMesh.FindOrAdd(M->GetName()) += 1;
					SumGap += Gap;
					MaxSeen = FMath::Max(MaxSeen, Gap);
				}
				if (bAny)
				{
					I->MarkRenderStateDirty();
				}
			}
		}
		MovedByMesh.ValueSort([](int32 A, int32 B) { return A > B; });
		FString ByMesh;
		int32 Shown = 0;
		for (const TPair<FString, int32>& Kv : MovedByMesh)
		{
			if (Shown++ < 24)
			{
				ByMesh += FString::Printf(TEXT(" %s=%d"), *Kv.Key, Kv.Value);
			}
		}
		UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter snap (W11 FLOAT): %d of %d level clutter instances lowered onto the ground (mean gap %.1f cm, max %.1f cm), %.1f ms |%s"),
		       NMoved, NChecked, NMoved > 0 ? SumGap / NMoved : 0.0, MaxSeen, (FPlatformTime::Seconds() - Ts) * 1000.0, *ByMesh);
	}
	int32 NComp = 0;
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		const ULevel* L = It->GetLevel();
		const FString Lvl = L ? L->GetOutermost()->GetName() : FString();
		if (!Levels.ContainsByPredicate([&Lvl](const FString& S) { return Lvl.Contains(S); }))
		{
			continue;
		}
		const bool bVeg = IsVegLevel(Lvl);   // W14 CORE
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (UInstancedStaticMeshComponent* I : Isms)
		{
			UStaticMesh* M = I ? I->GetStaticMesh() : nullptr;
			if (!M || I->GetInstanceCount() == 0)
			{
				continue;
			}
			bool bCards = false;
			for (int32 K = 0; K < I->GetNumMaterials(); ++K)
			{
				bCards |= BRCoverage::IsCardMaterial(I->GetMaterial(K));
			}
			if (bCards || IsTreeComponent(I))
			{
				continue;
			}
			if (I->GetInstanceCount() <= static_cast<int32>(CovCNum(TEXT("pristineMaxInstances"), 20000)))
			{
				TArray<FTransform>& Pr = Ix.Pristine.Emplace_GetRef(I, TArray<FTransform>()).Value;
				Pr.SetNumUninitialized(I->GetInstanceCount());
				for (int32 K = 0; K < Pr.Num(); ++K)
				{
					I->GetInstanceTransform(K, Pr[K], false);
				}
			}
			const FBox Lb = M->GetBounds().GetBox();
			const int32 CompIdx = Ix.Comps.Add(I);
			int32 NAdded = 0;
			for (int32 K = 0; K < I->GetInstanceCount(); ++K)
			{
				FTransform Xf;
				if (!I->GetInstanceTransform(K, Xf, true))
				{
					continue;
				}
				const double Ext = Lb.GetExtent().GetMax() * Xf.GetScale3D().GetAbsMax();
				if (Ext < MinExt || Ext >= (bVeg ? CoreMinVeg : CoreMin))
				{
					continue;
				}
				BRCoverage::FClutterItem Ci;
				Ci.Comp = CompIdx;
				Ci.Instance = K;
				Ci.Xf = Xf;
				I->GetInstanceTransform(K, Ci.Rel0, false);
				Ci.Local = Lb;
				Ci.Center = Xf.TransformPosition(Lb.GetCenter());
				Ci.Radius = static_cast<float>((Lb.GetExtent() * Xf.GetScale3D().GetAbs()).Size());
				const int32 Id = Ix.Items.Add(Ci);
				Ix.ByInstance.Add(TPair<FObjectKey, int32>(FObjectKey(I), K), Id);
				const FIntVector C0 = CovCell(Ci.Center - FVector(Ci.Radius), Ix.CellCm), C1 = CovCell(Ci.Center + FVector(Ci.Radius), Ix.CellCm);
				for (int32 X = C0.X; X <= C1.X; ++X)
				{
					for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
					{
						for (int32 Z = C0.Z; Z <= C1.Z; ++Z)
						{
							Ix.Grid.FindOrAdd(FIntVector(X, Y, Z)).Add(Id);
						}
					}
				}
				++NAdded;
			}
			NComp += NAdded > 0 ? 1 : 0;
		}
	}
	Ix.BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter index: %d items >= %.0f cm (below CORE's %.0f / %.0f cm collision threshold) in %d ISMs, %d cells, %.1f ms"),
	       Ix.Items.Num(), 2.0 * MinExt, 2.0 * CoreMin, 2.0 * CoreMinVeg, NComp, Ix.Grid.Num(), Ix.BuildMs);
}

bool UBRCoverageSubsystem::TraceClutter(const FVector& From, const FVector& To, FHitResult& Out) const
{
	if (!Clutter.IsValid() || Clutter->Items.Num() == 0)
	{
		return false;
	}
	const BRCoverage::FClutterIndex& Ix = *Clutter;
	const FVector Seg = To - From;
	const double Len = Seg.Size();
	if (Len < 1e-3)
	{
		return false;
	}
	// cells along the segment (sampled at half a cell: a segment is ~1 ms of flight, 0.3-1 m)
	TArray<FIntVector, TInlineAllocator<16>> Cells;
	const int32 NS = FMath::Clamp(FMath::CeilToInt32(Len / (0.5 * Ix.CellCm)), 1, 4096);
	for (int32 K = 0; K <= NS; ++K)
	{
		Cells.AddUnique(CovCell(From + Seg * (static_cast<double>(K) / NS), Ix.CellCm));
	}
	double BestT = 2.0;
	int32 Best = INDEX_NONE;
	FVector BestN = FVector::UpVector;
	for (const FIntVector& C : Cells)
	{
		const TArray<int32>* L = Ix.Grid.Find(C);
		if (!L)
		{
			continue;
		}
		for (const int32 Id : *L)
		{
			if (Ix.Removed.Contains(Id))
			{
				continue;
			}
			const BRCoverage::FClutterItem& It = Ix.Items[Id];
			// cheap sphere reject
			const FVector Pc = It.Center - From;
			const double Along = FVector::DotProduct(Pc, Seg) / Len;
			if (Along < -It.Radius || Along > Len + It.Radius || (Pc - Seg / Len * Along).SizeSquared() > FMath::Square(It.Radius))
			{
				continue;
			}
			double T;
			FVector N;
			if (CovSegBox(It, From, To, T, N) && T < BestT)
			{
				BestT = T;
				Best = Id;
				BestN = N;
			}
		}
	}
	if (Best == INDEX_NONE)
	{
		return false;
	}
	const BRCoverage::FClutterItem& It = Ix.Items[Best];
	UInstancedStaticMeshComponent* I = Ix.Comps[It.Comp].Get();
	if (!I)
	{
		return false;
	}
	const FVector P = From + Seg * BestT;
	Out = FHitResult();
	Out.bBlockingHit = true;
	Out.Component = I;
	Out.HitObjectHandle = FActorInstanceHandle(I->GetOwner());
	Out.Item = It.Instance;
	Out.FaceIndex = INDEX_NONE;
	Out.ImpactPoint = P;
	Out.Location = P;
	Out.ImpactNormal = BestN;
	Out.Normal = BestN;
	Out.Distance = static_cast<float>(Len * BestT);
	Out.Time = static_cast<float>(BestT);
	Out.TraceStart = From;
	Out.TraceEnd = To;
	return true;
}

bool UBRCoverageSubsystem::HandleClutterHit(const FHitResult& Hit, const FBRDestHit& BIn, float DistM, bool bReplay, FBRHitResponse& Out)
{
	if (!Clutter.IsValid())
	{
		return false;
	}
	BRCoverage::FClutterIndex& Ix = *Clutter;
	UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(Hit.GetComponent());
	const int32* Idp = I ? Ix.ByInstance.Find(TPair<FObjectKey, int32>(FObjectKey(I), Hit.Item)) : nullptr;
	if (!Idp || Ix.Removed.Contains(*Idp))
	{
		return false;
	}
	UWorld* World = GetWorld();
	const double H0 = FPlatformTime::Seconds();
	const BRCoverage::FClutterItem& It = Ix.Items[*Idp];
	UStaticMesh* SM = I->GetStaticMesh();
	FString Names = (SM ? SM->GetName() : FString()) + TEXT(" ") + I->GetName() + TEXT(" ") + (I->GetOwner() ? I->GetOwner()->GetName() : FString());
#if WITH_EDITOR
	if (I->GetOwner())
	{
		Names += TEXT(" ") + I->GetOwner()->GetActorLabel();
	}
#endif
	Names = Names.ToLower();
	UMaterialInterface* M0 = I->GetMaterial(0);
	const FBRMaterialDef* Dp = UBRDestructionSubsystem::ClassifyNamesDef(M0 ? M0->GetName() : FString(), Names);
	const FBRMaterialDef& Def = Dp ? *Dp : BRData::DefaultFor(EBRDestMat::Stone);
	const FCovItemSpec Spec = CovItemSpec(Names);
	const FVector Ext = It.Local.GetExtent() * It.Xf.GetScale3D().GetAbs();
	double MassKg = Spec.MassKg;
	if (MassKg <= 0.0)
	{
		// a pebble / chip: ellipsoid of its box (pi/6 of the box volume) x density
		MassKg = PI / 6.0 * 8.0 * Ext.X * Ext.Y * Ext.Z * 1e-6 * Def.DensityKgM3;
	}
	MassKg = FMath::Max(0.0005, MassKg);
	const float Thick = Spec.WallCm > 0.0 ? static_cast<float>(2.0 * Spec.WallCm) : static_cast<float>(2.0 * Ext.GetMin());
	FBRDestHit B = BIn;
	B.MaterialId = Def.Id;
	B.PointCm = FVector(Hit.ImpactPoint);
	B.Normal = FVector(Hit.ImpactNormal);
	const FBRPenetration Pen = BRMeshOps::Penetrate(Def.Archetype, B, Thick);
	const FVector Dir = BIn.Dir.GetSafeNormal();
	Out.bHandled = true;
	Out.bPerforated = Pen.bPerforates && Pen.ExitSpeedMs > 25.f;
	if (Out.bPerforated)
	{
		Out.ExitPointCm = FVector(Hit.ImpactPoint) + Dir * (2.0 * Ext.GetMax() + 0.2);
		Out.ExitDir = Dir;
		Out.ExitSpeedMs = Pen.ExitSpeedMs;
	}
	if (bReplay)
	{
		return true;
	}
	++ClutterHits;
	const double DepJ = FMath::Max(0.f, Pen.DepositedJ);
	const bool bMatPulv = Def.Has(TEXT("frag.pulverize")) ? Def.Num(TEXT("frag.pulverize"), 1.0) != 0.0
	                                                       : (Def.Archetype == EBRDestMat::Stone || Def.Archetype == EBRDestMat::Concrete || Def.Archetype == EBRDestMat::Glass ||
	                                                          Def.Archetype == EBRDestMat::Ceramic);
	const bool bCanPulv = Spec.Pulverize >= 0 ? Spec.Pulverize != 0 : bMatPulv;
	const double CrushJPerKg = Def.Num(TEXT("frag.crushJPerKg"), CovCNum(TEXT("crushJPerKg"), 3000.0));
	const bool bPulv = bCanPulv && BIn.SpeedMs >= CovCNum(TEXT("pulverizeMinSpeedMs"), 550.0) && DepJ / MassKg >= CrushJPerKg;
	// the item leaves its place (hidden instance; key H puts the PRISTINE transform back: another system may have moved
	// the instance meanwhile, e.g. TERRAIN sinking it into a crater, and restores its own capture after ours)
	FTransform Rel;
	I->GetInstanceTransform(It.Instance, Rel, false);
	Ix.Restore.Add(TPair<int32, FTransform>(*Idp, It.Rel0));
	Ix.Removed.Add(*Idp);
	FTransform Hidden = Rel;
	Hidden.SetScale3D(It.Rel0.GetScale3D() * 1e-3);
	I->UpdateInstanceTransform(It.Instance, Hidden, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
	BRDestFx::Impact(World, Def.Archetype, B, Pen, false, DistM);
	const FVector Ctr = It.Center;
	if (bPulv)
	{
		BRDestFx::Break(World, Def.Archetype, Ctr, It.Radius, Def.Id);
		if (UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr)
		{
			Fx->SpawnDebrisParticles(Def.Id, static_cast<uint8>(Def.Archetype), Ctr, Dir * 600.0 + FVector(0, 0, 300), FMath::Max(0.3f, It.Radius * 0.35f),
			                         FMath::Clamp(FMath::RoundToInt(It.Radius * 3.f), 3, 10));
		}
	}
	else
	{
		// kicked: the momentum the bullet left in it (+ the ground's reaction throws it up), as a breakable fragment
		const double DpNs = BIn.MassKg * FMath::Max(0.f, BIn.SpeedMs - (Out.bPerforated ? Out.ExitSpeedMs : 0.f));
		const double V = FMath::Min(CovCNum(TEXT("maxKickMs"), 60.0), DpNs / MassKg);
		const FVector Vel = (Dir + FVector(0, 0, CovCNum(TEXT("kickUp"), 0.35))).GetSafeNormal() * V * 100.0;
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>& Mc = Ix.MeshCache.FindOrAdd(FObjectKey(SM));
		if (!Mc.IsValid())
		{
			Mc = MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>();
			if (!BRCoverage::MeshFromStaticMesh(SM, 20000, *Mc))
			{
				Mc->Clear();
			}
		}
		UBRDestructionSubsystem* D = World ? World->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (D && Mc->TriangleCount() > 0)
		{
			UE::Geometry::FDynamicMesh3 Copy = *Mc;
			MeshTransforms::Scale(Copy, FVector3d(It.Xf.GetScale3D()), FVector3d::ZeroVector, true);
			FBRFragmentDesc Fd;
			Fd.MatId = Def.Id;
			Fd.Arch = Def.Archetype;
			for (int32 K = 0; K < I->GetNumMaterials(); ++K)
			{
				Fd.Materials.Add(I->GetMaterial(K));
			}
			Fd.MassKg = static_cast<float>(MassKg);
			Fd.bShell = Spec.WallCm > 0.0;
			Fd.WallCm = static_cast<float>(Spec.WallCm);
			Fd.bFx = false;
			const FVector Spin = FVector(BRCoverage::Hash01(ClutterHits, 1) - 0.5, BRCoverage::Hash01(ClutterHits, 2) - 0.5, BRCoverage::Hash01(ClutterHits, 3) - 0.5) * 2.0 *
			                     FMath::Min(80.0, V / FMath::Max(0.5, static_cast<double>(It.Radius)) * 100.0 * 0.3);
			D->SpawnFragment(MoveTemp(Copy), FTransform(It.Xf.GetRotation(), It.Xf.GetLocation()), Vel, Spin, Fd, true);
		}
	}
	const double Ms = (FPlatformTime::Seconds() - H0) * 1000.0;
	HitMs.Add(static_cast<float>(Ms));
	UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter hit %s#%d [%s] %.3f kg, %.0f m/s: dep %.0f J (%.0f J/kg) -> %s | %.2f ms"), SM ? *SM->GetName() : TEXT("?"), It.Instance,
	       *Def.Id.ToString(), MassKg, BIn.SpeedMs, DepJ, DepJ / MassKg, bPulv ? TEXT("PULVERISED") : TEXT("kicked"), Ms);
	return true;
}

void UBRCoverageSubsystem::RestoreClutter()
{
	if (!Clutter.IsValid())
	{
		return;
	}
	BRCoverage::FClutterIndex& Ix = *Clutter;
	Ix.Reassert.Reset();
	for (const TPair<int32, FTransform>& R : Ix.Restore)
	{
		const BRCoverage::FClutterItem& It = Ix.Items[R.Key];
		if (UInstancedStaticMeshComponent* I = Ix.Comps[It.Comp].Get())
		{
			I->UpdateInstanceTransform(It.Instance, It.Rel0, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
			Ix.Reassert.AddUnique(R.Key);
		}
	}
	// the key-H chain resets TERRAIN after us: an instance it sank / hid after we kicked it comes back with its capture
	// (our hidden transform) -> the pristine transforms are checked again on the next frames
	Ix.ReassertFrames = 3;
	UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter reset: %d kicked / pulverised items back in place"), Ix.Reassert.Num());
	Ix.Restore.Reset();
	Ix.Removed.Reset();
}

void UBRCoverageSubsystem::TickClutter()
{
	if (!Clutter.IsValid() || Clutter->ReassertFrames <= 0)
	{
		return;
	}
	BRCoverage::FClutterIndex& Ix = *Clutter;
	--Ix.ReassertFrames;
	int32 Fixed = 0, Other = 0;
	if (Ix.ReassertFrames == 2 || Ix.ReassertFrames == 0)
	{
		const double T0 = FPlatformTime::Seconds();
		for (const TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>, TArray<FTransform>>& Pc : Ix.Pristine)
		{
			UInstancedStaticMeshComponent* I = Pc.Key.Get();
			if (!I || I->GetInstanceCount() != Pc.Value.Num())
			{
				continue;
			}
			bool bAny = false;
			for (int32 K = 0; K < Pc.Value.Num(); ++K)
			{
				FTransform Cur;
				if (I->GetInstanceTransform(K, Cur, false) && !Cur.Equals(Pc.Value[K], 0.05))
				{
					I->UpdateInstanceTransform(K, Pc.Value[K], false, false, true);
					bAny = true;
					++Other;
				}
			}
			// CORE round 5b: br.dest.IsmMarkDirty 1 (default) = one render-state rebuild per component, as before round 5
			if (bAny && UBRDestructionSubsystem::IsmFullRebuild())
			{
				I->MarkRenderStateDirty();
			}
		}
		if (Other > 0)
		{
			UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter reset: %d level-clutter instance(s) still hidden / moved after the reset chain: put back (%.2f ms)"), Other,
			       (FPlatformTime::Seconds() - T0) * 1000.0);
		}
	}
	for (const int32 Id : Ix.Reassert)
	{
		const BRCoverage::FClutterItem& It = Ix.Items[Id];
		UInstancedStaticMeshComponent* I = Ix.Comps[It.Comp].Get();
		FTransform Cur;
		if (I && !Ix.Removed.Contains(Id) && I->GetInstanceTransform(It.Instance, Cur, false) && !Cur.Equals(It.Rel0, 0.01))
		{
			I->UpdateInstanceTransform(It.Instance, It.Rel0, false, UBRDestructionSubsystem::IsmFullRebuild(), true);
			++Fixed;
		}
	}
	if (Fixed > 0)
	{
		UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter reset: %d item(s) had been moved again by a later reset (terrain): put back"), Fixed);
	}
	if (Ix.ReassertFrames == 0)
	{
		Ix.Reassert.Reset();
	}
}

int32 UBRCoverageSubsystem::CountHiddenClutter(FString* OutReport) const
{
	// hidden (scale < 1 %) instances of every instanced component in the Range_* levels (whoever hid them) -- key-H checks
	int32 N = 0;
	UWorld* W = GetWorld();
	if (!W)
	{
		return 0;
	}
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		const ULevel* L = It->GetLevel();
		// W14 CORE: the map's own sublevels too (any streamed level, not only Range_*)
		const FString LvlName = L ? L->GetOutermost()->GetName() : FString();
		const bool bMapLevel = LvlName.Contains(TEXT("Range_")) || (L && !L->IsPersistentLevel() && !BRMap::Profile(W).IsLegacy());
		if (!L || !bMapLevel || It->HasAnyFlags(RF_Transient))
		{
			continue;   // (runtime actors: FX instance pools keep idle instances hidden)
		}
		TInlineComponentArray<UInstancedStaticMeshComponent*> Isms(*It);
		for (const UInstancedStaticMeshComponent* I : Isms)
		{
			if (!I || I->GetInstanceCount() == 0 || I->GetCollisionEnabled() == ECollisionEnabled::NoCollision && I->GetInstanceCount() > 20000)
			{
				continue;
			}
			int32 H = 0;
			for (int32 K = 0; K < I->GetInstanceCount(); ++K)
			{
				FTransform Xf;
				if (I->GetInstanceTransform(K, Xf, false) && Xf.GetScale3D().GetAbsMax() < 0.01)
				{
					++H;
				}
			}
			if (H > 0)
			{
				N += H;
				if (OutReport)
				{
					*OutReport += FString::Printf(TEXT(" %s/%s %d/%d;"), *It->GetName(), I->GetStaticMesh() ? *I->GetStaticMesh()->GetName() : TEXT("?"), H, I->GetInstanceCount());
				}
			}
		}
	}
	return N;
}

// br.cov.ClutterCheck: hidden instances in the clutter components (expected 0 after key H)
static FAutoConsoleCommandWithWorldAndArgs GBrCovClutterCheck(TEXT("br.cov.ClutterCheck"), TEXT("br.cov.ClutterCheck: hidden clutter instances (key-H check)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W))
		{
			FString R;
			const int32 N = S->CountHiddenClutter(&R);
			UE_LOG(LogBRCovClutter, Display, TEXT("BRCOV clutter check: %d hidden instance(s)%s"), N, *R);
		}
	}));

// br.cov.ClutterBench [n]: cost of bullet segments against the clutter hash vs physics query collision on the same
// instances (temporarily enabled on every indexed ISM, then switched off again).
static FAutoConsoleCommandWithWorldAndArgs GBrCovClutterBench(TEXT("br.cov.ClutterBench"), TEXT("br.cov.ClutterBench [segments]: clutter hash vs physics query collision cost (log)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRCoverageSubsystem* S = UBRCoverageSubsystem::Get(W);
		if (!S || !W)
		{
			return;
		}
		S->ClutterBench(A.Num() > 0 ? FCString::Atoi(*A[0]) : 4000);
	}));

void UBRCoverageSubsystem::ClutterBench(int32 NSeg)
{
	UWorld* W = GetWorld();
	if (!W || !Clutter.IsValid())
	{
		UE_LOG(LogBRCovClutter, Warning, TEXT("BRCOV clutter bench: no index"));
		return;
	}
	BRCoverage::FClutterIndex& Ix = *Clutter;
	// segments like bullets near the ground over the busy area (1 m long, 2-60 cm above the items)
	TArray<TPair<FVector, FVector>> Segs;
	for (int32 K = 0; K < NSeg; ++K)
	{
		const BRCoverage::FClutterItem& It = Ix.Items[static_cast<int32>(BRCoverage::Hash01(K, 11) * (Ix.Items.Num() - 1))];
		const FVector D = FVector(1.0, (BRCoverage::Hash01(K, 12) - 0.5) * 0.2, -0.02 - 0.05 * BRCoverage::Hash01(K, 13)).GetSafeNormal();
		const FVector P = It.Center + FVector(0, 0, 2.0 + 58.0 * BRCoverage::Hash01(K, 14) * BRCoverage::Hash01(K, 15)) - D * 50.0;
		Segs.Add(TPair<FVector, FVector>(P, P + D * 100.0));
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRCovBench), true);
	auto TimePhys = [&](int32& Hits)
	{
		Hits = 0;
		const double T0 = FPlatformTime::Seconds();
		for (const TPair<FVector, FVector>& Sg : Segs)
		{
			FHitResult H;
			Hits += W->LineTraceSingleByChannel(H, Sg.Key, Sg.Value, ECC_Visibility, Q) ? 1 : 0;
		}
		return (FPlatformTime::Seconds() - T0) * 1e6 / FMath::Max(1, Segs.Num());
	};
	int32 HitsHash = 0, HitsPhys0 = 0, HitsPhys1 = 0;
	const double T0 = FPlatformTime::Seconds();
	for (const TPair<FVector, FVector>& Sg : Segs)
	{
		FHitResult H;
		HitsHash += TraceClutter(Sg.Key, Sg.Value, H) ? 1 : 0;
	}
	const double UsHash = (FPlatformTime::Seconds() - T0) * 1e6 / FMath::Max(1, Segs.Num());
	const double UsPhys0 = TimePhys(HitsPhys0);
	// the alternative: query collision on every indexed ISM (one Chaos body per instance)
	TArray<TPair<UInstancedStaticMeshComponent*, ECollisionEnabled::Type>> Prev;
	int32 NInst = 0;
	const double E0 = FPlatformTime::Seconds();
	for (const TWeakObjectPtr<UInstancedStaticMeshComponent>& Wc : Ix.Comps)
	{
		if (UInstancedStaticMeshComponent* I = Wc.Get())
		{
			if (I->GetCollisionEnabled() == ECollisionEnabled::NoCollision && I->GetStaticMesh() && I->GetStaticMesh()->GetBodySetup())
			{
				Prev.Add(TPair<UInstancedStaticMeshComponent*, ECollisionEnabled::Type>(I, I->GetCollisionEnabled()));
				I->SetCollisionResponseToAllChannels(ECR_Ignore);
				I->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
				I->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
				NInst += I->GetInstanceCount();
			}
		}
	}
	const double EnableMs = (FPlatformTime::Seconds() - E0) * 1000.0;
	const double UsPhys1 = TimePhys(HitsPhys1);
	const double D0 = FPlatformTime::Seconds();
	for (const TPair<UInstancedStaticMeshComponent*, ECollisionEnabled::Type>& Pv : Prev)
	{
		Pv.Key->SetCollisionEnabled(Pv.Value);
	}
	const double DisableMs = (FPlatformTime::Seconds() - D0) * 1000.0;
	UE_LOG(LogBRCovClutter, Log, TEXT("BRCOV clutter bench: %d items in the hash (build %.1f ms) | %d segments: hash %.2f us/segment (%d hits) | physics trace without clutter bodies %.2f us (%d hits) | "
	                                  "enabling query collision on %d ISMs (%d instances) took %.1f ms, physics trace with them %.2f us (%d hits), disabling %.1f ms"),
	       Ix.Items.Num(), Ix.BuildMs, Segs.Num(), UsHash, HitsHash, UsPhys0, HitsPhys0, Prev.Num(), NInst, EnableMs, UsPhys1, HitsPhys1, DisableMs);
}

bool UBRCoverageSubsystem::FindClutterItem(const FString& Filter, const FVector& Near, FVector& OutCenter, float& OutRadius) const
{
	if (!Clutter.IsValid())
	{
		return false;
	}
	const BRCoverage::FClutterIndex& Ix = *Clutter;
	double Best = TNumericLimits<double>::Max();
	bool bAny = false;
	const FString F = Filter.ToLower();
	for (int32 K = 0; K < Ix.Items.Num(); ++K)
	{
		const BRCoverage::FClutterItem& It = Ix.Items[K];
		const UInstancedStaticMeshComponent* I = Ix.Comps[It.Comp].Get();
		if (!I || Ix.Removed.Contains(K) || !I->GetStaticMesh() || !I->GetStaticMesh()->GetName().ToLower().Contains(F))
		{
			continue;
		}
		const double D = FVector::DistSquared(It.Center, Near);
		if (D < Best)
		{
			Best = D;
			OutCenter = It.Center;
			OutRadius = It.Radius;
			bAny = true;
		}
	}
	return bAny;
}
