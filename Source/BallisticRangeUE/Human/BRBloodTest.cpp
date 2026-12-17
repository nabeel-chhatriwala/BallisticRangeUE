// W4 BLOOD: automation tests of the blood physics against the report's anchors (BR.Blood.*). -nullrhi, no world needed:
// they run the same BRBloodPhysics code the game uses with Config/BRData/Human/blood.json.
//   UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests BR.Blood;Quit" -TestExit="Automation Test Queue Empty" -nullrhi
#include "CoreMinimal.h"
#include "Data/BRGameData.h"
#include "Human/BRBloodPhysics.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

DEFINE_LOG_CATEGORY_STATIC(LogBRBloodTest, Log, All);
// every AddInfo also goes to the log (numbers for the report / STATUS)
#define BRB_INFO(...) do { const FString Msg_ = FString::Printf(__VA_ARGS__); AddInfo(Msg_); UE_LOG(LogBRBloodTest, Display, TEXT("BRBLOODTEST %s"), *Msg_); } while (0)

// (no file-scope using-directive: unity builds would leak it into other files; BRBlood:: is spelled out)

namespace BRBloodTestImpl
{
BRBlood::FConfig LoadCfg()
{
	BRBlood::FConfig C;
	C.Load(BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("blood.json")));
	return C;
}

/** Horizontal launch / range in still air to a floor at Z = 0 (report derived table). */
float RangeM(const BRBlood::FFluid& F, float D, float V0, float H)
{
	BRBlood::FDrop Dr;
	Dr.P = FVector3f(0, 0, H);
	Dr.V = FVector3f(V0, 0, 0);
	Dr.D = D;
	Dr.CloudK = 1.f;
	for (int32 I = 0; I < 200000; ++I)
	{
		const FVector3f P0 = Dr.P;
		BRBlood::StepDrop(F, Dr, 1.f / 60.f, FVector3f::ZeroVector);
		if (Dr.P.Z <= 0.f)
		{
			const float A = P0.Z / FMath::Max(P0.Z - Dr.P.Z, 1e-6f);
			return P0.X + (Dr.P.X - P0.X) * A;
		}
	}
	return -1.f;
}

struct FLand { float R; float StainMm; uint8 Pop; float Dmm = 0.f; float V0 = 0.f; float Elev = 0.f; };

/** Flies a population to a concrete floor from height H; stain size from the BPA stain model. */
void Fly(const BRBlood::FConfig& C, const BRBlood::FPopulation& P, int32 Pop, int32 N, float H, const FVector3f& Axis, FRandomStream& Rng, TArray<BRBloodTestImpl::FLand>& Out)
{
	TArray<BRBlood::FDrop> Ds;
	BRBlood::SamplePopulation(P, C.Cloud, Rng, N, FVector3f(0, 0, H), Axis, 1.f, Ds, static_cast<uint8>(Pop));
	const BRBlood::FSurface& S = C.FindSurface(TEXT("concrete"));
	for (BRBlood::FDrop& D : Ds)
	{
		const float V0 = D.V.Size(), Elev = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(D.V.Z / FMath::Max(V0, 1e-3f), -1.f, 1.f)));
		for (int32 I = 0; I < 60 * 60; ++I)
		{
			const FVector3f P0 = D.P;
			BRBlood::StepDrop(C.Fluid, D, 1.f / 60.f, FVector3f::ZeroVector);
			if (D.P.Z <= 0.f)
			{
				const float A = P0.Z / FMath::Max(P0.Z - D.P.Z, 1e-6f);
				const FVector3f L = P0 + (D.P - P0) * A;
				const BRBlood::FStain St = BRBlood::StainShape(C, S, D.D, D.V, FVector3f(0, 0, 1));
				Out.Add({FVector2f(L.X, L.Y).Size(), St.WidthM * 1000.f, static_cast<uint8>(Pop), D.D * 1000.f, V0, Elev});
				break;
			}
		}
	}
}

float Pct(TArray<float> V, float P)
{
	if (V.Num() == 0)
	{
		return 0.f;
	}
	V.Sort();
	return V[FMath::Clamp(FMath::FloorToInt(P * (V.Num() - 1)), 0, V.Num() - 1)];
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodDragTest, "BR.Blood.Drag", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodDragTest::RunTest(const FString& Parameters)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	// report table: d (mm) | v_terminal | range @ 24 m/s | range @ 5 m/s (horizontal from 1.5 m, single drops, still air)
	struct FRow { float Dmm, Vt, R24, R5; };
	const FRow Rows[] = {{0.2f, 0.72f, 0.66f, 0.26f}, {0.5f, 2.1f, 2.3f, 0.93f}, {1.0f, 4.0f, 4.8f, 1.7f}, {2.0f, 6.8f, 7.5f, 2.2f}};
	for (const FRow& R : Rows)
	{
		const float Vt = BRBlood::TerminalVelocity(C.Fluid, R.Dmm * 1e-3f);
		const float A = BRBloodTestImpl::RangeM(C.Fluid, R.Dmm * 1e-3f, 24.f, 1.5f), B = BRBloodTestImpl::RangeM(C.Fluid, R.Dmm * 1e-3f, 5.f, 1.5f);
		BRB_INFO(TEXT("d %.1f mm: vt %.2f m/s (report %.2f), range24 %.2f m (%.2f), range5 %.2f m (%.2f)"), R.Dmm, Vt, R.Vt, A, R.R24, B, R.R5);
		TestTrue(FString::Printf(TEXT("vt %.1f mm within 10 %%"), R.Dmm), FMath::Abs(Vt / R.Vt - 1.f) < 0.10f);
		TestTrue(FString::Printf(TEXT("range24 %.1f mm within 15 %%"), R.Dmm), FMath::Abs(A / R.R24 - 1.f) < 0.15f);
		TestTrue(FString::Printf(TEXT("range5 %.1f mm within 15 %%"), R.Dmm), FMath::Abs(B / R.R5 - 1.f) < 0.15f);
	}
	// large drops: the measured 7.6 m/s terminal speed of a 4.6 mm passive drop (MacDonnell), not the rigid 11.7
	const float Vt46 = BRBlood::TerminalVelocity(C.Fluid, 4.6e-3f);
	BRB_INFO(TEXT("d 4.6 mm: vt %.2f m/s (measured 7.6, rigid sphere 11.7)"), Vt46);
	TestTrue(TEXT("4.6 mm terminal ~7.6 m/s"), FMath::Abs(Vt46 - 7.6f) < 0.4f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodBackSpatterTest, "BR.Blood.BackSpatter", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodBackSpatterTest::RunTest(const FString& Parameters)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	for (const float H : {1.0f, 1.5f})
	{
		FRandomStream Rng(1234 + static_cast<int32>(H * 10));
		TArray<BRBloodTestImpl::FLand> L;
		BRBloodTestImpl::Fly(C, C.Back, 0, 4000, H, FVector3f(-1, 0, 0), Rng, L);
		BRBloodTestImpl::Fly(C, C.Tail, 1, 800, H, FVector3f(-1, 0, 0), Rng, L);
		BRBloodTestImpl::Fly(C, C.Mist, 2, 3000, H, FVector3f(-1, 0, 0), Rng, L);
		TArray<float> Macro, Micro;
		const BRBloodTestImpl::FLand* Far = nullptr;
		for (const BRBloodTestImpl::FLand& X : L)
		{
			(X.StainMm > 0.5f ? Macro : Micro).Add(X.R);
			if (X.StainMm <= 0.5f && (!Far || X.R > Far->R))
			{
				Far = &X;
			}
		}
		if (Far)
		{
			BRB_INFO(TEXT("farthest micro stain: %.2f m, pop %d, d %.3f mm, launch %.1f m/s at %.0f deg elevation, stain %.2f mm"), Far->R, Far->Pop, Far->Dmm, Far->V0, Far->Elev, Far->StainMm);
		}
		int32 In = 0;
		for (float R : Macro)
		{
			In += R <= 0.5f ? 1 : 0;
		}
		const float Frac = Macro.Num() ? static_cast<float>(In) / Macro.Num() : 0.f;
		const float MaxMacro = BRBloodTestImpl::Pct(Macro, 1.f), P995 = BRBloodTestImpl::Pct(Macro, 0.995f), MaxMicro = BRBloodTestImpl::Pct(Micro, 1.f);
		BRB_INFO(TEXT("H %.1f m: macro stains (> 0.5 mm) n %d, %.1f %% within 0.5 m (Karger 1996: 80-90 %%), p99.5 %.2f m, max %.2f m (72-119 cm, ~1.2 m); micro n %d max %.2f m (Karger 1997: 69 cm)"),
		                            H, Macro.Num(), 100.f * Frac, P995, MaxMacro, Micro.Num(), MaxMicro);
		TestTrue(TEXT("80-90 % of macro back-spatter within 0.5 m (+-5 % sampling)"), Frac >= 0.75f && Frac <= 0.95f);
		TestTrue(TEXT("macro maximum ~1.2 m"), MaxMacro <= 1.35f && MaxMacro >= 0.6f);
		TestTrue(TEXT("micro stains <= 0.7 m"), MaxMicro <= 0.72f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodForwardSpatterTest, "BR.Blood.ForwardSpatter", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodForwardSpatterTest::RunTest(const FString& Parameters)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	FRandomStream Rng(77);
	TArray<BRBloodTestImpl::FLand> B, F;
	// one reference hit each: the populations' own counts (more drops forward, Comiskey 2017)
	BRBloodTestImpl::Fly(C, C.Back, 0, C.Back.Count, 1.4f, FVector3f(-1, 0, 0), Rng, B);
	BRBloodTestImpl::Fly(C, C.Tail, 1, C.Tail.Count, 1.4f, FVector3f(-1, 0, 0), Rng, B);
	BRBloodTestImpl::Fly(C, C.Forward, 3, C.Forward.Count, 1.4f, FVector3f(1, 0, 0), Rng, F);
	TArray<float> Rb, Rf;
	for (const BRBloodTestImpl::FLand& X : B)
	{
		if (X.StainMm > 0.5f) Rb.Add(X.R);
	}
	for (const BRBloodTestImpl::FLand& X : F)
	{
		if (X.StainMm > 0.5f) Rf.Add(X.R);
	}
	// density: macro stains per m2 inside each pattern's own 80 % footprint (a disc of the p80 radius, half plane)
	const float Pb80 = BRBloodTestImpl::Pct(Rb, 0.8f), Pf80 = BRBloodTestImpl::Pct(Rf, 0.8f);
	const float Db = 0.8f * Rb.Num() / FMath::Max(0.5f * UE_PI * Pb80 * Pb80, 1e-3f);
	const float Df = 0.8f * Rf.Num() / FMath::Max(0.5f * UE_PI * Pf80 * Pf80, 1e-3f);
	float SumB = 0.f, SumF = 0.f;
	for (const BRBloodTestImpl::FLand& X : B) SumB += X.StainMm * X.StainMm;
	for (const BRBloodTestImpl::FLand& X : F) SumF += X.StainMm * X.StainMm;
	BRB_INFO(TEXT("back: %d macro stains, median %.2f m, p95 %.2f m, max %.2f m | forward: %d, median %.2f m, p95 %.2f m, max %.2f m | stain area forward / back %.1fx"),
	                        Rb.Num(), BRBloodTestImpl::Pct(Rb, 0.5f), BRBloodTestImpl::Pct(Rb, 0.95f), BRBloodTestImpl::Pct(Rb, 1.f), Rf.Num(), BRBloodTestImpl::Pct(Rf, 0.5f), BRBloodTestImpl::Pct(Rf, 0.95f), BRBloodTestImpl::Pct(Rf, 1.f), SumF / FMath::Max(SumB, 1e-6f));
	BRB_INFO(TEXT("stain density in the pattern: back %.0f / m2, forward %.0f / m2 within their p80 footprints; total stains forward / back %.1fx"), Db, Df,
	                        static_cast<float>(Rf.Num()) / FMath::Max(1, Rb.Num()));
	TestTrue(TEXT("forward spatter reaches farther (median and p95)"), BRBloodTestImpl::Pct(Rf, 0.5f) > BRBloodTestImpl::Pct(Rb, 0.5f) && BRBloodTestImpl::Pct(Rf, 0.95f) > BRBloodTestImpl::Pct(Rb, 0.95f));
	TestTrue(TEXT("forward spatter is denser (more stains, more stain area)"), Rf.Num() > Rb.Num() * 1.5f && SumF > SumB * 1.5f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodStainTest, "BR.Blood.Stains", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodStainTest::RunTest(const FString& Parameters)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	const BRBlood::FSurface& Metal = C.FindSurface(TEXT("metal"));
	const BRBlood::FSurface& Conc = C.FindSurface(TEXT("concrete"));
	const BRBlood::FSurface& Fab = C.FindSurface(TEXT("fabric"));
	float WorstDeg = 0.f;
	for (int32 A = 10; A <= 90; A += 5)
	{
		const float R = FMath::DegreesToRadians(static_cast<float>(A));
		const FVector3f V(FMath::Cos(R) * 4.f, 0.f, -FMath::Sin(R) * 4.f);
		const BRBlood::FStain S = BRBlood::StainShape(C, Metal, 1e-3f, V, FVector3f(0, 0, 1));
		const float Back = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(S.WidthM / S.LengthM, 0.f, 1.f)));   // BPA: alpha = asin(W / L)
		WorstDeg = FMath::Max(WorstDeg, FMath::Abs(Back - A));
		if (A < 90)
		{
			TestTrue(TEXT("long axis along the tangential velocity"), S.LongAxis.X > 0.99f);
		}
	}
	BRB_INFO(TEXT("ellipse: asin(width / length) reproduces the impact angle 10-90 deg within %.2f deg"), WorstDeg);
	TestTrue(TEXT("impact angle from the ellipse within 1 deg"), WorstDeg < 1.f);
	// Weber gate: a 0.1 mm mist drop at 2 m/s leaves a plain dot; 0.5 mm at 5 m/s (We ~255) / 2 mm at 7 m/s (We ~2000) splash on concrete
	const BRBlood::FStain Dot = BRBlood::StainShape(C, Conc, 0.1e-3f, FVector3f(0, 0, -2), FVector3f(0, 0, 1));
	const BRBlood::FStain Mid = BRBlood::StainShape(C, Conc, 0.5e-3f, FVector3f(0, 0, -5), FVector3f(0, 0, 1));
	const BRBlood::FStain Big = BRBlood::StainShape(C, Conc, 2e-3f, FVector3f(0, 0, -7), FVector3f(0, 0, 1));
	const BRBlood::FStain BigMetal = BRBlood::StainShape(C, Metal, 2e-3f, FVector3f(0, 0, -3.5f), FVector3f(0, 0, 1));
	BRB_INFO(TEXT("We: dot %.0f (%d spines), 0.5 mm @ 5 m/s %.0f (%d spines, chi %.2f), 2 mm @ 7 m/s %.0f (%d spines, %d satellites), metal 2 mm @ 3.5 m/s %.0f (%d spines)"),
	                        Dot.We, Dot.Spines, Mid.We, Mid.Spines, Mid.Chi, Big.We, Big.Spines, Big.Satellites, BigMetal.We, BigMetal.Spines);
	TestTrue(TEXT("mist dots have clean edges"), Dot.Spines == 0);
	TestTrue(TEXT("visible gunshot drops splash on concrete"), Mid.Spines > 0 && Big.Spines > Mid.Spines && Big.Satellites > 0);
	TestTrue(TEXT("smooth metal needs a higher Weber number than rough concrete"), Metal.SplashWe > Conc.SplashWe);
	TestTrue(TEXT("spread factor 2-5 (BPA scale)"), Mid.Chi >= 1.8f && Mid.Chi <= 5.5f);
	// absorbent: soft, no spines, final size independent of impact speed above ~3.3 m/s (FSI 2023 jeans)
	const BRBlood::FStain F3 = BRBlood::StainShape(C, Fab, 1e-3f, FVector3f(0, 0, -3.3f), FVector3f(0, 0, 1));
	const BRBlood::FStain F6 = BRBlood::StainShape(C, Fab, 1e-3f, FVector3f(0, 0, -6.6f), FVector3f(0, 0, 1));
	BRB_INFO(TEXT("fabric: %.2f mm at 3.3 m/s vs %.2f mm at 6.6 m/s (x%.2f wicking at RH %.0f %%)"), F3.WidthM * 1e3f * F3.FinalScale, F6.WidthM * 1e3f * F6.FinalScale,
	                        F3.FinalScale, C.Ageing.Humidity * 100.f);
	TestTrue(TEXT("fabric stains soft, no spines"), F3.bSoft && F3.Spines == 0 && F6.Spines == 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodPoolTest, "BR.Blood.Pools", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodPoolTest::RunTest(const FString& Parameters)
{
	BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	const BRBlood::FSurface& Conc = C.FindSurface(TEXT("concrete"));
	BRBlood::FSurface Lino = Conc;   // Laan's linoleum: non-absorbent, contact angle 30-65 deg
	Lino.ContactAngleDeg = 45.f;
	Lino.PoolHeightK = 1.f;
	Lino.AbsorbMlPerM2S = 0.f;
	const float Heq = BRBlood::PuddleHeightM(C.Fluid, Lino.ContactAngleDeg);
	// (1) a 4 mL pool (Laan): spreads over 15-30 min to V / h_eq
	BRBlood::FPoolState P;
	BRBlood::StepPool(C, Lino, P, 4.0, 0.0);
	const double Aeq = 4e-6 / Heq;
	double T90 = -1.0;
	for (int32 S = 1; S <= 3600; ++S)
	{
		BRBlood::StepPool(C, Lino, P, 0.0, 1.0);
		if (T90 < 0.0 && P.AreaM2 >= 0.9 * Aeq * (P.VolumeMl / 4.0))
		{
			T90 = S;
		}
	}
	BRB_INFO(TEXT("4 mL on linoleum (theta 45 deg, h_eq %.2f mm): 90 %% of the equilibrium area after %.1f min (Laan 2016: spreads for 15-30 min), area %.1f cm2 at 1 h, evaporated %.2f mL/h (Laan: 0.40 g/h for 4.4 g)"),
	                        Heq * 1e3f, T90 / 60.0, P.AreaM2 * 1e4, P.EvaporatedMl);
	TestTrue(TEXT("pool spreads over 15-30 min"), T90 >= 15.0 * 60.0 && T90 <= 30.0 * 60.0);
	TestTrue(TEXT("evaporation ~0.4 mL/h for a ~4 mL pool"), P.EvaporatedMl > 0.25 && P.EvaporatedMl < 0.6);
	// (2) growth follows the volume from vitals: a constant external bleed of 250 mL/min for 4 min (class II in 4 min)
	BRBlood::FPoolState Q;
	TArray<double> A;
	for (int32 S = 0; S < 40 * 60; ++S)
	{
		const double Add = S < 240 ? 250.0 / 60.0 : 0.0;
		BRBlood::StepPool(C, Lino, Q, Add, 1.0);
		if (S == 59 || S == 119 || S == 239 || S == 40 * 60 - 1)
		{
			A.Add(Q.AreaM2);
		}
	}
	const double AeqQ = (Q.VolumeMl) * 1e-6 / Heq;
	BRB_INFO(TEXT("250 mL/min for 4 min: added %.0f mL; area %.0f / %.0f / %.0f cm2 at 1 / 2 / 4 min, %.0f cm2 at 40 min (equilibrium V / h_eq %.0f cm2, r %.0f cm)"),
	                        Q.AddedMl, A[0] * 1e4, A[1] * 1e4, A[2] * 1e4, A[3] * 1e4, AeqQ * 1e4, FMath::Sqrt(AeqQ / UE_DOUBLE_PI) * 100.0);
	TestTrue(TEXT("pool volume = integral of the bleed"), FMath::Abs(Q.AddedMl - 1000.0) < 1.0);
	TestTrue(TEXT("area grows with the delivered volume"), A[0] < A[1] && A[1] < A[2] && A[2] < A[3]);
	TestTrue(TEXT("area approaches V / h_eq"), A[3] > 0.85 * AeqQ && A[3] <= AeqQ * 1.01);
	// (3) equilibrium area is proportional to volume
	BRBlood::FPoolState R1, R2;
	BRBlood::StepPool(C, Lino, R1, 50.0, 0.0);
	BRBlood::StepPool(C, Lino, R2, 100.0, 0.0);
	for (int32 S = 0; S < 7200; ++S)
	{
		BRBlood::StepPool(C, Lino, R1, 0.0, 1.0);
		BRBlood::StepPool(C, Lino, R2, 0.0, 1.0);
	}
	TestTrue(TEXT("equilibrium area ~ volume"), FMath::Abs(R2.AreaM2 / R1.AreaM2 - 2.0) < 0.1);
	// (4) soil absorbs
	const BRBlood::FSurface& Soil = C.FindSurface(TEXT("soil"));
	BRBlood::FPoolState Sp;
	BRBlood::StepPool(C, Soil, Sp, 100.0, 0.0);
	for (int32 S = 0; S < 1800; ++S)
	{
		BRBlood::StepPool(C, Soil, Sp, 0.0, 1.0);
	}
	BRB_INFO(TEXT("100 mL on soil: %.1f mL absorbed, %.1f mL liquid after 30 min"), Sp.AbsorbedMl, Sp.VolumeMl);
	TestTrue(TEXT("soil absorbs most of a pool"), Sp.AbsorbedMl > 50.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodRunoffTest, "BR.Blood.Runoff", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodRunoffTest::RunTest(const FString&)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	const BRBlood::FSurface& S = C.FindSurface(TEXT("soil"));
	BRBlood::FPoolState P;
	TestEqual(TEXT("No stain without fluid"), BRBlood::WetRadiusCm(P, 0.52f, 55.f), 0.f);
	BRBlood::StepPool(C, S, P, 40.0, 0.1);
	const float First = BRBlood::WetRadiusCm(P, 0.52f, 55.f);
	BRBlood::StepPool(C, S, P, 0.0, 3.0);
	const float Later = BRBlood::WetRadiusCm(P, 0.52f, 55.f);
	TestTrue(TEXT("Wet footprint spreads after impact"), Later > First && Later < 55.f);
	TestTrue(TEXT("Separate wet fringe preserves mass"), FMath::Abs(P.VolumeMl + P.AbsorbedMl + P.EvaporatedMl - 40.0) < 1.e-5);
	TestTrue(TEXT("Fringe cannot overrun its limit"), BRBlood::WetRadiusCm(P, 0.1f, 12.f) <= 12.f);
	TestTrue(TEXT("Turning off the fringe retains the core"), BRBlood::WetRadiusCm(P, 0.f, 55.f) > 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodAgeingTest, "BR.Blood.Ageing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodAgeingTest::RunTest(const FString& Parameters)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	const float C20 = 1.f - BRBlood::HbO2Fraction(C.Ageing, 20.f * 60.f), C2h = 1.f - BRBlood::HbO2Fraction(C.Ageing, 7200.f), C1d = 1.f - BRBlood::HbO2Fraction(C.Ageing, 86400.f);
	BRB_INFO(TEXT("HbO2 converted at %.0f C: %.1f %% in 20 min, %.1f %% in 2 h, %.1f %% in 1 day (report: ~10 / 30 / 45 %%)"), C.Ageing.TempC, C20 * 100.f, C2h * 100.f, C1d * 100.f);
	TestTrue(TEXT("~10 % in a 20-min session"), C20 > 0.07f && C20 < 0.13f);
	TestTrue(TEXT("~30 % in 2 h"), C2h > 0.25f && C2h < 0.36f);
	TestTrue(TEXT("~45 % in a day"), C1d > 0.4f && C1d < 0.5f);
	const float DotDry = BRBlood::DryFraction(C.Pool, 30e-6f, 600.f), PoolDry8 = BRBlood::DryFraction(C.Pool, 1.7e-3f, 8.f * 3600.f), PoolDry1 = BRBlood::DryFraction(C.Pool, 1.7e-3f, 3600.f);
	BRB_INFO(TEXT("drying: 30 um spatter dot %.0f %% dry at 10 min; 1.7 mm pool %.0f %% at 1 h, %.0f %% at 8 h (Laan: rim desiccation 8.24 h, dry ~22 h)"), DotDry * 100.f,
	                        PoolDry1 * 100.f, PoolDry8 * 100.f);
	TestTrue(TEXT("spatter dots dry within minutes"), DotDry >= 1.f);
	TestTrue(TEXT("pools stay wet through a session"), PoolDry1 < 0.2f && PoolDry8 > 0.7f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodArterialTest, "BR.Blood.Arterial", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodArterialTest::RunTest(const FString& Parameters)
{
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	for (const float Map : {93.f, 60.f, 40.f})
	{
		float Mean = 0.f, Mx = 0.f, Mn = 1e9f;
		for (int32 I = 0; I < 512; ++I)
		{
			const float P = BRBlood::ArterialPressure(C.Arterial, Map, I / 512.f);
			Mean += P / 512.f;
			Mx = FMath::Max(Mx, P);
			Mn = FMath::Min(Mn, P);
		}
		BRB_INFO(TEXT("MAP %.0f: beat mean %.1f, %.0f / %.0f mmHg (pulse pressure %.0f), jet %.2f m/s at systole (Cv %.2f)"), Map, Mean, Mx, Mn, Mx - Mn,
		                        BRBlood::JetSpeed(C.Arterial, C.Fluid, Mx), C.Arterial.VelocityCoeff);
		TestTrue(TEXT("beat mean = MAP"), FMath::Abs(Mean - Map) < 0.02f * Map);
		if (Map < 90.f)
		{
			TestTrue(TEXT("pulse pressure narrows as MAP falls"), Mx - Mn < C.Arterial.PulsePressure0);
		}
	}
	BRBlood::FArterial Ideal = C.Arterial;
	Ideal.VelocityCoeff = 1.f;
	const float V120 = BRBlood::JetSpeed(Ideal, C.Fluid, 120.f);
	BRB_INFO(TEXT("Bernoulli exit speed at 120 mmHg: %.2f m/s (report 5.5)"), V120);
	TestTrue(TEXT("Bernoulli 5.5 m/s at 120 mmHg"), FMath::Abs(V120 - 5.5f) < 0.3f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRBloodArterialReachTest, "BR.Blood.ArterialReach", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRBloodArterialReachTest::RunTest(const FString& Parameters)
{
	// report: Bernoulli 5.5 m/s at 120 mmHg (1.5 m rise, ~3 m drag-free range); tract / clothing losses -> 0.3-1.5 m in game;
	// peaks shrink as MAP falls. Systolic jet from an opening 1.2 m above the floor, horizontal.
	const BRBlood::FConfig C = BRBloodTestImpl::LoadCfg();
	const float HoleMm2 = 4.9f;   // 2.5 mm side hole (sheep carotid calibration)
	const float Dj = FMath::Sqrt(4.f * HoleMm2 * 1e-6f / UE_PI);
	const float Dd = FMath::Clamp(C.Arterial.JetDropK * Dj, C.Arterial.DropMinMm * 1e-3f, C.Arterial.DropMaxMm * 1e-3f);
	float Prev = 1e9f;
	for (const float Map : {93.f, 60.f, 40.f})
	{
		float Pmax = 0.f;
		for (int32 I = 0; I < 256; ++I)
		{
			Pmax = FMath::Max(Pmax, BRBlood::ArterialPressure(C.Arterial, Map, I / 256.f));
		}
		const float V = BRBlood::JetSpeed(C.Arterial, C.Fluid, Pmax);
		const float R = BRBloodTestImpl::RangeM(C.Fluid, Dd, V, 1.2f);
		BRB_INFO(TEXT("MAP %.0f: systolic %.0f mmHg -> jet %.2f m/s, %.1f mm drops reach %.2f m from 1.2 m (report: 0.3-1.5 m, shrinking with MAP)"), Map, Pmax, V, Dd * 1e3f, R);
		if (Map > 90.f)
		{
			TestTrue(TEXT("arterial spurt reach 0.3-1.5 m at normal pressure"), R >= 0.3f && R <= 1.5f);
		}
		TestTrue(TEXT("reach shrinks as MAP falls"), R < Prev);
		Prev = R;
	}
	return true;
}

#endif
