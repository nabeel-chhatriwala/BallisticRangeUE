// WAVE 5 FLOAT (CORE): "destroyed objects float in the air, they don't fall correctly to the ground or object".
// The wave-3/4 performance work puts pieces to sleep (SleepPass, post-blast pass), freezes them (awake-body budget) and
// bakes settled crumbs into render-only cells, none of which looked at what a piece rests on; and Chaos never wakes a
// sleeping body when the thing under it is removed / replaced / cut / dug. This file holds
//  - the detector (br.dest.FloatCheck): every resting physics piece in the world gets a downward sweep of its own shape,
//    unsupported ones are logged by cause;
//  - WakeRegion / QueueWake: wake everything near a removed or changed support (hooked into DeferDestroy, the replacement
//    swap, evictions, TERRAIN digs, COVERAGE reverts);
//  - the support test the sleep / freeze passes use before they stop a body (PieceSupported).
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Config.h"

#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Materials/MaterialInterface.h"
#include "Components/StaticMeshComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "PhysicsEngine/BodyInstance.h"
#include "UObject/UObjectIterator.h"
#include "CollisionQueryParams.h"
#include "WorldCollision.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFloat, Log, All);

using namespace UE::Geometry;

static TAutoConsoleVariable<int32> CVarFloatFix(TEXT("br.dest.FloatFix"), 1,
	TEXT("FLOAT (wave 5): 1 (default) = pieces sleep / freeze only while they touch something, and a removed / replaced / dug support wakes what rests on it; 0 = wave-4 behaviour (A/B)."));

static TAutoConsoleVariable<int32> CVarFloatVerbose(TEXT("br.dest.FloatVerbose"), 0, TEXT("FLOAT: FloatCheck also logs every supported resting piece and what holds it up (BRFLOAT ok ...)."));
static TAutoConsoleVariable<float> CVarFloatTol(TEXT("br.dest.FloatTol"), 3.f, TEXT("FLOAT: FloatCheck calls a resting piece supported when something is within this many cm under it (default 3)."));

// W11 FLOAT: what rides on a piece (hair cards of a severed head, bullet-hole decals / crack quads, plugs) goes with it.
// A destroyed scene component hands its children to its parent at their world pose (engine SceneComponent), so without
// this they stay hanging where the piece was dusted / baked / reset. Children tagged BRRideOnPiece are destroyed, every
// other primitive child is hidden. Called before a piece is destroyed (DeferredKill, ResetAll) and when it is hidden.
static TAutoConsoleVariable<int32> CVarFloatRiders(TEXT("br.dest.FloatRiders"), 1, TEXT("W11 FLOAT: 1 (default) = children of a dusted / destroyed piece go with it; 0 = old behaviour (they stay where the piece was)."));

static TAutoConsoleVariable<int32> CVarFloatWakeSkel(TEXT("br.dest.FloatWakeSkel"), 1, TEXT("W11 FLOAT: 1 (default) = WakeRegion (removed / dug support) also wakes sleeping ragdolls; 0 = old behaviour (skeletal meshes skipped)."));

void BRFloatDropRiders(USceneComponent* C, bool bDestroyTagged)
{
	if (!C || CVarFloatRiders.GetValueOnGameThread() == 0)
	{
		return;
	}
	TArray<USceneComponent*> Ch;
	C->GetChildrenComponents(true, Ch);
	static const FName Ride(TEXT("BRRideOnPiece"));
	for (USceneComponent* X : Ch)
	{
		if (!X || X->IsBeingDestroyed())
		{
			continue;
		}
		if (bDestroyTagged && X->ComponentHasTag(Ride))
		{
			X->DestroyComponent();
		}
		else
		{
			X->SetVisibility(false, false);
		}
	}
}

// W11 FLOAT: a piece being hidden (dusted, broken up, killed under the ground): its tagged riders (hair grooms / cards of a
// severed head) are hidden with it right away (they are destroyed with it a moment later by BRFloatDropRiders)
void BRFloatHideRiders(USceneComponent* C)
{
	if (!C || CVarFloatRiders.GetValueOnGameThread() == 0)
	{
		return;
	}
	TArray<USceneComponent*> Ch;
	C->GetChildrenComponents(true, Ch);
	for (USceneComponent* X : Ch)
	{
		if (X && !X->IsBeingDestroyed() && X->ComponentHasTag(FName(TEXT("BRRideOnPiece"))))
		{
			X->SetVisibility(false, true);
		}
	}
}

bool UBRDestructionSubsystem::FloatFixOn()
{
	return CVarFloatFix.GetValueOnGameThread() != 0;
}

namespace
{
constexpr float kUpNormalZ = 0.25f;   // contact normal (pointing at the piece) must be somewhat up to hold it
constexpr float kPenetratingNormalZ = -0.3f;   // a body sunk a little into the ground gets any depenetration direction but "pushed down" (something lies ON it)
constexpr float kSupportCm = 3.f;   // a piece touching something within this distance below it counts as supported

bool IsGhostComp(const UPrimitiveComponent* H)
{
	if (!H)
	{
		return true;
	}
	if (H->IsBeingDestroyed() || !H->IsRegistered() || !IsValid(H))
	{
		return true;
	}
	return false;
}
}   // namespace

bool UBRDestructionSubsystem::PieceSupported(UPrimitiveComponent* C, FString* Why, float* GapCm, bool* bOnStatic) const
{
	UWorld* W = GetWorld();
	if (GapCm)
	{
		*GapCm = -1.f;
	}
	if (!W || !C || !C->GetBodyInstance() || C->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
	{
		if (Why)
		{
			*Why = TEXT("no collision");
		}
		return false;
	}
	FComponentQueryParams P(SCENE_QUERY_STAT(BRFloatSupport));
	P.AddIgnoredComponent(C);
	P.bTraceComplex = false;
	const FVector Start = C->GetComponentLocation();
	TArray<FHitResult> Hits;
	W->ComponentSweepMulti(Hits, C, Start, Start - FVector(0.0, 0.0, 300.0), C->GetComponentQuat(), P);
	bool bOk = false;
	FString Best;
	float Gap = -1.f;
	if (bOnStatic)
	{
		*bOnStatic = false;
	}
	for (const FHitResult& H : Hits)
	{
		UPrimitiveComponent* Hc = H.GetComponent();
		if (!H.bBlockingHit || IsGhostComp(Hc) || H.Normal.Z < (H.bStartPenetrating ? kPenetratingNormalZ : kUpNormalZ))
		{
			continue;   // something that touches it from the side / above (a melon lying ON a plank) holds nothing up
		}
		const float D = H.bStartPenetrating ? 0.f : H.Distance;
		if (Gap < 0.f || D < Gap)
		{
			Gap = D;
			Best = FString::Printf(TEXT("%s/%s%s"), Hc->GetOwner() ? *Hc->GetOwner()->GetName() : TEXT("-"), *Hc->GetName(), Hc->IsVisible() && !Hc->bHiddenInGame ? TEXT("") : TEXT(" (hidden)"));
		}
		if (D <= kSupportCm)
		{
			bOk = true;
			if (bOnStatic && !Hc->IsSimulatingPhysics())
			{
				*bOnStatic = true;   // rests on the world / a kinematic thing, not on another body that may move or go
			}
		}
	}
	if (GapCm)
	{
		*GapCm = Gap;
	}
	if (Why)
	{
		*Why = Best;
	}
	return bOk;
}

// ─── wake ────────────────────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::WakeRegion(const FBox& WorldBox, float MarginCm)
{
	UWorld* W = GetWorld();
	if (!W || !WorldBox.IsValid || !FloatFixOn())
	{
		return 0;
	}
	const FBox B = WorldBox.ExpandBy(MarginCm);
	TArray<FOverlapResult> Ov;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatWake), false);
	W->OverlapMultiByObjectType(Ov, B.GetCenter(), FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllDynamicObjects), FCollisionShape::MakeBox(B.GetExtent()), Q);
	int32 N = 0;
	for (const FOverlapResult& R : Ov)
	{
		UPrimitiveComponent* C = R.GetComponent();
		if (USkeletalMeshComponent* Sk = Cast<USkeletalMeshComponent>(C); Sk && CVarFloatWakeSkel.GetValueOnGameThread() != 0 && !Sk->IsBeingDestroyed())
		{
			// W11 FLOAT: a sleeping ragdoll (or any simulating skeletal mesh) on the removed / dug support falls again;
			// kinematic (animated, standing) bodies and frozen GORE parts are not touched here
			if (Sk->IsSimulatingPhysics() && !Sk->IsAnyRigidBodyAwake())
			{
				Sk->WakeAllRigidBodies();
				++N;
			}
			continue;
		}
		if (!C || C->IsA<USkeletalMeshComponent>() || C->IsBeingDestroyed())
		{
			continue;
		}
		if (const int32* Di = DebrisIndex.Find(FObjectKey(C)); Di && Debris.IsValidIndex(*Di))
		{
			FDebris& D = Debris[*Di];
			D.bSlowLast = false;
			D.AsleepSince = -1.0;
			if (D.bFrozen)
			{
				C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
				C->SetSimulatePhysics(true);
				D.bFrozen = false;
				++N;
			}
		}
		if (C->IsSimulatingPhysics() && !C->RigidBodyIsAwake())
		{
			C->WakeAllRigidBodies();
			++N;
		}
	}
	N += UnbakeRegion(B, 48);
	FloatWoken += N;
	++FloatWakeCalls;
	return N;
}

// A baked crumb is a few triangles in a render-only cell mesh. When what it rested on goes away it must fall like any
// other piece: its triangles are cut out of the cell and come back through SpawnFragment as a normal debris piece.
bool UBRDestructionSubsystem::BakedTouches(const FBakedPiece& Bp) const
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return true;
	}
	FVector Ext = Bp.Box.GetExtent() * 0.9f + FVector(0.05f);
	Ext.Z += kSupportCm * 0.5f;   // reaches kSupportCm below the crumb's bottom
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatUnbake), false);
	return W->OverlapAnyTestByObjectType(Bp.Box.GetCenter() - FVector(0.0, 0.0, kSupportCm * 0.5f), FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeBox(Ext), Q);
}

int32 UBRDestructionSubsystem::UnbakeItem(const FIntVector& Key, int32 I)
{
	FBakeCell* Bcp = BakeCells.Find(Key);
	if (!Bcp || !Bcp->Items.IsValidIndex(I))
	{
		return 0;
	}
	FBakeCell& Bc = *Bcp;
	UDynamicMeshComponent* Cc = Bc.Comp.Get();
	if (!Cc)
	{
		return 0;
	}
	const FVector Origin = FVector(Key) * BRDestCfg::Get().BakeCellCm;
	int32 N = 0;
	{
		{
			FBakedPiece& Bp = Bc.Items[I];
			FDynamicMesh3 Piece;
			Piece.EnableAttributes();
			Piece.Attributes()->EnableMaterialID();
			Piece.Attributes()->SetNumUVLayers(1);
			FDynamicMeshUVOverlay* Pu = Piece.Attributes()->PrimaryUV();
			FDynamicMeshNormalOverlay* Pn = Piece.Attributes()->PrimaryNormals();
			FDynamicMeshMaterialAttribute* Pm = Piece.Attributes()->GetMaterialID();
			const FVector Centre = Bp.Box.GetCenter();
			Cc->EditMesh([&](FDynamicMesh3& Out)
			{
				const FDynamicMeshUVOverlay* Uv = Out.HasAttributes() ? Out.Attributes()->PrimaryUV() : nullptr;
				const FDynamicMeshNormalOverlay* Nm = Out.HasAttributes() ? Out.Attributes()->PrimaryNormals() : nullptr;
				for (int32 T = 0; T < Bp.Tris.Num(); ++T)
				{
					const int32 Ti = Bp.Tris[T];
					if (!Out.IsTriangle(Ti))
					{
						continue;
					}
					const FIndex3i Tv = Out.GetTriangle(Ti);
					const int32 A = Piece.AppendVertex(FVector(Out.GetVertex(Tv.A)) + Origin - Centre);
					const int32 B = Piece.AppendVertex(FVector(Out.GetVertex(Tv.B)) + Origin - Centre);
					const int32 Cv = Piece.AppendVertex(FVector(Out.GetVertex(Tv.C)) + Origin - Centre);
					const int32 Nt = Piece.AppendTriangle(A, B, Cv);
					if (Nt >= 0)
					{
						FVector2f U0(0, 0), U1(0, 0), U2(0, 0);
						if (Uv && Uv->IsSetTriangle(Ti))
						{
							Uv->GetTriElements(Ti, U0, U1, U2);
						}
						Pu->SetTriangle(Nt, FIndex3i(Pu->AppendElement(U0), Pu->AppendElement(U1), Pu->AppendElement(U2)));
						FVector3f N0, N1, N2;
						if (Nm && Nm->IsSetTriangle(Ti))
						{
							Nm->GetTriElements(Ti, N0, N1, N2);
						}
						else
						{
							N0 = N1 = N2 = FVector3f(Out.GetTriNormal(Ti));
						}
						Pn->SetTriangle(Nt, FIndex3i(Pn->AppendElement(N0), Pn->AppendElement(N1), Pn->AppendElement(N2)));
						Pm->SetValue(Nt, Bp.TriSlot.IsValidIndex(T) ? Bp.TriSlot[T] : 0);
					}
					Out.RemoveTriangle(Ti, true);
				}
			});
			Bc.Tris = Cc->GetMesh() ? Cc->GetMesh()->TriangleCount() : 0;
			FBRFragmentDesc Fd;
			Fd.MatId = Bp.MatId;
			Fd.Arch = Bp.Mat;
			for (const TWeakObjectPtr<UMaterialInterface>& M : Bp.PieceMats)
			{
				Fd.Materials.Add(M.Get());
			}
			Fd.MassKg = Bp.MassKg;
			Fd.Depth = Bp.Depth;
			Fd.bFx = false;
			if (Piece.TriangleCount() > 0)
			{
				SpawnFragment(MoveTemp(Piece), FTransform(Centre), FVector::ZeroVector, FVector::ZeroVector, Fd, true);
				++N;
			}
			--BakedPieces;
			++FloatUnbaked;
			--Bc.Pieces;
			Bc.Items.RemoveAtSwap(I);
		}
	}
	Cc->NotifyMeshUpdated();
	return N;
}

int32 UBRDestructionSubsystem::UnbakeAllForTest()
{
	int32 N = 0;
	TArray<FIntVector> Keys;
	BakeCells.GetKeys(Keys);
	for (const FIntVector& K : Keys)
	{
		while (BakeCells.Contains(K) && BakeCells[K].Items.Num() > 0 && N < 400)
		{
			const int32 Got = UnbakeItem(K, BakeCells[K].Items.Num() - 1);
			if (Got == 0 && BakeCells[K].Items.Num() > 0)
			{
				BakeCells[K].Items.Pop();   // could not be rebuilt: dropped
			}
			N += Got;
		}
	}
	return N;
}

int32 UBRDestructionSubsystem::UnbakeRegion(const FBox& Box, int32 MaxPieces)
{
	if (!GetWorld() || BakeCells.Num() == 0)
	{
		return 0;
	}
	int32 N = 0;
	TArray<FIntVector> Keys;
	BakeCells.GetKeys(Keys);
	for (const FIntVector& K : Keys)
	{
		FBakeCell* Bc = BakeCells.Find(K);
		for (int32 I = Bc ? Bc->Items.Num() - 1 : -1; I >= 0 && N < MaxPieces; --I)
		{
			if (Bc->Items[I].Box.Intersect(Box) && !BakedTouches(Bc->Items[I]))
			{
				N += UnbakeItem(K, I);
			}
		}
	}
	return N;
}

void UBRDestructionSubsystem::QueueWake(const FBox& WorldBox, float MarginCm)
{
	if (WorldBox.IsValid && FloatFixOn())
	{
		WakeQueue.Add(WorldBox.ExpandBy(MarginCm));
	}
}

void UBRDestructionSubsystem::TickWake()
{
	SupportChecksLeft = 96;   // per tick; sleep / freeze passes spend them (PieceSupported is a shape sweep)
	if (WakeQueue.Num() == 0)
	{
		return;
	}
	// merge boxes that overlap (a blast removing 100 crumbs is one query), at most 6 queries per tick
	TArray<FBox> Merged;
	for (const FBox& B : WakeQueue)
	{
		bool bDone = false;
		for (FBox& M : Merged)
		{
			if (M.Intersect(B))
			{
				M += B;
				bDone = true;
				break;
			}
		}
		if (!bDone)
		{
			Merged.Add(B);
		}
	}
	const int32 NQ = FMath::Min(6, Merged.Num());
	for (int32 I = 0; I < NQ; ++I)
	{
		WakeRegion(Merged[I], 0.f);
	}
	WakeQueue.Reset();
	for (int32 I = NQ; I < Merged.Num(); ++I)
	{
		WakeQueue.Add(Merged[I]);
	}
}

// ─── safety net ──────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionSubsystem::FloatNet()
{
	if (!FloatFixOn() || Debris.Num() + BakeCells.Num() == 0)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	int32 Checks = FMath::Min(SupportChecksLeft, 24);
	int32 Scanned = 0;
	const int32 N = Debris.Num();
	for (; Scanned < N && Checks > 0; ++Scanned)
	{
		FloatNetCursor = (FloatNetCursor + 1) % N;
		FDebris& D = Debris[FloatNetCursor];
		UDynamicMeshComponent* C = D.Comp.Get();
		if (!C || C->IsBeingDestroyed() || C->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
		{
			continue;
		}
		const bool bResting = D.bFrozen || (C->IsSimulatingPhysics() && !C->RigidBodyIsAwake());
		if (!bResting)
		{
			continue;
		}
		--Checks;
		--SupportChecksLeft;
		if (!PieceSupported(C))
		{
			D.bSlowLast = false;
			D.AsleepSince = -1.0;
			if (D.bFrozen)
			{
				C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
				C->SetSimulatePhysics(true);
				D.bFrozen = false;
			}
			C->WakeAllRigidBodies();
			++FloatNetWoken;
		}
	}
	// promoted piece records and loose rigid props (a hit plank, a cinder block): same test
	if (Checks > 0 && Damaged.Num() > 0)
	{
		for (int32 K = 0; K < Damaged.Num() && Checks > 0; ++K)
		{
			FloatNetRecCursor = (FloatNetRecCursor + 1) % Damaged.Num();
			const int32 R = FloatNetRecCursor;
			if (!Damaged.IsValidIndex(R) || Damaged[R].bDestroyed)
			{
				continue;
			}
			UDynamicMeshComponent* C = Damaged[R].Comp.Get();
			if (!C || C->IsBeingDestroyed() || !C->IsSimulatingPhysics() || C->RigidBodyIsAwake() || C->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
			{
				continue;
			}
			--Checks;
			--SupportChecksLeft;
			if (!PieceSupported(C))
			{
				C->WakeAllRigidBodies();
				++FloatNetWoken;
			}
		}
	}
	// baked crumbs: a few boxes per pass, round robin over the cells
	if (BakeCells.Num() > 0 && Checks > 0)
	{
		TArray<FIntVector> Keys;
		BakeCells.GetKeys(Keys);
		for (int32 K = 0; K < Keys.Num() && Checks > 0; ++K)
		{
			FloatNetBakeCursor = (FloatNetBakeCursor + 1) % Keys.Num();
			const FIntVector Key = Keys[FloatNetBakeCursor];
			FBakeCell& Bc = BakeCells[Key];
			const int32 Take = FMath::Min(Bc.Items.Num(), Checks);
			for (int32 I = 0; I < Take; ++I)
			{
				const int32 Idx = (FloatNetCursor + I * 5 + K) % FMath::Max(1, Bc.Items.Num());
				if (Bc.Items.IsValidIndex(Idx) && !BakedTouches(Bc.Items[Idx]))
				{
					FloatNetWoken += UnbakeItem(Key, Idx);
				}
			}
			Checks -= Take;
		}
	}
	(void)T0;
}

// ─── detector ────────────────────────────────────────────────────────────────────────────────────────────────────────
int32 UBRDestructionSubsystem::FloatCheck(bool bLog)
{
	const float TolCm = CVarFloatTol.GetValueOnGameThread();
	UWorld* W = GetWorld();
	if (!W)
	{
		return 0;
	}
	struct FRow
	{
		UPrimitiveComponent* C = nullptr;
		FString Cat, State, Under;
		float Gap = -1.f;
		bool bStaticSupport = false, bAwake = false;
		TArray<UPrimitiveComponent*> PieceSupports;
		bool bOk = false;
	};
	TArray<FRow> Rows;
	TMap<UPrimitiveComponent*, int32> RowOf;
	int32 NResting = 0, NAwake = 0, NSkipped = 0, NAwakeSlow = 0;
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		UPrimitiveComponent* C = *It;
		if (C->GetWorld() != W || !C->IsRegistered() || C->IsBeingDestroyed() || C->IsA<USkeletalMeshComponent>() || C->Mobility != EComponentMobility::Movable)
		{
			continue;
		}
		if (!C->IsA<UDynamicMeshComponent>() && !C->IsA<UStaticMeshComponent>() && !C->IsA<UShapeComponent>())   // (BOOM bodies are box / sphere shapes)
		{
			continue;
		}
		const int32* Di = DebrisIndex.Find(FObjectKey(C));
		const bool bDebris = Di && Debris.IsValidIndex(*Di);
		const bool bFrozen = bDebris && Debris[*Di].bFrozen;
		const bool bSim = C->IsSimulatingPhysics();
		if (!bSim && !bFrozen)
		{
			// physics wanted but never turned on: a piece that is not frozen, visible and collides but does not simulate
			const bool bWant = bDebris && !bFrozen && C->IsVisible() && C->GetCollisionEnabled() != ECollisionEnabled::NoCollision && !PendingBodies.ContainsByPredicate([C](const FPendingBody& P) { return P.Comp.Get() == C; });
			if (!bWant)
			{
				continue;
			}
		}
		FRow R;
		R.C = C;
		R.bAwake = bSim && C->RigidBodyIsAwake();
		const FString Owner = C->GetOwner() ? C->GetOwner()->GetClass()->GetName() : FString();
		const FString Name = C->GetName();
		if (bDebris || CompIndex.Contains(FObjectKey(C)))
		{
			R.Cat = TEXT("CORE");
		}
		else if (Owner.Contains(TEXT("Boom")) || Name.Contains(TEXT("Boom")) || Name.Contains(TEXT("Melon")))
		{
			R.Cat = TEXT("BOOM");
		}
		else if (Owner.Contains(TEXT("Coverage")) || Owner.Contains(TEXT("Tree")) || Name.Contains(TEXT("Tree")))
		{
			R.Cat = TEXT("COVERAGE");
		}
		else if (Owner.Contains(TEXT("Gore")) || Owner.Contains(TEXT("Human")) || Name.Contains(TEXT("Gore")))
		{
			R.Cat = TEXT("GORE");
		}
		else
		{
			R.Cat = TEXT("OTHER");
		}
		if (R.bAwake)
		{
			++NAwake;
			// awake but (almost) not moving: why does it not sleep? (FloatFix defers sleep of a piece with no support)
			if (bLog && bDebris && C->GetPhysicsLinearVelocity().SizeSquared() < FMath::Square(8.0))
			{
				FString Why;
				float Gap = -1.f;
				const bool bSup = PieceSupported(C, &Why, &Gap);
				UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT awake-slow [%s] %s supported=%d gap=%.1f at (%.0f %.0f %.0f) r=%.1f w=%.2f under=%s"), *R.Cat, *C->GetName(), bSup ? 1 : 0, Gap, C->Bounds.Origin.X, C->Bounds.Origin.Y,
				       C->Bounds.Origin.Z, C->Bounds.SphereRadius, C->GetPhysicsAngularVelocityInRadians().Size(), *Why);
				++NAwakeSlow;
			}
			continue;
		}
		R.State = bFrozen ? TEXT("frozen") : (bSim ? TEXT("asleep") : TEXT("physics-off"));
		++NResting;
		Rows.Add(MoveTemp(R));
		RowOf.Add(C, Rows.Num() - 1);
	}
	// support sweep
	for (FRow& R : Rows)
	{
		FComponentQueryParams P(SCENE_QUERY_STAT(BRFloatCheck));
		P.AddIgnoredComponent(R.C);
		P.bTraceComplex = false;
		TArray<FHitResult> Hits;
		const FVector Start = R.C->GetComponentLocation();
		W->ComponentSweepMulti(Hits, R.C, Start, Start - FVector(0.0, 0.0, 400.0), R.C->GetComponentQuat(), P);
		float Best = -1.f;
		for (const FHitResult& H : Hits)
		{
			UPrimitiveComponent* Hc = H.GetComponent();
			if (!H.bBlockingHit || !Hc || H.Normal.Z < (H.bStartPenetrating ? kPenetratingNormalZ : kUpNormalZ))
			{
				continue;
			}
			const float D = H.bStartPenetrating ? 0.f : H.Distance;
			const bool bGhost = IsGhostComp(Hc) || !Hc->IsVisible() || Hc->bHiddenInGame;
			const bool bPiece = Hc->IsSimulatingPhysics() || RowOf.Contains(Hc);
			if (Best < 0.f || D < Best)
			{
				Best = D;
				R.Under = FString::Printf(TEXT("%s/%s [%s%s]"), Hc->GetOwner() ? *Hc->GetOwner()->GetName() : TEXT("-"), *Hc->GetName(), bGhost ? TEXT("GHOST ") : TEXT(""), bPiece ? TEXT("piece") : *Hc->GetClass()->GetName());
			}
			if (D <= TolCm)
			{
				if (bGhost)
				{
					if (R.Under.IsEmpty() || D <= Best)
					{
						R.Under = FString::Printf(TEXT("%s/%s [GHOST hidden/dead %s]"), Hc->GetOwner() ? *Hc->GetOwner()->GetName() : TEXT("-"), *Hc->GetName(), *Hc->GetClass()->GetName());
					}
					continue;
				}
				if (bPiece)
				{
					R.PieceSupports.Add(Hc);
				}
				else
				{
					R.bStaticSupport = true;
				}
			}
		}
		R.Gap = Best;
	}
	// transitive: resting on a piece that is itself supported (or awake) is supported
	for (FRow& R : Rows)
	{
		R.bOk = R.bStaticSupport;
	}
	for (int32 Pass = 0; Pass < 16; ++Pass)
	{
		bool bChanged = false;
		for (FRow& R : Rows)
		{
			if (R.bOk)
			{
				continue;
			}
			for (UPrimitiveComponent* S : R.PieceSupports)
			{
				const int32* Si = RowOf.Find(S);
				if (!Si || Rows[*Si].bOk)
				{
					R.bOk = true;   // not a resting piece (awake, or a body we do not track): it holds it up
					bChanged = true;
					break;
				}
			}
		}
		if (!bChanged)
		{
			break;
		}
	}
	// VISUAL gap of pieces that carry a separate visual (BOOM: body = box / sphere / hull, the mesh rides on it): lowest vertex
	// of the visual vs lowest point of the body's shape; > 1 cm = the piece looks like it hovers although its body rests
	int32 VisN = 0, Vis1 = 0, Vis3 = 0;
	float VisMax = 0.f;
	for (const FRow& R : Rows)
	{
		const FBodyInstance* Bi = R.C->GetBodyInstance();
		if (!Bi || !Bi->IsValidBodyInstance())
		{
			continue;
		}
		const double BodyMinZ = Bi->GetBodyBounds().Min.Z;
		for (USceneComponent* Ch : R.C->GetAttachChildren())
		{
			const UDynamicMeshComponent* Dm = Cast<UDynamicMeshComponent>(Ch);
			const FDynamicMesh3* M = Dm ? Dm->GetMesh() : nullptr;
			if (!M || M->VertexCount() == 0)
			{
				continue;
			}
			const FTransform Xf = Dm->GetComponentTransform();
			double MinZ = TNumericLimits<double>::Max();
			for (const int32 Vi : M->VertexIndicesItr())
			{
				MinZ = FMath::Min(MinZ, Xf.TransformPosition(FVector(M->GetVertex(Vi))).Z);
			}
			const float Vg = static_cast<float>(MinZ - BodyMinZ);
			++VisN;
			Vis1 += Vg > 1.f ? 1 : 0;
			Vis3 += Vg > 3.f ? 1 : 0;
			VisMax = FMath::Max(VisMax, Vg);
			if (bLog && Vg > 1.f)
			{
				UE_LOG(LogBRFloat, Warning, TEXT("BRFLOAT visual hover [%s] %s: visual %.1f cm above its body's lowest point (r=%.1f)"), *R.Cat, *R.C->GetName(), Vg, R.C->Bounds.SphereRadius);
			}
		}
	}
	if (VisN > 0)
	{
		UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT visual gaps: %d pieces with a separate visual, %d > 1 cm, %d > 3 cm, max %.1f cm"), VisN, Vis1, Vis3, VisMax);
	}
	int32 NBad = 0, BadAsleep = 0, BadFrozen = 0, BadOff = 0, BadGhost = 0, G0 = 0, G1 = 0, G2 = 0, G3 = 0;
	for (const FRow& R : Rows)
	{
		if (R.Gap < 0.5f) { ++G0; } else if (R.Gap < 1.f) { ++G1; } else if (R.Gap < 3.f) { ++G2; } else { ++G3; }
	}
	TMap<FString, int32> ByCat;
	for (const FRow& R : Rows)
	{
		if (R.bOk)
		{
			if (CVarFloatVerbose.GetValueOnGameThread() != 0)
			{
				const FVector L = R.C->Bounds.Origin;
				UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT ok [%s] %s %s gap=%.1f at (%.0f %.0f %.0f) r=%.1f under=%s"), *R.Cat, *R.C->GetName(), *R.State, R.Gap, L.X, L.Y, L.Z, R.C->Bounds.SphereRadius, *R.Under);
			}
			continue;
		}
		++NBad;
		const bool bGhost = R.Under.Contains(TEXT("GHOST"));
		BadGhost += bGhost ? 1 : 0;
		BadAsleep += R.State == TEXT("asleep") ? 1 : 0;
		BadFrozen += R.State == TEXT("frozen") ? 1 : 0;
		BadOff += R.State == TEXT("physics-off") ? 1 : 0;
		ByCat.FindOrAdd(R.Cat) += 1;
		if (bLog)
		{
			const FVector L = R.C->Bounds.Origin;
			// what else is within 8 cm of its box (it may be wedged against / lying on something the downward sweep misses)
			FString Near;
			{
				TArray<FOverlapResult> Ov;
				FCollisionQueryParams Qn(SCENE_QUERY_STAT(BRFloatNear), false);
				Qn.AddIgnoredComponent(R.C);
				W->OverlapMultiByObjectType(Ov, L, FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeBox(R.C->Bounds.BoxExtent + FVector(8.0)), Qn);
				for (int32 K = 0; K < Ov.Num() && K < 4; ++K)
				{
					if (const UPrimitiveComponent* Oc = Ov[K].GetComponent())
					{
						Near += FString::Printf(TEXT(" %s/%s%s"), Oc->GetOwner() ? *Oc->GetOwner()->GetName() : TEXT("-"), *Oc->GetName(), Oc->IsVisible() ? TEXT("") : TEXT("(hidden)"));
					}
				}
			}
			UE_LOG(LogBRFloat, Warning, TEXT("BRFLOAT unsupported [%s] %s cause=%s%s gap=%.1f cm at (%.0f %.0f %.0f) r=%.1f under=%s near:%s"), *R.Cat, *R.C->GetName(), *R.State, bGhost ? TEXT("+ghost") : TEXT(""), R.Gap, L.X, L.Y,
			       L.Z, R.C->Bounds.SphereRadius, R.Under.IsEmpty() ? TEXT("nothing") : *R.Under, *Near);
		}
	}
	// baked crumbs have no body: their boxes are overlap-tested against the world
	int32 NBakedBad = 0, NBaked = 0;
	for (const TPair<FIntVector, FBakeCell>& K : BakeCells)
	{
		for (const FBakedPiece& Bp : K.Value.Items)
		{
			++NBaked;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatBaked), false);
			FVector Ext = Bp.Box.GetExtent() * 0.9f + FVector(0.05f);
			Ext.Z += TolCm * 0.5f;   // reaches TolCm below the crumb's bottom
			const bool bTouch = W->OverlapAnyTestByObjectType(Bp.Box.GetCenter() - FVector(0.0, 0.0, TolCm * 0.5f), FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeBox(Ext), Q);
			if (!bTouch)
			{
				++NBakedBad;
				if (bLog)
				{
					UE_LOG(LogBRFloat, Warning, TEXT("BRFLOAT unsupported [CORE] baked crumb cause=baked at (%.0f %.0f %.0f) r=%.1f"), Bp.Box.GetCenter().X, Bp.Box.GetCenter().Y, Bp.Box.GetCenter().Z, Bp.Box.GetExtent().Size());
				}
			}
		}
	}
	NBad += NBakedBad;
	FString Cats;
	for (const TPair<FString, int32>& K : ByCat)
	{
		Cats += FString::Printf(TEXT(" %s=%d"), *K.Key, K.Value);
	}
	UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT gaps (cm under resting pieces): <0.5 %d, <1 %d, <3 %d, >=3 or none %d"), G0, G1, G2, G3);
	UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT summary: resting %d (awake %d [%d slow], skipped %d) unsupported=%d (asleep %d, frozen %d, physics-off %d, ghost %d; baked %d of %d)%s | wakes %d bodies in %d calls, net woke %d, unbaked %d, sleep deferred %d, freeze deferred %d"),
	       NResting, NAwake, NAwakeSlow, NSkipped, NBad, BadAsleep, BadFrozen, BadOff, BadGhost, NBakedBad, NBaked, *Cats, FloatWoken, FloatWakeCalls, FloatNetWoken, FloatUnbaked, FloatSleepDeferred, FloatFreezeDeferred);
	return NBad;
}

// br.dest.FloatTest [n=5] [liftCm=60]: detector self-test -- n resting pieces are teleported up and put to sleep in the air
static FAutoConsoleCommandWithWorldAndArgs GBrDestFloatTest(TEXT("br.dest.FloatTest"), TEXT("br.dest.FloatTest [n=5] [liftCm=60]: lifts n sleeping pieces into the air and puts them to sleep there (detector self-test)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		if (!D)
		{
			return;
		}
		const int32 N = A.Num() > 0 ? FCString::Atoi(*A[0]) : 5;
		const float Lift = A.Num() > 1 ? FCString::Atof(*A[1]) : 60.f;
		TArray<UBRDestructionSubsystem::FPieceInfo> Ps;
		D->GetPieces(Ps, false);
		FVector Eye = FVector(1000.0, 330.0, 0.0);   // nearest to the first player's camera (or to the test spot)
		if (APlayerController* Pc = W->GetFirstPlayerController(); Pc && Pc->PlayerCameraManager)
		{
			Eye = Pc->PlayerCameraManager->GetCameraLocation() + Pc->PlayerCameraManager->GetCameraRotation().Vector() * 300.0;
		}
		Ps.Sort([&Eye](const UBRDestructionSubsystem::FPieceInfo& L, const UBRDestructionSubsystem::FPieceInfo& R) { return FVector::DistSquared(L.Centre, Eye) < FVector::DistSquared(R.Centre, Eye); });
		int32 K = 0;
		for (const UBRDestructionSubsystem::FPieceInfo& P : Ps)
		{
			if (K >= N)
			{
				break;
			}
			if (UPrimitiveComponent* C = P.Comp; C && C->IsSimulatingPhysics() && P.SpeedCmS < 10.f)
			{
				C->SetWorldLocation(C->GetComponentLocation() + FVector(0.0, 0.0, Lift), false, nullptr, ETeleportType::TeleportPhysics);
				C->PutRigidBodyToSleep();
				++K;
			}
		}
		UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT test: %d pieces lifted %.0f cm and put to sleep"), K, Lift);
	}));

// br.dest.FloatUnbake: every baked crumb comes back as a body (tests the unbake path)
static FAutoConsoleCommandWithWorldAndArgs GBrDestFloatUnbake(TEXT("br.dest.FloatUnbake"), TEXT("br.dest.FloatUnbake: every baked crumb comes back as a physics piece (unbake path test)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			const int32 N = D->UnbakeAllForTest();
			UE_LOG(LogBRFloat, Display, TEXT("BRFLOAT unbake test: %d crumbs back as bodies"), N);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrDestFloatCheck(TEXT("br.dest.FloatCheck"), TEXT("br.dest.FloatCheck [log=1]: every resting physics piece is checked for support (BRFLOAT lines + summary)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		bool bLog = true;
		for (const FString& S : A)
		{
			if (S.StartsWith(TEXT("log=")))
			{
				bLog = FCString::Atoi(*S.Mid(4)) != 0;
			}
		}
		if (UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr)
		{
			D->FloatCheck(bLog);
		}
	}));
