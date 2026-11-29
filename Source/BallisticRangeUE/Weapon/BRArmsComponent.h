// BRArmsComponent.h — first-person arms (weapons agent): /Game/Imported/Arms/fp_arms_mesh posed procedurally.
// Port of arms/fp_arms.gd (round 2):
//  - palm frames: the hand bone is placed from the PALM SURFACE CENTRE frame (fp_arms.gd _palm_off: 55 % from the wrist
//    to middle_01, palm depth from rig_info.json) so a gun anchor (palm centre, -Z fingers, +Y back) lands the palm on
//    the grip / fore-end instead of the wrist;
//  - analytic two-bone IK per arm with stance shoulders + pole vectors, forearm twist split with the twist bone;
//  - fingers: real per-joint rotations from the Godot presets (arms/finger_poses.json -> BRFingerPoses.inl, incl. per-gun
//    overrides): fingers [mcp, pip, dip flex, spread], thumb [cmc in-plane, cmc palmar, roll, mcp, ip], with the rig's
//    flex / spread / thumb axes derived from the bind pose exactly as fp_arms.gd _cache_rig(); per-hand angles approach
//    the requested preset exponentially (finger_blend_speed 14 /s) and the trigger press adds TRIGGER_PULL to the index.
// Attach to the camera at identity; call Solve() after the viewmodel pose each frame.
#pragma once

#include "CoreMinimal.h"
#include "Components/PoseableMeshComponent.h"
#include "Weapon/BRWeaponTypes.h"
#include "BRArmsComponent.generated.h"

UCLASS(ClassGroup = (BallisticRange))
class BALLISTICRANGEUE_API UBRArmsComponent : public UPoseableMeshComponent
{
	GENERATED_BODY()

public:
	UBRArmsComponent();

	/** Loads the arms mesh + materials and caches the bind pose / finger axes. Returns false if the mesh is missing. */
	bool InitArms();

	/**
	 * Right / Left: palm targets in CAMERA space (UBRViewmodelComponent::GetHandTargets). Ads 0..1 (support shoulder reach).
	 * Dt: finger blend time step (<= 0: snap to the preset, used by offscreen stills).
	 */
	void Solve(const FBRGunDef& Gun, const FBRHandTarget& Right, const FBRHandTarget& Left, float Ads, float Dt);

	/** Offscreen tests: first-person rendering off (scene captures). */
	void SetFirstPersonRendering(bool bOn);

	/** W2 BODY: world-space shadow twin of the arms (only when no full-body shadow caster exists). Set before InitArms. */
	bool bWorldShadowTwin = true;

	/** Camera-space palm frame of a hand after the last solve (X fingers, Z back). */
	FTransform GetSolvedPalm(bool bRight) const;

	/** Finger preset angles (deg) [finger][5] for a pose name and gun (per-gun overrides applied). False if unknown. */
	static bool GetPreset(FName Pose, FName GunId, float Out[5][5]);

	/**
	 * Round 3 — finger closure (fp_arms.gd _compute_closure port): for the home holds (right hand on the grip, left on the
	 * support / ADS support), curl each finger joint by joint until its palm-side surface (ray probes offset by the finger
	 * radius + the centre line) touches the gun's part meshes (complex traces against the viewmodel parts, collision
	 * enabled only for the duration of the search). Results are gun-relative, cached per pose, applied by Solve().
	 */
	void ComputeClosure(const FBRGunDef& Gun, class UBRViewmodelComponent* Vm);
	void ClearClosure() { ClosureR.Reset(); ClosureL.Reset(); }
	int32 GetClosureCount() const { return ClosureR.Num() + ClosureL.Num(); }

private:
	struct FBone
	{
		FName Name;
		int32 Index = INDEX_NONE;
		int32 Parent = INDEX_NONE;
		FTransform Bind;      // component space
		FTransform Local;     // bind relative to the parent bone
		FVector FlexAxis = FVector::ZeroVector;     // local (bone) space, + curls toward the palm
		FVector SpreadAxis = FVector::ZeroVector;   // local, + toward the thumb
	};
	struct FSide
	{
		FBone Upper, Lower, Twist, Hand;
		FBone Fingers[5][3];             // thumb, index, middle, ring, pinky x joints 01..03
		FVector ThumbInPlane = FVector::ZeroVector, ThumbPalmar = FVector::ZeroVector, ThumbRoll = FVector::ZeroVector;   // local to thumb_01
		FTransform PalmOff;              // palm frame relative to the hand bone (UE: Palm = PalmOff * Hand)
		FVector ForearmInPalm = FVector::ForwardVector;   // W2 BODY: bind-pose forearm direction in the palm frame (wrist-aware elbow)
		float UpperLen = 29.27f, LowerLen = 25.6f;
		float Ang[5][5] = {};            // current finger angles (deg)
		bool bAngInit = false;
		FTransform SolvedPalmCs;
	};
	bool InitSide(FSide& S, const TCHAR* Suffix, float Sgn);
	FBone MakeBone(const FString& Name) const;
	void SolveArm(FSide& S, const FVector& ShoulderCs, const FTransform& PalmCs, const FVector& PoleCs);
	void PoseFingers(FSide& S, const FTransform& HandCs, const FBRHandTarget& T, FName GunId, float Dt, bool bRight);
	void SetCs(const FBone& B, const FTransform& T);

	FSide R, L;
	bool bReady = false;
	struct FClosure { float A[5][5]; };
	TMap<FName, FClosure> ClosureR, ClosureL;   // key: pose (left ADS anchor: "<pose>_ads")
	/** W2 BODY: closed firing-hand fingers (component-space segments + radius) the support fingers wrap over (pistol). */
	TArray<FVector> ObstacleSegs;
	TArray<float> ObstacleRad;
	float CurAds = 0.0f;
	bool bHasAdsSupport = false;
	void FingerChain(const FSide& S, int32 F, const float* A, const FTransform& HandCs, FVector Pts[4], FVector Nrm[3]) const;
	bool FingerHits(const FSide& S, int32 F, const float* A, const FTransform& HandCs, int32 FromSeg, const TArray<class UPrimitiveComponent*>& Parts) const;
	void CloseHand(FSide& S, const FTransform& PalmCam, FName Pose, FName GunId, bool bSkipIndex, const TArray<class UPrimitiveComponent*>& AllParts, FClosure& Out, int32& OutHits);
	/** W2 BODY: signed gap (cm) between the palm surface and the gun along the palm normal (+ = floating, - = inside). */
	bool PalmGap(const FTransform& PalmCam, const TArray<class UPrimitiveComponent*>& Parts, float& OutGapCm) const;
	/** W2 BODY: index finger angles that put the distal finger pad on the trigger blade's face (trigger pose). */
	bool SolveTriggerFinger(const FTransform& PalmCam, const FBRGunDef& Gun, const class UBRViewmodelComponent* Vm, const TArray<class UPrimitiveComponent*>& Parts, float Out[5], float& OutErrCm);
	/** World-space shadow twin (owner-no-see poseable copy): the arms cast shadows onto the gun-less world. */
	UPROPERTY(Transient) TObjectPtr<class USkeletalMeshComponent> ShadowTwin;
};
