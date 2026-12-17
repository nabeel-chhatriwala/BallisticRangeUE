// SUBSTRATE: blast wave on the destruction world (called by BOOM's explosive behaviour / Explode, console br.Blast).
//
// First DispatchBlast to every behaviour-carrying actor (UBRSpawnSubsystem). Then the generic response: peak incident
// overpressure Ps and positive-phase impulse Is at the object's nearest point from BRBlast::Peak (Boom/BRBlast.cpp,
// Kinney-Graham surface burst). On a face: normally reflected overpressure (Rankine-Hugoniot, gamma 1.4)
// Pr = 2 Ps (7 P0 + 4 Ps) / (7 P0 + Ps), reflected impulse ~ reflectedImpulseFactor x Is. An occluder on the straight line
// (trace) leaves occludedFactor of the load (diffraction around it). Objects: panels fail above blast.failKPa[archetype]
// (glass at a few kPa; damage through BRMeshOps with a "blast" hit), loose props / debris / simulating spawned bodies get
// dv = Ir x A_exposed / m. All numbers: Config/BRData/destruction.json "blast".
//
// PIPE (wave 2): the overlap / sort / cheap culling run at the explosion; every object is then loaded when the shock front
// reaches it (R / blast.frontSpeedMs, time-sliced by blast.budgetMsPerFrame) and its damage is a worker job like a bullet's;
// loose props are thrown when their copy lands (1-3 frames, under the dust).
//
// Blast hits passed to BRMeshOps::ApplyDamage (agreed on the board): FBRDestHit.MassKg == 0 && DiameterM == 0 marks a
// blast; SpeedMs = reflected overpressure (kPa); EnergyJ = Pr * A * 1 cm; Pen.DepositedJ = EnergyJ, Pen.EntryRadiusCm =
// half the loaded face; Point = nearest surface point, Dir = away from the charge; MaterialId set.
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRCoverage.h"   // COVERAGE hook B1 (wave 3)
#include "Destruction/BRBlastLoad.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRBehaviour.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "Destruction/BRDestructionSubsystem_Pipe.h"
#include "Misc/App.h"
#include "Destruction/BRMeshOps.h"
#include "TerrainDig/BRTerrainDigSubsystem.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "LandscapeProxy.h"
#include "Materials/MaterialInterface.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRDestBlast, Log, All);

bool UBRDestructionSubsystem::HasGlassSlot(UPrimitiveComponent* C)
{
	if (CompIndex.Contains(FObjectKey(C)))
	{
		const FDamaged& D = Damaged[CompIndex[FObjectKey(C)]];
		return D.Mat == EBRDestMat::Glass;
	}
	UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(C);
	const UObject* Key = Smc && Smc->GetStaticMesh() ? static_cast<const UObject*>(Smc->GetStaticMesh()) : static_cast<const UObject*>(C);
	if (const bool* Cached = GlassSlotCache.Find(FObjectKey(Key)))
	{
		return *Cached;
	}
	bool bGlass = false;
	if (const AActor* A = C->GetOwner())
	{
		if (const FBRMaterialDef* D = UBRSpawnSubsystem::MaterialOf(A))
		{
			bGlass = D->Archetype == EBRDestMat::Glass;
		}
	}
	for (int32 I = 0; I < C->GetNumMaterials() && !bGlass; ++I)
	{
		const UMaterialInterface* M = C->GetMaterial(I);
		const FBRMaterialDef* D = M ? ClassifyNamesDef(M->GetName(), FString()) : nullptr;
		bGlass = D && D->Archetype == EBRDestMat::Glass;
	}
	GlassSlotCache.Add(FObjectKey(Key), bGlass);
	return bGlass;
}

void UBRDestructionSubsystem::ApplyBlast(const FVector& PosCm, float TntKg)
{
	UWorld* World = GetWorld();
	if (!World || TntKg <= 0.f)
	{
		return;
	}
	BRDEST_SCOPE(Blast);
	const double T0 = FPlatformTime::Seconds();
	PrepareWorld();
	if (UBRSpawnSubsystem* Sp = World->GetSubsystem<UBRSpawnSubsystem>())
	{
		Sp->DispatchBlast(PosCm, TntKg);   // behaviours (melons, explosives, floats ...) first
	}
	if (UBRTerrainDigSubsystem* Dig = UBRTerrainDigSubsystem::Get(this))
	{
		Dig->OnBlast(PosCm, TntKg);   // TERRAIN (wave 3): crater in the ground if the charge is close enough to it
	}
	const double TDispatch = (FPlatformTime::Seconds() - T0) * 1000.0;
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const double RmaxCm = FMath::Clamp(static_cast<double>(BRBlast::RadiusForOverpressure(TntKg, Cfg.BlastRadiusKPa)), 2.0, static_cast<double>(Cfg.BlastMaxRadiusM)) * 100.0;
	const double RstrongCm = FMath::Clamp(static_cast<double>(BRBlast::RadiusForOverpressure(TntKg, Cfg.BlastMinKPa)), 1.0, static_cast<double>(Cfg.BlastMaxRadiusM)) * 100.0;

	// strong zone: everything; weak ring (Ps < blast.minKPa): only bodies (debris, simulating props) and glass. The overlaps
	// run as ASYNC scene queries (worker threads, results next frame: the shock front needs that long to arrive anyway)
	FBlastWork& Bw = Blasts.AddDefaulted_GetRef();
	Bw.PosCm = PosCm;
	Bw.TntKg = TntKg;
	Bw.T0 = Now;
	Bw.Id = ++BlastCounter;
	Bw.Pending = 2;
	Bw.RstrongCm = RstrongCm;
	for (const TWeakObjectPtr<UPrimitiveComponent>& G : GlassComps)
	{
		UPrimitiveComponent* Gc = G.Get();
		if (Gc && Gc->Bounds.GetBox().ComputeSquaredDistanceToPoint(PosCm) < RmaxCm * RmaxCm)
		{
			Bw.Raw.Add(TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>(Gc, INDEX_NONE));
		}
	}
	LastBlastT = Now;   // round 3: post-blast sleep passes
	FCollisionObjectQueryParams Obj;
	Obj.AddObjectTypesToQuery(ECC_WorldStatic);
	Obj.AddObjectTypesToQuery(ECC_WorldDynamic);
	Obj.AddObjectTypesToQuery(ECC_PhysicsBody);
	Obj.AddObjectTypesToQuery(ECC_Destructible);   // round 3: small debris has its own object channel
	FCollisionQueryParams OQ(SCENE_QUERY_STAT(BRBlastOverlap), false);
	const int32 Id = Bw.Id;
	auto OnOverlaps = [this, Id](const FTraceHandle&, FOverlapDatum& Datum)
	{
		FBlastWork* B = Blasts.FindByPredicate([Id](const FBlastWork& X) { return X.Id == Id; });
		if (!B)
		{
			return;
		}
		for (const FOverlapResult& O : Datum.OutOverlaps)
		{
			if (UPrimitiveComponent* C = O.GetComponent())
			{
				B->Raw.Add(TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>(C, Cast<UInstancedStaticMeshComponent>(C) ? O.ItemIndex : INDEX_NONE));
			}
		}
		--B->Pending;
	};
	const FOverlapDelegate Dg = FOverlapDelegate::CreateWeakLambda(this, OnOverlaps);   // copied into the queued query
	World->AsyncOverlapByObjectType(PosCm, FQuat::Identity, Obj, FCollisionShape::MakeSphere(static_cast<float>(RstrongCm)), OQ, &Dg);
	World->AsyncOverlapByObjectType(PosCm, FQuat::Identity, FCollisionObjectQueryParams(ECC_PhysicsBody), FCollisionShape::MakeSphere(static_cast<float>(RmaxCm)), OQ, &Dg);
	// small debris (Destructible channel): only out to the scaled distance where a blast still pushes a piece
	{
		const double RpCm = FMath::Min(RmaxCm, static_cast<double>(Cfg.BlastPieceMaxZ) * FMath::Pow(FMath::Max(0.001, static_cast<double>(TntKg)), 1.0 / 3.0) * 100.0);
		++Bw.Pending;
		World->AsyncOverlapByObjectType(PosCm, FQuat::Identity, FCollisionObjectQueryParams(ECC_Destructible), FCollisionShape::MakeSphere(static_cast<float>(RpCm)), OQ, &Dg);
	}
	Bw.GtMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	UE_LOG(LogBRDestBlast, Log, TEXT("BRDEST blast %.2f kg TNT at %s: radius %.0f m (strong zone %.0f m), %d glass candidates, overlaps queued async, dispatch %.2f ms, setup %.2f ms"),
	       TntKg, *PosCm.ToString(), RmaxCm / 100.0, RstrongCm / 100.0, Bw.Raw.Num(), TDispatch, Bw.GtMs);
	ProcessBlasts();   // the objects the front reaches in this frame
	AcctFrame((FPlatformTime::Seconds() - T0) * 1000.0);
}

void UBRDestructionSubsystem::ProcessBlasts()
{
	if (Blasts.Num() == 0)
	{
		return;
	}
	BRDEST_SCOPE(Blast);
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const double T0 = FPlatformTime::Seconds();
	const double Frame = FMath::Max(0.008, static_cast<double>(FApp::GetDeltaTime()));
	for (int32 B = 0; B < Blasts.Num();)
	{
		FBlastWork& Bw = Blasts[B];
		if (Bw.Pending > 0)
		{
			if (Now - Bw.T0 > 1.0)
			{
				Bw.Pending = 0;   // a query that never came back: go with what we have
			}
			else
			{
				++B;
				continue;
			}
		}
		if (!Bw.bListed)
		{
			// distance-sorted load list (instance bounds for ISMs), built once from the async overlaps
			const double L0 = FPlatformTime::Seconds();
			struct FIt
			{
				TWeakObjectPtr<UPrimitiveComponent> C;
				int32 Inst;
				double DSq;
			};
			TArray<FIt> Items;
			Items.Reserve(Bw.Raw.Num());
			TSet<TPair<FObjectKey, int32>> Dup;
			for (const TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>& R : Bw.Raw)
			{
				UPrimitiveComponent* C = R.Key.Get();
				if (!C || Dup.Contains(TPair<FObjectKey, int32>(FObjectKey(C), R.Value)))
				{
					continue;
				}
				Dup.Add(TPair<FObjectKey, int32>(FObjectKey(C), R.Value));
				FBox Box = C->Bounds.GetBox();
				if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C))
				{
					FTransform It;
					if (R.Value != INDEX_NONE && Ism->IsValidInstance(R.Value) && Ism->GetStaticMesh() && Ism->GetInstanceTransform(R.Value, It, true))
					{
						Box = Ism->GetStaticMesh()->GetBoundingBox().TransformBy(It);
					}
				}
				Items.Add({C, R.Value, Box.ComputeSquaredDistanceToPoint(Bw.PosCm)});
			}
			Items.Sort([](const FIt& L, const FIt& R) { return L.DSq < R.DSq; });   // closest first (their front arrives first)
			for (const FIt& It : Items)
			{
				Bw.Items.Add(TPair<TWeakObjectPtr<UPrimitiveComponent>, int32>(It.C, It.Inst));
				Bw.ArriveS.Add(FMath::Sqrt(It.DSq) / 100.0 / Cfg.BlastFrontMs);
			}
			Bw.Raw.Reset();
			Bw.bListed = true;
			const double Lms = (FPlatformTime::Seconds() - L0) * 1000.0;
			Bw.GtMs += Lms;
			UE_LOG(LogBRDestBlast, Log, TEXT("BRDEST blast %d: %d objects to load as the front arrives (list %.2f ms, overlaps landed after %.0f ms)"), Bw.Id, Bw.Items.Num(), Lms,
			       (Now - Bw.T0) * 1000.0);
		}
		const double Elapsed = Now - Bw.T0 + Frame;   // what the front reaches before the next frame
		const double B0 = FPlatformTime::Seconds();
		// Deferred conversions reserve their place in the distance-ordered budget.
		// PollAsyncBuilds publishes the mesh on this thread. A slow mesh never
		// stalls the rest of the wave, and reset drops this list with the blast.
		for (int32 K = 0; K < Bw.Deferred.Num() && (FPlatformTime::Seconds() - T0) * 1000.0 < Cfg.BlastBudgetMs;)
		{
			const FBlastLoad& Load = Bw.Deferred[K];
			UStaticMeshComponent* C = Cast<UStaticMeshComponent>(Load.Component.Get());
			UStaticMesh* Mesh = Load.Mesh.Get();
			const auto* Cached = Mesh ? Sources.Find(Mesh) : nullptr;
			FSource* Src = Cached ? Cached->Get() : nullptr;
			const UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C);
			if (C && C->GetStaticMesh() == Mesh && Src && IsValid(C->GetOwner()) && !C->GetOwner()->IsActorBeingDestroyed() &&
			    !C->IsBeingDestroyed() && (!Ism || Ism->IsValidInstance(Load.Instance)))
			{
				if (Src->bBuilding)
				{
					++K;
					continue;
				}
				const FVector Pc = Load.Box.GetClosestPointTo(Bw.PosCm);
				const int32 Record = FindRecord(C, Load.Instance, &Pc);
				if (Src->bReady && (Record != INDEX_NONE || (C->IsVisible() && !C->GetOwner()->IsHidden())))
				{
					ApplyBlastLoad(Bw, Load, Record, Src);
				}
				else
				{
					++Bw.NSkipped;
				}
			}
			Bw.Deferred.RemoveAt(K, EAllowShrinking::No);
		}
		while (Bw.Next < Bw.Items.Num() && Bw.ArriveS[Bw.Next] <= Elapsed && (FPlatformTime::Seconds() - T0) * 1000.0 < Cfg.BlastBudgetMs)
		{
			const TPair<TWeakObjectPtr<UPrimitiveComponent>, int32> It = Bw.Items[Bw.Next++];
			if (UPrimitiveComponent* C = It.Key.Get())
			{
				BlastObject(Bw, C, It.Value);
			}
		}
		Bw.GtMs += (FPlatformTime::Seconds() - B0) * 1000.0;
		if (Bw.Next >= Bw.Items.Num() && Bw.Deferred.IsEmpty())
		{
			UE_LOG(LogBRDestBlast, Log, TEXT("BRDEST blast %.2f kg TNT at %s: %d loaded, %d broken, %d thrown, %d debris pushed, %d occluded, %d converted, %d skipped, %d jobs, %d pieces promoted, max Pr %.0f kPa, game thread %.2f ms over %.0f ms"),
			       Bw.TntKg, *Bw.PosCm.ToString(), Bw.NObj, Bw.NBroken, Bw.NThrown, Bw.NDebris, Bw.NOccluded, Bw.NConverted, Bw.NSkipped, Bw.NJobs, Bw.NPromoted, Bw.MaxPr, Bw.GtMs,
			       (Now - Bw.T0) * 1000.0);
			if (Cfg.bLogPipe)
			{
				UE_LOG(LogBRDestBlast, Log, TEXT("BRPIPE blast id=%d kg=%.2f gt=%.3f span=%.0f objs=%d broken=%d thrown=%d converted=%d jobs=%d skipped=%d"), Bw.Id, Bw.TntKg, Bw.GtMs,
				       (Now - Bw.T0) * 1000.0, Bw.NObj, Bw.NBroken, Bw.NThrown, Bw.NConverted, Bw.NJobs, Bw.NSkipped);
			}
			Blasts.RemoveAt(B);
			continue;
		}
		++B;
	}
}

static TAutoConsoleVariable<int32> CVarBlastPieceRules(TEXT("br.dest.BlastPieceRules"), 1,
	TEXT("CORE round 3: 1 = a blast touches only pieces within blast.pieceMaxScaledDistance that it pushes by >= blast.pieceMinDvMs, "
	     "then puts the pile to sleep fast; 0 = every piece in reach is pushed (A/B)."));

bool UBRDestructionSubsystem::BlastPieceRules()
{
	return CVarBlastPieceRules.GetValueOnGameThread() != 0;
}

void UBRDestructionSubsystem::BlastObject(FBlastWork& Bw, UPrimitiveComponent* C, int32 Inst)
{
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	const FVector& PosCm = Bw.PosCm;
	const float TntKg = Bw.TntKg;
	AActor* A = IsValid(C) ? C->GetOwner() : nullptr;   // behaviours (DispatchBlast) may have destroyed / hidden some
	if (!C || !IsValid(A) || A->IsActorBeingDestroyed() || C->IsBeingDestroyed())
	{
		return;
	}
	// CORE (wave 3): pieces / registered bodies first (BOOM's sit on a BRNoDestruct / BRMelon host)
	const bool bLatent = Latent.Contains(FObjectKey(C));
	const bool bPiece = bLatent || DebrisIndex.Contains(FObjectKey(C));
	if (!bPiece && (A->IsHidden() || !C->IsVisible() || A->IsA<ALandscapeProxy>() || A->IsA<APawn>() || A->ActorHasTag(TEXT("BRMelon")) ||
	                A->ActorHasTag(TEXT("BRExplosive")) || A->ActorHasTag(TEXT("BRLake")) || A->ActorHasTag(TEXT("BRNoDestruct"))))
	{
		return;
	}
	UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C);
	if (Bw.Seen.Contains(TPair<FObjectKey, int32>(FObjectKey(C), Inst)))
	{
		return;
	}
	Bw.Seen.Add(TPair<FObjectKey, int32>(FObjectKey(C), Inst));
	// loaded box: instance bounds for ISMs
	FBox Box = C->Bounds.GetBox();
	if (Ism && Inst != INDEX_NONE && Ism->IsValidInstance(Inst) && Ism->GetStaticMesh())
	{
		FTransform It;
		Ism->GetInstanceTransform(Inst, It, true);
		Box = Ism->GetStaticMesh()->GetBoundingBox().TransformBy(It);
	}
	const FVector Pc = Box.IsInsideOrOn(PosCm) ? PosCm : Box.GetClosestPointTo(PosCm);
	FVector Dir = (Box.GetCenter() - PosCm).GetSafeNormal();
	if (Dir.IsNearlyZero())
	{
		Dir = FVector::UpVector;
	}
	const double Rm = FMath::Max(FVector::Dist(Pc, PosCm) / 100.0, 0.3);
	// round 3 (QA t_sus_med: one 1 kg blast woke a 600-piece pile): a free piece beyond the scaled distance where a blast
	// still moves it is not touched at all (no occlusion trace, no impulse, no wake)
	if (bPiece && !bLatent && Cfg.bFragments && BlastPieceRules() && Rm / FMath::Pow(FMath::Max(0.001, static_cast<double>(TntKg)), 1.0 / 3.0) > Cfg.BlastPieceMaxZ)
	{
		++BlastQuiet;
		return;
	}
	float PsF = 0.f, IsF = 0.f;
	BRBlast::Peak(TntKg, static_cast<float>(Rm), PsF, IsF);
	double Ps = PsF, Is = IsF;
	if (Ps < 1.0)
	{
		return;
	}
	// COVERAGE hook B1 (wave 3): trees / assemblies / cards that coverage owns take this load themselves
	if (!bPiece)
	{
		if (UBRCoverageSubsystem* Cov = UBRCoverageSubsystem::Get(GetWorld()))
		{
			if (Cov->HandleBlast(C, Inst, PosCm, TntKg, static_cast<float>(Ps), static_cast<float>(Is)))
			{
				return;
			}
		}
	}
	const bool bOverBudget = Bw.NConverted + Bw.Deferred.Num() >= Cfg.BlastMaxConversions;
	const bool bCheap = bPiece || C->IsSimulatingPhysics() || CompIndex.Contains(FObjectKey(C));
	if ((Ps < Cfg.BlastMinKPa || bOverBudget) && !bCheap && !HasGlassSlot(C))
	{
		Bw.NSkipped += bOverBudget ? 1 : 0;
		return;   // past the conversion cap (closest objects already done) or too weak: only glass / debris / bodies
	}
	UWorld* World = GetWorld();
	// occluder between charge and object: diffraction loading only
	FHitResult Oc;
	FCollisionQueryParams TQ(SCENE_QUERY_STAT(BRBlastOcc), true);
	TQ.AddIgnoredComponent(C);
	TQ.AddIgnoredActor(A);
	if (FVector::DistSquared(Pc, PosCm) > 400.0 &&
	    World->LineTraceSingleByChannel(Oc, PosCm + FVector(0, 0, 10.0), Pc - Dir * 2.0, ECC_Visibility, TQ) && !IsOwnComponent(Oc.GetComponent()) && !IsPassThrough(Oc))
	{
		Ps *= Cfg.OccludedFactor;
		Is *= Cfg.OccludedFactor;
		++Bw.NOccluded;
	}
	const double Pr = BRBlast::ReflectedKPa(Ps);
	// net push on an object (not the reflected impulse on an infinite wall): the reflected pressure acts only until the
	// wave has diffracted around it (clearing time ~ clearingFactor x size / c), then the drag of the blast wind
	// (dynamic pressure q = 5 Ps^2 / 2 (Ps + 7 P0), Cd) acts over ~ a third of the positive phase t+ = 2 Is / Ps.
	const double SizeM = FMath::Max(0.02, 2.0 * Box.GetExtent().GetMax() / 100.0);
	const double TPlus = 2.0 * Is / FMath::Max(Ps * 1000.0, 1.0);                       // s
	const double TClear = FMath::Min(TPlus, Cfg.BlastClearingFactor * SizeM / 340.0);  // s
	const double Q = 5.0 * Ps * Ps / (2.0 * (Ps + 7.0 * 101.325));                       // kPa
	const double Ir = 0.5 * Pr * 1000.0 * TClear + Cfg.BlastDragCd * Q * 1000.0 * TPlus / 3.0;   // Pa s on the exposed area
	Bw.MaxPr = FMath::Max(Bw.MaxPr, Pr);
	const FVector E = Box.GetExtent();
	const double AreaM2 = 4.0 * (E.Y * E.Z * FMath::Abs(Dir.X) + E.X * E.Z * FMath::Abs(Dir.Y) + E.X * E.Y * FMath::Abs(Dir.Z)) / 1e4;
	const FVector ThrowDir = (Dir + FVector(0, 0, Cfg.ThrowUp)).GetSafeNormal();
	++Bw.NObj;

	// CORE (wave 3): a registered (latent) body: thrown as it is, or -- when the load breaks its material -- replaced by
	// its live piece now (OnFragmentReplaced) and handled as a piece below
	if (bLatent)
	{
		const FLatentFrag& L = Latent[FObjectKey(C)];
		const FBRMaterialDef& Ld = BRData::ResolveMaterial(L.Desc.MatId, L.Desc.Arch);
		if (Pr <= Cfg.FailKPa[static_cast<int32>(Ld.Archetype)] || !Cfg.bFragments)
		{
			return;   // not broken: the owner throws its own bodies (BOOM's Explode pushes its pieces after ApplyBlast)
		}
		UDynamicMeshComponent* New = ReplaceLatent(C);
		if (!New)
		{
			return;
		}
		C = New;
		Bw.Seen.Add(TPair<FObjectKey, int32>(FObjectKey(C), Inst));
	}
	// debris pieces: thrown; CORE (wave 3): a load that breaks the material breaks the piece too -- promoted (>=
	// frag.promoteCm: a blast damage job like an object's) or crushed to dust (smaller, blastCrushFactor x failKPa)
	if (const int32* Di = DebrisIndex.Find(FObjectKey(C)))
	{
		FDebris& Db = Debris[*Di];
		UDynamicMeshComponent* Dc = Db.Comp.Get();
		if (!Dc)
		{
			return;
		}
		const FBRMaterialDef& Pd = BRData::ResolveMaterial(Db.MatId, Db.Mat);
		const FFragParams Fp = FragParams(Pd);
		const double Fail = Cfg.FailKPa[static_cast<int32>(Pd.Archetype)];
		// round 3: a push below blast.pieceMinDvMs that does not break the piece leaves it (and its pile) asleep
		if (Cfg.bFragments && BlastPieceRules() && !(Pr > Fail) &&
		    FMath::Min(Ir * AreaM2, Db.MassKg * static_cast<double>(Cfg.DebrisMaxDvMs)) / FMath::Max(0.002, static_cast<double>(Db.MassKg)) < Cfg.BlastPieceMinDvMs)
		{
			++BlastQuiet;
			return;
		}
		if (Db.bFrozen)
		{
			Dc->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Dc->SetSimulatePhysics(true);
			Db.bFrozen = false;
		}
		bool bToRecord = false;
		if (Cfg.bFragments && Pr > Fail)
		{
			if (Db.RuleCm() >= Fp.PromoteCm && Bw.NPromoted < Cfg.MaxPromotionsPerBlast)
			{
				bToRecord = PromoteDebris(*Di) != INDEX_NONE;
				Bw.NPromoted += bToRecord ? 1 : 0;
			}
			else if (Db.RuleCm() < Fp.PromoteCm && Fp.bPulverize && Pr > Fail * Cfg.BlastCrushFactor)
			{
				const FDebris Gone = Db;
				RemoveDebrisAt(*Di);
				DustPiece(Dc, Gone.Mat, Gone.MatId, Gone.SizeCm, Gone.MassKg, false);
				++Pulverized;
				++Bw.NDebris;
				return;
			}
		}
		if (!bToRecord)
		{
			const double J = FMath::Min(Ir * AreaM2, Db.MassKg * static_cast<double>(Cfg.DebrisMaxDvMs));   // N s
			if (FBodyInstance* Bi = Dc->GetBodyInstance())
			{
				if (!Bi->bUseCCD && J / FMath::Max(0.002, static_cast<double>(Db.MassKg)) * 100.0 / 60.0 > Cfg.CcdTravelFrac * Db.SizeCm)
				{
					Bi->SetUseCCD(true);   // thrown fast: no tunnelling through the ground
				}
			}
			Dc->AddImpulse(GroundSafeImpulse(Dc, ThrowDir * J * 100.0, Db.MassKg));
			++Bw.NDebris;
			return;
		}
		// promoted: the record path below loads it (blast damage item + throw)
	}
	// material: the record's, else BRMat tag / classify.json (slot materials + names: no face)
	int32 DIdx = FindRecord(C, Inst, &Pc);
	FHitResult Fake;
	Fake.Component = C;
	Fake.HitObjectHandle = FActorInstanceHandle(A);
	Fake.Item = Inst;
	Fake.FaceIndex = INDEX_NONE;
	if (DIdx == INDEX_NONE && IsPassThrough(Fake))
	{
		return;
	}
	const FBRMaterialDef& Def = DIdx != INDEX_NONE ? BRData::ResolveMaterial(Damaged[DIdx].MatId, Damaged[DIdx].Mat) : HitMaterial(Fake);
	const EBRDestMat Mat = Def.Archetype;
	const bool bFragRec = DIdx != INDEX_NONE && Damaged[DIdx].bFragment;
	if (!bFragRec && (Cfg.LocalOnly[static_cast<int32>(Mat)] || IsTargetPlate(C)))
	{
		return;
	}
	UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(C);
	const FString Name = DIdx != INDEX_NONE ? Damaged[DIdx].Name : (Smc && Smc->GetStaticMesh() ? Smc->GetStaticMesh()->GetName() : C->GetName());
	const FString Lower = (Name + TEXT(" ") + A->GetName()).ToLower();
	// mass of the whole object
	float MassKg = DIdx != INDEX_NONE ? Damaged[DIdx].MassKg : 0.f;
	if (MassKg <= 0.f)
	{
		if (C->IsSimulatingPhysics())
		{
			MassKg = C->GetMass();
		}
		else
		{
			float Wall = 0.f;
			const bool bShell = IsShellObject(Def, Lower, A, &Wall);
			const double BoxArea = 8.0 * (E.X * E.Y + E.Y * E.Z + E.X * E.Z);
			const double Cm3 = bShell ? BoxArea * Wall : 8.0 * E.X * E.Y * E.Z * 0.45;
			MassKg = static_cast<float>(Cm3 * 1e-6) * Def.DensityKgM3;
		}
	}
	const bool bSimBody = C->IsSimulatingPhysics();
	const bool bLooseGuess = DIdx != INDEX_NONE ? Damaged[DIdx].bLoose
	                                            : (bSimBody || (!A->ActorHasTag(TEXT("BRSpawned")) && !IsAnchoredName(Lower) && E.Size() < Cfg.LooseMaxRadiusCm &&
	                                                            MassKg < Cfg.LooseMaxMassKg));
	const double Dv = FMath::Min(Ir * AreaM2 / FMath::Max(0.01f, MassKg), static_cast<double>(Cfg.ThrowMaxDvMs));
	const bool bBreak = Pr > Cfg.FailKPa[static_cast<int32>(Mat)] * (bLooseGuess || Mat == EBRDestMat::Glass ? 1.f : Cfg.AnchoredFailFactor);
	const bool bThrow = bLooseGuess && Dv > Cfg.ThrowMinDvMs;
	if (!bBreak && !bThrow)
	{
		return;
	}
	// a simulating body that only has to fly: push it as it is
	if (!bBreak && bSimBody && DIdx == INDEX_NONE)
	{
		C->AddImpulse(GroundSafeImpulse(C, ThrowDir * (Dv * MassKg) * 100.0, MassKg));
		ExcludeFromDistanceFields(C);   // round 5: a thrown prop leaves the DF scene before it starts moving
		++Bw.NThrown;
		return;
	}
	if (DIdx == INDEX_NONE && bOverBudget && Mat != EBRDestMat::Glass)
	{
		++Bw.NSkipped;
		return;
	}
	UStaticMesh* Mesh = Smc ? Smc->GetStaticMesh() : nullptr;
	FBlastLoad Load{C, Mesh, Inst, Box, Pr, Ir, AreaM2, Dv, Dir, ThrowDir, Def.Id, Mat, bBreak, bThrow};
	FSource* Src = nullptr;
	if (DIdx == INDEX_NONE && !C->IsA<UDynamicMeshComponent>())
	{
		Src = Mesh ? GetSource(Mesh, true) : nullptr;
		if (Src && Src->bBuilding)
		{
			Bw.Deferred.Add(Load);
			UE_LOG(LogBRDestBlast, Verbose, TEXT("BRDEST blast %d waiting for %s instance %d"), Bw.Id, *C->GetPathName(), Inst);
			return;
		}
		if (!Src || !Src->bReady)
		{
			++Bw.NSkipped;
			return;
		}
	}
	ApplyBlastLoad(Bw, Load, DIdx, Src);
}

void UBRDestructionSubsystem::ApplyBlastLoad(FBlastWork& Bw, const FBlastLoad& Load, int32 DIdx, FSource* Src)
{
	UPrimitiveComponent* C = Load.Component.Get();
	const int32 Inst = Load.Instance;
	const FBRMaterialDef& Def = BRData::ResolveMaterial(Load.MatId, Load.Mat);
	const FBox& Box = Load.Box;
	const FVector Pc = Box.GetClosestPointTo(Bw.PosCm);
	const FVector E = Box.GetExtent();
	const FVector& Dir = Load.Dir;
	const FVector& ThrowDir = Load.ThrowDir;
	const double Pr = Load.Pr, Ir = Load.Ir, AreaM2 = Load.AreaM2, Dv = Load.Dv;
	bool bNew = false;
	if (DIdx == INDEX_NONE)
	{
		if (UDynamicMeshComponent* Ext = Cast<UDynamicMeshComponent>(C))
		{
			DIdx = AdoptExternal(Ext, Def);
		}
		else if (Src)
		{
			if (Src->Members.IsValid() && Src->Members->Num() > 1)
			{
				TArray<int32> Recs;
				for (int32 K = 0; K < Src->Members->Num(); ++K)
				{
					const int32 R = CreateRecord(C, Inst, Def, *Src, K);
					if (R != INDEX_NONE)
					{
						Recs.Add(R);
					}
				}
				if (Recs.Num() > 0)
				{
					for (const int32 R : Recs)
					{
						Damaged[R].MemberOf = Recs[0];
					}
					Damaged[Recs[0]].MemberRecs = Recs;
					DamagedIndex.Add(TPair<FObjectKey, int32>(FObjectKey(C), Inst), Recs[0]);
					DIdx = FindRecord(C, Inst, &Pc);
				}
			}
			else
			{
				DIdx = CreateRecord(C, Inst, Def, *Src);
			}
		}
		if (DIdx == INDEX_NONE)
		{
			return;
		}
		++Bw.NConverted;
		bNew = true;
	}
	FDamaged& D = Damaged[DIdx];
	if (D.bDestroyed)
	{
		return;
	}
	if (Load.bBreak)
	{
		const FTransform Xf = RecordFrame(D);
		FBRDestHit Bh;
		Bh.PointCm = Pc;
		Bh.Normal = -Dir;
		Bh.Dir = Dir;
		Bh.SpeedMs = static_cast<float>(Pr);   // blast marker: kPa
		Bh.MassKg = 0.f;
		Bh.DiameterM = 0.f;
		Bh.EnergyJ = static_cast<float>(Pr * 1000.0 * AreaM2 * 0.01);
		Bh.MaterialId = Def.Id;
		FBRWorkItem It;
		It.Kind = EBRWork::Damage;
		It.bBlast = true;
		It.LH.Point = FVector3d(Xf.InverseTransformPosition(Pc));
		It.LH.Normal = FVector3d(Xf.InverseTransformVectorNoScale(-Dir));
		It.LH.Dir = FVector3d(Xf.InverseTransformVectorNoScale(Dir));
		It.LH.World = Bh;
		It.LH.Pen.DepositedJ = Bh.EnergyJ;
		It.LH.Pen.EntryRadiusCm = static_cast<float>(FMath::Sqrt(AreaM2) * 50.0);
		It.LH.Pen.ExitRadiusCm = It.LH.Pen.EntryRadiusCm;
		float ThickCm = D.bShell ? D.WallCm : GaugeCm(Def);
		if (!D.bShell)
		{
			const FBRQuerySnap* Qs = nullptr;
			FTransform QXf;
			float En = 0.f, Ex = -1.f;
			FVector Xn;
			if (RecordQuery(D, Qs, QXf) && Qs && RayThickness(*Qs, QXf, Pc, Dir, static_cast<float>(E.Size() * 2.0), En, Ex, Xn) && Ex > En)
			{
				ThickCm = Ex - En;
			}
		}
		It.LH.ThicknessCm = ThickCm;
		It.LH.Seed = ++SeedCounter;
		It.LH.UpLocal = FVector3d(Xf.InverseTransformVectorNoScale(FVector::UpVector));
		It.ImpulseLocalNs = Xf.InverseTransformVectorNoScale(ThrowDir) * (Ir * AreaM2);
		It.ContactRadiusCm = It.LH.Pen.EntryRadiusCm;
		It.PieceKickWorldCmS = ThrowDir * FMath::Min(Dv * 2.0, 60.0) * 100.0;
		Enqueue(DIdx, MoveTemp(It), nullptr);
		++Bw.NBroken;
		++Bw.NJobs;
	}
	if (Load.bThrow && D.bLoose)
	{
		const FVector J = ThrowDir * (Dv * D.MassKg) * 100.0;
		if (D.bSimulating && D.Comp.IsValid())
		{
			D.Comp->AddImpulse(GroundSafeImpulse(D.Comp.Get(), J, D.MassKg));   // whole props too: a block thrown into the ground tunnels with all its pieces
		}
		else
		{
			D.bWantSimulate = true;
			D.PendingImpulses.Add(TPair<FVector, FVector>(Box.GetCenter(), J));
		}
		++Bw.NThrown;
	}
	UE_LOG(LogBRDestBlast, Verbose, TEXT("BRDEST blast load %s [%s / %s] id=%d instance=%d Pr %.1f kPa Ir %.0f Pa.s A %.2f m2 break=%d throw=%d"),
	       *D.Name, MatName(Load.Mat), *Def.Id.ToString(), Bw.Id, Inst, Pr, Ir, AreaM2, Load.bBreak, Load.bThrow && D.bLoose);
	LaunchJob(DIdx);
	if (bNew && D.MemberRecs.Num() > 1)
	{
		for (const int32 M : Damaged[DIdx].MemberRecs)
		{
			LaunchJob(M);
		}
	}
}
