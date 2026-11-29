// TERRAIN (wave 3): console tools + spike tests of the terrain dig system (br.terrain.*).
//   br.terrain.Stats                         counters / timings / heightfield swaps
//   br.terrain.Reset                         ResetAll (what key H does)
//   br.terrain.HoleTest [x y half bodies]    S1: raw collision hole (2*half quads square) without a patch, traces before /
//                                            after, N physics cubes dropped through it, restore after 4 s (timings logged)
//   br.terrain.Dig x y [mass_g speed_ms angle_deg count spread_cm]   simulated bullet craters (no trace; S3 / unit use)
//   br.terrain.Blast x y z kg                ground crater of a blast (OnBlast only, no blast wave)
//   br.terrain.Probe x y                     landscape height (our Chaos sampling) vs a line trace vs patch height
//   br.terrain.Depth x y [r]                 crater depth below the original ground at XY + deepest point within r
//   br.terrain.BlastGround x y [kg]          charge lying on the current ground (crater floor) -> ApplyBlast
//   br.terrain.ShootClump x y [r gun]        a real bullet at the nearest fragment (thrown clump) near XY
#include "TerrainDig/BRTerrainDigSubsystem.h"
#include "TerrainDig/BRTerrainDigInternal.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Engine/Engine.h"
#include "Engine/OverlapResult.h"
#include "Engine/TextureRenderTarget2D.h"
#include "TextureResource.h"
#include "RenderingThread.h"
#include "EngineUtils.h"

namespace
{
void BrtRun(UWorld* W, const TCHAR* Cmd, const TArray<FString>& A)
{
	if (UBRTerrainDigSubsystem* T = W ? W->GetSubsystem<UBRTerrainDigSubsystem>() : nullptr)
	{
		T->ConsoleCmd(Cmd, A);
	}
}
#define BRT_CMD(Name, Help) \
	static FAutoConsoleCommandWithWorldAndArgs UE_JOIN(GBrTerrainCmd, __LINE__)(TEXT("br.terrain." Name), TEXT(Help), \
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W) { BrtRun(W, TEXT(Name), A); }));
BRT_CMD("Stats", "Terrain dig counters, timings, heightfield swaps.")
BRT_CMD("Reset", "Removes every terrain patch, restores landscape collision + render mask (key H does this too).")
BRT_CMD("HoleTest", "br.terrain.HoleTest [x y half bodies]: S1 collision hole spike (raw hole, cubes fall through, restore after 4 s).")
BRT_CMD("Dig", "br.terrain.Dig x y [mass_g speed_ms angle_deg count spread_cm]: simulated bullet craters at XY.")
BRT_CMD("Blast", "br.terrain.Blast x y z kg: ground crater of a blast (no blast wave).")
BRT_CMD("Probe", "br.terrain.Probe x y: landscape height sampling vs line trace vs patch height.")
BRT_CMD("Depth", "br.terrain.Depth x y: crater depth below the original ground.")
BRT_CMD("BlastGround", "br.terrain.BlastGround x y [kg]: a charge lying on the current ground at XY (full ApplyBlast path).")
BRT_CMD("MaskTest", "br.terrain.MaskTest x y [half v]: writes the render hole mask (no patch) - a visible hole proves the masked material chain.")
BRT_CMD("Find", "br.terrain.Find <substring>: actors whose name / tag contains it (location, bounds).")
BRT_CMD("ShootClump", "br.terrain.ShootClump x y [radius_cm gun]: fires a real bullet at the nearest destruction fragment (soil clump) near XY.")
#undef BRT_CMD
double BrtArg(const TArray<FString>& A, int32 I, double D) { return A.IsValidIndex(I) ? FCString::Atod(*A[I]) : D; }
}

void UBRTerrainDigSubsystem::ConsoleCmd(const FString& Cmd, const TArray<FString>& A)
{
	using namespace BRTerrain;
	UWorld* W = GetWorld();
	FBRTerrainState& Z = S();
	EnsureScanned();
	if (Cmd == TEXT("Stats"))
	{
		UE_LOG(LogBRTerrain, Display, TEXT("%s"), *StatsString());
		return;
	}
	if (Cmd == TEXT("Reset"))
	{
		ResetAll();
		return;
	}
	if (Cmd == TEXT("Probe") || Cmd == TEXT("Depth"))
	{
		const FVector2d XY(BrtArg(A, 0, 1500.0), BrtArg(A, 1, 400.0));
		double Lz = 0.0, Gz = 0.0;
		bool bL = false;
		FString Land = TEXT("-");
		for (const FLand& L : Z.Lands)
		{
			if (LandHeight(L, XY, Lz))
			{
				bL = true;
				Land = L.Label;
				break;
			}
		}
		const bool bG = GroundHeight(XY, Gz);
		FHitResult H;
		const bool bT = W && W->LineTraceSingleByChannel(H, FVector(XY.X, XY.Y, 100000.0), FVector(XY.X, XY.Y, -100000.0), ECC_Visibility,
		                                                 FCollisionQueryParams(SCENE_QUERY_STAT(BRTerrainProbe), true));
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN %s (%.0f %.0f): land %s %s z %.2f | ground (patch-aware) %s %.2f | depth %.2f cm | trace %s z %.2f on %s"),
		       *Cmd, XY.X, XY.Y, *Land, bL ? TEXT("ok") : TEXT("none"), Lz, bG ? TEXT("ok") : TEXT("none"), Gz, bL && bG ? Lz - Gz : 0.0,
		       bT ? TEXT("hit") : TEXT("miss"), bT ? H.ImpactPoint.Z : 0.0, bT && H.GetComponent() ? *H.GetComponent()->GetName() : TEXT("-"));
		if (Cmd == TEXT("Depth"))
		{
			// deepest point of the dug ground within R (cm) of XY, and the dug volume of the tiles there
			const double R = BrtArg(A, 2, 150.0);
			double Best = 0.0, Rim = 0.0, Dug = 0.0;
			FVector2d BestP = XY;
			for (const TPair<FIntVector, TSharedPtr<FTile>>& It : Z.Tiles)
			{
				const FTile& T = *It.Value;
				const TArray<float>& B = *T.Base;
				bool bNear = false;
				for (int32 I = 0; I < T.H.Num(); ++I)
				{
					const FVector2d P = T.Origin + FVector2d((I % T.N) * T.Step, (I / T.N) * T.Step);
					if (FVector2d::Distance(P, XY) > R)
					{
						continue;
					}
					bNear = true;
					const double D = B[I] - T.H[I];
					if (D > Best)
					{
						Best = D;
						BestP = P;
					}
					Rim = FMath::Max(Rim, -D);
				}
				Dug += bNear ? T.DugCm3 : 0.0;
			}
			UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN Depth within %.0f cm of (%.0f %.0f): deepest %.2f cm at (%.0f %.0f), highest rim %.2f cm, dug %.2f L in those tiles"),
			       R, XY.X, XY.Y, Best, BestP.X, BestP.Y, Rim, Dug / 1000.0);
		}
		return;
	}
	if (Cmd == TEXT("MaskTest"))
	{
		// writes the render hole mask over (2*half)^2 landscape quads at XY WITHOUT a patch: a visible hole in the landscape
		// render proves the masked material + RT + MPC chain; v = 0 clears it. Reads the texel back.
		const FVector2d XY(BrtArg(A, 0, 1500.0), BrtArg(A, 1, 400.0));
		const int32 Half = FMath::Max(1, static_cast<int32>(BrtArg(A, 2, 6.0)));
		const uint8 V = BrtArg(A, 3, 1.0) > 0.5 ? 255 : 0;
		for (FLand& L : Z.Lands)
		{
			double Lz;
			if (!LandHeight(L, XY, Lz))
			{
				continue;
			}
			const FIntPoint Q(FMath::FloorToInt((XY.X - L.Origin.X) / L.QuadCm), FMath::FloorToInt((XY.Y - L.Origin.Y) / L.QuadCm));
			WriteMask(L, Q - FIntPoint(Half, Half), Q + FIntPoint(Half, Half), V);
			UTextureRenderTarget2D* Rt = L.Mask.Get();
			FTextureRenderTargetResource* Res = Rt ? Rt->GameThread_GetRenderTargetResource() : nullptr;
			FlushRenderingCommands();
			TArray<FColor> Px;
			const FIntPoint T = Q - L.MaskOrigin;
			const bool bRead = Res && Res->ReadPixels(Px, FReadSurfaceDataFlags(RCM_UNorm), FIntRect(T.X, T.Y, T.X + 1, T.Y + 1));
			UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN MaskTest %s quad (%d %d) texel (%d %d) <- %d: RT %s %dx%d fmt %d res %s | readback %s %d %d %d %d"),
			       *L.Label, Q.X, Q.Y, T.X, T.Y, V, Rt ? *Rt->GetName() : TEXT("none"), Rt ? Rt->SizeX : 0, Rt ? Rt->SizeY : 0, Rt ? static_cast<int32>(Rt->GetFormat()) : -1,
			       Res ? TEXT("ok") : TEXT("null"), bRead ? TEXT("ok") : TEXT("FAILED"), Px.Num() ? Px[0].R : -1, Px.Num() ? Px[0].G : -1, Px.Num() ? Px[0].B : -1, Px.Num() ? Px[0].A : -1);
			break;
		}
		return;
	}
	if (Cmd == TEXT("Find"))
	{
		const FString Sub = A.IsValidIndex(0) ? A[0] : FString(TEXT("drum"));
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			if (It->GetName().Contains(Sub) || It->Tags.ContainsByPredicate([&Sub](const FName& T) { return T.ToString().Contains(Sub); }))
			{
				FVector O, E;
				It->GetActorBounds(false, O, E);
				UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN Find %s: %s at (%.0f %.0f %.1f) bounds centre z %.1f extent (%.0f %.0f %.0f) rot %s"), *Sub, *It->GetName(),
				       It->GetActorLocation().X, It->GetActorLocation().Y, It->GetActorLocation().Z, O.Z, E.X, E.Y, E.Z, *It->GetActorRotation().ToString());
			}
		}
		return;
	}
	if (Cmd == TEXT("BlastGround"))
	{
		// a charge lying ON the current ground at XY (crater floor if dug): the full blast path (UBRDestructionSubsystem::ApplyBlast)
		const FVector2d XY(BrtArg(A, 0, 2500.0), BrtArg(A, 1, -300.0));
		double Gz = 0.0;
		if (GroundHeight(XY, Gz))
		{
			if (UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
			{
				UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN BlastGround %.2f kg on the ground at (%.0f %.0f %.1f)"), BrtArg(A, 2, 1.0), XY.X, XY.Y, Gz);
				D->ApplyBlast(FVector(XY.X, XY.Y, Gz + 3.0), static_cast<float>(BrtArg(A, 2, 1.0)));
			}
		}
		return;
	}
	if (Cmd == TEXT("Dig"))
	{
		// simulated rounds: from the -X side (shooter) at angle_deg below the horizon, scattered by spread_cm
		const FVector2d XY(BrtArg(A, 0, 1500.0), BrtArg(A, 1, 400.0));
		const double MassKg = BrtArg(A, 2, 4.0) / 1000.0, Speed = BrtArg(A, 3, 900.0), Ang = FMath::DegreesToRadians(BrtArg(A, 4, 30.0));
		const int32 Count = FMath::Max(1, static_cast<int32>(BrtArg(A, 5, 1.0)));
		const double Spread = BrtArg(A, 6, 0.0);
		const FVector Dir(FMath::Cos(Ang), 0.0, -FMath::Sin(Ang));
		int32 Ok = 0;
		for (int32 I = 0; I < Count; ++I)
		{
			const FVector2d P = XY + FVector2d(FMath::FRandRange(-1.0, 1.0), FMath::FRandRange(-1.0, 1.0)) * Spread;
			double Gz = 0.0;
			if (!GroundHeight(P, Gz))
			{
				continue;
			}
			int32 Li = INDEX_NONE;
			for (int32 K = 0; K < Z.Lands.Num() && Li == INDEX_NONE; ++K)
			{
				double Lz;
				Li = LandHeight(Z.Lands[K], P, Lz) ? K : INDEX_NONE;
			}
			FBRDestHit B;
			B.MassKg = static_cast<float>(MassKg);
			B.SpeedMs = static_cast<float>(Speed);
			B.DiameterM = 0.0057f;
			B.EnergyJ = 0.5f * B.MassKg * B.SpeedMs * B.SpeedMs;
			B.Dir = Dir;
			FDig Dg;
			const bool bPl = PlanBullet(DigCfg(), FVector(P.X, P.Y, Gz), Dir, FVector::UpVector, B, Dg);
			const BRTerrainCrater::FCrater& Cr = Dg.Cr;
			Ok += (Li != INDEX_NONE && bPl && DigCrater(Li, Dg)) ? 1 : 0;
			if (I == 0)
			{
				UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN Dig crater: R %.2f cm x%.2f, depth %.2f cm, volume %.1f cm3, rim %.2f cm"), Cr.RadiusCm, Cr.Elong, Cr.DepthCm, Cr.VolumeCm3, Cr.RimCm);
			}
		}
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN Dig: %d / %d craters queued at (%.0f %.0f)"), Ok, Count, XY.X, XY.Y);
		return;
	}
	if (Cmd == TEXT("ShootClump"))
	{
		// nearest destruction fragment (thrown soil clump) within R of XY: a real bullet at it from 2 m (br.Fire path)
		const FVector2d XY(BrtArg(A, 0, 2500.0), BrtArg(A, 1, -300.0));
		const double R = BrtArg(A, 2, 800.0);
		const FString Gun = A.IsValidIndex(3) ? A[3] : FString(TEXT("m700"));
		UBRDestructionSubsystem* D = W ? W->GetSubsystem<UBRDestructionSubsystem>() : nullptr;
		double Gz = 0.0;
		GroundHeight(XY, Gz);
		TArray<FOverlapResult> Ov;
		W->OverlapMultiByObjectType(Ov, FVector(XY.X, XY.Y, Gz), FQuat::Identity, FCollisionObjectQueryParams(FCollisionObjectQueryParams::AllDynamicObjects),
		                            FCollisionShape::MakeSphere(static_cast<float>(R)), FCollisionQueryParams(SCENE_QUERY_STAT(BRTerrainClump), false));
		UPrimitiveComponent* Best = nullptr;
		double BestD = TNumericLimits<double>::Max();
		for (const FOverlapResult& O : Ov)
		{
			UPrimitiveComponent* C = O.GetComponent();
			if (C && D && D->IsFragment(C) && C->Bounds.SphereRadius < 40.0)
			{
				const double Dd = FVector::Dist2D(C->Bounds.Origin, FVector(XY.X, XY.Y, 0.0));
				if (Dd < BestD)
				{
					BestD = Dd;
					Best = C;
				}
			}
		}
		if (!Best)
		{
			UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN ShootClump: no fragment within %.0f cm of (%.0f %.0f)"), R, XY.X, XY.Y);
			return;
		}
		const FVector T = Best->Bounds.Origin;
		const FVector F = T + FVector(-40.0, 25.0, 180.0);   // steep, from above: nothing else in the way
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN ShootClump: %s (radius %.1f cm, %.2f kg) at (%.0f %.0f %.0f) <- %s"), *Best->GetName(), Best->Bounds.SphereRadius,
		       Best->IsSimulatingPhysics() ? Best->GetMass() : 0.f, T.X, T.Y, T.Z, *Gun);
		GEngine->Exec(W, *FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *Gun, F.X, F.Y, F.Z, T.X, T.Y, T.Z));
		return;
	}
	if (Cmd == TEXT("Blast"))
	{
		OnBlast(FVector(BrtArg(A, 0, 1500.0), BrtArg(A, 1, 400.0), BrtArg(A, 2, 0.0)), static_cast<float>(BrtArg(A, 3, 1.0)));
		return;
	}
	if (Cmd == TEXT("HoleTest"))
	{
		FBRTerrainState::FHoleTest& T = Z.Test;
		if (T.bActive)
		{
			UE_LOG(LogBRTerrain, Warning, TEXT("BRTERRAIN HoleTest already running"));
			return;
		}
		const FVector2d XY(BrtArg(A, 0, 1500.0), BrtArg(A, 1, 400.0));
		const int32 Half = FMath::Max(1, static_cast<int32>(BrtArg(A, 2, 4.0)));
		const int32 NB = FMath::Clamp(static_cast<int32>(BrtArg(A, 3, 50.0)), 0, 400);
		int32 Li = INDEX_NONE;
		double Gz = 0.0;
		for (int32 K = 0; K < Z.Lands.Num() && Li == INDEX_NONE; ++K)
		{
			Li = LandHeight(Z.Lands[K], XY, Gz) ? K : INDEX_NONE;
		}
		if (Li == INDEX_NONE)
		{
			UE_LOG(LogBRTerrain, Warning, TEXT("BRTERRAIN HoleTest: no landscape at (%.0f %.0f)"), XY.X, XY.Y);
			return;
		}
		FLand& L = Z.Lands[Li];
		const FIntPoint Q(FMath::FloorToInt((XY.X - L.Origin.X) / L.QuadCm), FMath::FloorToInt((XY.Y - L.Origin.Y) / L.QuadCm));
		T.Land = Li;
		T.Q0 = Q - FIntPoint(Half, Half);
		T.Q1 = Q + FIntPoint(Half, Half);
		T.Center = FVector(XY.X, XY.Y, Gz);
		T.GroundZ = Gz;
		auto Trace = [W](const FVector& C, FString& What) -> double
		{
			FHitResult H;
			if (W->LineTraceSingleByChannel(H, C + FVector(0, 0, 300), C - FVector(0, 0, 3000), ECC_Visibility, FCollisionQueryParams(SCENE_QUERY_STAT(BRTerrainHole), true)))
			{
				What = H.GetComponent() ? H.GetComponent()->GetName() : TEXT("?");
				return H.ImpactPoint.Z;
			}
			What = TEXT("nothing");
			return 0.0;
		};
		FString Wb, Wa;
		const double Zb = Trace(T.Center, Wb);
		const double SwapMs = TestHole(L, T.Q0, T.Q1, true);
		const double Za = Trace(T.Center, Wa);
		// a second swap of the same component (steady-state cost: samples already captured)
		const double SwapMs2 = TestHole(L, T.Q0, T.Q1, true);
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN HoleTest S1 on %s quads [%d,%d]-[%d,%d] (%.0f x %.0f cm): swap %.3f ms (first, incl. sample capture), %.3f ms (again) | %s"),
		       *L.Label, T.Q0.X, T.Q0.Y, T.Q1.X, T.Q1.Y, (T.Q1.X - T.Q0.X) * L.QuadCm, (T.Q1.Y - T.Q0.Y) * L.QuadCm, SwapMs, SwapMs2, *HfStats(L));
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN HoleTest trace down at the centre: before z %.1f on %s | after z %.1f on %s -> %s"),
		       Zb, *Wb, Za, *Wa, Wa != Wb ? TEXT("PASSES the hole") : TEXT("STILL BLOCKED"));
		// bodies: 15 cm cubes spread over the hole, 1-3 m above it
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		T.Bodies.Reset();
		const double HalfCm = Half * L.QuadCm;
		for (int32 I = 0; I < NB && Cube; ++I)
		{
			const FVector P = T.Center + FVector(FMath::FRandRange(-0.7, 0.7) * HalfCm, FMath::FRandRange(-0.7, 0.7) * HalfCm, FMath::FRandRange(100.0, 300.0));
			FActorSpawnParameters Sp;
			Sp.ObjectFlags = RF_Transient;
			Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AStaticMeshActor* Ac = W->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform(FRotator(FMath::FRandRange(0.f, 90.f), FMath::FRandRange(0.f, 90.f), 0.f), P, FVector(0.15)), Sp);
			if (!Ac)
			{
				continue;
			}
			UStaticMeshComponent* Sm = Ac->GetStaticMeshComponent();
			Sm->SetMobility(EComponentMobility::Movable);
			Sm->SetStaticMesh(Cube);
			Sm->SetCollisionProfileName(TEXT("PhysicsActor"));
			Sm->SetSimulatePhysics(true);
			T.Bodies.Add(Sm);
		}
		T.bActive = true;
		T.Phase = 1;
		T.T0 = Z.Now;
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN HoleTest: %d cubes dropped over the hole, checking in 4 s"), T.Bodies.Num());
		return;
	}
}

void UBRTerrainDigSubsystem::TickTests(float Dt)
{
	using namespace BRTerrain;
	FBRTerrainState& Z = S();
	FBRTerrainState::FHoleTest& T = Z.Test;
	if (!T.bActive || Z.Now - T.T0 < 4.0)
	{
		return;
	}
	int32 Below = 0, Alive = 0;
	double MinZ = TNumericLimits<double>::Max();
	for (const TWeakObjectPtr<UStaticMeshComponent>& B : T.Bodies)
	{
		if (UStaticMeshComponent* C = B.Get())
		{
			++Alive;
			const double Bz = C->GetComponentLocation().Z;
			MinZ = FMath::Min(MinZ, Bz);
			Below += Bz < T.GroundZ - 50.0 ? 1 : 0;
		}
	}
	FLand& L = Z.Lands[T.Land];
	// restore = the real hole state (tiles) on the touched components
	TSet<int32> Hfs;
	HfsForQuads(L, T.Q0, T.Q1, Hfs);
	int32 Sw = 0;
	const double Ms = ApplyHoles(L, Z.HoleQuads.IsValidIndex(T.Land) ? Z.HoleQuads[T.Land] : TSet<FIntPoint>(), Hfs, Sw);
	FHitResult H;
	const bool bHit = GetWorld()->LineTraceSingleByChannel(H, T.Center + FVector(0, 0, 300), T.Center - FVector(0, 0, 3000), ECC_Visibility,
	                                                       FCollisionQueryParams(SCENE_QUERY_STAT(BRTerrainHole), true));
	UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN HoleTest result: %d / %d cubes fell through (lowest z %.0f, ground %.0f) | restore %.3f ms (%d swaps) | trace after restore: %s z %.1f"),
	       Below, Alive, MinZ, T.GroundZ, Ms, Sw, bHit ? *H.GetComponent()->GetName() : TEXT("nothing"), bHit ? H.ImpactPoint.Z : 0.0);
	for (const TWeakObjectPtr<UStaticMeshComponent>& B : T.Bodies)
	{
		if (UStaticMeshComponent* C = B.Get())
		{
			C->GetOwner()->Destroy();
		}
	}
	T.Bodies.Reset();
	T.bActive = false;
	T.Phase = 0;
}
