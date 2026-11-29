// BRModeDemolition.cpp — W6 MODES: Demolition (Sandbox). Presets in Config/BRData/Modes/demolition.json; the objects are the
// data-driven spawnables (Config/BRData/Spawnables: BET jars / pails, melons on tables, glass, drums, blocks ...).
// "Destroyed": melons / binary targets from their behaviour's IsGone(); other props when the object is gone, hidden (converted
// to the destruction pipeline's pieces) or has moved more than 40 cm from where it was spawned.
#include "Game/Modes/BRModeRuntime.h"

#include "Boom/BRBoomBehaviours.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "Game/BRModeSubsystem.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "InputCoreTypes.h"

using namespace BRModes;

namespace
{
class FDemolitionMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	struct FObj
	{
		TWeakObjectPtr<AActor> A;
		FString Id, Kind;
		FVector Start = FVector::ZeroVector;
		bool bGone = false;
		double TGone = 0;
	};

	virtual void Begin() override
	{
		Preset = O(TEXT("preset"), TEXT("all"));
		if (Preset == TEXT("all"))
		{
			// every preset in one bay: the map's own layout (melon tables, binary targets) plus the props of the other three
			Sub->SetLayoutPresent(true);
			Spawn(TEXT("glass"), 12.0f);
			Spawn(TEXT("yard"), -14.0f);
			TrackLayout();
		}
		else
		{
			Spawn(*Preset, 10.0f);
		}
		MovePlayer(World, St, 0.0f, 0.0f);
		UE_LOG(LogTemp, Display, TEXT("MODE demolition: preset %s, %d tracked objects"), *Preset, Objs.Num());
	}

	virtual bool TestPoint(int32 I, float U, float V, FVector& Out) const override
	{
		if (!Objs.IsValidIndex(I) || !Objs[I].A.IsValid()) { return false; }
		const FVector L = Objs[I].A->GetActorLocation();
		Out = L + FVector::UpVector * V + FVector(0.0, U, 0.0);
		return true;
	}

	virtual void OnShot(const FBRShotOutcome& O) override
	{
		if (bFinished) { return; }
		if (T0 < 0) { T0 = O.FireWorldTimeS; }
		++Shots;
	}

	virtual void Tick(float Dt) override
	{
		if (bFinished || Objs.Num() == 0) { return; }
		Poll += Dt;
		if (Poll < 0.25f) { return; }
		Poll = 0.0f;
		int32 Gone = 0;
		for (FObj& Ob : Objs)
		{
			if (!Ob.bGone && IsGone(Ob)) { Ob.bGone = true; Ob.TGone = Now(); }
			Gone += Ob.bGone ? 1 : 0;
		}
		if (Gone == Objs.Num()) { Finish(); }
	}

	virtual bool OnKey(const FKey& Key) override
	{
		if (Key == EKeys::Enter && !bFinished) { Finish(); return true; }
		return false;
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		int32 Gone = 0, Ex = 0, ExTotal = 0;
		for (const FObj& Ob : Objs)
		{
			Gone += Ob.bGone ? 1 : 0;
			if (Ob.Kind == TEXT("explosive")) { ++ExTotal; Ex += Ob.bGone ? 1 : 0; }
		}
		Out.Add(Line(TEXT("Destroyed"), FString::Printf(TEXT("%d / %d"), Gone, Objs.Num()), FLinearColor::White, true));
		Out.Add(Line(TEXT("Binary targets"), FString::Printf(TEXT("%d / %d"), Ex, ExTotal)));
		Out.Add(Line(TEXT("Shots"), FString::FromInt(Shots)));
		Out.Add(Line(TEXT("Time"), T0 >= 0 ? FmtS((bFinished ? TEnd : Now()) - T0) : TEXT("-")));
		Out.Add(Line(TEXT("Layout"), Preset));
		if (bFinished) { Out.Add(Line(TEXT("Result"), Final.ScoreText.ToString(), FLinearColor(0.5f, 1.0f, 0.5f), true)); }
		else { Out.Add(Line(TEXT("Enter"), TEXT("finish and show results"), FLinearColor(0.6f, 0.6f, 0.6f))); }
	}

	virtual bool BuildResult(FBRModeResult& R) override
	{
		int32 Gone = 0, Ex = 0, ExTotal = 0, Melons = 0, MelonTotal = 0, OtherN = 0, OtherTotal = 0;
		double Last = T0;
		for (const FObj& Ob : Objs)
		{
			Gone += Ob.bGone ? 1 : 0;
			if (Ob.bGone) { Last = FMath::Max(Last, Ob.TGone); }
			if (Ob.Kind == TEXT("explosive")) { ++ExTotal; Ex += Ob.bGone ? 1 : 0; }
			else if (Ob.Kind == TEXT("melon")) { ++MelonTotal; Melons += Ob.bGone ? 1 : 0; }
			else { ++OtherTotal; OtherN += Ob.bGone ? 1 : 0; }
		}
		const double Tm = T0 >= 0 ? (Gone ? Last - T0 : Now() - T0) : 0.0;
		TEnd = T0 >= 0 ? T0 + Tm : Now();
		const float Pts = FMath::Max(0.0f, Gone * 100.0f + Ex * 50.0f - static_cast<float>(Tm));
		R.Title = T(FString::Printf(TEXT("Demolition - %s"), *Preset));
		R.Score = Pts;
		R.ScoreText = T(FString::Printf(TEXT("%d / %d destroyed, %d binary targets, %s - %.0f points"), Gone, Objs.Num(), Ex, *FmtS(Tm), Pts));
		const FString Key = FString::Printf(TEXT("demolition/%s"), *Preset);
		double Prev;
		bool bHad;
		R.bNewBest = Shots > 0 && RecordScore(Key, Pts, true, Prev, bHad);
		double Best;
		R.BestText = T(GetBest(Key, Best) ? FString::Printf(TEXT("Personal best %.0f points%s"), Best, R.bNewBest ? TEXT(" (new)") : TEXT("")) : TEXT("No personal best yet"));
		R.bPassed = Gone == Objs.Num();
		R.Lines.Add(Line(TEXT("Objects destroyed"), FString::Printf(TEXT("%d of %d"), Gone, Objs.Num()), FLinearColor::White, true));
		R.Lines.Add(Line(TEXT("Binary targets triggered"), FString::Printf(TEXT("%d of %d"), Ex, ExTotal)));
		R.Lines.Add(Line(TEXT("Melons"), FString::Printf(TEXT("%d of %d"), Melons, MelonTotal)));
		R.Lines.Add(Line(TEXT("Other objects"), FString::Printf(TEXT("%d of %d"), OtherN, OtherTotal)));
		R.Lines.Add(Line(TEXT("Shots fired"), FString::FromInt(Shots)));
		R.Lines.Add(Line(TEXT("Time"), FmtS(Tm)));
		Final = R;
		UE_LOG(LogTemp, Display, TEXT("MODE demolition RESULT %s destroyed=%d/%d explosives=%d/%d time=%.2f pts=%.0f"), *Preset, Gone, Objs.Num(), Ex, ExTotal, Tm, Pts);
		return true;
	}

private:
	void Spawn(const TCHAR* PresetName, float PreferDeg)
	{
		TSharedPtr<FJsonObject> J = LoadModeJson(TEXT("demolition.json"));
		const TSharedPtr<FJsonObject>* P = nullptr;
		if (!J.IsValid() || !J->GetObjectField(TEXT("presets"))->TryGetObjectField(PresetName, P)) { return; }
		const TArray<TSharedPtr<FJsonValue>>& Items = (*P)->GetArrayField(TEXT("items"));
		TArray<FFormationItem> Form;
		for (const TSharedPtr<FJsonValue>& V : Items)
		{
			const TSharedPtr<FJsonObject> It = V->AsObject();
			Form.Add({static_cast<float>(It->GetNumberField(TEXT("dist"))), static_cast<float>(It->GetNumberField(TEXT("lat"))), 40.0f});
		}
		TArray<FOccluder> Occ;
		CollectOccluders(World, Preset == TEXT("all"), Occ);
		float B = PreferDeg;
		FindFormation(St, Form, Occ, PreferDeg, B, 0.5f, 80.0f);
		for (int32 I = 0; I < Items.Num(); ++I)
		{
			const TSharedPtr<FJsonObject> It = Items[I]->AsObject();
			const FVector2D Pt = FormationPoint(St, B, Form[I]);
			const float Yaw = 180.0f + FMath::RadiansToDegrees(FMath::Atan2(Pt.Y - St.Y, Pt.X - St.X));
			const float G = GroundZ(World, Pt.X, Pt.Y, static_cast<float>(Station(World).Z - 90.0));
			AActor* A = SpawnObj(World, FName(*It->GetStringField(TEXT("id"))), FVector(Pt.X, Pt.Y, G + 150.0), Yaw, true);
			if (!A) { continue; }
			Props.Add(A);
			const FString Kind = It->GetStringField(TEXT("kind"));
			if (Kind != TEXT("stand"))
			{
				FObj Ob;
				Ob.A = A;
				Ob.Id = It->GetStringField(TEXT("id"));
				Ob.Kind = Kind;
				Ob.Start = A->GetActorLocation();
				Objs.Add(Ob);
			}
		}
	}

	void TrackLayout()
	{
		// the layout's own melons and binary targets (all spawned objects with the behaviours)
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* A = *It;
			if (A->FindComponentByClass<UBRBurstFruitBehaviour>() || A->FindComponentByClass<UBRExplosiveBehaviour>())
			{
				if (Objs.ContainsByPredicate([A](const FObj& O) { return O.A.Get() == A; })) { continue; }
				FObj Ob;
				Ob.A = A;
				Ob.Id = A->Tags.Num() > 1 ? A->Tags[1].ToString() : A->GetName();
				Ob.Kind = A->FindComponentByClass<UBRExplosiveBehaviour>() ? TEXT("explosive") : TEXT("melon");
				Ob.Start = A->GetActorLocation();
				Objs.Add(Ob);
			}
		}
	}

	bool IsGone(const FObj& Ob) const
	{
		AActor* A = Ob.A.Get();
		if (!A || A->IsActorBeingDestroyed()) { return true; }
		if (const UBRBurstFruitBehaviour* M = A->FindComponentByClass<UBRBurstFruitBehaviour>()) { return M->IsGone(); }
		if (const UBRExplosiveBehaviour* E = A->FindComponentByClass<UBRExplosiveBehaviour>()) { return E->IsGone(); }
		if (A->IsHidden() || (A->GetRootComponent() && !A->GetRootComponent()->IsVisible())) { return true; }
		TInlineComponentArray<UPrimitiveComponent*> Cs(A);
		bool bAnyVisible = false;
		for (UPrimitiveComponent* C : Cs) { bAnyVisible |= C->IsVisible(); }
		if (Cs.Num() && !bAnyVisible) { return true; }
		return FVector::Dist(A->GetActorLocation(), Ob.Start) > 40.0;
	}

	TArray<FObj> Objs;
	FString Preset;
	int32 Shots = 0;
	double T0 = -1;
	mutable double TEnd = 0;
	float Poll = 0;
	FBRModeResult Final;
};
}

TSharedPtr<FBRModeRuntime> BRMakeDemolitionMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O) { return MakeShared<FDemolitionMode>(S, W, FName("demolition"), O); }
