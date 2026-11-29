// W4 WOUND: the physiology as a plain struct (report phase 2: "A pressure-driven leak model runs that clock in seconds to
// minutes"). Pulse-style circuit: every leak is an orifice to ground, Q = Cd A c sqrt(2 dP / rho) capped by the vessel's
// baseline flow; arterial-side leaks sit in parallel with the systemic bed (MAP = SVR (CO - sum Q(MAP))) so a great-vessel
// hole steals the cardiac output; venous / pulmonary / capillary leaks drain the volume only. Ottesen-type baroreflex
// (Pulse nu 4, saturation 0.78, last-ditch 40-45 mmHg, setpoint reset), filling f(V), cavities with back-pressure and
// tamponade, cerebral hypoperfusion clock (O2 reserve), arrest. ~10 ODEs, explicit Euler. Used by UBRVitalsComponent and
// by the Monte Carlo / acceptance tests.
#pragma once
#include "CoreMinimal.h"
#include "Human/BRWoundData.h"

namespace BRVitalsConst
{
	constexpr float PaPerMmHg = 133.322f;
}

enum class EBRLeakPressure : uint8 { Arterial, Venous, Pulmonary, Organ, Capillary, Ventricle, Fixed };

/** One leak to add (WOUND fills it per FBRBleed; tests build them by hand). */
struct FBRLeakSpec
{
	int32 WoundId = 0, BleedIndex = 0;
	FName Vessel;
	EBRBleedKind Kind = EBRBleedKind::Venous;
	EBRBleedTarget Target = EBRBleedTarget::External;
	uint8 Side = 0;                   // thorax: 1 left, 2 right
	EBRLeakPressure Pressure = EBRLeakPressure::Venous;
	float AreaMm2 = 0.f;              // effective orifice
	float CapMlMin = 1e9f;            // cap at baseline CO
	float PresFrac = 1.f;             // Organ / Ventricle: fraction of MAP
	float FixedMlMin = 0.f;           // Pressure == Fixed: constant flow (Pulse fixed-flow mode; tests)
	float TauS = 0.f, CMin = 1.f;     // haemostasis (tau 0 = none)
	bool bTransected = false;
	FName Bone;
	FVector BoneLocalPos = FVector::ZeroVector;
	bool bAtExit = false;
	float HeightCm = 0.f;             // opening height relative to the heart (+ above), updated by the owner
};

struct FBRLeakState : public FBRLeakSpec
{
	float C = 1.f;                    // open fraction
	float FlowMlMin = 0.f, ExtFlowMlMin = 0.f;
};

/** Everything a wound does to the physiology / incapacitation state (WOUND -> vitals; also the Monte Carlo input). */
struct FBRWoundOutcome
{
	TArray<FBRLeakSpec> Leaks;
	float PumpFactor = 1.f;           // ventricular damage (multiplies stroke volume)
	bool bCirculatory = false;        // heart / great vessel destroyed: the unconsciousness that follows is "circulatory"
	bool bBreathing = false;          // open pneumothorax / lung blast: faster hypoxia under hypoperfusion
	bool bStandLost = false, bArmL = false, bArmR = false;
	FName StructuralBone;
	FName CordLevel;
	int32 CordRegion = 0;             // 0 none, 1 C1-C3, 2 C4-C8, 3 T1-L5
	bool bCnsInstant = false;         // immediate incapacitation ("cns")
	bool bUnconscious = false;        // ... and consciousness lost now (brain / brain stem / C1-C3 / concussion)
	float WakeAfterS = -1.f;          // concussion: may wake after this (vitals permitting)
	bool bInstantDeath = false;
	float DeathDelayS = -1.f;         // brain death / apnoeic arrest after the hit
	bool bPsych = false;
	float PsychDelayS = 0.f;
	float PsychP = 0.f, E15J = 0.f;
	bool bStructuralIncap = false;    // legs gave way (instant "structural")
};

struct BALLISTICRANGEUE_API FBRPhysioState
{
	// baseline
	float V0 = 5500.f, Co0 = 5.6f, Map0 = 95.f, Hr0 = 72.f, MapSet = 95.f;
	// state
	float V = 5500.f, HRm = 1.f, SVRm = 1.f, LdT = 0.f, LdFail = 0.f, ActiveS = 0.f, Pump = 1.f;
	float Cav[8] = {0, 0, 0, 0, 0, 0, 0, 0};   // indexed by EBRBleedTarget; [7] = right hemithorax ([1] left)
	float Hyp = 0.f, O2Reserve = 10.f, ArrestHold = 0.f, WakeT = 0.f;
	bool bUnconscious = false, bArrest = false, bBreathing = false;
	float T = 0.f, TUnconscious = -1.f, TArrest = -1.f;
	// outputs
	float MAP = 95.f, HR = 72.f, CO = 5.6f, CppMmHg = 95.f, ICP = 0.f, ExtFlow = 0.f, IntFlow = 0.f, LostExtMl = 0.f, LostIntMl = 0.f;
	TArray<FBRLeakState> Leaks;

	void Init(const FBRPhysioDef& P, float InV0, float InCo0, float O2ReserveS);
	void AddLeak(const FBRPhysioDef& P, const FBRLeakSpec& S);
	void Step(const FBRPhysioDef& P, float Dt);
	float LossFrac() const { return 1.f - V / FMath::Max(1.f, V0); }
	int32 ShockClass() const;
	float CavityMl() const;

	/** Blood volume at spawn: Nadler 1962 (height m, mass kg) or mL/kg (physiology.json baseline). */
	static float BloodVolume0(const FBRPhysioDef& P, float HeightCm, float MassKg, bool bFemale);
	/** Leak flow for a given MAP (no state change). */
	float LeakFlow(const FBRPhysioDef& P, const FBRLeakState& L, float Map, float COratio) const;
	/** Monte Carlo / tests: time from the hit to incapacitation (s, -1 = none within WindowS) and the cause. */
	static float PredictIncap(const FBRPhysioDef& P, float V0Ml, float Co0, float O2ReserveS, const FBRWoundOutcome& O, float WindowS,
	                          FName& OutCause, float Dt = 1.f / 30.f);
};
