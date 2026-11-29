// BRFaceMH.h — W9 MHEXPR (2026-11-29): facial animation of a MetaHuman head in MetaHuman rig-control space.
//
// UBRFaceComponent (W8 FACE) drives the 52 ARKit + 15 viseme morph targets of the old MakeHuman heads. When a human wears
// a MetaHuman head (UBRMHFaceComponent active, W9 MHRIG), the same component switches to this driver instead: it renders
// affect / state / vitals / gaze / VOICE lines straight into the MetaHuman face rig's raw controls (the 251
// "CTRL_expressions_*" curves RigLogic reads; names = the raw controls of the archetype DNA, MetaHumanCoreTechLib/Content/
// ArchetypeDNA/SKM_Face.dna), and into the face's material parameters (skin state, pupils).
//
// Layers (all in control space, Config/BRData/Human/mh_expr.json; research + sources there):
//   1. expression channels (neutral-alive, fear, terror, surprise, shock, pain, agony, plead, crying, scream, anger, cower,
//      exertion, unconscious, dead): FACS action-unit prototypes -> controls through the "facs" AU table, plus direct
//      control overrides; each channel has its own onset / offset dynamics (critically damped, S-shaped), combined by
//      probabilistic OR; per-person hemiface asymmetry, expressivity and per-control lag jitter;
//   2. micro-expressions (< 0.5 s leaks: fear flashes while pleading, miserable smiles, pain flinches);
//   3. physiology: breathing (nostril flare, throat, mouth breathing, accessory neck muscles), sobbing (convulsive
//      inspirations, chin quiver, lip tremor), fear lip tremor, jaw tremor / chattering in shock, swallowing, micro-motion;
//   4. gaze: fixations / saccades on the main sequence, vergence, lid-gaze coupling; blinks (Poisson + startle + saccade);
//   5. lip sync: VOICE's 15-viseme timeline -> articulators (jaw, lip closure, rounding, spreading, labiodental, tongue)
//      with per-articulator Cohen-Massaro dominance coarticulation and loudness-scaled jaw; non-verbal vocal sounds
//      (screams, whimpers, pain sounds, sobs) as category poses scaled by loudness;
//   6. skin / eyes: pallor (blood loss, shock, fear, death), cyanosis, flush, sweat, tears L/R, eye redness, pupil size
//      (light-adapted diameter + arousal / pain dilation + hippus; fixed mid-dilated when dead).
// The driver has no UObject dependency: inputs in, control / material values out through ISink (tests use a recorder).
#pragma once

#include "CoreMinimal.h"
#include "Human/BRHumanBehaviorTypes.h"

namespace BRFaceMHImpl { struct FCat; }

namespace BRFaceMH
{
	/** Material group ids (same order as EBRMHMat in BRMHFaceComponent.h: Skin, Eyes, Mouth, Hair, All). */
	enum class EGroup : uint8 { Skin = 0, Eyes = 1, Mouth = 2, Hair = 3, All = 4 };

	/** Number of rig controls (the raw controls of the MetaHuman face DNA). */
	BALLISTICRANGEUE_API int32 NumControls();
	/** Short raw-control name ("browDownL"). */
	BALLISTICRANGEUE_API const TCHAR* ControlShortName(int32 Index);
	/** Rig curve name ("CTRL_expressions_browDownL"). */
	BALLISTICRANGEUE_API FName ControlCurve(int32 Index);
	/** Index of a short ("browDownL") or full ("CTRL_expressions_browDownL") name, INDEX_NONE if unknown. */
	BALLISTICRANGEUE_API int32 ControlIndex(const FString& Name);
	/** True if mh_expr.json defines this expression preset. */
	BALLISTICRANGEUE_API bool HasPreset(FName Preset);
	BALLISTICRANGEUE_API TArray<FName> PresetNames();
	/** Config problems found while loading mh_expr.json (unknown control / AU names ...), for tests and the log. */
	BALLISTICRANGEUE_API const TArray<FString>& ConfigWarnings();
	/** Control vector of a preset at intensity 1 (NumControls floats; empty if unknown). */
	BALLISTICRANGEUE_API TArray<float> PresetVector(FName Preset);
	/** mh_expr.json "enabled" (false: the component keeps the old morph path even with a MetaHuman head). */
	BALLISTICRANGEUE_API bool IsEnabled();
	/** Vitals-only fallback when no brain drives the affect (mh_expr.json drive.fallback*). */
	BALLISTICRANGEUE_API void GetFallback(float& OutWoundPain, float& OutPainDecayS, float& OutShockOnHit, float& OutShockDecayS);
	/** Game-thread cost of FDriver::Update over all faces (updates, seconds). */
	BALLISTICRANGEUE_API void GetDriverCost(int64& OutUpdates, double& OutSeconds);

	/** Where the driver's output goes (UBRMHFaceComponent in game, a recorder in tests). */
	class ISink
	{
	public:
		virtual ~ISink() {}
		virtual void SetControl(int32 Index, FName Curve, float Value) = 0;
		virtual void SetScalar(EGroup Group, FName Param, float Value) = 0;
	};

	/** Everything the driver needs from the world for one update. */
	struct FInputs
	{
		double Now = 0.0;
		float DistM = 0.f;
		// affect + state (brain, with test overrides already blended in)
		FBRHumanAffect Affect;
		EBRHumanState State = EBRHumanState::Calm;
		float Consciousness = 1.f;
		bool bDead = false;            // slack dead face
		bool bUnconscious = false;     // slack unconscious face
		bool bCnsDeath = false;        // instant brain death (relax at once)
		bool bAffectOverride = false;
		FName ExprOverride;            // test / scripted preset (NAME_None = affect-driven)
		float ExprOverrideK = 1.f;
		float OverrideBlendS = 0.25f;
		// vitals (ABRHumanTarget::Vitals + UBRVitalsComponent::GetPhys)
		float BloodLossFrac = 0.f;     // 1 - V / V0
		int32 ShockClass = 0;          // ATLS 0..4
		float HeartRate = 72.f;
		float HypoxiaFrac = 0.f;       // cerebral hypoperfusion clock / O2 reserve (0..1+)
		bool bBreathingCompromised = false;
		bool bArrest = false;
		double DeathTime = -1.0;       // world time of death (-1 alive)
		double LastWoundAt = -100.0;
		float LastWoundSeverity = 0.f; // 0..1
		// gaze: desired per-eye direction in the head frame (deg; X yaw + toward the person's left, Y pitch + up)
		bool bLookTarget = false;
		FVector2D DesL = FVector2D::ZeroVector, DesR = FVector2D::ZeroVector;
		float TargetDistCm = 300.f;
		// lip sync (the component owns the line and its clock)
		const FBRVoiceLineInfo* Line = nullptr;
		float LineT = 0.f;             // seconds into the line (VOICE's playback clock when it plays)
		bool bLineActive = false;
		// test overrides (control index -> value, applied last)
		const TMap<int32, float>* ControlOverrides = nullptr;
		const TMap<FName, float>* SkinOverrides = nullptr;
	};

	/** Read-only state for Describe / tests. */
	struct FState
	{
		float Pallor = 0.f, Cyanosis = 0.f, Flush = 0.f, Sweat = 0.f, TearL = 0.f, TearR = 0.f, EyeRed = 0.f, PupilMm = 3.f;
		float Crying = 0.f, Distress = 0.f, Blink = 0.f, BreathRate = 14.f, SpeechAct = 0.f;
		FVector2D Gaze = FVector2D::ZeroVector;
		float GazeOverflowDeg = 0.f;
		bool bTalking = false;
		int32 Blinks = 0, Saccades = 0, Swallows = 0, Sobs = 0, Micro = 0;
		int32 LastWrites = 0;          // controls written by the last update
		FName TopChannel;
	};

	class BALLISTICRANGEUE_API FDriver
	{
	public:
		FDriver();
		/** Per-person randomness (asymmetry, expressivity, lag jitter, phases). */
		void Init(uint32 Seed);
		void Update(const FInputs& In, float Dt, ISink& Out);
		/** Sends 0 for every control written so far (hand-back to another driver). */
		void ReleaseAll(ISink& Out);
		const FState& GetState() const { return St; }
		float GetControl(int32 Index) const { return Applied.IsValidIndex(Index) ? Applied[Index] : 0.f; }
		/** "name=value" of the strongest controls. */
		FString TopControls(int32 N) const;
		/** Expression channel intensities now ("fear=0.82 plead=0.40 ..."). */
		FString DescribeChannels() const;

	private:
		struct FSpring { float X = 0.f, V = 0.f; };
		struct FMicroEv { int32 Preset = INDEX_NONE; float K = 0.f; double T0 = 0.0; float On = 0.1f, Hold = 0.1f, Off = 0.2f; };

		void UpdateLips(const FInputs& In, float Dt);
		void UpdateChannels(const FInputs& In, float Dt);
		void UpdatePhysiology(const FInputs& In, float Dt);
		void UpdateGaze(const FInputs& In, float Dt);
		void UpdateBlink(const FInputs& In, float Dt);
		void UpdateSkin(const FInputs& In, float Dt, ISink& Out);
		void StartSaccade(const FVector2D& To, double Now);
		/** effective intensity of a channel now (spring + micro-expressions), 0 if unknown */
		float K(int32 Preset) const;

		uint32 Seed = 0;
		FRandomStream Rng;
		int32 CfgVersion = -1;
		bool bAwakeNow = true, bDeadNow = false, bUncNow = false;
		float PainStyleU = 0.f;      // per-person pain-face style draw
		int32 PainP = INDEX_NONE;    // this person's pain preset
		// per person
		float HemiL = 1.f, HemiR = 1.f, Expressivity = 1.f, TearMulL = 1.f, TearMulR = 1.f;
		TArray<float> LagJitter;     // per control
		TArray<float> Phase;         // per control x3 (noise phases)
		// expression channels (index = preset order in the config)
		TArray<FSpring> Chan;
		TArray<float> ChanTarget;
		TArray<float> ChanK;
		TArray<FMicroEv> Micro;
		double NextMicroAt = 0.0;
		// expression target, smoothed expression, final output, what the sink has
		TArray<float> BufE, Cur, BufF, Applied;
		TArray<uint8> Written;
		bool bFirst = true;
		double LastNow = -1.0;
		double LastWoundSeen = -100.0, LastKickWound = -100.0;
		// distress / crying / sobs
		float Distress = 0.f, CryK = 0.f, CryTime = 0.f;
		double NextSobAt = 0.0, SobStart = -10.0;
		float SobAmp = 0.f, SobEnv = 0.f;
		// breathing / swallowing
		float BreathPhase = 0.f, BreathRate = 14.f;
		double NextSwallowAt = 0.0, SwallowStart = -10.0;
		// blinks
		double NextBlinkAt = 0.0, BlinkStart = -10.0;
		float BlinkAmp = 1.f, BlinkCloseS = 0.085f, BlinkHoldS = 0.04f, BlinkOpenS = 0.19f;
		bool bSqueezeBlink = false;
		float LastShock = 0.f;
		// gaze
		FVector2D GazeCur = FVector2D::ZeroVector, SaccFrom = FVector2D::ZeroVector, SaccTo = FVector2D::ZeroVector;
		FVector2D ScanOffsetDeg = FVector2D::ZeroVector;
		double SaccStart = -10.0, NextFixAt = 0.0;
		float SaccDurS = 0.f;
		// lips / voice line
		TArray<float> ArtCur, ArtT;  // articulator values
		const BRFaceMHImpl::FCat* LineCat = nullptr;
		float LineEnv = 0.f, LineLoud = 0.f, SpeechAct = 0.f, NvCur = 0.f;
		float Emph = 0.f, EmphTgt = 0.f;   // conversational brow emphasis
		bool bLineVerbal = false;
		int32 LastNvPose = INDEX_NONE;
		// skin / pupil
		float Pallor = 0.f, Cyan = 0.f, Flush = 0.f, Sweat = 0.f, TearL = 0.f, TearR = 0.f, EyeRed = 0.f, PupilMm = 3.f, ScreamHeat = 0.f;
		double LastSkinWrite = -10.0;
		bool bFirstSkin = true;
		TMap<FName, float> SkinApplied;
		FState St;
	};
}
