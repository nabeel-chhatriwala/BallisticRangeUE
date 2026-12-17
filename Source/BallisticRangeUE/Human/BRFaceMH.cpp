// BRFaceMH.cpp — W9 MHEXPR (2026-11-29): MetaHuman rig-control face driver (see BRFaceMH.h; tunables + sources in
// Config/BRData/Human/mh_expr.json). Game thread only; no UObject access.
#include "Human/BRFaceMH.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeExit.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRFaceMH, Log, All);

namespace BRFaceMHImpl
{
	// The 251 raw controls of the MetaHuman face DNA, in DNA order (engine MetaHumanCoreTechLib/Content/ArchetypeDNA/
	// SKM_Face.dna, "CTRL_expressions.<name>"; RigLogic reads them as the curves "CTRL_expressions_<name>").
	static const TCHAR* GCtrl[] = {
		TEXT("browDownL"), TEXT("browDownR"), TEXT("browLateralL"), TEXT("browLateralR"), TEXT("browRaiseInL"), TEXT("browRaiseInR"), 
		TEXT("browRaiseOuterL"), TEXT("browRaiseOuterR"), TEXT("earUpL"), TEXT("earUpR"), TEXT("eyeBlinkL"), TEXT("eyeBlinkR"), 
		TEXT("eyeLidPressL"), TEXT("eyeLidPressR"), TEXT("eyeWidenL"), TEXT("eyeWidenR"), TEXT("eyeSquintInnerL"), TEXT("eyeSquintInnerR"), 
		TEXT("eyeCheekRaiseL"), TEXT("eyeCheekRaiseR"), TEXT("eyeFaceScrunchL"), TEXT("eyeFaceScrunchR"), TEXT("eyeUpperLidUpL"), TEXT("eyeUpperLidUpR"), 
		TEXT("eyeRelaxL"), TEXT("eyeRelaxR"), TEXT("eyeLowerLidUpL"), TEXT("eyeLowerLidUpR"), TEXT("eyeLowerLidDownL"), TEXT("eyeLowerLidDownR"), 
		TEXT("eyeLookUpL"), TEXT("eyeLookUpR"), TEXT("eyeLookDownL"), TEXT("eyeLookDownR"), TEXT("eyeLookLeftL"), TEXT("eyeLookLeftR"), 
		TEXT("eyeLookRightL"), TEXT("eyeLookRightR"), TEXT("eyePupilWideL"), TEXT("eyePupilWideR"), TEXT("eyePupilNarrowL"), TEXT("eyePupilNarrowR"), 
		TEXT("eyeParallelLookDirection"), TEXT("eyelashesUpINL"), TEXT("eyelashesUpINR"), TEXT("eyelashesUpOUTL"), TEXT("eyelashesUpOUTR"), TEXT("eyelashesDownINL"), 
		TEXT("eyelashesDownINR"), TEXT("eyelashesDownOUTL"), TEXT("eyelashesDownOUTR"), TEXT("noseWrinkleL"), TEXT("noseWrinkleR"), TEXT("noseWrinkleUpperL"), 
		TEXT("noseWrinkleUpperR"), TEXT("noseNostrilDepressL"), TEXT("noseNostrilDepressR"), TEXT("noseNostrilDilateL"), TEXT("noseNostrilDilateR"), TEXT("noseNostrilCompressL"), 
		TEXT("noseNostrilCompressR"), TEXT("noseNasolabialDeepenL"), TEXT("noseNasolabialDeepenR"), TEXT("mouthCheekSuckL"), TEXT("mouthCheekSuckR"), TEXT("mouthCheekBlowL"), 
		TEXT("mouthCheekBlowR"), TEXT("mouthLipsBlowL"), TEXT("mouthLipsBlowR"), TEXT("mouthLeft"), TEXT("mouthRight"), TEXT("mouthUp"), 
		TEXT("mouthDown"), TEXT("mouthUpperLipRaiseL"), TEXT("mouthUpperLipRaiseR"), TEXT("mouthLowerLipDepressL"), TEXT("mouthLowerLipDepressR"), TEXT("mouthCornerPullL"), 
		TEXT("mouthCornerPullR"), TEXT("mouthStretchL"), TEXT("mouthStretchR"), TEXT("mouthStretchLipsCloseL"), TEXT("mouthStretchLipsCloseR"), TEXT("mouthDimpleL"), 
		TEXT("mouthDimpleR"), TEXT("mouthCornerDepressL"), TEXT("mouthCornerDepressR"), TEXT("mouthPressUL"), TEXT("mouthPressUR"), TEXT("mouthPressDL"), 
		TEXT("mouthPressDR"), TEXT("mouthLipsPurseUL"), TEXT("mouthLipsPurseUR"), TEXT("mouthLipsPurseDL"), TEXT("mouthLipsPurseDR"), TEXT("mouthLipsTowardsUL"), 
		TEXT("mouthLipsTowardsUR"), TEXT("mouthLipsTowardsDL"), TEXT("mouthLipsTowardsDR"), TEXT("mouthFunnelUL"), TEXT("mouthFunnelUR"), TEXT("mouthFunnelDL"), 
		TEXT("mouthFunnelDR"), TEXT("mouthLipsTogetherUL"), TEXT("mouthLipsTogetherUR"), TEXT("mouthLipsTogetherDL"), TEXT("mouthLipsTogetherDR"), TEXT("mouthUpperLipBiteL"), 
		TEXT("mouthUpperLipBiteR"), TEXT("mouthLowerLipBiteL"), TEXT("mouthLowerLipBiteR"), TEXT("mouthLipsTightenUL"), TEXT("mouthLipsTightenUR"), TEXT("mouthLipsTightenDL"), 
		TEXT("mouthLipsTightenDR"), TEXT("mouthLipsPressL"), TEXT("mouthLipsPressR"), TEXT("mouthSharpCornerPullL"), TEXT("mouthSharpCornerPullR"), TEXT("mouthStickyUC"), 
		TEXT("mouthStickyUINL"), TEXT("mouthStickyUINR"), TEXT("mouthStickyUOUTL"), TEXT("mouthStickyUOUTR"), TEXT("mouthStickyDC"), TEXT("mouthStickyDINL"), 
		TEXT("mouthStickyDINR"), TEXT("mouthStickyDOUTL"), TEXT("mouthStickyDOUTR"), TEXT("mouthLipsStickyLPh1"), TEXT("mouthLipsStickyLPh2"), TEXT("mouthLipsStickyLPh3"), 
		TEXT("mouthLipsStickyRPh1"), TEXT("mouthLipsStickyRPh2"), TEXT("mouthLipsStickyRPh3"), TEXT("mouthLipsPushUL"), TEXT("mouthLipsPushUR"), TEXT("mouthLipsPushDL"), 
		TEXT("mouthLipsPushDR"), TEXT("mouthLipsPullUL"), TEXT("mouthLipsPullUR"), TEXT("mouthLipsPullDL"), TEXT("mouthLipsPullDR"), TEXT("mouthLipsThinUL"), 
		TEXT("mouthLipsThinUR"), TEXT("mouthLipsThinDL"), TEXT("mouthLipsThinDR"), TEXT("mouthLipsThickUL"), TEXT("mouthLipsThickUR"), TEXT("mouthLipsThickDL"), 
		TEXT("mouthLipsThickDR"), TEXT("mouthLipsThinInwardUL"), TEXT("mouthLipsThinInwardUR"), TEXT("mouthLipsThinInwardDL"), TEXT("mouthLipsThinInwardDR"), TEXT("mouthLipsThickInwardUL"), 
		TEXT("mouthLipsThickInwardUR"), TEXT("mouthLipsThickInwardDL"), TEXT("mouthLipsThickInwardDR"), TEXT("mouthCornerSharpenUL"), TEXT("mouthCornerSharpenUR"), TEXT("mouthCornerSharpenDL"), 
		TEXT("mouthCornerSharpenDR"), TEXT("mouthCornerRounderUL"), TEXT("mouthCornerRounderUR"), TEXT("mouthCornerRounderDL"), TEXT("mouthCornerRounderDR"), TEXT("mouthUpperLipTowardsTeethL"), 
		TEXT("mouthUpperLipTowardsTeethR"), TEXT("mouthLowerLipTowardsTeethL"), TEXT("mouthLowerLipTowardsTeethR"), TEXT("mouthUpperLipShiftLeft"), TEXT("mouthUpperLipShiftRight"), TEXT("mouthLowerLipShiftLeft"), 
		TEXT("mouthLowerLipShiftRight"), TEXT("mouthUpperLipRollInL"), TEXT("mouthUpperLipRollInR"), TEXT("mouthUpperLipRollOutL"), TEXT("mouthUpperLipRollOutR"), TEXT("mouthLowerLipRollInL"), 
		TEXT("mouthLowerLipRollInR"), TEXT("mouthLowerLipRollOutL"), TEXT("mouthLowerLipRollOutR"), TEXT("mouthCornerUpL"), TEXT("mouthCornerUpR"), TEXT("mouthCornerDownL"), 
		TEXT("mouthCornerDownR"), TEXT("mouthCornerWideL"), TEXT("mouthCornerWideR"), TEXT("mouthCornerNarrowL"), TEXT("mouthCornerNarrowR"), TEXT("jawOpen"), 
		TEXT("jawLeft"), TEXT("jawRight"), TEXT("jawFwd"), TEXT("jawBack"), TEXT("jawClenchL"), TEXT("jawClenchR"), 
		TEXT("jawChinRaiseDL"), TEXT("jawChinRaiseDR"), TEXT("jawChinRaiseUL"), TEXT("jawChinRaiseUR"), TEXT("jawChinCompressL"), TEXT("jawChinCompressR"), 
		TEXT("jawOpenExtreme"), TEXT("neckStretchL"), TEXT("neckStretchR"), TEXT("neckSwallowPh1"), TEXT("neckSwallowPh2"), TEXT("neckSwallowPh3"), 
		TEXT("neckSwallowPh4"), TEXT("neckMastoidContractL"), TEXT("neckMastoidContractR"), TEXT("neckThroatDown"), TEXT("neckThroatUp"), TEXT("neckDigastricDown"), 
		TEXT("neckDigastricUp"), TEXT("neckThroatExhale"), TEXT("neckThroatInhale"), TEXT("teethUpU"), TEXT("teethUpD"), TEXT("teethDownU"), 
		TEXT("teethDownD"), TEXT("teethLeftU"), TEXT("teethLeftD"), TEXT("teethRightU"), TEXT("teethRightD"), TEXT("teethFwdU"), 
		TEXT("teethFwdD"), TEXT("teethBackU"), TEXT("teethBackD"), TEXT("tongueUp"), TEXT("tongueDown"), TEXT("tongueLeft"), 
		TEXT("tongueRight"), TEXT("tongueOut"), TEXT("tongueIn"), TEXT("tongueBendUp"), TEXT("tongueBendDown"), TEXT("tongueTwistLeft"), 
		TEXT("tongueTwistRight"), TEXT("tongueTipUp"), TEXT("tongueTipDown"), TEXT("tongueTipLeft"), TEXT("tongueTipRight"), TEXT("tongueWide"), 
		TEXT("tongueNarrow"), TEXT("tonguePress"), TEXT("tongueRoll"), TEXT("tongueThick"), TEXT("tongueThin"), 
	};
	static constexpr int32 GNum = UE_ARRAY_COUNT(GCtrl);

	enum ESide : uint8 { SideC = 0, SideL = 1, SideR = 2 };

	struct FNames
	{
		TArray<FName> Curves;
		TMap<FString, int32> Lower;   // lower-case short and full names -> index
		TArray<uint8> Side;
		TArray<uint8> Mouth;          // mouth / jaw / tongue / teeth controls (ducked by speech)
	};

	static const FNames& Names()
	{
		static FNames N;
		if (N.Curves.Num() == 0)
		{
			N.Curves.Reserve(GNum);
			for (int32 i = 0; i < GNum; ++i)
			{
				const FString S(GCtrl[i]);
				N.Curves.Add(FName(*(FString(TEXT("CTRL_expressions_")) + S)));
				N.Lower.Add(S.ToLower(), i);
				N.Lower.Add((FString(TEXT("ctrl_expressions_")) + S).ToLower(), i);
				const TCHAR Last = S[S.Len() - 1];
				N.Side.Add(Last == TEXT('L') ? SideL : (Last == TEXT('R') ? SideR : SideC));
				N.Mouth.Add((S.StartsWith(TEXT("mouth")) || S.StartsWith(TEXT("jaw")) || S.StartsWith(TEXT("tongue")) || S.StartsWith(TEXT("teeth"))) ? 1 : 0);
			}
		}
		return N;
	}

	static int32 Find(const FString& S)
	{
		const int32* I = Names().Lower.Find(S.ToLower());
		return I ? *I : INDEX_NONE;
	}

	struct FSparse
	{
		TArray<int32> Idx;
		TArray<float> Val;
		void Add(int32 I, float V) { Idx.Add(I); Val.Add(V); }
		int32 Num() const { return Idx.Num(); }
	};

	struct FPreset
	{
		FName Name;
		FSparse V;
		float OnsetS = 0.3f, OffsetS = 0.8f, MouthDuck = -1.f;
	};

	struct FArt
	{
		FName Name;
		FSparse Ctrl;
		float TauBefore = 0.05f, TauAfter = 0.05f, Rest = 0.f, Loud = 0.f;
	};

	struct FCat
	{
		TArray<TPair<int32, float>> Overlay;   // channel, k
		float Duck = -1.f, Tremor = 0.f, Base = 0.f, Gain = 0.f, Vowels = 0.f, Breath = 0.f, Flush = 0.f;
		int32 Pose = INDEX_NONE, PoseFear = INDEX_NONE;
	};

	enum class EWhen : uint8 { Plead, Alert, Hurt, Calm, Fear };

	struct FMicroDef
	{
		int32 Preset = INDEX_NONE;
		FVector2D K = FVector2D(0.4, 0.7);
		EWhen When = EWhen::Plead;
		float RatePerMin = 1.f;
	};

	struct FExtraParam
	{
		FName State;
		BRFaceMH::EGroup Group = BRFaceMH::EGroup::Skin;
		FName Param;
		float Scale = 1.f, Offset = 0.f;
	};

	struct FCfg
	{
		int32 Version = -1;
		bool bEnabled = true;
		TArray<FPreset> Presets;
		TMap<FName, int32> PresetIdx;
		TArray<FString> Warnings;
		// channel ids
		int32 PNeutral = INDEX_NONE, PFear = INDEX_NONE, PTerror = INDEX_NONE, PSurprise = INDEX_NONE, PShock = INDEX_NONE, PPain = INDEX_NONE,
		      PAgony = INDEX_NONE, PPlead = INDEX_NONE, PCrying = INDEX_NONE, PAnger = INDEX_NONE, PCower = INDEX_NONE, PExertion = INDEX_NONE,
		      PUnconscious = INDEX_NONE, PDead = INDEX_NONE, PSob = INDEX_NONE;
		// drive
		float FearGain = 1.f, FearGamma = 0.8f, PainDampsFear = 0.5f, TerrorFrom = 0.82f, PainGain = 1.f, PainGamma = 0.75f, AgonyFrom = 0.8f;
		uint32 TerrorStateMask = 0;
		TArray<int32> PainStyles;      // per-person pain-face cluster (Kunz & Lautenbacher 2014), preset ids
		TArray<float> PainStyleW;
		float PalTerror = 0.4f, NostrilLeadS = 0.09f, NostrilLeadDriveS = 0.2f, TremJawGateHz = 0.12f;
		float SurpriseGain = 1.f, StunS = 4.f, StunGain = 0.85f, ShockClassK[5] = {0.f, 0.f, 0.15f, 0.4f, 0.65f}, ImpairedShock = 0.5f;
		float AngerGain = 0.8f, ExertionGain = 1.f, PleadSurrender = 0.6f, PleadPleading = 1.f, PleadFearMin = 0.6f, CowerState = 1.f, NeutralK = 1.f;
		float DeathRelaxS = 0.7f, CnsRelaxS = 0.12f;
		float FbWoundPain = 0.85f, FbPainDecayS = 25.f, FbShockOnHit = 1.f, FbShockDecayS = 0.6f;
		float CryPain = 0.9f, CryFear = 0.45f, CryPlead = 0.55f, CryKick = 0.25f, CryRiseS = 9.f, CryFallS = 40.f, CryFrom = 0.38f, CryMax = 1.f, CryConscMin = 0.5f;
		// dynamics
		float ControlLagS = 0.045f, WriteEps = 0.003f;
		FVector2D LagJitter = FVector2D(0.75, 1.35), HemiBias = FVector2D(0.03, 0.11), Expressivity = FVector2D(0.88, 1.08);
		float LeftChance = 0.7f;
		// micro
		FVector2D MicroOn = FVector2D(0.06, 0.13), MicroHold = FVector2D(0.04, 0.12), MicroOff = FVector2D(0.12, 0.24);
		TArray<FMicroDef> MicroDefs;
		// breathing / sob / tremor / swallow
		float BreathRest = 14.f, BreathMax = 40.f, BreathClass[5] = {14.f, 17.f, 25.f, 34.f, 40.f}, InhaleShare = 0.42f;
		float NostrilRest = 0.06f, NostrilDrive = 0.45f, Throat = 0.18f, MouthFrom = 0.35f, BreathJaw = 0.22f, LipsPart = 0.35f, AccessFrom = 0.7f, Access = 0.35f;
		float SobFrom = 0.3f, SobRise = 0.07f, SobDecay = 0.28f, SobAmp = 0.85f, ChinHz = 4.5f, Chin = 0.22f, SobLipHz = 8.f, SobLip = 0.12f;
		FVector2D SobRate = FVector2D(0.45, 1.3);
		float TremFearFrom = 0.55f, TremLipHz = 7.5f, TremLipAmp = 0.09f, TremJawHz = 9.f, TremJawAmp = 0.035f, TremJawFear = 0.92f;
		int32 TremJawClass = 3;
		float SwallowRate = 1.f, SwallowFear = 2.5f, SwallowGap = 6.f, SwallowDur = 0.9f;
		float BrowEmph = 0.35f, BrowEmphS = 0.12f;   // conversational brow raises on stressed syllables
		// noise
		float NoiseHz[3] = {0.11f, 0.23f, 0.41f};
		FSparse NoiseAmp;
		float MicroMaxM = 25.f, LipsMaxM = 30.f;
		// gaze (face.json gaze + mh overrides)
		float OutDeg = 42.3f, InDeg = 37.6f, UpDeg = 29.7f, DownDeg = 39.9f;
		float LidUpperDown = 0.25f, LidUpperUp = 0.25f, LidLowerDown = 0.35f, LidLowerUp = 0.25f, ShockStare = 0.75f, DeadDiverge = 2.5f;
		FVector2D DeadGaze = FVector2D(-3.0, -6.0);
		FVector2D FixCalm = FVector2D(0.6, 1.8), FixAfraid = FVector2D(0.18, 0.5), FaceScanCm = FVector2D(3.2, 6.5), AversionDeg = FVector2D(8.0, 18.0);
		float ScanCalmDeg = 1.5f, ScanAfraidDeg = 4.f, AversionChance = 0.18f, SaccMsPerDeg = 2.2f, SaccBaseMs = 21.f, MicroDeg = 0.25f, MicroHz = 1.5f;
		// blink (face.json blink + mh)
		float BlinkBase = 17.f, BlinkTalk = 9.f, BlinkStress = 22.f, BlinkMinGap = 0.28f, BlinkClose = 0.085f, BlinkHold = 0.04f, BlinkOpen = 0.19f;
		float BlinkJitter = 0.25f, BlinkPartialChance = 0.15f, BlinkPartialMin = 0.6f, StartleJump = 0.3f, SaccBlinkDeg = 25.f, SaccBlinkChance = 0.5f;
		float BlinkShockRate = 0.35f, BlinkCrying = 14.f, SqueezeChance = 0.5f, SqueezePress = 0.5f;
		// lips
		float LipLead = 0.05f, LipWindow = 0.4f, RestDom = 0.25f, LipSmooth = 0.03f, AmpBase = 0.8f, AmpLoud = 0.45f, LipLoud = 0.2f, JawLoud = 0.35f, ExprMouthDuck = 0.6f;
		TArray<FArt> Arts;
		int32 ArtJaw = INDEX_NONE;
		TArray<float> VisTarget;   // 15 x arts
		TArray<float> VisDom;
		TMap<FName, FCat> Cats;
		// skin
		float SkinHz = 10.f, SkinEps = 0.004f;
		BRFaceMH::EGroup GPallor = BRFaceMH::EGroup::Skin, GCyan = BRFaceMH::EGroup::Skin, GFlush = BRFaceMH::EGroup::Skin, GSweat = BRFaceMH::EGroup::Skin,
		                 GTearL = BRFaceMH::EGroup::Skin, GTearR = BRFaceMH::EGroup::Skin, GEyeRed = BRFaceMH::EGroup::Eyes, GPupil = BRFaceMH::EGroup::Eyes;
		FName NPallor = TEXT("BR_Pallor"), NCyan = TEXT("BR_Cyanosis"), NFlush = TEXT("BR_Flush"), NSweat = TEXT("BR_Sweat"), NTearL = TEXT("BR_TearL"),
		      NTearR = TEXT("BR_TearR"), NEyeRed = TEXT("BR_EyeRed"), NPupil = TEXT("Pupil Dilation");
		TArray<FExtraParam> Extra;
		TArray<FVector2D> LossKnots;
		float PalClass[5] = {0.f, 0.05f, 0.3f, 0.6f, 0.9f}, PalFear = 0.22f, PalDead = 0.85f, PalDeadS = 90.f, PalRise = 6.f, PalFall = 30.f;
		float CyHyp = 0.6f, CyBreath = 0.25f, CyArrest = 0.7f, CyDead = 0.55f, CyDeadS = 120.f, CyRise = 20.f, CyFall = 40.f;
		float FlExert = 0.55f, FlAnger = 0.7f, FlCry = 0.45f, FlPain = 0.2f, FlScreamS = 6.f, FlPallorBlocks = 0.9f, FlRise = 5.f, FlFall = 25.f;
		float SwFear = 0.7f, SwPain = 0.55f, SwExert = 0.6f, SwShock3 = 0.65f, SwRise = 60.f, SwFall = 400.f;
		float TrCry = 1.f, TrAgony = 0.35f, TrPlead = 0.22f, TrDelay = 6.f, TrRise = 20.f, TrFall = 240.f;
		FVector2D TrAsym = FVector2D(0.78, 1.0);
		float ErCry = 0.75f, ErTears = 0.3f, ErRise = 45.f, ErFall = 600.f;
		// pupil
		int32 PupilMode = 0;   // 0 material, 1 rig, 2 both
		float Lum = 400.f, PMin = 2.f, PMax = 8.f, PRef = 4.f, PScaleRef = 1.f, PScalePerMm = 0.22f, PScaleMin = 0.45f, PScaleMax = 1.9f;
		float PArousal = 1.3f, PPainMm = 1.f, PUncMm = 5.f, PDeadMm = 5.2f, PDeadS = 40.f, PConstrict = 0.35f, PDilate = 1.4f, PHippus = 0.12f;
		FVector2D PHippusHz = FVector2D(0.08, 0.31);
		// every control any layer can touch (the update loops run over these only)
		TArray<int32> Used;
	};

	static FCfg GCfg;
	static const TCHAR* GVisKey[15] = {TEXT("sil"), TEXT("PP"), TEXT("FF"), TEXT("TH"), TEXT("DD"), TEXT("kk"), TEXT("CH"), TEXT("SS"),
	                                   TEXT("nn"), TEXT("RR"), TEXT("aa"), TEXT("E"), TEXT("ih"), TEXT("oh"), TEXT("ou")};

	/** "browRaiseIn*" -> browRaiseInL + browRaiseInR; exact names otherwise. Adds (index, side) pairs. */
	static void Expand(const FString& Key, TArray<int32>& Out, TArray<FString>& Warn, const TCHAR* Where)
	{
		if (Key.EndsWith(TEXT("*")))
		{
			const FString B = Key.LeftChop(1);
			for (const TCHAR* S : {TEXT("L"), TEXT("R")})
			{
				const int32 I = Find(B + S);
				if (I == INDEX_NONE)
				{
					Warn.Add(FString::Printf(TEXT("%s: unknown control %s%s"), Where, *B, S));
				}
				else
				{
					Out.Add(I);
				}
			}
			return;
		}
		const int32 I = Find(Key);
		if (I == INDEX_NONE)
		{
			Warn.Add(FString::Printf(TEXT("%s: unknown control %s"), Where, *Key));
		}
		else
		{
			Out.Add(I);
		}
	}

	static void ReadControlMap(const TSharedPtr<FJsonObject>& O, FSparse& Out, TArray<FString>& Warn, const FString& Where)
	{
		if (!O.IsValid())
		{
			return;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : O->Values)
		{
			double D = 0.0;
			if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetNumber(D))
			{
				continue;
			}
			TArray<int32> Is;
			Expand(KV.Key, Is, Warn, *Where);
			for (int32 I : Is)
			{
				Out.Add(I, static_cast<float>(D));
			}
		}
	}

	static FVector2D Range(const TSharedPtr<FJsonObject>& J, const TCHAR* Path, const FVector2D& Def)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(J, Path);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (V.IsValid() && V->TryGetArray(A) && A && A->Num() >= 2)
		{
			return FVector2D((*A)[0]->AsNumber(), (*A)[1]->AsNumber());
		}
		return Def;
	}

	static void ReadFloats(const TSharedPtr<FJsonObject>& J, const TCHAR* Path, float* Out, int32 N)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(J, Path);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (V.IsValid() && V->TryGetArray(A) && A)
		{
			for (int32 i = 0; i < FMath::Min(N, A->Num()); ++i)
			{
				Out[i] = static_cast<float>((*A)[i]->AsNumber());
			}
		}
	}

	static BRFaceMH::EGroup ParseGroup(const FString& S)
	{
		if (S.Equals(TEXT("Eyes"), ESearchCase::IgnoreCase)) { return BRFaceMH::EGroup::Eyes; }
		if (S.Equals(TEXT("Mouth"), ESearchCase::IgnoreCase)) { return BRFaceMH::EGroup::Mouth; }
		if (S.Equals(TEXT("Hair"), ESearchCase::IgnoreCase)) { return BRFaceMH::EGroup::Hair; }
		if (S.Equals(TEXT("All"), ESearchCase::IgnoreCase)) { return BRFaceMH::EGroup::All; }
		return BRFaceMH::EGroup::Skin;
	}

	static void ReadParam(const TSharedPtr<FJsonObject>& J, const TCHAR* Key, BRFaceMH::EGroup& G, FName& N)
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(J, FString(TEXT("skin.params.")) + Key);
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (V.IsValid() && V->TryGetArray(A) && A && A->Num() >= 2)
		{
			G = ParseGroup((*A)[0]->AsString());
			N = FName(*(*A)[1]->AsString());
		}
	}

	static int32 StateBit(const FString& S)
	{
		static const TCHAR* St[] = {TEXT("Calm"), TEXT("Alert"), TEXT("Afraid"), TEXT("Surrender"), TEXT("Pleading"), TEXT("Fleeing"), TEXT("Cowering"),
		                            TEXT("Hurt"), TEXT("Incapacitated"), TEXT("Unconscious"), TEXT("Dead")};
		for (int32 i = 0; i < UE_ARRAY_COUNT(St); ++i)
		{
			if (S.Equals(St[i], ESearchCase::IgnoreCase))
			{
				return i;
			}
		}
		return -1;
	}

	/** Builds one preset's control vector: AUs through the FACS table (probabilistic OR), asym, 'add', then 'ctrl' overrides. */
	static FPreset BuildPreset(const FString& Name, const TSharedPtr<FJsonObject>& P, const TSharedPtr<FJsonObject>& Facs, TArray<FString>& Warn)
	{
		FPreset R;
		R.Name = FName(*Name);
		TArray<float> V;
		V.SetNumZeroed(GNum);
		const FNames& N = Names();
		const float Asym = static_cast<float>(BRData::Num(P, TEXT("asym"), 0.0));
		if (const TSharedPtr<FJsonObject> Au = BRData::Obj(P, TEXT("au")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : Au->Values)
			{
				double K = 0.0;
				if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetNumber(K))
				{
					continue;
				}
				FString Num = KV.Key;
				uint8 OnlySide = SideC;
				if (Num.EndsWith(TEXT("L"))) { OnlySide = SideL; Num.LeftChopInline(1); }
				else if (Num.EndsWith(TEXT("R"))) { OnlySide = SideR; Num.LeftChopInline(1); }
				const TSharedPtr<FJsonObject> Map = BRData::Obj(Facs, Num);
				if (!Map.IsValid())
				{
					Warn.Add(FString::Printf(TEXT("preset %s: unknown AU %s"), *Name, *KV.Key));
					continue;
				}
				FSparse S;
				ReadControlMap(Map, S, Warn, FString::Printf(TEXT("facs %s"), *Num));
				for (int32 i = 0; i < S.Num(); ++i)
				{
					const int32 I = S.Idx[i];
					if (OnlySide != SideC && N.Side[I] != SideC && N.Side[I] != OnlySide)
					{
						continue;
					}
					const float A = FMath::Clamp(static_cast<float>(K) * S.Val[i], 0.f, 1.f);
					V[I] = 1.f - (1.f - V[I]) * (1.f - A);
				}
			}
		}
		{
			FSparse S;
			ReadControlMap(BRData::Obj(P, TEXT("add")), S, Warn, FString::Printf(TEXT("preset %s add"), *Name));
			for (int32 i = 0; i < S.Num(); ++i)
			{
				V[S.Idx[i]] += S.Val[i];
			}
		}
		if (Asym != 0.f)
		{
			for (int32 i = 0; i < GNum; ++i)
			{
				V[i] *= N.Side[i] == SideL ? 1.f + 0.5f * Asym : (N.Side[i] == SideR ? 1.f - 0.5f * Asym : 1.f);
			}
		}
		{
			FSparse S;
			ReadControlMap(BRData::Obj(P, TEXT("ctrl")), S, Warn, FString::Printf(TEXT("preset %s ctrl"), *Name));
			for (int32 i = 0; i < S.Num(); ++i)
			{
				V[S.Idx[i]] = S.Val[i];
			}
		}
		for (int32 i = 0; i < GNum; ++i)
		{
			if (V[i] > 1e-4f)
			{
				R.V.Add(i, FMath::Clamp(V[i], 0.f, 1.f));
			}
		}
		R.OnsetS = static_cast<float>(BRData::Num(P, TEXT("onsetS"), R.OnsetS));
		R.OffsetS = static_cast<float>(BRData::Num(P, TEXT("offsetS"), R.OffsetS));
		R.MouthDuck = static_cast<float>(BRData::Num(P, TEXT("mouthDuck"), -1.0));
		return R;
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
		TArray<FString>& W = C.Warnings;
		// shared with the morph path (face.json): blink scheduling, gaze behaviour, LOD distances
		if (const TSharedPtr<FJsonObject> FJ = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("face.json")))
		{
			auto N = [&FJ](const TCHAR* K, float D) { return static_cast<float>(BRData::Num(FJ, K, D)); };
			C.BlinkBase = N(TEXT("blink.baseRate"), C.BlinkBase); C.BlinkTalk = N(TEXT("blink.talkAdd"), C.BlinkTalk);
			C.BlinkStress = N(TEXT("blink.stressAdd"), C.BlinkStress); C.BlinkMinGap = N(TEXT("blink.minGapS"), C.BlinkMinGap);
			C.BlinkClose = N(TEXT("blink.closeS"), C.BlinkClose); C.BlinkHold = N(TEXT("blink.holdS"), C.BlinkHold); C.BlinkOpen = N(TEXT("blink.openS"), C.BlinkOpen);
			C.BlinkJitter = N(TEXT("blink.jitter"), C.BlinkJitter); C.BlinkPartialChance = N(TEXT("blink.partialChance"), C.BlinkPartialChance);
			C.BlinkPartialMin = N(TEXT("blink.partialMin"), C.BlinkPartialMin); C.StartleJump = N(TEXT("blink.startleShockJump"), C.StartleJump);
			C.SaccBlinkDeg = N(TEXT("blink.saccadeBlinkDeg"), C.SaccBlinkDeg); C.SaccBlinkChance = N(TEXT("blink.saccadeBlinkChance"), C.SaccBlinkChance);
			C.FixCalm = Range(FJ, TEXT("gaze.fixCalmS"), C.FixCalm); C.FixAfraid = Range(FJ, TEXT("gaze.fixAfraidS"), C.FixAfraid);
			C.ScanCalmDeg = N(TEXT("gaze.scanCalmDeg"), C.ScanCalmDeg); C.ScanAfraidDeg = N(TEXT("gaze.scanAfraidDeg"), C.ScanAfraidDeg);
			C.FaceScanCm = Range(FJ, TEXT("gaze.faceScanCm"), C.FaceScanCm); C.AversionChance = N(TEXT("gaze.aversionChance"), C.AversionChance);
			C.AversionDeg = Range(FJ, TEXT("gaze.aversionDeg"), C.AversionDeg); C.SaccMsPerDeg = N(TEXT("gaze.saccMsPerDeg"), C.SaccMsPerDeg);
			C.SaccBaseMs = N(TEXT("gaze.saccBaseMs"), C.SaccBaseMs); C.MicroDeg = N(TEXT("gaze.microDeg"), C.MicroDeg); C.MicroHz = N(TEXT("gaze.microHz"), C.MicroHz);
			C.MicroMaxM = N(TEXT("lod.microMaxM"), C.MicroMaxM); C.LipsMaxM = N(TEXT("lod.lipsMaxM"), C.LipsMaxM);
		}
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("mh_expr.json"));
		if (!J.IsValid())
		{
			W.Add(TEXT("mh_expr.json missing or invalid"));
			C.bEnabled = false;
			GCfg = MoveTemp(C);
			return GCfg;
		}
		auto N = [&J](const TCHAR* K, float D) { return static_cast<float>(BRData::Num(J, K, D)); };
		C.bEnabled = BRData::Bool(J, TEXT("enabled"), true);
		const TSharedPtr<FJsonObject> Facs = BRData::Obj(J, TEXT("facs"));
		if (const TSharedPtr<FJsonObject> P = BRData::Obj(J, TEXT("presets")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : P->Values)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetObject(O) || !O)
				{
					continue;
				}
				C.PresetIdx.Add(FName(*KV.Key), C.Presets.Num());
				C.Presets.Add(BuildPreset(KV.Key, *O, Facs, W));
			}
		}
		auto PI_ = [&C](const TCHAR* Nm) { const int32* I = C.PresetIdx.Find(FName(Nm)); return I ? *I : INDEX_NONE; };
		C.PNeutral = PI_(TEXT("neutral")); C.PFear = PI_(TEXT("fear")); C.PTerror = PI_(TEXT("terror")); C.PSurprise = PI_(TEXT("surprise"));
		C.PShock = PI_(TEXT("shock")); C.PPain = PI_(TEXT("pain")); C.PAgony = PI_(TEXT("agony")); C.PPlead = PI_(TEXT("plead"));
		C.PCrying = PI_(TEXT("crying")); C.PAnger = PI_(TEXT("anger")); C.PCower = PI_(TEXT("cower")); C.PExertion = PI_(TEXT("exertion"));
		C.PUnconscious = PI_(TEXT("unconscious")); C.PDead = PI_(TEXT("dead")); C.PSob = PI_(TEXT("sobBurst"));
		// drive
		C.FearGain = N(TEXT("drive.fearGain"), C.FearGain); C.FearGamma = N(TEXT("drive.fearGamma"), C.FearGamma);
		C.PainDampsFear = N(TEXT("drive.painDampsFear"), C.PainDampsFear); C.TerrorFrom = N(TEXT("drive.terrorFrom"), C.TerrorFrom);
		{
			const TSharedPtr<FJsonValue> V = BRData::Get(J, TEXT("drive.terrorStates"));
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (V.IsValid() && V->TryGetArray(A) && A)
			{
				for (const TSharedPtr<FJsonValue>& E : *A)
				{
					const int32 B = StateBit(E->AsString());
					if (B >= 0) { C.TerrorStateMask |= (1u << B); }
				}
			}
		}
		{
			const TSharedPtr<FJsonObject> PS = BRData::Obj(J, TEXT("drive.painStyles"));
			if (PS.IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : PS->Values)
				{
					double Wt = 0.0;
					const int32 P = PI_(*KV.Key);
					if (P != INDEX_NONE && KV.Value.IsValid() && KV.Value->TryGetNumber(Wt) && Wt > 0.0)
					{
						C.PainStyles.Add(P);
						C.PainStyleW.Add(static_cast<float>(Wt));
					}
					else if (!KV.Key.StartsWith(TEXT("_")))
					{
						W.Add(FString::Printf(TEXT("drive.painStyles: unknown preset %s"), *KV.Key));
					}
				}
			}
		}
		C.PalTerror = N(TEXT("skin.pallor.terror"), C.PalTerror);
		C.NostrilLeadS = N(TEXT("breathing.nostrilLeadS"), C.NostrilLeadS); C.NostrilLeadDriveS = N(TEXT("breathing.nostrilLeadDriveS"), C.NostrilLeadDriveS);
		C.TremJawGateHz = N(TEXT("tremor.jawGateHz"), C.TremJawGateHz);
		C.PainGain = N(TEXT("drive.painGain"), C.PainGain); C.PainGamma = N(TEXT("drive.painGamma"), C.PainGamma); C.AgonyFrom = N(TEXT("drive.agonyFrom"), C.AgonyFrom);
		C.SurpriseGain = N(TEXT("drive.surpriseGain"), C.SurpriseGain); C.StunS = N(TEXT("drive.stunS"), C.StunS); C.StunGain = N(TEXT("drive.stunGain"), C.StunGain);
		ReadFloats(J, TEXT("drive.shockClass"), C.ShockClassK, 5); C.ImpairedShock = N(TEXT("drive.impairedShock"), C.ImpairedShock);
		C.AngerGain = N(TEXT("drive.angerGain"), C.AngerGain); C.ExertionGain = N(TEXT("drive.exertionGain"), C.ExertionGain);
		C.PleadSurrender = N(TEXT("drive.pleadStates.Surrender"), C.PleadSurrender); C.PleadPleading = N(TEXT("drive.pleadStates.Pleading"), C.PleadPleading);
		C.PleadFearMin = N(TEXT("drive.pleadFearMin"), C.PleadFearMin); C.CowerState = N(TEXT("drive.cowerState"), C.CowerState); C.NeutralK = N(TEXT("drive.neutral"), C.NeutralK);
		C.DeathRelaxS = N(TEXT("drive.deathRelaxS"), C.DeathRelaxS); C.CnsRelaxS = N(TEXT("drive.cnsRelaxS"), C.CnsRelaxS);
		C.FbWoundPain = N(TEXT("drive.fallbackWoundPain"), C.FbWoundPain); C.FbPainDecayS = N(TEXT("drive.fallbackPainDecayS"), C.FbPainDecayS);
		C.FbShockOnHit = N(TEXT("drive.fallbackShockOnHit"), C.FbShockOnHit); C.FbShockDecayS = N(TEXT("drive.shockDecayS"), C.FbShockDecayS);
		C.CryPain = N(TEXT("drive.crying.pain"), C.CryPain); C.CryFear = N(TEXT("drive.crying.fear"), C.CryFear); C.CryPlead = N(TEXT("drive.crying.plead"), C.CryPlead);
		C.CryKick = N(TEXT("drive.crying.woundKick"), C.CryKick); C.CryRiseS = N(TEXT("drive.crying.riseS"), C.CryRiseS); C.CryFallS = N(TEXT("drive.crying.fallS"), C.CryFallS);
		C.CryFrom = N(TEXT("drive.crying.from"), C.CryFrom); C.CryMax = N(TEXT("drive.crying.max"), C.CryMax); C.CryConscMin = N(TEXT("drive.crying.consciousMin"), C.CryConscMin);
		// dynamics
		C.ControlLagS = N(TEXT("dynamics.controlLagS"), C.ControlLagS); C.WriteEps = N(TEXT("dynamics.writeEps"), C.WriteEps); C.LagJitter = Range(J, TEXT("dynamics.lagJitter"), C.LagJitter);
		C.LeftChance = N(TEXT("dynamics.leftChance"), C.LeftChance); C.HemiBias = Range(J, TEXT("dynamics.hemiBias"), C.HemiBias);
		C.Expressivity = Range(J, TEXT("dynamics.expressivity"), C.Expressivity);
		// micro
		C.MicroOn = Range(J, TEXT("micro.onsetS"), C.MicroOn); C.MicroHold = Range(J, TEXT("micro.holdS"), C.MicroHold); C.MicroOff = Range(J, TEXT("micro.offsetS"), C.MicroOff);
		{
			const TSharedPtr<FJsonValue> V = BRData::Get(J, TEXT("micro.events"));
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (V.IsValid() && V->TryGetArray(A) && A)
			{
				for (const TSharedPtr<FJsonValue>& E : *A)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (!E.IsValid() || !E->TryGetObject(O) || !O)
					{
						continue;
					}
					FMicroDef M;
					M.Preset = PI_(*BRData::Str(*O, TEXT("preset")));
					M.K = Range(*O, TEXT("k"), M.K);
					M.RatePerMin = static_cast<float>(BRData::Num(*O, TEXT("ratePerMin"), M.RatePerMin));
					const FString Wh = BRData::Str(*O, TEXT("when"), TEXT("plead"));
					M.When = Wh == TEXT("alert") ? EWhen::Alert : Wh == TEXT("hurt") ? EWhen::Hurt : Wh == TEXT("calm") ? EWhen::Calm : Wh == TEXT("fear") ? EWhen::Fear : EWhen::Plead;
					if (M.Preset == INDEX_NONE)
					{
						W.Add(FString::Printf(TEXT("micro: unknown preset %s"), *BRData::Str(*O, TEXT("preset"))));
						continue;
					}
					C.MicroDefs.Add(M);
				}
			}
		}
		// breathing / sob / tremor / swallow / noise
		C.BreathRest = N(TEXT("breathing.restPerMin"), C.BreathRest); C.BreathMax = N(TEXT("breathing.maxPerMin"), C.BreathMax);
		ReadFloats(J, TEXT("breathing.shockClassPerMin"), C.BreathClass, 5); C.InhaleShare = N(TEXT("breathing.inhaleShare"), C.InhaleShare);
		C.NostrilRest = N(TEXT("breathing.nostrilRest"), C.NostrilRest); C.NostrilDrive = N(TEXT("breathing.nostrilDrive"), C.NostrilDrive);
		C.Throat = N(TEXT("breathing.throat"), C.Throat); C.MouthFrom = N(TEXT("breathing.mouthFrom"), C.MouthFrom); C.BreathJaw = N(TEXT("breathing.jawMax"), C.BreathJaw);
		C.LipsPart = N(TEXT("breathing.lipsPart"), C.LipsPart); C.AccessFrom = N(TEXT("breathing.accessoryFrom"), C.AccessFrom); C.Access = N(TEXT("breathing.accessory"), C.Access);
		C.SobFrom = N(TEXT("sob.from"), C.SobFrom); C.SobRate = Range(J, TEXT("sob.ratePerS"), C.SobRate); C.SobRise = N(TEXT("sob.riseS"), C.SobRise);
		C.SobDecay = N(TEXT("sob.decayS"), C.SobDecay); C.SobAmp = N(TEXT("sob.amp"), C.SobAmp); C.ChinHz = N(TEXT("sob.chinHz"), C.ChinHz); C.Chin = N(TEXT("sob.chin"), C.Chin);
		C.SobLipHz = N(TEXT("sob.lipHz"), C.SobLipHz); C.SobLip = N(TEXT("sob.lip"), C.SobLip);
		C.TremFearFrom = N(TEXT("tremor.fearFrom"), C.TremFearFrom); C.TremLipHz = N(TEXT("tremor.lipHz"), C.TremLipHz); C.TremLipAmp = N(TEXT("tremor.lipAmp"), C.TremLipAmp);
		C.TremJawHz = N(TEXT("tremor.jawHz"), C.TremJawHz); C.TremJawAmp = N(TEXT("tremor.jawAmp"), C.TremJawAmp);
		C.TremJawClass = static_cast<int32>(N(TEXT("tremor.jawShockClass"), static_cast<float>(C.TremJawClass))); C.TremJawFear = N(TEXT("tremor.jawFear"), C.TremJawFear);
		C.BrowEmph = N(TEXT("lips.browEmphasis"), C.BrowEmph); C.BrowEmphS = N(TEXT("lips.browEmphasisS"), C.BrowEmphS);
		C.SwallowRate = N(TEXT("swallow.ratePerMin"), C.SwallowRate); C.SwallowFear = N(TEXT("swallow.fearAdd"), C.SwallowFear);
		C.SwallowGap = N(TEXT("swallow.minGapS"), C.SwallowGap); C.SwallowDur = N(TEXT("swallow.durS"), C.SwallowDur);
		ReadFloats(J, TEXT("noise.hz"), C.NoiseHz, 3);
		ReadControlMap(BRData::Obj(J, TEXT("noise.amp")), C.NoiseAmp, W, TEXT("noise.amp"));
		// gaze / blink
		C.OutDeg = N(TEXT("gaze.outDeg"), C.OutDeg); C.InDeg = N(TEXT("gaze.inDeg"), C.InDeg); C.UpDeg = N(TEXT("gaze.upDeg"), C.UpDeg); C.DownDeg = N(TEXT("gaze.downDeg"), C.DownDeg);
		C.LidUpperDown = N(TEXT("gaze.lidUpperDown"), C.LidUpperDown); C.LidUpperUp = N(TEXT("gaze.lidUpperUp"), C.LidUpperUp);
		C.LidLowerDown = N(TEXT("gaze.lidLowerDown"), C.LidLowerDown); C.LidLowerUp = N(TEXT("gaze.lidLowerUp"), C.LidLowerUp);
		C.ShockStare = N(TEXT("gaze.shockStare"), C.ShockStare); C.DeadGaze = Range(J, TEXT("gaze.deadGaze"), C.DeadGaze); C.DeadDiverge = N(TEXT("gaze.deadDiverge"), C.DeadDiverge);
		C.FixCalm = Range(J, TEXT("gaze.fixCalmS"), C.FixCalm); C.FixAfraid = Range(J, TEXT("gaze.fixAfraidS"), C.FixAfraid);
		C.SaccMsPerDeg = N(TEXT("gaze.saccMsPerDeg"), C.SaccMsPerDeg); C.SaccBaseMs = N(TEXT("gaze.saccBaseMs"), C.SaccBaseMs);
		C.BlinkShockRate = N(TEXT("blink.shockRate"), C.BlinkShockRate); C.BlinkCrying = N(TEXT("blink.cryingAdd"), C.BlinkCrying);
		C.SqueezeChance = N(TEXT("blink.squeezeChanceCrying"), C.SqueezeChance); C.SqueezePress = N(TEXT("blink.squeezePress"), C.SqueezePress);
		C.BlinkBase = N(TEXT("blink.baseRate"), C.BlinkBase);
		// lips
		C.LipLead = N(TEXT("lips.leadS"), C.LipLead); C.LipWindow = N(TEXT("lips.windowS"), C.LipWindow); C.RestDom = N(TEXT("lips.restDominance"), C.RestDom);
		C.LipSmooth = N(TEXT("lips.smoothS"), C.LipSmooth); C.AmpBase = N(TEXT("lips.ampBase"), C.AmpBase); C.AmpLoud = N(TEXT("lips.ampLoud"), C.AmpLoud);
		C.LipLoud = N(TEXT("lips.lipLoud"), C.LipLoud); C.JawLoud = N(TEXT("lips.jawLoud"), C.JawLoud); C.ExprMouthDuck = N(TEXT("lips.exprMouthDuck"), C.ExprMouthDuck);
		if (const TSharedPtr<FJsonObject> AO = BRData::Obj(J, TEXT("lips.articulators")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : AO->Values)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetObject(O) || !O)
				{
					continue;
				}
				FArt A;
				A.Name = FName(*KV.Key);
				ReadControlMap(BRData::Obj(*O, TEXT("ctrl")), A.Ctrl, W, FString(TEXT("articulator ")) + KV.Key);
				A.TauBefore = static_cast<float>(BRData::Num(*O, TEXT("tauBeforeS"), A.TauBefore));
				A.TauAfter = static_cast<float>(BRData::Num(*O, TEXT("tauAfterS"), A.TauAfter));
				A.Rest = static_cast<float>(BRData::Num(*O, TEXT("rest"), 0.0));
				A.Loud = static_cast<float>(BRData::Num(*O, TEXT("loud"), 0.0));
				if (KV.Key == TEXT("jaw"))
				{
					C.ArtJaw = C.Arts.Num();
				}
				C.Arts.Add(MoveTemp(A));
			}
		}
		const int32 NA = C.Arts.Num();
		C.VisTarget.SetNumZeroed(15 * NA);
		C.VisDom.SetNumZeroed(15 * NA);
		for (int32 v = 0; v < 15; ++v)
		{
			for (int32 a = 0; a < NA; ++a)
			{
				C.VisTarget[v * NA + a] = C.Arts[a].Rest;
				C.VisDom[v * NA + a] = 0.f;
			}
			const TSharedPtr<FJsonObject> VO = BRData::Obj(J, FString::Printf(TEXT("lips.visemes.%s"), GVisKey[v]));
			if (!VO.IsValid())
			{
				W.Add(FString::Printf(TEXT("lips.visemes: missing %s"), GVisKey[v]));
				continue;
			}
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : VO->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
				int32 Ai = INDEX_NONE;
				for (int32 a = 0; a < NA; ++a)
				{
					if (C.Arts[a].Name == FName(*KV.Key)) { Ai = a; break; }
				}
				if (Ai == INDEX_NONE || !KV.Value.IsValid() || !KV.Value->TryGetArray(A) || !A || A->Num() < 2)
				{
					if (!KV.Key.StartsWith(TEXT("_"))) { W.Add(FString::Printf(TEXT("viseme %s: bad articulator %s"), GVisKey[v], *KV.Key)); }
					continue;
				}
				C.VisTarget[v * NA + Ai] = static_cast<float>((*A)[0]->AsNumber());
				C.VisDom[v * NA + Ai] = static_cast<float>((*A)[1]->AsNumber());
			}
		}
		if (const TSharedPtr<FJsonObject> CO = BRData::Obj(J, TEXT("lips.categories")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : CO->Values)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (KV.Key.StartsWith(TEXT("_")) || !KV.Value.IsValid() || !KV.Value->TryGetObject(O) || !O)
				{
					continue;
				}
				FCat Ct;
				if (const TSharedPtr<FJsonObject> Ov = BRData::Obj(*O, TEXT("overlay")))
				{
					for (const TPair<FString, TSharedPtr<FJsonValue>>& E : Ov->Values)
					{
						double K = 0.0;
						const int32 P = PI_(*E.Key);
						if (P != INDEX_NONE && E.Value.IsValid() && E.Value->TryGetNumber(K))
						{
							Ct.Overlay.Add(TPair<int32, float>(P, static_cast<float>(K)));
						}
						else if (!E.Key.StartsWith(TEXT("_")))
						{
							W.Add(FString::Printf(TEXT("category %s: unknown overlay %s"), *KV.Key, *E.Key));
						}
					}
				}
				Ct.Duck = static_cast<float>(BRData::Num(*O, TEXT("duck"), -1.0));
				Ct.Tremor = static_cast<float>(BRData::Num(*O, TEXT("tremor"), 0.0));
				Ct.Base = static_cast<float>(BRData::Num(*O, TEXT("base"), 0.0));
				Ct.Gain = static_cast<float>(BRData::Num(*O, TEXT("gain"), 0.0));
				Ct.Vowels = static_cast<float>(BRData::Num(*O, TEXT("vowels"), 0.0));
				Ct.Breath = static_cast<float>(BRData::Num(*O, TEXT("breath"), 0.0));
				Ct.Flush = static_cast<float>(BRData::Num(*O, TEXT("flush"), 0.0));
				const FString Pose = BRData::Str(*O, TEXT("pose")), PoseF = BRData::Str(*O, TEXT("poseFear"));
				Ct.Pose = Pose.IsEmpty() ? INDEX_NONE : PI_(*Pose);
				Ct.PoseFear = PoseF.IsEmpty() ? Ct.Pose : PI_(*PoseF);
				if (!Pose.IsEmpty() && Ct.Pose == INDEX_NONE) { W.Add(FString::Printf(TEXT("category %s: unknown pose %s"), *KV.Key, *Pose)); }
				C.Cats.Add(FName(*KV.Key), MoveTemp(Ct));
			}
		}
		// skin
		C.SkinHz = N(TEXT("skin.writeHz"), C.SkinHz); C.SkinEps = N(TEXT("skin.eps"), C.SkinEps);
		ReadParam(J, TEXT("pallor"), C.GPallor, C.NPallor); ReadParam(J, TEXT("cyanosis"), C.GCyan, C.NCyan); ReadParam(J, TEXT("flush"), C.GFlush, C.NFlush);
		ReadParam(J, TEXT("sweat"), C.GSweat, C.NSweat); ReadParam(J, TEXT("tearL"), C.GTearL, C.NTearL); ReadParam(J, TEXT("tearR"), C.GTearR, C.NTearR);
		ReadParam(J, TEXT("eyeRed"), C.GEyeRed, C.NEyeRed);
		{
			const TSharedPtr<FJsonValue> V = BRData::Get(J, TEXT("skin.extra"));
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (V.IsValid() && V->TryGetArray(A) && A)
			{
				for (const TSharedPtr<FJsonValue>& E : *A)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (E.IsValid() && E->TryGetObject(O) && O)
					{
						FExtraParam X;
						X.State = FName(*BRData::Str(*O, TEXT("state")));
						X.Group = ParseGroup(BRData::Str(*O, TEXT("group"), TEXT("Skin")));
						X.Param = FName(*BRData::Str(*O, TEXT("param")));
						X.Scale = static_cast<float>(BRData::Num(*O, TEXT("scale"), 1.0));
						X.Offset = static_cast<float>(BRData::Num(*O, TEXT("offset"), 0.0));
						if (!X.Param.IsNone()) { C.Extra.Add(X); }
					}
				}
			}
		}
		{
			const TSharedPtr<FJsonValue> V = BRData::Get(J, TEXT("skin.pallor.lossKnots"));
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (V.IsValid() && V->TryGetArray(A) && A)
			{
				for (const TSharedPtr<FJsonValue>& E : *A)
				{
					const TArray<TSharedPtr<FJsonValue>>* P = nullptr;
					if (E.IsValid() && E->TryGetArray(P) && P && P->Num() >= 2)
					{
						C.LossKnots.Add(FVector2D((*P)[0]->AsNumber(), (*P)[1]->AsNumber()));
					}
				}
			}
			if (C.LossKnots.Num() == 0)
			{
				C.LossKnots = {FVector2D(0.1, 0.0), FVector2D(0.15, 0.15), FVector2D(0.3, 0.5), FVector2D(0.4, 0.8), FVector2D(0.5, 1.0)};
			}
		}
		ReadFloats(J, TEXT("skin.pallor.shockClass"), C.PalClass, 5);
		C.PalFear = N(TEXT("skin.pallor.fear"), C.PalFear); C.PalDead = N(TEXT("skin.pallor.dead"), C.PalDead); C.PalDeadS = N(TEXT("skin.pallor.deadRiseS"), C.PalDeadS);
		C.PalRise = N(TEXT("skin.pallor.riseS"), C.PalRise); C.PalFall = N(TEXT("skin.pallor.fallS"), C.PalFall);
		C.CyHyp = N(TEXT("skin.cyanosis.hypoxia"), C.CyHyp); C.CyBreath = N(TEXT("skin.cyanosis.breathing"), C.CyBreath); C.CyArrest = N(TEXT("skin.cyanosis.arrest"), C.CyArrest);
		C.CyDead = N(TEXT("skin.cyanosis.dead"), C.CyDead); C.CyDeadS = N(TEXT("skin.cyanosis.deadRiseS"), C.CyDeadS);
		C.CyRise = N(TEXT("skin.cyanosis.riseS"), C.CyRise); C.CyFall = N(TEXT("skin.cyanosis.fallS"), C.CyFall);
		C.FlExert = N(TEXT("skin.flush.exertion"), C.FlExert); C.FlAnger = N(TEXT("skin.flush.anger"), C.FlAnger); C.FlCry = N(TEXT("skin.flush.crying"), C.FlCry);
		C.FlPain = N(TEXT("skin.flush.pain"), C.FlPain); C.FlScreamS = N(TEXT("skin.flush.screamHeatS"), C.FlScreamS);
		C.FlPallorBlocks = N(TEXT("skin.flush.pallorBlocks"), C.FlPallorBlocks); C.FlRise = N(TEXT("skin.flush.riseS"), C.FlRise); C.FlFall = N(TEXT("skin.flush.fallS"), C.FlFall);
		C.SwFear = N(TEXT("skin.sweat.fear"), C.SwFear); C.SwPain = N(TEXT("skin.sweat.pain"), C.SwPain); C.SwExert = N(TEXT("skin.sweat.exertion"), C.SwExert);
		C.SwShock3 = N(TEXT("skin.sweat.shockClass3"), C.SwShock3); C.SwRise = N(TEXT("skin.sweat.riseS"), C.SwRise); C.SwFall = N(TEXT("skin.sweat.fallS"), C.SwFall);
		C.TrCry = N(TEXT("skin.tears.crying"), C.TrCry); C.TrAgony = N(TEXT("skin.tears.agony"), C.TrAgony); C.TrPlead = N(TEXT("skin.tears.plead"), C.TrPlead);
		C.TrDelay = N(TEXT("skin.tears.delayS"), C.TrDelay); C.TrRise = N(TEXT("skin.tears.riseS"), C.TrRise); C.TrFall = N(TEXT("skin.tears.fallS"), C.TrFall);
		C.TrAsym = Range(J, TEXT("skin.tears.asym"), C.TrAsym);
		C.ErCry = N(TEXT("skin.eyeRed.crying"), C.ErCry); C.ErTears = N(TEXT("skin.eyeRed.tears"), C.ErTears); C.ErRise = N(TEXT("skin.eyeRed.riseS"), C.ErRise); C.ErFall = N(TEXT("skin.eyeRed.fallS"), C.ErFall);
		// pupil
		{
			const FString M = BRData::Str(J, TEXT("pupil.mode"), TEXT("material"));
			C.PupilMode = M == TEXT("rig") ? 1 : (M == TEXT("both") ? 2 : 0);
			C.GPupil = ParseGroup(BRData::Str(J, TEXT("pupil.group"), TEXT("Eyes")));
			C.NPupil = FName(*BRData::Str(J, TEXT("pupil.param"), TEXT("Pupil Dilation")));
		}
		C.Lum = N(TEXT("pupil.adaptLuminanceCdM2"), C.Lum); C.PMin = N(TEXT("pupil.minMm"), C.PMin); C.PMax = N(TEXT("pupil.maxMm"), C.PMax); C.PRef = N(TEXT("pupil.refMm"), C.PRef);
		C.PScaleRef = N(TEXT("pupil.scaleAtRef"), C.PScaleRef); C.PScalePerMm = N(TEXT("pupil.scalePerMm"), C.PScalePerMm);
		C.PScaleMin = N(TEXT("pupil.scaleMin"), C.PScaleMin); C.PScaleMax = N(TEXT("pupil.scaleMax"), C.PScaleMax);
		C.PArousal = N(TEXT("pupil.arousalMm"), C.PArousal); C.PPainMm = N(TEXT("pupil.painMm"), C.PPainMm); C.PUncMm = N(TEXT("pupil.unconsciousMm"), C.PUncMm);
		C.PDeadMm = N(TEXT("pupil.deadMm"), C.PDeadMm); C.PDeadS = N(TEXT("pupil.deadS"), C.PDeadS); C.PConstrict = N(TEXT("pupil.constrictS"), C.PConstrict);
		C.PDilate = N(TEXT("pupil.dilateS"), C.PDilate); C.PHippus = N(TEXT("pupil.hippusMm"), C.PHippus); C.PHippusHz = Range(J, TEXT("pupil.hippusHz"), C.PHippusHz);
		// the controls any layer can write
		{
			TBitArray<> U(false, GNum);
			for (const FPreset& P : C.Presets) { for (int32 I : P.V.Idx) { U[I] = true; } }
			for (const FArt& A : C.Arts) { for (int32 I : A.Ctrl.Idx) { U[I] = true; } }
			for (int32 I : C.NoiseAmp.Idx) { U[I] = true; }
			static const TCHAR* Dyn[] = {TEXT("eyeLookUpL"), TEXT("eyeLookUpR"), TEXT("eyeLookDownL"), TEXT("eyeLookDownR"), TEXT("eyeLookLeftL"), TEXT("eyeLookLeftR"),
			                             TEXT("eyeLookRightL"), TEXT("eyeLookRightR"), TEXT("eyeBlinkL"), TEXT("eyeBlinkR"), TEXT("eyeWidenL"), TEXT("eyeWidenR"),
			                             TEXT("eyeUpperLidUpL"), TEXT("eyeUpperLidUpR"), TEXT("eyeLowerLidDownL"), TEXT("eyeLowerLidDownR"), TEXT("eyeLowerLidUpL"),
			                             TEXT("eyeLowerLidUpR"), TEXT("eyeLidPressL"), TEXT("eyeLidPressR"), TEXT("eyePupilWideL"), TEXT("eyePupilWideR"),
			                             TEXT("eyePupilNarrowL"), TEXT("eyePupilNarrowR"), TEXT("noseNostrilDilateL"), TEXT("noseNostrilDilateR"),
			                             TEXT("neckThroatInhale"), TEXT("neckThroatExhale"), TEXT("jawOpen"), TEXT("mouthLowerLipDepressL"), TEXT("mouthLowerLipDepressR"),
			                             TEXT("mouthUpperLipRaiseL"), TEXT("mouthUpperLipRaiseR"), TEXT("neckMastoidContractL"), TEXT("neckMastoidContractR"),
			                             TEXT("neckStretchL"), TEXT("neckStretchR"), TEXT("jawChinRaiseDL"), TEXT("jawChinRaiseDR"), TEXT("mouthStretchL"),
			                             TEXT("mouthStretchR"), TEXT("neckSwallowPh1"), TEXT("neckSwallowPh2"), TEXT("neckSwallowPh3"), TEXT("neckSwallowPh4"),
			                             TEXT("mouthLipsTogetherUL"), TEXT("mouthLipsTogetherUR"), TEXT("mouthLipsTogetherDL"), TEXT("mouthLipsTogetherDR"),
			                             TEXT("jawClenchL"), TEXT("jawClenchR")};
			for (const TCHAR* D : Dyn)
			{
				const int32 I = Find(D);
				if (I != INDEX_NONE) { U[I] = true; }
			}
			for (int32 i = 0; i < GNum; ++i) { if (U[i]) { C.Used.Add(i); } }
		}
		for (const FString& S : W)
		{
			UE_LOG(LogBRFaceMH, Warning, TEXT("BRFACEMH config: %s"), *S);
		}
		UE_LOG(LogBRFaceMH, Log, TEXT("BRFACEMH config v%d: %d presets, %d articulators, %d categories, %d micro events, %d used controls, %d warnings"),
		       Ver, C.Presets.Num(), C.Arts.Num(), C.Cats.Num(), C.MicroDefs.Num(), C.Used.Num(), W.Num());
		GCfg = MoveTemp(C);
		return GCfg;
	}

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

	static float Or(float A, float B)
	{
		A = FMath::Clamp(A, 0.f, 1.f);
		B = FMath::Clamp(B, 0.f, 1.f);
		return 1.f - (1.f - A) * (1.f - B);
	}

	/** first-order approach with separate rise / fall time constants */
	static float Lag(float X, float Tgt, float Dt, float RiseS, float FallS)
	{
		const float Tau = FMath::Max(0.005f, Tgt > X ? RiseS : FallS);
		return X + (Tgt - X) * (1.f - FMath::Exp(-Dt / Tau));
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

	static float Knots(const TArray<FVector2D>& K, float X)
	{
		if (K.Num() == 0)
		{
			return 0.f;
		}
		if (X <= K[0].X)
		{
			return static_cast<float>(K[0].Y);
		}
		for (int32 i = 1; i < K.Num(); ++i)
		{
			if (X <= K[i].X)
			{
				const double U = (X - K[i - 1].X) / FMath::Max(1e-6, K[i].X - K[i - 1].X);
				return static_cast<float>(FMath::Lerp(K[i - 1].Y, K[i].Y, U));
			}
		}
		return static_cast<float>(K.Last().Y);
	}

	static int32 Ctl(const TCHAR* S)
	{
		return Find(S);
	}

	// hot-path names (an FName built from a string hashes + locks: keep them out of the per-update path)
	static const FName& NDead() { static const FName N(TEXT("dead")); return N; }
	static const FName& NUnconscious() { static const FName N(TEXT("unconscious")); return N; }
	static const FName& NCrying() { static const FName N(TEXT("crying")); return N; }
	static const FName& NDefault() { static const FName N(TEXT("default")); return N; }
}

// ── public helpers ──────────────────────────────────────────────────────────────────────────────────────────────────
int32 BRFaceMH::NumControls() { return BRFaceMHImpl::GNum; }
const TCHAR* BRFaceMH::ControlShortName(int32 Index) { return Index >= 0 && Index < BRFaceMHImpl::GNum ? BRFaceMHImpl::GCtrl[Index] : TEXT(""); }
FName BRFaceMH::ControlCurve(int32 Index)
{
	const BRFaceMHImpl::FNames& N = BRFaceMHImpl::Names();
	return N.Curves.IsValidIndex(Index) ? N.Curves[Index] : NAME_None;
}
int32 BRFaceMH::ControlIndex(const FString& Name) { return BRFaceMHImpl::Find(Name); }
bool BRFaceMH::HasPreset(FName Preset) { return BRFaceMHImpl::Cfg().PresetIdx.Contains(Preset); }
TArray<FName> BRFaceMH::PresetNames()
{
	TArray<FName> Out;
	for (const BRFaceMHImpl::FPreset& P : BRFaceMHImpl::Cfg().Presets)
	{
		Out.Add(P.Name);
	}
	return Out;
}
const TArray<FString>& BRFaceMH::ConfigWarnings() { return BRFaceMHImpl::Cfg().Warnings; }
bool BRFaceMH::IsEnabled() { return BRFaceMHImpl::Cfg().bEnabled; }
void BRFaceMH::GetFallback(float& OutWoundPain, float& OutPainDecayS, float& OutShockOnHit, float& OutShockDecayS)
{
	const BRFaceMHImpl::FCfg& C = BRFaceMHImpl::Cfg();
	OutWoundPain = C.FbWoundPain;
	OutPainDecayS = C.FbPainDecayS;
	OutShockOnHit = C.FbShockOnHit;
	OutShockDecayS = C.FbShockDecayS;
}
namespace BRFaceMHImpl
{
	static int64 GDrvUpdates = 0;
	static double GDrvSeconds = 0.0;
}
void BRFaceMH::GetDriverCost(int64& OutUpdates, double& OutSeconds)
{
	OutUpdates = BRFaceMHImpl::GDrvUpdates;
	OutSeconds = BRFaceMHImpl::GDrvSeconds;
}
TArray<float> BRFaceMH::PresetVector(FName Preset)
{
	TArray<float> V;
	const BRFaceMHImpl::FCfg& C = BRFaceMHImpl::Cfg();
	if (const int32* I = C.PresetIdx.Find(Preset))
	{
		V.SetNumZeroed(BRFaceMHImpl::GNum);
		const BRFaceMHImpl::FSparse& S = C.Presets[*I].V;
		for (int32 k = 0; k < S.Num(); ++k)
		{
			V[S.Idx[k]] = S.Val[k];
		}
	}
	return V;
}

// ── driver ──────────────────────────────────────────────────────────────────────────────────────────────────────────
BRFaceMH::FDriver::FDriver()
{
	Init(0x5EED);
}

void BRFaceMH::FDriver::Init(uint32 InSeed)
{
	using namespace BRFaceMHImpl;
	Seed = InSeed;
	Rng.Initialize(static_cast<int32>(InSeed));
	const FCfg& C = Cfg();
	const bool bLeft = Rng.FRand() < C.LeftChance;
	const float B = Rng.FRandRange(static_cast<float>(C.HemiBias.X), static_cast<float>(C.HemiBias.Y));
	HemiL = bLeft ? 1.f + 0.5f * B : 1.f - 0.5f * B;
	HemiR = bLeft ? 1.f - 0.5f * B : 1.f + 0.5f * B;
	Expressivity = Rng.FRandRange(static_cast<float>(C.Expressivity.X), static_cast<float>(C.Expressivity.Y));
	LagJitter.SetNumUninitialized(GNum);
	Phase.SetNumUninitialized(GNum * 3);
	for (int32 i = 0; i < GNum; ++i)
	{
		LagJitter[i] = Rng.FRandRange(static_cast<float>(C.LagJitter.X), static_cast<float>(C.LagJitter.Y));
		for (int32 k = 0; k < 3; ++k)
		{
			Phase[i * 3 + k] = Rng.FRandRange(0.f, 2.f * UE_PI);
		}
	}
	const float TA = Rng.FRandRange(static_cast<float>(C.TrAsym.X), static_cast<float>(C.TrAsym.Y));
	const bool bTearL = Rng.FRand() < 0.5f;
	TearMulL = bTearL ? 1.f : TA;
	TearMulR = bTearL ? TA : 1.f;
	BreathPhase = Rng.FRandRange(0.f, 2.f * UE_PI);
	PainStyleU = Rng.FRand();
	Cur.SetNumZeroed(GNum);
	Applied.SetNumZeroed(GNum);
	Written.SetNumZeroed(GNum);
	BufE.SetNumZeroed(GNum);
	BufF.SetNumZeroed(GNum);
	bFirst = true;
	CfgVersion = -1;
}

float BRFaceMH::FDriver::K(int32 P) const
{
	return ChanK.IsValidIndex(P) ? ChanK[P] : 0.f;
}

void BRFaceMH::FDriver::Update(const FInputs& In, float Dt, ISink& Out)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	if (!C.bEnabled)
	{
		return;
	}
	const double TStart = FPlatformTime::Seconds();
	ON_SCOPE_EXIT
	{
		GDrvSeconds += FPlatformTime::Seconds() - TStart;
		++GDrvUpdates;
	};
	if (CfgVersion != C.Version)
	{
		Chan.SetNum(C.Presets.Num());
		ChanTarget.SetNumZeroed(C.Presets.Num());
		ChanK.SetNumZeroed(C.Presets.Num());
		ArtCur.SetNumZeroed(C.Arts.Num());
		ArtT.SetNumZeroed(C.Arts.Num());
		Micro.Reset();
		CfgVersion = C.Version;
	}
	const double Now = In.Now;
	if (bFirst)
	{
		NextBlinkAt = Now + Rng.FRandRange(0.3f, 3.f);
		NextFixAt = Now + Rng.FRandRange(0.1f, 0.8f);
		NextSwallowAt = Now + Rng.FRandRange(4.f, 40.f);
		NextMicroAt = Now + Rng.FRandRange(1.f, 4.f);
		NextSobAt = Now;
		LastWoundSeen = In.LastWoundAt;
		LastShock = In.Affect.Shock;
		bFirst = false;
	}
	Dt = FMath::Clamp(Dt, 0.f, 0.5f);
	// a test / scripted preset decides alone whether the face is slack (as in the morph path)
	if (!In.ExprOverride.IsNone())
	{
		bDeadNow = In.ExprOverride == NDead();
		bUncNow = In.ExprOverride == NUnconscious();
	}
	else
	{
		bDeadNow = In.bDead;
		bUncNow = !bDeadNow && In.bUnconscious;
	}
	bAwakeNow = !bDeadNow && !bUncNow;

	UpdateLips(In, Dt);
	UpdateChannels(In, Dt);
	// per-control lag (per-person jitter de-synchronises the regions a little, as in spontaneous expressions)
	{
		const float Base = bDeadNow && In.bCnsDeath ? 0.02f : C.ControlLagS;
		for (const int32 i : C.Used)
		{
			const float A = 1.f - FMath::Exp(-Dt / FMath::Max(0.005f, Base * LagJitter[i]));
			Cur[i] += (BufE[i] - Cur[i]) * A;
			BufF[i] = Cur[i];
		}
	}
	UpdatePhysiology(In, Dt);
	// lip articulators on top of the (ducked) expression
	for (int32 a = 0; a < C.Arts.Num(); ++a)
	{
		const float V = ArtCur.IsValidIndex(a) ? ArtCur[a] : 0.f;
		if (V <= 1e-4f)
		{
			continue;
		}
		const FSparse& S = C.Arts[a].Ctrl;
		for (int32 k = 0; k < S.Num(); ++k)
		{
			BufF[S.Idx[k]] = Or(BufF[S.Idx[k]], V * S.Val[k]);
		}
	}
	UpdateGaze(In, Dt);
	UpdateBlink(In, Dt);
	UpdateSkin(In, Dt, Out);

	// apply (changed values only)
	const FNames& Nm = Names();
	int32 Writes = 0;
	auto Put = [&](int32 i, float V)
	{
		V = FMath::Clamp(V, 0.f, 1.f);
		if (V < 1e-4f)
		{
			if (!Written[i])
			{
				return;   // never used: nothing to send
			}
			V = 1e-4f;    // MHRIG: 0 removes the curve and rebuilds its name list; keep used curves alive at ~0
		}
		if (FMath::Abs(V - Applied[i]) > C.WriteEps || (V <= 1e-4f && Applied[i] > 1e-4f))
		{
			Out.SetControl(i, Nm.Curves[i], V);
			Applied[i] = V;
			Written[i] = 1;
			++Writes;
		}
	};
	if (In.ControlOverrides && In.ControlOverrides->Num() > 0)
	{
		for (const TPair<int32, float>& KV : *In.ControlOverrides)
		{
			if (KV.Key >= 0 && KV.Key < GNum)
			{
				BufF[KV.Key] = KV.Value;
			}
		}
		for (const TPair<int32, float>& KV : *In.ControlOverrides)
		{
			if (KV.Key >= 0 && KV.Key < GNum && !C.Used.Contains(KV.Key))
			{
				Put(KV.Key, KV.Value);
			}
		}
	}
	for (const int32 i : C.Used)
	{
		Put(i, BufF[i]);
	}
	St.LastWrites = Writes;
	St.Gaze = GazeCur;
	St.Crying = CryK;
	St.Distress = Distress;
	St.SpeechAct = SpeechAct;
	St.bTalking = SpeechAct > 0.05f;
	{
		float Best = 0.f;
		St.TopChannel = NAME_None;
		for (int32 e = 0; e < ChanK.Num(); ++e)
		{
			if (e != C.PNeutral && ChanK[e] > Best)
			{
				Best = ChanK[e];
				St.TopChannel = C.Presets[e].Name;
			}
		}
	}
	LastNow = Now;
}

void BRFaceMH::FDriver::ReleaseAll(ISink& Out)
{
	const BRFaceMHImpl::FNames& Nm = BRFaceMHImpl::Names();
	for (int32 i = 0; i < Applied.Num(); ++i)
	{
		if (Written[i] && Applied[i] != 0.f)
		{
			Out.SetControl(i, Nm.Curves[i], 0.f);
			Applied[i] = 0.f;
		}
	}
}

void BRFaceMH::FDriver::UpdateLips(const FInputs& In, float Dt)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	const int32 NA = C.Arts.Num();
	LineEnv = 0.f;
	LineLoud = 0.f;
	LineCat = nullptr;
	bLineVerbal = false;
	SpeechAct = 0.f;
	for (int32 a = 0; a < NA; ++a)
	{
		ArtT[a] = C.Arts[a].Rest;
	}
	const FBRVoiceLineInfo* L = In.Line;
	// agonal / dying sounds still move an unconscious person's jaw; nothing moves a dead face
	const bool bAllowed = L && In.bLineActive && In.DistM <= C.LipsMaxM && !bDeadNow && (bAwakeNow || !L->bVerbal);
	if (bAllowed)
	{
		const float Tl = In.LineT;
		const float Dur = FMath::Max(0.05f, L->DurationS);
		const float Env = Smooth01(Tl / 0.06f) * Smooth01((Dur - Tl) / 0.08f);
		float Loud = LoudAt(L->Loudness, Tl);
		if (Loud < 0.f)
		{
			Loud = 0.6f + 0.15f * FMath::Sin(2.f * UE_PI * 4.3f * Tl);
		}
		Loud = FMath::Clamp(Loud, 0.f, 1.f);
		const FCat* Cat = C.Cats.Find(L->Category);
		if (!Cat)
		{
			Cat = C.Cats.Find(NDefault());
		}
		LineCat = Cat;
		LineEnv = Env;
		LineLoud = Loud * Env;
		const int32 NK = L->Visemes.Num();
		const bool bVerbal = L->bVerbal && NK > 0;
		if (NK > 0 && NA > 0)
		{
			// per-articulator Cohen-Massaro dominance blend over the viseme segments around the (lead-shifted) time
			const float Te = Tl + C.LipLead;
			TArray<float, TInlineAllocator<16>> Num, Den;
			Num.SetNumZeroed(NA);
			Den.SetNumZeroed(NA);
			for (int32 a = 0; a < NA; ++a)
			{
				Num[a] = C.Arts[a].Rest * C.RestDom;
				Den[a] = C.RestDom;
			}
			for (int32 k = 0; k < NK; ++k)
			{
				const FBRViseme& Key = L->Visemes[k];
				const float S0 = Key.TimeS;
				const float S1 = k + 1 < NK ? FMath::Max(S0 + 0.01f, L->Visemes[k + 1].TimeS) : S0 + 0.12f;
				const float Len = S1 - S0;
				const float Core0 = S0 + 0.25f * Len, Core1 = S1 - 0.25f * Len;
				const float Before = Core0 - Te;   // > 0: the segment is still ahead (anticipation)
				const float After = Te - Core1;    // > 0: the segment is past (carry-over)
				const float Off = FMath::Max(0.f, FMath::Max(Before, After));
				if (Off > C.LipWindow)
				{
					continue;
				}
				const int32 V = FMath::Clamp<int32>(Key.Viseme, 0, 14);
				const float Wt = FMath::Max(0.f, Key.Weight);
				for (int32 a = 0; a < NA; ++a)
				{
					float Dom = C.VisDom[V * NA + a];
					float Tgt = C.VisTarget[V * NA + a];
					if (Dom <= 0.f)
					{
						Dom = 0.15f;   // no opinion: weak pull toward rest, neighbours decide
						Tgt = C.Arts[a].Rest;
					}
					const float Tau = FMath::Max(0.005f, Before > 0.f ? C.Arts[a].TauBefore : C.Arts[a].TauAfter);
					const float D = Dom * Wt * FMath::Exp(-Off / Tau);
					Num[a] += D * Tgt;
					Den[a] += D;
				}
			}
			const float VowelScale = bVerbal ? 1.f : (Cat ? Cat->Vowels : 0.4f) * (0.5f + Loud);
			for (int32 a = 0; a < NA; ++a)
			{
				float V = Den[a] > 0.f ? Num[a] / Den[a] : C.Arts[a].Rest;
				if (a == C.ArtJaw)
				{
					// loud speech opens the jaw wider (Schulman 1989); shouted lines more
					V *= (C.AmpBase + C.AmpLoud * Loud) * (1.f + C.JawLoud * Loud * Loud);
				}
				else
				{
					V *= (1.f - C.LipLoud) + C.LipLoud * (0.5f + Loud);
				}
				ArtT[a] = V * Env * VowelScale;
			}
		}
		bLineVerbal = bVerbal;
		SpeechAct = bVerbal ? Env : 0.f;
		if (bVerbal && L->Loudness.Num() > 0)
		{
			// eyebrows rise with the stressed syllables' pitch / loudness peaks (Ekman 1979; Cave et al. 1996)
			const float Rise = Loud - FMath::Clamp(LoudAt(L->Loudness, Tl - C.BrowEmphS), 0.f, 1.f);
			EmphTgt = FMath::Clamp(Rise * 3.f, 0.f, 1.f) * Loud * Env;
		}
	}
	const float KL = 1.f - FMath::Exp(-Dt / FMath::Max(0.005f, C.LipSmooth));
	for (int32 a = 0; a < NA; ++a)
	{
		ArtCur[a] += (ArtT[a] - ArtCur[a]) * KL;
	}
	if (!bAllowed || !bLineVerbal)
	{
		EmphTgt = 0.f;
	}
	Emph = Lag(Emph, EmphTgt, Dt, 0.06f, 0.25f);
}

void BRFaceMH::FDriver::UpdateChannels(const FInputs& In, float Dt)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	const double Now = In.Now;
	const int32 NP = C.Presets.Num();
	const FBRHumanAffect& A = In.Affect;
	const float Fear = FMath::Clamp(A.Fear, 0.f, 1.f);
	const float Pain = FMath::Clamp(A.Pain, 0.f, 1.f);
	const float Awake = bAwakeNow ? Smooth01(In.Consciousness / 0.5f) : 0.f;
	const bool bOverride = !In.ExprOverride.IsNone();
	const bool bPleadState = In.State == EBRHumanState::Pleading || In.State == EBRHumanState::Surrender;
	// this person's pain face (about two thirds of people keep one pattern: Kunz & Lautenbacher 2014)
	PainP = C.PPain;
	if (C.PainStyles.Num() > 0)
	{
		float Tot = 0.f;
		for (float Wt : C.PainStyleW) { Tot += Wt; }
		float U = PainStyleU * Tot;
		for (int32 i = 0; i < C.PainStyles.Num(); ++i)
		{
			U -= C.PainStyleW[i];
			if (U <= 0.f || i + 1 == C.PainStyles.Num()) { PainP = C.PainStyles[i]; break; }
		}
	}

	// distress integrator -> crying (sustained pain / fear / begging; a severe wound kicks it)
	{
		float Drive = 0.f;
		if (bAwakeNow && In.Consciousness >= C.CryConscMin && !bOverride)
		{
			Drive = FMath::Clamp(Pain * C.CryPain + Fear * C.CryFear + (bPleadState ? C.CryPlead : 0.f), 0.f, C.CryMax);
		}
		if (In.LastWoundAt > LastKickWound)
		{
			LastKickWound = In.LastWoundAt;
			if (bAwakeNow)
			{
				Distress = FMath::Min(C.CryMax, Distress + C.CryKick * FMath::Clamp(In.LastWoundSeverity, 0.2f, 1.f));
			}
		}
		Distress = Lag(Distress, Drive, Dt, C.CryRiseS, C.CryFallS);
		float Cry = Smooth01((Distress - C.CryFrom) / FMath::Max(0.05f, 1.f - C.CryFrom));
		if (bOverride)
		{
			Cry = In.ExprOverride == NCrying() ? FMath::Clamp(In.ExprOverrideK, 0.f, 1.f) : 0.f;
		}
		CryK = bAwakeNow ? Cry : 0.f;
		CryTime = CryK > 0.2f ? CryTime + Dt : FMath::Max(0.f, CryTime - 2.f * Dt);
	}

	// targets
	for (int32 e = 0; e < NP; ++e)
	{
		ChanTarget[e] = 0.f;
	}
	auto SetT = [&](int32 P, float V) { if (P != INDEX_NONE) { ChanTarget[P] = FMath::Max(ChanTarget[P], FMath::Clamp(V, 0.f, 1.5f)); } };
	if (bOverride)
	{
		const int32* P = C.PresetIdx.Find(In.ExprOverride);
		if (P && *P != C.PDead && *P != C.PUnconscious)
		{
			SetT(*P, In.ExprOverrideK);
			if (*P == C.PPlead)
			{
				SetT(C.PFear, 0.6f * In.ExprOverrideK);   // pleading = fear + the imploring brow
			}
		}
		if (bAwakeNow)
		{
			SetT(C.PNeutral, C.NeutralK);
		}
	}
	else if (bAwakeNow)
	{
		const float KFear = C.FearGain * FMath::Pow(Fear, C.FearGamma) * (1.f - C.PainDampsFear * Pain);
		const bool bTerrorState = (C.TerrorStateMask & (1u << static_cast<uint32>(In.State))) != 0;
		const float TerrorShare = bTerrorState ? Smooth01((Fear - C.TerrorFrom) / FMath::Max(0.02f, 1.f - C.TerrorFrom)) : 0.f;
		SetT(C.PFear, KFear * (1.f - 0.6f * TerrorShare));
		SetT(C.PTerror, TerrorShare * (1.f - C.PainDampsFear * Pain));
		const float AgonyShare = Smooth01((Pain - C.AgonyFrom) / FMath::Max(0.02f, 1.f - C.AgonyFrom));
		SetT(PainP, C.PainGain * FMath::Pow(Pain, C.PainGamma) * (1.f - 0.6f * AgonyShare));
		SetT(C.PAgony, AgonyShare);
		SetT(C.PSurprise, C.SurpriseGain * FMath::Clamp(A.Shock, 0.f, 1.f));
		// stunned: just hit (severity, decays), haemorrhagic shock class, impaired consciousness
		float Stun = 0.f;
		const double SinceWound = Now - In.LastWoundAt;
		if (SinceWound >= 0.0 && SinceWound < 6.0 * C.StunS)
		{
			Stun = C.StunGain * FMath::Clamp(In.LastWoundSeverity, 0.f, 1.f) * FMath::Exp(-static_cast<float>(SinceWound) / FMath::Max(0.1f, C.StunS));
		}
		Stun = FMath::Max(Stun, C.ShockClassK[FMath::Clamp(In.ShockClass, 0, 4)]);
		if (In.Consciousness < 0.75f)
		{
			Stun = FMath::Max(Stun, C.ImpairedShock * FMath::Clamp((0.75f - In.Consciousness) / 0.25f, 0.f, 1.f));
		}
		SetT(C.PShock, Stun);
		SetT(C.PAnger, C.AngerGain * FMath::Clamp(A.Anger, 0.f, 1.f));
		SetT(C.PExertion, C.ExertionGain * FMath::Clamp(A.Exertion, 0.f, 1.f));
		if (In.State == EBRHumanState::Surrender)
		{
			SetT(C.PPlead, C.PleadSurrender * FMath::Max(Fear, C.PleadFearMin));
		}
		else if (In.State == EBRHumanState::Pleading)
		{
			SetT(C.PPlead, C.PleadPleading * FMath::Max(Fear, C.PleadFearMin));
		}
		else if (In.State == EBRHumanState::Cowering)
		{
			SetT(C.PCower, C.CowerState * FMath::Max(Fear, 0.5f));
		}
		SetT(C.PCrying, CryK);
		for (int32 e = 0; e < NP; ++e)
		{
			ChanTarget[e] *= Awake;
		}
		SetT(C.PNeutral, C.NeutralK * Awake);
	}
	if (bAwakeNow && LineCat)
	{
		for (const TPair<int32, float>& O : LineCat->Overlay)
		{
			SetT(O.Key, O.Value * LineEnv);
		}
	}
	if (bDeadNow)
	{
		SetT(C.PDead, 1.f);
	}
	else if (bUncNow)
	{
		SetT(C.PUnconscious, 1.f);
	}

	// channel springs (critically damped: S-shaped onset / offset, no overshoot from rest)
	const float OverrideT = FMath::Max(0.05f, 1.5f * In.OverrideBlendS);
	for (int32 e = 0; e < NP; ++e)
	{
		FSpring& Sp = Chan[e];
		const float Tgt = ChanTarget[e];
		const FPreset& P = C.Presets[e];
		float T90 = Tgt > Sp.X ? P.OnsetS : P.OffsetS;
		if (bOverride)
		{
			T90 = OverrideT;
		}
		if (bDeadNow && e != C.PDead)
		{
			T90 = In.bCnsDeath ? C.CnsRelaxS : C.DeathRelaxS;
		}
		const float W = 3.9f / FMath::Max(0.02f, T90);
		const float X0 = Sp.X - Tgt;
		const float J0 = Sp.V + W * X0;
		const float Ex = FMath::Exp(-W * Dt);
		Sp.X = Tgt + (X0 + J0 * Dt) * Ex;
		Sp.V = (Sp.V - W * J0 * Dt) * Ex;
		if (Sp.X < 0.f) { Sp.X = 0.f; Sp.V = FMath::Max(0.f, Sp.V); }
		ChanK[e] = Sp.X;
	}

	// micro-expressions (Yan et al. 2013: < 0.5 s, onset < 0.26 s)
	if (bAwakeNow && !bOverride && C.MicroDefs.Num() > 0)
	{
		if (Now >= NextMicroAt)
		{
			float Total = 0.f;
			TArray<int32, TInlineAllocator<8>> Ok;
			for (int32 i = 0; i < C.MicroDefs.Num(); ++i)
			{
				const FMicroDef& M = C.MicroDefs[i];
				bool bWhen = false;
				switch (M.When)
				{
				case EWhen::Plead: bWhen = bPleadState; break;
				case EWhen::Alert: bWhen = In.State == EBRHumanState::Alert || In.State == EBRHumanState::Afraid; break;
				case EWhen::Hurt: bWhen = Pain > 0.25f && (In.State == EBRHumanState::Hurt || In.State == EBRHumanState::Incapacitated || Pain > 0.45f); break;
				case EWhen::Calm: bWhen = In.State == EBRHumanState::Calm && Fear < 0.2f; break;
				case EWhen::Fear: bWhen = Fear > 0.5f; break;
				}
				if (bWhen)
				{
					Ok.Add(i);
					Total += M.RatePerMin;
				}
			}
			if (Ok.Num() > 0 && Total > 0.f)
			{
				float Pick = Rng.FRand() * Total;
				int32 Chosen = Ok.Last();
				for (int32 i : Ok)
				{
					Pick -= C.MicroDefs[i].RatePerMin;
					if (Pick <= 0.f) { Chosen = i; break; }
				}
				const FMicroDef& M = C.MicroDefs[Chosen];
				if (Micro.Num() < 3)
				{
					FMicroEv Ev;
					Ev.Preset = M.Preset;
					Ev.K = Rng.FRandRange(static_cast<float>(M.K.X), static_cast<float>(M.K.Y));
					Ev.T0 = Now;
					Ev.On = Rng.FRandRange(static_cast<float>(C.MicroOn.X), static_cast<float>(C.MicroOn.Y));
					Ev.Hold = Rng.FRandRange(static_cast<float>(C.MicroHold.X), static_cast<float>(C.MicroHold.Y));
					Ev.Off = Rng.FRandRange(static_cast<float>(C.MicroOff.X), static_cast<float>(C.MicroOff.Y));
					Micro.Add(Ev);
					++St.Micro;
				}
				NextMicroAt = Now + 0.6 + (-FMath::Loge(FMath::Max(1e-4f, Rng.FRand())) * 60.0 / Total);
			}
			else
			{
				NextMicroAt = Now + 1.0;
			}
		}
	}
	for (int32 i = Micro.Num() - 1; i >= 0; --i)
	{
		const FMicroEv& Ev = Micro[i];
		const float T = static_cast<float>(Now - Ev.T0);
		if (T > Ev.On + Ev.Hold + Ev.Off || !bAwakeNow)
		{
			Micro.RemoveAtSwap(i);
			continue;
		}
		const float Sh = T < Ev.On ? Smooth01(T / Ev.On) : (T < Ev.On + Ev.Hold ? 1.f : 1.f - Smooth01((T - Ev.On - Ev.Hold) / Ev.Off));
		if (ChanK.IsValidIndex(Ev.Preset))
		{
			ChanK[Ev.Preset] = FMath::Max(ChanK[Ev.Preset], Ev.K * Sh);
		}
	}

	// sob bursts (convulsive inspirations) while crying
	SobEnv = 0.f;
	if (bAwakeNow && CryK > C.SobFrom)
	{
		if (Now >= NextSobAt)
		{
			const float U = (CryK - C.SobFrom) / FMath::Max(0.05f, 1.f - C.SobFrom);
			const float Rate = FMath::Lerp(static_cast<float>(C.SobRate.X), static_cast<float>(C.SobRate.Y), U);
			SobStart = Now;
			SobAmp = C.SobAmp * CryK * Rng.FRandRange(0.7f, 1.15f);
			NextSobAt = Now + Rng.FRandRange(0.55f, 1.5f) / FMath::Max(0.05f, Rate);
			++St.Sobs;
		}
		const float Ts = static_cast<float>(Now - SobStart);
		if (Ts >= 0.f && Ts < C.SobRise + 4.f * C.SobDecay)
		{
			SobEnv = SobAmp * (Ts < C.SobRise ? Smooth01(Ts / C.SobRise) : FMath::Exp(-(Ts - C.SobRise) / FMath::Max(0.02f, C.SobDecay)));
		}
	}

	// non-verbal vocal pose (scream / pain sound / cough / agonal) from the line's category and loudness
	float NvTgt = 0.f;
	int32 NvPose = INDEX_NONE;
	if (LineCat && !bLineVerbal && LineCat->Pose != INDEX_NONE && !bDeadNow)
	{
		NvPose = (K(C.PFear) + K(C.PTerror) > K(PainP) + K(C.PAgony)) ? LineCat->PoseFear : LineCat->Pose;
		NvTgt = (LineCat->Base + LineCat->Gain * (LineEnv > 0.f ? LineLoud / LineEnv : 0.f)) * LineEnv;
		LastNvPose = NvPose;
	}
	NvCur = Lag(NvCur, NvTgt, Dt, 0.05f, 0.12f);

	// combine: probabilistic OR of every channel's control vector; speech ducks the mouth of the expression
	for (const int32 i : C.Used)
	{
		BufE[i] = 0.f;
	}
	const FNames& Nm = Names();
	const float CatDuck = LineCat && LineCat->Duck >= 0.f ? LineCat->Duck : C.ExprMouthDuck;
	auto Blend = [&](const FPreset& P, float Kc, bool bDuck, bool bHemi)
	{
		if (Kc <= 1e-3f)
		{
			return;
		}
		const float Duck = bDuck ? (P.MouthDuck >= 0.f ? P.MouthDuck : CatDuck) * SpeechAct : 0.f;
		const FSparse& S = P.V;
		for (int32 k = 0; k < S.Num(); ++k)
		{
			const int32 I = S.Idx[k];
			float Kk = Kc * S.Val[k];
			if (Nm.Mouth[I]) { Kk *= 1.f - Duck; }
			if (bHemi) { Kk *= Nm.Side[I] == SideL ? HemiL : (Nm.Side[I] == SideR ? HemiR : 1.f); }
			BufE[I] = Or(BufE[I], Kk);
		}
	};
	for (int32 e = 0; e < NP; ++e)
	{
		const bool bEmo = e != C.PNeutral && e != C.PDead && e != C.PUnconscious;
		Blend(C.Presets[e], ChanK[e] * (bEmo ? Expressivity : 1.f), true, bEmo);
	}
	if (C.Presets.IsValidIndex(LastNvPose) && NvCur > 1e-3f)
	{
		Blend(C.Presets[LastNvPose], NvCur, false, true);
	}
	if (C.Presets.IsValidIndex(C.PSob) && SobEnv > 1e-3f)
	{
		Blend(C.Presets[C.PSob], SobEnv, false, true);
	}
}

void BRFaceMH::FDriver::UpdatePhysiology(const FInputs& In, float Dt)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	const double Now = In.Now;
	const float Tn = static_cast<float>(FMath::Fmod(Now, 3600.0));
	TArray<float>& F = BufF;
	auto OrC = [&F](int32 I, float V) { if (I != INDEX_NONE && V > 0.f) { F[I] = Or(F[I], V); } };
	auto OrLR = [&OrC](int32 L, int32 R, float V) { OrC(L, V); OrC(R, V); };
	static const int32 INosL = Ctl(TEXT("noseNostrilDilateL")), INosR = Ctl(TEXT("noseNostrilDilateR")), IThrIn = Ctl(TEXT("neckThroatInhale")),
	                   IThrEx = Ctl(TEXT("neckThroatExhale")), IJaw = Ctl(TEXT("jawOpen")), ILdL = Ctl(TEXT("mouthLowerLipDepressL")),
	                   ILdR = Ctl(TEXT("mouthLowerLipDepressR")), IUrL = Ctl(TEXT("mouthUpperLipRaiseL")), IUrR = Ctl(TEXT("mouthUpperLipRaiseR")),
	                   IScmL = Ctl(TEXT("neckMastoidContractL")), IScmR = Ctl(TEXT("neckMastoidContractR")), IPlL = Ctl(TEXT("neckStretchL")),
	                   IPlR = Ctl(TEXT("neckStretchR")), IChL = Ctl(TEXT("jawChinRaiseDL")), IChR = Ctl(TEXT("jawChinRaiseDR")),
	                   IStL = Ctl(TEXT("mouthStretchL")), IStR = Ctl(TEXT("mouthStretchR")), ISw1 = Ctl(TEXT("neckSwallowPh1")),
	                   ILtUL = Ctl(TEXT("mouthLipsTogetherUL")), ILtUR = Ctl(TEXT("mouthLipsTogetherUR")), ILtDL = Ctl(TEXT("mouthLipsTogetherDL")),
	                   ILtDR = Ctl(TEXT("mouthLipsTogetherDR")), IClL = Ctl(TEXT("jawClenchL")), IClR = Ctl(TEXT("jawClenchR"));
	const float Fear = FMath::Clamp(In.Affect.Fear, 0.f, 1.f);
	const float Pain = FMath::Clamp(In.Affect.Pain, 0.f, 1.f);
	const float Talk = SpeechAct;

	// breathing (no breathing when dead or in arrest)
	BreathRate = 0.f;
	if (!bDeadNow && !In.bArrest)
	{
		float Drive = 0.f;
		if (bAwakeNow)
		{
			Drive = FMath::Max(FMath::Max(In.Affect.Exertion, 0.5f * Fear), FMath::Max(0.5f * Pain, 0.8f * CryK));
			Drive = FMath::Max(Drive, K(C.PTerror));
			if (LineCat && LineCat->Breath > 0.f)
			{
				Drive = FMath::Max(Drive, LineCat->Breath * LineEnv);
			}
		}
		// air hunger: a lung wound / haemothorax, cerebral hypoxia, haemorrhagic shock (tachypnoea) drive the breathing even
		// in a person who is past showing fear
		if (In.bBreathingCompromised) { Drive = FMath::Max(Drive, 0.75f); }
		Drive = FMath::Max(Drive, 0.6f * FMath::Clamp(In.HypoxiaFrac, 0.f, 1.f) + (In.HypoxiaFrac > 0.05f ? 0.3f : 0.f));
		if (In.ShockClass >= 3) { Drive = FMath::Max(Drive, 0.25f * (In.ShockClass - 1)); }
		Drive = FMath::Clamp(Drive, 0.f, 1.f);
		float Rate = FMath::Lerp(C.BreathRest, C.BreathMax, Drive);
		Rate = FMath::Max(Rate, C.BreathClass[FMath::Clamp(In.ShockClass, 0, 4)]);
		if (bUncNow)
		{
			Rate *= 0.85f;
		}
		BreathRate = Rate;
		BreathPhase = FMath::Fmod(BreathPhase + 2.f * UE_PI * Rate / 60.f * Dt, 2.f * UE_PI);
		const float P = BreathPhase / (2.f * UE_PI);
		const float Inh = FMath::Clamp(C.InhaleShare, 0.2f, 0.8f);
		const float BIn = P < Inh ? FMath::Sin(UE_PI * P / Inh) : 0.f;
		const float BEx = P >= Inh ? FMath::Sin(UE_PI * (P - Inh) / (1.f - Inh)) : 0.f;
		// the alae nasi fire ~0.1 s (awake) to ~0.3 s (high drive) before inspiratory flow (Strohl et al. 1980)
		const float Lead = (C.NostrilLeadS + C.NostrilLeadDriveS * Drive) * Rate / 60.f;
		const float PN = FMath::Fmod(P + Lead, 1.f);
		const float NIn = PN < Inh ? FMath::Sin(UE_PI * PN / Inh) : 0.f;
		OrLR(INosL, INosR, (C.NostrilRest + C.NostrilDrive * Drive) * NIn * (bAwakeNow ? 1.f : 0.4f));
		OrC(IThrIn, C.Throat * (0.3f + 0.7f * Drive) * BIn);
		OrC(IThrEx, C.Throat * (0.3f + 0.7f * Drive) * BEx);
		if (Drive > C.MouthFrom && bAwakeNow)
		{
			const float M = (Drive - C.MouthFrom) / FMath::Max(0.05f, 1.f - C.MouthFrom) * (1.f - Talk);
			if (IJaw != INDEX_NONE)
			{
				F[IJaw] = FMath::Max(F[IJaw], C.BreathJaw * M * (0.5f + 0.5f * BIn));
			}
			OrLR(ILdL, ILdR, C.LipsPart * M * 0.5f * (0.6f + 0.4f * BIn));
			OrLR(IUrL, IUrR, C.LipsPart * M * 0.25f);
		}
		if (Drive > C.AccessFrom && bAwakeNow)
		{
			const float Ac = C.Access * (Drive - C.AccessFrom) / FMath::Max(0.05f, 1.f - C.AccessFrom) * BIn;
			OrLR(IScmL, IScmR, Ac);
			OrLR(IPlL, IPlR, 0.4f * Ac);
		}
	}
	if (!bAwakeNow)
	{
		return;
	}
	// fading consciousness (blood loss, hypoxia, concussion): heavy drooping lids (AU41 / 42) before they close
	if (In.Consciousness < 0.9f)
	{
		static const int32 IRxL = Ctl(TEXT("eyeRelaxL")), IRxR = Ctl(TEXT("eyeRelaxR")), IBkL = Ctl(TEXT("eyeBlinkL")), IBkR = Ctl(TEXT("eyeBlinkR"));
		const float Dr = FMath::Clamp((0.9f - In.Consciousness) / 0.5f, 0.f, 1.f);
		OrLR(IRxL, IRxR, 0.8f * Dr);
		OrLR(IBkL, IBkR, 0.3f * Dr);
	}
	// conversational brow emphasis (AU1+2 flashes on stressed syllables)
	if (Emph > 0.01f && C.BrowEmph > 0.f)
	{
		static const int32 IBiL = Ctl(TEXT("browRaiseInL")), IBiR = Ctl(TEXT("browRaiseInR")), IBoL = Ctl(TEXT("browRaiseOuterL")), IBoR = Ctl(TEXT("browRaiseOuterR"));
		OrLR(IBiL, IBiR, C.BrowEmph * Emph);
		OrLR(IBoL, IBoR, 0.7f * C.BrowEmph * Emph);
	}
	// crying: chin quiver (mentalis) + lip tremor
	if (CryK > 0.05f)
	{
		const float Q = 0.5f + 0.5f * FMath::Sin(2.f * UE_PI * C.ChinHz * Tn + Phase[0]) * (0.7f + 0.3f * FMath::Sin(2.f * UE_PI * 1.3f * Tn + Phase[1]));
		OrLR(IChL, IChR, C.Chin * CryK * Q * (1.f - 0.7f * Talk));
		const float Lt = 0.5f + 0.5f * FMath::Sin(2.f * UE_PI * C.SobLipHz * Tn + Phase[2]);
		OrLR(ILdL, ILdR, C.SobLip * CryK * Lt);
		OrLR(IStL, IStR, 0.5f * C.SobLip * CryK * (1.f - Lt));
	}
	// fear lip tremor; category tremor (whimpering)
	{
		const float KF = FMath::Clamp(K(C.PFear) + K(C.PTerror), 0.f, 1.f);
		float Kt = KF > C.TremFearFrom ? C.TremLipAmp * (KF - C.TremFearFrom) / FMath::Max(0.05f, 1.f - C.TremFearFrom) : 0.f;
		if (LineCat && LineCat->Tremor > 0.f)
		{
			Kt += 0.08f * LineCat->Tremor * LineEnv;
		}
		if (Kt > 0.f)
		{
			const float Tr = 0.5f + 0.5f * FMath::Sin(2.f * UE_PI * C.TremLipHz * Tn + Phase[3]);
			OrLR(IStL, IStR, Kt * Tr);
			OrLR(ILdL, ILdR, 0.6f * Kt * (1.f - Tr));
			OrLR(IChL, IChR, 0.5f * Kt * Tr);
		}
	}
	// jaw tremor / chattering: haemorrhagic shock, extreme fear (peritraumatic trembling)
	if ((In.ShockClass >= C.TremJawClass || Fear >= C.TremJawFear) && Talk < 0.5f && IJaw != INDEX_NONE)
	{
		// shivering: 8-10 Hz bursts waxing and waning 6-8 times a minute (Pozos et al. 1987)
		const float Gate = 0.5f + 0.5f * FMath::Sin(2.f * UE_PI * C.TremJawGateHz * Tn + Phase[9]);
		const float J = C.TremJawAmp * Gate * (0.5f + 0.5f * FMath::Sin(2.f * UE_PI * C.TremJawHz * Tn + Phase[4]));
		F[IJaw] = FMath::Clamp(F[IJaw] + J, 0.f, 1.f);
		OrLR(IClL, IClR, 0.15f);
	}
	// swallowing (dry-mouth gulps with fear); never while vocalising
	{
		const bool bFree = !(LineCat && LineEnv > 0.05f) && CryK < 0.5f;
		if (Now >= NextSwallowAt)
		{
			if (bFree)
			{
				SwallowStart = Now;
				++St.Swallows;
			}
			const float Rate = FMath::Max(0.05f, C.SwallowRate + C.SwallowFear * Fear) / 60.f;
			NextSwallowAt = Now + FMath::Max(C.SwallowGap, -FMath::Loge(FMath::Max(1e-4f, Rng.FRand())) / Rate);
		}
		const float Ts = static_cast<float>(Now - SwallowStart) / FMath::Max(0.2f, C.SwallowDur);
		if (Ts >= 0.f && Ts < 1.f && ISw1 != INDEX_NONE)
		{
			const float Env = FMath::Sin(UE_PI * Ts);
			for (int32 p = 0; p < 4; ++p)
			{
				const float X = (Ts - (p + 0.75f) / 4.5f) / 0.2f;
				OrC(ISw1 + p, FMath::Exp(-X * X));
			}
			OrLR(ILtUL, ILtUR, 0.7f * Env);
			OrLR(ILtDL, ILtDR, 0.7f * Env);
			if (IJaw != INDEX_NONE)
			{
				F[IJaw] *= 1.f - 0.85f * Env;
			}
		}
	}
	// micro-motion noise
	if (In.DistM <= C.MicroMaxM)
	{
		const FSparse& S = C.NoiseAmp;
		for (int32 k = 0; k < S.Num(); ++k)
		{
			const int32 I = S.Idx[k];
			const float* Ph = &Phase[I * 3];
			const float Nz = (FMath::Sin(2.f * UE_PI * C.NoiseHz[0] * Tn + Ph[0]) + 0.6f * FMath::Sin(2.f * UE_PI * C.NoiseHz[1] * Tn + Ph[1]) +
			                  0.35f * FMath::Sin(2.f * UE_PI * C.NoiseHz[2] * Tn + Ph[2])) / 1.95f;
			F[I] = FMath::Clamp(F[I] + S.Val[k] * (0.5f + 0.5f * Nz), 0.f, 1.f);
		}
	}
}

void BRFaceMH::FDriver::StartSaccade(const FVector2D& To, double Now)
{
	const BRFaceMHImpl::FCfg& C = BRFaceMHImpl::Cfg();
	SaccFrom = GazeCur;
	SaccTo = To;
	SaccStart = Now;
	const float Amp = static_cast<float>((To - GazeCur).Size());
	SaccDurS = (C.SaccBaseMs + C.SaccMsPerDeg * Amp) * 0.001f;   // main sequence
	++St.Saccades;
	if (Amp > C.SaccBlinkDeg && Rng.FRand() < C.SaccBlinkChance && Now - BlinkStart > 0.4)
	{
		BlinkStart = Now;   // gaze-evoked blink (Evinger et al. 1994)
		BlinkAmp = 1.f;
		++St.Blinks;
	}
}

void BRFaceMH::FDriver::UpdateGaze(const FInputs& In, float Dt)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	const double Now = In.Now;
	const float Tn = static_cast<float>(FMath::Fmod(Now, 3600.0));
	TArray<float>& F = BufF;
	static const int32 IUpL = Ctl(TEXT("eyeLookUpL")), IUpR = Ctl(TEXT("eyeLookUpR")), IDnL = Ctl(TEXT("eyeLookDownL")), IDnR = Ctl(TEXT("eyeLookDownR")),
	                   ILfL = Ctl(TEXT("eyeLookLeftL")), ILfR = Ctl(TEXT("eyeLookLeftR")), IRtL = Ctl(TEXT("eyeLookRightL")), IRtR = Ctl(TEXT("eyeLookRightR")),
	                   IBlL = Ctl(TEXT("eyeBlinkL")), IBlR = Ctl(TEXT("eyeBlinkR")), IUlL = Ctl(TEXT("eyeUpperLidUpL")), IUlR = Ctl(TEXT("eyeUpperLidUpR")),
	                   ILdnL = Ctl(TEXT("eyeLowerLidDownL")), ILdnR = Ctl(TEXT("eyeLowerLidDownR")), ILupL = Ctl(TEXT("eyeLowerLidUpL")), ILupR = Ctl(TEXT("eyeLowerLidUpR"));
	FVector2D VergL = FVector2D::ZeroVector, VergR = FVector2D::ZeroVector, Mic = FVector2D::ZeroVector;
	const float YawLim = FMath::Min(C.OutDeg, C.InDeg);
	if (bDeadNow)
	{
		// fixed, slightly down and divergent (no tone)
		GazeCur += (C.DeadGaze - GazeCur) * (1.f - FMath::Exp(-Dt / 0.4f));
		VergL = FVector2D(C.DeadDiverge, 0.0);
		VergR = FVector2D(-C.DeadDiverge, 0.0);
		St.GazeOverflowDeg = 0.f;
	}
	else if (bUncNow)
	{
		GazeCur += (FVector2D(0.0, 6.0) - GazeCur) * (1.f - FMath::Exp(-Dt / 0.8f));   // eyes roll up under the lids
		St.GazeOverflowDeg = 0.f;
	}
	else
	{
		const FVector2D Cyc = 0.5 * (In.DesL + In.DesR);
		const float Arousal = FMath::Clamp(FMath::Max(K(C.PFear) + K(C.PTerror), FMath::Max(In.Affect.Shock, In.Affect.Pain)), 0.f, 1.f);
		const float Stare = FMath::Clamp(K(C.PShock) * C.ShockStare, 0.f, 0.95f);
		if (Now >= NextFixAt)
		{
			const FVector2D Fix = FMath::Lerp(C.FixCalm, C.FixAfraid, static_cast<double>(Arousal));
			NextFixAt = Now + Rng.FRandRange(static_cast<float>(Fix.X), static_cast<float>(Fix.Y)) * (1.f + 2.f * Stare);
			const float Scatter = FMath::Lerp(C.ScanCalmDeg, C.ScanAfraidDeg, Arousal) * (In.bLookTarget ? 1.f : 3.f) * (1.f - Stare);
			FVector2D Off(Rng.FRandRange(-Scatter, Scatter), Rng.FRandRange(-Scatter, Scatter) * 0.6f);
			if (In.bLookTarget && Stare < 0.3f)
			{
				const float Pick = Rng.FRand();
				const float Dd = FMath::Max(30.f, In.TargetDistCm);
				if (Pick < 0.35f) { Off.X += FMath::RadiansToDegrees(FMath::Atan(C.FaceScanCm.X / Dd)); }
				else if (Pick < 0.7f) { Off.X -= FMath::RadiansToDegrees(FMath::Atan(C.FaceScanCm.X / Dd)); }
				else if (Pick < 0.85f) { Off.Y -= FMath::RadiansToDegrees(FMath::Atan(C.FaceScanCm.Y / Dd)); }
				// a pleading person holds the listener's gaze; calm people look away now and then
				const bool bPlead = In.State == EBRHumanState::Pleading || In.State == EBRHumanState::Surrender;
				if (Arousal < 0.3f && !bPlead && Rng.FRand() < C.AversionChance)
				{
					const float Av = Rng.FRandRange(static_cast<float>(C.AversionDeg.X), static_cast<float>(C.AversionDeg.Y));
					const float Ang = Rng.FRandRange(-0.9f * UE_PI, -0.1f * UE_PI);
					Off += FVector2D(FMath::Cos(Ang) * Av * (Rng.FRand() < 0.5f ? 1.f : -1.f), FMath::Sin(Ang) * Av * 0.6f);
				}
			}
			// crying people look down / away more
			if (CryK > 0.4f && Rng.FRand() < 0.35f * CryK)
			{
				Off += FVector2D(Rng.FRandRange(-8.f, 8.f), -Rng.FRandRange(6.f, 15.f));
			}
			ScanOffsetDeg = Off;
		}
		FVector2D Want = Cyc + ScanOffsetDeg;
		const FVector2D Clamped(FMath::Clamp<double>(Want.X, -YawLim, YawLim), FMath::Clamp<double>(Want.Y, -C.DownDeg, C.UpDeg));
		St.GazeOverflowDeg = static_cast<float>((Cyc - FVector2D(FMath::Clamp<double>(Cyc.X, -YawLim, YawLim), FMath::Clamp<double>(Cyc.Y, -C.DownDeg, C.UpDeg))).Size());
		Want = Clamped;
		const bool bInSacc = Now - SaccStart < SaccDurS;
		if (bInSacc)
		{
			GazeCur = FMath::Lerp(SaccFrom, SaccTo, static_cast<double>(MinJerk(static_cast<float>((Now - SaccStart) / FMath::Max(0.005f, SaccDurS)))));
		}
		else if ((Want - GazeCur).Size() > 1.2f)
		{
			StartSaccade(Want, Now);
		}
		else
		{
			GazeCur += (Want - GazeCur) * (1.f - FMath::Exp(-Dt / 0.09f));
		}
		Mic = FVector2D(C.MicroDeg * FMath::Sin(2.f * UE_PI * C.MicroHz * Tn + Phase[5]), C.MicroDeg * FMath::Sin(2.f * UE_PI * C.MicroHz * 1.37f * Tn + Phase[6]));
		if (In.bLookTarget)
		{
			VergL = In.DesL - Cyc;
			VergR = In.DesR - Cyc;
		}
	}
	// + yaw = toward the person's left: temporal (out) for the left eye, nasal (in) for the right eye; rig degrees per control unit
	// differ temporal / nasal (MHRIG br.mh.EyeCal on the running rig)
	auto Put = [&](const FVector2D& G, int32 ILf, int32 IRt, int32 IUp, int32 IDn, bool bLeftEye)
	{
		const float Yaw = static_cast<float>(G.X), Pitch = static_cast<float>(G.Y);
		if (ILf == INDEX_NONE || IRt == INDEX_NONE || IUp == INDEX_NONE || IDn == INDEX_NONE) { return; }
		const float LeftDeg = bLeftEye ? C.OutDeg : C.InDeg;
		const float RightDeg = bLeftEye ? C.InDeg : C.OutDeg;
		F[ILf] = Yaw > 0.f ? FMath::Clamp(Yaw / LeftDeg, 0.f, 1.f) : 0.f;
		F[IRt] = Yaw < 0.f ? FMath::Clamp(-Yaw / RightDeg, 0.f, 1.f) : 0.f;
		F[IUp] = Pitch > 0.f ? FMath::Clamp(Pitch / C.UpDeg, 0.f, 1.f) : 0.f;
		F[IDn] = Pitch < 0.f ? FMath::Clamp(-Pitch / C.DownDeg, 0.f, 1.f) : 0.f;
	};
	Put(GazeCur + Mic + VergL, ILfL, IRtL, IUpL, IDnL, true);
	Put(GazeCur + Mic + VergR, ILfR, IRtR, IUpR, IDnR, false);
	// lid-gaze coupling (Becker & Fuchs 1988), on top of the rig's own
	if (bAwakeNow)
	{
		const float Dn = FMath::Clamp(static_cast<float>(-GazeCur.Y) / C.DownDeg, 0.f, 1.f);
		const float Up = FMath::Clamp(static_cast<float>(GazeCur.Y) / C.UpDeg, 0.f, 1.f);
		for (const int32 I : {IBlL, IBlR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], C.LidUpperDown * Dn); } }
		for (const int32 I : {IUlL, IUlR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], C.LidUpperUp * Up); } }
		for (const int32 I : {ILdnL, ILdnR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], C.LidLowerDown * Dn); } }
		for (const int32 I : {ILupL, ILupR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], C.LidLowerUp * Up); } }
	}
}

void BRFaceMH::FDriver::UpdateBlink(const FInputs& In, float Dt)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	const double Now = In.Now;
	TArray<float>& F = BufF;
	static const int32 IBlL = Ctl(TEXT("eyeBlinkL")), IBlR = Ctl(TEXT("eyeBlinkR")), IWdL = Ctl(TEXT("eyeWidenL")), IWdR = Ctl(TEXT("eyeWidenR")),
	                   IUlL = Ctl(TEXT("eyeUpperLidUpL")), IUlR = Ctl(TEXT("eyeUpperLidUpR")), IPrL = Ctl(TEXT("eyeLidPressL")), IPrR = Ctl(TEXT("eyeLidPressR")),
	                   ISqL = Ctl(TEXT("eyeSquintInnerL")), ISqR = Ctl(TEXT("eyeSquintInnerR"));
	St.Blink = 0.f;
	if (!bAwakeNow)
	{
		LastShock = In.Affect.Shock;
		return;
	}
	const float Stress = FMath::Clamp(FMath::Max(K(C.PFear) + K(C.PTerror), FMath::Max(0.7f * In.Affect.Pain, In.Affect.Shock)), 0.f, 1.f);
	// A wound and its shock signal share one defensive blink. A second
	// hit mid-blink can prolong the squeeze without snapping the eyes open.
	const bool bWound = In.LastWoundAt > LastWoundSeen;
	const bool bStartle = In.Affect.Shock - LastShock > C.StartleJump && Now - BlinkStart > 0.3;
	if (bWound || bStartle)
	{
		if (bWound) LastWoundSeen = In.LastWoundAt;
		const float Severity = bWound ? FMath::Clamp(In.LastWoundSeverity, 0.f, 1.f) : 0.f;
		const float Age = static_cast<float>(Now - BlinkStart);
		if (Age < 0.f || Age >= BlinkCloseS + BlinkHoldS)
		{
			// Continue from the current lid position if it was opening.
			const float Closing = C.BlinkClose * FMath::Lerp(0.82f, 0.58f, Severity);
			const float OpenPhase = (Age - BlinkCloseS - BlinkHoldS) / FMath::Max(0.001f, BlinkOpenS);
			const float Closed = Age > 0.f ? BlinkAmp * (1.f - Smooth01(OpenPhase)) : 0.f;
			BlinkStart = Now - Closing * FMath::Sqrt(FMath::Clamp(Closed, 0.f, 1.f));
			BlinkCloseS = Closing;
			++St.Blinks;
		}
		BlinkAmp = 1.f;
		BlinkHoldS = C.BlinkHold + 0.095f * Severity + FMath::Clamp(static_cast<float>(Now - BlinkStart) - BlinkCloseS, 0.f, 0.18f);
		BlinkOpenS = C.BlinkOpen * (1.f + 0.55f * Severity);
		bSqueezeBlink = bWound;
	}
	LastShock = In.Affect.Shock;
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
			bSqueezeBlink = CryK > 0.3f && Rng.FRand() < C.SqueezeChance * CryK;
			if (bSqueezeBlink)
			{
				BlinkHoldS += 0.15f;
			}
			++St.Blinks;
		}
		float Rate = C.BlinkBase + (SpeechAct > 0.05f ? C.BlinkTalk : 0.f) + Stress * C.BlinkStress + CryK * C.BlinkCrying;
		Rate *= FMath::Lerp(1.f, C.BlinkShockRate, FMath::Clamp(K(C.PShock), 0.f, 1.f));
		// terror: the eyes lock wide open on the threat (attentional blink inhibition) instead of the anxious blinking of fear
		Rate *= 1.f - 0.6f * FMath::Clamp(K(C.PTerror), 0.f, 1.f);
		const float U = FMath::Max(1e-4f, Rng.FRand());
		NextBlinkAt = Now + C.BlinkMinGap + (-FMath::Loge(U) / (FMath::Max(1.f, Rate) / 60.f));
	}
	float B = 0.f;
	const float Tb = static_cast<float>(Now - BlinkStart);
	if (Tb >= 0.f && Tb < BlinkCloseS)
	{
		const float X = Tb / BlinkCloseS;
		B = BlinkAmp * X * X;   // accelerating down-phase
	}
	else if (Tb >= 0.f && Tb < BlinkCloseS + BlinkHoldS)
	{
		B = BlinkAmp;
	}
	else if (Tb >= 0.f && Tb < BlinkCloseS + BlinkHoldS + BlinkOpenS)
	{
		B = BlinkAmp * (1.f - Smooth01((Tb - BlinkCloseS - BlinkHoldS) / BlinkOpenS));   // slower up-phase
	}
	St.Blink = B;
	if (B <= 0.f)
	{
		return;
	}
	for (const int32 I : {IBlL, IBlR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], B); } }
	for (const int32 I : {IWdL, IWdR, IUlL, IUlR}) { if (I != INDEX_NONE) { F[I] *= 1.f - B; } }
	if (bSqueezeBlink)
	{
		for (const int32 I : {IPrL, IPrR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], C.SqueezePress * B); } }
		for (const int32 I : {ISqL, ISqR}) { if (I != INDEX_NONE) { F[I] = Or(F[I], 0.3f * B); } }
	}
}

void BRFaceMH::FDriver::UpdateSkin(const FInputs& In, float Dt, ISink& Out)
{
	using namespace BRFaceMHImpl;
	const FCfg& C = Cfg();
	const double Now = In.Now;
	const float Tn = static_cast<float>(FMath::Fmod(Now, 3600.0));
	const float Fear = FMath::Clamp(In.Affect.Fear, 0.f, 1.f);
	const float Pain = FMath::Clamp(In.Affect.Pain, 0.f, 1.f);
	const float SinceDeath = In.DeathTime >= 0.0 ? static_cast<float>(Now - In.DeathTime) : -1.f;
	const bool bDeadPhys = In.bDead && SinceDeath >= 0.f;

	// pallor: blood loss (ATLS classes), shock class, fear blanching, death
	const float LossP = Knots(C.LossKnots, In.BloodLossFrac);
	{
		float T = FMath::Max(LossP, C.PalClass[FMath::Clamp(In.ShockClass, 0, 4)]);
		T = FMath::Max(T, C.PalFear * (bAwakeNow ? Fear : 0.f));
		T = FMath::Max(T, C.PalTerror * K(C.PTerror));   // 'death-like pallor' of terror (Darwin 1872)
		if (bDeadPhys)
		{
			T = FMath::Max(T, C.PalDead * FMath::Clamp(SinceDeath / FMath::Max(1.f, C.PalDeadS), 0.f, 1.f));
		}
		Pallor = Lag(Pallor, T, Dt, C.PalRise, C.PalFall);
	}
	// cyanosis: cerebral hypoxia clock, compromised breathing, arrest, death
	{
		float T = C.CyHyp * FMath::Clamp(In.HypoxiaFrac, 0.f, 1.f);
		if (In.bBreathingCompromised) { T = FMath::Max(T, C.CyBreath); }
		if (In.bArrest) { T = FMath::Max(T, C.CyArrest); }
		if (bDeadPhys) { T = FMath::Max(T, C.CyDead * FMath::Clamp(SinceDeath / FMath::Max(1.f, C.CyDeadS), 0.f, 1.f)); }
		Cyan = Lag(Cyan, T, Dt, C.CyRise, C.CyFall);
	}
	// flush: exertion, anger, crying, straining in pain, screaming (heat builds over the scream); vasoconstriction blocks it
	{
		if (LineCat && LineCat->Flush > 0.f)
		{
			ScreamHeat = Lag(ScreamHeat, LineCat->Flush * FMath::Clamp(LineLoud * 1.2f, 0.f, 1.f), Dt, 0.35f * C.FlScreamS, C.FlScreamS);
		}
		else
		{
			ScreamHeat = Lag(ScreamHeat, 0.f, Dt, 1.f, C.FlScreamS);
		}
		float T = 0.f;
		if (bAwakeNow)
		{
			T = FMath::Max(FMath::Max(C.FlExert * In.Affect.Exertion, C.FlAnger * FMath::Max(In.Affect.Anger, K(C.PAnger))),
			               FMath::Max(C.FlCry * CryK, C.FlPain * Pain));
			T = FMath::Max(T, ScreamHeat);
		}
		T *= 1.f - C.FlPallorBlocks * FMath::Max(LossP, C.PalClass[FMath::Clamp(In.ShockClass, 0, 4)]);
		Flush = Lag(Flush, FMath::Max(0.f, T), Dt, C.FlRise, C.FlFall);
	}
	// sweat: builds with sustained fear / pain / exertion, cold sweat in shock class >= 3; dries slowly
	{
		float T = 0.f;
		if (!In.bDead)
		{
			T = FMath::Max(FMath::Max(C.SwFear * Fear, C.SwPain * Pain), C.SwExert * In.Affect.Exertion);
			if (In.ShockClass >= 3) { T = FMath::Max(T, C.SwShock3); }
		}
		Sweat = Lag(Sweat, T, Dt, C.SwRise, bDeadPhys ? 10.f * C.SwFall : C.SwFall);
	}
	// tears: crying (after a delay: the tear lake fills first), agony, long pleading; then eye redness
	{
		float Prod = 0.f;
		if (bAwakeNow)
		{
			Prod = FMath::Max(C.TrAgony * K(C.PAgony), C.TrPlead * K(C.PPlead));
			if (CryTime > C.TrDelay) { Prod = FMath::Max(Prod, C.TrCry * CryK); }
		}
		TearL = Lag(TearL, Prod * TearMulL, Dt, C.TrRise, C.TrFall);
		TearR = Lag(TearR, Prod * TearMulR, Dt, C.TrRise, C.TrFall);
		EyeRed = Lag(EyeRed, FMath::Max(C.ErCry * CryK, C.ErTears * FMath::Max(TearL, TearR)), Dt, C.ErRise, C.ErFall);
	}
	// pupil: light-adapted diameter (Moon & Spencer 1944) + sympathetic arousal + pain dilation + hippus; dead = fixed mid-dilated
	{
		const float Base = FMath::Clamp(4.9f - 3.f * FMath::Tanh(0.4f * FMath::LogX(10.f, FMath::Max(1e-4f, C.Lum))), C.PMin, C.PMax);
		float T = Base;
		float Tau = 1.f;
		if (bDeadNow)
		{
			T = C.PDeadMm;
			Tau = FMath::Max(1.f, C.PDeadS / 3.f);
		}
		else
		{
			const float Arousal = FMath::Clamp(FMath::Max(FMath::Max(K(C.PFear) + K(C.PTerror), 0.7f * K(C.PSurprise)),
			                                              FMath::Max(0.5f * In.Affect.Exertion, 0.4f * CryK)), 0.f, 1.f);
			T += C.PArousal * Arousal + C.PPainMm * FMath::Clamp(FMath::Max(K(PainP), K(C.PAgony)), 0.f, 1.f);
			if (bUncNow)
			{
				T = FMath::Max(T, C.PUncMm);
			}
			T += 1.5f * FMath::Clamp(In.HypoxiaFrac, 0.f, 1.f);
			if (bAwakeNow)
			{
				T += C.PHippus * (FMath::Sin(2.f * UE_PI * static_cast<float>(C.PHippusHz.X) * Tn + Phase[7]) +
				                  0.5f * FMath::Sin(2.f * UE_PI * static_cast<float>(C.PHippusHz.Y) * Tn + Phase[8])) / 1.5f;
			}
			T = FMath::Clamp(T, C.PMin, C.PMax);
			Tau = T < PupilMm ? C.PConstrict : C.PDilate;
		}
		PupilMm += (T - PupilMm) * (1.f - FMath::Exp(-Dt / FMath::Max(0.02f, Tau)));
		if (C.PupilMode >= 1)
		{
			static const int32 IWL = Ctl(TEXT("eyePupilWideL")), IWR = Ctl(TEXT("eyePupilWideR")), INL = Ctl(TEXT("eyePupilNarrowL")), INR = Ctl(TEXT("eyePupilNarrowR"));
			const float Wide = FMath::Clamp((PupilMm - C.PRef) / FMath::Max(0.1f, C.PMax - C.PRef), 0.f, 1.f);
			const float Narrow = FMath::Clamp((C.PRef - PupilMm) / FMath::Max(0.1f, C.PRef - C.PMin), 0.f, 1.f);
			for (const int32 I : {IWL, IWR}) { if (I != INDEX_NONE) { BufF[I] = Wide; } }
			for (const int32 I : {INL, INR}) { if (I != INDEX_NONE) { BufF[I] = Narrow; } }
		}
	}
	// test overrides (by state name)
	const bool bSkinOv = In.SkinOverrides && In.SkinOverrides->Num() > 0;
	auto Ov = [&In, bSkinOv](const TCHAR* Nm, float V) -> float
	{
		if (bSkinOv)
		{
			if (const float* O = In.SkinOverrides->Find(FName(Nm)))
			{
				return *O;
			}
		}
		return V;
	};
	const float VPallor = Ov(TEXT("pallor"), Pallor), VCyan = Ov(TEXT("cyanosis"), Cyan), VFlush = Ov(TEXT("flush"), Flush), VSweat = Ov(TEXT("sweat"), Sweat);
	const float VTearL = Ov(TEXT("tearL"), TearL), VTearR = Ov(TEXT("tearR"), TearR), VEyeRed = Ov(TEXT("eyeRed"), EyeRed), VPupil = Ov(TEXT("pupilMm"), PupilMm);
	St.Pallor = VPallor; St.Cyanosis = VCyan; St.Flush = VFlush; St.Sweat = VSweat; St.TearL = VTearL; St.TearR = VTearR; St.EyeRed = VEyeRed; St.PupilMm = VPupil;
	St.BreathRate = BreathRate;
	// write (throttled, changed only)
	if (Now - LastSkinWrite < 1.0 / FMath::Max(0.5f, C.SkinHz) && !bFirstSkin)
	{
		return;
	}
	LastSkinWrite = Now;
	const bool bForce = bFirstSkin;
	bFirstSkin = false;
	auto W = [&](EGroup G, FName P, float V)
	{
		if (P.IsNone())
		{
			return;
		}
		float* Prev = SkinApplied.Find(P);
		if (bForce || !Prev || FMath::Abs(*Prev - V) > C.SkinEps)
		{
			Out.SetScalar(G, P, V);
			SkinApplied.Add(P, V);
		}
	};
	W(C.GPallor, C.NPallor, VPallor);
	W(C.GCyan, C.NCyan, VCyan);
	W(C.GFlush, C.NFlush, VFlush);
	W(C.GSweat, C.NSweat, VSweat);
	W(C.GTearL, C.NTearL, VTearL);
	W(C.GTearR, C.NTearR, VTearR);
	W(C.GEyeRed, C.NEyeRed, VEyeRed);
	if (C.PupilMode != 1)
	{
		W(C.GPupil, C.NPupil, FMath::Clamp(C.PScaleRef + (VPupil - C.PRef) * C.PScalePerMm, C.PScaleMin, C.PScaleMax));
	}
	for (const FExtraParam& X : C.Extra)
	{
		float S = 0.f;
		if (X.State == TEXT("pallor")) { S = VPallor; }
		else if (X.State == TEXT("cyanosis")) { S = VCyan; }
		else if (X.State == TEXT("flush")) { S = VFlush; }
		else if (X.State == TEXT("sweat")) { S = VSweat; }
		else if (X.State == TEXT("tearL")) { S = VTearL; }
		else if (X.State == TEXT("tearR")) { S = VTearR; }
		else if (X.State == TEXT("tears")) { S = FMath::Max(VTearL, VTearR); }
		else if (X.State == TEXT("eyeRed")) { S = VEyeRed; }
		else if (X.State == TEXT("pupilMm")) { S = VPupil; }
		W(X.Group, X.Param, X.Offset + X.Scale * S);
	}
}

FString BRFaceMH::FDriver::TopControls(int32 N) const
{
	TArray<TPair<float, int32>> Order;
	for (int32 i = 0; i < Applied.Num(); ++i)
	{
		if (Applied[i] > 0.02f)
		{
			Order.Add(TPair<float, int32>(Applied[i], i));
		}
	}
	Order.Sort([](const TPair<float, int32>& A, const TPair<float, int32>& B) { return A.Key > B.Key; });
	FString S;
	for (int32 i = 0; i < FMath::Min(N, Order.Num()); ++i)
	{
		S += FString::Printf(TEXT(" %s=%.2f"), BRFaceMHImpl::GCtrl[Order[i].Value], Order[i].Key);
	}
	return S;
}

FString BRFaceMH::FDriver::DescribeChannels() const
{
	const BRFaceMHImpl::FCfg& C = BRFaceMHImpl::Cfg();
	FString S;
	for (int32 e = 0; e < FMath::Min(ChanK.Num(), C.Presets.Num()); ++e)
	{
		if (ChanK[e] > 0.02f)
		{
			S += FString::Printf(TEXT(" %s=%.2f"), *C.Presets[e].Name.ToString(), ChanK[e]);
		}
	}
	return S;
}
