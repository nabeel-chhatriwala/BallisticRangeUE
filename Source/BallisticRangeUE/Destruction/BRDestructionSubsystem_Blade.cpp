// BRDestructionSubsystem_Blade.cpp -- W7 MELEE: a blade (katana) cut on a destructible component.
//
// Energy model (see Config/BRData/Melee/materials.json for the numbers and their sources):
//   * the cut plane is spanned by the edge (EdgeDir) and the edge motion (MotionDir) and passes through the first contact point;
//   * its section in the object is measured with rays along MotionDir from a row of points along the edge (query snapshot of
//     the record: the object's latest geometry), so a round roll, a plank or a hollow bamboo culm each give their own area;
//   * work to cut a section of area A to depth d:  E(d) = R * A(d) / (Kalign * Ksharp * Kslice)
//       R       material cutting resistance [J/cm2] (data),
//       Kalign  edge alignment ^ exponent (blade skew thickens the wedge: a flat blow cuts nothing),
//       Ksharp  edge sharpness (0.4 .. 1),
//       Kslice  Atkins' slicing effect: the tangential edge speed along the edge (draw cut) lowers the force,
//               Kslice = min(Kmax, sqrt(1 + (g xi)^2)), xi = |v.edge| / |v x edge|  (Atkins 2009, The Science and Engineering of Cutting);
//   * E(d) <= EnergyJ  ->  the blade goes through (bSevered): a real plane cut through CORE's job pipeline (SplitAtPlane, the
//     +N side separates and slides off with the blade's momentum share); else the blade stops at depth d with E(d) = EnergyJ:
//     stuck (bStuck) in grippy materials, with a kerf (damage items along the edge) left in the object;
//   * hard / brittle materials (steel, stone, glass...) or a flat blow deflect (bDeflected); brittle ones also take the blow
//     as a blunt hit (a bottle bursts).
#include "Destruction/BRDestructionSubsystem.h"
#include "Destruction/BRDestructionSubsystem_Pipe.h"
#include "Destruction/BRDestructionSubsystem_Config.h"
#include "Destruction/BRDamageSurface.h"
#include "Melee/BRMeleeTypes.h"
#include "Boom/BRBoomBehaviours.h"

#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBlade, Log, All);

namespace BRBladeData
{
	struct FMat
	{
		double ResJPerCm2 = 3.0, MinAlign = 0.45, Stick = 0.6;
		bool bHard = false, bBrittle = false;
	};
	struct FTune
	{
		double SliceGain = 0.8, SliceMax = 2.2, AlignExp = 1.5, SharpFloor = 0.4, HalfWidthCm = 24.0, StepCm = 4.0, RayBackCm = 5.0, KickCmS = 45.0, MomentumShare = 0.12;
	};
	static TSharedPtr<FJsonObject> Json;
	static double LoadedAt = -1e9;

	static void Refresh()
	{
		const double Now = FPlatformTime::Seconds();
		if (Json.IsValid() && Now - LoadedAt < 3.0)
		{
			return;
		}
		LoadedAt = Now;
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Melee/materials.json"));
		if (J.IsValid())
		{
			Json = J;
		}
	}
	static void Read(const TSharedPtr<FJsonObject>& O, FMat& M)
	{
		if (!O.IsValid())
		{
			return;
		}
		M.ResJPerCm2 = BRData::Num(O, TEXT("resJPerCm2"), M.ResJPerCm2);
		M.MinAlign = BRData::Num(O, TEXT("minAlign"), M.MinAlign);
		M.Stick = BRData::Num(O, TEXT("stick"), M.Stick);
		M.bHard = BRData::Bool(O, TEXT("hard"), M.bHard);
		M.bBrittle = BRData::Bool(O, TEXT("brittle"), M.bBrittle);
	}
	static const TCHAR* ArchName(EBRDestMat A)
	{
		switch (A)
		{
		case EBRDestMat::SteelPlate: return TEXT("SteelPlate");
		case EBRDestMat::SheetMetal: return TEXT("SheetMetal");
		case EBRDestMat::Wood: return TEXT("Wood");
		case EBRDestMat::Concrete: return TEXT("Concrete");
		case EBRDestMat::Stone: return TEXT("Stone");
		case EBRDestMat::Glass: return TEXT("Glass");
		case EBRDestMat::Ceramic: return TEXT("Ceramic");
		case EBRDestMat::Plastic: return TEXT("Plastic");
		case EBRDestMat::Rubber: return TEXT("Rubber");
		case EBRDestMat::Soft: return TEXT("Soft");
		case EBRDestMat::Foliage: return TEXT("Foliage");
		case EBRDestMat::Soil: return TEXT("Soil");
		default: return TEXT("");
		}
	}
	static FMat Get(FName Id, EBRDestMat Arch)
	{
		Refresh();
		FMat M;
		if (!Json.IsValid())
		{
			return M;
		}
		const TSharedPtr<FJsonObject>* Sub = nullptr;
		if (const TSharedPtr<FJsonObject>* D = nullptr; Json->TryGetObjectField(TEXT("default"), D))
		{
			Read(*D, M);
		}
		if (Json->TryGetObjectField(TEXT("byArchetype"), Sub) && Sub)
		{
			const TSharedPtr<FJsonObject>* A = nullptr;
			if ((*Sub)->TryGetObjectField(ArchName(Arch), A))
			{
				Read(*A, M);
			}
		}
		if (Json->TryGetObjectField(TEXT("byMaterial"), Sub) && Sub)
		{
			const TSharedPtr<FJsonObject>* A = nullptr;
			if ((*Sub)->TryGetObjectField(Id.ToString(), A))
			{
				Read(*A, M);
			}
		}
		return M;
	}
	static FTune Tune()
	{
		Refresh();
		FTune T;
		if (Json.IsValid())
		{
			const TSharedPtr<FJsonObject>* B = nullptr;
			if (Json->TryGetObjectField(TEXT("blade"), B))
			{
				T.SliceGain = BRData::Num(*B, TEXT("sliceGain"), T.SliceGain);
				T.SliceMax = BRData::Num(*B, TEXT("sliceMaxFactor"), T.SliceMax);
				T.AlignExp = BRData::Num(*B, TEXT("alignExponent"), T.AlignExp);
				T.SharpFloor = BRData::Num(*B, TEXT("sharpFloor"), T.SharpFloor);
				T.HalfWidthCm = BRData::Num(*B, TEXT("samplesHalfWidthCm"), T.HalfWidthCm);
				T.StepCm = BRData::Num(*B, TEXT("sampleStepCm"), T.StepCm);
				T.RayBackCm = BRData::Num(*B, TEXT("rayBackCm"), T.RayBackCm);
				T.KickCmS = BRData::Num(*B, TEXT("kickCmS"), T.KickCmS);
				T.MomentumShare = BRData::Num(*B, TEXT("momentumShare"), T.MomentumShare);
			}
		}
		return T;
	}
}

bool UBRDestructionSubsystem::ApplyBladeCut(UPrimitiveComponent* C, const FBRBladeCut& Cut, FBRBladeCutResult& Out)
{
	Out = FBRBladeCutResult();
	UWorld* World = GetWorld();
	if (!World || !C || Cut.EnergyJ <= 0.f)
	{
		return false;
	}
	const double T0 = FPlatformTime::Seconds();
	const BRDestCfg::FCfg& Cfg = BRDestCfg::Get();
	AActor* Owner = C->GetOwner();
	// Intact range fruit is protected from generic bullet processing by its
	// burst behaviour. Only a blade can take over that particular mesh.
	UBRBurstFruitBehaviour* Fruit = Owner && Owner->ActorHasTag(TEXT("BRMelon")) &&
	    Owner->GetRootComponent() == C && C->IsA<UDynamicMeshComponent>() ? Owner->FindComponentByClass<UBRBurstFruitBehaviour>() : nullptr;
	const bool bPiece = Latent.Contains(FObjectKey(C)) || DebrisIndex.Contains(FObjectKey(C));
	if ((Fruit && Fruit->IsGone()) || (Owner && !bPiece && (Owner->ActorHasTag(TEXT("BRExplosive")) || Owner->ActorHasTag(TEXT("BRLake")) ||
	    (!Fruit && Owner->ActorHasTag(TEXT("BRNoDestruct"))))))
	{
		return false;
	}
	PrepareWorld();
	// registered latent bodies / lightweight pieces become records first
	if (Latent.Contains(FObjectKey(C)))
	{
		UDynamicMeshComponent* New = ReplaceLatent(C);
		if (!New)
		{
			return false;
		}
		C = New;
		Owner = C->GetOwner();
	}
	const FVector P = Cut.PointCm;
	FVector M = Cut.MotionDir.GetSafeNormal();
	// A thrust samples the width of the tip across the motion. Sampling
	// along the blade counts the same channel many times and produces an
	// undefined split plane when the motion is exactly axial.
	const FVector E = Cut.bThrust ? FVector::CrossProduct(Cut.PlaneNormal, M).GetSafeNormal() : Cut.EdgeDir.GetSafeNormal();
	if (M.IsNearlyZero() || E.IsNearlyZero())
	{
		return false;
	}
	int32 DIdx = INDEX_NONE;
	if (const int32* Di = DebrisIndex.Find(FObjectKey(C)))
	{
		const FDebris& Db = Debris[*Di];
		const FFragParams Fp = FragParams(BRData::ResolveMaterial(Db.MatId, Db.Mat));
		if (Db.RuleCm() < Fp.PromoteCm)
		{
			// a crumb: flicked away by the blade, no cut
			if (UDynamicMeshComponent* Dc = Db.Comp.Get())
			{
				Dc->AddImpulse(M * Cut.EffMassKg * Cut.SpeedMs * 0.05f * 100.f);
			}
			Out.bDeflected = true;
			return true;
		}
		DIdx = PromoteDebris(*Di);
		if (DIdx == INDEX_NONE)
		{
			return false;
		}
	}
	if (DIdx == INDEX_NONE)
	{
		DIdx = FindRecord(C, INDEX_NONE, &P);
	}
	FHitResult Fake;
	Fake.Component = C;
	Fake.HitObjectHandle = FActorInstanceHandle(Owner);
	Fake.Item = INDEX_NONE;
	Fake.FaceIndex = INDEX_NONE;
	UStaticMeshComponent* Smc = Cast<UStaticMeshComponent>(C);
	if (DIdx == INDEX_NONE && IsPassThrough(Fake))
	{
		return false;
	}
	const FBRMaterialDef Def = DIdx != INDEX_NONE ? BRData::ResolveMaterial(Damaged[DIdx].MatId, Damaged[DIdx].Mat) : HitMaterial(Fake);
	const BRBladeData::FMat Mat = BRBladeData::Get(Def.Id, Def.Archetype);
	const BRBladeData::FTune Tn = BRBladeData::Tune();
	const double AlignFactor = FMath::Pow(FMath::Clamp(static_cast<double>(Cut.EdgeAlignment), 0.0, 1.0), Tn.AlignExp);

	auto Finish = [&](const TCHAR* What)
	{
		UE_LOG(LogBRBlade, Log, TEXT("BRMELEE blade on %s [%s] | speed %.1f m/s energy %.0f J align %.2f sharp %.2f | cut %d severed %d stuck %d deflected %d depth %.1f cm used %.0f J stoppedBy %s | %s | %.2f ms"),
		       Owner ? *Owner->GetName() : *C->GetName(), *Def.Id.ToString(), Cut.SpeedMs, Cut.EnergyJ, Cut.EdgeAlignment, Cut.EdgeSharpness, Out.bCut, Out.bSevered, Out.bStuck, Out.bDeflected,
		       Out.DepthCm, Out.EnergyUsedJ, *Out.StoppedBy.ToString(), What, (FPlatformTime::Seconds() - T0) * 1000.0);
		return true;
	};

	// hard materials and flat blows: no cut (brittle ones -- glass, ceramic -- are handled below, as a blunt hit on the record)
	if ((Mat.bHard && !Mat.bBrittle) || Cut.EdgeAlignment < Mat.MinAlign)
	{
		Out.bDeflected = true;
		Out.StoppedBy = Def.Id;
		Out.EnergyUsedJ = Cut.EnergyJ * 0.3f;   // the blow itself; the blade recoils with the rest
		return Finish(Cut.EdgeAlignment < Mat.MinAlign && !Mat.bHard ? TEXT("flat blow") : TEXT("hard material"));
	}

	// record (geometry for section queries + the pipeline)
	FSource* Src = nullptr;
	const FBRQuerySnap* Q = nullptr;
	FTransform QXf = C->GetComponentTransform();
	bool bNew = false;
	if (DIdx == INDEX_NONE)
	{
		if (UDynamicMeshComponent* Ext = Cast<UDynamicMeshComponent>(C))
		{
			DIdx = AdoptExternal(Ext, Def);
		}
		else if (Smc && Smc->GetStaticMesh() && C->Bounds.SphereRadius <= Cfg.MaxRadiusCm)
		{
			Src = GetSource(Smc->GetStaticMesh(), true);
			if (!Src || !Src->bReady)
			{
				return false;
			}
			if (Src->Members.IsValid() && Src->Members->Num() > 1)
			{
				TArray<int32> Recs;
				for (int32 K = 0; K < Src->Members->Num(); ++K)
				{
					const int32 R = CreateRecord(C, INDEX_NONE, Def, *Src, K);
					if (R != INDEX_NONE)
					{
						Recs.Add(R);
					}
				}
				if (Recs.Num() > 0)
				{
					const FVector Pl = C->GetComponentTransform().InverseTransformPosition(P);
					int32 Head = Recs[0];
					double BestD = TNumericLimits<double>::Max();
					for (const int32 R : Recs)
					{
						const double Dd = Src->MemberBoxes[Damaged[R].MemberIdx].ComputeSquaredDistanceToPoint(Pl);
						if (Dd < BestD)
						{
							BestD = Dd;
							Head = R;
						}
					}
					for (const int32 R : Recs)
					{
						Damaged[R].MemberOf = Head;
					}
					Damaged[Head].MemberRecs = Recs;
					DamagedIndex.Add(TPair<FObjectKey, int32>(FObjectKey(C), INDEX_NONE), Head);
					DIdx = Head;
				}
			}
			else
			{
				DIdx = CreateRecord(C, INDEX_NONE, Def, *Src);
			}
		}
		bNew = DIdx != INDEX_NONE;
	}
	if (DIdx == INDEX_NONE)
	{
		return false;   // not a destructible object (terrain, far structure ...): the caller deflects
	}
	FDamaged& D = Damaged[DIdx];
	if (D.bDestroyed)
	{
		return false;
	}
	if (!RecordQuery(D, Q, QXf))
	{
		Q = nullptr;
	}
	const FTransform RF = RecordFrame(D);
	if (Mat.bBrittle)
	{
		// glass / ceramic: the blow bursts it (a blunt hit through the pipeline: NO bullet FX, no bullet sounds)
		FBRDestHit Hb;
		Hb.PointCm = P; Hb.Normal = -M; Hb.Dir = M;
		Hb.SpeedMs = Cut.SpeedMs * 0.5f;
		Hb.MassKg = FMath::Max(0.05f, Cut.EffMassKg * 0.25f);
		Hb.DiameterM = 0.02f;
		Hb.EnergyJ = FMath::Min(Cut.EnergyJ, 0.5f * Hb.MassKg * Hb.SpeedMs * Hb.SpeedMs);
		Hb.MaterialId = Def.Id;
		FBRPenetration Pn;
		Pn.bPerforates = Hb.EnergyJ > 4.f;
		Pn.DepthCm = 1.f; Pn.DepositedJ = Hb.EnergyJ; Pn.EntryRadiusCm = 1.f; Pn.ExitRadiusCm = 1.5f; Pn.ExitSpeedMs = Pn.bPerforates ? 1.f : 0.f;
		FBRWorkItem It;
		It.Kind = EBRWork::Damage;
		It.LH.Point = FVector3d(RF.InverseTransformPosition(P));
		It.LH.Normal = FVector3d(RF.InverseTransformVectorNoScale(-M));
		It.LH.Dir = FVector3d(RF.InverseTransformVectorNoScale(M));
		It.LH.World = Hb; It.LH.Pen = Pn; It.LH.ThicknessCm = 0.4f; It.LH.Seed = ++SeedCounter;
		It.LH.UpLocal = FVector3d(RF.InverseTransformVectorNoScale(FVector::UpVector));
		It.ContactRadiusCm = 1.f;
		It.ImpulseLocalNs = RF.InverseTransformVectorNoScale(M) * Hb.MassKg * Hb.SpeedMs;
		Enqueue(DIdx, MoveTemp(It), nullptr);
		D.Hits++; D.LastHitT = Now;
		LaunchJob(DIdx);
		Out.bCut = true;
		Out.EnergyUsedJ = Hb.EnergyJ;
		return Finish(TEXT("brittle: blunt blow through the pipeline"));
	}

	// ---- the cut section: rays along M from a row of points along the edge ----
	const double RayBack = Tn.RayBackCm;
	const double HalfWidth = Cut.bThrust ? 1.2 : Tn.HalfWidthCm;
	const int32 NS = Cut.bThrust ? 3 : FMath::Clamp(FMath::RoundToInt(2.0 * HalfWidth / FMath::Max(0.5, Tn.StepCm)) + 1, 3, 41);
	const double Dx = 2.0 * HalfWidth / (NS - 1);
	TArray<float, TInlineAllocator<48>> Span;
	Span.Init(0.f, NS);
	float SpanMax = 0.f;
	double AreaFull = 0.0;
	const float RayMax = FMath::Clamp(static_cast<float>(C->Bounds.SphereRadius) * 2.2f, 5.f, 400.f);
	for (int32 I = 0; I < NS; ++I)
	{
		const FVector Pi = P + E * (-HalfWidth + Dx * I) - M * RayBack;
		float En = 0.f, Ex = -1.f;
		FVector Xn;
		bool bHit = false;
		if (Q)
		{
			bHit = RayThickness(*Q, QXf, Pi, M, RayMax, En, Ex, Xn, false);
		}
		else if (D.Comp.IsValid() && D.Comp->GetMesh())
		{
			bHit = RayThickness(*D.Comp->GetMesh(), D.Comp->GetComponentTransform(), Pi, M, RayMax, En, Ex, Xn, false);
		}
		if (bHit && Ex > En)
		{
			// the first sheet only: a hollow object's near and far walls are separated by air that costs nothing, but the
			// whole section along M is what the blade has to travel through
			Span[I] = Ex - En;
			SpanMax = FMath::Max(SpanMax, Span[I]);
			AreaFull += Span[I] * Dx;
		}
	}
	if (D.bShell && D.WallCm > 0.f)
	{
		// hollow body modelled closed (bamboo culm, bottle, drum): two walls to cut, no material in between
		for (int32 I = 0; I < NS; ++I)
		{
			if (Span[I] > 0.f)
			{
				AreaFull -= Span[I] * Dx;
				Span[I] = FMath::Min(Span[I], 2.f * D.WallCm);
				AreaFull += Span[I] * Dx;
			}
		}
		SpanMax = FMath::Min(SpanMax, 2.f * D.WallCm);
	}
	if (AreaFull < 0.05 || SpanMax < 0.05f)
	{
		// the edge's row of rays missed the geometry (grazing contact): treat it as a graze, nothing cut
		Out.bDeflected = true;
		Out.StoppedBy = Def.Id;
		return Finish(TEXT("graze: no section"));
	}

	// ---- energy ----
	const double Sin = FVector::CrossProduct(M, E).Size();
	const double Xi = Sin > 1e-3 ? FMath::Abs(FVector::DotProduct(M, E)) / Sin : 0.0;
	const double Kslice = FMath::Min(Tn.SliceMax, FMath::Sqrt(1.0 + FMath::Square(Tn.SliceGain * Xi)));
	const double Ksharp = Tn.SharpFloor + (1.0 - Tn.SharpFloor) * FMath::Clamp(static_cast<double>(Cut.EdgeSharpness), 0.0, 1.0);
	const double K = FMath::Max(0.05, AlignFactor * Ksharp * Kslice);
	const double R = Mat.ResJPerCm2 / K;   // J per cm2 of section, effective
	const double EFull = R * AreaFull;
	const double EAvail = Cut.EnergyJ;
	double Depth = SpanMax, EUsed = EFull;
	if (EFull > EAvail)
	{
		// depth reached: E(d) = R * sum_i min(S_i, d) * Dx = EAvail
		double Lo = 0.0, Hi = SpanMax;
		for (int32 It = 0; It < 24; ++It)
		{
			const double Mid = 0.5 * (Lo + Hi);
			double A = 0.0;
			for (int32 I = 0; I < NS; ++I)
			{
				A += FMath::Min(static_cast<double>(Span[I]), Mid) * Dx;
			}
			(R * A > EAvail ? Hi : Lo) = Mid;
		}
		Depth = Lo;
		EUsed = EAvail;
	}
	const bool bThrough = EFull <= EAvail;
	const bool bSever = !Cut.bThrust && bThrough;
	Out.DepthCm = static_cast<float>(Depth);
	Out.EnergyUsedJ = static_cast<float>(EUsed);
	Out.StoppedBy = bThrough ? NAME_None : Def.Id;

	// ---- plane in the record frame ----
	FVector N = Cut.PlaneNormal.GetSafeNormal();
	if (N.IsNearlyZero())
	{
		N = FVector::CrossProduct(E, M).GetSafeNormal();
	}
	// the side that separates (+N): the upper part of a (near-)vertical object, else the side the blade pushes toward
	if (FMath::Abs(N.Z) > 0.2)
	{
		N *= N.Z > 0.0 ? 1.0 : -1.0;
	}
	else if (FVector::DotProduct(N, M) < 0.0)
	{
		N = -N;
	}
	D.Hits++;
	D.DepositedJ += static_cast<float>(EUsed);
	D.LastHitT = Now;
	if (bSever)
	{
		FBRWorkItem It;
		It.Kind = EBRWork::Split;
		It.LH.Point = FVector3d(RF.InverseTransformPosition(P));
		It.LH.Dir = FVector3d(RF.InverseTransformVectorNoScale(N));
		It.LH.Normal = It.LH.Dir;
		It.LH.Seed = ++SeedCounter;
		It.LH.UpLocal = FVector3d(RF.InverseTransformVectorNoScale(FVector::UpVector));
		FBRDestHit Bh;
		Bh.PointCm = P;
		Bh.Normal = -M;
		Bh.Dir = M;
		Bh.SpeedMs = Cut.SpeedMs;
		Bh.MassKg = Cut.EffMassKg;
		Bh.EnergyJ = static_cast<float>(EUsed);
		Bh.MaterialId = Def.Id;
		It.LH.World = Bh;
		// the cut piece slides off: along the plane's blade-push component plus a small push along +N (momentum share of the blade)
		const double Vk = FMath::Min(Tn.KickCmS * (Cut.SpeedMs / 25.0), 220.0);
		const FVector Along = (M - N * FVector::DotProduct(M, N)).GetSafeNormal();
		It.PieceKickWorldCmS = Along * Vk + N * (Vk * 0.4);
		It.ImpulseLocalNs = RF.InverseTransformVectorNoScale(M) * Cut.EffMassKg * Cut.SpeedMs * Tn.MomentumShare;
		It.HitId = 0;
		Enqueue(DIdx, MoveTemp(It), nullptr);
		Out.bCut = true;
		Out.bSevered = true;
	}
	else
	{
		// a kerf: damage items spread along the edge, each sized by the local depth (3-5 samples), not a plane split
		const int32 NK = Cut.bThrust ? 1 : 5;  // always sample the centre of a narrow target
		for (int32 K2 = 0; K2 < NK; ++K2)
		{
			const double Off = -HalfWidth + 2.0 * HalfWidth * (K2 + 0.5) / NK;
			int32 Si = FMath::Clamp(FMath::RoundToInt((Off + HalfWidth) / Dx), 0, NS - 1);
			if (Span[Si] <= 0.f)
			{
				continue;
			}
			const double Dloc = FMath::Min(Depth, static_cast<double>(Span[Si]));
			if (Dloc < 0.15)
			{
				continue;
			}
			const FVector Pk = P + E * Off;
			FBRDestHit Bh;
			Bh.PointCm = Pk;
			Bh.Normal = -M;
			Bh.Dir = M;
			Bh.SpeedMs = Cut.SpeedMs;
			Bh.MassKg = 0.02f;
			Bh.DiameterM = FMath::Max(0.004f, Cut.BladeThicknessMm * 0.001f);
			Bh.EnergyJ = static_cast<float>(EUsed / NK);
			Bh.MaterialId = Def.Id;
			FBRPenetration Pen;
			Pen.bPerforates = Cut.bThrust && bThrough;
			Pen.DepthCm = static_cast<float>(Dloc);
			Pen.DepositedJ = Bh.EnergyJ;
			Pen.EntryRadiusCm = Bh.DiameterM * 50.f;
			Pen.ExitRadiusCm = Pen.EntryRadiusCm;
			FBRWorkItem It;
			It.Kind = EBRWork::Damage;
			It.LH.Point = FVector3d(RF.InverseTransformPosition(Pk));
			It.LH.Normal = FVector3d(RF.InverseTransformVectorNoScale(-M));
			It.LH.Dir = FVector3d(RF.InverseTransformVectorNoScale(M));
			It.LH.World = Bh;
			It.LH.Pen = Pen;
			It.LH.ThicknessCm = Span[Si];
			It.LH.Seed = ++SeedCounter;
			It.LH.UpLocal = FVector3d(RF.InverseTransformVectorNoScale(FVector::UpVector));
			It.ContactRadiusCm = Pen.EntryRadiusCm;
			FBRCarve Cv;
			Cv.P = FVector(It.LH.Point);
			Cv.D = FVector(It.LH.Dir);
			Cv.bThrough = Pen.bPerforates;
			Cv.LenCm = static_cast<float>(Dloc);
			Cv.RadiusCm = Pen.EntryRadiusCm;
			Enqueue(DIdx, MoveTemp(It), &Cv);
		}
		Out.bCut = Depth > 0.3;
		Out.bStuck = Out.bCut && !bThrough && Mat.Stick > 0.3;
		Out.bDeflected = !Out.bCut;
	}
	if (Fruit && Out.bCut)
	{
		// Once split, the original ellipsoid no longer describes either half.
		// Retire its intact-fruit handler so later shots and blasts use the
		// surviving mesh. The range spawner restores whole fruit on reset.
		Fruit->DestroyComponent();
		Owner->Tags.Remove(FName("BRMelon"));
		Owner->Tags.Remove(FName("BRNoDestruct"));
	}
	// surface band on the cut edge + momentum on a loose body
	{
		UPrimitiveComponent* Vis = D.bConverted && D.Comp.IsValid() ? static_cast<UPrimitiveComponent*>(D.Comp.Get()) : C;
		BRDamageSurface::AddCutEdge(Vis, P, N, 0.f);
	}
	if (!D.bDestroyed && D.bLoose)
	{
		const FVector Imp = M * Cut.EffMassKg * Cut.SpeedMs * static_cast<float>(Tn.MomentumShare * (bSever ? 1.0 : 2.0)) * 100.f;
		if (D.bSimulating && D.Comp.IsValid())
		{
			D.Comp->AddImpulseAtLocation(D.bFragment ? GroundSafeImpulse(D.Comp.Get(), Imp, D.MassKg) : Imp, P);
		}
		else
		{
			D.bWantSimulate = true;
			D.PendingImpulses.Add(TPair<FVector, FVector>(P, Imp));
		}
	}
	LaunchJob(DIdx);
	if (bNew && D.MemberRecs.Num() > 1)
	{
		for (const int32 Mi : Damaged[DIdx].MemberRecs)
		{
			LaunchJob(Mi);
		}
	}
	if (Cut.bThrust) { return Finish(bThrough ? TEXT("thrust through") : TEXT("thrust stopped")); }
	return Finish(bSever ? TEXT("severed: plane cut queued") : (Out.bStuck ? TEXT("partial: blade stuck, kerf queued") : TEXT("partial: kerf queued")));
}
