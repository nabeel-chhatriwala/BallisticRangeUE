// BRBody.h — W2 BODY: the player's full body as a first-person WORLD-SPACE REPRESENTATION (UE 5.6+ first-person
// rendering): invisible in the player's own view (bOwnerNoSee, forced by the engine), drawn only into the dedicated
// first-person VSM clipmap of the sun, which is sampled by world pixels only (never by the first-person gun / arms). So the
// player casts a whole-body shadow (head, torso, legs, arms and a third-person gun) onto the ground / bench / walls, and
// other views (debug cameras) see the body.
//
// Mesh: the engine template mannequin (/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple), scaled so its eyes sit at the
// camera. Animation is native C++ (UBRBodyAnimInstance + proxy Evaluate, runs on the anim worker threads, no AnimBP):
//   1. locomotion: idle / 8-way walk / 8-way jog of the gun's set (rifle | pistol), blended by speed + direction with one
//      shared stride phase;
//   2. aim: pitch spread over spine_01..05 / neck / head;
//   3. eye match: the pelvis shifts so the head's eye point is ON the camera (crouch = the pelvis drops with the camera)
//      and two-bone leg IK keeps the feet where the animation planted them;
//   4. hands: two-bone arm IK to palm frames on the third-person gun (the viewmodel's hand choreography re-targeted from the
//      first-person gun onto the body's gun: grip, support, reload, bolt work).
// The third-person gun itself is the viewmodel's world-space twin set (UBRViewmodelComponent::SetThirdPersonGun).
#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "BRBody.generated.h"

class UAnimSequence;
struct FBRGunDef;

/** Game thread -> animation evaluation. Component space of the body mesh (unscaled mesh units = cm). */
struct FBRBodyPoseIn
{
	struct FSample
	{
		const UAnimSequence* Seq = nullptr;
		float Time = 0.0f;
		float Weight = 0.0f;
	};
	FSample Samples[6];
	int32 NumSamples = 0;
	bool bProcedural = false;          // aim / eye match / hand IK layer
	float AimPitchDeg = 0.0f;          // + = up
	FVector FwdCs = FVector(0, 1, 0), UpCs = FVector(0, 0, 1), RightCs = FVector(-1, 0, 0);
	bool bMatchEye = false;
	FVector EyeTargetCs = FVector::ZeroVector;
	float MaxShiftCm = 30.0f;
	float SpineShare = 0.5f;           // share of the aim pitch taken by spine_01..05 (rest: neck + head)
	float EyeFwdCm = 9.0f, EyeUpCm = 9.0f;   // eye point from the head bone (reference pose, component axes)
	float PalmDepthCm = 2.6f;
	bool bHandR = false, bHandL = false;
	FTransform PalmR = FTransform::Identity, PalmL = FTransform::Identity;   // X fingers, Z back of the hand
	FVector PoleR = FVector::ZeroVector, PoleL = FVector::ZeroVector;     // elbow hints (component directions)
	float HandBlend = 1.0f;            // 0 = animation hands, 1 = IK on the gun
};

struct FBRBodyAnimProxy : public FAnimInstanceProxy
{
	FBRBodyAnimProxy() {}
	FBRBodyAnimProxy(UAnimInstance* In) : FAnimInstanceProxy(In) {}
	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override;
	virtual bool Evaluate(FPoseContext& Output) override;

	FBRBodyPoseIn In;

private:
	bool CacheBodyBones(const FBoneContainer& Bc);
	uint16 CachedSerial = 0xFFFF;
	const void* CachedAsset = nullptr;
	bool bBonesOk = false;
	// compact pose indices (-1 = missing)
	int32 Pelvis = -1, Head = -1;
	TArray<int32> Spine;               // spine_01..05, neck_01, neck_02, head
	TArray<float> SpineW;
	int32 Arm[2][4] = {{-1, -1, -1, -1}, {-1, -1, -1, -1}};   // [r,l] clavicle, upperarm, lowerarm, hand
	int32 Leg[2][3] = {{-1, -1, -1}, {-1, -1, -1}};           // [r,l] thigh, calf, foot
	FTransform PalmOff[2];             // palm frame relative to the hand bone
	FVector EyeInHead = FVector::ZeroVector;
	TArray<int32> Parent;              // compact parent index per bone
	TArray<FTransform> Local, Cs;      // scratch
};

UCLASS(Transient, NotBlueprintable)
class BALLISTICRANGEUE_API UBRBodyAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	FBRBodyPoseIn PoseIn;   // written by UBRBodyComponent::UpdateBody on the game thread

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override { return new FBRBodyAnimProxy(this); }
};

UCLASS(ClassGroup = (BallisticRange))
class BALLISTICRANGEUE_API UBRBodyComponent : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	UBRBodyComponent();

	/** Loads the mannequin + locomotion sets, scales the mesh so its eye sits at EyeHeightCm above the feet. */
	bool InitBody(float EyeHeightCm, float CapsuleHalfHeightCm);
	bool IsReady() const { return bReady; }

	struct FInputs
	{
		float Dt = 0.0f;
		const FBRGunDef* Gun = nullptr;
		FTransform CameraWorld = FTransform::Identity;   // the eye
		FVector VelocityWorld = FVector::ZeroVector;     // cm/s
		bool bOnFloor = true;
		bool bSprint = false;
		bool bCrouch = false;
		float Ads = 0.0f;
		float AimPitchDeg = 0.0f;
		bool bHandR = false, bHandL = false;
		FTransform PalmRWorld = FTransform::Identity, PalmLWorld = FTransform::Identity;
	};
	void UpdateBody(const FInputs& In);

	/** Eye point of the posed body (world), for debug / alignment checks. */
	FVector GetEyeWorld() const;

	// ── W7 TPS (UBRThirdPersonComponent) ──
	/** True: the body is a normal world mesh seen by its owner (third-person camera); false: the first-person world-space
	 *  representation (invisible to the owner, only casts the shadow). */
	void SetThirdPerson(bool bOn);
	bool IsThirdPerson() const { return bThird; }
	/** Third person: the body's gun was rotated by WorldQ about PivotWorld (aim at the crosshair point): the hand targets follow. */
	void SetGunCorrection(const FQuat& WorldQ, const FVector& PivotWorld) { GunCorrQ = WorldQ; GunCorrPivot = PivotWorld; }
	/** Third person: the eye-match pelvis shift (cm) allowed horizontally / its vertical share. */
	float TpsMaxShiftCm = 8.0f;
	/** Third person, two-handed melee: both palms (world, X fingers, Z back) come from the weapon (UBRMeleeComponent::GetGripWorld) instead of the gun. */
	void SetHandOverride(bool bOn, const FTransform& PalmR, const FTransform& PalmL) { bHandOv = bOn; HandOvR = PalmR; HandOvL = PalmL; }

	/** Per-gun-set animations (rifle | pistol). */
	struct FSet
	{
		UAnimSequence* Idle = nullptr;
		UAnimSequence* Walk[8] = {};
		UAnimSequence* Jog[8] = {};
		bool IsValid() const { return Idle != nullptr; }
	};

private:
	bool LoadSet(const FString& Name, FSet& Out);
	UPROPERTY(Transient) TArray<TObjectPtr<UAnimSequence>> Keep;   // keeps the sequences alive
	TMap<FName, FSet> Sets;
	bool bReady = false;
	float Phase = 0.0f;       // shared stride phase (0..1)
	float IdleT = 0.0f;
	float SmoothSpeed = 0.0f;
	FVector2D SmoothDir = FVector2D(1.0f, 0.0f);
	float HandBlend = 0.0f;
	FVector EyeInHeadRef = FVector::ZeroVector;
	bool bThird = false;
	bool bHandOv = false;
	FTransform HandOvR = FTransform::Identity, HandOvL = FTransform::Identity;
	FQuat GunCorrQ = FQuat::Identity;
	FVector GunCorrPivot = FVector::ZeroVector;
};
