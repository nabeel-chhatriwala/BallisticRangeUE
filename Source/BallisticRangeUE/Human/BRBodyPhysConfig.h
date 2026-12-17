// WAVE 4 BODYPHYS: parsed Config/BRData/Human/reactions.json (cached per BRData::Version(); code defaults = the
// report's starting values, so a missing key never breaks the body). Sources are cited in the JSON next to each value.
#pragma once

#include "CoreMinimal.h"

/** One anatomical joint motion of a pose (startle, hunch, kneel, writhe), applied on top of the idle animation. */
struct FBRPoseTerm
{
	FName Type;          // bone type: spine, neck, head, clavicle, upperarm, lowerarm, hand, thigh, calf, foot ...
	uint8 Motion = 0;    // 0 flex, 1 elevate, 2 protract, 3 adduct, 4 lateral (toward +side), 5 twist (toward +side)
	float Deg = 0.f;     // chain types (spine, neck) give the total for the chain, split over its bodies
};

struct FBRBodyPhysCfg
{
	int32 Version = -2;

	// skeleton (UE5 mannequin names; HUMANASSET's bodies share them)
	FVector Forward = FVector(0, 1, 0);           // mesh forward in component space (mannequin faces +Y)
	FVector Up = FVector(0, 0, 1);
	FName PelvisBone = TEXT("pelvis"), ChestBone = TEXT("spine_03"), HeadBone = TEXT("head");
	FName HandL = TEXT("hand_l"), HandR = TEXT("hand_r"), FootL = TEXT("foot_l"), FootR = TEXT("foot_r");
	FName ShoulderL = TEXT("upperarm_l"), ShoulderR = TEXT("upperarm_r"), NeckBone = TEXT("neck_01");
	TArray<TPair<FName, uint8>> GroupRoots;       // bone -> group (walk up the hierarchy, first hit)
	TArray<FString> TypePrefixes;                 // bone-type detection order
	TArray<FName> ChainTypes;                     // types whose pose degrees are split over the chain
	TMap<FName, float> FlexSign;                  // +1: flexion moves an up-pointing end forward / down-pointing end back

	// mass (de Leva 1996)
	bool bDeLeva = true;
	bool bUseVariantMassTable = false;            // variants.json bodyMassesKg overrides the asset's masses
	TArray<TPair<FString, FName>> SegmentOf;      // bone-type prefix -> segment id
	TMap<FName, float> SegMale, SegFemale;        // segment -> fraction of body mass (limb rows per side)
	TArray<FName> SidedSegments;                  // limb segments (one row per side); the others are shared

	// solver
	bool bGlobalSubstep = true;
	float SubstepHz = 120.f;
	int32 MaxSubsteps = 4;
	bool bSubstepDown = false;                    // W12 MOTION solver.substepDown: lying passive bodies (Down) keep the substeps on (true = old)
	int32 PosIters = 0, VelIters = 0, ProjIters = 0;   // 0 = keep the solver default
	float SleepMul = 1.f;
	int32 LimitResponse = 1;                      // drive targets vs joint limits: -1 keep asset, 0 none, 1 clamp linear, 2 clamp exact, 3 widen
	float AutoNoCollideShrink = 0.25f;            // overlap test on bounds shrunk by this fraction (-1 = off)

	// motors (Physics Control, acceleration mode: strength = natural frequency in Hz)
	float HzSpine = 4.5f, HzHead = 4.f, HzArm = 3.f, HzLeg = 5.f, HzOther = 4.f;   // loaded natural frequencies
	TMap<FName, float> TypeHz;                    // per bone type override (foot, hand ...)
	float MaxLoadScale = 60.f;
	float Zeta = 0.9f;
	float PassiveDamp = 2.f;                      // N*m*s/rad, passive joint damping that stays when tone is gone
	TMap<FName, float> PassiveTypeMul;            // per joint type (child bone type) multiplier of PassiveDamp
	float VelMul = 1.f;
	float SupLinHz = 2.5f, SupAngHz = 3.f, SupZeta = 1.f, ChestAngHz = 2.f;
	float VitalsToneWeight = 1.f;

	// impulse
	float ImpulseGain = 1.f, ImpulseMaxNs = 45.f;
	bool bClampToBullet = true;

	// local tone drop
	float DropMin = 0.2f, DropMax = 0.4f, DropRecMin = 0.15f, DropRecMax = 0.3f;
	int32 DropParents = 1;

	// startle
	float StartleOnMin = 0.07f, StartleOnMax = 0.12f, StartleDurMin = 0.15f, StartleDurMax = 0.3f, StartleTone = 1.3f;
	float StartleRise = 0.3f;                     // fraction of the duration to peak
	TArray<FBRPoseTerm> StartlePose;
	TArray<FBRPoseTerm> StancePose;               // relaxed stance on top of the idle (soft knees)
	TArray<FBRPoseTerm> BucklePose;               // collapse onset: knees / hips buckle while the legs lose tone
	TArray<FBRPoseTerm> GiveWayPose;              // give-way: lean toward the leg that went (lateral = toward that side)
	bool bSeverTermBodies = true;                 // OnSever: remove the cut subtree's bodies from this body's simulation

	// protective
	float ProtOnMin = 0.2f, ProtOnMax = 0.4f, ProtRampS = 0.35f, ProtHoldS = 2.f, ProtRelaxTo = 0.5f;
	float ReachHz = 3.f, ReachZeta = 1.f, ReachOffsetCm = 6.f, ReachArmTone = 0.45f, ReachDownMul = 0.5f, ReachMaxCm = 75.f;
	TArray<FBRPoseTerm> HunchPose;

	// structural / cord
	float StructRampS = 0.05f, StructTone = 0.05f, StructSupportRampS = 0.25f, StructSpineTone = 0.4f;
	float StructOtherLegTone = 0.12f, StructOtherLegRampS = 0.25f;
	TArray<TPair<FString, FString>> StructMap;    // structural bone substring -> "leg"/"arm"/"legs"/"spine" (side from _l/_r)

	// collapse (circulatory / hypovolemic / unconscious)
	float ColLegMin = 0.15f, ColLegMax = 0.25f, ColSpineMin = 0.3f, ColSpineMax = 0.5f, ColSpineTone = 0.1f;
	float ColUpperDelayS = 0.25f, ColUpperRampS = 0.3f, ColSupportRampS = 0.2f;
	float StandTone = 0.35f;                      // vitals Tone below which the legs give way
	bool bCollapseOnIncap = true;

	// CNS
	float CnsPassiveDamp = 2.f;

	// psychological stop
	float KneelS = 1.1f, KneelDropCm = 45.f, KneelHoldS = 2.5f, KneelLieS = 1.5f;
	TArray<FBRPoseTerm> KneelPose;

	// down
	float DownConsciousTone = 0.25f, DownLegTone = 0.1f, WritheDeg = 8.f, WritheMinS = 1.5f, WritheMaxS = 4.f;
	float DownEnterS = 1.2f;                      // after this long in a fall mode the body counts as down

	// settle
	float SettleSpeedCmS = 5.f, SettleHoldS = 0.5f, SettleMinS = 1.0f;
	bool bSleep = true;
	float SettleSleepMul = 20.f;                  // sleep threshold multiplier of settled bodies
	bool bGroundNotify = true;

	// WAVE 5 MOTION: animation layers (BRHumanAnim.h) + motor programs
	bool bAnim = true;                            // false: the old single-node idle (no layers)
	FString IdleClip;                             // empty = the variant's idleAnim
	float IdleRateJitter = 0.06f;                 // +- play-rate variety per body
	float BreathDeg = 0.7f, BreathHzMin = 0.2f, BreathHzMax = 0.3f;   // chest flexion amplitude (total over the spine chain), rest breathing 12-18 /min
	float SwayDeg = 0.8f, SwayPeriodMinS = 6.f, SwayPeriodMaxS = 12.f;   // slow postural sway (spine lateral + twist), head drift
	float HeadDriftDeg = 1.5f;
	TArray<FString> ReactFrontLgt, ReactFrontMed, ReactFrontHvy, ReactBackMed;
	float ReactMedJ = 700.f, ReactHvyJ = 2500.f;  // deposited energy thresholds of the clip classes
	float ReactAmpMin = 0.9f, ReactAmpMax = 1.5f, ReactAmpFullJ = 9000.f, ReactRateMin = 0.9f, ReactRateMax = 1.15f;
	TArray<FString> DeathFront, DeathBack, DeathLeft, DeathRight;
	float DeathRate = 0.9f;
	float DeathBlendInS = 0.5f, DeathWeightFall = 0.6f, DeathWeightFlaccid = 0.5f, DeathWeightDown = 0.5f;
	float ArmCatchTone = 0.7f;                    // conscious fall with intact arms: arms reach for the ground
	TArray<FBRPoseTerm> CatchPose;
	TArray<FBRPoseTerm> CurlPose;                 // conscious on the ground: curled around the wound
	float CurlDelayS = 1.0f, CurlRampS = 2.0f;
	float WeakeningTone = 0.55f;                  // hemorrhage: Vitals.Tone below which a conscious body goes down voluntarily (kneel / sit)
	float FlaccidFadeS = 0.12f;                   // CNS: tone 1 -> residual over this time (never a one-frame zero)
	float FlaccidResidual = 0.06f;                // residual joint stiffness fraction (muscle / connective-tissue tone) right after a CNS drop
	float FlaccidResidualHoldS = 0.6f;            // residual decays to zero over this time after the fade

	// ---- WAVE 8 BEHAVIOR: animated (kinematic) healthy body, physics on hits, heavier falls ----
	bool bKinematicIdle = true;                   // anim.kinematic.enabled: a healthy body is animation-driven (kinematic bodies); physics on a hit
	float ReturnAfterS = 1.4f;                    // a conscious standing body goes back to animation this long after its last hit
	float ReturnMaxComSpeedCmS = 30.f;            // ... only when its centre of mass moves slower than this
	float ReturnMaxOffsetCm = 14.f;               // ... and the simulated pelvis is within this of the animated pelvis
	float ReturnBlendS = 0.3f;                    // physics blend weight 1 -> 0 over this
	float HandoffVelMul = 1.f;                    // fraction of the walking / running velocity the bodies keep when physics takes over
	float FallLinDamp = 0.01f, FallAngDamp = 0.05f;   // body damping while falling (< 0: keep the asset's)
	float DownLinDamp = 0.6f, DownAngDamp = 0.8f;     // on the ground: kills the post-fall creep / slide
	float StandLinDamp = -1.f, StandAngDamp = -1.f;   // standing (< 0: the asset's)
	bool bContactMaterial = true;                 // contact.*: a body-tissue physical material on every body (no bounce, high friction)
	float ContactFriction = 0.9f, ContactStaticFriction = 1.1f, ContactRestitution = 0.f;
	FString SeverMode = TEXT("term");             // sever.mode: "term" (TermBodiesBelow) or "detach" (DetachSubtree: bodies leave the sim, bones stay attached)
	float KneelLieTone = 0.6f;                    // psych kneel: lie down early when the vitals Tone falls below this (else after holdS)
	float DownSettleSpeedCmS = 8.f;               // conscious lying bodies: below this COM speed the writhe / tone settle too (no creep)
	float StanceRampS = 0.5f;                     // the relaxed-stance knee flex ramps in over this after the animation hands over (no sudden sag)
	float LandHeightCm = 30.f;                    // a falling pelvis this close to the ground counts as landed: ground damping at once
	float MaxDepenetrationCmS = 60.f;             // cap of the solver's push-out speed (no pop / bounce off the ground after a fast fall); <= 0 = solver default

	// ---- W11 MOTION: glitch fixes (each one switchable from the data) ----
	bool bMeshRetarget = true;                    // anim.meshRetarget: per-mesh retarget correction of the clips (BRHumanAnim.cpp step 3b)
	bool bIntentSpring = true;                    // anim.intentSpring: pose channels follow their targets with a critically damped spring (no first-frame jump)
	bool bGestureArm = true;                      // anim.gestureArm: idle gestures blend per arm (no hand swap pop)
	bool bLookFade = true;                        // anim.lookFade: the look-at fades out behind the body (no shoulder-to-shoulder flip)
	float LookRateDegS = 240.f;                   // anim.lookRateDegS: max angular speed of the look-at (head turns ~100-350 deg/s)
	bool bLegIkStable = true;                     // anim.legIkStable: stable knee pole for the stance leg IK (no knee flip)
	float SpeedTauS = 0.03f;                      // W12 MOTION anim.speedTauS: lag of the locomotion speed behind the body (0.12 = old)
	float TurnStepTauS = 0.15f;                   // W12 MOTION anim.turnStepTauS: in-place stepping blend time constant (0 = old)
	float DirRateDegS = 200.f;                    // W12 MOTION anim.dirRateDegS: max turn rate of the locomotion direction blend (0 = old lerp)
	bool bPlantFallback = true;                   // W12 MOTION anim.plantFallback: wider stance band for clips without a left plant
	float PoleRateDegS = 540.f;                   // W12 MOTION anim.poleRateDegS: arm IK elbow side turn rate (0 = old instant)
	float ArmRelaxW = 1.f, ArmRelaxAbdDeg = 5.f, ArmRelaxMaxDeg = 12.f, ArmRelaxElbowDeg = 8.f, ArmRelaxSwingDeg = 1.5f;   // W12 MOTION anim.armRelax.* (weight 0 = off)
	bool bPassiveVelocityFollow = false;          // motors.passiveVelocityFollow: true = old (lying passive joints' damping follows the animation velocity)
	bool bSliceDetach = true;                     // sever.sliceDetach: a katana (SLICE) sever takes the cut bodies out of the ragdoll (DetachSubtree)
	bool bPhaseAlign = true;                      // anim.stride.phaseAlign: directional walk / jog clips aligned on the left mid-stance
	bool bStride = true;                          // anim.stride.enabled: natural cadence + stride warping (no slow-motion long strides)
	float CadWalkA = 1.0f, CadWalkB = 0.62f;      // anim.stride.walkA / walkB: walking cadence (steps/s) = a + b * speed (m/s)
	float CadRunA = 2.2f, CadRunB = 0.15f;        // anim.stride.runA / runB: running cadence
	float CadRunFromMs = 2.2f;                    // anim.stride.runFromMs: speed where the running relation takes over
	float StrideMinScale = 0.35f, StrideMaxScale = 1.15f;   // anim.stride.minScale / maxScale
	bool bSettleAllBodies = true;                 // settle.allBodies: a lying body sleeps only when EVERY body is still (not just the pelvis)
	float SettleLimbSpeedCmS = 10.f;              // settle.limbSpeedCmS: max linear speed of any body to count as still
	float SettleLimbAngRadS = 1.0f;               // settle.limbAngRadS: max angular speed of any body to count as still
	float SettleCalmAfterS = 3.0f, SettleCalmComCmS = 15.f, SettleCalmHoldS = 0.5f, SettleCalmMaxCmS = 60.f;   // settle.calm*: W11 MOTION calm-COM sleep (calmAfterS 0 = off)
	bool bSettleKeepDamping = true;               // settle.keepDampingUntilAsleep: W11 MOTION, controls off only once the bodies sleep
	float SettleKeepDampingMaxS = 1.5f;           // settle.keepDampingMaxS: ... or after this long
	float SettleWakeHoldS = 0.f;                  // settle.wakeHoldS: W11 MOTION, re-sleep bodies found awake this long after the sleep (0 = off)
	float SettleWindowS = 1.0f;                   // settle.windowS: net-motion window of the lying-body sleep test
	float SettleNetCm = 2.5f;                     // settle.netCm: every body moved less than this over the window -> sleep (jitter in place)
	float SettleLongS = 6.f, SettleNetLongCm = 6.f;   // settle.longS / netLongCm: after this long down, a looser net-motion limit
	float SettleJitterMaxCmS = 40.f;              // ... while no body is faster than this (micro-jitter, not a swinging limb)
	int32 ResleepChecks = 2;                      // settle.resleepChecks: a settled body that woke up is put back to sleep only after this many slow 0.5 s checks in a row (a falling one is not)
	float ResleepMaxCmS = 15.f;                   // settle.resleepMaxCmS: ... and only if no body is faster than this
	float GuardMaxSpeedCmS = 8000.f;              // guard.maxSpeedCmS: the divergence guard restores only a solver explosion (NaN / faster than this) ...
	float GuardMaxDistCm = 6000.f;                // guard.maxDistCm: ... or a body this far from where its physics started (a blast may throw a body 15 m)
	bool bGuardSleepOnRepeat = false;             // guard.sleepOnRepeat: old behaviour, 3 trips in 2 s froze the body where it was (could be mid-air)

	// test cartridges: id -> (bullet mass kg, impact speed m/s)
	TMap<FName, FVector2D> TestCalibres;
	TMap<FName, FName> GunCalibre;                // gun id -> test calibre id
};

/** The cached config (reloads when BRData::Version() changes). Game thread only. */
const FBRBodyPhysCfg& BRBodyPhysCfg();
