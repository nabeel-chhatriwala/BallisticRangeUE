// TERRAIN (wave 3): worker side of a dig job (region grid over the job's tiles -> craters -> slumping -> write back ->
// tile meshes) and the clod mesh of soil clumps. No UObject, no registry, no logging.
#include "TerrainDig/BRTerrainDigInternal.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"

using namespace UE::Geometry;

namespace BRTerrain
{
void RunJob(FJob& J)
{
	const double T0 = FPlatformTime::Seconds();
	if (J.Tiles.Num() == 0)
	{
		J.bDone = true;
		return;
	}
	const int32 N = J.N, S = N - 1;
	// region grid in global vertex coordinates (tile k -> vertices k*S .. k*S+S)
	FIntPoint G0(INT32_MAX, INT32_MAX), G1(INT32_MIN, INT32_MIN);
	for (const FJob::FT& T : J.Tiles)
	{
		G0.X = FMath::Min(G0.X, T.Key.X * S);
		G0.Y = FMath::Min(G0.Y, T.Key.Y * S);
		G1.X = FMath::Max(G1.X, T.Key.X * S + S);
		G1.Y = FMath::Max(G1.Y, T.Key.Y * S + S);
	}
	BRTerrainCrater::FGrid G;
	G.Nx = G1.X - G0.X + 1;
	G.Ny = G1.Y - G0.Y + 1;
	G.Step = J.Step;
	const FJob::FT& T0t = J.Tiles[0];
	G.Origin = T0t.Origin - FVector2d((T0t.Key.X * S - G0.X) * J.Step, (T0t.Key.Y * S - G0.Y) * J.Step);
	const int32 NV = G.Nx * G.Ny;
	G.H.SetNumZeroed(NV);
	G.Base.SetNumZeroed(NV);
	G.Fresh.SetNumZeroed(NV);
	G.Free.SetNumZeroed(NV);
	TArray<uint8> Cov;   // cells covered by a job tile
	Cov.SetNumZeroed((G.Nx - 1) * (G.Ny - 1));
	for (const FJob::FT& T : J.Tiles)
	{
		const int32 Ox = T.Key.X * S - G0.X, Oy = T.Key.Y * S - G0.Y;
		const TArray<float>& B = *T.Base;
		for (int32 Y = 0; Y < N; ++Y)
		{
			for (int32 X = 0; X < N; ++X)
			{
				const int32 Gi = (Oy + Y) * G.Nx + Ox + X, Ti = Y * N + X;
				G.H[Gi] = T.H[Ti];
				G.Base[Gi] = B[Ti];
				G.Fresh[Gi] = T.Fresh[Ti];
				if (X < S && Y < S)
				{
					Cov[(Oy + Y) * (G.Nx - 1) + Ox + X] = 1;
				}
			}
		}
	}
	// free = every adjacent cell belongs to a job tile (the job's outer boundary stays pinned: it is shared with the
	// landscape or with tiles outside the job, which must not diverge)
	for (int32 Y = 1; Y < G.Ny - 1; ++Y)
	{
		for (int32 X = 1; X < G.Nx - 1; ++X)
		{
			const int32 Cw = G.Nx - 1;
			G.Free[Y * G.Nx + X] = Cov[(Y - 1) * Cw + X - 1] && Cov[(Y - 1) * Cw + X] && Cov[Y * Cw + X - 1] && Cov[Y * Cw + X];
		}
	}
	FIntRect All(INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN);
	TArray<float> MinH;   // bedrock (MATS core)
	TArray<float> Before;
	for (const FDig& Dg : J.Digs)
	{
		if (Dg.bPlan)
		{
			// MATS' shared soil core (same math as the berm meshes): pinned vertices are NaN = no surface for it
			if (MinH.Num() != NV)
			{
				MinH.SetNumUninitialized(NV);
				for (int32 I = 0; I < NV; ++I)
				{
					MinH[I] = G.Base[I] - static_cast<float>(J.Soil.BedrockCm);
				}
			}
			Before = G.H;
			for (int32 I = 0; I < NV; ++I)
			{
				if (!G.Free[I])
				{
					G.H[I] = NAN;
				}
			}
			const BRMeshOps::FSoilDigResult R = BRMeshOps::DigHeightfield(TArrayView<float>(G.H), G.Nx, G.Ny, G.Step, Dg.Impact - G.Origin, Dg.Plan,
			                                                              TArrayView<const float>(MinH));
			for (int32 I = 0; I < NV; ++I)
			{
				if (!G.Free[I] || !FMath::IsFinite(G.H[I]))
				{
					G.H[I] = Before[I];
					continue;
				}
				const float D = G.H[I] - Before[I];
				if (FMath::Abs(D) > 0.05f)
				{
					G.Fresh[I] = FMath::Max(G.Fresh[I], D < 0.f ? 1.f : FMath::Clamp(D / 1.5f, 0.f, 1.f));
				}
				J.MaxDepthCm = FMath::Max(J.MaxDepthCm, static_cast<double>(G.Base[I] - G.H[I]));
			}
			J.RemovedCm3 += R.RemovedCm3;
			J.DepositedCm3 += R.RimCm3;
			continue;
		}
		BRTerrainCrater::FDigStats St;
		BRTerrainCrater::Dig(G, Dg.Cr, J.Soil, St);
		J.RemovedCm3 += St.RemovedCm3;
		J.DepositedCm3 += St.DepositedCm3;
		J.MaxDepthCm = FMath::Max(J.MaxDepthCm, St.MaxDepthCm);
		if (St.Changed.Min.X <= St.Changed.Max.X)
		{
			All.Min = All.Min.ComponentMin(St.Changed.Min);
			All.Max = All.Max.ComponentMax(St.Changed.Max);
		}
	}
	if (All.Min.X < All.Max.X)
	{
		const int32 M = 4 + All.Width() / 4;
		BRTerrainCrater::Slump(G, FIntRect(All.Min - FIntPoint(M, M), All.Max + FIntPoint(M, M)), J.Soil.ReposeDeg, J.SlumpIter);
		for (int32 I = 0; I < NV; ++I)
		{
			G.H[I] = FMath::Max(G.H[I], G.Base[I] - static_cast<float>(J.Soil.BedrockCm));
		}
	}
	// write back + meshes
	for (FJob::FT& T : J.Tiles)
	{
		const int32 Ox = T.Key.X * S - G0.X, Oy = T.Key.Y * S - G0.Y;
		bool bCh = false;
		for (int32 Y = 0; Y < N; ++Y)
		{
			for (int32 X = 0; X < N; ++X)
			{
				const int32 Gi = (Oy + Y) * G.Nx + Ox + X, Ti = Y * N + X;
				bCh |= FMath::Abs(G.H[Gi] - T.H[Ti]) > 1e-3f || G.Fresh[Gi] != T.Fresh[Ti];
				T.H[Ti] = G.H[Gi];
				T.Fresh[Ti] = G.Fresh[Gi];
			}
		}
		T.bChanged = bCh;
		if (bCh || T.bNeedMesh)
		{
			BuildTileMesh(T.H, T.Fresh, N, J.Step, T.Origin, T.CompPos, J.SkirtCm, T.Mesh);
			float Mn = FLT_MAX, Mx = -FLT_MAX;
			for (float V : T.H)
			{
				Mn = FMath::Min(Mn, V);
				Mx = FMath::Max(Mx, V);
			}
			T.MinZ = Mn;
			T.MaxZ = Mx;
		}
	}
	J.WorkerMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	J.bDone = true;
}

void BuildTileMesh(const TArray<float>& H, const TArray<float>& Fresh, int32 N, double Step, const FVector2d& Origin, const FVector& CompPos,
                   double SkirtCm, FDynamicMesh3& Out)
{
	Out = FDynamicMesh3();
	Out.EnableAttributes();
	Out.Attributes()->SetNumUVLayers(1);
	Out.Attributes()->EnablePrimaryColors();
	Out.Attributes()->EnableMaterialID();
	FDynamicMeshNormalOverlay* No = Out.Attributes()->PrimaryNormals();
	FDynamicMeshUVOverlay* Uv = Out.Attributes()->PrimaryUV();
	FDynamicMeshColorOverlay* Co = Out.Attributes()->PrimaryColors();
	FDynamicMeshMaterialAttribute* Mat = Out.Attributes()->GetMaterialID();
	auto Hc = [&H, N](int32 X, int32 Y) { return static_cast<double>(H[FMath::Clamp(Y, 0, N - 1) * N + FMath::Clamp(X, 0, N - 1)]); };
	auto AddV = [&](const FVector3d& P, const FVector3f& Nrm, float Fr) -> int32
	{
		const int32 V = Out.AppendVertex(P);
		No->AppendElement(Nrm);
		const FVector3d W = P + CompPos;
		Uv->AppendElement(FVector2f(static_cast<float>(W.X / 100.0), static_cast<float>(W.Y / 100.0)));
		Co->AppendElement(FVector4f(Fr, 0.f, 0.f, 1.f));
		return V;
	};
	auto Normal = [&](int32 X, int32 Y) -> FVector3f
	{
		const double Dx = (Hc(X + 1, Y) - Hc(X - 1, Y)) / (2.0 * Step);
		const double Dy = (Hc(X, Y + 1) - Hc(X, Y - 1)) / (2.0 * Step);
		return FVector3f(FVector3d(-Dx, -Dy, 1.0).GetSafeNormal());
	};
	for (int32 Y = 0; Y < N; ++Y)
	{
		for (int32 X = 0; X < N; ++X)
		{
			const FVector3d P(Origin.X + X * Step - CompPos.X, Origin.Y + Y * Step - CompPos.Y, Hc(X, Y) - CompPos.Z);
			AddV(P, Normal(X, Y), Fresh[Y * N + X]);
		}
	}
	auto Tri = [&](int32 A, int32 B, int32 C)
	{
		const int32 T = Out.AppendTriangle(A, B, C);
		if (T >= 0)
		{
			No->SetTriangle(T, FIndex3i(A, B, C));
			Uv->SetTriangle(T, FIndex3i(A, B, C));
			Co->SetTriangle(T, FIndex3i(A, B, C));
			Mat->SetValue(T, 0);
		}
	};
	// grid: same diagonal as the landscape (vertex 0 -> vertex 3); upward-facing in UE's winding
	for (int32 Y = 0; Y < N - 1; ++Y)
	{
		for (int32 X = 0; X < N - 1; ++X)
		{
			const int32 V0 = Y * N + X, V1 = V0 + 1, V2 = V0 + N, V3 = V0 + N + 1;
			Tri(V0, V3, V1);
			Tri(V0, V2, V3);
		}
	}
	// skirt on every edge (hides landscape LOD / displacement differences at the border), both windings
	if (SkirtCm > 0.0)
	{
		TArray<int32> Ring;
		for (int32 X = 0; X < N; ++X) Ring.Add(X);
		for (int32 Y = 1; Y < N; ++Y) Ring.Add(Y * N + N - 1);
		for (int32 X = N - 2; X >= 0; --X) Ring.Add((N - 1) * N + X);
		for (int32 Y = N - 2; Y >= 1; --Y) Ring.Add(Y * N);
		TArray<int32> Low;
		Low.Reserve(Ring.Num());
		for (int32 V : Ring)
		{
			const FVector3d P = Out.GetVertex(V) - FVector3d(0, 0, SkirtCm);
			FVector3f Nrm;
			No->GetElement(V, Nrm);
			FVector4f Cl;
			Co->GetElement(V, Cl);
			Low.Add(AddV(P, Nrm, Cl.X));
		}
		for (int32 I = 0; I < Ring.Num(); ++I)
		{
			const int32 A = Ring[I], B = Ring[(I + 1) % Ring.Num()], Al = Low[I], Bl = Low[(I + 1) % Ring.Num()];
			Tri(A, Bl, B);
			Tri(A, Al, Bl);
			Tri(A, B, Bl);
			Tri(A, Bl, Al);
		}
	}
}

void BuildClumpMesh(double RadiusCm, int32 Seed, FDynamicMesh3& Out)
{
	Out = FDynamicMesh3();
	Out.EnableAttributes();
	Out.Attributes()->SetNumUVLayers(1);
	Out.Attributes()->EnablePrimaryColors();
	Out.Attributes()->EnableMaterialID();
	FRandomStream Rng(Seed);
	// lumpy UV sphere, 8 x 6, radial noise + slight flattening (clods break along bedding)
	const int32 Seg = 8, Rings = 6;
	const double Flat = Rng.FRandRange(0.6f, 0.9f);
	TArray<FVector3d> P;
	P.Add(FVector3d(0, 0, RadiusCm * Flat * Rng.FRandRange(0.85f, 1.1f)));
	for (int32 R = 1; R < Rings; ++R)
	{
		const double Th = UE_DOUBLE_PI * R / Rings;
		for (int32 S = 0; S < Seg; ++S)
		{
			const double Ph = 2.0 * UE_DOUBLE_PI * S / Seg;
			const double K = RadiusCm * Rng.FRandRange(0.72f, 1.15f);
			P.Add(FVector3d(FMath::Sin(Th) * FMath::Cos(Ph) * K, FMath::Sin(Th) * FMath::Sin(Ph) * K, FMath::Cos(Th) * K * Flat));
		}
	}
	P.Add(FVector3d(0, 0, -RadiusCm * Flat * Rng.FRandRange(0.85f, 1.1f)));
	for (const FVector3d& X : P)
	{
		Out.AppendVertex(X);
	}
	const int32 Bot = P.Num() - 1;
	auto Ring = [Seg](int32 R, int32 S) { return 1 + (R - 1) * Seg + (S % Seg); };
	auto Add = [&Out](int32 A, int32 B, int32 C) { Out.AppendTriangle(A, B, C); };
	for (int32 S = 0; S < Seg; ++S)
	{
		Add(0, Ring(1, S), Ring(1, S + 1));
		for (int32 R = 1; R < Rings - 1; ++R)
		{
			Add(Ring(R, S), Ring(R + 1, S), Ring(R + 1, S + 1));
			Add(Ring(R, S), Ring(R + 1, S + 1), Ring(R, S + 1));
		}
		Add(Bot, Ring(Rings - 1, S + 1), Ring(Rings - 1, S));
	}
	// outward winding check (UE: GetTriNormal = (C-A)x(B-A)); flip all if the first triangle points inward
	if (Out.TriangleCount() > 0)
	{
		const FVector3d Nt = Out.GetTriNormal(0);
		const FVector3d Ct = Out.GetTriCentroid(0);
		if (FVector3d::DotProduct(Nt, Ct) < 0.0)
		{
			for (int32 T : Out.TriangleIndicesItr())
			{
				Out.ReverseTriOrientation(T);
			}
		}
	}
	FDynamicMeshNormalOverlay* No = Out.Attributes()->PrimaryNormals();
	FDynamicMeshUVOverlay* Uv = Out.Attributes()->PrimaryUV();
	FDynamicMeshColorOverlay* Co = Out.Attributes()->PrimaryColors();
	for (int32 V : Out.VertexIndicesItr())
	{
		const FVector3d X = Out.GetVertex(V);
		No->AppendElement(FVector3f(X.GetSafeNormal()));
		Uv->AppendElement(FVector2f(static_cast<float>(X.X / 20.0 + 0.5), static_cast<float>(X.Y / 20.0 + 0.5)));
		Co->AppendElement(FVector4f(1.f, 0.f, 0.f, 1.f));
	}
	for (int32 T : Out.TriangleIndicesItr())
	{
		const FIndex3i Tr = Out.GetTriangle(T);
		No->SetTriangle(T, Tr);
		Uv->SetTriangle(T, Tr);
		Co->SetTriangle(T, Tr);
		Out.Attributes()->GetMaterialID()->SetValue(T, 0);
	}
}
}
