// BRHostileComponent.h — LEAD wave 13 CAMPAIGN contract. OWNER: W13 HOSTILE (implements Human/BRHostile*.cpp).
//
// An ABRHumanTarget becomes a mission participant with a role: armed hostile / suspect / friendly agent / VIP / civilian
// holding a prop. The component:
//   - attaches what the person holds (a pistol / rifle / scoped rifle assembled from the existing gun assets, or a phone,
//     long-lens camera, radio, wallet, tool) to the hand bone, with matching hand / arm poses (UBRHumanAnimInstance pose
//     layer: claim BRHumanAnim.* edits on the board, tagged // W13 HOSTILE);
//   - runs the threat state machine with research-calibrated, difficulty-scaled timings (Config/BRData/Campaign/hostile.json):
//     Concealed / LowReady -> Telegraph (pre-attack cues: hand to the waistband, bladed stance, target glancing, scanning)
//     -> Drawing -> Aiming -> Firing (intervals) ; StandingDown -> Surrendered (weapon dropped: a physics prop on the
//     ground) / Disarmed ; Down (incapacitated / unconscious / dead from WOUND's vitals);
//   - records the state timeline so CORE can judge every player shot by the state AT THE TRIGGER PULL;
//   - fires at its target (player pawn by default, or the VIP / an agent): muzzle flash, report (gun sounds of the
//     existing guns, distance-delayed), supersonic crack / near-miss dust next to the player, hit roll from distance,
//     weapon, difficulty, the player's stance / cover (line-of-sight trace from the muzzle) -> UBRPlayerAgentComponent::
//     ApplyHit; a hit on a non-player target makes that person collapse WITHOUT a wound (no gore), and is broadcast;
//   - takes the brain over while armed (an armed attacker does not plead / flee; a suspect may stand down when aimed at /
//     commanded, by its "standdown" chance), and gives it scripted movement (MoveTo) through the brain's own mover.
// Every shot broadcasts UBRCampaignSubsystem::OnHostileShot. Spec JSON: SCHEMA.md "arm" block.
// Console (HOSTILE): br.hostile.Spawn <spawnId> role=hostile weapon=pistol dist=8 [bearing=0] [behaviour=attack],
//   br.hostile.Threat <i|all>, br.hostile.Surrender <i>, br.hostile.List, br.hostile.Cmd drop|hands|down, br.player.God 0|1.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Campaign/BRCampaignTypes.h"
#include "BRHostileComponent.generated.h"

class ABRHumanTarget;
class FJsonObject;

enum class EBRThreatState : uint8
{
	Unarmed,        // civilian / VIP (may hold a prop)
	Concealed,      // armed, weapon hidden (waistband, jacket)
	LowReady,       // weapon visible, pointed at the ground (agents, suspects, slung rifles)
	Telegraph,      // pre-attack cues before the draw (NOT yet a deadly-force threat)
	Drawing,        // weapon coming out / up toward a target (threat)
	Aiming,         // weapon on a target (threat)
	Firing,         // has fired, keeps firing at intervals (threat)
	StandingDown,   // lowering / dropping the weapon after a command or by choice
	Surrendered,    // weapon dropped, hands up (NOT a threat; shooting now is unjustified)
	Disarmed,       // weapon gone (dropped / shot out of the hands) without surrender
	Down,           // incapacitated / unconscious / dead
};

UCLASS(ClassGroup = (BR), meta = (BlueprintSpawnableComponent))
class BALLISTICRANGEUE_API UBRHostileComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UBRHostileComponent();

	/** Creates (or finds) the component on H, configures it from the mission actor's "arm" JSON (null = role defaults:
	 *  unarmed civilian / VIP), Role and Difficulty (0 Recruit, 1 Agent, 2 Veteran). */
	static UBRHostileComponent* Arm(ABRHumanTarget* H, const TSharedPtr<FJsonObject>& Spec, EBRCampaignRole Role, int32 Difficulty);
	static UBRHostileComponent* Find(const AActor* A);

	EBRCampaignRole GetRole() const { return Role; }
	EBRThreatState GetThreatState() const { return ThreatState; }
	/** The state at a past world time (the timeline keeps the whole mission). */
	EBRThreatState GetThreatStateAt(double WorldTimeS) const;
	/** Drawing / Aiming / Firing. */
	static bool IsThreatState(EBRThreatState S) { return S == EBRThreatState::Drawing || S == EBRThreatState::Aiming || S == EBRThreatState::Firing; }
	bool IsThreat() const { return IsThreatState(ThreatState); }
	bool WasThreatAt(double WorldTimeS) const { return IsThreatState(GetThreatStateAt(WorldTimeS)); }
	/** World time the weapon was first presented (Drawing entered); -1 = never. */
	double GetThreatStartTime() const { return ThreatStartT; }
	int32 GetShotsFired() const { return ShotsFired; }
	/** Down, Surrendered or Disarmed. */
	bool IsNeutralized() const;
	bool IsDown() const { return ThreatState == EBRThreatState::Down; }
	bool HasSurrendered() const { return ThreatState == EBRThreatState::Surrendered; }
	/** What the person holds: "pistol" | "rifle" | "sniper" | "phone" | "camera_long" | "radio" | "wallet" | "tool" | "none". */
	FName GetHeld() const { return Held; }

	// ── script control (CORE actions) ────────────────────────────────────────────────────────────────────────────────
	/** Starts the attack now (Telegraph -> Drawing -> Aiming -> Firing) for "trigger": "manual" specs. */
	void StartThreat();
	/** Whom it attacks / aims at. Default: the player pawn. */
	void SetTarget(AActor* NewTarget);
	/** Freezes the behaviour (no state changes, no firing) / resumes it. */
	void Hold(bool bHold);
	/** Scripted stand-down: lowers and drops the weapon, hands up. */
	void Surrender();
	/** Scripted movement through the brain's mover (walk ~1.4 m/s, run ~3.5 m/s). */
	void MoveTo(const FVector& WorldCm, float SpeedMs);
	bool IsMoving() const;
	/** Changes what the person holds (attaches / detaches the prop). */
	void SetHeld(FName What);

	// ── verbal commands ──────────────────────────────────────────────────────────────────────────────────────────────
	/** The player (or a script) shouted Command ("drop" | "hands" | "down") from FromWorld. Suspects roll their stand-down
	 *  chance; civilians get down / show their hands; attackers past Telegraph ignore it. */
	void HearCommand(const FVector& FromWorld, FName Command);
	/** HearCommand on every component within RadiusM that can hear FromWorld (line of sight not required). */
	static void BroadcastCommand(UWorld* W, const FVector& FromWorld, FName Command, float RadiusM);

	FString Describe() const;

	// HOSTILE: private state below (ADD freely).
protected:
	EBRCampaignRole Role = EBRCampaignRole::None;
	EBRThreatState ThreatState = EBRThreatState::Unarmed;
	double ThreatStartT = -1.0;
	int32 ShotsFired = 0;
	FName Held;
	struct FStateKey { double T; EBRThreatState S; };
	TArray<FStateKey> Timeline;

	// ── W13 HOSTILE implementation (Human/BRHostile*.cpp, internal types in Human/BRHostileTypes.h; ADD) ──
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	/** Moves the state machine and stamps the timeline (UWorld::GetTimeSeconds of the frame it becomes visible). */
	void SetThreatState(EBRThreatState S, const TCHAR* Why);
	TSharedPtr<struct FBRHostileImpl> Impl;
	friend struct FBRHostileImpl;
};
