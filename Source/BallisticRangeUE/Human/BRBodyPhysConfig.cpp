// WAVE 4 BODYPHYS: reactions.json loader. See BRBodyPhysConfig.h.
#include "Human/BRBodyPhysConfig.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace
{
	const TArray<TSharedPtr<FJsonValue>>* BodyPhysArr(const TSharedPtr<FJsonObject>& O, const FString& Path)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
		if (!V.IsValid() || V->Type != EJson::Array)
		{
			return nullptr;
		}
		return &V->AsArray();
	}

	uint8 MotionOf(const FString& S)
	{
		const FString L = S.ToLower();
		if (L == TEXT("elevate")) return 1;
		if (L == TEXT("protract")) return 2;
		if (L == TEXT("adduct")) return 3;
		if (L == TEXT("lateral")) return 4;
		if (L == TEXT("twist")) return 5;
		return 0;
	}

	void ReadPose(const TSharedPtr<FJsonObject>& O, const FString& Path, TArray<FBRPoseTerm>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = BodyPhysArr(O, Path);
		if (!A)
		{
			return;   // keep the code defaults
		}
		Out.Reset();
		for (const TSharedPtr<FJsonValue>& E : *A)
		{
			if (!E.IsValid() || E->Type != EJson::Array || E->AsArray().Num() < 3)
			{
				continue;
			}
			const TArray<TSharedPtr<FJsonValue>>& T = E->AsArray();
			FBRPoseTerm P;
			P.Type = FName(*T[0]->AsString());
			P.Motion = MotionOf(T[1]->AsString());
			P.Deg = static_cast<float>(T[2]->AsNumber());
			Out.Add(P);
		}
	}

	void ReadPairsName(const TSharedPtr<FJsonObject>& O, const FString& Path, TArray<TPair<FString, FName>>& Out)
	{
		const TArray<TSharedPtr<FJsonValue>>* A = BodyPhysArr(O, Path);
		if (!A)
		{
			return;
		}
		Out.Reset();
		for (const TSharedPtr<FJsonValue>& E : *A)
		{
			if (E.IsValid() && E->Type == EJson::Array && E->AsArray().Num() >= 2)
			{
				Out.Emplace(E->AsArray()[0]->AsString(), FName(*E->AsArray()[1]->AsString()));
			}
		}
	}

	void ReadNumMap(const TSharedPtr<FJsonObject>& O, const FString& Path, TMap<FName, float>& Out)
	{
		const TSharedPtr<FJsonObject> M = BRData::Obj(O, Path);
		if (!M.IsValid())
		{
			return;
		}
		Out.Reset();
		for (const auto& KV : M->Values)
		{
			const FString Key(*KV.Key);
			if (KV.Value.IsValid() && KV.Value->Type == EJson::Number && !Key.StartsWith(TEXT("_")))
			{
				Out.Add(FName(*Key), static_cast<float>(KV.Value->AsNumber()));
			}
		}
	}

	uint8 GroupOf(const FString& S)
	{
		const FString L = S.ToLower();
		if (L == TEXT("head")) return 1;
		if (L == TEXT("arml")) return 2;
		if (L == TEXT("armr")) return 3;
		if (L == TEXT("legl")) return 4;
		if (L == TEXT("legr")) return 5;
		return 0;
	}

	void Defaults(FBRBodyPhysCfg& C)
	{
		C.GroupRoots = { {TEXT("thigh_l"), 4}, {TEXT("thigh_r"), 5}, {TEXT("clavicle_l"), 2}, {TEXT("clavicle_r"), 3},
		                 {TEXT("neck_01"), 1}, {TEXT("pelvis"), 0} };
		C.TypePrefixes = { TEXT("upperarm"), TEXT("lowerarm"), TEXT("clavicle"), TEXT("thigh"), TEXT("calf"), TEXT("foot"),
		                   TEXT("ball"), TEXT("hand"), TEXT("spine"), TEXT("neck"), TEXT("head"), TEXT("pelvis") };
		C.ChainTypes = { TEXT("spine"), TEXT("neck") };
		C.FlexSign = { {TEXT("spine"), 1.f}, {TEXT("neck"), 1.f}, {TEXT("head"), 1.f}, {TEXT("calf"), 1.f}, {TEXT("thigh"), -1.f},
		               {TEXT("upperarm"), -1.f}, {TEXT("lowerarm"), -1.f}, {TEXT("hand"), -1.f}, {TEXT("foot"), -1.f}, {TEXT("ball"), -1.f} };
		// de Leva 1996 (adjusted Zatsiorsky), fraction of body mass
		C.SegmentOf = { {TEXT("head"), TEXT("head")}, {TEXT("neck"), TEXT("head")}, {TEXT("clavicle"), TEXT("upperTrunk")},
		                {TEXT("spine_05"), TEXT("upperTrunk")}, {TEXT("spine_04"), TEXT("upperTrunk")}, {TEXT("spine_03"), TEXT("middleTrunk")},
		                {TEXT("spine_02"), TEXT("middleTrunk")}, {TEXT("spine_01"), TEXT("lowerTrunk")}, {TEXT("pelvis"), TEXT("lowerTrunk")},
		                {TEXT("upperarm"), TEXT("upperArm")}, {TEXT("lowerarm"), TEXT("forearm")}, {TEXT("hand"), TEXT("hand")},
		                {TEXT("thigh"), TEXT("thigh")}, {TEXT("calf"), TEXT("shank")}, {TEXT("foot"), TEXT("foot")}, {TEXT("ball"), TEXT("foot")} };
		C.SegMale = { {TEXT("head"), 0.0694f}, {TEXT("upperTrunk"), 0.1596f}, {TEXT("middleTrunk"), 0.1633f}, {TEXT("lowerTrunk"), 0.1117f},
		              {TEXT("upperArm"), 0.0271f}, {TEXT("forearm"), 0.0162f}, {TEXT("hand"), 0.0061f}, {TEXT("thigh"), 0.1416f},
		              {TEXT("shank"), 0.0433f}, {TEXT("foot"), 0.0137f} };
		C.SidedSegments = { TEXT("upperArm"), TEXT("forearm"), TEXT("hand"), TEXT("thigh"), TEXT("shank"), TEXT("foot") };
		C.SegFemale = { {TEXT("head"), 0.0668f}, {TEXT("upperTrunk"), 0.1545f}, {TEXT("middleTrunk"), 0.1465f}, {TEXT("lowerTrunk"), 0.1247f},
		                {TEXT("upperArm"), 0.0255f}, {TEXT("forearm"), 0.0138f}, {TEXT("hand"), 0.0056f}, {TEXT("thigh"), 0.1478f},
		                {TEXT("shank"), 0.0481f}, {TEXT("foot"), 0.0129f} };
		// startle (bilateral, stereotyped: shoulders up + forward, head down, elbows in, knees flexed 5-10 deg)
		C.StartlePose = { {TEXT("clavicle"), 1, 9.f}, {TEXT("clavicle"), 2, 6.f}, {TEXT("neck"), 0, 8.f}, {TEXT("head"), 0, 6.f},
		                  {TEXT("spine"), 0, 5.f}, {TEXT("upperarm"), 3, 8.f}, {TEXT("lowerarm"), 0, 14.f}, {TEXT("thigh"), 0, 5.f},
		                  {TEXT("calf"), 0, 8.f}, {TEXT("foot"), 0, 3.f} };
		C.StancePose = { {TEXT("thigh"), 0, 5.f}, {TEXT("calf"), 0, 10.f}, {TEXT("foot"), 0, 5.f} };
		C.GiveWayPose = { {TEXT("spine"), 4, 14.f}, {TEXT("spine"), 0, 8.f}, {TEXT("neck"), 4, 6.f} };
		C.BucklePose = { {TEXT("thigh"), 0, 25.f}, {TEXT("calf"), 0, 50.f}, {TEXT("foot"), 0, 15.f}, {TEXT("spine"), 0, 10.f} };
		C.HunchPose = { {TEXT("spine"), 0, 16.f}, {TEXT("neck"), 0, 8.f}, {TEXT("head"), 0, 6.f}, {TEXT("thigh"), 0, 8.f},
		                {TEXT("calf"), 0, 12.f}, {TEXT("foot"), 0, 4.f} };
		C.KneelPose = { {TEXT("thigh"), 0, 70.f}, {TEXT("calf"), 0, 105.f}, {TEXT("foot"), 0, 20.f}, {TEXT("spine"), 0, 14.f},
		                {TEXT("neck"), 0, 8.f} };
		C.StructMap = { {TEXT("femur"), TEXT("leg")}, {TEXT("tibia"), TEXT("leg")}, {TEXT("fibula"), TEXT("leg")}, {TEXT("thigh"), TEXT("leg")},
		                {TEXT("calf"), TEXT("leg")}, {TEXT("knee"), TEXT("leg")}, {TEXT("hip"), TEXT("leg")}, {TEXT("pelvis"), TEXT("legs")},
		                {TEXT("sacrum"), TEXT("legs")}, {TEXT("humerus"), TEXT("arm")}, {TEXT("radius"), TEXT("arm")},
		                {TEXT("ulna"), TEXT("arm")}, {TEXT("upperarm"), TEXT("arm")}, {TEXT("clavicle"), TEXT("arm")}, {TEXT("scapula"), TEXT("arm")}, {TEXT("spine"), TEXT("spine")},
		                {TEXT("vertebra"), TEXT("spine")} };
		// published cartridge rows (Wikipedia table of handgun and rifle cartridges, as in the report): m * v = momentum
		C.TestCalibres = { {TEXT("9mm"), FVector2D(0.00747, 352.0)}, {TEXT("556"), FVector2D(0.00356, 954.0)},
		                   {TEXT("762"), FVector2D(0.00872, 965.0)}, {TEXT("308"), FVector2D(0.00872, 965.0)},
		                   {TEXT("50bmg"), FVector2D(0.0486, 858.0)} };
		C.GunCalibre = { {TEXT("p17"), TEXT("9mm")}, {TEXT("ar15"), TEXT("556")}, {TEXT("m700"), TEXT("762")}, {TEXT("m82"), TEXT("50bmg")} };
	}

	void Load(FBRBodyPhysCfg& C)
	{
		C = FBRBodyPhysCfg();
		Defaults(C);
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("reactions.json"));
		if (!J.IsValid())
		{
			return;
		}
		auto N = [&J](const TCHAR* P, float D) { return static_cast<float>(BRData::Num(J, P, D)); };
		auto Nm = [&J](const TCHAR* P, FName D) { const FString S = BRData::Str(J, P); return S.IsEmpty() ? D : FName(*S); };

		// skeleton
		C.Forward = BRData::Vec(J, TEXT("skeleton.forward"), C.Forward).GetSafeNormal();
		C.Up = BRData::Vec(J, TEXT("skeleton.up"), C.Up).GetSafeNormal();
		C.PelvisBone = Nm(TEXT("skeleton.pelvis"), C.PelvisBone);
		C.ChestBone = Nm(TEXT("skeleton.chest"), C.ChestBone);
		C.HeadBone = Nm(TEXT("skeleton.head"), C.HeadBone);
		C.NeckBone = Nm(TEXT("skeleton.neck"), C.NeckBone);
		C.HandL = Nm(TEXT("skeleton.handL"), C.HandL);
		C.HandR = Nm(TEXT("skeleton.handR"), C.HandR);
		C.FootL = Nm(TEXT("skeleton.footL"), C.FootL);
		C.FootR = Nm(TEXT("skeleton.footR"), C.FootR);
		C.ShoulderL = Nm(TEXT("skeleton.shoulderL"), C.ShoulderL);
		C.ShoulderR = Nm(TEXT("skeleton.shoulderR"), C.ShoulderR);
		if (const TArray<TSharedPtr<FJsonValue>>* G = BodyPhysArr(J, TEXT("skeleton.groups")))
		{
			C.GroupRoots.Reset();
			for (const TSharedPtr<FJsonValue>& E : *G)
			{
				if (E.IsValid() && E->Type == EJson::Array && E->AsArray().Num() >= 2)
				{
					C.GroupRoots.Emplace(FName(*E->AsArray()[0]->AsString()), GroupOf(E->AsArray()[1]->AsString()));
				}
			}
		}
		if (const TArray<TSharedPtr<FJsonValue>>* T = BodyPhysArr(J, TEXT("skeleton.types")))
		{
			C.TypePrefixes.Reset();
			for (const TSharedPtr<FJsonValue>& E : *T) C.TypePrefixes.Add(E->AsString());
		}
		if (const TArray<TSharedPtr<FJsonValue>>* T = BodyPhysArr(J, TEXT("skeleton.chainTypes")))
		{
			C.ChainTypes.Reset();
			for (const TSharedPtr<FJsonValue>& E : *T) C.ChainTypes.Add(FName(*E->AsString()));
		}
		ReadNumMap(J, TEXT("skeleton.flexSign"), C.FlexSign);

		// mass
		C.bDeLeva = BRData::Str(J, TEXT("mass.mode"), TEXT("deLeva")).ToLower() == TEXT("deleva");
		C.bUseVariantMassTable = BRData::Bool(J, TEXT("mass.useVariantTable"), C.bUseVariantMassTable);
		ReadPairsName(J, TEXT("mass.segments"), C.SegmentOf);
		ReadNumMap(J, TEXT("mass.male"), C.SegMale);
		ReadNumMap(J, TEXT("mass.female"), C.SegFemale);
		if (const TArray<TSharedPtr<FJsonValue>>* Sd = BodyPhysArr(J, TEXT("mass.sided")))
		{
			C.SidedSegments.Reset();
			for (const TSharedPtr<FJsonValue>& E : *Sd) C.SidedSegments.Add(FName(*E->AsString()));
		}

		// solver
		C.bGlobalSubstep = BRData::Bool(J, TEXT("solver.globalSubstepping"), C.bGlobalSubstep);
		C.SubstepHz = FMath::Max(30.f, N(TEXT("solver.substepHz"), C.SubstepHz));
		C.MaxSubsteps = FMath::Clamp(static_cast<int32>(N(TEXT("solver.maxSubsteps"), C.MaxSubsteps)), 1, 16);
		C.bSubstepDown = BRData::Bool(J, TEXT("solver.substepDown"), C.bSubstepDown);   // W12 MOTION
		C.PosIters = static_cast<int32>(N(TEXT("solver.positionIterations"), C.PosIters));
		C.VelIters = static_cast<int32>(N(TEXT("solver.velocityIterations"), C.VelIters));
		C.ProjIters = static_cast<int32>(N(TEXT("solver.projectionIterations"), C.ProjIters));
		C.SleepMul = N(TEXT("solver.sleepThresholdMultiplier"), C.SleepMul);
		C.LimitResponse = static_cast<int32>(N(TEXT("solver.limitViolationResponse"), static_cast<float>(C.LimitResponse)));
		C.AutoNoCollideShrink = N(TEXT("solver.autoNoCollideShrink"), C.AutoNoCollideShrink);

		// motors
		C.HzSpine = N(TEXT("motors.spineHz"), C.HzSpine);
		C.HzHead = N(TEXT("motors.headHz"), C.HzHead);
		C.HzArm = N(TEXT("motors.armHz"), C.HzArm);
		C.HzLeg = N(TEXT("motors.legHz"), C.HzLeg);
		C.HzOther = N(TEXT("motors.otherHz"), C.HzOther);
		ReadNumMap(J, TEXT("motors.typeHz"), C.TypeHz);
		ReadNumMap(J, TEXT("motors.passiveTypeMultiplier"), C.PassiveTypeMul);
		C.MaxLoadScale = FMath::Max(1.f, N(TEXT("motors.maxLoadScale"), C.MaxLoadScale));
		C.Zeta = N(TEXT("motors.dampingRatio"), C.Zeta);
		C.PassiveDamp = N(TEXT("motors.passiveDampingNms"), C.PassiveDamp);
		C.VelMul = N(TEXT("motors.targetVelocityMultiplier"), C.VelMul);
		C.SupLinHz = N(TEXT("motors.supportLinearHz"), C.SupLinHz);
		C.SupAngHz = N(TEXT("motors.supportAngularHz"), C.SupAngHz);
		C.SupZeta = N(TEXT("motors.supportDampingRatio"), C.SupZeta);
		C.ChestAngHz = N(TEXT("motors.chestAngularHz"), C.ChestAngHz);
		C.VitalsToneWeight = N(TEXT("motors.vitalsToneWeight"), C.VitalsToneWeight);

		// impulse
		C.ImpulseGain = N(TEXT("impulse.gain"), C.ImpulseGain);
		C.ImpulseMaxNs = N(TEXT("impulse.maxNs"), C.ImpulseMaxNs);
		C.bClampToBullet = BRData::Bool(J, TEXT("impulse.clampToBulletMomentum"), C.bClampToBullet);

		// local drop
		C.DropMin = N(TEXT("localDrop.toneMin"), C.DropMin);
		C.DropMax = N(TEXT("localDrop.toneMax"), C.DropMax);
		C.DropRecMin = N(TEXT("localDrop.recoverMinS"), C.DropRecMin);
		C.DropRecMax = N(TEXT("localDrop.recoverMaxS"), C.DropRecMax);
		C.DropParents = static_cast<int32>(N(TEXT("localDrop.parentLevels"), C.DropParents));

		// startle
		C.StartleOnMin = N(TEXT("startle.onsetMinS"), C.StartleOnMin);
		C.StartleOnMax = N(TEXT("startle.onsetMaxS"), C.StartleOnMax);
		C.StartleDurMin = N(TEXT("startle.durationMinS"), C.StartleDurMin);
		C.StartleDurMax = N(TEXT("startle.durationMaxS"), C.StartleDurMax);
		C.StartleTone = N(TEXT("startle.toneBoost"), C.StartleTone);
		C.StartleRise = N(TEXT("startle.riseFraction"), C.StartleRise);
		ReadPose(J, TEXT("startle.pose"), C.StartlePose);
		ReadPose(J, TEXT("motors.stancePose"), C.StancePose);
		ReadPose(J, TEXT("collapse.bucklePose"), C.BucklePose);
		ReadPose(J, TEXT("structural.fallPose"), C.GiveWayPose);
		C.bSeverTermBodies = BRData::Bool(J, TEXT("sever.termBodies"), C.bSeverTermBodies);

		// protective
		C.ProtOnMin = N(TEXT("protective.onsetMinS"), C.ProtOnMin);
		C.ProtOnMax = N(TEXT("protective.onsetMaxS"), C.ProtOnMax);
		C.ProtRampS = N(TEXT("protective.rampS"), C.ProtRampS);
		C.ProtHoldS = N(TEXT("protective.holdS"), C.ProtHoldS);
		C.ProtRelaxTo = N(TEXT("protective.relaxTo"), C.ProtRelaxTo);
		C.ReachHz = N(TEXT("protective.reachHz"), C.ReachHz);
		C.ReachZeta = N(TEXT("protective.reachDampingRatio"), C.ReachZeta);
		C.ReachOffsetCm = N(TEXT("protective.reachOffsetCm"), C.ReachOffsetCm);
		C.ReachArmTone = N(TEXT("protective.reachArmTone"), C.ReachArmTone);
		C.ReachDownMul = N(TEXT("protective.reachDownMultiplier"), C.ReachDownMul);
		C.ReachMaxCm = N(TEXT("protective.reachMaxCm"), C.ReachMaxCm);
		ReadPose(J, TEXT("protective.hunchPose"), C.HunchPose);

		// structural
		C.StructRampS = N(TEXT("structural.rampS"), C.StructRampS);
		C.StructTone = N(TEXT("structural.limbTone"), C.StructTone);
		C.StructSupportRampS = N(TEXT("structural.supportRampS"), C.StructSupportRampS);
		C.StructOtherLegTone = N(TEXT("structural.otherLegTone"), C.StructOtherLegTone);
		C.StructOtherLegRampS = N(TEXT("structural.otherLegRampS"), C.StructOtherLegRampS);
		C.StructSpineTone = N(TEXT("structural.spineTone"), C.StructSpineTone);
		if (const TArray<TSharedPtr<FJsonValue>>* A = BodyPhysArr(J, TEXT("structural.map")))
		{
			C.StructMap.Reset();
			for (const TSharedPtr<FJsonValue>& E : *A)
			{
				if (E.IsValid() && E->Type == EJson::Array && E->AsArray().Num() >= 2)
				{
					C.StructMap.Emplace(E->AsArray()[0]->AsString().ToLower(), E->AsArray()[1]->AsString().ToLower());
				}
			}
		}

		// collapse
		C.ColLegMin = N(TEXT("collapse.legRampMinS"), C.ColLegMin);
		C.ColLegMax = N(TEXT("collapse.legRampMaxS"), C.ColLegMax);
		C.ColSpineMin = N(TEXT("collapse.spineRampMinS"), C.ColSpineMin);
		C.ColSpineMax = N(TEXT("collapse.spineRampMaxS"), C.ColSpineMax);
		C.ColSpineTone = N(TEXT("collapse.spineTone"), C.ColSpineTone);
		C.ColUpperDelayS = N(TEXT("collapse.upperDelayS"), C.ColUpperDelayS);
		C.ColUpperRampS = N(TEXT("collapse.upperRampS"), C.ColUpperRampS);
		C.ColSupportRampS = N(TEXT("collapse.supportRampS"), C.ColSupportRampS);
		C.StandTone = N(TEXT("collapse.standTone"), C.StandTone);
		C.bCollapseOnIncap = BRData::Bool(J, TEXT("collapse.onIncapEvent"), C.bCollapseOnIncap);

		C.CnsPassiveDamp = N(TEXT("cns.passiveDampingNms"), C.CnsPassiveDamp);

		C.KneelS = N(TEXT("psych.kneelS"), C.KneelS);
		C.KneelDropCm = N(TEXT("psych.pelvisDropCm"), C.KneelDropCm);
		C.KneelHoldS = N(TEXT("psych.holdS"), C.KneelHoldS);
		C.KneelLieS = N(TEXT("psych.lieDownS"), C.KneelLieS);
		ReadPose(J, TEXT("psych.pose"), C.KneelPose);

		C.DownConsciousTone = N(TEXT("down.consciousTone"), C.DownConsciousTone);
		C.DownLegTone = N(TEXT("down.legTone"), C.DownLegTone);
		C.WritheDeg = N(TEXT("down.writheDeg"), C.WritheDeg);
		C.WritheMinS = N(TEXT("down.writhePeriodMinS"), C.WritheMinS);
		C.WritheMaxS = N(TEXT("down.writhePeriodMaxS"), C.WritheMaxS);
		C.DownEnterS = N(TEXT("down.enterAfterS"), C.DownEnterS);

		C.SettleSpeedCmS = N(TEXT("settle.pelvisSpeedCmS"), C.SettleSpeedCmS);
		C.SettleHoldS = N(TEXT("settle.holdS"), C.SettleHoldS);
		C.SettleMinS = N(TEXT("settle.minAfterFallS"), C.SettleMinS);
		C.bSleep = BRData::Bool(J, TEXT("settle.sleep"), C.bSleep);
		C.SettleSleepMul = N(TEXT("settle.sleepThresholdMultiplier"), C.SettleSleepMul);
		C.bGroundNotify = BRData::Bool(J, TEXT("settle.groundHitEvents"), C.bGroundNotify);

		// WAVE 5 MOTION
		C.bAnim = BRData::Bool(J, TEXT("anim.enabled"), C.bAnim);
		C.IdleClip = BRData::Str(J, TEXT("anim.idle"), C.IdleClip);
		C.IdleRateJitter = N(TEXT("anim.idleRateJitter"), C.IdleRateJitter);
		C.BreathDeg = N(TEXT("anim.life.breathDeg"), C.BreathDeg);
		C.BreathHzMin = N(TEXT("anim.life.breathHzMin"), C.BreathHzMin);
		C.BreathHzMax = N(TEXT("anim.life.breathHzMax"), C.BreathHzMax);
		C.SwayDeg = N(TEXT("anim.life.swayDeg"), C.SwayDeg);
		C.SwayPeriodMinS = N(TEXT("anim.life.swayPeriodMinS"), C.SwayPeriodMinS);
		C.SwayPeriodMaxS = N(TEXT("anim.life.swayPeriodMaxS"), C.SwayPeriodMaxS);
		C.HeadDriftDeg = N(TEXT("anim.life.headDriftDeg"), C.HeadDriftDeg);
		auto Strs = [&J](const TCHAR* Path, TArray<FString>& Out)
		{
			if (const TArray<TSharedPtr<FJsonValue>>* A = BodyPhysArr(J, Path))
			{
				Out.Reset();
				for (const TSharedPtr<FJsonValue>& E : *A)
				{
					if (E.IsValid() && E->Type == EJson::String) Out.Add(E->AsString());
				}
			}
		};
		Strs(TEXT("anim.hitReact.frontLgt"), C.ReactFrontLgt);
		Strs(TEXT("anim.hitReact.frontMed"), C.ReactFrontMed);
		Strs(TEXT("anim.hitReact.frontHvy"), C.ReactFrontHvy);
		Strs(TEXT("anim.hitReact.backMed"), C.ReactBackMed);
		C.ReactMedJ = N(TEXT("anim.hitReact.medJ"), C.ReactMedJ);
		C.ReactHvyJ = N(TEXT("anim.hitReact.hvyJ"), C.ReactHvyJ);
		C.ReactAmpMin = N(TEXT("anim.hitReact.ampMin"), C.ReactAmpMin);
		C.ReactAmpMax = N(TEXT("anim.hitReact.ampMax"), C.ReactAmpMax);
		C.ReactAmpFullJ = N(TEXT("anim.hitReact.ampFullJ"), C.ReactAmpFullJ);
		C.ReactRateMin = N(TEXT("anim.hitReact.rateMin"), C.ReactRateMin);
		C.ReactRateMax = N(TEXT("anim.hitReact.rateMax"), C.ReactRateMax);
		Strs(TEXT("anim.death.front"), C.DeathFront);
		Strs(TEXT("anim.death.back"), C.DeathBack);
		Strs(TEXT("anim.death.left"), C.DeathLeft);
		Strs(TEXT("anim.death.right"), C.DeathRight);
		C.DeathRate = N(TEXT("anim.death.rate"), C.DeathRate);
		C.DeathBlendInS = N(TEXT("anim.death.blendInS"), C.DeathBlendInS);
		C.DeathWeightFall = N(TEXT("anim.death.weightFall"), C.DeathWeightFall);
		C.DeathWeightFlaccid = N(TEXT("anim.death.weightFlaccid"), C.DeathWeightFlaccid);
		C.DeathWeightDown = N(TEXT("anim.death.weightDown"), C.DeathWeightDown);
		C.ArmCatchTone = N(TEXT("giveWay.armCatchTone"), C.ArmCatchTone);
		ReadPose(J, TEXT("giveWay.catchPose"), C.CatchPose);
		ReadPose(J, TEXT("down.curlPose"), C.CurlPose);
		C.CurlDelayS = N(TEXT("down.curlDelayS"), C.CurlDelayS);
		C.CurlRampS = N(TEXT("down.curlRampS"), C.CurlRampS);
		C.WeakeningTone = N(TEXT("circulatory.weakeningTone"), C.WeakeningTone);
		C.FlaccidFadeS = N(TEXT("cns.fadeS"), C.FlaccidFadeS);
		C.FlaccidResidual = N(TEXT("cns.residualTone"), C.FlaccidResidual);
		C.FlaccidResidualHoldS = N(TEXT("cns.residualDecayS"), C.FlaccidResidualHoldS);

		// WAVE 8 BEHAVIOR
		C.bKinematicIdle = BRData::Bool(J, TEXT("anim.kinematic.enabled"), C.bKinematicIdle);
		C.ReturnAfterS = N(TEXT("anim.kinematic.returnAfterS"), C.ReturnAfterS);
		C.ReturnMaxComSpeedCmS = N(TEXT("anim.kinematic.returnMaxComSpeedCmS"), C.ReturnMaxComSpeedCmS);
		C.ReturnMaxOffsetCm = N(TEXT("anim.kinematic.returnMaxOffsetCm"), C.ReturnMaxOffsetCm);
		C.ReturnBlendS = N(TEXT("anim.kinematic.returnBlendS"), C.ReturnBlendS);
		C.HandoffVelMul = N(TEXT("anim.kinematic.handoffVelocity"), C.HandoffVelMul);
		C.FallLinDamp = N(TEXT("damping.fallLinear"), C.FallLinDamp);
		C.FallAngDamp = N(TEXT("damping.fallAngular"), C.FallAngDamp);
		C.DownLinDamp = N(TEXT("damping.downLinear"), C.DownLinDamp);
		C.DownAngDamp = N(TEXT("damping.downAngular"), C.DownAngDamp);
		C.StandLinDamp = N(TEXT("damping.standLinear"), C.StandLinDamp);
		C.StandAngDamp = N(TEXT("damping.standAngular"), C.StandAngDamp);
		C.bContactMaterial = BRData::Bool(J, TEXT("contact.enabled"), C.bContactMaterial);
		C.ContactFriction = N(TEXT("contact.friction"), C.ContactFriction);
		C.ContactStaticFriction = N(TEXT("contact.staticFriction"), C.ContactStaticFriction);
		C.ContactRestitution = N(TEXT("contact.restitution"), C.ContactRestitution);
		C.SeverMode = BRData::Str(J, TEXT("sever.mode"), C.SeverMode).ToLower();
		C.KneelLieTone = N(TEXT("psych.lieWhenToneBelow"), C.KneelLieTone);
		C.DownSettleSpeedCmS = N(TEXT("down.settleSpeedCmS"), C.DownSettleSpeedCmS);
		C.StanceRampS = N(TEXT("anim.kinematic.stanceRampS"), C.StanceRampS);
		C.LandHeightCm = N(TEXT("damping.landHeightCm"), C.LandHeightCm);
		C.MaxDepenetrationCmS = N(TEXT("contact.maxDepenetrationCmS"), C.MaxDepenetrationCmS);
		// W11 MOTION
		C.bMeshRetarget = BRData::Bool(J, TEXT("anim.meshRetarget"), C.bMeshRetarget);
		C.bGestureArm = BRData::Bool(J, TEXT("anim.gestureArm"), C.bGestureArm);
		C.bIntentSpring = BRData::Bool(J, TEXT("anim.intentSpring"), C.bIntentSpring);
		C.bLookFade = BRData::Bool(J, TEXT("anim.lookFade"), C.bLookFade);
		C.LookRateDegS = N(TEXT("anim.lookRateDegS"), C.LookRateDegS);
		C.bLegIkStable = BRData::Bool(J, TEXT("anim.legIkStable"), C.bLegIkStable);
		C.ArmRelaxW = N(TEXT("anim.armRelax.weight"), C.ArmRelaxW);                 // W12 MOTION
		C.PoleRateDegS = N(TEXT("anim.poleRateDegS"), C.PoleRateDegS);
		C.bPlantFallback = BRData::Bool(J, TEXT("anim.plantFallback"), C.bPlantFallback);
		C.DirRateDegS = N(TEXT("anim.dirRateDegS"), C.DirRateDegS);
		C.TurnStepTauS = N(TEXT("anim.turnStepTauS"), C.TurnStepTauS);
		C.SpeedTauS = N(TEXT("anim.speedTauS"), C.SpeedTauS);
		C.ArmRelaxAbdDeg = N(TEXT("anim.armRelax.abductionDeg"), C.ArmRelaxAbdDeg);
		C.ArmRelaxMaxDeg = N(TEXT("anim.armRelax.maxAdductDeg"), C.ArmRelaxMaxDeg);
		C.ArmRelaxElbowDeg = N(TEXT("anim.armRelax.elbowDeg"), C.ArmRelaxElbowDeg);
		C.ArmRelaxSwingDeg = N(TEXT("anim.armRelax.swingDeg"), C.ArmRelaxSwingDeg);
		C.bStride = BRData::Bool(J, TEXT("anim.stride.enabled"), C.bStride);
		C.bPhaseAlign = BRData::Bool(J, TEXT("anim.stride.phaseAlign"), C.bPhaseAlign);
		C.bSliceDetach = BRData::Bool(J, TEXT("sever.sliceDetach"), C.bSliceDetach);
		C.bPassiveVelocityFollow = BRData::Bool(J, TEXT("motors.passiveVelocityFollow"), C.bPassiveVelocityFollow);
		C.CadWalkA = N(TEXT("anim.stride.walkA"), C.CadWalkA);
		C.CadWalkB = N(TEXT("anim.stride.walkB"), C.CadWalkB);
		C.CadRunA = N(TEXT("anim.stride.runA"), C.CadRunA);
		C.CadRunB = N(TEXT("anim.stride.runB"), C.CadRunB);
		C.CadRunFromMs = N(TEXT("anim.stride.runFromMs"), C.CadRunFromMs);
		C.StrideMinScale = N(TEXT("anim.stride.minScale"), C.StrideMinScale);
		C.StrideMaxScale = N(TEXT("anim.stride.maxScale"), C.StrideMaxScale);
		C.bSettleAllBodies = BRData::Bool(J, TEXT("settle.allBodies"), C.bSettleAllBodies);
		C.SettleLimbSpeedCmS = N(TEXT("settle.limbSpeedCmS"), C.SettleLimbSpeedCmS);
		C.SettleLimbAngRadS = N(TEXT("settle.limbAngRadS"), C.SettleLimbAngRadS);
		C.SettleWindowS = N(TEXT("settle.windowS"), C.SettleWindowS);
		C.SettleCalmAfterS = N(TEXT("settle.calmAfterS"), C.SettleCalmAfterS);      // W11 MOTION (integration fix)
		C.SettleCalmComCmS = N(TEXT("settle.calmComCmS"), C.SettleCalmComCmS);
		C.SettleCalmHoldS = N(TEXT("settle.calmHoldS"), C.SettleCalmHoldS);
		C.SettleCalmMaxCmS = N(TEXT("settle.calmMaxCmS"), C.SettleCalmMaxCmS);
		C.bSettleKeepDamping = BRData::Bool(J, TEXT("settle.keepDampingUntilAsleep"), C.bSettleKeepDamping);
		C.SettleKeepDampingMaxS = N(TEXT("settle.keepDampingMaxS"), C.SettleKeepDampingMaxS);
		C.SettleWakeHoldS = N(TEXT("settle.wakeHoldS"), C.SettleWakeHoldS);
		C.SettleNetCm = N(TEXT("settle.netCm"), C.SettleNetCm);
		C.SettleLongS = N(TEXT("settle.longS"), C.SettleLongS);
		C.SettleNetLongCm = N(TEXT("settle.netLongCm"), C.SettleNetLongCm);
		C.SettleJitterMaxCmS = N(TEXT("settle.jitterMaxCmS"), C.SettleJitterMaxCmS);
		C.ResleepChecks = FMath::RoundToInt(N(TEXT("settle.resleepChecks"), static_cast<float>(C.ResleepChecks)));
		C.ResleepMaxCmS = N(TEXT("settle.resleepMaxCmS"), C.ResleepMaxCmS);
		C.GuardMaxSpeedCmS = N(TEXT("guard.maxSpeedCmS"), C.GuardMaxSpeedCmS);
		C.GuardMaxDistCm = N(TEXT("guard.maxDistCm"), C.GuardMaxDistCm);
		C.bGuardSleepOnRepeat = BRData::Bool(J, TEXT("guard.sleepOnRepeat"), C.bGuardSleepOnRepeat);

		if (const TSharedPtr<FJsonObject> T = BRData::Obj(J, TEXT("test.calibres")))
		{
			for (const auto& KV : T->Values)
			{
				const FString Key(*KV.Key);
				const TSharedPtr<FJsonObject> E = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
				if (E.IsValid() && !Key.StartsWith(TEXT("_")))
				{
					C.TestCalibres.Add(FName(*Key), FVector2D(BRData::Num(E, TEXT("massG"), 8.0) / 1000.0, BRData::Num(E, TEXT("speedMs"), 800.0)));
				}
			}
		}
		if (const TSharedPtr<FJsonObject> T = BRData::Obj(J, TEXT("test.guns")))
		{
			for (const auto& KV : T->Values)
			{
				if (KV.Value.IsValid() && KV.Value->Type == EJson::String)
				{
					C.GunCalibre.Add(FName(*FString(*KV.Key)), FName(*KV.Value->AsString()));
				}
			}
		}
	}
}

const FBRBodyPhysCfg& BRBodyPhysCfg()
{
	static FBRBodyPhysCfg Cfg;
	const int32 V = BRData::Version();
	if (Cfg.Version != V)
	{
		Load(Cfg);
		Cfg.Version = V;
	}
	return Cfg;
}
