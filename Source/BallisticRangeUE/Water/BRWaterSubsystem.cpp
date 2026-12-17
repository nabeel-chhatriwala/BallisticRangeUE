// LAKE agent: lake + water physics (see BRWaterSubsystem.h).
#include "Water/BRWaterSubsystem.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "Water/BRLakeActor.h"
#include "Weapon/BRShotSubsystem.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Landscape.h"
#include "LandscapeProxy.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Sound/SoundAttenuation.h"
#include "Async/ParallelFor.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRWater, Log, All);

namespace
{
constexpr float GRhoW = 1000.0f;   // kg/m3
constexpr float GG = 9.81f;
constexpr int32 GMaxRipples = 32;
constexpr int32 GMaxFloaters = 300;
}

void UBRWaterSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void UBRWaterSubsystem::Deinitialize()
{
	for (UBRLakeGrassToken* T : GrassTokens)
	{
		if (T)
		{
			ALandscapeProxy::RemoveExclusionBox(FWeakObjectPtr(T));
		}
	}
	GrassTokens.Reset();
	Super::Deinitialize();
}

USoundAttenuation* UBRWaterSubsystem::GetAttenuation()
{
	if (!Att)
	{
		Att = NewObject<USoundAttenuation>(this);
		FSoundAttenuationSettings& S = Att->Attenuation;
		S.bAttenuate = true;
		S.bSpatialize = true;
		S.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		S.dBAttenuationAtMax = -50.0f;
		S.AttenuationShape = EAttenuationShape::Sphere;
		S.AttenuationShapeExtents = FVector(300.0f, 0, 0);
		S.FalloffDistance = 60000.0f;
		S.bAttenuateWithLPF = true;
		S.LPFRadiusMin = 2000.0f;
		S.LPFRadiusMax = 40000.0f;
		S.LPFFrequencyAtMin = 20000.0f;
		S.LPFFrequencyAtMax = 2500.0f;
	}
	return Att;
}

// ----------------------------------------------------------------------------------------------------------- config
void UBRWaterSubsystem::LoadConfig()
{
	BRData::EnsureLoaded();
	CfgVersion = BRData::Version();
	FString Err;
	Cfg = BRData::LoadJsonFile(BRData::Root() / TEXT("water.json"), &Err);
	if (!Cfg.IsValid())
	{
		UE_LOG(LogBRWater, Warning, TEXT("BRWater: water.json not loaded (%s) - code defaults"), *Err);
	}
	if (!bReady)
	{
		// lake geometry only before the lake is built
		LevelCm = Cf(TEXT("lake.levelCm"), -45.0f);
		const TSharedPtr<FJsonValue> B = Cfg.IsValid() ? BRData::Get(Cfg, TEXT("lake.boxCm")) : nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (B.IsValid() && B->TryGetArray(Arr) && Arr->Num() == 4)
		{
			BoxX0 = (*Arr)[0]->AsNumber(); BoxY0 = (*Arr)[1]->AsNumber(); BoxX1 = (*Arr)[2]->AsNumber(); BoxY1 = (*Arr)[3]->AsNumber();
		}
		// W14 CORE: a map profile "lake": {"box": [x0, x1, y0, y1], "level": z} (metres) replaces water.json's lake geometry
		const FBRMapProfile& Prof = BRMap::Profile(GetWorld());
		if (!Prof.bLakeLegacy && Prof.bLake)
		{
			BoxX0 = FMath::Min(Prof.LakeX0, Prof.LakeX1) * 100.0f; BoxX1 = FMath::Max(Prof.LakeX0, Prof.LakeX1) * 100.0f;
			BoxY0 = FMath::Min(Prof.LakeY0, Prof.LakeY1) * 100.0f; BoxY1 = FMath::Max(Prof.LakeY0, Prof.LakeY1) * 100.0f;
			LevelCm = Prof.LakeLevelM * 100.0f;
		}
	}
	ApplyRenderConfig();
}

float UBRWaterSubsystem::Cf(const TCHAR* Path, float Default) const
{
	if (!Cfg.IsValid())
	{
		return Default;
	}
	// "a.b.<n>": element n of the array a.b
	const FString P(Path);
	int32 Dot;
	if (P.FindLastChar(TEXT('.'), Dot) && P.Mid(Dot + 1).IsNumeric())
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(Cfg, P.Left(Dot));
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		const int32 Idx = FCString::Atoi(*P.Mid(Dot + 1));
		if (V.IsValid() && V->TryGetArray(Arr) && Arr->IsValidIndex(Idx))
		{
			return (float)(*Arr)[Idx]->AsNumber();
		}
		return Default;
	}
	return (float)BRData::Num(Cfg, P, Default);
}

float UBRWaterSubsystem::CfRand(const TCHAR* Path, float Lo, float Hi)
{
	if (Cfg.IsValid())
	{
		const TSharedPtr<FJsonValue> V = BRData::Get(Cfg, Path);
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (V.IsValid() && V->TryGetArray(Arr) && Arr->Num() >= 2)
		{
			Lo = (*Arr)[0]->AsNumber(); Hi = (*Arr)[1]->AsNumber();
		}
	}
	return Rng.FRandRange(Lo, Hi);
}

FLinearColor UBRWaterSubsystem::CfColor(const TCHAR* Path, const FLinearColor& Default) const
{
	return Cfg.IsValid() ? BRData::Color(Cfg, Path, Default) : Default;
}

void UBRWaterSubsystem::SetConfigValue(const FString& Path, const FString& Value)
{
	if (!Cfg.IsValid())
	{
		Cfg = MakeShared<FJsonObject>();
	}
	BRData::Set(Cfg, Path, BRData::ParseLoose(Value));
	ApplyRenderConfig();
	UE_LOG(LogBRWater, Display, TEXT("BRWater: %s = %s"), *Path, *Value);
}

void UBRWaterSubsystem::ApplyRenderConfig()
{
	if (!Lake)
	{
		return;
	}
	TMap<FName, float> Sc;
	TMap<FName, FLinearColor> Ve;
	auto C3 = [&](const TCHAR* Key, const TCHAR* Param, const FLinearColor& Def) { Ve.Add(Param, CfColor(*FString::Printf(TEXT("render.%s"), Key), Def)); };
	auto S1 = [&](const TCHAR* Key, const TCHAR* Param, float Def) { Sc.Add(Param, Cf(*FString::Printf(TEXT("render.%s"), Key), Def)); };
	C3(TEXT("scatterPerM"), TEXT("Scatter"), FLinearColor(0.06f, 0.09f, 0.075f));
	C3(TEXT("absorbPerM"), TEXT("Absorb"), FLinearColor(0.42f, 0.16f, 0.30f));
	C3(TEXT("colorScaleBehind"), TEXT("BehindScale"), FLinearColor(1, 1, 1));
	C3(TEXT("foamColor"), TEXT("FoamColor"), FLinearColor(0.82f, 0.84f, 0.80f));
	C3(TEXT("siltColor"), TEXT("SiltColor"), FLinearColor(0.16f, 0.14f, 0.10f));
	C3(TEXT("underwaterFogPerM"), TEXT("UwFog"), FLinearColor(0.55f, 0.32f, 0.38f));
	C3(TEXT("underwaterColor"), TEXT("UwColor"), FLinearColor(0.05f, 0.09f, 0.07f));
	S1(TEXT("phaseG"), TEXT("PhaseG"), 0.25f);
	S1(TEXT("roughness"), TEXT("Rough"), 0.035f);
	S1(TEXT("roughnessFar"), TEXT("RoughFar"), 0.09f);
	S1(TEXT("normalStrength"), TEXT("NormalK"), 1.0f);
	S1(TEXT("waveTileM"), TEXT("WaveTile"), 4.0f);
	S1(TEXT("detailTileM"), TEXT("DetailTile"), 0.9f);
	S1(TEXT("rippleStrength"), TEXT("RipK"), 1.0f);
	S1(TEXT("simNormalStrength"), TEXT("SimK"), 1.0f);
	S1(TEXT("shoreFoam"), TEXT("ShoreFoam"), 0.35f);
	S1(TEXT("gustPatchM"), TEXT("GustPatch"), 28.0f);
	S1(TEXT("shoreWetCm"), TEXT("WetCm"), 28.0f);
	S1(TEXT("wetDarken"), TEXT("WetDarken"), 0.55f);
	S1(TEXT("silt"), TEXT("Silt"), 0.8f);
	S1(TEXT("caustics"), TEXT("Caustics"), 0.9f);
	Lake->ApplyParams(Sc, Ve);
}

FBox UBRWaterSubsystem::GetLakeBox() const
{
	return FBox(FVector(BoxX0, BoxY0, LevelCm - 400.0f), FVector(BoxX1, BoxY1, LevelCm + 200.0f));
}

// ------------------------------------------------------------------------------------------------------------- init
bool UBRWaterSubsystem::TryInit()
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return false;
	}
	TArray<ALandscapeProxy*> Lands;
	for (TActorIterator<ALandscapeProxy> It(W); It; ++It)
	{
		Lands.Add(*It);
	}
	if (Lands.Num() == 0)
	{
		return false;
	}
	if (CfgVersion < 0)
	{
		LoadConfig();
	}
	// W14 CORE: no lake on maps whose profile says "lake": null
	const FBRMapProfile& Prof = BRMap::Profile(W);
	if (!Prof.bLake)
	{
		UE_LOG(LogBRWater, Log, TEXT("BRWater: W14 CORE map %s has no lake (profile lake null) - lake disabled"), *Prof.ShortName);
		InitRetry = 1e9f;
		return false;
	}
	// finest landscape first (the 0.25 m near landscape covers the near basin; the 2 m one has a hole there)
	Lands.Sort([](const ALandscapeProxy& A, const ALandscapeProxy& B) { return A.GetActorScale3D().X < B.GetActorScale3D().X; });
	auto Height = [&](const FVector& P, float& Z) -> bool
	{
		for (ALandscapeProxy* L : Lands)
		{
			const TOptional<float> H = L->GetHeightAtLocation(P, EHeightfieldSource::Complex);
			if (H.IsSet())
			{
				Z = H.GetValue();
				return true;
			}
		}
		return false;
	};
	// the range lake: the bed in the middle of the near basin must be well below the level (else this is another map
	// or the basin has not been carved: no lake)
	float Zc = 0.0f;
	FVector2D Probe(Cf(TEXT("lake.probeXCm"), 15500.0f), Cf(TEXT("lake.probeYCm"), 1000.0f));
	if (!Prof.bLakeLegacy)
	{
		// W14 CORE: the profile's probe, else the middle of its box
		Probe = Prof.bLakeProbe ? Prof.LakeProbeM * 100.0 : FVector2D(0.5 * (BoxX0 + BoxX1), 0.5 * (BoxY0 + BoxY1));
	}
	if (!Height(FVector(Probe.X, Probe.Y, 0.0f), Zc))
	{
		return false;
	}
	if (Zc > LevelCm - 100.0f)
	{
		UE_LOG(LogBRWater, Warning, TEXT("BRWater: no lake basin at the expected place (bed %.0f cm) - lake disabled"), Zc);
		InitRetry = 1e9f;
		return false;
	}
	const double T0 = FPlatformTime::Seconds();
	GridO = FVector2D(BoxX0, BoxY0);
	GridCell = 50.0f;
	GNX = FMath::CeilToInt((BoxX1 - BoxX0) / GridCell) + 1;
	GNY = FMath::CeilToInt((BoxY1 - BoxY0) / GridCell) + 1;
	Ground.SetNumUninitialized(GNX * GNY);
	int32 Missing = 0;
	for (int32 Y = 0; Y < GNY; ++Y)
	{
		for (int32 X = 0; X < GNX; ++X)
		{
			float Z = LevelCm + 300.0f;
			if (!Height(FVector(GridO.X + X * GridCell, GridO.Y + Y * GridCell, 0.0f), Z))
			{
				++Missing;
			}
			Ground[Y * GNX + X] = Z;
		}
	}
	// wave sim grid
	SimCell = FMath::Clamp(Cf(TEXT("sim.cellCm"), 25.0f), 10.0f, 100.0f);
	SimO = GridO;
	SNX = FMath::CeilToInt((BoxX1 - BoxX0) / SimCell);
	SNY = FMath::CeilToInt((BoxY1 - BoxY0) / SimCell);
	const int32 NS = SNX * SNY;
	SimH.SetNumZeroed(NS);
	SimV.SetNumZeroed(NS);
	SimC2.SetNumZeroed(NS);
	SimDamp.SetNumZeroed(NS);
	SimWet.SetNumZeroed(NS);
	int32 NWet = 0;
	for (int32 Y = 0; Y < SNY; ++Y)
	{
		for (int32 X = 0; X < SNX; ++X)
		{
			const int32 I = Y * SNX + X;
			const float Xc = SimO.X + (X + 0.5f) * SimCell, Yc = SimO.Y + (Y + 0.5f) * SimCell;
			const float D = (LevelCm - GroundBilinear(Xc, Yc)) / 100.0f;   // m
			if (D > 0.005f && X > 0 && Y > 0 && X < SNX - 1 && Y < SNY - 1)
			{
				SimWet[I] = 1;
				++NWet;
				// wave speed: shallow-water sqrt(g h) limited to the deep-water speed of ~3 m waves (2.2 m/s)
				const float C = FMath::Min(FMath::Sqrt(GG * FMath::Max(D, 0.01f)), Cf(TEXT("sim.maxSpeedMs"), 2.2f));
				SimC2[I] = C * C;
				// waves die on the beach (breaking / bottom friction), persist in open water
				SimDamp[I] = Cf(TEXT("sim.damping"), 0.12f) + Cf(TEXT("sim.shoreDamping"), 2.5f) *
				             FMath::Square(1.0f - FMath::Clamp(D / Cf(TEXT("sim.shoreDampDepthM"), 0.35f), 0.0f, 1.0f));
			}
		}
	}
	// spawn the render actor
	FActorSpawnParameters P;
	P.ObjectFlags = RF_Transient;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Lake = W->SpawnActor<ABRLakeActor>(ABRLakeActor::StaticClass(), FTransform::Identity, P);
	if (Lake)
	{
		FBRLakeLayout L;
		L.LevelCm = LevelCm;
		L.OriginCm = GridO;
		L.CellCm = GridCell;
		L.NX = GNX;
		L.NY = GNY;
		L.GroundCm = Ground;
		L.SimOriginCm = SimO;
		L.SimCellCm = SimCell;
		L.SimNX = SNX;
		L.SimNY = SNY;
		if (!Lake->Build(L))
		{
			UE_LOG(LogBRWater, Warning, TEXT("BRWater: lake materials missing - physics only"));
		}
		Fx.Init(this, Lake);
		ApplyRenderConfig();
	}
	AddGrassExclusion();
	bReady = true;
	SpawnShorePlants();
	UE_LOG(LogBRWater, Display, TEXT("BRWater: lake ready (grid %dx%d, %d missing samples, sim %dx%d, %d wet cells, %.1f ms)"),
		GNX, GNY, Missing, SNX, SNY, NWet, (FPlatformTime::Seconds() - T0) * 1000.0);
	return true;
}

void UBRWaterSubsystem::AddGrassExclusion()
{
	// 1 m cells whose ground is below level + 15 cm (water + wet shore): merged into rectangles
	const float Cell = 100.0f;
	const int32 NX = FMath::CeilToInt((BoxX1 - BoxX0) / Cell), NY = FMath::CeilToInt((BoxY1 - BoxY0) / Cell);
	TArray<uint8> M;
	M.SetNumZeroed(NX * NY);
	for (int32 Y = 0; Y < NY; ++Y)
	{
		for (int32 X = 0; X < NX; ++X)
		{
			float Mn = 1e9f;
			for (int32 S = 0; S < 3; ++S)
			{
				for (int32 T = 0; T < 3; ++T)
				{
					Mn = FMath::Min(Mn, GroundBilinear(BoxX0 + (X + S * 0.5f) * Cell, BoxY0 + (Y + T * 0.5f) * Cell));
				}
			}
			M[Y * NX + X] = Mn < LevelCm + 15.0f ? 1 : 0;
		}
	}
	struct FRun { int32 X0, X1, Y0, Y1; };
	TArray<FRun> Open, Done;
	for (int32 Y = 0; Y <= NY; ++Y)
	{
		TArray<FRun> Row;
		if (Y < NY)
		{
			for (int32 X = 0; X < NX;)
			{
				if (!M[Y * NX + X]) { ++X; continue; }
				int32 E = X;
				while (E + 1 < NX && M[Y * NX + E + 1]) { ++E; }
				Row.Add({X, E, Y, Y});
				X = E + 1;
			}
		}
		TArray<FRun> Next;
		for (FRun& O : Open)
		{
			const int32 K = Row.IndexOfByPredicate([&](const FRun& R) { return R.X0 == O.X0 && R.X1 == O.X1; });
			if (K != INDEX_NONE)
			{
				O.Y1 = Y;
				Next.Add(O);
				Row.RemoveAt(K);
			}
			else
			{
				Done.Add(O);
			}
		}
		Next.Append(Row);
		Open = MoveTemp(Next);
	}
	for (const FRun& R : Done)
	{
		UBRLakeGrassToken* T = NewObject<UBRLakeGrassToken>(this);
		GrassTokens.Add(T);
		ALandscapeProxy::AddExclusionBox(FWeakObjectPtr(T), FBox(FVector(BoxX0 + R.X0 * Cell, BoxY0 + R.Y0 * Cell, LevelCm - 800.0f),
		                                                         FVector(BoxX0 + (R.X1 + 1) * Cell, BoxY0 + (R.Y1 + 1) * Cell, LevelCm + 300.0f)));
	}
	UE_LOG(LogBRWater, Display, TEXT("BRWater: %d grass exclusion boxes"), Done.Num());
}

void UBRWaterSubsystem::SpawnShorePlants()
{
	// water.json shore.plants: [{mesh, material, perM2, bandCm [lo, hi] (ground relative to the level), scale [lo, hi],
	// zScale [lo, hi], clusterM, cluster (0..1 threshold)}]; shore.excludeWedgeDeg [lo, hi] seen from the bench (keeps
	// the lines of sight to the targets clear), shore.excludeCm [[x, y, r], ...]
	if (!Lake || !Cfg.IsValid())
	{
		return;
	}
	const TSharedPtr<FJsonValue> PV = BRData::Get(Cfg, TEXT("shore.plants"));
	const TArray<TSharedPtr<FJsonValue>>* Plants = nullptr;
	if (!PV.IsValid() || !PV->TryGetArray(Plants))
	{
		return;
	}
	const float W0 = FMath::DegreesToRadians(Cf(TEXT("shore.excludeWedgeDeg.0"), -4.5f)), W1 = FMath::DegreesToRadians(Cf(TEXT("shore.excludeWedgeDeg.1"), 13.5f));
	TArray<FVector> Excl;
	const TSharedPtr<FJsonValue> EV = BRData::Get(Cfg, TEXT("shore.excludeCm"));
	const TArray<TSharedPtr<FJsonValue>>* EA = nullptr;
	if (EV.IsValid() && EV->TryGetArray(EA))
	{
		for (const TSharedPtr<FJsonValue>& E : *EA)
		{
			const TArray<TSharedPtr<FJsonValue>>* A3 = nullptr;
			if (E->TryGetArray(A3) && A3->Num() >= 3)
			{
				Excl.Add(FVector((*A3)[0]->AsNumber(), (*A3)[1]->AsNumber(), (*A3)[2]->AsNumber()));
			}
		}
	}
	auto Hash = [](int32 X, int32 Y, int32 S) { uint32 H = (uint32)X * 73856093u ^ (uint32)Y * 19349663u ^ (uint32)S * 83492791u; H ^= H >> 13; H *= 0x5bd1e995u; H ^= H >> 15; return (H & 0xffffff) / float(0xffffff); };
	auto Noise = [&](float X, float Y, int32 S)
	{
		const int32 Ix = FMath::FloorToInt(X), Iy = FMath::FloorToInt(Y);
		float Fx_ = X - Ix, Fy = Y - Iy;
		Fx_ = Fx_ * Fx_ * (3 - 2 * Fx_); Fy = Fy * Fy * (3 - 2 * Fy);
		return FMath::Lerp(FMath::Lerp(Hash(Ix, Iy, S), Hash(Ix + 1, Iy, S), Fx_), FMath::Lerp(Hash(Ix, Iy + 1, S), Hash(Ix + 1, Iy + 1, S), Fx_), Fy);
	};
	int32 Total = 0;
	for (int32 Pi = 0; Pi < Plants->Num(); ++Pi)
	{
		const TSharedPtr<FJsonObject> P = (*Plants)[Pi]->AsObject();
		if (!P.IsValid())
		{
			continue;
		}
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *BRData::Str(P, TEXT("mesh")), nullptr, LOAD_NoWarn | LOAD_Quiet);
		UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, *BRData::Str(P, TEXT("material")), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Mesh)
		{
			UE_LOG(LogBRWater, Warning, TEXT("BRWater: shore plant mesh %s missing"), *BRData::Str(P, TEXT("mesh")));
			continue;
		}
		UHierarchicalInstancedStaticMeshComponent* H = Lake->MakePlantHism(Mesh, Mat, (float)BRData::Num(P, TEXT("cullCm"), 15000.0));
		if (!H)
		{
			continue;
		}
		auto Arr2 = [&](const TCHAR* K, float A, float B, float& OA, float& OB)
		{
			OA = A; OB = B;
			const TSharedPtr<FJsonValue> V = BRData::Get(P, K);
			const TArray<TSharedPtr<FJsonValue>>* Ar = nullptr;
			if (V.IsValid() && V->TryGetArray(Ar) && Ar->Num() >= 2) { OA = (*Ar)[0]->AsNumber(); OB = (*Ar)[1]->AsNumber(); }
		};
		float B0, B1, S0, S1, Z0, Z1;
		Arr2(TEXT("bandCm"), -6.0f, 14.0f, B0, B1);
		Arr2(TEXT("scale"), 0.9f, 1.4f, S0, S1);
		Arr2(TEXT("zScale"), 1.4f, 2.2f, Z0, Z1);
		const float PerM2 = (float)BRData::Num(P, TEXT("perM2"), 1.5);
		const float ClusterM = (float)BRData::Num(P, TEXT("clusterM"), 5.0);
		const float Thr = (float)BRData::Num(P, TEXT("cluster"), 0.45);
		const float Cell = 50.0f;
		TArray<FTransform> Xf;
		for (int32 Y = 0; Y < GNY - 1; ++Y)
		{
			for (int32 X = 0; X < GNX - 1; ++X)
			{
				for (int32 K = 0; K < 4; ++K)
				{
					if (Hash(X * 4 + K, Y, Pi + 11) > PerM2 * 0.25f * 0.25f * 4.0f)   // 4 tries per 0.25 m2 cell
					{
						continue;
					}
					const float Px = GridO.X + (X + Hash(X, Y * 4 + K, Pi + 21)) * Cell, Py = GridO.Y + (Y + Hash(X, Y * 4 + K, Pi + 31)) * Cell;
					const float G = GroundBilinear(Px, Py) - LevelCm;
					if (G < B0 || G > B1)
					{
						continue;
					}
					if (Noise(Px / 100.0f / ClusterM, Py / 100.0f / ClusterM, Pi + 41) < Thr)
					{
						continue;
					}
					const float Az = FMath::Atan2(Py, Px);
					if (Px < 26000.0f && Az > W0 && Az < W1)
					{
						continue;   // keep the lines of sight from the bench to the targets clear
					}
					bool bEx = false;
					for (const FVector& E : Excl)
					{
						bEx |= FVector2D::Distance(FVector2D(Px, Py), FVector2D(E.X, E.Y)) < E.Z;
					}
					if (bEx)
					{
						continue;
					}
					const float Sc = FMath::Lerp(S0, S1, Hash(X, Y, Pi + 51 + K));
					const float Zs = FMath::Lerp(Z0, Z1, Hash(X, Y, Pi + 61 + K)) * Sc;
					const FRotator R(Hash(X, Y, Pi + 71 + K) * 8.0f - 4.0f, Hash(X, Y, Pi + 81 + K) * 360.0f, Hash(X, Y, Pi + 91 + K) * 8.0f - 4.0f);
					Xf.Add(FTransform(R, FVector(Px, Py, GroundBilinear(Px, Py) - 3.0f), FVector(Sc, Sc, Zs)));
				}
			}
		}
		if (Xf.Num())
		{
			H->AddInstances(Xf, false, true, false);
		}
		Total += Xf.Num();
	}
	UE_LOG(LogBRWater, Display, TEXT("BRWater: %d shore plants"), Total);
}

// --------------------------------------------------------------------------------------------------------- queries
float UBRWaterSubsystem::GroundBilinear(float Xcm, float Ycm) const
{
	if (GNX < 2 || GNY < 2)
	{
		return 1e9f;
	}
	const float Fx_ = FMath::Clamp((Xcm - GridO.X) / GridCell, 0.0f, GNX - 1.001f);
	const float Fy = FMath::Clamp((Ycm - GridO.Y) / GridCell, 0.0f, GNY - 1.001f);
	const int32 X = FMath::FloorToInt(Fx_), Y = FMath::FloorToInt(Fy);
	const float Tx = Fx_ - X, Ty = Fy - Y;
	const float* G = Ground.GetData();
	return FMath::Lerp(FMath::Lerp(G[Y * GNX + X], G[Y * GNX + X + 1], Tx), FMath::Lerp(G[(Y + 1) * GNX + X], G[(Y + 1) * GNX + X + 1], Tx), Ty);
}

bool UBRWaterSubsystem::GetGroundZ(const FVector& PosCm, float& OutZCm) const
{
	if (!bReady || PosCm.X < BoxX0 || PosCm.X > BoxX1 || PosCm.Y < BoxY0 || PosCm.Y > BoxY1)
	{
		return false;
	}
	OutZCm = GroundBilinear(PosCm.X, PosCm.Y);
	return true;
}

float UBRWaterSubsystem::GetDepthCm(const FVector& PosCm) const
{
	float G;
	return GetGroundZ(PosCm, G) ? LevelCm - G : -1.0f;
}

float UBRWaterSubsystem::SimHeightM(float Xcm, float Ycm) const
{
	if (SNX < 2)
	{
		return 0.0f;
	}
	const float Fx_ = FMath::Clamp((Xcm - SimO.X) / SimCell - 0.5f, 0.0f, SNX - 1.001f);
	const float Fy = FMath::Clamp((Ycm - SimO.Y) / SimCell - 0.5f, 0.0f, SNY - 1.001f);
	const int32 X = FMath::FloorToInt(Fx_), Y = FMath::FloorToInt(Fy);
	const float Tx = Fx_ - X, Ty = Fy - Y;
	const float* H = SimH.GetData();
	return FMath::Lerp(FMath::Lerp(H[Y * SNX + X], H[Y * SNX + X + 1], Tx), FMath::Lerp(H[(Y + 1) * SNX + X], H[(Y + 1) * SNX + X + 1], Tx), Ty);
}

FVector2D UBRWaterSubsystem::SimGradient(float Xcm, float Ycm) const
{
	const float E = SimCell;
	return FVector2D((SimHeightM(Xcm + E, Ycm) - SimHeightM(Xcm - E, Ycm)) / (2.0f * E / 100.0f),
	                 (SimHeightM(Xcm, Ycm + E) - SimHeightM(Xcm, Ycm - E)) / (2.0f * E / 100.0f));
}

float UBRWaterSubsystem::WindWaveCm(float Xcm, float Ycm) const
{
	// fetch-limited chop on a ~150 m lake: Hs ~ 2.5 cm and ~0.45 m peak wavelength at 4 m/s (JONSWAP); the material
	// draws the same field as normals only. Here it is the bobbing of floaters.
	const float A = FMath::Clamp(Cf(TEXT("waves.ampCmPerMs"), 0.25f) * WindMs, 0.1f, Cf(TEXT("waves.maxAmpCm"), 3.0f)) * (1.0f + Cf(TEXT("waves.gustAmp"), 0.5f) * Gust);
	const FVector2D D = WindTo;
	const FVector2D S(-D.Y, D.X);
	const float X = Xcm / 100.0f, Y = Ycm / 100.0f;
	float H = 0.0f;
	const float L[3] = {1.3f, 0.75f, 0.47f};
	const float K[3] = {0.55f, 0.3f, 0.2f};
	const float Ang[3] = {0.0f, 0.5f, -0.6f};
	for (int32 I = 0; I < 3; ++I)
	{
		const FVector2D Dir = D * FMath::Cos(Ang[I]) + S * FMath::Sin(Ang[I]);
		const float Kk = 2.0f * PI / L[I];
		const float Om = FMath::Sqrt(GG * Kk);
		H += K[I] * FMath::Sin(Kk * (Dir.X * X + Dir.Y * Y) - Om * SimTime + I * 1.7f);
	}
	return A * H;
}

bool UBRWaterSubsystem::GetSurfaceHeight(const FVector& PosCm, float& OutZCm) const
{
	if (!bReady || PosCm.X < BoxX0 || PosCm.X > BoxX1 || PosCm.Y < BoxY0 || PosCm.Y > BoxY1)
	{
		return false;
	}
	if (GroundBilinear(PosCm.X, PosCm.Y) >= LevelCm)
	{
		return false;
	}
	OutZCm = LevelCm + SimHeightM(PosCm.X, PosCm.Y) * 100.0f + WindWaveCm(PosCm.X, PosCm.Y);
	return true;
}

// ------------------------------------------------------------------------------------------------------- wave sim
void UBRWaterSubsystem::AddSimImpulse(const FVector& PosCm, float RadiusCm, float DVms)
{
	if (!bReady)
	{
		return;
	}
	const float R = FMath::Max(RadiusCm, SimCell * 0.6f);
	const int32 Cx = FMath::FloorToInt((PosCm.X - SimO.X) / SimCell), Cy = FMath::FloorToInt((PosCm.Y - SimO.Y) / SimCell);
	const int32 Rc = FMath::CeilToInt(2.0f * R / SimCell);
	for (int32 Y = FMath::Max(1, Cy - Rc); Y <= FMath::Min(SNY - 2, Cy + Rc); ++Y)
	{
		for (int32 X = FMath::Max(1, Cx - Rc); X <= FMath::Min(SNX - 2, Cx + Rc); ++X)
		{
			const int32 I = Y * SNX + X;
			if (!SimWet[I])
			{
				continue;
			}
			const float Dx = SimO.X + (X + 0.5f) * SimCell - PosCm.X, Dy = SimO.Y + (Y + 0.5f) * SimCell - PosCm.Y;
			SimV[I] += DVms * FMath::Exp(-(Dx * Dx + Dy * Dy) / (R * R));
		}
	}
	GrowActive(Cx - Rc - 2, Cy - Rc - 2, Cx + Rc + 2, Cy + Rc + 2);
	SimIdle = 0.0f;
}

void UBRWaterSubsystem::GrowActive(int32 X0, int32 Y0, int32 X1, int32 Y1)
{
	X0 = FMath::Clamp(X0, 1, SNX - 2); X1 = FMath::Clamp(X1, 1, SNX - 2);
	Y0 = FMath::Clamp(Y0, 1, SNY - 2); Y1 = FMath::Clamp(Y1, 1, SNY - 2);
	if (SimActive.Area() <= 0)
	{
		SimActive = FIntRect(X0, Y0, X1 + 1, Y1 + 1);
	}
	else
	{
		SimActive.Union(FIntRect(X0, Y0, X1 + 1, Y1 + 1));
	}
}

void UBRWaterSubsystem::CraterSim(const FVector& PosCm, float RadiusCm, float DepthM)
{
	const float R = FMath::Max(RadiusCm, SimCell);
	const int32 Cx = FMath::FloorToInt((PosCm.X - SimO.X) / SimCell), Cy = FMath::FloorToInt((PosCm.Y - SimO.Y) / SimCell);
	const int32 Rc = FMath::CeilToInt(2.5f * R / SimCell);
	for (int32 Y = FMath::Max(1, Cy - Rc); Y <= FMath::Min(SNY - 2, Cy + Rc); ++Y)
	{
		for (int32 X = FMath::Max(1, Cx - Rc); X <= FMath::Min(SNX - 2, Cx + Rc); ++X)
		{
			const int32 I = Y * SNX + X;
			if (!SimWet[I])
			{
				continue;
			}
			const float Dx = SimO.X + (X + 0.5f) * SimCell - PosCm.X, Dy = SimO.Y + (Y + 0.5f) * SimCell - PosCm.Y;
			const float Q = (Dx * Dx + Dy * Dy) / (R * R);
			// cavity with a raised rim (volume roughly conserved)
			SimH[I] += DepthM * (-FMath::Exp(-Q) + 0.45f * FMath::Exp(-FMath::Square(FMath::Sqrt(Q) - 1.6f) * 3.0f));
		}
	}
	GrowActive(Cx - Rc - 2, Cy - Rc - 2, Cx + Rc + 2, Cy + Rc + 2);
	SimIdle = 0.0f;
}

void UBRWaterSubsystem::StepSim(float Dt)
{
	if (SimActive.Area() <= 0)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	const int32 NSub = FMath::Clamp(FMath::CeilToInt(Dt / (1.0f / 60.0f)), 1, 4);
	const float H = Dt / NSub;
	const float InvDx2 = 1.0f / FMath::Square(SimCell / 100.0f);
	// the disturbed region grows with the fastest wave (+ a margin), clipped to the grid
	const float CMax = Cf(TEXT("sim.maxSpeedMs"), 2.2f);
	const int32 Grow = FMath::CeilToInt(CMax * Dt * 100.0f / SimCell) + 1;
	GrowActive(SimActive.Min.X - Grow, SimActive.Min.Y - Grow, SimActive.Max.X - 1 + Grow, SimActive.Max.Y - 1 + Grow);
	const int32 X0 = SimActive.Min.X, X1 = SimActive.Max.X, Y0 = SimActive.Min.Y, Y1 = SimActive.Max.Y;
	for (int32 S = 0; S < NSub; ++S)
	{
		ParallelFor(Y1 - Y0, [&](int32 Row)
		{
			const int32 Y = Y0 + Row;
			for (int32 X = X0; X < X1; ++X)
			{
				const int32 I = Y * SNX + X;
				if (!SimWet[I])
				{
					continue;
				}
				const float Hc = SimH[I];
				// dry neighbours reflect (mirror the centre value)
				const float L = SimWet[I - 1] ? SimH[I - 1] : Hc, Rr = SimWet[I + 1] ? SimH[I + 1] : Hc;
				const float D = SimWet[I - SNX] ? SimH[I - SNX] : Hc, U = SimWet[I + SNX] ? SimH[I + SNX] : Hc;
				const float Lap = (L + Rr + D + U - 4.0f * Hc) * InvDx2;
				SimV[I] += (SimC2[I] * Lap - SimDamp[I] * SimV[I]) * H;
			}
		});
		ParallelFor(Y1 - Y0, [&](int32 Row)
		{
			const int32 Y = Y0 + Row;
			for (int32 X = X0; X < X1; ++X)
			{
				const int32 I = Y * SNX + X;
				if (SimWet[I])
				{
					SimH[I] = FMath::Clamp(SimH[I] + SimV[I] * H, -3.0f, 3.0f);
				}
			}
		});
	}
	float MaxA = 0.0f;
	for (int32 Y = Y0; Y < Y1; Y += 2)
	{
		for (int32 X = X0; X < X1; X += 2)
		{
			const int32 I = Y * SNX + X;
			MaxA = FMath::Max(MaxA, FMath::Abs(SimH[I]) + FMath::Abs(SimV[I]) * 0.1f);
		}
	}
	SimIdle = MaxA < Cf(TEXT("sim.idleAmp"), 0.0008f) ? SimIdle + Dt : 0.0f;
	SimDirtyRect = SimDirtyRect.Area() > 0 ? SimDirtyRect : SimActive;
	SimDirtyRect.Union(SimActive);
	if (SimIdle > 2.0f)
	{
		for (int32 Y = Y0; Y < Y1; ++Y)
		{
			FMemory::Memzero(&SimH[Y * SNX + X0], (X1 - X0) * sizeof(float));
			FMemory::Memzero(&SimV[Y * SNX + X0], (X1 - X0) * sizeof(float));
		}
		SimActive = FIntRect(0, 0, 0, 0);
	}
	bSimDirty = true;
	LastSimMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

void UBRWaterSubsystem::AddRipple(const FVector& PosCm, float Strength)
{
	if (!bReady)
	{
		return;
	}
	FRipple R;
	R.P = FVector2f(PosCm.X, PosCm.Y);
	R.T0 = SimTime;
	R.Strength = Strength;
	if (Ripples.Num() >= GMaxRipples)
	{
		// replace the oldest
		int32 Oldest = 0;
		for (int32 I = 1; I < Ripples.Num(); ++I)
		{
			if (Ripples[I].T0 < Ripples[Oldest].T0) { Oldest = I; }
		}
		Ripples[Oldest] = R;
	}
	else
	{
		Ripples.Add(R);
	}
	bRipDirty = true;
}

// ---------------------------------------------------------------------------------------------------------- bullets
FBRWaterResponse UBRWaterSubsystem::TestBulletSegment(const FVector& FromCm, const FVector& ToCm, const FBRDestHit& Bullet)
{
	FBRWaterResponse R;
	if (!bReady)
	{
		return R;
	}
	++BulletsTested;
	// quick reject: must go from above the (highest) surface to below the (lowest) surface inside the lake box
	const float Top = LevelCm + 120.0f, Bot = LevelCm - 120.0f;
	if (FromCm.Z < Bot || ToCm.Z > Top || FromCm.Z <= ToCm.Z)
	{
		return R;
	}
	if (FMath::Max(FromCm.X, ToCm.X) < BoxX0 || FMath::Min(FromCm.X, ToCm.X) > BoxX1 ||
	    FMath::Max(FromCm.Y, ToCm.Y) < BoxY0 || FMath::Min(FromCm.Y, ToCm.Y) > BoxY1)
	{
		return R;
	}
	const FVector Seg = ToCm - FromCm;
	// crossing with the still level, then refined twice against the moving surface
	float T = (FromCm.Z - LevelCm) / (FromCm.Z - ToCm.Z);
	if (T < 0.0f || T > 1.0f)
	{
		// the endpoints straddle only the wave band: start from the clamped value
		T = FMath::Clamp(T, 0.0f, 1.0f);
	}
	FVector P = FromCm + Seg * T;
	float Zs = LevelCm;
	for (int32 It = 0; It < 2; ++It)
	{
		if (!GetSurfaceHeight(P, Zs))
		{
			return R;   // dry ground / outside the lake: the landscape hit is handled by the caller
		}
		T = FMath::Clamp((FromCm.Z - Zs) / FMath::Max(FromCm.Z - ToCm.Z, 1e-3f), 0.0f, 1.0f);
		P = FromCm + Seg * T;
	}
	if (P.Z > Zs + 2.0f || FromCm.Z < Zs)
	{
		return R;
	}
	++BulletsInWater;
	const FVector Dir = Seg.GetSafeNormal();
	const float V = FMath::Max(Bullet.SpeedMs, 1.0f);
	const float M = Bullet.MassKg > 0.0f ? Bullet.MassKg : 0.008f;
	const float Dm = Bullet.DiameterM > 0.0f ? Bullet.DiameterM : 0.0075f;
	const float E = Bullet.EnergyJ > 0.0f ? Bullet.EnergyJ : 0.5f * M * V * V;
	// local surface normal: wave-sim slope + small random chop (the effective angle on a rippled surface varies)
	const FVector2D Gr = SimGradient(P.X, P.Y);
	const float Chop = FMath::DegreesToRadians(Cf(TEXT("waves.chopDegBase"), 0.8f) + Cf(TEXT("waves.chopDegPerMs"), 0.25f) * WindMs);
	FVector N(-Gr.X + Rng.FRandRange(-Chop, Chop), -Gr.Y + Rng.FRandRange(-Chop, Chop), 1.0f);
	N.Normalize();
	const float Angle = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(-FVector::DotProduct(Dir, N), 0.0f, 1.0f)));
	const float Depth = FMath::Max(Zs - GroundBilinear(P.X, P.Y), 0.0f);
	const FVector Hit = FVector(P.X, P.Y, Zs);
	R.bHitWater = true;
	R.PointCm = Hit;
	// ── ricochet: Birkhoff's critical angle for a projectile of relative density sigma, theta_c = 18 deg / sqrt(sigma);
	// jacketed lead core ~ 10 -> ~5.7 deg (round-nose pistol bullets plane a little more readily)
	const bool bPistol = V < Cf(TEXT("penetration.pistolBelowMs"), 550.0f);
	const float ThetaC = Cf(TEXT("ricochet.criticalDeg"), 5.7f) * (bPistol ? Cf(TEXT("ricochet.pistolFactor"), 1.12f) : 1.0f) *
	                     Rng.FRandRange(Cf(TEXT("ricochet.randomLo"), 0.9f), Cf(TEXT("ricochet.randomHi"), 1.08f));
	const float PRic = 1.0f - FMath::SmoothStep(Cf(TEXT("ricochet.rampLo"), 0.75f) * ThetaC, Cf(TEXT("ricochet.rampHi"), 1.15f) * ThetaC, Angle);
	if (Rng.FRand() < PRic && V > 60.0f)
	{
		// fast, thin-jacketed rifle bullets often break up on the skip instead
		const bool bBreak = V > Cf(TEXT("ricochet.breakupSpeedMs"), 760.0f) &&
		                    Rng.FRand() < Cf(TEXT("ricochet.breakupChance"), 0.3f) * FMath::Clamp(Angle / ThetaC, 0.0f, 1.0f) + (M < 0.0045f ? 0.15f : 0.0f);
		FVector Dh = FVector(Dir.X, Dir.Y, 0.0f).GetSafeNormal();
		const float Defl = FMath::DegreesToRadians(Rng.FRandRange(-1.0f, 1.0f) * (Cf(TEXT("ricochet.deflBaseDeg"), 1.5f) + Cf(TEXT("ricochet.deflAngleDeg"), 3.0f) * Angle / ThetaC));
		Dh = Dh.RotateAngleAxisRad(Defl, FVector::UpVector);
		const float Out = FMath::DegreesToRadians(Angle * Rng.FRandRange(Cf(TEXT("ricochet.exitMin"), 1.15f), Cf(TEXT("ricochet.exitMax"), 1.8f)) + Rng.FRandRange(0.2f, 0.8f));
		const FVector ND = (Dh * FMath::Cos(Out) + FVector::UpVector * FMath::Sin(Out)).GetSafeNormal();
		const float Loss = FMath::Clamp((Cf(TEXT("ricochet.lossBase"), 0.12f) + Cf(TEXT("ricochet.lossAngle"), 0.38f) * FMath::Square(Angle / ThetaC)) * Rng.FRandRange(0.8f, 1.2f), 0.06f, 0.65f);
		Fx.BulletSplash(Hit, Dir, V, E, Dm, Angle, true, Depth);
		AddRipple(Hit, FMath::Clamp(FMath::Pow(E / 1500.0f, 0.33f), 0.3f, 2.5f));
		AddRipple(Hit + Dh * 60.0f, 0.5f * FMath::Clamp(FMath::Pow(E / 1500.0f, 0.33f), 0.3f, 2.5f));
		AddSimImpulse(Hit, 30.0f, -0.6f * FMath::Clamp(FMath::Pow(E / 1500.0f, 0.33f), 0.3f, 2.5f));
		if (!bBreak)
		{
			++Ricochets;
			R.bRicochet = true;
			R.PointCm = Hit + FVector(0, 0, 1.0f);
			R.NewDir = ND;
			R.NewSpeedMs = V * (1.0f - Loss);
		}
		return R;
	}
	// ── penetration: drag in water dv/dx = -k v (k = rho Cd A / 2m, cavity-running Cd ~ 0.3); rifle bullets yaw and
	// break up after a short run (5.56 ~0.2-0.5 m, .308 ~0.3-0.6, .50 ~0.5-0.9), pistol bullets stay intact.
	const float A = PI * 0.25f * Dm * Dm;
	const float K = GRhoW * Cf(TEXT("penetration.cd"), 0.30f) * A / (2.0f * M);
	float XStop = FMath::Loge(V / FMath::Max(Cf(TEXT("penetration.stopSpeedMs"), 20.0f), 1.0f)) / FMath::Max(K, 1e-3f);
	if (!bPistol)
	{
		const float XFrag = (M > 0.02f ? CfRand(TEXT("penetration.fragHeavyM"), 0.5f, 0.9f)
		                               : (M > 0.008f ? CfRand(TEXT("penetration.fragMidM"), 0.3f, 0.6f) : CfRand(TEXT("penetration.fragLightM"), 0.2f, 0.5f)));
		XStop = FMath::Min(XStop, XFrag + CfRand(TEXT("penetration.fragTailM"), 0.1f, 0.35f));
	}
	XStop = FMath::Clamp(XStop, 0.1f, Cf(TEXT("penetration.maxM"), 4.0f));
	// march the path to find the lake bed
	FVector End = Hit + Dir * XStop * 100.0f;
	bool bBottom = false;
	const int32 Steps = FMath::Max(2, FMath::CeilToInt(XStop * 100.0f / 10.0f));
	for (int32 I = 1; I <= Steps; ++I)
	{
		const FVector Q = Hit + Dir * (XStop * 100.0f * I / Steps);
		const float Gz = GroundBilinear(Q.X, Q.Y);
		if (Q.Z <= Gz)
		{
			End = FVector(Q.X, Q.Y, Gz + 1.0f);
			bBottom = true;
			break;
		}
	}
	Fx.BulletSplash(Hit, Dir, V, E, Dm, Angle, false, Depth);
	Fx.UnderwaterTrail(Hit + Dir * 3.0f, End, E, bBottom);
	const float S = FMath::Clamp(FMath::Pow(E / 1500.0f, 0.33f), 0.3f, 2.7f);
	AddRipple(Hit, S);
	AddSimImpulse(Hit, 25.0f + 12.0f * S, -0.9f * S);
	R.PointCm = Hit;
	return R;
}

// ---------------------------------------------------------------------------------------------------- disturbances
void UBRWaterSubsystem::AddDisturbance(const FVector& PosCm, float RadiusCm, float StrengthMs)
{
	if (!bReady)
	{
		return;
	}
	float Zs;
	const bool bOver = GetSurfaceHeight(PosCm, Zs);
	const float R = FMath::Max(RadiusCm, 30.0f);
	if (bOver && PosCm.Z < Zs + R && PosCm.Z > Zs - 400.0f)
	{
		// in / on the water: cavity + rim -> ring waves, white plume, spray rain, mist, foam
		const FVector S(PosCm.X, PosCm.Y, Zs);
		const float Near = 1.0f - FMath::Clamp((PosCm.Z - Zs) / R, 0.0f, 1.0f) * 0.6f;
		CraterSim(S, R * 0.7f, FMath::Clamp(0.05f * StrengthMs * Near, 0.03f, 1.5f));
		AddSimImpulse(S, R * 0.5f, -0.4f * StrengthMs * Near);
		Fx.Column(S, R, StrengthMs * Near);
		AddRipple(S, FMath::Clamp(StrengthMs * 0.3f, 1.0f, 4.0f));
	}
	else
	{
		// on the shore: the blast pressure ruffles the water nearby (cat's paw ring), no column
		for (int32 I = 0; I < 12; ++I)
		{
			const float Az = I * 2.0f * PI / 12.0f;
			const FVector Q = PosCm + FVector(FMath::Cos(Az), FMath::Sin(Az), 0.0f) * R * 1.2f;
			float Zq;
			if (GetSurfaceHeight(Q, Zq))
			{
				AddSimImpulse(FVector(Q.X, Q.Y, Zq), R * 0.3f, -0.05f * StrengthMs);
			}
		}
	}
	// push floaters away / up
	for (FFloater& F : Floaters)
	{
		UPrimitiveComponent* C = F.Comp.Get();
		if (!C || !C->IsSimulatingPhysics())
		{
			continue;
		}
		const FVector D = C->GetComponentLocation() - PosCm;
		const float Dist = D.Size();
		if (Dist < R * 4.0f)
		{
			const float K = FMath::Square(1.0f - Dist / (R * 4.0f));
			C->AddImpulse((D.GetSafeNormal() + FVector(0, 0, 1.0f)) * StrengthMs * 60.0f * K, NAME_None, true);
		}
	}
}

// --------------------------------------------------------------------------------------------------------- floaters
void UBRWaterSubsystem::RegisterFloater(UPrimitiveComponent* Component, float RelDensity)
{
	if (!Component)
	{
		return;
	}
	for (const FFloater& F : Floaters)
	{
		if (F.Comp.Get() == Component)
		{
			return;
		}
	}
	if (Floaters.Num() >= GMaxFloaters)
	{
		Floaters.RemoveAt(0);
	}
	FFloater F;
	F.Comp = Component;
	F.RelDensity = FMath::Clamp(RelDensity, 0.05f, 20.0f);
	Floaters.Add(F);
}

void UBRWaterSubsystem::UpdateFloaters(float Dt)
{
	const double T0 = FPlatformTime::Seconds();
	for (int32 Fi = Floaters.Num() - 1; Fi >= 0; --Fi)
	{
		FFloater& F = Floaters[Fi];
		UPrimitiveComponent* C = F.Comp.Get();
		if (!C || !IsValid(C))
		{
			Floaters.RemoveAtSwap(Fi);
			continue;
		}
		if (!C->IsSimulatingPhysics())
		{
			continue;
		}
		const FBoxSphereBounds WB = C->Bounds;
		// cheap reject: nowhere near the lake
		if (WB.Origin.X + WB.SphereRadius < BoxX0 || WB.Origin.X - WB.SphereRadius > BoxX1 || WB.Origin.Y + WB.SphereRadius < BoxY0 ||
		    WB.Origin.Y - WB.SphereRadius > BoxY1 || WB.Origin.Z - WB.SphereRadius > LevelCm + 150.0f)
		{
			if (F.bWasIn)
			{
				C->SetLinearDamping(F.BaseLinDamp);
				C->SetAngularDamping(F.BaseAngDamp);
				F.bWasIn = false;
			}
			continue;
		}
		if (!F.bInit)
		{
			const FTransform Xf = C->GetComponentTransform();
			const FBox LB = C->CalcBounds(FTransform(FQuat::Identity, FVector::ZeroVector, Xf.GetScale3D())).GetBox();
			F.LocalCenter = LB.GetCenter();
			F.LocalHalf = LB.GetExtent().ComponentMax(FVector(1.0f));
			const float Mass = C->GetMass();
			F.VolumeM3 = Mass > 0.0f ? Mass / (F.RelDensity * GRhoW) : 8.0f * F.LocalHalf.X * F.LocalHalf.Y * F.LocalHalf.Z * 1e-6f;
			F.BaseLinDamp = C->GetLinearDamping();
			F.BaseAngDamp = C->GetAngularDamping();
			F.bInit = true;
		}
		const FTransform Xf = C->GetComponentTransform();
		const FQuat Q = Xf.GetRotation();
		const FVector Ctr = Xf.GetLocation() + Q.RotateVector(F.LocalCenter);
		const FVector Hh = F.LocalHalf * 0.5f;   // half extents of the 8 sub-boxes
		// vertical half extent of a rotated sub-box
		const FVector Ax = Q.GetAxisX(), Ay = Q.GetAxisY(), Az = Q.GetAxisZ();
		const float Hz = FMath::Max(FMath::Abs(Ax.Z) * Hh.X + FMath::Abs(Ay.Z) * Hh.Y + FMath::Abs(Az.Z) * Hh.Z, 0.5f);
		const float Vi = F.VolumeM3 / 8.0f;
		const float Ai = FMath::Pow(Vi, 2.0f / 3.0f) * 1.2f;
		float SubTotal = 0.0f;
		bool bOver = false;
		for (int32 S = 0; S < 8; ++S)
		{
			const FVector L((S & 1) ? Hh.X : -Hh.X, (S & 2) ? Hh.Y : -Hh.Y, (S & 4) ? Hh.Z : -Hh.Z);
			const FVector Pw = Ctr + Q.RotateVector(L);
			float Zs;
			if (!GetSurfaceHeight(Pw, Zs))
			{
				continue;
			}
			bOver = true;
			const float Fsub = FMath::Clamp((Zs - (Pw.Z - Hz)) / (2.0f * Hz), 0.0f, 1.0f);
			if (Fsub <= 0.0f)
			{
				continue;
			}
			SubTotal += Fsub;
			// Archimedes (N -> UE force kg cm / s^2)
			FVector Force(0, 0, GRhoW * GG * Vi * Fsub * 100.0f);
			// Froude-Krylov push of the waves (surface slope) + quadratic drag relative to the water
			const FVector2D Gr = SimGradient(Pw.X, Pw.Y);
			Force += FVector(-Gr.X, -Gr.Y, 0.0f) * GRhoW * GG * Vi * Fsub * 100.0f;
			const FVector Drift = FVector(WindTo.X, WindTo.Y, 0.0f) * WindMs * Cf(TEXT("floaters.windDriftFrac"), 0.02f);   // m/s surface drift
			const FVector Vrel = C->GetPhysicsLinearVelocityAtPoint(Pw) / 100.0f - Drift;
			const float Sp = Vrel.Size();
			FVector Fd = -0.5f * GRhoW * Cf(TEXT("floaters.dragCd"), 1.0f) * Ai * Sp * Vrel * Fsub;   // N
			// never reverse the velocity within one step
			const float Mi = FMath::Max(C->GetMass() / 8.0f, 0.01f);
			const float MaxF = Mi * Sp / FMath::Max(Dt, 1e-3f) * 0.8f;
			if (Fd.Size() > MaxF)
			{
				Fd = Fd.GetSafeNormal() * MaxF;
			}
			Force += Fd * 100.0f;
			C->AddForceAtLocation(Force, Pw);
		}
		const float Frac = SubTotal / 8.0f;
		const FVector Vel = C->GetPhysicsLinearVelocity();
		// implicit damping while wet keeps light bodies stable at 60 Hz
		if (Frac > 0.01f)
		{
			C->SetLinearDamping(F.BaseLinDamp + Cf(TEXT("floaters.linDampWet"), 1.2f) * Frac);
			C->SetAngularDamping(F.BaseAngDamp + Cf(TEXT("floaters.angDampWet"), 1.5f) * Frac);
			F.bWasIn = true;
			if (!C->IsAnyRigidBodyAwake() && (SimActive.Area() > 0 || WindMs > 2.0f))
			{
				C->WakeAllRigidBodies();
			}
		}
		else if (F.bWasIn)
		{
			C->SetLinearDamping(F.BaseLinDamp);
			C->SetAngularDamping(F.BaseAngDamp);
			F.bWasIn = false;
		}
		// entry splash
		if (bOver && F.SubFrac < 0.05f && Frac >= 0.05f && Vel.Z < -Cf(TEXT("floaters.splashMinSpeedCms"), 120.0f) && SimTime - F.LastSplash > 0.6f)
		{
			float Zs = LevelCm;
			GetSurfaceHeight(Ctr, Zs);
			const float Size = 2.0f * F.LocalHalf.GetMax();
			Fx.ObjectSplash(FVector(Ctr.X, Ctr.Y, Zs), Vel, C->GetMass(), Size);
			AddRipple(FVector(Ctr.X, Ctr.Y, Zs), FMath::Clamp(Size / 30.0f, 0.3f, 2.0f));
			AddSimImpulse(FVector(Ctr.X, Ctr.Y, Zs), FMath::Max(Size * 0.6f, 20.0f), FMath::Clamp(Vel.Z / 100.0f, -6.0f, 0.0f) * 0.25f);
			F.LastSplash = SimTime;
		}
		// bobbing / moving bodies make their own small waves
		if (Frac > 0.05f && Frac < 0.95f && SimTime - F.LastWake > 0.12f && FMath::Abs(Vel.Z) + Vel.Size2D() * 0.3f > 15.0f)
		{
			AddSimImpulse(Ctr, FMath::Max(F.LocalHalf.GetMax(), 15.0f), FMath::Clamp(-Vel.Z / 100.0f, -1.0f, 1.0f) * 0.08f);
			F.LastWake = SimTime;
		}
		// sinking bodies trail bubbles for a while
		if (Frac > 0.98f && F.RelDensity > 1.0f && Vel.Z < -10.0f && SimTime - F.LastSplash < 3.0f && Rng.FRand() < 0.3f)
		{
			Fx.UnderwaterTrail(Ctr, Ctr + FVector(0, 0, 4.0f), 30.0f, false);
		}
		F.SubFrac = Frac;
	}
	LastFloatMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

// ----------------------------------------------------------------------------------------------------------- player
void UBRWaterSubsystem::UpdatePlayer(float Dt)
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	CamDepthCm = -1.0f;
	if (PC && PC->PlayerCameraManager)
	{
		const FVector Cam = PC->PlayerCameraManager->GetCameraLocation();
		float Zs;
		if (GetSurfaceHeight(Cam, Zs))
		{
			CamDepthCm = Zs - Cam.Z;
		}
	}
	ACharacter* Ch = PC ? Cast<ACharacter>(PC->GetPawn()) : nullptr;
	WadeFactor = 1.0f;
	if (!Ch)
	{
		return;
	}
	const UCapsuleComponent* Cap = Ch->GetCapsuleComponent();
	const FVector Feet = Ch->GetActorLocation() - FVector(0, 0, Cap ? Cap->GetScaledCapsuleHalfHeight() : 90.0f);
	float Zs;
	UCharacterMovementComponent* Cmc = Ch->GetCharacterMovement();
	if (!GetSurfaceHeight(Feet, Zs) || Zs - Feet.Z < 3.0f)
	{
		if (bSwimming && Cmc)
		{
			Cmc->SetMovementMode(MOVE_Falling);
			Cmc->MaxFlySpeed = SavedFlySpeed;
			bSwimming = false;
		}
		LastFeet = Feet;
		return;
	}
	const float D = Zs - Feet.Z;   // immersion of the legs, cm
	// deep water: surface swimming (flying mode with buoyancy holding the eyes just above the surface); back to walking
	// as soon as the feet find the bed again in the shallows
	const float Bed = LevelCm - GroundBilinear(Feet.X, Feet.Y);
	if (Cmc)
	{
		// only a physically moving player starts swimming (test views fly the pawn around on purpose)
		const bool bPhys = Cmc->MovementMode == MOVE_Walking || Cmc->MovementMode == MOVE_Falling;
		if (bSwimming && Cmc->MovementMode != MOVE_Flying)
		{
			bSwimming = false;   // someone else took over the movement
		}
		if (!bSwimming && bPhys && Bed > Cf(TEXT("wading.swimStartCm"), 140.0f) && D > Cf(TEXT("wading.swimStartCm"), 140.0f) - 10.0f)
		{
			SavedFlySpeed = Cmc->MaxFlySpeed;
			Cmc->SetMovementMode(MOVE_Flying);
			bSwimming = true;
			Fx.ObjectSplash(FVector(Feet.X, Feet.Y, Zs), FVector(0, 0, -150.0f), 80.0f, 60.0f);
		}
		else if (bSwimming && Bed < Cf(TEXT("wading.swimStopCm"), 120.0f))
		{
			Cmc->SetMovementMode(MOVE_Walking);
			Cmc->MaxFlySpeed = SavedFlySpeed;
			bSwimming = false;
		}
		if (bSwimming)
		{
			Cmc->MaxFlySpeed = Cf(TEXT("wading.swimSpeedCms"), 110.0f);
			const float TargetFeet = Zs - Cf(TEXT("wading.swimFloatCm"), 150.0f) + 3.0f * FMath::Sin(SimTime * 2.1f);
			Cmc->Velocity.Z = FMath::Clamp((TargetFeet - Feet.Z) * 2.5f, -80.0f, 80.0f);
		}
	}
	// wading drag: knee deep ~ -30 %, waist deep ~ -60 % (walking speed)
	WadeFactor = 1.0f - Cf(TEXT("wading.slowMax"), 0.62f) * FMath::Clamp(D / Cf(TEXT("wading.slowDepthCm"), 110.0f), 0.0f, 1.0f);
	// the character sets MaxWalkSpeed in its own tick, which runs after its movement component; this subsystem ticks
	// after all actors, so the scaled value is what the next frame's movement uses
	if (Cmc && !bSwimming)
	{
		Cmc->MaxWalkSpeed *= WadeFactor;
	}
	const FVector Vel = Ch->GetVelocity();
	const float Sp = Vel.Size2D();
	WadeT += Dt;
	const float Period = FMath::Lerp(0.55f, 0.32f, FMath::Clamp(Sp / 200.0f, 0.0f, 1.0f));
	if (Sp > 40.0f && WadeT > Period)
	{
		WadeT = 0.0f;
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Vel.GetSafeNormal2D()) * (Rng.FRand() < 0.5f ? 14.0f : -14.0f);
		const FVector Leg(Feet.X + Side.X + Vel.X * 0.1f, Feet.Y + Side.Y + Vel.Y * 0.1f, Zs);
		Fx.Wade(Leg, Vel);
		AddRipple(Leg, FMath::Clamp(0.25f + D / 200.0f, 0.2f, 0.8f));
		AddSimImpulse(Leg, 25.0f, -0.25f - 0.004f * D);
		Fx.Play(TEXT("wade"), Leg, FMath::Clamp(0.25f + Sp / 500.0f, 0.2f, 0.7f), Rng.FRandRange(0.9f, 1.1f), false);
	}
	LastFeet = Feet;
}

// ------------------------------------------------------------------------------------------------------------- tick
void UBRWaterSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double T0 = FPlatformTime::Seconds();
	const float Dt = FMath::Clamp(DeltaTime, 0.0f, 0.1f);
	if (!bReady)
	{
		InitRetry -= DeltaTime;
		if (InitRetry <= 0.0f)
		{
			InitRetry = 0.5f;
			TryInit();
		}
		if (!bReady)
		{
			return;
		}
	}
	SimTime += Dt;
	if (BRData::Version() != CfgVersion)
	{
		LoadConfig();
	}
	if (UBRShotSubsystem* Shot = GetWorld()->GetSubsystem<UBRShotSubsystem>())
	{
		const FVector Wv = Shot->MeanWind();   // cm/s, blowing towards
		const FVector2D W2(Wv.X, Wv.Y);
		WindMs = W2.Size() / 100.0f;
		if (W2.Size() > 1.0f)
		{
			WindTo = W2.GetSafeNormal();
		}
		Gust = Shot->Gust;
	}
	StepSim(Dt);
	// expire ripples
	for (int32 I = Ripples.Num() - 1; I >= 0; --I)
	{
		if (SimTime - Ripples[I].T0 > Cf(TEXT("ripples.lifeS"), 9.0f))
		{
			Ripples.RemoveAtSwap(I);
			bRipDirty = true;
		}
	}
	UpdateFloaters(Dt);
	UpdatePlayer(Dt);
	Fx.Tick(Dt);
	if (Lake)
	{
		if (bSimDirty && SimDirtyRect.Area() > 0)
		{
			Lake->UploadSim(SimH, SimDirtyRect);
			bSimDirty = false;
			SimDirtyRect = SimActive;   // keep refreshing what still moves (the zeroed rect was uploaded above)
		}
		if (bRipDirty)
		{
			TArray<FVector4f> Px;
			for (const FRipple& R : Ripples)
			{
				Px.Add(FVector4f(R.P.X, R.P.Y, R.T0, R.Strength));
			}
			Lake->UploadRipples(Px);
			bRipDirty = false;
		}
		Lake->UpdateMaterials(SimTime, WindTo, WindMs, Gust, Ripples.Num(), CamDepthCm);
	}
	LastTickMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

void UBRWaterSubsystem::Reset()
{
	Fx.Clear();
	Ripples.Reset();
	bRipDirty = true;
	if (SimH.Num())
	{
		FMemory::Memzero(SimH.GetData(), SimH.Num() * sizeof(float));
		FMemory::Memzero(SimV.GetData(), SimV.Num() * sizeof(float));
		SimDirtyRect = FIntRect(0, 0, SNX, SNY);
		SimActive = FIntRect(0, 0, 0, 0);
		bSimDirty = true;
	}
	for (int32 I = Floaters.Num() - 1; I >= 0; --I)
	{
		if (!Floaters[I].Comp.IsValid())
		{
			Floaters.RemoveAtSwap(I);
		}
	}
}
