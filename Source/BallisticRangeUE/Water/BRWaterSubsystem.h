// Lake + water physics (agent LAKE owns Water/**; may ADD members, keep this public API).
//
// The lake sits in the firing lane between the 100 m and 300 m target lines (UE X 112..288 m, Y -22..+44 m, still water
// surface Z = LevelCm); its basin is carved into the range landscapes (ue_scripts/lake/carve.py). Water exists wherever
// the landscape is below LevelCm inside the lake box. Everything here is runtime: once the terrain has streamed in, the
// subsystem samples the lake bed, spawns ABRLakeActor (tag "BRLake": surface / underside / shore decal / underwater PP)
// and runs
//   - a CPU wave simulation (25 cm, damped wave equation with depth-limited speed; explosion waves run up the shore),
//   - analytic bullet / drop ripple rings (32 at once, evaluated in the water material),
//   - bullet entry physics (critical-angle ricochet, deceleration / break-up under water, splash, sound by distance),
//   - buoyancy (Archimedes from submerged volume with waves, drag, damping, entry splash) for registered floaters,
//   - wading (speed loss, leg splashes) and the underwater camera state,
//   - landscape grass exclusion boxes over the water.
// Console / test: br.water.* commands and -BRWaterTest (BRWaterTest.cpp).
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Engine/EngineBaseTypes.h"
#include "Destruction/BRDestructionTypes.h"
#include "Water/BRWaterFx.h"
#include "BRWaterSubsystem.generated.h"

class UPrimitiveComponent;
class ABRLakeActor;
class USoundAttenuation;
class UBRWaterSubsystem;

struct FBRWaterResponse
{
	bool bHitWater = false;      // the segment entered the water: FX / audio / waves already done
	bool bRicochet = false;      // shallow-angle skip: bullet continues from PointCm with NewDir / NewSpeedMs
	FVector PointCm = FVector::ZeroVector;
	FVector NewDir = FVector::ForwardVector;
	float NewSpeedMs = 0.f;
};

/** Keeps a landscape grass exclusion box registered (ALandscapeProxy::AddExclusionBox is keyed by a UObject). */
UCLASS()
class UBRLakeGrassToken : public UObject
{
	GENERATED_BODY()
};

UCLASS()
class BALLISTICRANGEUE_API UBRWaterSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRWaterSubsystem, STATGROUP_Tickables); }

	/** Called for every bullet segment before the solid hit is processed (FromCm -> ToCm, ToCm clipped at the solid hit). */
	FBRWaterResponse TestBulletSegment(const FVector& FromCm, const FVector& ToCm, const FBRDestHit& Bullet);
	/** Water surface height (with waves) at XY; false if no water there. */
	bool GetSurfaceHeight(const FVector& PosCm, float& OutZCm) const;
	/** Disturbance (explosion, heavy splash): radius cm, strength = vertical speed scale m/s. */
	void AddDisturbance(const FVector& PosCm, float RadiusCm, float StrengthMs);
	/** Debris / fruit that should float or sink. RelDensity: object density / water density (wood 0.6, steel 7.8). */
	void RegisterFloater(UPrimitiveComponent* Component, float RelDensity);
	void Reset();

	// ─── LAKE additions ─────────────────────────────────────────────────────────────────────────────────────────────
	/** Still water surface (world Z, cm; Config/BRData/water.json lake.levelCm, must match carve.py LEVEL). */
	float GetLevelCm() const { return LevelCm; }
	/** Tunable from Config/BRData/water.json (dotted path), Default if missing. Hot-reloaded. */
	float Cf(const TCHAR* Path, float Default) const;
	/** Two-number array tunable [lo, hi] -> random in range / FVector colour. */
	float CfRand(const TCHAR* Path, float Lo, float Hi);
	FLinearColor CfColor(const TCHAR* Path, const FLinearColor& Default) const;
	/** Runtime override of a water.json value (until the file is reloaded): br.water.set render.absorbPerM 0.6,0.3,0.9 */
	void SetConfigValue(const FString& Path, const FString& Value);
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool IsTickableInEditor() const override { return false; }

	bool IsLakeReady() const { return bReady; }
	ABRLakeActor* GetLake() const { return Lake; }
	/** Still-water depth (cm) at XY (level - lake bed); <= 0 = dry or outside the lake. */
	float GetDepthCm(const FVector& PosCm) const;
	/** Lake bed / ground height (world Z cm) at XY from the sampled grid; false outside the lake box. */
	bool GetGroundZ(const FVector& PosCm, float& OutZCm) const;
	/** Water box (XY of the lake, Z = level -4 m .. +2 m). */
	FBox GetLakeBox() const;
	/** Wave sim: adds vertical velocity DVms (m/s, + = up) in a gaussian of RadiusCm around PosCm. */
	void AddSimImpulse(const FVector& PosCm, float RadiusCm, float DVms);
	/** Analytic ripple ring at PosCm (strength ~ 0.2 drop .. 1 rifle .. 3 heavy). */
	void AddRipple(const FVector& PosCm, float Strength);
	float GetSimTime() const { return SimTime; }
	USoundAttenuation* GetAttenuation();
	FBRWaterFx& GetFx() { return Fx; }
	int32 GetFloaterCount() const { return Floaters.Num(); }
	/** Last frame's costs (ms) for the test log. */
	float LastTickMs = 0.0f, LastSimMs = 0.0f, LastFloatMs = 0.0f;
	int32 BulletsTested = 0, BulletsInWater = 0, Ricochets = 0;

	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> KeepAlive;

private:
	struct FFloater
	{
		TWeakObjectPtr<UPrimitiveComponent> Comp;
		float RelDensity = 1.0f;
		float VolumeM3 = 0.0f;
		FVector LocalCenter = FVector::ZeroVector;   // cm, scaled local space
		FVector LocalHalf = FVector(10.0f);          // cm, half extents
		float BaseLinDamp = 0.01f, BaseAngDamp = 0.0f;
		float LastSplash = -10.0f, LastWake = 0.0f;
		float SubFrac = 0.0f;
		bool bWasIn = false;
		bool bInit = false;
	};
	struct FRipple
	{
		FVector2f P;
		float T0 = 0.0f;
		float Strength = 0.0f;
	};

	bool TryInit();
	void LoadConfig();
	void ApplyRenderConfig();
	void StepSim(float Dt);
	void UpdateFloaters(float Dt);
	void UpdatePlayer(float Dt);
	float SimHeightM(float Xcm, float Ycm) const;
	FVector2D SimGradient(float Xcm, float Ycm) const;
	float WindWaveCm(float Xcm, float Ycm) const;
	float GroundBilinear(float Xcm, float Ycm) const;
	void AddGrassExclusion();
	void SpawnShorePlants();
	void CraterSim(const FVector& PosCm, float RadiusCm, float DepthM);

	UPROPERTY(Transient) TObjectPtr<ABRLakeActor> Lake;
	UPROPERTY(Transient) TObjectPtr<USoundAttenuation> Att;
	UPROPERTY(Transient) TArray<TObjectPtr<UBRLakeGrassToken>> GrassTokens;

	TSharedPtr<class FJsonObject> Cfg;
	int32 CfgVersion = -1;
	float LevelCm = -45.0f;
	float BoxX0 = 10600.0f, BoxX1 = 29400.0f, BoxY0 = -3000.0f, BoxY1 = 5200.0f;
	bool bReady = false;
	float InitRetry = 0.0f;
	float SimTime = 0.0f;
	// lake bed grid (50 cm)
	FVector2D GridO = FVector2D::ZeroVector;
	float GridCell = 50.0f;
	int32 GNX = 0, GNY = 0;
	TArray<float> Ground;          // world Z cm
	// wave sim (25 cm)
	FVector2D SimO = FVector2D::ZeroVector;
	float SimCell = 25.0f;
	int32 SNX = 0, SNY = 0;
	TArray<float> SimH, SimV, SimC2, SimDamp;   // m, m/s, (c*c) m2/s2, 1/s
	TArray<uint8> SimWet;
	FIntRect SimActive = FIntRect(0, 0, 0, 0);   // cells being simulated (grows with the waves, empty when calm)
	FIntRect SimDirtyRect = FIntRect(0, 0, 0, 0);   // cells to upload to the texture
	void GrowActive(int32 X0, int32 Y0, int32 X1, int32 Y1);
	float SimIdle = 10.0f;
	bool bSimDirty = false;
	TArray<FRipple> Ripples;
	bool bRipDirty = false;
	TArray<FFloater> Floaters;
	// wind (from UBRShotSubsystem)
	FVector2D WindTo = FVector2D(0.0, -1.0);
	float WindMs = 4.0f, Gust = 0.25f;
	// player
	float WadeT = 0.0f, WadeFactor = 1.0f, CamDepthCm = -1.0f;
	bool bSwimming = false;
	float SavedFlySpeed = 600.0f;
	FVector LastFeet = FVector::ZeroVector;
	FBRWaterFx Fx;
	FRandomStream Rng = FRandomStream(9001);
};
