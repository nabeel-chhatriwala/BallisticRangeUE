// Automation tests for BRPlastic (agent PLASTIC): "BR.Plastic.*". Headless:
//   UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests BR.Plastic; Quit" -unattended -nullrhi -NoSound [-BRPlasticOut=<dir>]
// Every case runs the integration order PIPE uses (lattice load -> ApplyDamage with bSkipDish -> Step / ApplyToMesh until
// settled -> TakeTears -> BRMeshOps::TearAt), logs one "BRPlasticTest" line (dent profile, timings, lattice stats) and
// writes <case>_before.obj / <case>_after.obj (+ <case>_hit.txt) for the Blender review renders.
#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Destruction/BRPlastic.h"
#include "Destruction/BRMeshOps.h"
#include "Data/BRBehaviour.h"
#include "GunData.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Generators/GridBoxMeshGenerator.h"
#include "Generators/MinimalBoxMeshGenerator.h"
#include "Generators/SweepGenerator.h"

namespace BRPlasticTest
{
	using namespace UE::Geometry;
	static const char* GGuns[] = { "p17", "ar15", "m700", "m82" };

	static FString OutDir()
	{
		FString Dir;
		if (!FParse::Value(FCommandLine::Get(), TEXT("BRPlasticOut="), Dir)) Dir = FPaths::ProjectSavedDir() / TEXT("BRPlastic");
		IFileManager::Get().MakeDirectory(*Dir, true);
		return Dir;
	}

	static FBRDestHit PlasticBullet(const char* GunId)
	{
		FBRDestHit H;
		const BR::Gun* G = BR::FindGun(GunId);
		const BR::Caliber& C = BR::CaliberOf(*G);
		H.MassKg = float(C.mass_kg);
		H.DiameterM = float(C.diameter_m);
		H.SpeedMs = float(G->muzzle_velocity_ms * 0.97);   // ~25-50 m downrange
		H.EnergyJ = 0.5f * H.MassKg * H.SpeedMs * H.SpeedMs;
		return H;
	}

	static void Finalize(FDynamicMesh3& M)
	{
		if (!M.HasAttributes()) M.EnableAttributes();
		if (!M.Attributes()->HasMaterialID()) M.Attributes()->EnableMaterialID();
		for (int32 T : M.TriangleIndicesItr()) M.Attributes()->GetMaterialID()->SetValue(T, 0);
	}

	/** Thin sheet as a closed box (front face at X = -T/2 faces the shooter at -X). Edge 0 = 12-triangle box (coarse
	 *  sign), else a gridded box. */
	static FDynamicMesh3 MakeSheet(double TCm, double HalfCm, int32 Edge)
	{
		FDynamicMesh3 M;
		if (Edge <= 1)
		{
			FMinimalBoxMeshGenerator G;
			G.Box = FOrientedBox3d(FVector3d::Zero(), FVector3d(TCm * 0.5, HalfCm, HalfCm));
			M.Copy(&G.Generate());
		}
		else
		{
			FGridBoxMeshGenerator G;
			G.Box = FOrientedBox3d(FVector3d::Zero(), FVector3d(TCm * 0.5, HalfCm, HalfCm));
			G.EdgeVertices = FIndex3i(2, Edge, Edge);
			M.Copy(&G.Generate());
		}
		Finalize(M);
		return M;
	}

	/** Single-skin drum (55 gal: r 28, h 88 cm), axis Z from 0 to H, 48 sides (long thin side triangles). */
	static FDynamicMesh3 MakeDrum()
	{
		FCylinderGenerator G;
		G.Radius[0] = G.Radius[1] = 28.f;
		G.Height = 88.f;
		G.AngleSamples = 48;
		G.bCapped = true;
		FDynamicMesh3 M;
		M.Copy(&G.Generate());
		Finalize(M);
		return M;
	}

	struct FPlasticCase
	{
		FString Name;
		FDynamicMesh3 Mesh;
		FVector3d P, N, D;            // hit (local cm), surface normal (toward shooter), bullet direction
		FName MatId = FName("sheet_steel");
		EBRDestMat Arch = EBRDestMat::SheetMetal;
		double GaugeCm = 0.12;
		bool bDrum = false;
	};

	struct FOut
	{
		double DentCm = 0, Dent1 = 0, Dent2 = 0, Dent4 = 0, Dent8 = 0, BulgeBackCm = 0;
		double BuildSolveWriteMs = 0, OpsMs = 0, TearMs = 0, StepMs = 0;
		int32 Tears = 0, Steps = 0, TrisBefore = 0, TrisAfter = 0;
		FString Desc;
		bool bValid = true;
		bool bNaN = false;
	};

	/** Dent profile: displacement of the struck surface along D in radial bins (0.25 cm) around the hit axis. The MIN per
	 *  bin is the struck skin (the back skin of a double-skinned sheet is one gauge further, petals fold further). */
	static void Profile(const FPlasticCase& C, const FDynamicMesh3& M, FOut& O)
	{
		const int32 NB = 64;
		double Mn[NB]; int32 Cnt[NB];
		for (int32 K = 0; K < NB; ++K) { Mn[K] = 1e9; Cnt[K] = 0; }
		for (int32 V : M.VertexIndicesItr())
		{
			const FVector3d P = M.GetVertex(V);
			if (P.ContainsNaN()) { O.bNaN = true; continue; }
			double Disp, Rho;
			if (C.bDrum)
			{
				const double Rr = FVector2d(P.X, P.Y).Size();
				if (P.Z < 2 || P.Z > 86 || Rr < 10) continue;
				Disp = 28.0 - Rr;
				double Da = FMath::Atan2(P.Y, P.X) - FMath::Atan2(C.P.Y, C.P.X);
				while (Da > PI) Da -= 2 * PI;
				while (Da < -PI) Da += 2 * PI;
				Rho = FMath::Sqrt(FMath::Square(Da * 28.0) + FMath::Square(P.Z - C.P.Z));
			}
			else
			{
				if (FMath::Abs(P.Y) > 29.5 || FMath::Abs(P.Z) > 29.5) continue;
				Disp = P.X - C.P.X;
				if (Disp < -3.0 || Disp > 8.0) continue;
				Rho = FVector2d(P.Y - C.P.Y, P.Z - C.P.Z).Size();
			}
			const int32 B = FMath::FloorToInt(Rho / 0.25);
			if (B < 0 || B >= NB) continue;
			Mn[B] = FMath::Min(Mn[B], Disp);
			++Cnt[B];
		}
		auto At = [&](double Rr) { const int32 B = FMath::Clamp(FMath::FloorToInt(Rr / 0.25), 0, NB - 1); return Cnt[B] ? FMath::Max(0.0, Mn[B]) : 0.0; };
		double Mx = 0;
		for (int32 K = 0; K < NB; ++K) if (Cnt[K] >= 2) Mx = FMath::Max(Mx, Mn[K]);
		O.DentCm = Mx; O.Dent1 = At(1.0); O.Dent2 = At(2.0); O.Dent4 = At(4.0); O.Dent8 = At(8.0);
	}

	/** One shot through the full integration order. bRich = ImpulseHit (full ballistics) else plain Impulse (PIPE today). */
	static void PlasticShoot(FPlasticCase& C, TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe>& Lat, const FBRDestHit& Bw, const FVector3d& P, bool bRich, int32 Seed, FOut& O)
	{
		FBRDestHit B = Bw;
		B.MaterialId = C.MatId;
		const FBRPenetration Pen = BRMeshOps::Penetrate(C.Arch, B, float(C.GaugeCm));
		BRMeshOps::FLocalHit LH;
		LH.Point = P; LH.Normal = C.N; LH.Dir = C.D; LH.World = B; LH.Pen = Pen; LH.ThicknessCm = float(C.GaugeCm); LH.Seed = Seed;
		const BRPlastic::FParams Prm = BRPlastic::ResolveParams(C.Arch, C.MatId);
		const BRMeshOps::FMaterialParams Mp = BRMeshOps::ResolveParams(C.Arch, C.MatId);
		const double T0 = FPlatformTime::Seconds();
		if (!Lat.IsValid())
		{
			BRPlastic::FBuildInput In;
			In.Mesh = &C.Mesh;
			In.Params = Prm;
			In.Params.ThicknessCm = C.GaugeCm;
			In.HitLocal = FVector(P);
			In.HitNormalLocal = FVector(C.N);
			In.RadiusCm = 30.0;
			Lat = BRPlastic::Build(In);
		}
		const double J = B.MassKg * FMath::Max(0.f, B.SpeedMs - (Pen.bPerforates ? Pen.ExitSpeedMs : 0.f));
		const double Rc = FMath::Max(double(Pen.EntryRadiusCm), B.DiameterM * 50.0);
		if (bRich) BRPlastic::ImpulseHit(*Lat, LH, J, Rc, false);
		else BRPlastic::Impulse(*Lat, FVector(P), FVector(C.D), J, FMath::Max(0.3, Rc));
		const double T1 = FPlatformTime::Seconds();
		LH.bSkipDish = true;
		BRMeshOps::ApplyDamage(C.Mesh, Mp, LH, 1);
		const double T2 = FPlatformTime::Seconds();
		double StepMs = 0, TearMs = 0;
		for (int32 K = 0; K < 400; ++K)
		{
			const double S0 = FPlatformTime::Seconds();
			const bool bMoving = BRPlastic::Step(*Lat, 1.0 / 30.0);
			BRPlastic::ApplyToMesh(*Lat, C.Mesh);
			StepMs += (FPlatformTime::Seconds() - S0) * 1000.0;
			++O.Steps;
			TArray<BRPlastic::FTear> Tears;
			BRPlastic::TakeTears(*Lat, Tears);
			for (const BRPlastic::FTear& Tr : Tears)
			{
				const double U0 = FPlatformTime::Seconds();
				BRMeshOps::TearAt(C.Mesh, Mp, FVector3d(Tr.PosLocal), FVector3d(Tr.DirLocal), Tr.LenCm, 1, Seed + K);
				TearMs += (FPlatformTime::Seconds() - U0) * 1000.0;
				++O.Tears;
			}
			if (!bMoving && BRPlastic::IsSettled(*Lat)) break;
		}
		O.OpsMs += (T2 - T1) * 1000.0;
		O.StepMs += StepMs;
		O.TearMs += TearMs;
		O.BuildSolveWriteMs += (T1 - T0) * 1000.0 + StepMs;
	}

	static void Save(const FPlasticCase& C, const FString& Tag, const FDynamicMesh3& M)
	{
		BRMeshOps::WriteObj(M, OutDir() / FString::Printf(TEXT("%s_%s.obj"), *C.Name, *Tag));
	}

	static void SaveHit(const FPlasticCase& C)
	{
		FFileHelper::SaveStringToFile(FString::Printf(TEXT("%f %f %f %f %f %f\n"), C.P.X, C.P.Y, C.P.Z, C.D.X, C.D.Y, C.D.Z), *(OutDir() / (C.Name + TEXT("_hit.txt"))));
	}

	static FString Check(const FDynamicMesh3& M)
	{
		if (!M.CheckValidity(FDynamicMesh3::FValidityOptions::Permissive(), EValidityCheckFailMode::ReturnOnly)) return TEXT("mesh topology invalid");
		if (const FDynamicMeshAttributeSet* At = M.Attributes())
			for (int32 L = 0; L < At->NumNormalLayers(); ++L) if (!At->GetNormalLayer(L)->CheckValidity(true, EValidityCheckFailMode::ReturnOnly)) return TEXT("normal overlay invalid");
		for (int32 V : M.VertexIndicesItr()) if (M.GetVertex(V).ContainsNaN()) return TEXT("NaN vertex");
		return FString();
	}

	static FPlasticCase SheetCase(const FString& Name, int32 Edge, FName Mat = FName("sheet_steel"), EBRDestMat Arch = EBRDestMat::SheetMetal, double Gauge = 0.12)
	{
		FPlasticCase C;
		C.Name = Name;
		C.MatId = Mat; C.Arch = Arch; C.GaugeCm = Gauge;
		C.Mesh = MakeSheet(Gauge, 30.0, Edge);
		C.P = FVector3d(-0.5 * Gauge, 0, 0); C.N = FVector3d(-1, 0, 0); C.D = FVector3d(1, 0, 0);
		return C;
	}

	static FPlasticCase DrumCase(const FString& Name)
	{
		FPlasticCase C;
		C.Name = Name;
		C.Mesh = MakeDrum();
		C.bDrum = true;
		C.P = FVector3d(-28, 0, 44); C.N = FVector3d(-1, 0, 0); C.D = FVector3d(1, 0, 0);
		return C;
	}

	static void Log(FAutomationTestBase& T, const FPlasticCase& C, const FString& What, const FOut& O, const BRPlastic::FLattice* L)
	{
		const FString Line = FString::Printf(TEXT("BRPlasticTest %s %s: dent %.2f mm (r1 %.2f r2 %.2f r4 %.2f r8 %.2f mm) | plastic %.2f ms (steps %d) ops %.2f ms tears %d (%.2f ms) | tris %d -> %d | %s"),
			*C.Name, *What, O.DentCm * 10, O.Dent1 * 10, O.Dent2 * 10, O.Dent4 * 10, O.Dent8 * 10, O.BuildSolveWriteMs, O.Steps, O.OpsMs, O.Tears, O.TearMs,
			O.TrisBefore, O.TrisAfter, L ? *BRPlastic::Describe(*L) : TEXT("-"));
		T.AddInfo(Line);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		FFileHelper::SaveStringToFile(Line + TEXT("\n"), *(OutDir() / TEXT("summary.txt")), FFileHelper::EEncodingOptions::AutoDetect, &IFileManager::Get(), FILEWRITE_Append);
	}
}

using namespace BRPlasticTest;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRPlasticGunsTest, "BR.Plastic.Guns", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRPlasticGunsTest::RunTest(const FString&)
{
	IFileManager::Get().Delete(*(OutDir() / TEXT("summary.txt")));
	struct FMk { const TCHAR* Name; int32 Kind; };   // 0 grid sheet, 1 coarse sign, 2 drum, 3 mild 6 mm, 4 AR500 9.5 mm, 5 aluminium
	const FMk Kinds[] = { { TEXT("sheet"), 0 }, { TEXT("sign"), 1 }, { TEXT("drum"), 2 }, { TEXT("mild6"), 3 }, { TEXT("ar500"), 4 }, { TEXT("alu"), 5 } };
	for (const FMk& K : Kinds)
	{
		for (const char* Gun : GGuns)
		{
			const FString Name = FString::Printf(TEXT("%s_%s"), K.Name, ANSI_TO_TCHAR(Gun));
			FPlasticCase C;
			switch (K.Kind)
			{
			case 0: C = SheetCase(Name, 30); break;
			case 1: C = SheetCase(Name, 0); break;
			case 2: C = DrumCase(Name); break;
			case 3: C = SheetCase(Name, 20, FName("mild_steel"), EBRDestMat::SteelPlate, 0.6); break;
			case 4: C = SheetCase(Name, 20, FName("steel_ar500"), EBRDestMat::SteelPlate, 0.95); break;
			default: C = SheetCase(Name, 30, FName("aluminium"), EBRDestMat::SheetMetal, 0.1); break;
			}
			FOut O;
			O.TrisBefore = C.Mesh.TriangleCount();
			Save(C, TEXT("before"), C.Mesh);
			SaveHit(C);
			TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe> L;
			PlasticShoot(C, L, PlasticBullet(Gun), C.P, true, 11, O);
			O.TrisAfter = C.Mesh.TriangleCount();
			Profile(C, C.Mesh, O);
			Save(C, TEXT("after"), C.Mesh);
			Log(*this, C, TEXT("1 hit"), O, L.Get());
			const FString Bad = Check(C.Mesh);
			if (!Bad.IsEmpty()) AddError(FString::Printf(TEXT("%s: %s"), *Name, *Bad));
			if (O.BuildSolveWriteMs > 60.0) AddWarning(FString::Printf(TEXT("%s: plastic %.1f ms"), *Name, O.BuildSolveWriteMs));
			// physical sanity: hard AR500 must not dish visibly; a pistol must dimple thin sheet steel
			if (K.Kind == 4 && O.Dent4 > 0.05) AddError(FString::Printf(TEXT("%s: AR500 dished %.2f mm at 4 cm"), *Name, O.Dent4 * 10));
			if ((K.Kind == 0 || K.Kind == 1) && FCStringAnsi::Strcmp(Gun, "p17") == 0 && O.Dent2 < 0.05) AddError(FString::Printf(TEXT("%s: no pistol dimple (%.2f mm at 2 cm)"), *Name, O.Dent2 * 10));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRPlasticAccumulateTest, "BR.Plastic.Accumulate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRPlasticAccumulateTest::RunTest(const FString&)
{
	// sustained pistol fire into one spot of a sign / drum: dents add up (persistent strain), the sheet finally tears
	for (int32 Kind = 0; Kind < 3; ++Kind)
	{
		FPlasticCase C = Kind == 0 ? SheetCase(TEXT("acc_sheet"), 30) : Kind == 1 ? DrumCase(TEXT("acc_drum")) : SheetCase(TEXT("acc_alu"), 30, FName("aluminium"), EBRDestMat::SheetMetal, 0.1);
		Save(C, TEXT("before"), C.Mesh);
		SaveHit(C);
		TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe> L;
		FRandomStream Rng(7);
		FOut O;
		O.TrisBefore = C.Mesh.TriangleCount();
		TArray<double> Dents;
		for (int32 H = 0; H < 12; ++H)
		{
			const double Ang = Rng.FRandRange(0.f, 2.f * PI), Rr = Rng.FRandRange(0.f, 4.f);
			FVector3d P = C.P;
			if (C.bDrum) { const double A = Ang * 0.0 + Rr * FMath::Cos(Ang) / 28.0 + PI; P = FVector3d(28.0 * FMath::Cos(A), 28.0 * FMath::Sin(A), 44.0 + Rr * FMath::Sin(Ang)); }
			else P += FVector3d(0, Rr * FMath::Cos(Ang), Rr * FMath::Sin(Ang));
			PlasticShoot(C, L, PlasticBullet("p17"), P, true, 100 + H, O);
			Profile(C, C.Mesh, O);
			Dents.Add(O.DentCm);
		}
		O.TrisAfter = C.Mesh.TriangleCount();
		Save(C, TEXT("after"), C.Mesh);
		FString Seq;
		for (double D : Dents) Seq += FString::Printf(TEXT(" %.1f"), D * 10);
		Log(*this, C, FString::Printf(TEXT("12 x p17 (dent mm after each:%s)"), *Seq), O, L.Get());
		const FString Bad = Check(C.Mesh);
		if (!Bad.IsEmpty()) AddError(FString::Printf(TEXT("%s: %s"), *C.Name, *Bad));
		if (Dents.Num() > 3 && Dents.Last() + 1e-3 < Dents[0]) AddError(FString::Printf(TEXT("%s: dents did not accumulate"), *C.Name));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRPlasticBlastTest, "BR.Plastic.Blast", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRPlasticBlastTest::RunTest(const FString&)
{
	// 1 kg TNT 1.5 m / 3 m from a drum and a sign: blast impulse along the normals (BlastImpulse) and the PIPE path
	// (Impulse over the facing area)
	struct FB { const TCHAR* Name; int32 Kind; double DistM; bool bPipe; };
	const FB Cases[] = { { TEXT("blast_drum_1m5"), 2, 1.5, false }, { TEXT("blast_drum_3m"), 2, 3.0, false }, { TEXT("blast_drum_pipe_1m5"), 2, 1.5, true }, { TEXT("blast_sheet_2m"), 0, 2.0, false } };
	for (const FB& Bc : Cases)
	{
		FPlasticCase C = Bc.Kind == 2 ? DrumCase(Bc.Name) : SheetCase(Bc.Name, 30);
		Save(C, TEXT("before"), C.Mesh);
		SaveHit(C);
		float Kpa = 0, Imp = 0;
		BRBlast::Peak(1.0f, float(Bc.DistM), Kpa, Imp);
		const BRPlastic::FParams Prm = BRPlastic::ResolveParams(C.Arch, C.MatId);
		BRPlastic::FBuildInput In;
		In.Mesh = &C.Mesh; In.Params = Prm; In.Params.ThicknessCm = C.GaugeCm; In.HitLocal = FVector(C.P); In.HitNormalLocal = FVector(C.N); In.RadiusCm = 30;
		TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe> L = BRPlastic::Build(In);
		const FVector3d Src = C.P - C.D * (Bc.DistM * 100.0);
		const double Ir = 2.0 * Imp;   // normal reflection
		FOut O;
		O.TrisBefore = C.Mesh.TriangleCount();
		const double T0 = FPlatformTime::Seconds();
		if (Bc.bPipe)
		{
			const double A = C.bDrum ? 0.56 * 0.88 : 0.36;
			BRPlastic::Impulse(*L, FVector(C.P), FVector(C.D), Ir * A, FMath::Sqrt(A) * 50.0);
		}
		else BRPlastic::BlastImpulse(*L, FVector(Src), FVector(C.P), Imp, Bc.DistM);
		for (int32 K = 0; K < 600; ++K)
		{
			const bool bMoving = BRPlastic::Step(*L, 1.0 / 30.0);
			BRPlastic::ApplyToMesh(*L, C.Mesh);
			++O.Steps;
			TArray<BRPlastic::FTear> Tears;
			BRPlastic::TakeTears(*L, Tears);
			O.Tears += Tears.Num();
			if (!bMoving && BRPlastic::IsSettled(*L)) break;
		}
		O.BuildSolveWriteMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		O.TrisAfter = C.Mesh.TriangleCount();
		Profile(C, C.Mesh, O);
		Save(C, TEXT("after"), C.Mesh);
		Log(*this, C, FString::Printf(TEXT("1 kg at %.1f m (Ps %.0f kPa, i %.0f Pa s)"), Bc.DistM, Kpa, Imp), O, L.Get());
		const FString Bad = Check(C.Mesh);
		if (!Bad.IsEmpty()) AddError(FString::Printf(TEXT("%s: %s"), *C.Name, *Bad));
		// a local (pinned) patch cannot ovalize the whole drum: expect a cm-scale dent, not the full crush (known gap)
		if (Bc.Kind == 2 && Bc.DistM < 2 && O.DentCm < 0.3) AddError(FString::Printf(TEXT("%s: 1 kg at 1.5 m only dented the drum %.1f mm"), *C.Name, O.DentCm * 10));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBRPlasticPipePathTest, "BR.Plastic.PipePath", EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
bool FBRPlasticPipePathTest::RunTest(const FString&)
{
	// the call sequence PIPE uses today (plain Impulse with m dv and the contact radius), on the drum and a sign, all guns
	for (int32 Kind = 0; Kind < 2; ++Kind)
	{
		for (const char* Gun : GGuns)
		{
			FPlasticCase C = Kind == 0 ? DrumCase(FString::Printf(TEXT("pipe_drum_%s"), ANSI_TO_TCHAR(Gun))) : SheetCase(FString::Printf(TEXT("pipe_sign_%s"), ANSI_TO_TCHAR(Gun)), 0);
			TSharedPtr<BRPlastic::FLattice, ESPMode::ThreadSafe> L;
			FOut O;
			O.TrisBefore = C.Mesh.TriangleCount();
			PlasticShoot(C, L, PlasticBullet(Gun), C.P, false, 21, O);
			O.TrisAfter = C.Mesh.TriangleCount();
			Profile(C, C.Mesh, O);
			Log(*this, C, TEXT("plain Impulse"), O, L.Get());
			const FString Bad = Check(C.Mesh);
			if (!Bad.IsEmpty()) AddError(FString::Printf(TEXT("%s: %s"), *C.Name, *Bad));
		}
	}
	return true;
}
#endif
