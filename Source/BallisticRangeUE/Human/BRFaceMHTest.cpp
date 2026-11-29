// BRFaceMHTest.cpp — W9 MHEXPR (2026-11-29): automation tests of the MetaHuman control-space face driver (BRFaceMH) against a
// recording sink (no MetaHuman asset needed). br-test mhexpr --automation "BR.FaceMH"
#include "Human/BRFaceMH.h"

#include "Misc/AutomationTest.h"
#include "HAL/PlatformTime.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace BRFaceMHTestImpl
{
	struct FRec : public BRFaceMH::ISink
	{
		TMap<int32, float> Ctl;
		TMap<FName, float> Scalars;
		int64 Writes = 0;
		virtual void SetControl(int32 Index, FName Curve, float Value) override
		{
			Ctl.Add(Index, Value);
			++Writes;
		}
		virtual void SetScalar(BRFaceMH::EGroup Group, FName Param, float Value) override
		{
			Scalars.Add(Param, Value);
			++Writes;
		}
		float Get(const TCHAR* Name) const
		{
			const float* V = Ctl.Find(BRFaceMH::ControlIndex(Name));
			return V ? *V : 0.f;
		}
	};

	static float PV(const TArray<float>& V, const TCHAR* Name)
	{
		const int32 I = BRFaceMH::ControlIndex(Name);
		return V.IsValidIndex(I) ? V[I] : 0.f;
	}

	/** Runs the driver for Seconds at Hz, calling Each(t) before every update; returns false if any control left [0,1]. */
	template <typename TFn>
	static bool Run(BRFaceMH::FDriver& D, BRFaceMH::FInputs& In, FRec& R, double& T, float Seconds, TFn&& Each, float Hz = 60.f)
	{
		bool bOk = true;
		const int32 N = FMath::CeilToInt(Seconds * Hz);
		for (int32 i = 0; i < N; ++i)
		{
			T += 1.0 / Hz;
			In.Now = T;
			Each(T);
			D.Update(In, 1.f / Hz, R);
			for (const TPair<int32, float>& KV : R.Ctl)
			{
				bOk &= KV.Value >= 0.f && KV.Value <= 1.f;
			}
		}
		return bOk;
	}

	static void AddLine(FBRVoiceLineInfo& L, float T, uint8 V)
	{
		FBRViseme K;
		K.TimeS = T;
		K.Viseme = V;
		L.Visemes.Add(K);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHConfigTest, "BR.FaceMH.Config",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHConfigTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("251 DNA raw controls"), BRFaceMH::NumControls(), 251);
	TestEqual(TEXT("curve name"), BRFaceMH::ControlCurve(BRFaceMH::ControlIndex(TEXT("browDownL"))), FName(TEXT("CTRL_expressions_browDownL")));
	TestTrue(TEXT("full-name lookup"), BRFaceMH::ControlIndex(TEXT("CTRL_expressions_jawOpen")) == BRFaceMH::ControlIndex(TEXT("jawOpen")));
	for (const FString& W : BRFaceMH::ConfigWarnings())
	{
		AddError(FString::Printf(TEXT("mh_expr.json: %s"), *W));
	}
	for (const TCHAR* P : {TEXT("neutral"), TEXT("fear"), TEXT("terror"), TEXT("surprise"), TEXT("shock"), TEXT("pain"), TEXT("agony"), TEXT("plead"),
	                       TEXT("crying"), TEXT("scream"), TEXT("anger"), TEXT("cower"), TEXT("exertion"), TEXT("unconscious"), TEXT("dead")})
	{
		TestTrue(FString::Printf(TEXT("preset %s"), P), BRFaceMH::HasPreset(FName(P)));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHPresetTest, "BR.FaceMH.Presets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHPresetTest::RunTest(const FString& Parameters)
{
	using namespace BRFaceMHTestImpl;
	const TArray<float> Fear = BRFaceMH::PresetVector(TEXT("fear"));
	const TArray<float> Sur = BRFaceMH::PresetVector(TEXT("surprise"));
	const TArray<float> Pain = BRFaceMH::PresetVector(TEXT("pain"));
	const TArray<float> Agony = BRFaceMH::PresetVector(TEXT("agony"));
	const TArray<float> Plead = BRFaceMH::PresetVector(TEXT("plead"));
	const TArray<float> Cry = BRFaceMH::PresetVector(TEXT("crying"));
	const TArray<float> Dead = BRFaceMH::PresetVector(TEXT("dead"));
	// fear vs surprise (Ekman & Friesen 1975): fear brows are drawn together (AU4) and the lips stretched (AU20); surprise has neither
	TestTrue(TEXT("fear: brows drawn together"), PV(Fear, TEXT("browLateralL")) > 0.25f);
	TestTrue(TEXT("fear: lips stretched"), PV(Fear, TEXT("mouthStretchL")) > 0.4f);
	TestTrue(TEXT("surprise: no AU4"), PV(Sur, TEXT("browLateralL")) < 0.01f && PV(Sur, TEXT("browDownL")) < 0.01f);
	TestTrue(TEXT("surprise: no lip stretch"), PV(Sur, TEXT("mouthStretchL")) < 0.01f);
	TestTrue(TEXT("surprise: jaw drops more than fear"), PV(Sur, TEXT("jawOpen")) > PV(Fear, TEXT("jawOpen")));
	TestTrue(TEXT("surprise: outer brows higher than fear"), PV(Sur, TEXT("browRaiseOuterL")) > PV(Fear, TEXT("browRaiseOuterL")));
	// pain: PSPI = AU4 + max(AU6, AU7) + max(AU9, AU10) + AU43 (0..4 in 0..1 units here)
	auto Pspi = [](const TArray<float>& V)
	{
		return PV(V, TEXT("browDownL")) + FMath::Max(PV(V, TEXT("eyeCheekRaiseL")), PV(V, TEXT("eyeSquintInnerL"))) +
		       FMath::Max(PV(V, TEXT("noseWrinkleL")), PV(V, TEXT("mouthUpperLipRaiseL"))) + PV(V, TEXT("eyeBlinkL"));
	};
	AddInfo(FString::Printf(TEXT("PSPI-like: pain %.2f agony %.2f fear %.2f plead %.2f"), Pspi(Pain), Pspi(Agony), Pspi(Fear), Pspi(Plead)));
	TestTrue(TEXT("pain PSPI high"), Pspi(Pain) > 1.6f);
	TestTrue(TEXT("agony > pain"), Pspi(Agony) > Pspi(Pain));
	TestTrue(TEXT("fear is not a pain face"), Pspi(Fear) < 0.8f);
	// grief brows: inner brows raised AND drawn together; corners down; chin raised
	TestTrue(TEXT("plead: oblique brows"), PV(Plead, TEXT("browRaiseInL")) > 0.8f && PV(Plead, TEXT("browLateralL")) > 0.3f);
	TestTrue(TEXT("plead: corners down + chin"), PV(Plead, TEXT("mouthCornerDepressL")) > 0.4f && PV(Plead, TEXT("jawChinRaiseDL")) > 0.3f);
	TestTrue(TEXT("crying: squeezed eyes + square mouth"), PV(Cry, TEXT("eyeCheekRaiseL")) > 0.4f && PV(Cry, TEXT("mouthStretchL")) > 0.3f);
	// asymmetry where real faces are asymmetric
	TestTrue(TEXT("pain asymmetric"), FMath::Abs(PV(Pain, TEXT("eyeSquintInnerL")) - PV(Pain, TEXT("eyeSquintInnerR"))) > 0.02f);
	TestTrue(TEXT("dead lids asymmetric, half open"), PV(Dead, TEXT("eyeBlinkL")) > 0.2f && PV(Dead, TEXT("eyeBlinkL")) < 0.6f &&
	         FMath::Abs(PV(Dead, TEXT("eyeBlinkL")) - PV(Dead, TEXT("eyeBlinkR"))) > 0.03f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHDriveTest, "BR.FaceMH.Drive",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHDriveTest::RunTest(const FString& Parameters)
{
	using namespace BRFaceMHTestImpl;
	BRFaceMH::FDriver D;
	D.Init(42);
	FRec R;
	BRFaceMH::FInputs In;
	In.bLookTarget = true;
	In.DesL = FVector2D(3.0, 1.0);
	In.DesR = FVector2D(1.0, 1.0);
	In.TargetDistCm = 500.f;
	double T = 100.0;
	// neutral-alive: blinks ~17/min, saccades, breathing, nothing frozen
	float NosMin = 1.f, NosMax = 0.f, BlinkMax = 0.f;
	bool bOk = Run(D, In, R, T, 60.f, [&](double) {
		NosMin = FMath::Min(NosMin, R.Get(TEXT("noseNostrilDilateL")));
		NosMax = FMath::Max(NosMax, R.Get(TEXT("noseNostrilDilateL")));
		BlinkMax = FMath::Max(BlinkMax, R.Get(TEXT("eyeBlinkL")));
	});
	const BRFaceMH::FState S0 = D.GetState();
	AddInfo(FString::Printf(TEXT("neutral 60 s: blinks %d saccades %d swallows %d micro %d nostril %.3f..%.3f pupil %.2f mm breath %.0f/min"), S0.Blinks, S0.Saccades,
	                        S0.Swallows, S0.Micro, NosMin, NosMax, S0.PupilMm, S0.BreathRate));
	TestTrue(TEXT("controls stay in [0,1]"), bOk);
	TestTrue(TEXT("blink rate 8..32 /min"), S0.Blinks >= 8 && S0.Blinks <= 32);
	TestTrue(TEXT("full blinks close the lids"), BlinkMax > 0.9f);
	TestTrue(TEXT("saccades happen"), S0.Saccades >= 10);
	TestTrue(TEXT("breathing moves the nostrils"), NosMax - NosMin > 0.02f);
	TestTrue(TEXT("at least one swallow"), S0.Swallows >= 1);
	const float Pupil0 = S0.PupilMm;
	// fear
	In.Affect.Fear = 1.f;
	In.State = EBRHumanState::Afraid;
	Run(D, In, R, T, 2.5f, [](double) {});
	const BRFaceMH::FState S1 = D.GetState();
	AddInfo(FString::Printf(TEXT("fear: browRaiseIn %.2f eyeWiden %.2f mouthStretch %.2f pupil %.2f mm top %s"), R.Get(TEXT("browRaiseInL")),
	                        R.Get(TEXT("eyeWidenL")), R.Get(TEXT("mouthStretchL")), S1.PupilMm, *S1.TopChannel.ToString()));
	TestTrue(TEXT("fear: inner brows up"), R.Get(TEXT("browRaiseInL")) > 0.6f);
	TestTrue(TEXT("fear: lips stretched"), R.Get(TEXT("mouthStretchL")) > 0.35f);
	TestTrue(TEXT("fear dilates the pupil"), S1.PupilMm > Pupil0 + 0.5f);
	// dead: slack, no blinks, fixed mid-dilated pupil
	In.Affect = FBRHumanAffect();
	In.State = EBRHumanState::Dead;
	In.bDead = true;
	In.DeathTime = T;
	Run(D, In, R, T, 3.f, [](double) {});
	const int32 B0 = D.GetState().Blinks;
	Run(D, In, R, T, 60.f, [](double) {});
	const BRFaceMH::FState S2 = D.GetState();
	AddInfo(FString::Printf(TEXT("dead: eyeBlink %.2f/%.2f jawOpen %.2f pupil %.2f mm pallor %.2f cyan %.2f blinks +%d"), R.Get(TEXT("eyeBlinkL")),
	                        R.Get(TEXT("eyeBlinkR")), R.Get(TEXT("jawOpen")), S2.PupilMm, S2.Pallor, S2.Cyanosis, S2.Blinks - B0));
	TestEqual(TEXT("no blinks when dead"), S2.Blinks, B0);
	TestTrue(TEXT("dead lids half open"), R.Get(TEXT("eyeBlinkL")) > 0.2f && R.Get(TEXT("eyeBlinkL")) < 0.6f);
	TestTrue(TEXT("dead jaw fallen"), R.Get(TEXT("jawOpen")) > 0.1f);
	TestTrue(TEXT("dead pupil mid-dilated"), S2.PupilMm > 4.3f);
	TestTrue(TEXT("dead pallor rises"), S2.Pallor > 0.3f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHCryTest, "BR.FaceMH.Crying",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHCryTest::RunTest(const FString& Parameters)
{
	using namespace BRFaceMHTestImpl;
	BRFaceMH::FDriver D;
	D.Init(7);
	FRec R;
	BRFaceMH::FInputs In;
	double T = 10.0;
	Run(D, In, R, T, 2.f, [](double) {});
	// a thigh hit: severe pain, fear, hurt; distress builds into crying, sobs, tears
	In.LastWoundAt = T;
	In.LastWoundSeverity = 0.6f;
	In.Affect.Pain = 0.85f;
	In.Affect.Fear = 0.6f;
	In.State = EBRHumanState::Hurt;
	float CryAt = -1.f;
	const double T0 = T;
	Run(D, In, R, T, 40.f, [&](double Tn) { if (CryAt < 0.f && D.GetState().Crying > 0.5f) { CryAt = static_cast<float>(Tn - T0); } });
	const BRFaceMH::FState S = D.GetState();
	AddInfo(FString::Printf(TEXT("thigh hit: crying %.2f (>0.5 after %.1f s) distress %.2f sobs %d tears %.2f/%.2f eyeRed %.2f flush %.2f sweat %.2f pupil %.2f"),
	                        S.Crying, CryAt, S.Distress, S.Sobs, S.TearL, S.TearR, S.EyeRed, S.Flush, S.Sweat, S.PupilMm));
	TestTrue(TEXT("crying builds"), S.Crying > 0.5f);
	TestTrue(TEXT("crying not instant (> 4 s)"), CryAt > 4.f);
	TestTrue(TEXT("sobs"), S.Sobs >= 5);
	TestTrue(TEXT("tears"), FMath::Max(S.TearL, S.TearR) > 0.2f);
	TestTrue(TEXT("tears asymmetric"), FMath::Abs(S.TearL - S.TearR) > 0.005f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHLipTest, "BR.FaceMH.LipSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHLipTest::RunTest(const FString& Parameters)
{
	using namespace BRFaceMHTestImpl;
	// "please" ~ PP(0.30) ih(0.40) ... with a long vowel aa at 0.8 and ou at 1.4
	FBRVoiceLineInfo L;
	L.Category = TEXT("plead");
	L.LineId = TEXT("test");
	L.bVerbal = true;
	L.DurationS = 2.0f;
	AddLine(L, 0.0f, 0);
	AddLine(L, 0.30f, 1);    // PP
	AddLine(L, 0.42f, 12);   // ih
	AddLine(L, 0.60f, 7);    // SS
	AddLine(L, 0.80f, 10);   // aa
	AddLine(L, 1.10f, 4);    // DD
	AddLine(L, 1.25f, 0);    // sil
	AddLine(L, 1.40f, 14);   // ou
	AddLine(L, 1.70f, 0);
	L.Loudness.Init(0.6f, 70);
	BRFaceMH::FDriver D;
	D.Init(3);
	FRec R;
	BRFaceMH::FInputs In;
	In.Line = &L;
	In.bLineActive = true;
	double T = 0.0;
	float PPClose = 0.f, PPJaw = 1.f, AaJaw = 0.f, RoundEarly = 0.f, RoundAt = 0.f, SSJaw = 1.f;
	Run(D, In, R, T, 1.9f, [&](double Tn) {
		In.LineT = static_cast<float>(Tn);
		const float Tl = In.LineT;
		const float Close = FMath::Min(R.Get(TEXT("mouthLipsTogetherUL")), R.Get(TEXT("mouthLipsTogetherDL")));
		if (Tl > 0.31f && Tl < 0.37f) { PPClose = FMath::Max(PPClose, Close); PPJaw = FMath::Min(PPJaw, R.Get(TEXT("jawOpen"))); }
		if (Tl > 0.62f && Tl < 0.7f) { SSJaw = FMath::Min(SSJaw, R.Get(TEXT("jawOpen"))); }
		if (Tl > 0.85f && Tl < 1.0f) { AaJaw = FMath::Max(AaJaw, R.Get(TEXT("jawOpen"))); }
		if (Tl > 1.27f && Tl < 1.33f) { RoundEarly = FMath::Max(RoundEarly, R.Get(TEXT("mouthLipsPurseUL"))); }
		if (Tl > 1.45f && Tl < 1.6f) { RoundAt = FMath::Max(RoundAt, R.Get(TEXT("mouthLipsPurseUL"))); }
	});
	AddInfo(FString::Printf(TEXT("lips: PP closure %.2f jaw %.2f | SS jaw %.2f | aa jaw %.2f | ou purse early %.2f at %.2f"), PPClose, PPJaw, SSJaw, AaJaw, RoundEarly, RoundAt));
	TestTrue(TEXT("bilabial closes the lips"), PPClose > 0.6f);
	TestTrue(TEXT("bilabial jaw nearly closed"), PPJaw < 0.15f);
	TestTrue(TEXT("sibilant jaw closed"), SSJaw < 0.2f);
	TestTrue(TEXT("open vowel opens the jaw"), AaJaw > 0.25f && AaJaw > 4.f * PPJaw);
	TestTrue(TEXT("lip rounding anticipates the vowel"), RoundEarly > 0.08f && RoundAt > RoundEarly);
	// scream: non-verbal pose by loudness
	FBRVoiceLineInfo Sc;
	Sc.Category = TEXT("scream");
	Sc.LineId = TEXT("scream");
	Sc.bVerbal = false;
	Sc.DurationS = 2.f;
	AddLine(Sc, 0.01f, 10);
	AddLine(Sc, 1.95f, 0);
	Sc.Loudness.Init(0.95f, 60);
	In.Line = &Sc;
	In.Affect.Pain = 0.8f;
	float ScJaw = 0.f, ScNeck = 0.f;
	Run(D, In, R, T, 1.2f, [&](double Tn) {
		In.LineT = static_cast<float>(Tn - 1.9);
		ScJaw = FMath::Max(ScJaw, R.Get(TEXT("jawOpen")));
		ScNeck = FMath::Max(ScNeck, R.Get(TEXT("neckStretchL")));
	});
	AddInfo(FString::Printf(TEXT("scream: jaw %.2f platysma %.2f flush %.2f"), ScJaw, ScNeck, D.GetState().Flush));
	TestTrue(TEXT("scream opens the jaw wide"), ScJaw > 0.55f);
	TestTrue(TEXT("scream cords the neck (platysma)"), ScNeck > 0.3f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHSkinTest, "BR.FaceMH.Skin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHSkinTest::RunTest(const FString& Parameters)
{
	using namespace BRFaceMHTestImpl;
	BRFaceMH::FDriver D;
	D.Init(11);
	FRec R;
	BRFaceMH::FInputs In;
	double T = 0.0;
	In.BloodLossFrac = 0.35f;
	In.ShockClass = 3;
	Run(D, In, R, T, 45.f, [](double) {}, 30.f);
	const BRFaceMH::FState S = D.GetState();
	const float* P = R.Scalars.Find(TEXT("BR_Pallor"));
	AddInfo(FString::Printf(TEXT("class III haemorrhage 45 s: pallor %.2f (sent %.2f) sweat %.2f flush %.2f breath %.0f/min"), S.Pallor, P ? *P : -1.f, S.Sweat, S.Flush, S.BreathRate));
	TestTrue(TEXT("pallor with class III loss"), S.Pallor > 0.55f && P && *P > 0.5f);
	TestTrue(TEXT("cold sweat in class III"), S.Sweat > 0.2f);
	TestTrue(TEXT("class III breathing 30-40 /min"), S.BreathRate >= 30.f);
	BRFaceMH::FDriver D2;
	D2.Init(12);
	FRec R2;
	BRFaceMH::FInputs In2;
	In2.Affect.Exertion = 1.f;
	In2.Affect.Anger = 0.7f;
	double T2 = 0.0;
	Run(D2, In2, R2, T2, 30.f, [](double) {}, 30.f);
	AddInfo(FString::Printf(TEXT("exertion + anger 30 s: flush %.2f pallor %.2f"), D2.GetState().Flush, D2.GetState().Pallor));
	TestTrue(TEXT("exertion / anger flush"), D2.GetState().Flush > 0.4f);
	TestTrue(TEXT("pupil parameter written"), R.Scalars.Contains(TEXT("Pupil Dilation")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRFaceMHCostTest, "BR.FaceMH.Cost",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FBRFaceMHCostTest::RunTest(const FString& Parameters)
{
	using namespace BRFaceMHTestImpl;
	BRFaceMH::FDriver D;
	D.Init(5);
	FRec R;
	FBRVoiceLineInfo L;
	L.Category = TEXT("plead");
	L.bVerbal = true;
	L.DurationS = 3.f;
	for (int32 k = 0; k < 30; ++k)
	{
		AddLine(L, 0.1f * k, static_cast<uint8>(1 + (k * 7) % 14));
	}
	L.Loudness.Init(0.6f, 90);
	BRFaceMH::FInputs In;
	In.Affect.Fear = 0.8f;
	In.Affect.Pain = 0.5f;
	In.State = EBRHumanState::Pleading;
	In.bLookTarget = true;
	In.Line = &L;
	In.bLineActive = true;
	const int32 N = 3000;
	const double T0 = FPlatformTime::Seconds();
	for (int32 i = 0; i < N; ++i)
	{
		In.Now = i / 60.0;
		In.LineT = FMath::Fmod(static_cast<float>(In.Now), 3.f);
		D.Update(In, 1.f / 60.f, R);
	}
	const double Us = (FPlatformTime::Seconds() - T0) * 1e6 / N;
	AddInfo(FString::Printf(TEXT("driver cost: %.2f us/update (pleading + talking + fear), %.1f sink writes/update"), Us, static_cast<double>(R.Writes) / N));
	TestTrue(TEXT("driver < 60 us/update"), Us < 60.0);
	return true;
}

#endif
