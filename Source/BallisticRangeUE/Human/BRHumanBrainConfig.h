// WAVE 8 BEHAVIOR: parsed Config/BRData/Human/behavior.json (cached per BRData::Version(); code defaults = the JSON's
// shipped values, so a missing key never breaks a human). Sources are cited in the JSON next to each value.
#pragma once

#include "CoreMinimal.h"

struct FBRBrainCfg
{
	int32 Version = -2;
	bool bEnabled = true;

	// perception
	float PerceptHz = 10.f, FovDeg = 100.f, GunFovDeg = 75.f, LosIntervalS = 0.3f;
	float AimBodyRadiusCm = 32.f, AimConeDeg = 2.5f, AimDwellS = 0.25f, AimMaxRangeM = 80.f, AimNearM = 5.f, AimFarThreat = 0.45f;
	float AimAdsMul = 1.f, AimHipMul = 0.65f;
	float PresenceRangeM = 12.f, PresenceThreat = 0.15f, ApproachRangeM = 8.f, ApproachSpeedMs = 0.6f, ApproachThreat = 0.38f;
	float CloseM = 2.5f, CloseThreat = 0.55f;
	float KatanaRangeM = 6.4f, KatanaCloseM = 3.f, KatanaThreat = 0.5f, KatanaCloseThreat = 0.95f;
	TMap<FName, float> ShotDb;
	float ShotDbDefault = 160.f;
	float StartleDb = 100.f, FearDb0 = 105.f, FearDb1 = 150.f, ShotFearMax = 0.55f, AwayShotMul = 0.6f;
	float NearMissM = 2.f, NearMissFear = 0.95f, SoundMs = 343.f, HabitTauS = 10.f, HabitPerShot = 0.3f;
	float WitnessRangeM = 45.f, WitnessFear = 0.85f, WitnessFallFear = 0.6f, WitnessCloseM = 8.f;

	// affect
	float FearRiseS = 0.35f, FearDecayS = 14.f, EventDecayS = 8.f, ShockDecayS = 0.6f, Sensitize = 0.3f;
	float PainRiseS = 0.9f, PainDelayS = 0.3f, PainDecayS = 120.f, Analgesia = 0.5f, PainPerJ = 0.0012f, PainStructural = 0.35f, PainMin = 0.25f;

	// states
	float AlertFear = 0.1f, AfraidFear = 0.33f, CalmFear = 0.06f, AlertHoldS = 6.f;
	float FreezeMinS = 0.5f, FreezeMaxS = 2.0f, CowerExitFear = 0.25f, SurrenderExitFear = 0.18f, ExitHoldS = 3.f;
	float PleadAfterMinS = 1.5f, PleadAfterMaxS = 4.f, PleadMinS = 3.f, PleadMaxS = 7.f, QuietMinS = 2.f, QuietMaxS = 5.f;
	float FleeMinS = 5.f, FleeMaxS = 11.f, FleeDistMinM = 18.f, FleeDistMaxM = 40.f, HurtFear = 0.75f, RefreezeAimS = 1.2f, ReactJump = 0.25f;

	// personality (Blanchard 2001 defensive-distance weights)
	float PSurrender = 0.62f, PFlee = 0.22f, PCower = 0.16f, PShotsFlee = 0.55f, PShotsCower = 0.45f, EscapeNearM = 4.f, EscapeFarM = 15.f;

	// movement
	float WalkMs = 1.35f, FleeMs = 3.6f, BackMs = 0.55f, HurtMs = 0.75f, LimpMs = 0.55f, Accel = 2.5f, Decel = 4.f, RunAccel = 4.f;
	float TurnDegS = 220.f, FaceDegS = 140.f;
	float TurnAccDegS2 = 900.f, FaceAccDegS2 = 600.f;   // W12 MOTION: move.turnAccDegS2 / faceAccDegS2 (0 = old instant rate)
	float RadiusCm = 30.f, HalfHeightCm = 70.f, LookaheadS = 0.9f, ProbeS = 0.15f, MaxStepCm = 45.f, MaxDropCm = 70.f;
	float AvoidHumansCm = 110.f, LakeDepthCm = 15.f;
	FVector2D BoundsMin = FVector2D(250.0, -6000.0), BoundsMax = FVector2D(25000.0, 9000.0);
	float MaxFromHomeM = 70.f;
	float BackStepMinM = 0.8f, BackStepMaxM = 2.2f, BackWhenCloserM = 8.f, HomeReturnS = 12.f, HomeTolM = 0.6f, HurtAwayM = 6.f;
	bool bSpawnYawIsFacing = true;                // the spawn / layout yaw is the direction the person faces (the mesh faces +Y)

	// idle life
	bool bWander = true;
	float WanderRadiusM = 2.5f, WanderMinS = 18.f, WanderMaxS = 50.f;
	float GestureMinS = 5.f, GestureMaxS = 14.f, GestureHoldMinS = 2.5f, GestureHoldMaxS = 7.f;
	float LookMinS = 1.5f, LookMaxS = 5.f, LookPlayerP = 0.25f, ShiftMinS = 5.f, ShiftMaxS = 12.f, WeaponFocusP = 0.35f;

	// voice
	TMap<FName, float> VoiceCooldown, VoicePriority;
	float VoiceGroupGapS = 1.2f, VoiceMinGapS = 1.0f;

	// range modes: mode id -> may the humans walk / flee (lab = a forensic stand)
	TMap<FName, bool> ModeMove;

	// animation
	TArray<FString> Walk, Jog;                    // 8 directions each (fwd, fwd-right, right, bwd-right, bwd, bwd-left, left, fwd-left)
	float WalkClipMs = 0.f, JogClipMs = 0.f;      // <= 0: measured from the clips
	float WalkMaxMs = 1.7f, JogFullMs = 2.8f;
	float PoseRaiseS = 0.22f, PoseLowerS = 0.8f;
	float GestureStillS = 1.5f;   // W11 MOTION: idle.gestureStillS: an idle gesture starts only after this long standing still (0 = old)
};

/** The cached config (reloads when BRData::Version() changes). Game thread only. */
const FBRBrainCfg& BRBrainCfg();
