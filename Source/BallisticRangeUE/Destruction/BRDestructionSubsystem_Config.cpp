// SUBSTRATE: Config/BRData/destruction.json + classify.json (SUBSTRATE keys) -> BRDestCfg::FCfg.
#include "Destruction/BRDestructionSubsystem_Config.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRDestCfg, Log, All);

namespace BRDestCfg
{
namespace
{
FCfg GCfg;

void Strings(const TSharedPtr<FJsonObject>& O, const FString& Path, TArray<FString>& Out, bool bLower = true)
{
	const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
	if (!V.IsValid() || V->Type != EJson::Array)
	{
		return;
	}
	Out.Reset();
	for (const TSharedPtr<FJsonValue>& E : V->AsArray())
	{
		if (E.IsValid() && E->Type == EJson::String)
		{
			Out.Add(bLower ? E->AsString().ToLower() : E->AsString());
		}
	}
}

void ArchFlags(const TSharedPtr<FJsonObject>& O, const FString& Path, bool* Flags)
{
	TArray<FString> L;
	const TSharedPtr<FJsonValue> V = BRData::Get(O, Path);
	if (!V.IsValid() || V->Type != EJson::Array)
	{
		return;
	}
	Strings(O, Path, L, false);
	for (int32 I = 0; I < NumArch; ++I)
	{
		Flags[I] = false;
	}
	for (const FString& S : L)
	{
		EBRDestMat A;
		if (BRData::ParseArchetype(S, A))
		{
			Flags[static_cast<int32>(A)] = true;
		}
	}
}

void ArchNumbers(const TSharedPtr<FJsonObject>& O, const FString& Path, float* Values)
{
	const TSharedPtr<FJsonObject> M = BRData::Obj(O, Path);
	if (!M.IsValid())
	{
		return;
	}
	for (const TPair<FString, TSharedPtr<FJsonValue>>& P : M->Values)
	{
		EBRDestMat A;
		if (BRData::ParseArchetype(P.Key, A) && P.Value.IsValid() && P.Value->Type == EJson::Number)
		{
			Values[static_cast<int32>(A)] = static_cast<float>(P.Value->AsNumber());
		}
	}
}

void Load(FCfg& C)
{
	C = FCfg();
	// defaults that are lists
	C.LocalOnly[static_cast<int32>(EBRDestMat::Foliage)] = C.LocalOnly[static_cast<int32>(EBRDestMat::Soil)] = true;
	for (const EBRDestMat A : {EBRDestMat::SheetMetal, EBRDestMat::Glass, EBRDestMat::Plastic, EBRDestMat::Rubber, EBRDestMat::Ceramic, EBRDestMat::Soft})
	{
		C.ShellArch[static_cast<int32>(A)] = true;
	}
	C.HollowKw = {TEXT("barrel"), TEXT("drum"), TEXT("crate"), TEXT("box"), TEXT("can"), TEXT("container"), TEXT("bottle"), TEXT("tank")};
	C.SolidKw = {TEXT("sandbag"), TEXT("cement_bag"), TEXT("plate_stack")};
	C.AnchoredKw = {TEXT("shed"), TEXT("post"), TEXT("pole"), TEXT("fence"), TEXT("wall"), TEXT("slab"), TEXT("roof"), TEXT("frame"), TEXT("stand"), TEXT("barrier")};
	C.PrepLevels = {TEXT("Range_Clutter"), TEXT("Range_Detail"), TEXT("Range_Veg")};
	C.IgnoreMatPrefixes = {TEXT("mi_default"), TEXT("worldgrid"), TEXT("defaultmaterial"), TEXT("mi_br_role_std"), TEXT("m_br_pbr"), TEXT("basicshapematerial")};
	C.PassBaseMaterials = {TEXT("M_BR_Foliage"), TEXT("M_BR_Grass")};
	C.PassKeywords = {TEXT("leaf"), TEXT("leaves"), TEXT("grass"), TEXT("flower"), TEXT("chainlinkwire"), TEXT("decal")};
	for (const EBRDestMat A : {EBRDestMat::Wood, EBRDestMat::Concrete, EBRDestMat::Stone, EBRDestMat::SteelPlate, EBRDestMat::SheetMetal})
	{
		C.StressArch[static_cast<int32>(A)] = true;
	}
	C.PlasticArch[static_cast<int32>(EBRDestMat::SheetMetal)] = true;
	C.PlasticArch[static_cast<int32>(EBRDestMat::SteelPlate)] = true;

	FString Err;
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("destruction.json"), &Err);
	if (J.IsValid())
	{
		auto N = [&J](const TCHAR* P, float D) { return static_cast<float>(BRData::Num(J, P, D)); };
		C.MaxTris = static_cast<int32>(N(TEXT("conversion.maxTris"), C.MaxTris));
		C.SyncTris = static_cast<int32>(N(TEXT("conversion.syncTris"), C.SyncTris));
		C.MdMaxTris = static_cast<int32>(N(TEXT("conversion.meshDescriptionMaxTris"), C.MdMaxTris));
		C.bUseMeshDescription = BRData::Bool(J, TEXT("conversion.useMeshDescription"), C.bUseMeshDescription);
		C.MaxRadiusCm = N(TEXT("conversion.maxRadiusCm"), C.MaxRadiusCm);
		ArchFlags(J, TEXT("conversion.localOnlyArchetypes"), C.LocalOnly);
		ArchFlags(J, TEXT("shells.archetypes"), C.ShellArch);
		Strings(J, TEXT("shells.hollowKeywords"), C.HollowKw);
		Strings(J, TEXT("shells.solidKeywords"), C.SolidKw);
		C.WoodWallCm = N(TEXT("shells.woodWallCm"), C.WoodWallCm);
		C.MinSpanCm = N(TEXT("shells.minSpanCm"), C.MinSpanCm);
		C.SpanFactor = N(TEXT("shells.spanFactor"), C.SpanFactor);
		Strings(J, TEXT("loose.anchoredKeywords"), C.AnchoredKw);
		C.LooseMaxRadiusCm = N(TEXT("loose.maxRadiusCm"), C.LooseMaxRadiusCm);
		C.LooseMaxMassKg = N(TEXT("loose.maxMassKg"), C.LooseMaxMassKg);
		C.MinDvMs = N(TEXT("loose.minDvMs"), C.MinDvMs);
		C.HullMaxPoints = FMath::Max(8, static_cast<int32>(N(TEXT("loose.hullMaxPoints"), C.HullMaxPoints)));
		C.LooseLinDamp = N(TEXT("loose.linearDamping"), C.LooseLinDamp);
		C.LooseMaxDepenetrationCmS = N(TEXT("loose.maxDepenetrationCmS"), C.LooseMaxDepenetrationCmS);
		C.DebrisMaxDepenetrationCmS = N(TEXT("debris.maxDepenetrationCmS"), C.DebrisMaxDepenetrationCmS);
		C.LooseAngDamp = N(TEXT("loose.angularDamping"), C.LooseAngDamp);
		C.MaxActive = static_cast<int32>(N(TEXT("debris.maxActive"), C.MaxActive));
		C.MaxTotal = static_cast<int32>(N(TEXT("debris.maxTotal"), C.MaxTotal));
		C.DebrisMinRadiusCm = N(TEXT("debris.minRadiusCm"), C.DebrisMinRadiusCm);
		C.VisBlockRadiusCm = N(TEXT("debris.visibilityBlockRadiusCm"), C.VisBlockRadiusCm);
		C.CcdRadiusCm = N(TEXT("debris.ccdRadiusCm"), C.CcdRadiusCm);
		C.MaxSpinRadS = N(TEXT("debris.maxSpinRadS"), C.MaxSpinRadS);
		C.DebLinDamp = N(TEXT("debris.linearDamping"), C.DebLinDamp);
		C.DebAngDamp = N(TEXT("debris.angularDamping"), C.DebAngDamp);
		C.ContactMinDvMs = N(TEXT("debris.contactFxMinDvMs"), C.ContactMinDvMs);
		C.ContactIntervalS = N(TEXT("debris.contactFxIntervalS"), C.ContactIntervalS);
		C.KillZCm = N(TEXT("debris.killZCm"), C.KillZCm);
		C.FrameBudgetMs = N(TEXT("damage.frameBudgetMs"), C.FrameBudgetMs);
		C.DamageMaxTrisFactor = N(TEXT("damage.maxTrisFactor"), C.DamageMaxTrisFactor);
		C.DamageMaxTris = static_cast<int32>(N(TEXT("damage.maxTris"), C.DamageMaxTris));
		C.DamageMaxTrisAbs = static_cast<int32>(N(TEXT("damage.maxTrisAbsolute"), C.DamageMaxTrisAbs));
		C.DeflBaseDeg = N(TEXT("bullet.deflectBaseDeg"), C.DeflBaseDeg);
		C.DeflLossDeg = N(TEXT("bullet.deflectLossGainDeg"), C.DeflLossDeg);
		C.DeflObliqueDeg = N(TEXT("bullet.deflectObliqueGainDeg"), C.DeflObliqueDeg);
		C.DeflGlassDeg = N(TEXT("bullet.deflectGlassDeg"), C.DeflGlassDeg);
		C.DeflMaxDeg = N(TEXT("bullet.deflectMaxDeg"), C.DeflMaxDeg);
		C.MinExitSpeedMs = N(TEXT("bullet.minExitSpeedMs"), C.MinExitSpeedMs);
		C.MinDamageJ = N(TEXT("bullet.minDamageJ"), C.MinDamageJ);
		ArchNumbers(J, TEXT("fallbackPenetration.K"), C.FallbackK);
		C.BlastRadiusKPa = N(TEXT("blast.radiusKPa"), C.BlastRadiusKPa);
		C.BlastMaxRadiusM = N(TEXT("blast.maxRadiusM"), C.BlastMaxRadiusM);
		C.OccludedFactor = N(TEXT("blast.occludedFactor"), C.OccludedFactor);
		C.ReflImpulseFactor = N(TEXT("blast.reflectedImpulseFactor"), C.ReflImpulseFactor);
		C.ThrowMinDvMs = N(TEXT("blast.throwMinDvMs"), C.ThrowMinDvMs);
		C.ThrowMaxDvMs = N(TEXT("blast.throwMaxDvMs"), C.ThrowMaxDvMs);
		C.ThrowUp = N(TEXT("blast.throwUp"), C.ThrowUp);
		C.DebrisMaxDvMs = N(TEXT("blast.debrisMaxDvMs"), C.DebrisMaxDvMs);
		ArchNumbers(J, TEXT("blast.failKPa"), C.FailKPa);
		C.AnchoredFailFactor = N(TEXT("blast.anchoredFailFactor"), C.AnchoredFailFactor);
		C.BlastMaxMs = N(TEXT("blast.maxMs"), C.BlastMaxMs);
		C.BlastDragCd = N(TEXT("blast.dragCd"), C.BlastDragCd);
		C.BlastClearingFactor = N(TEXT("blast.clearingFactor"), C.BlastClearingFactor);
		C.BlastMaxConversions = static_cast<int32>(N(TEXT("blast.maxConversions"), C.BlastMaxConversions));
		C.BlastMinKPa = N(TEXT("blast.minKPa"), C.BlastMinKPa);
		Strings(J, TEXT("prepare.levels"), C.PrepLevels, false);
		C.PrepMinExtCm = N(TEXT("prepare.minExtentCm"), C.PrepMinExtCm);
		C.PrepMinExtVegCm = N(TEXT("prepare.minExtentVegCm"), C.PrepMinExtVegCm);
		C.bSoilFx = BRData::Bool(J, TEXT("soilFx"), C.bSoilFx);
		C.bLog = BRData::Bool(J, TEXT("log"), C.bLog);
		C.InteriorAlbedoScale = N(TEXT("interiorAlbedoScale"), C.InteriorAlbedoScale);
		// PIPE
		C.bAsync = BRData::Bool(J, TEXT("pipeline.async"), C.bAsync);
		C.bProxyNow = BRData::Bool(J, TEXT("pipeline.proxyInSlice"), C.bProxyNow);
		C.bLogPipe = BRData::Bool(J, TEXT("pipeline.logHits"), C.bLogPipe);
		C.bLogFrames = BRData::Bool(J, TEXT("pipeline.logFrames"), C.bLogFrames);
		// W12 DEST: the per-frame line is off in play (72 % of the user's play.log) but the destruction bench reads it
		// (bench_report.py pipe_frame_gt): its runs (-BRDestTest) and -BRPipeFrames keep it
		static const bool bBenchFrames = FParse::Param(FCommandLine::Get(), TEXT("BRDestTest")) || FParse::Param(FCommandLine::Get(), TEXT("BRPipeFrames"));
		C.bLogFrames |= bBenchFrames;
		C.ApplyBudgetMs = N(TEXT("pipeline.applyBudgetMs"), C.ApplyBudgetMs);
		C.MaxAppliesPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("pipeline.maxAppliesPerFrame"), C.MaxAppliesPerFrame)));
		C.CoalesceMax = FMath::Max(1, static_cast<int32>(N(TEXT("pipeline.coalesceMax"), C.CoalesceMax)));
		C.QueryTreeMinTris = static_cast<int32>(N(TEXT("pipeline.queryTreeMinTris"), C.QueryTreeMinTris));
		C.CarveRadiusFactor = N(TEXT("pipeline.carveRadiusFactor"), C.CarveRadiusFactor);
		C.CarveMaxAngleDeg = N(TEXT("pipeline.carveMaxAngleDeg"), C.CarveMaxAngleDeg);
		C.CollMinIntervalS = N(TEXT("collision.minIntervalS"), C.CollMinIntervalS);
		C.CollTimeoutS = N(TEXT("collision.cookTimeoutS"), C.CollTimeoutS);
		C.CollMaxPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("collision.maxCooksPerFrame"), C.CollMaxPerFrame)));
		C.PieceWaitFrames = static_cast<int32>(N(TEXT("collision.pieceWaitFrames"), C.PieceWaitFrames));
		C.MaxBodiesPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("debris.maxBodiesPerFrame"), C.MaxBodiesPerFrame)));
		C.OverflowQueue = static_cast<int32>(N(TEXT("debris.overflowQueue"), C.OverflowQueue));
		C.MaxBodiesPerJob = static_cast<int32>(N(TEXT("debris.maxBodiesPerJob"), C.MaxBodiesPerJob));
		C.DebrisSpawnBudgetMs = N(TEXT("debris.spawnBudgetMs"), C.DebrisSpawnBudgetMs);
		C.Restitution = N(TEXT("debris.restitution"), C.Restitution);
		C.Friction = N(TEXT("debris.friction"), C.Friction);
		C.ParticleRadiusCm = N(TEXT("debris.particleRadiusCm"), C.ParticleRadiusCm);
		C.bPre = BRData::Bool(J, TEXT("preconvert.enabled"), C.bPre);
		C.PreMaxDistM = N(TEXT("preconvert.maxDistanceM"), C.PreMaxDistM);
		C.PreMaxMeshes = static_cast<int32>(N(TEXT("preconvert.maxMeshes"), C.PreMaxMeshes));
		C.PreMaxTotalTris = static_cast<int32>(N(TEXT("preconvert.maxTotalTris"), C.PreMaxTotalTris));
		C.PreMaxTris = static_cast<int32>(N(TEXT("preconvert.maxTrisPerMesh"), C.PreMaxTris));
		C.PrePerTick = FMath::Max(1, static_cast<int32>(N(TEXT("preconvert.perTick"), C.PrePerTick)));
		C.bMembers = BRData::Bool(J, TEXT("members.enabled"), C.bMembers);
		C.MemberMinRadiusCm = N(TEXT("members.minSourceRadiusCm"), C.MemberMinRadiusCm);
		C.MemberJoinGapCm = N(TEXT("members.joinGapCm"), C.MemberJoinGapCm);
		C.MemberMin = FMath::Max(2, static_cast<int32>(N(TEXT("members.minMembers"), C.MemberMin)));
		C.MemberMax = static_cast<int32>(N(TEXT("members.maxMembers"), C.MemberMax));
		C.bStress = BRData::Bool(J, TEXT("stress.enabled"), C.bStress);
		ArchFlags(J, TEXT("stress.archetypes"), C.StressArch);
		C.StressIterations = FMath::Max(1, static_cast<int32>(N(TEXT("stress.iterations"), C.StressIterations)));
		C.StressHz = FMath::Max(1.f, N(TEXT("stress.stepHz"), C.StressHz));
		C.StressIdleS = N(TEXT("stress.idleS"), C.StressIdleS);
		C.StressAnchorTraceCm = N(TEXT("stress.anchorTraceCm"), C.StressAnchorTraceCm);
		C.StressMinSizeCm = N(TEXT("stress.minSizeCm"), C.StressMinSizeCm);
		C.SagMaxDeg = N(TEXT("stress.sag.maxDeg"), C.SagMaxDeg);
		C.SagStiffness = N(TEXT("stress.sag.stiffness"), C.SagStiffness);
		C.SagDamping = N(TEXT("stress.sag.damping"), C.SagDamping);
		C.SagBreakNm = N(TEXT("stress.sag.breakTorqueNm"), C.SagBreakNm);
		C.bPlastic = BRData::Bool(J, TEXT("plastic.enabled"), C.bPlastic);
		ArchFlags(J, TEXT("plastic.archetypes"), C.PlasticArch);
		C.PlasticSteelMaxCm = N(TEXT("plastic.steelPlateMaxCm"), C.PlasticSteelMaxCm);
		C.PlasticRadiusCm = N(TEXT("plastic.patchRadiusCm"), C.PlasticRadiusCm);
		C.PlasticHz = FMath::Max(1.f, N(TEXT("plastic.stepHz"), C.PlasticHz));
		C.PlasticMaxActive = static_cast<int32>(N(TEXT("plastic.maxActive"), C.PlasticMaxActive));
		C.BlastFrontMs = FMath::Max(1.f, N(TEXT("blast.frontSpeedMs"), C.BlastFrontMs));
		C.BlastBudgetMs = N(TEXT("blast.budgetMsPerFrame"), C.BlastBudgetMs);
		// CORE (wave 3)
		C.bFragments = BRData::Bool(J, TEXT("fragments.enabled"), C.bFragments);
		C.HibernateS = N(TEXT("fragments.hibernateS"), C.HibernateS);
		C.MaxPromotionsPerBlast = static_cast<int32>(N(TEXT("fragments.maxPromotionsPerBlast"), C.MaxPromotionsPerBlast));
		C.MaxPromotionsPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("fragments.maxPromotionsPerFrame"), C.MaxPromotionsPerFrame)));
		C.BlastCrushFactor = N(TEXT("fragments.blastCrushFactor"), C.BlastCrushFactor);
		C.BudgetAwake = static_cast<int32>(N(TEXT("budget.awakeBodies"), C.BudgetAwake));
		C.BudgetLive = static_cast<int32>(N(TEXT("budget.livePieces"), C.BudgetLive));
		C.BudgetRecords = static_cast<int32>(N(TEXT("budget.activeRecords"), C.BudgetRecords));
		C.BudgetVfx = static_cast<int32>(N(TEXT("budget.vfxParticles"), C.BudgetVfx));
		C.EvictPerPass = FMath::Max(1, static_cast<int32>(N(TEXT("budget.evictPerPass"), C.EvictPerPass)));
		C.BudgetIntervalS = FMath::Max(0.05f, N(TEXT("budget.intervalS"), C.BudgetIntervalS));
		C.BudgetMinScale = N(TEXT("budget.minScale"), C.BudgetMinScale);
		C.EvictSizeW = N(TEXT("budget.evict.sizeWeight"), C.EvictSizeW);
		C.EvictAgeW = N(TEXT("budget.evict.ageWeight"), C.EvictAgeW);
		C.EvictDistW = N(TEXT("budget.evict.distanceWeight"), C.EvictDistW);
		C.EvictViewW = N(TEXT("budget.evict.outOfViewWeight"), C.EvictViewW);
		C.OverflowMaxWaitFrames = static_cast<int32>(N(TEXT("fragments.overflowMaxWaitFrames"), C.OverflowMaxWaitFrames));
		C.FragMaxBodiesPerJob = FMath::Max(1, static_cast<int32>(N(TEXT("fragments.maxBodiesPerJob"), C.FragMaxBodiesPerJob)));
		C.FragMaxBodiesPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("fragments.maxBodiesPerFrame"), C.FragMaxBodiesPerFrame)));
		C.FragOverflowQueue = static_cast<int32>(N(TEXT("fragments.overflowQueue"), C.FragOverflowQueue));
		C.FragSpawnBudgetMs = N(TEXT("fragments.spawnBudgetMs"), C.FragSpawnBudgetMs);
		C.bSoilMeshes = BRData::Bool(J, TEXT("conversion.soilMeshes"), C.bSoilMeshes);
		C.CcdTravelFrac = N(TEXT("fragments.ccdTravelFrac"), C.CcdTravelFrac);
		C.SliverMinCm = N(TEXT("fragments.sliverMinCm"), C.SliverMinCm);
		C.PieceBoxBelowCm = N(TEXT("fragments.physics.boxBelowCm"), C.PieceBoxBelowCm);
		C.PieceBoxMinHalfCm = N(TEXT("fragments.physics.boxMinHalfCm"), C.PieceBoxMinHalfCm);
		C.PieceHullPoints = FMath::Clamp(static_cast<int32>(N(TEXT("fragments.physics.hullPoints"), C.PieceHullPoints)), 8, 64);
		C.SmallDebrisCm = N(TEXT("fragments.physics.smallDebrisCm"), C.SmallDebrisCm);
		C.SmallHullPoints = FMath::Clamp(static_cast<int32>(N(TEXT("fragments.physics.smallHullPoints"), C.SmallHullPoints)), 4, 64);
		C.BlastPieceMaxZ = N(TEXT("blast.pieceMaxScaledDistance"), C.BlastPieceMaxZ);
		C.BlastPieceMinDvMs = N(TEXT("blast.pieceMinDvMs"), C.BlastPieceMinDvMs);
		C.PostBlastSleepS = N(TEXT("fragments.physics.postBlastSleepS"), C.PostBlastSleepS);
		C.PostBlastSleepIntervalS = FMath::Max(0.02f, N(TEXT("fragments.physics.postBlastSleepIntervalS"), C.PostBlastSleepIntervalS));
		C.PostBlastSleepCmS = N(TEXT("fragments.physics.postBlastSleepCmS"), C.PostBlastSleepCmS);
		C.bAsyncPieceCook = BRData::Bool(J, TEXT("fragments.physics.asyncCook"), C.bAsyncPieceCook);
		C.PieceShadowMinCm = N(TEXT("fragments.render.shadowMinCm"), C.PieceShadowMinCm);
		C.PieceCullPerCm = N(TEXT("fragments.render.cullPerCm"), C.PieceCullPerCm);
		C.PieceCullMinCm = N(TEXT("fragments.render.cullMinCm"), C.PieceCullMinCm);
		C.bBake = BRData::Bool(J, TEXT("fragments.bake.enabled"), C.bBake);
		C.DfMoveCm = N(TEXT("fragments.df.moveCm"), C.DfMoveCm);
		C.DfRestoreAfterS = N(TEXT("fragments.df.restoreAfterS"), C.DfRestoreAfterS);
		C.DfPerFrame = FMath::Max(1, static_cast<int32>(N(TEXT("fragments.df.perFrame"), static_cast<float>(C.DfPerFrame))));
		C.BakeCellCm = FMath::Max(50.f, N(TEXT("fragments.bake.cellCm"), C.BakeCellCm));
		C.BakeSettleS = N(TEXT("fragments.bake.settleS"), C.BakeSettleS);
		C.BakeCullCm = N(TEXT("fragments.bake.cullCm"), C.BakeCullCm);
		C.BakeMaxTrisPerCell = static_cast<int32>(N(TEXT("fragments.bake.maxTrisPerCell"), static_cast<float>(C.BakeMaxTrisPerCell)));
		C.BakeMaxPerPass = static_cast<int32>(N(TEXT("fragments.bake.maxPerPass"), static_cast<float>(C.BakeMaxPerPass)));
		C.BakeMaxCellUpdatesPerPass = static_cast<int32>(N(TEXT("fragments.bake.maxCellUpdatesPerPass"), static_cast<float>(C.BakeMaxCellUpdatesPerPass)));
		C.PieceCcdMode = static_cast<int32>(N(TEXT("fragments.physics.ccdMode"), C.PieceCcdMode));
		C.SleepLinearCmS = N(TEXT("fragments.physics.sleepLinearCmS"), C.SleepLinearCmS);
		C.SleepAngularRadS = N(TEXT("fragments.physics.sleepAngularRadS"), C.SleepAngularRadS);
		C.SleepFrames = static_cast<int32>(N(TEXT("fragments.physics.sleepFrames"), C.SleepFrames));
		C.ForceSleepSpeedCmS = N(TEXT("fragments.physics.forceSleepSpeedCmS"), C.ForceSleepSpeedCmS);
		C.PieceSolverIterations = static_cast<int32>(N(TEXT("fragments.physics.solverIterations"), C.PieceSolverIterations));
		C.MinBodyMassKg = N(TEXT("fragments.physics.minBodyMassKg"), C.MinBodyMassKg);
		C.GroundCheckS = N(TEXT("fragments.groundCheckS"), C.GroundCheckS);
		C.GroundChecksPerPass = static_cast<int32>(N(TEXT("fragments.groundChecksPerPass"), C.GroundChecksPerPass));
		C.PieceCapMin = static_cast<int32>(N(TEXT("fragments.triCap.min"), C.PieceCapMin));
		C.PieceCapMax = static_cast<int32>(N(TEXT("fragments.triCap.max"), C.PieceCapMax));
		C.PieceCapPerCm2 = N(TEXT("fragments.triCap.perRadiusCm2"), C.PieceCapPerCm2);
		C.PieceCapFactor = N(TEXT("fragments.triCap.originFactor"), C.PieceCapFactor);
		C.ObjectCapMin = static_cast<int32>(N(TEXT("damage.w3Cap.min"), C.ObjectCapMin));
		C.PushMaxDvMs = N(TEXT("fragments.physics.pushMaxDvMs"), C.PushMaxDvMs);
		C.PieceNoBodyCollisionBelowCm = N(TEXT("fragments.physics.noBodyCollisionBelowCm"), C.PieceNoBodyCollisionBelowCm);
		C.PieceTuneMask = static_cast<int32>(N(TEXT("fragments.physics.tuneMask"), static_cast<float>(C.PieceTuneMask)));
		C.CcdOffBelowCmS = N(TEXT("fragments.physics.ccdOffBelowCmS"), C.CcdOffBelowCmS);
		C.PhysGuardStepMs = N(TEXT("fragments.physics.guardStepMs"), C.PhysGuardStepMs);
		C.PhysGuardCalmCmS = N(TEXT("fragments.physics.guardCalmCmS"), C.PhysGuardCalmCmS);
		C.PhysGuardDustMax = FMath::Max(0, static_cast<int32>(N(TEXT("fragments.physics.guardDustMax"), C.PhysGuardDustMax)));
		C.PhysGuardMaxSpeedMs = N(TEXT("fragments.physics.guardMaxSpeedMs"), C.PhysGuardMaxSpeedMs);
		C.AirDragK = N(TEXT("fragments.physics.airDragK"), C.AirDragK);
		C.AirDragMinMs = N(TEXT("fragments.physics.airDragMinMs"), C.AirDragMinMs);
		C.bReplacementSimplePhysics = BRData::Bool(J, TEXT("collision.replacementSimplePhysics"), C.bReplacementSimplePhysics);
		C.ObjectCapFactor = N(TEXT("damage.w3Cap.factor"), C.ObjectCapFactor);
		C.bDecimate = BRData::Bool(J, TEXT("damage.decimate"), C.bDecimate);
		C.DecimateTarget = FMath::Clamp(N(TEXT("damage.decimateTarget"), C.DecimateTarget), 0.2f, 0.95f);
		C.DecimateLockCm = N(TEXT("damage.decimateLockCm"), C.DecimateLockCm);
		C.DecimateFlags = static_cast<int32>(N(TEXT("damage.decimateFlags"), static_cast<float>(C.DecimateFlags)));   // W12 DEST
		C.DecimateMaxErrorCm = N(TEXT("damage.decimateMaxErrorCm"), C.DecimateMaxErrorCm);   // W12 DEST
		C.bAdoptedMeshPhysics = BRData::Bool(J, TEXT("collision.adoptedMeshPhysics"), C.bAdoptedMeshPhysics);   // W12 DEST
		C.HullShrinkCm = N(TEXT("collision.hullShrinkCm"), C.HullShrinkCm);   // W12 DEST
		Strings(J, TEXT("preload.skipPrefixes"), C.PreloadSkip, false);   // W12 DEST
		C.bPieceHitMaterial = BRData::Bool(J, TEXT("classify.pieceMaterials"), C.bPieceHitMaterial);   // W12 DEST
		C.bGroundPatches = BRData::Bool(J, TEXT("fragments.groundPatches"), C.bGroundPatches);   // W12 DEST
		C.LostBelowZ = N(TEXT("fragments.lostBelowZ"), C.LostBelowZ);   // W12 DEST
	}
	else
	{
		UE_LOG(LogBRDestCfg, Warning, TEXT("destruction.json: %s (code defaults)"), *Err);
	}
	if (C.bFragments)
	{
		C.MaxBodiesPerJob = C.FragMaxBodiesPerJob;
		C.MaxBodiesPerFrame = C.FragMaxBodiesPerFrame;
		C.OverflowQueue = C.FragOverflowQueue;
		C.DebrisSpawnBudgetMs = C.FragSpawnBudgetMs;
	}
	if (C.bSoilMeshes)
	{
		// TERRAIN owns landscapes; soil meshes (berms) are cut by the normal pipeline (MATS' dig generator)
		C.LocalOnly[static_cast<int32>(EBRDestMat::Soil)] = false;
	}
	const TSharedPtr<FJsonObject> K = BRData::LoadJsonFile(BRData::Root() / TEXT("Materials/classify.json"), &Err);
	if (K.IsValid())
	{
		const TSharedPtr<FJsonValue> Ov = BRData::Get(K, TEXT("overrides"));
		if (Ov.IsValid() && Ov->Type == EJson::Array)
		{
			for (const TSharedPtr<FJsonValue>& E : Ov->AsArray())
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (E.IsValid() && E->TryGetObject(O) && O)
				{
					FOverride R;
					R.Match = BRData::Str(*O, TEXT("match")).ToLower();
					R.Material = FName(*BRData::Str(*O, TEXT("material")));
					if (!R.Match.IsEmpty() && !R.Material.IsNone())
					{
						C.Overrides.Add(R);
					}
				}
			}
		}
		Strings(K, TEXT("ignoreMaterialPrefixes"), C.IgnoreMatPrefixes);
		Strings(K, TEXT("passThrough.baseMaterials"), C.PassBaseMaterials, false);
		Strings(K, TEXT("passThrough.keywords"), C.PassKeywords);
	}
	UE_LOG(LogBRDestCfg, Log, TEXT("BRDEST config v%d: maxTris %d sync %d, debris %d/%d, %d class overrides, %d anchored keywords"), BRData::Version(), C.MaxTris,
	       C.SyncTris, C.MaxActive, C.MaxTotal, C.Overrides.Num(), C.AnchoredKw.Num());
}
}

const FCfg& Get()
{
	BRData::EnsureLoaded();
	const int32 V = BRData::Version();
	if (GCfg.Version != V)
	{
		Load(GCfg);
		GCfg.Version = V;
	}
	return GCfg;
}

bool AnyOf(const FString& Lower, const TArray<FString>& Keywords)
{
	for (const FString& K : Keywords)
	{
		if (!K.IsEmpty() && Lower.Contains(K))
		{
			return true;
		}
	}
	return false;
}
}
