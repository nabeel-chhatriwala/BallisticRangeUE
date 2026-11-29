// BRModeHumans.cpp — W6 MODES: Ballistics Lab (one human target, forensic-style wound report) and Human Targets (lanes,
// hits / time to incapacitation per target). Read-only use of the human system (Human/BRHumanTarget.h delegates + Vitals).
// Wording is clinical (wound ballistics reporting: entry, path through structures, depth, exit, retained energy,
// haemorrhage and the ATLS haemorrhage classes of the physiology model). All figures are fictional generated adults.
#include "Game/Modes/BRModeRuntime.h"

#include "Engine/World.h"
#include "Game/BRModeSubsystem.h"
#include "Human/BRHumanTarget.h"
#include "InputCoreTypes.h"

using namespace BRModes;

namespace
{
const TCHAR* BleedKindName(EBRBleedKind K)
{
	switch (K)
	{
	case EBRBleedKind::Capillary: return TEXT("capillary");
	case EBRBleedKind::Venous: return TEXT("venous");
	case EBRBleedKind::Arterial: return TEXT("arterial");
	default: return TEXT("organ");
	}
}
const TCHAR* BleedTargetName(EBRBleedTarget T)
{
	switch (T)
	{
	case EBRBleedTarget::External: return TEXT("external");
	case EBRBleedTarget::Thorax: return TEXT("thoracic");
	case EBRBleedTarget::Abdomen: return TEXT("abdominal");
	case EBRBleedTarget::Pelvis: return TEXT("pelvic");
	case EBRBleedTarget::Cranial: return TEXT("cranial");
	case EBRBleedTarget::Pericardium: return TEXT("pericardial");
	default: return TEXT("soft tissue");
	}
}
const TCHAR* StateName(EBRConsciousness S)
{
	switch (S)
	{
	case EBRConsciousness::Alert: return TEXT("alert");
	case EBRConsciousness::Impaired: return TEXT("impaired");
	case EBRConsciousness::Unconscious: return TEXT("unconscious");
	default: return TEXT("dead");
	}
}
FString PathText(const FBRWoundEvent& W)
{
	FString S;
	const int32 N = W.Channel.Num();
	for (int32 I = 0; I < N && I < 9; ++I)
	{
		S += (I ? TEXT(" > ") : TEXT("")) + W.Channel[I].Structure.ToString() + (W.Channel[I].bDestroyed ? TEXT("*") : TEXT(""));
	}
	if (N > 9) { S += FString::Printf(TEXT(" > ... (+%d)"), N - 9); }
	return N ? S : TEXT("no structures recorded");
}
float DepthCm(const FBRWoundEvent& W) { return W.Channel.Num() ? W.Channel.Last().ExitCm : 0.0f; }
float ImpactJ(const FBRWoundEvent& W) { return 0.5f * W.BulletMassKg * W.ImpactSpeedMs * W.ImpactSpeedMs; }

// ───────────────────────────────────────────────── Ballistics Lab ────────────────────────────────────────────────────
class FLabMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	struct FSample { float T, Bv, Map, Hr, Ext; EBRConsciousness St; int32 Shock; };

	virtual void Begin() override
	{
		DistM = FCString::Atof(*O(TEXT("distance"), TEXT("7")));
		Window = FCString::Atof(*O(TEXT("window"), TEXT("60")));
		Variant = O(TEXT("variant"), TEXT("m01"));
		TArray<FOccluder> Occ;
		CollectOccluders(World, false, Occ);
		const FFormationItem It{DistM, 0.0f, 35.0f};
		float B = 0;
		FindFormation(St, {It}, Occ, 20.0f, B, 0.5f);
		const FVector2D P = FormationPoint(St, B, It);
		FHumanSpot Sp;
		Sp.Pos = P;
		Sp.DistM = DistM;
		Sp.YawDeg = 180.0f + FMath::RadiansToDegrees(FMath::Atan2(P.Y - St.Y, P.X - St.X));
		Sp.SpawnId = HumanSpawnId(Variant, 0);
		Human = SpawnHuman(World, Sp, Props);
		if (Human.IsValid())
		{
			WoundH = Human->OnWound.AddLambda([this](const FBRWoundEvent& W) { OnWound(W); });
		}
		MovePlayer(World, St, B, 0.0f);
		UE_LOG(LogTemp, Display, TEXT("MODE lab: %s at %.0f m (bearing %.1f), human %s"), *Sp.SpawnId.ToString(), DistM, B, Human.IsValid() ? TEXT("ok") : TEXT("FAILED"));
	}

	virtual void End() override
	{
		if (Human.IsValid()) { Human->OnWound.Remove(WoundH); }
		FBRModeRuntime::End();
	}

	virtual void OnShot(const FBRShotOutcome& O) override { ++Shots; }

	virtual bool TestPoint(int32 I, float U, float V, FVector& Out) const override
	{
		if (!Human.IsValid()) { return false; }
		const FVector D = (Human->GetActorLocation() - FVector(St.X, St.Y, Human->GetActorLocation().Z)).GetSafeNormal2D();
		Out = Human->GetActorLocation() + FVector(D.Y, -D.X, 0.0) * U + FVector::UpVector * (V + 120.0f);   // V = 0: chest height
		return true;
	}

	virtual void Tick(float Dt) override
	{
		if (!Human.IsValid() || Wounds.Num() == 0 || bFinished) { return; }
		const double Tn = Now() - TFirst;
		SampleT += Dt;
		if (SampleT >= 0.5f)
		{
			SampleT = 0.0f;
			const FBRVitals& V = Human->Vitals;
			Samples.Add({static_cast<float>(Tn), V.BloodVolumeMl, V.MAPmmHg, V.HeartRate, V.ExternalBleedMlMin, V.State, V.ShockClass});
		}
		if (Tn >= Window) { Finish(); }
	}

	virtual bool OnKey(const FKey& Key) override
	{
		if (Key == EKeys::Enter && !bFinished)
		{
			Finish();
			return true;
		}
		return false;
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		Out.Add(Line(TEXT("Subject"), FString::Printf(TEXT("%s  %s"), *Variant, *FmtM(DistM)), FLinearColor::White, true));
		Out.Add(Line(TEXT("Shots / hits"), FString::Printf(TEXT("%d / %d"), Shots, Wounds.Num())));
		if (Wounds.Num() == 0)
		{
			Out.Add(Line(TEXT("Status"), TEXT("awaiting first hit"), FLinearColor(0.6f, 0.6f, 0.6f)));
			return;
		}
		const FBRWoundEvent& W = Wounds.Last();
		Out.Add(Line(TEXT("Wound"), FString::Printf(TEXT("#%d  %s  %s"), W.Id, *W.Cartridge.ToString(), *W.EntryBone.ToString())));
		Out.Add(Line(TEXT("Impact"), FString::Printf(TEXT("%.0f m/s, %.0f J; deposited %.0f J"), W.ImpactSpeedMs, ImpactJ(W), W.DepositedJ)));
		Out.Add(Line(TEXT("Path"), PathText(W)));
		Out.Add(Line(TEXT("Depth"), FString::Printf(TEXT("%.1f cm, %s%s"), DepthCm(W), W.bExit ? *FString::Printf(TEXT("exit at %.0f m/s"), W.ExitSpeedMs) : TEXT("no exit (retained)"), W.bFragmented ? TEXT(", fragmented") : TEXT(""))));
		FString Bl;
		for (int32 I = 0; I < W.Bleeds.Num() && I < 3; ++I)
		{
			Bl += FString::Printf(TEXT("%s%s (%s, %s)"), I ? TEXT("; ") : TEXT(""), *W.Bleeds[I].Vessel.ToString(), BleedKindName(W.Bleeds[I].Kind), BleedTargetName(W.Bleeds[I].Target));
		}
		Out.Add(Line(TEXT("Bleeding"), W.Bleeds.Num() ? Bl : TEXT("none recorded")));
		if (Human.IsValid())
		{
			const FBRVitals& V = Human->Vitals;
			const double Inc = V.TIncap >= 0 ? V.TIncap - TFirst : -1.0;
			Out.Add(Line(TEXT("Incapacitation"), Inc >= 0 ? FString::Printf(TEXT("%.1f s after the first hit (%s)"), Inc, *V.IncapCause.ToString()) : TEXT("not incapacitated"),
			             Inc >= 0 ? FLinearColor(1.0f, 0.6f, 0.4f) : FLinearColor::White));
			Out.Add(Line(TEXT("Blood volume"), FString::Printf(TEXT("%.2f L (%.0f%%)  flow ext %.0f / int %.0f mL/min"), V.BloodVolumeMl / 1000.0f, 100.0f * V.BloodVolumeMl / FMath::Max(1.0f, V.BloodVolume0Ml), V.ExternalBleedMlMin, V.InternalBleedMlMin)));
			Out.Add(Line(TEXT("MAP / HR"), FString::Printf(TEXT("%.0f mmHg / %.0f bpm, class %d"), V.MAPmmHg, V.HeartRate, V.ShockClass)));
			Out.Add(Line(TEXT("Consciousness"), StateName(V.State)));
		}
		if (bFinished) { Out.Add(Line(TEXT("Report"), TEXT("closed (H resets)"), FLinearColor(0.5f, 1.0f, 0.5f), true)); }
		else { Out.Add(Line(TEXT("Enter"), TEXT("close and show the report"), FLinearColor(0.6f, 0.6f, 0.6f))); }
	}

	virtual bool BuildResult(FBRModeResult& R) override
	{
		R.Title = T(FString::Printf(TEXT("Wound report - %s at %s"), *Variant, *FmtM(DistM)));
		R.bPassed = true;
		R.bNewBest = false;
		R.Score = static_cast<float>(Wounds.Num());
		const FBRVitals* V = Human.IsValid() ? &Human->Vitals : nullptr;
		const double Inc = V && V->TIncap >= 0 ? V->TIncap - TFirst : -1.0;
		R.ScoreText = T(FString::Printf(TEXT("%d wound(s); %s"), Wounds.Num(), Inc >= 0 ? *FString::Printf(TEXT("incapacitation %.1f s after the first hit (%s)"), Inc, *V->IncapCause.ToString()) : TEXT("not incapacitated in the window")));
		R.BestText = FText::GetEmpty();
		for (const FBRWoundEvent& W : Wounds)
		{
			const FString P = FString::Printf(TEXT("W%d "), W.Id);
			R.Lines.Add(Line(P + TEXT("Projectile"), FString::Printf(TEXT("%s (%s), %.1f g, %.1f mm; %.0f m/s, %.0f J at impact"), *W.Cartridge.ToString(), *W.Weapon.ToString(), W.BulletMassKg * 1000.0f, W.BulletDiameterM * 1000.0f, W.ImpactSpeedMs, ImpactJ(W)), FLinearColor::White, true));
			R.Lines.Add(Line(P + TEXT("Entry"), FString::Printf(TEXT("%s, skin wound %.1f mm%s"), *W.EntryBone.ToString(), W.EntryWoundMm, W.bYawed ? TEXT(", projectile yawed") : TEXT(""))));
			R.Lines.Add(Line(P + TEXT("Path"), PathText(W)));
			for (const FBRWoundSegment& S : W.Channel)
			{
				R.Lines.Add(Line(FString::Printf(TEXT("   %s"), *S.Structure.ToString()),
				                 FString::Printf(TEXT("%.1f-%.1f cm  permanent cavity r %.1f cm, temporary r %.1f cm, %.0f J%s"), S.EntryCm, S.ExitCm, S.PermRadiusCm, S.TempRadiusCm, S.DepositedJ, S.bDestroyed ? TEXT(", destroyed") : TEXT(""))));
			}
			R.Lines.Add(Line(P + TEXT("Penetration"), FString::Printf(TEXT("%.1f cm, %s; deposited %.0f J of %.0f J%s%s"), DepthCm(W), W.bExit ? *FString::Printf(TEXT("exited at %.0f m/s (exit wound %.1f mm)"), W.ExitSpeedMs, W.ExitWoundMm) : TEXT("did not exit"),
			                                                 W.DepositedJ, ImpactJ(W), W.bFragmented ? TEXT("; fragmented") : TEXT(""), W.bBoneStrike ? TEXT("; bone contact") : TEXT(""))));
			for (const FBRBleed& B : W.Bleeds)
			{
				R.Lines.Add(Line(P + TEXT("Bleed"), FString::Printf(TEXT("%s - %s, %s, orifice %.1f mm2%s, baseline %.0f mL/min"), *B.Vessel.ToString(), BleedKindName(B.Kind), BleedTargetName(B.Target), B.HoleAreaMm2, B.bTransected ? TEXT(", transected") : TEXT(""), B.BaselineFlowMlMin)));
			}
			if (W.bCNS) R.Lines.Add(Line(P + TEXT("CNS"), TEXT("central nervous system involvement"), FLinearColor(1.0f, 0.6f, 0.4f)));
			if (W.bStructural) R.Lines.Add(Line(P + TEXT("Structural"), FString::Printf(TEXT("load-bearing bone lost (%s)"), *W.StructuralBone.ToString())));
		}
		if (V)
		{
			R.Lines.Add(Line(TEXT("Incapacitation clock"), Inc >= 0 ? FString::Printf(TEXT("%.1f s after the first hit; cause: %s"), Inc, *V->IncapCause.ToString()) : TEXT("none within the recording window"), FLinearColor::White, true));
			if (V->TDeath >= 0) { R.Lines.Add(Line(TEXT("Death"), FString::Printf(TEXT("%.1f s after the first hit"), V->TDeath - TFirst))); }
		}
		static const float Marks[] = {0.5f, 2.0f, 5.0f, 10.0f, 20.0f, 30.0f, 45.0f, 60.0f, 90.0f, 120.0f};
		for (float M : Marks)
		{
			const FSample* Best = nullptr;
			for (const FSample& S : Samples) { if (S.T <= M + 0.26f && (!Best || S.T > Best->T)) Best = &S; }
			if (Best && M <= Window + 0.3f)
			{
				R.Lines.Add(Line(FString::Printf(TEXT("Vitals t=%.0f s"), M), FString::Printf(TEXT("blood volume %.2f L (%.0f%%), MAP %.0f mmHg, HR %.0f, class %d, %s"), Best->Bv / 1000.0f,
				                 V ? 100.0f * Best->Bv / FMath::Max(1.0f, V->BloodVolume0Ml) : 0.0f, Best->Map, Best->Hr, Best->Shock, StateName(Best->St))));
			}
		}
		UE_LOG(LogTemp, Display, TEXT("MODE lab RESULT wounds=%d incap=%.2f samples=%d"), Wounds.Num(), Inc, Samples.Num());
		return true;
	}

private:
	void OnWound(const FBRWoundEvent& W)
	{
		if (Wounds.Num() == 0) { TFirst = Now(); }
		Wounds.Add(W);
		UE_LOG(LogTemp, Display, TEXT("MODE lab wound #%d %s %.0f m/s depth %.1f cm exit=%d bleeds=%d path: %s"), W.Id, *W.Cartridge.ToString(), W.ImpactSpeedMs, DepthCm(W), W.bExit ? 1 : 0, W.Bleeds.Num(), *PathText(W));
	}

	TWeakObjectPtr<ABRHumanTarget> Human;
	FDelegateHandle WoundH;
	TArray<FBRWoundEvent> Wounds;
	TArray<FSample> Samples;
	float DistM = 7, Window = 60, SampleT = 0;
	double TFirst = 0;
	int32 Shots = 0;
	FString Variant;
};

// ───────────────────────────────────────────────── Human Targets ─────────────────────────────────────────────────────
class FHumansMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	struct FSlot
	{
		TWeakObjectPtr<ABRHumanTarget> H;
		FString Name;
		float DistM = 0;
		int32 Hits = 0;
		double TFirst = -1, TIncap = -1;
		FString Cause;
		bool bDown = false;
		FDelegateHandle HW, HI, HD;
	};

	virtual void Begin() override { Build(Opts); }

	virtual bool ApplyHumans(const TMap<FName, FString>& Options) override
	{
		for (const TPair<FName, FString>& KV : Options) { Opts.Add(KV.Key, KV.Value); }
		Unbind();
		Despawn(World, Props);
		Slots.Reset();
		Shots = ShotHits = 0;
		T0 = -1;
		Build(Opts);
		return true;
	}

	virtual void End() override
	{
		Unbind();
		FBRModeRuntime::End();
	}

	virtual void OnShot(const FBRShotOutcome& O) override
	{
		if (bFinished) { return; }
		if (T0 < 0) { T0 = O.FireWorldTimeS; }
		++Shots;
		auto IsHuman = [this](AActor* A) { for (const FSlot& S : Slots) if (S.H.Get() == A) return true; return false; };
		bool bHit = O.HitActor.IsValid() && IsHuman(O.HitActor.Get());
		for (const TWeakObjectPtr<AActor>& A : O.Through) { bHit |= A.IsValid() && IsHuman(A.Get()); }
		ShotHits += bHit ? 1 : 0;
	}

	virtual bool TestPoint(int32 I, float U, float V, FVector& Out) const override
	{
		if (!Slots.IsValidIndex(I) || !Slots[I].H.IsValid()) { return false; }
		const FVector L = Slots[I].H->GetActorLocation();
		const FVector D = (L - FVector(St.X, St.Y, L.Z)).GetSafeNormal2D();
		Out = L + FVector(D.Y, -D.X, 0.0) * U + FVector::UpVector * (V + 120.0f);
		return true;
	}

	virtual void Tick(float Dt) override
	{
		if (bFinished || Slots.Num() == 0) { return; }
		int32 Down = 0;
		for (const FSlot& S : Slots) Down += S.bDown ? 1 : 0;
		if (Down == Slots.Num())
		{
			AllDownT += Dt;
			if (AllDownT > 3.0f) { Finish(); }
		}
	}

	virtual bool OnKey(const FKey& Key) override
	{
		if (Key == EKeys::Enter && !bFinished) { Finish(); return true; }
		return false;
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		int32 Down = 0, Hits = 0;
		for (const FSlot& S : Slots) { Down += S.bDown ? 1 : 0; Hits += S.Hits; }
		Out.Add(Line(TEXT("Incapacitated"), FString::Printf(TEXT("%d / %d"), Down, Slots.Num()), FLinearColor::White, true));
		Out.Add(Line(TEXT("Shots"), FString::Printf(TEXT("%d  (on target %d, %.0f%%)"), Shots, ShotHits, Shots ? 100.0f * ShotHits / Shots : 0.0f)));
		Out.Add(Line(TEXT("Wounds"), FString::FromInt(Hits)));
		for (int32 I = 0; I < Slots.Num() && I < 10; ++I)
		{
			const FSlot& S = Slots[I];
			Out.Add(Line(FString::Printf(TEXT("%d  %s  %s"), I + 1, *S.Name, *FmtM(S.DistM)),
			             S.bDown ? FString::Printf(TEXT("%d hits, down in %.1f s (%s)"), S.Hits, S.TIncap - S.TFirst, *S.Cause) : FString::Printf(TEXT("%d hits"), S.Hits),
			             S.bDown ? FLinearColor(1.0f, 0.6f, 0.4f) : FLinearColor::White));
		}
		if (bFinished) { Out.Add(Line(TEXT("Result"), Final.ScoreText.ToString(), FLinearColor(0.5f, 1.0f, 0.5f), true)); }
		else { Out.Add(Line(TEXT("Enter"), TEXT("finish and show results"), FLinearColor(0.6f, 0.6f, 0.6f))); }
	}

	virtual bool BuildResult(FBRModeResult& R) override
	{
		int32 Down = 0, Hits = 0;
		double Last = T0;
		for (const FSlot& S : Slots) { Down += S.bDown ? 1 : 0; Hits += S.Hits; if (S.bDown) Last = FMath::Max(Last, S.TIncap); }
		const double Tm = (T0 >= 0 && Down) ? Last - T0 : 0.0;
		const float Acc = Shots ? 100.0f * ShotHits / Shots : 0.0f;
		R.Title = T(FString::Printf(TEXT("Human targets - %d, %s, %s"), Slots.Num(), *O(TEXT("band"), TEXT("mixed")), *O(TEXT("arrangement"), TEXT("staggered"))));
		R.Score = Acc;
		R.ScoreText = T(FString::Printf(TEXT("%d / %d incapacitated, accuracy %.0f%%, %s"), Down, Slots.Num(), Acc, *FmtS(Tm)));
		const FString Key = FString::Printf(TEXT("humans/%d/%s/%s"), Slots.Num(), *O(TEXT("band"), TEXT("mixed")), *O(TEXT("arrangement"), TEXT("staggered")));
		double Prev;
		bool bHad;
		const bool bAll = Slots.Num() > 0 && Down == Slots.Num();
		R.bNewBest = bAll && RecordScore(Key, Tm, false, Prev, bHad);
		double Best;
		R.BestText = T(GetBest(Key, Best) ? FString::Printf(TEXT("Best clear time %.2f s%s"), Best, R.bNewBest ? TEXT(" (new)") : TEXT("")) : TEXT("No clear time yet"));
		R.bPassed = bAll;
		R.Lines.Add(Line(TEXT("Shots"), FString::Printf(TEXT("%d fired, %d on target (%.0f%%)"), Shots, ShotHits, Acc), FLinearColor::White, true));
		R.Lines.Add(Line(TEXT("Wound events"), FString::FromInt(Hits)));
		for (int32 I = 0; I < Slots.Num(); ++I)
		{
			const FSlot& S = Slots[I];
			R.Lines.Add(Line(FString::Printf(TEXT("Target %d  %s  %s"), I + 1, *S.Name, *FmtM(S.DistM)),
			                 S.bDown ? FString::Printf(TEXT("%d hits; incapacitated %.1f s after the first hit (%s)"), S.Hits, S.TIncap - S.TFirst, *S.Cause) : FString::Printf(TEXT("%d hits; not incapacitated"), S.Hits),
			                 S.bDown ? FLinearColor::White : FLinearColor(1.0f, 0.5f, 0.5f)));
		}
		Final = R;
		UE_LOG(LogTemp, Display, TEXT("MODE humans RESULT down=%d/%d shots=%d onTarget=%d time=%.2f"), Down, Slots.Num(), Shots, ShotHits, Tm);
		return true;
	}

private:
	void Build(const TMap<FName, FString>& Options)
	{
		TArray<FHumanSpot> Spots;
		PlanHumans(World, Options, false, Spots);
		for (const FHumanSpot& Sp : Spots)
		{
			ABRHumanTarget* H = SpawnHuman(World, Sp, Props);
			if (!H) { continue; }
			FSlot S;
			S.H = H;
			S.Name = Sp.SpawnId.ToString().Replace(TEXT("human_"), TEXT(""));
			S.DistM = Sp.DistM;
			Slots.Add(S);
		}
		for (int32 I = 0; I < Slots.Num(); ++I)
		{
			ABRHumanTarget* H = Slots[I].H.Get();
			Slots[I].HW = H->OnWound.AddLambda([this, I](const FBRWoundEvent&)
			{
				FSlot& S = Slots[I];
				if (S.TFirst < 0) { S.TFirst = Now(); }
				++S.Hits;
			});
			Slots[I].HI = H->OnIncap.AddLambda([this, I](FName Cause, bool) { Down(I, Cause.ToString()); });
			Slots[I].HD = H->OnDeath.AddLambda([this, I]() { Down(I, TEXT("death")); });
		}
		if (Slots.Num()) { MovePlayer(World, St, 0.0f, 0.0f); }
		UE_LOG(LogTemp, Display, TEXT("MODE humans: %d targets planned %d"), Slots.Num(), Spots.Num());
	}
	void Down(int32 I, const FString& Cause)
	{
		FSlot& S = Slots[I];
		if (S.bDown) { return; }
		S.bDown = true;
		S.TIncap = Now();
		if (S.TFirst < 0) { S.TFirst = S.TIncap; }
		S.Cause = Cause;
	}
	void Unbind()
	{
		for (FSlot& S : Slots)
		{
			if (ABRHumanTarget* H = S.H.Get())
			{
				H->OnWound.Remove(S.HW);
				H->OnIncap.Remove(S.HI);
				H->OnDeath.Remove(S.HD);
			}
		}
	}

	TArray<FSlot> Slots;
	int32 Shots = 0, ShotHits = 0;
	double T0 = -1;
	float AllDownT = 0;
	FBRModeResult Final;
};
}

TSharedPtr<FBRModeRuntime> BRMakeLabMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O) { return MakeShared<FLabMode>(S, W, FName("lab"), O); }
TSharedPtr<FBRModeRuntime> BRMakeHumansMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O) { return MakeShared<FHumansMode>(S, W, FName("humans"), O); }
