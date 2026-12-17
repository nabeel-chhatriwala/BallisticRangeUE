// BRPlayerAgentComponent.h — LEAD wave 13 CAMPAIGN contract. OWNER: W13 HOSTILE (implements BRPlayerAgentComponent.cpp).
//
// The player as a protective agent: health with a soft armour vest (torso hits mostly stopped, limbs / head not), incoming
// fire (hits, near-miss suppression), "agent down" at 0, and VERBAL COMMANDS: Middle mouse or Y shouts a command
// ("Protective Service! Drop the weapon!"); pressing again within 2 s cycles drop -> hands -> down. The shout plays the
// player's voice line (VOICE: dialogue ids player_cmd_drop_*, player_cmd_hands_*, player_cmd_down_*) and calls
// UBRHostileComponent::BroadcastCommand (radius 40 m, the voice carries).
// A UBRCharacterExtension: ABRWeaponCharacter creates it from Config/BRData/body.json "extensions" ("BRPlayerAgentComponent").
// Damage is only applied while combat is enabled (CORE enables it for missions with armed people). Every hit broadcasts
// UBRCampaignSubsystem::OnPlayerHit. ADD-only.
#pragma once

#include "CoreMinimal.h"
#include "Weapon/BRCharacterExtension.h"
#include "Campaign/BRCampaignTypes.h"
#include "BRPlayerAgentComponent.generated.h"

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRPlayerAgentComponent : public UBRCharacterExtension
{
	GENERATED_BODY()

public:
	UBRPlayerAgentComponent();

	/** The local player's component (null outside play). */
	static UBRPlayerAgentComponent* Get(const UObject* WorldContext);

	/** CORE: on for missions with armed people (damage applies), off otherwise (and at mission end). */
	void SetCombatEnabled(bool bOn);
	bool IsCombatEnabled() const { return bCombat; }
	/** Full health (MaxHealth from hostile.json by difficulty when <= 0). */
	void ResetVitals(float MaxHealth = -1.0f);

	float GetHealth() const { return Health; }
	float GetMaxHealth() const { return MaxHealth; }
	float GetHealth01() const { return MaxHealth > 0.f ? Health / MaxHealth : 0.f; }
	bool IsDown() const { return Health <= 0.f; }

	/** A hostile's round reached the player (HOSTILE's fire model decided it hit): zone from the aim point / stance, vest. */
	void ApplyHit(const FVector& FromWorld, float BaseDamage, FName Weapon);
	/** A round passed close (PassPoint = closest point of the path to the eye): crack sound, suppression. */
	void AddNearMiss(const FVector& FromWorld, const FVector& PassPoint, FName Weapon);

	/** UI: seconds since the last hit (large = none), where it came from, suppression 0..1 (vignette / blur). */
	float GetLastHitAge() const;
	FVector GetLastHitFrom() const { return LastHitFrom; }
	float GetSuppression01() const { return Suppression; }

	/** Shouts Command ("drop" | "hands" | "down"); plays the player line, broadcasts to the people around. */
	void IssueCommand(FName Command);
	double GetLastCommandTime() const { return LastCmdT; }
	FName GetLastCommand() const { return LastCmd; }
	/** LEAD 18:45 (MISSIONS-B request): how far the command carries, in metres (default 40 = the voice; missions with the
	 *  tower loudhailer / PA set more through mission JSON "commandRadius"; CORE sets it at mission start, resets at the end).
	 *  HOSTILE: IssueCommand must use GetCommandRadius() for BroadcastCommand. */
	void SetCommandRadius(float M) { CommandRadiusM = M > 0.f ? M : 40.f; }
	float GetCommandRadius() const { return CommandRadiusM; }

	// UBRCharacterExtension
	virtual int32 GetExtPriority() const override { return 10; }
	virtual bool HandleKey(const FKey& Key, bool bPressed) override;

	// HOSTILE: private state below (ADD freely).
protected:
	bool bCombat = false;
	float Health = 100.f;
	float MaxHealth = 100.f;
	double LastHitT = -1.0e9;
	FVector LastHitFrom = FVector::ZeroVector;
	float Suppression = 0.f;
	double LastCmdT = -1.0e9;
	FName LastCmd;
	float CommandRadiusM = 40.f;

	// ── W13 HOSTILE implementation (Campaign/BRPlayerAgentComponent.cpp; ADD) ──
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	/** Middle mouse / Y pressed: the next command of the cycle (drop -> hands -> down within commandRepeatS). */
	void OnCommandKey();
	/** Commands only where someone can hear them (a mission running, or mission people in the world). */
	bool CommandsAllowed() const;
	bool bKeysBound = false;
	uint64 LastKeyFrame = 0;
	int32 CmdVariant = 0;
	int32 Difficulty = 1;
};
