// BRHostileFire.cpp — W13 HOSTILE: the fire model of armed mission people (no ballistic simulation: a hostile round is a
// hit roll + a traced ray, so it can never wound a civilian through the gore path or be judged as the player's shot).
//  1. aim at the target's chest; the bore is perturbed by a 2D Gaussian (sigma by weapon x difficulty x 1/spec accuracy x
//     target speed x first shot x wounded shooter: hostile.json "accuracy");
//  2. the ray is traced from the muzzle: world geometry (cover) stops it first; else the player's BODY MODEL (stance-aware
//     boxes: head / neck / vest panels / sides / limbs) or an NPC's body column decides hit or miss;
//  3. at fire time: muzzle flash (UBRFxSubsystem::Muzzle), the report of the existing gun sounds delayed by distance /
//     343 m/s (Play3D shot_<cal> + tail), the brains hear it (civilians react); ShotsFired++;
//  4. after the time of flight: player hit -> UBRPlayerAgentComponent::ApplyHit (zone from the traced point); a miss passing
//     within nearMissM -> AddNearMiss (supersonic crack + suppression); the impact behind / on cover -> dust (Impact FX);
//     a non-player person hit (the VIP, an agent, a bystander in the line) COLLAPSES WITHOUT A WOUND; every shot is broadcast
//     on UBRCampaignSubsystem::OnHostileShot (Target = whom it hit, else whom it was aimed at).
#include "Human/BRHostileTypes.h"

#include "Human/BRHumanTarget.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRBodyPhysComponent.h"
#include "Human/BRVoiceComponent.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/BRPlayerAgentComponent.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRWeaponTypes.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "CollisionQueryParams.h"

namespace BRHostileFireLocal
{
	/** The player's body model in its own frame (origin = feet, X = facing, Y = right, Z = up). */
	struct FBox6
	{
		FVector Min, Max;
		FName Zone;
	};
	struct FBodyModel
	{
		FTransform Frame;          // body -> world
		FVector HeadC = FVector::ZeroVector;
		float HeadR = 11.f;
		TArray<FBox6, TInlineAllocator<8>> Boxes;
	};

	bool PlayerBody(UWorld* W, FBodyModel& Out)
	{
		APawn* P = UGameplayStatics::GetPlayerPawn(W, 0);
		if (!P)
		{
			return false;
		}
		FVector Eye;
		FRotator Rot;
		P->GetActorEyesViewPoint(Eye, Rot);
		double FeetZ = P->GetActorLocation().Z - 90.0;
		if (const ACharacter* Ch = Cast<ACharacter>(P))
		{
			if (const UCapsuleComponent* Cap = Ch->GetCapsuleComponent())
			{
				FeetZ = P->GetActorLocation().Z - Cap->GetScaledCapsuleHalfHeight();
			}
		}
		const FVector Feet(P->GetActorLocation().X, P->GetActorLocation().Y, FeetZ);
		Out.Frame = FTransform(FRotator(0.0, Rot.Yaw, 0.0), Feet);
		const float EyeH = FMath::Clamp(static_cast<float>(Eye.Z - FeetZ), 60.f, 190.f);   // ~162 standing, ~122 crouched
		const float NeckTop = EyeH - 12.f, ShoulderZ = EyeH - 24.f, HipZ = FMath::Clamp(EyeH - 78.f, 25.f, 95.f);
		Out.HeadC = FVector(1.f, 0.f, EyeH - 3.f);
		Out.HeadR = 11.f;
		Out.Boxes.Reset();
		// neck
		Out.Boxes.Add({ FVector(-6, -6, ShoulderZ), FVector(6, 6, NeckTop), TEXT("unprotected") });
		// vest panels (front / back of the trunk, from the upper chest to above the belt)
		Out.Boxes.Add({ FVector(-13, -15, HipZ + 8.f), FVector(13, 15, ShoulderZ - 2.f), TEXT("vest") });
		// sides / armpits / the belt line (no panel)
		Out.Boxes.Add({ FVector(-12, -19, HipZ - 4.f), FVector(12, 19, ShoulderZ + 2.f), TEXT("unprotected") });
		// arms: upper arms at the sides, forearms / hands in front of the chest holding the gun
		Out.Boxes.Add({ FVector(-7, 17, ShoulderZ - 30.f), FVector(8, 24, ShoulderZ + 3.f), TEXT("limb") });
		Out.Boxes.Add({ FVector(-7, -24, ShoulderZ - 30.f), FVector(8, -17, ShoulderZ + 3.f), TEXT("limb") });
		Out.Boxes.Add({ FVector(14, -9, ShoulderZ - 22.f), FVector(48, 9, ShoulderZ - 4.f), TEXT("limb") });
		// legs
		Out.Boxes.Add({ FVector(-11, -17, 0.f), FVector(13, 17, HipZ), TEXT("limb") });
		return true;
	}

	/** Ray (local) vs AABB: entry distance or -1. */
	float RayBox(const FVector& O, const FVector& D, const FVector& Mn, const FVector& Mx)
	{
		double T0 = 0.0, T1 = 1e9;
		for (int32 a = 0; a < 3; ++a)
		{
			if (FMath::Abs(D[a]) < 1e-9)
			{
				if (O[a] < Mn[a] || O[a] > Mx[a]) return -1.f;
				continue;
			}
			double Ta = (Mn[a] - O[a]) / D[a], Tb = (Mx[a] - O[a]) / D[a];
			if (Ta > Tb) Swap(Ta, Tb);
			T0 = FMath::Max(T0, Ta);
			T1 = FMath::Min(T1, Tb);
			if (T0 > T1) return -1.f;
		}
		return static_cast<float>(T0);
	}
	float RaySphere(const FVector& O, const FVector& D, const FVector& C, float R)
	{
		const FVector L = O - C;
		const double B = FVector::DotProduct(L, D), Cc = FVector::DotProduct(L, L) - R * R;
		const double Disc = B * B - Cc;
		if (Disc < 0.0) return -1.f;
		const double T = -B - FMath::Sqrt(Disc);
		return T >= 0.0 ? static_cast<float>(T) : -1.f;
	}

	/** Closest distance between a ray and a segment, and the point on the ray (distance along it). */
	float RaySegment(const FVector& O, const FVector& D, const FVector& A, const FVector& B, float& OutAlong, FVector& OutSegPt)
	{
		const FVector U = B - A, W0 = O - A;
		const double b = FVector::DotProduct(D, U), c = FVector::DotProduct(U, U), d = FVector::DotProduct(D, W0), e = FVector::DotProduct(U, W0);
		const double Den = c - b * b;
		double t = Den > 1e-6 ? FMath::Clamp((e - b * d) / Den, 0.0, 1.0) : 0.0;
		double s = FMath::Max(0.0, FVector::DotProduct(A + U * t - O, D));
		t = c > 1e-6 ? FMath::Clamp(FVector::DotProduct(O + D * s - A, U) / c, 0.0, 1.0) : 0.0;
		OutSegPt = A + U * t;
		OutAlong = static_cast<float>(s);
		return static_cast<float>(FVector::Dist(O + D * s, OutSegPt));
	}

	FVector Perturb(const FVector& Dir, float SigmaRad, FRandomStream& Rng)
	{
		FVector U = FVector::UpVector - Dir * FVector::DotProduct(Dir, FVector::UpVector);
		U = U.SizeSquared() > 1e-6 ? U.GetSafeNormal() : FVector::ForwardVector;
		const FVector R = FVector::CrossProduct(U, Dir).GetSafeNormal();
		// Box-Muller
		const float U1 = FMath::Max(1e-6f, Rng.FRand()), U2 = Rng.FRand();
		const float Mag = FMath::Sqrt(-2.f * FMath::Loge(U1)) * SigmaRad;
		const float Gx = Mag * FMath::Cos(2.f * PI * U2), Gy = Mag * FMath::Sin(2.f * PI * U2);
		return (Dir + R * Gx + U * Gy).GetSafeNormal();
	}

	/** The world trace of a hostile round from the muzzle (ignores the shooter, the player pawn and dropped held items). */
	bool WorldTrace(UWorld* W, const FVector& From, const FVector& To, AActor* Shooter, FHitResult& Out)
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRHostileShot), true, Shooter);
		if (APawn* P = UGameplayStatics::GetPlayerPawn(W, 0)) Q.AddIgnoredActor(P);
		// no friendly fire: an attacker's round passes its own side (hostiles / suspects, and what they carry), an agent's
		// passes agents / the VIP / bystanders (m5: the flanker's rounds felled the charge carrier running in front of him)
		if (const UBRHostileComponent* Me = UBRHostileComponent::Find(Shooter))
		{
			const EBRCampaignRole Mr = Me->GetRole();
			const bool bAttackerSide = Mr == EBRCampaignRole::Hostile || Mr == EBRCampaignRole::Suspect;
			TArray<UBRHostileComponent*> All;
			BRHostileReg::All(W, All);
			for (const UBRHostileComponent* C : All)
			{
				AActor* O = C ? C->GetOwner() : nullptr;
				if (!O || O == Shooter) continue;
				const EBRCampaignRole R = C->GetRole();
				const bool bSame = bAttackerSide ? (R == EBRCampaignRole::Hostile || R == EBRCampaignRole::Suspect)
				                                 : (R == EBRCampaignRole::Agent || R == EBRCampaignRole::Vip || R == EBRCampaignRole::Civilian);
				if (bSame)
				{
					Q.AddIgnoredActor(O);
					TArray<AActor*> Carried;
					O->GetAttachedActors(Carried, true, true);
					Q.AddIgnoredActors(Carried);
				}
			}
		}
		return W->LineTraceSingleByChannel(Out, From, To, ECC_Visibility, Q);
	}

	/** Sigma (rad) of this shot. */
	float SigmaRad(const FBRHostileImpl& I, AActor* Target)
	{
		const FBRHostileCfg& Cf = BRHostileCfg();
		const FBRHostileCfg::FWeapon* Wp = Cf.Weapon(I.Weapon);
		float S = (Wp ? Wp->SigmaMrad : 50.f) * 0.001f * Cf.AccDifficulty[FMath::Clamp(I.Difficulty, 0, 2)] / FMath::Max(0.05f, I.AccuracyMul);
		if (Target)
		{
			const float Spd = static_cast<float>(Target->GetVelocity().Size2D()) / 100.f;
			S *= 1.f + Cf.MovePenalty * Spd;
		}
		if (I.Owner && I.Owner->GetShotsFired() == 0) S *= 1.f + Cf.FirstShotPenalty;
		if (const ABRHumanTarget* Me = I.Human.Get())
		{
			if (const UBRHumanBrainComponent* B = I.Brain.Get()) S *= 1.f + 1.0f * B->GetSpeed();   // firing on the move
		}
		if (const ABRHumanTarget* H = I.Human.Get())
		{
			if (H->Vitals.State != EBRConsciousness::Alert || H->Vitals.ExternalBleedMlMin > 1.f) S *= 1.f + Cf.HurtPenalty;
		}
		return S;
	}
}

bool BRHostileFire::RayHitsPlayerBody(UWorld* W, const FVector& From, const FVector& Dir, FVector& OutImpact, FName& OutZone, float& OutAlong, FVector& OutPass)
{
	using namespace BRHostileFireLocal;
	FBodyModel M;
	if (!W || !PlayerBody(W, M))
	{
		return false;
	}
	const FVector O = M.Frame.InverseTransformPosition(From);
	const FVector D = M.Frame.InverseTransformVectorNoScale(Dir).GetSafeNormal();
	float Best = -1.f;
	FName Zone;
	const float Th = RaySphere(O, D, M.HeadC, M.HeadR);
	if (Th >= 0.f)
	{
		Best = Th;
		Zone = TEXT("head");
	}
	for (const FBox6& B : M.Boxes)
	{
		const float T = RayBox(O, D, B.Min, B.Max);
		if (T >= 0.f && (Best < 0.f || T < Best - 0.5f))
		{
			Best = T;
			Zone = B.Zone;
		}
	}
	// closest pass to the eye (near miss)
	{
		const FVector Eye = M.Frame.TransformPosition(M.HeadC);
		const float A = FMath::Max(0.f, static_cast<float>(FVector::DotProduct(Eye - From, Dir)));
		OutPass = From + Dir * A;
		OutAlong = A;
	}
	if (Best < 0.f)
	{
		return false;
	}
	OutImpact = M.Frame.TransformPosition(O + D * Best);
	OutAlong = Best;
	OutZone = Zone;
	return true;
}

float BRHostileFire::SimulateHitRate(UWorld* W, FName Weapon, int32 Difficulty, float DistM, bool bCover, int32 N, const FVector* MuzzleOverride, const FVector* TargetOverride)
{
	using namespace BRHostileFireLocal;
	APawn* P = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
	if (!P || N <= 0)
	{
		return -1.f;
	}
	FVector Eye;
	FRotator Rot;
	P->GetActorEyesViewPoint(Eye, Rot);
	const FVector Fw = FRotator(0.0, Rot.Yaw, 0.0).Vector();
	const FVector Muzzle = MuzzleOverride ? *MuzzleOverride : Eye + Fw * (DistM * 100.0) - FVector(0, 0, 10);
	const FVector Aim = TargetOverride ? *TargetOverride : Eye - FVector(0, 0, 30);
	const FBRHostileCfg& Cf = BRHostileCfg();
	const FBRHostileCfg::FWeapon* Wp = Cf.Weapon(Weapon);
	const float Sigma = (Wp ? Wp->SigmaMrad : 50.f) * 0.001f * Cf.AccDifficulty[FMath::Clamp(Difficulty, 0, 2)];
	FRandomStream Rng(12345);
	int32 Hits = 0;
	const FVector Dir0 = (Aim - Muzzle).GetSafeNormal();
	for (int32 i = 0; i < N; ++i)
	{
		const FVector Dir = Perturb(Dir0, Sigma, Rng);
		FVector Imp, Pass;
		FName Zone;
		float Along = 0.f;
		const bool bBody = BRHostileFire::RayHitsPlayerBody(W, Muzzle, Dir, Imp, Zone, Along, Pass);
		if (!bBody) continue;
		FHitResult H;
		if (bCover && WorldTrace(W, Muzzle, Imp, nullptr, H) && H.Distance < Along - 3.0f) continue;   // cover
		++Hits;
	}
	return static_cast<float>(Hits) / N;
}

// ─── one shot ───────────────────────────────────────────────────────────────────────────────────────────────────────
void FBRHostileImpl::FireShot()
{
	using namespace BRHostileFireLocal;
	ABRHumanTarget* H = Human.Get();
	UWorld* W = H ? H->GetWorld() : nullptr;
	if (!W || !Owner)
	{
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	const FBRHostileCfg::FWeapon* Wp = Cf.Weapon(Weapon);
	AActor* Tg = ResolveTarget();
	const FTransform Mz = MuzzleWorld();
	const FVector Muzzle = Mz.GetLocation();
	const FVector Aim = Tg ? TargetAimPoint(Tg) : Muzzle + Mz.GetRotation().GetForwardVector() * 5000.0;
	const FVector Dir0 = (Aim - Muzzle).GetSafeNormal();
	const FVector Dir = Perturb(Dir0, SigmaRad(*this, Tg), Rng);
	const float DistCm = static_cast<float>(FVector::Dist(Muzzle, Aim));
	const float Mv = Wp ? Wp->MvMs : 400.f;
	APawn* Player = UGameplayStatics::GetPlayerPawn(W, 0);
	const bool bAtPlayer = Tg && Tg == Player;
	FPendingShot S;
	S.Muzzle = Muzzle;
	S.Dir = Dir;
	S.Target = Tg;
	S.Weapon = Weapon;
	S.bTargetIsPlayer = bAtPlayer;
	float HitAlong = DistCm + 2000.f;
	if (bAtPlayer)
	{
		FVector Imp, Pass;
		FName Zone;
		float Along = 0.f;
		const bool bBody = BRHostileFire::RayHitsPlayerBody(W, Muzzle, Dir, Imp, Zone, Along, Pass);
		FHitResult Hw;
		const float Reach = bBody ? Along : DistCm + 8000.f;
		const bool bWorld = WorldTrace(W, Muzzle, Muzzle + Dir * Reach, H, Hw);
		ABRHumanTarget* HitHuman = bWorld ? Cast<ABRHumanTarget>(Hw.GetActor()) : nullptr;
		if (bWorld && (!bBody || Hw.Distance < Along - 3.f))
		{
			// cover / the ground / someone in the line stops it before the agent
			S.Impact = Hw.ImpactPoint;
			S.WorldHit = Hw;
			S.bWorldHit = true;
			HitAlong = Hw.Distance;
			if (HitHuman)
			{
				S.bHit = true;
				S.HitActor = HitHuman;
			}
			S.bNearMiss = !HitHuman && FVector::Dist(Hw.ImpactPoint, Pass) < Cf.NearMissM * 100.f * 1.2f && Hw.Distance > Along - 300.f;
		}
		else if (bBody)
		{
			S.bHit = true;
			S.HitActor = Player;
			S.Impact = Imp;
			S.Zone = Zone;
			HitAlong = Along;
		}
		else
		{
			S.Impact = bWorld ? FVector(Hw.ImpactPoint) : Muzzle + Dir * Reach;
			S.WorldHit = Hw;
			S.bWorldHit = bWorld;
			HitAlong = bWorld ? Hw.Distance : Reach;
			S.bNearMiss = FVector::Dist(Pass, Player->GetActorLocation() + FVector(0, 0, 60)) < Cf.NearMissM * 100.f;
		}
		S.PassPoint = Pass;
	}
	else
	{
		// an NPC target (the VIP, an agent): its body = a column from the feet to the head, npcBodyWidthCm wide
		const ABRHumanTarget* Th = Cast<ABRHumanTarget>(Tg);
		const USkeletalMeshComponent* Tb = Th ? Th->GetBody() : nullptr;
		bool bBody = false;
		float Along = 0.f;
		if (Tb && Tb->GetBoneIndex(TEXT("head")) != INDEX_NONE)
		{
			const FVector Top = Tb->GetBoneLocation(TEXT("head")) + FVector(0, 0, 10);
			const FVector Bot = Th->GetActorLocation() + FVector(0, 0, 5);
			FVector SegPt;
			const float Miss = RaySegment(Muzzle, Dir, Bot, Top, Along, SegPt);
			bBody = Miss < Cf.NpcBodyWidthCm * 0.5f;
		}
		FHitResult Hw;
		const float Reach = bBody ? Along : DistCm + 4000.f;
		const bool bWorld = WorldTrace(W, Muzzle, Muzzle + Dir * Reach, H, Hw);
		ABRHumanTarget* HitHuman = bWorld ? Cast<ABRHumanTarget>(Hw.GetActor()) : nullptr;
		if (bWorld && (!bBody || Hw.Distance < Along - 3.f) && HitHuman != Th)
		{
			S.Impact = Hw.ImpactPoint;
			S.WorldHit = Hw;
			S.bWorldHit = true;
			HitAlong = Hw.Distance;
			if (HitHuman)
			{
				S.bHit = true;
				S.HitActor = HitHuman;
			}
		}
		else if (bBody)
		{
			S.bHit = true;
			S.HitActor = Tg;
			S.Impact = Muzzle + Dir * Along;
			HitAlong = Along;
		}
		else
		{
			S.Impact = bWorld ? FVector(Hw.ImpactPoint) : Muzzle + Dir * Reach;
			S.WorldHit = Hw;
			S.bWorldHit = bWorld;
			HitAlong = Reach;
		}
		// the agent still hears it pass if it went close by
		if (Player)
		{
			FVector Eye;
			FRotator R;
			Player->GetActorEyesViewPoint(Eye, R);
			const float A = FMath::Max(0.f, static_cast<float>(FVector::DotProduct(Eye - Muzzle, Dir)));
			S.PassPoint = Muzzle + Dir * A;
			S.bNearMiss = A < HitAlong && FVector::Dist(S.PassPoint, Eye) < Cf.NearMissM * 100.f;
		}
	}
	S.At = Now() + HitAlong / 100.f / FMath::Max(100.f, Mv);
	Pending.Add(S);
	Owner->ShotsFired++;

	// ── at the muzzle: flash, report (distance-delayed), the people around hear it ──
	const FBRGunDef* Gun = BRWeapon::FindGun(Wp ? Wp->Gun : FName(TEXT("p17")));
	UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>();
	if (Fx && Gun)
	{
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir).GetSafeNormal();
		Fx->Muzzle(*Gun, Muzzle, Dir, Right, 1.0f, Muzzle, false);
		const FVector Ear = Fx->GetListenerPos();
		const float DistEar = static_cast<float>(FVector::Dist(Ear, Muzzle)) / 100.f;
		const bool bNear = DistEar < 40.f;
		Fx->Play3D(FString::Printf(TEXT("shot_%s"), *Gun->Caliber), Muzzle, 1.0f * Gun->ReportGain, FMath::FRandRange(0.97f, 1.03f), DistEar / 343.f, bNear);
		Fx->Play3D(FString::Printf(TEXT("tail_%s"), *Gun->Caliber), Muzzle, 0.6f, FMath::FRandRange(0.97f, 1.02f), DistEar / 343.f + 0.05f, false);
	}
	if (Cf.bCiviliansHearShots)
	{
		TArray<UBRHumanBrainComponent*> All;
		UBRHumanBrainComponent::AllBrains(W, All);
		for (UBRHumanBrainComponent* B : All)
		{
			if (B && B->GetOwner() != H && FVector::DistSquared(B->GetOwner()->GetActorLocation(), Muzzle) < FMath::Square(400.0 * 100.0))
			{
				B->HearShot(Muzzle, Dir, Wp ? Wp->Gun : FName(TEXT("p17")), H, Owner->GetRole() == EBRCampaignRole::Agent);
			}
		}
	}
	if (UBRHostileComponent::IsThreatState(Owner->GetThreatState()) || Owner->GetThreatState() == EBRThreatState::Aiming)
	{
		Say(TEXT("hostile_shout"), 0.4f);
	}
	UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s fires %s #%d at %s (%.1f m): %s%s%s, impact %s in %.3f s"), *H->GetName(), *Weapon.ToString(), Owner->GetShotsFired(),
	       Tg ? *Tg->GetName() : TEXT("nothing"), DistCm / 100.f, S.bHit ? TEXT("HIT ") : TEXT("miss"), S.bHit ? *(S.HitActor.IsValid() ? S.HitActor->GetName() : FString()) : TEXT(""),
	       S.bHit && !S.Zone.IsNone() ? *(TEXT(" (") + S.Zone.ToString() + TEXT(")")) : (S.bNearMiss ? TEXT(" (near miss)") : TEXT("")), *S.Impact.ToCompactString(), S.At - Now());
}

void FBRHostileImpl::UpdatePending(double T)
{
	using namespace BRHostileFireLocal;
	if (Pending.Num() == 0)
	{
		return;
	}
	ABRHumanTarget* H = Human.Get();
	UWorld* W = H ? H->GetWorld() : (Owner ? Owner->GetWorld() : nullptr);
	if (!W)
	{
		Pending.Reset();
		return;
	}
	const FBRHostileCfg& Cf = BRHostileCfg();
	for (int32 i = 0; i < Pending.Num();)
	{
		if (Pending[i].At > T)
		{
			++i;
			continue;
		}
		const FPendingShot S = Pending[i];
		Pending.RemoveAt(i);
		const FBRHostileCfg::FWeapon* Wp = Cf.Weapon(S.Weapon);
		float Damage = 0.f;
		APawn* Player = UGameplayStatics::GetPlayerPawn(W, 0);
		UBRPlayerAgentComponent* Pa = UBRPlayerAgentComponent::Get(W);
		if (S.bHit && S.HitActor.Get() == Player && Player)
		{
			if (Pa)
			{
				const float Before = Pa->GetHealth();
				BRPlayerAgent::SetNextImpact(S.Impact, S.Zone);
				Pa->ApplyHit(S.Muzzle, 1.0f, S.Weapon);
				Damage = FMath::Max(0.f, Before - Pa->GetHealth());
			}
		}
		else if (S.bHit)
		{
			if (ABRHumanTarget* V = Cast<ABRHumanTarget>(S.HitActor.Get()))
			{
				FBRHostileImpl::CollapseNoWound(V, *FString::Printf(TEXT("hit by %s's %s"), H ? *H->GetName() : TEXT("?"), *S.Weapon.ToString()));
			}
		}
		else if (S.bNearMiss && Pa)
		{
			Pa->AddNearMiss(S.Muzzle, S.PassPoint, S.Weapon);
		}
		// where it struck: the cover / the ground takes the round through the normal destruction path (chips, holes, dust, a
		// crater in the dirt; hostile.json "roundsDamageWorld"), else impact FX only; never a person (they are handled above)
		if (!S.bHit && S.bWorldHit)
		{
			const float DistM = static_cast<float>(FVector::Dist(S.Muzzle, S.Impact)) / 100.f;
			const float Mv = (Wp ? Wp->MvMs : 400.f) * 0.92f;
			const float MassKg = S.Weapon == TEXT("pistol") ? 0.008f : (S.Weapon == TEXT("rifle") ? 0.004f : 0.0113f);
			const float Ej = 0.5f * MassKg * Mv * Mv;
			bool bDone = false;
			AActor* HitA = S.WorldHit.GetActor();
			if (BRHostileCfg().bRoundsDamageWorld && HitA && !Cast<ABRHumanTarget>(HitA) && !Cast<APawn>(HitA))
			{
				FBRDestHit DH;
				DH.PointCm = S.Impact;
				DH.Normal = FVector(S.WorldHit.ImpactNormal);
				DH.Dir = S.Dir;
				DH.SpeedMs = Mv;
				DH.MassKg = MassKg;
				DH.DiameterM = S.Weapon == TEXT("pistol") ? 0.009f : (S.Weapon == TEXT("rifle") ? 0.00570f : 0.00782f);
				DH.EnergyJ = Ej;
				UBRDestructionSubsystem* Dest = W->GetSubsystem<UBRDestructionSubsystem>();
				const bool bFragment = Dest && Dest->IsFragment(S.WorldHit.GetComponent());
				if (UBRSpawnSubsystem* Spawn = bFragment ? nullptr : W->GetSubsystem<UBRSpawnSubsystem>())
				{
					bDone = Spawn->DispatchBulletHit(S.WorldHit, DH, DistM).bHandled;
				}
				if (!bDone && Dest)
				{
					bDone = Dest->ApplyBulletHit(S.WorldHit, DH, DistM).bHandled;
				}
			}
			if (!bDone)
			{
				if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
				{
					Fx->Impact(UBRFxSubsystem::ClassifyHit(S.WorldHit), S.Impact, S.WorldHit.ImpactNormal, S.Dir, DistM, Ej * 0.85f);
				}
			}
		}
		if (UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(W))
		{
			FBRHostileShot Sh;
			Sh.Shooter = H;
			Sh.Target = S.bHit ? S.HitActor : S.Target;
			Sh.Muzzle = S.Muzzle;
			Sh.Impact = S.Impact;
			Sh.bHit = S.bHit;
			Sh.Damage = Damage;
			Sh.Weapon = S.Weapon;
			Cs->OnHostileShot.Broadcast(Sh);
		}
	}
}

void FBRHostileImpl::CollapseNoWound(ABRHumanTarget* V, const TCHAR* Why)
{
	if (!V)
	{
		return;
	}
	UWorld* W = V->GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	// no wound, no blood: the body goes down through BODYPHYS's collapse profile (vitals override: unconscious, no tone)
	if (UBRBodyPhysComponent* Bp = V->FindComponentByClass<UBRBodyPhysComponent>())
	{
		FBRVitals Vi = V->Vitals;
		Vi.State = EBRConsciousness::Unconscious;
		Vi.Tone = 0.f;
		Vi.bCanStand = false;
		Vi.IncapCause = TEXT("circulatory");
		Vi.TIncap = Now;
		Bp->SetVitalsOverride(Vi);
		Bp->EnsurePhysics(TEXT("hostile round (no wound)"));
		Bp->HandleIncap(TEXT("circulatory"), false);
	}
	if (UBRVoiceComponent* Vo = V->FindComponentByClass<UBRVoiceComponent>())
	{
		Vo->StopSpeaking();
	}
	if (UBRHostileComponent* Hc = UBRHostileComponent::Find(V))
	{
		if (Hc->Impl && Hc->Impl->IsArmed() && Hc->Impl->Mount == BRHeld::EMount::Hand)
		{
			Hc->Impl->DropItem(TEXT("collapsed"));
		}
		Hc->SetThreatState(EBRThreatState::Down, Why);
	}
	UE_LOG(LogBRHostile, Log, TEXT("BRHOSTILE %s collapses without a wound (%s)"), *V->GetName(), Why);
}
