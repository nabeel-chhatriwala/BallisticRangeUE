// BRPlayerAgentComponent.cpp — W13 HOSTILE: the player as a protective agent (Campaign/BRPlayerAgentComponent.h, LEAD's contract).
//  - Vitals: health by difficulty (hostile.json player.maxHealth), a soft armour vest (NIJ IIIA class: pistol rounds on the
//    panels are stopped = blunt trauma only; rifle rounds go through), zones from the traced impact on the stance-aware body
//    model of the fire model (head / unprotected neck, sides, belt line / vest panels / limbs), damage only while combat is on
//    (CORE: missions with armed people), br.player.God 1 = no damage. Every hit broadcasts UBRCampaignSubsystem::OnPlayerHit.
//  - Near misses: supersonic crack at the pass point, suppression (UI: vignette / blur), decaying.
//  - Verbal commands: Middle mouse or Y; pressing again within commandRepeatS cycles drop -> hands -> down. The shout plays the
//    player's line player_cmd_<cmd>_<1|2> (UBRCampaignDialogue, "player" channel: at once, never behind the radio queue) and
//    reaches every mission person within CommandRadiusM (UBRHostileComponent::BroadcastCommand). Commands only exist where
//    someone can hear them (a mission running, or mission people spawned): in Free Range the keys stay free.
#include "Campaign/BRPlayerAgentComponent.h"

#include "Human/BRHostileTypes.h"
#include "Campaign/BRCampaignDialogue.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "UI/BRGameFlowSubsystem.h"
#include "Weapon/BRFxSubsystem.h"
#include "Components/InputComponent.h"
#include "Engine/World.h"
#include "Framework/Commands/InputChord.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"

namespace BRPlayerAgentLocal
{
	TAutoConsoleVariable<int32> CVarGod(TEXT("br.player.God"), 0, TEXT("W13 HOSTILE: 1 = hostile rounds do no damage to the player (hits, near misses and events still happen)"));
	TAutoConsoleVariable<int32> CVarKeys(TEXT("br.player.CmdKeys"), 1, TEXT("W13 HOSTILE: 1 = Middle mouse / Y issue verbal commands while mission people are around; 0 = off"));
	bool GHasImpact = false;
	FVector GImpact = FVector::ZeroVector;
	FName GZone;
}

void BRPlayerAgent::SetNextImpact(const FVector& ImpactWorld, FName Zone)
{
	BRPlayerAgentLocal::GHasImpact = true;
	BRPlayerAgentLocal::GImpact = ImpactWorld;
	BRPlayerAgentLocal::GZone = Zone;
}

bool BRPlayerAgent::IsGod()
{
	return BRPlayerAgentLocal::CVarGod.GetValueOnGameThread() != 0;
}

UBRPlayerAgentComponent::UBRPlayerAgentComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

UBRPlayerAgentComponent* UBRPlayerAgentComponent::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	const APawn* P = PC ? PC->GetPawn() : nullptr;
	return P ? P->FindComponentByClass<UBRPlayerAgentComponent>() : nullptr;
}

void UBRPlayerAgentComponent::BeginPlay()
{
	Super::BeginPlay();
	ResetVitals();

}

void UBRPlayerAgentComponent::SetCombatEnabled(bool bOn)
{
	if (bOn && !bCombat)
	{
		ResetVitals();
	}
	bCombat = bOn;
	UE_LOG(LogBRHostile, Log, TEXT("BRPLAYER combat %s (health %.0f/%.0f)"), bOn ? TEXT("on") : TEXT("off"), Health, MaxHealth);
}

void UBRPlayerAgentComponent::ResetVitals(float InMax)
{
	const FBRHostileCfg& Cf = BRHostileCfg();
	if (const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(this))
	{
		Difficulty = FMath::Clamp(static_cast<int32>(Cs->GetDifficulty()), 0, 2);
	}
	MaxHealth = InMax > 0.f ? InMax : Cf.MaxHealth[Difficulty];
	Health = MaxHealth;
	LastHitT = -1.0e9;
	Suppression = 0.f;
	LastHitFrom = FVector::ZeroVector;
}

void UBRPlayerAgentComponent::ApplyHit(const FVector& FromWorld, float BaseDamage, FName Weapon)
{
	using namespace BRPlayerAgentLocal;
	UWorld* W = GetWorld();
	const FBRHostileCfg& Cf = BRHostileCfg();
	const bool bHadImpact = GHasImpact;
	FName Zone = GZone;
	GHasImpact = false;
	if (!W)
	{
		return;
	}
	if (!bCombat)
	{
		UE_LOG(LogBRHostile, Log, TEXT("BRPLAYER hit by %s ignored (combat off)"), *Weapon.ToString());
		return;
	}
	if (IsDown())
	{
		return;
	}
	FRandomStream Rng(static_cast<int32>(FPlatformTime::Cycles()));
	if (!bHadImpact || Zone.IsNone())
	{
		// no traced point: a zone by the area the stance presents (design: torso panels 55 %, unprotected 15 %, limbs 25 %, head 5 %)
		const float R = Rng.FRand();
		Zone = R < 0.05f ? FName(TEXT("head")) : (R < 0.30f ? FName(TEXT("limb")) : (R < 0.45f ? FName(TEXT("unprotected")) : FName(TEXT("vest"))));
	}
	else if (Zone == TEXT("vest") && Rng.FRand() > Cf.VestCover / 0.82f * 0.97f)
	{
		Zone = TEXT("unprotected");   // a gap between the panels (rare: the traced box is the panel area already)
	}
	const FBRHostileCfg::FWeapon* Wp = Cf.Weapon(Weapon);
	float Dmg = 0.f;
	if (Wp)
	{
		Dmg = Zone == TEXT("head") ? Wp->DmgHead : (Zone == TEXT("vest") ? Wp->DmgVest : (Zone == TEXT("limb") ? Wp->DmgLimb : Wp->DmgUnprot));
		Dmg *= BaseDamage > 0.f ? BaseDamage : 1.f;
	}
	else
	{
		const float K = Zone == TEXT("head") ? 3.f : (Zone == TEXT("vest") ? 0.3f : (Zone == TEXT("limb") ? 0.6f : 1.f));
		Dmg = FMath::Max(0.f, BaseDamage) * K;
	}
	Dmg *= Cf.DamageScale[Difficulty];
	if (BRPlayerAgent::IsGod())
	{
		Dmg = 0.f;
	}
	Health = FMath::Max(0.f, Health - Dmg);
	LastHitT = W->GetTimeSeconds();
	LastHitFrom = FromWorld;
	Suppression = FMath::Min(1.f, Suppression + Cf.SuppHit);
	FBRPlayerHit Hit;
	Hit.FromWorld = FromWorld;
	Hit.Damage = Dmg;
	Hit.HealthAfter = Health;
	Hit.Zone = Zone;
	Hit.bFatal = Health <= 0.f;
	// the round arriving: a dull thud on the body (the vest stop is the same sound, lighter)
	if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
	{
		const FVector Ear = Fx->GetListenerPos();
		Fx->Play3D(TEXT("dirt_thud"), Ear + (FromWorld - Ear).GetSafeNormal() * 30.0, Zone == TEXT("vest") ? 0.9f : 1.3f, Zone == TEXT("vest") ? 1.15f : 0.85f, 0.f, true);
	}
	UE_LOG(LogBRHostile, Log, TEXT("BRPLAYER HIT by %s from %s: zone %s damage %.1f health %.1f/%.1f%s%s"), *Weapon.ToString(), *FromWorld.ToCompactString(), *Zone.ToString(), Dmg, Health,
	       MaxHealth, Hit.bFatal ? TEXT(" AGENT DOWN") : TEXT(""), BRPlayerAgent::IsGod() ? TEXT(" (god)") : TEXT(""));
	if (UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(this))
	{
		Cs->OnPlayerHit.Broadcast(Hit);
	}
}

void UBRPlayerAgentComponent::AddNearMiss(const FVector& FromWorld, const FVector& PassPoint, FName Weapon)
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	const FBRHostileCfg::FWeapon* Wp = Cf.Weapon(Weapon);
	const APawn* P = Cast<APawn>(GetOwner());
	FVector Eye = PassPoint;
	FRotator R;
	if (P) P->GetActorEyesViewPoint(Eye, R);
	const float MissM = static_cast<float>(FVector::Dist(Eye, PassPoint)) / 100.f;
	const float K = FMath::Clamp(1.f - MissM / FMath::Max(0.1f, Cf.NearMissM), 0.f, 1.f);
	// supersonic rounds crack as they pass (9x19 is barely supersonic: a weaker snap)
	if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
	{
		const float Mach = (Wp ? Wp->MvMs : 400.f) / 343.f;
		if (Mach > 1.02f)
		{
			Fx->SupersonicCrack(PassPoint, 0.f, FMath::Clamp((0.5f + 0.5f * K) * (Mach > 1.5f ? 1.f : 0.5f), 0.2f, 1.f));
		}
	}
	if (bCombat)
	{
		Suppression = FMath::Min(1.f, Suppression + Cf.SuppNearMiss * (0.4f + 0.6f * K));
	}
	UE_LOG(LogBRHostile, Log, TEXT("BRPLAYER near miss %s from %s: passed %.2f m from the eye, suppression %.2f"), *Weapon.ToString(), *FromWorld.ToCompactString(), MissM, Suppression);
}

float UBRPlayerAgentComponent::GetLastHitAge() const
{
	const UWorld* W = GetWorld();
	return W && LastHitT > -1.0e8 ? static_cast<float>(W->GetTimeSeconds() - LastHitT) : 1.0e9f;
}

bool UBRPlayerAgentComponent::CommandsAllowed() const
{
	if (BRPlayerAgentLocal::CVarKeys.GetValueOnGameThread() == 0)
	{
		return false;
	}
	if (const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(this); Flow && Flow->IsMenuOpen())
	{
		return false;
	}
	if (const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(this); Cs && Cs->IsMissionActive())
	{
		return true;
	}
	TArray<UBRHostileComponent*> All;
	BRHostileReg::All(GetWorld(), All);
	return All.Num() > 0;
}

void UBRPlayerAgentComponent::IssueCommand(FName Command)
{
	UWorld* W = GetWorld();
	const APawn* P = Cast<APawn>(GetOwner());
	if (!W || !P || Command.IsNone())
	{
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	CmdVariant = 1 - CmdVariant;
	const FName Line(*FString::Printf(TEXT("player_cmd_%s_%d"), *Command.ToString(), CmdVariant + 1));
	bool bVoiced = false;
	if (UBRCampaignDialogue* D = UBRCampaignDialogue::Get(this))
	{
		bVoiced = D->Play(Line);
	}
	LastCmdT = W->GetTimeSeconds();
	LastCmd = Command;
	UE_LOG(LogBRHostile, Log, TEXT("BRPLAYER command '%s' (line %s %s)"), *Command.ToString(), *Line.ToString(), bVoiced ? TEXT("played") : TEXT("missing"));
	UBRHostileComponent::BroadcastCommand(W, P->GetActorLocation(), Command, GetCommandRadius() > 0.f ? GetCommandRadius() : Cf.CommandRadiusM);
}

void UBRPlayerAgentComponent::OnCommandKey()
{
	const UWorld* W = GetWorld();
	if (!W || LastKeyFrame == GFrameCounter || !CommandsAllowed())
	{
		return;
	}
	LastKeyFrame = GFrameCounter;
	const FBRHostileCfg& Cf = BRHostileCfg();
	const TArray<FName>& Cy = Cf.CommandCycle;
	FName Cmd = Cy.Num() > 0 ? Cy[0] : FName(TEXT("drop"));
	if (W->GetTimeSeconds() - LastCmdT < Cf.CommandRepeatS && !LastCmd.IsNone())
	{
		const int32 I = Cy.IndexOfByKey(LastCmd);
		Cmd = Cy.IsValidIndex(I + 1) ? Cy[I + 1] : Cy.Last();
	}
	IssueCommand(Cmd);
}

bool UBRPlayerAgentComponent::HandleKey(const FKey& Key, bool bPressed)
{
	if (Key != EKeys::MiddleMouseButton && Key != EKeys::Y)
	{
		return false;
	}
	if (!CommandsAllowed())
	{
		return false;
	}
	if (bPressed)
	{
		OnCommandKey();
	}
	return true;
}

void UBRPlayerAgentComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	// the keys: the character offers its extensions only the keys it binds; Middle mouse / Y are bound here on the pawn's input
	// component (the same press through HandleKey and this binding counts once per frame)
	if (!bKeysBound)
	{
		APawn* P = Cast<APawn>(GetOwner());
		if (P && P->InputComponent)
		{
			TWeakObjectPtr<UBRPlayerAgentComponent> Self(this);
			for (const FKey& K : { EKeys::MiddleMouseButton, EKeys::Y })
			{
				FInputKeyBinding B(FInputChord(K), IE_Pressed);
				B.bConsumeInput = false;
				B.KeyDelegate.GetDelegateForManualSet().BindLambda([Self]()
				{
					if (UBRPlayerAgentComponent* S = Self.Get())
					{
						S->OnCommandKey();
					}
				});
				P->InputComponent->KeyBindings.Add(B);
			}
			bKeysBound = true;
		}
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	Suppression *= FMath::Exp(-DeltaTime / FMath::Max(0.1f, Cf.SuppDecayS));
	if (bCombat && !IsDown() && Health < MaxHealth && Cf.RegenPerS[Difficulty] > 0.f && GetLastHitAge() > Cf.RegenDelayS)
	{
		Health = FMath::Min(MaxHealth, Health + Cf.RegenPerS[Difficulty] * DeltaTime);
	}
}
