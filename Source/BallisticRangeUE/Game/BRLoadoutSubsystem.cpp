// BRLoadoutSubsystem.cpp — ARMORY wave 6. The gun catalogue (Config/BRData/Guns/*.json + the ballistics gun table + BRAmmo),
// the player's loadout (Saved/BRData/loadout.json) and applying it to ABRWeaponCharacter.
#include "Game/BRLoadoutSubsystem.h"

#include "BRAmmo.h"
#include "BallisticsSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Weapon/BRGunData.h"
#include "Weapon/BRWeaponCharacter.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRLoadout, Log, All);

namespace
{
FString LoadoutPath() { return FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("loadout.json"); }

FBRHudLine Stat(const TCHAR* Label, const FString& Value)
{
	FBRHudLine L;
	L.Label = FText::FromString(Label);
	L.Value = FText::FromString(Value);
	return L;
}

ABRWeaponCharacter* PlayerChar(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	return Pc ? Cast<ABRWeaponCharacter>(Pc->GetPawn()) : nullptr;
}

FBRLoadout DefaultLoadout(const TArray<FBRGunInfo>& Guns)
{
	FBRLoadout L;
	for (const FName Id : {FName("p17"), FName("m700"), FName("ar15"), FName("m82")})   // the stock order (number keys 1..4)
	{
		if (Guns.ContainsByPredicate([Id](const FBRGunInfo& G) { return G.Id == Id; }))
		{
			FBRLoadoutSlot S;
			S.Gun = Id;
			L.Slots.Add(S);
		}
	}
	return L;
}
}

UBRLoadoutSubsystem* UBRLoadoutSubsystem::Get(const UObject* WorldContext)
{
	const UGameInstance* GI = UGameplayStatics::GetGameInstance(WorldContext);
	return GI ? GI->GetSubsystem<UBRLoadoutSubsystem>() : nullptr;
}

void UBRLoadoutSubsystem::BuildCatalogue()
{
	Guns.Reset();
	for (const FBRGunData& D : BRGunData::All())
	{
		FBallisticGunInfo Bi;
		FBallisticCaliberInfo Ci;
		if (!UBallisticsSubsystem::FindGun(D.Id, Bi) || !UBallisticsSubsystem::FindCaliber(Bi.CaliberId, Ci))
		{
			continue;
		}
		FBRGunInfo G;
		G.Id = D.Id;
		G.Name = FText::FromString(D.Name);
		G.Calibre = FText::FromString(D.Calibre.IsEmpty() ? Ci.Name : D.Calibre);
		G.Description = FText::FromString(D.Description);
		const FName DefAmmo = D.Ammo.Num() > 0 ? D.Ammo[0] : BRAmmo::DefaultFor(D.Id);
		const double Mv = BRAmmo::MuzzleVelocity(D.Id, DefAmmo);
		const float Vrec = BRGunData::RecoilVelocityMs(D.Id, DefAmmo);
		G.Stats.Add(Stat(TEXT("Barrel"), FString::Printf(TEXT("%.0f mm (%.1f in)"), Bi.BarrelLengthM * 1000.0, Bi.BarrelLengthM / 0.0254)));
		G.Stats.Add(Stat(TEXT("Muzzle velocity"), FString::Printf(TEXT("%.0f m/s"), Mv)));
		G.Stats.Add(Stat(TEXT("Twist"), FString::Printf(TEXT("1:%.1f in %s"), Bi.TwistM / 0.0254, Bi.bLeftHandTwist ? TEXT("LH") : TEXT("RH"))));
		G.Stats.Add(Stat(TEXT("Magazine"), FString::Printf(TEXT("%d + 1"), Bi.MagCapacity)));
		G.Stats.Add(Stat(TEXT("Weight"), FString::Printf(TEXT("%.1f kg"), Bi.MassKg)));
		G.Stats.Add(Stat(TEXT("Trigger"), D.Trigger.IsEmpty() ? TEXT("-") : D.Trigger));
		G.Stats.Add(Stat(TEXT("Action"), D.FireModes));
		G.Stats.Add(Stat(TEXT("Free recoil"), FString::Printf(TEXT("%.1f m/s"), Vrec)));
		for (const FBROpticDef& O : D.Optics)
		{
			G.Optics.Add(O.Id);
			G.OpticNames.Add(FText::FromString(O.Name));
		}
		for (const FName A : D.Ammo)
		{
			const FBRAmmoDef* Ad = BRAmmo::Find(A);
			G.Ammo.Add(A);
			G.AmmoNames.Add(FText::FromString(Ad ? FString::Printf(TEXT("%s  (%.0f m/s, %.1f g)"), *Ad->ShortName, BRAmmo::MuzzleVelocity(D.Id, A), Ad->MassKg * 1000.0) : A.ToString()));
		}
		G.ZeroRangesM = D.ZeroRangesM;
		Guns.Add(G);
	}
}

void UBRLoadoutSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UBallisticsSubsystem>();
	BuildCatalogue();
	Loadout = DefaultLoadout(Guns);
	FString Text;
	if (FFileHelper::LoadFileToString(Text, *LoadoutPath()))
	{
		TSharedPtr<FJsonObject> J;
		const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (FJsonSerializer::Deserialize(R, J) && J.IsValid() && J->TryGetArrayField(TEXT("slots"), Arr))
		{
			FBRLoadout L;
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (V.IsValid() && V->TryGetObject(O) && O)
				{
					FBRLoadoutSlot S;
					S.Gun = FName(*(*O)->GetStringField(TEXT("gun")));
					S.Optic = FName(*(*O)->GetStringField(TEXT("optic")));
					S.Ammo = FName(*(*O)->GetStringField(TEXT("ammo")));
					S.ZeroM = static_cast<int32>((*O)->GetNumberField(TEXT("zero")));
					L.Slots.Add(S);
				}
			}
			Loadout = Validate(L);
			UE_LOG(LogBRLoadout, Log, TEXT("loadout loaded from %s (%d slots)"), *LoadoutPath(), Loadout.Slots.Num());
		}
	}
	Loadout = Validate(Loadout);
}

FBRLoadout UBRLoadoutSubsystem::Validate(const FBRLoadout& In) const
{
	FBRLoadout Out;
	for (const FBRLoadoutSlot& S : In.Slots)
	{
		const FBRGunInfo* G = FindGun(S.Gun);
		if (!G || Out.Slots.Num() >= 4 || Out.Slots.ContainsByPredicate([&S](const FBRLoadoutSlot& O) { return O.Gun == S.Gun; }))
		{
			continue;   // unknown or repeated gun
		}
		FBRLoadoutSlot V;
		V.Gun = S.Gun;
		V.Optic = G->Optics.Contains(S.Optic) ? S.Optic : NAME_None;
		V.Ammo = G->Ammo.Contains(S.Ammo) ? S.Ammo : NAME_None;
		V.ZeroM = G->ZeroRangesM.Contains(S.ZeroM) ? S.ZeroM : 0;
		Out.Slots.Add(V);
	}
	if (Out.Slots.Num() == 0)
	{
		Out = DefaultLoadout(Guns);
	}
	return Out;
}

void UBRLoadoutSubsystem::Save() const
{
	TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FBRLoadoutSlot& S : Loadout.Slots)
	{
		TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetStringField(TEXT("gun"), S.Gun.ToString());
		O->SetStringField(TEXT("optic"), S.Optic.IsNone() ? FString() : S.Optic.ToString());
		O->SetStringField(TEXT("ammo"), S.Ammo.IsNone() ? FString() : S.Ammo.ToString());
		O->SetNumberField(TEXT("zero"), S.ZeroM);
		Arr.Add(MakeShared<FJsonValueObject>(O));
	}
	J->SetArrayField(TEXT("slots"), Arr);
	FString Text;
	const TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&Text);
	FJsonSerializer::Serialize(J, W);
	FFileHelper::SaveStringToFile(Text, *LoadoutPath());
}

const TArray<FBRGunInfo>& UBRLoadoutSubsystem::GetGuns() const { return Guns; }
const FBRGunInfo* UBRLoadoutSubsystem::FindGun(FName Id) const { return Guns.FindByPredicate([Id](const FBRGunInfo& G) { return G.Id == Id; }); }
const FBRLoadout& UBRLoadoutSubsystem::GetLoadout() const { return Loadout; }

void UBRLoadoutSubsystem::SetLoadout(const FBRLoadout& InLoadout)
{
	Loadout = Validate(InLoadout);
	Save();
	if (UGameInstance* GI = GetGameInstance())
	{
		ApplyToPlayer(GI->GetWorld());
	}
	OnLoadoutChanged.Broadcast();
}

void UBRLoadoutSubsystem::ApplyToPlayer(UWorld* World)
{
	if (ABRWeaponCharacter* C = PlayerChar(World))
	{
		C->ApplyLoadout(Loadout);
	}
}

const FBRLoadoutSlot* UBRLoadoutSubsystem::SlotFor(FName GunId) const { return Loadout.Slots.FindByPredicate([GunId](const FBRLoadoutSlot& S) { return S.Gun == GunId; }); }

// ─── console (tests) ────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
FString KeyArg(const TArray<FString>& A, const TCHAR* Key)
{
	const FString K = FString(Key) + TEXT("=");
	for (const FString& S : A)
	{
		if (S.StartsWith(K))
		{
			return S.Mid(K.Len());
		}
	}
	return FString();
}

// br.loadout.Set <slot 1..4> gun=<id> [optic=<id>] [ammo=<id>] [zero=<m>]
FAutoConsoleCommandWithWorldAndArgs GLoadoutSet(TEXT("br.loadout.Set"),
	TEXT("br.loadout.Set <slot 1..4> gun=<id> [optic=<id>] [ammo=<id>] [zero=<m>]: sets one loadout slot (persists, applies now)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRLoadoutSubsystem* L = UBRLoadoutSubsystem::Get(W);
		if (!L || A.Num() < 2)
		{
			UE_LOG(LogBRLoadout, Warning, TEXT("usage: br.loadout.Set <slot 1..4> gun=<id> [optic=<id>] [ammo=<id>] [zero=<m>]"));
			return;
		}
		FBRLoadout Cur = L->GetLoadout();
		const int32 Slot = FMath::Clamp(FCString::Atoi(*A[0]), 1, 4) - 1;
		while (Cur.Slots.Num() <= Slot)
		{
			Cur.Slots.AddDefaulted();
		}
		FBRLoadoutSlot S;
		S.Gun = FName(*KeyArg(A, TEXT("gun")));
		S.Optic = FName(*KeyArg(A, TEXT("optic")));
		S.Ammo = FName(*KeyArg(A, TEXT("ammo")));
		S.ZeroM = FCString::Atoi(*KeyArg(A, TEXT("zero")));
		if (!L->FindGun(S.Gun))
		{
			UE_LOG(LogBRLoadout, Warning, TEXT("br.loadout.Set: unknown gun '%s'"), *S.Gun.ToString());
			return;
		}
		Cur.Slots[Slot] = S;
		L->SetLoadout(Cur);
		UE_LOG(LogBRLoadout, Display, TEXT("br.loadout.Set slot %d done"), Slot + 1);
	}));

// br.ammo.Table <gun> [zeroM]: muzzle velocity, drop below the line of sight, time of flight, velocity and energy per ammunition at
// 100 / 200 / 300 / 500 m for the gun zeroed at zeroM (default: the loadout's / gun's), in the reference atmosphere (15 C, calm)
FAutoConsoleCommandWithWorldAndArgs GAmmoTable(TEXT("br.ammo.Table"), TEXT("br.ammo.Table <gun> [zeroM]: per-ammunition MV / drop / TOF / energy table (reference atmosphere)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		const UBRLoadoutSubsystem* L = UBRLoadoutSubsystem::Get(W);
		if (A.Num() < 1 || !L || !L->FindGun(FName(*A[0])))
		{
			UE_LOG(LogBRLoadout, Warning, TEXT("usage: br.ammo.Table <gun> [zeroM]"));
			return;
		}
		const FName Gun(*A[0]);
		FBallisticGunInfo Gi;
		UBallisticsSubsystem::FindGun(Gun, Gi);
		const FBRGunData* Gd = BRGunData::Find(Gun);
		const int32 Zero = A.Num() > 1 ? FCString::Atoi(*A[1]) : (Gd ? Gd->DefaultZeroM : static_cast<int32>(Gi.ZeroRangeM));
		FBallisticEnvironment Ref;
		Ref.TemperatureC = 15.0; Ref.PressureHpa = 1013.25; Ref.HumidityPct = 50.0;
		Ref.bWind = false; Ref.bCoriolis = false; Ref.bSpinDrift = false; Ref.bAeroJump = false;
		const TArray<double> Ranges = {100.0, 200.0, 300.0, 500.0};
		for (const FName Ammo : BRAmmo::ForGun(Gun))
		{
			FBallisticProjectile P;
			BRAmmo::MakeProjectile(Gun, Ammo, 15.0, P);
			UBallisticsSubsystem* Bs = UGameplayStatics::GetGameInstance(W)->GetSubsystem<UBallisticsSubsystem>();
			const TArray<FBallisticDopeRow> Rows = Bs->ProjectileDopeTable(P, Ref, Ranges, Zero, Gi.SightHeightM);
			FString Line = FString::Printf(TEXT("BRAMMO %s %s zero %d m: MV %.0f m/s, %.2f g, BC %.3f %s |"), *Gun.ToString(), *Ammo.ToString(), Zero, P.MuzzleVelocityMs, P.MassKg * 1000.0, P.BC,
			                               P.DragModel == EBallisticDragModel::G7 ? TEXT("G7") : TEXT("G1"));
			for (int32 I = 0; I < Rows.Num(); ++I)
			{
				Line += FString::Printf(TEXT(" %.0f m: drop %.2f m (%.2f mil) TOF %.3f s v %.0f m/s %.0f J |"), Ranges[I], Rows[I].DropM, Rows[I].DropMRAD, Rows[I].TimeOfFlightS, Rows[I].VelocityMs, Rows[I].EnergyJ);
			}
			UE_LOG(LogBRLoadout, Display, TEXT("%s"), *Line);
		}
	}));

FAutoConsoleCommandWithWorldAndArgs GLoadoutStatus(TEXT("br.loadout.Status"), TEXT("br.loadout.Status: prints the loadout, the catalogue and what the player character carries"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		UBRLoadoutSubsystem* L = UBRLoadoutSubsystem::Get(W);
		if (!L)
		{
			return;
		}
		UE_LOG(LogBRLoadout, Display, TEXT("BRLOADOUT catalogue: %d guns"), L->GetGuns().Num());
		for (const FBRGunInfo& G : L->GetGuns())
		{
			FString Ammo, Optics, Zeros;
			for (const FName A : G.Ammo) { Ammo += A.ToString() + TEXT(" "); }
			for (const FName O : G.Optics) { Optics += O.ToString() + TEXT(" "); }
			for (const int32 Z : G.ZeroRangesM) { Zeros += FString::FromInt(Z) + TEXT(" "); }
			UE_LOG(LogBRLoadout, Display, TEXT("BRLOADOUT gun %s: ammo [%s] optics [%s] zero [%s]"), *G.Id.ToString(), *Ammo, *Optics, *Zeros);
		}
		int32 I = 0;
		for (const FBRLoadoutSlot& S : L->GetLoadout().Slots)
		{
			UE_LOG(LogBRLoadout, Display, TEXT("BRLOADOUT slot %d: gun %s optic %s ammo %s zero %d"), ++I, *S.Gun.ToString(), *S.Optic.ToString(), *S.Ammo.ToString(), S.ZeroM);
		}
		if (ABRWeaponCharacter* C = PlayerChar(W))
		{
			UE_LOG(LogBRLoadout, Display, TEXT("BRLOADOUT player: %s"), *C->DescribeLoadout());
		}
		else
		{
			UE_LOG(LogBRLoadout, Display, TEXT("BRLOADOUT player: none"));
		}
	}));
}
