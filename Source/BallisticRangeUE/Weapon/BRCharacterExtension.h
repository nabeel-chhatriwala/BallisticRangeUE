// BRCharacterExtension.h — LEAD wave 7 (2026-11-28) contract: components on the player character (ABRWeaponCharacter)
// that take over input, hands or camera without editing the character: melee weapons (Melee/**, W7 MELEE), third-person
// camera (W7 TPS), more later. The character (OWNER: W6 ARMORY) creates the extension components listed in
// Config/BRData/body.json "extensions": ["BRMeleeComponent", "BRThirdPersonComponent", ...] by class name at BeginPlay,
// and offers them its input FIRST (highest GetPriority first). ADD-only.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "BRCharacterExtension.generated.h"

struct FKey;

UCLASS(Abstract)
class BALLISTICRANGEUE_API UBRCharacterExtension : public UActorComponent
{
	GENERATED_BODY()

public:
	/** Higher first. Melee 100, third person 50. */
	virtual int32 GetExtPriority() const { return 0; }

	/** Every key press / release (keyboard, mouse buttons, wheel) before the character handles it; true = consumed. */
	virtual bool HandleKey(const FKey& Key, bool bPressed) { return false; }
	/** Fire (LMB) / aim (RMB) before the gun; true = consumed: the gun neither fires nor aims. */
	virtual bool HandlePrimary(bool bPressed) { return false; }
	virtual bool HandleSecondary(bool bPressed) { return false; }
	/** Mouse look delta (as the character receives it, before sensitivity). May scale it in place; true = consumed
	 *  (the camera does not turn, e.g. while a directional swing is being aimed). */
	virtual bool HandleLook(FVector2D& Delta) { return false; }
	/** Movement input scale (0..1) the extension imposes (e.g. a heavy swing slows the walk). 1 = none. */
	virtual float GetMoveScale() const { return 1.0f; }

	/** True while this extension owns the hands: the character hides the gun viewmodel / arms, does not fire, reload or aim. */
	virtual bool OwnsHands() const { return false; }
	/** True while this extension owns the view (third person): the character keeps its first-person camera inactive and
	 *  skips first-person-only work (viewmodel, scope overlay unless the extension asks for it). */
	virtual bool OwnsCamera() const { return false; }

	/** W7 TPS (ADD-only, LEAD-approved): third-person shot origin. Fills the bore position and the world point the bullet must
	 *  pass through (the point under the crosshair) and returns true; the character then fires from the muzzle toward that point. */
	virtual bool GetShotOverride(FVector& OutMuzzleCm, FVector& OutTargetCm) const { return false; }
};
