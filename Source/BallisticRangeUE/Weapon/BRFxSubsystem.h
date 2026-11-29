// BRFxSubsystem.h — weapons FX + audio (weapons agent, round 2). A port of the Godot Fx / Sfx autoloads
// (scripts/autoload/fx.gd, sfx.gd) as C++-spawned procedural systems:
//
//  PARTICLES  a CPU particle simulation (fx_particles.gdshader semantics: cone / lateral / radial emission, drag that
//             blends to a late drag, buoyancy, gravity, size curve, ground floor, velocity streaks) rendered through a
//             handful of UInstancedStaticMeshComponents (one per material: flash side / front / star / burst / brake jet,
//             sparks, lit smoke + dust flipbooks, lit chunks). Every instance carries 8 custom floats (size, rotation /
//             streak pivot, rgb, alpha, atlas cell / flipbook frame, streak length) and the M_BR_FX_* materials build
//             the camera-facing / velocity-aligned quads in World Position Offset. No Niagara assets needed.
//  MUZZLE     multi-layer flash per calibre / muzzle device (fx.gd CAL): side flame + front star (weighted by the view
//             angle), soft burst, white-hot core, A2 birdcage tongues, M82 brake side jets + side gas + ground dust ring,
//             hot powder sparks, forward gas that stalls and drifts with the wind, lingering smoke, a flickering light.
//  BRASS      fired cases as instanced static meshes with a simple rigid-body integrator (gravity, drag, tumble) against
//             the world (line traces): restitution + friction, settle, lie on their side; bounce sounds per surface.
//  IMPACTS    by surface: dirt / gravel / grass (ejecta jet, dark clods, dust column, drifting puff, decal), wood
//             (splinters, sawdust, hole decal), concrete (chips, sparks, grey puff, chip decal), steel (lead splash disc,
//             white flash + light, sparks, grey puff), paper (backstop dust); sizes from the impact energy (cube root).
//  AUDIO      3D one-shots with distance attenuation + air-absorption low-pass, gunshot echoes off the berms / shed
//             (traced reflectors, delayed by the path length / c), supersonic crack timed from the trajectory,
//             looping ambience (wind, birds).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Weapon/BRWeaponTypes.h"
#include "BRFxSubsystem.generated.h"

class UInstancedStaticMeshComponent;
class UPointLightComponent;
class USoundAttenuation;
class UAudioComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;

UENUM()
enum class EBRSurface : uint8
{
	Dirt,
	Grass,
	Gravel,
	Wood,
	Concrete,
	Steel,
	Paper,
};

UCLASS()
class BALLISTICRANGEUE_API UBRFxSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRFxSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return true; }
	virtual void Deinitialize() override;

	/**
	 * Muzzle FX. VisPos: the flash anchor where it is SEEN (first-person scaled), Fwd: bore direction, Right: gun right,
	 * Scale: first-person depth scale of the gun (sizes near the gun), TruePos: the real muzzle (light / gas origin).
	 */
	void Muzzle(const FBRGunDef& Gun, const FVector& VisPos, const FVector& Fwd, const FVector& Right, float Scale, const FVector& TruePos, bool bOwner);

	/** Ejects a case (StartScale: grows to 1 over the first 0.15 s, for cases leaving a first-person gun). */
	void EjectCase(const FBRGunDef& Gun, const FVector& Pos, const FQuat& Rot, const FVector& Vel, const FVector& SpinDegS, float StartScale, bool bLive);

	/** Bullet impact FX + decal by surface. Dir: bullet direction, EnergyJ: impact energy (sizes), DistM: from the shooter. */
	void Impact(EBRSurface Surface, const FVector& Pos, const FVector& Normal, const FVector& Dir, float DistM, float EnergyJ);

	/** Surface of a world hit (material / actor names; landscape = dirt near the berms, grass elsewhere). */
	static EBRSurface ClassifyHit(const FHitResult& Hit);

	/** 3D one-shot with the far-field attenuation (distance + air absorption low-pass). Volume / pitch multipliers. */
	void Play3D(const FString& SoundPrefix, const FVector& Pos, float Volume = 1.0f, float Pitch = 1.0f, float DelayS = 0.0f, bool bNear = false);

	/** Own gunshot audio: report layers (2D close), tail, brake blast, echoes from the traced reflectors around Eye. */
	void Gunshot(const FBRGunDef& Gun, const FVector& EyePos, const FVector& Fwd);

	/** Supersonic crack heard from the shooter's position (bullet passing the side berms). */
	void SupersonicCrack(const FVector& Pos, float DelayS, float Volume);

	// ─── round 3 ─────────────────────────────────────────────────────────────────────────────────────────────────────
	/**
	 * Vapour trail ("trace") of a supersonic bullet over the segment it flew this frame: a thin additive ribbon piece that
	 * fades; width grows with distance so it stays ~2 px wide in the current view (ViewPixelRad). Heavy = .50 BMG.
	 */
	void BulletTrail(const FVector& From, const FVector& To, float Mach, bool bHeavy);
	/** Angular size of one pixel of the view that matters now (the scope image when scoped), rad. Set by the character. */
	float ViewPixelRad = 0.0015f;
	/** LEAD: set while SURFACE draws the impact marks (BRDamageSurface), so the legacy Impact() adds no decal of its own. */
	bool bSuppressDecals = false;
	/** Hearing: muffled ambience + tinnitus after loud shots (0..1, decays). */
	float GetEarStrain() const { return Ears; }

	/** Creates the FX host / materials now (call at BeginPlay so the first shot does not wait for them). */
	void Preload();

	/** Muzzle-flash layer components (hidden from the scope capture: a flash 40 cm from the eye would fill a 2-degree view). */
	void GetFlashComponents(TArray<UPrimitiveComponent*>& Out);

	/** Wind / birds loops (2D). Idempotent. */
	void StartAmbience();

	/** Clears brass / decals / particles. */
	void ClearAll();

	int32 GetParticleCount() const { return Parts.Num(); }
	int32 GetBrassCount() const { return Brass.Num(); }

	/** Debug / offscreen stills: hold the muzzle flash (frames) and allow a fixed sim step. */
	float DebugHoldFlash = 0.0f;
	void StepForTest(float Seconds, float Dt = 1.0f / 60.0f);

	// ─── destruction FX API (agent FXTEST; used by Destruction/BRDestructionFx.cpp) ─────────────────────────────────────
	// W2 VFX: KPuff / KHaze = forward-lit (per-pixel VSM shadowed) dust flipbooks of /Game/BRDestruction/VFX (fall back to
	// the volumetric-lit smoke when that content is missing; br.vfx.DustLit 0 = the volumetric A/B variant).
	enum EKind : uint8 { KFlashSide, KFlashFront, KFlashStar, KBurst, KBrake, KTongue, KSpark, KSmoke, KDust, KChunk, KTrail, KPowder, KPuff, KHaze, KNum };
	/** One particle burst (units: m, m/s, s; GroundZ / Wind in cm). Emitted in a frame X = Right, Y = Up, Z = Dir. */
	struct FEmit
	{
		uint8 Kind = KSmoke;
		int32 Count = 1;
		float Life = 1.0f, LifeRand = 0.4f;
		int32 DirMode = 0;          // 0 cone about Dir, 1 both sides about +-Right, 2 radial in the plane perp. to Dir
		float Spread = 0.3f, ElevMin = 0.0f;
		FVector Lift = FVector::ZeroVector;   // added to the unit direction (frame: X Right, Y Up, Z Dir)
		float SpeedMin = 1.0f, SpeedMax = 5.0f, SpeedPow = 1.0f;   // m/s
		float Size0 = 0.05f, Size1 = 0.5f, SizePow = 0.5f, SizeRand = 0.3f;   // m
		float Spin = 0.5f;
		float Drag = 4.0f, DragLate = -1.0f, Buoy = 0.0f, Grav = 0.0f;
		float PosJitter = 0.0f;     // m
		float Stretch = 0.0f;
		float GroundZ = -1e9f;      // cm
		FLinearColor C0 = FLinearColor::White, C1 = FLinearColor::White;
		float Alpha = 1.0f, FadeIn = 0.02f, FadePow = 1.5f, Frame0 = 0.0f, FramePow = 0.7f;
		FVector Wind = FVector::ZeroVector;   // cm/s
		// FXTEST additions
		float StickLen = 0.0f;      // m: > 0 = a tumbling stick (splinter / shard sliver) of this length (axial quad, Size = width)
		float StickSpin = 12.0f;    // rad/s tumble rate of sticks
		float Flutter = 0.0f;       // m/s^2 lateral sway (paint flakes, paper, leaves)
		float Twinkle = 0.0f;       // 0..1 glint modulation (glass, mica)
		float Bounce = 0.2f;        // vertical restitution at the ground
		float ColorRand = 0.0f;     // per-particle brightness jitter (+-)
	};
	/** Emits a burst now (creates the host on first use). */
	void EmitFx(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& Right);
	/** A continuous trickle (sand from a sandbag, air from a tyre): Rate particles / s decaying with Tau, for DurS seconds. */
	void AddStream(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& Right, float RatePerS, float DurS, float TauS);
	/** Deferred decal (projected along -Normal). Returns it so the caller can set MID parameters. */
	class UDecalComponent* SpawnDecal(class UMaterialInterface* M, const FVector& Pos, const FVector& Normal, float SizeCm, float DepthCm, int32 SortOrder = 0);
	/** Classic per-surface decal (wood / concrete textured, dirt / steel procedural). */
	void AddSurfaceDecal(EBRSurface S, const FVector& Pos, const FVector& Normal, float SizeCm) { AddDecal(S, Pos, Normal, SizeCm); }
	/** Brief impact light (lead flash, sparks). */
	void FlashImpactLight(const FVector& Pos, float RadiusCm, float Candelas, const FLinearColor& Color);
	/** Wind (cm/s) / ground height below a point (cm, -1e9 if none) / listener / pixel footprint scale. */
	FVector GetWind(const FVector& P) const { return WindAt(P); }
	float GetGroundBelow(const FVector& P, float MaxDropCm) const { return GroundBelow(P, MaxDropCm); }
	FVector GetListenerPos() const { return ListenerPos(); }
	float GetPixScale(float DistCm, float MaxK) const { return PixScale(DistCm, MaxK); }
	/** Rate limiter for debris contact sounds: false when too many recently or one played within RadiusCm / MinGapS. */
	bool AllowContactSound(const FVector& Pos, float MinGapS, float RadiusCm, int32 MaxPerSecond);
	/** Pushes the particle state to the ISMs now (after a batch of EmitFx). */
	void FlushFx() { if (LastFlushFrame != GFrameCounter) { LastFlushFrame = GFrameCounter; Render(); } }   // W2 VFX: once per frame (a bullet through 6 slats = 1 push)
	int32 GetStreamCount() const { return Streams.Num(); }
	int32 GetDecalCount() const { return Decals.Num(); }

	// ─── W2 VFX: tier 1 = mesh-particle debris (Weapon/BRFxSubsystemVfx.cpp) ────────────────────────────────────────────
	// Real 3D chips / splinters / shards / flakes / clods / slivers (opaque lit -> correct in sun and shade, Lumen + VSM),
	// simulated on a worker thread (one frame behind the game thread): gravity, size-dependent drag, wind (flakes), tumbling,
	// collision with the struck surface plane + a height field sampled around the impact (async traces), restitution /
	// friction per material, settling flat on the ground, persistence, dithered fade-out. Caps: br.vfx.MaxDebris.
	enum EDebrisFamily : uint8 { DChip, DSplinter, DShard, DFlake, DClod, DSliver, DNumFamilies };
	struct FDebrisEmit
	{
		uint8 Family = DChip;
		int32 Count = 1;
		float SizeCm = 1.0f, SizeRand = 0.5f, SizePow = 1.0f;   // longest extent; SizePow > 1 = mostly small, few big
		float SpeedMin = 1.0f, SpeedMax = 5.0f, SpeedPow = 1.5f;   // m/s
		float Spread = 0.6f;                 // cone half angle (rad) about Dir
		FVector Lift = FVector::ZeroVector;  // added to the unit direction (world)
		float SpinMin = 4.0f, SpinMax = 30.0f;   // rad/s
		float DragK = 1.0f;                  // x the physical quadratic drag (from size, shape and Density)
		float Density = 2000.0f;             // kg/m^3 of the fragments (drag / terminal velocity)
		FName Sound;                         // landing tick bank (Play3D prefix, "" = silent)
		float Restitution = 0.3f, Friction = 0.5f;
		float FlightLife = 6.0f;             // s before an unsettled piece is removed
		float RestLife = 25.0f, LifeRand = 0.35f;   // s a settled piece stays (then fades)
		FLinearColor Color = FLinearColor(0.3f, 0.3f, 0.3f);
		float ColorRand = 0.15f;
		float Roughness = 0.85f, Metallic = 0.0f, Specular = 0.5f;
		float Heat = 0.0f, HeatDecay = 3.0f; // emissive glow (hot spall), cooling per s
		float Flutter = 0.0f;                // m/s^2 lateral sway (paint / paper / leaves): also strong drag + wind
		float PosJitterCm = 0.5f;
	};
	/** Collision context for an impact / break: the struck surface plane (P, N; valid within PlaneRadiusCm) + a height field
	 *  of GridN x GridN downward async traces over +-GridHalfCm (top surfaces: ground, table tops, sandbags). Reused for
	 *  nearby impacts. Returns a handle for EmitDebris. */
	int32 MakeCollisionContext(const FVector& P, const FVector& N, float PlaneRadiusCm, float GridHalfCm, float FallbackGroundZ);
	/** Emits mesh debris from Origin along Dir (unit) using collision context Ctx (-1 = fallback ground only). */
	void EmitDebris(const FDebrisEmit& E, const FVector& Origin, const FVector& Dir, int32 Ctx);
	/** Tier-4 hand-off for PIPE: small pieces (or a blast's fragments) as mesh particles instead of rigid bodies. Colour /
	 *  family / restitution from the material's fx.json profile (debris.*); VelCms = initial velocity, Count pieces of ~SizeCm. */
	void SpawnDebrisParticles(FName MaterialId, uint8 Archetype, const FVector& PosCm, const FVector& VelCms, float SizeCm, int32 Count);
	int32 GetDebrisCount() const { return DebrisLive; }
	/** Lingering haze in the volumetric fog (lit by the sun with real VSM shadows -> shafts through holes). Radius cm. */
	void AddFogBlob(const FVector& P, float Radius0Cm, float Radius1Cm, float LifeS, float Density, const FLinearColor& Albedo);
	/** Profiling: last frame's VFX game-thread ms (sim join + ISM push), worker ms, sprite render ms. */
	void GetVfxTimings(float& OutGtMs, float& OutWorkerMs, float& OutSpriteMs, int32& OutCtx) const;
	/** Waits for the debris worker and removes every debris piece / fog blob. */
	void ClearDebris();

private:
	// W2 VFX debris internals (BRFxSubsystemVfx.cpp)
	struct FCollCtx;
	struct FDebris;
	struct FDebrisMesh { float Ext = 10.0f, HalfThin = 2.0f, HalfLong = 5.0f; FVector FlatAxis = FVector::UpVector; int32 Ism = -1; };
	struct FDebrisState;
	struct FFogBlob { FVector P = FVector::ZeroVector; float R0 = 50.0f, R1 = 200.0f, Age = 0.0f, Life = 10.0f, Density = 0.5f; int32 Comp = -1; };
	bool EnsureDebrisHost();
	void TickDebris(float Dt);
	void TickFog(float Dt);
	void ApplyDustLighting();
	TSharedPtr<FDebrisState, ESPMode::ThreadSafe> DebrisState;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> DebrisIsm;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> FogComps;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> FogMids;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> DustMats;   // [puff pp, haze pp, puff vol, haze vol]
	TArray<FDebrisMesh> DebrisMeshes;
	TArray<int32> FamilyMeshes[DNumFamilies];
	TArray<FFogBlob> FogBlobs;
	int32 DebrisLive = 0;
	bool bDebrisHostFailed = false;
	int32 DustLitApplied = -1;
	float VfxGtMs = 0.0f, VfxWorkerMs = 0.0f, SpriteMs = 0.0f;
	TArray<int32> IsmUsed;   // instances allocated per sprite ISM (grow-only, unused = zero scale)
	float IsmShrinkT = 0.0f;
	uint64 LastFlushFrame = 0;

private:
	struct FPart
	{
		FVector P = FVector::ZeroVector, V = FVector::ZeroVector;
		float Age = 0.0f, Life = 1.0f;
		float Size0 = 1.0f, Size1 = 1.0f, SizePow = 0.5f;
		float Rot = 0.0f, RotV = 0.0f;
		float Drag = 0.0f, DragLate = -1.0f, Buoy = 0.0f, Grav = 0.0f;
		FVector Wind = FVector::ZeroVector;
		FLinearColor C0 = FLinearColor::White, C1 = FLinearColor::White;
		float Alpha = 1.0f, FadeIn = 0.02f, FadePow = 1.5f;
		float Frame0 = 0.0f, FramePow = 0.7f;
		float Stretch = 0.0f;       // s: streak length = max(size, speed * stretch)
		float AxisLen = 0.0f;       // > 0: axial quad of fixed length along Axis (flames / jets)
		FVector Axis = FVector::ForwardVector;
		float Pivot = 0.5f;
		float GroundZ = -1e9f;
		float Cell = 0.0f;
		uint8 Kind = KSmoke;
		bool bFlash = false;        // lives exactly DebugHoldFlash or its frames
		int32 Frames = 0;
		// FXTEST: tumbling sticks, flutter, glints
		FVector SpinAxis = FVector::ZeroVector;
		float StickSpin = 0.0f;
		float Flutter = 0.0f;
		FVector FlutterDir = FVector::ZeroVector;
		float Twinkle = 0.0f;
		float Bounce = 0.2f;
		bool bLanded = false;
	};
	struct FStream
	{
		FEmit E;
		FVector P = FVector::ZeroVector, Dir = FVector::ForwardVector, Right = FVector::RightVector;
		float Rate = 0.0f, Dur = 0.0f, Tau = 1.0f, Age = 0.0f, Acc = 0.0f;
	};
	struct FContactRec { FVector P; double T; };
	struct FBrass
	{
		FVector P = FVector::ZeroVector, V = FVector::ZeroVector;
		FQuat Q = FQuat::Identity;
		FVector W = FVector::ZeroVector;   // deg/s, local
		float Age = 0.0f, Scale0 = 1.0f, LastSound = -1.0f;
		int32 Mesh = 0, Sounds = 0, Rolls = 0;
		bool bRest = false;
		FString Sound;
	};

	bool EnsureHost();
	void Emit(const FEmit& E, const FVector& Origin, const FVector& Dir, const FVector& Right);
	void AddFlashQuad(uint8 Kind, const FVector& Pos, const FVector& Axis, float LenCm, float WidCm, float Pivot, const FLinearColor& C, float Alpha, float Cell, float Life);
	void AddDecal(EBRSurface S, const FVector& Pos, const FVector& Normal, float SizeCm);
	void UpdateParticles(float Dt);
	void UpdateBrass(float Dt);
	void Render();
	FVector WindAt(const FVector& P) const;
	float GroundBelow(const FVector& P, float MaxDropCm, EBRSurface* OutSurface = nullptr) const;
	USoundAttenuation* Attenuation(bool bNear);
	FVector ListenerPos() const;

	UPROPERTY(Transient) TObjectPtr<AActor> Host;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Ism;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> BrassIsm;
	UPROPERTY(Transient) TArray<TObjectPtr<UStaticMesh>> BrassMeshes;
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> MuzzleLight;
	UPROPERTY(Transient) TObjectPtr<UPointLightComponent> ImpactLight;
	UPROPERTY(Transient) TObjectPtr<USoundAttenuation> AttFar;
	UPROPERTY(Transient) TObjectPtr<USoundAttenuation> AttNear;
	UPROPERTY(Transient) TArray<TObjectPtr<UAudioComponent>> Ambience;
	UPROPERTY(Transient) TArray<TObjectPtr<class UDecalComponent>> Decals;
	/** Destruction decal materials + sound waves kept loaded (Preload): no synchronous load on the first hit. */
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Preloaded;
	TArray<FPart> Parts;
	TArray<FStream> Streams;
	TArray<FContactRec> Contacts;
	TArray<FBrass> Brass;
	void UpdateStreams(float Dt);
	TArray<FString> BrassMeshPaths;
	/** Pixel-footprint scale at a distance: how many times bigger than ~0.8 cm one pixel is there (1..MaxK). */
	float PixScale(float DistCm, float MaxK) const;
	void UpdateEars(float Dt);
	void Tinnitus(float Strength);
	float Ears = 0.0f, DuckT = 10.0f, DuckDepth = 0.0f;
	double LastTinnitus = -100.0;
	UPROPERTY(Transient) TObjectPtr<UAudioComponent> TinnitusComp;
	float LightT = -1.0f, LightPeak = 0.0f, ImpactLightT = -1.0f;
	int32 LightFrames = 0;
	double LastShotTime = -100.0;
	int32 RapidN = 0;
	int32 BrassSoundsThisFrame = 0;
	bool bHostFailed = false;
	FRandomStream Rng = FRandomStream(1234);
};
