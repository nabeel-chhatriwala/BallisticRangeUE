// Explosions, explosive targets and watermelon targets (agent BOOM owns Boom/**; may ADD members, keep this public API).
//
// Data-driven (Destruction/CONTRACT.md "DATA-DRIVEN CORE"): the targets are spawnables (Config/BRData/Spawnables/boom/*.json:
// watermelon, bet_*, stands) placed by Config/BRData/Layout/boom.json and respawned by UBRSpawnSubsystem; their logic is in
// the behaviours of Boom/BRBoomBehaviours.h (burst_fruit, explosive, contact_shatter) and the meshes come from the
// generators in Boom/BRBoomGenerators.cpp. This subsystem is the shared service they use:
//  * Explode(PosCm, TntKg): flash + light, white-grey AN/Al smoke cloud, ground dust skirt + dust kicked up as the shock
//    sweeps out, ejecta, scorch / soil decals, near / far boom delayed by the speed of sound + berm echoes, debris rain,
//    camera thump when the front reaches the player (incident overpressure, BRBlast), UBRDestructionSubsystem::ApplyBlast
//    (-> behaviours' OnBlast: melons burst, sympathetic detonation...) and the lake disturbance.
//  * physics debris (rind shells, flesh chunks, container shards, wood fragments) with landing splats, floaters, budget.
//    WAVE 3: every piece blocks ECC_Visibility and is a UBRDestructionSubsystem fragment (RegisterFragment, latent): a hit
//    breaks it again, recursively (CORE's pipeline + MATS' pulp response for melon_rind / melon_flesh); OnFragmentReplaced
//    hands the juice leak / landing splats over to the promoted piece. Pieces stay until debris.maxPieces (x the perf
//    governor's budget scale) forces the smallest / oldest / farthest / unseen out, as a juice / crumb / dust puff.
//  * the FX object (CPU particles / decals / audio / shake), knobs from Config/BRData/boom.json (hot reloaded).
//  * Reset(): clears debris / effects (key H; the spawn subsystem respawns the targets).
//  * -BRBoomTest[=full|melon|boom] [-BRBoomOut=C:/dir/prefix_]: scripted offscreen stills of hits and explosions.
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Boom/BRBoomMesh.h"
#include "Tasks/Task.h"
#include "BRBoomSubsystem.generated.h"

class UBRBoomFx;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPrimitiveComponent;
class UPhysicalMaterial;
class ACameraActor;
class FJsonObject;

UCLASS()
class BALLISTICRANGEUE_API UBRBoomSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRBoomSubsystem, STATGROUP_Tickables); }

	/** Legacy hook: hits on BOOM targets now go through UBRSpawnSubsystem::DispatchBulletHit (behaviours). Not handled. */
	FBRHitResponse TryBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM);
	/** Detonation of TntKg at PosCm: FX, audio delayed by sound speed, blast on destruction / behaviours / water / player. */
	void Explode(const FVector& PosCm, float TntKg);
	/** Clears debris / decals / particles (key H). */
	void Reset();

	// ─── added (BOOM) ─────────────────────────────────────────────────────────────────────────────────────────────────
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	/** Incident overpressure (kPa) / impulse (Pa*s) / front arrival (s) of a surface burst (BRBlast). */
	static float OverpressureKPa(float RangeM, float TntKg);
	static float ImpulsePaS(float RangeM, float TntKg);
	static float ArrivalS(float RangeM, float TntKg);

	/** Shared knobs: Config/BRData/boom.json (dotted path), reloaded when the file changes. */
	static double Cfg(const FString& Path, double Default);
	static FLinearColor CfgColor(const FString& Path, const FLinearColor& Default);
	/** Per-object param (spawnable behaviour params) falling back to boom.json "<Section>.<Key>", then Default. */
	static double Knob(const TSharedPtr<FJsonObject>& Params, const FString& Section, const FString& Key, double Default);
	static FLinearColor KnobColor(const TSharedPtr<FJsonObject>& Params, const FString& Section, const FString& Key, const FLinearColor& Default);

	UBRBoomFx* GetFx() const { return Fx; }
	void EnsureAssets();
	/** The watermelon material every melon mesh uses (intact fruit, shells, chunks): a dynamic instance of
	 *  M_BRBoom_MelonW3 driven by boom.json "look.melon" (hot reloaded), else the old M_BRBoom_Melon. */
	UMaterialInterface* GetMelonMaterial() const { return MelonMat; }
	/** Runs Fn after DelayS of game time. */
	void Schedule(float DelayS, TFunction<void()> Fn);

	/** WAVE 3: one debris piece. Every piece is hittable (its body blocks ECC_Visibility) and breakable again: it is handed
	 *  to UBRDestructionSubsystem::RegisterFragment (latent) with Geo, its geometry in the body frame. */
	struct FPieceSpawn
	{
		UStaticMesh* Mesh = nullptr;                      // shared visual (lib mesh), scaled by MeshScale; null = Geo is the visual
		float MeshScale = 1.0f;
		BRBoomMesh::FGeoRef Geo;                          // body frame, cm, unscaled (MeshScale baked in)
		UMaterialInterface* Material = nullptr;           // render slot 0 of Geo (and of the Geo visual)
		FName MatId;                                      // BRData material (melon_rind / melon_flesh / binary_target / boom_pine)
		FTransform Xf;                                    // body transform (no scale)
		FVector HalfCm = FVector(1.0);                    // collision box half size / sphere radius (X)
		bool bSphere = false;
		float MassKg = 0.1f;
		FVector VelCmS = FVector::ZeroVector;
		FVector AngVelDeg = FVector::ZeroVector;
		uint8 Kind = 0;                                   // 0 fruit, 1 plastic, 2 wood
		float RelDensity = 0.95f;                         // lake floater
		float RegisterDelayS = 0.0f;                      // > 0: born in a blast - registered as a fragment once its front passed
	};
	/** Physics debris body (box or sphere collision) + visual, registered as a fragment. */
	UPrimitiveComponent* SpawnPiece(const FPieceSpawn& S);
	/** A flesh chunk (radius cm) flying with VelCmS. RegisterDelayS: see FPieceSpawn. */
	void FleshChunk(const FVector& Pos, float RadiusCm, const FVector& VelCmS, float RegisterDelayS = 0.0f);
	FPieceSpawn MakeFleshChunk(const FVector& Pos, float RadiusCm, const FVector& VelCmS, float RegisterDelayS = 0.0f);
	/** Spawns S now, or queues it when this frame's piece budget (debris.spawnPerFrame) is used up: it appears in a later
	 *  frame, advanced along its ballistic flight (spreads a 50-piece obliteration over 2-3 frames). */
	void SpawnPieceBudgeted(const FPieceSpawn& S);
	/** The actor that owns BOOM's debris bodies (ignore it in FX placement traces: pieces block ECC_Visibility). */
	AActor* GetDebrisHost() const { return DebrisHost; }
	/** Live BOOM pieces cap: boom.json debris.maxPieces x the perf governor's budget scale. */
	int32 PieceCap() const;
	/** Juice droplets / pulp bits / rind bits / seeds / mist. Tier 0 = out of an exit hole (cone), >= 1 all round. */
	void MelonSpray(const FVector& Pos, const FVector& Dir, float K, int32 Tier, float GroundZ, const TSharedPtr<FJsonObject>& Params);
	/** Breaks a fruit into rind shells + flesh chunks + spray + juice decals and destroys the actor. CentreXf: fruit frame
	 *  (X = long axis, origin = centre). Tier 1 split, 2 burst, 3 obliterated. Entry / exit: bullet path in that frame. */
	void BurstFruit(AActor* Fruit, const FTransform& CentreXf, const BRBoomMesh::FMelonShape& Shape, int32 Tier, float DepositJ, const FVector& DirW,
	                const FVector3f& EntryL, const FVector3f& ExitL, float MassKg, const FVector& Vel, const TSharedPtr<FJsonObject>& Params,
	                float RegisterDelayS = 0.0f);
	/** Container shards of a detonating charge. */
	void ChargeFragments(const FVector& Pos, float TntKg, float RadiusCm, bool bBucket, const FVector& Vel, const TSharedPtr<FJsonObject>& Params);
	/** Blows a wooden stand apart (board fragments + a stub); destroys the actor. */
	void ShatterStand(AActor* Stand, const FVector& BlastPos, float TntKg, const TSharedPtr<FJsonObject>& Params);

	int32 NumPieces() const { return Pieces.Num(); }
	/** Synthetic shot for tests: the gun's real impact speed / energy at the range (ballistics dope), traced from FromCm
	 *  through AimCm, dispatched like a real hit (spawn behaviours, else generic destruction FX) and continued if perforated. */
	void TestShot(FName GunId, const FVector& FromCm, const FVector& AimCm);
	FString Describe() const;
	/** Test camera (view target) at Eye looking at At (console br.boom.Cam). */
	void TestView(const FVector& Eye, const FVector& At, float FovDeg);

private:
	struct FPiece
	{
		TWeakObjectPtr<UPrimitiveComponent> Body;
		TWeakObjectPtr<UPrimitiveComponent> Vis;
		double Born = 0.0;
		float BornZ = 0.0f;
		FVector LastV = FVector::ZeroVector;
		float SizeCm = 5.0f;
		float RelDensity = 0.95f;
		float MassKg = 0.1f;
		uint8 Kind = 0;   // 0 fruit, 1 plastic, 2 wood
		bool bFloater = false;
	};
	/** A piece the destruction subsystem took over (promoted on a hit / blast): BOOM only keeps its juice leak + landing
	 *  splats for a while; it never destroys it (CORE owns and budgets it). */
	struct FFollower
	{
		TWeakObjectPtr<UPrimitiveComponent> Comp;
		double Until = 0.0;
		double LeakUntil = 0.0;
		FVector LastV = FVector::ZeroVector;
		float SizeCm = 5.0f;
		uint8 Kind = 0;
	};
	void OnFragmentReplaced(UPrimitiveComponent* Old, UPrimitiveComponent* New);
	/** Turns a piece into a juice / crumb / dust puff and destroys it (budget eviction: never silently vanishes). */
	void EvictPiece(int32 Index, bool bFx);
	/** Juice + pulp (Kind 0) / plastic crumbs (1) / splinters (2) with a little dust at Pos. */
	void Puff(const FVector& Pos, uint8 Kind, float SizeCm);
	/** Index of the piece the budget should remove first (smallest / oldest / farthest / out of view). */
	int32 PickEvictee() const;
	/** Flesh chunk geometry of lib entry Lib at radius ~Rc (quantized, cached, shared): Rc is snapped to the bin. */
	BRBoomMesh::FGeoRef ChunkGeo(int32 Lib, float& InOutRc);
	void UpdateFollowers(float Dt);
	/** Split tier: tears the fruit's CURRENT mesh (with its bullet holes) into a few unequal, ragged parts starting at the
	 *  wound (BRMeshOps::TearApart, MATS), as pieces in the fruit-centre frame Xf. False: fall back to BuildShells. */
	bool TearFruit(AActor* Fruit, const FTransform& Xf, const BRBoomMesh::FMelonShape& Shape, const FVector3f& EntryL, int32 Seed, int32 Parts, TArray<BRBoomMesh::FPiece>& Out);
	/** Torn parts (component frame Cx) -> pieces in the fruit-centre frame Xf (each mesh moved to the heap: re-parented). */
	static void PartsToPieces(TArray<UE::Geometry::FDynamicMesh3>& Parts, const FTransform& Cx, const FTransform& Xf, TArray<BRBoomMesh::FPiece>& Out);
	/** What a burst throws its pieces with (fruit-centre frame, bullet path, speed). */
	struct FBurstCtx
	{
		FTransform Xf;
		FVector3f EntryL = FVector3f::ZeroVector, ExitL = FVector3f::ZeroVector;
		FVector DirW = FVector::ForwardVector, MelonVel = FVector::ZeroVector;
		float Vrms = 0.0f;            // cm/s
		float RegisterDelayS = 0.0f;
		float RindCm = 1.4f;
		int32 Tier = 1;
		/** Radial from the bullet path (temporary cavity) + forward along the shot + a little lift (cm/s). */
		FVector PieceVel(const FVector3f& CL, float Jit) const;
	};
	/** Spawns burst shells: melon_rind / melon_flesh by rind share, masses scaled to ShellMass in total. */
	void SpawnShells(const TArray<BRBoomMesh::FPiece>& Shells, const FBurstCtx& C, float ShellMass, const TSharedPtr<FJsonObject>& Pm, int32& OutRind, int32& OutClosed,
	                 bool bAllNow = false);
	/** Triangles of the dynamic-mesh visual a spawn creates (0: static-mesh visual). */
	static int32 VisTris(const FPieceSpawn& S);
	/** A split whose tear runs on a worker (TearApart, a few ms): the fruit stays (frozen, no collision) until it lands. */
	struct FTearJob
	{
		TWeakObjectPtr<AActor> Fruit;
		FBurstCtx Ctx;
		FTransform Cx;
		float ShellMass = 0.0f;
		TSharedPtr<FJsonObject> Pm;
		TSharedPtr<TArray<UE::Geometry::FDynamicMesh3>, ESPMode::ThreadSafe> Parts;
		UE::Tasks::TTask<bool> Task;
		double StartS = 0.0;
		BRBoomMesh::FMelonShape Shape;   // fallback (tear failed): BuildShells
		int32 NShell = 3;
		float Attach = 0.8f;
	};
	TArray<FTearJob> TearJobs;
	/** SpawnPiece cost split (ms: collision body, visual, physics setup, fragment registration) + triangles, for burst logs. */
	double SpawnAcc[4] = {0.0, 0.0, 0.0, 0.0};
	int32 SpawnTris = 0;
	void ResetSpawnAcc() { SpawnAcc[0] = SpawnAcc[1] = SpawnAcc[2] = SpawnAcc[3] = 0.0; SpawnTris = 0; }
	FString SpawnAccString() const { return FString::Printf(TEXT("body %.2f vis %.2f phys %.2f reg %.2f ms, %d tris"), SpawnAcc[0], SpawnAcc[1], SpawnAcc[2], SpawnAcc[3], SpawnTris); }
	void UpdateTearJobs();
	/** Pushes boom.json look.melon.* into the melon material instance (only when the values changed). */
	void ApplyMelonLook();
	uint32 MelonLookHash = 0;
	struct FStep
	{
		int32 Frame = 0;
		TFunction<void()> Fn;
	};

	void UpdatePieces(float Dt);
	void UpdateFloaters();
	void UpdateTest();
	void StartTest();
	void TestStill(const FString& Name);
	void TestCamera(const FVector& Pos, const FVector& LookAt, float FovDeg);
	AActor* FindTarget(const FString& SpawnId, const FVector& NearCm) const;
	FVector BenchEye() const;
	UMaterialInterface* Mat(const TCHAR* Path);

	UPROPERTY(Transient) TObjectPtr<UBRBoomFx> Fx;
	UPROPERTY(Transient) TObjectPtr<AActor> DebrisHost;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMesh>> MeshCache;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMesh>> ChunkLib;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMesh>> ShardLib;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMesh>> WoodLib;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> MelonMat;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> MelonMid;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> JarMat;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> BucketMat;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> WoodMat;
	UPROPERTY(Transient) TObjectPtr<UPhysicalMaterial> PmMelon;
	UPROPERTY(Transient) TObjectPtr<UPhysicalMaterial> PmPlastic;
	UPROPERTY(Transient) TObjectPtr<UPhysicalMaterial> PmWood;
	UPROPERTY(Transient) TObjectPtr<ACameraActor> TestCam;
	TArray<FPiece> Pieces;
	TArray<FFollower> Followers;
	TArray<TPair<double, FPieceSpawn>> SpawnQueue;   // budgeted spawns (world time queued)
	int32 SpawnedThisFrame = 0;
	int32 SpawnedTrisThisFrame = 0;   // dynamic-mesh visual triangles spawned this frame (debris.spawnTrisPerFrame)
	TArray<TWeakObjectPtr<AActor>> Stubs;   // spawned stand stubs (forgotten by the spawn records; destroyed on Reset)
	// geometry of the lib meshes (unit chunks, shards, boards) for RegisterFragment + their enclosed volumes
	TArray<BRBoomMesh::FGeoRef> ChunkGeoLib, ShardGeoLib, WoodGeoLib;
	TArray<float> ChunkVol, ShardVol, WoodVol;
	TMap<int32, BRBoomMesh::FGeoRef> ChunkGeoCache;   // (lib, radius bin) -> scaled chunk
	FDelegateHandle FragHandle;
	TWeakObjectPtr<UBRDestructionSubsystem> FragSource;
	int32 Registered = 0, Promoted = 0, Dusted = 0, Evicted = 0, Lost = 0;
	// frame-time watch after a burst (hitch measurement in the log: BRBOOM burst frames ...)
	double WatchUntil = 0.0;
	float WatchMaxDt = 0.0f;
	int32 WatchFrames = 0;
	FString WatchWhat;
	TArray<TPair<double, TFunction<void()>>> Pending;
	bool bAssets = false;
	int32 Frames = 0;
	float FloaterClock = 0.0f;
	int32 LandSoundsThisSec = 0;
	float LandClock = 0.0f;
	FRandomStream Rng = FRandomStream(9001);
	// autotest (-BRBoomTest)
	bool bTest = false;
	bool bTestStarted = false;
	int32 TestFrame = 0;
	TArray<FStep> TestSteps;
	int32 TestStep = 0;
	FString TestOut;
	FString TestSuite;
};
