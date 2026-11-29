// BRModeDrills.cpp — W6 MODES: pistol / carbine drills (Training). Data: Config/BRData/Modes/drills.json.
// Rule sources (cited where the numbers are used):
//  - USPSA Competition Rules, ch. 9 "Scoring": A 5 / C 3 / D 1 (minor), hit factor = points / time; each required hit not made
//    is a "Mike" (-10 points, ch. 9.7 "Scoring penalties"); total points never below 0.
//  - USPSA 8.1 "Range commands": "Are you ready?" ... "Standby" ... beep. The delay between "Standby" and the beep is random
//    (1-4 s here) so the start cannot be anticipated.
//  - Steel Challenge (SCSA rules): time-only scoring, each missed shot adds 3 s; Plate Rack = six 12 in plates at 10 yd.
//  - Drill definitions: Bill Drill (6 shots on one target at 7 yd, B. Wilson), El Presidente (J. Cooper: 3 targets, 10 yd, 2 each,
//    reload, 2 each, start facing away), Failure to Stop / "Mozambique" (2 body + 1 head).
// Hits are scored from the target's own geometry: the shot's chord muzzle -> impact is intersected with each target face
// and the point is classified by the A / C / D rectangles (u right, v up of the face centre) of the data file.
#include "Game/Modes/BRModeRuntime.h"

#include "Data/BRGameData.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "Game/BRModeSubsystem.h"
#include "Weapon/BRRangeTargets.h"

using namespace BRModes;

namespace
{
struct FZone
{
	FString Z;
	bool bHead = false;
	float U0 = 0, V0 = 0, U1 = 0, V1 = 0;
};

struct FTargetType
{
	FString Kind;     // paper | steel | plate
	FName Spawn;
	float W = 45.7f, H = 76.2f, D = 30.5f;   // cm
	float BottomCm = 40.0f, CentreCm = 120.0f, FallDeg = 0.0f;
	TArray<FZone> Zones;
	TMap<FString, int32> Points;
};

struct FTgt
{
	FTargetType Type;
	int32 Need = 1;
	FVector Centre = FVector::ZeroVector;
	FVector N = FVector(-1, 0, 0);   // face normal, towards the shooter
	FVector R = FVector(0, 1, 0);    // shooter's right
	TWeakObjectPtr<AActor> Actor;
	FTransform BaseXf;
	TArray<int32> HitPts;
	bool bHeadHit = false;
	bool bDown = false;
	float Fall = 0.0f;               // 0..1 animation
};

struct FDShot
{
	double T = 0.0;
	int32 Tgt = -1;
	FString Zone = TEXT("M");
	int32 Pts = 0;
};

class FDrillMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	virtual void Begin() override
	{
		TSharedPtr<FJsonObject> J = LoadModeJson(TEXT("drills.json"));
		if (!J.IsValid())
		{
			return;
		}
		const TSharedPtr<FJsonObject>* Types = nullptr;
		J->TryGetObjectField(TEXT("targetTypes"), Types);
		const TArray<TSharedPtr<FJsonValue>>* Drills = nullptr;
		J->TryGetArrayField(TEXT("drills"), Drills);
		if (!Types || !Drills || Drills->Num() == 0)
		{
			return;
		}
		const FString Want = O(TEXT("drill"), TEXT("bill"));
		TSharedPtr<FJsonObject> D;
		for (const TSharedPtr<FJsonValue>& V : *Drills)
		{
			const TSharedPtr<FJsonObject>* Ob = nullptr;
			if (V->TryGetObject(Ob) && Ob && ((*Ob)->GetStringField(TEXT("id")) == Want || !D.IsValid()))
			{
				D = *Ob;
				if ((*Ob)->GetStringField(TEXT("id")) == Want) { break; }
			}
		}
		DrillId = D->GetStringField(TEXT("id"));
		DrillName = D->GetStringField(TEXT("name"));
		Brief = D->GetStringField(TEXT("brief"));
		bTime = D->GetStringField(TEXT("scoring")) == TEXT("time");
		Rounds = D->GetIntegerField(TEXT("rounds"));
		ReloadAfter = D->HasField(TEXT("reloadAfter")) ? D->GetIntegerField(TEXT("reloadAfter")) : 0;
		TimeLimit = static_cast<float>(D->GetNumberField(TEXT("timeLimitS")));
		Par = static_cast<float>(D->GetNumberField(TEXT("parS")));
		PenaltyS = D->HasField(TEXT("penaltyS")) ? static_cast<float>(D->GetNumberField(TEXT("penaltyS"))) : 3.0f;
		bNeedHead = D->HasField(TEXT("needHead"));
		const bool bAway = D->GetStringField(TEXT("startFacing")) == TEXT("away");
		const FString DistOpt = O(TEXT("distance"), TEXT("default")), TgtOpt = O(TEXT("targets"), TEXT("default"));

		TArray<FFormationItem> Items;
		const TArray<TSharedPtr<FJsonValue>>& Ts = D->GetArrayField(TEXT("targets"));
		for (const TSharedPtr<FJsonValue>& V : Ts)
		{
			const TSharedPtr<FJsonObject> To = V->AsObject();
			FString TypeId = To->GetStringField(TEXT("type"));
			if (TgtOpt == TEXT("paper") && TypeId == TEXT("ipsc_steel")) TypeId = TEXT("ipsc_paper");
			if (TgtOpt == TEXT("steel") && TypeId == TEXT("ipsc_paper")) TypeId = TEXT("ipsc_steel");
			const TSharedPtr<FJsonObject>* Tt = nullptr;
			if (!(*Types)->TryGetObjectField(TypeId, Tt))
			{
				continue;
			}
			FTgt T;
			T.Type = ParseType(*Tt);
			T.Need = To->GetIntegerField(TEXT("hits"));
			FFormationItem It;
			It.DistM = DistOpt == TEXT("default") ? static_cast<float>(To->GetNumberField(TEXT("distanceM"))) : FCString::Atof(*DistOpt);
			It.LateralM = To->HasField(TEXT("lateralM")) ? static_cast<float>(To->GetNumberField(TEXT("lateralM"))) : 0.0f;
			It.RadiusCm = (T.Type.Kind == TEXT("plate") ? T.Type.D : T.Type.W) * 0.5f + 3.0f;
			Items.Add(It);
			Dz.Add(To->HasField(TEXT("dz")) ? static_cast<float>(To->GetNumberField(TEXT("dz"))) * 100.0f : 0.0f);
			Tgts.Add(T);
		}
		TArray<FOccluder> Occ;
		CollectOccluders(World, false, Occ);
		float B = 10.0f;
		if (!FindFormation(St, Items, Occ, 10.0f, B, 0.5f))
		{
			UE_LOG(LogTemp, Warning, TEXT("drills: no clear lane for %s; placing at 10 deg"), *DrillId);
		}
		Bearing = B;
		DistM = Items.Num() ? Items[0].DistM : 0.0f;
		for (int32 I = 0; I < Tgts.Num(); ++I)
		{
			Place(Tgts[I], FormationPoint(St, B, Items[I]), Dz[I]);
		}
		MovePlayer(World, St, bAway ? B + 180.0f : B, 0.0f);
		DelayOverride = FCString::Atof(*O(TEXT("delay"), TEXT("-1")));
		Phase = EPhase::Ready;
		PhaseT = Now();
		StandbyDelay = DelayOverride >= 0.0f ? DelayOverride : FMath::FRandRange(1.0f, 4.0f);
		ReadyHold = bAway ? 2.0f : 1.2f;
		UE_LOG(LogTemp, Display, TEXT("MODE drills %s: %d targets, bearing %.1f deg, delay %.2f s"), *DrillId, Tgts.Num(), Bearing, StandbyDelay);
	}

	virtual void Tick(float Dt) override
	{
		const double T = Now();
		if (Phase == EPhase::Ready && T - PhaseT >= ReadyHold)
		{
			Phase = EPhase::Standby;
			PhaseT = T;
		}
		else if (Phase == EPhase::Standby && T - PhaseT >= StandbyDelay)
		{
			Phase = EPhase::Live;
			T0 = T;
			PlayTone(World, 1900.0f, 0.28f, 0.7f, true);
			UE_LOG(LogTemp, Display, TEXT("MODE drills BEEP t=%.3f"), T0);
		}
		else if (Phase == EPhase::Live && !bFinished && T - T0 > TimeLimit)
		{
			Finish();
		}
		AnimateFalls(Dt);
	}

	virtual void OnShotFired(const FBRShotRequest& R) override
	{
		Fired.Add(TPair<double, FBRShotRequest>(Now(), R));
		if (Fired.Num() > 32) { Fired.RemoveAt(0); }
	}

	virtual void OnShot(const FBRShotOutcome& O) override
	{
		if (Phase != EPhase::Live || bFinished)
		{
			if (Phase != EPhase::Live) { ++EarlyShots; }
			return;
		}
		FVector Muzzle = PlayerEye(World), Dir = FVector::ForwardVector;
		float Best = 1e9f;
		for (const TPair<double, FBRShotRequest>& F : Fired)
		{
			const float Dt = FMath::Abs(static_cast<float>(F.Key - O.FireWorldTimeS));
			if (Dt < Best) { Best = Dt; Muzzle = F.Value.MuzzleCm; Dir = F.Value.Dir; }
		}
		FDShot S;
		S.T = O.FireWorldTimeS;
		// The bullet usually perforates paper / light steel, so the card's impact point (a later stop) is no use for the
		// face position: follow the bore line to the face plane and subtract the gravity drop over the flight time there.
		const float VAvg = FMath::Max(50.0f, O.Card.MvMs * 0.97f) * 100.0f;   // cm/s
		for (int32 I = 0; I < Tgts.Num(); ++I)
		{
			FTgt& T = Tgts[I];
			if (T.bDown) { continue; }
			const double Dn = FVector::DotProduct(Dir, T.N);
			if (Dn >= -1e-4) { continue; }                                   // not travelling towards the face
			const double Sd = FVector::DotProduct(T.Centre - Muzzle, T.N) / Dn;   // cm along the bore line
			if (Sd <= 0.0 || O.Card.RangeM * 100.0 < Sd - 5.0) { continue; }  // the shot stopped before this face
			FVector X = Muzzle + Dir * Sd;
			X.Z -= 0.5 * 980.665 * FMath::Square(Sd / VAvg);
			const float U = FVector::DotProduct(X - T.Centre, T.R), V = static_cast<float>(X.Z - T.Centre.Z);
			FString Zone;
			bool bHead = false;
			if (T.Type.Kind == TEXT("plate"))
			{
				if (U * U + V * V <= FMath::Square(T.Type.D * 0.5f)) { Zone = TEXT("A"); }
			}
			else
			{
				for (const FZone& Z : T.Type.Zones)
				{
					if (U >= Z.U0 && U <= Z.U1 && V >= Z.V0 && V <= Z.V1) { Zone = Z.Z; bHead = Z.bHead; break; }
				}
			}
			if (Zone.IsEmpty()) { continue; }
			UE_LOG(LogTemp, Display, TEXT("MODE drills hit geometry: tgt %d u=%.1f v=%.1f cm (s=%.0f cm)"), I, U, V, Sd);
			S.Tgt = I;
			S.Zone = Zone;
			S.Pts = T.Type.Points.FindRef(Zone);
			T.HitPts.Add(S.Pts);
			T.bHeadHit |= bHead;
			if (UBRTargetSubsystem* Ts = World->GetSubsystem<UBRTargetSubsystem>())
			{
				const FString Gun = O.GunId.ToString();
				const float Dia = Gun == TEXT("p17") ? 0.009f : Gun == TEXT("m82") ? 0.0129f : Gun == TEXT("m700") ? 0.0078f : 0.0057f;
				if (AActor* A = T.Actor.Get()) { Ts->AddMark(A->GetRootComponent(), X + T.N * 0.3f, T.N, Dia, T.Type.Kind != TEXT("paper")); }
			}
			if (T.Type.FallDeg > 0.0f && T.HitPts.Num() >= T.Need) { T.bDown = true; }
			break;
		}
		Log.Add(S);
		if (S.Tgt < 0) { ++Misses; }
		UE_LOG(LogTemp, Display, TEXT("MODE drills shot %d t=%.3f split=%.3f -> %s tgt=%d pts=%d"), Log.Num(), S.T - T0, Log.Num() > 1 ? S.T - Log[Log.Num() - 2].T : S.T - T0, *S.Zone, S.Tgt, S.Pts);
		bool bDone = Log.Num() >= Rounds;
		if (bTime)
		{
			bDone |= AllDown();
		}
		if (bDone) { Finish(); }
	}

	virtual bool BuildResult(FBRModeResult& R) override
	{
		const double LastT = Log.Num() ? Log.Last().T : T0;
		double Tm = FMath::Max(0.0, LastT - T0);
		int32 Pts = 0, Mikes = 0, NA = 0, NC = 0, ND = 0, NM = 0;
		for (FTgt& T : Tgts)
		{
			TArray<int32> P = T.HitPts;
			P.Sort([](int32 A, int32 B) { return A > B; });
			for (int32 I = 0; I < T.Need; ++I)
			{
				if (P.IsValidIndex(I)) { Pts += P[I]; } else { ++Mikes; }
			}
		}
		for (const FDShot& S : Log)
		{
			if (S.Zone == TEXT("A")) ++NA; else if (S.Zone == TEXT("C")) ++NC; else if (S.Zone == TEXT("D")) ++ND; else ++NM;
		}
		int32 HeadPenalty = 0;
		if (bNeedHead)
		{
			bool bAnyHead = false;
			for (const FTgt& T : Tgts) { bAnyHead |= T.bHeadHit; }
			HeadPenalty = bAnyHead ? 0 : 5;
		}
		const int32 MaxPts = [&]() { int32 M = 0; for (const FTgt& T : Tgts) M += T.Need * T.Type.Points.FindRef(TEXT("A")); return M; }();
		const int32 Net = FMath::Max(0, Pts - 10 * Mikes - HeadPenalty);
		const int32 PlateMiss = bTime ? FMath::Max(0, Log.Num() - CountHits()) : 0;
		const double Total = bTime ? Tm + PlateMiss * PenaltyS : Tm;
		const double Hf = Net / FMath::Max(0.3, Tm);
		R.Title = T(FString::Printf(TEXT("%s - %s"), *DrillName, *FmtDist()));
		FString KeyDist = FmtDist();
		const FString Key = FString::Printf(TEXT("drills/%s/%s/%s"), *DrillId, *KeyDist, *O(TEXT("targets"), TEXT("default")));
		const double Score = bTime ? (AllDown() ? Total : 999.0) : Hf;
		double Prev = 0;
		bool bHad = false;
		const bool bScored = Log.Num() > 0 && (!bTime || AllDown());
		R.bNewBest = bScored ? RecordScore(Key, Score, !bTime, Prev, bHad) : false;
		R.Score = static_cast<float>(Score);
		R.ScoreText = T(bTime ? FString::Printf(TEXT("Time %.2f s%s"), Total, PlateMiss ? *FString::Printf(TEXT(" (%d miss +%.0f s)"), PlateMiss, PlateMiss * PenaltyS) : TEXT(""))
		                      : FString::Printf(TEXT("Hit factor %.2f"), Hf));
		double Best = 0;
		if (GetBest(Key, Best))
		{
			R.BestText = T(FString::Printf(TEXT("Personal best %s%s"), bTime ? *FString::Printf(TEXT("%.2f s"), Best) : *FString::Printf(TEXT("%.2f"), Best), R.bNewBest ? TEXT(" (new)") : TEXT("")));
		}
		else
		{
			R.BestText = T(TEXT("No personal best yet"));
		}
		R.bPassed = bTime ? (AllDown() && Total <= Par) : (Mikes == 0 && Net >= MaxPts * 8 / 10 && Tm <= Par);
		if (!bTime) { R.Lines.Add(Line(TEXT("Points"), FString::Printf(TEXT("%d of %d (A %d  C %d  D %d  Miss %d, Mikes %d)"), Net, MaxPts, NA, NC, ND, NM, Mikes))); }
		R.Lines.Add(Line(TEXT("Time"), FString::Printf(TEXT("%.2f s (par %.1f s)"), Tm, Par), FLinearColor::White, true));
		double Prevt = T0;
		for (int32 I = 0; I < Log.Num(); ++I)
		{
			R.Lines.Add(Line(I == 0 ? TEXT("Draw / 1st shot") : FString::Printf(TEXT("Split %d%s"), I + 1, (ReloadAfter && I == ReloadAfter) ? TEXT(" (reload)") : TEXT("")),
			                 FString::Printf(TEXT("%.2f s   %s"), Log[I].T - Prevt, Log[I].Zone == TEXT("M") ? TEXT("miss") : *FString::Printf(TEXT("%s (%d)"), *Log[I].Zone, Log[I].Pts)),
			                 Log[I].Zone == TEXT("M") ? FLinearColor(1.0f, 0.4f, 0.4f) : FLinearColor::White));
			Prevt = Log[I].T;
		}
		if (EarlyShots) { R.Lines.Add(Line(TEXT("Early shots"), FString::FromInt(EarlyShots), FLinearColor(1.0f, 0.6f, 0.2f))); }
		Final = R;
		UE_LOG(LogTemp, Display, TEXT("MODE drills RESULT %s pts=%d mikes=%d time=%.3f HF=%.3f total=%.3f key=%s"), *DrillId, Net, Mikes, Tm, Hf, Total, *Key);
		return true;
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		Out.Add(Line(TEXT("Drill"), DrillName, FLinearColor::White, false));
		const double T = Now();
		if (Phase == EPhase::Live || bFinished)
		{
			const double El = bFinished && Log.Num() ? Log.Last().T - T0 : T - T0;
			Out.Add(Line(TEXT("Time"), FmtS(El), FLinearColor::White, true));
			Out.Add(Line(TEXT("Shots"), FString::Printf(TEXT("%d / %d"), Log.Num(), Rounds)));
			if (!bTime)
			{
				int32 Pts = 0;
				for (const FDShot& S : Log) Pts += S.Pts;
				Out.Add(Line(TEXT("Points"), FString::FromInt(Pts)));
			}
			else
			{
				int32 Down = 0;
				for (const FTgt& Tg : Tgts) Down += Tg.bDown ? 1 : 0;
				Out.Add(Line(TEXT("Plates"), FString::Printf(TEXT("%d / %d"), Down, Tgts.Num())));
			}
			if (Log.Num() > 0)
			{
				const FDShot& L = Log.Last();
				Out.Add(Line(TEXT("Split"), FmtS(Log.Num() > 1 ? L.T - Log[Log.Num() - 2].T : L.T - T0)));
				Out.Add(Line(TEXT("Last"), L.Zone == TEXT("M") ? TEXT("miss") : FString::Printf(TEXT("%s (%d)"), *L.Zone, L.Pts), L.Zone == TEXT("M") ? FLinearColor(1, 0.4f, 0.4f) : FLinearColor::White));
			}
			if (bFinished)
			{
				Out.Add(Line(TEXT("Result"), Final.ScoreText.ToString(), FLinearColor(0.5f, 1.0f, 0.5f), true));
				Out.Add(Line(TEXT("Best"), Final.BestText.ToString()));
				Out.Add(Line(TEXT("H"), TEXT("restart drill"), FLinearColor(0.6f, 0.6f, 0.6f)));
			}
		}
		else
		{
			Out.Add(Line(TEXT("Par"), FString::Printf(TEXT("%.1f s"), Par)));
			double Best = 0;
			if (GetBest(FString::Printf(TEXT("drills/%s/%s/%s"), *DrillId, *FmtDist(), *O(TEXT("targets"), TEXT("default"))), Best))
			{
				Out.Add(Line(TEXT("Personal best"), bTime ? FmtS(Best) : FString::Printf(TEXT("%.2f"), Best)));
			}
		}
	}

	virtual bool TestPoint(int32 I, float U, float V, FVector& Out) const override
	{
		if (!Tgts.IsValidIndex(I)) { return false; }
		Out = Tgts[I].Centre + Tgts[I].R * U + FVector::UpVector * V;
		return true;
	}

	virtual FText Prompt() const override
	{
		if (bFinished) { return FText::GetEmpty(); }
		switch (Phase)
		{
		case EPhase::Ready: return T(TEXT("Shooter ready"));
		case EPhase::Standby: return T(TEXT("Standby"));
		case EPhase::Live: return Now() - T0 < 0.6 ? T(TEXT("GO")) : FText::GetEmpty();
		default: return FText::GetEmpty();
		}
	}

private:
	enum class EPhase { Idle, Ready, Standby, Live };

	FString FmtDist() const { return FString::Printf(TEXT("%.0f m"), DistM); }

	bool AllDown() const
	{
		for (const FTgt& T : Tgts) { if (T.HitPts.Num() < T.Need) return false; }
		return Tgts.Num() > 0;
	}
	int32 CountHits() const { int32 N = 0; for (const FDShot& S : Log) N += S.Tgt >= 0 ? 1 : 0; return N; }

	static FTargetType ParseType(const TSharedPtr<FJsonObject>& J)
	{
		FTargetType T;
		T.Kind = J->GetStringField(TEXT("kind"));
		T.Spawn = FName(*J->GetStringField(TEXT("spawn")));
		if (J->HasField(TEXT("w"))) T.W = static_cast<float>(J->GetNumberField(TEXT("w")));
		if (J->HasField(TEXT("h"))) T.H = static_cast<float>(J->GetNumberField(TEXT("h")));
		if (J->HasField(TEXT("d"))) T.D = static_cast<float>(J->GetNumberField(TEXT("d")));
		if (J->HasField(TEXT("bottomCm"))) T.BottomCm = static_cast<float>(J->GetNumberField(TEXT("bottomCm")));
		if (J->HasField(TEXT("centreCm"))) T.CentreCm = static_cast<float>(J->GetNumberField(TEXT("centreCm")));
		if (J->HasField(TEXT("fallDeg"))) T.FallDeg = static_cast<float>(J->GetNumberField(TEXT("fallDeg")));
		const TArray<TSharedPtr<FJsonValue>>* Zs = nullptr;
		if (J->TryGetArrayField(TEXT("zones"), Zs))
		{
			for (const TSharedPtr<FJsonValue>& V : *Zs)
			{
				const TSharedPtr<FJsonObject> Zo = V->AsObject();
				FZone Z;
				Z.Z = Zo->GetStringField(TEXT("z"));
				Z.bHead = Zo->HasField(TEXT("head"));
				const TArray<TSharedPtr<FJsonValue>>& Rr = Zo->GetArrayField(TEXT("r"));
				Z.U0 = Rr[0]->AsNumber(); Z.V0 = Rr[1]->AsNumber(); Z.U1 = Rr[2]->AsNumber(); Z.V1 = Rr[3]->AsNumber();
				T.Zones.Add(Z);
			}
		}
		const TSharedPtr<FJsonObject>* Pt = nullptr;
		if (J->TryGetObjectField(TEXT("points"), Pt))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : (*Pt)->Values) { T.Points.Add(KV.Key, static_cast<int32>(KV.Value->AsNumber())); }
		}
		return T;
	}

	void Place(FTgt& T, const FVector2D& P, float DzCm)
	{
		const FVector2D ToS = (St - P).GetSafeNormal();
		T.N = FVector(ToS.X, ToS.Y, 0.0);
		T.R = FVector(T.N.Y, -T.N.X, 0.0);
		const float G = GroundZ(World, P.X, P.Y, static_cast<float>(Station(World).Z - 90.0));
		const bool bPlate = T.Type.Kind == TEXT("plate");
		const float CentreZ = G + (bPlate ? T.Type.CentreCm : T.Type.BottomCm + T.Type.H * 0.5f) + DzCm;
		T.Centre = FVector(P.X, P.Y, CentreZ);
		const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(T.N.Y, T.N.X));
		FRotator Rot(0.0, Yaw, 0.0);
		if (bPlate) { Rot = FRotator(90.0, Yaw, 0.0); }   // the cylinder's axis (Z) points at the shooter
		AActor* A = SpawnObj(World, T.Type.Spawn, T.Centre, Yaw, false, &Rot);
		if (A)
		{
			Props.Add(A);
			T.Actor = A;
			T.BaseXf = A->GetActorTransform();
		}
		// post behind the face, from the ground to the plate / card centre
		const float PostH = CentreZ - G;
		TSharedPtr<FJsonObject> Over = MakeShared<FJsonObject>();
		TSharedPtr<FJsonObject> Shape = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Sz;
		Sz.Add(MakeShared<FJsonValueNumber>(3.0));
		Sz.Add(MakeShared<FJsonValueNumber>(3.0));
		Sz.Add(MakeShared<FJsonValueNumber>(PostH));
		Shape->SetArrayField(TEXT("sizeCm"), Sz);
		Over->SetObjectField(TEXT("shape"), Shape);
		if (AActor* Post = SpawnObj(World, FName("mode_post"), FVector(P.X, P.Y, G + PostH * 0.5f) - T.N * 3.0, Yaw, false, nullptr, Over)) { Props.Add(Post); }
	}

	void AnimateFalls(float Dt)
	{
		for (FTgt& T : Tgts)
		{
			if (!T.bDown || T.Fall >= 1.0f || T.Type.FallDeg <= 0.0f) { continue; }
			T.Fall = FMath::Min(1.0f, T.Fall + Dt / 0.22f);
			AActor* A = T.Actor.Get();
			if (!A) { continue; }
			// tips back (away from the shooter) about the bottom edge
			const float Ang = FMath::DegreesToRadians(T.Type.FallDeg) * (T.Fall * T.Fall);
			const float HalfH = T.Type.Kind == TEXT("plate") ? T.Type.D * 0.5f : T.Type.H * 0.5f;
			const FVector Pivot = T.Centre - FVector::UpVector * HalfH;
			const FQuat Q(T.R, -Ang);   // rotation about the shooter's right axis: top moves away from the shooter
			A->SetActorLocationAndRotation(Pivot + Q.RotateVector(T.BaseXf.GetLocation() - Pivot), Q * T.BaseXf.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}

	TArray<FTgt> Tgts;
	TArray<float> Dz;
	TArray<FDShot> Log;
	TArray<TPair<double, FBRShotRequest>> Fired;
	FString DrillId, DrillName, Brief;
	bool bTime = false, bNeedHead = false;
	int32 Rounds = 6, ReloadAfter = 0, Misses = 0, EarlyShots = 0;
	float TimeLimit = 20.0f, Par = 3.0f, PenaltyS = 3.0f, Bearing = 0.0f, DelayOverride = -1.0f, StandbyDelay = 2.0f, ReadyHold = 1.2f;
	EPhase Phase = EPhase::Idle;
	double PhaseT = 0.0, T0 = 0.0;
	FBRModeResult Final;
	float DistM = 0.0f;
};
}

TSharedPtr<FBRModeRuntime> BRMakeDrillMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O)
{
	return MakeShared<FDrillMode>(S, W, FName("drills"), O);
}
