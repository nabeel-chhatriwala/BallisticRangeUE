// BRModeLongRange.cpp — W6 MODES: Long Range Precision (Challenge) and Zeroing (Training).
// Spotter feedback follows long-range practice: impacts are called relative to the point of aim in mils (milliradians; 1 mil =
// 3.438 MOA = 10 cm at 100 m) as "low / high, left / right", and the correction is the opposite hold or dial (US Army FM 3-22.10
// "Sniper Training": spotter observation and corrections; NRA / Applied Ballistics practice). Scoring is data (longrange.json).
#include "Game/Modes/BRModeRuntime.h"

#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "Game/BRModeSubsystem.h"
#include "Weapon/BRRangeTargets.h"
#include "Weapon/BRShotSubsystem.h"

using namespace BRModes;

namespace
{
FString MilText(float Mil, const TCHAR* Neg, const TCHAR* Pos)
{
	return FString::Printf(TEXT("%.1f mil %s"), FMath::Abs(Mil), Mil < 0 ? Neg : Pos);
}

// ───────────────────────────────────────────────── Long Range ────────────────────────────────────────────────────────
class FLongRangeMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	struct FRow
	{
		FString Id;
		float DistM = 0;
		bool bHit = false;
		int32 Shots = 0;
		int32 HitRound = 0;
		float Pts = 0;
		bool bDone = false;
	};

	virtual void Begin() override
	{
		TSharedPtr<FJsonObject> J = LoadModeJson(TEXT("longrange.json"));
		if (!J.IsValid()) { return; }
		const FString SetName = O(TEXT("set"), TEXT("near")), WindName = O(TEXT("wind"), TEXT("on"));
		ShotsPer = FMath::Clamp(FCString::Atoi(*O(TEXT("shots"), TEXT("3"))), 1, 5);
		const TSharedPtr<FJsonObject> Sets = J->GetObjectField(TEXT("sets"));
		const TArray<TSharedPtr<FJsonValue>>* Ids = nullptr;
		if (Sets->TryGetArrayField(SetName, Ids))
		{
			UBRTargetSubsystem* Ts = World->GetSubsystem<UBRTargetSubsystem>();
			if (Ts) { Ts->BindTargets(); }
			for (const TSharedPtr<FJsonValue>& V : *Ids)
			{
				FRow R;
				R.Id = V->AsString();
				if (Ts)
				{
					for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
					{
						if (T.Id == R.Id) { R.DistM = T.DistanceM(); TgtPos.Add(T.CenterCm); }
					}
				}
				Rows.Add(R);
			}
		}
		Rows.Sort([](const FRow& A, const FRow& B) { return A.DistM < B.DistM; });
		const TSharedPtr<FJsonObject> Sc = J->GetObjectField(TEXT("scoring"));
		Base = static_cast<float>(Sc->GetNumberField(TEXT("basePoints")));
		Exp = static_cast<float>(Sc->GetNumberField(TEXT("distanceExponent")));
		for (const TSharedPtr<FJsonValue>& V : Sc->GetArrayField(TEXT("roundMultipliers"))) { Mult.Add(static_cast<float>(V->AsNumber())); }
		WindBonus = Sc->GetObjectField(TEXT("windBonus"))->HasField(WindName) ? static_cast<float>(Sc->GetObjectField(TEXT("windBonus"))->GetNumberField(WindName)) : 1.0f;
		// wind (restored in End)
		if (UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>())
		{
			Saved = MakeTuple(Sh->Env.bWind, Sh->WindSpeedMs, Sh->WindFromDeg);
			bSaved = true;
			const TSharedPtr<FJsonObject>* W = nullptr;
			if (J->GetObjectField(TEXT("wind"))->TryGetObjectField(WindName, W))
			{
				Sh->Env.bWind = (*W)->GetBoolField(TEXT("enabled"));
				Sh->WindSpeedMs = static_cast<float>((*W)->GetNumberField(TEXT("speedMs")));
				Sh->WindFromDeg = static_cast<float>((*W)->GetNumberField(TEXT("fromDeg")));
			}
			WindMs = Sh->Env.bWind ? Sh->WindSpeedMs : 0.0f;
			WindFrom = Sh->WindFromDeg;
		}
		WindKey = WindName;
		float Yaw = 0.0f;
		if (TgtPos.Num()) { Yaw = FMath::RadiansToDegrees(FMath::Atan2(TgtPos[0].Y - St.Y, TgtPos[0].X - St.X)); }
		MovePlayer(World, St, Yaw, 0.0f);
		UE_LOG(LogTemp, Display, TEXT("MODE longrange: %d targets (%s), %d shots each, wind %s %.1f m/s from %.0f deg"), Rows.Num(), *SetName, ShotsPer, *WindName, WindMs, WindFrom);
	}

	virtual void End() override
	{
		if (bSaved)
		{
			if (UBRShotSubsystem* Sh = World->GetSubsystem<UBRShotSubsystem>())
			{
				Sh->Env.bWind = Saved.Get<0>();
				Sh->WindSpeedMs = Saved.Get<1>();
				Sh->WindFromDeg = Saved.Get<2>();
			}
		}
		FBRModeRuntime::End();
	}

	virtual void OnShot(const FBRShotOutcome& Out) override
	{
		if (bFinished || Cur >= Rows.Num()) { return; }
		if (T0 < 0) { T0 = Out.FireWorldTimeS; }
		FRow& R = Rows[Cur];
		++R.Shots;
		++TotalShots;
		const FBRShotCard& C = Out.Card;
		const bool bHit = Out.RangeTargetId == R.Id;
		if (bHit)
		{
			R.bHit = true;
			R.HitRound = R.Shots;
			const float M = Mult.IsValidIndex(R.Shots - 1) ? Mult[R.Shots - 1] : Mult.Num() ? Mult.Last() : 1.0f;
			R.Pts = Base * FMath::Pow(R.DistM / 100.0f, Exp) * M * WindBonus;
			Points += R.Pts;
			++Hits;
			if (R.Shots == 1) { ++FirstRound; }
			Spot = FString::Printf(TEXT("Hit, %.0f cm %s, %.0f cm %s of centre. +%.1f"), FMath::Abs(C.HitUCm), C.HitUCm < 0 ? TEXT("left") : TEXT("right"),
			                       FMath::Abs(C.HitVCm), C.HitVCm < 0 ? TEXT("low") : TEXT("high"), R.Pts);
			Corr = TEXT("On target: no correction.");
		}
		else
		{
			const FString Other = Out.RangeTargetId.IsEmpty() ? FString() : FString::Printf(TEXT(" (hit %s, not the called target)"), *Out.RangeTargetId);
			Spot = FString::Printf(TEXT("Impact %s, %s%s"), *MilText(C.VertMrad, TEXT("low"), TEXT("high")), *MilText(C.HorizMrad, TEXT("left"), TEXT("right")), *Other);
			Corr = FString::Printf(TEXT("Correction: %s, %s  (%.1f / %.1f MOA)"), *MilText(-C.VertMrad, TEXT("down"), TEXT("up")), *MilText(-C.HorizMrad, TEXT("left"), TEXT("right")),
			                       FMath::Abs(C.VertMrad) * 3.438f, FMath::Abs(C.HorizMrad) * 3.438f);
		}
		UE_LOG(LogTemp, Display, TEXT("MODE longrange shot %d on %s (%.0f m): %s | %s | card range %.0f m impact V %.2f H %.2f"), R.Shots, *R.Id, R.DistM, *Spot, *Corr, C.RangeM, C.VertMrad, C.HorizMrad);
		if (R.bHit || R.Shots >= ShotsPer)
		{
			R.bDone = true;
			++Cur;
			if (Cur >= Rows.Num()) { TEnd = Out.ImpactWorldTimeS; Finish(); }
		}
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		Out.Add(Line(TEXT("Points"), FString::Printf(TEXT("%.1f"), Points), FLinearColor::White, true));
		if (Cur < Rows.Num())
		{
			const FRow& R = Rows[Cur];
			Out.Add(Line(TEXT("Target"), FString::Printf(TEXT("%s  %s"), *R.Id, *FmtM(R.DistM))));
			Out.Add(Line(TEXT("Round"), FString::Printf(TEXT("%d / %d"), R.Shots + 1, ShotsPer)));
		}
		Out.Add(Line(TEXT("Hits"), FString::Printf(TEXT("%d / %d  (1st round %d)"), Hits, Rows.Num(), FirstRound)));
		Out.Add(Line(TEXT("Wind"), WindMs > 0.01f ? FString::Printf(TEXT("%.1f m/s from %d o'clock"), WindMs, (FMath::RoundToInt(WindFrom / 30.0f) % 12) == 0 ? 12 : FMath::RoundToInt(WindFrom / 30.0f) % 12) : TEXT("calm")));
		if (!Spot.IsEmpty())
		{
			Out.Add(Line(TEXT("Spotter"), Spot, Spot.StartsWith(TEXT("Hit")) ? FLinearColor(0.5f, 1.0f, 0.5f) : FLinearColor(1.0f, 0.85f, 0.4f)));
			Out.Add(Line(TEXT(""), Corr));
		}
		if (bFinished) { Out.Add(Line(TEXT("Result"), Final.ScoreText.ToString(), FLinearColor(0.5f, 1.0f, 0.5f), true)); Out.Add(Line(TEXT("Best"), Final.BestText.ToString())); }
	}

	virtual bool TestPoint(int32 I, float U, float V, FVector& Out) const override
	{
		// index 0 = the current target; a plate's centre is the centre of its face (U right of the shooter's line, V up)
		const int32 K = I <= 0 ? Cur : I - 1;
		if (!TgtPos.IsValidIndex(K)) { return false; }
		const FVector D = (TgtPos[K] - FVector(St.X, St.Y, TgtPos[K].Z)).GetSafeNormal2D();
		Out = TgtPos[K] + FVector(D.Y, -D.X, 0.0) * U + FVector::UpVector * V;
		return true;
	}

	virtual bool BuildResult(FBRModeResult& R) override
	{
		const FString Key = FString::Printf(TEXT("longrange/%s/%s/%d"), *O(TEXT("set"), TEXT("near")), *WindKey, ShotsPer);
		R.Title = T(FString::Printf(TEXT("Long Range - %s, wind %s"), *O(TEXT("set"), TEXT("near")), *WindKey));
		R.Score = Points;
		R.ScoreText = T(FString::Printf(TEXT("%.1f points - %d / %d hit, %d on the first round"), Points, Hits, Rows.Num(), FirstRound));
		double Prev;
		bool bHad;
		R.bNewBest = TotalShots > 0 && RecordScore(Key, Points, true, Prev, bHad);
		double Best;
		R.BestText = T(GetBest(Key, Best) ? FString::Printf(TEXT("Personal best %.1f%s"), Best, R.bNewBest ? TEXT(" (new)") : TEXT("")) : TEXT("No personal best yet"));
		R.bPassed = Hits * 2 >= Rows.Num();
		for (const FRow& Rw : Rows)
		{
			R.Lines.Add(Line(FString::Printf(TEXT("%s (%s)"), *Rw.Id, *FmtM(Rw.DistM)),
			                 Rw.bHit ? FString::Printf(TEXT("hit on round %d, +%.1f"), Rw.HitRound, Rw.Pts) : (Rw.Shots ? FString::Printf(TEXT("miss x%d"), Rw.Shots) : TEXT("not engaged")),
			                 Rw.bHit ? FLinearColor::White : FLinearColor(1.0f, 0.5f, 0.5f)));
		}
		R.Lines.Add(Line(TEXT("Shots fired"), FString::FromInt(TotalShots)));
		if (T0 >= 0 && TEnd > T0) { R.Lines.Add(Line(TEXT("Time"), FmtS(TEnd - T0))); }
		Final = R;
		UE_LOG(LogTemp, Display, TEXT("MODE longrange RESULT points=%.1f hits=%d/%d first=%d key=%s"), Points, Hits, Rows.Num(), FirstRound, *Key);
		return true;
	}

private:
	TArray<FRow> Rows;
	TArray<FVector> TgtPos;
	TArray<float> Mult;
	int32 Cur = 0, ShotsPer = 3, TotalShots = 0, Hits = 0, FirstRound = 0;
	float Base = 10, Exp = 0.5f, WindBonus = 1, Points = 0, WindMs = 0, WindFrom = 90;
	double T0 = -1, TEnd = -1;
	FString Spot, Corr, WindKey;
	bool bSaved = false;
	TTuple<bool, float, float> Saved;
	FBRModeResult Final;
};

// ───────────────────────────────────────────────── Zeroing ───────────────────────────────────────────────────────────
class FZeroingMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	virtual void Begin() override
	{
		DistM = FCString::Atof(*O(TEXT("distance"), TEXT("100")));
		GroupN = FMath::Clamp(FCString::Atoi(*O(TEXT("group"), TEXT("3"))), 2, 10);
		PaperId = FString::Printf(TEXT("paper-%d"), FMath::RoundToInt(DistM));
		if (UBRTargetSubsystem* Ts = World->GetSubsystem<UBRTargetSubsystem>())
		{
			Ts->BindTargets();
			for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
			{
				if (T.Id == PaperId) { Centre = T.CenterCm; bFound = true; }
			}
		}
		float Yaw = bFound ? FMath::RadiansToDegrees(FMath::Atan2(Centre.Y - St.Y, Centre.X - St.X)) : 0.0f;
		MovePlayer(World, St, Yaw, 0.0f);
		UE_LOG(LogTemp, Display, TEXT("MODE zeroing: %s at %.0f m, groups of %d"), *PaperId, DistM, GroupN);
	}

	virtual void OnShot(const FBRShotOutcome& Out) override
	{
		if (bFinished) { return; }
		GunId = Out.GunId;
		++Fired;
		if (Out.RangeTargetId == PaperId)
		{
			Pts.Add(FVector2D(Out.Card.HitUCm, Out.Card.HitVCm));
			Info = FString::Printf(TEXT("Shot %d: %.1f cm %s, %.1f cm %s"), Fired, FMath::Abs(Out.Card.HitUCm), Out.Card.HitUCm < 0 ? TEXT("left") : TEXT("right"),
			                       FMath::Abs(Out.Card.HitVCm), Out.Card.HitVCm < 0 ? TEXT("low") : TEXT("high"));
		}
		else
		{
			++Off;
			Info = FString::Printf(TEXT("Shot %d: off the paper (%s, %s)"), Fired, *MilText(Out.Card.VertMrad, TEXT("low"), TEXT("high")), *MilText(Out.Card.HorizMrad, TEXT("left"), TEXT("right")));
		}
		UE_LOG(LogTemp, Display, TEXT("MODE zeroing %s"), *Info);
		if (Fired >= GroupN) { Finish(); }
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		Out.Add(Line(TEXT("Target"), FString::Printf(TEXT("%s  %.0f m"), *PaperId, DistM), FLinearColor::White, true));
		Out.Add(Line(TEXT("Group"), FString::Printf(TEXT("%d / %d shots"), Fired, GroupN)));
		if (!Info.IsEmpty()) { Out.Add(Line(TEXT("Last"), Info)); }
		if (bFinished)
		{
			for (const FBRHudLine& L : Final.Lines) { Out.Add(L); }
		}
		else
		{
			Out.Add(Line(TEXT("Aim"), TEXT("at the centre of the paper"), FLinearColor(0.6f, 0.6f, 0.6f)));
		}
	}

	virtual bool TestPoint(int32 I, float U, float V, FVector& Out) const override
	{
		const FVector D = (Centre - FVector(St.X, St.Y, Centre.Z)).GetSafeNormal2D();
		Out = Centre + FVector(D.Y, -D.X, 0.0) * U + FVector::UpVector * V;
		return bFound;
	}

	virtual bool BuildResult(FBRModeResult& R) override
	{
		R.Title = T(FString::Printf(TEXT("Zeroing - %.0f m, %d-shot group"), DistM, GroupN));
		const float CmPerMil = DistM * 0.1f;   // 1 mil = 10 cm at 100 m
		if (Pts.Num() == 0)
		{
			R.ScoreText = T(TEXT("No hits on the paper"));
			R.bPassed = false;
			Final = R;
			return true;
		}
		FVector2D C(0, 0);
		for (const FVector2D& P : Pts) C += P;
		C /= Pts.Num();
		float Es = 0, Mr = 0;
		for (const FVector2D& P : Pts)
		{
			Mr += FVector2D::Distance(P, C);
			for (const FVector2D& Q : Pts) Es = FMath::Max(Es, static_cast<float>(FVector2D::Distance(P, Q)));
		}
		Mr /= Pts.Num();
		const float EsMil = Es / CmPerMil, EsMoa = EsMil * 3.438f;
		R.Score = EsMoa;
		R.ScoreText = T(FString::Printf(TEXT("Group %.1f cm = %.2f mil = %.2f MOA"), Es, EsMil, EsMoa));
		const FString Key = FString::Printf(TEXT("zeroing/%.0f/%s/%d"), DistM, *GunId.ToString(), GroupN);
		double Prev;
		bool bHad;
		R.bNewBest = RecordScore(Key, EsMoa, false, Prev, bHad);
		double Best;
		R.BestText = T(GetBest(Key, Best) ? FString::Printf(TEXT("Best group %.2f MOA%s"), Best, R.bNewBest ? TEXT(" (new)") : TEXT("")) : TEXT(""));
		R.bPassed = EsMoa <= 2.0f;
		const float Um = C.X / CmPerMil, Vm = C.Y / CmPerMil;
		R.Lines.Add(Line(TEXT("Shots on paper"), FString::Printf(TEXT("%d of %d"), Pts.Num(), Fired)));
		R.Lines.Add(Line(TEXT("Extreme spread"), FString::Printf(TEXT("%.1f cm  %.2f mil  %.2f MOA"), Es, EsMil, EsMoa), FLinearColor::White, true));
		R.Lines.Add(Line(TEXT("Mean radius"), FString::Printf(TEXT("%.1f cm  %.2f MOA"), Mr, Mr / CmPerMil * 3.438f)));
		R.Lines.Add(Line(TEXT("Group centre"), FString::Printf(TEXT("%.1f cm %s, %.1f cm %s"), FMath::Abs(C.X), C.X < 0 ? TEXT("left") : TEXT("right"), FMath::Abs(C.Y), C.Y < 0 ? TEXT("low") : TEXT("high"))));
		R.Lines.Add(Line(TEXT("Centre offset"), FString::Printf(TEXT("%s, %s  (%.2f / %.2f MOA)"), *MilText(Vm, TEXT("low"), TEXT("high")), *MilText(Um, TEXT("left"), TEXT("right")), FMath::Abs(Vm) * 3.438f, FMath::Abs(Um) * 3.438f)));
		R.Lines.Add(Line(TEXT("Turret advice"), FString::Printf(TEXT("Elevation %s %.1f mil (%d clicks of 0.1 mil), windage %s %.1f mil (%d clicks)"), Vm < 0 ? TEXT("UP") : TEXT("DOWN"), FMath::Abs(Vm),
		                                                      FMath::RoundToInt(FMath::Abs(Vm) * 10), Um < 0 ? TEXT("RIGHT") : TEXT("LEFT"), FMath::Abs(Um), FMath::RoundToInt(FMath::Abs(Um) * 10)),
		                 FLinearColor(1.0f, 0.85f, 0.4f)));
		Final = R;
		UE_LOG(LogTemp, Display, TEXT("MODE zeroing RESULT ES %.2f cm (%.2f MOA) centre (%.2f, %.2f) cm advice elev %.2f mil wind %.2f mil key %s"), Es, EsMoa, C.X, C.Y, -Vm, -Um, *Key);
		return true;
	}

private:
	float DistM = 100;
	int32 GroupN = 3, Fired = 0, Off = 0;
	FString PaperId, Info;
	FVector Centre = FVector::ZeroVector;
	bool bFound = false;
	TArray<FVector2D> Pts;
	FName GunId;
	FBRModeResult Final;
};
}

TSharedPtr<FBRModeRuntime> BRMakeLongRangeMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O) { return MakeShared<FLongRangeMode>(S, W, FName("longrange"), O); }
TSharedPtr<FBRModeRuntime> BRMakeZeroingMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O) { return MakeShared<FZeroingMode>(S, W, FName("zeroing"), O); }
