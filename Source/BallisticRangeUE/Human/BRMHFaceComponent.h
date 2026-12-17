// BRMHFaceComponent.h — LEAD wave 9 contract (2026-11-29). OWNER: W9 MHRIG. ADD-only for everyone else.
//
// A MetaHuman head on a BR human. The user asked for "near photo realistic facial expressions" and chose MetaHuman heads
// on the existing BR bodies (gore / slicing / ragdoll / clothing stay). Per variant, W9 MHGEN generates a FICTIONAL
// MetaHuman face (UE 5.8 MetaHuman Creator, scripted) and lists it in Config/BRData/Human/mh_faces.json. When a human's
// variant has an enabled entry there, this component:
//   - spawns the MetaHuman face skeletal mesh (+ hair / brows / lashes / beard) on the body. The BR skeleton uses the
//     MetaHuman body bone names (root, pelvis, spine_01..05, neck_01, neck_02, head), so the face follows the body's
//     animation and ragdoll by bone name;
//   - hides the old MakeHuman head section (the component stays: GORE / BLOOD logic still reference it);
//   - evaluates the MetaHuman face rig (RigLogic) from controls fed by W9 MHEXPR (through SetARKit / SetControl);
//   - owns the dynamic material instances of the face so that MHEXPR / MHGORE can set parameters.
// When inactive (no entry, disabled, assets missing) everything below is a no-op and the old head stays.
//
// Writers: MHEXPR (expressions, gaze, blinks, lip sync, skin state), MHGORE (blood, wounds, sever, cranial damage).
// Material parameter names shared between MHGORE (implements them in its materials) and MHEXPR (drives them):
//   skin:  BR_Pallor 0..1 (blood loss / shock), BR_Cyanosis 0..1, BR_Flush 0..1 (exertion, anger, screaming),
//          BR_Sweat 0..1 (fear sweat: wetter, glossier skin), BR_TearL / BR_TearR 0..1 (tear tracks + wet lower lid)
//   eyes:  the MetaHuman eye material's own pupil-size parameter (MHEXPR finds its name), BR_EyeRed 0..1 (crying)
#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "BRMHFaceComponent.generated.h"

class USkeletalMeshComponent;
class UPrimitiveComponent;
class UMaterialInstanceDynamic;
class ABRHumanTarget;
class UBRFaceComponent;
class UBRHumanBrainComponent;
class UBRMHFaceAnimInstance;

/** Material groups on a MetaHuman head. */
UENUM()
enum class EBRMHMat : uint8
{
	Skin,     // face skin (and the neck)
	Eyes,     // eyeballs (+ eye occlusion / tear line / eye shell where present)
	Mouth,    // teeth, tongue, saliva
	Hair,     // scalp hair, brows, lashes, beard, fuzz
	All
};

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRMHFaceComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UBRMHFaceComponent();

	/** Convert the configured package, Blueprint object or generated class to the class used by the face. */
	static FString PostProcessClassPath(const FString& Path);

	/** True once this human wears a MetaHuman head (assets loaded and attached). */
	bool IsActive() const { return bActive; }
	/** The MetaHuman face skeletal mesh (null when inactive). */
	USkeletalMeshComponent* GetFaceMesh() const { return FaceMesh.Get(); }
	/** The old MakeHuman head section this face replaces (hidden while active). */
	USkeletalMeshComponent* GetReplacedHead() const { return OldHead.Get(); }
	/** Hair / brow / lash / beard components attached to the face. */
	virtual void GetHairComponents(TArray<UPrimitiveComponent*>& Out) const;

	// ── driving (MHEXPR writes; MHRIG implements) ───────────────────────────────────────────────────────────────────
	/** ARKit-52 unit by its ARKit name ("jawOpen", "browInnerUp" ... = BRFace::Names() 0..51), 0..1; mapped to rig
	 *  controls through the MetaHuman ARKit mapping. Holds until changed. */
	virtual void SetARKit(FName Unit, float Weight);
	/** Direct MetaHuman rig control curve ("CTRL_expressions_browRaiseInL" ...), added to the ARKit-derived value
	 *  (result clamped to the control's range). Holds until changed; Value 0 removes it. */
	virtual void SetControl(FName Curve, float Value);
	/** Clears every direct control (ARKit inputs stay). */
	virtual void ClearControls();
	/** Last evaluated value of a rig control (ARKit-derived + direct), 0 if unknown. */
	virtual float GetControl(FName Curve) const;

	// ── look (MHGORE implements the parameters; MHEXPR / MHGORE set them) ─────────────────────────────────────────
	virtual void SetMaterialScalar(EBRMHMat Group, FName Param, float Value);
	virtual void SetMaterialVector(EBRMHMat Group, FName Param, const FLinearColor& Value);
	/** The dynamic material instances of a group (e.g. BLOOD binds its mask render targets on them). */
	virtual void GetMaterials(EBRMHMat Group, TArray<UMaterialInstanceDynamic*>& Out) const;

	/** Hide / show the whole MetaHuman head (face + hair): GORE cranial destruction and decapitation. */
	virtual void SetHeadHidden(bool bHidden);
	bool IsHeadHidden() const { return bHeadHidden; }

	virtual FString Describe() const;


	// ── W9 MHRIG additions (ADD-only for everyone else) ───────────────────────────────────────────────────────────
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Last ARKit input of a unit (0 if unknown). */
	float GetARKit(FName Unit) const;
	/** Clears every ARKit input (direct controls stay). */
	void ClearARKit();
	/** BRIDGE (until MHEXPR drives this component): each update reads UBRFaceComponent::GetMorphWeight for the 52 ARKit
	 *  units + the 15 visemes (as ARKit combos, mh_face.json "bridge.visemes") and BRFace's eye gaze. It switches itself
	 *  OFF for good on the first SetARKit / SetControl / SetGazeWorld from anyone else (log line "bridge off"); this
	 *  call turns it on or off explicitly. */
	void SetBridgeEnabled(bool bOn);
	bool IsBridgeEnabled() const { return bBridge; }
	/** Eyes fixate a world point (per-eye vergence from the MetaHuman eye joints, calibrated eye controls,
	 *  mh_face.json "gaze"); ZeroVector releases the eyes to the ARKit eyeLook* inputs. */
	void SetGazeWorld(const FVector& WorldPoint);
	/** Current per-eye gaze (deg, X = yaw + toward the person's left, Y = pitch + up) that the eye controls encode. */
	void GetEyeGazeDeg(FVector2D& OutLeft, FVector2D& OutRight) const { OutLeft = GazeL; OutRight = GazeR; }
	/** World positions of the MetaHuman eye joints now (false when inactive). */
	bool GetEyeWorld(FVector& OutL, FVector& OutR) const;
	/** Runtime A/B (br.mh.Enable): false hides the MetaHuman head and restores the old head; true re-activates. */
	void SetMHEnabled(bool bOn);
	/** Every rig control curve this component writes (ARKit mapping universe + direct controls). */
	void GetControlNames(TArray<FName>& Out) const;
	/** Names of the 52 ARKit units (BRFace::Names() 0..51 order). */
	static const TArray<FName>& ARKitNames();
	/** Game-thread cost of all MetaHuman face components (updates, seconds) and how many are active. */
	static void GetCostStats(int64& OutUpdates, double& OutSeconds, int32& OutActive);
	static void ResetCostStats();
	/** Material slot names of a group (debug / MHGORE). */
	void GetMaterialSlots(EBRMHMat Group, TArray<FName>& Out) const;
	/** The face's distance to the camera at the last update (m) and the LOD it was forced to (-1 = auto). */
	float GetLastDistM() const { return LastDistM; }
	int32 GetForcedLOD() const { return CurLod; }
	/** Batch SetControl (same semantics per element; 0 removes). */
	void SetControls(TConstArrayView<FName> Curves, TConstArrayView<float> Values);
	/** Face reference component space -> body reference component space (translation only today: the alignment of a
	 *  face that was not built on this body, e.g. the archetype _test face). v_bodyRef = AlignCS.TransformPosition(v_faceRef). */
	const FTransform& GetAlignCS() const { return AlignCS; }
	/** GORE decapitation: the face follows another mesh (the severed head part) from now on: same alignment, re-attached
	 *  to NewSource (its reference skeleton must carry the shared bone names), shown again if the neck sever hid it. */
	bool SetPoseSource(USkeletalMeshComponent* NewSource);
	/** br.mh.Curves: log the face's evaluated curves (attr / material / morph) at the start of its next update. */
	void RequestCurveDump(const FString& Filter) { bDumpCurves = true; DumpFilter = Filter; SetComponentTickInterval(0.f); }
	/** Where an eye (0 left, 1 right) actually points now, from its joint (deg in the head reference frame: X yaw + toward
	 *  the person's left, Y pitch + up). */
	FVector2D MeasureEyeDeg(int32 Eye) const;
	/** Angle (deg) between where each eye points and the direction to the gaze point (X left, Y right); -1 if no gaze point. */
	FVector2D GetGazeErrorDeg() const;
	/** Eye-control calibration (br.mh.EyeCal): measured deg per unit of each eye control (yaw, pitch). */
	FString CalibrateEyes();

	DECLARE_MULTICAST_DELEGATE_OneParam(FOnMHFaceReady, UBRMHFaceComponent*);
	/** Fires once when the face is attached and active (BLOOD / GORE / FACE bind here; check IsActive() for late binders). */
	FOnMHFaceReady OnReady;

protected:
	// ── W9 MHRIG state ─────────────────────────────────────────────────────────────────────────────────────────────
	bool TryActivate();
	void DeactivateMH(bool bRestoreOldHead);
	void HideOldHead(bool bHide);
	void SetupMaterials();
	void SetupHair();
	void UpdateLodAndRate(float DistM, bool bRendered);
	void RunBridge();
	void SolveGaze();
	void PushControls();
	void LinkLate();
	UBRMHFaceAnimInstance* GetFaceAnim() const;
	void MarkExternal(const TCHAR* Who);

	TWeakObjectPtr<ABRHumanTarget> Human;
	TWeakObjectPtr<UBRFaceComponent> BRFace;
	TWeakObjectPtr<UBRHumanBrainComponent> Brain;
	UPROPERTY(Transient) TObjectPtr<USkeletalMeshComponent> FaceMeshRef;
	UPROPERTY(Transient) TArray<TObjectPtr<UPrimitiveComponent>> HairComps;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> Mids;
	TArray<uint8> MidGroup;                 // EBRMHMat per Mids entry
	TArray<FName> MidSlot;
	TArray<int32> HairCardsLod;             // per HairComps entry: groom LOD to force beyond the strands range (-1: none)
	TArray<uint8> HairIsCards;              // 1 = a separate cards mesh (shown beyond the strands range)
	FName VariantId;
	FString EntryKey;                       // "<variant>" or "_test"
	bool bTried = false;
	bool bFailedLogged = false;
	bool bBridge = true;
	bool bExternal = false;                 // someone else drove the API: bridge off
	bool bMHEnabled = true;
	bool bCounted = false;
	bool bEvalOn = true;
	bool bLateLinked = false;
	bool bOldHeadHidden = false;
	TArray<FIntVector> OldHiddenSections;   // (material index, section index, LOD) hidden by "sections" mode (old hair kept)
	TArray<FString> OldKeepSlots;           // old head slots kept visible (hair until the face has grooms)
	struct FOldHeadFlags { bool bMain = true, bDepth = true, bShadow = true, bRT = true, bDF = true, bIndirect = true; };
	FOldHeadFlags OldFlags;
	FTransform AlignCS = FTransform::Identity;
	FVector AlignT = FVector::ZeroVector;
	FVector EyeRefL = FVector::ZeroVector, EyeRefR = FVector::ZeroVector;   // MetaHuman eye joints, body ref component space
	int32 EyeBoneL = INDEX_NONE, EyeBoneR = INDEX_NONE, HeadBoneFace = INDEX_NONE;

	// driving state: ARKit inputs (52), derived control values (global control list) + direct controls
	TArray<float> ARKitIn;
	TArray<float> Derived;
	TArray<float> Final;
	TMap<FName, float> Direct;
	TArray<FName> OutNames;
	TArray<float> OutValues;
	bool bNamesDirty = true;
	bool bGazeOn = false;
	bool bGazeFromBridge = false;
	FVector GazePoint = FVector::ZeroVector;
	FVector LookOverride = FVector::ZeroVector;
	FVector2D GazeL = FVector2D::ZeroVector, GazeR = FVector2D::ZeroVector;
	float LastDistM = 0.f;
	int32 CurLod = -1;
	int32 HairMode = -1;                    // 0 strands, 1 cards, 2 hidden
	double LastUpdate = -1.0;
	FDelegateHandle SeverHandle;
	bool bDumpCurves = false;
	bool bSeverPending = false;
	bool bRetargeted = false;
	FString DumpFilter;

	bool bActive = false;
	bool bHeadHidden = false;
	TWeakObjectPtr<USkeletalMeshComponent> FaceMesh;
	TWeakObjectPtr<USkeletalMeshComponent> OldHead;
};
