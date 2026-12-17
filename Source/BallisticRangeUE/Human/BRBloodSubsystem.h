// W4 BLOOD: world blood (report phase 4). Owned by BLOOD. One per game world.
//
//  SPATTER   two populations per wound (back-spatter from the entry ~24 m/s in a hollow cone, forward spatter from the
//            exit ~47 m/s, mist, tail splash, muzzle mist for contact shots), drag Cd(Re) + large-drop correction + dense
//            cloud factor (BRBloodPhysics). Visual drops: CPU sim (ParallelFor) against a per-burst height grid, rendered
//            as instanced translucent drops (pixel-footprint scaled, opacity area-preserving); landings -> dots in the world
//            blood render target. Tens of "stain drops" per hit use real line traces: landing -> Weber-gated stain decal
//            (ellipse width / length = sin angle, spines / satellites / tail, absorbent soft blobs) from a global decal pool.
//  BLEEDING  UBRBloodComponent hands drops / parcels (arterial spurts, drips) here; landings feed pools.
//  POOLS     Laan spreading toward V / h_eq over 15-30 min, soil infiltration, evaporation, drying and Bremmer HbO2 ageing
//            (shader, from the MPC "BloodTime"); serum fringe > 10 mL after clot onset.
//  ZONES     world-space blood render targets (RGBA16F: coverage, deposit time, thickness, wet) projected by one decal each.
// Console: br.blood.TestWound <bone> <calibre> [entry|both] [arterial|venous|none] [targetIndex], br.blood.Stats, br.blood.Clear, br.blood.Age <minutes>, br.blood.SpatterTest [n], br.blood.SeamTest, br.blood.SplatBench [n].
#pragma once
#include "CoreMinimal.h"
#include "Human/BRBloodPhysics.h"
#include "Subsystems/WorldSubsystem.h"
#include "WorldCollision.h"
#include "BRBloodSubsystem.generated.h"

class UDecalComponent;
class UMaterial;
class UMaterialExpression;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UMaterialParameterCollection;
class UTextureRenderTarget2D;
class UTexture2D;
class USkinnedAsset;
class FJsonObject;
namespace BRBlood { struct FPosMap; struct FBakeInput; }

/** Volume accounting per bleeding source (br.blood.Stats; the pool-follows-vitals test). */
struct FBRBloodLedger
{
	double EmittedMl = 0.0;     // integral of Vitals.ExternalBleedMlMin
	double OnBodyMl = 0.0;      // skin film + clothing soak
	double InFlightMl = 0.0;    // drops / parcels in the air
	double StainMl = 0.0;       // landed as stains / dots
	double PoolMl = 0.0;        // landed into pools (pools then absorb / evaporate it)
	double LostMl = 0.0;        // fell off the world / culled
	double SpatterMl = 0.0;     // impact spatter (not part of the bleed; WOUND's vitals do not include it)
	double RunoffMl = 0.0;      // impact fluid that has left the wound, separate from pressure-driven flow
	double PartDrainMl = 0.0;   // blood draining out of GORE's severed parts (their own contents, not the circulation)
	int32 Drops = 0, Parcels = 0;
};

UCLASS()
class BALLISTICRANGEUE_API UBRBloodSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	static UBRBloodSubsystem* Get(const UObject* WorldContext);
	/** Editor helper for the content scripts (Python: unreal.BRBloodSubsystem.connect_pixel_depth_offset): wires Expression's
	 *  named output (e.g. MF_BRB_SkinLayers' "PixelDepthOffset") to Material's Pixel Depth Offset input, which the 5.8 Python
	 *  MaterialProperty enum cannot address. Returns a short report. */
	UFUNCTION(BlueprintCallable, Category = "BRBlood")
	static FString ConnectPixelDepthOffset(UMaterial* Material, UMaterialExpression* Expression, const FString& OutputName);
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRBloodSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }
	virtual void Deinitialize() override;

	/** blood.json (hot reload ~1 s); plain data for workers. */
	const BRBlood::FConfig& Cfg();
	TSharedPtr<FJsonObject> Raw();
	void OnRawChanged();   // W11: after an in-memory edit of Raw() (br.blood.Set)
	FName SurfaceNameOf(const FHitResult& H) const { return SurfaceOf(H); }   // W5: console helper
	double Num(const TCHAR* Path, double Def);

	enum ESpatterKind : uint8 { SpBack = 0, SpForward = 1, SpMuzzle = 2 };
	struct FSpatterReq
	{
		FVector OriginCm = FVector::ZeroVector;
		FVector Axis = FVector::ForwardVector;     // unit: reversed shot axis (back) / shot axis (forward) / toward the muzzle
		uint8 Kind = SpBack;
		float CountScale = 1.f;                    // energy x region x clothing (component computes)
		float SpeedScale = 1.f;
		float TissueScale = 0.f;                   // W5: forward spatter of high-energy exits carries tissue flecks (0 = none, 1 = ~14 flecks)
		float PuffK = 1.f;                         // W11: mist puff scale multiplier (cranial bursts)
		float VisualK = 1.f;                       // W11: visual drop cap multiplier (cranial bursts)
		FVector BaseVelCms = FVector::ZeroVector;  // body velocity at the wound
		TWeakObjectPtr<AActor> Ignore;
		int32 Ledger = -1;
	};
	/** Emits one spatter burst (visual drops + stain drops + mist puff). */
	void EmitSpatter(const FSpatterReq& R);
	/** A bleeding drop / parcel (world cm, cm/s; DiamM = rendered drop size; VolumeMl = what lands). Real traces. */
	void EmitBleedDrop(const FVector& PosCm, const FVector& VelCms, float DiamM, float VolumeMl, AActor* Ignore, int32 Ledger, uint8 Kind);
	/** Visual-only drops of a stream (no stain, no volume). */
	void EmitVisualDrop(const FVector& PosCm, const FVector& VelCms, float DiamM, AActor* Ignore);
	/** Volume straight into a pool at a ground point (drips that already landed, tests). */
	void AddPoolVolume(const FVector& PosCm, const FVector& Normal, float Ml, FName Surface, int32 Ledger);

	int32 NewLedger();
	FBRBloodLedger* Ledger(int32 Id) { return Ledgers.IsValidIndex(Id) ? &Ledgers[Id] : nullptr; }

	/** Bind-pose position map of one UV0 atlas (meshes + material slots; bake starts on the first call with this Key,
	 *  shared by every target with the same variant; false until ready). */
	bool GetPosMap(const TArray<BRBlood::FBakeInput>& Inputs, const FString& Key, TSharedPtr<BRBlood::FPosMap, ESPMode::ThreadSafe>& OutMap, UTexture2D*& OutTex, int32 Res);
	UMaterialInterface* LoadMat(const TCHAR* Key);   // render.<Key> path from blood.json (cached)
	/** Shader clock (MPC "BloodTime"): world seconds + ageing offset (br.blood.Age). */
	double BloodTime() const;
	float GetBudgetScale() const;
	/** Finishes the blood materials' shader compilation (uncooked game) - call when the first target spawns. */
	void WarmUp();

	void ClearAll();
	/** Integrates the pools over Seconds of skipped time (br.blood.Age). */
	void AdvancePools(double Seconds);
	struct FStats
	{
		int32 LiveDrops = 0, LiveStainDrops = 0, Decals = 0, Pools = 0, Zones = 0, ZoneDotsLastFrame = 0;
		int32 LiveMist = 0;   // W11: settling mist drops (invisible: Bright 0)
		double PoolMl = 0.0, PoolAreaM2 = 0.0;
		float SimMs = 0.f, RenderMs = 0.f, TraceMs = 0.f, LastSpatterMs = 0.f;
		int32 TracesLastFrame = 0, TracesAsync = 0;   // W11 BLOOD: landing traces requested last frame (async = off the game thread)
		float SimMaxMs = 0.f, TraceMaxMs = 0.f;        // W11 BLOOD: worst worker step / trace pass since the last stats print
		int32 TracesMax = 0;
		float LandMs = 0.f, LandMaxMs = 0.f;          // W11: time in Land() (stains / decals / dots / body splats) this frame / peak
		int32 DecalsNewMax = 0, DecalsNew = 0;        // W11: stain decals created (NewObject + register) this frame / peak
		int32 LandsMax = 0, HeldMax = 0;              // W11: traced landings processed / held over in one frame (peak)
		float TickMs = 0.f, TickMaxMs = 0.f;          // this subsystem's whole tick (now / max since the last stats print)
		float FrameMs = 0.f, FrameMaxMs = 0.f;        // world frame time (EMA / max since the last stats print)
		int32 LastSpatterVisual = 0, LastSpatterStain = 0;
		int32 LandWall = 0, LandFloor = 0, LandBody = 0, LandTissue = 0;   // W5: where traced spatter drops landed (since the last ClearAll)
	};
	FStats GetStats() const { return Stats; }
	void ResetPeaks() { Stats.TickMaxMs = 0.f; Stats.FrameMaxMs = 0.f; Stats.SimMaxMs = 0.f; Stats.TraceMaxMs = 0.f; Stats.TracesMax = 0; Stats.LandMaxMs = 0.f; Stats.DecalsNewMax = 0; Stats.LandsMax = 0; Stats.HeldMax = 0; }
	FString DescribePools() const;

	// test hooks (BRBloodTest / console)
	struct FLanding { FVector PosCm; FVector OriginCm; uint8 Pop; float DiamM; float StainMm; bool bStain; };
	TArray<FLanding>* RecordLandings = nullptr;   // when set, every landing is appended (spatter acceptance test)

private:
	struct FLive
	{
		BRBlood::FDrop D;
		FVector PrevCm = FVector::ZeroVector;
		uint8 Kind = 0;             // 0 visual, 1 stain (trace), 2 bleed parcel (trace), 3 drip (trace)
		int32 Ctx = -1;
		int32 Ledger = -1;
		TWeakObjectPtr<AActor> Ignore;
		float Bright = 1.f;
		bool bDead = false;
		bool bLanded = false;
		FVector HitCm = FVector::ZeroVector, HitN = FVector::UpVector;
		FTraceHandle Trace;         // W11 BLOOD: async landing trace requested last frame (spatter.asyncTraces)
		FVector TraceFromCm = FVector(0, 0, -1e9);   // W11: start of the next traced segment (spatter.traceStride > 1 skips frames)
		TSharedPtr<FHitResult> HeldHit;              // W11: a found landing waiting for the per-frame landing budget (spatter.landPerFrame)
	};
	struct FCtx
	{
		FVector2D Min = FVector2D::ZeroVector;
		float Step = 50.f;          // cm
		int32 N = 9;
		TArray<float> Z;            // cm, -1e9 = no ground
		TArray<FVector3f> Nrm;
		TArray<uint8> Surf;
		double T = 0.0;
		TArray<FTraceHandle> PendingTraces;   // W11: async ground traces (spatter.asyncTraces), resolved in a later frame
		uint64 ReqFrame = 0;
		bool bPending = false;
		bool Covers(const FVector& P, float Margin) const;
		bool Ground(const FVector2D& P, float& OutZ, FVector3f& OutN, uint8& OutSurf) const;
	};
	struct FStainDecal
	{
		TObjectPtr<UDecalComponent> Decal;
		double T = -1.0;            // deposit time (shader clock)
		double FadeStart = -1.0;
		FVector Pos = FVector::ZeroVector, N = FVector::UpVector;
		float VolumeMl = 0.f, Thick = 0.f, LenCm = 0.f, WidCm = 0.f, Cell = 0.f;
		float CodeR = 0.f, Alpha0 = 1.f;   // W11: the DecalColor R / A written at deposit (the fade keeps them: it dropped the soft flag)
		float PhysK = 1.f, LodK = 1.f;     // W11: physical / drawn size, and the scale the CPU size LOD applies now (stains.sizeLod 2)
		bool bFree = true;
	};
	struct FDot { FVector2D UV; float RadiusUV; float Thick; float Alpha; };
	struct FZone
	{
		FVector2D Min = FVector2D::ZeroVector;
		float Size = 400.f, Z = 0.f;
		TObjectPtr<UTextureRenderTarget2D> RT;
		TObjectPtr<UDecalComponent> Decal;
		TObjectPtr<UMaterialInstanceDynamic> Mid;
		TArray<FDot> Pending;
	};
	struct FPool
	{
		FVector Pos = FVector::ZeroVector, N = FVector::UpVector;
		FName Surf;
		BRBlood::FPoolState S;
		double PendingMl = 0.0;
		double T0 = 0.0;
		TObjectPtr<UDecalComponent> Decal;
		float LastRadius = 0.f;
		float DownhillSlope = 0.f;   // W5: tan(slope) of the surface under the pool (stretch along the downhill direction)
		int32 Ledger = -1;
	};
	struct FMapEntry
	{
		TSharedPtr<BRBlood::FPosMap, ESPMode::ThreadSafe> Map;
		TObjectPtr<UTexture2D> Tex;
	};

	bool EnsureHost();
	void LoadCfgIfChanged();
	int32 MakeCtx(const FVector& OriginCm, float HalfCm);
	void SimDrops(float Dt);
	void Land(FLive& L, const FHitResult* Hit, uint8 SurfIdx, const FVector& PosCm, const FVector& N);
	void AddStain(const FVector& PosCm, const FVector& N, const BRBlood::FStain& St, const BRBlood::FSurface& S, uint8 Kind, bool bTissue = false);
	void AddDot(const FVector& PosCm, float StainDiamM, float ThickM, float Alpha);
	int32 FindOrMakeZone(const FVector& PosCm, bool bMake);
	void FlushZones();
	void TickPools(float Dt);
	void RenderDrops();
	UDecalComponent* MakeDecal(UMaterialInterface* M, int32 Sort, bool bHidden = false);
	FName SurfaceOf(const FHitResult& Hit) const;
	FName SurfaceOfUncached(const FHitResult& Hit) const;
	uint8 SurfIndex(FName S) const;

	BRBlood::FConfig Config;
	TSharedPtr<FJsonObject> Json;
	FDateTime Stamp;
	double LastCheck = -10.0;
	FRandomStream Rng = FRandomStream(9241);

	UPROPERTY(Transient) TObjectPtr<AActor> Host;
	UPROPERTY(Transient) TObjectPtr<UInstancedStaticMeshComponent> DropIsm;
	UPROPERTY(Transient) TObjectPtr<UMaterialParameterCollection> Mpc;
	UPROPERTY(Transient) TArray<TObjectPtr<UObject>> Keep;
	TMap<FString, TWeakObjectPtr<UMaterialInterface>> MatCache;
	mutable TMap<TPair<const void*, const void*>, FName> SurfCache;   // W11: (component, phys material) -> stain surface (per landing string work)
	mutable double SurfCacheT = 0.0;
	TArray<FLive> Live;
	TArray<FCtx> Ctxs;
	TArray<FStainDecal> Stains;
	int32 StainCursor = 0;
	TArray<FZone> Zones;
	TArray<FPool> Pools;
	TArray<FBRBloodLedger> Ledgers;
	TMap<FString, FMapEntry> Maps;
	int32 IsmUsed = 0;
	bool bHostFailed = false;
	bool bWarm = false;
	FStats Stats;
	float PoolTickT = 0.f;
public:
	double AgeOffsetS = 0.0;
};
