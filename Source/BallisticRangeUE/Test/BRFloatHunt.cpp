// W11 FLOAT: floating-object hunt (regression harness). The wave-5 detector (br.dest.FloatCheck) only looks at resting
// physics PIECES. This one looks at everything a player can see resting on something:
//  - every visible primitive (static / dynamic / skeletal meshes, grooms, cards, gore and slice pieces, blood meshes,
//    props, targets) whose lower part touches nothing and has a gap to whatever is under it;
//  - every instance of every instanced mesh (foliage, grass, pebbles, clutter, brass) with a gap to the ground under it;
//  - visible children of hidden / destroyed parents (hair, face, eyes left in the air);
//  - humans: the soles of their feet vs the ground under them;
//  - the wave-5 piece detector (br.dest.FloatCheck) as a sub-check.
// Console:
//  br.float.Hunt [at=x,y] [r=m] [tol=cm] [log=1] [inst=1] [lvl=0] [tag=name] [mark=0] [max=200] [skipcat=A,B]
//  br.float.Shots <dir> [max=8] [dist=cm] [mark=1]   screenshots of the last hunt's findings (camera at each one)
//  br.float.Look <i> [dist=cm]                        puts the camera on finding i
//  br.float.Level [tol=cm]                            whole-map layout scan (everything placed in the levels)
// Log lines: "BRFLOATHUNT <tag> find #i [CAT] ..." and "BRFLOATHUNT <tag> summary: ...".
#include "Components/DecalComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "DrawDebugHelpers.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"
#include "UnrealClient.h"
#include "WorldCollision.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFloatHunt, Log, All);

namespace BRFloatHunt
{
struct FFinding
{
	FString Cat, Name, Owner, Why;
	FVector At = FVector::ZeroVector;   // lowest point of the thing (where the gap starts)
	FVector Centre = FVector::ZeroVector;
	float Gap = -1.f;   // cm to what is under it (-1 = nothing within 10 m)
	float R = 0.f;
	TWeakObjectPtr<UPrimitiveComponent> C;
	int32 Inst = -1;
};

struct FOpts
{
	FVector2D At = FVector2D::ZeroVector;
	double RadiusCm = 0.0;   // 0 = everywhere
	float TolCm = 2.f;
	bool bLog = true, bInst = true, bLevel = false, bMark = false;
	int32 Max = 200;
	FString Tag = TEXT("hunt");
	TArray<FString> SkipCats;
	TArray<FString> FailCats;   // regression: any finding of these categories = FAIL
	float FailGapCm = 3.f;      // ... with a gap above this (or nothing under it)
};

static TArray<FFinding> GFind;
static FString GLastTag;

static bool InRange(const FOpts& O, const FVector& P)
{
	return O.RadiusCm <= 0.0 || FVector2D::DistSquared(FVector2D(P.X, P.Y), O.At) <= O.RadiusCm * O.RadiusCm;
}

static FString ClassName(const UObject* O)
{
	return O ? O->GetClass()->GetName() : FString(TEXT("-"));
}

static bool IsPlayerThing(const AActor* A, const UWorld* W)
{
	if (!A)
	{
		return false;
	}
	const APlayerController* Pc = W->GetFirstPlayerController();
	const APawn* P = Pc ? Pc->GetPawn() : nullptr;
	for (const AActor* X = A; X; X = X->GetAttachParentActor())
	{
		if (X == P || X == Pc || (Pc && X == Pc->PlayerCameraManager))
		{
			return true;
		}
	}
	return A->GetOwner() && (A->GetOwner() == P || A->GetOwner() == Pc);
}

// what the thing is, for the report (owner class / component class / names / mesh path)
static FString Categorize(const UPrimitiveComponent* C, const UStaticMesh* Sm)
{
	const AActor* A = C->GetOwner();
	const FString Oc = ClassName(A), Cc = ClassName(C), Cn = C->GetName(), An = A ? A->GetName() : FString();
	const FString Mp = Sm ? Sm->GetPathName() : FString();
	if (Cc.Contains(TEXT("Groom")))
	{
		return TEXT("HAIR");
	}
	if (Mp.Contains(TEXT("/ammo/")) || Mp.Contains(TEXT("_case")) || Mp.Contains(TEXT("Casing")) || Mp.Contains(TEXT("Brass")))
	{
		return TEXT("BRASS");
	}
	if (Oc.Contains(TEXT("BRHumanTarget")) || Cc.Contains(TEXT("BRMHFace")) || Oc.Contains(TEXT("Gore")) || Cn.Contains(TEXT("Gore")) || Cn.Contains(TEXT("Sever")) || Cn.Contains(TEXT("Slice")))
	{
		return Cc.Contains(TEXT("SkeletalMesh")) || Cc.Contains(TEXT("BRMHFace")) ? TEXT("HUMAN") : TEXT("GORE");
	}
	if (Cn.Contains(TEXT("Blood")) || Mp.Contains(TEXT("BRBlood")) || Oc.Contains(TEXT("Blood")))
	{
		return TEXT("BLOOD");
	}
	if (Oc.Contains(TEXT("Landscape")) || Cc.Contains(TEXT("Grass")) || Cc.Contains(TEXT("Landscape")))
	{
		return TEXT("GRASS");
	}
	if (Oc.Contains(TEXT("Terrain")) || An.Contains(TEXT("Terrain")))
	{
		return TEXT("TERRAIN");
	}
	if (Oc.Contains(TEXT("Boom")) || Cn.Contains(TEXT("Boom")) || An.Contains(TEXT("melon")) || An.Contains(TEXT("bet_")))
	{
		return TEXT("BOOM");
	}
	if (Oc.Contains(TEXT("Coverage")) || Oc.Contains(TEXT("Tree")) || Mp.Contains(TEXT("Tree")) || Mp.Contains(TEXT("/Veg")) || Mp.Contains(TEXT("Foliage")))
	{
		return TEXT("VEG");
	}
	if (Cc.Contains(TEXT("DynamicMesh")))
	{
		return TEXT("PIECE");
	}
	if (const ULevel* L = C->GetComponentLevel())
	{
		const FString Ln = L->GetOutermost()->GetName();
		if (Ln.Contains(TEXT("Clutter")) || Ln.Contains(TEXT("Detail")))
		{
			return TEXT("CLUTTER");
		}
	}
	if (An.StartsWith(TEXT("BR_")))
	{
		return TEXT("PROP");
	}
	return TEXT("LEVEL");
}

static bool BlocksSupport(const UPrimitiveComponent* Oc)
{
	if (!Oc || !Oc->IsRegistered() || Oc->IsBeingDestroyed() || Oc->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
	{
		return false;
	}
	// a trigger / overlap-only volume holds nothing up
	return Oc->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Block || Oc->GetCollisionResponseToChannel(ECC_PhysicsBody) == ECR_Block ||
	       Oc->GetCollisionResponseToChannel(ECC_WorldDynamic) == ECR_Block || Oc->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block;
}

// ground (anything blocking) under a point: hit distance below Z (cm), -1 = nothing within 10 m
// ground (anything blocking) under a point P (the thing's bottom): traced from TopZ (the thing's top: a partly buried thing
// starts its trace above the one-sided landscape). Gap in cm (0 = touching or buried), -1 = nothing within 10 m.
static float GapBelow(UWorld* W, const FVector& P, double TopZ, const FCollisionQueryParams& Q, FString* What = nullptr)
{
	FHitResult H;
	const FVector S(P.X, P.Y, FMath::Max(TopZ, P.Z) + 2.0);
	if (W->LineTraceSingleByChannel(H, S, P - FVector(0, 0, 1000.0), ECC_Visibility, Q))
	{
		if (What && H.GetComponent())
		{
			*What = FString::Printf(TEXT("%s/%s"), H.GetActor() ? *H.GetActor()->GetName() : TEXT("-"), *H.GetComponent()->GetName());
		}
		return FMath::Max(0.f, static_cast<float>(P.Z - H.ImpactPoint.Z));
	}
	return -1.f;
}

// something blocking touches the lower part of this box (from tol under its bottom up to a quarter of its height)?
static bool BottomTouches(UWorld* W, const FBox& B, float TolCm, const FCollisionQueryParams& Q, FString* What = nullptr, TArray<UPrimitiveComponent*>* Supports = nullptr,
                          const UPrimitiveComponent* SelfIsm = nullptr, int32 SelfItem = INDEX_NONE)
{
	const FVector E = B.GetExtent();
	const double H = FMath::Clamp(E.Z * 0.5, 0.5, 15.0);
	const FVector Ext(FMath::Max(E.X * 0.9, 0.3), FMath::Max(E.Y * 0.9, 0.3), (H + TolCm) * 0.5);
	const FVector Cen(B.GetCenter().X, B.GetCenter().Y, B.Min.Z - TolCm + Ext.Z);
	TArray<FOverlapResult> Ov;
	W->OverlapMultiByObjectType(Ov, Cen, FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), FCollisionShape::MakeBox(Ext), Q);
	bool bAny = false;
	for (const FOverlapResult& R : Ov)
	{
		if (SelfIsm && R.GetComponent() == SelfIsm && R.ItemIndex == SelfItem)
		{
			continue;   // the instance itself (other instances of its component do hold it: a stack of tyres)
		}
		if (BlocksSupport(R.GetComponent()))
		{
			if (What && !bAny)
			{
				*What = FString::Printf(TEXT("%s/%s"), R.GetActor() ? *R.GetActor()->GetName() : TEXT("-"), *R.GetComponent()->GetName());
			}
			bAny = true;
			if (!Supports)
			{
				return true;
			}
			Supports->AddUnique(R.GetComponent());
		}
	}
	return bAny;
}

// the thing rests only on damaged replacements (dynamic meshes that do not simulate): their physics may still be the
// ORIGINAL simple shapes; does the visible (complex) surface of any of them reach the thing's bottom?
static bool OnStaleCollision(const FBox& B, float TolCm, const TArray<UPrimitiveComponent*>& Sup, float& OutGap)
{
	OutGap = -1.f;
	if (Sup.Num() == 0)
	{
		return false;
	}
	for (const UPrimitiveComponent* S : Sup)
	{
		if (!S->IsA<UDynamicMeshComponent>() || S->IsSimulatingPhysics() || (S->GetOwner() && (ClassName(S->GetOwner()).Contains(TEXT("Terrain")) || S->GetOwner()->GetName().Contains(TEXT("Terrain")))))
		{
			return false;   // something else (ground incl. dug terrain tiles, a body, a static mesh) holds it
		}
	}
	const FVector E = B.GetExtent();
	const FVector2D Pts[5] = {{0, 0}, {-0.6, -0.6}, {0.6, -0.6}, {-0.6, 0.6}, {0.6, 0.6}};
	FCollisionQueryParams Qc(SCENE_QUERY_STAT(BRFloatHuntC), true);
	bool bHitAny = false;
	for (const FVector2D& P : Pts)
	{
		const FVector Pt(B.GetCenter().X + P.X * E.X, B.GetCenter().Y + P.Y * E.Y, B.Min.Z);
		for (UPrimitiveComponent* S : Sup)
		{
			FHitResult H;
			if (S->LineTraceComponent(H, Pt + FVector(0, 0, FMath::Max(2.0, E.Z)), Pt - FVector(0, 0, 200.0), Qc))
			{
				const float G = static_cast<float>(Pt.Z - H.ImpactPoint.Z);
				if (!bHitAny || G < OutGap)
				{
					OutGap = G;
				}
				bHitAny = true;
			}
		}
	}
	if (!bHitAny)
	{
		OutGap = -1.f;
		return true;
	}
	return OutGap > TolCm + 1.f;
}

static void Add(const FOpts& O, FFinding&& F)
{
	if (O.SkipCats.Contains(F.Cat))
	{
		return;
	}
	// W12 FLOAT: the terrain-dig patch tiles ARE the ground (the landscape under them is holed): "nothing under" / resting on
	// another patch is their normal state, not a floating thing (long1: 4-29 per hunt)
	if ((F.Cat == TEXT("TERRAIN") || F.Cat == TEXT("STALECOL")) && F.Owner.Contains(TEXT("TerrainPatches")))
	{
		return;
	}
	GFind.Add(MoveTemp(F));
}

// ─── primitives ──────────────────────────────────────────────────────────────────────────────────────────────────────
static int32 ScanPrims(UWorld* W, const FOpts& O, int32& NOrphan)
{
	int32 N = 0;
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		UPrimitiveComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || C->IsBeingDestroyed() || C->IsTemplate())
		{
			continue;
		}
		if (C->IsA<UInstancedStaticMeshComponent>())
		{
			continue;   // per instance below
		}
		const bool bMesh = C->IsA<UStaticMeshComponent>() || C->IsA<USkinnedMeshComponent>() || C->IsA<UDynamicMeshComponent>() || ClassName(C).Contains(TEXT("Groom"));
		if (!bMesh)
		{
			continue;
		}
		AActor* A = C->GetOwner();
		if (!C->IsVisible() || C->bHiddenInGame || (A && A->IsHidden()) || IsPlayerThing(A, W))
		{
			continue;
		}
		const FBox B = C->Bounds.GetBox();
		if (!B.IsValid || C->Bounds.SphereRadius > 800.0 || C->Bounds.SphereRadius < 0.2 || !InRange(O, B.GetCenter()))
		{
			continue;
		}
		const FString Cc = ClassName(C);
		if (Cc.Contains(TEXT("Landscape")) || Cc.Contains(TEXT("Water")) || Cc.Contains(TEXT("Sky")) || Cc.Contains(TEXT("Cloud")) || ClassName(A).Contains(TEXT("Sky")) || ClassName(A).Contains(TEXT("Lake")))
		{
			continue;
		}
		++N;
		if (C->ComponentHasTag(FName(TEXT("BRGoreHidden"))))
		{
			// hair that left with a severed head (BRGoreMH tags it) shown again on the body
			FFinding F;
			F.Cat = TEXT("HAIR");
			F.Name = C->GetName();
			F.Owner = A ? A->GetName() : TEXT("-");
			F.Why = FString::Printf(TEXT("visible %s that left with a severed head"), *Cc);
			F.At = FVector(B.GetCenter().X, B.GetCenter().Y, B.Min.Z);
			F.Centre = B.GetCenter();
			F.R = C->Bounds.SphereRadius;
			F.C = C;
			++NOrphan;
			Add(O, MoveTemp(F));
			continue;
		}
		// a visible child of a hidden / unregistered parent (hair / face / eyes / cards left behind)
		if (UPrimitiveComponent* Par = Cast<UPrimitiveComponent>(C->GetAttachParent()))
		{
			if (const USkeletalMeshComponent* Sp = Cast<USkeletalMeshComponent>(Par);
			    Sp && Sp->IsVisible() && !Sp->bHiddenInGame && Sp->IsRegistered() && !Cc.Contains(TEXT("Groom")) && !C->IsA<USkinnedMeshComponent>())
			{
				// rides on a body bone (wound plug, stump cap, cards): fine while it sits on the body (its physics bodies + 6 cm);
				// one hanging away from the body (a cap built in the wrong frame) is still checked below
				FBox Bb(ForceInit);
				for (const FBodyInstance* Bi : Sp->Bodies)
				{
					if (Bi && Bi->IsValidBodyInstance())
					{
						Bb += Bi->GetBodyBounds();
					}
				}
				if (Bb.IsValid && Bb.ExpandBy(6.0).Intersect(B))
				{
					continue;
				}
			}
			const bool bParHidden = !Par->IsRegistered() || Par->IsBeingDestroyed() || !Par->IsVisible() || Par->bHiddenInGame;
			if (!bParHidden && Par->IsA<USkinnedMeshComponent>() && Cc.Contains(TEXT("Groom")))
			{
				// W12 FLOAT: hair on a visible MetaHuman face rides that head: a gap under it means the head is above something
				// (a crouching / kneeling human: freg12b R3 flagged a live default human's brows 25 cm over its own knees)
				continue;
			}
			// the MetaHuman face hides the old head section on purpose and rides on the body: only flag a hidden parent whose
			// OWN parent chain has no visible mesh near the child
			if (bParHidden && Par->IsA<USkinnedMeshComponent>() && !C->IsA<USkinnedMeshComponent>() && Cc.Contains(TEXT("Groom")))
			{
				FFinding F;
				F.Cat = TEXT("HAIR");
				F.Name = C->GetName();
				F.Owner = A ? A->GetName() : TEXT("-");
				F.Why = FString::Printf(TEXT("visible %s on hidden parent %s"), *Cc, *Par->GetName());
				F.At = FVector(B.GetCenter().X, B.GetCenter().Y, B.Min.Z);
				F.Centre = B.GetCenter();
				F.R = C->Bounds.SphereRadius;
				F.C = C;
				++NOrphan;
				Add(O, MoveTemp(F));
				continue;
			}
		}
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatHunt), true);
		Q.AddIgnoredComponent(C);
		FString Under;
		TArray<UPrimitiveComponent*> Sup;
		if (BottomTouches(W, B, O.TolCm, Q, &Under, &Sup))
		{
			float Vg = -1.f;
			if (C->Mobility == EComponentMobility::Movable && OnStaleCollision(B, O.TolCm, Sup, Vg))
			{
				// held up by a damaged object's old collision: visibly over a hole / missing part of it
				FFinding F;
				F.Cat = TEXT("STALECOL");
				F.Name = C->GetName();
				F.Owner = A ? A->GetName() : TEXT("-");
				F.Why = FString::Printf(TEXT("%s rests on %s whose visible surface is %s below"), *Cc, *Under, Vg < 0.f ? TEXT("not") : *FString::Printf(TEXT("%.1f cm"), Vg));
				F.At = FVector(B.GetCenter().X, B.GetCenter().Y, B.Min.Z);
				F.Centre = B.GetCenter();
				F.Gap = Vg;
				F.R = C->Bounds.SphereRadius;
				F.C = C;
				Add(O, MoveTemp(F));
			}
			continue;
		}
		// nothing touches its lower part: the smallest gap under 5 points of its bottom
		const FVector E = B.GetExtent();
		float Gap = -1.f;
		FString What;
		const FVector2D Pts[5] = {{0, 0}, {-0.5, -0.5}, {0.5, -0.5}, {-0.5, 0.5}, {0.5, 0.5}};
		for (const FVector2D& P : Pts)
		{
			FString Wh;
			const float G = GapBelow(W, FVector(B.GetCenter().X + P.X * E.X, B.GetCenter().Y + P.Y * E.Y, B.Min.Z), B.Max.Z, Q, &Wh);
			if (G >= 0.f && (Gap < 0.f || G < Gap))
			{
				Gap = G;
				What = Wh;
			}
		}
		if (Gap >= 0.f && Gap <= O.TolCm)
		{
			continue;
		}
		if (!C->IsSimulatingPhysics())
		{
			// W12 FLOAT: a non-simulating thing overlapping a blocking static that rises above it hangs on / is mounted in it
			// (AR500 plates P_Targets_*_PlateMesh in their W3_Stand_steel_* frames, signs on posts): not floating (long1 / long2:
			// 4 plates 87-116 cm up, flagged before any shot too)
			TArray<FOverlapResult> Ov;
			FCollisionQueryParams Qo(SCENE_QUERY_STAT(BRFloatHuntHang), true);
			Qo.AddIgnoredComponent(C);
			W->OverlapMultiByChannel(Ov, B.GetCenter(), FQuat::Identity, ECC_Visibility, FCollisionShape::MakeBox(B.GetExtent() + FVector(40.0)), Qo);
			bool bMounted = false;
			for (const FOverlapResult& R : Ov)
			{
				const UPrimitiveComponent* Oc = R.GetComponent();
				const FBox Ob = Oc ? Oc->Bounds.GetBox() : FBox(ForceInit);
				// its frame: a static whose bounds enclose the thing's centre column, reach the ground and rise above it
				if (Oc && Oc->Mobility == EComponentMobility::Static && !ClassName(Oc).Contains(TEXT("Landscape")) && Ob.Max.Z > B.Max.Z + 2.0 && Ob.Min.Z < B.Min.Z - 20.0
				    && B.GetCenter().X > Ob.Min.X && B.GetCenter().X < Ob.Max.X && B.GetCenter().Y > Ob.Min.Y && B.GetCenter().Y < Ob.Max.Y && Ob.GetExtent().Size2D() < 400.0)
				{
					bMounted = true;   // a frame / post that reaches the ground and rises above the thing
					break;
				}
			}
			if (bMounted)
			{
				continue;
			}
		}
		FFinding F;
		F.Cat = Categorize(C, Cast<UStaticMeshComponent>(C) ? Cast<UStaticMeshComponent>(C)->GetStaticMesh() : nullptr);
		F.Name = C->GetName();
		F.Owner = A ? A->GetName() : TEXT("-");
		const bool bSim = C->IsSimulatingPhysics();
		F.Why = FString::Printf(TEXT("%s %s%s col=%d under=%s"), *Cc, bSim ? (C->RigidBodyIsAwake() ? TEXT("awake") : TEXT("asleep")) : TEXT("nophys"),
		                        C->GetAttachParent() ? *FString::Printf(TEXT(" att=%s"), *C->GetAttachParent()->GetName()) : TEXT(""), static_cast<int32>(C->GetCollisionEnabled()), What.IsEmpty() ? TEXT("nothing") : *What);
		F.At = FVector(B.GetCenter().X, B.GetCenter().Y, B.Min.Z);
		F.Centre = B.GetCenter();
		F.Gap = Gap;
		F.R = C->Bounds.SphereRadius;
		F.C = C;
		if (bSim && C->RigidBodyIsAwake())
		{
			continue;   // falling right now
		}
		Add(O, MoveTemp(F));
	}
	return N;
}

// ─── instances ───────────────────────────────────────────────────────────────────────────────────────────────────────
static int32 ScanInstances(UWorld* W, const FOpts& O)
{
	int32 N = 0;
	for (TObjectIterator<UInstancedStaticMeshComponent> It; It; ++It)
	{
		UInstancedStaticMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || C->IsTemplate() || !C->GetStaticMesh() || C->GetInstanceCount() == 0 || !C->IsVisible() || C->bHiddenInGame)
		{
			continue;
		}
		AActor* A = C->GetOwner();
		if (IsPlayerThing(A, W) || (A && A->IsHidden()))
		{
			continue;
		}
		if (O.RadiusCm > 0.0)
		{
			const FBox Cb = C->Bounds.GetBox();
			if (!Cb.IsValid || FVector2D::Distance(FVector2D(Cb.GetClosestPointTo(FVector(O.At.X, O.At.Y, Cb.GetCenter().Z))), O.At) > O.RadiusCm)
			{
				continue;
			}
		}
		const UStaticMesh* Sm = C->GetStaticMesh();
		const FBoxSphereBounds Mb = Sm->GetBounds();
		const FString Cat = Categorize(C, Sm);
		if (O.SkipCats.Contains(Cat))
		{
			continue;
		}
		if (Mb.SphereRadius > 600.0)
		{
			continue;
		}
		if (O.bLevel && (Sm->GetName().EndsWith(TEXT("_LOD1")) || Sm->GetName().EndsWith(TEXT("_LOD2")) || Sm->GetName().EndsWith(TEXT("_LOD3"))))
		{
			continue;   // far-distance stand-ins of the LOD0 instance at the same place (checked through LOD0)
		}
		// pivot at the mesh's base (grass, pebbles, props): the gap is the pivot's; else the lowest bound's
		const bool bBasePivot = FMath::Abs(Mb.GetBox().Min.Z) < FMath::Max(1.0, Mb.BoxExtent.Z * 0.15);
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatHuntI), true);
		Q.AddIgnoredComponent(C);
		const int32 Ni = C->GetInstanceCount();
		for (int32 I = 0; I < Ni; ++I)
		{
			FTransform Xf;
			if (!C->GetInstanceTransform(I, Xf, true))
			{
				continue;
			}
			if (Xf.GetScale3D().GetMin() < 0.02)
			{
				continue;   // hidden by scale (dug away / recycled)
			}
			const FVector P = Xf.GetLocation();
			if (!InRange(O, P))
			{
				continue;
			}
			++N;
			const FBox Ib = Mb.TransformBy(Xf).GetBox();
			// tumbled rocks: their lowest bound. W12 FLOAT: never above the lowest bound either -- level stones whose mesh reaches
			// below the pivot (namaqualand_stones_01_*: rendered resting on the ground) were reported 20-60 cm "floating"
			const double Z0 = bBasePivot && Xf.GetRotation().GetUpVector().Z > 0.9 ? FMath::Min(P.Z, Ib.Min.Z) : Ib.Min.Z;
			FHitResult H;
			// from 60 cm above (the ground may have risen), first hit downwards
			// every hit down the line: other instances of the SAME component (a stack of tyres, stones on stones) hold it too,
			// only this instance itself is skipped
			bool bHit = false;
			{
				TArray<FHitResult> Hs;
				FCollisionQueryParams Qm(SCENE_QUERY_STAT(BRFloatHuntIm), true);
				Qm.bIgnoreTouches = false;
				W->LineTraceMultiByObjectType(Hs, FVector(P.X, P.Y, FMath::Max(Z0 + 60.0, Ib.Max.Z + 5.0)), FVector(P.X, P.Y, Z0 - 1000.0), FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), Qm);
				for (const FHitResult& Hh : Hs)
				{
					if ((Hh.GetComponent() == C && Hh.Item == I) || !BlocksSupport(Hh.GetComponent()))
					{
						continue;
					}
					if (!bHit || Hh.ImpactPoint.Z > H.ImpactPoint.Z)
					{
						H = Hh;   // the highest thing under it
						bHit = true;
					}
					if (Hh.ImpactPoint.Z <= Z0 + 0.5)
					{
						break;
					}
				}
				if (bHit && H.ImpactPoint.Z > Z0 + 0.5)
				{
					// something above its bottom inside its own footprint (it sits IN another thing / is buried): supported
					H.ImpactPoint.Z = Z0;
				}
			}
			const float Gap = bHit ? static_cast<float>(Z0 - H.ImpactPoint.Z) : -1.f;
			if (bHit && Gap <= O.TolCm)
			{
				continue;   // on (or in) the ground / its support
			}
			// tall things (trees, posts) can stand with a corner in the air: a box test of the base before reporting
			FString Under;
			FCollisionQueryParams Qi(SCENE_QUERY_STAT(BRFloatHuntIb), true);
			if (bHit && BottomTouches(W, FBox(FVector(Ib.Min.X, Ib.Min.Y, Z0), FVector(Ib.Max.X, Ib.Max.Y, FMath::Max(Z0 + 1.0, Ib.Max.Z))), O.TolCm, Qi, &Under, nullptr, C, I))
			{
				continue;
			}
			FFinding F;
			F.Cat = Cat;
			F.Name = FString::Printf(TEXT("%s[%d] %s"), *C->GetName(), I, *Sm->GetName());
			F.Owner = A ? A->GetName() : TEXT("-");
			F.Why = FString::Printf(TEXT("%s instance%s under=%s"), *ClassName(C), bBasePivot ? TEXT(" base-pivot") : TEXT(""), bHit && H.GetComponent() ? *FString::Printf(TEXT("%s/%s"), H.GetActor() ? *H.GetActor()->GetName() : TEXT("-"), *H.GetComponent()->GetName()) : TEXT("nothing"));
			F.At = FVector(P.X, P.Y, Z0);
			F.Centre = Ib.GetCenter();
			F.Gap = Gap;
			F.R = Ib.GetExtent().Size();
			F.C = C;
			F.Inst = I;
			Add(O, MoveTemp(F));
		}
	}
	return N;
}

// ─── humans: soles vs ground ─────────────────────────────────────────────────────────────────────────────────────────
static int32 ScanHumans(UWorld* W, const FOpts& O)
{
	int32 N = 0;
	static const FName Feet[] = {TEXT("foot_l"), TEXT("foot_r"), TEXT("ball_l"), TEXT("ball_r")};
	for (TActorIterator<AActor> It(W); It; ++It)
	{
		AActor* A = *It;
		if (!A || !ClassName(A).Contains(TEXT("BRHumanTarget")) || !InRange(O, A->GetActorLocation()))
		{
			continue;
		}
		USkeletalMeshComponent* Body = Cast<USkeletalMeshComponent>(A->GetRootComponent());
		if (!Body)
		{
			Body = A->FindComponentByClass<USkeletalMeshComponent>();
		}
		if (!Body)
		{
			continue;
		}
		++N;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatHuntH), true);
		Q.AddIgnoredActor(A);
		float Lowest = 1e9f, LowGap = -1.f;
		FString LowBone;
		FVector LowAt = FVector::ZeroVector;
		for (const FName& Bn : Feet)
		{
			if (Body->GetBoneIndex(Bn) == INDEX_NONE)
			{
				continue;
			}
			const FVector P = Body->GetBoneLocation(Bn);
			// the body's own collision shape of the foot (sole = lowest point of the body), else the bone
			double MinZ = P.Z;
			if (const FBodyInstance* Bi = Body->GetBodyInstance(Bn))
			{
				if (Bi->IsValidBodyInstance())
				{
					MinZ = Bi->GetBodyBounds().Min.Z;
				}
			}
			FHitResult H;
			if (W->LineTraceSingleByChannel(H, FVector(P.X, P.Y, MinZ + 40.0), FVector(P.X, P.Y, MinZ - 500.0), ECC_Visibility, Q))
			{
				const float G = static_cast<float>(MinZ - H.ImpactPoint.Z);
				if (MinZ < Lowest)
				{
					Lowest = static_cast<float>(MinZ);
					LowGap = G;
					LowBone = Bn.ToString();
					LowAt = FVector(P.X, P.Y, MinZ);
				}
			}
		}
		if (LowGap > O.TolCm)
		{
			FFinding F;
			F.Cat = TEXT("HUMANFEET");
			F.Name = FString::Printf(TEXT("%s %s"), *A->GetName(), *LowBone);
			F.Owner = A->GetName();
			F.Why = FString::Printf(TEXT("lowest foot body %.1f cm above the ground (actor z %.1f)"), LowGap, A->GetActorLocation().Z);
			F.At = LowAt;
			F.Centre = LowAt + FVector(0, 0, 20);
			F.Gap = LowGap;
			F.R = 30.f;
			F.C = Body;
			Add(O, MoveTemp(F));
		}
		if (O.bLog)
		{
			UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT %s human %s lowest foot %s gap %.1f cm"), *O.Tag, *A->GetName(), *LowBone, LowGap);
		}
	}
	return N;
}

// layout scan: a placed thing whose bounds touch another visible mesh's bounds (a flag on its pole, a roof beam on its
// posts, a sign on its frame: often without collision) is held by it; things with nothing under them within 10 m are off
// the landscape (backdrop)
static int32 FilterLevel(UWorld* W)
{
	TArray<TPair<FBox, const UPrimitiveComponent*>> All;
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		const UPrimitiveComponent* C = *It;
		if (C && C->GetWorld() == W && C->IsRegistered() && C->IsVisible() && !C->IsA<UInstancedStaticMeshComponent>() && C->Bounds.SphereRadius < 3000.0 &&
		    (C->IsA<UStaticMeshComponent>() || C->IsA<USkinnedMeshComponent>() || C->IsA<UDynamicMeshComponent>()))
		{
			All.Add(TPair<FBox, const UPrimitiveComponent*>(C->Bounds.GetBox(), C));
		}
	}
	const int32 N0 = GFind.Num();
	GFind.RemoveAll([&All](const FFinding& F)
	{
		if (F.Gap < 0.f)
		{
			return true;
		}
		const UPrimitiveComponent* C = F.C.Get();
		if (!C || F.Inst >= 0)
		{
			return false;
		}
		const FBox B = C->Bounds.GetBox().ExpandBy(1.0);
		for (const TPair<FBox, const UPrimitiveComponent*>& O : All)
		{
			if (O.Value != C && O.Key.Intersect(B))
			{
				return true;
			}
		}
		return false;
	});
	return N0 - GFind.Num();
}

static void Run(UWorld* W, const FOpts& O)
{
	const double T0 = FPlatformTime::Seconds();
	GFind.Reset();
	GLastTag = O.Tag;
	int32 NOrphan = 0;
	const int32 NP = ScanPrims(W, O, NOrphan);
	const int32 NI = O.bInst ? ScanInstances(W, O) : 0;
	const int32 NH = ScanHumans(W, O);
	if (O.bLevel)
	{
		UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT %s layout filter: %d findings dropped (touching another mesh, or nothing under them within 10 m)"), *O.Tag, FilterLevel(W));
	}
	int32 NPieces = 0;
	if (UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
	{
		NPieces = D->FloatCheck(O.bLog);
	}
	// biggest / most visible first: gap x size
	GFind.Sort([](const FFinding& L, const FFinding& R) { return FMath::Max(L.Gap < 0 ? 300.f : L.Gap, 0.f) * FMath::Sqrt(FMath::Max(L.R, 1.f)) > FMath::Max(R.Gap < 0 ? 300.f : R.Gap, 0.f) * FMath::Sqrt(FMath::Max(R.R, 1.f)); });
	TMap<FString, int32> ByCat;
	for (int32 I = 0; I < GFind.Num(); ++I)
	{
		const FFinding& F = GFind[I];
		ByCat.FindOrAdd(F.Cat) += 1;
		if (O.bLog && I < O.Max)
		{
			UE_LOG(LogBRFloatHunt, Warning, TEXT("BRFLOATHUNT %s find #%d [%s] %s (%s) gap=%.1f cm at (%.0f %.0f %.0f) r=%.1f | %s"), *O.Tag, I, *F.Cat, *F.Name, *F.Owner, F.Gap, F.At.X, F.At.Y, F.At.Z, F.R, *F.Why);
		}
		if (O.bMark)
		{
			DrawDebugBox(W, F.Centre, FVector(FMath::Clamp(F.R, 3.f, 80.f)), FColor::Magenta, false, 30.f, 0, 0.6f);
		}
	}
	FString Cats;
	for (const TPair<FString, int32>& K : ByCat)
	{
		Cats += FString::Printf(TEXT(" %s=%d"), *K.Key, K.Value);
	}
	if (O.FailCats.Num() > 0)
	{
		int32 NFail = 0;
		for (const FFinding& F : GFind)
		{
			if (O.FailCats.Contains(F.Cat) && (F.Gap < 0.f || F.Gap > O.FailGapCm))
			{
				++NFail;
				UE_LOG(LogBRFloatHunt, Warning, TEXT("BRFLOATHUNT %s FAIL [%s] %s (%s) gap=%.1f cm at (%.0f %.0f %.0f)"), *O.Tag, *F.Cat, *F.Name, *F.Owner, F.Gap, F.At.X, F.At.Y, F.At.Z);
			}
		}
		UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT %s RESULT %s: %d floating things of %s (gap > %.0f cm)"), *O.Tag, NFail == 0 ? TEXT("PASS") : TEXT("FAIL"), NFail, *FString::Join(O.FailCats, TEXT(",")), O.FailGapCm);
	}
	UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT %s summary: %d primitives, %d instances, %d humans scanned%s; floating %d (%s) + orphan hair %d; physics pieces unsupported %d | %.1f ms"),
	       *O.Tag, NP, NI, NH, O.RadiusCm > 0 ? *FString::Printf(TEXT(" within %.0f m of (%.0f %.0f)"), O.RadiusCm / 100.0, O.At.X, O.At.Y) : TEXT(" (whole map)"), GFind.Num(), Cats.IsEmpty() ? TEXT("none") : *Cats.TrimStart(), NOrphan,
	       NPieces, (FPlatformTime::Seconds() - T0) * 1000.0);
}

static FOpts Parse(const TArray<FString>& A, UWorld* W)
{
	FOpts O;
	for (const FString& S : A)
	{
		FString K, V;
		if (!S.Split(TEXT("="), &K, &V))
		{
			continue;
		}
		if (K == TEXT("at") && V == TEXT("cam"))
		{
			// around what the camera looks at (8 m ahead, on the ground plane)
			if (const APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr; Pc && Pc->PlayerCameraManager)
			{
				const FVector L = Pc->PlayerCameraManager->GetCameraLocation() + Pc->PlayerCameraManager->GetCameraRotation().Vector().GetSafeNormal2D() * 800.0;
				O.At = FVector2D(L.X, L.Y);
			}
		}
		else if (K == TEXT("at"))
		{
			TArray<FString> P;
			V.ParseIntoArray(P, TEXT(","));
			if (P.Num() >= 2)
			{
				O.At = FVector2D(FCString::Atod(*P[0]), FCString::Atod(*P[1]));
			}
		}
		else if (K == TEXT("r")) { O.RadiusCm = FCString::Atod(*V) * 100.0; }
		else if (K == TEXT("tol")) { O.TolCm = FCString::Atof(*V); }
		else if (K == TEXT("log")) { O.bLog = FCString::Atoi(*V) != 0; }
		else if (K == TEXT("inst")) { O.bInst = FCString::Atoi(*V) != 0; }
		else if (K == TEXT("lvl")) { O.bLevel = FCString::Atoi(*V) != 0; }
		else if (K == TEXT("mark")) { O.bMark = FCString::Atoi(*V) != 0; }
		else if (K == TEXT("max")) { O.Max = FCString::Atoi(*V); }
		else if (K == TEXT("tag")) { O.Tag = V; }
		else if (K == TEXT("skipcat")) { V.ParseIntoArray(O.SkipCats, TEXT(",")); }
		else if (K == TEXT("fail")) { V.ParseIntoArray(O.FailCats, TEXT(",")); }
		else if (K == TEXT("failgap")) { O.FailGapCm = FCString::Atof(*V); }
	}
	return O;
}

static void LookAtFinding(UWorld* W, int32 I, float Dist)
{
	if (!W || !GFind.IsValidIndex(I))
	{
		return;
	}
	const FFinding& F = GFind[I];
	const float D = Dist > 0.f ? Dist : FMath::Clamp(F.R * 4.f + 60.f, 70.f, 450.f);
	// from the side the player came from (the camera's current side), slightly above
	FVector From = FVector(-1, 0, 0);
	if (const APlayerController* Pc = W->GetFirstPlayerController(); Pc && Pc->PlayerCameraManager)
	{
		From = (Pc->PlayerCameraManager->GetCameraLocation() - F.Centre).GetSafeNormal2D();
		if (From.IsNearlyZero())
		{
			From = FVector(-1, 0, 0);
		}
	}
	if (APlayerController* Pv = W->GetFirstPlayerController(); Pv && Pv->GetPawn() && Pv->GetViewTarget() != Pv->GetPawn())
	{
		Pv->SetViewTarget(Pv->GetPawn());   // a test camera (br.mhgore.Cam / br.gore.Cam) held the view
	}
	const FVector Tgt = FVector(F.Centre.X, F.Centre.Y, FMath::Lerp(F.At.Z, F.Centre.Z, 0.5));
	FVector Eye = Tgt + From * D + FVector(0, 0, D * 0.25f);
	{
		FHitResult Hg;
		FCollisionQueryParams Qg(SCENE_QUERY_STAT(BRFloatHuntCam), false);
		if (W->LineTraceSingleByChannel(Hg, Eye + FVector(0, 0, 500.0), Eye - FVector(0, 0, 500.0), ECC_Visibility, Qg))
		{
			Eye.Z = FMath::Max(Eye.Z, Hg.ImpactPoint.Z + 25.0);   // never under the ground
		}
	}
	GEngine->Exec(W, *FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, Tgt.X, Tgt.Y, Tgt.Z));
	UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT look #%d [%s] %s gap %.1f cm from %.0f cm"), I, *F.Cat, *F.Name, F.Gap, D);
}

// screenshots of findings: camera -> 0.7 s -> screenshot -> 0.5 s -> next
struct FShotJob
{
	TWeakObjectPtr<UWorld> W;
	FString Dir;
	int32 Max = 8, I = 0, Phase = 0;
	float Dist = 0.f;
	double Next = 0.0;
	bool bMark = true;
};
static void StartShots(UWorld* W, const FString& Dir, int32 Max, float Dist, bool bMark)
{
	TSharedRef<FShotJob> J = MakeShared<FShotJob>();
	J->W = W;
	J->Dir = Dir;
	J->Max = FMath::Min(Max, GFind.Num());
	J->Dist = Dist;
	J->bMark = bMark;
	J->Next = FPlatformTime::Seconds();
	UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT shots: %d of %d findings -> %s"), J->Max, GFind.Num(), *Dir);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([J](float) -> bool
	{
		UWorld* Wd = J->W.Get();
		if (!Wd || J->I >= J->Max || !GFind.IsValidIndex(J->I))   // W12 DEST: a newer br.float.Hunt reset GFind under a running shot job (crash: index 2 of 2)
		{
			return false;
		}
		const double Now = FPlatformTime::Seconds();
		if (Now < J->Next)
		{
			return true;
		}
		if (J->Phase == 0)
		{
			LookAtFinding(Wd, J->I, J->Dist);
			if (J->bMark && GFind.IsValidIndex(J->I))
			{
				const FFinding& F = GFind[J->I];
				DrawDebugBox(Wd, F.Centre, FVector(FMath::Clamp(F.R, 2.f, 60.f) * 1.1f), FColor::Magenta, false, 1.0f, 0, 0.3f);
			}
			J->Phase = 1;
			J->Next = Now + 0.8;
		}
		else
		{
			const FFinding& F = GFind[J->I];
			const FString P = FString::Printf(TEXT("%s/%s_%02d_%s.png"), *J->Dir, *GLastTag, J->I, *F.Cat);
			FScreenshotRequest::RequestScreenshot(P, true, false);
			UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT shot %s"), *P);
			J->Phase = 0;
			++J->I;
			J->Next = Now + 0.5;
		}
		return true;
	}), 0.0f);
}
// support-loss test: ground craters (br.terrain.Blast: crater only, no blast wave) right under resting things
static void DigUnder(UWorld* W, const FOpts& O, int32 MaxN, float Kg, const TArray<FString>& Cats)
{
	struct FSpot
	{
		FVector P;
		FString What;
		double D2;
	};
	TArray<FSpot> Spots;
	auto Consider = [&](const FVector& Bottom, double TopZ, const FString& Cat, const FString& What, const FCollisionQueryParams& Q)
	{
		if (!InRange(O, Bottom) || (Cats.Num() > 0 && !Cats.Contains(Cat)))
		{
			return;
		}
		FHitResult H;
		// from the thing's top (a body's / part's bounds reach below the one-sided landscape): the ground must be within
		// 8 cm under its bottom (or above it: bounds padded into the ground)
		if (!W->LineTraceSingleByChannel(H, FVector(Bottom.X, Bottom.Y, TopZ + 2.0), Bottom - FVector(0, 0, 8), ECC_Visibility, Q) || H.ImpactPoint.Z > Bottom.Z + 25.0)
		{
			return;   // not on the ground
		}
		const FString Hn = H.GetActor() ? ClassName(H.GetActor()) : FString();
		if (!(Hn.Contains(TEXT("Landscape")) || Hn.Contains(TEXT("Terrain")) || (H.GetComponent() && ClassName(H.GetComponent()).Contains(TEXT("Landscape")))))
		{
			return;   // resting on something else than the ground
		}
		Spots.Add({H.ImpactPoint, FString::Printf(TEXT("[%s] %s"), *Cat, *What), FVector2D::DistSquared(FVector2D(Bottom.X, Bottom.Y), O.At)});
	};
	for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
	{
		UPrimitiveComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || C->IsBeingDestroyed() || C->IsTemplate() || !C->IsVisible() || C->Mobility != EComponentMobility::Movable)
		{
			continue;
		}
		AActor* A = C->GetOwner();
		if (IsPlayerThing(A, W) || (C->Bounds.SphereRadius > 120.0 && !C->IsA<USkeletalMeshComponent>()))
		{
			continue;   // (a severed part's skeletal bounds are the whole body's: its physics bodies decide below)
		}
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatDig), true);
		Q.AddIgnoredComponent(C);
		if (A)
		{
			Q.AddIgnoredActor(A);
		}
		if (UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(C))
		{
			const FString Cat = Categorize(I, I->GetStaticMesh());
			if (Cat != TEXT("BRASS") || !I->GetStaticMesh())
			{
				continue;
			}
			for (int32 K = 0; K < I->GetInstanceCount(); ++K)
			{
				FTransform Xf;
				if (I->GetInstanceTransform(K, Xf, true))
				{
					const FBox Ib = I->GetStaticMesh()->GetBounds().TransformBy(Xf).GetBox();
					Consider(FVector(Ib.GetCenter().X, Ib.GetCenter().Y, Ib.Min.Z), Ib.Max.Z, Cat, FString::Printf(TEXT("%s[%d]"), *I->GetName(), K), Q);
				}
			}
			continue;
		}
		if (!(C->IsA<UStaticMeshComponent>() || C->IsA<USkinnedMeshComponent>() || C->IsA<UDynamicMeshComponent>()))
		{
			continue;
		}
		FBox B = C->Bounds.GetBox();
		if (const USkeletalMeshComponent* Sk = Cast<USkeletalMeshComponent>(C))
		{
			// a body / severed part: its physics bodies (the skeletal bounds are padded)
			FBox Bb(ForceInit);
			for (const FBodyInstance* Bi : Sk->Bodies)
			{
				if (Bi && Bi->IsValidBodyInstance())
				{
					Bb += Bi->GetBodyBounds();
				}
			}
			if (Bb.IsValid)
			{
				B = Bb;
			}
			if (!Bb.IsValid || Bb.GetExtent().Size() > 120.0)
			{
				continue;   // a whole standing body / no bodies: not a resting piece
			}
		}
		Consider(FVector(B.GetCenter().X, B.GetCenter().Y, B.Min.Z), B.Max.Z, Categorize(C, nullptr), FString::Printf(TEXT("%s/%s"), A ? *A->GetName() : TEXT("-"), *C->GetName()), Q);
	}
	Spots.Sort([](const FSpot& L, const FSpot& R) { return L.D2 < R.D2; });
	TArray<FVector> Done;
	for (const FSpot& S : Spots)
	{
		if (Done.Num() >= MaxN || Done.ContainsByPredicate([&S](const FVector& P) { return FVector::Dist2D(P, S.P) < 45.0; }))
		{
			continue;
		}
		Done.Add(S.P);
		GEngine->Exec(W, *FString::Printf(TEXT("br.terrain.Blast %.1f %.1f %.1f %.3f"), S.P.X, S.P.Y, S.P.Z, Kg));
		UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT dig under %s at (%.0f %.0f %.0f) %.2f kg"), *S.What, S.P.X, S.P.Y, S.P.Z, Kg);
	}
	UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATHUNT dig: %d craters under %d resting candidates"), Done.Num(), Spots.Num());
}
}   // namespace BRFloatHunt

static FAutoConsoleCommandWithWorldAndArgs GBrFloatDig(TEXT("br.float.DigUnder"),
	TEXT("br.float.DigUnder [at=x,y] [r=m] [n=8] [kg=0.15] [cats=GORE,HUMAN,BRASS,...]: W11 FLOAT support-loss test: ground craters under things resting on the ground"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W)
		{
			return;
		}
		const BRFloatHunt::FOpts O = BRFloatHunt::Parse(A, W);
		int32 N = 8;
		float Kg = 0.15f;
		TArray<FString> Cats;
		for (const FString& S : A)
		{
			if (S.StartsWith(TEXT("n="))) { N = FCString::Atoi(*S.Mid(2)); }
			else if (S.StartsWith(TEXT("kg="))) { Kg = FCString::Atof(*S.Mid(3)); }
			else if (S.StartsWith(TEXT("cats="))) { S.Mid(5).ParseIntoArray(Cats, TEXT(",")); }
		}
		BRFloatHunt::DigUnder(W, O, N, Kg, Cats);
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrFloatHunt(TEXT("br.float.Hunt"),
	TEXT("br.float.Hunt [at=x,y] [r=m] [tol=cm] [log=1] [inst=1] [lvl=0] [tag=name] [mark=0] [max=200] [skipcat=A,B]: W11 FLOAT hunt for floating things (primitives, instances, orphan hair, human feet, physics pieces)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (W)
		{
			BRFloatHunt::Run(W, BRFloatHunt::Parse(A, W));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrFloatLevel(TEXT("br.float.Level"),
	TEXT("br.float.Level [tol=cm] [max=N]: W11 FLOAT layout scan: everything the level files place, whole map"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (W)
		{
			BRFloatHunt::FOpts O = BRFloatHunt::Parse(A, W);
			O.bLevel = true;
			O.RadiusCm = 0.0;
			if (!A.ContainsByPredicate([](const FString& S) { return S.StartsWith(TEXT("tag=")); }))
			{
				O.Tag = TEXT("level");
			}
			BRFloatHunt::Run(W, O);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrFloatShots(TEXT("br.float.Shots"),
	TEXT("br.float.Shots <dir> [max=8] [dist=cm] [mark=1]: screenshots of the last hunt's findings"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 1)
		{
			return;
		}
		int32 Max = 8;
		float Dist = 0.f;
		bool bMark = true;
		for (const FString& S : A)
		{
			if (S.StartsWith(TEXT("max="))) { Max = FCString::Atoi(*S.Mid(4)); }
			else if (S.StartsWith(TEXT("dist="))) { Dist = FCString::Atof(*S.Mid(5)); }
			else if (S.StartsWith(TEXT("mark="))) { bMark = FCString::Atoi(*S.Mid(5)) != 0; }
		}
		BRFloatHunt::StartShots(W, A[0], Max, Dist, bMark);
	}));

// W12 FLOAT: what is at x,y: every hit of a downward trace per channel (complex and simple) + every visible primitive whose
// bounds contain the column (its collision state): finds visible surfaces with no / lower collision (a berm the hunt's
// ground trace passes through)
static FAutoConsoleCommandWithWorldAndArgs GBrFloatProbe(TEXT("br.float.Probe"),
	TEXT("br.float.Probe x y [top=z] [bottom=z]: traces down at x,y (Visibility / PhysicsBody / WorldStatic objects, complex and simple) and lists the visible primitives over that column"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (!W || A.Num() < 2)
		{
			return;
		}
		const double X = FCString::Atod(*A[0]), Y = FCString::Atod(*A[1]);
		double Top = 3000.0, Bottom = -3000.0;
		for (const FString& S : A)
		{
			if (S.StartsWith(TEXT("top="))) { Top = FCString::Atod(*S.Mid(4)); }
			if (S.StartsWith(TEXT("bottom="))) { Bottom = FCString::Atod(*S.Mid(7)); }
		}
		const FVector From(X, Y, Top), To(X, Y, Bottom);
		auto Dump = [&](const TCHAR* What, const TArray<FHitResult>& Hs)
		{
			FString Line;
			for (const FHitResult& H : Hs)
			{
				Line += FString::Printf(TEXT(" [%s/%s z=%.1f]"), H.GetActor() ? *H.GetActor()->GetName() : TEXT("-"), H.GetComponent() ? *H.GetComponent()->GetName() : TEXT("-"), H.ImpactPoint.Z);
			}
			UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATPROBE %.0f %.0f %s:%s"), X, Y, What, Line.IsEmpty() ? TEXT(" (nothing)") : *Line);
		};
		for (int32 Cx = 0; Cx < 2; ++Cx)
		{
			FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFloatProbe), Cx == 1);
			TArray<FHitResult> Hs;
			W->LineTraceMultiByObjectType(Hs, From, To, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllObjects), Q);
			Dump(Cx ? TEXT("all objects complex") : TEXT("all objects simple"), Hs);
			FHitResult H1;
			TArray<FHitResult> One;
			if (W->LineTraceSingleByChannel(H1, From, To, ECC_Visibility, Q)) { One.Add(H1); }
			Dump(Cx ? TEXT("Visibility complex") : TEXT("Visibility simple"), One);
			One.Reset();
			if (W->LineTraceSingleByChannel(H1, From, To, ECC_PhysicsBody, Q)) { One.Add(H1); }
			Dump(Cx ? TEXT("PhysicsBody complex") : TEXT("PhysicsBody simple"), One);
		}
		int32 N = 0;
		for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
		{
			UPrimitiveComponent* C = *It;
			if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->IsVisible() || C->Bounds.SphereRadius > 20000.0)
			{
				continue;
			}
			const FBox B = C->Bounds.GetBox();
			if (X < B.Min.X || X > B.Max.X || Y < B.Min.Y || Y > B.Max.Y || B.Max.Z < Bottom || B.Min.Z > Top)
			{
				continue;
			}
			if (Cast<UInstancedStaticMeshComponent>(C))
			{
				continue;   // instanced clutter: too many; the traces above name the instanced hits
			}
			const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C);
			UE_LOG(LogBRFloatHunt, Display, TEXT("BRFLOATPROBE %.0f %.0f prim %s/%s mesh %s z %.0f..%.0f collision %d profile %s vis %d phys %d complexAsSimple %d"), X, Y, C->GetOwner() ? *C->GetOwner()->GetName() : TEXT("-"),
			       *C->GetName(), Sm && Sm->GetStaticMesh() ? *Sm->GetStaticMesh()->GetName() : TEXT("-"), B.Min.Z, B.Max.Z, (int32)C->GetCollisionEnabled(), *C->GetCollisionProfileName().ToString(),
			       (int32)C->GetCollisionResponseToChannel(ECC_Visibility), (int32)C->GetCollisionResponseToChannel(ECC_PhysicsBody),
			       Sm && Sm->GetStaticMesh() && Sm->GetStaticMesh()->GetBodySetup() ? (int32)Sm->GetStaticMesh()->GetBodySetup()->CollisionTraceFlag : -1);
			if (++N > 40) { break; }
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBrFloatLook(TEXT("br.float.Look"),
	TEXT("br.float.Look <i> [dist=cm]: camera on finding i of the last hunt"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		BRFloatHunt::LookAtFinding(W, A.Num() > 0 ? FCString::Atoi(*A[0]) : 0, A.Num() > 1 ? FCString::Atof(*A[1]) : 0.f);
	}));

// br.float.Info <i>: details of finding i of the last hunt (instance transform, mesh bounds, cull distances, level)
static FAutoConsoleCommandWithWorldAndArgs GBrFloatInfo(TEXT("br.float.Info"),
	TEXT("br.float.Info <i>: details of finding i of the last hunt (transform, bounds, cull / draw distances, level)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		const int32 I = A.Num() > 0 ? FCString::Atoi(*A[0]) : 0;
		if (!BRFloatHunt::GFind.IsValidIndex(I))
		{
			return;
		}
		const BRFloatHunt::FFinding& F = BRFloatHunt::GFind[I];
		UPrimitiveComponent* C = F.C.Get();
		if (!C)
		{
			return;
		}
		FString S = FString::Printf(TEXT("BRFLOATHUNT info #%d [%s] %s owner %s level %s visible %d hiddenInGame %d ownerHidden %d LDMaxDraw %.0f cachedMaxDraw %.0f"), I, *F.Cat, *F.Name, *F.Owner,
		                            C->GetComponentLevel() ? *C->GetComponentLevel()->GetOutermost()->GetName() : TEXT("-"), C->IsVisible() ? 1 : 0, C->bHiddenInGame ? 1 : 0,
		                            C->GetOwner() && C->GetOwner()->IsHidden() ? 1 : 0, C->LDMaxDrawDistance, C->CachedMaxDrawDistance);
		if (UInstancedStaticMeshComponent* Is = Cast<UInstancedStaticMeshComponent>(C); Is && F.Inst >= 0)
		{
			FTransform Xf, Rel;
			Is->GetInstanceTransform(F.Inst, Xf, true);
			Is->GetInstanceTransform(F.Inst, Rel, false);
			const FBoxSphereBounds Mb = Is->GetStaticMesh() ? Is->GetStaticMesh()->GetBounds() : FBoxSphereBounds();
			S += FString::Printf(TEXT(" | inst %d world %s rel %s | mesh bounds origin %s extent %s | cull %d..%d | comp xf %s"), F.Inst, *Xf.ToHumanReadableString(), *Rel.GetLocation().ToCompactString(),
			                     *Mb.Origin.ToCompactString(), *Mb.BoxExtent.ToCompactString(), Is->InstanceStartCullDistance, Is->InstanceEndCullDistance, *Is->GetComponentTransform().ToHumanReadableString());
		}
		UE_LOG(LogBRFloatHunt, Display, TEXT("%s"), *S);
	}));
