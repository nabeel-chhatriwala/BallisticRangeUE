// COVERAGE: thin "cards" that need accumulating real holes: paper target faces and chain-link fabric. SURFACE's masked
// see-through holes (BRDamageSurface::AddPerforation) keep only 16 per component, so these get a dynamic-mesh copy of their
// geometry (the original stays as the hidden, colliding scoring / interception surface) and every hit cuts it on a worker:
//  - paper: BRMeshOps::ApplyDamage (soft, single sheet) punches the hole; holes closer than paper.tearLinkCm are joined by
//    BRMeshOps::TearAt (paper tears from a hole's rim toward the next one: the ligament between close holes is the
//    weakest path, e.g. ASTM D1938 trouser-tear energies of ~0.5 N cm/cm for 80 g/m2 paper vs the bullet's MJ/m2); a tear
//    that closes a loop frees a shred, which becomes a light fragment with high air drag (paper falls at ~1 m/s, it flutters);
//  - chain-link: ApplyDamage of a thin steel sheet at the cut (a small hole whose petals are the bent wire ends), clustered
//    cuts are torn into each other (the fabric unravels to the next knuckles) and the freed patch falls out.
#include "Destruction/BRCoverageImpl.h"
#if BRCOV_WIP

#include "Async/Async.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "MeshQueries.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Destruction/BRDamageSurface.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/MeshTransforms.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRRangeTargets.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCovCard, Log, All);

namespace BRCoverage
{
struct FCardWork
{
	uint8 Kind = 0;                 // 0 hole (ApplyDamage), 1 tear (TearAt)
	BRMeshOps::FLocalHit LH;        // card frame
	FVector3d From = FVector3d::Zero(), Dir = FVector3d::UnitX();
	double Len = 0.0;
	int32 Seed = 1;
};
struct FCardJob
{
	uint32 Gen = 0;
	int32 InVersion = 0;
	TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
	const UStaticMesh* Source = nullptr;   // first job: the master is built from its render data (immutable while loaded)
	FVector Scale = FVector::OneVector;
	TArray<FCardWork> Items;
	BRMeshOps::FMaterialParams Params;
	int32 InteriorId = 0;
	UE::Geometry::FDynamicMesh3 Render;
	bool bRender = false;
	TArray<UE::Geometry::FDynamicMesh3> Pieces;
	std::atomic<bool> bDone{false};
	double Ms = 0.0;
};
struct FCard
{
	TWeakObjectPtr<UStaticMeshComponent> Source;
	TWeakObjectPtr<UDynamicMeshComponent> Comp;
	TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Mesh;
	TArray<FCardWork> Queue;
	TSharedPtr<FCardJob, ESPMode::ThreadSafe> Job;
	int32 Version = 0;
	uint8 Kind = 0;                 // 0 paper, 1 wire
	FName MatId;
	EBRDestMat Arch = EBRDestMat::Soft;
	TArray<TWeakObjectPtr<UMaterialInterface>> Materials;
	int32 InteriorId = 0;
	TArray<FVector4> Holes;         // card frame xyz + radius (cm)
	bool bSourceVisible = true;
	int32 Hits = 0;
};
}

namespace
{
using FCovCard = BRCoverage::FCard;
using FCovCardWork = BRCoverage::FCardWork;
using FCovCardJob = BRCoverage::FCardJob;

double CovPNum(const TCHAR* Key, double Def)
{
	return BRCoverage::Num(*FString::Printf(TEXT("paper.%s"), Key), Def);
}

/** A torn-out paper shred: a ragged thin disc (both faces) in the card's local frame, interior (paper fibre) material. */
UE::Geometry::FDynamicMesh3 CovPaperShred(const FVector3d& C, const FVector3d& N, double R, int32 Seed, int32 MatSlot, double ThickCm)
{
	using namespace UE::Geometry;
	FDynamicMesh3 M;
	M.EnableAttributes();
	FDynamicMeshAttributeSet* At = M.Attributes();
	At->SetNumUVLayers(1);
	At->EnableMaterialID();
	FDynamicMeshNormalOverlay* No = At->PrimaryNormals();
	FDynamicMeshUVOverlay* Uv = At->GetUVLayer(0);
	FDynamicMeshMaterialAttribute* Mid = At->GetMaterialID();
	const FVector3d U = (FMath::Abs(N.Z) < 0.9 ? FVector3d::UnitZ() : FVector3d::UnitX()).Cross(N).GetSafeNormal();
	const FVector3d V = N.Cross(U);
	FRandomStream Rs(Seed);
	const int32 Ns = 9;
	TArray<FVector2d> Ring;
	for (int32 K = 0; K < Ns; ++K)
	{
		const double A = 2.0 * PI * (K + 0.35 * Rs.FRand()) / Ns;
		const double Rr = R * (0.55 + 0.45 * Rs.FRand());
		Ring.Add(FVector2d(FMath::Cos(A) * Rr, FMath::Sin(A) * Rr));
	}
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const double Sg = Side == 0 ? 1.0 : -1.0;
		const FVector3d Off = N * (0.5 * ThickCm * Sg);
		const int32 V0 = M.AppendVertex(C + Off);
		const int32 N0 = No->AppendElement(FVector3f(N * Sg));
		const int32 U0 = Uv->AppendElement(FVector2f(0.5f, 0.5f));
		TArray<int32> Vr, Nr, Ur;
		for (const FVector2d& Q : Ring)
		{
			Vr.Add(M.AppendVertex(C + Off + U * Q.X + V * Q.Y));
			Nr.Add(No->AppendElement(FVector3f(N * Sg)));
			Ur.Add(Uv->AppendElement(FVector2f(0.5f + static_cast<float>(Q.X / (2.0 * R)), 0.5f + static_cast<float>(Q.Y / (2.0 * R)))));
		}
		for (int32 K = 0; K < Ns; ++K)
		{
			const int32 K1 = (K + 1) % Ns;
			// UE winding: outward = (C - A) x (B - A); the ring runs counter-clockwise about N
			const FIndex3i T = Side == 0 ? FIndex3i(V0, Vr[K1], Vr[K]) : FIndex3i(V0, Vr[K], Vr[K1]);
			const int32 Tid = M.AppendTriangle(T);
			if (Tid < 0)
			{
				continue;
			}
			No->SetTriangle(Tid, Side == 0 ? FIndex3i(N0, Nr[K1], Nr[K]) : FIndex3i(N0, Nr[K], Nr[K1]));
			Uv->SetTriangle(Tid, Side == 0 ? FIndex3i(U0, Ur[K1], Ur[K]) : FIndex3i(U0, Ur[K], Ur[K1]));
			Mid->SetValue(Tid, MatSlot);
		}
	}
	return M;
}

void CovRunCardJob(FCovCardJob& J)
{
	const double T0 = FPlatformTime::Seconds();
	if (!J.Mesh.IsValid())
	{
		J.Mesh = MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>();
		if (!J.Source || !BRCoverage::MeshFromStaticMesh(J.Source, 200000, *J.Mesh))
		{
			J.bDone = true;
			return;
		}
		MeshTransforms::Scale(*J.Mesh, FVector3d(J.Scale), FVector3d::ZeroVector, true);
	}
	UE::Geometry::FDynamicMesh3& M = *J.Mesh;
	for (const FCovCardWork& W : J.Items)
	{
		BRMeshOps::FResult R;
		if (W.Kind == 0)
		{
			R = BRMeshOps::ApplyDamage(M, J.Params, W.LH, J.InteriorId);
		}
		else
		{
			R = BRMeshOps::TearAt(M, J.Params, W.From, W.Dir, W.Len, J.InteriorId, W.Seed);
		}
		for (UE::Geometry::FDynamicMesh3& P : R.Pieces)
		{
			if (P.TriangleCount() > 0)
			{
				J.Pieces.Add(MoveTemp(P));
			}
		}
	}
	J.Render = M;
	J.bRender = true;
	J.Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
}
}

BRCoverage::FCard* UBRCoverageSubsystem::CardFor(UStaticMeshComponent* C, uint8 Kind, FName MatId)
{
	if (!C || !C->GetStaticMesh() || C->IsA<UInstancedStaticMeshComponent>())
	{
		return nullptr;
	}
	TSharedPtr<BRCoverage::FCard>& Cd = Cards.FindOrAdd(FObjectKey(C));
	if (!Cd.IsValid())
	{
		Cd = MakeShared<BRCoverage::FCard>();
		Cd->Source = C;
		Cd->Kind = Kind;
		const FBRMaterialDef& Def = BRData::ResolveMaterial(MatId, Kind == 0 ? EBRDestMat::Soft : EBRDestMat::SheetMetal);
		Cd->MatId = Def.Id;
		Cd->Arch = Def.Archetype;
		for (int32 K = 0; K < FMath::Max(1, C->GetNumMaterials()); ++K)
		{
			Cd->Materials.Add(C->GetMaterial(K));
		}
		Cd->InteriorId = Cd->Materials.Num();
		Cd->Materials.Add(nullptr);
		Cd->bSourceVisible = C->IsVisible();
	}
	return Cd.Get();
}

void UBRCoverageSubsystem::EnqueueCard(BRCoverage::FCard& Cd, BRCoverage::FCardWork&& W)
{
	Cd.Queue.Add(MoveTemp(W));
	if (!Cd.Job.IsValid())
	{
		LaunchCardJob(Cd);
	}
}

void UBRCoverageSubsystem::LaunchCardJob(BRCoverage::FCard& Cd)
{
	UStaticMeshComponent* S = Cd.Source.Get();
	if (Cd.Job.IsValid() || Cd.Queue.Num() == 0 || !S)
	{
		return;
	}
	TSharedPtr<FCovCardJob, ESPMode::ThreadSafe> J = MakeShared<FCovCardJob, ESPMode::ThreadSafe>();
	J->Gen = Gen;
	J->InVersion = Cd.Version;
	J->Mesh = MoveTemp(Cd.Mesh);
	J->Source = S->GetStaticMesh();
	J->Scale = S->GetComponentScale();
	J->Items = MoveTemp(Cd.Queue);
	Cd.Queue.Reset();
	J->Params = BRMeshOps::ResolveParams(Cd.Arch, Cd.MatId);
	J->InteriorId = Cd.InteriorId;
	Cd.Job = J;
	CardJobs.AddUnique(FObjectKey(S));
	Async(EAsyncExecution::ThreadPool, [J]()
	{
		CovRunCardJob(*J);
		J->bDone = true;
	});
}

void UBRCoverageSubsystem::TickCards()
{
	UWorld* World = GetWorld();
	for (int32 K = CardJobs.Num() - 1; K >= 0; --K)
	{
		TSharedPtr<BRCoverage::FCard>* Cp = Cards.Find(CardJobs[K]);
		if (!Cp || !Cp->IsValid() || !(*Cp)->Job.IsValid())
		{
			CardJobs.RemoveAt(K);
			continue;
		}
		FCovCard& Cd = **Cp;
		if (!Cd.Job->bDone)
		{
			continue;
		}
		CardJobs.RemoveAt(K);
		TSharedPtr<FCovCardJob, ESPMode::ThreadSafe> J = MoveTemp(Cd.Job);
		UStaticMeshComponent* S = Cd.Source.Get();
		if (J->Gen != Gen || !S || !J->bRender)
		{
			continue;
		}
		Cd.Mesh = J->Mesh;
		++Cd.Version;
		const FTransform Frame(S->GetComponentRotation(), S->GetComponentLocation());
		UDynamicMeshComponent* C = Cd.Comp.Get();
		if (!C)
		{
			// the damageable copy: rendered, no collision (the hidden original keeps scoring / wire interception)
			AActor* Owner = S->GetOwner();
			UObject* Outer = Owner ? static_cast<UObject*>(Owner) : static_cast<UObject*>(GetHost());
			C = NewObject<UDynamicMeshComponent>(Outer, MakeUniqueObjectName(Outer, UDynamicMeshComponent::StaticClass(), FName(TEXT("CovCard"))), RF_Transient);
			C->SetMobility(EComponentMobility::Movable);
			TArray<UMaterialInterface*> Mats;
			for (const TWeakObjectPtr<UMaterialInterface>& Mi : Cd.Materials)
			{
				Mats.Add(Mi.Get());
			}
			if (Mats.IsValidIndex(Cd.InteriorId))
			{
				Mats[Cd.InteriorId] = BRDamageSurface::InteriorMaterial(BRData::ResolveMaterial(Cd.MatId, Cd.Arch), C);
				Cd.Materials[Cd.InteriorId] = Mats[Cd.InteriorId];
			}
			const bool bTan = J->Render.HasAttributes() && J->Render.Attributes()->HasTangentSpace();
			C->bDeferCollisionUpdates = true;
			C->SetMesh(MoveTemp(J->Render));
			C->SetTangentsType(bTan ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
			C->ConfigureMaterialSet(Mats);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetCastShadow(S->CastShadow);
			C->SetWorldTransform(Frame);
			UBRDestructionSubsystem::SetupDrawPath(C, false);
			C->RegisterComponent();
			if (Owner)
			{
				Owner->AddInstanceComponent(C);
			}
			Owned.Add(C);
			Cd.Comp = C;
			S->SetVisibility(false);   // collision stays: scoring (paper) / interception (wire) keep using it
		}
		else
		{
			*C->GetMesh() = MoveTemp(J->Render);
			C->NotifyMeshUpdated();
		}
		// freed patches: paper shreds flutter down (high drag), fabric patches drop
		UBRDestructionSubsystem* D = World ? World->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		const FBRMaterialDef& Def = BRData::ResolveMaterial(Cd.MatId, Cd.Arch);
		for (UE::Geometry::FDynamicMesh3& P : J->Pieces)
		{
			const UE::Geometry::FAxisAlignedBox3d Bb = P.GetBounds();
			const FVector Ctr = Frame.TransformPosition(FVector(Bb.Center()));
			const double Area = UE::Geometry::TMeshQueries<UE::Geometry::FDynamicMesh3>::GetVolumeArea(P).Y * 0.5;
			bool bBody = false;
			if (D && Bb.MaxDim() >= CovPNum(TEXT("minShredCm"), 1.0))
			{
				FBRFragmentDesc Fd;
				Fd.MatId = Def.Id;
				Fd.Arch = Def.Archetype;
				for (const TWeakObjectPtr<UMaterialInterface>& Mi : Cd.Materials)
				{
					Fd.Materials.Add(Mi.Get());
				}
				Fd.InteriorSlot = Cd.InteriorId;
				// paper 80 g/m2 (+ card backing if the face is modelled with thickness); steel fabric ~ 1.5 kg/m2 (2" 9 ga)
				Fd.MassKg = static_cast<float>(FMath::Max(0.0005, Area * 1e-4 * (Cd.Kind == 0 ? CovPNum(TEXT("arealKgM2"), 0.4) : 1.5)));
				Fd.bShell = true;
				Fd.WallCm = Cd.Kind == 0 ? 0.03f : 0.376f;
				Fd.bFx = false;
				const FVector V = FVector(FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f), 0.5f) * 60.f;
				const FVector W = FVector(FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f)) * 6.f;
				if (UDynamicMeshComponent* Pc = D->SpawnFragment(MoveTemp(P), Frame, V, W, Fd, true))
				{
					if (Cd.Kind == 0)
					{
						// paper: terminal speed ~ g / k ~ 1-2 m/s, tumbling
						Pc->SetLinearDamping(static_cast<float>(CovPNum(TEXT("shredLinearDamping"), 5.0)));
						Pc->SetAngularDamping(static_cast<float>(CovPNum(TEXT("shredAngularDamping"), 0.8)));
					}
					bBody = true;
				}
			}
			if (!bBody)
			{
				if (UBRFxSubsystem* Fx = World ? World->GetSubsystem<UBRFxSubsystem>() : nullptr)
				{
					Fx->SpawnDebrisParticles(Def.Id, static_cast<uint8>(Def.Archetype), Ctr, FVector(0, 0, 50), static_cast<float>(FMath::Max(0.5, Bb.MaxDim())), 2);
				}
			}
		}
		if (J->Pieces.Num() > 0)
		{
			UE_LOG(LogBRCovCard, Log, TEXT("BRCOV card %s: %d piece(s) torn out, mesh %d tris, worker %.1f ms"), S->GetOwner() ? *S->GetOwner()->GetName() : *S->GetName(),
			       J->Pieces.Num(), Cd.Comp.IsValid() ? Cd.Comp->GetMesh()->TriangleCount() : 0, J->Ms);
		}
		LaunchCardJob(Cd);
	}
}

// A paper target scores against its original component only while the frame stands.
// Preserve the punched sheet on the falling backing. Retire any pending card job
// so a late render update cannot bring a second sheet back at the old position.
void UBRCoverageSubsystem::DropPaper(UStaticMeshComponent* Sheet, UDynamicMeshComponent* Body)
{
	const FObjectKey Key(Sheet);
	const TSharedPtr<FCovCard> Card = Cards.FindRef(Key);
	CardJobs.Remove(Key);
	Cards.Remove(Key);
	UPrimitiveComponent* Rider = Card ? Card->Comp.Get() : nullptr;
	Sheet->SetVisibility(false);
	Sheet->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	if (!Body)
	{
		if (Rider)
		{
			Rider->DestroyComponent();
		}
		return;
	}
	if (!Rider)
	{
		UStaticMeshComponent* Copy = NewObject<UStaticMeshComponent>(Body->GetOwner(), NAME_None, RF_Transient);
		Copy->SetMobility(EComponentMobility::Movable);
		Copy->SetStaticMesh(Sheet->GetStaticMesh());
		for (int32 I = 0; I < Sheet->GetNumMaterials(); ++I)
		{
			Copy->SetMaterial(I, Sheet->GetMaterial(I));
		}
		Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Copy->SetWorldTransform(Sheet->GetComponentTransform());
		Copy->RegisterComponent();
		Owned.Add(Copy);
		Rider = Copy;
	}
	Rider->ComponentTags.Add(TEXT("BRRideOnPiece"));
	Rider->AttachToComponent(Body, FAttachmentTransformRules::KeepWorldTransform);
	TArray<USceneComponent*> Marks;
	Sheet->GetChildrenComponents(false, Marks);
	for (USceneComponent* Mark : Marks)
	{
		if (Mark && Mark->IsA<UDecalComponent>())
		{
			Mark->AttachToComponent(Body, FAttachmentTransformRules::KeepWorldTransform);
		}
	}
	UE_LOG(LogBRCovCard, Log, TEXT("BRCOV paper %s attached to falling frame (%d holes), scoring collision off"),
	       *Sheet->GetOwner()->GetName(), Card ? Card->Holes.Num() : 0);
}

void UBRCoverageSubsystem::RestoreCards()
{
	for (TPair<FObjectKey, TSharedPtr<BRCoverage::FCard>>& Kv : Cards)
	{
		FCovCard& Cd = *Kv.Value;
		if (UDynamicMeshComponent* C = Cd.Comp.Get())
		{
			C->DestroyComponent();
		}
		if (UStaticMeshComponent* S = Cd.Source.Get())
		{
			S->SetVisibility(Cd.bSourceVisible);
		}
	}
	Cards.Reset();
	CardJobs.Reset();
}

bool UBRCoverageSubsystem::IsInCardHole(const UPrimitiveComponent* C, const FVector& PointCm) const
{
	const TSharedPtr<BRCoverage::FCard>* Cp = C ? Cards.Find(FObjectKey(C)) : nullptr;
	if (!Cp || !Cp->IsValid())
	{
		return false;
	}
	const FTransform F(C->GetComponentRotation(), C->GetComponentLocation());
	const FVector L = F.InverseTransformPosition(PointCm);
	for (const FVector4& H : (*Cp)->Holes)
	{
		if (FVector::DistSquared(L, FVector(H.X, H.Y, H.Z)) < FMath::Square(H.W))
		{
			return true;
		}
	}
	return false;
}

void UBRCoverageSubsystem::CardHole(BRCoverage::FCard& Cd, const FHitResult& Hit, const FBRDestHit& B, const FBRPenetration& Pen, float HoleRadiusCm, float SheetCm,
                                   float LinkCm, int32 Seed)
{
	UStaticMeshComponent* S = Cd.Source.Get();
	if (!S)
	{
		return;
	}
	const FTransform F(S->GetComponentRotation(), S->GetComponentLocation());
	const FVector3d P(F.InverseTransformPosition(FVector(Hit.ImpactPoint)));
	const FVector3d D(F.InverseTransformVectorNoScale(B.Dir.GetSafeNormal()));
	FVector3d N(F.InverseTransformVectorNoScale(FVector(Hit.ImpactNormal)));
	if (N.Dot(D) > 0.0)
	{
		N = -N;
	}
	FCovCardWork W;
	W.Kind = 0;
	W.LH.Point = P;
	W.LH.Normal = N.GetSafeNormal();
	W.LH.Dir = D.GetSafeNormal();
	W.LH.World = B;
	W.LH.Pen = Pen;
	W.LH.Pen.bPerforates = true;
	W.LH.Pen.EntryRadiusCm = HoleRadiusCm;
	W.LH.Pen.ExitRadiusCm = HoleRadiusCm;
	W.LH.ThicknessCm = SheetCm;
	W.LH.Seed = Seed;
	W.LH.bSkipDish = true;
	W.LH.UpLocal = FVector3d(F.InverseTransformVectorNoScale(FVector::UpVector));
	// tears toward the nearest earlier holes within reach (the ligament between them is the weakest path)
	TArray<TPair<double, int32>> Near;
	for (int32 K = 0; K < Cd.Holes.Num(); ++K)
	{
		const FVector3d Hp(Cd.Holes[K].X, Cd.Holes[K].Y, Cd.Holes[K].Z);
		const double Dd = (Hp - P).Length();
		if (Dd > 1e-3 && Dd - Cd.Holes[K].W - HoleRadiusCm < LinkCm)
		{
			Near.Add(TPair<double, int32>(Dd, K));
		}
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& Bp) { return A.Key < Bp.Key; });
	Cd.Holes.Add(FVector4(P.X, P.Y, P.Z, HoleRadiusCm));
	const FCovCardWork W0 = W;
	EnqueueCard(Cd, MoveTemp(W));
	// a cluster of holes (paper.clusterHoles within paper.clusterCm): the ligaments between them are a fraction of a hole
	// diameter wide and the paper tears through them (ASTM D1938 trouser tear ~0.5 N cm/cm for 80 g/m2 paper - nothing
	// against the bullet's flap): the patch tears out as one ragged hole and its shreds flutter away (light fragments)
	if (Cd.Kind == 0)
	{
		const double Cr = CovPNum(TEXT("clusterCm"), 2.5);
		TArray<int32> Cl;
		FVector3d Cc = FVector3d::Zero();
		for (int32 K = 0; K < Cd.Holes.Num(); ++K)
		{
			const FVector4& Hk = Cd.Holes[K];
			if (Hk.W > 0.f && (FVector3d(Hk.X, Hk.Y, Hk.Z) - P).Length() <= Cr)
			{
				Cl.Add(K);
				Cc += FVector3d(Hk.X, Hk.Y, Hk.Z);
			}
		}
		if (Cl.Num() >= static_cast<int32>(CovPNum(TEXT("clusterHoles"), 4)))
		{
			Cc /= Cl.Num();
			double Rc = 0.0;
			for (const int32 K : Cl)
			{
				const FVector4& Hk = Cd.Holes[K];
				Rc = FMath::Max(Rc, (FVector3d(Hk.X, Hk.Y, Hk.Z) - Cc).Length() + Hk.W);
				Cd.Holes[K].W = -Hk.W;   // consumed (still a hole for IsInCardHole: it squares the radius)
			}
			FCovCardWork Big = W0;
			Big.LH.Point = Cc;
			Big.LH.Pen.EntryRadiusCm = static_cast<float>(Rc);
			Big.LH.Pen.ExitRadiusCm = static_cast<float>(Rc);
			Big.LH.Seed = Seed * 7 + 5;
			Cd.Holes.Add(FVector4(Cc.X, Cc.Y, Cc.Z, -Rc));
			EnqueueCard(Cd, MoveTemp(Big));
			UWorld* World = GetWorld();
			UBRDestructionSubsystem* Dest = World ? World->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
			const FBRMaterialDef& Def = BRData::ResolveMaterial(Cd.MatId, Cd.Arch);
			const int32 NShred = 1 + (Rc > 2.0 ? 1 : 0) + (Rc > 4.0 ? 1 : 0);
			FRandomStream Rs(Seed * 13 + 1);
			for (int32 K = 0; Dest && K < NShred; ++K)
			{
				const double Rs0 = Rc * (NShred == 1 ? 0.8 : 0.55);
				const FVector3d Ofs = (Rc - Rs0) * FVector3d(Rs.FRandRange(-1.f, 1.f), Rs.FRandRange(-1.f, 1.f), Rs.FRandRange(-1.f, 1.f)).GetSafeNormal();
				const FVector3d Cs = Cc + (Ofs - N * Ofs.Dot(N)) + W0.LH.Dir.GetSafeNormal() * 0.3;
				FBRFragmentDesc Fd;
				Fd.MatId = Def.Id;
				Fd.Arch = Def.Archetype;
				for (const TWeakObjectPtr<UMaterialInterface>& Mi : Cd.Materials)
				{
					Fd.Materials.Add(Mi.Get());
				}
				Fd.InteriorSlot = Cd.InteriorId;
				Fd.MassKg = static_cast<float>(FMath::Max(0.0005, PI * Rs0 * Rs0 * 1e-4 * CovPNum(TEXT("shredArealKgM2"), 0.08)));
				Fd.bShell = true;
				Fd.WallCm = 0.03f;
				Fd.bFx = false;
				// blown downrange by the bullets' wake, then paper's drag takes over (terminal ~1 m/s, tumbling)
				const FVector Vel = F.TransformVectorNoScale(FVector(W0.LH.Dir)) * Rs.FRandRange(80.f, 200.f) + FVector(Rs.FRandRange(-40.f, 40.f), Rs.FRandRange(-40.f, 40.f), Rs.FRandRange(0.f, 60.f));
				const FVector Ang = FVector(Rs.FRandRange(-1.f, 1.f), Rs.FRandRange(-1.f, 1.f), Rs.FRandRange(-1.f, 1.f)) * 8.f;
				if (UDynamicMeshComponent* Pc = Dest->SpawnFragment(CovPaperShred(Cs, N.GetSafeNormal(), Rs0, Seed * 31 + K, Cd.InteriorId, 0.03), F, Vel, Ang, Fd, true))
				{
					Pc->SetLinearDamping(static_cast<float>(CovPNum(TEXT("shredLinearDamping"), 5.0)));
					Pc->SetAngularDamping(static_cast<float>(CovPNum(TEXT("shredAngularDamping"), 0.8)));
				}
			}
			UE_LOG(LogBRCovCard, Log, TEXT("BRCOV paper %s: %d holes within %.1f cm tore out a %.1f cm patch -> %d shred(s)"), S->GetOwner() ? *S->GetOwner()->GetName() : *S->GetName(),
			       Cl.Num(), Cr, 2.0 * Rc, NShred);
			return;   // the patch is gone: no ligament tears toward its holes
		}
	}
	for (int32 K = 0; K < FMath::Min(2, Near.Num()); ++K)
	{
		const FVector4& O = Cd.Holes[Near[K].Value];
		const FVector3d Op(O.X, O.Y, O.Z);
		FVector3d Dir = Op - P;
		Dir -= N * Dir.Dot(N);   // in the sheet
		const double L = Dir.Length();
		if (L < 1e-3)
		{
			continue;
		}
		Dir /= L;
		FCovCardWork Tw;
		Tw.Kind = 1;
		Tw.From = P + Dir * (HoleRadiusCm * 0.9);
		Tw.Dir = Dir;
		Tw.Len = FMath::Max(0.3, L - HoleRadiusCm * 0.9 - O.W * 0.6);
		Tw.Seed = Seed * 3 + K;
		EnqueueCard(Cd, MoveTemp(Tw));
	}
}

bool UBRCoverageSubsystem::HandlePaperHit(const FHitResult& Hit, const FBRDestHit& BIn, float DistM, bool bReplay, FBRHitResponse& Out)
{
	UStaticMeshComponent* S = Cast<UStaticMeshComponent>(Hit.GetComponent());
	if (!S || !BRCoverage::Bool(TEXT("paper.enabled"), true))
	{
		return false;
	}
	const double H0 = FPlatformTime::Seconds();
	BRCoverage::FCard* Cd = CardFor(S, 0, FName(*BRCoverage::Str(TEXT("paper.material"), TEXT("paper"))));
	if (!Cd)
	{
		return false;
	}
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Cd->MatId, Cd->Arch);
	FBRDestHit B = BIn;
	B.MaterialId = Def.Id;
	B.PointCm = FVector(Hit.ImpactPoint);
	B.Normal = FVector(Hit.ImpactNormal);
	const float Thick = static_cast<float>(CovPNum(TEXT("thicknessCm"), 0.3));   // paper on its card backing
	const FBRPenetration Pen = BRMeshOps::Penetrate(Def.Archetype, B, Thick);
	const FVector Dir = BIn.Dir.GetSafeNormal();
	Out.bHandled = true;   // the target logic made the thud / paper puff
	Out.bPerforated = Pen.bPerforates && Pen.ExitSpeedMs > 25.f;
	if (Out.bPerforated)
	{
		Out.ExitPointCm = B.PointCm + Dir * (Thick + 0.2);
		Out.ExitDir = Dir;
		Out.ExitSpeedMs = Pen.ExitSpeedMs;
	}
	if (bReplay)
	{
		return true;
	}
	++Cd->Hits;
	// a bullet punches a hole of about its calibre in paper (wad-cutters cut clean, round noses tear slightly larger)
	const float R = static_cast<float>(FMath::Max(0.2, BIn.DiameterM * 50.0 * CovPNum(TEXT("holeCalibers"), 1.05)));
	CardHole(*Cd, Hit, B, Pen, R, Thick, static_cast<float>(CovPNum(TEXT("tearLinkCm"), 1.5)), Cd->Hits * 17 + 1);
	const double Ms = (FPlatformTime::Seconds() - H0) * 1000.0;
	HitMs.Add(static_cast<float>(Ms));
	UE_LOG(LogBRCovCard, Log, TEXT("BRCOV paper hit %s: hole r %.2f cm, %d holes, %.0f -> %.0f m/s | %.2f ms"), S->GetOwner() ? *S->GetOwner()->GetName() : *S->GetName(), R,
	       Cd->Holes.Num(), BIn.SpeedMs, Out.ExitSpeedMs, Ms);
	return true;
}
#endif   // BRCOV_WIP
