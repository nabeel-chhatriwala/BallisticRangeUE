// BRDestructionTest.h — offscreen destruction / explosives / water autotest (agent FXTEST).
//
//   UnrealEditor.exe <project> /Game/Maps/Range_Main -game -RenderOffScreen -unattended -nosound -ResX=1280 -ResY=720
//       -BRDestTest [-BRDestOut=C:/dir] [-BRDestSuite=dest|boom|water|spawn|fx|all (comma list ok)] [-BRDestPerMat=2] [-BRDestToD=12.5|none]
//       [-BRDestSpawn=id1,id2 (spawn suite subset, substrings)]
//       [-BRDestPick=name1,name2] [-BRDestCmd=br.destfx.Log+1;cmd2] [-BRDestMaxDist=250] [-BRDestGuns=p17,ar15,m700,m82] [-BRDestTimeout=1500]
//
// Waits for the streamed sublevels, scans the level for representative objects of every material (via
// UBRDestructionSubsystem::Classify on traces; a name heuristic when Classify is still a stub), places a review camera at a
// good angle on each, fires sequences of shots with every gun through UBRShotSubsystem::Fire (the real path), steps time and
// writes before / during / after screenshots (real -game frames = correct gamma), per-hit logs (frame hitch, destruction /
// debris counts, particle counts) and <out>/summary.json, then quits.
//   dest  : objects of every material, 4 guns each + a 5-round burst (damage accumulation) + one far (scope-like) view
//   boom  : actors tagged BRExplosive (9 mm, then .308) and BRMelon (9 mm / 5.56 / .50), + a UBRBoomSubsystem::Explode
//   water : actors tagged BRLake: steep / medium / grazing shots into the water, a plank + a steel block dropped in
//   spawn : EVERY spawnable of Config/BRData/Spawnables (BRData::SpawnableIds) spawned on a clear test spot in front of the
//           bench and shot with every gun (a fresh object per gun) - the regression test for data-defined objects
//   fx    : BRDestFx::Impact / Break / DebrisContact called directly on the same objects (FX review without the substrate)
//   bench : (QA, wave 2 phase 0; BRDestructionTestBench.cpp) deterministic, replayable benchmark: fixed cases (every
//           material archetype as a spawned shape + real level objects, the merged flag-pole mesh, 10-round bursts and
//           1-frame double taps through fresh holes, sustained fire on sheet metal, a post shot away under load, 1 kg
//           blasts), wind / dispersion off, fixed seeds, t.MaxFPS. Per frame: wall ms, GGameThreadTime, GRenderThreadTime,
//           harness overhead; per shot: fire / impact / first-visible-geometry-change frames, pre-fire collision trace,
//           card result. Writes <out>/bench.json, bench_frames.csv, commands.json (the executed command list; replay
//           it with -BRBenchReplay=<commands.json> for an identical run). -BRBenchOnly=a,b (case substrings)
//           -BRBenchFps=60 -BRBenchSeed=1234 -BRBenchStills=0|1. Analysis: ue_scripts/destruction_bench/bench_report.py
//           WAVE 3 (QA, BRDestructionTestW3.cpp): -BRBenchSet=w2|rec|sus|ter|cov|soak|w3|all (comma list; default w2 = the
//           wave-2 cases above): rec_* recursion (break, then keep shooting the largest remaining piece; per generation piece
//           size / tris / outcome), sus_mixed (600 rounds / 2 min over a mixed cluster + 3 x 1 kg, governor automatic),
//           ter_* (200 rounds into one ground / berm spot + 5 blasts, crater probes), cov_* (tree / AR500 / chain-link /
//           shed), soak (10 min random fire, then key H + restore check). Per frame also GPU ms, governor levels, budget,
//           sampled live pieces / awake bodies / working set. -BRBenchSoakS=600 shortens the soak.
// Contact sheet: ~/ai-video/venv/bin/python -I C:/Users/confido_employee/ue_scripts/destruction_fxtest/contact_sheet.py <out>
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Destruction/BRDestructionTypes.h"
#include "UObject/ObjectKey.h"
#include "BRDestructionTest.generated.h"

class ACameraActor;
class UPrimitiveComponent;

UCLASS()
class BALLISTICRANGEUE_API UBRDestructionTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRDestructionTestSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FTarget
	{
		TWeakObjectPtr<UPrimitiveComponent> Comp;
		TWeakObjectPtr<AActor> Actor;
		int32 Item = INDEX_NONE;
		FString Name;
		FString Suite;
		EBRDestMat Mat = EBRDestMat::Soil;
		FBox Box = FBox(ForceInit);
		FVector Center = FVector::ZeroVector;
		float Radius = 50.0f;
		FVector CamPos = FVector::ZeroVector;
		FRotator CamRot = FRotator::ZeroRotator;
		float Fov = 55.0f;
		FVector Aim = FVector::ZeroVector;
		FVector AimN = FVector::UpVector;
		FVector Focus = FVector::ZeroVector;    // framing / aiming centre (chest height on tall objects)
		FVector Muzzle = FVector::ZeroVector;   // shooter position: off to the side of the camera (ejecta seen in profile)
		float BenchDistM = 0.0f;
	};
	struct FShotLog
	{
		int32 Target = -1;
		FString Label, Gun;
		FVector From = FVector::ZeroVector, To = FVector::ZeroVector;
		double FireT = 0.0;
		int32 ShotN = 0;
		bool bDone = false;
		FString Result;
		FString PieceDesc;                    // recursion: CORE's DescribeComponent of the aimed piece (miss = not in Result)
		FVector Impact = FVector::ZeroVector;
		float EnergyJ = 0.0f, SpeedMs = 0.0f, MissCm = -1.0f, TofS = 0.0f;
		float HitchMs = 0.0f, MaxFrameMs = 0.0f, BaseFrameMs = 0.0f;
		int32 DamagedBefore = 0, DamagedAfter = 0, DebrisBefore = 0, DebrisAfter = 0, PartsAfter = 0;
		bool bMeasuring = false;
		// bench (QA)
		int32 Case = -1;
		FString Group;
		FString PreTrace;                       // what a line trace along the shot hit just before firing: target | clear | other
		uint64 FireFrame = 0, ImpactFrame = 0, GeoFrame = 0;
		double ImpactT = 0.0, GeoT = 0.0;
		bool bGeoPending = false;
		FString GeoWhat;                        // new | topo | proxy | tris | verts | hidden
		struct FGeoSnap
		{
			TWeakObjectPtr<UPrimitiveComponent> C;
			uint64 Sig = 0;
			TArray<int32> Vids;
			TArray<FVector3d> Pos;
		};
		TArray<FGeoSnap> Snap;
		int32 TrisNear = 0;
		// wave 3 (QA): the piece a recursion / sustained shot aimed at
		int32 Gen = -1;
		FString PieceName, PieceOutcome;
		TWeakObjectPtr<UPrimitiveComponent> PieceComp;
		FObjectKey PieceKey;
		float PieceR = 0.0f, PieceExt = 0.0f, PieceVolCm3 = 0.0f;
		int32 PieceTris = 0, PiecesBefore = -1, PiecesAfter = -1, Unhittable = 0, PieceDepth = -1, Under = 0;
		bool bPieceSim = false;
	};
	// ─── bench (QA) ───
	struct FBenchCmd
	{
		FString Op;           // case | reset | spawn | despawn | camera | target | measure | fire | blast | still | end
		float Wait = 0.0f;    // world seconds after the previous step
		bool bChain = false;  // executed in the same frame as the previous command
		FString S1, S2, S3;
		FVector A = FVector::ZeroVector, B = FVector::ZeroVector;
		FRotator R = FRotator::ZeroRotator;
		float F = 0.0f;
	};
	struct FBenchAim
	{
		FVector P = FVector::ZeroVector;   // point on the target
		FVector M = FVector::ZeroVector;   // muzzle
		bool bOk = false;
	};
	struct FBenchShotSpec
	{
		FString Gun;
		int32 Aim = 0;
		float Wait = 0.8f;
		FString Group;
		int32 View = -1;                   // switch to this view first (flag poles)
		bool bRespawn = false;             // fresh object before this shot (glass)
	};
	struct FBenchCase
	{
		FString Name, Kind;
		TArray<FString> Keys;
		FBox Box = FBox(ForceInit);
		TArray<TWeakObjectPtr<AActor>> Actors;
		int32 Target = -1;
		uint64 MeasureFrame = 0, EndFrame = 0, BlastFrame = 0;
		double BlastMs = 0.0;
		float BlastKg = 0.0f;
		int32 TrisStart = 0, TrisEnd = 0;
		FString Note;
		// generation only
		FName SpawnId;
		FString Overrides;
		TArray<FBenchAim> Aims;
		TArray<FTransform> Views;
		TArray<float> ViewFov;
		bool bResolved = false;
		// wave 3 (QA)
		TArray<uint64> BlastFrames;
		FString MatId;                        // material of the recursion object (frag.* knobs)
		FVector Spot = FVector::ZeroVector;   // recursion / terrain / sustained centre
		TArray<FVector> ObjSpots;             // sustained: where each object stood
		TArray<TPair<FString, FString>> Res;  // results written to bench.json "res"
		TArray<float> Probes;                 // terrain: ground z at the spot over time
		int32 Gen = 0;
		int32 Retries = 0;                    // recursion: shots of the current generation that missed the piece (max 2 retries)
		TSet<FObjectKey> Known;               // recursion: pieces that existed before the last shot (new ones = its children)
	};
	struct FBenchFrame
	{
		uint64 F = 0;
		double T = 0.0;
		float WallMs = 0.0f, GtMs = 0.0f, RtMs = 0.0f, HarnessMs = 0.0f, WtMs = 0.0f;
		int16 Case = -1;
		uint8 Flags = 0;   // 1 = harness frame (reset / spawn / camera / still) or one of the 2 frames after it, 2 = screenshot
		// wave 3 (QA): GPU frame ms, governor state, sampled (every 0.5 s, carried forward) scene counters
		float GpuMs = 0.0f;
		int8 GLvl = -1, CLvl = -1;
		uint8 BudgetPct = 100;
		int32 Pieces = -1, Awake = -1, MemMb = -1;
	};
	struct FStep
	{
		float Wait = 0.0f;
		TFunction<bool()> Cond;
		TFunction<void()> Fn;
		FString Label;
	};

	// steps
	void At(float Wait, TFunction<void()> Fn, const FString& Label = FString());
	void AtWhen(float Wait, TFunction<bool()> Cond, TFunction<void()> Fn, const FString& Label = FString());
	// setup / scan
	bool WorldReady() const;
	void Begin();
	void ScanDest();
	void ScanTagged(FName Tag, const FString& Suite, int32 Max);
	bool FindView(FTarget& T, float HFov, float Fill) const;
	bool TraceTo(const FVector& From, const FVector& To, FHitResult& Hit) const;
	bool IsTargetHit(const FTarget& T, const FHitResult& Hit) const;
	EBRDestMat Heuristic(const FString& Name) const;
	// sequences
	void PlanDest(int32 Ti);
	void PlanFx(int32 Ti);
	void PlanBoom();
	void PlanWater();
	void PlanFar();
	void PlanEnd();
	void PlanSpawn();
	bool FindSpawnSpot(FVector& Out) const;
	void SpawnFor(int32 Ti, FName Id, const FVector& Spot);
	void SetCamera(const FVector& Pos, const FRotator& Rot, float HFov);
	void Screenshot(const FString& Name, int32 Target);
	int32 FireAt(int32 Ti, const FString& Gun, const FVector& Muzzle, const FVector& Point, const FString& Label);
	FVector AimOnTarget(const FTarget& T, int32 K) const;
	/** Where a bullet from T.Muzzle towards Goal strikes the target (falls back to Goal). */
	bool ShotPoint(const FTarget& T, const FVector& Goal, FVector& OutP, FVector& OutN) const;
	void FinishShot(FShotLog& S);
	void WriteSummary(bool bFinal);
	FString Out(const FString& Name) const;

	// ─── bench (QA) — BRDestructionTestBench.cpp ───
	void PlanBench();
	void PlanBenchReplay(const FString& File);
	void BenchGen(float Wait, TFunction<void(TArray<FBenchCmd>&)> Make, const FString& Label);
	void BenchExec(const FBenchCmd& C);
	void BenchCaseSteps(int32 Ci, const TArray<FBenchShotSpec>& Shots, float SettleS);
	int32 BenchNewCase(const FString& Name, const FString& Kind);
	bool BenchResolveSpawned(int32 Ci);
	bool BenchResolveLevel(int32 Ci, const TArray<FString>& Keys, float MaxDistMeters);
	bool BenchResolvePoles(int32 Ci, const FString& MeshKey, int32 NPoles);
	void BenchAddAims(int32 Ci, int32 GridN, float GridStepCm);
	bool BenchPostAim(int32 Ci, bool bEndPost);
	bool BenchIsCaseTarget(int32 Ci, const FHitResult& Hit) const;
	void BenchSnap(FShotLog& S) const;
	void OnBenchEndFrame();
	void BenchWrite(bool bFinal);
	void BenchMarkHarness(int32 Frames = 2);
	int32 BenchTrisNear(const FBox& Box) const;

	// ─── bench wave 3 (QA) — BRDestructionTestW3.cpp ───
	struct FBenchPiece
	{
		TWeakObjectPtr<UPrimitiveComponent> C;
		FBox Box = FBox(ForceInit);
		float R = 0.0f, Ext = 0.0f, Vol = 0.0f;
		int32 Tris = 0;
		int32 Depth = -1;                    // CORE's break generation (GetPieces), -1 = unknown / not a CORE piece
		bool bSim = false, bHittable = true;
		bool bUnder = false;                 // fell through the ground (top below the case's ground by > 30 cm)
	};
	void PlanBenchW3(const TSet<FString>& Sets, TFunctionRef<bool(const FString&)> Want);
	bool BenchW3Exec(const FBenchCmd& C);   // true = handled
	void BenchCollectPieces(const FVector& Center, float RadiusCm, int32 Ci, TArray<FBenchPiece>& Out, bool bHosts = true) const;
	bool BenchAimPiece(const FBenchPiece& P, const FVector& Hint, FVector& OutMuzzle, FVector& OutAim) const;
	/** Recursion line of sight: from M at G the bullet reaches the piece's real mesh with nothing else in between. */
	bool BenchLineReaches(const UPrimitiveComponent* Pc, const FVector& M, const FVector& G) const;
	void BenchSampleScene(FBenchFrame& Fr);
	void BenchW3CaseRes(int32 Ci, const FString& K, const FString& V);
	FString BenchW3Json() const;
	int32 BenchFireRaw(const FString& Gun, const FVector& From, const FVector& To, const FString& Label, const FString& Group);
	int32 BenchCountVisibleStatics(int32& OutIsmInstances, TMap<FString, int32>* OutPer = nullptr) const;
	/** A spot near BenchSpot with nothing within RadiusCm but the ground (layout melons / props roll into the bench spot). */
	FVector BenchW3Spot(float RadiusCm) const;
	/** Camera pose looking at Box from ~Dist with a clear line (raised / rotated around until nothing blocks it). */
	bool BenchW3Camera(const FBox& Box, const FVector& Away, float Dist, FVector& OutPos, FRotator& OutRot) const;
	TSet<FString> BenchSets;
	double BenchSceneT = 0.0;
	int32 BenchLastPieces = -1, BenchLastAwake = -1, BenchLastMem = -1;
	int32 BenchRunLevel = 0;                 // -BRPerfForce level of the run (restored after automatic cases)
	int32 BenchStaticsBefore = -1, BenchIsmBefore = -1;
	TMap<FString, int32> BenchIsmPer;        // restore check: visible instances per ISM component (owner.component(mesh))
	float BenchSoakS = 600.0f;
	TArray<FString> BenchStatsLog;           // destruction StatsString() samples (every 5 s)
	TArray<FBenchCmd> BenchW3Planned;        // soak: the pre-generated random shots (read by later steps)
	TMap<FObjectKey, TWeakObjectPtr<UPrimitiveComponent>> BenchReplaced;   // OnFragmentReplaced: old -> new (null = dust)
	bool bBenchReplacedBound = false;
	double BenchStatsT = 0.0;

	bool bBench = false;
	bool bBenchReplay = false;
	bool bBenchStills = true;
	bool bBenchCloseups = false;
	int32 BenchSeed = 1234;
	int32 BenchFps = 60;
	TArray<FString> BenchOnly;
	TArray<FBenchCmd> BenchCmds;        // executed (generation) / loaded (replay)
	TArray<FBenchCase> BenchCases;
	TArray<FBenchFrame> BenchFrames;
	int32 BenchCur = -1;
	bool bBenchMeasure = false;
	uint64 BenchHarnessUntil = 0;
	bool bBenchShotFrame = false;
	double BenchLastWall = 0.0;
	double BenchHarnessAcc = 0.0;       // harness CPU time in the current frame (ms)
	FDelegateHandle BenchEndFrameHandle;
	FDelegateHandle BenchTickStartHandle, BenchTickEndHandle;
	double BenchTickT0 = 0.0;
	double BenchTickAcc = 0.0;           // our world's tick wall time in the current frame (ms)
	FVector BenchSpot = FVector::ZeroVector;
	FString BenchSource;

	TArray<FStep> Steps;
	int32 StepIdx = 0;
	double StepT0 = 0.0;
	bool bBegun = false;
	bool bPlanned = false;
	bool bQuit = false;
	bool bClassifyStub = false;
	double ReadyT = -1.0;
	double LastWall = 0.0;
	double StartWall = 0.0;
	bool bShotThisFrame = false;
	TArray<float> FrameMs;
	TArray<FTarget> Targets;
	TArray<FShotLog> Shots;
	TArray<FString> Stills;
	TArray<FString> Notes;
	FString OutDir;
	FString Suite = TEXT("dest");
	TArray<FString> Guns;
	int32 PerMat = 2;
	float MaxDistM = 250.0f;
	float TimeoutS = 1500.0f;
	int32 ResX = 1280;
	FVector BenchEye = FVector(0.0, 0.0, 170.0);
	UPROPERTY(Transient) TObjectPtr<ACameraActor> Cam;
	UPROPERTY(Transient) TArray<TObjectPtr<AActor>> Spawned;
	float CamHFov = 55.0f;
};
