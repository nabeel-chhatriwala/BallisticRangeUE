// W2 STRESS: automation tests "BR.Stress.*" (synthetic structures, real terminal ballistics from BRMeshOps::Penetrate).
// Run headless: UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests BR.Stress; Quit" -unattended -nullrhi -NoSound
// Every test logs "BRSTRESS ..." lines (per shot: failures, worst utilisation; per scene: build / step timings).
#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "HAL/PlatformTime.h"
#include "HAL/FileManager.h"
#include "Destruction/BRStress.h"
#include "Destruction/BRMeshOps.h"
#include "Destruction/BRMeshOpsLocal.h"
#include "GunData.h"
#include "DynamicMeshEditor.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Generators/MinimalBoxMeshGenerator.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRStressTest, Log, All);

namespace BRStressTest
{
using namespace UE::Geometry;
using FV = FVector3d;

static FBRDestHit Bullet(const char* GunId)
{
	FBRDestHit H;
	const BR::Gun* G = BR::FindGun(GunId);
	const BR::Caliber& C = BR::CaliberOf(*G);
	H.MassKg = float(C.mass_kg);
	H.DiameterM = float(C.diameter_m);
	H.SpeedMs = float(G->muzzle_velocity_ms * 0.97);
	H.EnergyJ = 0.5f * H.MassKg * H.SpeedMs * H.SpeedMs;
	return H;
}

static void StressAddBox(FDynamicMesh3& M, const FV& Center, const FV& Half, int32 MatId = 0)
{
	FMinimalBoxMeshGenerator Gen;
	Gen.Box = FOrientedBox3d(Center, Half);
	FDynamicMesh3 B;
	B.Copy(&Gen.Generate());
	BRMeshOps::Local::EnsureAttributes(B);
	for (int32 T : B.TriangleIndicesItr()) B.Attributes()->GetMaterialID()->SetValue(T, MatId);
	if (M.TriangleCount() == 0) { M = MoveTemp(B); return; }
	FDynamicMeshEditor Ed(&M);
	FMeshIndexMappings Map;
	Ed.AppendMesh(&B, Map);
}

struct FStressScene
{
	FString Name;
	FDynamicMesh3 Mesh;
	BRStress::FBuildInput In;
	TArray<FDynamicMesh3> PartMeshes;
	EBRDestMat Mat = EBRDestMat::Wood;
	FName MatId = TEXT("pine");
	TSharedPtr<BRStress::FGraph, ESPMode::ThreadSafe> G;
	double BuildMs = 0;
};

static void BuildScene(FStressScene& S)
{
	S.In.Mesh = &S.Mesh;
	S.In.Params = BRStress::ResolveParams(S.Mat, S.MatId);
	S.In.GravityLocal = FVector(0, 0, -980);
	S.In.MassKg = 0;
	for (int32 i = 0; i < S.In.Parts.Num(); ++i) S.In.Parts[i].Mesh = &S.PartMeshes[i];
	const double T0 = FPlatformTime::Seconds();
	S.G = BRStress::Build(S.In);
	S.BuildMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS scene %s build %.2f ms | %s"), *S.Name, S.BuildMs, *BRStress::Describe(*S.G));
}

/** Bench: seat 120x30x4 at 43..47 cm on four 5x5 legs (corners), pine, resting on the ground (auto anchors). */
static void Bench(FStressScene& S)
{
	S.Name = TEXT("bench");
	StressAddBox(S.Mesh, FV(0, 0, 45), FV(60, 15, 2));
	for (int32 i = 0; i < 4; ++i) StressAddBox(S.Mesh, FV(i & 1 ? 52 : -52, i & 2 ? 10 : -10, 21.5), FV(2.5, 2.5, 21.5));
}
/** Table: top 100x60x3 at 72..75 cm on four 5x5 legs. */
static void Table(FStressScene& S)
{
	S.Name = TEXT("table");
	StressAddBox(S.Mesh, FV(0, 0, 73.5), FV(50, 30, 1.5));
	for (int32 i = 0; i < 4; ++i) StressAddBox(S.Mesh, FV(i & 1 ? 45 : -45, i & 2 ? 25 : -25, 36), FV(2.5, 2.5, 36));
}
/** Sign post: 9x9 post 160 cm (set in the ground: slender -> fixed) with a 100x2x50 board on its face. */
static void SignPost(FStressScene& S)
{
	S.Name = TEXT("signpost");
	StressAddBox(S.Mesh, FV(0, 0, 80), FV(4.5, 4.5, 80));
	StressAddBox(S.Mesh, FV(0, 5.5, 125), FV(50, 1, 25));
}
/** Cantilever: 150 cm 8x8 beam built into a wall at x = 0 (fixed anchors), a 64 kg concrete block (assembly part) on its tip. */
static void Cantilever(FStressScene& S)
{
	S.Name = TEXT("cantilever");
	StressAddBox(S.Mesh, FV(75, 0, 104), FV(75, 4, 4));
	for (double y : {-3.0, 3.0})
		for (double z : {101.0, 107.0})
		{
			S.In.AnchorPointsLocal.Add(FVector(0, y, z));
			S.In.AnchorModes.Add((uint8)BRStress::EAnchor::Fixed);
		}
	FDynamicMesh3& B = S.PartMeshes.AddDefaulted_GetRef();
	StressAddBox(B, FV(0, 0, 0), FV(10, 10, 35));
	BRStress::FPartInput& P = S.In.Parts.AddDefaulted_GetRef();
	P.ToMain = FTransform(FVector(138, 0, 143));
	P.Params = BRStress::ResolveParams(EBRDestMat::Concrete, TEXT("concrete"));
	P.SourceId = 1;
}
/** Beam on two posts (fixed in the ground): posts 9x9x150 at x = 0 / 200, beam 220x9x14 on top. */
static void BeamOnPosts(FStressScene& S)
{
	S.Name = TEXT("beam_posts");
	StressAddBox(S.Mesh, FV(0, 0, 75), FV(4.5, 4.5, 75));
	StressAddBox(S.Mesh, FV(200, 0, 75), FV(4.5, 4.5, 75));
	StressAddBox(S.Mesh, FV(100, 0, 157), FV(110, 4.5, 7));
}
/** Roof (separate mesh = assembly part, plywood 200x150x5) resting on four 10x10x200 posts (main mesh). */
static void Roof(FStressScene& S)
{
	S.Name = TEXT("roof");
	for (int32 i = 0; i < 4; ++i) StressAddBox(S.Mesh, FV(i & 1 ? 90 : -90, i & 2 ? 65 : -65, 100), FV(5, 5, 100));
	FDynamicMesh3& R = S.PartMeshes.AddDefaulted_GetRef();
	StressAddBox(R, FV(0, 0, 0), FV(100, 75, 2.5));
	BRStress::FPartInput& P = S.In.Parts.AddDefaulted_GetRef();
	P.ToMain = FTransform(FVector(0, 0, 202.5));
	P.Params = BRStress::ResolveParams(EBRDestMat::Wood, TEXT("plywood"));
	P.SourceId = 1;
}

/** Notice board replica (level notice_board, all plywood as classified): two 10x10 posts buried 25 cm (z -25..215) at
 *  x = +-70, a 189 x 4.2 x 129 board screwed onto their front faces (y 5..9.2, z 85.5..214.5). */
static void NoticeBoard(FStressScene& S)
{
	S.Name = TEXT("notice_board");
	S.MatId = TEXT("plywood");
	StressAddBox(S.Mesh, FV(-70, 0, 95), FV(5, 5, 120));
	StressAddBox(S.Mesh, FV(70, 0, 95), FV(5, 5, 120));
	StressAddBox(S.Mesh, FV(0, 7.1, 150), FV(94.5, 2.1, 64.5));
}

struct FShot
{
	TArray<BRStress::FFailure> F;
	double StepMs = 0;
	FBRPenetration Pen;
	double ImpulseNs = 0;
};

static FShot Shoot(FStressScene& S, const char* Gun, const FV& Entry, const FV& Dir, double ThickCm, int32 Iter = 6)
{
	FShot R;
	FBRDestHit H = Bullet(Gun);
	H.MaterialId = S.MatId;
	R.Pen = BRMeshOps::Penetrate(S.Mat, H, (float)ThickCm);
	const double Rad = FMath::Max(R.Pen.EntryRadiusCm, R.Pen.ExitRadiusCm);   // what PIPE passes
	const double Depth = R.Pen.bPerforates ? ThickCm : R.Pen.DepthCm;
	BRStress::OnDamage(*S.G, Entry, Dir, Rad, Depth);
	const double Dv = H.SpeedMs - (R.Pen.bPerforates ? R.Pen.ExitSpeedMs : 0.0);
	R.ImpulseNs = H.MassKg * Dv;
	BRStress::AddImpulse(*S.G, Entry + Dir * (0.5 * Depth), Dir * R.ImpulseNs);
	const double T0 = FPlatformTime::Seconds();
	BRStress::Step(*S.G, 1.0 / 60.0, Iter, R.F);
	R.StepMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	return R;
}

static FString FailStr(const TArray<BRStress::FFailure>& Fs)
{
	FString S;
	for (const BRStress::FFailure& F : Fs)
		S += FString::Printf(TEXT(" [%s%s src%d %s u=%.2f at (%.1f %.1f %.1f) n(%.2f %.2f %.2f)%s%s%s m=%.1fkg sag=%.1f]"),
		                     F.bSagOnly ? TEXT("SAG ") : F.bRelease ? TEXT("RELEASE ") : TEXT("BREAK "), F.bJoint ? TEXT("joint ") : TEXT(""), F.SourceId,
		                     BRStress::ModeName(F.Mode), F.Overstress, F.PlanePointLocal.X, F.PlanePointLocal.Y, F.PlanePointLocal.Z, F.PlaneNormalLocal.X,
		                     F.PlaneNormalLocal.Y, F.PlaneNormalLocal.Z, F.bDetached ? TEXT(" detached") : TEXT(""),
		                     F.OtherSources.Num() ? *FString::Printf(TEXT(" +%d sources"), F.OtherSources.Num()) : TEXT(""),
		                     F.bRelease ? TEXT(" tips") : TEXT(""), F.DetachedMassKg, F.SagAngleDeg);
	return S;
}

static int32 Count(const TArray<BRStress::FFailure>& Fs, bool bBreak, bool bSag, bool bRelease)
{
	int32 N = 0;
	for (const BRStress::FFailure& F : Fs)
		N += (bBreak && !F.bSagOnly && !F.bRelease) || (bSag && F.bSagOnly) || (bRelease && F.bRelease);
	return N;
}

static void LogShot(FStressScene& S, int32 K, const char* Gun, const FShot& R)
{
	const BRStress::FStats St = BRStress::GetStats(*S.G);
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS %s shot %d %s: pen %s r %.2f/%.2f cm, J %.2f N*s, step %.3f ms, maxU %.3f, weakest section %.0f%%, broken %d, sag %d, free %d |%s"),
	       *S.Name, K, ANSI_TO_TCHAR(Gun), R.Pen.bPerforates ? TEXT("through") : TEXT("stopped"), R.Pen.EntryRadiusCm, R.Pen.ExitRadiusCm, R.ImpulseNs, R.StepMs,
	       St.MaxUtil, 100.0 * St.MinSectionFrac, St.Broken, St.Sagging, St.FreeNodes, *FailStr(R.F));
}
} // namespace BRStressTest

using namespace BRStressTest;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressIntactTest, "BR.Stress.Intact", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressIntactTest::RunTest(const FString&)
{
	void (*Makers[])(FStressScene&) = {Bench, Table, SignPost, Cantilever, BeamOnPosts, Roof};
	for (auto Mk : Makers)
	{
		FStressScene S;
		Mk(S);
		BuildScene(S);
		TestTrue(*FString::Printf(TEXT("%s valid"), *S.Name), BRStress::GetStats(*S.G).bValid);
		TArray<BRStress::FFailure> F;
		double MaxMs = 0;
		for (int32 i = 0; i < 30; ++i)
		{
			const double T0 = FPlatformTime::Seconds();
			BRStress::Step(*S.G, 1.0 / 60.0, 6, F);
			MaxMs = FMath::Max(MaxMs, (FPlatformTime::Seconds() - T0) * 1000.0);
		}
		const BRStress::FStats St = BRStress::GetStats(*S.G);
		UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS timing %s: build %.2f ms, 30 idle steps max %.3f ms, nodes %d bonds %d anchors %d (%d fixed) maxU %.3f |%s"),
		       *S.Name, S.BuildMs, MaxMs, St.Nodes, St.Bonds, St.Anchors, St.FixedAnchors, St.MaxUtil, *FailStr(F));
		TestEqual(*FString::Printf(TEXT("%s: no failure under self-weight"), *S.Name), F.Num(), 0);
		TestTrue(*FString::Printf(TEXT("%s: utilisation <= 1/authoredSafety at rest"), *S.Name), St.MaxUtil < 0.501);
		TestTrue(*FString::Printf(TEXT("%s: anchored"), *S.Name), St.Anchors > 0);
		TestFalse(*FString::Printf(TEXT("%s: not released"), *S.Name), St.bReleased);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressBenchLegTest, "BR.Stress.BenchLeg", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressBenchLegTest::RunTest(const FString&)
{
	for (int32 Run = 0; Run < 3; ++Run)
	{
		const char* Gun = Run == 0 ? "ar15" : "m700";
		FStressScene S;
		Bench(S);
		if (Run == 2)
		{
			// anchors the way PIPE traces them: a 3x3 grid of ground hits under the bounding box (most miss the legs)
			S.Name = TEXT("bench_pipe_anchors");
			for (int32 ix = 0; ix < 3; ++ix)
				for (int32 iy = 0; iy < 3; ++iy) S.In.AnchorPointsLocal.Add(FVector(-60 + 120 * (ix + 0.5) / 3, -15 + 30 * (iy + 0.5) / 3, 0));
		}
		BuildScene(S);
		if (Run == 2)
		{
			const BRStress::FStats St0 = BRStress::GetStats(*S.G);
			TestTrue(TEXT("PIPE-style anchors: bench rests on its legs (not pinned)"), St0.Anchors >= 4 && St0.FixedAnchors == 0);
		}
		// 5.56 / .308 through the leg at (52, 10), along +x, scattered over the leg width (y) and +-4 cm in height
		const double Ys[] = {-1.2, 1.3, 0.1, -0.5, 0.8, -1.6, 1.7, 0.4};
		const double Zs[] = {20, 23, 18, 21, 24, 19, 22, 20};
		int32 BrokeAt = -1, ToppleAt = -1;
		double BreakZ = 0;
		for (int32 k = 0; k < 8 && BrokeAt < 0; ++k)
		{
			const FShot R = Shoot(S, Gun, FV(49.5, 10 + Ys[k], Zs[k]), FV(1, 0, 0), 5.0);
			LogShot(S, k + 1, Gun, R);
			for (const BRStress::FFailure& F : R.F)
			{
				if (!F.bSagOnly && !F.bRelease && BrokeAt < 0) { BrokeAt = k + 1; BreakZ = F.PlanePointLocal.Z; }
				if (F.bRelease && ToppleAt < 0) ToppleAt = k + 1;
			}
			if (BrokeAt > 0 && ToppleAt < 0)
			{
				// the structure re-solves on the next steps (PIPE keeps stepping while NeedsStep)
				for (int32 i = 0; i < 4 && BRStress::NeedsStep(*S.G); ++i)
				{
					TArray<BRStress::FFailure> F2;
					BRStress::Step(*S.G, 1.0 / 60.0, 6, F2);
					UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS %s follow-up step:%s"), *S.Name, *FailStr(F2));
					if (Count(F2, false, false, true)) ToppleAt = k + 1;
				}
			}
		}
		UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT bench %s: leg breaks at shot %d (z %.1f), bench tips at shot %d | %s"), ANSI_TO_TCHAR(Gun), BrokeAt, BreakZ, ToppleAt,
		       *BRStress::Describe(*S.G));
		// W12 DEST: the 5 x 5 cm leg holds two 5.56 rounds, but a .308 one only: since MATS round 2 (ThinExitBoost, thin
		// members tear out over several cm at the exit) a .308 exit in this leg is ~4.9 cm wide (exit radius 2.46 cm,
		// impulse 0.95 vs 0.55 N s for 5.56), the visible mesh loses most of the leg's section with the first round and
		// the stress model agrees. The old "holds 2" for .308 predates that ballistics change (failing since 11-28).
		const int32 MinHold = Run == 0 ? 2 : 1;
		TestTrue(FString::Printf(TEXT("leg holds %d shot(s)"), MinHold), BrokeAt < 0 || BrokeAt > MinHold);
		TestTrue(TEXT("leg fails within 6 shots"), BrokeAt > 0 && BrokeAt <= 6);
		TestTrue(TEXT("break near the shots (stress picks the weakened section)"), BrokeAt < 0 || (BreakZ > 10 && BreakZ < 32));
		TestTrue(TEXT("bench tips / drops after the leg is gone"), ToppleAt > 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressTableTest, "BR.Stress.Table", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressTableTest::RunTest(const FString&)
{
	FStressScene S;
	Table(S);
	BuildScene(S);
	const double Ys[] = {-1.0, 1.2, 0.0, -1.7, 0.6, 1.8, -0.4, 0.9};
	int32 BrokeAt = -1, ReleaseAt = -1;
	for (int32 k = 0; k < 8 && ReleaseAt < 0; ++k)
	{
		const FShot R = Shoot(S, "p17", FV(42.5, 25 + Ys[k], 40 + (k % 3) * 2.5), FV(1, 0, 0), 5.0);
		LogShot(S, k + 1, "p17", R);
		if (BrokeAt < 0 && Count(R.F, true, false, false)) BrokeAt = k + 1;
		if (Count(R.F, false, false, true)) ReleaseAt = k + 1;
		for (int32 i = 0; i < 4 && BrokeAt > 0 && ReleaseAt < 0 && BRStress::NeedsStep(*S.G); ++i)
		{
			TArray<BRStress::FFailure> F2;
			BRStress::Step(*S.G, 1.0 / 60.0, 6, F2);
			if (Count(F2, false, false, true)) ReleaseAt = k + 1;
		}
	}
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT table p17: leg breaks at shot %d, table top tips at shot %d | %s"), BrokeAt, ReleaseAt, *BRStress::Describe(*S.G));
	TestTrue(TEXT("table leg holds the first 9 mm"), BrokeAt != 1);
	TestTrue(TEXT("table leg fails"), BrokeAt > 0);
	TestTrue(TEXT("table tips over once a leg is gone"), ReleaseAt > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressSignPostTest, "BR.Stress.SignPost", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressSignPostTest::RunTest(const FString&)
{
	FStressScene S;
	SignPost(S);
	BuildScene(S);
	const BRStress::FStats St0 = BRStress::GetStats(*S.G);
	TestTrue(TEXT("post set in the ground (fixed anchors)"), St0.FixedAnchors > 0);
	const double Ys[] = {-2.5, 2.4, 0.2, -1.0, 1.3, -3.2, 3.1, 0.7, -1.8, 2.0};
	int32 BrokeAt = -1;
	BRStress::FFailure Brk;
	for (int32 k = 0; k < 10 && BrokeAt < 0; ++k)
	{
		const FShot R = Shoot(S, "m700", FV(-4.5, Ys[k], 30 + (k % 4) * 1.5), FV(1, 0, 0), 9.0);
		LogShot(S, k + 1, "m700", R);
		for (const BRStress::FFailure& F : R.F)
			if (!F.bSagOnly && !F.bRelease && BrokeAt < 0) { BrokeAt = k + 1; Brk = F; }
	}
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT signpost m700: post breaks at shot %d at z %.1f, detached %d, falling mass %.1f kg | %s"), BrokeAt,
	       Brk.PlanePointLocal.Z, Brk.bDetached, Brk.DetachedMassKg, *BRStress::Describe(*S.G));
	TestTrue(TEXT("post holds 2 .308"), BrokeAt < 0 || BrokeAt > 2);
	TestTrue(TEXT("post fails within 10 shots"), BrokeAt > 0);
	TestTrue(TEXT("upper post + sign detach"), Brk.bDetached && Brk.DetachedMassKg > 8.0);
	TestTrue(TEXT("break at the weakened section"), BrokeAt < 0 || FMath::Abs(Brk.PlanePointLocal.Z - 32) < 12);
	if (BrokeAt > 0)
	{
		// mesh side: member-local cut + the whole island (upper post AND board) moves into one falling body
		const int32 Tris0 = S.Mesh.TriangleCount();
		const BRMeshOps::FMaterialParams MP = BRMeshOps::ResolveParams(EBRDestMat::Wood, TEXT("pine"));
		const double T0 = FPlatformTime::Seconds();
		BRStress::FApplyResult A = BRStress::ApplyFailure(*S.G, Brk, 0, S.Mesh, MP, 1, 7);
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
		FAxisAlignedBox3d Kept = S.Mesh.GetBounds(), Fall = A.Falling.Num() ? A.Falling[0].GetBounds() : FAxisAlignedBox3d::Empty();
		UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS ApplyFailure %.2f ms: mesh %d -> %d tris (z %.1f..%.1f), %d falling bodies (z %.1f..%.1f, %d tris, %.1f kg)%s"), Ms, Tris0,
		       S.Mesh.TriangleCount(), Kept.Min.Z, Kept.Max.Z, A.Falling.Num(), Fall.Min.Z, Fall.Max.Z, A.Falling.Num() ? A.Falling[0].TriangleCount() : 0,
		       A.FallingMassKg.Num() ? A.FallingMassKg[0] : 0.0, A.bSimulateWhole ? TEXT(" simulateWhole") : TEXT(""));
		TestTrue(TEXT("a falling body (+ loose splinters)"), A.Falling.Num() >= 1);
		// the main falling body is the biggest one (splinters / crumbs are small)
		int32 Big = 0;
		for (int32 i = 1; i < A.Falling.Num(); ++i) if (A.Falling[i].TriangleCount() > A.Falling[Big].TriangleCount()) Big = i;
		if (A.Falling.Num()) Fall = A.Falling[Big].GetBounds();
		TestTrue(TEXT("stump stays below the break"), Kept.Max.Z < Brk.PlanePointLocal.Z + 20);
		// wood breaks are stepped / splintered (MATERIALS): splinters may reach ~15 cm past the nominal plane
		TestTrue(TEXT("falling body carries the sign board"), A.Falling.Num() && Fall.Max.Z > 145 && Fall.Min.Z > Brk.PlanePointLocal.Z - 20);
		double MaxM = 0;
		for (double m : A.FallingMassKg) MaxM = FMath::Max(MaxM, m);
		TestTrue(TEXT("falling mass = upper post + board"), MaxM > 8.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressCantileverTest, "BR.Stress.Cantilever", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressCantileverTest::RunTest(const FString&)
{
	FStressScene S;
	Cantilever(S);
	BuildScene(S);
	// shots along y through the plank close to the wall, top fibres first (bending tension side)
	// 5.56 along y through the 8 cm beam next to the wall: middle first (near the neutral axis: little loss), then
	// towards the flanges -> a gradual loss of bending capacity
	const double Zs[] = {104.0, 103.0, 105.0, 102.2, 105.8, 101.5, 106.5, 100.9, 107.1, 104.5, 102.6, 106.0, 101.2, 103.6, 105.4, 100.6};
	int32 SagAt = -1, BrokeAt = -1;
	double MaxSag = 0;
	for (int32 k = 0; k < 16 && BrokeAt < 0; ++k)
	{
		const FShot R = Shoot(S, "ar15", FV(8 + (k % 3), -4, Zs[k]), FV(0, 1, 0), 8.0);
		LogShot(S, k + 1, "ar15", R);
		for (const BRStress::FFailure& F : R.F)
		{
			if (F.bSagOnly) { if (SagAt < 0) SagAt = k + 1; MaxSag = FMath::Max(MaxSag, F.SagAngleDeg); }
			else if (BrokeAt < 0) BrokeAt = k + 1;
		}
		if (SagAt > 0)
		{
			FDynamicMesh3 Copy = S.Mesh;
			const bool bMoved = BRStress::DeformMesh(*S.G, 0, Copy);
			if (bMoved)
			{
				const FAxisAlignedBox3d B = Copy.GetBounds();
				double TipZ = 0;
				int32 Nt = 0;
				for (int32 v : Copy.VertexIndicesItr()) if (Copy.GetVertex(v).X > 140) { TipZ += Copy.GetVertex(v).Z; ++Nt; }
				UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS cantilever sag: tip (x > 140) mean z %.2f (was 104.0)"), Nt ? TipZ / Nt : 0.0);
				TestTrue(TEXT("sagging cantilever tip droops"), Nt > 0 && TipZ / Nt < 103.5);
				UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS cantilever sag: deformed beam z %.1f..%.1f (was 100..108), tip end x %.1f"), B.Min.Z, B.Max.Z, B.Max.X);
				S.Mesh = MoveTemp(Copy);
			}
		}
	}
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT cantilever ar15: sags at shot %d (max %.1f deg), breaks at shot %d | %s"), SagAt, MaxSag, BrokeAt, *BRStress::Describe(*S.G));
	TestTrue(TEXT("beam sags before it breaks"), SagAt > 0 && (BrokeAt < 0 || SagAt < BrokeAt));
	TestTrue(TEXT("beam eventually breaks"), BrokeAt > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressBeamPostsTest, "BR.Stress.BeamOnPosts", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressBeamPostsTest::RunTest(const FString&)
{
	FStressScene S;
	BeamOnPosts(S);
	BuildScene(S);
	const double Ys[] = {-2.5, 2.4, 0.2, -1.0, 1.3, -3.2, 3.1, 0.7, -1.8, 2.0, -0.4, 1.0};
	int32 PostAt = -1, BeamAt = -1;
	for (int32 k = 0; k < 12 && BeamAt < 0; ++k)
	{
		const FShot R = Shoot(S, "m82", FV(195.5, Ys[k], 40 + (k % 3)), FV(1, 0, 0), 9.0);
		LogShot(S, k + 1, "m82", R);
		TArray<BRStress::FFailure> All = R.F;
		for (int32 i = 0; i < 4 && BRStress::NeedsStep(*S.G); ++i) BRStress::Step(*S.G, 1.0 / 60.0, 6, All);
		for (int32 i = R.F.Num(); i < All.Num(); ++i)
			UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS beam_posts follow-up:%s"), *FailStr(TArray<BRStress::FFailure>({All[i]})));
		for (const BRStress::FFailure& F : All)
		{
			if (F.bSagOnly) continue;
			if (PostAt < 0 && F.PlanePointLocal.Z < 120) PostAt = k + 1;
			else if (PostAt > 0 && (F.PlanePointLocal.Z >= 120 || F.bRelease || F.bDetached)) BeamAt = k + 1;
		}
	}
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT beam_posts m82: post B breaks at shot %d, what it carries fails / falls at shot %d | %s"), PostAt, BeamAt,
	       *BRStress::Describe(*S.G));
	TestTrue(TEXT("post fails"), PostAt > 0);
	TestTrue(TEXT("beam end it carried comes down (joint / beam failure or detach)"), BeamAt > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressRoofTest, "BR.Stress.Roof", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressRoofTest::RunTest(const FString&)
{
	FStressScene S;
	Roof(S);
	BuildScene(S);
	// shoot out both posts on the +x side (.50 BMG, 10 cm posts), then watch the roof (assembly part, source 1)
	int32 Posts = 0, RoofAt = -1, Shot = 0;
	for (const double Y : {65.0, -65.0})
		for (int32 k = 0; k < 10; ++k)
		{
			const FShot R = Shoot(S, "m82", FV(85, Y + (k % 2 ? 2.0 : -2.0) + (k % 3) - 1, 50 + (k % 4)), FV(1, 0, 0), 10.0);
			LogShot(S, ++Shot, "m82", R);
			TArray<BRStress::FFailure> All = R.F;
			for (int32 i = 0; i < 4 && BRStress::NeedsStep(*S.G); ++i) BRStress::Step(*S.G, 1.0 / 60.0, 6, All);
			bool bPost = false;
			for (const BRStress::FFailure& F : All)
			{
				if (F.bSagOnly) continue;
				const bool bRoof = F.SourceId == 1 || F.OtherSources.Contains(1);
				if (!bPost && F.SourceId == 0 && F.PlanePointLocal.Z < 150) { bPost = true; ++Posts; }
				if (bRoof && RoofAt < 0) RoofAt = Shot;
			}
			if (All.Num() > R.F.Num()) UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS roof follow-up:%s"), *FailStr(All));
			if (bPost) break;
		}
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT roof m82: %d posts shot through, roof (source 1) fails / falls at shot %d | %s"), Posts, RoofAt, *BRStress::Describe(*S.G));
	TestEqual(TEXT("both posts fail"), Posts, 2);
	TestTrue(TEXT("roof comes down / tips once one side has no posts"), RoofAt > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressNoticeBoardTest, "BR.Stress.NoticeBoard", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressNoticeBoardTest::RunTest(const FString&)
{
	for (int32 Run = 0; Run < 2; ++Run)
	{
		FStressScene S;
		NoticeBoard(S);
		BuildScene(S);
		int32 PostAt = -1, BoardAt = -1;
		for (int32 k = 0; k < 3; ++k)
		{
			FShot R;
			if (Run == 0)
			{
				// QA live4 "stress" shots: .50 aimed at the post's OUTER face (y -535 in the level = x -75 here), 25 deg
				// off the board normal: the chord clips the post corner
				const FV D = FV(0.42, -0.907, 0).GetSafeNormal();
				R = Shoot(S, "m82", FV(-75, 1.08, 19.7 - 0.7 * k), D, 6.7);
			}
			else
			{
				// three .50s through the post centre (perpendicular to the board)
				const double Xs[] = {-71.5, -68.5, -70.0};
				R = Shoot(S, "m82", FV(Xs[k], 5, 20 + 1.2 * k), FV(0, -1, 0), 10.0);
			}
			LogShot(S, k + 1, "m82", R);
			TArray<BRStress::FFailure> All = R.F;
			for (int32 i = 0; i < 6 && BRStress::NeedsStep(*S.G); ++i) BRStress::Step(*S.G, 1.0 / 60.0, 6, All);
			if (All.Num() > R.F.Num()) UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS notice_board follow-up:%s"), *FailStr(All));
			for (const BRStress::FFailure& F : All)
			{
				if (PostAt < 0 && !F.bSagOnly && !F.bRelease && F.PlanePointLocal.Z < 60) PostAt = k + 1;
				if (BoardAt < 0 && (F.bSagOnly || F.bRelease || F.bDetached || (F.PlanePointLocal.Z > 80 && !F.bSagOnly))) BoardAt = k + 1;
			}
		}
		UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS RESULT notice_board %s: post fails at shot %d, board leans / falls at shot %d | %s"),
		       Run == 0 ? TEXT("QA corner shots") : TEXT("through the post"), PostAt, BoardAt, *BRStress::Describe(*S.G));
		if (Run == 1)
		{
			TestTrue(TEXT("3 x .50 through a 10 cm post sever it"), PostAt > 0);
			TestTrue(TEXT("the board leans (hinge) or comes down once one post is gone"), BoardAt > 0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRStressTimingTest, "BR.Stress.Timing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRStressTimingTest::RunTest(const FString&)
{
	// bigger prop: a 3 x 2 grid of benches in one mesh (merged) -> node budget, build + step cost
	FStressScene S;
	S.Name = TEXT("bench_grid");
	for (int32 gx = 0; gx < 3; ++gx)
		for (int32 gy = 0; gy < 2; ++gy)
		{
			const FV O(gx * 140.0, gy * 60.0, 0);
			StressAddBox(S.Mesh, O + FV(0, 0, 45), FV(60, 15, 2));
			for (int32 i = 0; i < 4; ++i) StressAddBox(S.Mesh, O + FV(i & 1 ? 52 : -52, i & 2 ? 10 : -10, 21.5), FV(2.5, 2.5, 21.5));
		}
	BuildScene(S);
	double Sum = 0, Max = 0;
	for (int32 k = 0; k < 20; ++k)
	{
		const FShot R = Shoot(S, "ar15", FV(-62 + (k % 6) * 25, -16, 45.5), FV(0, 1, 0), 30.0);
		Sum += R.StepMs; Max = FMath::Max(Max, R.StepMs);
	}
	const BRStress::FStats St = BRStress::GetStats(*S.G);
	UE_LOG(LogBRStressTest, Log, TEXT("BRSTRESS timing bench_grid: build %.2f ms, 20 shots: step mean %.3f ms max %.3f ms (factor %.3f ms, %d factorizations), %d nodes %d bonds"),
	       S.BuildMs, Sum / 20, Max, St.FactorMs, St.Factorizations, St.Nodes, St.Bonds);
	TestTrue(TEXT("build < 60 ms"), S.BuildMs < 60);
	TestTrue(TEXT("mean step < 3 ms"), Sum / 20 < 3.0);
	return true;
}
#endif
