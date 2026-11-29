// BRDestructionTestW3.cpp — WAVE 3 benchmark scenarios (agent QA). See BRDestructionTest.h ("WAVE 3") and
// ue_scripts/destruction_bench/bench.sh --set.
//
//   rec_*      recursion: an object is broken, then the LARGEST remaining piece near the spot is shot again and again
//              (piece found by an overlap query: our replacements / fragments / the case's actors / any simulating body;
//              aimed with a clear line from 6 m, 0.6-2.2 m above it). Per generation: piece size, tris, pieces before /
//              after, outcome (changed / replaced / pulverized / unchanged), unhittable bodies (simulating but not
//              blocking ECC_Visibility = terminal debris, a definition-of-done violation).
//   sus_mixed  sustained: 600 rounds in 2 min over a mixed cluster (each round at the largest piece of the next object)
//              + 3 x 1 kg blasts, governor AUTOMATIC from the run's level (cap = that level: --quality medium measures the
//              Medium floor + budget steps only).
//   ter_*      terrain: 200 rounds into one ground / berm spot + 5 x 1 kg; ground probes (crater depth) over time.
//   soak       10 min random fire at level objects / a spawned cluster / pieces + blasts, then key H and a restore check
//              (visible statics, ISM instances, our components, debris, damaged records).
// Coverage cases (cov_*) are level-object cases planned in BRDestructionTestBench.cpp (they reuse its resolvers).
#include "Destruction/BRDestructionTest.h"

#include "Boom/BRBoomSubsystem.h"
#include "CollisionQueryParams.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformMemory.h"
#include "LandscapeProxy.h"
#include "Math/RandomStream.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Perf/BRPerfGovernor.h"
#include "StaticMeshResources.h"
#include "UObject/GCObject.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"
#include "Weapon/BRShotSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBenchW3, Log, All);

// br.bench.gcrefs [N]: which objects make GC reachability slow / non-incremental (one object with a huge reference list is
// processed in one piece). Counts every object reference each UObject reports (property walk + AddReferencedObjects, duplicates
// included, as GC traverses them) and logs the top N objects and classes. Diagnostic only (QA), ~1 s.
namespace BRBenchGcRefs
{
struct FCounter final : public FReferenceCollector
{
	int64 N = 0;
	// references reported through UGCObjectReferencer (all FGCObjects: processed in ONE piece by GC, not time-sliced), per FGCObject
	TMap<FGCObject*, int64>* PerGc = nullptr;
	virtual void HandleObjectReference(UObject*& InObject, const UObject* InReferencingObject, const FProperty* InReferencingProperty) override
	{
		++N;
		if (PerGc && FGCObject::GGCObjectReferencer)
		{
			if (FGCObject* G = FGCObject::GGCObjectReferencer->GetCurrentlySerializingObject())
			{
				PerGc->FindOrAdd(G) += 1;
			}
		}
	}
	virtual bool IsIgnoringArchetypeRef() const override { return false; }
	virtual bool IsIgnoringTransient() const override { return false; }
};

static void Run(const TArray<FString>& Args)
{
	const int32 TopN = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 100) : 25;
	const double T0 = FPlatformTime::Seconds();
	TArray<TPair<int64, TWeakObjectPtr<UObject>>> Top;
	TMap<FName, TPair<int64, int32>> PerClass;
	TMap<FGCObject*, int64> PerGc;
	int64 Total = 0;
	int32 Objects = 0;
	for (FThreadSafeObjectIterator It; It; ++It)
	{
		UObject* O = *It;
		if (!O || O->HasAnyFlags(RF_ClassDefaultObject) || O->IsA<UClass>())
		{
			continue;
		}
		FCounter C;
		if (O == FGCObject::GGCObjectReferencer)
		{
			C.PerGc = &PerGc;
		}
		C.AddPropertyReferences(O->GetClass(), O, O);
		O->CallAddReferencedObjects(C);
		Total += C.N;
		++Objects;
		TPair<int64, int32>& Pc = PerClass.FindOrAdd(O->GetClass()->GetFName());
		Pc.Key += C.N;
		Pc.Value += 1;
		if (Top.Num() < TopN || C.N > Top.Last().Key)
		{
			Top.Add(TPair<int64, TWeakObjectPtr<UObject>>(C.N, O));
			Top.Sort([](const TPair<int64, TWeakObjectPtr<UObject>>& A, const TPair<int64, TWeakObjectPtr<UObject>>& B) { return A.Key > B.Key; });
			if (Top.Num() > TopN)
			{
				Top.Pop();
			}
		}
	}
	UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH gcrefs: %lld references from %d objects (%.0f ms)"), Total, Objects, (FPlatformTime::Seconds() - T0) * 1000.0);
	for (const TPair<int64, TWeakObjectPtr<UObject>>& P : Top)
	{
		const UObject* O = P.Value.Get();
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH gcrefs obj %lld %s %s"), P.Key, O ? *O->GetClass()->GetName() : TEXT("?"), O ? *O->GetPathName() : TEXT("?"));
	}
	PerGc.ValueSort([](const int64 A, const int64 B) { return A > B; });
	int32 G = 0;
	for (const TPair<FGCObject*, int64>& P : PerGc)
	{
		if (G++ >= TopN)
		{
			break;
		}
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH gcrefs fgcobject %lld %s"), P.Value, P.Key ? *P.Key->GetReferencerName() : TEXT("?"));
	}
	PerClass.ValueSort([](const TPair<int64, int32>& A, const TPair<int64, int32>& B) { return A.Key > B.Key; });
	int32 K = 0;
	for (const TPair<FName, TPair<int64, int32>>& P : PerClass)
	{
		if (K++ >= TopN)
		{
			break;
		}
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH gcrefs class %lld %s (%d objects)"), P.Value.Key, *P.Key.ToString(), P.Value.Value);
	}
}

static FAutoConsoleCommand GCmd(TEXT("br.bench.gcrefs"), TEXT("QA: log the UObjects / classes with the most object references (GC reachability cost)"),
                                FConsoleCommandWithArgsDelegate::CreateStatic(&Run));
} // namespace BRBenchGcRefs

namespace BRBenchW3
{
/** Sustained-fire gun mix (deterministic by round index): 60 % 5.56, 20 % .308, 15 % 9 mm, 5 % .50 BMG. */
const TCHAR* GunMix(int32 I)
{
	static const TCHAR* M[20] = {TEXT("ar15"), TEXT("ar15"), TEXT("m700"), TEXT("ar15"), TEXT("p17"), TEXT("ar15"), TEXT("ar15"), TEXT("m700"), TEXT("ar15"), TEXT("p17"),
	                             TEXT("ar15"), TEXT("ar15"), TEXT("m700"), TEXT("ar15"), TEXT("m82"), TEXT("ar15"), TEXT("p17"), TEXT("m700"), TEXT("ar15"), TEXT("ar15")};
	return M[((I % 20) + 20) % 20];
}

FString Jq(const FString& S)
{
	return S.Replace(TEXT("\\"), TEXT("/")).Replace(TEXT("\""), TEXT("'"));
}

int32 TrisOf(const UPrimitiveComponent* C)
{
	if (const UDynamicMeshComponent* D = Cast<UDynamicMeshComponent>(C))
	{
		return D->GetMesh() ? D->GetMesh()->TriangleCount() : 0;
	}
	if (const UStaticMeshComponent* S = Cast<UStaticMeshComponent>(C))
	{
		const UStaticMesh* M = S->GetStaticMesh();
		const FStaticMeshRenderData* RD = M ? M->GetRenderData() : nullptr;
		return RD && RD->LODResources.Num() > 0 ? RD->LODResources[0].GetNumTriangles() : 0;
	}
	return 0;
}

/** Rendered piece? BOOM's piece bodies are shape components (box / sphere: bHiddenInGame, so IsVisible() is false in a game
 *  world) whose rendered mesh is an attached child: they count as shown while their visible flag is set. */
inline bool Shown(const UPrimitiveComponent* C)
{
	if (!C)
	{
		return false;
	}
	if (C->IsVisible())
	{
		return true;
	}
	const AActor* A = C->GetOwner();
	return A && A->ActorHasTag(TEXT("BRBoomDebris")) && C->GetVisibleFlag();
}

/** IsFragment exists from wave 3 on; the frozen wave-2 baseline build (same harness) has only IsOwnComponent. */
template <typename TSub>
bool IsPiece(const TSub* D, const UPrimitiveComponent* C)
{
	if (!D || !C)
	{
		return false;
	}
	if constexpr (requires { D->IsFragment(C); })
	{
		return D->IsOwnComponent(C) || D->IsFragment(C);
	}
	else
	{
		return D->IsOwnComponent(C);
	}
}

/** CORE's piece table (GetPieces: depth / radius / promoteCm per live piece) when the build has it (not the wave-2 base). */
struct FCoreInfo
{
	int32 Depth = -1;
	float R = -1.0f, Promote = -1.0f;
};
template <typename TSub>
void CorePieceMap(const TSub* D, TMap<const UPrimitiveComponent*, FCoreInfo>& Out)
{
	Out.Reset();
	if constexpr (requires(TArray<typename TSub::FPieceInfo>& A) { D->GetPieces(A); })
	{
		if (D)
		{
			TArray<typename TSub::FPieceInfo> A;
			D->GetPieces(A);
			for (const auto& I : A)
			{
				FCoreInfo Ci;
				Ci.Depth = I.Depth;
				Ci.R = I.RadiusCm;
				Ci.Promote = I.PromoteCm;
				Out.Add(I.Comp, Ci);
			}
		}
	}
}
template <typename TSub>
int32 CoreAwake(const TSub* D)
{
	if constexpr (requires { D->AwakeBodies(); })
	{
		return D ? D->AwakeBodies() : -1;
	}
	else
	{
		return -1;
	}
}

/** Follows CORE's OnFragmentReplaced (promotion of a latent body, hibernation swaps, dust) when the build has it. */
template <typename TSub, typename TObj, typename TFn>
bool BindReplaced(TSub* D, TObj* Owner, TFn&& Fn)
{
	if constexpr (requires { D->OnFragmentReplaced.AddWeakLambda(Owner, Fn); })
	{
		if (D)
		{
			D->OnFragmentReplaced.AddWeakLambda(Owner, Fn);
			return true;
		}
	}
	return false;
}

FString CompName(const UPrimitiveComponent* C)
{
	if (!C)
	{
		return TEXT("-");
	}
	return FString::Printf(TEXT("%s.%s"), C->GetOwner() ? *C->GetOwner()->GetName() : TEXT("?"), *C->GetName());
}
}

// ─── per-frame scene sample (called from OnBenchEndFrame: its time counts as harness time) ──────────────────────────
void UBRDestructionTestSubsystem::BenchSampleScene(FBenchFrame& Fr)
{
	UWorld* W = GetWorld();
	Fr.GpuMs = static_cast<float>(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0)));
	if (const UBRPerfGovernor* G = UBRPerfGovernor::Get(W))
	{
		Fr.GLvl = static_cast<int8>(G->GetGpuLevel());
		Fr.CLvl = static_cast<int8>(G->GetCpuLevel());
		Fr.BudgetPct = static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(G->GetBudgetScale() * 100.f), 0, 255));
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - BenchSceneT >= 0.5)
	{
		BenchSceneT = Now;
		const UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>();
		int32 Pieces = 0, Awake = 0;
		for (TObjectIterator<UDynamicMeshComponent> It; It; ++It)
		{
			UDynamicMeshComponent* C = *It;
			if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->IsVisible())
			{
				continue;
			}
			if (BRBenchW3::IsPiece(D, C))
			{
				++Pieces;
				if (C->IsSimulatingPhysics() && C->RigidBodyIsAwake())
				{
					++Awake;
				}
			}
		}
		BenchLastPieces = Pieces;
		const int32 CoreAw = BRBenchW3::CoreAwake(D);
		BenchLastAwake = CoreAw >= 0 ? CoreAw : Awake;
		BenchLastMem = static_cast<int32>(FPlatformMemory::GetStats().UsedPhysical / (1024ull * 1024ull));
		if (D && Now - BenchStatsT >= 5.0)
		{
			BenchStatsT = Now;
			BenchStatsLog.Add(FString::Printf(TEXT("%.1f %s"), W->GetTimeSeconds(), *D->StatsString().Replace(TEXT("\n"), TEXT(" | "))));
		}
	}
	Fr.Pieces = BenchLastPieces;
	Fr.Awake = BenchLastAwake;
	Fr.MemMb = BenchLastMem;
}

// ─── pieces ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::BenchCollectPieces(const FVector& Center, float RadiusCm, int32 Ci, TArray<FBenchPiece>& Out, bool bHosts) const
{
	Out.Reset();
	UWorld* W = GetWorld();
	const UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>();
	TArray<FOverlapResult> Ov;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBenchPieces), false);
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	W->OverlapMultiByObjectType(Ov, Center, FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeSphere(RadiusCm), Q);
	TSet<const UPrimitiveComponent*> Seen;
	const FBenchCase* Cs = BenchCases.IsValidIndex(Ci) ? &BenchCases[Ci] : nullptr;
	TMap<const UPrimitiveComponent*, BRBenchW3::FCoreInfo> Core;
	BRBenchW3::CorePieceMap(D, Core);
	for (const FOverlapResult& O : Ov)
	{
		UPrimitiveComponent* C = O.GetComponent();
		if (!C || Seen.Contains(C) || !C->IsRegistered() || !BRBenchW3::Shown(C))
		{
			continue;
		}
		Seen.Add(C);
		const AActor* A = C->GetOwner();
		if (A && A->IsA<ALandscapeProxy>())
		{
			continue;
		}
		bool bCase = false;
		if (Cs)
		{
			for (const TWeakObjectPtr<AActor>& Ca : Cs->Actors)
			{
				bCase |= A && Ca.Get() == A;
			}
		}
		const bool bOwn = BRBenchW3::IsPiece(D, C);
		const bool bSim = C->IsSimulatingPhysics();
		if (!bOwn && !bCase && !bSim)
		{
			continue;   // level geometry
		}
		if (!bOwn && !bCase && A && (A->ActorHasTag(TEXT("BRMelon")) || A->ActorHasTag(TEXT("BRExplosive")) || A->IsA<APawn>()))
		{
			continue;   // intact layout targets nearby (another melon / charge), the player: not pieces of this case
		}
		const FBox B = C->Bounds.GetBox();
		if (!B.IsValid || B.GetExtent().GetMax() > 400.0)
		{
			continue;   // big level things (a converted wall), not a piece
		}
		FBenchPiece P;
		P.C = C;
		P.Box = B;
		P.R = C->Bounds.SphereRadius;
		P.Ext = static_cast<float>(B.GetExtent().GetMax());
		P.Vol = static_cast<float>(B.GetVolume());
		P.Tris = BRBenchW3::TrisOf(C);
		P.bSim = bSim;
		if (const BRBenchW3::FCoreInfo* Ci2 = Core.Find(C))
		{
			P.Depth = Ci2->Depth;
		}
		const ECollisionEnabled::Type Ce = C->GetCollisionEnabled();
		P.bHittable = (Ce == ECollisionEnabled::QueryOnly || Ce == ECollisionEnabled::QueryAndPhysics || Ce == ECollisionEnabled::QueryAndProbe) &&
		              C->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block;
		Out.Add(P);
	}
	// simulating bodies WITHOUT query collision are invisible to the overlap above (and to bullets): find them on the debris
	// hosts (BOOM's BRBoomDebris / BRNoDestruct actors, CORE's piece owners) so they count as unhittable
	for (TActorIterator<AActor> It(W); It && bHosts; ++It)
	{
		const AActor* A = *It;
		if (!A || !(A->ActorHasTag(TEXT("BRBoomDebris")) || A->ActorHasTag(TEXT("BRNoDestruct"))))
		{
			continue;
		}
		TInlineComponentArray<UPrimitiveComponent*> Prims(A);
		for (UPrimitiveComponent* C : Prims)
		{
			if (!C || Seen.Contains(C) || !C->IsRegistered() || !BRBenchW3::Shown(C) || !C->IsSimulatingPhysics() ||
			    FVector::DistSquared(C->Bounds.Origin, Center) > FMath::Square(RadiusCm))
			{
				continue;
			}
			Seen.Add(C);
			FBenchPiece P;
			P.C = C;
			P.Box = C->Bounds.GetBox();
			P.R = C->Bounds.SphereRadius;
			P.Ext = static_cast<float>(P.Box.GetExtent().GetMax());
			P.Vol = static_cast<float>(P.Box.GetVolume());
			P.Tris = BRBenchW3::TrisOf(C);
			P.bSim = true;
			const ECollisionEnabled::Type Ce = C->GetCollisionEnabled();
			P.bHittable = (Ce == ECollisionEnabled::QueryOnly || Ce == ECollisionEnabled::QueryAndPhysics || Ce == ECollisionEnabled::QueryAndProbe) &&
			              C->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block;
			Out.Add(P);
		}
	}
	// pieces that fell THROUGH the ground (small fast bodies tunnelling the landscape heightfield): not targets, counted
	if (Cs && !Cs->Spot.IsZero())
	{
		for (FBenchPiece& P : Out)
		{
			P.bUnder = P.bSim && P.Box.Max.Z < Cs->Spot.Z - 30.0;
			P.bHittable &= !P.bUnder;
		}
	}
	Out.Sort([](const FBenchPiece& X, const FBenchPiece& Y) { return X.Vol > Y.Vol; });
}

bool UBRDestructionTestSubsystem::BenchLineReaches(const UPrimitiveComponent* Pc, const FVector& M, const FVector& G) const
{
	// A shot from M at G reaches the piece only if (1) the first hull hit along the line is this piece, (2) for CORE's pieces the
	// bullet's own refinement on the REAL mesh (QueryBulletHit, as UBRShotSubsystem::TraceSolid does) meets the mesh, and (3)
	// nothing else - ground, the dug crater patch (BRTerrainPatches), other debris - lies between the muzzle and that mesh point.
	// (CORE r4: most failed recursion generations were shots stopped by Landscape / BRTerrainPatches_0 in front of pieces lying
	// in a crater: the hull showed above the patch while the aimed mesh point was behind or under it.)
	UWorld* W = GetWorld();
	if (!W || !Pc)
	{
		return false;
	}
	const FVector Dir = (G - M).GetSafeNormal();
	const FVector End = G + Dir * 60.0;
	FHitResult H;
	if (!TraceTo(M, End, H) || H.GetComponent() != Pc)
	{
		return false;
	}
	FVector MeshHit = FVector(H.ImpactPoint);
	const UBRDestructionSubsystem* Dest = W->GetSubsystem<UBRDestructionSubsystem>();
	if (Dest && Dest->IsOwnComponent(Pc))
	{
		FHitResult Q;
		if (!Dest->QueryBulletHit(H, M, End, Q))
		{
			return false;   // the line crosses the hull but misses the real mesh: the bullet would fly on past it
		}
		MeshHit = FVector(Q.ImpactPoint);
	}
	// everything except the piece (and its attached render mesh) between the muzzle and the mesh point blocks the shot
	FCollisionQueryParams Qp(SCENE_QUERY_STAT(BRBenchLos), true);
	if (const APlayerController* Pl = W->GetFirstPlayerController())
	{
		Qp.AddIgnoredActor(Pl->GetPawn());
	}
	for (const TObjectPtr<AActor>& A : Spawned)
	{
		Qp.AddIgnoredActor(A);
	}
	Qp.AddIgnoredComponent(Pc);
	for (const USceneComponent* Ch : Pc->GetAttachChildren())
	{
		if (const UPrimitiveComponent* Cp = Cast<UPrimitiveComponent>(Ch))
		{
			Qp.AddIgnoredComponent(Cp);
		}
	}
	const double Len = FVector::Dist(M, MeshHit);
	if (Len < 2.0)
	{
		return true;
	}
	FHitResult B;
	return !W->LineTraceSingleByChannel(B, M, M + Dir * (Len - 1.0), ECC_Visibility, Qp);
}

bool UBRDestructionTestSubsystem::BenchAimPiece(const FBenchPiece& P, const FVector& Hint, FVector& OutMuzzle, FVector& OutAim) const
{
	// The bullet path refines hits on our pieces against the REAL mesh (CORE QueryBulletHit), not the collision hull / box, so
	// aim at points ON the mesh (centroids of triangles facing the muzzle, nearest the piece centre first), from a few muzzle
	// positions (6 m flat .. 2.5 m at 60 deg: pieces lie on the ground); a clear line = the hull trace reaches this piece.
	const UPrimitiveComponent* Pc = P.C.Get();
	const FVector Ctr = P.Box.GetCenter();
	FVector Base = Hint.IsNearlyZero() ? FVector(BenchEye - Ctr) : Hint;
	Base = Base.GetSafeNormal2D();
	if (Base.IsNearlyZero())
	{
		Base = FVector::ForwardVector;
	}
	OutMuzzle = Ctr + Base * 600.0 + FVector(0, 0, 220.0);
	OutAim = Ctr;
	if (!Pc)
	{
		return false;
	}
	const UDynamicMeshComponent* Dm = Cast<UDynamicMeshComponent>(Pc);
	// BOOM's latent pieces: a box / sphere body carrying the rendered mesh as an attached child (melon shells: a dynamic
	// mesh). Aim at that mesh - the body box of a curved shell is mostly hollow and CORE tests the real mesh.
	if (!Dm && Pc->GetOwner() && Pc->GetOwner()->ActorHasTag(TEXT("BRBoomDebris")))
	{
		for (const USceneComponent* Ch : Pc->GetAttachChildren())
		{
			if (const UDynamicMeshComponent* Cd = Cast<UDynamicMeshComponent>(Ch))
			{
				Dm = Cd;
				break;
			}
		}
	}
	const UE::Geometry::FDynamicMesh3* Mesh = Dm ? Dm->GetMesh() : nullptr;
	const FTransform Xf = Dm ? Dm->GetComponentTransform() : Pc->GetComponentTransform();
	struct FPos { float D; float H; };
	static const FPos Positions[] = {{600.f, 220.f}, {400.f, 400.f}, {250.f, 430.f}, {600.f, 120.f}, {600.f, 60.f}};
	for (const FPos& Ps : Positions)
	{
		for (const float Yaw : {0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f})
		{
			const FVector Dir2 = FRotator(0.0f, Base.Rotation().Yaw + Yaw, 0.0f).Vector();
			const FVector M = Ctr + Dir2 * Ps.D + FVector(0, 0, Ps.H);
			TArray<FVector, TInlineAllocator<8>> Goals;
			if (Mesh && Mesh->TriangleCount() > 0)
			{
				// up to 4 facing triangles nearest the centre (sampled: big meshes are strided)
				const FVector Lm = Xf.InverseTransformPosition(M);
				const FVector Lc = Xf.InverseTransformPosition(Ctr);
				TArray<TPair<double, FVector>, TInlineAllocator<16>> Best;
				const int32 Stride = FMath::Max(1, Mesh->MaxTriangleID() / 3000);
				for (int32 T = 0; T < Mesh->MaxTriangleID(); T += Stride)
				{
					if (!Mesh->IsTriangle(T))
					{
						continue;
					}
					FVector3d A, B, Cc;
					Mesh->GetTriVertices(T, A, B, Cc);
					const FVector3d N = (B - A).Cross(Cc - A);
					const FVector3d G = (A + B + Cc) / 3.0;
					const double Area2 = N.SquaredLength();   // (2 x area)^2
					const FVector3d ToM = (FVector3d(Lm) - G).GetSafeNormal();
					// across the line of fire (not hole walls / grazing faces; either winding - UE's GetTriNormal is (C-A)x(B-A)) and
					// not a sliver (>= ~0.5 cm2): a bullet aimed at its centroid crosses solid surface
					if (Area2 < 1.0 || FMath::Abs(N.Dot(ToM)) <= 0.5 * FMath::Sqrt(Area2))
					{
						continue;
					}
					const double D2 = FVector3d::DistSquared(G, FVector3d(Lc));
					if (Best.Num() < 4 || D2 < Best.Last().Key)
					{
						Best.Add(TPair<double, FVector>(D2, FVector(G)));
						Best.Sort([](const TPair<double, FVector>& X, const TPair<double, FVector>& Y) { return X.Key < Y.Key; });
						if (Best.Num() > 4)
						{
							Best.Pop();
						}
					}
				}
				for (const TPair<double, FVector>& Bp : Best)
				{
					Goals.Add(Xf.TransformPosition(Bp.Value));
				}
			}
			Goals.Add(Ctr);
			for (const FVector& G : Goals)
			{
				if (BenchLineReaches(Pc, M, G))
				{
					OutMuzzle = M;
					OutAim = G;   // the mesh point (the hull hit is only the line-of-sight check)
					return true;
				}
			}
		}
	}
	return false;
}

FVector UBRDestructionTestSubsystem::BenchW3Spot(float RadiusCm) const
{
	UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBenchSpot), false);
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	const FVector D2 = (BenchEye - BenchSpot).GetSafeNormal2D();
	for (const float Ring : {0.0f, 300.0f, 600.0f, 900.0f})
	{
		for (const float Ang : {0.0f, 90.0f, -90.0f, 45.0f, -45.0f, 135.0f, -135.0f, 180.0f})
		{
			if (Ring == 0.0f && Ang != 0.0f)
			{
				continue;
			}
			FVector P = BenchSpot + FRotator(0.0f, D2.Rotation().Yaw + Ang, 0.0f).Vector() * Ring;
			FHitResult G;
			if (!TraceTo(P + FVector(0, 0, 300.0), P - FVector(0, 0, 600.0), G) || !G.GetActor() || !G.GetActor()->IsA<ALandscapeProxy>())
			{
				continue;   // not bare landscape (a prop / water / a patch)
			}
			P = G.ImpactPoint;
			if (FMath::Abs(P.Z - BenchSpot.Z) > 150.0)
			{
				continue;
			}
			TArray<FOverlapResult> Ov;
			W->OverlapMultiByObjectType(Ov, P + FVector(0, 0, RadiusCm * 0.5), FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects),
			                            FCollisionShape::MakeSphere(RadiusCm), Q);
			bool bClear = true;
			for (const FOverlapResult& O : Ov)
			{
				const UPrimitiveComponent* C = O.GetComponent();
				const AActor* A = C ? C->GetOwner() : nullptr;
				if (!C || (A && A->IsA<ALandscapeProxy>()) || C->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block)
				{
					continue;   // ground, grass / leaves (pass-through)
				}
				if (C->IsSimulatingPhysics() || C->Bounds.GetBox().Max.Z > P.Z + 25.0)
				{
					bClear = false;
					break;
				}
			}
			if (bClear)
			{
				return P;
			}
		}
	}
	return BenchSpot;
}

bool UBRDestructionTestSubsystem::BenchW3Camera(const FBox& Box, const FVector& Away, float Dist, FVector& OutPos, FRotator& OutRot) const
{
	const FVector Ctr = Box.GetCenter();
	const FVector A = Away.GetSafeNormal2D().IsNearlyZero() ? FVector::ForwardVector : Away.GetSafeNormal2D();
	for (const float Up : {0.35f, 0.7f, 1.2f})
	{
		for (const float Yaw : {0.0f, 40.0f, -40.0f, 90.0f, -90.0f, 150.0f, -150.0f})
		{
			const FVector P = Ctr + FRotator(0.0f, A.Rotation().Yaw + Yaw, 0.0f).Vector() * Dist + FVector(0, 0, Dist * Up);
			FHitResult H;
			const bool bHit = TraceTo(P, Ctr, H);
			if (!bHit || Box.ExpandBy(10.0).IsInside(H.ImpactPoint))
			{
				// also not inside the ground: the point below the camera is lower than the camera
				FHitResult G;
				if (!TraceTo(P + FVector(0, 0, 400.0), P - FVector(0, 0, 20.0), G) || G.ImpactPoint.Z < P.Z - 5.0)
				{
					OutPos = P;
					OutRot = (Ctr - P).Rotation();
					return true;
				}
			}
		}
	}
	OutPos = Ctr + A * Dist + FVector(0, 0, Dist);
	OutRot = (Ctr - OutPos).Rotation();
	return false;
}

void UBRDestructionTestSubsystem::BenchW3CaseRes(int32 Ci, const FString& K, const FString& V)
{
	if (!BenchCases.IsValidIndex(Ci))
	{
		return;
	}
	for (TPair<FString, FString>& P : BenchCases[Ci].Res)
	{
		if (P.Key == K)
		{
			P.Value = V;
			return;
		}
	}
	BenchCases[Ci].Res.Add(TPair<FString, FString>(K, V));
}

int32 UBRDestructionTestSubsystem::BenchCountVisibleStatics(int32& OutIsmInstances, TMap<FString, int32>* OutPer) const
{
	// restore check: visible static mesh components with collision, and ISM instances with a non-zero scale (destruction
	// hides an instance by zero-scaling it or removes it), in our world
	UWorld* W = GetWorld();
	int32 N = 0;
	OutIsmInstances = 0;
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		const UStaticMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->GetStaticMesh())
		{
			continue;
		}
		if (const UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(C))
		{
			if (!I->IsVisible())
			{
				continue;
			}
			const int32 Num = I->GetInstanceCount();
			int32 Vis = 0;
			for (int32 K = 0; K < Num; ++K)
			{
				FTransform Xf;
				if (I->GetInstanceTransform(K, Xf, false) && !Xf.GetScale3D().IsNearlyZero(1e-3))
				{
					++Vis;
				}
			}
			OutIsmInstances += Vis;
			if (OutPer)
			{
				OutPer->FindOrAdd(FString::Printf(TEXT("%s.%s(%s)"), I->GetOwner() ? *I->GetOwner()->GetName() : TEXT("?"), *I->GetName(), *I->GetStaticMesh()->GetName())) += Vis;
			}
			continue;
		}
		if (C->IsVisible() && C->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
		{
			++N;
		}
	}
	return N;
}

// ─── command executor (wave-3 ops) ──────────────────────────────────────────────────────────────────────────────────
bool UBRDestructionTestSubsystem::BenchW3Exec(const FBenchCmd& C)
{
	UWorld* W = GetWorld();
	FBenchCase* Cs = BenchCases.IsValidIndex(BenchCur) ? &BenchCases[BenchCur] : nullptr;
	UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>();
	if (C.Op == TEXT("perf"))
	{
		UBRPerfGovernor* G = UBRPerfGovernor::Get(W);
		if (!G)
		{
			return true;
		}
		if (C.S1 == TEXT("auto"))
		{
			G->SetMaxLevel(FMath::RoundToInt(C.F));   // the run's level caps the ladder (a Medium run measures Medium + budget steps)
			G->Force(0);
			G->SetEnabled(true);
		}
		else if (C.S1 == TEXT("force"))
		{
			G->SetMaxLevel(0);
			G->Force(FMath::RoundToInt(C.F));
		}
		else if (C.S1 == TEXT("budget"))
		{
			G->ForceBudget(C.F);
		}
		else if (C.S1 == TEXT("off"))
		{
			G->SetEnabled(false);
		}
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH perf %s %.2f -> %s"), *C.S1, C.F, *G->ShortStatus());
		if (Cs)
		{
			BenchW3CaseRes(BenchCur, TEXT("perf_") + C.S1, FString::Printf(TEXT("%.2f"), C.F));
			BenchW3CaseRes(BenchCur, FString::Printf(TEXT("exec_%llu"), GFrameCounter), FString::Printf(TEXT("perf %s %.0f"), *C.S1, C.F));
		}
		BenchMarkHarness(3);
		return true;
	}
	if (C.Op == TEXT("exec"))
	{
		// a console command at a known frame (scalability-change hitch test, csvprofile start / stop)
		if (APlayerController* Pc = W->GetFirstPlayerController())
		{
			Pc->ConsoleCommand(C.S1, false);
		}
		else if (GEngine)
		{
			GEngine->Exec(W, *C.S1);
		}
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH exec '%s' frame %llu"), *C.S1, GFrameCounter);
		if (Cs)
		{
			BenchW3CaseRes(BenchCur, FString::Printf(TEXT("exec_%llu"), GFrameCounter), C.S1);
		}
		return true;
	}
	if (C.Op == TEXT("firepiece") && Cs)
	{
		// recursion, "deepest first": the largest hittable piece the PREVIOUS shot created (its child: piece of a piece of ...),
		// else the largest simulating fragment >= frag.promoteCm, else the largest piece; a clear line from 6 m is required
		// (up to 6 candidates per rule tried in size order)
		// a shot that did not reach its piece (scan outcome "unchanged": no split / change / dust of the aimed piece - e.g. the
		// bullet stopped in the crater patch in front of it) does not count as a generation: the next shot gets the same
		// generation number (max 2 retries)
		{
			const FShotLog* Prev = nullptr;
			for (int32 I = Shots.Num() - 1; I >= 0; --I)
			{
				if (Shots[I].Case == BenchCur && Shots[I].Gen >= 0)
				{
					Prev = &Shots[I];
					break;
				}
			}
			if (Prev && (Prev->PieceOutcome == TEXT("unchanged") || Prev->PieceOutcome == TEXT("miss")) && Cs->Retries < 2)
			{
				++Cs->Retries;
				Cs->Gen = Prev->Gen;
				UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH firepiece %s: shot #%d did not reach its piece -> generation %d again (retry %d)"), *C.S2, Prev->ShotN, Prev->Gen,
				       Cs->Retries);
			}
			else
			{
				Cs->Retries = 0;
			}
		}
		TArray<FBenchPiece> Ps;
		BenchCollectPieces(Cs->Spot, 600.0f, BenchCur, Ps);
		// simulating pieces that bullets cannot hit although they are at least frag.promoteCm (else 4 cm) in radius: terminal
		// debris (definition of done); smaller ones may legitimately skip ECC_Visibility (CORE: min(4, 0.5 promoteCm))
		const FBRMaterialDef* Md = BRData::FindMaterial(FName(*Cs->MatId));
		const double Promote = Md ? Md->Num(TEXT("frag.promoteCm"), -1.0) : -1.0;
		const float UnhitR = Promote > 0.0 ? static_cast<float>(Promote) : 4.0f;
		const float BigR = Promote > 0.0 ? static_cast<float>(Promote) : 2.0f;
		int32 Unhit = 0, Under = 0;
		FString UnhitNames;
		for (const FBenchPiece& P : Ps)
		{
			Under += P.bUnder ? 1 : 0;
			if (!P.bHittable && !P.bUnder && P.bSim && P.R >= UnhitR)
			{
				++Unhit;
				// name + why: collision mode and the ECC_Visibility response (CORE: blocking threshold min(4, 0.5 promoteCm))
				const UPrimitiveComponent* Uc = P.C.Get();
				if (Uc && UnhitNames.Len() < 600)
				{
					UnhitNames += FString::Printf(TEXT("%s%s r %.1f coll %d vis %d"), UnhitNames.IsEmpty() ? TEXT("") : TEXT("; "), *BRBenchW3::CompName(Uc), P.R,
					                              static_cast<int32>(Uc->GetCollisionEnabled()), static_cast<int32>(Uc->GetCollisionResponseToChannel(ECC_Visibility)));
				}
			}
		}
		if (!UnhitNames.IsEmpty())
		{
			UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH unhittable (%s gen %d): %s"), *Cs->Name, Cs->Gen, *UnhitNames);
			BenchW3CaseRes(BenchCur, FString::Printf(TEXT("unhittable_g%d"), Cs->Gen), UnhitNames);
		}
		const FBenchPiece* Pick = nullptr;
		FVector M = FVector::ZeroVector, Aim = FVector::ZeroVector;
		bool bClear = false;
		FString Rule;
		// pieces still flying / rolling move between the aim and the impact (1-2 frames): the first pass takes only pieces at rest
		// (< 30 cm/s), the second any; the aim leads a moving piece by its velocity
		bool bRestOnly = true;
		auto Speed = [](const FBenchPiece& P)
		{
			const UPrimitiveComponent* Pc = P.C.Get();
			return Pc && Pc->IsSimulatingPhysics() ? Pc->GetPhysicsLinearVelocity().Size() : 0.0;
		};
		auto TryRule = [&](const TCHAR* Name, TFunctionRef<bool(const FBenchPiece&)> Ok)
		{
			int32 Tried = 0;
			for (int32 I = 0; I < Ps.Num() && Tried < 6 && !bClear; ++I)
			{
				if (!Ps[I].bHittable || !Ok(Ps[I]) || (bRestOnly && Speed(Ps[I]) > 30.0))
				{
					continue;
				}
				++Tried;
				FVector Mi, Ai;
				bClear = BenchAimPiece(Ps[I], C.A, Mi, Ai);
				if (bClear || !Pick)
				{
					Pick = &Ps[I];   // a clear line to a smaller piece wins over a blocked bigger one; none clear: the biggest
					M = Mi;
					Aim = Ai;
					Rule = Name;
				}
			}
		};
		int32 MaxDepth = -1;
		for (const FBenchPiece& P : Ps)
		{
			MaxDepth = (P.bHittable && P.R >= BigR) ? FMath::Max(MaxDepth, P.Depth) : MaxDepth;
		}
		// each rule: pieces at rest first, then moving ones (led) - before falling back to a shallower generation / looser rule
		auto TryRule2 = [&](const TCHAR* Name, TFunctionRef<bool(const FBenchPiece&)> Ok)
		{
			bRestOnly = true;
			TryRule(Name, Ok);
			if (!bClear)
			{
				bRestOnly = false;
				TryRule(Name, Ok);
			}
		};
		if (Cs->Gen > 0 && MaxDepth >= 1)
		{
			// CORE's depths known: the biggest piece of the deepest generation (then one level up, ...)
			for (int32 Dd = MaxDepth; Dd >= 1 && !bClear; --Dd)
			{
				TryRule2(TEXT("deepest"), [&, Dd](const FBenchPiece& P) { return P.Depth == Dd && P.R >= BigR; });
			}
		}
		if (Cs->Gen > 0 && !bClear)
		{
			TryRule2(TEXT("child"), [&](const FBenchPiece& P) { return !Cs->Known.Contains(FObjectKey(P.C.Get())) && P.R >= BigR; });
			if (!bClear)
			{
				TryRule2(TEXT("fragment"), [&](const FBenchPiece& P) { return P.bSim && P.R >= BigR; });
			}
		}
		if (!bClear)
		{
			TryRule2(TEXT("largest"), [](const FBenchPiece&) { return true; });
		}
		Cs->Known.Reset();
		for (const FBenchPiece& P : Ps)
		{
			Cs->Known.Add(FObjectKey(P.C.Get()));
		}
		if (!Pick)
		{
			UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH firepiece %s: no hittable piece (%d candidates, %d unhittable simulating)"), *C.S2, Ps.Num(), Unhit);
			BenchW3CaseRes(BenchCur, FString::Printf(TEXT("gen%d"), Cs->Gen), FString::Printf(TEXT("no hittable piece (%d unhittable)"), Unhit));
			return true;
		}
		// camera on the piece (side view, 1.2-3 m)
		const FVector Ctr = Pick->Box.GetCenter();
		const FVector Side = FRotator(0.0f, (M - Ctr).GetSafeNormal2D().Rotation().Yaw + 70.0f, 0.0f).Vector();
		FVector CamP;
		FRotator CamR;
		BenchW3Camera(Pick->Box, Side, FMath::Clamp(Pick->R * 7.0f, 150.0f, 350.0f), CamP, CamR);
		SetCamera(CamP, CamR, 50.0f);
		BenchMarkHarness(2);
		if (const UPrimitiveComponent* Pp = Pick->C.Get(); Pp && Pp->IsSimulatingPhysics())
		{
			const FVector V = Pp->GetPhysicsLinearVelocity();
			const double Mv = C.S1 == TEXT("p17") ? 360.0 : C.S1 == TEXT("ar15") ? 990.0 : C.S1 == TEXT("m700") ? 790.0 : 860.0;   // m/s
			const double Lead = FVector::Dist(M, Aim) / 100.0 / Mv + 1.0 / 60.0;
			M += V * Lead;
			Aim += V * Lead;
		}
		const int32 Si = BenchFireRaw(C.S1, M, Aim, C.S2, C.S3);
		if (Shots.IsValidIndex(Si))
		{
			FShotLog& S = Shots[Si];
			S.Gen = Cs->Gen++;
			S.PieceComp = Pick->C;
			S.PieceKey = FObjectKey(Pick->C.Get());
			S.PieceName = BRBenchW3::CompName(Pick->C.Get());
			if (const UBRDestructionSubsystem* Dd = GetWorld()->GetSubsystem<UBRDestructionSubsystem>(); Dd && Pick->C.IsValid() && Dd->IsOwnComponent(Pick->C.Get()))
			{
				S.PieceDesc = Dd->DescribeComponent(Pick->C.Get());
			}
			S.PieceR = Pick->R;
			S.PieceExt = Pick->Ext;
			S.PieceVolCm3 = Pick->Vol;
			S.PieceTris = Pick->Tris;
			S.bPieceSim = Pick->bSim;
			S.PieceDepth = Pick->Depth;
			S.PiecesBefore = Ps.Num();
			S.Unhittable = Unhit;
			S.Under = Under;
			S.PreTrace += FString::Printf(TEXT(" rule:%s%s"), *Rule, bClear ? TEXT("") : TEXT(" (no clear line)"));
			UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH firepiece #%d gen %d %s at %s r %.1f ext %.1f cm tris %d sim %d | pieces %d unhittable %d under-ground %d | rule %s clear %d"),
			       S.ShotN, S.Gen, *C.S1, *S.PieceName, S.PieceR, S.PieceExt, S.PieceTris, S.bPieceSim ? 1 : 0, S.PiecesBefore, Unhit, Under, *Rule, bClear ? 1 : 0);
		}
		return true;
	}
	if (C.Op == TEXT("scan") && Cs)
	{
		// result of the case's last recursion shot: the piece is gone (pulverized / replaced by a promoted piece), changed,
		// or unchanged; pieces in the area after it
		FShotLog* Last = nullptr;
		for (int32 I = Shots.Num() - 1; I >= 0; --I)
		{
			if (Shots[I].Case == BenchCur && Shots[I].Gen >= 0)
			{
				Last = &Shots[I];
				break;
			}
		}
		TArray<FBenchPiece> Ps;
		BenchCollectPieces(Cs->Spot, 600.0f, BenchCur, Ps);
		if (Last)
		{
			Last->PiecesAfter = Ps.Num();
			const UPrimitiveComponent* Pc = Last->PieceComp.Get();
			// the piece may have been swapped for another component without breaking (latent body promoted, record hibernated
			// to a lightweight piece): follow OnFragmentReplaced; a null end = it turned to dust
			bool bDust = false;
			if (!Pc || !Pc->IsRegistered() || !BRBenchW3::Shown(Pc))
			{
				FObjectKey K = Last->PieceKey;
				for (int32 Hop = 0; Hop < 6; ++Hop)
				{
					const TWeakObjectPtr<UPrimitiveComponent>* Nx = BenchReplaced.Find(K);
					if (!Nx)
					{
						break;
					}
					if (!Nx->IsValid())
					{
						bDust = true;
						Pc = nullptr;
						break;
					}
					Pc = Nx->Get();
					K = FObjectKey(Pc);
					if (Pc->IsRegistered() && BRBenchW3::Shown(Pc))
					{
						break;
					}
				}
			}
			FString O;
			// pieces that did not exist when the shot was fired (Known = the firepiece scan) = its children (or a promoted body)
			int32 NewN = 0;
			for (const FBenchPiece& P : Ps)
			{
				NewN += Cs->Known.Contains(FObjectKey(P.C.Get())) ? 0 : 1;
			}
			if (!Pc || !Pc->IsRegistered() || !BRBenchW3::Shown(Pc))
			{
				// gone: split / promoted into new pieces, or turned to dust (CORE's BRPIPE pulv=1 is the authority in the report)
				// (OnFragmentReplaced(old, null) also means "broke up completely into children": new pieces decide)
				O = NewN > 0 ? TEXT("split") : TEXT("pulverized");
				if (bDust && NewN == 0)
				{
					O = TEXT("pulverized");   // dust per CORE (the replacement chain ended in null)
				}
			}
			else
			{
				// still there: a change of its own mesh (tris / topology / local vertices; never the world AABB - pieces tumble)
				const int32 Tris = BRBenchW3::TrisOf(Pc);
				const bool bGeo = Last->GeoWhat == TEXT("changed") || Last->GeoWhat == TEXT("verts") || Last->GeoWhat == TEXT("hidden") ||
				                  Last->GeoWhat == TEXT("destroyed");
				O = (Tris != Last->PieceTris || bGeo) ? (NewN > 0 ? TEXT("split") : TEXT("changed")) : TEXT("unchanged");
			}
			Last->PieceOutcome = O;
			UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH scan #%d gen %d: %s (geo %s) | pieces %d -> %d | %s"), Last->ShotN, Last->Gen, *O, *Last->GeoWhat, Last->PiecesBefore,
			       Last->PiecesAfter, *Last->Result.Left(160));
			if (bBenchStills)
			{
				Screenshot(FString::Printf(TEXT("%02d_%s_g%02d"), BenchCur, *Cs->Name, Last->Gen), Cs->Target);
			}
		}
		return true;
	}
	if (C.Op == TEXT("firemix") && Cs)
	{
		// sustained: the largest hittable piece near object F's spot, else its spot
		TArray<FBenchPiece> Ps;
		BenchCollectPieces(C.B, 170.0f, BenchCur, Ps, false);   // (sustained fire: no host scan, keep the harness cheap)
		FVector Aim = C.B, M = C.A;
		FString What = TEXT("spot");
		for (int32 I = 0; I < Ps.Num() && I < 3; ++I)
		{
			if (!Ps[I].bHittable)
			{
				continue;
			}
			FHitResult H;
			const FVector G = Ps[I].Box.GetCenter();
			if (TraceTo(C.A, G + (G - C.A).GetSafeNormal() * 60.0, H) && H.GetComponent() == Ps[I].C.Get())
			{
				Aim = H.ImpactPoint;
				What = BRBenchW3::CompName(Ps[I].C.Get());
				break;
			}
		}
		const int32 Si = BenchFireRaw(C.S1, M, Aim, C.S2, C.S3);
		if (Shots.IsValidIndex(Si))
		{
			Shots[Si].PieceName = What;
			Shots[Si].PiecesBefore = Ps.Num();
		}
		return true;
	}
	if (C.Op == TEXT("probe") && Cs)
	{
		// ground / surface probe: first hit along A->B that is not a simulating body (pieces lying in the crater)
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRBenchProbe), true);
		if (const APlayerController* Pc = W->GetFirstPlayerController())
		{
			Q.AddIgnoredActor(Pc->GetPawn());
		}
		FVector From = C.A;
		float Val = -1e6f;
		FString What = TEXT("none");
		for (int32 K = 0; K < 12; ++K)
		{
			FHitResult H;
			if (!W->LineTraceSingleByChannel(H, From, C.B, ECC_Visibility, Q))
			{
				break;
			}
			if (H.GetComponent() && H.GetComponent()->IsSimulatingPhysics())
			{
				Q.AddIgnoredComponent(H.GetComponent());
				continue;
			}
			Val = C.S1 == TEXT("dist") ? static_cast<float>(FVector::Dist(C.A, H.ImpactPoint)) : static_cast<float>(H.ImpactPoint.Z);
			What = BRBenchW3::CompName(H.GetComponent());
			break;
		}
		Cs->Probes.Add(Val);
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH probe %s %s = %.1f cm (%s)"), *Cs->Name, *C.S2, Val, *What);
		BenchW3CaseRes(BenchCur, TEXT("probe_") + C.S2, FString::Printf(TEXT("%.1f"), Val));
		return true;
	}
	if (C.Op == TEXT("census") && Cs)
	{
		// pieces / simulating bodies around the case box (tree felled, roof down, debris left)
		const FBox Box = Cs->Box.IsValid ? Cs->Box : FBox(Cs->Spot - FVector(300.0), Cs->Spot + FVector(300.0));
		TArray<FBenchPiece> Ps;
		BenchCollectPieces(Box.GetCenter(), static_cast<float>(Box.GetExtent().Size()) + 500.0f, BenchCur, Ps);
		int32 Sim = 0, Unhit = 0;
		float BigSimExt = 0.0f, BigSimTopZ = 0.0f;
		for (const FBenchPiece& P : Ps)
		{
			Sim += P.bSim ? 1 : 0;
			Unhit += (P.bSim && !P.bHittable && P.R >= 4.0f) ? 1 : 0;
			if (P.bSim && P.Ext > BigSimExt)
			{
				BigSimExt = P.Ext;
				BigSimTopZ = static_cast<float>(P.Box.Max.Z);
			}
		}
		const FString K = C.S1.IsEmpty() ? FString(TEXT("census")) : C.S1;
		BenchW3CaseRes(BenchCur, K + TEXT("_pieces"), FString::FromInt(Ps.Num()));
		BenchW3CaseRes(BenchCur, K + TEXT("_sim"), FString::FromInt(Sim));
		BenchW3CaseRes(BenchCur, K + TEXT("_unhittable"), FString::FromInt(Unhit));
		BenchW3CaseRes(BenchCur, K + TEXT("_bigsim_ext_cm"), FString::Printf(TEXT("%.0f"), BigSimExt));
		BenchW3CaseRes(BenchCur, K + TEXT("_bigsim_top_z"), FString::Printf(TEXT("%.0f"), BigSimTopZ));
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH census %s %s: %d pieces, %d simulating (%d unhittable), largest simulating ext %.0f cm top z %.0f"), *Cs->Name, *K, Ps.Num(),
		       Sim, Unhit, BigSimExt, BigSimTopZ);
		return true;
	}
	if (C.Op == TEXT("statics"))
	{
		const double T0 = FPlatformTime::Seconds();
		int32 Ism = 0;
		TMap<FString, int32> Per;
		const int32 N = BenchCountVisibleStatics(Ism, &Per);
		if (C.S1 == TEXT("before"))
		{
			BenchIsmPer = Per;
		}
		else if (BenchIsmPer.Num() > 0)
		{
			// which ISM components did not get their instances back (key H restore)
			for (const TPair<FString, int32>& P : BenchIsmPer)
			{
				const int32 Now = Per.FindRef(P.Key);
				if (Now != P.Value)
				{
					UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH statics ISM %s: %d -> %d visible instances"), *P.Key, P.Value, Now);
					if (Cs)
					{
						BenchW3CaseRes(BenchCur, TEXT("ism_diff_") + P.Key.Left(80), FString::Printf(TEXT("%d -> %d"), P.Value, Now));
					}
				}
			}
		}
		int32 Own = 0;
		for (TObjectIterator<UDynamicMeshComponent> It; It; ++It)
		{
			UDynamicMeshComponent* Dc = *It;
			if (Dc && Dc->GetWorld() == W && Dc->IsRegistered() && Dc->IsVisible() && BRBenchW3::IsPiece(D, Dc))
			{
				++Own;
			}
		}
		if (C.S1 == TEXT("before"))
		{
			BenchStaticsBefore = N;
			BenchIsmBefore = Ism;
		}
		const int32 Debris = D ? D->GetDebrisCount() : -1, Damaged = D ? D->GetDamagedCount() : -1;
		UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH statics %s: %d visible static components, %d ISM instances, %d own dynamic meshes, debris %d, damaged %d (%.0f ms)"), *C.S1, N,
		       Ism, Own, Debris, Damaged, (FPlatformTime::Seconds() - T0) * 1000.0);
		if (Cs)
		{
			BenchW3CaseRes(BenchCur, C.S1 + TEXT("_statics"), FString::FromInt(N));
			BenchW3CaseRes(BenchCur, C.S1 + TEXT("_ism"), FString::FromInt(Ism));
			BenchW3CaseRes(BenchCur, C.S1 + TEXT("_own_dmc"), FString::FromInt(Own));
			BenchW3CaseRes(BenchCur, C.S1 + TEXT("_debris"), FString::FromInt(Debris));
			BenchW3CaseRes(BenchCur, C.S1 + TEXT("_damaged"), FString::FromInt(Damaged));
			BenchW3CaseRes(BenchCur, C.S1 + TEXT("_mem_mb"), FString::FromInt(static_cast<int32>(FPlatformMemory::GetStats().UsedPhysical / (1024ull * 1024ull))));
			if (C.S1 == TEXT("after") && BenchStaticsBefore >= 0)
			{
				const bool bOk = N == BenchStaticsBefore && Ism == BenchIsmBefore && Own == 0 && Debris <= 0;
				BenchW3CaseRes(BenchCur, TEXT("restored"), bOk ? FString(TEXT("yes"))
				                                              : FString::Printf(TEXT("NO statics %+d ism %+d own %d debris %d"), N - BenchStaticsBefore, Ism - BenchIsmBefore, Own,
				                                                                Debris));
			}
		}
		BenchMarkHarness(3);
		return true;
	}
	return false;
}

// ─── planning ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::PlanBenchW3(const TSet<FString>& Sets, TFunctionRef<bool(const FString&)> Want)
{
	if (!bBenchReplacedBound)
	{
		bBenchReplacedBound = BRBenchW3::BindReplaced(GetWorld()->GetSubsystem<UBRDestructionSubsystem>(), this,
			[this](UPrimitiveComponent* Old, UPrimitiveComponent* New) { BenchReplaced.Add(FObjectKey(Old), New); });
	}
	auto In = [&Sets](const TCHAR* S)
	{
		return Sets.Contains(S) || Sets.Contains(TEXT("all")) || (Sets.Contains(TEXT("w3")) && FCString::Strcmp(S, TEXT("soak")) != 0 && FCString::Strcmp(S, TEXT("gov")) != 0);
	};
	const FVector D2 = (BenchEye - BenchSpot).GetSafeNormal2D();
	const float BenchYaw = D2.Rotation().Yaw;
	auto CaseStart = [this](const FString& Name, const TCHAR* Kind)
	{
		const int32 Ci = BenchNewCase(Name, Kind);
		const FString K(Kind);
		BenchGen(0.3f, [Name, K](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = Name;
			C.S2 = K;
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, Name);
		return Ci;
	};
	auto Cmd = [](const TCHAR* Op, const FString& S1 = FString(), float F = 0.0f)
	{
		FBenchCmd C;
		C.Op = Op;
		C.S1 = S1;
		C.F = F;
		return C;
	};
	auto Measure = [this]() { BenchGen(0.8f, [](TArray<FBenchCmd>& Out) { FBenchCmd C; C.Op = TEXT("measure"); Out.Add(C); }, TEXT("measure")); };
	auto End = [this](float Wait)
	{
		BenchGen(Wait, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd E;
			E.Op = TEXT("end");
			Out.Add(E);
			FBenchCmd S;
			S.Op = TEXT("still");
			S.S1 = TEXT("9after");
			Out.Add(S);
		}, TEXT("end"));
	};
	auto GroundAt = [this](const FVector& P)
	{
		FHitResult G;
		if (TraceTo(P + FVector(0, 0, 200.0), P - FVector(0, 0, 600.0), G))
		{
			return FVector(G.ImpactPoint);
		}
		return P;
	};

	// ── recursion: break the object, then shoot the largest remaining piece, generation after generation ──
	if (In(TEXT("rec")))
	{
		// guns step down with the generation (a .308 turns a 15 cm cinder chunk to dust; a 9 mm chips / splits it - real energy
		// per piece size): Gun0 for the intact object, Gun for generations 1-3, Gun2 from generation 4
		struct FRec { const TCHAR* Name; const TCHAR* Id; const TCHAR* Ov; const TCHAR* Mat; const TCHAR* Gun0; const TCHAR* Gun; const TCHAR* Gun2; int32 Gens; };
		const FRec Recs[] = {
			{TEXT("rec_melon"), TEXT("watermelon"), TEXT(""), TEXT("melon_flesh"), TEXT("ar15"), TEXT("ar15"), TEXT("p17"), 10},
			{TEXT("rec_cinder"), TEXT("cinder_block"), TEXT("{\"physics\":{\"mode\":\"static\"}}"), TEXT("cinder_block"), TEXT("m700"), TEXT("ar15"), TEXT("p17"), 10},
			{TEXT("rec_pine"), TEXT("box"), TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[3.8,30,120]},\"material\":\"pine\",\"physics\":{\"mode\":\"static\"}}"), TEXT("pine"),
			 TEXT("m82"), TEXT("m700"), TEXT("ar15"), 10},
			{TEXT("rec_glass"), TEXT("glass_pane"), TEXT(""), TEXT("glass"), TEXT("p17"), TEXT("p17"), TEXT("p17"), 10},
			{TEXT("rec_drum"), TEXT("steel_drum"), TEXT("{\"physics\":{\"mode\":\"static\"}}"), TEXT("sheet_steel"), TEXT("m82"), TEXT("m82"), TEXT("m700"), 8},
		};
		for (const FRec& R : Recs)
		{
			const FString Name(R.Name);
			if (!Want(Name))
			{
				continue;
			}
			const int32 Ci = CaseStart(Name, TEXT("recursion"));
			BenchCases[Ci].MatId = R.Mat;
			BenchCases[Ci].SpawnId = FName(R.Id);
			BenchCases[Ci].Overrides = R.Ov;
			BenchGen(0.6f, [this, Ci, BenchYaw](TArray<FBenchCmd>& Out)
			{
				FBenchCase& Cs = BenchCases[Ci];
				Cs.Spot = BenchW3Spot(250.0f);   // clear of the layout melons / props that roll around the bench spot
				FBenchCmd C;
				C.Op = TEXT("spawn");
				C.S1 = Cs.SpawnId.ToString();
				C.S2 = Cs.Overrides;
				C.A = Cs.Spot;
				C.R = FRotator(0.0f, BenchYaw + 20.0f, 0.0f);
				C.F = 1.0f;
				Out.Add(C);
			}, Name + TEXT(" spawn"));
			BenchGen(1.0f, [this, Ci](TArray<FBenchCmd>& Out)
			{
				FBenchCase& Cs = BenchCases[Ci];
				Cs.bResolved = BenchResolveSpawned(Ci);
				if (Cs.bResolved && Cs.Views.Num() > 0)
				{
					FBenchCmd C;
					C.Op = TEXT("camera");
					C.A = Cs.Views[0].GetLocation();
					C.R = Cs.Views[0].Rotator();
					C.F = Cs.ViewFov.IsValidIndex(0) ? Cs.ViewFov[0] : 55.0f;
					Out.Add(C);
				}
				FBenchCmd S;
				S.Op = TEXT("still");
				S.S1 = TEXT("0before");
				Out.Add(S);
				const FString Mat = Cs.MatId;
				const FBRMaterialDef* Def = BRData::FindMaterial(FName(*Mat));
				const FBRMaterialDef& Md = Def ? *Def : BRData::ResolveMaterial(FName(*Mat), EBRDestMat::Soft);
				BenchW3CaseRes(Ci, TEXT("mat"), Md.Id.ToString());
				BenchW3CaseRes(Ci, TEXT("promoteCm"), FString::Printf(TEXT("%.2f"), Md.Num(TEXT("frag.promoteCm"), -1.0)));
				BenchW3CaseRes(Ci, TEXT("dustCm"), FString::Printf(TEXT("%.2f"), Md.Num(TEXT("frag.dustCm"), -1.0)));
				BenchW3CaseRes(Ci, TEXT("pulverize"), Md.Has(TEXT("frag.pulverize")) ? Md.Str(TEXT("frag.pulverize")) : FString(TEXT("?")));
			}, Name + TEXT(" resolve"));
			Measure();
			// generation 0 = the intact object, then the largest piece each time; a side hint varies the line a little
			for (int32 G = 0; G <= R.Gens; ++G)
			{
				const FString Gun = G == 0 ? FString(R.Gun0) : G < 4 ? FString(R.Gun) : FString(R.Gun2);
				const FVector Hint = FRotator(0.0f, BenchYaw + ((G % 3) - 1) * 25.0f, 0.0f).Vector();
				BenchGen(G == 0 ? 0.4f : 1.5f, [Gun, G, Hint](TArray<FBenchCmd>& Out)
				{
					FBenchCmd C;
					C.Op = TEXT("firepiece");
					C.S1 = Gun;
					C.S2 = FString::Printf(TEXT("rec_g%02d_%s"), G, *Gun);
					C.S3 = TEXT("rec");
					C.A = Hint;
					C.F = static_cast<float>(G);
					Out.Add(C);
				}, TEXT("firepiece"));
				BenchGen(1.3f, [](TArray<FBenchCmd>& Out) { FBenchCmd C; C.Op = TEXT("scan"); Out.Add(C); }, TEXT("scan"));
				if (Name == TEXT("rec_drum") && G == 2)
				{
					// sheet steel does not fragment from bullet holes (pulverize false: dents / holes); a 1 kg charge 1.5 m off
					// tears it - then the recursion continues on the torn pieces
					BenchGen(0.3f, [this, Ci, BenchYaw](TArray<FBenchCmd>& Out)
					{
						FBenchCmd C;
						C.Op = TEXT("blast");
						C.A = BenchCases[Ci].Spot + FRotator(0.0f, BenchYaw, 0.0f).Vector() * 150.0 + FVector(0, 0, 10.0);
						C.F = 1.0f;
						Out.Add(C);
					}, TEXT("blast"));
					BenchGen(2.5f, [](TArray<FBenchCmd>&) {}, TEXT("settle"));
				}
			}
			BenchGen(0.3f, [](TArray<FBenchCmd>& Out) { FBenchCmd C; C.Op = TEXT("census"); C.S1 = TEXT("end"); Out.Add(C); }, TEXT("census"));
			End(0.5f);
		}
	}

	// ── sustained: 600 rounds / 2 min over a mixed cluster + 3 x 1 kg, governor automatic ──
	if (In(TEXT("sus")) && Want(TEXT("sus_mixed")))
	{
		const int32 Ci = CaseStart(TEXT("sus_mixed"), TEXT("sustained"));
		struct FObj { const TCHAR* Id; const TCHAR* Ov; float Ring; float Ang; };
		static const FObj Objs[] = {
			{TEXT("cinder_block"), TEXT(""), 160.f, 0.f}, {TEXT("watermelon"), TEXT(""), 160.f, 60.f}, {TEXT("glass_pane"), TEXT(""), 160.f, 120.f},
			{TEXT("steel_drum"), TEXT(""), 160.f, 180.f}, {TEXT("box"), TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[3.8,30,120]},\"material\":\"pine\",\"physics\":{\"mode\":\"static\"}}"), 160.f, 240.f},
			{TEXT("glass_bottle"), TEXT(""), 160.f, 300.f}, {TEXT("cinder_block"), TEXT(""), 300.f, 30.f}, {TEXT("box"), TEXT(""), 300.f, 90.f},
			{TEXT("watermelon"), TEXT(""), 300.f, 150.f}, {TEXT("concrete_barrier"), TEXT(""), 330.f, 210.f}, {TEXT("glass_pane"), TEXT(""), 300.f, 270.f},
			{TEXT("steel_drum"), TEXT(""), 300.f, 330.f}};
		const int32 NObj = UE_ARRAY_COUNT(Objs);
		BenchGen(0.6f, [this, Ci, BenchYaw, GroundAt, NObj](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			Cs.Spot = BenchW3Spot(450.0f);
			Cs.ObjSpots.Reset();
			for (int32 I = 0; I < NObj; ++I)
			{
				const FObj& O = Objs[I];
				const FVector P = GroundAt(Cs.Spot + FRotator(0.0f, BenchYaw + O.Ang, 0.0f).Vector() * O.Ring);
				Cs.ObjSpots.Add(P);
				FBenchCmd C;
				C.Op = TEXT("spawn");
				C.S1 = O.Id;
				C.S2 = O.Ov;
				C.A = P;
				C.R = FRotator(0.0f, BenchYaw + O.Ang + 90.0f, 0.0f);
				C.F = 1.0f;
				Out.Add(C);
			}
		}, TEXT("sus_mixed spawn"));
		BenchGen(1.2f, [this, Ci, D2](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			const FVector CamP = Cs.Spot + D2 * 900.0 + FRotator(0.0f, D2.Rotation().Yaw + 90.0f, 0.0f).Vector() * 300.0 + FVector(0, 0, 320.0);
			Cs.Views = {FTransform((Cs.Spot + FVector(0, 0, 40.0) - CamP).Rotation(), CamP)};
			Cs.ViewFov = {65.0f};
			Cs.Box = FBox(Cs.Spot - FVector(450, 450, 50), Cs.Spot + FVector(450, 450, 250));
			Cs.bResolved = true;
			FBenchCmd C;
			C.Op = TEXT("camera");
			C.A = CamP;
			C.R = Cs.Views[0].Rotator();
			C.F = 65.0f;
			Out.Add(C);
			FBenchCmd S;
			S.Op = TEXT("still");
			S.S1 = TEXT("0before");
			Out.Add(S);
		}, TEXT("sus_mixed camera"));
		BenchGen(0.3f, [this, Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("perf"), TEXT("auto"), static_cast<float>(FMath::Max(0, BenchRunLevel)))); }, TEXT("perf auto"));
		Measure();
		const bool bCsv = FParse::Param(FCommandLine::Get(), TEXT("BRBenchCsv"));
		if (bCsv)
		{
			BenchGen(0.0f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), TEXT("CsvProfile Frames=12000"))); }, TEXT("csv start"));
		}
		for (int32 I = 0; I < 600; ++I)
		{
			if (I == 150 || I == 300 || I == 450)
			{
				BenchGen(0.2f, [this, Ci](TArray<FBenchCmd>& Out)
				{
					FBenchCmd C;
					C.Op = TEXT("blast");
					FHitResult G;
					const FVector Sp = BenchCases[Ci].Spot;
					C.A = Sp;
					if (TraceTo(Sp + FVector(0, 0, 100.0), Sp - FVector(0, 0, 500.0), G))
					{
						C.A = G.ImpactPoint + FVector(0, 0, 10.0);
					}
					C.F = 1.0f;
					Out.Add(C);
				}, TEXT("blast"));
				continue;
			}
			BenchGen(0.2f, [this, Ci, I, NObj, BenchYaw](TArray<FBenchCmd>& Out)
			{
				const FBenchCase& Cs = BenchCases[Ci];
				const int32 K = I % NObj;
				if (!Cs.ObjSpots.IsValidIndex(K))
				{
					return;
				}
				const FVector Obj = Cs.ObjSpots[K] + FVector(0, 0, 35.0);
				// shooter ~9 m off on the bench side, 1.6 m up, a per-object angle so the lines differ
				const float Yaw = BenchYaw + ((K * 37) % 50 - 25);
				FBenchCmd C;
				C.Op = TEXT("firemix");
				C.S1 = BRBenchW3::GunMix(I);
				C.S2 = FString::Printf(TEXT("sus_%03d_o%d_%s"), I, K, BRBenchW3::GunMix(I));
				C.S3 = TEXT("sus");
				C.A = Obj + FRotator(0.0f, Yaw, 0.0f).Vector() * 900.0 + FVector(0, 0, 130.0);
				C.B = Obj;
				C.F = static_cast<float>(K);
				Out.Add(C);
			}, TEXT("firemix"));
			if (I == 300)
			{
				BenchGen(0.0f, [](TArray<FBenchCmd>& Out) { FBenchCmd S; S.Op = TEXT("still"); S.S1 = TEXT("5mid"); Out.Add(S); }, TEXT("still"));
			}
		}
		BenchGen(1.5f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("census"), TEXT("end"))); }, TEXT("census"));
		if (bCsv)
		{
			BenchGen(0.0f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), TEXT("CsvProfile Stop"))); }, TEXT("csv stop"));
			BenchGen(12.0f, [](TArray<FBenchCmd>&) {}, TEXT("csv flush"));   // the CSV is written asynchronously: do not quit under it
		}
		End(0.5f);
		BenchGen(0.2f, [this, Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("perf"), TEXT("force"), static_cast<float>(BenchRunLevel > 0 ? BenchRunLevel : 4))); },
		         TEXT("perf restore"));
	}

	// ── governor hitch test: the cost of each scalability step (uncooked -game: shader / PSO compiles, render-state rebuilds)
	if (In(TEXT("gov")) && Want(TEXT("gov_steps")))
	{
		const int32 Ci = CaseStart(TEXT("gov_steps"), TEXT("govtest"));
		BenchGen(0.6f, [this, Ci, D2](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			Cs.Spot = BenchSpot;
			const FVector CamP = BenchEye + FVector(0, 0, 120.0);
			Cs.Views = {FTransform((BenchSpot + FVector(0, 0, 50.0) - CamP).Rotation(), CamP)};
			Cs.ViewFov = {70.0f};
			Cs.Box = FBox(BenchSpot - FVector(300.0), BenchSpot + FVector(300.0));
			Cs.bResolved = true;
			FBenchCmd C;
			C.Op = TEXT("camera");
			C.A = CamP;
			C.R = Cs.Views[0].Rotator();
			C.F = 70.0f;
			Out.Add(C);
		}, TEXT("gov camera"));
		BenchGen(0.2f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("perf"), TEXT("off"))); }, TEXT("gov off"));
		Measure();
		static const TCHAR* const Groups[] = {TEXT("ShadowQuality"), TEXT("GlobalIlluminationQuality"), TEXT("ReflectionQuality"), TEXT("PostProcessQuality"),
		                                      TEXT("ShadingQuality"), TEXT("AntiAliasingQuality"), TEXT("EffectsQuality"), TEXT("ViewDistanceQuality"),
		                                      TEXT("FoliageQuality"), TEXT("LandscapeQuality"), TEXT("TextureQuality")};
		for (int32 Pass = 0; Pass < 2; ++Pass)   // pass 2 = the same switches again (warm: what the governor pays every time)
		{
			for (const TCHAR* G : Groups)
			{
				const FString Down = FString::Printf(TEXT("sg.%s 1"), G), Up = FString::Printf(TEXT("sg.%s %d"), G, FCString::Strcmp(G, TEXT("ViewDistanceQuality")) == 0 ||
				                                                                                       FCString::Strcmp(G, TEXT("FoliageQuality")) == 0 || FCString::Strcmp(G, TEXT("TextureQuality")) == 0 ? 3 : 4);
				BenchGen(3.0f, [Cmd, Down](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), Down)); }, TEXT("sg down"));
				BenchGen(3.0f, [Cmd, Up](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), Up)); }, TEXT("sg up"));
			}
			// all at once (what "scalability 1" / a 3-level jump costs)
			BenchGen(3.0f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("perf"), TEXT("force"), 1.0f)); }, TEXT("all down"));
			BenchGen(4.0f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("perf"), TEXT("force"), 4.0f)); }, TEXT("all up"));
		}
		End(3.0f);
	}

	// ── terrain: 200 rounds into one ground spot / one berm spot + 5 x 1 kg; ground probes ──
	if (In(TEXT("ter")))
	{
		for (int32 Which = 0; Which < 2; ++Which)
		{
			const FString Name = Which == 0 ? TEXT("ter_ground") : TEXT("ter_berm");
			if (!Want(Name))
			{
				continue;
			}
			const int32 Ci = CaseStart(Name, TEXT("terrain"));
			BenchGen(0.8f, [this, Ci, Which, D2](TArray<FBenchCmd>& Out)
			{
				FBenchCase& Cs = BenchCases[Ci];
				Cs.Aims.SetNum(48);
				if (Which == 0)
				{
					// bare ground 3.5 m to the side of the spawn spot; shooter 10 m towards the bench, 1.7 m up
					FHitResult G;
					const FVector P0 = BenchSpot + FRotator(0.0f, D2.Rotation().Yaw + 90.0f, 0.0f).Vector() * 350.0;
					const bool bG = TraceTo(P0 + FVector(0, 0, 300.0), P0 - FVector(0, 0, 600.0), G);
					Cs.Spot = bG ? FVector(G.ImpactPoint) : P0;
					Cs.Aims[0].P = Cs.Spot;
					Cs.Aims[0].M = Cs.Spot + D2 * 1000.0 + FVector(0, 0, 170.0);
					Cs.Aims[0].bOk = bG;
					Cs.Keys = {TEXT("Landscape"), TEXT("Terrain"), TEXT("Dig")};
					if (!bG)
					{
						Cs.Note += TEXT("no ground under the spot; ");
					}
				}
				else
				{
					// the berm: actors named B_0 / B_1 or *berm*, nearest to the bench; its face seen from the bench side
					AActor* Best = nullptr;
					double BestD = 1e12;
					for (TActorIterator<AActor> It(GetWorld()); It; ++It)
					{
						const FString N = It->GetName();
						const FString L = It->GetActorNameOrLabel();
						// the earth berms (actor label Berm_0 / Berm_1, mesh B_0 / B_1) - not clutter named "..._berm_rubble_..."
						const bool bJunk = N.Contains(TEXT("clutter"), ESearchCase::IgnoreCase) || L.Contains(TEXT("clutter"), ESearchCase::IgnoreCase) ||
						                   N.Contains(TEXT("rubble"), ESearchCase::IgnoreCase) || L.Contains(TEXT("rubble"), ESearchCase::IgnoreCase);
						const bool bBerm = !bJunk && (N == TEXT("B_0") || N == TEXT("B_1") || L == TEXT("B_0") || L == TEXT("B_1") || L.StartsWith(TEXT("Berm_")) ||
						                              N.StartsWith(TEXT("Berm_")) || N.StartsWith(TEXT("B_0_")) || N.StartsWith(TEXT("B_1_")));
						if (!bBerm)
						{
							continue;
						}
						const double Dd = FVector::Dist2D(It->GetActorLocation(), BenchEye);
						if (Dd < BestD)
						{
							BestD = Dd;
							Best = *It;
						}
					}
					bool bOk = false;
					if (Best)
					{
						FVector O, E;
						Best->GetActorBounds(true, O, E, false);
						Cs.Box = FBox(O - E, O + E);
						Cs.Keys = {Best->GetName(), TEXT("berm"), TEXT("Dig")};
						for (const FVector& Rel : {FVector(0, 0, -0.1), FVector(0.2, 0.2, -0.1), FVector(-0.2, -0.2, -0.1), FVector(0, 0, 0.1)})
						{
							const FVector G = O + Rel * E * 2.0;
							FHitResult H;
							if (TraceTo(BenchEye, G + (G - BenchEye).GetSafeNormal() * 200.0, H) && H.GetActor() == Best)
							{
								const FVector Back = (BenchEye - H.ImpactPoint).GetSafeNormal();
								Cs.Spot = H.ImpactPoint;
								Cs.Aims[0].P = H.ImpactPoint;
								Cs.Aims[0].M = H.ImpactPoint + Back * FMath::Min(1200.0, static_cast<double>(H.Distance) * 0.9);
								Cs.Aims[0].bOk = true;
								Cs.Aims[1].P = H.ImpactPoint + H.ImpactNormal * 30.0;   // blast spot against the face
								bOk = true;
								break;
							}
						}
						UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH berm %s (%s) at %.0f m: %s"), *Best->GetName(), *Best->GetActorNameOrLabel(), BestD / 100.0,
						       bOk ? *Cs.Spot.ToString() : TEXT("no visible face from the bench"));
					}
					if (!bOk)
					{
						Cs.Note += TEXT("no berm face visible from the bench; ");
					}
				}
				Cs.bResolved = Cs.Aims[0].bOk;
				if (!Cs.bResolved)
				{
					return;
				}
				if (!Cs.Box.IsValid)
				{
					Cs.Box = FBox(Cs.Spot - FVector(150, 150, 150), Cs.Spot + FVector(150, 150, 100));
				}
				const FVector Dm = (Cs.Aims[0].P - Cs.Aims[0].M).GetSafeNormal();
				const FVector CamP = Cs.Spot - Dm * 300.0 + FRotator(0.0f, Dm.Rotation().Yaw + 90.0f, 0.0f).Vector() * 250.0 + FVector(0, 0, 160.0);
				Cs.Views = {FTransform((Cs.Spot - CamP).Rotation(), CamP)};
				Cs.ViewFov = {55.0f};
				FBenchCmd T;
				T.Op = TEXT("target");
				T.S1 = FString::Join(Cs.Keys, TEXT(","));
				T.A = Cs.Box.Min;
				T.B = Cs.Box.Max;
				Out.Add(T);
				FBenchCmd C;
				C.Op = TEXT("camera");
				C.A = CamP;
				C.R = Cs.Views[0].Rotator();
				C.F = 55.0f;
				Out.Add(C);
				FBenchCmd S;
				S.Op = TEXT("still");
				S.S1 = TEXT("0before");
				Out.Add(S);
			}, Name + TEXT(" resolve"));
			auto Probe = [this, Ci, Which](const FString& Tag)
			{
				BenchGen(0.0f, [this, Ci, Which, Tag](TArray<FBenchCmd>& Out)
				{
					const FBenchCase& Cs = BenchCases[Ci];
					if (!Cs.bResolved)
					{
						return;
					}
					FBenchCmd C;
					C.Op = TEXT("probe");
					C.S2 = Tag;
					if (Which == 0)
					{
						C.A = Cs.Spot + FVector(0, 0, 300.0);
						C.B = Cs.Spot - FVector(0, 0, 600.0);
					}
					else
					{
						// along the line of fire: distance from the muzzle to the face (grows as the crater deepens)
						C.S1 = TEXT("dist");
						C.A = Cs.Aims[0].M;
						C.B = Cs.Aims[0].P + (Cs.Aims[0].P - Cs.Aims[0].M).GetSafeNormal() * 600.0;
					}
					Out.Add(C);
				}, TEXT("probe"));
			};
			Measure();
			Probe(TEXT("p000"));
			for (int32 I = 0; I < 200; ++I)
			{
				const FString Gun = BRBenchW3::GunMix(I);
				BenchGen(0.15f, [this, Ci, I, Gun](TArray<FBenchCmd>& Out)
				{
					const FBenchCase& Cs = BenchCases[Ci];
					if (!Cs.bResolved)
					{
						return;
					}
					FBenchCmd C;
					C.Op = TEXT("fire");
					C.S1 = Gun;
					C.S2 = FString::Printf(TEXT("ter_%03d_%s"), I, *Gun);
					C.S3 = TEXT("ter");
					C.A = Cs.Aims[0].M;
					C.B = Cs.Aims[0].P;
					Out.Add(C);
				}, TEXT("fire"));
				if ((I + 1) % 40 == 0)
				{
					BenchGen(1.0f, [](TArray<FBenchCmd>&) {}, TEXT("settle"));
					Probe(FString::Printf(TEXT("p%03d"), I + 1));
					BenchGen(0.3f, [this, Ci, Which](TArray<FBenchCmd>& Out)
					{
						const FBenchCase& Cs = BenchCases[Ci];
						if (!Cs.bResolved)
						{
							return;
						}
						FBenchCmd C;
						C.Op = TEXT("blast");
						C.A = Which == 0 ? Cs.Spot + FVector(0, 0, 10.0) : Cs.Aims[1].P;
						C.F = 1.0f;
						Out.Add(C);
					}, TEXT("blast"));
					BenchGen(2.0f, [](TArray<FBenchCmd>&) {}, TEXT("settle"));
					Probe(FString::Printf(TEXT("b%03d"), I + 1));
					if ((I + 1) % 80 == 0)
					{
						BenchGen(0.0f, [I](TArray<FBenchCmd>& Out) { FBenchCmd S; S.Op = TEXT("still"); S.S1 = FString::Printf(TEXT("r%03d"), I + 1); Out.Add(S); }, TEXT("still"));
					}
				}
			}
			BenchGen(0.3f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("census"), TEXT("end"))); }, TEXT("census"));
			End(0.8f);
		}
	}

	// ── soak: random fire for BenchSoakS seconds, blasts, then key H and the restore check ──
	if (In(TEXT("soak")) && Want(TEXT("soak")))
	{
		const int32 Ci = CaseStart(TEXT("soak"), TEXT("soak"));
		const int32 NShots = FMath::Max(20, FMath::RoundToInt(BenchSoakS / 0.25f));
		BenchGen(0.6f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("statics"), TEXT("before"))); }, TEXT("statics before"));
		// -BRBenchMemReport: memreport -full at soak start, before key H and after it (Saved/Profiling/MemReports) for the diff
		const bool bMemRep = FParse::Param(FCommandLine::Get(), TEXT("BRBenchMemReport"));
		auto MemRep = [this, Cmd, bMemRep](const TCHAR* Label)
		{
			if (bMemRep)
			{
				BenchGen(0.3f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), TEXT("memreport -full"))); }, Label);
				BenchGen(8.0f, [](TArray<FBenchCmd>&) {}, TEXT("memreport write"));
			}
		};
		MemRep(TEXT("memreport start"));
		// -BRBenchGcRefs: reference-count census (br.bench.gcrefs) at soak start and before key H
		const bool bGcRefs = FParse::Param(FCommandLine::Get(), TEXT("BRBenchGcRefs"));
		if (bGcRefs)
		{
			BenchGen(0.3f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), TEXT("br.bench.gcrefs 25"))); }, TEXT("gcrefs start"));
		}
		BenchGen(0.5f, [this, Ci, BenchYaw, GroundAt, NShots](TArray<FBenchCmd>& Out)
		{
			// a cluster to break + ~30 level objects 6-70 m from the bench (seeded), and the whole random shot list
			FBenchCase& Cs = BenchCases[Ci];
			Cs.Spot = BenchSpot;
			const TCHAR* Ids[] = {TEXT("cinder_block"), TEXT("watermelon"), TEXT("glass_pane"), TEXT("steel_drum"), TEXT("box"), TEXT("glass_bottle"), TEXT("cinder_block"),
			                      TEXT("watermelon")};
			for (int32 I = 0; I < UE_ARRAY_COUNT(Ids); ++I)
			{
				FBenchCmd C;
				C.Op = TEXT("spawn");
				C.S1 = Ids[I];
				C.A = GroundAt(BenchSpot + FRotator(0.0f, BenchYaw + I * 45.0f, 0.0f).Vector() * 180.0);
				C.R = FRotator(0.0f, BenchYaw + I * 45.0f, 0.0f);
				C.F = 1.0f;
				Out.Add(C);
			}
			struct FT { FVector P; FVector E; };
			TArray<FT> Ts;
			UWorld* W = GetWorld();
			for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
			{
				UStaticMeshComponent* C = *It;
				if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->IsVisible() || !C->GetStaticMesh() || C->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block ||
				    C->GetCollisionEnabled() == ECollisionEnabled::NoCollision || (C->GetOwner() && C->GetOwner()->IsA<ALandscapeProxy>()))
				{
					continue;
				}
				auto Add = [&](const FBox& B)
				{
					const double D = FVector::Dist2D(B.GetCenter(), BenchEye);
					const FVector E = B.GetExtent();
					if (D > 600.0 && D < 7000.0 && E.GetMax() > 8.0 && E.GetMax() < 400.0)
					{
						Ts.Add({B.GetCenter(), E});
					}
				};
				if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C))
				{
					const FBox Mb = C->GetStaticMesh()->GetBoundingBox();
					for (int32 K = 0; K < Ism->GetInstanceCount() && K < 64; ++K)
					{
						FTransform Xf;
						if (Ism->GetInstanceTransform(K, Xf, true))
						{
							Add(Mb.TransformBy(Xf));
						}
					}
				}
				else
				{
					Add(C->Bounds.GetBox());
				}
			}
			Ts.Sort([](const FT& A, const FT& B) { return A.P.X != B.P.X ? A.P.X < B.P.X : A.P.Y < B.P.Y; });   // deterministic order
			FRandomStream Rs(BenchSeed + 77);
			TArray<FT> Pick;
			for (int32 Tries = 0; Tries < 400 && Pick.Num() < 30 && Ts.Num() > 0; ++Tries)
			{
				const FT& T = Ts[Rs.RandHelper(Ts.Num())];
				FHitResult H;
				if (TraceTo(BenchEye, T.P + (T.P - BenchEye).GetSafeNormal() * 30.0, H) && FVector::Dist(H.ImpactPoint, T.P) < T.E.Size() + 30.0)
				{
					Pick.Add({H.ImpactPoint, T.E});
				}
			}
			BenchW3Planned.Reset();
			for (int32 I = 0; I < NShots; ++I)
			{
				FBenchCmd C;
				C.S1 = BRBenchW3::GunMix(Rs.RandHelper(20));
				C.S3 = TEXT("soak");
				const float Roll = Rs.FRand();
				if (Roll < 0.25f || Pick.Num() == 0)
				{
					// the cluster: its largest piece (dynamic)
					C.Op = TEXT("firemix");
					const FVector Obj = GroundAt(BenchSpot + FRotator(0.0f, BenchYaw + Rs.RandHelper(8) * 45.0f, 0.0f).Vector() * 180.0) + FVector(0, 0, 30.0);
					C.A = Obj + FRotator(0.0f, BenchYaw + Rs.FRandRange(-30.f, 30.f), 0.0f).Vector() * 900.0 + FVector(0, 0, 140.0);
					C.B = Obj;
				}
				else
				{
					const FT& T = Pick[Rs.RandHelper(Pick.Num())];
					C.Op = TEXT("fire");
					C.A = BenchEye + FVector(Rs.FRandRange(-150.f, 150.f), Rs.FRandRange(-150.f, 150.f), Rs.FRandRange(-20.f, 10.f));
					C.B = T.P + FVector(Rs.FRandRange(-0.3f, 0.3f) * T.E.X, Rs.FRandRange(-0.3f, 0.3f) * T.E.Y, Rs.FRandRange(-0.3f, 0.3f) * T.E.Z);
				}
				C.S2 = FString::Printf(TEXT("soak_%04d_%s"), I, *C.S1);
				BenchW3Planned.Add(C);
			}
			Cs.Box = FBox(BenchSpot - FVector(7000, 7000, 500), BenchSpot + FVector(7000, 7000, 2000));
			Cs.bResolved = true;
			UE_LOG(LogBRBenchW3, Display, TEXT("BRBENCH soak: %d level targets (of %d candidates), %d shots planned"), Pick.Num(), Ts.Num(), NShots);
		}, TEXT("soak plan"));
		BenchGen(1.0f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			const FVector CamP = BenchEye + FVector(0, 0, 150.0);
			FBenchCmd C;
			C.Op = TEXT("camera");
			C.A = CamP;
			C.R = (BenchSpot - CamP).Rotation();
			C.F = 70.0f;
			Out.Add(C);
		}, TEXT("soak camera"));
		Measure();
		// -BRBenchHumans (LEAD 11-28 play-like soak): two human targets 6 m beside the spot (spawned once, br.human.SpawnTest),
		// then every 60 s (240 rounds) four real shots into them (br.human.Shoot: 9 mm chest, 5.56 liver, .308 femoral, .50 limb)
		const bool bHumans = FParse::Param(FCommandLine::Get(), TEXT("BRBenchHumans"));
		const FVector HumanAt = BenchSpot + FVector(0.0, 600.0, 0.0);
		for (int32 I = 0; I < NShots; ++I)
		{
			BenchGen(0.25f, [this, I](TArray<FBenchCmd>& Out)
			{
				if (BenchW3Planned.IsValidIndex(I))
				{
					Out.Add(BenchW3Planned[I]);
				}
			}, TEXT("soak fire"));
			if (bHumans && I % 240 == 100)
			{
				const bool bSpawn = I == 100;
				BenchGen(0.1f, [HumanAt, bSpawn](TArray<FBenchCmd>& Out)
				{
					if (!bSpawn)
					{
						return;
					}
					FBenchCmd S;
					S.Op = TEXT("exec");
					// SpawnTest spawns ABRHumanTarget (what br.human.Shoot aims at); br.human.Spawn only places asset previews
					S.S1 = FString::Printf(TEXT("br.human.SpawnTest count=2 spacing=1.5 at=%.0f,%.0f,%.0f yaw=180"), HumanAt.X, HumanAt.Y, HumanAt.Z);
					Out.Add(S);
				}, TEXT("humans spawn"));
				static const TCHAR* HumanShots[] = {TEXT("br.human.Shoot chest p17 front 8"), TEXT("br.human.Shoot liver ar15 front 15"),
				                               TEXT("br.human.Shoot femoral m700 left 25"), TEXT("br.human.Shoot limb m82 front 30")};
				for (const TCHAR* Sh : HumanShots)
				{
					BenchGen(1.0f, [Sh](TArray<FBenchCmd>& Out)
					{
						FBenchCmd X;
						X.Op = TEXT("exec");
						X.S1 = Sh;
						Out.Add(X);
					}, TEXT("humans shoot"));
				}
			}
			if (I > 0 && I % 480 == 0)
			{
				BenchGen(0.2f, [this](TArray<FBenchCmd>& Out)
				{
					FBenchCmd C;
					C.Op = TEXT("blast");
					FHitResult G;
					C.A = BenchSpot;
					if (TraceTo(BenchSpot + FVector(0, 0, 100.0), BenchSpot - FVector(0, 0, 500.0), G))
					{
						C.A = G.ImpactPoint + FVector(0, 0, 10.0);
					}
					C.F = 1.0f;
					Out.Add(C);
				}, TEXT("blast"));
			}
		}
		// 8 s quiet before the census / key H: rounds still in flight (ricochets: shot 952 landed 4-5 s after firing) otherwise land after H and their soil FX
		// (chunk / smoke / clod ISM instances) show up in the after-H census as "not restored" (gc_off / gc_all 240 s soaks)
		BenchGen(8.0f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("census"), TEXT("end"))); }, TEXT("census"));
		BenchGen(0.2f, [](TArray<FBenchCmd>& Out) { FBenchCmd S; S.Op = TEXT("still"); S.S1 = TEXT("8beforeH"); Out.Add(S); }, TEXT("still"));
		BenchGen(0.1f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("statics"), TEXT("beforeH"))); }, TEXT("statics before H"));
		MemRep(TEXT("memreport before H"));
		if (bGcRefs)
		{
			BenchGen(0.3f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("exec"), TEXT("br.bench.gcrefs 25"))); }, TEXT("gcrefs before H"));
		}
		BenchGen(0.5f, [](TArray<FBenchCmd>& Out) { FBenchCmd R; R.Op = TEXT("reset"); Out.Add(R); }, TEXT("key H"));
		BenchGen(3.0f, [Cmd](TArray<FBenchCmd>& Out) { Out.Add(Cmd(TEXT("statics"), TEXT("after"))); }, TEXT("statics after"));
		BenchGen(2.0f, [](TArray<FBenchCmd>& Out) { FBenchCmd G; G.Op = TEXT("exec"); G.S1 = TEXT("obj gc"); Out.Add(G); }, TEXT("gc after H"));
		MemRep(TEXT("memreport after H"));
		End(0.3f);
	}
}

// ─── bench.json extras ──────────────────────────────────────────────────────────────────────────────────────────────
FString UBRDestructionTestSubsystem::BenchW3Json() const
{
	using BRBenchW3::Jq;
	FString Js = TEXT(" \"w3_cases\": [\n");
	for (int32 I = 0; I < BenchCases.Num(); ++I)
	{
		const FBenchCase& C = BenchCases[I];
		FString Res, Bf, Pr;
		for (const TPair<FString, FString>& P : C.Res)
		{
			Res += FString::Printf(TEXT("%s\"%s\": \"%s\""), Res.IsEmpty() ? TEXT("") : TEXT(", "), *Jq(P.Key), *Jq(P.Value));
		}
		for (const uint64 F : C.BlastFrames)
		{
			Bf += FString::Printf(TEXT("%s%llu"), Bf.IsEmpty() ? TEXT("") : TEXT(", "), F);
		}
		for (const float V : C.Probes)
		{
			Pr += FString::Printf(TEXT("%s%.1f"), Pr.IsEmpty() ? TEXT("") : TEXT(", "), V);
		}
		Js += FString::Printf(TEXT("  {\"i\": %d, \"name\": \"%s\", \"spot\": [%.1f, %.1f, %.1f], \"res\": {%s}, \"blast_frames\": [%s], \"probes\": [%s]}%s\n"), I, *Jq(C.Name), C.Spot.X,
		                      C.Spot.Y, C.Spot.Z, *Res, *Bf, *Pr, I + 1 < BenchCases.Num() ? TEXT(",") : TEXT(""));
	}
	Js += TEXT(" ],\n \"w3_shots\": [\n");
	bool bFirst = true;
	for (const FShotLog& S : Shots)
	{
		if (S.Case < 0 || (S.Gen < 0 && S.PieceName.IsEmpty()))
		{
			continue;
		}
		Js += FString::Printf(TEXT("%s  {\"n\": %d, \"case\": %d, \"gen\": %d, \"piece\": \"%s\", \"r\": %.2f, \"ext\": %.2f, \"vol\": %.1f, \"tris\": %d, \"sim\": %s, \"before\": %d, \"after\": %d, \"unhittable\": %d, \"under\": %d, \"depth\": %d, \"outcome\": \"%s\"}"),
		                      bFirst ? TEXT("") : TEXT(",\n"), S.ShotN, S.Case, S.Gen, *Jq(S.PieceName), S.PieceR, S.PieceExt, S.PieceVolCm3, S.PieceTris,
		                      S.bPieceSim ? TEXT("true") : TEXT("false"), S.PiecesBefore, S.PiecesAfter, S.Unhittable, S.Under, S.PieceDepth, *Jq(S.PieceOutcome));
		bFirst = false;
	}
	Js += TEXT("\n ],\n \"perf_timeline\": [\n");
	if (const UBRPerfGovernor* G = UBRPerfGovernor::Get(GetWorld()))
	{
		const TArray<UBRPerfGovernor::FEvent>& Tl = G->GetTimeline();
		for (int32 I = 0; I < Tl.Num(); ++I)
		{
			const UBRPerfGovernor::FEvent& E = Tl[I];
			Js += FString::Printf(TEXT("  {\"t\": %.2f, \"gpu\": %d, \"cpu\": %d, \"screen\": %d, \"budget\": %.2f, \"reason\": \"%s\"}%s\n"), E.WorldT, E.GpuLevel, E.CpuLevel,
			                      E.ScreenPct, E.Budget, *Jq(E.Reason), I + 1 < Tl.Num() ? TEXT(",") : TEXT(""));
		}
	}
	Js += TEXT(" ],\n \"dest_stats\": [\n");
	for (int32 I = 0; I < BenchStatsLog.Num(); ++I)
	{
		Js += FString::Printf(TEXT("  \"%s\"%s\n"), *Jq(BenchStatsLog[I]), I + 1 < BenchStatsLog.Num() ? TEXT(",") : TEXT(""));
	}
	Js += TEXT(" ],\n");
	return Js;
}
