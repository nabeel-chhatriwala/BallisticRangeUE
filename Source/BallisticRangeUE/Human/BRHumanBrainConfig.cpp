// WAVE 8 BEHAVIOR: behavior.json loader. See BRHumanBrainConfig.h.
#include "Human/BRHumanBrainConfig.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace BRHumanBrainCfgLocal
{
	void ReadMap(const TSharedPtr<FJsonObject>& O, const FString& Path, TMap<FName, float>& Out)
	{
		const TSharedPtr<FJsonObject> M = BRData::Obj(O, Path);
		if (!M.IsValid())
		{
			return;
		}
		for (const auto& KV : M->Values)
		{
			const FString Key(*KV.Key);
			if (KV.Value.IsValid() && KV.Value->Type == EJson::Number && !Key.StartsWith(TEXT("_")))
			{
				Out.Add(FName(*Key), static_cast<float>(KV.Value->AsNumber()));
			}
		}
	}

	void ReadStrs(const TSharedPtr<FJsonObject>& O, const FString& Path, TArray<FString>& Out)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
		if (!V.IsValid() || V->Type != EJson::Array)
		{
			return;
		}
		Out.Reset();
		for (const TSharedPtr<FJsonValue>& E : V->AsArray())
		{
			if (E.IsValid() && E->Type == EJson::String) Out.Add(E->AsString());
		}
	}

	void Defaults(FBRBrainCfg& C)
	{
		C.ShotDb = { {TEXT("p17"), 157.f}, {TEXT("ar15"), 165.f}, {TEXT("m700"), 167.f}, {TEXT("m82"), 172.f} };
		C.VoiceCooldown = { {TEXT("alarm"), 6.f}, {TEXT("surrender"), 6.f}, {TEXT("plead"), 4.f}, {TEXT("panic"), 5.f}, {TEXT("whimper"), 5.f}, {TEXT("call_help"), 9.f} };
		C.VoicePriority = { {TEXT("alarm"), 0.5f}, {TEXT("surrender"), 0.6f}, {TEXT("plead"), 0.6f}, {TEXT("panic"), 0.7f}, {TEXT("whimper"), 0.35f}, {TEXT("call_help"), 0.55f} };
		C.ModeMove = { {TEXT("lab"), false} };
		const FString W = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_");
		const FString J = TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Jog/MF_Unarmed_Jog_");
		for (const TCHAR* D : { TEXT("Fwd"), TEXT("Fwd_Right"), TEXT("Right"), TEXT("Bwd_Right"), TEXT("Bwd"), TEXT("Bwd_Left"), TEXT("Left"), TEXT("Fwd_Left") })
		{
			C.Walk.Add(W + D);
			C.Jog.Add(J + D);
		}
	}

	void Load(FBRBrainCfg& C)
	{
		C = FBRBrainCfg();
		Defaults(C);
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("behavior.json"));
		if (!J.IsValid())
		{
			return;
		}
		auto N = [&J](const TCHAR* P, float& V) { V = static_cast<float>(BRData::Num(J, P, V)); };
		C.bEnabled = BRData::Bool(J, TEXT("enabled"), C.bEnabled);
		N(TEXT("perception.hz"), C.PerceptHz);
		N(TEXT("perception.fovDeg"), C.FovDeg);
		N(TEXT("perception.gunFovDeg"), C.GunFovDeg);
		N(TEXT("perception.losIntervalS"), C.LosIntervalS);
		N(TEXT("perception.aim.bodyRadiusCm"), C.AimBodyRadiusCm);
		N(TEXT("perception.aim.coneDeg"), C.AimConeDeg);
		N(TEXT("perception.aim.dwellS"), C.AimDwellS);
		N(TEXT("perception.aim.maxRangeM"), C.AimMaxRangeM);
		N(TEXT("perception.aim.nearM"), C.AimNearM);
		N(TEXT("perception.aim.farThreat"), C.AimFarThreat);
		N(TEXT("perception.aim.adsMul"), C.AimAdsMul);
		N(TEXT("perception.aim.hipMul"), C.AimHipMul);
		N(TEXT("perception.presence.rangeM"), C.PresenceRangeM);
		N(TEXT("perception.presence.threat"), C.PresenceThreat);
		N(TEXT("perception.presence.approachRangeM"), C.ApproachRangeM);
		N(TEXT("perception.presence.approachSpeedMs"), C.ApproachSpeedMs);
		N(TEXT("perception.presence.approachThreat"), C.ApproachThreat);
		N(TEXT("perception.presence.closeM"), C.CloseM);
		N(TEXT("perception.presence.closeThreat"), C.CloseThreat);
		N(TEXT("perception.katana.rangeM"), C.KatanaRangeM);
		N(TEXT("perception.katana.closeM"), C.KatanaCloseM);
		N(TEXT("perception.katana.threat"), C.KatanaThreat);
		N(TEXT("perception.katana.closeThreat"), C.KatanaCloseThreat);
		ReadMap(J, TEXT("perception.shot.dbAt1m"), C.ShotDb);
		if (const float* D = C.ShotDb.Find(TEXT("default"))) C.ShotDbDefault = *D;
		N(TEXT("perception.shot.startleDb"), C.StartleDb);
		N(TEXT("perception.shot.fearDb0"), C.FearDb0);
		N(TEXT("perception.shot.fearDb1"), C.FearDb1);
		N(TEXT("perception.shot.fearMax"), C.ShotFearMax);
		N(TEXT("perception.shot.awayMul"), C.AwayShotMul);
		N(TEXT("perception.shot.nearMissM"), C.NearMissM);
		N(TEXT("perception.shot.nearMissFear"), C.NearMissFear);
		N(TEXT("perception.shot.soundMs"), C.SoundMs);
		N(TEXT("perception.shot.habitTauS"), C.HabitTauS);
		N(TEXT("perception.shot.habitPerShot"), C.HabitPerShot);
		N(TEXT("perception.witness.rangeM"), C.WitnessRangeM);
		N(TEXT("perception.witness.fear"), C.WitnessFear);
		N(TEXT("perception.witness.fallFear"), C.WitnessFallFear);
		N(TEXT("perception.witness.closeM"), C.WitnessCloseM);

		N(TEXT("affect.fearRiseS"), C.FearRiseS);
		N(TEXT("affect.fearDecayS"), C.FearDecayS);
		N(TEXT("affect.eventDecayS"), C.EventDecayS);
		N(TEXT("affect.shockDecayS"), C.ShockDecayS);
		N(TEXT("affect.sensitization"), C.Sensitize);
		N(TEXT("affect.painRiseS"), C.PainRiseS);
		N(TEXT("affect.painDelayS"), C.PainDelayS);
		N(TEXT("affect.painDecayS"), C.PainDecayS);
		N(TEXT("affect.analgesia"), C.Analgesia);
		N(TEXT("affect.painPerJ"), C.PainPerJ);
		N(TEXT("affect.painStructural"), C.PainStructural);
		N(TEXT("affect.painMin"), C.PainMin);

		N(TEXT("states.alertFear"), C.AlertFear);
		N(TEXT("states.afraidFear"), C.AfraidFear);
		N(TEXT("states.calmFear"), C.CalmFear);
		N(TEXT("states.alertHoldS"), C.AlertHoldS);
		N(TEXT("states.freezeMinS"), C.FreezeMinS);
		N(TEXT("states.freezeMaxS"), C.FreezeMaxS);
		N(TEXT("states.cowerExitFear"), C.CowerExitFear);
		N(TEXT("states.surrenderExitFear"), C.SurrenderExitFear);
		N(TEXT("states.exitHoldS"), C.ExitHoldS);
		N(TEXT("states.pleadAfterMinS"), C.PleadAfterMinS);
		N(TEXT("states.pleadAfterMaxS"), C.PleadAfterMaxS);
		N(TEXT("states.pleadMinS"), C.PleadMinS);
		N(TEXT("states.pleadMaxS"), C.PleadMaxS);
		N(TEXT("states.quietMinS"), C.QuietMinS);
		N(TEXT("states.quietMaxS"), C.QuietMaxS);
		N(TEXT("states.fleeMinS"), C.FleeMinS);
		N(TEXT("states.fleeMaxS"), C.FleeMaxS);
		N(TEXT("states.fleeDistMinM"), C.FleeDistMinM);
		N(TEXT("states.fleeDistMaxM"), C.FleeDistMaxM);
		N(TEXT("states.hurtFear"), C.HurtFear);
		N(TEXT("states.refreezeAimS"), C.RefreezeAimS);
		N(TEXT("states.reactJump"), C.ReactJump);

		N(TEXT("personality.surrender"), C.PSurrender);
		N(TEXT("personality.flee"), C.PFlee);
		N(TEXT("personality.cower"), C.PCower);
		N(TEXT("personality.shotsFlee"), C.PShotsFlee);
		N(TEXT("personality.shotsCower"), C.PShotsCower);
		N(TEXT("personality.escapeNearM"), C.EscapeNearM);
		N(TEXT("personality.escapeFarM"), C.EscapeFarM);

		N(TEXT("move.walkMs"), C.WalkMs);
		N(TEXT("move.fleeMs"), C.FleeMs);
		N(TEXT("move.backMs"), C.BackMs);
		N(TEXT("move.hurtMs"), C.HurtMs);
		N(TEXT("move.limpMs"), C.LimpMs);
		N(TEXT("move.accel"), C.Accel);
		N(TEXT("move.decel"), C.Decel);
		N(TEXT("move.runAccel"), C.RunAccel);
		N(TEXT("move.turnDegS"), C.TurnDegS);
		N(TEXT("move.faceDegS"), C.FaceDegS);
		N(TEXT("move.turnAccDegS2"), C.TurnAccDegS2);   // W12 MOTION
		N(TEXT("move.faceAccDegS2"), C.FaceAccDegS2);
		N(TEXT("move.radiusCm"), C.RadiusCm);
		N(TEXT("move.halfHeightCm"), C.HalfHeightCm);
		N(TEXT("move.lookaheadS"), C.LookaheadS);
		N(TEXT("move.probeS"), C.ProbeS);
		N(TEXT("move.maxStepCm"), C.MaxStepCm);
		N(TEXT("move.maxDropCm"), C.MaxDropCm);
		N(TEXT("move.avoidHumansCm"), C.AvoidHumansCm);
		N(TEXT("move.lakeDepthCm"), C.LakeDepthCm);
		const FVector BMin = BRData::Vec(J, TEXT("move.boundsMin"), FVector(C.BoundsMin.X, C.BoundsMin.Y, 0.0));
		const FVector BMax = BRData::Vec(J, TEXT("move.boundsMax"), FVector(C.BoundsMax.X, C.BoundsMax.Y, 0.0));
		C.BoundsMin = FVector2D(BMin.X, BMin.Y);
		C.BoundsMax = FVector2D(BMax.X, BMax.Y);
		N(TEXT("move.maxFromHomeM"), C.MaxFromHomeM);
		N(TEXT("move.backStepMinM"), C.BackStepMinM);
		N(TEXT("move.backStepMaxM"), C.BackStepMaxM);
		N(TEXT("move.backWhenCloserM"), C.BackWhenCloserM);
		N(TEXT("move.homeReturnS"), C.HomeReturnS);
		N(TEXT("move.homeTolM"), C.HomeTolM);
		N(TEXT("move.hurtAwayM"), C.HurtAwayM);
		C.bSpawnYawIsFacing = BRData::Bool(J, TEXT("move.spawnYawIsFacing"), C.bSpawnYawIsFacing);

		C.bWander = BRData::Bool(J, TEXT("idle.wander"), C.bWander);
		N(TEXT("idle.wanderRadiusM"), C.WanderRadiusM);
		N(TEXT("idle.wanderMinS"), C.WanderMinS);
		N(TEXT("idle.wanderMaxS"), C.WanderMaxS);
		N(TEXT("idle.gestureMinS"), C.GestureMinS);
		N(TEXT("idle.gestureStillS"), C.GestureStillS);   // W11 MOTION
		N(TEXT("idle.gestureMaxS"), C.GestureMaxS);
		N(TEXT("idle.gestureHoldMinS"), C.GestureHoldMinS);
		N(TEXT("idle.gestureHoldMaxS"), C.GestureHoldMaxS);
		N(TEXT("idle.lookMinS"), C.LookMinS);
		N(TEXT("idle.lookMaxS"), C.LookMaxS);
		N(TEXT("idle.lookPlayerP"), C.LookPlayerP);
		N(TEXT("idle.weightShiftMinS"), C.ShiftMinS);
		N(TEXT("idle.weightShiftMaxS"), C.ShiftMaxS);
		N(TEXT("idle.weaponFocusP"), C.WeaponFocusP);

		ReadMap(J, TEXT("voice.cooldownS"), C.VoiceCooldown);
		ReadMap(J, TEXT("voice.priority"), C.VoicePriority);
		N(TEXT("voice.groupGapS"), C.VoiceGroupGapS);
		N(TEXT("voice.minGapS"), C.VoiceMinGapS);

		if (const TSharedPtr<FJsonObject> M = BRData::Obj(J, TEXT("modes.move")))
		{
			for (const auto& KV : M->Values)
			{
				if (KV.Value.IsValid() && KV.Value->Type == EJson::Boolean)
				{
					C.ModeMove.Add(FName(*FString(*KV.Key)), KV.Value->AsBool());
				}
			}
		}

		ReadStrs(J, TEXT("anim.walk"), C.Walk);
		ReadStrs(J, TEXT("anim.jog"), C.Jog);
		N(TEXT("anim.walkClipMs"), C.WalkClipMs);
		N(TEXT("anim.jogClipMs"), C.JogClipMs);
		N(TEXT("anim.walkMaxMs"), C.WalkMaxMs);
		N(TEXT("anim.jogFullMs"), C.JogFullMs);
		N(TEXT("anim.poseRaiseS"), C.PoseRaiseS);
		N(TEXT("anim.poseLowerS"), C.PoseLowerS);
	}
}

const FBRBrainCfg& BRBrainCfg()
{
	static FBRBrainCfg Cfg;
	const int32 V = BRData::Version();
	if (Cfg.Version != V)
	{
		BRHumanBrainCfgLocal::Load(Cfg);
		Cfg.Version = V;
	}
	return Cfg;
}
