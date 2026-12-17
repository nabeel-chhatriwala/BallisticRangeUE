// BRModeFree.cpp — W6 MODES: Free Range (sandbox). Today's range: every target, melon, explosive, plus the human targets.
// The humans used to come from Layout/humans.json; they are placed here now (default preset Modes/humans_default.json or
// the setup chosen in the Humans screen). Key H stays the character's range reset.
#include "Game/Modes/BRModeRuntime.h"

#include "Data/BRGameData.h"
#include "Data/BRMapProfile.h"   // W14 CORE
#include "Dom/JsonValue.h"
#include "Game/BRModeSubsystem.h"
#include "Human/BRHumanTarget.h"

using namespace BRModes;

namespace
{
class FFreeMode : public FBRModeRuntime
{
public:
	using FBRModeRuntime::FBRModeRuntime;

	virtual void Begin() override { SpawnHumans(Sub->GetHumanSetup()); }

	virtual void End() override { FBRModeRuntime::End(); }

	virtual bool ApplyHumans(const TMap<FName, FString>& Options) override
	{
		Despawn(World, Props);
		SpawnHumans(Options);
		return true;
	}

	virtual void OnShot(const FBRShotOutcome& O) override
	{
		++Shots;
		Last = O;
		bHasLast = true;
		const bool bHit = O.Card.bHitTarget || !O.RangeTargetId.IsEmpty() || O.Through.Num() > 0 ||
		                  (O.HitActor.IsValid() && (O.HitActor->ActorHasTag(TEXT("BRSpawned")) || O.HitActor->ActorHasTag(TEXT("BRHuman"))));
		Hits += bHit ? 1 : 0;
	}

	virtual void Hud(TArray<FBRHudLine>& Out) const override
	{
		Out.Add(Line(TEXT("Shots"), FString::FromInt(Shots), FLinearColor::White, true));
		Out.Add(Line(TEXT("Hits"), FString::Printf(TEXT("%d (%.0f%%)"), Hits, Shots ? 100.0f * Hits / Shots : 0.0f)));
		if (bHasLast)
		{
			const FBRShotCard& C = Last.Card;
			Out.Add(Line(TEXT("Last shot"), FString::Printf(TEXT("#%d %s"), C.N, *C.Gun)));
			Out.Add(Line(TEXT("Range"), FmtM(C.RangeM)));
			Out.Add(Line(TEXT("Velocity"), FString::Printf(TEXT("%.0f m/s (Mach %.2f)"), C.ImpactVelMs, C.Mach)));
			Out.Add(Line(TEXT("Energy"), FString::Printf(TEXT("%.0f J"), C.EnergyJ)));
			Out.Add(Line(TEXT("Result"), C.Result));
		}
		else
		{
			Out.Add(Line(TEXT("Last shot"), TEXT("-")));
		}
		Out.Add(Line(TEXT("H"), TEXT("reset range"), FLinearColor(0.6f, 0.6f, 0.6f)));
	}

private:
	void SpawnHumans(const TMap<FName, FString>& Setup)
	{
		if (Setup.Num() > 0)
		{
			TArray<FHumanSpot> Spots;
			PlanHumans(World, Setup, true, Spots);
			for (const FHumanSpot& S : Spots) { SpawnHuman(World, S, Props); }
			return;
		}
		// W14 CORE: the map profile's "freeHumans" (Range_Main: humans_default.json; campaign maps: null = nobody)
		const FString File = BRMap::Profile(World).FreeHumans;
		if (File.IsEmpty())
		{
			UE_LOG(LogTemp, Log, TEXT("modes: W14 CORE Free Range on %s: no default humans (profile freeHumans null)"), *BRMap::ShortName(World));
			return;
		}
		TSharedPtr<FJsonObject> J = LoadModeJson(File);
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!J.IsValid() || !J->TryGetArrayField(TEXT("place"), Arr))
		{
			return;
		}
		for (const TSharedPtr<FJsonValue>& V : *Arr)
		{
			const TSharedPtr<FJsonObject>* P = nullptr;
			if (!V->TryGetObject(P) || !P)
			{
				continue;
			}
			const TArray<TSharedPtr<FJsonValue>>& Pos = (*P)->GetArrayField(TEXT("pos"));
			if (Pos.Num() < 3)
			{
				continue;
			}
			AActor* A = SpawnObj(World, FName(*(*P)->GetStringField(TEXT("id"))), FVector(Pos[0]->AsNumber(), Pos[1]->AsNumber(), Pos[2]->AsNumber()),
			                     static_cast<float>((*P)->GetNumberField(TEXT("yaw"))), true);
			if (A) { Props.Add(A); }
		}
	}

	int32 Shots = 0, Hits = 0;
	FBRShotOutcome Last;
	bool bHasLast = false;
};
}

TSharedPtr<FBRModeRuntime> BRMakeFreeMode(UBRModeSubsystem* S, UWorld* W, const TMap<FName, FString>& O)
{
	return MakeShared<FFreeMode>(S, W, FName("free"), O);
}
