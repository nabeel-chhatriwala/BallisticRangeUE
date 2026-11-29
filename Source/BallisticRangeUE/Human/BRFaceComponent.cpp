// BRFaceComponent.cpp — W8 FACE (2026-11-28): facial animation of the human targets (generated fictional adults).
//
// Morph targets (head section, /Game/BRHuman3/<v>/SKM_BRH_<v>_head): the 52 ARKit face units + 15 Meta visemes from the
// MakeHuman CC0 packs faceunits01 / visemes02 (ue_scripts/human3/brh_face.py). SetMorphTarget on the head follower is
// applied by USkeletalMeshComponent::UpdateFollowerComponent (the follower's own MorphTargetCurves), so the leader body
// (BODYPHYS's animation / ragdoll) is untouched.
//
// Layers, recomputed each update (game thread, ~67 floats):
//   1. expression: FBRHumanAffect + EBRHumanState -> FACS action-unit prototypes expressed in ARKit units (face.json
//      "expressions": fear 1+2+4+5+20+26, surprise 1+2+5+26, pain = Prkachin-Solomon PSPI 4+6/7+9/10+43, pleading
//      1+4+15+17, ...), combined by probabilistic OR, first-order attack / release lag; slack face when unconscious / dead.
//   2. breathing (mouth breathing under exertion, nostril flare) and micro-motion (smooth noise, fear lip tremor).
//   3. lip sync: viseme timeline with Cohen-Massaro (1993) dominance coarticulation, loudness envelope for the amplitude;
//      non-verbal sounds (screams, breathing) drive the jaw / mouth from loudness only.
//   4. blinks: Poisson process, 17/min at rest, 26 talking (Bentivoglio 1997) + stress; close 85 ms / hold 40 / open 190
//      (fast closing, slower reopening); startle blinks on shock jumps; blinks with large saccades (Evinger 1994).
//   5. gaze: fixation on the brain's look target (per-eye vergence), facial scan (eyes / mouth) or calm aversion,
//      saccades on the main sequence (2.2 ms/deg + 21 ms, minimum-jerk profile), lid-gaze coupling; the range beyond the
//      eyes' reach (GetGazeOverflowDeg) is what the head has to turn (Freedman & Sparks 1997).
// Sources and every tunable: Config/BRData/Human/face.json.
#include "Human/BRFaceComponent.h"

#include "Human/BRHumanTarget.h"
#include "Human/BRHumanTypes.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRVoiceComponent.h"
#include "Human/BRMHFaceComponent.h"
#include "Human/BRFaceMH.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/MorphTarget.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Engine/Engine.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFace, Log, All);

namespace BRFaceCh
{
	enum : int32
	{
		browDownLeft, browDownRight, browInnerUp, browOuterUpLeft, browOuterUpRight, cheekPuff, cheekSquintLeft, cheekSquintRight,
		eyeBlinkLeft, eyeBlinkRight, eyeLookDownLeft, eyeLookDownRight, eyeLookInLeft, eyeLookInRight, eyeLookOutLeft, eyeLookOutRight,
		eyeLookUpLeft, eyeLookUpRight, eyeSquintLeft, eyeSquintRight, eyeWideLeft, eyeWideRight, jawForward, jawLeft, jawOpen, jawRight,
		mouthClose, mouthDimpleLeft, mouthDimpleRight, mouthFrownLeft, mouthFrownRight, mouthFunnel, mouthLeft, mouthLowerDownLeft,
		mouthLowerDownRight, mouthPressLeft, mouthPressRight, mouthPucker, mouthRight, mouthRollLower, mouthRollUpper, mouthShrugLower,
		mouthShrugUpper, mouthSmileLeft, mouthSmileRight, mouthStretchLeft, mouthStretchRight, mouthUpperUpLeft, mouthUpperUpRight,
		noseSneerLeft, noseSneerRight, tongueOut,
		vSil, vPP, vFF, vTH, vDD, vKK, vCH, vSS, vNN, vRR, vAA, vE, vIH, vOH, vOU,
		Num
	};
}

namespace BRFaceImpl
{
	static const TCHAR* GChName[BRFaceCh::Num] = {
		TEXT("browDownLeft"), TEXT("browDownRight"), TEXT("browInnerUp"), TEXT("browOuterUpLeft"), TEXT("browOuterUpRight"), TEXT("cheekPuff"),
		TEXT("cheekSquintLeft"), TEXT("cheekSquintRight"), TEXT("eyeBlinkLeft"), TEXT("eyeBlinkRight"), TEXT("eyeLookDownLeft"),
		TEXT("eyeLookDownRight"), TEXT("eyeLookInLeft"), TEXT("eyeLookInRight"), TEXT("eyeLookOutLeft"), TEXT("eyeLookOutRight"),
		TEXT("eyeLookUpLeft"), TEXT("eyeLookUpRight"), TEXT("eyeSquintLeft"), TEXT("eyeSquintRight"), TEXT("eyeWideLeft"), TEXT("eyeWideRight"),
		TEXT("jawForward"), TEXT("jawLeft"), TEXT("jawOpen"), TEXT("jawRight"), TEXT("mouthClose"), TEXT("mouthDimpleLeft"),
		TEXT("mouthDimpleRight"), TEXT("mouthFrownLeft"), TEXT("mouthFrownRight"), TEXT("mouthFunnel"), TEXT("mouthLeft"),
		TEXT("mouthLowerDownLeft"), TEXT("mouthLowerDownRight"), TEXT("mouthPressLeft"), TEXT("mouthPressRight"), TEXT("mouthPucker"),
		TEXT("mouthRight"), TEXT("mouthRollLower"), TEXT("mouthRollUpper"), TEXT("mouthShrugLower"), TEXT("mouthShrugUpper"),
		TEXT("mouthSmileLeft"), TEXT("mouthSmileRight"), TEXT("mouthStretchLeft"), TEXT("mouthStretchRight"), TEXT("mouthUpperUpLeft"),
		TEXT("mouthUpperUpRight"), TEXT("noseSneerLeft"), TEXT("noseSneerRight"), TEXT("tongueOut"),
		TEXT("viseme_sil"), TEXT("viseme_PP"), TEXT("viseme_FF"), TEXT("viseme_TH"), TEXT("viseme_DD"), TEXT("viseme_kk"), TEXT("viseme_CH"),
		TEXT("viseme_SS"), TEXT("viseme_nn"), TEXT("viseme_RR"), TEXT("viseme_aa"), TEXT("viseme_E"), TEXT("viseme_I"), TEXT("viseme_O"),
		TEXT("viseme_U")};
	// contract viseme ids 0..14 (BRHumanBehaviorTypes.h) -> names used in face.json lips.dominance
	static const TCHAR* GVisKey[15] = {TEXT("sil"), TEXT("PP"), TEXT("FF"), TEXT("TH"), TEXT("DD"), TEXT("kk"), TEXT("CH"), TEXT("SS"),
	                                   TEXT("nn"), TEXT("RR"), TEXT("aa"), TEXT("E"), TEXT("ih"), TEXT("oh"), TEXT("ou")};

	static const TArray<FName>& ChNames()
	{
		static TArray<FName> N;
		if (N.Num() == 0)
		{
			for (int32 i = 0; i < BRFaceCh::Num; ++i)
			{
				N.Add(FName(GChName[i]));
			}
		}
		return N;
	}

	static int32 ChIndex(const FString& S)
	{
		for (int32 i = 0; i < BRFaceCh::Num; ++i)
		{
			if (S.Equals(GChName[i], ESearchCase::CaseSensitive))
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	struct FNonVerbal
	{
		TArray<float> Base, Gain;
	};

	struct FCfg
	{
		int32 Version = -1;
		bool bEnabled = true;
		FName Section = TEXT("head");
		float FullM = 10.f, M30 = 25.f, M10 = 50.f, FreezeM = 80.f, HiddenHz = 4.f, LipsMaxM = 30.f, MicroMaxM = 25.f;
		float AttackS = 0.09f, ReleaseS = 0.3f, LipsS = 0.035f, DeathRelaxS = 0.7f, CnsRelaxS = 0.12f;
		TMap<FName, TArray<float>> Expr;
		float FearGain = 1.f, FearGamma = 0.8f, PainGain = 1.f, PainGamma = 0.75f, ShockGain = 1.f, AngerGain = 0.8f, ExertionGain = 1.f;
		float PleadSurrender = 0.6f, PleadPleading = 1.f, PleadFearMin = 0.6f, CowerState = 1.f, PainDampsFear = 0.5f;
		float FallbackWoundPain = 0.85f, FallbackPainDecayS = 25.f, FallbackShockOnHit = 1.f, ShockDecayS = 0.6f;
		float BlinkBase = 17.f, BlinkTalk = 9.f, BlinkStress = 22.f, BlinkMinGap = 0.28f, BlinkClose = 0.085f, BlinkHold = 0.04f, BlinkOpen = 0.19f;
		float BlinkJitter = 0.25f, BlinkPartialChance = 0.15f, BlinkPartialMin = 0.6f, StartleJump = 0.3f, SaccBlinkDeg = 25.f, SaccBlinkChance = 0.5f;
		float LidFollowDown = 0.35f, LidFollowUp = 0.25f;
		float OutDeg = 23.7f, InDeg = 24.4f, UpDeg = 12.3f, DownDeg = 19.2f;
		FVector2D FixCalm = FVector2D(0.6, 1.8), FixAfraid = FVector2D(0.18, 0.5);
		float ScanCalmDeg = 1.5f, ScanAfraidDeg = 4.f;
		FVector2D FaceScanCm = FVector2D(3.2, 6.5);
		float AversionChance = 0.18f;
		FVector2D AversionDeg = FVector2D(8.0, 18.0);
		float SaccMsPerDeg = 2.2f, SaccBaseMs = 21.f, MicroDeg = 0.25f, MicroHz = 1.5f;
		float AheadCm = 300.f, EyeUpCm = 9.f, EyeFwdCm = 8.f, EyeSideCm = 3.1f;
		float LipTau = 0.055f, LipWindow = 0.25f, LipLead = 0.03f, RestBias = 0.15f, AmpBase = 0.75f, AmpLoud = 0.45f, ExprMouthDuck = 0.6f;
		float JawLoud = 0.25f;   // extra jaw drop on loud open vowels (shouting / pleading)
		float Dominance[15] = {0.6f, 2.2f, 1.7f, 1.1f, 1.f, 0.9f, 1.2f, 1.1f, 0.9f, 1.f, 1.f, 1.f, 1.f, 1.1f, 1.2f};
		TMap<FName, FNonVerbal> NonVerbal;
		float SynVowel = 0.11f, SynCons = 0.065f, SynSpace = 0.06f, SynPause = 0.22f;
		float BreathRest = 14.f, BreathMax = 42.f, BreathJaw = 0.22f, BreathNostril = 0.12f, BreathMouthMin = 0.35f;
		TArray<float> MicroAmp;
		float MicroHzA[3] = {0.11f, 0.23f, 0.41f};
		float TremorHz = 7.5f, TremorAmp = 0.06f, TremorFear = 0.55f;
		TMap<FName, TPair<FVector, FVector>> EyeRefs;   // variant -> (left, right) eye centres, ref-pose component cm
	};

	static FCfg GCfg;

	static FVector2D ReadRange(const TSharedPtr<FJsonObject>& J, const TCHAR* Path, const FVector2D& Def)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(J, Path);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (V.IsValid() && V->TryGetArray(A) && A && A->Num() >= 2)
		{
			return FVector2D((*A)[0]->AsNumber(), (*A)[1]->AsNumber());
		}
		return Def;
	}

	static TArray<float> ReadUnits(const TSharedPtr<FJsonObject>& O)
	{
		TArray<float> W;
		W.SetNumZeroed(BRFaceCh::Num);
		if (!O.IsValid())
		{
			return W;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : O->Values)
		{
			double D = 0.0;
			const int32 C = KV.Key.StartsWith(TEXT("_")) ? INDEX_NONE : ChIndex(KV.Key);
			if (C != INDEX_NONE && KV.Value.IsValid() && KV.Value->TryGetNumber(D))
			{
				W[C] = static_cast<float>(D);
			}
		}
		return W;
	}

	static const FCfg& Cfg()
	{
		const int32 Ver = BRData::Version();
		if (GCfg.Version == Ver)
		{
			return GCfg;
		}
		FCfg C;
		C.Version = Ver;
		C.MicroAmp.SetNumZeroed(BRFaceCh::Num);
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("face.json"));
		if (J.IsValid())
		{
			auto N = [&J](const TCHAR* K, float D) { return static_cast<float>(BRData::Num(J, K, D)); };
			C.bEnabled = BRData::Bool(J, TEXT("enabled"), true);
			C.Section = FName(*BRData::Str(J, TEXT("faceSection"), TEXT("head")));
			C.FullM = N(TEXT("lod.fullM"), C.FullM); C.M30 = N(TEXT("lod.m30"), C.M30); C.M10 = N(TEXT("lod.m10"), C.M10);
			C.FreezeM = N(TEXT("lod.freezeM"), C.FreezeM); C.HiddenHz = N(TEXT("lod.hiddenHz"), C.HiddenHz);
			C.LipsMaxM = N(TEXT("lod.lipsMaxM"), C.LipsMaxM); C.MicroMaxM = N(TEXT("lod.microMaxM"), C.MicroMaxM);
			C.AttackS = N(TEXT("smoothing.attackS"), C.AttackS); C.ReleaseS = N(TEXT("smoothing.releaseS"), C.ReleaseS);
			C.LipsS = N(TEXT("smoothing.lipsS"), C.LipsS); C.DeathRelaxS = N(TEXT("smoothing.deathRelaxS"), C.DeathRelaxS);
			C.CnsRelaxS = N(TEXT("smoothing.cnsRelaxS"), C.CnsRelaxS);
			if (const TSharedPtr<FJsonObject> E = BRData::Obj(J, TEXT("expressions")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : E->Values)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (!KV.Key.StartsWith(TEXT("_")) && KV.Value.IsValid() && KV.Value->TryGetObject(O) && O)
					{
						C.Expr.Add(FName(*KV.Key), ReadUnits(*O));
					}
				}
			}
			C.FearGain = N(TEXT("affect.fearGain"), C.FearGain); C.FearGamma = N(TEXT("affect.fearGamma"), C.FearGamma);
			C.PainGain = N(TEXT("affect.painGain"), C.PainGain); C.PainGamma = N(TEXT("affect.painGamma"), C.PainGamma);
			C.ShockGain = N(TEXT("affect.shockGain"), C.ShockGain); C.AngerGain = N(TEXT("affect.angerGain"), C.AngerGain);
			C.ExertionGain = N(TEXT("affect.exertionGain"), C.ExertionGain);
			C.PleadSurrender = N(TEXT("affect.pleadStates.Surrender"), C.PleadSurrender);
			C.PleadPleading = N(TEXT("affect.pleadStates.Pleading"), C.PleadPleading);
			C.PleadFearMin = N(TEXT("affect.pleadFearMin"), C.PleadFearMin); C.CowerState = N(TEXT("affect.cowerState"), C.CowerState);
			C.PainDampsFear = N(TEXT("affect.painDampsFear"), C.PainDampsFear);
			C.FallbackWoundPain = N(TEXT("affect.fallbackWoundPain"), C.FallbackWoundPain);
			C.FallbackPainDecayS = N(TEXT("affect.fallbackPainDecayS"), C.FallbackPainDecayS);
			C.FallbackShockOnHit = N(TEXT("affect.fallbackShockOnHit"), C.FallbackShockOnHit);
			C.ShockDecayS = N(TEXT("affect.shockDecayS"), C.ShockDecayS);
			C.BlinkBase = N(TEXT("blink.baseRate"), C.BlinkBase); C.BlinkTalk = N(TEXT("blink.talkAdd"), C.BlinkTalk);
			C.BlinkStress = N(TEXT("blink.stressAdd"), C.BlinkStress); C.BlinkMinGap = N(TEXT("blink.minGapS"), C.BlinkMinGap);
			C.BlinkClose = N(TEXT("blink.closeS"), C.BlinkClose); C.BlinkHold = N(TEXT("blink.holdS"), C.BlinkHold);
			C.BlinkOpen = N(TEXT("blink.openS"), C.BlinkOpen); C.BlinkJitter = N(TEXT("blink.jitter"), C.BlinkJitter);
			C.BlinkPartialChance = N(TEXT("blink.partialChance"), C.BlinkPartialChance); C.BlinkPartialMin = N(TEXT("blink.partialMin"), C.BlinkPartialMin);
			C.StartleJump = N(TEXT("blink.startleShockJump"), C.StartleJump); C.SaccBlinkDeg = N(TEXT("blink.saccadeBlinkDeg"), C.SaccBlinkDeg);
			C.SaccBlinkChance = N(TEXT("blink.saccadeBlinkChance"), C.SaccBlinkChance);
			C.LidFollowDown = N(TEXT("blink.lidFollowDown"), C.LidFollowDown); C.LidFollowUp = N(TEXT("blink.lidFollowUp"), C.LidFollowUp);
			C.OutDeg = N(TEXT("gaze.outDeg"), C.OutDeg); C.InDeg = N(TEXT("gaze.inDeg"), C.InDeg);
			C.UpDeg = N(TEXT("gaze.upDeg"), C.UpDeg); C.DownDeg = N(TEXT("gaze.downDeg"), C.DownDeg);
			C.FixCalm = ReadRange(J, TEXT("gaze.fixCalmS"), C.FixCalm); C.FixAfraid = ReadRange(J, TEXT("gaze.fixAfraidS"), C.FixAfraid);
			C.ScanCalmDeg = N(TEXT("gaze.scanCalmDeg"), C.ScanCalmDeg); C.ScanAfraidDeg = N(TEXT("gaze.scanAfraidDeg"), C.ScanAfraidDeg);
			C.FaceScanCm = ReadRange(J, TEXT("gaze.faceScanCm"), C.FaceScanCm);
			C.AversionChance = N(TEXT("gaze.aversionChance"), C.AversionChance); C.AversionDeg = ReadRange(J, TEXT("gaze.aversionDeg"), C.AversionDeg);
			C.SaccMsPerDeg = N(TEXT("gaze.saccMsPerDeg"), C.SaccMsPerDeg); C.SaccBaseMs = N(TEXT("gaze.saccBaseMs"), C.SaccBaseMs);
			C.MicroDeg = N(TEXT("gaze.microDeg"), C.MicroDeg); C.MicroHz = N(TEXT("gaze.microHz"), C.MicroHz);
			C.AheadCm = N(TEXT("gaze.noTargetAheadCm"), C.AheadCm); C.EyeUpCm = N(TEXT("gaze.eyeHeightFallbackCm"), C.EyeUpCm);
			C.EyeFwdCm = N(TEXT("gaze.eyeForwardFallbackCm"), C.EyeFwdCm); C.EyeSideCm = N(TEXT("gaze.eyeSpacingFallbackCm"), C.EyeSideCm);
			C.LipTau = N(TEXT("lips.tauS"), C.LipTau); C.LipWindow = N(TEXT("lips.windowS"), C.LipWindow); C.LipLead = N(TEXT("lips.leadS"), C.LipLead);
			C.RestBias = N(TEXT("lips.restBias"), C.RestBias); C.AmpBase = N(TEXT("lips.ampBase"), C.AmpBase); C.AmpLoud = N(TEXT("lips.ampLoud"), C.AmpLoud);
			C.ExprMouthDuck = N(TEXT("lips.exprMouthDuck"), C.ExprMouthDuck);
			C.JawLoud = N(TEXT("lips.jawLoud"), C.JawLoud);
			for (int32 i = 0; i < 15; ++i)
			{
				C.Dominance[i] = N(*FString::Printf(TEXT("lips.dominance.%s"), GVisKey[i]), C.Dominance[i]);
			}
			if (const TSharedPtr<FJsonObject> NV = BRData::Obj(J, TEXT("lips.nonVerbal")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : NV->Values)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetObject(O) || !O)
					{
						continue;
					}
					FNonVerbal NVE;
					NVE.Base.SetNumZeroed(BRFaceCh::Num);
					NVE.Gain.SetNumZeroed(BRFaceCh::Num);
					for (const TPair<FString, TSharedPtr<FJsonValue>>& U : (*O)->Values)
					{
						const int32 Ch = ChIndex(U.Key);
						const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
						if (Ch != INDEX_NONE && U.Value.IsValid() && U.Value->TryGetArray(A) && A && A->Num() >= 2)
						{
							NVE.Base[Ch] = static_cast<float>((*A)[0]->AsNumber());
							NVE.Gain[Ch] = static_cast<float>((*A)[1]->AsNumber());
						}
					}
					C.NonVerbal.Add(FName(*KV.Key), MoveTemp(NVE));
				}
			}
			C.SynVowel = N(TEXT("lips.synth.vowelS"), C.SynVowel); C.SynCons = N(TEXT("lips.synth.consonantS"), C.SynCons);
			C.SynSpace = N(TEXT("lips.synth.spaceS"), C.SynSpace); C.SynPause = N(TEXT("lips.synth.pauseS"), C.SynPause);
			C.BreathRest = N(TEXT("breathing.restPerMin"), C.BreathRest); C.BreathMax = N(TEXT("breathing.maxPerMin"), C.BreathMax);
			C.BreathJaw = N(TEXT("breathing.jawOpenMax"), C.BreathJaw); C.BreathNostril = N(TEXT("breathing.nostril"), C.BreathNostril);
			C.BreathMouthMin = N(TEXT("breathing.exertionMouthMin"), C.BreathMouthMin);
			if (const TSharedPtr<FJsonObject> MA = BRData::Obj(J, TEXT("micro.amp")))
			{
				C.MicroAmp = ReadUnits(MA);
			}
			const FVector2D H01 = ReadRange(J, TEXT("micro.hz"), FVector2D(C.MicroHzA[0], C.MicroHzA[1]));
			C.MicroHzA[0] = static_cast<float>(H01.X); C.MicroHzA[1] = static_cast<float>(H01.Y);
			{
				const TSharedPtr<FJsonValue> HV = BRData::Get(J, TEXT("micro.hz"));
				const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
				if (HV.IsValid() && HV->TryGetArray(A) && A && A->Num() >= 3)
				{
					C.MicroHzA[2] = static_cast<float>((*A)[2]->AsNumber());
				}
			}
			C.TremorHz = N(TEXT("micro.tremorHz"), C.TremorHz); C.TremorAmp = N(TEXT("micro.tremorAmp"), C.TremorAmp);
			C.TremorFear = N(TEXT("micro.tremorFear"), C.TremorFear);
			if (const TSharedPtr<FJsonObject> VS = BRData::Obj(J, TEXT("variants")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : VS->Values)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (!KV.Key.StartsWith(TEXT("_")) && KV.Value.IsValid() && KV.Value->TryGetObject(O) && O)
					{
						const FVector L = BRData::Vec(*O, TEXT("eyeL"), FVector::ZeroVector);
						const FVector R = BRData::Vec(*O, TEXT("eyeR"), FVector::ZeroVector);
						if (!L.IsNearlyZero() && !R.IsNearlyZero())
						{
							C.EyeRefs.Add(FName(*KV.Key), TPair<FVector, FVector>(L, R));
						}
					}
				}
			}
		}
		GCfg = MoveTemp(C);
		return GCfg;
	}

	// cost counters (game thread only)
	static int64 GUpdates = 0;
	static double GSeconds = 0.0;
	static int32 GActive = 0;

	static float Smooth01(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	static float MinJerk(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * X * (10.f + X * (-15.f + 6.f * X));
	}

	/** probabilistic OR: combines independent action-unit contributions without exceeding 1 */
	static void OrInto(TArray<float>& Dst, const TArray<float>& P, float K)
	{
		if (K <= 0.f || P.Num() != Dst.Num())
		{
			return;
		}
		K = FMath::Min(K, 1.f);
		for (int32 c = 0; c < Dst.Num(); ++c)
		{
			const float A = FMath::Clamp(K * P[c], 0.f, 1.f);
			if (A > 0.f)
			{
				Dst[c] = 1.f - (1.f - Dst[c]) * (1.f - A);
			}
		}
	}

	static float LoudAt(const TArray<float>& L, float Ts)
	{
		if (L.Num() == 0)
		{
			return -1.f;
		}
		const float X = FMath::Max(0.f, Ts) * 30.f;
		const int32 I = FMath::FloorToInt(X);
		if (I >= L.Num() - 1)
		{
			return L.Last();
		}
		return FMath::Lerp(L[I], L[I + 1], X - static_cast<float>(I));
	}

	/** grapheme -> viseme id rules for br.face.Say (English-ish; a test track, VOICE supplies the real timelines) */
	static void SynthLine(const FString& Text, const FCfg& C, FBRVoiceLineInfo& Out)
	{
		Out.Category = TEXT("synthetic");
		Out.LineId = TEXT("br.face.Say");
		Out.Text = Text;
		Out.bVerbal = true;
		Out.Visemes.Reset();
		TArray<TPair<float, float>> LoudKeys;   // (time, loudness)
		const FString S = Text.ToLower();
		float Tc = 0.05f;
		auto Push = [&](uint8 V, float Dur, float Loud)
		{
			FBRViseme K;
			K.TimeS = Tc;
			K.Viseme = V;
			K.Weight = 1.f;
			if (Out.Visemes.Num() == 0 || Out.Visemes.Last().Viseme != V)
			{
				Out.Visemes.Add(K);
			}
			LoudKeys.Add(TPair<float, float>(Tc + Dur * 0.5f, Loud));
			Tc += Dur;
		};
		for (int32 i = 0; i < S.Len(); ++i)
		{
			const TCHAR Ch = S[i];
			const TCHAR Nx = i + 1 < S.Len() ? S[i + 1] : TEXT(' ');
			if ((Ch == 't' && Nx == 'h')) { Push(3, C.SynCons, 0.35f); ++i; continue; }
			if ((Ch == 's' || Ch == 'c') && Nx == 'h') { Push(6, C.SynCons * 1.2f, 0.4f); ++i; continue; }
			if (Ch == 'o' && (Nx == 'o' || Nx == 'u')) { Push(14, C.SynVowel, 0.85f); ++i; continue; }
			switch (Ch)
			{
			case 'p': case 'b': case 'm': Push(1, C.SynCons, 0.3f); break;
			case 'f': case 'v': Push(2, C.SynCons, 0.3f); break;
			case 't': case 'd': Push(4, C.SynCons, 0.35f); break;
			case 'k': case 'g': case 'q': case 'c': Push(5, C.SynCons, 0.35f); break;
			case 'j': Push(6, C.SynCons, 0.4f); break;
			case 's': case 'z': case 'x': Push(7, C.SynCons, 0.3f); break;
			case 'n': case 'l': Push(8, C.SynCons, 0.45f); break;
			case 'r': Push(9, C.SynCons, 0.5f); break;
			case 'a': Push(10, C.SynVowel, 1.f); break;
			case 'e': Push(11, C.SynVowel, 0.9f); break;
			case 'i': case 'y': Push(12, C.SynVowel, 0.85f); break;
			case 'o': Push(13, C.SynVowel, 0.95f); break;
			case 'u': case 'w': Push(14, C.SynVowel, 0.8f); break;
			case 'h': Push(10, C.SynCons * 0.7f, 0.25f); break;
			case ' ': Push(0, C.SynSpace, 0.05f); break;
			case ',': case '.': case '!': case '?': case ';': case ':': Push(0, C.SynPause, 0.f); break;
			default: break;
			}
		}
		Push(0, 0.1f, 0.f);
		Out.DurationS = Tc;
		const int32 NL = FMath::Max(1, FMath::CeilToInt(Tc * 30.f));
		Out.Loudness.SetNumZeroed(NL);
		for (int32 k = 0; k < NL; ++k)
		{
			const float Tk = k / 30.f;
			float L = 0.f, WSum = 0.f;
			for (const TPair<float, float>& Kp : LoudKeys)
			{
				const float W = FMath::Exp(-FMath::Abs(Tk - Kp.Key) / 0.04f);
				L += W * Kp.Value;
				WSum += W;
			}
			Out.Loudness[k] = WSum > 0.f ? FMath::Clamp(L / WSum, 0.f, 1.f) : 0.f;
		}
	}

	static FVector CameraLocation(UWorld* W, bool* bOutHas = nullptr)
	{
		APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
		if (PC && PC->PlayerCameraManager)
		{
			if (bOutHas) { *bOutHas = true; }
			return PC->PlayerCameraManager->GetCameraLocation();
		}
		if (bOutHas) { *bOutHas = false; }
		return FVector::ZeroVector;
	}
}

UBRFaceComponent::UBRFaceComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UBRFaceComponent::BeginPlay()
{
	Super::BeginPlay();
	Rng.Initialize(static_cast<int32>(GetTypeHash(GetOwner() ? GetOwner()->GetName() : GetName())) ^ 0x51F3A7);
	ExprCur.SetNumZeroed(BRFaceCh::Num);
	Applied.SetNumZeroed(BRFaceCh::Num);
	LipCur.SetNumZeroed(15);
	MicroPhase.SetNumUninitialized(BRFaceCh::Num * 3);
	for (float& P : MicroPhase)
	{
		P = Rng.FRandRange(0.f, 2.f * PI);
	}
	BreathPhase = Rng.FRandRange(0.f, 2.f * PI);
	ResolveLinks();
}

void UBRFaceComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UBRVoiceComponent* V = Voice.Get())
	{
		V->OnVoiceLine.Remove(VoiceHandle);
	}
	if (ABRHumanTarget* H = Human.Get())
	{
		H->OnWound.Remove(WoundHandle);
		H->OnDeath.Remove(DeathHandle);
		H->OnSever.Remove(SeverHandle);
	}
	if (bCounted)
	{
		BRFaceImpl::GActive = FMath::Max(0, BRFaceImpl::GActive - 1);
		bCounted = false;
	}
	Super::EndPlay(Reason);
}

void UBRFaceComponent::ResolveLinks()
{
	ABRHumanTarget* H = Cast<ABRHumanTarget>(GetOwner());
	if (!H)
	{
		bResolved = true;
		SetComponentTickEnabled(false);
		return;
	}
	const BRFaceImpl::FCfg& C = BRFaceImpl::Cfg();
	Human = H;
	VariantId = H->GetVariant();
	USkeletalMeshComponent* Face = H->FindSection(C.Section);
	if (!Face)
	{
		// any section whose mesh carries the ARKit jaw morph
		for (USkeletalMeshComponent* S : H->GetSections())
		{
			if (S && S->GetSkeletalMeshAsset() && S->GetSkeletalMeshAsset()->FindMorphTarget(TEXT("jawOpen")))
			{
				Face = S;
				break;
			}
		}
	}
	bRig = Face && Face->GetSkeletalMeshAsset() && Face->GetSkeletalMeshAsset()->FindMorphTarget(TEXT("jawOpen")) != nullptr;
	FaceMesh = Face;
	// W9 MHEXPR: a MetaHuman head (UBRMHFaceComponent, listed before this component in human.json) may replace this head;
	// without morph targets the component still ticks for it
	MHFace = H->FindComponentByClass<UBRMHFaceComponent>();
	bMHSearched = true;
	if (!bRig && MHFace.IsValid())
	{
		LinkLate();
		WoundHandle = H->OnWound.AddUObject(this, &UBRFaceComponent::HandleWound);
		DeathHandle = H->OnDeath.AddUObject(this, &UBRFaceComponent::HandleDeath);
		SeverHandle = H->OnSever.AddUObject(this, &UBRFaceComponent::HandleSever);
		const FVector HeadRef = H->WorldToRefPose(TEXT("head"), H->GetActorLocation());
		EyeRefL = HeadRef + FVector(C.EyeSideCm, C.EyeFwdCm, C.EyeUpCm);
		EyeRefR = HeadRef + FVector(-C.EyeSideCm, C.EyeFwdCm, C.EyeUpCm);
		bResolved = true;
		SetComponentTickInterval(0.25f);   // polls for the MetaHuman face; the MH path sets its own rate once it drives one
		UE_LOG(LogBRFace, Log, TEXT("BRFACE %s: no morph head; waiting for the MetaHuman face"), *H->GetName());
		return;
	}
	if (!bRig)
	{
		UE_LOG(LogBRFace, Log, TEXT("BRFACE %s: variant %s has no face morph targets (head %s): face animation off"), *H->GetName(),
		       *VariantId.ToString(), Face && Face->GetSkeletalMeshAsset() ? *Face->GetSkeletalMeshAsset()->GetName() : TEXT("none"));
		bResolved = true;
		SetComponentTickEnabled(false);
		return;
	}
	// morphs before the head follower's own tick (UpdateFollowerComponent reads MorphTargetCurves)
	Face->PrimaryComponentTick.AddPrerequisite(this, PrimaryComponentTick);
	LinkLate();
	WoundHandle = H->OnWound.AddUObject(this, &UBRFaceComponent::HandleWound);
	DeathHandle = H->OnDeath.AddUObject(this, &UBRFaceComponent::HandleDeath);
	SeverHandle = H->OnSever.AddUObject(this, &UBRFaceComponent::HandleSever);
	// eye centres (ref-pose component space, cm) from face.json "variants" (pipeline-measured); else from the head bone
	if (const TPair<FVector, FVector>* E = C.EyeRefs.Find(VariantId))
	{
		EyeRefL = E->Key;
		EyeRefR = E->Value;
	}
	else
	{
		const FVector HeadRef = H->WorldToRefPose(TEXT("head"), Face->GetSocketLocation(TEXT("head")));
		EyeRefL = HeadRef + FVector(C.EyeSideCm, C.EyeFwdCm, C.EyeUpCm);
		EyeRefR = HeadRef + FVector(-C.EyeSideCm, C.EyeFwdCm, C.EyeUpCm);
	}
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	NextBlinkAt = Now + Rng.FRandRange(0.3f, 3.0f);
	NextFixAt = Now + Rng.FRandRange(0.1f, 0.8f);
	bResolved = true;
	if (!bCounted)
	{
		++BRFaceImpl::GActive;
		bCounted = true;
	}
	// morphs per LOD (the reduced LODs keep the face only when the LOD settings remap the morph targets)
	FString PerLod;
	for (int32 Lod = 0; Lod < Face->GetSkeletalMeshAsset()->GetLODNum(); ++Lod)
	{
		int32 N = 0;
		for (const UMorphTarget* M : Face->GetSkeletalMeshAsset()->GetMorphTargets())
		{
			N += (M && M->HasDataForLOD(Lod)) ? 1 : 0;
		}
		PerLod += FString::Printf(TEXT("%s%d"), Lod ? TEXT("/") : TEXT(""), N);
	}
	UE_LOG(LogBRFace, Log, TEXT("BRFACE %s: face rig on %s (%d morphs, per LOD %s), brain %d voice %d, eyes L %s R %s"), *H->GetName(),
	       *Face->GetSkeletalMeshAsset()->GetName(), Face->GetSkeletalMeshAsset()->GetMorphTargets().Num(), *PerLod, Brain.IsValid() ? 1 : 0,
	       Voice.IsValid() ? 1 : 0, *EyeRefL.ToCompactString(), *EyeRefR.ToCompactString());
}

void UBRFaceComponent::LinkLate()
{
	// ABRHumanTarget creates the area components one by one while it begins play, so a component's BeginPlay runs before the
	// components listed after it exist: look the brain / voice up again on the first tick
	ABRHumanTarget* H = Human.Get();
	if (!H)
	{
		return;
	}
	if (!Brain.IsValid())
	{
		Brain = H->FindComponentByClass<UBRHumanBrainComponent>();
	}
	if (!Voice.IsValid())
	{
		Voice = H->FindComponentByClass<UBRVoiceComponent>();
		if (UBRVoiceComponent* V = Voice.Get())
		{
			VoiceHandle = V->OnVoiceLine.AddUObject(this, &UBRFaceComponent::HandleVoiceLine);
		}
	}
}

void UBRFaceComponent::SetAffectOverride(const FBRHumanAffect& Affect, float BlendS)
{
	bAffectOverride = true;
	OverrideAffect = Affect;
	OverrideBlendS = FMath::Max(0.01f, BlendS);
	OverrideSince = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
}

void UBRFaceComponent::ClearAffectOverride()
{
	bAffectOverride = false;
	ExprOverride = NAME_None;
}

bool UBRFaceComponent::SetExpressionOverride(FName Expression, float Intensity, float BlendS)
{
	if (Expression.IsNone() || Expression == TEXT("clear") || Expression == TEXT("off"))
	{
		ExprOverride = NAME_None;
		return true;
	}
	const BRFaceImpl::FCfg& C = BRFaceImpl::Cfg();
	if (Expression != TEXT("neutral") && !C.Expr.Contains(Expression) && !(bMHDrive && BRFaceMH::HasPreset(Expression)))
	{
		return false;
	}
	ExprOverride = Expression;
	ExprOverrideK = FMath::Clamp(Intensity, 0.f, 1.5f);
	OverrideBlendS = FMath::Max(0.01f, BlendS);
	return true;
}

void UBRFaceComponent::SetLookOverride(const FVector& WorldPoint)
{
	bLookOverride = !WorldPoint.IsNearlyZero();
	LookOverride = WorldPoint;
}

void UBRFaceComponent::SetMorphOverride(FName Morph, float Weight)
{
	if (Weight < 0.f)
	{
		MorphOverrides.Remove(Morph);
	}
	else
	{
		MorphOverrides.Add(Morph, FMath::Clamp(Weight, 0.f, 1.f));
	}
}

void UBRFaceComponent::ForceBlink()
{
	BlinkStart = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	BlinkAmp = 1.f;
}

void UBRFaceComponent::SayText(const FString& Text)
{
	FBRVoiceLineInfo L;
	BRFaceImpl::SynthLine(Text, BRFaceImpl::Cfg(), L);
	PlayLine(L);
}

void UBRFaceComponent::HandleVoiceLine(const FBRVoiceLineInfo& Line)
{
	PlayLine(Line);
}

void UBRFaceComponent::PlayLine(const FBRVoiceLineInfo& Line)
{
	CurLine = Line;
	CurLine.Visemes.Sort([](const FBRViseme& A, const FBRViseme& B) { return A.TimeS < B.TimeS; });
	LineStart = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	bLineActive = CurLine.DurationS > 0.f || CurLine.Visemes.Num() > 0;
	if (CurLine.DurationS <= 0.f && CurLine.Visemes.Num() > 0)
	{
		CurLine.DurationS = CurLine.Visemes.Last().TimeS + 0.15f;
	}
}

void UBRFaceComponent::HandleWound(const FBRWoundEvent& W)
{
	FallbackPain = FMath::Max(FallbackPain, BRFaceImpl::Cfg().FallbackWoundPain);
	FallbackShock = BRFaceImpl::Cfg().FallbackShockOnHit;
	// W9 MHEXPR: time + severity of the last hit (stunned face, distress kick, defensive blink in the MetaHuman path)
	LastWoundAt = GetWorld() ? GetWorld()->GetTimeSeconds() : W.Time;
	LastWoundSeverity = W.bCNS ? 1.f : FMath::Clamp(W.DepositedJ / 800.f, 0.2f, 1.f);
	ForceBlink();   // defensive blink with the startle (Landis & Hunt 1939: the blink leads the startle pattern)
}

void UBRFaceComponent::HandleDeath()
{
	if (!bDeadLatched)
	{
		DeathAt = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;   // W9 MHEXPR: post-mortem skin / pupil clocks
	}
	bDeadLatched = true;
	if (const ABRHumanTarget* H = Human.Get())
	{
		bCnsDeath = H->Vitals.IncapCause == TEXT("cns");
	}
	bLineActive = false;
}

void UBRFaceComponent::HandleSever(FName Joint, USkeletalMeshComponent* Part)
{
	if (Joint != TEXT("neck"))
	{
		return;
	}
	// a severed head: slack face (dead preset) once on the severed piece if it carries the morphs (Sev/SKM_BRH_<v>_head_sev)
	const BRFaceImpl::FCfg& C = BRFaceImpl::Cfg();
	if (Part && Part->GetSkeletalMeshAsset() && Part->GetSkeletalMeshAsset()->FindMorphTarget(TEXT("jawOpen")))
	{
		if (const TArray<float>* Dead = C.Expr.Find(TEXT("dead")))
		{
			const TArray<FName>& Names = BRFaceImpl::ChNames();
			for (int32 c = 0; c < BRFaceCh::Num; ++c)
			{
				const float V = (*Dead)[c];
				if (V > 0.f)
				{
					Part->SetMorphTarget(Names[c], V, true);
				}
			}
		}
	}
	if (!bDeadLatched)
	{
		DeathAt = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	}
	bDeadLatched = true;
	bLineActive = false;
}

void UBRFaceComponent::StartSaccade(const FVector2D& To, double Now)
{
	const BRFaceImpl::FCfg& C = BRFaceImpl::Cfg();
	SaccFrom = GazeCur;
	SaccTo = To;
	SaccStart = Now;
	const float Amp = static_cast<float>((To - GazeCur).Size());
	SaccDurS = (C.SaccBaseMs + C.SaccMsPerDeg * Amp) * 0.001f;   // main sequence (Carpenter 1988)
	if (Amp > C.SaccBlinkDeg && Rng.FRand() < C.SaccBlinkChance && Now - BlinkStart > 0.4)
	{
		BlinkStart = Now;   // gaze-evoked blink (Evinger et al. 1994)
		BlinkAmp = 1.f;
	}
}

void UBRFaceComponent::ScheduleBlink(double Now, float RatePerMin)
{
	const BRFaceImpl::FCfg& C = BRFaceImpl::Cfg();
	const float Rate = FMath::Max(1.f, RatePerMin) / 60.f;
	const float U = FMath::Max(1e-4f, Rng.FRand());
	NextBlinkAt = Now + C.BlinkMinGap + (-FMath::Loge(U) / Rate);
}

float UBRFaceComponent::GetMorphWeight(FName Morph) const
{
	const TArray<FName>& Names = BRFaceImpl::ChNames();
	const int32 I = Names.IndexOfByKey(Morph);
	return Applied.IsValidIndex(I) ? Applied[I] : 0.f;
}

bool UBRFaceComponent::GetFaceFrame(FVector& OutCenter, FVector& OutForward) const
{
	const ABRHumanTarget* H = Human.Get();
	if (!H || !(bRig || bMHDrive))
	{
		return false;
	}
	const FVector Mid = 0.5 * (EyeRefL + EyeRefR);
	const FVector P0 = H->RefPoseToWorld(TEXT("head"), Mid);
	OutCenter = H->RefPoseToWorld(TEXT("head"), Mid + FVector(0.0, 1.5, -2.5));
	OutForward = (H->RefPoseToWorld(TEXT("head"), Mid + FVector(0.0, 50.0, 0.0)) - P0).GetSafeNormal();
	return !OutForward.IsNearlyZero();
}

FString UBRFaceComponent::ProbeLook(const FVector& World) const
{
	const ABRHumanTarget* H = Human.Get();
	if (!H || !(bRig || bMHDrive))
	{
		return TEXT("no rig");
	}
	const FVector P = H->WorldToRefPose(TEXT("head"), World);
	const FVector Mid = 0.5 * (EyeRefL + EyeRefR);
	const FVector D = P - Mid;
	const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(D.X, FMath::Max(1.0, D.Y)));
	const double Pitch = FMath::RadiansToDegrees(FMath::Atan2(D.Z, FMath::Sqrt(D.X * D.X + D.Y * D.Y)));
	const FVector EyeW = H->RefPoseToWorld(TEXT("head"), Mid);
	return FString::Printf(TEXT("world %s -> ref %s, eyes ref %s world %s, d %s, yaw %.1f pitch %.1f"), *World.ToCompactString(),
	                       *P.ToCompactString(), *Mid.ToCompactString(), *EyeW.ToCompactString(), *D.ToCompactString(), Yaw, Pitch);
}

void UBRFaceComponent::GetCostStats(int64& OutUpdates, double& OutSeconds, int32& OutActive)
{
	OutUpdates = BRFaceImpl::GUpdates;
	OutSeconds = BRFaceImpl::GSeconds;
	OutActive = BRFaceImpl::GActive;
}

void UBRFaceComponent::ResetCostStats()
{
	BRFaceImpl::GUpdates = 0;
	BRFaceImpl::GSeconds = 0.0;
}

FString UBRFaceComponent::Describe() const
{
	const ABRHumanTarget* H = Human.Get();
	FString Top;
	TArray<TPair<float, int32>> Order;
	for (int32 c = 0; c < Applied.Num(); ++c)
	{
		if (Applied[c] > 0.05f)
		{
			Order.Add(TPair<float, int32>(Applied[c], c));
		}
	}
	Order.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key > B.Key; });
	for (int32 i = 0; i < FMath::Min(6, Order.Num()); ++i)
	{
		Top += FString::Printf(TEXT(" %s=%.2f"), BRFaceImpl::GChName[Order[i].Value], Order[i].Key);
	}
	const FString Base = FString::Printf(TEXT("%s variant=%s rig=%d expr=%s line=%d gaze=(%.1f,%.1f) overflow=%.1f dead=%d tick=%.3fs top:%s"),
	                       H ? *H->GetName() : TEXT("?"), *VariantId.ToString(), bRig ? 1 : 0,
	                       ExprOverride.IsNone() ? TEXT("auto") : *ExprOverride.ToString(), bLineActive ? 1 : 0, GazeCur.X, GazeCur.Y,
	                       GazeOverflowDeg, bDeadLatched ? 1 : 0, PrimaryComponentTick.TickInterval, *Top);
	return bMHDrive ? Base + TEXT(" | ") + DescribeMH() : Base;   // W9 MHEXPR
}

void UBRFaceComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!bResolved)
	{
		ResolveLinks();
	}
	if (!bLateLinked && (bRig || MHFace.IsValid()))
	{
		bLateLinked = true;
		LinkLate();
		UE_LOG(LogBRFace, Log, TEXT("BRFACE %s: links brain %d voice %d"), Human.IsValid() ? *Human->GetName() : TEXT("?"), Brain.IsValid() ? 1 : 0,
		       Voice.IsValid() ? 1 : 0);
	}
	// W9 MHEXPR: a live MetaHuman head is driven in rig-control space (BRFaceMH); the morph path below stays as it was
	if (CheckMH())
	{
		const BRFaceImpl::FCfg& MC = BRFaceImpl::Cfg();
		UBRMHFaceComponent* M = MHFace.Get();
		USkeletalMeshComponent* MF = M ? M->GetFaceMesh() : nullptr;
		if (!MC.bEnabled || !MF)
		{
			return;
		}
		if (M->IsHeadHidden() || !MF->IsVisible() || !MF->IsRegistered())
		{
			SetComponentTickInterval(0.5f);   // decapitated / cranial destruction: nothing to show
			return;
		}
		UWorld* MW = GetWorld();
		bool bMCam = false;
		const FVector MCam = BRFaceImpl::CameraLocation(MW, &bMCam);
		const float MDist = bMCam ? static_cast<float>(FVector::Dist(MCam, MF->GetComponentLocation())) * 0.01f : 0.f;
		float MInt = 0.f;
		if (MDist > MC.FreezeM) { MInt = 0.5f; }
		else if (MDist > MC.M10) { MInt = 0.1f; }
		else if (MDist > MC.M30) { MInt = 1.f / 30.f; }
		else if (MDist > MC.FullM) { MInt = 1.f / 45.f; }
		if (bMCam && !MF->WasRecentlyRendered(0.5f))
		{
			MInt = FMath::Max(MInt, 1.f / FMath::Max(0.5f, MC.HiddenHz));
		}
		if (!FMath::IsNearlyEqual(PrimaryComponentTick.TickInterval, MInt))
		{
			SetComponentTickInterval(MInt);
		}
		const double MNow = MW ? MW->GetTimeSeconds() : 0.0;
		const float MDt = LastUpdate < 0.0 ? 1.f / 60.f : FMath::Clamp(static_cast<float>(MNow - LastUpdate), 0.f, 0.5f);
		LastUpdate = MNow;
		if (MDist > MC.FreezeM)
		{
			return;
		}
		const double MT0 = FPlatformTime::Seconds();
		UpdateFaceMH(MDt, MDist);
		BRFaceImpl::GSeconds += FPlatformTime::Seconds() - MT0;
		++BRFaceImpl::GUpdates;
		return;
	}
	USkeletalMeshComponent* Face = FaceMesh.Get();
	if (!bRig || !Face)
	{
		return;
	}
	const BRFaceImpl::FCfg& C = BRFaceImpl::Cfg();
	if (!C.bEnabled)
	{
		return;
	}
	if (!Face->IsVisible() || !Face->IsRegistered())
	{
		SetComponentTickInterval(0.5f);   // head hidden (severed): nothing to show
		return;
	}
	UWorld* W = GetWorld();
	bool bHasCam = false;
	const FVector Cam = BRFaceImpl::CameraLocation(W, &bHasCam);
	const float DistM = bHasCam ? static_cast<float>(FVector::Dist(Cam, Face->GetComponentLocation())) * 0.01f : 0.f;
	float Interval = 0.f;
	if (DistM > C.FreezeM)
	{
		Interval = 0.5f;   // frozen: only the cheap check runs
	}
	else if (DistM > C.M10)
	{
		Interval = 0.1f;
	}
	else if (DistM > C.M30)
	{
		Interval = 1.f / 30.f;
	}
	else if (DistM > C.FullM)
	{
		Interval = 1.f / 45.f;
	}
	if (bHasCam && !Face->WasRecentlyRendered(0.5f))
	{
		Interval = FMath::Max(Interval, 1.f / FMath::Max(0.5f, C.HiddenHz));
	}
	if (!FMath::IsNearlyEqual(PrimaryComponentTick.TickInterval, Interval))
	{
		SetComponentTickInterval(Interval);
	}
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	const float Dt = LastUpdate < 0.0 ? 1.f / 60.f : FMath::Clamp(static_cast<float>(Now - LastUpdate), 0.f, 0.5f);
	LastUpdate = Now;
	if (DistM > C.FreezeM)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	UpdateFace(Dt, DistM);
	BRFaceImpl::GSeconds += FPlatformTime::Seconds() - T0;
	++BRFaceImpl::GUpdates;
}

void UBRFaceComponent::UpdateFace(float Dt, float DistM)
{
	using namespace BRFaceImpl;
	using namespace BRFaceCh;
	const FCfg& C = Cfg();
	USkeletalMeshComponent* Face = FaceMesh.Get();
	ABRHumanTarget* H = Human.Get();
	if (!Face || !H)
	{
		return;
	}
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	const float Tn = static_cast<float>(FMath::Fmod(Now, 3600.0));

	// ── inputs: affect + state (brain), vitals fallback ─────────────────────────────────────────────────────────────
	FBRHumanAffect A;
	EBRHumanState State = EBRHumanState::Calm;
	FVector LookWorld = FVector::ZeroVector;
	const UBRHumanBrainComponent* B = Brain.Get();
	bool bBrainLive = false;
	if (B)
	{
		A = B->GetAffect();
		State = B->GetState();
		LookWorld = B->GetLookTarget();
		bBrainLive = !LookWorld.IsNearlyZero() || State != EBRHumanState::Calm || A.Fear > 0.f || A.Pain > 0.f || A.Shock > 0.f || A.Exertion > 0.f;
	}
	FallbackPain *= FMath::Exp(-Dt / FMath::Max(0.1f, C.FallbackPainDecayS));
	FallbackShock *= FMath::Exp(-Dt / FMath::Max(0.05f, C.ShockDecayS));
	if (!bBrainLive)
	{
		A.Pain = FMath::Max(A.Pain, FallbackPain);
		A.Shock = FMath::Max(A.Shock, FallbackShock);
		A.Fear = FMath::Max(A.Fear, FallbackPain * 0.5f);
	}
	// consciousness: the lower of the brain's and the vitals' (a stub brain must not keep a dead face alive)
	float VitalsConsc = 1.f;
	switch (H->Vitals.State)
	{
	case EBRConsciousness::Impaired: VitalsConsc = 0.6f; break;
	case EBRConsciousness::Unconscious: VitalsConsc = 0.08f; break;
	case EBRConsciousness::Dead: VitalsConsc = 0.f; break;
	default: break;
	}
	const bool bDead = bDeadLatched || H->Vitals.State == EBRConsciousness::Dead || State == EBRHumanState::Dead;
	const bool bUnconscious = !bDead && (H->Vitals.State == EBRConsciousness::Unconscious || State == EBRHumanState::Unconscious);
	if (bDead && !bDeadLatched)
	{
		HandleDeath();
	}
	float Consc = FMath::Min(A.Consciousness, VitalsConsc);
	if (bAffectOverride)
	{
		const float U = Smooth01(static_cast<float>((Now - OverrideSince) / OverrideBlendS));
		A.Fear = FMath::Lerp(A.Fear, OverrideAffect.Fear, U);
		A.Pain = FMath::Lerp(A.Pain, OverrideAffect.Pain, U);
		A.Anger = FMath::Lerp(A.Anger, OverrideAffect.Anger, U);
		A.Shock = FMath::Lerp(A.Shock, OverrideAffect.Shock, U);
		A.Exertion = FMath::Lerp(A.Exertion, OverrideAffect.Exertion, U);
		Consc = FMath::Lerp(Consc, OverrideAffect.Consciousness, U);
	}
	bool bSlackDead = bDead && !bAffectOverride;
	bool bSlackUnc = bUnconscious && !bAffectOverride;
	const bool bOverrideExpr = !ExprOverride.IsNone();
	if (bOverrideExpr)
	{
		bSlackDead = ExprOverride == TEXT("dead");
		bSlackUnc = ExprOverride == TEXT("unconscious");
	}
	const bool bAwake = !bSlackDead && !bSlackUnc;
	const float Awake = bAwake ? Smooth01(Consc / 0.5f) : 0.f;

	// ── 1. expression layer target ──────────────────────────────────────────────────────────────────────────────────
	TArray<float> Tgt;
	Tgt.SetNumZeroed(BRFaceCh::Num);
	auto Preset = [&C](const TCHAR* Name) -> const TArray<float>* { return C.Expr.Find(FName(Name)); };
	float KFear = 0.f, KExert = 0.f;
	if (bOverrideExpr)
	{
		if (const TArray<float>* P = C.Expr.Find(ExprOverride))
		{
			OrInto(Tgt, *P, ExprOverrideK);
		}
		if (ExprOverride == TEXT("fear") || ExprOverride == TEXT("plead") || ExprOverride == TEXT("cower"))
		{
			KFear = ExprOverrideK;
			if (ExprOverride == TEXT("plead"))
			{
				if (const TArray<float>* P = Preset(TEXT("fear")))
				{
					OrInto(Tgt, *P, 0.75f * ExprOverrideK);   // pleading = fear + the imploring brow (brief)
				}
			}
		}
		if (ExprOverride == TEXT("exertion"))
		{
			KExert = ExprOverrideK;
		}
	}
	else if (bAwake)
	{
		const float Pain = FMath::Clamp(A.Pain, 0.f, 1.f);
		const float KPain = C.PainGain * FMath::Pow(Pain, C.PainGamma);
		KFear = C.FearGain * FMath::Pow(FMath::Clamp(A.Fear, 0.f, 1.f), C.FearGamma) * (1.f - C.PainDampsFear * Pain);
		const float KShock = C.ShockGain * FMath::Clamp(A.Shock, 0.f, 1.f);
		const float KAnger = C.AngerGain * FMath::Clamp(A.Anger, 0.f, 1.f);
		KExert = C.ExertionGain * FMath::Clamp(A.Exertion, 0.f, 1.f);
		float KPlead = 0.f, KCower = 0.f;
		if (State == EBRHumanState::Surrender)
		{
			KPlead = C.PleadSurrender * FMath::Max(A.Fear, C.PleadFearMin);
		}
		else if (State == EBRHumanState::Pleading)
		{
			KPlead = C.PleadPleading * FMath::Max(A.Fear, C.PleadFearMin);
		}
		else if (State == EBRHumanState::Cowering)
		{
			KCower = C.CowerState * FMath::Max(A.Fear, 0.5f);
		}
		if (const TArray<float>* P = Preset(TEXT("fear"))) { OrInto(Tgt, *P, KFear); }
		if (const TArray<float>* P = Preset(TEXT("shock"))) { OrInto(Tgt, *P, KShock); }
		if (const TArray<float>* P = Preset(TEXT("pain"))) { OrInto(Tgt, *P, KPain); }
		if (const TArray<float>* P = Preset(TEXT("plead"))) { OrInto(Tgt, *P, KPlead); }
		if (const TArray<float>* P = Preset(TEXT("anger"))) { OrInto(Tgt, *P, KAnger); }
		if (const TArray<float>* P = Preset(TEXT("exertion"))) { OrInto(Tgt, *P, KExert); }
		if (const TArray<float>* P = Preset(TEXT("cower"))) { OrInto(Tgt, *P, KCower); }
		for (float& V : Tgt)
		{
			V *= Awake;
		}
	}
	if (!bOverrideExpr && bSlackDead)
	{
		if (const TArray<float>* P = Preset(TEXT("dead"))) { OrInto(Tgt, *P, 1.f); }
	}
	else if (!bOverrideExpr && bSlackUnc)
	{
		if (const TArray<float>* P = Preset(TEXT("unconscious"))) { OrInto(Tgt, *P, 1.f); }
	}

	// ── 2. breathing + micro-motion (on the target, so they pass the same lag) ──────────────────────────────────────
	if (bAwake)
	{
		const float Drive = FMath::Max(KExert, 0.5f * KFear);
		const float Rate = FMath::Lerp(C.BreathRest, C.BreathMax, FMath::Clamp(Drive, 0.f, 1.f));
		BreathPhase = FMath::Fmod(BreathPhase + 2.f * PI * Rate / 60.f * Dt, 2.f * PI);
		const float S = FMath::Sin(BreathPhase);
		if (KExert > C.BreathMouthMin)
		{
			const float K = (KExert - C.BreathMouthMin) / FMath::Max(0.05f, 1.f - C.BreathMouthMin);
			Tgt[jawOpen] = FMath::Max(Tgt[jawOpen], C.BreathJaw * K * (0.6f + 0.4f * S));
		}
		const float Flare = C.BreathNostril * (0.2f + Drive) * FMath::Max(0.f, S);
		Tgt[noseSneerLeft] = FMath::Max(Tgt[noseSneerLeft], Flare);
		Tgt[noseSneerRight] = FMath::Max(Tgt[noseSneerRight], Flare);
	}

	// first-order lag (attack / release); a dying face relaxes with the death time constant (CNS: almost at once)
	{
		const float Relax = bSlackDead ? (bCnsDeath ? C.CnsRelaxS : C.DeathRelaxS) : C.ReleaseS;
		const float Attack = bOverrideExpr ? FMath::Max(0.02f, OverrideBlendS * 0.4f) : C.AttackS;
		const float KA = 1.f - FMath::Exp(-Dt / FMath::Max(0.01f, Attack));
		const float KR = 1.f - FMath::Exp(-Dt / FMath::Max(0.01f, bSlackDead ? Relax : FMath::Max(Relax, bOverrideExpr ? OverrideBlendS * 0.4f : 0.f)));
		for (int32 c = 0; c < BRFaceCh::Num; ++c)
		{
			ExprCur[c] += (Tgt[c] - ExprCur[c]) * (Tgt[c] > ExprCur[c] ? KA : KR);
		}
	}
	TArray<float> F = ExprCur;

	if (bAwake && DistM <= C.MicroMaxM)
	{
		for (int32 c = 0; c < BRFaceCh::Num; ++c)
		{
			const float Amp = C.MicroAmp.IsValidIndex(c) ? C.MicroAmp[c] : 0.f;
			if (Amp <= 0.f)
			{
				continue;
			}
			const float* Ph = &MicroPhase[c * 3];
			const float N = (FMath::Sin(2.f * PI * C.MicroHzA[0] * Tn + Ph[0]) + 0.6f * FMath::Sin(2.f * PI * C.MicroHzA[1] * Tn + Ph[1]) +
			                 0.35f * FMath::Sin(2.f * PI * C.MicroHzA[2] * Tn + Ph[2])) / 1.95f;
			F[c] += Amp * (0.5f + 0.5f * N);
		}
		if (KFear > C.TremorFear)
		{
			const float K = C.TremorAmp * (KFear - C.TremorFear) / FMath::Max(0.05f, 1.f - C.TremorFear);
			const float Tr = 0.5f + 0.5f * FMath::Sin(2.f * PI * C.TremorHz * Tn + MicroPhase[0]);
			F[mouthStretchLeft] += K * Tr;
			F[mouthStretchRight] += K * Tr;
			F[mouthShrugLower] += 0.6f * K * (1.f - Tr);
		}
	}

	// ── 3. lip sync ─────────────────────────────────────────────────────────────────────────────────────────────────
	bTalking = false;
	TArray<float> LipTarget;
	LipTarget.SetNumZeroed(15);
	TArray<float> NV;
	NV.SetNumZeroed(BRFaceCh::Num);
	float LineLoud = 0.f;
	if (bLineActive)
	{
		float Tl = static_cast<float>(Now - LineStart);
		// sync to VOICE's audio clock while its line plays (pauses, hitches)
		if (const UBRVoiceComponent* V = Voice.Get())
		{
			if (V->IsSpeaking() && V->GetCurrentLine().LineId == CurLine.LineId && !CurLine.LineId.IsNone())
			{
				const float Pt = V->GetPlaybackTime();
				if (Pt >= 0.f)
				{
					Tl = Pt;
				}
			}
		}
		// agonal gasps / moans (non-verbal) still move the jaw of an unconscious person; death or speech while unconscious ends it
		if (Tl > CurLine.DurationS + 0.2f || bSlackDead || (!bAwake && CurLine.bVerbal))
		{
			bLineActive = false;
		}
		else if (DistM <= C.LipsMaxM)
		{
			const float Env = Smooth01(Tl / 0.06f) * Smooth01((CurLine.DurationS - Tl) / 0.08f + 0.f);
			float Loud = LoudAt(CurLine.Loudness, Tl);
			const bool bHasLoud = Loud >= 0.f;
			if (!bHasLoud)
			{
				Loud = 0.6f + 0.15f * FMath::Sin(2.f * PI * 4.3f * Tl);
			}
			if (CurLine.bVerbal && CurLine.Visemes.Num() > 0)
			{
				bTalking = true;
				const float Te = Tl + C.LipLead;
				float Dom[15] = {0.f};
				float Sum = C.RestBias;
				const int32 NK = CurLine.Visemes.Num();
				for (int32 k = 0; k < NK; ++k)
				{
					const FBRViseme& K = CurLine.Visemes[k];
					const float End = k + 1 < NK ? CurLine.Visemes[k + 1].TimeS : K.TimeS + 0.12f;
					const float Mid = 0.5f * (K.TimeS + End);
					const float HalfLen = FMath::Max(0.f, 0.5f * (End - K.TimeS));
					const float Off = FMath::Max(0.f, FMath::Abs(Te - Mid) - HalfLen * 0.5f);
					if (Off > C.LipWindow)
					{
						continue;
					}
					const int32 V = FMath::Clamp<int32>(K.Viseme, 0, 14);
					const float D = C.Dominance[V] * FMath::Max(0.f, K.Weight) * FMath::Exp(-Off / FMath::Max(0.005f, C.LipTau));
					Dom[V] += D;
					Sum += D;
				}
				const float Amp = (C.AmpBase + C.AmpLoud * FMath::Clamp(Loud, 0.f, 1.f)) * Env;
				LineLoud = FMath::Clamp(Loud, 0.f, 1.f) * Env;
				for (int32 v = 1; v < 15; ++v)
				{
					LipTarget[v] = Sum > 0.f ? FMath::Clamp(Dom[v] / Sum * Amp, 0.f, 1.f) : 0.f;
				}
			}
			else
			{
				const FNonVerbal* P = C.NonVerbal.Find(CurLine.Category);
				if (!P)
				{
					P = C.NonVerbal.Find(TEXT("default"));
				}
				if (P)
				{
					for (int32 c = 0; c < BRFaceCh::Num; ++c)
					{
						NV[c] = FMath::Clamp((P->Base[c] + P->Gain[c] * FMath::Clamp(Loud, 0.f, 1.f)) * Env, 0.f, 1.f);
					}
				}
			}
		}
	}
	{
		const float KL = 1.f - FMath::Exp(-Dt / FMath::Max(0.005f, C.LipsS));
		float Activity = 0.f;
		for (int32 v = 0; v < 15; ++v)
		{
			LipCur[v] += (LipTarget[v] - LipCur[v]) * KL;
			Activity += LipCur[v];
		}
		Activity = FMath::Clamp(Activity, 0.f, 1.f);
		if (Activity > 0.f)
		{
			// speech owns the mouth: duck the expression's mouth / jaw units, keep the upper face
			const float Duck = 1.f - C.ExprMouthDuck * Activity;
			for (int32 c = jawForward; c <= tongueOut; ++c)
			{
				if (c == noseSneerLeft || c == noseSneerRight)
				{
					continue;
				}
				F[c] *= Duck;
			}
		}
		for (int32 v = 1; v < 15; ++v)
		{
			F[vSil + v] = FMath::Max(F[vSil + v], LipCur[v]);
		}
		// loud open vowels drop the jaw further (a shouted 'please' opens wider than a spoken one)
		const float VowelAct = FMath::Clamp(LipCur[10] + LipCur[11] + LipCur[12] + LipCur[13] + LipCur[14], 0.f, 1.f);
		if (VowelAct > 0.f && LineLoud > 0.f)
		{
			F[jawOpen] = 1.f - (1.f - FMath::Clamp(F[jawOpen], 0.f, 1.f)) * (1.f - C.JawLoud * LineLoud * VowelAct);
		}
		for (int32 c = 0; c < BRFaceCh::Num; ++c)
		{
			if (NV[c] > 0.f)
			{
				F[c] = 1.f - (1.f - FMath::Clamp(F[c], 0.f, 1.f)) * (1.f - NV[c]);
			}
		}
	}

	// ── 4. gaze ─────────────────────────────────────────────────────────────────────────────────────────────────────
	float LookDownW = 0.f, LookUpW = 0.f;
	if (bAwake)
	{
		const FVector LW = bLookOverride ? LookOverride : LookWorld;
		const bool bTarget = !LW.IsNearlyZero();
		auto EyeAngles = [](const FVector& D) -> FVector2D
		{
			const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(D.X), static_cast<float>(FMath::Max(1.0, D.Y))));
			const float Pitch = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(D.Z), static_cast<float>(FMath::Sqrt(D.X * D.X + D.Y * D.Y))));
			return FVector2D(Yaw, Pitch);
		};
		FVector2D DesL(0, 0), DesR(0, 0);
		float TargetDistCm = C.AheadCm;
		if (bTarget)
		{
			const FVector P = H->WorldToRefPose(TEXT("head"), LW);
			DesL = EyeAngles(P - EyeRefL);
			DesR = EyeAngles(P - EyeRefR);
			TargetDistCm = static_cast<float>(FVector::Dist(P, 0.5 * (EyeRefL + EyeRefR)));
		}
		const FVector2D Cyc = 0.5 * (DesL + DesR);
		// fixation scheduler: facial scan on a person (eyes / mouth), scatter by arousal, calm aversion
		const float Arousal = FMath::Clamp(FMath::Max(KFear, FMath::Max(A.Shock, A.Pain)), 0.f, 1.f);
		if (Now >= NextFixAt)
		{
			const FVector2D Fix = FMath::Lerp(C.FixCalm, C.FixAfraid, Arousal);
			NextFixAt = Now + Rng.FRandRange(static_cast<float>(Fix.X), static_cast<float>(Fix.Y));
			const float Scatter = FMath::Lerp(C.ScanCalmDeg, C.ScanAfraidDeg, Arousal) * (bTarget ? 1.f : 3.f);
			FVector2D Off(Rng.FRandRange(-Scatter, Scatter), Rng.FRandRange(-Scatter, Scatter) * 0.6f);
			bAverted = false;
			if (bTarget)
			{
				const float Pick = Rng.FRand();
				const float Dd = FMath::Max(30.f, TargetDistCm);
				if (Pick < 0.35f)
				{
					Off.X += FMath::RadiansToDegrees(FMath::Atan(C.FaceScanCm.X / Dd));   // one eye
				}
				else if (Pick < 0.7f)
				{
					Off.X -= FMath::RadiansToDegrees(FMath::Atan(C.FaceScanCm.X / Dd));   // the other eye
				}
				else if (Pick < 0.85f)
				{
					Off.Y -= FMath::RadiansToDegrees(FMath::Atan(C.FaceScanCm.Y / Dd));   // mouth
				}
				if (Arousal < 0.3f && Rng.FRand() < C.AversionChance)
				{
					const float Av = Rng.FRandRange(static_cast<float>(C.AversionDeg.X), static_cast<float>(C.AversionDeg.Y));
					const float Ang = Rng.FRandRange(-0.9f * PI, -0.1f * PI);   // sideways / down
					Off += FVector2D(FMath::Cos(Ang) * Av * (Rng.FRand() < 0.5f ? 1.f : -1.f), FMath::Sin(Ang) * Av * 0.6f);
					bAverted = true;
				}
			}
			ScanOffsetDeg = Off;
		}
		FVector2D Want = Cyc + ScanOffsetDeg;
		const float YawLim = FMath::Min(C.OutDeg, C.InDeg);
		const FVector2D Clamped(FMath::Clamp<double>(Want.X, -YawLim, YawLim), FMath::Clamp<double>(Want.Y, -C.DownDeg, C.UpDeg));
		GazeOverflowDeg = static_cast<float>((Cyc - FVector2D(FMath::Clamp<double>(Cyc.X, -YawLim, YawLim), FMath::Clamp<double>(Cyc.Y, -C.DownDeg, C.UpDeg))).Size());
		Want = Clamped;
		const bool bInSacc = Now - SaccStart < SaccDurS;
		if (bInSacc)
		{
			GazeCur = FMath::Lerp(SaccFrom, SaccTo, MinJerk(static_cast<float>((Now - SaccStart) / FMath::Max(0.005f, SaccDurS))));
		}
		else if ((Want - GazeCur).Size() > 1.2f)
		{
			StartSaccade(Want, Now);
		}
		else
		{
			// smooth pursuit / drift toward the fixation point
			GazeCur += (Want - GazeCur) * (1.f - FMath::Exp(-Dt / 0.09f));
		}
		const FVector2D Micro(C.MicroDeg * FMath::Sin(2.f * PI * C.MicroHz * Tn + MicroPhase[3]),
		                      C.MicroDeg * FMath::Sin(2.f * PI * C.MicroHz * 1.37f * Tn + MicroPhase[4]));
		// per-eye: the cyclopean direction + each eye's own vergence (near targets converge the eyes)
		const FVector2D VergL = bTarget ? DesL - Cyc : FVector2D::ZeroVector;
		const FVector2D VergR = bTarget ? DesR - Cyc : FVector2D::ZeroVector;
		const FVector2D GL = GazeCur + Micro + VergL;
		const FVector2D GR = GazeCur + Micro + VergR;
		auto Put = [&F, &C](const FVector2D& G, int32 OutCh, int32 InCh, bool bLeft, int32 UpCh, int32 DownCh)
		{
			// +yaw = toward the person's left: the left eye looks OUT, the right eye looks IN
			const float Yaw = static_cast<float>(G.X);
			const float Pitch = static_cast<float>(G.Y);
			if ((Yaw > 0.f) == bLeft)
			{
				F[OutCh] = FMath::Max(F[OutCh], FMath::Abs(Yaw) / C.OutDeg);
			}
			else
			{
				F[InCh] = FMath::Max(F[InCh], FMath::Abs(Yaw) / C.InDeg);
			}
			if (Pitch > 0.f)
			{
				F[UpCh] = FMath::Max(F[UpCh], Pitch / C.UpDeg);
			}
			else
			{
				F[DownCh] = FMath::Max(F[DownCh], -Pitch / C.DownDeg);
			}
		};
		Put(GL, eyeLookOutLeft, eyeLookInLeft, true, eyeLookUpLeft, eyeLookDownLeft);
		Put(GR, eyeLookOutRight, eyeLookInRight, false, eyeLookUpRight, eyeLookDownRight);
		LookDownW = FMath::Clamp(static_cast<float>(-GazeCur.Y) / C.DownDeg, 0.f, 1.f);
		LookUpW = FMath::Clamp(static_cast<float>(GazeCur.Y) / C.UpDeg, 0.f, 1.f);
	}
	else
	{
		GazeOverflowDeg = 0.f;
	}

	// ── 5. blinks (+ lid-gaze coupling) ─────────────────────────────────────────────────────────────────────────────
	float Blink = 0.f;
	if (bAwake)
	{
		const float Stress = FMath::Clamp(FMath::Max(KFear, FMath::Max(0.7f * A.Pain, A.Shock)), 0.f, 1.f);
		if (A.Shock - LastShock > C.StartleJump && Now - BlinkStart > 0.3)
		{
			BlinkStart = Now;   // startle blink
			BlinkAmp = 1.f;
		}
		if (Now >= NextBlinkAt)
		{
			if (Now - BlinkStart > C.BlinkMinGap)
			{
				BlinkStart = Now;
				BlinkAmp = Rng.FRand() < C.BlinkPartialChance ? Rng.FRandRange(C.BlinkPartialMin, 0.95f) : 1.f;
				const float J = C.BlinkJitter;
				BlinkCloseS = C.BlinkClose * Rng.FRandRange(1.f - J, 1.f + J);
				BlinkHoldS = C.BlinkHold * Rng.FRandRange(1.f - J, 1.f + J);
				BlinkOpenS = C.BlinkOpen * Rng.FRandRange(1.f - J, 1.f + J);
			}
			ScheduleBlink(Now, C.BlinkBase + (bTalking ? C.BlinkTalk : 0.f) + Stress * C.BlinkStress);
		}
		const float Tb = static_cast<float>(Now - BlinkStart);
		if (Tb >= 0.f && Tb < BlinkCloseS)
		{
			const float X = Tb / BlinkCloseS;
			Blink = BlinkAmp * X * X;   // accelerating down-phase
		}
		else if (Tb < BlinkCloseS + BlinkHoldS)
		{
			Blink = BlinkAmp;
		}
		else if (Tb < BlinkCloseS + BlinkHoldS + BlinkOpenS)
		{
			const float X = (Tb - BlinkCloseS - BlinkHoldS) / BlinkOpenS;
			Blink = BlinkAmp * (1.f - Smooth01(X));   // slower, decelerating up-phase
		}
		const float LidDown = C.LidFollowDown * LookDownW;
		for (const int32 Ch : {static_cast<int32>(eyeBlinkLeft), static_cast<int32>(eyeBlinkRight)})
		{
			float V = FMath::Clamp(F[Ch], 0.f, 1.f);
			V = 1.f - (1.f - V) * (1.f - LidDown);
			F[Ch] = 1.f - (1.f - V) * (1.f - Blink);
		}
		F[eyeWideLeft] = FMath::Max(F[eyeWideLeft], C.LidFollowUp * LookUpW) * (1.f - Blink);
		F[eyeWideRight] = FMath::Max(F[eyeWideRight], C.LidFollowUp * LookUpW) * (1.f - Blink);
	}
	LastShock = A.Shock;

	// ── 6. apply ────────────────────────────────────────────────────────────────────────────────────────────────────
	const TArray<FName>& Names = ChNames();
	for (const TPair<FName, float>& KV : MorphOverrides)
	{
		const int32 I = Names.IndexOfByKey(KV.Key);
		if (I != INDEX_NONE)
		{
			F[I] = KV.Value;
		}
	}
	for (int32 c = 0; c < BRFaceCh::Num; ++c)
	{
		if (c == vSil)
		{
			continue;   // the silence viseme is the neutral face (no morph)
		}
		const float V = FMath::Clamp(F[c], 0.f, 1.f);
		if (FMath::Abs(V - Applied[c]) > 0.002f || (V == 0.f && Applied[c] != 0.f))
		{
			Face->SetMorphTarget(Names[c], V, true);
			Applied[c] = V;
		}
	}
}

// ── console ─────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRFaceImpl
{
	static FString ArgValue(const TArray<FString>& Args, const TCHAR* Key, const FString& Def)
	{
		const FString P = FString(Key) + TEXT("=");
		for (const FString& A : Args)
		{
			if (A.StartsWith(P))
			{
				return A.Mid(P.Len());
			}
		}
		return Def;
	}

	static TArray<UBRFaceComponent*> Faces(UWorld* W, const FString& Sel)
	{
		TArray<UBRFaceComponent*> Out;
		if (!W)
		{
			return Out;
		}
		TArray<ABRHumanTarget*> Hs;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			Hs.Add(*It);
		}
		Hs.Sort([](const ABRHumanTarget& A, const ABRHumanTarget& B) { return A.GetName() < B.GetName(); });
		if (Sel == TEXT("nearest") || Sel.StartsWith(TEXT("at:")))
		{
			// nearest to the camera, or "at:x,y[,z]" = the human nearest to that world point (tests)
			FVector Cam = CameraLocation(W);
			if (Sel.StartsWith(TEXT("at:")))
			{
				TArray<FString> P;
				Sel.Mid(3).ParseIntoArray(P, TEXT(","));
				Cam = FVector(P.Num() > 0 ? FCString::Atof(*P[0]) : 0.f, P.Num() > 1 ? FCString::Atof(*P[1]) : 0.f, P.Num() > 2 ? FCString::Atof(*P[2]) : 0.f);
				for (ABRHumanTarget* H : Hs)
				{
					Cam.Z = P.Num() > 2 ? Cam.Z : H->GetActorLocation().Z;
					break;
				}
			}
			ABRHumanTarget* Best = nullptr;
			double BestD = 1e30;
			for (ABRHumanTarget* H : Hs)
			{
				const double D = FVector::DistSquared(H->GetActorLocation(), Cam);
				if (D < BestD)
				{
					BestD = D;
					Best = H;
				}
			}
			Hs.Reset();
			if (Best)
			{
				Hs.Add(Best);
			}
		}
		else if (Sel != TEXT("all") && Sel.IsNumeric())
		{
			const int32 I = FCString::Atoi(*Sel);
			TArray<ABRHumanTarget*> One;
			if (Hs.IsValidIndex(I))
			{
				One.Add(Hs[I]);
			}
			Hs = One;
		}
		for (ABRHumanTarget* H : Hs)
		{
			if (UBRFaceComponent* F = H->FindComponentByClass<UBRFaceComponent>())
			{
				Out.Add(F);
			}
		}
		return Out;
	}

	static FAutoConsoleCommandWithWorldAndArgs GCmdTest(TEXT("br.face.Test"),
		TEXT("br.face.Test <neutral|fear|shock|pain|plead|anger|exertion|cower|unconscious|dead|clear> [target=all|nearest|i|at:x,y] [k=1] [blend=0.25]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const FName E(Args.Num() > 0 ? *Args[0] : TEXT("clear"));
			const float K = FCString::Atof(*ArgValue(Args, TEXT("k"), TEXT("1")));
			const float Bl = FCString::Atof(*ArgValue(Args, TEXT("blend"), TEXT("0.25")));
			int32 N = 0;
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				N += F->SetExpressionOverride(E, K, Bl) ? 1 : 0;
			}
			UE_LOG(LogBRFace, Display, TEXT("BRFACE Test %s k=%.2f -> %d faces"), *E.ToString(), K, N);
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdSay(TEXT("br.face.Say"),
		TEXT("br.face.Say <text ...> [target=all|nearest|i]: synthetic viseme track (grapheme rules) through PlayLine"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			FString Text;
			for (const FString& A : Args)
			{
				if (!A.StartsWith(TEXT("target=")))
				{
					Text += (Text.IsEmpty() ? TEXT("") : TEXT(" ")) + A;
				}
			}
			int32 N = 0;
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				F->SayText(Text);
				++N;
			}
			UE_LOG(LogBRFace, Display, TEXT("BRFACE Say '%s' -> %d faces"), *Text, N);
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdLook(TEXT("br.face.Look"),
		TEXT("br.face.Look <x y z | player | clear> [target=all|nearest|i]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			FVector P = FVector::ZeroVector;
			if (Args.Num() >= 3 && Args[0].IsNumeric())
			{
				P = FVector(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), FCString::Atof(*Args[2]));
			}
			else if (Args.Num() >= 1 && Args[0] == TEXT("player"))
			{
				P = CameraLocation(W);
			}
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				F->SetLookOverride(P);
			}
			UE_LOG(LogBRFace, Display, TEXT("BRFACE Look %s"), *P.ToCompactString());
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdBlink(TEXT("br.face.Blink"), TEXT("br.face.Blink [target=all|nearest|i]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				F->ForceBlink();
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdMorph(TEXT("br.face.Morph"),
		TEXT("br.face.Morph <morph> <weight | -1 to clear> [target=all|nearest|i]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 2)
			{
				return;
			}
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				F->SetMorphOverride(FName(*Args[0]), FCString::Atof(*Args[1]));
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdStats(TEXT("br.face.Stats"),
		TEXT("br.face.Stats [reset]: game-thread cost of the face components (us per face update, ms per second)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			static double LastWall = 0.0;
			static int64 LastU = 0;
			static double LastS = 0.0;
			int64 U = 0;
			double S = 0.0;
			int32 Act = 0;
			UBRFaceComponent::GetCostStats(U, S, Act);
			const double Wall = FPlatformTime::Seconds();
			const double DW = LastWall > 0.0 ? Wall - LastWall : 0.0;
			const int64 DU = U - LastU;
			const double DS = S - LastS;
			UE_LOG(LogBRFace, Display, TEXT("BRFACE STATS faces=%d updates=%lld total=%.2f ms avg=%.2f us/update | since last: %lld updates in %.1f s = %.1f updates/s, %.3f ms/s GT (%.2f us/update)"),
			       Act, U, S * 1000.0, U > 0 ? S * 1e6 / static_cast<double>(U) : 0.0, DU, DW, DW > 0.0 ? DU / DW : 0.0,
			       DW > 0.0 ? DS * 1000.0 / DW : 0.0, DU > 0 ? DS * 1e6 / static_cast<double>(DU) : 0.0);
			LastWall = Wall;
			LastU = U;
			LastS = S;
			if (Args.Num() > 0 && Args[0] == TEXT("reset"))
			{
				UBRFaceComponent::ResetCostStats();
				LastU = 0;
				LastS = 0.0;
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdList(TEXT("br.face.List"), TEXT("br.face.List: one line per face component"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			int32 I = 0;
			for (UBRFaceComponent* F : Faces(W, TEXT("all")))
			{
				UE_LOG(LogBRFace, Display, TEXT("BRFACE [%d] %s"), I++, *F->Describe());
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdProbe(TEXT("br.face.Probe"), TEXT("br.face.Probe <x y z> [target=...]: log the face-frame mapping of a world point"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 3)
			{
				return;
			}
			const FVector P(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), FCString::Atof(*Args[2]));
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				UE_LOG(LogBRFace, Display, TEXT("BRFACE PROBE %s: %s"), F->GetOwner() ? *F->GetOwner()->GetName() : TEXT("?"), *F->ProbeLook(P));
			}
		}));

	// close-up camera on one face (br.human.Cam = a camera actor as the view target): dist cm in front of the face, azimuth deg
	// (+ = the person's left), fov deg, dz cm; look=1 also makes that face fixate the camera
	static FAutoConsoleCommandWithWorldAndArgs GCmdCam(TEXT("br.face.Cam"),
		TEXT("br.face.Cam <target i|nearest|at:x,y> [dist=200] [az=0] [fov=16] [dz=0] [look=1] [level=0]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const TArray<UBRFaceComponent*> Fs = Faces(W, Args.Num() > 0 ? Args[0] : FString(TEXT("0")));
			UBRFaceComponent* F = Fs.Num() > 0 ? Fs[0] : nullptr;
			USkeletalMeshComponent* M = F ? F->GetFaceMesh() : nullptr;
			if (!M || !GEngine)
			{
				UE_LOG(LogBRFace, Warning, TEXT("BRFACE Cam: no face"));
				return;
			}
			const float Dist = FCString::Atof(*ArgValue(Args, TEXT("dist"), TEXT("200")));
			const float Az = FCString::Atof(*ArgValue(Args, TEXT("az"), TEXT("0")));
			const float Fov = FCString::Atof(*ArgValue(Args, TEXT("fov"), TEXT("16")));
			const float Dz = FCString::Atof(*ArgValue(Args, TEXT("dz"), TEXT("0")));
			// the face frame follows the head bone (between the eyes, facing out of the face); level=1 keeps the camera horizontal
			FVector Look, Fwd;
			if (!F->GetFaceFrame(Look, Fwd))
			{
				return;
			}
			if (ArgValue(Args, TEXT("level"), TEXT("0")) != TEXT("0"))
			{
				Fwd = Fwd.GetSafeNormal2D();
			}
			const FVector Dir = Fwd.RotateAngleAxis(-Az, FVector::UpVector);
			const FVector Eye = Look + Dir * Dist + FVector(0, 0, Dz);
			const FRotator R = (Look - Eye).Rotation();
			GEngine->Exec(W, *FString::Printf(TEXT("br.human.Cam %.2f %.2f %.2f %.3f %.3f %.2f"), Eye.X, Eye.Y, Eye.Z, R.Pitch, R.Yaw, Fov));
			if (ArgValue(Args, TEXT("look"), TEXT("1")) != TEXT("0"))
			{
				F->SetLookOverride(Eye);
			}
		}));

	// ── W9 MHEXPR: MetaHuman path ──────────────────────────────────────────────────────────────────────────────────
	static FAutoConsoleCommandWithWorldAndArgs GCmdMHCtrl(TEXT("br.face.MHCtrl"),
		TEXT("br.face.MHCtrl <control (browDownL | CTRL_expressions_browDownL)> <value | -1 to clear | clear> [target=all|nearest|i]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 1)
			{
				return;
			}
			const float V = Args.Num() > 1 && !Args[1].StartsWith(TEXT("target=")) ? FCString::Atof(*Args[1]) : -1.f;
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				F->SetMHControlOverride(FName(*Args[0]), Args[0] == TEXT("clear") ? -2.f : V);
			}
			UE_LOG(LogBRFace, Display, TEXT("BRFACE MHCtrl %s %.3f"), *Args[0], V);
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdMHSkin(TEXT("br.face.MHSkin"),
		TEXT("br.face.MHSkin <pallor|cyanosis|flush|sweat|tearL|tearR|eyeRed|pupilMm|clear> <value | -1 to clear> [target=all|nearest|i]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 1)
			{
				return;
			}
			const float V = Args.Num() > 1 && !Args[1].StartsWith(TEXT("target=")) ? FCString::Atof(*Args[1]) : -1.f;
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				F->SetMHSkinOverride(FName(*Args[0]), Args[0] == TEXT("clear") ? -2.f : V);
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdMHList(TEXT("br.face.MHList"), TEXT("br.face.MHList [target=all|nearest|i]: MetaHuman path state per face"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			int64 U = 0;
			double S = 0.0;
			BRFaceMH::GetDriverCost(U, S);
			UE_LOG(LogBRFace, Display, TEXT("BRFACE MH driver: %lld updates, %.3f ms, %.2f us/update; config warnings %d"), U, S * 1000.0,
			       U > 0 ? S * 1e6 / static_cast<double>(U) : 0.0, BRFaceMH::ConfigWarnings().Num());
			int32 I = 0;
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("all"))))
			{
				UE_LOG(LogBRFace, Display, TEXT("BRFACE MH [%d] %s drive=%d %s"), I++, F->GetOwner() ? *F->GetOwner()->GetName() : TEXT("?"),
				       F->IsDrivingMetaHuman() ? 1 : 0, *F->DescribeMH());
			}
		}));

	// test helper: puts the player's eye dist m in front of a face (along the face's forward) looking at the point dz cm below the
	// face centre, through br.LookAt; then a real mouse click (br.input.Key LeftMouseButton) fires the player's gun at the face
	static FAutoConsoleCommandWithWorldAndArgs GCmdAimFace(TEXT("br.face.AimFace"),
		TEXT("br.face.AimFace <target i|nearest|at:x,y> [dist=6] [dz=0] [az=0]: aim the player's gun at a face (then fire with br.input.Key LeftMouseButton)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const TArray<UBRFaceComponent*> Fs = Faces(W, Args.Num() > 0 ? Args[0] : FString(TEXT("nearest")));
			UBRFaceComponent* F = Fs.Num() > 0 ? Fs[0] : nullptr;
			FVector C, Fwd;
			if (!F || !GEngine || !F->GetFaceFrame(C, Fwd))
			{
				UE_LOG(LogBRFace, Warning, TEXT("BRFACE AimFace: no face"));
				return;
			}
			const float Dist = 100.f * FCString::Atof(*ArgValue(Args, TEXT("dist"), TEXT("6")));
			const float Dz = FCString::Atof(*ArgValue(Args, TEXT("dz"), TEXT("0")));
			const float Az = FCString::Atof(*ArgValue(Args, TEXT("az"), TEXT("0")));
			const FVector Dir = Fwd.GetSafeNormal2D().RotateAngleAxis(-Az, FVector::UpVector);
			const FVector Tgt = C + FVector(0, 0, Dz);
			const FVector Eye = Tgt + Dir * Dist;
			GEngine->Exec(W, *FString::Printf(TEXT("br.LookAt %.1f %.1f %.1f %.1f %.1f %.1f"), Eye.X, Eye.Y, Eye.Z, Tgt.X, Tgt.Y, Tgt.Z));
			UE_LOG(LogBRFace, Display, TEXT("BRFACE AimFace %s: eye %s -> face %s"), F->GetOwner() ? *F->GetOwner()->GetName() : TEXT("?"), *Eye.ToCompactString(), *Tgt.ToCompactString());
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdMHTrace(TEXT("br.face.MHTrace"), TEXT("br.face.MHTrace <seconds> [target=nearest|i|at:x,y]: log mouth / brow / lid controls every update"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const float S = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 3.f;
			for (UBRFaceComponent* F : Faces(W, ArgValue(Args, TEXT("target"), TEXT("nearest"))))
			{
				F->TraceMH(S);
			}
		}));

	// eye calibration: drives each eyeLook control to 1 in turn and logs the eye joints' rotation (deg per unit) -> mh_expr.json gaze.*Deg
	static FAutoConsoleCommandWithWorldAndArgs GCmdMHCal(TEXT("br.face.MHCal"), TEXT("br.face.MHCal [target=nearest|i]: eye rotation per eyeLook control (logs deg)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const TArray<UBRFaceComponent*> Fs = Faces(W, ArgValue(Args, TEXT("target"), TEXT("nearest")));
			UBRFaceComponent* F = Fs.Num() > 0 ? Fs[0] : nullptr;
			if (!F || !F->IsDrivingMetaHuman() || !W)
			{
				UE_LOG(LogBRFace, Warning, TEXT("BRFACE MHCal: no MetaHuman face"));
				return;
			}
			TWeakObjectPtr<UBRFaceComponent> WF(F);
			struct FCalState { FQuat RestL = FQuat::Identity, RestR = FQuat::Identity; };
			TSharedRef<FCalState> CS = MakeShared<FCalState>();
			static const TCHAR* Ctl[] = {TEXT("eyeLookLeftL"), TEXT("eyeLookRightL"), TEXT("eyeLookUpL"), TEXT("eyeLookDownL"),
			                             TEXT("eyeLookLeftR"), TEXT("eyeLookRightR"), TEXT("eyeLookUpR"), TEXT("eyeLookDownR"),
			                             TEXT("eyeBlinkL"), TEXT("eyeWidenL")};
			auto Read = [WF](const TCHAR* Bone) -> FQuat
			{
				USkeletalMeshComponent* M = WF.IsValid() ? WF->GetActiveFaceMesh() : nullptr;
				const int32 BI = M ? M->GetBoneIndex(FName(Bone)) : INDEX_NONE;
				if (BI == INDEX_NONE)
				{
					return FQuat::Identity;
				}
				const int32 HI = M->GetBoneIndex(TEXT("head"));
				const FTransform B = M->GetBoneTransform(BI, FTransform::Identity);
				const FTransform Hd = HI != INDEX_NONE ? M->GetBoneTransform(HI, FTransform::Identity) : FTransform::Identity;
				return Hd.GetRotation().Inverse() * B.GetRotation();
			};
			// hold every eye control at 0 (gaze off), then one at a time at 1
			for (const TCHAR* C : Ctl) { F->SetMHControlOverride(FName(C), 0.f); }
			FTimerManager& TM = W->GetTimerManager();
			FTimerHandle H0;
			TM.SetTimer(H0, FTimerDelegate::CreateLambda([WF, CS, Read]()
			{
				CS->RestL = Read(TEXT("FACIAL_L_Eye"));
				CS->RestR = Read(TEXT("FACIAL_R_Eye"));
				if (WF.IsValid()) { WF->SetMHControlOverride(FName(Ctl[0]), 1.f); }
			}), 0.6f, false);
			for (int32 k = 0; k < 8; ++k)
			{
				FTimerHandle Hk;
				TM.SetTimer(Hk, FTimerDelegate::CreateLambda([WF, CS, Read, k]()
				{
					const bool bL = k < 4;
					const FQuat Q = Read(bL ? TEXT("FACIAL_L_Eye") : TEXT("FACIAL_R_Eye"));
					const FQuat D = (bL ? CS->RestL : CS->RestR).Inverse() * Q;
					FVector Axis;
					float Ang = 0.f;
					D.ToAxisAndAngle(Axis, Ang);
					UE_LOG(LogBRFace, Display, TEXT("BRFACE MHCAL %s = 1 -> eye joint %.2f deg (axis %s)"), Ctl[k], FMath::RadiansToDegrees(Ang), *Axis.ToCompactString());
					if (WF.IsValid())
					{
						WF->SetMHControlOverride(FName(Ctl[k]), 0.f);
						if (k + 1 < 8) { WF->SetMHControlOverride(FName(Ctl[k + 1]), 1.f); }
						else { for (const TCHAR* C : Ctl) { WF->SetMHControlOverride(FName(C), -1.f); } }
					}
				}), 1.2f + 0.6f * k, false);
			}
		}));

	// offline cost of the MetaHuman driver (no world needed): n updates of a fearful, talking, crying face into a null sink
	static FAutoConsoleCommand GCmdMHBench(TEXT("br.face.MHBench"), TEXT("br.face.MHBench [n=3000]: us per MetaHuman driver update"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			struct FNull : public BRFaceMH::ISink
			{
				int64 N = 0;
				virtual void SetControl(int32, FName, float) override { ++N; }
				virtual void SetScalar(BRFaceMH::EGroup, FName, float) override { ++N; }
			} Sink;
			const int32 N = FMath::Max(10, FCString::Atoi(*ArgValue(Args, TEXT("n"), TEXT("3000"))));
			BRFaceMH::FDriver D;
			D.Init(1234);
			FBRVoiceLineInfo L;
			L.Category = TEXT("plead");
			L.bVerbal = true;
			L.DurationS = 3.f;
			for (int32 k = 0; k < 30; ++k)
			{
				FBRViseme V;
				V.TimeS = 0.1f * k;
				V.Viseme = static_cast<uint8>(1 + (k * 7) % 14);
				L.Visemes.Add(V);
			}
			L.Loudness.Init(0.6f, 90);
			BRFaceMH::FInputs In;
			In.Affect.Fear = 0.8f;
			In.Affect.Pain = 0.5f;
			In.State = EBRHumanState::Pleading;
			In.bLookTarget = true;
			In.DesL = FVector2D(4.0, 2.0);
			In.DesR = FVector2D(2.0, 2.0);
			In.Line = &L;
			In.bLineActive = true;
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < N; ++i)
			{
				In.Now = i / 60.0;
				In.LineT = FMath::Fmod(static_cast<float>(In.Now), 3.f);
				D.Update(In, 1.f / 60.f, Sink);
			}
			const double Us = (FPlatformTime::Seconds() - T0) * 1e6 / N;
			UE_LOG(LogBRFace, Display, TEXT("BRFACE MHBENCH %d updates: %.2f us/update, %.1f sink writes/update, last writes %d"), N, Us,
			       static_cast<double>(Sink.N) / N, D.GetState().LastWrites);
		}));
}
