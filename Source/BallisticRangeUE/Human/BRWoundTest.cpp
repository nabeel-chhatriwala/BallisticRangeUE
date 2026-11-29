// W4 WOUND: console acceptance tests + debug commands (report "Seven phases" validation targets, phases 1 + 2).
//   br.human.WoundTest [gel|phys|grid|mc|all]   PASS / FAIL lines with numbers (gelatin anchors, Pulse MAP curve, class II at
//                                              250 mL/min, sheep carotid, heart O2 reserve, shot grid, Monte Carlo)
//   br.human.Gel <cartridge> [v] [cm]          gelatin profile of one load
//   br.human.MonteCarlo <gun|cart=id> [n=2000] [dist=7] [sigma=12] [v=] [window=30]   P(incap | torso hit)
//   br.human.Vitals [leaks]                    vitals of every human target (+ live leaks)
//   br.human.HitGrid                           named shots through the first human target (dry run, no publish)
//   br.human.Probe                             physics hull vs anatomy along the torso / head (calibration)
//   br.human.Shoot <structure> [gun] [front|back|left|right] [dist=m]   REAL shot through br.Fire at a structure
#include "CoreMinimal.h"
#include "AnimationRuntime.h"
#include "Ballistics/BallisticsSubsystem.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRVitalsComponent.h"
#include "Human/BRWoundBallistics.h"
#include "Human/BRWoundComponent.h"
#include "Human/BRWoundData.h"
#include "Data/BRBehaviour.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/BodySetup.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWoundTest, Log, All);

namespace BRWoundTest
{
	void Say(FOutputDevice& Ar, const FString& S)
	{
		UE_LOG(LogBRWoundTest, Log, TEXT("%s"), *S);
		Ar.Log(S);
	}

	FString Arg(const TArray<FString>& A, const TCHAR* Key, const FString& Def)
	{
		const FString K = FString(Key) + TEXT("=");
		for (const FString& S : A)
		{
			if (S.StartsWith(K))
			{
				return S.Mid(K.Len());
			}
		}
		return Def;
	}

	ABRHumanTarget* FirstHuman(UWorld* W)
	{
		if (!W)
		{
			return nullptr;
		}
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (It->GetBody() && It->GetBody()->GetSkinnedAsset())
			{
				return *It;
			}
		}
		return nullptr;
	}

	struct FGelRes
	{
		float PeakN = 0.f, PeakS = 0.f, E15 = 0.f, Depth = 0.f, MaxCavS = 0.f, MaxPermMm = 0.f, E0 = 0.f;
		bool bFrag = false, bStopped = false;
	};

	FGelRes Gel(const FBRCartridgeDef& C, float V, float LenCm, const TCHAR* Tissue = TEXT("gelatin"), uint32 Seed = 7, float FragRoll = -1.f)
	{
		const FBRWoundDataSet& D = BRWoundData::Get();
		TArray<FBRChannelPiece> Pc;
		FBRChannelPiece P;
		P.Structure = Tissue;
		P.Tissue = &D.Tissue(Tissue);
		P.S0 = 0.f;
		P.S1 = LenCm;
		Pc.Add(P);
		FBRBulletSim S;
		S.Init(C, D.Bone, V, C.MassKg, 0, Seed, 15.f);
		if (FragRoll >= 0.f)
		{
			S.FragRoll = FragRoll;
		}
		TArray<FBRPieceResult> R;
		S.Run(Pc, 0, 0.f, R);
		FGelRes G;
		G.PeakN = S.PeakForceN;
		G.PeakS = S.PeakForceS;
		G.E15 = S.E15J;
		G.Depth = S.bStopped ? S.StopS : LenCm;
		G.MaxCavS = S.PeakForceS;
		G.MaxPermMm = 20.f * S.MaxPermR;
		G.E0 = S.E0;
		G.bFrag = S.bFragmented;
		G.bStopped = S.bStopped;
		return G;
	}

	int32 RunGel(FOutputDevice& Ar)
	{
		const FBRWoundDataSet& D = BRWoundData::Get();
		int32 Fails = 0;
		for (const auto& KV : D.Cartridges)
		{
			const FBRCartridgeDef& C = KV.Value;
			if (C.AnchorV <= 0.f)
			{
				continue;
			}
			const FGelRes G = Gel(C, C.AnchorV, 100.f);
			bool bOk = true;
			FString Why;
			if (C.AnchorPeakN > 0.f && FMath::Abs(G.PeakN - C.AnchorPeakN) > 0.15f * C.AnchorPeakN)
			{
				bOk = false;
				Why += TEXT(" peak");
			}
			if (C.AnchorE15 > 0.f && FMath::Abs(G.E15 - C.AnchorE15) > 0.15f * C.AnchorE15)
			{
				bOk = false;
				Why += TEXT(" E15");
			}
			if (C.AnchorDepthHi > 0.f && (G.Depth < C.AnchorDepthLo || G.Depth > C.AnchorDepthHi))
			{
				bOk = false;
				Why += TEXT(" depth");
			}
			if (C.AnchorMaxCavHi > 0.f && (G.MaxCavS < C.AnchorMaxCavLo || G.MaxCavS > C.AnchorMaxCavHi))
			{
				bOk = false;
				Why += TEXT(" maxCavityDepth");
			}
			if (C.AnchorPermHiMm > 0.f && (G.MaxPermMm < C.AnchorPermLoMm || G.MaxPermMm > C.AnchorPermHiMm))
			{
				bOk = false;
				Why += TEXT(" permHeight");
			}
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST gel %s %-18s v %4.0f E0 %5.0f J: peak %5.0f N @ %4.1f cm (anchor %4.0f) E15 %4.0f J (anchor %4.0f) depth %5.1f cm = %4.1f in (%.1f-%.1f) maxPerm %.1f mm%s"),
			                        bOk ? TEXT("PASS") : TEXT("FAIL"), *C.Id.ToString(), C.AnchorV, G.E0, G.PeakN, G.PeakS, C.AnchorPeakN, G.E15, C.AnchorE15, G.Depth,
			                        G.Depth / 2.54f, C.AnchorDepthLo, C.AnchorDepthHi, G.MaxPermMm, *Why));
		}
		// 5.56 fragmentation window: 2,500-2,700 fps (AR15.com Ammo Oracle / Fackler): P(break) by impact speed, 200 rolls each
		if (const FBRCartridgeDef* M = D.Cartridges.Find(TEXT("556_m855")))
		{
			FString Row;
			bool bOk = true;
			for (const float Fps : {2300.f, 2500.f, 2600.f, 2700.f, 2900.f})
			{
				int32 N = 0;
				for (int32 K = 0; K < 200; ++K)
				{
					N += Gel(*M, Fps * 0.3048f, 60.f, TEXT("gelatin"), 1000 + K).bFrag ? 1 : 0;
				}
				Row += FString::Printf(TEXT(" %.0f fps %.2f"), Fps, N / 200.f);
				if ((Fps <= 2500.f && N > 10) || (Fps >= 2700.f && N < 190))
				{
					bOk = false;
				}
			}
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST gel %s 5.56 M855 fragmentation P:%s (0 below 2,500 fps, 1 above 2,700)"), bOk ? TEXT("PASS") : TEXT("FAIL"), *Row));
		}
		// skin perforation thresholds (DiMaio 1982: .38 RN 58 m/s; Fackler: expanded JHP ~76 m/s)
		{
			FBRCartridgeDef Rn = D.Cartridges.FindRef(TEXT("9x19_fmj124"));
			Rn.NeckCm = 999.f;
			Rn.YawRateDegCm = 0.f;
			float Vthr = 0.f, VthrJ = 0.f;
			for (float V = 20.f; V < 200.f; V += 1.f)
			{
				const FGelRes G = Gel(Rn, V, 0.2f, TEXT("skin"));
				if (!G.bStopped)
				{
					Vthr = V;
					break;
				}
			}
			FBRCartridgeDef Ex = D.Cartridges.FindRef(TEXT("9x19_jhp147"));
			Ex.ExpLenCm = 0.01f;
			Ex.ExpVMin = 0.f;
			for (float V = 20.f; V < 200.f; V += 1.f)
			{
				FBRWoundDataSet const& DD = D;
				TArray<FBRChannelPiece> Pc;
				FBRChannelPiece P0;
				P0.Tissue = &DD.Tissue(TEXT("skin"));
				P0.S0 = 0.f;
				P0.S1 = 0.2f;
				Pc.Add(P0);
				FBRBulletSim S;
				S.Init(Ex, DD.Bone, V, Ex.MassKg, 0, 1, 15.f);
				S.D = Ex.DiameterM * Ex.ExpRatio;
				TArray<FBRPieceResult> R;
				S.Run(Pc, 0, 0.f, R);
				if (!S.bStopped)
				{
					VthrJ = V;
					break;
				}
			}
			const bool bOk = Vthr >= 40.f && Vthr <= 75.f && VthrJ >= 60.f && VthrJ <= 95.f;
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST gel %s skin perforation: 9 mm round nose %.0f m/s (DiMaio .38 RN ~58), expanded 147 gr JHP %.0f m/s (Fackler ~76)"),
			                        bOk ? TEXT("PASS") : TEXT("FAIL"), Vthr, VthrJ));
		}
		return Fails;
	}

	FBRLeakSpec FixedLeak(float MlMin)
	{
		FBRLeakSpec L;
		L.Pressure = EBRLeakPressure::Fixed;
		L.FixedMlMin = MlMin;
		L.Target = EBRBleedTarget::External;
		return L;
	}

	int32 RunPhys(FOutputDevice& Ar)
	{
		const FBRPhysioDef& P = BRWoundData::Get().Phys;
		int32 Fails = 0;
		const float V0 = 5518.f, Co0 = 5.6f;   // Pulse standard male
		// 1. Pulse MAP curve (graded slow haemorrhage 1 % V0 / min): flat to ~20 %, ~linear fall, plateau 35-45 %, collapse
		{
			FBRPhysioState S;
			S.Init(P, V0, Co0, 10.f);
			S.AddLeak(P, FixedLeak(0.01f * V0));
			const float Marks[] = {0.05f, 0.10f, 0.15f, 0.20f, 0.25f, 0.30f, 0.33f, 0.35f, 0.38f, 0.40f, 0.42f, 0.44f, 0.46f, 0.48f};
			float Map[UE_ARRAY_COUNT(Marks)] = {0}, Hr[UE_ARRAY_COUNT(Marks)] = {0};
			int32 Mi = 0;
			FString Row;
			while (Mi < (int32)UE_ARRAY_COUNT(Marks) && S.T < 4000.f)
			{
				S.Step(P, 1.f / 30.f);
				if (S.LossFrac() >= Marks[Mi])
				{
					Map[Mi] = S.MAP;
					Hr[Mi] = S.HR;
					Row += FString::Printf(TEXT(" %.0f%%:%.0f/%.0f"), Marks[Mi] * 100.f, S.MAP, S.HR);
					++Mi;
				}
			}
			const bool bFlat = Map[3] >= 0.88f * P.Map0 && Map[1] >= 0.93f * P.Map0;
			const bool bFall = Map[5] > 50.f && Map[5] < 80.f;
			const bool bPlateau = Map[7] >= 38.f && Map[7] <= 52.f && Map[9] >= 38.f && Map[9] <= 50.f && Map[10] >= 36.f;
			const bool bCollapse = Map[13] < 25.f;
			const bool bHr = Hr[1] < 100.f && Hr[3] >= 100.f && Hr[3] <= 125.f && Hr[6] > 120.f && Hr[9] > 120.f;
			const bool bOk = bFlat && bFall && bPlateau && bCollapse && bHr;
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST phys %s Pulse MAP curve (loss:MAP/HR):%s [flat %d fall %d plateau %d collapse %d ATLS-HR %d]"), bOk ? TEXT("PASS") : TEXT("FAIL"),
			                        *Row, bFlat, bFall, bPlateau, bCollapse, bHr));
		}
		// 2. 250 mL/min reaches ATLS class II in ~4 min (Pulse class-2 scenario)
		{
			FBRPhysioState S;
			S.Init(P, V0, Co0, 10.f);
			S.AddLeak(P, FixedLeak(250.f));
			float T2 = -1.f;
			int32 C4 = 0;
			while (S.T < 300.f)
			{
				S.Step(P, 1.f / 30.f);
				if (T2 < 0.f && S.ShockClass() >= 2)
				{
					T2 = S.T;
				}
				if (C4 == 0 && S.T >= 240.f)
				{
					C4 = S.ShockClass();
				}
			}
			const bool bOk = T2 >= 180.f && T2 <= 270.f && C4 == 2;
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST phys %s 250 mL/min: class II at %.2f min, class %d at 4 min (lost %.0f mL), MAP %.0f HR %.0f"), bOk ? TEXT("PASS") : TEXT("FAIL"),
			                        T2 / 60.f, C4, S.V0 - S.V, S.MAP, S.HR));
		}
		// 3. sheep carotid 2.5 mm side hole: ~400 -> < 100 mL/min within 5 min (PubMed 22166236)
		{
			FBRPhysioState S;
			S.Init(P, V0, Co0, 10.f);
			FBRLeakSpec L;
			L.Pressure = EBRLeakPressure::Arterial;
			L.AreaMm2 = PI * 1.25f * 1.25f;
			L.CapMlMin = 600.f;
			const FBRHemoClass& H = P.HemoOf(TEXT("large_artery"));
			L.TauS = H.PartialTauS;
			L.CMin = H.CMin;
			S.AddLeak(P, L);
			S.Step(P, 1.f / 30.f);
			const float Q0 = S.Leaks[0].FlowMlMin;
			float Q5 = 0.f, TStop = -1.f;
			FString Row;
			while (S.T < 1500.f)
			{
				S.Step(P, 1.f / 30.f);
				const int32 Sec = FMath::FloorToInt(S.T);
				if (Sec % 60 == 0 && FMath::Abs(S.T - Sec) < 1.f / 30.f)
				{
					Row += FString::Printf(TEXT(" %dmin:%.0f"), Sec / 60, S.Leaks[0].FlowMlMin);
				}
				if (Q5 <= 0.f && S.T >= 300.f)
				{
					Q5 = S.Leaks[0].FlowMlMin;
				}
				if (TStop < 0.f && S.Leaks[0].FlowMlMin < 5.f)
				{
					TStop = S.T;
				}
			}
			const bool bOk = Q0 >= 330.f && Q0 <= 480.f && Q5 < 100.f;
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST phys %s sheep carotid 2.5 mm hole: %.0f mL/min at start, %.0f at 5 min, < 5 mL/min after %.1f min (study ~17), lost %.0f mL;%s"),
			                        bOk ? TEXT("PASS") : TEXT("FAIL"), Q0, Q5, TStop / 60.f, S.V0 - S.V, *Row));
		}
		// 4. heart destroyed: voluntary action retained for the O2 reserve, 5-15 s (FBI 1989; Newgard ~5 s)
		{
			FRandomStream R(42);
			float Lo = 1e9f, Hi = 0.f, Sum = 0.f;
			const int32 N = 200;
			for (int32 K = 0; K < N; ++K)
			{
				FBRWoundOutcome O;
				O.PumpFactor = P.PumpDestroyed;
				O.bCirculatory = true;
				FBRLeakSpec L;
				L.Pressure = EBRLeakPressure::Ventricle;
				L.PresFrac = 0.6f;
				L.AreaMm2 = 2.f * PI * 0.5f * 0.5f * 100.f;
				L.CapMlMin = 5600.f;
				L.Target = EBRBleedTarget::Thorax;
				O.Leaks.Add(L);
				FName Cause;
				const float T = FBRPhysioState::PredictIncap(P, V0, Co0, R.FRandRange(P.O2ReserveLoS, P.O2ReserveHiS), O, 60.f, Cause, 1.f / 60.f);
				Lo = FMath::Min(Lo, T);
				Hi = FMath::Max(Hi, T);
				Sum += T;
			}
			const bool bOk = Lo >= 4.5f && Hi <= 16.f && Lo > 0.f;
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST phys %s heart destroyed: unconscious after %.1f-%.1f s (mean %.1f, n %d; target 5-15 s)"), bOk ? TEXT("PASS") : TEXT("FAIL"), Lo, Hi,
			                        Sum / N, N));
		}
		// 5. informational: aortic transection and femoral bleeds (report time courses)
		{
			auto Run = [&](const TCHAR* Name, float Area, float Cap, float Tau, bool bArt)
			{
				FBRPhysioState S;
				S.Init(P, V0, Co0, 10.f);
				FBRLeakSpec L;
				L.Pressure = bArt ? EBRLeakPressure::Arterial : EBRLeakPressure::Venous;
				L.AreaMm2 = Area;
				L.CapMlMin = Cap;
				L.TauS = Tau;
				L.CMin = 0.f;
				S.AddLeak(P, L);
				float T30 = -1.f;
				float Q0 = 0.f;
				while (S.T < 1800.f && !S.bUnconscious)
				{
					S.Step(P, 1.f / 30.f);
					if (Q0 <= 0.f)
					{
						Q0 = S.Leaks[0].FlowMlMin;
					}
					if (T30 < 0.f && S.LossFrac() >= 0.3f)
					{
						T30 = S.T;
					}
				}
				Say(Ar, FString::Printf(TEXT("BRWOUNDTEST phys INFO %s: %.0f mL/min initial, 30 %% loss at %.0f s, unconscious at %.0f s (loss %.0f %%, MAP %.0f)"), Name, Q0, T30,
				                        S.TUnconscious, S.LossFrac() * 100.f, S.MAP));
			};
			Run(TEXT("thoracic aorta transected"), 2.f * PI * 1.2f * 1.2f * 100.f, 5600.f, 0.f, true);
			Run(TEXT("common femoral partial 5 mm2 (cap 1x 236)"), 5.f, 236.f, 0.f, true);
			Run(TEXT("common femoral open transection (cap 3x 236)"), PI * 0.45f * 0.45f * 100.f * P.TransectedBackBleed, 3.f * 236.f, 0.f, true);
			Run(TEXT("femoral vein 0.5 cm2 standing (h -80 cm)"), 50.f, 230.f, 120.f, false);
		}
		return Fails;
	}

	struct FShotSpec
	{
		const TCHAR* Structure;
		FVector RefDir;   // travel direction in the body's reference frame (+X left, +Y front, +Z up)
		const TCHAR* Gun;
	};

	/** "id" or "id#n" (the n-th primitive of that structure, e.g. femur_l#3 = a shaft piece). */
	int32 FindPrim(const FBRAnatomyModel& A, const FString& Spec)
	{
		FString Id = Spec, Nth;
		int32 N = 0;
		if (Spec.Split(TEXT("#"), &Id, &Nth))
		{
			N = FCString::Atoi(*Nth);
		}
		const FName Name(*Id);
		for (int32 I = 0, K = 0; I < A.Prims.Num(); ++I)
		{
			if (A.Prims[I].Id == Name && K++ == N)
			{
				return I;
			}
		}
		return INDEX_NONE;
	}

	/** Shooting direction for a reference-frame side, levelled (a standing shooter: no tilt from the posed spine) unless
	 *  the direction is vertical. */
	FVector ShotDir(const FBRAnatomyModel& A, int32 Pi, const FVector& RefDir)
	{
		const int32 X = A.PrimXf[Pi];
		const FVector D = A.XfWorld[X].TransformVector(A.XfRef[X].InverseTransformVector(RefDir)).GetSafeNormal();
		const FVector H = D.GetSafeNormal2D();
		return FMath::Abs(RefDir.Z) > 0.5 || H.IsNearlyZero() ? D : H;
	}

	/** Fires an analytic (dry) shot at a structure; returns the result. */
	bool ShootStructure(UBRWoundComponent* Wc, FName Structure, const FVector& RefDir, const FBRCartridgeDef& Cart, float V, uint32 Seed, FBRWoundResult& Out,
	                    FVector* OutAim = nullptr, FVector* OutDir = nullptr, const FVector& OffRef = FVector::ZeroVector)
	{
		ABRHumanTarget* T = Wc ? Wc->GetTarget() : nullptr;
		if (!T)
		{
			return false;
		}
		const FBRAnatomyModel& A = Wc->GetAnatomy();
		const int32 Pi = FindPrim(A, Structure.ToString());
		if (Pi == INDEX_NONE)
		{
			return false;
		}
		const int32 Xo = A.PrimXf[Pi];
		const FVector Aim = A.PrimWorldCenter(Pi) + A.XfWorld[Xo].TransformVector(A.XfRef[Xo].InverseTransformVector(OffRef));
		const FVector Dir = ShotDir(A, Pi, RefDir);
		if (OutAim)
		{
			*OutAim = Aim;
		}
		if (OutDir)
		{
			*OutDir = Dir;
		}
		FHitResult H;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRWoundTest), false);
		if (!T->GetBody()->LineTraceComponent(H, Aim - Dir * 120.0, Aim + Dir * 120.0, Q))
		{
			return false;
		}
		const FName Bone = H.BoneName.IsNone() ? T->NearestBone(FVector(H.ImpactPoint)) : H.BoneName;
		return Wc->ComputeWound(FVector(H.ImpactPoint), FVector(H.ImpactNormal), Bone, Dir, V, Cart.MassKg, Cart, Cart.Gun, Seed, Out);
	}

	FString ChannelText(const FBRWoundResult& R, int32 Max = 40)
	{
		FString S;
		int32 N = 0;
		for (const FBRWoundSegment& G : R.W.Channel)
		{
			if (++N > Max)
			{
				S += TEXT(" ...");
				break;
			}
			S += FString::Printf(TEXT(" %s%s"), *G.Structure.ToString(), G.bDestroyed ? TEXT("(X)") : TEXT(""));
		}
		return S;
	}

	int32 RunGrid(UWorld* W, FOutputDevice& Ar)
	{
		ABRHumanTarget* T = FirstHuman(W);
		UBRWoundComponent* Wc = T ? T->FindComponentByClass<UBRWoundComponent>() : nullptr;
		if (!Wc)
		{
			Say(Ar, TEXT("BRWOUNDTEST grid SKIP: no human target with a mesh + BRWoundComponent in the world (br.Spawn human_test dist=6)"));
			return 1;
		}
		const FBRWoundDataSet& D = BRWoundData::Get();
		const FBRCartridgeDef Cart = D.Cartridges.FindRef(TEXT("9x19_fmj124"));
		const FVector Back(0, -1, 0), Front(0, 1, 0), FromLeft(-1, 0, 0), FromRight(1, 0, 0);
		const FShotSpec Grid[] = {
			{TEXT("heart"), Back}, {TEXT("lung_r"), Back}, {TEXT("lung_l"), Back}, {TEXT("liver"), Back}, {TEXT("stomach"), Back},
			{TEXT("spleen"), FromLeft}, {TEXT("kidney_l"), Front}, {TEXT("kidney_r"), Front}, {TEXT("aorta"), Back}, {TEXT("vena_cava_inf"), Back},
			{TEXT("cord_T8"), Front}, {TEXT("vert_L3"), Front}, {TEXT("brain"), Back}, {TEXT("brainstem"), Front}, {TEXT("carotid_common_l"), FromLeft},
			{TEXT("femur_l#3"), Back}, {TEXT("femoral_artery_common_l"), Back}, {TEXT("humerus_l"), FromLeft}, {TEXT("tibia_l"), Back},
			{TEXT("iliac_external_l"), Back}, {TEXT("bladder"), Back}, {TEXT("brachial_artery_l"), Back}, {TEXT("cord_C2"), Front}};
		int32 Pass = 0, N = 0;
		for (int32 K = 0; K < (int32)UE_ARRAY_COUNT(Grid); ++K)
		{
			const FShotSpec& G = Grid[K];
			FBRWoundResult R;
			FVector Aim, Dir;
			++N;
			if (!ShootStructure(Wc, G.Structure, G.RefDir, Cart, 360.f, 100 + K, R, &Aim, &Dir))
			{
				Say(Ar, FString::Printf(TEXT("BRWOUNDTEST grid FAIL %-24s: no hit on the body (structure missing or outside every physics body)"), G.Structure));
				continue;
			}
			bool bFound = false;
			FString Want = G.Structure, Tail;
			Want.Split(TEXT("#"), &Want, &Tail);
			for (const FBRWoundSegment& S : R.W.Channel)
			{
				bFound |= S.Structure == FName(*Want);
			}
			Pass += bFound ? 1 : 0;
			const float AimDepth = static_cast<float>(FVector::DotProduct(Aim - R.W.EntryWorld, Dir));
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST grid %s %-24s entry %-12s centre at %4.1f cm, channel %4.1f cm%s:%s"), bFound ? TEXT("PASS") : TEXT("FAIL"), G.Structure,
			                        *R.W.EntryBone.ToString(), AimDepth, R.ChannelCm, AimDepth > R.ChannelCm ? TEXT(" (CENTRE OUTSIDE THE HULL)") : TEXT(""), *ChannelText(R)));
		}
		Say(Ar, FString::Printf(TEXT("BRWOUNDTEST grid %s %d / %d shots classified to the intended structure"), Pass == N ? TEXT("PASS") : TEXT("FAIL"), Pass, N));
		return Pass == N ? 0 : 1;
	}

	struct FMcStats
	{
		int32 Shots = 0, Torso = 0, Incap = 0;
		TMap<FName, int32> Causes;
		float E15 = 0.f, Dep = 0.f;
		int32 Heart = 0, Exit = 0, Frag = 0;
	};

	FMcStats MonteCarlo(UWorld* W, const FBRCartridgeDef& Cart, float V, int32 N, float DistM, float SigmaCm, float WindowS, uint32 Seed)
	{
		FMcStats St;
		ABRHumanTarget* T = FirstHuman(W);
		UBRWoundComponent* Wc = T ? T->FindComponentByClass<UBRWoundComponent>() : nullptr;
		if (!Wc)
		{
			return St;
		}
		const FBRWoundDataSet& D = BRWoundData::Get();
		const FBRPhysioDef& P = D.Phys;
		const FBRAnatomyModel& A = Wc->GetAnatomy();
		const int32* Tf = A.FirstPrim.Find(TEXT("thorax_fill"));
		if (!Tf)
		{
			return St;
		}
		const int32 X = A.PrimXf[*Tf];
		// centre mass: mid-chest (sternum level), shooter in front of the target
		const FVector Aim = A.PrimWorldCenter(*Tf) + A.XfWorld[X].TransformVector(A.XfRef[X].InverseTransformVector(FVector(0, 0, -6)));
		const FVector Dir = ShotDir(A, *Tf, FVector(0, -1, 0));
		FVector U, Vv;
		Dir.FindBestAxisVectors(U, Vv);
		FRandomStream R(static_cast<int32>(Seed));
		const float V0 = Wc->GetVitals() ? Wc->GetVitals()->GetPhys().V0 : 5300.f;
		const float Co0 = Wc->GetVitals() ? Wc->GetVitals()->GetPhys().Co0 : 5.6f;
		const TSet<FName> TorsoSegs = {TEXT("torso")};
		for (int32 K = 0; K < N; ++K)
		{
			// Box-Muller: two independent normal deviates (horizontal / vertical scatter around the aim point)
			const float Rr = SigmaCm * FMath::Sqrt(-2.f * FMath::Loge(FMath::Max(1e-6f, R.GetFraction())));
			const float Ph = 2.f * PI * R.GetFraction();
			const FVector Pt = Aim + U * (Rr * FMath::Cos(Ph)) + Vv * (Rr * FMath::Sin(Ph));
			++St.Shots;
			FHitResult H;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(BRWoundMC), false);
			if (!T->GetBody()->LineTraceComponent(H, Pt - Dir * (DistM * 100.0), Pt + Dir * 150.0, Q))
			{
				continue;
			}
			const FName Bone = H.BoneName.IsNone() ? T->NearestBone(FVector(H.ImpactPoint)) : H.BoneName;
			if (!TorsoSegs.Contains(Wc->SegmentOf(Bone)))
			{
				continue;
			}
			FBRWoundResult Wr;
			if (!Wc->ComputeWound(FVector(H.ImpactPoint), FVector(H.ImpactNormal), Bone, Dir, V, Cart.MassKg, Cart, Cart.Gun, Seed * 7919u + K, Wr))
			{
				continue;
			}
			++St.Torso;
			St.E15 += Wr.Outcome.E15J;
			St.Dep += Wr.W.DepositedJ;
			St.Exit += Wr.W.bExit ? 1 : 0;
			St.Frag += Wr.W.bFragmented ? 1 : 0;
			for (const FBRWoundSegment& G : Wr.W.Channel)
			{
				if (G.Structure == FName(TEXT("heart")))
				{
					++St.Heart;
					break;
				}
			}
			FName Cause;
			const float Ti = FBRPhysioState::PredictIncap(P, V0, Co0, R.FRandRange(P.O2ReserveLoS, P.O2ReserveHiS), Wr.Outcome, WindowS, Cause, 0.1f);
			if (Ti >= 0.f)
			{
				++St.Incap;
				St.Causes.FindOrAdd(Cause)++;
			}
		}
		return St;
	}

	FString McText(const TCHAR* Label, const FMcStats& S, float WindowS)
	{
		FString C;
		for (const auto& KV : S.Causes)
		{
			C += FString::Printf(TEXT(" %s %d"), *KV.Key.ToString(), KV.Value);
		}
		const float Pi = S.Torso > 0 ? static_cast<float>(S.Incap) / S.Torso : 0.f;
		return FString::Printf(TEXT("%s: P(incap <= %.0f s | torso hit) = %.3f (%d / %d torso hits of %d shots; mean E15 %.0f J, deposited %.0f J, heart %.1f %%, exit %.0f %%, frag %.0f %%; causes:%s)"),
		                       Label, WindowS, Pi, S.Incap, S.Torso, S.Shots, S.Torso ? S.E15 / S.Torso : 0.f, S.Torso ? S.Dep / S.Torso : 0.f,
		                       S.Torso ? 100.f * S.Heart / S.Torso : 0.f, S.Torso ? 100.f * S.Exit / S.Torso : 0.f, S.Torso ? 100.f * S.Frag / S.Torso : 0.f, *C);
	}

	bool CartForGun(FName Gun, FBRCartridgeDef& Out, float& OutMv)
	{
		FBallisticGunInfo G;
		FBallisticCaliberInfo Cal;
		if (!UBallisticsSubsystem::FindGun(Gun, G) || !UBallisticsSubsystem::FindCaliber(G.CaliberId, Cal))
		{
			return false;
		}
		Out = UBRWoundComponent::CartridgeFor(static_cast<float>(Cal.MassKg), static_cast<float>(Cal.DiameterM), static_cast<float>(G.MuzzleVelocityMs));
		OutMv = static_cast<float>(G.MuzzleVelocityMs);
		return true;
	}

	int32 RunMc(UWorld* W, FOutputDevice& Ar, int32 N)
	{
		const FBRPhysioDef& P = BRWoundData::Get().Phys;
		if (!FirstHuman(W))
		{
			Say(Ar, TEXT("BRWOUNDTEST mc SKIP: no human target (br.Spawn human_test dist=6)"));
			return 1;
		}
		int32 Fails = 0;
		struct FCase
		{
			const TCHAR* Gun;
			float DistM, Sigma, Lo, Hi;
		};
		const FCase Cases[] = {{TEXT("p17"), 7.f, 12.f, 0.33f, 0.52f}, {TEXT("ar15"), 15.f, 10.f, 0.8f, 1.01f}, {TEXT("m700"), 15.f, 10.f, 0.8f, 1.01f}};
		for (const FCase& C : Cases)
		{
			FBRCartridgeDef Cart;
			float Mv = 0.f;
			if (!CartForGun(C.Gun, Cart, Mv))
			{
				continue;
			}
			const float V = Mv - 0.6f * C.DistM;   // (design) short-range speed loss
			const FMcStats S = MonteCarlo(W, Cart, V, N, C.DistM, C.Sigma, P.EvalWindowS, 12345);
			const float Pi = S.Torso > 0 ? static_cast<float>(S.Incap) / S.Torso : 0.f;
			const bool bOk = S.Torso > N / 4 && Pi >= C.Lo && Pi <= C.Hi;
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST mc %s %s at %.0f m %.0f m/s sigma %.0f cm (target %.2f-%.2f) %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), C.Gun, C.DistM, V, C.Sigma,
			                        C.Lo, FMath::Min(1.f, C.Hi), *McText(*Cart.Id.ToString(), S, P.EvalWindowS)));
		}
		// CNS hits instant: brain stem / upper cord / brain shots through the anatomy
		{
			ABRHumanTarget* T = FirstHuman(W);
			UBRWoundComponent* Wc = T->FindComponentByClass<UBRWoundComponent>();
			int32 Inst = 0, Tot = 0, Dead = 0;
			FBRCartridgeDef Cart;
			float Mv = 0.f;
			CartForGun(TEXT("p17"), Cart, Mv);
			for (const TCHAR* S : {TEXT("brainstem"), TEXT("cord_C1"), TEXT("cord_C2"), TEXT("cord_C3")})
			{
				for (int32 K = 0; K < 10; ++K)
				{
					FBRWoundResult R;
					if (ShootStructure(Wc, S, FVector(0, 1, 0), Cart, 355.f, 500 + K * 13, R))
					{
						++Tot;
						Inst += R.Outcome.bCnsInstant ? 1 : 0;
						Dead += R.Outcome.DeathDelayS >= 0.f || R.Outcome.bInstantDeath ? 1 : 0;
					}
				}
			}
			// cerebrum matrix: 4 directions x 3 x 3 entry offsets (+-3.5 cm across the shot) x 4 roll seeds; counts hits that
			// destroyed cerebrum / cerebellum without the brain stem (the stem is the P ~ 1 tier above)
			int32 BInst = 0, BTot = 0;
			float FracSum = 0.f;
			const FVector Dirs[] = {FVector(0, -1, 0), FVector(0, 1, 0), FVector(-1, 0, 0), FVector(1, 0, 0)};
			for (int32 Di = 0; Di < 4; ++Di)
			{
				const FVector Dd = Dirs[Di];
				const FVector Ua = FMath::Abs(Dd.X) > 0.5 ? FVector(0, 1, 0) : FVector(1, 0, 0);
				for (int32 Ox = -1; Ox <= 1; ++Ox)
				{
					for (int32 Oz = -1; Oz <= 1; ++Oz)
					{
						for (int32 K = 0; K < 4; ++K)
						{
							FBRWoundResult R;
							const FVector Off = Ua * (3.5 * Ox) + FVector(0, 0, 3.5 * Oz);
							if (!ShootStructure(Wc, TEXT("brain"), Dd, Cart, 355.f, 900 + 131 * (Di * 36 + (Ox + 1) * 12 + (Oz + 1) * 4 + K), R, nullptr, nullptr, Off))
							{
								continue;
							}
							bool bStem = false;
							for (const FBRWoundSegment& G : R.W.Channel)
							{
								bStem |= G.Structure == FName(TEXT("brainstem"));
							}
							if (R.BrainFrac <= 0.f || bStem || R.W.CordLevel != NAME_None)
							{
								continue;
							}
							++BTot;
							FracSum += R.BrainFrac;
							BInst += R.Outcome.bCnsInstant ? 1 : 0;
						}
					}
				}
			}
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST mc INFO cerebrum matrix: %d cerebrum-only hits, mean destroyed fraction %.3f"), BTot, BTot ? FracSum / BTot : 0.f));
			const float Pb = BTot ? static_cast<float>(BInst) / BTot : 0.f;
			const bool bOk = Tot > 0 && Inst == Tot && BTot >= 40 && Pb >= 0.78f && Pb <= 0.97f;   // band 0.80-0.95 (+- sampling error)
			Fails += bOk ? 0 : 1;
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST mc %s CNS: brain stem / C1-C3 instant %d / %d (death scheduled %d), cerebrum P(instant) %.3f (%d / %d; report 0.80-0.95)"),
			                        bOk ? TEXT("PASS") : TEXT("FAIL"), Inst, Tot, Dead, Pb, BInst, BTot));
		}
		return Fails;
	}

	/** Primary blast table (BRBlast::Peak -> duration-scaled effective pressure -> eardrum / lung / lethality bands). */
	int32 RunBlast(FOutputDevice& Ar)
	{
		const FBRPhysioDef& P = BRWoundData::Get().Phys;
		for (const float Kg : {0.45f, 1.f, 5.f})
		{
			FString Row;
			for (const float M : {1.f, 2.f, 3.f, 5.f, 8.f})
			{
				float Kpa = 0.f, Imp = 0.f;
				BRBlast::Peak(Kg, M, Kpa, Imp);
				const float DurMs = Kpa > 0.f ? 2.f * Imp / (Kpa * 1000.f) * 1000.f : 0.f;
				const float Scale = FMath::Max(1.f, FMath::Pow(P.RefDurationMs / FMath::Max(0.05f, DurMs), P.DurationExp));
				const float Peff = Kpa / Scale;
				const float PEar = FMath::Clamp(FMath::Loge(FMath::Max(1.f, Kpa) / P.EardrumThrKPa) / FMath::Loge(P.Eardrum50KPa / P.EardrumThrKPa) * 0.5f, 0.f, 1.f);
				const float Sev = Peff >= P.LungThrKPa ? FMath::Clamp(FMath::Loge(Peff / P.LungThrKPa) / FMath::Loge(P.Lung50KPa / P.LungThrKPa), 0.f, 2.f) : 0.f;
				const float PL = Peff >= P.LungThrKPa ? FMath::Clamp(0.5f + 0.5f * FMath::Loge(Peff / P.Lethal50KPa) / FMath::Loge(2.f), 0.f, 1.f) : 0.f;
				Row += FString::Printf(TEXT(" | %.0f m: %.0f kPa %.0f Pa s t+ %.1f ms eff %.0f kPa ear %.2f lung %.2f lethal %.2f"), M, Kpa, Imp, DurMs, Peff, PEar, Sev, PL);
			}
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST blast INFO %.2f kg TNT%s"), Kg, *Row));
		}
		return 0;
	}

	int32 RunProbe(UWorld* W, FOutputDevice& Ar)
	{
		ABRHumanTarget* T = FirstHuman(W);
		UBRWoundComponent* Wc = T ? T->FindComponentByClass<UBRWoundComponent>() : nullptr;
		if (!Wc)
		{
			Say(Ar, TEXT("BRWOUNDTEST probe SKIP: no human target"));
			return 1;
		}
		USkeletalMeshComponent* Body = T->GetBody();
		const FBRAnatomyModel& A = Wc->GetAnatomy();
		Say(Ar, FString::Printf(TEXT("BRWOUNDTEST probe %s variant %s: %d bodies, anatomy %d prims (%d skipped), scale %.3f"), *T->GetName(), *T->GetVariant().ToString(),
		                        Body->Bodies.Num(), A.Prims.Num(), A.Skipped, A.Scale));
		for (const FBodyInstance* BI : Body->Bodies)
		{
			if (BI && BI->BodySetup.IsValid())
			{
				Say(Ar, FString::Printf(TEXT("BRWOUNDTEST probe body %s mass %.2f kg"), *BI->BodySetup->BoneName.ToString(), BI->GetBodyMass()));
			}
		}
		// along the reference-pose torso / head: hull front / back / left / right through the spine bones' reference positions
		const USkinnedAsset* Asset = Body->GetSkinnedAsset();
		const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
		for (const TCHAR* Bn : {TEXT("pelvis"), TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"), TEXT("neck_01"), TEXT("head")})
		{
			const int32 Bi = RS.FindBoneIndex(Bn);
			if (Bi == INDEX_NONE)
			{
				continue;
			}
			const FTransform Ref = FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Bi);
			const FTransform Wb = Body->GetBoneTransform(Bi);
			const FVector C = Ref.GetLocation();
			auto ToW = [&](const FVector& R) { return Wb.TransformPosition(Ref.InverseTransformPosition(R)); };
			auto ToR = [&](const FVector& Wp) { return Ref.TransformPosition(Wb.InverseTransformPosition(Wp)); };
			// per-body traces (as UBRWoundComponent::HullExit): the first surface hit coming from From towards To, in reference space
			auto Hit = [&](const FVector& From, const FVector& To, float& Out) -> bool
			{
				const FVector Wf = ToW(From), Wt = ToW(To);
				double Best = TNumericLimits<double>::Max();
				FVector BestP = FVector::ZeroVector;
				for (const FBodyInstance* BI : Body->Bodies)
				{
					FHitResult H;
					if (BI && BI->IsValidBodyInstance() && BI->LineTrace(H, Wf, Wt, false) && !H.bStartPenetrating)
					{
						const double D = FVector::Dist(Wf, FVector(H.ImpactPoint));
						if (D < Best)
						{
							Best = D;
							BestP = FVector(H.ImpactPoint);
						}
					}
				}
				if (Best == TNumericLimits<double>::Max())
				{
					return false;
				}
				const FVector R = ToR(BestP);
				Out = static_cast<float>(FMath::Abs(To.Y - From.Y) > 1.0 ? R.Y : R.X);
				return true;
			};
			float Fr = 0, Bk = 0, Lf = 0, Rt = 0;
			const bool b1 = Hit(C + FVector(0, 60, 0), C, Fr), b2 = Hit(C - FVector(0, 60, 0), C, Bk);
			const bool b3 = Hit(C + FVector(60, 0, 0), C, Lf), b4 = Hit(C - FVector(60, 0, 0), C, Rt);
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST probe %-9s ref (%.1f, %.1f, %.1f): hull front Y %s back Y %s left X %s right X %s"), Bn, C.X, C.Y, C.Z,
			                        b1 ? *FString::Printf(TEXT("%.1f"), Fr) : TEXT("-"), b2 ? *FString::Printf(TEXT("%.1f"), Bk) : TEXT("-"),
			                        b3 ? *FString::Printf(TEXT("%.1f"), Lf) : TEXT("-"), b4 ? *FString::Printf(TEXT("%.1f"), Rt) : TEXT("-")));
		}
		// trunk: hull front / back (reference space, through the spine_04 / spine_02 bones' frames) vs my column / sternum
		for (const TCHAR* Sid : {TEXT("vert_T4"), TEXT("vert_T8"), TEXT("vert_T12"), TEXT("vert_L3"), TEXT("sternum"), TEXT("heart"), TEXT("liver"), TEXT("skull"), TEXT("brain")})
		{
			const int32* Pi = A.FirstPrim.Find(Sid);
			if (!Pi)
			{
				continue;
			}
			const FBRAnatPrim& P = A.Prims[*Pi];
			const int32 X = A.PrimXf[*Pi];
			const FVector C = P.Shape == EBRPrimShape::Ellipsoid ? P.C : (P.A + P.B) * 0.5;
			auto ToWp = [&](const FVector& R) { return A.XfWorld[X].TransformPosition(A.XfRef[X].InverseTransformPosition(R)); };
			auto ToRp = [&](const FVector& Wp) { return A.XfRef[X].TransformPosition(A.XfWorld[X].InverseTransformPosition(Wp)); };
			float Front = 0.f, Back = 0.f;
			bool bF = false, bB = false;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const FVector From = C + FVector(0, Side == 0 ? 60 : -60, 0);
				double Best = TNumericLimits<double>::Max();
				FVector BestP = FVector::ZeroVector;
				for (const FBodyInstance* BI : Body->Bodies)
				{
					FHitResult H;
					if (BI && BI->IsValidBodyInstance() && BI->LineTrace(H, ToWp(From), ToWp(C), false) && !H.bStartPenetrating)
					{
						const double D = FVector::Dist(ToWp(From), FVector(H.ImpactPoint));
						if (D < Best)
						{
							Best = D;
							BestP = FVector(H.ImpactPoint);
						}
					}
				}
				if (Best < TNumericLimits<double>::Max())
				{
					(Side == 0 ? Front : Back) = static_cast<float>(ToRp(BestP).Y);
					(Side == 0 ? bF : bB) = true;
				}
			}
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST probe %-9s centre ref (%.1f, %.1f, %.1f) semiY %.1f: hull front Y %s back Y %s -> %.1f cm behind the front, %.1f cm in front of the back"), Sid,
			                        C.X, C.Y, C.Z, P.Shape == EBRPrimShape::Ellipsoid ? P.Semi.Y : P.Radius, bF ? *FString::Printf(TEXT("%.1f"), Front) : TEXT("-"),
			                        bB ? *FString::Printf(TEXT("%.1f"), Back) : TEXT("-"), Front - C.Y, C.Y - Back));
		}
		// structure centres outside every physics body (unreachable by bullets)
		int32 Out = 0;
		FString List;
		for (int32 I = 0; I < A.Prims.Num(); ++I)
		{
			const FVector Cw = A.PrimWorldCenter(I);
			bool bIn = false;
			for (const FBodyInstance* BI : Body->Bodies)
			{
				float D = 0.f;
				FVector Pt;
				if (BI && BI->IsValidBodyInstance() && BI->GetSquaredDistanceToBody(Cw, D, Pt) && D <= 0.25f)
				{
					bIn = true;
					break;
				}
			}
			if (!bIn)
			{
				++Out;
				if (List.Len() < 1500)
				{
					List += TEXT(" ") + A.Prims[I].Id.ToString();
				}
			}
		}
		Say(Ar, FString::Printf(TEXT("BRWOUNDTEST probe %d / %d prim centres outside the physics bodies:%s"), Out, A.Prims.Num(), *List));
		return 0;
	}

	void Cmd(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar, const FString& Which)
	{
		const FBRWoundDataSet& D = BRWoundData::Get();
		if (!D.Errors.IsEmpty())
		{
			Say(Ar, TEXT("BRWOUNDTEST data errors: ") + D.Errors);
		}
		if (Which == TEXT("test"))
		{
			const FString S = Args.Num() > 0 ? Args[0].ToLower() : TEXT("all");
			const int32 N = FCString::Atoi(*Arg(Args, TEXT("n"), TEXT("2000")));
			int32 Fails = 0;
			if (S == TEXT("gel") || S == TEXT("all"))
			{
				Fails += RunGel(Ar);
			}
			if (S == TEXT("phys") || S == TEXT("all"))
			{
				Fails += RunPhys(Ar);
			}
			if (S == TEXT("grid") || S == TEXT("all"))
			{
				Fails += RunGrid(W, Ar);
			}
			if (S == TEXT("mc") || S == TEXT("all"))
			{
				Fails += RunMc(W, Ar, N);
			}
			if (S == TEXT("blast") || S == TEXT("all"))
			{
				Fails += RunBlast(Ar);
			}
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST %s done: %d failure(s)"), *S, Fails));
		}
		else if (Which == TEXT("gelone"))
		{
			const FBRCartridgeDef* C = Args.Num() > 0 ? D.Cartridges.Find(FName(*Args[0])) : nullptr;
			if (!C)
			{
				Say(Ar, TEXT("br.human.Gel <cartridge> [v] [cm]"));
				return;
			}
			const float V = Args.Num() > 1 ? FCString::Atof(*Args[1]) : (C->AnchorV > 0.f ? C->AnchorV : 360.f);
			const float L = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 90.f;
			TArray<FBRChannelPiece> Pc;
			FBRChannelPiece P;
			P.Structure = TEXT("gelatin");
			P.Tissue = &D.Tissue(TEXT("gelatin"));
			P.S1 = L;
			Pc.Add(P);
			FBRBulletSim S;
			S.Init(*C, D.Bone, V, C->MassKg, 0, 7, 15.f);
			TArray<FBRPieceResult> R;
			S.Run(Pc, 0, 0.f, R);
			for (int32 I = 0; I < S.Profile.Num(); I += 10)
			{
				const FBRProfileSample& Q = S.Profile[I];
				Say(Ar, FString::Printf(TEXT("  %5.1f cm  F %6.0f N  v %5.0f m/s  yaw %3.0f  crush r %.2f  temp r %.2f cm"), Q.S, Q.ForceN, Q.SpeedMs, Q.YawDeg, Q.CrushR, Q.TempR));
			}
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST gel %s v %.0f: peak %.0f N @ %.1f cm, E15 %.0f J, depth %.1f cm, max temp r %.1f cm @ %.1f, frag %d"), *C->Id.ToString(), V,
			                        S.PeakForceN, S.PeakForceS, S.E15J, S.bStopped ? S.StopS : L, S.MaxTempR, S.MaxTempS, S.bFragmented ? 1 : 0));
		}
		else if (Which == TEXT("mc"))
		{
			FBRCartridgeDef Cart;
			float Mv = 0.f;
			const FString G = Args.Num() > 0 ? Args[0] : TEXT("p17");
			const FString CartId = Arg(Args, TEXT("cart"), TEXT(""));
			if (!CartId.IsEmpty())
			{
				const FBRCartridgeDef* C = D.Cartridges.Find(FName(*CartId));
				if (!C)
				{
					Say(Ar, TEXT("unknown cartridge ") + CartId);
					return;
				}
				Cart = *C;
				Mv = C->AnchorV > 0.f ? C->AnchorV : 360.f;
			}
			else if (!CartForGun(FName(*G), Cart, Mv))
			{
				Say(Ar, TEXT("unknown gun ") + G);
				return;
			}
			const float Dist = FCString::Atof(*Arg(Args, TEXT("dist"), TEXT("7")));
			const float V = FCString::Atof(*Arg(Args, TEXT("v"), FString::SanitizeFloat(Mv - 0.6f * Dist)));
			const int32 N = FCString::Atoi(*Arg(Args, TEXT("n"), TEXT("2000")));
			const float Sigma = FCString::Atof(*Arg(Args, TEXT("sigma"), TEXT("12")));
			const float Win = FCString::Atof(*Arg(Args, TEXT("window"), FString::SanitizeFloat(D.Phys.EvalWindowS)));
			const double T0 = FPlatformTime::Seconds();
			const FMcStats S = MonteCarlo(W, Cart, V, N, Dist, Sigma, Win, FCString::Atoi(*Arg(Args, TEXT("seed"), TEXT("12345"))));
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST mc %s %.0f m/s %.0f m sigma %.0f cm: %s [%.1f s]"), *Cart.Id.ToString(), V, Dist, Sigma, *McText(*Cart.Id.ToString(), S, Win),
			                        FPlatformTime::Seconds() - T0));
		}
		else if (Which == TEXT("vitals"))
		{
			const bool bLeaks = Args.Num() > 0 && Args[0] == TEXT("leaks");
			int32 N = 0;
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
			{
				const UBRVitalsComponent* V = It->FindComponentByClass<UBRVitalsComponent>();
				const UBRWoundComponent* Wc = It->FindComponentByClass<UBRWoundComponent>();
				const FBRVitals& Vi = It->Vitals;
				Say(Ar, FString::Printf(TEXT("BRHUMAN vitals %s: V %.0f / %.0f mL, MAP %.1f, HR %.0f, CO %.2f, ext %.1f int %.1f mL/min, class %d, state %d, tone %.2f, stand %d, incap %s @ %.1f, death @ %.1f, wounds %d"),
				                        *It->GetName(), Vi.BloodVolumeMl, Vi.BloodVolume0Ml, Vi.MAPmmHg, Vi.HeartRate, Vi.CardiacOutputLMin, Vi.ExternalBleedMlMin, Vi.InternalBleedMlMin,
				                        Vi.ShockClass, static_cast<int32>(Vi.State), Vi.Tone, Vi.bCanStand ? 1 : 0, *Vi.IncapCause.ToString(), Vi.TIncap, Vi.TDeath,
				                        Wc ? Wc->History.Num() : 0));
				{
					float ExtSum = 0.f, IntSum = 0.f;
					for (const FBRLeakFlow& F : Vi.Leaks)
					{
						(F.bExternal ? ExtSum : IntSum) += F.FlowMlMin;
					}
					Say(Ar, FString::Printf(TEXT("BRHUMAN vitals %s: Leaks %d entries, external sum %.3f mL/min vs ExternalBleedMlMin %.3f (%s), internal sum %.3f vs InternalBleedMlMin %.3f"),
					                        *It->GetName(), Vi.Leaks.Num(), ExtSum, Vi.ExternalBleedMlMin,
					                        FMath::Abs(ExtSum - Vi.ExternalBleedMlMin) <= 1e-3f * FMath::Max(1.f, Vi.ExternalBleedMlMin) ? TEXT("MATCH") : TEXT("MISMATCH"), IntSum,
					                        Vi.InternalBleedMlMin));
					if (bLeaks)
					{
						for (const FBRLeakFlow& F : Vi.Leaks)
						{
							Say(Ar, FString::Printf(TEXT("   Vitals.Leaks w%d b%d %-9s %s %7.2f mL/min at %s %s"), F.WoundId, F.BleedIndex, BRWoundData::KindName(F.Kind),
							                        F.bExternal ? TEXT("external") : TEXT("internal"), F.FlowMlMin, *F.Bone.ToString(), *F.BoneLocalPos.ToString()));
						}
					}
				}
				if (V)
				{
					Say(Ar, TEXT("   ") + V->Describe(bLeaks));
					FString H;
					for (int32 I = FMath::Max(0, V->History.Num() - 12); I < V->History.Num(); ++I)
					{
						H += FString::Printf(TEXT(" [t%.0f V%.0f MAP%.0f ext%.0f]"), V->History[I].X, V->History[I].Y, V->History[I].Z, V->History[I].W);
					}
					Say(Ar, TEXT("   history:") + H);
				}
				if (Wc && !Wc->LastSummary.IsEmpty())
				{
					Say(Ar, TEXT("   last wound: ") + Wc->LastSummary);
				}
				++N;
			}
			if (N == 0)
			{
				Say(Ar, TEXT("BRHUMAN vitals: no human targets"));
			}
		}
		else if (Which == TEXT("grid"))
		{
			RunGrid(W, Ar);
		}
		else if (Which == TEXT("probe"))
		{
			RunProbe(W, Ar);
		}
		else if (Which == TEXT("blast"))
		{
			ABRHumanTarget* T = FirstHuman(W);
			UBRWoundComponent* Wc = T ? T->FindComponentByClass<UBRWoundComponent>() : nullptr;
			if (!Wc || Args.Num() < 2)
			{
				Say(Ar, TEXT("br.human.Blast <tntKg> <distM>: a real blast in front of the first human target"));
				return;
			}
			const float Kg = FCString::Atof(*Args[0]);
			const float M = FCString::Atof(*Args[1]);
			const FBRAnatomyModel& A = Wc->GetAnatomy();
			const int32* Tf = A.FirstPrim.Find(TEXT("thorax_fill"));
			if (!Tf)
			{
				return;
			}
			const int32 X = A.PrimXf[*Tf];
			const FVector C = A.PrimWorldCenter(*Tf);
			const FVector Front = A.XfWorld[X].TransformVector(A.XfRef[X].InverseTransformVector(FVector(0, 1, 0))).GetSafeNormal2D();
			const FVector Pos = FVector(C.X, C.Y, T->GetActorLocation().Z + 10.0) + Front * (M * 100.0);
			float Kpa = 0.f, Imp = 0.f;
			BRBlast::Peak(Kg, static_cast<float>(FVector::Dist(Pos, C) / 100.0), Kpa, Imp);
			Wc->HandleBlast(Pos, Kg, Kpa, Imp);
			Say(Ar, FString::Printf(TEXT("BRHUMAN blast %.2f kg at %.1f m: %.0f kPa %.0f Pa s -> %s"), Kg, M, Kpa, Imp, *Wc->LastSummary));
		}
		else if (Which == TEXT("bones"))
		{
			ABRHumanTarget* T = FirstHuman(W);
			USkeletalMeshComponent* B = T ? T->GetBody() : nullptr;
			if (!B)
			{
				Say(Ar, TEXT("BRWOUNDTEST bones: no human"));
				return;
			}
			const FReferenceSkeleton& RS = B->GetSkinnedAsset()->GetRefSkeleton();
			Say(Ar, FString::Printf(TEXT("BRWOUNDTEST bones %s comp %s anim mode %d playing %d simulating %d bodies %d cst %d"), *T->GetName(), *B->GetComponentLocation().ToString(),
			                        static_cast<int32>(B->GetAnimationMode()), B->IsPlaying() ? 1 : 0, B->IsSimulatingPhysics() ? 1 : 0, B->Bodies.Num(),
			                        B->GetComponentSpaceTransforms().Num()));
			for (const TCHAR* Bn : {TEXT("pelvis"), TEXT("spine_04"), TEXT("head"), TEXT("thigh_l"), TEXT("calf_l"), TEXT("hand_l")})
			{
				const int32 Bi = B->GetBoneIndex(Bn);
				if (Bi == INDEX_NONE)
				{
					continue;
				}
				const FTransform Bw = B->GetBoneTransform(Bi);
				const FBodyInstance* BI = B->GetBodyInstance(Bn);
				const FTransform Rf = FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Bi);
				Say(Ar, FString::Printf(TEXT("BRWOUNDTEST bones %-8s bone %s scale %s | body %s | ref %s"), Bn, *Bw.GetLocation().ToString(), *Bw.GetScale3D().ToString(),
				                        BI && BI->IsValidBodyInstance() ? *BI->GetUnrealWorldTransform().GetLocation().ToString() : TEXT("-"), *Rf.GetLocation().ToString()));
			}
			UBRWoundComponent* Wc = T->FindComponentByClass<UBRWoundComponent>();
			if (Wc)
			{
				const FBRAnatomyModel& A = Wc->GetAnatomy();
				const int32* Hp = A.FirstPrim.Find(TEXT("heart"));
				Say(Ar, FString::Printf(TEXT("BRWOUNDTEST bones anatomy pose: %d from bodies, %d from bones; heart world %s"), A.PoseFromBodies, A.PoseFromBones,
				                        Hp ? *A.PrimWorldCenter(*Hp).ToString() : TEXT("-")));
			}
		}
		else if (Which == TEXT("shoot"))
		{
			ABRHumanTarget* T = FirstHuman(W);
			UBRWoundComponent* Wc = T ? T->FindComponentByClass<UBRWoundComponent>() : nullptr;
			if (!Wc || Args.Num() < 1)
			{
				Say(Ar, TEXT("br.human.Shoot <structure> [gun] [front|back|left|right] [dist=m] (needs a human target)"));
				return;
			}
			const FString Gun = Args.Num() > 1 && !Args[1].Contains(TEXT("=")) ? Args[1] : TEXT("p17");
			const FString Side = Args.Num() > 2 && !Args[2].Contains(TEXT("=")) ? Args[2] : TEXT("front");
			// distance: dist=<m> or a bare 4th argument ("br.human.Shoot chest p17 front 8")
			const FString DistDef = Args.Num() > 3 && !Args[3].Contains(TEXT("=")) && Args[3].IsNumeric() ? Args[3] : TEXT("6");
			const float Dist = FCString::Atof(*Arg(Args, TEXT("dist"), DistDef));
			// region aliases (QA bench): chest / abdomen / head / femoral / limb
			static const TMap<FString, FString> Alias = {{TEXT("chest"), TEXT("thorax_fill")}, {TEXT("abdomen"), TEXT("abdomen_fill")}, {TEXT("head"), TEXT("brain")},
			                                             {TEXT("femoral"), TEXT("femoral_artery_l")}, {TEXT("limb"), TEXT("femur_l#3")}, {TEXT("neck"), TEXT("trachea")}};
			const FString* Al = Alias.Find(Args[0].ToLower());
			const FString Target = Al ? *Al : Args[0];
			const FVector RefDir = Side == TEXT("back") ? FVector(0, 1, 0) : (Side == TEXT("left") ? FVector(-1, 0, 0) : (Side == TEXT("right") ? FVector(1, 0, 0) : FVector(0, -1, 0)));
			const FBRAnatomyModel& A = Wc->GetAnatomy();
			const int32 Pi = FindPrim(A, Target);
			if (Pi == INDEX_NONE)
			{
				Say(Ar, TEXT("unknown structure ") + Target);
				return;
			}
			const FVector Aim = A.PrimWorldCenter(Pi);
			const FVector Dir = ShotDir(A, Pi, RefDir);
			const FVector From = Aim - Dir * (Dist * 100.0);
			const FString C = FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *Gun, From.X, From.Y, From.Z, Aim.X, Aim.Y, Aim.Z);
			Say(Ar, TEXT("BRHUMAN shoot: ") + C);
			if (GEngine)
			{
				GEngine->Exec(W, *C, Ar);
			}
		}
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GTest(TEXT("br.human.WoundTest"), TEXT("br.human.WoundTest [gel|phys|grid|mc|all] [n=2000]: WOUND acceptance tests"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("test")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GGel(TEXT("br.human.Gel"), TEXT("br.human.Gel <cartridge> [v] [cm]: gelatin profile"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("gelone")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GMc(TEXT("br.human.MonteCarlo"),
		TEXT("br.human.MonteCarlo <gun> [cart=id] [n=2000] [dist=7] [sigma=12] [v=] [window=30]: P(incap | torso hit) on the first human target"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("mc")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GVitals(TEXT("br.human.Vitals"), TEXT("br.human.Vitals [leaks]: vitals of every human target"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("vitals")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GGrid(TEXT("br.human.HitGrid"), TEXT("br.human.HitGrid: named dry-run shots through the first human target"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("grid")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GProbe(TEXT("br.human.Probe"), TEXT("br.human.Probe: physics hull vs anatomy"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("probe")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBlast(TEXT("br.human.Blast"), TEXT("br.human.Blast <tntKg> <distM>: primary blast + fragments on the first human target"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("blast")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBones(TEXT("br.human.Bones"), TEXT("br.human.Bones: bone / body / reference transforms of the first human (debug)"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("bones")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GShoot(TEXT("br.human.Shoot"), TEXT("br.human.Shoot <structure|id#n|chest|abdomen|head|neck|femoral|limb> [gun] [front|back|left|right] [dist=m | m]: real shot via br.Fire"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("shoot")); }));
}
