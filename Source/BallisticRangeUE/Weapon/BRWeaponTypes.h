// BRWeaponTypes.h — per-gun presentation / feel data for the player weapons (weapons agent), ported from the Godot game:
//   guns/gun_model.gd + guns/README.md   (anchors in gun space, moving parts, pivots, travel)
//   anim/viewmodel_rig.gd VM table       (viewmodel FOV, hip pose, sprint pose, visual kick)
//   anim/anim_lib.gd                     (ADS time)
//   scripts/main/game.gd FEEL            (aim sway, aim recoil, dispersion, MV sd, brake)
// Ballistic data (MV, BC, twist, sight height, zero, optic) is NOT duplicated here: it comes from UBallisticsSubsystem
// (BR::kGuns, Ballistics/) by the same gun id.
//
// Frames:
//   Godot gun space : metres (here mm), bore on −Z through x = y = 0, breech face z = 0, +X right, +Y up.
//   UE gun root     : cm, X forward (toward the muzzle), Y right, Z up. GunMmToRoot() converts. The imported glTF
//                     meshes have their node transforms baked as (x, z, y)·100, so a part mesh sits under the gun root
//                     with a relative yaw of +90° (BOARD.md convention).
//   Godot camera    : metres, x right, y up, z toward the viewer.  GodotCamToUE() converts to UE camera-local cm.
#pragma once

#include "CoreMinimal.h"
#include "Weapon/BRGunData.h"

class USoundBase;

/** Visual recoil of the viewmodel (VM.kick in viewmodel_rig.gd). Metres / degrees / Hz / seconds as in Godot. */
struct FBRKick
{
	float Back = 0.024f, Up = 0.004f, Rise = 2.4f, Side = 0.8f, Roll = 1.2f, Snap = 13.0f, Settle = 0.07f;
	float CamRoll = 0.5f, FovPunch = 0.6f, Shake = 0.0f;
};

/**
 * Round 4 (HC-VIEWMODEL): CoD-style hip framing per gun (bigger, closer, lower right, bore toward the screen centre).
 * Selected by br.vm.Frame (1 = this table, 0 = the round-1..3 VmFovDeg / HipPos / HipRot / shoulders of FBRGunDef);
 * br.vm.HipOfs "x y z rx ry rz" (Godot camera m / deg), br.vm.FovOfs (deg) and br.vm.ShOfsR / br.vm.ShOfsL "x y z" (m)
 * are added live for quick A/B. ADS is unaffected (the eye anchor lands on the camera at full ADS either way).
 */
struct FBRFraming
{
	bool bSet = false;
	float VmFovDeg = 46.0f;                 // vertical
	FVector HipPos = FVector::ZeroVector;   // Godot camera space, m (eye anchor)
	FVector HipRot = FVector::ZeroVector;   // deg: x muzzle up, y muzzle left, z top rolled left
	FVector ShoulderROfs = FVector::ZeroVector;   // Godot camera m, added to the gun's shoulders
	FVector ShoulderLOfs = FVector::ZeroVector;
	float SupportRollDeg = 0.0f;            // hip support palm rotated about the bore axis (+ = toward the left side of the gun)
	float SupportFwdCm = 0.0f;              // hip support palm moved along the bore (+ = toward the muzzle)
	float SupportUpCm = 0.0f;               // hip support palm moved up (gun root Z, after the roll)
	bool bSprint = false;                   // sprint pose override (else FBRGunDef::SprintPos / SprintRot)
	FVector SprintPos = FVector::ZeroVector;
	FVector SprintRot = FVector::ZeroVector;
	float ActionPushM = 0.12f;              // reload / bolt cycle: gun pushed out (m) so the hands working it are not in the lens
};

/**
 * W2 BODY: third-person stance of the full-body shadow caster (UBRBodyComponent). The body's gun is placed in CAMERA space
 * like the viewmodel (eye anchor at HipPos / HipRot in Godot camera m / deg at the hip, on the eye at full ADS), but with a
 * realistic shouldered "low ready" instead of the CoD framing, so the shadow of the gun points where the player aims.
 * Overridable per gun in Config/BRData/body.json ("guns": {"<id>": {"hipPos": [..], ...}}), hot-reloaded.
 */
struct FBRBodyStance
{
	FVector HipPos = FVector(0.03, -0.11, 0.02);     // Godot camera space, m (eye anchor)
	FVector HipRot = FVector(-3.0, 1.0, -4.0);       // deg: x muzzle up, y muzzle left, z top rolled left
	FVector SprintPos = FVector(-0.06, -0.30, -0.06);
	FVector SprintRot = FVector(-38.0, 32.0, -25.0);
	FName AnimSet = "rifle";                        // locomotion set (rifle | pistol)
};

/** A hand target on the gun (gun_model.gd anchor): palm centre, finger direction (anchor −Z), back of hand (+Y). */
struct FBRHandAnchor
{
	FVector PosMm = FVector::ZeroVector;
	FVector Fingers = FVector(0, 0, -1);   // Godot gun space
	FVector Back = FVector(0, 1, 0);
};

/** A group of part meshes posed about one pivot (static pose, slide/bolt travel or bolt rotation). */
struct FBRPartGroup
{
	TArray<FString> Meshes;             // mesh asset names inside the gun's mesh folder
	FVector PivotMm = FVector::ZeroVector;   // Godot gun space mm
	FRotator Rotation = FRotator::ZeroRotator;   // applied about the pivot, UE gun-root axes (pitch = muzzle up about +Y)
};

struct FBRGunDef
{
	FName Id;                     // ballistics gun id (p17, ar15, m700, m82)
	FString DisplayName;
	FString Caliber;              // sound / flash key: 9x19, 556, 308, 50bmg
	FString MeshDir;              // /Game/... folder with the gun's StaticMeshes
	TArray<FString> SkipMeshes;   // meshes in MeshDir that are not drawn (hidden in Godot)
	FString ScopeDir;             // optic mesh folder ("" = iron sights)
	TArray<FString> ScopeSkip;    // flip caps (drawn closed in the GLB; Godot keeps them open)
	FVector ScopeMountMm = FVector::ZeroVector;

	// anchors (Godot gun space, mm) — from the GLB empties
	FVector EyeMm = FVector::ZeroVector;
	FVector MuzzleMm = FVector::ZeroVector;
	FVector FlashMm = FVector::ZeroVector;
	FVector GripMm = FVector::ZeroVector;     // grip_r: pivot of the rig's additive gun offsets

	// moving parts
	FBRPartGroup Slide;           // slide / bolt carrier / bolt (travels toward the stock on firing)
	float SlideTravelMm = 0.0f;
	float SlideCycleS = 0.08f;    // auto-cycle time (semi-autos); bolt guns use the bolt cycle below
	FBRPartGroup BoltRot;         // m700: bolt body + handle, rotates about the bore (handle up = roll −90°)
	TArray<FBRPartGroup> StaticPoses;   // e.g. folded bipod legs, cocked p17 hammer

	// first-person arms (arms/fp_arms.gd STANCES + gun anchors grip_r / support_l)
	FBRHandAnchor GripR;
	FBRHandAnchor SupportL;
	FVector ShoulderR = FVector(0.10, -0.135, 0.19);   // Godot camera space, m
	FVector ShoulderL = FVector(-0.17, -0.30, 0.0);   // fp_arms.gd rifle: (-0.165, -0.2, -0.01) (lowered: no shoulder follow here)
	FVector PoleR = FVector(0.6, -1.0, 0.15);
	FVector PoleL = FVector(-0.45, -1.0, 0.2);
	float Reach = 0.0f;                                // support shoulder forward at the hip (VM.reach), m

	// viewmodel (viewmodel_rig.gd VM row)
	float VmFovDeg = 46.0f;       // vertical
	FVector HipPos = FVector::ZeroVector;    // Godot camera space, m
	FVector HipRot = FVector::ZeroVector;    // deg: x muzzle up, y muzzle left, z top rolled left
	FVector SprintPos = FVector::ZeroVector;
	FVector SprintRot = FVector::ZeroVector;
	float Lag = 1.0f;
	float Bob = 1.0f;
	FBRKick Kick;
	float AdsTimeS = 0.26f;
	FBRFraming CodFrame;          // round 4 framing (see FBRFraming)
	FString KitDir;               // round 4: attachment dressing meshes (gun space, added at the gun root) — br.vm.Kit 1|0

	// game.gd FEEL
	float SwayMrad = 3.0f;        // standing aim sway amplitude
	float KickMrad = 22.0f;       // aim recoil
	float Moa = 1.6f;             // dispersion
	float MvSdMs = 7.0f;          // muzzle-velocity standard deviation
	float Brake = 0.0f;

	// handling
	bool bBoltAction = false;
	float BoltCycleS = 0.0f;      // m700: open + close after each shot
	float ReloadS = 1.8f;
	float FlashScale = 1.0f;
	float FlashIntensity = 1.0f;

	// ─── round 2 (AAA pass): reload choreography, hands, brass, muzzle FX (Godot gun_model.gd / fp_arms.gd / fx.gd) ──
	FBRPartGroup Mag;                        // detachable magazine meshes (withdraw along MagInsDir, then ride the left hand)
	FVector MagInsDir = FVector(0, -1, 0);   // Godot gun space, unit
	float MagInsLenMm = 120.0f;              // withdrawal distance until the mag is free of the well
	FBRHandAnchor MagL;                      // left palm on the magazine (mag space == gun space when seated)
	FBRPartGroup Charge;                     // AR-15 charging handle + latch (own travel)
	float ChargeTravelMm = 0.0f;
	FBRHandAnchor ChargeL;                   // left hand on the charging handle (AR) / slide rear (p17); moves with the part
	FBRHandAnchor BoltKnob;                  // right hand on the bolt knob (m700) / charging knob (m82); moves with the part
	FBRHandAnchor SupportAds;                // support palm at ADS (AR-15 C-clamp); PosMm == 0 -> SupportL
	FName GripPose = "grip", TriggerPose = "trigger", SupportPose = "support", SupportPoseAds = "support";
	FVector EjectPortMm = FVector::ZeroVector;   // Godot gun space
	FVector EjectDir = FVector(1, 0.35, 0.25);   // Godot gun space: + x right, + y up, + z back (toward the shooter)
	float EjectSpeed = 4.0f;                     // m/s
	FString CaseMesh;                            // /Game/... fired case static mesh
	FString BrassSound = TEXT("brass_small");
	// muzzle FX (fx.gd CAL rows): device "pistol" | "a2" | "bare" | "brake"
	FName MuzzleDevice = "bare";
	float FlashLenM = 0.09f, FlashWidM = 0.06f, StarM = 0.065f, BurstM = 0.17f;
	int32 Sparks = 10;
	float GasN = 9, GasOpacity = 0.17f, GasSpeed = 10.0f, GasSizeM = 0.32f, GasLifeS = 2.6f;
	float LightGain = 0.5f, LightRangeM = 3.0f;
	int32 BrakeSideGas = 0;
	float BrakeDust = 0.0f;
	// audio: per-gun foley folder (audio/foley/<id>) + report layers
	float ReportGain = 1.0f;

	// W2 BODY
	FBRBodyStance Body;

	// W6 ARMORY: the optic currently fitted (BRWeapon::ApplyOptic rewrites ScopeDir / ScopeSkip / ScopeMountMm / EyeMm from it)
	FBROpticDef Optic;
};

/** Hand target for UBRArmsComponent: palm frame in camera space (X = fingers, Z = back of the hand), finger preset. */
struct FBRHandTarget
{
	bool bValid = false;
	FTransform PalmCam = FTransform::Identity;
	FName Pose = "relaxed";
	/** 0..1 extra index curl (trigger press) on top of the pose. */
	float Trigger = 0.0f;
};

namespace BRWeapon
{
const TArray<FBRGunDef>& GunDefs();
const FBRGunDef* FindGun(FName Id);
/** W6 ARMORY: fits an optic on a gun (in place, like the body.json overrides): scope meshes + mount, eye anchor, sight line. The
 *  viewmodel must rebuild the gun (UBRViewmodelComponent::SetGun) to show it. Returns false for an unknown gun. */
bool ApplyOptic(FName GunId, const FBROpticDef& Optic);
/**
 * W2 BODY: Config/BRData/body.json overrides (hand anchors, shoulders / poles, finger presets, body stance), applied in
 * place to the gun table (pointers stay valid). Cheap mtime poll; returns true when the file changed and was re-applied.
 */
bool PollDataOverrides();
/** Finger preset override from body.json ("fingers": {"<gun>/<pose>" | "<pose>": [[5] x 5]}); false if none. */
bool FindFingerOverride(const FString& Key, float Out[5][5]);
/** W2 BODY A/B: br.vm.LegacyGrip 1 = the round-4 grip (no palm contact, no trigger IK, pole-table elbows, closure at the
 *  un-framed support palm) for before / after stills. */
bool LegacyGrip();
/** body.json "body" object (global body / grip knobs), may be null. */
TSharedPtr<class FJsonObject> BodyConfig();
/** Effective hip framing this frame: br.vm.Frame table (or the legacy fields) + the live br.vm.* offsets. */
FBRFraming GetFraming(const FBRGunDef& G);

/** Godot gun space mm → UE gun-root local cm. */
inline FVector GunMmToRoot(const FVector& Mm) { return FVector(-Mm.Z, Mm.X, Mm.Y) * 0.1; }
/** Godot camera space m → UE camera local cm. */
inline FVector GodotCamToUE(const FVector& M) { return FVector(-M.Z, M.X, M.Y) * 100.0; }
/** Godot camera-space Euler degrees (YXZ: x muzzle up, y muzzle left, z top rolled left) → UE rotator (same order). */
inline FRotator GodotEulerToUE(const FVector& Deg) { return FRotator(Deg.X, -Deg.Y, -Deg.Z); }
/** Vertical FOV → horizontal FOV at a 16:9 reference aspect (UE FOVs are horizontal). */
inline float VFovToHFov(float VDeg, float Aspect = 16.0f / 9.0f)
{
	return FMath::RadiansToDegrees(2.0f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(VDeg) * 0.5f) * Aspect));
}
/** Standard normal sample (Box–Muller), as game.gd _gauss(). */
inline float Gauss(FRandomStream* S = nullptr)
{
	const float U1 = FMath::Max(1e-12f, S ? S->FRand() : FMath::FRand());
	const float U2 = S ? S->FRand() : FMath::FRand();
	return FMath::Sqrt(-2.0f * FMath::Loge(U1)) * FMath::Cos(2.0f * PI * U2);
}
/** Smootherstep as the rig's ADS ease. */
inline float Smootherstep(float X) { return X * X * X * (X * (X * 6.0f - 15.0f) + 10.0f); }

/** /Game/BRWeapons/Audio/SW_<Name> (null if missing). */
USoundBase* LoadSound(const FString& Name);
/** Plays /Game/BRWeapons/Audio/SW_<Name> as a 2D sound (no-op if missing). */
void PlaySound2D(const UObject* WorldContext, const FString& Name, float Volume = 1.0f, float Pitch = 1.0f);
/**
 * Foley by name with variants (Godot Sfx.foley): tries SW_<gun>_<name>_<n> (n random among the imported variants),
 * then SW_<name>_<n>, then SW_<name>. 2D (in the player's hands), +-3 % pitch jitter. Returns false if nothing exists.
 */
bool PlayFoley(const UObject* WorldContext, const FString& Name, FName GunId = NAME_None, float Volume = 1.0f);
/** Random variant SW_<prefix>_<n> (n = 1..8, only existing ones), or SW_<prefix>. */
USoundBase* LoadVariant(const FString& Prefix);
/** Godot gun-space direction -> UE gun-root axes. */
inline FVector GunAxis(const FVector& G) { return FVector(-G.Z, G.X, G.Y); }
/** Palm frame (UE gun-root space) of a hand anchor: X = fingers, Z = back of the hand. */
FTransform AnchorFrame(const FBRHandAnchor& A);

/** Godot game.gd wind_eval: mean wind + gusts varying along the range and in time. UE cm/s at a UE position (cm). */
FVector GustWind(const FVector& MeanCmS, float Gust, const FVector& PosCm, double TimeS);
}
