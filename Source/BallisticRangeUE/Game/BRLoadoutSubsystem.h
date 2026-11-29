// BRLoadoutSubsystem.h — LEAD wave 6 gameplay contract. OWNER: ARMORY agent (implements BRLoadoutSubsystem.cpp, the gun /
// optic / ammo catalogue and applying it to ABRWeaponCharacter). The UI agent's loadout screen reads GetGuns and calls
// SetLoadout. Signatures below are the contract: ADD-only.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Game/BRGameTypes.h"
#include "BRLoadoutSubsystem.generated.h"

DECLARE_MULTICAST_DELEGATE(FBROnLoadoutChanged);

UCLASS()
class BALLISTICRANGEUE_API UBRLoadoutSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	static UBRLoadoutSubsystem* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	/** The gun catalogue (menu order). */
	const TArray<FBRGunInfo>& GetGuns() const;
	const FBRGunInfo* FindGun(FName Id) const;

	/** Current loadout (loaded from Saved/BRData/loadout.json at start, defaults = the four stock guns). */
	const FBRLoadout& GetLoadout() const;
	/** Validates (unknown ids -> defaults), stores, saves, applies to the local player now, broadcasts OnLoadoutChanged. */
	void SetLoadout(const FBRLoadout& Loadout);
	/** Applies the stored loadout to the local player character (slots, optic, ammo, zero). Called on spawn and by SetLoadout. */
	void ApplyToPlayer(UWorld* World);

	/** Slot of a gun in the current loadout (nullptr = not carried). */
	const FBRLoadoutSlot* SlotFor(FName GunId) const;

	FBROnLoadoutChanged OnLoadoutChanged;

private:
	/** ARMORY: builds Guns from Config/BRData/Guns, BRAmmo and the ballistics gun table; Validate drops unknown / repeated guns, optics, ammo, zeros. */
	void BuildCatalogue();
	FBRLoadout Validate(const FBRLoadout& In) const;
	void Save() const;
	TArray<FBRGunInfo> Guns;
	FBRLoadout Loadout;
};
