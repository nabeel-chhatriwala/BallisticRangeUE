#include "Weapon/BRGunData.h"

#include "BRAmmo.h"
#include "BallisticsSubsystem.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"

namespace
{
struct FGunDataState
{
	TArray<FBRGunData> Guns;
	FDateTime Stamp;
	double NextPoll = 0.0;
	bool bInit = false;
};

FGunDataState& State()
{
	static FGunDataState S;
	return S;
}

FString GunsDir() { return BRData::Root() / TEXT("Guns"); }

FDateTime NewestStamp(const TArray<FString>& Files)
{
	FDateTime T = FDateTime::MinValue();
	for (const FString& F : Files)
	{
		const FDateTime X = IFileManager::Get().GetTimeStamp(*(GunsDir() / F));
		T = X > T ? X : T;
	}
	return T;
}

void Load()
{
	FGunDataState& S = State();
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(GunsDir() / TEXT("*.json")), true, false);
	S.Stamp = NewestStamp(Files);
	TArray<FBRGunData> Out;
	for (const FString& F : Files)
	{
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(GunsDir() / F);
		if (!J.IsValid())
		{
			continue;
		}
		FBRGunData G;
		G.Id = FName(*BRData::Str(J, TEXT("id"), FPaths::GetBaseFilename(F)));
		G.Name = BRData::Str(J, TEXT("name"), G.Id.ToString());
		G.Calibre = BRData::Str(J, TEXT("calibre"));
		G.Description = BRData::Str(J, TEXT("description"));
		G.Trigger = BRData::Str(J, TEXT("trigger"));
		G.FireModes = BRData::Str(J, TEXT("fireModes"), TEXT("Semi-automatic"));
		G.RecoilMech = static_cast<float>(BRData::Num(J, TEXT("recoilMech"), 1.0));
		G.TacticalReloadRate = static_cast<float>(BRData::Num(J, TEXT("tacticalReloadRate"), 1.3));
		G.DefaultZeroM = static_cast<int32>(BRData::Num(J, TEXT("defaultZeroM"), 0.0));
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (J->TryGetArrayField(TEXT("optics"), Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				const TSharedPtr<FJsonObject>* Op = nullptr;
				if (!V.IsValid() || !V->TryGetObject(Op) || !Op)
				{
					continue;
				}
				const TSharedPtr<FJsonObject>& O = *Op;
				FBROpticDef D;
				D.Id = FName(*BRData::Str(O, TEXT("id"), TEXT("iron")));
				D.Name = BRData::Str(O, TEXT("name"), D.Id.ToString());
				const FString K = BRData::Str(O, TEXT("kind"), TEXT("iron"));
				D.Kind = K == TEXT("scope") ? EBROpticKind::Scope : (K == TEXT("reddot") ? EBROpticKind::RedDot : EBROpticKind::Iron);
				D.bUseGunScope = BRData::Bool(O, TEXT("useGunScope"), D.Kind == EBROpticKind::Scope);
				D.MagMin = static_cast<float>(BRData::Num(O, TEXT("magMin"), 1.0));
				D.MagMax = static_cast<float>(BRData::Num(O, TEXT("magMax"), D.MagMin));
				D.MagStart = static_cast<float>(BRData::Num(O, TEXT("magStart"), D.MagMin));
				D.ClickMrad = static_cast<float>(BRData::Num(O, TEXT("clickMrad"), 0.1));
				D.TrueFovDegAtMin = static_cast<float>(BRData::Num(O, TEXT("trueFovDegAtMin"), 0.0));
				D.Reticle = BRData::Str(O, TEXT("reticle"), TEXT("mrad")) == TEXT("lpvo") ? 1 : 0;
				D.bFfp = BRData::Bool(O, TEXT("ffp"), true);
				D.RefMag = static_cast<float>(BRData::Num(O, TEXT("refMag"), 0.0));
				D.SightHeightM = static_cast<float>(BRData::Num(O, TEXT("sightHeightM"), -1.0));
				D.DotMoa = static_cast<float>(BRData::Num(O, TEXT("dotMoa"), 2.0));
				const TArray<TSharedPtr<FJsonValue>>* E = nullptr;
				if (O->TryGetArrayField(TEXT("eyeMm"), E) && E->Num() >= 3)
				{
					D.bHasEye = true;
					D.EyeMm = FVector((*E)[0]->AsNumber(), (*E)[1]->AsNumber(), (*E)[2]->AsNumber());
				}
				G.Optics.Add(D);
			}
		}
		if (G.Optics.Num() == 0)
		{
			G.Optics.Add(FBROpticDef());
		}
		if (J->TryGetArrayField(TEXT("ammo"), Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				const FName A(*V->AsString());
				if (BRAmmo::Find(A))   // only cartridges the ballistics can model
				{
					G.Ammo.Add(A);
				}
				else
				{
					UE_LOG(LogTemp, Warning, TEXT("Guns/%s: ammo %s is not in BRAmmo (skipped)"), *F, *A.ToString());
				}
			}
		}
		if (G.Ammo.Num() == 0)
		{
			G.Ammo = BRAmmo::ForGun(G.Id);
		}
		if (J->TryGetArrayField(TEXT("zeroRangesM"), Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				G.ZeroRangesM.Add(static_cast<int32>(V->AsNumber()));
			}
		}
		FBallisticGunInfo Bi;
		if (!UBallisticsSubsystem::FindGun(G.Id, Bi))
		{
			UE_LOG(LogTemp, Warning, TEXT("Guns/%s: no ballistic gun %s (skipped)"), *F, *G.Id.ToString());
			continue;
		}
		if (G.ZeroRangesM.Num() == 0)
		{
			G.ZeroRangesM.Add(static_cast<int32>(Bi.ZeroRangeM));
		}
		if (G.DefaultZeroM <= 0)
		{
			G.DefaultZeroM = G.ZeroRangesM[0];
		}
		Out.Add(G);
	}
	static const TArray<FName> Order = {FName("p17"), FName("ar15"), FName("m700"), FName("m82")};
	Out.Sort([](const FBRGunData& A, const FBRGunData& B)
	{
		const int32 Ia = Order.IndexOfByKey(A.Id), Ib = Order.IndexOfByKey(B.Id);
		if (Ia != Ib)
		{
			return (Ia < 0 ? 99 : Ia) < (Ib < 0 ? 99 : Ib);
		}
		return A.Id.LexicalLess(B.Id);
	});
	S.Guns = MoveTemp(Out);
	UE_LOG(LogTemp, Log, TEXT("BRGunData: %d guns from %s"), S.Guns.Num(), *GunsDir());
}
}

namespace BRGunData
{
const TArray<FBRGunData>& All()
{
	FGunDataState& S = State();
	const double Now = FPlatformTime::Seconds();
	if (!S.bInit)
	{
		S.bInit = true;
		Load();
		S.NextPoll = Now + 1.0;
	}
	else if (Now >= S.NextPoll)
	{
		S.NextPoll = Now + 1.0;
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(GunsDir() / TEXT("*.json")), true, false);
		if (NewestStamp(Files) != S.Stamp || Files.Num() != S.Guns.Num())
		{
			Load();
		}
	}
	return S.Guns;
}

const FBRGunData* Find(FName Id)
{
	return All().FindByPredicate([Id](const FBRGunData& G) { return G.Id == Id; });
}

const FBROpticDef* FindOptic(FName GunId, FName OpticId)
{
	const FBRGunData* G = Find(GunId);
	return G ? G->Optics.FindByPredicate([OpticId](const FBROpticDef& O) { return O.Id == OpticId; }) : nullptr;
}

const FBROpticDef& OpticOrDefault(FName GunId, FName OpticId)
{
	static const FBROpticDef Iron;
	if (const FBROpticDef* O = FindOptic(GunId, OpticId))
	{
		return *O;
	}
	const FBRGunData* G = Find(GunId);
	return G && G->Optics.Num() > 0 ? G->Optics[0] : Iron;
}

float RecoilVelocityMs(FName GunId, FName AmmoId)
{
	FBallisticGunInfo Gi;
	FBallisticCaliberInfo Ci;
	if (!UBallisticsSubsystem::FindGun(GunId, Gi) || !UBallisticsSubsystem::FindCaliber(Gi.CaliberId, Ci))
	{
		return 0.0f;
	}
	double Mass = Ci.MassKg, Dia = Ci.DiameterM;
	BRAmmo::BulletDims(GunId, AmmoId, Mass, Dia);
	const double V = BRAmmo::MuzzleVelocity(GunId, AmmoId);
	// momentum of the bullet plus the powder gas leaving at ~1.5 x muzzle velocity (standard free-recoil estimate)
	const double P = Mass * V + Ci.PowderKg * 1.5 * V;
	return static_cast<float>(P / FMath::Max(0.1, Gi.MassKg));
}
}
