// BRShotSubsystem.h — bullets in flight for the player weapons (weapons agent). Port of game.gd fire() /
// _update_bullets() / _finish_bullet(): the trajectory comes from UBallisticsSubsystem (full solver: drag, gusting
// wind field, spin drift, Coriolis, aero jump), and is stepped in real time segment by segment with line traces against
// the world (terrain, berms, structures, target plates, tree trunks; leaves / grass are pass-through). Impacts spawn a decal +
// dust puff (ground) or drive the target response (UBRTargetSubsystem), with the impact sound delayed by the flight /
// sound travel time. Every finished shot produces a shot card (range, drop, time of flight, velocity, energy) shown by
// ABRWeaponHUD and logged.
// Destruction round (SUBSTRATE): per segment the lake is tested (UBRWaterSubsystem, ricochets continue), per solid hit
// the actor's behaviours (UBRSpawnSubsystem::DispatchBulletHit: melons, explosives, data-defined objects) -> range targets
// -> UBRDestructionSubsystem; a perforated object continues the bullet from the exit point with the residual speed
// (re-simulated trajectory, more drag after a big loss, small deflection), up to 8 times; the card lists "through N
// objects". Leaves / grass / chain-link are skipped per hit. Console for scripted tests: br.Fire / br.ShootAt /
// br.FireAgain / br.CloseUp / br.LookAt / br.Gun / br.Shot / br.At (and -BRScript=<file>) / br.Reset (= key H).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "BallisticsTypes.h"
#include "Destruction/BRDestructionTypes.h"
#include "BRShotSubsystem.generated.h"

USTRUCT(BlueprintType)
struct FBRShotCard
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Shot") int32 N = 0;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") FString Gun;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") FString Result;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") bool bHitTarget = false;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") FVector ImpactCm = FVector::ZeroVector;
	/** Straight-line muzzle -> impact distance. */
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float RangeM = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float TofS = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float MvMs = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float ImpactVelMs = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float Mach = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float EnergyJ = 0.0f;
	/** Drop below the bore line at the impact (m; > 0 = below). */
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float DropBoreM = 0.0f;
	/** Impact relative to the line of sight from the eye (mrad; + = above / right). */
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float VertMrad = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float HorizMrad = 0.0f;
	/** Face coordinates of a target hit (cm right / up of the centre). */
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float HitUCm = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float HitVCm = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float SoundDelayS = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float SimMs = 0.0f;
	UPROPERTY(BlueprintReadOnly, Category = "Shot") float StabilitySg = 0.0f;
	/** W6 ARMORY (ADD-only): cartridge id fired ("556_m193"). */
	UPROPERTY(BlueprintReadOnly, Category = "Shot") FName AmmoId;

	FString ToString() const;
};

/** Everything game.gd fire() decides at the trigger pull. */
struct FBRShotRequest
{
	FName GunId;
	FString GunName;
	FVector MuzzleCm = FVector::ZeroVector;
	FVector Dir = FVector::ForwardVector;     // bore direction (zero + turrets + dispersion already applied)
	FVector EyeCm = FVector::ZeroVector;      // line-of-sight origin (camera)
	FVector AimF = FVector::ForwardVector, AimR = FVector::RightVector, AimU = FVector::UpVector;
	float MvOffsetMs = 0.0f;                  // shot-to-shot MV dispersion
	TWeakObjectPtr<AActor> Shooter;
	/** W6 ARMORY (ADD-only): cartridge id (BRAmmo / cartridges.json). None = the gun's default load. */
	FName AmmoId;
};

/** LEAD wave 6 gameplay contract (ADD-only): a finished shot, for mode scoring / HUD. Broadcast once per shot. */
struct FBRShotOutcome
{
	FBRShotCard Card;                                   // range, TOF, velocities, energy, mrad offsets, result text
	FName GunId;
	double FireWorldTimeS = 0.0;                        // UWorld::GetTimeSeconds at the trigger pull
	double ImpactWorldTimeS = 0.0;                      // ... when the bullet stopped
	TWeakObjectPtr<AActor> HitActor;                    // what stopped the bullet (null: nothing / water / sky)
	TWeakObjectPtr<UPrimitiveComponent> HitComponent;
	FName HitBone;                                      // skeletal hits (humans)
	FString RangeTargetId;                              // BRRangeTargets id ("steel-25") when a range target registered
	TArray<TWeakObjectPtr<AActor>> Through;             // actors perforated before the stop (ARMORY fills)
	FName AmmoId;                                       // W6 ARMORY: cartridge fired
};
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnShotFired, const FBRShotRequest& /*Request*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FBROnShotFinished, const FBRShotOutcome& /*Outcome*/);

UCLASS()
class BALLISTICRANGEUE_API UBRShotSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** LEAD wave 6: trigger pull (real-time shots only, not FireImmediate) / bullet finished (every shot). */
	FBROnShotFired OnShotFired;
	FBROnShotFinished OnShotFinished;

	// ─── conditions (game.gd env defaults) ────────────────────────────────────────────────────────────────────────
	FBallisticEnvironment Env;
	float WindSpeedMs = 4.0f;
	float WindFromDeg = 90.0f;   // clock direction it blows FROM (0 = head, 90 = from the right)
	float Gust = 0.25f;
	bool bDispersion = true;
	bool bDrawTrajectory = false;
	/** Bullet-time factor of the flight stepping (1 = real time). */
	float TimeScale = 1.0f;

	UBRShotSubsystem();

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRShotSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }

	/** Mean wind (cm/s, world). */
	FVector MeanWind() const;
	/** Wind field used for the shots (mean + gusts), cm/s at a world position and absolute sim time. */
	FVector WindAt(const FVector& PosCm, double SimTimeS) const;
	double GetSimTime() const { return SimTime; }

	/** Bore elevation (rad) that zeroes the gun at its zero range in the reference atmosphere (game.gd zero_angle). */
	double ZeroAngle(FName GunId);
	/** W6 ARMORY: the ballistics solver front end (game instance subsystem, or the CDO in editor worlds). */
	class UBallisticsSubsystem* GetBallistics() const { return Ballistics(); }
	/** W6 ARMORY: zero for a cartridge, a zero range (m, <= 0 = the gun's) and a sight height (m, < 0 = the gun's), in the reference atmosphere. */
	double ZeroAngle(FName GunId, FName AmmoId, double ZeroRangeM, double SightHeightM = -1.0);

	/** Fires: simulates the trajectory now and starts stepping it in real time. Returns the shot number (0 = failed). */
	int32 Fire(const FBRShotRequest& Request);

	/**
	 * Synchronous variant for tests: simulate + trace the whole trajectory immediately (no FX timing), returns the card.
	 * Also usable from the editor world.
	 */
	FBRShotCard FireImmediate(const FBRShotRequest& Request);

	const FBRShotCard& GetLastCard() const { return LastCard; }
	int32 GetShotCount() const { return ShotCount; }
	int32 GetBulletsInFlight() const;

	/** Clears marks on the targets and the ground decals (key H). */
	void ClearMarks();
	/** Key H (destruction round): ClearMarks + destruction ResetAll + Boom Reset + Water Reset. */
	void ResetRange();
	/** Console scheduling for scripted tests (br.At <seconds after start> <command>). */
	void Schedule(double AtS, const FString& Command) { Scheduled.Add(TPair<double, FString>(AtS, Command)); }

private:
	struct FBullet
	{
		FBRShotRequest Req;
		FBallisticShotResult Traj;
		int32 Idx = 0;
		double T = 0.0;
		double FireTime = 0.0;
		float Mv = 0.0f;
		float SimMs = 0.0f;
		int32 N = 0;
		bool bDone = false;
		// round 3: vapour trail drawn over the stretch flown each frame
		FVector PrevPos = FVector::ZeroVector;
		FVector EndPos = FVector::ZeroVector;
		bool bHasPrev = false;
		// destruction round: perforation -> the flight continues on a new trajectory from the exit point
		double TOff = 0.0;                         // flight time at the start of Traj (s)
		int32 Continues = 0;
		TArray<FString> Through;                   // "pallet (wood 2.4 cm)"
		TArray<TWeakObjectPtr<AActor>> ThroughActors;   // W6: the perforated actors (FBRShotOutcome::Through)
		TWeakObjectPtr<UPrimitiveComponent> LastComp;
		FVector LastExit = FVector::ZeroVector;
		bool bTargetHit = false;                   // a range target was registered on the way (card keeps it)
		FString TargetResult;
		FString TargetId;                          // LEAD wave 6: range target id for FBRShotOutcome
		float TargetU = 0.0f, TargetV = 0.0f;
		bool bWater = false;
		FString HumanHit;                          // LEAD wave 8: first person hit ("right thigh"), the card says HIT, not MISS
		float HumanHitM = 0.0f;                    // muzzle -> that hit (m)
	};
	/** Earliest arrival (s after the shot) of the bullet's Mach cone at a listener, and the trajectory sample it comes from. */
	static float ShockArrival(const FBullet& B, const FVector& Listener, float Sos, float MinDistCm, int32& OutIndex);
	void PlayCracks(const FBullet& B);

	bool Simulate(const FBRShotRequest& Request, FBullet& Out);
	/** Advances one bullet to its time B.T; returns true when it finished. */
	bool Step(FBullet& B, bool bImmediate);
	/** bFxDone: the impact FX were already spawned (destruction / boom / target). EndOverride: water entry point. */
	void Finish(FBullet& B, const FHitResult* Hit, bool bImmediate, bool bFxDone = false, const FVector* EndOverride = nullptr);
	/** Solid hit in real-time flight: Boom -> targets -> destruction. true = the bullet continues (new trajectory). */
	bool HandleImpact(FBullet& B, const FHitResult& Hit);
	/** Re-simulates the flight from a perforation / ricochet exit. */
	bool Continue(FBullet& B, const FVector& From, const FVector& Dir, float SpeedMs, float SpeedInMs, double TofLocal, UPrimitiveComponent* Comp);
	/** Line trace that skips pass-through hits (leaves, grass, chain-link, water volume) and the surface just exited. */
	bool TraceSolid(UWorld* World, FVector From, const FVector& To, const FCollisionQueryParams& Params, const FBullet& B, FHitResult& Out) const;
	/** Bullet state (speed / energy / calibre) at trajectory sample I, position P. */
	FBRDestHit BulletAt(const FBullet& B, int32 I, const FVector& P) const;
	/** Target hit registration (swing / marks / ding / card text) on a real-time hit. */
	void RegisterTarget(FBullet& B, int32 TIdx, const FHitResult& Hit, const FVector& End, const FVector& Vel, float Energy, float DiameterM, float SoundDelay, float DistShooter);
	void SpawnGroundImpact(const FVector& PointCm, const FVector& Normal, float DistM, const FVector& Dir);
	void CollectIgnored();
	class UBallisticsSubsystem* Ballistics() const;

	TArray<FBullet> Bullets;
	TMap<FName, double> ZeroCache;
	TMap<FString, double> ZeroCache2;   // W6: gun|ammo|zero|sight
	TArray<TWeakObjectPtr<AActor>> Ignored;
	TArray<TWeakObjectPtr<class UDecalComponent>> GroundMarks;
	bool bIgnoredCollected = false;
	TArray<TPair<double, FString>> Scheduled;
	double SimTime = 0.0;
	int32 ShotCount = 0;
	FBRShotCard LastCard;
};
