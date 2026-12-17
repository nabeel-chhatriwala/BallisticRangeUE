// BRHostileConfig.cpp — W13 HOSTILE: Config/BRData/Campaign/hostile.json loader (reloaded when any BRData file changes).
#include "Human/BRHostileTypes.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace BRHostileCfgLocal
{
	/** [a, b, c] difficulty row -> Out[3]; a single number fills all three. */
	void Row3(const TSharedPtr<FJsonObject>& O, const FString& Path, float Out[3])
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
		if (!V.IsValid())
		{
			return;
		}
		if (V->Type == EJson::Number)
		{
			Out[0] = Out[1] = Out[2] = static_cast<float>(V->AsNumber());
			return;
		}
		if (V->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
			for (int32 i = 0; i < 3 && i < A.Num(); ++i)
			{
				if (A[i].IsValid() && A[i]->Type == EJson::Number) Out[i] = static_cast<float>(A[i]->AsNumber());
			}
		}
	}
	FVector2D Pair(const TSharedPtr<FJsonValue>& V, const FVector2D& Def)
	{
		if (V.IsValid() && V->Type == EJson::Array && V->AsArray().Num() >= 2)
		{
			return FVector2D(V->AsArray()[0]->AsNumber(), V->AsArray()[1]->AsNumber());
		}
		if (V.IsValid() && V->Type == EJson::Number)
		{
			return FVector2D(V->AsNumber(), V->AsNumber());
		}
		return Def;
	}
	FVector2D Pair(const TSharedPtr<FJsonObject>& O, const FString& Path, const FVector2D& Def) { return Pair(BRData::Get(O, Path), Def); }

	void Load(FBRHostileCfg& C)
	{
		const FBRHostileCfg Defaults;
		const int32 Ver = C.Version;
		C = Defaults;
		C.Version = Ver;
		// defaults for the three weapons (overwritten by the file)
		{
			FBRHostileCfg::FWeapon& P = C.Weapons.Add(TEXT("pistol"));
			P.SigmaMrad = 55.f; P.Gun = TEXT("p17"); P.MvMs = 360.f; P.Caliber = TEXT("9x19");
			P.DmgVest = 9.f; P.DmgUnprot = 34.f; P.DmgLimb = 22.f; P.DmgHead = 90.f;
			FBRHostileCfg::FWeapon& R = C.Weapons.Add(TEXT("rifle"));
			R.SigmaMrad = 3.3f; R.Gun = TEXT("ar15"); R.MvMs = 940.f; R.Caliber = TEXT("556");
			R.DmgVest = 48.f; R.DmgUnprot = 58.f; R.DmgLimb = 32.f; R.DmgHead = 140.f;
			FBRHostileCfg::FWeapon& S = C.Weapons.Add(TEXT("sniper"));
			S.SigmaMrad = 0.6f; S.Gun = TEXT("m700"); S.MvMs = 800.f; S.Caliber = TEXT("308");
			S.DmgVest = 70.f; S.DmgUnprot = 80.f; S.DmgLimb = 45.f; S.DmgHead = 160.f;
			FBRHostileCfg::FWeapon& Ch = C.Weapons.Add(TEXT("charge"));   // a carried demolition charge: never fires
			Ch.SigmaMrad = 0.f; Ch.Gun = NAME_None; Ch.MvMs = 0.f;
			FBRHostileCfg::FCarryTiming& Ct = Ch.Carry.Add(TEXT("low_ready"));
			Ct.Draw[0] = 1.2f; Ct.Draw[1] = 0.8f; Ct.Draw[2] = 0.6f;
			Ct.Aim[0] = Ct.Aim[1] = Ct.Aim[2] = 0.f;
		}
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Campaign") / TEXT("hostile.json"));
		if (!J.IsValid())
		{
			UE_LOG(LogBRHostile, Warning, TEXT("BRHOSTILE hostile.json missing or invalid: built-in defaults"));
			return;
		}
		C.Json = J;
		C.bEnabled = BRData::Bool(J, TEXT("enabled"), true);
		for (auto& KV : C.Weapons)
		{
			const FString W = KV.Key.ToString();
			FBRHostileCfg::FWeapon& Wp = KV.Value;
			if (const TSharedPtr<FJsonObject> T = BRData::Obj(J, TEXT("timing.") + W))
			{
				for (const auto& CV : T->Values)
				{
					const FString Key(*CV.Key);
					if (Key.StartsWith(TEXT("_")) || !CV.Value.IsValid())
					{
						continue;
					}
					if (Key == TEXT("interval") && CV.Value->Type == EJson::Array)
					{
						const TArray<TSharedPtr<FJsonValue>>& A = CV.Value->AsArray();
						for (int32 i = 0; i < 3 && i < A.Num(); ++i) Wp.Interval[i] = Pair(A[i], Wp.Interval[i]);
						continue;
					}
					if (CV.Value->Type != EJson::Object)
					{
						continue;
					}
					FBRHostileCfg::FCarryTiming& Ct = Wp.Carry.FindOrAdd(FName(*Key));
					const TSharedPtr<FJsonObject> O = CV.Value->AsObject();
					Row3(O, TEXT("draw"), Ct.Draw);
					Row3(O, TEXT("aim"), Ct.Aim);
					Row3(O, TEXT("unsling"), Ct.Unsling);
				}
			}
			Wp.SigmaMrad = static_cast<float>(BRData::Num(J, TEXT("accuracy.") + W + TEXT(".sigmaMrad"), Wp.SigmaMrad));
			Wp.Gun = FName(*BRData::Str(J, TEXT("ballistics.") + W + TEXT(".gun"), Wp.Gun.ToString()));
			Wp.MvMs = static_cast<float>(BRData::Num(J, TEXT("ballistics.") + W + TEXT(".mvMs"), Wp.MvMs));
			Wp.Caliber = BRData::Str(J, TEXT("ballistics.") + W + TEXT(".caliber"), Wp.Caliber);
			const FString D = TEXT("player.damage.") + W;
			Wp.DmgVest = static_cast<float>(BRData::Num(J, D + TEXT(".vest"), Wp.DmgVest));
			Wp.DmgUnprot = static_cast<float>(BRData::Num(J, D + TEXT(".unprotected"), Wp.DmgUnprot));
			Wp.DmgLimb = static_cast<float>(BRData::Num(J, D + TEXT(".limb"), Wp.DmgLimb));
			Wp.DmgHead = static_cast<float>(BRData::Num(J, D + TEXT(".head"), Wp.DmgHead));
		}
		Row3(J, TEXT("telegraphScale"), C.TelegraphScale);
		C.TelegraphDefault = Pair(J, TEXT("telegraphDefault"), C.TelegraphDefault);
		C.SecurityCheckS = Pair(J, TEXT("securityCheckS"), C.SecurityCheckS);
		C.GlanceS = Pair(J, TEXT("glanceS"), C.GlanceS);
		C.CommandFactor = static_cast<float>(BRData::Num(J, TEXT("commandFactor"), C.CommandFactor));
		C.AimedFactor = static_cast<float>(BRData::Num(J, TEXT("aimedFactor"), C.AimedFactor));
		C.AimedEveryS = static_cast<float>(BRData::Num(J, TEXT("aimedEveryS"), C.AimedEveryS));
		C.StanddownS = Pair(J, TEXT("standdownS"), C.StanddownS);
		C.DropAtFrac = static_cast<float>(BRData::Num(J, TEXT("dropAtFrac"), C.DropAtFrac));
		C.HesitateS = Pair(J, TEXT("hesitateS"), C.HesitateS);
		C.CommandRadiusM = static_cast<float>(BRData::Num(J, TEXT("commandRadiusM"), C.CommandRadiusM));
		Row3(J, TEXT("accuracy.difficulty"), C.AccDifficulty);
		C.MovePenalty = static_cast<float>(BRData::Num(J, TEXT("accuracy.movePenalty"), C.MovePenalty));
		C.FirstShotPenalty = static_cast<float>(BRData::Num(J, TEXT("accuracy.firstShotPenalty"), C.FirstShotPenalty));
		C.HurtPenalty = static_cast<float>(BRData::Num(J, TEXT("accuracy.hurtPenalty"), C.HurtPenalty));
		C.NearMissM = static_cast<float>(BRData::Num(J, TEXT("ballistics.nearMissM"), C.NearMissM));
		Row3(J, TEXT("player.maxHealth"), C.MaxHealth);
		C.VestCover = static_cast<float>(BRData::Num(J, TEXT("player.vestCover"), C.VestCover));
		Row3(J, TEXT("player.damageScale"), C.DamageScale);
		Row3(J, TEXT("player.regenPerS"), C.RegenPerS);
		C.RegenDelayS = static_cast<float>(BRData::Num(J, TEXT("player.regenDelayS"), C.RegenDelayS));
		C.SuppNearMiss = static_cast<float>(BRData::Num(J, TEXT("player.suppressionPerNearMiss"), C.SuppNearMiss));
		C.SuppHit = static_cast<float>(BRData::Num(J, TEXT("player.suppressionPerHit"), C.SuppHit));
		C.SuppDecayS = static_cast<float>(BRData::Num(J, TEXT("player.suppressionDecayS"), C.SuppDecayS));
		C.CommandRepeatS = static_cast<float>(BRData::Num(J, TEXT("player.commandRepeatS"), C.CommandRepeatS));
		if (const TSharedPtr<FJsonValue> Cy = BRData::Get(J, TEXT("player.commandCycle")); Cy.IsValid() && Cy->Type == EJson::Array && Cy->AsArray().Num() > 0)
		{
			C.CommandCycle.Reset();
			for (const TSharedPtr<FJsonValue>& E : Cy->AsArray()) C.CommandCycle.Add(FName(*E->AsString()));
		}
		C.NpcBodyWidthCm = static_cast<float>(BRData::Num(J, TEXT("npcBodyWidthCm"), C.NpcBodyWidthCm));
		C.bCiviliansHearShots = BRData::Bool(J, TEXT("civiliansHearShots"), C.bCiviliansHearShots);
		C.bRoundsDamageWorld = BRData::Bool(J, TEXT("roundsDamageWorld"), C.bRoundsDamageWorld);
		C.HitFlinchS = Pair(J, TEXT("hitFlinchS"), C.HitFlinchS);
		C.MoveStallS = static_cast<float>(BRData::Num(J, TEXT("moveStallS"), C.MoveStallS));
		C.bDetailTrustsAgent = BRData::Bool(J, TEXT("detailTrustsAgent"), C.bDetailTrustsAgent);
		C.MoveTimeoutK = static_cast<float>(BRData::Num(J, TEXT("moveTimeoutK"), C.MoveTimeoutK));
		C.MoveTimeoutMinS = static_cast<float>(BRData::Num(J, TEXT("moveTimeoutMinS"), C.MoveTimeoutMinS));
		C.HitFlinchPerKJ = static_cast<float>(BRData::Num(J, TEXT("hitFlinchPerKJ"), C.HitFlinchPerKJ));
		FBRHeldPoseTuning& P = C.Pose;
		P.PistolReach = static_cast<float>(BRData::Num(J, TEXT("poses.pistolReachFrac"), P.PistolReach));
		P.SightDropCm = static_cast<float>(BRData::Num(J, TEXT("poses.pistolSightDropCm"), P.SightDropCm));
		P.ShoulderFwdCm = static_cast<float>(BRData::Num(J, TEXT("poses.rifleShoulderFwdCm"), P.ShoulderFwdCm));
		P.CheekDropCm = static_cast<float>(BRData::Num(J, TEXT("poses.rifleCheekDropCm"), P.CheekDropCm));
		P.BladeYawDeg = static_cast<float>(BRData::Num(J, TEXT("poses.bladeYawDeg"), P.BladeYawDeg));
		P.LowPitchDeg = static_cast<float>(BRData::Num(J, TEXT("poses.lowReadyPitchDeg"), P.LowPitchDeg));
		P.KneelDrop = static_cast<float>(BRData::Num(J, TEXT("poses.kneelDropFrac"), P.KneelDrop));
		P.ProneLiftDeg = static_cast<float>(BRData::Num(J, TEXT("poses.proneLiftDeg"), P.ProneLiftDeg));
		// items
		const FVector GripDef(8.5, 1.0, 2.6);
		auto AddItem = [&C](const TCHAR* Id, const TCHAR* Kind, const TCHAR* Gun, const FVector& Grip, float Tilt, float Mass, float Sup)
		{
			FBRHostileCfg::FItem& It = C.Items.Add(FName(Id));
			It.Kind = FName(Kind);
			It.Gun = Gun ? FName(Gun) : NAME_None;
			It.GripCm = Grip;
			It.TiltDeg = Tilt;
			It.MassKg = Mass;
			It.SupportFwdCm = Sup;
		};
		AddItem(TEXT("pistol"), TEXT("weapon"), TEXT("p17"), GripDef, 18.f, 0.95f, 0.f);
		AddItem(TEXT("rifle"), TEXT("weapon"), TEXT("ar15"), GripDef, 22.f, 3.2f, 30.f);
		AddItem(TEXT("sniper"), TEXT("weapon"), TEXT("m700"), GripDef, 16.f, 4.4f, 28.f);
		AddItem(TEXT("phone"), TEXT("prop"), nullptr, FVector(6.5, 0, 1.6), 0.f, 0.19f, 0.f);
		AddItem(TEXT("camera_long"), TEXT("prop"), nullptr, FVector(7.0, 0.5, 3.0), 0.f, 2.9f, 26.f);
		AddItem(TEXT("radio"), TEXT("prop"), nullptr, FVector(7.0, 0, 2.6), 0.f, 0.42f, 0.f);
		AddItem(TEXT("wallet"), TEXT("prop"), nullptr, FVector(6.0, 0, 1.4), 0.f, 0.12f, 0.f);
		AddItem(TEXT("tool"), TEXT("prop"), nullptr, FVector(4.0, 0, 2.6), 0.f, 2.1f, 0.f);
		AddItem(TEXT("charge"), TEXT("explosive"), nullptr, FVector(0, 0, 0), 0.f, 5.1f, 0.f);
		if (const TSharedPtr<FJsonObject> Items = BRData::Obj(J, TEXT("items")))
		{
			for (const auto& KV : Items->Values)
			{
				if (!KV.Value.IsValid() || KV.Value->Type != EJson::Object) continue;
				const TSharedPtr<FJsonObject> O = KV.Value->AsObject();
				FBRHostileCfg::FItem& It = C.Items.FindOrAdd(FName(*FString(*KV.Key)));
				It.Json = O;
				It.Kind = FName(*BRData::Str(O, TEXT("kind"), It.Kind.ToString()));
				const FString G = BRData::Str(O, TEXT("gun"));
				if (!G.IsEmpty()) It.Gun = FName(*G);
				It.GripCm = BRData::Vec(O, TEXT("gripCm"), It.GripCm);
				It.TiltDeg = static_cast<float>(BRData::Num(O, TEXT("tiltDeg"), It.TiltDeg));
				It.MassKg = static_cast<float>(BRData::Num(O, TEXT("massKg"), It.MassKg));
				It.SupportFwdCm = static_cast<float>(BRData::Num(O, TEXT("supportFwdCm"), It.SupportFwdCm));
			}
		}
		UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE hostile.json loaded: %d weapons, %d items, pistol sigma %.1f mrad, max health %.0f/%.0f/%.0f"), C.Weapons.Num(), C.Items.Num(),
		       C.Weapons[TEXT("pistol")].SigmaMrad, C.MaxHealth[0], C.MaxHealth[1], C.MaxHealth[2]);
	}
}

const FBRHostileCfg& BRHostileCfg()
{
	static FBRHostileCfg Cfg;
	const int32 V = BRData::Version();
	if (Cfg.Version != V)
	{
		Cfg.Version = V;
		BRHostileCfgLocal::Load(Cfg);
		Cfg.Version = V;
	}
	return Cfg;
}
