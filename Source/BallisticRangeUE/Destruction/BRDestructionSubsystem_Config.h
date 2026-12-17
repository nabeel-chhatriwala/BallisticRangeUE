// SUBSTRATE: tunables of the destruction substrate, read from Config/BRData/destruction.json and the SUBSTRATE keys of
// Config/BRData/Materials/classify.json (overrides / ignoreMaterialPrefixes / passThrough). Cached; re-read whenever
// BRData::Version() changes (hot reload). Every field has a code default used when the key is missing.
#pragma once
#include "CoreMinimal.h"
#include "Destruction/BRDestructionTypes.h"

namespace BRDestCfg
{
	constexpr int32 NumArch = 12;

	struct FOverride
	{
		FString Match;
		FName Material;
	};

	struct FCfg
	{
		int32 Version = -1;
		// conversion
		int32 MaxTris = 60000, SyncTris = 9000, MdMaxTris = 9000;
		bool bUseMeshDescription = false;
		float MaxRadiusCm = 4000.f;
		bool LocalOnly[NumArch] = {};
		// shells
		bool ShellArch[NumArch] = {};
		TArray<FString> HollowKw, SolidKw;
		float WoodWallCm = 1.8f, MinSpanCm = 3.f, SpanFactor = 4.f;
		// loose props
		TArray<FString> AnchoredKw;
		float LooseMaxRadiusCm = 160.f, LooseMaxMassKg = 250.f, MinDvMs = 0.25f, LooseLinDamp = 0.05f, LooseAngDamp = 0.15f;
		int32 HullMaxPoints = 32;
		float LooseMaxDepenetrationCmS = 0.f, DebrisMaxDepenetrationCmS = 100.f;
		// debris
		int32 MaxActive = 120, MaxTotal = 400;
		float DebrisMinRadiusCm = 0.5f, VisBlockRadiusCm = 4.f, CcdRadiusCm = 6.f, MaxSpinRadS = 60.f, DebLinDamp = 0.04f, DebAngDamp = 0.1f;
		float ContactMinDvMs = 0.8f, ContactIntervalS = 0.18f, KillZCm = -100000.f;
		// mesh damage budget
		float FrameBudgetMs = 10.f, DamageMaxTrisFactor = 6.f;
		int32 DamageMaxTris = 80000, DamageMaxTrisAbs = 60000;
		// bullet continuation
		float DeflBaseDeg = 0.3f, DeflLossDeg = 5.f, DeflObliqueDeg = 3.f, DeflGlassDeg = 1.5f, DeflMaxDeg = 9.f, MinExitSpeedMs = 25.f, MinDamageJ = 2.f;
		float FallbackK[NumArch] = {0.22f, 0.55f, 26.f, 4.f, 2.5f, 8.f, 5.f, 40.f, 18.f, 15.f, 22.f, 12.f};
		// blast
		float BlastRadiusKPa = 2.f, BlastMaxRadiusM = 150.f, OccludedFactor = 0.35f, ReflImpulseFactor = 2.f, ThrowMinDvMs = 0.4f, ThrowMaxDvMs = 80.f,
		      ThrowUp = 0.35f, DebrisMaxDvMs = 120.f;
		float FailKPa[NumArch] = {1e9f, 100.f, 150.f, 800.f, 1200.f, 4.f, 40.f, 80.f, 400.f, 60.f, 1e9f, 1e9f};
		float AnchoredFailFactor = 3.f, BlastMaxMs = 25.f, BlastDragCd = 1.2f, BlastClearingFactor = 3.f;
		int32 BlastMaxConversions = 40;
		float BlastMinKPa = 6.f;
		// prepare
		TArray<FString> PrepLevels;
		float PrepMinExtCm = 5.f, PrepMinExtVegCm = 12.f;
		bool bSoilFx = false, bLog = true;
		float InteriorAlbedoScale = 1.f;
		// ─── PIPE (wave 2): async cutting pipeline ───
		bool bAsync = true, bProxyNow = true, bLogPipe = true, bLogFrames = true;
		float ApplyBudgetMs = 2.0f;
		int32 MaxAppliesPerFrame = 8, CoalesceMax = 16, QueryTreeMinTris = 2500;
		float CarveRadiusFactor = 0.9f, CarveMaxAngleDeg = 35.f;
		// collision of static replacements
		float CollMinIntervalS = 0.4f, CollTimeoutS = 3.f;
		int32 CollMaxPerFrame = 1, PieceWaitFrames = 6;
		// debris bodies
		int32 MaxBodiesPerFrame = 4, OverflowQueue = 24, MaxBodiesPerJob = 6;
		float DebrisSpawnBudgetMs = 2.f, Restitution = 0.12f, Friction = 0.75f, ParticleRadiusCm = 2.f;
		// pre-conversion (sources + query trees built on workers at level load)
		bool bPre = true;
		float PreMaxDistM = 160.f;
		int32 PreMaxMeshes = 240, PreMaxTotalTris = 900000, PreMaxTris = 40000, PrePerTick = 3;
		// merged meshes split into members at conversion
		bool bMembers = true;
		float MemberMinRadiusCm = 250.f, MemberJoinGapCm = 2.f;
		int32 MemberMin = 2, MemberMax = 64;
		// BRStress integration
		bool bStress = true;
		bool StressArch[NumArch] = {};
		int32 StressIterations = 12;
		float StressHz = 30.f, StressIdleS = 3.f, StressAnchorTraceCm = 20.f, StressMinSizeCm = 40.f;
		float SagMaxDeg = 25.f, SagStiffness = 4000.f, SagDamping = 300.f, SagBreakNm = 6000.f;
		// BRPlastic integration
		bool bPlastic = true;
		bool PlasticArch[NumArch] = {};
		float PlasticSteelMaxCm = 0.6f, PlasticRadiusCm = 30.f, PlasticHz = 30.f;
		int32 PlasticMaxActive = 6;
		// blast fan-out
		float BlastFrontMs = 340.f, BlastBudgetMs = 3.f;
		// ─── CORE (wave 3): infinite destruction ───
		bool bFragments = true;                 // pieces are promoted to full records when hit (else wave-2 terminal debris)
		float HibernateS = 3.f;                 // idle fragment records go back to lightweight FDebris
		int32 MaxPromotionsPerBlast = 24, MaxPromotionsPerFrame = 6;
		float BlastCrushFactor = 4.f;           // a piece below promoteCm is crushed by a blast at blastCrushFactor x its failKPa
		// unified piece budget (FDebris + fragment records + simulating props), x UBRPerfGovernor::GetBudgetScale()
		int32 BudgetAwake = 250, BudgetLive = 1500, BudgetRecords = 200, BudgetVfx = 4000, EvictPerPass = 48;
		float BudgetIntervalS = 0.5f, BudgetMinScale = 0.25f;
		float EvictSizeW = 1.f, EvictAgeW = 0.6f, EvictDistW = 0.6f, EvictViewW = 1.f;   // eviction score weights
		int32 OverflowMaxWaitFrames = 20;
		// wave-3 piece throughput (new keys: the wave-2 debris.* keys keep their meaning for the user's running game)
		int32 FragMaxBodiesPerJob = 16, FragMaxBodiesPerFrame = 6, FragOverflowQueue = 96;
		float FragSpawnBudgetMs = 2.f;
		bool bSoilMeshes = true;
		float CcdTravelFrac = 0.5f;             // pieces moving more than this x their radius per 1/60 s get CCD (no tunnelling)
		float SliverMinCm = 0.15f;              // solid pieces thinner than this are dust (Chaos convex margin)
		// piece physics cost (follow-up round): collision shape, CCD, sleep, solver iterations, mass floor
		float PieceBoxBelowCm = 8.f;            // pieces smaller than this collide as their box (cheap, robust on heightfields)
		float PieceBoxMinHalfCm = 0.6f;         // thinnest box half-extent (thin pieces do not tunnel)
		int32 PieceHullPoints = 16;             // convex hull points of bigger pieces
		// CORE round 3 (QA t_sus_med: a 1 kg blast woke a 600-piece pile, GT waited 25-315 ms on Chaos narrow phase)
		float SmallDebrisCm = 5.f;              // pieces below this radius: object channel Destructible, no contact with each other
		int32 SmallHullPoints = 8;              // convex hull points of those
		float BlastPieceMaxZ = 8.f;             // pieces beyond this scaled distance R / W^(1/3) (m / kg^(1/3)) are not touched by a blast
		float BlastPieceMinDvMs = 1.5f;         // nor pieces the blast would push by less than this (m/s): no wake for a shuffle
		float PostBlastSleepS = 3.f;            // after a blast, for this long, slow pieces are put to sleep every PostBlastSleepIntervalS
		float PostBlastSleepIntervalS = 0.1f;
		float PostBlastSleepCmS = 25.f;         // "slow" then (small debris: x1.5)
		bool bAsyncPieceCook = true;
		// CORE round 4 (QA F1 Medium 1 % low render-thread bound with ~1,600 pieces): per-piece render cost
		float PieceShadowMinCm = 4.f;           // pieces smaller than this (bounding radius) cast no dynamic shadow
		float PieceCullPerCm = 400.f;           // draw distance = max(PieceCullMinCm, this x bounding radius)
		float PieceCullMinCm = 800.f;
		bool bBake = true;                      // settled crumbs (< promoteCm) are merged into one static mesh per cell
		float DfMoveCm = 2.f, DfRestoreAfterS = 10.f;   // round 5: distance-field guard
		int32 DfPerFrame = 3;
		float BakeCellCm = 400.f, BakeSettleS = 2.f, BakeCullCm = 3000.f;
		int32 BakeMaxTrisPerCell = 60000, BakeMaxPerPass = 96, BakeMaxCellUpdatesPerPass = 3;            // piece hulls cooked on a worker; the body (and its velocity) arrive 1-3 frames later
		int32 PieceCcdMode = 2;                 // 0 none, 1 small OR fast (old), 2 small AND fast
		float SleepLinearCmS = 6.f, SleepAngularRadS = 0.4f;   // debris physical material sleep thresholds (engine 1 / 0.05)
		int32 SleepFrames = 4;
		float ForceSleepSpeedCmS = 12.f;        // budget pass: an awake piece slower than this (twice in a row) is put to sleep
		int32 PieceSolverIterations = 4;        // position iterations per piece body (engine 8)
		float MinBodyMassKg = 0.01f;            // physics mass floor of a piece (tiny masses jitter against heavy bodies)
		float GroundCheckS = 0.5f;              // pieces younger than this x 4 are checked for being under the landscape first
		int32 GroundChecksPerPass = 64;
		// recursion: a struck piece small for the deposited energy splits through (whole-piece split along the shot)
		// triangle caps of pieces (keep them small) and of small objects
		int32 PieceCapMin = 1500, PieceCapMax = 12000;
		float PieceCapPerCm2 = 8.f, PieceCapFactor = 2.f;
		int32 ObjectCapMin = 6000;
		float PushMaxDvMs = 25.f;               // one hit / blast never throws a piece faster than this (m/s)
		float PieceNoBodyCollisionBelowCm = 2.5f;
		int32 PieceTuneMask = 0xFF7A;           // br.dest.PiecePhys 1: every tuning except 4 (debris sleep thresholds: churn, A/B 18:48) and 128 (CCD small AND fast: tunnelling, 19:03)   // pieces smaller than this collide with the world only (not other bodies)
		float CcdOffBelowCmS = 300.f;           // CCD of a piece is switched off again below this speed
		// P1 physics guard (QA C7: one 3.8 s + 2.5 s Chaos step with ~650 pieces): a Chaos step longer than PhysGuardStepMs
		// puts the awake pieces slower than PhysGuardCalmCmS to sleep (CCD off); from the 2nd slow step in a row the smallest
		// awake pieces (up to PhysGuardDustMax per step) turn to dust
		float PhysGuardStepMs = 100.f;
		float PhysGuardCalmCmS = 150.f;
		int32 PhysGuardDustMax = 40;
		float PhysGuardMaxSpeedMs = 150.f;      // a piece faster than this (blast debris tops out at blast.debrisMaxDvMs 120) is a runaway: logged + clamped
		// air drag (Chaos has none): pieces faster than AirDragMinMs lose speed like a sphere of their effective radius,
		// dv/dt = -AirDragK * A / m * v^2 (AirDragK = 1/2 rho Cd = 0.6 kg/m3); a 5 g chip thrown at 280 m/s is at ~25 m/s
		// within ~0.3 s instead of flying 1-2 km and landing (CCD, ~150 m/s) half a minute later somewhere in the level
		float AirDragK = 0.6f;
		float AirDragMinMs = 15.f;
		bool bReplacementSimplePhysics = true;  // static replacements: simple shapes of the source for physics, mesh for traces
		float ObjectCapFactor = 4.f;                // soil MESHES (berms) go through the normal pipeline (landscapes: TERRAIN)
		// triangle cap -> decimation
		bool bDecimate = true;
		float DecimateTarget = 0.7f, DecimateLockCm = 6.f;
		float HullShrinkCm = 3.f;          // W12 DEST: collision.hullShrinkCm (loose props: rebuild the hull when the mesh shrank away)
		bool bAdoptedMeshPhysics = true;   // W12 DEST: collision.adoptedMeshPhysics (adopted statics: mesh physics after a lost part)
		bool bPieceHitMaterial = true;     // W12 DEST: classify.pieceMaterials (HitMaterial knows our pieces' materials)
		bool bGroundPatches = true;        // W12 DEST: fragments.groundPatches (terrain-dig patches count as ground for pieces)
		float LostBelowZ = -50000.f;       // W12 DEST: fragments.lostBelowZ (pieces below this z are lost: dust); 0 = off
		TArray<FString> PreloadSkip = {TEXT("M_BRS_Wrap_"), TEXT("MI_BRS_WrapDef")};   // W12 DEST: preload.skipPrefixes
		// W12 DEST: simplifier flags of the over-cap decimation (BRMeshOps::DecimateWith). 4|2|32 = 38: collapsed vertices
		// (+256: no collapse below the cap may move the surface more than DecimateMaxErrorCm: a drum rim stayed a pentagon)
		// stay on an existing vertex (the old 4|2 = 6 placed them at near-singular quadric optima on smooth rims / seams:
		// a steel drum turned into an 18 cm wedge). damage.decimateFlags 6 = the old behaviour.
		int32 DecimateFlags = 294;   // 38 | 256: + the shape envelope below (curved rims stay round)
		float DecimateMaxErrorCm = 0.3f;   // W12 DEST: damage.decimateMaxErrorCm (flag 256 envelope around the input surface)
		// classify.json (SUBSTRATE keys)
		TArray<FOverride> Overrides;
		TArray<FString> IgnoreMatPrefixes, PassBaseMaterials, PassKeywords;
	};

	/** Current tunables (reloaded when the BRData files change). Game thread. */
	const FCfg& Get();
	/** True if Lower contains any of the keywords. */
	bool AnyOf(const FString& Lower, const TArray<FString>& Keywords);
}
